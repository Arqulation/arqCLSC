/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "astrocade.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The machine running, for the Z80's bus
static struct Astro* astro;

// The cartridges MAME 0.289's software list has (CRC-32s), but for those that need more than the console
// (a RAM expansion, the Blue RAM's I/O chip, a second cartridge swapped in, the burn-in tester's board or
// the switches of the 7-ROM cartridge), the dumps that don't run (a bad dump of 8K, a prototype put
// together from a printout, a prototype that's only the first 2K of its game, and two prototypes of one
// game that crash as their game starts, returning through a stack they never pushed: CRCs 20755476 and
// face3b05), the two that call the BIOS before they set their stack pointer (bc2b6fe3 and 88f56c4e: the
// call's return address goes where the Z80's stack pointer starts, FFFF, which only a RAM expansion
// fills) and the four tools (the system monitor, the machine language manager, the sound tool and the
// hardware tests): the games, the BASICs that need nothing more, the music and the demonstrations. The
// No-Intro set's are the same dumps (but for two bad ones and a few of its own).
static const uint32_t knownRoms[] = {
	0x007E70D5, 0x00B6FE88, 0x0709B022, 0x0B5298BC, 0x0BAC683F, 0x0FC97852, 0x1395B130, 0x1447F854,
	0x14E93A41, 0x14F36ABA, 0x15B1AFEA, 0x16326F8C, 0x16B77B44, 0x17363546, 0x18A2EB1E, 0x1EDEAE0E,
	0x1F8BC8BA, 0x2227F488, 0x2521A6EC, 0x274766CD, 0x286D4DD4, 0x28F9E502, 0x2A77B3FB, 0x2CC8CC3C,
	0x2CF68F93, 0x2D9D9EB0, 0x2FF0FBEF, 0x36A3D077, 0x37670F78, 0x3883484A, 0x3E9F4F0D, 0x3F431613,
	0x49ED3563, 0x4A229478, 0x4F372019, 0x4F5E93D5, 0x519CC707, 0x52964C1F, 0x53F75720, 0x565A644C,
	0x56D28B62, 0x5B946526, 0x5BE548CC, 0x5CB41426, 0x70514687, 0x72DD4512, 0x752D13FD, 0x757BAB8F,
	0x77BED6BA, 0x784B256A, 0x78D45A11, 0x79FE386B, 0x7B1B206A, 0x7B360D3F, 0x7B3B7B70, 0x7C2858DD,
	0x7D30312A, 0x7DE08D9A, 0x8612CC7A, 0x869B692E, 0x8A6ADBFE, 0x90E276AA, 0x9234DDF6, 0x960B6F86,
	0x994661A1, 0xA021735E, 0xA1C7E129, 0xA33CED19, 0xA4EDBA84, 0xA542F4B2, 0xA76828D0, 0xAF649678,
	0xB242EF84, 0xBA558EB7, 0xBAF0019D, 0xBF864C44, 0xC1FAF1BF, 0xCA3A67DD, 0xCC97A150, 0xCD57C485,
	0xCFF3A6CC, 0xD15CE025, 0xD54A74C8, 0xD75E9672, 0xDF6B2304, 0xE1C30EDE, 0xE3D723A0, 0xE4726657,
	0xE4D285E5, 0xF400E5D4, 0xF74385EE, 0xFC4BD27C, 0xFC6F4F7B, 0xFC8998A9, 0xFD633CA9, 0xFE6182B3,
};
static const char stateMagic[8] = { 'A', 'R', 'Q', 'A', 'S', 'T', 'R', '1' };

