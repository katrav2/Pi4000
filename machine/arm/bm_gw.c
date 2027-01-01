/* bm_gw.c - Pi4000: a real floppy drive on a Greaseweazle. See bm_gw.h.
 * Writing: CMD_WRITE_FLUX (8), not from the index, then the flux times as in a
 * read (1..249 ticks: one byte; up to 1524: two, 250 + (n-250)/255 and
 * 1 + (n-250)%255), a 0 at the end, and the firmware's status byte; then
 * CMD_GET_FLUX_STATUS. Pin 28 is the disk's write-protect tab (low: protected).
 * SPDX-License-Identifier: MIT */
#include "bm_gw.h"
#include <string.h>

enum { C_INFO = 0, C_SEEK = 2, C_HEAD = 3, C_MOTOR = 6, C_READ = 7, C_WRITE = 8, C_STATUS = 9, C_SELECT = 12, C_DESELECT = 13,
       C_BUS = 14, C_RESET = 16, C_PIN = 20, C_NOCLICK = 22 };
enum { A_OK = 0, A_NOINDEX = 2, A_NOTRK0 = 3, A_WRPROT = 6, A_BADPIN = 10, A_NONE = 255 };

/* ---- flux to bits ------------------------------------------------------ */
static void bit(struct gw *g, int v)
{
    if (!g->nidx || g->nbits >= GW_RAW * 8u) return;          /* nothing before the first index */
    uint8_t *p = &g->bits[g->nbits >> 3], m = (uint8_t)(0x80u >> (g->nbits & 7u));
    if (v) *p |= m; else *p &= (uint8_t)~m;
    g->nbits++;
}
static void pulse(struct gw *g, uint32_t ticks)
{
    uint32_t t = g->since + ticks;
    g->since = 0;
    if (t > g->hz / 1000u) t = g->hz / 1000u;                 /* a millisecond of nothing is enough */
    g->phase += (int32_t)(t * 16u);
    if (g->phase < g->clock / 2) return;                      /* a pulse too early to be one: noise */
    int zeros = 0;
    while (g->phase >= g->clock + g->clock / 2) { g->phase -= g->clock; zeros++; bit(g, 0); }
    g->phase -= g->clock;
    bit(g, 1);
    if (zeros <= 3) g->clock += g->phase / (zeros + 1) / (g->tries & 1 ? 40 : 20);    /* in step: follow the disk's speed a little */
    else g->clock += (g->cell - g->clock) / 10;               /* a gap: back to the middle */
    int32_t lo = g->cell - g->cell / 10, hi = g->cell + g->cell / 10;
    if (g->clock < lo) g->clock = lo;
    if (g->clock > hi) g->clock = hi;
    /* and the window is moved by a part of what it was off: 60 % keeps up with
       a disk whose speed wavers, 25 % is not led astray by single pulses -
       a track with errors is tried both ways */
    g->phase -= g->phase * (g->tries & 1 ? 25 : 60) / 100;
}
static uint32_t n28(const uint8_t *p) { return (uint32_t)(p[0] >> 1) | (uint32_t)(p[1] >> 1) << 7 | (uint32_t)(p[2] >> 1) << 14 | (uint32_t)(p[3] >> 1) << 21; }
static void flux(struct gw *g, uint8_t b)
{
    if (g->nop) {
        g->op[g->nop++] = b;
        if (g->op[0] < 255) { g->nop = 0; pulse(g, 250u + (g->op[0] - 250u) * 255u + b - 1u); return; }
        if (g->nop < 6) return;
        g->nop = 0;
        uint32_t n = n28(&g->op[2]);
        if (g->op[1] == 2) g->since += n;                     /* no pulse for that long */
        else if (g->op[1] == 1) {                             /* the index, n ticks after the last pulse */
            if (g->nidx++ == 1) g->end = g->nbits + (g->since + n) * 16u / (uint32_t)g->clock;
        }
        return;
    }
    if (b == 0) { g->stream = 0; return; }
    if (b < 250) pulse(g, b);
    else { g->op[0] = b; g->nop = 1; }
}

