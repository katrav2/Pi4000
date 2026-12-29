/* Pi4000 v1.72: the real USB driver (bm_xhci.c with bm_usb_pad.h) on the PC,
 * against a made-up xHCI controller and made-up devices. It checks what a
 * device gets to hear when it is plugged in and in which order, that a
 * refused request does not spoil the rest, and what arrives at the Amiga.
 * ./run.sh. SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>

static uint64_t ticks;
static void ring_bell(uint32_t slot, uint32_t target);
#define printf log_
static void log_(const char *f, ...);
#ifdef AGA_PI5                                                       /* v1.96: the Pi 500's side, two controllers (run.sh) */
static int board_up(void) { return 0; } static uintptr_t controller_at(unsigned n) { (void)n; return 0; } static int controller_up(uintptr_t b) { (void)b; return 0; }
#endif
#include "bm_xhci_host.c"
#undef printf

/* ---- what the driver wants from the rest ---------------------------------- */
uintptr_t aga_chip_base; uint32_t aga_chip_size;
volatile int aga_usb_audio_present; static int sound_dev;
void aga_usb_audio_run(int on) { (void)on; }
uint32_t aga_usb_audio_rate(void) { return 48000; } uint32_t aga_usb_audio_fill(void) { return 0; }
uint32_t aga_usb_audio_take(int16_t *d, uint32_t n) { (void)d; (void)n; return 0; }
int bm_osd_audio_usb(void) { return 0; }
int aga_mbox_property_slow(uint32_t *b, uint32_t n) { (void)b; (void)n; return 0; }
static int keys, mice; static unsigned mouse_b;
void frf_vcia_keyboard_raw(uint8_t r) { (void)r; keys++; }
void aga_virtual_mouse_update(int x, int y, unsigned b) { (void)x; (void)y; mouse_b = b; mice++; }
int frf_vcia_wheel_pair(uint8_t c) { (void)c; return 1; }
volatile uint64_t bm_m68k_start_tick; volatile int bm_kbjoy_layout, bm_rctrl_ramiga; int frf_vcia_osd_hotkey(uint8_t c, uint8_t u) { (void)c; (void)u; return 0; }
volatile int bm_pad_port1, bm_gpio_joy_mode;
static uint16_t joy[2]; static int fire[2]; static uint32_t seen, seen_id; static int seen_kind;
uint32_t bm_pad_setup(uint32_t key, int kind, int first, uint32_t raw, uint16_t *j) { (void)j; if (first) { seen = raw; seen_id = key; seen_kind = kind; } return raw; }
uint32_t bm_pad_map(uint32_t raw, int first, int *u, int *a) { (void)first; *u = *a = 0; return raw & 3; }
void aga_virtual_joy_set(int p, uint16_t j, int f) { joy[p] = j; fire[p] = f; }
void aga_virtual_pad_auto(int p, int a) { (void)p; (void)a; } void aga_virtual_pad_buttons(int p, uint32_t b) { (void)p; (void)b; }
static int loud;
static void log_(const char *f, ...) { if (!loud) return; va_list a; va_start(a, f); vprintf(f, a); va_end(a); }

/* ---- the devices ---------------------------------------------------------- */
struct mdev {
    const uint8_t *dd, *cfg; unsigned ncfg; const uint8_t *hid; unsigned nhid;
    int no_idle, no_str;             /* refuses these */
    void (*out)(struct mdev *, const uint8_t *, unsigned);
};
static struct mdev *dev;
static char heard[4096];                                             /* the requests, short */
static int halted, mps0ok;
static void say(const char *f, ...) { va_list a; va_start(a, f); size_t n = strlen(heard); vsnprintf(heard + n, sizeof heard - n, f, a); va_end(a); }
/* a control request: the bytes of the answer, -1 refused */
static int answer(const uint8_t *s, uint8_t *o, const uint8_t *in)
{
    unsigned t = s[0], r = s[1], v = s[2] | s[3] << 8, i = s[4] | s[5] << 8, len = s[6] | s[7] << 8, n = 0;
    if (t == 0x80 && r == 6 && v == 0x100) { memcpy(o, dev->dd, 18); n = 18; if (len == 18) say("D "); }
    else if (t == 0x80 && r == 6 && v == 0x200) { memcpy(o, dev->cfg, dev->ncfg); n = dev->ncfg; o[2] = (uint8_t)n; o[3] = (uint8_t)(n >> 8); say("C%u ", len == dev->ncfg ? 0 : len); }
    else if (t == 0x80 && r == 6 && v >> 8 == 3) { say("S%u ", v & 255); if (dev->no_str) return -1; memset(o, 0x41, 34); o[0] = 34; o[1] = 3; o[2] = 9; o[3] = 4; n = 34; }
    else if (t == 0x00 && r == 9) say("SET ");
    else if (t == 0x21 && r == 0x0a) { say("idle%u ", i); if (dev->no_idle) return -1; }
    else if (t == 0x21 && r == 0x0b) say("proto%u:%u ", i, v);
    else if (t == 0x81 && r == 6 && v == 0x2200) { say("R%u ", i); if (!dev->hid) return -1; memcpy(o, dev->hid, dev->nhid); n = dev->nhid; }
    else if (t == 0xc1 && r == 1) { say("magic "); n = 20; memset(o, 0, 20); }
    else if (t == 0xa1 && r == 1) { say("get%04x ", v); n = len; memset(o, 0, len); }
    else if (t == 0x21 && r == 9) say("set%04x:%02x%02x ", v, in ? in[0] : 0, in ? in[1] : 0);
    else { say("?%02x%02x ", t, r); return -1; }
    return (int)(n < len ? n : len);
}

