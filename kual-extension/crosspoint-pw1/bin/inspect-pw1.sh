#!/bin/sh
# Read-only hardware/system discovery script for Kindle Paperwhite 2012 (FW 5.x).
# Writes diagnostics to /mnt/us/extensions/crosspoint/pw1-inspect.log (or to $1 if given).
# Also run once by the CinderOS OTA installer so the first install leaves a hardware report.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." 2>/dev/null && pwd -P)"
OUT="${1:-$EXTDIR/pw1-inspect.log}"

show_dir() {
  for _d in "$@"; do
    [ -d "$_d" ] || continue
    echo "[$_d]"
    for _f in "$_d"/*; do
      [ -f "$_f" ] || continue
      printf '  %s = %s\n' "$(basename "$_f")" "$(head -c 120 "$_f" 2>/dev/null | tr '\n' ' ')"
    done
  done
}

{
  echo "=== Kindle Paperwhite Inspect ($(date 2>/dev/null)) ==="
  echo "--- uname ---"
  uname -a
  echo "--- prettyversion ---"
  cat /etc/prettyversion.txt 2>/dev/null || true
  echo "--- serial prefix ---"
  cut -c1-4 /proc/usid 2>/dev/null || true
  echo "--- cpuinfo ---"
  cat /proc/cpuinfo 2>/dev/null || true
  echo "--- meminfo ---"
  head -5 /proc/meminfo 2>/dev/null || true
  echo "--- fb0 ---"
  fbset -i 2>/dev/null || true
  show_dir /sys/class/graphics/fb0
  echo "--- input devices ---"
  cat /proc/bus/input/devices 2>/dev/null || true
  echo "--- frontlight ---"
  show_dir /sys/devices/system/fl_tps6116x/fl_tps6116x0 /sys/class/backlight/*
  echo "--- battery/charger ---"
  show_dir /sys/devices/system/yoshi_battery/yoshi_battery0 /sys/devices/platform/aplite_charger.0
  echo "--- usb gadget ---"
  show_dir /sys/devices/platform/fsl-usb2-udc /sys/devices/platform/fsl-usb2-udc/gadget
  echo "--- hall ---"
  show_dir /sys/devices/platform/eink_hall /sys/devices/system/yoshi_hall/yoshi_hall0
  echo "--- power ---"
  cat /sys/power/state 2>/dev/null || true
  echo "--- mounts ---"
  cat /proc/mounts 2>/dev/null || true
  echo "--- upstart jobs ---"
  ls /etc/upstart/ 2>/dev/null || true
  echo "--- framework_ready emitters ---"
  grep -l 'framework_ready' /etc/upstart/*.conf 2>/dev/null || true
  echo "--- tools ---"
  for _t in setsid lipc-get-prop lipc-set-prop lipc-wait-event lipc-probe eips fbink mntroot usleep wpa_cli start stop status; do
    printf '%s: %s\n' "$_t" "$(command -v "$_t" 2>/dev/null || echo missing)"
  done
  # lipc-probe can block while Amazon services are down (e.g. inside the OTA updater),
  # so only probe LIPC when run interactively from KUAL / CinderOS.
  if [ -z "$1" ]; then
    echo "--- lipc powerd ---"
    lipc-probe -v com.lab126.powerd 2>/dev/null || true
    echo "--- lipc volumd ---"
    lipc-probe -v com.lab126.volumd 2>/dev/null || true
  fi
  echo "--- processes ---"
  ps w 2>/dev/null || ps 2>/dev/null || true
} > "$OUT" 2>&1

sync
if [ -z "$1" ]; then
  if [ -x /usr/sbin/eips ]; then
    /usr/sbin/eips 1 38 "Saved pw1-inspect.log" 2>/dev/null || true
  fi
fi
