#!/bin/sh
# Safe KUAL-only launcher for CinderOS on Kindle Paperwhite 5 / SE (FW 5.14+).
# Makes ZERO modifications to /etc, Upstart, or boot scripts.
# Always restores awesome, volumd, and pillow on exit/crash via trap, and saves
# full stdout/stderr logs to /mnt/us/extensions/crosspoint-pw5/cinderos-pw5.log.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." 2>/dev/null && pwd -P)"
BIN_SRC="$EXTDIR/bin/crosspoint-pw5"
BIN_RUN="/var/tmp/crosspoint-pw5"
RUN_LOG="/var/tmp/crosspoint-pw5.log"
FB_DUMP="/var/tmp/crosspoint-pw5-fb.dump"
OUT_LOG="$EXTDIR/cinderos-pw5.log"
LOCKFILE="/var/tmp/crosspoint-pw5.lock"

if [ -f "$LOCKFILE" ]; then
  OLD_PID="$(cat "$LOCKFILE" 2>/dev/null)"
  if [ -n "$OLD_PID" ] && kill -0 "$OLD_PID" 2>/dev/null; then
    exit 0
  fi
fi
echo "$$" > "$LOCKFILE"

PILLOW_DISABLED=0
AWESOME_STOPPED=0
VOLUMD_STOPPED=0

cleanup() {
  RC=$?
  echo "[PW5-LAUNCH] cleanup starting (rc=$RC) at $(date 2>/dev/null)" >> "$RUN_LOG" 2>&1

  if [ -f "$FB_DUMP" ] && [ -w /dev/fb0 ]; then
    cat "$FB_DUMP" > /dev/fb0 2>/dev/null || true
    rm -f "$FB_DUMP"
  fi

  if [ "$VOLUMD_STOPPED" -eq 1 ]; then
    killall -CONT volumd 2>/dev/null || true
  fi
  if [ "$AWESOME_STOPPED" -eq 1 ]; then
    killall -CONT awesome 2>/dev/null || true
  fi
  if [ "$PILLOW_DISABLED" -eq 1 ] && [ -x /usr/bin/lipc-set-prop ]; then
    /usr/bin/lipc-set-prop com.lab126.pillow disableEnablePillow enable 2>/dev/null || true
  fi

  # Trigger a clean stock UI repaint if eips or fbink is available.
  if [ -x /mnt/us/koreader/fbink ]; then
    /mnt/us/koreader/fbink -q -s -f 2>/dev/null || true
  elif [ -x /usr/sbin/eips ]; then
    /usr/sbin/eips -f '' 2>/dev/null || true
  fi

  rm -f "$BIN_RUN" "$LOCKFILE" /var/tmp/crosspoint-pw5-app.pid

  echo "[PW5-LAUNCH] cleanup complete at $(date 2>/dev/null)" >> "$RUN_LOG" 2>&1
  cp "$RUN_LOG" "$OUT_LOG" 2>/dev/null || true
  sync
}

trap cleanup EXIT INT TERM HUP

{
  echo "=== CinderOS PW5 KUAL Launch ($(date 2>/dev/null)) ==="
  echo "[PW5-LAUNCH] extdir=$EXTDIR"
  uname -a 2>/dev/null || true
  cat /etc/prettyversion.txt 2>/dev/null || true
} > "$RUN_LOG" 2>&1

if [ ! -f "$BIN_SRC" ]; then
  echo "[PW5-LAUNCH] ERROR: binary missing at $BIN_SRC" >> "$RUN_LOG" 2>&1
  exit 1
fi

cp "$BIN_SRC" "$BIN_RUN"
chmod +x "$BIN_RUN"

# Save current framebuffer so stock Kindle UI restores cleanly on exit.
if [ -r /dev/fb0 ]; then
  cat /dev/fb0 > "$FB_DUMP" 2>/dev/null || true
fi

# Give KUAL a moment to dismiss its menu before pausing Kindle UI.
usleep 350000 2>/dev/null || sleep 1

if [ -x /usr/bin/lipc-set-prop ]; then
  /usr/bin/lipc-set-prop com.lab126.pillow disableEnablePillow disable 2>/dev/null || true
  PILLOW_DISABLED=1
  usleep 250000 2>/dev/null || true
fi

if pidof awesome >/dev/null 2>&1; then
  killall -STOP awesome 2>/dev/null || true
  AWESOME_STOPPED=1
fi

if pidof volumd >/dev/null 2>&1; then
  killall -STOP volumd 2>/dev/null || true
  VOLUMD_STOPPED=1
fi

# Safe test flags:
# - CROSSPOINT_PW5_POWER_ACTION=quit: short-pressing the physical Power button cleanly exits back to Kindle OS!
# - CROSSPOINT_PW5_DEBUG_TOUCH=1: logs first 30 touch coordinates for alignment verification.
# - CROSSPOINT_K3_RADIO_APPLIED=1: leaves existing Kindle Wi-Fi state untouched during test.
export CROSSPOINT_STORAGE_ROOT="/mnt/us"
export CROSSPOINT_PW5_POWER_ACTION="quit"
export CROSSPOINT_PW5_DEBUG_TOUCH="1"
export CROSSPOINT_K3_RADIO_APPLIED="1"
export CROSSPOINT_PW5_CRASH_LOG="$EXTDIR/crash.log"

if [ "${1:-}" = "--dump-fb" ]; then
  mkdir -p /mnt/us/screenshots/frames
  export CROSSPOINT_PW5_DUMP_FB="/mnt/us/screenshots/frames/frame"
  echo "[PW5-LAUNCH] frame capture enabled -> /mnt/us/screenshots/frames/frame_*.pgm" >> "$RUN_LOG" 2>&1
fi

echo "[PW5-LAUNCH] executing $BIN_RUN ..." >> "$RUN_LOG" 2>&1
"$BIN_RUN" >> "$RUN_LOG" 2>&1
APP_RC=$?
echo "[PW5-LAUNCH] app exited with rc=$APP_RC" >> "$RUN_LOG" 2>&1
exit 0
