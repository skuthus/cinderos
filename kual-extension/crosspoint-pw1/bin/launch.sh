#!/bin/sh
# CinderOS native launcher for Amazon Kindle Paperwhite 2012 ("Celeste" / "Yoshi", FW 5.x).
# Supports:
#   - Clean KUAL launch and Upstart native boot (--native-boot)
#   - Warm-Pause of Amazon's lab126_gui (SIGSTOP/SIGCONT on awesome/cvm/pillowd/kfxreader)
#     when already booted: 0% CPU while reading in CrossPoint and ~2-second instant handoff
#     to/from Amazon's Kindle Reader without a 50-second Java cold boot!
#   - Clean fallback to cold-start lab126_gui if it was previously stopped
#   - Real hardware suspend-to-RAM via /sys/power/state mem (exit code 42) on Power button or
#     magnetic cover close, preserving CrossPoint's 212-PPI book-cover sleep screen
#   - In-place USB Drive Mode (exit code 43, never shows the stock UI), reboot (45), power off (46)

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
  exec /var/tmp/crosspoint-pw1-launch.sh "$@"
fi

EXTDIR="$CROSSPOINT_EXTDIR"
BIN="$EXTDIR/bin/crosspoint-pw1"
# Run CinderOS from flash (/var/local, ext3) like the Kindle Keyboard 3, not from /var/tmp: /var is a
# RAM tmpfs, so a copy there pins the whole ~10 MB binary in RAM. Fall back to /var/tmp if /var/local
# lacks room. Either way the binary is off /mnt/us, so USB Drive Mode can unmount the userstore.
VARLOCAL_BIN="/var/local/cinderos/crosspoint-pw1"
TMP_BIN="/var/tmp/crosspoint-pw1"
RUNBIN="$VARLOCAL_BIN"
TMPLOG="/var/tmp/crosspoint-pw1.log"
LOGFILE="$EXTDIR/crosspoint-pw1.log"
PIDFILE="/var/tmp/crosspoint-pw1.pid"
LWE_PIDFILE="/var/tmp/crosspoint-pw1-lwe.pid"
USB_LWE_PIDFILE="/var/tmp/crosspoint-pw1-usb-lwe.pid"
FLUSH_SLEEP_PIDFILE="/var/tmp/crosspoint-pw1-flush-sleep.pid"
NOFLUSH_FLAG="/var/tmp/crosspoint-pw1-noflush"
KEEPAWAKE_SLEEP_PIDFILE="/var/tmp/crosspoint-pw1-ka-sleep.pid"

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

# Return "<size>:<mtime>" for $1 using stat -c (empty if BusyBox stat lacks -c).
file_sig() {
  _fs_out="$(stat -c '%s:%Y' "$1" 2>/dev/null || true)"
  case "$_fs_out" in
    ''|*[!0-9:]*|*:*:*) ;;
    [0-9]*:[0-9]*) echo "$_fs_out" ;;
  esac
}

write_stage_stamp() {
  _ws_sig="$(file_sig "$BIN")"
  if [ -n "$_ws_sig" ] && [ -f "$RUNBIN" ]; then
    _ws_sz="$(wc -c < "$RUNBIN" 2>/dev/null || echo 0)"
    case "$_ws_sz" in ''|*[!0-9]*) _ws_sz=0 ;; esac
    if ! echo "${_ws_sig} ${_ws_sz}" > "${RUNBIN}.stamp" 2>/dev/null; then
      rm -f "${RUNBIN}.stamp" 2>/dev/null || true
    fi
  else
    rm -f "${RUNBIN}.stamp" 2>/dev/null || true
  fi
}

stage_finish_unchanged() {
  [ -x "$RUNBIN" ] || chmod 755 "$RUNBIN" || return 1
  if [ "$RUNBIN" = "$VARLOCAL_BIN" ]; then
    rm -f "$TMP_BIN" "${TMP_BIN}.stamp" 2>/dev/null || true
  fi
  rm -f "${VARLOCAL_BIN}.tmp" "${TMP_BIN}.tmp" 2>/dev/null || true
  return 0
}

STAGE_UPDATED=0

