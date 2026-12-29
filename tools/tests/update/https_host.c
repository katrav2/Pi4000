/* https_host.c - Pi4000: the real bm_https.c on the PC, its wire a socket.
 * https_host URL [from] [unix time]   -> the file on stdout, the rest on stderr
 * Goes through $https_proxy when there is one. PI4000_WIRE=host:port sends
 * every connection there instead (a test server). EXTRA_ROOTS: a roots.bin with
 * one more authority. SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include "bm_https.h"
void kprintf(const char *f, ...) { va_list v; va_start(v, f); vfprintf(stderr, f, v); va_end(v); }
uint32_t bm_wlan_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static long used, most;
void *bm_tls_calloc(size_t n, size_t s) { size_t *p = calloc(1, n * s + 16); *p = n * s; used += (long)*p; if (used > most) most = used; return p + 2; }
void bm_tls_free(void *p) { if (!p) return; size_t *q = (size_t *)p - 2; used -= (long)*q; free(q); }
static int fd = -1;
static int dial(const char *hp)
{
    char h[256]; snprintf(h, sizeof h, "%s", hp); char *c = strrchr(h, ':'); *c = 0;
    struct addrinfo *a; if (getaddrinfo(h, c + 1, &(struct addrinfo){ .ai_socktype = SOCK_STREAM }, &a)) return -1;
    int s = socket(a->ai_family, SOCK_STREAM, 0);
    if (connect(s, a->ai_addr, a->ai_addrlen)) { close(s); return -1; }
    return s;
}
void bm_wire_close(void) { if (fd >= 0) close(fd); fd = -1; }
int bm_wire_open(const char *host, uint16_t port)
{
    bm_wire_close();
    const char *w = getenv("PI4000_WIRE"), *p = getenv("https_proxy"); char b[600];
    if (!p) p = getenv("HTTPS_PROXY");
    if (w) fd = dial(w);
    else if (p && *p) {
        const char *q = strstr(p, "://"), *auth = 0; q = q ? q + 3 : p;
        (void)auth; const char *at = strrchr(q, '@'); if (at) q = at + 1;
        snprintf(b, sizeof b, "%s", q); b[strcspn(b, "/")] = 0;
        fd = dial(b);
        int n = snprintf(b, sizeof b, "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n", host, port, host, port);
        if (fd < 0 || write(fd, b, (size_t)n) != n) return -1;
        for (n = 0; n < 500; n++) { if (read(fd, b + n, 1) != 1) return -1; if (n > 2 && !memcmp(b + n - 3, "\r\n\r\n", 4)) break; }
        if (!strstr(b, " 200")) return -1;
    } else { snprintf(b, sizeof b, "%s:%d", host, port); fd = dial(b); }
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return 0;
}
int bm_wire_state(void) { return fd >= 0 ? 1 : -1; }
int bm_wire_send(const uint8_t *d, uint32_t n) { ssize_t r = write(fd, d, n); return r > 0 ? (int)r : errno == EAGAIN ? 0 : -1; }
int bm_wire_recv(uint8_t *d, uint32_t n) { ssize_t r = read(fd, d, n > 700 ? 700 : n); return r > 0 ? (int)r : r < 0 && errno == EAGAIN ? 0 : -1; }   /* small bites, as from the air */
const uint8_t *bm_roots_p; 
static int sink(void *c, const uint8_t *d, uint32_t n) { *(uint32_t *)c += n; return fwrite(d, 1, n, stdout) != n; }
#ifndef NO_MAIN
int main(int c, char **v)
{
    uint32_t got = 0;
    int r = bm_https_start(v[1], c > 2 ? (uint32_t)atol(v[2]) : 0, c > 3 ? (uint64_t)atoll(v[3]) : (uint64_t)time(0), sink, &got);
    while (r == BM_HTTPS_BUSY) { r = bm_https_step(); usleep(50); }
    fprintf(stderr, "result %d, status %d, %u bytes, total %u, resumed %d, memory at most %ld, left over %ld\n", r, bm_https_status(), got, bm_https_total(), bm_https_resumed(), most, used);
    return r == BM_HTTPS_DONE ? 0 : 1;
}
#endif
