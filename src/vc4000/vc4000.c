/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "vc4000.h"
#include "ramfill.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
// The PVI's bytes (its F00-FFF): the four objects' descriptors (10 shape bytes, then HC, HCB, VC and VCB),
// the background's 40 vertical bar bytes and 5 horizontal extension bytes, and the I/O and control bytes:
// the objects' sizes and colours, the score's format and position, the background's enable and colours,
// the sound's period, the score's four digits, the two status bytes and the two pots
static const uint8_t objectAt[4] = { 0x00, 0x10, 0x20, 0x40 };
enum { OBJ_HC = 10, OBJ_HCB = 11, OBJ_VC = 12, OBJ_VCB = 13 };
enum { PVI_BARS = 0x80, PVI_EXTEND = 0xA8, PVI_IO = 0xC0 };
enum { PVI_SIZES = 0xC0, PVI_COLOURS12 = 0xC1, PVI_COLOURS34 = 0xC2, PVI_SCORE_FORMAT = 0xC3 };
enum { PVI_BACKGROUND = 0xC6, PVI_SOUND = 0xC7, PVI_SCORE12 = 0xC8, PVI_SCORE34 = 0xC9 };
enum { PVI_STATUS = 0xCA, PVI_STATUS_OBJECTS = 0xCB, PVI_POT1 = 0xCC, PVI_POT2 = 0xCD };
// The background's top-left is at 32H, 20V, the 32nd clock of a line and its 20th line (the data sheet:
// "the clocks and lines to skip to position an object at this location are therefore 31 and 19"). It's
// 20 sets of 16 bars, a bar every 8 clocks, the sets 2 and 18 lines high in turn: 128 clocks by 200
// lines.
enum { BACKGROUND_LEFT = 31, BACKGROUND_TOP = 19, BACKGROUND_LINES = 200 };
// The score: four digits 12 clocks by 20 lines, 28 clocks right of the background's left, on its first
// 20 lines or its lines 180-199
enum { SCORE_LEFT = BACKGROUND_LEFT + 28, SCORE_TOP = BACKGROUND_TOP, SCORE_BOTTOM = BACKGROUND_TOP + 180 };
// The picture's first clock: 24 left of the background
enum { PICTURE_LEFT = BACKGROUND_LEFT - 24 };
// The interrupt's vector: the second byte of the ZBSR, so the 2650 calls 0003 (the data sheet's
// "interrupt address H'0003'")
enum { VECTOR = 0x03 };
// The square wave's high level (the low one is 0)
enum { SOUND_HIGH = 0x4000 };

// The score's digits, after the data sheet's figure 9: three columns of 4 clocks (bit 2 the left one) and
// five rows of 4 lines. 10-15 are blank.
static const uint8_t digitRows[10][5] = {
	{ 7, 5, 5, 5, 7 }, { 1, 1, 1, 1, 1 }, { 7, 1, 7, 4, 7 }, { 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 },
	{ 7, 4, 7, 1, 7 }, { 7, 4, 7, 5, 7 }, { 7, 1, 1, 1, 1 }, { 7, 5, 7, 5, 7 }, { 7, 5, 7, 1, 7 },
};
// Each digit's left from the score's: two fields of two (FORM 0) or one of four (FORM 1); 4 clocks
// between digits, 20 between the fields (figure 8)
static const uint8_t digitLeft[2][4] = { { 0, 16, 48, 64 }, { 0, 16, 32, 48 } };

// The cartridges known to be the VC 4000's, by CRC-32 (MAME 0.289's software lists: the VC 4000's and its
// clones', the CX 3000's, the Database's, the H-21's, the MPU-1000's and the Rowtron's); of those, the ones
// with 1K of RAM, and the chess cartridges (MAME's "ram1k" and "chess2" types, which the files don't
// show). The rest are ROM alone, mapped to their size.
static const uint32_t knownRoms[] = {
	0x05AF8228, 0x08209D98, 0x08CD8135, 0x0AB80F3E, 0x105EB530, 0x11DD7F0D, 0x1B948AEB, 0x27CCE96F,
	0x2C770DC3, 0x306E37BB, 0x31978AD4, 0x3DA31BC5, 0x468E4779, 0x4D3F9CFB, 0x50FD6A18, 0x52B8C6E7,
	0x55011F0A, 0x5C7F11E0, 0x5E8EE224, 0x619C07C9, 0x66C5975E, 0x682B876A, 0x683E02E1, 0x704A1593,
	0x7B868473, 0x8AB96827, 0x8F3F2E9C, 0x922C9F0D, 0x9497204A, 0x9C8E7DE6, 0xA0F5320A, 0xA46C2F9E,
	0xA47FE1BF, 0xA640A330, 0xAAEA290F, 0xADD99C6E, 0xB1C31F9A, 0xB3ED1129, 0xBD90FCA7, 0xBDD652B7,
	0xCB28B9FE, 0xD399CE07, 0xD68DA80A, 0xDF923137, 0xE38E0C03, 0xE9C53288, 0xEA8F717F, 0xEC2A91B3,
	0xF3D37699, 0xF66C8E3A,
};
static const uint32_t ramRoms[] = {
	0x08CD8135, 0x11DD7F0D, 0x27CCE96F, 0x306E37BB, 0x55011F0A, 0x7B868473, 0xBDD652B7, 0xD399CE07,
	0x8F3F2E9C, 0xBD90FCA7,
};
static const uint32_t chessRoms[] = { 0x1B948AEB, 0xE9C53288 };

