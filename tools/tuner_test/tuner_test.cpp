// SPDX-License-Identifier: GPL-3.0-or-later
// Host test: the bridge's CAT driver and JSON layer (src/cat/cat_port.cpp,
// src/amps.cpp, src/amp_json.cpp) against tools/xpa_emulator.py over a pseudo
// terminal. argv: <pty> <fifo to the emulator's console>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <functional>
#include "amp_json.h"
#include "rigs.h"
#include "settings.h"

SerialLog Serial;
HardwareSerial Serial1, Serial2;
Settings settings;
Rigs rigs;
bool Settings::save() const { return true; }
namespace flasher {
int activeAmp() { return -1; }
}

int HardwareSerial::available() {
  if (peeked >= 0) return 1;
  uint8_t b;
  if (::read(fd, &b, 1) == 1) { peeked = b; return 1; }
  return 0;
}
int HardwareSerial::read() { int b = peeked; peeked = -1; return b; }
size_t HardwareSerial::print(const String &s) { return ::write(fd, s.data(), s.size()); }

static int fails = 0;
static FILE *emu;

static void check(bool ok, const char *what, const std::string &detail = "") {
  printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, ok || detail.empty() ? "" : ": ", ok ? "" : detail.c_str());
  if (!ok) fails++;
}
static void emulator(const char *cmd) { fprintf(emu, "%s\n", cmd); fflush(emu); }

static JsonDocument state() {
  JsonDocument d;
  ampStateToJson(0, d.to<JsonObject>());
  return d;
}
static std::string text(JsonVariantConst v) { std::string s; serializeJson(v, s); return s; }

static bool waitFor(std::function<bool()> done, uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    amps.loop();
    if (done()) return true;
    usleep(500);
  }
  return false;
}
static void run(uint32_t ms) { waitFor([] { return false; }, ms); }

// wait until a field of the state JSON has the given JSON text
static void expect(const char *what, const char *key, const char *sub, const std::string &want, uint32_t ms) {
  std::string got;
  bool ok = waitFor([&] {
    JsonDocument d = state();
    JsonVariantConst v = d[key];
    got = text(sub ? v[sub] : v);
    return got == want;
  }, ms);
  check(ok, what, "expected " + want + ", got " + got);
}

static String set(const char *json) {
  JsonDocument d;
  deserializeJson(d, json);
  std::vector<String> cmds;
  BridgeSet bridge;
  String err;
  if (!buildSetCommands(d.as<JsonObjectConst>(), cmds, bridge, err)) return "error: " + err;
  String all;
  for (auto &c : cmds) all += c;
  return all;
}
static String field(const char *value) {
  String cmd, err;
  return buildFieldCommand("atuMatch", value, cmd, err) ? cmd : "error: " + err;
}
static String cat(const String &cmd) {
  String reply = "(none)";
  bool done = false;
  amps[0].send(cmd, [&](const CatResult &r) { reply = r.reply; done = true; });
  waitFor([&] { return done; }, 1000);
  return reply;
}
static void eq(const char *what, const String &got, const char *want) { check(got == want, what, got); }

