/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "vectrex.h"
#include "ramfill.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The machine running, for the chips' pins
static struct Vx* vx;

// The cartridges MAME's list has (CRC-32s)
static const uint32_t knownRoms[] = {
	0x021796DB, 0x02F41733, 0x050BD949, 0x05838962, 0x05F6D6FC, 0x09B7DAEB, 0x0F11CE0C, 0x13A35C8A,
	0x1C6B030E, 0x1E29EC6B, 0x22CCD2BA, 0x2A9B2FE5, 0x2ADC4EAA, 0x2EE20103, 0x34A98132, 0x3768D8C3,
	0x4BB13472, 0x4DE1F06B, 0x521107C3, 0x563F846B, 0x569B50E7, 0x5799BFDE, 0x59665F3D, 0x5B46E44B,
	0x5C4611C8, 0x62A61843, 0x62F062FE, 0x675631E7, 0x69DBA2BE, 0x6C1AFA52, 0x6D509566, 0x707C8FFE,
	0x7297E815, 0x7967A8CB, 0x7A21E5EB, 0x7D709DA2, 0x8041BD7A, 0x825987E3, 0x8617C304, 0x863B89E8,
	0x881B27C5, 0x8C967871, 0x92709B11, 0x95188F66, 0x9C5410BE, 0x9D47924B, 0x9DCFD5B7, 0x9F623F4D,
	0x9F62E167, 0xA00ED3D6, 0xA2FA649B, 0xA3BE5AFF, 0xA7471784, 0xA97F6C31, 0xAACF1D20, 0xAD844645,
	0xAFEFA29C, 0xB2313487, 0xB7510971, 0xBB4791F1, 0xBD4DA4C2, 0xC10F37D8, 0xC25F2E0E, 0xC8B02B4E,
	0xC8E2F247, 0xC9039623, 0xD1E0268F, 0xDA1AC0DB, 0xE61A7DE3, 0xE6EAF7C4, 0xE98AB5A2, 0xEAFE2455,
	0xF1B1DE78, 0xF5B3B374, 0xFE9A501A,
};
// The games that want the 3D imager in the second outlet, and the light pen (MAME's list's)
static const uint32_t imagerRoms[] = { 0x050BD949, 0x863B89E8, 0x92709B11, 0xB2313487 };
static const uint32_t penRoms[] = { 0x9F62E167, 0xAFEFA29C, 0xC8E2F247 };
// The two that speak through the speech add-on in the second outlet (note 21)
static const uint32_t speechRoms[] = { 0x59665F3D, 0x62F062FE };
// The one whose disc has the narrow red
static const uint32_t narrowRedRoms[] = { 0xB2313487 };
// The one with 2K of RAM at $2000
static const uint32_t ram2000Roms[] = { 0x9F62E167 };
static const char stateMagic[8] = { 'A', 'R', 'Q', 'V', 'E', 'C', 'X', '3' };
// A state whose picture is at a larger scale: this, its last byte the scale's digit
static const char scaledMagic[8] = { 'A', 'R', 'Q', 'V', 'X', 'S', '3', '1' };

// Port B's lines: the multiplexer off (/SWITCH), its channel (bits 2-1: Y, zero reference, brightness,
// sound), the PSG's BC1 and BDIR, the comparator's output (an input), the cartridge's bank line, RAMP
// (low while the integrators run)
enum { PB_SWITCH = 0x01, PB_SELECT = 0x06, PB_BC1 = 0x08, PB_BDIR = 0x10, PB_COMPARE = 0x20, PB_BANK = 0x40,
	PB_RAMP = 0x80 };
// The integrators stop at their supply's limits, a little past the screen's edges (half the screen is
// 95,325 steps high and 71,494 wide)
enum { BEAM_LIMIT = 131072 };
// Steps of the integrators to 1/16 pixels: MAME's scale (a DAC step for a cycle moves the beam 550/65536
// of its 400 by 300 screen) on this 480 by 360 one, so 2640/65536 of a 1/16 pixel a step a quarter cycle
enum { BEAM_SCALE = 2640, CENTRE_X = VX_WIDTH / 2 * 16, CENTRE_Y = VX_HEIGHT / 2 * 16 };
// A spot lit that long stops getting brighter
enum { DWELL_LIMIT = 1 << 20 };
// Each PSG level's output, GI's steps of 3 dB, at half the Intellivision's scale
static const int16_t psgLevels[16] = {
	0, 51, 72, 102, 145, 205, 290, 410, 580, 820, 1159, 1639, 2318, 3278, 4636, 6556,
};
// The DAC's sound, a step of its signed value
enum { DAC_LEVEL = 64 };

// The light pen sees a lit beam passing within 3 pixels of where it's held (in the integrators' steps),
// and holds IO7 low for 15 cycles (10 us) after it last saw it
enum { PEN_REACH = 3 * 16 * 65536 / BEAM_SCALE, PEN_GLOW = 15 };

// The imager's disc. Its motor, on while the PSG's port drives IO6 low, would spin it up to 40 turns a
// second, a 2^20-cycle (0.7 s) time constant; off, it slows with a 2^22-cycle (2.8 s) one. The index mark
// that holds IO7 low is the last 32nd of a turn before 0.
#define DISC_TOP (UINT64_MAX / (VX_HZ / 40))
enum { DISC_SPIN_UP = 20, DISC_SPIN_DOWN = 22, DISC_MARK_SHIFT = 59 };
// A disc's black half covers one eye while its coloured half passes the other, the first half turn
// after the index the right eye's. Each half has three colours: where the second and third begin in it
// (of 2^32), and the colours (FILTER_*), from MAME's figures for the two discs.
enum { FILTER_RED, FILTER_GREEN, FILTER_BLUE };
static const struct {
	uint32_t edge[2];
	uint8_t filter[3];
} discs[2] = {
	[VX_DISC_EVEN] = { { 1401018332, 2838973383 }, { FILTER_BLUE, FILTER_GREEN, FILTER_RED } },
	[VX_DISC_NARROW_RED] = { { 1453416933, 1791860356 }, { FILTER_BLUE, FILTER_RED, FILTER_GREEN } },
};
// What a filter lets through of the beam's white, red, green and blue
static const uint8_t filters[3][3] = { { 255, 48, 48 }, { 48, 255, 128 }, { 64, 96, 255 } };

// The cartridge's 1-Wire EEPROM: what it waits for or is doing (idle until a reset; a ROM command, a
// ROM code to match, a search, its ROM code going out; a memory command, its address, data coming in,
// data going out, a validation key)
enum { WIRE_IDLE, WIRE_ROM, WIRE_MATCH, WIRE_SEARCH, WIRE_ROM_OUT, WIRE_FUNCTION, WIRE_ADDRESS, WIRE_DATA,
	WIRE_SEND, WIRE_KEY, WIRE_PHASES };
// Its time (cycles): the line held low 480 us or more is a reset, after which it answers 30 us later with
// a presence pulse of 120 us; it reads a bit 30 us after the line falls, and holds it low 30 us to send a 0
enum { WIRE_RESET = 720, WIRE_WAIT = 45, WIRE_PRESENCE = 180, WIRE_SAMPLE = 45, WIRE_HOLD = 45 };
// Its ROM code: the DS2430A's family (14h), a serial number, and their CRC (X^8 + X^5 + X^4 + 1)
static const uint8_t wireRom[8] = { 0x14, 0x56, 0x45, 0x43, 0x54, 0x52, 0x58, 0xDA };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

double vxFps(void) {
	return (double) VX_HZ / VX_FRAME;
}

double vxSoundHz(void) {
	return (double) VX_HZ / VX_SOUND_TICK;
}

bool vxKnows(const uint8_t* rom, size_t size) {
	if (!size) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size));
}

unsigned vxAccessoryFor(const uint8_t* rom, size_t size) {
	if (!size) return VX_CONTROLLER;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	if (inList(imagerRoms, sizeof imagerRoms / sizeof *imagerRoms, crc)) return VX_IMAGER;
	if (inList(penRoms, sizeof penRoms / sizeof *penRoms, crc)) return VX_LIGHT_PEN;
	if (inList(speechRoms, sizeof speechRoms / sizeof *speechRoms, crc)) return VX_SPEECH;
	return VX_CONTROLLER;
}

unsigned vxFirstFor(const uint8_t* rom, size_t size) {
	// MAME's enginean, GCE's prototype: its menu is picked from with the pen, through FIRQ
	return size && (uint32_t) crc32(0, rom, (uInt) size) == 0xFE9A501A ? VX_LIGHT_PEN : VX_CONTROLLER;
}

unsigned vxDiscFor(const uint8_t* rom, size_t size) {
	if (!size) return VX_DISC_EVEN;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	bool const narrowRed = inList(narrowRedRoms, sizeof narrowRedRoms / sizeof *narrowRedRoms, crc);
	return narrowRed ? VX_DISC_NARROW_RED : VX_DISC_EVEN;
}

// Whether a cartridge (32K at most) talks to a 1-Wire EEPROM on PB6: its code sends the Copy Scratchpad
// command (LDA #$55) with its validation key (LDA #$A5) just after, a Skip ROM (LDA #$CC) a little before
static bool hasEeprom(const uint8_t* rom, size_t size) {
	if (size > 0x8000) return false;
	for (size_t i = 0; i + 10 <= size; i++) {
		if (rom[i] != 0x86 || rom[i + 1] != 0x55) continue;
		bool key = false, skip = false;
		for (size_t j = i + 2; j + 1 < i + 10; j++) {
			key |= rom[j] == 0x86 && rom[j + 1] == 0xA5;
		}
		for (size_t j = i > 64 ? i - 64 : 0; j + 1 < i; j++) {
			skip |= rom[j] == 0x86 && rom[j + 1] == 0xCC;
		}
		if (key && skip) return true;
	}
	return false;
}

// A port's byte as the DAC takes it: two's complement
static inline int8_t asSigned(uint8_t v) {
	return (int8_t) (v - ((v & 0x80) << 1));
}

// --- The picture

// How bright a spot shows for the energy put into it: rising to white as the phosphor saturates
// (E / (E + 200)), through a square root so dim lines still show. A line at full brightness drawn at a
// pixel a cycle gets 222 (shows at 184), at a fifth of that speed 1111 (234); half brightness halves it.
static uint8_t brightness(int32_t energy) {
	if (energy <= 0) return 0;
	uint32_t const n = (uint32_t) ((uint64_t) 65025 * (uint32_t) energy / ((uint32_t) energy + 200));
	uint32_t r = 0;
	for (uint32_t bit = 128; bit; bit >>= 1) {
		if ((r + bit) * (r + bit) <= n) r += bit;
	}
	return (uint8_t) r;
}