static const char stateMagic[8] = { 'A', 'R', 'Q', 'V', 'C', '4', 'S', '1' };

int vcHeight(const struct Vc* o) {
	(void) o;
	return VC_HEIGHT;
}

double vcFps(const struct Vc* o) {
	(void) o;
	return VC_PCK / (VC_LINE_PCK * VC_LINES);
}

double vcSoundHz(const struct Vc* o) {
	return VC_PCK / VC_LINE_PCK * (o->elektor ? 4 : 1);
}

static bool inList(const uint32_t* list, size_t count, uint32_t crc) {
	for (size_t i = 0; i < count; i++)
		if (list[i] == crc) return true;
	return false;
}

bool vcKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, crc);
}

// --- The bus

static uint8_t romAt(const struct Vc* o, uint32_t offset) {
	return offset < o->romSize ? o->rom[offset] : 0xFF;
}

static bool inVrst(const struct Vc* o) {
	return o->m.pck / VC_LINE_PCK >= VC_HEIGHT;
}

// The PVI's CE2 area (1680-16FF, 1E80-1EFF): the keypads, a column of four keys a byte in bits 7-4, and
// the console's buttons, every 16 bytes (MAME's wiring); nothing else reads there
static uint8_t keysRead(const struct Vc* o, unsigned offset) {
	switch (offset) {
	case 8: case 9: case 10: return (uint8_t) ((o->keys[0] >> (4 * (offset - 8)) & 0x0F) << 4);
	case 11: return o->panel;
	case 12: case 13: case 14: return (uint8_t) ((o->keys[1] >> (4 * (offset - 12)) & 0x0F) << 4);
	default: return 0;
	}
}

// The I/O and control bytes are 16, mirrored through C0-FF
static unsigned pviOffset(unsigned r) {
	return r >= PVI_IO ? PVI_IO | (r & 0x0F) : r;
}

static uint8_t pviRead(struct Vc* o, unsigned r) {
	struct VcMachine* const m = &o->m;
	uint8_t v;
	r = pviOffset(r);
	switch (r) {
	case PVI_STATUS:
		// Collisions and completions, cleared when read
		v = m->status;
		m->status = 0;
		return v;
	case PVI_STATUS_OBJECTS:
		v = m->statusObjects;
		m->statusObjects = 0;
		return v;
	case PVI_POT1: return o->stick[0][m->potFlag];
	case PVI_POT2: return o->stick[1][m->potFlag];
	default: return m->pvi[r];
	}
}

static void pviWrite(struct Vc* o, unsigned r, uint8_t v) {
	r = pviOffset(r);
	// The status bytes and the pots are only read
	if (r >= PVI_STATUS && r <= PVI_POT2) return;
	o->m.pvi[r] = v;
}

// The cartridge's RAM, if it has one, at 1000-15FF and 1800-1DFF (1K, mirrored); the chess cartridges
// have their ROM up to 15FF and RAM only from 1800
static bool ramAt(const struct Vc* o, uint16_t a) {
	if (o->cart == VC_CART_CHESS) return a >= 0x1800;
	return o->cart == VC_CART_RAM && a >= 0x1000;
}

// The 2650's 15-bit address: A13 and A14 aren't decoded, and the PVI sees A12 in place of A11 (MAME's
// notes), so its 256 bytes are at 1700 and 1F00, its CE2 area at 1680 and 1E80, and the cartridge has the
// rest from 0000 to 1DFF
#define AY8910_NAME(x) elektorPsg##x
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ay8910.inc"
#pragma GCC diagnostic pop
#undef AY8910_NAME

// The Elektor's cassette port: the level at 1DFF's bit 7 goes out to the recorder, and 1DBF's bit 7 is what
// comes from it. The recorder starts at the port's use, records from the first change sent, and stops half a
// second after the last use (note 8).
#define TAPE_HOLD ((uint64_t) (VC_PCK / 2))

static uint64_t tapeNow(const struct Vc* o) {
	return (uint64_t) o->m.frame * (VC_LINES * VC_LINE_PCK) + (uint64_t) o->m.pck;
}

// The sample at time `now` (the longest tape's end for one past it)
static uint64_t tapeSample(const struct Vc* o, uint64_t now) {
	uint64_t const most = wavTapeMost(&o->tape);
	double const s = (double) (o->e.tapeAt + (now > o->e.tapeSince ? now - o->e.tapeSince : 0)) * o->tape.rate / VC_PCK;
	return s < (double) most ? (uint64_t) s : most;
}

static void tapeRecordTo(struct Vc* o, uint64_t sample) {
	struct VcElektor* const e = &o->e;
	if (sample <= e->recordedTo) return;
	if (wavTapeRecord(&o->tape, e->recordedTo, sample, e->tapeOut)) {
		e->recordedTo = sample;
	} else {
		e->recording = 0;
	}
}

static void tapeStop(struct Vc* o) {
	struct VcElektor* const e = &o->e;
	uint64_t const end = e->tapeUsed + TAPE_HOLD;
	if (e->recording) tapeRecordTo(o, tapeSample(o, end));
	e->tapeAt += end > e->tapeSince ? end - e->tapeSince : 0;
	e->motor = e->recording = 0;
}

