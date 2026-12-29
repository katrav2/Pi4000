/* Pi4000: a real floppy drive on a DrawBridge (machine/arm/bm_db.c) and the
 * way its tracks take through disk.c - against a made-up Arduino with its
 * firmware's commands: tracks begin anywhere and are as long as the drive's
 * speed makes them, so that sectors lie across the index; the stream comes in
 * real time, its index only to within a group of codes; '^' may say "no
 * disk" once with a disk in. SPDX-License-Identifier: MIT */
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
static uint8_t tb[14000]; static unsigned tn;
static void tbit(int v) { if (v) tb[tn >> 3] |= 0x80 >> (tn & 7); tn++; }
static int lastb;
static void tlong(uint32_t v) { for (int i = 30; i >= 0; i -= 2) { int b = v >> i & 1; tbit(!b && !lastb); tbit(b); lastb = b; } }
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void make_track(int t)                /* as trackdisk writes it, begun anywhere */
{
    memset(tb, 0, sizeof tb); tn = 0; lastb = 0;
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
static void fw_byte(int c)
{
    if (ms < booting) return;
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
    case '^': { int in = disk_in && d_there && !(liar && liar-- == 1); if (!d_adv) ms += in ? 10 : d_on ? 216 : 1000; put(in ? '1' : '#'); put('#'); break; }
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
static void drv_send(void *cx, const uint8_t *b, unsigned n) { (void)cx; for (unsigned i = 0; i < n; i++) fw_byte(b[i]); }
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
    puts("DrawBridge floppy drive: ok");
    return 0;
}
