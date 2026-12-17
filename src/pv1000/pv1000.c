/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "pv1000.h"
#include "ramfill.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The machine running, for the Z80's bus
static struct Pv* pv;

// The cartridges MAME's list has (CRC-32s; the No-Intro set's are the same dumps)
static const uint32_t knownRoms[] = {
	0x0D2F829C, 0x1478DB1A, 0x208817D1, 0x23547111, 0x2A0D4AD9, 0x43A13E99, 0x48C78955, 0x59A507C5,
	0x5E36A9DC, 0x629BA7E5, 0x6E6F9694, 0x6F72E9FF, 0x84986255, 0x8ABDB1F5, 0x8CFE7310, 0x8E3222FE,
	0x8E7FB358, 0x9D3DDB26, 0x9EE981AB, 0xA0B606D8, 0xA3AEF98D, 0xA7AEA98B, 0xA94F02FA, 0xA9C8B257,
	0xADFDAF22, 0xBD6EDC48, 0xC5FBD695, 0xC82628CC, 0xCDFFC2CD, 0xE393D6DB, 0xF616BEFC, 0xF9F52261,
};
static const char stateMagic[8] = { 'A', 'R', 'Q', 'P', 'V', '1', 'K', '1' };

// The gate array's ports, $F8-$FF (fully decoded; $00-$F7 aren't there)
enum { PORT_SQUARE = 0xF8, PORT_SOUND = 0xFB, PORT_IRQ = 0xFC, PORT_PAD = 0xFD, PORT_MAP = 0xFE, PORT_DISPLAY = 0xFF };
// $FF's bits: the pattern base (A15-A13), the tile codes $E0-$FF from there too (rather than pattern RAM),
// the display off (the border colour everywhere and no fetches), the border colour
enum { DISPLAY_BASE = 0xE0, DISPLAY_NO_RAM = 0x10, DISPLAY_OFF = 0x08, DISPLAY_BORDER = 0x07 };
// $FB's bits: XOR (ring modulation), and sound on
enum { SOUND_XOR = 0x01, SOUND_ON = 0x02 };
enum { IRQ_PRERENDER = 0x01, IRQ_MATRIX = 0x02 };
// On each of the 192 active lines the gate array holds BUSREQ from pixel 20 to 267 while it fetches the
// line's tiles; the 16 matrix scan interrupts come at pixel 276 of lines 195, 199 ... 255, and the
// prerender interrupt with the last (pixel 0 is the start of horizontal sync, line 0 the first active)
enum { BUSREQ_FROM = 20 * PV_PIXEL, BUSREQ_TO = 268 * PV_PIXEL, IRQ_PIXEL = 276 * PV_PIXEL };
enum { ACTIVE_LINES = 192, IRQ_FIRST = 195, IRQ_LAST = 255 };
// The squares' relative levels (the second about 3 dB louder than the first, the third 6 dB), and each
// output's first-order high-pass filter on the board (68K, 47K and 33K with 47 nF), as the factor of a
// filter run once a count, in 1/65536
static const int32_t squareLevel[3] = { 0x1400, 0x1C48, 0x2800 };
#define PV_DT (PV_SOUND_TICK / PV_CRYSTAL)
#define PV_POLE(r) ((int32_t) (65536.0 * ((r) * 47e-9) / ((r) * 47e-9 + PV_DT) + 0.5))
static const int32_t filterPole[3] = { PV_POLE(68e3), PV_POLE(47e3), PV_POLE(33e3) };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

double pvFps(void) {
	return PV_CRYSTAL / PV_FRAME;
}

double pvSoundHz(void) {
	return PV_CRYSTAL / PV_SOUND_TICK;
}

bool pvKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

// --- The sound

