#!/bin/sh
# Safe background auto-start script for CrossPoint Reader on Kindle Keyboard 3.
# Invoked by /etc/init.d/crosspoint (via /etc/rc5.d/S99crosspoint).
#
# Escape hatches (guaranteed unbrickable):
#   1. Remove /mnt/us/extensions/crosspoint/autostart  OR
#   2. Create /mnt/us/extensions/crosspoint/disable_autostart  OR
#   3. Tap Alt+Q / Sym+Back / Shift+Back inside CrossPoint to return to stock Kindle OS.

EXTDIR="/mnt/us/extensions/crosspoint"

# Wait up to 15 seconds for /mnt/us and powerd to be ready during boot
i=0
while [ "$i" -lt 15 ]; do
  if [ -f "$EXTDIR/bin/launch.sh" ] && [ -f "$EXTDIR/bin/crosspoint-kindle3" ] && pidof powerd >/dev/null 2>&1; then
    break
  fi
  sleep 1
  i=$((i + 1))
done

# Respect enable/disable flags on USB storage
[ -f "$EXTDIR/autostart" ] || exit 0
[ -f "$EXTDIR/disable_autostart" ] && exit 0
[ -f "$EXTDIR/bin/launch.sh" ] || exit 0
[ -f "$EXTDIR/bin/crosspoint-kindle3" ] || exit 0

# Brief settle so powerd/lipc and S95framework finish initializing
sleep 2

# Launch CrossPoint immediately with Amazon's framework stopped (fast boot, max RAM,
# real powerd suspend-to-RAM; exiting CrossPoint restarts Kindle OS cleanly).
exec /bin/sh "$EXTDIR/bin/launch.sh" --framework-stop --boot
