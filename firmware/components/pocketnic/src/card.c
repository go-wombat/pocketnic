// SPDX-License-Identifier: Apache-2.0
#include "pnic_card.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "pnic_share.h"

// First byte of a message.
enum { M_CARD = 1, M_VALUES = 2, M_REFUSED = 3, M_SET = 1 };
// Records of M_CARD: tag, length, content. A receiver skips tags it does not know.
enum { R_NAME = 1, R_KIND = 2, R_COLOR = 3, R_MAKER = 4, R_SHARE = 5, R_GROUP = 16, R_SETTING = 17 };
enum { F_CONFIRM = 1, REASON_MAX = 80 };

static struct {
    const pocketnic_card_t *card;
    uint8_t *out;  // the message going out
    size_t size;
    bool announce;
    atomic_int refused;  // index, or -1; then `reason` belongs to pnic_card_call()
    char reason[REASON_MAX + 1];
    atomic_uint_fast32_t wished;  // one bit for every setting the phone wants to change
    atomic_int_fast32_t wish[POCKETNIC_MAX_SETTINGS];
    atomic_uint_fast32_t dirty;  // one bit for every value the phone does not know
} s = {.refused = -1};

typedef struct { uint8_t *at; size_t len; bool bad; } writer_t;

static void put(writer_t *w, const void *data, size_t len)
{
    if (w->at) {
        memcpy(w->at + w->len, data, len);
    }
    w->len += len;
}

static void put8(writer_t *w, uint8_t v) { put(w, &v, 1); }

static void put32(writer_t *w, int32_t v)
{
    uint32_t u = (uint32_t)v;
    uint8_t b[] = {(uint8_t)u, (uint8_t)(u >> 8), (uint8_t)(u >> 16), (uint8_t)(u >> 24)};
    put(w, b, 4);
}

static void record(writer_t *w, uint8_t tag, const void *data, size_t len)
{
    if (len > 255) {
        w->bad = true;
        return;
    }
    put8(w, tag);
    put8(w, (uint8_t)len);
    put(w, data, len);
}

static void text(writer_t *w, uint8_t tag, const char *t)
{
    if (t && *t) {
        record(w, tag, t, strlen(t));
    }
}

static int32_t choices(const char *options)
{
    int32_t n = 1;
    for (const char *c = options; *c; c++) {
        n += *c == '|';
    }
    return n;
}

static bool in_range(const pocketnic_setting_t *x, int32_t v)
{
    switch (x->type) {
    case POCKETNIC_SWITCH: return v == 0 || v == 1;
    case POCKETNIC_NUMBER: return v >= x->min && v <= x->max;
    case POCKETNIC_CHOICE: return v >= 0 && v < choices(x->options);
    case POCKETNIC_BUTTON: return true;
    }
    return false;
}

static void setting(writer_t *w, size_t i, const pocketnic_setting_t *x)
{
    const char *more = x->type == POCKETNIC_NUMBER ? x->unit : x->options;
    more = more ? more : "";
    bool needs_options = x->type == POCKETNIC_CHOICE || x->type == POCKETNIC_BUTTON;
    if (!x->label || !*x->label || (needs_options && !*more) || !in_range(x, x->value) || x->step < 0) {
        w->bad = true;
        return;
    }
    size_t label = strlen(x->label) + 1, len = 19 + label + strlen(more);
    if (len > 255) {
        w->bad = true;
        return;
    }
    put8(w, R_SETTING);
    put8(w, (uint8_t)len);
    put8(w, (uint8_t)i);
    put8(w, (uint8_t)x->type);
    put8(w, x->confirm ? F_CONFIRM : 0);
    put32(w, x->value);
    put32(w, x->min);
    put32(w, x->max);
    put32(w, x->step ? x->step : 1);
    put(w, x->label, label);
    put(w, more, strlen(more));
}

static void describe(writer_t *w, const pocketnic_card_t *c)
{
    put8(w, M_CARD);
    text(w, R_NAME, c->name);
    text(w, R_KIND, c->kind);
    text(w, R_MAKER, c->maker);
    if (c->color) {
        uint8_t rgb[] = {(uint8_t)(c->color >> 16), (uint8_t)(c->color >> 8), (uint8_t)c->color};
        record(w, R_COLOR, rgb, 3);
    }
    if (c->share.on_share) {
        uint8_t r[255];
        size_t n = pnic_share_describe(&c->share, r, sizeof(r));
        w->bad |= !n;
        record(w, R_SHARE, r, n);
    }
    const char *group = "";
    for (size_t i = 0; i < c->settings_count; i++) {
        const char *g = c->settings[i].group ? c->settings[i].group : "";
        if (strcmp(g, group) != 0) {
            record(w, R_GROUP, g, strlen(g));
            group = g;
        }
        setting(w, i, &c->settings[i]);
    }
}

