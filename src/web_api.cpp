// SPDX-License-Identifier: GPL-3.0-or-later
#include "web_api.h"
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <Update.h>
#include <atomic>
#include <map>
#include <memory>
#include "amp_json.h"
#include "amps.h"
#include "app_lock.h"
#include "config.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "rigs.h"
#include "settings.h"
#include "web_index.h"
#include "xpa_flasher.h"

namespace webapi {

static AsyncWebServer server(80);
static AsyncWebSocket ws("/ws");

static std::atomic<uint32_t> dirty[XPA_MAX_AMPS];
static uint32_t lastPush[XPA_MAX_AMPS];
static std::atomic<bool> reinitAmps{false};
static std::atomic<uint32_t> rigDirty{0};
static uint32_t lastRigPush = 0;
static String wsToken;  // random per boot, handed out by /api/wstoken
static std::atomic<bool> rebootAt{false};
static uint32_t rebootRequestedMs = 0;

#define WS_METER_INTERVAL_MS 200  // meter updates per amp at most every 200 ms

bool rebootPending() { return rebootAt; }
void reinitPorts() { reinitAmps = true; }

// ---------------------------------------------------------------------------
// helpers

static bool checkAuth(AsyncWebServerRequest *req) {
  if (req->authenticate(settings.adminUser.c_str(), settings.adminPass.c_str())) return true;
  req->requestAuthentication("OpenXPA125B");
  return false;
}

static void sendJson(AsyncWebServerRequest *req, int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  req->send(code, "application/json", out);
}

static void sendError(AsyncWebServerRequest *req, int code, const String &msg) {
  JsonDocument doc;
  doc["error"] = msg;
  sendJson(req, code, doc);
}

static void infoToJson(JsonObject o) {
  o["firmware"] = FW_VERSION;
  o["board"] = XPA_BOARD_NAME;
  o["hostname"] = settings.hostname;
  o["uptime"] = millis() / 1000;
  o["heap"] = ESP.getFreeHeap();
  o["amps"] = XPA_MAX_AMPS;
  o["rigs"] = XPA_MAX_RIGS;
  o["ip"] = net.ip().toString();
  o["network"] = net.statusText();
  o["dns"] = WiFi.dnsIP().toString();  // 0.0.0.0 = none
  o["mqtt"] = mqtt::statusText();
  o["allowNetTx"] = settings.netTxAllowed();  // in effect, not only the setting
  o["defaultPassword"] = settings.defaultPassword();
}

// Run CAT commands from the web server task and wait for the replies.
// Must not be called from loop() (the CAT driver runs there).
struct Waiter {
  std::atomic<int> left{0};
  std::vector<CatResult> results;
};

static std::shared_ptr<Waiter> execute(int amp, const std::vector<String> &cmds, uint32_t waitMs) {
  auto w = std::make_shared<Waiter>();
  w->results.resize(cmds.size());
  w->left = cmds.size();
  {
    AppLock l;
    for (size_t k = 0; k < cmds.size(); k++) {
      amps[amp].send(cmds[k], [w, k](const CatResult &r) {
        w->results[k] = r;
        w->left--;
      });
    }
  }
  uint32_t t0 = millis();
  while (w->left > 0 && millis() - t0 < waitMs) vTaskDelay(pdMS_TO_TICKS(3));
  return w;
}

static void resultsToJson(const std::vector<String> &cmds, Waiter &w, JsonArray a, bool &allOk) {
  allOk = w.left == 0;
  for (size_t k = 0; k < cmds.size(); k++) {
    JsonObject r = a.add<JsonObject>();
    r["cmd"] = cmds[k];
    if (w.left > 0 && w.results[k].command.isEmpty()) {
      r["status"] = "pending";
      allOk = false;
      continue;
    }
    const CatResult &cr = w.results[k];
    r["status"] = catStatusName(cr.status);
    r["reply"] = cr.reply;
    if (cr.status == CatStatus::Error) r["error"] = catErrorText(cr.reply);
    if (cr.status != CatStatus::Ok) allOk = false;
  }
}

// ---------------------------------------------------------------------------
// REST

// /api/amps/<n>[/<sub>]: returns n-1 or -1, sub in 'sub'
static int parseAmpPath(const String &url, String &sub) {
  String rest = url.substring(strlen("/api/amps/"));
  int slash = rest.indexOf('/');
  String num = slash < 0 ? rest : rest.substring(0, slash);
  sub = slash < 0 ? "" : rest.substring(slash + 1);
  int n = num.toInt();
  if (n < 1 || n > XPA_MAX_AMPS) return -1;
  return n - 1;
}

static void handleAmp(AsyncWebServerRequest *req, int i, const String &sub, JsonDocument &body) {
  WebRequestMethodComposite m = req->method();
  JsonDocument doc;

  if (sub == "" && m == HTTP_GET) {
    AppLock l;
    ampStateToJson(i, doc.to<JsonObject>());
    sendJson(req, 200, doc);
    return;
  }
  if (sub == "" && (m == HTTP_POST || m == HTTP_PUT || m == HTTP_PATCH)) {
    std::vector<String> cmds;
    BridgeSet bridge;
    String err;
    if (!body.is<JsonObject>() || !buildSetCommands(body.as<JsonObjectConst>(), cmds, bridge, err)) {
      sendError(req, 400, err.isEmpty() ? "JSON object expected" : err);
      return;
    }
    {
      AppLock l;
      applyBridgeSet(i, bridge);
    }
    auto w = execute(i, cmds, 1000);
    bool ok;
    resultsToJson(cmds, *w, doc["results"].to<JsonArray>(), ok);
    {
      AppLock l;
      ampStateToJson(i, doc["state"].to<JsonObject>());
    }
    doc["ok"] = ok;
    sendJson(req, ok ? 200 : 409, doc);
    return;
  }
  if (sub == "tx") {
    // TX1 keys, TX0 releases. With txKeepAlive the bridge repeats TX1 before
    // the amp's timeout, without it the client has to.
    if (m == HTTP_GET) {
      AppLock l;
      const AmpState &st = amps[i].state();
      doc["catTx"] = st.catTx == 1;
      doc["txHold"] = amps[i].txHold();
      doc["ptt"] = st.ptt == 1;
      doc["txTimeout"] = st.txTimeout;
      doc["txKeepAlive"] = settings.amps[i].txKeepAlive;
      sendJson(req, 200, doc);
      return;
    }
    bool on;
    if (m == HTTP_DELETE) {
      on = false;
    } else if (!body.is<JsonObject>() || !parseOnOff(body["on"], on)) {
      sendError(req, 400, "expected {\"on\": true|false}");
      return;
    }
    if (on && !settings.netTxAllowed()) {
      sendError(req, 403, settings.netTxError());
      return;
    }
    std::vector<String> cmds{on ? "TX1;" : "TX0;"};
    auto w = execute(i, cmds, 1000);
    bool ok;
    JsonArray a = doc["results"].to<JsonArray>();
    resultsToJson(cmds, *w, a, ok);
    doc["ok"] = ok;
    {
      AppLock l;
      doc["catTx"] = amps[i].state().catTx == 1;
      doc["txHold"] = amps[i].txHold();
      doc["txTimeout"] = amps[i].state().txTimeout;
      doc["txKeepAlive"] = settings.amps[i].txKeepAlive;
    }
    sendJson(req, ok ? 200 : 409, doc);
    return;
  }
  if (sub == "cat" && m == HTTP_POST) {
    String cmd = body["cmd"] | "";
    String err;
    if (cmd.isEmpty()) {
      sendError(req, 400, "expected {\"cmd\": \"MT;\"}");
      return;
    }
    if (!rawCommandAllowed(cmd, err)) {
      sendError(req, 403, err);
      return;
    }
    std::vector<String> cmds{cmd};
    auto w = execute(i, cmds, 1000);
    bool ok;
    JsonArray a = doc["results"].to<JsonArray>();
    resultsToJson(cmds, *w, a, ok);
    JsonDocument one;
    one.set(a[0]);
    sendJson(req, ok ? 200 : 409, one);
    return;
  }
  sendError(req, 404, "not found");
}

static void handleApi(AsyncWebServerRequest *req) {
  if (!checkAuth(req)) return;
  String url = req->url();
  WebRequestMethodComposite m = req->method();

  JsonDocument body;
  const char *raw = (const char *)req->_tempObject;  // freed by the request
  String formBody;
  if (!raw || !raw[0]) {
    // curl -d '{...}' without a JSON content type sends it form encoded:
    // the server then parses the JSON text as a parameter name
    for (size_t k = 0; k < req->params(); k++) {
      const AsyncWebParameter *p = req->getParam(k);
      if (p->isPost() && p->name().startsWith("{")) {
        formBody = p->name();
        if (p->value().length()) formBody += "=" + p->value();
        raw = formBody.c_str();
        break;
      }
    }
  }
  if (raw && raw[0]) {
    DeserializationError e = deserializeJson(body, raw);
    if (e) {
      sendError(req, 400, String("invalid JSON: ") + e.c_str());
      return;
    }
  }

  JsonDocument doc;
  if (url == "/api/info" && m == HTTP_GET) {
    infoToJson(doc.to<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url == "/api/wstoken" && m == HTTP_GET) {
    doc["token"] = wsToken;
    sendJson(req, 200, doc);
  } else if (url == "/api/amps" && m == HTTP_GET) {
    AppLock l;
    JsonArray a = doc.to<JsonArray>();
    for (int i = 0; i < XPA_MAX_AMPS; i++) ampStateToJson(i, a.add<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url.startsWith("/api/amps/")) {
    String sub;
    int i = parseAmpPath(url, sub);
    if (i < 0) {
      sendError(req, 404, "no such amplifier");
      return;
    }
    handleAmp(req, i, sub, body);
  } else if (url == "/api/rigs" && m == HTTP_GET) {
    AppLock l;
    JsonArray a = doc.to<JsonArray>();
    for (int r = 0; r < XPA_MAX_RIGS; r++) rigs.rigToJson(r, a.add<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url.startsWith("/api/rigs/")) {
    int r = url.substring(strlen("/api/rigs/")).toInt() - 1;
    if (r < 0 || r >= XPA_MAX_RIGS) {
      sendError(req, 404, "no such radio");
      return;
    }
    if (m == HTTP_POST || m == HTTP_PUT || m == HTTP_PATCH) {
      // radio of type external: {"freq": 14074000 | "14.074", "tx": true|false}
      uint64_t hz = 0;
      int tx = -1;
      JsonVariantConst f = body["freq"];
      if (f.is<const char *>()) hz = parseFreq(f.as<const char *>());
      else if (!f.isNull()) hz = parseFreq(String(f.as<double>(), 6));
      bool on;
      if (!body["tx"].isNull()) {
        if (!parseOnOff(body["tx"], on)) {
          sendError(req, 400, "tx: expected true/false");
          return;
        }
        tx = on;
      }
      if (!hz && tx < 0) {
        sendError(req, 400, "expected {\"freq\": 14074000, \"tx\": false}");
        return;
      }
      String err;
      if (!rigs[r].setExternal(hz, tx, err)) {
        sendError(req, 409, err);
        return;
      }
      delay(5);  // let loop() pick the change up for the answer
    }
    AppLock l;
    rigs.rigToJson(r, doc.to<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url == "/api/config" && m == HTTP_GET) {
    settings.toJson(doc.to<JsonObject>(), false);
    sendJson(req, 200, doc);
  } else if (url == "/api/config" && (m == HTTP_PUT || m == HTTP_POST || m == HTTP_PATCH)) {
    if (!body.is<JsonObject>()) {
      sendError(req, 400, "JSON object expected");
      return;
    }
    bool netChanged;
    {
      AppLock l;
      JsonDocument before;
      settings.toJson(before.to<JsonObject>(), true);
      settings.fromJson(body.as<JsonObjectConst>());
      settings.save();
      JsonDocument after;
      settings.toJson(after.to<JsonObject>(), true);
      netChanged = before["network"] != after["network"];
    }
    reinitAmps = true;
    mqtt::reconfigure();
    settings.toJson(doc["config"].to<JsonObject>(), false);
    doc["rebootRequired"] = netChanged;
    sendJson(req, 200, doc);
  } else if (url == "/api/flash" && m == HTTP_GET) {
    AppLock l;
    flasher::statusToJson(doc.to<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url == "/api/flash/start" && m == HTTP_POST) {
    String err;
    bool ok;
    {
      AppLock l;
      ok = flasher::start((body["amp"] | 0) - 1, body["enterUpdateMode"] | false, err);
      flasher::statusToJson(doc.to<JsonObject>());
    }
    if (!ok) doc["error"] = err;
    sendJson(req, ok ? 200 : 409, doc);
  } else if (url == "/api/flash/cancel" && m == HTTP_POST) {
    AppLock l;
    flasher::cancel();
    flasher::statusToJson(doc.to<JsonObject>());
    sendJson(req, 200, doc);
  } else if (url == "/api/reboot" && m == HTTP_POST) {
    doc["rebooting"] = true;
    sendJson(req, 200, doc);
    rebootRequestedMs = millis();
    rebootAt = true;
  } else {
    sendError(req, 404, "not found");
  }
}

static void collectBody(AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
  // The request frees _tempObject with free(), so use malloc
  if (total > 4096) return;  // ignore oversized bodies
  if (index == 0) {
    if (req->_tempObject) free(req->_tempObject);
    req->_tempObject = calloc(total + 1, 1);
  }
  char *buf = (char *)req->_tempObject;
  if (buf && index + len <= total) memcpy(buf + index, data, len);
}

// ---------------------------------------------------------------------------
// WebSocket
//
// Server -> client:
//   {"type":"info", ...}                   on connect
//   {"type":"state","amp":1,"state":{...}} on connect and on every change
//   {"type":"result","id":..,"amp":1,"results":[...]}  answer to a request
//   {"type":"rig","rig":1,"state":{...}}  radio link, on connect and on every change
// Client -> server:
//   {"id":7,"amp":1,"set":{"pa":true}}
//   {"id":8,"amp":1,"tx":true}     TX1 (held by the bridge until TX0 if txKeepAlive is on)
//   {"id":9,"amp":1,"tx":false}    TX0
//   {"id":10,"amp":1,"cat":"MT;"}

static void wsSendState(AsyncWebSocketClient *client, int i) {
  JsonDocument doc;
  doc["type"] = "state";
  doc["amp"] = i + 1;
  {
    AppLock l;
    ampStateToJson(i, doc["state"].to<JsonObject>());
  }
  String out;
  serializeJson(doc, out);
  if (client)
    client->text(out);
  else
    ws.textAll(out);
}

static void wsSendFlash(AsyncWebSocketClient *client);

static void wsSendRig(AsyncWebSocketClient *client, int r) {
  JsonDocument doc;
  doc["type"] = "rig";
  doc["rig"] = r + 1;
  {
    AppLock l;
    rigs.rigToJson(r, doc["state"].to<JsonObject>());
  }
  String out;
  serializeJson(doc, out);
  if (client)
    client->text(out);
  else
    ws.textAll(out);
}

static void wsReply(uint32_t clientId, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  ws.text(clientId, out);
}

// Amps keyed (TX1) by each WebSocket client: released with TX0 when the
// client disconnects, so a closed browser tab does not leave an amp keyed.
static std::map<uint32_t, uint8_t> wsTxOwners;  // guarded by AppLock

static void wsHandleMessage(AsyncWebSocketClient *client, const String &msg) {
  JsonDocument in, out;
  uint32_t cid = client->id();
  out["type"] = "result";
  if (deserializeJson(in, msg) || !in.is<JsonObject>()) {
    out["error"] = "invalid JSON";
    wsReply(cid, out);
    return;
  }
  out["id"] = in["id"];
  int i = (in["amp"] | 0) - 1;
  out["amp"] = i + 1;
  if (i < 0 || i >= XPA_MAX_AMPS) {
    out["error"] = "no such amplifier";
    wsReply(cid, out);
    return;
  }

  std::vector<String> cmds;
  BridgeSet bridge;
  String err;
  if (!in["tx"].isNull()) {
    bool on;
    String cmd;
    if (!parseOnOff(in["tx"], on))
      err = "tx: expected true/false";
    else if (buildFieldCommand("tx", on ? "1" : "0", cmd, err)) {
      cmds.push_back(cmd);
      AppLock l;
      if (on)
        wsTxOwners[cid] |= 1 << i;
      else if (wsTxOwners.count(cid))
        wsTxOwners[cid] &= ~(1 << i);
    }
  } else if (in["set"].is<JsonObjectConst>()) {
    buildSetCommands(in["set"].as<JsonObjectConst>(), cmds, bridge, err);
  } else if (in["cat"].is<const char *>()) {
    String c = in["cat"].as<const char *>();
    if (rawCommandAllowed(c, err)) cmds.push_back(c);
  } else {
    err = "expected set, tx or cat";
  }
  if (!err.isEmpty()) {
    out["error"] = err;
    wsReply(cid, out);
    return;
  }

  if (bridge.txKeepAlive >= 0) {
    AppLock l;
    applyBridgeSet(i, bridge);
  }
  if (cmds.empty()) {  // only bridge settings: nothing to wait for
    out["results"].to<JsonArray>();
    out["ok"] = true;
    wsReply(cid, out);
    return;
  }

  // Answer asynchronously when all replies are in (callbacks run in loop())
  struct Pending {
    uint32_t cid;
    JsonDocument out;
    std::vector<String> cmds;
    std::vector<CatResult> res;
    int left;
  };
  auto p = std::make_shared<Pending>();
  p->cid = cid;
  p->out = out;
  p->cmds = cmds;
  p->res.resize(cmds.size());
  p->left = cmds.size();
  AppLock l;
  for (size_t k = 0; k < cmds.size(); k++) {
    amps[i].send(cmds[k], [p, k](const CatResult &r) {
      p->res[k] = r;
      if (--p->left > 0) return;
      JsonArray a = p->out["results"].to<JsonArray>();
      bool ok = true;
      for (size_t j = 0; j < p->cmds.size(); j++) {
        JsonObject o = a.add<JsonObject>();
        o["cmd"] = p->cmds[j];
        o["status"] = catStatusName(p->res[j].status);
        o["reply"] = p->res[j].reply;
        if (p->res[j].status == CatStatus::Error) o["error"] = catErrorText(p->res[j].reply);
        if (p->res[j].status != CatStatus::Ok) ok = false;
      }
      p->out["ok"] = ok;
      wsReply(p->cid, p->out);
    });
  }
}

static void onWsEvent(AsyncWebSocket *, AsyncWebSocketClient *client, AwsEventType type, void *arg,
                      uint8_t *data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    JsonDocument doc;
    doc["type"] = "info";
    infoToJson(doc.as<JsonObject>());
    String out;
    serializeJson(doc, out);
    client->text(out);
    for (int i = 0; i < XPA_MAX_AMPS; i++) wsSendState(client, i);
    for (int r = 0; r < XPA_MAX_RIGS; r++) wsSendRig(client, r);
    wsSendFlash(client);
  } else if (type == WS_EVT_DISCONNECT) {
    AppLock l;
    auto it = wsTxOwners.find(client->id());
    if (it != wsTxOwners.end()) {
      for (int i = 0; i < XPA_MAX_AMPS; i++)
        if (it->second & (1 << i)) {
          Serial.printf("[web] WebSocket client gone, TX0 to amp%d\n", i + 1);
          amps[i].send("TX0;", nullptr, true);
        }
      wsTxOwners.erase(it);
    }
  } else if (type == WS_EVT_DATA) {
    AwsFrameInfo *info = (AwsFrameInfo *)arg;
    // only small, unfragmented text frames
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT && len < 1024) {
      String msg((const char *)data, len);
      wsHandleMessage(client, msg);
    }
  }
}

// ---------------------------------------------------------------------------
// OTA

static bool otaOk = false;
static String otaError;

static void handleUpload(AsyncWebServerRequest *req, const String &filename, size_t index, uint8_t *data,
                         size_t len, bool final) {
  if (index == 0) {
    otaOk = false;
    otaError = "";
    if (!req->authenticate(settings.adminUser.c_str(), settings.adminPass.c_str())) {
      otaError = "not authorized";
      return;
    }
    if (flasher::busy()) {
      otaError = "a firmware transfer to an amplifier is running";
      return;
    }
    flasher::invalidateImage();  // Update writes the same partition
    Serial.printf("[ota] receiving %s\n", filename.c_str());
    {
      // never stay keyed over CAT while the firmware is replaced
      AppLock l;
      for (int i = 0; i < XPA_MAX_AMPS; i++)
        if (amps[i].running() && amps[i].state().catTx != 0) amps[i].send("TX0;", nullptr, true);
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      otaError = String("begin: ") + Update.errorString();
      return;
    }
  }
  if (!otaError.isEmpty() || !Update.isRunning()) return;
  if (len && Update.write(data, len) != len) {
    otaError = String("write: ") + Update.errorString();
    Update.abort();
    return;
  }
  if (final) {
    if (Update.end(true)) {
      otaOk = true;
      Serial.printf("[ota] done, %u bytes\n", (unsigned)(index + len));
    } else {
      otaError = String("end: ") + Update.errorString();
    }
  }
}

// ---------------------------------------------------------------------------
// XPA125B update image

static bool xpaImageOk = false;
static String xpaImageError;

static void handleXpaImage(AsyncWebServerRequest *req, const String &filename, size_t index, uint8_t *data,
                           size_t len, bool final) {
  if (index == 0) {
    xpaImageOk = false;
    xpaImageError = "";
    if (!req->authenticate(settings.adminUser.c_str(), settings.adminPass.c_str())) {
      xpaImageError = "not authorized";
      return;
    }
    if (!flasher::uploadBegin(xpaImageError)) return;
    Serial.printf("[flash] receiving %s\n", filename.c_str());
  }
  if (!xpaImageError.isEmpty()) return;
  if (len && !flasher::uploadWrite(index, data, len, xpaImageError)) return;
  if (final) xpaImageOk = flasher::uploadEnd(filename, index + len, xpaImageError);
}

static void wsSendFlash(AsyncWebSocketClient *client) {
  JsonDocument doc;
  doc["type"] = "flash";
  {
    AppLock l;
    flasher::statusToJson(doc["flash"].to<JsonObject>());
  }
  String out;
  serializeJson(doc, out);
  if (client)
    client->text(out);
  else
    ws.textAll(out);
}

// ---------------------------------------------------------------------------

void begin() {
  for (int i = 0; i < XPA_MAX_AMPS; i++) dirty[i] = 0;
  amps.addListener([](uint8_t amp, uint32_t ch) { dirty[amp] |= ch; });
  rigs.addListener([](int r) { rigDirty |= 1u << r; });

  ws.onEvent(onWsEvent);
  // Browsers (Chrome in particular) do not send HTTP basic auth on the
  // WebSocket handshake. The page therefore fetches a token over the logged-in
  // REST API (/api/wstoken) and connects with /ws?token=...; clients that send
  // basic auth themselves are accepted as well.
  {
    char t[33];
    for (int k = 0; k < 4; k++) snprintf(t + 8 * k, 9, "%08lx", (unsigned long)esp_random());
    wsToken = t;
  }
  ws.handleHandshake([](AsyncWebServerRequest *req) {
    if (req->hasParam("token") && req->getParam("token")->value() == wsToken) return true;
    return req->authenticate(settings.adminUser.c_str(), settings.adminPass.c_str());
  });
  server.addHandler(&ws);

  // Firmware update: multipart upload of firmware.bin
  server.on(
      "/api/update", HTTP_POST,
      [](AsyncWebServerRequest *req) {
        if (!checkAuth(req)) return;
        JsonDocument doc;
        if (!otaOk) {
          doc["error"] = otaError.isEmpty() ? String("no firmware received") : otaError;
          sendJson(req, 500, doc);
          return;
        }
        doc["ok"] = true;
        doc["rebooting"] = true;
        sendJson(req, 200, doc);
        rebootRequestedMs = millis();
        rebootAt = true;
      },
      handleUpload);

  // XPA125B update image (.xgf): multipart upload, kept for /api/flash/start
  server.on(
      "/api/flash/image", HTTP_POST,
      [](AsyncWebServerRequest *req) {
        if (!checkAuth(req)) return;
        JsonDocument doc;
        if (!xpaImageOk) {
          doc["error"] = xpaImageError.isEmpty() ? String("no file received") : xpaImageError;
          sendJson(req, 400, doc);
          return;
        }
        doc["ok"] = true;
        {
          AppLock l;
          flasher::statusToJson(doc["flash"].to<JsonObject>());
        }
        sendJson(req, 200, doc);
      },
      handleXpaImage);

  // Everything else under /api. Registered after /api/update on purpose: the
  // library matches "/api" as a prefix of "/api/...", and the first matching
  // handler wins, so registering it first swallowed the firmware upload.
  server.on("/api", HTTP_ANY, handleApi, nullptr, collectBody);

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (!checkAuth(req)) return;
    AsyncWebServerResponse *r = req->beginResponse(200, "text/html", WEB_INDEX_GZ, WEB_INDEX_GZ_LEN);
    r->addHeader("Content-Encoding", "gzip");
    r->addHeader("Cache-Control", "no-cache");
    req->send(r);
  });
  server.onNotFound([](AsyncWebServerRequest *req) {
    if (req->method() == HTTP_OPTIONS) {
      req->send(204);
      return;
    }
    req->send(404, "text/plain", "not found");
  });
  server.begin();
  Serial.println("[web] HTTP server on port 80");
}

void loop() {
  uint32_t now = millis();
  static uint32_t lastCleanup = 0;
  if (now - lastCleanup > 1000) {
    lastCleanup = now;
    ws.cleanupClients();
  }

  // new port settings wait until a firmware transfer to an amp has ended
  if (!flasher::busy() && reinitAmps.exchange(false)) {
    rigs.suspend();  // a UART may move between an amp and a radio
    {
      AppLock l;
      amps.begin();
    }
    rigs.resume();
  }

  if (rebootAt && now - rebootRequestedMs > 500) {
    Serial.println("[web] reboot requested");
    delay(100);
    ESP.restart();
  }

  // password or network TX setting changed: update the notice and TX buttons on open pages
  static int lastAccess = -1;
  int access;
  {
    AppLock l;  // the web server task may be replacing the password
    access = (settings.defaultPassword() ? 1 : 0) | (settings.netTxAllowed() ? 2 : 0);
  }
  if (access != lastAccess && ws.availableForWriteAll()) {
    lastAccess = access;
    JsonDocument doc;
    doc["type"] = "info";
    infoToJson(doc.as<JsonObject>());
    String out;
    serializeJson(doc, out);
    ws.textAll(out);
  }

  if (ws.count() == 0) {
    for (int i = 0; i < XPA_MAX_AMPS; i++) dirty[i] = 0;
    rigDirty = 0;
    return;
  }
  // radio links, at most 5 times a second
  if (rigDirty && now - lastRigPush >= 200 && ws.availableForWriteAll()) {
    lastRigPush = now;
    uint32_t d = rigDirty.exchange(0);
    for (int r = 0; r < XPA_MAX_RIGS; r++)
      if (d & (1u << r)) wsSendRig(nullptr, r);
  }
  // firmware transfer progress, at most 4 times a second
  static uint32_t flashVer = 0, flashPush = 0;
  uint32_t fv = flasher::version();
  if (fv != flashVer && now - flashPush >= 250 && ws.availableForWriteAll()) {
    flashVer = fv;
    flashPush = now;
    wsSendFlash(nullptr);
  }
  for (int i = 0; i < XPA_MAX_AMPS; i++) {
    uint32_t d = dirty[i];
    if (!d) continue;
    // anything but meters and fan goes out at once, those at most every 200 ms
    bool urgent = d & ~(CH_METERS | CH_FAN | CH_RADIO);
    if (!urgent && now - lastPush[i] < WS_METER_INTERVAL_MS) continue;
    if (!ws.availableForWriteAll()) continue;
    dirty[i] = 0;
    lastPush[i] = now;
    wsSendState(nullptr, i);
  }
}

}  // namespace webapi
