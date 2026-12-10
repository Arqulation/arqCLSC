/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "o2/o2.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// Sources: Intel's MCS-48 manuals for the 8048 (Arqulators' cpu/mcs48). No Intel document for the 8244
// is on hand: its registers, the console's wiring and its timing come from Dan Boris's Odyssey 2
// Technical Specs (1998, from the hardware and the console's service documents) and Paul Robson's
// disassembly of the BIOS, with MAME 0.289's i8244.cpp and odyssey2.cpp read for how the chip behaves
// where those are silent (from hardware tests, as their notes say): where it draws each object, the
// characters' heights, the collisions, the beam's registers, the sound's shifts and the PAL chip's
// timing. Where the sources disagree, see the notes at the end.

// --- Timing ---

struct Timing {
	// Dots a line and lines a frame; dots a machine cycle of the 8048
	int lineDots, lines, cycleDots;
	// Where HBLANK starts and ends in a line, where the beam's Y steps on (BG), and the lines VBLANK
	// starts and ends on (at HBLANK's start, less a dot)
	int hblankStart, hblankEnd, yStep, vblankStart, vblankEnd;
};
static const struct Timing ntscTiming = { 455, 263, 20, 366, 453, 413, 242, 0 };
static const struct Timing palTiming = { 456, 313, 18, 366, 454, 414, 242, 312 };

static inline const struct Timing* timing(const struct O2* o) {
	return o->pal ? &palTiming : &ntscTiming;
}

int32_t o2FrameDots(const struct O2* o) {
	const struct Timing* const t = timing(o);
	return t->lineDots * t->lines;
}

double o2Fps(const struct O2* o) {
	return (o->pal ? O2_PAL_DOT_HZ : O2_NTSC_DOT_HZ) / o2FrameDots(o);
}

double o2SoundRate(const struct O2* o) {
	return (o->pal ? O2_PAL_DOT_HZ : O2_NTSC_DOT_HZ) / timing(o)->lineDots;
}

uint32_t o2Color(int i) {
	static const uint32_t colors[16] = {
		0x000000, 0x790000, 0x006D07, 0x77670B, 0x1A37BE, 0x94309F, 0x2AAABE, 0xCECECE,
		0x676767, 0xC75151, 0x56C469, 0xC6B86A, 0x5C80F6, 0xDC84E8, 0x77E6EB, 0xFFFFFF,
	};
	return colors[i & 15];
}

// T1 reads both blanks: high in HBLANK or VBLANK (VBLANK from its line's HBLANK, less a dot, to the same
// place on its last line)
static bool blanking(const struct O2* o) {
	const struct Timing* const t = timing(o);
	int const v = o->m.dot / t->lineDots, h = o->m.dot % t->lineDots;
	if (h >= t->hblankStart && h < t->hblankEnd) {
		return true;
	}
	if ((v == t->vblankStart && h >= t->hblankStart - 1) || (v == t->vblankEnd && h <= t->hblankStart - 1)) {
		return true;
	}
	return t->vblankEnd < t->vblankStart ? v > t->vblankStart || v < t->vblankEnd :
		v > t->vblankStart && v < t->vblankEnd;
}

// The beam's Y as $A4 gives it: it steps at BG, and is the frame's last (263) until the first line's
// HBLANK
static uint8_t beamY(const struct O2* o) {
	const struct Timing* const t = timing(o);
	int v = o->m.dot / t->lineDots;
	int const h = o->m.dot % t->lineDots;
	if (v == 0 && h < t->hblankStart) {
		v = 263;
	}
	if (h >= t->yStep) {
		v++;
	}
	return (uint8_t) (v > 263 ? 263 : v);
}

static uint8_t beamX(const struct O2* o) {
	return (uint8_t) ((o->m.dot % timing(o)->lineDots) >> 1);
}

// --- Drawing ---

// The 8244's registers by name
enum {
	CONTROL = 0xA0, STATUS = 0xA1, COLLISION = 0xA2, COLOUR = 0xA3, BEAM_Y = 0xA4, BEAM_X = 0xA5,
	SHIFT1 = 0xA7, SHIFT2 = 0xA8, SHIFT3 = 0xA9, SOUND = 0xAA,
	HGRID = 0xC0, HGRID9 = 0xD0, VGRID = 0xE0,
};
// The control register's bits: the beam's X and Y follow it (not latched), the sound's interrupt, the
// grid, the objects, the grid's dots, the grid's boxes filled
enum { FOLLOW = 0x02, SOUND_IRQ = 0x04, GRID = 0x08, OBJECTS = 0x20, DOTS = 0x40, FILL = 0x80 };
// What each dot holds, for collisions: the sprites (bits 0-3, bits 8-11 for a zoomed one), the grid's
// vertical lines, its horizontal lines and dots, the characters
enum { V_LINES = 0x10, H_LINES = 0x20, CHARACTERS = 0x80 };

