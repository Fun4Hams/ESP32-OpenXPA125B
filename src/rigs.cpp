// SPDX-License-Identifier: GPL-3.0-or-later
#include "rigs.h"
#include <ESPmDNS.h>
#include <WiFi.h>
#include "amps.h"
#include "app_lock.h"
#include "cat/cat_port.h"
#include "net_manager.h"

Rigs rigs;

using rig::Dialect;

static String freqText(uint64_t hz) {
  char b[24];
  snprintf(b, sizeof(b), "%.6f MHz", hz / 1e6);
  return b;
}

uint64_t parseFreq(const String &in) {
  String s = in;
  s.trim();
  double v = s.toDouble();
  if (v <= 0) return 0;
  if (v < 1000) return (uint64_t)(v * 1e6 + 0.5);  // MHz
  if (v < 1e6) return (uint64_t)(v * 1e3 + 0.5);   // kHz
  return (uint64_t)(v + 0.5);                       // Hz
}

// ---------------------------------------------------------------------------
// RigLink (runs in the rig task)

void RigLink::configure(const RigConfig &c, const String &conflict) {
  stop();
  cfg_ = c;
  dialect_ = rig::dialectFromName(c.type.c_str());
  serial_ = rig::dialectSerial(dialect_) && c.transport == "serial";
  conflict_ = conflict;
  {
    std::lock_guard<std::mutex> l(mu_);
    st_ = RigState();
    st_.active = dialect_ != Dialect::None;
    st_.connected = dialect_ == Dialect::External;
  }
  version_++;
  if (dialect_ == Dialect::None) return;
  if (!conflict.isEmpty()) {
    setStatus(conflict);
    return;
  }
  rig::Options o;
  o.pollMs = c.pollMs;
  o.listenOnly = c.listenOnly;
  o.civAddr = c.civAddr;
  o.channel = c.channel;
  uint16_t port = c.port ? c.port : rig::dialectDefaultPort(dialect_);
  proto_ = rig::makeProtocol(dialect_, *this, o, c.host.c_str(), port);
  lastTry_ = millis() - RIG_RECONNECT_MS;
  String how;
  if (dialect_ == Dialect::External)
    how = "set over REST/MQTT";
  else if (serial_)
    how = "UART" + String(c.uart) + " rx " + String(c.rxPin) + " tx " + String(c.txPin);
  else if (dialect_ == Dialect::N1mm)
    how = "UDP port " + String(port);
  else
    how = c.host + ":" + String(port);
  Serial.printf("[rig%u] %s, %s%s\n", index_ + 1, rig::dialectName(dialect_), how.c_str(),
                c.listenOnly ? ", listen only" : "");
}

void RigLink::stop() {
  if (tcp_.connected()) tcp_.stop();
  tcpWasConnected_ = false;
  if (udpOpen_) udp_.stop();
  udpOpen_ = false;
  if (uart_) uart_->end();
  uart_ = nullptr;
  delete proto_;
  proto_ = nullptr;
  {
    std::lock_guard<std::mutex> l(mu_);
    st_.connected = false;
    st_.online = false;
    st_.tx = -1;
  }
  version_++;
}

uint32_t RigLink::staleMs() const {
  switch (dialect_) {
    case Dialect::Tci:
    case Dialect::Flex:
      return UINT32_MAX;  // they report changes only: online while connected
    case Dialect::N1mm:
    case Dialect::External:
      return RIG_PUSH_STALE_MS;
    default:
      // listening only: the radio may stay quiet for a long time
      return cfg_.listenOnly ? RIG_PUSH_STALE_MS : max<uint32_t>(4 * cfg_.pollMs, 3000);
  }
}

