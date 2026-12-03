// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include <LittleFS.h>

Settings settings;

static const int8_t kDefaultPins[3][3] = {
    {XPA_AMP1_UART, XPA_AMP1_RX, XPA_AMP1_TX},
    {XPA_AMP2_UART, XPA_AMP2_RX, XPA_AMP2_TX},
    {XPA_AMP3_UART, XPA_AMP3_RX, XPA_AMP3_TX},
};

void Settings::setDefaults() {
  *this = Settings();
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    amps[i].name = "XPA125B #" + String(i + 1);
    amps[i].uart = kDefaultPins[i][0];
    amps[i].rxPin = kDefaultPins[i][1];
    amps[i].txPin = kDefaultPins[i][2];
    amps[i].enabled = amps[i].rxPin >= 0 && amps[i].txPin >= 0;
  }
}

bool Settings::load() {
  setDefaults();
  File f = LittleFS.open(CONFIG_FILE, "r");
  if (!f) {
    Serial.println("[cfg] no config file, using defaults");
    return false;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.printf("[cfg] config file broken (%s), using defaults\n", err.c_str());
    return false;
  }
  fromJson(doc.as<JsonObjectConst>());
  Serial.println("[cfg] loaded");
  return true;
}

bool Settings::save() const {
  JsonDocument doc;
  toJson(doc.to<JsonObject>(), true);
  File f = LittleFS.open(CONFIG_FILE, "w");
  if (!f) {
    Serial.println("[cfg] cannot write config file");
    return false;
  }
  serializeJsonPretty(doc, f);
  f.close();
  Serial.println("[cfg] saved");
  return true;
}

static inline const char *secret(const String &s, bool include) {
  return include ? s.c_str() : "";
}

void Settings::toJson(JsonObject o, bool inc) const {
  JsonObject net = o["network"].to<JsonObject>();
  net["hostname"] = hostname;
  net["wifiSsid"] = wifiSsid;
  net["wifiPass"] = secret(wifiPass, inc);
  net["ethEnabled"] = ethEnabled;
  net["dhcp"] = dhcp;
  net["ip"] = ip;
  net["gateway"] = gateway;
  net["netmask"] = netmask;
  net["dns"] = dns;

  JsonObject acc = o["access"].to<JsonObject>();
  acc["adminUser"] = adminUser;
  acc["adminPass"] = secret(adminPass, inc);
  acc["allowNetTx"] = allowNetTx;

  JsonObject m = o["mqtt"].to<JsonObject>();
  m["enabled"] = mqttEnabled;
  m["host"] = mqttHost;
  m["port"] = mqttPort;
  m["user"] = mqttUser;
  m["pass"] = secret(mqttPass, inc);
  m["baseTopic"] = mqttBaseTopic;
  m["haDiscovery"] = haDiscovery;
  m["haPrefix"] = haPrefix;

  JsonArray a = o["amps"].to<JsonArray>();
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    JsonObject ao = a.add<JsonObject>();
    ao["enabled"] = amps[i].enabled;
    ao["name"] = amps[i].name;
    ao["uart"] = amps[i].uart;
    ao["rxPin"] = amps[i].rxPin;
    ao["txPin"] = amps[i].txPin;
    ao["pollMs"] = amps[i].pollMs;
  }
}

template <typename T>
static void take(JsonObjectConst o, const char *key, T &dst) {
  if (!o[key].isNull() && o[key].is<T>()) dst = o[key].as<T>();
}

static void takeStr(JsonObjectConst o, const char *key, String &dst, bool skipEmpty = false) {
  if (o[key].is<const char *>()) {
    String v = o[key].as<const char *>();
    if (skipEmpty && v.isEmpty()) return;
    dst = v;
  }
}

void Settings::fromJson(JsonObjectConst o) {
  JsonObjectConst net = o["network"];
  if (!net.isNull()) {
    takeStr(net, "hostname", hostname);
    takeStr(net, "wifiSsid", wifiSsid);
    takeStr(net, "wifiPass", wifiPass, true);
    take(net, "ethEnabled", ethEnabled);
    take(net, "dhcp", dhcp);
    takeStr(net, "ip", ip);
    takeStr(net, "gateway", gateway);
    takeStr(net, "netmask", netmask);
    takeStr(net, "dns", dns);
  }
  JsonObjectConst acc = o["access"];
  if (!acc.isNull()) {
    takeStr(acc, "adminUser", adminUser);
    takeStr(acc, "adminPass", adminPass, true);
    take(acc, "allowNetTx", allowNetTx);
  }
  JsonObjectConst m = o["mqtt"];
  if (!m.isNull()) {
    take(m, "enabled", mqttEnabled);
    takeStr(m, "host", mqttHost);
    take(m, "port", mqttPort);
    takeStr(m, "user", mqttUser);
    takeStr(m, "pass", mqttPass, true);
    takeStr(m, "baseTopic", mqttBaseTopic);
    take(m, "haDiscovery", haDiscovery);
    takeStr(m, "haPrefix", haPrefix);
  }
  JsonArrayConst a = o["amps"];
  if (!a.isNull()) {
    int i = 0;
    for (JsonObjectConst ao : a) {
      if (i >= XPA_MAX_AMPS) break;
      AmpConfig &c = amps[i++];
      take(ao, "enabled", c.enabled);
      takeStr(ao, "name", c.name);
      take(ao, "uart", c.uart);
      take(ao, "rxPin", c.rxPin);
      take(ao, "txPin", c.txPin);
      take(ao, "pollMs", c.pollMs);
      c.pollMs = constrain(c.pollMs, 100, 10000);
    }
  }
  if (hostname.isEmpty()) hostname = DEFAULT_HOSTNAME;
  if (mqttBaseTopic.isEmpty()) mqttBaseTopic = "openxpa";
  if (haPrefix.isEmpty()) haPrefix = "homeassistant";
}
