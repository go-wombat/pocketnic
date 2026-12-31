// SPDX-License-Identifier: Apache-2.0
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pnic_asking.h"
#include "pnic_extra.h"
#include "pnic_memory.h"
#include "pocketnic_ai.h"

#define TAG "pocketnic_ai"

enum { TIMEOUT_MS = 30000, TITLE_MAX = sizeof(((pocketnic_chat_info_t *)0)->title) - 1, CHAT_HEAD = 9, LIST_MAX = 50 };

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t _Atomic turn, answered;  // one request at a time
// Under the lock:
static pnic_answer_t answer;  // data is NULL while nobody waits
static pnic_ask_result_t result;
static bool due;
static uint8_t *request;  // only the worker frees it, because it may be under way
static size_t request_len;

static void on_session(void)
{
    portENTER_CRITICAL(&lock);
    due = answer.data != NULL;  // the phone has forgotten it
    portEXIT_CRITICAL(&lock);
}

static void on_message(const uint8_t *m, size_t len)
{
    portENTER_CRITICAL(&lock);
    pnic_ask_result_t r = answer.data ? pnic_answer_receive(&answer, m, len) : ASK_NOT_OURS;
    bool done = r != ASK_NOT_OURS && r != ASK_MORE;
    if (done) {
        result = r;
        answer.data = NULL;
        due = false;
    }
    portEXIT_CRITICAL(&lock);
    if (done) {
        xSemaphoreGive(atomic_load(&answered));
    }
}

static bool on_send(pnic_link_t *link)
{
    if (!request || (link->message.tx && link->message.tx == request)) {
        return false;
    }
    uint8_t *old = NULL;
    portENTER_CRITICAL(&lock);
    bool go = due && link->up && link->cfg.messages && pnic_message_idle(&link->message);
    if (go) {
        due = false;
        pnic_request_attempt(request, &answer);
    } else if (!answer.data) {
        old = request;
        request = NULL;
    }
    portEXIT_CRITICAL(&lock);
    free(old);
    return go && pnic_message_start(&link->message, request, request_len);
}

static bool prepare(SemaphoreHandle_t _Atomic *kept, SemaphoreHandle_t fresh)
{
    SemaphoreHandle_t none = NULL;
    if (fresh && !atomic_compare_exchange_strong(kept, &none, fresh)) {
        vSemaphoreDelete(fresh);  // another task was faster
    }
    return atomic_load(kept) != NULL;
}

static bool start(uint8_t *message, size_t len, uint8_t *out, size_t size)
{
    portENTER_CRITICAL(&lock);
    bool free_to_go = !request;
    if (free_to_go) {
        request = message;
        request_len = len;
        answer = (pnic_answer_t){.attempt = answer.attempt, .data = out, .size = size};
        due = true;
    }
    portEXIT_CRITICAL(&lock);
    return free_to_go;
}

bool pnic_ask_is_over(void)
{
    portENTER_CRITICAL(&lock);
    bool over = !answer.data;
    portEXIT_CRITICAL(&lock);
    return over;
}

bool pnic_ask_is_delivered(const pnic_link_t *link)
{
    portENTER_CRITICAL(&lock);
    bool yes = request && answer.data && !due && link->message.tx != request;
    portEXIT_CRITICAL(&lock);
    return yes;
}

esp_err_t pnic_ask(const pnic_request_t *r, uint32_t timeout_ms, void *out, size_t size, size_t *len)
{
    return pnic_ask_with(r, timeout_ms, out, size, len, NULL, NULL);
}

