// SPDX-License-Identifier: Apache-2.0
// PocketNIC: a network interface whose uplink is a paired phone over BLE.
//
// Call pocketnic_start() after esp_netif_init(), esp_event_loop_create_default()
// and nvs_flash_init(). Ordinary sockets then use it whenever it is the default
// route; no client needs to change.
#pragma once
#include <stdbool.h>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "pnic_link.h"
#include "pocketnic_card.h"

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
    const pocketnic_card_t *card;  // name, look and settings in the phone app; NULL for none.
                                   // Must stay valid after the call
} pocketnic_config_t;

#define POCKETNIC_CONFIG_DEFAULT() {.device_name = "PktNIC", .route_prio = 10}

typedef struct {
    pnic_stats_t link;
    uint32_t tx_queue_full;       // packets refused because the send queue was full
    uint32_t tx_foreign_source;   // packets dropped: address of another interface
    uint32_t rx_queue_full;       // fragments lost on the board; should stay 0
    uint32_t rx_no_memory;        // packets dropped because lwIP had no buffer
    uint16_t att_payload, conn_interval_us_div_1250;
    esp_ip4_addr_t dns;  // the phone's DNS server, 0 while down
    bool connected, up;
    bool paired;     // a phone owns this board; no other phone can pair
    bool encrypted;  // the current connection uses that phone's key
    int last_disconnect;  // why that phone's connection ended last, as a NimBLE code such as
                          // 0x208 for a lost signal; 0 if it has not. Good for a log.
                          // link.sessions tells whether it has been back since
} pocketnic_status_t;

esp_err_t pocketnic_start(const pocketnic_config_t *config);
// Switches Bluetooth off completely, so that your program can use it for something
// else. Open connections through the phone end; Wi-Fi is not affected. The phone stays
// paired and comes back by itself after the next pocketnic_start().
// The phone's key is kept apart from other Bluetooth keys, and what your code had set
// in ble_hs_cfg is put back. Call this before deep sleep too: the phone then finds the
// board again a little sooner. If it is not there 5 seconds after a start, it is away.
// The interface and about 25 KB of memory stay, everything else is freed. Shut your own
// Bluetooth code down before you start again. Takes up to a few seconds; do not call it
// from a Bluetooth callback.
esp_err_t pocketnic_stop(void);
// Deletes the owner's key, no other Bluetooth keys, and allows the next phone to pair. Offer this only to
// someone holding the device, for example through a long button press.
esp_err_t pocketnic_forget_phone(void);
esp_netif_t *pocketnic_netif(void);
void pocketnic_get_status(pocketnic_status_t *status);

// ---- Reports ----
// Short lines that the phone app shows in its Developer mode. PocketNIC itself
// reports Bluetooth trouble, damaged or lost packets and crashes; add your own
// below. They wait while the phone is away, the newest 12 are kept, and only the
// paired phone gets them. Callable from any task, not from an interrupt.
// Never put passwords, tokens or personal data in a report.
void pocketnic_report(bool problem, const char *format, ...) __attribute__((format(printf, 2, 3)));

// How one try of a network request ended. For esp_http_client, pocketnic_http.h
// fills this in for you.
typedef struct {
    const char *url;         // only the host name is reported
    esp_err_t err;           // result of the request
    int status;              // HTTP status, 0 if there is none
    int tls_error;           // from esp_tls or esp_http_client, 0 if none
    int cert_flags;          // the same: why the certificate was rejected
    unsigned attempt, attempts;  // this try, counted from 1, and the most you will make
} pocketnic_request_t;
// Reports a failure in plain words, and a success only if it took several tries.
void pocketnic_report_request(const pocketnic_request_t *request);

// The app shows the battery next to the device's name. Measuring it is up to you: say how
// full it is, 0 to 100, and whether it is charging. Call it as often as you like, for
// example once a minute; PocketNIC sends it only when it has changed. The app
// warns the user when it gets low. From any task.
void pocketnic_set_battery(int percent, bool charging);

// Shows a notification on the phone, with the device's name above `text`: UTF-8, at most
// 160 bytes, longer ones are cut. While the phone is away the newest 4 wait for it. The
// user can switch them off, and the app holds back a device that sends too many. From
// any task, not from an interrupt. Returns ESP_ERR_INVALID_ARG if there is no text.
esp_err_t pocketnic_notify(const char *text);

// Shows something that the device measures in the app, for example
// pocketnic_set_sensor("Temperature", 23.4, "°C"). The same name again changes the value.
// Call it as often as you like; PocketNIC sends changes at most once a minute. Up to 8
// sensors, names up to 31 bytes, units up to 11. Give temperatures in °C, the app shows
// °F to those who use it. From any task, not from an interrupt.
// Returns ESP_ERR_NO_MEM for a ninth sensor, ESP_ERR_INVALID_ARG if a text is missing or
// too long or the value is not a number.
esp_err_t pocketnic_set_sensor(const char *name, float value, const char *unit);

#ifdef __cplusplus
}
#endif
