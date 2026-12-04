// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/flasher_test.
// Host mock of the bits of Arduino used by xpa_flasher.cpp
#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <string>
#include <algorithm>
#include <chrono>
#include <thread>
using std::min; using std::max;
class String : public std::string {
 public:
  String() {}
  String(const char *s) : std::string(s) {}
  String(const std::string &s) : std::string(s) {}
  String(int v) : std::string(std::to_string(v)) {}
  String(unsigned v) : std::string(std::to_string(v)) {}
  String(long v) : std::string(std::to_string(v)) {}
  String(unsigned long v) : std::string(std::to_string(v)) {}
  bool isEmpty() const { return empty(); }
  bool startsWith(const char *p) const { return rfind(p, 0) == 0; }
  String substring(size_t a, size_t b) const { return String(substr(a, b - a)); }
};
inline String operator+(const String &a, const String &b) { return String(std::string(a) + std::string(b)); }
inline String operator+(const String &a, const char *b) { return String(std::string(a) + b); }
inline String operator+(const char *a, const String &b) { return String(a + std::string(b)); }
inline uint32_t millis() {
  static auto t0 = std::chrono::steady_clock::now();
  return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
inline bool isAlpha(int c) { return isalpha(c); }
inline bool isDigit(int c) { return isdigit(c); }
struct SerialLog { template <typename... A> void printf(const char *f, A... a) { ::printf(f, a...); fflush(stdout); }
  void println(const char *s) { ::puts(s); } };
extern SerialLog Serial;
class HardwareSerial {
 public:
  int fd = -1;
  int peeked = -1;
  int available();
  int read();
  size_t write(uint8_t b) { return write(&b, 1); }
  size_t write(const uint8_t *b, size_t n);
  void flush() {}
};