// An object's dot: the collisions it makes with what's there (each records the other, where the
// collision register has asked for it) and its colour
static inline void collide(struct O2* o, int x, uint16_t mine) {
	uint16_t const there = o->lineObjects[x];
	uint8_t const asked = o->m.vdc.reg[COLLISION];
	if (asked & there) {
		o->m.vdc.collisions |= (uint8_t) mine;
	}
	if (asked & mine) {
		o->m.vdc.collisions |= (uint8_t) there;
	}
	o->lineObjects[x] = there | mine;
}

static void drawGrid(struct O2* o, int line, uint8_t* row) {
	const uint8_t* const r = o->m.vdc.reg;
	// The colour: bit 6 its brightness, bits 0-2 its blue, green and red (as colours here have them)
	uint8_t const colour = (uint8_t) ((r[COLOUR] >> 3 & 8) | (r[COLOUR] << 2 & 4) | (r[COLOUR] & 2) |
		(r[COLOUR] >> 2 & 1));
	// Boxes 16 pixels wide and 24 lines tall from pixel 13 and line 24; its lines 3 lines tall and the
	// horizontal ones 18 pixels wide, the vertical ones 2 (16, filling the box, in fill mode)
	int const band = (line - 24) / 24, inBand = (line - 24) % 24;
	if (inBand < 3 && band <= 8) {
		for (int i = 0; i < 9; i++) {
			unsigned const bits = (unsigned) (r[HGRID9 + i] & 1) << 8 | r[HGRID + i];
			if (bits >> band & 1) {
				for (int x = (13 + i * 16) * 2; x < (13 + i * 16 + 18) * 2; x++) {
					o->lineObjects[x] |= H_LINES;
					row[x] = colour;
				}
			}
		}
		if (r[CONTROL] & DOTS) {
			for (int i = 0; i < 10; i++) {
				for (int x = (13 + i * 16) * 2; x < (13 + i * 16 + 2) * 2; x++) {
					o->lineObjects[x] |= H_LINES;
					row[x] = colour;
				}
			}
		}
	}
	if (band < 8) {
		int const width = (r[CONTROL] & FILL) ? 16 : 2;
		for (int i = 0; i < 10; i++) {
			if (r[VGRID + i] >> band & 1) {
				for (int x = (13 + i * 16) * 2; x < (13 + i * 16 + width) * 2 && x < O2_WIDTH; x++) {
					o->lineObjects[x] |= V_LINES;
					row[x] = colour;
				}
			}
		}
	}
}

// A character's row of 8 pixels (each 2 dots), the character being the index'th: one drawn before it
// with a higher index keeps its dots (the overlap sets the status register's bit 7)
static void drawCharacterRow(struct O2* o, uint8_t* row, int x, uint8_t index, uint8_t bits, uint8_t colour) {
	for (int px = 0; px < 16; px++, x++) {
		if (x >= O2_WIDTH) {
			return;
		}
		if (index < o->lineOwner[x]) {
			o->m.vdc.status |= 0x80;
			if (o->lineObjects[x] & CHARACTERS) {
				continue;
			}
		} else {
			o->lineOwner[x] = index;
		}
		if (bits << (px >> 1) & 0x80) {
			collide(o, x, CHARACTERS);
			row[x] = colour;
		}
	}
}

// A character at y (the lines from it) with its pointer and attribute: its height (7 rows, but where its
// pointer and y would run past a group of 8 in the character set, fewer, and 8 for none) and its row's
// bits on this line (2 lines a row; which row the set gives depends on y too)
static bool characterRow(const struct O2* o, int line, int y, uint8_t pointer, uint8_t attribute, int height,
	uint8_t* bits) {
	if (line < y || line >= y + height * 2) {
		return false;
	}
	unsigned const at = ((unsigned) pointer | (unsigned) (attribute & 1) << 8) + (unsigned) (y >> 1) +
		(unsigned) ((line - y) >> 1);
	*bits = o->charset[at & 0x1FF];
	return true;
}

