#!/usr/bin/env bash
# Stage all CinderOS Web Installer payloads into installer/payloads/, sign all
# OTA v1/v2 install/uninstall .bin packages with KindleTool, cache & verify
# NiLuJe's 0.13.N legacy jailbreak .bin packages, and emit manifest.json with
# SHA-256 + MD5 checksums for every file.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KT="${ROOT}/build/tools/kindletool"
OUT="${ROOT}/installer/payloads"
JB_CACHE="${ROOT}/build/cache/jailbreak-0.13.N"
STAGE="$(mktemp -d "${TMPDIR:-/tmp}/cinder-ota-stage.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

CINDER_VERSION="${CINDER_VERSION:-${CINDEROS_VERSION:-0.2.0}}"
GIT_REV="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)"

# 1. Ensure KindleTool and up-to-date device binaries exist (make handles incremental rebuilds)
if [ ! -x "$KT" ]; then
  bash "${ROOT}/scripts/build-kindletool.sh"
fi

echo "Ensuring Kindle Keyboard 3, Kindle DX Graphite, and Kindle Paperwhite 1 binaries are up to date..."
make_args=(-C "$ROOT" -j"$(nproc 2>/dev/null || echo 2)")
if [ -n "${CINDEROS_VERSION:-}" ]; then
  make_args+=("CINDEROS_VERSION=${CINDEROS_VERSION}")
fi
make "${make_args[@]}" kindle3 kindledx pw1

# 2. Prepare clean payload staging directories
# Only publish the .bin packages actually served by the Web Installer in $OUT;
# keep intermediate runtime files & raw binaries inside temporary $STAGE.
rm -rf "$OUT"
mkdir -p \
  "${STAGE}/shared/extension/bin" \
  "${STAGE}/shared/extension/books" \
  "${STAGE}/shared/extension/sleep" \
  "${STAGE}/shared/fonts/Bitter-TTF" \
  "${STAGE}/shared/fonts/Literata-TTF" \
  "${STAGE}/shared/fonts/SourceSerif4-TTF" \
  "${STAGE}/shared/fonts/Lexend-TTF" \
  "${STAGE}/shared/dictionaries/WordNet-English" \
  "${STAGE}/binaries" \
  "${OUT}/ota" \
  "${OUT}/jailbreak" \
  "${OUT}/bundles" \
  "$JB_CACHE"

# 3. Stage runtime extension files, fonts, sleep artwork, dictionary, and binaries
cp -f \
  "${ROOT}/kual-extension/crosspoint/config.xml" \
  "${ROOT}/kual-extension/crosspoint/menu.json" \
  "${STAGE}/shared/extension/"

cp -f \
  "${ROOT}/kual-extension/crosspoint/bin/launch.sh" \
  "${ROOT}/kual-extension/crosspoint/bin/native-boot.sh" \
  "${ROOT}/kual-extension/crosspoint/bin/autostart-ctl.sh" \
  "${STAGE}/shared/extension/bin/"

if [ ! -f "${ROOT}/kual-extension/crosspoint/books/Welcome to CinderOS.epub" ]; then
  python3 "${ROOT}/scripts/build-welcome-epub.py"
fi
cp -f "${ROOT}/kual-extension/crosspoint/books/Welcome to CinderOS.epub" \
  "${STAGE}/shared/extension/books/Welcome to CinderOS.epub"

cp -f "${ROOT}/kual-extension/crosspoint/sleep/"*.bmp \
  "${STAGE}/shared/extension/sleep/"

for ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
  cp -f "${ROOT}/kual-extension/crosspoint/fonts/${ff}/"*.ttf \
    "${STAGE}/shared/fonts/${ff}/"
done

cp -f "${ROOT}/kual-extension/crosspoint/dictionaries/WordNet-English/"* \
  "${STAGE}/shared/dictionaries/WordNet-English/"

cp -f "${ROOT}/build/crosspoint-kindle3" "${STAGE}/binaries/crosspoint-kindle3"
cp -f "${ROOT}/build/crosspoint-kindledx" "${STAGE}/binaries/crosspoint-kindledx"

# Emit MD5 files read by on-device ota-install.sh precheck rail
(cd "${STAGE}/binaries" && md5sum crosspoint-kindle3 > crosspoint-kindle3.md5)
(cd "${STAGE}/binaries" && md5sum crosspoint-kindledx > crosspoint-kindledx.md5)

