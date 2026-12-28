/* bm_db.c - Pi4000: a real floppy drive on a DrawBridge. See bm_db.h.
 *
 * The commands used, all ASCII, each answered with '1' (done) or '0':
 *   '?'        version: "1V1.9" (',' instead of '.': the build that reads pin 34)
 *   '@'        since 1.9: '1', flags, 0, build
 *   '.'        to cylinder 0                  '#' nn  to cylinder nn (two digits)
 *   '[' ']'    upper (1) / lower (0) side     '+' '-' motor on (waits 750 ms) / off
 *   '^'        is a disk in: '1' or '#', then write protection ('1' or '#')
 *   '<' 1      a track from the index: '1', then bytes of four 2-bit codes
 *              (1: 01, 2: 001, 3: 0001), 0 at the end, 111104 bits in all
 *   'x'        nothing: ends a stream, and is ignored otherwise
 * SPDX-License-Identifier: MIT */
#include "bm_db.h"
#include <string.h>
#define DB_BITS (DB_RAW * 8u - 64u)
/* ---- the bytes of a track to bits -------------------------------------- */
static void db_bit(struct db *g, int v)
{
    if (g->nbits >= DB_BITS) return;
    uint8_t *p = &g->bits[g->nbits >> 3], m = (uint8_t)(0x80u >> (g->nbits & 7u));
    if (v) *p |= m; else *p &= (uint8_t)~m;
    g->nbits++;
}
static void db_code(struct db *g, uint8_t b)
{
    for (int i = 6; i >= 0; i -= 2) {
        int c = b >> i & 3;
        if (!c) { for (int k = 0; k < 4; k++) db_bit(g, 0); continue; }      /* not sent by the firmware, but counted as FloppyBridge does */
        for (int k = 0; k < c; k++) db_bit(g, 0);
        db_bit(g, 1);
    }
}
/* ---- one turn ------------------------------------------------------------
   The bits begin at the index and go on for about 1.11 turns, but where the
   second index came is not said. The turn is as long as the distance at which
   the bits after the start come again. Where several distances fit (a gap or
   an empty sector looks the same every two bits), they differ only inside
   that even pattern, and the one nearest to 100000 bits (300 rpm) is taken.
   The turn is then moved to the front, from a little after the index, so
   that its seam lies where both turns were seen to agree. */
static uint32_t g32(const uint8_t *b, unsigned i)
{
    const uint8_t *p = b + (i >> 3);
    uint64_t v = (uint64_t)p[0] << 32 | (uint64_t)p[1] << 24 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 8 | p[4];
    return (uint32_t)(v >> (8u - (i & 7u)));
}
/* An AmigaDOS sector header seen in both turns gives the length to the bit;
   the comparison below is for the rest, and for tracks of other kinds. */
