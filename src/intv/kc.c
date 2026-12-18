/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "kc.h"
#include "ramfill.h"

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

// --- The tape drive ---
//
// A cassette's two data tracks as cells of 1/3000 second at play speed, each holding a bit or no signal
// (unrecorded, erased, or the clear leader past either end); its two audio tracks, where it has them, as
// KC_TAPE_AUDIO samples a cell, played into the console's sound (note 14). The drive's clock ticks each
// 1/3000 second while the tape moves. Playing, a cell passes the
// heads each tick and the drive interrupts the 6502 with the bit it read (and whether there was any
// signal); recording, it puts the bit last written to $4040 in the cell. Winding, the tape moves
// TAPE_WIND times as fast and nothing is read but the gaps. The tape takes time to get up to speed and to
// stop: its speed changes by TAPE_PULL each tick. What's taken from the ROM and what's chosen is in note
// 10.

// The cells: 2 bits each, four to a byte, the first in the low bits; 0 no signal, 2 a 0, 3 a 1 (1 isn't
// written, and reads as no signal)
enum { TAPE_NONE = 0, TAPE_ZERO = 2, TAPE_ONE = 3 };
// Cells a second at play speed; how many times as fast it winds; the clear leader at each end, in cells;
// the speed's units (a cell a tick, play speed, being TAPE_SPEED) and how much it changes a tick
enum { TAPE_RATE = 3000, TAPE_WIND = 20, TAPE_LEADER = 2 * TAPE_RATE, TAPE_SPEED = 1000, TAPE_PULL = 50 };
// The file: "ARQKCTAP", its version, the cell rate, then the cells on each track and the two tracks;
// from version 2, the audio tracks' samples a cell before them and the audio tracks after them
enum { TAPE_HEAD = 20, TAPE_HEAD_AUDIO = 24, TAPE_VERSION = 1, TAPE_VERSION_AUDIO = 2, TAPE_MOST = 60 * 60 * TAPE_RATE };

static size_t trackBytes(uint32_t cells) {
	return (cells + 3u) / 4;
}

static unsigned cellAt(const uint8_t* track, uint32_t i) {
	return track[i >> 2] >> (i & 3) * 2 & 3;
}

static void cellSet(uint8_t* track, uint32_t i, unsigned value) {
	unsigned const shift = (i & 3) * 2;
	track[i >> 2] = (uint8_t) ((track[i >> 2] & ~(3u << shift)) | value << shift);
}

static bool tapeIn(const struct IntvKc* k) {
	return k->tape && !k->tapeEjected;
}

// The track the mode bit picks (1 the read-only one, A; 0 the other, B), at the cell under the heads
static unsigned cellUnder(const struct IntvKc* k) {
	int32_t const at = k->s.tapePosition;
	if (at < 0 || (uint32_t) at >= k->tapeCells) {
		return TAPE_NONE;
	}
	return cellAt(k->tape + (k->s.mode ? 0 : trackBytes(k->tapeCells)), (uint32_t) at);
}

// The motor's bits: on ($4020), winding ($4021) and forward ($4022)
enum { MOTOR_ON = 4, MOTOR_WIND = 2, MOTOR_FORWARD = 1 };

// The speed the motor drives the tape at: play speed forward, winding TAPE_WIND times that either way
static int32_t tapeDrive(const struct IntvKc* k) {
	if (!tapeIn(k) || !(k->s.motor & MOTOR_ON)) {
		return 0;
	}
	switch (k->s.motor & (MOTOR_WIND | MOTOR_FORWARD)) {
	case MOTOR_FORWARD: return TAPE_SPEED;
	case MOTOR_WIND | MOTOR_FORWARD: return TAPE_WIND * TAPE_SPEED;
	case MOTOR_WIND: return -TAPE_WIND * TAPE_SPEED;
	}
	return 0;
}

static bool tapeMoving(const struct IntvKc* k) {
	return tapeIn(k) && (tapeDrive(k) || k->s.tapeSpeed);
}

// The drive's signals, bit 7 of $4000 to $4005: the bit read, the watermark (always there), the leader,
// no cassette, not in a gap (a signal on the track picked), no signal in the last cell. With no cassette
// in: no data, no leader seen, no signal
static uint8_t tapeRead(const struct IntvKc* k, unsigned r) {
	static const uint8_t empty[6] = { 0, 0x80, 0, 0x80, 0, 0x80 };
	if (!tapeIn(k)) {
		return empty[r];
	}
	int32_t const at = k->s.tapePosition;
	switch (r) {
	case 0: return (uint8_t) (k->s.tapeBit << 7);
	case 2: return at < 0 || (uint32_t) at >= k->tapeCells ? 0x80 : 0;
	case 3: return 0;
	case 4: return cellUnder(k) >= TAPE_ZERO ? 0x80 : 0;
	case 5: return (uint8_t) (k->s.tapeDropout << 7);
	}
	return 0x80;
}

