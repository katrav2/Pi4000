/* SPDX-License-Identifier: MIT
 * Pi4000: a real floppy drive on the Pi 3 and Zero 2 W (TinyUSB, DWC2).
 *
 * The same drives as on the Pi 4 (bm_xhci.c): a Greaseweazle (bm_gw.c, CDC ACM)
 * or a DrawBridge (bm_db.c, an Arduino behind an FTDI chip). TinyUSB's CDC host
 * (class/cdc/cdc_host.c) opens the two bulk endpoints, keeps a FIFO of what
 * comes in and takes the FTDI status bytes out. The serial settings are sent
 * from here as plain control requests, one after the other and never waiting:
 * cdc_host.c's own helpers use bitfields and copy the baud rate as it is in
 * memory, both wrong on this big-endian CPU.
 *
 * Everything runs on CPU1, in the TinyUSB loop (frf_tinyusb_host.c). */
#include <stdint.h>
#include <string.h>
#include "tusb.h"
#include "class/cdc/cdc_host.h"
#include "bm_gw.h"
#include "bm_db.h"

extern void kprintf(const char *format, ...);
extern uint8_t *bm_real_bits(void) __attribute__((weak));       /* aga_glue.c: memory, when a real drive is set in the menu */
extern int  bm_real_want(int *motor) __attribute__((weak));
extern void bm_real_media(int in) __attribute__((weak));
extern uint8_t *bm_real_room(int track) __attribute__((weak));
extern void bm_real_track(int track, unsigned nbits, int good) __attribute__((weak));
extern int  bm_real_write(void) __attribute__((weak));                   /* writing switched on: CTS flow control */
extern int  bm_real_wwant(const uint16_t **w, unsigned *n, unsigned *gen) __attribute__((weak));
extern void bm_real_wdone(unsigned gen, int ok) __attribute__((weak));
extern void bm_real_wprot(int wp) __attribute__((weak));
extern void bm_real_nochange(int on) __attribute__((weak));

volatile int bm_gw_state;                    /* for the menu: enum gw_state (aga_hvs.c, bm_cfg.c) */

static unsigned logged;
#define LOG(...) do { if (logged < 400) { logged++; kprintf(__VA_ARGS__); } } while (0)

/* ---- control requests, one at a time ------------------------------------- */
struct fdb_ctl { uint8_t rt, rq; uint16_t val, idx, len, wait; uint8_t data[8]; };
#define FDB_NCTL 16u
static struct {
    struct fdb_ctl q[FDB_NCTL];
    unsigned head, tail;
    int busy;
    uint32_t gen;                            /* a new device: answers for the old one are let go of */
    uint32_t not_before;                     /* ms: the pause after the last one */
    uint32_t failed;
} ctl;
TU_ATTR_ALIGNED(64) static uint8_t ctl_buf[64];  /* the data stage; a cache line of its own */

static struct {
    int on;                                  /* 1: bm_gw/bm_db runs */
    int ready;                               /* 1: the serial settings are through */
    int found;                               /* 1: mounted, waits for a real drive set in the menu */
    int db;                                  /* 1: a DrawBridge */
    uint8_t idx, daddr, itf;
    struct gw gw;
    struct db dbs;
    uint8_t *bits;
    uint32_t told;                           /* ms: "not used" said */
    /* counters for the log */
    uint32_t rx, tx, tx_lost, rx_max, last_stat, rx_logged, tx_logged;
} fdb;

