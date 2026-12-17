/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "scv.h"
#include "ramfill.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The cartridges MAME's list has (CRC-32s; a split set's parts joined in name order, and also as its 64K
// laid out), and those with RAM
static const uint32_t knownRoms[] = {
	0x2DBDB166, 0x34781DE1, 0x56F1C473, 0xCA965C2B, 0xE045884C, 0xEA55FAED, 0xEA251664, 0xF6395385,
	0x5971940F, 0x72DD6031, 0x5480F522, 0xFE11D3CB, 0x16D7EB4A, 0x605829BB, 0xB2457990, 0xB0FFC6E2,
	0x5E6A4CAF, 0xEFB4BDCD, 0xCB69903D, 0xCC4FB04D, 0x5B1FB2A8, 0x4107F03A, 0xD3D9106C, 0x6E7E01B5,
	0x84005C4C, 0xF49F2085, 0x8283907C, 0x590EEEFD, 0x88D3C080, 0x8002F433, 0x0C0581C9, 0x7F873BFA,
	0x9D9B29DB, 0x3AC28FE0,
};
static const uint32_t ram32k[] = { 0xCA965C2B, 0x5971940F, 0xCC4FB04D, 0x84005C4C };
static const uint32_t ram128k[] = { 0xCB69903D };
// The three that held their RAM on two AA cells in the cartridge (as the time's sources list them; the
// fourth with 8K of RAM is left out of those lists)
static const uint32_t battery[] = { 0xCA965C2B, 0x5971940F, 0xCC4FB04D };
static const char stateMagic[8] = { 'A', 'R', 'Q', 'S', 'C', 'V', '0', '2' };

// The video chip's registers (as the CPU writes them, the last four bytes of the video RAM): the modes
// (bit 7 text rows above the split, bit 6 text columns left of it, bit 5 two-colour sprites, bit 4 sprites
// on, bit 3 no copy of the sprites, bit 2 only 64 sprites, bits 1-0 the graphics: 1 semigraphics, 3
// blocks), the graphics' colours, the split (rows, and columns in twos) and the text's colours. The
// sprites' four bytes each, and the name table.
enum { MODES = 0x1400, GRAPHICS = 0x1401, SPLIT = 0x1402, TEXT = 0x1403, SPRITES = 0x1200, NAMES = 0x1000 };
enum { MODE_NO_COPY = 0x08, MODE_SPRITES = 0x10 };
// The video chip's lines: vertical blank (INT2) high from line 248 to line 15, the registers taken at line
// 257 (as vertical sync starts) and the sprites copied over lines 258-261
enum { VBLANK_START = 248, VBLANK_END = 16, LATCH_LINE = 257, COPY_LINE = 258, COPY_LINES = 4 };
// The sprites are drawn a pair of lines at a time, over lines 2-253, in the chip's bus cycles (one each two
// pixels), 251 of them a pair; its line buffer's column 23 is the picture's first
enum { SPRITE_FIRST = 2, SPRITE_LAST = 253, SPRITE_CYCLES = 251, SPRITE_LEFT = 23 };
// The time base (see ScvMachine): a pixel is 21000000 units, a CPU state 3 and a sound cycle 8 times the
// video crystal's frequency; the byte written to 3600 reaches PA 8 of the sound chip's clocks later
enum { PIXEL = 21000000, PA_DELAY = 8 };
#define HALF_LINE ((int64_t) PIXEL * SCV_LINE / 2)
#define LINE_TIME ((int64_t) PIXEL * SCV_LINE)
// The sound out's scale (the DAC gives -255 to 255) and the high-pass filter taking out its constant
// part (a pole of 4087/4096, 11 Hz at two samples a line)
enum { SOUND_SCALE = 64, FILTER_POLE = 4087 };
const uint32_t scvPalette[SCV_COLORS] = {
	0x00009B, 0x000000, 0x0000FF, 0xA100FF, 0x00FF00, 0xA0FF9D, 0x00FFFF, 0x00A100,
	0xFF0000, 0xFFA100, 0xFF00FF, 0xFFA09F, 0xFFFF00, 0xA3A000, 0xA1A09D, 0xFFFFFF,
};
// The two-colour sprites' second colour: bit 0 the first's, bits 3-1 moved about by the sprite's two
// size bits (both: inverted)
static uint8_t secondColour(unsigned c, bool linkX, bool linkY) {
	unsigned const c1 = c >> 1 & 1, c2 = c >> 2 & 1, c3 = c >> 3 & 1;
	unsigned high = c >> 1 & 7;
	if (linkX && linkY) {
		high ^= 7;
	} else if (linkX) {
		high = c1 << 2 | c3 << 1 | c2;
	} else if (linkY) {
		high = c2 << 2 | c1 << 1 | c3;
	}
	return (uint8_t) (high << 1 | (c & 1));
}

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}
#define IN_LIST(list, crc) inList((list), sizeof (list) / sizeof *(list), (crc))

static uint32_t crcOf(const uint8_t* rom, size_t size) {
	return (uint32_t) crc32(0, rom, (uInt) size);
}

static int64_t crystal(const struct Scv* o) {
	return o->pal ? (int64_t) SCV_PAL_CRYSTAL : (int64_t) SCV_NTSC_CRYSTAL;
}

double scvFps(bool pal) {
	return (pal ? SCV_PAL_CRYSTAL : SCV_NTSC_CRYSTAL) / 3.5 / (SCV_LINE * (pal ? SCV_PAL_LINES : SCV_NTSC_LINES));
}

double scvSoundHz(bool pal) {
	return (pal ? SCV_PAL_CRYSTAL : SCV_NTSC_CRYSTAL) / 3.5 / SCV_LINE * 2;
}

bool scvKnows(const uint8_t* rom, size_t size) {
	return size && IN_LIST(knownRoms, crcOf(rom, size));
}

