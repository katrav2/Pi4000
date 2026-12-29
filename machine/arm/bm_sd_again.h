/* bm_sd_again.h - Pi4000 v1.88: when the SD card stumbles (issue #62).
 * Included by bm_sd.c, which holds the lock; no kernel calls in here:
 * tests/test_v188_sd_again.c runs it on the PC.
 *
 * Until v1.87 a transfer was tried three times and then failed - and so did
 * every one after it when the controller or the card had lost its way: the
 * Amiga asked to "replace volume Data", nothing could be saved any more, not
 * even log.txt. Now both are started again, as at power-on, and the transfer
 * is done once more. A card that does not come back is asked again every
 * three seconds, and in between every access fails at once instead of holding
 * up the core that also serves sound and network. Never a different card: what
 * belongs to one must not be written to another.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_SD_AGAIN_H
#define BM_SD_AGAIN_H
static uint64_t sda_down;               /* the card is away; asked again at this time */
static uint32_t sda_bad;                /* a sector (+1) that failed on a card that works otherwise */
static uint32_t sda_times;              /* restarts so far, for the log */
/* v1.95 (issue #62): for the message on the screen (bm_trouble.h) - with a card
   that does not answer the log cannot be written any more */
volatile uint32_t bm_sd_ev;              /* counts up with every trouble */
volatile int bm_sd_rc, bm_sd_gone;       /* the last error; 1 while the card is away */
volatile uint32_t bm_sd_lba, bm_sd_wr;   /* the transfer under way, or the last one */

/* 0: the same card is ready again */
static int sda_restart(void)
{
    static const uint32_t pause[3] = { 1000, 100000, 500000 };
    uint32_t cid[4];
    memcpy(cid, s_cid, sizeof cid);
    for (int i = 0; i < 3; i++) {
        delay_us(pause[i]);
        int rc = sd_init();
        if (rc) { kprintf("[BM-SD] start again: %d\n", rc); continue; }
        if (cid[0] != s_cid[0] || cid[1] != s_cid[1] || cid[2] != s_cid[2] || cid[3] != s_cid[3]) {
            kprintf("[BM-SD] this is another card - nothing is written to it\n");
            memcpy(s_cid, cid, sizeof cid);
            break;
        }
        sda_times++;
        sda_down = 0;
        bm_sd_gone = 0;
        return 0;
    }
    s_ready = 0;
    bm_sd_gone = 1; bm_sd_ev++;
    sda_down = now_us() + 3000000u;
    return -1;
}

static int sda_xfer(uint32_t lba, uint32_t count, uint8_t *buf, int is_read)
{
    bm_sd_lba = lba; bm_sd_wr = !is_read;
    if (sda_down) {
        if (now_us() < sda_down) return -40;
        if (sda_restart()) return -41;
        kprintf("[BM-SD] the card is back\n");
    } else if (!s_ready) return -1;             /* never started */
    int rc = xfer(lba, count, buf, is_read);
    if (!rc) { if (sda_bad > lba && sda_bad <= lba + count) sda_bad = 0; return 0; }
    if (sda_bad > lba && sda_bad <= lba + count) return rc;      /* that one again: known */
    bm_sd_rc = rc; bm_sd_ev++;
    kprintf("[BM-SD] starting the card again (%u)\n", sda_times + 1);
    if (sda_restart()) return rc;
    rc = xfer(lba, count, buf, is_read);
    if (!rc) kprintf("[BM-SD] done at the second go\n");
    else if (s_state == 4) sda_bad = lba + 1;       /* v1.97: only if the card is fine apart from that */
    return rc;
}
#endif