# 4. Build & sign CinderOS OTA v1 uninstall .bin packages via KindleTool
mkdir -p "${STAGE}/uninstall" "${STAGE}/full-uninstall"
cp -f "${ROOT}/kual-extension/crosspoint/bin/ota-uninstall.sh" "${STAGE}/uninstall/run.sh"
{
  echo '#!/bin/sh'
  echo '_cinder_remove_ext=1'
  tail -n +2 "${ROOT}/kual-extension/crosspoint/bin/ota-uninstall.sh"
} > "${STAGE}/full-uninstall/run.sh"
chmod 755 "${STAGE}/uninstall/run.sh" "${STAGE}/full-uninstall/run.sh"

echo "Signing CinderOS OTA v1 uninstall packages..."
for dev in k3w k3g k3gb dxg; do
  uninst_bin="${OUT}/ota/Update_cinderos_${dev}_uninstall.bin"
  full_uninst_bin="${OUT}/ota/Update_cinderos_${dev}_full_uninstall.bin"

  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "${STAGE}/uninstall" "$uninst_bin"
  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max -C "${STAGE}/full-uninstall" "$full_uninst_bin"

  # Verify generated OTA headers immediately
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
  local expected_sha="$3"
  local cached="${JB_CACHE}/${dest_name}"

  verify_jb_sha() {
    local f="$1"
    local actual_sha
    actual_sha="$(sha256sum "$f" | awk '{print $1}')"
    [ "$actual_sha" = "$expected_sha" ]
  }

  if [ -s "$cached" ]; then
    if ! verify_jb_sha "$cached" || ! "$KT" convert -i "$cached" >/dev/null 2>&1; then
      echo "WARNING: Cached ${dest_name} failed SHA-256 or header check; re-fetching..."
      rm -f "$cached"
    fi
  fi

  if [ ! -s "$cached" ]; then
    echo "Fetching untouched NiLuJe 0.13.N jailbreak: ${dest_name}..."
    curl -fsSL "${JB_BASE}/${rel_url}" -o "${cached}.tmp"
    if ! verify_jb_sha "${cached}.tmp"; then
      local got_sha
      got_sha="$(sha256sum "${cached}.tmp" | awk '{print $1}')"
      rm -f "${cached}.tmp"
      echo "ERROR: SHA-256 mismatch for ${dest_name}: expected ${expected_sha}, got ${got_sha}" >&2
      exit 1
    fi
    "$KT" convert -i "${cached}.tmp" >/dev/null
    mv "${cached}.tmp" "$cached"
  fi
  cp -f "$cached" "${OUT}/jailbreak/${dest_name}"
}