// Counts until clock: each count, every square with a period counts up to 63 - P and changes its output as
// the count returns to 0; then the outputs (or their XORs) are muted or not, filtered and mixed
static void runSound(struct Pv* o, int32_t clock) {
	struct PvMachine* const m = &o->m;
	while (m->soundAt <= clock) {
		for (int i = 0; i < 3; i++) {
			unsigned const length = 63u - m->period[i];
			if (length && ++m->count[i] >= length) {
				m->count[i] = 0;
				m->level[i] ^= 1;
			}
		}
		int32_t mix = 0;
		for (int i = 0; i < 3; i++) {
			unsigned out = 0;
			if (m->sound & SOUND_ON) {
				out = m->level[i];
				if ((m->sound & SOUND_XOR) && i < 2) out ^= m->level[i + 1];
			}
			int32_t const in = out ? squareLevel[i] : 0;
			m->filterOut[i] = (int32_t) (((int64_t) filterPole[i] * (m->filterOut[i] + in - m->filterIn[i])) >> 16);
			m->filterIn[i] = in;
			mix += m->filterOut[i];
		}
		if (o->soundFrames < PV_SOUND_MAX) {
			int16_t const s = (int16_t) (mix > INT16_MAX ? INT16_MAX : mix < INT16_MIN ? INT16_MIN : mix);
			o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = s;
			o->soundFrames++;
		}
		m->soundAt += PV_SOUND_TICK;
	}
}

// --- The bus

// The cartridge at $0000-$7FFF (mirrored), the RAM at $8000-$BFFF (eight times), and nothing (all ones,
// as the ports that aren't driven read) at $C000-$FFFF
static inline uint8_t busRead(const struct Pv* o, uint16_t a) {
	if (a < 0x8000) return o->rom[a];
	if (a < 0xC000) return o->m.ram[a & 0x7FF];
	return 0xFF;
}

static inline void busWrite(struct Pv* o, uint16_t a, uint8_t v) {
	if (a >= 0x8000 && a < 0xC000) o->m.ram[a & 0x7FF] = v;
}

// The controllers' matrix: the rows selected ($FD's bits 0-3: select and start, down and right, left and
// up, the two attack buttons) and each controller's pair of columns (bits 0-1 the first's, 2-3 the
// second's)
static uint8_t readPads(const struct Pv* o) {
	uint8_t v = 0;
	for (int p = 0; p < 2; p++) {
		uint8_t const b = o->pad[p];
		unsigned columns = 0;
		if (o->m.rows & 1) columns |= (b & PV_SELECT ? 1u : 0) | (b & PV_START ? 2u : 0);
		if (o->m.rows & 2) columns |= (b & PV_DOWN ? 1u : 0) | (b & PV_RIGHT ? 2u : 0);
		if (o->m.rows & 4) columns |= (b & PV_LEFT ? 1u : 0) | (b & PV_UP ? 2u : 0);
		if (o->m.rows & 8) columns |= (b & PV_ATTACK1 ? 1u : 0) | (b & PV_ATTACK2 ? 2u : 0);
		v = (uint8_t) (v | columns << (p * 2));
	}
	return v;
}

static uint8_t portRead(struct Pv* o, uint8_t port) {
	struct PvMachine* const m = &o->m;
	switch (port) {
	case PORT_IRQ: // Bit 7 pulled up, the second controller's columns, the interrupts asked for
		return (uint8_t) (0x80 | (readPads(o) & 0x0C) | m->status);
	case PORT_PAD: // Reading the columns acknowledges the matrix scan interrupt
		m->status &= (uint8_t) ~IRQ_MATRIX;
		return (uint8_t) (0x80 | readPads(o));
	default:
		return 0xFF;
	}
}

