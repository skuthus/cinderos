// Real ISO/IEC 18004 QR Code encoder for CinderOS (Kindle 3, DXG, Voyage).
// Implements the CrossPoint qrcode.h C interface (Versions 1..20, ECC Level L,
// UTF-8 Byte mode, Reed-Solomon GF(256), automatic version & optimal mask selection).

#include "qrcode.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

constexpr int kMaxVersion = 20;
constexpr int kMaxSize = kMaxVersion * 4 + 17;  // 97

// ECC Level L parameters for Versions 1..20 (ISO/IEC 18004 Table 9).
struct VersionSpec {
  int ecPerBlock;
  int numBlocks;
};

constexpr VersionSpec kEccLowSpecs[kMaxVersion + 1] = {
    {0, 0},    // 0 (unused)
    {7, 1},    // V1
    {10, 1},   // V2
    {15, 1},   // V3
    {20, 1},   // V4
    {26, 1},   // V5
    {18, 2},   // V6
    {20, 2},   // V7
    {24, 2},   // V8
    {30, 2},   // V9
    {18, 4},   // V10
    {20, 4},   // V11
    {24, 4},   // V12
    {26, 4},   // V13
    {30, 4},   // V14
    {22, 6},   // V15
    {24, 6},   // V16
    {28, 6},   // V17
    {30, 6},   // V18
    {28, 7},   // V19
    {28, 8},   // V20
};

// Alignment pattern center positions for Versions 1..20 (ISO/IEC 18004 Annex E).
std::vector<int> alignmentPatternPositions(int ver) {
  if (ver == 1) return {};
  const int numAlign = ver / 7 + 2;
  const int step = (ver == 32) ? 26 : ((ver * 4 + numAlign * 2 + 1) / (numAlign * 2 - 2)) * 2;
  std::vector<int> pos(numAlign);
  pos[0] = 6;
  for (int i = numAlign - 1, p = ver * 4 + 10; i >= 1; --i, p -= step) {
    pos[i] = p;
  }
  return pos;
}

int numRawDataModules(int ver) {
  int result = (16 * ver + 128) * ver + 64;
  if (ver >= 2) {
    const int numAlign = ver / 7 + 2;
    result -= (25 * numAlign - 10) * numAlign - 55;
    if (ver >= 7) result -= 36;
  }
  return result;
}

int numDataCodewords(int ver) {
  const int rawBytes = numRawDataModules(ver) / 8;
  return rawBytes - kEccLowSpecs[ver].ecPerBlock * kEccLowSpecs[ver].numBlocks;
}

int byteModeCapacity(int ver) {
  const int totalBits = numDataCodewords(ver) * 8;
  const int headerBits = 4 + ((ver <= 9) ? 8 : 16);
  return (totalBits - headerBits) / 8;
}

uint8_t gfMul(uint8_t x, uint8_t y) {
  int z = 0;
  for (int i = 7; i >= 0; --i) {
    z = (z << 1) ^ ((z >> 7) * 0x11D);
    z ^= ((y >> i) & 1) * x;
  }
  return static_cast<uint8_t>(z);
}

std::vector<uint8_t> rsDivisor(int degree) {
  std::vector<uint8_t> result(degree, 0);
  result[degree - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      result[j] = gfMul(result[j], root);
      if (j + 1 < degree) result[j] ^= result[j + 1];
    }
    root = gfMul(root, 0x02);
  }
  return result;
}

std::vector<uint8_t> rsRemainder(const uint8_t* data, size_t dataLen, const std::vector<uint8_t>& divisor) {
  std::vector<uint8_t> result(divisor.size(), 0);
  for (size_t i = 0; i < dataLen; ++i) {
    const uint8_t factor = data[i] ^ result[0];
    std::memmove(result.data(), result.data() + 1, divisor.size() - 1);
    result.back() = 0;
    for (size_t j = 0; j < divisor.size(); ++j) {
      result[j] ^= gfMul(divisor[j], factor);
    }
  }
  return result;
}

