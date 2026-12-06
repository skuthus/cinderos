#!/bin/sh
# CinderOS native launcher for Amazon Kindle Paperwhite 2012 ("Celeste" / "Yoshi", FW 5.x).
# Supports:
#   - Clean KUAL launch and Upstart native boot (--native-boot)
#   - Warm-Pause of Amazon's lab126_gui (SIGSTOP/SIGCONT on awesome/cvm/pillowd/kfxreader)
#     when already booted: 0% CPU while reading in CrossPoint and ~2-second instant handoff
#     to/from Amazon's Kindle Reader without a 50-second Java cold boot!
#   - Clean fallback to cold-start lab126_gui if it was previously stopped
#   - Real hardware suspend-to-RAM via /sys/power/state mem (exit code 42) on Power button or
#     magnetic cover close, preserving CrossPoint's 300-PPI book-cover sleep screen
#   - Detached Auto-USB Drive Mode handoff (exit code 43), reboot (45) and power off (46)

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
  cp -pf "$0" /var/tmp/crosspoint-pw1-launch.sh
  chmod 755 /var/tmp/crosspoint-pw1-launch.sh
  if [ -f "$SCRIPT_DIR/usb-handoff.sh" ]; then
    cp -pf "$SCRIPT_DIR/usb-handoff.sh" /var/tmp/crosspoint-usb-handoff.sh
    chmod 755 /var/tmp/crosspoint-usb-handoff.sh
  fi
  if [ -f "$SCRIPT_DIR/kindle-handoff.sh" ]; then
    cp -pf "$SCRIPT_DIR/kindle-handoff.sh" /var/tmp/crosspoint-kindle-handoff.sh
    chmod 755 /var/tmp/crosspoint-kindle-handoff.sh
  fi
  if [ -f "$SCRIPT_DIR/ssh-ctl.sh" ]; then
    cp -pf "$SCRIPT_DIR/ssh-ctl.sh" /var/tmp/crosspoint-ssh-ctl.sh
    chmod 755 /var/tmp/crosspoint-ssh-ctl.sh
  fi
  if [ -f "$SCRIPT_DIR/dropbear" ]; then
    cp -pf "$SCRIPT_DIR/dropbear" /var/tmp/crosspoint-dropbear
    chmod 755 /var/tmp/crosspoint-dropbear
  fi
  exec /var/tmp/crosspoint-pw1-launch.sh "$@"
fi

EXTDIR="$CROSSPOINT_EXTDIR"
BIN="$EXTDIR/bin/crosspoint-pw1"
RUNBIN="/var/tmp/crosspoint-pw1"
TMPLOG="/var/tmp/crosspoint-pw1.log"
LOGFILE="$EXTDIR/crosspoint-pw1.log"
PIDFILE="/var/tmp/crosspoint-pw1.pid"
LWE_PIDFILE="/var/tmp/crosspoint-pw1-lwe.pid"
USB_LWE_PIDFILE="/var/tmp/crosspoint-pw1-usb-lwe.pid"
HANDOFF_SCRIPT="/var/tmp/crosspoint-usb-handoff.sh"
KINDLE_HANDOFF_SCRIPT="/var/tmp/crosspoint-kindle-handoff.sh"

# Processes belonging to Amazon's Kindle GUI that are frozen in RAM (0% CPU, 0 fb writes)
# during CrossPoint sessions so switching to Kindle Reader takes ~2s instead of ~50s.
GUI_PAUSE_PROCS="awesome cvm pillowd kb kfxreader webreader pmond"
GUI_RESUME_PROCS="pmond webreader kfxreader kb pillowd cvm awesome"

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

# Launcher events (exit codes, sleep/wake, USB) are always logged: they are few, and without
# them an unexpected exit leaves nothing to diagnose.
logmsg() {
  echo "[PW1-LAUNCH] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$TMPLOG"
}

if [ ! -f "$BIN" ]; then
  echo "CrossPoint binary not found: $BIN" >&2
  rm -f "$PIDFILE" /var/tmp/crosspoint-pw1-launch.sh 2>/dev/null || true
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

