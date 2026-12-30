// SPDX-License-Identifier: Apache-2.0
#include "pocketnic_time.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "pnic_clock.h"
#include "pnic_extra.h"
#include "pnic_program.h"

#define TAG "pocketnic_time"

static void (*_Atomic on_zone)(const char *zone);
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static char latest[CLOCK_ZONE_MAX + 1];  // for on_zone, under the lock; empty if it has been told

static void use_zone(const char *zone)
{
    if (atomic_load(&on_zone)) {
        portENTER_CRITICAL(&lock);
        strcpy(latest, zone);
        portEXIT_CRITICAL(&lock);
        return;
    }
    const char *now = getenv("TZ");
    if (!now || strcmp(now, zone) != 0) {
        setenv("TZ", zone, 1);
        tzset();
    }
}

static bool on_call(void)
{
    char zone[sizeof(latest)];
    portENTER_CRITICAL(&lock);
    strcpy(zone, latest);
    latest[0] = 0;
    portEXIT_CRITICAL(&lock);
    if (!zone[0]) {
        return false;
    }
    atomic_load(&on_zone)(zone);
    return true;
}

static void on_message(const uint8_t *m, size_t len)
{
    pnic_clock_t c;
    if (!pnic_clock_receive(m, len, &c)) {
        return;
    }
    use_zone(c.zone);
    struct timeval now;
    gettimeofday(&now, NULL);
    int64_t off_ms = c.unix_ms - ((int64_t)now.tv_sec * 1000 + now.tv_usec / 1000);
    if (off_ms > -1000 && off_ms < 1000) {
        return;  // as good as it gets over Bluetooth; SNTP may have been better
    }
    now = (struct timeval){.tv_sec = (time_t)(c.unix_ms / 1000), .tv_usec = (suseconds_t)(c.unix_ms % 1000 * 1000)};
    settimeofday(&now, NULL);
    ESP_LOGI(TAG, "clock set by the phone");
}

static bool on_send(pnic_link_t *link) { return pnic_clock_send(link, (uint32_t)(esp_timer_get_time() / 1000)); }

esp_err_t pocketnic_time_start(void (*zone)(const char *zone))
{
    static const pnic_extra_t EXTRA = {.session = pnic_clock_session, .receive = on_message, .send = on_send, .call = on_call};
    ESP_RETURN_ON_FALSE(!zone || pnic_program_need(), ESP_ERR_NO_MEM, TAG, "no memory for on_zone");
    if (zone) {
        atomic_store(&on_zone, zone);
    }
    pnic_extra_add(&EXTRA);
    return ESP_OK;
}
