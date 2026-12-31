// SPDX-License-Identifier: GPL-3.0-or-later
#include "amp_json.h"
#include "settings.h"
#include "rigs.h"
#include "xpa_flasher.h"

const char *const kFlagNames[9] = {"high reverse power", "high SWR",       "high power",
                                   "over current",       "low efficiency", "ALC out of control",
                                   "over driving",       "over temperature", "control stalled"};

const char *tuneStateName(int s) {
  switch (s) {
    case 0: return "none";
    case 1: return "ok";
    case 2: return "running";
    case 3: return "failed";
    case 4: return "aborted";
    case 5: return "no carrier";
  }
  return nullptr;
}

template <typename T>
static void putOrNull(JsonObject o, const char *k, bool known, T v) {
  if (known)
    o[k] = v;
  else
    o[k] = nullptr;
}

static void putScaled(JsonObject o, const char *k, int32_t raw, float div) {
  if (raw < 0)
    o[k] = nullptr;
  else
    o[k] = serialized(String(raw / div, div >= 100 ? 2 : 1));
}

static void putBool(JsonObject o, const char *k, int8_t v) {
  if (v < 0)
    o[k] = nullptr;
  else
    o[k] = v == 1;
}

void ampStateToJson(int i, JsonObject o) {
  CatPort &p = amps[i];
  const AmpState &s = p.state();
  o["amp"] = i + 1;
  o["name"] = settings.amps[i].name;
  o["enabled"] = p.running();
  o["online"] = s.online;
  o["flashing"] = flasher::activeAmp() == i;  // port handed to the XMODEM firmware update
  putOrNull(o, "id", !s.id.isEmpty(), s.id);
  putOrNull(o, "fw", !s.fwVersion.isEmpty(), s.fwVersion);
  putBool(o, "power", s.power);
  putBool(o, "pa", s.paSetting);
  putBool(o, "paInLine", s.paInLine);
  putBool(o, "atu", s.atu);
  putOrNull(o, "bandMode", s.bandMode >= 0, s.bandMode == 1 ? "AUTO" : "MANUAL");
  putOrNull(o, "band", s.band >= 0 && s.band <= 10, bandName(s.band));
  putOrNull(o, "bandIndex", s.band >= 0, s.band);
  putBool(o, "ptt", s.ptt);
  putBool(o, "catTx", s.catTx);
  o["txHold"] = p.txHold();
  putOrNull(o, "txTimeout", s.txTimeout >= 0, s.txTimeout);
  o["txKeepAlive"] = settings.amps[i].txKeepAlive;
  putBool(o, "backlight", s.backlight);

  putOrNull(o, "flags", s.flags >= 0, s.flags);
  JsonArray f = o["faults"].to<JsonArray>();
  if (s.flags >= 0)
    for (int b = 0; b < 9; b++)
      if (s.flags & (1 << b)) f.add(kFlagNames[b]);
  putOrNull(o, "trip", s.flags >= 0, (s.flags & kTripMask) != 0);
  putOrNull(o, "warning", s.flags >= 0, (s.flags & kWarningMask) != 0);

  JsonObject t = o["tune"].to<JsonObject>();
  const char *tn = tuneStateName(s.tuneState);
  putOrNull(t, "state", tn != nullptr, tn);
  // without a carrier nothing was measured, TR then repeats an older metric or a placeholder
  putOrNull(t, "metric", s.tuneMetric >= 0 && s.tuneState != 5, s.tuneMetric);
  if (s.tuneWord >= 0) {
    char w[16];
    snprintf(w, sizeof(w), "%06lX", (unsigned long)s.tuneWord);
    t["word"] = w;
  } else {
    t["word"] = nullptr;
  }

  // ATU match stored for the band in use; null = not known (yet, or firmware without AM)
  if (s.atuStored >= 0 && s.atuBand == s.band) {
    JsonObject a = o["atuMatch"].to<JsonObject>();
    a["band"] = bandName(s.atuBand);
    a["stored"] = s.atuStored == 1;
    putOrNull(a, "type", s.atuStored == 1, s.atuType);
    putOrNull(a, "l", s.atuStored == 1, s.atuL);
    putOrNull(a, "c", s.atuStored == 1, s.atuC);
  } else {
    o["atuMatch"] = nullptr;
  }
  // live tuner setting; null = not known (yet, or firmware without AP)
  if (s.liveActive >= 0 && s.liveBand == s.band) {
    JsonObject a = o["atuLive"].to<JsonObject>();
    a["band"] = bandName(s.liveBand);
    a["active"] = s.liveActive == 1;
    putOrNull(a, "type", s.liveActive == 1, s.liveType);
    putOrNull(a, "l", s.liveActive == 1, s.liveL);
    putOrNull(a, "c", s.liveActive == 1, s.liveC);
  } else {
    o["atuLive"] = nullptr;
  }

  JsonObject m = o["meters"].to<JsonObject>();
  const AmpMeters &am = s.meters;
  putScaled(m, "powerIn", am.powerIn, 10);
  putScaled(m, "powerOut", am.powerOut, 10);
  putScaled(m, "swrIn", am.swrIn, 100);
  putScaled(m, "swrOut", am.swrOut, 100);
  putScaled(m, "temp", am.temp, 10);
  putScaled(m, "current", am.current, 100);
  putScaled(m, "voltage", am.voltage, 100);
  putOrNull(m, "alc", am.alc >= 0, am.alc);

  JsonObject fan = o["fan"].to<JsonObject>();
  putScaled(fan, "duty", s.fanDuty, 10);       // %
  putOrNull(fan, "pwm", s.fanCcr >= 0, s.fanCcr);
  putOrNull(fan, "rpm", s.fanRpm >= 0, s.fanRpm);
  putScaled(fan, "tacho", s.fanPulses, 10);    // pulses per second

  rigs.ampRadioToJson(i, o["radio"].to<JsonObject>());

  JsonObject st = o["stats"].to<JsonObject>();
  st["replies"] = s.replies;
  st["timeouts"] = s.timeouts;
  st["lastSeenMs"] = s.online ? millis() - s.lastSeenMs : 0;
}