# GUI_MODE: "none" | "paused" (warm SIGSTOP in RAM) | "stopped" (lab126_gui was not running)
GUI_MODE="none"
VOLUMD_STOPPED=0
HANDOFF_USB=0
HANDOFF_KINDLE=0
CP_PID=""
WATCHER_PID=""
USB_WATCHER_PID=""

kaf_is_warm() {
  pidof cvm >/dev/null 2>&1 || return 1
  if has_cmd lipc-probe; then
    lipc-probe -l 2>/dev/null | grep -qx "com.lab126.kaf" && return 0
  fi
  return 1
}

suspend_kindle_gui() {
  if [ "$GUI_MODE" != "none" ]; then
    return
  fi

  # Keep powerd's screensaver ENABLED (preventScreenSaver=0, as on the Kindle Keyboard 3): with it
  # set to 1 powerd ignores the Power button, so goingToScreenSaver never fires and CinderOS can't
  # sleep. powerd's idle timer is held off by the keep-awake loop instead (start_keepawake).
  # Unload the blanket screensaver/splash so Amazon's screensaver never draws over CinderOS.
  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.powerd preventScreenSaver 0 >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket unload splash >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket unload screensaver >/dev/null 2>&1 || true
  fi

  # If Kindle's Java framework is already booted and warm, SIGSTOP it in RAM (0% CPU,
  # a paused framework costs no CPU on PW1's 256 MB) so handing off to Kindle Reader resumes in ~2 seconds!
  if kaf_is_warm; then
    logmsg "Kindle framework warm -> SIGSTOP pause mode (instant handoff ready)"
    for _p in $GUI_PAUSE_PROCS; do
      killall -STOP "$_p" 2>/dev/null || true
    done
    usleep 150000 2>/dev/null || true
    GUI_MODE="paused"
  else
    logmsg "Kindle framework not warm -> ensuring lab126_gui stopped"
    trap "" TERM
    if has_cmd stop; then
      stop lab126_gui >/dev/null 2>&1 || true
    fi
    usleep 800000 2>/dev/null || sleep 1
    trap cleanup EXIT INT TERM
    GUI_MODE="stopped"
  fi

}

