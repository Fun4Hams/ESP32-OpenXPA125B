// SPDX-License-Identifier: GPL-3.0-or-later
// Host test: MQTT comes back after an outage, whatever the name lookup does.
#include <memory>
#include <PubSubClient.h>
#include <WiFi.h>
#include <lwip/dns.h>
#include <lwip/netif.h>
#include "amp_json.h"
#include "amps.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "rigs.h"

uint32_t fakeMs = 1000;
bool brokerUp = true;
int outages = 0;
String lastConnectIp;
int subscribeCalls = 0, failSubscribes = 0, mqttLogins = 0;
HardwareSerial Serial, Serial1, Serial2;
WiFiMock WiFi;
NetMock net;
Settings settings;
Amps amps;
Rigs rigs;

// --- DNS server: answers at once, refuses, or never answers
enum { Answer, Refuse, Silent } dnsMode = Answer;
static std::vector<std::pair<dns_found_callback, void *>> waiting;
static ip_addr_t servers[DNS_MAX_SERVERS];
static struct netif wifi{{inet_addr("10.0.0.254")}};
struct netif *netif_default = &wifi;
const ip_addr_t *dns_getserver(uint8_t i) { return &servers[i]; }
void dns_setserver(uint8_t i, const ip_addr_t *a) { servers[i] = *a; }
err_t dns_gethostbyname(const char *, ip_addr_t *a, dns_found_callback f, void *arg) {
  if (!servers[0].a) return ERR_VAL;
  if (dnsMode == Refuse) return ERR_VAL;
  if (dnsMode == Silent) { waiting.push_back({f, arg}); return ERR_INPROGRESS; }
  ip_addr_t found{inet_addr("10.0.0.2")};
  a->a = 0;
  f("", &found, arg);
  return ERR_INPROGRESS;
}

// --- unused parts of the bridge
void Amps::begin() { for (int i = 0; i < XPA_MAX_AMPS; i++) ports_[i] = new CatPort(i); }
bool CatPort::send(const String &, CatCallback, bool, TxSource) { return true; }
void Rigs::rigToJson(int, JsonObject) {}
void ampStateToJson(int, JsonObject) {}
bool buildSetCommands(JsonObjectConst, std::vector<String> &, BridgeSet &, String &) { return false; }
void applyBridgeSet(int, const BridgeSet &) {}
bool buildFieldCommand(const String &, const String &, String &, String &) { return false; }
bool parseOnOff(JsonVariantConst, bool &) { return false; }
bool parseOnOffText(const String &, bool &) { return false; }
bool rawCommandAllowed(const String &, String &) { return false; }
const char *catStatusName(CatStatus) { return ""; }
const char *catErrorText(const String &) { return ""; }
bool RigLink::setExternal(uint64_t, int, String &) { return false; }
uint64_t parseFreq(const String &) { return 0; }
#define STUB(sig) void RigLink::sig {}
STUB(rigSend(const uint8_t *, size_t)) STUB(rigFreq(uint64_t)) STUB(rigTx(bool)) STUB(rigMode(const std::string &))
STUB(rigAlive()) STUB(rigLog(const std::string &)) STUB(rigReconnect())

static int failed = 0;
static void check(bool ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failed++;
}
static uint32_t longestPass = 0;
static void run(uint32_t ms) {
  for (uint32_t end = fakeMs + ms; fakeMs < end; fakeMs += 10) {
    uint32_t t = fakeMs;
    mqtt::loop();
    longestPass = max(longestPass, fakeMs - t);
  }
}
static bool up() { return mqtt::statusText().startsWith("connected"); }
static void outage() {
  net.up = brokerUp = false;
  outages++;
  run(300000);
  net.up = brokerUp = true;
}

int main() {
  amps.begin();
  settings.mqttEnabled = true;
  settings.mqttHost = "broker.example";
  mqtt::begin();

  dnsMode = Refuse;
  run(12000);
  printf("     status: %s\n", mqtt::statusText().c_str());
  check(mqtt::statusText().startsWith("cannot resolve"), "status names the failed lookup");
  dnsMode = Answer;
  run(6000);
  check(up(), "connects once the lookup works");

  check(servers[0].a == inet_addr("10.0.0.254"), "no DNS server from DHCP: asks the router");
  servers[0].a = inet_addr("10.0.0.1");
  outage();
  run(6000);
  outage();
  servers[0].a = 0;
  run(6000);
  check(up() && servers[0].a == inet_addr("10.0.0.1"), "DNS server lost: uses the last working one");

  outage();
  check(!up(), "down during the outage");
  run(6000);
  check(up(), "back after an outage");

  outage();
  dnsMode = Silent;
  run(25000);
  check(up() && lastConnectIp == "10.0.0.2", "back with the last address when the lookup never answers");
  check(longestPass == 0, "a lookup does not block the main loop");
  for (auto &w : waiting) { ip_addr_t bad{inet_addr("10.9.9.9")}; w.first("", &bad, w.second); }
  run(1000);
  check(up(), "a late answer does no harm");

  outage();
  dnsMode = Refuse;
  run(6000);
  check(up(), "back with the last address when the lookup fails");

  settings.mqttHost = "other.example";
  mqtt::reconfigure();
  run(12000);
  check(!up(), "the last address is not used for another broker");
  settings.mqttHost = "10.0.0.7";
  mqtt::reconfigure();
  run(6000);
  check(up() && lastConnectIp == "10.0.0.7", "broker given as an IP address");

  dnsMode = Answer;
  outage();
  failSubscribes = 1;
  int logins = mqttLogins;
  run(12000);
  check(up() && mqttLogins == logins + 2, "a failed subscribe leads to a new connection");

  net.up = true;
  brokerUp = false;
  run(30000);
  printf("     status: %s\n", mqtt::statusText().c_str());
  check(mqtt::statusText().startsWith("cannot reach"), "status names the unreachable broker");
  printf("%s\n", failed ? "FAILED" : "all passed");
  return failed != 0;
}
