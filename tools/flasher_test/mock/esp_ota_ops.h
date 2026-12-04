// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/flasher_test.
#pragma once
#include <esp_partition.h>
inline const esp_partition_t *esp_ota_get_next_update_partition(const void *) { static esp_partition_t p{1920 * 1024}; return &p; }
