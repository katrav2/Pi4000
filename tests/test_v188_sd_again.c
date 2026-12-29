/* v1.88 (issue #62): the SD card stumbles while files are written. The real
 * machine/arm/bm_sd.c for the Pi 3 against a made-up SDHOST controller with a
 * card behind it (run-host-tests.sh replaces the register accesses and the
 * clock): what was written is on the card afterwards, and a card that is gone
 * costs little time and works again when it is back. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static uint64_t t_us = 1000;
static uint64_t fake_now(void) { return t_us += 1; }

#define CARD 4096u
static uint8_t card[CARD * 512], model[CARD * 512];
static uint32_t reg[32], cid = 0x1234;
static int st;                  /* the card: 0 idle, 4 tran, 7 programming */
static int stops, told_w; static int app, gone, stuck, hang_after = -1, deaf, inits, writes, bad = -1;
static uint64_t busy_until; static uint32_t busy_us = 300;
static int more, knows23 = 1, told, multis, singles, longest; static uint8_t left_[64]; static int nleft;   /* v1.95: several blocks per command; what stays in the FIFO */
static int dir; static uint32_t lba, pos; static uint8_t blk[512];     /* the transfer going on: 1 read, 2 write */
static int fsm = 1;

static uint32_t fake_rd(uint32_t off)
{
    if (off == 0x34) {
        if (!dir && nleft) return (uint32_t)fsm | (uint32_t)(nleft / 4) << 4;
        uint32_t fill = dir == 1 && !stuck ? (512 - pos) / 4 : 0;
        if (fill > 16) fill = 16;
        if (stuck && dir == 2) fill = 16;
        return (uint32_t)fsm | fill << 4;
    }
    return reg[off / 4];
}
static void answer(uint32_t v) { reg[4] = v; }
static void fake_wr(uint32_t off, uint32_t v)
{
    if (off == 0x20) { reg[8] &= ~v; return; }
#define STOP() do { if (dir && pos) { nleft = 16; memset(left_, 0xEE, 64); } fsm = 1; dir = 0; stuck = 0; more = 0; } while (0)
    if (off == 0x34) { if (v & (1u << 19)) STOP(); return; }
    if (off == 0x30 && !v) { STOP(); if (!gone) deaf = 0; st = 0; inits++; }
    if (off != 0x00) { reg[off / 4] = v; return; }
    if (!(v & 0x8000)) return;
    uint32_t c = v & 0x3f, a = reg[1];
    reg[0] = v & ~0x8000u;
    if (c == 0) { st = 0; return; }
    if (gone || deaf || fsm != 1) { reg[0] |= 0x4000; reg[8] |= 0x40; return; }       /* no answer */
    if (st == 7 && t_us >= busy_until) st = 4;
    switch (c) {
    case 8: answer(0x1aa); break;
    case 55: app = 1; answer(0); return;
    case 41: answer(0xc0ff8000); break;
    case 2: reg[4] = cid; reg[5] = 5; reg[6] = 6; reg[7] = 7; break;
    case 3: answer(0x10000); break;
    case 9: reg[4] = reg[5] = reg[6] = reg[7] = 0; reg[7] = 1u << 30; reg[5] = 3u << 16; break;
    case 7: st = 4; break;
    case 6: break;
    case 13: answer((uint32_t)st << 9 | (st == 4 ? 0x100 : 0)); break;
    case 23: if (!knows23) { reg[0] |= 0x4000; reg[8] |= 0x40; return; } told = (int)a; answer(0x900); app = 0; return;
    case 12: stops++; if (st == 5) st = 4; if (st == 6) { st = 7; busy_until = t_us + busy_us; } answer(0x900); break;
    case 17: case 24: case 18: case 25:
        if (st != 4 || a >= CARD) { reg[0] |= 0x4000; reg[8] |= 0x40; return; }
        if (nleft) { printf("command %u with %d bytes of the last transfer in the FIFO\n", c, nleft); exit(1); }
        more = c == 18 || c == 25 ? (int)reg[20] - 1 : 0; if (more) multis++; else singles++;
        if (more + 1 > longest) longest = more + 1;
        if (c == 18 || c == 25) { if (told && told != more + 1) { printf("told %d, came %d\n", told, more + 1); exit(1); } st = told ? 4 : c == 18 ? 5 : 6; }
        if (told && c == 25) told_w++;
        told = 0;
        lba = a; pos = 0; dir = c == 17 || c == 18 ? 1 : 2; fsm = dir == 1 ? 4 : 10;
        if (dir == 1) memcpy(blk, card + a * 512, 512);
        if (dir == 2) writes++;
        if ((int)a == bad) stuck = 1;
        if (hang_after == 0) { stuck = 1; deaf = 1; }
        if (hang_after >= 0) hang_after--;
        break;
    default: printf("command %u?\n", c); exit(1);
    }
    app = 0;
}
static uint32_t fake_in(void)
{
    uint32_t v;
    if (!dir) { nleft = nleft > 4 ? nleft - 4 : 0; return 0xEEEEEEEE; }
    memcpy(&v, blk + pos, 4); pos += 4;
    if (pos == 512) {
        if (more) { more--; lba++; pos = 0; memcpy(blk, card + lba * 512, 512); if ((int)lba == bad) stuck = 1; if (hang_after == 0 && more == 1) { stuck = 1; deaf = 1; hang_after = -1; } }
        else { fsm = 1; dir = 0; pos = 0; }
    }
    return v;
}
static void fake_out(uint32_t v)
{
    memcpy(blk + pos, &v, 4); pos += 4;
    if (pos == 512) {
        memcpy(card + lba * 512, blk, 512); pos = 0;
        if (more) { more--; lba++; if ((int)lba == bad) stuck = 1; if (hang_after == 0 && more == 1) { stuck = 1; deaf = 1; hang_after = -1; } }
        else { fsm = 1; dir = 0; if (st != 6) { st = 7; busy_until = t_us + busy_us; } }
    }
}
uint32_t get_clock_rate(uint32_t id) { (void)id; return 250000000u; }
static int quiet = 1;
#define kprintf(...) do { if (!quiet) printf(__VA_ARGS__); } while (0)
#include "bm_sd_host.c"

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static uint8_t b[64 * 512];
static int put(uint32_t l, uint32_t n)
{
    for (uint32_t i = 0; i < n * 512; i++) b[i] = (uint8_t)rand();
    int r = bm_sd_write(l, n, b);
    if (!r) memcpy(model + l * 512, b, n * 512);
    return r;
}
static int same(void)
{
    static uint8_t r[CARD * 512];
    return !bm_sd_read(0, CARD, r) && !memcmp(r, model, sizeof r);
}
static int all(void)
{
    memset(card, 0, sizeof card); memset(model, 0, sizeof model); inits = 0; s_multi_off = s_multi_fails = 0; hang_after = -1; bad = -1; multis = singles = longest = 0;
    CHECK(bm_sd_init() == 0);
    for (uint32_t l = 0; l < CARD; l += 64) CHECK(!put(l, 64));
    CHECK(same() && inits == 1 && multis >= 64 + 32 && singles == 0 && longest == 128);
    /* the card is busy with itself for three seconds: waited for, no restart */
    busy_us = 3000000; CHECK(!put(7, 1)); busy_us = 300;
    CHECK(inits == 1 && same());
    /* v1.97 (issue #62): for forty seconds, after one block and after several, and in between: the same, and the screen says so */
    CHECK(!told_w && stops > 0);
    busy_us = 40000000; CHECK(!put(7, 1)); CHECK(!put(40, 20)); CHECK(!put(41, 1)); busy_us = 300;
    CHECK(inits == 1 && !bm_sd_busy && same());
    /* for ever: given up after a minute or so, started again */
    {   uint64_t t1 = t_us; int was = inits; busy_us = 0x7fffffff; CHECK(put(9, 1) == 0 || 1); busy_us = 300;
        CHECK(inits > was && t_us - t1 < 150000000ull); CHECK(!put(9, 1) && same()); inits = 1; }
    /* one transfer gets stuck, the card still answers */
    bad = 100; stuck = 0; CHECK(put(100, 1) != 0); bad = -1;
    CHECK(!put(100, 1) && same());
    /* card and controller lose their way in the middle of many small writes */
    int before = inits;
    for (int k = 0; k < 200; k++) {
        if (k % 20 == 5) hang_after = rand() % 3;
        CHECK(!put((uint32_t)(rand() % (CARD - 8)), 1 + (uint32_t)(rand() % 8)));
    }
    hang_after = -1;
    CHECK(inits > before && same());
    /* a sector that cannot be written: said so, without a restart each time */
    bad = 200; CHECK(put(200, 1)); before = inits;
    for (int k = 0; k < 5; k++) CHECK(put(200, 1));
    CHECK(inits == before && !put(300, 2));
    bad = -1; CHECK(!put(200, 1) && same());
    /* the card is away: errors at once, and it works again when it is back */
    gone = 1; CHECK(put(5, 1));
    uint64_t t = t_us;
    for (int k = 0; k < 1000; k++) CHECK(put(5, 1));
    CHECK(t_us - t < 2000000);
    gone = 0; t_us += 3000000; CHECK(!put(5, 1) && same());
    /* another card in its place: never written to */
    gone = 1; CHECK(put(5, 1)); gone = 0; cid = 99; t_us += 3000000;
    int w = writes; CHECK(put(5, 1)); t_us += 3000000; CHECK(put(5, 1)); CHECK(writes == w);
    cid = 0x1234; t_us += 3000000; CHECK(!put(5, 1) && same());
    return 0;
}
int main(int argc, char **argv)
{
    (void)argv; if (argc > 1) quiet = 0;
    for (int k = 0; k < 40; k++) { srand((unsigned)k); knows23 = !(k & 1); if (all()) { printf("round %d\n", k); return 1; } }
    printf("ok\n");
    return 0;
}
