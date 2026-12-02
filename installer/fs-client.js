// File System Access API wrapper + WebCrypto SHA-256 verification for CinderOS Web Installer.

export function isFsAccessSupported() {
  return typeof window !== 'undefined' && typeof window.showDirectoryPicker === 'function';
}

export async function pickKindleDirectory() {
  if (!isFsAccessSupported()) {
    throw new Error('This browser does not support direct USB folder access (File System Access API). Please open this page in desktop Chrome, Edge, or Brave.');
  }
  const handle = await window.showDirectoryPicker({
    id: 'cinderos-kindle-drive',
    mode: 'readwrite',
  });
  const perm = await handle.queryPermission({ mode: 'readwrite' });
  if (perm !== 'granted') {
    const req = await handle.requestPermission({ mode: 'readwrite' });
    if (req !== 'granted') {
      throw new Error('Read/write permission was denied for the selected Kindle drive.');
    }
  }
  return handle;
}

export async function listRootEntries(rootHandle) {
  const dirs = new Set();
  const files = new Set();
  for await (const [name, entry] of rootHandle.entries()) {
    if (entry.kind === 'directory') {
      dirs.add(name);
    } else if (entry.kind === 'file') {
      files.add(name);
    }
  }
  return { dirs, files };
}

export async function getDirectoryByPath(rootHandle, relPath, create = false) {
  const parts = relPath.split('/').filter(Boolean);
  let dir = rootHandle;
  for (const part of parts) {
    dir = await dir.getDirectoryHandle(part, { create });
  }
  return dir;
}

export async function fileExists(rootHandle, relPath) {
  const parts = relPath.split('/').filter(Boolean);
  if (parts.length === 0) return false;
  try {
    let dir = rootHandle;
    for (let i = 0; i < parts.length - 1; i++) {
      dir = await dir.getDirectoryHandle(parts[i], { create: false });
    }
    await dir.getFileHandle(parts[parts.length - 1], { create: false });
    return true;
  } catch {
    return false;
  }
}

export async function dirExists(rootHandle, relPath) {
  const parts = relPath.split('/').filter(Boolean);
  if (parts.length === 0) return true;
  try {
    let dir = rootHandle;
    for (const part of parts) {
      dir = await dir.getDirectoryHandle(part, { create: false });
    }
    return true;
  } catch {
    return false;
  }
}

export async function readTextFile(rootHandle, relPath) {
  const parts = relPath.split('/').filter(Boolean);
  try {
    let dir = rootHandle;
    for (let i = 0; i < parts.length - 1; i++) {
      dir = await dir.getDirectoryHandle(parts[i], { create: false });
    }
    const fh = await dir.getFileHandle(parts[parts.length - 1], { create: false });
    const file = await fh.getFile();
    return await file.text();
  } catch {
    return null;
  }
}

export async function removeEntryIfExists(rootHandle, relPath, recursive = false) {
  const parts = relPath.split('/').filter(Boolean);
  if (parts.length === 0) return false;
  try {
    let dir = rootHandle;
    for (let i = 0; i < parts.length - 1; i++) {
      dir = await dir.getDirectoryHandle(parts[i], { create: false });
    }
    await dir.removeEntry(parts[parts.length - 1], { recursive });
    return true;
  } catch {
    return false;
  }
}

export async function writeTextFile(rootHandle, relPath, text) {
  const parts = relPath.split('/').filter(Boolean);
  let dir = rootHandle;
  for (let i = 0; i < parts.length - 1; i++) {
    dir = await dir.getDirectoryHandle(parts[i], { create: true });
  }
  const fh = await dir.getFileHandle(parts[parts.length - 1], { create: true });
  const writable = await fh.createWritable();
  await writable.write(text);
  await writable.close();
}

export async function sha256Hex(buffer) {
  const hashBuf = await crypto.subtle.digest('SHA-256', buffer);
  const bytes = new Uint8Array(hashBuf);
  let hex = '';
  for (let i = 0; i < bytes.length; i++) {
    hex += bytes[i].toString(16).padStart(2, '0');
  }
  return hex;
}

export async function testRootWritable(rootHandle) {
  const probe = '.cinderos-write-probe.tmp';
  try {
    await writeTextFile(rootHandle, probe, 'ok\n');
    await removeEntryIfExists(rootHandle, probe);
    return true;
  } catch {
    return false;
  }
}

export function findStaleRootUpdateFiles(rootFileNames) {
  const stale = [];
  for (const name of rootFileNames) {
    const lower = name.toLowerCase();
    if (
      lower.endsWith('.bin') ||
      lower.includes('update.bin.tmp') ||
      lower.endsWith('.bin.partial') ||
      lower.endsWith('.tmp.partial')
    ) {
      stale.push(name);
    }
  }
  return stale.sort();
}

export async function writeVerifiedPayloadFile(rootHandle, payloadUrl, destRelPath, expectedMeta) {
  const res = await fetch(payloadUrl, { cache: 'no-store' });
  if (!res.ok) {
    throw new Error(`Failed to fetch payload ${payloadUrl} (HTTP ${res.status})`);
  }
  const buf = await res.arrayBuffer();

  if (expectedMeta && typeof expectedMeta.size === 'number' && buf.byteLength !== expectedMeta.size) {
    throw new Error(`Downloaded size mismatch for ${destRelPath} (expected ${expectedMeta.size}, got ${buf.byteLength})`);
  }

  const downloadedHash = await sha256Hex(buf);
  if (expectedMeta && expectedMeta.sha256 && downloadedHash !== expectedMeta.sha256) {
    throw new Error(`Download checksum mismatch for ${destRelPath}`);
  }

  const parts = destRelPath.split('/').filter(Boolean);
  let dir = rootHandle;
  for (let i = 0; i < parts.length - 1; i++) {
    dir = await dir.getDirectoryHandle(parts[i], { create: true });
  }
  const fh = await dir.getFileHandle(parts[parts.length - 1], { create: true });
  const writable = await fh.createWritable();
  await writable.write(buf);
  await writable.close();

  // Read-back SHA-256 verification directly from Kindle USB storage
  const writtenFile = await fh.getFile();
  const writtenBuf = await writtenFile.arrayBuffer();
  const writtenHash = await sha256Hex(writtenBuf);
  if (writtenHash !== downloadedHash) {
    throw new Error(`USB write verification failed for ${destRelPath} — file corrupted during copy`);
  }

  return { bytes: buf.byteLength, sha256: writtenHash };
}

export function formatBytes(bytes) {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}
