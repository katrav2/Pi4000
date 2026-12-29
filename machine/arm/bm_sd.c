/* bm_sd.c — Pi4000: minimal polled SD driver: Pi 3 SDHOST, Pi 4 EMMC2 (bm_sd_emmc2.h).
 *
 * On the Pi 3 the SD slot is wired to SDHOST (0x7e202000); the Arasan
 * controller at 0x7e300000 drives the WLAN chip.  Register layout and the
 * FIFO handling follow Linux drivers/mmc/host/bcm2835.c.
 *
 * The kernel runs big-endian: control registers are byte-swapped on access,
 * the data FIFO is not (a raw 32-bit load/store keeps the byte stream in
 * order).
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_sd.h"
#include <stddef.h>
#include <support.h>

static int      s_ready;
static int      s_shared;       /* see bm_sd_set_shared() */
static int      s_hc;           /* 1 = SDHC/SDXC (block addressing) */
static uint32_t s_rca;
static uint32_t s_cid[4];                   /* which card it is */
/* v1.97 (issue #62): how long a card may be busy with itself. After many small
   writes some take their time, longer than the five seconds they had here: then
   they were reset in the middle of it and did not come back. As long as the
   card answers "busy" it is waited for; a minute, then something is wrong. At
   the start (not ready yet) five seconds, the Amiga shall come up. */
#define SD_BUSY_US (s_ready ? 60000000u : 5000000u)
volatile uint32_t bm_sd_busy;               /* seconds the card has been busy, for the message on the screen (bm_trouble.h) */
static int      s_state = -1;               /* the card's last answer: 4 ready, 5 sends, 6 receives, 7 writes; -1 none */
static void busy_note(uint64_t us)
{
    extern volatile uint32_t bm_core2_beat __attribute__((weak));
    if (us < 1000000u) return;
    if (&bm_core2_beat) bm_core2_beat++;    /* waiting is not hanging */
    bm_sd_busy = (uint32_t)(us / 1000000u);
}
static void busy_over(uint64_t us, int ok)
{
    if (us >= 1000000u) kprintf("[BM-SD] the card was busy for %u ms (state %d)%s\n", (uint32_t)(us / 1000u), s_state, ok ? "" : " - given up");
    bm_sd_busy = 0;
}
static uint32_t s_sectors;                  /* the card's size (CSD), 0 = unknown */
uint32_t bm_sd_sectors(void) { return s_sectors; }

#ifdef AGA_PI3
/* ---- Pi 3: SDHOST ------------------------------------------------------- */
#define PERI        0xf2000000ul            /* Emu68 mapping of 0x3f000000 */
#ifndef SDHOST                              /* the test in QEMU has its own */
#define SDHOST      (PERI + 0x202000ul)
#define GPIO_BASE   (PERI + 0x200000ul)   /* same offset on Pi 3 and Pi 4 */
#endif
#define PM_BASE     (0xf2000000ul + 0x100000ul)

#define SDCMD   0x00
#define SDARG   0x04
#define SDTOUT  0x08
#define SDCDIV  0x0c
#define SDRSP0  0x10
#define SDRSP1  0x14
#define SDRSP2  0x18
#define SDRSP3  0x1c
#define SDHSTS  0x20
#define SDVDD   0x30
#define SDEDM   0x34
#define SDHCFG  0x38
#define SDHBCT  0x3c
#define SDDATA  0x40
#define SDHBLC  0x50

#define CMD_NEW       0x8000u
#define CMD_FAIL      0x4000u
#define CMD_NO_RESP   0x0400u
#define CMD_LONG_RESP 0x0200u
#define CMD_WRITE     0x0080u
#define CMD_READ      0x0040u

#define HSTS_CMD_TIMEOUT  0x40u
#define HSTS_ERR_MASK     0xf8u     /* REW_TO|CMD_TO|CRC16|CRC7|FIFO */

#define HCFG_SLOW_CARD    (1u << 3)
#define HCFG_WIDE_EXT     (1u << 2)
#define HCFG_WIDE_INT     (1u << 1)

