# Use the iPhone's AI and voice

Your device can ask the language model inside the iPhone, keep chats with it, understand what people say, and speak with the iPhone's voices. No server, no account and no API key. It works while the phone is locked in a pocket, and without internet.

| Header | Functions |
|---|---|
| `pocketnic_ai.h` | `pocketnic_ask()`, `pocketnic_chat_say()`, `pocketnic_chat_list()`, `pocketnic_chat_read()`, `pocketnic_chat_delete()` |
| `pocketnic_voice.h` | `pocketnic_listen()`, `pocketnic_say()` |

All of them wait for the phone, usually a few seconds. Call them from a task of your own, or from `on_change` or `on_share`.

## Ask

```c
#include "pocketnic_ai.h"

char answer[100];
if (pocketnic_ask("Say good morning in one short sentence", NULL, answer, sizeof(answer), NULL) == ESP_OK) {
    printf("%s\n", answer);
}
```

The model gets your texts as they are, nothing is added. Say in them how long the answer should be and in which language, such as "You MUST respond in German." What does not fit into your buffer is cut off.

## Settings

```c
pocketnic_ai_settings_t cat = {
    .system_prompt = "You are a grumpy cat who lives in a keychain. Answer in one short sentence.",
    .temperature = 0.8f,
};
pocketnic_ask("Your owner is home again. What do you say?", &cat, answer, sizeof(answer), NULL);
```

| Field | Meaning |
|---|---|
| `system_prompt` | who the model is and how it should answer. Put what a person has typed or said into the question, not here |
| `choices` | the only possible answers, such as `"happy\|sad\|sleepy"` |
| `temperature` | 0 to 1, higher is more varied |
| `top_p`, `top_k` | how many of the likely words the model picks from. `top_k = 1` always takes the most likely one |
| `max_tokens` | longest answer in tokens |
| `timeout_ms` | how long to wait, 30 seconds if 0 |

Fields that you leave out are chosen by the phone. In Developer mode the app shows the last settings and the full system prompt on the page of your device.

## Let it choose

With `choices` the answer is always one of your words, so your program can act on it:

```c
pocketnic_ai_settings_t mood = {.system_prompt = "You are a small robot pet.", .choices = "happy|sad|sleepy"};
if (pocketnic_ask("It rains and nobody has played with you today. How do you feel?", &mood, answer, sizeof(answer), NULL) == ESP_OK) {
    show_face(answer);
}
```

## Chats

A chat is a conversation that the phone remembers. A device can have up to 50 of them, and they go on after a restart. Begin one with a question:

```c
uint32_t chat;
pocketnic_ask("What can I cook with eggs?", NULL, answer, sizeof(answer), &chat);
pocketnic_chat_say(chat, "And without milk?", NULL, answer, sizeof(answer));
```

Show the chats, the newest first. The title is the first question:

```c
pocketnic_chat_info_t chats[10];
size_t count;
pocketnic_chat_list(chats, 10, &count);
for (size_t i = 0; i < count; i++) {
    printf("%s\n", chats[i].title);
}
```

Read one, from the newest question to the oldest:

```c
char question[100];
for (size_t back = 0; pocketnic_chat_read(chat, back, question, sizeof(question), answer, sizeof(answer)) == ESP_OK; back++) {
    printf("%s\n%s\n", question, answer);
}
```

`pocketnic_chat_delete(chat)` deletes it.

## Listen

The iPhone turns speech from your device's microphone into text. This example listens while a button is held:

```c
#include "pocketnic_voice.h"

static size_t record(int16_t *samples, size_t count, void *context)
{
    size_t read = 0;
    if (gpio_get_level(BUTTON) == 0) {
        i2s_channel_read(microphone, samples, count * sizeof(int16_t), &read, portMAX_DELAY);
    }
    return read / sizeof(int16_t);
}

char text[200];
if (pocketnic_listen(NULL, record, NULL, text, sizeof(text)) == ESP_OK) {
    printf("%s\n", text);
}
```

`record` gives 16-bit samples, one channel, 16000 per second. The sound goes to the phone while the person is speaking. Return 0 when the speech is over, and the text comes back. It is empty if nobody has spoken.

```c
pocketnic_listen_t settings = {.language = "uk-UA"};
pocketnic_listen(&settings, record, NULL, text, sizeof(text));
```

| Field | Meaning |
|---|---|
| `language` | that is spoken, such as `"en-US"`. The language of the phone if you leave it out |
| `sample_rate` | of your sound, 8000 to 24000 |
| `timeout_ms` | how long to wait for the text after the last sound, 30 seconds if 0 |

iOS loads a language when it is needed for the first time. Until then the result is `ESP_ERR_NOT_FINISHED`.

For a conversation, call the three one after another: `pocketnic_listen()`, `pocketnic_ask()`, `pocketnic_say()`.

## Speak

The iPhone turns a text into sound, and your device plays it:

```c
#include "pocketnic_voice.h"

static esp_err_t play(const int16_t *samples, size_t count, void *context)
{
    size_t written;
    return i2s_channel_write(speaker, samples, count * sizeof(int16_t), &written, portMAX_DELAY);
}

pocketnic_say("Good morning!", NULL, play, NULL);
```

`play` gets 16-bit samples, one channel, 16000 per second. Return anything but `ESP_OK` to stop the speech.

```c
pocketnic_voice_t voice = {.language = "en-GB", .speed = 1.2f};
pocketnic_say("Mind the gap.", &voice, play, NULL);
```

| Field | Meaning |
|---|---|
| `language` | such as `"en-US"`. The phone finds it out from the text if you leave it out |
| `voice` | name of a voice on the phone, such as `"Samantha"` |
| `speed`, `pitch` | 1 is normal, 0.5 to 2 |
| `sample_rate` | 8000 to 24000 |

To speak an answer, pass it on: `pocketnic_say(answer, NULL, play, NULL)`.

## Results

| Result | Meaning |
|---|---|
| `ESP_OK` | done |
| `ESP_ERR_NOT_FINISHED` | the phone is busy or is still loading the language, try again later |
| `ESP_ERR_TIMEOUT` | no answer in time, for example because the phone is away |
| `ESP_ERR_NOT_SUPPORTED` | Apple Intelligence is not available or is switched off on this iPhone. For `pocketnic_listen()`: it needs iOS 26 |
| `ESP_ERR_NOT_ALLOWED` | the user has switched it off for this device |
| `ESP_ERR_NOT_FOUND` | there is no such chat, voice or language |
| `ESP_ERR_INVALID_ARG` | a text is missing, or all texts together have more than 1500 bytes |
| `ESP_FAIL` | the model did not want to answer, or does not know the language |

[Apple's rules](https://developer.apple.com/apple-intelligence/acceptable-use-requirements-for-the-foundation-models-framework/) say what the model may be used for.