static void ctl_add(uint8_t rt, uint8_t rq, uint16_t val, uint16_t idx, const uint8_t *data, uint16_t len, uint16_t wait)
{
    unsigned next = (ctl.tail + 1u) % FDB_NCTL;
    if (next == ctl.head) { LOG("[FDB] control queue full\n"); return; }
    struct fdb_ctl *c = &ctl.q[ctl.tail];
    c->rt = rt; c->rq = rq; c->val = val; c->idx = idx; c->wait = wait;
    c->len = len > sizeof c->data ? (uint16_t)sizeof c->data : len;
    if (data && c->len) memcpy(c->data, data, c->len);
    ctl.tail = next;
}
static void ctl_done(tuh_xfer_t *x)
{
    if ((uint32_t)x->user_data != ctl.gen || !ctl.busy) return;
    struct fdb_ctl *c = &ctl.q[ctl.head];
    if (x->result != XFER_RESULT_SUCCESS) {
        ctl.failed++;
        LOG("[FDB] control %02x/%02x %04x failed (%d)\n", c->rt, c->rq, c->val, (int)x->result);
    }
    ctl.not_before = tusb_time_millis_api() + c->wait;
    ctl.head = (ctl.head + 1u) % FDB_NCTL;
    ctl.busy = 0;
}
static void ctl_service(uint32_t ms)
{
    if (ctl.busy || ctl.head == ctl.tail || (int32_t)(ms - ctl.not_before) < 0) return;
    const struct fdb_ctl *c = &ctl.q[ctl.head];
    tusb_control_request_t rq;
    memset(&rq, 0, sizeof rq);
    rq.bmRequestType = c->rt;
    rq.bRequest = c->rq;
    rq.wValue = tu_htole16(c->val);
    rq.wIndex = tu_htole16(c->idx);
    rq.wLength = tu_htole16(c->len);
    if (c->len) memcpy(ctl_buf, c->data, c->len);
    tuh_xfer_t x;
    memset(&x, 0, sizeof x);
    x.daddr = fdb.daddr; x.ep_addr = 0; x.setup = &rq;
    x.buffer = c->len ? ctl_buf : NULL;
    x.complete_cb = ctl_done; x.user_data = ctl.gen;
    ctl.busy = 1;
    if (!tuh_control_xfer(&x)) ctl.busy = 0;  /* the control pipe is in use: again next round */
}
static void ctl_clear(void) { ctl.head = ctl.tail = 0; ctl.busy = 0; ctl.gen++; ctl.not_before = 0; }

/* ---- the adapter --------------------------------------------------------- */
static void fdb_send(void *c, const uint8_t *b, unsigned n)
{
    (void)c;
    uint32_t w = tuh_cdc_write(fdb.idx, b, n);
    tuh_cdc_write_flush(fdb.idx);
    fdb.tx += w;
    if (w < n) { fdb.tx_lost += n - w; LOG("[FDB] send: %u of %u bytes\n", (unsigned)w, n); }
}
static int fdb_want(void *c, int *m) { (void)c; return bm_real_want(m); }
static void fdb_media(void *c, int in) { (void)c; bm_real_media(in); }
static uint8_t *fdb_room(void *c, int t) { (void)c; return bm_real_room(t); }
static void fdb_track(void *c, int t, unsigned n, int g) { (void)c; bm_real_track(t, n, g); }
static void gw_log_(const char *w, int a, int b, int d) { LOG("[GW] %s: %d %d %d\n", w, a, b, d); }
static void db_log_(const char *w, int a, int b, int d) { LOG("[DB] %s: %d %d %d\n", w, a, b, d); }
static int fdb_wwant(void *c, const uint16_t **w, unsigned *n, unsigned *g) { (void)c; return bm_real_wwant(w, n, g); }
static void fdb_wdone(void *c, unsigned g, int ok) { (void)c; bm_real_wdone(g, ok); }
static void fdb_wprot(void *c, int wp) { (void)c; bm_real_wprot(wp); }
static void fdb_nochange(void *c, int on) { (void)c; if (bm_real_nochange) bm_real_nochange(on); }
static unsigned fdb_tx_room(void *c) { (void)c; return tuh_cdc_write_available(fdb.idx); }
static int fdb_writing(void) { return bm_real_write && bm_real_wwant && bm_real_write(); }
static void db_reset_(void *c)               /* DTR off and on again: the Arduino starts anew (its reset hangs on DTR) */
{
    (void)c;
    ctl_add(0x40, 1, 0x0100, 0, 0, 0, 10);
    ctl_add(0x40, 1, 0x0101, 0, 0, 0, 0);
}
static int fdb_state(void) { return fdb.db ? fdb.dbs.state : fdb.gw.state; }
static int fdb_had(void) { return fdb.db ? fdb.dbs.had : fdb.gw.had; }

