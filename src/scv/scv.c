/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "scv.h"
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
// The time base (see ScvMachine): a pixel is 21000000 units, a CPU state 3 and a sound cycle 8 times the
// video crystal's frequency; the byte written to 3600 reaches PA 8 of the sound chip's clocks later
enum { PIXEL = 21000000, PA_DELAY = 8 };
#define HALF_LINE ((int64_t) PIXEL * SCV_LINE / 2)
// The sound out's scale (the DAC gives -255 to 255) and the high-pass filter taking out its constant
// part (a pole of 4087/4096, 11 Hz at two samples a line)
enum { SOUND_SCALE = 64, FILTER_POLE = 4087 };
const uint32_t scvPalette[SCV_COLORS] = {
	0x00009B, 0x000000, 0x0000FF, 0xA100FF, 0x00FF00, 0xA0FF9D, 0x00FFFF, 0x00A100,
	0xFF0000, 0xFFA100, 0xFF00FF, 0xFFA09F, 0xFFFF00, 0xA3A000, 0xA1A09D, 0xFFFFFF,
};
// The two-colour sprites' second colour, for the sprites whose number's bit 4 is 0 and 1 (MAME's tables)
static const uint8_t twoColour[2][16] = {
	{ 0, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 1, 1 },
	{ 0, 1, 8, 11, 2, 3, 10, 9, 4, 5, 12, 13, 6, 7, 14, 15 },
};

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
	if (!o->rom) return 0;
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

static uint8_t busRead(struct Scv* o, uint16_t a) {
	if (a < 0x1000) return o->bios[a];
	if (a >= 0x8000) return cartRead(o, a);
	struct ScvMachine* const m = &o->m;
	uint16_t const v = videoAddress(a);
	m->waits = (uint8_t) (m->waits + (v >= 0x3000 && v < 0x3200 ? 3 : 2));
	if (v < 0x3200 || (v < 0x3400 && !o->spritesLocked)) return m->vram[v - 0x2000];
	return 0xFF;
}

