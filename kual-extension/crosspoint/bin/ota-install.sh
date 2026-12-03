#!/bin/sh
# CinderOS OTA v1 Installer Script
# Packaged into both:
#   - thin Update_cinderos_*_install.bin (Direct USB mode: files already on /mnt/us)
#   - self-contained Update_cinderos_*_install.bin (bundles cinderos-payload.tar.gz
#     so users only drop ONE single .bin file onto the Kindle root!)
#
# IMPORTANT: Amazon's legacy OTA updater (`otaup`) SOURCES this script rather
# than executing it in a subshell. Always finish with `return`, NEVER `exit`,
# and keep all variables prefixed with `_cinder_` to avoid clobbering otaup.

cinder_ota_log() {
  _cinder_msg="$1"
  echo "[CinderOS-OTA] ${_cinder_msg}"
  if [ -d /mnt/us/extensions/crosspoint ]; then
    echo "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo 'boot') ${_cinder_msg}" \
      >> /mnt/us/extensions/crosspoint/ota-install.log 2>/dev/null || true
  fi
  if [ -x /usr/sbin/eips ]; then
    /usr/sbin/eips 2 38 "                                              " 2>/dev/null || true
    /usr/sbin/eips 2 38 "CinderOS: ${_cinder_msg}" 2>/dev/null || true
  fi
}