// The palette, by a colour register's value: its top five bits pick one of 32 colours, its low three the
// intensity. The handbook says only that much (the Data chip turns the register into the luminance and
// two colour difference voltages). These are MAME's colours, worked out from its description of them:
// colour 0 grey, the other 31 spaced evenly round the colour difference circle (R-Y 0.75 sin, B-Y 1.15
// cos of the colour's angle), the intensity a luminance of 2/15 a step from 0, made RGB with the NTSC
// weights.
const uint32_t astroPalette[ASTRO_COLORS] = {
	0x000000, 0x222122, 0x444344, 0x666666, 0x888788, 0xAAAAAA, 0xCCCCCC, 0xEEEEEE,
	0x2500FF, 0x4700FF, 0x6900FF, 0x8B1BFF, 0xAD3DFF, 0xCF5FFF, 0xF181FF, 0xFFA3FF,
	0x4900FF, 0x6B00FF, 0x8D00FF, 0xAF0CFF, 0xD12EFF, 0xF350FF, 0xFF72FF, 0xFF94FF,
	0x6A00F3, 0x8C00FF, 0xAE00FF, 0xD000FF, 0xF222FF, 0xFF44FF, 0xFF66FF, 0xFF88FF,
	0x8700CF, 0xA900F1, 0xCB00FF, 0xED00FF, 0xFF1AFF, 0xFF3CFF, 0xFF5EFF, 0xFF80FF,
	0x9F00A2, 0xC100C4, 0xE300E6, 0xFF00FF, 0xFF17FF, 0xFF39FF, 0xFF5BFF, 0xFF7DFF,
	0xB00070, 0xD20092, 0xF400B4, 0xFF00D6, 0xFF18F8, 0xFF3AFF, 0xFF5CFF, 0xFF7EFF,
	0xBB0039, 0xDD005B, 0xFF007D, 0xFF009F, 0xFF1DC1, 0xFF3FE3, 0xFF61FF, 0xFF83FF,
	0xBF0000, 0xE10022, 0xFF0044, 0xFF0466, 0xFF2688, 0xFF48AA, 0xFF6ACC, 0xFF8CEE,
	0xBB0000, 0xDD0000, 0xFF000A, 0xFF112C, 0xFF334E, 0xFF5570, 0xFF7792, 0xFF99B4,
	0xB00000, 0xD20000, 0xF40000, 0xFF2100, 0xFF4317, 0xFF6539, 0xFF875B, 0xFFA97D,
	0x9F0000, 0xC10000, 0xE31200, 0xFF3400, 0xFF5600, 0xFF7807, 0xFF9A29, 0xFFBC4B,
	0x870000, 0xA90500, 0xCB2700, 0xED4900, 0xFF6B00, 0xFF8D00, 0xFFAF00, 0xFFD11E,
	0x6A0000, 0x8C1B00, 0xAE3D00, 0xD05F00, 0xF28100, 0xFFA300, 0xFFC500, 0xFFE700,
	0x490F00, 0x6B3100, 0x8D5300, 0xAF7500, 0xD19700, 0xF3B900, 0xFFDB00, 0xFFFD00,
	0x252400, 0x474600, 0x696800, 0x8B8A00, 0xADAC00, 0xCFCE00, 0xF1F000, 0xFFFF00,
	0x003800, 0x225A00, 0x447C00, 0x669E00, 0x88C000, 0xAAE200, 0xCCFF00, 0xEEFF00,
	0x004A00, 0x006C00, 0x1E8E00, 0x40B000, 0x62D200, 0x84F400, 0xA6FF00, 0xC8FF00,
	0x005900, 0x007B00, 0x009D00, 0x1CBF00, 0x3EE100, 0x60FF00, 0x82FF00, 0xA4FF00,
	0x006500, 0x008700, 0x00A900, 0x00CB00, 0x1DED00, 0x3FFF00, 0x61FF00, 0x83FF00,
	0x006D00, 0x008F00, 0x00B100, 0x00D300, 0x00F500, 0x22FF00, 0x44FF00, 0x66FF1E,
	0x007000, 0x009200, 0x00B400, 0x00D600, 0x00F800, 0x0AFF07, 0x2CFF29, 0x4EFF4B,
	0x006F00, 0x009100, 0x00B300, 0x00D500, 0x00F717, 0x00FF39, 0x1BFF5B, 0x3DFF7D,
	0x006A00, 0x008C00, 0x00AE0A, 0x00D02C, 0x00F24E, 0x00FF70, 0x10FF92, 0x32FFB4,
	0x006100, 0x008322, 0x00A544, 0x00C766, 0x00E988, 0x00FFAA, 0x0CFFCC, 0x2EFFEE,
	0x005439, 0x00765B, 0x00987D, 0x00BA9F, 0x00DCC1, 0x00FEE3, 0x10FFFF, 0x32FFFF,
	0x004470, 0x006692, 0x0088B4, 0x00AAD6, 0x00CCF8, 0x00EEFF, 0x1BFFFF, 0x3DFFFF,
	0x0031A2, 0x0053C4, 0x0075E6, 0x0097FF, 0x00B9FF, 0x0ADBFF, 0x2CFDFF, 0x4EFFFF,
	0x001CCF, 0x003EF1, 0x0060FF, 0x0082FF, 0x00A4FF, 0x22C6FF, 0x44E8FF, 0x66FFFF,
	0x0006F3, 0x0028FF, 0x004AFF, 0x006CFF, 0x1D8EFF, 0x3FB0FF, 0x61D2FF, 0x83F4FF,
	0x0000FF, 0x0012FF, 0x0034FF, 0x1C56FF, 0x3E78FF, 0x609AFF, 0x82BCFF, 0xA4DEFF,
	0x0000FF, 0x0000FF, 0x1E1FFF, 0x4041FF, 0x6263FF, 0x8485FF, 0xA6A7FF, 0xC8C9FF,
};

