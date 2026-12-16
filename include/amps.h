// SPDX-License-Identifier: GPL-3.0-or-later
// All CAT ports of this bridge.
#pragma once
#include <vector>
#include "cat/cat_port.h"
#include "config.h"

class Amps {
 public:
  void begin();   // (re)start all ports from settings
  void loop();
  int count() const { return XPA_MAX_AMPS; }
  CatPort &operator[](int i) { return *ports_[i]; }
  // Listeners are called from loop() whenever an amp's state changed
  void addListener(ChangeCallback cb) { listeners_.push_back(cb); }
  // Report a change that does not come from the CAT port (radio link)
  void notify(int i, uint32_t changes) {
    for (auto &l : listeners_) l(i, changes);
  }

 private:
  CatPort *ports_[XPA_MAX_AMPS] = {};
  std::vector<ChangeCallback> listeners_;
};

extern Amps amps;
