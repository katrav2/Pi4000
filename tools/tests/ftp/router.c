/* Pi4000 v1.99: the real router of the Amiga (bm_anet.c) between two network
 * cards of Linux: "amiga" (in a namespace of its own, 10.0.2.15) and "wlan"
 * (the home network, the Pi is 10.88.0.50 there). run.sh lets real FTP programs
 * talk through it. LOSS=n: every n-th packet is lost. */
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include "bm_hd.h"
#include "anet_host.h"
static struct bmhd_net net;
static struct netif wlan;
static int fa, fw, loss, cnt;
static uint8_t wmac[6] = { 0xdc, 0xa6, 0x32, 1, 2, 3 }, peer[6] = { 2, 0, 0, 0, 0, 0x99 };                 /* run.sh gives "wlan" this address */

struct netif *bm_net_nif(void) { return &wlan; }
uint32_t bm_wlan_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
uint32_t anet_us(void) { return bm_wlan_ms() * 1000; }
void anet_irq(void) {}
uint32_t bm_board_serial(void) { return 0x10a1b2c3u; }
const uint8_t *bm_wlan_mac(void) { return wmac; }
int bm_wlan_tx(const uint8_t *e, uint32_t n) { return write(fw, e, n) < 0; }
static ip4_addr_t dns; const ip_addr_t *dns_getserver(int i) { (void)i; return &dns; }
struct pbuf *pbuf_alloc(int l, u16_t n, int t) { (void)l; (void)t; struct pbuf *p = calloc(1, sizeof *p); p->payload = malloc(n); p->len = p->tot_len = n; return p; }
void pbuf_take(struct pbuf *p, const void *d, u16_t n) { memcpy(p->payload, d, n); }
void pbuf_free(struct pbuf *p) { free(p->payload); free(p); }
static int lost(void) { return loss && ++cnt % loss == 0; }
static err_t out(struct netif *nf, struct pbuf *p, const ip4_addr_t *a)
{
    (void)nf; (void)a; uint8_t e[1600];
    if (lost()) return 0;
    memcpy(e, peer, 6); memcpy(e + 6, wmac, 6); e[12] = 8; e[13] = 0; memcpy(e + 14, p->payload, p->tot_len);
    if (write(fw, e, 14 + p->tot_len) < 0) perror("wlan");
    return 0;
}
static int tap(const char *n) { struct ifreq r; memset(&r, 0, sizeof r); int f = open("/dev/net/tun", O_RDWR); r.ifr_flags = IFF_TAP | IFF_NO_PI; strcpy(r.ifr_name, n); if (f < 0 || ioctl(f, TUNSETIFF, &r)) { perror(n); exit(1); } return f; }
void bm_anet_attach(volatile struct bmhd_net *r); void bm_anet_poll(void); int bm_anet_from_wlan(const uint8_t *e, uint32_t n);
int main(void)
{
    setvbuf(stdout, 0, _IOLBF, 0);
    loss = getenv("LOSS") ? atoi(getenv("LOSS")) : 0;
    fa = tap("amiga"); fw = tap("wlan");
    wlan.output = out; wlan.ip.addr = inet_addr("10.88.0.50"); dns.addr = inet_addr("10.88.0.1");
    bm_anet_attach(&net);
    puts("ready");
    for (;;) {
        struct pollfd p[2] = { { fa, POLLIN, 0 }, { fw, POLLIN, 0 } };
        poll(p, 2, 50);
        uint8_t e[2000];
        if (p[0].revents & POLLIN) {
            int n = (int)read(fa, e, sizeof e);
            if (n > 0 && n <= (int)BMHD_NET_FRAME) { struct bmhd_netslot *s = &net.tx[net.tx_head % BMHD_NET_TX]; memcpy(s->d, e, n); s->len = n; net.tx_head++; }
        }
        bm_anet_poll();
        if (p[1].revents & POLLIN) {
            int n = (int)read(fw, e, sizeof e);
            if (n >= 42 && e[12] == 8 && e[13] == 6 && e[21] == 1 && !memcmp(e + 38, "\x0a\x58\x00\x32", 4)) {   /* who has the Pi? */
                uint8_t r[42];
                memcpy(r, e + 6, 6); memcpy(r + 6, wmac, 6); memcpy(r + 12, e + 12, 8); r[20] = 0; r[21] = 2;
                memcpy(r + 22, wmac, 6); memcpy(r + 28, e + 38, 4); memcpy(r + 32, e + 22, 10);
                if (write(fw, r, 42) < 0) perror("arp");
            } else if (n >= 34 && !lost()) bm_anet_from_wlan(e, n);
        }
        while (net.rx_tail != net.rx_head) { struct bmhd_netslot *s = &net.rx[net.rx_tail % BMHD_NET_RX]; if (write(fa, s->d, s->len) < 0) perror("amiga"); net.rx_tail++; }
    }
}