/* ---- the controller ------------------------------------------------------- */
struct cons { volatile struct trb *t; unsigned i, cyc; } ccmd, cep[17][32];
static struct trb *evq; static unsigned evi, evc = 1;
static struct { volatile struct trb *trb; } inq[17][32]; static struct { uint8_t *p; uint32_t len; uint64_t a; int on; } want_in[17][32];
static void event(uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3)
{
    volatile uint32_t *e = evq[evi].d;
    put((uint32_t *)&e[0], d0); put((uint32_t *)&e[1], d1); put((uint32_t *)&e[2], d2); put((uint32_t *)&e[3], d3 | evc);
    if (++evi == 256) { evi = 0; evc ^= 1; }
}
static volatile uint32_t *cons_next(struct cons *c)
{
    for (;;) {
        volatile uint32_t *t = c->t[c->i].d;
        if ((get(&t[3]) & 1u) != c->cyc) return 0;
        if (((get(&t[3]) >> 10) & 63) == TRB_LINK) { if (get(&t[3]) & 2) c->cyc ^= 1; c->i = 0; continue; }
        c->i++;
        return t;
    }
}
static uint64_t ad(const volatile void *p) { return (uint64_t)(uintptr_t)p; }
static int cur_slot, busy_slots[17];
static void ep_from_ctx(int slot, volatile uint32_t *ec, int dci)
{
    uint64_t q = get(&ec[2]) | (uint64_t)get(&ec[3]) << 32;
    cep[slot][dci].t = (volatile struct trb *)(uintptr_t)(q & ~15ull); cep[slot][dci].i = 0; cep[slot][dci].cyc = q & 1;
    want_in[slot][dci].on = 0;
}
static void ring_bell(uint32_t slot, uint32_t target)
{
    volatile uint32_t *t;
    if (!slot) {
        while ((t = cons_next(&ccmd))) {
            uint32_t d3 = get(&t[3]), ty = d3 >> 10 & 63, s = d3 >> 24, ep = d3 >> 16 & 31, code = 1;
            uint64_t p = get(&t[0]) | (uint64_t)get(&t[1]) << 32;
            volatile uint32_t *in = (volatile uint32_t *)(uintptr_t)p;
            if (ty == TRB_ENABLE_SLOT) { for (s = 1; busy_slots[s]; s++) ; busy_slots[s] = 1; cur_slot = (int)s; }
            else if (ty == TRB_DISABLE_SLOT) busy_slots[s] = 0;
            else if (ty == TRB_ADDRESS) { ep_from_ctx((int)s, in + 2 * 8, 1); halted = 0; }
            else if (ty == TRB_CONFIG_EP) for (int d = 2; d < 32; d++) { if (get(&in[1]) >> d & 1) ep_from_ctx((int)s, in + (1 + d) * 8, d); }
            else if (ty == TRB_RESET_EP) { if (ep == 1 && !halted) code = 19; halted = halted == 1 ? 2 : halted; }
            else if (ty == TRB_STOP_EP) { if (ep == 1 && halted) code = 19; }
            else if (ty == TRB_SET_DEQ) { if (ep == 1 && halted == 1) code = 19; else { cep[s][ep].t = (volatile struct trb *)(uintptr_t)((p & ~15ull) - 16 * (((p & ~15ull) - ad(slot_ep0[s])) / 16));
                                              cep[s][ep].i = (unsigned)(((p & ~15ull) - ad(slot_ep0[s])) / 16); cep[s][ep].cyc = p & 1; halted = 0; } }
            event((uint32_t)ad(t), (uint32_t)(ad(t) >> 32), code << 24, TRB_EV_CMD << 10 | s << 24);
        }
        return;
    }
    if (target == 1) {
        static uint8_t setup[8], buf[2048]; static int got; static uint8_t *data;
        if (halted) return;                                          /* halted: nothing moves */
        while ((t = cons_next(&cep[slot][1]))) {
            uint32_t ty = get(&t[3]) >> 10 & 63;
            if (ty == TRB_SETUP) {
                uint32_t a = get(&t[0]), b = get(&t[1]);
                for (int k = 0; k < 4; k++) { setup[k] = (uint8_t)(a >> 8 * k); setup[4 + k] = (uint8_t)(b >> 8 * k); }
                data = 0; got = setup[6] | setup[7] << 8 ? -2 : answer(setup, buf, 0);
                if (got == -1) goto stall;
            } else if (ty == TRB_DATA) {
                data = (uint8_t *)(uintptr_t)(get(&t[0]) | (uint64_t)get(&t[1]) << 32);
                got = answer(setup, buf, data);
                if (got == -1) goto stall;
                if (setup[0] & 0x80) memcpy(data, buf, (size_t)got);
            } else if (ty == TRB_STATUS)
                event((uint32_t)ad(t), (uint32_t)(ad(t) >> 32), 1u << 24, TRB_EV_TRANSFER << 10 | 1u << 16 | slot << 24);
            continue;
stall:      halted = 1;
            event((uint32_t)ad(t), (uint32_t)(ad(t) >> 32), 6u << 24, TRB_EV_TRANSFER << 10 | 1u << 16 | slot << 24);
            return;
        }
        return;
    }
    while ((t = cons_next(&cep[slot][target]))) {
        uint8_t *p = (uint8_t *)(uintptr_t)(get(&t[0]) | (uint64_t)get(&t[1]) << 32); uint32_t len = get(&t[2]) & 0x1ffff;
        if (target & 1) { want_in[slot][target].p = p; want_in[slot][target].len = len; want_in[slot][target].a = ad(t); want_in[slot][target].on = 1; }
        else {
            event((uint32_t)ad(t), (uint32_t)(ad(t) >> 32), 1u << 24, TRB_EV_TRANSFER << 10 | target << 16 | slot << 24);
            say("out%u:%02x%02x%02x ", len, p[0], p[1], p[2]);
            if (dev->out) dev->out(dev, p, len);
        }
    }
}
static int last_slot(void) { return cur_slot; }
static void send_ep(int slot, int dci, const uint8_t *d, unsigned n)
{
    assert(want_in[slot][dci].on && n <= want_in[slot][dci].len);
    want_in[slot][dci].on = 0;
    memcpy(want_in[slot][dci].p, d, n);
    event((uint32_t)want_in[slot][dci].a, (uint32_t)(want_in[slot][dci].a >> 32), (n < want_in[slot][dci].len ? 13u : 1u) << 24 | (want_in[slot][dci].len - n),
          TRB_EV_TRANSFER << 10 | (uint32_t)dci << 16 | (uint32_t)slot << 24);
}
static void turn(void)                                               /* the main loop, once round */
{
    volatile uint32_t *e;
    while ((e = evt_next())) { evt_other(e); evt_done(); }
    pads_service();
    while ((e = evt_next())) { evt_other(e); evt_done(); }
}
#define SEND(dci, ...) do { uint8_t b_[] = { __VA_ARGS__ }; send_ep(last_slot(), dci, b_, sizeof b_); turn(); } while (0)
static void plug(struct mdev *m, int speed) { dev = m; heard[0] = 0; joy[0] = joy[1] = 0; seen = 0; setup_device(1, 0, speed, -1, 0, 0); turn(); if (loud) printf("  %s\n", heard); }
static void unplug(void) { dev_remove(last_slot()); assert(!frf_tinyusb_gamepad_count() && !bm_pad_refused && !neps); }
static void expect(const char *w) { if (strcmp(heard, w)) { printf("heard:    %s\nexpected: %s\n", heard, w); exit(1); } }