# Stage binary off /mnt/us (so USB Drive Mode can unmount the userstore), preferring /var/local
# without leaving half-written .tmp files or hitting ENOSPC when upgrading an existing binary.
stage_binary() {
  STAGE_UPDATED=0
  [ -f "$BIN" ] || return 1

  _cur_sig="$(file_sig "$BIN")"

  # Fast path 1 (<5 ms, zero full-file FUSE read): stamp matches BIN sig + RUNBIN size.
  if [ -n "$RUNBIN" ] && [ -f "$RUNBIN" ] && [ -f "${RUNBIN}.stamp" ] && [ -n "$_cur_sig" ]; then
    _cur_run_sz="$(wc -c < "$RUNBIN" 2>/dev/null || echo 0)"
    case "$_cur_run_sz" in ''|*[!0-9]*) _cur_run_sz=0 ;; esac
    _stamp="$(cat "${RUNBIN}.stamp" 2>/dev/null || true)"
    if [ "${_cur_sig} ${_cur_run_sz}" = "$_stamp" ]; then
      stage_finish_unchanged
      return $?
    fi
  fi

  # Fast path 2 (fallback when stamp is absent or stat -c unsupported): byte-compare.
  if [ -n "$RUNBIN" ] && [ -f "$RUNBIN" ] && has_cmd cmp && cmp -s "$BIN" "$RUNBIN"; then
    stage_finish_unchanged || return 1
    write_stage_stamp
    return 0
  fi

  # Clean up any half-written temp binaries before sizing/copying.
  rm -f "${VARLOCAL_BIN}.tmp" "${TMP_BIN}.tmp" 2>/dev/null || true

  _bin_bytes="$(wc -c < "$BIN" 2>/dev/null || echo 0)"
  case "$_bin_bytes" in ''|*[!0-9]*) _bin_bytes=0 ;; esac
  _need_kb=$(( _bin_bytes / 1024 + 4096 ))

  _vl_ok=0
  _vl_dir="${VARLOCAL_BIN%/*}"
  if mkdir -p "$_vl_dir" 2>/dev/null; then
    _vl_free="$(df -k "$_vl_dir" 2>/dev/null | tail -n 1 | awk '{print $(NF-2)}')"
    case "$_vl_free" in ''|*[!0-9]*) _vl_free=0 ;; esac

    if [ "$_vl_free" -gt "$_need_kb" ]; then
      _vl_ok=1
    elif [ -f "$VARLOCAL_BIN" ]; then
      _old_bytes="$(wc -c < "$VARLOCAL_BIN" 2>/dev/null || echo 0)"
      case "$_old_bytes" in ''|*[!0-9]*) _old_bytes=0 ;; esac
      _old_kb=$(( _old_bytes / 1024 ))
      if [ "$(( _vl_free + _old_kb ))" -gt "$_need_kb" ]; then
        logmsg "staging: removing old $VARLOCAL_BIN (${_old_kb} KB) before upgrade (free=${_vl_free} KB, need=${_need_kb} KB)"
        rm -f "$VARLOCAL_BIN" "${VARLOCAL_BIN}.stamp" 2>/dev/null || true
        _vl_ok=1
      fi
    fi

    if [ "$_vl_ok" -eq 1 ]; then
      if cp -f "$BIN" "${VARLOCAL_BIN}.tmp" 2>/dev/null \
         && chmod 755 "${VARLOCAL_BIN}.tmp" 2>/dev/null \
         && mv -f "${VARLOCAL_BIN}.tmp" "$VARLOCAL_BIN" 2>/dev/null; then
        RUNBIN="$VARLOCAL_BIN"
        STAGE_UPDATED=1
        rm -f "$TMP_BIN" "${TMP_BIN}.stamp" 2>/dev/null || true
        write_stage_stamp
        return 0
      fi
      rm -f "${VARLOCAL_BIN}.tmp" 2>/dev/null || true
      logmsg "staging: copy to $VARLOCAL_BIN failed; falling back to $TMP_BIN"
    else
      logmsg "staging: /var/local lacks space (free=${_vl_free} KB, need=${_need_kb} KB); falling back to $TMP_BIN"
    fi
  fi

  rm -f "$TMP_BIN" "${TMP_BIN}.tmp" "${TMP_BIN}.stamp" 2>/dev/null || true
  if cp -f "$BIN" "${TMP_BIN}.tmp" 2>/dev/null \
     && chmod 755 "${TMP_BIN}.tmp" 2>/dev/null \
     && mv -f "${TMP_BIN}.tmp" "$TMP_BIN" 2>/dev/null; then
    RUNBIN="$TMP_BIN"
    STAGE_UPDATED=1
    rm -f "$VARLOCAL_BIN" "${VARLOCAL_BIN}.stamp" 2>/dev/null || true
    write_stage_stamp
    return 0
  fi
  rm -f "${TMP_BIN}.tmp" 2>/dev/null || true
  logmsg "staging: failed to copy binary to $TMP_BIN"
  return 1
}

export CROSSPOINT_STORAGE_ROOT="${CROSSPOINT_STORAGE_ROOT:-/mnt/us}"
mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint"

