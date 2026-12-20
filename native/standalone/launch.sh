#!/bin/sh
# Experimental Kindle build. No services, power settings or mapper are
# stopped. Process suspension is restored only for identities we suspended.
set -u
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
APP="$HERE/kwriter-native"
# The kernel loader determines the ABI even on devices with upgraded firmware.
if [ ! -e /lib/ld-linux-armhf.so.3 ] && [ -e /lib/ld-linux.so.3 ]; then
  APP="$HERE/kindlepw2/kwriter-native"
fi
DOCS=/mnt/us/KWriterNative/documents
MODE=${1:-}
fail() { echo "KWriter Native: $*" >&2; exit 1; }
case "$MODE" in
  --probe|--check-device|--scriptlet|--experimental-pause-ui|--experimental-recover) ;;
  *) fail "choose the KWriter Native library entry or explicit probe/editor action" ;;
esac
if [ "$MODE" != --probe ] && [ "$MODE" != --check-device ]; then
  for i in 4 3 2 1; do
    if [ -f "$HERE/session.$i.log" ]; then
      mv -f "$HERE/session.$i.log" "$HERE/session.$((i+1)).log"
    fi
  done
  if [ -f "$HERE/session.previous.log" ]; then
    mv -f "$HERE/session.previous.log" "$HERE/session.1.log"
  fi
  if [ -f "$HERE/session.log" ]; then
    mv -f "$HERE/session.log" "$HERE/session.previous.log"
  fi
  exec > "$HERE/session.log" 2>&1
  date "+Session start %Y-%m-%d %H:%M:%S"
fi
[ -x "$APP" ] || fail "missing executable $APP"
check_display() {
  echo "Runtime: $APP"
  if [ -r /etc/prettyversion.txt ]; then
    printf 'Firmware: '
    sed -n '1p' /etc/prettyversion.txt
  fi
  report=$("$APP" --check-display)
  result=$?
  printf '%s\n' "$report"
  case "$report" in
    *"Display: KO"[123]" ("*) export KWRITER_OASIS=1 ;;
    *) unset KWRITER_OASIS ;;
  esac
  return "$result"
}
if [ "$MODE" = --check-device ]; then
  check_display > "$HERE/device-check.txt" 2>&1
  result=$?
  cat "$HERE/device-check.txt"
  exit "$result"
fi
scan_keyboards() {
  if ! "$APP" --list-keyboards > "$HERE/keyboards.txt" 2>&1; then
    cat "$HERE/keyboards.txt" >&2
    fail "keyboard enumeration failed"
  fi
}
scan_keyboards
if [ "$MODE" = --probe ]; then
  cat "$HERE/keyboards.txt"
  exit 0
fi
# Cold Bluetooth registration can lag behind the library's first launch.
if [ "$MODE" = --scriptlet ] && [ ! -s "$HERE/keyboards.txt" ] && [ "$(id -u)" = 0 ]; then
  echo "Waiting for keyboard registration"
  for attempt in 1 2 3 4; do
    sleep 1
    scan_keyboards
    [ ! -s "$HERE/keyboards.txt" ] || break
  done
fi

# Resolve before touching the framebuffer or suspending any GUI processes.
# keyboard.txt is an optional exact selector when several keyboards are present.
SELECTOR=
if [ -s "$HERE/keyboard.txt" ]; then
  SELECTOR=$(sed -n '1p' "$HERE/keyboard.txt" | tr -d '\015')
fi
KEYBOARD=$(KWRITER_KEYBOARD_SELECTOR="$SELECTOR" awk -F '\t' '
    $1 ~ /^\/dev\/input\/event[0-9]+$/ && length($2) {
        path=$1; name=substr($0,length($1)+2); count++
        if (ENVIRON["KWRITER_KEYBOARD_SELECTOR"] == name || ENVIRON["KWRITER_KEYBOARD_SELECTOR"] == path) {
            selected=path; matches++
        }
    }
    END {
        if (count == 1) print name
        else if (matches == 1) print selected
        else if (count == 0) exit 2
        else exit 3
    }' "$HERE/keyboards.txt")
case $? in
  0) echo "Selected keyboard: $KEYBOARD" ;;
  2) fail "no compatible keyboard found; connect it through KHP and try again" ;;
  *) fail "multiple keyboards found; see keyboards.txt and select a name or event path in keyboard.txt" ;;
esac
[ "$(id -u)" = 0 ] || fail "Kindle root context required"
[ -e /dev/fb0 ] && [ -d /dev/input ] || fail "Kindle framebuffer and input required"
check_display || fail "display check failed before GUI handoff"
command -v lipc-wait-event >/dev/null 2>&1 || fail "power-event listener unavailable"
if [ "$MODE" = --scriptlet ] && [ -f "$HERE/recover-next.txt" ] &&
   [ "$(cat "$HERE/recover-next.txt")" = YES ]; then
  MODE=--experimental-recover
fi
for proc in /proc/[0-9]*; do
  [ -r "$proc/comm" ] || continue
  IFS= read -r comm < "$proc/comm" || continue
  case "$comm" in reader.lua|koreader|kwriter-native) fail "another reader is running; exit it first" ;; esac
