// SPDX-License-Identifier: Apache-2.0
// Home Wi-Fi, chosen in the phone app: for devices without a screen or keys. Entirely
// optional. Without this call the app shows no Wi-Fi, and nothing of it is in your
// program. Do not use it if your program manages Wi-Fi itself.
#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Starts Wi-Fi as a station and joins the network that the user has chosen, if any. It
// comes back to it by itself, looking less and less often while the device is away.
// The network and its password are kept in NVS, which is only secret if you turn on NVS
// or flash encryption. Needs NVS, esp_netif and the default event loop, like
// pocketnic_start(); the order of the two does not matter. Call it once.
esp_err_t pocketnic_wifi_start(void);

#ifdef __cplusplus
}
#endif
