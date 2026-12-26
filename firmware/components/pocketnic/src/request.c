// SPDX-License-Identifier: Apache-2.0
// Turns a failed request into one plain line for the app's Developer mode.
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_http_client.h"
#include "esp_tls_errors.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509.h"
#include "pocketnic.h"

// Without the path and any user name, because both can hold secrets.
static int host_of(const char *url, const char **host)
{
    const char *p = url ? strstr(url, "://") : NULL;
    p = p ? p + 3 : url ? url : "request";
    size_t n = strcspn(p, "/?#");
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '@') {
            p += i + 1;
            n -= i + 1;
            i = -1;
        }
    }
    *host = p;
    return n > 60 ? 60 : n;
}

static const char *certificate_problem(int flags)
{
    if (time(NULL) < 1735689600) {  // 2025-01-01: this chip starts in 1970
        return "certificate check failed because the device's clock is not set";
    }
    return flags & MBEDTLS_X509_BADCERT_EXPIRED       ? "the server's certificate has expired"
           : flags & MBEDTLS_X509_BADCERT_FUTURE      ? "the server's certificate is not valid yet"
           : flags & MBEDTLS_X509_BADCERT_CN_MISMATCH ? "the certificate belongs to another server"
           : flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED ? "the certificate's issuer is not trusted"
                                                      : "certificate rejected: expired, wrong name or unknown issuer";
}

static const char *cause(const pocketnic_request_t *r)
{
    int tls = r->tls_error < 0 ? r->tls_error : -r->tls_error;
    if (r->cert_flags || tls == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
        return certificate_problem(r->cert_flags);
    }
    switch (tls) {
    case MBEDTLS_ERR_SSL_INVALID_MAC: return "damaged data on the secure connection";
    case MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE: return "the server refused the secure connection";
    case MBEDTLS_ERR_SSL_ALLOC_FAILED: return "not enough memory for a secure connection";
    }
    switch (r->err) {
    case ESP_ERR_NO_MEM: return "not enough memory";
    case ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME: return "server name not found";
    case ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST: return "could not connect";
    case ESP_ERR_TIMEOUT:
    case ESP_ERR_HTTP_EAGAIN:
    case ESP_ERR_HTTP_READ_TIMEOUT:
    case ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT:
    case ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT: return "no answer in time";
    case ESP_ERR_HTTP_INCOMPLETE_DATA: return "incomplete data: the answer was cut off";
    case ESP_ERR_HTTP_CONNECTION_CLOSED:
    case ESP_ERR_ESP_TLS_TCP_CLOSED_FIN: return "the server closed the connection";
    }
    return "request failed";
}

void pocketnic_report_request(const pocketnic_request_t *r)
{
    const char *host;
    int n = host_of(r->url, &host);
    bool failed = r->err != ESP_OK || r->status >= 400;
    if (!failed) {
        if (r->attempt > 1) {
            pocketnic_report(false, "%.*s: worked on attempt %u", n, host, r->attempt);
        }
        return;
    }
    char tries[40] = "";
    if (r->attempts > 1) {
        snprintf(tries, sizeof(tries), ", attempt %u of %u%s", r->attempt, r->attempts,
                 r->attempt < r->attempts ? "" : ", giving up");
    }
    if (r->err == ESP_OK) {
        pocketnic_report(true, "%.*s: HTTP error %d%s", n, host, r->status, tries);
    } else {
        pocketnic_report(true, "%.*s: %s (%s)%s", n, host, cause(r), esp_err_to_name(r->err), tries);
    }
}
