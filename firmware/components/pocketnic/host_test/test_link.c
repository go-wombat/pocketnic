// SPDX-License-Identifier: Apache-2.0
// Host tests for pnic_link: fixed vectors, targeted faults, then seeded random
// runs with loss, duplicates, truncation, blocked radios and reconnects.
// Run: tools/test.sh
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pnic_link.h"

#undef assert
#define assert(x) ((x) ? (void)0 : (fprintf(stderr, "FAIL %s:%d %s (seed %u)\n", __FILE__, __LINE__, #x, seed), abort()))

enum { QUEUE = 256, WINDOW = 8 };
typedef struct { uint8_t b[600]; size_t len; } pdu_t;
typedef struct end {
    pnic_link_t link;
    uint8_t rx[PNIC_MTU_MAX], tx[PNIC_MTU_MAX];
    pdu_t q[QUEUE];  // PDUs travelling towards the peer
    int head, count, budget, data_in_flight_max;
    uint32_t got, last_id, epoch;
    int ups, downs, reason;
    struct end *peer;
} end_t;

static unsigned seed;
static uint32_t rng_state;
static uint32_t rnd(uint32_t n)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state % n;
}

static uint32_t epoch;  // changes whenever a new session is offered
static const uint32_t SESSION = 0xA1B20000;

// Packet: IPv4 header, then the sender's session, id and a pattern from both.
static size_t make(uint8_t *p, size_t len, uint32_t id, uint32_t ep)
{
    memset(p, 0, 20);
    p[0] = 0x45;
    p[2] = (uint8_t)(len >> 8);
    p[3] = (uint8_t)len;
    memcpy(p + 20, &ep, 4);
    memcpy(p + 24, &id, 4);
    for (size_t i = 28; i < len; i++) {
        p[i] = (uint8_t)(id * 31 + ep * 7 + i);
    }
    return len;
}

static bool on_send(void *ctx, const uint8_t *pdu, size_t len)
{
    end_t *e = ctx;
    if (e->budget == 0 || e->count == QUEUE) {
        return false;
    }
    if (e->budget > 0) {
        e->budget--;
    }
    assert(len <= e->link.pdu_max);
    pdu_t *slot = &e->q[(e->head + e->count++) % QUEUE];
    memcpy(slot->b, pdu, len);
    slot->len = len;
    return true;
}

static void on_packet(void *ctx, const uint8_t *p, size_t len)
{
    end_t *e = ctx;
    uint32_t ep, id;
    memcpy(&ep, p + 20, 4);
    memcpy(&id, p + 24, 4);
    assert(len >= 28 && len <= e->link.cfg.ip_mtu);
    assert(ep == e->link.cfg.session);  // never from another session
    assert(id > e->last_id);            // never repeated or reordered
    for (size_t i = 28; i < len; i++) {
        assert(p[i] == (uint8_t)(id * 31 + ep * 7 + i));
    }
    e->last_id = id;
    e->got++;
}

static void on_state(void *ctx, bool up, const pnic_config_t *cfg, int reason)
{
    end_t *e = ctx;
    if (up && cfg->session != e->epoch) {
        e->epoch = cfg->session;
        e->last_id = 0;
    }
    up ? e->ups++ : e->downs++;
    e->reason = reason;
}

static struct { int count; bool problem; uint32_t age; char text[PNIC_REPORT_MAX]; size_t len; } report;
static void on_report(void *ctx, bool problem, uint32_t age, const char *text, size_t len)
{
    assert(((end_t *)ctx)->link.role == PNIC_GATEWAY && len > 0 && len <= 600);
    report.count++;
    report.problem = problem;
    report.age = age;
    report.len = len < sizeof(report.text) ? len : sizeof(report.text);
    memcpy(report.text, text, report.len);
}

static const pnic_ops_t OPS = {on_send, on_packet, on_state, on_report};
static end_t board, gw;

static void offer(void)
{
    epoch++;
    pnic_config_t c = {.session = SESSION + epoch, .ip_mtu = 1280, .board_ip = {192, 0, 0, 2},
                       .gateway_ip = {192, 0, 0, 1}, .dns_ip = {192, 0, 0, 1}, .prefix = 29, .upstream = true};
    pnic_link_offer(&gw.link, &c);
}

static void setup(uint16_t pdu_max)
{
    memset(&board, 0, sizeof(board));
    memset(&gw, 0, sizeof(gw));
    board.peer = &gw;
    gw.peer = &board;
    board.budget = gw.budget = -1;
    assert(pnic_link_init(&board.link, PNIC_BOARD, &OPS, &board, board.rx, sizeof(board.rx), WINDOW));
    assert(pnic_link_init(&gw.link, PNIC_GATEWAY, &OPS, &gw, gw.rx, sizeof(gw.rx), WINDOW));
    offer();
    pnic_link_connected(&board.link, pdu_max);
    pnic_link_connected(&gw.link, pdu_max);
}

