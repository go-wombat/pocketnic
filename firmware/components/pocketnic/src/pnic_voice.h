// SPDX-License-Identifier: Apache-2.0
// Speech from and to the phone. It goes in blocks next to the IP packets, each in one PDU that
// can be decoded without the others: IMA ADPCM, 4 bits for a sample. The board says how many
// blocks it has room for; the phone has room for all. Plain C.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    VOICE_HEAD = 7,          // type, id, number u16, first sample i16, step
    VOICE_BLOCKS = 32,       // about one second
    VOICE_SAMPLES_MAX = 2 * (244 - VOICE_HEAD),
    VOICE_SENT = 182,        // longest PDU to the phone: every iPhone takes it
    VOICE_SENT_SAMPLES = 2 * (VOICE_SENT - VOICE_HEAD),
    VOICE_GRANT = 4, VOICE_STOP = 2,  // length of our messages
};

bool pnic_voice_owns(const uint8_t *pdu, size_t len);
uint8_t pnic_voice_id(const uint8_t *pdu);
uint16_t pnic_voice_number(const uint8_t *pdu);
bool pnic_voice_is_last(const uint8_t *pdu);
// Returns the number of samples.
size_t pnic_voice_decode(const uint8_t *pdu, size_t len, int16_t *out);
// The phone may send all blocks before number `limit`.
void pnic_voice_grant(uint8_t out[VOICE_GRANT], uint8_t id, uint16_t limit);
void pnic_voice_stop(uint8_t out[VOICE_STOP], uint8_t id);

typedef struct {
    int32_t value;
    int step;
    uint16_t number;
} pnic_voice_encoder_t;  // begins with zeros

// Makes the next block of up to VOICE_SENT_SAMPLES samples, an even number. Returns its length.
size_t pnic_voice_encode(pnic_voice_encoder_t *e, uint8_t id, const int16_t *samples, size_t count, bool is_last, uint8_t pdu[VOICE_SENT]);