# GUI_MODE: "none" | "paused" (warm SIGSTOP in RAM) | "stopped" (lab126_gui was not running)
GUI_MODE="none"
VOLUMD_STOPPED=0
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
    usleep 200000 2>/dev/null || true
    if has_cmd lipc-set-prop; then
      lipc-set-prop -s com.lab126.appmgrd start "app://com.lab126.booklet.home" >/dev/null 2>&1 || true
    fi
  else
    logmsg "starting lab126_gui (cold start)"
    rm -f "$DONT_START_FLAG"
    if has_cmd start; then
      cd / && start lab126_gui >/dev/null 2>&1 || true
      # The Java UI (framework) normally follows lab126_gui; after a fast boot it never ran, so make
      # sure it starts (a no-op if it is already starting).
      (
        sleep 3
        if has_cmd status && status framework 2>/dev/null | grep -q "stop/waiting"; then
          start framework >/dev/null 2>&1 || true
        fi
      ) </dev/null >/dev/null 2>&1 &
    fi
  fi

  GUI_MODE="none"
}

# Amazon services CinderOS never uses (cloud sync, downloads, metrics, OTA updates, archived items).
# They are stopped while CinderOS runs to free RAM and CPU wake-ups, and started again on exit to the
# stock UI. Wi-Fi (wifid, cmd), power, USB, LIPC/D-Bus, the userstore (fsp) and syslog stay up.
# When the stock GUI is stopped (the native-boot case), its leftovers go too: the `x` job (Xorg, the
# awesome window manager and blanket, which draws the stock screens; ~16 MB) and appmgrd. Not when
# the GUI is only warm-paused: its Java UI needs X when it resumes. x_monitor/lab126_gui_monitor
# are stopped on FW 5.4.4, so nothing restarts X behind CinderOS's back.
SLIM_JOBS="todo tmd phd otaupd archive"
SLIM_GUI_JOBS="appmgrd x"
STOPPED_JOBS=""
FB_ROTATE_NODE="/sys/class/graphics/fb0/rotate"
DONT_START_FLAG="/mnt/us/DONT_START_FRAMEWORK"
JOB_SRC="$EXTDIR/crosspoint-autostart.conf"
JOB_DST="/etc/upstart/crosspoint-autostart.conf"

# Fast boot (crosspoint-autostart.conf) creates DONT_START_FLAG so the stock Java UI skips this boot.
# Delete it as soon as the framework job has stood down, so the stock UI starts normally afterwards.
release_dont_start_flag() {
  [ -f "$DONT_START_FLAG" ] || return
  (
    _i=0
    _st=""
    while [ "$_i" -lt 30 ]; do
      _st="$(status framework 2>/dev/null)"
      case "$_st" in *stop/waiting*) break ;; esac
      sleep 1
      _i=$((_i + 1))
    done
    rm -f "$DONT_START_FLAG"
    logmsg "fast boot: Java UI skipped (framework: ${_st:-unknown}); flag removed after ${_i}s"
  ) </dev/null >/dev/null 2>&1 &
}

# Keep the installed Upstart job in step with the userstore copy (it lives on the read-only root,
# so it is not updated by copying files over USB). Same remount the Native Boot setting uses.
sync_autostart_job() {
  [ -f "$EXTDIR/native_boot" ] && [ -f "$JOB_SRC" ] && [ -f "$JOB_DST" ] || return
  has_cmd cmp && ! cmp -s "$JOB_SRC" "$JOB_DST" || return
  if { has_cmd mntroot && mntroot rw >/dev/null 2>&1; } || mount -o rw,remount / >/dev/null 2>&1; then
    cp -f "$JOB_SRC" "$JOB_DST" && chmod 644 "$JOB_DST"
    sync
    { has_cmd mntroot && mntroot ro >/dev/null 2>&1; } || mount -o ro,remount / >/dev/null 2>&1 || true
    if cmp -s "$JOB_SRC" "$JOB_DST"; then
      logmsg "updated $JOB_DST from the userstore (takes effect next boot)"
    else
      logmsg "failed to update $JOB_DST"
    fi
  else
    logmsg "could not remount / rw to update $JOB_DST"
  fi
}
slim_services() {
  has_cmd stop && has_cmd status || return
  _jobs="$SLIM_JOBS"
  [ "$GUI_MODE" = "stopped" ] && _jobs="$_jobs $SLIM_GUI_JOBS"
  _rot="$(cat "$FB_ROTATE_NODE" 2>/dev/null)"
  trap "" TERM
  for _j in $_jobs; do
    if status "$_j" 2>/dev/null | grep -q "start/"; then
      stop "$_j" >/dev/null 2>&1 && STOPPED_JOBS="$STOPPED_JOBS $_j"
    fi
  done
  trap cleanup EXIT INT TERM
  # Stopping X must not leave the framebuffer rotated differently from what CinderOS expects.
  if [ -n "$_rot" ] && [ "$(cat "$FB_ROTATE_NODE" 2>/dev/null)" != "$_rot" ]; then
    echo "$_rot" > "$FB_ROTATE_NODE" 2>/dev/null || true
    logmsg "slim: restored fb rotation $_rot"
  fi
  logmsg "slim: stopped:${STOPPED_JOBS:- none}"
}

