// SPDX-License-Identifier: Apache-2.0
#include "pnic_notice.h"

#include <string.h>

enum { M_NOTICE = 8 };

static struct {
    struct { uint32_t number, at_ms; uint8_t len; char text[NOTICE_MAX]; } kept[NOTICE_KEPT];  // the oldest first
    size_t count;
    uint32_t last;     // number of the newest one
    uint32_t sending;  // 0 if none
    uint8_t out[5 + NOTICE_MAX];  // must stay until the phone has it
} s;

static void drop(size_t i)
{
    memmove(&s.kept[i], &s.kept[i + 1], (--s.count - i) * sizeof(s.kept[0]));
}

bool pnic_notice_add(const char *text, uint32_t now_ms)
{
    size_t len = text ? strnlen(text, NOTICE_MAX + 1) : 0;
    if (!len) {
        return false;
    }
    if (len > NOTICE_MAX) {
        len = NOTICE_MAX;
        while (len && ((uint8_t)text[len] & 0xc0) == 0x80) {
            len--;
        }
    }
    if (s.count == NOTICE_KEPT) {
        drop(0);
    }
    if (!++s.last) {
        s.last = 1;
    }
    s.kept[s.count].number = s.last;
    s.kept[s.count].at_ms = now_ms;
    s.kept[s.count].len = (uint8_t)len;
    memcpy(s.kept[s.count++].text, text, len);
    return true;
}

void pnic_notice_session(void) { s.sending = 0; }

bool pnic_notice_send(pnic_link_t *link, uint32_t now_ms)
{
    if (!link->up || !link->cfg.messages || !pnic_message_idle(&link->message)) {
        return false;
    }
    for (size_t i = 0; s.sending && i < s.count; i++) {
        if (s.kept[i].number == s.sending) {  // it has arrived
            drop(i);
            break;
        }
    }
    s.sending = 0;
    if (!s.count) {
        return false;
    }
    uint32_t age_s = (now_ms - s.kept[0].at_ms) / 1000;
    s.out[0] = M_NOTICE;
    for (int i = 0; i < 4; i++) {
        s.out[1 + i] = (uint8_t)(age_s >> (8 * i));
    }
    memcpy(s.out + 5, s.kept[0].text, s.kept[0].len);
    s.sending = s.kept[0].number;
    return pnic_message_start(&link->message, s.out, 5u + s.kept[0].len);
}