/* ---- one turn, joined where it meets itself ----------------------------- */
static int at(const uint8_t *b, unsigned i) { return b[i >> 3] >> (7u - (i & 7u)) & 1; }
static uint32_t w32(const uint8_t *b, unsigned n, unsigned i)   /* 32 bits from bit i, round the turn */
{
    uint32_t v = 0;
    for (int k = 0; k < 32; k++) { v = v << 1 | (uint32_t)at(b, i); if (++i >= n) i -= n; }
    return v;
}
/* From one index to the next is a turn, but only to within a bit or two, and a
   sector may well lie across it. After the second index the same bits come
   again: where exactly, says how long the turn is. The turn is then taken from
   a little after the index to the same place a turn later. What is compared
   has to be long: an empty sector and the gap behind it look the same every
   two bits, for 12700 bits. */
static unsigned join(struct gw *g, uint8_t *b, unsigned nbits, unsigned end)
{
    enum { FROM = 128, LEN = 13400, OFF = 40 };
    if (end < 1000) return 0;
    if (end > GW_STRIDE * 8u - 64u) return 0;
    int best = -1, off = 0;
    unsigned have = nbits > end + FROM + OFF ? nbits - end - FROM - OFF : 0;
    if (have > LEN) have = LEN;
    if (have >= 128)
        for (int o = 0; o <= 2 * OFF; o++) {                  /* 0, 1, -1, 2, -2 ... */
            int d = o & 1 ? (o + 1) / 2 : -(o / 2), same = 0;
            for (unsigned i = 0; i < have; i++) same += at(b, FROM + i) == at(b, (unsigned)((int)(end + FROM + i) + d));
            if (same > best) { best = same; off = d; }
        }
    if (best * 10 < (int)have * 9) { off = 0; have = 0; }     /* nothing alike: unformatted, or weak bits */
    unsigned len = (unsigned)((int)end + off), sh = have ? FROM : 0;
    if (sh) {                                                 /* b[sh .. sh+len) to the front */
        for (unsigned i = 0; i < (len + 7u) / 8u; i++) b[i] = b[i + sh / 8u];
    }
    (void)g;
    return len;
}

/* the good AmigaDOS sectors in a turn; *seen: how many headers there are */
int gw_sectors(const uint8_t *b, unsigned n, int track, int *seen)
{
    uint32_t v = 0, ok = 0; int hdr = 0;
    if (n < 9000) { *seen = 0; return 0; }
    v = w32(b, n, n - 32);
    for (unsigned i = 0; i < n; i++) {
        v = v << 1 | (uint32_t)at(b, i);
        if (v != 0x44894489u) continue;
        unsigned p = (i + 1) % n;
#define L(k) w32(b, n, (p + (unsigned)(k) * 32u) % n)
        uint32_t info = (L(0) & 0x55555555u) << 1 | (L(1) & 0x55555555u), sum = 0;
        if (info >> 24 != 255) continue;
        for (int k = 0; k < 10; k++) sum ^= L(k);
        if ((sum & 0x55555555u) != ((L(10) & 0x55555555u) << 1 | (L(11) & 0x55555555u))) { hdr++; continue; }
        unsigned s = info >> 8 & 255;
        if (s > 21) continue;
        hdr++;
        if ((int)(info >> 16 & 255) != track) continue;       /* another track's: a protection, or the head is not there yet */
        sum = 0;
        for (int k = 14; k < 270; k++) sum ^= L(k);
        if ((sum & 0x55555555u) == ((L(12) & 0x55555555u) << 1 | (L(13) & 0x55555555u))) ok |= 1u << s;
#undef L
    }
    *seen = hdr;
    int c = 0;
    for (; ok; ok &= ok - 1) c++;
    return c;
}

/* Without pin 34 a disk swapped between two looks is only seen by what is on
   it: the data checksums its AmigaDOS headers give, sector by sector. */
