#!/bin/sh
# Read-only hardware/system discovery script for Kindle Paperwhite 5 / SE (FW 5.14+).
# Writes diagnostics to /mnt/us/extensions/crosspoint-pw5/pw5-inspect.log (or to $1 if given).

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." 2>/dev/null && pwd -P)"
OUT="${1:-$EXTDIR/pw5-inspect.log}"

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
  echo "=== Kindle Paperwhite 5 Inspect ($(date 2>/dev/null)) ==="
  echo "--- uname ---"
  uname -a
  echo "--- prettyversion ---"
  cat /etc/prettyversion.txt 2>/dev/null || true
  echo "--- serial prefix ---"
  cut -c1-6 /proc/usid 2>/dev/null || true
  echo "--- cpuinfo ---"
  cat /proc/cpuinfo 2>/dev/null || true
  echo "--- meminfo ---"
  head -6 /proc/meminfo 2>/dev/null || true
  echo "--- fb0 ---"
  fbset -i 2>/dev/null || true
  show_dir /sys/class/graphics/fb0
  echo "--- input devices ---"
  cat /proc/bus/input/devices 2>/dev/null || true
  echo "--- frontlight ---"
  show_dir /sys/class/backlight/*
  echo "--- power_supply ---"
  show_dir /sys/class/power_supply/*
  echo "--- hall ---"
  show_dir /sys/devices/platform/eink_hall
  echo "--- power ---"
  cat /sys/power/state 2>/dev/null || true
  echo "--- tools ---"
  for _t in setsid lipc-get-prop lipc-set-prop lipc-wait-event lipc-probe eips fbink usleep wpa_cli; do
    printf '%s: %s\n' "$_t" "$(command -v "$_t" 2>/dev/null || echo missing)"
  done
  if [ -z "$1" ]; then
    echo "--- lipc powerd ---"
    lipc-get-prop com.lab126.powerd flIntensity 2>/dev/null || true
    lipc-get-prop com.lab126.powerd currentAmberLevel 2>/dev/null || true
    lipc-get-prop com.lab126.powerd battLevel 2>/dev/null || true
  fi
  echo "--- processes ---"
  ps w 2>/dev/null || ps 2>/dev/null || true
  echo "--- mounts ---"
  mount 2>/dev/null || true
  echo "--- mntroot ---"
  command -v mntroot 2>/dev/null || echo missing
  cat "$(command -v mntroot 2>/dev/null)" 2>/dev/null || true
  echo "--- upstart dir ---"
  ls -la /etc/upstart/ 2>/dev/null || true
  echo "--- initctl list ---"
  initctl list 2>/dev/null || true
  echo "--- framework.conf ---"
  cat /etc/upstart/framework.conf 2>/dev/null || true
  echo "--- lab126_gui.conf ---"
  cat /etc/upstart/lab126_gui.conf 2>/dev/null || true
  echo "--- x.conf ---"
  cat /etc/upstart/x.conf 2>/dev/null || true
  echo "--- powerd_test -s ---"
  powerd_test -s 2>/dev/null || true
  echo "--- lipc-probe powerd ---"
  lipc-probe -v com.lab126.powerd 2>/dev/null || true
  echo "--- lipc-probe volumd ---"
  lipc-probe -v com.lab126.volumd 2>/dev/null || true
  echo "--- lipc-probe hal ---"
  lipc-probe -v com.lab126.hal 2>/dev/null || true
  echo "--- var/local ---"
  ls -ld /var/local /var/local/system 2>/dev/null || true
} > "$OUT" 2>&1

sync
if [ -x /mnt/us/koreader/fbink ]; then
  /mnt/us/koreader/fbink -q -y 38 "Saved pw5-inspect.log" 2>/dev/null || true
elif [ -x /usr/sbin/eips ]; then
  /usr/sbin/eips 1 38 "Saved pw5-inspect.log" 2>/dev/null || true
fi
