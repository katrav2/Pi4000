/* https_be.c - Pi4000: bm_https.c and Mbed TLS as the KERNEL has them (big-
 * endian AArch64, the very object files of the build), without a C library,
 * under qemu-aarch64_be. https_be HOST:PORT URL TIME: connects there (through a
 * CONNECT proxy when PROXY is compiled in) and writes the file to stdout.
 * Built by https_be.sh. SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "bm_https.h"
static long sys(long n, long a, long b, long c, long d)
{
    register long x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c, x3 asm("x3") = d;
    asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory", "cc");
    return x0;
}
void *memcpy(void *d, const void *s, size_t n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) { char *a = d; const char *b = s; if (a < b) while (n--) *a++ = *b++; else while (n--) a[n] = b[n]; return d; }
void *memset(void *d, int c, size_t n) { char *a = d; while (n--) *a++ = (char)c; return d; }
int memcmp(const void *x, const void *y, size_t n) { const uint8_t *a = x, *b = y; for (; n--; a++, b++) if (*a != *b) return *a - *b; return 0; }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (uint8_t)*a - (uint8_t)*b; }
int strncmp(const char *a, const char *b, size_t n) { while (n && *a && *a == *b) a++, b++, n--; return n ? (uint8_t)*a - (uint8_t)*b : 0; }
char *strstr(const char *h, const char *n) { size_t l = strlen(n); for (; *h; h++) if (!strncmp(h, n, l)) return (char *)h; return 0; }
char *strchr(const char *s, int c) { for (; *s; s++) if (*s == c) return (char *)s; return 0; }
void *memchr(const void *s, int c, size_t n) { const uint8_t *p = s; for (; n--; p++) if (*p == (uint8_t)c) return (void *)p; return 0; }
static void say(const char *s) { sys(64, 2, (long)s, (long)strlen(s), 0); }
static void num(unsigned long v, int b) { char t[24]; int n = 23; t[n] = 0; do t[--n] = "0123456789abcdef"[v % b]; while (v /= b); say(t + n); }
void kprintf(const char *f, ...)
{
    va_list v; va_start(v, f);
    for (; *f; f++) {
        if (*f != '%') { char c[2] = { *f, 0 }; say(c); continue; }
        while (f[1] >= '0' && f[1] <= '9') f++;
        f++;
        if (*f == 's') say(va_arg(v, char *)); else if (*f == 'x') num(va_arg(v, unsigned), 16); else num(va_arg(v, unsigned), 10);
    }
}
int snprintf(char *b, size_t n, const char *f, ...) { if (n) *b = 0; return 0; }
static char heap[4 << 20] __attribute__((aligned(16))); static size_t top;
void *bm_tls_calloc(size_t n, size_t s) { size_t k = (n * s + 15) & ~15ul; if (top + k > sizeof heap) top = 0; void *p = heap + top; top += k; memset(p, 0, k); return p; }   /* round and round: far more than is ever in use */
void bm_tls_free(void *p) { (void)p; }
uint32_t bm_wlan_ms(void) { long t[2]; sys(113, 1, (long)t, 0, 0); return (uint32_t)(t[0] * 1000 + t[1] / 1000000); }
static long fd = -1; static struct { uint16_t fam, port; uint32_t ip; char z[8]; } sa;
void bm_wire_close(void) { if (fd >= 0) sys(57, fd, 0, 0, 0); fd = -1; }
int bm_wire_open(const char *h, uint16_t port)
{
    bm_wire_close();
    fd = sys(198, 2, 1, 0, 0);
    if (fd < 0 || sys(203, fd, (long)&sa, 16, 0)) return -1;
#ifdef PROXY
    char b[600]; int n = 0;
    const char *p[] = { "CONNECT ", h, ":443 HTTP/1.1\r\nHost: ", h, ":443\r\n\r\n" };
    for (int i = 0; i < 5; i++) for (const char *s = p[i]; *s; ) b[n++] = *s++;
    sys(64, fd, (long)b, n, 0);
    for (n = 0; n < 500; n++) { if (sys(63, fd, (long)b + n, 1, 0) != 1) return -1; if (n > 2 && !memcmp(b + n - 3, "\r\n\r\n", 4)) break; }
#endif
    sys(25, fd, 4, 2048, 0);                              /* O_NONBLOCK */
    return 0;
}
int bm_wire_state(void) { return fd >= 0; }
int bm_wire_send(const uint8_t *d, uint32_t n) { long r = sys(64, fd, (long)d, n, 0); return r > 0 ? (int)r : r == -11 ? 0 : -1; }
int bm_wire_recv(uint8_t *d, uint32_t n) { long r = sys(63, fd, (long)d, n, 0); return r > 0 ? (int)r : r == -11 ? 0 : -1; }
static int sink(void *c, const uint8_t *d, uint32_t n) { *(uint32_t *)c += n; while (n) { long r = sys(64, 1, (long)d, n, 0); if (r <= 0) return 1; d += r; n -= (uint32_t)r; } return 0; }
static unsigned long dec(const char **s) { unsigned long v = 0; while (**s >= '0' && **s <= '9') v = v * 10 + (unsigned long)(*(*s)++ - '0'); return v; }
void start_c(long *sp)
{
    char **a = (char **)(sp + 1); const char *s = a[1], *t = a[3]; uint32_t got = 0;
    for (int i = 0; i < 4; i++) { sa.ip = sa.ip << 8 | (uint32_t)dec(&s); s++; }
    sa.fam = 2; sa.port = (uint16_t)dec(&s);              /* network order is this machine's */
    int r = bm_https_start(a[2], 0, dec(&t), sink, &got);
    while (r == BM_HTTPS_BUSY) r = bm_https_step();
    kprintf("result %d, status %d, %d bytes\n", (unsigned)r, bm_https_status(), got);
    sys(94, r != BM_HTTPS_DONE, 0, 0, 0);
}
asm(".global _start\n_start: mov x0, sp\n and sp, x0, #-16\n bl start_c\n");
