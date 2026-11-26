#!/bin/sh
# CrossPoint Reader native launcher for Amazon Kindle Voyage ("Icewine" / "Wario").
# Supports:
#   - Clean KUAL launch and Upstart native boot (--native-boot)
#   - Full stop of Amazon's lab126_gui while CrossPoint runs
#   - WhisperTouch PagePress bezel button re-enable (deviced fsrkeypadEnable)
#   - Real hardware suspend-to-RAM via powerd / sysfs (exit code 42) on Power button or
#     magnetic cover close, preserving CrossPoint's 300-PPI book-cover sleep screen
#   - Detached Auto-USB Drive Mode handoff (exit code 43) matching Primer's proven flow

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

SCRIPT_DIR="$(CDPATH='' cd "$(dirname "$0")" && pwd -P)"
export CROSSPOINT_EXTDIR="${CROSSPOINT_EXTDIR:-$(CDPATH='' cd "$SCRIPT_DIR/.." && pwd -P)}"

# Always re-execute from /var/tmp so /mnt/us (FUSE+vfat) has zero open file handles
# when USB Drive Mode exports the partition to a computer.
if [ "$(dirname "$0")" != "/var/tmp" ]; then
  cp -pf "$0" /var/tmp/crosspoint-voyage-launch.sh
  chmod 755 /var/tmp/crosspoint-voyage-launch.sh
  if [ -f "$SCRIPT_DIR/usb-handoff.sh" ]; then
    cp -pf "$SCRIPT_DIR/usb-handoff.sh" /var/tmp/crosspoint-usb-handoff.sh
    chmod 755 /var/tmp/crosspoint-usb-handoff.sh
  fi
  if [ -f "$SCRIPT_DIR/ssh-ctl.sh" ]; then
    cp -pf "$SCRIPT_DIR/ssh-ctl.sh" /var/tmp/crosspoint-ssh-ctl.sh
    chmod 755 /var/tmp/crosspoint-ssh-ctl.sh
  fi
  if [ -f "$SCRIPT_DIR/dropbear" ]; then
    cp -pf "$SCRIPT_DIR/dropbear" /var/tmp/crosspoint-dropbear
    chmod 755 /var/tmp/crosspoint-dropbear
  fi
  exec /var/tmp/crosspoint-voyage-launch.sh "$@"
fi

EXTDIR="$CROSSPOINT_EXTDIR"
BIN="$EXTDIR/bin/crosspoint-voyage"
RUNBIN="/var/tmp/crosspoint-voyage"
TMPLOG="/var/tmp/crosspoint-voyage.log"
LOGFILE="$EXTDIR/crosspoint-voyage.log"
PIDFILE="/var/tmp/crosspoint-voyage.pid"
LWE_PIDFILE="/var/tmp/crosspoint-voyage-lwe.pid"
HANDOFF_SCRIPT="/var/tmp/crosspoint-usb-handoff.sh"

DEBUG=0
NATIVE_BOOT=0
for arg in "$@"; do
  case "$arg" in
    --debug)
      DEBUG=1
      ;;
    --native-boot)
      NATIVE_BOOT=1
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
    echo "[KV-LAUNCH] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$TMPLOG"
  fi
}

if [ ! -f "$BIN" ]; then
  echo "CrossPoint binary not found: $BIN" >&2
  rm -f "$PIDFILE" /var/tmp/crosspoint-voyage-launch.sh 2>/dev/null || true
  exit 1
fi

# KUAL launches children at nice 5; restore neutral scheduling priority
if [ "$NATIVE_BOOT" -eq 0 ]; then
  if [ "$(nice 2>/dev/null)" = "5" ]; then
    usleep 250000 2>/dev/null || sleep 1
    renice -n -5 $$ >/dev/null 2>&1 || true
  else
    usleep 150000 2>/dev/null || true
  fi
fi

# Always copy binary to /var/tmp so /mnt/us can cleanly unmount during USB Drive Mode
cp -f "$BIN" "$RUNBIN" && chmod 755 "$RUNBIN" || exit 1

export CROSSPOINT_STORAGE_ROOT="${CROSSPOINT_STORAGE_ROOT:-/mnt/us}"
mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint"

GUI_STOPPED=0
VOLUMD_STOPPED=0
HANDOFF_USB=0
CP_PID=""
WATCHER_PID=""

enable_pagepress() {
  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.deviced fsrkeypadEnable 1 >/dev/null 2>&1 || true
    lipc-set-prop -i com.lab126.deviced fsrkeypadPrevEnable 1 >/dev/null 2>&1 || true
    lipc-set-prop -i com.lab126.deviced fsrkeypadNextEnable 1 >/dev/null 2>&1 || true
  fi
}