static unsigned marks(const uint8_t *b, unsigned n, int track, uint32_t *sum)
{
    unsigned have = 0; uint32_t v;
    if (n < 9000) return 0;
    v = w32(b, n, n - 32);
    for (unsigned i = 0; i < n; i++) {
        v = v << 1 | (uint32_t)at(b, i);
        if (v != 0x44894489u) continue;
        unsigned p = (i + 1) % n;
#define L(k) w32(b, n, (p + (unsigned)(k) * 32u) % n)
        uint32_t info = (L(0) & 0x55555555u) << 1 | (L(1) & 0x55555555u), hs = 0;
        unsigned s = info >> 8 & 255;
        if (info >> 24 != 255 || (int)(info >> 16 & 255) != track || s > 10) continue;
        for (int k = 0; k < 10; k++) hs ^= L(k);
        if ((hs & 0x55555555u) != ((L(10) & 0x55555555u) << 1 | (L(11) & 0x55555555u))) continue;
        sum[s] = (L(12) & 0x55555555u) << 1 | (L(13) & 0x55555555u);
        have |= 1u << s;
#undef L
    }
    return have;
}
/* ---- a track to write, as flux times ---------------------------------------
   Each 1 of the MFM bits is a pulse; the time to it is the cells since the
   one before (2 us each). Precompensation from cylinder 40 on: a pulse with a
   neighbour two cells away on one side only would be pushed away from it on
   the disk, so it is written that much nearer to it (125 ns, as the DrawBridge
   firmware does). 8 bytes of gap (0xAA) follow the Amiga's words, as for the
   DrawBridge, so that trackdisk's last sector is written whole. */
#define GW_FILL 64u                          /* bits */
static int wb(const struct gw *g, unsigned k)
{
    if (k < 16u * g->wn) return g->ww[k >> 4] >> (15u - (k & 15u)) & 1;
    if (k < g->wtot) { unsigned j = (k - 16u * g->wn) >> 3; return ((j ? 0xAAu : g->wfill0) >> (7u - (k & 7u))) & 1; }
    return 0;
}
static void gw_wstart(struct gw *g, int precomp)
{
    g->wbit = 0; g->wacc = 0; g->wsp = 0; g->wend = 0;
    g->wtot = 16u * g->wn + GW_FILL;
    g->wfill0 = g->wn && (g->ww[g->wn - 1] & 1) ? 0x2A : 0xAA;                  /* no 11 at the seam */
    g->wpc = precomp ? (int)((uint64_t)g->hz * 125u / 1000000000u) : 0;
}
/* the next bytes of the stream, up to room (at least 2); the 0 at its end too */
static unsigned gw_wflux(struct gw *g, uint8_t *out, unsigned room)
{
    unsigned o = 0, cell = (unsigned)g->cell / 16u;                          /* g->cell is in 1/16 ticks */
    while (o + 2u <= room && g->wbit < g->wtot) {
        unsigned k = g->wbit++;
        g->wacc += cell;
        if (!wb(g, k)) continue;
        int32_t sh = 0;
        if (g->wpc) {
            int left = k >= 2 && wb(g, k - 2), right = wb(g, k + 2);
            sh = left && !right ? -g->wpc : right && !left ? g->wpc : 0;
        }
        int32_t t = (int32_t)g->wacc + sh - g->wsp;
        g->wsp = sh; g->wacc = 0;
        if (t < (int32_t)cell) t = (int32_t)cell;
        if (t > 1524) t = 1524;
        if (t < 250) out[o++] = (uint8_t)t;
        else { out[o++] = (uint8_t)(250 + (t - 250) / 255); out[o++] = (uint8_t)(1 + (t - 250) % 255); }
    }
    if (g->wbit >= g->wtot && o < room && !g->wend) { out[o++] = 0; g->wend = 1; }
    return o;
}
/* ---- commands ------------------------------------------------------------ */
static void say(struct gw *g, const char *t, int a, int b, int d) { if (g->io.log) g->io.log(t, a, b, d); }
/* no disk in: a track the Amiga wrote waits for the next one, 5 s at most */
static void gw_nodisk(struct gw *g, uint32_t ms)
{
    const uint16_t *w; unsigned n, gen;
    if (!g->io.wwant || g->io.wwant(g->io.c, &w, &n, &gen) < 0) { g->wnodisk = 0; return; }
    if (!g->wnodisk) { g->wnodisk = ms | 1u; return; }
    if (ms - g->wnodisk < 5000u) return;
    say(g, "write: no disk for it (track)", g->io.wwant(g->io.c, &w, &n, &gen), 0, 0);
    g->writes++; g->wfails++; g->wnodisk = 0;
    g->io.wdone(g->io.c, gen, 0);
}
static void command(struct gw *g, uint32_t ms, const uint8_t *p, unsigned n, unsigned extra)
{
    uint8_t b[16];
    b[0] = p[0]; b[1] = (uint8_t)(n + 1);
    for (unsigned i = 1; i < n; i++) b[i + 1] = p[i];
    g->cmd = p[0]; g->ack = A_NONE; g->need = 2 + extra; g->have = 0;
    g->busy = 1; g->sent = ms;
    g->io.send(g->io.c, b, n + 1);
}
void gw_rx(struct gw *g, const uint8_t *b, unsigned n, uint32_t ms)
{
    while (n) {
        if (g->stream) { g->sent = ms; flux(g, *b++); n--; continue; }
        if (g->wstat) { g->got[0] = *b++; n--; g->wstat = 0; g->busy = 0; continue; }     /* a write's status byte */
        if (!g->busy) return;                                 /* nobody asked */
        g->got[g->have++] = *b++; n--;
        if (g->have == 2) {
            if (g->got[0] != g->cmd) { g->dead = 1; g->busy = 0; return; }
            g->ack = g->got[1];
            if (g->ack != A_OK) g->need = 2;                  /* a refusal has nothing more to say */
        }
        if (g->have >= 2 && g->have >= g->need) {
            g->busy = 0;
            if (g->cmd == C_READ && g->ack == A_OK) g->stream = 1;
        }
    }
}