static inline int characterHeight(int y, uint8_t pointer) {
	int const height = 7 - (((y >> 1) + pointer) & 7);
	return height ? height : 8;
}

static void drawCharacters(struct O2* o, int line, uint8_t* row) {
	const uint8_t* const r = o->m.vdc.reg;
	// The 8244 (NTSC) draws none above line 14
	int const top = o->pal ? 0 : 14;
	// The quads, last first: the first's position for all four, 16 pixels apart; the fourth's pointer
	// sets their height
	for (int q = 3; q >= 0; q--) {
		const uint8_t* const quad = r + 0x40 + q * 16;
		int const y = quad[0];
		if (y < top) {
			continue;
		}
		int const height = characterHeight(y, quad[14]);
		for (int c = 0; c < 4; c++) {
			uint8_t bits;
			if (characterRow(o, line, y, quad[c * 4 + 2], quad[c * 4 + 3], height, &bits)) {
				drawCharacterRow(o, row, (quad[1] + 5) * 2 + c * 32, (uint8_t) (0x40 + q * 16 + c * 4), bits,
					(uint8_t) (8 | (quad[c * 4 + 3] >> 1 & 7)));
			}
		}
	}
	for (int c = 11; c >= 0; c--) {
		const uint8_t* const ch = r + 0x10 + c * 4;
		int const y = ch[0];
		if (y < top) {
			continue;
		}
		uint8_t bits;
		if (characterRow(o, line, y, ch[2], ch[3], characterHeight(y, ch[2]), &bits)) {
			drawCharacterRow(o, row, (ch[1] + 5) * 2, (uint8_t) (0x10 + c * 4), bits, (uint8_t) (8 | (ch[3] >> 1 & 7)));
		}
	}
}

// The sprites, last first (so the first is on top): 8 by 8 pixels of 2 dots and 2 lines, or zoomed 4
// and 4; shifted right a dot (2 zoomed) on every row, or on even rows, or odd ones
static void drawSprites(struct O2* o, int line, uint8_t* row) {
	const uint8_t* const r = o->m.vdc.reg;
	for (int s = 3; s >= 0; s--) {
		int const y = r[s * 4];
		uint8_t const attribute = r[s * 4 + 2];
		int const size = (attribute & 4) ? 4 : 2;
		if (line < y || line >= y + 8 * size) {
			continue;
		}
		int const at = (line - y) / size;
		uint8_t const bits = r[0x80 + s * 8 + at];
		int shift = 0;
		switch (attribute & 3) {
		case 1:
			shift = 1;
			break;
		case 2:
			shift = (at & 1) ^ 1;
			break;
		case 3:
			shift = at & 1;
			break;
		}
		uint16_t const mine = (uint16_t) (((attribute & 4) ? 0x101 : 1) << s);
		uint8_t const colour = (uint8_t) (8 | (attribute >> 3 & 7));
		int x = (r[s * 4 + 1] + 5) * 2 + shift * (size / 2);
		for (int b = 0; b < 8; b++, x += size) {
			if (bits >> b & 1) {
				for (int d = x; d < x + size && d < O2_WIDTH; d++) {
					collide(o, d, mine);
					row[d] = colour;
				}
			}
		}
	}
}

static void drawLine(struct O2* o, int line) {
	struct O2Vdc* const v = &o->m.vdc;
	const uint8_t* const r = v->reg;
	uint8_t* const row = o->picture + line * O2_WIDTH;
	// The background: bits 3-5 its blue, green and red
	memset(row, (r[COLOUR] >> 1 & 4) | (r[COLOUR] >> 3 & 2) | (r[COLOUR] >> 5 & 1), O2_WIDTH);
	memset(o->lineObjects, 0, sizeof(o->lineObjects));
	memset(o->lineOwner, 0, sizeof(o->lineOwner));
	if ((r[CONTROL] & GRID) && line >= 24 && line <= 218) {
		drawGrid(o, line, row);
	}
	if (r[CONTROL] & OBJECTS) {
		drawCharacters(o, line, row);
		drawSprites(o, line, row);
	}
	// Collisions with what's just to the left: of the grid or a sprite with a character, and of the grid
	// with a sprite not zoomed
	uint8_t const asked = r[COLLISION];
	for (int x = 1; x < O2_WIDTH; x++) {
		uint16_t const left = o->lineObjects[x - 1], here = o->lineObjects[x];
		if (here & CHARACTERS) {
			if (asked & left & 0x3F) {
				v->collisions |= CHARACTERS;
			}
			if (asked & CHARACTERS) {
				v->collisions |= (uint8_t) (left & 0x3F);
			}
		}
		uint8_t const sprites = (uint8_t) ((here & 0x0F) & ~(here >> 8));
		if (asked & left & 0x30) {
			v->collisions |= sprites;
		}
		if (asked & sprites) {
			v->collisions |= (uint8_t) (left & 0x30);
		}
	}
	// P17 low brightens every colour
	if (!(o->m.p1 & 0x80)) {
		for (int x = 0; x < O2_WIDTH; x++) {
			row[x] |= 8;
		}
	}
}

