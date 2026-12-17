/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "channelf.h"
#include "ramfill.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The cartridges MAME's list has (CRC-32s; the No-Intro set's are the same dumps), by kind
static const uint32_t knownRoms[] = {
	0x42727AD5, 0x44CF1D89, 0xFF4768B0, 0x7124DC59, 0x1570934B, 0xE98D4456, 0x5357C5F6, 0x0A728AFC,
	0x22EF49E8, 0xBB4C24A2, 0x4AA7EA97, 0x24DA0529, 0x6A64DDA3, 0xA1731B52, 0x01129BCD, 0x38241E4F,
	0x7F62A23C, 0xDBDC56BF, 0x104B5E18, 0xE3C1811C, 0xC610B330, 0x7CADF0FD, 0xFDAE7044, 0x65FDFE49,
	0x94322C79, 0xB7EABD08, 0xC8EF3410, 0xA61258A8, 0xA1AE99BE, 0x7E5DAFEA, 0x5AA30C12, 0x619FCC00,
	0x85E00865, 0xDA351C39, 0x3FA2D4EB,
};
static const uint32_t ram2102At24[] = { 0x4D42B296, 0x0A948B61 };
static const uint32_t ram2102At20[] = { 0x9238D6CE, 0x3A386E79, 0x87752425 };
static const uint32_t ramAt2800[] = { 0x04FB6DCE };
static const uint32_t multicart[] = { 0xA1ECBD58 };
static const uint32_t multicartOld[] = { 0xAD4EBE3F };
// The ones made for the European consoles (German and Swedish)
static const uint32_t european[] = { 0x7124DC59, 0x3A386E79, 0x87752425, 0x04FB6DCE, 0xDA351C39 };
static const char stateMagic[8] = { 'A', 'R', 'Q', 'C', 'H', 'F', '0', '1' };

// Port 0's bits: the video RAM's write strobe, and the bit that turns the hand controllers off (the left
// one reads nothing, the right one's push and pull read as held)
enum { PORT0_WRITE = 0x20, PORT0_PADS_OFF = 0x40 };
// The beeper: its full level, its decay (a half-life of about 9 ms, MAME's measurement) as a factor a
// line in 1/65536, and the lines it sounds after being started whatever its tone (about 2 ms, MAME's
// estimate)
enum { BEEP_LEVEL = 0x4000, DECAY_NTSC = 65221, DECAY_PAL = 65214, HELD_NTSC = 32, HELD_PAL = 31 };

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

double chfFps(bool pal) {
	return pal ? CHF_PAL_CLOCK / (CHF_PAL_LINE * CHF_PAL_LINES) : CHF_NTSC_CLOCK / (CHF_NTSC_LINE * CHF_NTSC_LINES);
}

double chfSoundHz(bool pal) {
	return pal ? CHF_PAL_CLOCK / CHF_PAL_LINE : CHF_NTSC_CLOCK / CHF_NTSC_LINE;
}

bool chfKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	uint32_t const crc = crcOf(rom, size);
	return IN_LIST(knownRoms, crc) || IN_LIST(ram2102At24, crc) || IN_LIST(ram2102At20, crc) ||
		IN_LIST(ramAt2800, crc) || IN_LIST(multicart, crc) || IN_LIST(multicartOld, crc);
}

bool chfEuropean(const uint8_t* rom, size_t size) {
	return size && IN_LIST(european, crcOf(rom, size));
}

// --- The bus

// The 2102 on a cartridge PSU's ports: the first port's bit 0 is write (1) or read, bit 3 the bit to
// write, bits 1 and 2 two of the address's (3 and 2), and bit 7 reads the bit addressed; the second
// port's bits are the address's other eight, wired out of order (0, 4, 1, 2, 3, 5, 6, 7 to the 2102's
// A0, A1, A4-A9). As MAME has it, after Sean Riddle's tracing of a cartridge.
static uint8_t ramPortRead(struct Chf* o, unsigned which) {
	struct ChfMachine* const m = &o->m;
	if (which) return m->ramLatch[1];
	if (m->ramWrite) return m->ramLatch[0];
	m->ramAddress = m->ramNext;
	return (uint8_t) ((m->ramLatch[0] & 0x7F) | (m->bits[m->ramAddress] & 1) << 7);
}