static unsigned by_headers(const uint8_t *b, unsigned n)
{
    enum { MAXH = 32 };
    unsigned pos[MAXH]; uint32_t inf[MAXH]; int nh = 0;
    uint32_t v = 0;
    for (unsigned i = 0; i + 1 + 12 * 32 < n && nh < MAXH; i++) {
        v = v << 1 | (uint32_t)(b[i >> 3] >> (7u - (i & 7u)) & 1u);
        if (v != 0x44894489u) continue;
        unsigned p = i + 1;
        uint32_t info = (g32(b, p) & 0x55555555u) << 1 | (g32(b, p + 32) & 0x55555555u), sum = 0;
        if (info >> 24 != 255) continue;
        for (int k = 0; k < 10; k++) sum ^= g32(b, p + 32u * (unsigned)k);
        if ((sum & 0x55555555u) != ((g32(b, p + 320) & 0x55555555u) << 1 | (g32(b, p + 352) & 0x55555555u))) continue;
        pos[nh] = p; inf[nh++] = info;
    }
    for (int i = 0; i < nh; i++)
        for (int j = i + 1; j < nh; j++)
            if (inf[i] == inf[j] && pos[j] - pos[i] >= 96000u && pos[j] - pos[i] <= 104000u) return pos[j] - pos[i];
    return 0;
}
unsigned db_turn(const uint8_t *b, unsigned n)
{
    enum { FROM = 256, LO = 96000, HI = 104000, MID = 100000 };
    if (n < FROM + LO + 1024) return 0;
    unsigned h = by_headers(b, n);
    if (h) return h;
    unsigned room = n > FROM + HI + 1024u ? n - FROM - HI : n - FROM - LO;   /* the same length for every distance */
    unsigned words = (room > 7600u ? 7600u : room) / 32u, best = ~0u, len = 0;
    uint32_t first = g32(b, FROM);
    for (unsigned l = LO; l <= HI && FROM + l + words * 32u <= n; l++) {
        if (g32(b, FROM + l) != first) continue;
        unsigned bad = 0;
        for (unsigned k = 1; k < words && bad <= best; k++) bad += (unsigned)__builtin_popcount(g32(b, FROM + 32u * k) ^ g32(b, FROM + l + 32u * k));
        int d = (int)l - MID, dl = (int)len - MID;
        if (bad < best || (bad == best && (d < 0 ? -d : d) < (dl < 0 ? -dl : dl))) { best = bad; len = l; }
    }
    if (!len || best * 10u > words * 32u) return 0;          /* nothing alike: unformatted, or weak bits */
    return len;
}
static unsigned db_join(uint8_t *b, unsigned n)
{
    unsigned len = db_turn(b, n);
    if (!len) return n > 100000u ? 100000u : n;               /* as it is: the Amiga looks for its syncs anyway */
    for (unsigned i = 0; i < (len + 7u) / 8u; i++) b[i] = b[i + 256u / 8u];
    return len;
}
/* ---- commands ------------------------------------------------------------ */
static void db_say(struct db *g, const char *t, int a, int b, int d) { if (g->io.log) g->io.log(t, a, b, d); }
static void db_cmd(struct db *g, uint32_t ms, const uint8_t *p, unsigned n, unsigned need)
{
    g->cmd = p[0]; g->need = need; g->have = 0; g->got[0] = 0;
    g->busy = 1; g->sent = ms;
    g->io.send(g->io.c, p, n);
}
void db_rx(struct db *g, const uint8_t *b, unsigned n, uint32_t ms)
{
    for (; n; n--) {
        uint8_t c = *b++;
        if (g->stream) {
            g->sent = ms;
            if (c) db_code(g, c); else g->stream = 0;
            continue;
        }
        if (g->sync) {                                        /* "1V1.9" somewhere in what comes */
            memmove(g->win, g->win + 1, 4); g->win[4] = c;
            if (g->win[0] == '1' && g->win[1] == 'V' && g->win[2] >= '1' && g->win[2] <= '9' &&
                (g->win[3] == '.' || g->win[3] == ',') && g->win[4] >= '0' && g->win[4] <= '9') {
                g->major = g->win[2] - '0'; g->minor = g->win[4] - '0'; g->adv = g->win[3] == ',';
                g->sync = g->busy = 0;
            }
            continue;
        }
        if (!g->busy) continue;                               /* nobody asked */
        g->got[g->have++] = c;
        if (g->have == 1 && c != '1') g->need = 1;            /* a refusal has nothing more to say */
        if (g->have >= g->need) {
            g->busy = 0;
            if (g->cmd == '<' && g->got[0] == '1') g->stream = 1;
        }
    }
}
/* ---- the order of things: a sequence that can wait anywhere ------------- */
#define DWAIT(cond)     do { g->line = __LINE__; __attribute__((fallthrough)); case __LINE__: if (!(cond)) return; } while (0)
#define DASK(need, ...) do { const uint8_t q_[] = { __VA_ARGS__ }; db_cmd(g, ms, q_, sizeof q_, need); DWAIT(!g->busy); } while (0)
#define DSLEEP(n)       do { g->t0 = ms; DWAIT(ms - g->t0 >= (n)); } while (0)
#define YES             (g->have >= 1 && g->got[0] == '1')
#define DISK_IN         (g->have >= 2 && g->got[0] == '1')
static void db_gone(struct db *g)
{
    if (g->state == GW_DISK) { g->io.media(g->io.c, 0); db_say(g, "disk out", 0, 0, 0); }
    g->state = GW_NO_DISK;
}
static void db_lost(struct db *g) { if (g->had) { g->had = 0; g->io.media(g->io.c, 0); db_say(g, "disk out, or another one", 0, 0, 0); } }
void db_init(struct db *g, const struct gw_io *io, uint8_t *bits)
{
    memset(g, 0, sizeof *g);
    g->io = *io; g->bits = bits;
    g->state = GW_STARTING;
}
void db_run(struct db *g, uint32_t ms)
{
    if (g->dead || ((g->busy || g->stream) && !g->sync && ms - g->sent > 10000u)) {    /* an answer that never came: a track read without a disk waits for ever */
        db_say(g, "no answer, starting again (command, dead)", g->cmd, g->dead, 0);
        if (g->state == GW_DISK) g->had = 1;
        g->state = GW_STARTING;
        g->busy = g->stream = g->sync = g->dead = 0;
        if (g->io.reset) g->io.reset(g->io.c);
        g->t0 = ms; g->line = -1;
    }
    switch (g->line) {
    case -1:
        if (ms - g->t0 < 100u) return;
        /* fall through */
    case 0:
        DSLEEP(2000);                                         /* opening the port starts the Arduino again: its boot loader comes first */
        for (g->kicks = 0;; g->kicks++) {
            {   static const uint8_t q[2] = { 'x', '?' };
                memset(g->win, 0, sizeof g->win);
                db_cmd(g, ms, q, 2, 0); g->sync = 1; }
            DWAIT(!g->sync || ms - g->sent > 500u);
            if (!g->sync) break;
            g->sync = g->busy = 0;
            if (g->kicks == 16) {                             /* 8 s without "1V": once more from the start */
                db_say(g, "no answer to '?'", 0, 0, 0);
                if (g->io.reset) g->io.reset(g->io.c);
                g->kicks = 0;
                DSLEEP(2000);
            }
        }
        db_say(g, "firmware (major, minor, pin 34)", g->major, g->minor, g->adv);
        DSLEEP(5);
        if (g->major < 1 || (g->major == 1 && g->minor < 8)) {
            db_lost(g);
            g->state = GW_OLD_FIRMWARE;                       /* '^' came with 1.8 */
            DWAIT(0);
        }
        g->flags = 0;
        if (g->major > 1 || g->minor >= 9) {
            DASK(4, '@');
            if (YES) g->flags = g->got[1];
        }
    look_for_drive:
        DASK(1, '.');                                         /* to cylinder 0: no drive, no track 0 */
        if (!YES) {
            db_lost(g);
            if (g->state != GW_NO_DRIVE) db_say(g, "no drive answers", 0, 0, 0);
            g->state = GW_NO_DRIVE;
            DSLEEP(5000);
            goto look_for_drive;
        }
        db_say(g, "drive found (flags)", g->flags, 0, 0);
        g->cyl = 0; g->motor = 0; g->other = -1; g->seen = g->idle = ms;
        if (g->had) {
            DASK(2, '^');
            if (!DISK_IN) db_lost(g);
        }
        g->state = g->had ? GW_DISK : GW_NO_DISK; g->had = 0;
        for (;;) {
            /* ---- no disk: the firmware looks, with pin 34 or by the pulses ---- */
            while (g->state == GW_NO_DISK) {
                g->other = -1;
                if (g->motor) { DASK(1, '-'); g->motor = 0; }
                DASK(2, '^');
                if (DISK_IN) {
                    g->state = GW_DISK; g->idle = g->seen = ms;
                    db_say(g, "disk in", 0, 0, 0);
                    g->io.media(g->io.c, 1);
                    break;
                }
                DSLEEP(g->adv ? 700u : 2000u);
            }
            /* ---- a disk: what does the Amiga want? ---- */
            {
                int m = 0, w = g->io.want(g->io.c, &m);
                if (w >= 0) { g->other = -1; g->track = w; }
                else if (g->other >= 0 && g->io.room(g->io.c, g->other)) g->track = g->other;     /* the other side, while the head is there */
                else { g->track = -1; g->other = -1; }
                if (m || g->track >= 0) g->idle = ms;
            }
            if (g->track < 0) {
                if (g->motor && ms - g->idle > 2500u) {       /* the Amiga's motor has been off for a while */
                    DASK(1, '-');
                    g->motor = 0;
                }
                if (ms - g->seen > (g->adv ? 700u : 3000u)) { /* still in? Without pin 34 the firmware spins the disk for it */
                    DASK(2, '^');
                    g->seen = ms;
                    if (!DISK_IN) { db_gone(g); continue; }
                }
                DSLEEP(2);
                continue;
            }
            /* ---- read it ---- */
            if (!g->motor) { DASK(1, '+'); g->motor = 1; }    /* it waits until the disk is up to speed */
            if (g->cyl != g->track >> 1) {
                DASK(1, '#', (uint8_t)('0' + (g->track >> 1) / 10), (uint8_t)('0' + (g->track >> 1) % 10));
                if (!YES) {                                   /* some drives end before cylinder 83 */
                    uint8_t *r = g->io.room(g->io.c, g->track);
                    db_say(g, "seek refused (cylinder, answer)", g->track >> 1, g->got[0], 0);
                    if (r) { memset(r, 0xAA, 12500); g->io.track(g->io.c, g->track, 100000, 0); }
                    DASK(1, '.');
                    g->cyl = 0;
                    continue;
                }
                g->cyl = g->track >> 1;
            }
            DASK(1, (uint8_t)(g->track & 1 ? '[' : ']'));
            DASK(2, '^');                                     /* a track read without a disk would never end */
            g->seen = ms;
            if (!DISK_IN) { db_gone(g); continue; }
            g->best = -1; g->best_bits = 0;
            for (g->tries = 0; g->tries < 4; g->tries++) {
                g->nbits = 0;
                DASK(1, '<', 1);
                if (YES) DWAIT(!g->stream);
                g->reads++;
                if (!YES) break;
                {
                    unsigned n = db_join(g->bits, g->nbits);
                    int seen, ok = n >= 9000u ? gw_sectors(g->bits, n, g->track, &seen) : (seen = 0, -1);
                    int score = ok < 0 ? -1 : seen ? ok : 99;  /* not AmigaDOS: there is nothing to check */
                    if (score > g->best) {
                        g->best = score; g->best_bits = n;
                        memcpy(g->bits + GW_RAW, g->bits, (n + 7u) / 8u);
                    }
                    if (score >= 11) break;
                }
                g->retries++;
            }
            {
                uint8_t *r = g->io.room(g->io.c, g->track);
                if (g->best < 0) db_say(g, "track unreadable (track, answer)", g->track, g->got[0], 0);
                else if (g->best < 11) db_say(g, "track read with errors (track, good sectors)", g->track, g->best, 0);
                if (r) {
                    if (g->best < 0) { memset(r, 0xAA, 12500); g->best_bits = 100000; }
                    else memcpy(r, g->bits + GW_RAW, (g->best_bits + 7u) / 8u);
                    g->io.track(g->io.c, g->track, g->best_bits, g->best >= 11);
                }
                g->other = g->other < 0 ? g->track ^ 1 : -1;
            }
            g->idle = ms;
        }
    }
}