// The lines whose drawing time (HBLANK's start) the beam has reached, drawn with the registers as they
// are; called before anything that changes or reads what a line's drawing gives
static void catchUp(struct O2* o) {
	const struct Timing* const t = timing(o);
	while (o->m.drawn < O2_HEIGHT && o->m.drawn * t->lineDots + t->hblankStart <= o->m.dot) {
		drawLine(o, o->m.drawn++);
	}
}

// --- The Voice ---

// The SP0256B-019 and the speech ROMs beside it
#define SP0256_NAME(x) o2Voice##x
#define SP0256_BUS const struct O2
#define SP0256_ROM(o, a) ((o)->speech[(a) & 0xFFFF])
#include "sp0256.inc"

// The chip's samples come every 312 cycles of its 3.12 MHz crystal (10,000 a second): one each time
// the dots, counted add apiece, reach the threshold (the dot clock times 10,000, both times 5 for PAL's)
static inline void voiceRate(const struct O2* o, uint32_t* add, uint32_t* threshold) {
	*add = o->pal ? 50000u : 10000u;
	*threshold = o->pal ? 35468952u : 7159090u;
}

// Runs the chip up to a dot of the frame
static void voiceRun(struct O2* o, int32_t dot) {
	struct O2Voice* const v = &o->m.voice;
	if (dot <= v->dot) {
		return;
	}
	uint32_t add, threshold;
	voiceRate(o, &add, &threshold);
	uint64_t phase = v->phase + (uint64_t) (dot - v->dot) * add;
	v->dot = dot;
	while (phase >= threshold) {
		phase -= threshold;
		int16_t sample = 0;
		o2VoiceRun(o, &v->chip, &sample, 1);
		v->last = v->now;
		v->now = sample;
	}
	v->phase = (uint32_t) phase;
}

// T0: the chip's LRQ (high while an address it was given waits), low without The Voice
static int voiceT0(struct O2* o) {
	if (!o->speech) {
		return 0;
	}
	voiceRun(o, o->m.dot);
	return o2VoiceLrq(&o->m.voice.chip);
}

// A MOVX write (P16 low) to $80-$FF with P14 low: D5 low holds the chip reset; high, it loads A0-A6 as
// an address on its A1-A7 (A8 low), unless the write before held it reset
static void voiceWrite(struct O2* o, unsigned a, uint8_t value) {
	struct O2Voice* const v = &o->m.voice;
	voiceRun(o, o->m.dot);
	bool const reset = !(value & 0x20);
	if (reset) {
		o2VoiceReset(&v->chip);
	} else if (!v->reset) {
		o2VoiceAld(&v->chip, (uint8_t) (a & 0x7F));
	}
	v->reset = reset;
}

// --- Sound ---

