// SPDX-License-Identifier: Apache-2.0
// Lets an optional part talk to the phone without the driver knowing it, so that it is
// in the program only if somebody uses it. It runs in PocketNIC's task, except `call`.
#pragma once
#include "pnic_link.h"

typedef struct {
    void (*session)(void);  // the phone knows nothing yet
    void (*receive)(const uint8_t *message, size_t len);
    bool (*send)(pnic_link_t *link);  // starts the next message if one is due
    // Calls a function of the device, in the program's task (pnic_program.h). Returns false
    // if there is nothing to tell. May be NULL.
    bool (*call)(void);
} pnic_extra_t;

// `extra` must stay valid for ever. Adding it again only wakes PocketNIC's task.
void pnic_extra_add(const pnic_extra_t *extra);
// Program's task: one call of one part. Returns false if there was none.
bool pnic_extra_call(void);