bool parseOnOffText(const String &in, bool &out) {
  String s = in;
  s.trim();
  s.toUpperCase();
  if (s == "1" || s == "ON" || s == "TRUE") { out = true; return true; }
  if (s == "0" || s == "OFF" || s == "FALSE") { out = false; return true; }
  return false;
}

bool parseOnOff(JsonVariantConst v, bool &out) {
  if (v.is<bool>()) { out = v.as<bool>(); return true; }
  if (v.is<int>()) {
    int n = v.as<int>();
    if (n != 0 && n != 1) return false;
    out = n == 1;
    return true;
  }
  if (v.is<const char *>()) return parseOnOffText(String(v.as<const char *>()), out);
  return false;
}

int parseBand(const String &in) {
  String s = in;
  s.trim();
  s.toLowerCase();
  if (s.endsWith("m")) {
    s.remove(s.length() - 1);
    for (int b = 0; b <= 10; b++) {
      String n = bandName(b);
      n.remove(n.length() - 1);
      if (n == s) return b;
    }
    return -1;
  }
  if (s.isEmpty()) return -1;
  for (size_t k = 0; k < s.length(); k++)
    if (!isDigit(s[k])) return -1;
  int n = s.toInt();
  if (n >= 0 && n <= 10) return n;  // index
  for (int b = 0; b <= 10; b++)     // meters, e.g. "20"
    if (String(bandName(b)) == s + "m") return b;
  return -1;
}

int parseBand(JsonVariantConst v) {
  if (v.is<int>()) {
    int n = v.as<int>();
    return (n >= 0 && n <= 10) ? n : -1;
  }
  if (v.is<const char *>()) return parseBand(String(v.as<const char *>()));
  return -1;
}

static bool parseBandMode(const String &in, bool &autoMode) {
  String s = in;
  s.trim();
  s.toUpperCase();
  if (s == "AUTO" || s == "1") { autoMode = true; return true; }
  if (s == "MANUAL" || s == "0") { autoMode = false; return true; }
  return false;
}

