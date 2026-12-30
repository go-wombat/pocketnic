// SPDX-License-Identifier: Apache-2.0
// Calls the device's own functions (on_change, on_share, on_zone) in a task of their own, so that
// they may take their time and use the network: the worker task keeps the packets moving.
#pragma once
#include <stdbool.h>

#include "pocketnic_card.h"

// Creates the task if this card has a function to call. Returns false without memory.
bool pnic_program_start(const pocketnic_card_t *card);
// Creates the task for a function outside the card. Returns false without memory.
bool pnic_program_need(void);
// Something may be waiting for the program. Worker task.
void pnic_program_wake(void);
// Is this the program's own call?
bool pnic_program_is_caller(void);
// Waits until the program has seen everything that arrived. Nothing new may arrive.
void pnic_program_finish(void);
