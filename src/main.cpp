// SPDX-License-Identifier: GPL-3.0-or-later
// ESP32-OpenXPA125B: makes the OpenXPA125B CAT protocol usable over IP.
// Settings, network, one CAT driver per serial port, radio links the amps
// follow (band, PTT), REST/WebSocket API, MQTT.
#include <Arduino.h>
#include <LittleFS.h>
#include "amps.h"
#include "config.h"
#include "console.h"
#include "net_manager.h"
#include "settings.h"
#include "app_lock.h"
#include "mqtt_bridge.h"
#include "web_api.h"
#include "rigs.h"
#include "xpa_flasher.h"

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\nOpenXPA125B bridge %s (%s, %d amplifier ports)\n", FW_VERSION, XPA_BOARD_NAME, XPA_MAX_AMPS);

  if (!LittleFS.begin(true)) Serial.println("[fs] LittleFS mount failed");
  settings.load();

  {
    AppLock l;
    amps.begin();
  }
  rigs.begin();
  net.begin();
  webapi::begin();
  mqtt::begin();
  Serial.println("Type 'help' for console commands.");
}

void loop() {
  {
    AppLock l;
    amps.loop();
    rigs.loop();
    flasher::loop();
  }
  net.loop();
  webapi::loop();
  mqtt::loop();
  consoleLoop();
  delay(1);
}
