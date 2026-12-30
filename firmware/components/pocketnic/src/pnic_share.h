// SPDX-License-Identifier: Apache-2.0
// Receives what the user shares with the device from another app. It comes from a helper
// of the phone app, which has no session. Its pieces are collected right in the BLE host
// task, so that the answer to a write means that the piece is really here.
//
// Plain C. Memory is taken only while something arrives.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pocketnic_card.h"

// Also the phone's error codes, from the range that Bluetooth leaves to applications.
typedef enum {
    PNIC_SHARE_OK = 0,
    PNIC_SHARE_BUSY = 0x80,       // the program has not finished with the last one
    PNIC_SHARE_NO_MEMORY = 0x81,
    PNIC_SHARE_REFUSED = 0x82,    // not wanted, or too long
    PNIC_SHARE_GAP = 0x83,        // a piece is missing: start again
} pnic_share_result_t;

// Nothing may arrive or be delivered meanwhile. NULL: nothing is accepted.
void pnic_share_init(const pocketnic_share_t *share);
// Writes the content of the card's record. Returns its length, or 0 if something is wrong.
size_t pnic_share_describe(const pocketnic_share_t *share, uint8_t *to, size_t room);

// ---- BLE host task ----
bool pnic_share_owns(const uint8_t *pdu, size_t len);
pnic_share_result_t pnic_share_receive(const uint8_t *pdu, size_t len);
// The phone is gone: forgets a part that will not be completed.
void pnic_share_closed(void);

// ---- Worker task ----
// Did anything arrive since the last call?
bool pnic_share_moved(void);
// Hands a complete one to the program.
void pnic_share_deliver(void);
