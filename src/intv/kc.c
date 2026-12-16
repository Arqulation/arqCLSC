/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "kc.h"

#include <stdlib.h>
#include <string.h>

// The Keyboard Component: Mattel's computer the Intellivision sits in, made in small numbers in 1980 and
// 1981 and never sold. A 6502 at the CP1610's clock, phase-locked to it, shares 16K words of 10-bit RAM
// with it (the CP1610's $8000-$BFFF), each reaching it in its own half of the clock so neither waits;
// the CP1610 runs a program and the 6502 serves it, scanning the keyboard, driving the tape drive and
// the printer port and keeping the text a TMS9927 CRT controller lays over the STIC's picture, 40
// characters by 24 in white. The CP1610 also finds the Keyboard Component's own ROM at $7000; a
// cartridge plugged into its slot answers everywhere else as in the console's. A second slot, at the
// back, takes a cartridge for the 6502 (its BASIC's) at $E000.
//
// The 6502's map: the shared RAM's low bytes at $0000-$3FFF (word n at n) and its top two bits at
// $4200-$7FFF (bits 0 and 1 there, the other bits 0; the words below $0200 are the zero page and the
// stack, whose top bits it can't reach); the I/O at $4000-$40BF, each location's bit 7; the CRT
// controller at $40C0-$40CF; the printer port at $B7F8-$B7FF; the text at $B800-$BFFF, a row each 64
// bytes; its ROM at $C000-$DFFF and the cartridge at $E000-$FFFF. Nothing else answers: those read as
// all ones. Where it comes from, and what was chosen where nothing says, is in the notes at the end.

// --- The 6502's I/O ---

// The tape drive's signals, bit 7 of $4000 to $4005: no cassette is ever in it here, so no data, no
// leader seen, the drive ready, not playing, no signal
static uint8_t tapeRead(unsigned r) {
	static const uint8_t lines[6] = { 0, 0x80, 0, 0x80, 0, 0x80 };
	return lines[r];
}

static void kcIrq(struct IntvKc* k) {
	k->s.cpu.irq = (uint8_t) ((k->s.clockWaiting ? 1 : 0) | (k->s.tapeWaiting && k->s.tapeEnabled ? 2 : 0));
}

static uint8_t ioRead(struct Intv* v, unsigned r) {
	struct IntvKc* const k = v->kc;
	if (r < 6) {
		return tapeRead(r);
	}
	switch (r) {
	case 0x06:
		return k->s.clockWaiting ? 0 : 0x80;
	case 0x07:
		return k->s.tapeWaiting ? 0 : 0x80;
	case 0x60:
		// The keys held in the column picked, as 0s
		return k->s.column < INTV_KC_LINES ? (uint8_t) ~v->kcKeys[k->s.column] : 0xFF;
	case 0x80:
		k->s.tapeWaiting = 0;
		kcIrq(k);
		return 0;
	case 0xA0:
		k->s.clockWaiting = 0;
		kcIrq(k);
		return 0;
	}
	return 0;
}

static void ioWrite(struct Intv* v, unsigned r, uint8_t value) {
	struct IntvKc* const k = v->kc;
	uint8_t const bit = value & 1;
	switch (r) {
	case 0x20: case 0x21: case 0x22:
		// The motor's on, forward and fast bits
		k->s.motor = (uint8_t) ((k->s.motor & ~(4u >> (r - 0x20))) | (unsigned) bit << (2 - (r - 0x20)));
		break;
	case 0x23: k->s.record = bit; break;
	case 0x24: k->s.muteB = bit; break;
	case 0x25: k->s.muteA = bit; break;
	case 0x26: k->s.mode = bit; break;
	case 0x27: k->s.erase = bit; break;
	case 0x40: k->s.writeData = bit; break;
	case 0x41:
		k->s.tapeEnabled = bit;
		kcIrq(k);
		break;
	case 0x42: k->s.externalMasked = bit; break;
	case 0x43: k->s.textOn = bit; break;
	case 0x44: case 0x45: case 0x46: case 0x47:
		k->s.column = (uint8_t) ((k->s.column & ~(1u << (r - 0x44))) | (unsigned) bit << (r - 0x44));
		break;
	case 0x80:
		k->s.tapeWaiting = 0;
		kcIrq(k);
		break;
	case 0xA0:
		k->s.clockWaiting = 0;
		kcIrq(k);
		break;
	}
}

