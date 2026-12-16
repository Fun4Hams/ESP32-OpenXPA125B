// SPDX-License-Identifier: GPL-3.0-or-later
// CAT dialects of radios and SDR software (see rig_proto.h). Plain C++, no
// Arduino: the host test in tools/rig_test builds this file as it is.
#include "rig/rig_proto.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rig {

// ---------------------------------------------------------------------------
// dialects and bands

struct DialectInfo {
  Dialect d;
  const char *name;
  bool canKey;
  bool serial;
  uint16_t port;
  uint32_t baud;
};

static const DialectInfo kDialects[] = {
    {Dialect::None, "none", false, false, 0, 0},
    {Dialect::Rigctld, "rigctld", true, false, 4532, 0},
    {Dialect::Tci, "tci", true, false, 40001, 0},
    {Dialect::Flex, "flex", true, false, 4992, 0},
    {Dialect::N1mm, "n1mm", false, false, 12060, 0},
    {Dialect::External, "external", false, false, 0, 0},
    {Dialect::Kenwood, "kenwood", true, true, 0, 9600},
    {Dialect::Yaesu, "yaesu", true, true, 0, 38400},
    {Dialect::Civ, "civ", true, true, 0, 19200},
    {Dialect::Ft817, "ft817", true, true, 0, 9600},
};

static const DialectInfo &info(Dialect d) {
  for (const auto &i : kDialects)
    if (i.d == d) return i;
  return kDialects[0];
}

const char *dialectName(Dialect d) { return info(d).name; }
bool dialectCanKey(Dialect d) { return info(d).canKey; }
bool dialectSerial(Dialect d) { return info(d).serial; }
uint16_t dialectDefaultPort(Dialect d) { return info(d).port; }
uint32_t dialectDefaultBaud(Dialect d) { return info(d).baud; }

Dialect dialectFromName(const std::string &s) {
  std::string l;
  for (char c : s) l += (char)tolower((unsigned char)c);
  for (const auto &i : kDialects)
    if (l == i.name) return i.d;
  return Dialect::None;
}

int bandOfFreq(uint64_t hz) {
  static const uint32_t edges[11][2] = {
      {1800000, 2000000},   {3500000, 4000000},   {5060000, 5450000},   {7000000, 7300000},
      {10100000, 10150000}, {14000000, 14350000}, {18068000, 18168000}, {21000000, 21450000},
      {24890000, 24990000}, {28000000, 29700000}, {50000000, 54000000},
  };
  for (int b = 0; b < 11; b++)
    if (hz >= edges[b][0] && hz <= edges[b][1]) return b;
  return -1;
}

// ---------------------------------------------------------------------------
// helpers

static bool startsWith(const std::string &s, const char *p) { return s.compare(0, strlen(p), p) == 0; }

static bool allDigits(const std::string &s, size_t from, size_t len) {
  if (from + len > s.size() || len == 0) return false;
  for (size_t k = from; k < from + len; k++)
    if (!isdigit((unsigned char)s[k])) return false;
  return true;
}

static uint64_t toU64(const std::string &s, size_t from, size_t len) {
  uint64_t v = 0;
  for (size_t k = from; k < from + len && k < s.size(); k++) v = v * 10 + (s[k] - '0');
  return v;
}

static bool parseBool(const std::string &s) {
  std::string l;
  for (char c : s)
    if (!isspace((unsigned char)c)) l += (char)tolower((unsigned char)c);
  return l == "true" || l == "1" || l == "on" || l == "yes";
}

static std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> out;
  size_t a = 0;
  while (true) {
    size_t b = s.find(sep, a);
    out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
    if (b == std::string::npos) break;
    a = b + 1;
  }
  return out;
}

static std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}

// ---------------------------------------------------------------------------
// Hamlib rigctld (plain protocol): "f\n" -> "14074000\n", "t\n" -> "0\n".
// Errors are "RPRT -n". SDR++, GQRX and SDRangel speak the same subset.