static void tapeUse(struct Vc* o, uint64_t now) {
	struct VcElektor* const e = &o->e;
	if (e->motor && now > e->tapeUsed + TAPE_HOLD) tapeStop(o);
	if (!e->motor) {
		e->motor = 1;
		e->tapeSince = now;
	}
	e->tapeUsed = now;
}

static void elektorTapeOut(struct Vc* o, uint8_t level) {
	struct VcElektor* const e = &o->e;
	uint64_t const now = tapeNow(o);
	tapeUse(o, now);
	if (level == e->tapeOut) return;
	uint64_t const at = tapeSample(o, now);
	if (e->recording) {
		tapeRecordTo(o, at);
	} else if (o->tape.rate) {
		e->recording = 1;
		e->recordedTo = at;
	}
	e->tapeOut = level;
}

static uint8_t elektorTapeIn(struct Vc* o) {
	enum { LEVEL = 16 };
	struct VcElektor* const e = &o->e;
	uint64_t const now = tapeNow(o);
	tapeUse(o, now);
	if (e->recording) return e->tapeOut;
	uint64_t const s = tapeSample(o, now);
	int const v = s < o->tape.length ? o->tape.samples[s] : 0;
	if (v > LEVEL) {
		e->tapeIn = 1;
	} else if (v < -LEVEL) {
		e->tapeIn = 0;
	}
	return e->tapeIn;
}

bool vcTapeInsert(struct Vc* o, const uint8_t* wav, size_t size) {
	if (!wavTapeInsert(&o->tape, wav, size)) return false;
	struct VcElektor* const e = &o->e;
	e->tapeAt = e->tapeSince = e->tapeUsed = e->recordedTo = 0;
	e->motor = e->recording = 0;
	return true;
}

void vcTapeEject(struct Vc* o) {
	wavTapeEject(&o->tape);
	o->e.recording = 0;
}

bool vcTapeRunning(const struct Vc* o) {
	return o->e.motor != 0;
}

// The Elektor's: the monitor ROM, RAM from 0800 to 1BFF, its PSGs' registers at 1D00-1D1F
// (1C00 again the same), its keys at 1E80 and the PVI at 1F00. The keys' low four lines read as 1s: note 5.
static uint8_t elektorRead(struct Vc* o, uint16_t a) {
	if (a < VC_ELEKTOR_RAM) return o->monitor[a];
	if (a < VC_ELEKTOR_RAM + VC_ELEKTOR_RAM_SIZE) return o->e.ram[a - VC_ELEKTOR_RAM];
	if (a >= 0x1F00) return pviRead(o, a & 0xFF);
	if ((a & 0x1FE3) == 0x1DA3) return elektorTapeIn(o) ? 0xFF : 0x7F;
	if (a < 0x1E00) return (a & 0xE0) ? 0xFF : elektorPsgLoad(&o->e.psg[a >> 4 & 1], a & 0x0F);
	if (a >= 0x1E80) return keysRead(o, a & 0x0F) | 0x0F;
	return 0xFF;
}

// 1E80's bits: the PVI's sound on, and the explosion (note 6)
enum { ELEKTOR_PVI_SOUND = 0x04, ELEKTOR_EXPLOSION = 0x10 };

static void elektorWrite(struct Vc* o, uint16_t a, uint8_t v) {
	if (a >= 0x1F00) {
		pviWrite(o, a & 0xFF, v);
	} else if (a >= VC_ELEKTOR_RAM && a < VC_ELEKTOR_RAM + VC_ELEKTOR_RAM_SIZE) {
		o->e.ram[a - VC_ELEKTOR_RAM] = v;
	} else if (a >= 0x1C00 && a < 0x1E00 && !(a & 0xE0)) {
		elektorPsgStore(&o->e.psg[a >> 4 & 1], a & 0x0F, v);
	} else if ((a & 0x1FE3) == 0x1DE3) {
		elektorTapeOut(o, v >> 7);
	} else if (a == 0x1E80) {
		o->e.soundControl = v;
		if (v & ELEKTOR_PVI_SOUND) o->e.soundGated = true;
	}
}

static uint8_t busRead(struct Vc* o, uint16_t a) {
	a &= 0x1FFF;
	if (o->elektor) return elektorRead(o, a);
	if ((a & 0x1700) == 0x1700) return pviRead(o, a & 0xFF);
	if ((a & 0x1780) == 0x1680) return keysRead(o, a & 0x0F);
	if ((a & 0x1780) == 0x1600) return 0xFF;
	if (ramAt(o, a)) return o->m.ram[a & 0x3FF];
	if (o->cart == VC_CART_CHESS ? a < 0x1600 : a < 0x1000) return romAt(o, a);
	return 0xFF;
}

static void busWrite(struct Vc* o, uint16_t a, uint8_t v) {
	a &= 0x1FFF;
	if (o->elektor) {
		elektorWrite(o, a, v);
	} else if ((a & 0x1700) == 0x1700) {
		pviWrite(o, a & 0xFF, v);
	} else if ((a & 0x1780) == 0x1680) {
		// The sound control at 1E80, which MAME logs and ignores: known for the Elektor (note 6), not here
	} else if ((a & 0x1780) != 0x1600 && ramAt(o, a)) {
		o->m.ram[a & 0x3FF] = v;
	}
}

