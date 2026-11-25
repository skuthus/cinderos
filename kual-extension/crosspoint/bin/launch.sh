#!/bin/sh
# CrossPoint Reader launcher for Amazon Kindle Keyboard (3rd Generation)
# Supports KUAL launch, safe boot auto-start (--framework-stop --boot),
# and real hardware suspend-to-RAM sleep/wake via Kindle 3 powerd (exit code 42).

# Resolve real extension directory before re-executing from /var/tmp
SCRIPT_DIR="$(CDPATH='' cd "$(dirname "$0")" && pwd -P)"
export CROSSPOINT_EXTDIR="${CROSSPOINT_EXTDIR:-$(CDPATH='' cd "$SCRIPT_DIR/.." && pwd -P)}"

# Re-execute a copy from /var/tmp so /mnt/us (vfat+fuse) never holds this script open
if [ "$(dirname "$0")" != "/var/tmp" ]; then
  cp -pf "$0" /var/tmp/crosspoint-launch.sh
  chmod 755 /var/tmp/crosspoint-launch.sh
  exec /var/tmp/crosspoint-launch.sh "$@"
fi

EXTDIR="$CROSSPOINT_EXTDIR"
BIN="$EXTDIR/bin/crosspoint-kindle3"
LOGFILE="$EXTDIR/crosspoint.log"
PIDFILE="/var/tmp/crosspoint.pid"

DEBUG=0
STOP_FRAMEWORK=0
FROM_BOOT=0
for arg in "$@"; do
  case "$arg" in
    --debug)
      DEBUG=1
      ;;
    --normal-polarity)
      export CROSSPOINT_K3_FB_POLARITY=normal
      ;;
    --framework-stop)
      STOP_FRAMEWORK=1
      ;;
    --boot)
      FROM_BOOT=1
      ;;
  esac
done

# Prevent duplicate concurrent instances
if [ -f "$PIDFILE" ]; then
  OLDPID="$(cat "$PIDFILE" 2>/dev/null || true)"
  if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
    exit 0
  fi
fi
echo $$ > "$PIDFILE"

logmsg() {
  if [ "$DEBUG" -eq 1 ]; then
    echo "[K3-LAUNCH] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$LOGFILE"
  fi
}

if [ ! -f "$BIN" ]; then
  echo "CrossPoint binary not found: $BIN" >&2
  rm -f "$PIDFILE" /var/tmp/crosspoint-launch.sh 2>/dev/null || true
  exit 1
fi

