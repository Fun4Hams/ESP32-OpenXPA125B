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
  // The bridge repeats a TX1 from the network until TX0. Off: the sending
  // application must repeat it, the amp's timeout (TO) is its watchdog.
  bool txKeepAlive = true;
  // radio link this amp follows: 0 = none, 1..XPA_MAX_RIGS
  uint8_t rig = 0;
  bool followBand = true;   // set the amp's band (BN) from the radio's frequency
  bool followTx = false;    // key the amp (TX1/TX0) when the radio transmits
};

// A radio or SDR program the bridge reads frequency and TX state from.
struct RigConfig {
  String name;
  String type = "none";     // none rigctld tci flex n1mm external kenwood yaesu civ ft817
  String transport = "tcp"; // tcp | serial (kenwood, yaesu, civ, ft817)
  String host;
  uint16_t port = 0;        // 0 = default of the type
  int8_t uart = -1;
  int8_t rxPin = -1;
  int8_t txPin = -1;
  uint32_t baud = 0;        // 0 = default of the type
  bool invert = false;      // inverted serial levels
  uint8_t civAddr = 0x94;   // CI-V address of the radio, 0 = learn it from the bus
  int16_t channel = 0;      // TCI receiver, Flex slice (-1 = TX slice), N1MM radio number (0 = any)
  bool listenOnly = false;  // only listen (another program is the CAT master)
  uint16_t pollMs = 250;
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
  RigConfig rigs[XPA_MAX_RIGS];

  // Network TX (web page, API, MQTT, PTT follow) stays locked while the login
  // still has the default password, whatever allowNetTx says.
  bool defaultPassword() const { return adminPass.isEmpty() || adminPass == DEFAULT_ADMIN_PASS; }
  bool netTxAllowed() const { return allowNetTx && !defaultPassword(); }
  const char *netTxError() const {
    return defaultPassword() ? "network TX is locked: change the default password first"
                             : "network TX is disabled in the settings";
  }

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
