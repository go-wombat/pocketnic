// SPDX-License-Identifier: Apache-2.0
#include "pnic_clock.h"

#include <string.h>

enum { M_ASK_TIME = 7, M_TIME = 7 };  // to and from the phone
enum { AGAIN_MS = 12 * 3600 * 1000 };
static const int64_t EARLIEST = 1735689600000, LATEST = 4102444800000;  // the years 2025 to 2099

static struct {
    bool due;
    uint32_t asked_ms;
} s;

void pnic_clock_session(void) { s.due = true; }

bool pnic_clock_send(pnic_link_t *link, uint32_t now_ms)
{
    static const uint8_t ASK[] = {M_ASK_TIME};
    if (!link->up || !link->cfg.messages || !pnic_message_idle(&link->message) || (!s.due && now_ms - s.asked_ms < AGAIN_MS)) {
        return false;
    }
    s.due = false;
    s.asked_ms = now_ms;
    return pnic_message_start(&link->message, ASK, sizeof(ASK));
}

bool pnic_clock_receive(const uint8_t *m, size_t len, pnic_clock_t *out)
{
    if (len < 10 || m[0] != M_TIME || len - 9 > CLOCK_ZONE_MAX) {
        return false;
    }
    uint64_t ms = 0;
    for (int i = 0; i < 8; i++) {
        ms |= (uint64_t)m[1 + i] << (8 * i);
    }
    for (size_t i = 9; i < len; i++) {
        if (m[i] <= ' ' || m[i] > '~') {
            return false;
        }
    }
    out->unix_ms = (int64_t)ms;
    memcpy(out->zone, m + 9, len - 9);
    out->zone[len - 9] = 0;
    return out->unix_ms >= EARLIEST && out->unix_ms < LATEST;
}