static void busWrite(struct Scv* o, uint16_t a, uint8_t v) {
	struct ScvMachine* const m = &o->m;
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
		upd1771Reset(&m->sound);
		m->sound.unknown = unknown;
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
// puts it out); the sprites are drawn as MAME draws them, once as the picture starts, from the chip's copy
// of their bytes, over the background where they're not colour 0.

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

static inline void plot(struct Scv* o, unsigned x, unsigned y, uint8_t c) {
	x -= SCV_FIRST_X;
	y -= SCV_FIRST_Y;
	if (x < SCV_WIDTH && y < SCV_HEIGHT) {
		o->spriteLayer[y * SCV_WIDTH + x] = c;
		o->spriteRows[y] = true;
	}
}

// Four pixels of a sprite's row, bit 3 leftmost, 4 to the left of x and 2 below y (MAME's placing)
static void spritePart(struct Scv* o, unsigned x, unsigned y, unsigned bits, uint8_t c) {
	if (x < 4) return;
	x -= 4;
	for (unsigned k = 0; k < 4 && x + k < 256; k++) {
		if (bits >> (3 - k) & 1) plot(o, x + k, y + 2, c);
	}
}

// A sprite's pattern (32 bytes in the video RAM, four a pair of rows: the left half's eight pixels in two
// bytes, then the right's), its halves and quarters as chosen, from row pair clip; positions wrap at 256
static void sprite(struct Scv* o, unsigned x, unsigned y, unsigned tile, uint8_t c, bool left, bool right, bool top,
	bool bottom, unsigned clip) {
	const uint8_t* const p = o->m.vram + tile * 32;
	y = (y + clip * 2) & 0xFF;
	for (unsigned j = clip * 4; j < 32; j += 4, y = (y + 2) & 0xFF) {
		if (j < 16 ? !top : !bottom) continue;
		unsigned const below = (y + 1) & 0xFF;
		for (unsigned half = 0; half < 2; half++) {
			if (half ? !right : !left) continue;
			unsigned const at = (x + 8 * half) & 0xFF, next = (x + 8 * half + 4) & 0xFF;
			uint8_t const a = p[j + 2 * half], b = p[j + 2 * half + 1];
			spritePart(o, at, y, a >> 4, c);
			spritePart(o, next, y, b >> 4, c);
			spritePart(o, at, below, a & 15, c);
			spritePart(o, next, below, b & 15, c);
		}
	}
}

// The sprites, 128 (or 64) of four bytes: Y (bit 0 twice as tall), the rows to leave off and the colour,
// X (bit 0 twice as wide), the pattern (bit 7 half of it). In the two-colour mode the sprites from 32 on
// draw their second pattern over the first in a colour from the tables.
static void sprites(struct Scv* o) {
	unsigned const mode = o->m.regs[0], count = (mode & 4) ? 64 : 128;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t* const s = o->m.sprites + i * 4;
		unsigned y = s[0] & 0xFEu, x = s[2] & 0xFEu, clip = s[1] >> 4, tile = s[3] & 0x7Fu;
		bool tall = s[0] & 1, wide = s[2] & 1;
		uint8_t c = s[1] & 15;
		bool left = true, right = true, top = true, bottom = true;
		if (!c || !y) continue;
		if (s[3] & 0x80) {
			if (tile & 0x40) {
				if (tall) {
					y = (y - 8) & 0xFF;
					top = tall = false;
				} else {
					bottom = false;
				}
			}
			if (wide) {
				x = (x - 8) & 0xFF;
				left = wide = false;
			} else {
				right = false;
			}
		}
		if ((mode & 0x20) && (i & 0x20)) {
			sprite(o, x, y, tile, c, left, right, top, bottom, clip);
			if (wide || tall) {
				c = twoColour[i >> 4 & 1][c];
				tile ^= 8u * wide + tall;
				sprite(o, x, y, tile, c, left, right, top, bottom, clip);
			}
		} else {
			sprite(o, x, y, tile, c, left, right, top, bottom, clip);
			if (wide) sprite(o, (x + 16) & 0xFF, y, tile | 8, c, true, true, top, bottom, clip);
			if (tall) {
				clip = (clip & 8) ? clip & 7 : 0;
				sprite(o, x, (y + 16) & 0xFF, tile | 1, c, left, right, true, true, clip);
				if (wide) sprite(o, (x + 16) & 0xFF, (y + 16) & 0xFF, tile | 9, c, true, true, true, true, clip);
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
		if (line == SCV_FIRST_Y) {
			for (unsigned y = 0; y < SCV_HEIGHT; y++) {
				if (o->spriteRows[y]) memset(o->spriteLayer + y * SCV_WIDTH, 0, SCV_WIDTH);
			}
			memset(o->spriteRows, 0, sizeof o->spriteRows);
			if (m->regs[0] & MODE_SPRITES) sprites(o);
		}
		for (unsigned half = 0; half < 2; half++) {
			int64_t const end = (int64_t) (2 * line + half + 1) * HALF_LINE;
			while (m->cpuTime < end) {
				soundTo(o, m->cpuTime);
				m->waits = 0;
				int const states = scvCpuStep(o, &m->cpu);
				// The CPU's clock runs on while the video chip holds it up, and its timer with it
				if (m->waits) scvCpuRun(o, &m->cpu, m->waits);
				m->cpuTime += (states + m->waits) * state;
			}
			soundTo(o, end);
			putSample(o);
			if (half == 0 && line >= SCV_FIRST_Y && line < SCV_FIRST_Y + SCV_HEIGHT) {
				uint8_t* const out = o->picture + (line - SCV_FIRST_Y) * SCV_WIDTH;
				const uint8_t* const sprite = o->spriteLayer + (line - SCV_FIRST_Y) * SCV_WIDTH;
				backgroundLine(o, line, out);
				if (o->spriteRows[line - SCV_FIRST_Y]) {
					for (unsigned px = 0; px < SCV_WIDTH; px++) {
						if (sprite[px]) out[px] = sprite[px];
					}
				}
			}
		}
	}
	o->spritesLocked = false;
	int64_t const frame = (int64_t) lines * 2 * HALF_LINE;
	m->cpuTime -= frame;
	m->soundTime -= frame;
	if (m->paPending) m->paTime -= frame;
	m->frame++;
}

// --- Loading, power and states

bool scvLoad(struct Scv* o, const uint8_t* rom, size_t size, const uint8_t* bios, const uint8_t* chr,
	const uint8_t* soundProgram) {
	scvUnload(o);
	if (!rom || !size || size > 0x20000 || !bios || !chr || !soundProgram) return false;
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
	memcpy(o->bios, bios, sizeof o->bios);
	memcpy(o->chr, chr, sizeof o->chr);
	for (unsigned i = 0; i < UPD1771_PROGRAM_WORDS; i++) {
		o->soundProgram[i] = (uint16_t) (soundProgram[2 * i] | soundProgram[2 * i + 1] << 8);
	}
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
	scvReset(o);
	memset(o->picture, 0, sizeof o->picture);
	memset(o->spriteLayer, 0, sizeof o->spriteLayer);
	memset(o->spriteRows, 0, sizeof o->spriteRows);
	o->spritesLocked = false;
	o->soundFrames = 0;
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
// 7. The sprites (MAME's): 128, or 64 with bit 2 of the modes, drawn in number order, each over those
//    before (as measured: the higher number has the priority); placed 4 pixels left of and 2 lines below
//    their X and Y, positions wrapping at 256, nothing drawn of a part whose X is under 4; none drawn with
//    Y or colour 0. A sprite is 16 by 16, twice as wide or tall with bit 0 of X or Y. The rows to leave
//    off (the second byte's top four bits, in pairs from the top) apply to it, or to a tall one's top
//    half, and less 8 to its lower half when they're 8 or more. Half sprites (pattern bit 7) are half as
//    wide: a wide one's right half moved 8 left, else the left half; with pattern bit 6 half as tall too,
//    likewise. In the two-colour mode (bit 5 of the modes) the sprites whose number has bit 5 set draw
//    their pattern's other half over the first in a second colour from MAME's two tables, instead of being
//    wider or taller. They're drawn once, as the picture starts, from the chip's copy of their bytes and
//    the patterns in the video RAM then. Not here (measured, not yet modelled): the chip draws them two
//    lines at a time with 251 cycles of its RAM for each pair, so 24 to 41 sprites a line at most and
//    the last one cut short; it moves a sprite's rows to leave off as it draws it, which shows when the
//    copy is turned off; and a CPU access to the video RAM takes a sprite's pattern read, leaving 4
//    pixels of it out. A sprite's sizes and colours past those the probe covers are MAME's.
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
//    cores' own). Whether it's the European console isn't in it (that's the frontend's choice at power);
//    a state from the other kind loads with its times kept in range.
// 19. Not here: whatever else the cartridge port carries, any difference of the European console beyond
//    its clock and lines, and the sound chip's instructions the console's program doesn't use (counted
//    in its `unknown`; MAME stops on its timer and noise interrupts, which the program never turns on).