// The interrupt's acknowledgment: the PVI drops its request and gives the vector
static uint8_t acknowledge(struct Vc* o) {
	o->m.intreq = 0;
	return VECTOR;
}

// The 2650's pins: no I/O ports are wired; the PVI interrupts, and SENSE is the vertical reset
#define S2650_NAME(x) vcCpu##x
#define S2650_BUS struct Vc
#define S2650_READ(m, a) busRead((m), (uint16_t) (a))
#define S2650_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define S2650_REDC(m) ((void) (m), 0)
#define S2650_REDD(m) ((void) (m), 0)
#define S2650_WRTC(m, v) ((void) (m), (void) (v))
#define S2650_WRTD(m, v) ((void) (m), (void) (v))
#define S2650_REDE(m, port) ((void) (m), (void) (port), 0)
#define S2650_WRTE(m, port, v) ((void) (m), (void) (port), (void) (v))
#define S2650_SENSE(m) (inVrst(m) ? 1 : 0)
#define S2650_INTREQ(m) ((m)->m.intreq)
#define S2650_VECTOR(m) acknowledge(m)
#include "s2650/s2650.inc"

// --- The PVI

// A colour as the PVI gives it (C1, C2 and C3 in bits 2-0: red, green and blue, MAME's palette) coded as
// the picture has it
static uint8_t code(unsigned c) {
	return (uint8_t) ((c & 1) | (c >> 1 & 2) | (c << 1 & 4));
}

// The trailing edge of vertical reset, as the picture starts: the collision, completion and VRLE bits
// and the interrupt are reset, each object's VC is taken, and the A/D converters start on the pots FLAG
// selects
static void startPicture(struct Vc* o) {
	struct VcMachine* const m = &o->m;
	m->status = 0;
	m->statusObjects = 0;
	m->intreq = 0;
	for (int i = 0; i < 4; i++) {
		m->objWait[i] = m->pvi[objectAt[i] + OBJ_VC];
		m->objRow[i] = -1;
		m->objDup[i] = 0;
	}
	m->potFlag = (m->cpu.psu & S2650_F) ? 1 : 0;
}

// The leading edge of vertical reset: VRLE is set and the 2650 interrupted
static void startVrst(struct Vc* o) {
	o->m.statusObjects |= 0x40;
	o->m.intreq = 1;
}

// Which of 1FCB's bits the objects overlapping set (bit 5 objects 1 and 2, 4 1 and 3, 3 1 and 4, 2 2 and
// 3, 1 2 and 4, 0 3 and 4)
static uint8_t pairBits(unsigned objects) {
	static const uint8_t pairs[6][2] = { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 2 }, { 1, 3 }, { 2, 3 } };
	uint8_t bits = 0;
	for (int p = 0; p < 6; p++)
		if ((objects >> pairs[p][0] & 1) && (objects >> pairs[p][1] & 1)) bits |= (uint8_t) (0x20 >> p);
	return bits;
}

// Object i's video on this picture line, if it's showing (into bit i of each clock's video), moving it
// down its image or its skipped lines
static void objectLine(struct Vc* o, int i, uint8_t* video) {
	struct VcMachine* const m = &o->m;
	uint8_t const* const d = &m->pvi[objectAt[i]];
	if (m->objRow[i] < 0) {
		if (m->objWait[i] > 0) {
			m->objWait[i]--;
			return;
		}
		m->objRow[i] = 0;
	}
	// SIZE n makes each shape bit 2^n clocks wide and each shape byte 2^n lines high. HC places the object
	// (a change shows at once), HCB its duplicates; one starting past the line's end isn't seen.
	unsigned const size = m->pvi[PVI_SIZES] >> (2 * i) & 3;
	uint8_t const shape = d[m->objRow[i] >> 3];
	unsigned const left = d[m->objDup[i] ? OBJ_HCB : OBJ_HC];
	for (unsigned b = 0; b < 8; b++) {
		if (!(shape & (0x80 >> b))) continue;
		for (unsigned x = left + (b << size), end = x + (1u << size); x < end && x < VC_LINE_PCK; x++)
			video[x] |= (uint8_t) (1 << i);
	}
	m->objRow[i] += 8 >> size;
	if (m->objRow[i] >= 80) {
		// The image's last line: the completion bit and an interrupt; VCB is taken now, a duplicate
		// following once VCB + 1 lines are skipped, modulo 256 (255 the very next line, the data sheet's
		// N = 0), and so on until vertical reset
		m->status |= (uint8_t) (8 >> i);
		m->intreq = 1;
		m->objRow[i] = -1;
		m->objDup[i] = 1;
		m->objWait[i] = (d[OBJ_VCB] + 1) & 0xFF;
	}
}

