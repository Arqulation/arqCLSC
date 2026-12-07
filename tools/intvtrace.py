#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The two halves of a CPU comparison with MAME (tools/intvtrace.lua makes MAME's trace):
#
# intvtrace.py schedule <mame trace> <interrupts> <inputs> <frames>: where MAME took each interrupt and
#   each input change and ended each frame, as the instruction numbers (counted from 0) they came
#   before, for clsctrace's TRACE_INTERRUPTS, TRACE_INPUTS and TRACE_FRAMES.
# intvtrace.py compare <mame trace> <clsctrace's trace>: the first instruction where the registers
#   differ, and before it, the instructions whose cycles differ, by mnemonic.
import collections
import re
import sys


def mame(path):
    # MAME's trace as events: 'interrupt' and 'frame' (an interrupt taken, a frame's end, both before
    # the next instruction), 'input' (a change, its pad, disc and keys), and 'step' (an instruction: its
    # cycles, registers and text)
    for line in open(path, errors='replace'):
        if 'interrupted at' in line:
            yield 'interrupt', None
        elif line.startswith('FRAME'):
            yield 'frame', None
        elif line.startswith('INPUT '):
            yield 'input', line[6:].strip()
        else:
            head, sep, text = line.partition(': ')
            fields = head.split()
            if sep and len(fields) == 9:
                yield 'step', (int(fields[0], 16), [int(x, 16) for x in fields[1:]], text.strip())


def schedule(trace, interrupts, inputs, frames):
    count = 0
    with open(interrupts, 'w') as ints, open(inputs, 'w') as ins, open(frames, 'w') as ends:
        for kind, value in mame(trace):
            if kind == 'interrupt':
                ints.write('%d\n' % count)
            elif kind == 'frame':
                ends.write('%d\n' % count)
            elif kind == 'input':
                ins.write('%d %s\n' % (count, value))
            else:
                count += 1
    print(count, 'instructions')


def steps(trace):
    # MAME's instructions: cycles, registers, text, and whether an interrupt or a frame's end came after
    # it (its cycles to the next then aren't its own)
    last = None
    for kind, value in mame(trace):
        if kind == 'step':
            if last:
                yield last
            last = [value[0], value[1], value[2], False]
        elif last and kind in ('interrupt', 'frame'):
            last[3] = True
    if last:
        yield last


def compare(trace, mine):
    # Read side by side, so a trace of millions of instructions takes little memory
    def theirs():
        for line in open(mine):
            fields = line.split()
            yield int(fields[0]), [int(x, 16) for x in fields[1:]]
    # The STIC holds the CPU for its fetches (42 to 262 cycles) when arqCLSC's do, where MAME takes those
    # cycles all at once at VBLANK: an instruction taking 40 or more longer is counted apart
    differ = collections.Counter()
    example = {}
    same = held = n = 0
    a0 = b0 = None
    for n, (a, b) in enumerate(zip(steps(trace), theirs())):
        if a[1] != b[1]:
            print('registers differ at instruction %d, %04x %s (after %04x %s):' % (n, a[1][7], a[2], a0[1][7] if a0 else 0, a0[2] if a0 else ''))
            print('  MAME      ', ' '.join('%04x' % x for x in a[1]))
            print('  arqCLSC   ', ' '.join('%04x' % x for x in b[1]))
            break
        if a0 and not a0[3]:
            da, db = a[0] - a0[0], b[0] - b0[0]
            if da == db:
                same += 1
            elif db - da >= 40:
                held += 1
            else:
                form = re.sub(r'R[0-7]', 'R', re.sub(r'[0-9A-F]{4}', 'nnnn', a0[2]))
                key = (form, da, db)
                differ[key] += 1
                example.setdefault(key, '%04x %s (instruction %d)' % (a0[1][7], a0[2], n - 1))
        a0, b0 = a, b
    else:
        print('registers the same for all', n + 1 if a0 else 0, 'instructions')
    for (form, da, db), count in differ.most_common():
        print('%7d  MAME %3d, arqCLSC %3d cycles  %-22s e.g. %s' % (count, da, db, form, example[(form, da, db)]))
    print(same, 'instructions with the same cycles,', held, 'held by the STIC in arqCLSC (in MAME at VBLANK)')


if __name__ == '__main__':
    if len(sys.argv) == 6 and sys.argv[1] == 'schedule':
        schedule(*sys.argv[2:])
    elif len(sys.argv) == 4 and sys.argv[1] == 'compare':
        compare(*sys.argv[2:])
    else:
        sys.exit(__doc__ or 'usage: intvtrace.py schedule|compare ...')