cinder_ota_fail() {
  _cinder_err="$1"
  cinder_ota_log "ERROR: ${_cinder_err}"
  echo "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo 'boot') ERROR: ${_cinder_err}" \
    >> /mnt/us/cinderos-ota-error.log 2>/dev/null || true
  sync
  # Keep rootfs rw so otaup can complete its error handling cleanly
  [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot rw >/dev/null 2>&1 || true
  return 1
}

cinder_ota_progress() {
  if type update_progressbar >/dev/null 2>&1; then
    update_progressbar "$1" 2>/dev/null || true
  elif type otautils_update_progressbar >/dev/null 2>&1; then
    otautils_update_progressbar 2>/dev/null || true
  fi
}

cinder_ota_install() {
  _cinder_ext="/mnt/us/extensions/crosspoint"
  _cinder_bin=""
  _cinder_family=""
  _cinder_usid=""
  _cinder_prefix=""
  _cinder_tar=""

  cinder_ota_progress 5
  cinder_ota_log "Starting CinderOS installer..."
  rm -f /mnt/us/cinderos-ota-error.log 2>/dev/null || true

  # 0. Verify hardware board / serial prefix BEFORE unpacking anything (fail closed)
  if [ -r /proc/usid ]; then
    _cinder_usid="$(cat /proc/usid 2>/dev/null || true)"
    _cinder_prefix="$(echo "${_cinder_usid}" | cut -c1-4)"
  fi

  case "${_cinder_prefix}" in
    B008|B006|B00A)
      _cinder_family="kindle3"
      _cinder_bin="${_cinder_ext}/bin/crosspoint-kindle3"
      ;;
    B009)
      _cinder_family="kindledx"
      _cinder_bin="${_cinder_ext}/bin/crosspoint-kindledx"
      ;;
    "")
      cinder_ota_fail "Unable to read /proc/usid — cannot verify Kindle model"
      return 1
      ;;
    *)
      cinder_ota_fail "Unsupported device prefix '${_cinder_prefix}'"
      return 1
      ;;
  esac

  # 1. If bundled inside self-contained OTA package (either signed or 1-step stock .sig),
  #    extract payload directly onto /mnt/us
  if [ -f ./cinderos-payload.tar.gz.sig ]; then
    _cinder_tar="./cinderos-payload.tar.gz.sig"
  elif [ -f cinderos-payload.tar.gz.sig ]; then
    _cinder_tar="cinderos-payload.tar.gz.sig"
  elif [ -f ./cinderos-payload.tar.gz ]; then
    _cinder_tar="./cinderos-payload.tar.gz"
  elif [ -f cinderos-payload.tar.gz ]; then
    _cinder_tar="cinderos-payload.tar.gz"
  fi

  if [ -n "${_cinder_tar}" ]; then
    cinder_ota_progress 15
    cinder_ota_log "Unpacking CinderOS files..."
    mkdir -p /mnt/us/extensions/crosspoint/bin 2>/dev/null || true
    rm -f \
      "${_cinder_ext}/disable_autostart" \
      "${_cinder_ext}/.remove_on_uninstall" \
      2>/dev/null || true

    # Remove wrong-arch binary if upgrading across backups
    if [ "${_cinder_family}" = "kindle3" ]; then
      rm -f "${_cinder_ext}/bin/crosspoint-kindledx" 2>/dev/null || true
    elif [ "${_cinder_family}" = "kindledx" ]; then
      rm -f "${_cinder_ext}/bin/crosspoint-kindle3" 2>/dev/null || true
    fi

    # Extract onto FAT32 /mnt/us. BusyBox tar on vfat may return non-zero on harmless
    # chown/utime warnings, so capture stderr and abort immediately on real I/O/space/archive errors;
    # every single extracted file is also MD5-verified against cinder-payload.md5 below.
    _cinder_tar_err="/tmp/cinder-tar.err"
    rm -f "${_cinder_tar_err}" 2>/dev/null || true
    if ! tar -xzf "${_cinder_tar}" -C /mnt/us >/dev/null 2>"${_cinder_tar_err}"; then
      if grep -iE 'no space|short read|corrupt|invalid|write error|can.?t open|can.?t create|i/o error|gzip' "${_cinder_tar_err}" >/dev/null 2>&1; then
        _cinder_tar_msg="$(head -n 1 "${_cinder_tar_err}" 2>/dev/null || echo 'tar extraction failed')"
        rm -f "${_cinder_tar_err}" "${_cinder_tar}" 2>/dev/null || true
        cinder_ota_fail "Archive extract failed: ${_cinder_tar_msg}"
        return 1
      fi
    fi
    rm -f "${_cinder_tar_err}" "${_cinder_tar}" 2>/dev/null || true
    sync
  fi

  cinder_ota_progress 35
  cinder_ota_log "Verifying installed files..."

  # 2. Verify /mnt/us CinderOS payload directory and device binary exist
  if [ ! -d "${_cinder_ext}/bin" ]; then
    cinder_ota_fail "Missing /mnt/us/extensions/crosspoint/bin"
    return 1
  fi

  if [ -z "${_cinder_bin}" ] || [ ! -f "${_cinder_bin}" ]; then
    cinder_ota_fail "Missing binary for ${_cinder_family:-unknown}"
    return 1
  fi

  # 3. Verify required runtime scripts and stock framework exist
  for _cinder_req in \
    "${_cinder_ext}/bin/launch.sh" \
    "${_cinder_ext}/bin/native-boot.sh" \
    "${_cinder_ext}/bin/autostart-ctl.sh"
  do
    if [ ! -f "${_cinder_req}" ]; then
      cinder_ota_fail "Missing $(basename "${_cinder_req}")"
      return 1
    fi
  done

  if [ ! -x /etc/init.d/framework ]; then
    cinder_ota_fail "/etc/init.d/framework not found"
    return 1
  fi

  # 4. Verify full-payload MD5 manifest (binary, scripts, fonts, dictionary, sleep art)
  #    before touching /etc/rc5.d/. Fail closed if manifest or md5sum is missing.
  _cinder_md5_file="${_cinder_ext}/bin/cinder-payload.md5"
  _cinder_md5_bin=""
  if [ -x /usr/bin/md5sum ]; then
    _cinder_md5_bin="/usr/bin/md5sum"
  elif command -v md5sum >/dev/null 2>&1; then
    _cinder_md5_bin="$(command -v md5sum)"
  fi

  if [ ! -s "${_cinder_md5_file}" ]; then
    cinder_ota_fail "Missing payload checksum manifest (${_cinder_md5_file})"
    return 1
  fi
  if [ -z "${_cinder_md5_bin}" ]; then
    cinder_ota_fail "md5sum utility not available — cannot verify payload integrity"
    return 1
  fi

  cinder_ota_log "Verifying payload MD5 manifest..."
  _cinder_checked=0
  _cinder_md5_failed=""
  while IFS= read -r _cinder_line || [ -n "${_cinder_line}" ]; do
    [ -z "${_cinder_line}" ] && continue
    _cinder_expected="$(echo "${_cinder_line}" | awk '{print $1}')"
    # Strip leading "<32-hex><spaces>" preserving spaces in filenames (e.g. "Welcome to CinderOS.epub")
    _cinder_rel="$(echo "${_cinder_line}" | sed 's/^[0-9a-fA-F]*[[:space:]]*//')"
    # Backwards-compat if manifest contains bare binary filename
    case "${_cinder_rel}" in
      crosspoint-kindle3|crosspoint-kindledx)
        _cinder_target="${_cinder_ext}/bin/${_cinder_rel}"
        ;;
      *)
        _cinder_target="/mnt/us/${_cinder_rel}"
        ;;
    esac
    if [ ! -f "${_cinder_target}" ]; then
      _cinder_md5_failed="Missing file ${_cinder_rel}"
      break
    fi
    _cinder_actual="$("${_cinder_md5_bin}" "${_cinder_target}" 2>/dev/null | awk '{print $1}' || true)"
    if [ -z "${_cinder_expected}" ] || [ -z "${_cinder_actual}" ] || [ "${_cinder_expected}" != "${_cinder_actual}" ]; then
      _cinder_md5_failed="MD5 mismatch for ${_cinder_rel}"
      break
    fi
    _cinder_checked=$((_cinder_checked + 1))
  done < "${_cinder_md5_file}"

  if [ -n "${_cinder_md5_failed}" ]; then
    cinder_ota_fail "${_cinder_md5_failed}"
    return 1
  fi
  if [ "${_cinder_checked}" -eq 0 ]; then
    cinder_ota_fail "Payload MD5 manifest was empty"
    return 1
  fi
  cinder_ota_log "Verified ${_cinder_checked} payload files."

  cinder_ota_progress 55

  # 5. Apply non-destructive opinionated defaults
  mkdir -p /mnt/us/.crosspoint 2>/dev/null || true
  if [ "${_cinder_family}" = "kindle3" ] && [ ! -f /mnt/us/.crosspoint/wifi_enabled.txt ]; then
    echo "0" > /mnt/us/.crosspoint/wifi_enabled.txt 2>/dev/null || true
  fi

  # Copy bundled fonts / dictionary if staged inside extension dir and not yet at root
  for _cinder_ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
    if [ -d "${_cinder_ext}/fonts/${_cinder_ff}" ] && [ ! -d "/mnt/us/fonts/${_cinder_ff}" ]; then
      mkdir -p "/mnt/us/fonts/${_cinder_ff}" 2>/dev/null || true
      cp -f "${_cinder_ext}/fonts/${_cinder_ff}/"*.ttf "/mnt/us/fonts/${_cinder_ff}/" 2>/dev/null || true
    fi
  done
  if [ -d "${_cinder_ext}/dictionaries/WordNet-English" ] && [ ! -f /mnt/us/dictionaries/WordNet-English/wordnet.idx ]; then
    mkdir -p /mnt/us/dictionaries/WordNet-English 2>/dev/null || true
    cp -f "${_cinder_ext}/dictionaries/WordNet-English/"* /mnt/us/dictionaries/WordNet-English/ 2>/dev/null || true
  fi
  if [ -f "${_cinder_ext}/books/Welcome to CinderOS.epub" ] && [ ! -f /mnt/us/.crosspoint/onboarding_done ] && [ ! -f "/mnt/us/documents/Welcome to CinderOS.epub" ]; then
    mkdir -p /mnt/us/documents 2>/dev/null || true
    cp -f "${_cinder_ext}/books/Welcome to CinderOS.epub" "/mnt/us/documents/Welcome to CinderOS.epub" 2>/dev/null || true
  fi

  # Clear stale cached ext3 binary so first boot copies the freshly installed build
  rm -f /var/local/crosspoint/crosspoint-kindle3 /var/local/crosspoint/crosspoint-kindledx 2>/dev/null || true

  # Fix NiLuJe 0.13.N linkjail unquoted ${us_binfile} so repeat browser downloads with spaces
  # (e.g. "Update_... (1).bin") never trigger U007 during future updates or stock restore.
  if [ -f /mnt/us/linkjail/bin/linkjail ]; then
    sed -i 's|kindletool convert -i \${us_binfile} 2>&1|kindletool convert -i "${us_binfile}" 2>\&1|g' \
      /mnt/us/linkjail/bin/linkjail 2>/dev/null || true
  fi

  cinder_ota_progress 75
  cinder_ota_log "Installing Parallel Boot hooks..."

  # 6. Enable Native + Early Parallel Boot (never modifies /etc/init.d/framework)
  if ! /bin/sh "${_cinder_ext}/bin/autostart-ctl.sh" enable-native; then
    cinder_ota_fail "autostart-ctl.sh enable-native failed"
    return 1
  fi

  # Restore rootfs rw state for otaup's own post-script cleanup (otaup remounts ro before reboot)
  [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot rw >/dev/null 2>&1 || true

  cinder_ota_progress 95
  sync
  cinder_ota_log "Installed! Rebooting into CinderOS..."
  cinder_ota_progress 100
  return 0
}

cinder_ota_install
_cinder_install_rc=$?
return "${_cinder_install_rc}"