int main(int argc, char **argv) {
  if (argc < 3) return 2;
  setvbuf(stdout, nullptr, _IOLBF, 0);
  Serial1.fd = open(argv[1], O_RDWR | O_NOCTTY | O_NONBLOCK);
  termios t;
  tcgetattr(Serial1.fd, &t);
  cfmakeraw(&t);
  tcsetattr(Serial1.fd, TCSANOW, &t);
  emu = fopen(argv[2], "w");
  for (auto &a : settings.amps) a.enabled = false;
  AmpConfig &a = settings.amps[0];
  a.enabled = true; a.uart = 1; a.rxPin = 18; a.txPin = 19;

  // set fields -> CAT
  eq("atuMatch object", set("{\"atuMatch\":{\"band\":\"20m\",\"type\":1,\"l\":18,\"c\":7}}"), "AM05,1,018,007;");
  eq("atuMatch erase", set("{\"atuMatch\":{\"band\":5,\"erase\":true}}"), "AM05,-;");
  eq("atuMatch before tune", set("{\"tune\":true,\"atuMatch\":\"6m,0,0,255\",\"atu\":true}"), "AT1;AM10,0,000,255;TU1;");
  // network TX is locked while the password is the default
  const char *locked = "network TX is locked: change the default password first";
  auto raw = [](const char *c) { String e; return std::string(rawCommandAllowed(c, e) ? "allowed" : e.c_str()); };
  check(settings.adminPass == "admin" && settings.allowNetTx, "defaults: password admin, setting on");
  eq("default password: tx refused", set("{\"tx\":true}"), (std::string("error: ") + locked).c_str());
  eq("default password: TX0 works", set("{\"tx\":false}"), "TX0;");
  for (const char *c : {"TX1;", "tx1", "T X1;", "TX\n1;", "TX01;", "TX001"}) eq("default password: raw TX1 refused", raw(c), locked);
  for (const char *c : {"TX;", "TX0;", "MT;", "TU1;"}) eq("default password: other raw commands", raw(c), "allowed");
  settings.adminPass = "";
  eq("empty password: tx refused", set("{\"tx\":true}"), (std::string("error: ") + locked).c_str());
  settings.adminPass = "secret";
  eq("own password: tx allowed", set("{\"tx\":true}"), "TX1;");
  eq("own password: raw TX1 allowed", raw("TX1;"), "allowed");
  settings.allowNetTx = false;
  eq("setting off: tx refused", set("{\"tx\":true}"), "error: network TX is disabled in the settings");
  eq("setting off: raw TX01 refused", raw("TX01;"), "network TX is disabled in the settings");
  settings.allowNetTx = true;

  eq("atuMatch next to txKeepAlive", set("{\"txKeepAlive\":false,\"atuMatch\":\"20m,1,18,7\"}"), "AM05,1,018,007;");
  eq("atuMatch text erase", field("160m, -"), "AM00,-;");
  for (const char *bad : {"{\"atuMatch\":{\"type\":1,\"l\":18,\"c\":7}}", "{\"atuMatch\":{\"band\":\"20m\",\"type\":2,\"l\":1,\"c\":1}}",
                          "{\"atuMatch\":{\"band\":\"20m\",\"type\":1,\"l\":256,\"c\":7}}", "{\"atuMatch\":{\"band\":\"20m\",\"type\":1,\"l\":-1,\"c\":7}}",
                          "{\"atuMatch\":{\"band\":\"20m\",\"type\":1,\"l\":1}}", "{\"atuMatch\":{\"band\":\"20m\",\"erase\":true,\"l\":1}}",
                          "{\"atuMatch\":{\"band\":\"20m\",\"erase\":false}}", "{\"atuMatch\":{\"band\":\"20m\",\"L\":1}}", "{\"atuMatch\":5}",
                          "{\"atuMatch\":\"20m,1,2,3,4\"}"})
    check(set(bad).startsWith("error: atuMatch"), (std::string("refused: ") + bad).c_str(), set(bad));

  eq("atuLive object", set("{\"atuLive\":{\"band\":\"20m\",\"type\":1,\"l\":18,\"c\":7}}"), "AP05,1,018,007;");
  eq("atuLive off", set("{\"atuLive\":{\"band\":\"20m\",\"off\":true}}"), "AP05,-;");
  eq("atuLive text", set("{\"atuLive\":\"6m,0,1,2\"}"), "AP10,0,001,002;");
  eq("atuLive after atuMatch", set("{\"atuLive\":\"20m,-\",\"atuMatch\":\"20m,-\"}"), "AM05,-;AP05,-;");
  for (const char *bad : {"{\"atuLive\":{\"type\":1,\"l\":18,\"c\":7}}", "{\"atuLive\":{\"band\":\"20m\",\"erase\":true}}",
                          "{\"atuLive\":{\"band\":\"20m\",\"type\":1,\"l\":256,\"c\":7}}", "{\"atuLive\":{\"band\":\"20m\",\"off\":false}}"})
    check(set(bad).startsWith("error: atuLive"), (std::string("refused: ") + bad).c_str(), set(bad));

  amps.begin();
  expect("online, version", "fw", nullptr, "\"1.1.0\"", 4000);
  expect("no match stored", "atuMatch", nullptr, "{\"band\":\"20m\",\"stored\":false,\"type\":null,\"l\":null,\"c\":null}", 3000);

  eq("store a match", cat(set("{\"atuMatch\":{\"band\":\"20m\",\"type\":1,\"l\":3,\"c\":9}}")), "AM05,1,003,009;");
  const char *m20 = "{\"band\":\"20m\",\"stored\":true,\"type\":1,\"l\":3,\"c\":9}";
  expect("state has it at once", "atuMatch", nullptr, m20, 50);
  eq("other band stored", cat("AM03,0,001,002"), "AM03,0,001,002;");
  check(text(state()["atuMatch"]) == m20, "other band does not replace it", text(state()["atuMatch"]));
  emulator("band 3");
  expect("follows a band change", "atuMatch", nullptr, "{\"band\":\"40m\",\"stored\":true,\"type\":0,\"l\":1,\"c\":2}", 4000);
  emulator("band 5");
  expect("and back", "atuMatch", nullptr, m20, 4000);

  // live setting (AP): used at once, never stored
  const char *none20 = "{\"band\":\"20m\",\"active\":false,\"type\":null,\"l\":null,\"c\":null}";
  expect("no live setting", "atuLive", nullptr, none20, 3000);
  eq("live setting", cat(set("{\"atuLive\":{\"band\":\"20m\",\"type\":0,\"l\":5,\"c\":6}}")), "AP05,0,005,006;");
  expect("state has it at once", "atuLive", nullptr, "{\"band\":\"20m\",\"active\":true,\"type\":0,\"l\":5,\"c\":6}", 50);
  check(text(state()["atuMatch"]) == m20, "stored match unchanged", text(state()["atuMatch"]));
  eq("nor in the amp", cat("AM"), "AM05,1,003,009;");
  eq("live setting for another band refused", cat("AP03,0,1,2"), "E1;");
  emulator("band 3");
  expect("a band change ends it", "atuLive", nullptr, "{\"band\":\"40m\",\"active\":false,\"type\":null,\"l\":null,\"c\":null}", 4000);
  emulator("band 5");
  expect("not back on the old band", "atuLive", nullptr, none20, 4000);
  cat("AP05,0,5,6");
  eq("back to the stored match", cat(set("{\"atuLive\":\"20m,-\"}")), "AP05,-;");
  expect("in the state", "atuLive", nullptr, none20, 50);
  cat("AP05,0,5,6");
  eq("storing", cat("AM05,1,3,9"), "AM05,1,003,009;");
  expect("ends the live setting at once", "atuLive", nullptr, none20, 50);
  eq("also in the amp", cat("AP"), "AP05,-;");
  cat("OP0");
  emulator("ptt on");
  run(300);
  eq("live setting under low drive, PA off", cat("AP05,1,18,7"), "AP05,1,018,007;");
  expect("SWR out follows", "meters", "swrOut", "1.05", 3000);
  emulator("ptt off");
  run(300);
  cat("OP1");
  emulator("ptt on");
  run(300);
  eq("live setting refused while keyed with the PA on", cat("AP05,1,18,8"), "E3;");
  emulator("ptt off");
  run(300);
  cat("OP0");
  cat("AP05,-");

  cat("TU1");
  expect("tune waits for the carrier", "tune", "state", "\"running\"", 500);
  expect("tune without carrier", "tune", "state", "\"no carrier\"", 3500);
  expect("no metric then", "tune", "metric", "null", 100);
  run(300);
  check(text(state()["atuMatch"]) == m20, "stored match kept", text(state()["atuMatch"]));
  emulator("ptt on");
  run(300);
  cat("AP05,0,5,6");
  cat("TU1");
  expect("tune with carrier", "tune", "state", "\"ok\"", 5000);
  expect("new match read right after it", "atuMatch", nullptr, "{\"band\":\"20m\",\"stored\":true,\"type\":1,\"l\":18,\"c\":7}", 500);
  expect("the tune ended the live setting", "atuLive", nullptr, none20, 500);
  cat("OP0");
  emulator("ptt off");
  run(300);
  cat("OP1");
  emulator("ptt on");
  run(300);
  eq("AM refused while keyed with the PA on", cat("AM05,-"), "E3;");
  emulator("ptt off");
  run(300);
  eq("erase", cat(set("{\"atuMatch\":{\"band\":\"20m\",\"erase\":true}}")), "AM05,-;");
  expect("erased in the state", "atuMatch", "stored", "false", 50);

  emulator("fault 100");
  expect("control stalled", "faults", nullptr, "[\"control stalled\"]", 1000);
  expect("is a trip", "trip", nullptr, "true", 100);
  expect("and no warning", "warning", nullptr, "false", 100);
  emulator("fault 0");
  expect("cleared", "faults", nullptr, "[]", 1000);

  // firmware 1.0.0: AM, but no AP
  emulator("off");
  expect("offline", "online", nullptr, "false", 4000);
  emulator("ap old");
  emulator("on");
  expect("online again", "online", nullptr, "true", 4000);
  run(2500);
  expect("firmware 1.0.0: atuLive unknown", "atuLive", nullptr, "null", 100);
  expect("firmware 1.0.0: atuMatch works", "atuMatch", "stored", "false", 100);

  // firmware without AM
  emulator("off");
  expect("offline", "online", nullptr, "false", 4000);
  emulator("am old");
  emulator("log on");
  emulator("on");
  expect("online again", "online", nullptr, "true", 4000);
  run(4500);
  expect("older firmware: atuMatch unknown", "atuMatch", nullptr, "null", 100);
  expect("older firmware: atuLive unknown", "atuLive", nullptr, "null", 100);
  expect("older firmware stays online", "online", nullptr, "true", 100);

  printf(fails ? "%d failed\n" : "all passed\n", fails);
  return fails ? 1 : 0;
}