// The background's bars on picture line `line` (into bit 4 of each clock's video)
static void barsLine(const struct Vc* o, int32_t line, uint8_t* video) {
	uint8_t const* const p = o->m.pvi;
	int32_t const row = line - BACKGROUND_TOP;
	if (!(p[PVI_BACKGROUND] & 8) || row < 0 || row >= BACKGROUND_LINES) return;
	// Each 20 lines are a set of 2 then one of 18, two bytes each, bit 7 of the first the leftmost bar
	int32_t const within = row % 20;
	int32_t const set = row / 20 * 2 + (within >= 2);
	unsigned const bars = (unsigned) p[PVI_BARS + 2 * set] << 8 | p[PVI_BARS + 2 * set + 1];
	// A horizontal extension byte for each four sets: bits 7-6 make their bars 1, 2, 1 or 4 clocks wide;
	// bits 0-5 make 8 clocks of the first set, the second's top 9 lines and its bottom 9, the third, the
	// fourth's top 9 and its bottom 9
	uint8_t const extend = p[PVI_EXTEND + row / 40];
	static const uint8_t eights[4][2] = { { 0x01, 0x01 }, { 0x02, 0x04 }, { 0x08, 0x08 }, { 0x10, 0x20 } };
	bool const eight = extend & eights[set & 3][within >= 11];
	unsigned const width = eight ? 8 : (extend & 0xC0) == 0xC0 ? 4 : (extend & 0xC0) == 0x40 ? 2 : 1;
	for (unsigned b = 0; b < 16; b++) {
		if (!(bars & (0x8000u >> b))) continue;
		for (unsigned x = BACKGROUND_LEFT + 8 * b, end = x + width; x < end; x++)
			video[x] |= 0x10;
	}
}

// The score on picture line `line` (into bit 5 of each clock's video): at the top of the background or
// its bottom by POS, in one field or two by FORM
static void scoreLine(const struct Vc* o, int32_t line, uint8_t* video) {
	uint8_t const* const p = o->m.pvi;
	int32_t const row = line - ((p[PVI_SCORE_FORMAT] & 1) ? SCORE_BOTTOM : SCORE_TOP);
	if (row < 0 || row >= 20) return;
	unsigned const form = p[PVI_SCORE_FORMAT] >> 1 & 1;
	for (int n = 0; n < 4; n++) {
		unsigned const digit = p[PVI_SCORE12 + n / 2] >> ((n & 1) ? 0 : 4) & 0x0F;
		if (digit > 9) continue;
		uint8_t const bits = digitRows[digit][row / 4];
		for (unsigned c = 0; c < 3; c++) {
			if (!(bits & (4 >> c))) continue;
			for (unsigned x = SCORE_LEFT + digitLeft[form][n] + 4 * c, end = x + 4; x < end; x++)
				video[x] |= 0x20;
		}
	}
}

// Draws picture line `line`: the objects, the background's bars and the score, noting the collisions,
// then each clock's colour
static void drawLine(struct Vc* o, int32_t line) {
	struct VcMachine* const m = &o->m;
	uint8_t const* const p = m->pvi;
	// Each clock's video: bits 0-3 the objects', bit 4 the bars', bit 5 the score's
	uint8_t video[VC_LINE_PCK];
	memset(video, 0, sizeof video);
	for (int i = 0; i < 4; i++)
		objectLine(o, i, video);
	barsLine(o, line, video);
	scoreLine(o, line, video);
	// The collisions, over the whole line: an object's video with the bars' sets its bit in 1FCA (object 1
	// bit 7), two objects' their pair's in 1FCB
	for (int x = 0; x < VC_LINE_PCK; x++) {
		unsigned const v = video[x], objects = v & 0x0F;
		if (!objects) continue;
		if (v & 0x10) {
			m->status |= (uint8_t) ((objects & 1) << 7 | (objects & 2) << 5 | (objects & 4) << 3 | (objects & 8) << 1);
		}
		if (objects & (objects - 1)) m->statusObjects |= pairBits(objects);
	}
	// The colours. The PVI's pins are /C1-/C3, open-drain and active low: a 1 in a colour pulls its line
	// low, so objects shown together are the OR of their colours (the data sheet's wire-OR), and with the
	// background off the pins are let go (its "111", leaving the lines to another PVI), which is a colour
	// of 000 for the bars and the screen. The console shows the lines inverted while OBJ/SCR is active,
	// for objects and the score (MAME's wiring): an object's 000 is white, the screen's black. The bars
	// have bits 6-4 of 1FC6 and the screen bits 2-0, as in the data sheet's figure 2 (its text has them
	// the other way); the score has the bars' colour.
	bool const enabled = p[PVI_BACKGROUND] & 8;
	unsigned const barColour = enabled ? p[PVI_BACKGROUND] >> 4 & 7 : 0;
	uint8_t const dim = o->halfBright ? 8 : 0;
	uint8_t const screen = (uint8_t) ((7 ^ code(enabled ? p[PVI_BACKGROUND] & 7u : 0)) | dim);
	uint8_t const bars = (uint8_t) ((7 ^ code(barColour)) | dim), score = code(barColour);
	uint8_t colour[4];
	for (int i = 0; i < 4; i++)
		colour[i] = code(p[PVI_COLOURS12 + i / 2] >> ((i & 1) ? 0 : 3) & 7);
	uint8_t* const out = &o->picture[line * VC_WIDTH];
	for (int px = 0; px < VC_WIDTH; px++) {
		unsigned const v = video[PICTURE_LEFT + px], objects = v & 0x0F;
		uint8_t c;
		if (objects) {
			c = 0;
			for (int i = 0; i < 4; i++)
				if (objects >> i & 1) c |= colour[i];
		} else {
			c = (v & 0x20) ? score : (v & 0x10) ? bars : screen;
		}
		out[px] = c;
	}
}

