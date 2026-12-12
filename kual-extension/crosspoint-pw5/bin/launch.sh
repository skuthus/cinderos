#!/bin/sh
# CinderOS native launcher for Amazon Kindle Paperwhite 5 / SE (11th Gen, MT8110/MT8113, FW 5.14+).
# Supports:
#   - KUAL launch and Upstart native boot (--native-boot)
#   - Warm-Pause of Amazon's Kindle GUI (SIGSTOP/SIGCONT on awesome/cvm/pillow/statusbar/kppmainapp)
#     for ~2s return to Kindle OS via Settings -> System -> Power & Session -> Exit to Kindle OS
#   - Real hardware suspend-to-RAM via /sys/power/state mem (exit code 42) on Power button or
#     magnetic cover close, preserving CinderOS's 300-PPI sleep screen
#   - In-place USB Drive Mode (exit code 43, never starts Amazon UI), restart (44), reboot (45), power off (46)
#   - Optional --dump-fb (frame capture) and --power-quit (safe test mode where Power exits to Kindle OS)

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

SCRIPT_DIR="$(CDPATH='' cd "$(dirname "$0")" && pwd -P)"
export CROSSPOINT_EXTDIR="${CROSSPOINT_EXTDIR:-$(CDPATH='' cd "$SCRIPT_DIR/.." && pwd -P)}"

# Re-execute from /var/tmp so /mnt/us (FUSE+vfat) has zero open file handles
# when USB Drive Mode exports the userstore to a computer.
if [ "$(dirname "$0")" != "/var/tmp" ]; then
  cp -pf "$0" /var/tmp/crosspoint-pw5-launch.sh
  chmod 755 /var/tmp/crosspoint-pw5-launch.sh
  exec /var/tmp/crosspoint-pw5-launch.sh "$@"
fi

EXTDIR="$CROSSPOINT_EXTDIR"
BIN="$EXTDIR/bin/crosspoint-pw5"
VARLOCAL_BIN="/var/local/cinderos/crosspoint-pw5"
TMP_BIN="/var/tmp/crosspoint-pw5"
RUNBIN="$VARLOCAL_BIN"
TMPLOG="/var/tmp/crosspoint-pw5.log"
LOGFILE="$EXTDIR/cinderos-pw5.log"
PIDFILE="/var/tmp/crosspoint-pw5.pid"
APP_PIDFILE="/var/tmp/crosspoint-pw5-app.pid"
LWE_PIDFILE="/var/tmp/crosspoint-pw5-lwe.pid"
FLUSH_SLEEP_PIDFILE="/var/tmp/crosspoint-pw5-flush-sleep.pid"
NOFLUSH_FLAG="/var/tmp/crosspoint-pw5-noflush"
KEEPAWAKE_SLEEP_PIDFILE="/var/tmp/crosspoint-pw5-ka-sleep.pid"

# Amazon Kindle FW 5.17 GUI processes frozen in RAM (0% CPU, 0 fb writes) during KUAL sessions.
GUI_PAUSE_PROCS="awesome cvm pillow statusbar kppmainapp kb kfxreader webreader pmond"
GUI_RESUME_PROCS="pmond webreader kfxreader kb kppmainapp statusbar pillow cvm awesome"

DEBUG=0
NATIVE_BOOT=0
DUMP_FB=0
POWER_QUIT=0
for arg in "$@"; do
  case "$arg" in
    --debug) DEBUG=1 ;;
    --native-boot) NATIVE_BOOT=1 ;;
    --dump-fb) DUMP_FB=1 ;;
    --power-quit) POWER_QUIT=1 ;;
  esac
done

# Prevent duplicate concurrent instances.
if [ -f "$PIDFILE" ]; then
  OLDPID="$(cat "$PIDFILE" 2>/dev/null || true)"
  if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
    exit 0
  fi
fi
echo $$ > "$PIDFILE"

logmsg() {
  echo "[PW5-LAUNCH] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$TMPLOG"
}

if [ ! -f "$BIN" ]; then
  echo "CrossPoint binary not found: $BIN" >&2
  rm -f "$PIDFILE" /var/tmp/crosspoint-pw5-launch.sh 2>/dev/null || true
  exit 1
fi

# Give KUAL a moment to dismiss its menu and restore neutral priority.
if [ "$NATIVE_BOOT" -eq 0 ]; then
  if [ "$(nice 2>/dev/null)" = "5" ]; then
    usleep 300000 2>/dev/null || sleep 1
    renice -n -5 $$ >/dev/null 2>&1 || true
  else
    usleep 250000 2>/dev/null || true
  fi
