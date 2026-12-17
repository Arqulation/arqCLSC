/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cv.h"
#include "ramfill.h"
#include <string.h>
#include <zlib.h>

_Static_assert(sizeof(struct CvMachine) == 208, "CvMachine has padding");

static const char stateMagic[8] = { 'A', 'R', 'Q', 'C', 'A', 'S', 'V', '1' };

// The cartridges MAME's list has, by their program's and patterns' CRC-32s: the chip and how the
// cartridge wires the console's controls to it (see Cv), as the chip's designer tabled the connections
// of the cartridge port to the chip's pins (notes 5-6). Three he didn't table are taken from their code.
enum { NO = 0, UL = CV_KNOB_UL + 1, LL = CV_KNOB_LL + 1, LR = CV_KNOB_LR + 1, UR = CV_KNOB_UR + 1 };
static const struct Cart {
	uint32_t program, patterns;
	int chip;
	uint8_t strobe[5], key[7], paddle[4];
} carts[] = {
	{ 0xF917D2F0, 0xBF085553, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 0, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	{ 0x34127969, 0x603FA141, CV_UPD778, { 2, 0, 2, 0, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { LR, NO, NO, NO } },
	{ 0x538C13D3, 0xD343ECA4, CV_UPD777, { 0, 1, 1, 1, 1 }, { 6, 6, 5, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	{ 0x030FC0D2, 0x7DF5EB39, CV_UPD777, { 0, 0, 0, 0, 1 }, { 0, 0, 0, 4, 0, 0, 1 }, { UL, LL, LR, UR } },
	{ 0x2BBE734F, 0x5EFBC1F4, CV_UPD774, { 0, 2, 2, 1, 1 }, { 7, 6, 0, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	{ 0x254127D5, 0xE17F5D04, CV_UPD777, { 0, 1, 2, 0, 1 }, { 2, 3, 0, 4, 0, 0, 1 }, { NO, NO, NO, NO } },
	{ 0xE453A00C, 0x75DEFFBD, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	{ 0x2691F5CE, 0x8B0C00BD, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	// Not in the designer's table: the second bat-and-ball cartridge as the first (it reads PD1 the same
	// way), the other two as most
	{ 0x65DAE0CB, 0x434209F8, CV_UPD777, { 2, 0, 2, 0, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { LR, NO, NO, NO } },
	{ 0x81903844, 0xABF87CAA, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
	{ 0x709002F2, 0x51654EB2, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { NO, NO, NO, NO } },
};
// What an unknown set gets: the wiring most cartridges have, with a knob on each PD input
static const struct Cart usual = {
	0, 0, CV_UPD777, { 0, 2, 2, 1, 1 }, { 7, 6, 5, 4, 3, 2, 1 }, { UL, LL, LR, UR }
};

// The console's key matrix, as the designer tabled it: at each row (B9-B15) the control closing it to
// each column (A12, A11, A10, A9, A8); the slide switch's five positions close A12 to B15-B11
static const uint16_t matrix[7][5] = {
	{ 0, CV_PUSH1, CV_PUSH3, 0, 0 },
	{ 0, CV_PUSH2, CV_PUSH4, 0, 0 },
	{ 0, 0, 0, 0, CV_OPTION },
	{ 0, 0, 0, 0, CV_SELECT },
	{ 0, 0, 0, CV_LEVER1_LEFT, CV_LEVER2_LEFT },
	{ 0, 0, 0, CV_LEVER1_RIGHT, CV_LEVER2_RIGHT },
	{ 0, 0, 0, 0, CV_START },
};

// The mode register (as its 7 bits): REV, brightness, hue (dense), black and white, the background's R, G, B
enum { MODE_REV = 0x40, MODE_BRIGHT = 0x20, MODE_DENSE = 0x10, MODE_BW = 0x08 };
// The raster: horizontal blank over HC 0-15, the vertical counter's count pulses at HC 39 and 85
enum { PICTURE_HC = 16, PULSE1_HC = 39, PULSE2_HC = 85 };
// The sprites (H 00-18) whose ySUB the VBLK instruction clears; the patterns that are bent, and that
// repeat across
enum { SPRITES = 0x19, BENT_FIRST = 0x30, BENT_LAST = 0x66, REPEAT_X = 0x70 };
// The sound's scale (two outputs of 0 or 1), the REV pin's fall (a time constant of 3200 pulses, 0.1 s)
// and the high-pass filter's pole (11 Hz). On the uPD778's cartridge the REV pin follows its own
// reverberating circuit, whose 10 uF and 150k fall in 1.5 s (47203 pulses; note 8).
enum { SOUND_SCALE = 6000, REV_FULL = 65536, REV_FALL = 3200, REV_FALL_778 = 47203, FILTER_POLE = 4087 };
// The light gun sees a dot whose colour is at least this bright (of 255, as Y of the palette's RGB)
enum { GUN_LIGHT = 64 };

const uint32_t cvPalette[CV_COLORS] = {
	0x000000, 0x0055B1, 0x0000B1, 0x00B100, 0x00B1B1, 0xB10000, 0xB100B1, 0xB1B100, 0xB15500, 0x007BFF,
	0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFF7B00, 0x5581B1, 0x5555B1, 0x55B155,
	0x55B1B1, 0xB15555, 0xB155B1, 0xB1B155, 0xB18155, 0x7BBAFF, 0x7B7BFF, 0x7BFF7B, 0x7BFFFF, 0xFF7B7B,
	0xFF7BFF, 0xFFFF7B, 0xFFBA7B, 0xB1B1B1, 0xB1B1B1, 0xB1B1B1, 0xB1B1B1, 0xB1B1B1, 0xB1B1B1, 0xB1B1B1,
	0xB1B1B1, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF,
};
enum { GRAY = 0, BRIGHT = 8, DENSE = 0, THIN = 16, NONE = 32 };

static const struct Cart* cartOf(const uint8_t* set, size_t size) {
	if (size != CV_SET_BYTES) return NULL;
	uint32_t const program = (uint32_t) crc32(0, set, CV_PROGRAM_BYTES);
	for (size_t i = 0; i < sizeof carts / sizeof *carts; i++) {
		if (carts[i].program == program) return &carts[i];
	}
	return NULL;
}

bool cvKnows(const uint8_t* set, size_t size) {
	return cartOf(set, size) != NULL;
}

bool cvIsSet(size_t size) {
	return size == CV_SET_BYTES;
}

// --- The raster

// The vertical counter: half lines from 0 in the odd field, from 1 in the even (the field's first half
// line is the odd field's last)
static unsigned vcOf(unsigned halfLine) {
	return halfLine < CV_HALF_LINES ? halfLine : halfLine - (CV_HALF_LINES - 1);
}

// Vertical blank: VC 0-47 in the odd field, 1-48 in the even
static bool vblankAt(unsigned halfLine) {
	return halfLine < CV_HALF_LINES ? halfLine < 48 : vcOf(halfLine) <= 48;
}

// The half lines since the picture began (negative in vertical blank)
static int pictureHalfLines(unsigned halfLine) {
	return halfLine < CV_HALF_LINES ? (int) halfLine - 48 : (int) vcOf(halfLine) - 49;
}

// The line buffer the picture shows: B while VC bit 3 is set, else A; HNRM writes the other
static unsigned shownBuffer(const struct CvMachine* m) {
	return vcOf(m->halfLine) >> 3 & 1;
}

// --- The controls

// KIN: each key input with a closed control between its row and a column whose strobe is low (pressed
// reads 1)
static uint8_t keyInputs(const struct Cv* o) {
	uint8_t kin = 0;
	for (unsigned row = 0; row < 7; row++) {
		unsigned const k = o->key[row];
		if (!k) continue;
		for (unsigned column = 0; column < 5; column++) {
			unsigned const s = o->strobe[column];
			if (!s || (o->m.stb >> (s - 1) & 1)) continue;
			bool const closed = column == 0 ? o->slide == 7 - row : (o->buttons & matrix[row][column]) != 0;
			if (closed) kin |= (uint8_t) (1 << (k - 1));
		}
	}
	return kin;
}

// The key matrix's rows (B9-B15, bit 0 B9) pulled low by a closed control at a column whose strobe is low
static unsigned rowsLow(const struct Cv* o) {
	unsigned rows = 0;
	for (unsigned row = 0; row < 7; row++) {
		for (unsigned column = 0; column < 5; column++) {
			unsigned const s = o->strobe[column];
			if (!s || (o->m.stb >> (s - 1) & 1)) continue;
			if (column == 0 ? o->slide == 7 - row : (o->buttons & matrix[row][column]) != 0) rows |= 1u << row;
		}
	}
	return rows;
}

// A PD input: its knob's capacitor, held empty through vertical blank, charges through the knob's
// resistance, reading 1 once past the threshold; the knobs' travel spans the picture
static bool paddleInput(const struct Cv* o, unsigned pd) {
	unsigned const knob = o->paddle[pd];
	if (!knob) return false;
	int const since = pictureHalfLines(o->m.halfLine);
	return since >= 0 && since >= 2 + o->knobs[knob - 1] * 470 / 255;
}

// --- The picture

static uint8_t foreground(unsigned rgb, unsigned mode) {
	unsigned const thin = mode & MODE_DENSE ? DENSE : THIN;
	if (mode & MODE_BW) {
		if (rgb == 7) return 1 + BRIGHT + NONE;
		if (rgb == 0) return 0;
	}
	return (uint8_t) (1 + rgb + BRIGHT + thin);
}

static uint8_t background(unsigned mode) {
	unsigned const thin = mode & MODE_DENSE ? DENSE : THIN, rgb = mode & 7;
	if (mode & MODE_BW) {
		if (rgb == 7) return 1 + GRAY + NONE;
		if (rgb == 0) return 0;
		return (uint8_t) (1 + rgb + GRAY + thin);
	}
	return (uint8_t) (1 + rgb + (mode & MODE_BRIGHT ? BRIGHT : GRAY) + thin);
}

// The line as the pattern shifter makes it, at HC 16: the shown line buffer's 12 sprites loaded in the
// order the shifter meets them (by X, then the buffer's order, oldest first); a later sprite's dot
// replaces an earlier one's unless that was PRIO, PRIO and the bent flags gather
enum { DOT_SET = 1, DOT_PRIO = 2, DOT_BENT0 = 4, DOT_BENT1 = 8 };
static void drawLine(struct Cv* o) {
	struct CvMachine* const m = &o->m;
	unsigned const vc = vcOf(m->halfLine);
	int const row = (int) (vc >> 1) - CV_FIRST_LINE;
	if (row < 0 || row >= CV_HEIGHT) return;
	uint8_t* const out = o->picture + row * CV_WIDTH;
	unsigned const mode = m->shownMode;
	uint8_t flags[CV_DOTS] = { 0 }, rgbs[CV_DOTS] = { 0 };
	if (m->disp) {
		const uint8_t* const buffer = m->lines[shownBuffer(m)];
		uint8_t order[CV_LINE_SPRITES];
		unsigned count = 0;
		for (int i = CV_LINE_SPRITES - 1; i >= 0; i--) {
			uint8_t const h = buffer[i];
			unsigned at = count++;
			while (at > 0 && m->ram[order[at - 1]][1] > m->ram[h][1]) {
				order[at] = order[at - 1];
				at--;
			}
			order[at] = h;
		}
		for (unsigned i = 0; i < count; i++) {
			const uint8_t* const s = m->ram[order[i]];
			unsigned const x = s[1], ptn = s[2], prio = s[0] & 1, rgb = s[3] >> 1 & 7;
			unsigned const y = (unsigned) ((s[3] >> 4) - (s[3] & 1)) & 7;
			// y' 1-7 pick the pattern's 7 rows; 0 (a sprite not begun or done, left in the buffer) none
			unsigned const bits = y ? o->patterns[ptn][y - 1] : 0;
			unsigned const kind = ptn >= BENT_FIRST && ptn <= BENT_LAST ? (ptn & 1 ? DOT_BENT1 : DOT_BENT0) : 0;
			unsigned const end = ptn >= REPEAT_X ? 64 + 8 * (ptn & 3) : 0;
			for (unsigned start = x; start == x || start < end; start += 8) {
				for (unsigned b = 0; b < 8; b++) {
					unsigned const hc = start + b;
					if (!(bits >> (7 - b) & 1) || (end && hc >= end) || hc < PICTURE_HC || hc >= CV_LINE_CLOCKS) continue;
					unsigned const d = hc - PICTURE_HC;
					if (!(flags[d] & DOT_PRIO)) rgbs[d] = (uint8_t) rgb;
					flags[d] |= (uint8_t) (DOT_SET | (prio ? DOT_PRIO : 0) | kind);
				}
			}
		}
	}
	// Vertical blank begins or ends with a count pulse partway along some lines
	unsigned const at39 = (m->halfLine + 1) % (2 * CV_HALF_LINES), at85 = (m->halfLine + 2) % (2 * CV_HALF_LINES);
	bool const blank0 = vblankAt(m->halfLine), blank39 = vblankAt(at39), blank85 = vblankAt(at85);
	bool blank[CV_DOTS];
	uint8_t const back = m->disp ? background(mode) : 0;
	for (unsigned d = 0; d < CV_DOTS; d++) {
		unsigned const hc = d + PICTURE_HC;
		blank[d] = hc < PULSE1_HC ? blank0 : hc < PULSE2_HC ? blank39 : blank85;
		memset(out + d * CV_SUB, blank[d] ? 0 : back, CV_SUB);
	}
	// The bent patterns' dots start a quarter dot later each line of the four (PTN bit 1 clear) or
	// earlier (set)
	unsigned const quarter = vc >> 1 & 3;
	for (unsigned d = 0; d < CV_DOTS; d++) {
		if (!(flags[d] & DOT_SET) || (!rgbs[d] && !(flags[d] & DOT_PRIO))) continue;
		uint8_t const colour = foreground(rgbs[d], mode);
		unsigned shifts[2], n = 0;
		if (flags[d] & DOT_BENT0) shifts[n++] = quarter;
		if (flags[d] & DOT_BENT1) shifts[n++] = 3 - quarter;
		if (!n) shifts[n++] = 0;
		for (unsigned i = 0; i < n; i++) {
			for (unsigned q = 0; q < CV_SUB; q++) {
				unsigned const p = d * CV_SUB + shifts[i] + q;
				if (p < CV_WIDTH && !blank[p / CV_SUB]) out[p] = colour;
			}
		}
	}
	// The light gun's phototransistor sees the dot it points at light up as the beam draws it, at that
	// dot's HC (note 7)
	if (o->gun && o->gunX >= 0 && o->gunX < CV_WIDTH && o->gunY == row) {
		uint32_t const rgb = cvPalette[out[o->gunX] % CV_COLORS];
		unsigned const y = (299 * (rgb >> 16) + 587 * (rgb >> 8 & 0xFF) + 114 * (rgb & 0xFF)) / 1000;
		if (y >= GUN_LIGHT) m->gunAt = (uint8_t) (PICTURE_HC + o->gunX / CV_SUB);
	}
}

// --- The sound

// A side's down counter, counted by each count pulse: at 1 its output turns over and it takes the
// frequency again; a frequency of 1 holds the output high (silence)
static void soundSide(uint8_t* counter, bool* output, uint8_t frequency) {
	if (*counter == 1) {
		*output = !*output;
		*counter = frequency;
	} else {
		*counter = (uint8_t) ((*counter - 1) & 0x7F);
	}
	if (frequency == 1) *output = true;
}

static void soundPulse(struct Cv* o) {
	struct CvMachine* const m = &o->m;
	soundSide(&m->lc, &m->lso, m->fls);
	soundSide(&m->rc, &m->rso, m->frs);
	if (o->chip == CV_UPD778) {
		// The cartridge's reverberating circuit: B9 or B10 pulled low (Push 1-4 closed on a strobe) charges
		// it, and it falls back through its 150k
		if (rowsLow(o) & 3) {
			m->rev = REV_FULL;
		} else {
			m->rev -= (m->rev + REV_FALL_778 - 1) / REV_FALL_778;
		}
	} else {
		m->rev -= (m->rev + REV_FALL - 1) / REV_FALL;
	}
	int32_t level = (m->lso + m->rso) * SOUND_SCALE;
	if (m->mode & MODE_REV) level = (int32_t) ((int64_t) level * m->rev / REV_FULL);
	int32_t const filtered = level - m->filterIn + (int32_t) ((int64_t) m->filterOut * FILTER_POLE / 4096);
	m->filterIn = level;
	m->filterOut = filtered;
	int32_t const s = filtered < -32768 ? -32768 : filtered > 32767 ? 32767 : filtered;
	if (o->soundFrames < CV_SOUND_MAX) {
		o->samples[2 * o->soundFrames] = o->samples[2 * o->soundFrames + 1] = (int16_t) s;
		o->soundFrames++;
	}
}

static void soundWrite(struct Cv* o, unsigned which, uint8_t v) {
	struct CvMachine* const m = &o->m;
	if (which == 0) {
		m->fls = v;
		if (v == 1) m->lso = true;
	} else {
		m->frs = v;
		if (v == 1) m->rso = true;
	}
	// A note started fills the REV pin, but on the uPD778, whose cartridge drives it (note 8)
	if (v != 1 && o->chip != CV_UPD778) m->rev = REV_FULL;
}

// --- The clock

// One on-chip clock after an instruction: HC on, the count pulses, the line drawn as the picture starts.
// True as a field ends.
static bool tick(struct Cv* o) {
	struct CvMachine* const m = &o->m;
	bool ended = false;
	if (++m->hc == CV_LINE_CLOCKS) m->hc = 0;
	if (m->hc == PULSE1_HC || m->hc == PULSE2_HC) {
		if (++m->halfLine == 2 * CV_HALF_LINES) m->halfLine = 0;
		ended = m->halfLine == 0 || m->halfLine == CV_HALF_LINES;
		if (m->halfLine == 48 || m->halfLine == CV_HALF_LINES + 48) m->shownMode = m->mode;
		soundPulse(o);
	}
	if (m->hc == PICTURE_HC) drawLine(o);
	// The gun port: with GPE set, the light the gun sees sets the latch and latches HC (note 7)
	if (m->gunAt && m->hc == m->gunAt) {
		if (m->gpe && !m->gpl) {
			m->gpl = true;
			m->hcl = m->hc;
		}
		m->gunAt = 0;
	}
	return ended;
}

// --- The instructions

static uint16_t nextPc(uint16_t pc) {
	unsigned const a = pc & 0x7F;
	return (uint16_t) ((pc & 0x780) | (((a << 1) | (~((a >> 5) ^ (a >> 6)) & 1)) & 0x7F));
}

static void push(struct CvMachine* m, uint16_t pc) {
	m->stack[2] = m->stack[1];
	m->stack[1] = m->stack[0];
	m->stack[0] = pc;
}

static uint16_t pop(struct CvMachine* m) {
	uint16_t const pc = m->stack[0];
	m->stack[0] = m->stack[1];
	m->stack[1] = m->stack[2];
	return pc;
}

static void setA11(struct CvMachine* m, unsigned n) {
	m->pc = (uint16_t) ((m->pc & 0x3FF) | (n & 1) << 10);
}

// AND, add (skip on carry), OR, subtract (skip on borrow), on mask's bits
static void alu(struct CvMachine* m, uint8_t* r, unsigned v, unsigned op, unsigned mask) {
	unsigned const a = *r & mask;
	v &= mask;
	switch (op) {
	case 0: *r = (uint8_t) (a & v); break;
	case 1: *r = (uint8_t) ((a + v) & mask); m->skip = a + v > mask; break;
	case 2: *r = (uint8_t) (a | v); break;
	default: *r = (uint8_t) ((a - v) & mask); m->skip = a < v; break;
	}
}

static void execute(struct Cv* o, unsigned op) {
	struct CvMachine* const m = &o->m;
	uint8_t* const mem = &m->ram[m->h][m->l];
	if (op >= 0xC00) {
		// JS: A11 to 0, the next address pushed
		push(m, m->pc);
		m->pc = (uint16_t) (op & 0x3FF);
	} else if (op >= 0x800) {
		m->pc = (uint16_t) ((m->pc & 0x400) | (op & 0x3FF));
	} else if (op >= 0x600) {
		m->a[op >> 7 & 3] = op & 0x7F;
	} else if (op >= 0x580) {
		m->l = op >> 5 & 3;
		m->h = op & 0x1F;
	} else if (op >= 0x500) {
		*mem = m->kie ? keyInputs(o) : m->sme ? m->hcl & 0x7F : (uint8_t) (op & 0x7F);
	} else if (op >= 0x480) {
		// H - K skips on a borrow; H + K never skips, as H crosses the 7-bit ALU with its top two bits 0
		// and so can't carry out of it (note 3)
		unsigned const k = op & 0x1F;
		if (op & 0x20) {
			o->unknown++;
		} else if (op & 0x40) {
			m->h = (m->h + k) & 0x1F;
		} else {
			m->skip = m->h < k;
			m->h = (m->h - k) & 0x1F;
		}
	} else if (op >= 0x400) {
		if (op <= 0x401) {
			setA11(m, op);
		} else if (op <= 0x403) {
			// JPM: to (A11 N, page 0, M[5:1], 1, N), L to 0
			m->pc = (uint16_t) ((op & 1) << 10 | (*mem & 0x1F) << 2 | 2 | (op & 1));
			m->l = 0;
		} else if ((op & 0xFC2) == 0x440) {
			m->disp = op >> 5 & 1;
			m->gpe = op >> 4 & 1;
			// The latch is held clear while the gun port is off
			if (!m->gpe) m->gpl = false;
			m->kie = op >> 3 & 1;
			m->sme = op >> 2 & 1;
			setA11(m, op);
		} else {
			o->unknown++;
		}
	} else if (op >= 0x300) {
		unsigned const n = op & 3, from = op & 0xC0;
		uint8_t* const src = from == 0 ? &m->a[0] : from == 0x40 ? &m->a[1] : mem;
		switch (op & 0xFC) {
		case 0x00: break;
		case 0x08: case 0x48: case 0x88:
			if (n < 2) {
				soundWrite(o, n, *src);
			} else {
				m->mode = *src;
			}
			break;
		case 0x10: m->a[0] = m->a[1]; break;
		case 0x40: m->a[1] = m->a[0]; break;
		// Not in the design note's table, but four games use them: A1 - A2 to A2 and A2 - A1 to A1, each
		// skipping on a borrow (MAME's reading; see note 2)
		case 0x1C: {
			uint8_t r = m->a[0];
			alu(m, &r, m->a[1], 3, 0x7F);
			m->a[1] = r;
			break;
		}
		case 0x4C: {
			uint8_t r = m->a[1];
			alu(m, &r, m->a[0], 3, 0x7F);
			m->a[0] = r;
			break;
		}
		case 0x18: case 0x58: case 0x98: *src >>= 1; break;
		case 0x80: *mem = m->a[0]; break;
		case 0x90: *mem = m->a[1]; break;
		case 0x84: case 0x94: {
			uint8_t* const a = &m->a[op >> 4 & 1];
			uint8_t const t = *mem;
			*mem = *a;
			*a = t;
			break;
		}
		case 0x8C: m->a[0] = *mem; break;
		case 0x9C: m->a[1] = *mem; break;
		case 0xC0: m->h = m->a[0] & 0x1F; break;
		case 0xD0: m->h = m->a[1] & 0x1F; break;
		case 0xCC: m->a[0] = m->h; break;
		case 0xDC: m->a[1] = m->h; break;
		default:
			if ((op & 0xE0) == 0x20) {
				alu(m, &m->a[0], m->a[op >> 4 & 1], op >> 2 & 3, 0x7F);
			} else if ((op & 0xE0) == 0x60) {
				alu(m, &m->a[1], m->a[op >> 4 & 1], op >> 2 & 3, 0x7F);
			} else if ((op & 0xE0) == 0xA0) {
				alu(m, mem, m->a[op >> 4 & 1], op >> 2 & 3, 0x7F);
			} else if ((op & 0xE0) == 0xE0) {
				// H and A's low 5 bits through the 7-bit ALU: a borrow skips, an add can't carry (note 3)
				uint8_t h = m->h;
				alu(m, &h, m->a[op >> 4 & 1] & 0x1F, op >> 2 & 3, 0x7F);
				m->h = h & 0x1F;
			} else {
				o->unknown++;
			}
			break;
		}
		m->l = (uint8_t) n;
	} else if (op >= 0x200) {
		// Skip if r1 AND A is 0, r1 is A, or r1 - A borrows (bit 5 inverts); r1 A1, A2, M or H (5 bits)
		unsigned const which = op >> 6 & 3, test = op >> 2 & 3;
		unsigned const a = which == 0 ? m->a[0] : which == 1 ? m->a[1] : which == 2 ? *mem : m->h;
		unsigned const b = m->a[op >> 4 & 1] & (which == 3 ? 0x1F : 0x7F);
		if (test == 1) {
			o->unknown++;
		} else {
			// A sprite's M0 is equal to A without its PRIO bit (bit 1), so a sprite with PRIO set still
			// matches the even band count the games compare it with; inferred from the games (note 4)
			unsigned const same = which == 2 && m->l == 0 && m->h < SPRITES ? 0x7E : 0x7F;
			bool const c = test == 0 ? (a & b) == 0 : test == 2 ? (a & same) == (b & same) : a < b;
			m->skip = c != ((op >> 5 & 1) != 0);
		}
		m->l = op & 3;
	} else if (op >= 0x100) {
		unsigned const k = op & 0x1F, v = *mem;
		if (op & 0x80) {
			m->skip = v < k;
			*mem = (uint8_t) ((v - k) & 0x7F);
		} else {
			m->skip = v + k > 0x7F;
			*mem = (uint8_t) ((v + k) & 0x7F);
		}
		m->l = op >> 5 & 3;
	} else if (op >= 0x080) {
		m->skip = *mem < (op & 0x7F);
	} else if ((op & 0xF3) == 0x30 || (op & 0xF3) == 0x70) {
		m->skip = paddleInput(o, op >> 2 & 3) == !(op & 0x40);
	} else {
		switch (op) {
		case 0x000: break;
		// GPL: the gun port latch (note 7)
		case 0x004: m->skip = m->gpl; break;
		case 0x008: {
			uint8_t* const line = m->lines[!shownBuffer(m)];
			memmove(line + 1, line, CV_LINE_SPRITES - 1);
			line[0] = m->h;
			break;
		}
		case 0x018: {
			uint8_t const h = m->h, l = m->l;
			m->h = m->x4 & 0x1F;
			m->x4 = h;
			m->x3 = m->x1 = m->a1 = 0;
			m->l = m->l2;
			m->l2 = l;
			break;
		}
		case 0x020: m->pc = pop(m); break;
		case 0x028: case 0x029: m->stb = (uint8_t) ((m->stb << 1 | (op & 1)) & 0xF); break;
		case 0x049: m->skip = m->hc < PICTURE_HC && (vcOf(m->halfLine) >> 1 & 3) == 0; break;
		case 0x04A:
			m->skip = vblankAt(m->halfLine);
			for (unsigned h = 0; h < SPRITES; h++) m->ram[h][3] &= 0x7E;
			break;
		// GP&SW/: low while the gun's trigger is pulled, else high (note 7)
		case 0x04C: m->skip = !(o->gun && o->gunTrigger); break;
		case 0x054: for (unsigned i = 0; i < 4; i++) m->ram[m->h][i] = m->a[i]; break;
		case 0x058: for (unsigned i = 0; i < 4; i++) m->a[i] = m->ram[m->h][i]; break;
		case 0x05C:
			for (unsigned i = 0; i < 4; i++) {
				uint8_t const t = m->ram[m->h][i];
				m->ram[m->h][i] = m->a[i];
				m->a[i] = t;
			}
			break;
		case 0x060: m->pc = pop(m); m->skip = true; break;
		default: o->unknown++; break;
		}
	}
}

void cvRunFrame(struct Cv* o) {
	struct CvMachine* const m = &o->m;
	o->soundFrames = 0;
	for (;;) {
		uint16_t const pc = m->pc;
		unsigned const op = pc < 0x780 ? o->program[pc] : 0;
		m->pc = nextPc(pc);
		if (m->skip) {
			m->skip = false;
		} else {
			execute(o, op);
		}
		if (tick(o)) break;
	}
	m->frame++;
}

// --- Loading, power and states

bool cvLoad(struct Cv* o, const uint8_t* set, size_t size) {
	if (!set || size != CV_SET_BYTES) return false;
	for (unsigned i = 0; i < 0x780; i++) {
		o->program[i] = (uint16_t) ((set[2 * i] << 8 | set[2 * i + 1]) & 0xFFF);
	}
	// The patterns: a stream of bits, highest first, of 7 rows of 11 bits (8 dots under 3 0s) each
	const uint8_t* const bits = set + CV_PROGRAM_BYTES;
	for (unsigned p = 0; p < 128; p++) {
		for (unsigned r = 0; r < 7; r++) {
			unsigned const at = (p * 7 + r) * 11 + 3;
			unsigned v = 0;
			for (unsigned b = 0; b < 8; b++) {
				v = v << 1 | (bits[(at + b) >> 3] >> (7 - ((at + b) & 7)) & 1);
			}
			o->patterns[p][r] = (uint8_t) v;
		}
	}
	const struct Cart* cart = cartOf(set, size);
	if (!cart) cart = &usual;
	o->chip = cart->chip;
	memcpy(o->strobe, cart->strobe, sizeof o->strobe);
	memcpy(o->key, cart->key, sizeof o->key);
	memcpy(o->paddle, cart->paddle, sizeof o->paddle);
	return true;
}

void cvPower(struct Cv* o) {
	memset(&o->m, 0, sizeof o->m);
	// The chip's RAM, 7 bits a word
	if (o->randomRam) ramFillBytes(&o->m.ram[0][0], sizeof o->m.ram, 0x7F, RAMFILL_CPU);
	o->buttons = 0;
	o->slide = 3;
	memset(o->knobs, 0x80, sizeof o->knobs);
	o->gunTrigger = false;
	o->gunX = o->gunY = -1;
	o->unknown = 0;
	memset(o->picture, 0, sizeof o->picture);
	o->soundFrames = 0;
	cvReset(o);
}

// AC/: the program counter, stack and flags cleared, the counters with them; the RAM is kept. While it's
// held the chip runs a JS to 000 that it forces onto the program ROM's outputs, so the word at 000 is
// that clock's and never runs; the program starts at 001 (note 1)
void cvReset(struct Cv* o) {
	struct CvMachine* const m = &o->m;
	m->pc = 0;
	memset(m->stack, 0, sizeof m->stack);
	m->disp = m->gpe = m->kie = m->sme = m->gpl = false;
	m->skip = true;
	m->hc = 0;
	m->halfLine = 0;
	m->lc = m->rc = 0;
	m->fls = m->frs = 1;
	m->lso = m->rso = true;
	m->stb = 0xF;
	m->gunAt = 0;
}

size_t cvStateSize(void) {
	return sizeof stateMagic + sizeof(struct CvMachine);
}

void cvSaveState(const struct Cv* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool cvLoadState(struct Cv* o, const uint8_t* in, size_t size) {
	if (size < cvStateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct CvMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	// Keep a crafted state's values in range
	bool* const flags[] = { &m->disp, &m->gpe, &m->kie, &m->sme, &m->skip, &m->gpl, &m->lso, &m->rso };
	for (size_t i = 0; i < sizeof flags / sizeof *flags; i++) {
		unsigned char b;
		memcpy(&b, flags[i], 1);
		*flags[i] = b != 0;
	}
	for (unsigned h = 0; h < 32; h++) {
		for (unsigned l = 0; l < 4; l++) m->ram[h][l] &= 0x7F;
	}
	for (unsigned b = 0; b < 2; b++) {
		for (unsigned i = 0; i < CV_LINE_SPRITES; i++) m->lines[b][i] &= 0x1F;
	}
	m->pc &= 0x7FF;
	for (unsigned i = 0; i < 3; i++) m->stack[i] &= 0x7FF;
	if (m->halfLine >= 2 * CV_HALF_LINES) m->halfLine = 0;
	if (m->hc >= CV_LINE_CLOCKS) m->hc = 0;
	for (unsigned i = 0; i < 4; i++) m->a[i] &= 0x7F;
	m->h &= 0x1F;
	m->l &= 3;
	m->l2 &= 3;
	m->x4 &= 0x7F;
	m->x3 &= 0x7F;
	m->x1 &= 1;
	m->a1 &= 1;
	m->mode &= 0x7F;
	m->shownMode &= 0x7F;
	m->fls &= 0x7F;
	m->frs &= 0x7F;
	m->stb &= 0xF;
	m->hcl &= 0x7F;
	if (m->gunAt >= CV_LINE_CLOCKS || m->gunAt < PICTURE_HC) m->gunAt = 0;
	m->lc &= 0x7F;
	m->rc &= 0x7F;
	if (m->rev < 0 || m->rev > REV_FULL) m->rev = 0;
	if (m->filterIn < 0 || m->filterIn > 2 * SOUND_SCALE) m->filterIn = 0;
	if (m->filterOut < -4 * SOUND_SCALE || m->filterOut > 4 * SOUND_SCALE) m->filterOut = 0;
	memset(m->zero, 0, sizeof m->zero);
	return true;
}

// Notes on what follows the designer's notes, what's inferred from the games, and what's taken from
// MAME:
// 1. Reset: the design note has AC/ clear the program counter, the stack and the flags while it's
//    held, forcing a JS to 000 onto the program ROM's outputs; so the word at 000 is never run, and the
//    program starts at 001 once AC/ goes high. The RAM keeps its contents through it.
// 2. A1 - A2 to A2 and A2 - A1 to A1 (0x31C and 0x34C) aren't in the design note's table, but four of
//    the eleven games run them. They're taken as MAME reads them: a subtraction that skips on a
//    borrow, like the table's other subtractions.
// 3. The table gives H + K and H + A as skipping on a carry. H is 5 bits and goes through the 7-bit ALU
//    with its top two bits 0, so the sum can't carry out of the ALU and the add never skips; only a
//    subtraction's borrow does. Skipping on a carry out of 5 bits instead broke two games' screens,
//    which now match the pictures in their manuals.
// 4. Comparing a sprite's first word (M0: its Y and PRIO) with A for equality ignores the PRIO bit.
//    The design note doesn't say so; it's inferred from the games, which compare that word with an
//    even band count and would otherwise never show a sprite with PRIO set.
// 5. Each cartridge wires the console's strobes, keys and knobs to its chip's pins in its own way. The
//    designer's drawings table the cartridge port's connections for eight of the cartridges; the
//    carts[] table follows them.
// 6. The three cartridges his table leaves out: the second bat-and-ball game reads PD1 as the first
//    does, so it's wired the same; the other two read the controls as most cartridges do, so they get
//    that wiring.
// 7. The light gun. The console has a gun connector (Gun SW, GP and ground; the designer's "Anatomy of
//    Cassette Vision"), wired to the cartridge port's B7 (GP/) and B8 (GP&SW/), and his own "777 to YUV"
//    system has a light gun on the two pins: a phototransistor on GP/ and the trigger's switch on
//    GP&SW/. Of the eleven cartridges only the twelve-sports one wires them to its chip, and its program
//    sets GPE (the 440 instruction) and tests GPL and GP&SW/. The design note gives only the
//    instructions, so what follows is the most hardware-like reading of them: GP&SW/ reads low while the
//    trigger is pulled; with GPE set, the first light the phototransistor sees (a dot at least a quarter
//    bright, as the beam draws the dot the gun points at) sets the latch and latches HC into HCL (which
//    SME's instruction stores); with GPE clear the latch is held clear. The gun is the frontend's light
//    gun or pointer (the Light Gun option), its trigger the trigger or a press.
// 8. The three chips. The designer's notes don't set the uPD774 and uPD778 apart from the uPD777: his
//    "777 to YUV" system takes all three in one socket and runs them on his one model of the 777, and
//    the cartridges' programs use the same instructions, pattern ROM and pins. What does differ is the
//    uPD778's cartridge: his drawings of it (board 97920) and of his system's "Reverberating Circuit
//    (778)" put a two-transistor circuit on the REV pin, charged through diodes from key rows B9 and B10
//    (the push buttons' rows, so a push button closed on a strobe charges it) and falling through 150k
//    on 10 uF (1.5 s), where every uPD777 cartridge has only a 1 uF capacitor on REV. So on the uPD778
//    the REV level is the circuit's, and a note starting doesn't fill it, as it does on the uPD777: the
//    chip's own charging of REV is taken to be what the circuit stands in for (inferred; no NEC document
//    on any of the three chips has been found). His drawing also switches the 778's PD1 to the lower
//    right knob, as the cartridge table has it.
// 9. The uPD774 (one cartridge) runs as a uPD777: nothing found tells it apart.