#define DD(cls, v, p, a, b, c) { 18, 1, 0, 2, cls, 0, 0, 8, (v) & 255, (v) >> 8, (p) & 255, (p) >> 8, 0, 1, a, b, c, 1 }
#define CH(n, itfs) 9, 2, n, 0, itfs, 1, 0, 0x80, 50
#define ITF(n, eps, c, s, p) 9, 4, n, 0, eps, c, s, p, 0
#define EP(a, m, i) 7, 5, a, 3, m, 0, i
#define HD(len) 9, 0x21, 0x11, 1, 0, 1, 0x22, (len) & 255, (len) >> 8

static void sw_out(struct mdev *m, const uint8_t *d, unsigned n)
{
    (void)m; (void)n;
    if (d[0] == 0x80 && d[1] != 4) { uint8_t r[64] = { 0x81, d[1] }; send_ep(last_slot(), 3, r, 64); }
}

#ifdef AGA_PI5
/* The made-up controller's own state, once for each of the two */
#define HW(X) X(ccmd) X(cep) X(evq) X(evi) X(evc) X(want_in) X(cur_slot) X(busy_slots) X(halted) X(dev)
static struct {
#define X(v) __typeof__(v) v;
    HW(X)
#undef X
} hw[2];
static void use(unsigned n)
{
    static unsigned at;
    if (n != at) {
#define X(v) memcpy(&hw[at].v, &v, sizeof v); memcpy(&v, &hw[n].v, sizeof v);
        HW(X)
#undef X
        at = n;
    }
    use_controller(n);
}
static void second_up(uintptr_t mem)                                 /* the second controller, as main() does the first */
{
    use(1);
    csz = 32; rt = op = mem; db = 0;
    dcbaa = dma_alloc(17 * 8, 64);
    ring_init(&cmd, 64, 1); ccmd.t = cmd.t; ccmd.i = 0; ccmd.cyc = 1;
    ring_init(&evt, 256, 0); evq = (struct trb *)evt.t; evi = 0; evc = 1;
    use(0);
}
#define X20(b2, b3) 0, 20, b2, b3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
/* Two controllers of the same make, one on each USB controller: both are slot 1 there */
static void two(struct mdev *x, struct mdev *kbd, struct mdev *bad)
{
    use(0); plug(x, 1); assert(last_slot() == 1 && frf_tinyusb_gamepad_count() == 1);
    use(1); plug(x, 1); assert(last_slot() == 1 && !bm_pad_refused && frf_tinyusb_gamepad_count() == 2);
    assert(pads[0].slot == 1 && pads[1].slot == 0x101);
    use(0); SEND(3, X20(1, 0x10)); assert(joy[1] == 0x100 && fire[1] && !joy[0] && !fire[0]);      /* the first: port 2 */
    use(1); SEND(3, X20(8, 0)); assert(joy[0] == 3 && !fire[0] && joy[1] == 0x100 && fire[1]);      /* the second: port 1 */
    /* the first goes: the second stays, and its place is free again for the next */
    use(0); dev_remove(1); assert(frf_tinyusb_gamepad_count() == 1 && !joy[1] && !fire[1] && joy[0] == 3);
    use(1); SEND(3, X20(0, 0x20)); assert(!joy[0] && neps == 1);
    use(0); plug(x, 1); assert(frf_tinyusb_gamepad_count() == 2 && pads[0].slot == 1); SEND(3, X20(0, 0x10)); assert(fire[1]);
    /* a third finds both places taken, and says so only as long as it is plugged in; a keyboard with its slot number elsewhere changes nothing */
    use(1); plug(x, 1); assert(last_slot() == 2 && bm_pad_refused == 0x045e028eu && frf_tinyusb_gamepad_count() == 2);
    use(0); plug(kbd, 1); assert(last_slot() == 2); dev_remove(2); assert(bm_pad_refused);
    use(1); dev_remove(2); assert(!bm_pad_refused && frf_tinyusb_gamepad_count() == 2);
    dev_remove(1); use(0); dev_remove(1); assert(!frf_tinyusb_gamepad_count() && !neps && !pads[0].slot && !pads[1].slot);
    /* plugged from one side to the other, again and again: the memory for it is used again */
    uintptr_t used = 0;
    for (int i = 0; i < 40; i++) {
        use(i & 1); plug(x, 1); assert(frf_tinyusb_gamepad_count() == 1); SEND(3, X20(0, 0x10)); assert(fire[1]); unplug();
        if (i == 3) used = dma_next;
    }
    assert(used == dma_next);
    use(1); plug(bad, 1); assert(bm_pad_refused); unplug();
    use(0);
    puts("two USB controllers (Pi 500, Pi 5): ok");
}
#endif

