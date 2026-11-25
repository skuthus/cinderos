#!/bin/sh
# True Native Boot handoff script for CrossPoint Reader on Kindle Keyboard 3.
# Spawned in background by /etc/init.d/crosspoint-boot (via /etc/rc5.d/S95framework)
# so SysV init never blocks and Amazon's Java UI (cvm / framework) never starts.
#
# Automatic safety / recovery guarantees:
#   - Missing native_boot flag, present disable_autostart flag, or missing binary
#     -> transparently execs stock /etc/init.d/framework start
#   - Boot-loop guard (/var/tmp/crosspoint-boot-attempts) prevents retry loops
#   - Exiting CrossPoint (Alt+Q / Sym+Back / Shift+Back) or any crash starts
#     stock /etc/init.d/framework cleanly

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="/mnt/us/extensions/crosspoint"
ATTEMPTS_FILE="/var/tmp/crosspoint-boot-attempts"

fallback_stock() {
  if [ -x /etc/init.d/framework ]; then
    exec /etc/init.d/framework start
  fi
  exit 1
}

# Step 1: Wait up to 12 seconds for /mnt/us and powerd to be ready
i=0
while [ "$i" -lt 12 ]; do
  if [ -f "$EXTDIR/bin/launch.sh" ] && [ -f "$EXTDIR/bin/crosspoint-kindle3" ] && pidof powerd >/dev/null 2>&1; then
    break
  fi
  sleep 1
  i=$((i + 1))
done

# Step 2: Check enable/escape flags on USB storage
[ -f "$EXTDIR/native_boot" ] || fallback_stock
[ -f "$EXTDIR/disable_autostart" ] && fallback_stock
[ -f "$EXTDIR/bin/launch.sh" ] || fallback_stock
[ -f "$EXTDIR/bin/crosspoint-kindle3" ] || fallback_stock

# Step 3: Boot-loop protection (at most one native-boot attempt per kernel boot)
if [ -f "$ATTEMPTS_FILE" ]; then
  fallback_stock
fi
echo "1" > "$ATTEMPTS_FILE" 2>/dev/null || true

# Step 4: Clean up boot display / input / powerd state (matching framework & boot_finished)
if [ -f /etc/rc.d/functions ]; then
  . /etc/rc.d/functions
  eink_restart_check >/dev/null 2>&1 || true
  clear_progressbar >/dev/null 2>&1 || true
  wake_screen >/dev/null 2>&1 || true
  wake_input_devices >/dev/null 2>&1 || true
else
  [ -f /sys/devices/platform/eink_fb.0/progressbar ] && echo 101 > /sys/devices/platform/eink_fb.0/progressbar 2>/dev/null || true
  [ -e /proc/keypad ] && echo unlock > /proc/keypad 2>/dev/null || true
  [ -e /proc/fiveway ] && echo unlock > /proc/fiveway 2>/dev/null || true
fi

# Make sure powerd is awake (matches /etc/init.d/boot_finished)
if [ -x /usr/bin/lipc-set-prop ]; then
  /usr/bin/lipc-set-prop com.lab126.powerd wakeUp 1 >/dev/null 2>&1 || true
fi

# Ensure CPU frequency governor is enabled for battery life (normally run in boot_finished)
if [ -x /etc/init.d/governor ]; then
  /etc/init.d/governor start >/dev/null 2>&1 || true
fi

# Clear boot splash screen before CrossPoint opens /dev/fb0
[ -x /usr/sbin/eips ] && /usr/sbin/eips -c >/dev/null 2>&1 || true

# Step 5: Launch CrossPoint natively (never started framework; starts it on exit/crash)
if [ -f "$EXTDIR/native_boot_debug" ]; then
  exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot --debug
else
  exec /bin/sh "$EXTDIR/bin/launch.sh" --native-boot
fi