// The next tick's time: 1/3000 second of the CP1610's (and 6502's) clock, kept to the twelve-thousandth
// of a cycle (the clock being 3579545/4 Hz)
static void tapeNext(struct IntvKc* k) {
	k->s.tapePhase += 3579545u;
	k->s.tapeAt += (int32_t) (k->s.tapePhase / 12000u);
	k->s.tapePhase %= 12000u;
}

// The motor started, stopped or changed, or the cassette in or out: the ticks timed from now (while the
// tape moves)
static void tapeTime(struct IntvKc* k) {
	if (!tapeMoving(k)) {
		k->s.tapeAt = INT32_MAX;
	} else if (k->s.tapeAt == INT32_MAX) {
		k->s.tapeAt = k->s.cycle;
		k->s.tapePhase = 0;
		tapeNext(k);
	}
}

static void kcIrq(struct IntvKc* k);

// --- The audio tracks ---
//
// Heard while the tape plays (the motor on, forward, not winding), each but where its mute is set; their
// samples go into the console's sound at the frame's end, each of the sound's samples taking the tape
// where the frame's marks put it then (between two, from the first's place and speed), between the
// track's two samples either side. Recording with the mode bit set (track B's audio, from the
// microphone, which isn't here) records silence on track B's audio.

// Where a mark has the tape a number of cycles after it, in thousandths of a cell (a tick being
// 3579545 / 12000 cycles)
static int64_t markAt(const struct IntvKcMark* m, int32_t cycle) {
	return m->at + (int64_t) m->speed * (cycle - m->cycle) * 12000 / 3579545;
}

static uint8_t tapeHeard(const struct IntvKc* k) {
	if (!k->audio || !tapeIn(k) || k->s.motor != (MOTOR_ON | MOTOR_FORWARD)) {
		return 0;
	}
	return (uint8_t) ((k->s.muteA ? 0 : 1) | (k->s.muteB ? 0 : 2));
}

// A mark at a cycle: at a tick, where the tape is; at a change, where the last mark has it then
static void tapeMark(struct IntvKc* k, int32_t cycle, bool tick) {
	if (!k->audio) {
		return;
	}
	struct IntvKcMark m;
	m.cycle = cycle;
	m.speed = k->s.tapeSpeed;
	m.at = tick || !k->marks ? (int64_t) k->s.tapePosition * TAPE_SPEED + k->s.tapeTravel : markAt(&k->mark[k->marks - 1], cycle);
	m.heard = tapeHeard(k);
	k->mark[k->marks < KC_MARKS ? k->marks++ : KC_MARKS - 1] = m;
}

// Each track's full scale in the sound: about the PSG's channels' together at their loudest
enum { TAPE_AUDIO_GAIN = 128 };

static __attribute__((noinline)) void tapeAudioMix(struct Intv* v) {
	struct IntvKc* const k = v->kc;
	int64_t const samples = (int64_t) k->tapeCells * KC_TAPE_AUDIO;
	const int8_t* const track[2] = { k->audio, k->audio + samples };
	unsigned n = 0;
	for (int i = 0; i < v->soundFrames; i++) {
		int32_t const cycle = i * INTV_SOUND_DIVIDER + INTV_SOUND_DIVIDER / 2;
		while (n + 1 < k->marks && k->mark[n + 1].cycle <= cycle) {
			n++;
		}
		const struct IntvKcMark* const m = &k->mark[n];
		if (!m->heard) {
			continue;
		}
		int64_t const at = markAt(m, cycle) * KC_TAPE_AUDIO;
		int64_t const sample = at / TAPE_SPEED;
		int32_t const part = (int32_t) (at % TAPE_SPEED);
		if (at < 0 || sample + 1 >= samples) {
			continue;
		}
		int32_t out = v->sound[i * 2];
		for (unsigned t = 0; t < 2; t++) {
			if (m->heard >> t & 1) {
				int32_t const a = track[t][sample], b = track[t][sample + 1];
				out += (a * TAPE_SPEED + (b - a) * part) * TAPE_AUDIO_GAIN / TAPE_SPEED;
			}
		}
		out = out > 32767 ? 32767 : out < -32768 ? -32768 : out;
		v->sound[i * 2] = v->sound[i * 2 + 1] = (int16_t) out;
	}
}

