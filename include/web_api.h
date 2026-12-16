// SPDX-License-Identifier: GPL-3.0-or-later
// HTTP server: REST API under /api, WebSocket at /ws, static files from
// LittleFS. All requests need the login (HTTP basic auth).
#pragma once
#include <Arduino.h>

namespace webapi {
// Restart amplifier ports and radio links from the settings (any task)
void reinitPorts();
void begin();
void loop();                 // call from loop(): pushes state changes to WebSocket clients
bool rebootPending();
}  // namespace webapi
