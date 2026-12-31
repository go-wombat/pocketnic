// SPDX-License-Identifier: Apache-2.0
// The iPhone turns text into speech, and your device plays it. No server, no account and no
// key. Entirely optional.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// How it sounds. Everything is optional: 0 and NULL leave it to the phone.
typedef struct {
    const char *language;   // such as "en-US" or "uk-UA". NULL: the phone finds it out from the text
    const char *voice;      // name of a voice on the phone, such as "Samantha"
    float speed;            // 1 is normal, 0.5 to 2
    float pitch;            // 1 is normal, 0.5 to 2
    float volume;           // up to 1
    uint16_t sample_rate;   // 8000 to 24000, 16000 if 0
    uint32_t timeout_ms;    // how long to wait for the phone, 30 seconds if 0
} pocketnic_voice_t;

// Receives the sound piece by piece: 16 bits, one channel. Return when there is room for
// more, as i2s_channel_write() does. Anything but ESP_OK ends the speech.
typedef esp_err_t (*pocketnic_play_t)(const int16_t *samples, size_t count, void *context);

// Speaks a text of up to 1500 bytes. `play` is called in your task, and the function returns
// after the last piece, so call it from a task of your own or from on_change or on_share.
// Works without internet. `voice` may be NULL.
//
// ESP_ERR_TIMEOUT      the phone is away or was lost
// ESP_ERR_NOT_FOUND    the phone has no such voice or language
// ESP_ERR_INVALID_ARG  a text is missing or too long
// or what `play` has returned
esp_err_t pocketnic_say(const char *text, const pocketnic_voice_t *voice, pocketnic_play_t play, void *context);

#ifdef __cplusplus
}
#endif