class RigctldProto : public Protocol {
 public:
  using Protocol::Protocol;
  void onConnect(uint32_t now) override {
    step_ = -1;
    line_.clear();
    lastCycle_ = now - opt_.pollMs;
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    for (size_t k = 0; k < n; k++) {
      char c = (char)d[k];
      if (c == '\n') {
        handle(trim(line_), now);
        line_.clear();
      } else if (line_.size() < 200) {
        line_ += c;
      }
    }
  }
  void tick(uint32_t now) override {
    if (step_ >= 0 && now - sentAt_ > 2000) {
      sink_.rigLog("rigctld: no answer");
      step_ = -1;
    }
    if (step_ < 0 && now - lastCycle_ >= opt_.pollMs) {
      lastCycle_ = now;
      ask(0, "f\n", now);
    }
  }

 private:
  void ask(int step, const char *cmd, uint32_t now) {
    step_ = step;
    sentAt_ = now;
    send(cmd);
  }
  void handle(const std::string &l, uint32_t now) {
    if (step_ < 0) return;  // unexpected line
    bool err = startsWith(l, "RPRT");
    if (step_ == 0) {
      if (err) {
        sink_.rigLog("rigctld: get_freq failed: " + l);
        step_ = -1;
        return;
      }
      double f = strtod(l.c_str(), nullptr);
      if (f > 0) {
        sink_.rigAlive();
        sink_.rigFreq((uint64_t)(f + 0.5));
      }
      if (noPtt_)
        step_ = -1;
      else
        ask(1, "t\n", now);
    } else if (step_ == 1) {
      if (err) {
        noPtt_ = true;
        sink_.rigLog("rigctld: get_ptt not supported, TX state unknown");
      } else {
        sink_.rigTx(atoi(l.c_str()) != 0);
      }
      step_ = -1;
    }
  }
  std::string line_;
  int step_ = -1;
  uint32_t sentAt_ = 0, lastCycle_ = 0;
  bool noPtt_ = false;
};

// ---------------------------------------------------------------------------
// Kenwood / Elecraft and newer Yaesu ASCII. Messages end with ';'.
//
// Kenwood: IF; carries frequency (11 digits at 2) and TX/RX (at 28). Never
// send TX; to a Kenwood or Elecraft: it keys the radio. With AI on, the
// radio reports "TX0;"/"RX;" by itself.
// Yaesu: FA;/FB; (9 digits), FT; (TX VFO), TX; is a read here (TX0 = RX).

class AsciiProto : public Protocol {
 public:
  AsciiProto(Sink &s, const Options &o, bool yaesu) : Protocol(s, o), yaesu_(yaesu) {}
  void onConnect(uint32_t now) override {
    msg_.clear();
    pending_.clear();
    cycle_.clear();
    lastCycle_ = now - opt_.pollMs;
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    for (size_t k = 0; k < n; k++) {
      char c = (char)d[k];
      if (c == ';') {
        handle(trim(msg_), now);
        msg_.clear();
      } else if (c == '\r' || c == '\n') {
        // ignore
      } else if (msg_.size() < 64) {
        msg_ += c;
      } else {
        msg_.clear();
      }
    }
  }
  void tick(uint32_t now) override {
    if (opt_.listenOnly) return;
    if (!pending_.empty() && now - sentAt_ > 400) {
      pending_.clear();  // no answer, go on with the cycle
      if (++missed_ == 3) sink_.rigLog("CAT: no answer from the radio");
    }
    if (pending_.empty() && !cycle_.empty()) {
      next(now);
      return;
    }
    if (pending_.empty() && now - lastCycle_ >= opt_.pollMs) {
      lastCycle_ = now;
      if (yaesu_) {
        if (ftOk_) cycle_.push_back("FT");
        cycle_.push_back(ft_ == 1 ? "FB" : "FA");
        if (txOk_) cycle_.push_back("TX");
      } else {
        cycle_.push_back("IF");
        if (ftOk_) cycle_.push_back("FT");
        if (ft_ == 1) cycle_.push_back("FB");
      }
      next(now);
    }
  }

