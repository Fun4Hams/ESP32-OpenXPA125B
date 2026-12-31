// SPDX-License-Identifier: GPL-3.0-or-later
#include "cat/cat_port.h"
#include <driver/gpio.h>

static const char *const kBands[] = {"160m", "80m", "60m", "40m", "30m", "20m",
                                     "17m",  "15m", "12m", "10m", "6m"};

const char *bandName(int band) {
  return (band >= 0 && band <= 10) ? kBands[band] : "?";
}

const char *catStatusName(CatStatus s) {
  switch (s) {
    case CatStatus::Ok: return "ok";
    case CatStatus::Error: return "error";
    case CatStatus::Timeout: return "timeout";
    case CatStatus::QueueFull: return "queue_full";
    case CatStatus::Disabled: return "disabled";
    case CatStatus::Rejected: return "rejected";
  }
  return "?";
}

const char *catErrorText(const String &reply) {
  if (reply == "?;") return "unknown command or syntax error";
  if (reply == "E1;") return "parameter out of range";
  if (reply == "E2;") return "not available";
  if (reply == "E3;") return "busy (TX or tune running)";
  return "";
}

static bool isErrorReply(const String &l) {
  return l == "?;" || (l.length() == 3 && l[0] == 'E' && isDigit(l[1]));
}

// ---------------------------------------------------------------------------

// Use the core's own UART objects for UART1/2 so there is only one
// HardwareSerial per UART. UART0 is only handed out when the console runs on
// native USB (ESP32-S3), otherwise it is the console itself.
HardwareSerial *uartObject(int n) {
  switch (n) {
    case 1: return &Serial1;
#if SOC_UART_NUM > 2
    case 2: return &Serial2;
#endif
#if ARDUINO_USB_CDC_ON_BOOT
    case 0: return &Serial0;
#endif
    default: return nullptr;
  }
}

// Pins wired to the SPI flash/PSRAM must never be used.
static bool isFlashPin(int p) {
#if CONFIG_IDF_TARGET_ESP32
  return p >= 6 && p <= 11;
#elif CONFIG_IDF_TARGET_ESP32S3
  return p >= 26 && p <= 32;
#else
  return false;
#endif
}

bool uartPinsValid(int uart, int rxPin, int txPin) {
  return uartObject(uart) && rxPin >= 0 && txPin >= 0 && rxPin != txPin && GPIO_IS_VALID_GPIO(rxPin) &&
         GPIO_IS_VALID_OUTPUT_GPIO(txPin) && !isFlashPin(rxPin) && !isFlashPin(txPin);
}

bool CatPort::begin(int uart, int rxPin, int txPin, uint16_t pollMs) {
  end();
  HardwareSerial *s = uartObject(uart);
  if (!uartPinsValid(uart, rxPin, txPin)) {
    Serial.printf("[cat%u] invalid UART/pins (uart %d rx %d tx %d), port not started\n", index_ + 1, uart,
                  rxPin, txPin);
    return false;
  }
  pollMs_ = constrain(pollMs, 100, 10000);
  Serial.printf("[cat%u] starting UART%d rx %d tx %d ...\n", index_ + 1, uart, rxPin, txPin);
  Serial.flush();
  s->setRxBufferSize(256);
  // room for a whole XMODEM-1K block, so the flasher never blocks loop()
  s->setTxBufferSize(1100);
  s->begin(CAT_BAUD, SERIAL_8N1, rxPin, txPin);
  if (s->baudRate() == 0) {
    Serial.printf("[cat%u] UART%d failed to start\n", index_ + 1, uart);
    s->end();
    return false;
  }
  serial_ = s;
  state_ = AmpState();
  busy_ = false;
  paused_ = false;
  missed_ = 0;
  needInfo_ = true;
  unsupported_ = 0;
  lastProbe_ = millis() - POLL_OFFLINE_MS;
  Serial.printf("[cat%u] UART%d running at %lu baud, poll %u ms\n", index_ + 1, uart,
                (unsigned long)s->baudRate(), pollMs_);
  return true;
}

void CatPort::end() {
  if (!serial_) return;
  serial_->end();
  serial_ = nullptr;
  // fail everything that is still waiting
  if (busy_) finish(CatStatus::Disabled, "");
  while (!queue_.empty()) {
    Pending p = queue_.front();
    queue_.pop_front();
    if (p.cb) p.cb({CatStatus::Disabled, p.cmd, "", ""});
  }
  pollQ_.clear();
  holdNet_ = holdRadio_ = false;
  paused_ = false;
  bool wasOnline = state_.online;
  state_ = AmpState();
  if (wasOnline) notify(CH_ONLINE);
}