static void ramPortWrite(struct Chf* o, unsigned which, uint8_t v) {
	struct ChfMachine* const m = &o->m;
	if (which) {
		m->ramLatch[1] = v;
		m->ramNext = (uint16_t) ((m->ramNext & 0x0C) | (v & 1) | (v >> 4 & 1) << 1 | (v >> 1 & 1) << 4 |
			(v >> 2 & 1) << 5 | (v >> 3 & 1) << 6 | (v >> 5 & 7) << 7);
		return;
	}
	m->ramLatch[0] = v;
	m->ramWrite = v & 1;
	m->ramNext = (uint16_t) ((m->ramNext & 0x3F3) | (v >> 2 & 1) << 2 | (v >> 1 & 1) << 3);
	m->ramAddress = m->ramNext;
	m->ramIn = v >> 3 & 1;
	if (m->ramWrite) m->bits[m->ramAddress] = m->ramIn;
}

// Whether the cartridge has RAM at 2800-2FFF
static bool ramAt(const struct Chf* o, uint16_t a) {
	return a >= 0x2800 && a < 0x3000 &&
		(o->cart == CHF_CART_RAM || o->cart == CHF_CART_MULTI || o->cart == CHF_CART_MULTI_OLD);
}

static uint8_t busRead(struct Chf* o, uint16_t a) {
	if (a < 0x800) return o->bios[a];
	if (ramAt(o, a)) return o->m.ram[a & 0x7FF];
	uint32_t offset = (uint32_t) a - 0x800;
	if (o->cart == CHF_CART_MULTI || o->cart == CHF_CART_MULTI_OLD) {
		// The multicart's banks are 8K each, from 0800; the final one can also choose a bank's upper 4K
		if (offset >= 0x2000) return 0xFF;
		offset += o->m.bank * 0x2000u + (o->cart == CHF_CART_MULTI ? o->m.half * 0x1000u : 0);
	}
	return offset < o->romSize ? o->rom[offset] : 0xFF;
}

static void busWrite(struct Chf* o, uint16_t a, uint8_t v) {
	if (ramAt(o, a)) {
		o->m.ram[a & 0x7FF] = v;
	} else if (a >= 0x3000 && a < 0x4000 && (o->cart == CHF_CART_MULTI || o->cart == CHF_CART_MULTI_OLD)) {
		o->m.bank = v & 0x1F;
		o->m.half = v >> 5 & 1;
	}
}

// The beeper's tone from port 5's top bits: a change starts it at full level (or stops it)
static void setTone(struct Chf* o, unsigned tone) {
	struct ChfMachine* const m = &o->m;
	if (tone == m->tone) return;
	m->tone = (uint8_t) tone;
	m->envelope = tone ? BEEP_LEVEL << 16 : 0;
	m->held = tone ? (o->pal ? HELD_PAL : HELD_NTSC) : 0;
}

// The ports. A port's pins are wired AND between its output latch and what drives them from outside, and
// a pin pulled low reads as 1 (the F8 Guide, 6.16), so a read gives the latch ORed with the outside; the
// buttons read 0 while held (as the BIOS takes them), so what they give is their complement
static uint8_t portRead(struct Chf* o, unsigned port) {
	struct ChfMachine* const m = &o->m;
	switch (port) {
	case 0:
		return (uint8_t) (m->latch[0] | (~o->buttons & 0x0F));
	case 1: {
		unsigned held = o->pad[0];
		if (m->latch[0] & PORT0_PADS_OFF) held |= CHF_PULL | CHF_PUSH;
		return (uint8_t) (m->latch[1] | ~held);
	}
	case 4: {
		unsigned const held = (m->latch[0] & PORT0_PADS_OFF) ? 0xFF : o->pad[1];
		return (uint8_t) (m->latch[2] | ~held);
	}
	case 5:
		return m->latch[3];
	case 0x20: case 0x21:
		if (o->cart == CHF_CART_2102_20) return ramPortRead(o, port & 1);
		break;
	case 0x24: case 0x25:
		if (o->cart == CHF_CART_2102_24) return ramPortRead(o, port & 1);
		break;
	}
	// Nothing answers (MAME's: 0)
	return 0;
}

