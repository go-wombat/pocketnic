// SPDX-License-Identifier: Apache-2.0
// Lets an optional part talk to the phone without the driver knowing it, so that it is
// in the program only if somebody uses it. All of it runs in PocketNIC's task.
#pragma once
#include "pnic_link.h"

typedef struct {
    void (*session)(void);  // the phone knows nothing yet
    void (*receive)(const uint8_t *message, size_t len);
    bool (*send)(pnic_link_t *link);  // starts the next message if one is due
} pnic_extra_t;

// `extra` must stay valid for ever. Adding it again only wakes PocketNIC's task.
void pnic_extra_add(const pnic_extra_t *extra);
