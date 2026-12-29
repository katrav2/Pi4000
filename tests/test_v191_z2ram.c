/* Pi4000 v1.91 (issue #63): code in the Zorro II card. Emu68 reads code below
 * 16 MB through a cache of its own; the card's memory is mapped, so the 68k
 * writes past that cache. Changed code has to be seen at once.
 * The real machine/Emu68/src/cache.c. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/mman.h>
typedef struct { uint64_t hi, lo; } uint128_t;
enum CacheType { ICACHE, DCACHE };
#define CACHE_SET_COUNT 128
#define CACHE_WAY_COUNT 8
#define kprintf(...) ((void)0)
static void *tlsf;
static void *tlsf_malloc(void *h, size_t n) { (void)h; return calloc(1, n); }
void cache_invalidate_all(enum CacheType type);
uint8_t cache_read_8(enum CacheType type, uint32_t address);
uint16_t cache_read_16(enum CacheType type, uint32_t address);
uint32_t cache_read_32(enum CacheType type, uint32_t address);
uint64_t cache_read_64(enum CacheType type, uint32_t address);
#include "cache_host.c"
uint8_t * volatile aga_code_chip; volatile uint32_t aga_code_chip_size, bm_z2ram_code;
int main(void)
{
    uint8_t *m = mmap((void *)0x200000, 8u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (uint8_t *)0x200000) { printf("skipped: 0x200000 is taken here\n"); return 0; }
    int bad = 0;
    cache_setup();
    bm_z2ram_code = 0x200000;
    static const uint32_t at[] = { 0x200000, 0x345670, 0x9ffff0 };
    for (int k = 0; k < 3; k++)
        for (int v = 1; v < 4; v++) {
            for (int i = 0; i < 16; i++) m[at[k] - 0x200000 + i] = (uint8_t)(v * 16 + i);
            const uint8_t *q = (const uint8_t *)(uintptr_t)at[k];
            bad += cache_read_8(ICACHE, at[k] + 15) != q[15];
            bad += cache_read_16(ICACHE, at[k] + 2) != *(const uint16_t *)(q + 2);
            bad += cache_read_32(ICACHE, at[k] + 4) != *(const uint32_t *)(q + 4);
            bad += cache_read_64(ICACHE, at[k] + 8) != *(const uint64_t *)(q + 8);
        }
    printf("%s\n", bad ? "FAILED: old code" : "ok");
    return bad != 0;
}