void CatPort::pause() {
  if (!serial_ || paused_) return;
  if (busy_) finish(CatStatus::Disabled, "");
  while (!queue_.empty()) {
    Pending p = queue_.front();
    queue_.pop_front();
    if (p.cb) p.cb({CatStatus::Disabled, p.cmd, "", ""});
  }
  pollQ_.clear();
  holdNet_ = holdRadio_ = false;
  paused_ = true;
  if (state_.online) setOnline(false);
  rxLine_ = "";
  notify(CH_ONLINE);
  Serial.printf("[cat%u] paused, UART handed over\n", index_ + 1);
}

void CatPort::resume() {
  if (!serial_ || !paused_) return;
  while (serial_->available()) serial_->read();
  paused_ = false;
  missed_ = 0;
  rxLine_ = "";
  lastProbe_ = millis() - POLL_OFFLINE_MS;
  notify(CH_ONLINE);
  Serial.printf("[cat%u] resumed\n", index_ + 1);
}

void CatPort::setTxKeepAlive(bool on) {
  if (on == txKeepAlive_) return;
  txKeepAlive_ = on;
  if (!on && holdNet_) {
    holdNet_ = false;
    Serial.printf("[cat%u] TX keep-alive off, TX1 is no longer repeated\n", index_ + 1);
  }
  notify(CH_SETTINGS | CH_STATUS);
}

bool CatPort::send(const String &raw, CatCallback cb, bool urgent, TxSource src) {
  String cmd;
  cmd.reserve(raw.length() + 1);
  for (size_t i = 0; i < raw.length(); i++) {
    char c = raw[i];
    if (c == ' ' || c == '\r' || c == '\n') continue;
    cmd += (char)toupper(c);
  }
  if (!cmd.endsWith(";")) cmd += ';';

  auto fail = [&](CatStatus st) {
    if (cb) cb({st, cmd, "", ""});
    return false;
  };
  if (!serial_ || paused_) return fail(CatStatus::Disabled);
  // two letters, optional parameter, exactly one ';' at the end, max 32 chars
  if (cmd.length() < 3 || cmd.length() > 32 || !isAlpha(cmd[0]) || !isAlpha(cmd[1]) ||
      cmd.indexOf(';') != (int)cmd.length() - 1)
    return fail(CatStatus::Rejected);
  if (queue_.size() >= CAT_QUEUE_LEN) return fail(CatStatus::QueueFull);

  if (cmd == "TX1;") {
    bool held = txHold();
    if (src == TxSource::Radio) holdRadio_ = true;
    if (src == TxSource::Network && txKeepAlive_) holdNet_ = true;
    if (!held && txHold())
      Serial.printf("[cat%u] TX1: keyed, holding until TX0\n", index_ + 1);
    else if (!txHold() && state_.catTx != 1)
      Serial.printf("[cat%u] TX1: keyed, the sender must repeat it within %d s\n", index_ + 1,
                    state_.txTimeout > 0 ? state_.txTimeout : 10);
    lastTx1_ = millis();
    notify(CH_STATUS);
  } else if (cmd == "TX0;" || cmd == "PS0;") {
    if (txHold()) Serial.printf("[cat%u] %s: TX hold released\n", index_ + 1, cmd.c_str());
    holdNet_ = holdRadio_ = false;
    notify(CH_STATUS);
  }

  // Keying: only the newest TX1/TX0 counts. A TX1 or TX0 that is still
  // waiting would otherwise be sent after this one and undo it (key the amp
  // again after a release).
  if (cmd == "TX1;" || cmd == "TX0;") {
    for (auto it = queue_.begin(); it != queue_.end();) {
      if (it->cmd == "TX1;" || it->cmd == "TX0;") {
        CatCallback old = it->cb;
        String oc = it->cmd;
        it = queue_.erase(it);
        if (old) old({CatStatus::Rejected, oc, "", ""});
      } else {
        ++it;
      }
    }
  }

  Pending p{cmd, cb, false, urgent};
  if (urgent) {
    // before normal commands, but after urgent ones queued earlier (in order)
    auto it = queue_.begin();
    while (it != queue_.end() && it->urgent) ++it;
    queue_.insert(it, p);
  } else {
    queue_.push_back(p);
  }
  return true;
}

