// SPDX-License-Identifier: GPL-3.0-or-later
// Radio links: the bridge reads the frequency and TX state of radios and SDR
// programs (Hamlib rigctld, TCI, FlexRadio, N1MM UDP, Kenwood/Yaesu/CI-V/FT-817
// CAT over a UART or TCP) and lets each amplifier follow one of them:
//   * band follow: BN is sent when the radio is on another band (never while
//     the amp or the radio transmits, and only after the frequency settled)
//   * PTT follow (optional): TX1/TX0 when the radio transmits, only when the
//     amp is on the radio's band
//   * band mismatch: reported in the amp's state
//
// The links run in their own FreeRTOS task (TCP connects and DNS block), the
// follow logic runs in loop() with the AppLock held.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFiClient.h>
#include <WiFiUdp.h>
#include <functional>
#include <mutex>
#include <vector>
#include "dns_lookup.h"
#include "config.h"
#include "rig/rig_proto.h"
#include "settings.h"

struct RigState {
  bool active = false;     // configured (type is not none)
  bool connected = false;  // TCP connected, UART open or UDP listening
  bool online = false;     // the radio reported recently
  uint64_t freq = 0;       // transmit frequency in Hz, 0 = unknown
  int8_t band = -1;        // band index of freq (BN), -1 = outside the amp's bands
  int8_t tx = -1;          // 1 = transmitting, 0 = receiving, -1 = unknown
  String mode;
  String status;           // last message (connect errors, unsupported commands ...)
  uint32_t lastDataMs = 0;
  uint32_t bandSinceMs = 0;  // when band last changed
  uint32_t updates = 0;
};

class RigLink : public rig::Sink {
 public:
  explicit RigLink(uint8_t index) : index_(index) {}
  // Called from the rig task only
  void configure(const RigConfig &c, const String &conflict);
  void loop();
  void stop();

  // Thread safe
  RigState state();
  uint32_t version() const { return version_; }
  rig::Dialect dialect() const { return dialect_; }
  // Frequency/TX from the API (type external). tx < 0 leaves it unchanged.
  bool setExternal(uint64_t hz, int tx, String &err);

  // rig::Sink
  void rigSend(const uint8_t *d, size_t n) override;
  void rigFreq(uint64_t hz) override;
  void rigTx(bool on) override;
  void rigMode(const std::string &mode) override;
  void rigAlive() override;
  void rigLog(const std::string &msg) override;
  void rigReconnect() override;

 private:
  void setConnected(bool c);
  void setStatus(const String &s, bool log = true);
  void loopTcp(uint32_t now);
  void loopSerial(uint32_t now);
  void loopUdp(uint32_t now);
  uint32_t staleMs() const;

  uint8_t index_;
  RigConfig cfg_;
  rig::Dialect dialect_ = rig::Dialect::None;
  bool serial_ = false;
  rig::Protocol *proto_ = nullptr;
  WiFiClient tcp_;
  DnsLookup dns_;
  WiFiUDP udp_;
  bool udpOpen_ = false;
  HardwareSerial *uart_ = nullptr;
  bool tcpWasConnected_ = false;
  uint32_t lastTry_ = 0;
  String conflict_;

  std::mutex mu_;
  RigState st_;
  volatile uint32_t version_ = 0;
};

class Rigs {
 public:
  void begin();          // start the rig task (after settings are loaded)
  void reconfigure();    // settings changed (any task)
  // Stop all links and wait until they are stopped (before amps.begin(), so
  // a UART never has two users); resume() applies the settings again.
  // Call without the AppLock held.
  void suspend();
  void resume();
  void loop();           // follow logic, from loop() with the AppLock held
  int count() const { return XPA_MAX_RIGS; }
  RigLink &operator[](int i) { return *links_[i]; }

  // JSON views (AppLock held)
  void rigToJson(int r, JsonObject o);
  void ampRadioToJson(int amp, JsonObject o);  // "radio" object of an amp's state
  bool bandMismatch(int amp) const { return mismatch_[amp]; }

  // Called on every change of a link's state (from loop())
  void addListener(std::function<void(int rig)> cb) { listeners_.push_back(cb); }

  void rigTask();

 private:
  void followAmp(int i, uint32_t now);
  RigLink *links_[XPA_MAX_RIGS] = {};
  volatile bool reconfig_ = true;
  volatile bool suspendReq_ = false;
  volatile bool suspended_ = false;
  uint32_t seen_[XPA_MAX_RIGS] = {};
  RigState cache_[XPA_MAX_RIGS];  // copies for the follow logic and JSON

  bool mismatch_[XPA_MAX_AMPS] = {};
  bool keyed_[XPA_MAX_AMPS] = {};     // amp keyed by its radio (TX1 sent)
  int32_t lastTrip_[XPA_MAX_AMPS] = {};
  bool bandBusy_[XPA_MAX_AMPS] = {};
  uint8_t bandFails_[XPA_MAX_AMPS] = {};
  uint32_t lastBandCmd_[XPA_MAX_AMPS] = {};
  String follow_[XPA_MAX_AMPS];       // last follow action, for the web page
  uint32_t lastFollow_ = 0;
  std::vector<std::function<void(int)>> listeners_;
};

extern Rigs rigs;

// Parse a frequency: Hz, or kHz / MHz for small numbers ("14.074" -> 14074000)
uint64_t parseFreq(const String &s);
