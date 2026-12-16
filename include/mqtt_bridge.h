// SPDX-License-Identifier: GPL-3.0-or-later
// MQTT bridge. Topics (base = <mqtt.baseTopic>/<hostname>):
//   base/status                 online/offline (retained, last will)
//   base/ampN/availability      online/offline: amplifier answers on CAT (retained)
//   base/ampN/state             full state as JSON (retained)
//   base/ampN/set               JSON like the REST set request, e.g. {"pa":true}
//   base/ampN/set/<field>       one field as text: pa ON, band 20m, bandMode AUTO, backlight OFF ...
//   base/ampN/tx                ON = TX1 (held by the bridge until OFF), OFF = TX0
//   base/ampN/cat               raw CAT command, answer on base/ampN/cat/reply
//   base/ampN/result            results of set commands (JSON)
//   base/rigN/state             radio link N: frequency, band, TX, status (JSON, retained)
//   base/rigN/set               radio of type "external": {"freq":14074000,"tx":false} or a frequency
// Optional Home Assistant discovery under <haPrefix>/...
#pragma once
#include <Arduino.h>

namespace mqtt {
void begin();
void loop();
void reconfigure();     // settings changed: reconnect (safe from any task)
String statusText();
String baseTopic();
}  // namespace mqtt
