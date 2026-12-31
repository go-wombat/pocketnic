// SPDX-License-Identifier: Apache-2.0
// Speech from the phone. It comes in blocks next to the IP packets, each in one PDU that can
// be decoded without the others: IMA ADPCM, 4 bits for a sample. The board says how many
// blocks it has room for. Plain C.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    VOICE_HEAD = 7,          // type, id, number u16, first sample i16, step
    VOICE_BLOCKS = 32,       // about one second
    VOICE_SAMPLES_MAX = 2 * (244 - VOICE_HEAD),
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
