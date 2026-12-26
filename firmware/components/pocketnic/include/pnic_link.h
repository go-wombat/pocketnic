// SPDX-License-Identifier: Apache-2.0
// PocketNIC link protocol, version 1. Specification: docs/link-protocol.md
//
// Plain C with no dependencies, no allocation and no threads. The board, the Mac
// gateway and the iOS app all use this file. Every call on one link must come
// from the same thread or be serialised by the caller.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PNIC_VERSION 1
#define PNIC_MTU_MIN 576
#define PNIC_MTU_MAX 1500
#define PNIC_WINDOW_MAX 64  // data fragments; must stay below half the sequence space
#define PNIC_REPORT_MAX 200 // bytes of text in one report
#define PNIC_ATT_MIN 24     // smallest usable PDU size; the longest control PDU is 23

typedef enum { PNIC_BOARD, PNIC_GATEWAY } pnic_role_t;

typedef enum {
    PNIC_CLOSE_VERSION = 1,   // peer speaks an unsupported version
    PNIC_CLOSE_PROTOCOL = 2,  // peer broke a rule, such as exceeding its credit
    PNIC_CLOSE_STOPPED = 3,   // peer was switched off on purpose
} pnic_close_t;

// The gateway chooses all of these; the board learns them from HELLO.
typedef struct {
    uint32_t session;
    uint16_t ip_mtu;
    uint8_t board_ip[4], gateway_ip[4], dns_ip[4];
    uint8_t prefix;
    bool upstream;  // does the gateway currently have a network?
} pnic_config_t;

typedef struct {
    // Hands one PDU to the radio stack. Returns false if it cannot take it now;
    // the link retries on the next pnic_link_poll().
    bool (*send)(void *ctx, const uint8_t *pdu, size_t len);
    // Delivers one complete IPv4 packet. The buffer is valid during the call only.
    void (*packet)(void *ctx, const uint8_t *ip, size_t len);
    // Session became usable, changed or ended. `reason` is 0 or a pnic_close_t.
    void (*state)(void *ctx, bool up, const pnic_config_t *cfg, int reason);
    // Gateway only, may be NULL: the board tells about an event `age_ms` ago. The
    // text is not terminated and may end in the middle of a UTF-8 character.
    void (*report)(void *ctx, bool problem, uint32_t age_ms, const char *text, size_t len);
} pnic_ops_t;

typedef struct {
    uint32_t tx_packets, tx_fragments, rx_packets, rx_fragments;
    uint32_t rx_gaps, rx_duplicates, rx_bad_packets, rx_bad_pdus, sessions, faults;
    uint32_t tx_blocked_credit, tx_blocked_radio;
} pnic_stats_t;

typedef struct {
    pnic_role_t role;
    pnic_ops_t ops;
    void *ctx;
    pnic_config_t cfg;
    pnic_stats_t stats;
    uint8_t *rx_buf;
    size_t rx_cap, rx_len;
    const uint8_t *tx_pkt;
    size_t tx_len, tx_off;
    uint16_t pdu_max;
    uint16_t tx_index, tx_limit;  // data fragments sent; how many the peer allows
    uint16_t rx_index, rx_limit;  // data fragments seen; how many we have allowed
    uint8_t window, close_reason, pending;
    bool connected, up, rx_active;
} pnic_link_t;

// `rx_buf` holds one packet being reassembled. `window` is the number of data
// fragments the caller can queue before processing them.
bool pnic_link_init(pnic_link_t *l, pnic_role_t role, const pnic_ops_t *ops, void *ctx,
                    uint8_t *rx_buf, size_t rx_cap, uint8_t window);

// Gateway only: values offered in the next HELLO. `session` must be new each time.
void pnic_link_offer(pnic_link_t *l, const pnic_config_t *cfg);

// The transport can carry PDUs of up to `pdu_max` bytes (ATT MTU - 3).
void pnic_link_connected(pnic_link_t *l, uint16_t pdu_max);
void pnic_link_set_pdu_max(pnic_link_t *l, uint16_t pdu_max);
void pnic_link_disconnected(pnic_link_t *l);

// Gateway only: tells the board whether the gateway has a network.
void pnic_link_set_upstream(pnic_link_t *l, bool upstream);

// Ends the session and tells the peer why.
void pnic_link_close(pnic_link_t *l, pnic_close_t reason);

void pnic_link_receive(pnic_link_t *l, const uint8_t *pdu, size_t len);

// Starts sending one IPv4 packet. The buffer must stay valid until
// pnic_link_tx_idle() is true. Returns false if the link is down or busy, or the
// packet is invalid.
bool pnic_link_transmit(pnic_link_t *l, const uint8_t *ip, size_t len);
bool pnic_link_tx_idle(const pnic_link_t *l);

// Board only: sends one line about an event for people who debug the device. It
// takes one PDU and is cut to fit. Returns false if it cannot be sent now.
bool pnic_link_report(pnic_link_t *l, bool problem, uint32_t age_ms, const char *text, size_t len);

// Sends whatever credit and the radio allow. Call after any other call, and
// whenever the radio can accept more.
void pnic_link_poll(pnic_link_t *l);

#ifdef __cplusplus
}
#endif
