#!/bin/sh
# CrossPoint Reader launcher for Amazon Kindle Keyboard (3rd Generation)
# Supports:
#   - KUAL launch (pauses cvm or stops framework with --framework-stop)
#   - True Native Boot (--native-boot: framework never started; starts stock OS on exit)
#   - Real hardware suspend-to-RAM via Kindle 3 powerd (exit code 42)
#     triggered by BOTH physical Power slider (goingToScreenSaver -> SIGUSR1)
#     and CrossPoint Menu hold / auto-sleep
#   - Direct USB Drive Mode via volumd (Alt+U -> exit code 43)

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

# Portable command existence check (Kindle 3 BusyBox ash lacks `command -v`)
has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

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
if [ -f "$EXTDIR/bin/crosspoint-kindledx" ]; then
  BIN_NAME="crosspoint-kindledx"
else
  BIN_NAME="crosspoint-kindle3"
fi
BIN="$EXTDIR/bin/$BIN_NAME"
LOGFILE="$EXTDIR/crosspoint.log"
PIDFILE="/var/tmp/crosspoint.pid"
LWE_PIDFILE="/var/tmp/crosspoint-lwe.pid"
VOLUMD_FLAG="/var/tmp/crosspoint-volumd-stopped"
RC5_READY_FLAG="/var/tmp/crosspoint-rc5-ready"

DEBUG=0
STOP_FRAMEWORK=0
FROM_BOOT=0
NATIVE_BOOT=0
EARLY_BOOT=0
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
    --native-boot)
      NATIVE_BOOT=1
      FROM_BOOT=1
      STOP_FRAMEWORK=0
      export CROSSPOINT_K3_SKIP_SPLASH=1
      ;;
    --early)
      EARLY_BOOT=1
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
  if [ "$DEBUG" -eq 1 ] && [ -d "$EXTDIR" ]; then
    echo "[K3-LAUNCH] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$LOGFILE"
  fi
}

if [ ! -f "$BIN" ]; then
  echo "CrossPoint binary not found: $BIN" >&2
  rm -f "$PIDFILE" /var/tmp/crosspoint-launch.sh 2>/dev/null || true
  if [ "$NATIVE_BOOT" -eq 1 ] && [ -x /etc/init.d/framework ]; then
    cd / && /etc/init.d/framework start </dev/null >/dev/null 2>&1 || true
  fi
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

# Prepare executable binary OFF /mnt/us (vfat+fuse unmounts during USB Drive Mode!).
# IMPORTANT: /var/local on Kindle 3 is mounted `ext3 rw,sync`, so writing a ~9 MB binary
# to /var/local takes 35-40 seconds! Always prefer /var/tmp (32 MB RAM tmpfs -> ~0.6s copy,
# 0.0s when unchanged), falling back to /var/local/crosspoint only if /var/tmp lacks space.
file_size_bytes() {
  stat -c %s "$1" 2>/dev/null || ls -ln "$1" 2>/dev/null | awk '{print $5+0}' || echo 0
}

file_mtime_sec() {
  stat -c %Y "$1" 2>/dev/null || echo 0
}

