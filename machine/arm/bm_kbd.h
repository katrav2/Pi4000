/* bm_kbd.h - Pi4000: a USB keyboard without the boot protocol.
 *
 * Keyboards of the shop promise the 8-byte boot report. Those made with an
 * Arduino (Leonardo, Pro Micro: adapters for real Amiga keyboards) do not:
 * their keys come under a report ID, in the layout their HID report descriptor
 * tells. This finds the keys in there and makes the boot report of them.
 * Plain C without the kernel, so tests/test_kbd_report.c runs on a PC.
 *
 * Written from the USB HID 1.11 specification.
 * SPDX-License-Identifier: MIT */
#ifndef BM_KBD_H
#define BM_KBD_H
#include <stdint.h>

#define BM_KBD_FIELDS 6
struct bm_kfield { uint16_t at, count, first; uint8_t bits, array, low; };
struct bm_kbd {
    uint8_t ok, id, need, n;                                 /* id 0: reports without an ID byte; need: bytes a report must have */
    struct bm_kfield f[BM_KBD_FIELDS];
};

/* 1: a keyboard with letter keys found, all its keys in one report */
static int bm_kbd_parse(struct bm_kbd *k, const uint8_t *d, uint32_t len)
{
    static const struct bm_kbd none;
    struct { uint8_t id; uint16_t bits; } pos[16];
    uint32_t npos = 0, page = 0, size = 0, count = 0, id = 0, low = 0, umin = 0, umax = 0, range = 0, use0 = 0, nuse = 0;
    int depth = 0, kbd = 0, keys = 0;
    *k = none;
    for (uint32_t o = 0; o < len; ) {
        uint32_t b = d[o++], n = b & 3u, v = 0;
        if (b == 0xfeu) return 0;
        if (n == 3u) n = 4u;
        if (n > len - o) return 0;
        for (uint32_t i = 0; i < n; i++) v |= (uint32_t)d[o + i] << (8u * i);
        o += n;
        switch (b & 0xfcu) {
        case 0x04: page = v; break;
        case 0x14: low = v; break;
        case 0x74: size = v; break;
        case 0x84: id = v & 0xffu; break;
        case 0x94: count = v; break;
        case 0xa4: case 0xb4: return 0;                      /* push / pop: no keyboard needs them */
        case 0x08: if (!nuse++) use0 = n == 4u ? v : (page << 16 | v); break;
        case 0x18: umin = n == 4u ? v : (page << 16 | v); range |= 1u; break;
        case 0x28: umax = n == 4u ? v : (page << 16 | v); range |= 2u; break;
        case 0xa0:
            depth++;
            if (!kbd && v == 1u && nuse && use0 == 0x10006u) kbd = depth;
            nuse = range = 0; break;
        case 0xc0:
            if (kbd == depth) kbd = 0;
            if (depth) depth--;
            nuse = range = 0; break;
        case 0x80: {
            uint32_t p = 0;
            while (p < npos && pos[p].id != id) p++;
            if (p == npos) {
                if (npos == 16u) return 0;
                pos[npos].id = (uint8_t)id; pos[npos++].bits = id ? 8u : 0u;
            }
            if (size > 32u || count > 512u || pos[p].bits + size * count > 4096u) return 0;
            uint32_t end = pos[p].bits + size * count;
            const int array = !(v & 2u);
            if (kbd && !(v & 1u) && size && count && range == 3u && umin >> 16 == 7u && umax >= umin &&
                (array ? size == 8u && low < 256u : size == 1u) && end <= 512u && k->n < BM_KBD_FIELDS && (!k->n || k->id == id)) {
                struct bm_kfield *f = &k->f[k->n++];
                k->id = (uint8_t)id;
                f->at = (uint16_t)pos[p].bits; f->bits = (uint8_t)size; f->array = (uint8_t)array; f->low = (uint8_t)low;
                f->count = (uint16_t)(!array && count > umax - umin + 1u ? umax - umin + 1u : count);
                f->first = (uint16_t)umin;
                if ((end + 7u) / 8u > k->need) k->need = (uint8_t)((end + 7u) / 8u);
                if ((umin & 0xffffu) <= 4u && (umax & 0xffffu) >= 0x1du) keys = 1;       /* A to Z */
            }
            pos[p].bits = (uint16_t)end;
            nuse = range = 0; break; }
        case 0x90: case 0xb0: nuse = range = 0; break;
        }
    }
    k->ok = (uint8_t)keys;
    return k->ok;
}

/* 1: r was a report of the keys, o is the boot report */
static int bm_kbd_read(const struct bm_kbd *k, const uint8_t *r, uint32_t n, uint8_t o[8])
{
    if (!k->ok || n < k->need || (k->id && r[0] != k->id)) return 0;
    uint32_t held = 2;
    for (int i = 0; i < 8; i++) o[i] = 0;
    for (uint32_t j = 0; j < k->n; j++) {
        const struct bm_kfield *f = &k->f[j];
        for (uint32_t i = 0; i < f->count; i++) {
            uint32_t at = f->at + i * f->bits, u;
            if (f->array) {
                uint32_t v = (uint32_t)(r[at >> 3] | (at & 7u ? r[(at >> 3) + 1u] << 8 : 0)) >> (at & 7u) & 0xffu;
                if (v < f->low) continue;
                u = f->first + v - f->low;
            } else {
                if (!(r[at >> 3] >> (at & 7u) & 1u)) continue;
                u = f->first + i;
            }
            if (u >= 0xe0u && u <= 0xe7u) o[0] |= (uint8_t)(1u << (u - 0xe0u));
            else if (u && u < 0xe0u && held < 8u) o[held++] = (uint8_t)u;
        }
    }
    return 1;
}
#endif
