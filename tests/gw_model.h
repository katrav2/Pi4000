/* Pi4000: a made-up floppy drive on a Greaseweazle, for tests/test_gw.c. SPDX-License-Identifier: MIT */
/* ---- the drive ---- */
#define HZ 72000000u
static uint8_t adfA[901120], adfB[901120], *disk_in;
static int chng = 1;                         /* pin 34 says "changed" until a step */
static int d_unit = -1, d_cyl = 7, d_head, d_motor, d_there = 1, d_fw = 22, bad_track = -1, bad_reads, plain_track = -1, silent, nopin34;
static double speed = 1.0, jitter = 0.25;    /* us */
static uint32_t ms;
static uint8_t q[1 << 20]; static unsigned qn, qp;
static unsigned seeks, flux_reads;
static void put(int b) { q[qn++] = (uint8_t)b; }
static double angle(void) { return ms * 1000.0 * speed; }        /* us of a 200 ms turn */

static uint8_t tb[16000]; static unsigned tn;
static void tbit(int v) { if (v) tb[tn >> 3] |= 0x80 >> (tn & 7); tn++; }
static int lastb;
static void tlong(uint32_t v) { for (int i = 30; i >= 0; i -= 2) { int b = v >> i & 1; tbit(!b && !lastb); tbit(b); lastb = b; } }
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
/* what CMD_WRITE_FLUX put on the disk: the bits of a track, as the pulses fell */
static uint8_t wr_bits[168][16000]; static unsigned wr_n[168];
static int d_wp, w_status, w_count, w_on, w_t, w_two, hang_noidx;   /* hang_noidx: as a real F1, a read with no disk never ends */ static unsigned w_bit, w_bytes, w_max;
static void make_track(int t)                /* as trackdisk writes it, begun anywhere */
{
    memset(tb, 0, sizeof tb); tn = 0; lastb = 0;
    if (wr_n[t]) { memcpy(tb, wr_bits[t], sizeof tb); tn = wr_n[t]; return; }
    if (t == plain_track) { for (int i = 0; i < 6300; i++) for (int k = 15; k >= 0; k--) tbit((i % 900 == 5 ? 0x4124 : 0x5245) >> k & 1); return; }
    const uint8_t *s = disk_in + t * 5632;
    for (int n = 0; n < 11; n++, s += 512) {
        tlong(0); for (int k = 31; k >= 0; k--) tbit(0x44894489u >> k & 1);
        lastb = 1;
        uint32_t info = 0xff000000u | t << 16 | n << 8 | (11 - n), c = (info >> 1 ^ info) & 0x55555555u;
        tlong(info >> 1); tlong(info); for (int i = 0; i < 8; i++) tlong(0);
        tlong(c >> 1); tlong(c);
        c = 0; for (int i = 0; i < 512; i += 4) c ^= be(s + i) >> 1 ^ be(s + i);
        c &= 0x55555555u; tlong(c >> 1); tlong(c);
        for (int i = 0; i < 512; i += 4) tlong(be(s + i) >> 1);
        for (int i = 0; i < 512; i += 4) tlong(be(s + i));
    }
    while (tn < 100000u - (unsigned)(t * 37 % 900)) tbit(tn & 1);
}
static void p28(uint32_t v) { put(1 | (v << 1 & 255)); put(1 | (v >> 6 & 255)); put(1 | (v >> 13 & 255)); put(1 | (v >> 20 & 255)); }
static void read_flux(unsigned nidx, uint32_t linger)
{
    flux_reads++;
    int t = d_cyl * 2 + d_head;
    make_track(t);
    int spoil = t == bad_track && bad_reads-- > 0 ? 40000 : -1;
    double cell = 200000.0 / speed / tn, now = angle() / speed, turn = 200000.0 / speed;
    unsigned shift = (unsigned)(t * 7919) % tn;               /* where on the disk the track was begun */
    double pos = now - turn * (long)(now / turn), base = now - pos, last = now;
    unsigned c = (unsigned)(pos / cell); double end = 1e30; unsigned got = 0;
    for (;;) {
        unsigned b = (c + shift) % tn;
        double at_ = base + c * cell;
        if (c == tn) {                                        /* the index */
            c = 0; base += turn; got++;
            put(255); put(1); p28((uint32_t)((at_ - last) * HZ / 1e6));
            if (got == nidx) end = at_ + linger * 1e6 / HZ;
            continue;
        }
        if (at_ > end) break;
        int one = tb[b >> 3] >> (7 - (b & 7)) & 1;
        if (spoil >= 0 && (int)b > spoil && (int)b < spoil + 30) one = b & 1;
        if (one) {
            double when = at_ + (rand() % 2001 - 1000) / 1000.0 * jitter;
            if (when > last) {
                uint32_t n = (uint32_t)((when - last) * HZ / 1e6 + .5); last += n * 1e6 / HZ;
                if (n && n < 250) put(n);
                else if (n < 250 + 5 * 255) { put(250 + (n - 250) / 255); put(1 + (n - 250) % 255); }
                else if (n) { put(255); put(2); p28(n - 249); put(249); }
            }
        }
        c++;
    }
    put(0);
}
static int status_;
static void w_put(int v) { if (w_bit < sizeof wr_bits[0] * 8u) { if (v) wr_bits[w_t][w_bit >> 3] |= (uint8_t)(0x80 >> (w_bit & 7)); w_bit++; } }
static void w_pulse(uint32_t ticks)          /* ticks since the last pulse: cells of 2 us, the last of them a 1 */
{
    int cells = (int)((ticks + 72) / 144); if (cells < 1) cells = 1;
    for (int k = 1; k < cells; k++) w_put(0);
    w_put(1);
}
static void drv_send(void *cx, const uint8_t *b, unsigned n)
{
    (void)cx;
    if (silent) return;
    if (w_on) {                              /* the flux of a write, up to its 0 */
        for (unsigned i = 0; i < n; i++) {
            uint8_t c = b[i]; w_bytes++;
            if (w_two) { w_pulse(250u + (w_two - 250u) * 255u + c - 1u); w_two = 0; continue; }
            if (c == 0) {
                w_on = 0; w_count++; if (w_bytes > w_max) w_max = w_bytes;
                ms += 200;                   /* a turn of the disk */
                if (!w_status) {             /* longer than a turn: its end lies over its start, the last turn stays */
                    unsigned turn = 100000u, from = w_bit > turn ? w_bit - turn : 0;
                    static uint8_t keep[sizeof wr_bits[0]]; memset(keep, 0, sizeof keep);
                    for (unsigned k = 0; k < w_bit - from; k++) if (wr_bits[w_t][(from + k) >> 3] >> (7 - ((from + k) & 7)) & 1) keep[k >> 3] |= (uint8_t)(0x80 >> (k & 7));
                    memcpy(wr_bits[w_t], keep, sizeof keep); wr_n[w_t] = w_bit - from;
                }
                status_ = w_status; put(w_status);
                CHECK(i == n - 1);
                return;
            }
            if (c < 250) w_pulse(c); else { CHECK(c < 255); w_two = c; }
        }
        return;
    }
    CHECK(b[1] == n && n <= 12);
    int c = b[0], ack = 0; qn = qp = 0;
    int here = d_there && d_unit == 0;
    switch (c) {
    case 0: put(0); put(0); put(1); put(d_fw < 20 ? 0 : 5); put(1); put(d_fw); for (int i = 0; i < 4; i++) put(HZ >> 8 * i); put(4); put(1); for (int i = 0; i < 22; i++) put(0); return;
    case 2: seeks++; if (!here) ack = 3; else { ms += 4 * abs(d_cyl - b[2]) + 15; d_cyl = b[2]; if (disk_in) chng = 0; } break;
    case 22: if (here && disk_in) chng = 0; break;
    case 3: d_head = b[2]; break;
    case 6: CHECK(b[2] == d_unit); if (b[3] && !d_motor) ms += 750; d_motor = b[3]; break;
    case 7: CHECK(d_motor && here); put(7); put(0); status_ = 0;
        if (!disk_in) {
            uint32_t ticks = b[2] | b[3] << 8 | b[4] << 16 | (uint32_t)b[5] << 24;
            if (!hang_noidx) { status_ = 2; put(0); return; }
            if (!ticks) return;              /* a real F1 waits for an index for good */
            ms += ticks / (HZ / 1000u); put(0); return;      /* the time ran out: the stream ends, no index in it */
        }
        read_flux(b[6] | b[7] << 8, b[8] | b[9] << 8 | b[10] << 16 | (uint32_t)b[11] << 24); return;
    case 9: ack = status_; break;
    case 12: d_unit = b[2]; break;
    case 13: d_unit = -1; break;
    case 14: CHECK(b[2] == 1); break;
    case 16: d_motor = 0; d_unit = -1; break;
    case 20: CHECK(here && (b[2] == 34 || b[2] == 28));
        if (b[2] == 28) { put(20); put(0); put(!(disk_in && d_wp)); return; }    /* low: write protected */
        if (nopin34) { put(20); put(10); return; } put(20); put(0); put(disk_in && !chng); return;
    case 8: CHECK(n == 4 && b[2] == 0 && b[3] == 0 && d_motor && here);       /* not from the index, not to it */
        if (disk_in && d_wp) { put(8); put(6); return; }
        put(8); put(0);
        w_on = 1; w_t = d_cyl * 2 + d_head; w_bit = 0; w_bytes = 0; w_two = 0;
        if (!w_status) memset(wr_bits[w_t], 0, sizeof wr_bits[0]);
        return;
    default: ack = 1;
    }
    put(c); put(ack);
}