 private:
  void next(uint32_t now) {
    pending_ = cycle_.front();
    cycle_.erase(cycle_.begin());
    sentAt_ = now;
    send(pending_ + ";");
  }
  void handle(const std::string &m, uint32_t now) {
    (void)now;
    if (m.empty()) return;
    std::string was = pending_;
    if (m == "?" || m == "E" || m == "O") {  // error: Kenwood ?, Yaesu ? / E / O
      if (!was.empty() && ++errors_[was == "FT" ? 0 : was == "TX" ? 1 : 2] >= 3) {
        if (was == "FT") ftOk_ = false, ft_ = 0;
        if (was == "TX") txOk_ = false, sink_.rigLog("CAT: TX; not supported, TX state unknown");
      }
      pending_.clear();
      return;
    }
    std::string cmd = m.substr(0, 2);
    for (auto &c : cmd) c = (char)toupper((unsigned char)c);
    if (cmd == was) pending_.clear();
    missed_ = 0;
    if (cmd == "FA" || cmd == "FB") {
      size_t len = m.size() - 2;
      if (allDigits(m, 2, len)) {
        sink_.rigAlive();
        if ((cmd == "FA") == (ft_ != 1)) sink_.rigFreq(toU64(m, 2, len));
      }
    } else if (cmd == "IF") {
      if (yaesu_) {
        // Yaesu: IF + memory channel (3) + frequency (9)
        if (allDigits(m, 5, 9)) {
          sink_.rigAlive();
          if (ft_ != 1) sink_.rigFreq(toU64(m, 5, 9));
        }
      } else if (m.size() >= 29 && allDigits(m, 2, 11)) {
        sink_.rigAlive();
        // With a split TX VFO the frequency comes from FB
        if (ft_ != 1) sink_.rigFreq(toU64(m, 2, 11));
        sink_.rigTx(m[28] == '1');
      }
    } else if (cmd == "FT" && m.size() == 3 && isdigit((unsigned char)m[2])) {
      ft_ = m[2] - '0';
    } else if (cmd == "TX") {
      if (yaesu_) {
        if (m.size() == 3) sink_.rigTx(m[2] != '0');
      } else {
        sink_.rigTx(true);  // Kenwood AI: TX0; / TX1; / TX; = transmitting
      }
    } else if (cmd == "RX" && !yaesu_) {
      sink_.rigTx(false);
    }
  }
  bool yaesu_;
  std::string msg_, pending_;
  std::vector<std::string> cycle_;
  uint32_t sentAt_ = 0, lastCycle_ = 0;
  int ft_ = 0;
  bool ftOk_ = true, txOk_ = true;
  uint8_t errors_[3] = {0, 0, 0};
  uint8_t missed_ = 0;
};

// ---------------------------------------------------------------------------
// Icom / Xiegu CI-V: FE FE <to> <from> <cmd> [data] FD.
// Polls 03 (frequency) and 1C 00 (TX state); also takes the transceive
// broadcasts (cmd 00) and, when only listening, what other controllers set.

