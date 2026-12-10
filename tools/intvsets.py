#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
# SPDX-License-Identifier: GPL-2.0-or-later
#
# intvsets.py <MAME's hash/intv.xml> <hash/intvecs.xml> <hash/intv.hsi> <tools/intvlayouts.txt>
# [<file>...] > src/intv/layouts.inc: where each Intellivision cartridge in MAME's software lists puts its
# ROM, by the CRC-32 of its ROM's areas joined in the list's order (as a raw dump, an .int or .bin, holds
# them), with any RAM on the board, and for those of its ECS list (intvecs.xml) that they need the ECS
# (and its music keyboard, where the list says so), and for those the lists say need the Intellivoice,
# that;
# then, for dumps the lists don't have, where MAME puts them by its hash file for loose dumps (intv.hsi,
# by CRC-32); then the layouts found by hand in intvlayouts.txt; then, for raw dumps none of those
# knows, where an Intellicart .rom among the files given (loose or in .zips: a set that has both forms of
# a game) puts the same words, with that .rom's RAM and any JLP board its tags ask for. No names.
#
# intvsets.py --check <intv.xml> <intvecs.xml> <intv.hsi> <intvlayouts.txt> <file>...: which files (or
# files inside .zips) the table knows.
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


def layouts(path, ecs=False, found=None):
    # Each entry: (segments, ram, slot, needs) with segments (address, words, page) (page 0 for ROM that
    # isn't switched, else the page plus 1), ram (address, span, words, bits) or None, and needs a
    # dict of what else the cartridge needs ('ecs', 'jlp', 'flash')
    root = ET.parse(path).getroot()
    found = {} if found is None else found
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
                address = int(name, 16)
                if len(roms) > 1 and all(rom.get('offset') for rom in roms):
                    # ROM switched the ECS's way: each piece a page of the area's first 4K words
                    pieceSize = int(roms[0].get('size'), 0)
                    if any(int(rom.get('size'), 0) != pieceSize or int(rom.get('offset'), 0) != n * pieceSize
                           for n, rom in enumerate(roms)) or pieceSize > 0x2000:
                        segments = None
                        break
                    for n, rom in enumerate(roms):
                        segments.append((address, pieceSize // 2, n + 1))
                        piece = int(rom.get('crc'), 16)
                        crc = piece if crc is None else crc32_combine(crc, piece, pieceSize)
                    continue
                if len(roms) != 1 or int(roms[0].get('size'), 0) != size:
                    segments = None
                    break
                segments.append((address, size // 2, 0))
                piece = int(roms[0].get('crc'), 16)
                crc = piece if crc is None else crc32_combine(crc, piece, size)
            if not segments or crc is None:
                continue
            # The boards with RAM: 8-bit RAM at $D000 (intv_ram) or $8800 (intv_gfact)
            ramAddress = {'intv_ram': 0xD000, 'intv_gfact': 0x8800}.get(slot)
            needs = {'ecs': True} if ecs else {}
            for info in software.findall('info'):
                usage = info.get('value', '') if info.get('name') == 'usage' else ''
                if 'Music Synthesizer' in usage:
                    needs['synth'] = True
                if 'Requires' in usage and 'Intellivoice' in usage:
                    needs['voice'] = True
            found[crc] = (segments, (ramAddress, 0x800, ram, 8) if ramAddress and ram else None, slot, needs)
    return found


def loose(path, found):
    # intv.hsi's extrainfo, as MAME reads it for a loose dump: a mapper, four ROM pieces and the RAM,
    # each a byte of a start (its high nibble, in 4K words; 4 meaning $4800) and a length (its low, in 2K
    # words), then the add-ons. MAME takes only RAM at $D000 or $8800, of 2K.
    added = 0
    for entry in ET.parse(path).getroot().findall('hash'):
        info = entry.find('extrainfo')
        if info is None or not info.text or not entry.get("crc32"):
            continue
        crc = int(entry.get('crc32'), 16)
        if crc in found:
            continue
        fields = [int(x) for x in info.text.split()]
        if len(fields) != 7:
            continue
        segments = []
        for piece in fields[1:5]:
            address, words = (piece >> 4) * 0x1000, (piece & 15) * 0x800
            if address == 0x4000:
                address = 0x4800
            if words:
                segments.append((address, words, 0))
        ram = None
        if fields[5]:
            address, words = (fields[5] >> 4) * 0x1000, (fields[5] & 15) * 0x800
            if (address, words) in ((0xD000, 0x800), (0x8800, 0x800)):
                ram = (address, 0x800, words, 8)
        if segments:
            found[crc] = (segments, ram, None, {})
            added += 1
    return added


def byHand(path, found):
    # intvlayouts.txt: a line for each dump: its CRC-32, then its segments as address:words (hex, in
    # the dump's order), address:words/page for switched ROM, and any of
    # ram=address:span:words:bits, ecs, synth, voice, jlp=mode:sectors; '#' starts a comment (why
    # the layout is what it is); a line that starts with a space goes on with the one before. A dump
    # MAME already places may only gain needs.
    entries = []
    for line in open(path):
        items = line.split('#', 1)[0].split()
        if items and line[0] in ' \t' and entries:
            entries[-1] += items
        elif items:
            entries.append(items)
    added = 0
    for line in entries:
        crc = int(line[0], 16)
        segments, ram, needs = [], None, {}
        for item in line[1:]:
            if item in ('ecs', 'synth', 'voice'):
                needs[item] = True
            elif item.startswith('jlp='):
                mode, sectors = item[4:].split(':')
                needs['jlp'], needs['flash'] = int(mode), int(sectors)
            elif item.startswith('ram='):
                address, span, words, bits = item[4:].split(':')
                ram = (int(address, 16), int(span, 16), int(words, 16), int(bits))
            else:
                place, _, page = item.partition('/')
                address, words = place.split(':')
                segments.append((int(address, 16), int(words, 16), int(page) + 1 if page else 0))
        if crc in found:
            # One MAME already places: only what else it needs may be added
            if found[crc][0] != segments or ram:
                sys.exit('%08x is already known, laid out otherwise' % crc)
            found[crc][3].update(needs)
            continue
        found[crc] = (segments, ram, 'hand', needs)
        added += 1
    return added


def romTags(data):
    # What a .rom's tags after its tables ask for: the game attributes' (type 6) JLP mode and flash
    at = 3
    for _ in range(min(data[1], 16)):
        at += 2 + (data[at + 1] - data[at] + 1) * 512 + 2
    at += 50
    needs = {}
    while at < len(data) and data[at]:
        more = data[at] >> 6
        length = data[at] & 0x3F
        for b in range(more):
            length |= data[at + 1 + b] << (6 + 8 * b)
        kind = at + 1 + more
        body = data[kind + 1:kind + 1 + length]
        if kind < len(data) and data[kind] == 6 and len(body) >= 4 and body[3] >> 6:
            needs['jlp'] = body[3] >> 6
            needs['flash'] = ((body[3] & 3) << 8 | body[4]) if len(body) >= 5 else 0
            if needs['jlp'] in (2, 3) and not needs['flash']:
                needs['jlp'] = 1
        at = kind + 1 + length + 2
    return needs


def intellicart(data):
    # An Intellicart .rom ($A8, or $41 for the Cuttle Cart 3), as intv.c reads one: its words by address,
    # its segments, and its RAM (address, span) from the access tables, or None for any other file
    if len(data) < 3 or data[0] not in (0xA8, 0x41) or not data[1] or data[1] != (~data[2] & 0xFF):
        return None
    at = 3
    image = {}
    segments = []
    for _ in range(min(data[1], 16)):
        first, last = data[at], data[at + 1]
        at += 2
        count = (last - first + 1) * 256
        if last < first or at + count * 2 + 2 > len(data):
            return None
        for i in range(count):
            image[first * 256 + i] = data[at + 2 * i] << 8 | data[at + 2 * i + 1]
        segments.append((first * 256, count))
        at += count * 2 + 2
    ram = None
    if at + 48 <= len(data):
        access, fine = data[at:at + 16], data[at + 16:at + 48]
        start = end = 0
        for w in range(32):
            bits = (access[w >> 1] >> (w & 1) * 4) & 15
            pages = fine[(w & 1) * 16 + (w >> 1)]
            first = w * 0x800 + ((pages >> 4) & 7) * 0x100
            last = w * 0x800 + ((pages & 7) + 1) * 0x100
            if not bits & 2 or last <= first:
                continue
            if end == 0:
                start = first
            elif first != end:
                break
            end = start + 0x1000 if last - start > 0x1000 else last
        if end > start:
            ram = (start, end - start)
    return image, segments, ram


def runs(dump, image):
    # The raw dump's words as runs of the .rom's, each the longest that matches where the dump has got to
    # (the one carrying on from the last run, if two are as long), or None if a word isn't the .rom's
    starts = {}
    for a in image:
        key = tuple(image.get(a + i) for i in range(4))
        if None not in key:
            starts.setdefault(key, []).append(a)
    found = []
    at = 0
    carry = None
    while at < len(dump):
        key = tuple(dump[at:at + 4])
        candidates = starts.get(key, []) if len(key) == 4 else [a for a in image if image[a] == dump[at]]
        best = None
        for a in candidates:
            n = 0
            while at + n < len(dump) and image.get(a + n) == dump[at + n]:
                n += 1
            if best is None or n > best[1] or (n == best[1] and a == carry):
                best = (a, n)
        if not best:
            return None
        if found and found[-1][0] + found[-1][1] == best[0]:
            found[-1] = (found[-1][0], found[-1][1] + best[1])
        else:
            found.append(best)
        at += best[1]
        carry = best[0] + best[1]
    return found


def twins(paths, found):
    # Raw dumps the table doesn't know, placed where a .rom given alongside holds the same words: every
    # word of the dump is the .rom's at its place, and every word of the .rom it leaves out is 0 (the
    # .rom's padding to whole 256-word pages)
    roms = []
    dumps = []
    for path in paths:
        if path.lower().endswith('.zip'):
            with zipfile.ZipFile(path) as z:
                datas = [z.read(n) for n in z.namelist() if n.lower().endswith(('.int', '.bin', '.rom'))]
        else:
            datas = [open(path, 'rb').read()]
        for data in datas:
            rom = intellicart(data)
            if rom:
                roms.append(rom + (romTags(data),))
            elif len(data) % 2 == 0 and zlib.crc32(data) not in found:
                dumps.append(data)
    added = 0
    for data in dumps:
        dump = [data[2 * i] << 8 | data[2 * i + 1] for i in range(len(data) // 2)]
        crc = zlib.crc32(data)
        for image, _, ram, needs in roms:
            placed = runs(dump, image)
            if not placed or len(placed) > 8:
                continue
            covered = set()
            for address, words in placed:
                covered.update(range(address, address + words))
            if any(image[a] for a in image if a not in covered):
                continue
            ramWords = 1
            while ram and ramWords < ram[1]:
                ramWords <<= 1
            entry = ([(a, w, 0) for a, w in placed], (ram[0], ram[1], ramWords, 16) if ram else None, 'twin', needs)
            if crc in found and found[crc] != entry:
                sys.exit('two .roms place the dump %08x differently' % crc)
            if crc not in found:
                found[crc] = entry
                added += 1
    return added


def table(xml, ecsXml, hsi, hand, others=()):
    found = layouts(xml)
    layouts(ecsXml, True, found)
    loose(hsi, found)
    byHand(hand, found)
    twins(others, found)
    return found


def main():
    if sys.argv[1] == '--check':
        known = table(*sys.argv[2:6])
        for name in sys.argv[6:]:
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
                print('%s %08x %d %s' % ('known' if crc in known else 'unknown', crc, len(data), name))
        return
    known = table(*sys.argv[1:5], sys.argv[5:])
    print("// Made by tools/intvsets.py from MAME's software lists (hash/intv.xml, intvecs.xml), its hash file for")
    print("// loose dumps (hash/intv.hsi), tools/intvlayouts.txt and the .rom twins of raw dumps in a set: where")
    print("// each cartridge's ROM goes, by the CRC-32 of its raw dump. Each: the CRC; the RAM on its board")
    print("// (address, span, words and width, all 0 for none); whether it needs the ECS, its music keyboard and")
    print("// the Intellivoice; the JLP board's mode and flash sectors; and its segments (address, words and page")
    print("// plus 1, 0 for ROM not switched).")
    print("// MAME's and those found by hand first, then the twins'.")
    for name, twin in (('intvKnownList', False), ('intvTwinList', True)):
        print('const struct IntvKnown %s[] = {' % name)
        for crc in sorted(known):
            segments, ram, slot, needs = known[crc]
            if (slot == 'twin') != twin:
                continue
            pieces = ', '.join('{ 0x%04x, 0x%04x, %d }' % s for s in segments)
            ramText = '0x%04x, 0x%04x, 0x%04x, %d' % ram if ram else '0, 0, 0, 0'
            needText = '%d, %d, %d, %d, %d' % (1 if needs.get('ecs') else 0, 1 if needs.get('synth') else 0,
                                               1 if needs.get('voice') else 0, needs.get('jlp', 0),
                                               needs.get('flash', 0))
            print('\t{ 0x%08x, %s, %s, %d, (const struct IntvSegment[]) { %s } },' % (
                crc, ramText, needText, len(segments), pieces))
        print('};')
        print('const size_t %s = sizeof(%s) / sizeof(*%s);' % (name.replace('List', 'Count'), name, name))


main()