restore_services() {
  [ -n "$STOPPED_JOBS" ] || return
  # The stock UI needs x and appmgrd before lab126_gui starts (the caller starts it next); the
  # Amazon background services can come back in parallel without delaying the UI.
  _later=""
  for _j in x appmgrd; do
    case " $STOPPED_JOBS " in *" $_j "*) start "$_j" >/dev/null 2>&1 || true ;; esac
  done
  for _j in $STOPPED_JOBS; do
    case "$_j" in x|appmgrd) ;; *) _later="$_later $_j" ;; esac
  done
  if [ -n "$_later" ]; then
    ( for _j in $_later; do start "$_j" >/dev/null 2>&1 || true; done ) </dev/null >/dev/null 2>&1 &
  fi
  logmsg "slim: restarted$STOPPED_JOBS"
  STOPPED_JOBS=""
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

# Stop a watcher/flusher subshell FIRST (preventing respawns), then kill its tracked child.
stop_child_with_pidfile() {
  _sc_parent="$1"
  _sc_pidfile="$2"
  if [ -n "$_sc_parent" ]; then
    kill "$_sc_parent" 2>/dev/null || true
  fi
  if [ -f "$_sc_pidfile" ]; then
    _sc_child="$(cat "$_sc_pidfile" 2>/dev/null || true)"
    [ -n "$_sc_child" ] && kill "$_sc_child" 2>/dev/null || true
  fi
  if [ -n "$_sc_parent" ]; then
    wait "$_sc_parent" 2>/dev/null || true
  fi
  rm -f "$_sc_pidfile"
}