// --- The bus

// The cartridge at 8000-FF7F: its RAM where it's switched in, else its ROM, repeated through the 32K
// window when it's smaller, in banks of 32K when it's larger
static uint8_t cartRead(struct Scv* o, uint16_t a) {
	struct ScvMachine* const m = &o->m;
	if (m->ramOn) {
		if (o->cart == SCV_CART_32K_RAM && a >= 0xE000) return m->cartRam[a - 0xE000];
		if (o->cart == SCV_CART_128K_RAM && a >= 0xF000) return m->cartRam[a - 0xF000];
	}
	// No cartridge: the bus floats high (see note 20)
	if (!o->rom) return 0xFF;
	uint32_t const window = o->romSize < 0x8000 ? o->romSize : 0x8000;
	uint32_t const banks = o->romSize / window;
	return o->rom[(m->bank & (banks - 1)) * 0x8000u + ((a - 0x8000u) & (window - 1))];
}

// The video chip answers when A15 is low and the CPU isn't in its own ROM or RAM. It has only A15 and
// A12-A0, so its 2000-3FFF repeats through 0000-7FFF: 2000-2FFF the video RAM, 3000-33FF its own RAM (the
// background's 512 bytes, then the sprites'), 3400-35FF the registers by A1-A0 (written only), 3600-37FF
// the sound chip's PA (written only). What else it's asked for reads FF. It holds the CPU up for each
// access: 3 states for a read of the background, 2 for another read, 1 for a write.
static uint16_t videoAddress(uint16_t a) {
	return (uint16_t) ((a & 0x1FFF) | 0x2000);
}

// A CPU access to the video RAM while the chip draws sprites takes the RAM's bus from it for the cycles
// that the access holds it (about RD's or WR's low time), and the sprite fetches they meant get 0s. The
// access is placed by the instruction's start and the accesses and waits before it in the instruction
// (taking each access as 3 states).
static void steal(struct Scv* o, bool write) {
	struct ScvMachine* const m = &o->m;
	int64_t const state = 3 * crystal(o);
	int64_t const at = m->cpuTime + (3 * o->accesses + m->waits) * state - o->windowStart;
	int64_t const from = at + (write ? 3 : 1) * state / 2 - PIXEL, to = at + (write ? 4 : 5) * state - PIXEL;
	// The chip's bus cycles fall on odd pixels: cycle j at 2j + 1 pixels into the pair
	int64_t j = from <= 0 ? 0 : (from + 2 * PIXEL - 1) / (2 * PIXEL);
	int64_t const end = to <= 0 ? 0 : (to + 2 * PIXEL - 1) / (2 * PIXEL);
	for (; j < end && j < SPRITE_CYCLES; j++) o->stolen[j] = 1;
}

static uint8_t busRead(struct Scv* o, uint16_t a) {
	if (a < 0x1000) {
		o->accesses++;
		return o->bios[a];
	}
	if (a >= 0x8000) {
		o->accesses++;
		return cartRead(o, a);
	}
	struct ScvMachine* const m = &o->m;
	uint16_t const v = videoAddress(a);
	if (v < 0x3000 && o->spriteWindow) steal(o, false);
	o->accesses++;
	m->waits = (uint8_t) (m->waits + (v >= 0x3000 && v < 0x3200 ? 3 : 2));
	if (v < 0x3200 || (v < 0x3400 && !o->spritesLocked)) return m->vram[v - 0x2000];
	return 0xFF;
}

static void busWrite(struct Scv* o, uint16_t a, uint8_t v) {
	struct ScvMachine* const m = &o->m;
	if (a < 0x1000 || a >= 0x8000) o->accesses++;
	if (a >= 0x8000) {
		if (m->ramOn && o->cart == SCV_CART_32K_RAM && a >= 0xE000) {
			m->cartRam[a - 0xE000] = v;
		} else if (m->ramOn && o->cart == SCV_CART_128K_RAM && a >= 0xF000) {
			m->cartRam[a - 0xF000] = v;
		}
		return;
	}
	if (a < 0x1000) return;
	uint16_t const w = videoAddress(a);
	if (w < 0x3000 && o->spriteWindow) steal(o, true);
	o->accesses++;
	m->waits++;
	if (w < 0x3400) {
		if (w < 0x3200 || !o->spritesLocked) m->vram[w - 0x2000] = v;
	} else if (w < 0x3600) {
		m->vram[MODES + (w & 3)] = v;
	} else if (w < 0x3800) {
		// To the sound chip's PA, a little later; another write before it lands takes its place
		m->paPending = true;
		m->paValue = v;
		m->paTime = m->cpuTime + PA_DELAY * crystal(o);
	}
}

// The hand controllers' and keypad's switches in a row of the matrix (MAME's): row 0 left, up and
// button 1, row 1 down, right and button 2 (player 1's in bits 0-2, player 2's in 3-5); rows 2-6 two
// digits each (0 and 1 in bits 6 and 7, and on), row 7 Cl and En. Held reads 0.
static uint8_t matrixRow(const struct Scv* o, unsigned row) {
	unsigned held = 0;
	if (row < 2) {
		for (unsigned p = 0; p < 2; p++) {
			unsigned const pad = o->pad[p];
			unsigned const bits = row == 0
				? ((pad & SCV_LEFT) ? 1u : 0) | ((pad & SCV_UP) ? 2u : 0) | ((pad & SCV_BUTTON1) ? 4u : 0)
				: ((pad & SCV_DOWN) ? 1u : 0) | ((pad & SCV_RIGHT) ? 2u : 0) | ((pad & SCV_BUTTON2) ? 4u : 0);
			held |= bits << (3 * p);
		}
	} else {
		held = ((o->keys >> (2 * (row - 2))) & 3u) << 6;
	}
	return (uint8_t) ~held;
}