struct BitBuffer {
  std::vector<uint8_t> bytes;
  int bitLen = 0;

  void appendBits(uint32_t val, int len) {
    for (int i = len - 1; i >= 0; --i) {
      if ((bitLen & 7) == 0) bytes.push_back(0);
      if ((val >> i) & 1u) {
        bytes[bitLen >> 3] |= static_cast<uint8_t>(1u << (7 - (bitLen & 7)));
      }
      ++bitLen;
    }
  }
};

struct QrMatrix {
  int version = 1;
  int size = 21;
  std::array<uint8_t, kMaxSize * kMaxSize> modules{};
  std::array<uint8_t, kMaxSize * kMaxSize> isFunction{};

  bool get(int x, int y) const { return modules[y * size + x] != 0; }
  void setFn(int x, int y, bool dark) {
    if (x < 0 || x >= size || y < 0 || y >= size) return;
    modules[y * size + x] = dark ? 1 : 0;
    isFunction[y * size + x] = 1;
  }

  void drawFinder(int cx, int cy) {
    for (int dy = -4; dy <= 4; ++dy) {
      for (int dx = -4; dx <= 4; ++dx) {
        const int dist = std::max(std::abs(dx), std::abs(dy));
        setFn(cx + dx, cy + dy, dist != 2 && dist != 4);
      }
    }
  }