// Decimal number 0..max, digits only
static bool parseNumber(const String &s, int max, int &out) {
  if (s.isEmpty() || s.length() > 3) return false;
  for (size_t k = 0; k < s.length(); k++)
    if (!isDigit(s[k])) return false;
  out = s.toInt();
  return out <= max;
}

// atuMatch (AM): "<band>,<type>,<l>,<c>" stores a match, "<band>,-" erases it.
// atuLive (AP): the same without storing, "<band>,-" goes back to the stored match.
static bool buildAtuSetting(const String &field, const String &value, String &cmd, String &err) {
  String f[4];
  int n = 0, start = 0;
  while (true) {
    int comma = value.indexOf(',', start);
    if (n < 4) {
      f[n] = value.substring(start, comma < 0 ? value.length() : comma);
      f[n].trim();
    }
    n++;
    if (comma < 0) break;
    start = comma + 1;
  }
  char c[24];
  const char *cat = field == "atuLive" ? "AP" : "AM";
  int band = parseBand(f[0]), type, l, cap;
  if (band < 0) { err = field + ": band: expected 0..10 or 160m..6m"; return false; }
  if (n == 2 && f[1] == "-") {
    snprintf(c, sizeof(c), "%s%02d,-;", cat, band);
  } else {
    if (n != 4) { err = field + ": expected band, type, l and c"; return false; }
    if (!parseNumber(f[1], 1, type)) { err = field + ": type: 0 or 1"; return false; }
    if (!parseNumber(f[2], 255, l) || !parseNumber(f[3], 255, cap)) {
      err = field + ": l and c: 0..255";
      return false;
    }
    snprintf(c, sizeof(c), "%s%02d,%d,%03d,%03d;", cat, band, type, l, cap);
  }
  cmd = c;
  return true;
}

// {"band":"20m","type":1,"l":18,"c":7} or {"band":"20m","erase":true} (atuLive: "off") -> text form
static bool atuSettingText(const String &field, JsonObjectConst o, String &out, String &err) {
  const char *none = field == "atuLive" ? "off" : "erase";
  for (JsonPairConst kv : o) {
    const char *k = kv.key().c_str();
    if (strcmp(k, "band") && strcmp(k, "type") && strcmp(k, "l") && strcmp(k, "c") && strcmp(k, none)) {
      err = field + ": unknown field '" + k + "'";
      return false;
    }
  }
  int band = parseBand(o["band"]);
  if (band < 0) { err = field + ": band: expected 0..10 or 160m..6m"; return false; }
  bool erase = false;
  if (!o[none].isNull() && !parseOnOff(o[none], erase)) { err = field + ": " + none + ": expected true/false"; return false; }
  bool values = !o["type"].isNull() || !o["l"].isNull() || !o["c"].isNull();
  if (erase) {
    if (values) { err = field + ": " + none + " does not go with type, l or c"; return false; }
    out = String(band) + ",-";
    return true;
  }
  out = String(band);
  for (const char *k : {"type", "l", "c"}) {
    if (!o[k].is<int>()) { err = field + ": " + k + ": number expected"; return false; }
    out += "," + String(o[k].as<int>());
  }
  return true;
}

