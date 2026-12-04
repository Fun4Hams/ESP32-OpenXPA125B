#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the bridge's XMODEM-1K sender (src/xpa_flasher.cpp) against the
# emulator's bootloader (tools/xpa_emulator.py) over a pseudo terminal.
# Needs g++, python3 and ArduinoJson (PlatformIO puts it in .pio/libdeps after
# the first build; or set ARDUINOJSON=/path/to/ArduinoJson/src). macOS/Linux.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
AJ=${ARDUINOJSON:-$(ls -d "$ROOT"/.pio/libdeps/*/ArduinoJson/src 2>/dev/null | head -1)}
[ -d "$AJ" ] || { echo "ArduinoJson not found: build once with PlatformIO or set ARDUINOJSON"; exit 2; }
TIMEOUT=$(command -v timeout || command -v gtimeout || true)  # macOS has neither by default
WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$WORK"' EXIT
g++ -std=gnu++17 -O1 -I"$HERE/mock" -I"$AJ" -I"$ROOT/include" -include iostream -include vector \
    "$HERE/flasher_test.cpp" "$ROOT/src/xpa_flasher.cpp" -o "$WORK/flasher_test" || exit 2
head -c 50000 /dev/urandom > "$WORK/test.xgf"

fails=0
# name | emulator console input | bridge enters update mode over CAT (1/0) | expected result
run() {
  local name=$1 input=$2 viacat=$3 expect=$4
  (sleep 0.5; printf "$input"; sleep 30) | python3 -u "$ROOT/tools/xpa_emulator.py" --pty --fw-out "$WORK/recv.xgf" \
      > "$WORK/emu.log" 2>&1 &
  local emu=$!
  sleep 1.2
  local pty
  pty=$(grep -o '/dev/[a-z]*/*[a-z0-9]*' "$WORK/emu.log" | head -1)
  rm -f "$WORK/recv.xgf"
  local args=("$pty" "$WORK/test.xgf"); [ "$viacat" = 1 ] && args+=(up)
  ${TIMEOUT:+$TIMEOUT 60} "$WORK/flasher_test" "${args[@]}" > "$WORK/out.log" 2>&1
  local rc=$? got=failed
  for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^\[boot\] done' "$WORK/emu.log" && break; sleep 0.2; done
  [ $rc = 0 ] && got=done
  [ "$got" = done ] && ! cmp -s "$WORK/test.xgf" "$WORK/recv.xgf" && got="done but file differs"
  if [ "$got" = "$expect" ]; then echo "PASS  $name ($got)"; else echo "FAIL  $name: expected $expect, got $got"; fails=$((fails+1)); cat "$WORK/out.log"; fi
  grep '^\[flash\]' "$WORK/out.log" | tail -1 | sed 's/^/      /'
  pkill -P $emu 2>/dev/null; kill $emu 2>/dev/null; wait $emu 2>/dev/null
}
run "update mode over CAT (UP1, token, UP2)" ""              1 done
run "manual update mode, NAKs, checksum"     "boot nak 20 checksum\n" 0 done
run "refused while keyed (E3)"               "ptt on\n"      1 failed
run "unknown bootloader (E2)"                "up e2\n"       1 failed
run "token rejected (E1)"                    "up e1\n"       1 failed
run "old firmware (?;)"                      "up old\n"      1 failed
[ $fails = 0 ] && echo "all passed" || echo "$fails failed"
exit $fails
