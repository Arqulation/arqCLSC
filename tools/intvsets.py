#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
# SPDX-License-Identifier: GPL-2.0-or-later
#
# intvsets.py <MAME's hash/intv.xml> > src/intv/layouts.inc: where each Intellivision cartridge in MAME's
# software list puts its ROM, by the CRC-32 of its ROM's areas joined in the list's order (as a raw dump,
# an .int or .bin, holds them), with any RAM on the board. No names.
#
# intvsets.py --check <intv.xml> <file>...: which files (or files inside .zips) the table knows.
import sys
import zipfile
import zlib
import xml.etree.ElementTree as ET


def gf2_times(matrix, vector):
    total = 0
    i = 0
    while vector:
        if vector & 1:
            total ^= matrix[i]
        vector >>= 1
        i += 1
    return total


def gf2_square(matrix):
    return [gf2_times(matrix, matrix[n]) for n in range(32)]


def crc32_combine(crc1, crc2, len2):
    # zlib's crc32_combine: the CRC of two blocks joined, from theirs and the second's length
    if len2 <= 0:
        return crc1
    odd = [0xEDB88320] + [1 << n for n in range(31)]
    even = gf2_square(odd)
    odd = gf2_square(even)
    while True:
        even = gf2_square(odd)
        if len2 & 1:
            crc1 = gf2_times(even, crc1)
        len2 >>= 1
        if not len2:
            break
        odd = gf2_square(even)
        if len2 & 1:
            crc1 = gf2_times(odd, crc1)
        len2 >>= 1
        if not len2:
            break
    return crc1 ^ crc2


def layouts(path):
    root = ET.parse(path).getroot()
    found = {}
    for software in root.findall('software'):
        for part in software.findall('part'):
            slot = None
            for feature in part.findall('feature'):
                if feature.get('name') == 'slot':
                    slot = feature.get('value')
            segments = []
            ram = None
            crc = None
            for area in part.findall('dataarea'):
                name = area.get('name')
                size = int(area.get('size'), 0)
                if name == 'ram':
                    ram = size
                    continue
                roms = [rom for rom in area.findall('rom') if rom.get('crc')]
                if len(roms) != 1 or int(roms[0].get('size'), 0) != size:
                    segments = None
                    break
                address = int(name, 16)
                segments.append((address, size // 2))
                piece = int(roms[0].get('crc'), 16)
                crc = piece if crc is None else crc32_combine(crc, piece, size)
            if not segments or crc is None:
                continue
            # The boards with RAM: 8-bit RAM at $D000 (intv_ram) or $8800 (intv_gfact)
            ramAddress = {'intv_ram': 0xD000, 'intv_gfact': 0x8800}.get(slot)
            found[crc] = (segments, (ramAddress, ram) if ramAddress and ram else None, slot)
    return found


def main():
    if sys.argv[1] == '--check':
        table = layouts(sys.argv[2])
        for name in sys.argv[3:]:
            datas = []
            if name.lower().endswith('.zip'):
                with zipfile.ZipFile(name) as z:
                    for inner in z.namelist():
                        if inner.lower().endswith(('.int', '.bin')):
                            datas.append(z.read(inner))
            else:
                datas.append(open(name, 'rb').read())
            for data in datas:
                crc = zlib.crc32(data)
                print('%s %08x %d %s' % ('known' if crc in table else 'unknown', crc, len(data), name))
        return
    table = layouts(sys.argv[1])
    print("// Made by tools/intvsets.py from MAME's software list (hash/intv.xml): where each cartridge's ROM")
    print("// goes, by the CRC-32 of its raw dump. Each: the CRC, the RAM on its board (address, words, 0 for")
    print("// none; all 8 bits wide), and its segments (address and words).")
    print('const struct IntvKnown intvKnownList[] = {')
    for crc in sorted(table):
        segments, ram, slot = table[crc]
        pieces = ', '.join('{ 0x%04x, 0x%04x }' % s for s in segments)
        ramText = '0x%04x, 0x%04x' % (ram[0], ram[1]) if ram else '0, 0'
        print('\t{ 0x%08x, %s, %d, { %s } },' % (crc, ramText, len(segments), pieces))
    print('};')
    print('const size_t intvKnownCount = sizeof(intvKnownList) / sizeof(*intvKnownList);')


main()
