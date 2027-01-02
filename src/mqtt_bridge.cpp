// SPDX-License-Identifier: GPL-3.0-or-later
#include "mqtt_bridge.h"
#include <PubSubClient.h>
#include <WiFi.h>
#include <atomic>
#include <memory>
#include "amp_json.h"
#include "amps.h"
#include "app_lock.h"
#include "config.h"
#include "dns_lookup.h"
#include "net_manager.h"
#include "rigs.h"
#include "settings.h"

namespace mqtt {

#define MQTT_RETRY_MS 5000
#define MQTT_METER_INTERVAL_MS 1000  // meters at most once a second per amp

static WiFiClient tcp;
static PubSubClient client(tcp);
static String host, base, clientId, nodePrefix;
static std::atomic<bool> reconfig{false};
static std::atomic<uint32_t> dirty[XPA_MAX_AMPS];
static uint32_t lastPub[XPA_MAX_AMPS];
static bool lastOnline[XPA_MAX_AMPS];
static uint32_t lastTry = 0;
static std::atomic<uint32_t> rigDirty{0};
static uint32_t lastRigPub = 0;
// Retained commands: the broker delivers them right after SUBSCRIBE. Acting on
// them would repeat old commands (e.g. a retained "tx ON") at every reconnect,
// so everything that arrives in this window is ignored and cleared instead.
#define MQTT_RETAINED_WINDOW_MS 2000
static uint32_t subscribedAt = 0;
static String lastError = "not started";
static DnsLookup dns;
static bool resolving = false;
static uint32_t failedConnects = 0;  // since the last connection
// Last address the broker was reached at, used when the name lookup fails
static String knownHost;
static IPAddress knownIp;

String baseTopic() { return base; }

String statusText() {
  if (!settings.mqttEnabled) return "disabled";
  if (client.connected()) return "connected to " + host;
  if (failedConnects) return lastError + ", " + String(failedConnects) + " failed attempts, retrying";
  return lastError;
}

static String ampTopic(int i, const char *sub) { return base + "/amp" + String(i + 1) + "/" + sub; }

static uint32_t failedPublishes = 0;

static bool publish(const String &topic, const String &payload, bool retain) {
  if (client.publish(topic.c_str(), payload.c_str(), retain)) {
    if (failedPublishes) Serial.printf("[mqtt] publishing again (%u failed before)\n", (unsigned)failedPublishes);
    failedPublishes = 0;
    return true;
  }
  // Usually the TCP send buffer is full for a moment (e.g. right after
  // connecting, when everything is published at once). The caller retries;
  // log only the first failure of a streak.
  if (failedPublishes++ == 0)
    Serial.printf("[mqtt] publish failed, will retry: %s (%u bytes)\n", topic.c_str(), payload.length());
  return false;
}

static String rigTopic(int r, const char *sub) { return base + "/rig" + String(r + 1) + "/" + sub; }

static bool publishRig(int r) {
  JsonDocument doc;
  {
    AppLock l;
    rigs.rigToJson(r, doc.to<JsonObject>());
  }
  String out;
  serializeJson(doc, out);
  return publish(rigTopic(r, "state"), out, true);
}

// base/rigN/set: {"freq": 14074000, "tx": false} or just a frequency (Hz, kHz or MHz)
static void onRigSet(int r, const String &msg) {
  uint64_t hz = 0;
  int tx = -1;
  JsonDocument doc;
  if (!deserializeJson(doc, msg) && doc.is<JsonObject>()) {
    JsonVariantConst f = doc["freq"];
    if (f.is<const char *>()) hz = parseFreq(f.as<const char *>());
    else if (!f.isNull()) hz = parseFreq(String(f.as<double>(), 6));
    bool on;
    if (!doc["tx"].isNull() && parseOnOff(doc["tx"], on)) tx = on;
  } else {
    hz = parseFreq(msg);
  }
  String err;
  if (!hz && tx < 0) err = "expected a frequency or {\"freq\":..,\"tx\":..}";
  else rigs[r].setExternal(hz, tx, err);
  if (!err.isEmpty()) {
    Serial.printf("[mqtt] rig%d/set: %s\n", r + 1, err.c_str());
    publish(rigTopic(r, "result"), "{\"ok\":false,\"error\":\"" + err + "\"}", false);
  }
}

static bool publishState(int i) {
  JsonDocument doc;
  bool online;
  {
    AppLock l;
    ampStateToJson(i, doc.to<JsonObject>());
    online = amps[i].state().online;
  }
  String out;
  serializeJson(doc, out);
  if (!publish(ampTopic(i, "state"), out, true)) return false;
  if (online != lastOnline[i]) {
    if (!publish(ampTopic(i, "availability"), online ? "online" : "offline", true)) return false;
    lastOnline[i] = online;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Home Assistant discovery

struct Entity {
  const char *component;
  const char *object;
  const char *name;
  const char *json;  // extra keys, without braces
};

static const Entity kEntities[] = {
    {"sensor", "power_out", "Output power",
     "\"unit_of_measurement\":\"W\",\"device_class\":\"power\",\"state_class\":\"measurement\","
     "\"value_template\":\"{{ value_json.meters.powerOut }}\""},
    {"sensor", "power_in", "Input power",
     "\"unit_of_measurement\":\"W\",\"device_class\":\"power\",\"state_class\":\"measurement\","
     "\"value_template\":\"{{ value_json.meters.powerIn }}\""},
    {"sensor", "swr_out", "SWR output",
     "\"state_class\":\"measurement\",\"icon\":\"mdi:sine-wave\","
     "\"value_template\":\"{{ value_json.meters.swrOut }}\""},
    {"sensor", "swr_in", "SWR input",
     "\"state_class\":\"measurement\",\"icon\":\"mdi:sine-wave\","
     "\"value_template\":\"{{ value_json.meters.swrIn }}\""},
    {"sensor", "temperature", "Temperature",
     "\"unit_of_measurement\":\"°C\",\"device_class\":\"temperature\",\"state_class\":\"measurement\","
     "\"value_template\":\"{{ value_json.meters.temp }}\""},
    {"sensor", "current", "PA current",
     "\"unit_of_measurement\":\"A\",\"device_class\":\"current\",\"state_class\":\"measurement\","
     "\"value_template\":\"{{ value_json.meters.current }}\""},
    {"sensor", "voltage", "Supply voltage",
     "\"unit_of_measurement\":\"V\",\"device_class\":\"voltage\",\"state_class\":\"measurement\","
     "\"value_template\":\"{{ value_json.meters.voltage }}\""},
    {"sensor", "fan_duty", "Fan PWM",
     "\"unit_of_measurement\":\"%\",\"state_class\":\"measurement\",\"icon\":\"mdi:fan\","
     "\"value_template\":\"{{ value_json.fan.duty }}\""},
    {"sensor", "fan_speed", "Fan speed",
     "\"unit_of_measurement\":\"rpm\",\"state_class\":\"measurement\",\"icon\":\"mdi:fan\","
     "\"value_template\":\"{{ value_json.fan.rpm }}\""},
    {"sensor", "alc", "ALC", "\"entity_category\":\"diagnostic\",\"value_template\":\"{{ value_json.meters.alc }}\""},
    {"sensor", "tune_state", "Tune result", "\"icon\":\"mdi:tune\",\"value_template\":\"{{ value_json.tune.state }}\""},
    {"sensor", "faults", "Faults",
     "\"entity_category\":\"diagnostic\",\"icon\":\"mdi:alert\","
     "\"value_template\":\"{{ value_json.faults | join(', ') if value_json.faults else 'none' }}\""},
    {"sensor", "radio_freq", "Radio frequency",
     "\"unit_of_measurement\":\"MHz\",\"icon\":\"mdi:radio\","
     "\"value_template\":\"{{ (value_json.radio.freq / 1000000) | round(6) if value_json.radio.freq else None }}\""},
    {"binary_sensor", "band_mismatch", "Band mismatch",
     "\"device_class\":\"problem\",\"value_template\":\"{{ 'ON' if value_json.radio.bandMismatch else 'OFF' }}\""},
    {"binary_sensor", "ptt", "Keyed",
     "\"icon\":\"mdi:radio-tower\",\"value_template\":\"{{ 'ON' if value_json.ptt else 'OFF' }}\""},
    {"binary_sensor", "pa_in_line", "PA in line",
     "\"value_template\":\"{{ 'ON' if value_json.paInLine else 'OFF' }}\""},
    {"binary_sensor", "trip", "Protection trip",
     "\"device_class\":\"problem\",\"value_template\":\"{{ 'ON' if value_json.trip else 'OFF' }}\""},
    {"binary_sensor", "warning", "Warning",
     "\"device_class\":\"problem\",\"value_template\":\"{{ 'ON' if value_json.warning else 'OFF' }}\""},
    {"switch", "pa", "PA",
     "\"command_topic\":\"~/set/pa\",\"icon\":\"mdi:amplifier\","
     "\"value_template\":\"{{ 'ON' if value_json.pa else 'OFF' }}\""},
    {"switch", "atu", "ATU",
     "\"command_topic\":\"~/set/atu\",\"icon\":\"mdi:tune-variant\","
     "\"value_template\":\"{{ 'ON' if value_json.atu else 'OFF' }}\""},
    {"switch", "backlight", "LCD backlight",
     "\"command_topic\":\"~/set/backlight\",\"icon\":\"mdi:brightness-6\",\"entity_category\":\"config\","
     "\"value_template\":\"{{ 'ON' if value_json.backlight else 'OFF' }}\""},
    {"switch", "tx_keepalive", "Bridge keeps TX alive",
     "\"command_topic\":\"~/set/txKeepAlive\",\"icon\":\"mdi:timer-refresh-outline\",\"entity_category\":\"config\","
     "\"value_template\":\"{{ 'ON' if value_json.txKeepAlive else 'OFF' }}\""},
    {"select", "band", "Band",
     "\"command_topic\":\"~/set/band\",\"value_template\":\"{{ value_json.band }}\","
     "\"options\":[\"160m\",\"80m\",\"60m\",\"40m\",\"30m\",\"20m\",\"17m\",\"15m\",\"12m\",\"10m\",\"6m\"]"},
    {"select", "band_mode", "Band mode",
     "\"command_topic\":\"~/set/bandMode\",\"value_template\":\"{{ value_json.bandMode }}\","
     "\"options\":[\"AUTO\",\"MANUAL\"]"},
    {"number", "tx_timeout", "CAT TX timeout",
     "\"command_topic\":\"~/set/txTimeout\",\"value_template\":\"{{ value_json.txTimeout }}\","
     "\"min\":1,\"max\":600,\"step\":1,\"mode\":\"box\",\"unit_of_measurement\":\"s\","
     "\"entity_category\":\"config\""},
    {"button", "tune", "Tune", "\"command_topic\":\"~/set/tune\",\"payload_press\":\"ON\",\"icon\":\"mdi:tune\""},
    {"button", "power_off", "Power off",
     "\"command_topic\":\"~/set/power\",\"payload_press\":\"OFF\",\"icon\":\"mdi:power\""},
};

static void publishDiscovery(int i, bool enable) {
  String node = nodePrefix + "_amp" + String(i + 1);
  String ampName = settings.amps[i].name;
  ampName.replace("\"", "'");
  String fw;
  {
    AppLock l;
    fw = amps[i].state().fwVersion;
  }
  for (const Entity &e : kEntities) {
    String topic = settings.haPrefix + "/" + e.component + "/" + node + "/" + e.object + "/config";
    if (!enable) {
      client.publish(topic.c_str(), "", true);
      continue;
    }
    String p;
    p.reserve(900);
    p += "{\"~\":\"" + base + "/amp" + String(i + 1) + "\"";
    p += ",\"name\":\"" + String(e.name) + "\"";
    p += ",\"unique_id\":\"" + node + "_" + e.object + "\"";
    p += ",\"object_id\":\"" + node + "_" + e.object + "\"";
    p += ",\"state_topic\":\"~/state\"";
    p += ",\"availability\":[{\"topic\":\"" + base + "/status\"},{\"topic\":\"~/availability\"}]";
    p += ",\"availability_mode\":\"all\"";
    p += ",\"device\":{\"identifiers\":[\"" + node + "\"],\"name\":\"" + ampName +
         "\",\"manufacturer\":\"Xiegu\",\"model\":\"XPA125B (OpenXPA125B)\"";
    if (!fw.isEmpty()) p += ",\"sw_version\":\"" + fw + "\"";
    p += ",\"configuration_url\":\"http://" + net.ip().toString() + "/\"}";
    p += ",";
    p += e.json;
    p += "}";
    publish(topic, p, true);
  }
}

static void publishAllDiscovery() {
  for (int i = 0; i < XPA_MAX_AMPS; i++) publishDiscovery(i, settings.haDiscovery && settings.amps[i].enabled);
}

// ---------------------------------------------------------------------------
// incoming

static void publishResult(int i, const std::vector<String> &cmds, std::shared_ptr<std::vector<CatResult>> res) {
  JsonDocument doc;
  JsonArray a = doc["results"].to<JsonArray>();
  bool ok = true;
  for (size_t k = 0; k < cmds.size(); k++) {
    JsonObject o = a.add<JsonObject>();
    o["cmd"] = cmds[k];
    o["status"] = catStatusName((*res)[k].status);
    o["reply"] = (*res)[k].reply;
    if ((*res)[k].status == CatStatus::Error) o["error"] = catErrorText((*res)[k].reply);
    if ((*res)[k].status != CatStatus::Ok) ok = false;
  }
  doc["ok"] = ok;
  String out;
  serializeJson(doc, out);
  publish(ampTopic(i, "result"), out, false);
}

static void publishError(int i, const String &err) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = err;
  String out;
  serializeJson(doc, out);
  publish(ampTopic(i, "result"), out, false);
}

static void runCommands(int i, const std::vector<String> &cmds, const char *replyTopic) {
  auto res = std::make_shared<std::vector<CatResult>>(cmds.size());
  auto left = std::make_shared<int>(cmds.size());
  String rt = replyTopic ? ampTopic(i, replyTopic) : "";
  AppLock l;
  for (size_t k = 0; k < cmds.size(); k++) {
    amps[i].send(cmds[k], [i, k, cmds, res, left, rt](const CatResult &r) {
      (*res)[k] = r;
      if (--(*left) > 0) return;
      if (rt.isEmpty()) {
        publishResult(i, cmds, res);
      } else {
        JsonDocument doc;
        doc["cmd"] = r.command;
        doc["status"] = catStatusName(r.status);
        doc["reply"] = r.reply;
        if (r.status == CatStatus::Error) doc["error"] = catErrorText(r.reply);
        String out;
        serializeJson(doc, out);
        publish(rt, out, false);
      }
    });
  }
}

static void setBridge(int i, const BridgeSet &bridge) {
  AppLock l;
  applyBridgeSet(i, bridge);
}

static void onMessage(char *topicC, byte *payload, unsigned int len) {
  String topic = topicC;
  String msg;
  msg.concat((const char *)payload, len);
  msg.trim();

  String prefix = base + "/amp";
  bool rigMsg = topic.startsWith(base + "/rig");
  if (!topic.startsWith(prefix) && !rigMsg) return;
  if (millis() - subscribedAt < MQTT_RETAINED_WINDOW_MS) {
    if (len > 0) {
      Serial.printf("[mqtt] ignoring retained command %s = %s, clearing it on the broker\n", topic.c_str(),
                    msg.c_str());
      client.publish(topic.c_str(), "", true);  // empty retained message deletes it
    }
    return;
  }
  if (len == 0) return;  // an empty message (e.g. clearing a retained one) is no command
  if (rigMsg) {
    String rr = topic.substring(base.length() + 4);  // "1/set"
    int r = rr.toInt() - 1;
    if (r >= 0 && r < XPA_MAX_RIGS && rr.endsWith("/set")) onRigSet(r, msg);
    return;
  }
  String rest = topic.substring(prefix.length());  // "1/set/pa"
  int slash = rest.indexOf('/');
  if (slash < 1) return;
  int i = rest.substring(0, slash).toInt() - 1;
  if (i < 0 || i >= XPA_MAX_AMPS) return;
  String sub = rest.substring(slash + 1);

  if (sub == "set") {
    JsonDocument doc;
    std::vector<String> cmds;
    BridgeSet bridge;
    String err;
    if (deserializeJson(doc, msg) || !doc.is<JsonObject>()) {
      publishError(i, "set: JSON object expected");
      return;
    }
    if (!buildSetCommands(doc.as<JsonObjectConst>(), cmds, bridge, err)) {
      publishError(i, err);
      return;
    }
    setBridge(i, bridge);
    if (cmds.empty())
      publishResult(i, cmds, nullptr);
    else
      runCommands(i, cmds, nullptr);
  } else if (sub == "set/txKeepAlive") {
    bool on;
    if (!parseOnOffText(msg, on)) {
      publishError(i, "txKeepAlive: expected ON/OFF");
      return;
    }
    BridgeSet bridge;
    bridge.txKeepAlive = on;
    setBridge(i, bridge);
    publishResult(i, {}, nullptr);
  } else if (sub.startsWith("set/")) {
    String cmd, err;
    if (!buildFieldCommand(sub.substring(4), msg, cmd, err)) {
      publishError(i, err);
      return;
    }
    runCommands(i, {cmd}, nullptr);
  } else if (sub == "tx") {
    String cmd, err;
    if (!buildFieldCommand("tx", msg, cmd, err)) {
      publishError(i, err);
      return;
    }
    runCommands(i, {cmd}, nullptr);
  } else if (sub == "cat") {
    String err;
    if (!rawCommandAllowed(msg, err)) {
      publishError(i, err);
      return;
    }
    runCommands(i, {msg}, "cat/reply");
  }
}

// ---------------------------------------------------------------------------

static void connectFailed(const String &why) {
  lastTry = millis();
  failedConnects++;
  lastError = why;
  Serial.printf("[mqtt] %s (attempt %u)\n", why.c_str(), (unsigned)failedConnects);
}

static void connect(IPAddress ip) {
  lastTry = millis();
  String h = settings.hostname;
  base = (settings.mqttBaseTopic.isEmpty() ? String("openxpa") : settings.mqttBaseTopic) + "/" + h;
  String will = base + "/status";
  Serial.printf("[mqtt] connecting to %s (%s):%u as %s\n", host.c_str(), ip.toString().c_str(), settings.mqttPort,
                clientId.c_str());
  // Open the connection here, PubSubClient then uses it: this way the status
  // tells an unreachable broker from a refused login.
  tcp.stop();
  client.setServer(ip, settings.mqttPort);
  errno = 0;
  if (!tcp.connect(ip, settings.mqttPort, 3000)) {
    String why = "cannot reach " + ip.toString() + ":" + String(settings.mqttPort);
    if (errno && errno != EINPROGRESS) why += " (error " + String(errno) + ")";
    connectFailed(why);
    return;
  }
  bool ok = settings.mqttUser.isEmpty()
                ? client.connect(clientId.c_str(), will.c_str(), 1, true, "offline")
                : client.connect(clientId.c_str(), settings.mqttUser.c_str(), settings.mqttPass.c_str(),
                                 will.c_str(), 1, true, "offline");
  if (!ok) {
    connectFailed("login failed (state " + String(client.state()) + ")");
    tcp.stop();
    return;
  }
  knownHost = host;
  knownIp = ip;
  Serial.println("[mqtt] connected, base topic " + base);
  ok = publish(will, "online", true);

  JsonDocument info;
  info["firmware"] = FW_VERSION;
  info["board"] = XPA_BOARD_NAME;
  info["ip"] = net.ip().toString();
  info["amps"] = XPA_MAX_AMPS;
  info["rigs"] = XPA_MAX_RIGS;
  String out;
  serializeJson(info, out);
  publish(base + "/info", out, true);

  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    String t = base + "/amp" + String(i + 1) + "/set";
    ok &= client.subscribe(t.c_str());
    ok &= client.subscribe((t + "/+").c_str());
    ok &= client.subscribe((base + "/amp" + String(i + 1) + "/tx").c_str());
    ok &= client.subscribe((base + "/amp" + String(i + 1) + "/cat").c_str());
    lastOnline[i] = !amps[i].state().online;  // force availability publish
    dirty[i] = 0xFFFFFFFF;
  }
  for (int r = 0; r < XPA_MAX_RIGS; r++) ok &= client.subscribe(rigTopic(r, "set").c_str());
  if (!ok) {  // without these the bridge looks offline or ignores commands
    client.disconnect();
    connectFailed("connection lost while subscribing");
    return;
  }
  lastError = "";
  failedConnects = 0;
  rigDirty = (1u << XPA_MAX_RIGS) - 1;
  subscribedAt = millis();
  publishAllDiscovery();
}

// Called while there is no connection: look the broker up, then connect.
static void connectStep() {
  if (!resolving) {
    if (millis() - lastTry < MQTT_RETRY_MS) return;
    host = settings.mqttHost;
    dns.start(host);
    resolving = true;
  }
  DnsLookup::State st = dns.poll();
  if (st == DnsLookup::Busy) return;
  resolving = false;
  if (st == DnsLookup::Done) {
    connect(dns.ip());
  } else if (knownHost == host) {
    Serial.printf("[mqtt] cannot resolve %s, using the last address\n", host.c_str());
    connect(knownIp);
  } else {
    connectFailed("cannot resolve " + host + " (DNS " + WiFi.dnsIP().toString() + ")");
  }
}

void begin() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[24];
  snprintf(buf, sizeof(buf), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  clientId = String("openxpa-") + buf;
  nodePrefix = String("openxpa_") + buf;
  client.setBufferSize(2560);
  client.setKeepAlive(30);
  client.setSocketTimeout(3);
  client.setCallback(onMessage);
  for (int i = 0; i < XPA_MAX_AMPS; i++) dirty[i] = 0;
  amps.addListener([](uint8_t amp, uint32_t ch) { dirty[amp] |= ch; });
  rigs.addListener([](int r) { rigDirty |= 1u << r; });
  lastTry = millis() - MQTT_RETRY_MS;
}

void reconfigure() { reconfig = true; }

void loop() {
  if (reconfig.exchange(false)) {
    if (client.connected()) {
      // remove or refresh discovery with the new settings after reconnect
      if (!settings.haDiscovery) publishAllDiscovery();
      client.publish((base + "/status").c_str(), "offline", true);
      client.disconnect();
    }
    lastTry = millis() - MQTT_RETRY_MS;
    resolving = false;
    failedConnects = 0;
    lastError = "reconnecting";
  }
  if (!settings.mqttEnabled || settings.mqttHost.isEmpty()) {
    lastError = settings.mqttEnabled ? "no broker configured" : "disabled";
    return;
  }
  if (!net.connected()) {
    lastError = "no network";
    failedConnects = 0;
    resolving = false;
    return;
  }
  if (!client.connected()) {
    connectStep();
    return;
  }
  client.loop();

  uint32_t now = millis();
  // radio links: at most 4 times a second
  if (rigDirty && now - lastRigPub >= 250 && !(failedPublishes && now - lastRigPub < 500)) {
    lastRigPub = now;
    uint32_t d = rigDirty.exchange(0);
    for (int r = 0; r < XPA_MAX_RIGS; r++)
      if ((d & (1u << r)) && !publishRig(r)) rigDirty |= 1u << r;
  }
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    uint32_t d = dirty[i];
    if (!d) continue;
    bool urgent = d & ~(CH_METERS | CH_FAN | CH_RADIO);
    if (!urgent && now - lastPub[i] < MQTT_METER_INTERVAL_MS) continue;
    if (failedPublishes && now - lastPub[i] < 250) continue;  // back off after a failure
    dirty[i] = 0;
    lastPub[i] = now;
    if (!publishState(i)) {
      dirty[i] |= d;  // try again on a later pass
      continue;
    }
    if (d & CH_INFO && settings.haDiscovery && settings.amps[i].enabled)
      publishDiscovery(i, true);  // amp firmware version became known
  }
}

}  // namespace mqtt