void CatPort::handleTxHold() {
  if (!txHold()) return;
  // rekey 2 s before the amp's timeout, at the latest after half of it
  uint32_t to = (state_.txTimeout > 0 ? state_.txTimeout : 10) * 1000UL;
  uint32_t repeat = max<uint32_t>(to / 2, to > 2000 ? to - 2000 : 0);
  if (millis() - lastTx1_ >= repeat) {
    send("TX1;", [this](const CatResult &r) {
      if (r.status != CatStatus::Ok)
        Serial.printf("[cat%u] rekey TX1 -> %s %s\n", index_ + 1, catStatusName(r.status), r.reply.c_str());
    }, true, TxSource::Rekey);
  }
}

void CatPort::schedulePolls() {
  if (!pollQ_.empty()) return;
  uint32_t now = millis();
  auto add = [&](const char *c) { pollQ_.push_back({String(c), nullptr, true, false}); };

  if (!state_.online) {
    if (now - lastProbe_ >= POLL_OFFLINE_MS) {
      lastProbe_ = now;
      add("ID;");
    }
    return;
  }
  if (needInfo_) {
    needInfo_ = false;
    add("ID;");
    add("FV;");
    lastSlow_ = now - POLL_SLOW_MS;  // read all settings right away
  }
  if (now - lastFast_ >= pollMs_) {
    lastFast_ = now;
    add("MT;");
    add("ST;");
    add("PT;");
    add("PE;");
    if (state_.tuneState == 2) add("TU;");
    // band changed: read its ATU match now, not only at the next slow poll
    if (state_.atuBand >= 0 && state_.atuBand != state_.band && !(unsupported_ & 8)) add("AM;");
    if (state_.liveBand >= 0 && state_.liveBand != state_.band && !(unsupported_ & 16)) add("AP;");
  }
  if (now - lastFan_ >= POLL_FAN_MS) {
    lastFan_ = now;
    if (!(unsupported_ & 1)) add("FP;");
    if (!(unsupported_ & 2)) add("FR;");
  }
  if (now - lastSlow_ >= POLL_SLOW_MS) {
    lastSlow_ = now;
    add("PS;");
    add("OP;");
    add("AT;");
    add("BM;");
    add("BN;");
    add("TO;");
    if (!(unsupported_ & 4)) add("BL;");
    add("TX;");
    add("TU;");
    add("TR;");
    if (!(unsupported_ & 8)) add("AM;");
    if (!(unsupported_ & 16)) add("AP;");
  }
}

void CatPort::startNext() {
  std::deque<Pending> *q = !queue_.empty() ? &queue_ : (!pollQ_.empty() ? &pollQ_ : nullptr);
  if (!q) return;
  current_ = q->front();
  q->pop_front();
  // drop anything left over from an earlier, timed out command
  while (serial_->available()) serial_->read();
  rxLine_ = "";
  serial_->print(current_.cmd);
  sentAt_ = millis();
  busy_ = true;
}

void CatPort::handleLine(const String &line) {
  if (!busy_) return;  // unsolicited or late: ignore
  if (isErrorReply(line)) {
    finish(CatStatus::Error, line);
    return;
  }
  if (line.length() >= 3 && toupper(line[0]) == current_.cmd[0] && toupper(line[1]) == current_.cmd[1]) {
    finish(CatStatus::Ok, line);
  }
  // otherwise a stale reply to an older command: keep waiting
}

void CatPort::finish(CatStatus st, const String &reply) {
  busy_ = false;
  Pending p = current_;
  current_ = Pending();

  if (st == CatStatus::Timeout) {
    state_.timeouts++;
    if (missed_ < 255) missed_++;
    if (missed_ >= CAT_OFFLINE_AFTER && state_.online) setOnline(false);
  } else if (st == CatStatus::Ok || st == CatStatus::Error) {
    missed_ = 0;
    state_.replies++;
    state_.lastSeenMs = millis();
    if (!state_.online) setOnline(true);
  }

  // Older OpenXPA125B firmware does not know FP, FR, BL, AM and AP: stop polling them
  if (st == CatStatus::Error && p.poll && reply == "?;") {
    if (p.cmd == "FP;") unsupported_ |= 1;
    else if (p.cmd == "FR;") unsupported_ |= 2;
    else if (p.cmd == "BL;") unsupported_ |= 4;
    else if (p.cmd == "AM;") unsupported_ |= 8;
    else if (p.cmd == "AP;") unsupported_ |= 16;
  }

  CatResult r{st, p.cmd, reply, ""};
  if (st == CatStatus::Ok) {
    r.value = reply.substring(2, reply.length() - 1);
    parseReply(p.cmd, reply, p.poll);
  }
  if (p.cb) p.cb(r);
}

