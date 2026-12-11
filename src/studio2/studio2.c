/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "studio2.h"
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
static const char stateMagic[8] = { 'A', 'R', 'Q', 'S', 'T', '2', 'S', '1' };

_Static_assert(sizeof(struct S2Machine) == 584, "struct S2Machine has padding");

// What each 512 bytes of the address space reads (struct S2's map)
enum { MAP_NONE, MAP_BIOS, MAP_CART, MAP_RAM };
// What the bus reads when nothing drives it (as MAME has it)
enum { OPEN_BUS = 0xFF };
// The 1861's field: its INT request two lines before the window, its EFX output four lines before the
// window and over the window's last four, and the window (Fig. 4: 16 lines of vertical sync, 60, then the
// 4 with EFX, the 128 of the window and 54 more). In each line of the window DMA-OUT is asserted from the
// third cycle (2) for eight cycles, so the eight DMA-out cycles are cycles 3-10 when the 1802 is in step.
enum { EFX_TOP = 76, INT_LINE = 78, WINDOW = 80, EFX_BOTTOM = 204, WINDOW_END = 208 };
enum { DMA_FROM = 2, DMA_BYTES = 8 };
enum { REQ_INT = 1, REQ_DMA = 2 };
// The 1802's state code in a cycle (SC1, SC0): fetch, execute, DMA, interrupt
enum { STATE_FETCH, STATE_EXECUTE, STATE_DMA, STATE_INTERRUPT };
// The beeper's level
enum { TONE_LEVEL = 0x2000 };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

double s2Fps(void) {
	return (double) S2_CLOCK / (S2_CYCLE * S2_LINE * S2_LINES);
}

double s2SoundHz(void) {
	return (double) S2_CLOCK / S2_SOUND_TICK;
}

bool s2Knows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

// --- The sound

// The time a square wave of S2_CLOCK units a period (high for the first half) is high from phase 0 to x
static int64_t highTime(int64_t x) {
	int64_t const half = S2_CLOCK / 2, r = x % S2_CLOCK;
	return x / S2_CLOCK * half + (r < half ? r : half);
}

// Works the sound out to clock `to` of the frame (in clocks): while Q is set the oscillator's square
// wave, else silence, each sample its average over the sample's 40 clocks
static void runSound(struct S2* o, int32_t to) {
	struct S2Machine* const m = &o->m;
	while (m->soundPos < to) {
		int32_t const end = to < m->soundAt ? to : m->soundAt;
		if (m->tone) {
			int64_t const from = m->phase, until = from + (int64_t) (end - m->soundPos) * S2_TONE;
			m->soundSum += (int32_t) (2 * (highTime(until) - highTime(from)) - (until - from));
			m->phase = (int32_t) (until % S2_CLOCK);
		}
		m->soundPos = end;
		if (end == m->soundAt) {
			if (o->soundFrames < S2_SOUND_MAX) {
				int16_t const s = (int16_t) ((int64_t) m->soundSum * TONE_LEVEL / (S2_SOUND_TICK * S2_TONE));
				o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = s;
				o->soundFrames++;
			}
			m->soundSum = 0;
			m->soundAt += S2_SOUND_TICK;
		}
	}
}

// Q switches the beeper's oscillator (a 555) on and off; switched on, it starts a period afresh
static void setTone(struct S2* o, unsigned q) {
	struct S2Machine* const m = &o->m;
	runSound(o, m->clock * S2_CYCLE);
	if (q && !m->tone) m->phase = 0;
	m->tone = (uint8_t) (q != 0);
}

// --- The bus

// The 1802's address in the console's 4K (the CD4042 latches A8-A11 alone, so the 4K repeats through the
// 64K): the BIOS at 0000-03FF; the built-in games or the cartridge at 0400-07FF; the RAM at 0800-09FF and
// again at 0C00-0DFF (its select ignores A10 but not A9), unless a cartridge has 0C00-0FFF; nothing
// elsewhere
static inline uint8_t busRead(const struct S2* o, unsigned a) {
	switch (o->map[a >> 9 & 7]) {
	case MAP_BIOS:
		return o->bios[a & 0x7FF];
	case MAP_CART:
		return o->cart[(a & 0xFFF) - 0x400];
	case MAP_RAM:
		return o->m.ram[a & 0x1FF];
	default:
		return OPEN_BUS;
	}
}

