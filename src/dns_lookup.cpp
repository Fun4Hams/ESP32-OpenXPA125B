// SPDX-License-Identifier: GPL-3.0-or-later
#include "dns_lookup.h"
#include <lwip/dns.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>

#define DNS_LOOKUP_TIMEOUT_MS 15000

// The network may come back without a DNS server, e.g. when the router answers
// DHCP before it is fully up. Then use the one that worked last, or the router.
// lwIP task only.
static ip_addr_t lastServer;
static bool haveLastServer = false;

static bool serverMissing() {
  for (uint8_t i = 0; i < DNS_MAX_SERVERS; i++)
    if (!ip_addr_isany(dns_getserver(i))) return false;
  return true;
}

static void ensureServer() {
  if (!serverMissing()) return;
  ip_addr_t s;
  if (haveLastServer)
    s = lastServer;
  else if (netif_default && !ip_addr_isany(&netif_default->gw))
    s = netif_default->gw;
  else
    return;
  dns_setserver(0, &s);
}

static void rememberServer() {
  const ip_addr_t *s = dns_getserver(0);
  if (ip_addr_isany(s)) return;
  lastServer = *s;
  haveLastServer = true;
}

struct DnsLookup::Request {
  DnsLookup *owner;
  uint32_t gen;
  String host;
};

void DnsLookup::start(const String &host) {
  uint32_t gen = ++gen_;
  ip_ = 0;
  startMs_ = millis();
  IPAddress literal;
  if (literal.fromString(host)) {
    ip_ = (uint32_t)literal;
    state_ = Done;
    return;
  }
  state_ = Busy;
  Request *r = new Request{this, gen, host};
  if (tcpip_try_callback(run, r) != ERR_OK) {
    delete r;
    state_ = Failed;
  }
}

// lwIP task
void DnsLookup::run(void *arg) {
  Request *r = static_cast<Request *>(arg);
  ip_addr_t addr;
  ensureServer();
  err_t err = dns_gethostbyname(r->host.c_str(), &addr, found, r);
  if (err == ERR_INPROGRESS) return;  // found() follows and deletes the request
  r->owner->finish(r->gen, err == ERR_OK ? ip_addr_get_ip4_u32(&addr) : 0);
  delete r;
}

// lwIP task
void DnsLookup::found(const char *, const ip_addr_t *addr, void *arg) {
  Request *r = static_cast<Request *>(arg);
  if (addr) rememberServer();
  r->owner->finish(r->gen, addr ? ip_addr_get_ip4_u32(addr) : 0);
  delete r;
}

void DnsLookup::finish(uint32_t gen, uint32_t ip) {
  if (gen != gen_) return;
  ip_ = ip;
  state_ = ip ? Done : Failed;
}

DnsLookup::State DnsLookup::poll() {
  if (state_ == Busy && millis() - startMs_ > DNS_LOOKUP_TIMEOUT_MS) {
    ++gen_;  // a late answer does not count
    state_ = Failed;
  }
  return state_;
}

bool DnsLookup::resolve(const String &host, IPAddress &out) {
  start(host);
  while (poll() == Busy) delay(20);
  if (state_ != Done) return false;
  out = ip();
  return true;
}
