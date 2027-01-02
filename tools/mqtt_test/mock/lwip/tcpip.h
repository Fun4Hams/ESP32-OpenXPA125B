#pragma once
#include <lwip/dns.h>
inline err_t tcpip_try_callback(void (*f)(void *), void *a) { f(a); return ERR_OK; }
