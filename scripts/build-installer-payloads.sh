#!/usr/bin/env bash
# Stage all CinderOS Web Installer payloads into installer/payloads/, sign all
# OTA v1 install/uninstall .bin packages with KindleTool, cache & verify
# NiLuJe's 0.13.N legacy jailbreak .bin packages, and emit manifest.json with
# SHA-256 + MD5 checksums for every file.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KT="${ROOT}/build/tools/kindletool"
OUT="${ROOT}/installer/payloads"
JB_CACHE="${ROOT}/build/cache/jailbreak-0.13.N"
STAGE="$(mktemp -d "${TMPDIR:-/tmp}/cinder-ota-stage.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

CINDER_VERSION="${CINDER_VERSION:-0.1.0}"
GIT_REV="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)"

# 1. Ensure KindleTool and device binaries exist
if [ ! -x "$KT" ]; then
  bash "${ROOT}/scripts/build-kindletool.sh"
fi

if [ ! -f "${ROOT}/build/crosspoint-kindle3" ]; then
  echo "Building Kindle Keyboard 3 binary..."
  make -C "$ROOT" kindle3
fi

if [ ! -f "${ROOT}/build/crosspoint-kindledx" ]; then
  echo "Building Kindle DX Graphite binary..."
  make -C "$ROOT" kindledx
fi

# 2. Prepare clean payload staging directories
rm -rf "$OUT"
mkdir -p \
  "${OUT}/shared/extension/bin" \
  "${OUT}/shared/extension/books" \
  "${OUT}/shared/extension/sleep" \
  "${OUT}/shared/fonts/Bitter-TTF" \
  "${OUT}/shared/fonts/Literata-TTF" \
  "${OUT}/shared/fonts/SourceSerif4-TTF" \
  "${OUT}/shared/fonts/Lexend-TTF" \
  "${OUT}/shared/dictionaries/WordNet-English" \
  "${OUT}/binaries" \
  "${OUT}/ota" \
  "${OUT}/jailbreak" \
  "${OUT}/bundles" \
  "$JB_CACHE"

# 3. Copy runtime extension files, fonts, sleep artwork, dictionary, and binaries
cp -f \
  "${ROOT}/kual-extension/crosspoint/config.xml" \
  "${ROOT}/kual-extension/crosspoint/menu.json" \
  "${OUT}/shared/extension/"

cp -f \
  "${ROOT}/kual-extension/crosspoint/bin/launch.sh" \
  "${ROOT}/kual-extension/crosspoint/bin/native-boot.sh" \
  "${ROOT}/kual-extension/crosspoint/bin/autostart-ctl.sh" \
  "${OUT}/shared/extension/bin/"

if [ ! -f "${ROOT}/kual-extension/crosspoint/books/Welcome to CinderOS.epub" ]; then
  python3 "${ROOT}/scripts/build-welcome-epub.py"
fi
cp -f "${ROOT}/kual-extension/crosspoint/books/Welcome to CinderOS.epub" \
  "${OUT}/shared/extension/books/Welcome to CinderOS.epub"

cp -f "${ROOT}/kual-extension/crosspoint/sleep/"*.bmp \
  "${OUT}/shared/extension/sleep/"

for ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
  cp -f "${ROOT}/kual-extension/crosspoint/fonts/${ff}/"*.ttf \
    "${OUT}/shared/fonts/${ff}/"
done

cp -f "${ROOT}/kual-extension/crosspoint/dictionaries/WordNet-English/"* \
  "${OUT}/shared/dictionaries/WordNet-English/"

cp -f "${ROOT}/build/crosspoint-kindle3" "${OUT}/binaries/crosspoint-kindle3"
cp -f "${ROOT}/build/crosspoint-kindledx" "${OUT}/binaries/crosspoint-kindledx"

# Emit MD5 files read by on-device ota-install.sh precheck rail
(cd "${OUT}/binaries" && md5sum crosspoint-kindle3 > crosspoint-kindle3.md5)
(cd "${OUT}/binaries" && md5sum crosspoint-kindledx > crosspoint-kindledx.md5)

# 4. Build & sign CinderOS OTA v1 install & uninstall .bin packages via KindleTool
mkdir -p "${STAGE}/install" "${STAGE}/uninstall" "${STAGE}/full-uninstall"
cp -f "${ROOT}/kual-extension/crosspoint/bin/ota-install.sh" "${STAGE}/install/run.sh"
cp -f "${ROOT}/kual-extension/crosspoint/bin/ota-uninstall.sh" "${STAGE}/uninstall/run.sh"
{
  echo '#!/bin/sh'
  echo '_cinder_remove_ext=1'
  tail -n +2 "${ROOT}/kual-extension/crosspoint/bin/ota-uninstall.sh"
} > "${STAGE}/full-uninstall/run.sh"
chmod 755 "${STAGE}/install/run.sh" "${STAGE}/uninstall/run.sh" "${STAGE}/full-uninstall/run.sh"