prepare_bin() {
  RUNBIN="$BIN"
  _cache_bin=""
  _stamp_file=""

  # Prefer fast RAM tmpfs (/dev/shm = 125 MB on K3 / ~64 MB on DXG, then /var/tmp = 32 MB).
  # Never touch /var/local (mounted `ext3 rw,sync` -> ~40s to write 9 MB!) unless RAM tmpfs is tiny.
  for _dir in /dev/shm /var/tmp; do
    [ -d "$_dir" ] && [ -w "$_dir" ] || continue
    _cand="$_dir/$BIN_NAME"
    _free="$(df -k "$_dir" 2>/dev/null | awk 'NR>1 && NF>=4 {v=$(NF-2)} END {print v+0}')"
    _exist=0
    if [ -f "$_cand" ]; then
      _exist="$(file_size_bytes "$_cand")"
      _exist=$(( _exist / 1024 ))
    fi
    if [ "$(( ${_free:-0} + ${_exist:-0} ))" -ge 13312 ] 2>/dev/null; then
      _cache_bin="$_cand"
      _stamp_file="$_dir/${BIN_NAME}.stamp"
      break
    fi
  done

  if [ -z "$_cache_bin" ]; then
    _vl_bin="/var/local/crosspoint/$BIN_NAME"
    if [ -w /var/local ] && mkdir -p /var/local/crosspoint 2>/dev/null; then
      _cache_bin="$_vl_bin"
      _stamp_file="/var/local/crosspoint/${BIN_NAME}.stamp"
    else
      _cache_bin="/var/tmp/$BIN_NAME"
      _stamp_file="/var/tmp/${BIN_NAME}.stamp"
    fi
  else
    # Reclaim any old sync-ext3 cached binary once running from fast RAM tmpfs
    rm -f "/var/local/crosspoint/$BIN_NAME" 2>/dev/null || true
  fi

  _src_sz="$(file_size_bytes "$BIN")"
  _src_mt="$(file_mtime_sec "$BIN")"
  _cur_stamp="${_src_sz}:${_src_mt}"
  _old_stamp="$(cat "$_stamp_file" 2>/dev/null || true)"

  _need_copy=1
  if [ -x "$_cache_bin" ] && [ "$_cur_stamp" = "$_old_stamp" ] && [ "$_src_sz" != "0" ]; then
    _dst_sz="$(file_size_bytes "$_cache_bin")"
    if [ "$_src_sz" = "$_dst_sz" ]; then
      _need_copy=0
    fi
  fi
  if [ "$_need_copy" -eq 1 ]; then
    rm -f "$_cache_bin" "${_cache_bin}.tmp" 2>/dev/null || true
    if cp -f "$BIN" "${_cache_bin}.tmp" 2>/dev/null && chmod 755 "${_cache_bin}.tmp"; then
      mv -f "${_cache_bin}.tmp" "$_cache_bin" 2>/dev/null || true
      echo "$_cur_stamp" > "$_stamp_file" 2>/dev/null || true
    fi
  fi
  [ -x "$_cache_bin" ] && RUNBIN="$_cache_bin"
}
prepare_bin

# Default storage root to Kindle USB drive
export CROSSPOINT_STORAGE_ROOT="${CROSSPOINT_STORAGE_ROOT:-/mnt/us}"
mkdir -p "$CROSSPOINT_STORAGE_ROOT/.crosspoint"
for _ff in Bitter-TTF Literata-TTF SourceSerif4-TTF Lexend-TTF; do
  if [ -d "$EXTDIR/fonts/$_ff" ] && [ ! -d "$CROSSPOINT_STORAGE_ROOT/fonts/$_ff" ]; then
    mkdir -p "$CROSSPOINT_STORAGE_ROOT/fonts/$_ff"
    cp -f "$EXTDIR/fonts/$_ff/"*.ttf "$CROSSPOINT_STORAGE_ROOT/fonts/$_ff/" 2>/dev/null || true
  fi
done
if [ -d "$EXTDIR/dictionaries/WordNet-English" ] && [ ! -f "$CROSSPOINT_STORAGE_ROOT/dictionaries/WordNet-English/wordnet.idx" ]; then
  mkdir -p "$CROSSPOINT_STORAGE_ROOT/dictionaries/WordNet-English"
  cp -f "$EXTDIR/dictionaries/WordNet-English/"* "$CROSSPOINT_STORAGE_ROOT/dictionaries/WordNet-English/" 2>/dev/null || true
fi
if [ -f "$EXTDIR/books/Welcome to CinderOS.epub" ] && [ ! -f "$CROSSPOINT_STORAGE_ROOT/.crosspoint/onboarding_done" ] && [ ! -f "$CROSSPOINT_STORAGE_ROOT/documents/Welcome to CinderOS.epub" ]; then
  mkdir -p "$CROSSPOINT_STORAGE_ROOT/documents"
  cp -f "$EXTDIR/books/Welcome to CinderOS.epub" "$CROSSPOINT_STORAGE_ROOT/documents/Welcome to CinderOS.epub" 2>/dev/null || true
fi