static inline void busWrite(struct S2* o, unsigned a, uint8_t v) {
	if (o->map[a >> 9 & 7] == MAP_RAM) o->m.ram[a & 0x1FF] = v;
}

// INP 1 is the 1861's DISP ON (nothing drives the bus); no other port is there
static uint8_t portIn(struct S2* o, unsigned n) {
	if (n == 1) o->m.display = 1;
	return OPEN_BUS;
}

// OUT 2 latches the key the keypads report on EF3 and EF4 (the CD4515's four bits)
static void portOut(struct S2* o, unsigned n, uint8_t v) {
	if (n == 2) o->m.keyLatch = v & 15;
}

// EF1 the 1861's EFX (in the line of the cycle the 1802 is in), EF3 and EF4 the latched key of keypads A
// and B (a held key pulls its line low, which is a 1 here); EF2 isn't connected
static unsigned flags(const struct S2* o) {
	const struct S2Machine* const m = &o->m;
	unsigned f = 0;
	if ((m->line >= EFX_TOP && m->line < WINDOW) || (m->line >= EFX_BOTTOM && m->line < WINDOW_END)) f |= 1;
	f |= (unsigned) (o->keys[0] & S2_KEYS) >> m->keyLatch << 2 & 4;
	f |= (unsigned) (o->keys[1] & S2_KEYS) >> m->keyLatch << 3 & 8;
	return f;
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

// --- The 1861

// One machine cycle, the 1802 in state. A line of the window starts black. The requests for the end of
// the cycle: INT through the two lines before the window, DMA-OUT through counts 2-9 of the window's
// lines, both only while the display is on. At a line's first count (its horizontal sync) the 1861 looks
// for an execute cycle; seeing any other it skips its next count, so the line is 13 cycles and DMA-OUT
// comes a cycle sooner, which puts an 1802 that had fallen out of step back into it at once (in the
// window as well, where a skip at the line's end would leave every burst a cycle late).
static void tick(struct S2* o, unsigned state) {
	struct S2Machine* const m = &o->m;
	if (m->lineCycle == 0 && m->line >= WINDOW && m->line < WINDOW_END) {
		memset(o->picture + (m->line - WINDOW) * S2_WIDTH, 0, S2_WIDTH);
	}
	unsigned requests = 0;
	if (m->display) {
		if (m->line >= INT_LINE && m->line < WINDOW) requests |= REQ_INT;
		if (m->line >= WINDOW && m->line < WINDOW_END && m->lineCycle >= DMA_FROM && m->lineCycle < DMA_FROM + DMA_BYTES) {
			requests |= REQ_DMA;
		}
	}
	m->requests = (uint8_t) requests;
	m->clock++;
	if (m->lineCycle == 0 && state != STATE_EXECUTE) {
		m->lineCycle = 2;
	} else if (++m->lineCycle >= S2_LINE) {
		m->lineCycle = 0;
		if (++m->line >= S2_LINES) {
			m->line = 0;
			o->fieldDone = true;
		}
	}
}

// A DMA-out cycle: the 1861 takes the byte and shifts it out over the next eight clocks, high bit first,
// as the dots of the window at its count's place in the line (a burst a cycle late is a byte to the
// right and loses its last byte)
static void dmaOut(struct S2* o) {
	struct S2Machine* const m = &o->m;
	unsigned const line = m->line, at = m->lineCycle;
	uint8_t const v = s2CpuDmaOut(o, &m->cpu);
	if (m->display && line >= WINDOW && line < WINDOW_END && at > DMA_FROM && at <= DMA_FROM + DMA_BYTES) {
		uint8_t* const p = o->picture + (line - WINDOW) * S2_WIDTH + (at - DMA_FROM - 1) * 8;
		for (int x = 0; x < 8; x++) {
			p[x] = v >> (7 - x) & 1;
		}
	}
	tick(o, STATE_DMA);
}

// One instruction (or an idle or initialization cycle): its fetch cycle goes to the 1861 first, so that
// what the instruction does in its execute cycle (INP 1, Q, EF1) sees the 1861 there
static void step(struct S2* o) {
	struct S2Machine* const m = &o->m;
	if (m->cpu.mode == CDP1802_IDLE || m->cpu.mode == CDP1802_RESET) {
		tick(o, STATE_EXECUTE);
		(void) s2CpuStep(o, &m->cpu);
		return;
	}
	tick(o, STATE_FETCH);
	int const cycles = s2CpuStep(o, &m->cpu);
	for (int i = 1; i < cycles; i++) {
		tick(o, STATE_EXECUTE);
	}
}

// --- Running

// The 1802 until the 1861 finishes its field, as cdp1802.inc's loop: a DMA-out cycle if the 1861 asked
// in the cycle just run, else the interrupt cycle if it asked and IE is set, else the next instruction.
// The frame ends after whatever was running when the field ended.
void s2RunFrame(struct S2* o) {
	struct S2Machine* const m = &o->m;
	o->soundFrames = 0;
	o->fieldDone = false;
	while (!o->fieldDone) {
		if (m->requests & REQ_DMA) {
			dmaOut(o);
		} else if ((m->requests & REQ_INT) && s2CpuInterrupt(o, &m->cpu)) {
			tick(o, STATE_INTERRUPT);
		} else {
			step(o);
		}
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

bool s2Load(struct S2* o, const uint8_t* bios, const uint8_t* cart, size_t size) {
	if (!bios) return false;
	s2Unload(o);
	unsigned blocks = 0;
	if (cart && size) {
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
	memcpy(o->bios, bios, sizeof o->bios);
	o->hasCart = blocks != 0;
	// A cartridge takes the built-in games' place (all of 0400-07FF, so a 512-byte one leaves 0600-07FF
	// with nothing) and, with a ROM at 0C00, turns the RAM there off
	o->map[0] = o->map[1] = MAP_BIOS;
	o->map[2] = o->hasCart ? MAP_CART : MAP_BIOS;
	o->map[3] = !o->hasCart ? MAP_BIOS : (blocks & 2) ? MAP_CART : MAP_NONE;
	o->map[4] = MAP_RAM;
	o->map[5] = MAP_NONE;
	o->map[6] = (blocks & 4) ? MAP_CART : MAP_RAM;
	o->map[7] = (blocks & 4) ? MAP_CART : MAP_NONE;
	return true;
}

void s2Unload(struct S2* o) {
	memset(o->cart, 0, sizeof o->cart);
	memset(o->map, MAP_NONE, sizeof o->map);
	o->hasCart = false;
}

// The CLEAR key: the 1861's RESET, whose CLEAR output resets the 1802. The 1861's counters start a
// field again and its display goes off; the 1802 has Q reset and IE set, and its initialization cycle
// to come. The keypads' latch and the RAM keep what they had.
void s2Reset(struct S2* o) {
	struct S2Machine* const m = &o->m;
	s2CpuReset(o, &m->cpu);
	m->display = 0;
	m->requests = 0;
	m->line = 0;
	m->lineCycle = 0;
}

void s2Power(struct S2* o) {
	struct S2Machine* const m = &o->m;
	memset(m, 0, sizeof *m);
	memset(o->picture, 0, sizeof o->picture);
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
	struct S2Machine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	s2CpuLoaded(&m->cpu);
	// Keep a crafted state's values in range
	m->keyLatch &= 15;
	m->display = m->display != 0;
	m->unused = 0;
	if (m->lineCycle >= S2_LINE) m->lineCycle = 0;
	if (m->line >= S2_LINES) m->line = 0;
	m->requests &= REQ_INT | REQ_DMA;
	m->tone = m->cpu.q;
	if (m->clock < 0 || m->clock > S2_LINE * S2_LINES + 2) m->clock = 0;
	if (m->phase < 0 || m->phase >= S2_CLOCK) m->phase = 0;
	if (m->soundPos < 0 || m->soundPos > m->clock * S2_CYCLE) m->soundPos = m->clock * S2_CYCLE;
	if (m->soundAt <= m->soundPos || m->soundAt > m->soundPos + S2_SOUND_TICK) {
		m->soundAt = m->soundPos + S2_SOUND_TICK;
		m->soundSum = 0;
	}
	if (m->soundSum > S2_SOUND_TICK * S2_TONE || m->soundSum < -S2_SOUND_TICK * S2_TONE) m->soundSum = 0;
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
//     the ROMs at 0000-07FF only. No set in the list goes past 0FFF.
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
