// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/mqtt_test: the bits of Arduino used by mqtt_bridge.cpp
#pragma once
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
using std::max;
using std::min;
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define SERIAL_8N1 0
#define SOC_UART_NUM 3

class String : public std::string {
 public:
  String() {}
  String(const char *s) : std::string(s) {}
  String(const std::string &s) : std::string(s) {}
  bool isEmpty() const { return empty(); }
  bool endsWith(const char *p) const {
    size_t n = strlen(p);
    return size() >= n && compare(size() - n, n, p) == 0;
  }
  int indexOf(char c, size_t from = 0) const {
    size_t p = find(c, from);
    return p == npos ? -1 : (int)p;
  }
  String substring(size_t a) const { return a >= size() ? String() : String(substr(a)); }
  String substring(size_t a, size_t b) const { return a >= size() || b <= a ? String() : String(substr(a, b - a)); }
  String(int v) : std::string(std::to_string(v)) {}
  String(unsigned v) : std::string(std::to_string(v)) {}
  String(double v, int d) { char b[40]; snprintf(b, sizeof(b), "%.*f", d, v); assign(b); }
  bool concat(const char *p, size_t n) { append(p, n); return true; }
  size_t write(uint8_t c) { push_back((char)c); return 1; }
  size_t write(const uint8_t *p, size_t n) { append((const char *)p, n); return n; }
  void trim() {
    while (!empty() && isspace((unsigned char)back())) pop_back();
    while (!empty() && isspace((unsigned char)front())) erase(0, 1);
  }
  bool startsWith(const String &p) const { return compare(0, p.size(), p) == 0; }
  void replace(const char *a, const char *b) {
    for (size_t i = 0; (i = find(a, i)) != npos; i += strlen(b)) std::string::replace(i, strlen(a), b);
  }
  friend String operator+(const String &a, const String &b) { return String((const std::string &)a + (const std::string &)b); }
  friend String operator+(const String &a, const char *b) { return String((const std::string &)a + b); }
  friend String operator+(const char *a, const String &b) { return String(a + (const std::string &)b); }
  long toInt() const { return strtol(c_str(), nullptr, 10); }
};

typedef uint8_t byte;
extern uint32_t fakeMs;  // simulated time
inline uint32_t millis() { return fakeMs; }
inline void delay(uint32_t ms) { fakeMs += ms; }
inline bool isAlpha(int c) { return isalpha(c); }
inline bool isDigit(int c) { return isdigit(c); }

// Log output (UARTn = -1) or a pseudo terminal with the emulator behind it
class HardwareSerial {
 public:
  int fd = -1;
  void println(const String &s) { puts(s.c_str()); }
  template <typename... A>
  void printf(const char *f, A... a) { ::printf(f, a...); fflush(stdout); }
  void flush() {}
  void setRxBufferSize(int) {}
  void setTxBufferSize(int) {}
  void begin(int, int, int, int) {}
  void end() {}
  int baudRate() { return 115200; }
};
extern HardwareSerial Serial, Serial1, Serial2;