// --- The CRT controller (TMS9927, or SMC's CRT5027) ---
//
// Registers 0 to 6 the screen's format, 7 and 8 the cursor (read back at 8 and 9, loaded at 12 and 13);
// the rest commands, carried out by a read or a write: 7 and 15 load the registers from a PROM (none is
// wired to it here: see the notes), 10 stops the timing chain, 11 scrolls a row up, 14 starts it again.

static unsigned crtcRows(const struct IntvKc* k) {
	return (k->s.crtc[3] & 0x3Fu) + 1;
}

static void crtcCommand(struct IntvKc* k, unsigned r) {
	switch (r) {
	case 0x7: case 0xA:
		k->s.crtcStopped = 1;
		break;
	case 0xB:
		k->s.top = (uint8_t) ((k->s.top + 1u) % crtcRows(k));
		break;
	case 0xE:
		k->s.crtcStopped = 0;
		break;
	}
}

static uint8_t crtcRead(struct IntvKc* k, unsigned r) {
	if (r == 8 || r == 9) {
		return k->s.crtc[r - 1];
	}
	crtcCommand(k, r);
	return 0xFF;
}

static void crtcWrite(struct IntvKc* k, unsigned r, uint8_t value) {
	if (r < 7) {
		k->s.crtc[r] = value;
		if (r == 6 || r == 3) {
			// The last row shown, which puts the next at the top
			k->s.top = (uint8_t) (((k->s.crtc[6] & 0x3Fu) + 1) % crtcRows(k));
		}
	} else if (r == 0xC || r == 0xD) {
		k->s.crtc[r - 5] = value;
	} else {
		crtcCommand(k, r);
	}
}

// --- The printer port ---

static uint8_t printerRead(struct IntvKc* k, unsigned r) {
	if (r != 6) {
		return 0xFF;
	}
	// Bit 7 the printer ready (when reported), bit 4 out of paper (never)
	uint8_t const value = k->s.printerReportsReady && k->s.printerReady ? 0x80 : 0;
	k->s.printerReady = 1;
	return value;
}

static void printerWrite(struct Intv* v, unsigned r, uint8_t value) {
	struct IntvKc* const k = v->kc;
	if (r == 6) {
		k->s.printerReportsReady = (value & 0x20) != 0;
	} else if (r == 7) {
		intvPrintByte(v, value);
		k->s.printerReady = 0;
	}
}

// --- The 6502's bus ---

// A word of the shared RAM changed: the CP1610 reads it straight from the cartridge's map
static inline void ramSet(struct Intv* v, unsigned n, uint16_t word) {
	v->kc->s.ram[n] = word;
	v->rom[0x8000 + n] = word;
}

void kcRamWrite(struct Intv* v, uint16_t a, uint16_t value) {
	ramSet(v, a - 0x8000u, value & 0x3FF);
}

static uint8_t kcRead(struct Intv* v, uint16_t a) {
	struct IntvKc* const k = v->kc;
	k->s.cycle++;
	if (a < 0x4000) {
		return (uint8_t) k->s.ram[a];
	}
	if (a < 0x8000) {
		if (a >= 0x4200) {
			return (uint8_t) (k->s.ram[a - 0x4000] >> 8);
		}
		if (a < 0x40C0) {
			return ioRead(v, a & 0xFF);
		}
		return a < 0x40D0 ? crtcRead(k, a & 15) : 0xFF;
	}
	if (a >= 0xC000) {
		return a >= 0xE000 && k->cartIn ? k->cart[a - 0xE000] : k->rom[a & 0x1FFF];
	}
	if (a >= 0xB800) {
		return k->s.text[a - 0xB800];
	}
	return a >= 0xB7F8 ? printerRead(k, a & 7) : 0xFF;
}

