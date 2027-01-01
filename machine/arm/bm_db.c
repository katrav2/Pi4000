/* bm_db.c - Pi4000: a real floppy drive on a DrawBridge. See bm_db.h.
 *
 * The commands used, all ASCII, each answered with '1' (done) or '0':
 *   '?'        version: "1V1.9" (',' instead of '.': the build that reads pin 34)
 *   '@'        since 1.9: '1', flags, 0, build
 *   '.'        to cylinder 0                  '#' nn  to cylinder nn (two digits)
 *   '[' ']'    upper (1) / lower (0) side     '+' '-' motor on (waits 750 ms) / off
 *   '^'        is a disk in: '1' or '#', then write protection ('1' or '#')
 *   'F'        since 1.9 (flag bit 0): a stream until a byte comes: '1', 0xC3,
 *              then pairs: four 2-bit codes (1: 01, 2: 001, 3: 0001, 0: 000 -
 *              no pulse for 8 us), and the index (bit 7) with a speed that is
 *              not used here. It never waits for a pulse: with no disk in, it
 *              sends 0 codes and no index. FloppyBridge takes it too.
 *   '{'        the same for older firmware: one byte, the index (bit 7) and
 *              two codes (bits 6-5, 4-3). A DrawBridge Plus never begins it.
 *   'x'        ends a stream: "XYZx1" follows; ignored otherwise
 *   '}'        since 1.8, the motor on: write a track. 'Y' (or 'N': write
 *              protected), then the length (2 bytes) and whether to wait for
 *              the index (no); '!', then the bytes (db_precomp), and at the
 *              end '1', or 'X' (they came too late), 'Y' (framing), 'Z'
 *              (overrun). The firmware holds the bytes back with CTS.
 * As FloppyBridge (WinUAE) does, a disk that went is noticed by a stream
 * without index, and only then asked for with '^'.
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
static void db_seq(struct db *g, int c)
{
    if (!c) { for (int k = 0; k < 3; k++) db_bit(g, 0); return; }          /* 000, as FloppyBridge counts it */
    for (int k = 0; k < c; k++) db_bit(g, 0);
    db_bit(g, 1);
}
static void db_stream(struct db *g, uint8_t c)            /* one byte of the stream */
{
    uint8_t codes = c;
    int n = 2, shift = 5;
    if (g->hp) {                                              /* 'F': 0xC3, then codes and index by turns */
        if (g->sbyte++ == 0) return;
        if (!(g->sbyte & 1)) { g->codes = c; return; }      /* 2, 4 ...: the codes; 3, 5 ...: their index and speed */
        codes = g->codes; n = 4; shift = 6;
    }
    if (c & 0x80) {
        if (!g->nidx) g->nbits = 0;                           /* the turn begins at the first index */
        if (g->nidx < 2) g->idx[g->nidx] = g->nbits;
        g->nidx++;
    }
    if (!g->nidx) return;
    for (int i = 0; i < n; i++) db_seq(g, codes >> (shift - 2 * i) & 3);
    if ((g->nidx >= 2 && g->nbits >= g->idx[1] + 10000u) || g->nbits >= DB_BITS - 16u) g->enough = 1;
}
/* ---- one turn ------------------------------------------------------------
   The bits begin at an index and go on past the next one. The turn is as
   long as the distance at which the bits after the start come again. Where
   several distances fit (a gap or an empty sector looks the same every two
   bits), they differ only inside that even pattern, and the one nearest to
   where the index came is taken. The turn is then moved to the front, from a
   little after the index, so that its seam lies where both turns were seen
   to agree. */
static uint32_t g32(const uint8_t *b, unsigned i)
{
    const uint8_t *p = b + (i >> 3);
    uint64_t v = (uint64_t)p[0] << 32 | (uint64_t)p[1] << 24 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 8 | p[4];
    return (uint32_t)(v >> (8u - (i & 7u)));
}
/* An AmigaDOS sector header seen in both turns gives the length to the bit;
   the comparison below is for the rest, and for tracks of other kinds. */
