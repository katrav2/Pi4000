/* bm_trouble.h - Pi4000 v1.95 (issue #62): what the log cannot tell. When the SD
 * card does not answer any more, or core 2 (card, network, Amiga's drives) hangs,
 * log.txt ends without a word: it is on that card and written by that core. So
 * core 3 says it on the screen, for a photo. Included by aga_hvs.c, no kernel
 * calls: tests/test_v195_trouble.c runs it on the PC.
 * SPDX-License-Identifier: MIT */
#ifndef BM_TROUBLE_H
#define BM_TROUBLE_H
struct bm_trouble { uint32_t sd_ev, beat; uint64_t beat_t; int up; };          /* busy: v1.97, seconds the card has been busy */
static char *tr_s(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *tr_u(char *p, uint32_t v) { char b[11]; int n = 0; do b[n++] = (char)('0' + v % 10u); while (v /= 10u); while (n) *p++ = b[--n]; return p; }

/* now, hz: a clock. 1: out (at most 38 characters) is to be shown, for 10 s from now */
static int trouble_look(struct bm_trouble *t, uint64_t now, uint64_t hz, int en, uint32_t sd_ev, int sd_rc, int sd_gone,
                        uint32_t lba, uint32_t wr, uint32_t busy, uint32_t beat, uint32_t step, char *out)
{
    char *p = out;
    if (!t->up || beat != t->beat) { t->beat = beat; t->beat_t = now; t->up = 1; }
    if (sd_ev != t->sd_ev || sd_gone) {
        t->sd_ev = sd_ev;
        p = tr_s(p, sd_gone ? (en ? "SD card: no answer " : "SD-Karte stumm ") : (en ? "SD card restarted " : "SD-Karte neu "));
        *p++ = wr ? 'w' : 'r'; *p++ = '-';
        p = tr_u(p, (uint32_t)(sd_rc < 0 ? -sd_rc : sd_rc)); *p++ = ' ';
        p = tr_u(p, lba); *p = 0;
        return 1;
    }
    if (busy >= 3) {                                /* it answers, and works on something of its own */
        p = tr_s(p, en ? "SD card is busy, please wait " : "SD-Karte arbeitet, bitte warten ");
        p = tr_u(p, busy); p = tr_s(p, " s"); *p = 0;
        return 1;
    }
    if (beat && now - t->beat_t > 8u * hz) {        /* longer than everything it may wait for */
        p = tr_s(p, en ? "Core 2 hangs, step " : "Kern 2 haengt, Schritt ");
        p = tr_u(p, step); *p++ = ' '; *p++ = wr ? 'w' : 'r'; p = tr_u(p, lba); *p = 0;
        return 1;
    }
    return 0;
}
#endif
