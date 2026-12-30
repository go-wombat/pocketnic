// SPDX-License-Identifier: Apache-2.0
// The phone sets the clock of the device. Entirely optional.
#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Whenever the phone connects, and twice a day after that, sets the system time. Works
// without internet too. Call it once, before or after pocketnic_start().
//
// NULL: sets the TZ variable too, so that localtime_r() is right where the user is.
//
// If your program has a time zone of its own, pass a function. PocketNIC then leaves TZ
// alone and gives you the phone's zone every time, also if it is the same: a text for TZ
// such as "CET-1CEST,M3.5.0,M10.5.0/3", at most 63 characters, valid only during the call.
// It is called in the same task as on_change and on_share, so it may take its time.
esp_err_t pocketnic_time_start(void (*on_zone)(const char *zone));

#ifdef __cplusplus
}
#endif