// A tick: the speed nearer the motor's, and the tape on (to the leader's end at most, where it stops).
// Playing, each cell leaving the heads recorded or erased (the other track, B: recording with the mode bit
// 0, or the erase head on) and read, and if any did, the drive interrupting the 6502 if it's let.
__attribute__((noinline)) static void tapeCell(struct IntvKc* k) {
	int32_t const drive = tapeDrive(k);
	int32_t speed = k->s.tapeSpeed;
	speed = speed < drive ? (drive - speed > TAPE_PULL ? speed + TAPE_PULL : drive)
		: (speed - drive > TAPE_PULL ? speed - TAPE_PULL : drive);
	k->s.tapeSpeed = speed;
	int32_t const travel = k->s.tapeTravel + speed;
	int32_t cells = travel / TAPE_SPEED;
	k->s.tapeTravel = travel % TAPE_SPEED;
	int32_t const end = (int32_t) k->tapeCells + TAPE_LEADER;
	int32_t at = k->s.tapePosition;
	if (at + cells < -TAPE_LEADER || at + cells > end) {
		cells = (at + cells < -TAPE_LEADER ? -TAPE_LEADER : end) - at;
		k->s.tapeSpeed = k->s.tapeTravel = 0;
	}
	if (k->s.motor != (MOTOR_ON | MOTOR_FORWARD) || cells <= 0) {
		k->s.tapePosition = at + cells;
	} else {
		uint8_t* const b = k->tape + trackBytes(k->tapeCells);
		bool const writing = (k->s.record && !k->s.mode) || k->s.erase;
		int8_t* const audioB = k->audio && k->s.record && k->s.mode ? k->audio + (size_t) k->tapeCells * KC_TAPE_AUDIO : NULL;
		unsigned const value = k->s.record && !k->s.mode ? TAPE_ZERO | k->s.writeData : TAPE_NONE;
		unsigned cell = TAPE_NONE;
		for (; cells; cells--, at++) {
			if (writing && at >= 0 && (uint32_t) at < k->tapeCells && cellAt(b, (uint32_t) at) != value) {
				cellSet(b, (uint32_t) at, value);
				k->tapeChanged = true;
			}
			if (audioB && at >= 0 && (uint32_t) at < k->tapeCells) {
				for (unsigned j = 0; j < KC_TAPE_AUDIO; j++) {
					if (audioB[(size_t) at * KC_TAPE_AUDIO + j]) {
						audioB[(size_t) at * KC_TAPE_AUDIO + j] = 0;
						k->tapeChanged = true;
					}
				}
			}
			k->s.tapePosition = at;
			cell = cellUnder(k);
		}
		k->s.tapePosition = at;
		k->s.tapeBit = cell == TAPE_ONE;
		k->s.tapeDropout = cell < TAPE_ZERO;
		if (k->s.tapeEnabled) {
			k->s.tapeWaiting = 1;
			kcIrq(k);
		}
	}
	tapeMark(k, k->s.tapeAt, true);
	if (tapeMoving(k)) {
		tapeNext(k);
	} else {
		k->s.tapeAt = INT32_MAX;
	}
}

// --- The 6502's I/O ---

// The IRQ line: the clock's interrupt, the tape's (enabled by $4041) and the external one (from the
// expansion ports, unless $4042 masks it; note 9)
static void kcIrq(struct IntvKc* k) {
	k->s.cpu.irq = (uint8_t) ((k->s.clockWaiting ? 1 : 0) | (k->s.tapeWaiting && k->s.tapeEnabled ? 2 : 0) |
		(k->external && !k->s.externalMasked ? 4 : 0));
}

