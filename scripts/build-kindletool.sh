#!/usr/bin/env bash
# Fetch and build NiLuJe/KindleTool into build/tools/kindletool for signing
# Kindle OTA v1 update packages (Update_cinderos_*_{install,uninstall}.bin).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KT_VER="v1.6.6"
KT_URL="https://github.com/NiLuJe/KindleTool/archive/refs/tags/${KT_VER}.tar.gz"
OUT_BIN="${ROOT}/build/tools/kindletool"
SRC_DIR="${ROOT}/build/src/KindleTool-${KT_VER#v}"
TARBALL="${ROOT}/build/src/KindleTool-${KT_VER}.tar.gz"

if [ -x "$OUT_BIN" ]; then
  echo "KindleTool already built: $OUT_BIN"
  "$OUT_BIN" version
  exit 0
fi

for dep in libarchive nettle; do
  if ! pkg-config --exists "$dep" 2>/dev/null; then
    echo "Error: missing development library '${dep}' (needed to build KindleTool)." >&2
    echo "Install libarchive + nettle dev packages and retry." >&2
    exit 1
  fi
done

mkdir -p "${ROOT}/build/tools" "${ROOT}/build/src"

if [ ! -f "$TARBALL" ]; then
  echo "Downloading NiLuJe/KindleTool ${KT_VER}..."
  curl -fsSL "$KT_URL" -o "${TARBALL}.tmp"
  mv "${TARBALL}.tmp" "$TARBALL"
fi

if [ ! -d "$SRC_DIR" ]; then
  tar -xzf "$TARBALL" -C "${ROOT}/build/src"
fi

# Nettle 4.0+ dropped the length parameter from md5_digest() and sha256_digest().
NETTLE_VER="$(pkg-config --modversion nettle 2>/dev/null || echo 3.0)"
NETTLE_MAJOR="${NETTLE_VER%%.*}"
if [ "${NETTLE_MAJOR:-3}" -ge 4 ]; then
  echo "Detected Nettle ${NETTLE_VER} (>= 4.0); applying digest API compatibility patch..."
  sed -i \
    -e 's/md5_digest(&md5, MD5_DIGEST_SIZE, digest);/md5_digest(\&md5, digest);/g' \
    -e 's/sha256_digest(&sha256, SHA256_DIGEST_SIZE, digest);/sha256_digest(\&sha256, digest);/g' \
    "${SRC_DIR}/KindleTool/kindle_tool.c"
fi

echo "Compiling KindleTool ${KT_VER}..."
make -C "${SRC_DIR}/KindleTool" -j"$(nproc 2>/dev/null || echo 2)" all

BUILT="${SRC_DIR}/KindleTool/Release/kindletool"
if [ ! -x "$BUILT" ]; then
  echo "Error: expected binary not found at $BUILT" >&2
  exit 1
fi

cp "$BUILT" "$OUT_BIN"
chmod +x "$OUT_BIN"
echo "Built KindleTool: $OUT_BIN"
"$OUT_BIN" version
