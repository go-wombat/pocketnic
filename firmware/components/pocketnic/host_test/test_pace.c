// SPDX-License-Identifier: Apache-2.0
// Host tests for pace. Run: tools/test.sh
#include <stdio.h>
#include <stdlib.h>

#include "../src/pnic_pace.h"

#define check(x) ((x) ? (void)0 : (fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x), abort()))

static void burst(pace_t *p, uint32_t *t, int packets)
{
    for (int i = 0; i < packets; i++) {
        pnic_pace_packet(p, *t += 100);
    }
}

static void test_normal(uint32_t t)
{
    pace_t p;
    pnic_pace_start(&p, t);
    burst(&p, &t, 20);
    check(pnic_pace_poll(&p, t, false) == PACE_KEEP);
    check(pnic_pace_wait(&p, t, false) == PACE_QUIET_MS);
    t += PACE_QUIET_MS - 1;
    check(pnic_pace_poll(&p, t, false) == PACE_KEEP);
    t++;
    check(pnic_pace_wait(&p, t, false) == 0);
    check(pnic_pace_poll(&p, t, false) == PACE_SLOW);
    check(pnic_pace_poll(&p, t, false) == PACE_KEEP);  // one request at a time
    check(pnic_pace_wait(&p, t, false) == PACE_FOREVER);
    pnic_pace_answer(&p, t, true);
    check(pnic_pace_wait(&p, t, true) == PACE_FOREVER);  // nothing wakes a silent board
    for (int i = 0; i < 10; i++) {  // keep-alives stay slow
        t += 15000;
        burst(&p, &t, 4);
        check(pnic_pace_poll(&p, t, true) == PACE_KEEP);
    }
    t += 15000;
    burst(&p, &t, PACE_BURST - 1);
    check(pnic_pace_poll(&p, t, true) == PACE_KEEP);
    burst(&p, &t, 1);
    check(pnic_pace_poll(&p, t, true) == PACE_FAST);  // a real request does not
    pnic_pace_answer(&p, t, false);
    check(pnic_pace_poll(&p, t, false) == PACE_KEEP);
    // One packet is enough if the board opens a connection. A refusal is retried unasked.
    t += PACE_QUIET_MS;
    check(pnic_pace_poll(&p, t, false) == PACE_SLOW);
    pnic_pace_answer(&p, t, true);
    t += 60000;
    pnic_pace_open(&p, t);
    check(pnic_pace_poll(&p, t, true) == PACE_FAST);
    pnic_pace_answer(&p, t, true);
    check(pnic_pace_wait(&p, t, true) == PACE_HURRY_MS && pnic_pace_poll(&p, t, true) == PACE_KEEP);
    t += PACE_HURRY_MS;
    check(pnic_pace_poll(&p, t, true) == PACE_FAST);
    pnic_pace_answer(&p, t, false);
    // Traffic that starts again right after slowing down is not held back.
    t += PACE_QUIET_MS;
    check(pnic_pace_poll(&p, t, false) == PACE_SLOW);
    burst(&p, &t, PACE_BURST);
    pnic_pace_answer(&p, t, true);
    check(pnic_pace_poll(&p, t, true) == PACE_FAST);
}

static void test_refusals(uint32_t t)
{
    pace_t p;
    pnic_pace_start(&p, t);
    t += PACE_QUIET_MS;
    for (unsigned i = 0; i < PACE_REFUSALS; i++) {
        check(pnic_pace_poll(&p, t, false) == PACE_SLOW);
        pnic_pace_answer(&p, t, false);
        if (i < PACE_REFUSALS - 1) {
            check(pnic_pace_poll(&p, t, false) == PACE_KEEP);
            check(pnic_pace_wait(&p, t, false) == PACE_RETRY_MS);
        }
        t += PACE_RETRY_MS;
    }
    check(pnic_pace_poll(&p, t, false) == PACE_KEEP && pnic_pace_wait(&p, t, false) == PACE_FOREVER);
    // Refusing to speed up is never final.
    pnic_pace_start(&p, t);
    for (int i = 0; i < 10; i++) {
        burst(&p, &t, PACE_BURST);
        check(pnic_pace_poll(&p, t, true) == PACE_FAST);
        pnic_pace_answer(&p, t, true);
        check(pnic_pace_poll(&p, t, true) == PACE_KEEP);
        t += PACE_HURRY_MS;
    }
    pnic_pace_answer(&p, t, false);  // unasked
    check(!p.asked);
}

int main(void)
{
    test_normal(0);
    test_normal(UINT32_MAX - 1500);  // the clock wraps around
    test_normal(UINT32_MAX - 40000);
    test_refusals(0);
    test_refusals(UINT32_MAX - 7000);
    puts("pace: all tests passed");
    return 0;
}