void RigLink::loop() {
  if (dialect_ == Dialect::None || !conflict_.isEmpty()) return;
  uint32_t now = millis();
  if (proto_) {
    if (dialect_ == Dialect::N1mm)
      loopUdp(now);
    else if (serial_)
      loopSerial(now);
    else
      loopTcp(now);
  }
  bool on, changed = false;
  {
    std::lock_guard<std::mutex> l(mu_);
    // lastDataMs can be newer than 'now' (data came in above): never let
    // the age wrap around, that made the radio flicker offline
    uint32_t t = millis();
    uint32_t age = (int32_t)(t - st_.lastDataMs) < 0 ? 0 : t - st_.lastDataMs;
    uint32_t stale = staleMs();
    on = st_.connected && st_.lastDataMs != 0 && (stale == UINT32_MAX || age < stale);
    if (on != st_.online) {
      st_.online = on;
      if (!on) st_.tx = -1;
      changed = true;
    }
  }
  if (changed) {
    version_++;
    Serial.printf("[rig%u] radio %s\n", index_ + 1, on ? "online" : "offline");
  }
}

void RigLink::loopTcp(uint32_t now) {
  if (!tcp_.connected()) {
    if (tcpWasConnected_) {
      tcpWasConnected_ = false;
      setConnected(false);
      setStatus("connection closed");
      lastTry_ = now;
    }
    if (now - lastTry_ < RIG_RECONNECT_MS) return;
    lastTry_ = now;
    if (cfg_.host.isEmpty()) {
      setStatus("no host set");
      return;
    }
    if (!net.connected()) {
      setStatus("no network");
      return;
    }
    uint16_t port = cfg_.port ? cfg_.port : rig::dialectDefaultPort(dialect_);
    IPAddress ip;
    if (cfg_.host.endsWith(".local")) {
      ip = MDNS.queryHost(cfg_.host.substring(0, cfg_.host.length() - 6), 2000);
    } else if (!ip.fromString(cfg_.host)) {
      WiFi.hostByName(cfg_.host.c_str(), ip);
    }
    if (ip == IPAddress((uint32_t)0)) {
      setStatus("cannot resolve " + cfg_.host);
      return;
    }
    if (!tcp_.connect(ip, port, 3000)) {
      setStatus("cannot connect to " + cfg_.host + ":" + String(port));
      return;
    }
    tcp_.setNoDelay(true);
    tcpWasConnected_ = true;
    setConnected(true);
    setStatus("connected to " + cfg_.host + ":" + String(port));
    proto_->onConnect(now);
  }
  uint8_t b[256];
  for (int k = 0; k < 8; k++) {
    int n = tcp_.available();
    if (n <= 0) break;
    n = tcp_.read(b, min(n, (int)sizeof(b)));
    if (n <= 0) break;
    proto_->onData(b, n, now);
  }
  proto_->tick(now);
}

void RigLink::loopSerial(uint32_t now) {
  if (!uart_) {
    if (now - lastTry_ < RIG_RECONNECT_MS) return;
    lastTry_ = now;
    if (!uartPinsValid(cfg_.uart, cfg_.rxPin, cfg_.txPin)) {
      setStatus("invalid UART or pins (UART" + String(cfg_.uart) + " rx " + String(cfg_.rxPin) + " tx " +
                String(cfg_.txPin) + ")");
      return;
    }
    HardwareSerial *s = uartObject(cfg_.uart);
    uint32_t baud = cfg_.baud ? cfg_.baud : rig::dialectDefaultBaud(dialect_);
    s->setRxBufferSize(512);
    s->begin(baud, dialect_ == Dialect::Ft817 ? SERIAL_8N2 : SERIAL_8N1, cfg_.rxPin, cfg_.txPin, cfg_.invert);
    if (s->baudRate() == 0) {
      setStatus("UART" + String(cfg_.uart) + " failed to start");
      s->end();
      return;
    }
    uart_ = s;
    setConnected(true);
    setStatus("UART" + String(cfg_.uart) + " at " + String(baud) + " baud");
    proto_->onConnect(now);
  }
  uint8_t b[128];
  for (int k = 0; k < 8; k++) {
    int n = uart_->available();
    if (n <= 0) break;
    n = uart_->read(b, min(n, (int)sizeof(b)));
    if (n <= 0) break;
    proto_->onData(b, n, now);
  }
  proto_->tick(now);
}

