/* bm_gw.h - Pi4000: a real floppy drive on a Greaseweazle (USB), read only.
 *
 * The adapter's protocol, the way from flux times to MFM bits and the order of
 * things: is there a drive, is there a disk, which track does the Amiga want.
 * Without any hardware in it: bm_xhci.c brings the bytes, disk.c takes the
 * tracks, tests/test_gw.c runs it on the PC.
 *
 * Protocol and the idea of the PLL: Greaseweazle by Keir Fraser (public domain).
 * How to tell that a disk was changed (pin 34, a step without a click): as in
 * FloppyBridge by Rob Smith. SPDX-License-Identifier: MIT */
#ifndef BM_GW_H
#define BM_GW_H
#include <stdint.h>

#define GW_TRACKS  168                       /* 84 cylinders, two sides */
#define GW_STRIDE  13312u                    /* bytes a track may take: a turn is about 12500 */

enum gw_state { GW_NONE, GW_STARTING, GW_OLD_FIRMWARE, GW_NO_DRIVE, GW_NO_DISK, GW_DISK };

struct gw_io {
    void *c;
    void (*send)(void *c, const uint8_t *b, unsigned n);
    int  (*want)(void *c, int *motor);       /* the track the Amiga waits for, -1 none; its motor */
    void (*media)(void *c, int in);          /* a disk came, or went (every track is forgotten) */
    uint8_t *(*room)(void *c, int track);    /* where to put one that is not there yet, 0: not needed any more */
    void (*track)(void *c, int track, unsigned nbits, int good);    /* it is there */
    void (*log)(const char *what, int a, int b, int d);
    void (*reset)(void *c);                  /* start the adapter again (DrawBridge: DTR); may be 0 */
    /* writing (DrawBridge so far); all may be 0: read only */
    int  (*wwant)(void *c, const uint16_t **words, unsigned *n, unsigned *gen);   /* a track the Amiga wrote, -1 none */
    void (*wdone)(void *c, unsigned gen, int ok);                                 /* it is on the disk, or not */
    void (*wprot)(void *c, int wp);          /* the disk's write-protect tab, each time it is seen */
    unsigned (*tx_room)(void *c);            /* bytes send() takes at once now; 0 pointer: any */
    void (*nochange)(void *c, int on);       /* no disk change line: what is kept is read anew at each motor start; may be 0 */
};

struct gw {
    struct gw_io io;
    int line;                                /* where the sequence goes on */
    volatile int state;
    uint32_t t0, idle, seen;
    /* the command under way */
    uint8_t cmd, ack, got[36];
    unsigned need, have;
    int busy, dead, had;                     /* had: it had to start again with this disk in */
    uint32_t sent;
    /* the adapter and the drive */
    uint32_t hz; uint8_t major, minor, maxcmd;
    int unit, motor, cyl, track, tries, other;
    int nopin, probe, present, head;         /* no pin 34 (Greaseweazle F1): a disk is found by its index pulses */
    int mark_track; unsigned mark; uint32_t marksum[11];     /* and a swap by the sectors of the last track read */
    /* a flux stream */
    int stream, over; uint8_t op[6]; unsigned nop;
    uint32_t since;                          /* ticks since the last pulse */
    int32_t phase, clock, cell;              /* in 1/16 ticks */
    unsigned nbits, start, nidx, end;
    uint8_t *bits;                           /* 2 * GW_RAW: this turn, and the best so far */
    unsigned best_bits; int best;
    uint32_t reads, retries;
    /* a track the Amiga wrote, sent as flux times while it is coded (two bytes a pulse: no room for all of it) */
    int wtrack, wok, wstat, wend, wpc, wpl;   /* wpl: pin 28 as last read, 0: protected */
    int amotor, tabnow;                      /* the Amiga's motor as last seen; read the tab now (no pin 34) */
    unsigned wgen, wn, wbit, wtot;
    const uint16_t *ww;
    uint32_t wacc; int32_t wsp; uint8_t wfill0;
    uint32_t writes, wfails, wnodisk;        /* wnodisk: ms since a write waits with no disk in, 0 none */
};
#define GW_RAW 20480u                        /* a turn and what comes after it */

void gw_init(struct gw *g, const struct gw_io *io, uint8_t *bits);     /* plugged in; bits: 2 * GW_RAW bytes */
void gw_rx(struct gw *g, const uint8_t *b, unsigned n, uint32_t ms);
void gw_run(struct gw *g, uint32_t ms);      /* again and again, never waits */

/* for the tests */
int gw_sectors(const uint8_t *bits, unsigned nbits, int track, int *seen);
#endif
