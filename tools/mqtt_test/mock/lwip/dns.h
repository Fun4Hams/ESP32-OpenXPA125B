#pragma once
#include <cstdint>
typedef int err_t;
enum { ERR_OK = 0, ERR_INPROGRESS = -5, ERR_VAL = -6 };
struct ip_addr { uint32_t a; };
typedef struct ip_addr ip_addr_t;
#define ip_addr_get_ip4_u32(p) ((p)->a)
typedef void (*dns_found_callback)(const char *, const ip_addr_t *, void *);
err_t dns_gethostbyname(const char *, ip_addr_t *, dns_found_callback, void *);
#define DNS_MAX_SERVERS 3
#define ip_addr_isany(p) ((p) == nullptr || (p)->a == 0)
const ip_addr_t *dns_getserver(uint8_t);
void dns_setserver(uint8_t, const ip_addr_t *);
