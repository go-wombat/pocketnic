// SPDX-License-Identifier: Apache-2.0
#include <stdatomic.h>
#include <stdlib.h>

#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pnic_asking.h"
#include "pnic_extra.h"
#include "pnic_memory.h"
#include "pnic_radio.h"
#include "pnic_voice.h"
#include "pnic_worker.h"
#include "pocketnic_voice.h"

#define TAG "pocketnic_voice"

enum { SILENCE_MS = 6000, QUEUE = VOICE_BLOCKS * (PNIC_PDU_MAX + 4) };  // iOS gives up a lost phone after 6 s

static SemaphoreHandle_t _Atomic turn;  // one speech at a time
static StaticMessageBuffer_t own;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
// Under the lock:
static MessageBufferHandle_t queue;  // NULL while nobody listens
static bool filling;                 // the Bluetooth task is using it
static uint8_t id;
static uint16_t limit;
static enum { NOTHING, GRANT, STOP } news;

// Bluetooth task.
static void on_pdu(const uint8_t *pdu, size_t len)
{
    portENTER_CRITICAL(&lock);
    MessageBufferHandle_t q = pnic_voice_id(pdu) == id ? queue : NULL;
    filling = q != NULL;
    portEXIT_CRITICAL(&lock);
    if (q) {
        xMessageBufferSend(q, pdu, len, 0);  // there is room: the phone knows the limit
        atomic_thread_fence(memory_order_release);
        portENTER_CRITICAL(&lock);
        filling = false;
        portEXIT_CRITICAL(&lock);
    }
}

static void on_session(void) {}
static void on_message(const uint8_t *m, size_t len) {}

static bool on_send(pnic_link_t *link)
{
    static uint8_t out[VOICE_GRANT];  // must stay until the phone has it
    if (!link->up || !link->cfg.messages || !pnic_message_idle(&link->message)) {
        return false;
    }
    portENTER_CRITICAL(&lock);
    size_t len = news == GRANT ? VOICE_GRANT : news == STOP ? VOICE_STOP : 0;
    if (news == GRANT) {
        pnic_voice_grant(out, id, limit);
    } else if (news == STOP) {
        pnic_voice_stop(out, id);
    }
    news = NOTHING;
    portEXIT_CRITICAL(&lock);
    return len && pnic_message_start(&link->message, out, len);
}

static void listen(MessageBufferHandle_t q, uint8_t new_id)
{
    portENTER_CRITICAL(&lock);
    queue = q;
    id = new_id;
    limit = VOICE_BLOCKS;
    news = NOTHING;
    portEXIT_CRITICAL(&lock);
}

// Afterwards the Bluetooth task no longer uses the queue.
static void close_queue(bool tell)
{
    portENTER_CRITICAL(&lock);
    queue = NULL;
    news = tell ? STOP : NOTHING;
    portEXIT_CRITICAL(&lock);
    while (true) {
        portENTER_CRITICAL(&lock);
        bool busy = filling;
        portEXIT_CRITICAL(&lock);
        if (!busy) {
            return;
        }
        vTaskDelay(1);
    }
}

static esp_err_t play_all(MessageBufferHandle_t q, uint8_t *pdu, int16_t *samples, pocketnic_play_t play, void *context, bool *ended)
{
    while (true) {
        size_t len = xMessageBufferReceive(q, pdu, PNIC_PDU_MAX, pdMS_TO_TICKS(SILENCE_MS));
        if (!len) {
            return ESP_ERR_TIMEOUT;
        }
        *ended = pnic_voice_is_last(pdu);
        size_t n = pnic_voice_decode(pdu, len, samples);
        esp_err_t err = n ? play(samples, n, context) : ESP_OK;
        if (err != ESP_OK || *ended) {
            return err;
        }
        uint16_t room = (uint16_t)(pnic_voice_number(pdu) + 1 + VOICE_BLOCKS);
        portENTER_CRITICAL(&lock);
        bool tell = (uint16_t)(room - limit) >= VOICE_BLOCKS / 4;
        if (tell) {
            limit = room;
            news = GRANT;
        }
        portEXIT_CRITICAL(&lock);
        if (tell) {
            pnic_worker_hurry();
        }
    }
}

esp_err_t pocketnic_say(const char *text, const pocketnic_voice_t *voice, pocketnic_play_t play, void *context)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    const pocketnic_voice_t v = voice ? *voice : (pocketnic_voice_t){0};
    ESP_RETURN_ON_FALSE(play, ESP_ERR_INVALID_ARG, TAG, "nothing to play with");
    if (!atomic_load(&turn)) {
        SemaphoreHandle_t none = NULL, fresh = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(fresh, ESP_ERR_NO_MEM, TAG, "no memory");
        if (!atomic_compare_exchange_strong(&turn, &none, fresh)) {
            vSemaphoreDelete(fresh);  // another task was faster
        }
    }
    // Never the same twice in a row: the end of the last speech may still arrive.
    static atomic_uchar spoken;
    uint8_t new_id = (uint8_t)(atomic_fetch_add(&spoken, 1) + 1);
    pnic_request_t r = {.kind = REQ_SPEAK, .text = text};
    pnic_request_number(&r, new_id, 1);
    pnic_request_number(&r, VOICE_BLOCKS, 2);
    pnic_request_text(&r, FIELD_LANGUAGE, v.language);
    pnic_request_text(&r, FIELD_VOICE, v.voice);
    // All our chips are little-endian.
    const struct { pnic_field_tag_t tag; const float *value; } floats[] = {{FIELD_SPEED, &v.speed}, {FIELD_PITCH, &v.pitch}};
    for (size_t i = 0; i < 2; i++) {
        if (*floats[i].value > 0) {
            pnic_request_field(&r, floats[i].tag, floats[i].value, sizeof(float));
        }
    }
    if (v.sample_rate) {
        pnic_request_field(&r, FIELD_SAMPLE_RATE, &v.sample_rate, sizeof(v.sample_rate));
    }

    xSemaphoreTake(atomic_load(&turn), portMAX_DELAY);
    uint8_t *data = pnic_big_alloc(QUEUE + 1), *pdu = malloc(PNIC_PDU_MAX);
    int16_t *samples = malloc(VOICE_SAMPLES_MAX * sizeof(int16_t));
    esp_err_t err = ESP_ERR_NO_MEM;
    if (data && pdu && samples) {
        MessageBufferHandle_t q = xMessageBufferCreateStatic(QUEUE + 1, data, &own);
        listen(q, new_id);
        pnic_radio_on_voice(on_pdu);
        pnic_extra_add(&EXTRA);
        size_t len;
        bool ended = false;
        err = pnic_ask(&r, v.timeout_ms, data, 0, &len);
        if (err == ESP_OK) {
            err = play_all(q, pdu, samples, play, context, &ended);
        }
        close_queue(!ended);
        pnic_worker_wake();
        vMessageBufferDelete(q);
    }
    free(data);
    free(pdu);
    free(samples);
    xSemaphoreGive(atomic_load(&turn));
    return err;
}
