#pragma once
#include <WiFiClient.h>
extern int subscribeCalls, failSubscribes, mqttLogins;
class PubSubClient {
  WiFiClient &c_; bool in_ = false;
 public:
  explicit PubSubClient(WiFiClient &c) : c_(c) {}
  bool connected() { return in_ = in_ && c_.connected(); }
  void setServer(IPAddress, uint16_t) {}
  void setBufferSize(int) {} void setKeepAlive(int) {} void setSocketTimeout(int) {}
  template <class F> void setCallback(F) {}
  bool connect(const char *, const char *, int, bool, const char *) { mqttLogins++; return in_ = c_.connected(); }
  bool connect(const char *i, const char *, const char *, const char *t, int q, bool r, const char *m) { return connect(i, t, q, r, m); }
  void disconnect() { in_ = false; c_.stop(); }
  bool publish(const char *, const char *, bool) { return connected(); }
  bool subscribe(const char *) { subscribeCalls++; if (failSubscribes) { failSubscribes--; return false; } return connected(); }
  bool loop() { return connected(); }
  int state() { return -2; }
};
