/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "av.h"
#include "ramfill.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The run's time in ticks
static inline int64_t avNow(const struct Av* o) {
	return (int64_t) o->m.frame * AV_FRAME_TICKS + o->m.tick;
}

// --- The LEDs ---

// The display drawn up to a tick of the run: the time each lit LED spends in each column of the half
// turn's first 9.6 milliseconds
static void drawTo(struct Av* o, int64_t to) {
	struct AvMachine* const m = &o->m;
	int64_t const start = (int64_t) (m->frame & ~3u) * AV_FRAME_TICKS;
	int64_t const end = start + AV_COLUMNS * AV_COLUMN_TICKS;
	if (to > end) {
		to = end;
	}
	if (m->drawn < start) {
		m->drawn = start;
	}
	if (to <= m->drawn) {
		return;
	}
	if (m->lit) {
		uint32_t on[AV_LEDS / 8 * 8];
		int n = 0;
		for (int b = 0; b < 5; b++) {
			for (int bit = 7; bit >= 0; bit--) {
				if ((m->leds[b] >> bit) & 1) {
					on[n++] = (uint32_t) (b * 8 + 7 - bit);
				}
			}
		}
		int64_t t = m->drawn;
		while (t < to && n) {
			int const column = (int) ((t - start) / AV_COLUMN_TICKS);
			int64_t const columnEnd = start + (int64_t) (column + 1) * AV_COLUMN_TICKS;
			int const lit = (int) ((to < columnEnd ? to : columnEnd) - t);
			for (int i = 0; i < n; i++) {
				uint8_t* const cell = &m->display[on[i]][column];
				*cell = (uint8_t) (*cell + lit > AV_COLUMN_TICKS ? AV_COLUMN_TICKS : *cell + lit);
			}
			t += lit;
		}
	}
	m->drawn = to;
}

// The LEDs as they stand at a tick of the run, drawn up to it
static void ledsTo(struct Av* o, int64_t now) {
	struct AvMachine* const m = &o->m;
	if (m->darkAt >= 0 && m->darkAt <= now) {
		drawTo(o, m->darkAt);
		m->lit = false;
		m->darkAt = -1;
	}
	drawTo(o, now);
}

// A new half turn: the display cleared
static void startSweep(struct Av* o) {
	memset(o->m.display, 0, sizeof(o->m.display));
	o->m.drawn = (int64_t) o->m.frame * AV_FRAME_TICKS;
}

static void makePicture(struct Av* o) {
	for (int led = 0; led < AV_LEDS; led++) {
		uint8_t* const row = &o->picture[led * 4 * AV_WIDTH];
		memset(row, 0, AV_WIDTH);
		for (int x = 0; x < AV_COLUMNS; x++) {
			row[AV_WIDTH + x] = (uint8_t) (o->m.display[led][x] * 255 / AV_COLUMN_TICKS);
		}
		memcpy(row + 2 * AV_WIDTH, row + AV_WIDTH, AV_WIDTH);
		memcpy(row + 3 * AV_WIDTH, row + AV_WIDTH, AV_WIDTH);
	}
}

// --- The COP411L ---

#define COP411_NAME(x) avSound##x
#define COP411_BUS struct Av
#define COP411_ROM(m, a) (m)->sound[(a) & 0x1FF]
// L0-L3 are P24-P27; L4-L7 aren't known to be wired (MAME reads them 0, and the sound program drops them)
#define COP411_L(m) (((m)->m.cpu.p2 >> 4) & 0x0F)
#define COP411_G(m) 0x0F
#define COP411_SI(m) 0
#include "cop411.inc"

// The speaker: G0, half as loud while D0 is set
static inline int16_t speaker(const struct Av* o) {
	if (o->m.copHeld || !(o->m.cop.g & 1)) {
		return 0;
	}
	return (o->m.cop.d & 1) ? 6144 : 12288;
}

// The COP411L run up to a tick of this frame, a sample a cycle
static void copRun(struct Av* o, int32_t to) {
	struct AvMachine* const m = &o->m;
	while (m->copTick < to) {
		int const cycles = m->copHeld ? 1 : avSoundStep(o, &m->cop);
		int16_t const level = speaker(o);
		for (int i = 0; i < cycles; i++) {
			if (o->soundFrames < AV_SOUND_MAX) {
				o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = level;
				o->soundFrames++;
			}
		}
		m->copTick += cycles * AV_COP_TICKS;
	}
}