resume_kindle_gui() {
  if [ "$GUI_MODE" = "none" ]; then
    return
  fi

  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.powerd preventScreenSaver 0 >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket load screensaver >/dev/null 2>&1 || true
  fi

  if [ "$GUI_MODE" = "paused" ]; then
    logmsg "resuming warm-paused Kindle GUI (SIGCONT)"
    for _p in $GUI_RESUME_PROCS; do
      killall -CONT "$_p" 2>/dev/null || true
    done
    if [ "$HANDOFF_KINDLE" -eq 0 ]; then
      usleep 200000 2>/dev/null || true
      if has_cmd lipc-set-prop; then
        lipc-set-prop -s com.lab126.appmgrd start "app://com.lab126.booklet.home" >/dev/null 2>&1 || true
      fi
    else
      # Minimal settle so awesome/winmgr and cvm are immediately ready for appmgrd start
      # (never keep awesome frozen while cvm starts a booklet, or cvm's winmgr LIPC call times out).
      usleep 50000 2>/dev/null || true
    fi
  else
    logmsg "starting lab126_gui (cold start)"
    if has_cmd start; then
      cd / && start lab126_gui >/dev/null 2>&1 || true
    fi
  fi

  GUI_MODE="none"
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

# PID of the CinderOS binary itself. `$!` from the launch line can be an intermediate busybox ash
# process (ash keeps one when traps are set), and a SIGUSR1/SIGUSR2 sent there kills that shell
# instead of reaching CinderOS's handler. CinderOS writes its own pid at startup.
APP_PIDFILE="/var/tmp/crosspoint-pw1-app.pid"
app_pid() {
  _ap="$(cat "$APP_PIDFILE" 2>/dev/null || true)"
  if [ -n "$_ap" ] && kill -0 "$_ap" 2>/dev/null; then
    echo "$_ap"
  else
    echo "$1"
  fi
}

# Power button: the PW1 has no evdev power key (the PMIC reports it to powerd), so wait for powerd's
# goingToScreenSaver and ask CinderOS to draw its sleep screen and exit 42 (SIGUSR1).
# Pass -s 0 (infinite timeout; default lipc-wait-event timeout on FW 5.x is 30s!).
start_sleep_watcher() {
  _target_pid="$1"
  rm -f "$LWE_PIDFILE"
  if ! has_cmd lipc-wait-event; then
    logmsg "sleep watcher: lipc-wait-event missing"
    return
  fi
  (
    while kill -0 "$_target_pid" 2>/dev/null; do
      if ! pidof powerd >/dev/null 2>&1; then
        sleep 1
        continue
      fi
      lipc-wait-event -s 0 com.lab126.powerd goingToScreenSaver </dev/null >/dev/null 2>&1 &
      _lwepid=$!
      echo "$_lwepid" > "$LWE_PIDFILE"
      wait "$_lwepid" 2>/dev/null
      _rc=$?
      rm -f "$LWE_PIDFILE"
      kill -0 "$_target_pid" 2>/dev/null || exit 0
      if [ "$_rc" -ne 0 ]; then
        logmsg "sleep watcher: lipc-wait-event exited rc=$_rc; retrying in 1s"
        sleep 1
        continue
      fi
      _sig_pid="$(app_pid "$_target_pid")"
      logmsg "powerd goingToScreenSaver detected; signaling CinderOS pid=$_sig_pid"
      if has_cmd lipc-set-prop; then
        lipc-set-prop -i com.lab126.powerd deferSuspend 5 >/dev/null 2>&1 || true
      fi
      kill -USR1 "$_sig_pid" 2>/dev/null || true
      exit 0
    done
  ) &
  WATCHER_PID=$!
}

# Power button. On the PW1 the PMIC reports presses only to the kernel ("pmic: PWRON1 event"); a
# component of Amazon's GUI relays them to powerd (its powerButton property), and CinderOS stops that
# GUI, so powerd never sees the button and never fires goingToScreenSaver. Watch the kernel's own
# message instead and ask CinderOS to draw its sleep screen and exit 42 (SIGUSR1).
# Presses in the first few seconds are ignored: the press that woke the Kindle is logged around
# the time CinderOS relaunches and must not send it straight back to sleep.
PWRON_PID=""
PWRON_TAIL_PIDFILE="/var/tmp/crosspoint-pw1-pwron-tail.pid"
start_pwron_watcher() {
  _target_pid="$1"
  (
    _started="$(date +%s 2>/dev/null || echo 0)"
    _press() {
      _now="$(date +%s 2>/dev/null || echo 0)"
      if [ $((_now - _started)) -lt 4 ]; then
        logmsg "power button: ignoring press within 4 s of launch/wake"
        return 1
      fi
      _sig_pid="$(app_pid "$_target_pid")"
      logmsg "power button (PWRON1); asking CinderOS pid=$_sig_pid to sleep"
      kill -USR1 "$_sig_pid" 2>/dev/null || true
      return 0
    }
    if [ -f /var/log/messages ]; then
      logmsg "power button: watching /var/log/messages for PWRON1"
      ( tail -n 0 -f /var/log/messages 2>/dev/null & echo $! > "$PWRON_TAIL_PIDFILE"; wait ) | while read -r _line; do
        case "$_line" in *PWRON1*) _press && break ;; esac
      done
    else
      logmsg "power button: no /var/log/messages, polling dmesg for PWRON1"
      _count="$(dmesg 2>/dev/null | grep -c PWRON1)"
      while kill -0 "$_target_pid" 2>/dev/null; do
        sleep 1
        _new="$(dmesg 2>/dev/null | grep -c PWRON1)"
        if [ "$_new" -gt "$_count" ]; then
          _count="$_new"
          _press && break
        fi
        _count="$_new"
      done
    fi
  ) </dev/null >/dev/null 2>&1 &
  PWRON_PID=$!
}

stop_pwron_watcher() {
  if [ -f "$PWRON_TAIL_PIDFILE" ]; then
    kill "$(cat "$PWRON_TAIL_PIDFILE" 2>/dev/null)" 2>/dev/null || true
    rm -f "$PWRON_TAIL_PIDFILE"
  fi
  if [ -n "$PWRON_PID" ]; then
    kill "$PWRON_PID" 2>/dev/null || true
    wait "$PWRON_PID" 2>/dev/null || true
    PWRON_PID=""
  fi
}