# Unlock Kindle 3 keypad & fiveway controllers
[ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
[ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true

# KUAL Kindlet spawns child commands at nice 5; wait briefly for KUAL's button
# dispatch to finish before pausing cvm, and restore normal scheduling priority.
if [ "$FROM_BOOT" -eq 0 ]; then
  if [ "$(nice 2>/dev/null)" = "5" ]; then
    usleep 250000 2>/dev/null || sleep 1
    renice -n -5 $$ >/dev/null 2>&1 || true
  else
    usleep 150000 2>/dev/null || true
  fi
fi

# Ensure executable binary (copy to /var/tmp only if /mnt/us lacks +x / is noexec)
RUNBIN="$BIN"
if [ ! -x "$BIN" ]; then
  cp -f "$BIN" /var/tmp/crosspoint-kindle3 && chmod 755 /var/tmp/crosspoint-kindle3 && RUNBIN="/var/tmp/crosspoint-kindle3"
fi

# Default storage root to Kindle USB drive
export CROSSPOINT_STORAGE_ROOT="${CROSSPOINT_STORAGE_ROOT:-/mnt/us}"
mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint"

CVM_STOPPED=0
FRAMEWORK_STOPPED=0
VOLUMD_STOPPED=0
SCREENSAVER_HELD=0

cleanup() {
  # Give exit chord keys a brief moment to release before resuming Kindle UI
  usleep 250000 2>/dev/null || true

  # Resume volumd so USB mass storage works again
  if [ "$VOLUMD_STOPPED" -eq 1 ]; then
    killall -CONT volumd 2>/dev/null || true
    VOLUMD_STOPPED=0
  fi

  # Re-enable screensaver / sleep daemon
  if [ "$SCREENSAVER_HELD" -eq 1 ] && command -v lipc-set-prop >/dev/null 2>&1; then
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
    SCREENSAVER_HELD=0
  fi

  # Resume cvm or restart framework cleanly
  if [ "$FRAMEWORK_STOPPED" -eq 1 ]; then
    cd / && /etc/init.d/framework start >/dev/null 2>&1 || true
    FRAMEWORK_STOPPED=0
  elif [ "$CVM_STOPPED" -eq 1 ]; then
    killall -CONT cvm 2>/dev/null || true
    CVM_STOPPED=0
    # Ask Kindle 3 framework to repaint the screen (double Menu key via /proc/keypad)
    if [ -w /proc/keypad ]; then
      echo 'send 139' > /proc/keypad 2>/dev/null || true
      echo 'send 139' > /proc/keypad 2>/dev/null || true
    fi
  fi

  # Clean up /var/tmp files
  if [ "$RUNBIN" = "/var/tmp/crosspoint-kindle3" ]; then
    rm -f /var/tmp/crosspoint-kindle3 2>/dev/null || true
  fi
  rm -f "$PIDFILE" /var/tmp/crosspoint-launch.sh 2>/dev/null || true
}

trap cleanup EXIT INT TERM

# Start fresh debug log on launch
if [ "$DEBUG" -eq 1 ]; then
  : > "$LOGFILE"
  logmsg "starting (stop_fw=$STOP_FRAMEWORK from_boot=$FROM_BOOT)"
fi

# Prevent Kindle's powerd idle screensaver while CrossPoint is actively running
if command -v lipc-set-prop >/dev/null 2>&1; then
  lipc-set-prop com.lab126.powerd preventScreenSaver 1 2>/dev/null && SCREENSAVER_HELD=1
fi

# Pause Amazon's framework (or stop it completely if --framework-stop requested)
if [ "$STOP_FRAMEWORK" -eq 1 ] && [ -x /etc/init.d/framework ]; then
  trap "" TERM
  /etc/init.d/framework stop >/dev/null 2>&1 && FRAMEWORK_STOPPED=1
  trap cleanup EXIT INT TERM
  # Safety fallback if cvm lingered during boot
  if pidof cvm >/dev/null 2>&1; then
    killall -STOP cvm 2>/dev/null && CVM_STOPPED=1
  fi
elif pidof cvm >/dev/null 2>&1; then
  killall -STOP cvm 2>/dev/null && CVM_STOPPED=1
fi

# Pause volumd so plugging in USB does not unmount /mnt/us while CrossPoint is open
if pidof volumd >/dev/null 2>&1; then
  killall -STOP volumd 2>/dev/null && VOLUMD_STOPPED=1
fi

cd "$CROSSPOINT_STORAGE_ROOT" || exit 1

# Enter real Kindle 3 hardware suspend-to-RAM via powerd, preserving CrossPoint's
# rendered book-cover sleep screen on /dev/fb0, and block until hardware wake.
do_hardware_sleep() {
  sync
  usleep 300000 2>/dev/null || true

  if command -v lipc-set-prop >/dev/null 2>&1 && pidof powerd >/dev/null 2>&1; then
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
    SCREENSAVER_HELD=0

    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "powerd state before sleep: $PSTATE"

    # Only press virtual power button if powerd is not already in screenSaver/suspend
    case "$PSTATE" in
      *[Ss]creen*[Ss]aver*|*[Ss]uspend*)
        ;;
      *)
        if command -v powerd_test >/dev/null 2>&1; then
          powerd_test -p >/dev/null 2>&1 || true
        else
          lipc-set-prop -i com.lab126.powerd powerButton 1 2>/dev/null || true
        fi
        usleep 250000 2>/dev/null || true
        ;;
    esac

    # Re-check powerd state right before blocking so a rapid wake is never missed
    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "powerd state entering wait: $PSTATE"
    case "$PSTATE" in
      *[Aa]ctive*)
        ;;
      *)
        if command -v lipc-wait-event >/dev/null 2>&1; then
          lipc-wait-event com.lab126.powerd outOfScreenSaver >/dev/null 2>&1 || sleep 2
        else
          echo mem > /sys/power/state 2>/dev/null || sleep 2
        fi
        ;;
    esac

    logmsg "woke from hardware sleep"
    lipc-set-prop com.lab126.powerd preventScreenSaver 1 2>/dev/null && SCREENSAVER_HELD=1
  else
    logmsg "powerd/lipc unavailable; using direct /sys/power/state mem"
    echo mem > /sys/power/state 2>/dev/null || sleep 2
  fi

  # Unlock keypad & fiveway after resume and let wake key bounce settle
  [ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
  [ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true
  usleep 150000 2>/dev/null || true
}

# Main run / sleep-wake loop:
#   exit 42 -> real hardware suspend-to-RAM, then relaunch straight back into book
#   exit 0  -> clean quit back to Kindle OS / KUAL
#   other   -> crash/error -> exit cleanly back to Kindle OS (never bootloop!)
while true; do
  if [ "$DEBUG" -eq 1 ]; then
    "$RUNBIN" >> "$LOGFILE" 2>&1
    RC=$?
  else
    "$RUNBIN" >/dev/null 2>&1
    RC=$?
  fi

  logmsg "crosspoint exited with rc=$RC"

  if [ "$RC" -eq 42 ]; then
    do_hardware_sleep
    continue
  fi

  break
done