CVM_STOPPED=0
FRAMEWORK_STOPPED=0
VOLUMD_STOPPED=0
DAEMONS_SLIMMED=0
SCREENSAVER_HELD=0
ORIG_CPU_GOV=""
ORIG_UP_THRESH=""
ORIG_SAMP_RATE=""
CP_PID=""
WATCHER_PID=""

# Only pause non-D-Bus/non-LIPC background daemons (crond).
# IMPORTANT: NEVER SIGSTOP LIPC/D-Bus daemons (audioServer, wand, tmd, phd, pmond,
# browserd, etc.) because their D-Bus bus names remain registered while frozen,
# causing powerd to block on D-Bus queries and refuse to sleep on Power slider flick!
K3_SLIM_DAEMONS="crond"
K3_RESTORE_DAEMONS="crond"

slim_background_daemons() {
  for _d in $K3_SLIM_DAEMONS; do
    if pidof "$_d" >/dev/null 2>&1; then
      killall -STOP "$_d" 2>/dev/null || true
    fi
  done
  DAEMONS_SLIMMED=1
}

restore_background_daemons() {
  if [ "$DAEMONS_SLIMMED" -eq 1 ]; then
    for _d in $K3_RESTORE_DAEMONS; do
      if pidof "$_d" >/dev/null 2>&1; then
        killall -CONT "$_d" 2>/dev/null || true
      fi
    done
    DAEMONS_SLIMMED=0
  fi
}

apply_saved_wifi_pref() {
  _pref="$CROSSPOINT_STORAGE_ROOT/.crosspoint/wifi_enabled.txt"
  _want_wifi=0
  if [ -f "$_pref" ]; then
    case "$(head -n 1 "$_pref" 2>/dev/null)" in
      1*) _want_wifi=1 ;;
    esac
  fi
  export CROSSPOINT_K3_RADIO_APPLIED=1
  if has_cmd lipc-set-prop && [ "$_want_wifi" -eq 0 ]; then
    # Run in background so D-Bus never stalls CrossPoint startup; com.lab126.cmd
    # wirelessEnable=0 disables Wi-Fi (and 3G WAN if present) in a single clean call.
    (
      lipc-set-prop -i com.lab126.cmd wirelessEnable 0 >/dev/null 2>&1 || true
    ) &
  fi
}

CPU_GOV_PATH="/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"
CPU_DRV_PATH="/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver"
ONDEMAND_DIR="/sys/devices/system/cpu/cpu0/cpufreq/ondemand"
EINK_PWR_TIMER="/sys/devices/platform/eink_fb.0/power_timer_delay"
ORIG_EINK_TIMER=""

boost_cpu_governor() {
  if [ -w "$CPU_GOV_PATH" ]; then
    [ -z "$ORIG_CPU_GOV" ] && ORIG_CPU_GOV="$(cat "$CPU_GOV_PATH" 2>/dev/null || true)"
    _cpu_drv="$(cat "$CPU_DRV_PATH" 2>/dev/null || true)"
    if [ "$_cpu_drv" = "MX31" ]; then
      # Kindle DX (MX31 2.6.22): keep 532 MHz instant wake from WFI while reading so
      # 824x1200 page turns & menus never stall at 266 MHz; restored to ondemand on sleep.
      echo performance > "$CPU_GOV_PATH" 2>/dev/null || echo ondemand > "$CPU_GOV_PATH" 2>/dev/null || true
    else
      echo ondemand > "$CPU_GOV_PATH" 2>/dev/null || true
    fi
  fi
  if [ -d "$ONDEMAND_DIR" ]; then
    if [ -w "$ONDEMAND_DIR/up_threshold" ]; then
      [ -z "$ORIG_UP_THRESH" ] && ORIG_UP_THRESH="$(cat "$ONDEMAND_DIR/up_threshold" 2>/dev/null || true)"
      echo 20 > "$ONDEMAND_DIR/up_threshold" 2>/dev/null || true
    fi
    if [ -w "$ONDEMAND_DIR/sampling_rate" ]; then
      [ -z "$ORIG_SAMP_RATE" ] && ORIG_SAMP_RATE="$(cat "$ONDEMAND_DIR/sampling_rate" 2>/dev/null || true)"
      _min_rate="$(cat "$ONDEMAND_DIR/sampling_rate_min" 2>/dev/null || echo 20000)"
      [ -n "$_min_rate" ] && echo "$_min_rate" > "$ONDEMAND_DIR/sampling_rate" 2>/dev/null || true
    fi
  fi
  # Keep Broadsheet e-ink controller warm for 15s between updates while reading/navigating
  # (avoids ~150-250ms Broadsheet sleep/wake PLL re-init stutter between menu presses/turns).
  if [ -w "$EINK_PWR_TIMER" ]; then
    [ -z "$ORIG_EINK_TIMER" ] && ORIG_EINK_TIMER="$(cat "$EINK_PWR_TIMER" 2>/dev/null || true)"
    echo 15 > "$EINK_PWR_TIMER" 2>/dev/null || true
  fi
}