void CatPort::setOnline(bool on) {
  if (on) {
    state_.online = true;
    needInfo_ = true;
    unsupported_ = 0;
    Serial.printf("[cat%u] amplifier online\n", index_ + 1);
  } else {
    state_.clearValues();
    state_.online = false;
    pollQ_.clear();
    holdNet_ = holdRadio_ = false;
    Serial.printf("[cat%u] amplifier offline\n", index_ + 1);
  }
  notify(0xFFFFFFFF);
}

void CatPort::notify(uint32_t changes) { pendingChanges_ |= changes; }

// Parse a comma separated list of integers (base 10 or 16). Returns the count.
static int parseList(const String &v, int32_t *out, int max, int base = 10) {
  int n = 0, start = 0;
  while (n < max && start <= (int)v.length()) {
    int comma = v.indexOf(',', start);
    if (comma < 0) comma = v.length();
    String part = v.substring(start, comma);
    if (part.isEmpty()) break;
    out[n++] = strtol(part.c_str(), nullptr, base);
    start = comma + 1;
  }
  return n;
}

void CatPort::parseReply(const String &cmd, const String &reply, bool fromPoll) {
  String c = reply.substring(0, 2);
  String v = reply.substring(2, reply.length() - 1);
  int32_t n = v.toInt();
  uint32_t ch = 0;
  const int8_t oldTune = state_.tuneState;

  auto set8 = [&](int8_t &f, int32_t val, uint32_t bit) {
    if (f != (int8_t)val) { f = (int8_t)val; ch |= bit; }
  };
  auto set32 = [&](int32_t &f, int32_t val, uint32_t bit) {
    if (f != val) { f = val; ch |= bit; }
  };

  if (c == "ID") { if (state_.id != v) { state_.id = v; ch |= CH_INFO; } }
  else if (c == "FV") { if (state_.fwVersion != v) { state_.fwVersion = v; ch |= CH_INFO; } }
  else if (c == "PS") set8(state_.power, n, CH_SETTINGS);
  else if (c == "OP") set8(state_.paSetting, n, CH_SETTINGS);
  else if (c == "AT") set8(state_.atu, n, CH_SETTINGS);
  else if (c == "BM") set8(state_.bandMode, n, CH_SETTINGS);
  else if (c == "BN") set8(state_.band, n, CH_SETTINGS);
  else if (c == "TO") { if (state_.txTimeout != n) { state_.txTimeout = n; ch |= CH_SETTINGS; } }
  else if (c == "BL") set8(state_.backlight, n, CH_SETTINGS);
  else if (c == "FP") {
    // FP<duty 0.1 %>,<ccr>
    int32_t f[2];
    if (parseList(v, f, 2) == 2) {
      set32(state_.fanDuty, f[0], CH_FAN);
      set32(state_.fanCcr, f[1], CH_FAN);
    }
  }
  else if (c == "FR") {
    // FR<rpm>,<pulses per second x10>
    int32_t f[2];
    if (parseList(v, f, 2) == 2) {
      set32(state_.fanRpm, f[0], CH_FAN);
      set32(state_.fanPulses, f[1], CH_FAN);
    }
  }
  else if (c == "PE") set8(state_.paInLine, n, CH_STATUS);
  else if (c == "PT") set8(state_.ptt, n, CH_STATUS);
  else if (c == "TX") set8(state_.catTx, n, CH_STATUS);
  else if (c == "ST") set32(state_.flags, strtol(v.c_str(), nullptr, 16), CH_STATUS);
  else if (c == "TU") set8(state_.tuneState, n, CH_TUNE);
  else if (c == "TR") {
    // TR<s>,<metric>,<hhhhhh>
    int a = v.indexOf(','), b = v.indexOf(',', a + 1);
    if (a > 0 && b > a) {
      set8(state_.tuneState, v.substring(0, a).toInt(), CH_TUNE);
      set32(state_.tuneMetric, v.substring(a + 1, b).toInt(), CH_TUNE);
      set32(state_.tuneWord, strtol(v.substring(b + 1).c_str(), nullptr, 16), CH_TUNE);
    }
  }
  else if (c == "AM" || c == "AP") {
    // <bb>,<t>,<l>,<c> or <bb>,- (AM: no match stored, AP: no live setting). A
    // poll reads the band in use; replies for other bands (raw commands) are not kept.
    const bool live = c == "AP";
    int32_t f[4];
    int comma = v.indexOf(',');
    int band = comma > 0 ? v.substring(0, comma).toInt() : -1;
    bool empty = comma > 0 && v.substring(comma + 1) == "-";
    if ((empty || parseList(v, f, 4) == 4) && (fromPoll || band == state_.band)) {
      auto set16 = [&](int16_t &x, int32_t val) {
        if (x != (int16_t)val) { x = (int16_t)val; ch |= CH_TUNE; }
      };
      set8(live ? state_.liveBand : state_.atuBand, band, CH_TUNE);
      set8(live ? state_.liveActive : state_.atuStored, empty ? 0 : 1, CH_TUNE);
      set16(live ? state_.liveType : state_.atuType, empty ? -1 : f[1]);
      set16(live ? state_.liveL : state_.atuL, empty ? -1 : f[2]);
      set16(live ? state_.liveC : state_.atuC, empty ? -1 : f[3]);
      // storing or erasing a match ends the live setting of that band
      if (!live && cmd.indexOf(',') > 0 && state_.liveBand == band && state_.liveActive == 1) {
        set8(state_.liveActive, 0, CH_TUNE);
        state_.liveType = state_.liveL = state_.liveC = -1;
      }
    }
  }
  else if (c == "AL") set32(state_.meters.alc, n, CH_METERS);
  else if (c == "SI") set32(state_.meters.swrIn, n, CH_METERS);
  else if (c == "SO") set32(state_.meters.swrOut, n, CH_METERS);
  else if (c == "PI") set32(state_.meters.powerIn, n, CH_METERS);
  else if (c == "PO") set32(state_.meters.powerOut, n, CH_METERS);
  else if (c == "TP") set32(state_.meters.temp, n, CH_METERS);
  else if (c == "CU") set32(state_.meters.current, n, CH_METERS);
  else if (c == "VO") set32(state_.meters.voltage, n, CH_METERS);
  else if (c == "MT") {
    int32_t m[8];
    if (parseList(v, m, 8) == 8) {
      AmpMeters &t = state_.meters;
      set32(t.alc, m[0], CH_METERS);
      set32(t.swrIn, m[1], CH_METERS);
      set32(t.swrOut, m[2], CH_METERS);
      set32(t.powerIn, m[3], CH_METERS);
      set32(t.powerOut, m[4], CH_METERS);
      set32(t.temp, m[5], CH_METERS);
      set32(t.current, m[6], CH_METERS);
      set32(t.voltage, m[7], CH_METERS);
    }
  }
  else if (c == "RA") {
    int32_t r[12];
    if (parseList(v, r, 12) == 12) {
      memcpy(state_.raw, r, sizeof(r));
      state_.rawValid = true;
      ch |= CH_DEBUG;
    }
  }
  else if (c == "RL") set32(state_.relayWord, strtol(v.c_str(), nullptr, 16), CH_DEBUG);

  // tune finished: read its result (TR), the stored match (AM) and AP right away
  if (oldTune == 2 && state_.tuneState != 2) lastSlow_ = millis() - POLL_SLOW_MS;

  if (ch) notify(ch);
}

void CatPort::loop() {
  if (!serial_) return;
  if (paused_) {
    flushChanges();
    return;
  }

  while (serial_->available()) {
    char ch = (char)serial_->read();
    if (ch == '\r' || ch == '\n' || ch == ' ') continue;
    rxLine_ += ch;
    if (ch == ';') {
      String line = rxLine_;
      rxLine_ = "";
      handleLine(line);
    } else if (rxLine_.length() > CAT_MAX_LINE) {
      rxLine_ = "";
    }
  }

  if (busy_ && millis() - sentAt_ > CAT_REPLY_TIMEOUT_MS) finish(CatStatus::Timeout, "");

  handleTxHold();
  schedulePolls();
  if (!busy_) startNext();

  flushChanges();
}

void CatPort::flushChanges() {
  if (pendingChanges_ && changeCb_) {
    uint32_t c = pendingChanges_;
    pendingChanges_ = 0;
    changeCb_(index_, c);
  }
}
