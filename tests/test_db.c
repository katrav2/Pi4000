/* Pi4000: a real floppy drive on a DrawBridge (machine/arm/bm_db.c) and the
 * way its tracks take through disk.c - against a made-up Arduino with its
 * firmware's commands: tracks begin anywhere and are as long as the drive's
 * speed makes them, so that sectors lie across the index; the stream comes in
 * real time, its index only to within a group of codes; '^' may say "no
 * disk" once with a disk in. Writing: '}' takes the coded track, and the made-up
 * firmware turns its pulses back into bits as the real one puts them on the
 * disk; that track is then what the disk gives. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../machine/core/src/internal.h"
#include "../machine/arm/bm_gw.c"
#include "../machine/arm/bm_db.c"
#undef CHECK
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
/* ---- the drive and the Arduino ---- */
static uint8_t adfA[901120], adfB[901120], *disk_in;
static int d_there = 1, d_adv, d_minor = 9, d_on, d_cyl = -1, d_head, bad_track = -1, bad_reads, turn_add, liar, streams;
static uint32_t ms, booting, resets, seeks, reads_;
static uint8_t q[1 << 20]; static unsigned qn, qp;
static void put(int b) { if (qp == qn) qp = qn = 0; CHECK(qn < sizeof q); q[qn++] = (uint8_t)b; }
static uint8_t tb[15000]; static unsigned tn;
static void tbit(int v) { if (v) tb[tn >> 3] |= 0x80 >> (tn & 7); tn++; }
static int lastb;
static void tlong(uint32_t v) { for (int i = 30; i >= 0; i -= 2) { int b = v >> i & 1; tbit(!b && !lastb); tbit(b); lastb = b; } }
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
/* what '}' put on the disk: the bits of a track, as the pulses fell */
static uint8_t wr_bits[168][15000]; static unsigned wr_n[168];
static int d_wp, w_answer = '1', w_count, w_bytes_max;
static void make_track(int t)                /* as trackdisk writes it, begun anywhere */
{
    memset(tb, 0, sizeof tb); tn = 0; lastb = 0;
    if (wr_n[t]) { memcpy(tb, wr_bits[t], sizeof tb); tn = wr_n[t]; return; }
    const uint8_t *s = disk_in + t * 5632;
    for (int n = 0; n < 11; n++, s += 512) {
        tlong(0); for (int k = 31; k >= 0; k--) tbit(0x44894489u >> k & 1);
        lastb = 1;
        uint32_t info = 0xff000000u | t << 16 | n << 8 | (11 - n), c = (info >> 1 ^ info) & 0x55555555u;
        tlong(info >> 1); tlong(info); for (int i = 0; i < 8; i++) tlong(0);
        tlong(c >> 1); tlong(c);
        c = 0; for (int i = 0; i < 512; i += 4) c ^= be(s + i) >> 1 ^ be(s + i);
        c &= 0x55555555u; tlong(c >> 1); tlong(c);
        for (int i = 0; i < 512; i += 4) tlong(be(s + i) >> 1);
        for (int i = 0; i < 512; i += 4) tlong(be(s + i));
    }
    while (tn < 100000u + (unsigned)turn_add - (unsigned)(t * 37 % 900)) tbit(tn & 1);
}
/* the stream: 'F' (pairs, four codes) or '{' (two codes a byte), 2 us a cell */
static int st_on, st_hp, st_track = -1, st_spoil, st_codes[4], st_n, st_idx;
static unsigned st_pos, st_zeros;
static void st_code(int c)
{
    st_codes[st_n++] = c;
    if (st_n < (st_hp ? 4 : 2)) return;
    if (st_hp) { put(st_codes[0] << 6 | st_codes[1] << 4 | st_codes[2] << 2 | st_codes[3]); put((st_idx ? 0x80 : 0) | 0x20); }
    else put((st_idx ? 0x80 : 0) | st_codes[0] << 5 | st_codes[1] << 3 | 4);
    st_n = 0; st_idx = 0;
}
static void st_tick(void)                    /* one ms of the disk turning: 500 cells */
{
    if (!st_on) return;
    int t = d_cyl * 2 + d_head;
    if (!disk_in) { for (int i = 0; i < 125; i++) st_code(0); return; }       /* no pulses: 000 codes, no index */
    if (t != st_track) { make_track(t); st_track = t; st_pos = (unsigned)(t * 7919) % tn; st_zeros = 0; }
    for (int k = 0; k < 500; k++) {
        unsigned b = st_pos;
        int one = tb[b >> 3] >> (7 - (b & 7)) & 1;
        if (st_spoil && b > 30000 && b < 30040) one = b % 3 == 0;
        if (++st_pos >= tn) { st_pos = 0; st_idx = 1; }
        if (!one) { if (++st_zeros == 4) { st_code(0); st_zeros = 1; } continue; }
        st_code(st_zeros < 1 ? 1 : (int)st_zeros); st_zeros = 0;
    }
}
static int wait_ = 0, digits[2], nd;
static unsigned w_len, w_got, w_par; static uint8_t w_par_b[3];
static unsigned w_bit; static int w_t;
static void w_put(int v) { if (w_bit < sizeof wr_bits[0] * 8u) { if (v) wr_bits[w_t][w_bit >> 3] |= (uint8_t)(0x80 >> (w_bit & 7)); w_bit++; } }
static void w_pulse(int code) { for (int k = 0; k < (code & 3) + 1; k++) w_put(0); w_put(1); }   /* 4 us: 01, 6 us: 001 ... */
static void fw_byte(int c)
{
    if (ms < booting) return;
    if (wait_ == '}') {                      /* the length, whether to wait for the index, then the bytes */
        if (w_par < 3) {
            w_par_b[w_par++] = (uint8_t)c;
            if (w_par < 3) return;
            w_len = (unsigned)w_par_b[0] << 8 | w_par_b[1]; w_got = 0;
            CHECK(w_par_b[2] == 0 && w_len > 0);
            w_t = d_cyl * 2 + d_head; w_bit = 0;
            if (w_answer == '1') memset(wr_bits[w_t], 0, sizeof wr_bits[0]);
            put('!');
            return;
        }
        if (w_answer == '1') { w_pulse(c); w_pulse(c >> 4); }
        if (++w_got < w_len) return;
        wait_ = 0; w_count++;
        if ((int)w_len > w_bytes_max) w_bytes_max = (int)w_len;
        ms += 200;                           /* a turn of the disk */
        if (w_answer == '1') { wr_n[w_t] = w_bit; st_track = -1; }
        put(w_answer);
        return;
    }
    if (st_on) {                             /* any byte ends it */
        st_on = 0; put('X'); put('Y'); put('Z'); put(c); put('1');
        return;
    }
    if (wait_ == '#') {
        digits[nd++] = c;
        if (nd < 2) return;
        wait_ = 0;
        int cy = (digits[0] - '0') * 10 + digits[1] - '0';
        if (!d_there || cy > 83) { put('0'); return; }
        if (d_cyl < 0) d_cyl = 0;
        seeks++; ms += 3 * abs(cy - d_cyl); d_cyl = cy; put('1'); return;
    }
    switch (c) {
    case 'x': break;
    case '?': put('1'); put('V'); put('1'); put(d_adv ? ',' : '.'); put('0' + d_minor); break;
    case '@': CHECK(d_minor >= 9); put('1'); put(1 | 64 | (d_adv ? 2 : 4)); put(0); put(25); break;
    case '.': if (!d_there) { ms += 7600; put('0'); } else { ms += 4 * (d_cyl < 0 ? 80 : d_cyl); d_cyl = 0; put('1'); } break;
    case '#': wait_ = '#'; nd = 0; break;
    case '[': d_head = 1; put('1'); break;
    case ']': d_head = 0; put('1'); break;
    case '+': if (!d_on) ms += 750; d_on = 1; put('1'); break;
    case '-': d_on = 0; put('1'); break;
    case '^': { int in = disk_in && d_there && !(liar && liar-- == 1); if (!d_adv) ms += in ? 10 : d_on ? 216 : 1000; put(in ? '1' : '#'); put(d_wp ? '1' : '#'); break; }
    case '$': put(disk_in && d_wp ? '1' : '#'); break;
    case '}':
        if (!d_on) { put('0'); break; }
        put('1'); if (d_wp) { put('N'); break; }
        put('Y'); wait_ = '}'; w_par = 0;
        break;
    case 'F': case '{':
        if (!d_on) { put('0'); break; }
        CHECK((c == 'F') == (d_minor >= 9));     /* 'F' when the firmware has it; a Plus never begins '{' */
        put('1'); st_on = 1; st_hp = c == 'F'; st_n = 0; st_idx = 0; st_track = -1; reads_++; streams++;
        st_spoil = d_cyl * 2 + d_head == bad_track && bad_reads-- > 0;      /* this whole read is spoilt */
        if (st_hp) put(0xC3);
        break;
    default: put('!');
    }
}
static unsigned tx_left;
static void drv_send(void *cx, const uint8_t *b, unsigned n) { (void)cx; tx_left = tx_left > n ? tx_left - n : 0; for (unsigned i = 0; i < n; i++) fw_byte(b[i]); }
static void drv_reset(void *cx) { (void)cx; resets++; st_on = 0; d_on = 0; d_cyl = -1; wait_ = 0; qn = qp = 0; booting = ms + 1500; }
/* ---- the Amiga ---- */
void aga_logf(aga_t *a, const char *f, ...) { (void)a; (void)f; }
int aga_dma_enabled(const aga_t *a, uint16_t b) { (void)a; (void)b; return 1; }
static int blk;
void aga_intreq_set(aga_t *a, uint16_t b) { (void)a; if (b == INTF_DSKBLK) blk++; }
static aga_t A; extern int aga_disk_turbo;
static int  io_want(void *c, int *m) { (void)c; return aga_disk_live_want(&A, 0, m); }
static int media_n;
static void io_media(void *c, int in) { (void)c; media_n++; aga_disk_live_media(&A, 0, in); }
static uint8_t *io_room(void *c, int t) { (void)c; return aga_disk_live_room(&A, 0, t); }
static void io_track(void *c, int t, unsigned n, int good) { (void)c; aga_disk_live_track(&A, 0, t, n, good); }
static void io_log(const char *w, int a, int b, int d) { if (getenv("V")) printf("[%u] %s %d %d %d\n", ms, w, a, b, d); }
static int io_wwant(void *c, const uint16_t **w, unsigned *n, unsigned *gen) { (void)c; return aga_disk_live_wwant(&A, 0, w, n, gen); }
static int wdone_n, wdone_ok;
static void io_wdone(void *c, unsigned gen, int ok) { (void)c; wdone_n++; wdone_ok = ok; aga_disk_live_wdone(&A, 0, gen, ok); }
static void io_wprot(void *c, int wp) { (void)c; aga_disk_live_wprot(&A, 0, wp); }
static unsigned tx_room = 1024;              /* bytes the USB side takes in a ms */
static unsigned io_txroom(void *c) { (void)c; return tx_left; }
static struct db G;
static uint8_t bits[2 * GW_RAW];
static double lines;
static void run(uint32_t n)
{
    for (uint32_t e = ms + n; (int32_t)(e - ms) > 0; ms++) {
        static uint32_t before; if (before && ms > before) lines += (ms - before) * 15.625;       /* time a command took passes for the Amiga too */
        before = ms;
        for (; lines >= 1; lines--) dsk_line_tick(&A);
        st_tick();
        tx_left = tx_room;
        for (int k = 0; k < 8; k++) {
            if (qp < qn) { unsigned c = qn - qp < 62 ? qn - qp : 62; uint8_t p[64]; memcpy(p, q + qp, c); qp += c; db_rx(&G, p, c, ms); }
            db_run(&G, ms);
        }
    }
}
static uint8_t prb = 0xff;
static void prbw(uint8_t v) { aga_disk_cia_prb(&A, prb = v); }
static void seek(int t)
{
    static int cyl; uint8_t base = 0x77;                     /* DF0, motor on */
    uint8_t b; aga_disk_cia_pra(&A, &b); if (!(b & 0x10)) cyl = 0;
    while (cyl != t >> 1) { int in = t >> 1 > cyl; uint8_t v = (uint8_t)(base & ~(in ? 2 : 0)); prbw(v); prbw(v & ~1); prbw(v); cyl += in ? 1 : -1; run(3); }
    prbw(t & 1 ? base & ~4 : base);
}
static uint8_t *chip;
static int dma(int words, int sync, uint32_t to, uint32_t limit)
{
    A.adkcon = sync ? 0x0400 : 0; blk = 0;
    dsk_write(&A, DSKSYNC, 0x4489); dsk_write(&A, DSKPTH, to >> 16); dsk_write(&A, DSKPTL, to & 0xffff);
    dsk_write(&A, DSKLEN, 0x8000 | words); dsk_write(&A, DSKLEN, 0x8000 | words);
    uint32_t t0 = ms; while (!blk && ms - t0 < limit) run(1);
    dsk_write(&A, DSKLEN, 0);
    return blk;
}
static int good_sectors(const uint8_t *want, int t, uint32_t at_, int words)   /* what a loader finds in the words, at any bit */
{
    uint8_t b[32768]; for (int i = 0; i < words * 2; i++) b[i] = chip[(at_ + i)];
    int n = words * 16; uint32_t ok = 0;
#define LG(p) ({ uint32_t v_ = 0; for (int k_ = 0; k_ < 32; k_++) v_ = v_ << 1 | (b[((p) + k_) >> 3] >> (7 - (((p) + k_) & 7)) & 1); v_; })
#define TWO(p, g) ((LG(p) & 0x55555555u) << 1 | (LG((p) + (g)) & 0x55555555u))
    for (int i = 0; i + 16 + 270 * 32 <= n; i++) {
        if ((LG(i) >> 16) != 0x4489 || (LG(i) & 0xffff) == 0x4489) continue;
        int p = i + 16; uint32_t info = TWO(p, 32); unsigned s = info >> 8 & 255;
        if (info >> 16 != (0xff00u | (unsigned)t) || s > 10) continue;
        int same = 1;
        for (int k = 0; k < 128 && same; k++) same = TWO(p + 14 * 32 + k * 32, 4096) == be(want + (t * 11 + s) * 512 + k * 4);
        if (same) ok |= 1u << s;
    }
    return __builtin_popcount(ok);
}
/* the Amiga writes track t of adf, as trackdisk would: the words of a turn by DMA.
   *early: DSKBLK came before the adapter was done with it */
