/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Home Computer Module (Philips C7420), for the Videopac+: its Z80 on Arqulators' Z80, from its own
// 3.547 MHz crystal, run lazily: up to the 8048's time whenever the 8048 reaches its latch, T0 or P1, and
// to each frame's end. No Philips document for it has been found. The module is known from MAME's
// homecomp.cpp (BSD-3-Clause, hap), its cassette from TU Wien's measurements of the tapes it makes
// (Guttenbrunner and others, "Digital Archaeology", iPRES 2009) and from its BASIC's own routines.
//
// The Z80 reads its ROM at $0000-$3FFF and its RAM at $8000-$BFFF. An IN with A7 low reads the 8048's
// latch; with A6 low, the status: bit 0 high once the 8048 has read the module's latch, bit 7 the
// recorder's signal and bit 6 its polarity (ORed where both are read). An OUT with A7 low writes the
// module's latch; with A6 low, the cassette port: bit 7 runs the recorder's motor, bit 0 sends a tone
// (and runs the motor too), bit 1 the tone's polarity. The 8048 reads the module's latch at $A0-$BF and
// $E0-$FF with P11 low, sees it full on T0, and writes its own at $80-$FF with P14 (and P16) low; P10 low
// is the Z80's INT, P10 and P11 low its RESET.
//
// The tape: the BASIC writes a 1 as four cycles of a tone (bit 1 turned over twice a cycle) and a 0 as
// four cycles' silence, 1200 bits a second; it reads whether there's a tone (bit 7), timing the bits from
// the 0s' gaps. So the recorder here records the port's level, and gives bit 7 while the tape has held a
// tone within the last 150 us (half a cycle and more), as the envelope detector this needs would.
#include "o2.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The module's crystal, and its clocks times 5 a second (to count against the dot clock times 5)
enum { CRYSTAL = 3547000 };
#define CRYSTAL5 17735000

// A tape: as long as 20 minutes at its rate; a blank one's rate; the level a tone is past (of 127); a
// recorded tone's level
enum { TAPE_MINUTES = 20, BLANK_RATE = 44100, TONE = 64, RECORDED = 100 };

// The machine whose module runs, for the bus below, and the clocks its instruction has taken so far
static struct O2* computer;
static int32_t computerClocks;

// --- The tape ---

static inline bool motorOn(uint8_t cassette) {
	return (cassette & 0x81) != 0;
}

// Where the tape is at the module's clock now, in its clocks since it went in
static uint64_t tapeClock(const struct O2Computer* c, uint64_t now) {
	return c->tapeAt + (motorOn(c->cassette) && now > c->tapeSince ? now - c->tapeSince : 0);
}

// The sample there (past the longest tape for one too far)
static uint64_t tapeSample(const struct O2Tape* t, uint64_t clock) {
	uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * t->rate;
	uint64_t const seconds = clock / CRYSTAL;
	if (seconds >= TAPE_MINUTES * 60) {
		return most;
	}
	return seconds * t->rate + (clock % CRYSTAL) * t->rate / CRYSTAL;
}

// What the status port reads of the tape at the module's clock now: bit 7 if it's held a tone within the
// last 150 us, bit 6 if it's above the tone's level just now
static uint8_t tapeBits(const struct O2* o, uint64_t now) {
	const struct O2Tape* const t = &o->tape;
	if (!t->samples || !motorOn(o->computer.cassette)) {
		return 0;
	}
	uint64_t const at = tapeSample(t, tapeClock(&o->computer, now));
	if (at >= t->length) {
		return 0;
	}
	uint8_t bits = t->samples[at] > TONE ? 0x40 : 0;
	uint64_t const hold = t->rate * 3 / 20000 + 1;
	for (uint64_t i = 0; i < hold && i <= at; i++) {
		int const x = t->samples[at - i];
		if (x > TONE || x < -TONE) {
			bits |= 0x80;
			break;
		}
	}
	return bits;
}

