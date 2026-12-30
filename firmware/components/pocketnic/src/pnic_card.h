// SPDX-License-Identifier: Apache-2.0
// Turns the device's card into messages and the phone's wishes into calls. Plain C.
// Everything belongs to the worker task, except where noted.
#pragma once
#include <stdbool.h>

#include "pnic_link.h"
#include "pocketnic_card.h"

enum { PNIC_CARD_MAX = 2048 };  // bytes of the longest message

// Returns false if something is missing or too long. NULL: no card.
bool pnic_card_init(const pocketnic_card_t *card);
// A session started: the phone knows nothing yet.
void pnic_card_session(void);
// Only remembers what the phone wants. For the same setting the newest wish counts.
void pnic_card_receive(const uint8_t *message, size_t len);
// Carries out one wish, in the program's task (pnic_program.h). Returns false if there is
// none, or if the phone has to hear about a refusal first.
bool pnic_card_call(void);
// Starts the next message if one is due. Returns true if it did.
bool pnic_card_send(pnic_link_t *link);
// From any task. Returns false if there is no such setting.
bool pnic_card_set_value(size_t index, int32_t value);