// Each PSG level's output, GI's steps of 3 dB; six channels and the PVI's square stay within range
static const int16_t psgLevels[16] = {
	0, 20, 28, 40, 57, 80, 113, 160, 226, 320, 453, 640, 905, 1280, 1810, 2560,
};

// The Elektor's line: four samples, each the PVI's level with its PSGs' over that quarter. Their clock is
// taken to be the 2650's (a quarter of PCK), so a step, 8 of it, is 32 PCK: note 6.
static void elektorSound(struct Vc* o, int16_t pvi) {
	enum { STEP = 32 * 4, EXPLOSION_HIGH = 0x3000, EXPLOSION_FALL = 12 };
	struct VcElektor* const e = &o->e;
	if (e->soundGated && !(e->soundControl & ELEKTOR_PVI_SOUND)) pvi = 0;
	if (e->soundControl & ELEKTOR_EXPLOSION) {
		e->explosion = EXPLOSION_HIGH << 16;
	} else {
		e->explosion -= e->explosion >> EXPLOSION_FALL;
	}
	// A 17-bit noise register, a step a line
	e->noise = e->noise ? e->noise >> 1 | ((e->noise ^ e->noise >> 3) & 1) << 16 : 1;
	int32_t const board = pvi + (e->noise & 1 ? e->explosion >> 16 : 0);
	for (int q = 0; q < 4; q++) {
		o->e.psgOwed += VC_LINE_PCK;
		int32_t sum = 0, steps = 0;
		for (; o->e.psgOwed >= STEP; o->e.psgOwed -= STEP, steps++) {
			for (int n = 0; n < 2; n++) {
				uint8_t level[3];
				elektorPsgStep(&o->e.psg[n], level);
				sum += psgLevels[level[0]] + psgLevels[level[1]] + psgLevels[level[2]];
			}
		}
		int16_t* const out = &o->samples[o->soundFrames * 2];
		int32_t const level = board + sum / steps;
		out[0] = out[1] = (int16_t) (level > INT16_MAX ? INT16_MAX : level);
		o->soundFrames++;
	}
}

// One line's sound: the square wave flips every N + 1 lines, N the period in 1FC7 (0 is off), a change
// to it waiting for the next flip
static void soundLine(struct Vc* o) {
	struct VcMachine* const m = &o->m;
	if (!m->soundPeriod) {
		m->soundPeriod = m->pvi[PVI_SOUND];
		m->soundCount = 0;
		m->soundLevel = 0;
	} else if (m->soundCount >= m->soundPeriod) {
		m->soundCount = 0;
		m->soundLevel ^= 1;
		m->soundPeriod = m->pvi[PVI_SOUND];
	} else {
		m->soundCount++;
	}
	int16_t const sample = (int16_t) (m->soundPeriod && m->soundLevel ? SOUND_HIGH : 0);
	if (o->soundFrames + 4 > VC_SOUND_MAX) return;
	if (o->elektor) {
		elektorSound(o, sample);
		return;
	}
	int16_t* const out = &o->samples[o->soundFrames * 2];
	out[0] = out[1] = sample;
	o->soundFrames++;
}

static void elektorProgram(struct Vc* o);

// Runs the 2650 to PCK `to`
static void run(struct Vc* o, int32_t to) {
	struct VcMachine* const m = &o->m;
	if (o->starting) {
		// The monitor hands over through the last of its register-restoring code, in its RAM at 08BB
		while (m->pck < to) {
			if (o->starting && (m->cpu.pc & 0x1FFF) == 0x08BB) elektorProgram(o);
			m->pck += vcCpuStep(o, &m->cpu) * VC_CYCLE_PCK;
		}
		return;
	}
	while (m->pck < to)
		m->pck += vcCpuStep(o, &m->cpu) * VC_CYCLE_PCK;
}

// A frame: the picture's lines, each drawn as it starts (so what the 2650 changes during a line shows on
// the next), then vertical reset
void vcRunFrame(struct Vc* o) {
	struct VcMachine* const m = &o->m;
	o->soundFrames = 0;
	for (int32_t line = 0; line < VC_LINES; line++) {
		if (line == 0) startPicture(o);
		if (line == VC_HEIGHT) startVrst(o);
		if (line < VC_HEIGHT) drawLine(o, line);
		run(o, (line + 1) * VC_LINE_PCK);
		soundLine(o);
	}
	m->pck -= VC_LINES * VC_LINE_PCK;
	m->frame++;
	if (o->elektor && o->e.motor && tapeNow(o) > o->e.tapeUsed + TAPE_HOLD) tapeStop(o);
}

// --- Loading, power and states

bool vcLoad(struct Vc* o, const uint8_t* rom, size_t size) {
	if (!size || size > 0x1800) return false;
	vcUnload(o);
	o->rom = malloc(size);
	if (!o->rom) return false;
	memcpy(o->rom, rom, size);
	o->romSize = (uint32_t) size;
	// The type by the CRC, or else by the size as MAME guesses it: RAM with 4K, the chess mapping beyond
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	if (inList(chessRoms, sizeof chessRoms / sizeof *chessRoms, crc)) {
		o->cart = VC_CART_CHESS;
	} else if (inList(ramRoms, sizeof ramRoms / sizeof *ramRoms, crc)) {
		o->cart = VC_CART_RAM;
	} else if (inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, crc)) {
		o->cart = VC_CART_ROM;
	} else {
		o->cart = size > 0x1000 ? VC_CART_CHESS : size > 0x800 ? VC_CART_RAM : VC_CART_ROM;
	}
	for (int p = 0; p < 2; p++)
		o->stick[p][0] = o->stick[p][1] = VC_STICK_CENTRE;
	return true;
}

