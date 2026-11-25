#!/bin/sh
# Enable or disable safe CrossPoint Reader auto-start at boot on Kindle Keyboard 3.
# Run from KUAL -> CrossPoint Reader -> Enable/Disable Auto-Start at Boot.

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)"
INIT_SCRIPT="/etc/init.d/crosspoint"
RC_LINK="/etc/rc5.d/S99crosspoint"

show_msg() {
  if command -v eips >/dev/null 2>&1; then
    eips 2 38 "                                              " 2>/dev/null || true
    eips 2 38 "$1" 2>/dev/null || true
  fi
  echo "$1"
}

case "$1" in
  enable)
    if ! command -v mntroot >/dev/null 2>&1; then
      show_msg "Error: mntroot not found"
      exit 1
    fi

    mntroot rw >/dev/null 2>&1 || {
      show_msg "Error: could not remount root rw"
      exit 1
    }

    cat > "$INIT_SCRIPT" << 'EOF'
#!/bin/sh
# CrossPoint Reader safe boot auto-start hook for Kindle Keyboard 3
case "$1" in
  start)
    if [ -f /mnt/us/extensions/crosspoint/bin/autostart.sh ]; then
      /bin/sh /mnt/us/extensions/crosspoint/bin/autostart.sh >/dev/null 2>&1 &
    fi
    ;;
  stop)
    ;;
esac
exit 0
EOF
    chmod 755 "$INIT_SCRIPT"
    ln -sf "$INIT_SCRIPT" "$RC_LINK"
    sync
    mntroot ro >/dev/null 2>&1 || true

    rm -f "$EXTDIR/disable_autostart"
    touch "$EXTDIR/autostart"
    sync
    show_msg "CrossPoint Auto-Start: ENABLED (next reboot)"
    ;;

  disable)
    rm -f "$EXTDIR/autostart"
    if command -v mntroot >/dev/null 2>&1; then
      mntroot rw >/dev/null 2>&1 || true
      rm -f "$RC_LINK" "$INIT_SCRIPT"
      sync
      mntroot ro >/dev/null 2>&1 || true
    fi
    sync
    show_msg "CrossPoint Auto-Start: DISABLED"
    ;;

  *)
    show_msg "Usage: autostart-ctl.sh {enable|disable}"
    exit 1
    ;;
esac
