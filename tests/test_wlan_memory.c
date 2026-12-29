/* Pi4000: the WLAN firmware (536 KB) is on the card, but the kernel has no
 * memory for it. That has to be told apart from a file that is not there. The
 * real fw_load of bm_wlan.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static size_t room;
static void *low_malloc(size_t n) { return n > room ? 0 : malloc(n); }
static uint64_t us_now(void) { return 0; }
static int cmd53(int fn, int write, uint32_t addr, int incr, uint8_t *buf, uint32_t len) { return -1; }
static int cmd52(int fn, int write, uint32_t addr, uint8_t in, uint8_t *out) { return -1; }
#define malloc low_malloc
#include "bm_wlan_host.c"
#undef malloc
#include <stdarg.h>
static char said[400]; static int there = 1, bad;
void kprintf(const char *f, ...) { va_list v; va_start(v, f); vsnprintf(said, sizeof said, f, v); va_end(v); }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { return 0; }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { return 0; }
uint32_t get_clock_rate(uint32_t c) { return 200000000; }
int bm_osd_lang_en(void) { return 1; }
int bm_fat_find(const char *p, bm_file_t *f) { if (!there || strcmp(p, "amiga/wlan/43455.bin")) return -1; memset(f, 0, sizeof *f); f->size = 548000; return 0; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) { memset(d, 0x11, n); return (int)n; }
void bm_net_link(int up) { }
static void check(const char *what, int ok) { printf("  %s %s\n", ok ? "ok    " : "FAILED", what); bad += !ok; }
int main(void)
{
    uint32_t n = 0;
    room = 1u << 20;
    uint8_t *b = fw_load("43455", "bin", &n, 0);
    check("enough memory: loaded", b && n == 548000 && b[n - 1] == 0x11 && !fw_nomem);
    free(b);
    room = 297u << 10;
    check("297 KB free: not loaded, and the reason is the memory", !fw_load("43455", "bin", &n, 0) && fw_nomem && strstr(said, "43455.bin: no memory for its 536 KB"));
    there = 0;
    check("no such file: not the memory", !fw_load("43455", "bin", &n, 0) && !fw_nomem);
    printf("%s\n", bad ? "FAILED" : "PASSED");
    return bad != 0;
}
