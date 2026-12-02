#!/bin/sh
# Enable or disable CrossPoint Reader Native Boot & Early Parallel Boot on Kindle Keyboard 3.
# Run from KUAL -> CrossPoint Reader, or from CrossPoint Settings -> General -> Parallel Boot.
#
# Design principles:
#   - NEVER modifies /etc/init.d/framework or disables any stock /etc/rc5.d/ service
#     (so powerd sleep and volumd USB remain 100% stock & rock-solid).
#   - Native Boot swaps /etc/rc5.d/S<NN>framework -> /etc/init.d/crosspoint-boot.
#   - Early Parallel Boot adds /etc/rc5.d/S01crosspoint-early -> /etc/init.d/crosspoint-early
#     so CrossPoint launches at the very start of rc5.d (~15-18s earlier) while 100% stock
#     S02..S94 services (dbus, powerd, cmd, volumd) finish booting quietly in the background.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)"
WRAPPER_SCRIPT="/etc/init.d/crosspoint-boot"
EARLY_SCRIPT="/etc/init.d/crosspoint-early"
EARLY_RC="/etc/rc5.d/S01crosspoint-early"
ORIG_RECORD="/etc/crosspoint-boot.orig"
SLIM_BACKUP_DIR="/etc/rc5.d.crosspoint-disabled"
LEGACY_INIT="/etc/init.d/crosspoint"
LEGACY_RC="/etc/rc5.d/S99crosspoint"

show_msg() {
  if has_cmd eips; then
    eips 2 38 "                                              " 2>/dev/null || true
    eips 2 38 "$1" 2>/dev/null || true
  fi
  echo "$1"
}

detect_framework_link() {
  if [ -f "$ORIG_RECORD" ]; then
    _saved="$(cat "$ORIG_RECORD" 2>/dev/null || true)"
    if [ -n "$_saved" ] && [ -L "/etc/rc5.d/$_saved" ]; then
      echo "$_saved"
      return 0
    fi
  fi
  for _f in /etc/rc5.d/S*framework; do
    if [ -L "$_f" ]; then
      basename "$_f"
      return 0
    fi
  done
  return 1
}

install_wrapper_script() {
  cat > "$WRAPPER_SCRIPT" << 'EOF'
#!/bin/sh
# Native boot wrapper for CrossPoint Reader on Kindle Keyboard 3.
# Replaces /etc/rc5.d/S<NN>framework symlink; /etc/init.d/framework stays untouched.
case "$1" in
  start)
    if [ -f /mnt/us/extensions/crosspoint/native_boot ] \
       && [ ! -f /mnt/us/extensions/crosspoint/disable_autostart ] \
       && [ -f /mnt/us/extensions/crosspoint/bin/native-boot.sh ] \
       && { [ -f /mnt/us/extensions/crosspoint/bin/crosspoint-kindledx ] || [ -f /mnt/us/extensions/crosspoint/bin/crosspoint-kindle3 ]; }; then
      # Signal early-boot launch.sh that stock rc5.d (dbus, powerd, cmd, volumd) is ready
      touch /var/tmp/crosspoint-rc5-ready 2>/dev/null || true
      # If S01crosspoint-early already launched CrossPoint, avoid touching einkfb/progressbar
      _pid="$(cat /var/tmp/crosspoint.pid 2>/dev/null || true)"
      if [ -n "$_pid" ] && kill -0 "$_pid" 2>/dev/null; then
        exit 0
      fi
      [ -f /etc/rc.d/functions ] && . /etc/rc.d/functions
      platform_startup_end >/dev/null 2>&1 || true
      [ -n "${FRAMEWORK_STARTED:-}" ] && echo 1 > "${FRAMEWORK_STARTED}" 2>/dev/null || true
      [ -f /sys/devices/platform/eink_fb.0/progressbar ] && echo 101 > /sys/devices/platform/eink_fb.0/progressbar 2>/dev/null || true
      /bin/sh /mnt/us/extensions/crosspoint/bin/native-boot.sh >/dev/null 2>&1 &
      exit 0
    else
      exec /etc/init.d/framework start
    fi
    ;;
  *)
    exec /etc/init.d/framework "$@"
    ;;
