// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the radio CAT dialects (src/rig/rig_proto.cpp).
// Build and run: tools/rig_test/run.sh
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "rig/rig_proto.h"

using namespace rig;

struct Rec : Sink {
  std::string sent;
  uint64_t freq = 0;
  int tx = -1;
  std::string mode;
  int alive = 0;
  std::vector<std::string> log;
  void rigSend(const uint8_t *d, size_t n) override { sent.append((const char *)d, n); }
  void rigFreq(uint64_t hz) override { freq = hz; }
  void rigTx(bool on) override { tx = on; }
  void rigMode(const std::string &m) override { mode = m; }
  void rigAlive() override { alive++; }
  void rigLog(const std::string &m) override { log.push_back(m); }
};

static int fails = 0, checks = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    checks++;                                                           \
    if (!(cond)) {                                                      \
      fails++;                                                          \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
    }                                                                   \
  } while (0)

static void feed(Protocol &p, const std::string &s, uint32_t now = 0) {
  p.onData((const uint8_t *)s.data(), s.size(), now);
}
static void feedBytes(Protocol &p, std::vector<uint8_t> b, uint32_t now = 0) { p.onData(b.data(), b.size(), now); }

static void testBands() {
  CHECK(bandOfFreq(1840000) == 0);
  CHECK(bandOfFreq(3573000) == 1);
  CHECK(bandOfFreq(5357000) == 2);
  CHECK(bandOfFreq(7074000) == 3);
  CHECK(bandOfFreq(10136000) == 4);
  CHECK(bandOfFreq(14074000) == 5);
  CHECK(bandOfFreq(18100000) == 6);
  CHECK(bandOfFreq(21074000) == 7);
  CHECK(bandOfFreq(24915000) == 8);
  CHECK(bandOfFreq(28074000) == 9);
  CHECK(bandOfFreq(50313000) == 10);
  CHECK(bandOfFreq(6000000) == -1);
  CHECK(bandOfFreq(144300000) == -1);
  CHECK(dialectFromName("CIV") == Dialect::Civ);
  CHECK(dialectFromName("bogus") == Dialect::None);
}

static void testRigctld() {
  Rec r;
  Options o;
  o.pollMs = 200;
  Protocol *p = makeProtocol(Dialect::Rigctld, r, o);
  p->onConnect(1000);
  p->tick(1000);
  CHECK(r.sent == "f\n");
  feed(*p, "14074000\n", 1010);
  CHECK(r.freq == 14074000);
  CHECK(r.sent == "f\nt\n");
  feed(*p, "1\n", 1020);
  CHECK(r.tx == 1);
  r.sent.clear();
  p->tick(1100);
  CHECK(r.sent.empty());  // not before pollMs
  p->tick(1200);
  CHECK(r.sent == "f\n");
  feed(*p, "7074000.000000\n");
  CHECK(r.freq == 7074000);
  feed(*p, "RPRT -11\n");  // get_ptt not available (GQRX)
  CHECK(!r.log.empty());
  r.sent.clear();
  p->tick(1400);
  feed(*p, "3573000\n");
  CHECK(r.freq == 3573000);
  CHECK(r.sent == "f\n");  // no more t after RPRT error
  delete p;
}

static void testKenwood() {
  Rec r;
  Options o;
  Protocol *p = makeProtocol(Dialect::Kenwood, r, o);
  p->onConnect(0);
  p->tick(1000);
  CHECK(r.sent == "IF;");
  // TS-590 / K3: IF + 11 digit frequency, TX/RX at position 28
  feed(*p, std::string("IF") + "00014074000" + "     " + "+0000" + "000" + "00" + "1" + "20000000;", 1005);
  CHECK(r.freq == 14074000);
  CHECK(r.tx == 1);
  p->tick(1006);
  CHECK(r.sent == "IF;FT;");
  feed(*p, "FT1;", 1010);
  p->tick(1011);
  CHECK(r.sent == "IF;FT;");  // next cycle
  p->tick(1250);
  feed(*p, std::string("IF") + "00014074000" + "     " + "+0000" + "000" + "00" + "1" + "20000000;", 1251);
  p->tick(1252);
  feed(*p, "FT1;", 1253);
  p->tick(1254);
  CHECK(r.sent == "IF;FT;IF;FT;FB;");
  feed(*p, "FB00018100000;", 1012);
  CHECK(r.freq == 18100000);
  // AI reports
  feed(*p, "RX;");
  CHECK(r.tx == 0);
  feed(*p, "TX0;");
  CHECK(r.tx == 1);
  CHECK(r.sent.find("TX;") == std::string::npos);  // never keys a Kenwood
  delete p;

  // listen only: nothing sent, replies to the PC are parsed
  Rec l;
  o.listenOnly = true;
  p = makeProtocol(Dialect::Kenwood, l, o);
  p->onConnect(0);
  p->tick(5000);
  CHECK(l.sent.empty());
  feed(*p, "FA00007074000;IF00007074000     +00000000000000000;");
  CHECK(l.freq == 7074000);
  CHECK(l.tx == 0);
  delete p;
}

