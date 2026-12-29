/* Pi4000: a floppy is changed while the kernel's memory is nearly full (four
 * disks in, WLAN on: 812 KB free on a Pi 500, an image has 880). The real
 * disk.c and the real allocator of Emu68 (tlsf.c), in a pool as small as that,
 * and what the menu calls (aga_glue.c).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include "tlsf.h"
#define kprintf printf
typedef int spinlock_t;
static void spinlock_init(spinlock_t *s) { *s = 0; }
static void spinlock_acquire(spinlock_t *s) { (void)s; }
static void spinlock_release(spinlock_t *s) { (void)s; }
#include "tlsf_host.c"
static void *pool;
static void *pool_calloc(size_t n, size_t s) { void *p = tlsf_malloc(pool, n * s); if (p) memset(p, 0, n * s); return p; }
static void pool_free(void *p) { if (p) tlsf_free(pool, p); }
#define calloc pool_calloc
#define free pool_free
#include "../machine/core/src/disk.c"
#undef calloc
#undef free
void aga_logf(aga_t *a, const char *f, ...) { (void)a; (void)f; }
void aga_intreq_set(aga_t *a, uint16_t b) { (void)a; (void)b; }
int aga_dma_enabled(const aga_t *a, uint16_t m) { (void)a; (void)m; return 0; }

/* aga_glue.c */
static int aga_enabled = 1;
static aga_t *aga;
static volatile uint8_t frf_disk_present[AGA_MAX_DRIVES];
static void lock(void) { }
static void unlock(void) { }
static int aga_disk_drive_dirty(int d) { int w = 0; (void)aga_disk_image(aga, d, 0, &w); return w; }
#undef kprintf
#define kprintf(...) ((void)0)
#include "insert_image.h"

#define DD 901120u
#define HD 1802240u
static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static uint8_t img[7][HD];
static void run_out(aga_t *a) { for (int i = 0; i < 9000; i++) dsk_line_tick(a); }
static int holds(aga_t *a, int d, int k, uint32_t size)
{
    uint32_t n = 0;
    const uint8_t *p = aga_disk_image(a, d, &n, 0);
    return p && n == size && !memcmp(p, img[k], size);
}
int main(void)
{
    uint32_t room = 4u * (DD + 25336u) + 812u * 1024u + 64u * 1024u;
    void *mem = aligned_alloc(4096, (room + 4095u) & ~4095u);
    aga_t *a = calloc(1, sizeof *a);
    pool = tlsf_init_with_memory(mem, room);
    a->dsk = calloc(1, sizeof(disk_t));
    dsk_reset(a);
    for (int k = 0; k < 7; k++) for (uint32_t i = 0; i < HD; i++) img[k][i] = (uint8_t)(i * 7u + (i >> 9) + (uint32_t)k * 31u);
    for (int d = 0; d < 4; d++) CHECK(aga_disk_insert(a, d, img[d], DD, 0) == 0);
    uintptr_t full = tlsf_get_free_size(pool);
    CHECK(full < DD);

    /* another disk of the same size: goes in, with the drive empty in between */
    CHECK(aga_disk_swap(a, 3, img[4], DD, 0) == 0);
    CHECK(!aga_disk_inserted(a, 3));
    run_out(a);
    CHECK(holds(a, 3, 4, DD));
    /* twice, the second before the first one is in */
    CHECK(aga_disk_swap(a, 3, img[5], DD, 0) == 0);
    for (int i = 0; i < 100; i++) dsk_line_tick(a);
    CHECK(aga_disk_swap(a, 3, img[6], DD, 1) == 0);
    CHECK(a->dsk->drv[3].swap_lines > 8000);        /* the whole gap again */
    run_out(a);
    CHECK(holds(a, 3, 6, DD) && a->dsk->drv[3].wprot);
    /* nothing of the track before: the new disk is encoded afresh */
    aga_disk_cia_prb(a, 0x7f); aga_disk_cia_prb(a, 0x3f);
    dsk_line_tick(a);
    static uint16_t was[DSK_TRACK_WORDS_HD];
    CHECK(a->dsk->drv[3].mfm_valid); memcpy(was, a->dsk->drv[3].mfm, sizeof was);
    CHECK(aga_disk_swap(a, 3, img[1], DD, 0) == 0);
    run_out(a);
    dsk_line_tick(a);
    CHECK(a->dsk->drv[3].mfm_valid && memcmp(was, a->dsk->drv[3].mfm, sizeof was));
    /* no memory lost or left over by a hundred changes */
    for (int k = 0; k < 100; k++) { CHECK(aga_disk_swap(a, 3, img[k % 7], DD, 0) == 0); if (k & 1) run_out(a); }
    run_out(a);
    CHECK(tlsf_get_free_size(pool) == full);

    /* one that does not fit: refused, and the old one stays as it is */
    CHECK(aga_disk_swap(a, 2, img[5], HD, 0) == -3);
    CHECK(holds(a, 2, 2, DD) && !a->dsk->drv[2].pending_image);
    CHECK(tlsf_get_free_size(pool) == full);
    /* the same from the menu: "no memory", and the drive does not count as empty */
    aga = a; frf_disk_present[2] = 1;
    CHECK(aga_disk_insert_image(2, img[5], HD) == -3);
    CHECK(frf_disk_present[2] && holds(a, 2, 2, DD));
    CHECK(aga_disk_insert_image(2, img[5], DD) == 1);
    run_out(a);
    CHECK(frf_disk_present[2] && holds(a, 2, 5, DD));
    /* into an empty drive: it stays empty */
    aga_disk_eject(a, 2); frf_disk_present[2] = 0;
    CHECK(aga_disk_insert_image(2, img[5], HD) == -3 && !frf_disk_present[2]);
    CHECK(aga_disk_insert_image(2, img[2], DD) == 1 && frf_disk_present[2] && holds(a, 2, 2, DD));
    /* what the Amiga wrote and is not saved yet is not overwritten */
    a->dsk->drv[1].dirty = 1;
    CHECK(aga_disk_swap(a, 1, img[5], DD, 0) == -4 && holds(a, 1, 1, DD));
    a->dsk->drv[1].dirty = 0;
    /* ejected while the next one waits: empty, all of its memory back */
    CHECK(aga_disk_swap(a, 3, img[5], DD, 0) == 0);
    aga_disk_eject(a, 3);
    run_out(a);
    CHECK(!aga_disk_inserted(a, 3) && tlsf_get_free_size(pool) >= full + DD);
    puts(bad ? "FAILED" : "PASS: a disk is changed with the memory full, a failed change leaves the old one");
    return bad != 0;
}
