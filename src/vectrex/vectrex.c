/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "vectrex.h"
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
static const char stateMagic[8] = { 'A', 'R', 'Q', 'V', 'E', 'C', 'X', '1' };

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

static inline void plot(struct Vx* o, int32_t x, int32_t y, uint8_t b) {
	if ((uint32_t) x < VX_WIDTH && (uint32_t) y < VX_HEIGHT) {
		uint8_t* const p = &o->picture[y * VX_WIDTH + x];
		if (*p < b) *p = b;
	}
}

// Where an integrator's output falls, in 1/16 pixels across and down
static inline int32_t screenX(int32_t x) {
	return CENTRE_X + ((x * BEAM_SCALE) >> 16);
}

static inline int32_t screenY(int32_t y) {
	return CENTRE_Y - ((y * BEAM_SCALE) >> 16);
}

// The beam swept from one place to another in dt quarter cycles: the energy each pixel gets is the
// brightness times the time the beam spends on it
static void drawLine(struct Vx* o, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t dt) {
	int32_t const ax = screenX(x0), ay = screenY(y0), bx = screenX(x1), by = screenY(y1);
	int32_t const dx = bx - ax, dy = by - ay;
	int32_t const adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	int32_t const length = adx > ady ? adx : ady;
	uint8_t const b = brightness(o->m.shZ * dt * 7 / (length > 16 ? length : 16));
	if (!b) return;
	int32_t steps = length >> 4;
	if (!steps) {
		plot(o, ax >> 4, ay >> 4, b);
		return;
	}
	if (steps > 4096) steps = 4096;
	int32_t px = ax * 4096, py = ay * 4096;
	int32_t const sx = dx * 4096 / steps, sy = dy * 4096 / steps;
	for (int32_t i = 0; i <= steps; i++) {
		plot(o, px >> 16, py >> 16, b);
		px += sx;
		py += sy;
	}
}

// The beam standing lit in one place, as long as it has
static void drawDot(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	plot(o, screenX(m->beamX) >> 4, screenY(m->beamY) >> 4, brightness(m->shZ * m->dwell * 7 / 16));
}

static inline int32_t limitBeam(int32_t v) {
	return v > BEAM_LIMIT ? BEAM_LIMIT : v < -BEAM_LIMIT ? -BEAM_LIMIT : v;
}

// The beam followed to tick with the analog signals as they stand: held at the centre while the
// integrators are zeroed, swept while RAMP runs them (each integrating the DAC's or the Y hold's value
// plus the zero reference, as MAME has it), else standing; lit while unblanked with a brightness above 0
static void follow(struct Vx* o, int32_t tick) {
	struct VxMachine* const m = &o->m;
	int32_t const dt = tick - m->beamTick;
	if (dt <= 0) return;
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
		if (x != m->beamX || y != m->beamY) {
			if (lit) drawLine(o, m->beamX, m->beamY, x, y, dt);
			m->beamX = x;
			m->beamY = y;
			m->dwell = 0;
			return;
		}
	}
	if (lit) {
		m->dwell = m->dwell + dt > DWELL_LIMIT ? DWELL_LIMIT : m->dwell + dt;
		drawDot(o);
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

// The beam followed to tick, through the changes due by then
static void beamTo(struct Vx* o, int32_t tick) {
	struct VxMachine* const m = &o->m;
	while (m->eventCount && m->events[m->eventHead].tick <= tick) {
		const struct VxEvent* const e = &m->events[m->eventHead];
		follow(o, e->tick);
		apply(m, e);
		m->eventHead = (uint8_t) ((m->eventHead + 1) % VX_EVENTS);
		m->eventCount--;
	}
	follow(o, tick);
}

// A change to the analog side, due at tick (later than any queued)
static void enqueue(struct Vx* o, int32_t tick, unsigned kind, int value) {
	struct VxMachine* const m = &o->m;
	if (m->eventCount == VX_EVENTS) {
		beamTo(o, m->events[m->eventHead].tick);
	}
	struct VxEvent* const e = &m->events[(m->eventHead + m->eventCount) % VX_EVENTS];
	e->tick = tick;
	e->kind = (uint8_t) kind;
	e->value = (int8_t) value;
	m->eventCount++;
}

// Each frame the glow fades by a quarter (rounded up, so the faintest go out)
static void fade(struct Vx* o) {
	for (int i = 0; i < VX_WIDTH * VX_HEIGHT; i++) {
		o->picture[i] = (uint8_t) (o->picture[i] - ((o->picture[i] + 3) >> 2));
	}
}

// --- The sound

static inline int32_t levelSum(const struct VxMachine* m, const uint8_t level[3]) {
	return psgLevels[level[0]] + psgLevels[level[1]] + psgLevels[level[2]] + m->shAudio * DAC_LEVEL;
}

// A run of PSG steps at one output, added to the samples it falls in, each through a DC blocker (a
// high-pass at about 15 Hz)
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

#define AY8910_NAME(x) vxPsg##x
#define AY8910_PORT_IN(s, n) ((n) ? (uint8_t) 0xFF : (uint8_t) ~(vx->buttons[0] | vx->buttons[1] << 4))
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
	int32_t sum = levelSum(m, level);
	while (steps) {
		unsigned run = vxPsgSkip(&m->psg, steps, 7);
		if (!run) {
			vxPsgStep(&m->psg, level);
			sum = levelSum(m, level);
			run = 1;
		}
		steps -= run;
		soundOut(o, sum, run);
	}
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
}