esac
EOF
  chmod 755 "$WRAPPER_SCRIPT"
}

install_early_script() {
  cat > "$EARLY_SCRIPT" << 'EOF'
#!/bin/sh
# Early Parallel Boot hook for CrossPoint Reader on Kindle Keyboard 3.
# Runs at /etc/rc5.d/S01crosspoint-early right after rcS.d mounts /mnt/us & /dev/fb0,
# launching CrossPoint in parallel while 100% stock rc5.d services boot in the background.
case "$1" in
  start)
    if [ -f /mnt/us/extensions/crosspoint/native_boot ] \
       && [ ! -f /mnt/us/extensions/crosspoint/disable_autostart ] \
       && [ -f /mnt/us/extensions/crosspoint/bin/native-boot.sh ] \
       && { [ -f /mnt/us/extensions/crosspoint/bin/crosspoint-kindledx ] || [ -f /mnt/us/extensions/crosspoint/bin/crosspoint-kindle3 ]; }; then
      # Suppress Kindle boot progressbar immediately so S02..S98 never paint over CrossPoint
      [ -f /etc/rc.d/functions ] && . /etc/rc.d/functions
      platform_startup_end >/dev/null 2>&1 || true
      [ -n "${FRAMEWORK_STARTED:-}" ] && echo 1 > "${FRAMEWORK_STARTED}" 2>/dev/null || true
      [ -f /sys/devices/platform/eink_fb.0/progressbar ] && echo 101 > /sys/devices/platform/eink_fb.0/progressbar 2>/dev/null || true
      /bin/sh /mnt/us/extensions/crosspoint/bin/native-boot.sh --early >/dev/null 2>&1 &
    fi
    exit 0
    ;;
esac
exit 0
EOF
  chmod 755 "$EARLY_SCRIPT"
  ln -sf "$EARLY_SCRIPT" "$EARLY_RC"
}

restore_slim_links_rw() {
  if [ -d "$SLIM_BACKUP_DIR" ]; then
    for _f in "$SLIM_BACKUP_DIR"/S*; do
      [ -L "$_f" ] || [ -f "$_f" ] || continue
      _base="$(basename "$_f")"
      mv -f "$_f" "/etc/rc5.d/$_base" 2>/dev/null || true
    done
    rmdir "$SLIM_BACKUP_DIR" 2>/dev/null || rm -rf "$SLIM_BACKUP_DIR" 2>/dev/null || true
  fi
}