static uint8_t ioRead(struct Intv* v, unsigned r) {
	struct IntvKc* const k = v->kc;
	if (r < 6) {
		return tapeRead(k, r);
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
		// The motor's on, winding and forward bits: on alone ejects the cassette
		k->s.motor = (uint8_t) ((k->s.motor & ~(4u >> (r - 0x20))) | (unsigned) bit << (2 - (r - 0x20)));
		if (k->s.motor == MOTOR_ON && tapeIn(k)) {
			k->tapeEjected = true;
		}
		tapeTime(k);
		tapeMark(k, k->s.cycle, false);
		break;
	case 0x23: k->s.record = bit; break;
	case 0x24:
		k->s.muteB = bit;
		tapeMark(k, k->s.cycle, false);
		break;
	case 0x25:
		k->s.muteA = bit;
		tapeMark(k, k->s.cycle, false);
		break;
	case 0x26: k->s.mode = bit; break;
	case 0x27: k->s.erase = bit; break;
	case 0x40: k->s.writeData = bit; break;
	case 0x41:
		k->s.tapeEnabled = bit;
		kcIrq(k);
		break;
	case 0x42:
		k->s.externalMasked = bit;
		kcIrq(k);
		break;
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

// The 6502 run to a cycle, the tape's ticks (while it moves) coming between its instructions
__attribute__((noinline)) void kcRun(struct Intv* v, int32_t until) {
	struct IntvKc* const k = v->kc;
	while (k->s.tapeAt < until) {
		while (k->s.cycle < k->s.tapeAt) {
			kcCpuStep(v, &k->s.cpu);
		}
		tapeCell(k);
	}
	while (k->s.cycle < until) {
		kcCpuStep(v, &k->s.cpu);
	}
}

// The STIC's SR1 at VBLANK sets the clock's interrupt, held until the 6502 clears it. The frame's tape
// marks start from the last tick before it.
__attribute__((noinline)) void kcVblank(struct Intv* v) {
	struct IntvKc* const k = v->kc;
	k->s.clockWaiting = 1;
	kcIrq(k);
	k->marks = 0;
	tapeMark(k, k->s.tapeAt != INT32_MAX ? k->s.tapeAt - 298 : k->s.cycle, true);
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
	// The tape's audio tracks only add to the sound, so muted they're just not mixed
	if (v->kc->audio && v->kc->marks && !(v->muted & INTV_MUTE_TAPE)) {
		tapeAudioMix(v);
	}
	v->kc->s.cycle -= frame;
	if (v->kc->s.tapeAt != INT32_MAX) {
		v->kc->s.tapeAt -= frame;
	}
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
	// The tape stays where it is, the motor off (one still moving runs down)
	k->s.tapeAt = INT32_MAX;
	tapeTime(k);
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
	k->s.record &= 1;
	k->s.mode &= 1;
	k->s.erase &= 1;
	k->s.writeData &= 1;
	k->s.tapeBit &= 1;
	k->s.tapeDropout &= 1;
	k->s.tapePhase %= 12000u;
	// The tape, moving, ticking within a tick of the frame's start, on the cassette and no faster than it
	// winds
	if (k->s.tapePosition < -TAPE_LEADER || k->s.tapePosition > (int32_t) k->tapeCells + TAPE_LEADER) {
		k->s.tapePosition = -TAPE_LEADER;
	}
	if (k->s.tapeSpeed < -TAPE_WIND * TAPE_SPEED || k->s.tapeSpeed > TAPE_WIND * TAPE_SPEED) {
		k->s.tapeSpeed = 0;
	}
	k->s.tapeTravel %= TAPE_SPEED;
	if (!tapeMoving(k)) {
		k->s.tapeAt = INT32_MAX;
	} else if (k->s.tapeAt < k->s.cycle - 300 || k->s.tapeAt > k->s.cycle + 300) {
		k->s.tapeAt = INT32_MAX;
		tapeTime(k);
	}
}

// --- The cassette ---

static void put32(uint8_t* p, uint32_t value) {
	for (unsigned i = 0; i < 4; i++) {
		p[i] = (uint8_t) (value >> i * 8);
	}
}

static uint32_t get32(const uint8_t* p) {
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

// A blank data cassette, as the 6502's ROM reads one. Its read-only track (A) holds TAPE_RECORDS records,
// numbered from 0 as the ROM counts the gaps from the leader, each laid down as the ROM's own writing lays
// one: zeros, the sync (bytes 7E, BD, DB and E7, each after 24 zeros), then its chunks, each 15 rows of
// the marker 11101 and a bit of each of 32 words (a word's 15 bits a column: 5 check bits then its 10, the
// highest first). A record's first chunk is its header: its number, its length in chunks, three blocks of
// 9 bytes (flags, 2 bytes the ROM counts in, an address, a length in chunks and the next block's address)
// and the byte making the low bytes add to 0; its other chunks hold zeros. The other track (B) is blank,
// for BASIC to record on. Note 10 has where each figure comes from.
enum { TAPE_RECORDS = 16, TAPE_CHUNKS = 90, TAPE_BASIC_HEADER = 2, TAPE_ZEROS = 512, TAPE_GAP = TAPE_RATE };

// A word's column, as the ROM's encoder ($DB19) gives it: the check bits ($DB41 and $DB61's syndromes of
// its low 5 and high 5 bits) over the word
static uint16_t tapeColumn(unsigned word) {
	static const uint8_t low[32] = { 0x00, 0x0D, 0x1A, 0x17, 0x15, 0x18, 0x0F, 0x02, 0x0B, 0x06, 0x11, 0x1C, 0x1E, 0x13, 0x04,
		0x09, 0x16, 0x1B, 0x0C, 0x01, 0x03, 0x0E, 0x19, 0x14, 0x1D, 0x10, 0x07, 0x0A, 0x08, 0x05, 0x12, 0x1F };
	static const uint8_t high[32] = { 0x00, 0x13, 0x07, 0x14, 0x0E, 0x1D, 0x09, 0x1A, 0x1C, 0x0F, 0x1B, 0x08, 0x12, 0x01, 0x15,
		0x06, 0x19, 0x0A, 0x1E, 0x0D, 0x17, 0x04, 0x10, 0x03, 0x05, 0x16, 0x02, 0x11, 0x0B, 0x18, 0x0C, 0x1F };
	word &= 0x3FF;
	return (uint16_t) ((low[word & 31] ^ high[word >> 5]) << 10 | word);
}

struct TapeWriter {
	uint8_t* track;
	uint32_t at;
};

static void tapeBits(struct TapeWriter* w, uint32_t bits, unsigned count) {
	while (count--) {
		if (w->track) {
			cellSet(w->track, w->at, count < 32 && bits >> count & 1 ? TAPE_ONE : TAPE_ZERO);
		}
		w->at++;
	}
}

// The blank cassette's read-only track (or with track NULL, just how long it is)
static uint32_t blankTrack(uint8_t* track) {
	struct TapeWriter w = { track, TAPE_GAP };
	for (unsigned record = 0; record < TAPE_RECORDS; record++) {
		tapeBits(&w, 0, TAPE_ZEROS);
		static const uint8_t sync[4] = { 0x7E, 0xBD, 0xDB, 0xE7 };
		for (unsigned i = 0; i < 4; i++) {
			tapeBits(&w, sync[i], 32);
		}
		for (unsigned chunk = 0; chunk < TAPE_CHUNKS; chunk++) {
			uint16_t words[32] = { 0 };
			if (!chunk) {
				words[0] = (uint16_t) (record & 0xFF);
				words[1] = (uint16_t) (record >> 8);
				words[2] = TAPE_CHUNKS & 0xFF;
				words[3] = TAPE_CHUNKS >> 8;
				// Its blocks: the first is what BASIC's saving runs, the second its loading: both the
				// chunks of BASIC's header at $0500, then on to the block BASIC keeps at its start
				static const uint8_t block[9] = { 0, 0, 0, 0x00, 0x05, TAPE_BASIC_HEADER, 0, 0x00, 0x05 };
				for (unsigned i = 0; i < 9; i++) {
					words[4 + i] = words[13 + i] = block[i];
				}
				unsigned sum = 0;
				for (unsigned i = 0; i < 31; i++) {
					sum += words[i];
				}
				words[31] = (uint16_t) (-sum & 0xFF);
			}
			uint16_t columns[32];
			for (unsigned i = 0; i < 32; i++) {
				columns[i] = tapeColumn(words[i]);
			}
			for (unsigned row = 0; row < 15; row++) {
				uint32_t bits = 0;
				for (unsigned i = 0; i < 32; i++) {
					bits = bits << 1 | (columns[i] >> (14 - row) & 1);
				}
				tapeBits(&w, 0x1D, 5);
				tapeBits(&w, bits, 32);
			}
		}
		w.at += TAPE_GAP;
	}
	return w.at;
}

static void tapeFree(struct IntvKc* k) {
	free(k->tape);
	k->tape = NULL;
	free(k->audio);
	k->audio = NULL;
	k->marks = 0;
	k->tapeCells = 0;
	k->tapeChanged = k->tapeEjected = false;
}

static uint16_t get16(const uint8_t* p) {
	return (uint16_t) (p[0] | p[1] << 8);
}

// A WAV file as a cassette's audio tracks: RIFF WAVE, its fmt chunk PCM (or the extensible form of it),
// 8 or 16 bits, its first channel track A and its second (if it has one) track B, from the tape's start,
// at KC_TAPE_AUDIO samples a cell (each the average of the file's samples over its time, or between the
// two either side where the file has fewer); its data tracks blank. False if it isn't one.
static bool wavTape(const uint8_t* wav, size_t size, uint8_t** tape, int8_t** audio, uint32_t* cells) {
	if (size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) {
		return false;
	}
	unsigned channels = 0, bits = 0;
	uint32_t rate = 0;
	const uint8_t* data = NULL;
	size_t dataSize = 0;
	for (size_t at = 12; at + 8 <= size;) {
		size_t const length = get32(wav + at + 4);
		const uint8_t* const body = wav + at + 8;
		size_t const room = size - at - 8;
		if (!memcmp(wav + at, "fmt ", 4) && length >= 16 && length <= room) {
			unsigned const format = get16(body);
			channels = get16(body + 2);
			rate = get32(body + 4);
			bits = get16(body + 14);
			if (format == 0xFFFE && length >= 26) {
				// The extensible form: its sub-format's first two bytes say PCM
				if (get16(body + 24) != 1) {
					return false;
				}
			} else if (format != 1) {
				return false;
			}
		} else if (!memcmp(wav + at, "data", 4)) {
			data = body;
			dataSize = length < room ? length : room;
			break;
		}
		if (length > room) {
			return false;
		}
		at += 8 + length + (length & 1);
	}
	unsigned const bytes = bits / 8;
	if (!data || !channels || !rate || rate > 1000000 || (bits != 8 && bits != 16)) {
		return false;
	}
	size_t const frames = dataSize / (bytes * channels);
	uint64_t const wanted = ((uint64_t) frames * TAPE_RATE + rate - 1) / rate;
	if (!frames || wanted > TAPE_MOST) {
		return false;
	}
	*cells = (uint32_t) wanted;
	size_t const samples = (size_t) *cells * KC_TAPE_AUDIO;
	*tape = calloc(2, trackBytes(*cells));
	*audio = calloc(2, samples);
	if (!*tape || !*audio) {
		free(*tape);
		free(*audio);
		return false;
	}
	uint32_t const out = TAPE_RATE * KC_TAPE_AUDIO;
	for (unsigned t = 0; t < 2 && t < channels; t++) {
		int8_t* const track = *audio + t * samples;
		for (size_t j = 0; j < samples; j++) {
			// The file's frames this sample covers, in its 1/out-second steps
			uint64_t const from = (uint64_t) j * rate, to = from + rate;
			size_t first = (size_t) (from / out), last = (size_t) ((to + out - 1) / out);
			if (last > frames) {
				last = frames;
			}
			if (first >= frames) {
				break;
			}
			int32_t sum = 0;
			unsigned count = 0;
			if (rate < out) {
				// Fewer in the file: between the two either side
				size_t const next = first + 1 < frames ? first + 1 : first;
				uint32_t const part = (uint32_t) (from % out);
				const uint8_t* const p = data + (first * channels + t) * bytes, * const q = data + (next * channels + t) * bytes;
				int32_t const a = bytes == 1 ? (p[0] - 128) * 256 : (int16_t) get16(p);
				int32_t const b = bytes == 1 ? (q[0] - 128) * 256 : (int16_t) get16(q);
				sum = (int32_t) (a + (int64_t) (b - a) * part / out);
				count = 1;
			} else {
				for (size_t i = first; i < last; i++) {
					const uint8_t* const p = data + (i * channels + t) * bytes;
					sum += bytes == 1 ? (p[0] - 128) * 256 : (int16_t) get16(p);
					count++;
				}
			}
			track[j] = (int8_t) ((sum / (int32_t) (count ? count : 1)) >> 8);
		}
	}
	return true;
}

bool intvKcTapeInsert(struct Intv* v, const uint8_t* file, size_t size) {
	struct IntvKc* const k = v->kc;
	if (!k) {
		return false;
	}
	uint32_t cells = 0;
	uint8_t* tape = NULL;
	int8_t* audio = NULL;
	if (file && size >= 12 && !memcmp(file, "RIFF", 4)) {
		if (!wavTape(file, size, &tape, &audio, &cells)) {
			return false;
		}
	} else {
		bool hasAudio = false;
		size_t head = TAPE_HEAD;
		if (file) {
			uint32_t const version = size >= TAPE_HEAD ? get32(file + 8) : 0;
			cells = size >= TAPE_HEAD ? get32(file + 16) : 0;
			if (version == TAPE_VERSION_AUDIO && size >= TAPE_HEAD_AUDIO) {
				uint32_t const perCell = get32(file + 20);
				if (perCell && perCell != KC_TAPE_AUDIO) {
					return false;
				}
				hasAudio = perCell != 0;
				head = TAPE_HEAD_AUDIO;
			} else if (version != TAPE_VERSION) {
				return false;
			}
			if (memcmp(file, "ARQKCTAP", 8) || get32(file + 12) != TAPE_RATE || !cells || cells > TAPE_MOST ||
				size != head + 2 * trackBytes(cells) + (hasAudio ? 2 * (size_t) cells * KC_TAPE_AUDIO : 0)) {
				return false;
			}
		} else {
			cells = blankTrack(NULL);
		}
		tape = calloc(2, trackBytes(cells));
		audio = hasAudio ? malloc(2 * (size_t) cells * KC_TAPE_AUDIO) : NULL;
		if (!tape || (hasAudio && !audio)) {
			free(tape);
			free(audio);
			return false;
		}
		if (file) {
			memcpy(tape, file + head, 2 * trackBytes(cells));
			if (audio) {
				memcpy(audio, file + head + 2 * trackBytes(cells), 2 * (size_t) cells * KC_TAPE_AUDIO);
			}
		} else {
			blankTrack(tape);
		}
	}
	tapeFree(k);
	k->tape = tape;
	k->audio = audio;
	k->tapeCells = cells;
	k->s.tapePosition = -TAPE_LEADER;
	k->s.tapeSpeed = k->s.tapeTravel = 0;
	k->s.tapeBit = 0;
	k->s.tapeDropout = 1;
	tapeTime(k);
	return true;
}

void intvKcTapeEject(struct Intv* v) {
	if (v->kc) {
		tapeFree(v->kc);
		tapeTime(v->kc);
	}
}

uint8_t* intvKcTapeFile(const struct Intv* v, size_t* size) {
	const struct IntvKc* const k = v->kc;
	if (!k || !k->tape) {
		return NULL;
	}
	// Version 1 without audio tracks (as before there were any), 2 with them
	size_t const bytes = 2 * trackBytes(k->tapeCells);
	size_t const head = k->audio ? TAPE_HEAD_AUDIO : TAPE_HEAD;
	size_t const audioBytes = k->audio ? 2 * (size_t) k->tapeCells * KC_TAPE_AUDIO : 0;
	uint8_t* const file = malloc(head + bytes + audioBytes);
	if (file) {
		memcpy(file, "ARQKCTAP", 8);
		put32(file + 8, k->audio ? TAPE_VERSION_AUDIO : TAPE_VERSION);
		put32(file + 12, TAPE_RATE);
		put32(file + 16, k->tapeCells);
		if (k->audio) {
			put32(file + 20, KC_TAPE_AUDIO);
			memcpy(file + head + bytes, k->audio, audioBytes);
		}
		memcpy(file + head, k->tape, bytes);
		*size = head + bytes + audioBytes;
	}
	return file;
}

bool* intvKcTapeChanged(struct Intv* v) {
	static bool none;
	return v->kc ? &v->kc->tapeChanged : &none;
}

bool intvKcTapeMoving(const struct Intv* v) {
	return v->kc && tapeMoving(v->kc);
}

bool intvKcTapeEjected(const struct Intv* v) {
	return v->kc && v->kc->tape && v->kc->tapeEjected;
}

// --- Loading ---

bool intvKcCartridge(const uint8_t* data, size_t size) {
	static const uint8_t vectors[6] = { 0x00, 0xC0, 0x00, 0xC0, 0x09, 0xC0 };
	return data && size >= 6 && size <= INTV_KC_CART_SIZE && !memcmp(data + size - 6, vectors, 6);
}

bool intvLoadKc(struct Intv* v, const uint8_t* roms, const uint8_t* cart, size_t cartSize) {
	intvKcTapeEject(v);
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
	// The STIC's and GRAM's aliases stay as the console has them (note 15): the CP1610's writes to its
	// RAM at $8000-$803F and $B800-$BFFF reach them too while they're open
	v->gramAliases = v->sticAliases;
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
	// The shared RAM's 10 bits and the text's 2K as they come up, if RAM's chosen to be undefined
	if (v->randomRam) {
		for (unsigned i = 0; i < 0x4000; i++) {
			ramSet(v, i, (uint16_t) (ramFillHash(RAMFILL_EXPANSION, i) & 0x3FF));
		}
		ramFillBytes(k->s.text, sizeof(k->s.text), 0xFF, RAMFILL_VIDEO);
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
//    The tape's interrupt, enabled by $4041, works the same way with $4080. The external one comes
//    from the expansion ports: MAME names $4042 "NOT External Interrupt Enable" for the cartridge
//    bus's interrupts, and the owner's book gives the Keyboard Component two parallel I/O expansion
//    ports for memory and peripherals (a printer, a modem and a voice synthesizer were planned). The
//    ROM's IRQ handler ($C009) takes an interrupt that's neither the tape's ($4007) nor the clock's
//    ($4006) as that one: it masks it ($4042 = 1), counts it ($03D5) and runs the routine at $0400 in
//    the shared RAM (a JMP to its own return at $C071 until a peripheral's program puts its own
//    there), which unmasks it as it returns. So it's the expansion ports' line, masked by $4042, on
//    the IRQ with the other two; no peripheral that raises it is modelled (BASIC's cartridge is ROM
//    alone), so it never comes.
// 10. The tape drive. Nothing of Mattel's on it is on hand but the owner's book, and none of its tapes
//     has been published, so it's built as the 6502's ROM drives and reads it.
//     - The controls are $4020-$4027 as the ROM's table of motor bytes uses them ($D2F4): on, winding,
//       forward (MAME's names for these two are the other way round), record, the audio tracks' mutes,
//       the mode (1 reads track A; 0 reads track B, and records on it) and erase; $4040 the bit to record,
//       $4041 the interrupt's enable, $4080 its acknowledge. The signals at $4000-$4005: the bit read, the
//       watermark (read only by the copy protection a header can ask for, $D93E; it reads 1, and the
//       blank cassette doesn't ask), the leader (which collectors say is seen by infrared through the
//       clear leader), no cassette, a signal on the track picked (0 in a gap) and none in the last cell.
//       On alone (the ROM's byte for its eject command) ejects the cassette.
//     - The format is the ROM's reader's and writer's ($CDF8-$D00E): an interrupt for each bit cell,
//       playing or recording. A record is zeros, the sync and chunks of 15 rows; each row is the marker
//       11101 and 32 bits, a bit of each of 32 columns; a column is a 10-bit word and 5 check bits ($DB19
//       makes them, from the tables at $DB41 and $DB61). The ROM numbers records by counting the gaps
//       from the leader ($D00F), reads a record's header from track A ($D8EB checks it) and runs its
//       blocks ($D496). Frank Palazzolo's kctools (github.com/palazzol/kctools), from the collectors'
//       recordings, have the same sync, rows and code.
//     - The rate: 3000 cells a second, the drive's speed as collectors measured it (a 3 kHz tone played
//       at 2.992 kHz; AtariAge, "Intellivision Keyboard Component Pics", 2018), who also tell of records
//       of about 17 seconds with 1-second gaps on the 30-minute tape, which the blank cassette has.
//     - Chosen, the drive's speeds not being known: the leader's 2 seconds, winding at 20 times play
//       speed, and the tape getting to speed or stopping by 1/20 of play speed a tick (winding speed in
//       0.13 second). The ROM seeks a record by winding until it's in the gap before it, then turning
//       back (15 frames back and 5 on, or 8 on when it came back), and plays to read the header there; a
//       tape that changed speed at once would overshoot into the record and the ROM would go round
//       again. With these, it lands in the gap, going either way. The 6502 is interrupted for each cell
//       while it plays with $4041 set, as MAME has it; a gap is seen the moment it's under the heads;
//       erasing leaves track B blank.
//     - The blank cassette: 16 records (the owner's book's 32K, at BASIC's 2K a record) of 90 chunks.
//       Each header's first block is what BASIC's saving runs ($04E4) and its second what its loading
//       runs ($04ED, BASIC's own cartridge shows both): 2 chunks to or from $0500, BASIC's 37-byte
//       header, then on to the block that header holds (BASIC's program or variables, up to 64 chunks).
//       The ROM leaves a record's length less an eighth less 13 chunks for recording on track B ($D566);
//       90 leaves BASIC's 66. Its other blocks, its flags and the watermark's bits are 0.
//     - The TAPE command with it: the monitor loads record 1's first block and starts what that put in
//       memory, which on a data cassette isn't a program, so the console stops answering until it's
//       reset. What Mattel's own data cassettes held for TAPE isn't known.
//     - The file (.kct): "ARQKCTAP", then 32-bit little-endian numbers: the version (1, or 2 with audio
//       tracks), the cells a second (3000), the cells on a track and, in version 2, the audio tracks'
//       samples a cell (4, or 0 for none); then track A's cells and track B's, four to a byte from the
//       low bits, 0 no signal, 2 a 0 bit, 3 a 1 bit; then in version 2 with audio, audio track A's
//       samples and audio track B's, signed 8-bit, 4 a cell (12,000 a second at play speed). A tape
//       without audio tracks is written as version 1, as before there were any. A WAV file goes in as
//       a cassette with its audio tracks alone (note 14).
// 11. The printer port at $B7F8-$B7FF: bit 5 written to $B7FE has bit 7 of reading it say the printer
//     is ready; a byte to $B7FF prints it, and the printer is busy until the status is next read (as
//     MAME has it). It never runs out of paper. What's printed goes where the ECS's printing goes.
// 12. Always NTSC: the ROM programs the CRT controller for 262 lines, and only NTSC units were made.
// 13. The ECS, the JLP board and a cartridge's own memory at $7000-$BFFF can't be used with it (they
//     would answer where it does); the Intellicart's pages there are left out.
// 14. The audio tracks. The owner's book has the drive record and play two digital and two audio
//     tracks, and its programs record the player's voice from the microphone to play it back; MAME
//     names $4024 and $4025 the mutes of audio tracks B and A and the mode bit (1) "Record Channel B
//     Audio". None of Mattel's tapes has been published, so how loud they were against the console's
//     sound and what the drive did with them while winding isn't known; chosen: a track's full scale
//     is about the PSG's three channels at their loudest, heard while the tape plays (and as it gets
//     to speed or stops, at the pitch it moves at) and not while it winds. They're kept at 12,000
//     samples a second of tape (4 a cell), enough for a cassette's narrow tracks. A WAV file (8 or 16
//     bits, any rate) goes in as a cassette whose audio tracks are its first and second channels
//     (one channel: track A), from the start of the tape, with its data tracks blank; recorded on, it's
//     kept as a .kct beside it. The microphone isn't here: recording track B's audio records silence.
// 15. The STIC's and GRAM's aliases ($4000, $8000 and $C000 for the STIC; $7800, $B800 and $F800 for
//     GRAM; note 2 of intv.c) are kept with it: jzIntv's notes have them made by the console's own
//     system RAM forwarding those addresses to the STIC, so the Keyboard Component, in the cartridge
//     slot, can't take them away. Its RAM at $8000-$803F and $B800-$BFFF then also writes the STIC's
//     registers and GRAM while they're open, which jzIntv's notes warn cartridges of. MAME has no
//     aliases on any console.