// Port 1's top bits are the pixel's value, inverted; port 4's low seven the column and port 5's low six the
// row, inverted; port 5's top two the tone; a write to port 0 with its bit 5 set writes the pixel
static void portWrite(struct Chf* o, unsigned port, uint8_t v) {
	struct ChfMachine* const m = &o->m;
	switch (port) {
	case 0:
		m->latch[0] = v;
		if (v & PORT0_WRITE) {
			unsigned const column = ~m->latch[2] & 0x7F, row = ~m->latch[3] & 0x3F;
			m->vram[row * CHF_COLUMNS + column] = (uint8_t) (~m->latch[1] >> 6 & 3);
		}
		break;
	case 1:
		m->latch[1] = v;
		break;
	case 4:
		m->latch[2] = v;
		break;
	case 5:
		m->latch[3] = v;
		setTone(o, v >> 6);
		break;
	case 0x20: case 0x21:
		if (o->cart == CHF_CART_2102_20) ramPortWrite(o, port & 1, v);
		break;
	case 0x24: case 0x25:
		if (o->cart == CHF_CART_2102_24) ramPortWrite(o, port & 1, v);
		break;
	}
}

// The F8's pins: memory, the ports, and no interrupts (the PSUs' and the 3853's aren't used)
#define F8_NAME(x) chfCpu##x
#define F8_BUS struct Chf
#define F8_READ(m, a) busRead((m), (uint16_t) (a))
#define F8_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define F8_IN(m, port) portRead((m), (unsigned) (port))
#define F8_OUT(m, port, v) portWrite((m), (unsigned) (port), (uint8_t) (v))
#define F8_INTREQ(m) ((void) (m), 0)
#define F8_VECTOR(m) ((void) (m), 0)
#include "f8/f8.inc"

// --- The picture and the sound

// Each row's palette, from bit 1 of its pixels in columns 125 and 126: 0 is black and white, 1-3 a light
// blue, light grey or light green background with blue, red and green; a pixel's value picks within it
static const uint8_t colours[4][4] = {
	{ 0, 1, 1, 1 },
	{ 7, 4, 2, 3 },
	{ 5, 4, 2, 3 },
	{ 6, 4, 2, 3 },
};

static void drawRow(struct Chf* o, unsigned row) {
	const uint8_t* const vram = o->m.vram + row * CHF_COLUMNS;
	const uint8_t* const palette = colours[(vram[126] & 2) | (vram[125] >> 1 & 1)];
	uint8_t* const out = o->picture + (row - CHF_FIRST_ROW) * CHF_WIDTH;
	for (unsigned x = 0; x < CHF_WIDTH; x++) {
		out[x] = palette[vram[CHF_FIRST_COLUMN + x] & 3];
	}
}

// The tones come from the vertical count of pixel rows (each 4 lines, or 5): the high one from its bit 1,
// 2V (about 1 kHz), the middle from 4V (500 Hz) and the low one while both 8V and 32V are set (pulses
// twice a frame, heard as about 120 Hz). The count starts again with each frame.
static int16_t beep(struct Chf* o, unsigned row) {
	struct ChfMachine* const m = &o->m;
	bool on = m->held > 0;
	switch (m->tone) {
	case 1: on |= (row & 2) != 0; break;
	case 2: on |= (row & 4) != 0; break;
	case 3: on |= (row & 0x28) == 0x28; break;
	}
	int16_t const level = on && m->tone ? (int16_t) (m->envelope >> 16) : 0;
	m->envelope = (int32_t) (((int64_t) m->envelope * (o->pal ? DECAY_PAL : DECAY_NTSC)) >> 16);
	if (m->held > 0) m->held--;
	return level;
}

