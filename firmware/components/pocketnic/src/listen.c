// SPDX-License-Identifier: Apache-2.0
#include <stdatomic.h>
#include <stdlib.h>

#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pnic_asking.h"
#include "pnic_extra.h"
#include "pnic_memory.h"
#include "pnic_voice.h"
#include "pnic_worker.h"
#include "pocketnic_voice.h"

#define TAG "pocketnic_voice"

enum { PATIENCE_MS = 6000, QUEUE = 32 * (VOICE_SENT + 4) };  // 0.7 s of sound at 16000 samples per second

static SemaphoreHandle_t _Atomic turn;  // one at a time
static StaticMessageBuffer_t own;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
// Under the lock:
static MessageBufferHandle_t queue;  // NULL while nobody speaks
static bool sending;                 // PocketNIC's task is using it
static bool begun, broken;           // the phone has a part; it has lost that part
// PocketNIC's task, or nobody else while the queue is NULL:
static uint8_t block[VOICE_SENT];  // the radio did not take it yet
static size_t block_len;

typedef struct {
    uint8_t id;
    pocketnic_record_t record;
    void *context;
    int16_t *samples;
    uint8_t *pdu;
    MessageBufferHandle_t queue;
} speech_t;

static void on_session(void)
{
    portENTER_CRITICAL(&lock);
    broken = broken || begun;
    portEXIT_CRITICAL(&lock);
}

static void on_message(const uint8_t *m, size_t len) {}

static bool on_send(pnic_link_t *link)
{
    if (!link->up || link->pdu_max < VOICE_SENT || !pnic_ask_is_delivered(link)) {
        return false;
    }
    portENTER_CRITICAL(&lock);
    MessageBufferHandle_t q = broken ? NULL : queue;
    sending = q != NULL;
    portEXIT_CRITICAL(&lock);
    if (!q) {
        return false;
    }
    block_len = block_len ? block_len : xMessageBufferReceive(q, block, sizeof(block), 0);
    bool sent = block_len && link->ops.send(link->ctx, block, block_len);
    block_len = sent ? 0 : block_len;
    portENTER_CRITICAL(&lock);
    begun = begun || sent;
    sending = false;
    portEXIT_CRITICAL(&lock);
    return sent;
}

static bool is_broken(void)
{
    portENTER_CRITICAL(&lock);
    bool b = broken;
    portEXIT_CRITICAL(&lock);
    return b;
}

// Afterwards PocketNIC's task no longer uses the queue.
static void close_queue(void)
{
    portENTER_CRITICAL(&lock);
    queue = NULL;
    portEXIT_CRITICAL(&lock);
    while (true) {
        portENTER_CRITICAL(&lock);
        bool busy = sending;
        portEXIT_CRITICAL(&lock);
        if (!busy) {
            return;
        }
        vTaskDelay(1);
    }
}

static bool record_all(void *context)
{
    const speech_t *s = context;
    pnic_voice_encoder_t encoder = {0};
    bool last = false;
    while (!last) {
        size_t have = 0;
        while (have < VOICE_SENT_SAMPLES && !last) {
            size_t n = s->record(s->samples + have, VOICE_SENT_SAMPLES - have, s->context);
            last = n == 0 || n > VOICE_SENT_SAMPLES - have;
            have += last ? 0 : n;
        }
        if (have % 2) {
            s->samples[have++] = 0;
        }
        size_t len = pnic_voice_encode(&encoder, s->id, s->samples, have, last, s->pdu);
        if (pnic_ask_is_over()) {
            return true;  // the phone does not want more
        }
        if (is_broken() || !xMessageBufferSend(s->queue, s->pdu, len, pdMS_TO_TICKS(PATIENCE_MS))) {
            return false;
        }
        pnic_worker_hurry();
    }
    return true;
}

esp_err_t pocketnic_listen(const pocketnic_listen_t *settings, pocketnic_record_t record, void *context, char *out, size_t size)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    static atomic_uchar heard;
    const pocketnic_listen_t o = settings ? *settings : (pocketnic_listen_t){0};
    ESP_RETURN_ON_FALSE(record && out && size > 1, ESP_ERR_INVALID_ARG, TAG, "nothing to listen to, or no room for the text");
    out[0] = 0;
    if (!atomic_load(&turn)) {
        SemaphoreHandle_t none = NULL, fresh = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(fresh, ESP_ERR_NO_MEM, TAG, "no memory");
        if (!atomic_compare_exchange_strong(&turn, &none, fresh)) {
            vSemaphoreDelete(fresh);  // another task was faster
        }
    }
    speech_t s = {.id = (uint8_t)(atomic_fetch_add(&heard, 1) + 1), .record = record, .context = context};
    pnic_request_t r = {.kind = REQ_LISTEN};
    pnic_request_number(&r, s.id, 1);
    pnic_request_text(&r, FIELD_LANGUAGE, o.language);
    if (o.sample_rate) {
        pnic_request_field(&r, FIELD_SAMPLE_RATE, &o.sample_rate, sizeof(o.sample_rate));
    }

    xSemaphoreTake(atomic_load(&turn), portMAX_DELAY);
    uint8_t *data = pnic_big_alloc(QUEUE + 1);
    s.pdu = malloc(VOICE_SENT);
    s.samples = malloc(VOICE_SENT_SAMPLES * sizeof(int16_t));
    esp_err_t err = ESP_ERR_NO_MEM;
    if (data && s.pdu && s.samples) {
        s.queue = xMessageBufferCreateStatic(QUEUE + 1, data, &own);
        portENTER_CRITICAL(&lock);
        queue = s.queue;
        block_len = 0;
        begun = broken = false;
        portEXIT_CRITICAL(&lock);
        pnic_extra_add(&EXTRA);
        size_t len;
        err = pnic_ask_with(&r, o.timeout_ms, out, size - 1, &len, record_all, &s);
        out[len] = 0;
        close_queue();
        vMessageBufferDelete(s.queue);
    }
    free(data);
    free(s.pdu);
    free(s.samples);
    xSemaphoreGive(atomic_load(&turn));
    return err;
}