static void kcWrite(struct Intv* v, uint16_t a, uint8_t value) {
	struct IntvKc* const k = v->kc;
	k->s.cycle++;
	if (a < 0x4000) {
		ramSet(v, a, (uint16_t) ((k->s.ram[a] & 0x300) | value));
	} else if (a < 0x8000) {
		if (a >= 0x4200) {
			ramSet(v, a - 0x4000u, (uint16_t) ((k->s.ram[a - 0x4000] & 0xFF) | (value & 3) << 8));
		} else if (a < 0x40C0) {
			ioWrite(v, a & 0xFF, value);
		} else if (a < 0x40D0) {
			crtcWrite(k, a & 15, value);
		}
	} else if (a >= 0xB800 && a < 0xC000) {
		k->s.text[a - 0xB800] = value;
	} else if (a >= 0xB7F8 && a < 0xB800) {
		printerWrite(v, a & 7, value);
	}
}

#define M6502_NAME(x) kcCpu##x
#define M6502_BUS struct Intv
#define M6502_RD(m, a) kcRead(m, a)
#define M6502_WR(m, a, v) kcWrite(m, a, v)
#define M6502_CMOS 0
#include "m6502.inc"

// --- Running ---

__attribute__((noinline)) void kcRun(struct Intv* v, int32_t until) {
	struct IntvKc* const k = v->kc;
	while (k->s.cycle < until) {
		kcCpuStep(v, &k->s.cpu);
	}
}

// The STIC's SR1 at VBLANK sets the clock's interrupt, held until the 6502 clears it
__attribute__((noinline)) void kcVblank(struct Intv* v) {
	v->kc->s.clockWaiting = 1;
	kcIrq(v->kc);
}

// The picture twice as wide, and the text over it: each character 8 pixels of the 320 across the STIC's
// display, and 8 lines of its 192 down, lit pixels white. The cursor is a solid block where the CRT
// controller's cursor signal falls: as many characters left of the one it names as the skew delays the
// blanking more than the cursor.
static void kcDraw(struct Intv* v) {
	struct IntvKc* const k = v->kc;
	uint8_t* const out = v->kcPicture;
	for (unsigned i = 0; i < INTV_WIDTH * INTV_HEIGHT; i++) {
		out[i * 2] = out[i * 2 + 1] = v->picture[i];
	}
	if (!k->s.textOn || k->s.crtcStopped) {
		return;
	}
	static const uint8_t delays[4][2] = { { 0, 0 }, { 2, 1 }, { 1, 0 }, { 2, 2 } };
	// The skew bits: register 3's two at the top, the first (bit 7) the second's double in the table
	const uint8_t* const delay = delays[(k->s.crtc[3] >> 7 & 1) << 1 | (k->s.crtc[3] >> 6 & 1)];
	unsigned const rows = crtcRows(k);
	int const cursorColumn = k->s.crtc[7] - (delay[0] - delay[1]);
	unsigned const cursorRow = ((k->s.crtc[8] & 0x3Fu) + rows - k->s.top % rows) % rows;
	for (unsigned y = 0; y < 24 && y < rows; y++) {
		unsigned const row = (k->s.top + y) % rows;
		for (unsigned x = 0; x < 40; x++) {
			const uint8_t* const glyph = k->font + k->s.text[(row * 64 + x) & 0x7FF] * 8u;
			bool const cursor = y == cursorRow && (int) x == cursorColumn;
			uint8_t* p = out + (INTV_BORDER_Y + y * 8) * INTV_KC_WIDTH + INTV_BORDER_X * 2 + x * 8;
			for (unsigned line = 0; line < 8; line++, p += INTV_KC_WIDTH) {
				uint8_t const bits = cursor ? 0xFF : glyph[line];
				for (unsigned b = 0; b < 8; b++) {
					if (bits & 0x80 >> b) {
						p[b] = 7;
					}
				}
			}
		}
	}
}

__attribute__((noinline)) void kcFrameEnd(struct Intv* v, int32_t frame) {
	kcRun(v, frame);
	v->kc->s.cycle -= frame;
	kcDraw(v);
}

