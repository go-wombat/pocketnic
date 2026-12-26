// SPDX-License-Identifier: Apache-2.0
// Optional: chooses between Ethernet, Wi-Fi and the phone, and leaves an interface
// that is connected but has no internet.
//
// ESP-IDF alone only looks at which interfaces are up. This also opens a TCP
// connection to a server of your choice now and then, through each interface that
// is preferred over another one. Nothing is checked while there is no alternative.
//
// An interface that comes up while another one works must pass one check first. If
// name lookups fail on the current one, leaving it takes about 25 s with 3 failures.
//
// The order comes from each interface's route priority. ESP-IDF puts Wi-Fi (100)
// above Ethernet (50); call esp_netif_set_route_prio() to change that.
// Set CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y, or name lookups may keep using
// the DNS server of the previous interface.
//
// Only new connections move. Open ones stay on their interface until they fail.
// A login page that answers every connection looks like a working network.
#pragma once
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *host;      // a server your device needs anyway; name or address
    uint16_t port;
    uint16_t interval_s;   // between checks while all is well
    uint8_t failures;      // in a row, before an interface is left
    uint8_t successes;     // in a row, before it is used again
} pocketnic_route_config_t;

#define POCKETNIC_ROUTE_CONFIG(h, p) {.host = (h), .port = (p), .interval_s = 30, .failures = 3, .successes = 3}

// Call after pocketnic_start(). Call again to change the settings. From then on
// this decides the default interface; do not use esp_netif_set_default_netif().
esp_err_t pocketnic_route_start(const pocketnic_route_config_t *config);

#ifdef __cplusplus
}
#endif
