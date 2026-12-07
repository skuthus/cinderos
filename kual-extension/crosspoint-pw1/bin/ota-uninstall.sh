#!/bin/sh
# CinderOS OTA uninstaller for Amazon Kindle Paperwhite 2012 (FW 5.x, jailbroken).
# Packaged as install.sh inside Update_cinderos_pw1_uninstall.bin.
# Removes the CinderOS Upstart job so the Kindle boots straight to the stock UI.
# Books, notes, fonts and the jailbreak are kept. When _cinder_remove_ext=1 is prepended
# (Update_cinderos_pw1_full_uninstall.bin), the CinderOS extension folder is removed too.

cinder_log() {
  echo "[CinderOS-OTA] $1"
  echo "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo boot) $1" >> /mnt/us/cinderos-ota.log 2>/dev/null || true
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

cinder_uninstall_pw1() {
  _cinder_job="/etc/upstart/crosspoint-autostart.conf"

  cinder_progress 10
  cinder_log "Restoring stock Kindle boot"

  killall crosspoint-pw1 >/dev/null 2>&1 || true
  rm -f /mnt/us/extensions/crosspoint/native_boot /mnt/us/extensions/crosspoint/native_boot_trial 2>/dev/null || true
  # Never leave the stock UI switched off (CinderOS's fast boot sets this flag during each boot).
  rm -f /mnt/us/DONT_START_FRAMEWORK 2>/dev/null || true

  cinder_progress 30
  if [ -e "${_cinder_job}" ] || [ -L "${_cinder_job}" ]; then
    if ! { [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot rw >/dev/null 2>&1; }; then
      mount -o rw,remount / >/dev/null 2>&1 || true
    fi
    rm -f "${_cinder_job}" 2>/dev/null || true
    sync
    if ! { [ -x /usr/sbin/mntroot ] && /usr/sbin/mntroot ro >/dev/null 2>&1; }; then
      mount -o ro,remount / >/dev/null 2>&1 || true
    fi
    if [ -e "${_cinder_job}" ] || [ -L "${_cinder_job}" ]; then
      cinder_log "ERROR: could not remove /etc/upstart/crosspoint-autostart.conf"
      return 1
    fi
  fi

  cinder_progress 65
  rm -rf /var/local/cinderos 2>/dev/null || true
  if [ "${_cinder_remove_ext:-0}" = "1" ]; then
    rm -rf /mnt/us/extensions/crosspoint
    cinder_log "Removed CinderOS (books kept)"
  else
    cinder_log "Restored stock boot (CinderOS files kept)"
  fi
  sync
  cinder_progress 100
  return 0
}

cinder_uninstall_pw1
_cinder_rc=$?
return ${_cinder_rc} 2>/dev/null || exit ${_cinder_rc}