// The magic register's bits (output port C): the shift (0-3 pixels right), rotate, expand, OR, XOR and
// flop
enum { MAGIC_SHIFT = 0x03, MAGIC_ROTATE = 0x04, MAGIC_EXPAND = 0x08, MAGIC_OR = 0x10, MAGIC_XOR = 0x20, MAGIC_FLOP = 0x40 };
// The interrupt control's bits (output port E): the light pen's mode and enable, the screen's mode and
// enable (mode 1 offers an interrupt for one instruction only, mode 0 holds it until it's taken)
enum { INT_PEN_MODE = 0x01, INT_PEN = 0x02, INT_SCREEN_MODE = 0x04, INT_SCREEN = 0x08 };
enum { IRQ_SCREEN = 1, IRQ_PEN = 2 };
// The screen RAM's lines are the television's in pairs, the first 204 of the frame; each line's 40 bytes
// are fetched (one every two cycles) from cycle 26 of the line, as its pixels are shown. Where in the
// line is a choice (the handbook doesn't say): a little after the horizontal blanking's 19 cycles, with
// the RAM's 80 cycles centred in what's left.
enum { ACTIVE_LINES = 2 * ASTRO_HEIGHT, LINE_BYTES = ASTRO_WIDTH / 4, FIELD = 26, FETCH_CYCLES = 2 * LINE_BYTES };
// The light pen's horizontal feedback is its pixel plus 8
enum { PEN_PIXEL = 8 };
// The I/O chip's noise and vibrato clock: every 64 cycles
enum { NOISE_CYCLES = 64 };
// The output's scale (the four volumes' sum is at most 60) and the high-pass filter taking out its
// constant part (a pole of 4087/4096, 11 Hz at two samples a line)
enum { SOUND_SCALE = 512, FILTER_POLE = 4087 };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

double astroFps(const struct Astro* o) {
	(void) o;
	return ASTRO_CRYSTAL / 2.0 / (455.0 * ASTRO_LINES);
}

double astroSoundHz(const struct Astro* o) {
	(void) o;
	return ASTRO_CRYSTAL / 2.0 / 455.0 * ASTRO_SOUND_PER_LINE;
}

bool astroKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

// --- The sound

// Where sample n of the frame ends: two a line, the first after 56 of its cycles, the second at its end
static int32_t sampleEnd(int32_t n) {
	return (n >> 1) * ASTRO_LINE + ((n & 1) ? ASTRO_LINE : ASTRO_LINE / 2);
}

// The output: the three tones at their volumes, and the noise at its own if its AM is on
static int32_t soundLevel(const struct AstroMachine* m) {
	int32_t level = 0;
	if (m->tone[0]) level += m->sound[6] & 0x0F;
	if (m->tone[1]) level += m->sound[6] >> 4;
	if (m->tone[2]) level += m->sound[5] & 0x0F;
	if ((m->sound[5] & 0x20) && (m->noise & 0x4000)) level += m->sound[7] >> 4;
	return level;
}

static uint8_t reverse8(unsigned v) {
	v = (v & 0xF0) >> 4 | (v & 0x0F) << 4;
	v = (v & 0xCC) >> 2 | (v & 0x33) << 2;
	v = (v & 0xAA) >> 1 | (v & 0x55) << 1;
	return (uint8_t) v;
}

// The master oscillator's pulse: it starts its next period, the master oscillator register (port 10H)
// plus the modulation (8 bits) and one, the modulation from the vibrato (0, or the vibrato's depth while
// its square wave is low) or the noise (its shift register's bits 14-7, ANDed with the noise volume
// register); and the tone generators count it, each changing its output every N + 1 pulses
static void masterPulse(struct AstroMachine* m) {
	unsigned modulation;
	if (m->sound[5] & 0x10) {
		modulation = reverse8((unsigned) m->noise >> 7) & m->sound[7];
	} else {
		bool const high = (m->vibrato >> (m->sound[4] >> 6)) & 0x200;
		modulation = high ? 0 : m->sound[4] & 0x3Fu;
	}
	m->masterLeft = (int32_t) ((m->sound[0] + modulation) & 0xFF) + 1;
	for (int i = 0; i < 3; i++) {
		if (--m->toneLeft[i] == 0) {
			m->tone[i] ^= 1;
			m->toneLeft[i] = (uint16_t) (m->sound[1 + i] + 1);
		}
	}
}