// The recording up to the module's clock now, at the level the port has sent since it was last
// written: the tape grows as it's recorded past its end (up to the longest one)
static void record(struct O2* o, uint64_t now) {
	struct O2Computer* const c = &o->computer;
	struct O2Tape* const t = &o->tape;
	if (!c->recording || !t->rate) {
		return;
	}
	uint64_t const end = tapeSample(t, tapeClock(c, now));
	if (end <= c->recordedTo) {
		return;
	}
	if (end > t->capacity) {
		uint64_t room = t->capacity ? t->capacity : t->rate;
		while (room < end) {
			room *= 2;
		}
		uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * t->rate;
		room = room < most ? room : most;
		int8_t* const grown = realloc(t->samples, room);
		if (!grown) {
			return;
		}
		memset(grown + t->capacity, 0, room - t->capacity);
		t->samples = grown;
		t->capacity = (uint32_t) room;
	}
	uint32_t const to = (uint32_t) (end < t->capacity ? end : t->capacity);
	int8_t const level = (c->cassette & 1) ? ((c->cassette & 2) ? RECORDED : -RECORDED) : 0;
	if (to > c->recordedTo) {
		memset(t->samples + c->recordedTo, (uint8_t) level, to - c->recordedTo);
		t->length = to > t->length ? to : t->length;
		t->changed = true;
	}
	c->recordedTo = to;
}

// A write to the cassette port: the recording to now at the level before; the motor started or stopped
// (a recording ends with it); a recording starts at the first tone sent while the motor runs
static void cassetteWrite(struct O2* o, uint8_t value, uint64_t now) {
	struct O2Computer* const c = &o->computer;
	record(o, now);
	bool const on = motorOn(value);
	if (on != motorOn(c->cassette)) {
		c->tapeAt = tapeClock(c, now);
		c->tapeSince = now;
	}
	if (!on) {
		c->recording = false;
	} else if ((value & 1) && !c->recording && o->tape.rate) {
		c->recording = true;
		uint64_t const at = tapeSample(&o->tape, tapeClock(c, now));
		c->recordedTo = (uint32_t) (at < UINT32_MAX ? at : UINT32_MAX);
	}
	c->cassette = value;
}

static inline uint16_t le16(const uint8_t* p) {
	return (uint16_t) (p[0] | p[1] << 8);
}

static inline uint32_t le32(const uint8_t* p) {
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

bool o2TapeInsert(struct O2* o, const uint8_t* wav, size_t size) {
	struct O2Tape tape = { NULL, 0, 0, BLANK_RATE, false };
	if (wav) {
		// RIFF WAVE: its fmt chunk (PCM, or the extensible form of it; 8 or 16 bits) and its data
		if (size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) {
			return false;
		}
		unsigned format = 0, channels = 0, bits = 0;
		uint32_t rate = 0;
		const uint8_t* data = NULL;
		size_t dataSize = 0;
		for (size_t at = 12; at + 8 <= size;) {
			uint32_t const length = le32(wav + at + 4);
			size_t const room = size - at - 8 < length ? size - at - 8 : length;
			if (!memcmp(wav + at, "fmt ", 4) && room >= 16) {
				format = le16(wav + at + 8);
				channels = le16(wav + at + 10);
				rate = le32(wav + at + 12);
				bits = le16(wav + at + 22);
				if (format == 0xFFFE && room >= 26) {
					format = le16(wav + at + 32);
				}
			} else if (!memcmp(wav + at, "data", 4)) {
				data = wav + at + 8;
				dataSize = room;
			}
			at += 8 + (size_t) room + (room & 1);
			if (room < length) {
				break;
			}
		}
		if (format != 1 || !channels || (bits != 8 && bits != 16) || rate < 8000 || rate > 192000 || !data) {
			return false;
		}
		size_t const frames = dataSize / (channels * (bits / 8));
		uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * rate;
		tape.length = (uint32_t) (frames < most ? frames : most);
		tape.capacity = tape.length;
		tape.rate = rate;
		tape.samples = malloc(tape.length ? tape.length : 1);
		if (!tape.samples) {
			return false;
		}
		// The first channel, centred on its mean and scaled so that its furthest reach is 127 (a
		// nearly silent tape as it is)
		int64_t sum = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const p = data + (size_t) i * channels * (bits / 8);
			sum += bits == 8 ? (p[0] - 128) * 256 : (int16_t) le16(p);
		}
		int32_t const mean = tape.length ? (int32_t) (sum / tape.length) : 0;
		int32_t reach = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const p = data + (size_t) i * channels * (bits / 8);
			int32_t const x = (bits == 8 ? (p[0] - 128) * 256 : (int16_t) le16(p)) - mean;
			reach = x > reach ? x : -x > reach ? -x : reach;
		}
		reach = reach < 1024 ? 32768 : reach;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const p = data + (size_t) i * channels * (bits / 8);
			int32_t const x = ((bits == 8 ? (p[0] - 128) * 256 : (int16_t) le16(p)) - mean) * 127 / reach;
			tape.samples[i] = (int8_t) (x > 127 ? 127 : x < -127 ? -127 : x);
		}
	}
	o2TapeEject(o);
	o->tape = tape;
	// Rewound, and recording no longer
	struct O2Computer* const c = &o->computer;
	c->tapeAt = 0;
	c->tapeSince = c->clock;
	c->recording = false;
	c->recordedTo = 0;
	return true;
}