echo "Signing CinderOS OTA v1 install/uninstall packages..."
for dev in k3w k3g k3gb dxg; do
  inst_bin="${OUT}/ota/Update_cinderos_${dev}_install.bin"
  uninst_bin="${OUT}/ota/Update_cinderos_${dev}_uninstall.bin"
  full_uninst_bin="${OUT}/ota/Update_cinderos_${dev}_full_uninstall.bin"

  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "${STAGE}/install" "$inst_bin"
  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "${STAGE}/uninstall" "$uninst_bin"
  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "${STAGE}/full-uninstall" "$full_uninst_bin"

  # Verify generated OTA headers immediately
  "$KT" convert -i "$inst_bin" >/dev/null
  "$KT" convert -i "$uninst_bin" >/dev/null
  "$KT" convert -i "$full_uninst_bin" >/dev/null
done

# 5. Fetch (with local cache) & verify official untouched NiLuJe 0.13.N legacy jailbreak .bin packages
# Pinned to commit 2bf33dae (original untouched NiLuJe 0.13.N r18833 binaries — avoids a later
# May 2026 MKK repack whose tar step failed on real K3 hardware before installing /etc/init.d/linkjail).
JB_COMMIT="2bf33dae757c3f013ee2de136ea681342c05da02"
JB_BASE="https://raw.githubusercontent.com/KindleModding/kindlemodding.github.io/${JB_COMMIT}/content/jailbreaking/Legacy/K2DXDXGK3-Jailbreak"

fetch_jb() {
  local rel_url="$1"
  local dest_name="$2"
  local cached="${JB_CACHE}/${dest_name}"
  if [ ! -s "$cached" ]; then
    echo "Fetching untouched NiLuJe 0.13.N jailbreak: ${dest_name}..."
    curl -fsSL "${JB_BASE}/${rel_url}" -o "${cached}.tmp"
    "$KT" convert -i "${cached}.tmp" >/dev/null
    mv "${cached}.tmp" "$cached"
  else
    "$KT" convert -i "$cached" >/dev/null
  fi
  cp -f "$cached" "${OUT}/jailbreak/${dest_name}"
}

fetch_jb "Update_jailbreak_0.13.N_k3w_install.bin"             "Update_jailbreak_k3w_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3g_install.bin"             "Update_jailbreak_k3g_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3gb_install.bin"            "Update_jailbreak_k3gb_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3w-3.0-to-3.2_install.bin"  "Update_jailbreak_k3w_3.0-to-3.2_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3g-3.0-to-3.2_install.bin"  "Update_jailbreak_k3g_3.0-to-3.2_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3gb-3.0-to-3.2_install.bin" "Update_jailbreak_k3gb_3.0-to-3.2_install.bin"
fetch_jb "Update_jailbreak_0.13.N_k3w_uninstall.bin"           "Update_jailbreak_k3w_uninstall.bin"
fetch_jb "Update_jailbreak_0.13.N_k3g_uninstall.bin"           "Update_jailbreak_k3g_uninstall.bin"
fetch_jb "Update_jailbreak_0.13.N_k3gb_uninstall.bin"          "Update_jailbreak_k3gb_uninstall.bin"
fetch_jb "Update_jailbreak_0.13.N_dxg_install.bin"             "Update_jailbreak_dxg_install.bin"
fetch_jb "Update_jailbreak_0.13.N_dxg_uninstall.bin"           "Update_jailbreak_dxg_uninstall.bin"

# 5b. Build self-contained all-in-one OTA v1 .bin packages for Guided Download Mode
# Each bundles extensions/crosspoint + Bitter-TTF + WordNet-English + device binary + run.sh
# inside a single signed Update_cinderos_<dev>_install.bin — zero .zip extraction needed!
echo "Building self-contained all-in-one OTA .bin packages..."

