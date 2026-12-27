// SPDX-License-Identifier: Apache-2.0
// The key of the one phone this board belongs to, kept apart from NimBLE's shared key
// store. Other Bluetooth code can then neither push the phone out nor overwrite its key,
// and its own keys never count as an owner.
// Use from the BLE host task only.
#pragma once
#include <stdbool.h>

#include "host/ble_hs.h"

// Reads the key from flash and makes NimBLE use this store until ble_hs_cfg changes.
void pnic_owner_install(void);
bool pnic_owner_exists(void);
bool pnic_owner_is(const ble_addr_t *peer);
void pnic_owner_forget(void);
