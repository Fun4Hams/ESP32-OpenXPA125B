// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/tuner_test: the bits of Arduino used by the CAT driver and amp_json.cpp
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

class String : public std::string {
 public:
  String() {}
  String(const char *s) : std::string(s ? s : "") {}
  String(const std::string &s) : std::string(s) {}
  String(int v) : std::string(std::to_string(v)) {}
  String(unsigned v) : std::string(std::to_string(v)) {}
  String(long v) : std::string(std::to_string(v)) {}
  String(unsigned long v) : std::string(std::to_string(v)) {}
  String(double v, int digits) {
    char b[32];
    snprintf(b, sizeof(b), "%.*f", digits, v);
    assign(b);
  }
  bool isEmpty() const { return empty(); }
  bool startsWith(const char *p) const { return rfind(p, 0) == 0; }
  bool endsWith(const char *p) const {
    size_t n = strlen(p);
    return size() >= n && compare(size() - n, n, p) == 0;
  }
  int indexOf(char c, int from = 0) const {
    size_t p = find(c, from < 0 ? 0 : from);
    return p == npos ? -1 : (int)p;
  }
  String substring(size_t a) const { return a >= size() ? String() : String(substr(a)); }
  String substring(size_t a, size_t b) const {
    b = min(b, size());
    return a >= b ? String() : String(substr(a, b - a));
  }
  long toInt() const { return atol(c_str()); }
  void remove(size_t i) { erase(i); }
  void trim() {
    while (!empty() && isspace((unsigned char)back())) pop_back();
    while (!empty() && isspace((unsigned char)front())) erase(0, 1);
  }
  void toUpperCase() { for (char &c : *this) c = toupper(c); }
  void toLowerCase() { for (char &c : *this) c = tolower(c); }
  void replace(const char *a, const char *b) {
    for (size_t p = 0; (p = find(a, p)) != npos; p += strlen(b)) std::string::replace(p, strlen(a), b);
  }
};
inline String operator+(const String &a, const String &b) { return String(std::string(a) + std::string(b)); }
inline String operator+(const String &a, const char *b) { return String(std::string(a) + b); }
inline String operator+(const char *a, const String &b) { return String(a + std::string(b)); }

inline uint32_t millis() {
  static auto t0 = std::chrono::steady_clock::now();
  return 100000 + (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0).count();
}
inline bool isAlpha(int c) { return isalpha(c); }
inline bool isDigit(int c) { return isdigit(c); }
template <typename T, typename A, typename B>
T constrain(T v, A lo, B hi) { return v < (T)lo ? (T)lo : v > (T)hi ? (T)hi : v; }
#define SERIAL_8N1 0

struct SerialLog {
  template <typename... A> void printf(const char *f, A... a) { ::printf(f, a...); }
  void flush() { fflush(stdout); }
};
extern SerialLog Serial;

class HardwareSerial {
 public:
  int fd = -1;
  int peeked = -1;
  void setRxBufferSize(size_t) {}
  void setTxBufferSize(size_t) {}
  void begin(uint32_t, int, int, int) {}
  void end() {}
  uint32_t baudRate() { return 115200; }
  int available();
  int read();
  size_t print(const String &s);
};
extern HardwareSerial Serial1, Serial2;
#define SOC_UART_NUM 3
