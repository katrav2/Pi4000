/* Pi4000: a screenshot of the Amiga's own screen while the kernel's memory is
 * nearly full: the picture (1.3 MB) has no room, so it is read line by line.
 * The real bm_shot.c and the real aga_shot_grab (aga_hvs.c); the file has to be
 * the same, byte for byte, as the one made with enough memory.
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "bm_fat.h"
static size_t room;                                 /* the biggest piece there is */
static int pieces;
void *tlsf;
void *tlsf_malloc(void *h, uintptr_t n) { (void)h; if (n > room) return 0; pieces++; return malloc(n); }
void tlsf_free(void *h, void *p) { (void)h; if (p) pieces--; free(p); }
static char said[400];
#define kprintf(...) snprintf(said, sizeof said, __VA_ARGS__)
uint32_t libdeflate_crc32(uint32_t c, const void *b, size_t n)
{
    const uint8_t *p = b;
    for (c = ~c; n--; p++) { c ^= *p; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return ~c;
}
/* the card: one file */
static uint8_t file[4000000]; static uint32_t file_n; static int files;
int bm_fat_find(const char *p, bm_file_t *f) { (void)f; return strstr(p, ".png") ? -1 : 0; }
int bm_fat_create(const char *d, const char *n, int dir, bm_file_t *f) { (void)d; (void)n; (void)dir; (void)f; files++; file_n = 0; return 0; }
int bm_fat_write_at(bm_file_t *f, uint64_t at, const void *b, uint32_t n)
{ (void)f; if (at + n > sizeof file) return -1; memcpy(file + at, b, n); if (at + n > file_n) file_n = (uint32_t)(at + n); return 0; }
int bm_fat_delete(const char *p) { (void)p; files--; return 0; }
/* aga_hvs.c */
static int holding, video_ok = 1, rtg_shown;
void aga_osd_toast(const char *a, const char *b) { (void)a; (void)b; }
int bm_osd_lang_en(void) { return 1; }
void aga_shot_prepare(void) { holding = 1; }
int aga_shot_ready(void) { return 1; }
void aga_shot_release(void) { holding = 0; }
#include "aga/chipset.h"
#define FB_BYTES (AGA_OUT_W * AGA_OUT_H * 4)
static uint8_t *fb_va;
static uint32_t crop_x, crop_y, crop_w = AGA_OUT_W, crop_h = AGA_OUT_H;
static volatile int last_page, last_woven;
struct bmhd_rtg { uint32_t width, height; };
static volatile struct bmhd_rtg *bm_hd_rtg(void) { return 0; }
static void shot_rtg_line(volatile struct bmhd_rtg *r, uint32_t y, uint8_t *q) { (void)r; (void)y; (void)q; }
#include "shot_grab.h"
#include "bm_shot_host.c"

static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s (%s)\n", __LINE__, #x, said); bad++; } } while (0)
static void shoot(void) { bm_shot_request(); bm_shot_service(); CHECK(holding); bm_shot_service(); }
int main(void)
{
    fb_va = malloc(3u * FB_BYTES);
    for (uint32_t i = 0; i < 3u * FB_BYTES; i++) fb_va[i] = (uint8_t)(i * 2654435761u >> 13);
    static const struct { uint32_t x, y, w, h; int page, woven; } t[] = {
        { 0, 0, AGA_OUT_W, AGA_OUT_H, 0, 0 }, { 16, 9, 640, 256, 2, 0 }, { 5, 3, 641, 200, 0, 1 },
        { 100, 0, AGA_OUT_W, 200, 1, 0 },              /* does not fit: the whole frame */
    };
    static uint8_t want[sizeof file];
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        crop_x = t[i].x; crop_y = t[i].y; crop_w = t[i].w; crop_h = t[i].h; last_page = t[i].page; last_woven = t[i].woven;
        room = 16u << 20; files = 0; shoot();
        CHECK(files == 1 && file_n > 700000 && !holding && !pieces && !strstr(said, "zeilenweise"));
        uint32_t n = file_n; memcpy(want, file, n); memset(file, 0, sizeof file);
        /* the first pixel: 0xAARRGGBB in the frame, R G B in the file (after the signature, IHDR, IDAT's
           head, the zlib header, the stored block's and the line's filter byte) */
        uint32_t w = (uint32_t)want[18] << 8 | want[19], x = w == t[i].w ? t[i].x : 0, y = w == t[i].w ? t[i].y : 0, v;
        if (i == 3) x = y = 0;
        memcpy(&v, fb_va + (last_woven ? 2u * y * AGA_OUT_W : (uint32_t)last_page * FB_BYTES / 4u + y * AGA_OUT_W) * 4u + x * 4u, 4);
        CHECK(want[49] == (uint8_t)(v >> 16) && want[50] == (uint8_t)(v >> 8) && want[51] == (uint8_t)v);
        room = 300u << 10; files = 0; shoot();          /* what was free on the Pi 500 */
        CHECK(files == 1 && file_n == n && !memcmp(file, want, n) && !holding && !pieces);
        CHECK(strstr(said, "zeilenweise") != 0);
        room = 1000; files = 0; shoot();                /* nothing at all: an error, nothing left behind */
        CHECK(!files && !holding && !pieces);
    }
    puts(bad ? "FAILED" : "PASS: screenshot of the Amiga's screen with the memory nearly full");
    return bad != 0;
}