class CivProto : public Protocol {
 public:
  CivProto(Sink &s, const Options &o) : Protocol(s, o), radio_(o.civAddr) {}
  void onConnect(uint32_t now) override {
    buf_.clear();
    pending_ = -1;
    lastCycle_ = now - opt_.pollMs;
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    for (size_t k = 0; k < n; k++) {
      uint8_t b = d[k];
      if (buf_.empty() && b != 0xFE) continue;
      if (buf_.size() == 1 && b != 0xFE) {
        buf_.clear();
        continue;
      }
      if (b == 0xFE && buf_.size() >= 2) {
        // FE FE FE ...: stay in sync (some radios send extra preambles)
        if (buf_.size() == 2) continue;
        buf_.clear();
        buf_.push_back(0xFE);
        continue;
      }
      buf_.push_back(b);
      if (b == 0xFD) {
        frame(now);
        buf_.clear();
      } else if (b == 0xFC || buf_.size() > 32) {
        buf_.clear();  // collision (jammer code) or garbage
      }
    }
  }
  void tick(uint32_t now) override {
    if (opt_.listenOnly || radio_ == 0) return;
    if (pending_ >= 0 && now - sentAt_ > 300) {
      pending_ = -1;
      if (++missed_ == 3) sink_.rigLog("CI-V: no answer from the radio");
    }
    if (pending_ >= 0) return;
    if (step_ == 1 && txOk_) {
      const uint8_t q[] = {0xFE, 0xFE, radio_, opt_.civCtrl, 0x1C, 0x00, 0xFD};
      ask(1, q, sizeof(q), now);
      step_ = 0;
      return;
    }
    if (now - lastCycle_ >= opt_.pollMs) {
      lastCycle_ = now;
      const uint8_t q[] = {0xFE, 0xFE, radio_, opt_.civCtrl, 0x03, 0xFD};
      ask(0, q, sizeof(q), now);
      step_ = 1;
    }
  }
  uint8_t radioAddr() const { return radio_; }

 private:
  void ask(int what, const uint8_t *q, size_t n, uint32_t now) {
    pending_ = what;
    sentAt_ = now;
    send(q, n);
  }
  static bool bcdFreq(const uint8_t *d, size_t n, uint64_t &hz) {
    if (n != 4 && n != 5) return false;
    uint64_t v = 0, mul = 1;
    for (size_t k = 0; k < n; k++) {
      uint8_t lo = d[k] & 0x0F, hi = d[k] >> 4;
      if (lo > 9 || hi > 9) return false;
      v += (lo + 10 * hi) * mul;
      mul *= 100;
    }
    hz = v;
    return true;
  }
  void frame(uint32_t now) {
    (void)now;
    // buf_: FE FE to from cmd data... FD
    if (buf_.size() < 6) return;
    uint8_t to = buf_[2], from = buf_[3], cmd = buf_[4];
    const uint8_t *data = buf_.data() + 5;
    size_t n = buf_.size() - 6;
    if (from == opt_.civCtrl && !opt_.listenOnly) return;  // our own echo on the bus
    if (radio_ == 0 && (cmd == 0x00 || cmd == 0x03) && (n == 4 || n == 5) && from != opt_.civCtrl &&
        from < 0xE0) {
      radio_ = from;
      char m[48];
      snprintf(m, sizeof(m), "CI-V: radio address %02Xh", radio_);
      sink_.rigLog(m);
    }
    if (radio_ == 0) return;
    uint64_t hz;
    if (from == radio_) {
      missed_ = 0;
      if ((cmd == 0x00 || cmd == 0x03) && bcdFreq(data, n, hz)) {
        sink_.rigAlive();
        sink_.rigFreq(hz);
        if (pending_ == 0) pending_ = -1;
      } else if (cmd == 0x1C && n == 2 && data[0] == 0x00) {
        sink_.rigAlive();
        sink_.rigTx(data[1] != 0);
        if (pending_ == 1) pending_ = -1;
      } else if (cmd == 0xFA) {  // NG
        if (pending_ == 1 && ++txNg_ >= 3) {
          txOk_ = false;
          sink_.rigLog("CI-V: TX state (1C 00) not supported, TX state unknown");
        }
        pending_ = -1;
      } else if (cmd == 0xFB) {
        pending_ = -1;
      }
    } else if (to == radio_ && opt_.listenOnly) {
      // another controller (PC software) talking to the radio
      if (cmd == 0x05 && bcdFreq(data, n, hz)) sink_.rigFreq(hz);
      if (cmd == 0x1C && n == 2 && data[0] == 0x00) sink_.rigTx(data[1] != 0);
    }
  }
  std::vector<uint8_t> buf_;
  uint8_t radio_;
  int pending_ = -1;
  int step_ = 0;
  uint32_t sentAt_ = 0, lastCycle_ = 0;
  bool txOk_ = true;
  uint8_t txNg_ = 0, missed_ = 0;
};

