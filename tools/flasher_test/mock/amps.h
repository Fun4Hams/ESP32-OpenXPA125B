// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/flasher_test.
#pragma once
#include <Arduino.h>
struct CatPort {
  HardwareSerial *s; bool p = false;
  bool running() const { return true; }
  void pause() { p = true; printf("[mock] cat paused\n"); }
  void resume() { p = false; printf("[mock] cat resumed\n"); }
  bool paused() const { return p; }
  HardwareSerial *uart() { return s; }
};
struct Amps { CatPort port; int count() const { return 1; } CatPort &operator[](int) { return port; } };
extern Amps amps;