/* ---- the order of things: a sequence that can wait anywhere ------------- */
#define WAIT(cond)     do { g->line = __LINE__; __attribute__((fallthrough)); case __LINE__: if (!(cond)) return; } while (0)
#define ASK(ex, ...)   do { const uint8_t q_[] = { __VA_ARGS__ }; command(g, ms, q_, sizeof q_, ex); WAIT(!g->busy); } while (0)
#define SLEEP(n)       do { g->t0 = ms; WAIT(ms - g->t0 >= (n)); } while (0)
/* every new command costs a turn of the loop, not time */

static void gone(struct gw *g)
{
    if (g->state == GW_DISK) { g->io.media(g->io.c, 0); say(g, "disk out", 0, 0, 0); }
    g->state = GW_NO_DISK; g->mark = 0;
}
static void lost(struct gw *g) { if (g->had) { g->had = 0; g->io.media(g->io.c, 0); say(g, "disk out, or another one", 0, 0, 0); } }
static void restart(struct gw *g)            /* the Amiga keeps its disk, and waits a moment longer */
{
    if (g->state == GW_DISK) g->had = 1;
    g->state = GW_STARTING;
    g->line = 0; g->busy = g->stream = g->dead = 0; g->nop = 0; g->probe = 0; g->mark = 0; g->wstat = 0;
}
void gw_init(struct gw *g, const struct gw_io *io, uint8_t *bits)
{
    memset(g, 0, sizeof *g);
    g->io = *io; g->bits = bits;
    g->state = GW_STARTING;
    g->wtrack = -1;
}