static bool deliver(end_t *from)
{
    if (!from->count) {
        return false;
    }
    pdu_t p = from->q[from->head];
    from->head = (from->head + 1) % QUEUE;
    from->count--;
    // Exact-size heap copy so that AddressSanitizer sees any overread.
    uint8_t *x = malloc(p.len ? p.len : 1);
    memcpy(x, p.b, p.len);
    pnic_link_receive(&from->peer->link, x, p.len);
    free(x);
    return true;
}

static void settle(void)
{
    bool more = true;
    while (more) {
        pnic_link_poll(&board.link);
        pnic_link_poll(&gw.link);
        more = deliver(&board);
        more |= deliver(&gw);
    }
}

static bool push(end_t *e, size_t len, uint32_t id)
{
    if (!pnic_link_tx_idle(&e->link)) {
        return false;
    }
    return pnic_link_transmit(&e->link, e->tx, make(e->tx, len, id, e->link.cfg.session));
}

static void test_vectors(void)
{
    static const uint8_t HELLO[] = {0x44, 0x01, 0x00, 0xb2, 0xa1, 0x00, 0x05, 0x08, 0x1d, 0x01, 192, 0,
                                    0,    2,    192,  0,    0,    1,    192,  0,    0,    1,    0};
    static const uint8_t ACK[] = {0x48, 0x01, 0x00, 0xb2, 0xa1, 0x00, 0x05, 0x08};
    epoch = 0;
    setup(182);
    pnic_link_poll(&gw.link);
    assert(gw.count == 1 && gw.q[0].len == sizeof(HELLO) && !memcmp(gw.q[0].b, HELLO, sizeof(HELLO)));
    deliver(&gw);
    pnic_link_poll(&board.link);
    assert(board.q[0].len == sizeof(ACK) && !memcmp(board.q[0].b, ACK, sizeof(ACK)));
    settle();
    assert(board.link.up && gw.link.up && board.link.cfg.board_ip[3] == 2 && board.link.cfg.prefix == 29);
    assert(push(&board, 200, 1));
    pnic_link_poll(&board.link);
    assert(board.count == 2);
    pdu_t *a = &board.q[board.head], *b = &board.q[(board.head + 1) % QUEUE];
    assert(a->len == 182 && a->b[0] == 0x42 && a->b[1] == 0);
    assert(b->len == 22 && b->b[0] == 0x41 && b->b[1] == 1);
    settle();
    assert(gw.got == 1);
}

static void test_sizes(void)
{
    static const uint16_t pdus[] = {24, 100, 182, 244, 512, 514, 1000};
    for (size_t i = 0; i < sizeof(pdus) / sizeof(*pdus); i++) {
        setup(pdus[i]);
        settle();
        uint32_t id = 0;
        for (size_t len = 28; len <= 1280; len += 1 + len / 9) {
            id++;
            assert(push(&board, len, id) && push(&gw, len, id));
            settle();
        }
        assert(push(&board, 1280, ++id));
        settle();
        assert(board.got == id - 1 && gw.got == id);
        assert(!push(&board, 1281, id));
    }
    setup(23);  // below the minimum: nothing may be sent
    settle();
    assert(!board.link.up && gw.count == 0);
}

static void test_credit(void)
{
    setup(100);
    settle();
    assert(push(&board, 1280, 1));
    pnic_link_poll(&board.link);
    assert(board.count == WINDOW && !pnic_link_tx_idle(&board.link));  // stops at the limit
    pnic_link_poll(&board.link);
    assert(board.count == WINDOW);
    settle();
    assert(gw.got == 1);
    // A sender that ignores credit ends the session on both sides.
    uint8_t rogue[3] = {0x42, 0, 0};
    for (int i = 0; i <= WINDOW; i++) {
        rogue[1] = (uint8_t)(gw.link.rx_index + (gw.link.up ? 0 : i));
        if (gw.link.up) {
            pnic_link_receive(&gw.link, rogue, 3);
        }
    }
    assert(!gw.link.up && gw.link.stats.faults == 1);
    settle();
    assert(!board.link.up && board.reason == PNIC_CLOSE_PROTOCOL);
    offer();
    settle();
    assert(board.link.up && gw.link.up);
}

