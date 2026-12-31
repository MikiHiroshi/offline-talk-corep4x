#pragma once
// ESP-IDF 用の置き換え: 元は Arduino.h の micros() と constrain() を使っていた
#include <algorithm>
#include <esp_timer.h>
#include <sdkconfig.h>
#include "dsps_fft2r.h"
static inline unsigned micros() { return (unsigned)esp_timer_get_time(); }
template <class T> static inline T constrain(T x, T lo, T hi) { return std::max(lo, std::min(x, hi)); }