static void testYaesu() {
  Rec r;
  Options o;
  Protocol *p = makeProtocol(Dialect::Yaesu, r, o);
  p->onConnect(0);
  p->tick(1000);
  CHECK(r.sent == "FT;");
  feed(*p, "FT0;", 1001);
  p->tick(1002);
  CHECK(r.sent == "FT;FA;");
  feed(*p, "FA021074000;", 1003);
  CHECK(r.freq == 21074000);
  p->tick(1004);
  CHECK(r.sent == "FT;FA;TX;");
  feed(*p, "TX2;", 1005);
  CHECK(r.tx == 1);
  feed(*p, "TX0;", 1006);
  CHECK(r.tx == 0);
  delete p;
}

static void testCiv() {
  Rec r;
  Options o;
  o.civAddr = 0x94;
  o.pollMs = 100;
  Protocol *p = makeProtocol(Dialect::Civ, r, o);
  p->onConnect(0);
  p->tick(1000);
  CHECK(r.sent == std::string("\xFE\xFE\x94\xE0\x03\xFD", 6));
  // our own echo on the bus, then the answer: 14.074.000 Hz
  feedBytes(*p, {0xFE, 0xFE, 0x94, 0xE0, 0x03, 0xFD, 0xFE, 0xFE, 0xE0, 0x94, 0x03, 0x00, 0x40, 0x07, 0x14, 0x00, 0xFD});
  CHECK(r.freq == 14074000);
  r.sent.clear();
  p->tick(1001);
  CHECK(r.sent == std::string("\xFE\xFE\x94\xE0\x1C\x00\xFD", 7));
  feedBytes(*p, {0xFE, 0xFE, 0xE0, 0x94, 0x1C, 0x00, 0x01, 0xFD});
  CHECK(r.tx == 1);
  // transceive broadcast of a new frequency: 50.313.000
  feedBytes(*p, {0xFE, 0xFE, 0x00, 0x94, 0x00, 0x00, 0x30, 0x31, 0x50, 0x00, 0xFD});
  CHECK(r.freq == 50313000);
  // frames of another radio on the bus are ignored
  feedBytes(*p, {0xFE, 0xFE, 0x00, 0xA4, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0xFD});
  CHECK(r.freq == 50313000);
  delete p;

  // address 0: learned from the first broadcast (Xiegu, unknown address), listen only
  Rec l;
  o.civAddr = 0;
  o.listenOnly = true;
  p = makeProtocol(Dialect::Civ, l, o);
  p->onConnect(0);
  p->tick(1000);
  CHECK(l.sent.empty());
  feedBytes(*p, {0xFE, 0xFE, 0x00, 0x70, 0x00, 0x00, 0x00, 0x07, 0x07, 0x00, 0xFD});
  CHECK(l.freq == 7070000);
  // PC software keys the radio over CI-V: seen while listening
  feedBytes(*p, {0xFE, 0xFE, 0x70, 0xE0, 0x1C, 0x00, 0x01, 0xFD});
  CHECK(l.tx == 1);
  delete p;
}

static void testFt817() {
  Rec r;
  Options o;
  Protocol *p = makeProtocol(Dialect::Ft817, r, o);
  p->onConnect(0);
  p->tick(1000);
  CHECK(r.sent == std::string("\0\0\0\0\x03", 5));
  feedBytes(*p, {0x01, 0x40, 0x74, 0x00, 0x01}, 1010);  // 14.074.00 MHz USB
  CHECK(r.freq == 14074000);
  CHECK(r.mode == "USB");
  CHECK(r.sent == std::string("\0\0\0\0\x03\0\0\0\0\xF7", 10));
  feedBytes(*p, {0xFF}, 1020);
  CHECK(r.tx == 0);
  p->tick(1300);
  feedBytes(*p, {0x00, 0x70, 0x40, 0x00, 0x00}, 1310);
  CHECK(r.freq == 7040000);
  feedBytes(*p, {0x05}, 1320);  // bit 7 clear: transmitting
  CHECK(r.tx == 1);
  delete p;
}

