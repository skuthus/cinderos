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

cinder_uninstall_pw1() {
  killall crosspoint-pw1 >/dev/null 2>&1 || true
  mount -o rw,remount / >/dev/null 2>&1 || true
  rm -f /etc/upstart/crosspoint-autostart.conf
  sync
  mount -o ro,remount / >/dev/null 2>&1 || true
  rm -rf /var/local/cinderos 2>/dev/null || true
  rm -f /mnt/us/extensions/crosspoint/native_boot /mnt/us/extensions/crosspoint/native_boot_trial 2>/dev/null || true
  # Never leave the stock UI switched off (CinderOS's fast boot sets this flag during each boot).
  rm -f /mnt/us/DONT_START_FRAMEWORK 2>/dev/null || true
  if [ "${_cinder_remove_ext:-0}" = "1" ]; then
    rm -rf /mnt/us/extensions/crosspoint
    cinder_log "Removed CinderOS (books kept)"
  else
    cinder_log "Restored stock boot (CinderOS files kept)"
  fi
  sync
  return 0
}

cinder_uninstall_pw1
_cinder_rc=$?
return ${_cinder_rc} 2>/dev/null || exit ${_cinder_rc}
