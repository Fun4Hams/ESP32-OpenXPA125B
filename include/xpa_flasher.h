// SPDX-License-Identifier: GPL-3.0-or-later
// Firmware update of an XPA125B over its CAT port with XMODEM-1K.
//
// The vendor bootloader of the XPA125B receives the update file (.xgf) with
// XMODEM-1K on the same jack as CAT, at 115200 8N1. Its update mode is entered
// either over CAT (OpenXPA125B 0.3.2 and later: UP1 arms and the amp answers
// with a token, the token sent back starts update mode), or by hand: switch
// the amp on with PA and BAND held, then press PA (UPDATE). Either way the
// bootloader erases the application at once and asks for the file with 'C':
// from then on the amp has no firmware until an upload has succeeded.
//
// Flow: the image is uploaded to the bridge once and kept in the unused OTA
// app partition of the ESP32 (it can be larger than the free RAM). start()
// takes the amp's UART from the CAT driver, does the UP1 / UP<token> exchange
// if asked to (and stops with an error, nothing erased, if the amp refuses),
// and waits for the bootloader's
// 'C' (or NAK), then sends 1024 byte blocks with CRC-16 (8 bit checksum if the
// receiver asked with NAK), and EOT at the end. The CAT driver gets the UART
// back when the transfer has ended, failed or was cancelled.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

namespace flasher {

// Image upload, from the web server task. begin() discards the stored image.
bool uploadBegin(String &err);
bool uploadWrite(size_t offset, const uint8_t *data, size_t len, String &err);
bool uploadEnd(const String &name, size_t size, String &err);
void invalidateImage();  // the bridge's own OTA update is about to use the partition

// Start / cancel a transfer to amp (0-based). With enterUpdateMode the bridge
// enters update mode over CAT first (UP1, token); otherwise the user starts the update mode at the amp. Take AppLock.
bool start(int amp, bool enterUpdateMode, String &err);
void cancel();

void loop();           // from loop(), with AppLock held
bool busy();           // waiting for the bootloader or sending
int activeAmp();       // amp being flashed (0-based) or -1
uint32_t version();    // changes whenever the status changes
void statusToJson(JsonObject o);  // take AppLock

}  // namespace flasher