void gw_run(struct gw *g, uint32_t ms)
{
    if (g->state != GW_DISK) gw_nodisk(g, ms); else g->wnodisk = 0;
    if (g->dead || ((g->busy || g->stream) && ms - g->sent > 6000u)) {      /* an answer that never came, or the wrong one */
        say(g, "no answer, starting again (command, dead)", g->cmd, g->dead, 0);
        restart(g);
        g->t0 = ms; g->line = -1;
    }
    switch (g->line) {
    case -1:
        if (ms - g->t0 < 1000u) return;
        /* fall through */
    case 0:
        ASK(32, C_INFO, 0);
        if (g->ack == A_OK) {
            const uint8_t *r = g->got + 2;
            g->major = r[0]; g->minor = r[1]; g->maxcmd = r[3];
            g->hz = (uint32_t)r[4] | (uint32_t)r[5] << 8 | (uint32_t)r[6] << 16 | (uint32_t)r[7] << 24;
            say(g, "firmware, model", g->major, g->minor, r[8]);
        }
        if (g->ack != A_OK || !g->got[4] || g->maxcmd < C_PIN || g->hz < 1000000u || g->hz > 400000000u) {
            lost(g);
            g->state = GW_OLD_FIRMWARE;                       /* or in its update mode */
            say(g, "firmware too old, or in update mode", g->major, g->minor, g->maxcmd);
            WAIT(0);
        }
        g->cell = (int32_t)((uint64_t)g->hz * 32u / 1000000u);  /* 2 us */
        ASK(0, C_RESET);
        ASK(0, C_BUS, 1);                                     /* as a PC's floppy cable: drive A after the twist, B before it */
    look_for_drive:
        for (g->unit = 0; g->unit < 2; g->unit++) {
            ASK(0, C_SELECT, (uint8_t)g->unit);
            if (g->ack != A_OK) continue;
            if (g->had) {                                     /* changed meanwhile? to be asked before a step clears it */
                ASK(1, C_PIN, 34);
                if (g->ack != A_OK || !g->got[2]) lost(g);       /* no pin 34 (F1): it cannot say, so it counts as changed */
            }
            ASK(0, C_SEEK, 0);
            if (g->ack == A_OK) break;
            ASK(0, C_DESELECT);
        }
        if (g->unit == 2) {
            lost(g);
            if (g->state != GW_NO_DRIVE) say(g, "no drive answers", 0, 0, 0);
            g->state = GW_NO_DRIVE;
            SLEEP(5000);
            goto look_for_drive;
        }
        say(g, "drive found (0 A, 1 B)", g->unit, 0, 0);
        ASK(1, C_PIN, 34);                                    /* only some models can read it: not the F1 */
        g->nopin = g->ack == A_BADPIN;
        if (g->nopin) say(g, "no disk change line (pin 34): disks are found by the index pulses", 0, 0, 0);
        if (g->io.nochange) g->io.nochange(g->io.c, g->nopin);
        g->state = g->had ? GW_DISK : GW_NO_DISK; g->had = 0; g->seen = ms; g->cyl = 0; g->motor = 0; g->idle = ms; g->other = -1;

        for (;;) {
            /* ---- without pin 34: the motor runs for one turn, and the index says if a disk is in ---- */
            if (g->probe) {
                ASK(0, C_SELECT, (uint8_t)g->unit);
                g->probe = g->motor ? 2 : 1;                  /* 2: it was running, and goes on */
                if (!g->motor) { ASK(0, C_MOTOR, (uint8_t)g->unit, 1); g->motor = 1; }
                g->nbits = g->nidx = g->end = 0; g->nop = 0; g->since = 0; g->phase = 0; g->clock = g->cell;
                {   /* a turn: index to index, 450 ms at most - an empty drive is seen then, not after 6 s */
                    uint32_t l = g->hz / 100u * 45u;
                    ASK(0, C_READ, (uint8_t)l, (uint8_t)(l >> 8), (uint8_t)(l >> 16), (uint8_t)(l >> 24), 2, 0, 0, 0, 0, 0);
                }
                if (g->ack == A_OK) WAIT(!g->stream);
                ASK(0, C_STATUS);
                g->present = g->ack == A_OK && g->nidx >= 1;
                if (g->present && g->io.wprot) { ASK(1, C_PIN, 28); g->wpl = g->ack == A_OK ? g->got[2] : 0; }
                if (g->present && g->state == GW_DISK && g->mark_track == g->cyl * 2 + g->head && g->mark) {
                    uint32_t sum[11]; unsigned both = marks(g->bits, g->nbits, g->mark_track, sum) & g->mark, same = 0, n = 0;
                    for (unsigned k = 0; k < 11; k++) if (both >> k & 1) { n++; same += sum[k] == g->marksum[k]; }
                    if (n >= 3 && same < n) { say(g, "another disk (track, sectors that differ)", g->mark_track, (int)(n - same), 0); g->present = 0; }
                }
                if (g->probe == 1) {
                    ASK(0, C_MOTOR, (uint8_t)g->unit, 0);
                    g->motor = 0;
                    ASK(0, C_DESELECT);
                }
                g->probe = 0; g->seen = ms;
                if (g->state == GW_NO_DISK && g->present) {
                    g->state = GW_DISK; g->idle = ms;
                    say(g, "disk in", 0, 0, 0);
                    g->io.media(g->io.c, 1);
                    if (g->io.wprot) g->io.wprot(g->io.c, !g->wpl);
                } else if (g->state == GW_DISK && !g->present) gone(g);
                SLEEP(g->state == GW_NO_DISK ? 2000 : 2);
                continue;
            }
            /* ---- no disk: a step tells the drive to look again ---- */
            while (g->state == GW_NO_DISK) {
                g->other = -1;
                if (g->nopin) { g->probe = 1; break; }
                if (g->motor) { ASK(0, C_MOTOR, (uint8_t)g->unit, 0); g->motor = 0; }
                ASK(0, C_SELECT, (uint8_t)g->unit);
                if (g->maxcmd >= C_NOCLICK) ASK(0, C_NOCLICK);
                if (g->maxcmd < C_NOCLICK || g->ack != A_OK) {
                    ASK(0, C_SEEK, (uint8_t)(g->cyl ? 0 : 1));
                    if (g->ack == A_OK) g->cyl = !g->cyl;
                }
                ASK(1, C_PIN, 34);
                if (g->ack == A_OK && g->got[2]) {
                    g->state = GW_DISK; g->idle = g->seen = ms;
                    say(g, "disk in", 0, 0, 0);
                    g->io.media(g->io.c, 1);
                    if (g->io.wprot) { ASK(1, C_PIN, 28); g->io.wprot(g->io.c, g->ack != A_OK || !g->got[2]); }
                    break;
                }
                if (g->ack != A_OK) { say(g, "pin 34 (disk change) cannot be read", g->ack, 0, 0); }
                ASK(0, C_DESELECT);
                SLEEP(1000);
            }
            if (g->probe) continue;
            /* ---- a track the Amiga wrote goes first: it waits for its DSKBLK ---- */
            g->wtrack = -1;
            if (g->io.wwant) {
                const uint16_t *w; unsigned n;
                g->wtrack = g->io.wwant(g->io.c, &w, &n, &g->wgen);
                if (g->wtrack >= 0) { g->ww = w; g->wn = n; g->wok = 0; g->idle = ms; g->other = -1; }
            }
            if (g->wtrack >= 0) {
                ASK(0, C_SELECT, (uint8_t)g->unit);
                if (!g->motor) { ASK(0, C_MOTOR, (uint8_t)g->unit, 1); g->motor = 1; }
                if (g->cyl != g->wtrack >> 1) {
                    ASK(0, C_SEEK, (uint8_t)(g->wtrack >> 1));
                    if (g->ack != A_OK) { say(g, "write: seek refused (cylinder, answer)", g->wtrack >> 1, g->ack, 0); ASK(0, C_SEEK, 0); g->cyl = 0; goto written; }
                    g->cyl = g->wtrack >> 1;
                }
                ASK(0, C_HEAD, (uint8_t)(g->wtrack & 1));
                g->head = g->wtrack & 1;
                ASK(1, C_PIN, 28);
                if (g->ack == A_OK && !g->got[2]) {
                    say(g, "write: the disk is write protected (track)", g->wtrack, 0, 0);
                    if (g->io.wprot) g->io.wprot(g->io.c, 1);
                    goto written;
                }
                gw_wstart(g, g->wtrack >> 1 >= 40);
                ASK(0, C_WRITE, 0, 0);                            /* not from the index, not to it: as the Amiga does */
                if (g->ack != A_OK) {
                    say(g, "write: refused (track, answer)", g->wtrack, g->ack, 0);
                    if (g->ack == A_WRPROT && g->io.wprot) g->io.wprot(g->io.c, 1);
                    goto written;
                }
                g->wstat = 1; g->busy = 1; g->sent = ms; g->got[0] = 255;     /* its status byte at the end */
                while (!g->wend) {
                    WAIT(!g->io.tx_room || g->io.tx_room(g->io.c) >= 2u || !g->busy);
                    if (!g->busy) break;                                    /* it answered early: an error */
                    {   uint8_t chunk[64];
                        unsigned r = g->io.tx_room ? g->io.tx_room(g->io.c) : 64u, k;
                        k = gw_wflux(g, chunk, r < 64u ? r : 64u);
                        if (k) { g->io.send(g->io.c, chunk, k); g->sent = ms; } }
                }
                WAIT(!g->busy);
                g->wok = g->got[0] == A_OK;
                if (!g->wok) say(g, "write failed (track, status: 4 overflow, 5 underflow, 6 protected)", g->wtrack, g->got[0], 0);
                if (g->got[0] == A_WRPROT && g->io.wprot) g->io.wprot(g->io.c, 1);
                ASK(0, C_STATUS);
                if (g->ack != A_OK) g->wok = 0;
            written:
                g->writes++;
                if (!g->wok) g->wfails++;
                g->mark = 0;                                          /* what it compares with to see a swap has changed */
                g->io.wdone(g->io.c, g->wgen, g->wok);
                g->wtrack = -1; g->idle = g->seen = ms;
                continue;
            }
            /* ---- a disk: what does the Amiga want? ---- */
            {
                int m = 0, w = g->io.want(g->io.c, &m);
                if (w >= 0) { g->other = -1; g->track = w; }
                else if (g->other >= 0 && g->io.room(g->io.c, g->other)) g->track = g->other;     /* the other side, while the head is there */
                else { g->track = -1; g->other = -1; }
                if (m || g->track >= 0) g->idle = ms;
                if (m && !g->amotor && g->nopin && g->io.wprot) g->tabnow = 1;
                g->amotor = m;
            }
            if (g->tabnow) {                                  /* no pin 34: the Amiga starts its motor - another disk may be in, its tab first */
                g->tabnow = 0;
                ASK(0, C_SELECT, (uint8_t)g->unit);
                ASK(1, C_PIN, 28);
                if (g->ack == A_OK) g->io.wprot(g->io.c, !g->got[2]);
            }
            if (g->track < 0) {
                if (g->motor && ms - g->idle > 2500u) {       /* the Amiga's motor has been off for a while */
                    ASK(0, C_MOTOR, (uint8_t)g->unit, 0);
                    g->motor = 0;
                }
                if (g->nopin) {                               /* still in? Only the index can say, and the motor must run for it */
                    if (ms - g->seen > 3000u) { g->probe = 1; continue; }
                } else if (ms - g->seen > 700u) {             /* still in? */
                    ASK(0, C_SELECT, (uint8_t)g->unit);
                    ASK(1, C_PIN, 34);
                    g->seen = ms;
                    if (g->ack != A_OK || !g->got[2]) { gone(g); SLEEP(700); continue; }
                    if (!g->motor) ASK(0, C_DESELECT);
                }
                SLEEP(2);
                continue;
            }
            /* ---- read it ---- */
            ASK(0, C_SELECT, (uint8_t)g->unit);
            if (!g->motor) { ASK(0, C_MOTOR, (uint8_t)g->unit, 1); g->motor = 1; }     /* it waits until the disk is up to speed */
            if (g->cyl != g->track >> 1) {
                ASK(0, C_SEEK, (uint8_t)(g->track >> 1));
                if (g->ack != A_OK) {                         /* some drives end before cylinder 83 */
                    uint8_t *r = g->io.room(g->io.c, g->track);
                    say(g, "seek refused (cylinder, answer)", g->track >> 1, g->ack, 0);
                    if (r) { memset(r, 0xAA, 12500); g->io.track(g->io.c, g->track, 100000, 0); }
                    ASK(0, C_SEEK, 0);
                    g->cyl = 0;
                    continue;
                }
                g->cyl = g->track >> 1;
            }
            ASK(0, C_HEAD, (uint8_t)(g->track & 1));
            g->head = g->track & 1;
            ASK(1, C_PIN, 34);                                /* changed since? then it is another disk's track */
            g->seen = ms;
            if (g->ack == A_OK && !g->got[2]) { gone(g); SLEEP(700); continue; }
            g->best = -1; g->best_bits = 0;
            for (g->tries = 0; g->tries < 4; g->tries++) {
                g->nbits = g->nidx = g->end = 0; g->nop = 0; g->since = 0; g->phase = 0; g->clock = g->cell;
                {   /* until the second index and 27.5 ms more, for join(); 700 ms at most: no disk, no wait */
                    uint32_t l = g->hz / 1000u * 55u / 2u, m = g->hz / 100u * 70u;
                    ASK(0, C_READ, (uint8_t)m, (uint8_t)(m >> 8), (uint8_t)(m >> 16), (uint8_t)(m >> 24), 2, 0,
                        (uint8_t)l, (uint8_t)(l >> 8), (uint8_t)(l >> 16), (uint8_t)(l >> 24));
                }
                if (g->ack == A_OK) WAIT(!g->stream);
                ASK(0, C_STATUS);
                g->reads++;
                if (g->ack == A_OK && !g->nidx) g->ack = A_NOINDEX;   /* the time ran out without an index: no disk */
                if (g->ack == A_NOINDEX) break;
                if (g->ack == A_OK && g->nidx >= 2) {
                    unsigned n = join(g, g->bits, g->nbits, g->end);
                    if (n) {
                        int seen, ok = gw_sectors(g->bits, n, g->track, &seen);
                        int score = seen ? ok : 99;           /* not AmigaDOS: there is nothing to check */
                        if (score > g->best) {
                            g->best = score; g->best_bits = n;
                            memcpy(g->bits + GW_RAW, g->bits, (n + 7u) / 8u);
                        }
                        if (score >= 11) break;
                    }
                }
                g->retries++;
            }
            if (g->ack == A_NOINDEX) { gone(g); SLEEP(700); continue; }
            {
                uint8_t *r = g->io.room(g->io.c, g->track);
                if (g->best < 0) say(g, "track unreadable (track, answer)", g->track, g->ack, 0);
                else if (g->best < 11) say(g, "track read with errors (track, good sectors)", g->track, g->best, 0);
                if (r) {
                    if (g->best < 0) { memset(r, 0xAA, 12500); g->best_bits = 100000; }
                    else memcpy(r, g->bits + GW_RAW, (g->best_bits + 7u) / 8u);
                    g->io.track(g->io.c, g->track, g->best_bits, g->best >= 11);
                }
                g->mark_track = g->track;                     /* what the next look compares with */
                g->mark = g->best >= 0 ? marks(g->bits + GW_RAW, g->best_bits, g->track, g->marksum) : 0;
                g->other = g->other < 0 ? g->track ^ 1 : -1;
            }
            g->idle = ms;
        }
    }
}