void kcReset(struct Intv* v) {
	struct IntvKc* const k = v->kc;
	k->s.cycle = 0;
	k->s.clockWaiting = k->s.tapeWaiting = k->s.tapeEnabled = 0;
	k->s.externalMasked = k->s.textOn = 0;
	k->s.motor = k->s.record = k->s.muteA = k->s.muteB = k->s.mode = k->s.erase = k->s.writeData = 0;
	k->s.printerReportsReady = 0;
	k->s.printerReady = 1;
	k->s.crtcStopped = 0;
	kcIrq(k);
	kcCpuReset(v, &k->s.cpu);
}

void kcLoaded(struct Intv* v) {
	struct IntvKc* const k = v->kc;
	kcCpuLoaded(&k->s.cpu);
	kcIrq(k);
	// A cycle well outside a frame would stop the 6502 or run it for a long time
	if (k->s.cycle < -64 || k->s.cycle > 64) {
		k->s.cycle = 0;
	}
	k->s.column &= 15;
	k->s.motor &= 7;
	for (unsigned n = 0; n < 0x4000; n++) {
		ramSet(v, n, k->s.ram[n] & 0x3FF);
	}
	k->s.top %= crtcRows(k);
}

// --- Loading ---

bool intvKcCartridge(const uint8_t* data, size_t size) {
	static const uint8_t vectors[6] = { 0x00, 0xC0, 0x00, 0xC0, 0x09, 0xC0 };
	return data && size >= 6 && size <= INTV_KC_CART_SIZE && !memcmp(data + size - 6, vectors, 6);
}

bool intvLoadKc(struct Intv* v, const uint8_t* roms, const uint8_t* cart, size_t cartSize) {
	free(v->kc);
	free(v->kcPicture);
	v->kc = calloc(1, sizeof(*v->kc));
	v->kcPicture = calloc(INTV_KC_WIDTH * INTV_HEIGHT, 1);
	if (!v->kc || !v->kcPicture || !v->rom || cartSize > INTV_KC_CART_SIZE) {
		return false;
	}
	struct IntvKc* const k = v->kc;
	// The CP1610's ROM at $7000 and the shared RAM after it take that part of the map from the
	// cartridge: its switched ROM, its own RAM, the Intellicart's pages and the JLP board give way there
	for (unsigned i = 0; i < 0x1000; i++) {
		v->rom[0x7000 + i] = (uint16_t) (roms[i * 2] << 8 | roms[i * 2 + 1]);
	}
	for (unsigned i = 0; i < 0x4000; i++) {
		v->rom[0x8000 + i] = 0;
	}
	v->switched &= (uint16_t) ~0x0F80u;
	if (v->layout.ramBits && v->layout.ramAddress < 0xC000 && v->layout.ramAddress + v->layout.ramSpan > 0x7000) {
		v->layout.ramBits = 0;
	}
	for (unsigned page = 0x70; page < 0xC0; page++) {
		v->layout.icartPage[page] = 0;
	}
	v->layout.jlp = INTV_JLP_NONE;
	v->m.jlpOn = 0;
	v->ecs = false;
	// The STIC's and GRAM's aliases aren't put in the console's map here: unchecked with the Keyboard
	// Component, whose RAM fills $8000-$BFFF (MAME, which this follows, has none of them)
	v->sticAliases = v->gramAliases = false;
	// Its RAM written the slow way (the CP1610 reads it straight from rom)
	v->cartSlow = (v->cartSlow & ~0xC000u) | 0xFF0000u;
	memcpy(k->rom, roms + 0x2000, sizeof(k->rom));
	memcpy(k->font, roms + 0x4000, sizeof(k->font));
	if (cart && cartSize) {
		// A smaller cartridge repeats through its 8K
		for (size_t i = 0; i < INTV_KC_CART_SIZE; i++) {
			k->cart[i] = cart[i % cartSize];
		}
		k->cartIn = true;
	}
	v->pal = false;
	intvReset(v);
	return true;
}

