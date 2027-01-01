/* bm_db.h - Pi4000: a real floppy drive on a DrawBridge (USB), read only.
 *
 * DrawBridge, also "Arduino Amiga Floppy Disk Reader/Writer", by Rob Smith: an
 * Arduino (Nano or Pro Mini, with an FTDI USB serial chip at 2 Mbaud) between
 * the USB port and a PC floppy drive. Unlike a Greaseweazle it sends no flux
 * times: it sorts each pulse into 01, 001 or 0001 itself and sends those, two
 * to a byte, in a stream that says where the index is. This file is the
 * order of things (is there a drive, is there a disk, which track does the
 * Amiga want) and the way from those bytes to a turn of MFM bits. Without any hardware in it: bm_xhci.c brings the bytes,
 * disk.c takes the tracks, tests/test_db.c runs it on the PC.
 *
 * Written anew from what the protocol is, as FloppyBridge and the DrawBridge
 * firmware use it (github.com/RobSmithDev). SPDX-License-Identifier: MIT */
#ifndef BM_DB_H
#define BM_DB_H
#include <stdint.h>
#include "bm_gw.h"                           /* enum gw_state, struct gw_io, GW_RAW, gw_sectors() */
#define DB_RAW 14336u                        /* bytes: a turn from the index and 10000 bits more, and room */
struct db {
    struct gw_io io;
    int line;                                /* where the sequence goes on */
    volatile int state;                      /* enum gw_state, as for the Greaseweazle: the menu shows it */
    uint32_t t0, idle, seen, sent;
    /* the command under way */
    uint8_t cmd, got[8], win[5];
    unsigned need, have;
    int busy, sync, dead, had, stream, ending, kicks, hp;
    unsigned sbyte; uint8_t codes;
    /* the adapter and the drive */
    int major, minor, adv;                   /* adv: the "advanced" build that reads pin 34 */
    uint8_t flags;
    int motor, cyl, track, tries, other;
    /* a track */
    uint8_t *bits;                           /* DB_RAW bytes of this turn, then GW_RAW on: the best so far */
    unsigned nbits, best_bits, idx[2]; int best, nidx, enough, noidx;
    uint32_t t1;
    uint32_t reads, retries;
    /* a track the Amiga wrote: coded for '}' into bits (nothing is read meanwhile) */
    int wtrack, wok;
    unsigned wgen, wlen, wpos;
    uint32_t writes, wfails, wnodisk;        /* wnodisk: ms since a write waits with no disk in, 0 none */
    int amotor, tabnow;                      /* the Amiga's motor as last seen; read the tab now (no pin 34) */
};
void db_init(struct db *g, const struct gw_io *io, uint8_t *bits);     /* plugged in; bits: 2 * GW_RAW bytes */
void db_rx(struct db *g, const uint8_t *b, unsigned n, uint32_t ms);
void db_run(struct db *g, uint32_t ms);      /* again and again, never waits */
/* for the tests: the length of the turn in bits that start at the index; 0 if none is found */
unsigned db_turn(const uint8_t *bits, unsigned nbits);
/* a track the Amiga wrote (n MFM words) coded for the '}' command, precomp: from cylinder 40 in;
   the bytes, 0 if they do not fit into room */
unsigned db_precomp(uint8_t *out, unsigned room, const uint16_t *words, unsigned n, int precomp);
#endif
