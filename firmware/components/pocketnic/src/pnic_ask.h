// SPDX-License-Identifier: Apache-2.0
// Requests to the phone's language model and their answers. Plain C; the caller keeps two
// tasks from using an answer at the same time.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ASK_TEXTS_MAX = 1500, ASK_HEAD = 9, ASK_FIELD_HEAD = 3 };

typedef enum { REQ_ASK, REQ_NEW, REQ_SAY, REQ_LIST, REQ_READ, REQ_DELETE, REQ_SPEAK } pnic_request_kind_t;
typedef enum { FIELD_SYSTEM_PROMPT = 1, FIELD_CHOICES, FIELD_TEMPERATURE, FIELD_TOP_P, FIELD_TOP_K, FIELD_MAX_TOKENS, FIELD_ONLY_SYSTEM_PROMPT,
               FIELD_LANGUAGE, FIELD_VOICE, FIELD_SPEED, FIELD_PITCH, FIELD_VOLUME, FIELD_SAMPLE_RATE } pnic_field_tag_t;
typedef enum { ASK_MORE, ASK_DONE, ASK_NO_MODEL, ASK_NOT_ALLOWED, ASK_LATER, ASK_REFUSED, ASK_NOT_FOUND, ASK_NOT_OURS } pnic_ask_result_t;

typedef struct {
    pnic_request_kind_t kind;
    uint8_t arguments[8];  // what they mean depends on the kind
    size_t arguments_len;
    struct { pnic_field_tag_t tag; const void *data; size_t len; } fields[7];
    size_t field_count;
    const char *text;  // REQ_ASK, REQ_SAY and REQ_SPEAK
} pnic_request_t;

typedef struct {
    uint8_t attempt;
    uint8_t *data;  // NULL while nobody waits
    size_t size, len;
} pnic_answer_t;

void pnic_request_number(pnic_request_t *r, uint32_t v, size_t bytes);  // another argument
void pnic_request_field(pnic_request_t *r, pnic_field_tag_t tag, const void *data, size_t len);
void pnic_request_text(pnic_request_t *r, pnic_field_tag_t tag, const char *text);  // left out if it is NULL or empty
// Length of the message, or 0 if the texts are missing or too long.
size_t pnic_request_size(const pnic_request_t *r);
// `number` tells the phone a new request from a repeated one, `room` how long the answer may be.
void pnic_request_write(uint8_t *out, const pnic_request_t *r, uint32_t number, size_t room);
// Every attempt has its own number, so that a late answer to an earlier one is not taken.
void pnic_request_attempt(uint8_t *out, pnic_answer_t *a);
// Takes a message from the phone, one piece of the answer.
pnic_ask_result_t pnic_answer_receive(pnic_answer_t *a, const uint8_t *m, size_t len);