static unsigned by_headers(const uint8_t *b, unsigned n, unsigned lo, unsigned hi)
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
            if (inf[i] == inf[j] && pos[j] - pos[i] >= lo && pos[j] - pos[i] <= hi) return pos[j] - pos[i];
    return 0;
}
/* counted by hand: the compiler's own way needs a library or the FPU */
static unsigned ones(uint32_t v)
{
    v -= v >> 1 & 0x55555555u;
    v = (v & 0x33333333u) + (v >> 2 & 0x33333333u);
    return ((v + (v >> 4)) & 0x0f0f0f0fu) * 0x01010101u >> 24;
}
#define FROM 256u
static unsigned turn_in(const uint8_t *b, unsigned n, unsigned lo, unsigned hi, unsigned mid)
{
    if (n < FROM + lo + 1024u) return 0;
    unsigned h = by_headers(b, n, lo, hi);
    if (h) return h;
    unsigned room = n > FROM + hi + 1024u ? n - FROM - hi : n - FROM - lo;   /* the same length for every distance */
    unsigned words = (room > 7600u ? 7600u : room) / 32u, best = ~0u, len = 0;
    uint32_t first = g32(b, FROM);
    for (unsigned l = lo; l <= hi && FROM + l + words * 32u <= n; l++) {
        if (g32(b, FROM + l) != first) continue;
        unsigned bad = 0;
        for (unsigned k = 1; k < words && bad <= best; k++) bad += ones(g32(b, FROM + 32u * k) ^ g32(b, FROM + l + 32u * k));
        int d = (int)l - (int)mid, dl = (int)len - (int)mid;
        if (bad < best || (bad == best && (d < 0 ? -d : d) < (dl < 0 ? -dl : dl))) { best = bad; len = l; }
    }
    if (!len || best * 10u > words * 32u) return 0;          /* nothing alike: unformatted, or weak bits */
    return len;
}
unsigned db_turn(const uint8_t *b, unsigned n) { return turn_in(b, n, 96000u, 104000u, 100000u); }
/* The stream says where the index came, to within the two codes of a byte
   (up to 8 bits): the comparison around it finds the turn to the bit, so
   that a sector across the index stays whole. */
static unsigned db_join(uint8_t *b, unsigned n, unsigned idx)
{
    unsigned len = idx > 64u ? turn_in(b, n, idx - 64u, idx + 64u, idx) : 0;
    if (!len) return idx;                                     /* unformatted or weak: from index to index, as it is */
    for (unsigned i = 0; i < (len + 7u) / 8u; i++) b[i] = b[i + FROM / 8u];
    return len;
}
/* ---- a track to write, coded for '}' --------------------------------------
   Two pulses a byte, the first in the low nibble. A nibble: bits 0-1 the time
   to the pulse (0: 4 us, 1: 6, 2: 8, 3: 10), bit 2 the pulse a little early,
   bit 3 a little late (precompensation: two pulses close together push each
   other apart on the disk, so they are written further apart). The bits are
   looked at three late, through a window of the last seven, and each nibble
   carries the time counted for the pulse before: the same steps as
   FloppyBridge's writeCurrentTrackPrecomp(), which this firmware is made for,
   so that what lands on the disk is the same. Each nibble running one pulse
   behind, the last bits would not be written: as FloppyBridge does, 8 bytes
   of gap (0xAA) follow the Amiga's words - trackdisk's last sector ends right
   at the end of them. Past those the bits go on as 1010... */
