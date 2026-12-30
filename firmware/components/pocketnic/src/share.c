// SPDX-License-Identifier: Apache-2.0
#include "pnic_share.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum { HEADER = 0x40 | 10 << 2 };  // see pnic_link.c: version 1, type 10
// Every piece: header, offset (3 bytes), content. The content starts with these 4 bytes.
enum { LEN_PIECE = 4, LEN_START = 4 };
enum { K_LINK = 1, K_TEXT = 2, K_IMAGE = 3 };
enum { LEN_SIZE = 4 };  // width and height before the picture
enum { MAX_PLAIN = 2048, MAX_IMAGE = 24576 };
enum { LEN_RECORD = 9 };

static struct {
    const pocketnic_share_t *share;
    uint8_t *data;
    size_t have, size;
    uint8_t kind;
    atomic_bool ready;  // complete: belongs to pnic_share_deliver() until it has taken it
    atomic_bool moved;
} s;

static size_t get24(const uint8_t *p) { return p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static bool takes_images(const pocketnic_share_t *x) { return x->image_width && x->image_height; }
static size_t max_size(const pocketnic_share_t *x) { return x->max_size ? x->max_size : takes_images(x) ? MAX_IMAGE : MAX_PLAIN; }

static void drop(void)
{
    free(s.data);
    s.data = NULL;
    s.have = s.size = 0;
}

void pnic_share_init(const pocketnic_share_t *share)
{
    drop();
    s.share = share && share->on_share ? share : NULL;
    atomic_store(&s.ready, false);
}

size_t pnic_share_describe(const pocketnic_share_t *x, uint8_t *to, size_t room)
{
    size_t links = x->links ? strlen(x->links) : 0, max = max_size(x);
    if (LEN_RECORD + links > room || max > 0xffffff || (!links && !x->text && !takes_images(x))) {
        return 0;
    }
    uint16_t w = takes_images(x) ? x->image_width : 0, h = w ? x->image_height : 0;
    const uint8_t fixed[LEN_RECORD] = {x->text, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8),
                                       (uint8_t)max, (uint8_t)(max >> 8), (uint8_t)(max >> 16), 0};
    memcpy(to, fixed, LEN_RECORD);
    if (links) {
        memcpy(to + LEN_RECORD, x->links, links);
    }
    return LEN_RECORD + links;
}

bool pnic_share_owns(const uint8_t *pdu, size_t len) { return len && pdu[0] == HEADER; }

static bool wants(uint8_t kind)
{
    return kind == K_LINK ? s.share->links != NULL : kind == K_TEXT ? s.share->text : kind == K_IMAGE && takes_images(s.share);
}

pnic_share_result_t pnic_share_receive(const uint8_t *pdu, size_t len)
{
    if (!s.share || len <= LEN_PIECE) {
        return PNIC_SHARE_REFUSED;
    }
    if (atomic_load(&s.ready)) {
        return PNIC_SHARE_BUSY;
    }
    size_t at = get24(pdu + 1);
    const uint8_t *p = pdu + LEN_PIECE;
    len -= LEN_PIECE;
    if (at == 0) {
        drop();
        if (len <= LEN_START || !wants(p[0])) {
            return PNIC_SHARE_REFUSED;
        }
        size_t size = get24(p + 1);
        if (!size || size > max_size(s.share)) {
            return PNIC_SHARE_REFUSED;
        }
        s.kind = p[0];
        s.data = malloc(size + 1);
        if (!s.data) {
            return PNIC_SHARE_NO_MEMORY;
        }
        s.size = size;
        s.data[size] = 0;  // ends the text
        p += LEN_START;
        len -= LEN_START;
    } else if (!s.data || at != s.have) {
        return PNIC_SHARE_GAP;
    }
    if (len > s.size - s.have) {
        drop();
        return PNIC_SHARE_REFUSED;
    }
    memcpy(s.data + s.have, p, len);
    s.have += len;
    if (s.have == s.size) {
        atomic_store(&s.ready, true);
    }
    atomic_store(&s.moved, true);  // last: whoever sees it finds the rest done
    return PNIC_SHARE_OK;
}

void pnic_share_closed(void)
{
    if (!atomic_load(&s.ready)) {
        drop();
    }
}

bool pnic_share_moved(void) { return atomic_exchange(&s.moved, false); }

bool pnic_share_deliver(void)
{
    if (!atomic_load(&s.ready)) {
        return false;
    }
    uint8_t *data = s.data, kind = s.kind;
    size_t size = s.size;
    s.data = NULL;
    drop();
    atomic_store(&s.ready, false);  // the next one may arrive while the program works
    pocketnic_shared_t x = {0};
    if (kind == K_IMAGE) {
        if (size > LEN_SIZE) {
            x.image_width = get16(data);
            x.image_height = get16(data + 2);
            x.image = data + LEN_SIZE;
            x.image_size = size - LEN_SIZE;
        }
    } else if (kind == K_LINK) {
        // The link, a zero, then the text if there is one.
        size_t link = strlen((char *)data);
        x.link = (char *)data;
        x.text = link + 1 < size ? (char *)data + link + 1 : NULL;
    } else {
        x.text = (char *)data;
    }
    if (x.image || x.link || x.text) {
        s.share->on_share(&x);
    }
    free(data);
    return true;
}
