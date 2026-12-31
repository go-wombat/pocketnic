// SPDX-License-Identifier: Apache-2.0
// The iPhone turns text into speech for your device to play, and speech from your device's
// microphone into text. No server, no account and no key. Entirely optional.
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

// Everything is optional: 0 and NULL leave it to the phone.
typedef struct {
    const char *language;   // that is spoken, such as "en-US" or "uk-UA". NULL: the language of the phone
    uint16_t sample_rate;   // of your sound, 8000 to 24000, 16000 if 0
    uint32_t timeout_ms;    // how long to wait for the text after the last sound, 30 seconds if 0
} pocketnic_listen_t;

// Gives the sound piece by piece: 16 bits, one channel. Fill in up to `count` samples as soon as
// you have them, as i2s_channel_read() does, and return how many. 0 ends the speech.
typedef size_t (*pocketnic_record_t)(int16_t *samples, size_t count, void *context);

// Turns speech into text. `record` is called in your task, from the start until it returns 0, or
// until the phone has an answer earlier. Then the function waits for the text, so call it from a
// task of your own or from on_change or on_share. The text ends with 0 and is cut to `size`; it
// is empty if nobody has spoken. Works without internet. `settings` may be NULL.
//
// ESP_ERR_TIMEOUT        the phone is away or was lost
// ESP_ERR_NOT_FOUND      the phone does not know the language
// ESP_ERR_NOT_FINISHED   the phone is still loading the language, try again later
// ESP_ERR_NOT_SUPPORTED  this phone cannot do it
// ESP_ERR_INVALID_ARG    `record` or room for the text is missing
esp_err_t pocketnic_listen(const pocketnic_listen_t *settings, pocketnic_record_t record, void *context, char *out, size_t size);

#ifdef __cplusplus
}
#endif