static void testFlex() {
  Rec r;
  Options o;
  o.channel = -1;
  Protocol *p = makeProtocol(Dialect::Flex, r, o);
  p->onConnect(0);
  CHECK(r.sent.find("C1|sub slice all\n") == 0);
  CHECK(r.sent.find("sub tx all") != std::string::npos);
  feed(*p, "V1.4.0.0\nH5A3C2B1F\n");
  feed(*p, "S5A3C2B1F|slice 0 in_use=1 RF_frequency=7.074000 tx=0 mode=DIGU\n");
  CHECK(r.freq == 0);  // not the TX slice
  feed(*p, "S5A3C2B1F|slice 1 in_use=1 RF_frequency=14.225000 tx=1 mode=USB\n");
  CHECK(r.freq == 14225000);
  CHECK(r.mode == "USB");
  feed(*p, "S0|interlock tx_client_handle=0x5A3C2B1F state=PTT_REQUESTED source=SW tx_allowed=1\n");
  CHECK(r.tx == 1);
  feed(*p, "S0|interlock state=TRANSMITTING source=SW\nS0|interlock state=READY\n");
  CHECK(r.tx == 0);
  feed(*p, "S5A3C2B1F|slice 1 RF_frequency=14.230500\n");
  CHECK(r.freq == 14230500);
  delete p;
}

static std::string serverFrame(const std::string &payload) {
  std::string f;
  f += (char)0x81;
  if (payload.size() < 126) {
    f += (char)payload.size();
  } else {
    f += (char)126;
    f += (char)(payload.size() >> 8);
    f += (char)(payload.size() & 0xFF);
  }
  return f + payload;
}

static void testTci() {
  Rec r;
  Options o;
  Protocol *p = makeProtocol(Dialect::Tci, r, o, "sdr.local", 40001);
  p->onConnect(0);
  CHECK(r.sent.find("GET / HTTP/1.1\r\nHost: sdr.local:40001\r\n") == 0);
  CHECK(r.sent.find("Upgrade: websocket") != std::string::npos);
  r.sent.clear();
  std::string in = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n";
  in += serverFrame("protocol:ExpertSDR3,1.9;device:SunSDR2PRO;vfo:0,0,7074000;vfo:1,0,14074000;");
  in += serverFrame("modulation:0,usb;trx:0,false;ready;");
  feed(*p, in.substr(0, 40));  // split anywhere
  feed(*p, in.substr(40));
  CHECK(r.freq == 7074000);
  CHECK(r.tx == 0);
  CHECK(r.mode == "USB");
  feed(*p, serverFrame("vfo:0,1,7080000;split_enable:0,true;"));
  CHECK(r.freq == 7080000);
  feed(*p, serverFrame("tune:0,true;"));
  CHECK(r.tx == 1);
  feed(*p, serverFrame("tune:0,false;trx:1,true;"));
  CHECK(r.tx == 0);  // receiver 1 transmitting is not ours
  // ping is answered with a masked pong
  feed(*p, std::string("\x89\x02hi", 4));
  CHECK(r.sent.size() == 2 + 4 + 2 && (uint8_t)r.sent[0] == 0x8A && (uint8_t)r.sent[1] == 0x82);
  // a long message (16 bit length)
  std::string big = "vfo:0,0,21074000;" + std::string(300, ' ');
  feed(*p, serverFrame(big));
  CHECK(r.freq == 21074000 || r.freq == 7080000);  // split still on: TX VFO 7.080
  delete p;

  // refused upgrade
  Rec q;
  p = makeProtocol(Dialect::Tci, q, o, "x", 1);
  p->onConnect(0);
  feed(*p, "HTTP/1.1 404 Not Found\r\n\r\n");
  CHECK(!q.log.empty());
  delete p;
}

static void testN1mm() {
  Rec r;
  Options o;
  o.channel = 1;
  Protocol *p = makeProtocol(Dialect::N1mm, r, o);
  std::string x =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<RadioInfo>\r\n<app>N1MM</app>\r\n<StationName>PC1</StationName>"
      "<RadioNr>1</RadioNr><Freq>1407400</Freq><TXFreq>1407400</TXFreq><Mode>USB</Mode>"
      "<IsTransmitting>True</IsTransmitting></RadioInfo>";
  p->onDatagram((const uint8_t *)x.data(), x.size(), 0);
  CHECK(r.freq == 14074000);
  CHECK(r.tx == 1);
  CHECK(r.mode == "USB");
  std::string y = "<RadioInfo><RadioNr>2</RadioNr><Freq>702500</Freq></RadioInfo>";
  p->onDatagram((const uint8_t *)y.data(), y.size(), 0);
  CHECK(r.freq == 14074000);  // radio 2 ignored
  std::string z = "<RadioInfo><RadioNr>1</RadioNr><Freq>702500</Freq><TXFreq>0</TXFreq><IsTransmitting>False</IsTransmitting></RadioInfo>";
  p->onDatagram((const uint8_t *)z.data(), z.size(), 0);
  CHECK(r.freq == 7025000);
  CHECK(r.tx == 0);
  delete p;
}

int main() {
  testBands();
  testRigctld();
  testKenwood();
  testYaesu();
  testCiv();
  testFt817();
  testFlex();
  testTci();
  testN1mm();
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
