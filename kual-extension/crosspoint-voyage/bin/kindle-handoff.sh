#!/bin/sh
# Detached Kindle Reader handoff watcher for Amazon Kindle Voyage.
# Launched completely detached via setsid AFTER CrossPoint paints "Loading Kindle book..."
# and exits (RC=46), while launch.sh resumes Amazon's warm-paused GUI (~0.05s):
#   1. Verifies Amazon's Java framework (com.lab126.kaf) is genuinely initialized
#      (0s wait in warm-pause mode; waits for appStarted in cold-start fallback)
#   2. Opens the exact requested book directly in com.lab126.booklet.reader (~1.5-2.5s)
#   3. Watches with 0% CPU (lipc-wait-event appStateChange) for the user leaving the book:
#      - Immediately freezes pillowd (preventing the Kindle top bar from appearing) and
#        clears the screen blank white (eips -c)
#      - Waits cleanly for appPaused so booklet.reader finishes saving reading position /
#        Whispersync and appmgrd never times out ("Application Error")
#      - Freezes awesome, ensures the screen is cleanly blank white, and launches
#        CrossPoint straight back into Home/Library!

export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:${PATH:-}"

DEBUG="${1:-0}"
OPEN_FILE="/var/tmp/crosspoint-kindle-open.txt"
LAUNCH_BIN="/mnt/us/extensions/crosspoint/bin/launch.sh"
LOG="/var/tmp/crosspoint-kindle-handoff.log"
LOCKFILE="/var/tmp/crosspoint-kindle-handoff.pid"

has_cmd() {
  for _d in /usr/bin /usr/sbin /bin /sbin /usr/local/bin /usr/local/sbin; do
    [ -x "$_d/$1" ] && return 0
  done
  return 1
}

logmsg() {
  echo "[KV-KHD] $(date '+%H:%M:%S' 2>/dev/null) $1" >> "$LOG"
}

kaf_ready() {
  pidof cvm >/dev/null 2>&1 || return 1
  if has_cmd lipc-probe; then
    lipc-probe -l 2>/dev/null | grep -qx "com.lab126.kaf" && return 0
  fi
  return 1
}

get_active_app() {
  lipc-get-prop -s com.lab126.appmgrd activeApp 2>/dev/null || true
}

unfreeze_ui() {
  killall -CONT pillowd awesome 2>/dev/null || true
}

blank_screen() {
  if has_cmd eips; then
    eips -c >/dev/null 2>&1 || true
  fi
}

# Prevent duplicate concurrent handoff watchers
if [ -f "$LOCKFILE" ]; then
  OLDPID="$(cat "$LOCKFILE" 2>/dev/null || true)"
  if [ -n "$OLDPID" ] && kill -0 "$OLDPID" 2>/dev/null; then
    kill "$OLDPID" 2>/dev/null || true
    usleep 100000 2>/dev/null || true
  fi
fi
echo $$ > "$LOCKFILE"
: > "$LOG"

RETURNING_TO_CP=0
cleanup() {
  # Safety net: never leave pillowd or awesome frozen if exiting into Kindle OS
  if [ "$RETURNING_TO_CP" -eq 0 ]; then
    unfreeze_ui
  fi
  rm -f "$LOCKFILE" "$OPEN_FILE" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

TARGET=""
if [ -f "$OPEN_FILE" ]; then
  TARGET="$(head -n 1 "$OPEN_FILE" 2>/dev/null | tr -d '\r\n')"
  rm -f "$OPEN_FILE"
fi

IS_APP_URI=0
case "$TARGET" in
  app://*)
    IS_APP_URI=1
    ;;
  *)
    if [ -z "$TARGET" ] || [ ! -f "$TARGET" ]; then
      logmsg "no valid handoff target ('$TARGET'); exiting"
      exit 0
    fi
    ;;
esac

logmsg "starting Kindle handoff for: $TARGET (is_app=$IS_APP_URI)"

# Percent-encode path for file:// URI while preserving '/'
url_encode_path() {
  awk 'BEGIN {
    for (i = 0; i < 256; i++) ord[sprintf("%c", i)] = i
  }
  {
    out = ""
    n = length($0)
    for (i = 1; i <= n; i++) {
      c = substr($0, i, 1)
      if (c ~ /[A-Za-z0-9_.\/~-]/) {
        out = out c
      } else {
        out = out sprintf("%%%02X", ord[c])
      }
    }
    print out
  }' <<EOF
$1
EOF
}