static void fdb_setup(void)
{
    if (fdb.db) {
        /* FTDI: reset, 2 Mbaud (divisor code 1), 8N1, no flow control, answers after
           1 ms instead of 16, then DTR and RTS on - which starts the Arduino again */
        ctl_add(0x40, 0, 0, 0, 0, 0, 0);
        ctl_add(0x40, 3, 1, 0, 0, 0, 0);
        ctl_add(0x40, 4, 8, 0, 0, 0, 0);
        ctl_add(0x40, 2, 0, fdb_writing() ? 0x0100 : 0, 0, 0, 0);     /* writing: RTS/CTS - the firmware holds the bytes back */
        ctl_add(0x40, 9, 1, 0, 0, 0, 0);
        ctl_add(0x40, 1, 0x0303, 0, 0, 0, 0);
    } else {
        /* the port: DTR and RTS on; "10000 baud" makes the adapter forget what it was at, then 9600 */
        ctl_add(0x21, 0x22, 3, fdb.itf, 0, 0, 0);
        for (int i = 0; i < 2; i++) {
            uint32_t baud = i ? 9600u : 10000u;
            uint8_t lc[7] = { (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24), 0, 0, 8 };
            ctl_add(0x21, 0x20, 0, fdb.itf, lc, 7, 0);
        }
    }
}
static void fdb_start(uint32_t ms)           /* the menu has a real drive: off it goes */
{
    struct gw_io io = { .send = fdb_send, .want = fdb_want, .media = fdb_media, .room = fdb_room, .track = fdb_track,
                        .log = fdb.db ? db_log_ : gw_log_, .reset = fdb.db ? db_reset_ : 0, .nochange = fdb_nochange };
    if (fdb_writing()) {                     /* writing: a DrawBridge (with CTS, set above) or a Greaseweazle */
        io.wwant = fdb_wwant; io.wdone = fdb_wdone; io.wprot = fdb_wprot; io.tx_room = fdb_tx_room;
    }
    fdb_setup();
    if (fdb.db) db_init(&fdb.dbs, &io, fdb.bits); else gw_init(&fdb.gw, &io, fdb.bits);
    fdb.on = 1; fdb.ready = 0; fdb.found = 0; bm_gw_state = GW_STARTING;
    fdb.rx = fdb.tx = fdb.tx_lost = fdb.rx_max = fdb.rx_logged = fdb.tx_logged = 0;
    fdb.last_stat = ms;
    LOG("[FDB] %s started%s\n", fdb.db ? "DrawBridge" : "Greaseweazle", !fdb_writing() ? "" : fdb.db ? ", writing on (CTS)" : ", writing on");
}

static int is_db(uint16_t vid, uint16_t pid) { return vid == 0x0403 && (pid == 0x6001 || pid == 0x6015); }  /* FT232R, FT231X: a DrawBridge, or another FTDI cable */
static int is_gw(uint16_t vid, uint16_t pid) { return vid == 0x1209 && (pid == 0x4d69 || pid == 0x0001); }  /* Greaseweazle */
bool frf_tusb_cdc_wanted(uint16_t vid, uint16_t pid) { return is_db(vid, pid) || is_gw(vid, pid); }        /* cdc_host.c */