// The tile a pixel is in
static inline size_t tileOf(const struct Vx* o, int32_t x, int32_t y) {
	return (size_t) (y / VX_TILE_LINES) * VX_TILE_COLUMNS + (size_t) (x / o->tileWidth);
}

static inline void plot(struct Vx* o, int32_t x, int32_t y, uint8_t b) {
	if ((uint32_t) x < (uint32_t) o->width && (uint32_t) y < (uint32_t) o->height) {
		uint8_t* const p = &o->picture[y * o->width + x];
		if (*p < b) *p = b;
		o->lit[0][tileOf(o, x, y)] = 1;
	}
}

// With the imager: the light through the disc's colour (ink: the eye times 3 plus the colour's place on
// the disc) into that eye's picture
static inline void plotInk(struct Vx* o, int32_t x, int32_t y, uint8_t b, unsigned ink) {
	if ((uint32_t) x < (uint32_t) o->width && (uint32_t) y < (uint32_t) o->height) {
		unsigned const eye = ink / 3;
		const uint8_t* const filter = filters[discs[o->disc].filter[ink % 3]];
		size_t const plane = o->plane;
		uint8_t* const p = &o->eyes[eye * 3 * plane + (size_t) y * (size_t) o->width + (size_t) x];
		for (unsigned c = 0; c < 3; c++) {
			uint8_t const v = (uint8_t) (b * filter[c] / 255);
			if (p[c * plane] < v) p[c * plane] = v;
		}
		o->lit[eye][tileOf(o, x, y)] = 1;
	}
}

static inline void plotAny(struct Vx* o, int32_t x, int32_t y, uint8_t b, unsigned ink) {
	if (o->eyes) plotInk(o, x, y, b, ink);
	else plot(o, x, y, b);
}

// Where an integrator's output falls, in 1/16 pixels of the picture across and down (at 1x, 2640/65536
// of a 1/16 pixel a step; at a larger scale that many times as far from the centre)
static inline int32_t screenX(const struct Vx* o, int32_t x) {
	return o->centreX + ((x * o->beamScale) >> 16);
}

static inline int32_t screenY(const struct Vx* o, int32_t y) {
	return o->centreY - ((y * o->beamScale) >> 16);
}

// The beam's spot across a line, wider than a pixel or glowing: from its first pixel (an offset from the
// line's own), how bright each is
struct Spot {
	int32_t from, count;
	uint8_t level[2 * VX_GLOW_WIDEST + 2 * VX_LINE_WIDEST + 2];
};

// The spot for a line of brightness b: its width and glow (each made wider by the line's length over its
// longer side, so a slanting line is as wide as a level one), the glow fading out from half the
// brightness
static void spotFor(const struct Vx* o, struct Spot* spot, uint8_t b, int32_t adx, int32_t ady) {
	int32_t const major = adx > ady ? adx : ady;
	int32_t width = o->lineWidth, glow = o->glow;
	if (major && adx && ady) {
		// The line's length over its longer side, in 1/256 (1 to 1.41)
		uint32_t const n = (uint32_t) (((uint64_t) adx * (uint64_t) adx + (uint64_t) ady * (uint64_t) ady) * 65536 /
			((uint64_t) major * (uint64_t) major));
		uint32_t r = 256;
		while ((r + 1) * (r + 1) <= n) r++;
		width = (int32_t) ((width * r + 128) >> 8);
		glow = (int32_t) ((glow * r + 128) >> 8);
		if (width > VX_LINE_WIDEST + 1) width = VX_LINE_WIDEST + 1;
		if (glow > VX_GLOW_WIDEST + 1) glow = VX_GLOW_WIDEST + 1;
	}
	spot->from = -(width - 1) / 2 - glow;
	spot->count = width + 2 * glow;
	for (int32_t i = 0; i < spot->count; i++) {
		int32_t const d = i < glow ? glow - i : i >= glow + width ? i - glow - width + 1 : 0;
		spot->level[i] = (uint8_t) (d ? b * (glow + 1 - d) / (2 * (glow + 1)) : b);
	}
}

// A wide or glowing line: at each of its points the spot across it, along X for a line more up and down
// than across, else along Y; a spot alone a square of it
static __attribute__((noinline)) void drawWide(struct Vx* o, int32_t ax, int32_t ay, int32_t dx, int32_t dy, int32_t steps, uint8_t b,
	unsigned ink) {
	int32_t const adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	struct Spot spot;
	spotFor(o, &spot, b, adx, ady);
	if (!steps) {
		int32_t const x = ax >> 4, y = ay >> 4;
		for (int32_t j = 0; j < spot.count; j++) {
			for (int32_t i = 0; i < spot.count; i++) {
				uint8_t const level = spot.level[i] < spot.level[j] ? spot.level[i] : spot.level[j];
				if (level) plotAny(o, x + spot.from + i, y + spot.from + j, level, ink);
			}
		}
		return;
	}
	bool const acrossX = ady > adx;
	int32_t px = ax * 4096, py = ay * 4096;
	int32_t const sx = dx * 4096 / steps, sy = dy * 4096 / steps;
	for (int32_t n = 0; n <= steps; n++) {
		int32_t const x = px >> 16, y = py >> 16;
		for (int32_t i = 0; i < spot.count; i++) {
			if (!spot.level[i]) continue;
			if (acrossX) plotAny(o, x + spot.from + i, y, spot.level[i], ink);
			else plotAny(o, x, y + spot.from + i, spot.level[i], ink);
		}
		px += sx;
		py += sy;
	}
}

// The beam swept from one place to another in dt quarter cycles: the energy each pixel gets is the
// brightness times the time the beam spends on it, a pixel being one of the picture at 1x (so a line is
// as bright at every scale)
static void drawLine(struct Vx* o, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t dt,
	unsigned ink) {
	int32_t const ax = screenX(o, x0), ay = screenY(o, y0), bx = screenX(o, x1), by = screenY(o, y1);
	int32_t const dx = bx - ax, dy = by - ay;
	int32_t const adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	int32_t const length = adx > ady ? adx : ady;
	int32_t const unit = 16 * o->scale;
	uint8_t const b = brightness(o->m.shZ * dt * 7 * o->scale / (length > unit ? length : unit));
	if (!b) return;
	int32_t steps = length >> 4;
	if (steps > 4096) steps = 4096;
	if (o->lineWidth > 1 || o->glow) {
		drawWide(o, ax, ay, dx, dy, steps, b, ink);
		return;
	}
	if (!steps) {
		plotAny(o, ax >> 4, ay >> 4, b, ink);
		return;
	}
	int32_t px = ax * 4096, py = ay * 4096;
	int32_t const sx = dx * 4096 / steps, sy = dy * 4096 / steps;
	if (o->eyes) {
		for (int32_t i = 0; i <= steps; i++) {
			plotInk(o, px >> 16, py >> 16, b, ink);
			px += sx;
			py += sy;
		}
		return;
	}
	for (int32_t i = 0; i <= steps; i++) {
		plot(o, px >> 16, py >> 16, b);
		px += sx;
		py += sy;
	}
}

// The beam standing lit in one place, as long as it has
static void drawDot(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	uint8_t const b = brightness(m->shZ * m->dwell * 7 / 16);
	int32_t const x = screenX(o, m->beamX), y = screenY(o, m->beamY);
	if (o->lineWidth > 1 || o->glow) drawWide(o, x, y, 0, 0, 0, b, o->ink);
	else plotAny(o, x >> 4, y >> 4, b, o->ink);
}

// Where the light pen is held, in the integrators' steps
static inline int32_t penBeamX(const struct Vx* o) {
	return (int32_t) (((int64_t) (o->penX * 16 + 8) - CENTRE_X) * 65536 / BEAM_SCALE);
}

static inline int32_t penBeamY(const struct Vx* o) {
	return (int32_t) ((CENTRE_Y - (int64_t) (o->penY * 16 + 8)) * 65536 / BEAM_SCALE);
}

// Whether the light pen, held against the screen, sees the lit beam swept from one place to another:
// whether the line passes within its reach
static void penLook(struct Vx* o, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
	if (!o->penDown || (o->port2 != VX_LIGHT_PEN && o->port1 != VX_LIGHT_PEN)) return;
	int64_t const px = penBeamX(o), py = penBeamY(o);
	if (px < (x0 < x1 ? x0 : x1) - PEN_REACH || px > (x0 > x1 ? x0 : x1) + PEN_REACH ||
		py < (y0 < y1 ? y0 : y1) - PEN_REACH || py > (y0 > y1 ? y0 : y1) + PEN_REACH) {
		return;
	}
	int64_t const dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
	int64_t const along = (px - x0) * dx + (py - y0) * dy;
	int64_t cx = x0, cy = y0;
	if (length2 && along >= length2) {
		cx = x1;
		cy = y1;
	} else if (length2 && along > 0) {
		cx = x0 + dx * along / length2;
		cy = y0 + dy * along / length2;
	}
	if ((px - cx) * (px - cx) + (py - cy) * (py - cy) <= (int64_t) PEN_REACH * PEN_REACH) o->penSaw = true;
}

// A lit line followed an instruction at a time, drawn in one piece as it ends (so the picture is the
// same as if followed only to its end)
static void endLine(struct Vx* o) {
	if (o->linePending) {
		o->linePending = false;
		drawLine(o, o->lineX, o->lineY, o->m.beamX, o->m.beamY, o->lineTicks, o->lineInk);
	}
}

static inline int32_t limitBeam(int32_t v) {
	return v > BEAM_LIMIT ? BEAM_LIMIT : v < -BEAM_LIMIT ? -BEAM_LIMIT : v;
}

