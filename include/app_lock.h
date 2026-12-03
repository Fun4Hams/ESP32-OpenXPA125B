// SPDX-License-Identifier: GPL-3.0-or-later
// One lock for the amplifier ports. The web server runs in its own task
// (AsyncTCP), the CAT driver and MQTT run in loop(): everything that touches
// a CatPort or its state takes this lock.
#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

class AppLock {
 public:
  AppLock() { xSemaphoreTakeRecursive(handle(), portMAX_DELAY); }
  ~AppLock() { xSemaphoreGiveRecursive(handle()); }
  AppLock(const AppLock &) = delete;
  AppLock &operator=(const AppLock &) = delete;

 private:
  static SemaphoreHandle_t handle() {
    static SemaphoreHandle_t h = xSemaphoreCreateRecursiveMutex();
    return h;
  }
};
