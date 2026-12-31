// SPDX-License-Identifier: Apache-2.0
// Sends a request to the phone and waits for its answer.
#pragma once
#include "esp_err.h"
#include "pnic_ask.h"
#include "pnic_link.h"

// `len` is the length of the answer in `out`, 0 after an error.
esp_err_t pnic_ask(const pnic_request_t *r, uint32_t timeout_ms, void *out, size_t size, size_t *len);

// The same, but calls `meanwhile` once the request is on its way. The time begins when it
// returns; if it returns false, nobody waits for the answer.
esp_err_t pnic_ask_with(const pnic_request_t *r, uint32_t timeout_ms, void *out, size_t size, size_t *len,
                        bool (*meanwhile)(void *context), void *context);
// For `meanwhile`: the answer is already here.
bool pnic_ask_is_over(void);
// Worker task: the phone has the request and still has to answer it.
bool pnic_ask_is_delivered(const pnic_link_t *link);
