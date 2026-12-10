#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
# SPDX-License-Identifier: GPL-2.0-or-later
#
# segfind.py <dump>: where a raw Intellivision dump's segments go, from its calls: each JSR target, by 4K of
# addresses, votes for the file offset that would put the instruction calls usually land on there
# (PSHR R5, 0x0275); prints the three best offsets for each 4K and their votes
import sys, collections
d = open(sys.argv[1], 'rb').read()
w = [d[i] << 8 | d[i + 1] for i in range(0, len(d) - 1, 2)]
targets = []
for i in range(len(w) - 2):
    if w[i] == 0x0004:
        w1, w2 = w[i + 1], w[i + 2]
        if w1 & ~0x3FF or w2 & ~0x3FF:
            continue
        rr, ff = (w1 >> 8) & 3, w1 & 3
        if ff == 3:
            continue
        t = (w1 & 0xFC) << 8 | (w2 & 0x3FF)
        targets.append((t, rr, i))
pshr = [i for i, x in enumerate(w) if x == 0x0275]
blocks = collections.defaultdict(list)
for t, rr, i in targets:
    if rr != 3:
        blocks[t >> 12].append(t)
for b in sorted(blocks):
    ts = blocks[b]
    votes = collections.Counter()
    for t in set(ts):
        for p in pshr:
            votes[t - p] += 1
    best = votes.most_common(3)
    print('%x000: %d calls, %d distinct; best base-offset deltas %s' % (b, len(ts), len(set(ts)),
          ', '.join('%04x (file word %x at %x) x%d' % (dd, (min(set(ts)) - dd), min(set(ts)), v) for dd, v in best)))
print('words %x' % len(w))
