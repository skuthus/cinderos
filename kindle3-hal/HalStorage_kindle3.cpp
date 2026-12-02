// High-performance buffered HalStorage implementation for Kindle Keyboard 3 & Kindle DXG.
//
// Kindle's /mnt/us userstore runs over FUSE (`fsp`) on top of VFAT. Unbuffered 1-byte
// and small-chunk ::read()/::write()/::lseek() syscalls cross the FUSE daemon on every
// call (~30-80 us each). This drop-in replacement adds:
//   - 32 KB userspace read-ahead buffer (turns 1-byte read() & readPod() into ~5ns RAM hits)
//   - 16 KB userspace write coalescing buffer (flushed before any read/seek/truncate/close)
//   - Cached logical file position & file size (eliminates 3x lseek() on size()/available())
//   - Clean DIR* cleanup in destructor & move-assignment (fixes fd leak)
//   - Fast cached storageRoot() (no per-call getenv/string churn)

#include "HalStorage.h"

#include "SimulatorStorageRoot.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <vector>

HalStorage HalStorage::instance;
HalStorage::HalStorage() {}

namespace {

constexpr size_t kReadBufSize = 32 * 1024;
constexpr size_t kWriteBufSize = 16 * 1024;

const std::string &cachedStorageRoot() {
  static const std::string root = [] {
    std::string r = crosspoint_simulator::storageRoot();
    while (r.size() > 1 && r.back() == '/') {
      r.pop_back();
    }
    return r;
  }();
  return root;
}

bool containsUnsafeSegment(const char *path) {
  if (!path) return false;
  const char *p = path;
  while (*p) {
    while (*p == '/') ++p;
    const char *start = p;
    while (*p && *p != '/') ++p;
    if ((p - start) == 2 && start[0] == '.' && start[1] == '.') {
      return true;
    }
  }
  return false;
}

std::string resolveStoragePath(const char *path) {
  const std::string &root = cachedStorageRoot();
  if (!path || *path == '\0') {
    return root;
  }
  if (containsUnsafeSegment(path)) {
    std::fprintf(stderr, "[K3-FS] rejected unsafe storage path: %s\n", path);
    return {};
  }
  while (*path == '/') ++path;
  if (*path == '\0') {
    return root;
  }
  std::string out;
  out.reserve(root.size() + 1 + std::strlen(path));
  out.append(root);
  out.push_back('/');
  out.append(path);
  return out;
}

bool ensureParentDirectories(const std::string &full) {
  const size_t slash = full.find_last_of('/');
  if (slash == std::string::npos || slash == 0) {
    return true;
  }
  const std::string parent = full.substr(0, slash);
  struct stat st {};
  if (stat(parent.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
    return true;
  }
  for (size_t i = 1; i < parent.size(); ++i) {
    if (parent[i] == '/') {
      ::mkdir(parent.substr(0, i).c_str(), 0777);
    }
  }
  return ::mkdir(parent.c_str(), 0777) == 0 || errno == EEXIST;
}

}  // namespace

bool HalStorage::begin() {
  const std::string &root = cachedStorageRoot();
  for (size_t i = 1; i < root.size(); ++i) {
    if (root[i] == '/') {
      ::mkdir(root.substr(0, i).c_str(), 0777);
    }
  }
  return ::mkdir(root.c_str(), 0777) == 0 || errno == EEXIST;
}
bool HalStorage::ready() const { return true; }
bool HalStorage::beginUsbDrive() { return false; }
bool HalStorage::disconnectUsbDriveHost() { return false; }
void HalStorage::endUsbDrive() {}
UsbDriveState HalStorage::usbDriveState() const { return UsbDriveState::Unsupported; }
bool HalStorage::usbDriveHostSuspended() const { return false; }

class HalFile::Impl {
 public:
  int fd = -1;
  std::string path;
  DIR *dir = nullptr;
  size_t directoryPosition = 0;

  // Logical file cursor & cached size (always reflect buffered writes/reads).
  off_t logicalPos = 0;
  off_t cachedSize = 0;
  bool sizeValid = false;

  // Userspace read-ahead buffer (allocated lazily on first read).
  std::vector<uint8_t> rbuf;
  size_t rpos = 0;
  size_t rlen = 0;