int main(int argc, char **argv)
{
    loud = argc > 1 && argv[1][0] == '-';
    /* below 4 GB as on the Pi: the driver's memory, and registers nobody reads */
    size_t sz = 4u << 20;
    uint8_t *mem = mmap((void *)0x10000000, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(mem != MAP_FAILED);
    dma_next = (uintptr_t)mem + 65536; dma_end = (uintptr_t)mem + sz; csz = 32;
    rt = op = (uintptr_t)mem; db = 0;
    dcbaa = dma_alloc(17 * 8, 64);
    ring_init(&cmd, 64, 1); ccmd.t = cmd.t; ccmd.cyc = 1;
    ring_init(&evt, 256, 0); evq = (struct trb *)evt.t;
    scratch = dma_alloc(1024, 64);
    uint8_t *guard = dma_alloc(64, 64); memset(guard, 0x5a, 64);

    /* keyboard and mouse in one: exactly what it heard until v1.71 */
    static const uint8_t kd[] = DD(0, 0x046d, 0xc31c, 1, 2, 0);
    static const uint8_t kc[] = { CH(59, 2), ITF(0, 1, 3, 1, 1), HD(65), EP(0x81, 8, 10), ITF(1, 1, 3, 1, 2), HD(52), EP(0x82, 4, 10) };
    static const uint8_t mh[52] = { 5, 1, 9, 2, 0xa1, 1, 9, 1, 0xa1, 0, 5, 9, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3, 0x75, 1, 0x81, 2, 0x95, 1, 0x75, 5, 0x81, 3,
                                    5, 1, 9, 0x30, 9, 0x31, 9, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 3, 0x81, 6, 0xc0, 0xc0 };
    struct mdev k = { kd, kc, sizeof kc, mh, sizeof mh, 0, 0, 0 };
    plug(&k, 1); expect("D C9 C0 SET proto0:0 idle0 proto1:0 R1 proto1:1 ");
    SEND(3, 0, 0, 4, 0, 0, 0, 0, 0); assert(keys == 1);
    SEND(5, 1, 2, 3, 0); assert(mice == 1 && mouse_b == 1);
    unplug();
    /* a receiver for keyboard and mouse with a third HID interface: that one is left alone, as before */
    static const uint8_t rc_[] = { CH(84, 3), ITF(0, 1, 3, 1, 1), HD(65), EP(0x81, 8, 10), ITF(1, 1, 3, 1, 2), HD(52), EP(0x82, 4, 10), ITF(2, 1, 3, 0, 0), HD(30), EP(0x83, 32, 2) };
    struct mdev r = { kd, rc_, sizeof rc_, mh, sizeof mh, 0, 0, 0 };
    plug(&r, 1); expect("D C9 C0 SET proto0:0 idle0 proto1:0 R1 proto1:1 "); assert(!bm_pad_refused); unplug();

    /* an Xbox 360 look-alike with Microsoft's number (8BitDo): the header not with 9 bytes, the names before SET_CONFIGURATION, the light, the last request */
    static const uint8_t xc[] = { CH(48, 1), ITF(0, 2, 0xff, 0x5d, 1), 16, 0x21, 0, 1, 1, 0x24, 0x81, 0x14, 3, 0, 3, 0x13, 1, 0, 3, 0, EP(0x81, 32, 4), EP(1, 32, 8) };
    static const uint8_t xd[] = DD(0xff, 0x045e, 0x028e, 1, 2, 3);
    struct mdev x = { xd, xc, sizeof xc, 0, 0, 0, 0, 0 };
    plug(&x, 1); expect("D C0 C0 S0 S2 S1 S3 SET out3:010306 magic ");
    assert(frf_tinyusb_gamepad_count() == 1);
    SEND(3, 0, 20, 1, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); assert(joy[1] == 0x100 && fire[1] && seen == 1 && seen_kind == 1);
    unplug();
    /* another maker's (GameSir, Logitech F310 on X), and one that refuses the names: the rest goes on */
    static const uint8_t gd[] = DD(0xff, 0x3537, 0x1004, 1, 2, 3);
    x.dd = gd; x.no_str = 1;
    plug(&x, 1); expect("D C9 C0 S0 SET out3:010306 magic ");
    SEND(3, 0, 20, 0, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); assert(seen == 2 && seen_id == 0x35371004);
    unplug();

    /* an old low-speed joystick: 8 bytes a packet, a report of 9; it refuses SET_IDLE */
    static const uint8_t jh[] = { 5, 1, 9, 4, 0xa1, 1, 0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, 7, 9, 0x30, 9, 0x31, 9, 0x36, 9, 0x37, 9, 0x38, 9, 0x40, 9, 0x41, 0x81, 2,
                                  5, 9, 0x19, 1, 0x29, 16, 0x25, 1, 0x75, 1, 0x95, 16, 0x81, 2, 0xc0 };
    static const uint8_t jc[] = { CH(34, 1), ITF(0, 1, 3, 0, 0), HD(sizeof jh), EP(0x81, 8, 10) }, jd[] = DD(0, 0x0583, 0x2060, 0, 0, 0);
    struct mdev j = { jd, jc, sizeof jc, jh, sizeof jh, 1, 0, 0 };
    plug(&j, 2); expect("D C9 C0 SET idle0 R0 ");
    SEND(3, 128, 128, 0, 0, 0, 0, 0, 0, 0); SEND(3, 255, 128, 0, 0, 0, 0, 0, 1, 1); assert(joy[1] == 3 && seen == 0x101);
    unplug();
    /* directions and buttons under IDs of their own */
    static const uint8_t sh[] = { 5, 1, 9, 5, 0xa1, 1, 0x85, 1, 0x15, 0, 0x25, 2, 0x75, 8, 0x95, 2, 9, 0x30, 9, 0x31, 0x81, 2, 0x85, 2, 5, 9, 0x19, 1, 0x29, 8, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2, 0xc0 };
    static const uint8_t sc[] = { CH(59, 2), ITF(0, 1, 3, 0, 0), HD(sizeof sh), EP(0x81, 8, 10), ITF(1, 1, 3, 0, 0), HD(sizeof sh), EP(0x82, 8, 10) };
    struct mdev s = { jd, sc, sizeof sc, sh, sizeof sh, 0, 0, 0 };
    plug(&s, 1); expect("D C9 C0 SET idle0 R0 idle1 R1 ");
    assert(frf_tinyusb_gamepad_count() == 2);                        /* an adapter with an interface for each socket */
    SEND(3, 1, 0, 1); assert(joy[1] == 0x300); SEND(3, 2, 2); assert(joy[1] == 0x300 && seen == 2); SEND(3, 1, 1, 1); assert(!joy[1] && seen == 2);
    SEND(5, 1, 2, 1); assert(joy[0] == 3 && !joy[1]);
    unplug();

    /* PlayStation 4: a sound device too, but it stays a controller */
    static const uint8_t ph[] = { 5, 1, 9, 5, 0xa1, 1, 0x85, 1, 9, 0x30, 9, 0x31, 9, 0x32, 9, 0x35, 0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, 4, 0x81, 2, 9, 0x39, 0x15, 0, 0x25, 7, 0x75, 4, 0x95, 1, 0x81, 0x42,
                                  5, 9, 0x19, 1, 0x29, 14, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 14, 0x81, 2, 6, 0, 0xff, 9, 0x20, 0x75, 6, 0x95, 1, 0x81, 2, 5, 1, 9, 0x33, 9, 0x34, 0x26, 0xff, 0, 0x75, 8, 0x95, 2, 0x81, 2,
                                  6, 0, 0xff, 9, 0x21, 0x95, 54, 0x81, 2, 0xc0 };
    static const uint8_t pc[] = { CH(83, 3), ITF(0, 0, 1, 1, 0), ITF(1, 0, 1, 2, 0), 9, 4, 1, 1, 1, 1, 2, 0, 0, 11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xbb, 0, 7, 5, 4, 9, 0xc4, 0, 4,
                                  ITF(3, 1, 3, 0, 0), HD(sizeof ph), EP(0x84, 64, 5) };
    static const uint8_t pd[] = DD(0, 0x054c, 0x09cc, 1, 2, 0);
    struct mdev p = { pd, pc, sizeof pc, ph, sizeof ph, 0, 0, 0 };
    plug(&p, 1); expect("D C9 C0 S0 S2 S1 SET idle3 R3 "); assert(!ua.found && !sound_dev);
    { uint8_t q[64] = { 1, 128, 128, 128, 128, 8 }; send_ep(last_slot(), 9, q, 64); turn(); q[5] = 0x22; q[6] = 0x20; send_ep(last_slot(), 9, q, 64); turn(); }
    assert(joy[1] == 3 && seen == (PB_S | PB_START) && seen_kind == 2);
    unplug();

    /* PlayStation 3 */
    static const uint8_t p3[] = DD(0, 0x054c, 0x0268, 1, 2, 0);
    static const uint8_t p3c[] = { CH(41, 1), ITF(0, 2, 3, 0, 0), HD(148), EP(2, 64, 1), EP(0x81, 64, 1) };
    struct mdev q3 = { p3, p3c, sizeof p3c, 0, 0, 0, 0, 0 };
    plug(&q3, 1); expect("D C9 C0 S0 S2 S1 SET get03f2 get03f5 set03f4:420c ");
    { uint8_t q[49] = { 1, 0, 0x18, 0x44, 1, 0, 128, 128, 128, 128 }; send_ep(last_slot(), 3, q, 49); turn(); }
    assert(joy[1] == 0x100 && seen == (PB_START | PB_S | PB_L1 | PB_HOME));
    unplug();

    /* Switch Pro: hello, fast, hello, stay, full reports, light - each after the answer */
    static const uint8_t wd[] = DD(0, 0x057e, 0x2009, 1, 2, 3);
    static const uint8_t wc[] = { CH(41, 1), ITF(0, 2, 3, 0, 0), HD(203), EP(0x81, 64, 8), EP(1, 64, 8) };
    struct mdev w = { wd, wc, sizeof wc, 0, 0, 0, 0, sw_out };
    plug(&w, 1);
    for (int i = 0; i < 2000; i++) { ticks += 1000; turn(); }
    expect("D C9 C0 S0 S2 S1 S3 SET out64:800200 out64:800300 out64:800200 out64:800400 out64:010000 out64:010100 ");
    { uint8_t q[64] = { 0x30, 1, 0x91, 0x04, 0x12, 0x01, 0, 8, 0x80, 0, 8, 0x80 }; send_ep(last_slot(), 3, q, 64); turn(); }
    assert(joy[1] == 1 && seen == (PB_S | PB_START | PB_HOME));
    unplug();
    /* one that never answers is asked on, and everything else goes on */
    w.out = 0; plug(&w, 1); for (int i = 0; i < 3000; i++) { ticks += 1000; turn(); }
    assert(strstr(heard, "out64:010100")); unplug();

    /* Xbox One: on, light, ready; the Xbox button is answered */
    static const uint8_t od[] = DD(0xff, 0x045e, 0x02ea, 1, 2, 3);
    static const uint8_t oc[] = { CH(50, 2), ITF(0, 2, 0xff, 0x47, 0xd0), EP(1, 64, 4), EP(0x81, 64, 4), ITF(1, 0, 0xff, 0x47, 0xd0), ITF(2, 0, 0xff, 0x47, 0xd0) };
    struct mdev o = { od, oc, sizeof oc, 0, 0, 0, 0, 0 };
    plug(&o, 1); expect("D C9 C0 S0 S2 S1 S3 SET out5:052001 out5:052002 out7:0a2003 out6:062004 ");
    SEND(3, 0x20, 0, 5, 14, 0x24, 0x18, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); assert(joy[1] == 3 && seen == (PB_E | PB_START | PB_L1 | PB_L2));
    heard[0] = 0; SEND(3, 7, 0x30, 9, 2, 1, 0x5b); expect("out13:012009 "); assert(seen & PB_HOME);
    SEND(3, 7, 0x30, 10, 2, 0, 0x5b); assert(!(seen & PB_HOME));
    unplug();

    /* the first Xbox */
    static const uint8_t bd[] = DD(0, 0x045e, 0x0289, 0, 0, 0), bc[] = { CH(32, 1), ITF(0, 2, 0x58, 0x42, 0), EP(0x82, 32, 4), EP(2, 32, 4) };
    struct mdev b = { bd, bc, sizeof bc, 0, 0, 0, 0, 0 };
    plug(&b, 1); expect("D C9 C0 SET ");
    SEND(5, 0, 20, 0x14, 0, 255, 0, 0, 0, 0, 200, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); assert(joy[1] == 0x300 && seen == (PB_S | PB_START | PB_L1));
    unplug();

    /* cannot be used: said so, and forgotten when it is pulled out. A device that is no controller is not */
    static const uint8_t zc[] = { CH(25, 1), ITF(0, 1, 0xff, 0x5d, 1), EP(0x81, 8, 4) };
    struct mdev z = { gd, zc, sizeof zc, 0, 0, 0, 0, 0 };
    plug(&z, 1); assert(bm_pad_refused == 0x35371004u && !frf_tinyusb_gamepad_count()); unplug();
    static const uint8_t uh[] = { 6, 0, 0xff, 9, 1, 0xa1, 1, 0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, 8, 9, 1, 0x81, 2, 0xc0 };
    static const uint8_t uc[] = { CH(34, 1), ITF(0, 1, 3, 0, 0), HD(sizeof uh), EP(0x81, 8, 10) };
    struct mdev u = { jd, uc, sizeof uc, uh, sizeof uh, 0, 0, 0 };
    plug(&u, 1); assert(!bm_pad_refused); unplug();

    /* v1.97: an Arduino Leonardo as keyboard (an adapter for an Amiga keyboard): a serial port and one HID interface
       without the boot protocol; mouse under report ID 1, keys under 2, as the Arduino libraries Mouse and Keyboard have them */
#define AMOUSE 5, 1, 9, 2, 0xa1, 1, 9, 1, 0xa1, 0, 0x85, 1, 5, 9, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3, 0x75, 1, 0x81, 2, 0x95, 1, 0x75, 5, 0x81, 3, \
               5, 1, 9, 0x30, 9, 0x31, 9, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 3, 0x81, 6, 0xc0, 0xc0
#define AKEYS  5, 1, 9, 6, 0xa1, 1, 0x85, 2, 5, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2, 0x95, 1, 0x75, 8, 0x81, 3, \
               0x95, 6, 0x75, 8, 0x15, 0, 0x25, 0x73, 5, 7, 0x19, 0, 0x29, 0x73, 0x81, 0, 0xc0
#define ASTICK 5, 1, 9, 4, 0xa1, 1, 0x85, 3, 5, 9, 0x19, 1, 0x29, 8, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2, 5, 1, 9, 0x30, 9, 0x31, 0x15, 0, 0x26, 0xff, 0, 0x75, 8, 0x95, 2, 0x81, 2, 0xc0
#define ACFG(n) CH(100, 3), 8, 11, 0, 2, 2, 2, 1, 0, ITF(0, 1, 2, 2, 0), 5, 0x24, 0, 0x10, 1, 5, 0x24, 1, 1, 1, 4, 0x24, 2, 6, 5, 0x24, 6, 0, 1, EP(0x81, 16, 64), \
                ITF(1, 2, 10, 0, 0), 7, 5, 2, 2, 64, 0, 0, 7, 5, 0x83, 2, 64, 0, 0, ITF(2, 1, 3, 0, 0), HD(n), EP(0x84, 64, 1)
    {
        static const uint8_t ad_[] = DD(0xef, 0x2341, 0x8036, 1, 2, 3), nd[] = DD(0, 0x1234, 0x5678, 1, 2, 3);
        static const uint8_t ah[] = { AMOUSE, AKEYS }, as_[] = { AKEYS, ASTICK };
        static const uint8_t ac[] = { ACFG(sizeof ah) }, asc[] = { ACFG(sizeof as_) };
        struct mdev a = { ad_, ac, sizeof ac, ah, sizeof ah, 0, 0, 0 };
        keys = mice = 0; memset(&native_keyboard, 0, sizeof native_keyboard);
        plug(&a, 1); assert(!strstr(heard, "proto") && !bm_pad_refused && !frf_tinyusb_gamepad_count() && neps == 1 && eps[0].kind == 1 && eps[0].k.id == 2);
        SEND(9, 2, 0, 0, 4, 0, 0, 0, 0, 0); assert(keys == 1);                                      /* A */
        SEND(9, 2, 2, 0, 4, 5, 0, 0, 0, 0); assert(keys == 3);                                      /* and Shift, B */
        SEND(9, 1, 1, 5, 0xfb, 0); assert(keys == 3 && mice == 1 && mouse_b == 1);                  /* the mouse: no key goes up */
        SEND(9, 2, 0, 0, 0, 0, 0, 0, 0, 0); assert(keys == 6);
        SEND(9, 2, 0, 0); SEND(9, 7, 0, 0, 9, 9, 9, 9, 9, 9); assert(keys == 6 && mice == 1);       /* too short, unknown: nothing */
        unplug();
        /* with a joystick under ID 3: both work */
        struct mdev b2 = { ad_, asc, sizeof asc, as_, sizeof as_, 0, 0, 0 };
        plug(&b2, 1); assert(frf_tinyusb_gamepad_count() == 1);
        SEND(9, 2, 0, 0, 4, 0, 0, 0, 0, 0); assert(keys == 7);
        SEND(9, 3, 1, 128, 128); SEND(9, 3, 1, 255, 128); assert(joy[1] == 3 && fire[1] && keys == 7);
        SEND(9, 2, 0, 0, 0, 0, 0, 0, 0, 0); assert(keys == 8 && joy[1] == 3);
        unplug();
        /* the same from a controller of the shop: a controller, as before */
        b2.dd = nd; plug(&b2, 1); assert(frf_tinyusb_gamepad_count() == 1 && !eps[0].k.ok); SEND(9, 2, 0, 0, 4, 0, 0, 0, 0, 0); assert(keys == 8); unplug();
    }

#ifdef AGA_PI5
    x.dd = xd; x.no_str = 0;
    second_up((uintptr_t)mem);
    two(&x, &k, &z);
#endif
    for (int i = 0; i < 64; i++) assert(guard[i] == 0x5a);           /* the buffer for the descriptors was enough */
    puts("USB driver with controllers: ok");
    return 0;
}
