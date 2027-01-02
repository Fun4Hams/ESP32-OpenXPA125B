#pragma once
#include <IPAddress.h>
extern bool brokerUp;
extern int outages;  // an outage ends every open connection
extern String lastConnectIp;
struct WiFiClient {
  bool up = false;
  int opened = 0;
  int connect(IPAddress ip, uint16_t, int) { lastConnectIp = ip.toString(); opened = outages; return up = brokerUp; }
  void stop() { up = false; }
  bool connected() { return up && brokerUp && opened == outages; }
};