// Port B reads the rows port A selects (its bits low), ANDed; port C's PC0 is the pause button (low while
// held) and its other inputs read 0 (as MAME has them)
static uint8_t portRead(struct Scv* o, unsigned port) {
	if (port == UPD7801_PB) {
		uint8_t v = 0xFF;
		for (unsigned row = 0; row < 8; row++) {
			if (!(o->m.portA >> row & 1)) v &= matrixRow(o, row);
		}
		return v;
	}
	return o->pause ? 0x00 : 0x01;
}

// Port C's pins: PC3 low holds the sound chip in reset (it starts again from reset as PC3 rises); PC5 and
// PC6 go to the cartridge
static void setPortC(struct Scv* o, uint8_t v) {
	struct ScvMachine* const m = &o->m;
	m->portC = v;
	if (!(v & 0x08)) {
		m->soundHeld = true;
	} else if (m->soundHeld) {
		// (the count of unmodelled instructions carries on through it, from power)
		uint32_t const unknown = m->sound.unknown;
		uint8_t ram[sizeof m->sound.ram];
		memcpy(ram, m->sound.ram, sizeof ram);
		upd1771Reset(&m->sound);
		m->sound.unknown = unknown;
		// Its RAM comes through a reset as it was: kept where it came up undefined (it starts clear
		// otherwise, as it always has here)
		if (o->randomRam) memcpy(m->sound.ram, ram, sizeof ram);
		m->soundHeld = false;
	}
	switch (o->cart) {
	case SCV_CART_32K_RAM:
		m->ramOn = (v & 0x20) != 0;
		break;
	case SCV_CART_64K: case SCV_CART_128K:
		m->bank = (uint8_t) (v >> 5 & 3);
		break;
	case SCV_CART_128K_RAM:
		m->bank = (uint8_t) (v >> 5 & 3);
		m->ramOn = (v & 0x40) != 0;
		break;
	}
}

static void portWrite(struct Scv* o, unsigned port, uint8_t v) {
	if (port == UPD7801_PA) {
		o->m.portA = v;
	} else if (port == UPD7801_PC) {
		setPortC(o, v);
	}
}

// INT1 is the sound chip's PB0, INT2 the vertical blank; INT0 isn't wired
static unsigned intLines(const struct Scv* o) {
	return (o->m.sound.pb & 1u) << 1 | (o->m.vblank ? 4u : 0);
}

#define UPD7801_NAME(x) scvCpu##x
#define UPD7801_BUS struct Scv
#define UPD7801_READ(m, a) busRead((m), (uint16_t) (a))
#define UPD7801_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define UPD7801_PORT_READ(m, port) portRead((m), (unsigned) (port))
#define UPD7801_PORT_WRITE(m, port, v) portWrite((m), (unsigned) (port), (uint8_t) (v))
#define UPD7801_INT_LINES(m) intLines(m)
#include "upd7801/upd7801.inc"

// --- The sound

// The sound chip up to time t: a byte from 3600 lands on PA when its time comes; held in reset, it
// doesn't run and its DAC stays where it was. Its output is summed over the cycles for the sample.
static void soundTo(struct Scv* o, int64_t t) {
	struct ScvMachine* const m = &o->m;
	int64_t const cycle = 8 * crystal(o);
	while (m->soundTime < t) {
		if (m->paPending && m->soundTime >= m->paTime) {
			m->sound.pa = m->paValue;
			m->paPending = false;
		}
		int const level = upd1771Output(&m->sound);
		int const cycles = m->soundHeld ? 1 : upd1771Step(&m->sound, o->soundProgram);
		m->sum += level * cycles;
		m->cycles += cycles;
		m->soundTime += cycles * cycle;
	}
}

// A sample finished: the output's mean over it, less its constant part, in both channels
static void putSample(struct Scv* o) {
	struct ScvMachine* const m = &o->m;
	int32_t const in = m->cycles ? m->sum * SOUND_SCALE / m->cycles : m->filterIn;
	m->filterOut = (int32_t) ((int64_t) m->filterOut * FILTER_POLE / 4096) + in - m->filterIn;
	m->filterIn = in;
	m->sum = m->cycles = 0;
	if (o->soundFrames >= SCV_SOUND_MAX) return;
	int32_t const s = m->filterOut;
	int16_t const v = (int16_t) (s > INT16_MAX ? INT16_MAX : s < INT16_MIN ? INT16_MIN : s);
	o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = v;
	o->soundFrames++;
}

// --- The picture. The background is drawn a line at a time, in the middle of the line, from the name
// table as it is then and the registers as the video chip took them (as the chip reads it just before it
// puts it out). The sprites are drawn as the chip draws them, a pair of lines at a time into its line
// buffer while the two lines before them go out, and laid over the background where they're not colour 0.

