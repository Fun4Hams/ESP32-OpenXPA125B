// SPDX-License-Identifier: GPL-3.0-or-later
#include "console.h"
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include "amp_json.h"
#include "amps.h"
#include "app_lock.h"
#include "net_manager.h"
#include "rigs.h"
#include "settings.h"
#include "web_api.h"

static String line;

static void printState(int i) {
  CatPort &p = amps[i];
  const AmpState &s = p.state();
  const AmpConfig &c = settings.amps[i];
  Serial.printf("amp%d \"%s\": %s", i + 1, c.name.c_str(),
                !p.running() ? "disabled" : (s.online ? "online" : "offline"));
  if (!s.online) {
    Serial.printf("  (UART%d rx %d tx %d, %lu timeouts)\n", c.uart, c.rxPin, c.txPin, (unsigned long)s.timeouts);
    return;
  }
  Serial.printf("  %s %s  band %s %s  PA %s%s  ATU %s  PTT %d  flags %04lX\n", s.id.c_str(),
                s.fwVersion.c_str(), bandName(s.band), s.bandMode == 1 ? "AUTO" : "MANUAL",
                s.paSetting == 1 ? "on" : "off", s.paInLine == 1 ? " (in line)" : "",
                s.atu == 1 ? "on" : "off", s.ptt, (long)s.flags);
  const AmpMeters &m = s.meters;
  Serial.printf("      Pin %.1f W  Pout %.1f W  SWR in %.2f out %.2f  %.2f V  %.2f A  %.1f C  ALC %ld%s\n",
                m.powerIn / 10.0, m.powerOut / 10.0, m.swrIn / 100.0, m.swrOut / 100.0, m.voltage / 100.0,
                m.current / 100.0, m.temp / 10.0, (long)m.alc, p.txHold() ? "  [TX hold]" : (s.catTx == 1 ? "  [CAT TX]" : ""));
}

static void printRig(int r) {
  const RigConfig &c = settings.rigs[r];
  RigState s = rigs[r].state();
  if (!s.active) {
    Serial.printf("rig%d \"%s\": none\n", r + 1, c.name.c_str());
    return;
  }
  Serial.printf("rig%d \"%s\": %s, %s", r + 1, c.name.c_str(), c.type.c_str(),
                s.online ? "online" : (s.connected ? "connected, no data" : "not connected"));
  if (s.freq) Serial.printf("  %.6f MHz %s", s.freq / 1e6, s.band >= 0 ? bandName(s.band) : "(no amp band)");
  if (s.tx >= 0) Serial.printf("  %s", s.tx ? "TX" : "RX");
  if (!s.mode.isEmpty()) Serial.printf("  %s", s.mode.c_str());
  Serial.printf("  [%s]\n", s.status.c_str());
}

static void help() {
  Serial.println(
      "Commands:\n"
      "  status                 network and amplifier status\n"
      "  amp<n> <CAT command>   send a raw CAT command, e.g. 'amp1 MT;'\n"
      "  rig <n> <freq> [tx|rx] set a radio of type external (freq in Hz, kHz or MHz)\n"
      "  wifi <ssid> [pass]     set WiFi credentials (saved, reboot to apply)\n"
      "  scan | wifi scan       list WiFi access points (takes a few seconds)\n"
      "  port <n> <uart> <rx> <tx>  set UART and pins of amp n (saved, applied at once)\n"
      "  port <n> off|on        disable/enable amp n\n"
      "  txkeep <n> on|off      the bridge repeats a network TX1 until TX0 (off: the application must)\n"
      "  eth on|off             use Ethernet (boards with LAN only)\n"
      "  login <user> <pass>    set the web/API login\n"
      "  config                 show the stored configuration\n"
      "  factory-reset          delete the configuration and reboot\n"
      "  reboot");
}

