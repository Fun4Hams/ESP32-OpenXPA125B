// SPDX-License-Identifier: GPL-3.0-or-later
// JSON view of the amplifiers, shared by REST, WebSocket and MQTT.
// Values are in physical units (W, V, A, degC, SWR as ratio); unknown = null.
#pragma once
#include <ArduinoJson.h>
#include <vector>
#include "amps.h"

// Full state of amp i (0-based). Call with AppLock held.
void ampStateToJson(int i, JsonObject o);

// Turn a set request into CAT commands, in a safe order.
// Accepted keys: pa, atu, bandMode, band, txTimeout, backlight, tune, tx, power,
// atuMatch and atuLive (objects, see docs/api.md),
// and txKeepAlive, a setting of the bridge that goes to 'bridge': pass it to
// applyBridgeSet() before sending the commands. cmds may then be empty.
// Returns false and sets err on the first invalid value.
struct BridgeSet {
  int8_t txKeepAlive = -1;  // 0/1, -1 = not in the request
};
bool buildSetCommands(JsonObjectConst set, std::vector<String> &cmds, BridgeSet &bridge, String &err);

// Apply and save the bridge's own fields for amp i. Call with AppLock held.
void applyBridgeSet(int i, const BridgeSet &bridge);

// Same for one field with a text value (MQTT /set/<field>). Returns false if
// field or value are invalid.
bool buildFieldCommand(const String &field, const String &value, String &cmd, String &err);

// Parse a boolean-ish value: true/false, 1/0, "ON"/"OFF", "true"/"false"
bool parseOnOff(JsonVariantConst v, bool &out);
bool parseOnOffText(const String &s, bool &out);

// Band: 0..10, "20m", "20", "6m" -> index, -1 if invalid
int parseBand(JsonVariantConst v);
int parseBand(const String &s);

const char *tuneStateName(int s);
// Raw CAT commands from the network: TX1 only when network TX is allowed
bool rawCommandAllowed(const String &cmd, String &err);

// Fault flag names (ST bits)
extern const char *const kFlagNames[9];
constexpr int32_t kTripMask = 0x017B;     // bits that take the PA out of line
constexpr int32_t kWarningMask = 0x0084;  // high power, over temperature
