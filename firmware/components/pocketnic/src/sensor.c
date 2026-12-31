// SPDX-License-Identifier: Apache-2.0
#include "pnic_sensor.h"

#include <math.h>
#include <string.h>

enum { M_SENSORS = 9, PAUSE_MS = 60000 };

static struct {
    struct { float value; char name[SENSOR_NAME_MAX + 1], unit[SENSOR_UNIT_MAX + 1]; } sensors[SENSORS_MAX];
    size_t count;
    bool due;
    uint32_t sent_ms;
    // Must stay until the phone has it. Only written while nothing is under way.
    uint8_t out[1 + SENSORS_MAX * (4 + 1 + SENSOR_NAME_MAX + 1 + SENSOR_UNIT_MAX)];
} s;

pnic_sensor_result_t pnic_sensor_set(const char *name, float value, const char *unit, uint32_t now_ms)
{
    unit = unit ? unit : "";
    if (!name || !*name || strnlen(name, SENSOR_NAME_MAX + 1) > SENSOR_NAME_MAX || strnlen(unit, SENSOR_UNIT_MAX + 1) > SENSOR_UNIT_MAX ||
        !isfinite(value)) {
        return SENSOR_BAD;
    }
    size_t i = 0;
    while (i < s.count && strcmp(s.sensors[i].name, name) != 0) {
        i++;
    }
    if (i == SENSORS_MAX) {
        return SENSOR_TOO_MANY;
    }
    if (i == s.count) {
        strcpy(s.sensors[i].name, name);
        s.count++;
        s.due = true;  // new ones do not wait
    } else if (memcmp(&s.sensors[i].value, &value, sizeof(value)) == 0 && strcmp(s.sensors[i].unit, unit) == 0) {
        return SENSOR_QUIET;
    }
    s.sensors[i].value = value;
    strcpy(s.sensors[i].unit, unit);
    s.due |= now_ms - s.sent_ms >= PAUSE_MS;
    return s.due ? SENSOR_SEND : SENSOR_QUIET;
}

void pnic_sensor_session(void) { s.due = s.count > 0; }

static uint8_t *put(uint8_t *at, const char *text)
{
    size_t len = strlen(text);
    *at++ = (uint8_t)len;
    memcpy(at, text, len);
    return at + len;
}

bool pnic_sensor_send(pnic_link_t *link, uint32_t now_ms)
{
    if (!s.due || !link->up || !link->cfg.messages || !pnic_message_idle(&link->message)) {
        return false;
    }
    uint8_t *at = s.out;
    *at++ = M_SENSORS;
    for (size_t i = 0; i < s.count; i++) {
        memcpy(at, &s.sensors[i].value, 4);  // all our chips are little-endian
        at = put(put(at + 4, s.sensors[i].name), s.sensors[i].unit);
    }
    s.due = false;
    s.sent_ms = now_ms;
    return pnic_message_start(&link->message, s.out, (size_t)(at - s.out));
}