// One line of the background: the graphics' background colour, and each of the name table's 32 by 16
// cells (8 by 16 pixels) as text or graphics. Text is a character's 8 rows from the character ROM (bit 7
// leftmost, bit 7 of the name ignored), then 8 rows of the text's background.
static void backgroundLine(const struct Scv* o, unsigned y, uint8_t* out) {
	const struct ScvMachine* const m = &o->m;
	unsigned const mode = m->regs[0], row = y >> 4, inCell = y & 15;
	uint8_t const empty = m->regs[1] & 15, graphics = m->regs[1] >> 4, fg = m->regs[3] >> 4, bg = m->regs[3] & 15;
	unsigned const splitColumn = (m->regs[2] & 15u) * 2, splitRow = m->regs[2] >> 4;
	bool const textRow = (row < splitRow) != ((mode & 0x80) != 0);
	const uint8_t* const names = m->vram + NAMES + row * 32;
	// The cells the picture shows, whole, then the picture's part of them
	uint8_t line[256];
	for (unsigned column = SCV_FIRST_X / 8; column <= (SCV_FIRST_X + SCV_WIDTH - 1) / 8; column++) {
		uint8_t* const p = line + column * 8;
		bool const textColumn = (column < splitColumn) != ((mode & 0x40) != 0);
		uint8_t const d = names[column];
		if (textRow && textColumn) {
			unsigned const bits = inCell < 8 ? o->chr[(d & 0x7F) * 8 + inCell] : 0;
			for (unsigned k = 0; k < 8; k++) p[k] = (bits >> (7 - k) & 1) ? fg : bg;
		} else if ((mode & 3) == 1) {
			// Semigraphics: eight squares of 4 by 4, bit 7 the top left, in the graphics' colour
			unsigned const bits = d >> (6 - (inCell >> 2) * 2);
			memset(p, (bits & 2) ? graphics : empty, 4);
			memset(p + 4, (bits & 1) ? graphics : empty, 4);
		} else if ((mode & 3) == 3) {
			// Blocks: two of 8 by 8, the top one's colour the high digit; colour 0 isn't drawn
			uint8_t const block = inCell < 8 ? d >> 4 : d & 15;
			memset(p, block ? block : empty, 8);
		} else {
			memset(p, empty, 8);
		}
	}
	memcpy(out, line + SCV_FIRST_X, SCV_WIDTH);
}

// One pair of lines' sprites, the chip's line buffer filled for lines 2k + 2 and 2k + 3 while lines 2k and
// 2k + 1 go out. In number order (the last drawn on top), each of the 128 (or the first 64, with bit 2 of
// the modes) takes a bus cycle to look at: it's there if its colour isn't 0 and its Y plus its start line
// (in pairs of lines, 7 bits) is k. One that's there takes a cycle more, then one for each 4 pixels' fetch
// of its pattern (a byte: the 4 pixels of the upper line in bits 7-4, bit 7 leftmost, then the lower);
// as its first fetch begins, its start line goes up by one, back to 0 past its height (so the sprite is
// there again for the next pair, and its next pair of rows is fetched). Its pattern is 32 bytes: 4 a pair
// of rows, a byte for each 4 columns. 251 cycles a pair: what doesn't fit isn't drawn, and the sprite
// drawing then loses the fetches it didn't make, from the right. The sizes: a half sprite (pattern bit 7)
// is 8 wide (from its right half with X bit 0) and, with pattern bit 6 too, 8 tall (from its lower half
// with Y bit 0); otherwise X bit 0 makes it twice as wide (the right half from pattern | 8) and Y bit 0
// twice as tall (the lower half from pattern | 1). In the two-colour mode (bit 5 of the modes) a sprite
// whose number has bit 5 set is neither: with either bit it draws a second pattern (its pattern with
// bit 3 and bit 0 flipped by them) over the first in a second colour.
static void spritePair(struct Scv* o, unsigned k) {
	struct ScvMachine* const m = &o->m;
	if (o->spritesDrawn) memset(o->spriteLines, 0, sizeof o->spriteLines);
	o->spritesDrawn = false;
	unsigned const mode = m->regs[0];
	if (!(mode & MODE_SPRITES)) return;
	// The sprites that are there at each pair, by their Y and start line as they stand: from the frame's
	// first pair, then moved on as each one's start line is
	if (k == SPRITE_FIRST / 2) {
		unsigned const last = (mode & 4) ? 63 : 127;
		memset(o->spriteDue, 0, sizeof o->spriteDue);
		for (unsigned i = 0; i <= last; i++) {
			const uint8_t* const s = m->sprites + i * 4;
			if (s[1] & 15) o->spriteDue[((s[0] >> 1) + (s[1] >> 4)) & 0x7F][i >> 6] |= (uint64_t) 1 << (i & 63);
		}
	}
	// Sprite i is looked at in cycle i plus what the sprites drawn before it took beyond their cycle each
	unsigned cycle = 0, next = 0;
	for (unsigned word = 0; word < 2; word++) {
		for (uint64_t due = o->spriteDue[k][word]; due; due &= due - 1) {
			unsigned const i = word * 64 + (unsigned) __builtin_ctzll(due);
			uint8_t* const s = m->sprites + i * 4;
			unsigned const start = s[1] >> 4, colour = s[1] & 15;
			cycle += i - next;
			next = i + 1;
			if (cycle >= SPRITE_CYCLES || ++cycle >= SPRITE_CYCLES) return;
			cycle++;
			bool const linkY = s[0] & 1, linkX = s[2] & 1, half = s[3] & 0x80, two = (mode & 0x20) && (i & 0x20);
			unsigned const tile = s[3] & 0x7Fu;
			bool const halfTall = half && (tile & 0x40), wide = !(half || two) && linkX;
			bool const tall = !(halfTall || two) && linkY, second = two && !half && (linkX || linkY);
			unsigned const pairs = halfTall ? 4 : tall ? 16 : 8, fetches = (half ? 2 : 4) * (wide || second ? 2 : 1);
			unsigned const rows = ((start & 7) ^ (halfTall && linkY ? 4 : 0)) * 4;
			bool const lower = tall && (start & 8), right = half && linkX;
			uint8_t const c2 = second ? secondColour(colour, linkX, linkY) : 0;
			for (unsigned f = 0; f < fetches && cycle < SPRITE_CYCLES; f++, cycle++) {
				if (f == 0) {
					unsigned const moved = start + 1 < pairs ? start + 1 : 0, at = ((s[0] >> 1) + moved) & 0x7F;
					s[1] = (uint8_t) (moved << 4 | colour);
					if (at > k) o->spriteDue[at][i >> 6] |= (uint64_t) 1 << (i & 63);
				}
				bool const other = f >= 4;
				unsigned const column = (f & 3) ^ (right ? 2 : 0);
				unsigned t = tile;
				if (two) {
					if (other) t ^= (linkX ? 8u : 0) | (linkY ? 1u : 0);
				} else {
					t |= (other ? 8u : 0) | (lower ? 1u : 0);
				}
				uint8_t const bits = o->stolen[cycle] ? 0 : m->vram[t * 32 + rows + column];
				if (!bits) continue;
				unsigned const x = (s[2] & 0xFEu) + (f & 3) * 4 + (other && !two ? 16 : 0);
				uint8_t const c = other && two ? c2 : (uint8_t) colour;
				for (unsigned px = 0; px < 4; px++) {
					if (bits >> (7 - px) & 1) o->spriteLines[0][(x + px) & 0xFF] = c;
					if (bits >> (3 - px) & 1) o->spriteLines[1][(x + px) & 0xFF] = c;
				}
				o->spritesDrawn = true;
			}
		}
	}
}

