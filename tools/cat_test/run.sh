#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the bridge's TX keying (src/cat/cat_port.cpp) against the
# emulator over a pseudo terminal. Needs g++ and python3. macOS/Linux, ~35 s.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$WORK"' EXIT
g++ -std=gnu++17 -O1 -Wall -Wno-format-security -I"$HERE/mock" -I"$ROOT/include" \
    "$HERE/cat_test.cpp" "$ROOT/src/cat/cat_port.cpp" -o "$WORK/cat_test" || exit 2
python3 -u "$ROOT/tools/xpa_emulator.py" --pty < <(sleep 120) > "$WORK/emu.log" 2>&1 &
sleep 1.2
PTY=$(grep -o '/dev/[a-z]*/*[a-z0-9]*' "$WORK/emu.log" | head -1)
[ -n "$PTY" ] || { cat "$WORK/emu.log"; exit 2; }
"$WORK/cat_test" "$PTY"