done
mkdir -p "$DOCS" || fail "cannot create dedicated documents folder"
RUN=/var/tmp/kwriter-native-session
mkdir -m 700 "$RUN" || fail "session already active or previous session interrupted; restart Kindle before retrying"
OWNED="$RUN/paused"
: > "$OWNED"
CHILD= MONITOR= LISTENER=
# Linux /proc stat starts with pid (comm); remove that prefix before field reads.
identity() { sed 's/^[^)]*) //' "$1/stat" 2>/dev/null | awk '{print $1, $20}'; }
cleanup() {
  trap - EXIT
  # Listener EOF and concurrent power events must not interrupt restoration.
  trap '' HUP INT TERM
  [ -z "$CHILD" ] || { kill -TERM "$CHILD" 2>/dev/null || :; wait "$CHILD" 2>/dev/null || :; }
  # Restore the shell before waiting on any power-event helper.
  while read -r pid stamp; do
    current=$(identity "/proc/$pid")
    set -- $current
    if [ "${2:-}" = "$stamp" ]; then
      kill -CONT "$pid" 2>/dev/null && echo "GUI sent CONT pid=$pid" || echo "GUI resume failed pid=$pid"
      case "$(identity "/proc/$pid")" in
        "T $stamp") kill -CONT "$pid" 2>/dev/null || echo "GUI retry failed pid=$pid" ;;
      esac
    fi
  done < "$OWNED"
  [ -z "$MONITOR" ] || { kill -TERM "$MONITOR" 2>/dev/null || :; wait "$MONITOR" 2>/dev/null || :; }
  [ -z "$LISTENER" ] || { kill -TERM "$LISTENER" 2>/dev/null || :; wait "$LISTENER" 2>/dev/null || :; }
  rm -f "$RUN/events" "$OWNED"
  rmdir "$RUN" 2>/dev/null || :
}
trap cleanup EXIT
trap 'echo "Launcher received TERM or HUP"; exit 143' TERM HUP
trap 'exit 130' INT
mkfifo "$RUN/events" || fail "cannot create power event pipe"
PARENT=$$
# Start the reader before listener so FIFO open cannot deadlock startup. Neither
# side polls. Listener death/EOF also ends the session instead of losing safety.
(
  while IFS= read -r event; do
    case "$event" in *goingToScreenSaver*|*readyToSuspend*) echo "Power event: sleep or screensaver"; kill -TERM "$PARENT"; exit ;; esac
  done < "$RUN/events"
  echo "Power event listener EOF"
  kill -TERM "$PARENT" 2>/dev/null || :
) &
MONITOR=$!
lipc-wait-event -m com.lab126.powerd goingToScreenSaver,readyToSuspend > "$RUN/events" &
LISTENER=$!
# lipc-wait-event has no subscription-ready handshake. A short startup grace
# catches unavailable sources/options; real event delivery still needs a manual
# power-button acceptance test on the target firmware before normal use.
sleep 1
kill -0 "$LISTENER" 2>/dev/null && kill -0 "$MONITOR" 2>/dev/null || fail "power event listener failed at startup"
# Only suspend these exact GUI processes. Already stopped processes stay stopped.
# This is intentionally narrower than KOReader's service-management launcher.
for proc in /proc/[0-9]*; do
  [ -r "$proc/comm" ] || continue
  IFS= read -r comm < "$proc/comm" || continue
  case "$comm" in awesome|pillow|statusbar)
    pid=${proc##*/}
    current=$(identity "$proc"); set -- $current
    [ -n "${2:-}" ] || fail "cannot identify $comm"
    case "$1" in T|t) continue ;; esac
    # Register before STOP so a signal at either instruction restores the PID.
    echo "$pid $2" >> "$OWNED" || fail "cannot record GUI identity"
    kill -STOP "$pid" || fail "cannot pause $comm"
    ;;
  esac
done
echo "KWriter Native experimental session. Ctrl+Q saves and exits. Power/suspend exits."
echo "Starting editor after GUI handoff"
set -- --root "$HERE" --keyboard "$KEYBOARD" --library "$DOCS" --file "$DOCS/native-test.md" \
  --count-setting /mnt/us/KWriterNative/state/count-mode.txt \
  --preferences /mnt/us/KWriterNative/state/editor-settings.txt
mkdir -p /mnt/us/KWriterNative/state || fail "cannot create settings folder"
if [ -r "$HERE/font.txt" ]; then
  IFS= read -r FONT < "$HERE/font.txt" || [ -n "${FONT:-}" ] || fail "empty font.txt"
  set -- "$@" --font "$FONT"
fi
if [ "$MODE" = --experimental-recover ]; then set -- "$@" --recover; fi
# The original draft is preserved on failed recovery. Keep the request until
# the child actually reports a successful exit.

"$APP" "$@" &
CHILD=$!
wait "$CHILD"
RESULT=$?
echo "Editor exit status=$RESULT"
CHILD=
if [ "$RESULT" = 0 ] && [ "$MODE" = --experimental-recover ]; then
  rm -f "$HERE/recover-next.txt"
fi
exit "$RESULT"