// A sample finished: the output's mean over it, less its constant part
static void putSample(struct Astro* o, int32_t cycles) {
	struct AstroMachine* const m = &o->m;
	int32_t const in = m->sum * SOUND_SCALE / cycles;
	m->filterOut = (int32_t) ((int64_t) m->filterOut * FILTER_POLE / 4096) + in - m->filterIn;
	m->filterIn = in;
	m->sum = 0;
	if (o->soundFrames >= ASTRO_SOUND_MAX) return;
	int32_t const s = m->filterOut;
	int16_t const v = (int16_t) (s > INT16_MAX ? INT16_MAX : s < INT16_MIN ? INT16_MIN : s);
	o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = v;
	o->soundFrames++;
}

// The I/O chip's sound up to cycle `to`, from one change to the next: the master oscillator's pulses, the
// noise's clock and the samples' ends
static void runSound(struct Astro* o, int32_t to) {
	struct AstroMachine* const m = &o->m;
	while (m->soundAt < to) {
		int32_t const end = sampleEnd(m->sample);
		int32_t step = to - m->soundAt;
		if (end - m->soundAt < step) step = end - m->soundAt;
		if (m->masterLeft < step) step = m->masterLeft;
		if (m->noiseLeft < step) step = m->noiseLeft;
		m->sum += soundLevel(m) * step;
		m->soundAt += step;
		m->masterLeft -= step;
		m->noiseLeft -= step;
		if (!m->noiseLeft) {
			// The noise: a 15-bit shift register taking the XNOR of its top two bits; the vibrato's
			// counter counts the same clock
			unsigned const bit = ~((unsigned) m->noise >> 14 ^ (unsigned) m->noise >> 13) & 1;
			m->noise = (uint16_t) ((m->noise << 1 | bit) & 0x7FFF);
			m->vibrato = (uint16_t) ((m->vibrato + 1) & 0x1FFF);
			m->noiseLeft = NOISE_CYCLES;
		}
		if (!m->masterLeft) masterPulse(m);
		if (m->soundAt == end) {
			putSample(o, end - (m->sample ? sampleEnd(m->sample - 1) : 0));
			m->sample++;
		}
	}
}

// --- The bus

// The waits the Address chip adds to a RAM access (read, write or opcode fetch) at cycle `at` of the
// frame: one always (the microcycler is slow), and one more when the access meets one of the video's
// fetches (every other cycle of the 80 from FIELD, on the screen's lines)
static void ramWait(struct AstroMachine* m, int32_t at) {
	m->clock++;
	if (at < 0 || at >= ACTIVE_LINES * ASTRO_LINE) return;
	int32_t const cycle = at % ASTRO_LINE - FIELD;
	if (cycle >= 0 && cycle < FETCH_CYCLES && !(cycle & 1)) m->clock++;
}

static uint8_t romAt(const struct Astro* o, uint32_t offset) {
	return offset < o->romSize ? o->rom[offset] : 0xFF;
}

// The BIOS at 0000-1FFF, the cartridge at 2000-3FFF, the screen RAM at 4000-4FFF, and nothing (all ones)
// above. The opcode fetch's access is in its cycle's second clock, a read's in its first.
static uint8_t busRead(struct Astro* o, uint16_t a, int32_t back) {
	if (a < 0x2000) return o->bios[a];
	if (a < 0x4000) return romAt(o, a - 0x2000u);
	if (a < 0x5000) {
		ramWait(&o->m, o->m.clock - back);
		return o->m.ram[a & 0xFFF];
	}
	return 0xFF;
}

