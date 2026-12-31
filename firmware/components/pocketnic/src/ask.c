// SPDX-License-Identifier: Apache-2.0
#include "pnic_ask.h"

#include <string.h>

enum { M_ASK = 11, M_ANSWER = 11 };

static uint8_t *put_number(uint8_t *at, uint32_t v, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        *at++ = (uint8_t)(v >> 8 * i);
    }
    return at;
}

static size_t length(const char *text) { return text ? strnlen(text, ASK_TEXTS_MAX + 1) : 0; }

void pnic_request_number(pnic_request_t *r, uint32_t v, size_t bytes)
{
    put_number(r->arguments + r->arguments_len, v, bytes);
    r->arguments_len += bytes;
}

void pnic_request_field(pnic_request_t *r, pnic_field_tag_t tag, const void *data, size_t len)
{
    r->fields[r->field_count].tag = tag;
    r->fields[r->field_count].data = data;
    r->fields[r->field_count++].len = len;
}

void pnic_request_text(pnic_request_t *r, pnic_field_tag_t tag, const char *text)
{
    if (length(text)) {
        pnic_request_field(r, tag, text, length(text));
    }
}

static bool has_fields(const pnic_request_t *r) { return r->kind != REQ_LIST && r->kind != REQ_READ && r->kind != REQ_DELETE; }
static bool has_text(const pnic_request_t *r) { return r->kind == REQ_ASK || r->kind == REQ_SAY || r->kind == REQ_SPEAK; }

size_t pnic_request_size(const pnic_request_t *r)
{
    size_t texts = length(r->text), size = ASK_HEAD + r->arguments_len;
    if (!has_fields(r)) {
        return size;
    }
    if (!texts && has_text(r)) {
        return 0;
    }
    size += texts + 1;  // 0 ends the fields
    for (size_t i = 0; i < r->field_count; i++) {
        bool is_text = r->fields[i].tag <= FIELD_CHOICES || r->fields[i].tag == FIELD_LANGUAGE || r->fields[i].tag == FIELD_VOICE;
        texts += is_text ? r->fields[i].len : 0;
        size += ASK_FIELD_HEAD + r->fields[i].len;
    }
    return texts <= ASK_TEXTS_MAX ? size : 0;
}

void pnic_request_write(uint8_t *out, const pnic_request_t *r, uint32_t number, size_t room)
{
    out[0] = M_ASK;
    out[1] = 0;
    uint8_t *at = put_number(out + 2, number, 4);
    at = put_number(at, room < 0xffff ? (uint32_t)room : 0xffff, 2);
    *at++ = (uint8_t)r->kind;
    memcpy(at, r->arguments, r->arguments_len);
    at += r->arguments_len;
    if (!has_fields(r)) {
        return;
    }
    for (size_t i = 0; i < r->field_count; i++) {
        *at++ = (uint8_t)r->fields[i].tag;
        at = put_number(at, (uint32_t)r->fields[i].len, 2);
        if (r->fields[i].len) {
            memcpy(at, r->fields[i].data, r->fields[i].len);
            at += r->fields[i].len;
        }
    }
    *at++ = 0;
    if (has_text(r)) {
        memcpy(at, r->text, length(r->text));
    }
}

void pnic_request_attempt(uint8_t *out, pnic_answer_t *a)
{
    out[1] = ++a->attempt;
    a->len = 0;
}

pnic_ask_result_t pnic_answer_receive(pnic_answer_t *a, const uint8_t *m, size_t len)
{
    if (len < 3 || m[0] != M_ANSWER || m[1] != a->attempt) {
        return ASK_NOT_OURS;
    }
    if (m[2] > ASK_DONE) {
        a->len = 0;
        return m[2] < ASK_NOT_OURS ? (pnic_ask_result_t)m[2] : ASK_REFUSED;
    }
    size_t n = len - 3, room = a->size - a->len;
    n = n < room ? n : room;  // the phone knows our size, so nothing gets lost here
    if (n) {
        memcpy(a->data + a->len, m + 3, n);
        a->len += n;
    }
    return (pnic_ask_result_t)m[2];
}