// The beam followed to tick with the analog signals as they stand: held at the centre while the
// integrators are zeroed, swept while RAMP runs them (each integrating the DAC's or the Y hold's value
// plus the zero reference, as MAME has it), else standing; lit while unblanked with a brightness above 0.
// Part way (partial: the signals go on as they are past tick), a lit line is kept to be drawn whole.
static void follow(struct Vx* o, int32_t tick, bool partial) {
	struct VxMachine* const m = &o->m;
	int32_t const dt = tick - m->beamTick;
	if (dt <= 0) {
		if (!partial) endLine(o);
		return;
	}
	m->beamTick = tick;
	bool const lit = m->blank && m->shZ > 0;
	if (m->zero) {
		if (m->beamX | m->beamY) {
			m->beamX = m->beamY = 0;
			m->dwell = 0;
		}
	} else if (m->ramp) {
		int32_t const speedX = m->dacX + m->shZr, speedY = m->shY + m->shZr;
		int32_t const x = limitBeam(m->beamX + speedX * dt), y = limitBeam(m->beamY + speedY * dt);
		if (o->linePending) {
			// A line going on (the signals as they were): in a new piece where the imager's colour
			// changed
			if (o->lineInk != o->ink) {
				endLine(o);
				o->linePending = true;
				o->lineX = m->beamX;
				o->lineY = m->beamY;
				o->lineTicks = 0;
				o->lineInk = o->ink;
			}
			penLook(o, m->beamX, m->beamY, x, y);
			o->lineTicks += dt;
			m->beamX = x;
			m->beamY = y;
			if (!partial) endLine(o);
			return;
		}
		if (x != m->beamX || y != m->beamY) {
			if (lit) {
				penLook(o, m->beamX, m->beamY, x, y);
				if (partial) {
					o->linePending = true;
					o->lineX = m->beamX;
					o->lineY = m->beamY;
					o->lineTicks = dt;
					o->lineInk = o->ink;
				} else {
					drawLine(o, m->beamX, m->beamY, x, y, dt, o->ink);
				}
			}
			m->beamX = x;
			m->beamY = y;
			m->dwell = 0;
			return;
		}
	}
	if (lit) {
		m->dwell = m->dwell + dt > DWELL_LIMIT ? DWELL_LIMIT : m->dwell + dt;
		drawDot(o);
		penLook(o, m->beamX, m->beamY, m->beamX, m->beamY);
	} else {
		m->dwell = 0;
	}
}

static void apply(struct VxMachine* m, const struct VxEvent* e) {
	switch (e->kind) {
	case VX_EV_X: m->dacX = e->value; break;
	case VX_EV_Y: m->shY = e->value; break;
	case VX_EV_ZR: m->shZr = e->value; break;
	case VX_EV_Z: m->shZ = e->value; break;
	case VX_EV_RAMP: m->ramp = (uint8_t) e->value; break;
	default: m->zero = (uint8_t) e->value; break;
	}
}

// The beam followed to tick, through the changes due by then (partial: as far as tick, the signals going
// on as they are)
static void beamTo(struct Vx* o, int32_t tick, bool partial) {
	struct VxMachine* const m = &o->m;
	while (m->eventCount && m->events[m->eventHead].tick <= tick) {
		const struct VxEvent* const e = &m->events[m->eventHead];
		follow(o, e->tick, false);
		apply(m, e);
		m->eventHead = (uint8_t) ((m->eventHead + 1) % VX_EVENTS);
		m->eventCount--;
	}
	follow(o, tick, partial);
}

// A change to the analog side, due at tick (later than any queued)
static void enqueue(struct Vx* o, int32_t tick, unsigned kind, int value) {
	struct VxMachine* const m = &o->m;
	if (m->eventCount == VX_EVENTS) {
		beamTo(o, m->events[m->eventHead].tick, false);
	}
	struct VxEvent* const e = &m->events[(m->eventHead + m->eventCount) % VX_EVENTS];
	e->tick = tick;
	e->kind = (uint8_t) kind;
	e->value = (int8_t) value;
	m->eventCount++;
}

// Each frame the glow fades by a quarter (rounded up, so the faintest go out): (v + 3) >> 2 worked out in
// bytes as v >> 2 plus one if v & 3, so it runs 16 pixels at a time
// The lit tiles of `planes` planes (`plane` apart, from base) faded, a tile that goes dark all through
// no longer marked (lit). A row of tiles at a time, line by line along each run of lit tiles side by side,
// so the memory is read in long straight runs.
static void fadeTiles(struct Vx* o, uint8_t* base, size_t plane, unsigned planes, uint8_t* lit) {
	size_t const width = (size_t) o->width, tileWidth = (size_t) o->tileWidth;
	for (size_t row = 0; row * VX_TILE_COLUMNS < o->tiles; row++) {
		uint8_t* const marks = lit + row * VX_TILE_COLUMNS;
		uint8_t any[VX_TILE_COLUMNS] = { 0 };
		bool some = false;
		for (unsigned c = 0; c < VX_TILE_COLUMNS; c++) some = some || marks[c];
		if (!some) continue;
		for (unsigned k = 0; k < planes; k++) {
			for (size_t y = row * VX_TILE_LINES; y < (row + 1) * VX_TILE_LINES; y++) {
				uint8_t* const line = base + k * plane + y * width;
				for (unsigned c = 0; c < VX_TILE_COLUMNS; c++) {
					if (!marks[c]) continue;
					uint8_t* restrict const p = line + c * tileWidth;
					uint8_t seen = 0;
					for (size_t i = 0; i < tileWidth; i++) {
						uint8_t const v = p[i];
						uint8_t const faded = (uint8_t) (v - (v >> 2) - ((v & 3) != 0));
						p[i] = faded;
						seen |= faded;
					}
					any[c] |= seen;
				}
			}
		}
		for (unsigned c = 0; c < VX_TILE_COLUMNS; c++) {
			if (!any[c]) marks[c] = 0;
		}
	}
}

// Only the tiles that may hold light: the rest are dark already
static void fade(struct Vx* o) {
	if (o->eyes) {
		for (unsigned eye = 0; eye < 2; eye++) {
			fadeTiles(o, o->eyes + eye * 3 * o->plane, o->plane, 3, o->lit[eye]);
		}
	} else {
		fadeTiles(o, o->picture, o->plane, 1, o->lit[0]);
	}
}

// Every tile marked, for a picture put in whole (a state, another scale)
static void litAll(struct Vx* o) {
	memset(o->lit, 1, sizeof(o->lit));
}

// --- The sound

// The PSG's channels heard (each its tone and noise) and the DAC's sound
static inline int32_t levelSum(const struct Vx* o, const uint8_t level[3]) {
	unsigned const muted = o->muted;
	return (muted & 1 ? 0 : psgLevels[level[0]]) + (muted & 2 ? 0 : psgLevels[level[1]]) +
		(muted & 4 ? 0 : psgLevels[level[2]]) + o->m.shAudio * DAC_LEVEL;
}

// The speech add-on's SP0256-AL2: its own ROM at speech address $1000, nothing else
#define SP0256_NAME(x) vxSpeech##x
#define SP0256_BUS const struct Vx
#define SP0256_ROM(o, a) ((unsigned) (a) - 0x1000u < VX_SPEECH_ROM && (o)->speechRomIn ? (o)->speechRom[(a) - 0x1000u] : 0)
#include "sp0256.inc"
#undef SP0256_NAME
#undef SP0256_BUS
#undef SP0256_ROM

// The speech for a sample of the sound (VX_SOUND_TICK cycles on): the chip run on to it, between its
// last two samples, at half its full swing (as the PSG is at half the Intellivision's scale)
static __attribute__((noinline)) int32_t speechSample(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	m->speechPhase += VX_SOUND_TICK;
	while (m->speechPhase >= VX_SPEECH_SAMPLE) {
		m->speechPhase -= VX_SPEECH_SAMPLE;
		int16_t sample = 0;
		vxSpeechRun(o, &m->speech, &sample, 1);
		m->speechLast = m->speechNow;
		m->speechNow = sample;
	}
	return (m->speechLast + (m->speechNow - m->speechLast) * m->speechPhase / VX_SPEECH_SAMPLE) / 2;
}

// A run of PSG steps at one output, added to the samples it falls in, each through a DC blocker (a
// high-pass at about 15 Hz), with the speech add-on's sound after it
static void soundOut(struct Vx* o, int32_t sum, unsigned run) {
	struct VxMachine* const m = &o->m;
	unsigned const per = VX_SOUND_TICK / VX_PSG_STEP;
	while (run) {
		unsigned const room = per - m->soundSteps;
		unsigned const take = run < room ? run : room;
		m->soundSum += sum * (int32_t) take;
		m->soundSteps = (uint8_t) (m->soundSteps + take);
		run -= take;
		if (m->soundSteps == per) {
			int32_t const sample = m->soundSum / (int32_t) per;
			m->soundSum = 0;
			m->soundSteps = 0;
			m->dcLevel += (sample * 256 - m->dcLevel) / 512;
			int32_t out = sample - m->dcLevel / 256;
			// The speech add-on's chip runs on muted or not, so only what's heard changes
			if (o->port2 == VX_SPEECH) {
				int32_t const speech = speechSample(o);
				if (!(o->muted & VX_MUTE_SPEECH)) out += speech;
			}
			out = out > 32767 ? 32767 : out < -32768 ? -32768 : out;
			if (o->soundFrames < VX_SOUND_MAX) {
				o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = (int16_t) out;
				o->soundFrames++;
			}
		}
	}
}

// The PSG's steps up to cycle, in runs that leave its levels as they are
static void soundRun(struct Vx* o, int32_t cycle);

// The PSG's port A: the first controller's buttons on IO0-IO3 and the second's on IO4-IO7 (each held
// low); with the light pen or the imager in the second outlet, IO4-IO6 pulled up and IO7 as it drives it;
// with the light pen in the first, IO0-IO2 pulled up and IO3 low while it sees the beam; with the speech
// add-on in the second, IO5 its chip's LRQ (low while it takes an allophone) and the rest pulled up
static inline uint8_t psgPortIn(const struct Vx* o) {
	uint8_t v;
	if (o->port2 == VX_CONTROLLER) v = (uint8_t) ~(o->buttons[0] | o->buttons[1] << 4);
	else if (o->port2 == VX_SPEECH) v = (uint8_t) ((~o->buttons[0] & 0x0F) | (vxSpeechLrq(&o->m.speech) ? 0xF0 : 0xD0));
	else v = (uint8_t) (~o->buttons[0] & (o->m.io7 ? 0xFF : 0x7F));
	if (o->port1 == VX_LIGHT_PEN) v = (uint8_t) ((v & 0xF0) | (o->m.firq ? 0x07 : 0x0F));
	return v;
}

#define AY8910_NAME(x) vxPsg##x
#define AY8910_PORT_IN(s, n) ((n) ? (uint8_t) 0xFF : psgPortIn(vx))
#include "ay8910.inc"
#undef AY8910_NAME
#undef AY8910_PORT_IN