// --- Running

// A frame: line by line, each line's two halves (a sample each), the CPU an instruction at a time (and the
// states the video chip held it up for) and the sound chip brought up to it before each. The video chip
// raises vertical blank, takes its registers and copies the sprites as its lines begin, and draws each line
// of the picture halfway through it.
void scvRunFrame(struct Scv* o) {
	struct ScvMachine* const m = &o->m;
	unsigned const lines = o->pal ? SCV_PAL_LINES : SCV_NTSC_LINES;
	int64_t const state = 3 * crystal(o);
	o->soundFrames = 0;
	for (unsigned line = 0; line < lines; line++) {
		if (line == VBLANK_END) m->vblank = false;
		if (line == VBLANK_START) m->vblank = true;
		if (line == LATCH_LINE) memcpy(m->regs, m->vram + MODES, sizeof m->regs);
		if (line == COPY_LINE && !(m->regs[0] & MODE_NO_COPY)) memcpy(m->sprites, m->vram + SPRITES, sizeof m->sprites);
		o->spritesLocked = line >= COPY_LINE && line < COPY_LINE + COPY_LINES && !(m->regs[0] & MODE_NO_COPY);
		// A pair of lines' sprite window opens: the CPU's accesses to the video RAM are watched from here
		if (line >= SPRITE_FIRST && line < SPRITE_LAST && !(line & 1)) {
			if (o->spriteWindow) memset(o->stolen, 0, sizeof o->stolen);
			o->spriteWindow = (m->regs[0] & MODE_SPRITES) != 0;
			o->windowStart = (int64_t) line * LINE_TIME;
		}
		for (unsigned half = 0; half < 2; half++) {
			int64_t const end = (int64_t) (2 * line + half + 1) * HALF_LINE;
			while (m->cpuTime < end) {
				soundTo(o, m->cpuTime);
				m->waits = 0;
				o->accesses = 0;
				int const states = scvCpuStep(o, &m->cpu);
				// The CPU's clock runs on while the video chip holds it up, and its timer with it
				if (m->waits) scvCpuRun(o, &m->cpu, m->waits);
				m->cpuTime += (states + m->waits) * state;
			}
			soundTo(o, end);
			putSample(o);
			if (half == 0 && line >= SCV_FIRST_Y && line < SCV_FIRST_Y + SCV_HEIGHT) {
				uint8_t* const out = o->picture + (line - SCV_FIRST_Y) * SCV_WIDTH;
				backgroundLine(o, line, out);
				if (o->spritesDrawn) {
					const uint8_t* const sprite = o->spriteLines[line & 1] + SPRITE_LEFT;
					for (unsigned px = 0; px < SCV_WIDTH; px++) {
						if (sprite[px]) out[px] = sprite[px];
					}
				}
			}
			// The pair's sprites, for the next two lines, as its window closes
			if (half == 1 && line > SPRITE_FIRST && line <= SPRITE_LAST && (line & 1)) {
				spritePair(o, line >> 1);
				if (o->spriteWindow) memset(o->stolen, 0, sizeof o->stolen);
				o->spriteWindow = false;
			}
		}
	}
	o->spritesLocked = false;
	int64_t const frame = (int64_t) lines * 2 * HALF_LINE;
	m->cpuTime -= frame;
	m->soundTime -= frame;
	// Between frames, the values a state's load resets are as it leaves them, so a state saved after a
	// load is the same as one saved without (a waiting PA write's time is the only one kept)
	if (m->paPending) m->paTime -= frame;
	else m->paTime = 0;
	m->waits = 0;
	m->frame++;
}

// --- Loading, power and states

bool scvLoad(struct Scv* o, const uint8_t* rom, size_t size, const uint8_t* bios, const uint8_t* chr,
	const uint8_t* soundProgram) {
	scvUnload(o);
	if ((rom && !size) || size > 0x20000 || !bios || !chr || !soundProgram) return false;
	memcpy(o->bios, bios, sizeof o->bios);
	memcpy(o->chr, chr, sizeof o->chr);
	for (unsigned i = 0; i < UPD1771_PROGRAM_WORDS; i++) {
		o->soundProgram[i] = (uint16_t) (soundProgram[2 * i] | soundProgram[2 * i + 1] << 8);
	}
	if (!rom) {
		o->cart = SCV_CART_NONE;
		o->battery = false;
		return true;
	}
	uint32_t romSize = 0x2000;
	while (romSize < size) romSize *= 2;
	o->rom = calloc(romSize, 1);
	if (!o->rom) return false;
	o->romSize = romSize;
	if (size == 0xA000) {
		// 32K and 8K: the 32K is the first bank; the second is its first 24K and then the 8K (MAME's layout)
		memcpy(o->rom, rom, 0x8000);
		memcpy(o->rom + 0x8000, rom, 0x6000);
		memcpy(o->rom + 0xE000, rom + 0x8000, 0x2000);
		o->romSize = 0x10000;
	} else {
		memcpy(o->rom, rom, size);
	}
	uint32_t const crc = crcOf(rom, size);
	o->cart = IN_LIST(ram32k, crc) ? SCV_CART_32K_RAM : IN_LIST(ram128k, crc) ? SCV_CART_128K_RAM
		: o->romSize == 0x2000 ? SCV_CART_8K : o->romSize == 0x4000 ? SCV_CART_16K : o->romSize == 0x8000 ? SCV_CART_32K
		: o->romSize == 0x10000 ? SCV_CART_64K : SCV_CART_128K;
	o->battery = IN_LIST(battery, crc);
	return true;
}

