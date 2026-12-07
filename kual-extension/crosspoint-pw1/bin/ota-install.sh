#!/bin/sh
# CinderOS 1-step OTA installer for Amazon Kindle Paperwhite 2012 (FW 5.x, jailbroken).
#
# Packaged by scripts/build-pw1-installer.sh as install.sh inside a jailbreak-key-signed
# OTA v2 Update_cinderos_pw1_install.bin, next to cinderos-payload.tar.gz. Drop the .bin on
# the Kindle drive root and run Settings -> Update Your Kindle.
#
# What it does:
#   1. Refuses to run on anything but a Paperwhite 1 (serial prefix check, fail closed).
#   2. Saves a read-only hardware report to /mnt/us/cinderos-pw1-inspect.log.
#   3. Unpacks CinderOS into /mnt/us/extensions/crosspoint (+ fonts, dictionary, welcome book).
#   4. Installs /etc/upstart/crosspoint-autostart.conf and arms a ONE-SHOT trial boot:
#      the next boot starts CinderOS once; launch.sh only promotes it to permanent
#      Native Boot after CinderOS has run cleanly, so a broken first boot falls back to
#      the stock Kindle UI on the following reboot.
# Stock Amazon Upstart jobs are never modified. Variables are prefixed _cinder_ because
# Amazon's updater may source this script.

cinder_log() {
  echo "[CinderOS-OTA] $1"
  echo "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo boot) $1" >> "${_cinder_log_file:-/mnt/us/cinderos-ota.log}" 2>/dev/null || true
  if [ -x /usr/sbin/eips ]; then
    /usr/sbin/eips 1 36 "                                                " 2>/dev/null || true
    /usr/sbin/eips 1 36 "CinderOS: $1" 2>/dev/null || true
  fi
}

cinder_progress() {
  if type update_progressbar >/dev/null 2>&1; then
    update_progressbar "$1" >/dev/null 2>&1 || true
  fi
}