fi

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

# Stage binary off /mnt/us (preferring /var/local ext3 flash over /var/tmp RAM tmpfs).
stage_binary() {
  STAGE_UPDATED=0
  [ -f "$BIN" ] || return 1

  _cur_sig="$(file_sig "$BIN")"
  if [ -n "$RUNBIN" ] && [ -f "$RUNBIN" ] && [ -f "${RUNBIN}.stamp" ] && [ -n "$_cur_sig" ]; then
    _cur_run_sz="$(wc -c < "$RUNBIN" 2>/dev/null || echo 0)"
    case "$_cur_run_sz" in ''|*[!0-9]*) _cur_run_sz=0 ;; esac
    _stamp="$(cat "${RUNBIN}.stamp" 2>/dev/null || true)"
    if [ "${_cur_sig} ${_cur_run_sz}" = "$_stamp" ]; then
      stage_finish_unchanged
      return $?
    fi
  fi

  if [ -n "$RUNBIN" ] && [ -f "$RUNBIN" ] && has_cmd cmp && cmp -s "$BIN" "$RUNBIN"; then
    stage_finish_unchanged || return 1
    write_stage_stamp
    return 0
  fi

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
export CROSSPOINT_PW5_CRASH_LOG="$EXTDIR/crash.log"
export CROSSPOINT_K3_RADIO_APPLIED="1"
if [ "$POWER_QUIT" -eq 1 ]; then
  export CROSSPOINT_PW5_POWER_ACTION="quit"
else
  unset CROSSPOINT_PW5_POWER_ACTION
fi
if [ -e "$EXTDIR/disable_auto_usb" ]; then
  export CROSSPOINT_PW5_DISABLE_AUTO_USB="1"
fi
if [ "$DEBUG" -eq 1 ]; then
  export CROSSPOINT_PW5_DEBUG_TOUCH="1"
fi
if [ "$DUMP_FB" -eq 1 ]; then
  mkdir -p /mnt/us/screenshots/frames
  export CROSSPOINT_PW5_DUMP_FB="/mnt/us/screenshots/frames/frame"
fi

mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint"

GUI_MODE="none"
PILLOW_DISABLED=0
VOLUMD_STOPPED=0
CP_PID=""
WATCHER_PID=""
KEEPAWAKE_PID=""
FLUSH_PID=""
SHUTTING_DOWN=0

kaf_is_warm() {
  pidof cvm >/dev/null 2>&1 || pidof kppmainapp >/dev/null 2>&1 || return 1
  if has_cmd lipc-probe; then
    lipc-probe -l 2>/dev/null | grep -Eqx "com\.lab126\.(kaf|kppmainapp)" && return 0
  fi
  pidof awesome >/dev/null 2>&1
}

