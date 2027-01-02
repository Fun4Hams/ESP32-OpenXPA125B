#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the MQTT reconnect (src/mqtt_bridge.cpp, src/dns_lookup.cpp) with
# simulated network, name lookup and broker. Needs g++ and ArduinoJson from a
# PlatformIO build (or ARDUINOJSON=<its src folder>). A few seconds.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
AJ=${ARDUINOJSON:-$(ls -d "$ROOT"/.pio/libdeps/*/ArduinoJson/src 2>/dev/null | head -1)}
[ -n "$AJ" ] || { echo "ArduinoJson not found, build the firmware first"; exit 2; }
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
# copied, so that the mocks win over the headers in include/
mkdir "$WORK/src"
cp "$ROOT/src/mqtt_bridge.cpp" "$ROOT/src/dns_lookup.cpp" "$HERE/mqtt_test.cpp" "$WORK/src/"
cp -r "$ROOT/include" "$WORK/include"
rm "$WORK/include/net_manager.h" "$WORK/include/app_lock.h"
g++ -std=gnu++17 -O1 -Wall -Wno-format-security -DARDUINOJSON_ENABLE_ARDUINO_STRING=0 -DARDUINOJSON_ENABLE_STD_STRING=1 \
    -I"$HERE/mock" -I"$WORK/include" -I"$AJ" "$WORK"/src/*.cpp -o "$WORK/mqtt_test" || exit 2
"$WORK/mqtt_test"