// A write to magic memory (0000-0FFF): the byte is changed by the magic register's functions, in the
// handbook's order (expand, then rotate or shift, then flop, then OR or XOR), and written to the screen
// RAM at the same offset (4000-4FFF)
static void magicWrite(struct AstroMachine* m, uint16_t a, uint8_t v) {
	uint8_t const r = m->magic;
	unsigned d = v;
	if (r & MAGIC_EXPAND) {
		// The upper half of the byte while the flip-flop is 0, the lower while it's 1, a pixel each bit
		// (bit 3 the leftmost); the expand register's bits 0-1 the pixel for a 0, 2-3 for a 1
		unsigned const half = m->flip ? d & 0x0F : d >> 4;
		d = 0;
		for (int i = 3; i >= 0; i--) {
			d = d << 2 | (((half >> i & 1) ? (unsigned) m->expand >> 2 : m->expand) & 3u);
		}
	}
	// The flip-flop changes after every magic write
	m->flip ^= 1;
	uint8_t const previous = m->shifted;
	m->shifted = (uint8_t) d;
	if (r & MAGIC_ROTATE) {
		// The first four writes of each eight are taken; the next four write the 4 by 4 pixels they made
		// turned a quarter clockwise, a row each: the first the four bytes' leftmost pixels, the last
		// byte's leftmost on the left
		unsigned const n = m->rotateCount;
		m->rotateCount = (uint8_t) ((n + 1) & 7);
		if (n < 4) {
			m->rotate[n] = (uint8_t) d;
			return;
		}
		unsigned const s = 6 - 2 * (n - 4);
		d = (m->rotate[3] >> s & 3u) << 6 | (m->rotate[2] >> s & 3u) << 4 | (m->rotate[1] >> s & 3u) << 2
			| (m->rotate[0] >> s & 3u);
	} else {
		// Shifted right by 0-3 pixels, the last byte's rightmost pixels coming in on the left (zeros
		// after a write to the magic register)
		unsigned const s = 2u * (r & MAGIC_SHIFT);
		if (s) d = (d >> s | (unsigned) previous << (8 - s)) & 0xFF;
	}
	if (r & MAGIC_FLOP) {
		// Mirrored: pixels 0 and 3 swapped, and 1 and 2
		d = (d >> 6 | (d >> 2 & 0x0C) | (d << 2 & 0x30) | d << 6) & 0xFF;
	}
	uint8_t* const p = &m->ram[a & 0xFFF];
	if (r & (MAGIC_OR | MAGIC_XOR)) {
		// The intercepts: a pixel written that isn't 0 where the RAM's isn't 0 either. Bits 4-7 are this
		// write's, bits 0-3 every write's since port 8 was last read; bit 0 and 4 the leftmost pixel.
		unsigned hits = 0;
		for (int i = 0; i < 4; i++) {
			if ((*p >> (2 * i) & 3) && (d >> (2 * i) & 3)) hits |= 8u >> i;
		}
		m->intercept = (uint8_t) ((m->intercept & 0x0F) | hits | hits << 4);
		d = (r & MAGIC_OR) ? d | *p : d ^ *p;
	}
	*p = (uint8_t) d;
}

static void busWrite(struct Astro* o, uint16_t a, uint8_t v) {
	struct AstroMachine* const m = &o->m;
	if (a < 0x1000) {
		ramWait(m, m->clock - 1);
		magicWrite(m, a, v);
	} else if (a >= 0x4000 && a < 0x5000) {
		ramWait(m, m->clock - 1);
		m->ram[a & 0xFFF] = v;
	}
}

// The Z80's input ports (A0-A7; A8-A15 aren't decoded): the intercepts, the light pen's feedback, the
// hand controllers' switches, the keypad's columns and the knobs. The I/O chip's switch ports take three
// waits (the switches' scan), every other port one.
static uint8_t portRead(struct Astro* o, uint16_t port) {
	struct AstroMachine* const m = &o->m;
	unsigned const p = port & 0xFF;
	m->clock += (p >= 0x10 && p <= 0x17) ? 3 : 1;
	switch (p) {
	case 0x08: {
		// Reading resets the intercepts since the last read (bits 0-3)
		uint8_t const v = m->intercept;
		m->intercept &= 0xF0;
		return v;
	}
	case 0x0E: return m->penLine;
	case 0x0F: return m->penPixel;
	case 0x10: case 0x11: case 0x12: case 0x13: return (uint8_t) (o->handle[p - 0x10] & 0x1F);
	case 0x14: case 0x15: case 0x16: case 0x17: return (uint8_t) (o->keypad >> (6 * (p - 0x14)) & 0x3F);
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return o->knob[p - 0x1C];
	default: return 0xFF;
	}
}

// The Z80's output ports. The two block transfers (OTIR to port B or 18H, B counting down from 8) put
// the register's number in A8-A10.
static void portWrite(struct Astro* o, uint16_t port, uint8_t v) {
	struct AstroMachine* const m = &o->m;
	unsigned const p = port & 0xFF;
	m->clock++;
	switch (p) {
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
		m->colour[p] = v;
		break;
	case 0x08: m->mode = v; break;
	case 0x09: m->boundary = v; break;
	case 0x0A: m->blank = v; break;
	case 0x0B: m->colour[port >> 8 & 7] = v; break;
	case 0x0C:
		// The magic register starts the expand flip-flop, the rotator and the shifter again
		m->magic = v;
		m->flip = 0;
		m->rotateCount = 0;
		m->shifted = 0;
		break;
	case 0x0D: m->feedback = v; break;
	case 0x0E:
		// An interrupt asked for is dropped when it's disabled
		m->intControl = v;
		if (!(v & INT_SCREEN)) m->irq &= (uint8_t) ~IRQ_SCREEN;
		if (!(v & INT_PEN)) m->irq &= (uint8_t) ~IRQ_PEN;
		break;
	case 0x0F: m->intLine = v; break;
	case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
		runSound(o, m->clock);
		m->sound[p - 0x10] = v;
		break;
	case 0x18:
		runSound(o, m->clock);
		m->sound[port >> 8 & 7] = v;
		break;
	case 0x19: m->expand = v; break;
	default: break;
	}
}

