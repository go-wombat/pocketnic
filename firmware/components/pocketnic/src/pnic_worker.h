// SPDX-License-Identifier: Apache-2.0
// The worker task's inbox. It owns the link state; every other task only leaves a
// message here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// First byte of every item.
enum { ITEM_PDU, ITEM_OPEN, ITEM_CLOSED, ITEM_ATT, ITEM_TIMING, ITEM_STOPPED };

enum { PNIC_PDU_MAX = 244 };  // fills one LE data packet: 251 - 4 (L2CAP) - 3 (ATT)

// One sender at a time: the BLE host task, or whoever has stopped it. Returns false if
// the item does not fit. Data leaves some room for connection events.
bool pnic_worker_post(const uint8_t *item, size_t len);
void pnic_worker_wake(void);
// The same, and much is about to come from the phone: use the fast timing.
void pnic_worker_hurry(void);
