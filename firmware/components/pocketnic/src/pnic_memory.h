// SPDX-License-Identifier: Apache-2.0
// Memory for large buffers: PSRAM if the board has it, because internal RAM is scarce
// there too. Only for what tasks use, not interrupts. CONFIG_POCKETNIC_ONLY_INTERNAL_RAM
// switches it off.
#pragma once
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"

static inline void *pnic_big_alloc(size_t size)
{
#ifdef CONFIG_POCKETNIC_ONLY_INTERNAL_RAM
    return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
}

// FreeRTOS's own part stays internal. Made once and kept for ever.
static inline MessageBufferHandle_t pnic_message_buffer(size_t size, StaticMessageBuffer_t *own)
{
    uint8_t *data = pnic_big_alloc(size + 1);  // one byte always stays free
    return data ? xMessageBufferCreateStatic(size + 1, data, own) : NULL;
}