#define EDM_FSM(e)        ((e) & 0xfu)
#define EDM_FILL(e)       (((e) >> 4) & 0x1fu)
#define EDM_FORCE_DATA    (1u << 19)
#define FSM_IDENT 0x0
#define FSM_DATA  0x1
#define FSM_READWAIT 0x4
#define FSM_WRITESTART1 0xa

static uint32_t s_hcfg;
static uint32_t s_core_hz;

static inline uint32_t rd(uint32_t off)
{
    uint32_t v = *(volatile uint32_t *)(SDHOST + off);
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline void wr(uint32_t off, uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    *(volatile uint32_t *)(SDHOST + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline uint32_t data_in(void) { return *(volatile uint32_t *)(SDHOST + SDDATA); }
static inline void data_out(uint32_t v) { *(volatile uint32_t *)(SDHOST + SDDATA) = v; }

static uint64_t now_us(void)
{
    uint64_t c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? c * 1000000ull / f : c;
}
static void delay_us(uint32_t us)
{
    uint64_t end = now_us() + us;
    while (now_us() < end) {}
}

static inline uint32_t grd(uint32_t off)
{
    uint32_t v = *(volatile uint32_t *)(GPIO_BASE + off);
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline void gwr(uint32_t off, uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    *(volatile uint32_t *)(GPIO_BASE + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* GPIO 48-53 to SDHOST (ALT0), pull-ups on CMD and DAT0-3 (49-53), none on
   CLK (48) - as Linux' device tree and Plan 9's sdhostinit do. After the
   firmware they may still be routed to the other SD controller (Arasan). */
static void route_pins(void)
{
    uint32_t f4 = grd(0x10), f5 = grd(0x14);
    f4 &= ~((7u << 24) | (7u << 27));                 /* pins 48, 49 */
    f4 |=  (4u << 24) | (4u << 27);                   /* ALT0 */
    f5 &= ~0xfffu;                                    /* pins 50-53 */
    f5 |=  (4u << 0) | (4u << 3) | (4u << 6) | (4u << 9);
    gwr(0x10, f4);
    gwr(0x14, f5);
    /* BCM2837 pull procedure: GPPUD, wait, GPPUDCLK1, wait, release */
    gwr(0x94, 2);                                     /* pull-up */
    delay_us(5);
    gwr(0x9c, (1u << (49 - 32)) | (1u << (50 - 32)) | (1u << (51 - 32)) |
              (1u << (52 - 32)) | (1u << (53 - 32)));
    delay_us(5);
    gwr(0x94, 0);
    gwr(0x9c, 0);
    gwr(0x94, 0);                                     /* pin 48 (CLK): no pull */
    delay_us(5);
    gwr(0x9c, 1u << (48 - 32));
    delay_us(5);
    gwr(0x94, 0);
    gwr(0x9c, 0);
}

static void set_clock(uint32_t hz)
{
    uint32_t div = s_core_hz / hz;
    if (div < 2) div = 2;
    if (s_core_hz / div > hz) div++;
    div -= 2;
    if (div > 0x7ff) div = 0x7ff;
    wr(SDCDIV, div);
    /* timeout counter: ~500 ms of card clocks */
    wr(SDTOUT, (s_core_hz / (div + 2)) / 2);
}

/* Issue a command; flags as CMD_*; returns 0 or <0. */
static int cmd(uint32_t idx, uint32_t arg, uint32_t flags, int ignore_crc)
{
    /* a previous command that failed may still show NEW together with
       FAIL (Plan 9's sdhostcmd treats Start|Failed as finished) */
    uint64_t t0 = now_us();
    uint32_t c;
    while (((c = rd(SDCMD)) & (CMD_NEW | CMD_FAIL)) == CMD_NEW)
        if (now_us() - t0 > 100000) return -1;

    uint32_t hsts = rd(SDHSTS);
    if (hsts & HSTS_ERR_MASK) wr(SDHSTS, hsts);

    wr(SDARG, arg);
    wr(SDCMD, (idx & 0x3fu) | flags | CMD_NEW);

    t0 = now_us();
    while (((c = rd(SDCMD)) & (CMD_NEW | CMD_FAIL)) == CMD_NEW)
        if (now_us() - t0 > 500000) return -2;

    if (c & CMD_FAIL) {
        hsts = rd(SDHSTS);
        wr(SDHSTS, HSTS_ERR_MASK);
        if (hsts & HSTS_CMD_TIMEOUT) return -3;
        if (!(ignore_crc && (hsts & 0x10u) && !(hsts & ~0x10u & HSTS_ERR_MASK)))
            return -4;
    }
    return 0;
}

static int card_status(uint32_t *st)
{
    if (cmd(13, s_rca << 16, 0, 0)) return -1;
    *st = rd(SDRSP0);
    return 0;
}

/* Wait until the card is back in TRAN state and ready for data. */
static int wait_tran(void)
{
    uint64_t t0 = now_us();
    uint64_t heard = t0;
    uint32_t stops = 0;
    s_state = -1;
    for (;;) {
        uint32_t st;
        if (card_status(&st) == 0) {
            heard = now_us();
            s_state = (int)((st >> 9) & 0xf);
            if (s_state == 4 && (st & (1u << 8))) { busy_over(heard - t0, 1); return 0; }
            /* still in the middle of a transfer that is over here: told to stop, once a second */
            if ((s_state == 5 || s_state == 6) && heard - t0 > (stops + 1) * 1000000ull) { stops++; cmd(12, 0, 0, 0); }
        }
        uint64_t us = now_us() - t0;
        int lost = s_state >= 0 && s_state < 4;                                    /* not selected any more: no use waiting */
        if (us > SD_BUSY_US || now_us() - heard > 1000000 || (lost && us > 1000000)) { busy_over(us, 0); return -1; }
        busy_note(us);
        us /= 8;                                                                   /* asked less often the longer it takes, as Linux does */
        delay_us(us < 50 ? 50 : us > 10000 ? 10000 : (uint32_t)us);
    }
}

static int wait_fsm_idle(int is_read)
{
    uint32_t alt = is_read ? FSM_READWAIT : FSM_WRITESTART1;
    uint64_t t0 = now_us();
    for (;;) {
        uint32_t e = rd(SDEDM), f = EDM_FSM(e);
        if (f == FSM_IDENT || f == FSM_DATA) return 0;
        if (f == alt) { wr(SDEDM, e | EDM_FORCE_DATA); return 0; }
        if (now_us() - t0 > 500000) return -1;
    }
}

static void ctl_reset(void)
{
    /* controller reset (Linux bcm2835_reset_internal) */
    wr(SDVDD, 0);
    wr(SDCMD, 0);
    wr(SDARG, 0);
    wr(SDTOUT, 0xf00000);
    wr(SDCDIV, 0);
    wr(SDHSTS, 0x7f8);
    wr(SDHCFG, 0);
    wr(SDHBCT, 0);
    wr(SDHBLC, 0);
    uint32_t e = rd(SDEDM);
    e &= ~((0x1fu << 14) | (0x1fu << 9));
    e |= (4u << 14) | (4u << 9);                 /* FIFO thresholds (silicon bug) */
    wr(SDEDM, e);
    delay_us(20000);
    wr(SDVDD, 1);
    delay_us(20000);
    for (int i = 0; i < 64 && EDM_FILL(rd(SDEDM)); i++) (void)data_in();   /* v1.95: nothing left of an old transfer */
}

static int s_cmd23;                 /* 0 not tried on this card yet, 1 it knows it, -1 it does not */
static int sd_init(void)
{
    s_ready = 0;
    s_cmd23 = 0;
    if (!PERI) return -1;

    if (!s_core_hz) {
        extern uint32_t get_clock_rate(uint32_t clock_id);
        s_core_hz = get_clock_rate(4);          /* CORE clock */
        if (s_core_hz < 100000000u || s_core_hz > 600000000u) s_core_hz = 250000000u;
    }

    route_pins();

    ctl_reset();
    s_hcfg = HCFG_SLOW_CARD | HCFG_WIDE_INT;
    wr(SDHCFG, s_hcfg);
    set_clock(400000);
    delay_us(2000);

    /* card identification */
    cmd(0, 0, CMD_NO_RESP, 0);
    delay_us(2000);
    int v2 = 0;
    if (cmd(8, 0x1aa, 0, 0) == 0 && (rd(SDRSP0) & 0xfff) == 0x1aa) v2 = 1;

    uint64_t t0 = now_us();
    uint32_t ocr = 0;
    for (;;) {
        if (cmd(55, 0, 0, 0)) return -10;
        if (cmd(41, v2 ? 0x40ff8000u : 0x00ff8000u, 0, 1)) return -11;
        ocr = rd(SDRSP0);
        if (ocr & 0x80000000u) break;
        if (now_us() - t0 > 1500000) return -12;
        delay_us(10000);
    }
    s_hc = (ocr >> 30) & 1;

    if (cmd(2, 0, CMD_LONG_RESP, 0)) return -13;
    for (int i = 0; i < 4; i++) s_cid[i] = rd(SDRSP0 + 4 * i);
    if (cmd(3, 0, 0, 0)) return -14;
    s_rca = rd(SDRSP0) >> 16;

    /* the card's size from its CSD (Pi4000: for making the data partition) */
    if (cmd(9, s_rca << 16, CMD_LONG_RESP, 0) == 0) {
        uint32_t r[4] = { rd(SDRSP0), rd(SDRSP1), rd(SDRSP2), rd(SDRSP3) };
        #define CSD(hi, lo) ((uint32_t)(((((uint64_t)r[(hi) / 32] << 32) | r[(lo) / 32]) >> ((lo) % 32)) & ((1ull << ((hi) - (lo) + 1)) - 1)))
        uint32_t st = (r[3] >> 30) & 3;
        if (st == 1) s_sectors = (CSD(69, 48) + 1u) * 1024u;                      /* SDHC/SDXC */
        else if (st == 0) {                                                       /* SDSC */
            uint64_t b = (uint64_t)(CSD(73, 62) + 1u) << (CSD(49, 47) + 2u + CSD(83, 80));
            s_sectors = (uint32_t)(b / 512u);
        }
        #undef CSD
    }

    set_clock(25000000);
    if (cmd(7, s_rca << 16, 0, 0)) return -15;
    if (wait_tran()) return -16;
    if (!s_hc && cmd(16, 512, 0, 0)) return -17;

    /* 4-bit bus */
    if (cmd(55, s_rca << 16, 0, 0) == 0 && cmd(6, 2, 0, 0) == 0) {
        s_hcfg |= HCFG_WIDE_EXT;
        wr(SDHCFG, s_hcfg);
    }

    wr(SDHBCT, 512);
    s_ready = 1;
    kprintf("[BM-SD] card ready: %s, RCA %04x, core %u MHz, %u MB\n",
            s_hc ? "SDHC" : "SDSC", s_rca, s_core_hz / 1000000u, s_sectors / 2048u);
    return 0;
}

static int xfer_block(uint32_t lba, uint8_t *buf, int is_read)
{
    uint32_t addr = s_hc ? lba : lba * 512u;
    wr(SDHBCT, 512);
    wr(SDHBLC, 1);
    if (cmd(is_read ? 17 : 24, addr, is_read ? CMD_READ : CMD_WRITE, 0)) return -1;

    uint32_t *p = (uint32_t *)(void *)buf;
    uint32_t left = 128;
    uint64_t t0 = now_us();
    while (left) {
        uint32_t e = rd(SDEDM);
        uint32_t n = is_read ? EDM_FILL(e) : 16u - EDM_FILL(e);
        if (!n) {
            uint32_t h = rd(SDHSTS);
            if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -2; }
            if (now_us() - t0 > 500000) return -3;
            continue;
        }
        if (n > left) n = left;
        left -= n;
        while (n--) {
            if (is_read) *p++ = data_in();
            else         data_out(*p++);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (wait_fsm_idle(is_read)) return -4;
    uint32_t h = rd(SDHSTS);
    if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -5; }
    if (!is_read && !s_shared && wait_tran()) return -6;
    return 0;
}

/* v1.88: after a transfer that failed the controller may still wait for its
   data and take no other command - as in Linux's bcm2835_sdhost_finish_command */
static void unhook(void)
{
    uint32_t e = rd(SDEDM), f = EDM_FSM(e);
    if (f == FSM_READWAIT || f == FSM_WRITESTART1) wr(SDEDM, e | EDM_FORCE_DATA);
    /* v1.95: and nothing of it may stay in the FIFO: it would come in front of
       the next transfer's data, without any error */
    for (int i = 0; i < 1024 && EDM_FILL(rd(SDEDM)); i++) (void)data_in();
    wr(SDHSTS, 0x7f8);
}

/* ---- several blocks in one command (v1.95, issue #62) -----------------------
   Until v1.94 every 512-byte block was a command of its own here, up to a
   thousand writes a second: slow, and hard work for a card, which writes much
   larger pages inside. As Linux's bcm2835-sdhost does: reading, the number of
   blocks first (CMD23), then CMD18, and no stop command; a card that does not
   know CMD23 is stopped with CMD12. Writing (v1.97), always CMD25 and CMD12:
   Linux does not use CMD23 for writing with this controller. When it goes wrong the same blocks go one
   by one as before, after three failures in a row for good. */
#define MULTI_MAX 128u              /* blocks per command (64 KB) */
static int s_multi_off;             /* 1 = this card or controller will not: one block per command */
static int s_multi_fails;

static int xfer_multi(uint32_t lba, uint32_t count, uint8_t *buf, int is_read)
{
    uint32_t addr = s_hc ? lba : lba * 512u;
    int counted = 0;
    if (is_read && s_cmd23 >= 0) {
        int rc = cmd(23, count, 0, 0);
        if (!rc && !(rd(SDRSP0) & (1u << 22))) { s_cmd23 = 1; counted = 1; }      /* bit 22: illegal command */
        else if (s_cmd23) return -10;                                            /* it knew it before: trouble */
        else {
            s_cmd23 = -1;
            unhook();
            kprintf("[BM-SD] the card does not take a block count (CMD23): stopped with CMD12\n");
            if (wait_tran()) return -11;
        }
    }
    wr(SDHBCT, 512);
    wr(SDHBLC, count);
    if (cmd(is_read ? 18 : 25, addr, is_read ? CMD_READ : CMD_WRITE, 0)) return -1;
    uint32_t tmp[128];
    for (uint32_t b = 0; b < count; b++) {
        uint8_t *d = buf + b * 512u;
        int aligned = ((uintptr_t)d & 3) == 0;
#ifdef BM_SD_TEST_BREAK
        if (b == BM_SD_TEST_BREAK) return -99;        /* the host test breaks a transfer off here */
#endif
        if (!aligned && !is_read) memcpy(tmp, d, 512);
        uint32_t *p = aligned ? (uint32_t *)(void *)d : tmp;
        uint32_t left = 128;
        uint64_t t0 = now_us();
        while (left) {
            uint32_t e = rd(SDEDM);
            uint32_t n = is_read ? EDM_FILL(e) : 16u - EDM_FILL(e);
            if (!n) {
                uint32_t h = rd(SDHSTS);
                if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -2; }
                if (now_us() - t0 > 1000000) return -3;      /* the controller gives up on a busy card after 0.5 s */
                continue;
            }
            if (n > left) n = left;
            left -= n;
            while (n--) {
                if (is_read) *p++ = data_in();
                else         data_out(*p++);
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
        uint32_t h = rd(SDHSTS);
        if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -4; }
        if (!aligned && is_read) memcpy(d, tmp, 512);
    }
    if (wait_fsm_idle(is_read)) return -5;                   /* the last block is out, its checksum answered */
    uint32_t h = rd(SDHSTS);
    if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -6; }
    if (!counted && cmd(12, 0, 0, 0)) return -7;
    if ((!is_read || !counted) && wait_tran()) return -8;    /* written, or stopped: until the card is ready again */
    return 0;
}

/* after a transfer that went wrong: the controller from scratch, with nothing
   left of the transfer, the card told to stop (an error here only means it had
   stopped already), back to "tran" */
static int multi_recover(void)
{
    ctl_reset();
    wr(SDHCFG, s_hcfg);
    set_clock(25000000);
    unhook();
    cmd(12, 0, 0, 0);
    unhook();
    return wait_tran();
}

static int xfer(uint32_t lba, uint32_t count, uint8_t *buf, int is_read)
{
    if (!s_ready) return -1;
    uint32_t tmp[128];
    uint32_t i = 0;
    while (i < count) {
        uint32_t m = count - i;
        if (m > MULTI_MAX) m = MULTI_MAX;
        if (m > 1 && !s_multi_off && !s_shared) {
            int rc = xfer_multi(lba + i, m, buf + i * 512u, is_read);
            if (!rc) { s_multi_fails = 0; i += m; continue; }
            int away = multi_recover();
            /* the same blocks again, one by one (writing them twice does no harm) */
            if (++s_multi_fails >= 3) s_multi_off = 1;
            kprintf("[BM-SD] %s of %u blocks at LBA %u in one command failed (%d)%s\n", is_read ? "read" : "write",
                    m, lba + i, rc, s_multi_off ? " - from now on one block per command" : " - one by one");
            if (away) return rc;                             /* it had its time: started again (bm_sd_again.h) */
        }
        for (uint32_t k = 0; k < m; k++, i++) {
            uint8_t *b = buf + i * 512u;
            int aligned = ((uintptr_t)b & 3) == 0;
            if (!aligned && !is_read) memcpy(tmp, b, 512);
            int rc = -1;
            for (int tries = 0; tries < 3 && rc; tries++) {
                rc = xfer_block(lba + i, aligned ? b : (uint8_t *)tmp, is_read);
                if (rc) unhook();
                if (rc == -6) break;                             /* waited for already, for long enough */
                if (rc && !s_shared && wait_tran()) break;       /* it does not answer: no use asking twice more */
            }
            if (rc) {
                kprintf("[BM-SD] %s LBA %u failed (%d)\n", is_read ? "read" : "write", lba + i, rc);
                return rc;
            }
            if (!aligned && is_read) memcpy(b, tmp, 512);
        }
    }
    return 0;
}

#else
/* ---- Pi 4: EMMC2 (SDHCI) ------------------------------------------------ */
#include "bm_sd_emmc2.h"
#endif

void bm_sd_set_shared(int on) { s_shared = !!on; }

/* The card has several users on different cores: settings and floppies
   (core 0 at boot, the OSD later) and the hardfiles (core 2, bm_hd.c).
   One command sequence at a time. */
static volatile uint32_t sd_lock_word;
static void sd_lock(void)
{
    while (__atomic_exchange_n(&sd_lock_word, 1u, __ATOMIC_ACQUIRE))
        __asm__ volatile("yield");
}
static void sd_unlock(void) { __atomic_store_n(&sd_lock_word, 0u, __ATOMIC_RELEASE); }

/* v1.59: the card's own work, for amiga/sys/log.txt (issue #36): commands,
   sectors and microseconds, reads and writes apart */
volatile uint32_t bm_sd_st[2][3];               /* [0] read, [1] write: commands, sectors, us */
static void sd_count(int w, uint32_t count, uint64_t t0)
{
    uint64_t t1, fq;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t1));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(fq));
    bm_sd_st[w][0]++;
    bm_sd_st[w][1] += count;
    bm_sd_st[w][2] += fq ? (uint32_t)((t1 - t0) * 1000000u / fq) : 0;
}

/* v1.62: small consecutive accesses in one command (bm_sd_cache.h); v1.95: on
   the Pi 3 too, now that it takes several blocks per command */
#include "bm_sd_again.h"
static int sdc_raw(uint32_t lba, uint32_t n, uint8_t *buf, int is_read)
{
    uint64_t t0;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t0));
#ifndef AGA_PI3
    s_away = 0;
#endif
    int rc = sda_xfer(lba, n, buf, is_read);
#ifndef AGA_PI3
    {   uint64_t fq;                    /* what WLAN took meanwhile is not the card's */
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(fq));
        t0 += s_away * fq / 1000000u;
    }