static void test_restart_mid_packet(void)
{
    setup(100);
    settle();
    assert(push(&board, 1280, 1) && push(&gw, 1280, 1));
    pnic_link_poll(&board.link);
    pnic_link_poll(&gw.link);
    for (int i = 0; i < 3; i++) {
        deliver(&board);
        deliver(&gw);
    }
    offer();  // gateway restarts on the same connection with old PDUs in flight
    settle();
    assert(board.link.up && gw.link.up && board.got == 0 && gw.got == 0);
    assert(pnic_link_tx_idle(&board.link) && push(&board, 600, 1));
    settle();
    assert(gw.got == 1 && !gw.link.stats.rx_bad_pdus && !board.link.stats.rx_bad_pdus);
}

static void drop(end_t *e)
{
    assert(e->count);
    e->head = (e->head + 1) % QUEUE;
    e->count--;
}

static void test_splice_duplicate_oversize(void)
{
    // A = a0 a1 a2, B = b0 b1 b2. Losing a1 a2 b0 leaves a0 b1 b2, which has the
    // right length and must still be rejected.
    setup(100);
    settle();
    assert(push(&board, 280, 1));
    pnic_link_poll(&board.link);
    assert(push(&board, 280, 2));
    pnic_link_poll(&board.link);
    assert(board.count == 6);
    deliver(&board);
    drop(&board), drop(&board), drop(&board);
    settle();
    assert(gw.got == 0 && gw.link.up && gw.link.stats.rx_gaps == 1);

    // A repeated fragment spoils its packet but not the session.
    assert(push(&board, 280, 3));
    pnic_link_poll(&board.link);
    pdu_t first = board.q[board.head];
    deliver(&board);
    pnic_link_receive(&gw.link, first.b, first.len);
    settle();
    assert(gw.got == 0 && gw.link.up && gw.link.stats.rx_duplicates == 1);
    assert(push(&board, 280, 4));
    settle();
    assert(gw.got == 1);

    // A packet that never ends must not outgrow the agreed MTU.
    uint32_t bad = gw.link.stats.rx_bad_packets;
    uint8_t big[502] = {0x42};
    for (int i = 0; i < 4; i++) {
        big[0] = i ? 0x40 : 0x42;
        big[1] = (uint8_t)gw.link.rx_index;
        pnic_link_receive(&gw.link, big, sizeof(big));
        assert(gw.link.rx_len <= gw.link.cfg.ip_mtu);
    }
    assert(gw.link.stats.rx_bad_packets == bad + 1);
}

static void test_upstream_and_version(void)
{
    setup(182);
    settle();
    pnic_link_set_upstream(&gw.link, false);
    settle();
    assert(board.link.up && !board.link.cfg.upstream && board.ups == 2);
    uint8_t v2[23] = {0x84};
    pnic_link_receive(&board.link, v2, sizeof(v2));
    assert(!board.link.up && board.reason == PNIC_CLOSE_VERSION);
    settle();
    assert(!gw.link.up && gw.reason == PNIC_CLOSE_VERSION);
}

static void test_report(void)
{
    static const uint8_t PDU[] = {0x58, 1, 0x04, 0x03, 0x02, 0x01, 'h', 'i'};
    memset(&report, 0, sizeof(report));
    setup(100);
    assert(!pnic_link_report(&board.link, true, 0, "early", 5));  // no session yet
    settle();
    assert(pnic_link_report(&board.link, true, 0x01020304, "hi", 2));
    assert(board.count == 1 && board.q[board.head].len == sizeof(PDU) && !memcmp(board.q[board.head].b, PDU, sizeof(PDU)));
    settle();
    assert(report.count == 1 && report.problem && report.age == 0x01020304 && report.len == 2 && !memcmp(report.text, "hi", 2));

    // Between the fragments of a packet, and cut to the PDU size.
    char text[400];
    memset(text, 'x', sizeof(text));
    assert(push(&board, 1280, 1));
    pnic_link_poll(&board.link);
    assert(!pnic_link_tx_idle(&board.link) && pnic_link_report(&board.link, false, 5, text, sizeof(text)));
    settle();
    assert(gw.got == 1 && report.count == 2 && !report.problem && report.len == 94);
    setup(500);
    settle();
    assert(pnic_link_report(&board.link, false, 5, text, sizeof(text)));
    settle();
    assert(report.count == 3 && report.len == PNIC_REPORT_MAX);

    // A busy radio refuses it, only the board sends it, and a receiver may ignore it.
    board.budget = 0;
    assert(!pnic_link_report(&board.link, true, 0, "x", 1));
    board.budget = -1;
    assert(!pnic_link_report(&gw.link, true, 0, "x", 1) && !pnic_link_report(&board.link, true, 0, "", 0));
    gw.link.ops.report = NULL;
    assert(pnic_link_report(&board.link, true, 0, "x", 1));
    settle();
    assert(report.count == 3 && gw.link.up && !gw.link.stats.rx_bad_pdus);
}