// --- The 8048's bus ---

static inline uint8_t programRead(struct Av* o, uint16_t a) {
	// P12 drives EA: high, every fetch is the cartridge's
	if (a < 0x400 && !(o->m.cpu.p1 & 0x04)) {
		return o->bios[a];
	}
	return o->cart[a & 0xFFF];
}

static uint8_t externalRead(struct Av* o, uint8_t a) {
	struct AvMachine* const m = &o->m;
	uint8_t const value = m->ram[(m->cpu.p1 & 3) << 8 | a];
	unsigned const latch = m->cpu.p2 >> 5;
	if (latch >= 1 && latch <= 5) {
		m->latch[5 - latch] = (uint8_t) ~value;
	} else if (latch == 6) {
		copRun(o, m->tick);
		bool const held = !(value & 1);
		if (held && !m->copHeld) {
			avSoundReset(&m->cop);
		}
		m->copHeld = held;
	}
	return value;
}

static void externalWrite(struct Av* o, uint8_t a, uint8_t v) {
	o->m.ram[(o->m.cpu.p1 & 3) << 8 | a] = v;
}

static uint8_t portIn(struct Av* o, int p) {
	if (p != 1) {
		return 0xFF;
	}
	// P13 button 3, P14-P17 down, up, right, left; buttons 1, 2 and 4 pull down with up, right or left
	uint8_t const pad = o->pad;
	uint8_t v = 0xFF;
	v &= (pad & AV_BUTTON_3) ? 0xF7 : 0xFF;
	v &= (pad & AV_DOWN) ? 0xEF : 0xFF;
	v &= (pad & AV_UP) ? 0xDF : 0xFF;
	v &= (pad & AV_RIGHT) ? 0xBF : 0xFF;
	v &= (pad & AV_LEFT) ? 0x7F : 0xFF;
	v &= (pad & AV_BUTTON_1) ? 0xCF : 0xFF;
	v &= (pad & AV_BUTTON_2) ? 0xAF : 0xFF;
	v &= (pad & AV_BUTTON_4) ? 0x6F : 0xFF;
	return v;
}

static void portOut(struct Av* o, int p, uint8_t v) {
	struct AvMachine* const m = &o->m;
	if (p != 2) {
		return;
	}
	// The COP411L sees P24-P27 change
	copRun(o, m->tick);
	int64_t const now = avNow(o);
	ledsTo(o, now);
	// P25-P27 = 0: dark a little later (unless they're going dark already)
	if (!(v & 0xE0) && m->darkAt < 0) {
		m->darkAt = now + 39 * 11;
	}
	// P24 rising: the latches out on the LEDs
	if (!m->strobe && (v & 0x10)) {
		memcpy(m->leds, m->latch, sizeof(m->leds));
		m->darkAt = -1;
		m->lit = true;
	}
	m->strobe = (v & 0x10) != 0;
}

// T1: the mirror's sync pulse, low for 100 microseconds as each half turn begins
static inline int syncPulse(const struct Av* o) {
	return !((o->m.frame & 3) == 0 && o->m.tick < 1100);
}

#define MCS48_NAME(x) avCpu##x
#define MCS48_BUS struct Av
#define MCS48_ROM(m, a) programRead(m, a)
#define MCS48_XRD(m, a) externalRead(m, a)
#define MCS48_XWR(m, a, v) externalWrite(m, a, v)
#define MCS48_IN(m, p) portIn(m, p)
#define MCS48_OUT(m, p, v) portOut(m, p, v)
#define MCS48_T0(m) 1
#define MCS48_T1(m) syncPulse(m)
#define MCS48_INT(m) 1
// No 8243
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), 0xFF)
#define MCS48_RAM_MASK 0x3F
#include "mcs48.inc"

// --- The machine ---

// MAME's list's dumps (and the homebrew one there)
bool avKnows(const uint8_t* cart, size_t size) {
	if (size != 0x1000) {
		return false;
	}
	static const uint32_t known[] = { 0x3E280096, 0x33A23EBA, 0xB6045C9E, 0xC70D4028, 0x6FA040CD };
	uint32_t const crc = (uint32_t) crc32(0, cart, (uInt) size);
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if (crc == known[i]) {
			return true;
		}
	}
	return false;
}

