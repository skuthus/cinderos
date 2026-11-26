#!/bin/sh
# Detached USB Drive Mode handoff watcher for CrossPoint Reader on Kindle Voyage.
# Spawned from /var/tmp by launch.sh right as launch.sh exits and restarts lab126_gui,
# so ZERO CrossPoint processes or file handles remain on /mnt/us while volumd exports
# the USB drive to the computer (mirrors Primer's proven Voyage USB handoff).

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

DEBUG="${1:-0}"
PIDFILE="/var/tmp/crosspoint-usb-handoff.pid"
LOG="/var/tmp/crosspoint-usb-handoff.log"
GADGET="/sys/devices/platform/fsl-usb2-udc/gadget"
EXTDIR="/mnt/us/extensions/crosspoint"
LAUNCH="$EXTDIR/bin/launch.sh"

# Prevent duplicate concurrent handoff watchers
if [ -f "$PIDFILE" ]; then
  OLDPID="$(cat "$PIDFILE" 2>/dev/null || true)"
  if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
    exit 0
  fi
fi
echo $$ > "$PIDFILE"
trap 'rm -f "$PIDFILE" /var/tmp/crosspoint-usb-handoff.sh 2>/dev/null || true' EXIT INT TERM

log() { echo "$(date +%T 2>/dev/null) $*" >> "$LOG"; }

computer() {
  [ -e "$GADGET/connected" ] && [ "$(cat "$GADGET/connected" 2>/dev/null)" = "1" ]
}

lent() {
  [ -e "$GADGET/gadget-lun0/file" ] && [ -n "$(cat "$GADGET/gadget-lun0/file" 2>/dev/null)" ]
}

reachable() {
  [ -f "$LAUNCH" ] && ! lent
}

framework_up() {
  has_cmd status && status framework 2>/dev/null | grep -q "start/running" && \
    has_cmd lipc-get-prop && lipc-get-prop com.lab126.blanket load >/dev/null 2>&1
}

state() {
  echo "computer=$(computer && echo y || echo n) lent=$(lent && echo y || echo n) reachable=$(reachable && echo y || echo n)"
}

cd / || true
echo "---" >> "$LOG"
log "handoff: start, $(state)"

# Give launch.sh cleanup + start lab126_gui a moment to hand /mnt/us over to volumd
sleep 2

# Wait up to 60s for the Kindle to lend the USB drive to the computer
LENT_SEEN=0
i=0
while ! lent && computer && [ "$i" -lt 60 ]; do
  sleep 1
  i=$((i + 1))
done

if lent; then
  LENT_SEEN=1
  log "drive lent after ${i}s, waiting for eject/unplug"
  while lent; do
    sleep 1
  done
  log "drive returned, $(state)"
else
  log "drive never lent (${i}s), $(state)"
fi

# Wait up to 120s for /mnt/us and CrossPoint files to be mounted again
i=0
while ! reachable && [ "$i" -lt 120 ]; do
  sleep 1
  i=$((i + 1))
done
sleep 4
log "after settle, $(state)"

# Wait up to 90s for Kindle framework to settle so stopping lab126_gui won't leave half-started daemons
i=0
while ! framework_up && [ "$i" -lt 90 ]; do
  sleep 1
  i=$((i + 1))
done
log "framework $(framework_up && echo "up after ${i}s" || echo "not up after ${i}s")"
sleep 3

if [ -d "$EXTDIR" ]; then
  cp -f "$LOG" "$EXTDIR/voyage-usb-handoff.log" 2>/dev/null || true
fi

if [ -e "$EXTDIR/disable_autostart" ]; then
  log "disable_autostart present, staying in Kindle UI"
elif [ "$LENT_SEEN" -eq 0 ] && computer; then
  # Anti-loop guard: cable is still attached to a computer that never mounted USBMS.
  # Stay safely in Kindle UI instead of bouncing back and forth.
  log "computer still connected without USB lend; staying in Kindle UI to prevent loop"
elif reachable; then
  log "relaunching CrossPoint"
  if [ -d "$EXTDIR" ]; then
    cp -f "$LOG" "$EXTDIR/voyage-usb-handoff.log" 2>/dev/null || true
  fi
  rm -f "$PIDFILE" 2>/dev/null || true
  cd / || true
  if [ "$DEBUG" = "1" ]; then
    exec /bin/sh "$LAUNCH" --native-boot --debug </dev/null >/dev/null 2>&1
  else
    exec /bin/sh "$LAUNCH" --native-boot </dev/null >/dev/null 2>&1
  fi
else
  log "CrossPoint not reachable, giving up"
fi

if [ -d "$EXTDIR" ]; then
  cp -f "$LOG" "$EXTDIR/voyage-usb-handoff.log" 2>/dev/null || true
fi
