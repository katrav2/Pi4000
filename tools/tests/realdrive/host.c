/* Pi4000: the real drivers of the real floppy drive (bm_gw.c, bm_db.c) on the
 * PC, against a real adapter on a serial port - Linux's cdc_acm or ftdi_sio
 * in place of bm_xhci.c:
 *   host read  [file.adf  [first [last]]]   reads tracks, writes the good AmigaDOS sectors as an ADF
 *   host dump  [file.raw  [first [last]]]   reads tracks, writes each turn's bits as Pi4000 has them
 *   host watch [seconds]                    reads track 0 of each disk, says when a disk goes in or out
 *   WRITE=1 host write file.adf [first [last]]   writes the ADF's tracks as trackdisk does (bm_db.c's '}',
 *                                           bm_gw.c's CMD_WRITE_FLUX), reads each back and compares its sectors.
 *                                           THE DISK IN THE DRIVE IS OVERWRITTEN.
 * DEV=/dev/ttyACM0: a Greaseweazle; DEV=/dev/ttyUSB0 (the default): a
 * DrawBridge. compare.py puts two dumps side by side. SPDX-License-Identifier: MIT */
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
static int fd, is_gw;
static struct db D; static struct gw W;
static uint32_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static uint32_t t_start;
static void x_send(void *c, const uint8_t *b, unsigned n)
{
    (void)c;
    while (n) {                              /* the port may take less at once (CTS) */
        ssize_t k = write(fd, b, n);
        if (k < 0) { struct pollfd p = { fd, POLLOUT, 0 }; poll(&p, 1, 10); continue; }
        b += k; n -= (unsigned)k;
    }
}
static void x_reset(void *c) { (void)c; int f = TIOCM_DTR; ioctl(fd, TIOCMBIC, &f); usleep(10000); ioctl(fd, TIOCMBIS, &f); }
static int first = 0, last = 159, cur = -1, motor_wanted;
static uint8_t store[168][GW_STRIDE]; static unsigned got_bits[168]; static int got_good[168], done[168], inserted;
static int x_want(void *c, int *m) { (void)c; *m = motor_wanted; return motor_wanted && cur >= 0 && !done[cur] ? cur : -1; }
static void x_media(void *c, int in) { (void)c; inserted = in; memset(done, 0, sizeof done); printf("[%6u] media: %s\n", now_ms() - t_start, in ? "disk in" : "out"); }
static uint8_t *x_room(void *c, int t) { (void)c; return t >= 0 && t < 168 && !done[t] && inserted ? store[t] : 0; }
static void x_track(void *c, int t, unsigned n, int good) { (void)c; got_bits[t] = n; got_good[t] = good; done[t] = 1; }
static void x_log(const char *w, int a, int b, int d) { printf("[%6u] [%s] %s: %d %d %d\n", now_ms() - t_start, is_gw ? "GW" : "DB", w, a, b, d); fflush(stdout); }
static int state(void) { return is_gw ? W.state : D.state; }
/* ---- writing: a track as trackdisk writes it - the gap first (0xAA), then the 11 sectors, a little more than a turn ---- */
static uint16_t wtrk[7000]; static unsigned wtrk_n; static int wpend = -1, wresult = -1, wprot_seen = -1; static unsigned wgen_;
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void mfm_track(const uint8_t *adf, int t)
{
    static uint32_t L[3500]; unsigned nl = 0;
    for (int i = 0; i < 415; i++) L[nl++] = 0;               /* the gap: 830 words of 0xAAAA */
    for (int s = 0; s < 11; s++) {
        uint32_t *q = L + nl; const uint8_t *d = adf + (t * 11 + s) * 512;
        uint32_t info = 0xff000000u | (uint32_t)t << 16 | (uint32_t)s << 8 | (uint32_t)(11 - s);
        q[0] = 0; q[1] = 0x44014401;
        q[2] = info >> 1 & 0x55555555u; q[3] = info & 0x55555555u;
        for (int i = 0; i < 8; i++) q[4 + i] = 0;
        uint32_t h = 0; for (int i = 2; i < 12; i++) h ^= q[i]; h &= 0x55555555u;
        q[12] = h >> 1 & 0x55555555u; q[13] = h & 0x55555555u;
        for (int i = 0; i < 128; i++) { uint32_t v = be32(d + 4 * i); q[16 + i] = v >> 1 & 0x55555555u; q[16 + 128 + i] = v & 0x55555555u; }
        uint32_t c = 0; for (int i = 16; i < 272; i++) c ^= q[i]; c &= 0x55555555u;
        q[14] = c >> 1 & 0x55555555u; q[15] = c & 0x55555555u;
        nl += 272;
    }
    int prev = 0;                                             /* the clock bits */
    for (unsigned i = 0; i < nl; i++) {
        uint32_t d = L[i] & 0x55555555u, clk = ~((d << 1) | (d >> 1)) & 0xAAAAAAAAu;
        if (prev) clk &= ~0x80000000u;
        L[i] = d | clk; prev = (int)(d & 1);
    }
    for (int s = 0; s < 11; s++) L[415 + s * 272 + 1] = 0x44894489u;
    for (unsigned i = 0; i < nl; i++) { wtrk[2 * i] = (uint16_t)(L[i] >> 16); wtrk[2 * i + 1] = (uint16_t)L[i]; }
    wtrk_n = 2 * nl;
}
static int x_wwant(void *c, const uint16_t **w, unsigned *n, unsigned *g) { (void)c; if (wpend < 0) return -1; *w = wtrk; *n = wtrk_n; *g = wgen_; return wpend; }
static void x_wdone(void *c, unsigned g, int ok) { (void)c; if (g != wgen_ || wpend < 0) return; wresult = ok; done[wpend] = 0; wpend = -1; }
static void x_wprot(void *c, int wp) { (void)c; if (wp != wprot_seen) printf("[%6u] the disk is %s\n", now_ms() - t_start, wp ? "WRITE PROTECTED" : "writable"); wprot_seen = wp; }
static unsigned x_tx_room(void *c)
{
    (void)c;
    if (getenv("TXQ")) { int q = 0, lim = atoi(getenv("TXQ")); ioctl(fd, TIOCOUTQ, &q); return q < lim ? (unsigned)(lim - q) : 0u; }
    return 1u << 20;                         /* write() waits for room itself (CTS, or the USB side) */
}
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
static unsigned syncs(const uint8_t *b, unsigned n)   /* 4489 words, at any bit */
{
    unsigned c = 0; uint16_t v = 0;
    for (unsigned i = 0; i < n; i++) { v = (uint16_t)(v << 1 | at_(b, i)); if (v == 0x4489) c++; }
    return c;
}
int main(int argc, char **argv)
{
    const char *dev = getenv("DEV") ? getenv("DEV") : "/dev/ttyUSB0", *out = 0;
    is_gw = strstr(dev, "ACM") != 0;
    int watch = argc > 1 && !strcmp(argv[1], "watch"), dump = argc > 1 && !strcmp(argv[1], "dump"), wr = argc > 1 && !strcmp(argv[1], "write");
    if (argc < 2 || (!watch && !dump && !wr && strcmp(argv[1], "read"))) { fprintf(stderr, "%s read [file.adf [first [last]]] | dump [file.raw [first [last]]] | watch [seconds] | write file.adf [first [last]]\n", argv[0]); return 2; }
    static uint8_t src[901120];
    if (wr) {
        if (!getenv("WRITE") || strcmp(getenv("WRITE"), "1")) { fprintf(stderr, "write overwrites the disk in the drive: run it with WRITE=1\n"); return 2; }
        FILE *in = argc > 2 ? fopen(argv[2], "rb") : 0;
        if (!in || fread(src, 1, sizeof src, in) != sizeof src) { fprintf(stderr, "write: an 880 KB ADF is needed\n"); return 2; }
        fclose(in);
    }
    out = !watch && argc > 2 ? argv[2] : dump ? "out.raw" : "out.adf";
    if (!watch && argc > 3) first = atoi(argv[3]);
    if (!watch && argc > 4) last = atoi(argv[4]);
    if (first < 0 || last > 167 || first > last) { fprintf(stderr, "tracks 0..167\n"); return 2; }
    fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) { perror(dev); return 1; }
    struct termios t; tcgetattr(fd, &t); cfmakeraw(&t); cfsetispeed(&t, B2000000); cfsetospeed(&t, B2000000);
    t.c_cflag |= CLOCAL | CREAD; if (wr && !is_gw) t.c_cflag |= CRTSCTS; else t.c_cflag &= ~CRTSCTS; tcsetattr(fd, TCSANOW, &t);   /* a DrawBridge writing: CTS, as on the Pi */
    int f = TIOCM_DTR | TIOCM_RTS; ioctl(fd, TIOCMBIS, &f);
    static uint8_t bits[2 * GW_RAW];
    struct gw_io io = { 0, x_send, x_want, x_media, x_room, x_track, x_log, is_gw ? 0 : x_reset };
    if (wr) { io.wwant = x_wwant; io.wdone = x_wdone; io.wprot = x_wprot; io.tx_room = x_tx_room; }
    int wbad = 0; uint32_t wt0 = 0;
    t_start = now_ms();
    if (is_gw) gw_init(&W, &io, bits); else db_init(&D, &io, bits);
    static uint8_t img[901120]; int total = 0, tracks = 0, last_state = -1;
    FILE *raw = dump ? fopen(out, "wb") : 0;
    if (dump && !raw) { perror(out); return 1; }
    uint32_t t0 = 0, deadline = now_ms() + (watch ? 1000u * (uint32_t)(argc > 2 ? atoi(argv[2]) : 60) : 60000u);
    while (now_ms() < deadline) {
        struct pollfd p = { fd, POLLIN, 0 }; poll(&p, 1, 1);
        uint8_t buf[4096]; ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) { if (is_gw) gw_rx(&W, buf, (unsigned)n, now_ms()); else db_rx(&D, buf, (unsigned)n, now_ms()); }
        if (is_gw) gw_run(&W, now_ms()); else db_run(&D, now_ms());
        if (state() != last_state) { static const char *const nm[6] = { "not found", "starting", "old firmware", "no drive", "no disk", "disk in" }; printf("[%6u] state: %s\n", now_ms() - t_start, nm[state()]); fflush(stdout); last_state = state(); }
        if (watch) {                         /* track 0 once after each disk in, as the Amiga reads it: a Greaseweazle F1 has something to compare with then */
            if (state() == GW_DISK && inserted && !done[0]) { cur = 0; motor_wanted = 1; }
            else if (motor_wanted && done[0]) { motor_wanted = 0; printf("[%6u] track 0 read: %u bits, %d/11 AmigaDOS sectors\n", now_ms() - t_start, got_bits[0], got_bits[0] >= 9000 ? decode(store[0], got_bits[0], 0, img) : 0); fflush(stdout); }
            continue;
        }
        if (wr) {                            /* write a track, then read it back */
            if (state() == GW_DISK && cur < 0) {
                if (wprot_seen == 1) { puts("the disk is write protected: nothing written"); break; }
                cur = first; t0 = now_ms(); deadline = now_ms() + 1800000;
                mfm_track(src, cur); wgen_++; wpend = cur; wresult = -1; wt0 = now_ms(); motor_wanted = 1; memset(done, 0xff, sizeof done);
            }
            if (cur >= 0 && wpend < 0 && wresult >= 0 && done[cur] == 1) {
                unsigned nb = got_bits[cur]; static uint8_t back[5632];
                int ok = nb >= 9000 ? decode(store[cur], nb, cur, back) : 0, same = ok == 11 && !memcmp(back, src + cur * 5632, 5632);
                printf("[%6u] track %3d: written %s, %u ms with the read back, %2d/11 sectors, %s\n", now_ms() - t_start, cur,
                       wresult ? "ok" : "FAILED", (unsigned)(now_ms() - wt0), ok, same ? "same as the ADF" : "DIFFERENT");
                fflush(stdout);
                if (!wresult || !same) wbad++;
                total += ok; tracks++;
                if (++cur > last) break;
                mfm_track(src, cur); wgen_++; wpend = cur; wresult = -1; wt0 = now_ms();
            }
            if (state() == GW_NO_DISK && cur >= 0) { puts("the disk went out"); break; }
            continue;
        }
        if (state() == GW_DISK && cur < 0) { cur = first; motor_wanted = 1; t0 = now_ms(); deadline = now_ms() + 900000; }
        if (cur >= 0 && done[cur]) {
            unsigned nb = got_bits[cur];
            int ok = nb >= 9000 ? decode(store[cur], nb, cur, img + cur * 5632) : 0;
            printf("[%6u] track %3d: %6u bits, %3u syncs, %2d/11 AmigaDOS sectors%s\n", now_ms() - t_start, cur, nb, syncs(store[cur], nb), ok, got_good[cur] ? "" : " (not all good)");
            fflush(stdout);
            if (raw) { uint32_t h[3] = { 0x4b525254u, (uint32_t)cur, nb }; fwrite(h, 4, 3, raw); fwrite(store[cur], 1, (nb + 7) / 8, raw); }
            total += ok; tracks++;
            if (++cur > last) break;
        }
        if (state() == GW_OLD_FIRMWARE) { puts("old firmware"); break; }
    }
    if (is_gw) printf("Greaseweazle firmware %d.%d, %u Hz, pin 34 %s; reads %u, again %u\n", W.major, W.minor, W.hz, W.nopin ? "no" : "yes", W.reads, W.retries);
    else printf("DrawBridge firmware %d.%d, pin 34 %d, flags 0x%02x; reads %u, again %u\n", D.major, D.minor, D.adv, D.flags, D.reads, D.retries);
    if (!watch) printf("%d tracks, %d AmigaDOS sectors good, %.0f ms a track\n", tracks, total, tracks ? (now_ms() - t0) / (double)tracks : 0.0);
    if (wr) printf("written: %u tracks, %u failed by the firmware; %d tracks not as in the ADF\n", is_gw ? W.writes : D.writes, is_gw ? W.wfails : D.wfails, wbad);
    if (raw) { fclose(raw); printf("wrote %s\n", out); }
    else if (tracks && !wr) { FILE *o = fopen(out, "wb"); fwrite(img, 1, sizeof img, o); fclose(o); printf("wrote %s\n", out); }
    motor_wanted = 0;
    if (!is_gw) { static const uint8_t off[1] = { '-' }; x_send(0, off, 1); }
    else { static const uint8_t off[4] = { 6, 4, 0, 0 }; x_send(0, off, 4); }    /* Greaseweazle: motor of unit 0 off */
    usleep(50000);
    close(fd);
    return 0;
}