  // Userspace write coalescing buffer (allocated lazily on first write).
  std::vector<uint8_t> wbuf;
  size_t wlen = 0;

  bool open(const char *p, int flags) {
    path = p;
    fd = ::open(path.c_str(), flags, 0666);
    if (fd < 0) {
      return false;
    }
    logicalPos = 0;
    rpos = 0;
    rlen = 0;
    wlen = 0;
    struct stat st {};
    if (fstat(fd, &st) == 0) {
      cachedSize = st.st_size;
      sizeValid = true;
    } else {
      cachedSize = 0;
      sizeValid = false;
    }
    if ((flags & O_APPEND) != 0 && sizeValid) {
      logicalPos = cachedSize;
    }
    return true;
  }

  bool openAsDir(const char *p) {
    path = p;
    dir = opendir(p);
    directoryPosition = 0;
    return dir != nullptr;
  }

  void invalidateReadBuf() {
    rpos = 0;
    rlen = 0;
  }

  bool flushWriteBuf() {
    if (wlen == 0 || fd < 0) return true;
    size_t written = 0;
    while (written < wlen) {
      const ssize_t n = ::write(fd, wbuf.data() + written, wlen - written);
      if (n < 0) {
        if (errno == EINTR) continue;
        return false;
      }
      if (n == 0) return false;
      written += static_cast<size_t>(n);
    }
    wlen = 0;
    return true;
  }

  // Ensure the kernel fd offset matches logicalPos before issuing direct syscalls.
  bool syncKernelOffset() {
    if (fd < 0) return false;
    if (wlen > 0) {
      if (!flushWriteBuf()) return false;
    }
    if (rpos < rlen) {
      // Kernel fd sits ahead of logicalPos by (rlen - rpos); rewind it.
      if (lseek(fd, logicalPos, SEEK_SET) < 0) return false;
    }
    invalidateReadBuf();
    return true;
  }

  void closeHandles() {
    if (dir) {
      closedir(dir);
      dir = nullptr;
    }
    if (fd >= 0) {
      flushWriteBuf();
      ::close(fd);
      fd = -1;
    }
    invalidateReadBuf();
    wlen = 0;
    logicalPos = 0;
    cachedSize = 0;
    sizeValid = false;
  }