// At each line's HBLANK: a sample of the line gone, then every 4th line (16th, for the slower of the two
// rates) the 24-bit shift register ($A7-$A9) shifts a bit out of $A9's bit 0 and back into $A7's bit 7,
// with bit 5 XORed into bit 15 for noise; a write to it holds the next shift off. Its 24th shift asks
// for the sound interrupt.
static void soundLine(struct O2* o) {
	struct O2Vdc* const v = &o->m.vdc;
	uint8_t const control = v->reg[SOUND];
	if (o->soundFrames < O2_SOUND_MAX) {
		int32_t sample = (v->soundBit && (control & 0x80)) ? (control & 15) * 1024 : 0;
		// The Voice's speech, between its last two samples, at half its full swing
		if (o->speech) {
			struct O2Voice* const voice = &o->m.voice;
			voiceRun(o, o->m.dot);
			uint32_t add, threshold;
			voiceRate(o, &add, &threshold);
			int32_t const speech = voice->last + (int32_t) ((int64_t) (voice->now - voice->last) * voice->phase / threshold);
			sample += speech / 2;
			sample = sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample;
		}
		o->sound[o->soundFrames * 2] = o->sound[o->soundFrames * 2 + 1] = (int16_t) sample;
		o->soundFrames++;
	}
	v->soundLines++;
	if (!(v->soundLines & ((control & 0x20) ? 3 : 15))) {
		v->soundDue = true;
	}
	if (v->soundDue && !v->soundWritten) {
		v->soundDue = false;
		uint32_t shift = (uint32_t) v->reg[SHIFT3] | (uint32_t) v->reg[SHIFT2] << 8 | (uint32_t) v->reg[SHIFT1] << 16;
		uint32_t feedback = shift & 1;
		v->soundBit = feedback != 0;
		shift >>= 1;
		if (control & 0x10) {
			feedback ^= shift >> 4 & 1;
			shift = (shift & ~0x8000u) | feedback << 15;
		}
		shift |= feedback << 23;
		v->reg[SHIFT3] = (uint8_t) shift;
		v->reg[SHIFT2] = (uint8_t) (shift >> 8);
		v->reg[SHIFT1] = (uint8_t) (shift >> 16);
		if (++v->soundShifts == 24) {
			v->soundShifts = 0;
			if (v->reg[CONTROL] & SOUND_IRQ) {
				v->status |= 0x04;
				v->irq = true;
			}
		}
	} else if (v->soundWritten) {
		v->soundShifts = 0;
		v->soundWritten = false;
	}
}

// --- The 8244's registers ---

// $B0-$BF are $A0-$AF; a quad's position is its first character's whichever character's is written
static inline unsigned vdcRegister(unsigned a) {
	if ((a & 0xC2) == 0x40) {
		a &= ~0x0Cu;
	}
	if ((a & 0xE0) == 0xA0) {
		a &= ~0x10u;
	}
	return a & 0xFF;
}

static uint8_t vdcRead(struct O2* o, unsigned a) {
	struct O2Vdc* const v = &o->m.vdc;
	a = vdcRegister(a);
	switch (a) {
	case STATUS: {
		catchUp(o);
		const struct Timing* const t = timing(o);
		int const h = o->m.dot % t->lineDots;
		uint8_t value = v->status | (v->reg[CONTROL] & FOLLOW);
		// Bit 0: high from X 112 (dot 225) to BG, through the last line drawn
		if (h >= 225 && h < t->yStep && beamY(o) <= t->vblankStart) {
			value |= 1;
		}
		v->irq = false;
		v->status &= (uint8_t) ~0xCC;
		return value;
	}
	case COLLISION: {
		catchUp(o);
		uint8_t const value = v->collisions;
		v->collisions = 0;
		return value;
	}
	case BEAM_Y:
		return (v->reg[CONTROL] & FOLLOW) ? beamY(o) : v->yLatch;
	case BEAM_X:
		return (v->reg[CONTROL] & FOLLOW) ? beamX(o) : v->xLatch;
	case 0x02: case 0x06: case 0x0A: case 0x0E: case COLOUR: case SHIFT1: case SHIFT2: case SHIFT3:
		return 0;
	}
	// The objects' registers below $80 read 0 while the objects are shown (their shapes don't), the grid's
	// while the grid is
	if ((a < 0x80 && (v->reg[CONTROL] & OBJECTS)) || (a >= 0xC0 && (v->reg[CONTROL] & GRID))) {
		return 0;
	}
	return v->reg[a];
}