void scvUnload(struct Scv* o) {
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
}

void scvPower(struct Scv* o, bool pal) {
	memset(&o->m, 0, sizeof o->m);
	o->pal = pal;
	upd1771Reset(&o->m.sound);
	if (o->randomRam) {
		// The CPU's 128 bytes, the video RAM (not the registers after it) and the video chip's copy of the
		// sprites, the sound chip's 64 bytes, and a cartridge's RAM unless batteries keep it (the save)
		struct ScvMachine* const m = &o->m;
		ramFillBytes(m->cpu.ram, sizeof m->cpu.ram, 0xFF, RAMFILL_CPU);
		ramFillBytes(m->vram, MODES, 0xFF, RAMFILL_VIDEO);
		ramFillBytes(m->sprites, sizeof m->sprites, 0xFF, RAMFILL_GRAPHICS);
		ramFillBytes(m->sound.ram, sizeof m->sound.ram, 0xFF, RAMFILL_SOUND);
		if ((o->cart == SCV_CART_32K_RAM || o->cart == SCV_CART_128K_RAM) && !scvBattery(o)) {
			ramFillBytes(m->cartRam, sizeof m->cartRam, 0xFF, RAMFILL_CART);
		}
	}
	scvReset(o);
	memset(o->picture, 0, sizeof o->picture);
	memset(o->spriteLines, 0, sizeof o->spriteLines);
	memset(o->spriteDue, 0, sizeof o->spriteDue);
	memset(o->stolen, 0, sizeof o->stolen);
	o->spritesDrawn = o->spriteWindow = false;
	o->windowStart = 0;
	o->accesses = 0;
	o->spritesLocked = false;
	o->soundFrames = 0;
}

bool scvBattery(const struct Scv* o) {
	return o->battery && o->cart == SCV_CART_32K_RAM;
}

// The CPU's reset: its ports' pins as reset leaves them (PC3 low holds the sound chip), the cartridge's
// first bank, and its RAM in on the 32K cartridge (MAME's); the video RAM and the cartridge's RAM kept
void scvReset(struct Scv* o) {
	struct ScvMachine* const m = &o->m;
	scvCpuReset(&m->cpu);
	m->portA = scvCpuPortOut(&m->cpu, UPD7801_PA);
	m->portC = scvCpuPortOut(&m->cpu, UPD7801_PC);
	m->soundHeld = !(m->portC & 0x08);
	m->bank = 0;
	m->ramOn = o->cart == SCV_CART_32K_RAM;
	m->paPending = false;
}

size_t scvStateSize(void) {
	return sizeof stateMagic + sizeof(struct ScvMachine);
}

