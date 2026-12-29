/* pi500_fan.h - Pi4000 on the Raspberry Pi 5: the fan in the board's own socket
 * (docs/PI500.md). A part of bm_xhci.c, like pi500_xhci.h: the fan hangs on the
 * RP1, and core 1 is the one that talks to it.
 *
 * On at 60 degrees, off again below 50, at full speed. The speed control needs
 * a clock of the RP1 that nothing here sets up. Without a reading the fan runs.
 *
 * GPIO 45 of the RP1, low = on; the temperature as in Linux (bcm2711_thermal,
 * values from the device tree bcm2712d0-rpi-5-b).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef PI500_FAN_H
#define PI500_FAN_H

/* the chip's reading in thousandths of a degree, -1: none */
static int fan_temp(uint32_t raw)
{
    if (!(raw & (1u << 16 | 1u << 10))) return -1;
    return 450000 - 550 * (int)(raw & 0x3ffu);
}
static int fan_want(int on, int t)
{
    if (t < 0 || t >= 60000) return 1;
    return t < 50000 ? 0 : on;
}

#ifndef PI500_XHCI_BOARD
static void fan_set(int on)
{
    const uint32_t bit = 1u << (45 - 34);
    const uintptr_t rio = rp1 + 0xe8000u;
    wr(rio + (on ? 0x3000u : 0x2000u), bit);             /* the level first: clear or set */
    wr(rio + 0x2004u, bit);                              /* output */
    uintptr_t pad = rp1 + 0xf8004u + (45 - 34) * 4u, ctl = rp1 + 0xd8004u + (45 - 34) * 8u;
    wr(pad, rd(pad) & ~(1u << 7));                       /* output not off */
    wr(ctl, (rd(ctl) & ~0xf01fu) | 5u);                  /* a plain pin */
}

/* once a second from bm_xhci_main() */
static void fan_service(void)
{
    static uint64_t next;
    static int on = -1;
    if (!pi500_is_pi5 || !rp1 || now() < next) return;
    next = now() + hz();
    int t = fan_temp(rd(PI500_IO + 0x17fb200ul)), want = fan_want(on > 0, t);
    if (want == on) return;
    on = want;
    fan_set(on);
    kprintf("[FAN] %s at %d degrees\n", on ? "on" : "off", t < 0 ? -1 : t / 1000);
}
#else
static void fan_service(void) { (void)fan_want; (void)fan_temp; }
#endif
#endif
