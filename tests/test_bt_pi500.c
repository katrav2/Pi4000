/* Bluetooth as the Pi 500 kernel has it (AGA_PI5): the radio's start with its
 * waits, the tries when it does not answer, switched off in bm-amiga.ini, and
 * one controller only. The real bm_bt.c, pi500_btuart.h and pi500_btstart.h
 * with a made-up radio. SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
static uint32_t uart[8];                                   /* its registers; no answer comes this way */
#include "pi500.h"
#undef  PI500_BT_UART
#define PI500_BT_UART ((uintptr_t)uart)
static uint64_t now_ms(void);
static void spin_us(uint32_t us);
static int tx(const uint8_t *b, int n);
#include "bm_bt_host.c"
#include <assert.h>
#include <stdio.h>
static uint64_t ms = 100000;
static uint64_t now_ms(void) { return ms; }
static void spin_us(uint32_t us) { }
volatile int bm_pad_port1, bm_gpio_joy_mode;
uint32_t bm_pad_setup(uint32_t k, int kind, int first, uint32_t raw, uint16_t *j) { return raw; }
uint32_t bm_pad_map(uint32_t raw, int f, int *u, int *a) { *u = *a = 0; return raw; }
void aga_virtual_joy_set(int p, uint16_t j, int f) { }
void aga_virtual_pad_buttons(int p, uint32_t b) { }
void aga_virtual_pad_auto(int p, int h) { }
void bm_log_ev(int a, int b, int c, uint32_t d) { }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) { return 0; }
int bm_fat_create(const char *d, const char *n, int s, bm_file_t *f) { return 0; }
int bm_dat_dir(void) { return 0; }
void emu68_serial_off(void) { assert(!"the Pi 4's"); }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { assert(!"the Pi 4's"); return 0; }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { assert(!"the Pi 4's"); return 0; }
uint32_t aga_fw_clock(uint32_t c) { assert(!"the Pi 4's"); return 0; }
/* the radio's patch on the card: one piece, then "start it" */
static const uint8_t patch[] = { 0x4c, 0xfc, 5, 0, 0, 0x20, 0, 0xaa, 0x4e, 0xfc, 4, 0xff, 0xff, 0xff, 0xff };
int bm_fat_find(const char *p, bm_file_t *f) { memset(f, 0, sizeof *f); f->size = sizeof patch; return strstr(p, ".hcd") ? 0 : -1; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) { memcpy(d, patch, n); return (int)n; }

