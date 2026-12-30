// SPDX-License-Identifier: Apache-2.0
// Asks the phone for the time. Plain C. Everything runs in PocketNIC's task.
#pragma once
#include "pnic_link.h"

enum { CLOCK_ZONE_MAX = 63 };

typedef struct {
    int64_t unix_ms;
    char zone[CLOCK_ZONE_MAX + 1];  // for the TZ variable
} pnic_clock_t;

// A session started.
void pnic_clock_session(void);
// Asks once per session and then every 12 hours. Returns true if it asked.
bool pnic_clock_send(pnic_link_t *link, uint32_t now_ms);
// Returns true if the message was the time and makes sense.
bool pnic_clock_receive(const uint8_t *message, size_t len, pnic_clock_t *out);
