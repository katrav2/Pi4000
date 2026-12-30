/* SPDX-License-Identifier: GPL-2.0-only
 * The DragonRise 0079:0011 (a SNES-style USB pad, its cross on X/Y as
 * 0/127/255). Its own report descriptor (101 bytes, as hid-dr.c in Linux
 * describes it) names its five bytes X, X, X, X, Y: the first X is a constant 1,
 * the cross's X is the fourth. Taking the first X, left and right were lost
 * ("[PAD] axis X: rest 1"; on the Pi "fields=15"). Linux shows the descriptor
 * it puts in its place (orig_fixed): both give all four directions now. An
 * axis whose rest is only off the middle (a gameport adapter) still has its
 * own centre. */
#include <stdio.h>
#include <stdlib.h>
#include "../machine/Emu68/src/frf_usb/tinyusb/frf_r19_hid_descriptor.h"
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static const unsigned char orig[] = {      /* what the pad sends */
    0x05,0x01,0x09,0x04,0xa1,0x01,0xa1,0x02,0x75,0x08,0x95,0x05,0x15,0x00,0x26,0xff,0x00,0x35,0x00,0x46,
    0xff,0x00,0x09,0x30,0x09,0x30,0x09,0x30,0x09,0x30,0x09,0x31,0x81,0x02,0x75,0x04,0x95,0x01,0x25,0x07,
    0x46,0x3b,0x01,0x65,0x14,0x09,0x00,0x81,0x42,0x65,0x00,0x75,0x01,0x95,0x0a,0x25,0x01,0x45,0x01,0x05,
    0x09,0x19,0x01,0x29,0x0a,0x81,0x02,0x06,0x00,0xff,0x75,0x01,0x95,0x0a,0x25,0x01,0x45,0x01,0x09,0x01,
    0x81,0x02,0xc0,0xa1,0x02,0x75,0x08,0x95,0x04,0x46,0xff,0x00,0x26,0xff,0x00,0x09,0x02,0x91,0x02,0xc0,
    0xc0 };
static const unsigned char fixed[] = {     /* what Linux puts in its place */
    0x05,0x01,0x09,0x04,0xa1,0x01,0xa1,0x02,0x14,0x75,0x08,0x95,0x03,0x81,0x01,0x26,0xff,0x00,0x95,0x02,
    0x09,0x30,0x09,0x31,0x81,0x02,0x75,0x01,0x95,0x04,0x81,0x01,0x25,0x01,0x95,0x0a,0x05,0x09,0x19,0x01,
    0x29,0x0a,0x81,0x02,0x95,0x0a,0x81,0x01,0xc0,0xc0 };
static struct frf_hid_map m;
static unsigned dirs(int x, int y)                /* 1 left, 2 right, 4 up, 8 down */
{
    unsigned char r[8] = {0x01,0x7f,0x7f,(unsigned char)x,(unsigned char)y,0x0f,0,0};
    uint16_t joy; int fire;
    CHECK(frf_hid_gamepad_decode(&m, r, 8, &joy, &fire));
    return (joy & 0x0200 ? 1u : 0u) | (joy & 0x0002 ? 2u : 0u) | (((joy >> 8) ^ (joy >> 9)) & 1 ? 4u : 0u) | ((joy ^ (joy >> 1)) & 1 ? 8u : 0u);
}
static const unsigned char *desc; static unsigned desc_n;
static void pad(int rest)                        /* plugged in, the first report, then the cross */
{
    CHECK(frf_hid_gamepad_parse(&m, desc, desc_n) && m.valid);
    CHECK(m.count == 12);                        /* X, Y and 10 buttons: no second X */
    (void)dirs(rest, rest == 1 ? 127 : rest);
    for (int k = 0; k < 2; k++) {
        CHECK(dirs(127, 127) == 0);
        CHECK(dirs(0, 127) == 1);   CHECK(dirs(127, 127) == 0);
        CHECK(dirs(255, 127) == 2); CHECK(dirs(127, 127) == 0);
        CHECK(dirs(127, 0) == 4);   CHECK(dirs(127, 127) == 0);
        CHECK(dirs(127, 255) == 8); CHECK(dirs(0, 0) == 5); CHECK(dirs(255, 255) == 10);
    }
}
static void both(const unsigned char *d, unsigned n)
{
    desc = d; desc_n = n;
    pad(127);                    /* a first report at rest */
    pad(1);                      /* X = 1, as this pad sends it */
    pad(0); pad(255);            /* at either end */
    {   /* off the middle but not at an end: still its own centre (a gameport adapter) */
        CHECK(frf_hid_gamepad_parse(&m, desc, desc_n));
        (void)dirs(90, 90);
        CHECK(dirs(90, 90) == 0 && dirs(127, 90) == 2 && dirs(90, 90) == 0 && dirs(40, 90) == 1);
    }
    {   /* an axis that sits at an end for good is no held direction */
        CHECK(frf_hid_gamepad_parse(&m, desc, desc_n));
        for (int k = 0; k < 5; k++) CHECK(dirs(0, 255) == 0);
    }
}
int main(void)
{
    CHECK(sizeof orig == 101);                   /* the size hid-dr.c looks for */
    both(orig, sizeof orig);
    both(fixed, sizeof fixed);
    puts("DragonRise 0079:0011: all four directions, with its own descriptor and with Linux's");
    return 0;
}
