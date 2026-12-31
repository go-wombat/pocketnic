// SPDX-License-Identifier: Apache-2.0
// Memory, temperature and running time of the chip, for the app's Developer mode. Only
// when the phone asks, which it does while somebody looks at that page.
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "pnic_extra.h"
#include "pnic_health.h"
#include "soc/soc_caps.h"
#if SOC_TEMP_SENSOR_SUPPORTED
#include "driver/temperature_sensor.h"
#endif

enum { M_ASK = 10, M_HEALTH = 10, NO_TEMPERATURE = -128 };

static bool due;

// Whole degrees. The chip has one sensor and one owner at a time: it is taken only for a
// moment, and never again if the program turns out to use it.
static int8_t temperature(void)
{
#if SOC_TEMP_SENSOR_SUPPORTED
    static bool taken;
    temperature_sensor_handle_t sensor = NULL;
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (taken || temperature_sensor_install(&cfg, &sensor) != ESP_OK) {
        taken = true;
        return NO_TEMPERATURE;
    }
    float celsius = NO_TEMPERATURE;
    if (temperature_sensor_enable(sensor) == ESP_OK) {
        if (temperature_sensor_get_celsius(sensor, &celsius) != ESP_OK) {
            celsius = NO_TEMPERATURE;
        }
        temperature_sensor_disable(sensor);
    }
    temperature_sensor_uninstall(sensor);
    return (int8_t)(celsius < -127 ? NO_TEMPERATURE : celsius > 127 ? 127 : celsius);
#else
    return NO_TEMPERATURE;
#endif
}

static void on_session(void) { due = false; }

static void on_message(const uint8_t *m, size_t len) { due |= len == 1 && m[0] == M_ASK; }

static bool on_send(pnic_link_t *link)
{
    static uint8_t out[1 + 6 * 4 + 1 + 4];  // must stay until the phone has it
    if (!due || !link->up || !link->cfg.messages || !pnic_message_idle(&link->message)) {
        return false;
    }
    due = false;
    const uint32_t inside = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t values[6] = {
        heap_caps_get_free_size(inside), heap_caps_get_minimum_free_size(inside), heap_caps_get_largest_free_block(inside),
        heap_caps_get_free_size(MALLOC_CAP_SPIRAM), heap_caps_get_total_size(MALLOC_CAP_SPIRAM), (uint32_t)(esp_timer_get_time() / 1000000),
    };
    out[0] = M_HEALTH;
    memcpy(out + 1, values, sizeof(values));  // all our chips are little-endian
    out[1 + sizeof(values)] = (uint8_t)temperature();
    const uint32_t total = heap_caps_get_total_size(inside);
    memcpy(out + 1 + sizeof(values) + 1, &total, sizeof(total));
    return pnic_message_start(&link->message, out, sizeof(out));
}

void pnic_health_start(void)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    pnic_extra_add(&EXTRA);
}
