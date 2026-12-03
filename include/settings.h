// SPDX-License-Identifier: GPL-3.0-or-later
// Persistent settings, stored as JSON in LittleFS (/config.json).
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "config.h"

struct AmpConfig {
  bool enabled = true;
  String name;
  int8_t uart = -1;
  int8_t rxPin = -1;
  int8_t txPin = -1;
  uint16_t pollMs = POLL_FAST_MS_DEFAULT;
};

struct Settings {
  // network
  String hostname = DEFAULT_HOSTNAME;
  String wifiSsid;
  String wifiPass;
  bool ethEnabled = XPA_HAS_ETH;  // only used on boards with Ethernet
  bool dhcp = true;
  String ip, gateway, netmask, dns;

  // access
  String adminUser = DEFAULT_ADMIN_USER;
  String adminPass = DEFAULT_ADMIN_PASS;
  bool allowNetTx = true;          // keying the amp over the network (TX)

  // MQTT
  bool mqttEnabled = false;
  String mqttHost;
  uint16_t mqttPort = 1883;
  String mqttUser;
  String mqttPass;
  String mqttBaseTopic = "openxpa";
  bool haDiscovery = false;
  String haPrefix = "homeassistant";

  AmpConfig amps[XPA_MAX_AMPS];

  void setDefaults();
  bool load();
  bool save() const;

  // includeSecrets=false replaces passwords with an empty string, for the API
  void toJson(JsonObject obj, bool includeSecrets) const;
  // Partial update: only keys present in obj are changed. Empty password
  // fields are ignored so a form round trip does not erase them.
  void fromJson(JsonObjectConst obj);
};

extern Settings settings;