#endif
    sd_count(!is_read, n, t0);
    {   /* v1.95: a long job (making the data partition, a new hard disk) is not a hang */
        extern volatile uint32_t bm_core2_beat __attribute__((weak));
        if (!rc && &bm_core2_beat) bm_core2_beat++;
    }
    return rc;
}
#include "bm_sd_cache.h"
#define SDC_ON (!s_multi_off)

int bm_sd_init(void)
{
    sd_lock();
    sdc_flush();
    int rc = sd_init();
    sda_down = 0; sda_bad = 0;
    sdc_reset();
    sd_unlock();
    return rc;
}

int bm_sd_read(uint32_t lba, uint32_t count, void *buf)
{
    sd_lock();
    int rc = sdc_read(lba, count, (uint8_t *)buf, s_sectors, SDC_ON);
    sd_unlock();
    return rc;
}

int bm_sd_write(uint32_t lba, uint32_t count, const void *buf)
{
    sd_lock();
    int rc = sdc_write(lba, count, (const uint8_t *)buf, 0, 0);
    sd_unlock();
    return rc;
}

/* the Amiga's hard disk images: may wait up to 20 ms for the next sectors */
int bm_sd_write_hold(uint32_t lba, uint32_t count, const void *buf)
{
    sd_lock();
    int rc = sdc_write(lba, count, (const uint8_t *)buf, SDC_ON, now_us());
    sd_unlock();
    return rc;
}

