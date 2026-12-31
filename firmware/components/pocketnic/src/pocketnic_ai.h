// SPDX-License-Identifier: Apache-2.0
// The language model inside the iPhone. No server, no account and no key. Entirely optional.
//
// All functions here wait for the phone, so call them from a task of your own or from
// on_change or on_share. They also wait for a phone that is out of reach, until the time is
// up. They work without internet.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// How the model answers. Everything is optional: 0 and NULL leave it to the phone.
typedef struct {
    // Who answers and how, such as "You are a cook. Suggest simple dishes." The model obeys it
    // more than the question, so put what a person has typed or said into the question.
    const char *system_prompt;
    // Language of the answer, such as "de-DE". NULL: the language of the question.
    const char *language;
    // PocketNIC adds a few rules to the system prompt: the language, plain
    // text, and a length that fits into your buffer. true: your prompt goes out as it is.
    bool only_system_prompt;
    // The only possible answers, separated by "|", such as "happy|sad|sleepy".
    const char *choices;
    float temperature;    // up to 1. Lower is more predictable
    float top_p;          // up to 1: only the most likely words that together reach this probability
    uint16_t top_k;       // only this many of the most likely words; 1 always takes the likeliest. Goes before top_p
    uint16_t max_tokens;  // cuts the answer off, a token is 3 or 4 letters
    uint32_t timeout_ms;  // 30 seconds if 0
} pocketnic_ai_settings_t;

// ESP_OK                 done
// ESP_ERR_TIMEOUT        no answer in time
// ESP_ERR_NOT_SUPPORTED  this iPhone has no model, or it is switched off
// ESP_ERR_NOT_ALLOWED    the user does not want it for this device
// ESP_ERR_NOT_FINISHED   the phone is busy, try again later
// ESP_ERR_NOT_FOUND      there is no such chat or message
// ESP_ERR_INVALID_ARG    a text is missing or too long
// ESP_FAIL               the model did not want to answer, or does not know the language

// A single question. `answer` receives UTF-8 text that fits into `size` bytes, or "" after
// an error. All texts together may have 1500 bytes. `settings` may
// be NULL.
//
// With `chat` the question becomes a chat: it receives the number, and pocketnic_chat_say()
// goes on from there. NULL: the phone keeps nothing.
esp_err_t pocketnic_ask(const char *question, const pocketnic_ai_settings_t *settings, char *answer, size_t size, uint32_t *chat);

// ---- Chats ----
// The phone keeps them, up to 50 for each device, also after a restart of the device.

typedef struct {
    uint32_t id;
    time_t changed;  // when something was last said in it
    char title[48];  // how it began
} pocketnic_chat_info_t;

// Starts an empty chat and gives you its number. To begin with a question, use pocketnic_ask().
esp_err_t pocketnic_chat_new(uint32_t *chat);

// Like pocketnic_ask(), but the model knows what was said in this chat before.
esp_err_t pocketnic_chat_say(uint32_t chat, const char *text, const pocketnic_ai_settings_t *settings, char *answer, size_t size);

// Lists up to `most` chats, the newest first. One in which nothing was said yet is left out.
esp_err_t pocketnic_chat_list(pocketnic_chat_info_t *list, size_t most, size_t *count);

// Reads what was said. `back` is 0 for the last question and its answer, 1 for the ones
// before, and so on, until ESP_ERR_NOT_FOUND. Texts that do not fit are cut.
esp_err_t pocketnic_chat_read(uint32_t chat, size_t back, char *question, size_t question_size, char *answer, size_t answer_size);

esp_err_t pocketnic_chat_delete(uint32_t chat);

#ifdef __cplusplus
}
#endif
