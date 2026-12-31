// SPDX-License-Identifier: Apache-2.0
#include "freertos/FreeRTOS.h"
#include "pnic_extra.h"
#include "pnic_sensor.h"
#include "pocketnic.h"

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;  // only short copies happen inside

static void on_session(void)
{
    portENTER_CRITICAL(&lock);
    pnic_sensor_session();
    portEXIT_CRITICAL(&lock);
}

static void on_message(const uint8_t *m, size_t len) {}

static bool on_send(pnic_link_t *link)
{
    portENTER_CRITICAL(&lock);
    bool sent = pnic_sensor_send(link);
    portEXIT_CRITICAL(&lock);
    return sent;
}

esp_err_t pocketnic_set_sensor(const char *name, float value, const char *unit)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    portENTER_CRITICAL(&lock);
    pnic_sensor_result_t result = pnic_sensor_set(name, value, unit);
    portEXIT_CRITICAL(&lock);
    if (result == SENSOR_SEND) {
        pnic_extra_add(&EXTRA);  // also wakes the worker
    }
    return result == SENSOR_BAD ? ESP_ERR_INVALID_ARG : result == SENSOR_TOO_MANY ? ESP_ERR_NO_MEM : ESP_OK;
}
