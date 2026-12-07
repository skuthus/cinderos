#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

ZIG_VERSION="0.14.0"
ZIG_ARCH="linux-$(uname -m)"
ZIG_DIR="$ROOT/toolchain/zig-${ZIG_ARCH}-${ZIG_VERSION}"
ZIG_URL="https://ziglang.org/download/${ZIG_VERSION}/zig-${ZIG_ARCH}-${ZIG_VERSION}.tar.xz"

echo "==> Initializing git submodules (including freeink-sdk)..."
git submodule update --init --recursive

if [ ! -x "$ZIG_DIR/zig" ]; then
  echo "==> Downloading Zig ${ZIG_VERSION} (${ZIG_ARCH})..."
  mkdir -p "$ROOT/toolchain"
  TMP_TAR="$ROOT/toolchain/zig.tar.xz"
  curl -fL "$ZIG_URL" -o "$TMP_TAR"
  tar -xf "$TMP_TAR" -C "$ROOT/toolchain"
  rm -f "$TMP_TAR"
else
  echo "==> Zig ${ZIG_VERSION} already present at $ZIG_DIR"
fi

echo "==> Generating CinderOS i18n and embedded HTML headers..."
(
  cd "$ROOT/crosspoint-reader"
  python3 scripts/gen_i18n.py
  python3 scripts/build_html.py
)

echo "==> Setup complete! Build with:"
echo "    Kindle Keyboard 3:   make -j\$(nproc) kindle3 && make package"
echo "    Kindle DX Graphite:  make -j\$(nproc) kindledx && make package-dx"
echo "    Kindle Paperwhite 1: make -j\$(nproc) pw1 && make package-pw1"