stop_kindle_gui() {
  if [ "$GUI_STOPPED" -eq 1 ]; then
    return
  fi
  trap "" TERM
  if has_cmd stop; then
    stop lab126_gui >/dev/null 2>&1 || true
  fi
  usleep 1250000 2>/dev/null || sleep 2
  trap cleanup EXIT INT TERM
  GUI_STOPPED=1

  if has_cmd lipc-set-prop; then
    lipc-set-prop com.lab126.blanket unload splash >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket unload screensaver >/dev/null 2>&1 || true
  fi

  enable_pagepress
}

start_kindle_gui() {
  if [ "$GUI_STOPPED" -eq 0 ]; then
    return
  fi
  if has_cmd lipc-set-prop; then
    lipc-set-prop com.lab126.blanket load screensaver >/dev/null 2>&1 || true
  fi
  if has_cmd start; then
    cd / && start lab126_gui >/dev/null 2>&1 || true
  fi
  GUI_STOPPED=0
}

pause_volumd() {
  if [ "$VOLUMD_STOPPED" -eq 0 ] && pidof volumd >/dev/null 2>&1; then
    killall -STOP volumd 2>/dev/null && VOLUMD_STOPPED=1
  fi
}

resume_volumd() {
  if [ "$VOLUMD_STOPPED" -eq 1 ]; then
    killall -CONT volumd 2>/dev/null || true
    VOLUMD_STOPPED=0
  fi
}

start_sleep_watcher() {
  _target_pid="$1"
  rm -f "$LWE_PIDFILE"
  # Pass -s 0 (infinite timeout; default lipc-wait-event timeout on FW 5.x is 30s!)
  # Catches both Hall-sensor magnetic cover close and powerd goingToScreenSaver.
  if has_cmd lipc-wait-event && pidof powerd >/dev/null 2>&1; then
    (
      lipc-wait-event -s 0 com.lab126.powerd goingToScreenSaver </dev/null >/dev/null 2>&1 &
      _lwepid=$!
      echo "$_lwepid" > "$LWE_PIDFILE"
      wait "$_lwepid" 2>/dev/null || exit 0
      rm -f "$LWE_PIDFILE"
      if kill -0 "$_target_pid" 2>/dev/null; then
        logmsg "powerd goingToScreenSaver detected; signaling CrossPoint pid=$_target_pid"
        if has_cmd lipc-set-prop; then
          lipc-set-prop -i com.lab126.powerd deferSuspend 5 >/dev/null 2>&1 || true
        fi
        kill -USR1 "$_target_pid" 2>/dev/null || true
      fi
    ) &
    WATCHER_PID=$!
  fi
}

stop_sleep_watcher() {
  if [ -f "$LWE_PIDFILE" ]; then
    _lwepid="$(cat "$LWE_PIDFILE" 2>/dev/null || true)"
    [ -n "$_lwepid" ] && kill "$_lwepid" 2>/dev/null || true
    rm -f "$LWE_PIDFILE"
  fi
  if [ -n "$WATCHER_PID" ]; then
    kill "$WATCHER_PID" 2>/dev/null || true
    wait "$WATCHER_PID" 2>/dev/null || true
    WATCHER_PID=""
  fi
}

cleanup() {
  stop_sleep_watcher

  if [ -n "$CP_PID" ] && kill -0 "$CP_PID" 2>/dev/null; then
    kill "$CP_PID" 2>/dev/null || true
    CP_PID=""
  fi

  # Flush /var/tmp debug log back to /mnt/us BEFORE resuming volumd / starting GUI
  if [ "$DEBUG" -eq 1 ] && [ -f "$TMPLOG" ] && [ -d "$EXTDIR" ]; then
    cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
    sync
  fi

  # Stop bundled Dropbear on exit/USB handoff so no background daemon lingers
  if [ -x /var/tmp/crosspoint-ssh-ctl.sh ]; then
    /var/tmp/crosspoint-ssh-ctl.sh stop >/dev/null 2>&1 || true
  fi

  cd / || true
  resume_volumd

  if has_cmd lipc-set-prop; then
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
  fi

  start_kindle_gui

  rm -f "$RUNBIN" "$PIDFILE" "$LWE_PIDFILE" /var/tmp/crosspoint-voyage-launch.sh 2>/dev/null || true

  # If exiting for Auto-USB Drive Mode, spawn the completely detached watcher AFTER
  # lab126_gui and volumd are running and all /mnt/us references are closed.
  if [ "$HANDOFF_USB" -eq 1 ] && [ -x "$HANDOFF_SCRIPT" ]; then
    if [ -x /usr/bin/setsid ]; then
      /usr/bin/setsid /bin/sh "$HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    else
      /bin/sh "$HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    fi
  else
    rm -f "$HANDOFF_SCRIPT" 2>/dev/null || true
  fi
}

trap cleanup EXIT INT TERM

if [ "$DEBUG" -eq 1 ]; then
  : > "$TMPLOG"
  logmsg "starting Voyage launcher (native=$NATIVE_BOOT)"
fi

if has_cmd lipc-set-prop && pidof powerd >/dev/null 2>&1; then
  lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