void o2TapeEject(struct O2* o) {
	free(o->tape.samples);
	memset(&o->tape, 0, sizeof(o->tape));
	o->computer.recording = false;
}

uint8_t* o2TapeWav(const struct O2* o, size_t* size) {
	const struct O2Tape* const t = &o->tape;
	*size = 44 + (size_t) t->length + (t->length & 1);
	uint8_t* const wav = malloc(*size);
	if (!wav) {
		return NULL;
	}
	// 8-bit mono PCM at the tape's rate: the RIFF header, the fmt chunk (PCM, 1 channel, the rate, the
	// bytes a second, 1 byte a frame of 8 bits), the data chunk
	uint32_t const rate = t->rate ? t->rate : BLANK_RATE;
	struct {
		size_t at;
		uint32_t value;
	} const fields[] = {
		{ 4, (uint32_t) (*size - 8) }, { 16, 16 }, { 20, 1 | 1 << 16 }, { 24, rate }, { 28, rate }, { 32, 1 | 8 << 16 },
		{ 40, t->length },
	};
	memcpy(wav, "RIFF", 4);
	memcpy(wav + 8, "WAVEfmt ", 8);
	memcpy(wav + 36, "data", 4);
	for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
		for (int b = 0; b < 4; b++) {
			wav[fields[i].at + (size_t) b] = (uint8_t) (fields[i].value >> (b * 8));
		}
	}
	for (uint32_t i = 0; i < t->length; i++) {
		wav[44 + i] = (uint8_t) (t->samples[i] + 128);
	}
	if (t->length & 1) {
		wav[44 + t->length] = 0x80;
	}
	return wav;
}

// --- The Z80's side ---

static inline uint8_t computerRead(uint16_t a) {
	if (a < 0x4000) {
		return computer->computerRom[a];
	}
	return (a & 0xC000) == 0x8000 ? computer->computer.ram[a & 0x3FFF] : 0xFF;
}

static inline void computerWrite(uint16_t a, uint8_t value) {
	if ((a & 0xC000) == 0x8000) {
		computer->computer.ram[a & 0x3FFF] = value;
	}
}

static uint8_t computerIn(uint16_t a) {
	struct O2Computer* const c = &computer->computer;
	uint8_t value = 0;
	if (!(a & 0x80)) {
		value |= c->fromConsole;
	}
	if (!(a & 0x40)) {
		value |= (uint8_t) !c->toConsoleFull | tapeBits(computer, c->clock + (uint64_t) computerClocks);
	}
	return value;
}

static void computerOut(uint16_t a, uint8_t value) {
	struct O2Computer* const c = &computer->computer;
	if (!(a & 0x80)) {
		c->toConsole = value;
		c->toConsoleFull = true;
	}
	if (!(a & 0x40)) {
		cassetteWrite(computer, value, c->clock + (uint64_t) computerClocks);
	}
}

#define z80 (computer->computer.cpu)
#define Z80_STEP(n) (computerClocks += (int32_t) (n))
#define Z80_READ(address) computerRead((uint16_t) (address))
#define Z80_FETCH(address) computerRead((uint16_t) (address))
#define Z80_WRITE(address, data) computerWrite((uint16_t) (address), (uint8_t) (data))
#define Z80_IN(address) computerIn((uint16_t) ((address) & 0xFF))
#define Z80_OUT(address, data) computerOut((uint16_t) ((address) & 0xFF), (uint8_t) (data))
#include "z80.inc"

// --- The 8048's side ---

bool o2IsComputer(const uint8_t* cart, size_t size) {
	return size == 0x800 && crc32(0, cart, 0x800) == 0x8E824B98;
}

bool o2PlugComputer(struct O2* o, const uint8_t* rom) {
	free(o->computerRom);
	o->computerRom = malloc(0x4000);
	if (!o->computerRom) {
		return false;
	}
	memcpy(o->computerRom, rom, 0x4000);
	return true;
}