// Faults that BLE should prevent but a buggy peer or a dropped write could cause.
static void test_random(unsigned s, bool faults)
{
    seed = s;
    rng_state = s * 2654435761u + 1;
    setup((uint16_t)(24 + rnd(500)));
    uint32_t id = 0, offered[2] = {0, 0};
    for (int step = 0; step < 3000; step++) {
        end_t *e = rnd(2) ? &board : &gw;
        switch (rnd(faults ? 12 : 6)) {
        case 0: case 1: {
            id++;
            offered[e == &gw] += push(e, 28 + rnd(1253), id);
            break;
        }
        case 2: e->budget = rnd(3) ? -1 : (int)rnd(4); break;
        case 3: case 4: case 5: pnic_link_poll(&e->link); deliver(e);
                if (!rnd(8)) { pnic_link_report(&board.link, true, 0, "report", 6); } break;
        case 6: if (e->count && !rnd(4)) { e->head = (e->head + 1) % QUEUE; e->count--; } break;  // loss
        case 7: if (e->count && !rnd(4)) { pdu_t *p = &e->q[e->head]; p->len = rnd((uint32_t)p->len + 1); } break;
        case 8: if (e->count && !rnd(4)) { pdu_t p = e->q[e->head]; int c = e->count; deliver(e);
                    if (c < QUEUE) { e->head = (e->head + QUEUE - 1) % QUEUE; e->q[e->head] = p; e->count++; } } break;
        case 9: if (!rnd(10)) { uint16_t m = (uint16_t)(24 + rnd(500));  // MTU change; PDUs already queued keep their size
                    pnic_link_set_pdu_max(&e->link, m); } break;
        case 10: if (!rnd(40)) {  // connection lost: everything in flight is gone
                    board.count = gw.count = 0;
                    pnic_link_disconnected(&board.link); pnic_link_disconnected(&gw.link);
                    offer();
                    pnic_link_connected(&board.link, 185); pnic_link_connected(&gw.link, 185); } break;
        case 11: if (!rnd(40)) { offer(); } break;
        }
        assert((uint16_t)(board.link.tx_limit - board.link.tx_index) <= PNIC_WINDOW_MAX);
    }
    board.budget = gw.budget = -1;
    if (!faults) {
        settle();
        assert(gw.got == offered[0] && board.got == offered[1]);
        assert(!gw.link.stats.rx_gaps && !gw.link.stats.rx_bad_packets && !board.link.stats.faults);
    } else {  // whatever happened, a new session must work
        settle();
        offer();
            settle();
        uint32_t before = gw.got;
        assert(board.link.up && gw.link.up && push(&board, 1280, 1));
        settle();
        assert(gw.got == before + 1);
    }
}

// Arbitrary bytes. Content may be anything valid, so only memory safety and
// limits are checked, by the sanitizers and the checks below.
static uint32_t noise_packets;
static void noise_packet(void *ctx, const uint8_t *p, size_t len)
{
    end_t *e = ctx;
    assert(len >= 20 && len <= e->link.cfg.ip_mtu && len <= sizeof(e->rx) && p[0] >> 4 == 4);
    noise_packets++;
}

static void test_noise(unsigned s)
{
    seed = s;
    rng_state = s * 40503u + 7;
    setup(185);
    settle();
    end_t *e = s & 1 ? &board : &gw;
    e->link.ops.packet = noise_packet;
    for (int i = 0; i < 2000; i++) {
        size_t len = rnd(40) ? rnd(60) : rnd(600);
        uint8_t *x = malloc(len ? len : 1);
        for (size_t k = 0; k < len; k++) {
            x[k] = (uint8_t)rnd(256);
        }
        if (len > 6 && rnd(8)) {  // mostly well-formed headers, to get past the first checks
            x[0] = (uint8_t)(0x40 | (rnd(3) ? rnd(4) : rnd(24)));
            x[1] = (uint8_t)(rnd(6) ? e->link.rx_index : x[1]);
            x[2] = 0x45; x[4] = 0; x[5] = (uint8_t)(len - 2);
        }
        pnic_link_receive(&e->link, x, len);
        free(x);
        e->count = 0;
        pnic_link_poll(&e->link);
        if (!e->link.up && !rnd(4)) {
            e->peer->count = 0;
            offer();
            settle();
        }
    }
}

int main(void)
{
    test_vectors();
    test_sizes();
    test_credit();
    test_restart_mid_packet();
    test_splice_duplicate_oversize();
    test_upstream_and_version();
    test_report();
    for (unsigned s = 1; s <= 3000; s++) {
        test_random(s, false);
        test_random(s, true);
        test_noise(s);
    }
    assert(noise_packets > 1000);
    printf("link: all tests passed, link state %zu bytes, noise packets %u\n", sizeof(pnic_link_t), noise_packets);
    return 0;
}
