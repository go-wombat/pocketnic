// SPDX-License-Identifier: Apache-2.0
#include "pnic_message.h"

#include <string.h>

#include "pnic_link.h"

enum { T_MESSAGE = 7, T_MESSAGE_ACK = 8, F_FIRST = 0x02, F_LAST = 0x01, HEAD = 2 };

#define HEADER(type) ((uint8_t)(PNIC_VERSION << 6 | (type) << 2))

void pnic_message_reset(pnic_message_t *m) { pnic_message_init(m, m->rx, m->rx_cap); }

void pnic_message_init(pnic_message_t *m, uint8_t *rx, size_t rx_cap) { *m = (pnic_message_t){.rx = rx, .rx_cap = rx_cap}; }

bool pnic_message_idle(const pnic_message_t *m) { return !m->tx; }

bool pnic_message_start(pnic_message_t *m, const uint8_t *data, size_t len)
{
    if (m->tx || !len) {
        return false;
    }
    m->tx = data;
    m->tx_len = len;
    m->tx_off = m->tx_part = 0;
    m->tx_waiting = false;
    return true;
}

void pnic_message_retry(pnic_message_t *m) { m->tx_waiting = false; }

bool pnic_message_poll(pnic_message_t *m, size_t pdu_max, pnic_message_send_t send, void *ctx)
{
    uint8_t b[HEAD + 242];
    if (m->ack_due) {
        b[0] = HEADER(T_MESSAGE_ACK);
        b[1] = m->ack;
        if (!send(ctx, b, HEAD)) {
            return false;
        }
        m->ack_due = false;
    }
    if (!m->tx || m->tx_waiting) {
        return true;
    }
    size_t max = (pdu_max < sizeof(b) ? pdu_max : sizeof(b)) - HEAD, left = m->tx_len - m->tx_off;
    // A repeated piece keeps its size: the first copy may have arrived.
    size_t n = m->tx_part ? m->tx_part : left < max ? left : max;
    if (n > max) {
        return true;
    }
    b[0] = (uint8_t)(HEADER(T_MESSAGE) | (m->tx_off ? 0 : F_FIRST) | (n == left ? F_LAST : 0));
    b[1] = m->tx_seq;
    memcpy(b + HEAD, m->tx + m->tx_off, n);
    if (!send(ctx, b, HEAD + n)) {
        return false;
    }
    m->tx_part = n;
    m->tx_waiting = true;
    return true;
}

bool pnic_message_owns(const uint8_t *pdu, size_t len)
{
    uint8_t type = len ? pdu[0] >> 2 & 0x0f : 0;
    return (type == T_MESSAGE && len > HEAD) || (type == T_MESSAGE_ACK && len == HEAD);
}

size_t pnic_message_receive(pnic_message_t *m, const uint8_t *pdu, size_t len)
{
    if ((pdu[0] >> 2 & 0x0f) == T_MESSAGE_ACK) {
        if (m->tx && m->tx_part && pdu[1] == m->tx_seq) {
            m->tx_seq++;
            m->tx_off += m->tx_part;
            m->tx_part = 0;
            m->tx_waiting = false;
            if (m->tx_off == m->tx_len) {
                m->tx = NULL;
            }
        }
        return 0;
    }
    if (!m->rx) {
        return 0;
    }
    if (pdu[1] != m->rx_seq) {  // seen before: only the answer got lost
        if (pdu[1] == (uint8_t)(m->rx_seq - 1)) {
            m->ack = pdu[1];
            m->ack_due = true;
        }
        return 0;
    }
    m->ack = m->rx_seq++;
    m->ack_due = true;
    if (pdu[0] & F_FIRST) {
        m->rx_active = true;
        m->rx_len = 0;
    }
    size_t n = len - HEAD;
    if (!m->rx_active || n > m->rx_cap - m->rx_len) {
        m->rx_active = false;  // too long for us: skip the rest of it
        return 0;
    }
    memcpy(m->rx + m->rx_len, pdu + HEAD, n);
    m->rx_len += n;
    if (!(pdu[0] & F_LAST)) {
        return 0;
    }
    m->rx_active = false;
    return m->rx_len;
}
