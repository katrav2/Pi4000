/* pi500_btuart.h - the UART of the Pi 500's Bluetooth radio. Included by
 * bm_bt.c in the Pi 500 kernel only, in place of the Pi 4's PL011 there. It is
 * a 16550 with one register every 4 bytes. ur() and uw() show it to bm_bt.c as
 * the PL011 it knows: the data, and whether there is something to read, no
 * room to write, or still something being sent.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef PI500_BTUART_H
#define PI500_BTUART_H
#include "pi500.h"

#define N_DATA  0x00                  /* with LCR bit 7: divisor, low */
#define N_IER   0x04                  /* ... high */
#define N_FCR   0x08                  /* read: interrupt state */
#define N_LCR   0x0c
#define N_MCR   0x10
#define N_LSR   0x14
#define N_MSR   0x18                  /* bit 4: CTS, the radio is ready to receive */
#define UART_CLOCK 96000000u          /* fixed */

static volatile uint32_t rx_overrun;
static volatile char drain_lock;

static inline uint32_t nr(uint32_t off) { return sw32(*(volatile uint32_t *)(PI500_BT_UART + off)); }
static inline void nw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(PI500_BT_UART + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }

/* line status; reading it clears the overrun bit, so count it here */
static uint32_t line(void)
{
    uint32_t s = nr(N_LSR);
    if (s & 0x02u) rx_overrun++;
    return s;
}

static uint32_t ur(uint32_t off)
{
    if (off == U_DR) return nr(N_DATA) & 0xffu;
    uint32_t s = line();                              /* U_FR */
    return (s & 0x01u ? 0 : FR_RXFE) | (s & 0x20u ? 0 : FR_TXFF) | (s & 0x40u ? 0 : FR_BUSY);
}
static void uw(uint32_t off, uint32_t v) { if (off == U_DR) nw(N_DATA, v); }

static void uart_baud(uint32_t baud)
{
    uint32_t div = (UART_CLOCK / 16u + baud / 2u) / baud;
    for (int k = 0; k < 20000 && (ur(U_FR) & FR_BUSY); k++) spin_us(1);   /* until all is sent */
    while (__atomic_test_and_set(&drain_lock, __ATOMIC_ACQUIRE)) ;        /* core 3 must not read the divisor as data */
    nw(N_IER, 0);                                     /* polled: no interrupts */
    nw(N_LCR, 0x83);
    nw(N_DATA, div & 0xffu);
    nw(N_IER, div >> 8);
    nw(N_LCR, 0x03);                                  /* 8N1 */
    nw(N_FCR, 0x07);                                  /* FIFOs on and empty */
    nw(N_MCR, 0x03u | (use_flow ? 0x20u : 0u));       /* DTR, RTS; RTS/CTS flow control */
    __atomic_clear(&drain_lock, __ATOMIC_RELEASE);
}
#endif
