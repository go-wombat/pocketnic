// SPDX-License-Identifier: Apache-2.0
// PocketNIC: a network interface whose uplink is a paired phone over BLE.
//
// Call pocketnic_start() after esp_netif_init(), esp_event_loop_create_default()
// and nvs_flash_init(). Ordinary sockets then use it whenever it is the default
// route; no client needs to change.
#pragma once
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "pnic_link.h"

#ifdef __cplusplus
extern "C" {
#endif

ESP_EVENT_DECLARE_BASE(POCKETNIC_EVENT);
typedef enum {
    POCKETNIC_EVENT_UP,    // the interface has an address and the phone has a network
    POCKETNIC_EVENT_DOWN,
} pocketnic_event_t;

typedef struct {
    const char *device_name;  // BLE name, at most 8 bytes to fit the advertisement
    int route_prio;           // higher wins; ESP-IDF uses 100 for Wi-Fi, 50 for Ethernet
} pocketnic_config_t;

#define POCKETNIC_CONFIG_DEFAULT() {.device_name = "PktNIC", .route_prio = 10}

typedef struct {
    pnic_stats_t link;
    uint32_t tx_queue_full;       // packets refused because the send queue was full
    uint32_t tx_foreign_source;   // packets dropped: address of another interface
    uint32_t rx_queue_full;       // fragments lost on the board; should stay 0
    uint32_t rx_no_memory;        // packets dropped because lwIP had no buffer
    uint16_t att_payload, conn_interval_us_div_1250;
    bool connected, up;
    bool paired;     // a phone owns this board; no other phone can pair
    bool encrypted;  // the current connection uses that phone's key
} pocketnic_status_t;

esp_err_t pocketnic_start(const pocketnic_config_t *config);
// Deletes the owner's keys and allows the next phone to pair. Offer this only to
// someone holding the device, for example through a long button press.
esp_err_t pocketnic_forget_phone(void);
esp_netif_t *pocketnic_netif(void);
void pocketnic_get_status(pocketnic_status_t *status);

#ifdef __cplusplus
}
#endif
