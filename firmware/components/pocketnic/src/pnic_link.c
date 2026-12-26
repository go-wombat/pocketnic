// SPDX-License-Identifier: Apache-2.0
#include "pnic_link.h"

#include <string.h>

// Header byte: version (2 bits) | type (4 bits) | first | last
enum { T_DATA = 0, T_HELLO = 1, T_HELLO_ACK = 2, T_CREDIT = 3, T_UPSTREAM = 4, T_CLOSE = 5, T_REPORT = 6 };
enum { F_FIRST = 0x02, F_LAST = 0x01 };
enum { LEN_DATA = 2, LEN_HELLO = 23, LEN_HELLO_ACK = 8, LEN_CREDIT = 3, LEN_UPSTREAM = 2, LEN_CLOSE = 2, LEN_REPORT = 6 };
enum { P_HELLO = 1, P_HELLO_ACK = 2, P_CREDIT = 4, P_UPSTREAM = 8, P_CLOSE = 16 };

#define HEADER(type) ((uint8_t)(PNIC_VERSION << 6 | (type) << 2))

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }

static bool valid_ipv4(const uint8_t *p, size_t len)
{
    size_t header = len ? (size_t)(p[0] & 0x0f) * 4 : 0;
    return len >= 20 && p[0] >> 4 == 4 && header >= 20 && header <= len && (size_t)(p[2] << 8 | p[3]) == len;
}

// Forgets both directions, including a packet that was only partly sent.
static void clear_session(pnic_link_t *l)
{
    l->tx_pkt = NULL;
    l->tx_len = l->tx_off = l->rx_len = 0;
    l->tx_index = l->tx_limit = l->rx_index = 0;
    l->rx_limit = l->window;
    l->rx_active = false;
    l->pending = 0;
}

static void set_down(pnic_link_t *l, int reason)
{
    bool was_up = l->up;
    l->up = false;
    clear_session(l);
    if (was_up || reason) {
        l->ops.state(l->ctx, false, &l->cfg, reason);
    }
}

static void set_up(pnic_link_t *l)
{
    l->up = true;
    l->stats.sessions++;
    l->ops.state(l->ctx, true, &l->cfg, 0);
}

bool pnic_link_init(pnic_link_t *l, pnic_role_t role, const pnic_ops_t *ops, void *ctx,
                    uint8_t *rx_buf, size_t rx_cap, uint8_t window)
{
    if (!rx_buf || rx_cap < PNIC_MTU_MIN || window < 2 || window > PNIC_WINDOW_MAX) {
        return false;
    }
    memset(l, 0, sizeof(*l));
    l->role = role;
    l->ops = *ops;
    l->ctx = ctx;
    l->rx_buf = rx_buf;
    l->rx_cap = rx_cap;
    l->window = window;
    clear_session(l);
    return true;
}

void pnic_link_offer(pnic_link_t *l, const pnic_config_t *cfg)
{
    set_down(l, 0);
    l->cfg = *cfg;
    if (l->connected) {
        l->pending = P_HELLO;
    }
}

void pnic_link_set_pdu_max(pnic_link_t *l, uint16_t pdu_max) { l->pdu_max = pdu_max; }

void pnic_link_connected(pnic_link_t *l, uint16_t pdu_max)
{
    set_down(l, 0);
    l->connected = true;
    l->pdu_max = pdu_max;
    if (l->role == PNIC_GATEWAY) {
        l->pending = P_HELLO;
    }
}

void pnic_link_disconnected(pnic_link_t *l)
{
    l->connected = false;
    set_down(l, 0);
}

void pnic_link_set_upstream(pnic_link_t *l, bool upstream)
{
    if (l->role == PNIC_GATEWAY && l->cfg.upstream != upstream) {
        l->cfg.upstream = upstream;
        if (l->up) {
            l->pending |= P_UPSTREAM;
        }
    }
}

void pnic_link_close(pnic_link_t *l, pnic_close_t reason)
{
    set_down(l, 0);
    if (l->connected) {
        l->close_reason = (uint8_t)reason;
        l->pending = P_CLOSE;
    }
}

static void fault(pnic_link_t *l, pnic_close_t reason)
{
    l->stats.faults++;
    set_down(l, reason);
    l->close_reason = (uint8_t)reason;
    l->pending = P_CLOSE;
}