/* core 2, every round: what waited long enough goes to the card */
void bm_sd_service(void)
{
    if (!sdc_hn) return;
    sd_lock();
    sdc_tick(now_us());
    sd_unlock();
}

/* before the Pi goes: everything to the card. If another core stopped in the
   middle of a transfer, not for ever. */
static void sd_last_flush(void)
{
    uint64_t t0 = now_us();
    while (__atomic_exchange_n(&sd_lock_word, 1u, __ATOMIC_ACQUIRE))
        if (now_us() - t0 > 1000000u) return;
    sdc_flush();
    sd_unlock();
}

void bm_pi_reboot(void)
{
    {   /* Pi4000: floppies the Amiga wrote to go back to their ADF files first */
        extern void bm_adf_flush_all(void) __attribute__((weak));
        if (bm_adf_flush_all) bm_adf_flush_all();
    }
    {   /* the access point is told, or the next start's key exchange fails */
        extern void bm_wlan_sign_off(void) __attribute__((weak));
        if (bm_wlan_sign_off) bm_wlan_sign_off();
    }
    sd_last_flush();
    volatile uint32_t *rstc = (volatile uint32_t *)(PM_BASE + 0x1c);
    volatile uint32_t *wdog = (volatile uint32_t *)(PM_BASE + 0x24);
#ifdef __AARCH64EB__
#define SW(x) __builtin_bswap32(x)
#else
#define SW(x) (x)
#endif
    uint32_t r = SW(*rstc);
    *wdog = SW(0x5a000000u | 10u);
    *rstc = SW(0x5a000000u | (r & ~0x30u) | 0x20u);
    for (;;) __asm__ volatile("wfi");
}

/* Pi4000: switch off - as Linux's "poweroff" on a Pi (bcm2835_power_off):
   a watchdog restart into partition 63, which the firmware takes as "halt".
   The Pi then stays stopped (HDMI off) until it is unplugged and plugged in,
   or GPIO3 is pulled to ground. Card writes are done before this is called. */
void bm_pi_poweroff(void)
{
    sd_last_flush();
    volatile uint32_t *rstc = (volatile uint32_t *)(PM_BASE + 0x1c);
    volatile uint32_t *rsts = (volatile uint32_t *)(PM_BASE + 0x20);
    volatile uint32_t *wdog = (volatile uint32_t *)(PM_BASE + 0x24);
    uint32_t v = SW(*rsts);
    *rsts = SW(0x5a000000u | (v & 0xfffu) | 0x555u);      /* partition 63: halt */
    uint32_t r = SW(*rstc);
    *wdog = SW(0x5a000000u | 10u);
    *rstc = SW(0x5a000000u | (r & ~0x30u) | 0x20u);
    for (;;) __asm__ volatile("wfi");
}
