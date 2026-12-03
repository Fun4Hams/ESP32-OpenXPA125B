// SPDX-License-Identifier: GPL-3.0-or-later
#include "net_manager.h"
#include <ESPmDNS.h>
#include <WiFi.h>
#include "config.h"
#include "settings.h"
#if XPA_HAS_ETH
#include <ETH.h>
#endif

NetManager net;

static bool parseIp(const String &s, IPAddress &out) { return !s.isEmpty() && out.fromString(s); }

static bool staticConfig(IPAddress &ip, IPAddress &gw, IPAddress &mask, IPAddress &dns) {
  if (settings.dhcp) return false;
  if (!parseIp(settings.ip, ip) || !parseIp(settings.netmask, mask)) {
    Serial.println("[net] static IP incomplete, using DHCP");
    return false;
  }
  if (!parseIp(settings.gateway, gw)) gw = IPAddress(0, 0, 0, 0);
  if (!parseIp(settings.dns, dns)) dns = gw;
  return true;
}

void NetManager::begin() {
  bootMs_ = millis();
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "OpenXPA-%02X%02X", mac[4], mac[5]);
  apSsid_ = buf;

  WiFi.onEvent([this](WiFiEvent_t ev, WiFiEventInfo_t info) {
    switch (ev) {
#if XPA_HAS_ETH
      case ARDUINO_EVENT_ETH_START:
        ETH.setHostname(settings.hostname.c_str());
        break;
      case ARDUINO_EVENT_ETH_CONNECTED:
        ethLink_ = true;
        break;
      case ARDUINO_EVENT_ETH_GOT_IP:
        ethUp_ = true;
        break;
      case ARDUINO_EVENT_ETH_DISCONNECTED:
      case ARDUINO_EVENT_ETH_STOP:
        ethLink_ = false;
        ethUp_ = false;
        break;
#endif
      case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        staUp_ = true;
        break;
      case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        staReason_ = info.wifi_sta_disconnected.reason;
        staUp_ = false;
        break;
      case ARDUINO_EVENT_WIFI_STA_LOST_IP:
        staUp_ = false;
        break;
      default:
        break;
    }
  });

  WiFi.persistent(false);
  WiFi.setHostname(settings.hostname.c_str());
  WiFi.mode(WIFI_STA);

#if XPA_HAS_ETH
  if (settings.ethEnabled) {
    Serial.println("[net] starting Ethernet (LAN8720)");
    ETH.begin(ETH_PHY_ADDR_CFG, ETH_PHY_POWER_PIN, ETH_MDC_PIN, ETH_MDIO_PIN, ETH_PHY_LAN8720,
              ETH_CLOCK_GPIO17_OUT);
    IPAddress ip, gw, mask, dns;
    if (staticConfig(ip, gw, mask, dns)) ETH.config(ip, gw, mask, dns);
  } else
#endif
  {
    startSta();
  }
}

void NetManager::startSta() {
  if (staStarted_ || settings.wifiSsid.isEmpty()) return;
  staStarted_ = true;
  Serial.printf("[net] connecting to WiFi '%s'\n", settings.wifiSsid.c_str());
  // Static addressing applies to WiFi only when there is no Ethernet in use
  IPAddress ip, gw, mask, dns;
  if (!(XPA_HAS_ETH && settings.ethEnabled) && staticConfig(ip, gw, mask, dns))
    WiFi.config(ip, gw, mask, dns);
  WiFi.setAutoReconnect(true);
  // Scan all channels and join the strongest access point for the SSID
  // (the default stops at the first one found, which may be far away).
  // This applies to every later begin() and reconnect as well.
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  lastStaRetryMs_ = millis();
  WiFi.begin(settings.wifiSsid.c_str(), settings.wifiPass.c_str());
}