#define z80 (astro->m.cpu)
#define Z80_STEP(n) (astro->m.clock += (int32_t) (n))
#define Z80_READ(address) busRead(astro, (uint16_t) (address), 1)
#define Z80_FETCH(address) busRead(astro, (uint16_t) (address), 2)
#define Z80_WRITE(address, data) busWrite(astro, (uint16_t) (address), (uint8_t) (data))
#define Z80_IN(address) portRead(astro, (uint16_t) (address))
#define Z80_OUT(address, data) portWrite(astro, (uint16_t) (address), (uint8_t) (data))
#include "z80.inc"
#undef z80

// --- The picture

// Line n of the picture (the television's lines 2n and 2n + 1), drawn as its first starts: each byte's
// four pixels (bits 7-6 the leftmost) pick colour register 0-3, or 4-7 for the bytes left of the colour
// boundary (port 9's bits 0-5); from the vertical blank line on (port A, in the television's lines), the
// background colour (port 9's bits 6-7) is shown instead of the RAM
static void drawLine(struct Astro* o, int n) {
	struct AstroMachine* const m = &o->m;
	uint8_t* const out = &o->picture[n * ASTRO_WIDTH];
	unsigned const boundary = m->boundary & 0x3Fu;
	bool const shown = 2 * n < m->blank;
	uint8_t const background = (uint8_t) ((m->boundary >> 6) * 0x55);
	uint8_t const* const row = &m->ram[n * LINE_BYTES];
	for (unsigned b = 0; b < LINE_BYTES; b++) {
		uint8_t const* const c = &m->colour[b < boundary ? 4 : 0];
		uint8_t const d = shown ? row[b] : background;
		uint8_t* const p = &out[4 * b];
		p[0] = c[d >> 6];
		p[1] = c[d >> 4 & 3];
		p[2] = c[d >> 2 & 3];
		p[3] = c[d & 3];
	}
}

// --- Running

// The interrupt asked for, if the Z80 takes it: the screen's first, with the feedback register's byte;
// the light pen's with its top four bits. One in mode 1 is offered once only.
static void interrupt(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	if (m->irq & IRQ_SCREEN) {
		if (z80Irq(m->feedback)) m->irq &= (uint8_t) ~IRQ_SCREEN;
	} else if (m->irq & IRQ_PEN) {
		if (z80Irq((uint8_t) (m->feedback & 0xF0))) m->irq &= (uint8_t) ~IRQ_PEN;
	}
	if (m->intControl & INT_SCREEN_MODE) m->irq &= (uint8_t) ~IRQ_SCREEN;
	if (m->intControl & INT_PEN_MODE) m->irq &= (uint8_t) ~IRQ_PEN;
}

// The Z80 up to cycle `to`
static void run(struct Astro* o, int32_t to) {
	struct AstroMachine* const m = &o->m;
	astro = o;
	while (m->clock < to) {
		if (m->irq) interrupt(o);
		z80Instruction();
	}
}

// The light pen's trigger held as the scan crosses it: its line and pixel are latched, and its interrupt
// asked for (if enabled)
static void lightPen(struct Astro* o, int32_t line, int x) {
	struct AstroMachine* const m = &o->m;
	m->penLine = (uint8_t) line;
	m->penPixel = (uint8_t) (x + PEN_PIXEL);
	if (m->intControl & INT_PEN) m->irq |= IRQ_PEN;
}

void astroRunFrame(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	astro = o;
	o->soundFrames = 0;
	int const penX = o->penX < 0 ? 0 : o->penX >= ASTRO_WIDTH ? ASTRO_WIDTH - 1 : o->penX;
	int const penY = o->penY < 0 ? 0 : o->penY >= ASTRO_HEIGHT ? ASTRO_HEIGHT - 1 : o->penY;
	for (int32_t line = 0; line < ASTRO_LINES; line++) {
		int32_t const start = line * ASTRO_LINE;
		if (line < ACTIVE_LINES && !(line & 1)) {
			run(o, start + FIELD);
			drawLine(o, line >> 1);
		}
		if (o->penTrigger && line == 2 * penY) {
			run(o, start + FIELD + penX / 2);
			lightPen(o, line, penX);
		}
		run(o, start + ASTRO_LINE);
		// The screen interrupt, as the scan finishes the interrupt line
		if (line == m->intLine && (m->intControl & INT_SCREEN)) m->irq |= IRQ_SCREEN;
		runSound(o, start + ASTRO_LINE);
	}
	m->clock -= ASTRO_FRAME;
	m->soundAt -= ASTRO_FRAME;
	m->sample = 0;
	m->frame++;
}