restore_cpu_governor() {
  if [ -n "$ORIG_EINK_TIMER" ] && [ -w "$EINK_PWR_TIMER" ]; then
    echo "$ORIG_EINK_TIMER" > "$EINK_PWR_TIMER" 2>/dev/null || true
  fi
  if [ -d "$ONDEMAND_DIR" ]; then
    [ -n "$ORIG_UP_THRESH" ] && [ -w "$ONDEMAND_DIR/up_threshold" ] && \
      echo "$ORIG_UP_THRESH" > "$ONDEMAND_DIR/up_threshold" 2>/dev/null || true
    [ -n "$ORIG_SAMP_RATE" ] && [ -w "$ONDEMAND_DIR/sampling_rate" ] && \
      echo "$ORIG_SAMP_RATE" > "$ONDEMAND_DIR/sampling_rate" 2>/dev/null || true
  fi
  if [ -n "$ORIG_CPU_GOV" ] && [ -w "$CPU_GOV_PATH" ]; then
    echo "$ORIG_CPU_GOV" > "$CPU_GOV_PATH" 2>/dev/null || true
  fi
}

start_sleep_watcher() {
  _target_pid="$1"
  rm -f "$LWE_PIDFILE"
  # Physical Power slider on Kindle 3 is a PMIC event handled by powerd (not evdev).
  # Listen for powerd's goingToScreenSaver event and signal CrossPoint (SIGUSR1) so it
  # draws its book-cover sleep screen and exits with code 42 into real hardware suspend.
  # Retry loop handles early Slim Boot launches where powerd/dbus may still be settling.
  if has_cmd lipc-wait-event; then
    (
      while kill -0 "$_target_pid" 2>/dev/null; do
        if ! pidof powerd >/dev/null 2>&1; then
          sleep 1
          continue
        fi
        lipc-wait-event com.lab126.powerd goingToScreenSaver </dev/null >/dev/null 2>&1 &
        _lwepid=$!
        echo "$_lwepid" > "$LWE_PIDFILE"
        wait "$_lwepid" 2>/dev/null
        _rc=$?
        rm -f "$LWE_PIDFILE"
        if ! kill -0 "$_target_pid" 2>/dev/null; then
          exit 0
        fi
        if [ "$_rc" -ne 0 ]; then
          logmsg "lipc-wait-event exited rc=$_rc; retrying in 1s"
          sleep 1
          continue
        fi
        logmsg "powerd goingToScreenSaver detected; signaling CrossPoint pid=$_target_pid"
        if has_cmd lipc-set-prop; then
          lipc-set-prop -i com.lab126.powerd deferSuspend 8 >/dev/null 2>&1 || true
        fi
        kill -USR1 "$_target_pid" 2>/dev/null || true
        # CrossPoint stays alive in RAM across suspend-to-RAM; wait for wake before
        # re-arming goingToScreenSaver so subsequent Power slider flicks work seamlessly!
        lipc-wait-event com.lab126.powerd outOfScreenSaver </dev/null >/dev/null 2>&1 &
        _lwepid=$!
        echo "$_lwepid" > "$LWE_PIDFILE"
        wait "$_lwepid" 2>/dev/null || true
        rm -f "$LWE_PIDFILE"
        sleep 2
      done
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

  # Restore stock CPU frequency governor and background daemons before handing back to Kindle OS
  restore_cpu_governor
  restore_background_daemons

  # Give exit chord keys a brief moment to release before resuming Kindle UI
  usleep 250000 2>/dev/null || true

  # Resume volumd so USB mass storage works again
  if [ "$VOLUMD_STOPPED" -eq 1 ] || [ -f "$VOLUMD_FLAG" ]; then
    killall -CONT volumd 2>/dev/null || true
    VOLUMD_STOPPED=0
    rm -f "$VOLUMD_FLAG" 2>/dev/null || true
  fi

  # Re-enable screensaver / sleep daemon
  if [ "$SCREENSAVER_HELD" -eq 1 ] && has_cmd lipc-set-prop; then
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
    SCREENSAVER_HELD=0
  fi

  # Unlock keypad & fiveway before handing off to stock Kindle UI
  [ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
  [ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true

  # Resume cvm or start stock Kindle framework cleanly
  if [ "$NATIVE_BOOT" -eq 1 ] || [ "$FRAMEWORK_STOPPED" -eq 1 ]; then
    # If Slim Boot skipped non-essential Amazon daemons at boot, start them now
    # before handing back to Amazon's stock framework.
    if [ -d /etc/rc5.d.crosspoint-disabled ]; then
      for _s in /etc/rc5.d.crosspoint-disabled/S*; do
        [ -x "$_s" ] && "$_s" start >/dev/null 2>&1 &
      done
    fi
    if [ -x /etc/init.d/framework ]; then
      cd / && /etc/init.d/framework start </dev/null >/dev/null 2>&1 || true
    fi
    FRAMEWORK_STOPPED=0
    NATIVE_BOOT=0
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
  if [ "$RUNBIN" = "/var/tmp/$BIN_NAME" ]; then
    rm -f "/var/tmp/$BIN_NAME" 2>/dev/null || true
  fi
  rm -f "$PIDFILE" "$LWE_PIDFILE" /var/tmp/crosspoint-launch.sh /var/tmp/crosspoint-usb.log 2>/dev/null || true
}

trap cleanup EXIT INT TERM

# Start fresh debug log on launch
if [ "$DEBUG" -eq 1 ]; then
  : > "$LOGFILE"
  logmsg "starting (native=$NATIVE_BOOT stop_fw=$STOP_FRAMEWORK from_boot=$FROM_BOOT)"
fi

# Keep powerd screensaver enabled (preventScreenSaver=0) so flicking the physical
# Power slider fires goingToScreenSaver immediately (our sleep watcher catches it
# and signals CrossPoint via SIGUSR1 to draw the book cover before suspend-to-RAM).
if has_cmd lipc-set-prop && pidof powerd >/dev/null 2>&1; then
  lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
  SCREENSAVER_HELD=0
fi

# Pause Amazon's framework (or stop it completely if --framework-stop requested;
# skipped in --native-boot because framework was never started)
if [ "$NATIVE_BOOT" -eq 0 ]; then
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
fi

# Pause volumd so plugging in USB does not unmount /mnt/us while CrossPoint is open
if pidof volumd >/dev/null 2>&1; then
  killall -STOP volumd 2>/dev/null && VOLUMD_STOPPED=1 && touch "$VOLUMD_FLAG" 2>/dev/null || true
fi

if [ "$EARLY_BOOT" -eq 1 ]; then
  # Boost CPU & Broadsheet immediately on early boot (re-applied after S98governor too)
  boost_cpu_governor
  # Early Parallel Boot: CrossPoint is launching at S01 while stock S02..S94 boot in
  # the background. Wait for S95framework (RC5_READY_FLAG) + S98governor in a background
  # subshell, then apply powerd wakeUp, Wi-Fi default-off, crond/volumd pause, and tuned ondemand.
  export CROSSPOINT_K3_RADIO_APPLIED=1
  (
    _w=0
    while [ "$_w" -lt 45 ]; do
      [ -f "$RC5_READY_FLAG" ] && break
      sleep 1
      _w=$((_w + 1))
    done
    sleep 2
    if has_cmd lipc-set-prop && pidof powerd >/dev/null 2>&1; then
      lipc-set-prop com.lab126.powerd wakeUp 1 >/dev/null 2>&1 || true
      lipc-set-prop com.lab126.powerd preventScreenSaver 0 >/dev/null 2>&1 || true
    fi
    if pidof volumd >/dev/null 2>&1 && [ ! -f "$VOLUMD_FLAG" ]; then
      killall -STOP volumd 2>/dev/null && touch "$VOLUMD_FLAG" 2>/dev/null || true
    fi
    apply_saved_wifi_pref
    slim_background_daemons
    boost_cpu_governor
  ) &
else
  apply_saved_wifi_pref
  slim_background_daemons
  boost_cpu_governor
fi

cd "$CROSSPOINT_STORAGE_ROOT" || exit 1

# Enter real Kindle 3 hardware suspend-to-RAM via powerd, preserving CrossPoint's
# rendered book-cover sleep screen on /dev/fb0, and block until hardware wake.
do_hardware_sleep() {
  restore_cpu_governor
  sync
  usleep 300000 2>/dev/null || true

  if has_cmd lipc-set-prop && has_cmd lipc-get-prop && pidof powerd >/dev/null 2>&1; then
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
    SCREENSAVER_HELD=0

    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "powerd state before sleep: $PSTATE"

    # Only press virtual power button if powerd is not already in screenSaver/suspend
    case "$PSTATE" in
      *[Ss]creen*[Ss]aver*|*[Ss]uspend*)
        ;;
      *)
        if has_cmd powerd_test; then
          powerd_test -p >/dev/null 2>&1 || true
        fi
        usleep 300000 2>/dev/null || true
        ;;
    esac

    # Re-check powerd state right before blocking so a rapid wake is never missed
    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "powerd state entering wait: $PSTATE"
    case "$PSTATE" in
      *[Aa]ctive*)
        ;;
      *)
        if has_cmd lipc-wait-event; then
          lipc-wait-event com.lab126.powerd outOfScreenSaver >/dev/null 2>&1 || sleep 2
        else
          echo mem > /sys/power/state 2>/dev/null || sleep 2
        fi
        ;;
    esac

    PSTATE="$(lipc-get-prop com.lab126.powerd state 2>/dev/null || true)"
    logmsg "woke from hardware sleep (powerd state: $PSTATE)"
  else
    logmsg "powerd/lipc unavailable; using direct /sys/power/state mem"
    echo mem > /sys/power/state 2>/dev/null || sleep 2
  fi

  # Unlock keypad & fiveway after resume and let wake key bounce settle
  [ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
  [ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true
  boost_cpu_governor
  usleep 150000 2>/dev/null || true
}

# Enter direct USB Drive Mode via volumd without starting Amazon's Java UI.
# Releases all references to /mnt/us, signals volumd userstoreReadyToUnMount=1,
# waits for safe ejection & remount, then returns to relaunch CrossPoint.
do_usb_drive_mode() {
  sync
  cd / || true

  USBLOG="/var/tmp/crosspoint-usb.log"
  : > "$USBLOG"
  usblog() {
    echo "[K3-USB] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$USBLOG"
  }
  usblog "entering USB drive mode (RUNBIN=$RUNBIN)"

  CINDER_USB_UI=0
  if [ -f /var/tmp/cinder-usb-screen-painted ]; then
    CINDER_USB_UI=1
    rm -f /var/tmp/cinder-usb-screen-painted 2>/dev/null || true
  elif has_cmd eips; then
    eips -c 2>/dev/null || true
    eips 4 14 "CinderOS - USB Drive Mode" 2>/dev/null || true
    eips 4 16 "Connect USB cable to transfer books." 2>/dev/null || true
    eips 4 18 "Safely eject when done to resume." 2>/dev/null || true
    eips 4 20 "(Resumes automatically in 60s if no USB)" 2>/dev/null || true
  fi

  # Resume volumd so it can unmount /mnt/us and export USB mass storage
  if [ "$VOLUMD_STOPPED" -eq 1 ] || [ -f "$VOLUMD_FLAG" ]; then
    killall -CONT volumd 2>/dev/null || true
    VOLUMD_STOPPED=0
    rm -f "$VOLUMD_FLAG" 2>/dev/null || true
  fi

  ENTERED_USB=0
  USB_CANCEL_FLAG="/var/tmp/cinder-usb-cancel"
  rm -f "$USB_CANCEL_FLAG" 2>/dev/null || true
  USB_KEY_PID=""
  if has_cmd lipc-get-prop && has_cmd lipc-set-prop && pidof volumd >/dev/null 2>&1; then
    # Native evdev watcher in $RUNBIN (/var/local): pressing Back (158 on K3, 91 on DX)
    # cancels USB wait immediately without waiting 60s.
    "$RUNBIN" --wait-back-key "$USB_CANCEL_FLAG" >/dev/null 2>&1 &
    USB_KEY_PID="$!"

    _i=0
    while [ "$_i" -lt 60 ]; do
      if [ -f "$USB_CANCEL_FLAG" ]; then
        usblog "USB drive mode cancelled by Back key"
        break
      fi
      DM="$(lipc-get-prop com.lab126.volumd driveModeState 2>/dev/null || echo 0)"
      UA="$(lipc-get-prop com.lab126.volumd userstoreIsAvailable 2>/dev/null || echo 1)"
      usblog "wait $_i: driveModeState=$DM userstoreIsAvailable=$UA"
      if [ "$DM" = "1" ]; then
        ENTERED_USB=1
        break
      fi
      # On Kindle 3, volumd sets driveModeState=2 when USB is plugged in and waits
      # for userstoreReadyToUnMount=1 before exporting /dev/mmcblk0p4 (driveModeState=1).
      if [ "$DM" = "2" ] || [ "$UA" = "0" ]; then
        usblog "volumd requesting unmount (dm=$DM); sending userstoreReadyToUnMount=1"
        lipc-set-prop -i com.lab126.volumd userstoreReadyToUnMount 1 >/dev/null 2>&1 || true
      fi
      sleep 1
      _i=$((_i + 1))
    done

    # Stop Back-key watcher immediately (especially before active USB file transfer!)
    if [ -n "$USB_KEY_PID" ]; then
      kill "$USB_KEY_PID" 2>/dev/null || true
      wait "$USB_KEY_PID" 2>/dev/null || true
    fi
    rm -f "$USB_CANCEL_FLAG" 2>/dev/null || true

    if [ "$ENTERED_USB" -eq 1 ]; then
      usblog "USB drive mode ACTIVE (CINDER_USB_UI=$CINDER_USB_UI); waiting for safe eject"
      if [ "$CINDER_USB_UI" -eq 1 ] && [ -f /var/tmp/cinder-usb-connected.fb4 ]; then
        "$RUNBIN" --blit-fb4 /var/tmp/cinder-usb-connected.fb4 2>>"$USBLOG"
        usblog "blit-fb4 rc=$?"
      elif [ "$CINDER_USB_UI" -eq 0 ] && has_cmd eips; then
        eips 4 20 "                                          " 2>/dev/null || true
        eips 4 20 "USB CONNECTED - Safely eject when done." 2>/dev/null || true
      fi

      # Wait until host safely ejects and volumd remounts /mnt/us (fast 250ms poll)
      while true; do
        DM="$(lipc-get-prop com.lab126.volumd driveModeState 2>/dev/null || echo 0)"
        UA="$(lipc-get-prop com.lab126.volumd userstoreIsAvailable 2>/dev/null || echo 0)"
        if [ "$DM" = "0" ] && [ "$UA" = "1" ] && [ -f "$BIN" ]; then
          break
        fi
        usleep 250000 2>/dev/null || sleep 1
      done
      usblog "USB ejected and /mnt/us remounted"
      # Clear the USB Connected screen immediately so the user gets instant feedback
      # even if prepare_bin() needs to copy a newly deployed binary to /var/local.
      if has_cmd eips; then
        eips -c 2>/dev/null || true
        eips 14 20 "Resuming CinderOS..." 2>/dev/null || true
      fi
    else
      usblog "USB drive mode timed out without entering drive mode"
    fi
  else
    usblog "volumd or lipc unavailable"
    sleep 1
  fi

  # Pause volumd again before returning to CrossPoint
  if pidof volumd >/dev/null 2>&1; then
    killall -STOP volumd 2>/dev/null && VOLUMD_STOPPED=1 && touch "$VOLUMD_FLAG" 2>/dev/null || true
  fi

  cd "$CROSSPOINT_STORAGE_ROOT" || exit 1
  usblog "prepare_bin start"
  prepare_bin
  usblog "prepare_bin done (RUNBIN=$RUNBIN need_copy=$_need_copy)"

  # Skip the redundant boot splash when resuming directly from USB Drive Mode
  export CROSSPOINT_K3_SKIP_SPLASH=1

  if [ -f "$USBLOG" ] && [ -d "$EXTDIR" ]; then
    cp -f "$USBLOG" "$EXTDIR/usb.log" 2>/dev/null || true
    [ "$DEBUG" -eq 1 ] && cat "$USBLOG" >> "$LOGFILE" 2>/dev/null || true
  fi
  rm -f "$USBLOG" /var/tmp/cinder-usb-connected.fb4 /var/tmp/cinder-usb-screen-painted /var/tmp/cinder-usb-cancel 2>/dev/null || true
}

# Main run / sleep-wake / USB / restart / reboot loop:
#   exit 42 -> real hardware suspend-to-RAM via powerd, then relaunch straight back
#   exit 43 -> direct USB Drive Mode via volumd, then relaunch straight back
#   exit 44 -> restart CrossPoint cleanly
#   exit 45 -> reboot Kindle cleanly
#   exit 0  -> clean quit back to Kindle OS / KUAL
#   other   -> crash/error -> exit cleanly back to Kindle OS (never bootloop!)
while true; do
  if [ "$DEBUG" -eq 1 ]; then
    "$RUNBIN" >> "$LOGFILE" 2>&1 &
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
    do_usb_drive_mode
    continue
  fi

  if [ "$RC" -eq 44 ]; then
    prepare_bin
    continue
  fi

  if [ "$RC" -eq 45 ]; then
    # Cleanly resume volumd + crond and restore CPU governor BEFORE rebooting so
    # /etc/rc6.d/ unmounts /mnt/us immediately (no shutdown hang or dirty-fs fsck),
    # and prevent cleanup() from starting stock framework mid-reboot.
    restore_cpu_governor
    restore_background_daemons
    if [ "$VOLUMD_STOPPED" -eq 1 ] || [ -f "$VOLUMD_FLAG" ]; then
      killall -CONT volumd 2>/dev/null || true
      VOLUMD_STOPPED=0
      rm -f "$VOLUMD_FLAG" 2>/dev/null || true
    fi
    NATIVE_BOOT=0
    FRAMEWORK_STOPPED=0
    CVM_STOPPED=0
    cd / || true
    sync
    reboot >/dev/null 2>&1 || /sbin/reboot >/dev/null 2>&1 || true
    sleep 10
    exit 0
  fi

  if [ "$RC" -eq 46 ]; then
    # Clean full hardware power-off (runlevel 0 -> /etc/rc0.d/ -> PMIC cutoff).
    restore_cpu_governor
    restore_background_daemons
    if [ "$VOLUMD_STOPPED" -eq 1 ] || [ -f "$VOLUMD_FLAG" ]; then
      killall -CONT volumd 2>/dev/null || true
      VOLUMD_STOPPED=0
      rm -f "$VOLUMD_FLAG" 2>/dev/null || true
    fi
    NATIVE_BOOT=0
    FRAMEWORK_STOPPED=0
    CVM_STOPPED=0
    cd / || true
    sync
    # Clear e-ink display cleanly before PMIC power-off (matches stock Kindle 3 blank power-off screen)
    has_cmd eips && eips -c >/dev/null 2>&1 || true
    poweroff >/dev/null 2>&1 || /sbin/poweroff >/dev/null 2>&1 || halt -p >/dev/null 2>&1 || true
    sleep 10
    exit 0
  fi

  break
done