static void soundRun(struct Vx* o, int32_t cycle) {
	struct VxMachine* const m = &o->m;
	int32_t const steps0 = (cycle - m->psgCycle) / VX_PSG_STEP;
	if (steps0 <= 0) return;
	unsigned steps = (unsigned) steps0;
	m->psgCycle += steps0 * VX_PSG_STEP;
	uint8_t level[3];
	vxPsgLevels(&m->psg, level);
	int32_t sum = levelSum(o, level);
	unsigned const heard = ~o->muted & 7u;
	while (steps) {
		unsigned run = vxPsgSkip(&m->psg, steps, heard);
		if (!run) {
			vxPsgStep(&m->psg, level);
			sum = levelSum(o, level);
			run = 1;
		}
		steps -= run;
		soundOut(o, sum, run);
	}
}

// --- The speech add-on in the second outlet (homebrew's VecVoice, note 21): a serial receiver on IO4
// handing each byte it gets to an SP0256-AL2 as an allophone's address, the chip's LRQ answering on IO5

// IO4 as the PSG drives it: register 14's bit 4 while its port is an output (register 7's bit 6), else
// pulled up
static inline uint8_t speechLineLevel(const struct VxMachine* m) {
	return (uint8_t) (!(m->psg.regs[7] & 0x40) || (m->psg.regs[14] & 0x10));
}

// The receiver followed to cycle: each bit looked at in its middle, the start bit, the eight data bits
// (the lowest first) and the stop bit; a byte whose stop bit is high goes to the chip as an allophone,
// on A1-A6 (A7 and A8 low, as GI's data sheet wires them for the allophones)
static void speechCatchUp(struct Vx* o, int32_t cycle) {
	struct VxMachine* const m = &o->m;
	while (m->speechBit <= 9) {
		int32_t const at = m->speechStart + (int32_t) ((2 * m->speechBit + 1) * VX_SPEECH_BIT8 / 16);
		if (at >= cycle) return;
		unsigned const level = m->speechLine;
		if (m->speechBit == 0) {
			// High again by the start bit's middle: a glitch, not a byte
			if (level) {
				m->speechBit = 0xFF;
				return;
			}
			m->speechByte = 0;
		} else if (m->speechBit <= 8) {
			m->speechByte = (uint8_t) (m->speechByte | level << (m->speechBit - 1));
		} else {
			// The stop bit: the byte to the chip, the chip run up to it first; low, a broken byte, lost
			m->speechBit = 0xFF;
			if (level) {
				soundRun(o, at);
				vxSpeechAld(&m->speech, (uint8_t) (m->speechByte & 0x3F));
			}
			return;
		}
		m->speechBit++;
	}
}

// IO4, perhaps changed at cycle (register 7 or 14 written, or the PSG reset): a fall while the receiver
// waits begins a byte's start bit
static void speechLine(struct Vx* o, int32_t cycle) {
	struct VxMachine* const m = &o->m;
	speechCatchUp(o, cycle);
	uint8_t const level = speechLineLevel(m);
	if (level == m->speechLine) return;
	m->speechLine = level;
	if (!level && m->speechBit == 0xFF) {
		m->speechBit = 0;
		m->speechStart = cycle;
	}
}

// --- The cartridge's 1-Wire EEPROM (Dallas's DS2430A, from its data sheet), on PB6: open drain, the
// VIA pulling the line low by making PB6 an output (its bit 0), the EEPROM pulling it low to answer

// The byte at the EEPROM's address for a command reading one out
static uint8_t wireByteOut(const struct VxMachine* m) {
	switch (m->wireCommand) {
	case 0xC3: return (m->status == 0xFF ? m->appScratch : m->appRegister)[m->wireAddress & 7];
	case 0x66: return m->status;
	default: return m->scratch[m->wireAddress & 31];
	}
}

static void wireSend(struct VxMachine* m, unsigned phase, uint8_t v) {
	m->wirePhase = (uint8_t) phase;
	m->wireByte = v;
	m->wireBits = 0;
}

// A byte the VIA sent the EEPROM, by what it was waiting for
static void wireByteIn(struct VxMachine* m, uint8_t v) {
	switch (m->wirePhase) {
	case WIRE_ROM:
		m->wireCount = 0;
		m->wireStep = 0;
		if (v == 0x33) wireSend(m, WIRE_ROM_OUT, wireRom[0]);
		else if (v == 0x55) m->wirePhase = WIRE_MATCH;
		else if (v == 0xCC) m->wirePhase = WIRE_FUNCTION;
		else m->wirePhase = v == 0xF0 ? WIRE_SEARCH : WIRE_IDLE;
		break;
	case WIRE_MATCH:
		m->wirePhase = v != wireRom[m->wireCount] ? WIRE_IDLE : ++m->wireCount == 8 ? WIRE_FUNCTION : WIRE_MATCH;
		break;
	case WIRE_FUNCTION:
		m->wireCommand = v;
		switch (v) {
		case 0xF0: // Read Memory copies the memory to the scratchpad first
			memcpy(m->scratch, m->eeprom, sizeof m->scratch);
			m->wirePhase = WIRE_ADDRESS;
			break;
		case 0x0F: case 0xAA: case 0x99: case 0xC3: m->wirePhase = WIRE_ADDRESS; break;
		case 0x55: case 0x5A: case 0x66: m->wirePhase = WIRE_KEY; break;
		default: m->wirePhase = WIRE_IDLE; break;
		}
		break;
	case WIRE_ADDRESS:
		m->wireAddress = v;
		if (m->wireCommand == 0x0F || m->wireCommand == 0x99) m->wirePhase = WIRE_DATA;
		else wireSend(m, WIRE_SEND, wireByteOut(m));
		break;
	case WIRE_DATA:
		// Write Scratchpad (wrapping at 32), Write Application Register (at 8; lost once it's locked)
		if (m->wireCommand == 0x0F) {
			m->scratch[m->wireAddress & 31] = v;
			m->wireAddress = (uint8_t) ((m->wireAddress + 1) & 31);
		} else {
			if (m->status == 0xFF) m->appScratch[m->wireAddress & 7] = v;
			m->wireAddress = (uint8_t) ((m->wireAddress + 1) & 7);
		}
		break;
	case WIRE_KEY:
		m->wirePhase = WIRE_IDLE;
		if (m->wireCommand == 0x55 && v == 0xA5) {
			memcpy(m->eeprom, m->scratch, sizeof m->eeprom);
		} else if (m->wireCommand == 0x5A && v == 0xA5 && m->status == 0xFF) {
			memcpy(m->appRegister, m->appScratch, sizeof m->appRegister);
			m->status = 0xFC;
		} else if (m->wireCommand == 0x66 && v == 0x00) {
			wireSend(m, WIRE_SEND, m->status);
		}
		break;
	default:
		break;
	}
}

// Whether the EEPROM has a bit going out in this time slot, and which
static bool wireSending(const struct VxMachine* m, unsigned* bit) {
	if (m->wirePhase == WIRE_ROM_OUT || m->wirePhase == WIRE_SEND) {
		*bit = m->wireByte & 1;
		return true;
	}
	if (m->wirePhase == WIRE_SEARCH && m->wireStep < 2) {
		unsigned const b = wireRom[m->wireCount >> 3] >> (m->wireCount & 7) & 1;
		*bit = m->wireStep ? !b : b;
		return true;
	}
	return false;
}

// The VIA pulling the line low (from cycle) or letting it go
static void wireDrive(struct Vx* o, int32_t cycle, bool low) {
	struct VxMachine* const m = &o->m;
	if (low == (m->wireLow != 0)) return;
	m->wireLow = low;
	unsigned bit;
	if (low) {
		// A time slot (or a reset) begins: a 0 going out is the EEPROM holding the line low
		m->wireFell = cycle;
		if (wireSending(m, &bit) && !bit) {
			m->wirePullFrom = cycle;
			m->wirePullTo = cycle + WIRE_HOLD;
		}
		return;
	}
	int32_t const held = cycle - m->wireFell;
	if (held >= WIRE_RESET) {
		// A reset, and the EEPROM's presence pulse
		m->wirePhase = WIRE_ROM;
		m->wireBits = 0;
		m->wirePullFrom = cycle + WIRE_WAIT;
		m->wirePullTo = cycle + WIRE_WAIT + WIRE_PRESENCE;
		return;
	}
	if (m->wirePhase == WIRE_IDLE) return;
	if (wireSending(m, &bit)) {
		if (m->wirePhase == WIRE_SEARCH) {
			m->wireStep++;
			return;
		}
		m->wireByte >>= 1;
		if (++m->wireBits < 8) return;
		m->wireBits = 0;
		if (m->wirePhase == WIRE_ROM_OUT) {
			if (++m->wireCount < 8) m->wireByte = wireRom[m->wireCount];
			else m->wirePhase = WIRE_FUNCTION;
		} else {
			m->wireAddress = (uint8_t) ((m->wireAddress + 1) & (m->wireCommand == 0xC3 ? 7 : 31));
			m->wireByte = wireByteOut(m);
		}
		return;
	}
	// A bit coming in: 0 if the line is still low when the EEPROM looks
	unsigned const in = held > WIRE_SAMPLE ? 0 : 1;
	if (m->wirePhase == WIRE_SEARCH) {
		// The third step of a search's bit: the VIA's choice, which must be the EEPROM's to go on
		unsigned const b = wireRom[m->wireCount >> 3] >> (m->wireCount & 7) & 1;
		m->wireStep = 0;
		m->wirePhase = in != b ? WIRE_IDLE : ++m->wireCount == 64 ? WIRE_FUNCTION : WIRE_SEARCH;
		return;
	}
	m->wireByte = (uint8_t) (m->wireByte >> 1 | in << 7);
	if (++m->wireBits == 8) {
		m->wireBits = 0;
		wireByteIn(m, m->wireByte);
	}
}

// Whether the line is low at cycle: the VIA or the EEPROM pulling it
static inline bool wireLineLow(const struct Vx* o, int32_t cycle) {
	const struct VxMachine* const m = &o->m;
	return m->wireLow || (cycle >= m->wirePullFrom && cycle < m->wirePullTo);
}

// --- The VIA's pins

