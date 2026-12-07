#!/bin/sh
# Enable, disable, or check CinderOS Native Boot on Kindle Paperwhite 2012 (Upstart).
# Automatically disables Primer/KOReader autostart (/etc/upstart/koreader-autostart.conf)
# when enabled so the two never race at boot; cleanly reversible.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

EXTDIR="${CINDER_EXTDIR:-$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)}"
JOB_SRC="$EXTDIR/crosspoint-autostart.conf"
JOB_DST="/etc/upstart/crosspoint-autostart.conf"
PRIMER_DST="/etc/upstart/koreader-autostart.conf"
PRIMER_MARKER="$EXTDIR/.primer_was_enabled"

# Re-execute full uninstall from /var/tmp so no open script fd or cwd holds
# $EXTDIR/bin busy on FUSE/vfat when rm -rf "$EXTDIR" runs.
case "$1" in
  uninstall-full|uninstall-factory)
    if [ "$(dirname "$0")" != "/var/tmp" ]; then
      if cp -f "$0" /var/tmp/cinder-autostart-ctl.sh 2>/dev/null && chmod 755 /var/tmp/cinder-autostart-ctl.sh 2>/dev/null; then
        export CINDER_EXTDIR="$EXTDIR"
        cd / || true
        exec /bin/sh /var/tmp/cinder-autostart-ctl.sh "$@"
      fi
    elif [ -z "${CINDER_EXTDIR:-}" ]; then
      echo "CinderOS: CINDER_EXTDIR missing in /var/tmp re-exec" >&2
      exit 1
    fi
    if [ "$0" = "/var/tmp/cinder-autostart-ctl.sh" ]; then
      trap 'rm -f /var/tmp/cinder-autostart-ctl.sh 2>/dev/null || true' EXIT
    fi
    ;;
esac

say() {
  if [ -x /mnt/us/koreader/fbink ]; then
    /mnt/us/koreader/fbink -qpm -y -6 "$1" 2>/dev/null || true
  elif has_cmd eips; then
    eips 1 38 "                                              " 2>/dev/null || true
    eips 1 38 "$1" 2>/dev/null || true
  fi
  echo "$1"
}

rootfs_rw() {
  if has_cmd mntroot; then
    mntroot rw >/dev/null 2>&1 && return 0
  fi
  mount -o rw,remount / >/dev/null 2>&1
}

rootfs_ro() {
  if has_cmd mntroot; then
    mntroot ro >/dev/null 2>&1 && return 0
  fi
  mount -o ro,remount / >/dev/null 2>&1 || true
}

case "$1" in
  enable|enable-native|enable-early)
    if [ ! -f "$JOB_SRC" ] || [ ! -f "$EXTDIR/bin/crosspoint-pw1" ]; then
      say "CrossPoint: missing files"
      exit 1
    fi
    if ! rootfs_rw; then
      say "CrossPoint: failed to remount root rw"
      exit 1
    fi

    # Disable Primer's Upstart autostart if installed so they don't race at boot.
    if [ -e "$PRIMER_DST" ]; then
      rm -f "$PRIMER_DST"
      touch "$PRIMER_MARKER"
    fi

    cp -f "$JOB_SRC" "$JOB_DST" && chmod 644 "$JOB_DST"
    sync
    rootfs_ro

    rm -f "$EXTDIR/disable_autostart"
    touch "$EXTDIR/native_boot"
    sync
    if [ -f "$JOB_DST" ]; then
      say "CrossPoint Native Boot: ENABLED (Primer disabled)"
    else
      say "CrossPoint Native Boot: install FAILED"
      exit 1
    fi
    ;;

  disable|disable-early)
    rm -f "$EXTDIR/native_boot" "$EXTDIR/native_boot_trial" /mnt/us/DONT_START_FRAMEWORK
    if rootfs_rw; then
      rm -f "$JOB_DST"
      sync
      rootfs_ro
    fi
    sync
    if [ -e "$JOB_DST" ]; then
      say "CrossPoint Native Boot: remove FAILED"
      exit 1
    fi
    say "CrossPoint Native Boot: DISABLED (stock boot)"
    ;;

  # Settings -> System -> Reset & Uninstall (same subcommands as the Kindle Keyboard 3 build).
  # Books, notes, fonts and the jailbreak are always kept.
  uninstall|uninstall-full|uninstall-factory)
    rm -f "$EXTDIR/native_boot" "$EXTDIR/native_boot_trial" /mnt/us/DONT_START_FRAMEWORK
    if rootfs_rw; then
      rm -f "$JOB_DST" || true
      sync
      rootfs_ro
    fi
    if [ -e "$JOB_DST" ] || [ -L "$JOB_DST" ]; then
      say "CinderOS: failed to remove $JOB_DST"
      exit 1
    fi
    rm -rf /var/local/cinderos 2>/dev/null || true
    if [ "$1" != "uninstall" ]; then
      case "$EXTDIR" in
        ""|/|/var|/mnt|/mnt/us|/etc|/etc/*|/usr|/usr/*|/bin|/sbin)
          say "CinderOS: refusing unsafe EXTDIR '$EXTDIR'"
          exit 1
          ;;
      esac
      # Leave the running launcher's /var/tmp copies alone; only the userstore folder goes.
      cd / || true
      rm -rf "$EXTDIR"
    fi
    sync
    echo "CinderOS: $1 done (jailbreak kept)"
    ;;

  status)
    if [ ! -e "$JOB_DST" ] || [ ! -f "$EXTDIR/native_boot" ]; then
      say "CrossPoint Native Boot: OFF"
    elif [ -e "$EXTDIR/disable_autostart" ]; then
      say "CrossPoint Native Boot: PAUSED (disable_autostart)"
    else
      say "CrossPoint Native Boot: ON"
    fi
    ;;

  *)
    say "Usage: autostart-ctl.sh {enable|disable|status|uninstall|uninstall-full}"
    exit 1
    ;;
esac
