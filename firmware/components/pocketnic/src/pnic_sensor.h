// SPDX-License-Identifier: Apache-2.0
// What the device measures, on its way to the phone. Plain C; the caller keeps two tasks
// from using it at the same time.
#pragma once
#include "pnic_link.h"

enum { SENSORS_MAX = 8, SENSOR_NAME_MAX = 31, SENSOR_UNIT_MAX = 11 };

typedef enum { SENSOR_QUIET, SENSOR_SEND, SENSOR_BAD, SENSOR_TOO_MANY } pnic_sensor_result_t;

// SENSOR_SEND: there is something to send now. A change waits until the last message was a
// minute ago, so that a program may call this as often as it likes.
pnic_sensor_result_t pnic_sensor_set(const char *name, float value, const char *unit, uint32_t now_ms);
// A session started: the phone knows nothing yet.
void pnic_sensor_session(void);
// Starts the message if one is due. Returns true if it did.
bool pnic_sensor_send(pnic_link_t *link, uint32_t now_ms);