void o2ComputerRun(struct O2* o, int32_t dot) {
	struct O2Computer* const c = &o->computer;
	if (!o->computerRom || dot <= c->dot) {
		return;
	}
	// Its clock times 5 a dot, against the dot clock times 5 a clock of its own
	int64_t const threshold = o2DotClock5(o);
	c->credit += (int64_t) (dot - c->dot) * CRYSTAL5;
	c->dot = dot;
	if (c->held) {
		// Held reset, its clock runs on (and the tape with it)
		c->clock += (uint64_t) (c->credit / threshold);
		c->credit %= threshold;
		return;
	}
	computer = o;
	while (c->credit >= threshold) {
		computerClocks = 0;
		if (!c->irq || !z80Irq(0xFF)) {
			z80Instruction();
		}
		c->clock += (uint64_t) computerClocks;
		c->credit -= (int64_t) computerClocks * threshold;
	}
}

int o2ComputerT0(struct O2* o) {
	o2ComputerRun(o, o->m.dot);
	return o->computer.toConsoleFull;
}

uint8_t o2ComputerRead(struct O2* o) {
	o2ComputerRun(o, o->m.dot);
	o->computer.toConsoleFull = false;
	return o->computer.toConsole;
}

void o2ComputerWrite(struct O2* o, uint8_t value) {
	o2ComputerRun(o, o->m.dot);
	o->computer.fromConsole = value;
}

void o2ComputerPort(struct O2* o, uint8_t p1) {
	if (!o->computerRom) {
		return;
	}
	struct O2Computer* const c = &o->computer;
	o2ComputerRun(o, o->m.dot);
	c->irq = !(p1 & 0x01);
	bool const held = !(p1 & 0x03);
	if (held && !c->held) {
		computer = o;
		z80Reset();
	}
	c->held = held;
}

// Power on: the Z80 (an NMOS one), its RAM and latches cleared, the recorder stopped with its tape
// rewound
void o2ComputerPower(struct O2* o) {
	if (!o->computerRom) {
		return;
	}
	memset(&o->computer, 0, sizeof(o->computer));
	computer = o;
	z80Power(MOSFET_NMOS);
	// The module wires no NMI
	(void) z80Nmi;
}

// The reset button: the 8048's P1 goes high, so the Z80 is let go of, and it starts again
void o2ComputerReset(struct O2* o) {
	if (!o->computerRom) {
		return;
	}
	computer = o;
	z80Reset();
	o->computer.irq = o->computer.held = false;
	o->computer.credit = 0;
}

void o2ComputerLoaded(struct O2* o) {
	struct O2Computer* const c = &o->computer;
	computer = o;
	z80Loaded();
	c->toConsoleFull = c->toConsoleFull != 0;
	c->irq = c->irq != 0;
	c->held = c->held != 0;
	c->recording = c->recording != 0 && o->tape.rate;
	int64_t const limit = (int64_t) 1 << 40;
	if (c->credit < -limit || c->credit > limit) {
		c->credit = 0;
	}
	if (c->tapeSince > c->clock) {
		c->tapeSince = c->clock;
	}
}

// Notes on the sources:
// - No Philips document for the module has been found; its wiring (the Z80's map, the latches, P10 and
//   P11, the cassette port's bits) is MAME's homecomp.cpp's. MAME offers 32K of RAM, as two more chips
//   in the empty sockets would give; the module had 16K, which is all here.
// - MAME reads bit 7 as the tape's level past 4% either way and bit 6 as past it upward, at the instant
//   read, and notes that real recordings won't load there though its own do. TU Wien measured the tapes
//   a G7400 and module record (a 1 four cycles of a 4.8 kHz tone, a 0 silence, 1200 bits a second,
//   after a lead-in of a 6 kHz tone), and the BASIC times the bits by bit 7 alone, counting the lengths
//   of its runs. So bit 7 here is an envelope: high while the tape has gone past half its loudest
//   either way within the last 150 us (more than half a cycle of the tone), as it must be for the
//   BASIC to read the 1s as one run. With it, TU Wien's recording of a program loads and lists, and
//   CLOAD reads the headers of their recordings of a string and an array (then stops with a type
//   mismatch, those being files of other kinds).
// - The module's tapes are recorded as the port's levels at the tape's rate (a blank one's 44.1 kHz):
//   the tone the BASIC makes by turning bit 1 over, silence while bit 0 is low. A recording starts at
//   the first tone sent with the motor running and stops with the motor, so reading a tape never writes
//   over it.