# powerd can't see touches (CinderOS grabs the touchscreen), so with its screensaver enabled its idle
# timer would sleep the Kindle mid-read. Reset that timer every 60 s while CinderOS runs; CinderOS's
# own Sleep timeout decides when to sleep.
KEEPAWAKE_PID=""
start_keepawake() {
  has_cmd lipc-set-prop || return
  (
    _first=1
    while kill -0 "$1" 2>/dev/null; do
      lipc-set-prop -i com.lab126.powerd touchScreenSaverTimeout 1 >/dev/null 2>&1
      _rc=$?
      if [ "$_first" -eq 1 ]; then
        logmsg "keep-awake: touchScreenSaverTimeout rc=$_rc, powerd state=$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null), preventScreenSaver=$(lipc-get-prop -i com.lab126.powerd preventScreenSaver 2>/dev/null)"
        _first=0
      fi
      sleep 60
    done
  ) </dev/null >/dev/null 2>&1 &
  KEEPAWAKE_PID=$!
}

stop_keepawake() {
  if [ -n "$KEEPAWAKE_PID" ]; then
    kill "$KEEPAWAKE_PID" 2>/dev/null || true
    wait "$KEEPAWAKE_PID" 2>/dev/null || true
    KEEPAWAKE_PID=""
  fi
}

# Auto USB Drive Mode: PW1's USB gadget has no sysfs "connected" node, so listen for the HAL's
# cable event instead (same source KOReader uses) and ask CinderOS to hand off (SIGUSR2 -> exit 43).
# usbPlugIn is an edge event, so a cable that is already attached never re-triggers a handoff.
# Create extensions/crosspoint/disable_auto_usb to turn this off.
start_usb_watcher() {
  _target_pid="$1"
  rm -f "$USB_LWE_PIDFILE"
  [ -e "$EXTDIR/disable_auto_usb" ] && return
  if has_cmd lipc-wait-event; then
    (
      lipc-wait-event -s 0 com.lab126.hal usbPlugIn </dev/null >/dev/null 2>&1 &
      _lwepid=$!
      echo "$_lwepid" > "$USB_LWE_PIDFILE"
      wait "$_lwepid" 2>/dev/null || exit 0
      rm -f "$USB_LWE_PIDFILE"
      if kill -0 "$_target_pid" 2>/dev/null; then
        _sig_pid="$(app_pid "$_target_pid")"
        logmsg "hal usbPlugIn detected; asking CinderOS pid=$_sig_pid to hand off to USB"
        kill -USR2 "$_sig_pid" 2>/dev/null || true
      fi
    ) &
    USB_WATCHER_PID=$!
  fi
}