bool buildFieldCommand(const String &field, const String &value, String &cmd, String &err) {
  bool b;
  if (field == "pa" || field == "atu" || field == "backlight") {
    if (!parseOnOffText(value, b)) { err = field + ": expected ON/OFF"; return false; }
    cmd = String(field == "pa" ? "OP" : field == "atu" ? "AT" : "BL") + (b ? "1;" : "0;");
  } else if (field == "bandMode") {
    if (!parseBandMode(value, b)) { err = "bandMode: expected AUTO/MANUAL"; return false; }
    cmd = b ? "BM1;" : "BM0;";
  } else if (field == "band") {
    int n = parseBand(value);
    if (n < 0) { err = "band: expected 0..10 or 160m..6m"; return false; }
    char c[16];
    snprintf(c, sizeof(c), "BN%02d;", n);
    cmd = c;
  } else if (field == "txTimeout") {
    long n = value.toInt();
    if (n < 1 || n > 600) { err = "txTimeout: 1..600"; return false; }
    cmd = "TO" + String(n) + ";";
  } else if (field == "atuMatch" || field == "atuLive") {
    if (!buildAtuSetting(field, value, cmd, err)) return false;
  } else if (field == "tune") {
    if (!parseOnOffText(value, b) || !b) { err = "tune: only ON/1/true starts a tune"; return false; }
    cmd = "TU1;";
  } else if (field == "tx") {
    if (!parseOnOffText(value, b)) { err = "tx: expected ON/OFF"; return false; }
    if (b && !settings.netTxAllowed()) { err = settings.netTxError(); return false; }
    cmd = b ? "TX1;" : "TX0;";
  } else if (field == "power") {
    if (!parseOnOffText(value, b) || b) { err = "power: only OFF/0 (the amp cannot be switched on over CAT)"; return false; }
    cmd = "PS0;";
  } else {
    err = "unknown field '" + field + "'";
    return false;
  }
  return true;
}

void applyBridgeSet(int i, const BridgeSet &bridge) {
  if (bridge.txKeepAlive < 0) return;
  bool on = bridge.txKeepAlive == 1;
  if (settings.amps[i].txKeepAlive == on) return;
  settings.amps[i].txKeepAlive = on;
  settings.save();
  amps[i].setTxKeepAlive(on);
  amps.notify(i, CH_SETTINGS);  // also when the port is not running
}

bool buildSetCommands(JsonObjectConst set, std::vector<String> &cmds, BridgeSet &bridge, String &err) {
  // Order matters: band mode before band (BN switches to MANUAL), tune and
  // power off last.
  static const char *const order[] = {"bandMode", "band", "pa", "atu", "txTimeout", "backlight",
                                     "atuMatch", "atuLive", "tune", "tx", "power"};
  for (JsonPairConst kv : set) {
    bool known = strcmp(kv.key().c_str(), "txKeepAlive") == 0;
    for (const char *k : order)
      if (strcmp(kv.key().c_str(), k) == 0) known = true;
    if (!known) {
      err = String("unknown field '") + kv.key().c_str() + "'";
      return false;
    }
  }
  if (!set["txKeepAlive"].isNull()) {
    bool on;
    if (!parseOnOff(set["txKeepAlive"], on)) {
      err = "txKeepAlive: expected true/false";
      return false;
    }
    bridge.txKeepAlive = on;
  }
  for (const char *k : order) {
    JsonVariantConst v = set[k];
    if (v.isNull()) continue;
    String value;
    if (v.is<bool>())
      value = v.as<bool>() ? "1" : "0";
    else if (v.is<const char *>())
      value = v.as<const char *>();
    else if (v.is<long>())
      value = String(v.as<long>());
    else if ((strcmp(k, "atuMatch") == 0 || strcmp(k, "atuLive") == 0) && v.is<JsonObjectConst>()) {
      if (!atuSettingText(k, v.as<JsonObjectConst>(), value, err)) return false;
    }
    else {
      err = String(k) + ": invalid value";
      return false;
    }
    String cmd;
    if (!buildFieldCommand(k, value, cmd, err)) return false;
    cmds.push_back(cmd);
  }
  if (cmds.empty() && bridge.txKeepAlive < 0) {
    err = "nothing to set";
    return false;
  }
  return true;
}

bool rawCommandAllowed(const String &cmd, String &err) {
  if (settings.netTxAllowed()) return true;
  // strip what CatPort::send() strips, so "T X1" or a line break cannot hide a TX1
  String c;
  for (size_t k = 0; k < cmd.length(); k++) {
    char ch = cmd[k];
    if (ch != ' ' && ch != '\r' && ch != '\n' && ch != ';') c += (char)toupper(ch);
  }
  // only the query and the release pass: the amp also reads "TX01" as TX1
  if (c.startsWith("TX") && c != "TX" && c != "TX0") {
    err = settings.netTxError();
    return false;
  }
  return true;
}
