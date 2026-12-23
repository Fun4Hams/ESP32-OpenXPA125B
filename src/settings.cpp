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
  for (int i = 0; i < XPA_MAX_RIGS; i++) rigs[i].name = "Radio " + String(i + 1);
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
    ao["txKeepAlive"] = amps[i].txKeepAlive;
    ao["rig"] = amps[i].rig;
    ao["followBand"] = amps[i].followBand;
    ao["followTx"] = amps[i].followTx;
  }

  JsonArray r = o["rigs"].to<JsonArray>();
  for (int i = 0; i < XPA_MAX_RIGS; i++) {
    const RigConfig &c = rigs[i];
    JsonObject ro = r.add<JsonObject>();
    ro["name"] = c.name;
    ro["type"] = c.type;
    ro["transport"] = c.transport;
    ro["host"] = c.host;
    ro["port"] = c.port;
    ro["uart"] = c.uart;
    ro["rxPin"] = c.rxPin;
    ro["txPin"] = c.txPin;
    ro["baud"] = c.baud;
    ro["invert"] = c.invert;
    char a[4];
    snprintf(a, sizeof(a), "%02X", c.civAddr);
    ro["civAddr"] = a;
    ro["channel"] = c.channel;
    ro["listenOnly"] = c.listenOnly;
    ro["pollMs"] = c.pollMs;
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
      take(ao, "txKeepAlive", c.txKeepAlive);
      take(ao, "rig", c.rig);
      if (c.rig > XPA_MAX_RIGS) c.rig = 0;
      take(ao, "followBand", c.followBand);
      take(ao, "followTx", c.followTx);
    }
  }
  JsonArrayConst ra = o["rigs"];
  if (!ra.isNull()) {
    int i = 0;
    for (JsonObjectConst ro : ra) {
      if (i >= XPA_MAX_RIGS) break;
      RigConfig &c = rigs[i++];
      takeStr(ro, "name", c.name);
      takeStr(ro, "type", c.type);
      c.type.toLowerCase();
      takeStr(ro, "transport", c.transport);
      c.transport.toLowerCase();
      if (c.transport != "serial") c.transport = "tcp";
      takeStr(ro, "host", c.host);
      c.host.trim();
      take(ro, "port", c.port);
      take(ro, "uart", c.uart);
      take(ro, "rxPin", c.rxPin);
      take(ro, "txPin", c.txPin);
      take(ro, "baud", c.baud);
      take(ro, "invert", c.invert);
      // CI-V address: hex text ("94", "0x94", "94h") or a number
      if (ro["civAddr"].is<const char *>()) {
        String a = ro["civAddr"].as<const char *>();
        a.trim();
        a.toLowerCase();
        if (a.startsWith("0x")) a.remove(0, 2);
        if (a.endsWith("h")) a.remove(a.length() - 1);
        c.civAddr = (uint8_t)strtoul(a.c_str(), nullptr, 16);
      } else if (ro["civAddr"].is<int>()) {
        c.civAddr = (uint8_t)ro["civAddr"].as<int>();
      }
      take(ro, "channel", c.channel);
      take(ro, "listenOnly", c.listenOnly);
      take(ro, "pollMs", c.pollMs);
      c.pollMs = constrain(c.pollMs, 50, 10000);
      if (c.baud > 1000000) c.baud = 0;
    }
  }
  if (hostname.isEmpty()) hostname = DEFAULT_HOSTNAME;
  if (mqttBaseTopic.isEmpty()) mqttBaseTopic = "openxpa";
  if (haPrefix.isEmpty()) haPrefix = "homeassistant";
}
