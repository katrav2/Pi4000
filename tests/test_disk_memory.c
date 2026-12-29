/* Pi4000: the floppy images' own memory (bm_diskmem.h) with the real allocator
 * of Emu68 (tlsf.c) and the kernel's real calloc() and free() (aga_glue.c).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include "tlsf.h"
#define kprintf(...) ((void)0)
typedef int spinlock_t;
static int held;
static void spinlock_init(spinlock_t *s) { *s = 0; }
static void spinlock_acquire(spinlock_t *s) { (void)s; held++; }
static void spinlock_release(spinlock_t *s) { (void)s; held--; }
#include "tlsf_host.c"
static uint8_t *ram;                                    /* the Pi's first block of RAM, from 16 MB on */
#define BM_DISKMEM_VIEW(phys) ((void *)(ram + (phys) - 0x01000000u))
#include "../machine/arm/bm_diskmem.h"
static void *tlsf;
#define calloc kernel_calloc
#define free kernel_free
#include "shims.h"
#undef calloc
#undef free

#define DD 901120u
#define HD 1802240u
static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static int own(const void *p) { return (uintptr_t)p - (uintptr_t)dm_pool < BM_DISKMEM_BYTES; }
int main(void)
{
    uintptr_t base = 0x01000000u, size = 80u << 20;
    ram = aligned_alloc(4096, size);
    tlsf = tlsf_init_with_memory(aligned_alloc(4096, 4u << 20), 4u << 20);
    uintptr_t kernel = tlsf_get_free_size(tlsf);

    /* before it is there, and with too little RAM: the kernel's memory, as before */
    void *p = kernel_calloc(1, DD);
    CHECK(p && tlsf_get_free_size(tlsf) <= kernel - DD);
    CHECK(bm_diskmem_take(base, 32u << 20) == 32u << 20 && !dm_pool);

    /* taken from the end, on a 2 MB boundary also when the block ends on an odd one; nothing below is touched */
    memset(ram, 0x5a, size);
    uintptr_t left = bm_diskmem_take(base, size - 4096);
    CHECK(left == size - (2u << 20) - BM_DISKMEM_BYTES);
    CHECK((uint8_t *)dm_pool == ram + left);
    CHECK(bm_diskmem_take(base, left) == left);          /* once only */
    uintptr_t full = tlsf_get_free_size(dm_pool);
    kernel_free(p);                                      /* one from before goes back where it came from */
    CHECK(tlsf_get_free_size(tlsf) == kernel && tlsf_get_free_size(dm_pool) == full);

    /* four HD disks, the boot disk's copy and one more during a change; the kernel's memory stays free */
    void *im[6], *mfm = kernel_calloc(12668, 2);
    CHECK(mfm && !own(mfm));
    kernel_free(mfm);
    for (int i = 0; i < 6; i++) {
        im[i] = kernel_calloc(1, HD);
        CHECK(im[i] && own(im[i]) && !((uint8_t *)im[i])[0] && !((uint8_t *)im[i])[HD - 1]);
        memset(im[i], 0xff, HD);
        for (int k = 0; k < i; k++) CHECK((uint8_t *)im[k] + HD <= (uint8_t *)im[i] || (uint8_t *)im[i] + HD <= (uint8_t *)im[k]);
    }
    CHECK(tlsf_get_free_size(tlsf) == kernel);
    /* full: the next one from the kernel's memory */
    p = kernel_calloc(1, HD);
    CHECK(p && !own(p));
    kernel_free(p); kernel_free(0);
    for (int i = 0; i < 6; i++) kernel_free(im[i]);
    CHECK(tlsf_get_free_size(dm_pool) == full && tlsf_get_free_size(tlsf) == kernel && !held);
    for (uintptr_t i = 0; i < left; i++) if (ram[i] != 0x5a) { CHECK(!"RAM below was written"); break; }
    for (uintptr_t i = left + BM_DISKMEM_BYTES; i < size; i++) if (ram[i] != 0x5a) { CHECK(!"RAM above was written"); break; }
    puts(bad ? "FAILED" : "PASS: floppy images have memory of their own");
    return bad != 0;
}
