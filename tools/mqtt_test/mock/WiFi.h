#pragma once
#include <WiFiClient.h>
#include <cerrno>
struct WiFiMock {
  void macAddress(uint8_t *m) { memset(m, 1, 6); }
  IPAddress dnsIP() { IPAddress i; i.fromString("10.0.0.1"); return i; }
};
extern WiFiMock WiFi;
