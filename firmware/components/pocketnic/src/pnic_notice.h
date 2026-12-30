// SPDX-License-Identifier: Apache-2.0
// Notifications on their way to the phone. Plain C; the caller keeps two tasks from
// using it at the same time.
#pragma once
#include "pnic_link.h"

enum { NOTICE_MAX = 160, NOTICE_KEPT = 4 };

// Takes a text of at most NOTICE_MAX bytes; a longer one is cut between two characters.
// If too many wait, the oldest is dropped. Returns false for an empty text.
bool pnic_notice_add(const char *text, uint32_t now_ms);
// A session started: whatever was under way did not arrive.
void pnic_notice_session(void);
// Starts the next one if the phone has the last one. Returns true if it did.
bool pnic_notice_send(pnic_link_t *link, uint32_t now_ms);
