/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "arcadia.h"
#include "ramfill.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The UVI's registers, in its own 128 bytes (1980-19FF): the alternate colours with REF and graphics
// mode, the screen and character colours with the pots' multiplexer and the characters' size, the
// objects' colours and sizes, the collisions and the pots
enum { UVI_ALT = 0x78, UVI_SCREEN = 0x79, UVI_OBJ34 = 0x7A, UVI_OBJ12 = 0x7B };
enum { UVI_COLLIDE_CHAR = 0x7C, UVI_COLLIDE_OBJECT = 0x7D, UVI_POT24 = 0x7E, UVI_POT13 = 0x7F };
// The RAM's bytes the UVI reads at its DMAs (and the one it writes): the objects' coordinates, the
// vertical offset, the sound's pitch with the colour mode, its volume with the row's shift, the DMA's
// number
enum { RAM_OBJECTS = 0xF0, RAM_OFFSET = 0xFC, RAM_PITCH = 0xFD, RAM_SOUND = 0xFE, RAM_ROW = 0xFF };
// The 2650 stops for each DMA's line from 60 microseconds before it (the specification's "tri-stating of
// the microprocessor bus after 60 usec")
enum { PAUSE_EARLY = 215 };
// The character field starts 88 clocks into the line (the specification's "shifted out 88 clocks after
// the rising edge of the horizontal reset"), 24 into the picture; each line is drawn when the beam gets
// there
enum { FIELD_CLOCK = 88, FIELD_X = 24 };
// An object's left edge in the picture from its horizontal coordinate, and its top line from its
// vertical one (MAME's offsets, which the specification doesn't give: 43 clocks before the field, and
// lines counted up from 256)
enum { OBJECT_X = FIELD_X - 43, OBJECT_TOP = 256 };
// A change to the pots' multiplexer takes 10 lines to show (MAME's delay; the conversion runs while the
// picture is drawn)
enum { POT_LINES = 10 };
// The noise's shift register as it starts (MAME's, from a recording of a PAL UVI)
enum { NOISE_START = 0xF0 };

