#pragma once
#include <IPAddress.h>
struct NetMock { bool up = true; bool connected() { return up; } IPAddress ip() { return IPAddress(); } };
extern NetMock net;
