// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/tuner_test: no radio links.
#pragma once
#include <ArduinoJson.h>
struct Rigs {
  void ampRadioToJson(int, JsonObject o) { o["rig"] = 0; }
};
extern Rigs rigs;