// The UVI's own characters, in its mask ROM: 16 background shapes (from the specification's figure 9)
// and 40 digits, letters and signs (figure 10, its "standard" set), drawn here in 8 by 8 after those
// figures. The ROM itself hasn't been dumped. (The libretro core's on-screen keypad writes with them too.)
const char* const arcGlyphs[0x38][8] = {
	{ "........", "........", "........", "........", "........", "........", "........", "........" },
	{ "......##", ".....##.", "....##..", "...##...", "..##....", ".##.....", "##......", "#......." },
	{ "##......", ".##.....", "..##....", "...##...", "....##..", ".....##.", "......##", ".......#" },
	{ "########", "########", "########", "########", "########", "########", "########", "########" },
	{ "########", "########", "........", "........", "........", "........", "........", "........" },
	{ "......##", "......##", "......##", "......##", "......##", "......##", "......##", "......##" },
	{ "........", "........", "........", "........", "........", "........", "########", "########" },
	{ "##......", "##......", "##......", "##......", "##......", "##......", "##......", "##......" },
	{ "########", "########", "......##", "......##", "......##", "......##", "......##", "......##" },
	{ "########", "########", "##......", "##......", "##......", "##......", "##......", "##......" },
	{ "##......", "##......", "##......", "##......", "##......", "##......", "########", "########" },
	{ "......##", "......##", "......##", "......##", "......##", "......##", "########", "########" },
	{ ".......#", "......##", ".....###", "....####", "...#####", "..######", ".#######", "########" },
	{ "#.......", "##......", "###.....", "####....", "#####...", "######..", "#######.", "########" },
	{ "########", "#######.", "######..", "#####...", "####....", "###.....", "##......", "#......." },
	{ "########", ".#######", "..######", "...#####", "....####", ".....###", "......##", ".......#" },
	{ "..###...", ".##.##..", ".##.##..", ".##.##..", ".##.##..", ".##.##..", "..###...", "........" },
	{ "...##...", "..###...", "...##...", "...##...", "...##...", "...##...", "..####..", "........" },
	{ "..####..", ".##..##.", ".....##.", "....##..", "...##...", "..##....", ".######.", "........" },
	{ "..####..", ".##..##.", ".....##.", "...###..", ".....##.", ".##..##.", "..####..", "........" },
	{ "....##..", "...###..", "..####..", ".##.##..", ".######.", "....##..", "....##..", "........" },
	{ ".######.", ".##.....", ".#####..", ".....##.", ".....##.", ".##..##.", "..####..", "........" },
	{ "..####..", ".##.....", ".#####..", ".##..##.", ".##..##.", ".##..##.", "..####..", "........" },
	{ ".######.", ".....##.", "....##..", "...##...", "..##....", "..##....", "..##....", "........" },
	{ "..####..", ".##..##.", ".##..##.", "..####..", ".##..##.", ".##..##.", "..####..", "........" },
	{ "..####..", ".##..##.", ".##..##.", "..#####.", ".....##.", "....##..", "..###...", "........" },
	{ "...##...", "..####..", ".##..##.", ".##..##.", ".######.", ".##..##.", ".##..##.", "........" },
	{ ".#####..", ".##..##.", ".##..##.", ".#####..", ".##..##.", ".##..##.", ".#####..", "........" },
	{ "..####..", ".##..##.", ".##.....", ".##.....", ".##.....", ".##..##.", "..####..", "........" },
	{ ".####...", ".##.##..", ".##..##.", ".##..##.", ".##..##.", ".##.##..", ".####...", "........" },
	{ ".######.", ".##.....", ".##.....", ".#####..", ".##.....", ".##.....", ".######.", "........" },
	{ ".######.", ".##.....", ".##.....", ".#####..", ".##.....", ".##.....", ".##.....", "........" },
	{ "..####..", ".##..##.", ".##.....", ".##.###.", ".##..##.", ".##..##.", "..#####.", "........" },
	{ ".##..##.", ".##..##.", ".##..##.", ".######.", ".##..##.", ".##..##.", ".##..##.", "........" },
	{ "..####..", "...##...", "...##...", "...##...", "...##...", "...##...", "..####..", "........" },
	{ "....###.", ".....##.", ".....##.", ".....##.", ".....##.", ".##..##.", "..####..", "........" },
	{ ".##..##.", ".##.##..", ".####...", ".###....", ".####...", ".##.##..", ".##..##.", "........" },
	{ ".##.....", ".##.....", ".##.....", ".##.....", ".##.....", ".##.....", ".######.", "........" },
	{ "##...##.", "###.###.", "#######.", "##.#.##.", "##...##.", "##...##.", "##...##.", "........" },
	{ ".##..##.", ".###.##.", ".######.", ".##.###.", ".##..##.", ".##..##.", ".##..##.", "........" },
	{ "..####..", ".##..##.", ".##..##.", ".##..##.", ".##..##.", ".##..##.", "..####..", "........" },
	{ ".#####..", ".##..##.", ".##..##.", ".#####..", ".##.....", ".##.....", ".##.....", "........" },
	{ "..####..", ".##..##.", ".##..##.", ".##..##.", ".##.###.", ".##.##..", "..##.##.", "........" },
	{ ".#####..", ".##..##.", ".##..##.", ".#####..", ".####...", ".##.##..", ".##..##.", "........" },
	{ "..####..", ".##..##.", ".##.....", "..####..", ".....##.", ".##..##.", "..####..", "........" },
	{ ".######.", "...##...", "...##...", "...##...", "...##...", "...##...", "...##...", "........" },
	{ ".##..##.", ".##..##.", ".##..##.", ".##..##.", ".##..##.", ".##..##.", "..####..", "........" },
	{ ".##..##.", ".##..##.", ".##..##.", ".##..##.", ".##..##.", "..####..", "...##...", "........" },
	{ "##...##.", "##...##.", "##...##.", "##.#.##.", "#######.", "###.###.", "##...##.", "........" },
	{ ".##..##.", ".##..##.", "..####..", "...##...", "..####..", ".##..##.", ".##..##.", "........" },
	{ ".##..##.", ".##..##.", ".##..##.", "..####..", "...##...", "...##...", "...##...", "........" },
	{ ".######.", ".....##.", "....##..", "...##...", "..##....", ".##.....", ".######.", "........" },
	{ "........", "........", "........", "........", "........", "...##...", "...##...", "........" },
	{ "........", "........", "........", "........", "...##...", "...##...", "..##....", "........" },
	{ "........", "...##...", "...##...", ".######.", "...##...", "...##...", "........", "........" },
	{ "...##...", "..#####.", ".##.....", "..####..", ".....##.", ".#####..", "...##...", "........" },
};