bool avLoad(struct Av* o, const uint8_t* bios, const uint8_t* sound, const uint8_t* cart, size_t size) {
	if (!size || size > sizeof(o->cart)) {
		return false;
	}
	memcpy(o->bios, bios, sizeof(o->bios));
	memcpy(o->sound, sound, sizeof(o->sound));
	for (size_t i = 0; i < sizeof(o->cart); i++) {
		o->cart[i] = cart[i % size];
	}
	avPower(o);
	return true;
}

void avPower(struct Av* o) {
	memset(&o->m, 0, sizeof(o->m));
	if (o->randomRam) {
		// The 8048's 64 bytes, the 1K of RAM and the COP411L's 32 digits
		ramFillBytes(o->m.cpu.ram, 0x40, 0xFF, RAMFILL_CPU);
		ramFillBytes(o->m.ram, sizeof o->m.ram, 0xFF, RAMFILL_MAIN);
		ramFillBytes(o->m.cop.ram, sizeof o->m.cop.ram, 0x0F, RAMFILL_SOUND);
	}
	memset(o->picture, 0, sizeof(o->picture));
	avReset(o);
}

void avReset(struct Av* o) {
	struct AvMachine* const m = &o->m;
	avCpuReset(&m->cpu);
	// The COP411L held reset until the 8048 lets it go (as MAME has it)
	avSoundReset(&m->cop);
	m->copHeld = true;
	m->lit = m->strobe = false;
	m->darkAt = -1;
}

void avRunFrame(struct Av* o) {
	struct AvMachine* const m = &o->m;
	o->soundFrames = 0;
	if (!(m->frame & 3)) {
		startSweep(o);
	}
	while (m->tick < AV_FRAME_TICKS) {
		m->tick += avCpuStep(o, &m->cpu) * 15;
	}
	copRun(o, AV_FRAME_TICKS);
	ledsTo(o, (int64_t) m->frame * AV_FRAME_TICKS + AV_FRAME_TICKS);
	if (!(m->frame & 3)) {
		makePicture(o);
	}
	m->tick -= AV_FRAME_TICKS;
	m->copTick -= AV_FRAME_TICKS;
	m->frame++;
}

// --- Save states ---

static const char stateMagic[8] = { 'A', 'R', 'Q', 'A', 'V', 'S', 'T', '1' };

size_t avStateSize(const struct Av* o) {
	(void) o;
	return sizeof(stateMagic) + sizeof(struct AvMachine);
}

void avSaveState(const struct Av* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof(stateMagic));
	memcpy(out + sizeof(stateMagic), &o->m, sizeof(o->m));
}

bool avLoadState(struct Av* o, const uint8_t* in, size_t size) {
	if (size < avStateSize(o) || memcmp(in, stateMagic, sizeof(stateMagic))) {
		return false;
	}
	memcpy(&o->m, in + sizeof(stateMagic), sizeof(o->m));
	struct AvMachine* const m = &o->m;
	avCpuLoaded(&m->cpu);
	avSoundLoaded(&m->cop);
	// The bools read as bytes and made 0 or 1, since a crafted state's 2 to 255 isn't a bool
	_Static_assert(sizeof(bool) == 1, "a bool is a byte");
	unsigned char b;
	memcpy(&b, &m->lit, 1);
	m->lit = b != 0;
	memcpy(&b, &m->strobe, 1);
	m->strobe = b != 0;
	memcpy(&b, &m->copHeld, 1);
	m->copHeld = b != 0;
	// Times kept within the frame
	if (m->tick < 0 || m->tick > AV_FRAME_TICKS) {
		m->tick = 0;
	}
	if (m->copTick < -2 * AV_COP_TICKS || m->copTick > AV_FRAME_TICKS) {
		m->copTick = m->tick;
	}
	int64_t const now = avNow(o);
	if (m->darkAt < -1 || m->darkAt > now + 39 * 11) {
		m->darkAt = -1;
	}
	if (m->drawn > now || m->drawn < now - 4 * AV_FRAME_TICKS) {
		m->drawn = now;
	}
	for (int led = 0; led < AV_LEDS; led++) {
		for (int x = 0; x < AV_COLUMNS; x++) {
			if (m->display[led][x] > AV_COLUMN_TICKS) {
				m->display[led][x] = AV_COLUMN_TICKS;
			}
		}
	}
	makePicture(o);
	return true;
}