static void receive_data(pnic_link_t *l, const uint8_t *pdu, size_t len)
{
    uint8_t gap = (uint8_t)(pdu[1] - (uint8_t)l->rx_index);
    if (gap >= 128) {  // already seen: whatever is being assembled cannot be trusted
        l->stats.rx_duplicates++;
        l->rx_active = false;
        return;
    }
    if (gap >= (uint16_t)(l->rx_limit - l->rx_index)) {
        fault(l, PNIC_CLOSE_PROTOCOL);
        return;
    }
    if (gap) {
        l->stats.rx_gaps++;
        l->rx_active = false;
    }
    // Lost fragments used up credit too, so count them as consumed.
    l->rx_index = (uint16_t)(l->rx_index + gap + 1);
    l->stats.rx_fragments++;
    if ((uint16_t)(l->rx_index + l->window - l->rx_limit) >= (l->window + 1) / 2) {
        l->pending |= P_CREDIT;
    }

    if (pdu[0] & F_FIRST) {
        if (l->rx_active) {
            l->stats.rx_bad_packets++;
        }
        l->rx_active = true;
        l->rx_len = 0;
    } else if (!l->rx_active) {
        return;  // rest of a packet that was already discarded
    }
    size_t n = len - LEN_DATA;
    if (n > l->cfg.ip_mtu - l->rx_len) {
        l->stats.rx_bad_packets++;
        l->rx_active = false;
        return;
    }
    memcpy(l->rx_buf + l->rx_len, pdu + LEN_DATA, n);
    l->rx_len += n;
    if (pdu[0] & F_LAST) {
        l->rx_active = false;
        // The IP length also exposes fragments shortened by the transport.
        if (valid_ipv4(l->rx_buf, l->rx_len)) {
            l->stats.rx_packets++;
            l->ops.packet(l->ctx, l->rx_buf, l->rx_len);
        } else {
            l->stats.rx_bad_packets++;
        }
    }
}

static void receive_hello(pnic_link_t *l, const uint8_t *p)
{
    pnic_config_t c = {.session = get32(p + 1), .ip_mtu = get16(p + 5), .prefix = p[8], .upstream = p[9] & 1};
    uint8_t credit = p[7];
    memcpy(c.board_ip, p + 10, 4);
    memcpy(c.gateway_ip, p + 14, 4);
    memcpy(c.dns_ip, p + 18, 4);
    // p[22] is reserved.
    set_down(l, 0);
    if (c.ip_mtu < PNIC_MTU_MIN || c.prefix > 32 || !credit || credit > PNIC_WINDOW_MAX) {
        l->stats.rx_bad_pdus++;
        fault(l, PNIC_CLOSE_PROTOCOL);
        return;
    }
    if (c.ip_mtu > l->rx_cap) {
        c.ip_mtu = (uint16_t)l->rx_cap;
    }
    l->cfg = c;
    l->tx_limit = credit;
    l->pending = P_HELLO_ACK;  // the session starts once this has been sent
}

void pnic_link_receive(pnic_link_t *l, const uint8_t *pdu, size_t len)
{
    if (!l->connected || len < 1) {
        return;
    }
    uint8_t type = pdu[0] >> 2 & 0x0f;
    if (pdu[0] >> 6 != PNIC_VERSION) {
        l->stats.rx_bad_pdus++;
        // A CLOSE is never answered with a CLOSE, so two versions cannot loop.
        if (type == T_HELLO && l->role == PNIC_BOARD) {
            fault(l, PNIC_CLOSE_VERSION);
        }
        return;
    }
    if (type == T_DATA && len > LEN_DATA) {
        if (l->up) {
            receive_data(l, pdu, len);
        }
    } else if (type == T_HELLO && len == LEN_HELLO && l->role == PNIC_BOARD) {
        receive_hello(l, pdu);
    } else if (type == T_HELLO_ACK && len == LEN_HELLO_ACK && l->role == PNIC_GATEWAY) {
        uint16_t mtu = get16(pdu + 5);
        if (l->up || l->pending & P_HELLO || get32(pdu + 1) != l->cfg.session) {
            return;  // answer to an earlier session
        }
        if (mtu < PNIC_MTU_MIN || mtu > l->cfg.ip_mtu || !pdu[7] || pdu[7] > PNIC_WINDOW_MAX) {
            l->stats.rx_bad_pdus++;
            fault(l, PNIC_CLOSE_PROTOCOL);
            return;
        }
        l->cfg.ip_mtu = mtu;
        l->tx_limit = pdu[7];
        set_up(l);
    } else if (type == T_CREDIT && len == LEN_CREDIT) {
        if (l->up) {
            // Absolute limit, so a lost or repeated CREDIT does no lasting harm.
            uint16_t limit = get16(pdu + 1);
            if ((uint16_t)(limit - l->tx_index) <= PNIC_WINDOW_MAX && (uint16_t)(limit - l->tx_limit) < 0x8000) {
                l->tx_limit = limit;
            } else {
                l->stats.rx_bad_pdus++;
            }
        }
    } else if (type == T_UPSTREAM && len == LEN_UPSTREAM && l->role == PNIC_BOARD) {
        if (l->up && l->cfg.upstream != (pdu[1] & 1)) {
            l->cfg.upstream = pdu[1] & 1;
            l->ops.state(l->ctx, true, &l->cfg, 0);
        }
    } else if (type == T_REPORT && len > LEN_REPORT && l->role == PNIC_GATEWAY) {
        if (l->up && l->ops.report) {
            l->ops.report(l->ctx, pdu[1] & 1, get32(pdu + 2), (const char *)pdu + LEN_REPORT, len - LEN_REPORT);
        }
    } else if (type == T_CLOSE && len == LEN_CLOSE) {
        set_down(l, pdu[1] ? pdu[1] : PNIC_CLOSE_PROTOCOL);
    } else {
        l->stats.rx_bad_pdus++;
    }
}

