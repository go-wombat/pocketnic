// SPDX-License-Identifier: Apache-2.0
// Turns the device's card into messages and the phone's wishes into calls. Plain C;
// only pnic_card_set_value() may be called from another task.
#pragma once
#include <stdbool.h>

#include "pnic_link.h"
#include "pocketnic_card.h"

enum { PNIC_CARD_MAX = 2048 };  // bytes of the longest message

// Returns false if something is missing or too long. NULL: no card.
bool pnic_card_init(const pocketnic_card_t *card);
// A session started: the phone knows nothing yet.
void pnic_card_session(void);
void pnic_card_receive(const uint8_t *message, size_t len);
// Starts the next message if one is due. Returns true if it did.
bool pnic_card_send(pnic_link_t *link);
// Returns false if there is no such setting.
bool pnic_card_set_value(size_t index, int32_t value);
