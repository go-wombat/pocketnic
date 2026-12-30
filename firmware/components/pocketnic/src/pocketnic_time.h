// SPDX-License-Identifier: Apache-2.0
// The phone sets the clock of the device. Entirely optional.
#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Whenever the phone connects, and twice a day after that, sets the system time and the
// TZ variable, so that time() and localtime_r() are right where the user is. Works
// without internet too. Call it once, before or after pocketnic_start().
esp_err_t pocketnic_time_start(void);

#ifdef __cplusplus
}
#endif
