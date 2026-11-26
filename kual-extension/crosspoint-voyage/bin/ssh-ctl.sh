#!/bin/sh
# Standalone Wi-Fi SSH server controller for CrossPoint Reader on Kindle Voyage.
# Uses CrossPoint's own bundled static Dropbear binary (zero KOReader dependency).

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

PIDFILE="/var/tmp/crosspoint-dropbear.pid"
PORTFILE="/var/tmp/crosspoint-dropbear.port"
RUNBIN="/var/tmp/crosspoint-dropbear"
TMPKEY="/var/tmp/crosspoint-dropbear-ed25519.key"
EXTDIR="${CROSSPOINT_EXTDIR:-/mnt/us/extensions/crosspoint}"
SRC_BIN="$EXTDIR/bin/dropbear"
PERSIST_DIR="/mnt/us/.crosspoint/ssh"
PERSIST_KEY="$PERSIST_DIR/dropbear_ed25519_host_key"
AUTH_KEYS="$PERSIST_DIR/authorized_keys"

get_ip() {
  _ip="$(ifconfig wlan0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p' | head -n 1)"
  if [ -z "$_ip" ]; then
    _ip="$(ip -4 addr show wlan0 2>/dev/null | sed -n 's/.*inet \([0-9.]*\)\/.*/\1/p' | head -n 1)"
  fi
  echo "$_ip"
}

get_active_port() {
  _p="$(cat "$PORTFILE" 2>/dev/null || true)"
  [ -n "$_p" ] && echo "$_p" || echo "2222"
}

is_running() {
  [ -f "$PIDFILE" ] || return 1
  _pid="$(cat "$PIDFILE" 2>/dev/null || true)"
  [ -n "$_pid" ] && kill -0 "$_pid" 2>/dev/null
}

ensure_bin() {
  if [ ! -x "$RUNBIN" ]; then
    [ -f "$SRC_BIN" ] || return 1
    cp -f "$SRC_BIN" "$RUNBIN" && chmod 755 "$RUNBIN" || return 1
  fi
  return 0
}

open_firewall_port() {
  _port="$1"
  if [ -x /usr/sbin/iptables ]; then
    /usr/sbin/iptables -C INPUT -p tcp --dport "$_port" -j ACCEPT >/dev/null 2>&1 || \
      /usr/sbin/iptables -I INPUT 1 -p tcp --dport "$_port" -j ACCEPT >/dev/null 2>&1 || true
  fi
}

try_start_on_port() {
  _port="$1"
  rm -f "$PIDFILE" 2>/dev/null || true
  open_firewall_port "$_port"
  cd / || true
  "$RUNBIN" dropbear -B -p "$_port" -r "$TMPKEY" -P "$PIDFILE" </dev/null >/dev/null 2>&1
  usleep 200000 2>/dev/null || sleep 1
  if is_running; then
    echo "$_port" > "$PORTFILE"
    return 0
  fi
  return 1
}

start_ssh() {
  if is_running; then
    _ip="$(get_ip)"
    _port="$(get_active_port)"
    echo "ON ${_ip:-0.0.0.0}:${_port}"
    return 0
  fi

  ensure_bin || {
    echo "OFF"
    return 1
  }

  # Generate persistent ED25519 host key on first run, then copy to /var/tmp so
  # Dropbear holds zero open handles on /mnt/us.
  if [ ! -s "$PERSIST_KEY" ]; then
    mkdir -p "$PERSIST_DIR" 2>/dev/null || true
    rm -f "$TMPKEY" 2>/dev/null || true
    "$RUNBIN" dropbearkey -t ed25519 -f "$TMPKEY" >/dev/null 2>&1 || return 1
    cp -f "$TMPKEY" "$PERSIST_KEY" 2>/dev/null || true
    sync
  else
    cp -f "$PERSIST_KEY" "$TMPKEY" 2>/dev/null || return 1
  fi
  chmod 600 "$TMPKEY" 2>/dev/null || true

  # Optional authorized_keys support if user placed public keys in .crosspoint/ssh/
  if [ -s "$AUTH_KEYS" ]; then
    mkdir -p /root/.ssh 2>/dev/null || true
    cp -f "$AUTH_KEYS" /root/.ssh/authorized_keys 2>/dev/null || true
    chmod 700 /root/.ssh 2>/dev/null || true
    chmod 600 /root/.ssh/authorized_keys 2>/dev/null || true
  fi

  # Prefer port 2222; if another SSH daemon (e.g. KOReader) is already holding 2222,
  # fall back cleanly to port 2223 so toggling SSH On always succeeds.
  if try_start_on_port 2222 || try_start_on_port 2223; then
    _ip="$(get_ip)"
    _port="$(get_active_port)"
    echo "ON ${_ip:-0.0.0.0}:${_port}"
    return 0
  fi

  rm -f "$PIDFILE" "$PORTFILE" 2>/dev/null || true
  echo "OFF"
  return 1
}

stop_ssh() {
  if [ -f "$PIDFILE" ]; then
    _pid="$(cat "$PIDFILE" 2>/dev/null || true)"
    [ -n "$_pid" ] && kill "$_pid" 2>/dev/null || true
    rm -f "$PIDFILE" "$PORTFILE" 2>/dev/null || true
  fi
  echo "OFF"
}

case "${1:-status}" in
  start)
    start_ssh
    ;;
  stop)
    stop_ssh
    ;;
  toggle)
    if is_running; then
      stop_ssh
    else
      start_ssh
    fi
    ;;
  status|*)
    if is_running; then
      _ip="$(get_ip)"
      _port="$(get_active_port)"
      echo "ON ${_ip:-0.0.0.0}:${_port}"
    else
      echo "OFF"
    fi
    ;;
esac
