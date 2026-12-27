// SPDX-License-Identifier: Apache-2.0
// One line after esp_http_client_perform() to see failed requests in the app:
//
//     esp_err_t err = esp_http_client_perform(client);
//     pocketnic_report_http(client, err, attempt, attempts);
//
// A separate header, because it needs esp_http_client in your component's REQUIRES.
#pragma once
#include "esp_http_client.h"
#include "pocketnic.h"

#ifdef __cplusplus
extern "C" {
#endif

// `attempt` counts from 1; use 1, 1 if you do not retry. Clears the client's last
// TLS error, so read that before if you need it.
static inline void pocketnic_report_http(esp_http_client_handle_t client, esp_err_t err, unsigned attempt, unsigned attempts)
{
    char url[128] = "";
    pocketnic_request_t r = {.url = url, .err = err, .attempt = attempt, .attempts = attempts};
    if (client) {
        esp_http_client_get_url(client, url, sizeof(url));
        r.status = esp_http_client_get_status_code(client);
        esp_err_t cause = esp_http_client_get_and_clear_last_tls_error(client, &r.tls_error, &r.cert_flags);
        if (err == ESP_ERR_HTTP_CONNECT && cause != ESP_OK && cause != ESP_FAIL) {
            r.err = cause;  // says more than "could not connect"
        }
    }
    pocketnic_report_request(&r);
}

#ifdef __cplusplus
}
#endif
