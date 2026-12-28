/* Pi4000: a real floppy drive on a DrawBridge (machine/arm/bm_db.c) and the
 * way its tracks take through disk.c - against a made-up Arduino with its
 * firmware's commands: tracks begin anywhere and are as long as the drive's
 * speed makes them, so that sectors lie across the index; a read without a
 * disk never ends, as with the real firmware. SPDX-License-Identifier: MIT */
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
static int d_there = 1, d_adv, d_minor = 9, d_on, d_cyl = -1, d_head, bad_track = -1, bad_reads, hung, turn_add, hang_next;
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
static void read_track(void)                 /* from the index: 111104 bits as 2-bit codes, then 0 */
{
    reads_++;
    int t = d_cyl * 2 + d_head;
    make_track(t);
    unsigned shift = (unsigned)(t * 7919) % tn, zeros = 0, total = 0;
    int spoil = t == bad_track && bad_reads-- > 0 ? 30000 : -1;
    uint8_t out = 0; int k = 0;
    for (unsigned i = 0; total < 111104u; i++) {
        unsigned b = (i + shift) % tn;
        int one = tb[b >> 3] >> (7 - (b & 7)) & 1;
        if (spoil >= 0 && (int)i > spoil && (int)i < spoil + 40) one = i % 3 == 0;
        if (!one) { zeros++; continue; }
        int c = zeros < 1 ? 1 : zeros > 3 ? 3 : (int)zeros;
        total += (unsigned)c + 1; zeros = 0;
        out = (uint8_t)(out << 2 | c);
        if (++k == 4) { put(out ? out : 3); out = 0; k = 0; }
    }
    put(0);
    ms += 100 + 222;                         /* half a turn to the index, then 1.11 turns */
}
static int wait_ = 0, digits[2], nd;
static void fw_byte(int c)
{
    if (hung || ms < booting) return;
    if (wait_ == '#') {
        digits[nd++] = c;
        if (nd < 2) return;
        wait_ = 0;
        int cy = (digits[0] - '0') * 10 + digits[1] - '0';
        if (!d_there || cy > 83) { put('0'); return; }
        if (d_cyl < 0) d_cyl = 0;
        seeks++; ms += 3 * abs(cy - d_cyl); d_cyl = cy; put('1'); return;
    }
    if (wait_ == '<') {
        wait_ = 0;
        CHECK(c == 1);
        if (!disk_in || hang_next) { hung = 1; hang_next = 0; return; }        /* it waits for the index, for ever */
        read_track(); return;
    }
    switch (c) {
    case 'x': break;
    case '?': put('1'); put('V'); put('1'); put(d_adv ? ',' : '.'); put('0' + d_minor); break;
    case '@': CHECK(d_minor >= 9); put('1'); put(1 | 64 | (d_adv ? 2 : 0)); put(0); put(25); break;
    case '.': if (!d_there) { ms += 7600; put('0'); } else { ms += 4 * (d_cyl < 0 ? 80 : d_cyl); d_cyl = 0; put('1'); } break;
    case '#': wait_ = '#'; nd = 0; break;
    case '[': d_head = 1; put('1'); break;
    case ']': d_head = 0; put('1'); break;
    case '+': if (!d_on) ms += 750; d_on = 1; put('1'); break;
    case '-': d_on = 0; put('1'); break;
    case '^': { int in = disk_in && d_there; if (!d_adv) ms += in ? 10 : d_on ? 216 : 1000; put(in ? '1' : '#'); put('#'); break; }
    case '<': if (!d_on) { put('0'); break; } put('1'); wait_ = '<'; break;
    default: put('!');
    }
}
static void drv_send(void *cx, const uint8_t *b, unsigned n) { (void)cx; for (unsigned i = 0; i < n; i++) fw_byte(b[i]); }
static void drv_reset(void *cx) { (void)cx; resets++; hung = 0; d_on = 0; d_cyl = -1; wait_ = 0; qn = qp = 0; booting = ms + 1500; }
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
            turn_add = add; d_cyl = 10; d_head = 1; qn = qp = 0; read_track();
            struct db t = { 0 }; t.bits = raw;
            for (unsigned i = 0; i + 1 < qn; i++) db_code(&t, q[i]);
            CHECK(db_turn(raw, t.nbits) == tn);
        }
        turn_add = 0; qn = qp = 0; reads_ = 0;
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
    /* pulled out while idle, and while the firmware reads: it hangs, is started again, and the Amiga is not left waiting */
    prbw(0xff); disk_in = 0; run(5000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));
    disk_in = adfA; run(3000); prbw(0x77); CHECK(track_ok(adfA, 77));
    media_n = 0; hang_next = 1; seek(90); dma(12800, 1, 0x10000, 3000); disk_in = 0; run(16000);
    CHECK(resets == 1 && G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));
    disk_in = adfB; run(4000); CHECK(G.state == GW_DISK && track_ok(adfB, 90));
    /* the same disk stays in while it hangs: the Amiga notices nothing */
    media_n = 0; hang_next = 1; seek(100); run(16000); CHECK(resets == 2 && G.state == GW_DISK && media_n == 0 && track_ok(adfB, 100));
    /* the build that reads pin 34: nothing spins while it looks */
    prbw(0xff); d_adv = 1; disk_in = 0; db_init(&G, &io, bits); io_media(0, 0); drv_reset(0); run(6000);
    CHECK(G.adv && G.state == GW_NO_DISK);
    disk_in = adfA; run(1500); CHECK(G.state == GW_DISK); prbw(0x77); CHECK(track_ok(adfA, 3));
    prbw(0xff); disk_in = 0; run(4000); CHECK(G.state == GW_NO_DISK); d_adv = 0;
    /* no drive on the cable; a drive appears; an old firmware */
    d_there = 0; db_init(&G, &io, bits); drv_reset(0); run(12000); CHECK(G.state == GW_NO_DRIVE);
    d_there = 1; disk_in = adfA; run(9000); CHECK(G.state == GW_DISK);
    d_minor = 7; db_init(&G, &io, bits); drv_reset(0); run(4000); CHECK(G.state == GW_OLD_FIRMWARE); d_minor = 9;
    /* an Arduino that is still in its boot loader for a while */
    db_init(&G, &io, bits); drv_reset(0); booting = ms + 6000; run(12000); CHECK(G.state == GW_DISK);
    puts("DrawBridge floppy drive: ok");
    return 0;
}
