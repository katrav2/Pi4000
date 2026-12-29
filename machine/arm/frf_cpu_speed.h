/* Pi4000 v1.37: the CPU speed brake's arithmetic, apart from the JIT so it can
 * be tested on a PC (tests/test_v137_cpu_speed.c). ExecutionLoop.c calls it
 * between translated units with the 68k instructions run so far and the time.
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_CPU_SPEED_H
#define FRF_CPU_SPEED_H
#include <stdint.h>

/* One atomic snapshot for the menu, disk service and JIT. Only the JIT
   clears PENDING, after installing the limiter at a unit boundary. */
#define FRF_SPEED_PENDING 0x80000000u
extern uint32_t frf_cpu_ips;

static inline void frf_speed_request(uint32_t ips)
{
    uint32_t old = __atomic_load_n(&frf_cpu_ips, __ATOMIC_RELAXED);
    if ((old & ~FRF_SPEED_PENDING) != ips)
        __atomic_store_n(&frf_cpu_ips, ips | FRF_SPEED_PENDING, __ATOMIC_RELEASE);
}

static inline int frf_speed_ack(uint32_t request)
{
    /* A newer menu selection must stay pending. */
    return __atomic_compare_exchange_n(&frf_cpu_ips, &request, request & ~FRF_SPEED_PENDING,
                                0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

typedef struct {
    uint32_t ips;          /* the speed it was started with, 0 = off      */
    uint64_t t, ins;       /* time and instruction count at the last call */
    int64_t  credit;       /* instructions x timer ticks still allowed    */
} frf_thr_t;

/* v1.99 (issue #74): the drawing of the built-in graphics card is 68k code, but
   stands for the card's own blitter: it does not count. With the CPU at 14 MHz a
   window scrolled visibly from top to bottom. pc: where the unit that just ran
   began; frf_card_*: the driver's code, 0 bytes = no card. The 68k waits for it
   meanwhile: the time does not count either, or it would run fast afterwards. */
extern uint32_t frf_card_lo, frf_card_size;
static inline void frf_thr_card(frf_thr_t *s, uint64_t now, uint64_t ins, uint32_t pc)
{
    if (pc - __atomic_load_n(&frf_card_lo, __ATOMIC_RELAXED) < __atomic_load_n(&frf_card_size, __ATOMIC_ACQUIRE)) {
        uint64_t dt = now - s->t;
        if (s->credit < 0) {                       /* what the CPU still owes is waited for once */
            if (dt > 1u << 30) dt = 1u << 30;
            s->credit += (int64_t)(dt * s->ips);
            if (s->credit > 0) s->credit = 0;
        }
        s->ins = ins;
        s->t = now;
    }
}

/* Returns the timer ticks to wait before the 68k may go on (0 = go now).
   f: timer ticks a second. At most 1 ms is saved up (a 68k asleep on STOP
   does not get to run fast afterwards), at most 20 ms owed. */
static inline uint64_t frf_thr_step(frf_thr_t *s, uint64_t now, uint64_t ins, uint32_t ips, uint64_t f)
{
    if (!ips) { s->ips = 0; return 0; }
    if (ips != s->ips) { s->ips = ips; s->t = now; s->ins = ins; s->credit = 0; return 0; }
    uint64_t dt = now - s->t;
    if (dt > f) dt = f;
    s->t = now;
    int64_t cap = (int64_t)ips * (int64_t)(f / 1000u);
    s->credit += (int64_t)(dt * ips);
    if (s->credit > cap) s->credit = cap;
    s->credit -= (int64_t)(ins - s->ins) * (int64_t)f;
    s->ins = ins;
    if (s->credit < -20 * cap) s->credit = -20 * cap;
    if (s->credit >= 0) return 0;
    return (uint64_t)((-s->credit + (int64_t)ips - 1) / (int64_t)ips);
}
#endif