static int gap_first;                        /* as trackdisk lays it out: the gap, then the sectors up to the very end */
static int wdma(uint8_t *adf, int t, int *early)
{
    uint8_t *was = disk_in; unsigned keep = wr_n[t];
    disk_in = adf; wr_n[t] = 0; make_track(t); wr_n[t] = keep; disk_in = was;
    int words = (int)(tn + 15) / 16;
    for (int i = 0; i < 2 * words; i++) chip[0x40000 + i] = tb[i];
    if (gap_first) {                         /* 11 sectors of 8704 bits, then the gap: the gap goes first */
        unsigned sec = 11u * 8704u, gap = (tn - sec) / 16u * 16u;
        for (unsigned i = 0; i < gap / 8u; i++) chip[0x40000 + i] = 0xAA;
        for (unsigned i = 0; i < sec / 8u; i++) chip[0x40000 + gap / 8u + i] = tb[i];
        words = (int)((gap + sec) / 16u);
    }
    seek(t); A.adkcon = 0; blk = 0;
    int before = wdone_n;
    dsk_write(&A, DSKPTH, 0x0004); dsk_write(&A, DSKPTL, 0x0000);
    dsk_write(&A, DSKLEN, 0xC000 | words); dsk_write(&A, DSKLEN, 0xC000 | words);
    uint32_t t0 = ms; while (A.dsk->dma_active && ms - t0 < 3000) run(1);
    *early = blk && wdone_n == before;
    t0 = ms; while (!blk && ms - t0 < 8000) run(1);
    dsk_write(&A, DSKLEN, 0);
    return blk;
}
static int wprot_seen(void) { uint8_t b = 0xff; aga_disk_cia_pra(&A, &b); return !(b & 0x08); }
static int track_ok(const uint8_t *adf, int t) { seek(t); return dma(12800, 1, 0x10000, 8000) && good_sectors(adf, t, 0x10000, 12800) == 11; }
int main(void)
{
    static uint8_t mem[2 << 20]; chip = mem;
    A.chip = mem; A.chipmask = sizeof mem - 1;
    dsk_create(&A);
    srand(5); for (unsigned i = 0; i < sizeof adfA; i++) { adfA[i] = (uint8_t)(rand() >> 5); adfB[i] = i % 5632 < 600 ? 0 : (uint8_t)(rand() >> 7); }
    static uint8_t store[AGA_LIVE_TRACKS * AGA_LIVE_STRIDE];
    CHECK(aga_disk_live(&A, 0, store) == 0);
    struct gw_io io = { 0, drv_send, io_want, io_media, io_room, io_track, io_log, drv_reset };
    /* the turn alone: every length a drive may have, begun anywhere */
    {
        static uint8_t raw[DB_RAW];
        disk_in = adfA;
        for (int add = -3000; add <= 3000; add += 750) {
            turn_add = add; make_track(21);
            unsigned n = tn + 11000u, sh = 21u * 7919u % tn;
            memset(raw, 0, sizeof raw);
            for (unsigned i = 0; i < n; i++) { unsigned b = (i + sh) % tn; if (tb[b >> 3] >> (7 - (b & 7)) & 1) raw[i >> 3] |= (uint8_t)(0x80 >> (i & 7)); }
            CHECK(db_turn(raw, n) == tn);
        }
        turn_add = 0;
    }
    disk_in = 0; booting = 1500;
    db_init(&G, &io, bits);
    prbw(0xff);
    run(6000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0) && G.major == 1 && G.minor == 9);
    /* a disk goes in */
    disk_in = adfA; run(3000); CHECK(G.state == GW_DISK && aga_disk_inserted(&A, 0) && !d_on && reads_ == 0);
    prbw(0x77);
    aga_disk_turbo = 64;
    for (int t = 0; t < 160; t++) CHECK(track_ok(adfA, t));
    for (int t = 0; t < 160; t += 9) { seek(t); CHECK(dma(6300 * 2, 0, 0x20000, 4000) && good_sectors(adfA, t, 0x20000, 12600) == 11); }     /* without WORDSYNC: at any bit */
    CHECK(G.retries == 0);
    printf("  160 tracks good, %u reads\n", reads_);
    /* a slower and a faster drive, another disk */
    for (int v = 0; v < 2; v++) {
        prbw(0xff); disk_in = 0; run(5000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0) && !d_on);
        turn_add = v ? 2500 : -2500; disk_in = v ? adfB : adfA; run(3000); CHECK(aga_disk_inserted(&A, 0)); prbw(0x77);
        for (int t = 1; t < 160; t += 5) CHECK(track_ok(disk_in, t));
        CHECK(G.retries == 0);
    }
    {   /* far too slow: such a turn has no room in the store - nothing is written past a track's place, and it goes on */
        static uint8_t was[AGA_LIVE_STRIDE];
        prbw(0xff); disk_in = 0; run(5000); turn_add = 9000; disk_in = adfA; run(3000); CHECK(aga_disk_inserted(&A, 0)); prbw(0x77);
        memset(store + 11 * AGA_LIVE_STRIDE, 0x5C, AGA_LIVE_STRIDE); memcpy(was, store + 11 * AGA_LIVE_STRIDE, sizeof was);
        seek(10); dma(12800, 1, 0x10000, 1500); for (int i = 0; i < 12000 && !A.dsk->drv[0].live_bits[10]; i++) run(1);
        CHECK(A.dsk->drv[0].live_bits[10] && !memcmp(was, store + 11 * AGA_LIVE_STRIDE, 64));
        CHECK(G.state == GW_DISK && resets == 0); G.retries = 0;
    }
    turn_add = 0;
    {   /* an empty disk: every sector looks the same, all the way */
        static uint8_t zero[901120];
        prbw(0xff); disk_in = 0; run(5000); disk_in = zero; run(3000); CHECK(aga_disk_inserted(&A, 0)); prbw(0x77);
        for (int t = 0; t < 160; t += 3) CHECK(track_ok(zero, t));
        CHECK(G.retries == 0);
    }
    /* a track with an error that goes away, one that stays for the first tries */
    prbw(0xff); disk_in = 0; run(5000); disk_in = adfB; run(3000); prbw(0x77);
    bad_track = 40; bad_reads = 2; CHECK(track_ok(adfB, 40));
    bad_track = 50; bad_reads = 4; seek(50); CHECK(dma(12800, 1, 0x10000, 8000) && good_sectors(adfB, 50, 0x10000, 12800) == 10);
    bad_track = -1;
    /* idle: the motor stops, the disk is still seen */
    prbw(0xff); prbw(0xf7); prbw(0xff); run(8000); CHECK(!d_on && G.state == GW_DISK); prbw(0x77);
    /* pulled out while idle, and while the Amiga reads: a stream without an index, then '^' */
    prbw(0xff); disk_in = 0; run(5000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));
    disk_in = adfA; run(3000); prbw(0x77); CHECK(track_ok(adfA, 77));
    media_n = 0; seek(90); disk_in = 0; dma(12800, 1, 0x10000, 3000); run(3000);
    CHECK(resets == 0 && G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0) && !st_on);
    disk_in = adfB; run(4000); CHECK(G.state == GW_DISK && track_ok(adfB, 90));
    /* one wrong "no disk" from '^' while idle: the Amiga notices nothing */
    prbw(0xff); prbw(0xf7); prbw(0xff); media_n = 0; liar = 1; run(4000); CHECK(!liar && G.state == GW_DISK && media_n == 0);
    prbw(0x77); CHECK(track_ok(adfB, 100) && resets == 0);
    /* the build that reads pin 34: nothing spins while it looks */
    prbw(0xff); d_adv = 1; disk_in = 0; db_init(&G, &io, bits); io_media(0, 0); drv_reset(0); run(6000);
    CHECK(G.adv && G.state == GW_NO_DISK);
    disk_in = adfA; run(1500); CHECK(G.state == GW_DISK); prbw(0x77); CHECK(track_ok(adfA, 3));
    prbw(0xff); disk_in = 0; run(4000); CHECK(G.state == GW_NO_DISK); d_adv = 0;
    /* no drive on the cable; a drive appears; an old firmware */
    d_there = 0; db_init(&G, &io, bits); drv_reset(0); run(12000); CHECK(G.state == GW_NO_DRIVE);
    d_there = 1; disk_in = adfA; run(9000); CHECK(G.state == GW_DISK);
    /* firmware 1.8: no 'F' yet, the older stream '{' */
    d_minor = 8; db_init(&G, &io, bits); io_media(0, 0); drv_reset(0); run(6000); CHECK(G.state == GW_DISK && !G.hp);
    prbw(0x77); for (int t = 0; t < 160; t += 13) CHECK(track_ok(adfA, t)); prbw(0xff); prbw(0xf7); prbw(0xff);
    d_minor = 7; db_init(&G, &io, bits); drv_reset(0); run(4000); CHECK(G.state == GW_OLD_FIRMWARE); d_minor = 9;
    /* an Arduino that is still in its boot loader for a while */
    db_init(&G, &io, bits); drv_reset(0); booting = ms + 6000; run(12000); CHECK(G.state == GW_DISK);
    {   /* ---- writing ---- */
        static uint8_t adfC[901120]; for (unsigned i = 0; i < sizeof adfC; i++) adfC[i] = (uint8_t)(i * 7 + (i >> 9));
        struct gw_io wio = io; wio.wwant = io_wwant; wio.wdone = io_wdone; wio.wprot = io_wprot; wio.tx_room = io_txroom;
        int early;
        aga_disk_live_writable(&A, 0, 1);
        prbw(0xff); disk_in = 0; d_adv = 1; db_init(&G, &wio, bits); io_media(0, 0); drv_reset(0); run(6000);
        disk_in = adfA; d_wp = 0; run(2000); CHECK(G.state == GW_DISK); prbw(0x77);
        CHECK(!wprot_seen());                                                    /* writable: its tab says so */
        /* tracks written, before cylinder 40 and after it (precompensation): DSKBLK only once on the disk */
        int wt[] = { 0, 1, 50, 79, 80, 120, 159 };
        for (unsigned k = 0; k < sizeof wt / sizeof *wt; k++) {
            int t = wt[k], before = w_count;
            CHECK(wdma(adfC, t, &early) && !early && w_count == before + 1 && wdone_ok);
            CHECK(track_ok(adfC, t));                                         /* read back: what was written */
        }
        CHECK(track_ok(adfA, 2));                                             /* the others as they were */
        gap_first = 1;                                                        /* the last sector ends where the words end */
        for (int t = 30; t < 160; t += 41) { CHECK(wdma(adfB, t, &early) && !early && wdone_ok); CHECK(track_ok(adfB, t)); }
        gap_first = 0;
        printf("  %d tracks written (up to %d bytes for '}'), read back good\n", w_count, w_bytes_max);
        /* the firmware cannot keep up: the Amiga goes on, the track is read again from the disk */
        w_answer = 'X';
        { int before = G.wfails; CHECK(wdma(adfB, 60, &early) && !early && !wdone_ok && G.wfails == before + 1); }
        w_answer = '1';
        CHECK(track_ok(adfA, 60));
        /* bytes taken slowly (CTS): it waits for room */
        tx_room = 40; CHECK(wdma(adfC, 61, &early) && !early && wdone_ok && track_ok(adfC, 61)); tx_room = 1024;
        /* a protected disk: the Amiga sees it, nothing is written, DSKBLK as always */
        prbw(0xff); disk_in = 0; run(3000); d_wp = 1; disk_in = adfB; run(2000); prbw(0x77);
        CHECK(G.state == GW_DISK && wprot_seen());
        { int before = w_count; CHECK(wdma(adfC, 70, &early) && early && w_count == before); CHECK(track_ok(adfB, 70)); }
        /* the tab closed behind its back (no '^' since): the firmware says 'N' */
        prbw(0xff); disk_in = 0; run(3000); d_wp = 0; disk_in = adfB; run(2000); prbw(0x77); CHECK(!wprot_seen());
        d_wp = 1; { int before = w_count; CHECK(wdma(adfC, 71, &early) && !early && !wdone_ok && w_count == before); }
        CHECK(wprot_seen() && track_ok(adfB, 71));
        /* the disk changed while a track is being written: it goes to the one that is in */
        prbw(0xff); disk_in = 0; run(3000); d_wp = 0; disk_in = adfB; run(2000); prbw(0x77);
        tx_room = 10; d_there = 1;
        {   uint8_t *was = disk_in; disk_in = adfC; make_track(90); disk_in = was;
            int words = (int)(tn + 15) / 16; for (int i = 0; i < 2 * words; i++) chip[0x40000 + i] = tb[i];
            seek(90); blk = 0; dsk_write(&A, DSKPTH, 4); dsk_write(&A, DSKPTL, 0);
            dsk_write(&A, DSKLEN, 0xC000 | words); dsk_write(&A, DSKLEN, 0xC000 | words);
            while (A.dsk->dma_active) run(1);
            for (int i = 0; i < 3000 && !(G.wtrack == 90 && G.wpos > 100); i++) run(1);     /* a read of that track may come first */
            CHECK(!blk && G.wtrack == 90 && G.wpos < G.wlen);
            io_media(0, 0); io_media(0, 1); CHECK(!blk);          /* a swap told late (as a Greaseweazle F1 does): the track is kept */
            for (int i = 0; i < 8000 && !blk; i++) run(1);
            CHECK(blk && wdone_ok); dsk_write(&A, DSKLEN, 0); }
        CHECK(track_ok(adfC, 90));                                  /* ... and is on the disk that is in */
        tx_room = 1024;
        /* a DrawBridge without pin 34: the source protected, swapped for a writable disk at once, the motor on: its tab first */
        d_adv = 0; drv_reset(0); db_init(&G, &wio, bits); io_media(0, 0); run(6000);
        prbw(0xff); d_wp = 1; disk_in = adfB; run(4000); prbw(0x77); CHECK(G.state == GW_DISK && wprot_seen());
        prbw(0xff); prbw(0xf7); prbw(0xff); run(1200);
        d_wp = 0; disk_in = adfA; prbw(0x77); run(60); CHECK(!wprot_seen());
        { int before = w_count; CHECK(wdma(adfC, 5, &early) && !early && wdone_ok && w_count == before + 1); }
        d_adv = 1;
        /* writing switched off: protected for the Amiga whatever the tab */
        drv_reset(0); db_init(&G, &wio, bits); run(6000); prbw(0xff); disk_in = 0; run(3000); disk_in = adfB; run(2000); prbw(0x77);
        CHECK(G.state == GW_DISK && !wprot_seen());
        aga_disk_live_writable(&A, 0, 0); CHECK(wprot_seen());
        { int before = w_count; CHECK(wdma(adfC, 100, &early) && early && w_count == before); }
        d_adv = 0;
    }
    puts("DrawBridge floppy drive: ok");
    return 0;
}
