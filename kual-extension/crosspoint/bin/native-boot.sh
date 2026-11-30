#!/bin/sh
# True Native Boot handoff script for CrossPoint Reader on Kindle Keyboard 3.
# Spawned in background by /etc/init.d/crosspoint-early (S01) or /etc/init.d/crosspoint-boot (S95)
# so SysV init never blocks and Amazon's Java UI (cvm / framework) never starts.
#
# Automatic safety / recovery guarantees:
#   - Missing native_boot flag, present disable_autostart flag, or missing binary
#     -> transparently execs stock /etc/init.d/framework start (when invoked from S95)
#   - Boot-loop guard (/var/tmp/crosspoint-boot-attempts) prevents retry loops
#   - Exiting CrossPoint (Alt+Q / Sym+Back / Shift+Back) or any crash starts
#     stock /etc/init.d/framework cleanly

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="/mnt/us/extensions/crosspoint"
ATTEMPTS_FILE="/var/tmp/crosspoint-boot-attempts"

EARLY=0
for arg in "$@"; do
  case "$arg" in
    --early) EARLY=1 ;;
  esac
done

fallback_stock() {
  if [ "$EARLY" -eq 1 ]; then
    # Let S95framework handle stock fallback cleanly
    exit 0
  fi
  if [ -x /etc/init.d/framework ]; then
    exec /etc/init.d/framework start
  fi
  exit 1
}

# Step 1: Wait for /mnt/us (and powerd unless running in --early parallel mode)
has_cp_bin() {
  [ -f "$EXTDIR/bin/crosspoint-kindledx" ] || [ -f "$EXTDIR/bin/crosspoint-kindle3" ]
}

i=0
while [ "$i" -lt 12 ]; do
  if [ -f "$EXTDIR/bin/launch.sh" ] && has_cp_bin; then
    if [ "$EARLY" -eq 1 ] || pidof powerd >/dev/null 2>&1; then
      break
    fi
  fi
  sleep 1
  i=$((i + 1))
done

# Step 2: Check enable/escape flags on USB storage
[ -f "$EXTDIR/native_boot" ] || fallback_stock
[ -f "$EXTDIR/disable_autostart" ] && fallback_stock
[ -f "$EXTDIR/bin/launch.sh" ] || fallback_stock
has_cp_bin || fallback_stock

# Step 3: Boot-loop protection (at most one native-boot attempt per kernel boot)
if [ -f "$ATTEMPTS_FILE" ]; then
  fallback_stock
fi
echo "1" > "$ATTEMPTS_FILE" 2>/dev/null || true

# Step 4: Stop boot progressbar & unlock input devices
if [ -f /etc/rc.d/functions ]; then
  . /etc/rc.d/functions
  # Clear RCS_FLAGS_SYSTEM_STARTUP in /proc/bd/rcs_flags (without calling mntroot_ro)
  # so BOTH update_boot_progress() and set_boot_progress() in /etc/rc.d/functions become
  # silent no-ops for all remaining S02..S98 services (never painting over CrossPoint).
  platform_startup_end >/dev/null 2>&1 || true
  [ -n "${FRAMEWORK_STARTED:-}" ] && echo 1 > "${FRAMEWORK_STARTED}" 2>/dev/null || true
  clear_progressbar >/dev/null 2>&1 || true
  wake_screen >/dev/null 2>&1 || true
  wake_input_devices >/dev/null 2>&1 || true
else
  [ -f /sys/devices/platform/eink_fb.0/progressbar ] && echo 101 > /sys/devices/platform/eink_fb.0/progressbar 2>/dev/null || true
  [ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
  [ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true
fi

if [ "$EARLY" -eq 0 ]; then
  (
    if [ -x /usr/bin/lipc-set-prop ]; then
      /usr/bin/lipc-set-prop com.lab126.powerd wakeUp 1 >/dev/null 2>&1 || true
    fi
    if [ -x /etc/init.d/governor ]; then
      /etc/init.d/governor start >/dev/null 2>&1 || true
    fi
  ) &
fi

# Step 5: Launch CrossPoint natively (never started framework; starts it on exit/crash)
EARLY_FLAG=""
[ "$EARLY" -eq 1 ] && EARLY_FLAG="--early"
if [ -f "$EXTDIR/native_boot_debug" ]; then
  exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot --debug $EARLY_FLAG
else
  exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot $EARLY_FLAG
fi
