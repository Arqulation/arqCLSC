/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "studio2.h"
#include "ramfill.h"
#include <string.h>
#include <zlib.h>

// The cartridges MAME's list has, by the CRC-32 of the image s2Load takes: a single ROM's own, two
// 512-byte ROMs one after the other (the same as the later single 1K ROM where there is one), and the
// 0400 and 0C00 areas one after the other for the 2K ones
static const uint32_t knownRoms[] = {
	0x021551F2, 0x090DB76E, 0x09EFCDB8, 0x14143610, 0x26EBE344, 0x28E21408, 0x2DCE77ED, 0x39DDC4AB,
	0x6DCBC525, 0x877C9106, 0x90CCCB05, 0x911154C0, 0x92B55EB4, 0x96F9A105, 0x989D2C67, 0x9AB5AF96,
	0x9F7F692E, 0xA21590C8, 0xA80379E2, 0xAA64EB89, 0xAE24D29F, 0xB30AF7A9, 0xB9F6AC68, 0xCF08AA66,
	0xD2192F34, 0xD7FDEDAA, 0xDCFB2488, 0xF0B582D5, 0xF40CD42F, 0xF7D1F301, 0xFAF78225,
};
// The Visicom's cartridges in MAME's list (its own; the Studio II's don't fit it)
static const uint32_t visicomRoms[] = { 0x009CFAA2, 0x1F218F46, 0x565BE7C2, 0x566DCC8A, 0x9DA5C845 };
static const char stateMagic[8] = { 'A', 'R', 'Q', 'S', 'T', '2', 'S', '2' };

_Static_assert(sizeof(struct S2Machine) == 1104, "struct S2Machine has padding");

// What the bus reads when nothing drives it (as MAME has it on the Studio II)
enum { OPEN_BUS = 0xFF };
// The 1861's field: its INT request two lines before the window, its EFX output four lines before the
// window and over the window's last four, and the window (Fig. 4: 16 lines of vertical sync, 60, then the
// 4 with EFX, the 128 of the window and 54 more). In each line of the window DMA-OUT is asserted from the
// third cycle (2) for eight cycles, so the eight DMA-out cycles are cycles 3-10 when the 1802 is in step.
enum { EFX_TOP = 76, INT_LINE = 78, WINDOW = 80, EFX_BOTTOM = 204, WINDOW_END = 208 };
// The 1864's: 20 lines of vertical blanking (the first 4 of them vertical sync) and 4 more at the end of
// the field, and its 192-line window centred in the 288 lines between; INT and EF as the 1861's, two and
// four lines before the window and EF over its last four (see the notes)
enum { MPT_EF_TOP = 64, MPT_INT_LINE = 66, MPT_WINDOW = 68, MPT_EF_BOTTOM = 256, MPT_WINDOW_END = 260 };
enum { DMA_FROM = 2, DMA_BYTES = 8 };
enum { REQ_INT = 1, REQ_DMA = 2 };
// The 1802's state code in a cycle (SC1, SC0): fetch, execute, DMA, interrupt
enum { STATE_FETCH, STATE_EXECUTE, STATE_DMA, STATE_INTERRUPT };
// The sound's level
enum { TONE_LEVEL = 0x2000 };
// The 1864's tone latch at reset
enum { TONE_RESET = 0x35 };

// Each console's field, in lines: their count, the EF pulses' starts, INT's, and the window's start and end
static const struct Field {
	uint16_t lines, efTop, intLine, window, efBottom, windowEnd;
} fields[3] = {
	{ S2_LINES, EFX_TOP, INT_LINE, WINDOW, EFX_BOTTOM, WINDOW_END },
	{ S2_MPT_LINES, MPT_EF_TOP, MPT_INT_LINE, MPT_WINDOW, MPT_EF_BOTTOM, MPT_WINDOW_END },
	{ S2_LINES, EFX_TOP, INT_LINE, WINDOW, EFX_BOTTOM, WINDOW_END },
};

// The beepers' square waves, as their phase counts: a period is modulus units and a clock step units (so
// a period is modulus / step clocks); the Visicom's in units of a quarter of its crystal's periods. The
// MPT-02 has no beeper: its sound is counted in clocks (a step of 1).
static const struct Beeper {
	int32_t modulus, step;
} beepers[3] = {
	{ S2_CLOCK, S2_TONE },
	{ 0, 1 },
	{ 2 * S2_VISICOM_CRYSTAL, 4 * S2_TONE },
};

// The colours: the Studio II's black and white; the MPT-02's eight dot colours (bit 0 red, 1 blue, 2
// green, each gun full on or off) and the background's, each gun at 22/(22 + R) of full through BCKGND's
// 22K and the gun's resistor (red and green 4.7K, blue 8.2K), as MAME has the board; the Visicom's four,
// MAME's
static const uint32_t palettes[3][S2_COLORS] = {
	{ 0x000000, 0xFFFFFF },
	{ 0x000000, 0xFF0000, 0x0000FF, 0xFF00FF, 0x00FF00, 0xFFFF00, 0x00FFFF, 0xFFFFFF,
		0x000000, 0xD20000, 0x0000BA, 0xD200BA, 0x00D200, 0xD2D200, 0x00D2BA, 0xD2D2BA },
	{ 0x004000, 0xAFDFE4, 0xB9C42F, 0xEF454A },
};
// The MPT-02's background colours in its picture, in the 1864's order: blue, black, green, red
static const uint8_t backdrops[4] = { 8 + 2, 8 + 0, 8 + 4, 8 + 1 };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