bool vcElektorKnows(const uint8_t* file, size_t size) {
	if (size > 5 && file[0] == 2) {
		size_t const from = (size_t) file[1] << 8 | file[2], start = (size_t) file[3] << 8 | file[4];
		return from >= VC_ELEKTOR_RAM && from + size - 5 <= 0x2000 && start >= from && start < from + size - 5;
	}
	if (size >= 0x904 && size <= 0x2000 && file[0] == 0) {
		size_t const start = (size_t) file[1] << 8 | file[2];
		return start >= 0x8C0 && start < size;
	}
	return false;
}

// Copies of programs known to have lost their last byte, by size and CRC, and the byte. The one here ends
// within the branch that closes its starting code; the same code whole in ESS-010-9 has the byte.
static const struct { uint32_t size, crc; uint8_t last; } lost[] = { { 5874, 0x00D8860D, 0x52 } };

bool vcElektorLoad(struct Vc* o, const uint8_t monitor[VC_MONITOR_SIZE], const uint8_t* file, size_t size) {
	if (!vcElektorKnows(file, size)) return false;
	vcUnload(o);
	o->rom = malloc(size + 1);
	if (!o->rom) return false;
	memcpy(o->rom, file, size);
	o->romSize = (uint32_t) size;
	for (size_t i = 0; i < sizeof lost / sizeof *lost; i++)
		if (lost[i].size == size && lost[i].crc == (uint32_t) crc32(0, file, (uInt) size))
			o->rom[o->romSize++] = lost[i].last;
	memcpy(o->monitor, monitor, VC_MONITOR_SIZE);
	o->elektor = true;
	for (int p = 0; p < 2; p++)
		o->stick[p][0] = o->stick[p][1] = VC_STICK_CENTRE;
	return true;
}

void vcUnload(struct Vc* o) {
	o->elektor = false;
	wavTapeEject(&o->tape);
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
}

void vcReset(struct Vc* o) {
	vcCpuReset(&o->m.cpu);
}

// Runs the Elektor `frames` frames with these keys held
static void hold(struct Vc* o, int frames, uint8_t panel, uint16_t keys) {
	o->panel = panel;
	o->keys[0] = keys;
	o->keys[1] = 0;
	while (frames-- > 0)
		vcRunFrame(o);
}

// The Elektor's program put where its file says, as the monitor hands over to it: later than from a tape,
// so that what the monitor shows with the PVI doesn't go over the variables programs keep in its RAM
static void elektorProgram(struct Vc* o) {
	o->starting = false;
	uint8_t const* const f = o->rom;
	bool const tvc = f[0] == 2;
	uint32_t const from = tvc ? (uint32_t) f[1] << 8 | f[2] : 0;
	uint8_t const* const bytes = tvc ? f + 5 : f;
	uint32_t const count = tvc ? o->romSize - 5 : o->romSize;
	for (uint32_t i = tvc ? 0 : 0x8C0; i < count; i++) {
		// A snapshot's bytes from the I/O area are only what was read there
		if (from + i < 0x1C00 || from + i >= 0x1F00) busWrite(o, (uint16_t) (from + i), bytes[i]);
	}
}

// Power on to the program's first instructions, as a player gets there: the monitor comes up, Start
// readies it, and with the start address in its PC (08BE, where loading a tape puts it) PC then + run it
static void elektorStart(struct Vc* o) {
	uint16_t const keys[2] = { o->keys[0], o->keys[1] };
	uint8_t const panel = o->panel;
	hold(o, 10, 0, 0);
	hold(o, 5, VC_START, 0);
	hold(o, 10, 0, 0);
	bool const tvc = o->rom[0] == 2;
	busWrite(o, 0x08BE, o->rom[tvc ? 3 : 1]);
	busWrite(o, 0x08BF, o->rom[tvc ? 4 : 2]);
	// The PSU it gives the program: the interrupt inhibited (note 7)
	busWrite(o, 0x08B4, S2650_II);
	hold(o, 5, 0, VC_KEY_7);
	hold(o, 5, 0, 0);
	o->starting = true;
	for (int i = 0; i < 10 && o->starting; i++)
		hold(o, 1, 0, VC_KEY_0);
	o->starting = false;
	o->keys[0] = keys[0];
	o->keys[1] = keys[1];
	o->panel = panel;
}

void vcPower(struct Vc* o) {
	struct VcMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	if (o->randomRam) {
		// The PVI's RAM (the objects, their scratch bytes and the background, below its I/O and control
		// bytes), and a cartridge's RAM
		ramFillBytes(m->pvi, PVI_IO, 0xFF, RAMFILL_VIDEO);
		if (o->cart != VC_CART_ROM) ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_CART);
	}
	for (int i = 0; i < 4; i++)
		m->objRow[i] = -1;
	if (o->elektor) {
		memset(&o->e, 0, sizeof o->e);
		if (o->randomRam) ramFillBytes(o->e.ram, sizeof o->e.ram, 0xFF, RAMFILL_CART);
		elektorPsgPower(&o->e.psg[0]);
		elektorPsgPower(&o->e.psg[1]);
	}
	vcReset(o);
	if (o->elektor) elektorStart(o);
}