  bool isDir() const { return dir != nullptr; }
  bool isOpen() const { return fd >= 0 || dir != nullptr; }
};

HalFile::HalFile() : impl(new Impl()) {}
HalFile::~HalFile() {
  if (impl) {
    impl->closeHandles();
  }
}
HalFile::HalFile(HalFile &&other) : impl(std::move(other.impl)) {}
HalFile &HalFile::operator=(HalFile &&other) {
  if (this != &other) {
    if (impl) {
      impl->closeHandles();
    }
    impl = std::move(other.impl);
  }
  return *this;
}

void HalFile::flush() {
  if (impl && impl->fd >= 0) {
    impl->flushWriteBuf();
  }
}

bool HalFile::sync() {
  if (!impl || impl->fd < 0) return false;
  if (!impl->flushWriteBuf()) return false;
  return fsync(impl->fd) == 0;
}

size_t HalFile::getName(char *name, size_t len) {
  if (!impl || impl->path.empty() || !name || len == 0) return 0;
  const size_t slash = impl->path.rfind('/');
  const std::string fname = (slash == std::string::npos) ? impl->path : impl->path.substr(slash + 1);
  const size_t n = std::min(fname.size(), len - 1);
  std::memcpy(name, fname.c_str(), n);
  name[n] = '\0';
  return n;
}

size_t HalFile::size() {
  if (!impl || impl->fd < 0) return 0;
  if (!impl->sizeValid) {
    struct stat st {};
    if (fstat(impl->fd, &st) == 0) {
      impl->cachedSize = std::max(st.st_size, impl->logicalPos);
      impl->sizeValid = true;
    } else {
      return 0;
    }
  }
  return impl->cachedSize < 0 ? 0 : static_cast<size_t>(impl->cachedSize);
}

size_t HalFile::fileSize() { return size(); }
uint64_t HalFile::fileSize64() { return size(); }

uint32_t HalFile::modificationTime() {
  if (!impl || impl->path.empty()) return 0;
  struct stat info {};
  const int result = (impl->fd >= 0) ? fstat(impl->fd, &info) : stat(impl->path.c_str(), &info);
  return result == 0 ? static_cast<uint32_t>(info.st_mtime) : 0;
}

bool HalFile::seek(size_t pos) { return seek64(static_cast<uint64_t>(pos)); }

bool HalFile::seek64(uint64_t pos) {
  if (!impl || impl->fd < 0) return false;
  if (pos > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) return false;
  const off_t target = static_cast<off_t>(pos);
  if (target == impl->logicalPos) return true;

  // Fast path: target lies inside our currently buffered read window!
  if (impl->wlen == 0 && impl->rlen > 0) {
    const off_t bufStart = impl->logicalPos - static_cast<off_t>(impl->rpos);
    const off_t bufEnd = bufStart + static_cast<off_t>(impl->rlen);
    if (target >= bufStart && target <= bufEnd) {
      impl->rpos = static_cast<size_t>(target - bufStart);
      impl->logicalPos = target;
      return true;
    }
  }

  if (impl->wlen > 0 && !impl->flushWriteBuf()) return false;
  impl->invalidateReadBuf();
  if (lseek(impl->fd, target, SEEK_SET) < 0) return false;
  impl->logicalPos = target;
  return true;
}

bool HalFile::seekCur(int64_t offset) {
  if (!impl || impl->fd < 0) return false;
  const int64_t next = static_cast<int64_t>(impl->logicalPos) + offset;
  if (next < 0) return false;
  return seek64(static_cast<uint64_t>(next));
}

bool HalFile::seekSet(size_t offset) {
  if (!impl) return false;
  if (impl->dir) {
    rewinddir(impl->dir);
    for (size_t i = 0; i < offset; ++i) {
      if (readdir(impl->dir) == nullptr) return false;
    }
    impl->directoryPosition = offset;
    return true;
  }
  return seek64(static_cast<uint64_t>(offset));
}

bool HalFile::truncate(uint64_t length) {
  if (!impl || impl->fd < 0 || length > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) return false;
  if (!impl->syncKernelOffset()) return false;
  if (ftruncate(impl->fd, static_cast<off_t>(length)) != 0) return false;
  impl->cachedSize = static_cast<off_t>(length);
  impl->sizeValid = true;
  if (impl->logicalPos > impl->cachedSize) {
    if (lseek(impl->fd, impl->cachedSize, SEEK_SET) >= 0) {
      impl->logicalPos = impl->cachedSize;
    }
  }
  return true;
}

int HalFile::available() const {
  if (!impl || impl->fd < 0) return 0;
  if (!impl->sizeValid) {
    struct stat st {};
    if (fstat(impl->fd, &st) == 0) {
      impl->cachedSize = std::max(st.st_size, impl->logicalPos);
      impl->sizeValid = true;
    } else {
      return 0;
    }
  }
  const off_t rem = impl->cachedSize - impl->logicalPos;
  if (rem <= 0) return 0;
  if (rem > static_cast<off_t>(std::numeric_limits<int>::max())) return std::numeric_limits<int>::max();
  return static_cast<int>(rem);
}

size_t HalFile::position() const {
  if (!impl) return 0;
  if (impl->dir) return impl->directoryPosition;
  if (impl->fd < 0) return 0;
  return impl->logicalPos < 0 ? 0 : static_cast<size_t>(impl->logicalPos);
}

int HalFile::read(void *buf, size_t count) {
  if (!impl || impl->fd < 0) return -1;
  if (count == 0) return 0;

  // Flush any pending buffered writes before reading back from the same O_RDWR handle.
  if (impl->wlen > 0) {
    if (!impl->flushWriteBuf()) return -1;
  }

  uint8_t *dst = static_cast<uint8_t *>(buf);
  size_t totalRead = 0;

  // 1. Drain any bytes already sitting in rbuf.
  if (impl->rpos < impl->rlen) {
    const size_t avail = impl->rlen - impl->rpos;
    const size_t take = std::min(count, avail);
    std::memcpy(dst, impl->rbuf.data() + impl->rpos, take);
    impl->rpos += take;
    impl->logicalPos += static_cast<off_t>(take);
    dst += take;
    count -= take;
    totalRead += take;
    if (count == 0) return static_cast<int>(totalRead);
  }

  // 2. Large reads (>= buffer size) go straight into caller buffer without double-copying.
  if (count >= kReadBufSize) {
    impl->invalidateReadBuf();
    while (count > 0) {
      const ssize_t n = ::read(impl->fd, dst, count);
      if (n < 0) {
        if (errno == EINTR) continue;
        return totalRead > 0 ? static_cast<int>(totalRead) : -1;
      }
      if (n == 0) break;
      dst += n;
      count -= static_cast<size_t>(n);
      totalRead += static_cast<size_t>(n);
      impl->logicalPos += n;
    }
    return static_cast<int>(totalRead);
  }

  // 3. Refill 32 KB read-ahead buffer once, then serve caller from RAM.
  if (impl->rbuf.size() < kReadBufSize) {
    impl->rbuf.resize(kReadBufSize);
  }
  ssize_t got = 0;
  do {
    got = ::read(impl->fd, impl->rbuf.data(), kReadBufSize);
  } while (got < 0 && errno == EINTR);

  if (got < 0) {
    impl->invalidateReadBuf();
    return totalRead > 0 ? static_cast<int>(totalRead) : -1;
  }
  impl->rpos = 0;
  impl->rlen = static_cast<size_t>(got);

  const size_t take = std::min(count, impl->rlen);
  if (take > 0) {
    std::memcpy(dst, impl->rbuf.data(), take);
    impl->rpos = take;
    impl->logicalPos += static_cast<off_t>(take);
    totalRead += take;
  }
  return static_cast<int>(totalRead);
}

int HalFile::read() {
  if (!impl || impl->fd < 0) return -1;
  // Ultra-fast hot path: serve 1 byte directly from rbuf (~5 ns, zero syscalls).
  if (impl->wlen == 0 && impl->rpos < impl->rlen) {
    const uint8_t c = impl->rbuf[impl->rpos++];
    ++impl->logicalPos;
    return static_cast<int>(c);
  }
  uint8_t c = 0;
  return (read(&c, 1) == 1) ? static_cast<int>(c) : -1;
}

size_t HalFile::write(const void *buf, size_t count) {
  if (!impl || impl->fd < 0 || count == 0) return 0;

  // If we had read-ahead data buffered, rewind kernel fd back to logicalPos first.
  if (impl->rlen > 0) {
    if (impl->rpos < impl->rlen) {
      if (lseek(impl->fd, impl->logicalPos, SEEK_SET) < 0) return 0;
    }
    impl->invalidateReadBuf();
  }

  const uint8_t *src = static_cast<const uint8_t *>(buf);

  // Large writes bypass wbuf after flushing existing buffered bytes.
  if (count >= kWriteBufSize) {
    if (impl->wlen > 0 && !impl->flushWriteBuf()) return 0;
    size_t written = 0;
    while (written < count) {
      const ssize_t n = ::write(impl->fd, src + written, count - written);
      if (n < 0) {
        if (errno == EINTR) continue;
        break;
      }
      if (n == 0) break;
      written += static_cast<size_t>(n);
    }
    impl->logicalPos += static_cast<off_t>(written);
    if (impl->sizeValid && impl->logicalPos > impl->cachedSize) {
      impl->cachedSize = impl->logicalPos;
    }
    return written;
  }

  if (impl->wbuf.size() < kWriteBufSize) {
    impl->wbuf.resize(kWriteBufSize);
  }

  if (impl->wlen + count > kWriteBufSize) {
    if (!impl->flushWriteBuf()) return 0;
  }
  std::memcpy(impl->wbuf.data() + impl->wlen, src, count);
  impl->wlen += count;
  impl->logicalPos += static_cast<off_t>(count);
  if (impl->sizeValid && impl->logicalPos > impl->cachedSize) {
    impl->cachedSize = impl->logicalPos;
  }
  return count;
}

size_t HalFile::write(const uint8_t *buf, size_t count) { return write(static_cast<const void *>(buf), count); }

size_t HalFile::write(uint8_t b) {
  if (!impl || impl->fd < 0) return 0;
  if (impl->rlen == 0 && impl->wbuf.size() >= kWriteBufSize && impl->wlen < kWriteBufSize) {
    impl->wbuf[impl->wlen++] = b;
    ++impl->logicalPos;
    if (impl->sizeValid && impl->logicalPos > impl->cachedSize) {
      impl->cachedSize = impl->logicalPos;
    }
    return 1;
  }
  return write(&b, 1);
}

bool HalFile::rename(const char *newPath) {
  if (!impl || impl->path.empty()) return false;
  const std::string resolved = resolveStoragePath(newPath);
  if (resolved.empty()) return false;
  close();
  ensureParentDirectories(resolved);
  return ::rename(impl->path.c_str(), resolved.c_str()) == 0;
}

bool HalFile::isDirectory() const { return impl && impl->isDir(); }

void HalFile::rewindDirectory() {
  if (impl && impl->dir) {
    rewinddir(impl->dir);
    impl->directoryPosition = 0;
  }
}

bool HalFile::close() {
  if (!impl) return true;
  impl->closeHandles();
  return true;
}

HalFile HalFile::openNextFile() {
  if (!impl || !impl->dir) return HalFile();
  while (true) {
    struct dirent *entry = readdir(impl->dir);
    if (!entry) return HalFile();
    ++impl->directoryPosition;
    if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) continue;

    std::string childFsPath = impl->path;
    if (childFsPath.back() != '/') childFsPath += '/';
    childFsPath += entry->d_name;

    HalFile child;
    struct stat st {};
    if (stat(childFsPath.c_str(), &st) != 0) continue;

    if (S_ISDIR(st.st_mode)) {
      child.impl->openAsDir(childFsPath.c_str());
    } else {
      child.impl->open(childFsPath.c_str(), O_RDONLY);
    }
    return child;
  }
}