// The 1802's clock
static double clockHz(unsigned model) {
	return model == S2_MPT02 ? S2_MPT_CLOCK : model == S2_VISICOM ? S2_VISICOM_CRYSTAL / 2.0 : S2_CLOCK;
}

double s2Fps(const struct S2* o) {
	return clockHz(o->model) / (S2_CYCLE * S2_LINE * fields[o->model].lines);
}

double s2SoundHz(const struct S2* o) {
	return clockHz(o->model) / S2_SOUND_TICK;
}

int s2Height(const struct S2* o) {
	return o->model == S2_MPT02 ? S2_MPT_HEIGHT : S2_HEIGHT;
}

const uint32_t* s2Colors(const struct S2* o) {
	return palettes[o->model];
}

bool s2Knows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

bool s2KnowsVisicom(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(visicomRoms, sizeof visicomRoms / sizeof *visicomRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

bool s2KnowsHalf(const uint8_t* rom, size_t size) {
	// Each cartridge's .u1 and .u2, in the list's order
	static const uint32_t halves[] = {
		0x1731BD3E, 0xDAB57A30, 0x15A4BA12, 0xA62D38B2, 0x143B053B, 0xA4F6A46F, 0x04536FC0, 0x6110893F,
		0x48A7FB02, 0xB2AA7578, 0x535877B7, 0xED40D6FF, 0xB1BB37ED, 0xFD363AE0, 0x82A2D29E, 0x8006A1E3,
		0xE2B984F0, 0xF360668F, 0x32E1AF2F, 0x4C5A7EEB, 0x93C402DD, 0xDAAE27AB, 0x56F077A0, 0x4B26376B,
	};
	if (size != 0x200 && size != 0x400) return false;
	return inList(halves, sizeof halves / sizeof *halves, (uint32_t) crc32(0, rom, (uInt) size));
}

// --- The sound

// The time a square wave of modulus units a period (high for the first half) is high from phase 0 to x
static int64_t highTime(int64_t x, int64_t modulus) {
	int64_t const half = modulus / 2, r = x % modulus;
	return x / modulus * half + (r < half ? r : half);
}

// Works the sound out to clock `to` of the frame (in clocks), each sample its average over the sample's
// 40 clocks. The Studio II and the Visicom: while Q is set the beeper's square wave, else silence. The
// MPT-02: the 1864's tone generator, its output flip-flop toggling each time its counter runs out (at a
// machine cycle's end, so every span here is whole cycles), heard while Q (its AOE) is set.
static void runSound(struct S2* o, int32_t to) {
	struct S2Machine* const m = &o->m;
	struct Beeper const b = beepers[o->model];
	while (m->soundPos < to) {
		int32_t end = to < m->soundAt ? to : m->soundAt;
		if (o->model == S2_MPT02) {
			int32_t const toggle = m->soundPos + m->toneLeft * S2_CYCLE;
			if (toggle < end) end = toggle;
			int32_t const span = end - m->soundPos;
			if (m->tone) m->soundSum += m->toneOut ? span : -span;
			m->toneLeft = (uint16_t) (m->toneLeft - span / S2_CYCLE);
			if (!m->toneLeft) {
				m->toneOut ^= 1;
				m->toneLeft = (uint16_t) (4 * (m->toneLatch + 1));
			}
		} else if (m->tone) {
			int64_t const from = m->phase, until = from + (int64_t) (end - m->soundPos) * b.step;
			m->soundSum += (int32_t) (2 * (highTime(until, b.modulus) - highTime(from, b.modulus)) - (until - from));
			m->phase = (int32_t) (until % b.modulus);
		}
		m->soundPos = end;
		if (end == m->soundAt) {
			if (o->soundFrames < S2_SOUND_MAX) {
				int16_t const s = (int16_t) ((int64_t) m->soundSum * TONE_LEVEL / (S2_SOUND_TICK * b.step));
				o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = s;
				o->soundFrames++;
			}
			m->soundSum = 0;
			m->soundAt += S2_SOUND_TICK;
		}
	}
}

// Q switches the beeper's oscillator (a 555 on the Studio II) on and off; switched on, it starts a period
// afresh. On the MPT-02 it's the 1864's AOE, letting the tone generator's output through.
static void setTone(struct S2* o, unsigned q) {
	struct S2Machine* const m = &o->m;
	runSound(o, m->clock * S2_CYCLE);
	if (q && !m->tone) m->phase = 0;
	m->tone = (uint8_t) (q != 0);
}

// --- The bus

// The 1802's address, through the console's map (s2Load's mapPages)
static inline uint8_t busRead(const struct S2* o, unsigned a) {
	const uint8_t* const p = o->reads[a >> 8 & 0xFF];
	return p ? p[a & 0xFF] : OPEN_BUS;
}

// The MPT-02's colour RAM, at 0B00-0B3F (in each 4K), has no page of its own: it takes the bus's low
// three bits, and its write strobe pulls the 1864's CON low
static inline void busWrite(struct S2* o, unsigned a, uint8_t v) {
	uint8_t* const p = o->writes[a >> 8 & 0xFF];
	if (p) {
		p[a & 0xFF] = v;
	} else if (o->model == S2_MPT02 && (a & 0xFC0) == 0xB00) {
		o->m.color[a & 0x3F] = v & 7;
		o->m.colorOn = 1;
	}
}

// INP 1 is the Studio II's DISP ON. The MPT-02's 1864 decodes N0 and N2 alone (N1 isn't connected): an
// INP with N0 turns its requests on, one with N2 off. Nothing drives the bus.
static uint8_t portIn(struct S2* o, unsigned n) {
	struct S2Machine* const m = &o->m;
	if (o->model == S2_MPT02) {
		if ((n & 5) == 1) m->display = 1;
		if ((n & 5) == 4) m->display = 0;
	} else if (o->model == S2_STUDIO2 && n == 1) {
		m->display = 1;
	}
	return OPEN_BUS;
}

// OUT 2 latches the key the keypads report on EF3 and EF4 (the CD4515's four bits). On the MPT-02 an OUT
// with N0 steps the 1864's background colour and turns its requests on, and one with N2 loads its tone
// latch from the bus (N2 and N0 both is its illegal command). OUT 1 is the Visicom's DISP ON.
static void portOut(struct S2* o, unsigned n, uint8_t v) {
	struct S2Machine* const m = &o->m;
	if (n == 2) m->keyLatch = v & 15;
	if (o->model == S2_MPT02) {
		if ((n & 5) == 1) {
			m->display = 1;
			m->background = (m->background + 1) & 3;
		} else if ((n & 5) == 4) {
			runSound(o, m->clock * S2_CYCLE);
			m->toneLatch = v;
		}
	} else if (o->model == S2_VISICOM && n == 1) {
		m->display = 1;
	}
}

// EF1 the 1861's EFX or the 1864's EF (in the line of the cycle the 1802 is in), EF3 and EF4 the latched
// key of keypads A and B (a held key pulls its line low, which is a 1 here); EF2 isn't connected
static unsigned flags(const struct S2* o) {
	const struct S2Machine* const m = &o->m;
	const struct Field* const f = &fields[o->model];
	unsigned flag = 0;
	if ((m->line >= f->efTop && m->line < f->window) || (m->line >= f->efBottom && m->line < f->windowEnd)) flag |= 1;
	flag |= (unsigned) (o->keys[0] & S2_KEYS) >> m->keyLatch << 2 & 4;
	flag |= (unsigned) (o->keys[1] & S2_KEYS) >> m->keyLatch << 3 & 8;
	return flag;
}

#define CDP1802_NAME(x) s2Cpu##x
#define CDP1802_BUS struct S2
#define CDP1802_READ(m, a) busRead(m, a)
#define CDP1802_WRITE(m, a, v) busWrite(m, a, v)
#define CDP1802_IN(m, n) portIn(m, n)
#define CDP1802_OUT(m, n, v) portOut(m, n, v)
#define CDP1802_EF(m) flags(m)
#define CDP1802_Q(m, q) setTone(m, q)
#include "cdp1802/cdp1802.inc"

// --- The 1861 and the 1864
//
// The functions below take the console as a constant (s2RunFrame calls one copy of the loop for each),
// so that each console's field is folded into its own loop.

// One machine cycle, the 1802 in state. A line of the window starts black (on the MPT-02 the
// background's colour). The requests for the end of the cycle: INT through the two lines before the
// window, DMA-OUT through counts 2-9 of the window's lines, both only while the display is on. At a
// line's first count (its horizontal sync) the 1861 or 1864 looks for an execute cycle; seeing any other
// it skips its next count, so the line is 13 cycles and DMA-OUT comes a cycle sooner, which puts an 1802
// that had fallen out of step back into it at once (in the window as well, where a skip at the line's
// end would leave every burst a cycle late).
static inline __attribute__((always_inline)) void tick(struct S2* o, unsigned state, unsigned model) {
	struct S2Machine* const m = &o->m;
	const struct Field* const f = &fields[model];
	if (m->lineCycle == 0 && m->line >= f->window && m->line < f->windowEnd) {
		memset(o->picture + (m->line - f->window) * S2_WIDTH, model == S2_MPT02 ? backdrops[m->background] : 0, S2_WIDTH);
	}
	unsigned requests = 0;
	if (m->display) {
		if (m->line >= f->intLine && m->line < f->window) requests |= REQ_INT;
		if (m->line >= f->window && m->line < f->windowEnd && m->lineCycle >= DMA_FROM && m->lineCycle < DMA_FROM + DMA_BYTES) {
			requests |= REQ_DMA;
		}
	}
	m->requests = (uint8_t) requests;
	m->clock++;
	if (m->lineCycle == 0 && state != STATE_EXECUTE) {
		m->lineCycle = 2;
	} else if (++m->lineCycle >= S2_LINE) {
		m->lineCycle = 0;
		if (++m->line >= f->lines) {
			m->line = 0;
			o->fieldDone = true;
		}
	}
}

// A DMA-out cycle: the 1861 or 1864 takes the byte and shifts it out over the next eight clocks, high bit
// first, as the dots of the window at its count's place in the line (a burst a cycle late is a byte to
// the right and loses its last byte). On the MPT-02 the byte's 1 dots take the colour of its cell in the
// colour RAM, latched with it (white until CON has been low), and its 0 dots the background's. On the
// Visicom each dot's colour is its bit in the two planes' bytes at the byte's address's low eight bits,
// and the byte itself isn't seen.
static inline __attribute__((always_inline)) void dmaOut(struct S2* o, unsigned model) {
	struct S2Machine* const m = &o->m;
	const struct Field* const f = &fields[model];
	unsigned const line = m->line, at = m->lineCycle, a = m->cpu.r[0];
	uint8_t const v = s2CpuDmaOut(o, &m->cpu);
	if (m->display && line >= f->window && line < f->windowEnd && at > DMA_FROM && at <= DMA_FROM + DMA_BYTES) {
		uint8_t* const p = o->picture + (line - f->window) * S2_WIDTH + (at - DMA_FROM - 1) * 8;
		if (model == S2_MPT02) {
			uint8_t const ink = m->colorOn ? m->color[(a & 0xE0) >> 2 | (a & 7)] & 7 : 7, paper = backdrops[m->background];
			for (int x = 0; x < 8; x++) {
				p[x] = (v >> (7 - x) & 1) ? ink : paper;
			}
		} else if (model == S2_VISICOM) {
			unsigned const low = m->color[a & 0xFF], high = m->color[0x100 | (a & 0xFF)];
			for (int x = 0; x < 8; x++) {
				p[x] = (uint8_t) ((high >> (7 - x) & 1) << 1 | (low >> (7 - x) & 1));
			}
		} else {
			for (int x = 0; x < 8; x++) {
				p[x] = v >> (7 - x) & 1;
			}
		}
	}
	tick(o, STATE_DMA, model);
}

// One instruction (or an idle or initialization cycle): its fetch cycle goes to the 1861 first, so that
// what the instruction does in its execute cycle (INP 1, Q, EF1) sees the 1861 there
static inline __attribute__((always_inline)) void step(struct S2* o, unsigned model) {
	struct S2Machine* const m = &o->m;
	if (m->cpu.mode == CDP1802_IDLE || m->cpu.mode == CDP1802_RESET) {
		tick(o, STATE_EXECUTE, model);
		(void) s2CpuStep(o, &m->cpu);
		return;
	}
	tick(o, STATE_FETCH, model);
	int const cycles = s2CpuStep(o, &m->cpu);
	for (int i = 1; i < cycles; i++) {
		tick(o, STATE_EXECUTE, model);
	}
}

// --- Running

// The 1802 until the 1861 or 1864 finishes its field, as cdp1802.inc's loop: a DMA-out cycle if it asked
// in the cycle just run, else the interrupt cycle if it asked and IE is set, else the next instruction.
// The frame ends after whatever was running when the field ended.
static inline __attribute__((always_inline)) void runField(struct S2* o, unsigned model) {
	struct S2Machine* const m = &o->m;
	while (!o->fieldDone) {
		if (m->requests & REQ_DMA) {
			dmaOut(o, model);
		} else if ((m->requests & REQ_INT) && s2CpuInterrupt(o, &m->cpu)) {
			tick(o, STATE_INTERRUPT, model);
		} else {
			step(o, model);
		}
	}
}

void s2RunFrame(struct S2* o) {
	struct S2Machine* const m = &o->m;
	o->soundFrames = 0;
	o->fieldDone = false;
	if (o->model == S2_MPT02) {
		runField(o, S2_MPT02);
	} else if (o->model == S2_VISICOM) {
		runField(o, S2_VISICOM);
	} else {
		runField(o, S2_STUDIO2);
	}
	int32_t const clocks = m->clock * S2_CYCLE;
	runSound(o, clocks);
	m->soundPos -= clocks;
	m->soundAt -= clocks;
	m->clock = 0;
	m->frame++;
}

// --- Loading, power and states

// The cartridge's 512-byte blocks (bit 0 0400, bit 1 0600, bit 2 0C00-0FFF) from an .ST2 file: a 256-byte
// header ("RCA2", its blocks counting itself at byte 4, the page each block after it goes to from byte
// 64), then the blocks. Pages 4-7 and C-F are the cartridge's; others are skipped, as MAME skips pages
// under 4. False if it isn't one.
static bool loadSt2(struct S2* o, const uint8_t* file, size_t size, unsigned* blocks) {
	if (size < 0x200 || memcmp(file, "RCA2", 4)) return false;
	unsigned const count = file[4];
	if (count < 2 || count > 11 || size < (size_t) count << 8) return false;
	for (unsigned i = 0; i + 1 < count; i++) {
		unsigned const page = file[64 + i];
		if ((page >= 4 && page < 8) || (page >= 0xC && page < 0x10)) {
			memcpy(o->cart + ((page << 8) - 0x400), file + ((size_t) (i + 1) << 8), 0x100);
			*blocks |= page >= 0xC ? 4u : page >= 6 ? 2u : 1u;
		}
	}
	return *blocks != 0;
}

// What each 256 bytes of the address space reads and where writes there go. The Studio II and the
// MPT-02 decode 12 address bits (a CD4042 or a CDP1858 latches A8-A11 alone), so their 4K repeats
// through the 64K. The Studio II: the BIOS at 0000-03FF; the built-in games or the cartridge at
// 0400-07FF (all of it, so a 512-byte one leaves 0600-07FF with nothing); the RAM at 0800-09FF and again
// at 0C00-0DFF (its select ignores A10 but not A9), unless a cartridge has 0C00-0FFF; nothing elsewhere.
// The MPT-02 the same but for 0C00-0FFF, the rest of its built-in games (87201) unless a cartridge has
// that area, and the colour RAM at 0B00-0B3F (busWrite); Hanimex's has no built-in games. The Visicom,
// with nothing repeating: the BIOS at 0000-07FF, the cartridge at 0800-0FFF, the RAM at 1000-10FF and the
// colour planes at 1100-11FF and 1300-13FF.
static void mapPages(struct S2* o, unsigned blocks, bool builtIn) {
	struct S2Machine* const m = &o->m;
	memset(o->reads, 0, sizeof o->reads);
	memset(o->writes, 0, sizeof o->writes);
	if (o->model == S2_VISICOM) {
		for (unsigned p = 0; p < 16; p++) {
			o->reads[p] = p < 8 ? o->bios + (p << 8) : o->hasCart ? o->cart + ((p - 8) << 8) : NULL;
		}
		o->reads[0x10] = o->writes[0x10] = m->ram;
		o->reads[0x11] = o->writes[0x11] = m->color;
		o->reads[0x13] = o->writes[0x13] = m->color + 0x100;
		return;
	}
	for (unsigned p = 0; p < 256; p++) {
		unsigned const q = p & 15;
		const uint8_t* read = NULL;
		uint8_t* write = NULL;
		if (q < 4) {
			read = o->bios + (q << 8);
		} else if (q < 8) {
			read = o->hasCart ? (q < 6 || (blocks & 2) ? o->cart + ((q - 4) << 8) : NULL) : builtIn ? o->bios + (q << 8) : NULL;
		} else if (q < 10) {
			read = write = m->ram + ((q - 8) << 8);
		} else if (q >= 12 && (blocks & 4)) {
			read = o->cart + ((q - 4) << 8);
		} else if (q >= 12 && o->model == S2_STUDIO2) {
			read = write = q < 14 ? m->ram + ((q - 12) << 8) : NULL;
		} else if (q >= 12 && builtIn) {
			read = o->bios + 0x800 + ((q - 12) << 8);
		}
		o->reads[p] = read;
		o->writes[p] = write;
	}
}

bool s2Load(struct S2* o, unsigned model, const uint8_t* bios, size_t biosSize, const uint8_t* cart, size_t size) {
	bool const fits = model == S2_MPT02 ? biosSize == 0xC00 || biosSize == 0x400 : model <= S2_VISICOM && biosSize == 0x800;
	if (!bios || !fits) return false;
	s2Unload(o);
	unsigned blocks = 0;
	if (cart && size && model == S2_VISICOM) {
		if (size > 0x800 || (size >= 4 && !memcmp(cart, "RCA2", 4))) return false;
		memset(o->cart, OPEN_BUS, 0x800);
		memcpy(o->cart, cart, size);
		blocks = 1;
	} else if (cart && size) {
		if (size >= 4 && !memcmp(cart, "RCA2", 4)) {
			if (!loadSt2(o, cart, size, &blocks)) return false;
		} else if (size <= 0x400) {
			memcpy(o->cart, cart, size);
			blocks = size > 0x200 ? 3 : 1;
		} else if (size == 0x800) {
			memcpy(o->cart, cart, 0x400);
			memcpy(o->cart + 0x800, cart + 0x400, 0x400);
			blocks = 7;
		} else {
			return false;
		}
	}
	o->model = (uint8_t) model;
	memcpy(o->bios, bios, biosSize);
	o->hasCart = blocks != 0;
	// A cartridge takes the built-in games' place (all of 0400-07FF) and, with a ROM at 0C00, turns off
	// what was there
	mapPages(o, blocks, model != S2_MPT02 || biosSize == 0xC00);
	return true;
}

void s2Unload(struct S2* o) {
	memset(o->cart, 0, sizeof o->cart);
	memset(o->reads, 0, sizeof o->reads);
	memset(o->writes, 0, sizeof o->writes);
	o->hasCart = false;
}

// The CLEAR key: the 1861's RESET (the 1864's CLEAR IN), whose CLEAR output resets the 1802. The
// display chip's counters start a field again and its display goes off; the 1802 has Q reset and IE set,
// and its initialization cycle to come. The 1864 also turns colour off, makes the background blue, and
// loads its tone latch with 35h and starts its counter afresh. The keypads' latch and the RAM keep what
// they had.
void s2Reset(struct S2* o) {
	struct S2Machine* const m = &o->m;
	s2CpuReset(o, &m->cpu);
	m->display = 0;
	m->requests = 0;
	m->line = 0;
	m->lineCycle = 0;
	m->colorOn = 0;
	m->background = 0;
	m->toneLatch = TONE_RESET;
	m->toneOut = 0;
	m->toneLeft = 4 * (TONE_RESET + 1);
}

void s2Power(struct S2* o) {
	struct S2Machine* const m = &o->m;
	memset(m, 0, sizeof *m);
	if (o->randomRam) {
		// The 512 bytes (the Visicom's 256), and the colour RAM: the MPT-02's 64 cells of three bits, or
		// the Visicom's two planes
		ramFillBytes(m->ram, o->model == S2_VISICOM ? 0x100 : sizeof m->ram, 0xFF, RAMFILL_MAIN);
		if (o->model == S2_MPT02) ramFillBytes(m->color, 0x40, 0x07, RAMFILL_COLOUR);
		if (o->model == S2_VISICOM) ramFillBytes(m->color, sizeof m->color, 0xFF, RAMFILL_COLOUR);
	}
	memset(o->picture, 0, sizeof o->picture);
	m->model = o->model;
	m->soundAt = S2_SOUND_TICK;
	s2Reset(o);
}

size_t s2StateSize(void) {
	return sizeof stateMagic + sizeof(struct S2Machine);
}

void s2SaveState(const struct S2* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool s2LoadState(struct S2* o, const uint8_t* in, size_t size) {
	if (size < s2StateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	// Another console's state (the same cartridge on the other console) isn't taken
	if (in[sizeof stateMagic + offsetof(struct S2Machine, model)] != o->model) return false;
	struct S2Machine* const m = &o->m;
	struct Beeper const b = beepers[o->model];
	int32_t const lines = fields[o->model].lines;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	s2CpuLoaded(&m->cpu);
	// Keep a crafted state's values in range
	m->keyLatch &= 15;
	m->display = m->display != 0;
	m->unused = 0;
	if (m->lineCycle >= S2_LINE) m->lineCycle = 0;
	if (m->line >= lines) m->line = 0;
	m->requests &= REQ_INT | REQ_DMA;
	m->tone = m->cpu.q;
	if (m->clock < 0 || m->clock > S2_LINE * lines + 2) m->clock = 0;
	if (m->phase < 0 || m->phase >= b.modulus) m->phase = 0;
	if (m->soundPos < 0 || m->soundPos > m->clock * S2_CYCLE) m->soundPos = m->clock * S2_CYCLE;
	if (m->soundAt <= m->soundPos || m->soundAt > m->soundPos + S2_SOUND_TICK) {
		m->soundAt = m->soundPos + S2_SOUND_TICK;
		m->soundSum = 0;
	}
	if (m->soundSum > S2_SOUND_TICK * b.step || m->soundSum < -S2_SOUND_TICK * b.step) m->soundSum = 0;
	m->colorOn = m->colorOn != 0;
	m->background &= 3;
	m->toneOut = m->toneOut != 0;
	if (!m->toneLeft || m->toneLeft > 4 * 256) m->toneLeft = (uint16_t) (4 * (m->toneLatch + 1));
	return true;
}

// --- Notes
//
// Where the data sheet and MAME disagree, or where neither says and a choice was made:
//
//  1. The clock: the data sheet's 1.76064 MHz (60 fields a second exactly). MAME runs the console at
//     1.76 MHz, noting that its clock comes from an oscillator circuit rather than a crystal.
//  2. The address space. The CD4042 latches A8-A11 alone, so the console decodes 12 address bits and its
//     4K repeats through the 64K. MAME puts the RAM at every 400h with A9 low through the whole 64K and
//     the ROMs at 0000-07FF only. No set in the list was seen to go past 0FFF here (two do on the
//     MPT-02, note 26).
//  3. Under a cartridge with a ROM at 0C00 the RAM at 0C00-0DFF is off for writes as well as reads;
//     MAME's writes there still reach the RAM. No set writes there.
//  4. A 512-byte cartridge leaves 0600-07FF to the open bus (FF); MAME reads its buffer's zeros there.
//     The one set that reads 0600 does so only in the interpreter's look at a 1-byte instruction's
//     second byte, which that instruction ignores.
//  5. What nothing drives reads FF, as MAME has it; so does INP 1. Writes to 0A00-0BFF (where the
//     MPT-02's colour RAM is, which some sets write) go nowhere, as in MAME.
//  6. DISP OFF isn't connected, as in MAME; the BIOS never turns the display off.
//  7. The sync check. The data sheet says the 1861 skips one of a line's 14 cycles when it doesn't see
//     an execute cycle at horizontal sync, but not which; here it is the next one, so that line's DMA-OUT
//     comes a cycle sooner. The data sheet ties the DMA requests to the state at sync time and has the
//     check restore sync "in case it is later lost"; a skip at the line's end would leave a program that
//     fell out of step a byte short in every line of the window. RCA's patent for the design (US
//     4,270,125) agrees: its line counter reloads one short when the check fails, which takes the count
//     out between sync and the DMA request. MAME (until recently) and Emma 02 don't check: their lines
//     are always 14 cycles.
//  8. DMA-OUT is asserted through counts 2-9 of each line of the window (the data sheet's "third machine
//     cycle ... for 8 cycles"), so a burst held up by an instruction still running is a byte short and a
//     byte to the right: the data sheet's jitter. MAME runs DMA-OUT from a timer started at reset (2
//     cycles, then 8 on and 6 off) that isn't tied to the lines, and draws each byte where its beam is.
//  9. A line of the window starts black and gets its burst's bytes; a line with no burst is black. MAME
//     leaves its bitmap's old contents there.
// 10. INT is asserted from the sync of line 78 to the window; EFX over lines 76-79 and 204-207 whether
//     the display is on or not; both as MAME. The text gives vertical sync six lines, Fig. 4 sixteen;
//     Fig. 4's layout is used, and with it an interrupt cycle at count 1 of line 78 is the text's 29
//     cycles before the first burst. An interrupt taken late (a 3-cycle instruction running at line 78's
//     sync, as some homebrew sets have in their main loops) brings the first burst before the BIOS sets
//     R0, as the data sheet warns: the BIOS's routine has no cycle to spare. Whichever count the check
//     drops gives that frame, as lines 78 and 79 carry no DMA. No report of those sets on a real console
//     says whether they flash; Emma 02 takes the interrupt at a fixed count, so they don't there.
// 11. The text names SC0 and SC1 the other way round from the 1802 and Fig. 2 (it would have the 1861
//     look for a DMA cycle at sync and an execute cycle in the burst); Fig. 2 and the 1802's codes are
//     used, as the earlier sheet in RCA's 1978 VIP manual has them (CONTROL A to SC0 and B to SC1, an
//     execute cycle at sync). Its "6 cycles following the DMAO assertion" is taken to be the 8 it loads
//     bytes in.
// 12. CLEAR resets the 1861 as well as the 1802: here that restarts its count at line 0 with the display
//     off; MAME turns the display off and re-arms its timers against a screen that keeps running.
// 13. RAM is clear at power (static RAM would hold anything), as in MAME.
// 14. The beeper is a 555 (MAME's board notes) whose parts aren't in anything at hand; MAME's 300 Hz is
//     used, as a square wave of even halves, starting a period afresh whenever Q switches it on, with
//     nothing filtering it.
// 15. .ST2 files: pages 4-7 and C-F are loaded and others skipped (MAME skips those under 4 and would
//     write those above F past its 3K); any page in C-F maps 0C00-0FFF, where MAME maps it for page C
//     alone. Raw images go up to 1K, or 2K for the list's sets with a 0C00 area (MAME takes 1K).
// 16. Keypad latch values 10-15 choose no key, so EF3 and EF4 read no key held, as in MAME.
// 17. A frame ends with the instruction running when the 1861 wraps from line 261 to 0: 3668 cycles
//     give or take two (fewer for lines of 13); what runs over is carried into the next.
//
// The MPT-02 (the CDP1864C data sheet, and MAME's mpt02 for the board):
//
// 18. The window. The data sheet's Fig. 4 isn't drawn to scale (it puts the 192 lines of the window at
//     about lines 96-260 of 312). Its vertical blanking is the first 20 lines (vertical sync the first 4
//     of them) and the last 4, 24 in all as Fig. 6 has it; the window here is centred in the 288 lines
//     between, lines 68-259, which puts its end where Fig. 4 draws it. INT is lines 66-67 and EF 64-67 and
//     256-259, where the text puts them against the window. MAME starts the window at line 60, marked
//     "???".
// 19. The 1864's sync check and DMA are the 1861's (notes 7, 8 and 11): Fig. 4 draws the same line, S1 S0
//     S1, eight S2, S0 S1 S0, the text gives the same check for an execute cycle at horizontal sync (and
//     the 1802's codes for it, SC0 high and SC1 low), and its "6 machine cycles" of DMA-OUT are taken to
//     be the eight Fig. 4 draws. The interrupt routine has its 29 cycles to the first burst, as on the
//     Studio II.
// 20. Its commands. N1 isn't connected, so 63 and 6B act as 61 and 69, and 66 and 6E as 64 and 6C; 65,
//     67, 6D and 6F (N2 and N0 together) are the truth table's illegal command and do nothing. 61 both
//     steps the background colour and turns the requests on (the table's two rows for it), 69 turns them
//     on, 6C off; 62 stays the keypads' latch. MAME decodes ports 1 and 4 alone, and its INP 4 likewise
//     drops INT and DMA-OUT. INT and DMA-OUT are asked only while the requests are on; EF runs whatever
//     they are, as the 1861's EFX.
// 21. Colour. The 1864 shows a 1 dot white until its CON input has gone low since reset; after that, in
//     the colour its RDATA, BDATA and GDATA inputs gave as it latched the byte. The data sheet's typical
//     system wires CON to the colour RAM's gated write strobe, and so it is here: colour comes on with the
//     first write to 0B00-0B3F. The BIOS doesn't write the colour RAM as it starts (two sets have one of
//     its routines do it for them); the built-in games do as they start, and so do the sets that know the
//     colour console (11 of the 36 in MAME's list), some only once a game is chosen; the rest show white
//     dots on the blue background throughout. MAME instead takes CON low at every DMA byte (marked as a
//     hack), so there those sets show their dots in the colour of the colour RAM as power left it: 0,
//     black, as MAME clears its RAM. How the board wires CON isn't known, and nothing at hand says how
//     those sets look on a real console.
// 22. The colour RAM, as MAME wires it: 64 cells at 0B00-0B3F written from the bus's low three bits
//     (red, blue, green), and each DMA byte at address a taking cell (a & E0h) / 4 + (a & 7): a cell is a
//     byte (eight dots) across by four rows down of the 64 by 32 dot picture the BIOS shows, 8 by 8 cells.
//     The data sheet's typical system feeds the colour RAM's outputs to the 1864 alone (Fig. 1), so a read
//     of it gets the open bus here; MAME reads it back. One set reads those addresses (at FB00, through the
//     4K's repeat) without having written them, and gets FF here as on the Studio II; MAME, whose MPT-02
//     map doesn't repeat, gives it 00 there (note 26).
// 23. The palette. The 1864's RED, GREEN and BLUE are logic outputs, so a dot is each gun full on or off.
//     BCKGND dims the background: through MAME's resistors for the board (red and green 4.7K, blue 8.2K,
//     BCKGND 22K), each gun of the background is at 22/(22 + R) of full, red and green 210 and blue 186;
//     MAME scales those back up to full.
// 24. The background is blue after reset (the data sheet's "initial default"; MAME keeps whatever it had)
//     and steps blue, black, green, red. The window shows it wherever no 1 dot is, a line without a burst
//     and the whole window while the requests are off included; MAME's screen is black while they're off.
// 25. The sound. MAME's boards for the MPT-02 and the 9016 show no 555, so the 1864's tone generator is
//     the sound, its AOE wired to Q: TPB (once a machine cycle) through a divide-by-4, the counter dividing
//     by the latch plus 1, and the output flip-flop, 27,343.75 / (latch + 1) Hz; held low while Q is clear,
//     the counter running on. Reset loads 35h (506 Hz) and restarts the counter; a new latch takes effect
//     at the counter's next reload. MAME plays its 300 Hz beeper on Q (a stand-in, as on the Studio II)
//     and leaves the 1864's AOE unwired; its AOE also reloads 35h when it goes low, which the data sheet
//     gives only for reset.
// 26. The memory, MAME's map: 86676 at 0000, 86677b (built-in games, a cartridge's place) at 0400, RAM
//     at 0800-09FF, the colour RAM at 0B00-0B3F, 87201 (the rest of the built-in games) at 0C00 unless a
//     cartridge has a ROM there. The board latches A8-A11 with a CDP1858 as the Studio II does with its
//     CD4042, so the 4K repeats through the 64K here as there; MAME maps the 4K once. What nothing drives
//     reads FF, as on the Studio II, where MAME's MPT-02 map reads 00 (its Studio II map reads FF); two
//     sets read such places, 0A00-0BFF directly or through the repeat. Hanimex's console has 86676 alone
//     (it came with a cartridge of the built-in games), so 0400-07FF and 0C00-0FFF read the open bus
//     without one.
// 27. Its clock is the 1864's 1.75 MHz crystal, the 1802's too: 312 lines of 14 cycles (INTERLACE low, as
//     MAME ties it), 50.08 fields a second as the data sheet gives.
//
// The Visicom (MAME's notes and map; no document of Toshiba's):
//
// 28. MAME measured the Visicom's 1861 at 60.4533 Hz vertical and 15.8387 kHz horizontal sync, which is
//     262 lines of 113 clocks of the 1.79 MHz; the 1861's line is 112 (14 cycles of 8), as kept here, so
//     its fields come 60.99 a second. Nothing says where a 113th clock would go.
// 29. The memory, with nothing repeating (MAME's map; what latches the address isn't known): the BIOS at
//     0000-07FF, a cartridge at 0800-0FFF, RAM at 1000-10FF, the colour planes at 1100-11FF and
//     1300-13FF. What nothing drives reads FF as on the Studio II, where MAME's Visicom reads 00; no set
//     reads there. The BIOS's clear at power sweeps 1200-12FF as well, where the writes go nowhere.
// 30. OUT 1 (a write, not the Studio II's INP 1) is DISP ON, OUT 2 the keypads' latch, EF3 and EF4 the
//     keypads, Q the beeper: MAME's 300 Hz square wave, as on the Studio II, its board's sound parts not
//     being known.
// 31. The picture: each DMA byte's dots take their colours from the two planes' bytes at the low eight bits
//     of its address (plane 1 the high bit of the colour), the byte itself unseen, as MAME draws it;
//     MAME's palette (004000, AFDFE4, B9C42F, EF454A). A line without a burst is colour 0, as MAME clears
//     its screen to it.
