/* bm_ahi_port.h - Pi4000: what the AHI driver aga-hdmi.audio (tools/ahi) may
 * read of the kernel's counters while the virtual AGA chipset is the machine.
 *
 * It writes a counter's number to $DFF1E8 and reads two words from $DFF1EA.
 * Those are chipset registers here (SPRHPTH/L), so only the two numbers the
 * driver asks for count, and only the two reads that follow; everything else
 * goes to the chipset as before. Core 0 only (68k register accesses).
 * SPDX-License-Identifier: MIT */
#ifndef BM_AHI_PORT_H
#define BM_AHI_PORT_H
#include <stdint.h>

#define BM_AHI_SEL_BUILD 147u               /* AGA_D_BUILD_BOARD */
#define BM_AHI_SEL_AHI   0x17FFu            /* AGA_D_AHI: $1700 + (511 - 256) */

static uint8_t bm_ahi_words;                /* reads of $DFF1EA that are the driver's */

static inline int bm_ahi_select(uint32_t v)
{
    v &= 0xffffu;
    bm_ahi_words = v == BM_AHI_SEL_BUILD || v == BM_AHI_SEL_AHI ? 2 : 0;
    return bm_ahi_words != 0;
}
static inline int bm_ahi_read(void)
{
    if (!bm_ahi_words) return 0;
    bm_ahi_words--;
    return 1;
}
/* the ring's address, four bits a word: $58A0 + n, bit 1 always clear */
static inline int bm_ahi_nibble(uint32_t v)
{
    return (v & 0xFFE2u) == 0x58A0u ? (int)((v & 1u) | ((v >> 1) & 14u)) : -1;
}
#endif
