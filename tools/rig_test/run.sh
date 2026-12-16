#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Test of the radio CAT dialects (src/rig/rig_proto.cpp):
#  1. unit test of every parser (rig_test.cpp)
#  2. every network dialect over real sockets against the simulated radio
#     (tools/rig_sim.py): frequency changes and TX must come through.
# Needs g++ (or clang++) and python3. macOS/Linux.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
CXX=${CXX:-g++}
OUT=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$OUT"' EXIT
"$CXX" -std=gnu++17 -Wall -Wextra -O1 -I"$ROOT/include" "$HERE/rig_test.cpp" "$ROOT/src/rig/rig_proto.cpp" -o "$OUT/rig_test" || exit 2
"$CXX" -std=gnu++17 -Wall -O1 -I"$ROOT/include" "$HERE/rig_probe.cpp" "$ROOT/src/rig/rig_proto.cpp" -o "$OUT/rig_probe" || exit 2
"$OUT/rig_test" || exit 1

B=${PORT_BASE:-47100}
python3 -u "$ROOT/tools/rig_sim.py" --rigctld $B --flex $((B+1)) --tci $((B+2)) --kenwood $((B+3)) \
    --yaesu $((B+4)) --civ $((B+5)) --ft817 $((B+6)) --n1mm 127.0.0.1:$((B+7)) \
    --script "7.074;tx;rx;21.074" --step 1.2 > "$OUT/sim.log" 2>&1 &
sleep 0.6
i=0
for d in rigctld flex tci kenwood yaesu civ ft817 n1mm; do
  "$OUT/rig_probe" $d 127.0.0.1 $((B+i)) 7 > "$OUT/$d.log" 2>&1 &
  i=$((i+1))
done
wait $(jobs -p | tail -8) 2>/dev/null
fails=0
for d in rigctld flex tci kenwood yaesu civ ft817 n1mm; do
  if grep -q "freq 7074000" "$OUT/$d.log" && grep -q "tx 1" "$OUT/$d.log" && grep -q "freq 21074000" "$OUT/$d.log" \
     && [ "$(grep 'tx ' "$OUT/$d.log" | tail -1)" != "" ] && grep "tx " "$OUT/$d.log" | tail -1 | grep -q "tx 0"; then
    echo "PASS  $d over the network (7.074 MHz, TX, RX, 21.074 MHz)"
  else
    echo "FAIL  $d"; sed 's/^/      /' "$OUT/$d.log"; fails=$((fails+1))
  fi
done
[ $fails = 0 ] || { echo "simulator log:"; sed 's/^/      /' "$OUT/sim.log"; }
exit $fails