esp_err_t pnic_ask_with(const pnic_request_t *r, uint32_t timeout_ms, void *out, size_t size, size_t *len,
                        bool (*meanwhile)(void *context), void *context)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    static const esp_err_t ERRORS[] = {[ASK_DONE] = ESP_OK, [ASK_NO_MODEL] = ESP_ERR_NOT_SUPPORTED, [ASK_NOT_ALLOWED] = ESP_ERR_NOT_ALLOWED,
                                       [ASK_LATER] = ESP_ERR_NOT_FINISHED, [ASK_REFUSED] = ESP_FAIL, [ASK_NOT_FOUND] = ESP_ERR_NOT_FOUND};
    *len = 0;
    size_t message_len = pnic_request_size(r);
    ESP_RETURN_ON_FALSE(message_len, ESP_ERR_INVALID_ARG, TAG, "no text, or more than %d bytes", ASK_TEXTS_MAX);
    ESP_RETURN_ON_FALSE((atomic_load(&turn) || prepare(&turn, xSemaphoreCreateMutex())) && (atomic_load(&answered) || prepare(&answered, xSemaphoreCreateBinary())),
                        ESP_ERR_NO_MEM, TAG, "no memory");
    TickType_t left = pdMS_TO_TICKS(timeout_ms ? timeout_ms : TIMEOUT_MS);
    TimeOut_t since;
    vTaskSetTimeOutState(&since);
    if (!xSemaphoreTake(atomic_load(&turn), left)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = ESP_ERR_TIMEOUT;
    uint8_t *message = pnic_big_alloc(message_len);
    if (!message) {
        err = ESP_ERR_NO_MEM;
        goto done;
    }
    // Random, because the phone still knows the numbers from before a restart.
    pnic_request_write(message, r, esp_random(), size);
    xSemaphoreTake(atomic_load(&answered), 0);
    // An earlier request that ran out of time may still be on its way.
    while (!start(message, message_len, out, size)) {
        if (xTaskCheckForTimeOut(&since, &left)) {
            free(message);
            goto done;
        }
        pnic_extra_add(&EXTRA);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    pnic_extra_add(&EXTRA);  // also wakes the worker
    bool wait = !meanwhile || meanwhile(context);
    if (meanwhile) {
        left = pdMS_TO_TICKS(timeout_ms ? timeout_ms : TIMEOUT_MS);
        vTaskSetTimeOutState(&since);
    }
    if (wait && !xTaskCheckForTimeOut(&since, &left)) {
        xSemaphoreTake(atomic_load(&answered), left);
    }
    portENTER_CRITICAL(&lock);
    if (answer.data) {  // still waiting
        answer.data = NULL;
        due = false;
    } else {
        err = ERRORS[result];
        *len = err == ESP_OK ? answer.len : 0;
    }
    portEXIT_CRITICAL(&lock);
    pnic_extra_add(&EXTRA);  // the worker frees the message
done:
    xSemaphoreGive(atomic_load(&turn));
    return err;
}

static esp_err_t ask_model(pnic_request_t *r, const pocketnic_ai_settings_t *settings, char *out, size_t size)
{
    const pocketnic_ai_settings_t o = settings ? *settings : (pocketnic_ai_settings_t){0};
    ESP_RETURN_ON_FALSE(out && size > 1, ESP_ERR_INVALID_ARG, TAG, "no room for the answer");
    pnic_request_text(r, FIELD_SYSTEM_PROMPT, o.system_prompt);
    pnic_request_text(r, FIELD_CHOICES, o.choices);
    // All our chips are little-endian.
    if (o.temperature > 0) {
        pnic_request_field(r, FIELD_TEMPERATURE, &o.temperature, sizeof(o.temperature));
    }
    if (o.top_p > 0) {
        pnic_request_field(r, FIELD_TOP_P, &o.top_p, sizeof(o.top_p));
    }
    if (o.top_k) {
        pnic_request_field(r, FIELD_TOP_K, &o.top_k, sizeof(o.top_k));
    }
    if (o.max_tokens) {
        pnic_request_field(r, FIELD_MAX_TOKENS, &o.max_tokens, sizeof(o.max_tokens));
    }
    size_t len;
    esp_err_t err = pnic_ask(r, o.timeout_ms, out, size - 1, &len);
    out[len] = 0;
    return err;
}

static uint32_t number_at(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }

esp_err_t pocketnic_ask(const char *question, const pocketnic_ai_settings_t *settings, char *out, size_t size, uint32_t *chat)
{
    pnic_request_t r = {.kind = REQ_ASK, .text = question};
    pnic_request_number(&r, chat != NULL, 1);
    if (!chat) {
        return ask_model(&r, settings, out, size);
    }
    *chat = 0;
    ESP_RETURN_ON_FALSE(out && size > 1, ESP_ERR_INVALID_ARG, TAG, "no room for the answer");
    out[0] = 0;
    char *data = pnic_big_alloc(4 + size);  // the number comes first
    ESP_RETURN_ON_FALSE(data, ESP_ERR_NO_MEM, TAG, "no memory");
    memset(data, 0, 4 + size);
    esp_err_t err = ask_model(&r, settings, data, 4 + size);
    if (err == ESP_OK) {
        *chat = number_at((uint8_t *)data);
        memcpy(out, data + 4, size);
        out[size - 1] = 0;
    }
    free(data);
    return err;
}

esp_err_t pocketnic_chat_say(uint32_t chat, const char *text, const pocketnic_ai_settings_t *settings, char *out, size_t size)
{
    pnic_request_t r = {.kind = REQ_SAY, .text = text};
    pnic_request_number(&r, chat, 4);
    return ask_model(&r, settings, out, size);
}

esp_err_t pocketnic_chat_list(pocketnic_chat_info_t *list, size_t most, size_t *count)
{
    ESP_RETURN_ON_FALSE(list && most && count, ESP_ERR_INVALID_ARG, TAG, "no place for the list");
    *count = 0;
    most = most < LIST_MAX ? most : LIST_MAX;
    size_t size = most * (CHAT_HEAD + TITLE_MAX), len;
    uint8_t *data = pnic_big_alloc(size);
    ESP_RETURN_ON_FALSE(data, ESP_ERR_NO_MEM, TAG, "no memory for the list");
    pnic_request_t r = {.kind = REQ_LIST};
    pnic_request_number(&r, most, 1);
    pnic_request_number(&r, TITLE_MAX, 1);
    esp_err_t err = pnic_ask(&r, 0, data, size, &len);
    for (size_t at = 0; at + CHAT_HEAD <= len && *count < most;) {
        size_t title = data[at + 8];
        if (title > TITLE_MAX || at + CHAT_HEAD + title > len) {
            break;
        }
        pocketnic_chat_info_t *info = &list[(*count)++];
        *info = (pocketnic_chat_info_t){.id = number_at(data + at), .changed = number_at(data + at + 4)};
        memcpy(info->title, data + at + CHAT_HEAD, title);
        at += CHAT_HEAD + title;
    }
    free(data);
    return err;
}

esp_err_t pocketnic_chat_read(uint32_t chat, size_t back, char *question, size_t question_size, char *out, size_t out_size)
{
    ESP_RETURN_ON_FALSE(question && question_size && out && out_size, ESP_ERR_INVALID_ARG, TAG, "no place for the texts");
    question[0] = out[0] = 0;
    size_t q_room = question_size - 1 < 0x7fff ? question_size - 1 : 0x7fff, a_room = out_size - 1 < 0x7fff ? out_size - 1 : 0x7fff;
    size_t size = 2 + q_room + a_room, len;
    uint8_t *data = pnic_big_alloc(size);
    ESP_RETURN_ON_FALSE(data, ESP_ERR_NO_MEM, TAG, "no memory for the texts");
    pnic_request_t r = {.kind = REQ_READ};
    pnic_request_number(&r, chat, 4);
    pnic_request_number(&r, back < 0xffff ? back : 0xffff, 2);
    pnic_request_number(&r, q_room, 2);
    esp_err_t err = pnic_ask(&r, 0, data, size, &len);
    if (err == ESP_OK) {
        size_t q = len >= 2 ? data[0] | data[1] << 8 : 0;
        if (len < 2 || q > q_room || 2 + q > len || len - 2 - q > a_room) {
            err = ESP_FAIL;
        } else {
            memcpy(question, data + 2, q);
            question[q] = 0;
            memcpy(out, data + 2 + q, len - 2 - q);
            out[len - 2 - q] = 0;
        }
    }
    free(data);
    return err;
}

esp_err_t pocketnic_chat_delete(uint32_t chat)
{
    pnic_request_t r = {.kind = REQ_DELETE};
    pnic_request_number(&r, chat, 4);
    size_t len;
    uint8_t nothing[1];
    return pnic_ask(&r, 0, nothing, sizeof(nothing), &len);
}