fetch_jb "Update_jailbreak_0.13.N_k3w_install.bin"             "Update_jailbreak_k3w_install.bin"             "58f97fdf1783dbafd69cfbbf7cfb58dbc1cb43f912764fb7264988735841b678"
fetch_jb "Update_jailbreak_0.13.N_k3g_install.bin"             "Update_jailbreak_k3g_install.bin"             "d151fdb9f15b3b8dd29d70df2eb015ffb026214242e757c6dd1259442c81e3d2"
fetch_jb "Update_jailbreak_0.13.N_k3gb_install.bin"            "Update_jailbreak_k3gb_install.bin"            "897de8996e78e1dc8283abfd35152baba1d6d4c51d98d68e9f3fcdbcc5b05c17"
fetch_jb "Update_jailbreak_0.13.N_k3w-3.0-to-3.2_install.bin"  "Update_jailbreak_k3w_3.0-to-3.2_install.bin"  "9be6e3753d3f214e75c3b94035894332ce98ac81c858bfc408490f9998ffbdd9"
fetch_jb "Update_jailbreak_0.13.N_k3g-3.0-to-3.2_install.bin"  "Update_jailbreak_k3g_3.0-to-3.2_install.bin"  "fe0b8f69a3ce7ec10138d63844f6cafd9b107b4d2a6c8b71e69f1a0adf50717a"
fetch_jb "Update_jailbreak_0.13.N_k3gb-3.0-to-3.2_install.bin" "Update_jailbreak_k3gb_3.0-to-3.2_install.bin" "4d90daa2c597b1252ce872749cdbe8e8d22931076324ea07aeb18682c0e75d5c"
fetch_jb "Update_jailbreak_0.13.N_k3w_uninstall.bin"           "Update_jailbreak_k3w_uninstall.bin"           "37b88b2d07c5060b7e334a7fd6cac79e1d603930e69ae9b69486b983340bfa3d"
fetch_jb "Update_jailbreak_0.13.N_k3g_uninstall.bin"           "Update_jailbreak_k3g_uninstall.bin"           "65203e9a2cab7f7ae2f989605f19ad6de17504ad3f9e2fee85f3cd6499a0a8a9"
fetch_jb "Update_jailbreak_0.13.N_k3gb_uninstall.bin"          "Update_jailbreak_k3gb_uninstall.bin"          "94ca6eee34a86714ffce32e09c345583d223475eba837afbab733735a0896ba3"
fetch_jb "Update_jailbreak_0.13.N_dxg_install.bin"             "Update_jailbreak_dxg_install.bin"             "a9cb83f1163c5cbe12287b318fe7eaede65ae681ce5688c5e8acab22f5ed8b3d"
fetch_jb "Update_jailbreak_0.13.N_dxg_uninstall.bin"           "Update_jailbreak_dxg_uninstall.bin"           "a8f38798b8ddf7c26873363e6e3d10596137841700ed9a5264ba1901f3a53d61"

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

  cp -f "${STAGE}/shared/extension/config.xml" "${STAGE}/shared/extension/menu.json" "${tstage}/extensions/crosspoint/"
  cp -f "${STAGE}/shared/extension/bin/"*.sh "${tstage}/extensions/crosspoint/bin/"
  cp -f "${STAGE}/shared/extension/books/Welcome to CinderOS.epub" "${tstage}/extensions/crosspoint/books/"
  if [ "$bin_name" = "crosspoint-kindledx" ]; then
    cp -f "${STAGE}/shared/extension/sleep/cinder-default-dxg.bmp" "${tstage}/extensions/crosspoint/sleep/"
  else
    cp -f "${STAGE}/shared/extension/sleep/cinder-default-k3.bmp" "${tstage}/extensions/crosspoint/sleep/"
  fi
  cp -f "${STAGE}/binaries/${bin_name}" "${tstage}/extensions/crosspoint/bin/${bin_name}"
  for ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
    cp -f "${STAGE}/shared/fonts/${ff}/"*.ttf "${tstage}/fonts/${ff}/"
  done
  cp -f "${STAGE}/shared/dictionaries/WordNet-English/"* "${tstage}/dictionaries/WordNet-English/"

  # Emit full-payload MD5 manifest (paths relative to /mnt/us) verified by ota-install.sh
  # so any truncated binary, script, font, or dictionary (e.g. full disk) fails cleanly.
  # Write outside $tstage first so cinder-payload.md5 never hashes itself.
  rm -f "${tstage}/extensions/crosspoint/bin/cinder-payload.md5"
  (
    cd "$tstage"
    find extensions fonts dictionaries -type f | LC_ALL=C sort | while IFS= read -r rel; do
      md5sum "$rel"
    done
  ) > "${STAGE}/cinder-payload-${bin_name}.md5"
  mv -f "${STAGE}/cinder-payload-${bin_name}.md5" "${tstage}/extensions/crosspoint/bin/cinder-payload.md5"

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

# 5c. Build 1-step Stock-to-CinderOS All-in-One OTA .bin packages for Kindle Keyboard 3 (FW 3.2.1–3.4.3).
# Uses the untouched Amazon-signed updatedat/updatedat.sig from NiLuJe 0.13.N to install linkjail
# (with the quoted "${us_binfile}" space-in-filename U007 fix) AND unpack/enable CinderOS in ONE reboot!
echo "Building 1-step Stock-to-CinderOS K3 All-in-One OTA .bin packages..."
jb_extract="${STAGE}/jb-k3-extract"
lj_stage="${STAGE}/lj-repack"
aio_stage="${STAGE}/k3-allinone"
mkdir -p "$jb_extract" "$lj_stage" "$aio_stage"

"$KT" extract "${OUT}/jailbreak/Update_jailbreak_k3w_install.bin" "$jb_extract" >/dev/null

# Preserve untouched Amazon-signed manifest & signature + init script
cp -f "${jb_extract}/updatedat" "${aio_stage}/updatedat"
cp -f "${jb_extract}/updatedat.sig" "${aio_stage}/updatedat.sig"
cp -f "${jb_extract}/linkjail-init.sig" "${aio_stage}/linkjail-init.sig"
chmod 644 "${aio_stage}/updatedat" "${aio_stage}/updatedat.sig"
chmod 755 "${aio_stage}/linkjail-init.sig"