void RigLink::loopUdp(uint32_t now) {
  if (!udpOpen_) {
    if (!net.connected() || now - lastTry_ < RIG_RECONNECT_MS) return;
    lastTry_ = now;
    uint16_t port = cfg_.port ? cfg_.port : rig::dialectDefaultPort(dialect_);
    if (!udp_.begin(port)) {
      setStatus("cannot open UDP port " + String(port));
      return;
    }
    udpOpen_ = true;
    setConnected(true);
    setStatus("listening on UDP port " + String(port));
  }
  static uint8_t buf[2048];
  for (int k = 0; k < 4; k++) {
    int n = udp_.parsePacket();
    if (n <= 0) break;
    n = udp_.read(buf, sizeof(buf));
    if (n > 0) proto_->onDatagram(buf, n, now);
  }
}

void RigLink::setConnected(bool c) {
  std::lock_guard<std::mutex> l(mu_);
  if (st_.connected == c) return;
  st_.connected = c;
  version_++;
}

void RigLink::setStatus(const String &s, bool log) {
  {
    std::lock_guard<std::mutex> l(mu_);
    if (st_.status == s) return;
    st_.status = s;
  }
  version_++;
  if (log) Serial.printf("[rig%u] %s\n", index_ + 1, s.c_str());
}

RigState RigLink::state() {
  std::lock_guard<std::mutex> l(mu_);
  return st_;
}

bool RigLink::setExternal(uint64_t hz, int tx, String &err) {
  if (dialect_ != Dialect::External) {
    err = "radio " + String(index_ + 1) + " is not of type external";
    return false;
  }
  rigAlive();
  if (hz) rigFreq(hz);
  if (tx >= 0) rigTx(tx != 0);
  return true;
}

void RigLink::rigSend(const uint8_t *d, size_t n) {
  if (serial_) {
    if (uart_) uart_->write(d, n);
  } else if (tcp_.connected()) {
    tcp_.write(d, n);
  }
}

void RigLink::rigFreq(uint64_t hz) {
  std::lock_guard<std::mutex> l(mu_);
  if (hz == st_.freq) return;
  st_.freq = hz;
  int8_t b = rig::bandOfFreq(hz);
  if (b != st_.band) {
    st_.band = b;
    st_.bandSinceMs = millis();
  }
  st_.updates++;
  version_++;
}

void RigLink::rigTx(bool on) {
  {
    std::lock_guard<std::mutex> l(mu_);
    if (st_.tx == (int8_t)on) return;
    st_.tx = on;
    st_.updates++;
  }
  version_++;
  Serial.printf("[rig%u] %s at %lu ms\n", index_ + 1, on ? "TX" : "RX", (unsigned long)millis());
}

void RigLink::rigMode(const std::string &mode) {
  std::lock_guard<std::mutex> l(mu_);
  if (st_.mode == mode.c_str()) return;
  st_.mode = mode.c_str();
  version_++;
}

void RigLink::rigAlive() {
  std::lock_guard<std::mutex> l(mu_);
  st_.lastDataMs = millis();
  if (st_.lastDataMs == 0) st_.lastDataMs = 1;
}

void RigLink::rigLog(const std::string &msg) { setStatus(msg.c_str()); }

void RigLink::rigReconnect() {
  if (!serial_ && tcp_.connected()) tcp_.stop();  // loopTcp() reports it and reconnects
}

// ---------------------------------------------------------------------------
// Rigs

void Rigs::begin() {
  for (int i = 0; i < XPA_MAX_RIGS; i++)
    if (!links_[i]) links_[i] = new RigLink(i);
  reconfig_ = true;
  xTaskCreatePinnedToCore([](void *) { rigs.rigTask(); }, "rigs", 8192, nullptr, 1, nullptr,
                          ARDUINO_RUNNING_CORE);
}

void Rigs::reconfigure() { reconfig_ = true; }

void Rigs::suspend() {
  suspendReq_ = true;
  uint32_t t0 = millis();
  while (!suspended_ && millis() - t0 < 6000) delay(5);
}

void Rigs::resume() {
  reconfig_ = true;
  suspendReq_ = false;
}