void NetManager::startAp() {
  if (apActive_) return;
  apActive_ = true;
  WiFi.mode(staStarted_ ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(apSsid_.c_str(), SETUP_AP_PASSWORD);
  Serial.printf("[net] setup AP '%s' (password '%s') at %s\n", apSsid_.c_str(), SETUP_AP_PASSWORD,
                WiFi.softAPIP().toString().c_str());
  startMdns();
}

void NetManager::stopAp() {
  if (!apActive_) return;
  if (WiFi.softAPgetStationNum() > 0) return;  // someone is using it
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apActive_ = false;
  Serial.println("[net] setup AP stopped");
}

void NetManager::startMdns() {
  if (mdnsStarted_) return;
  if (MDNS.begin(settings.hostname.c_str())) {
    MDNS.addService("http", "tcp", 80);
    mdnsStarted_ = true;
    Serial.printf("[net] mDNS: %s.local\n", settings.hostname.c_str());
  }
}

void NetManager::loop() {
  static bool wasConnected = false;
  uint32_t now = millis();
  bool c = connected();

  if (c && !wasConnected) {
    connectedSince_ = now;
    lostSince_ = 0;
    if (ethUp_)
      Serial.printf("[net] connected via Ethernet, IP %s\n", ip().toString().c_str());
    else
      Serial.printf("[net] connected via WiFi to %s (ch %d, %d dBm), IP %s\n", WiFi.BSSIDstr().c_str(),
                    WiFi.channel(), WiFi.RSSI(), ip().toString().c_str());
    startMdns();
  }
  if (!c && wasConnected) {
    lostSince_ = now ? now : 1;
    Serial.printf("[net] connection lost (wifi reason %u)\n", staReason_);
  }
  wasConnected = c;

#if XPA_HAS_ETH
  // Ethernet without link after a while: try WiFi as a fallback
  if (settings.ethEnabled && !ethUp_ && !staStarted_ && now - bootMs_ > 10000) startSta();
#endif

  // The core's auto-reconnect gives up after one attempt for several
  // disconnect reasons (auth failure, AP not found, ...). Restart the station
  // ourselves while it is down: every 10 s in the first minute, then every
  // 30 s. Done in two steps (disconnect, then begin 1 s later), because the
  // disconnect completes asynchronously and would otherwise cancel the new
  // connection attempt right away.
  if (staStarted_ && !staUp_ && !ethUp_) {
    if (staRetryPhase_ == 1 && now - lastStaRetryMs_ > 1000) {
      staRetryPhase_ = 0;
      lastStaRetryMs_ = now;
      WiFi.begin(settings.wifiSsid.c_str(), settings.wifiPass.c_str());
    } else if (staRetryPhase_ == 0) {
      uint32_t outage = now - (lostSince_ ? lostSince_ : bootMs_);
      uint32_t wait = outage < 60000 ? 10000 : 30000;
      if (now - lastStaRetryMs_ > wait && WiFi.status() != WL_CONNECTED) {
        Serial.printf("[net] WiFi still down (reason %u), reconnecting\n", staReason_);
        WiFi.disconnect(false, false);
        staRetryPhase_ = 1;
        lastStaRetryMs_ = now;
      }
    }
  } else {
    staRetryPhase_ = 0;
  }

  // Nothing connected for a while: open the setup access point. Counted from
  // boot before the first connection, otherwise from the start of the outage,
  // so a short WiFi dropout does not switch on the AP (which also pins the
  // radio channel and gets in the way of reconnecting).
  uint32_t downSince = lostSince_ ? lostSince_ : (connectedSince_ ? now : bootMs_);
  // With WiFi configured, give the station a minute at boot before the AP
  // (AP+STA mode slows down connecting); without, open it after 20 s.
  uint32_t apDelay = lostSince_ ? 120000UL
                     : (settings.wifiSsid.isEmpty() ? (uint32_t)WIFI_CONNECT_TIMEOUT_MS : 60000UL);
  if (!c && !apActive_ && now - downSince > apDelay)
    startAp();
  // Connected for a minute and nobody on the AP: close it again
  if (c && apActive_ && now - connectedSince_ > 60000) stopAp();
}

IPAddress NetManager::ip() const {
#if XPA_HAS_ETH
  if (ethUp_) return ETH.localIP();
#endif
  if (staUp_) return WiFi.localIP();
  if (apActive_) return WiFi.softAPIP();
  return IPAddress(0, 0, 0, 0);
}

String NetManager::statusText() const {
  String s;
#if XPA_HAS_ETH
  s += "eth ";
  s += ethUp_ ? ETH.localIP().toString() : (ethLink_ ? "link, no IP" : "no link");
  s += ", ";
#endif
  s += "wifi ";
  s += staUp_ ? WiFi.localIP().toString() + " (" + String(WiFi.RSSI()) + " dBm)"
              : (settings.wifiSsid.isEmpty() ? "not configured" : "not connected");
  if (apActive_) s += ", setup AP " + apSsid_ + " " + WiFi.softAPIP().toString();
  return s;
}
