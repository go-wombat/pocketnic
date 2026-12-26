// SPDX-License-Identifier: Apache-2.0
// Lines for the app's Developer mode: a small queue that any task may fill and the
// PocketNIC worker empties.
#include "report.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/queue.h"
#include "host/ble_hs.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509.h"
#include "pocketnic.h"

enum { KEPT = 12, TEXT = 160 };

typedef struct {
    int64_t at_us;
    bool problem;
    uint8_t len;
    char text[TEXT];
} line_t;

static QueueHandle_t queue;
static TaskHandle_t task;
static atomic_uint_fast32_t lost;

bool report_init(TaskHandle_t worker)
{
    task = worker;
    queue = xQueueCreate(KEPT, sizeof(line_t));
    return queue;
}

void pocketnic_report(bool problem, const char *format, ...)
{
    if (!queue) {
        return;
    }
    line_t l = {.at_us = esp_timer_get_time(), .problem = problem};
    va_list args;
    va_start(args, format);
    int n = vsnprintf(l.text, sizeof(l.text), format, args);
    va_end(args);
    if (n <= 0) {
        return;
    }
    l.len = n < TEXT ? n : TEXT - 1;
    while (xQueueSend(queue, &l, 0) != pdTRUE) {
        line_t oldest;
        if (xQueueReceive(queue, &oldest, 0) == pdTRUE) {
            atomic_fetch_add(&lost, 1);
        }
    }
    xTaskNotifyGive(task);
}

bool report_send(pnic_link_t *link)
{
    static line_t l;
    static bool waiting;
    unsigned n = atomic_load(&lost);
    line_t next;
    if (!waiting && link->up && n && xQueuePeek(queue, &next, 0) == pdTRUE) {
        l = (line_t){.at_us = next.at_us, .problem = true};  // they were older than the next one
        l.len = snprintf(l.text, sizeof(l.text), "%u older reports were dropped", n);
        atomic_fetch_sub(&lost, n);
        waiting = true;
    }
    // Leave them in the queue while the phone is away, so that new ones replace old ones.
    if (!waiting && link->up) {
        waiting = xQueueReceive(queue, &l, 0) == pdTRUE;
    }
    if (!waiting || !pnic_link_report(link, l.problem, (esp_timer_get_time() - l.at_us) / 1000, l.text, l.len)) {
        return false;
    }
    waiting = false;
    return true;
}

void report_restart(void)
{
    const char *why = NULL;
    switch (esp_reset_reason()) {
    case ESP_RST_PANIC: why = "the program crashed"; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: why = "the program was stuck (watchdog)"; break;
    case ESP_RST_BROWNOUT: why = "the supply voltage was too low"; break;
    default: return;
    }
    pocketnic_report(true, "Restarted: %s", why);
}

void report_disconnect(int reason)
{
    const char *why;
    switch (reason) {
    case BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM):
    case BLE_HS_HCI_ERR(BLE_ERR_RD_CONN_TERM_PWROFF): pocketnic_report(false, "The phone ended the Bluetooth connection"); return;
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_LOCAL): return;  // our own decision, reported there
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO): why = "no signal from the phone"; break;
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_MIC): why = "damaged encrypted data"; break;
    default: pocketnic_report(true, "Bluetooth connection lost, code 0x%x", reason); return;
    }
    pocketnic_report(true, "Bluetooth connection lost: %s", why);
}

// ---- Requests --------------------------------------------------------------------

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