bool HalFile::isOpen() const { return impl && impl->isOpen(); }
HalFile::operator bool() const { return isOpen(); }

HalFile HalStorage::open(const char *path, const oflag_t oflag) {
  const std::string full = resolveStoragePath(path);
  HalFile f;
  if (full.empty()) return f;
  if ((oflag & O_CREAT) != 0) {
    ensureParentDirectories(full);
  }
  struct stat st {};
  if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
    f.impl->openAsDir(full.c_str());
  } else {
    f.impl->open(full.c_str(), oflag);
  }
  return f;
}

bool HalStorage::mkdir(const char *path, const bool /*pFlag*/) {
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return false;
  struct stat st {};
  if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return true;
  for (size_t i = 1; i < full.size(); ++i) {
    if (full[i] == '/') {
      ::mkdir(full.substr(0, i).c_str(), 0777);
    }
  }
  return ::mkdir(full.c_str(), 0777) == 0 || errno == EEXIST;
}

bool HalStorage::exists(const char *path) {
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return false;
  struct stat buffer {};
  return stat(full.c_str(), &buffer) == 0;
}

bool HalStorage::remove(const char *path) {
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return false;
  return ::remove(full.c_str()) == 0;
}

bool HalStorage::rename(const char *oldPath, const char *newPath) {
  const std::string o = resolveStoragePath(oldPath);
  const std::string n = resolveStoragePath(newPath);
  if (o.empty() || n.empty()) return false;
  ensureParentDirectories(n);
  return ::rename(o.c_str(), n.c_str()) == 0;
}