# Phase 1: Confirm Kindle framework (com.lab126.kaf) is genuinely initialized.
# - Warm-pause mode (normal): kaf_ready() is TRUE immediately (0s wait!).
# - Cold-start fallback (if lab126_gui was previously stopped): wait for appStarted.
if kaf_ready; then
  logmsg "framework already warm & ready (0s wait, activeApp=$(get_active_app))"
else
  logmsg "framework cold-starting; waiting for appStarted event..."
  unfreeze_ui
  if has_cmd lipc-wait-event; then
    INIT_EVT="$(lipc-wait-event -s 85 com.lab126.appmgrd appStarted 2>/dev/null || true)"
    logmsg "cold-boot appStarted evt='$INIT_EVT' activeApp=$(get_active_app)"
  fi

  WAIT_SECS=0
  while [ "$WAIT_SECS" -lt 20 ]; do
    if kaf_ready; then
      logmsg "com.lab126.kaf ready (+${WAIT_SECS}s)"
      break
    fi
    sleep 1
    WAIT_SECS=$((WAIT_SECS + 1))
  done

  if ! kaf_ready; then
    logmsg "timed out waiting for com.lab126.kaf; giving up"
    exit 0
  fi
  sleep 1
fi

# Phase 2: Open the exact book (com.lab126.booklet.reader) or Kindle app (e.g. Store).
# Keep awesome & cvm running together so cvm's winmgr LIPC queries never time out.
TARGET_OPEN=0
TRY=0

if [ "$IS_APP_URI" -eq 1 ]; then
  logmsg "launching Kindle app via appmgrd start: $TARGET"
  lipc-set-prop -s com.lab126.appmgrd start "$TARGET" >/dev/null 2>&1 || true

  while [ "$TRY" -lt 80 ]; do
    ACTIVE_APP="$(get_active_app)"
    case "$ACTIVE_APP" in
      com.lab126.store*|com.lab126.booklet.store*|com.lab126.booklet.reader*)
        TARGET_OPEN=1
        logmsg "Kindle app active ($ACTIVE_APP) after $((TRY / 4)).$(((TRY % 4) * 25))s!"
        break
        ;;
    esac
    if [ "$TRY" -eq 16 ]; then
      logmsg "retrying store launch with app://com.lab126.booklet.store"
      lipc-set-prop -s com.lab126.appmgrd start "app://com.lab126.booklet.store" >/dev/null 2>&1 || true
    elif [ "$TRY" -eq 36 ]; then
      # Fallback: query appreg.db for exact registered store app id on this firmware
      if [ -x /usr/bin/sqlite3 ] && [ -r /var/local/appreg.db ]; then
        STORE_ID="$(/usr/bin/sqlite3 /var/local/appreg.db "SELECT handlerId FROM properties WHERE handlerId LIKE '%store%' LIMIT 1;" 2>/dev/null || true)"
        if [ -n "$STORE_ID" ]; then
          logmsg "retrying store launch with discovered handler: app://${STORE_ID}"
          lipc-set-prop -s com.lab126.appmgrd start "app://${STORE_ID}" >/dev/null 2>&1 || true
        fi
      fi
    fi
    usleep 250000 2>/dev/null || sleep 1
    TRY=$((TRY + 1))
  done
else
  ENC_PATH="$(url_encode_path "$TARGET")"
  URI_ENC="file://${ENC_PATH}"
  URI_RAW="file://${TARGET}"
  logmsg "launching reader via appmgrd start: $URI_ENC"
  lipc-set-prop -s com.lab126.appmgrd start "$URI_ENC" >/dev/null 2>&1 || true

  while [ "$TRY" -lt 80 ]; do
    ACTIVE_APP="$(get_active_app)"
    case "$ACTIVE_APP" in
      com.lab126.booklet.reader*)
        TARGET_OPEN=1
        logmsg "booklet.reader active after $((TRY / 4)).$(((TRY % 4) * 25))s!"
        break
        ;;
    esac
    if [ "$TRY" -eq 16 ]; then
      logmsg "retrying with encoded file:// URI"
      lipc-set-prop -s com.lab126.appmgrd start "$URI_ENC" >/dev/null 2>&1 || true
    elif [ "$TRY" -eq 36 ]; then
      logmsg "retrying with raw file:// URI"
      lipc-set-prop -s com.lab126.appmgrd start "$URI_RAW" >/dev/null 2>&1 || true
    elif [ "$TRY" -eq 56 ]; then
      logmsg "retrying with app://com.lab126.booklet.reader URI"
      lipc-set-prop -s com.lab126.appmgrd start "app://com.lab126.booklet.reader${ENC_PATH}" >/dev/null 2>&1 || true
    fi
    usleep 250000 2>/dev/null || sleep 1
    TRY=$((TRY + 1))
  done