bool pnic_card_init(const pocketnic_card_t *card)
{
    s.card = NULL;
    free(s.out);
    s.out = NULL;
    if (!card) {
        return true;
    }
    if (card->settings_count > POCKETNIC_MAX_SETTINGS || (card->settings_count && !card->settings)) {
        return false;
    }
    writer_t w = {0};
    describe(&w, card);
    // Room for the other messages too, which are shorter than most cards.
    size_t others = 1 + 5 * (size_t)POCKETNIC_MAX_SETTINGS;
    s.size = w.len > others ? w.len : others;
    if (w.bad || w.len > PNIC_CARD_MAX || !(s.out = malloc(s.size))) {
        return false;
    }
    s.card = card;
    atomic_store(&s.wished, 0);
    pnic_card_session();
    return true;
}

void pnic_card_session(void)
{
    s.announce = s.card;
    atomic_store(&s.refused, -1);
    atomic_store(&s.dirty, 0);
}

bool pnic_card_set_value(size_t index, int32_t value)
{
    if (!s.card || index >= s.card->settings_count || !in_range(&s.card->settings[index], value)) {
        return false;
    }
    s.card->settings[index].value = value;
    atomic_fetch_or(&s.dirty, 1u << index);
    return true;
}

static void refuse(size_t index, const char *why)
{
    // Not in the middle of a character, if a reason is too long.
    size_t n = strlen(why);
    if (n > REASON_MAX) {
        for (n = REASON_MAX; n && ((uint8_t)why[n] & 0xc0) == 0x80; n--) {
        }
    }
    memcpy(s.reason, why, n);
    s.reason[n] = 0;
    atomic_store(&s.refused, (int)index);
}

void pnic_card_receive(const uint8_t *m, size_t len)
{
    if (!s.card || len != 6 || m[0] != M_SET || m[1] >= s.card->settings_count) {
        return;
    }
    atomic_store(&s.wish[m[1]], (int32_t)(m[2] | (uint32_t)m[3] << 8 | (uint32_t)m[4] << 16 | (uint32_t)m[5] << 24));
    atomic_fetch_or(&s.wished, 1u << m[1]);
}

bool pnic_card_call(void)
{
    uint32_t wished = (uint32_t)atomic_load(&s.wished);
    if (!s.card || !wished || atomic_load(&s.refused) >= 0) {
        return false;
    }
    size_t i = 0;
    while (!(wished & 1u << i)) {
        i++;
    }
    atomic_fetch_and(&s.wished, ~(uint_fast32_t)(1u << i));  // first, so that a newer wish counts again
    int32_t v = (int32_t)atomic_load(&s.wish[i]);
    pocketnic_setting_t *x = &s.card->settings[i];
    if (!in_range(x, v)) {
        refuse(i, "Not possible");
        return true;
    }
    const char *why = s.card->on_change ? s.card->on_change(i, v) : NULL;
    if (why) {
        refuse(i, why);
        return true;
    }
    if (x->type != POCKETNIC_BUTTON) {
        x->value = v;
    }
    atomic_fetch_or(&s.dirty, 1u << i);  // tells the phone that it worked
    return true;
}

bool pnic_card_send(pnic_link_t *link)
{
    if (!s.card || !link->up || !link->cfg.messages || !pnic_message_idle(&link->message)) {
        return false;
    }
    writer_t w = {.at = s.out};
    if (s.announce) {
        writer_t check = {0};
        s.announce = false;
        atomic_store(&s.dirty, 0);  // the card holds all values
        describe(&check, s.card);
        if (check.bad || check.len > s.size) {  // the program changed it after the start
            return false;
        }
        describe(&w, s.card);
    } else if (atomic_load(&s.refused) >= 0) {
        int refused = atomic_load(&s.refused);
        put8(&w, M_REFUSED);
        put8(&w, (uint8_t)refused);
        put32(&w, s.card->settings[refused].value);
        put(&w, s.reason, strlen(s.reason));
        atomic_store(&s.refused, -1);
    } else {
        uint32_t dirty = (uint32_t)atomic_exchange(&s.dirty, 0);
        if (!dirty) {
            return false;
        }
        put8(&w, M_VALUES);
        for (size_t i = 0; i < s.card->settings_count; i++) {
            if (dirty & 1u << i) {
                put8(&w, (uint8_t)i);
                put32(&w, s.card->settings[i].value);
            }
        }
    }
    return pnic_message_start(&link->message, s.out, w.len);
}
