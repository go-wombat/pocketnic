// SPDX-License-Identifier: Apache-2.0
// Decides when the radio should meet the phone often and when rarely. No I/O:
// the caller tells it about packets and answers, and sends the requests.
// Times are milliseconds from any start; they may wrap around.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    PACE_QUIET_MS = 5000,   // no packets for this long: slow down. Servers often take 2-3 s
    PACE_GAP_MS = 3000,     // a longer pause ends a burst; one answer can take 1 s while slow
    PACE_BURST = 6,         // packets in one burst that are worth speeding up for;
                            // a keep-alive takes about 4 and stays slow
    PACE_RETRY_MS = 5000,   // after the phone refused to slow down
    PACE_HURRY_MS = 500,   // after it refused to speed up: often just a collision
    PACE_REFUSALS = 3,      // then stay fast until the next connection
    PACE_FOREVER = UINT32_MAX,
};

typedef enum { PACE_KEEP, PACE_FAST, PACE_SLOW } pace_ask_t;

typedef struct {
    uint32_t last_ms, refused_ms;
    uint16_t burst;
    uint8_t refusals;
    bool asked, want_slow, refused;
} pace_t;

void pnic_pace_start(pace_t *p, uint32_t now);
void pnic_pace_packet(pace_t *p, uint32_t now);
// The board starts something new, so more packets will follow: do not wait for a burst.
void pnic_pace_open(pace_t *p, uint32_t now);
// What to ask the phone for now. Anything but PACE_KEEP must be followed by pnic_pace_answer().
pace_ask_t pnic_pace_poll(pace_t *p, uint32_t now, bool slow);
// The connection timing changed or the request failed; slow is the timing in use.
void pnic_pace_answer(pace_t *p, uint32_t now, bool slow);
// How long the caller may sleep before the next pnic_pace_poll() if no packet comes.
uint32_t pnic_pace_wait(const pace_t *p, uint32_t now, bool slow);
