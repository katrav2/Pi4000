/* bm_diskmem.h - Pi4000: memory of their own for the floppy images.
 *
 * The kernel has about 16 MB for everything, and each release needs a bit
 * more of it. With four floppies in at power-on WLAN had no room for its
 * firmware, and after an Amiga reset there was no hard disk (v1.94 on a
 * Pi 500: 297 KB free). The images are the biggest thing in there and only
 * the processor touches them, so they need not be: 12 MB from the end of the
 * Pi's first block of RAM, taken before the Amiga is given the rest (start.c),
 * hold four HD disks, the boot disk's copy and one more during a change.
 *
 * Used by aga_glue.c only. SPDX-License-Identifier: MIT */
#ifndef BM_DISKMEM_H
#define BM_DISKMEM_H
#include <stdint.h>
#include <tlsf.h>

#define BM_DISKMEM_BYTES (12u << 20)
#ifndef BM_DISKMEM_VIEW
#define BM_DISKMEM_VIEW(phys) ((void *)(0xffffff9000000000ull + (phys)))   /* the kernel's own cached map of all RAM */
#endif

static void *dm_pool;                       /* 0: none, the images are in the kernel's memory as before */

/* the end of a block of RAM; returns what is left of the block */
uintptr_t bm_diskmem_take(uintptr_t base, uintptr_t size)
{
    uintptr_t end = (base + size) & ~(uintptr_t)0x1fffff;
    if (dm_pool || size < (64u << 20)) return size;
    uintptr_t phys = end - BM_DISKMEM_BYTES;
    dm_pool = tlsf_init_with_memory(BM_DISKMEM_VIEW(phys), BM_DISKMEM_BYTES);
    tlsf_set_flags(dm_pool, TLSF_MULTITHREADING);
    kprintf("[BOOT] Floppy images: %p-%p (%d MiB)\n", (void *)phys, (void *)(end - 1), BM_DISKMEM_BYTES >> 20);
    return phys - base;
}

/* memory for a floppy image; 0: something else, or no room */
static void *dm_alloc(uintptr_t bytes)
{
    if (!dm_pool || (bytes != 901120u && bytes != 1802240u)) return 0;
    return tlsf_malloc(dm_pool, bytes);
}
/* 1: it was from here and is free now */
static int dm_free(void *p)
{
    if (!dm_pool || (uintptr_t)p - (uintptr_t)dm_pool >= BM_DISKMEM_BYTES) return 0;
    tlsf_free(dm_pool, p);
    return 1;
}
#endif