// ---------------------------------------------------------------------------
// Yaesu FT-817/818/857/897: 5 byte commands, answers without framing.
// 00 00 00 00 03 -> 4 bytes BCD frequency (10 Hz, MSB first) + mode
// 00 00 00 00 F7 -> TX status: bit 7 clear while transmitting (0xFF in RX),
// as Hamlib reads it.

class Ft817Proto : public Protocol {
 public:
  using Protocol::Protocol;
  void onConnect(uint32_t now) override {
    buf_.clear();
    step_ = -1;
    lastCycle_ = now - opt_.pollMs;
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    if (step_ < 0) return;  // nothing asked: ignore
    buf_.insert(buf_.end(), d, d + n);
    if (step_ == 0 && buf_.size() >= 5) {
      uint64_t v = 0;
      bool ok = true;
      for (int k = 0; k < 4; k++) {
        uint8_t hi = buf_[k] >> 4, lo = buf_[k] & 0x0F;
        if (hi > 9 || lo > 9) ok = false;
        v = v * 100 + hi * 10 + lo;
      }
      if (ok) {
        sink_.rigAlive();
        sink_.rigFreq(v * 10);
        static const char *const modes[] = {"LSB", "USB", "CW", "CWR", "AM", "", "WFM", "", "FM", "", "DIG", "", "PKT"};
        uint8_t m = buf_[4];
        if (m < 13 && modes[m][0]) sink_.rigMode(modes[m]);
      }
      buf_.clear();
      ask(1, now);
    } else if (step_ == 1 && !buf_.empty()) {
      sink_.rigTx((buf_[0] & 0x80) == 0);
      buf_.clear();
      step_ = -1;
    }
  }
  void tick(uint32_t now) override {
    if (step_ >= 0 && now - sentAt_ > 300) {
      buf_.clear();
      step_ = -1;
    }
    if (step_ < 0 && now - lastCycle_ >= opt_.pollMs) {
      lastCycle_ = now;
      ask(0, now);
    }
  }

 private:
  void ask(int step, uint32_t now) {
    const uint8_t q[5] = {0, 0, 0, 0, (uint8_t)(step == 0 ? 0x03 : 0xF7)};
    step_ = step;
    sentAt_ = now;
    buf_.clear();
    send(q, 5);
  }
  std::vector<uint8_t> buf_;
  int step_ = -1;
  uint32_t sentAt_ = 0, lastCycle_ = 0;
};

// ---------------------------------------------------------------------------
// FlexRadio SmartSDR TCP API (port 4992). Status lines:
//   S<handle>|slice 0 in_use=1 RF_frequency=14.074000 tx=1 mode=DIGU ...
//   S<handle>|interlock state=TRANSMITTING ...

class FlexProto : public Protocol {
 public:
  using Protocol::Protocol;
  void onConnect(uint32_t now) override {
    line_.clear();
    for (auto &s : slices_) s = Slice();
    seq_ = 1;
    lastPing_ = now;
    cmd("sub slice all");
    cmd("sub tx all");
    cmd("sub radio all");
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    (void)now;
    for (size_t k = 0; k < n; k++) {
      char c = (char)d[k];
      if (c == '\n' || c == '\r') {
        if (!line_.empty()) handle(line_);
        line_.clear();
      } else if (line_.size() < 1024) {
        line_ += c;
      }
    }
  }
  void tick(uint32_t now) override {
    if (now - lastPing_ >= 10000) {
      lastPing_ = now;
      cmd("ping");
    }
  }

