// SPDX-License-Identifier: Apache-2.0
// Sends a request to the phone and waits for its answer.
#pragma once
#include "esp_err.h"
#include "pnic_ask.h"

// `len` is the length of the answer in `out`, 0 after an error.
esp_err_t pnic_ask(const pnic_request_t *r, uint32_t timeout_ms, void *out, size_t size, size_t *len);