// The cartridges known to be the Arcadia's (and its clones'), by CRC-32: MAME 0.289's software list and
// the No-Intro set
static const uint32_t knownRoms[] = {
	0x0076422E, 0x0739504D, 0x086EBC8C, 0x08D8B186, 0x0930CE04, 0x1241F128, 0x15436F39, 0x1B5BE22A,
	0x1CEC4B21, 0x1CF08155, 0x1F65B21E, 0x22624414, 0x296C8465, 0x306E39C1, 0x320B0A9D, 0x33C348C1,
	0x3FF224E5, 0x449E80CB, 0x4671B7F7, 0x4C885AF2, 0x4DA68DF8, 0x4F19FD9B, 0x4F538848, 0x560DAA7F,
	0x5E033F9C, 0x6289F607, 0x62C45881, 0x669632EC, 0x6818C8BD, 0x7666A712, 0x76E773FA, 0x77C19320,
	0x7832F7AD, 0x8169864E, 0x82D049D7, 0x83E6E40B, 0x88DEFACF, 0x8BF2DFA9, 0x8C0C456E, 0x9240891B,
	0x927C375A, 0x97060A54, 0x99AC48CA, 0x9DA024D3, 0xA0626E23, 0xA06F284B, 0xA23C7A01, 0xA615F068,
	0xA6BFFA9E, 0xA768C764, 0xAEB803E4, 0xB0B98A92, 0xB10A08B5, 0xB2B9B5D8, 0xBB88DAEA, 0xC91828CB,
	0xCA58B3F8, 0xCAA5F449, 0xDC0264B8, 0xDDCF5B2C, 0xDF0BF3FB, 0xDFB5DD55, 0xE0A9DD9A, 0xE3794A2C,
	0xE66F362D, 0xE84DF2EF, 0xE93938F6, 0xF3C08E19, 0xFC7EBA76, 0xFD2CF496, 0xFEF2AAE9,
};
// The golf game, whose last 2K is at 4000 (MAME's dump of 6K, and No-Intro's, padded to 8K)
static const uint32_t golfRoms[] = { 0xA23C7A01, 0x9DA024D3 };
// The Palladium's own cartridges, too big for the Emerson's 8K: the dictionary of 12K, a 4K program and two
// 4K word lists, whose slots its three parts were dumped from (MAME's set joined, and its two reordered
// dumps)
static const uint32_t palladiumRoms[] = { 0x6289F607, 0x0739504D };

static const char stateMagic[8] = { 'A', 'R', 'Q', 'A', 'R', 'C', 'S', '1' };

int arcLines(const struct Arc* o) {
	return o->pal ? ARC_LINES_PAL : ARC_LINES_NTSC;
}

int arcHeight(const struct Arc* o) {
	return arcLines(o) - ARC_VRST_LINES;
}

double arcFps(const struct Arc* o) {
	return (o->pal ? ARC_PCK_PAL : ARC_PCK_NTSC) / (ARC_LINE_PCK * arcLines(o));
}

double arcSoundHz(const struct Arc* o) {
	return (o->pal ? ARC_PCK_PAL : ARC_PCK_NTSC) / ARC_LINE_PCK;
}

static bool inList(const uint32_t* list, size_t count, uint32_t crc) {
	for (size_t i = 0; i < count; i++)
		if (list[i] == crc) return true;
	return false;
}

bool arcKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, crc);
}

unsigned arcModelFor(const uint8_t* rom, size_t size) {
	if (!size) return ARC_EMERSON;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	return inList(palladiumRoms, sizeof palladiumRoms / sizeof *palladiumRoms, crc) ? ARC_PALLADIUM : ARC_EMERSON;
}

// --- The bus

static uint8_t romAt(const struct Arc* o, uint32_t offset) {
	return offset < o->romSize ? o->rom[offset] : 0xFF;
}

static bool inVrst(const struct Arc* o) {
	return o->m.pck / ARC_LINE_PCK >= arcHeight(o);
}

// The pots' multiplexer as the A/D converters see it, once a change has had its 10 lines
static uint8_t potSelect(struct Arc* o) {
	struct ArcMachine* const m = &o->m;
	if (m->pck >= m->potAt) {
		m->potSel = (uint8_t) (m->uvi[UVI_SCREEN] >> 6 & 1);
		m->potAt = INT32_MAX;
	}
	return m->potSel;
}