# powerd-initiated sleep: if powerd fires goingToScreenSaver, ask CinderOS to draw its sleep screen
# and exit 42 (SIGUSR1). The Power button itself never reaches powerd while the stock GUI is stopped;
# CinderOS watches the kernel's PWRON1 message for it (pw1_main.cpp, PowerButtonLogWatcher).
# Pass -s 0 (infinite timeout; default lipc-wait-event timeout on FW 5.x is 30s!).
start_sleep_watcher() {
  _target_pid="$1"
  rm -f "$LWE_PIDFILE"
  if ! has_cmd lipc-wait-event; then
    logmsg "sleep watcher: lipc-wait-event missing"
    return
  fi
  (
    cd / || true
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

# powerd can't see touches (CinderOS grabs the touchscreen), so with its screensaver enabled its idle
# timer would sleep the Kindle mid-read. Reset that timer every 60 s while CinderOS runs; CinderOS's
# own Sleep timeout decides when to sleep.
KEEPAWAKE_PID=""
start_keepawake() {
  has_cmd lipc-set-prop || return
  rm -f "$KEEPAWAKE_SLEEP_PIDFILE"
  (
    cd / || true
    _first=1
    while kill -0 "$1" 2>/dev/null; do
      lipc-set-prop -i com.lab126.powerd touchScreenSaverTimeout 1 >/dev/null 2>&1
      _rc=$?
      if [ "$_first" -eq 1 ]; then
        logmsg "keep-awake: touchScreenSaverTimeout rc=$_rc, powerd state=$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null), preventScreenSaver=$(lipc-get-prop -i com.lab126.powerd preventScreenSaver 2>/dev/null)"
        _first=0
      fi
      sleep 60 &
      _kasp=$!
      echo "$_kasp" > "$KEEPAWAKE_SLEEP_PIDFILE"
      wait "$_kasp" 2>/dev/null || exit 0
      rm -f "$KEEPAWAKE_SLEEP_PIDFILE"
    done
  ) </dev/null >/dev/null 2>&1 &
  KEEPAWAKE_PID=$!
}

stop_keepawake() {
  stop_child_with_pidfile "$KEEPAWAKE_PID" "$KEEPAWAKE_SLEEP_PIDFILE"
  KEEPAWAKE_PID=""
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
      cd / || true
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
  stop_child_with_pidfile "$USB_WATCHER_PID" "$USB_LWE_PIDFILE"
  USB_WATCHER_PID=""
}

stop_sleep_watcher() {
  stop_child_with_pidfile "$WATCHER_PID" "$LWE_PIDFILE"
  WATCHER_PID=""
}

# Copy the RAM log to the userstore every 15 s while CinderOS runs, so an exit that skips
# cleanup (launcher killed, device reset, /mnt/us already lent to USB) still leaves a recent log.
FLUSH_PID=""
start_log_flusher() {
  rm -f "$NOFLUSH_FLAG" "$FLUSH_SLEEP_PIDFILE"
  (
    cd / || true
    _copied=""
    while kill -0 "$LAUNCHER_PID" 2>/dev/null; do
      [ -f "$NOFLUSH_FLAG" ] && exit 0
      sleep 15 &
      _sp=$!
      echo "$_sp" > "$FLUSH_SLEEP_PIDFILE"
      wait "$_sp" 2>/dev/null || exit 0
      rm -f "$FLUSH_SLEEP_PIDFILE"
      [ -f "$NOFLUSH_FLAG" ] && exit 0
      # Only write to the userstore when the log actually changed (it is quiet while reading).
      _sz="$(wc -c < "$TMPLOG" 2>/dev/null || echo 0)"
      [ "$_sz" = "$_copied" ] && continue
      if [ ! -f "$NOFLUSH_FLAG" ] && grep -q " /mnt/us " /proc/mounts 2>/dev/null && [ -d "$EXTDIR/bin" ]; then
        cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null && _copied="$_sz"
      fi
    done
  ) </dev/null >/dev/null 2>&1 &
  FLUSH_PID=$!
}

stop_log_flusher() {
  touch "$NOFLUSH_FLAG" 2>/dev/null || true
  stop_child_with_pidfile "$FLUSH_PID" "$FLUSH_SLEEP_PIDFILE"
  FLUSH_PID=""
}

# Kernel messages explain exits the app can't log itself (OOM killer, kernel oops).
append_kernel_log() {
  if has_cmd dmesg; then
    echo "[PW1-LAUNCH] --- dmesg tail ---" >> "$TMPLOG"
    dmesg 2>/dev/null | tail -n 40 >> "$TMPLOG" 2>/dev/null || true
  fi
}

# Copy $TMPLOG -> $LOGFILE only when $EXTDIR/bin still exists so Full Uninstall never
# recreates crosspoint-pw1.log inside a removed extension directory.
flush_log_to_extdir() {
  [ -f "$TMPLOG" ] && [ -d "$EXTDIR/bin" ] || return 1
  cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
  return 0
}

# Set right before reboot/poweroff: cleanup (which shutdown's SIGTERM also triggers) must then only
# release volumd, never restart Amazon services or the stock UI in the middle of shutting down.
SHUTTING_DOWN=0

cleanup() {
  stop_log_flusher
  stop_sleep_watcher
  stop_usb_watcher
  stop_keepawake

  if [ -n "$CP_PID" ] && kill -0 "$CP_PID" 2>/dev/null; then
    kill "$(app_pid "$CP_PID")" "$CP_PID" 2>/dev/null || true
    CP_PID=""
  fi

  logmsg "cleanup (rc=${RC:-none}, mnt_us=$(grep -q " /mnt/us " /proc/mounts 2>/dev/null && echo mounted || echo gone))"
  case "${RC:-0}" in 0|42|43|44|45|46) ;; *) append_kernel_log ;; esac

  # Flush /var/tmp debug log back to /mnt/us BEFORE resuming volumd / GUI
  flush_log_to_extdir && sync

  cd / || true
  resume_volumd
  if [ "$SHUTTING_DOWN" -eq 1 ]; then
    rm -f "$PIDFILE" "$APP_PIDFILE" "$LWE_PIDFILE" "$USB_LWE_PIDFILE" "$FLUSH_SLEEP_PIDFILE" "$KEEPAWAKE_SLEEP_PIDFILE" "$NOFLUSH_FLAG" 2>/dev/null || true
    return
  fi
  restore_services
  resume_kindle_gui

  case "$RUNBIN" in /var/tmp/*) rm -f "$RUNBIN" "${RUNBIN}.stamp" 2>/dev/null || true ;; esac
  rm -f "$PIDFILE" "$APP_PIDFILE" "$LWE_PIDFILE" "$USB_LWE_PIDFILE" "$FLUSH_SLEEP_PIDFILE" "$KEEPAWAKE_SLEEP_PIDFILE" "$NOFLUSH_FLAG" "${VARLOCAL_BIN}.tmp" "${TMP_BIN}.tmp" /var/tmp/crosspoint-pw1-launch.sh 2>/dev/null || true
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
logmsg "starting PW1 launcher (native=$NATIVE_BOOT, uptime $(cut -d' ' -f1 /proc/uptime 2>/dev/null)s)"
start_log_flusher
stage_binary || exit 1

suspend_kindle_gui
pause_volumd
slim_services
release_dont_start_flag
sync_autostart_job
logmsg "running CinderOS from $RUNBIN (uptime $(cut -d' ' -f1 /proc/uptime 2>/dev/null)s)"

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
  usleep 250000 2>/dev/null || true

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
    for _hd in \
      /sys/devices/system/yoshi_hall/yoshi_hall0 \
      /sys/devices/platform/eink_hall \
      /sys/devices/system/wario_hall/wario_hall0
    do
      [ -w "$_hd/hall_enable" ] && echo 1 > "$_hd/hall_enable" 2>/dev/null || true
      [ -w "$_hd/power/wakeup" ] && echo enabled > "$_hd/power/wakeup" 2>/dev/null || true
    done
    for _wp in \
      /sys/devices/platform/yoshi_hall/power/wakeup \
      /sys/devices/platform/wario_hall/power/wakeup
    do
      [ -w "$_wp" ] && echo enabled > "$_wp" 2>/dev/null || true
    done
    HALL_DETECT=""
    for _hd in \
      /sys/devices/system/yoshi_hall/yoshi_hall0 \
      /sys/devices/platform/eink_hall \
      /sys/devices/system/wario_hall/wario_hall0
    do
      if [ -r "$_hd/hall_detect" ]; then
        HALL_DETECT="$_hd/hall_detect"
        break
      fi
    done
    if [ -n "$HALL_DETECT" ]; then
      SLEEP_BY_COVER="$(cat "$HALL_DETECT" 2>/dev/null || echo 0)"
    else
      SLEEP_BY_COVER=0
    fi
    SLEEP_BY_COVER="${SLEEP_BY_COVER:-0}"
    logmsg "entering immediate /sys/power/state mem suspend (hall_detect=$SLEEP_BY_COVER${HALL_DETECT:+, node=$HALL_DETECT})"
    while true; do
      echo mem > /sys/power/state 2>/dev/null
      _mrc=$?
      if [ "$_mrc" -ne 0 ]; then
        logmsg "suspend failed: echo mem > /sys/power/state rc=$_mrc"
        sleep 2
        break
      fi
      # If we slept with the magnetic cover closed and woke due to a background
      # RTC/charger IRQ while the cover is STILL closed, stay asleep.
      if [ "$SLEEP_BY_COVER" = "1" ] && [ -n "$HALL_DETECT" ]; then
        usleep 150000 2>/dev/null || true
        HALL_NOW="$(cat "$HALL_DETECT" 2>/dev/null || echo 0)"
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
    sync
    if [ -f "$STATE_DIR/trial-pending" ]; then
      while kill -0 "$LAUNCHER_PID" 2>/dev/null; do
        if grep -q " /mnt/us " /proc/mounts 2>/dev/null && [ -d "$EXTDIR/bin" ]; then
          if [ -e "$EXTDIR/disable_autostart" ] || touch "$EXTDIR/native_boot" 2>/dev/null; then
            rm -f "$STATE_DIR/trial-pending" 2>/dev/null || true
            sync
            break
          fi
        fi
        sleep 5
      done
    fi
  fi
) </dev/null >/dev/null 2>&1 &

# ---- USB Drive Mode, in place (like the Kindle Keyboard 3) ----
# CinderOS exits 43 after painting its "USB Drive Mode" screen and pre-rendering "USB Connected" to
# /var/tmp. The launcher keeps running and the stock Kindle UI is never started: resume volumd so it
# can lend /mnt/us to the computer, show "USB Connected", wait for eject/unplug, pause volumd again
# and relaunch CinderOS. Nothing here may hold /mnt/us open while it is lent.
USB_CONNECTED_FB4="/var/tmp/cinder-usb-connected.fb4"
USB_PAINTED_FLAG="/var/tmp/cinder-usb-screen-painted"
USB_CANCEL_FLAG="/var/tmp/cinder-usb-cancel"
USB_GADGET="/sys/devices/platform/fsl-usb2-udc/gadget"

usb_cable() {
  for _c in /sys/devices/platform/aplite_charger.0/charging \
            /sys/devices/system/wario_charger/wario_charger0/charging \
            /sys/devices/platform/fsl-usb2-udc/charging; do
    if [ -r "$_c" ]; then
      [ "$(cat "$_c" 2>/dev/null)" = "1" ] && return 0
      return 1
    fi
  done
  return 0
}

usb_us_mounted() {
  grep -q " /mnt/us " /proc/mounts 2>/dev/null
}

usb_lent() {
  if [ -e "$USB_GADGET/gadget-lun0/file" ] && [ -n "$(cat "$USB_GADGET/gadget-lun0/file" 2>/dev/null)" ]; then
    return 0
  fi
  # FW 5.x volumd unmounts the userstore while it is exported to the computer.
  ! usb_us_mounted
}

do_usb_drive_mode() {
  stop_log_flusher
  [ "$DEBUG" -eq 1 ] && mem_snapshot
  flush_log_to_extdir || true
  sync
  cd / || true
  logmsg "USB: drive mode (screen painted=$([ -f "$USB_PAINTED_FLAG" ] && echo y || echo n))"

  # The stock USB screen is drawn by Amazon's blanket service, which can still be running with the
  # GUI stopped. Unload its USB module (as launch.sh does for splash/screensaver) and log what
  # blanket has loaded, in case the module name differs on this firmware.
  if has_cmd lipc-set-prop; then
    logmsg "USB: blanket modules before: $(lipc-get-prop -s com.lab126.blanket load 2>&1 | tr '\n' ' ')"
    for _m in usbms usb usbmode drivemode; do
      lipc-set-prop com.lab126.blanket unload "$_m" >/dev/null 2>&1 || true
    done
  fi

  resume_volumd

  # Wait up to 20 s for the computer to take the drive. A charger never does; a tap cancels.
  rm -f "$USB_CANCEL_FLAG"
  "$RUNBIN" --wait-tap "$USB_CANCEL_FLAG" </dev/null >/dev/null 2>&1 &
  _tap_pid=$!
  _lent=0
  _i=0
  while [ "$_i" -lt 40 ]; do
    if usb_lent; then
      _lent=1
      break
    fi
    if [ -f "$USB_CANCEL_FLAG" ]; then
      logmsg "USB: cancelled by tap"
      break
    fi
    if ! usb_cable; then
      logmsg "USB: cable removed before the drive was lent"
      break
    fi
    # volumd was paused when the cable went in; if it has not picked the plug-in up after 6 s,
    # re-announce it.
    if [ "$_i" -eq 12 ] && has_cmd lipc-send-event; then
      logmsg "USB: drive not lent after 6 s, re-sending hal usbPlugIn"
      lipc-send-event com.lab126.hal usbPlugIn >/dev/null 2>&1 || true
    fi
    usleep 500000 2>/dev/null || sleep 1
    _i=$((_i + 1))
  done
  kill "$_tap_pid" 2>/dev/null || true
  wait "$_tap_pid" 2>/dev/null || true
  rm -f "$USB_CANCEL_FLAG"

  if [ "$_lent" -eq 1 ]; then
    logmsg "USB: drive lent to the computer; waiting for eject/unplug"
    # Draw "USB Connected" and keep it on top for 8 s: CinderOS watches the framebuffer and redraws
    # within ~0.1 s if the stock side paints its own USB screen as the drive is lent.
    if [ -f "$USB_CONNECTED_FB4" ]; then
      _redraws="$("$RUNBIN" --blit-fb4 "$USB_CONNECTED_FB4" 8 </dev/null 2>/dev/null)"
      logmsg "USB: drew USB Connected (rc=$?, redrawn over stock screen ${_redraws:-?} time(s))"
    fi
    while usb_lent; do
      sleep 1
    done
    logmsg "USB: drive returned"
  elif [ "$_i" -ge 40 ]; then
    logmsg "USB: drive not lent within 20 s (charger?)"
  fi

  # Wait (up to 60 s) for volumd to remount /mnt/us before CinderOS needs it again.
  _i=0
  while { ! usb_us_mounted || [ ! -f "$BIN" ]; } && [ "$_i" -lt 60 ]; do
    sleep 1
    _i=$((_i + 1))
  done

  pause_volumd
  rm -f "$USB_CONNECTED_FB4" "$USB_PAINTED_FLAG"
  cd "$CROSSPOINT_STORAGE_ROOT" || exit 1
  # Pick up a CinderOS build copied over USB.
  if ! stage_binary; then
    logmsg "USB: failed to update CinderOS binary"
    exit 1
  fi
  if [ "$STAGE_UPDATED" -eq 1 ]; then
    logmsg "USB: updated CinderOS binary from the userstore (running from $RUNBIN)"
  fi
  start_log_flusher
  logmsg "USB: relaunching CinderOS"
}

# Memory snapshot: /proc/meminfo, tmpfs use, the stock jobs that matter for slimming, and each
# process's resident memory (largest first). Logged on every USB plug-in, so RAM use can be checked
# from the userstore.
mem_snapshot() {
  {
    echo "[PW1-MEM] --- /proc/meminfo ---"
    grep -e "^MemTotal:" -e "^MemFree:" -e "^Buffers:" -e "^Cached:" -e "^Mapped:" -e "^Slab:" -e "^Shmem:" /proc/meminfo 2>/dev/null
    echo "[PW1-MEM] --- tmpfs ---"
    df -k /var /var/local 2>/dev/null | sed 1d
    echo "[PW1-MEM] --- stock jobs (for further slimming) ---"
    if has_cmd status; then
      for _j in x x_monitor lab126_gui lab126_gui_monitor appmgrd pillow todo tmd phd otaupd archive; do
        echo "$_j: $(status "$_j" 2>&1 | head -n 1)"
      done
    fi
    for _p in awesome Xorg blanket appmgrd; do
      _pid="$(pidof "$_p" 2>/dev/null | cut -d' ' -f1)"
      [ -n "$_pid" ] || continue
      _pp="$(sed -n 's/^PPid:[[:space:]]*//p' /proc/$_pid/status 2>/dev/null)"
      echo "$_p pid=$_pid parent=$_pp($(sed -n 's/^Name:[[:space:]]*//p' /proc/$_pp/status 2>/dev/null))"
    done
    echo "[PW1-MEM] --- resident memory by process (kB) ---"
    for _st in /proc/[0-9]*/status; do
      _n="$(sed -n 's/^Name:[[:space:]]*//p' "$_st" 2>/dev/null)"
      _r="$(sed -n 's/^VmRSS:[[:space:]]*\([0-9]*\).*/\1/p' "$_st" 2>/dev/null)"
      [ -n "$_r" ] && echo "$_r $_n"
    done | sort -rn | head -25
  } >> "$TMPLOG" 2>/dev/null
}

