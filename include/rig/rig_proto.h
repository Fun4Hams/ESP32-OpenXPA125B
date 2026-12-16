// SPDX-License-Identifier: GPL-3.0-or-later
// CAT dialects of radios and SDR software, as plain byte parsers.
//
// A Protocol gets the bytes that arrive from the radio (or the server) with
// onData(), decides what to send in tick() and reports what it learned to a
// Sink: the transmit frequency, the TX state and the mode. It knows nothing
// about sockets or UARTs (that is RigLink's job), so the same code runs on the
// ESP32 and in the host test (tools/rig_test).
//
// Everything a radio reports here is what the amplifier needs: the frequency
// it will transmit on (to pick the band) and whether it transmits.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rig {

enum class Dialect : uint8_t {
  None,
  Rigctld,   // Hamlib rigctld (and SDR++, GQRX, SDRangel, wfview), TCP
  Tci,       // Expert Electronics TCI over WebSocket (ExpertSDR, Thetis, AetherSDR ...)
  Flex,      // FlexRadio SmartSDR TCP API (port 4992)
  N1mm,      // N1MM+/DXLab/Log4OM "RadioInfo" UDP broadcast
  External,  // set over REST/MQTT only
  Kenwood,   // Kenwood/Elecraft ASCII: IF; (TX; would key the radio!)
  Yaesu,     // newer Yaesu ASCII (FT-991, FTDX10, FT-710, FT-891 ...): FA; TX;
  Civ,       // Icom and Xiegu CI-V
  Ft817,     // Yaesu 5 byte binary (FT-817/818/857/897)
};

const char *dialectName(Dialect d);              // "rigctld" ...
Dialect dialectFromName(const std::string &s);   // None if unknown
// Dialects whose reports come in often enough (polled, or a live connection)
// to let the radio key the amplifier
bool dialectCanKey(Dialect d);
// Dialects that can run over a serial port (else TCP/UDP/none only)
bool dialectSerial(Dialect d);
uint16_t dialectDefaultPort(Dialect d);
uint32_t dialectDefaultBaud(Dialect d);

// Ham band index as used by the amplifier (BN): 0 = 160 m ... 10 = 6 m,
// -1 = not in any band the amplifier covers.
int bandOfFreq(uint64_t hz);

class Sink {
 public:
  virtual ~Sink() {}
  virtual void rigSend(const uint8_t *d, size_t n) = 0;
  virtual void rigFreq(uint64_t hz) = 0;  // transmit frequency
  virtual void rigTx(bool on) = 0;
  virtual void rigMode(const std::string &mode) = 0;
  virtual void rigAlive() = 0;            // any valid answer from the radio
  virtual void rigLog(const std::string &msg) = 0;
  virtual void rigReconnect() {}          // drop the connection, connect again later
};

struct Options {
  uint32_t pollMs = 250;
  bool listenOnly = false;  // never send, only parse what passes by
  uint8_t civAddr = 0x94;   // CI-V radio address, 0 = take it from the first frame seen
  uint8_t civCtrl = 0xE0;   // CI-V address of the bridge
  int channel = 0;          // TCI receiver, Flex slice (-1 = TX slice), N1MM RadioNr (0 = any)
};

class Protocol {
 public:
  Protocol(Sink &s, const Options &o) : sink_(s), opt_(o) {}
  virtual ~Protocol() {}
  virtual void onConnect(uint32_t now) { (void)now; }
  virtual void onData(const uint8_t *d, size_t n, uint32_t now) = 0;
  // One UDP datagram (N1MM); the default treats it as a byte stream
  virtual void onDatagram(const uint8_t *d, size_t n, uint32_t now) { onData(d, n, now); }
  virtual void tick(uint32_t now) { (void)now; }

 protected:
  void send(const std::string &s) { sink_.rigSend((const uint8_t *)s.data(), s.size()); }
  void send(const uint8_t *d, size_t n) { sink_.rigSend(d, n); }
  Sink &sink_;
  Options opt_;
};

// Make the protocol object for a dialect (nullptr for None/External).
// host/port are only used by TCI (WebSocket handshake).
Protocol *makeProtocol(Dialect d, Sink &s, const Options &o, const std::string &host = "", uint16_t port = 0);

// ---------------------------------------------------------------------------
// Minimal WebSocket client framing (RFC 6455), for TCI. Server frames are
// unmasked, client frames masked. Exposed for the host test.
class WsClient {
 public:
  // Request to send after the TCP connect
  static std::string handshake(const std::string &host, uint16_t port, const std::string &path = "/");
  // Feed bytes; complete text messages are appended to 'texts'. Control
  // frames are answered through 'out' (pong). Returns false when the server
  // refused the upgrade or closed the connection.
  bool feed(const uint8_t *d, size_t n, std::vector<std::string> &texts, std::string &out);
  static std::string frameText(const std::string &payload, uint32_t mask = 0x12345678);
  static std::string frame(uint8_t opcode, const std::string &payload, uint32_t mask);
  void reset() { upgraded_ = false; buf_.clear(); msg_.clear(); }
  bool upgraded() const { return upgraded_; }

 private:
  bool upgraded_ = false;
  std::string buf_;
  std::string msg_;     // fragmented message being assembled
  uint8_t msgOp_ = 0;
};

}  // namespace rig
