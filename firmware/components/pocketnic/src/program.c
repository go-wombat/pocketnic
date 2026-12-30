// SPDX-License-Identifier: Apache-2.0
#include "pnic_program.h"

#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "pnic_card.h"
#include "pnic_extra.h"
#include "pnic_share.h"
#include "pnic_worker.h"

#ifndef CONFIG_POCKETNIC_CALLBACK_STACK
#define CONFIG_POCKETNIC_CALLBACK_STACK 8192  // Arduino has no Kconfig for us
#endif

enum { PRIORITY = 5 };  // far below the worker

static TaskHandle_t task;
static SemaphoreHandle_t finished;
static atomic_bool finishing;

static void program(void *arg)
{
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        bool last = atomic_exchange(&finishing, false);  // before looking, so that nothing is left behind
        while (pnic_card_call() || pnic_share_deliver() || pnic_extra_call()) {
            pnic_worker_wake();  // there may be an answer to send
        }
        if (last) {
            xSemaphoreGive(finished);
        }
    }
}

bool pnic_program_start(const pocketnic_card_t *card)
{
    return !card || (!card->on_change && !card->share.on_share) || pnic_program_need();
}

bool pnic_program_need(void)
{
    if (task) {
        return true;
    }
    finished = finished ? finished : xSemaphoreCreateBinary();
    return finished && xTaskCreate(program, "pnic_program", CONFIG_POCKETNIC_CALLBACK_STACK, NULL, PRIORITY, &task) == pdPASS;
}

void pnic_program_wake(void)
{
    if (task) {
        xTaskNotifyGive(task);
    } else {
        pnic_card_call();  // a card without functions: only stores the value
    }
}

bool pnic_program_is_caller(void) { return task && xTaskGetCurrentTaskHandle() == task; }

void pnic_program_finish(void)
{
    if (task) {
        atomic_store(&finishing, true);
        xTaskNotifyGive(task);
        xSemaphoreTake(finished, portMAX_DELAY);
    }
}