build_allinone_tar() {
  local bin_name="$1"
  local out_tgz="$2"
  local tstage="${STAGE}/tar-${bin_name}"
  rm -rf "$tstage"
  mkdir -p \
    "${tstage}/extensions/crosspoint/bin" \
    "${tstage}/extensions/crosspoint/books" \
    "${tstage}/extensions/crosspoint/sleep" \
    "${tstage}/fonts/Bitter-TTF" \
    "${tstage}/fonts/Literata-TTF" \
    "${tstage}/fonts/SourceSerif4-TTF" \
    "${tstage}/fonts/Lexend-TTF" \
    "${tstage}/dictionaries/WordNet-English"

  cp -f "${OUT}/shared/extension/config.xml" "${OUT}/shared/extension/menu.json" "${tstage}/extensions/crosspoint/"
  cp -f "${OUT}/shared/extension/bin/"*.sh "${tstage}/extensions/crosspoint/bin/"
  cp -f "${OUT}/shared/extension/books/Welcome to CinderOS.epub" "${tstage}/extensions/crosspoint/books/"
  if [ "$bin_name" = "crosspoint-kindledx" ]; then
    cp -f "${OUT}/shared/extension/sleep/cinder-default-dxg.bmp" "${tstage}/extensions/crosspoint/sleep/"
  else
    cp -f "${OUT}/shared/extension/sleep/cinder-default-k3.bmp" "${tstage}/extensions/crosspoint/sleep/"
  fi
  cp -f "${OUT}/binaries/${bin_name}" "${tstage}/extensions/crosspoint/bin/${bin_name}"
  cp -f "${OUT}/binaries/${bin_name}.md5" "${tstage}/extensions/crosspoint/bin/cinder-payload.md5"
  for ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
    cp -f "${OUT}/shared/fonts/${ff}/"*.ttf "${tstage}/fonts/${ff}/"
  done
  cp -f "${OUT}/shared/dictionaries/WordNet-English/"* "${tstage}/dictionaries/WordNet-English/"

  # BusyBox 1.7.2 compatible ustar tar.gz with root:root ownership
  tar --format=ustar --owner=0 --group=0 -czf "$out_tgz" -C "$tstage" extensions fonts dictionaries
}

build_allinone_tar "crosspoint-kindle3"  "${STAGE}/payload-k3.tar.gz"
build_allinone_tar "crosspoint-kindledx" "${STAGE}/payload-dx.tar.gz"

for dev in k3w k3g k3gb dxg; do
  bstage="${STAGE}/bundle-${dev}"
  rm -rf "$bstage"
  mkdir -p "$bstage"
  cp -f "${ROOT}/kual-extension/crosspoint/bin/ota-install.sh" "${bstage}/run.sh"
  chmod 755 "${bstage}/run.sh"
  if [ "$dev" = "dxg" ]; then
    cp -f "${STAGE}/payload-dx.tar.gz" "${bstage}/cinderos-payload.tar.gz"
  else
    cp -f "${STAGE}/payload-k3.tar.gz" "${bstage}/cinderos-payload.tar.gz"
  fi
  bundle_bin="${OUT}/bundles/Update_cinderos_${dev}_install.bin"
  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "$bstage" "$bundle_bin"
  "$KT" convert -i "$bundle_bin" >/dev/null
  echo "Built self-contained OTA: ${bundle_bin} ($(du -h "$bundle_bin" | awk '{print $1}'))"
done

# 6. Emit manifest.json with SHA-256, MD5, and exact byte sizes
python3 - "$OUT" "$CINDER_VERSION" "$GIT_REV" << 'PYEOF'
import datetime
import hashlib
import json
import os
import sys

out_dir, version, git_rev = sys.argv[1], sys.argv[2], sys.argv[3]
files = {}

for root, _, filenames in os.walk(out_dir):
    for fn in sorted(filenames):
        if fn == "manifest.json":
            continue
        full = os.path.join(root, fn)
        rel = os.path.relpath(full, out_dir).replace(os.sep, "/")
        h256 = hashlib.sha256()
        hmd5 = hashlib.md5()
        size = 0
        with open(full, "rb") as f:
            while True:
                chunk = f.read(1 << 20)
                if not chunk:
                    break
                size += len(chunk)
                h256.update(chunk)
                hmd5.update(chunk)
        files[rel] = {
            "size": size,
            "sha256": h256.hexdigest(),
            "md5": hmd5.hexdigest(),
        }

manifest = {
    "product": "CinderOS",
    "version": version,
    "gitRev": git_rev,
    "builtAt": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "jailbreakVersion": "NiLuJe 0.13.N (r18833)",
    "files": dict(sorted(files.items())),
}

manifest_path = os.path.join(out_dir, "manifest.json")
with open(manifest_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")

print(f"Wrote {manifest_path} ({len(files)} payload files)")
PYEOF

echo "Installer payloads ready in ${OUT}"
