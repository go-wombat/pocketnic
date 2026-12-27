// SPDX-License-Identifier: Apache-2.0
#include "pnic_pace.h"

void pnic_pace_start(pace_t *p, uint32_t now) { *p = (pace_t){.last_ms = now}; }

void pnic_pace_packet(pace_t *p, uint32_t now)
{
    if (now - p->last_ms > PACE_GAP_MS) {
        p->burst = 0;
    }
    if (p->burst < PACE_BURST) {
        p->burst++;
    }
    p->last_ms = now;
}

void pnic_pace_open(pace_t *p, uint32_t now)
{
    p->burst = PACE_BURST;
    p->last_ms = now;
}

static bool busy(const pace_t *p, uint32_t now) { return p->burst >= PACE_BURST && now - p->last_ms <= PACE_GAP_MS; }

static uint32_t left(uint32_t since, uint32_t limit, uint32_t now)
{
    uint32_t passed = now - since;
    return passed >= limit ? 0 : limit - passed;
}

uint32_t pnic_pace_wait(const pace_t *p, uint32_t now, bool slow)
{
    if (p->asked) {
        return PACE_FOREVER;
    }
    if (slow) {  // only a packet can change anything, and it wakes the caller
        return !busy(p, now) ? PACE_FOREVER : p->refused ? left(p->refused_ms, PACE_HURRY_MS, now) : 0;
    }
    if (p->refusals >= PACE_REFUSALS) {
        return PACE_FOREVER;
    }
    uint32_t quiet = left(p->last_ms, PACE_QUIET_MS, now);
    uint32_t retry = p->refused ? left(p->refused_ms, PACE_RETRY_MS, now) : 0;
    return quiet > retry ? quiet : retry;
}

pace_ask_t pnic_pace_poll(pace_t *p, uint32_t now, bool slow)
{
    if (pnic_pace_wait(p, now, slow)) {
        return PACE_KEEP;
    }
    p->asked = true;
    p->want_slow = !slow;
    return slow ? PACE_FAST : PACE_SLOW;
}

void pnic_pace_answer(pace_t *p, uint32_t now, bool slow)
{
    if (!p->asked) {
        return;  // the phone changed the timing by itself
    }
    p->asked = false;
    p->refused = slow != p->want_slow;
    if (p->refused) {
        p->refused_ms = now;
        if (p->want_slow && p->refusals < PACE_REFUSALS) {
            p->refusals++;
        }
    } else if (p->want_slow) {
        p->refusals = 0;
    }
}