// CA2 low zeroes the integrators; CB2 high unblanks the beam, at once
static void ca2Out(struct Vx* o, unsigned level, int at) {
	enqueue(o, (o->viaBase + at) * VX_TICKS + VX_ANALOG_DELAY, VX_EV_ZERO, !level);
}

static void cb2Out(struct Vx* o, unsigned level, int at) {
	beamTo(o, (o->viaBase + at) * VX_TICKS);
	o->m.blank = (uint8_t) level;
}

// Port A reads the PSG's register while BDIR is low and BC1 high
static uint8_t portAIn(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	return (m->portb & (PB_BDIR | PB_BC1)) == PB_BC1 ? vxPsgLoad(&m->psg, m->psg.address) : 0xFF;
}

// PB5 is the comparator: high while the pot the multiplexer's channel selects (the first controller's X
// and Y, the second's X and Y) stands above the DAC's output
static uint8_t portBIn(const struct Vx* o) {
	unsigned const channel = (o->m.portb & PB_SELECT) >> 1;
	return o->stick[channel >> 1][channel & 1] > asSigned(o->m.porta) ? 0xFF : (uint8_t) ~PB_COMPARE;
}

#define M6522_NAME(x) vxVia##x
#define M6522_BUS struct Vx
#define M6522_PORT_A_IN(m) portAIn(m)
#define M6522_PORT_B_IN(m) portBIn(m)
#define M6522_PORT_A_OUT(m, v, at) portAOut((m), (v), (at))
#define M6522_PORT_B_OUT(m, v, at) portBOut((m), (v), (at))
#define M6522_CA2_OUT(m, l, at) ca2Out((m), (l), (at))
#define M6522_CB2_OUT(m, l, at) cb2Out((m), (l), (at))
#include "m6522/m6522.inc"

// --- The bus

// The cartridge at $0000-$7FFF (0xFF past its end, as MAME has it); one over 32K is two banks, the one
// PB6 selects (high, the upper, while PB6 is an input, pulled up)
static inline uint8_t cartRead(const struct Vx* o, uint16_t a) {
	if (o->romSize > 0x8000) return o->rom[(o->m.portb & PB_BANK) << 9 | a];
	return a < o->romSize ? o->rom[a] : 0xFF;
}

// The RAM at $C800-$CFFF (1K, twice), the VIA at $D000-$D7FF (its 16 registers over and over), both at
// $D800-$DFFF (written together; read, the RAM's byte ANDed with the VIA's), the executive ROM at
// $E000-$FFFF, and nothing (all ones) at $8000-$C7FF
static inline uint8_t busRead(struct Vx* o, uint16_t a) {
	if (a < 0x8000) return cartRead(o, a);
	if (a >= 0xE000) return o->bios[a - 0xE000];
	if (a < 0xC800) return 0xFF;
	if (a < 0xD000) return o->m.ram[a & 0x3FF];
	uint8_t const v = vxViaRead(o, &o->m.via, a & 15);
	return a < 0xD800 ? v : (uint8_t) (v & o->m.ram[a & 0x3FF]);
}

static inline void busWrite(struct Vx* o, uint16_t a, uint8_t v) {
	if (a < 0xC800 || a >= 0xE000) return;
	if (a < 0xD000 || a >= 0xD800) o->m.ram[a & 0x3FF] = v;
	if (a >= 0xD000) vxViaWrite(o, &o->m.via, a & 15, v);
}

#define M6809_NAME(x) vxCpu##x
#define M6809_BUS struct Vx
#define M6809_READ(m, a) busRead((m), (uint16_t) (a))
#define M6809_WRITE(m, a, v) busWrite((m), (uint16_t) (a), (uint8_t) (v))
#define M6809_IRQ(m) vxViaIrq(&(m)->m.via)
#define M6809_FIRQ(m) 0
#include "m6809/m6809.inc"

