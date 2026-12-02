#!/bin/sh
# CinderOS OTA v1 Uninstaller Script (packaged into Update_cinderos_*_uninstall.bin)
#
# 100% self-contained: cleanly restores stock Kindle boot even if
# /mnt/us/extensions/crosspoint was already removed over USB.
# NEVER deletes user books (/mnt/us/documents), /mnt/us/notes, or My Clippings.txt.
#
# IMPORTANT: Amazon's legacy OTA updater (`otaup`) SOURCES this script.
# Always finish with `return`, NEVER `exit`.

cinder_ota_unlog() {
  _cinder_msg="$1"
  echo "[CinderOS-OTA-Uninstall] ${_cinder_msg}"
  if [ -x /usr/sbin/eips ]; then
    /usr/sbin/eips 2 38 "                                              " 2>/dev/null || true
    /usr/sbin/eips 2 38 "CinderOS: ${_cinder_msg}" 2>/dev/null || true
  fi
}

cinder_ota_unprogress() {
  if type update_progressbar >/dev/null 2>&1; then
    update_progressbar "$1" 2>/dev/null || true
  elif type otautils_update_progressbar >/dev/null 2>&1; then
    otautils_update_progressbar 2>/dev/null || true
  fi
}

cinder_ota_uninstall() {
  _cinder_ext="/mnt/us/extensions/crosspoint"
  _cinder_orig_record="/etc/crosspoint-boot.orig"
  _cinder_slim_dir="/etc/rc5.d.crosspoint-disabled"
  _cinder_orig_link="S95framework"

  cinder_ota_unprogress 15
  cinder_ota_unlog "Restoring stock Kindle boot..."

  # Ensure rootfs is writable during cleanup
  [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot rw >/dev/null 2>&1 || true

  # 1. Restore any legacy slimmed rc5.d symlinks if ever present
  if [ -d "${_cinder_slim_dir}" ]; then
    for _cinder_f in "${_cinder_slim_dir}"/S*; do
      [ -L "${_cinder_f}" ] || [ -f "${_cinder_f}" ] || continue
      _cinder_base="$(basename "${_cinder_f}")"
      mv -f "${_cinder_f}" "/etc/rc5.d/${_cinder_base}" 2>/dev/null || true
    done
    rmdir "${_cinder_slim_dir}" 2>/dev/null || rm -rf "${_cinder_slim_dir}" 2>/dev/null || true
  fi

  cinder_ota_unprogress 40

  # 2. Restore stock /etc/rc5.d/S*framework -> ../init.d/framework
  if [ -f "${_cinder_orig_record}" ]; then
    _cinder_saved="$(cat "${_cinder_orig_record}" 2>/dev/null || true)"
    [ -n "${_cinder_saved}" ] && _cinder_orig_link="${_cinder_saved}"
  else
    for _cinder_f in /etc/rc5.d/S*framework; do
      if [ -L "${_cinder_f}" ]; then
        _cinder_orig_link="$(basename "${_cinder_f}")"
        break
      fi
    done
  fi

  if [ -x /etc/init.d/framework ]; then
    ln -sf ../init.d/framework "/etc/rc5.d/${_cinder_orig_link}"
  fi

  cinder_ota_unprogress 60

  # 3. Remove all CinderOS rootfs boot hooks and ext3 binary cache
  rm -f \
    /etc/rc5.d/S01crosspoint-early \
    /etc/init.d/crosspoint-early \
    /etc/init.d/crosspoint-boot \
    /etc/crosspoint-boot.orig \
    /etc/rc5.d/S99crosspoint \
    /etc/init.d/crosspoint \
    2>/dev/null || true

  rm -rf /var/local/crosspoint 2>/dev/null || true

  cinder_ota_unprogress 80

  # 4. Remove USB boot trigger flags (and extension folder ONLY if requested)
  if [ -d "${_cinder_ext}" ]; then
    rm -f "${_cinder_ext}/native_boot" "${_cinder_ext}/autostart" 2>/dev/null || true
    if [ "${_cinder_remove_ext:-0}" = "1" ] || [ -f "${_cinder_ext}/.remove_on_uninstall" ]; then
      rm -rf "${_cinder_ext}" 2>/dev/null || true
    fi
  fi

  sync
  # Leave rootfs rw for otaup's final cleanup before reboot
  [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot rw >/dev/null 2>&1 || true

  cinder_ota_unlog "Stock Kindle OS restored! Rebooting..."
  cinder_ota_unprogress 100
  return 0
}

cinder_ota_uninstall
_cinder_uninstall_rc=$?
return "${_cinder_uninstall_rc}"