// The UVI's CE area (1900-197F): the controllers' keypads, a column of four keys a byte, and the
// console's buttons
static uint8_t selectRead(const struct Arc* o, unsigned offset) {
	switch (offset) {
	case 0: case 1: case 2: return (uint8_t) (o->keys[0] >> (4 * offset) & 0x0F);
	case 4: case 5: case 6: return (uint8_t) (o->keys[1] >> (4 * (offset - 4)) & 0x0F);
	// The Palladium's four more keys (13 to 16, bits 0 to 3)
	case 3: return o->model == ARC_PALLADIUM ? (uint8_t) (o->keys[0] >> 12) : 0;
	case 7: return o->model == ARC_PALLADIUM ? (uint8_t) (o->keys[1] >> 12) : 0;
	case 8: return o->panel;
	default: return 0;
	}
}

static uint8_t uviRead(struct Arc* o, uint16_t a) {
	struct ArcMachine* const m = &o->m;
	switch (a >> 8 & 3) {
	case 0: return m->ram[a & 0xFF];
	case 2: return m->ram[0x100 | (a & 0xFF)];
	default: break;
	}
	if (!(a & 0x80)) return selectRead(o, a & 0x7F);
	unsigned const r = a & 0x7F;
	uint8_t v;
	switch (r) {
	case UVI_COLLIDE_CHAR:
		v = (uint8_t) (0xF0 | m->collideChar);
		m->collideChar = 0x0F;
		return v;
	case UVI_COLLIDE_OBJECT:
		v = (uint8_t) (0xC0 | m->collideObject);
		m->collideObject = 0x3F;
		return v;
	case UVI_POT13:
		return inVrst(o) ? o->stick[0][potSelect(o)] : 0xFF;
	case UVI_POT24:
		return inVrst(o) ? o->stick[1][potSelect(o)] : 0xFF;
	default:
		return m->uvi[r];
	}
}

static void uviWrite(struct Arc* o, uint16_t a, uint8_t v) {
	struct ArcMachine* const m = &o->m;
	switch (a >> 8 & 3) {
	case 0: m->ram[a & 0xFF] = v; return;
	case 2: m->ram[0x100 | (a & 0xFF)] = v; return;
	default: break;
	}
	if (!(a & 0x80)) return;
	unsigned const r = a & 0x7F;
	if (r == UVI_SCREEN && ((m->uvi[r] ^ v) & 0x40)) {
		potSelect(o);
		m->potAt = m->pck + POT_LINES * ARC_LINE_PCK;
	}
	m->uvi[r] = v;
}

// The 2650's 15-bit address: the cartridge's first 4K at 0000, the UVI at 1000-1FFF (A10 and A11 aren't
// decoded), the cartridge's next 4K at 2000 and the one after at 3000 (the UVI again for a smaller
// cartridge); A14 isn't decoded either, except by the golf game's cartridge, which puts its last 2K at
// 4000
// The Palladium decodes the whole 32K: the UVI at 1800-1BFF only, and the cartridge everywhere else, its
// 4K pieces in the order WinArcadia's guide gives (the first four at the start of each 8K page, the next
// three at the second halves of the last three, then 2K at 1000 and 1K at 1C00)
static uint8_t palladiumRead(struct Arc* o, uint16_t a) {
	static const uint16_t piece[8] = { 0x0000, 0x7000, 0x1000, 0x4000, 0x2000, 0x5000, 0x3000, 0x6000 };
	a &= 0x7FFF;
	if (a >> 12 == 1) {
		if (a < 0x1800) return romAt(o, 0x7000 | (a & 0x07FFu));
		if (a >= 0x1C00) return romAt(o, 0x7800 | (a & 0x03FFu));
		return uviRead(o, a & 0x3FF);
	}
	return romAt(o, piece[a >> 12] | (a & 0x0FFFu));
}