// The multiplexer, enabled, passes the DAC's output to the channel selected: the Y, zero reference and
// brightness holds (late, as the beam's analog side is), or the sound's
static void route(struct Vx* o, int32_t cycle, unsigned channel, uint8_t value) {
	struct VxMachine* const m = &o->m;
	int32_t const tick = cycle * VX_TICKS + VX_ANALOG_DELAY;
	switch (channel) {
	case 0: enqueue(o, tick, VX_EV_Y, asSigned(value)); break;
	case 1: enqueue(o, tick, VX_EV_ZR, asSigned(value)); break;
	case 2: enqueue(o, tick, VX_EV_Z, asSigned(value)); break;
	default:
		soundRun(o, cycle);
		m->shAudio = asSigned(value);
		break;
	}
}

// The PSG's bus, port A, as BDIR and BC1 say: latching the register's number, or writing it
static void psgBus(struct Vx* o, int32_t cycle) {
	struct VxMachine* const m = &o->m;
	if (m->portb & PB_BC1) {
		m->psg.address = m->porta & 15;
	} else {
		soundRun(o, cycle);
		vxPsgStore(&m->psg, m->psg.address, m->porta);
		if (o->port2 == VX_SPEECH && (m->psg.address == 7 || m->psg.address == 14)) speechLine(o, cycle);
	}
}

// Port A: the DAC's input, straight to the X integrator, through the multiplexer when it's on, and on
// the PSG's bus
static void portAOut(struct Vx* o, uint8_t v, int at) {
	struct VxMachine* const m = &o->m;
	int32_t const cycle = o->viaBase + at;
	m->porta = v;
	enqueue(o, cycle * VX_TICKS + VX_ANALOG_DELAY, VX_EV_X, asSigned(v));
	if (!(m->portb & PB_SWITCH)) {
		route(o, cycle, (m->portb & PB_SELECT) >> 1, v);
	}
	if (m->portb & PB_BDIR) {
		psgBus(o, cycle);
	}
}

static void portBOut(struct Vx* o, uint8_t v, int at) {
	struct VxMachine* const m = &o->m;
	int32_t const cycle = o->viaBase + at;
	uint8_t const changed = (uint8_t) (m->portb ^ v);
	m->portb = v;
	if (changed & PB_RAMP) {
		enqueue(o, cycle * VX_TICKS + VX_ANALOG_DELAY, VX_EV_RAMP, !(v & PB_RAMP));
	}
	if (!(v & PB_SWITCH) && (changed & (PB_SWITCH | PB_SELECT))) {
		route(o, cycle, (v & PB_SELECT) >> 1, m->porta);
	}
	if ((v & PB_BDIR) && (changed & (PB_BDIR | PB_BC1))) {
		psgBus(o, cycle);
	}
	if (o->eepromCart && (changed & PB_BANK)) {
		wireDrive(o, cycle, !(v & PB_BANK));
	}
}

// CA2 low zeroes the integrators; CB2 high unblanks the beam, at once
static void ca2Out(struct Vx* o, unsigned level, int at) {
	enqueue(o, (o->viaBase + at) * VX_TICKS + VX_ANALOG_DELAY, VX_EV_ZERO, !level);
}

static void cb2Out(struct Vx* o, unsigned level, int at) {
	beamTo(o, (o->viaBase + at) * VX_TICKS, false);
	o->m.blank = (uint8_t) level;
}

// Port A reads the PSG's register while BDIR is low and BC1 high (with the speech add-on, the chip and
// its receiver followed to now before its port is read)
static uint8_t portAIn(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	if ((m->portb & (PB_BDIR | PB_BC1)) != PB_BC1) return 0xFF;
	if (o->port2 == VX_SPEECH && m->psg.address == 14) {
		soundRun(o, o->viaBase);
		speechCatchUp(o, o->viaBase);
	}
	return vxPsgLoad(&m->psg, m->psg.address);
}

// PB5 is the comparator: high while the pot the multiplexer's channel selects (the first controller's X
// and Y, the second's X and Y) stands above the DAC's output. PB6 is pulled up, but for a cartridge's
// EEPROM pulling it low.
static uint8_t portBIn(const struct Vx* o) {
	unsigned const channel = (o->m.portb & PB_SELECT) >> 1;
	bool const above = o->stick[channel >> 1][channel & 1] > asSigned(o->m.porta);
	uint8_t const v = above ? 0xFF : (uint8_t) ~PB_COMPARE;
	return o->eepromCart && wireLineLow(o, o->viaBase) ? (uint8_t) (v & ~PB_BANK) : v;
}

#define M6522_NAME(x) vxVia##x
#define M6522_BUS struct Vx
#define M6522_PORT_A_IN(m) portAIn(m)
#define M6522_PORT_B_IN(m) portBIn(m)
#define M6522_PORT_A_OUT(m, v, at) portAOut((m), (v), (at))
#define M6522_PORT_B_OUT(m, v, at) portBOut((m), (v), (at))
#define M6522_CA2_OUT(m, l, at) ca2Out((m), (l), (at))
#define M6522_CB2_OUT(m, l, at) cb2Out((m), (l), (at))
#include "m6522.inc"

// --- The bus

// The cartridge at $0000-$7FFF (0xFF past its end, as MAME has it); one over 32K is two banks, the one
// PB6 selects (high, the upper, while PB6 is an input, pulled up)
static inline uint8_t cartRead(const struct Vx* o, uint16_t a) {
	if (o->romSize > 0x8000) return o->rom[(o->m.portb & PB_BANK) << 9 | a];
	return a < o->romSize ? o->rom[a] : 0xFF;
}

// The VIA run on to the cycle of the instruction the processor reads or writes it in. Most come in the
// last, but a CLR's read two before its write, and a STD's bytes one after the other: the beam goes on
// and off by those.
static inline void viaTo(struct Vx* o) {
	int const n = o->accessCycle - o->viaRan;
	if (n > 0) {
		vxViaRun(o, &o->m.via, n);
		o->viaRan += n;
		o->viaBase += n;
	}
}

// The RAM at $C800-$CFFF (1K, twice), the VIA at $D000-$D7FF (its 16 registers over and over), both at
// $D800-$DFFF (written together; read, the RAM's byte ANDed with the VIA's), the executive ROM at
// $E000-$FFFF, and nothing (all ones) at $8000-$C7FF; a cartridge's RAM written where it has it
static inline uint8_t busRead(struct Vx* o, uint16_t a) {
	if (a < 0x8000) return cartRead(o, a);
	if (a >= 0xE000) return o->bios[a - 0xE000];
	if (a < 0xC800) return 0xFF;
	if (a < 0xD000) return o->m.ram[a & 0x3FF];
	viaTo(o);
	uint8_t const v = vxViaRead(o, &o->m.via, a & 15);
	return a < 0xD800 ? v : (uint8_t) (v & o->m.ram[a & 0x3FF]);
}

static inline void busWrite(struct Vx* o, uint16_t a, uint8_t v) {
	if (a < 0x8000) {
		if (a >= o->ramFrom && a < o->ramTo) o->rom[a] = v;
		return;
	}
	if (a < 0xC800 || a >= 0xE000) return;
	if (a < 0xD000 || a >= 0xD800) o->m.ram[a & 0x3FF] = v;
	if (a >= 0xD000) {
		viaTo(o);
		vxViaWrite(o, &o->m.via, a & 15, v);
	}
}

#define M6809_NAME(x) vxCpu##x
#define M6809_BUS struct Vx
#define M6809_READ(m, a) busRead((m), (uint16_t) (a))
#define M6809_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define M6809_TIME(m, k) ((m)->accessCycle = (k))
#define M6809_IRQ(m) vxViaIrq(&(m)->m.via)
#define M6809_FIRQ(m) ((m)->m.firq)
#include "m6809/m6809.inc"

// --- Running

// The imager's disc colour before one eye (VX_DISC_*'s place times the eye)
static inline uint8_t discInk(const struct Vx* o) {
	uint64_t const a = o->m.discAngle;
	uint32_t const place = (uint32_t) (a >> 31);
	const uint32_t* const edge = discs[o->disc].edge;
	return (uint8_t) ((~a >> 63) * 3 + (place < edge[0] ? 0 : place < edge[1] ? 1 : 2));
}

// The disc turned for n cycles, the motor sped up toward its top speed or slowing
static inline void turnDisc(struct VxMachine* m, int n) {
	m->discAngle += m->discSpeed * (uint64_t) n;
	if ((m->psg.regs[7] & 0x40) && !(m->psg.regs[14] & 0x40)) {
		m->discSpeed += (DISC_TOP - m->discSpeed) * (uint64_t) n >> DISC_SPIN_UP;
	} else {
		m->discSpeed -= m->discSpeed * (uint64_t) n >> DISC_SPIN_DOWN;
	}
}

// After each instruction while the light pen or the imager is plugged in: the beam followed up to it (the
// pen must see it as it passes, and the imager's colour changes as the disc turns), and IO7 (CA1): the
// PSG's port as it drives it (high when an input) ANDed with what's plugged in, the pen seeing the beam
// or the imager's index mark pulling it low. Kept out of the frame's loop, which stays as small as it
// was without them.
static __attribute__((noinline)) void followStep(struct Vx* o, int n) {
	struct VxMachine* const m = &o->m;
	o->viaBase = m->cycle;
	bool const imager = o->port2 == VX_IMAGER;
	if (imager) o->ink = discInk(o);
	// Not past the frame's end, where the picture is taken (and a line split, as when not following)
	beamTo(o, (m->cycle < VX_FRAME ? m->cycle : VX_FRAME) * VX_TICKS, true);
	if (o->port2 == VX_CONTROLLER && o->port1 == VX_CONTROLLER) return;
	if (o->pens) {
		if (o->penSaw) {
			o->penSaw = false;
			m->penLit = 1;
			m->penSeen = m->cycle;
		} else if (m->penLit && m->cycle - m->penSeen >= PEN_GLOW) {
			m->penLit = 0;
		}
	}
	if (o->port2 == VX_LIGHT_PEN || o->port2 == VX_IMAGER) {
		unsigned io7 = !(m->psg.regs[7] & 0x40) || (m->psg.regs[14] & 0x80);
		if (imager) {
			turnDisc(m, n);
			if ((m->discAngle >> DISC_MARK_SHIFT) == (UINT64_MAX >> DISC_MARK_SHIFT)) io7 = 0;
		} else if (m->penLit) {
			io7 = 0;
		}
		if (io7 != m->io7) {
			m->io7 = (uint8_t) io7;
			vxViaInCa1(o, &m->via, io7);
		}
	}
	if (__builtin_expect(o->port1 == VX_LIGHT_PEN, 0)) {
		// IO3, as the PSG drives it (high when an input) and pulled low by the pen, is FIRQ
		unsigned const io3 = (!(m->psg.regs[7] & 0x40) || (m->psg.regs[14] & 0x08)) && !m->penLit;
		m->firq = (uint8_t) !io3;
	}
}