static void vdcWrite(struct O2* o, unsigned a, uint8_t value) {
	struct O2Vdc* const v = &o->m.vdc;
	a = vdcRegister(a);
	// The objects' registers below $80 can't be written while the objects are shown, nor the grid's while
	// the grid is; there's nothing at $F0-$FF
	if ((a < 0x80 && (v->reg[CONTROL] & OBJECTS)) || (a >= 0xC0 && (v->reg[CONTROL] & GRID)) || a >= 0xF0) {
		return;
	}
	if (a <= CONTROL || a == COLLISION || a == COLOUR) {
		catchUp(o);
	}
	// Unconnected bits: a character's attribute has 4, its Y no bit 0, the 9th horizontal line's bytes 1
	if ((a & 0x83) == 0x03) {
		value &= 0x0F;
	}
	if (a >= 0x10 && (a & 0x83) == 0x00) {
		value &= (uint8_t) ~1;
	}
	if ((a & 0xF0) == HGRID9) {
		value &= 1;
	}
	switch (a) {
	case CONTROL:
		// Clearing bit 1 latches the beam's position
		if ((v->reg[CONTROL] & FOLLOW) && !(value & FOLLOW)) {
			v->xLatch = beamX(o);
			v->yLatch = beamY(o);
		}
		break;
	case SHIFT1: case SHIFT2: case SHIFT3:
		v->soundWritten = true;
		break;
	case SOUND:
		value &= (uint8_t) ~0x40;
		break;
	case STATUS: case BEAM_Y: case BEAM_X:
	case 0x03: case 0x07: case 0x0B: case 0x0F:
	case 0xA6: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
	case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
	case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
	case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE: case 0xEF:
		return;
	}
	v->reg[a] = value;
}

// --- The 8048's pins ---

// Program memory: the BIOS below $400; the cartridge from $400, its A10 not wired (so $C00-$FFF is
// $800-$BFF again), P10 and P11 picking its 2K bank
static inline uint8_t programRead(const struct O2* o, unsigned a) {
	if (a < 0x400) {
		return o->bios[a];
	}
	if (o->board == O2_BOARD_DATA) {
		return o->cart[a & 0xFFF];
	}
	if (o->board == O2_BOARD_LATCH) {
		uint32_t const bank = (o->m.cpu.p1 & 1) ? 0xFF : o->m.latch;
		return o->cart[(((a & 0x800) >> 1 | (a & 0x3FF)) + bank * 0x800) & 0x3FFF];
	}
	if (o->board == O2_BOARD_PAGES) {
		return o->cart[(a - 0x400) + (uint32_t) (o->m.cpu.p1 & o->cartMask) * 0xC00];
	}
	uint32_t const at = (((uint32_t) (a & 0x800) >> 1 | (a & 0x3FF)) + (uint32_t) (o->m.cpu.p1 & 3) * 0x800) & o->cartMask;
	return at < o->cartSize ? o->cart[at] : 0xFF;
}

// MOVX: the RAM with P14 low (and A7 low), the 8244 with P13 low (read only with P16 low too); P16
// high makes reads come from the RAM and writes go to the 8244, for copying one to the other
static uint8_t externalRead(struct O2* o, unsigned a) {
	uint8_t value = 0xFF;
	uint8_t const p1 = o->m.cpu.p1;
	if (!(p1 & 0x10) && a < 0x80) {
		value &= o->m.ram[a];
	}
	if (!(p1 & 0x48)) {
		value &= vdcRead(o, a);
	}
	if (o->board == O2_BOARD_DATA && (p1 & 0x02)) {
		value &= o->cart[((unsigned) o->m.cpu.p2 << 8 | a) & 0xFFF];
	}
	return value;
}

static void externalWrite(struct O2* o, unsigned a, uint8_t value) {
	uint8_t const p1 = o->m.cpu.p1;
	if (!(p1 & 0x40) && !(p1 & 0x10) && a < 0x80) {
		o->m.ram[a] = value;
	}
	if (o->speech && !(p1 & 0x40) && !(p1 & 0x10) && (a & 0x80)) {
		voiceWrite(o, a, value);
	}
	if (o->board == O2_BOARD_LATCH && !(p1 & 0x40) && !(p1 & 0x10) && (a & 0x80)) {
		o->m.latch = value;
	}
	if (!(p1 & 0x08)) {
		vdcWrite(o, a, value);
	}
}

// What drives the ports: with P12 low, the 74156 pulls the row P20-P22 pick low, and the 74148 gives the
// highest column held there, inverted, on P25-P27, and P24 low; rows 0 and 1 put a joystick on the BUS
// (its bits low when held)
static uint8_t portIn(struct O2* o, unsigned port) {
	uint8_t const p1 = o->m.cpu.p1, p2 = o->m.cpu.p2;
	if (port == 0) {
		uint8_t value = 0xFF;
		if (!(p1 & 0x04) && (p2 & 7) < 2) {
			value &= (uint8_t) ~o->joy[p2 & 7];
		}
		return value;
	}
	if (port == 2 && !(p1 & 0x04)) {
		uint8_t const held = o->keys[p2 & 7];
		if (held) {
			int column = 7;
			while (!(held >> column & 1)) {
				column--;
			}
			return (uint8_t) ((7 - column) << 5 | 0x0F);
		}
	}
	return 0xFF;
}

