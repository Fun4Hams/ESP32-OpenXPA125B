// SPDX-License-Identifier: GPL-3.0-or-later
// Network bring-up: Ethernet (where present), WiFi station, and a setup
// access point when nothing else is connected.
#pragma once
#include <Arduino.h>
#include <IPAddress.h>

class NetManager {
 public:
  void begin();
  void loop();

  bool connected() const { return ethUp_ || staUp_; }
  bool ethUp() const { return ethUp_; }
  bool staUp() const { return staUp_; }
  bool apActive() const { return apActive_; }
  IPAddress ip() const;
  String statusText() const;
  String apSsid() const { return apSsid_; }

 private:
  void startSta();
  void startAp();
  void stopAp();
  void startMdns();

  volatile bool ethUp_ = false;
  volatile bool ethLink_ = false;
  volatile bool staUp_ = false;
  bool staStarted_ = false;
  bool apActive_ = false;
  bool mdnsStarted_ = false;
  uint32_t bootMs_ = 0;
  uint32_t connectedSince_ = 0;
  uint32_t lostSince_ = 0;       // start of the current outage (0 = connected)
  uint32_t lastStaRetryMs_ = 0;  // last time the WiFi station was restarted
  volatile uint8_t staReason_ = 0;
  uint8_t staRetryPhase_ = 0;     // 1 = disconnected for a retry, begin() pending  // last WiFi disconnect reason
  String apSsid_;
};

extern NetManager net;