void chfRunFrame(struct Chf* o) {
	struct ChfMachine* const m = &o->m;
	unsigned const lineClocks = o->pal ? CHF_PAL_LINE : CHF_NTSC_LINE;
	unsigned const lines = o->pal ? CHF_PAL_LINES : CHF_NTSC_LINES;
	unsigned const rowLines = o->pal ? 5 : 4;
	o->soundFrames = 0;
	for (unsigned line = 0; line < lines; line++) {
		int32_t const end = (int32_t) ((line + 1) * lineClocks);
		while (m->clock < end) {
			m->clock += chfCpuStep(o, &m->cpu);
		}
		// Each row is taken for the picture as the beam is halfway down it
		unsigned const row = line / rowLines;
		if (line % rowLines == rowLines / 2 && row >= CHF_FIRST_ROW && row < CHF_FIRST_ROW + CHF_HEIGHT) {
			drawRow(o, row);
		}
		int16_t const s = beep(o, row);
		o->samples[o->soundFrames * 2] = s;
		o->samples[o->soundFrames * 2 + 1] = s;
		o->soundFrames++;
	}
	m->clock -= (int32_t) (lines * lineClocks);
	m->frame++;
}

// --- Loading, power and states

bool chfLoad(struct Chf* o, const uint8_t* rom, size_t size, const uint8_t* bios) {
	chfUnload(o);
	if (!size || size > 0x40000 || !bios) return false;
	o->rom = malloc(size);
	if (!o->rom) return false;
	memcpy(o->rom, rom, size);
	o->romSize = (uint32_t) size;
	memcpy(o->bios, bios, sizeof o->bios);
	uint32_t const crc = crcOf(rom, size);
	o->cart = IN_LIST(ram2102At24, crc) ? CHF_CART_2102_24 : IN_LIST(ram2102At20, crc) ? CHF_CART_2102_20
		: IN_LIST(ramAt2800, crc) ? CHF_CART_RAM : IN_LIST(multicart, crc) ? CHF_CART_MULTI
		: IN_LIST(multicartOld, crc) ? CHF_CART_MULTI_OLD : IN_LIST(knownRoms, crc) || size > 0x2000 ? CHF_CART_ROM
		: CHF_CART_RAM;
	return true;
}

void chfUnload(struct Chf* o) {
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
}

void chfPower(struct Chf* o, bool pal) {
	memset(&o->m, 0, sizeof o->m);
	if (o->randomRam) {
		// The 3850's 64-byte scratchpad, the video RAM's two bits a pixel, and a cartridge's RAM: its 2K at
		// 2800 or its 2102's 1K bits
		struct ChfMachine* const m = &o->m;
		ramFillBytes(m->cpu.r, sizeof m->cpu.r, 0xFF, RAMFILL_CPU);
		ramFillBytes(m->vram, sizeof m->vram, 0x03, RAMFILL_VIDEO);
		if (o->cart == CHF_CART_RAM || o->cart == CHF_CART_MULTI || o->cart == CHF_CART_MULTI_OLD) {
			ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_CART);
		} else if (o->cart == CHF_CART_2102_24 || o->cart == CHF_CART_2102_20) {
			ramFillBytes(m->bits, sizeof m->bits, 0x01, RAMFILL_CART);
		}
	}
	o->pal = pal;
	chfCpuReset(&o->m.cpu);
	memset(o->picture, 0, sizeof o->picture);
	o->soundFrames = 0;
}

// The console's Reset button: the CPU's EXT RES; the video RAM and the latches are kept
void chfReset(struct Chf* o) {
	chfCpuReset(&o->m.cpu);
	o->m.bank = 0;
	o->m.half = 0;
}

size_t chfStateSize(void) {
	return sizeof stateMagic + sizeof(struct ChfMachine);
}

void chfSaveState(const struct Chf* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool chfLoadState(struct Chf* o, const uint8_t* in, size_t size) {
	if (size < chfStateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct ChfMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	chfCpuLoaded(&m->cpu);
	// Keep a crafted state's values in range
	int32_t const line = o->pal ? CHF_PAL_LINE : CHF_NTSC_LINE;
	if (m->clock < 0 || m->clock > line) m->clock = 0;
	for (size_t i = 0; i < sizeof m->vram; i++) m->vram[i] &= 3;
	for (size_t i = 0; i < sizeof m->bits; i++) m->bits[i] &= 1;
	m->ramNext &= 0x3FF;
	m->ramAddress &= 0x3FF;
	m->ramWrite &= 1;
	m->ramIn &= 1;
	m->bank &= 0x1F;
	m->half &= 1;
	m->tone &= 3;
	if (m->envelope < 0 || m->envelope > BEEP_LEVEL << 16) m->envelope = 0;
	if (m->held < 0 || m->held > HELD_NTSC) m->held = 0;
	return true;
}