case "$1" in
  enable-native|enable)
    if ! has_cmd mntroot; then
      show_msg "Error: mntroot not found"
      exit 1
    fi
    if [ ! -x /etc/init.d/framework ]; then
      show_msg "Error: /etc/init.d/framework missing"
      exit 1
    fi
    if [ ! -f "$EXTDIR/bin/native-boot.sh" ] || { [ ! -f "$EXTDIR/bin/crosspoint-kindledx" ] && [ ! -f "$EXTDIR/bin/crosspoint-kindle3" ]; }; then
      show_msg "Error: CrossPoint files missing"
      exit 1
    fi

    ORIG_LINK="$(detect_framework_link || true)"
    if [ -z "$ORIG_LINK" ]; then
      show_msg "Error: S*framework not found in rc5.d"
      exit 1
    fi

    mntroot rw >/dev/null 2>&1 || {
      show_msg "Error: could not remount root rw"
      exit 1
    }

    restore_slim_links_rw
    echo "$ORIG_LINK" > "$ORIG_RECORD"
    install_wrapper_script
    install_early_script

    rm -f "$LEGACY_RC" "$LEGACY_INIT"
    ln -sf "$WRAPPER_SCRIPT" "/etc/rc5.d/$ORIG_LINK"

    sync
    mntroot ro >/dev/null 2>&1 || true

    rm -f "$EXTDIR/disable_autostart" "$EXTDIR/autostart"
    touch "$EXTDIR/native_boot"
    sync
    show_msg "CrossPoint Native + Parallel Boot: ENABLED"
    ;;

  enable-early)
    if ! has_cmd mntroot; then
      show_msg "Error: mntroot not found"
      exit 1
    fi
    if [ ! -f "$EXTDIR/native_boot" ]; then
      "$0" enable-native || exit 1
      exit 0
    fi
    mntroot rw >/dev/null 2>&1 || {
      show_msg "Error: could not remount root rw"
      exit 1
    }
    restore_slim_links_rw
    install_wrapper_script
    install_early_script
    sync
    mntroot ro >/dev/null 2>&1 || true
    show_msg "Parallel Boot (S01): ENABLED"
    ;;

  disable-early)
    if ! has_cmd mntroot; then
      show_msg "Error: mntroot not found"
      exit 1
    fi
    mntroot rw >/dev/null 2>&1 || {
      show_msg "Error: could not remount root rw"
      exit 1
    }
    rm -f "$EARLY_RC" "$EARLY_SCRIPT"
    sync
    mntroot ro >/dev/null 2>&1 || true
    show_msg "Parallel Boot (S01): DISABLED"
    ;;

  disable-slim)
    if has_cmd mntroot; then
      mntroot rw >/dev/null 2>&1 || true
      restore_slim_links_rw
      sync
      mntroot ro >/dev/null 2>&1 || true
    fi
    show_msg "Stock rc5.d restored"
    ;;

  disable|uninstall|uninstall-full|uninstall-factory)
    rm -f "$EXTDIR/native_boot" "$EXTDIR/autostart"

    if has_cmd mntroot; then
      mntroot rw >/dev/null 2>&1 || true

      restore_slim_links_rw

      ORIG_LINK="S95framework"
      if [ -f "$ORIG_RECORD" ]; then
        _saved="$(cat "$ORIG_RECORD" 2>/dev/null || true)"
        [ -n "$_saved" ] && ORIG_LINK="$_saved"
      fi

      if [ -x /etc/init.d/framework ]; then
        ln -sf ../init.d/framework "/etc/rc5.d/$ORIG_LINK"
      fi

      rm -f "$EARLY_RC" "$EARLY_SCRIPT" "$WRAPPER_SCRIPT" "$ORIG_RECORD" "$LEGACY_RC" "$LEGACY_INIT"
      rm -rf /var/local/crosspoint 2>/dev/null || true

      if [ "$1" = "uninstall-factory" ]; then
        # Cleanly remove NiLuJe 0.13.N jailbreak (identical to official K3/DXG uninstallers)
        rm -f /etc/uks/pubhackkey01.pem 2>/dev/null || true
        if grep -q "^fsp /etc/uks/pubprodkey01.pem" /proc/mounts 2>/dev/null; then
          umount -l /etc/uks/pubprodkey01.pem 2>/dev/null || true
        fi
        rm -f /etc/rc5.d/S64linkjail /etc/rc3.d/K09linkjail /etc/init.d/linkjail 2>/dev/null || true
      fi

      sync
      mntroot ro >/dev/null 2>&1 || true
    fi

    if [ "$1" = "uninstall-full" ] || [ "$1" = "uninstall-factory" ]; then
      cd / 2>/dev/null || true
      [ -d "$EXTDIR" ] && rm -rf "$EXTDIR" 2>/dev/null || true
    fi
    if [ "$1" = "uninstall-factory" ]; then
      [ -d /mnt/us/linkjail ] && rm -rf /mnt/us/linkjail 2>/dev/null || true
    fi

    sync
    show_msg "Stock Kindle OS restored"
    ;;

  *)
    show_msg "Usage: autostart-ctl.sh {enable-native|enable-early|disable-early|disable|uninstall|uninstall-full|uninstall-factory}"
    exit 1
    ;;
esac