suspend_kindle_gui() {
  if [ "$GUI_MODE" != "none" ]; then
    return
  fi

  if has_cmd lipc-set-prop; then
    # PW5 CinderOS grabs bd71828-pwrkey (EVIOCGRAB) and polls eink_hall directly,
    # so keep powerd's screensaver disabled for the entire session (including USB mode)
    # to prevent Amazon's stock screensaver from painting over CinderOS or wedging powerd.
    lipc-set-prop -i com.lab126.powerd preventScreenSaver 1 >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket unload splash >/dev/null 2>&1 || true
    lipc-set-prop com.lab126.blanket unload screensaver >/dev/null 2>&1 || true
  fi

  if [ "$NATIVE_BOOT" -eq 0 ] && kaf_is_warm; then
    logmsg "Kindle GUI warm -> SIGSTOP pause mode (instant return ready)"
    if has_cmd lipc-set-prop; then
      lipc-set-prop com.lab126.pillow disableEnablePillow disable >/dev/null 2>&1 || true
      PILLOW_DISABLED=1
      usleep 150000 2>/dev/null || true
    fi
    for _p in $GUI_PAUSE_PROCS; do
      killall -STOP "$_p" 2>/dev/null || true
    done
    usleep 150000 2>/dev/null || true
    GUI_MODE="paused"
  else
    logmsg "Kindle GUI not warm / native boot -> ensuring lab126_gui stopped"
    trap "" TERM
    if has_cmd stop; then
      stop lab126_gui >/dev/null 2>&1 || true
    fi
    usleep 600000 2>/dev/null || sleep 1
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
    if [ "$PILLOW_DISABLED" -eq 1 ] && has_cmd lipc-set-prop; then
      lipc-set-prop com.lab126.pillow disableEnablePillow enable >/dev/null 2>&1 || true
      PILLOW_DISABLED=0
    fi
    usleep 200000 2>/dev/null || true
    if has_cmd lipc-set-prop; then
      lipc-set-prop -s com.lab126.appmgrd start "app://com.lab126.booklet.home" >/dev/null 2>&1 || true
    fi
    if [ -x /usr/sbin/eips ]; then
      /usr/sbin/eips -f '' 2>/dev/null || true
    fi
  else
    logmsg "starting lab126_gui (cold start)"
    rm -f "$DONT_START_FLAG"
    if has_cmd start; then
      cd / && start lab126_gui >/dev/null 2>&1 || true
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

SLIM_JOBS="todo tmd phd otaupd archive"
SLIM_GUI_JOBS="appmgrd x"
STOPPED_JOBS=""
FB_ROTATE_NODE="/sys/class/graphics/fb0/rotate"
DONT_START_FLAG="/mnt/us/DONT_START_FRAMEWORK"
JOB_SRC="$EXTDIR/crosspoint-autostart.conf"
JOB_DST="/etc/upstart/crosspoint-autostart.conf"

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

sync_autostart_job() {
  [ -f "$EXTDIR/native_boot" ] && [ -f "$JOB_SRC" ] && [ -f "$JOB_DST" ] || return
  has_cmd cmp && ! cmp -s "$JOB_SRC" "$JOB_DST" || return
  if { has_cmd mntroot && mntroot rw >/dev/null 2>&1; } || mount -o rw,remount / >/dev/null 2>&1; then
    cp -f "$JOB_SRC" "$JOB_DST" && chmod 644 "$JOB_DST"
    sync
    { has_cmd mntroot && mntroot ro >/dev/null 2>&1; } || mount -o ro,remount / >/dev/null 2>&1 || true
    logmsg "synced $JOB_DST from userstore"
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
  if [ -n "$_rot" ] && [ "$(cat "$FB_ROTATE_NODE" 2>/dev/null)" != "$_rot" ]; then
    echo "$_rot" > "$FB_ROTATE_NODE" 2>/dev/null || true
    logmsg "slim: restored fb rotation $_rot"
  fi
  logmsg "slim: stopped:${STOPPED_JOBS:- none}"
}

restore_services() {
  [ -n "$STOPPED_JOBS" ] || return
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

app_pid() {
  _ap="$(cat "$APP_PIDFILE" 2>/dev/null || true)"
  if [ -n "$_ap" ] && kill -0 "$_ap" 2>/dev/null; then
    echo "$_ap"
  else
    echo "$1"
  fi
}

stop_child_with_pidfile() {
  _sc_parent="$1"
  _sc_pidfile="$2"
  [ -n "$_sc_parent" ] && kill "$_sc_parent" 2>/dev/null || true
  if [ -f "$_sc_pidfile" ]; then
    _sc_child="$(cat "$_sc_pidfile" 2>/dev/null || true)"
    [ -n "$_sc_child" ] && kill "$_sc_child" 2>/dev/null || true
  fi
  [ -n "$_sc_parent" ] && wait "$_sc_parent" 2>/dev/null || true
  rm -f "$_sc_pidfile"
}

start_sleep_watcher() {
  _target_pid="$1"
  rm -f "$LWE_PIDFILE"
  has_cmd lipc-wait-event || return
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

stop_sleep_watcher() {
  stop_child_with_pidfile "$WATCHER_PID" "$LWE_PIDFILE"
  WATCHER_PID=""
}

start_keepawake() {
  has_cmd lipc-set-prop || return
  rm -f "$KEEPAWAKE_SLEEP_PIDFILE"
  (
    cd / || true
    while kill -0 "$1" 2>/dev/null; do
      lipc-set-prop -i com.lab126.powerd preventScreenSaver 1 >/dev/null 2>&1 || true
      lipc-set-prop -i com.lab126.powerd touchScreenSaverTimeout 1 >/dev/null 2>&1 || true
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

append_kernel_log() {
  if has_cmd dmesg; then
    echo "[PW5-LAUNCH] --- dmesg tail ---" >> "$TMPLOG"
    dmesg 2>/dev/null | tail -n 40 >> "$TMPLOG" 2>/dev/null || true
  fi
}

flush_log_to_extdir() {
  [ -f "$TMPLOG" ] && [ -d "$EXTDIR/bin" ] || return 1
  cp -f "$TMPLOG" "$LOGFILE" 2>/dev/null || true
  return 0
}

cleanup() {
  stop_log_flusher
  stop_sleep_watcher
  stop_keepawake

  if [ -n "$CP_PID" ] && kill -0 "$CP_PID" 2>/dev/null; then
    kill "$(app_pid "$CP_PID")" "$CP_PID" 2>/dev/null || true
    CP_PID=""
  fi

  logmsg "cleanup (rc=${RC:-none}, mnt_us=$(grep -q " /mnt/us " /proc/mounts 2>/dev/null && echo mounted || echo gone))"
  case "${RC:-0}" in 0|42|43|44|45|46) ;; *) append_kernel_log ;; esac

  flush_log_to_extdir && sync

  cd / || true
  resume_volumd
  if [ "$SHUTTING_DOWN" -eq 1 ]; then
    rm -f "$PIDFILE" "$APP_PIDFILE" "$LWE_PIDFILE" "$FLUSH_SLEEP_PIDFILE" "$KEEPAWAKE_SLEEP_PIDFILE" "$NOFLUSH_FLAG" 2>/dev/null || true
    return
  fi
  restore_services
  resume_kindle_gui

  case "$RUNBIN" in /var/tmp/*) rm -f "$RUNBIN" "${RUNBIN}.stamp" 2>/dev/null || true ;; esac
  rm -f "$PIDFILE" "$APP_PIDFILE" "$LWE_PIDFILE" "$FLUSH_SLEEP_PIDFILE" "$KEEPAWAKE_SLEEP_PIDFILE" "$NOFLUSH_FLAG" \
        "${VARLOCAL_BIN}.tmp" "${TMP_BIN}.tmp" /var/tmp/crosspoint-pw5-launch.sh 2>/dev/null || true
}

trap cleanup EXIT INT TERM

if [ -s "$TMPLOG" ] && [ -d "$EXTDIR" ]; then
  cp -f "$TMPLOG" "$EXTDIR/cinderos-pw5.prev.log" 2>/dev/null || true
elif [ -s "$LOGFILE" ] && [ -d "$EXTDIR" ]; then
  cp -f "$LOGFILE" "$EXTDIR/cinderos-pw5.prev.log" 2>/dev/null || true
fi
: > "$TMPLOG"
LAUNCHER_PID=$$
{
  echo "=== CinderOS PW5 Launch ($(date 2>/dev/null)) ==="
  echo "[PW5-LAUNCH] extdir=$EXTDIR native=$NATIVE_BOOT power_quit=$POWER_QUIT dump_fb=$DUMP_FB"
  uname -a 2>/dev/null || true
  cat /etc/prettyversion.txt 2>/dev/null || true
} >> "$TMPLOG" 2>&1

start_log_flusher
stage_binary || exit 1

suspend_kindle_gui
pause_volumd
slim_services
release_dont_start_flag
sync_autostart_job
logmsg "running CinderOS from $RUNBIN (uptime $(cut -d' ' -f1 /proc/uptime 2>/dev/null)s)"

# Real hardware suspend-to-RAM on Kindle Paperwhite 5 (preserves CinderOS sleep screen).
do_hardware_sleep() {
  sync

  # Save and cut dual-channel frontlight directly via sysfs (instant, never stalls on powerd LIPC).
  BL0="/sys/class/backlight/fp9966-bl0/brightness"
  BL1="/sys/class/backlight/fp9966-bl1/brightness"
  SAVED_BL0="$(cat "$BL0" 2>/dev/null || echo "")"
  SAVED_BL1="$(cat "$BL1" 2>/dev/null || echo "")"
  [ -w "$BL0" ] && echo 0 > "$BL0" 2>/dev/null || true
  [ -w "$BL1" ] && echo 0 > "$BL1" 2>/dev/null || true

  # Wait briefly for the final e-ink sleep-screen waveform + Power button release to settle.
  usleep 350000 2>/dev/null || true

  HALL_DIR="/sys/devices/platform/eink_hall"
  [ -w "$HALL_DIR/hall_enable" ] && echo 1 > "$HALL_DIR/hall_enable" 2>/dev/null || true
  [ -w "$HALL_DIR/power/wakeup" ] && echo enabled > "$HALL_DIR/power/wakeup" 2>/dev/null || true
  HALL_DETECT=""
  [ -r "$HALL_DIR/hall_detect" ] && HALL_DETECT="$HALL_DIR/hall_detect"
  SLEEP_BY_COVER="$(cat "$HALL_DETECT" 2>/dev/null || echo 0)"
  SLEEP_BY_COVER="${SLEEP_BY_COVER:-0}"
  logmsg "entering /sys/power/state mem suspend (hall_detect=$SLEEP_BY_COVER, bl=${SAVED_BL0:-?}/${SAVED_BL1:-?})"

  _retries=0
  while true; do
    _err="$(echo mem > /sys/power/state 2>&1)"
    _mrc=$?
    if [ "$_mrc" -ne 0 ]; then
      _retries=$((_retries + 1))
      if [ "$_retries" -le 5 ] || [ "$((_retries % 10))" -eq 0 ]; then
        logmsg "suspend attempt #$_retries failed (rc=$_mrc${_err:+, err=$_err})"
      fi
      if [ "$_retries" -eq 1 ] && [ -r /sys/power/wake_lock ]; then
        _wl="$(cat /sys/power/wake_lock 2>/dev/null || true)"
        [ -n "$_wl" ] && logmsg "active kernel wake_lock: $_wl"
      fi
      # Never fall back to powerd powerButton/outOfScreenSaver: when lab126_gui is stopped,
      # powerd paints Amazon's stock screensaver and wedges waiting on GUI LIPC clients.
      # Instead wait directly on KEY_POWER / hall_detect while periodically retrying mem suspend.
      if [ "$_retries" -lt 6 ]; then
        _wait_ms=500
      else
        _wait_ms=5000
      fi
      "$RUNBIN" --wait-wake "$_wait_ms" "$SLEEP_BY_COVER" </dev/null >/dev/null 2>&1
      _wrc=$?
      if [ "$_wrc" -eq 0 ]; then
        logmsg "wake event received while waiting for mem suspend"
        break
      fi
      continue
    fi
    _retries=0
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

  # Restore exact pre-sleep warm+cool frontlight immediately on wake.
  [ -n "$SAVED_BL0" ] && [ -w "$BL0" ] && echo "$SAVED_BL0" > "$BL0" 2>/dev/null || true
  [ -n "$SAVED_BL1" ] && [ -w "$BL1" ] && echo "$SAVED_BL1" > "$BL1" 2>/dev/null || true
  logmsg "woke from hardware sleep"
  usleep 150000 2>/dev/null || true
}

cd "$CROSSPOINT_STORAGE_ROOT" || exit 1

# Boot health timer for native-boot trial promotion (no-op unless Step 3 native boot is enabled).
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

# ---- In-place USB Drive Mode (RC=43) ----
USB_CONNECTED_FB4="/var/tmp/cinder-usb-connected.fb4"
USB_PAINTED_FLAG="/var/tmp/cinder-usb-screen-painted"
USB_CANCEL_FLAG="/var/tmp/cinder-usb-cancel"

usb_cable() {
  if [ -r /sys/class/power_supply/bd71827_ac/online ]; then
    [ "$(cat /sys/class/power_supply/bd71827_ac/online 2>/dev/null)" = "1" ] && return 0
    return 1
  fi
  return 0
}

usb_us_mounted() {
  grep -q " /mnt/us " /proc/mounts 2>/dev/null
}

usb_lent() {
  if has_cmd lipc-get-prop; then
    _dms="$(lipc-get-prop -i com.lab126.volumd driveModeState 2>/dev/null || echo 0)"
    [ "$_dms" = "1" ] && return 0
  fi
  ! usb_us_mounted
}

do_usb_drive_mode() {
  stop_log_flusher
  flush_log_to_extdir || true
  sync
  cd / || true
  logmsg "USB: drive mode (screen painted=$([ -f "$USB_PAINTED_FLAG" ] && echo y || echo n))"

  if has_cmd lipc-set-prop; then
    lipc-set-prop -i com.lab126.powerd preventScreenSaver 1 >/dev/null 2>&1 || true
    for _m in usbms usb usbmode drivemode; do
      lipc-set-prop com.lab126.blanket unload "$_m" >/dev/null 2>&1 || true
    done
  fi

  resume_volumd

  # Wait up to 20s for the computer to mount /mnt/us. A tap cancels.
  rm -f "$USB_CANCEL_FLAG"
  "$RUNBIN" --wait-tap "$USB_CANCEL_FLAG" </dev/null >/dev/null 2>&1 &
  _tap_pid=$!
  _lent=0
  _saw_cable=0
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
    if usb_cable; then
      _saw_cable=1
    elif [ "$_saw_cable" -eq 1 ]; then
      logmsg "USB: cable removed before drive was lent"
      break
    fi
    usleep 500000 2>/dev/null || sleep 1
    _i=$((_i + 1))
  done
  kill "$_tap_pid" 2>/dev/null || true
  wait "$_tap_pid" 2>/dev/null || true
  rm -f "$USB_CANCEL_FLAG"

  if [ "$_lent" -eq 1 ]; then
    logmsg "USB: drive lent to computer; waiting for eject/unplug"
    if [ -f "$USB_CONNECTED_FB4" ]; then
      _redraws="$("$RUNBIN" --blit-fb4 "$USB_CONNECTED_FB4" 8 </dev/null 2>/dev/null)"
      logmsg "USB: drew USB Connected (rc=$?, redrawn ${_redraws:-0} time(s))"
    fi
    while usb_lent; do
      sleep 1
    done
    logmsg "USB: drive returned"
  elif [ "$_i" -ge 40 ]; then
    logmsg "USB: drive not lent within 20s (charger?)"
  fi

  _i=0
  while { ! usb_us_mounted || [ ! -f "$BIN" ]; } && [ "$_i" -lt 60 ]; do
    sleep 1
    _i=$((_i + 1))
  done

  pause_volumd
  rm -f "$USB_CONNECTED_FB4" "$USB_PAINTED_FLAG"
  cd "$CROSSPOINT_STORAGE_ROOT" || exit 1
  if [ "$_lent" -eq 1 ]; then
    mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint" 2>/dev/null || true
    touch "$CROSSPOINT_STORAGE_ROOT/.crosspoint/library.dirty" 2>/dev/null || true
    logmsg "USB: marked library index dirty for auto-reindex"
  fi
  if ! stage_binary; then
    logmsg "USB: failed to re-stage binary"
    exit 1
  fi
  [ "$STAGE_UPDATED" -eq 1 ] && logmsg "USB: updated CinderOS binary from userstore"
  start_log_flusher
  logmsg "USB: relaunching CinderOS"
}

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

# Main run / sleep-wake / USB loop
while true; do
  if [ -f "$TMPLOG" ] && [ "$(wc -c < "$TMPLOG" 2>/dev/null || echo 0)" -gt 262144 ]; then
    tail -c 131072 "$TMPLOG" > "$TMPLOG.tmp" 2>/dev/null && mv -f "$TMPLOG.tmp" "$TMPLOG"
  fi
  rm -f "$APP_PIDFILE"
  "$RUNBIN" >> "$TMPLOG" 2>&1 &
  CP_PID=$!

  start_keepawake "$CP_PID"
  wait "$CP_PID"
  RC=$?
  CP_PID=""
  stop_keepawake

  logmsg "crosspoint exited with rc=$RC"

  if [ "$RC" -eq 42 ]; then
    flush_log_to_extdir || true
    do_hardware_sleep
    continue
  fi

  if [ "$RC" -eq 43 ]; then
    do_usb_drive_mode
    if [ -f "$EXTDIR/bin/launch.sh" ] && has_cmd cmp && ! cmp -s "$EXTDIR/bin/launch.sh" "$0"; then
      if [ "$NATIVE_BOOT" -eq 1 ]; then
        logmsg "USB: launch.sh updated; restarting launcher"
        stop_log_flusher
        flush_log_to_extdir || true
        rm -f "$PIDFILE"
        trap - EXIT INT TERM
        if [ "$DEBUG" -eq 1 ]; then
          exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot --debug
        else
          exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot
        fi
      fi
    fi
    continue
  fi

  if [ "$RC" -eq 44 ]; then
    logmsg "restarting CinderOS cleanly"
    [ -f "$BIN" ] && stage_binary || true
    usleep 150000 2>/dev/null || true
    continue
  fi

  if [ "$RC" -eq 45 ] || [ "$RC" -eq 46 ]; then
    shutdown_kindle "$RC"
    continue
  fi

  break
done