static void handle(String cmd) {
  AppLock lock;  // the console touches the amplifier ports
  cmd.trim();
  if (cmd.isEmpty()) return;
  int sp = cmd.indexOf(' ');
  String verb = sp < 0 ? cmd : cmd.substring(0, sp);
  String arg = sp < 0 ? "" : cmd.substring(sp + 1);
  arg.trim();
  verb.toLowerCase();

  if (verb == "help" || verb == "?") {
    help();
  } else if (verb == "status") {
    Serial.printf("OpenXPA125B bridge %s on %s, up %lus, heap %u\n", FW_VERSION, XPA_BOARD_NAME,
                  (unsigned long)(millis() / 1000), (unsigned)ESP.getFreeHeap());
    Serial.println("net: " + net.statusText());
    if (!settings.netTxAllowed()) Serial.printf("** %s **\n", settings.netTxError());
    for (int i = 0; i < amps.count(); i++) {
      printState(i);
      const AmpConfig &c = settings.amps[i];
      if (!c.txKeepAlive) Serial.println("      TX keep-alive off: the application must repeat TX1");
      if (c.rig)
        Serial.printf("      follows rig%d: band %s, PTT %s%s\n", c.rig, c.followBand ? "on" : "off",
                      c.followTx ? "on" : "off", rigs.bandMismatch(i) ? "  ** BAND MISMATCH **" : "");
    }
    for (int r = 0; r < rigs.count(); r++) printRig(r);
  } else if (verb == "rig" && arg.length()) {
    // rig <n> <frequency> [tx|rx]: feed a radio of type external
    int sp2 = arg.indexOf(' ');
    int r = arg.substring(0, sp2 < 0 ? arg.length() : sp2).toInt() - 1;
    String rest = sp2 < 0 ? "" : arg.substring(sp2 + 1);
    rest.trim();
    if (r < 0 || r >= rigs.count() || rest.isEmpty()) {
      Serial.println("usage: rig <n> <frequency> [tx|rx]");
      return;
    }
    int sp3 = rest.indexOf(' ');
    String f = sp3 < 0 ? rest : rest.substring(0, sp3), t = sp3 < 0 ? "" : rest.substring(sp3 + 1);
    String err;
    if (!rigs[r].setExternal(parseFreq(f), t == "tx" ? 1 : t == "rx" ? 0 : -1, err)) Serial.println(err);
  } else if (verb.startsWith("amp") && verb.length() == 4 && isDigit(verb[3])) {
    int i = verb[3] - '1';
    if (i < 0 || i >= amps.count()) {
      Serial.println("no such amplifier");
      return;
    }
    amps[i].send(arg, [i](const CatResult &r) {
      Serial.printf("amp%d %s -> %s %s %s\n", i + 1, r.command.c_str(), catStatusName(r.status),
                    r.reply.c_str(), catErrorText(r.reply));
    }, true);
  } else if (verb == "scan" || (verb == "wifi" && arg == "scan")) {
    Serial.println("scanning all channels ...");
    int n = WiFi.scanNetworks(false, true);
    if (n < 0) {
      Serial.println("scan failed");
      return;
    }
    String cur = WiFi.isConnected() ? WiFi.BSSIDstr() : String();
    static const char *const kAuth[] = {"open", "WEP", "WPA", "WPA2", "WPA/WPA2", "WPA2-ENT", "WPA3", "WPA2/WPA3", "WAPI"};
    for (int i = 0; i < n; i++) {
      int a = WiFi.encryptionType(i);
      Serial.printf("  %s %-17s ch %2ld %4ld dBm  %-9s %s\n", WiFi.BSSIDstr(i) == cur ? "*" : " ",
                    WiFi.BSSIDstr(i).c_str(), (long)WiFi.channel(i), (long)WiFi.RSSI(i),
                    a >= 0 && a < (int)(sizeof(kAuth) / sizeof(kAuth[0])) ? kAuth[a] : "?",
                    WiFi.SSID(i).isEmpty() ? "(hidden)" : WiFi.SSID(i).c_str());
    }
    Serial.printf("%d access points, * = connected\n", n);
    WiFi.scanDelete();
  } else if (verb == "wifi") {
    int s2 = arg.indexOf(' ');
    settings.wifiSsid = s2 < 0 ? arg : arg.substring(0, s2);
    settings.wifiPass = s2 < 0 ? "" : arg.substring(s2 + 1);
    settings.save();
    Serial.println("WiFi set, type 'reboot' to apply");
  } else if (verb == "port") {
    int v[4], n = 0, pos = 0;
    String word;
    bool onOff = false, enable = false;
    while (pos <= (int)arg.length() && n < 4) {
      int e = arg.indexOf(' ', pos);
      if (e < 0) e = arg.length();
      word = arg.substring(pos, e);
      pos = e + 1;
      if (word.isEmpty()) continue;
      if (n == 1 && (word == "on" || word == "off")) {
        onOff = true;
        enable = word == "on";
        break;
      }
      v[n++] = word.toInt();
    }
    int i = n > 0 ? v[0] - 1 : -1;
    if (i < 0 || i >= amps.count() || (!onOff && n != 4)) {
      Serial.println("usage: port <n> <uart> <rx> <tx>  or  port <n> on|off");
      return;
    }
    AmpConfig &c = settings.amps[i];
    if (onOff) {
      c.enabled = enable;
    } else {
      c.uart = v[1];
      c.rxPin = v[2];
      c.txPin = v[3];
      c.enabled = true;
    }
    settings.save();
    webapi::reinitPorts();
  } else if (verb == "txkeep") {
    int i = arg.toInt() - 1;
    BridgeSet b;
    if (arg.endsWith(" on")) b.txKeepAlive = 1;
    if (arg.endsWith(" off")) b.txKeepAlive = 0;
    if (i < 0 || i >= amps.count() || b.txKeepAlive < 0) {
      Serial.println("usage: txkeep <n> on|off");
      return;
    }
    applyBridgeSet(i, b);
    Serial.printf("amp%d TX keep-alive %s\n", i + 1, settings.amps[i].txKeepAlive ? "on" : "off");
  } else if (verb == "eth") {
    settings.ethEnabled = arg == "on";
    settings.save();
    Serial.println("saved, type 'reboot' to apply");
  } else if (verb == "login") {
    int s2 = arg.indexOf(' ');
    if (s2 < 1) {
      Serial.println("usage: login <user> <pass>");
      return;
    }
    settings.adminUser = arg.substring(0, s2);
    settings.adminPass = arg.substring(s2 + 1);
    settings.save();
    Serial.println("login saved");
    if (settings.defaultPassword()) {
      Serial.printf("** %s **\n", settings.netTxError());
      webapi::reinitPorts();  // drops a TX hold that may still be active
    }
  } else if (verb == "config") {
    JsonDocument doc;
    settings.toJson(doc.to<JsonObject>(), false);
    serializeJsonPretty(doc, Serial);
    Serial.println();
  } else if (verb == "factory-reset") {
    LittleFS.remove(CONFIG_FILE);
    Serial.println("configuration deleted, rebooting");
    delay(200);
    ESP.restart();
  } else if (verb == "reboot") {
    ESP.restart();
  } else {
    Serial.println("unknown command, type 'help'");
  }
}

void consoleLoop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (!line.isEmpty()) {
        Serial.println("> " + line);
        handle(line);
      }
      line = "";
    } else if (c == 8 || c == 127) {
      if (!line.isEmpty()) line.remove(line.length() - 1);
    } else if (line.length() < 120) {
      line += c;
    }
  }
}
