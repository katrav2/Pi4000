/* Pi4000: a real floppy drive on a Greaseweazle (machine/arm/bm_gw.c) and the
 * way its tracks take through disk.c - against a drive made up here: the disk
 * turns at its own speed, pulses are off by up to 0.25 us, tracks begin and
 * end anywhere, so that sectors lie across the index. Writing: the made-up
 * firmware turns the flux times it is sent back into the bits on the disk;
 * that track is then what the disk gives. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../machine/core/src/internal.h"
#include "../machine/arm/bm_gw.c"
#undef CHECK
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

#include "gw_model.h"

/* ---- the Amiga ---- */
void aga_logf(aga_t *a, const char *f, ...) { (void)a; (void)f; }
int aga_dma_enabled(const aga_t *a, uint16_t b) { (void)a; (void)b; return 1; }
static int blk, idx;
void aga_intreq_set(aga_t *a, uint16_t b) { (void)a; if (b == INTF_DSKBLK) blk++; }
static void index_hook(void *u, int d) { (void)u; if (d == 0) idx++; }
static aga_t A; extern int aga_disk_turbo;
static int  io_want(void *c, int *m) { (void)c; return aga_disk_live_want(&A, 0, m); }
static int media_n;
static void io_media(void *c, int in) { (void)c; media_n++; aga_disk_live_media(&A, 0, in); }
static uint8_t *io_room(void *c, int t) { (void)c; return aga_disk_live_room(&A, 0, t); }
static void io_track(void *c, int t, unsigned n, int good) { (void)c; aga_disk_live_track(&A, 0, t, n, good); }
static void io_log(const char *w, int a, int b, int d) { if (getenv("V")) printf("[%u] %s %d %d %d\n", ms, w, a, b, d); }
static struct gw G;
static uint8_t bits[2 * GW_RAW];
static double lines;
static unsigned tx_room = 4096, tx_left;     /* bytes the USB side takes in a ms */
static unsigned io_txroom(void *c) { (void)c; return tx_left; }
static void wsend(void *c, const uint8_t *b, unsigned n) { tx_left = tx_left > n ? tx_left - n : 0; drv_send(c, b, n); }
static int io_wwant(void *c, const uint16_t **w, unsigned *n, unsigned *gen) { (void)c; return aga_disk_live_wwant(&A, 0, w, n, gen); }
static int wdone_n, wdone_ok;
static void io_wdone(void *c, unsigned gen, int ok) { (void)c; wdone_n++; wdone_ok = ok; aga_disk_live_wdone(&A, 0, gen, ok); }
static void io_wprot(void *c, int wp) { (void)c; aga_disk_live_wprot(&A, 0, wp); }
static void io_nochange(void *c, int on) { (void)c; aga_disk_live_nochange(&A, 0, on); }
static void run(uint32_t n)
{
    for (uint32_t e = ms + n; (int32_t)(e - ms) > 0; ms++) {
        static uint32_t before; if (before && ms > before) lines += (ms - before) * 15.625;       /* time a command took passes for the Amiga too */
        before = ms;
        for (; lines >= 1; lines--) dsk_line_tick(&A);
        tx_left = tx_room;
        for (int k = 0; k < 8; k++) {
            if (qp < qn) { unsigned c = qn - qp < 64 ? qn - qp : 64; uint8_t p[64]; memcpy(p, q + qp, c); qp += c; gw_rx(&G, p, c, ms); }
            gw_run(&G, ms);
        }
    }
}
static uint8_t prb = 0xff;
static void prbw(uint8_t v) { aga_disk_cia_prb(&A, prb = v); }
static void seek(int t)
{
    static int cyl; uint8_t base = 0x77 & ~0x80;             /* DF0, motor on */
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
static uint16_t cw(uint32_t a) { return chip_rd16(&A, a); }
/* the Amiga writes track t of adf as trackdisk lays it out: the gap first, then the
   11 sectors up to the very end of the words. *early: DSKBLK before the adapter was done */
static uint32_t wlimit = 8000;
static int wdma(uint8_t *adf, int t, int *early)
{
    uint8_t *was = disk_in; unsigned keep = wr_n[t];
    disk_in = adf; wr_n[t] = 0; make_track(t); wr_n[t] = keep; disk_in = was;
    unsigned sec = 11u * 8704u, gap = 830u * 16u, words = (gap + sec) / 16u;
    for (unsigned i = 0; i < gap / 8u; i++) chip[0x40000 + i] = 0xAA;
    for (unsigned i = 0; i < sec / 8u; i++) chip[0x40000 + gap / 8u + i] = tb[i];
    seek(t); A.adkcon = 0; blk = 0;
    int before = wdone_n;
    dsk_write(&A, DSKPTH, 0x0004); dsk_write(&A, DSKPTL, 0x0000);
    dsk_write(&A, DSKLEN, (uint16_t)(0xC000 | words)); dsk_write(&A, DSKLEN, (uint16_t)(0xC000 | words));
    uint32_t t0 = ms; while (A.dsk->dma_active && ms - t0 < 3000) run(1);
    *early = blk && wdone_n == before;
    t0 = ms; while (!blk && ms - t0 < wlimit) run(1);
    dsk_write(&A, DSKLEN, 0);
    return blk;
}
static int wprot_seen(void) { uint8_t b = 0xff; aga_disk_cia_pra(&A, &b); return !(b & 0x08); }
static int track_ok(const uint8_t *adf, int t) { seek(t); return dma(12800, 1, 0x10000, 6000) && good_sectors(adf, t, 0x10000, 12800) == 11; }

int main(void)
{
    static uint8_t mem[2 << 20]; chip = mem;
    A.chip = mem; A.chipmask = sizeof mem - 1;
    dsk_create(&A); A.hooks.disk_index = index_hook;
    srand(5); for (unsigned i = 0; i < sizeof adfA; i++) { adfA[i] = (uint8_t)(rand() >> 5); adfB[i] = i % 5632 < 600 ? 0 : (uint8_t)(rand() >> 7); }
    static uint8_t store[AGA_LIVE_TRACKS * AGA_LIVE_STRIDE];
    CHECK(aga_disk_insert(&A, 0, adfA, sizeof adfA, 0) == 0 && aga_disk_live(&A, 0, store) == 0);
    CHECK(aga_disk_insert(&A, 0, adfA, sizeof adfA, 0) == -5 && aga_disk_swap(&A, 0, adfA, sizeof adfA, 0) == -5);
    struct gw_io io = { 0, drv_send, io_want, io_media, io_room, io_track, io_log, 0, 0, 0, 0, 0, io_nochange };
    CHECK(sizeof store / GW_STRIDE == GW_TRACKS);
    gw_init(&G, &io, bits);
    prbw(0xff);
    run(4000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));
    uint8_t pra; prbw(0xf7); CHECK(aga_disk_cia_pra(&A, &pra) && !(pra & 4)); prbw(0xff);
    /* a disk goes in */
    disk_in = adfA; run(2500); CHECK(G.state == GW_DISK && aga_disk_inserted(&A, 0) && !d_motor);
    prbw(0xf7); aga_disk_cia_pra(&A, &pra); CHECK(!(pra & 4) && !(pra & 8));          /* /CHNG until the Amiga steps, write protected */
    CHECK(flux_reads == 0);                                   /* nobody asked for anything yet */
    prbw(0xff); prbw(0x77);
    static const double speeds[] = { 1.0, 1.015, .985 };
    for (int v = 0; v < 3; v++) {
        speed = speeds[v];
        if (v) { disk_in = 0; chng = 1; run(3000); CHECK(!aga_disk_inserted(&A, 0)); disk_in = v == 1 ? adfB : adfA; run(3000); CHECK(aga_disk_inserted(&A, 0)); }
        uint32_t t0 = ms; int turbo = v == 1; aga_disk_turbo = turbo ? 64 : 1;
        for (int t = 0; t < 160; t += v ? 3 : 1) {
            seek(t);
            CHECK(dma(6400 * 2, 1, 0x10000, 4000));           /* with WORDSYNC: words begin at the syncs */
            CHECK(good_sectors(disk_in, t, 0x10000, 12800) == 11);
            int al = 0; for (int i = 0; i < 12800; i++) if (cw(0x10000 + i * 2) == 0x4489) al++;
            CHECK(al >= 22);                                  /* ... every one of them, also behind the seam */
            CHECK(dma(6300 * 2, 0, 0x20000, 4000) && good_sectors(disk_in, t, 0x20000, 12600) == 11);     /* without: at any bit */
        }
        CHECK(G.retries == 0);
        printf("  speed %.3f: all tracks good, %.0f ms a track\n", speed, (ms - t0) / (v ? 54. : 160.));
        prbw(0xff); prbw(0xf7); prbw(0xff); run(4000); CHECK(!d_motor); prbw(0x77);
    }
    {   /* an empty disk: every sector looks the same, all the way */
        static uint8_t zero[901120]; aga_disk_turbo = 64;
        disk_in = zero; chng = 1; run(3000); CHECK(aga_disk_inserted(&A, 0));
        for (int t = 0; t < 160; t++) { seek(t); CHECK(dma(12800, 1, 0x10000, 4000) && good_sectors(zero, t, 0x10000, 12800) == 11); }
        CHECK(G.retries == 0);
    }
    /* the turn's length: two reads in a row give the same sectors at the same distance */
    idx = 0; seek(20); run(1000); { uint32_t i0 = idx, m0 = ms; run(2000); CHECK(idx - i0 >= 9 && idx - i0 <= 11); (void)m0; }
    aga_disk_turbo = 64;
    /* a new disk; one track with an error that goes away, one that stays for the first try */
    disk_in = adfB; chng = 1; run(3000); CHECK(aga_disk_inserted(&A, 0));
    bad_track = 40; bad_reads = 2; seek(40); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 40, 0x10000, 12800) == 11);
    bad_track = 50; bad_reads = 4; seek(50); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 50, 0x10000, 12800) == 10);
    seek(0); seek(50); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 50, 0x10000, 12800) == 11);     /* the Amiga's own retry reads it again */
    /* a track that is not AmigaDOS: taken as it is, at the first read */
    plain_track = 60; { unsigned r = G.reads; seek(60); CHECK(dma(6000, 0, 0x10000, 4000)); CHECK(G.reads <= r + 2); }
    int f = 0; for (int i = 0; i < 6000 * 16 - 16; i++) { uint16_t w = (uint16_t)(((uint32_t)cw(0x10000 + i / 16 * 2) << 16 | cw(0x10002 + i / 16 * 2)) >> (16 - i % 16)); f += w == 0x4124; }
    CHECK(f >= 6);
    plain_track = -1;
    /* pulled out while the Amiga reads: no hanging, the drive is empty, and goes on with the next disk */
    seek(100); disk_in = 0; chng = 1; dma(12800, 1, 0x10000, 1500); run(3000); CHECK(!aga_disk_inserted(&A, 0) && G.state == GW_NO_DISK);
    disk_in = adfA; run(3000); seek(100); CHECK(dma(12800, 1, 0x10000, 4000) && good_sectors(adfA, 100, 0x10000, 12800) == 11);
    /* writing changes nothing and ends */
    A.adkcon = 0; blk = 0; dsk_write(&A, DSKLEN, 0xc000 | 6000); dsk_write(&A, DSKLEN, 0xc000 | 6000); run(400); CHECK(blk == 1); dsk_write(&A, DSKLEN, 0x4000);
    CHECK(dma(12800, 1, 0x10000, 4000) && good_sectors(adfA, 100, 0x10000, 12800) == 11);
    /* it stops answering, then comes back */
    media_n = 0;
    silent = 1; qp = qn; run(9000); silent = 0; run(9000); CHECK(G.state == GW_DISK && media_n == 0 && aga_disk_inserted(&A, 0));      /* the same disk: the Amiga notices nothing */
    silent = 1; run(9000); disk_in = adfB; chng = 1; silent = 0; run(9000); CHECK(G.state == GW_DISK && media_n == 2);                  /* another one: it does */
    seek(34); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 34, 0x10000, 12800) == 11);
    disk_in = adfA; chng = 1; run(4000); seek(33); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, 33, 0x10000, 12800) == 11);
    /* no drive on the cable; a drive appears; an old firmware */
    d_there = 0; gw_init(&G, &io, bits); io_media(0, 0); run(3000); CHECK(G.state == GW_NO_DRIVE); d_there = 1; run(9000); CHECK(G.state == GW_DISK);
    d_fw = 15; gw_init(&G, &io, bits); run(1000); CHECK(G.state == GW_OLD_FIRMWARE);
    /* tired disks: pulses further and further off */
    d_fw = 22; for (jitter = .3; jitter < .75; jitter += .1) {
        disk_in = 0; chng = 1; gw_init(&G, &io, bits); io_media(0, 0); run(3000); disk_in = adfA; run(3000);
        int g = 0; for (int t = 0; t < 40; t++) { seek(t); dma(12800, 1, 0x10000, 6000); g += good_sectors(adfA, t, 0x10000, 12800); }
        printf("  pulses off by up to %.1f us: %d of 440 sectors, %u reads repeated\n", jitter, g, G.retries);
        CHECK(jitter > .5 || g == 440);
    }
    /* a Greaseweazle F1 cannot read pin 34: disks are found by the index pulses */
    jitter = .25; prbw(0xff); run(4000);
    nopin34 = 1; disk_in = 0; gw_init(&G, &io, bits); io_media(0, 0); run(5000);
    CHECK(G.nopin && G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0) && !d_motor);
    disk_in = adfA; run(5000); CHECK(G.state == GW_DISK && aga_disk_inserted(&A, 0)); prbw(0xff); prbw(0x77);
    for (int t = 0; t < 160; t += 7) { seek(t); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, t, 0x10000, 12800) == 11); }
    run(6000); CHECK(G.state == GW_DISK);                    /* idle: still found */
    disk_in = 0; run(6000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));
    disk_in = adfB; run(5000); seek(21); CHECK(G.state == GW_DISK && dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 21, 0x10000, 12800) == 11);
    disk_in = 0; seek(90); dma(12800, 1, 0x10000, 1500); run(6000); CHECK(G.state == GW_NO_DISK && !aga_disk_inserted(&A, 0));     /* pulled out while reading */
    /* swapped while the Amiga reads nothing, with no empty drive in between: the sectors under the head say so */
    disk_in = adfA; run(4000); CHECK(G.state == GW_DISK); seek(21); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, 21, 0x10000, 12800) == 11);
    {   /* DiskCopy: "insert the source, click": the motor off a while, the disk swapped, and the Amiga reads at once -
           before the F1 can have seen it. What was kept is read anew from the disk */
        seek(0); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, 0, 0x10000, 12800) == 11);
        prbw(0xff); prbw(0xf7); prbw(0xff); run(1200);               /* motor off */
        disk_in = adfB; prbw(0x77);                                  /* swapped, motor on, read */
        seek(0); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 0, 0x10000, 12800) == 11);
        run(9000); prbw(0xff); prbw(0xf7); prbw(0xff); run(1200); disk_in = adfA; run(9000); CHECK(G.state == GW_DISK);
        prbw(0x77); seek(21); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, 21, 0x10000, 12800) == 11);
    }
    prbw(0xff); prbw(0xf7); prbw(0xff); media_n = 0;
    disk_in = adfB; run(9000); CHECK(media_n == 2 && G.state == GW_DISK && aga_disk_inserted(&A, 0));
    prbw(0x77); seek(21); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfB, 21, 0x10000, 12800) == 11);
    run(9000); CHECK(media_n == 2);                           /* the same disk stays the same */
    /* it stops answering, a disk is swapped meanwhile: without pin 34 that counts as a change */
    media_n = 0; silent = 1; qp = qn; run(9000); disk_in = adfA; silent = 0; run(9000);
    CHECK(media_n >= 2 && G.state == GW_DISK);
    seek(33); CHECK(dma(12800, 1, 0x10000, 6000) && good_sectors(adfA, 33, 0x10000, 12800) == 11);
    nopin34 = 0;
    {   /* ---- writing, with pin 34 and without (F1) ---- */
        static uint8_t adfC[901120]; for (unsigned i = 0; i < sizeof adfC; i++) adfC[i] = (uint8_t)(i * 7 + (i >> 9));
        struct gw_io wio = io; wio.send = wsend; wio.wwant = io_wwant; wio.wdone = io_wdone; wio.wprot = io_wprot; wio.tx_room = io_txroom;
        int early;
        aga_disk_live_writable(&A, 0, 1);
        for (int np = 0; np < 2; np++) {
            nopin34 = np; jitter = .25; speed = 1.0;
            prbw(0xff); disk_in = 0; chng = 1; d_wp = 0; gw_init(&G, &wio, bits); io_media(0, 0); run(5000);
            disk_in = adfA; run(5000); CHECK(G.state == GW_DISK); prbw(0xff); prbw(0x77);
            CHECK(!wprot_seen());                                         /* writable: pin 28 says so */
            int wt[] = { 0, 1, 50, 79, 80, 121, 159 };
            for (unsigned k = 0; k < sizeof wt / sizeof *wt; k++) {
                int t = wt[k], before = w_count;
                CHECK(wdma(adfC, t, &early) && !early && w_count == before + 1 && wdone_ok);
                CHECK(track_ok(adfC, t));                                 /* read back: what was written */
            }
            CHECK(track_ok(adfA, 2));
            printf("  %s: %d tracks written (up to %u bytes of flux), read back good\n", np ? "without pin 34" : "with pin 34", w_count, w_max);
            /* the USB side too slow: the firmware ran dry; the Amiga goes on, the track is read again */
            w_status = 5; { unsigned before = G.wfails; CHECK(wdma(adfB, 60, &early) && !early && !wdone_ok && G.wfails == before + 1); } w_status = 0;
            CHECK(track_ok(adfA, 60));
            tx_room = 300; CHECK(wdma(adfC, 61, &early) && !early && wdone_ok && track_ok(adfC, 61)); tx_room = 4096;
            /* a protected disk: the Amiga sees it, nothing is written */
            prbw(0xff); disk_in = 0; chng = 1; run(6000); d_wp = 1; disk_in = adfB; run(6000); prbw(0xff); prbw(0x77);
            CHECK(G.state == GW_DISK && wprot_seen());
            { int before = w_count; CHECK(wdma(adfC, 70, &early) && early && w_count == before); CHECK(track_ok(adfB, 70)); }
            /* the tab closed behind its back: pin 28 before the write says so */
            prbw(0xff); disk_in = 0; chng = 1; run(6000); d_wp = 0; disk_in = adfB; run(6000); prbw(0xff); prbw(0x77); CHECK(!wprot_seen());
            d_wp = 1; { int before = w_count; CHECK(wdma(adfC, 71, &early) && !early && !wdone_ok && w_count == before); }
            CHECK(wprot_seen() && track_ok(adfB, 71));
            d_wp = 0;
            if (np) {    /* DiskCopy's swap on an F1: the drive empty, the new disk in, and the Amiga writes before the F1 has seen it */
                prbw(0xff); disk_in = 0; run(6000); disk_in = adfB; run(6000); CHECK(G.state == GW_DISK && !wprot_seen());   /* the source, writable */
                hang_noidx = 1;                                            /* as the real F1: no index, no end - but for the time given */
                disk_in = 0; run(1500); disk_in = adfA; prbw(0x77);
                wlimit = 30000; { int before = w_count; CHECK(wdma(adfC, 3, &early) && !early && wdone_ok && w_count == before + 1); } wlimit = 8000;
                CHECK(G.state == GW_DISK && track_ok(adfC, 3));
                /* the source protected, swapped for a writable disk at once, the motor on: the tab is read first */
                prbw(0xff); disk_in = 0; run(7000); CHECK(G.state == GW_NO_DISK); d_wp = 1; disk_in = adfB; run(7000); CHECK(G.state == GW_DISK && aga_disk_wprot(&A, 0));
                prbw(0xff); prbw(0xf7); prbw(0xff); run(1200);
                d_wp = 0; disk_in = adfA; prbw(0x77); run(60); CHECK(!wprot_seen());
                { int before = w_count; CHECK(wdma(adfC, 5, &early) && !early && wdone_ok && w_count == before + 1); }
                hang_noidx = 0;
                printf("  a swap seen late: the track went to the new disk\n");
            }
            memset(wr_n, 0, sizeof wr_n);
        }
        nopin34 = 0;
    }
    puts("real floppy drive: ok");
    return 0;
}
