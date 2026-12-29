/* Pi4000 v1.85: the real bm_bt.c on the PC, its UART a socket (H4). bench.py is
 * the other end. fd argv[1]: the radio; fd argv[2]: what the menu does, one
 * letter a line; the file argv[3]: amiga/dat/bluetooth.txt. GPL-2.0-only */
#include <stdint.h>
static uint64_t now_ms(void);
static int tx(const uint8_t *b, int n);
#include "bm_bt_host.c"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
static int radio, menu; static const char *file;
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u; }
static int tx(const uint8_t *b, int n) { return write(radio, b, n) == n ? 0 : -1; }
volatile int bm_pad_port1, bm_gpio_joy_mode;
static uint32_t R; static uint16_t J;
uint32_t bm_pad_setup(uint32_t k, int kind, int first, uint32_t raw, uint16_t *j) { R = raw; J = *j; printf("PAD %x %04x\n", R, J); return raw; }
uint32_t bm_pad_map(uint32_t raw, int f, int *u, int *a) { *u = *a = 0; return raw; }
void aga_virtual_joy_set(int p, uint16_t j, int f) { }
void aga_virtual_pad_buttons(int p, uint32_t b) { }
void aga_virtual_pad_auto(int p, int h) { }
void bm_log_ev(int a, int b, int c, uint32_t d) { }
int bm_dat_dir(void) { return 0; }
void emu68_serial_off(void) { }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { return 0; }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { return 0; }
uint32_t aga_fw_clock(uint32_t c) { return 0; }
int bm_fat_find(const char *p, bm_file_t *f) { FILE *h = fopen(file, "rb"); if (!h) return -1; memset(f, 0, sizeof *f); fseek(h, 0, SEEK_END); f->size = ftell(h); fclose(h); return 0; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) { FILE *h = fopen(file, "rb"); int k = fread(d, 1, n, h); fclose(h); return k; }
int bm_fat_create(const char *d, const char *n, int s, bm_file_t *f) { return 0; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) { FILE *h = fopen(file, "wb"); fwrite(d, 1, n, h); fclose(h); return 0; }

int main(int c, char **v)
{
    setvbuf(stdout, 0, _IOLBF, 0);
    radio = atoi(v[1]); menu = atoi(v[2]); file = v[3];
    fcntl(menu, F_SETFL, O_NONBLOCK);
    keys_load();
    st = ST_CONFIG; st_t = now_ms();
    char was[80] = "";
    for (;;) {
        struct pollfd p = { radio, POLLIN };
        if (poll(&p, 1, 2) > 0) { uint8_t b[512]; int n = read(radio, b, sizeof b); if (n <= 0) return 0; for (int i = 0; i < n; i++) rx_byte(b[i]); }
        bt_step(); if (pad_shown) pad_out();
        char s[80]; bm_bt_status(s, 1);
        if (strcmp(s, was)) printf("STATUS %s\n", strcpy(was, s));
        char m;
        while (read(menu, &m, 1) == 1) {
            if (m == 's') bm_bt_scan();
            if (m >= '0' && m <= '3') bm_bt_pair(m - '0');
            if (m == 'f') bm_bt_forget();
            if (m == 'b') bm_bt_enable = !bm_bt_enable;
            if (m == 'l') { for (int i = 0; i < nfound; i++) printf("FOUND %d %s\n", i, bm_bt_found_name(i)); printf("LISTED %d scanning %d paired %d pads %d scan %d\n", nfound, scanning, nkeys, bm_bt_pads(), le_scan); }
            if (m == 'q') return 0;
        }
    }
}
