// SPDX-License-Identifier: GPL-3.0-or-later
// Runs one radio dialect of the bridge (src/rig/rig_proto.cpp) over a real
// TCP connection (or UDP port for n1mm) on the host and prints every change.
// Used by run.sh against tools/rig_sim.py; also handy against a real rigctld,
// SDR++, Thetis or a FlexRadio:
//   rig_probe <dialect> <host> <port> [seconds] [civ address hex]
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "rig/rig_proto.h"

using namespace rig;

static uint32_t ms() {
  static auto t0 = std::chrono::steady_clock::now();
  return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

struct Out : Sink {
  int fd = -1;
  uint64_t freq = 0;
  int tx = -1;
  std::string mode;
  void rigSend(const uint8_t *d, size_t n) override {
    if (fd >= 0 && write(fd, d, n) < 0) perror("write");
  }
  void rigFreq(uint64_t hz) override {
    if (hz != freq) printf("%6u freq %llu band %d\n", ms(), (unsigned long long)hz, bandOfFreq(hz));
    freq = hz;
    fflush(stdout);
  }
  void rigTx(bool on) override {
    if (on != tx) printf("%6u tx %d\n", ms(), on);
    tx = on;
    fflush(stdout);
  }
  void rigMode(const std::string &m) override {
    if (m != mode) printf("%6u mode %s\n", ms(), m.c_str());
    mode = m;
  }
  void rigAlive() override {}
  void rigLog(const std::string &m) override { printf("%6u log %s\n", ms(), m.c_str()); }
};

int main(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "usage: %s <dialect> <host> <port> [seconds] [civ address hex]\n", argv[0]);
    return 2;
  }
  Dialect d = dialectFromName(argv[1]);
  if (d == Dialect::None || d == Dialect::External) {
    fprintf(stderr, "unknown dialect %s\n", argv[1]);
    return 2;
  }
  int port = atoi(argv[3]);
  uint32_t secs = argc > 4 ? atoi(argv[4]) : 10;
  Options o;
  o.pollMs = 100;
  o.channel = d == Dialect::Flex ? -1 : d == Dialect::N1mm ? 1 : 0;
  if (argc > 5) o.civAddr = (uint8_t)strtoul(argv[5], nullptr, 16);
  Out out;
  Protocol *p = makeProtocol(d, out, o, argv[2], port);

  int fd;
  if (d == Dialect::N1mm) {
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (sockaddr *)&a, sizeof(a)) < 0) {
      perror("bind");
      return 1;
    }
  } else {
    addrinfo hints{}, *res;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(argv[2], argv[3], &hints, &res)) {
      fprintf(stderr, "cannot resolve %s\n", argv[2]);
      return 1;
    }
    fd = socket(res->ai_family, SOCK_STREAM, 0);
    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
      perror("connect");
      return 1;
    }
    freeaddrinfo(res);
    out.fd = fd;
    p->onConnect(ms());
  }
  uint8_t buf[4096];
  while (ms() < secs * 1000) {
    pollfd pf{fd, POLLIN, 0};
    if (poll(&pf, 1, 5) > 0) {
      ssize_t n = d == Dialect::N1mm ? recv(fd, buf, sizeof(buf), 0) : read(fd, buf, sizeof(buf));
      if (n <= 0) {
        printf("%6u closed\n", ms());
        break;
      }
      if (d == Dialect::N1mm)
        p->onDatagram(buf, n, ms());
      else
        p->onData(buf, n, ms());
    }
    p->tick(ms());
  }
  delete p;
  close(fd);
  return 0;
}