void tuh_cdc_mount_cb(uint8_t idx)
{
    tuh_itf_info_t info;
    uint16_t vid = 0, pid = 0;
    if (!tuh_cdc_itf_get_info(idx, &info) || !tuh_vid_pid_get(info.daddr, &vid, &pid)) return;
    int db = is_db(vid, pid), gw = is_gw(vid, pid);
    LOG("[FDB] serial device %04x:%04x on address %u, interface %u\n", vid, pid, info.daddr, info.desc.bInterfaceNumber);
    if (!db && !gw) return;
    if (fdb.on || fdb.found || bm_gw_state != GW_NONE) { LOG("[FDB] a second one - only one at a time\n"); return; }
    ctl_clear();
    fdb.idx = idx; fdb.daddr = info.daddr; fdb.itf = info.desc.bInterfaceNumber;
    fdb.db = db; fdb.found = 1; fdb.told = 0; fdb.bits = 0;
    LOG("[FDB] %s\n", db ? "FTDI serial (DrawBridge?)" : "Greaseweazle");
}
void tuh_cdc_umount_cb(uint8_t idx)
{
    if ((!fdb.on && !fdb.found) || idx != fdb.idx) return;
    if (fdb.on && (fdb_state() == GW_DISK || fdb_had())) bm_real_media(0);
    fdb.on = fdb.found = 0; bm_gw_state = GW_NONE;
    ctl_clear();
    LOG("[FDB] unplugged\n");
}

/* every round of the CPU1 USB loop */
void frf_tinyusb_floppy_task(void)
{
    if (!fdb.on && !fdb.found) return;
    uint32_t ms = tusb_time_millis_api();
    if (fdb.found) {                         /* the menu's real drive may come after the USB device */
        if (bm_real_bits && (fdb.bits = bm_real_bits())) fdb_start(ms);
        else {
            if (!fdb.told) LOG("[FDB] not used: no real drive set in the menu\n");
            fdb.told = 1;
            return;
        }
    }
    ctl_service(ms);
    if (!fdb.ready) {                        /* as on the Pi 4: the port is set before the first command */
        uint8_t junk[64];
        while (tuh_cdc_read(fdb.idx, junk, sizeof junk)) {}
        if (ctl.busy || ctl.head != ctl.tail || (int32_t)(ms - ctl.not_before) < 0) return;
        fdb.ready = 1;
        LOG("[FDB] port set (control failed %u)\n", (unsigned)ctl.failed);
    }
    uint32_t have = tuh_cdc_read_available(fdb.idx);
    if (have > fdb.rx_max) fdb.rx_max = have;
    uint8_t buf[512];
    for (int k = 0; k < 64; k++) {           /* up to 32 KB a round, then the other devices */
        uint32_t n = tuh_cdc_read(fdb.idx, buf, sizeof buf);    /* also asks for more */
        if (!n) break;
        fdb.rx += n;
        if (fdb.db) db_rx(&fdb.dbs, buf, n, ms); else gw_rx(&fdb.gw, buf, n, ms);
    }
    if (fdb.db) db_run(&fdb.dbs, ms); else gw_run(&fdb.gw, ms);
    bm_gw_state = fdb_state();
    if (ms - fdb.last_stat >= 10000u && (fdb.rx != fdb.rx_logged || fdb.tx != fdb.tx_logged)) {     /* what went through: for log.txt */
        fdb.last_stat = ms; fdb.rx_logged = fdb.rx; fdb.tx_logged = fdb.tx;
        LOG("[FDB] state %d: in %u bytes (FIFO up to %u of %u), out %u (%u lost), control failed %u, reads %u, retries %u, writes %u (%u failed)\n",
            fdb_state(), (unsigned)fdb.rx, (unsigned)fdb.rx_max, (unsigned)CFG_TUH_CDC_RX_BUFSIZE,
            (unsigned)fdb.tx, (unsigned)fdb.tx_lost, (unsigned)ctl.failed,
            (unsigned)(fdb.db ? fdb.dbs.reads : fdb.gw.reads), (unsigned)(fdb.db ? fdb.dbs.retries : fdb.gw.retries),
            (unsigned)(fdb.db ? fdb.dbs.writes : fdb.gw.writes), (unsigned)(fdb.db ? fdb.dbs.wfails : fdb.gw.wfails));
        fdb.rx_max = 0;
    }
}