stop_usb_watcher() {
  if [ -f "$USB_LWE_PIDFILE" ]; then
    _lwepid="$(cat "$USB_LWE_PIDFILE" 2>/dev/null || true)"
    [ -n "$_lwepid" ] && kill "$_lwepid" 2>/dev/null || true
    rm -f "$USB_LWE_PIDFILE"
  fi
  if [ -n "$USB_WATCHER_PID" ]; then
    kill "$USB_WATCHER_PID" 2>/dev/null || true
    wait "$USB_WATCHER_PID" 2>/dev/null || true
    USB_WATCHER_PID=""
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

# Copy the RAM log to the userstore every 15 s while CinderOS runs, so an exit that skips
# cleanup (launcher killed, device reset, /mnt/us already lent to USB) still leaves a recent log.
FLUSH_PID=""
start_log_flusher() {
  (
    while kill -0 "$LAUNCHER_PID" 2>/dev/null; do
      sleep 15
      if grep -q " /mnt/us " /proc/mounts 2>/dev/null && [ -d "$EXTDIR" ]; then
        cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
      fi
    done
  ) </dev/null >/dev/null 2>&1 &
  FLUSH_PID=$!
}

stop_log_flusher() {
  if [ -n "$FLUSH_PID" ]; then
    kill "$FLUSH_PID" 2>/dev/null || true
    wait "$FLUSH_PID" 2>/dev/null || true
    FLUSH_PID=""
  fi
}

# Kernel messages explain exits the app can't log itself (OOM killer, kernel oops).
append_kernel_log() {
  if has_cmd dmesg; then
    echo "[PW1-LAUNCH] --- dmesg tail ---" >> "$TMPLOG"
    dmesg 2>/dev/null | tail -n 40 >> "$TMPLOG" 2>/dev/null || true
  fi
}

cleanup() {
  stop_log_flusher
  stop_sleep_watcher
  stop_usb_watcher
  stop_keepawake
  stop_pwron_watcher

  if [ -n "$CP_PID" ] && kill -0 "$CP_PID" 2>/dev/null; then
    kill "$(app_pid "$CP_PID")" "$CP_PID" 2>/dev/null || true
    CP_PID=""
  fi

  logmsg "cleanup (rc=${RC:-none}, usb=$HANDOFF_USB, mnt_us=$(grep -q " /mnt/us " /proc/mounts 2>/dev/null && echo mounted || echo gone))"
  case "${RC:-0}" in 0|42|43|44|45|46) ;; *) append_kernel_log ;; esac

  # Flush /var/tmp debug log back to /mnt/us BEFORE resuming volumd / GUI
  if [ -f "$TMPLOG" ] && [ -d "$EXTDIR" ]; then
    cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
    sync
  fi

  # Stop bundled Dropbear on normal exit or USB handoff (keep alive during Kindle Reader handoff
  # if the user explicitly enabled Wi-Fi SSH, since Dropbear runs entirely from /var/tmp).
  if [ "$HANDOFF_KINDLE" -eq 0 ] && [ -x /var/tmp/crosspoint-ssh-ctl.sh ]; then
    /var/tmp/crosspoint-ssh-ctl.sh stop >/dev/null 2>&1 || true
  fi

  cd / || true
  resume_volumd
  resume_kindle_gui

  rm -f "$RUNBIN" "$PIDFILE" "$APP_PIDFILE" "$LWE_PIDFILE" "$USB_LWE_PIDFILE" /var/tmp/crosspoint-pw1-launch.sh 2>/dev/null || true

  # If exiting for Auto-USB Drive Mode or Kindle Reader Handoff, spawn the completely
  # detached watcher AFTER Kindle GUI and volumd are running and all /mnt/us references are closed.
  if [ "$HANDOFF_USB" -eq 1 ] && [ -x "$HANDOFF_SCRIPT" ]; then
    if [ -x /usr/bin/setsid ]; then
      /usr/bin/setsid /bin/sh "$HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    else
      /bin/sh "$HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    fi
  elif [ "$HANDOFF_KINDLE" -eq 1 ] && [ -x "$KINDLE_HANDOFF_SCRIPT" ]; then
    if [ -x /usr/bin/setsid ]; then
      /usr/bin/setsid /bin/sh "$KINDLE_HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    else
      /bin/sh "$KINDLE_HANDOFF_SCRIPT" "$DEBUG" </dev/null >/dev/null 2>&1 &
    fi
  else
    rm -f "$HANDOFF_SCRIPT" "$KINDLE_HANDOFF_SCRIPT" 2>/dev/null || true
  fi
}

trap cleanup EXIT INT TERM

# Keep the previous session's RAM log (plus the kernel log) before starting a new one: if that
# session ended without saving it (launcher killed, /mnt/us already lent to USB), this is the
# only copy left.
if [ -s "$TMPLOG" ] && [ -d "$EXTDIR" ]; then
  append_kernel_log
  cp -f "$TMPLOG" "$EXTDIR/crosspoint-pw1.prev.log" 2>/dev/null || true
fi
: > "$TMPLOG"
LAUNCHER_PID=$$
logmsg "starting PW1 launcher (native=$NATIVE_BOOT)"
start_log_flusher

suspend_kindle_gui
pause_volumd

