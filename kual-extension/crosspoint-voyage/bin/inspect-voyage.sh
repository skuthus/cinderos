#!/bin/sh
# Read-only hardware/system discovery script for Kindle Voyage.
# Writes diagnostics to /mnt/us/extensions/crosspoint/voyage-inspect.log.

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

EXTDIR="$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)"
OUT="$EXTDIR/voyage-inspect.log"

{
  echo "=== Kindle Voyage Inspect ($(date 2>/dev/null)) ==="
  echo "--- uname ---"
  uname -a
  echo "--- prettyversion ---"
  cat /etc/prettyversion.txt 2>/dev/null || true
  echo "--- usid ---"
  cat /proc/usid 2>/dev/null || true
  echo "--- fbset ---"
  fbset -i 2>/dev/null || true
  echo "--- input devices ---"
  cat /proc/bus/input/devices 2>/dev/null || true
  echo "--- backlight ---"
  ls -la /sys/class/backlight/ /sys/class/backlight/*/* 2>/dev/null || true
  echo "--- battery/charger ---"
  ls -la /sys/devices/system/wario_battery/wario_battery0/ /sys/devices/system/wario_charger/wario_charger0/ 2>/dev/null || true
  echo "--- usb gadget ---"
  ls -la /sys/devices/platform/fsl-usb2-udc/gadget/ 2>/dev/null || true
  echo "--- upstart ---"
  ls -la /etc/upstart/*autostart* /etc/upstart/*framework* /etc/upstart/*gui* /etc/upstart/*volum* 2>/dev/null || true
  echo "--- lipc powerd ---"
  lipc-probe -v com.lab126.powerd 2>/dev/null || true
  echo "--- lipc volumd ---"
  lipc-probe -v com.lab126.volumd 2>/dev/null || true
} > "$OUT" 2>&1

sync
if [ -x /mnt/us/koreader/fbink ]; then
  /mnt/us/koreader/fbink -qpm -y -6 "Voyage inspect saved to voyage-inspect.log" 2>/dev/null || true
elif [ -x /usr/sbin/eips ]; then
  /usr/sbin/eips 1 38 "Voyage inspect saved to voyage-inspect.log" 2>/dev/null || true
fi