static uint8_t busRead(struct Arc* o, uint16_t a) {
	if (o->golf && (a & 0x7000) == 0x4000) return romAt(o, 0x1000 | (a & 0x0FFFu));
	if (o->model == ARC_PALLADIUM) return palladiumRead(o, a);
	a &= 0x3FFF;
	switch (a >> 12) {
	case 0: return romAt(o, a);
	case 2: return romAt(o, 0x1000 | (a & 0x0FFFu));
	case 3:
		if (o->romSize > 0x2000) return romAt(o, 0x2000 | (a & 0x0FFFu));
		return uviRead(o, a & 0x3FF);
	default: return uviRead(o, a & 0x3FF);
	}
}

static void busWrite(struct Arc* o, uint16_t a, uint8_t v) {
	if (o->golf && (a & 0x7000) == 0x4000) return;
	if (o->model == ARC_PALLADIUM) {
		if ((a & 0x7C00) == 0x1800) uviWrite(o, a & 0x3FF, v);
		return;
	}
	a &= 0x3FFF;
	if ((a >> 12) == 1 || ((a >> 12) == 3 && o->romSize <= 0x2000)) uviWrite(o, a & 0x3FF, v);
}

// The 2650's pins: no I/O ports or interrupts are wired; SENSE is the vertical reset
#define S2650_NAME(x) arcCpu##x
#define S2650_BUS struct Arc
#define S2650_READ(m, a) busRead((m), (uint16_t) (a))
#define S2650_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define S2650_REDC(m) ((void) (m), 0)
#define S2650_REDD(m) ((void) (m), 0)
#define S2650_WRTC(m, v) ((void) (m), (void) (v))
#define S2650_WRTD(m, v) ((void) (m), (void) (v))
#define S2650_REDE(m, port) ((void) (m), (void) (port), 0)
#define S2650_WRTE(m, port, v) ((void) (m), (void) (port), (void) (v))
#define S2650_SENSE(m) (inVrst(m) ? 1 : 0)
#define S2650_INTREQ(m) ((void) (m), 0)
#define S2650_VECTOR(m) ((void) (m), 0)
#include "s2650/s2650.inc"

// --- The UVI

// What each DMA reads besides the characters: the sound's pitch with the colour mode, its volume with
// the row's shift. Setting the noise on starts its shift register again.
static void takeSound(struct ArcMachine* m) {
	uint8_t const fe = m->ram[RAM_SOUND];
	if ((fe & ~m->fe) & 0x10) m->noise = NOISE_START;
	m->fd = m->ram[RAM_PITCH];
	m->fe = fe;
}

// The UVI's DMAs on picture line `line`: number 15 on the first line, taking the objects' coordinates
// and the vertical offset; then one at the start of each row of characters (0-12, and 0-12 again from
// the second RAM when REF is set), and 13 after the last
static void dma(struct Arc* o, int32_t line) {
	struct ArcMachine* const m = &o->m;
	if (line == 0) {
		for (int i = 0; i < 4; i++) {
			m->objV[i] = m->ram[RAM_OBJECTS + 2 * i];
			m->objH[i] = m->ram[RAM_OBJECTS + 2 * i + 1];
		}
		m->offset = m->ram[RAM_OFFSET];
		m->ram[RAM_ROW] = 0xFF;
		takeSound(m);
		m->rowLine = (uint8_t) ~m->offset;
		m->row = -1;
		m->rowHeight = 0;
		// The collision bits are set again at the end of vertical reset
		m->collideChar = 0x0F;
		m->collideObject = 0x3F;
	}
	if (line != m->rowLine || m->row >= 26) return;
	int const rows = (m->uvi[UVI_ALT] & 0x40) ? 26 : 13;
	if (m->row + 1 < rows) {
		m->row++;
		uint8_t const* const src = &m->ram[(m->row >= 13 ? 0x100 : 0) + (m->row % 13) * 16];
		memcpy(m->codes, src, sizeof m->codes);
		m->ram[RAM_ROW] = (uint8_t) (0xF0 | m->row % 13);
		m->rowHeight = (m->uvi[UVI_SCREEN] & 0x80) ? 8 : 16;
		m->rowLine += m->rowHeight;
	} else {
		m->ram[RAM_ROW] = 0xFD;
		m->row = 26;
		m->rowLine = INT32_MAX;
	}
	takeSound(m);
}

// The next line with a DMA after `line`, for the 2650's pause (the next frame's first line if none)
static int32_t nextDma(const struct Arc* o, int32_t line) {
	if (o->m.rowLine > line && o->m.rowLine < arcHeight(o)) return o->m.rowLine;
	return arcLines(o);
}

