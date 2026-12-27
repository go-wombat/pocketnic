// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pnic_link.h"

// Starts collecting. `worker` is notified about every new report.
bool pnic_report_init(TaskHandle_t worker);
// Worker only: sends the oldest report. Returns true if one was sent.
bool pnic_report_send(pnic_link_t *link);
// Reports what the restart before this start was, if it was not a normal one.
void pnic_report_restart(void);
// Any BLE host error code of a lost connection.
void pnic_report_disconnect(int reason);
