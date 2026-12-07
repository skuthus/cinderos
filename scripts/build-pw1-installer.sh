#!/usr/bin/env bash
# Build the CinderOS 1-step OTA packages for Amazon Kindle Paperwhite 2012 (PW1, FW 5.x):
#   installer/payloads/bundles/Update_cinderos_pw1_install.bin        (self-contained install)
#   installer/payloads/ota/Update_cinderos_pw1_uninstall.bin          (restore stock boot)
#   installer/payloads/ota/Update_cinderos_pw1_full_uninstall.bin     (also remove CinderOS files)
# All are OTA v2 packages signed with KindleTool's default jailbreak key, so they install
# through Settings -> Update Your Kindle on a jailbroken PW1 (e.g. WinterBreak).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KT="${ROOT}/build/tools/kindletool"
OUT="${ROOT}/installer/payloads"
EXT_SRC="${ROOT}/kual-extension/crosspoint"
STAGE="$(mktemp -d "${TMPDIR:-/tmp}/cinder-pw1-stage.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

[ -x "$KT" ] || bash "${ROOT}/scripts/build-kindletool.sh"
make -C "$ROOT" -j"$(nproc 2>/dev/null || echo 2)" package-pw1

if [ ! -f "${EXT_SRC}/books/Welcome to CinderOS.epub" ]; then
  python3 "${ROOT}/scripts/build-welcome-epub.py"
fi

# 1. Payload tree, laid out relative to /mnt/us
P="${STAGE}/payload"
mkdir -p "${P}/extensions" "${P}/.fonts" "${P}/dictionaries" "${P}/documents"
cp -r "${ROOT}/dist/kual-extensions/crosspoint-pw1" "${P}/extensions/crosspoint"
rm -f "${P}/extensions/crosspoint/bin/ota-install.sh" "${P}/extensions/crosspoint/bin/ota-uninstall.sh"
mkdir -p "${P}/extensions/crosspoint/books"
cp -f "${EXT_SRC}/books/Welcome to CinderOS.epub" "${P}/extensions/crosspoint/books/"
# FW 5.x renames TTFs it dislikes under /mnt/us/fonts, so CinderOS fonts live in /mnt/us/.fonts
for ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
  mkdir -p "${P}/.fonts/${ff%-TTF}"
  cp -f "${EXT_SRC}/fonts/${ff}/"*.ttf "${P}/.fonts/${ff%-TTF}/"
done
cp -r "${EXT_SRC}/dictionaries/WordNet-English" "${P}/dictionaries/"

# Emit full-payload MD5 manifest (paths relative to /mnt/us) verified by ota-install.sh.
# Write outside $P first so cinder-payload.md5 never hashes itself.
rm -f "${P}/extensions/crosspoint/bin/cinder-payload.md5"
(
  cd "$P"
  find extensions .fonts dictionaries -type f | LC_ALL=C sort | while IFS= read -r rel; do
    md5sum "$rel"
  done
) > "${STAGE}/cinder-payload.md5"
[ -s "${STAGE}/cinder-payload.md5" ] || { echo "ERROR: generated cinder-payload.md5 is empty" >&2; exit 1; }
mv -f "${STAGE}/cinder-payload.md5" "${P}/extensions/crosspoint/bin/cinder-payload.md5"

tar --format=ustar --owner=0 --group=0 -czf "${STAGE}/cinderos-payload.tar.gz" -C "$P" \
  extensions .fonts dictionaries

# 2. Install bundle: install.sh + payload (KindleTool runs every *.sh in an OTA package)
B="${STAGE}/bundle"
mkdir -p "$B"
cp -f "${ROOT}/kual-extension/crosspoint-pw1/bin/ota-install.sh" "${B}/install.sh"
cp -f "${STAGE}/cinderos-payload.tar.gz" "${B}/"
chmod 755 "${B}/install.sh"

mkdir -p "${OUT}/bundles" "${OUT}/ota"
INSTALL_BIN="${OUT}/bundles/Update_cinderos_pw1_install.bin"
rm -f "$INSTALL_BIN"
"$KT" create ota2 -d paperwhite -C "$B" "$INSTALL_BIN"
"$KT" convert -i "$INSTALL_BIN" >/dev/null

# 3. Uninstall packages
U="${STAGE}/uninstall"; FU="${STAGE}/full-uninstall"
mkdir -p "$U" "$FU"
cp -f "${ROOT}/kual-extension/crosspoint-pw1/bin/ota-uninstall.sh" "${U}/install.sh"
{
  echo '#!/bin/sh'
  echo '_cinder_remove_ext=1'
  tail -n +2 "${ROOT}/kual-extension/crosspoint-pw1/bin/ota-uninstall.sh"
} > "${FU}/install.sh"
chmod 755 "${U}/install.sh" "${FU}/install.sh"
for kind in uninstall full_uninstall; do
  src="$U"; [ "$kind" = "full_uninstall" ] && src="$FU"
  bin="${OUT}/ota/Update_cinderos_pw1_${kind}.bin"
  rm -f "$bin"
  "$KT" create ota2 -d paperwhite -C "$src" "$bin"
  "$KT" convert -i "$bin" >/dev/null
done

ls -lh "$INSTALL_BIN" "${OUT}/ota/Update_cinderos_pw1_"*.bin
sha256sum "$INSTALL_BIN" "${OUT}/ota/Update_cinderos_pw1_"*.bin
