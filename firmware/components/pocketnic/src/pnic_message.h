// SPDX-License-Identifier: Apache-2.0
// Short messages next to the IP packets, delivered whole and in order. IP packets may
// get lost, because TCP repeats them; these have nobody else to repeat them. One piece
// is under way at a time and is repeated until the other side confirms it.
//
// Plain C with no dependencies, no allocation and no threads.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *tx;           // the message going out, NULL if none
    size_t tx_len, tx_off, tx_part;
    uint8_t *rx;                 // NULL: nothing is accepted
    size_t rx_cap, rx_len;
    uint8_t tx_seq, rx_seq, ack;
    bool tx_waiting, rx_active, ack_due;
} pnic_message_t;

typedef bool (*pnic_message_send_t)(void *ctx, const uint8_t *pdu, size_t len);

// `rx` holds one incoming message.
void pnic_message_init(pnic_message_t *m, uint8_t *rx, size_t rx_cap);
// Forgets both directions. Both sides do this when a session starts or ends.
void pnic_message_reset(pnic_message_t *m);
// Starts a message. The buffer must stay as it is until pnic_message_idle().
bool pnic_message_start(pnic_message_t *m, const uint8_t *data, size_t len);
bool pnic_message_idle(const pnic_message_t *m);
// Sends what is due. Returns false if the radio could not take it.
bool pnic_message_poll(pnic_message_t *m, size_t pdu_max, pnic_message_send_t send, void *ctx);
// No answer for a while: the next poll repeats the piece that is under way.
void pnic_message_retry(pnic_message_t *m);
// Takes a PDU. Returns the length of a message that is now complete in `rx`, or 0.
size_t pnic_message_receive(pnic_message_t *m, const uint8_t *pdu, size_t len);
// Is this PDU for us?
bool pnic_message_owns(const uint8_t *pdu, size_t len);