static void portWrite(struct Pv* o, uint8_t port, uint8_t v) {
	struct PvMachine* const m = &o->m;
	switch (port) {
	case PORT_SQUARE: case PORT_SQUARE + 1: case PORT_SQUARE + 2: {
		int const i = port - PORT_SQUARE;
		runSound(o, m->clock);
		uint8_t const p = v & 0x3F;
		// A square stopped (P 63) has its count go to 0, and its output changes once more
		if (p == 63 && m->period[i] != 63) m->level[i] ^= 1;
		if (p == 63) m->count[i] = 0;
		m->period[i] = p;
		break;
	}
	case PORT_SOUND:
		runSound(o, m->clock);
		m->sound = v & (SOUND_XOR | SOUND_ON);
		break;
	case PORT_IRQ: // An interrupt disabled is acknowledged
		m->enable = v & (IRQ_PRERENDER | IRQ_MATRIX);
		m->status &= m->enable;
		break;
	case PORT_PAD: // Writing the rows acknowledges the prerender interrupt
		m->rows = v;
		m->status &= (uint8_t) ~IRQ_PRERENDER;
		break;
	case PORT_MAP:
		m->map = v;
		break;
	case PORT_DISPLAY: {
		// The display turned on during an active line's fetches: BUSREQ from now to their end (turned on
		// before they start, the line's own fetches hold the Z80 from their start)
		bool const on = (m->display & DISPLAY_OFF) && !(v & DISPLAY_OFF);
		m->display = v;
		int32_t const line = m->clock / PV_LINE, at = m->clock % PV_LINE;
		if (on && line < ACTIVE_LINES && at >= BUSREQ_FROM && at < BUSREQ_TO) m->clock = line * PV_LINE + BUSREQ_TO;
		break;
	}
	default:
		break;
	}
}

#define z80 (pv->m.cpu)
#define Z80_STEP(n) (pv->m.clock += (int32_t) (n) * PV_CPU)
#define Z80_READ(address) busRead(pv, (uint16_t) (address))
#define Z80_FETCH(address) busRead(pv, (uint16_t) (address))
#define Z80_WRITE(address, data) busWrite(pv, (uint16_t) (address), (uint8_t) (data))
#define Z80_IN(address) portRead(pv, (uint8_t) (address))
#define Z80_OUT(address, data) portWrite(pv, (uint8_t) (address), (uint8_t) (data))
#include "z80.inc"
#undef z80

// --- The picture

// Line y (0-191) of the tile area: tile codes from the tile map ($FE's bits 7-2 its address's A15-A10;
// columns 2-29 of its 32), each code's three bytes for the line (red, green, blue: eight pixels each,
// bit 7 leftmost) from 32 bytes at the pattern base plus 32 times the code ($FF's bits 7-5 the base's
// A15-A13), or, for codes $E0-$FF unless $FF's bit 4 says otherwise, from pattern RAM ($FE's bits 7-4 its
// A15-A12, A11-A10 ones). The planes are bytes 8, 16 and 24 on.
static void drawLine(struct Pv* o, int y) {
	struct PvMachine* const m = &o->m;
	uint8_t* const out = o->picture + (PV_BORDER + y) * PV_WIDTH;
	uint16_t const map = (uint16_t) ((m->map & 0xFC) << 8 | (y >> 3) * 32);
	uint16_t const base = (uint16_t) ((m->display & DISPLAY_BASE) << 8);
	uint16_t const ramBase = (uint16_t) ((m->map & 0xF0) << 8 | 0x0C00);
	int const fine = y & 7;
	for (int column = 2; column < 30; column++) {
		uint8_t const code = busRead(o, (uint16_t) (map + column));
		uint16_t const pattern = (code >= 0xE0 && !(m->display & DISPLAY_NO_RAM))
			? (uint16_t) (ramBase | (code & 0x1F) * 32) : (uint16_t) (base + code * 32);
		uint8_t const r = busRead(o, (uint16_t) (pattern + 8 + fine));
		uint8_t const g = busRead(o, (uint16_t) (pattern + 16 + fine));
		uint8_t const b = busRead(o, (uint16_t) (pattern + 24 + fine));
		uint8_t* const p = out + (column - 2) * 8;
		for (int x = 0; x < 8; x++) {
			int const bit = 7 - x;
			p[x] = (uint8_t) ((r >> bit & 1) | (g >> bit & 1) << 1 | (b >> bit & 1) << 2);
		}
	}
}

static void drawBorder(struct Pv* o, int row) {
	memset(o->picture + row * PV_WIDTH, o->m.display & DISPLAY_BORDER, PV_WIDTH);
}

// --- Running