// Which objects' bits clear in 1FD when they overlap (bit 0 objects 1 and 2, 1 1 and 3, 2 1 and 4, 3 2
// and 3, 4 2 and 4, 5 3 and 4)
static uint8_t pairBits(unsigned objects) {
	static const uint8_t pairs[6][2] = { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 2 }, { 1, 3 }, { 2, 3 } };
	uint8_t bits = 0;
	for (int p = 0; p < 6; p++)
		if ((objects >> pairs[p][0] & 1) && (objects >> pairs[p][1] & 1)) bits |= (uint8_t) (1 << p);
	return bits;
}

// Draws picture line `line`: the screen colour, the row of characters (if one is being shown), then
// the objects over them, noting the collisions
static void drawLine(struct Arc* o, int32_t line) {
	struct ArcMachine* const m = &o->m;
	uint8_t const* const u = m->uvi;
	uint8_t* const out = &o->picture[line * ARC_WIDTH];
	// Each clock's video: bits 0-3 the objects', bit 4 the characters' (with 8 clocks of margin each
	// side)
	enum { MARGIN = 8 };
	uint8_t video[ARC_WIDTH + 2 * MARGIN];
	memset(video, 0, sizeof video);
	memset(out, u[UVI_SCREEN] & 7, ARC_WIDTH);
	int32_t const rowStart = m->rowLine == INT32_MAX ? INT32_MAX : m->rowLine - m->rowHeight;
	if (m->row >= 0 && m->row < 26 && line >= rowStart && line < m->rowLine) {
		int const fontLine = (int) (line - rowStart) >> (m->rowHeight == 16);
		bool graphics = u[UVI_ALT] & 0x80;
		bool const mode1 = m->fd & 0x80;
		int x = FIELD_X + (m->fe >> 5);
		for (int j = 0; j < 16; j++, x += 8) {
			uint8_t const code = m->codes[j];
			uint8_t bits;
			if ((code & 0x7F) == 0x40) {
				// 11000000 starts graphics mode, 01000000 ends it; both are blank
				graphics = code & 0x80;
				bits = 0;
			} else if (graphics) {
				bits = o->blocks[code & 0x3F][fontLine >= 4];
			} else if ((code & 0x3F) >= 0x38) {
				bits = u[(code & 7) << 3 | fontLine];
			} else {
				bits = o->font[code & 0x3F][fontLine];
			}
			// Mode 0: the code's top two bits are C1 and C2 of the character's colour, C3 is the
			// character colour's; the screen colour around it. Mode 1: bit 6 picks the character colour
			// or its alternate, bit 7 the screen colour or its alternate.
			uint8_t fore, back;
			if (mode1) {
				fore = (uint8_t) (((code & 0x40) ? u[UVI_SCREEN] : u[UVI_ALT]) >> 3 & 7);
				back = (uint8_t) (((code & 0x80) ? u[UVI_SCREEN] : u[UVI_ALT]) & 7);
			} else {
				fore = (uint8_t) ((code >> 5 & 6) | (u[UVI_SCREEN] >> 3 & 1));
				back = (uint8_t) (u[UVI_SCREEN] & 7);
			}
			for (int b = 0; b < 8; b++) {
				int const px = x + b;
				bool const on = bits & (0x80 >> b);
				if (px < ARC_WIDTH) out[px] = on ? fore : back;
				if (on && px < ARC_WIDTH + MARGIN) video[px + MARGIN] |= 0x10;
			}
		}
	}
	uint8_t colour[4];
	for (int i = 0; i < 4; i++) {
		uint8_t const reg = u[i < 2 ? UVI_OBJ12 : UVI_OBJ34];
		colour[i] = (uint8_t) ((i & 1) ? reg & 7 : reg >> 3 & 7);
		bool const small = reg & ((i & 1) ? 0x40 : 0x80);
		int32_t const top = OBJECT_TOP - m->objV[i];
		int32_t const height = small ? 8 : 16;
		if (line < top || line >= top + height || m->objH[i] > ARC_LINE_PCK) continue;
		uint8_t const shape = u[i << 3 | (int) ((line - top) >> !small)];
		int const x = OBJECT_X + m->objH[i];
		for (int b = 0; b < 8; b++) {
			int const px = x + b;
			if ((shape & (0x80 >> b)) && px >= -MARGIN && px < ARC_WIDTH + MARGIN)
				video[px + MARGIN] |= (uint8_t) (1 << i);
		}
	}
	for (int px = -MARGIN; px < ARC_WIDTH + MARGIN; px++) {
		unsigned const v = video[px + MARGIN];
		unsigned const objects = v & 0x0F;
		if (!objects) continue;
		if (v & 0x10) m->collideChar &= (uint8_t) ~objects;
		if (objects & (objects - 1)) m->collideObject &= (uint8_t) ~pairBits(objects);
		if (px < 0 || px >= ARC_WIDTH) continue;
		// The objects' colours are wired-OR, over the characters
		uint8_t c = 0;
		for (int i = 0; i < 4; i++)
			if (objects >> i & 1) c |= colour[i];
		out[px] = c;
	}
}

