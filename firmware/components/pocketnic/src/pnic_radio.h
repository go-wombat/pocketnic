// SPDX-License-Identifier: Apache-2.0
// The Bluetooth side: advertising, pairing, the GATT service and connection timing.
//
// Security: the board belongs to the first phone that pairs with it (LE Secure
// Connections). From then on it refuses to pair with anyone else, and it carries
// data only over a link encrypted with that phone's stored key.
#pragma once
#include <stdbool.h>

#include "pocketnic.h"

// ---- One caller at a time: the public API ----

// `name` must stay valid until pnic_radio_free().
esp_err_t pnic_radio_start(const char *name);
// Ends the connection and the BLE host task. Then make sure that the worker no longer
// uses the functions below, and call pnic_radio_free().
esp_err_t pnic_radio_halt(void);
esp_err_t pnic_radio_free(void);
bool pnic_radio_running(void);
esp_err_t pnic_radio_forget(void);
void pnic_radio_status(pocketnic_status_t *out);

// Speech from the phone goes past the worker. `take` runs in the Bluetooth task.
void pnic_radio_on_voice(void (*take)(const uint8_t *pdu, size_t len));

// ---- Worker task ----

bool pnic_radio_connected(void);
// Returns false if the radio has no room now; try again shortly.
bool pnic_radio_send(const uint8_t *pdu, size_t len);
// The connection has the slow timing.
bool pnic_radio_is_slow(void);
// Asks the phone for fast or slow timing. The answer arrives as ITEM_TIMING.
bool pnic_radio_ask(bool fast);
void pnic_radio_session_changed(void);
// Another app or phone must not be able to occupy the board by just connecting.
void pnic_radio_drop_silent_phone(void);
// Phones cannot find the board, because advertising did not start or was ended.
bool pnic_radio_unseen(void);
// Tries again. Call it about once a second meanwhile.
void pnic_radio_be_seen(void);