static void portOut(struct O2* o, unsigned port, uint8_t value) {
	// P17's brightness takes effect from the line being drawn
	if (port == 1 && ((o->m.p1 ^ value) & 0x80)) {
		catchUp(o);
	}
	if (port == 1) {
		o->m.p1 = value;
	}
}

#define MCS48_NAME(x) o2Cpu##x
#define MCS48_BUS struct O2
#define MCS48_ROM(m, a) programRead(m, a)
#define MCS48_XRD(m, a) externalRead(m, a)
#define MCS48_XWR(m, a, v) externalWrite(m, a, v)
#define MCS48_IN(m, p) portIn(m, p)
#define MCS48_OUT(m, p, v) portOut(m, p, v)
#define MCS48_T0(m) voiceT0(m)
#define MCS48_T1(m) blanking(m)
#define MCS48_INT(m) (!(m)->m.vdc.irq)
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), 0x0F)
#define MCS48_RAM_MASK 0x3F
#include "mcs48.inc"

// --- The machine ---

bool o2Load(struct O2* o, const uint8_t* cart, size_t size) {
	if (!size || size > 0x4000) {
		return false;
	}
	// Videopac 31 and 40, and 40's French release; the 12K dumps of Videopac+ 55 and 58, a 4K ROM and
	// an 8K one on the 16K board
	static const uint32_t dataBoard[] = { 0xAFB23F89, 0x3BFEF56B, 0x9B5E9356 };
	static const uint32_t latchBoard12K[] = { 0xD94D4109, 0xBE11157C };
	uLong const crc = crc32(0, cart, (uInt) size);
	o->board = size == 0x4000 ? O2_BOARD_LATCH : size % 0xC00 == 0 ? O2_BOARD_PAGES : O2_BOARD_ROM;
	for (size_t i = 0; size == 0x1000 && i < sizeof(dataBoard) / sizeof(*dataBoard); i++) {
		if (crc == dataBoard[i]) {
			o->board = O2_BOARD_DATA;
		}
	}
	for (size_t i = 0; size == 0x3000 && i < sizeof(latchBoard12K) / sizeof(*latchBoard12K); i++) {
		if (crc == latchBoard12K[i]) {
			o->board = O2_BOARD_LATCH;
		}
	}
	size_t const room = o->board == O2_BOARD_LATCH ? 0x4000 : size;
	o->cart = malloc(room);
	if (!o->cart) {
		return false;
	}
	if (o->board == O2_BOARD_LATCH && size == 0x3000) {
		// The 4K ROM at $0000 and again at $1000, the 8K one at $2000
		memcpy(o->cart, cart, 0x1000);
		memcpy(o->cart + 0x1000, cart, 0x3000);
	} else {
		memcpy(o->cart, cart, size);
	}
	o->cartSize = (uint32_t) room;
	if (o->board == O2_BOARD_PAGES) {
		// Pages of 3K, as many as P10 and P11 can pick (1, 2 or 4)
		uint32_t const pages = (uint32_t) size / 0xC00;
		if (pages != 1 && pages != 2 && pages != 4) {
			free(o->cart);
			o->cart = NULL;
			return false;
		}
		o->cartMask = pages - 1;
		return true;
	}
	uint32_t mask = 0x3FF;
	while (mask + 1 < size) {
		mask = mask << 1 | 1;
	}
	o->cartMask = mask;
	return true;
}

void o2Unload(struct O2* o) {
	free(o->cart);
	o->cart = NULL;
	o->cartSize = 0;
	free(o->speech);
	o->speech = NULL;
}

bool o2PlugVoice(struct O2* o, const uint8_t* chip, const uint8_t* rom, const uint8_t* extra, size_t extraSize) {
	if (o->board == O2_BOARD_DATA || o->board == O2_BOARD_LATCH) {
		return false;
	}
	free(o->speech);
	o->speech = calloc(0x10000, 1);
	if (!o->speech) {
		return false;
	}
	memcpy(o->speech + 0x1000, chip, 0x800);
	memcpy(o->speech + 0x4000, rom, 0x4000);
	if (extra) {
		memcpy(o->speech + 0x8000, extra, extraSize < 0x4000 ? extraSize : 0x4000);
	}
	return true;
}

