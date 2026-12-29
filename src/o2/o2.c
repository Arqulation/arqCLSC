/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "o2/o2.h"
#include "flags.h"
#include "ramfill.h"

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

// The dot clock times 5: the NTSC 8244's 7.159 MHz crystal; 17.734 MHz over 5 times 2 for the 8245 (the
// Videopac+'s 8.867 MHz crystal doubled is the same); the C52's 17.812 MHz over 5 times 2, and the
// Jopac's 3.5625 MHz times 2
int32_t o2DotClock5(const struct O2* o) {
	switch (o->console) {
	case O2_CONSOLE_C52:
		return 35624000;
	case O2_CONSOLE_JOPAC:
		return 35625000;
	default:
		return o->pal ? 35468952 : 35795450;
	}
}

double o2Fps(const struct O2* o) {
	return o2DotClock5(o) / 5.0 / o2FrameDots(o);
}

double o2SoundRate(const struct O2* o) {
	return o2DotClock5(o) / 5.0 / timing(o)->lineDots;
}

uint32_t o2Color(int i) {
	static const uint32_t colors[16] = {
		0x000000, 0x790000, 0x006D07, 0x77670B, 0x1A37BE, 0x94309F, 0x2AAABE, 0xCECECE,
		0x676767, 0xC75151, 0x56C469, 0xC6B86A, 0x5C80F6, 0xDC84E8, 0x77E6EB, 0xFFFFFF,
	};
	return colors[i & 15];
}