# Patch unquoted ${us_binfile} in linkjail so Chrome "(1)" duplicate download filenames never cause U007
tar -xzf "${jb_extract}/linkjail.tgz.sig" -C "$lj_stage"
python3 - "${lj_stage}/src/linkjail/bin/linkjail" << 'PYEOF'
import sys
p = sys.argv[1]
s = open(p, "r", encoding="utf-8").read()
old = 'kindletool convert -i ${us_binfile} 2>&1'
new = 'kindletool convert -i "${us_binfile}" 2>&1'
assert old in s, "linkjail unquoted us_binfile anchor not found"
s = s.replace(old, new, 1)
open(p, "w", encoding="utf-8").write(s)
PYEOF
tar --format=ustar --owner=0 --group=0 -czf "${aio_stage}/linkjail.tgz.sig" -C "$lj_stage" src
chmod 644 "${aio_stage}/linkjail.tgz.sig"

# Combine NiLuJe 3.2.1-jb.sig + CinderOS ota-install.sh into one seamless script.
# If yifanlu's jailbreak is already installed (standard on the community DXG FW 3.2.1 port
# and some legacy K3s), preserve it instead of aborting with U006 and proceed directly to
# the CinderOS install stage.
python3 - "${jb_extract}/3.2.1-jb.sig" "${ROOT}/kual-extension/crosspoint/bin/ota-install.sh" "${aio_stage}/3.2.1-jb.sig" << 'PYEOF'
import sys
jb_src = open(sys.argv[1], "r", encoding="utf-8").read()
cinder_src = open(sys.argv[2], "r", encoding="utf-8").read()
out_path = sys.argv[3]

marker = '\nreturn 0\n'
idx = jb_src.rfind(marker)
assert idx != -1, "trailing 'return 0' not found in 3.2.1-jb.sig"
# Ensure no upstream code follows the final 'return 0' before splicing in CinderOS
trailing = jb_src[idx + len(marker):].strip()
assert trailing == "", f"unexpected trailing code after final 'return 0' in 3.2.1-jb.sig: {trailing!r}"
jb_body = jb_src[:idx]

# Guard EIPS_MAXLINES against unset screen vars on non-standard ports
old_eips = 'EIPS_MAXLINES="$((${SCREEN_Y_RES} / ${EIPS_Y_RES}))"'
new_eips = 'EIPS_MAXLINES="$((${SCREEN_Y_RES:-800} / ${EIPS_Y_RES:-20}))"'
assert old_eips in jb_body, "EIPS_MAXLINES anchor not found in 3.2.1-jb.sig"
jb_body = jb_body.replace(old_eips, new_eips, 1)

# Replace yifanlu-jailbreak abort block with a clean skip-linkjail branch.
# Invariant: HACKNAME is defined prior to this block, and the remainder of jb_body
# contains only NiLuJe's linkjail installation steps (closing cleanly with '\nfi\n').
yifanlu_old = '''# Check if another jailbreak isn't already installed
if [ -f /etc/init.d/jailbreak -a -h /etc/rc5.d/S64jailbreak -a -h /etc/rc3.d/K09jailbreak -a -f /etc/uks/pubprodkey01.hack.pem ] ; then
    # yifanlu's jailbreak seems to be fully installed, abort, log it, and then try to warn the user in a visible way, without having to go digging in the logs.
    logmsg "E" "install" "" "Another jailbreak is already installed, aborting."

    # Print a visible message, in place of the error code, for 10s
    for jb_countdown in $(seq 1 10) ; do
        eips 0 $((${EIPS_MAXLINES} - 2)) " Found another jailbreak, aborting${jb_spinner}"
        jb_spinner="${jb_spinner}."
        sleep 1
    done

    return 1
fi'''

yifanlu_new = '''# If yifanlu's jailbreak is already installed (e.g. DXG FW 3.2.1 community port or legacy K3),
# preserve it instead of aborting with U006 and proceed directly to the CinderOS install stage.
if [ -f /etc/init.d/jailbreak -a -h /etc/rc5.d/S64jailbreak -a -h /etc/rc3.d/K09jailbreak -a -f /etc/uks/pubprodkey01.hack.pem ] ; then
    logmsg "I" "install" "" "Existing yifanlu jailbreak detected; preserving it and proceeding to CinderOS install."
    rm -f "${HACKNAME}-init.sig" "${HACKNAME}.tgz.sig" 2>/dev/null || true
else'''

