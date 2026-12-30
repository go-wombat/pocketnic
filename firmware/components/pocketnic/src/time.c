// SPDX-License-Identifier: Apache-2.0
#include "pocketnic_time.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_check.h"
#include "esp_timer.h"
#include "pnic_clock.h"
#include "pnic_extra.h"

#define TAG "pocketnic_time"

static void on_message(const uint8_t *m, size_t len)
{
    pnic_clock_t c;
    if (!pnic_clock_receive(m, len, &c)) {
        return;
    }
    const char *zone = getenv("TZ");
    if (!zone || strcmp(zone, c.zone) != 0) {
        setenv("TZ", c.zone, 1);
        tzset();
    }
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

esp_err_t pocketnic_time_start(void)
{
    static const pnic_extra_t EXTRA = {.session = pnic_clock_session, .receive = on_message, .send = on_send};
    pnic_extra_add(&EXTRA);
    return ESP_OK;
}