bool pnic_link_transmit(pnic_link_t *l, const uint8_t *ip, size_t len)
{
    if (!l->up || l->tx_pkt || len > l->cfg.ip_mtu || !valid_ipv4(ip, len)) {
        return false;
    }
    l->tx_pkt = ip;
    l->tx_len = len;
    l->tx_off = 0;
    return true;
}

bool pnic_link_tx_idle(const pnic_link_t *l) { return !l->tx_pkt; }

static bool send_pdu(pnic_link_t *l, const uint8_t *pdu, size_t len)
{
    if (l->ops.send(l->ctx, pdu, len)) {
        return true;
    }
    l->stats.tx_blocked_radio++;
    return false;
}

bool pnic_link_report(pnic_link_t *l, bool problem, uint32_t age_ms, const char *text, size_t len)
{
    if (l->role != PNIC_BOARD || !l->up || l->pending || l->pdu_max < PNIC_ATT_MIN || !len) {
        return false;
    }
    uint8_t b[LEN_REPORT + PNIC_REPORT_MAX];
    size_t max = (l->pdu_max < sizeof(b) ? l->pdu_max : sizeof(b)) - LEN_REPORT;
    size_t n = len < max ? len : max;
    b[0] = HEADER(T_REPORT);
    b[1] = problem;
    put32(b + 2, age_ms);
    memcpy(b + LEN_REPORT, text, n);
    return send_pdu(l, b, LEN_REPORT + n);
}

static bool send_control(pnic_link_t *l)
{
    uint8_t b[LEN_HELLO] = {0};
    while (l->pending) {
        uint8_t bit = l->pending & (uint8_t)-l->pending;
        size_t len = 0;
        switch (bit) {
        case P_HELLO:
            b[0] = HEADER(T_HELLO);
            put32(b + 1, l->cfg.session);
            put16(b + 5, l->cfg.ip_mtu);
            b[7] = l->window;
            b[8] = l->cfg.prefix;
            b[9] = l->cfg.upstream;
            memcpy(b + 10, l->cfg.board_ip, 4);
            memcpy(b + 14, l->cfg.gateway_ip, 4);
            memcpy(b + 18, l->cfg.dns_ip, 4);
            b[22] = 0;
            len = LEN_HELLO;
            break;
        case P_HELLO_ACK:
            b[0] = HEADER(T_HELLO_ACK);
            put32(b + 1, l->cfg.session);
            put16(b + 5, l->cfg.ip_mtu);
            b[7] = l->window;
            len = LEN_HELLO_ACK;
            break;
        case P_CREDIT:
            b[0] = HEADER(T_CREDIT);
            put16(b + 1, (uint16_t)(l->rx_index + l->window));
            len = LEN_CREDIT;
            break;
        case P_UPSTREAM:
            b[0] = HEADER(T_UPSTREAM);
            b[1] = l->cfg.upstream;
            len = LEN_UPSTREAM;
            break;
        default:
            b[0] = HEADER(T_CLOSE);
            b[1] = l->close_reason;
            len = LEN_CLOSE;
            break;
        }
        if (!send_pdu(l, b, len)) {
            return false;
        }
        l->pending &= (uint8_t)~bit;
        if (bit == P_CREDIT) {
            l->rx_limit = (uint16_t)(l->rx_index + l->window);
        } else if (bit == P_HELLO_ACK) {
            set_up(l);
        }
    }
    return true;
}

void pnic_link_poll(pnic_link_t *l)
{
    if (!l->connected || l->pdu_max < PNIC_ATT_MIN || !send_control(l)) {
        return;
    }
    while (l->up && l->tx_pkt) {
        if (l->tx_index == l->tx_limit) {
            l->stats.tx_blocked_credit++;
            return;
        }
        uint8_t b[LEN_DATA + 512];
        size_t max = (l->pdu_max < sizeof(b) ? l->pdu_max : sizeof(b)) - LEN_DATA;
        size_t left = l->tx_len - l->tx_off;
        size_t n = left < max ? left : max;
        b[0] = (uint8_t)(HEADER(T_DATA) | (l->tx_off ? 0 : F_FIRST) | (n == left ? F_LAST : 0));
        b[1] = (uint8_t)l->tx_index;
        memcpy(b + LEN_DATA, l->tx_pkt + l->tx_off, n);
        if (!send_pdu(l, b, LEN_DATA + n)) {
            return;
        }
        l->tx_index++;
        l->stats.tx_fragments++;
        l->tx_off += n;
        if (l->tx_off == l->tx_len) {
            l->tx_pkt = NULL;
            l->stats.tx_packets++;
        }
    }
}
