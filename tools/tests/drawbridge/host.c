/* Pi4000: the real bm_db.c on the PC, against a real DrawBridge on a serial
 * port (Linux: /dev/ttyUSB0, the ftdi_sio driver in place of bm_xhci.c).
 *   host read [file.adf [first [last]]]   reads tracks, writes the good sectors as an ADF
 *   host watch [seconds]                  only says when a disk goes in or out
 * DEV=/dev/ttyUSB1 for another port. SPDX-License-Identifier: MIT */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <termios.h>
#include <sys/ioctl.h>
#include "bm_gw.c"
#include "bm_db.c"
static int fd;
static uint32_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static uint32_t t_start;
static void x_send(void *c, const uint8_t *b, unsigned n) { (void)c; if (write(fd, b, n) != (ssize_t)n) perror("write"); }
static void x_reset(void *c) { (void)c; int f = TIOCM_DTR; ioctl(fd, TIOCMBIC, &f); usleep(10000); ioctl(fd, TIOCMBIS, &f); }
static int first = 0, last = 159, cur = -1, motor_wanted;
static uint8_t store[168][GW_STRIDE]; static unsigned got_bits[168]; static int got_good[168], done[168], inserted;
static int x_want(void *c, int *m) { (void)c; *m = motor_wanted; return motor_wanted && cur >= 0 && !done[cur] ? cur : -1; }
static void x_media(void *c, int in) { (void)c; inserted = in; memset(done, 0, sizeof done); printf("[%6u] media: %s\n", now_ms() - t_start, in ? "disk in" : "out"); }
static uint8_t *x_room(void *c, int t) { (void)c; return t >= 0 && t < 168 && !done[t] && inserted ? store[t] : 0; }
static void x_track(void *c, int t, unsigned n, int good) { (void)c; got_bits[t] = n; got_good[t] = good; done[t] = 1; }
static void x_log(const char *w, int a, int b, int d) { printf("[%6u] [DB] %s: %d %d %d\n", now_ms() - t_start, w, a, b, d); fflush(stdout); }
/* sectors out of a turn, for the ADF */
static int at_(const uint8_t *b, unsigned i) { return b[i >> 3] >> (7u - (i & 7u)) & 1; }
static uint32_t rd32(const uint8_t *b, unsigned n, unsigned i) { uint32_t v = 0; for (int k = 0; k < 32; k++) { v = v << 1 | (uint32_t)at_(b, i % n); i++; } return v; }
static int decode(const uint8_t *b, unsigned n, int track, uint8_t *out)
{
    uint32_t v = rd32(b, n, n - 32), ok = 0;
    for (unsigned i = 0; i < n; i++) {
        v = v << 1 | (uint32_t)at_(b, i);
        if (v != 0x44894489u) continue;
        unsigned p = (i + 1) % n;
#define L(k) rd32(b, n, (p + (unsigned)(k) * 32u) % n)
        uint32_t info = (L(0) & 0x55555555u) << 1 | (L(1) & 0x55555555u), sum = 0;
        if (info >> 24 != 255 || (int)(info >> 16 & 255) != track) continue;
        unsigned s = info >> 8 & 255; if (s > 10) continue;
        for (int k = 14; k < 270; k++) sum ^= L(k);
        if ((sum & 0x55555555u) != ((L(12) & 0x55555555u) << 1 | (L(13) & 0x55555555u))) continue;
        for (int k = 0; k < 128; k++) {
            uint32_t d = (L(14 + k) & 0x55555555u) << 1 | (L(14 + 128 + k) & 0x55555555u);
            uint8_t *o = out + s * 512 + k * 4; o[0] = d >> 24; o[1] = d >> 16; o[2] = d >> 8; o[3] = d;
        }
        ok |= 1u << s;
#undef L
    }
    return __builtin_popcount(ok);
}
int main(int argc, char **argv)
{
    const char *dev = getenv("DEV") ? getenv("DEV") : "/dev/ttyUSB0", *adf = "out.adf";
    int watch = argc > 1 && !strcmp(argv[1], "watch");
    if (argc < 2 || (!watch && strcmp(argv[1], "read"))) { fprintf(stderr, "%s read [file.adf [first [last]]] | watch [seconds]\n", argv[0]); return 2; }
    if (!watch && argc > 2) adf = argv[2];
    if (!watch && argc > 3) first = atoi(argv[3]);
    if (!watch && argc > 4) last = atoi(argv[4]);
    if (first < 0 || last > 167 || first > last) { fprintf(stderr, "tracks 0..167\n"); return 2; }
    fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) { perror(dev); return 1; }
    struct termios t; tcgetattr(fd, &t); cfmakeraw(&t); cfsetispeed(&t, B2000000); cfsetospeed(&t, B2000000);
    t.c_cflag |= CLOCAL | CREAD; t.c_cflag &= ~CRTSCTS; tcsetattr(fd, TCSANOW, &t);
    int f = TIOCM_DTR | TIOCM_RTS; ioctl(fd, TIOCMBIS, &f);
    static struct db G; static uint8_t bits[2 * GW_RAW];
    struct gw_io io = { 0, x_send, x_want, x_media, x_room, x_track, x_log, x_reset };
    t_start = now_ms();
    db_init(&G, &io, bits);
    static uint8_t img[901120]; int total = 0, tracks = 0;
    uint32_t t0 = 0, deadline = now_ms() + (watch ? 1000u * (uint32_t)(argc > 2 ? atoi(argv[2]) : 60) : 60000u);
    int last_state = -1;
    while (now_ms() < deadline) {
        struct pollfd p = { fd, POLLIN, 0 }; poll(&p, 1, 1);
        uint8_t buf[4096]; ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) db_rx(&G, buf, (unsigned)n, now_ms());
        db_run(&G, now_ms());
        if (G.state != last_state) { static const char *const nm[6] = { "not found", "starting", "old firmware", "no drive", "no disk", "disk in" }; printf("[%6u] state: %s\n", now_ms() - t_start, nm[G.state]); fflush(stdout); last_state = G.state; }
        if (watch) continue;
        if (G.state == GW_DISK && cur < 0) { cur = first; motor_wanted = 1; t0 = now_ms(); deadline = now_ms() + 600000; }
        if (cur >= 0 && done[cur]) {
            int ok = got_bits[cur] >= 9000 ? decode(store[cur], got_bits[cur], cur, img + cur * 5632) : 0;
            printf("[%6u] track %3d: %6u bits, %2d/11 sectors%s, reads %u retries %u\n", now_ms() - t_start, cur, got_bits[cur], ok, got_good[cur] ? "" : " (marked bad)", G.reads, G.retries);
            fflush(stdout);
            total += ok; tracks++;
            if (++cur > last) break;
        }
        if (G.state == GW_OLD_FIRMWARE) { puts("old firmware"); break; }
    }
    if (watch) { printf("firmware %d.%d pin34 %d flags 0x%02x\n", G.major, G.minor, G.adv, G.flags); static const uint8_t off[1] = { '-' }; x_send(0, off, 1); usleep(50000); close(fd); return 0; }
    printf("state %d, firmware %d.%d pin34 %d flags 0x%02x; %d tracks, %d of %d sectors good, %.0f ms a track\n",
           G.state, G.major, G.minor, G.adv, G.flags, tracks, total, tracks * 11, tracks ? (now_ms() - t0) / (double)tracks : 0.0);
    if (tracks) { FILE *o = fopen(adf, "wb"); fwrite(img, 1, sizeof img, o); fclose(o); printf("wrote %s\n", adf); }
    motor_wanted = 0; static const uint8_t off[1] = { '-' }; x_send(0, off, 1); usleep(50000);
    close(fd);
    return 0;
}