 private:
  struct Slice {
    bool inUse = false;
    bool tx = false;
    uint64_t hz = 0;
    std::string mode;
  };
  void cmd(const char *c) {
    char b[64];
    snprintf(b, sizeof(b), "C%u|%s\n", (unsigned)seq_++, c);
    send(b);
  }
  void handle(const std::string &l) {
    if (l[0] == 'V' || l[0] == 'R' || l[0] == 'H') {
      sink_.rigAlive();
      return;
    }
    if (l[0] != 'S') return;
    size_t bar = l.find('|');
    if (bar == std::string::npos) return;
    sink_.rigAlive();
    std::vector<std::string> t = split(l.substr(bar + 1), ' ');
    if (t.empty()) return;
    if (t[0] == "slice" && t.size() >= 2) {
      int i = atoi(t[1].c_str());
      if (i < 0 || i >= 8 || !isdigit((unsigned char)t[1][0])) return;
      Slice &s = slices_[i];
      for (size_t k = 2; k < t.size(); k++) {
        size_t eq = t[k].find('=');
        if (eq == std::string::npos) continue;
        std::string key = t[k].substr(0, eq), v = t[k].substr(eq + 1);
        if (key == "in_use") s.inUse = v == "1";
        else if (key == "tx") s.tx = v == "1";
        else if (key == "RF_frequency") s.hz = (uint64_t)(strtod(v.c_str(), nullptr) * 1e6 + 0.5);
        else if (key == "mode") s.mode = v;
      }
      report();
    } else if (t[0] == "interlock") {
      for (size_t k = 1; k < t.size(); k++) {
        if (t[k].compare(0, 6, "state=") != 0) continue;
        std::string st = t[k].substr(6);
        sink_.rigTx(st == "PTT_REQUESTED" || st == "TRANSMITTING" || st == "UNKEY_REQUESTED");
      }
    }
  }
  void report() {
    int pick = -1;
    if (opt_.channel >= 0 && opt_.channel < 8) {
      pick = opt_.channel;
    } else {
      for (int i = 0; i < 8; i++)
        if (slices_[i].inUse && slices_[i].tx) {
          pick = i;
          break;
        }
    }
    if (pick < 0 || !slices_[pick].inUse || slices_[pick].hz == 0) return;
    sink_.rigFreq(slices_[pick].hz);
    if (!slices_[pick].mode.empty()) sink_.rigMode(slices_[pick].mode);
  }
  std::string line_;
  Slice slices_[8];
  uint32_t seq_ = 1, lastPing_ = 0;
};

// ---------------------------------------------------------------------------
// WebSocket client framing

std::string WsClient::handshake(const std::string &host, uint16_t port, const std::string &path) {
  char p[8];
  snprintf(p, sizeof(p), "%u", (unsigned)port);
  return "GET " + path + " HTTP/1.1\r\nHost: " + host + ":" + p +
         "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
         "Sec-WebSocket-Key: T3BlblhQQTEyNUJicmlkZw==\r\nSec-WebSocket-Version: 13\r\n\r\n";
}

std::string WsClient::frame(uint8_t opcode, const std::string &payload, uint32_t mask) {
  std::string f;
  f += (char)(0x80 | opcode);
  size_t n = payload.size();
  if (n < 126) {
    f += (char)(0x80 | n);
  } else {
    f += (char)(0x80 | 126);
    f += (char)(n >> 8);
    f += (char)(n & 0xFF);
  }
  uint8_t m[4] = {(uint8_t)(mask >> 24), (uint8_t)(mask >> 16), (uint8_t)(mask >> 8), (uint8_t)mask};
  f.append((const char *)m, 4);
  for (size_t k = 0; k < n; k++) f += (char)(payload[k] ^ m[k & 3]);
  return f;
}

std::string WsClient::frameText(const std::string &payload, uint32_t mask) { return frame(1, payload, mask); }

