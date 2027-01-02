// SPDX-License-Identifier: GPL-3.0-or-later
// Host name lookup that does not block and runs in the lwIP task.
//
// WiFi.hostByName() (arduino-esp32 2.0.x) calls lwIP's dns_gethostbyname()
// from the calling task without any lock. That can corrupt lwIP's timer list.
// If the DNS timer gets lost, an unanswered query is never repeated and never
// expires, and every later lookup of the same name waits for it: the name
// cannot be resolved any more until a reboot.
#pragma once
#include <Arduino.h>
#include <IPAddress.h>
#include <atomic>

class DnsLookup {  // objects must live forever (lwIP may answer late)
 public:
  enum State : uint8_t { Idle, Busy, Done, Failed };

  void start(const String &host);
  State poll();  // Busy until an answer, an error or the timeout
  IPAddress ip() const { return IPAddress(ip_.load()); }

  // start() and wait for the result. Not for the main loop.
  bool resolve(const String &host, IPAddress &out);

 private:
  struct Request;
  static void run(void *arg);
  static void found(const char *name, const struct ip_addr *addr, void *arg);
  void finish(uint32_t gen, uint32_t ip);

  std::atomic<uint32_t> gen_{0};  // answers to older requests are ignored
  std::atomic<uint32_t> ip_{0};
  std::atomic<State> state_{Idle};
  uint32_t startMs_ = 0;
};