fi

stop_kindle_gui
pause_volumd

# Real hardware suspend-to-RAM on Kindle Voyage (preserves CrossPoint sleep screen).
# When lab126_gui is stopped, powerd remains in 'active' on button press, so avoid
# wasting 2-3 seconds polling powerd before suspending (which caused wake presses
# during that window to be missed). Only wait on powerd if it already entered
# screenSaver/suspended (e.g. magnetic Hall-sensor cover close); otherwise suspend
# immediately via /sys/power/state mem so the very first wake press resumes cleanly.
do_hardware_sleep() {
  sync
  # Explicitly cut frontlight power during sleep
  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.powerd flIntensity 0 >/dev/null 2>&1 || true
  fi
  [ -w /sys/class/backlight/max77696-bl/brightness ] && echo 0 > /sys/class/backlight/max77696-bl/brightness 2>/dev/null || true

  # Wait briefly for the final e-ink sleep-screen waveform + button release to settle
  usleep 150000 2>/dev/null || true

  USE_DIRECT_MEM=1
  if has_cmd lipc-get-prop && has_cmd lipc-wait-event && pidof powerd >/dev/null 2>&1; then
    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "powerd state before sleep: $PSTATE"
    case "$PSTATE" in
      *[Ss]creen*[Ss]aver*|*[Ss]uspend*)
        USE_DIRECT_MEM=0
        lipc-wait-event -s 0 com.lab126.powerd outOfScreenSaver >/dev/null 2>&1 || sleep 2
        ;;
    esac
  fi

  if [ "$USE_DIRECT_MEM" -eq 1 ]; then
    # Ensure Hall-effect magnetic cover sensor can wake the SoC when opened
    [ -w /sys/devices/system/wario_hall/wario_hall0/hall_enable ] && echo 1 > /sys/devices/system/wario_hall/wario_hall0/hall_enable 2>/dev/null || true
    [ -w /sys/devices/platform/wario_hall/power/wakeup ] && echo enabled > /sys/devices/platform/wario_hall/power/wakeup 2>/dev/null || true
    SLEEP_BY_COVER="$(cat /sys/devices/system/wario_hall/wario_hall0/hall_detect 2>/dev/null || echo 0)"
    logmsg "entering immediate /sys/power/state mem suspend (hall_detect=$SLEEP_BY_COVER)"
    while true; do
      echo mem > /sys/power/state 2>/dev/null || { sleep 2; break; }
      # If we slept with the magnetic cover closed and woke due to a background
      # RTC/charger IRQ while the cover is STILL closed, stay asleep.
      if [ "$SLEEP_BY_COVER" = "1" ]; then
        usleep 150000 2>/dev/null || true
        HALL_NOW="$(cat /sys/devices/system/wario_hall/wario_hall0/hall_detect 2>/dev/null || echo 0)"
        if [ "$HALL_NOW" = "1" ]; then
          logmsg "spurious wake while magnetic cover still closed; returning to suspend"
          continue
        fi
      fi
      break
    done
  fi

  logmsg "woke from hardware sleep"
  enable_pagepress
  usleep 150000 2>/dev/null || true
}

cd "$CROSSPOINT_STORAGE_ROOT" || exit 1

# Main run / sleep-wake loop (USB handoff RC=43 exits cleanly into detached usb-handoff.sh)
while true; do
  if [ "$DEBUG" -eq 1 ]; then
    "$RUNBIN" >> "$TMPLOG" 2>&1 &
  else
    "$RUNBIN" >/dev/null 2>&1 &
  fi
  CP_PID=$!

  start_sleep_watcher "$CP_PID"
  wait "$CP_PID"
  RC=$?
  CP_PID=""
  stop_sleep_watcher

  logmsg "crosspoint exited with rc=$RC"

  if [ "$RC" -eq 42 ]; then
    do_hardware_sleep
    continue
  fi

  if [ "$RC" -eq 43 ]; then
    logmsg "handing off to detached USB watcher"
    HANDOFF_USB=1
    break
  fi

  if [ "$RC" -eq 44 ]; then
    logmsg "restarting CrossPoint cleanly"
    if [ -f "$BIN" ]; then
      cp -f "$BIN" "$RUNBIN" && chmod 755 "$RUNBIN" || true
    fi
    if [ -f "$EXTDIR/bin/ssh-ctl.sh" ]; then
      cp -pf "$EXTDIR/bin/ssh-ctl.sh" /var/tmp/crosspoint-ssh-ctl.sh && chmod 755 /var/tmp/crosspoint-ssh-ctl.sh || true
    fi
    usleep 150000 2>/dev/null || true
    continue
  fi

  if [ "$RC" -eq 45 ]; then
    logmsg "rebooting Kindle Voyage as requested"
    sync
    /sbin/reboot >/dev/null 2>&1 || reboot >/dev/null 2>&1 || true
    sleep 5
    break
  fi

  break
done
