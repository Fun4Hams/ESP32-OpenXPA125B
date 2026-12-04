// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/flasher_test.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
typedef int esp_err_t;
#define ESP_OK 0
struct esp_partition_t { uint32_t size; };
extern std::vector<uint8_t> g_flash;
inline esp_err_t esp_partition_erase_range(const esp_partition_t *, size_t off, size_t n) {
  if (off % 4096 || n % 4096) return 1; if (g_flash.size() < off + n) g_flash.resize(off + n); memset(&g_flash[off], 0xFF, n); return 0; }
inline esp_err_t esp_partition_write(const esp_partition_t *, size_t off, const void *d, size_t n) {
  if (off + n > g_flash.size()) return 1; memcpy(&g_flash[off], d, n); return 0; }
inline esp_err_t esp_partition_read(const esp_partition_t *, size_t off, void *d, size_t n) {
  if (off + n > g_flash.size()) return 1; memcpy(d, &g_flash[off], n); return 0; }