bool HalStorage::replaceFile(const char *tmpPath, const char *path) { return rename(tmpPath, path); }

static bool removeDirRecursive(const std::string &full) {
  DIR *d = opendir(full.c_str());
  if (!d) return ::remove(full.c_str()) == 0;
  struct dirent *entry;
  while ((entry = readdir(d)) != nullptr) {
    if (entry->d_name[0] == '.') continue;
    std::string child = full + "/" + entry->d_name;
    struct stat st {};
    if (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
      removeDirRecursive(child);
    } else {
      ::remove(child.c_str());
    }
  }
  closedir(d);
  return ::rmdir(full.c_str()) == 0;
}

bool HalStorage::rmdir(const char *path) {
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return false;
  return removeDirRecursive(full);
}

bool HalStorage::removeDir(const char *path) {
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return false;
  return removeDirRecursive(full);
}

String HalStorage::readFile(const char *path) {
  HalFile f = open(path, O_RDONLY);
  if (!f) return String("");
  const size_t s = f.size();
  std::string content(s, '\0');
  f.read(content.data(), s);
  return String(content);
}

bool HalStorage::readFileToStream(const char *path, Print &out, size_t chunkSize) {
  HalFile f = open(path, O_RDONLY);
  if (!f) return false;
  std::vector<char> buf(chunkSize);
  int n;
  while ((n = f.read(buf.data(), chunkSize)) > 0) {
    out.write(reinterpret_cast<const uint8_t *>(buf.data()), n);
  }
  return true;
}

