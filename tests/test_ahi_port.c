/* Pi4000: the way of the AHI driver aga-hdmi.audio (tools/ahi) to the kernel
 * with the virtual AGA chipset as the machine: the counters it reads, the
 * address it sends, and which rings the real aga_hdmi_ahi() takes - above all
 * one in the Zorro III card's memory, which is not at its physical address.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include "bm_ahi_port.h"

#define AHI_MAGIC 0x41484931u
#define AHI_S32   1u
#define AHI_LOWLAT 2u
struct ahi_hdr { uint32_t magic, frames, wr, rd, rate, flags, res[2]; };
static struct ahi_hdr *volatile ahi_live;
static uint32_t ahi_latch, ahi_gen;
#define N_RATES 6
static const uint32_t rate_hz[N_RATES] = { 44100, 48000, 88200, 96000, 176400, 192000 };
static uint32_t offer_rates(void) { return 3; }
static int rate_set = -1;
static void set_rate(int i, int force) { (void)force; rate_set = i; }
static void ahi_report(uint32_t fill) { (void)fill; }
static void aga_diag_log(const char *s) { printf("%s\n", s); }

#define Z3 0x40000000u
#define Z3_PHYS 0x30000000u
volatile uint32_t bm_z2ram_code;
uintptr_t bm_z2ram_phys, frf_z3ram_phys = Z3_PHYS;
uint32_t frf_z3ram_guest_base = Z3, frf_z3ram_size = 1u << 20;
uintptr_t mmu_virt2phys(uintptr_t v) { return v >= Z3 && v < Z3 + (1u << 20) ? v - Z3 + Z3_PHYS : 0; }

#include "ahi_ring_host.c"                      /* ahi_mapped(), aga_hdmi_ahi() of aga_hdmi.c */

static void word(uint32_t v)                    /* as vectors.c does */
{
    int n = bm_ahi_nibble(v);
    if (n >= 0) aga_hdmi_ahi_nibble(n);
    else if ((v & 0xFFFEu) == 0x5894u) aga_hdmi_ahi((int)(v & 1u));
}
static void driver_ring(uint32_t a)             /* kernel_ring() of the driver */
{
    for (int i = 7; i >= 0; i--) {
        uint16_t n = (a >> (4 * i)) & 15;
        word(0x58A0 | (n & 1) | ((n & 0xE) << 1));
    }
    word(a ? 0x5895 : 0x5894);
}
int main(void)
{
    int bad = 0;
    /* counters: two reads after one of the two numbers, else the chipset's */
    bad += bm_ahi_read();
    bad += !bm_ahi_select(147) || !bm_ahi_read() || !bm_ahi_read() || bm_ahi_read();
    bad += !bm_ahi_select(0x1700 + (511 - 256)) || !bm_ahi_read();
    bad += bm_ahi_select(0) || bm_ahi_read() || bm_ahi_select(0x1700) || bm_ahi_read();
    bad += bm_ahi_nibble(0x58C0) >= 0 || bm_ahi_nibble(0x5894) >= 0 || bm_ahi_nibble(0x5890) >= 0;

    if (mmap((void *)(uintptr_t)Z3, 1u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
        perror("mmap"); return 1;
    }
    uint32_t at = Z3 + 0x1234;
    struct ahi_hdr *h = (struct ahi_hdr *)(uintptr_t)at;
    *h = (struct ahi_hdr){ AHI_MAGIC, 8192, 0, 0, 48000, AHI_S32 | AHI_LOWLAT, { 0, 0 } };
    driver_ring(at);
    bad += ahi_live != h || rate_set != 1;
    uint32_t g = ahi_gen;
    driver_ring(0);
    bad += ahi_live != 0;
    driver_ring(at);                            /* the same address again is a new ring */
    bad += ahi_live != h || ahi_gen == g;
    driver_ring(0);
    h->rate = 96000; driver_ring(at); bad += ahi_live != 0;                 /* not a rate of the screen */
    h->rate = 48000; h->magic = 0; driver_ring(at); bad += ahi_live != 0;
    uint32_t end = Z3 + (1u << 20) - 0x1000;                                /* its frames end outside the card */
    *(struct ahi_hdr *)(uintptr_t)end = (struct ahi_hdr){ AHI_MAGIC, 8192, 0, 0, 48000, 0, { 0, 0 } };
    driver_ring(end); bad += ahi_live != 0;
    driver_ring(0x1000); bad += ahi_live != 0;                              /* chip RAM */
    printf("%s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