// --- Loading, power and states

bool astroLoad(struct Astro* o, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t romSize) {
	if (!bios || biosSize != 0x2000 || romSize > 0x2000 || (romSize && !rom)) return false;
	astroUnload(o);
	o->bios = malloc(0x2000);
	o->rom = romSize ? malloc(romSize) : NULL;
	if (!o->bios || (romSize && !o->rom)) {
		astroUnload(o);
		return false;
	}
	memcpy(o->bios, bios, 0x2000);
	if (romSize) memcpy(o->rom, rom, romSize);
	o->romSize = (uint32_t) romSize;
	for (int i = 0; i < 4; i++) {
		o->knob[i] = 0x80;
	}
	return true;
}

void astroUnload(struct Astro* o) {
	free(o->bios);
	free(o->rom);
	o->bios = o->rom = NULL;
	o->romSize = 0;
}

// The I/O chip's reset: its sound registers cleared
static void resetSound(struct AstroMachine* m) {
	memset(m->sound, 0, sizeof m->sound);
}

void astroReset(struct Astro* o) {
	astro = o;
	z80Reset();
	resetSound(&o->m);
}

void astroPower(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	astro = o;
	z80Power(MOSFET_NMOS);
	(void) z80Nmi;
	m->masterLeft = 1;
	m->noiseLeft = NOISE_CYCLES;
	for (int i = 0; i < 3; i++) {
		m->toneLeft[i] = 1;
	}
	// The colour boundary comes up past the last byte (all left of it), the background 0: a cartridge
	// (CRC 5b946526) never sets it and colours its picture with the left registers only
	m->boundary = 0x3F;
	astroReset(o);
}

size_t astroStateSize(const struct Astro* o) {
	(void) o;
	return sizeof stateMagic + sizeof(struct AstroMachine);
}