size_t HalStorage::readFileToBuffer(const char *path, char *buffer, size_t bufferSize, size_t maxBytes) {
  HalFile f = open(path, O_RDONLY);
  if (!f) return 0;
  size_t toRead = bufferSize - 1;
  if (maxBytes > 0 && maxBytes < toRead) toRead = maxBytes;
  int n = f.read(buffer, toRead);
  if (n < 0) n = 0;
  buffer[n] = '\0';
  return static_cast<size_t>(n);
}

bool HalStorage::readFileToString(const char *moduleName, const std::string &path, size_t cap, std::string &out) {
  out.clear();
  HalFile file;
  if (!openFileForRead(moduleName, path, file) || file.isDirectory()) return false;
  const size_t size = file.fileSize();
  if (size == 0 || size > cap) return false;
  out.resize(size);
  if (file.read(out.data(), size) != static_cast<int>(size)) {
    out.clear();
    return false;
  }
  return true;
}

bool HalStorage::writeFile(const char *path, const String &content) {
  HalFile f = open(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return false;
  f.write(content.c_str(), content.length());
  return true;
}

bool HalStorage::ensureDirectoryExists(const char *path) { return mkdir(path); }

bool HalStorage::openFileForRead(const char * /*moduleName*/, const char *path, HalFile &file) {
  file = open(path, O_RDONLY);
  return file.isOpen();
}
bool HalStorage::openFileForRead(const char *moduleName, const std::string &path, HalFile &file) {
  return openFileForRead(moduleName, path.c_str(), file);
}
bool HalStorage::openFileForRead(const char *moduleName, const String &path, HalFile &file) {
  return openFileForRead(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForWrite(const char * /*moduleName*/, const char *path, HalFile &file) {
  // O_RDWR so Section::loadPageDuringBuild can seek and read back already-written pages.
  file = open(path, O_RDWR | O_CREAT | O_TRUNC);
  return file.isOpen();
}
bool HalStorage::openFileForWrite(const char *moduleName, const std::string &path, HalFile &file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}
bool HalStorage::openFileForWrite(const char *moduleName, const String &path, HalFile &file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}

std::vector<String> HalStorage::listFiles(const char *path, int maxFiles) {
  std::vector<String> result;
  const std::string full = resolveStoragePath(path);
  if (full.empty()) return result;
  DIR *dir = opendir(full.c_str());
  if (!dir) return result;
  struct dirent *entry;
  while ((entry = readdir(dir)) != nullptr && static_cast<int>(result.size()) < maxFiles) {
    if (entry->d_name[0] == '.') continue;
    result.push_back(String(entry->d_name));
  }
  closedir(dir);
  return result;
}

uint64_t HalStorage::sdTotalBytes() {
  struct statvfs vfs {};
  if (statvfs(cachedStorageRoot().c_str(), &vfs) != 0) return 0;
  return static_cast<uint64_t>(vfs.f_blocks) * ((vfs.f_frsize != 0) ? vfs.f_frsize : vfs.f_bsize);
}

bool HalStorage::sdUsedBytes(uint64_t &usedBytes) {
  struct statvfs vfs {};
  if (statvfs(cachedStorageRoot().c_str(), &vfs) != 0) {
    usedBytes = 0;
    return false;
  }
  const uint64_t bsize = (vfs.f_frsize != 0) ? vfs.f_frsize : vfs.f_bsize;
  usedBytes = static_cast<uint64_t>(vfs.f_blocks - vfs.f_bfree) * bsize;
  return true;
}