// --- Notes ---
//
// 1. Sources. Of Mattel's documents only the owner's book is on hand (a revised edition's pages, August
//    1980): its commands, its keys and its cassettes, not its circuits; no schematic, no technical
//    manual. Its ROMs are MAME's intvkbd set. The CRT controller is TI's data manual (TMS9927/TMS9937,
//    June 1982) with SMC's CRT5027 sheet. Mattel's 6502 ROM is the evidence for how it's wired, where it
//    shows it (notes 4 and 5). The rest follows how MAME 0.289's intvkbd (mattel/intv*.cpp, which MAME
//    marks not working) maps the 6502 and its I/O, and what people who built it said on AtariAge and
//    the Intellivision wiki: the 6502 phase-locked to the CP1610 at its clock, each CPU reaching the RAM
//    in its own phase of it with no waiting, the 10-bit RAM, the text only lightening the picture.
// 2. The two CPUs are run a CP1610 instruction at a time, the 6502 catching up to the CP1610's cycle
//    after each, rather than cycle by cycle: as neither waits for the RAM, only the order of two
//    accesses within an instruction's few cycles could differ.
// 3. The RAM is 10 bits: the CP1610 reads the top 6 as 0, as the console's other 10-bit memories read.
//    MAME keeps all 16 bits a write gives. The 6502 reads 0 in the six bits above the two at
//    $4200-$7FFF, as MAME has it (the bus there may well float instead).
// 4. The text RAM holds a row each 64 bytes, as the 6502 ROM's own routine works its addresses out
//    (row times 64 plus the column, plus $B800), and as MAME draws it; the wiki's rows of 40 bytes one
//    after another don't match the ROM. So 1.5K of the 2K at $B800-$BFFF is shown; all 2K is RAM here.
// 5. The cursor: the ROM puts register 7 at the column after the last character (and at 0, off the
//    screen's left, for the blink's dark half), and the data sheet's skew bits as the ROM sets them
//    ($97 in register 3) delay the blanking a character more than the cursor, so the cursor shows a
//    character to the left of the one it names: over the next character's place. MAME draws it there
//    as a solid block, its character 191; the hardware's cursor signal could have been drawn otherwise
//    (underlined, or inverted), which nothing on hand shows. A solid block it is.
// 6. Where the text sits on the STIC's picture: its first row and column on the STIC display's first
//    line and pixel, as MAME draws it. The real one is placed by the CRT controller's registers
//    against sync from the console, and isn't shifted by the STIC's horizontal and vertical delay.
//    Only the 40 by 24 characters of 8 by 8 the ROM sets up are drawn, whatever the registers hold.
// 7. The scroll: writing register 6 (the last row shown) puts the row after it at the top, as the data
//    sheet's preload has it, and the Up Scroll command moves the top a row on. The ROM scrolls with
//    register 6 alone.
// 8. The self-load commands (registers read from a PROM through the row lines) aren't wired: the two
//    32-byte PROMs MAME has (0360.u58, 0370.u74) don't hold seven register values the ROM's own would
//    give, and the ROM loads the registers itself. Here they only stop the timing chain, as the
//    processor self-load does until Start.
// 9. The clock interrupt: SR1 (VBLANK) sets it and it holds the 6502's IRQ low until the 6502 reads or
//    writes $40A0, as the ROM's handler does first thing. MAME pulses the IRQ for 100 cycles instead.
//    The tape's interrupt, enabled by $4041, works the same way with $4080; the external one ($4042)
//    has no source here, nothing being known of what drives it.
// 10. The tape drive: none of the Keyboard Component's tapes has been published, so no cassette is
//     ever in the drive here; its controls are kept as written and its signals say it's empty (bit 7 of
//     $4003), which has the ROM say it can't see a cassette, as the owner's book has it do. The drive's
//     own format (two data tracks, two audio) isn't emulated.
// 11. The printer port at $B7F8-$B7FF: bit 5 written to $B7FE has bit 7 of reading it say the printer
//     is ready; a byte to $B7FF prints it, and the printer is busy until the status is next read (as
//     MAME has it). It never runs out of paper. What's printed goes where the ECS's printing goes.
// 12. Always NTSC: the ROM programs the CRT controller for 262 lines, and only NTSC units were made.
// 13. The ECS, the JLP board and a cartridge's own memory at $7000-$BFFF can't be used with it (they
//     would answer where it does); the Intellicart's pages there are left out.