  void drawAlignment(int cx, int cy) {
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        setFn(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
      }
    }
  }

  void drawFormatBits(int mask) {
    // ECC Level L format indicator = 01 (binary 1).
    const int data = (1 << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    const int bits = ((data << 10) | rem) ^ 0x5412;

    for (int i = 0; i <= 5; ++i) setFn(8, i, ((bits >> i) & 1) != 0);
    setFn(8, 7, ((bits >> 6) & 1) != 0);
    setFn(8, 8, ((bits >> 7) & 1) != 0);
    setFn(7, 8, ((bits >> 8) & 1) != 0);
    for (int i = 9; i < 15; ++i) setFn(14 - i, 8, ((bits >> i) & 1) != 0);

    for (int i = 0; i < 8; ++i) setFn(size - 1 - i, 8, ((bits >> i) & 1) != 0);
    for (int i = 8; i < 15; ++i) setFn(8, size - 15 + i, ((bits >> i) & 1) != 0);
    setFn(8, size - 8, true);  // Dark module
  }

  void drawVersionBits() {
    if (version < 7) return;
    int rem = version;
    for (int i = 0; i < 12; ++i) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    const int bits = (version << 12) | rem;
    for (int i = 0; i < 18; ++i) {
      const bool dark = ((bits >> i) & 1) != 0;
      const int a = size - 11 + (i % 3);
      const int b = i / 3;
      setFn(a, b, dark);
      setFn(b, a, dark);
    }
  }

  void drawFunctionPatterns() {
    modules.fill(0);
    isFunction.fill(0);

    // Timing patterns
    for (int i = 0; i < size; ++i) {
      setFn(6, i, (i % 2) == 0);
      setFn(i, 6, (i % 2) == 0);
    }

    // Finder patterns
    drawFinder(3, 3);
    drawFinder(size - 4, 3);
    drawFinder(3, size - 4);

    // Alignment patterns
    const auto alignPos = alignmentPatternPositions(version);
    const size_t nAlign = alignPos.size();
    for (size_t i = 0; i < nAlign; ++i) {
      for (size_t j = 0; j < nAlign; ++j) {
        if (!((i == 0 && j == 0) || (i == 0 && j == nAlign - 1) || (i == nAlign - 1 && j == 0))) {
          drawAlignment(alignPos[i], alignPos[j]);
        }
      }
    }

    // Reserve format & version bits
    drawFormatBits(0);
    drawVersionBits();
  }

  void drawCodewords(const std::vector<uint8_t>& codewords) {
    size_t bitIdx = 0;
    const size_t totalBits = codewords.size() * 8;
    for (int right = size - 1; right >= 1; right -= 2) {
      if (right == 6) right = 5;
      for (int vert = 0; vert < size; ++vert) {
        for (int j = 0; j < 2; ++j) {
          const int x = right - j;
          const bool upward = ((right + 1) & 2) == 0;
          const int y = upward ? (size - 1 - vert) : vert;
          if (!isFunction[y * size + x] && bitIdx < totalBits) {
            const bool dark = ((codewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
            modules[y * size + x] = dark ? 1 : 0;
            ++bitIdx;
          }
        }
      }
    }
  }

  void applyMask(int mask) {
    for (int y = 0; y < size; ++y) {
      for (int x = 0; x < size; ++x) {
        if (isFunction[y * size + x]) continue;
        bool invert = false;
        switch (mask) {
          case 0: invert = ((x + y) % 2) == 0; break;
          case 1: invert = (y % 2) == 0; break;
          case 2: invert = (x % 3) == 0; break;
          case 3: invert = ((x + y) % 3) == 0; break;
          case 4: invert = ((x / 3 + y / 2) % 2) == 0; break;
          case 5: invert = ((x * y) % 2 + (x * y) % 3) == 0; break;
          case 6: invert = (((x * y) % 2 + (x * y) % 3) % 2) == 0; break;
          case 7: invert = (((x + y) % 2 + (x * y) % 3) % 2) == 0; break;
        }
        if (invert) modules[y * size + x] ^= 1u;
      }
    }
  }

  int penaltyScore() const {
    int score = 0;
    // Rule 1: adjacent runs in rows & cols
    for (int y = 0; y < size; ++y) {
      bool runColor = get(0, y);
      int runLen = 1;
      for (int x = 1; x < size; ++x) {
        if (get(x, y) == runColor) {
          ++runLen;
          if (runLen == 5) score += 3;
          else if (runLen > 5) score += 1;
        } else {
          runColor = get(x, y);
          runLen = 1;
        }
      }
    }
    for (int x = 0; x < size; ++x) {
      bool runColor = get(x, 0);
      int runLen = 1;
      for (int y = 1; y < size; ++y) {
        if (get(x, y) == runColor) {
          ++runLen;
          if (runLen == 5) score += 3;
          else if (runLen > 5) score += 1;
        } else {
          runColor = get(x, y);
          runLen = 1;
        }
      }
    }
    // Rule 2: 2x2 blocks of same color
    for (int y = 0; y < size - 1; ++y) {
      for (int x = 0; x < size - 1; ++x) {
        const bool c = get(x, y);
        if (c == get(x + 1, y) && c == get(x, y + 1) && c == get(x + 1, y + 1)) {
          score += 3;
        }
      }
    }
    // Rule 4: dark module balance
    int dark = 0;
    for (int i = 0; i < size * size; ++i) dark += modules[i];
    const int total = size * size;
    const int k = std::abs(dark * 20 - total * 10) / total;
    score += k * 10;
    return score;
  }
};

std::mutex gQrMutex;
QrMatrix gLastQr;

}  // namespace

uint32_t qrcode_getBufferSize(uint8_t version) {
  const uint32_t s = static_cast<uint32_t>(version) * 4u + 17u;
  return (s * s + 7u) / 8u + 1u;
}

int8_t qrcode_initText(QRCode* qrcode, uint8_t* /*modules*/, uint8_t /*requestedVersion*/, QrCodeEcc /*ecc*/,
                       const char* data) {
  if (!qrcode || !data) return -1;

  size_t len = std::strlen(data);
  const int maxCap = byteModeCapacity(kMaxVersion);
  if (static_cast<int>(len) > maxCap) {
    len = static_cast<size_t>(maxCap);
    // Avoid splitting a multi-byte UTF-8 sequence.
    while (len > 0 && (static_cast<unsigned char>(data[len]) & 0xC0u) == 0x80u) {
      --len;
    }
  }

  int ver = 1;
  while (ver < kMaxVersion && byteModeCapacity(ver) < static_cast<int>(len)) {
    ++ver;
  }

  const int dataCw = numDataCodewords(ver);
  const int dataBitsCap = dataCw * 8;

  // Build Byte-mode bit stream (mode indicator 0100).
  BitBuffer bb;
  bb.appendBits(0x4u, 4);
  bb.appendBits(static_cast<uint32_t>(len), (ver <= 9) ? 8 : 16);
  for (size_t i = 0; i < len; ++i) {
    bb.appendBits(static_cast<unsigned char>(data[i]), 8);
  }
  // Terminator (up to 4 zero bits) + zero-pad to byte boundary
  bb.appendBits(0, std::min(4, dataBitsCap - bb.bitLen));
  bb.appendBits(0, (8 - (bb.bitLen & 7)) & 7);
  // Alternate pad bytes 0xEC, 0x11
  for (uint8_t padByte = 0xECu; static_cast<int>(bb.bytes.size()) < dataCw; padByte ^= (0xECu ^ 0x11u)) {
    bb.bytes.push_back(padByte);
  }

  // Split into RS blocks & compute EC codewords + interleave (ISO/IEC 18004 Section 8.6).
  const int rawCodewords = numRawDataModules(ver) / 8;
  const int numBlocks = kEccLowSpecs[ver].numBlocks;
  const int ecPerBlock = kEccLowSpecs[ver].ecPerBlock;
  const int numShortBlocks = numBlocks - (rawCodewords % numBlocks);
  const int shortBlockLen = rawCodewords / numBlocks;
  const int shortDataLen = shortBlockLen - ecPerBlock;
  const auto rsDiv = rsDivisor(ecPerBlock);

  std::vector<std::vector<uint8_t>> dataBlocks(numBlocks);
  std::vector<std::vector<uint8_t>> ecBlocks(numBlocks);
  size_t offset = 0;
  for (int b = 0; b < numBlocks; ++b) {
    const int dLen = shortDataLen + (b < numShortBlocks ? 0 : 1);
    dataBlocks[b].assign(bb.bytes.begin() + offset, bb.bytes.begin() + offset + dLen);
    ecBlocks[b] = rsRemainder(dataBlocks[b].data(), dataBlocks[b].size(), rsDiv);
    offset += static_cast<size_t>(dLen);
  }

  std::vector<uint8_t> finalCodewords;
  finalCodewords.reserve(rawCodewords);
  for (int i = 0; i < shortDataLen + 1; ++i) {
    for (int b = 0; b < numBlocks; ++b) {
      if (i < static_cast<int>(dataBlocks[b].size())) {
        finalCodewords.push_back(dataBlocks[b][i]);
      }
    }
  }
  for (int i = 0; i < ecPerBlock; ++i) {
    for (int b = 0; b < numBlocks; ++b) {
      finalCodewords.push_back(ecBlocks[b][i]);
    }
  }

  // Render matrix and pick lowest-penalty mask (0..7).
  std::lock_guard<std::mutex> lock(gQrMutex);
  gLastQr.version = ver;
  gLastQr.size = ver * 4 + 17;
  gLastQr.drawFunctionPatterns();
  gLastQr.drawCodewords(finalCodewords);

  int bestMask = 0;
  int bestPenalty = 0x7FFFFFFF;
  for (int mask = 0; mask < 8; ++mask) {
    gLastQr.applyMask(mask);
    gLastQr.drawFormatBits(mask);
    const int pen = gLastQr.penaltyScore();
    if (pen < bestPenalty) {
      bestPenalty = pen;
      bestMask = mask;
    }
    gLastQr.applyMask(mask);  // Undo mask
  }
  gLastQr.applyMask(bestMask);
  gLastQr.drawFormatBits(bestMask);

  qrcode->size = static_cast<uint8_t>(gLastQr.size);
  return 0;
}

int qrcode_getModule(QRCode* /*qrcode*/, uint8_t x, uint8_t y) {
  std::lock_guard<std::mutex> lock(gQrMutex);
  if (x >= gLastQr.size || y >= gLastQr.size) return 0;
  return gLastQr.get(x, y) ? 1 : 0;
}
