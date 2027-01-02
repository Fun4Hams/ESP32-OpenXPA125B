#pragma once
#include <lwip/dns.h>
struct netif { ip_addr_t gw; };
extern struct netif *netif_default;
