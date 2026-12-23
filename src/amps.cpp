// SPDX-License-Identifier: GPL-3.0-or-later
#include "amps.h"
#include "settings.h"

Amps amps;

void Amps::begin() {
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    if (!ports_[i]) {
      ports_[i] = new CatPort(i);
      ports_[i]->onChange([this](uint8_t amp, uint32_t ch) {
        for (auto &l : listeners_) l(amp, ch);
      });
    }
    const AmpConfig &c = settings.amps[i];
    ports_[i]->end();
    ports_[i]->setTxKeepAlive(c.txKeepAlive);
    if (c.enabled) ports_[i]->begin(c.uart, c.rxPin, c.txPin, c.pollMs);
    // enabled, name or pins may have changed: let the web page and MQTT republish
    for (auto &l : listeners_) l(i, 0xFFFFFFFF);
  }
}

void Amps::loop() {
  for (int i = 0; i < XPA_MAX_AMPS; i++)
    if (ports_[i]) ports_[i]->loop();
}