void scvSaveState(const struct Scv* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool scvLoadState(struct Scv* o, const uint8_t* in, size_t size) {
	if (size < scvStateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct ScvMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	scvCpuLoaded(&m->cpu);
	upd1771Loaded(&m->sound);
	// Keep a crafted state's values in range
	bool* const flags[] = { &m->ramOn, &m->soundHeld, &m->vblank, &m->paPending };
	for (size_t i = 0; i < sizeof flags / sizeof *flags; i++) {
		unsigned char b;
		memcpy(&b, flags[i], 1);
		*flags[i] = b != 0;
	}
	m->bank &= 3;
	m->waits = 0;
	// Between frames the chip's line buffer holds only lines 254 and 255's sprites, which aren't shown
	memset(o->spriteLines, 0, sizeof o->spriteLines);
	memset(o->stolen, 0, sizeof o->stolen);
	o->spritesDrawn = o->spriteWindow = false;
	int64_t const state = 3 * crystal(o), cycle = 8 * crystal(o);
	if (m->cpuTime < 0 || m->cpuTime > 32 * state) m->cpuTime = 0;
	if (m->soundTime < 0 || m->soundTime > 4 * cycle) m->soundTime = 0;
	if (m->paTime < -4 * cycle || m->paTime > m->cpuTime + PA_DELAY * crystal(o)) m->paTime = m->cpuTime;
	if (m->cycles < 0 || m->cycles > 64 || m->sum < -255 * m->cycles || m->sum > 255 * m->cycles) {
		m->sum = m->cycles = 0;
	}
	if (m->filterIn < -255 * SOUND_SCALE || m->filterIn > 255 * SOUND_SCALE) m->filterIn = 0;
	if (m->filterOut < -2 * 255 * SOUND_SCALE || m->filterOut > 2 * 255 * SOUND_SCALE) m->filterOut = 0;
	return true;
}

// Notes. What this follows, where it differs from MAME, and what it chooses:
// 1. Epoch published nothing that's been found, and NEC's data sheet covers only the CPU (see its core's
//    notes). The video chip's timing, bus and drawing follow the probe of a console's TV-1 (see scv.h);
//    the rest is MAME's driver, cartridges and software list, which mark the European console's clock
//    and lines and the character ROM's dump as unverified; they're used as they are.
// 2. One time base for the three clocks, in units of 1 / (6 MHz times F) seconds with F the video crystal
//    in Hz: a CPU state (two periods of its 4 MHz crystal) is 3F, a sound machine cycle (eight periods of
//    6 MHz) 8F, a pixel (3.5 periods of F) 21000000, so their ratios are exact and nothing drifts. The CPU
//    runs an instruction (or an interrupt's 19 states, or a halted 4) at a time, and the sound chip is
//    brought up to its time before each, so each sees the other within an instruction (MAME runs the CPU
//    with a perfect quantum, which comes to about the same).
// 3. The frame is 263 lines of 260 pixels at 4.09 MHz (910 periods of the crystal, 63.56 us), 59.83 Hz,
//    as measured; MAME has 262 lines of 456 pixels at 7.16 MHz, 59.92 Hz (its line about right, its
//    pixels 1.75 times too many). The European console's is taken to be the same at 13.4 MHz with 294
//    lines, 50.09 Hz (MAME: 6.7 MHz pixels, 49.98 Hz). Vertical blank, INT2, is high over lines 248-15
//    (measured: it changes 3 pixels before those lines begin; here as they begin), and on the European
//    console over the extra lines too; MAME has it from line 240 to the frame's end.
// 4. The video chip holds the CPU up (its WAIT) for each access to it: 3 states for a read of the
//    background's 512 bytes, 2 for another read, 1 for a write, the sound chip's included (as
//    measured); the CPU's clock runs on meanwhile, so its timer counts them. MAME's never does. (A
//    game whose timer interrupt's long run ends with EI, a jump and RETI crashes if that run meets
//    vertical blank: with the timer stopped during the waits, as first tried here, one did.) Its copy
//    of the sprites runs over lines 258-261: the CPU's writes to the sprites' bytes are lost then and
//    its reads give FF, unless bit 3 of the modes (as last taken) turns the copy off, which also
//    leaves the chip drawing the sprites it last copied. The rest of its RAM is never kept from the
//    CPU. MAME has no copy: its sprites are the RAM as it is when it draws.
// 5. The registers are taken at line 257, as vertical sync starts, so a change shows from the next frame
//    on and none shows within a frame; they read FF (both as measured). MAME reads them back and uses
//    them as they are when it draws.
// 6. The background (as MAME draws it, which the probe's own core agrees with): the graphics' background
//    colour, then each of the name table's cells as text if both its row and its column are on the text
//    side of the split (bits 7 and 6 of the modes say which side that is: rows above the split row are
//    text when bit 7 is 0, those from it when 1; columns likewise by bit 6), else as the graphics mode
//    says: semigraphics (mode 1, eight squares of 4 by 4 in the graphics' colour), blocks (mode 3, two of
//    8 by 8 in the colours of the cell's two digits, 0 leaving the background) or nothing (modes 0 and
//    2: bit 0 turns the graphics on, bit 1 chooses blocks). Text is a character's 8 rows (bit 7 of the
//    name ignored) and then 8 rows of the text's background. Each line is drawn halfway through it from
//    the name table as it is then (the chip reads a cell just before it puts it out: a write that ends 2
//    to 4 pixels before the cell's left edge shows); MAME draws the whole picture at once, at line 245.
// 7. The sprites, as the probe found the chip drawing them (see spritePair): a pair of lines at a time,
//    over lines 2-253, into a line buffer read out over the next two lines; in number order, the higher
//    number on top; in 251 cycles of its RAM's bus a pair (one each two pixels), a cycle to look at each
//    sprite, one more and one for each 4 pixels' fetch of its pattern for each that's there, so 24 to 41
//    sprites on a line at most, the one that meets the end cut short from the right and those after it
//    left out (a few pairs in three games do). A sprite is there when its colour isn't 0 and its Y plus
//    its start line (in pairs of lines) is the pair's; as its first fetch begins, the chip adds one to
//    the start line in its copy of the sprites, back to 0 past the sprite's height, so it's there again
//    for the next pair and fetches its next rows, and the start line is how many pairs of its top rows are
//    left off. The copy is made afresh from the RAM as each frame starts (note 4), unless bit 3 of the
//    modes turns that off, and then the start lines stay as the last frame left them, as the probe saw.
//    The pattern is read as each pair is drawn, so a game that changes a sprite's pattern partway down
//    the picture shows both. A CPU access to the video RAM during the pair takes the bus for the cycles
//    it holds it (a write two or three, a read four or five, as measured), and the fetches those cycles
//    meant get 0s: 4 pixels of two lines of a sprite left out, as the probe's core reproduces glitches
//    seen in games. The access is placed in its instruction by the accesses before it (3 states each)
//    and the waits, which is as close as this core's CPU times things. A sprite at X, Y (bit 0 of each
//    cleared) is at the picture's X - 23, Y - 14 (as measured, and MAME's place too), and wraps at the
//    chip's 256 columns, off the picture. The sizes: a half sprite (pattern bit 7) is 8
//    wide, its right half with X bit 0, else its left; with pattern bit 6 too it's 8 tall, its lower half
//    with Y bit 0, else its upper; otherwise X bit 0 makes it 32 wide (pattern | 8 the right half) and Y
//    bit 0 32 tall (pattern | 1 the lower). In the two-colour mode (bit 5 of the modes) the sprites whose
//    number has bit 5 set are neither: with X or Y bit 0 they draw a second pattern (the pattern with bit
//    3 flipped by X bit 0 and bit 0 by Y bit 0) over the first in a second colour, which keeps the
//    colour's bit 0 and moves its other three by the two bits (X alone: bits 1, 3, 2 to 3, 2, 1; Y alone:
//    2, 1, 3; both: inverted), as the probe's author found on the console. MAME draws every sprite at
//    once from the RAM as it is then, with no limit, no start line moving and no lost fetches, and takes
//    the second colour from two tables by bit 4 of the sprite's number, which gives other colours.
// 8. The bus: 0000-0FFF the BIOS (the CPU's internal ROM), 0000-7FFF the video chip (see busRead: it has
//    no A13 or A14, so 2000-3FFF repeats through 0000-7FFF), 8000-FF7F the cartridge, FF80-FFFF the CPU's
//    internal RAM. MAME has the video chip at 2000-3403 and 3600 alone, reading 0 elsewhere. How the chip
//    splits 3400-3FFF (the registers to 35FF, the sound chip to 37FF, FF read from the rest) is the probe's
//    own core's; the probe says only that the registers read FF and that the chip selects the sound chip. The
//    picture is all the chip draws, 208 by 232, at 1.34:1 (see scv.h); MAME shows a window of 192 by 222
//    (an estimate of what a TV shows) at 4:3. A TV hides some of the edges, where some games keep
//    things that aren't meant to be seen. The palette is MAME's, which matches the probe's own core's.
// 9. A byte written to 3600 reaches the sound chip's PA 8 of its clocks (one machine cycle, 1.33 us)
//    later. That's MAME's cycles_to_attotime(8) on the sound chip, whose cycles are its clocks (8 to a
//    machine cycle), not 8 machine cycles. MAME's reason: as the sound chip comes out of reset its own
//    program writes PA (OUT PA) at about the time the CPU's first byte for it arrives, and the CPU's
//    must win, which the speech playback needs. Another write before the first lands takes its place
//    (as MAME's timer).
// 10. PC3 low holds the sound chip in reset: it doesn't run and its DAC keeps its level (MAME suspends it,
//    and its stream keeps giving the last level); PC3 rising resets it, PA and PB with the rest. After the
//    console's reset PC3 is low (port C's latch is 0 and mode C FF), so the sound chip is held until the
//    BIOS raises PC3; MAME's runs from power on until the BIOS first writes port C.
// 11. INT1 is the sound chip's PB0 as it stands, so resetting the sound chip lowers it; MAME's line moves
//    only on OUT PB, keeping its level through the reset. INT0 isn't connected and stays low (as MAME).
// 12. Port B reads the rows of the matrix that port A's 0 bits pick, ANDed (all 1s for none); port C reads
//    the pause button on PC0 (0 while held) and 0 on its other inputs (as MAME). The matrix is MAME's: row
//    0 left, up and button 1, row 1 down, right and button 2 (player 1's in bits 0-2, player 2's in 3-5),
//    rows 2-7 the keypad's 0 and 1, 2 and 3, and on, then Cl and En, in bits 6 and 7. Held keys read as
//    each alone would; there's no ghosting.
// 13. PC5 and PC6 go to the cartridge (MAME passes the whole port to its slot, whose cartridges look at
//    only those). The port's pins are what the CPU drives: with mode C's bits 3-6 at 0, PC3-PC6 carry SAK,
//    TO, IO/M and HLDA (see the CPU's notes), where MAME gives 0 but for TO. The BIOS leaves mode C at FF.
// 14. Cartridges by MAME's kinds: 8K, 16K and 32K repeated through 8000-FF7F; 64K and 128K in banks of 32K
//    by PC5 (and PC6), bank 0 at reset; 32K with 8K of RAM at E000-FF7F while PC5 is high, in at reset (as
//    MAME) until port C is written; 128K with 4K of RAM at F000-FF7F while PC6 is high, out at reset. The
//    RAM cartridges are known by their CRCs (nothing in a cartridge's ROM says so; MAME's list knows).
//    Their RAM isn't kept with the battery MAME doesn't give them; the console's reset keeps it and a
//    state saves it. A ROM of another size is padded with 0s to the next of those sizes (128K at most).
// 15. A split set is its parts joined in name order. Two of 32K make the 64K as it is. 32K and then 8K
//    (40K) is laid out as MAME's list loads it: the 32K as the first bank, its first 24K again and then
//    the 8K as the second. The known CRCs have both the joined 40K and the 64K laid out.
// 16. The sound: the DAC's level (-255 to 255) averaged over each half line, so two samples a line (31469
//    Hz; 29451 Hz on the European console) in step with the frame, times 64, then an 11 Hz high-pass
//    (a pole of 4087/4096) taking out its constant part; the same in both channels. MAME runs the sound
//    chip's stream at 1.5 MHz and mixes it at 0.7.
// 17. The console's reset (scvReset) is the CPU's, with the ports as reset leaves them (the sound chip
//    held, see 10), the cartridge's first bank and its RAM as at power, and a byte on its way to PA
//    dropped; the video RAM and the cartridge's RAM are kept. MAME's reset resets every device.
// 18. A state is the machine with a mark; loading one checks both, and puts right what a crafted state
//    could leave out of range (the times, the sample's sum, the filter, the bank, the flags, and the
//    cores' own). The chip's sprite line buffer isn't in it: between frames it holds only the sprites of
//    lines 254 and 255, which aren't shown, so loading clears it. Whether it's the European console isn't in it (that's the frontend's choice at power);
//    a state from the other kind loads with its times kept in range.
// 19. Not here: whatever else the cartridge port carries, any difference of the European console beyond
//    its clock and lines, and the sound chip's instructions the console's program doesn't use (counted
//    in its `unknown`; MAME stops on its timer and noise interrupts, which the program never turns on).
// 20. With no cartridge the console's own program shows its test picture (balloons drifting about). What
//    the empty slot reads isn't documented: here all 1s, as MAME's cartridge read gives without one.
// 21. Power-On Memory's Random (ramfill.h) fills the CPU's 128 bytes, the video RAM up to its registers,
//    the video chip's copy of the sprites (its own RAM, taken whole from the video RAM each frame but
//    undefined before the first copy), the sound chip's 64 bytes and a cartridge's RAM without
//    batteries. The sound chip's RAM is then kept when PC3 lets it out of reset, as a reset doesn't
//    clear RAM; with Zeroed it starts clear there as it always has, so nothing changes for that choice.
//    NEC published nothing on the chip, so its reset is inferred.