void vxRunFrame(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	vx = o;
	o->soundFrames = 0;
	fade(o);
	o->viaBase = m->cycle;
	// The disc's colour now: a state doesn't hold the last one followed, which the first instruction draws in
	if (o->port2 == VX_IMAGER) o->ink = discInk(o);
	if (o->port2 == VX_CONTROLLER) {
		// CA1 follows the PSG's IO7, the second controller's fourth button
		vxViaInCa1(o, &m->via, (o->buttons[1] & VX_BUTTON4) ? 0 : 1);
	} else if (o->port2 == VX_LIGHT_PEN && !o->penDown) {
		m->penLit = 0;
	}
	if (o->port1 == VX_LIGHT_PEN && !o->penDown) m->penLit = 0;
	// The PSG's IO3, the first controller's fourth button, is FIRQ (the pen's is followed in followStep)
	if (o->port1 == VX_CONTROLLER) m->firq = (o->buttons[0] & VX_BUTTON4) != 0;
	bool const following = o->port2 == VX_LIGHT_PEN || o->port2 == VX_IMAGER || o->port1 != VX_CONTROLLER ||
		o->followAlways;
	while (m->cycle < VX_FRAME) {
		o->viaBase = m->cycle;
		o->accessCycle = o->viaRan = 0;
		int const n = vxCpuStep(o, &m->cpu);
		vxViaRun(o, &m->via, n - o->viaRan);
		m->cycle += n;
		if (following) followStep(o, n);
	}
	int32_t const end = VX_FRAME * VX_TICKS;
	beamTo(o, end, false);
	soundRun(o, VX_FRAME);
	m->cycle -= VX_FRAME;
	m->beamTick -= end;
	m->psgCycle -= VX_FRAME;
	for (int i = 0; i < m->eventCount; i++) {
		m->events[(m->eventHead + i) % VX_EVENTS].tick -= end;
	}
	// The pen's and the EEPROM's times, kept in range when long past
	m->penSeen = m->penSeen < -(1 << 30) + VX_FRAME ? -(1 << 30) : m->penSeen - VX_FRAME;
	m->wireFell = m->wireFell < -(1 << 30) + VX_FRAME ? -(1 << 30) : m->wireFell - VX_FRAME;
	m->wirePullFrom = m->wirePullFrom < -(1 << 30) + VX_FRAME ? -(1 << 30) : m->wirePullFrom - VX_FRAME;
	m->wirePullTo = m->wirePullTo < -(1 << 30) + VX_FRAME ? -(1 << 30) : m->wirePullTo - VX_FRAME;
	m->speechStart = m->speechStart < -(1 << 30) + VX_FRAME ? -(1 << 30) : m->speechStart - VX_FRAME;
	m->frame++;
}

// --- Loading, power and states

bool vxLoad(struct Vx* o, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t size) {
	if (!bios || biosSize != sizeof o->bios || size > 0x10000 || (size && !rom)) return false;
	vxUnload(o);
	memcpy(o->bios, bios, sizeof o->bios);
	// A cartridge whose header says SRAM where the year goes is RAM over its whole 32K, loaded with it;
	// one 8K cartridge has 2K more at $2000, cleared
	o->ramFrom = o->ramTo = 0;
	if (size >= 10 && size <= 0x8000 && !memcmp(rom + 6, "SRAM", 4)) {
		o->ramTo = 0x8000;
	} else if (size == 0x2000 && inList(ram2000Roms, 1, (uint32_t) crc32(0, rom, (uInt) size))) {
		o->ramFrom = 0x2000;
		o->ramTo = 0x2800;
	}
	o->ramCart = o->ramTo != 0;
	o->eepromCart = hasEeprom(rom, size);
	if (size) {
		size_t const room = size > 0x8000 ? 0x10000 : size > o->ramTo ? size : o->ramTo;
		o->rom = malloc(room);
		if (!o->rom) return false;
		memset(o->rom, 0xFF, room);
		memcpy(o->rom, rom, size);
		if (o->ramFrom) memset(o->rom + o->ramFrom, 0, (size_t) (o->ramTo - o->ramFrom));
		o->romSize = (uint32_t) room;
	}
	// The EEPROM as it comes: erased, its application register unwritten
	memset(o->m.eeprom, 0xFF, sizeof o->m.eeprom);
	memset(o->m.appRegister, 0xFF, sizeof o->m.appRegister);
	o->m.status = 0xFF;
	return true;
}

bool vxPlug(struct Vx* o, unsigned port2, unsigned disc) {
	free(o->eyes);
	o->eyes = NULL;
	o->port2 = (uint8_t) (port2 <= VX_SPEECH ? port2 : VX_CONTROLLER);
	o->disc = (uint8_t) (disc <= VX_DISC_NARROW_RED ? disc : VX_DISC_EVEN);
	if (o->port2 == VX_IMAGER) {
		o->eyes = calloc(VX_EYE_PLANES, (size_t) o->width * o->height);
		litAll(o);
		if (!o->eyes) {
			o->port2 = VX_CONTROLLER;
			return false;
		}
	}
	o->pens = o->port1 == VX_LIGHT_PEN || o->port2 == VX_LIGHT_PEN;
	return true;
}

void vxSetSpeechRom(struct Vx* o, const uint8_t* rom) {
	o->speechRomIn = rom != NULL;
	if (rom) memcpy(o->speechRom, rom, VX_SPEECH_ROM);
}

void vxPlugFirst(struct Vx* o, unsigned port1) {
	o->port1 = (uint8_t) (port1 == VX_LIGHT_PEN ? VX_LIGHT_PEN : VX_CONTROLLER);
	if (o->port1 == VX_LIGHT_PEN && o->port2 == VX_LIGHT_PEN) o->port2 = VX_CONTROLLER;
	o->pens = o->port1 == VX_LIGHT_PEN || o->port2 == VX_LIGHT_PEN;
}

// The picture's size and the beam's place on it at a scale
static void setSize(struct Vx* o, unsigned scale) {
	o->scale = (uint8_t) scale;
	o->width = VX_WIDTH * (int32_t) scale;
	o->height = VX_HEIGHT * (int32_t) scale;
	o->plane = (size_t) o->width * (size_t) o->height;
	o->tileWidth = o->width / VX_TILE_COLUMNS;
	o->tiles = (size_t) VX_TILE_COLUMNS * (size_t) (o->height / VX_TILE_LINES);
	litAll(o);
	o->centreX = CENTRE_X * (int32_t) scale;
	o->centreY = CENTRE_Y * (int32_t) scale;
	o->beamScale = BEAM_SCALE * (int32_t) scale;
}

// A plane of the picture at one scale redrawn at another: each pixel the brightest of those it covers
// (one, from a smaller scale)
static void rescale(const uint8_t* from, unsigned fromScale, uint8_t* to, unsigned toScale) {
	int32_t const width = VX_WIDTH * (int32_t) toScale, height = VX_HEIGHT * (int32_t) toScale;
	int32_t const fromWidth = VX_WIDTH * (int32_t) fromScale;
	for (int32_t y = 0; y < height; y++) {
		int32_t const y0 = y * (int32_t) fromScale / (int32_t) toScale;
		int32_t y1 = (y + 1) * (int32_t) fromScale / (int32_t) toScale;
		if (y1 <= y0) y1 = y0 + 1;
		for (int32_t x = 0; x < width; x++) {
			int32_t const x0 = x * (int32_t) fromScale / (int32_t) toScale;
			int32_t x1 = (x + 1) * (int32_t) fromScale / (int32_t) toScale;
			if (x1 <= x0) x1 = x0 + 1;
			uint8_t most = 0;
			for (int32_t j = y0; j < y1; j++) {
				for (int32_t i = x0; i < x1; i++) {
					uint8_t const v = from[j * fromWidth + i];
					if (v > most) most = v;
				}
			}
			to[y * width + x] = most;
		}
	}
}

bool vxSetScale(struct Vx* o, unsigned scale) {
	scale = scale < 1 ? 1 : scale > VX_SCALES ? VX_SCALES : scale;
	if (!o->picture) {
		o->picture = o->picture1;
		setSize(o, 1);
	}
	if (scale == o->scale) return true;
	size_t const plane = (size_t) VX_WIDTH * VX_HEIGHT * scale * scale;
	uint8_t* const picture = scale == 1 ? o->picture1 : malloc(plane);
	uint8_t* const eyes = o->eyes ? malloc(VX_EYE_PLANES * plane) : NULL;
	if (!picture || (o->eyes && !eyes)) {
		if (picture != o->picture1) free(picture);
		free(eyes);
		return false;
	}
	rescale(o->picture, o->scale, picture, scale);
	size_t const oldPlane = (size_t) o->width * o->height;
	for (unsigned i = 0; eyes && i < VX_EYE_PLANES; i++) {
		rescale(o->eyes + i * oldPlane, o->scale, eyes + i * plane, scale);
	}
	if (o->picture != o->picture1) free(o->picture);
	free(o->eyes);
	o->picture = picture;
	o->eyes = eyes;
	setSize(o, scale);
	return true;
}

void vxSetSpot(struct Vx* o, unsigned lineWidth, unsigned glow) {
	o->lineWidth = (uint8_t) (lineWidth < 1 ? 1 : lineWidth > VX_LINE_WIDEST ? VX_LINE_WIDEST : lineWidth);
	o->glow = (uint8_t) (glow > VX_GLOW_WIDEST ? VX_GLOW_WIDEST : glow);
}

void vxUnload(struct Vx* o) {
	if (o->picture != o->picture1) free(o->picture);
	o->picture = o->picture1;
	setSize(o, 1);
	if (!o->lineWidth) o->lineWidth = 1;
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
	free(o->eyes);
	o->eyes = NULL;
	o->port1 = o->port2 = VX_CONTROLLER;
	o->pens = false;
	o->ramCart = o->eepromCart = false;
	o->ramFrom = o->ramTo = 0;
	o->speechRomIn = false;
}

