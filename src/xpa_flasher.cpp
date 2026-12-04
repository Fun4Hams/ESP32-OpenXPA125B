// SPDX-License-Identifier: GPL-3.0-or-later
#include "xpa_flasher.h"
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include "amps.h"
#include "app_lock.h"

namespace flasher {

// XMODEM control bytes
static const uint8_t SOH = 0x01, STX = 0x02, EOT = 0x04, ACK = 0x06, NAK = 0x15, CAN = 0x18,
                     SUB = 0x1A;

#define XM_BLOCK 1024
#define XM_WAIT_START_MS 300000UL  // time for the user to start the bootloader's UPDATE
#define XM_ACK_TIMEOUT_MS 10000UL  // per block (the bootloader writes flash meanwhile)
#define XM_EOT_TIMEOUT_MS 3000UL
#define XM_MAX_RETRIES 10
#define XM_C_QUIET_MS 50           // a 'C' must stand alone, not be part of text
#define UP_REPLY_TIMEOUT_MS 1000   // reply to UP1 (the CAT driver's 150 ms plus margin)

// The OpenXPA125B/vendor application lives at 0x08004000 up to the end of the
// 512 KiB flash: 496 KiB at most.
#define IMAGE_MAX (0x80000 - 0x4000)

enum class St : uint8_t { Idle, Entering, Waiting, Sending, Eot, Done, Failed };

static const char *stateName(St s) {
  switch (s) {
    case St::Idle: return "idle";
    case St::Entering: return "entering";
    case St::Waiting: return "waiting";
    case St::Sending: return "sending";
    case St::Eot: return "finishing";
    case St::Done: return "done";
    case St::Failed: return "failed";
  }
  return "?";
}

// stored image (in the inactive OTA partition)
static const esp_partition_t *part = nullptr;
static volatile bool imageValid = false;
static volatile bool uploading = false;
static String imageName;
static size_t imageSize = 0;
static size_t erasedTo = 0;

// transfer
static St state = St::Idle;
static int amp = -1;
static HardwareSerial *uart = nullptr;
static bool useCrc = true;
static uint32_t block = 0;       // 1-based number of the block in flight
static uint32_t blocks = 0;      // total
static uint32_t acked = 0;       // blocks acknowledged
static uint8_t retries = 0;      // for the block in flight
static uint32_t totalRetries = 0;
static uint32_t stateSince = 0, sentAt = 0, startedAt = 0, endedAt = 0;
static uint8_t canCount = 0;
static uint32_t cAt = 0;         // candidate 'C' seen at (0 = none)
static uint32_t lastRxAt = 0;
static uint32_t lastTick = 0;     // seconds waited, for status updates
static uint8_t lastRx = 0;
static String error;
static bool viaCat = false;      // update mode entered with UP1
static bool erased = false;      // the amp's application is gone (UP1 accepted or bootloader answered)
static String upReply;
static bool armed = false;       // UP1 answered with a token, token sent back
static uint32_t ver = 1;
static uint8_t pkt[3 + XM_BLOCK + 2];

uint32_t version() { return ver; }
bool busy() { return state == St::Entering || state == St::Waiting || state == St::Sending || state == St::Eot; }
int activeAmp() { return busy() ? amp : -1; }

static void changed() { ver++; }

static void setState(St s) {
  state = s;
  stateSince = millis();
  changed();
}

// ---------------------------------------------------------------------------
// image

static const esp_partition_t *imagePartition() {
  if (!part) part = esp_ota_get_next_update_partition(nullptr);
  return part;
}

void invalidateImage() {
  if (imageValid) Serial.println("[flash] stored XPA125B image discarded");
  imageValid = false;
  imageSize = 0;
  imageName = "";
  changed();
}

bool uploadBegin(String &err) {
  {
    AppLock l;
    if (busy()) {
      err = "a firmware transfer to an amplifier is running";
      return false;
    }
    invalidateImage();
    uploading = true;
  }
  if (!imagePartition()) {
    err = "no free OTA partition to keep the image";
    uploading = false;
    return false;
  }
  erasedTo = 0;
  return true;
}

bool uploadWrite(size_t offset, const uint8_t *data, size_t len, String &err) {
  if (!uploading) {
    err = "upload not started";
    return false;
  }
  size_t end = offset + len;
  if (end > IMAGE_MAX || end > part->size) {
    err = "file too large (max " + String(min<size_t>(IMAGE_MAX, part->size)) + " bytes)";
    uploading = false;
    return false;
  }
  // erase 4 KiB sectors as the data arrives
  if (end > erasedTo) {
    size_t to = (end + 4095) & ~(size_t)4095;
    if (esp_partition_erase_range(part, erasedTo, to - erasedTo) != ESP_OK) {
      err = "flash erase failed";
      uploading = false;
      return false;
    }
    erasedTo = to;
  }
  if (esp_partition_write(part, offset, data, len) != ESP_OK) {
    err = "flash write failed";
    uploading = false;
    return false;
  }
  return true;
}

bool uploadEnd(const String &name, size_t size, String &err) {
  if (!uploading) {
    err = "upload not started";
    return false;
  }
  uploading = false;
  if (size == 0) {
    err = "empty file";
    return false;
  }
  if (size % 16) {
    err = "not an XPA125B update file: .xgf files are a multiple of 16 bytes";
    return false;
  }
  // A plain firmware.bin starts with the vector table (stack pointer in SRAM,
  // reset vector in flash). The bootloader expects the encrypted .xgf.
  uint32_t vt[2];
  if (esp_partition_read(part, 0, vt, sizeof(vt)) == ESP_OK && (vt[0] & 0xFFF00000) == 0x20000000 &&
      (vt[1] & 0xFFF80000) == 0x08000000) {
    err = "this is an unencrypted firmware.bin; the bootloader needs the encrypted .xgf file";
    return false;
  }
  AppLock l;
  imageName = name;
  imageSize = size;
  imageValid = true;
  changed();
  Serial.printf("[flash] stored XPA125B image %s, %u bytes\n", name.c_str(), (unsigned)size);
  return true;
}

// ---------------------------------------------------------------------------
// transfer

static uint16_t crc16(const uint8_t *d, size_t n) {
  uint16_t crc = 0;
  while (n--) {
    crc ^= (uint16_t)*d++ << 8;
    for (int k = 0; k < 8; k++) crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
  }
  return crc;
}

static void finishTransfer(St s, const String &err) {
  error = err;
  endedAt = millis();
  if (s == St::Failed)
    Serial.printf("[flash] amp%d: %s\n", amp + 1, err.c_str());
  else
    Serial.printf("[flash] amp%d: done, %u blocks, %u retries, %lu s\n", amp + 1, (unsigned)blocks,
                  (unsigned)totalRetries, (unsigned long)((endedAt - startedAt) / 1000));
  if (uart) uart->flush();
  uart = nullptr;
  if (amp >= 0 && amp < amps.count()) amps[amp].resume();
  setState(s);
}

static void sendCancel() {
  if (!uart) return;
  const uint8_t c[] = {CAN, CAN, CAN, CAN, CAN};
  uart->write(c, sizeof(c));
}

static void sendBlock() {
  size_t off = (size_t)(block - 1) * XM_BLOCK;
  size_t n = min<size_t>(XM_BLOCK, imageSize - off);
  pkt[0] = STX;
  pkt[1] = (uint8_t)block;
  pkt[2] = (uint8_t)~block;
  if (esp_partition_read(part, off, pkt + 3, n) != ESP_OK) {
    sendCancel();
    finishTransfer(St::Failed, "cannot read the stored image");
    return;
  }
  memset(pkt + 3 + n, SUB, XM_BLOCK - n);  // pad the last block like other senders
  size_t len = 3 + XM_BLOCK;
  if (useCrc) {
    uint16_t c = crc16(pkt + 3, XM_BLOCK);
    pkt[len++] = c >> 8;
    pkt[len++] = c & 0xFF;
  } else {
    uint8_t sum = 0;
    for (int k = 0; k < XM_BLOCK; k++) sum += pkt[3 + k];
    pkt[len++] = sum;
  }
  uart->write(pkt, len);
  sentAt = millis();
}

static void sendEot() {
  uart->write(EOT);
  sentAt = millis();
}

bool start(int a, bool enterUpdateMode, String &err) {
  if (busy()) {
    err = "a transfer is already running (amp " + String(amp + 1) + ")";
    return false;
  }
  if (uploading) {
    err = "the image is still being uploaded";
    return false;
  }
  if (!imageValid) {
    err = "upload an .xgf file first";
    return false;
  }
  if (a < 0 || a >= amps.count()) {
    err = "no such amplifier";
    return false;
  }
  if (!amps[a].running()) {
    err = "the serial port of this amplifier is disabled";
    return false;
  }
  amps[a].pause();
  uart = amps[a].uart();
  while (uart->available()) uart->read();
  amp = a;
  blocks = (imageSize + XM_BLOCK - 1) / XM_BLOCK;
  block = acked = 0;
  retries = 0;
  totalRetries = 0;
  canCount = 0;
  cAt = 0;
  lastRxAt = 0;
  error = "";
  startedAt = millis();
  endedAt = 0;
  viaCat = enterUpdateMode;
  erased = false;
  upReply = "";
  armed = false;
  if (viaCat) {
    // the CAT driver is paused, so nothing else is in flight on the line
    uart->write((const uint8_t *)"UP1;", 4);
    sentAt = millis();
    setState(St::Entering);
    Serial.printf("[flash] amp%d: UP1 sent (%s, %u bytes, %u blocks)\n", a + 1, imageName.c_str(),
                  (unsigned)imageSize, (unsigned)blocks);
  } else {
    setState(St::Waiting);
    Serial.printf("[flash] amp%d: waiting for the bootloader (%s, %u bytes, %u blocks)\n", a + 1,
                  imageName.c_str(), (unsigned)imageSize, (unsigned)blocks);
  }
  return true;
}

void cancel() {
  if (!busy()) return;
  if (state != St::Waiting && state != St::Entering) sendCancel();
  finishTransfer(St::Failed, "cancelled");
}

void loop() {
  if (!busy()) return;
  // the port was restarted (settings saved) or stopped under us
  if (!amps[amp].paused() || amps[amp].uart() != uart) {
    uart = nullptr;
    finishTransfer(St::Failed, "the serial port was restarted");
    return;
  }
  uint32_t now = millis();

  while (uart->available()) {
    uint8_t b = uart->read();
    bool afterText = lastRxAt && now - lastRxAt < XM_C_QUIET_MS && isAlpha(lastRx);
    // a byte right after a candidate 'C' means it was part of a text
    if (cAt && now - cAt < XM_C_QUIET_MS) cAt = 0;
    lastRx = b;
    lastRxAt = now;

    if (b == CAN) {
      if (state != St::Waiting && state != St::Entering && ++canCount >= 2) {
        finishTransfer(St::Failed, "cancelled by the amplifier (CAN)");
        return;
      }
      continue;
    }
    canCount = 0;

    switch (state) {
      case St::Entering: {
        // Two stages (CAT protocol 0.3.2): UP1 arms and the amp answers
        // UP<token>; (1000..9999). The token sent back within 5 s answers UP2;
        // and starts the bootloader. Errors: E3 keyed/tuning, E2 unknown
        // bootloader, E1 wrong token, ?; no UP command.
        if (b == '\r' || b == '\n' || b == ' ') break;
        upReply += (char)b;
        if (upReply.length() > 16) upReply = "";
        if (b != ';') break;
        String r = upReply;
        upReply = "";
        String num = r.startsWith("UP") ? r.substring(2, r.length() - 1) : String("");
        bool digits = num.length() > 0;
        for (size_t k = 0; k < num.length(); k++)
          if (!isDigit(num[k])) digits = false;
        // UP2; after the token, or UP1; from 0.3.1 (single stage, already in update mode)
        if ((armed && r == "UP2;") || (!armed && r == "UP1;")) {
          erased = true;
          Serial.printf("[flash] amp%d: update mode entered, waiting for the bootloader\n", amp + 1);
          setState(St::Waiting);
          return;
        }
        if (!armed && digits && num.length() == 4) {
          // echo the token at once; no other command may come in between
          String echo = "UP" + num + ";";
          uart->write((const uint8_t *)echo.c_str(), echo.length());
          armed = true;
          sentAt = now;
          changed();
          Serial.printf("[flash] amp%d: armed, token %s sent back\n", amp + 1, num.c_str());
          return;
        }
        String why;
        if (r == "E3;")
          why = "the amplifier is keyed or tuning (E3), nothing was changed";
        else if (r == "E2;")
          why = "the amplifier refuses UP: unknown bootloader version (E2), nothing was changed. "
                "Enter update mode by hand (PA + BAND)";
        else if (r == "E1;" && armed)
          why = "the amplifier rejected the token (E1) and disarmed, nothing was changed";
        else if (r == "?;" || r == "UP0;")
          why = "the amplifier firmware does not support UP (needs OpenXPA125B 0.3.2), nothing was changed. "
                "Enter update mode by hand (PA + BAND)";
        else
          why = "unexpected reply " + r + (armed ? " to the token" : " to UP1") + ", nothing was changed";
        finishTransfer(St::Failed, why);
        return;
      }

      case St::Waiting:
        if (b == 'C' && !afterText) {
          cAt = now;  // confirmed once the line stays quiet
        } else if (b == NAK) {
          useCrc = false;
          block = 1;
          setState(St::Sending);
          erased = true;
          Serial.printf("[flash] amp%d: receiver ready (checksum), sending\n", amp + 1);
          sendBlock();
          return;
        }
        break;

      case St::Sending:
        if (b == ACK) {
          acked = block;
          retries = 0;
          changed();
          if (block >= blocks) {
            setState(St::Eot);
            sendEot();
          } else {
            block++;
            sendBlock();
          }
          return;  // one reply per pass: anything else belongs to the next block
        }
        if (b == NAK || (b == 'C' && block == 1)) {
          if (++retries > XM_MAX_RETRIES) {
            sendCancel();
            finishTransfer(St::Failed, "block " + String(block) + " rejected " + String(XM_MAX_RETRIES) + " times");
            return;
          }
          totalRetries++;
          changed();
          sendBlock();
          return;
        }
        break;

      case St::Eot:
        if (b == ACK) {
          finishTransfer(St::Done, "");
          return;
        }
        if (b == NAK) {
          if (++retries > XM_MAX_RETRIES) {
            finishTransfer(St::Failed, "all blocks sent, but the end of transfer (EOT) was not acknowledged");
            return;
          }
          sendEot();
        }
        break;

      default:
        break;
    }
  }

  switch (state) {
    case St::Entering:
      if (now - sentAt > UP_REPLY_TIMEOUT_MS) {
        if (armed) erased = true;  // the token may have arrived: assume the worst
        finishTransfer(St::Failed, armed ? "no reply to the token: the amplifier may be in update mode now"
                                         : "no reply to UP1 (amplifier off or not connected), nothing was changed");
      }
      break;
    case St::Waiting:
      // let the web page count the waiting time
      if ((now - stateSince) / 1000 != lastTick) {
        lastTick = (now - stateSince) / 1000;
        changed();
      }
      if (cAt && now - cAt >= XM_C_QUIET_MS) {
        useCrc = true;
        block = 1;
        cAt = 0;
        setState(St::Sending);
        erased = true;
        Serial.printf("[flash] amp%d: receiver ready (CRC), sending\n", amp + 1);
        sendBlock();
      } else if (now - stateSince > XM_WAIT_START_MS) {
        finishTransfer(St::Failed, viaCat ? "no answer from the bootloader after UP1"
                                          : "no answer from the bootloader (start it with PA + BAND + POWER, then PA)");
      }
      break;
    case St::Sending:
      if (now - sentAt > XM_ACK_TIMEOUT_MS) {
        if (++retries > XM_MAX_RETRIES) {
          sendCancel();
          finishTransfer(St::Failed, "no reply to block " + String(block));
          return;
        }
        totalRetries++;
        changed();
        sendBlock();
      }
      break;
    case St::Eot:
      if (now - sentAt > XM_EOT_TIMEOUT_MS) {
        if (++retries > XM_MAX_RETRIES) {
          finishTransfer(St::Failed, "all blocks sent, but the end of transfer (EOT) was not acknowledged");
          return;
        }
        sendEot();
      }
      break;
    default:
      break;
  }
}

void statusToJson(JsonObject o) {
  o["state"] = stateName(state);
  if (amp >= 0)
    o["amp"] = amp + 1;
  else
    o["amp"] = nullptr;
  if (imageValid) {
    JsonObject im = o["image"].to<JsonObject>();
    im["name"] = imageName;
    im["size"] = imageSize;
  } else {
    o["image"] = nullptr;
  }
  o["blocks"] = blocks;
  o["acked"] = acked;
  o["progress"] = blocks ? (int)(acked * 100 / blocks) : 0;
  o["retries"] = totalRetries;
  if (state != St::Idle) {
    o["mode"] = useCrc ? "crc" : "checksum";
    o["viaCat"] = viaCat;
    if (viaCat) o["armed"] = armed;
    // the amp has no firmware now: after a failure it needs update mode by hand
    o["erased"] = erased;
  }
  if (startedAt) o["elapsed"] = ((endedAt && !busy() ? endedAt : millis()) - startedAt) / 1000;
  if (!error.isEmpty())
    o["error"] = error;
  else
    o["error"] = nullptr;
}

}  // namespace flasher
