// SPDX-License-Identifier: Apache-2.0
// Lines for the app's Developer mode: a small queue that any task may fill and the
// PocketNIC worker empties.
#include "pnic_report.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "host/ble_hs.h"
#include "pnic_memory.h"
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

bool pnic_report_init(TaskHandle_t worker)
{
    task = worker;
    static StaticQueue_t own;
    uint8_t *lines = pnic_big_alloc(KEPT * sizeof(line_t));
    queue = lines ? xQueueCreateStatic(KEPT, sizeof(line_t), lines, &own) : NULL;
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

bool pnic_report_send(pnic_link_t *link)
{
    static line_t l;
    static bool waiting;
    unsigned n = atomic_load(&lost);
    line_t next;
    if (!queue) {
        return false;
    }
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

void pnic_report_restart(void)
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

void pnic_report_disconnect(int reason)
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