# Reboot (45) or power off (46) cleanly: hand volumd back so the userstore unmounts at once (no
# shutdown hang or dirty-filesystem check), save the log, and keep cleanup from starting the stock UI.
# Returns only if the system did not go down.
shutdown_kindle() {
  stop_log_flusher
  stop_keepawake
  SHUTTING_DOWN=1
  resume_volumd
  flush_log_to_extdir || true
  sync
  cd / || true
  if [ "$1" -eq 45 ]; then
    /sbin/reboot >/dev/null 2>&1 || reboot >/dev/null 2>&1
  else
    /sbin/poweroff >/dev/null 2>&1 || poweroff >/dev/null 2>&1 || /sbin/shutdown -h now >/dev/null 2>&1
  fi
  _src=$?
  if [ "$_src" -eq 0 ]; then
    # init is taking the system down; wait to be killed.
    _i=0
    while [ "$_i" -lt 60 ]; do
      sleep 1
      _i=$((_i + 1))
    done
  fi
  logmsg "shutdown command rc=$_src"
  SHUTTING_DOWN=0
  pause_volumd
  cd "$CROSSPOINT_STORAGE_ROOT" || exit 1
  start_log_flusher
}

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
  wait "$CP_PID"
  RC=$?
  CP_PID=""
  stop_sleep_watcher
  stop_usb_watcher
  stop_keepawake

  logmsg "crosspoint exited with rc=$RC"

  if [ "$RC" -eq 42 ]; then
    flush_log_to_extdir || true
    do_hardware_sleep
    continue
  fi

  if [ "$RC" -eq 43 ]; then
    do_usb_drive_mode
    # USB is handled in place, so this launcher never restarts on its own: if a new launch.sh was
    # copied over USB, hand over to it now (it re-copies itself to /var/tmp and relaunches CinderOS).
    if [ -f "$EXTDIR/bin/launch.sh" ] && has_cmd cmp && ! cmp -s "$EXTDIR/bin/launch.sh" "$0"; then
      if [ "$NATIVE_BOOT" -eq 1 ]; then
        logmsg "USB: launch.sh was updated; restarting the launcher"
        stop_log_flusher
        flush_log_to_extdir || true
        rm -f "$PIDFILE"
        trap - EXIT INT TERM
        if [ "$DEBUG" -eq 1 ]; then
          exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot --debug
        else
          exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot
        fi
      else
        logmsg "USB: launch.sh updated (will take effect on next launch)"
      fi
    fi
    continue
  fi

  if [ "$RC" -eq 44 ]; then
    logmsg "restarting CrossPoint cleanly"
    if [ -f "$BIN" ]; then
      stage_binary || logmsg "restart: failed to stage CinderOS binary"
    fi
    usleep 150000 2>/dev/null || true
    continue
  fi

  if [ "$RC" -eq 45 ] || [ "$RC" -eq 46 ]; then
    # Settings -> System -> Power & Session -> Reboot Kindle (45) / Power Down (46).
    if [ "$RC" -eq 45 ]; then _what="reboot"; else _what="power off"; fi
    logmsg "${_what} requested"
    shutdown_kindle "$RC"
    # Still alive: the request failed or never took effect. Go back to CinderOS rather than
    # leaving a frozen screen.
    logmsg "${_what} did not happen; relaunching CinderOS"
    continue
  fi

  break
done