#define DB_FILL 8u
struct db_rd { const uint16_t *w; unsigned n, nbytes, pos; int bit; uint8_t fill0; };
static int db_rbit(struct db_rd *r)
{
    int v;
    if (r->pos >= r->nbytes) v = -1;
    else if (r->pos >= r->n) v = (r->pos == r->n ? r->fill0 : 0xAA) >> r->bit & 1;
    else v = (r->pos & 1 ? r->w[r->pos >> 1] : r->w[r->pos >> 1] >> 8) >> r->bit & 1;
    if (--r->bit < 0) { r->bit = 7; r->pos++; }
    return v >= 0 ? v : (r->bit & 1 ? 0 : 1);
}
unsigned db_precomp(uint8_t *out, unsigned room, const uint16_t *words, unsigned n, int precomp)
{
    struct db_rd r = { words, 2u * n, 2u * n + DB_FILL, 0, 7, (uint8_t)(n && (words[n - 1] & 1) ? 0x2A : 0xAA) };   /* no 11 at the seam */
    unsigned o = 0;
    int last = 2;
    uint8_t seq = 0xAA;
    while (r.pos < r.nbytes) {
        if (o >= room) return 0;
        uint8_t byte = 0;
        for (int i = 0; i < 2; i++) {
            int count = 0;
            do { seq = (uint8_t)(((seq << 1) & 0x7F) | db_rbit(&r)); count++; }
            while (!(seq & 0x08) && r.pos < r.nbytes + 8u);
            if (count < 2) count = 2;                 /* 11: not MFM */
            if (count > 5) count = 5;                 /* the longest it writes: 00001 */
            int pc = 0;
            if (precomp) pc = (seq & 0x3E) == 0x28 ? 0x04 : (seq & 0x3E) == 0x0A ? 0x08 : 0;
            byte |= (uint8_t)(((last - 2) | pc) << (i * 4));
            last = count;
        }
        out[o++] = byte;
    }
    return o;
}
/* ---- commands ------------------------------------------------------------ */
static void db_say(struct db *g, const char *t, int a, int b, int d) { if (g->io.log) g->io.log(t, a, b, d); }
/* no disk in: a track the Amiga wrote waits for the next one, 5 s at most */
static void db_nodisk(struct db *g, uint32_t ms)
{
    const uint16_t *w; unsigned n, gen;
    if (!g->io.wwant || g->io.wwant(g->io.c, &w, &n, &gen) < 0) { g->wnodisk = 0; return; }
    if (!g->wnodisk) { g->wnodisk = ms | 1u; return; }
    if (ms - g->wnodisk < 5000u) return;
    db_say(g, "write: no disk for it (track)", g->io.wwant(g->io.c, &w, &n, &gen), 0, 0);
    g->writes++; g->wfails++; g->wnodisk = 0;
    g->io.wdone(g->io.c, gen, 0);
}
/* after a '^' that found a disk: its write-protect tab, for the Amiga */
static void db_tab(struct db *g) { if (g->io.wprot && g->have >= 2 && g->got[0] == '1') g->io.wprot(g->io.c, g->got[1] == '1'); }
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
            if (!g->ending) { db_stream(g, c); continue; }
            memmove(g->win, g->win + 1, 4); g->win[4] = c;    /* after 'x': the rest of the stream, then "XYZx1" */
            if (g->win[0] == 'X' && g->win[1] == 'Y' && g->win[2] == 'Z' && g->win[4] == '1') g->stream = g->ending = 0;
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
            if ((g->cmd == '{' || g->cmd == 'F') && g->got[0] == '1') { g->stream = 1; g->sbyte = 0; }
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
    if (g->state != GW_DISK) db_nodisk(g, ms); else g->wnodisk = 0;
    if (g->dead || ((g->busy || g->stream) && !g->sync && ms - g->sent > (g->ending ? 1500u : 10000u))) {     /* an answer that never came */
        db_say(g, "no answer, starting again (command, dead)", g->cmd, g->dead, 0);
        if (g->state == GW_DISK) g->had = 1;
        g->state = GW_STARTING;
        g->busy = g->stream = g->sync = g->dead = g->ending = 0;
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
            if (g->kicks == 6) {                              /* 3 s without "1V": once more from the start */
                db_say(g, "no answer to '?'", 0, 0, 0);
                if (g->io.reset) g->io.reset(g->io.c);
                g->kicks = 0;
                DSLEEP(2000);
            }
        }
        db_say(g, "firmware (major, minor, pin 34)", g->major, g->minor, g->adv);
        if (g->io.nochange) g->io.nochange(g->io.c, !g->adv);      /* without pin 34 a swap is seen late */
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
        g->hp = g->flags & 1;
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
            if (!DISK_IN) db_lost(g); else db_tab(g);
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
                    db_tab(g);
                    break;
                }
                DSLEEP(g->adv ? 700u : 2000u);
            }
            /* ---- a track the Amiga wrote goes first: it waits for its DSKBLK ---- */
            g->wtrack = -1;
            if (g->io.wwant) {
                const uint16_t *w; unsigned n;
                g->wtrack = g->io.wwant(g->io.c, &w, &n, &g->wgen);
                if (g->wtrack >= 0) {
                    g->wlen = db_precomp(g->bits, 2u * GW_RAW, w, n, g->wtrack >> 1 >= 40);    /* its words are not needed after this */
                    g->wok = 0; g->idle = ms; g->other = -1;
                    if (!g->wlen || g->wlen > 0xffffu) db_say(g, "write: track too long (track, words)", g->wtrack, (int)n, 0);
                }
            }
            if (g->wtrack >= 0) {
                if (!g->wlen || g->wlen > 0xffffu) goto written;
                if (!g->motor) { DASK(1, '+'); g->motor = 1; }
                if (g->cyl != g->wtrack >> 1) {
                    DASK(1, '#', (uint8_t)('0' + (g->wtrack >> 1) / 10), (uint8_t)('0' + (g->wtrack >> 1) % 10));
                    if (!YES) { db_say(g, "write: seek refused (cylinder)", g->wtrack >> 1, 0, 0); DASK(1, '.'); g->cyl = 0; goto written; }
                    g->cyl = g->wtrack >> 1;
                }
                DASK(1, (uint8_t)(g->wtrack & 1 ? '[' : ']'));
                DASK(2, '}');
                if (!YES || g->have < 2 || g->got[1] != 'Y') {
                    if (YES && g->have >= 2 && g->got[1] == 'N') {
                        db_say(g, "write: the disk is write protected (track)", g->wtrack, 0, 0);
                        if (g->io.wprot) g->io.wprot(g->io.c, 1);
                    } else db_say(g, "write: refused (track, answer)", g->wtrack, g->got[0], g->have >= 2 ? g->got[1] : 0);
                    goto written;
                }
                DASK(1, (uint8_t)(g->wlen >> 8), (uint8_t)g->wlen, 0);          /* not from the index: as the Amiga does */
                if (g->have < 1 || g->got[0] != '!') { db_say(g, "write: no go (track, answer)", g->wtrack, g->got[0], 0); goto written; }
                g->cmd = '}'; g->need = 1; g->have = 0; g->got[0] = 0; g->busy = 1; g->sent = ms;     /* its answer at the end */
                for (g->wpos = 0; g->wpos < g->wlen;) {
                    DWAIT(!g->io.tx_room || g->io.tx_room(g->io.c) > 0 || !g->busy);
                    if (!g->busy) break;                                      /* it answered early: an error */
                    {   unsigned k = g->wlen - g->wpos, r = g->io.tx_room ? g->io.tx_room(g->io.c) : 64u;
                        if (k > r) k = r;
                        if (k > 64u) k = 64u;
                        g->io.send(g->io.c, g->bits + g->wpos, k);
                        g->wpos += k; g->sent = ms; }
                }
                DWAIT(!g->busy);
                g->wok = g->got[0] == '1';
                if (!g->wok) db_say(g, "write failed (track, answer: X too late, Y framing, Z overrun)", g->wtrack, g->got[0], 0);
            written:
                g->writes++;
                if (!g->wok) g->wfails++;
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
                if (m && !g->amotor && !g->adv && g->io.wprot) g->tabnow = 1;
                g->amotor = m;
            }
            if (g->tabnow) {                                  /* no pin 34: the Amiga starts its motor - another disk may be in, its tab first */
                g->tabnow = 0;
                DASK(1, '$');                                 /* '1' write protected, '#' not */
                if (g->have >= 1 && (g->got[0] == '1' || g->got[0] == '#')) g->io.wprot(g->io.c, g->got[0] == '1');
            }
            if (g->track < 0) {
                if (g->motor && ms - g->idle > 2500u) {       /* the Amiga's motor has been off for a while */
                    DASK(1, '-');
                    g->motor = 0;
                }
                if (ms - g->seen > (g->adv ? 500u : 3000u)) { /* still in? Without pin 34 the firmware spins the disk for it */
                    DASK(2, '^');
                    g->seen = ms;
                    if (!DISK_IN) {                           /* asked again at once: a single '#' has been seen with a disk in */
                        DSLEEP(100);
                        DASK(2, '^');
                        if (!DISK_IN) { db_gone(g); continue; }
                    }
                    db_tab(g);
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
            g->best = -1; g->best_bits = 0; g->noidx = 0;
            for (g->tries = 0; g->tries < 4; g->tries++) {
                g->nbits = 0; g->nidx = 0; g->enough = 0;
                DASK(1, (uint8_t)(g->hp ? 'F' : '{'));
                if (!YES) break;
                g->t1 = ms;
                DWAIT(g->enough || ms - g->t1 > 1200u);       /* two turns and a bit; none at all without an index */
                {   static const uint8_t x = 'x';
                    memset(g->win, 0, sizeof g->win);
                    g->ending = 1; g->sent = ms;
                    g->io.send(g->io.c, &x, 1); }
                DWAIT(!g->stream);
                g->reads++;
                if (g->nidx < 2) { g->noidx = 1; break; }
                {
                    unsigned n = db_join(g->bits, g->nbits, g->idx[1]);
                    int seen, ok = n >= 9000u ? gw_sectors(g->bits, n, g->track, &seen) : (seen = 0, -1);
                    int score = ok < 0 ? -1 : seen ? ok : 99;  /* not AmigaDOS: there is nothing to check */
                    if (n > GW_STRIDE * 8u) score = -1;           /* a drive far too slow, or an index missed: no room for it */
                    if (score > g->best) {
                        g->best = score; g->best_bits = n;
                        memcpy(g->bits + GW_RAW, g->bits, (n + 7u) / 8u);
                    }
                    if (score >= 11) break;
                }
                g->retries++;
            }
            g->seen = ms;
            if (g->noidx) {                                   /* no index: is the disk still in? */
                DASK(2, '^');
                if (!DISK_IN) { db_say(g, "no index, no disk (track)", g->track, 0, 0); db_gone(g); continue; }
                db_tab(g);
                db_say(g, "no index (track)", g->track, 0, 0);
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
