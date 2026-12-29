/* v1.95 (issue #66): a copy from the network onto the SD card. The real
 * bm_wlan.c with a made-up chip, a server that sends at most 64 KB ahead of the
 * confirmations, and a card that takes 2.5 ms for every 16 KB. While the card
 * writes, the frames are fetched and put aside: faster, none lost, none out of
 * order - also when the card is used from inside the network's own code.
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdio.h>
static uint64_t T = 1000000;
static uint64_t us_now(void) { return T += 1; }
static int cmd53(int fn, int write, uint32_t addr, int incr, uint8_t *buf, uint32_t len);
static int cmd52(int fn, int write, uint32_t addr, uint8_t in, uint8_t *out) { if (out) *out = 0; return 0; }
#include "bm_wlan_host.c"
#include <stdarg.h>
#include <stdlib.h>
#include <assert.h>
void kprintf(const char *f, ...) { }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { return 0; }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { return 0; }
uint32_t get_clock_rate(uint32_t c) { return 200000000; }
int bm_osd_lang_en(void) { return 1; }
int bm_fat_find(const char *p, bm_file_t *f) { return -1; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) { return -1; }
void bm_net_link(int up) { }

#define MSS 1448u
#define WIN 65536u
static uint32_t sent, acked, got, lost_order, unsaved, tail, most_aside, nested, wrong;
static uint64_t air, ack_at[4096]; static uint32_t ack_v[4096], ar, aw;       /* confirmations on their way */
static uint64_t in_at[256]; static uint32_t in_seq[256]; static uint32_t ir, iw;    /* frames in the chip or on the air */
static uint8_t room = 20; static int fetch_, inside_, in_sd;
static void server(void)
{
    while (ar != aw && ack_at[ar % 4096] <= T) acked = ack_v[ar++ % 4096];
    while (sent + MSS - acked <= WIN && iw - ir < 256) {
        if (air < T + 700) air = T + 700;                       /* half the way there */
        air += 190;                                             /* 7.6 MB/s on the air */
        in_at[iw % 256] = air; in_seq[iw % 256] = sent; iw++; sent += MSS;
    }
}
static int cmd53(int fn, int write, uint32_t addr, int incr, uint8_t *buf, uint32_t len)
{
    static uint8_t cur[2112];
    T += 20 + len / 14; server();
    int any = ir != iw && in_at[ir % 256] <= T;
    if (fn == 1) { memset(buf, 0, len); if (!write && any) put32(buf, I_HMB_FRAME); return 0; }
    if (write) { room = (uint8_t)(buf[4] + 21); return 0; }
    if (len == 64) {
        memset(cur, 0, sizeof cur);
        if (any) {
            uint32_t l = 12 + 4 + 60 + MSS;
            put16(cur, l); put16(cur + 2, ~l & 0xffff); put32(cur + 4, 2u << 8 | 12u << 24); put32(cur + 8, (uint32_t)room << 8);
            cur[12] = 0x20; cur[16] = 2; cur[28] = 8; put32(cur + 40, in_seq[ir++ % 256]);
        }
        memcpy(buf, cur, 64); return 0;
    }
    memcpy(buf, cur + 64, len < 2048 ? len : 2048); return 0;
}
static void card(uint32_t us)                                  /* as bm_sd_emmc2.h waits */
{
    if (in_sd) { wrong++; return; }                             /* the lock is held: this would hang */
    in_sd = 1;
    uint64_t end = T + us;
    while (T < end) { uint64_t t = T; if (fetch_) bm_wlan_meanwhile(); if (T - t > 4) end += (T - t) / 2; T += 3; if (as_wr - as_rd > most_aside) most_aside = as_wr - as_rd; }
    in_sd = 0;
}
static void rx(const uint8_t *e, uint32_t n)
{
    uint32_t s = get32(e + 24);
    if (s != got) lost_order++;
    got = s + MSS; unsaved += MSS; T += 15;
    if (inside_ && unsaved >= 16384) { nested++; unsaved -= 16384; card(2500); if (get32(e + 24) != s) wrong++; }   /* as the share does */
    if ((++tail & 1) == 0) { static uint8_t a[60]; bm_wlan_tx(a, 60); ack_at[aw % 4096] = T + 800; ack_v[aw++ % 4096] = got; }
}
static double copy(int fetch, int inside)
{
    static core_t sd = { 0x829, 0, 0x18002000u, 0 };
    c_sdio = &sd; st = S_RUN; w_state = BM_WLAN_CONNECTED; link_up = keyed = 1; events_ok = 1; eth_rx = rx; service_core = this_core();
    tx_seq = 0; tx_max = room = 20; wake_due = wake_out = wake_ok = 0; as_rd = as_wr = 0; as_again = 0; fc_reset();
    sent = acked = got = lost_order = unsaved = tail = most_aside = nested = wrong = 0; ar = aw = ir = iw = 0; air = T; fetch_ = fetch; inside_ = inside;
    uint64_t t = T;
    while (T - t < 10000000 && st == S_RUN) { bm_wlan_service(); if (!inside && unsaved >= 16384) { unsaved -= 16384; card(2500); } T += 60; server(); }
    double r = got / 1e6 / ((T - t) / 1e6);
    printf("  %s, card used %s: %.2f MB/s, most put aside %u, out of order %u\n", fetch ? "fetched meanwhile" : "not fetched      ", inside ? "inside the network code" : "after it", r, most_aside, lost_order);
    assert(st == S_RUN && !lost_order && !wrong && (!inside || nested > 100));
    return r;
}
int main(void)
{
    double a = copy(0, 0), b = copy(1, 0), c = copy(0, 1), d = copy(1, 1);
    assert(b > a * 1.1 && d > c * 1.1);
    /* full: no more than there is room for, and nothing lost */
    assert(most_aside <= ASIDE);
    /* switched off with frames put aside: forgotten; other states and cores: nothing is fetched */
    as_wr = as_rd + 3; power_off(); assert(!AS_ANY);
    ir = 0; iw = 5; in_at[0] = 0; st = S_IDLE; T += 10000; bm_wlan_meanwhile(); assert(!AS_ANY);
    st = S_RUN; w_state = BM_WLAN_CONNECTED; service_core ^= 1; T += 10000; bm_wlan_meanwhile(); assert(!AS_ANY && ir == 0);
    puts("PASSED");
    return 0;
}
