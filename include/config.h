// SPDX-License-Identifier: GPL-3.0-or-later
// Compile-time configuration. Board specific values come from platformio.ini.
#pragma once

#ifndef FW_VERSION
#define FW_VERSION "0.0.0"
#endif
#ifndef XPA_BOARD_NAME
#define XPA_BOARD_NAME "ESP32"
#endif
#ifndef XPA_HAS_ETH
#define XPA_HAS_ETH 0
#endif
#ifndef XPA_MAX_AMPS
#define XPA_MAX_AMPS 2
#endif

// Radio links (radios and SDR software the amps follow), one per amp by default
#ifndef XPA_MAX_RIGS
#define XPA_MAX_RIGS XPA_MAX_AMPS
#endif
#define RIG_RECONNECT_MS 5000        // TCP reconnect / serial reopen interval
#define RIG_BAND_SETTLE_MS 300       // frequency must stay in a band this long before BN is sent
#define RIG_PUSH_STALE_MS 900000     // N1MM UDP / external input: offline after 15 min without data

// CAT line settings (OpenXPA125B: 115200 8N1, see cat-protocol.md)
#define CAT_BAUD 115200
#define CAT_REPLY_TIMEOUT_MS 150   // time allowed for one reply
#define CAT_MAX_LINE 96            // longest reply we accept (the amp's reply buffer; RA has 62)
#define CAT_OFFLINE_AFTER 3        // missed replies in a row before an amp counts as offline
#define CAT_QUEUE_LEN 24           // pending commands per port

// Polling
#define POLL_FAST_MS_DEFAULT 250   // meters, flags, PTT (MT, ST, PT, PE)
#define POLL_SLOW_MS 2000          // settings (OP, AT, BM, BN, TO, BL, TX, TU, TR, AM, AP)
#define POLL_FAN_MS 1000           // fan PWM and tacho (FP, FR; the amp updates FR once a second)
#define POLL_OFFLINE_MS 2000       // probe interval while an amp is offline

// Network keying: TX1 keys, TX0 releases. After TX1 the bridge repeats TX1
// 2 s before the amplifier's timeout (TO) until TX0 (see CatPort::txHold),
// unless the amp's txKeepAlive setting is off.

// Network
#define WIFI_CONNECT_TIMEOUT_MS 20000  // then the setup AP is started
#define SETUP_AP_PASSWORD "openxpa125b"
#define DEFAULT_HOSTNAME "openxpa"
#define DEFAULT_ADMIN_USER "admin"
#define DEFAULT_ADMIN_PASS "admin"

#define CONFIG_FILE "/config.json"

// Olimex ESP32-POE Ethernet (LAN8720)
#if XPA_HAS_ETH
#define ETH_PHY_ADDR_CFG 0
#define ETH_PHY_POWER_PIN 12
#define ETH_MDC_PIN 23
#define ETH_MDIO_PIN 18
#endif

// Serial pins, -1 = not present on this target
#ifndef XPA_AMP1_RX
#define XPA_AMP1_RX -1
#define XPA_AMP1_TX -1
#endif
#ifndef XPA_AMP2_RX
#define XPA_AMP2_RX -1
#define XPA_AMP2_TX -1
#endif
#ifndef XPA_AMP3_RX
#define XPA_AMP3_RX -1
#define XPA_AMP3_TX -1
#endif

// UART used for each amplifier. ESP32 and ESP32-S3 have UART0..2.
// UART0 is only free when the log goes to native USB (ESP32-S3).
#ifndef XPA_AMP1_UART
#define XPA_AMP1_UART 1
#endif
#ifndef XPA_AMP2_UART
#define XPA_AMP2_UART 2
#endif
#ifndef XPA_AMP3_UART
#define XPA_AMP3_UART 0
#endif