bool o2NeedsVoice(const uint8_t* cart, size_t size, uint32_t* extraCrc) {
	// The one game that talks only through The Voice, with its own speech ROM beside its program
	*extraCrc = 0;
	if (size == 0x1000 && crc32(0, cart, 0x1000) == 0x1B9F2F16) {
		*extraCrc = 0xE79DFB75;
		return true;
	}
	return false;
}

void o2Power(struct O2* o) {
	memset(&o->m, 0, sizeof(o->m));
	o2CpuReset(&o->m.cpu);
	o->m.p1 = o->m.cpu.p1;
	o2VoiceReset(&o->m.voice.chip);
}

// The reset button: the 8048 and The Voice's chip start again
void o2Reset(struct O2* o) {
	o2CpuReset(&o->m.cpu);
	o->m.p1 = o->m.cpu.p1;
	o2VoiceReset(&o->m.voice.chip);
	o->m.voice.reset = false;
}

void o2RunFrame(struct O2* o) {
	const struct Timing* const t = timing(o);
	struct O2Machine* const m = &o->m;
	int32_t const frame = t->lineDots * t->lines;
	int32_t const vblank = t->vblankStart * t->lineDots + t->hblankStart - 1;
	o->soundFrames = 0;
	m->drawn = 0;
	for (int line = 0; line < t->lines; line++) {
		int32_t const hblank = line * t->lineDots + t->hblankStart;
		if (line == t->vblankStart) {
			while (m->dot < vblank) {
				m->dot += o2CpuStep(o, &m->cpu) * t->cycleDots;
			}
			m->vdc.status |= 0x08;
			m->vdc.irq = true;
		}
		while (m->dot < hblank) {
			m->dot += o2CpuStep(o, &m->cpu) * t->cycleDots;
		}
		catchUp(o);
		soundLine(o);
	}
	while (m->dot < frame) {
		m->dot += o2CpuStep(o, &m->cpu) * t->cycleDots;
	}
	if (o->speech) {
		voiceRun(o, frame);
	}
	m->dot -= frame;
	m->voice.dot -= frame;
}

// --- States ---

static const char stateMagic[8] = { 'A', 'R', 'Q', 'O', '2', 'S', 'T', '2' };

size_t o2StateSize(const struct O2* o) {
	(void) o;
	return sizeof(stateMagic) + sizeof(struct O2Machine);
}

void o2SaveState(const struct O2* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof(stateMagic));
	memcpy(out + sizeof(stateMagic), &o->m, sizeof(o->m));
}

bool o2LoadState(struct O2* o, const uint8_t* in, size_t size) {
	if (size < o2StateSize(o) || memcmp(in, stateMagic, sizeof(stateMagic))) {
		return false;
	}
	memcpy(&o->m, in + sizeof(stateMagic), sizeof(o->m));
	o2CpuLoaded(&o->m.cpu);
	o2VoiceLoaded(&o->m.voice.chip);
	int32_t const frame = o2FrameDots(o);
	if (o->m.dot < 0 || o->m.dot >= frame) {
		o->m.dot = 0;
	}
	uint32_t add, threshold;
	voiceRate(o, &add, &threshold);
	if (o->m.voice.dot > o->m.dot || o->m.voice.dot < -frame) {
		o->m.voice.dot = o->m.dot;
	}
	o->m.voice.phase %= threshold;
	return true;
}

// Notes on the sources:
// - Dan Boris has the control register's bit 0 enable an interrupt at each HBLANK; MAME's notes say
//   tests found none on the 8244, and it has none: none here.
// - Boris has the sound's bit 6 choose whether the shift register loops; MAME drops the bit and always
//   loops it: as MAME.
// - Boris has P20-P22 = 0 read the right joystick; MAME calls that one left, and player 1. Which is
//   player 1 differs from game to game; that one is read by 77 of the 132 games No-Intro lists, the
//   other alone by 12.
// - Boris has the 74148 give the column; it gives it inverted (as MAME has it), the BIOS reading it so.
// - The board of Videopac 31 and 40 (O2_BOARD_DATA) is known only from MAME's 4in1.cpp: no document
//   or other source has it. So are the 16K board (rally.cpp), with how the 12K dumps sit on it (MAME's
//   software list loads them at $0000 and again at $1000), and the 12K homebrew's (ktaa.cpp).