assert yifanlu_old in jb_body, "yifanlu abort block anchor not found in 3.2.1-jb.sig"
yifanlu_pos = jb_body.index(yifanlu_old)
hackname_pos = jb_body.find("HACKNAME=")
assert hackname_pos != -1 and hackname_pos < yifanlu_pos, "HACKNAME= not defined before yifanlu check in 3.2.1-jb.sig"
jb_body = jb_body.replace(yifanlu_old, yifanlu_new, 1) + "\nfi\n"

# Strip shebang from ota-install.sh before appending
cinder_lines = cinder_src.splitlines(True)
if cinder_lines and cinder_lines[0].startswith("#!"):
    cinder_lines = cinder_lines[1:]

combined = jb_body + "\n# --- CinderOS 1-Step Install Stage ---\n" + "".join(cinder_lines)
open(out_path, "w", encoding="utf-8").write(combined)
PYEOF
sh -n "${aio_stage}/3.2.1-jb.sig"
chmod 644 "${aio_stage}/3.2.1-jb.sig"

# Generate update\dat with exact MD5 and block count of combined 3.2.1-jb.sig
python3 - "${aio_stage}/3.2.1-jb.sig" "${aio_stage}/update\\dat" << 'PYEOF'
import hashlib, os, sys
script_path, dat_path = sys.argv[1], sys.argv[2]
data = open(script_path, "rb").read()
md5 = hashlib.md5(data).hexdigest()
blocks = max(1, len(data) // 64)
line = f"129 {md5} 3.2.1-jb.sig {blocks} 3.2.1-jb\n"
open(dat_path, "wb").write(line.encode("ascii"))
PYEOF
chmod 644 "${aio_stage}/update\\dat"

# Bundle CinderOS K3 payload with .sig suffix so stock otaup skips signature verification on it
cp -f "${STAGE}/payload-k3.tar.gz" "${aio_stage}/cinderos-payload.tar.gz.sig"
chmod 644 "${aio_stage}/cinderos-payload.tar.gz.sig"

# Pack raw BusyBox-compatible ustar tarball in exact OTA V1 order
aio_tgz="${STAGE}/k3-allinone.tar.gz"
tar --format=ustar --owner=0 --group=0 -czf "$aio_tgz" -C "$aio_stage" \
  updatedat updatedat.sig 'update\dat' 3.2.1-jb.sig linkjail.tgz.sig linkjail-init.sig cinderos-payload.tar.gz.sig

for dev in k3w k3g k3gb; do
  aio_bin="${OUT}/bundles/Update_cinderos_${dev}_allinone.bin"
  "$KT" create ota -d "$dev" -b FC02 -s 0 -t max "$aio_tgz" "$aio_bin"
  "$KT" convert -i "$aio_bin" >/dev/null
  # Verify untouched Amazon updatedat.sig survived wrapping byte-for-byte
  verify_dir="${STAGE}/verify-${dev}"
  rm -rf "$verify_dir"
  mkdir -p "$verify_dir"
  "$KT" extract "$aio_bin" "$verify_dir" >/dev/null
  cmp -s "${jb_extract}/updatedat" "${verify_dir}/updatedat"
  cmp -s "${jb_extract}/updatedat.sig" "${verify_dir}/updatedat.sig"
  echo "Built 1-step Stock->CinderOS OTA: ${aio_bin} ($(du -h "$aio_bin" | awk '{print $1}'))"
done

# 5d. Build CinderOS OTA v2 install/uninstall .bin packages for Kindle Paperwhite 1 (PW1)
echo "Building Kindle Paperwhite 1 (PW1) OTA v2 .bin packages..."
if [ -n "${CINDEROS_VERSION:-}" ]; then
  CINDEROS_VERSION="$CINDEROS_VERSION" bash "${ROOT}/scripts/build-pw1-installer.sh"
else
  bash "${ROOT}/scripts/build-pw1-installer.sh"
fi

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

for req in (
    "bundles/Update_cinderos_pw1_install.bin",
    "ota/Update_cinderos_pw1_uninstall.bin",
    "ota/Update_cinderos_pw1_full_uninstall.bin",
):
    if req not in files:
        raise SystemExit(f"ERROR: Missing expected PW1 payload in {out_dir}: {req}")

manifest_path = os.path.join(out_dir, "manifest.json")
with open(manifest_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")

print(f"Wrote {manifest_path} ({len(files)} payload files)")
PYEOF

echo "Installer payloads ready in ${OUT}"
