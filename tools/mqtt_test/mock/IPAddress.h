#pragma once
#include <arpa/inet.h>
#include <Arduino.h>
class IPAddress {
  uint32_t a_ = 0;
 public:
  IPAddress() {}
  IPAddress(uint32_t a) : a_(a) {}
  operator uint32_t() const { return a_; }
  bool fromString(const String &s) { in_addr a; if (inet_pton(AF_INET, s.c_str(), &a) != 1) return false; a_ = a.s_addr; return true; }
  String toString() const { in_addr a{a_}; return inet_ntoa(a); }
};