// The reset button: the 6809, the VIA and the PSG; the RAM kept (so the executive skips its title)
void vxReset(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	vx = o;
	o->viaBase = m->cycle;
	soundRun(o, m->cycle);
	vxViaReset(o, &m->via);
	vxPsgPower(&m->psg);
	vxCpuReset(o, &m->cpu);
	// The speech add-on, powered from the outlet, goes on; IO4 goes high with the PSG's port an input
	if (o->port2 == VX_SPEECH) speechLine(o, m->cycle);
}

void vxPower(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	// The EEPROM keeps what it holds
	uint8_t eeprom[sizeof m->eeprom], appRegister[sizeof m->appRegister];
	memcpy(eeprom, m->eeprom, sizeof eeprom);
	memcpy(appRegister, m->appRegister, sizeof appRegister);
	uint8_t const status = m->status;
	memset(m, 0, sizeof *m);
	memcpy(m->eeprom, eeprom, sizeof eeprom);
	memcpy(m->appRegister, appRegister, sizeof appRegister);
	m->status = status;
	vx = o;
	// IO7 pulled up; the disc stopped a quarter turn past its index mark
	m->io7 = 1;
	m->discAngle = (uint64_t) 1 << 62;
	// The speech add-on's chip stopped and silent, its receiver waiting with IO4 high
	vxSpeechReset(&m->speech);
	m->speechLine = 1;
	m->speechBit = 0xFF;
	m->speechStart = -(1 << 30);
	o->linePending = o->penSaw = false;
	o->ink = 0;
	if (o->eyes) memset(o->eyes, 0, (size_t) VX_EYE_PLANES * o->width * o->height);
	// The RAM starts clear but for the executive's random seed, which mustn't be 0; or undefined, as it
	// comes up (and a cartridge's 2K with it, which is otherwise cleared once, when it's loaded)
	if (o->randomRam) {
		ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_MAIN);
		size_t const cartRam = (size_t) (o->ramTo - o->ramFrom);
		if (o->ramFrom) ramFillBytes(o->rom + o->ramFrom, cartRam, 0xFF, RAMFILL_CART);
	} else {
		m->ram[0x7E] = 0x5B;
		m->ram[0x7F] = 0xA7;
	}
	vxViaPower(&m->via);
	vxPsgPower(&m->psg);
	m->porta = vxViaOutA(&m->via);
	m->portb = vxViaOutB(&m->via);
	m->ramp = !(m->portb & PB_RAMP);
	m->zero = !vxViaOutCa2(&m->via);
	m->blank = (uint8_t) vxViaOutCb2(&m->via);
	m->dacX = asSigned(m->porta);
	memset(o->picture, 0, (size_t) o->width * o->height);
	vxReset(o);
	if (o->port2 != VX_CONTROLLER) vxViaInCa1(o, &m->via, 1);
}

// A state: the machine, the picture (the imager's two eyes' in its place while it's plugged in) at the
// scale it's drawn at, and a cartridge's RAM. At 1x it's as it was before there were scales; at a larger
// one its magic ends in the scale's digit. One saved at any scale loads at any other, the picture redrawn.
static size_t pictureSizeAt(const struct Vx* o, unsigned scale) {
	return (o->eyes ? (size_t) VX_EYE_PLANES : 1u) * VX_WIDTH * VX_HEIGHT * scale * scale;
}

static size_t pictureSize(const struct Vx* o) {
	return pictureSizeAt(o, o->scale);
}

size_t vxStateSize(const struct Vx* o) {
	return sizeof stateMagic + sizeof(struct VxMachine) + pictureSize(o) + (size_t) (o->ramTo - o->ramFrom);
}

void vxSaveState(const struct Vx* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	if (o->scale > 1) {
		memcpy(out, scaledMagic, sizeof scaledMagic);
		out[sizeof scaledMagic - 1] = (uint8_t) ('0' + o->scale);
	}
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
	memcpy(out + sizeof stateMagic + sizeof o->m, o->eyes ? o->eyes : o->picture, pictureSize(o));
	if (o->ramTo) {
		memcpy(out + sizeof stateMagic + sizeof o->m + pictureSize(o), o->rom + o->ramFrom,
			(size_t) (o->ramTo - o->ramFrom));
	}
}

static int32_t clampRange(int32_t v, int32_t low, int32_t high) {
	return v < low ? low : v > high ? high : v;
}

bool vxLoadState(struct Vx* o, const uint8_t* in, size_t size) {
	if (size < sizeof stateMagic) return false;
	unsigned saved = 1;
	if (memcmp(in, stateMagic, sizeof stateMagic)) {
		saved = (unsigned) (in[sizeof scaledMagic - 1] - '0');
		if (memcmp(in, scaledMagic, sizeof scaledMagic - 1) || saved < 2 || saved > VX_SCALES) return false;
	}
	size_t const pictureBytes = pictureSizeAt(o, saved);
	if (size < sizeof stateMagic + sizeof(struct VxMachine) + pictureBytes + (size_t) (o->ramTo - o->ramFrom)) {
		return false;
	}
	struct VxMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	const uint8_t* const picture = in + sizeof stateMagic + sizeof *m;
	if (saved == o->scale) {
		memcpy(o->eyes ? o->eyes : o->picture, picture, pictureSize(o));
	} else {
		// Saved at another scale: redrawn at this one
		size_t const from = pictureBytes / (o->eyes ? VX_EYE_PLANES : 1u), to = pictureSize(o) / (o->eyes ? VX_EYE_PLANES : 1u);
		for (unsigned i = 0; i < (o->eyes ? (unsigned) VX_EYE_PLANES : 1u); i++) {
			rescale(picture + i * from, saved, (o->eyes ? o->eyes : o->picture) + i * to, o->scale);
		}
	}
	litAll(o);
	if (o->ramTo) {
		memcpy(o->rom + o->ramFrom, picture + pictureBytes, (size_t) (o->ramTo - o->ramFrom));
	}
	o->linePending = o->penSaw = false;
	vx = o;
	vxCpuLoaded(&m->cpu);
	vxViaLoaded(&m->via);
	vxPsgLoaded(&m->psg);
	// Keep a crafted state's times and counts in range
	int32_t const end = VX_FRAME * VX_TICKS;
	if (m->cycle < 0 || m->cycle >= VX_FRAME) m->cycle = 0;
	m->beamTick = clampRange(m->beamTick, -end, end);
	m->psgCycle = clampRange(m->psgCycle, -VX_FRAME, VX_FRAME);
	m->eventHead %= VX_EVENTS;
	if (m->eventCount > VX_EVENTS) m->eventCount = 0;
	for (int i = 0; i < VX_EVENTS; i++) {
		m->events[i].tick = clampRange(m->events[i].tick, -end, 2 * end);
		if (m->events[i].kind >= VX_EV_KINDS) m->events[i].kind = VX_EV_X;
	}
	m->ramp &= 1;
	m->zero &= 1;
	m->blank &= 1;
	m->beamX = limitBeam(m->beamX);
	m->beamY = limitBeam(m->beamY);
	m->dwell = clampRange(m->dwell, 0, DWELL_LIMIT);
	if (m->soundSteps >= VX_SOUND_TICK / VX_PSG_STEP) m->soundSteps = 0;
	m->soundSum = clampRange(m->soundSum, -(1 << 20), 1 << 20);
	m->dcLevel = clampRange(m->dcLevel, -(1 << 24), 1 << 24);
	m->io7 &= 1;
	m->penLit &= 1;
	m->firq &= 1;
	m->penSeen = clampRange(m->penSeen, -(1 << 30), end);
	if (m->discSpeed > DISC_TOP) m->discSpeed = DISC_TOP;
	m->wireLow &= 1;
	if (m->wirePhase >= WIRE_PHASES) m->wirePhase = WIRE_IDLE;
	m->wireBits &= 7;
	m->wireStep %= 3;
	m->wireCount &= 63;
	if ((m->wirePhase == WIRE_MATCH || m->wirePhase == WIRE_ROM_OUT) && m->wireCount >= 8) m->wireCount = 0;
	m->wireFell = clampRange(m->wireFell, -(1 << 30), end);
	m->wirePullFrom = clampRange(m->wirePullFrom, -(1 << 30), 2 * end);
	m->wirePullTo = clampRange(m->wirePullTo, -(1 << 30), 2 * end);
	vxSpeechLoaded(&m->speech);
	m->speechPhase = clampRange(m->speechPhase, 0, VX_SPEECH_SAMPLE - 1);
	m->speechLine &= 1;
	if (m->speechBit > 9) m->speechBit = 0xFF;
	m->speechStart = clampRange(m->speechStart, -(1 << 30), VX_FRAME);
	return true;
}