bool WsClient::feed(const uint8_t *d, size_t n, std::vector<std::string> &texts, std::string &out) {
  buf_.append((const char *)d, n);
  if (!upgraded_) {
    size_t e = buf_.find("\r\n\r\n");
    if (e == std::string::npos) return buf_.size() < 4096;
    size_t eol = buf_.find("\r\n");
    if (buf_.substr(0, eol).find(" 101") == std::string::npos) return false;
    upgraded_ = true;
    buf_.erase(0, e + 4);
  }
  while (buf_.size() >= 2) {
    uint8_t b0 = buf_[0], b1 = buf_[1];
    bool fin = b0 & 0x80, masked = b1 & 0x80;
    uint8_t op = b0 & 0x0F;
    uint64_t len = b1 & 0x7F;
    size_t hdr = 2;
    if (len == 126) {
      if (buf_.size() < 4) break;
      len = ((uint8_t)buf_[2] << 8) | (uint8_t)buf_[3];
      hdr = 4;
    } else if (len == 127) {
      if (buf_.size() < 10) break;
      len = 0;
      for (int k = 2; k < 10; k++) len = (len << 8) | (uint8_t)buf_[k];
      hdr = 10;
    }
    if (len > 32768) return false;  // far more than any TCI text message
    size_t mk = hdr;
    if (masked) hdr += 4;
    if (buf_.size() < hdr + len) break;
    std::string p = buf_.substr(hdr, (size_t)len);
    if (masked)
      for (size_t k = 0; k < p.size(); k++) p[k] ^= buf_[mk + (k & 3)];
    buf_.erase(0, hdr + (size_t)len);
    switch (op) {
      case 0x0:  // continuation
        if (msgOp_ == 1) msg_ += p;
        if (fin) {
          if (msgOp_ == 1) texts.push_back(msg_);
          msg_.clear();
          msgOp_ = 0;
        }
        break;
      case 0x1:
        if (fin) {
          texts.push_back(p);
        } else {
          msg_ = p;
          msgOp_ = 1;
        }
        break;
      case 0x2:  // binary (TCI audio/IQ streams): not used
        if (!fin) msgOp_ = 2;
        break;
      case 0x8:
        return false;
      case 0x9:
        out += frame(0xA, p, 0x2468ACE0);
        break;
      default:
        break;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// TCI: text commands "name:arg,arg;" over a WebSocket.
//   vfo:<rx>,<channel>,<Hz>;  trx:<rx>,<true|false>;  tune:<rx>,<bool>;
//   split_enable:<rx>,<bool>;  modulation:<rx>,<mode>;  ready;

class TciProto : public Protocol {
 public:
  TciProto(Sink &s, const Options &o, const std::string &host, uint16_t port)
      : Protocol(s, o), host_(host), port_(port) {}
  void onConnect(uint32_t now) override {
    (void)now;
    ws_.reset();
    trx_ = tune_ = split_ = false;
    vfo_[0] = vfo_[1] = 0;
    lastRx_ = lastPing_ = now;
    send(WsClient::handshake(host_, port_));
  }
  void onData(const uint8_t *d, size_t n, uint32_t now) override {
    lastRx_ = now;
    std::vector<std::string> texts;
    std::string out;
    bool ok = ws_.feed(d, n, texts, out);
    if (!out.empty()) send(out);
    if (!ok) {
      sink_.rigLog("TCI: WebSocket closed or refused, reconnecting");
      sink_.rigReconnect();
      return;
    }
    for (const auto &t : texts)
      for (const auto &m : split(t, ';')) handle(trim(m));
  }

 private:
  void handle(const std::string &m) {
    if (m.empty()) return;
    sink_.rigAlive();
    size_t colon = m.find(':');
    std::string name = m.substr(0, colon);
    for (auto &c : name) c = (char)tolower((unsigned char)c);
    std::vector<std::string> a;
    if (colon != std::string::npos) a = split(m.substr(colon + 1), ',');
    for (auto &x : a) x = trim(x);
    if (a.empty() || atoi(a[0].c_str()) != opt_.channel) return;  // other receiver
    if (name == "vfo" && a.size() >= 3) {
      int ch = atoi(a[1].c_str());
      if (ch == 0 || ch == 1) vfo_[ch] = strtoull(a[2].c_str(), nullptr, 10);
      report();
    } else if (name == "split_enable" && a.size() >= 2) {
      split_ = parseBool(a[1]);
      report();
    } else if (name == "trx" && a.size() >= 2) {
      trx_ = parseBool(a[1]);
      sink_.rigTx(trx_ || tune_);
    } else if (name == "tune" && a.size() >= 2) {
      tune_ = parseBool(a[1]);
      sink_.rigTx(trx_ || tune_);
    } else if (name == "modulation" && a.size() >= 2) {
      std::string mo = a[1];
      for (auto &c : mo) c = (char)toupper((unsigned char)c);
      sink_.rigMode(mo);
    }
  }
  void report() {
    uint64_t f = (split_ && vfo_[1]) ? vfo_[1] : vfo_[0];
    if (f) sink_.rigFreq(f);
  }

 public:
  // TCI servers are quiet while nothing changes: ping every 10 s, and a
  // connection that does not even answer that for 30 s is dead (server gone
  // without closing the socket)
  void tick(uint32_t now) override {
    if (!ws_.upgraded()) return;
    if (now - lastPing_ >= 10000) {
      lastPing_ = now;
      send(WsClient::frame(0x9, "xpa", 0x13579BDF));
    }
    if (now - lastRx_ > 30000) {
      sink_.rigLog("TCI: no answer for 30 s, reconnecting");
      lastRx_ = now;
      sink_.rigReconnect();
    }
  }

 private:
  uint32_t lastRx_ = 0, lastPing_ = 0;
  WsClient ws_;
  std::string host_;
  uint16_t port_;
  bool trx_ = false, tune_ = false, split_ = false;
  uint64_t vfo_[2] = {0, 0};
};

// ---------------------------------------------------------------------------
// N1MM+ RadioInfo (also DXLab Commander, Log4OM, DXLog): one XML document
// per UDP datagram. <Freq> and <TXFreq> are in 10 Hz units.

class N1mmProto : public Protocol {
 public:
  using Protocol::Protocol;
  void onData(const uint8_t *d, size_t n, uint32_t now) override { onDatagram(d, n, now); }
  void onDatagram(const uint8_t *d, size_t n, uint32_t now) override {
    (void)now;
    std::string x((const char *)d, n);
    if (x.find("<RadioInfo") == std::string::npos) return;
    std::string v;
    if (opt_.channel > 0 && tag(x, "RadioNr", v) && atoi(v.c_str()) != opt_.channel) return;
    sink_.rigAlive();
    uint64_t f = 0;
    if (tag(x, "TXFreq", v)) f = strtoull(v.c_str(), nullptr, 10);
    if (!f && tag(x, "Freq", v)) f = strtoull(v.c_str(), nullptr, 10);
    if (f) sink_.rigFreq(f * 10);
    if (tag(x, "IsTransmitting", v)) sink_.rigTx(parseBool(v));
    if (tag(x, "Mode", v) && !v.empty()) sink_.rigMode(v);
  }

 private:
  static bool tag(const std::string &x, const char *name, std::string &v) {
    std::string open = std::string("<") + name + ">", close = std::string("</") + name + ">";
    size_t a = x.find(open);
    if (a == std::string::npos) return false;
    a += open.size();
    size_t b = x.find(close, a);
    if (b == std::string::npos) return false;
    v = trim(x.substr(a, b - a));
    return true;
  }
};

// ---------------------------------------------------------------------------

Protocol *makeProtocol(Dialect d, Sink &s, const Options &o, const std::string &host, uint16_t port) {
  switch (d) {
    case Dialect::Rigctld: return new RigctldProto(s, o);
    case Dialect::Tci: return new TciProto(s, o, host, port);
    case Dialect::Flex: return new FlexProto(s, o);
    case Dialect::N1mm: return new N1mmProto(s, o);
    case Dialect::Kenwood: return new AsciiProto(s, o, false);
    case Dialect::Yaesu: return new AsciiProto(s, o, true);
    case Dialect::Civ: return new CivProto(s, o);
    case Dialect::Ft817: return new Ft817Proto(s, o);
    default: return nullptr;
  }
}

}  // namespace rig