size_t vcStateSize(const struct Vc* o) {
	return sizeof stateMagic + sizeof(struct VcMachine) + (o->elektor ? sizeof(struct VcElektor) : 0);
}

void vcSaveState(const struct Vc* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
	if (o->elektor) memcpy(out + sizeof stateMagic + sizeof o->m, &o->e, sizeof o->e);
}

bool vcLoadState(struct Vc* o, const uint8_t* in, size_t size) {
	if (size < vcStateSize(o) || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct VcMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	if (o->elektor) {
		memcpy(&o->e, in + sizeof stateMagic + sizeof *m, sizeof o->e);
		elektorPsgLoaded(&o->e.psg[0]);
		elektorPsgLoaded(&o->e.psg[1]);
		o->e.motor &= 1;
		o->e.recording &= 1;
		// Read as a byte: a damaged state's 2 to 255 isn't a bool
		unsigned char gated;
		memcpy(&gated, &o->e.soundGated, 1);
		o->e.soundGated = gated != 0;
		if (o->e.psgOwed < 0 || o->e.psgOwed >= VC_LINE_PCK) o->e.psgOwed = 0;
	}
	vcCpuLoaded(&m->cpu);
	// Keep a crafted state's counts in range
	if (m->pck < 0 || m->pck >= VC_LINES * VC_LINE_PCK) m->pck = 0;
	for (int i = 0; i < 4; i++) {
		if (m->objRow[i] < -1 || m->objRow[i] >= 80) m->objRow[i] = -1;
		if (m->objWait[i] < 0 || m->objWait[i] > 0xFF) m->objWait[i] = 0;
		m->objDup[i] &= 1;
	}
	m->intreq &= 1;
	m->potFlag &= 1;
	m->soundLevel &= 1;
	return true;
}

// Notes on the sources:
// - The clones' own cartridges (MAME 0.289's lists for the CX 3000, the Database, the H-21, the MPU-1000
//   and the Rowtron) are known by their CRCs and mapped as those lists' types have them; the H-21's slot
//   differs from the VC 4000's only in its shape, as MAME has it.
// - Half brightness (halfBright) is WinArcadia's coding guide's: the screen and the bars at half
//   brightness on the Interton and others, at full on the Fountain and some more, the objects and the
//   score always at full. How much dimmer isn't given; half here. Off unless chosen, as before.
// - Power-On Memory's Random (ramfill.h) fills the PVI's bytes below its I/O and control bytes (the
//   objects, their scratch bytes and the background: RAM to the 2650) and a cartridge's 1K of RAM. The
//   I/O and control bytes at C0-CF are left clear, as the data sheet doesn't say what they come up as.
// - The Elektor TV Games Computer:
//   1. Its map is the expanded machine's, as RetroAchievements lists it (RAM 0800-1BFF, two 256-byte I/O
//      areas at 1D00 and 1E00, 1D00's mirrored at 1C00, the PVI at 1F00), which the library's programs
//      need: a dozen are larger than the kit's first 2K. MAME has RAM to 15FF and the PVI again at 1700.
//   2. The keys' places are MAME's; the programs agree.
//   3. The files (.tvc, .pgm) are as MAME's loader reads them.
//   4. The PSGs' registers, one address each from 1D00 and 1D10, are what the programs write there.
//   5. The keys' low four lines read as 1s: ESS-010-5 leaves for the monitor unless 1E8B reads more
//      than 0, with no key held; WinArcadia's guide says the same. Bits 7 and 5 there are the keys it
//      calls UC, which programs take as "back to the monitor", and LC.
//   6. 1E80 is the expanded machine's sound control, by the "TV Games Computer" book's code as WinArcadia's
//      guide quotes it: 04 is "PVI sound on", 10 "explosion on", 0 off. The monitor writes 0, and every
//      program that writes 04 sets the PVI's pitch. A program that never does was written for the kit
//      without the register, so it's heard as there. The explosion's sound (an analogue circuit) is a
//      guess: noise at full level while on, then falling over a quarter of a second. The other bits (28 and
//      C7 are written too) aren't known, nor is the PSGs' clock (the 2650's assumed). The other lines at
//      1D80-1DFF have nothing on them.
//   7. A program starts with the interrupt inhibited, which it can lift itself: ESS-009-3 and ESS-010-9
//      start with code in the PVI's RAM where their interrupt routine keeps its variables, so an
//      interrupt before they're done with it runs over them. That the monitor's own PSU for a program is
//      0 makes this an assumption about how they were started, not something measured.
//   8. The cassette port is by the monitor's own routines: it sends FF and 0 to 1DFF for a pulse's halves,
//      and counts the changes of 1DBF's bit 7. The interface passes the signal through, so a recording of a
//      real tape should do as well, but none was on hand. The recorder's own starting and stopping stands in
//      for the user's hand on it; changing or resetting rewinds the tape.
