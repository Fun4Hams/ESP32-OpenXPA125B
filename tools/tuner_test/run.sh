#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the bridge's CAT driver and JSON layer against the emulator
# (tools/xpa_emulator.py) over a pseudo terminal.
# Needs g++, python3 and ArduinoJson (PlatformIO puts it in .pio/libdeps after
# the first build; or set ARDUINOJSON=/path/to/ArduinoJson/src). macOS/Linux.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
AJ=${ARDUINOJSON:-$(ls -d "$ROOT"/.pio/libdeps/*/ArduinoJson/src 2>/dev/null | head -1)}
[ -d "$AJ" ] || { echo "ArduinoJson not found: build once with PlatformIO or set ARDUINOJSON"; exit 2; }
WORK=$(mktemp -d)
EMU=
trap '[ -n "$EMU" ] && kill $EMU 2>/dev/null; rm -rf "$WORK"' EXIT
g++ -std=gnu++17 -O1 -Wall -I"$HERE/mock" -I"$AJ" -I"$ROOT/include" "$HERE/tuner_test.cpp" \
    "$ROOT/src/cat/cat_port.cpp" "$ROOT/src/amps.cpp" "$ROOT/src/amp_json.cpp" -o "$WORK/tuner_test" || exit 2
mkfifo "$WORK/console"
: > "$WORK/emu.log"
python3 -u "$ROOT/tools/xpa_emulator.py" --pty <> "$WORK/console" > "$WORK/emu.log" 2>&1 &
EMU=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q 'virtual serial port' "$WORK/emu.log" && break; sleep 0.3; done
PTY=$(sed -n 's/.*virtual serial port: //p' "$WORK/emu.log")
"$WORK/tuner_test" "$PTY" "$WORK/console"
rc=$?
for c in AM AP; do
  n=$(grep -c "^\[emu\] $c; -> ?;" "$WORK/emu.log")
  if [ "$n" = 1 ]; then echo "PASS  $c is asked only once on older firmware"
  else echo "FAIL  $c asked $n times on older firmware"; rc=1; fi
done
exit $rc
