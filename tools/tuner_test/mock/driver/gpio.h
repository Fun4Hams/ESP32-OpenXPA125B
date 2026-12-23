// SPDX-License-Identifier: GPL-3.0-or-later
// Host mock for tools/tuner_test.
#pragma once
#define GPIO_IS_VALID_GPIO(p) ((p) >= 0 && (p) < 40)
#define GPIO_IS_VALID_OUTPUT_GPIO(p) ((p) >= 0 && (p) < 34)
