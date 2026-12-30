// SPDX-License-Identifier: Apache-2.0
// Tells the phone about the device's battery. Plain C.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "pnic_link.h"

// From any task. Returns true if there is something to send now. Small changes wait,
// so that a program may call this as often as it likes.
bool pnic_battery_set(int percent, bool charging, uint32_t now_ms);

// ---- Worker task ----
// A session started: the phone knows nothing yet.
void pnic_battery_session(void);
// Starts the message if one is due. Returns true if it did.
bool pnic_battery_send(pnic_link_t *link);
