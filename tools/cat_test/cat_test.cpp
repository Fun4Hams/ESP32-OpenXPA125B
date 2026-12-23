// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the network keying in src/cat/cat_port.cpp (TX1 repeat, TX
// keep-alive, the amp's timeout as watchdog) against tools/xpa_emulator.py.
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include "cat/cat_port.h"

HardwareSerial Serial, Serial1, Serial2;
int HardwareSerial::available() {
  pollfd p{fd, POLLIN, 0};
  return ::poll(&p, 1, 0) > 0 && (p.revents & POLLIN) ? 1 : 0;
}
int HardwareSerial::read() {
  uint8_t b;
  return ::read(fd, &b, 1) == 1 ? b : -1;
}
void HardwareSerial::print(const String &s) {
  if (::write(fd, s.data(), s.size()) != (ssize_t)s.size()) perror("write");
}

static CatPort port(0);
static int fails = 0;

static void run(uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    port.loop();
    usleep(1000);
  }
}
static void check(bool ok, const char *what) {
  printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) fails++;
}
static bool keyed() { return port.state().ptt == 1; }
static void release() {
  port.send("TX0;");
  run(600);
}

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  Serial1.fd = open(argv[1], O_RDWR | O_NOCTTY);
  if (Serial1.fd < 0) { perror(argv[1]); return 2; }
  termios t;
  tcgetattr(Serial1.fd, &t);
  cfmakeraw(&t);
  tcsetattr(Serial1.fd, TCSANOW, &t);

  port.begin(1, 1, 2, 100);
  run(1000);
  check(port.state().online, "emulator online");

  // RA has the longest reply of all commands
  CatResult ra{CatStatus::Disabled, "", "", ""};
  port.send("ra;", [&](const CatResult &r) { ra = r; });
  run(500);
  check(ra.status == CatStatus::Ok && ra.reply.length() == 62 && port.state().rawValid,
        "RA: the 62 character reply is accepted");

  port.send("TO3;");  // the amp drops a TX1 after 3 s
  run(300);
  check(port.state().txTimeout == 3, "timeout set to 3 s");

  port.send("TX1;");
  run(4500);
  check(keyed() && port.txHold(), "keep-alive on: one TX1 stays keyed past the timeout");
  port.setTxKeepAlive(false);
  check(!port.txHold(), "keep-alive switched off while keyed: hold ends");
  run(3600);
  check(!keyed(), "... and the amp releases by its timeout");

  port.send("TX1;");
  run(2000);
  check(keyed() && !port.txHold(), "keep-alive off: TX1 keys");
  run(1700);
  check(!keyed(), "... and releases without a repeat (watchdog)");

  bool all = true;
  for (int k = 0; k < 5; k++) {
    port.send("TX1;");
    run(1000);
    all = all && keyed();
  }
  check(all, "keep-alive off: the application's own repeats keep it keyed");
  release();
  check(!keyed(), "TX0 releases at once");

  port.send("TX1;", nullptr, true, TxSource::Radio);
  run(4500);
  check(keyed() && port.txHold(), "keep-alive off: PTT follow is still held by the bridge");
  release();
  check(!keyed() && !port.txHold(), "TX0 releases PTT follow");
  run(2500);
  check(!keyed(), "no TX1 after the release");

  port.setTxKeepAlive(true);
  port.send("TX1;");
  run(3600);
  check(keyed() && port.txHold(), "keep-alive on again: TX1 is held");
  release();
  check(!keyed(), "released");
  printf(fails ? "%d failed\n" : "all passed\n", fails);
  return fails ? 1 : 0;
}