# Pure POSIX /bin/sh MD5 verification (PW1 BusyBox md5sum lacks -c).
cinder_verify_md5() {
  _cinder_v_file="$1"
  _cinder_v_bin="$2"
  _cinder_v_root="${3:-/mnt/us}"
  _cinder_checked=0
  _cinder_failed=0
  _cinder_fail_first=""

  if [ ! -r "${_cinder_v_file}" ]; then
    cinder_log "ERROR: unreadable payload checksum manifest"
    return 1
  fi

  while IFS= read -r _cinder_line || [ -n "${_cinder_line}" ]; do
    [ -n "${_cinder_line}" ] || continue
    _cinder_checked=$((_cinder_checked + 1))

    _cinder_exp="${_cinder_line%% *}"
    _cinder_valid_exp=0
    case "${_cinder_exp}" in
      ''|*[!0-9a-fA-F]*) ;;
      *)
        if [ "${#_cinder_exp}" -eq 32 ]; then
          _cinder_valid_exp=1
        fi
        ;;
    esac

    _cinder_rel="${_cinder_line}"
    if [ "${_cinder_valid_exp}" -eq 1 ]; then
      case "${_cinder_line}" in
        "${_cinder_exp}  "*)
          _cinder_rel="${_cinder_line#*  }"
          _cinder_rel="${_cinder_rel#[*]}"
          ;;
        "${_cinder_exp} "[*]*)
          _cinder_rel="${_cinder_line#* [*]}"
          ;;
      esac
    fi

    if [ "${_cinder_valid_exp}" -ne 1 ] || [ "${_cinder_rel}" = "${_cinder_line}" ] || [ -z "${_cinder_rel}" ]; then
      if [ "${_cinder_failed}" -lt 10 ]; then
        cinder_log "md5: INVALID ${_cinder_line}"
      fi
      [ -z "${_cinder_fail_first}" ] && _cinder_fail_first="invalid entry"
      _cinder_failed=$((_cinder_failed + 1))
      continue
    fi

    case "${_cinder_rel}" in
      /*|*..*)
        if [ "${_cinder_failed}" -lt 10 ]; then
          cinder_log "md5: INVALID PATH ${_cinder_rel}"
        fi
        [ -z "${_cinder_fail_first}" ] && _cinder_fail_first="invalid path: ${_cinder_rel}"
        _cinder_failed=$((_cinder_failed + 1))
        continue
        ;;
    esac

    if [ ! -f "${_cinder_v_root}/${_cinder_rel}" ]; then
      if [ "${_cinder_failed}" -lt 10 ]; then
        cinder_log "md5: MISSING ${_cinder_rel}"
      fi
      [ -z "${_cinder_fail_first}" ] && _cinder_fail_first="MISSING ${_cinder_rel}"
      _cinder_failed=$((_cinder_failed + 1))
      continue
    fi

    _cinder_out="$("${_cinder_v_bin}" "${_cinder_v_root}/${_cinder_rel}" 2>/dev/null || true)"
    _cinder_act="${_cinder_out%% *}"
    if [ "${_cinder_act}" != "${_cinder_exp}" ]; then
      if [ "${_cinder_failed}" -lt 10 ]; then
        cinder_log "md5: MISMATCH ${_cinder_rel}"
      fi
      [ -z "${_cinder_fail_first}" ] && _cinder_fail_first="MISMATCH ${_cinder_rel}"
      _cinder_failed=$((_cinder_failed + 1))
    fi
  done < "${_cinder_v_file}"

  if [ "${_cinder_checked}" -eq 0 ]; then
    cinder_log "ERROR: payload checksum manifest is empty"
    return 1
  fi
  if [ "${_cinder_failed}" -gt 0 ]; then
    cinder_log "ERROR: payload checksum failed (${_cinder_failed}/${_cinder_checked}; first: ${_cinder_fail_first})"
    return 1
  fi

  cinder_log "Verified ${_cinder_checked} payload files"
  return 0
}

cinder_install_pw1() {
  _cinder_ext="/mnt/us/extensions/crosspoint"
  _cinder_job="/etc/upstart/crosspoint-autostart.conf"
  _cinder_state="/var/local/cinderos"

  cinder_progress 5
  cinder_log "Starting Paperwhite installer"

  _cinder_prefix="$(cut -c1-4 /proc/usid 2>/dev/null || true)"
  case "${_cinder_prefix}" in
    B024|B01B|B01C|B01D|B01F|B020) ;;
    "")
      cinder_log "ERROR: cannot read /proc/usid"
      return 1
      ;;
    *)
      cinder_log "ERROR: not a Paperwhite 1 (${_cinder_prefix})"
      return 1
      ;;
  esac

  _cinder_tar=""
  for _cinder_cand in ./cinderos-payload.tar.gz cinderos-payload.tar.gz; do
    [ -f "${_cinder_cand}" ] && _cinder_tar="${_cinder_cand}" && break
  done
  if [ -z "${_cinder_tar}" ]; then
    cinder_log "ERROR: payload missing from update"
    return 1
  fi

  # Stop any running CinderOS so the binary is not busy while we replace it.
  killall crosspoint-pw1 >/dev/null 2>&1 || true

  cinder_progress 20
  cinder_log "Unpacking CinderOS"
  mkdir -p /mnt/us/extensions
  _cinder_tar_err="/tmp/cinder-tar.err"
  rm -f "${_cinder_tar_err}" 2>/dev/null || true
  if ! tar -xzf "${_cinder_tar}" -C /mnt/us >/dev/null 2>"${_cinder_tar_err}"; then
    _cinder_tar_msg="$(head -n 1 "${_cinder_tar_err}" 2>/dev/null || true)"
    if [ -s "${_cinder_tar_err}" ]; then
      _cinder_err_count=0
      while IFS= read -r _cinder_err_line || [ -n "${_cinder_err_line}" ]; do
        [ -n "${_cinder_err_line}" ] || continue
        cinder_log "tar: ${_cinder_err_line}"
        _cinder_err_count=$((_cinder_err_count + 1))
        [ "${_cinder_err_count}" -ge 10 ] && break
      done < "${_cinder_tar_err}"
    fi
    rm -f "${_cinder_tar_err}" 2>/dev/null || true
    cinder_log "ERROR: failed to unpack payload${_cinder_tar_msg:+ (${_cinder_tar_msg})}"
    return 1
  fi
  rm -f "${_cinder_tar_err}" 2>/dev/null || true
  sync

  cinder_progress 45
  cinder_log "Verifying CinderOS files"
  _cinder_md5_file="${_cinder_ext}/bin/cinder-payload.md5"
  _cinder_md5_bin=""
  if [ -x /usr/bin/md5sum ]; then
    _cinder_md5_bin="/usr/bin/md5sum"
  elif [ -x /bin/md5sum ]; then
    _cinder_md5_bin="/bin/md5sum"
  elif command -v md5sum >/dev/null 2>&1; then
    _cinder_md5_bin="$(command -v md5sum)"
  fi
  if [ ! -s "${_cinder_md5_file}" ]; then
    cinder_log "ERROR: missing payload checksum manifest"
    return 1
  fi
  if [ -z "${_cinder_md5_bin}" ]; then
    cinder_log "ERROR: md5sum missing; cannot verify payload"
    return 1
  fi
  if ! cinder_verify_md5 "${_cinder_md5_file}" "${_cinder_md5_bin}" "/mnt/us"; then
    return 1
  fi

  chmod 755 "${_cinder_ext}/bin/"*.sh "${_cinder_ext}/bin/crosspoint-pw1" 2>/dev/null || true
  if [ -f "${_cinder_ext}/books/Welcome to CinderOS.epub" ] && [ ! -f "/mnt/us/documents/Welcome to CinderOS.epub" ]; then
    mkdir -p /mnt/us/documents
    cp -f "${_cinder_ext}/books/Welcome to CinderOS.epub" "/mnt/us/documents/Welcome to CinderOS.epub" 2>/dev/null || true
  fi
  sync

  cinder_progress 60
  cinder_log "Saving hardware report"
  /bin/sh "${_cinder_ext}/bin/inspect-pw1.sh" /mnt/us/cinderos-pw1-inspect.log >/dev/null 2>&1 || true

  cinder_progress 75
  cinder_log "Installing boot job"
  mount -o rw,remount / >/dev/null 2>&1 || true
  if ! cp -f "${_cinder_ext}/crosspoint-autostart.conf" "${_cinder_job}"; then
    mount -o ro,remount / >/dev/null 2>&1 || true
    cinder_log "ERROR: could not install ${_cinder_job}"
    return 1
  fi
  chmod 644 "${_cinder_job}"
  sync
  mount -o ro,remount / >/dev/null 2>&1 || true

  mkdir -p "${_cinder_state}"
  rm -f "${_cinder_state}/boot-fails" 2>/dev/null || true
  rm -f "${_cinder_ext}/disable_autostart" 2>/dev/null || true
  # Fresh installs start in trial mode; upgrades of a working Native Boot keep it permanent.
  if [ ! -f "${_cinder_ext}/native_boot" ]; then
    touch "${_cinder_ext}/native_boot_trial"
  fi
  sync

  cinder_progress 100
  cinder_log "Installed. Kindle restarts into CinderOS."
  return 0
}

cinder_install_pw1
_cinder_rc=$?
sync
return ${_cinder_rc} 2>/dev/null || exit ${_cinder_rc}
