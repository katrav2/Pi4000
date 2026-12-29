#!/usr/bin/env python3
"""Pi4000: two dumps of the same disk (host dump, two adapters) side by side.

For every track both have: the length of the turn, the 4489 syncs, and for each
sync of the first dump the one of the second whose 160 bits behind it are the
same; then how many of the next bits differ. A disk read the same way by both
gives 0 everywhere; a track one of them reads wrongly stands out.
  compare.py a.raw b.raw [bits after a sync, default 8192]
SPDX-License-Identifier: MIT"""
import struct, sys

SYNC = '0100010010001001'


def load(name):
    tracks = {}
    with open(name, 'rb') as f:
        while True:
            h = f.read(12)
            if len(h) < 12:
                break
            magic, t, n = struct.unpack('<III', h)
            if magic != 0x4b525254:
                sys.exit('%s: not a dump' % name)
            b = f.read((n + 7) // 8)
            tracks[t] = bin(int.from_bytes(b, 'big'))[2:].zfill(len(b) * 8)[:n]
    return tracks


def syncs(s):
    out, i = [], s.find(SYNC)
    while i >= 0:
        out.append(i + 16)
        i = s.find(SYNC, i + 1)
    return out


def take(s, at, n):                  # n bits from at, round the turn
    s2 = s + s
    return s2[at % len(s):at % len(s) + n]


def diff(a, b):
    n = min(len(a), len(b))
    return sum(1 for i in range(n) if a[i] != b[i]), n


def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    span = int(sys.argv[3]) if len(sys.argv) > 3 else 8192
    worst = []
    print('track   bits A   bits B  syncs A/B  matched   bits differing')
    for t in sorted(set(a) & set(b)):
        sa, sb = syncs(a[t]), syncs(b[t])
        keys = {}
        for p in sb:
            keys.setdefault(take(b[t], p, 160), p)
        matched, bad, total, first_bad = 0, 0, 0, None
        for p in sa:
            q = keys.get(take(a[t], p, 160))
            if q is None:
                continue
            matched += 1
            d, n = diff(take(a[t], p, span), take(b[t], q, span))
            bad += d
            total += n
            if d and first_bad is None:
                x, y = take(a[t], p, span), take(b[t], q, span)
                first_bad = (p, next(i for i in range(min(len(x), len(y))) if x[i] != y[i]))
        flag = ''
        if not sa and not sb:
            flag = 'no syncs in either'
        elif matched == 0:
            flag = 'NOTHING MATCHES'
        elif bad:
            flag = 'first difference %d bits after the sync at %d' % (first_bad[1], first_bad[0])
        print('%5d %8d %8d  %4d/%-4d  %7d   %6d of %-8d %s' % (t, len(a[t]), len(b[t]), len(sa), len(sb), matched, bad, total, flag))
        if bad or (matched == 0 and (sa or sb)):
            worst.append(t)
    print('tracks that differ:', ' '.join(map(str, worst)) if worst else 'none')


main()
