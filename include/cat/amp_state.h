// SPDX-License-Identifier: GPL-3.0-or-later
// Cached state of one XPA125B, filled from CAT replies.
// Numbers keep the protocol units (see cat-protocol.md); -1 means unknown.
#pragma once
#include <Arduino.h>

// Bits for change notifications
enum AmpChange : uint32_t {
  CH_ONLINE = 1 << 0,    // online/offline
  CH_INFO = 1 << 1,      // ID, FV
  CH_METERS = 1 << 2,    // AL SI SO PI PO TP CU VO
  CH_STATUS = 1 << 3,    // ST, PT, PE, TX (keying)
  CH_SETTINGS = 1 << 4,  // PS, OP, AT, BM, BN, TO, BL
  CH_TUNE = 1 << 5,      // TU, TR, AM, AP
  CH_DEBUG = 1 << 6,     // RA, RL
  CH_FAN = 1 << 7,       // FP, FR
  CH_RADIO = 1 << 8,     // the radio this amp follows (frequency, TX, band mismatch)
};

struct AmpMeters {
  int32_t alc = -1;      // AL, DAC counts (2730 = no reduction)
  int32_t swrIn = -1;    // SI, x100
  int32_t swrOut = -1;   // SO, x100
  int32_t powerIn = -1;  // PI, 0.1 W
  int32_t powerOut = -1; // PO, 0.1 W
  int32_t temp = -1;     // TP, 0.1 degC
  int32_t current = -1;  // CU, 0.01 A
  int32_t voltage = -1;  // VO, 0.01 V
};

struct AmpState {
  bool online = false;
  uint32_t lastSeenMs = 0;
  uint32_t replies = 0;
  uint32_t timeouts = 0;

  String id;             // ID
  String fwVersion;      // FV

  int8_t power = -1;     // PS 0/1
  int8_t paSetting = -1; // OP 0/1
  int8_t paInLine = -1;  // PE 0/1
  int8_t atu = -1;       // AT 0/1
  int8_t bandMode = -1;  // BM 1 = AUTO, 0 = MANUAL
  int8_t band = -1;      // BN 0..10
  int8_t catTx = -1;     // TX 0/1 (CAT keying state of the amp)
  int8_t ptt = -1;       // PT 0/1 (amp keyed by PTT or CAT)
  int16_t txTimeout = -1;// TO seconds
  int32_t flags = -1;    // ST bit mask
  int8_t backlight = -1; // BL 0/1 (LCD backlight)

  int32_t fanDuty = -1;    // FP, 0.1 % (0..1000)
  int32_t fanCcr = -1;     // FP, raw compare value (0..5000)
  int32_t fanRpm = -1;     // FR, RPM (2 pulses per revolution)
  int32_t fanPulses = -1;  // FR, tacho pulses per second x10

  int8_t tuneState = -1;   // TU 0 none, 1 ok, 2 running, 3 failed, 4 aborted,
                           // 5 no carrier (OpenXPA125B 0.3.4)
  int32_t tuneMetric = -1; // TR
  int32_t tuneWord = -1;   // TR, stored ATU word (hex)

  // AM (OpenXPA125B 0.3.3): stored ATU match of atuBand. Only valid for the
  // band in use while atuBand == band.
  int8_t atuBand = -1;     // -1 = not read yet
  int8_t atuStored = -1;   // 0 = no match stored, 1 = stored
  int16_t atuType = -1;    // 0 = capacitors on the amp side, 1 = antenna side
  int16_t atuL = -1;       // inductor relays, 0..255
  int16_t atuC = -1;       // capacitor relays, 0..255 (about 10 pF per step)

  // AP (OpenXPA125B 1.1.0): live tuner setting of liveBand, in use instead of
  // the stored match but never stored. Same rule for the band as above.
  int8_t liveBand = -1;    // -1 = not read yet, or firmware without AP
  int8_t liveActive = -1;  // 0 = the stored match is in use, 1 = live setting
  int16_t liveType = -1, liveL = -1, liveC = -1;

  AmpMeters meters;
  int32_t raw[12];         // RA
  bool rawValid = false;
  int32_t relayWord = -1;  // RL

  void clearValues() {
    String keepId = id, keepFv = fwVersion;
    uint32_t r = replies, t = timeouts;
    *this = AmpState();
    id = keepId; fwVersion = keepFv; replies = r; timeouts = t;
  }
};

const char *bandName(int band);  // "160m", ... "6m", or "?"