# Real hardware suspend-to-RAM on Kindle Paperwhite (preserves CrossPoint sleep screen).
# Linux's kernel freezer cleanly suspends and restores warm-paused (TASK_STOPPED)
# processes in their exact paused state, so waking returns directly to CrossPoint.
do_hardware_sleep() {
  sync
  # Explicitly cut frontlight power during sleep
  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.powerd flIntensity 0 >/dev/null 2>&1 || true
  fi
  [ -w /sys/devices/system/fl_tps6116x/fl_tps6116x0/fl_intensity ] && echo 0 > /sys/devices/system/fl_tps6116x/fl_tps6116x0/fl_intensity 2>/dev/null || true

  # Wait briefly for the final e-ink sleep-screen waveform + button release to settle
  usleep 150000 2>/dev/null || true

  USE_DIRECT_MEM=1
  if has_cmd lipc-get-prop && has_cmd lipc-wait-event && pidof powerd >/dev/null 2>&1; then
    PSTATE="$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null || true)"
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
  usleep 150000 2>/dev/null || true
}

cd "$CROSSPOINT_STORAGE_ROOT" || exit 1

# Boot health: once CinderOS has stayed up for 30 s, clear the Upstart boot-loop counter and,
# if this is a fresh install's one-shot trial boot, promote it to permanent Native Boot.
STATE_DIR=/var/local/cinderos
(
  sleep 30
  if kill -0 "$LAUNCHER_PID" 2>/dev/null; then
    rm -f "$STATE_DIR/boot-fails" 2>/dev/null || true
    if [ -f "$STATE_DIR/trial-pending" ]; then
      [ -e "$EXTDIR/disable_autostart" ] || touch "$EXTDIR/native_boot" 2>/dev/null || true
      rm -f "$STATE_DIR/trial-pending" 2>/dev/null || true
    fi
    sync
  fi
) </dev/null >/dev/null 2>&1 &

# Main run / sleep-wake loop (sleep RC=42, USB handoff RC=43, restart 44, reboot 45, power off 46)
while true; do
  # CinderOS prints only errors/info (LOG_LEVEL=1) plus [PW1-*] lines, so always keep them in
  # RAM (/var/tmp) and copy them to the userstore on every exit/sleep for on-device debugging.
  # Keep the last ~256 KB so a long session can't fill /var.
  if [ -f "$TMPLOG" ] && [ "$(wc -c < "$TMPLOG" 2>/dev/null || echo 0)" -gt 262144 ]; then
    tail -c 131072 "$TMPLOG" > "$TMPLOG.tmp" 2>/dev/null && mv -f "$TMPLOG.tmp" "$TMPLOG"
  fi
  rm -f "$APP_PIDFILE"
  "$RUNBIN" >> "$TMPLOG" 2>&1 &
  CP_PID=$!

  start_sleep_watcher "$CP_PID"
  start_usb_watcher "$CP_PID"
  start_keepawake "$CP_PID"
  start_pwron_watcher "$CP_PID"
  wait "$CP_PID"
  RC=$?
  CP_PID=""
  stop_sleep_watcher
  stop_usb_watcher
  stop_keepawake
  stop_pwron_watcher

  logmsg "crosspoint exited with rc=$RC"

  if [ "$RC" -eq 42 ]; then
    [ -d "$EXTDIR" ] && cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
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
    for _pair in \
      "ssh-ctl.sh:/var/tmp/crosspoint-ssh-ctl.sh" \
      "usb-handoff.sh:/var/tmp/crosspoint-usb-handoff.sh" \
      "kindle-handoff.sh:/var/tmp/crosspoint-kindle-handoff.sh"; do
      _src="$EXTDIR/bin/${_pair%%:*}"
      _dst="${_pair#*:}"
      if [ -f "$_src" ]; then
        cp -pf "$_src" "$_dst" && chmod 755 "$_dst" || true
      fi
    done
    usleep 150000 2>/dev/null || true
    continue
  fi

  if [ "$RC" -eq 45 ]; then
    logmsg "rebooting Kindle Paperwhite as requested"
    sync
    /sbin/reboot >/dev/null 2>&1 || reboot >/dev/null 2>&1 || true
    sleep 5
    break
  fi

  if [ "$RC" -eq 46 ]; then
    # Settings -> System -> Power & Session -> Power Down (same exit code as Kindle Keyboard 3).
    logmsg "powering off Kindle Paperwhite as requested"
    sync
    /sbin/poweroff >/dev/null 2>&1 || poweroff >/dev/null 2>&1 || /sbin/shutdown -h now >/dev/null 2>&1 || true
    sleep 10
    break
  fi

  break
done