fi

if [ "$TARGET_OPEN" -ne 1 ]; then
  logmsg "Kindle target did not become active (activeApp=$ACTIVE_APP); leaving user in Kindle OS"
  exit 0
fi

# Let the previous booklet's PAUSE/UNLOAD appStateChange events finish completely
# before arming the instant exit detector.
sleep 2

# Phase 3: Watch with 0% CPU for the user leaving the book back to Home/Library.
logmsg "watching appStateChange for clean return from booklet.reader"
while true; do
  EVT="$(lipc-wait-event -s 0 com.lab126.appmgrd appStateChange 2>/dev/null || true)"

  # If another CrossPoint instance was manually started via KUAL, stop watching
  if [ -f /var/tmp/crosspoint-voyage.pid ]; then
    CP_PID="$(cat /var/tmp/crosspoint-voyage.pid 2>/dev/null || true)"
    if [ -n "$CP_PID" ] && kill -0 "$CP_PID" 2>/dev/null; then
      logmsg "CrossPoint already running (pid=$CP_PID); exiting watcher"
      exit 0
    fi
  fi

  case "$EVT" in
    *com.lab126.booklet.home*|*com.mobileread.ixtab.kindlelauncher*)
      # 1. Immediately freeze pillowd (blocks Kindle top chrome bar) and clear the
      #    screen cleanly to blank white before Home draws!
      killall -STOP pillowd 2>/dev/null || true
      blank_screen
      logmsg "exit detected (evt='$EVT') -> screen blanked, waiting for reader appPaused"

      # 2. Let cvm + awesome + kfxreader cleanly finish pausing booklet.reader (saves
      #    exact page / Whispersync and prevents appmgrd PAUSE_SENT timeout / Application Error!).
      if has_cmd lipc-wait-event; then
        PAUSED_EVT="$(lipc-wait-event -s 4 com.lab126.appmgrd appPaused 2>/dev/null || true)"
        logmsg "appPaused evt='$PAUSED_EVT'"
      else
        sleep 1
      fi

      # Verify we truly left booklet.reader / Kindle Store (guard against any spurious event)
      CUR="$(get_active_app)"
      case "$CUR" in
        com.lab126.booklet.reader*|com.lab126.store*|com.lab126.booklet.store*)
          logmsg "still in $CUR; resuming pillowd and continuing watch"
          unfreeze_ui
          continue
          ;;
      esac

      # 3. Now that appmgrd is 100% idle (booklet.reader PAUSED), freeze awesome too and
      #    ensure the screen is cleanly blank white while CrossPoint launches!
      killall -STOP awesome 2>/dev/null || true
      blank_screen
      logmsg "confirmed return (activeApp='$CUR') -> launching CrossPoint!"
      RETURNING_TO_CP=1

      # If /mnt/us is temporarily exported over USB, wait briefly for remount
      UWAIT=0
      while [ ! -x "$LAUNCH_BIN" ] && [ "$UWAIT" -lt 60 ]; do
        sleep 1
        UWAIT=$((UWAIT + 1))
      done
      if [ -x "$LAUNCH_BIN" ]; then
        if [ "$DEBUG" = "1" ]; then
          cp -f "$LOG" /mnt/us/extensions/crosspoint/kindle-handoff.log 2>/dev/null || true
        fi
        rm -f "$LOCKFILE" 2>/dev/null || true
        if [ -x /usr/bin/setsid ]; then
          if [ "$DEBUG" = "1" ]; then
            /usr/bin/setsid /bin/sh "$LAUNCH_BIN" --debug </dev/null >/dev/null 2>&1 &
          else
            /usr/bin/setsid /bin/sh "$LAUNCH_BIN" </dev/null >/dev/null 2>&1 &
          fi
        else
          /bin/sh "$LAUNCH_BIN" </dev/null >/dev/null 2>&1 &
        fi
      else
        RETURNING_TO_CP=0
      fi
      exit 0
      ;;
  esac

  if ! pidof appmgrd >/dev/null 2>&1; then
    logmsg "appmgrd no longer running; exiting watcher"
    exit 0
  fi
  usleep 100000 2>/dev/null || true
done