// The 8245's colour pins as levels (MAME's: each of red, green and blue 0xB6 when on, the brightness
// adding 0x49 to all three), before any TV encoder
uint32_t o2RgbColor(int i) {
	uint32_t const on = (i & 8) ? 0xFF : 0xB6, off = (i & 8) ? 0x49 : 0x00;
	return ((i & 1) ? on : off) << 16 | ((i & 2) ? on : off) << 8 | ((i & 4) ? on : off);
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

// --- The Videopac+'s EF9340 and EF9341 ---

// Where in the RAMs a row and column are: rows 0-23 and the service row (31), columns 0-39; columns 32-39
// of rows 0-23, and rows 24-31, fill the gaps between
static unsigned plusAddress(unsigned x, unsigned y) {
	if ((y & 0x18) == 0x18) {
		return 0x318 | (x & 0x38) << 2 | (x & 7);
	}
	if (x & 0x20) {
		return 0x300 | (y & 7) << 5 | (y & 0x18) | (x & 7);
	}
	return ((y & 0x1F) << 5 | (x & 0x1F)) & 0x3FF;
}

// The cursor to the next column, and to the next row's first after column 39 (and the gaps' 47, 55, 63),
// row 23 followed by row 0
static void plusNext(struct O2Plus* p) {
	p->x++;
	if (p->x == 40 || p->x == 48 || p->x == 56 || p->x == 64) {
		p->x = 0;
		p->y = (p->y + 1) & 0x1F;
		if (p->y == 24) {
			p->y = 0;
		}
	}
}

// An extended character's row: the Videopac+ wires the RAM's address from the character's attributes'
// bit 7, its code's low 7 bits and the row (0-9) so that each 2K holds 10 rows of 128 characters, odd and
// even rows apart
static unsigned plusExtended(uint8_t a, uint8_t b, unsigned row) {
	unsigned const code = (a & 0x80) | (b & 0x7F);
	unsigned address = (code & 0x1F) | (row & 1) << 9 | (code & 0x80) << 3;
	if (row & 8) {
		address |= code & 0x60;
	} else {
		address |= (row & 6) << 4 | (code & 0x60) << 2;
	}
	return address;
}

// The EF9340's timing for the busy flag (the data sheet's): a window is 4 of its clocks (8 dots) and a
// line 56 of them, window 12 starting where its picture does (15 dots into the 8245's line); its display
// automaton holds the RAMs from window 12 to before window 52 on the lines it shows, while R's bit 0 is
// set, and its access automaton looks at the mailbox at every fourth window's start when the RAMs are
// free to it. The lines the 8245 has past 56 windows fall to window 55.
enum { PLUS_WINDOW = 8, PLUS_WINDOWS = 56, PLUS_SHOWN_FROM = 12, PLUS_SHOWN_TO = 52, PLUS_SLOT = 4 };

// An access to TB (or a command) sets busy until the access automaton next reads the mailbox
static void plusAccess(struct O2* o) {
	const struct Timing* const t = timing(o);
	const struct O2Plus* const p = &o->m.plus;
	int const top = o->console == O2_CONSOLE_ODYSSEY3 ? 15 : 5;
	int const shownLines = (p->r & 0x40) ? 250 : 210;
	// The EF9340's line and dot within it: its window 0 starts 81 dots before the 8245's line
	int32_t const lead = PLUS_SHOWN_FROM * PLUS_WINDOW - 15;
	int32_t line = (o->m.dot + lead) / t->lineDots;
	int32_t const at = (o->m.dot + lead) % t->lineDots;
	int window = (at / PLUS_WINDOW < PLUS_WINDOWS ? at / PLUS_WINDOW : PLUS_WINDOWS - 1) / PLUS_SLOT * PLUS_SLOT + PLUS_SLOT;
	for (;;) {
		if (window >= PLUS_WINDOWS) {
			window = 0;
			line++;
		}
		bool const shown = (p->r & 0x01) && line - top >= 0 && line - top < shownLines;
		if (!shown || window < PLUS_SHOWN_FROM || window >= PLUS_SHOWN_TO) {
			break;
		}
		window = PLUS_SHOWN_TO;
	}
	o->plusBusy = line * t->lineDots + window * PLUS_WINDOW - lead;
}

// The EF9341's two registers by its pins: C/T (1 for the command register pair) and B/A (1 for TB); a
// write to TB starts what it asks for: a command, or a transfer to or from the RAMs by the mode. What it
// asks for is done at once, the busy flag only timed (see the notes)
static void plusWrite(struct O2* o, unsigned command, unsigned b, uint8_t value) {
	struct O2Plus* const p = &o->m.plus;
	if (!b) {
		p->ta = value;
		return;
	}
	p->tb = value;
	plusAccess(o);
	if (command) {
		switch (value & 0xE0) {
		case 0x00: // Begin row: column 0 of TA's row
			p->x = 0;
			p->y = p->ta & 0x1F;
			break;
		case 0x20: // Load Y
			p->y = p->ta & 0x1F;
			break;
		case 0x40: // Load X
			p->x = p->ta & 0x3F;
			break;
		case 0x60: // Next column
			plusNext(p);
			break;
		case 0x80: // Load M
			p->mode = p->ta;
			break;
		case 0xA0: // Load R
			p->r = p->ta;
			break;
		case 0xC0: // Load Y0
			p->y0 = p->ta & 0x3F;
			break;
		}
		return;
	}
	unsigned const at = plusAddress(p->x, p->y);
	switch (p->mode & 0xE0) {
	case 0x00: // Write, then the next column
	case 0x40: // Write, staying
		p->a[at] = p->ta;
		p->b[at] = p->tb;
		if (!(p->mode & 0x40)) {
			plusNext(p);
		}
		break;
	case 0x80: { // Write a row (the mode's low 4 bits) of the extended character there
		unsigned const row = p->mode & 0x0F;
		if (p->b[at] >= 0xA0) {
			p->extended[plusExtended(p->a[at], p->b[at], row)] = p->ta;
		}
		p->mode = (uint8_t) ((p->mode & 0xF0) | (row + 1) % 10);
		break;
	}
	}
}

// Reads: TA, TB, the status (bit 7 busy) and 0; a read of TB gives it and then starts a read from the
// RAMs by the mode, into TA and TB
static uint8_t plusRead(struct O2* o, unsigned command, unsigned b) {
	struct O2Plus* const p = &o->m.plus;
	if (command) {
		return !b && o->m.dot < o->plusBusy ? 0x80 : 0;
	}
	if (!b) {
		return p->ta;
	}
	uint8_t const value = p->tb;
	plusAccess(o);
	unsigned const at = plusAddress(p->x, p->y);
	switch (p->mode & 0xE0) {
	case 0x20: // Read, then the next column
	case 0x60: // Read, staying
		p->ta = p->a[at];
		p->tb = p->b[at];
		if (!(p->mode & 0x40)) {
			plusNext(p);
		}
		break;
	case 0xA0: { // Read a row (the mode's low 4 bits) of the character there, extended or built in
		unsigned const row = p->mode & 0x0F;
		uint8_t const ca = p->a[at], cb = p->b[at];
		p->ta = p->tb = 0xFF;
		if (cb >= 0xA0) {
			p->ta = p->extended[plusExtended(ca, cb, row)];
		} else if (cb < 0x80 && row < 10) {
			p->ta = o->plusCharset[((ca & 0x80) | (cb & 0x7F)) * 10 + row];
		}
		p->mode = (uint8_t) ((p->mode & 0xF0) | (row + 1) % 10);
		break;
	}
	}
	return value;
}

// The EF9340's line (0 the service row's first) into out (320 dots: colour 0-7, plus 8 where it isn't
// boxed off): the service row, then 24 rows of 10 lines (20 when Y0's bit 5 zooms them) from Y0's row,
// each character 8 dots wide. Attributes run serially along a row: a delimiter (an alphanumeric code
// $80-$9F) sets the background and whether what follows is concealed, boxed or underlined.
static void plusLine(struct O2* o, int line, uint8_t* out) {
	struct O2Plus* const p = &o->m.plus;
	int const zoom = (p->y0 & 0x20) && line >= 10 ? 2 : 1;
	int const slice = zoom == 2 ? (line - 10) % 20 / 2 : line % 10;
	bool doubleHeight = false;
	if (line == 0) {
		p->lowerHalf = false;
	}
	memset(out, 0, 320);
	if ((p->r & 0x01) && line < ((p->r & 0x40) ? 250 : 210)) {
		int row;
		if (line < 10) {
			if (!(p->r & 0x08)) {
				memset(out, 8, 320);
				return;
			}
			row = 31;
		} else {
			row = ((p->y0 & 0x1F) + (line - 10) / (10 * zoom)) % 24;
		}
		bool conceal = false, box = (p->r & 0x02) != 0, underline = false, secondHalf = false;
		uint8_t fg = 0, bg = 0;
		unsigned bits = 0;
		for (int x = 0; x < 40; x++) {
			int s = slice;
			unsigned const at = plusAddress((unsigned) x, (unsigned) row);
			uint8_t const a = p->a[at], b = p->b[at];
			bool const delimiter = (b & 0xE0) == 0x80;
			bool blink = (p->r & 0x80) && p->blink;
			bool const cursor = (p->r & 0x10) && x == p->x && row == p->y;
			bool invert = cursor && !blink, doubleWidth = false;
			if (a & 0x80) {
				// A mosaic, or an extended character, with its own colours (a code $80-$9F is illegal)
				if (!delimiter) {
					fg = a & 7;
					bg = a >> 4 & 7;
					bits = (b & 0x80) ? p->extended[plusExtended(a, b, (unsigned) s)] : o->plusCharset[(b | 0x80) * 10 + s];
				} else {
					bits = 0xFF;
				}
			} else if (!delimiter) {
				// A character: its colour, double height (bit 4: the upper half of its rows on the first
				// row, the lower on the next), double width (bit 5), inverted (bit 6)
				if (a & 0x10) {
					doubleHeight = true;
					if (p->lowerHalf) {
						s += 10;
					}
					if (s > 0) {
						s = (s - 1) / 2;
					}
				}
				fg = a & 7;
				unsigned c;
				if (s == 9 && underline) {
					c = 0xFF;
				} else if (b & 0x80) {
					c = p->extended[plusExtended(a, b, (unsigned) s)];
				} else {
					c = o->plusCharset[(b & 0x7F) * 10 + s];
				}
				doubleWidth = (a & 0x20) != 0;
				if (!doubleWidth) {
					bits = c;
				} else if (!secondHalf) {
					// Each dot twice: the first 8 now, the rest in the next column
					bits = 0;
					for (int i = 0; i < 8; i++) {
						bits |= (c >> i & 1) * 3u << (i * 2);
					}
				}
				if (a & 0x40) {
					invert = !invert;
					blink = (p->r & 0x80) && !p->blink;
				}
			} else {
				// A delimiter: a space in its colours
				fg = a & 7;
				bg = a >> 4 & 7;
				bits = 0xFF;
			}
			if (blink && !cursor && !delimiter && !(a & 0x08)) {
				bits &= ~0xFFu;
			}
			if (invert) {
				bits ^= 0xFF;
			}
			secondHalf = doubleWidth && !secondHalf;
			// A delimiter that starts or ends a boxing zone has its second half on the zone's new side
			bool const realDelimiter = delimiter && !(a & 0x80);
			bool const boxAfter = realDelimiter ? !(b & 0x02) && (p->r & 0x02) : box;
			for (int i = 0; i < 8; i++) {
				bool const boxed = i < 4 ? box : boxAfter;
				uint8_t const colour = (conceal || boxed) ? 0 : (bits & 1) ? fg : bg;
				out[x * 8 + i] = (uint8_t) (colour | (boxed ? 0 : 8));
				bits >>= 1;
			}
			if (realDelimiter) {
				conceal = (b & 0x01) && (p->r & 0x04);
				box = boxAfter;
				underline = (b & 0x04) != 0;
			}
		}
	}
	// After a row's last line, whether the next row is the lower half of the double-height characters
	if (line >= 10 && (line & 1) && slice == 9) {
		p->lowerHalf = doubleHeight && !p->lowerHalf;
	}
}

// The blink: its phase turns every 32 frames (25 with R's bit 6)
static void plusFrame(struct O2Plus* p) {
	p->blinkCount = (uint8_t) ((p->blinkCount + 1) & 0x1F);
	if ((p->r & 0x40) && p->blinkCount == 24) {
		p->blinkCount = 0;
	}
	if (!p->blinkCount) {
		p->blink = !p->blink;
	}
}

// The 8245's line mixed with the EF9340's, which starts 15 dots in and 5 lines down (15 on the
// Odyssey³, with the NTSC 8244, as MAME places it). The EF9340's
// colour picks, by the 8243's ports 4 and 5, whether CX is high (an object the 8245 collides with); the
// 8245's colour picks, by ports 6 and 7, whether it shows in front, unless the B pin keeps it to where
// the EF9340 shows a character (not boxed off). The EF9340's colours are bright where CX is low.
static void plusMix(struct O2* o, int line, uint8_t* row, bool lum) {
	struct O2Vdc* const v = &o->m.vdc;
	struct O2Plus* const p = &o->m.plus;
	uint8_t plus[O2_WIDTH];
	memset(plus, 0, sizeof(plus));
	int const top = o->console == O2_CONSOLE_ODYSSEY3 ? 15 : 5;
	if (line >= top) {
		plusLine(o, line - top, plus + 15);
	}
	uint8_t const asked = v->reg[COLLISION];
	for (int x = 0; x < O2_WIDTH; x++) {
		uint8_t const e = plus[x] & 7;
		bool const shown = (plus[x] & 8) || !o->bPin;
		bool const cx = !(p->mixPlus >> e & 1);
		if (cx) {
			uint8_t const there = (uint8_t) o->lineObjects[x];
			if (there) {
				if (v->reg[CONTROL] & 0x10) {
					v->status |= 0x40;
					v->irq = true;
				}
				if (there & asked) {
					v->collisions |= 0x40;
				}
			}
			if (asked & 0x40) {
				v->collisions |= there;
			}
		}
		if (shown && (p->mix8245 >> (row[x] & 7) & 1)) {
			row[x] = (uint8_t) (row[x] | (lum ? 8 : 0));
		} else {
			row[x] = (uint8_t) (e | (cx ? 8 : 0));
		}
	}
}

// --- A line ---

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
	// P17 low brightens every colour (the 8245's, on the Videopac+)
	if (o->plus) {
		plusMix(o, line, row, !(o->m.p1 & 0x80));
	} else if (!(o->m.p1 & 0x80)) {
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
// the dots, counted add apiece, reach the threshold (the dot clock times 10,000, both times 5 where the
// dot clock isn't a whole number of hertz)
static inline void voiceRate(const struct O2* o, uint32_t* add, uint32_t* threshold) {
	int32_t const clock5 = o2DotClock5(o);
	*add = clock5 % 5 ? 50000u : 10000u;
	*threshold = clock5 % 5 ? (uint32_t) clock5 : (uint32_t) clock5 / 5;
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

// T0: the chip's LRQ (high while an address it was given waits), or the Home Computer Module's latch
// holding what its Z80 wrote, low without either
static int t0(struct O2* o) {
	if (o->computerRom) {
		return o2ComputerT0(o);
	}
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
	// The Chess Module's latch, with P10 and P14 low; the Home Computer Module's, with P11 low
	if (o->chessRom && (a & 0xA0) == 0xA0 && !(p1 & 0x11)) {
		o2ChessRun(o, o->m.dot);
		value &= o->m.chess.fromModule;
	}
	if (o->computerRom && (a & 0xA0) == 0xA0 && !(p1 & 0x02)) {
		value &= o2ComputerRead(o);
	}
	// The Videopac+'s EF9341, with P15 low: A2 its R/W pin (so a read with A2 low writes it what the
	// bus holds), A1 C/T, A0 B/A
	if (o->plus && !(p1 & 0x20)) {
		catchUp(o);
		if (a & 4) {
			value &= plusRead(o, a & 2, a & 1);
		} else {
			plusWrite(o, a & 2, a & 1, value);
		}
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
	// The Videopac+'s Service Test cartridge: with P11 low, a write shows its two nibbles on the digits
	// through 7448 decoders (whose 10 to 15 are odd shapes, 15 blank)
	if (o->ledDigits == 2 && !(p1 & 0x40) && !(p1 & 0x02)) {
		static const uint8_t decoded[16] = {
			0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7C, 0x07, 0x7F, 0x67, 0x58, 0x4C, 0x62, 0x69, 0x78, 0x00,
		};
		o->led.segments[0] = decoded[value >> 4];
		o->led.segments[1] = decoded[value & 0x0F];
	}
	if (o->chessRom && !(p1 & 0x40) && !(p1 & 0x11) && (a & 0x80)) {
		o2ChessRun(o, o->m.dot);
		o->m.chess.toModule = value;
	}
	if (o->computerRom && !(p1 & 0x40) && !(p1 & 0x10) && (a & 0x80)) {
		o2ComputerWrite(o, value);
	}
	if (o->plus && !(p1 & 0x20)) {
		catchUp(o);
		if (a & 4) {
			(void) plusRead(o, a & 2, a & 1);
		} else {
			plusWrite(o, a & 2, a & 1, value);
		}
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
		o2ChessPort(o, value);
		o2ComputerPort(o, value);
	}
	// The Videopac's Service Test cartridge: its digit latches the BUS, inverted, as P10 falls; P11 low
	// lights its point
	if (o->ledDigits == 1 && port == 0) {
		o->led.bus = value;
	}
	if (o->ledDigits == 1 && port == 1) {
		uint8_t segments = o->led.segments[0];
		if (o->led.p1 & ~value & 1) {
			segments = (uint8_t) ~o->led.bus;
		}
		o->led.segments[0] = (uint8_t) ((segments & 0x7F) | (~value & 2) << 6);
		o->led.p1 = value;
	}
}

// The Videopac+'s 8243: ports 4 and 5 the EF9340's colours that put CX high, 6 and 7 the 8245's that
// show in front (each port a nibble, 4 and 6 the high ones); a read gives what the port's latch holds.
// Without it, the expander's lines read high.
static uint8_t expander(struct O2* o, unsigned op, unsigned port, uint8_t value) {
	if (!o->plus) {
		return 0x0F;
	}
	struct O2Plus* const p = &o->m.plus;
	uint8_t* const mix = port < 6 ? &p->mixPlus : &p->mix8245;
	unsigned const shift = (port & 1) ? 0 : 4;
	uint8_t nibble = (uint8_t) (*mix >> shift & 0x0F);
	if (op == 0) {
		return nibble;
	}
	nibble = op == 1 ? value : op == 2 ? (uint8_t) (nibble | value) : (uint8_t) (nibble & value);
	catchUp(o);
	*mix = (uint8_t) ((*mix & ~(0x0F << shift)) | (nibble & 0x0F) << shift);
	return 0x0F;
}

#define MCS48_NAME(x) o2Cpu##x
#define MCS48_BUS struct O2
#define MCS48_ROM(m, a) programRead(m, a)
#define MCS48_XRD(m, a) externalRead(m, a)
#define MCS48_XWR(m, a, v) externalWrite(m, a, v)
#define MCS48_IN(m, p) portIn(m, p)
#define MCS48_OUT(m, p, v) portOut(m, p, v)
#define MCS48_T0(m) t0(m)
#define MCS48_T1(m) blanking(m)
#define MCS48_INT(m) (!(m)->m.vdc.irq)
#define MCS48_EXPANDER(m, op, p, v) expander(m, op, p, v)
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
	// The Service Test cartridges: the Videopac's, 2K with a digit; the Videopac+'s, 8K on the 16K
	// board (so seen twice there) with two
	o->ledDigits = size == 0x800 && crc == 0x3FB92BF1 ? 1 : size == 0x2000 && crc == 0xB72B1494 ? 2 : 0;
	if (o->ledDigits == 2) {
		o->board = O2_BOARD_LATCH;
	}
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
	} else if (o->board == O2_BOARD_LATCH && size == 0x2000) {
		memcpy(o->cart, cart, 0x2000);
		memcpy(o->cart + 0x2000, cart, 0x2000);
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
	free(o->chessRom);
	o->chessRom = NULL;
	free(o->computerRom);
	o->computerRom = NULL;
	free(o->computerHigh);
	o->computerHigh = NULL;
	o2TapeEject(o);
	o->plus = o->bPin = false;
	o->console = O2_CONSOLE_ODYSSEY2;
	o->ledDigits = 0;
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

bool o2ForPlus(const uint8_t* cart, size_t size) {
	// The ROMs MAME's software list (0.289) sets the B pin for
	static const uint32_t bPin[] = {
		0x02743352, 0x06861A9C, 0x0D2D721D, 0x0E039F31, 0x105231F8, 0x1931F5C5, 0x1C750349,
		0x20E2F7BE, 0x2391C2FB, 0x26B0FF5B, 0x2FCE9245, 0x3026E732, 0x3150A9BF, 0x38269D8B,
		0x3C949A57, 0x4CEC1404, 0x4E2CC6D3, 0x50AF9D45, 0x5987097E, 0x68560DC7, 0x6FABCB7E,
		0x764894A1, 0x7C989567, 0x8E824B98, 0x9585D511, 0x9BC04EBB, 0x9D2C45DC, 0x9D72D4E9,
		0x9E42E766, 0xA75C42F8, 0xA8DBED92, 0xAC5C74E6, 0xB2F0F0B4, 0xB2FFB353, 0xB4735E6B,
		0xB5FB1416, 0xB72B1494, 0xB932D584, 0xBE11157C, 0xC4134DF8, 0xCFCA6F39, 0xD94D4109,
		0xDEE70B33, 0xE5D2CF23, 0xE5FB4260, 0xE8E985D4, 0xEE3EE642,
	};
	uLong const crc = crc32(0, cart, (uInt) size);
	for (size_t i = 0; i < sizeof(bPin) / sizeof(*bPin); i++) {
		if (crc == bPin[i]) {
			return true;
		}
	}
	return false;
}

bool o2ForPal(const uint8_t* cart, size_t size) {
	return size == 0x800 && crc32(0, cart, 0x800) == 0x3FB92BF1;
}

int o2PlusConsole(const uint8_t* cart, size_t size) {
	// MAME's list (0.289): the Videopac+ games Brandt published, for its Jopac; and the Odyssey³'s
	// prototypes, which "won't work properly on European VP+ consoles"
	static const uint32_t jopac[] = {
		0x105231F8, 0x38269D8B, 0x4CEC1404, 0x50AF9D45, 0x68560DC7, 0x9BC04EBB, 0xAC5C74E6, 0xB2F0F0B4,
		0xB5FB1416, 0xCFCA6F39,
	};
	static const uint32_t odyssey3[] = { 0x0E039F31, 0x3026E732, 0x3150A9BF, 0x5987097E, 0xE5D2CF23, 0xE8E985D4 };
	uLong const crc = crc32(0, cart, (uInt) size);
	for (size_t i = 0; i < sizeof(jopac) / sizeof(*jopac); i++) {
		if (crc == jopac[i]) {
			return O2_CONSOLE_JOPAC;
		}
	}
	for (size_t i = 0; i < sizeof(odyssey3) / sizeof(*odyssey3); i++) {
		if (crc == odyssey3[i]) {
			return O2_CONSOLE_ODYSSEY3;
		}
	}
	return O2_CONSOLE_G7400;
}

void o2PlugPlus(struct O2* o, const uint8_t* charset, bool bPin) {
	memcpy(o->plusCharset, charset, sizeof(o->plusCharset));
	o->plus = true;
	o->bPin = bPin;
	if (o->console != O2_CONSOLE_JOPAC && o->console != O2_CONSOLE_ODYSSEY3) {
		o->console = O2_CONSOLE_G7400;
	}
	o->pal = o->console != O2_CONSOLE_ODYSSEY3;
}

void o2Power(struct O2* o) {
	memset(&o->m, 0, sizeof(o->m));
	if (o->randomRam) {
		// The 8048's 64 bytes and the 128 of RAM; the Videopac+'s two 1K RAMs and its extended characters'
		// 2K; the Chess Module's 2K. (The 8244's registers are left as they are.)
		struct O2Machine* const m = &o->m;
		ramFillBytes(m->cpu.ram, 0x40, 0xFF, RAMFILL_CPU);
		ramFillBytes(m->ram, sizeof(m->ram), 0xFF, RAMFILL_MAIN);
		if (o->plus) {
			ramFillBytes(m->plus.a, sizeof(m->plus.a), 0xFF, RAMFILL_VIDEO);
			ramFillBytes(m->plus.b, sizeof(m->plus.b), 0xFF, RAMFILL_GRAPHICS);
			ramFillBytes(m->plus.extended, sizeof(m->plus.extended), 0xFF, RAMFILL_EXTRA);
		}
		if (o->chessRom) ramFillBytes(m->chess.ram, sizeof(m->chess.ram), 0xFF, RAMFILL_EXPANSION);
	}
	o2CpuReset(&o->m.cpu);
	o->m.p1 = o->m.cpu.p1;
	o2VoiceReset(&o->m.voice.chip);
	// The 8243's ports start high
	o->m.plus.mixPlus = o->m.plus.mix8245 = 0xFF;
	o->dotFraction = 0;
	o->plusBusy = 0;
	memset(&o->led, 0, sizeof(o->led));
	o2ChessPower(o);
	o2ComputerPower(o);
}

// The reset button: the 8048 and The Voice's chip start again
void o2Reset(struct O2* o) {
	o2CpuReset(&o->m.cpu);
	o->m.p1 = o->m.cpu.p1;
	o2VoiceReset(&o->m.voice.chip);
	o->m.voice.reset = false;
	o2ChessReset(o);
	o2ComputerReset(o);
}

// An instruction of the 8048's, and the dots it took: its machine cycles' whole dots, and on the Jopac
// (fraction) the 477/5911 of a dot more each cycle takes there (15 cycles of its 5.911 MHz crystal, at
// 7.125 million dots a second: 18 and 477/5911)
static inline __attribute__((always_inline)) int32_t cpuDots(struct O2* o, int cycleDots, bool fraction) {
	int32_t const cycles = o2CpuStep(o, &o->m.cpu);
	if (!fraction) {
		return cycles * cycleDots;
	}
	uint32_t const sum = o->dotFraction + (uint32_t) cycles * 477u;
	o->dotFraction = sum % 5911u;
	return cycles * cycleDots + (int32_t) (sum / 5911u);
}

static inline __attribute__((always_inline)) void runFrame(struct O2* o, bool fraction) {
	const struct Timing* const t = timing(o);
	struct O2Machine* const m = &o->m;
	int32_t const frame = t->lineDots * t->lines;
	int32_t const vblank = t->vblankStart * t->lineDots + t->hblankStart - 1;
	o->soundFrames = 0;
	m->drawn = 0;
	if (o->plus) {
		plusFrame(&m->plus);
	}
	for (int line = 0; line < t->lines; line++) {
		int32_t const hblank = line * t->lineDots + t->hblankStart;
		if (line == t->vblankStart) {
			while (m->dot < vblank) {
				m->dot += cpuDots(o, t->cycleDots, fraction);
			}
			m->vdc.status |= 0x08;
			m->vdc.irq = true;
		}
		while (m->dot < hblank) {
			m->dot += cpuDots(o, t->cycleDots, fraction);
		}
		catchUp(o);
		soundLine(o);
	}
	while (m->dot < frame) {
		m->dot += cpuDots(o, t->cycleDots, fraction);
	}
	if (o->speech) {
		voiceRun(o, frame);
	}
	m->dot -= frame;
	if (o->plus) {
		o->plusBusy = o->plusBusy > frame ? o->plusBusy - frame : 0;
	}
	// The modules' clocks (each runs only when it's plugged in)
	if (o->speech) {
		m->voice.dot -= frame;
	}
	if (o->chessRom) {
		o2ChessRun(o, frame);
		m->chess.dot -= frame;
	}
	if (o->computerRom) {
		o2ComputerRun(o, frame);
		o->computer.dot -= frame;
	}
}

void o2RunFrame(struct O2* o) {
	if (o->console == O2_CONSOLE_JOPAC) {
		runFrame(o, true);
	} else {
		runFrame(o, false);
	}
}

// --- States ---

static const char stateMagic[8] = { 'A', 'R', 'Q', 'O', '2', 'S', 'T', '2' };

// After O2Machine: the Jopac's fraction of a dot, and the Home Computer Module (and its second 16K of RAM),
// on the consoles that have them (so the others' states are as they were)
size_t o2StateSize(const struct O2* o) {
	return sizeof(stateMagic) + sizeof(struct O2Machine) + (o->console == O2_CONSOLE_JOPAC ? sizeof(o->dotFraction) : 0) +
		(o->computerRom ? sizeof(o->computer) : 0) + (o->computerHigh ? 0x4000 : 0) + (o->ledDigits ? sizeof(o->led) : 0) +
		(o->plus ? sizeof(o->plusBusy) : 0);
}

void o2SaveState(const struct O2* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof(stateMagic));
	memcpy(out + sizeof(stateMagic), &o->m, sizeof(o->m));
	out += sizeof(stateMagic) + sizeof(o->m);
	if (o->console == O2_CONSOLE_JOPAC) {
		memcpy(out, &o->dotFraction, sizeof(o->dotFraction));
		out += sizeof(o->dotFraction);
	}
	if (o->computerRom) {
		memcpy(out, &o->computer, sizeof(o->computer));
		out += sizeof(o->computer);
	}
	if (o->computerHigh) {
		memcpy(out, o->computerHigh, 0x4000);
		out += 0x4000;
	}
	if (o->ledDigits) {
		memcpy(out, &o->led, sizeof(o->led));
		out += sizeof(o->led);
	}
	if (o->plus) {
		memcpy(out, &o->plusBusy, sizeof(o->plusBusy));
	}
}

bool o2LoadState(struct O2* o, const uint8_t* in, size_t size) {
	if (size < o2StateSize(o) || memcmp(in, stateMagic, sizeof(stateMagic))) {
		return false;
	}
	memcpy(&o->m, in + sizeof(stateMagic), sizeof(o->m));
	const uint8_t* more = in + sizeof(stateMagic) + sizeof(o->m);
	if (o->console == O2_CONSOLE_JOPAC) {
		memcpy(&o->dotFraction, more, sizeof(o->dotFraction));
		o->dotFraction %= 5911u;
		more += sizeof(o->dotFraction);
	}
	if (o->computerRom) {
		memcpy(&o->computer, more, sizeof(o->computer));
		more += sizeof(o->computer);
	}
	if (o->computerHigh) {
		memcpy(o->computerHigh, more, 0x4000);
		more += 0x4000;
	}
	if (o->ledDigits) {
		memcpy(&o->led, more, sizeof(o->led));
		more += sizeof(o->led);
	}
	if (o->plus) {
		memcpy(&o->plusBusy, more, sizeof(o->plusBusy));
	}
	mcs48FlagsLoaded(&o->m.cpu);
	flagLoaded(&o->m.vdc.soundDue);
	flagLoaded(&o->m.vdc.soundWritten);
	flagLoaded(&o->m.vdc.soundBit);
	flagLoaded(&o->m.vdc.irq);
	flagLoaded(&o->m.voice.reset);
	flagLoaded(&o->m.plus.blink);
	flagLoaded(&o->m.plus.lowerHalf);
	o2CpuLoaded(&o->m.cpu);
	o2VoiceLoaded(&o->m.voice.chip);
	int32_t const frame = o2FrameDots(o);
	if (o->m.dot < 0 || o->m.dot >= frame) {
		o->m.dot = 0;
	}
	// Busy lasts at most 44 windows, less than two lines
	if (o->plusBusy < 0 || o->plusBusy > o->m.dot + 2 * timing(o)->lineDots) {
		o->plusBusy = 0;
	}
	uint32_t add, threshold;
	voiceRate(o, &add, &threshold);
	if (o->m.voice.dot > o->m.dot || o->m.voice.dot < -frame) {
		o->m.voice.dot = o->m.dot;
	}
	o->m.voice.phase %= threshold;
	if (o->m.chess.dot > o->m.dot || o->m.chess.dot < -frame) {
		o->m.chess.dot = o->m.dot;
	}
	o2ChessLoaded(o);
	if (o->computerRom) {
		if (o->computer.dot > o->m.dot || o->computer.dot < -frame) {
			o->computer.dot = o->m.dot;
		}
		o2ComputerLoaded(o);
	}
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
// - The EF9340 and EF9341 follow Thomson-EFCIS's data sheet (Advance Information, 1981) and application
//   note NA-006A; MAME's ef9340_1.cpp for what they leave out, and the Videopac+'s wiring (the 8243's
//   ports, the colour mixing, the extended RAM's address) from MAME's odyssey2.cpp alone. Where they
//   differ: the data sheet has a delimiter at a boxing zone's border show half of itself and underline
//   every alphanumeric character, extended ones too; MAME shows all or none of it and underlines only
//   the built-in ones: as the data sheet. It has the blink at "0.5 Hz"; MAME turns its phase every 25
//   frames at 50 Hz (a 1 Hz cycle): as MAME, the figure being unclear. The busy flag (the status's bit
//   7) is timed as the data sheet has it: set by a command or a TB access, it reads set until the
//   EF9340's access automaton takes the mailbox, which it looks at every four windows (8 dots each)
//   when the display automaton doesn't hold the RAMs: at most 4 windows with the display off, 44 while
//   it draws a line (from window 12 to 52). Where the windows fall in the 8245's line is taken from
//   where the picture starts (window 12 at 15 dots in); the data sheet gives no tie to the 8245. What
//   was asked is still done at once (MAME does all at once, busy never set), so a game that doesn't
//   wait for busy to fall gets what it wrote rather than a transfer lost, which no game here is known
//   to rely on; the time it waits is now the console's.
// - The board of Videopac 31 and 40 (O2_BOARD_DATA) is known only from MAME's 4in1.cpp: no document
//   or other source has it. So are the 16K board (rally.cpp), with how the 12K dumps sit on it (MAME's
//   software list loads them at $0000 and again at $1000), and the 12K homebrew's (ktaa.cpp).
// - The Service Test cartridges' LEDs are known only from MAME's test.cpp and rally.cpp: the
//   Videopac's digit latches the inverted BUS as P10 falls, P11 low lighting its point; the
//   Videopac+'s two sit on the 16K board and take a write's nibbles, through 7448 decoders, while P11
//   is low. Which console the plain one is for isn't written down either: it's in MAME's Videopac
//   (European) list, and its character screen, timed by the event counter, only holds together at the
//   8245's line rate, so it runs on the Videopac.
// - The C52, the Jopac and the Odyssey³: no Philips or Brandt document for them has been found. Their
//   clocks, BIOSes and chips are MAME's odyssey2.cpp's: the C52 a Videopac whose 17.812 MHz crystal runs
//   both the 8048 (over 3) and the 8245 (over 5), so 18 dots a cycle at a dot clock 0.44% faster; the
//   Jopac a Videopac+ whose 8245 and EF9340/41 run at 3.5625 MHz while its 8048 keeps the G7400's
//   5.911 MHz, so a cycle is 18 and 477/5911 dots, the fraction carried from one instruction to the
//   next (and kept in the Jopac's states); the Odyssey³ a Videopac+ on the NTSC 8244 and the Odyssey²'s
//   clocks, its EF9340 starting 15 lines down to the G7400's 5. MAME has the G7400's 8048 at 5.911 MHz
//   against an 8245 from 17.734 MHz (18.0015 dots a cycle); it's kept at 18, as before.
// - MAME says the Jopac "has an RGB port" and gives every console a switch between its RF colours and
//   the 8244's RGB levels, RF unless set. Here the Jopac shows the RGB levels, as through that port,
//   and every other console the RF colours.
// - Auto picks the Jopac for the Videopac+ games MAME's list has Brandt publish (most dumped as jo_...)
//   and the Odyssey³ for the prototypes it lists as the Odyssey³'s (o3_...), which it says "won't work
//   properly on European VP+ consoles". Nothing marks a game as the C52's, so Auto never picks it.
// - The Odyssey³'s keyboard is from MAME's o3 ports alone. MAME puts the typewriter row's - and = on
//   Page Down and Page Up, leaving the main keyboard's on the fifth row's; here the main keyboard's are
//   the typewriter row's and the number pad's the fifth row's, its Enter the Enter key (the Odyssey³
//   has no Ret).
// - Power-On Memory's Random (ramfill.h) fills the 8048's 64 bytes, the 128-byte RAM, the Videopac+'s
//   two 1K RAMs and its 2K of extended characters, the Chess Module's 2K and the Home Computer Module's
//   RAM. The 8244's object, character and quad registers are left clear: they're the chip's registers,
//   and what it holds at power on isn't documented. The reset button keeps every RAM.
