// SPDX-License-Identifier: GPL-3.0-or-later
// Host test: run the bridge's XMODEM sender (src/xpa_flasher.cpp) against the
// Python emulator's bootloader over a pseudo terminal.
#include "xpa_flasher.h"
#include <amps.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <fstream>
#include <iterator>
#include <poll.h>
SerialLog Serial;
Amps amps;
std::vector<uint8_t> g_flash;
int HardwareSerial::available() {
  if (peeked >= 0) return 1;
  uint8_t b; if (::read(fd, &b, 1) == 1) { peeked = b; return 1; } return 0; }
int HardwareSerial::read() { int b = peeked; peeked = -1; return b; }
size_t HardwareSerial::write(const uint8_t *b, size_t n) {
  size_t done = 0; while (done < n) { ssize_t w = ::write(fd, b + done, n - done); if (w > 0) done += w; else usleep(1000); } return n; }
int main(int argc, char **argv) {
  HardwareSerial hs; hs.fd = open(argv[1], O_RDWR | O_NOCTTY | O_NONBLOCK);
  termios t; tcgetattr(hs.fd, &t); cfmakeraw(&t); tcsetattr(hs.fd, TCSANOW, &t);
  amps.port.s = &hs;
  std::ifstream f(argv[2], std::ios::binary);
  std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), {});
  String err;
  if (!flasher::uploadBegin(err)) { printf("begin: %s\n", err.c_str()); return 1; }
  for (size_t off = 0; off < img.size(); off += 1460) {  // TCP sized chunks like the web upload
    size_t n = std::min<size_t>(1460, img.size() - off);
    if (!flasher::uploadWrite(off, &img[off], n, err)) { printf("write: %s\n", err.c_str()); return 1; }
  }
  if (!flasher::uploadEnd(argv[2], img.size(), err)) { printf("end: %s\n", err.c_str()); return 2; }
  if (!flasher::start(0, argc > 3, err)) { printf("start: %s\n", err.c_str()); return 1; }
  uint32_t v = 0;
  while (true) {
    flasher::loop();
    if (flasher::version() != v) {
      v = flasher::version();
      JsonDocument d; flasher::statusToJson(d.to<JsonObject>());
      static std::string last; std::string st = d["state"].as<std::string>();
      if (st != last || d["acked"].as<int>() % 100 == 0) { serializeJson(d, std::cout); printf("\n"); last = st; }
    }
    if (!flasher::busy() && flasher::version() > 3) break;
    usleep(200);
  }
  JsonDocument d; flasher::statusToJson(d.to<JsonObject>()); serializeJson(d, std::cout); printf("\n");
  return d["state"] == "done" ? 0 : 3;
}
