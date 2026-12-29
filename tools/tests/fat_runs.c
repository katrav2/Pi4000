/* Pi4000 v1.96: FAT32 chains are freed a FAT sector at a time and read in runs
 * of clusters. Files in many pieces, written in turns, cut, deleted, read at any
 * place, against a copy in memory; then fsck must find nothing at all (both
 * copies of the FAT alike, no lost clusters). Also: a delete needs few writes.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bm_fat.h"
static FILE *img; static long wr, rd;
int bm_sd_read(uint32_t l, uint32_t n, void *b) { rd++; if (n > 128) exit(9); fseeko(img, (off_t)l * 512, SEEK_SET); return fread(b, 512, n, img) == n ? 0 : -1; }
int bm_sd_write(uint32_t l, uint32_t n, const void *b) { wr++; fseeko(img, (off_t)l * 512, SEEK_SET); return fwrite(b, 512, n, img) == n ? 0 : -1; }
int bm_sd_write_hold(uint32_t l, uint32_t n, const void *b) { return bm_sd_write(l, n, b); }
uint32_t bm_sd_sectors(void) { return 0; }
#define N 12
#define MAX 700000u
static uint8_t *mem[N], tmp[MAX]; static uint32_t len[N]; static int there[N];
#define CHK(x) do { if (!(x)) { printf("line %d, round %d file %d\n", __LINE__, round, i); return 1; } } while (0)
int main(int c, char **v)
{
    img = fopen(v[1], "r+b"); srand(c > 2 ? atoi(v[2]) : 1);
    int round = 0, i = 0;
    CHK(!bm_fat_mount(1));
    for (i = 0; i < N; i++) mem[i] = malloc(MAX);
    for (round = 0; round < 1500; round++) {
        bm_file_t f; char nm[16], p[20];
        i = rand() % N; snprintf(nm, sizeof nm, "file%d.bin", i); snprintf(p, sizeof p, "%s", nm);
        if (!there[i]) { CHK(!bm_fat_create("", nm, 0, &f)); there[i] = 1; len[i] = 0; continue; }
        CHK(!bm_fat_find(p, &f)); CHK(f.size == len[i]);
        int what = rand() % 10;
        if (what < 5) {                                       /* longer, by a piece */
            uint32_t n = 1 + (uint32_t)rand() % (rand() % 4 ? 5000 : 60000);
            if (len[i] + n > MAX) n = MAX - len[i];
            for (uint32_t k = 0; k < n; k++) mem[i][len[i] + k] = (uint8_t)rand();
            if (n) CHK(!bm_fat_write_at(&f, len[i], mem[i] + len[i], n));
            len[i] += n;
        } else if (what < 8) {                                /* read anywhere */
            uint32_t at = len[i] ? (uint32_t)rand() % len[i] : 0, n = 1 + (uint32_t)rand() % MAX;
            if (rand() & 1) at &= ~511u;
            int g = bm_fat_read_at(&f, at, tmp, n);
            CHK(g == (int)(n > len[i] - at ? len[i] - at : n));
            CHK(!memcmp(tmp, mem[i] + at, (size_t)g));
        } else if (what == 8 && len[i]) {                     /* shorter */
            len[i] = (uint32_t)rand() % len[i];
            CHK(!bm_fat_truncate(&f, len[i]));
        } else if (what == 9) {
            CHK(!bm_fat_delete(p));
            there[i] = 0;
        }
    }
    for (i = 0; i < N; i++) if (there[i]) {
        bm_file_t f; char p[20]; snprintf(p, sizeof p, "file%d.bin", i);
        CHK(!bm_fat_find(p, &f) && f.size == len[i] && bm_fat_read_at(&f, 0, tmp, MAX) == (int)len[i] && !memcmp(tmp, mem[i], len[i]));
    }
    {   /* one large file in one go: gone with a few writes, not two for every cluster */
        bm_file_t f; long w; i = 99;
        CHK(!bm_fat_create("", "large.bin", 0, &f));
        for (int k = 0; k < 9; k++) CHK(!bm_fat_write_at(&f, (uint32_t)k * MAX, mem[0], MAX));
        w = wr; CHK(!bm_fat_delete("large.bin"));
        if (wr - w > 300) { printf("deleting takes %ld writes\n", wr - w); return 1; }
    }
    uint64_t all, fr; CHK(!bm_fat_space(&all, &fr));
    bm_fat_mount(1); { uint64_t a2, f2; CHK(!bm_fat_space(&a2, &f2) && a2 == all && f2 == fr); }   /* counted anew: the same */
    fclose(img); printf("ok %llu\n", (unsigned long long)fr);
    return 0;
}