// One line's sound: the square wave flips (and the noise steps) every N+1 lines, N the pitch (0 is
// off); the wave, the noise, or the wave AND the noise, is put out at the volume
static void soundLine(struct Arc* o) {
	struct ArcMachine* const m = &o->m;
	uint8_t const n = m->fd & 0x7F;
	int16_t sample = 0;
	if (n) {
		if (++m->soundCount > n) {
			m->soundCount = 0;
			m->tone ^= 1;
			unsigned const bit = (m->noise ^ m->noise >> 4) & 1;
			m->noise = (uint16_t) (m->noise >> 1 | bit << 8);
		}
		bool const tone = m->fe & 0x08, noise = m->fe & 0x10;
		unsigned const noiseBit = m->noise & 1;
		unsigned const on = tone && noise ? (m->tone & noiseBit) : tone ? m->tone : noise ? noiseBit : 0;
		if (on) sample = (int16_t) ((m->fe & 7) * 4096);
	} else {
		m->soundCount = 0;
	}
	if (o->soundFrames >= ARC_SOUND_MAX) return;
	int16_t* const out = &o->samples[o->soundFrames * 2];
	out[0] = out[1] = sample;
	o->soundFrames++;
}

// Runs the 2650 to PCK `to`, stopping for the DMAs
static void run(struct Arc* o, int32_t to) {
	struct ArcMachine* const m = &o->m;
	while (m->pck < to) {
		if (m->pck >= m->pauseFrom && m->pck < m->pauseTo) {
			m->pck = m->pauseTo < to ? m->pauseTo : to;
			continue;
		}
		m->pck += arcCpuStep(o, &m->cpu) * ARC_CYCLE_PCK;
	}
}

void arcRunFrame(struct Arc* o) {
	struct ArcMachine* const m = &o->m;
	int32_t const lines = arcLines(o), height = arcHeight(o);
	o->soundFrames = 0;
	for (int32_t line = 0; line < lines; line++) {
		int32_t const start = line * ARC_LINE_PCK;
		if (line < height) {
			dma(o, line);
			run(o, start + FIELD_CLOCK);
			drawLine(o, line);
		}
		run(o, start + ARC_LINE_PCK);
		int32_t const next = nextDma(o, line);
		m->pauseFrom = next * ARC_LINE_PCK - PAUSE_EARLY;
		m->pauseTo = next * ARC_LINE_PCK + ARC_LINE_PCK;
		soundLine(o);
	}
	int32_t const frame = lines * ARC_LINE_PCK;
	// A pot change whose lines have passed shows now, as on the console, rather than whenever the pots are
	// next read: its time would otherwise go on falling a frame each frame until it wrapped
	if (m->potAt != INT32_MAX && m->pck >= m->potAt) potSelect(o);
	m->pck -= frame;
	m->pauseFrom -= frame;
	m->pauseTo -= frame;
	if (m->potAt != INT32_MAX) m->potAt -= frame;
	m->frame++;
}

// --- Loading, power and states

static void makeFonts(struct Arc* o) {
	for (int c = 0; c < 0x38; c++)
		for (int r = 0; r < 8; r++) {
			uint8_t bits = 0;
			for (int b = 0; b < 8; b++)
				if (arcGlyphs[c][r][b] == '#') bits |= (uint8_t) (0x80 >> b);
			o->font[c][r] = bits;
		}
	// Graphics mode: each code's six bits are blocks of 3, 3 and 2 clocks, D2-D0 the top half (left to
	// right) and D5-D3 the bottom
	for (int c = 0; c < 0x40; c++)
		for (int half = 0; half < 2; half++) {
			unsigned const d = (unsigned) c >> (3 * half);
			o->blocks[c][half] = (uint8_t) (((d & 4) ? 0xE0 : 0) | ((d & 2) ? 0x1C : 0) | ((d & 1) ? 0x03 : 0));
		}
}