// Notes on the choices made where GCE published nothing and the data sheets don't reach, and where MAME's
// vectrex driver (0.289) is followed or not:
// 1. The 6809, the VIA and the PSG run on through the frames without a break, as nothing in the console
//    has a frame: the beam is drawn as the game moves it, and each game paces its own refresh, most with
//    the executive's refresh wait (timer 2 at the period kept at $C83D, 30,000 cycles unless the game
//    sets another; some set 45,000 or 49,152, some a shorter one than their drawing takes, and some
//    don't wait at all). A frame is a fixed 30,000 cycles of that run (1.5 MHz / 50), the screen shown
//    as it stands at its end: the beam's light in those cycles over what's left of the earlier light,
//    faded a quarter a frame (note 11). So a game at another period runs at its own speed (vxrun's DUMP
//    counts the executive's passes against the period set: 33.3 a second for 45,000, as set), its
//    refresh drifting through the frames as it drifts past a camera's, and a frame may hold a part of
//    two of its refreshes or of none (that frame then shows only the fading light, a flicker the screen
//    has too). MAME instead sets its screen's refresh from timer 2's writes.
// 2. The scale, the delay and the integrators follow MAME: a DAC step for a cycle moves the beam 550/65536
//    of a pixel of a 400 by 300 screen; the DAC, the multiplexer's holds, RAMP and ZERO act 8.5 us late
//    (51 crystal clocks), the blanking (CB2) at once; each integrator takes its input plus the zero
//    reference.
// 3. ZERO (CA2 low) holds the integrators at the centre for as long as it's low; MAME moves the beam to
//    the centre (offset by the zero reference) once, as CA2 falls.
// 4. The multiplexer's selected hold follows the DAC whenever the multiplexer is on, including a channel
//    changed while it stays on; MAME updates it only as PB0 falls and as port A is written.
// 5. The PSG's bus follows BDIR and BC1 as levels: a port A change while writing or latching goes to the
//    PSG too; MAME acts only on port B writes.
// 6. Port A as the DAC sees it is the VIA's outputs, its inputs high; MAME's DAC takes the PSG's byte
//    after a read.
// 7. The cartridge over 32K is banked by PB6's level, high (pulled up) while PB6 is an input; MAME
//    switches on port B writes and starts with the upper bank. No cartridge in MAME's list is over 32K.
// 8. $D800-$DFFF selects the RAM and the VIA together (written both; read, the two ANDed); $8000-$C7FF
//    reads all ones. MAME maps neither.
// 9. The RAM starts clear but for the random seed at $C87E-$C87F, set to fixed odd bytes (MAME: random
//    ones), so runs repeat.
// 10. CA1 is the PSG's IO7 line (GCE's logic board schematic: VIA pin 40 to IO7, with a 3.3K pull-up),
//     which the second controller's fourth button pulls low; with a controller there, CA1 is set from
//     the button once a frame. The schematic wires IO3, the first controller's fourth button, to the
//     6809's FIRQ the same way, set once a frame too (or by the light pen there, note 16).
// 11. The picture: lines and spots drawn into 360 by 480 grey levels, each pixel the brighter of what it
//     held and what the beam gives it: the brightness (Z) times the time the beam spends on the pixel,
//     saturating and through a square root (brightness()); each frame the picture fades by a quarter, a
//     phosphor's glow. At a larger scale see note 19.
// 12. The DAC's sound and the PSG's three channels are mixed at fixed levels (the PSG's at half the
//     Intellivision's scale, a DAC step at 64) through a DC blocker. Channel Selection's switches (muted)
//     leave a channel, its tone and the noise mixed into it, out of the mix only: the PSG runs as ever
//     and nothing saved changes.
// 13. A cartridge whose header has "SRAM" at byte 6 (where the year goes) is RAM over $0000-$7FFF, loaded
//     with its image and written by the 6809, as MAME's vec_sram slot has it (MAME writes into its image
//     too, and notes that how much RAM such boards have isn't known); kept in states, not in a save file,
//     as nothing says it's battery-backed. None of MAME's list or No-Intro's sets is one. One of GCE's
//     light pen cartridges, an animation program (MAME's animactn, CRC 9F62E167), keeps its drawings in 2K
//     of RAM at $2000-$27FF: its code clears $2000-$22FF and $2507-$27EF, keeps its variables at
//     $2300-$236F and reads them back. MAME's list has it as an 8K ROM alone, its writes lost and its reads
//     $FF; so read, the program takes a list from that RAM that never ends, copies it over its stack and
//     runs off into the executive ROM's data once its title has gone. Here it has the 2K (cleared when
//     loaded, kept in states; where else the board decodes it isn't known, so only there).
// 14. The VIA takes each access in the cycle of the instruction that the 6809 makes it in (M6809_TIME),
//     having run on to there. Not all come equally late: a STA's is in its last cycle, a CLR reads two
//     before it writes, a STD writes two registers a cycle apart. So a line's length and its blanking are
//     to the cycle, and a DEC that turns the beam on finds the shift before it over. What an instruction
//     pushes to the VIA, or an indirect address it reads from there, is taken with no more run.
// 15. The light pen and the 3D imager plug into the second controller's outlet (GCE's owner's manuals:
//     "the left outlet ... the same outlet used for a second control panel"); either one is chosen when
//     the game loads (vxAccessoryFor by MAME's list: the three light pen cartridges and the four 3D ones)
//     and leaves the second controller unplugged. With one there, the beam is followed up to each
//     instruction rather than only to each change of its signals: a lit line is still drawn in one piece
//     as it ends (endLine), so the picture is the same either way (vxrun's FOLLOW checks it), and IO7 is
//     the PSG's port as it drives it (high while an input) ANDed with the accessory's pull-down, sent to
//     CA1 after each instruction (so up to an instruction late).
// 16. The light pen pulls IO7 low while it sees light. The pen cartridges set CA1 to its falling edge,
//     and time its interrupt against a line they draw to find where the pen is, so the pen sees the beam
//     only as it passes: a lit line or spot within 3 pixels of where the pen is held, IO7 staying low
//     10 us after (a guess at the phosphor's glow and the pen's response; GCE gives neither). The pen
//     sees the beam whatever its brightness. MAME pulses CA1 when the beam comes near (or FIRQ for a pen
//     in the first outlet). The pen in the first outlet (an option, and plugged in there for the one
//     cartridge that wants it, a prototype of GCE's: vxFirstFor; GCE's manuals put the pen in the second)
//     pulls IO3 low the same way, with IO0-IO2 pulled up: IO3, as the PSG drives it and the pen pulls it,
//     is FIRQ, a level as the schematic wires it (MAME pulses it once as the beam reaches the pen).
//     Checked with that cartridge's menu, and a test program of a few lines that counts its FIRQs.
// 17. The 3D imager: a disc, half black and half three colours, spun by a motor in front of the eyes, which
//     are on opposite sides of the hub, so the coloured half passes one eye while the black covers the
//     other. An index mark holds IO7 low as it passes. The games measure each turn with timer 2 against
//     CA1's rising edge (the mark's end), switch the motor on from the index for part of the turn by
//     driving the PSG's port as an output ($80: IO0-IO6 low) and off by making it an input again, and draw
//     each eye's picture in turn, a colour at a time, as the disc's colours pass. Which line drives the
//     motor isn't documented: MAME says IO6, a maker of replica imagers the controller port's pin 2 (IO5);
//     the games drive both together, and IO6 is taken here. GCE published nothing of the motor: here a
//     first-order motor, up to 40 turns a second with a 0.7 s time constant, slowing with a 2.8 s one when
//     off, fast enough that the games' starting loop (three turns, each inside timer 2's period) passes and
//     their speed control settles within three seconds; the mark is a 32nd of a turn (wider than the time
//     between the starting loop's looks at IO7, which a narrower one could fall between). The colours'
//     widths are MAME's figures for the two discs (from drawings of them), which a replica's photographs
//     agree with; the right eye sees the first half turn after the mark, as in MAME, and the games'
//     pictures then have the depth their scenes need (a horizon farthest). Each eye gets its own picture,
//     the beam's light through the colour before it, faded as the grey one is.
// 18. The 1-Wire EEPROM (a Dallas DS2430A, after its data sheet) on PB6, as homebrew cartridges with a
//     high-score save have it (none in MAME's list's description; found by their code, which sends Copy
//     Scratchpad and its key). The cartridge pulls the line low by making PB6 an output (ORB's bit 6 at
//     0) and lets it go by making it an input, timing the slots with timer 2; the EEPROM reads a bit 30 us
//     into its slot, holds the line low 30 us to send a 0, and answers a reset (480 us or more) with a
//     presence pulse 30 us later, 120 us long, all inside the data sheet's ranges. Every ROM and memory
//     command is there; Copy Scratchpad copies at once (the data sheet allows 10 ms). Its 32 bytes are the
//     save file and keep through power; it starts erased ($FF), as the data sheet doesn't say. Only a
//     cartridge of 32K or less has one, as PB6 banks a bigger one.
// 19. The picture at 2x to 4x (vxSetScale): the beam's lines are drawn at that size from the integrators'
//     own positions, as MAME's vector renderer keeps a frame's lines in the screen's own coordinates and
//     draws them at the output's size, not enlarged from a smaller picture. A line's energy a pixel is
//     reckoned in pixels of the 1x picture, so it's as bright at each scale, one pixel wide (a scale's
//     pixel) unless the spot is made wider (vxSetSpot): its width is across the line, as MAME's beam
//     width is, measured along the screen's nearer axis and widened by the line's slant, and its glow a
//     few pixels more each side fading from half the brightness, drawn with the line (MAME's glow is a
//     filter over the finished picture in its shaders; nothing of it is taken). The light pen is placed
//     on the 1x picture's pixels at every scale, so a game sees the same pen at each; a state keeps the
//     picture at its scale (its magic says which), and one at another is redrawn on loading, each pixel
//     the brightest of those it covers.
// 20. Power-On Memory's Random (ramfill.h) fills the 1K of RAM and a cartridge's 2K at $2000 at power on;
//    the reset button keeps them, as it did. Zeroed keeps the clear RAM with a seed for the executive's
//    random numbers. MAME's driver sets only that seed at random, saying that filling all the RAM at
//    random upsets one game; real RAM comes up undefined all the same, so Random is the console's way.
// 21. The speech add-on: homebrew's VecVoice, an SP0256-AL2 (Arqulators' shared snd/sp0256, its ROM
//     GI's) in the second outlet. Nothing published on it is on hand (MAME's list only says two of its
//     games use it, unemulated), so it's built from what the games do. Two games (a remake of an arcade
//     maze shooter and a pair of arcade remakes, MAME's verzerk and protyasi, the CRCs in speechRoms)
//     share one driver: it latches PSG register 7, then sends each byte as serial, 8 data bits lowest
//     first between a start and a stop bit, timed by timer 1 free-running at 158 cycles a bit (9,494 baud:
//     9,600 within 1.2%), making the PSG's port an output for a 0 (driving register 14, left at 0, onto
//     IO0-IO7) and an input again (pulled up) for a 1; it sends a byte only while the executive's button
//     reading saw one of the second outlet's lines (IO4-IO7) low, and once a frame. The bytes are
//     allophones of the SP0256-AL2's data sheet (0 to 63, a negative one ending a phrase), whose phrases
//     read as the games' words. So here a receiver at 9,600 baud reads IO4 (the outlet's first pin) and
//     gives each byte to the chip through ALD on A1-A6, and the chip's LRQ, low while it takes an address,
//     is IO5, the line "ready" is read from. Which pins the add-on really uses, and how its receiver
//     drives A7 and A8, aren't known; IO4 and IO5 are what a third homebrew game uses with the same
//     driver (it sets register 14 to $EF, driving only IO4, and waits for IO5 low), but the codes it
//     sends are 128 and up, not the SP0256-AL2's: they look like a SpeakJet's, the chip the later VecVox
//     is said to have, which isn't emulated (nothing on hand documents it), so Auto picks the add-on only
//     for the two. The chip runs at its own 10,000 samples a second, 150 cycles each, mixed at half its swing (as the PSG is at
//     half the Intellivision's scale) after the DC blocker; it and the receiver are followed to each read
//     of the PSG's port, and run on with the sound. The console's reset button leaves the add-on as it is.