void astroSaveState(const struct Astro* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool astroLoadState(struct Astro* o, const uint8_t* in, size_t size) {
	if (size < astroStateSize(o) || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct AstroMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	astro = o;
	z80Loaded();
	// Keep a crafted state's counts in range
	if (m->clock < 0 || m->clock >= ASTRO_FRAME) m->clock = 0;
	if (m->sample < 0 || m->sample >= ASTRO_LINES * ASTRO_SOUND_PER_LINE || m->soundAt < 0
		|| m->soundAt >= sampleEnd(m->sample) || (m->sample && m->soundAt < sampleEnd(m->sample - 1))) {
		m->sample = 0;
		m->soundAt = 0;
		m->sum = 0;
	}
	if (m->sum < 0 || m->sum > 60 * ASTRO_LINE) m->sum = 0;
	if (m->masterLeft < 1 || m->masterLeft > 256) m->masterLeft = 1;
	if (m->noiseLeft < 1 || m->noiseLeft > NOISE_CYCLES) m->noiseLeft = NOISE_CYCLES;
	for (int i = 0; i < 3; i++) {
		if (m->toneLeft[i] < 1 || m->toneLeft[i] > 256) m->toneLeft[i] = 1;
		m->tone[i] &= 1;
	}
	m->noise &= 0x7FFF;
	m->vibrato &= 0x1FFF;
	if (m->filterIn < 0 || m->filterIn > 60 * SOUND_SCALE) m->filterIn = 0;
	if (m->filterOut < -2 * 60 * SOUND_SCALE || m->filterOut > 2 * 60 * SOUND_SCALE) m->filterOut = 0;
	m->flip &= 1;
	m->rotateCount &= 7;
	m->irq &= IRQ_SCREEN | IRQ_PEN;
	return true;
}

// --- Where the handbook and MAME 0.289 disagree (the handbook followed), and the choices made where the
// handbook says nothing
//
//  1. The Z80's clock: the handbook stalls it for 3 clocks of 7M each line, leaving it 113 cycles of the
//     line's 113 3/4 (29606 a frame); MAME runs it unstalled, 113 3/4 a line.
//  2. Waits: the handbook's Address chip adds one to every RAM access (the slow microcycler) and one more
//     when the access meets the video's fetch, and the I/O chip's switch ports (10H-17H) take three;
//     MAME adds none.
//  3. The screen interrupt is asked for as the scan completes the interrupt line (the handbook's words);
//     MAME asks as the line starts.
//  4. An interrupt in mode 0 is held until the Z80 takes it or its enable is cleared; MAME also drops it
//     on any write to ports D, E or F and at the end of the vertical blank.
//  5. The light pen's horizontal feedback is its pixel plus 8 (the handbook: subtract 8 for the pixel);
//     MAME's is about the pixel plus 20.
//  6. The light pen's feedback is latched whenever its trigger is held as the scan passes (the handbook:
//     the scan address is saved when LIGHT PEN# goes low); MAME latches it only with the light pen's
//     interrupt enabled, and takes port E's bit 4 as a second enable (not here).
//  7. Reading the intercepts (port 8) clears bits 0-3, the writes' since the last read; MAME clears all 8.
//  8. The master oscillator's modulation (vibrato or noise) is added to port 10H's value, lengthening
//     its period (the handbook: added); MAME shortens the period by it.
//  9. The knobs read 0 turned fully counter-clockwise and 255 fully clockwise (the handbook); MAME turns
//     its paddle input round (PORT_INVERT), so its "right" reads lower. Which way a front end's stick
//     turns the knob is left to it.
// 10. Magic writes go to 0000-0FFF only, the handbook's map of the consumer machine (0000-3FFF is the
//     commercial machine's); writes to 1000-3FFF go nowhere. MAME agrees.
// 11. The video's fetches (40 a line, one every other cycle) are taken to start at cycle 26 of each of
//     the picture's 204 television lines, which decides where the second wait falls; reads of the BIOS
//     and the cartridge, and I/O, take no RAM waits.
// 12. The frame starts with the screen RAM's first line (its two television lines are the frame's 0 and
//     1); the interrupt line, the vertical blank and the light pen's line count from there, and lines
//     204-261 are the vertical blanking. MAME counts the same way, from a few lines into its frame.
// 13. A line of the picture is drawn with the colour registers, boundary and vertical blank as they are
//     when its first television line's fetch starts; a change between its two lines shows on the next.
// 14. The vertical blank is compared with the line's first television line (2n), so an odd value (the
//     handbook says to use even ones) shows one line more; MAME blanks the line's second half.
// 15. The colour boundary comes up at 3F (every byte left of it), the background at 0, where MAME's comes
//     up 0 (a cartridge that never sets it is then black); the other registers, the RAM and the sound
//     come up 0. The Z80 comes up as the shared core's NMOS Z80 does (SP and AF FFFF).
// 16. The console's reset is the Z80's and the I/O chip's (its sound registers cleared); the Data and
//     Address chips and the RAM keep their contents.
// 17. Addresses 5000-FFFF read all ones and writes there go nowhere (MAME reads 0); a cartridge shorter
//     than 8K reads all ones past its end (as MAME); input ports that aren't decoded read all ones.
// 18. The keypad's keys are read as held whatever else is pressed: the handbook says only that its data
//     isn't right with more than one key held or a hand controller's switch closed.
// 19. The knobs' converter is instant: a knob reads its value as soon as it's set.
// 20. The picture is always the consumer machine's (low resolution); port 8's mode is kept but not used.
// 21. The rotator works in the consumer machine too (the handbook gives it to the commercial machine);
//     OR and XOR together do OR (as MAME).
// 22. OR and XOR take the RAM's byte at the address written as the other operand (the handbook's
//     description; its note that the Data chip latches the RAM's data on a read is how it gets it).
// 23. The I/O chip's sound counts the Z80's (stalled) cycles, 113 a line, 1.778 MHz on average where
//     the handbook gives 1.789 MHz; its noise and vibrato are MAME's: a 15-bit shift register taking the
//     XNOR of bits 14 and 13 and a 13-bit counter, both stepped every 64 cycles; the vibrato's square
//     wave is the counter's bit 9 + its speed (0 the fastest), its depth added while that bit is 0; the
//     noise modulation is the register's bits 14-7 reversed, ANDed with port 17H; the noise's own output
//     is bit 14, at port 17H's top four bits, while port 15H's bit 5 is set.
// 24. The sound out is the four voices' volumes summed (0-60), averaged over two samples a line (31469
//     Hz), with an 11 Hz high-pass taking out the constant part; the same in both channels.
// 25. The palette is MAME's (above).
// 26. Not here: the commercial machine, the cartridges with banks (256K and 512K), the cassette
//     interface, and the expansion port's RAM and I/O.