// The Z80 up to clock, taking the interrupt whenever one's asked for and enabled
static void run(struct Pv* o, int32_t clock) {
	struct PvMachine* const m = &o->m;
	pv = o;
	while (m->clock < clock) {
		if (m->status) {
			z80Irq(0xFF);
		}
		z80Instruction();
	}
}

void pvRunFrame(struct Pv* o) {
	struct PvMachine* const m = &o->m;
	o->soundFrames = 0;
	for (int line = 0; line < PV_LINES; line++) {
		int32_t const start = line * PV_LINE;
		run(o, start + BUSREQ_FROM);
		if (line < ACTIVE_LINES && !(m->display & DISPLAY_OFF)) {
			// The fetches: the Z80 stops at its next instruction's end until they're over
			drawLine(o, line);
			if (m->clock < start + BUSREQ_TO) m->clock = start + BUSREQ_TO;
		} else if (line < ACTIVE_LINES) {
			drawBorder(o, PV_BORDER + line);
		} else if (line < ACTIVE_LINES + PV_BORDER) {
			drawBorder(o, PV_BORDER + line);
		} else if (line >= PV_LINES - PV_BORDER) {
			drawBorder(o, line - (PV_LINES - PV_BORDER));
		}
		run(o, start + IRQ_PIXEL);
		if (line >= IRQ_FIRST && line <= IRQ_LAST && !((line - IRQ_FIRST) & 3)) {
			m->status |= m->enable & IRQ_MATRIX;
			if (line == IRQ_LAST) m->status |= m->enable & IRQ_PRERENDER;
		}
		run(o, start + PV_LINE);
	}
	runSound(o, PV_FRAME - 1);
	m->clock -= PV_FRAME;
	m->soundAt -= PV_FRAME;
	m->frame++;
}

// --- Loading, power and states

bool pvLoad(struct Pv* o, const uint8_t* rom, size_t size) {
	if (!size || size > 0x8000) return false;
	pvUnload(o);
	o->rom = malloc(0x8000);
	if (!o->rom) return false;
	// Mirrored through the cartridge's half of the address space, as its unused address lines leave it
	for (size_t i = 0; i < 0x8000; i++) {
		o->rom[i] = rom[i % size];
	}
	o->romSize = (uint32_t) size;
	return true;
}

void pvUnload(struct Pv* o) {
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
}

void pvReset(struct Pv* o) {
	struct PvMachine* const m = &o->m;
	pv = o;
	z80Reset();
	m->enable = m->status = 0;
	m->rows = 0;
}

void pvPower(struct Pv* o) {
	struct PvMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	if (o->randomRam) ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_MAIN);
	pv = o;
	z80Power(MOSFET_NMOS);
	(void) z80Nmi;
	m->map = 0xB8;
	m->period[0] = m->period[1] = m->period[2] = 63;
	m->soundAt = PV_SOUND_TICK;
	pvReset(o);
}

size_t pvStateSize(void) {
	return sizeof stateMagic + sizeof(struct PvMachine);
}

void pvSaveState(const struct Pv* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool pvLoadState(struct Pv* o, const uint8_t* in, size_t size) {
	if (size < pvStateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct PvMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	pv = o;
	z80Loaded();
	// Keep a crafted state's counts in range
	if (m->clock < 0 || m->clock >= PV_FRAME) m->clock = 0;
	if (m->soundAt < 0 || m->soundAt > PV_FRAME + PV_SOUND_TICK) m->soundAt = PV_SOUND_TICK;
	m->enable &= IRQ_PRERENDER | IRQ_MATRIX;
	m->status &= m->enable;
	m->sound &= SOUND_XOR | SOUND_ON;
	for (int i = 0; i < 3; i++) {
		m->period[i] &= 0x3F;
		if (m->count[i] > 62) m->count[i] = 0;
		m->level[i] &= 1;
		int32_t const limit = squareLevel[i] * 2;
		if (m->filterIn[i] != 0 && m->filterIn[i] != squareLevel[i]) m->filterIn[i] = 0;
		if (m->filterOut[i] > limit || m->filterOut[i] < -limit) m->filterOut[i] = 0;
	}
	return true;
}
