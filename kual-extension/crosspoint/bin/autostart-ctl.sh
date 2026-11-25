#!/bin/sh
# Enable or disable CrossPoint Reader Native Boot on Kindle Keyboard 3.
# Run from KUAL -> CrossPoint Reader -> Enable/Disable Native Boot.
#
# Design principle: NEVER modifies /etc/init.d/framework.
# Only swaps the /etc/rc5.d/S<NN>framework symlink to /etc/init.d/crosspoint-boot
# and saves the exact original symlink name in /etc/crosspoint-boot.orig.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)"
WRAPPER_SCRIPT="/etc/init.d/crosspoint-boot"
ORIG_RECORD="/etc/crosspoint-boot.orig"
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

    if [ ! -f "$EXTDIR/bin/native-boot.sh" ] || [ ! -f "$EXTDIR/bin/crosspoint-kindle3" ]; then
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

    echo "$ORIG_LINK" > "$ORIG_RECORD"

    cat > "$WRAPPER_SCRIPT" << 'EOF'
#!/bin/sh
# Native boot wrapper for CrossPoint Reader on Kindle Keyboard 3.
# Replaces /etc/rc5.d/S<NN>framework symlink; /etc/init.d/framework stays untouched.
case "$1" in
  start)
    if [ -f /mnt/us/extensions/crosspoint/native_boot ] \
       && [ ! -f /mnt/us/extensions/crosspoint/disable_autostart ] \
       && [ -f /mnt/us/extensions/crosspoint/bin/native-boot.sh ] \
       && [ -f /mnt/us/extensions/crosspoint/bin/crosspoint-kindle3 ]; then
      # Signal rc so S96/S98 do not paint the boot progress bar over CrossPoint
      [ -f /etc/rc.d/functions ] && . /etc/rc.d/functions
      [ -n "${FRAMEWORK_STARTED:-}" ] && echo 1 > "${FRAMEWORK_STARTED}" 2>/dev/null || true
      [ -f /sys/devices/platform/eink_fb.0/progressbar ] && echo 101 > /sys/devices/platform/eink_fb.0/progressbar 2>/dev/null || true
      # Run handoff in background so SysV init NEVER blocks or hangs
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

    # Remove legacy S99crosspoint hook if present
    rm -f "$LEGACY_RC" "$LEGACY_INIT"

    # Point /etc/rc5.d/S<NN>framework to our wrapper
    ln -sf "$WRAPPER_SCRIPT" "/etc/rc5.d/$ORIG_LINK"

    sync
    mntroot ro >/dev/null 2>&1 || true

    rm -f "$EXTDIR/disable_autostart" "$EXTDIR/autostart"
    touch "$EXTDIR/native_boot"
    sync
    show_msg "CrossPoint Native Boot: ENABLED (next reboot)"
    ;;

  disable)
    rm -f "$EXTDIR/native_boot" "$EXTDIR/autostart"

    if has_cmd mntroot; then
      mntroot rw >/dev/null 2>&1 || true

      ORIG_LINK="S95framework"
      if [ -f "$ORIG_RECORD" ]; then
        _saved="$(cat "$ORIG_RECORD" 2>/dev/null || true)"
        [ -n "$_saved" ] && ORIG_LINK="$_saved"
      fi

      if [ -x /etc/init.d/framework ]; then
        ln -sf ../init.d/framework "/etc/rc5.d/$ORIG_LINK"
      fi

      rm -f "$WRAPPER_SCRIPT" "$ORIG_RECORD" "$LEGACY_RC" "$LEGACY_INIT"
      sync
      mntroot ro >/dev/null 2>&1 || true
    fi

    sync
    show_msg "CrossPoint Native Boot: DISABLED (stock boot)"
    ;;

  *)
    show_msg "Usage: autostart-ctl.sh {enable-native|disable}"
    exit 1
    ;;
esac