bool arcLoad(struct Arc* o, const uint8_t* rom, size_t size) {
	// The Emerson's map reaches 12K; a file of up to 16K (an over-dump) is taken, its last 4K never read
	if (!size || size > (o->model == ARC_PALLADIUM ? 0x7C00u : 0x4000u)) return false;
	arcUnload(o);
	o->rom = malloc(size);
	if (!o->rom) return false;
	memcpy(o->rom, rom, size);
	o->romSize = (uint32_t) size;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	o->golf = inList(golfRoms, sizeof golfRoms / sizeof *golfRoms, crc);
	makeFonts(o);
	for (int p = 0; p < 2; p++)
		o->stick[p][0] = o->stick[p][1] = 0x70;
	return true;
}

void arcUnload(struct Arc* o) {
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
}

void arcReset(struct Arc* o) {
	arcCpuReset(&o->m.cpu);
}

void arcPower(struct Arc* o) {
	struct ArcMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	if (o->randomRam) {
		// The UVI's 512 bytes and its eight programmable characters (its registers it keeps as they are)
		ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_MAIN);
		ramFillBytes(m->uvi, 0x40, 0xFF, RAMFILL_GRAPHICS);
	}
	m->collideChar = 0x0F;
	m->collideObject = 0x3F;
	m->noise = NOISE_START;
	m->rowLine = INT32_MAX;
	m->row = 26;
	m->rowHeight = 16;
	m->potAt = INT32_MAX;
	// The first frame's DMA 15 stops the 2650 for its first line
	m->pauseFrom = -PAUSE_EARLY;
	m->pauseTo = ARC_LINE_PCK;
	arcReset(o);
}

size_t arcStateSize(const struct Arc* o) {
	(void) o;
	return sizeof stateMagic + sizeof(struct ArcMachine);
}

void arcSaveState(const struct Arc* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
}

bool arcLoadState(struct Arc* o, const uint8_t* in, size_t size) {
	if (size < arcStateSize(o) || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct ArcMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	arcCpuLoaded(&m->cpu);
	// Keep a crafted state's counts in range
	if (m->pck < 0 || m->pck >= arcLines(o) * ARC_LINE_PCK) m->pck = 0;
	if (m->row < -1 || m->row > 26) m->row = 26;
	// 0 is a frame's own value before its first row
	if (m->rowHeight != 0 && m->rowHeight != 8 && m->rowHeight != 16) m->rowHeight = 16;
	if (m->rowLine < 0) m->rowLine = INT32_MAX;
	m->potSel &= 1;
	m->noise &= 0x1FF;
	// A pot change still to show comes at most its lines after now
	if (m->potAt != INT32_MAX && (m->potAt < 0 || m->potAt > m->pck + POT_LINES * ARC_LINE_PCK)) m->potAt = INT32_MAX;
	return true;
}

// Notes on the sources:
// - The Palladium Video-Computer-Game (ARC_PALLADIUM) has no document of Neckermann's here. Its keypads
//   (16 keys, 13 to 16 on bits 0-3 of 1903 and 1907) are MAME's arcadia.cpp's; its memory map (the UVI
//   at 1800-1BFF only, the cartridge everywhere else, up to 31K) and the order its pieces are put in are
//   WinArcadia's coding guide's, which says no cartridge over 12K is known. MAME puts a 12K cartridge's
//   third 4K at 3000, the guide at 4000: the dictionary's program reads its second word list at 4000
//   (with it at 3000 that list's name comes out garbled), so the guide's order is taken. Which
//   cartridges are the Palladium's own (the dictionary) is MAME's list's.
// - Power-On Memory's Random (ramfill.h) fills the UVI's 512 bytes of RAM (with the objects' places and
//   the sound's bytes at 18F0-18FF, which are RAM too) and its eight programmable characters at
//   1980-19BF. The registers from 19C0 on are left clear: the specification doesn't say what they hold
//   at power on. The reset button keeps them all.
