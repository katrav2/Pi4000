/* v1.94: F11 -> System -> Log. The real bm_log_service (bm_log.c) with a card
 * in memory: switched on and off while running, never touched, a file that is
 * left alone, deleted meanwhile; and the note in bm-amiga.ini.
 * SPDX-License-Identifier: MIT */
#include "bm_cfg_host.c"
#include <assert.h>
#include <stdio.h>
#define BM_LOG_AUTO 0
#define TXT_CAP (1024u * 1024u)
#undef BM_VERSION
#define BM_VERSION "test"
static uint64_t now; static uint64_t cnt(void) { return now; } static uint64_t frq(void) { return 1000; }
static uint64_t t0; static volatile int log_on; static char *txt; static uint32_t txt_len; static int full;
static void put(const char *s) { if (!full && txt) { strcpy(txt + txt_len, s); txt_len += (uint32_t)strlen(s); } }
static int secs; static void drain(void) {} static void second_line(void) { char b[32]; sprintf(b, "second %d\r\n", ++secs); put(b); } static void jit_lines(void) {}
static char *out; static uint32_t with_kernel(void) { static char b[TXT_CAP]; out = b; memcpy(b, txt, txt_len); strcpy(b + txt_len, "KERNEL"); return txt_len + 6; }
static char file[TXT_CAP], ini[INI_CAP + 1], card[INI_CAP + 1]; static int there, made, writes, where = 5, ro; static uint32_t flen;
int bm_fat_find(const char *p, bm_file_t *f)
{ memset(f, 0, sizeof *f); if (!strcmp(p, "amiga/dat/bm-amiga.ini")) { f->clus = 77; return 0; } if (!strcmp(p, "amiga/sys")) { f->is_dir = 1; return 0; } if (strcmp(p, "amiga/sys/log.txt") || !there) return -1; f->size = flen; f->dirent_lba = where; f->clus = where; return 0; }
int bm_fat_create(const char *d, const char *n, int dir, bm_file_t *f) { assert(!strcmp(d, "amiga/sys") && !strcmp(n, "log.txt") && !dir); if (ro) return -1; there = 1; made++; where++; flen = 0; return bm_fat_find("amiga/sys/log.txt", f); }
int bm_fat_write_at(bm_file_t *f, uint64_t o, const void *d, uint32_t n) { assert(there && f->dirent_lba == where); if (ro) return -1; writes++; memcpy(file + o, d, n); if (o + n > flen) flen = (uint32_t)(o + n); f->size = flen; return 0; }
int bm_fat_truncate(bm_file_t *f, uint64_t n) { flen = (uint32_t)n; f->size = n; return 0; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) { assert(f->clus == 77); memcpy(card, d, n); card[n] = 0; return 0; }
int bm_fat_mend(bm_file_t *f) { return 0; } void bm_fat_invalidate(void) {}
void *tlsf; void *tlsf_malloc(void *t, size_t n) { return malloc(n); } void tlsf_free(void *t, void *p) { free(p); }
void *tlsf_malloc_aligned(void *t, size_t n, size_t a) { return malloc(n); }
#include "log_part.h"
static void run(int s) { for (int i = 0; i < s * 10; i++) { now += 100; bm_log_service(); } }
static int has(const char *s) { file[flen] = 0; return strstr(file, s) != 0; }
int main(void)
{
    ini_text = ini; strcpy(ini, "lang=en\r\nmaus=120\r\n"); ini_len = (uint32_t)strlen(ini); sd_ok = 1; now = 1;
    /* never touched, no file: off, nothing made */
    run(20); assert(!bm_osd_log() && !log_on && !there && !writes);
    /* on: at once, the file is made, noted on the card without Save, nothing else changed there */
    bm_osd_log_set(1); assert(strstr(card, "log=on") && strstr(card, "maus=120")); run(6);
    assert(bm_osd_log() && log_on && made == 1 && has("Pi4000 vtest") && has("second 1\r\n") && has("KERNEL"));
    /* off: the last lines go in, then the file stays as it is */
    run(3); int s = secs; bm_osd_log_set(0); assert(strstr(card, "log=off") && !strstr(card, "log=on")); run(1);
    char l[32]; sprintf(l, "second %d\r\n", s); assert(!log_on && !bm_osd_log() && there && has(l));
    int w = writes; uint32_t n = flen; s = secs; run(60); assert(writes == w && flen == n && secs == s);
    /* on again: from the start, no rest of the longer one before */
    flen += 5000; bm_osd_log_set(1); run(6); assert(log_on && made == 1 && !has("second 1\r\n") && !strcmp(file + flen - 6, "KERNEL") && flen < 1000);
    /* deleted meanwhile: a new one, all of it */
    there = 0; run(11); assert(made == 2 && log_on && has("Pi4000 vtest") && has("KERNEL"));
    /* on and off within one round: stays as it was; off twice */
    bm_osd_log_set(0); bm_osd_log_set(1); run(11); assert(log_on); bm_osd_log_set(0); run(1); bm_osd_log_set(0); run(1); assert(!log_on);
    /* the next start, switched off, a file there: left alone */
    w = writes; run(30); assert(writes == w);
    /* a card that takes nothing: off, no storm of tries */
    there = 0; ro = 1; bm_osd_log_set(1); run(30); assert(!log_on); ro = 0; bm_osd_log_set(0); run(1); bm_osd_log_set(1); run(6); assert(log_on && there);
    /* never touched, a file made by hand: on, as before; deleted: off */
    bm_osd_log_set(0); run(1); bm_log_want = -1; run(6); assert(log_on && bm_osd_log() && has("Pi4000 vtest"));
    there = 0; run(11); assert(!log_on && !there && !bm_osd_log());
    puts("log switch: ok");
    return 0;
}
