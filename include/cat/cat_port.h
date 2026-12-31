// SPDX-License-Identifier: GPL-3.0-or-later
// CAT driver for one XPA125B on one UART.
//
// The amplifier is a pure slave: every command gets exactly one reply and it
// never sends anything by itself. The driver sends one command at a time,
// waits for its reply (or a timeout), updates the cached AmpState and calls
// the command's callback. User commands always go before polling.
#pragma once
#include <Arduino.h>
#include <HardwareSerial.h>
#include <deque>
#include <functional>
#include "amp_state.h"
#include "config.h"

enum class CatStatus : uint8_t {
  Ok,          // reply received (value in reply)
  Error,       // amp answered ?; E1; E2; E3;  (reply holds the error)
  Timeout,     // no reply in time
  QueueFull,   // too many pending commands
  Disabled,    // port not running
  Rejected,    // refused by the bridge (e.g. network TX not allowed)
};

const char *catStatusName(CatStatus s);

// The core's UART object for UART n (nullptr if n is not available, e.g.
// UART0 while it is the console) and a check of UART and pins.
HardwareSerial *uartObject(int n);
bool uartPinsValid(int uart, int rxPin, int txPin);
const char *catErrorText(const String &reply);  // "?;" -> "syntax error" ...

struct CatResult {
  CatStatus status;
  String command;  // as sent, with ';'
  String reply;    // full reply line with ';', empty on timeout
  String value;    // reply without the two letter prefix and ';'
};

using CatCallback = std::function<void(const CatResult &)>;
using ChangeCallback = std::function<void(uint8_t amp, uint32_t changes)>;

// Who sends a TX1. The bridge itself keys for a followed radio (PTT follow);
// everything else (REST, WebSocket, MQTT, console) is Network.
enum class TxSource : uint8_t { Network, Radio, Rekey /* internal: repeated TX1 */ };

class CatPort {
 public:
  CatPort(uint8_t index) : index_(index) {}

  // Start on the given UART and pins. Returns false if the pins are invalid.
  bool begin(int uart, int rxPin, int txPin, uint16_t pollMs);
  void end();
  void loop();

  bool running() const { return serial_ != nullptr; }
  uint8_t index() const { return index_; }
  const AmpState &state() const { return state_; }

  // Queue a raw command like "OP1" or "MT;" (';' is added if missing).
  // Returns false if it could not be queued; the callback is then still
  // called with QueueFull/Disabled.
  bool send(const String &cmd, CatCallback cb = nullptr, bool urgent = false,
            TxSource src = TxSource::Network);

  // TX hold: after a TX1 from the network the bridge repeats TX1 shortly
  // before the amp's timeout (TO) runs out, until a TX0 is sent (from any
  // interface), the amp goes offline or PS0 switches it off.
  bool txHold() const { return holdNet_ || holdRadio_; }

  // Off: a TX1 from the network is sent once and not repeated. The sender has
  // to repeat it, otherwise the amp's own timeout releases it (watchdog for
  // the sending application). Keying for a followed radio is always held: the
  // bridge is the sender there.
  void setTxKeepAlive(bool on);

  void onChange(ChangeCallback cb) { changeCb_ = cb; }

  // Hand the UART to someone else (the XMODEM firmware flasher): pending
  // commands fail, polling stops and the amp counts as offline. While
  // paused, loop() does not touch the UART. resume() starts polling again.
  void pause();
  void resume();
  bool paused() const { return paused_; }
  HardwareSerial *uart() { return serial_; }

 private:
  struct Pending {
    String cmd;
    CatCallback cb;
    bool poll;
    bool urgent;
  };

  void startNext();
  void handleTxHold();
  void handleLine(const String &line);
  void finish(CatStatus st, const String &reply);
  void parseReply(const String &cmd, const String &reply, bool fromPoll);
  void schedulePolls();
  void notify(uint32_t changes);
  void flushChanges();
  void setOnline(bool on);

  uint8_t index_;
  HardwareSerial *serial_ = nullptr;
  uint16_t pollMs_ = POLL_FAST_MS_DEFAULT;

  std::deque<Pending> queue_;   // user commands
  std::deque<Pending> pollQ_;   // poll commands
  bool busy_ = false;
  Pending current_;
  uint32_t sentAt_ = 0;
  String rxLine_;
  uint8_t missed_ = 0;

  uint32_t lastFast_ = 0, lastSlow_ = 0, lastFan_ = 0, lastProbe_ = 0;
  bool needInfo_ = true;
  bool paused_ = false;
  // Commands the amp answered with "?;" (older OpenXPA125B firmware):
  // not polled again until it comes back online.
  uint8_t unsupported_ = 0;

  bool txKeepAlive_ = true;
  bool holdNet_ = false;    // TX1 from the network, repeated by the bridge
  bool holdRadio_ = false;  // TX1 for the followed radio
  uint32_t lastTx1_ = 0;

  AmpState state_;
  uint32_t pendingChanges_ = 0;
  ChangeCallback changeCb_;
};
