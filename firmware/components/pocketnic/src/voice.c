// SPDX-License-Identifier: Apache-2.0
#include "pnic_voice.h"

enum { T_VOICE = 11, F_LAST = 0x01, M_VOICE = 12 };

static const uint16_t STEPS[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
    2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
    20350, 22385, 24623, 27086, 29794, 32767};

bool pnic_voice_owns(const uint8_t *pdu, size_t len) { return len >= VOICE_HEAD && (pdu[0] >> 2 & 0x0f) == T_VOICE; }
uint8_t pnic_voice_id(const uint8_t *pdu) { return pdu[1]; }
uint16_t pnic_voice_number(const uint8_t *pdu) { return (uint16_t)(pdu[2] | pdu[3] << 8); }
bool pnic_voice_is_last(const uint8_t *pdu) { return pdu[0] & F_LAST; }

size_t pnic_voice_decode(const uint8_t *pdu, size_t len, int16_t *out)
{
    static const int8_t MOVES[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    int32_t value = (int16_t)(pdu[4] | pdu[5] << 8);
    int step = pdu[6] < 89 ? pdu[6] : 88;
    size_t n = 0;
    for (size_t i = VOICE_HEAD; i < len; i++) {
        for (int shift = 0; shift < 8; shift += 4) {
            int code = pdu[i] >> shift & 0x0f, size = STEPS[step];
            int32_t move = size >> 3;
            move += code & 4 ? size : 0;
            move += code & 2 ? size >> 1 : 0;
            move += code & 1 ? size >> 2 : 0;
            value += code & 8 ? -move : move;
            value = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
            step += MOVES[code & 7];
            step = step < 0 ? 0 : step > 88 ? 88 : step;
            out[n++] = (int16_t)value;
        }
    }
    return n;
}

void pnic_voice_grant(uint8_t out[VOICE_GRANT], uint8_t id, uint16_t limit)
{
    out[0] = M_VOICE;
    out[1] = id;
    out[2] = (uint8_t)limit;
    out[3] = (uint8_t)(limit >> 8);
}

void pnic_voice_stop(uint8_t out[VOICE_STOP], uint8_t id)
{
    out[0] = M_VOICE;
    out[1] = id;
}
