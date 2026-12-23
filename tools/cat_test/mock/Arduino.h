// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/cat_test: the bits of Arduino used by cat_port.cpp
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
  long toInt() const { return strtol(c_str(), nullptr, 10); }
};

inline uint32_t millis() {
  static auto t0 = std::chrono::steady_clock::now();
  return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
inline bool isAlpha(int c) { return isalpha(c); }
inline bool isDigit(int c) { return isdigit(c); }

// Log output (UARTn = -1) or a pseudo terminal with the emulator behind it
class HardwareSerial {
 public:
  int fd = -1;
  int available();
  int read();
  void print(const String &s);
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