void Rigs::rigTask() {
  for (;;) {
    if (suspendReq_) {
      if (!suspended_) {
        for (int i = 0; i < XPA_MAX_RIGS; i++) links_[i]->stop();
        suspended_ = true;
      }
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    suspended_ = false;
    if (reconfig_) {
      reconfig_ = false;
      RigConfig cfg[XPA_MAX_RIGS];
      String conflict[XPA_MAX_RIGS];
      {
        AppLock l;
        for (int i = 0; i < XPA_MAX_RIGS; i++) {
          cfg[i] = settings.rigs[i];
          rig::Dialect d = rig::dialectFromName(cfg[i].type.c_str());
          if (!rig::dialectSerial(d) || cfg[i].transport != "serial") continue;
          // a UART belongs to one user: amplifiers first, then radios in order
          for (int a = 0; a < XPA_MAX_AMPS && conflict[i].isEmpty(); a++)
            if (settings.amps[a].enabled && settings.amps[a].uart == cfg[i].uart)
              conflict[i] = "UART" + String(cfg[i].uart) + " is used by amplifier " + String(a + 1);
          for (int r = 0; r < i && conflict[i].isEmpty(); r++)
            if (rig::dialectSerial(rig::dialectFromName(cfg[r].type.c_str())) && cfg[r].transport == "serial" &&
                cfg[r].uart == cfg[i].uart)
              conflict[i] = "UART" + String(cfg[i].uart) + " is used by radio " + String(r + 1);
        }
      }
      for (int i = 0; i < XPA_MAX_RIGS; i++) links_[i]->configure(cfg[i], conflict[i]);
    }
    for (int i = 0; i < XPA_MAX_RIGS; i++) links_[i]->loop();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void Rigs::loop() {
  uint32_t now = millis();
  uint32_t changed = 0;
  for (int r = 0; r < XPA_MAX_RIGS; r++) {
    if (!links_[r]) return;  // not started yet
    uint32_t v = links_[r]->version();
    if (v == seen_[r]) continue;
    seen_[r] = v;
    cache_[r] = links_[r]->state();
    changed |= 1 << r;
    for (auto &l : listeners_) l(r);
  }
  if (!changed && now - lastFollow_ < 20) return;
  lastFollow_ = now;
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    int r = settings.amps[i].rig - 1;
    if (r >= 0 && r < XPA_MAX_RIGS && (changed & (1 << r))) amps.notify(i, CH_RADIO);
    followAmp(i, now);
  }
}

void Rigs::followAmp(int i, uint32_t now) {
  static const RigState kNone;
  const AmpConfig &c = settings.amps[i];
  int r = c.rig - 1;
  bool linked = r >= 0 && r < XPA_MAX_RIGS && cache_[r].active;
  const RigState &s = linked ? cache_[r] : kNone;
  CatPort &p = amps[i];
  const AmpState &a = p.state();
  bool usable = linked && s.online && p.running() && a.online && !p.paused();

  bool mm = usable && s.band >= 0 && a.band >= 0 && a.band != s.band;
  if (mm != mismatch_[i]) {
    mismatch_[i] = mm;
    amps.notify(i, CH_RADIO | CH_STATUS);
    if (mm)
      Serial.printf("[follow] amp%d on %s, radio %d on %s\n", i + 1, bandName(a.band), r + 1, bandName(s.band));
  }

  // Band follow
  uint32_t retry = bandFails_[i] >= 3 ? 10000 : 1000;
  if (usable && c.followBand && s.band >= 0 && a.band >= 0 && a.band != s.band && a.ptt != 1 && s.tx != 1 &&
      (int32_t)(now - s.bandSinceMs) >= RIG_BAND_SETTLE_MS && !bandBusy_[i] && now - lastBandCmd_[i] >= retry) {
    char cmd[8];
    snprintf(cmd, sizeof(cmd), "BN%02d;", s.band);
    int b = s.band;
    uint64_t f = s.freq;
    bandBusy_[i] = true;
    lastBandCmd_[i] = now;
    p.send(cmd, [this, i, b, f](const CatResult &res) {
      bandBusy_[i] = false;
      if (res.status == CatStatus::Ok) {
        bandFails_[i] = 0;
        follow_[i] = String("band ") + bandName(b) + " (" + freqText(f) + ")";
      } else {
        if (bandFails_[i] < 255) bandFails_[i]++;
        follow_[i] = String("band ") + bandName(b) + " failed: " + catStatusName(res.status) + " " + res.reply;
      }
      Serial.printf("[follow] amp%d %s\n", i + 1, follow_[i].c_str());
      amps.notify(i, CH_RADIO | CH_STATUS);
    });
  }

  // PTT follow: only on the radio's band, never with an unknown band
  bool want = usable && c.followTx && settings.netTxAllowed() && rig::dialectCanKey(links_[r]->dialect()) &&
              s.tx == 1 && s.band >= 0 && a.band == s.band;
  if (want != keyed_[i]) {
    keyed_[i] = want;
    // why: logged so a missing or early release can be traced on the console
    String why;
    if (want) why = "radio TX";
    else if (!linked) why = "no radio";
    else if (!s.online) why = "radio offline";
    else if (!a.online) why = "amp offline";
    else if (!c.followTx) why = "PTT follow off";
    else if (!settings.netTxAllowed()) why = settings.netTxError();
    else if (s.tx != 1) why = "radio RX";
    else if (s.band < 0) why = "radio out of band";
    else why = String("band mismatch: amp ") + bandName(a.band) + ", radio " + bandName(s.band);
    follow_[i] = want ? "keyed by the radio" : "released (" + why + ")";
    Serial.printf("[follow] amp%d %s, %s\n", i + 1, want ? "TX1" : "TX0", why.c_str());
    if (p.running() && !p.paused()) {
      uint32_t t0 = millis();
      p.send(want ? "TX1;" : "TX0;", [i, t0](const CatResult &res) {
        Serial.printf("[follow] amp%d %s -> %s %s (%lu ms)\n", i + 1, res.command.c_str(),
                      catStatusName(res.status), res.reply.c_str(), (unsigned long)(millis() - t0));
      }, true, TxSource::Radio);
    }
    amps.notify(i, CH_RADIO | CH_STATUS);
  }
  // amp protection while keyed by the radio (hot switching trips it)
  int32_t trip = a.flags >= 0 ? (a.flags & 0x7B) : 0;
  if (keyed_[i] && trip && trip != lastTrip_[i])
    Serial.printf("[follow] amp%d keyed by the radio, protection trip ST %04lX\n", i + 1, (long)a.flags);
  lastTrip_[i] = trip;
}

static void putState(const RigState &s, JsonObject o) {
  o["online"] = s.online;
  if (s.freq)
    o["freq"] = s.freq;
  else
    o["freq"] = nullptr;
  if (s.band >= 0)
    o["band"] = bandName(s.band);
  else
    o["band"] = nullptr;
  if (s.tx >= 0)
    o["tx"] = s.tx == 1;
  else
    o["tx"] = nullptr;
  if (s.mode.isEmpty())
    o["mode"] = nullptr;
  else
    o["mode"] = s.mode;
}

void Rigs::rigToJson(int r, JsonObject o) {
  const RigConfig &c = settings.rigs[r];
  const RigState &s = cache_[r];
  o["rig"] = r + 1;
  o["name"] = c.name;
  o["type"] = c.type;
  o["transport"] = rig::dialectSerial(rig::dialectFromName(c.type.c_str())) ? c.transport.c_str()
                   : c.type == "n1mm"                                       ? "udp"
                                                                            : "tcp";
  o["active"] = s.active;
  o["connected"] = s.connected;
  putState(s, o);
  o["status"] = s.status;
  o["lastDataMs"] = s.lastDataMs ? millis() - s.lastDataMs : 0;
  JsonArray f = o["amps"].to<JsonArray>();
  for (int i = 0; i < XPA_MAX_AMPS; i++)
    if (settings.amps[i].rig == r + 1) f.add(i + 1);
}

void Rigs::ampRadioToJson(int i, JsonObject o) {
  const AmpConfig &c = settings.amps[i];
  int r = c.rig - 1;
  if (r < 0 || r >= XPA_MAX_RIGS) {
    o["rig"] = 0;
    return;
  }
  const RigState &s = cache_[r];
  o["rig"] = r + 1;
  o["name"] = settings.rigs[r].name;
  o["type"] = settings.rigs[r].type;
  putState(s, o);
  o["followBand"] = c.followBand;
  o["followTx"] = c.followTx;
  o["bandMismatch"] = mismatch_[i];
  o["keyedByRadio"] = keyed_[i];
  o["action"] = follow_[i];
}