// --- Running

void vxRunFrame(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	vx = o;
	o->soundFrames = 0;
	fade(o);
	// CA1 follows the PSG's IO7, the second controller's fourth button
	o->viaBase = m->cycle;
	vxViaInCa1(o, &m->via, (o->buttons[1] & VX_BUTTON4) ? 0 : 1);
	while (m->cycle < VX_FRAME) {
		o->viaBase = m->cycle;
		int const n = vxCpuStep(o, &m->cpu);
		vxViaRun(o, &m->via, n);
		m->cycle += n;
	}
	int32_t const end = VX_FRAME * VX_TICKS;
	beamTo(o, end);
	soundRun(o, VX_FRAME);
	m->cycle -= VX_FRAME;
	m->beamTick -= end;
	m->psgCycle -= VX_FRAME;
	for (int i = 0; i < m->eventCount; i++) {
		m->events[(m->eventHead + i) % VX_EVENTS].tick -= end;
	}
	m->frame++;
}

// --- Loading, power and states

bool vxLoad(struct Vx* o, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t size) {
	if (!bios || biosSize != sizeof o->bios || size > 0x10000 || (size && !rom)) return false;
	vxUnload(o);
	memcpy(o->bios, bios, sizeof o->bios);
	if (size) {
		size_t const room = size > 0x8000 ? 0x10000 : size;
		o->rom = malloc(room);
		if (!o->rom) return false;
		memset(o->rom, 0xFF, room);
		memcpy(o->rom, rom, size);
		o->romSize = (uint32_t) room;
	}
	return true;
}

void vxUnload(struct Vx* o) {
	free(o->rom);
	o->rom = NULL;
	o->romSize = 0;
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
}

void vxPower(struct Vx* o) {
	struct VxMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	vx = o;
	// The RAM starts clear but for the executive's random seed, which mustn't be 0
	m->ram[0x7E] = 0x5B;
	m->ram[0x7F] = 0xA7;
	vxViaPower(&m->via);
	vxPsgPower(&m->psg);
	m->porta = vxViaOutA(&m->via);
	m->portb = vxViaOutB(&m->via);
	m->ramp = !(m->portb & PB_RAMP);
	m->zero = !vxViaOutCa2(&m->via);
	m->blank = (uint8_t) vxViaOutCb2(&m->via);
	m->dacX = asSigned(m->porta);
	memset(o->picture, 0, sizeof o->picture);
	vxReset(o);
}

size_t vxStateSize(void) {
	return sizeof stateMagic + sizeof(struct VxMachine) + VX_WIDTH * VX_HEIGHT;
}

void vxSaveState(const struct Vx* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
	memcpy(out + sizeof stateMagic + sizeof o->m, o->picture, sizeof o->picture);
}

static int32_t clampRange(int32_t v, int32_t low, int32_t high) {
	return v < low ? low : v > high ? high : v;
}

bool vxLoadState(struct Vx* o, const uint8_t* in, size_t size) {
	if (size < vxStateSize() || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct VxMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	memcpy(o->picture, in + sizeof stateMagic + sizeof *m, sizeof o->picture);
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
	return true;
}

// Notes on the choices made where GCE published nothing and the data sheets don't reach, and where MAME's
// vectrex driver (0.289) is followed or not:
// 1. A frame is a fixed 30,000 cycles (1.5 MHz / 50), the period the executive ROM sets timer 2 to; the
//    games' own refresh isn't followed (MAME's screen does follow T2's writes).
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
// 10. CA1 follows the second controller's fourth button (the PSG's IO7 line), as MAME says the 3D
//     imager's index pulse does; the imager and the light pen aren't emulated.
// 11. The picture: lines and spots drawn into 360 by 480 grey levels, each pixel the brighter of what it
//     held and what the beam gives it: the brightness (Z) times the time the beam spends on the pixel,
//     saturating and through a square root (brightness()); each frame the picture fades by a quarter, a
//     phosphor's glow.
// 12. The DAC's sound and the PSG's three channels are mixed at fixed levels (the PSG's at half the
//     Intellivision's scale, a DAC step at 64) through a DC blocker.
// 13. Cartridges with SRAM (MAME's "SRAM" header) aren't supported.
// 14. The 6809 core doesn't say in which of an instruction's cycles it reads or writes, so the VIA takes
//     each access at the instruction's first cycle and then runs through the instruction's cycles: its
//     pins change up to a few cycles early, all by the same amount, so a line's length (timer 1 against
//     RAMP) and its blanking (the shift register against RAMP) keep their timing.