static uint64_t off_t_, on_t; static int offs, ons, pins; static uint32_t mcr_on;
void pi500_bt_power(int on) { if (on) { ons++; on_t = ms; mcr_on = uart[N_MCR / 4]; } else { offs++; off_t_ = ms; } }
void pi500_bt_pins(void) { pins++; }
static const uint8_t own[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
const uint8_t *pi500_bt_addr(void) { return own; }

static struct { uint16_t op; uint8_t p[40]; uint64_t t; uint32_t mcr; } said_[256]; static int sn;
static int silent;
static int tx(const uint8_t *b, int n)
{
    if (b[0] == 2) { acl_credits++; return 0; }
    assert(sn < 256);
    said_[sn].op = (uint16_t)(b[1] | b[2] << 8); said_[sn].t = ms; said_[sn].mcr = uart[N_MCR / 4]; memcpy(said_[sn++].p, b + 4, b[3] < 40 ? b[3] : 40);
    return 0;
}
static int count(uint16_t op) { int k = 0; for (int i = 0; i < sn; i++) k += said_[i].op == op; return k; }
static int nth(uint16_t op, int k) { for (int i = 0; i < sn; i++) if (said_[i].op == op && !k--) return i; assert(!"not sent"); return 0; }
static void ev(uint8_t code, const uint8_t *p, int n) { uint8_t e[260] = { code, (uint8_t)n }; memcpy(e + 2, p, (size_t)n); on_event(e, n + 2); }
static void run(int t)
{
    for (; t > 0; t -= 10) {
        ms += 10; bt_step();
        if (!cmd_wait || silent) continue;
        uint16_t op = cmd_wait; uint8_t s[4] = { 0, 1, (uint8_t)op, (uint8_t)(op >> 8) }, c[12] = { 1, (uint8_t)op, (uint8_t)(op >> 8), 0 };
        if (op == 0x1001) { c[10] = 0x19; c[11] = 0x61; }                /* BCM4345C0 */
        if (op == 0x0405 || op == 0x0406 || op == 0x0409 || op == 0x040a || op == 0x0411 || op == 0x0413 || op == 0x0419) ev(0x0f, s, 4); else ev(0x0e, c, 12);
    }
}
static void again_from_start(void) { st = ST_IDLE; retries = 0; offs = ons = pins = sn = 0; cmd_wait = 0; cmd_done = 0; }
static const uint8_t A[6] = { 1, 2, 3, 4, 5, 6 }, B[6] = { 9, 8, 7, 6, 5, 4 };
static void calls(const uint8_t *a) { uint8_t p[10] = { 0 }; memcpy(p, a, 6); p[9] = 1; ev(4, p, 10); run(50); }
static void complete(const uint8_t *a, int h) { uint8_t p[11] = { 0, (uint8_t)h, 0 }; memcpy(p + 3, a, 6); p[9] = 1; ev(3, p, 11); run(50); }
static void status(const char *want) { char t[80]; bm_bt_status(t, 1); if (strcmp(t, want)) { fprintf(stderr, "the menu says \"%s\", expected \"%s\"\n", t, want); assert(0); } }
static void pick(const uint8_t *a, int le)
{
    memset(&found[0], 0, sizeof found[0]); memcpy(found[0].addr, a, 6); strcpy(found[0].name, "Other"); found[0].le = (uint8_t)le; nfound = 1;
    req_pair = 0; bm_bt_menu_service(); run(50);
}

int main(void)
{
    uart[N_LSR / 4] = 0x60;                                /* nothing to read, all sent */
    /* bluetooth=off: the radio is not touched */
    bm_bt_enable = 0; run(30000); assert(!offs && !ons && !pins && !sn); status("off"); bm_bt_enable = 1;
    /* v1.98: switched on in the menu long after power-on: at once */
    run(1500); assert(offs == 1 && ons == 1); run(5000); assert(st == ST_READY); again_from_start(); boot_t = 0;

    /* the start: off and on, RTS off meanwhile, and the waits */
    run(11000); assert(!offs); run(4000); assert(offs == 1 && ons == 1 && on_t - off_t_ >= 500 && !(mcr_on & 2));
    run(5000); assert(st == ST_READY); status("ready"); assert(!strcmp(chip, "BCM4345C0"));
    assert(count(0x0c03) == 2 && count(0xfc18) == 2 && count(0xfc4c) == 1 && count(0xfc4e) == 1);
    int r1 = nth(0x0c03, 0), r2 = nth(0x0c03, 1);
    assert(said_[r1].t - on_t >= 250 && said_[r1].mcr == 0x23);          /* flow control on */
    assert(said_[r1 + 1].op == 0x1001 && said_[r1 + 1].t - said_[r1].t >= 100);
    assert(said_[r2 + 1].op == 0xfc18 && said_[r2 + 1].t - said_[r2].t >= 100);
    assert(uart[N_DATA / 4] == 6 && !uart[N_IER / 4] && uart[N_LCR / 4] == 3);     /* 1000000 baud */
    assert(!memcmp(said_[nth(0xfc01, 0)].p, own, 6) && nth(0xfc01, 0) < nth(0x1009, 0));

    /* one controller */
    nkeys = 2; memset(keys, 0, sizeof keys); memcpy(keys[0].addr, A, 6); strcpy(keys[0].name, "Pad"); memcpy(keys[1].addr, B, 6); strcpy(keys[1].name, "Other");
    sn = 0; calls(A); complete(A, 11); assert(count(0x0409) == 1); status("connected: Pad");
    conns[0].hello = 1;
    sn = 0; calls(B); assert(!count(0x0409) && count(0x040a) == 1 && said_[nth(0x040a, 0)].p[6] == 0x0d); status("only one controller");
    run(5000); status("connected: Pad");
    sn = 0; pick(B, 0); assert(!count(0x0405)); status("only one controller"); run(5000);
    pick(B, 1); status("only one controller"); run(5000); assert(conn_by_addr(A) && conns[0].handle == 11 && !conns[0].le);
    /* one is just calling, another is picked: said as well */
    conns[0].used = 0; conn_new(A); pick(B, 0); status("only one controller"); run(5000);
    /* the place is free again */
    conns[0].used = 0; sn = 0; pick(B, 0); assert(count(0x0405) == 1); conns[0].used = 0;

    /* v1.98: off in the menu: hung up, the page scan off, one that was just connecting too; on: the page scan is back */
    sn = 0; calls(A); complete(A, 11); conns[0].hello = 1; sn = 0; bm_bt_enable = 0; run(500);
    assert(count(0x0406) == 1 && said_[nth(0x0406, 0)].p[0] == 11 && said_[nth(0x0c1a, 0)].p[0] == 0); status("off");
    { uint8_t d[4] = { 0, 11, 0, 0x16 }; ev(5, d, 4); } assert(!conns[0].used);
    sn = 0; bm_bt_scan(); run(3000); assert(!sn && !scanning && !bm_bt_ready());
    conn_new(A); complete(A, 12); run(1100); assert(count(0x0406) >= 1 && said_[nth(0x0406, 0)].p[0] == 12); conns[0].used = 0;
    conn_new(B); conns[0].outgoing = 1; sn = 0; run(1100); assert(count(0x0408) >= 1 && !memcmp(said_[nth(0x0408, 0)].p, B, 6)); conns[0].used = 0;
    run(1500); sn = 0; bm_bt_enable = 1; run(100); assert(count(0x0c1a) == 1 && said_[nth(0x0c1a, 0)].p[0] == 2); status("ready");
    bm_bt_scan(); run(100); assert(scanning && count(0x0401) == 1); sn = 0; bm_bt_enable = 0; run(100); assert(!scanning && count(0x0402) == 1);
    bm_bt_enable = 1; run(100);

    /* a controller that was sending stops: ask the radio, then clear the UART */
    conn_new(A); conns[0].handle = 11; conns[0].hello = 1; conns[0].reports = 1; run(20); sn = 0; uart[N_FCR / 4] = 0;
    run(900); rx_total++; run(900); assert(!count(0x1009)); run(300); assert(count(0x1009) == 1 && !uart[N_FCR / 4]);
    run(1500); assert(uart[N_FCR / 4] == 3 && uart[N_MCR / 4] == 0x23);

    /* no answer: four tries, each from power-on */
    again_from_start(); silent = 1; run(30000);
    assert(st == ST_FAIL && offs == 4 && ons == 4 && sn == 4);
    assert(said_[0].op == 0x0c03 && said_[1].op == 0x0c03 && said_[2].op == 0x0c03 && said_[3].op == 0x1001);
    assert(said_[0].mcr == 0x23 && said_[1].mcr == 0x23 && said_[2].mcr == 0x03 && said_[3].mcr == 0x23);
    status("no version");                                  /* the last try asks for it at once */
    puts("Bluetooth on the Pi 500: ok");
    return 0;
}
