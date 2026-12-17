/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "intv.h"
#include "emulink.h"
#include "kc.h"
#include "ramfill.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

#ifndef INTV_GROM_HIGH
#define INTV_GROM_HIGH 0
#endif

#ifdef INTV_TRACE
// A trace build (clsctrace): INTV_TRACE called before each instruction; before each too, INTV_TRACE##Take,
// which gives 1 to take the interrupt there, 0 not to, -1 to leave it to the machine, and
// INTV_TRACE##Frame, 1 to end the frame there (VBLANK), 0 not to, -1 to leave it to the machine
#define INTV_TRACE_TAKE_(name) name##Take
#define INTV_TRACE_TAKE(name) INTV_TRACE_TAKE_(name)
#define INTV_TRACE_FRAME_(name) name##Frame
#define INTV_TRACE_FRAME(name) INTV_TRACE_FRAME_(name)
void INTV_TRACE(const struct Intv*);
int INTV_TRACE_TAKE(INTV_TRACE)(const struct Intv*);
int INTV_TRACE_FRAME(INTV_TRACE)(const struct Intv*);
#endif

// The Intellivision, a frame at a time. The STIC is the machine's clock: a frame begins with VBLANK, when
// it raises the CPU's interrupt and lets the CPU reach its registers and graphics memory (bus copy) for
// the first 3790 cycles. A program enables the display by writing $0020 then; if it does, the STIC
// takes the bus from the CPU 13 or 14 times during the frame to fetch the next row of BACKTAB, waiting
// for the end of an interruptible instruction each time, and its registers and graphics memory are
// closed to the CPU until the next VBLANK. Without the write, the display is blank for the frame and
// they stay open. The picture is drawn at the frame's end from what the STIC fetched.
//
// The timings follow MAME 0.285's Intellivision (mame/mattel/intv*.cpp, stic.cpp), which are
// approximate: bus copy's length, when the rows are fetched and how long each fetch holds the CPU. For
// PAL, which MAME doesn't have, nothing measured is on hand (jzIntv's notes give its own as guesses):
// the display's 192 lines end the frame as for NTSC, so VBLANK is 120 lines rather than 70, and each
// timing is as many scan lines from the display's start, or as many lines long, as NTSC's.

struct Timing {
	// The frame's cycles, and when bus copy ends
	int32_t frame, busCopyEnd;
	// A short bus request before the first row's fetch (and a row's worth more with no vertical delay)
	int32_t frameRequest, frameRequestCycles;
	// The rows' fetches: the first's time, each row's (16 scan lines), how long each holds the CPU, and
	// each line of vertical delay's (two scan lines)
	int32_t firstFetch, rowCycles, fetchCycles, delayCycles;
};
static const struct Timing ntscTiming = { 262 * 57, 3790, 3891, 42, 3933, 16 * 57, 110, 2 * 57 };
// The display starting at 7680 rather than 3990: bus copy ends 3.5 lines before it, the frame's request
// 1.74 and the first fetch 1; the requests' lengths 0.74 and 1.93 lines
static const struct Timing palTiming = { 312 * 64, 7455, 7569, 47, 7616, 16 * 64, 124, 2 * 64 };
// The TutorVision's STIC1A (from jzIntv's notes, which call them guesses): no short request (it has no
// RA-3-9600 to put into its isolated mode), and the first fetch 6 cycles later (149 cycles into the
// display rather than 143)
static const struct Timing tutorTiming = { 262 * 57, 3790, 3891, 0, 3933 + 6, 16 * 57, 110, 2 * 57 };

// The palette MAME 0.285 gives the STIC's 16 colours
static const uint32_t palette[16] = {
	0x000000, 0x002dff, 0xff3d10, 0xc9cfab, 0x386b3f, 0x00a756, 0xfaea50, 0xfffcff,
	0xbdacc8, 0x24b8ff, 0xffb41f, 0x546e00, 0xff4e57, 0xa496ff, 0x75cc80, 0xb51a58,
};

// The PAL console's, which its encoder gives differently: jzIntv's (20200712, src/gfx/palette.c), made
// with Oscar Toledo G.'s help from a PAL console (no measured one is on hand)
static const uint32_t palPalette[16] = {
	0x000000, 0x0075ff, 0xff4c39, 0xd1b951, 0x09b900, 0x30df10, 0xffe501, 0xffffff,
	0x8c8c8c, 0x28e5c0, 0xffa02e, 0x646700, 0xff29ff, 0x8c8fff, 0x7ced00, 0xc42bfc,
};

uint32_t intvColor(int index) {
	return palette[index & 15];
}

uint32_t intvPalColor(int index) {
	return palPalette[index & 15];
}

// --- The hand controllers, as the PSG's ports read them: each key pulls lines low ---

// The keys' codes, in INTV_KEY_* order, and the disc's 16 directions' from north clockwise
static const uint8_t keyCodes[15] = {
	0x81, 0x41, 0x21, 0x82, 0x42, 0x22, 0x84, 0x44, 0x24, 0x88, 0x48, 0x28, 0xA0, 0x60, 0xC0,
};
static const uint8_t discCodes[16] = {
	0x04, 0x14, 0x16, 0x06, 0x02, 0x12, 0x13, 0x03, 0x01, 0x11, 0x19, 0x09, 0x08, 0x18, 0x1C, 0x0C,
};

static uint8_t padLines(const struct IntvPad* pad) {
	uint8_t held = pad->disc >= 1 && pad->disc <= 16 ? discCodes[pad->disc - 1] : 0;
	for (int i = 0; i < 15; i++) {
		if (pad->keys >> i & 1) {
			held |= keyCodes[i];
		}
	}
	return (uint8_t) ~held;
}

static struct Intv* machine;

// Port A ($01FE) is the right controller, port B ($01FF) the left
#define AY8910_NAME(x) intvPsg##x
#define AY8910_8914 1
#define AY8910_PORT_IN(s, n) padLines(&machine->pad[(n) ? 0 : 1])
#include "ay8910.inc"
#undef AY8910_NAME
#undef AY8910_PORT_IN

// The ECS's PSG. With port A an output it drives the keyboard's rows: port B reads the keys of the rows
// it drives low. Driven the other way (port B an output, as some programs scan it), port A reads the
// rows of the keys on the bits port B drives low; the music keyboard's diodes let nothing through that
// way. Its hand controllers pull the lines too: the first on port A, the second on port B.
static uint8_t ecsPortIn(const struct Ay8910* s, int n) {
	bool const aOut = s->regs[7] & 0x40, bOut = s->regs[7] & 0x80;
	uint8_t lines = padLines(&machine->pad[n ? 3 : 2]);
	uint64_t const keys = machine->keyboard;
	if (!keys) {
		return lines;
	}
	if (n == 1 && aOut && !bOut) {
		for (int row = 0; row < 8; row++) {
			if (!(s->regs[14] >> row & 1)) {
				lines &= (uint8_t) ~(keys >> (row * 8));
			}
		}
	} else if (n == 0 && bOut && !aOut && !machine->layout.synth) {
		for (int row = 0; row < 8; row++) {
			if ((uint8_t) (keys >> (row * 8)) & (uint8_t) ~s->regs[15]) {
				lines &= (uint8_t) ~(1u << row);
			}
		}
	}
	return lines;
}

#define AY8910_NAME(x) intvEcsPsg##x
#define AY8910_PORT_IN(s, n) ecsPortIn((s), (n))
#include "ay8910.inc"

// The Intellivoice's SP0256-012: its own ROM at speech address $1000, the SPB640's FIFO at $1800
#define SP0256_NAME(x) intvVoice##x
#define SP0256_BUS const struct Intv
#define SP0256_ROM(v, a) ((unsigned) (a) - 0x1000u < INTV_VOICE_SIZE && (v)->voiceRom ? (v)->voiceRom[(a) - 0x1000u] : 0)
#define SP0256_SPB640 1
#include "sp0256.inc"

// --- Sound: the PSG steps every 4 CPU cycles; a sample is 5 steps' average, through a DC blocker ---

// Each level's output, in GI's logarithmic steps of 3 dB, for one channel at full scale
static const int16_t levels[16] = {
	0, 102, 145, 205, 290, 410, 580, 820, 1159, 1639, 2318, 3278, 4636, 6556, 9272, 13112,
};

// The output of the three channels at these levels: all of them (the machine's), or those heard (the
// PSG's muted bits from first, intv.h's muted)
static int32_t levelSum(const uint8_t level[3]) {
	return levels[level[0]] + levels[level[1]] + levels[level[2]];
}

static int32_t heardSum(const struct Intv* v, const uint8_t level[3], unsigned first) {
	int32_t sum = 0;
	for (unsigned n = 0; n < 3; n++) {
		if (!(v->muted >> (first + n) & 1)) {
			sum += levels[level[n]];
		}
	}
	return sum;
}

// A run of PSG steps at one output level, added to the samples it falls in: the machine's sum of every
// channel and its DC level (saved), and with channels muted, the sum heard through a DC level of its own
// (kept out of states, so the switches never change a state's bytes), which is then what's heard
static void soundOut(struct Intv* v, int32_t sum, int32_t heard, unsigned run) {
	struct IntvMachine* m = &v->m;
	while (run) {
		unsigned const room = INTV_SOUND_DIVIDER / 4 - m->soundSteps;
		unsigned const take = run < room ? run : room;
		m->soundSum += sum * (int32_t) take;
		v->heardSum += heard * (int32_t) take;
		m->soundSteps = (uint8_t) (m->soundSteps + take);
		run -= take;
		if (m->soundSteps == INTV_SOUND_DIVIDER / 4) {
			m->soundSteps = 0;
			int32_t const sample = m->soundSum / (INTV_SOUND_DIVIDER / 4);
			m->soundSum = 0;
			// The DC level follows the output slowly (a high-pass at about 20 Hz), and is taken away
			m->dcLevel += ((sample << 8) - m->dcLevel) >> 9;
			int32_t out = sample - (m->dcLevel >> 8);
			if (v->muted & INTV_MUTE_PSGS) {
				int32_t const quiet = v->heardSum / (INTV_SOUND_DIVIDER / 4);
				v->heardDcLevel += ((quiet << 8) - v->heardDcLevel) >> 9;
				out = quiet - (v->heardDcLevel >> 8);
			} else {
				// Ready to follow from here when a channel is muted
				v->heardDcLevel = m->dcLevel;
			}
			v->heardSum = 0;
			out = out > 32767 ? 32767 : out < -32768 ? -32768 : out;
			if (v->soundFrames < INTV_SOUND_MAX) {
				v->sound[v->soundFrames * 2] = v->sound[v->soundFrames * 2 + 1] = (int16_t) out;
				v->soundFrames++;
			}
		}
	}
}

// The Intellivoice added to the sound's samples from the one numbered from: its own samples made as
// they fall due, and the two either side of each of the sound's weighed by how near each is. Mixed as
// MAME mixes it, its full scale about the PSG's three channels' at their loudest. Out of line, so the
// PSG's own loop stays as small as it was.
static __attribute__((noinline)) void voiceMix(struct Intv* v, int from) {
	struct IntvMachine* m = &v->m;
	for (int i = from; i < v->soundFrames; i++) {
		uint32_t const was = m->voicePhase;
		m->voicePhase += v->pal ? INTV_PAL_VOICE_STEP : INTV_VOICE_STEP;
		if (m->voicePhase < was) {
			// Its next sample is due (never more than one: it makes fewer than the sound)
			int16_t sample;
			intvVoiceRun(v, &m->voice, &sample, 1);
			m->voiceLast = m->voiceNow;
			m->voiceNow = sample;
		}
		if (v->muted & INTV_MUTE_VOICE) {
			// Muted: still run, so it's the same afterwards, but not heard
			continue;
		}
		int32_t out = v->sound[i * 2] + m->voiceLast + (m->voiceNow - m->voiceLast) * (int32_t) (m->voicePhase >> 17) / 32768;
		out = out > 32767 ? 32767 : out < -32768 ? -32768 : out;
		v->sound[i * 2] = v->sound[i * 2 + 1] = (int16_t) out;
	}
}

// The steps the PSG owes: in runs of steps that leave the levels heard as they are (Skip), each run's
// output added once to the samples it falls in. With the ECS its PSG goes through the same steps, in
// runs of its own within each. The Intellivoice goes into the samples made afterwards.
static void soundRun(struct Intv* v) {
	struct IntvMachine* m = &v->m;
	unsigned steps = (unsigned) v->psgPending >> 2;
	v->psgPending &= 3;
	if (!steps) {
		return;
	}
	int const from = v->soundFrames;
	// The machine's runs end wherever any channel's level changes, muted or not
	bool const muting = v->muted & INTV_MUTE_PSGS;
	uint8_t level[3], ecsLevel[3] = { 0, 0, 0 };
	intvPsgLevels(&m->psg, level);
	if (v->ecs) {
		intvEcsPsgLevels(&m->ecsPsg, ecsLevel);
	}
	int32_t sum = levelSum(level), ecsSum = v->ecs ? levelSum(ecsLevel) : 0;
	int32_t heard = muting ? heardSum(v, level, 0) : 0, ecsHeard = muting && v->ecs ? heardSum(v, ecsLevel, 3) : 0;
	while (steps) {
		unsigned run = intvPsgSkip(&m->psg, steps, 7);
		if (!run) {
			intvPsgStep(&m->psg, level);
			sum = levelSum(level);
			heard = muting ? heardSum(v, level, 0) : 0;
			run = 1;
		}
		steps -= run;
		if (!v->ecs) {
			soundOut(v, sum, heard, run);
			continue;
		}
		while (run) {
			unsigned part = intvEcsPsgSkip(&m->ecsPsg, run, 7);
			if (!part) {
				intvEcsPsgStep(&m->ecsPsg, ecsLevel);
				ecsSum = levelSum(ecsLevel);
				ecsHeard = muting ? heardSum(v, ecsLevel, 3) : 0;
				part = 1;
			}
			run -= part;
			soundOut(v, sum + ecsSum, heard + ecsHeard, part);
		}
	}
	if (v->voice) {
		voiceMix(v, from);
	}
}

static void advance(struct Intv* v, int cycles) {
	v->m.cycle += cycles;
	v->psgPending += cycles;
}

// --- The bus ---

// The Intellivoice's two locations, the chip run up to now first; kept out of the bus's own code, as
// they're seldom reached
static __attribute__((noinline, cold)) uint16_t voiceRead(struct Intv* v, uint16_t a) {
	soundRun(v);
	return intvVoiceSpb640Read(&v->m.voice, a & 1);
}

static __attribute__((noinline, cold)) void voiceWrite(struct Intv* v, uint16_t a, uint16_t value) {
	soundRun(v);
	intvVoiceSpb640Write(&v->m.voice, a & 1, value);
}

// Whether the CPU can reach the STIC's registers and graphics memory: in bus copy, or while the display is off
static inline bool sticOpen(const struct IntvMachine* m) {
	return m->busCopy || !m->displayOn;
}

// Whether it can reach graphics memory: the same, but on the TutorVision for 20 cycles more after bus
// copy (jzIntv's notes)
static inline bool gramOpen(const struct Intv* v) {
	return sticOpen(&v->m) || (v->console == INTV_CONSOLE_TUTOR && v->m.cycle < ntscTiming.busCopyEnd + 20);
}

// A STIC register's read: the unused bits read as 1
static uint16_t sticRead(struct IntvMachine* m, unsigned r) {
	uint16_t const v = m->stic[r];
	if (r < 0x08) {
		return (uint16_t) (0x3800 | (v & 0x07FF));
	}
	if (r < 0x10) {
		return (uint16_t) (0x3000 | (v & 0x0FFF));
	}
	if (r < 0x18) {
		return v & 0x3FFF;
	}
	if (r < 0x20) {
		return (uint16_t) (0x3C00 | (v & 0x03FF));
	}
	if (r == 0x21) {
		// Reading the mode register selects colour stack mode
		m->colorStack = 1;
		return 0x3FFF;
	}
	if ((r >= 0x28 && r <= 0x2C)) {
		return (uint16_t) (0x3FF0 | (v & 0x000F));
	}
	if (r == 0x30 || r == 0x31) {
		return (uint16_t) (0x3FF8 | (v & 0x0007));
	}
	if (r == 0x32) {
		return (uint16_t) (0x3FFC | (v & 0x0003));
	}
	return 0x3FFF;
}

static void sticWrite(struct IntvMachine* m, unsigned r, uint16_t v) {
	if (r >= 0x18 && r < 0x20) {
		// A MOB never collides with itself: its own bit stays clear
		v &= (uint16_t) ~(1u << (r & 7));
	} else if (r == 0x20) {
		m->handshake = 1;
	} else if (r == 0x21) {
		m->colorStack = 0;
	}
	m->stic[r] = v;
}

// --- The JLP board (Left Turn Only's, for new games) ---
//
// From jzIntv's notes (src/jlp/jlp.c; no Left Turn Only document is on hand): at $8000-$9FFF, once a
// program has written $4A5A to $8033 (or from reset in its "on" modes), until it writes $6A7A to $8034.
// RAM at $8040-$9F7F; multiplies and divides at $9F80-$9F8F, each pair's second write giving the result
// at $9F8E (low or quotient) and $9F8F (high or remainder); a CRC-16 at $9FFC (a word in) and $9FFD
// (the CRC so far, polynomial $AD52 shifting right); random numbers at $9FFE; $9FFF reads 0. Its 16
// X-registers at $9F90-$9F9F are read and written as words: they're the registers of the extended
// instructions Left Turn Only gave the CPU in its boards (jzIntv's src/cp1600/op_exec_ext.c), which
// a program reaches here as well. Those instructions aren't modelled (no document of them on hand and
// no program known to use them), so here the X-registers hold what's written, 0 from power on as
// jzIntv's CPU starts them, and nothing else changes them (note 10). Its flash
// holds rows of 96 words, 8 to a sector: $8023 and $8024 give the first and last rows a program may
// use, $8025 the RAM address and $8026 the row a command acts on; writing $C0DE to $802D copies the 96
// words of RAM to an erased row, $DEC0 to $802E copies a row to RAM, $BEEF to $802F erases the sector
// holding the row. Where nothing answers it reads $FFFF.

enum { JLP_FIRST_ROW = 224, JLP_ROW_BYTES = 192 };

static uint16_t jlpRead(struct IntvMachine* m, uint16_t a) {
	if (a == 0x9FFE) {
		// A 32-bit linear congruential generator's high half
		m->jlpRandom = m->jlpRandom * 1664525u + 1013904223u;
		return (uint16_t) (m->jlpRandom >> 16);
	}
	return m->jlp[a - 0x8000];
}

// A flash command's row, checked: it must be among the rows given, and the RAM's 96 words in its RAM
static bool jlpRowOk(const struct Intv* v, bool ram) {
	const uint16_t* const r = v->m.jlp;
	unsigned const address = r[0x25], row = r[0x26];
	return v->flash && row >= r[0x23] && row <= r[0x24] && (!ram || (address >= 0x8040 && address + 95 <= 0x9F7F));
}

static void jlpWrite(struct Intv* v, uint16_t a, uint16_t value) {
	struct IntvMachine* m = &v->m;
	uint16_t* const r = m->jlp;
	unsigned const i = a - 0x8000u;
	if (a == 0x8033 && value == 0x4A5A) {
		m->jlpOn = 1;
		return;
	}
	if (a == 0x8034 && value == 0x6A7A) {
		m->jlpOn = 0;
		return;
	}
	if (!m->jlpOn) {
		return;
	}
	if (i >= 0x40 && i < 0x1F80) {
		r[i] = value;
	} else if (i >= 0x1F80 && i < 0x1F90) {
		r[i] = value;
		unsigned const pair = (i - 0x1F80) & ~1u;
		uint16_t const x = r[0x1F80 + pair], y = r[0x1F81 + pair];
		uint32_t product;
		switch (pair) {
		case 0: product = (uint32_t) ((int32_t) (int16_t) x * (int16_t) y); break;
		case 2: product = (uint32_t) ((int32_t) (int16_t) x * (int32_t) y); break;
		case 4: product = (uint32_t) ((int32_t) x * (int16_t) y); break;
		case 6: product = (uint32_t) x * y; break;
		case 8:
			if (y) {
				r[0x1F8E] = (uint16_t) ((int16_t) x / (int16_t) y);
				r[0x1F8F] = (uint16_t) ((int16_t) x % (int16_t) y);
			}
			return;
		case 10:
			if (y) {
				r[0x1F8E] = (uint16_t) (x / y);
				r[0x1F8F] = (uint16_t) (x % y);
			}
			return;
		default:
			return;
		}
		r[0x1F8E] = (uint16_t) product;
		r[0x1F8F] = (uint16_t) (product >> 16);
	} else if ((i >= 0x1F90 && i < 0x1FA0) || i == 0x25 || i == 0x26) {
		r[i] = value;
	} else if (i == 0x2D && value == 0xC0DE && jlpRowOk(v, true)) {
		uint8_t* const row = v->flash + (r[0x26] - r[0x23]) * (size_t) JLP_ROW_BYTES;
		bool erased = true;
		for (int b = 0; b < JLP_ROW_BYTES; b++) {
			erased = erased && row[b] == 0xFF;
		}
		for (int w = 0; erased && w < 96; w++) {
			uint16_t const word = r[r[0x25] - 0x8000 + w];
			row[w * 2] = (uint8_t) word;
			row[w * 2 + 1] = (uint8_t) (word >> 8);
		}
	} else if (i == 0x2E && value == 0xDEC0 && jlpRowOk(v, true)) {
		const uint8_t* const row = v->flash + (r[0x26] - r[0x23]) * (size_t) JLP_ROW_BYTES;
		for (int w = 0; w < 96; w++) {
			r[r[0x25] - 0x8000 + w] = (uint16_t) (row[w * 2] | row[w * 2 + 1] << 8);
		}
	} else if (i == 0x2F && value == 0xBEEF && jlpRowOk(v, false)) {
		size_t const at = ((r[0x26] - r[0x23]) & ~7u) * (size_t) JLP_ROW_BYTES;
		memset(v->flash + at, 0xFF, at + 8 * JLP_ROW_BYTES <= v->flashSize ? 8 * JLP_ROW_BYTES : v->flashSize - at);
	} else if (i == 0x1FFC) {
		uint32_t crc = r[0x1FFD] ^ value;
		for (int b = 0; b < 16; b++) {
			crc = (crc >> 1) ^ ((crc & 1) ? 0xAD52u : 0);
		}
		r[0x1FFD] = (uint16_t) crc;
	} else if (i == 0x1FFD) {
		r[i] = value;
	}
}

// The board's words at power-on: RAM and the X-registers clear, the rest $FFFF but for its flash's
// rows, the commands (reading 0) and $9FFF (0)
static void jlpPower(struct Intv* v) {
	uint16_t* const r = v->m.jlp;
	for (int i = 0; i < 0x2000; i++) {
		r[i] = i >= 0x40 && i < 0x1FA0 ? 0 : 0xFFFF;
	}
	r[0x1FFF] = 0;
	r[0x23] = v->flash ? JLP_FIRST_ROW : 0;
	r[0x24] = v->flash ? (uint16_t) (JLP_FIRST_ROW + v->layout.jlpFlash * 8 - 1) : 0;
	r[0x2D] = r[0x2E] = r[0x2F] = 0;
	v->m.jlpRandom = 1;
}

// --- The ECS's tape and printer port ---
//
// From jzIntv's notes (doc/tech/ecs.html, src/ecs/ecs.c; nothing from Mattel on hand), which come from
// how the ECS's own BASIC drives a UART at $00E0-$00E2: $00E0 reads its status (bit 0 a byte to be
// read, bit 1 room to send one; both always set here, as the notes have them, with no timing) and is
// written to control it; $00E1 reads the byte received and is written with one to send; $00E2 is
// written to pick the cassette or the printer (bit 4 the cassette's motor relay) and reads back. CSAV
// writes $39 to $00E2 then $1D to $00E0, and sends the program; CLOD writes $1D to both, and reads it;
// printing writes $11 to $00E0 and $23 to $00E2, and sends the text. $03 or $11 to $00E0 ends a CSAV
// or a CLOD. The tape is kept as its programs by name (the name CSAV gives is at $40FA in the ECS's RAM,
// CLOD's at $4080, up to 4 characters), so CLOD finds one wherever it is.

// A record's name as the ECS's RAM has it from at: up to 4 characters, spaces after them
static void tapeName(const struct Intv* v, unsigned at, uint8_t name[4]) {
	bool ended = false;
	for (unsigned i = 0; i < 4; i++) {
		uint8_t const c = v->m.ecsRam[at + i];
		ended = ended || c <= 0x20 || c > 0x7F;
		name[i] = ended ? 0x20 : c;
	}
}

static unsigned tapeLength(const uint8_t* record) {
	return (unsigned) (record[4] | record[5] << 8);
}

// Where a record of this name is on the tape, or where the records end (with found false)
static uint32_t tapeFind(const struct Intv* v, const uint8_t name[4], bool* found) {
	uint32_t at = 0;
	*found = false;
	while (at + 6 <= INTV_TAPE_SIZE && v->tape[at]) {
		if (!memcmp(v->tape + at, name, 4)) {
			*found = true;
			return at;
		}
		at += 6 + tapeLength(v->tape + at);
	}
	return at > INTV_TAPE_SIZE ? INTV_TAPE_SIZE : at;
}

static void tapeStart(struct Intv* v, bool saving) {
	struct IntvMachine* m = &v->m;
	uint8_t name[4];
	tapeName(v, saving ? 0xFA : 0x80, name);
	m->uartState = saving ? INTV_UART_SAVING : INTV_UART_LOADING;
	m->tapeRecord = INTV_NO_RECORD;
	m->tapeAt = 0;
	if (!v->tape) {
		return;
	}
	bool found;
	uint32_t at = tapeFind(v, name, &found);
	if (!saving) {
		m->tapeRecord = found ? at : INTV_NO_RECORD;
		return;
	}
	if (found) {
		// A program saved again replaces the one of its name (and, on a tape that ends in the middle of
		// it, what comes after)
		uint32_t const next = at + 6 + tapeLength(v->tape + at);
		uint32_t const end = tapeFind(v, (const uint8_t*) "\0\0\0\0", &found);
		if (next > end) {
			memset(v->tape + at, 0, INTV_TAPE_SIZE - at);
		} else {
			memmove(v->tape + at, v->tape + next, end - next);
			memset(v->tape + end - (next - at), 0, next - at);
			at = end - (next - at);
		}
	}
	if (at + 6 <= INTV_TAPE_SIZE) {
		memcpy(v->tape + at, name, 4);
		v->tape[at + 4] = v->tape[at + 5] = 0;
		m->tapeRecord = at;
	}
}

static void printByte(struct Intv* v, uint8_t c) {
	v->m.printed++;
	if (v->printoutLength < (int) sizeof(v->printout)) {
		v->printout[v->printoutLength++] = c;
	}
}

void intvPrintByte(struct Intv* v, uint8_t c) {
	printByte(v, c);
}

static __attribute__((noinline, cold)) uint16_t uartRead(struct Intv* v, uint16_t a) {
	struct IntvMachine* m = &v->m;
	if (a == 0xE0) {
		return 3;
	}
	if (a == 0xE2) {
		return m->uartControl[1];
	}
	if (a != 0xE1 || m->uartState != INTV_UART_LOADING) {
		return 0;
	}
	// The program's next byte; at its end (or with none), 0, and the load is over
	if (v->tape && m->tapeRecord <= INTV_TAPE_SIZE - 6 && m->tapeAt < tapeLength(v->tape + m->tapeRecord) &&
		m->tapeRecord + 6 + m->tapeAt < INTV_TAPE_SIZE) {
		return v->tape[m->tapeRecord + 6 + m->tapeAt++];
	}
	m->uartState = INTV_UART_IDLE;
	return 0;
}

static __attribute__((noinline, cold)) void uartWrite(struct Intv* v, uint16_t a, uint16_t value) {
	struct IntvMachine* m = &v->m;
	uint8_t const byte = (uint8_t) value;
	if (a == 0xE0) {
		if (byte == 0x1D && (m->uartControl[1] == 0x1D || m->uartControl[1] == 0x39)) {
			tapeStart(v, m->uartControl[1] == 0x39);
		} else if (byte != 0x11 || m->uartState != INTV_UART_PRINTING) {
			m->uartState = INTV_UART_IDLE;
		}
		m->uartControl[0] = byte;
	} else if (a == 0xE2) {
		m->uartControl[1] = byte;
	} else if (a == 0xE1) {
		if (m->uartState == INTV_UART_IDLE && m->uartControl[0] == 0x11 && m->uartControl[1] == 0x23) {
			m->uartState = INTV_UART_PRINTING;
		}
		if (m->uartState == INTV_UART_PRINTING) {
			printByte(v, byte);
			if (byte == 13) {
				printByte(v, 10);
			}
		} else if (m->uartState == INTV_UART_SAVING && v->tape && m->tapeRecord <= INTV_TAPE_SIZE - 6) {
			unsigned const length = tapeLength(v->tape + m->tapeRecord);
			if (m->tapeRecord + 6 + length < INTV_TAPE_SIZE && length < 0xFFFF) {
				v->tape[m->tapeRecord + 6 + length] = byte;
				v->tape[m->tapeRecord + 4] = (uint8_t) (length + 1);
				v->tape[m->tapeRecord + 5] = (uint8_t) ((length + 1) >> 8);
			}
		}
	}
}

// --- The cartridge's RAM and the Intellicart ---
//
// From the Intellicart's manual (Chad Schell's): its 64K words of RAM answer reads, writes or both in
// each 2K of the map (to a run of its 256-word pages, the fine table's), as its attributes say; a 2K
// bank-switched shows its words from the offset in its register times 256 (wrapping at 64K), which a
// program writes and can't read back, the 2K's own attributes still deciding what it answers. The
// registers' values at power on aren't given (the manual says not to count on them): here each starts
// at its own 2K, as if it weren't switched.

// Where an address of the map is in the Intellicart's memory
static inline uint16_t icartAddress(const struct Intv* v, uint16_t a) {
	if (v->layout.icartBanked >> (a >> 11) & 1) {
		return (uint16_t) ((a & 0x7FF) + (v->m.icartBank[a >> 11] << 8));
	}
	return a;
}

// --- The LTO Flash's mapper ---
//
// As jzIntv's notes have the LTO Flash's own board (src/locutus/locutus.cpp: no Left Turn Only document
// is on hand; jzIntv itself only reads the tag, for the .rom's metadata, and models the board for its
// own LUIGI files). Its memory is 512K words; each 256-word page of the map shows the page of it its map
// entry gives, with its attributes (read, write, 8 bits wide, switching). It never answers at
// $0000-$04FF, $1000-$1FFF or $3000-$47FF. Writes to the Intellicart's registers ($0040-$005F) set the
// eight map entries of their 2K to the value written and the seven pages after it, if the 2K's first
// page may switch. A write of $xA5y to $xFFF (but at $0FFF) switches page y in, if its attributes allow
// it: the 16 pages of its 4K (only the upper 8 at $4000) then show the 4K its page table gives, with its
// attributes less switching. With the mapper on, a write where the page doesn't take writes sets the
// map at $1000-$10FF (page n by $10nn, as it is now) and $1100-$11FF (as a reset puts it back), the
// attributes at $1200-$13FF the same way (the low 4 bits), and the page table at $1400-$14FF ($14cp for
// 4K c's page p: the 4K of memory in bits 10-4, its attributes in bits 3-0). A reset puts the map and
// attributes back as their second copies have them.

static uint16_t ltoRead(const struct Intv* v, uint16_t a) {
	if (a < 0x500 || (a >= 0x1000 && a < 0x2000) || (a >= 0x3000 && a < 0x4800)) {
		return 0xFFFF;
	}
	const struct IntvLto* const lto = v->lto;
	unsigned const page = a >> 8;
	if (!(lto->attributes[0][page] & INTV_LTO_READ)) {
		return 0xFFFF;
	}
	return lto->ram[((uint32_t) lto->map[0][page] << 8 | (a & 0xFF)) & (INTV_LTO_WORDS - 1)];
}

static void ltoSwitch(struct IntvLto* lto, unsigned region, unsigned page) {
	uint8_t const attributes = lto->pageAttributes[region][page];
	if (!region || !(attributes & INTV_LTO_SWITCH)) {
		return;
	}
	for (unsigned i = region == 4 ? 8 : 0; i < 16; i++) {
		lto->map[0][region << 4 | i] = (uint16_t) (lto->pageMap[region][page] << 4 | i);
		lto->attributes[0][region << 4 | i] = attributes & (uint8_t) ~INTV_LTO_SWITCH;
	}
}

static void ltoWrite(struct Intv* v, uint16_t a, uint16_t value) {
	struct IntvLto* const lto = v->lto;
	if ((a & 0xFFE0) == 0x40) {
		unsigned const first = (a & 15) << 4 | (a & 0x10) >> 1;
		if (lto->attributes[0][first] & INTV_LTO_SWITCH) {
			for (unsigned i = 0; i < 8; i++) {
				lto->map[0][first + i] = (uint16_t) ((value + i) & 0xFF);
			}
		}
		return;
	}
	unsigned const page = a >> 8;
	uint8_t const attributes = lto->attributes[0][page];
	if ((a & 0xFFF) == 0xFFF && (value & 0xFFF0) == ((a & 0xF000) | 0xA50)) {
		ltoSwitch(lto, a >> 12, value & 15);
		return;
	}
	if (v->layout.ltoMapper && !(attributes & INTV_LTO_WRITE) && a >= 0x1000 && a < 0x1500) {
		unsigned const copy = a >> 8 & 1;
		if (a < 0x1200) {
			lto->map[copy][a & 0xFF] = value & 0x7FF;
		} else if (a < 0x1400) {
			lto->attributes[copy][a & 0xFF] = value & 15;
		} else {
			lto->pageMap[a >> 4 & 15][a & 15] = (uint8_t) (value >> 4 & 0x7F);
			lto->pageAttributes[a >> 4 & 15][a & 15] = value & 15;
		}
		return;
	}
	if (attributes & INTV_LTO_WRITE) {
		lto->ram[((uint32_t) lto->map[0][page] << 8 | (a & 0xFF)) & (INTV_LTO_WORDS - 1)] =
			attributes & INTV_LTO_NARROW ? value & 0xFF : value;
	}
}

// A read of the STIC's mode register's alias ($4021, $8021, $C021) selects colour stack mode as reading
// the register does (what the CPU reads is whatever else is there). The 2Ks holding the aliases go the
// slow way when they answer, so the bus's own reads don't look for them.
static __attribute__((noinline, cold)) void aliasHit(struct Intv* v) {
	if (sticOpen(&v->m)) {
		v->m.colorStack = 1;
	}
}

static inline void aliasRead(struct Intv* v, uint16_t a) {
	if (__builtin_expect((a & 0x3FFF) == 0x21 && a >= 0x4000 && v->sticAliases, 0)) {
		aliasHit(v);
	}
}

// Reads and writes in the 2Ks cartSlow has: out of the bus's own code, as few games have them
static __attribute__((noinline)) uint16_t cartRead(struct Intv* v, uint16_t a) {
	aliasRead(v, a);
	if (v->kc && (uint16_t) (a - 0x7000) < 0x5000) {
		// The Keyboard Component's ROM and RAM
		return v->rom[a];
	}
	if (v->lto) {
		return ltoRead(v, a);
	}
	if (v->icart) {
		return v->layout.icartPage[a >> 8] & INTV_ICART_READ ? v->icart[icartAddress(v, a)] : 0xFFFF;
	}
	if (v->layout.ramBits && (uint16_t) (a - v->layout.ramAddress) < v->layout.ramSpan) {
		uint16_t const word = v->m.cartRam[(a - v->layout.ramAddress) & (v->layout.ramWords - 1)];
		return v->layout.ramBits == 8 ? word & 0xFF : word;
	}
	return v->rom[a];
}

// The bus reads a page the Intellicart answers straight (not switched, nor slow) from rom: kept the same
// as its memory there
static inline bool icartMirrored(const struct Intv* v, unsigned page) {
	return (v->layout.icartPage[page] & INTV_ICART_READ) && !(v->cartSlow >> (page >> 3) & 1) &&
		!(v->console == INTV_CONSOLE_TUTOR && page >> 4 == 2) && !(v->low && page == 4);
}

static __attribute__((noinline)) void cartWrite(struct Intv* v, uint16_t a, uint16_t value) {
	if (v->kc && (uint16_t) (a - 0x7000) < 0x5000) {
		if (a >= 0x8000) {
			kcRamWrite(v, a, value);
		}
		return;
	}
	if (v->lto) {
		ltoWrite(v, a, value);
		return;
	}
	if (v->icart) {
		uint8_t const attributes = v->layout.icartPage[a >> 8];
		if (attributes & INTV_ICART_WRITE) {
			uint16_t const to = icartAddress(v, a);
			v->icart[to] = attributes & INTV_ICART_NARROW ? value & 0xFF : value;
			// A switched 2K can write where another reads straight
			if (icartMirrored(v, to >> 8)) {
				v->rom[to] = v->icart[to];
			}
		}
		return;
	}
	if (v->layout.ramBits && (uint16_t) (a - v->layout.ramAddress) < v->layout.ramSpan) {
		v->m.cartRam[(a - v->layout.ramAddress) & (v->layout.ramWords - 1)] = v->layout.ramBits == 8 ? value & 0xFF : value;
	}
}

static uint16_t busRead(struct Intv* v, uint16_t a) {
	struct IntvMachine* m = &v->m;
	if (a < 0x1000) {
		if (a < 0x40) {
			if (!sticOpen(m)) {
				return a;
			}
			// The TutorVision's STIC1A reads one bit of $0022 low (jzIntv's notes)
			return a == 0x22 && v->console == INTV_CONSOLE_TUTOR ? 0x3FF7 : sticRead(m, a);
		}
		if (a >= 0x100 && a < 0x1F0) {
			return m->ram8[a - 0x100];
		}
		if (a >= 0x1F0 && a < 0x200) {
			return intvPsgLoad(&m->psg, intvPsgRegister(a & 15));
		}
		if (a >= 0x200 && a < 0x360) {
			return m->ram16[a - 0x200];
		}
		if (a >= 0x400 && a < 0x500) {
			return v->rom[a];
		}
		if (a >= 0xF0 && a < 0x100 && v->ecs) {
			return intvEcsPsgLoad(&m->ecsPsg, intvEcsPsgRegister(a & 15));
		}
		if (a >= 0xE0 && a < 0xE3 && v->ecs) {
			return uartRead(v, a);
		}
		if ((a & 0xFFFE) == 0x80 && v->voice) {
			return voiceRead(v, a);
		}
		if (a >= 0x360 && a < 0x400 && v->low) {
			return v->low[a - 0x360];
		}
		// (the LTO Flash where it answers, as the Intellicart: below $0500 it never does)
		if (v->lto ? a >= 0x500 && (v->lto->attributes[0][a >> 8] & INTV_LTO_READ)
			: v->icart && (v->layout.icartPage[a >> 8] & INTV_ICART_READ)) {
			return cartRead(v, a);
		}
		return 0;
	}
	if (a < 0x2000) {
		return v->exec[a - 0x1000];
	}
	if (a >= 0x3000 && a < 0x4000) {
		if (a < 0x3800) {
			// 8 bits wide, the upper bits pulled low (MAME reads them as 1s: a trace build comparing with it
			// sets INTV_GROM_HIGH to 0xFF00)
			return (uint16_t) (INTV_GROM_HIGH | v->grom[a - 0x3000]);
		}
		// GRAM, in every 512 words from $3800 (the more of it there is, the fewer times)
		return gramOpen(v) ? v->gram[a & v->gramAddressMask] : (a & 0x1FF);
	}
	if (a >= 0x4000 && a < 0x4800 && v->ecs) {
		aliasRead(v, a);
		return m->ecsRam[a - 0x4000];
	}
	if (a >= 0x8000 && a < 0xA000 && m->jlpOn) {
		aliasRead(v, a);
		return jlpRead(m, a);
	}
	if (v->switched >> (a >> 12) & 1) {
		const uint16_t* const page = v->page[a >> 12][m->page[a >> 12]];
		if (page) {
			aliasRead(v, a);
			return page[a & 0xFFF];
		}
	}
	if (v->cartSlow >> (a >> 11) & 1) {
		return cartRead(v, a);
	}
	return v->rom[a];
}

static void busWrite(struct Intv* v, uint16_t a, uint16_t value) {
	struct IntvMachine* m = &v->m;
	if ((a & 0xFFF) == 0xFFF && (value & 0xFFF0) == ((a & 0xF000) | 0xA50)) {
		// Switched ROM's page
		m->page[a >> 12] = value & 15;
	}
	if (a >= 0x4000) {
		// The STIC's aliases at $4000, $8000 and $C000, and GRAM's in the top 2K of $4000-$7FFF, $8000-$BFFF
		// and $C000-$FFFF: written as well as whatever else is there
		if ((a & 0x3FC0) == 0 && v->sticAliases) {
			if (sticOpen(m)) {
				sticWrite(m, a & 0x3F, value);
			}
		} else if ((a & 0x3800) == 0x3800 && v->gramAliases && gramOpen(v)) {
			v->gram[a & v->gramAddressMask] = (uint8_t) value;
		}
	}
	if (a < 0x40) {
		if (sticOpen(m)) {
			sticWrite(m, a, value);
		}
	} else if (a >= 0xF0 && a < 0x100) {
		if (v->ecs) {
			soundRun(v);
			intvEcsPsgStore(&m->ecsPsg, intvEcsPsgRegister(a & 15), (uint8_t) value);
		}
	} else if (a >= 0x100 && a < 0x1F0) {
		m->ram8[a - 0x100] = (uint8_t) value;
	} else if (a >= 0x1F0 && a < 0x200) {
		soundRun(v);
		intvPsgStore(&m->psg, intvPsgRegister(a & 15), (uint8_t) value);
	} else if (a >= 0x200 && a < 0x360) {
		m->ram16[a - 0x200] = value;
	} else if (a >= 0x360 && a < 0x500 && v->lowRam) {
		// (what's at $0400-$04FF read from rom, as the cartridge's is)
		v->low[a - 0x360] = value;
		if (a >= 0x400) {
			v->rom[a] = value;
		}
	} else if ((a & 0xFFFE) == 0x80) {
		if (v->voice) {
			voiceWrite(v, a, value);
		}
	} else if (a >= 0xE0 && a < 0xE3) {
		if (v->ecs) {
			uartWrite(v, a, value);
		}
	} else if ((a & 0xFFE0) == 0x40) {
		// The Intellicart's bank-switching registers: $0040 + n for the 2K at n * $1000, $0050 + n for
		// the one after it (the LTO Flash's the same, through its map)
		if (v->lto) {
			cartWrite(v, a, value);
		} else if (v->icart) {
			m->icartBank[(a & 15) << 1 | (a >> 4 & 1)] = (uint8_t) value;
		}
	} else if (a >= 0x3800 && a < 0x4000) {
		if (gramOpen(v)) {
			v->gram[a & v->gramAddressMask] = (uint8_t) value;
		}
	} else if (a >= 0x4000 && a < 0x4800 && v->ecs) {
		m->ecsRam[a - 0x4000] = (uint8_t) value;
	} else if (a >= 0x8000 && a < 0xA000 && v->layout.jlp && (m->jlpOn || a == 0x8033)) {
		jlpWrite(v, a, value);
	} else if (v->cartSlow >> (a >> 11) & 1) {
		cartWrite(v, a, value);
	}
}

uint16_t intvBusRead(struct Intv* v, uint16_t a) {
	return busRead(v, a);
}

void intvBusWrite(struct Intv* v, uint16_t a, uint16_t value) {
	busWrite(v, a, value);
}

// SIN calls Emu-Link while it's on (emulink.c), and does nothing otherwise
static __attribute__((noinline, cold)) void linkSin(struct Intv* v) {
	if (v->link) {
		intvLinkCall(v);
	}
}

#define CP1610_NAME(x) intvCpu##x
#define CP1610_BUS struct Intv
#define CP1610_RD(m, a) busRead(m, a)
#define CP1610_WR(m, a, v) busWrite(m, a, v)
#define CP1610_SIN(m, c) linkSin(m)
#include "cp1610.inc"

// --- The picture ---
//
// Drawn 8 pixels at a time. A card's row of 8 bits becomes 8 bytes of colour through spread[], and which
// of a line's pixels are cards' foreground is kept as bits (bit n the pixel n - FG_LEFT across), for the
// MOBs to be drawn behind and to collide with; each MOB line is 16 bits, so its collisions are ANDs.
// Bits here run from the left: bit 0 is the leftmost pixel.

// Each of a byte's bits as a byte of 0xFF, bit n the nth byte in memory
static uint64_t spread[256];
// A byte's bits in the other order (a card row's leftmost pixel is its bit 7)
static uint8_t reversed[256];
// Each of a byte's bits twice over, for a MOB twice as wide
static uint16_t widened[256];

static void makeTables(void) {
	if (spread[1]) {
		return;
	}
	for (unsigned b = 0; b < 256; b++) {
		uint8_t bytes[8];
		unsigned r = 0, w = 0;
		for (unsigned k = 0; k < 8; k++) {
			bytes[k] = (b >> k & 1) ? 0xFF : 0;
			r |= (b >> k & 1) << (7 - k);
			w |= (b >> k & 1) * (3u << (2 * k));
		}
		memcpy(&spread[b], bytes, 8);
		reversed[b] = (uint8_t) r;
		widened[b] = (uint16_t) w;
	}
}

// Cards' foreground by line: bit FG_LEFT + x for the display's pixel x, from x = -FG_LEFT, so that a
// MOB anywhere it can be (x from -7 to 262, 16 wide) has room
enum { FG_LEFT = 32, FG_WORDS = 6 };
static uint64_t fgBits[192][FG_WORDS];

static inline void fgSet(unsigned line, int x, unsigned bits) {
	unsigned const at = (unsigned) (x + FG_LEFT), word = at >> 6, shift = at & 63;
	fgBits[line][word] |= (uint64_t) bits << shift;
	if (shift > 56) {
		fgBits[line][word + 1] |= (uint64_t) bits >> (64 - shift);
	}
}

// The 16 bits of foreground from pixel x on
static inline unsigned fgAt(unsigned line, int x) {
	unsigned const at = (unsigned) (x + FG_LEFT), word = at >> 6, shift = at & 63;
	uint64_t v = fgBits[line][word] >> shift;
	if (shift > 48) {
		v |= fgBits[line][word + 1] << (64 - shift);
	}
	return (unsigned) v & 0xFFFF;
}

static inline uint8_t* pictureAt(struct Intv* v, unsigned line, int x) {
	return v->picture + (INTV_BORDER_Y + line) * INTV_WIDTH + INTV_BORDER_X + x;
}

// 8 pixels of colour where bits says (the leftmost bit 0)
static inline void paint8(uint8_t* p, unsigned bits, uint64_t color) {
	if (bits) {
		uint64_t const mask = spread[bits];
		uint64_t now;
		memcpy(&now, p, 8);
		now = (now & ~mask) | (color & mask);
		memcpy(p, &now, 8);
	}
}

// Where the cards' rows come from, taken into locals once a picture (the picture's stores could
// otherwise be any byte, so its loops would load them again for every row)
struct Cards {
	const uint8_t* grom;
	const uint8_t* gram;
	unsigned gramMask;
};

static inline struct Cards cardsOf(const struct Intv* v) {
	return (struct Cards) { v->grom, v->gram, v->gramAddressMask };
}

// A card's row of 8 pixels from GROM or GRAM (its cards' numbers taken as far as it has cards)
static inline uint8_t cardRow(struct Cards c, bool gram, unsigned card, unsigned row) {
	return gram ? c.gram[(card * 8 + row) & c.gramMask] : c.grom[(card & 0xFF) * 8 + row];
}

static inline uint64_t bytes8(uint8_t c) {
	return c * 0x0101010101010101ull;
}

// The background cards into the picture (where the delays uncover none it stays the border's colour),
// and their foreground into fgBits
static void drawBackground(struct Intv* v) {
	const struct IntvMachine* m = &v->m;
	unsigned const hdelay = m->stic[0x30] & 7, vdelay = m->stic[0x31] & 7;
	unsigned stackIndex = 0;
	struct Cards const cards = cardsOf(v);
	memset(fgBits, 0, sizeof(fgBits));
	for (unsigned row = 0; row < 12; row++) {
		for (unsigned column = 0; column < 20; column++) {
			uint16_t const w = m->backtab[row][column];
			uint8_t bg;
			bool squares = false;
			uint8_t squareColor[4] = { 0 };
			if (m->colorStack) {
				if ((w & 0x1800) == 0x1000) {
					// Coloured squares: four 4x4 squares, colour 7 the colour stack's
					squares = true;
					uint8_t const stack = m->stic[0x28 + stackIndex] & 15;
					uint8_t const c[4] = { (uint8_t) (w & 7), (uint8_t) (w >> 3 & 7), (uint8_t) (w >> 6 & 7),
						(uint8_t) ((w >> 9 & 3) | (w >> 11 & 4)) };
					for (int i = 0; i < 4; i++) {
						squareColor[i] = c[i] == 7 ? (uint8_t) (0x80 | stack) : c[i];
					}
					bg = stack;
				} else {
					if (w & 0x2000) {
						stackIndex = (stackIndex + 1) & 3;
					}
					bg = m->stic[0x28 + stackIndex] & 15;
				}
			} else {
				bg = (uint8_t) ((w >> 9 & 3) | (w >> 11 & 4) | (w >> 9 & 8));
			}
			uint8_t const fgColor = m->colorStack ? (uint8_t) ((w & 7) | (w >> 9 & 8)) : (uint8_t) (w & 7);
			bool const gram = w & 0x800;
			unsigned const card = m->colorStack ? (w >> 3 & 0xFF) : (w >> 3 & 0x3F);
			int const x = (int) (hdelay + column * 8);
			uint64_t const bg8 = bytes8(bg), flip8 = bytes8(bg ^ fgColor);
			for (unsigned y = 0; y < 8; y++) {
				unsigned const line = (vdelay + row * 8 + y) * 2;
				if (line >= 192) {
					break;
				}
				unsigned bits;
				uint64_t color;
				if (squares) {
					// Left half the first or third square's, right half the second's or fourth's
					uint8_t const l = squareColor[(y >= 4) * 2], r = squareColor[(y >= 4) * 2 + 1];
					uint8_t pixels[8];
					memset(pixels, l & 15, 4);
					memset(pixels + 4, r & 15, 4);
					memcpy(&color, pixels, 8);
					bits = (l & 0x80 ? 0 : 0x0F) | (r & 0x80 ? 0 : 0xF0);
				} else {
					bits = reversed[cardRow(cards, gram, card, y)];
					color = bg8 ^ (flip8 & spread[bits]);
				}
				// Past the display's right edge they land in the border, which is put back after
				memcpy(pictureAt(v, line, x), &color, 8);
				memcpy(pictureAt(v, line + 1, x), &color, 8);
				fgSet(line, x, bits);
				fgSet(line + 1, x, bits);
			}
		}
	}
}

// Each MOB's lines in its own box, 16 bits across (bit 0 the left) and up to 128 lines down
static uint16_t mobBits[8][128];
static int mobHeight[8];

static void drawMobs(const struct Intv* v) {
	const struct IntvMachine* m = &v->m;
	struct Cards const cards = cardsOf(v);
	for (int i = 0; i < 8; i++) {
		uint16_t const xr = m->stic[i], yr = m->stic[8 + i], ar = m->stic[16 + i];
		bool const xsize = xr & 0x400, yres = yr & 0x80, xflip = yr & 0x400, yflip = yr & 0x800;
		// Lines per row: 1, 2, 4 or 8 by YSIZ2 and YSIZ4
		unsigned const rowLines = 1u << ((yr >> 8) & 3);
		unsigned const rows = yres ? 16 : 8;
		bool const gram = ar & 0x800;
		unsigned card = ar >> 3 & 0xFF;
		if (!m->colorStack && (!gram || v->console != INTV_CONSOLE_TUTOR)) {
			// Foreground/background mode reaches only the first 64 cards (of GRAM too where there are more,
			// but on the TutorVision's STIC1A, as jzIntv has it)
			card &= 0x3F;
		}
		if (yres) {
			card &= ~1u;
		}
		mobHeight[i] = (int) (rows * rowLines);
		for (unsigned r = 0; r < rows; r++) {
			unsigned const source = yflip ? rows - 1 - r : r;
			uint8_t const bits = cardRow(cards, gram, card + source / 8, source & 7);
			// Flipped, the card's bit 0 is the left
			unsigned const row = xflip ? bits : reversed[bits];
			uint16_t const line = xsize ? widened[row] : (uint16_t) row;
			for (unsigned k = 0; k < rowLines; k++) {
				mobBits[i][r * rowLines + k] = line;
			}
		}
	}
}

static void drawPicture(struct Intv* v) {
	struct IntvMachine* m = &v->m;
	uint8_t const border = m->stic[0x2C] & 15;
	memset(v->picture, border, sizeof(v->picture));
	if (!m->displayOn) {
		return;
	}
	makeTables();
	drawBackground(v);
	drawMobs(v);
	unsigned const hdelay = m->stic[0x30] & 7, vdelay = m->stic[0x31] & 7;
	bool const leftEdge = m->stic[0x32] & 1, topEdge = m->stic[0x32] & 2;
	int const firstX = leftEdge ? 8 : 0, firstLine = topEdge ? 16 : 0;
	// The display's last column, 158: the STIC puts the border over its 160th, but for the TutorVision's
	// STIC1A, which shows all 160 (jzIntv's notes)
	int const lastX = v->console == INTV_CONSOLE_TUTOR ? 159 : 158;
	// The MOBs from 7 to 0 over the background (each behind the cards' foreground if its priority bit
	// says, as MAME has it). A MOB's pixel outside the display (left of firstX, right of lastX, above
	// firstLine, below 191) hits the border.
	uint16_t collisions[8] = { 0 };
	// Where each MOB is, by display pixel: its x and line of the top left corner
	int mobX[8], mobY[8];
	for (int i = 7; i >= 0; i--) {
		uint16_t const xr = m->stic[i], ar = m->stic[16 + i];
		unsigned const x = xr & 0xFF;
		bool const visible = xr & 0x200, interacts = xr & 0x100, behind = ar & 0x2000;
		uint64_t const fg = bytes8((uint8_t) ((ar & 7) | (ar >> 9 & 8)));
		mobX[i] = (int) x - 8 + (int) hdelay;
		mobY[i] = ((int) (m->stic[8 + i] & 0x7F) - 8 + (int) vdelay) * 2;
		if (!x || (!visible && !interacts)) {
			continue;
		}
		// Which of its 16 columns are inside the display
		unsigned inside = 0;
		for (int dx = 0; dx < 16; dx++) {
			int const px = mobX[i] + dx;
			inside |= (unsigned) (px >= firstX && px <= lastX) << dx;
		}
		bool hitBorder = false, hitCard = false;
		for (int y = 0; y < mobHeight[i]; y++) {
			unsigned const bits = mobBits[i][y];
			int const line = mobY[i] + y;
			if (!bits) {
				continue;
			}
			if (line < firstLine || line > 191 || (bits & ~inside)) {
				hitBorder = true;
				if (line < firstLine || line > 191) {
					continue;
				}
			}
			unsigned const shown = bits & inside;
			unsigned const under = fgAt((unsigned) line, mobX[i]) & shown;
			hitCard |= under != 0;
			if (visible) {
				unsigned const paint = behind ? shown & ~under : shown;
				uint8_t* const p = pictureAt(v, (unsigned) line, mobX[i]);
				paint8(p, paint & 0xFF, fg);
				paint8(p + 8, paint >> 8, fg);
			}
		}
		if (interacts) {
			collisions[i] |= (uint16_t) ((hitCard ? 0x100 : 0) | (hitBorder ? 0x200 : 0));
		}
	}
	// MOBs with each other, both interacting, wherever their pixels meet in the object field
	for (int i = 0; i < 8; i++) {
		if (!(m->stic[i] & 0xFF) || !(m->stic[i] & 0x100)) {
			continue;
		}
		for (int j = i + 1; j < 8; j++) {
			if (!(m->stic[j] & 0xFF) || !(m->stic[j] & 0x100)) {
				continue;
			}
			int const dx = mobX[j] - mobX[i];
			int const y0 = mobY[i] > mobY[j] ? mobY[i] : mobY[j];
			int const y1 = mobY[i] + mobHeight[i] < mobY[j] + mobHeight[j] ? mobY[i] + mobHeight[i] : mobY[j] + mobHeight[j];
			if (dx >= 16 || dx <= -16) {
				continue;
			}
			bool hit = false;
			for (int y = y0; y < y1 && !hit; y++) {
				uint32_t const a = mobBits[i][y - mobY[i]], b = mobBits[j][y - mobY[j]];
				hit = dx >= 0 ? (a & (b << dx)) != 0 : ((a << -dx) & b) != 0;
			}
			if (hit) {
				collisions[i] |= (uint16_t) (1u << j);
				collisions[j] |= (uint16_t) (1u << i);
			}
		}
	}
	for (int i = 0; i < 8; i++) {
		m->stic[0x18 + i] |= collisions[i];
	}
	// The border back over the left and top where the delays or the edge bits put it, and over the
	// display's last column and whatever was drawn past it
	unsigned const left = leftEdge ? 8 : hdelay, top = topEdge ? 16 : vdelay * 2;
	for (unsigned line = 0; line < 192; line++) {
		uint8_t* const p = pictureAt(v, line, 0);
		if (line < top) {
			memset(p - INTV_BORDER_X, border, INTV_WIDTH);
		} else {
			memset(p, border, left);
			memset(p + lastX + 1, border, (size_t) (INTV_WIDTH - INTV_BORDER_X - lastX - 1));
		}
	}
}

// --- The frame ---

static void fetchRow(struct Intv* v, unsigned row) {
	struct IntvMachine* m = &v->m;
	if (row < 12) {
		memcpy(m->backtab[row], m->ram16 + row * 20, sizeof(m->backtab[row]));
	}
}

// When the next bus request comes (cycles into the frame), and how long it holds the CPU; INT32_MAX if
// none is left this frame. Request 0 is the frame's, 1 to 12 the rows'. Worked out when bus copy ends
// and after each request, as nothing else changes it: the vertical delay can't change between them,
// the STIC being closed to the CPU while the display is on.
static void nextRequest(const struct IntvMachine* m, const struct Timing* t, int32_t* when, int* cycles) {
	if (!m->displayOn || m->fetchesDone > 12) {
		*when = INT32_MAX;
		return;
	}
	int32_t const vdelay = m->stic[0x31] & 7;
	if (m->fetchesDone == 0) {
		*when = t->frameRequest;
		*cycles = t->frameRequestCycles + (vdelay ? 0 : t->fetchCycles);
	} else {
		*when = t->firstFetch + t->delayCycles * vdelay + t->rowCycles * (m->fetchesDone - 1);
		*cycles = t->fetchCycles;
	}
}

// With the Keyboard Component, its 6502 catches up to the CP1610 before each instruction: the check for
// the frame's end is made from cycle 0 on, and the 6502 run each time before it, so the console alone
// makes the one check it always did. (A loop of its own would have the CPU's instructions called rather
// than inlined into each.)
void intvRunFrame(struct Intv* v) {
	bool const kc = v->kc != NULL;
	struct IntvMachine* m = &v->m;
	const struct Timing* const t = v->pal ? &palTiming : v->console == INTV_CONSOLE_TUTOR ? &tutorTiming : &ntscTiming;
	machine = v;
	v->soundFrames = 0;
	v->printoutLength = 0;
	v->linkChanged = false;
	v->psgPending = m->psgCycles;
	// VBLANK: the interrupt, and bus copy
	m->busCopy = 1;
	m->intrm = 1;
	m->handshake = 0;
	m->fetchesDone = 0;
	if (kc) {
		kcVblank(v);
	}
	// No bus request comes in bus copy
	int32_t when = INT32_MAX;
	int hold = 0;
#ifndef INTV_TRACE
	int32_t const check = kc ? 0 : t->frame;
#endif
	for (;;) {
#ifdef INTV_TRACE
		if (kc) {
			kcRun(v, m->cycle);
		}
		int const frameEnd = INTV_TRACE_FRAME(INTV_TRACE)(v);
		if (frameEnd > 0) {
			m->cycle = t->frame;
		}
		if (frameEnd >= 0 ? frameEnd > 0 : m->cycle >= t->frame) {
			break;
		}
#else
		if (m->cycle >= check) {
			if (kc) {
				kcRun(v, m->cycle);
			}
			if (m->cycle >= t->frame) {
				break;
			}
		}
#endif
		if (m->busCopy && m->cycle >= t->busCopyEnd) {
			// Bus copy ends: the interrupt goes if not taken, and the display is on if enabled
			m->busCopy = 0;
			m->intrm = 0;
			m->displayOn = m->handshake;
			nextRequest(m, t, &when, &hold);
			continue;
		}
		bool const boundary = m->cpu.interruptible || m->cpu.halted;
		if (m->cycle >= when && boundary) {
			// The STIC holds the CPU and fetches a row
			if (m->fetchesDone) {
				fetchRow(v, m->fetchesDone - 1u);
			}
			m->fetchesDone++;
			advance(v, hold);
			nextRequest(m, t, &when, &hold);
			continue;
		}
		if (m->cpu.halted) {
			int32_t until = m->busCopy ? t->busCopyEnd : t->frame;
			if (when < until) {
				until = when;
			}
			advance(v, until > m->cycle ? until - m->cycle : 1);
			continue;
		}
		bool take = m->intrm && m->cpu.intr && m->cpu.interruptible;
#ifdef INTV_TRACE
		// A trace build may take the interrupt where another emulator took it instead
		int const forced = INTV_TRACE_TAKE(INTV_TRACE)(v);
		take = forced < 0 ? take : forced;
#endif
		if (take) {
			m->intrm = 0;
			advance(v, intvCpuInterrupt(v, &m->cpu, 0x1004));
			continue;
		}
#ifdef INTV_TRACE
		INTV_TRACE(v);
#endif
		advance(v, intvCpuStep(v, &m->cpu));
	}
	soundRun(v);
	m->psgCycles = (uint8_t) v->psgPending;
	m->cycle -= t->frame;
	drawPicture(v);
	if (kc) {
		kcFrameEnd(v, t->frame);
	}
	m->frames++;
}


void intvReset(struct Intv* v) {
	struct IntvMachine* m = &v->m;
	memset(&m->cpu, 0, sizeof(m->cpu));
	intvCpuReset(&m->cpu, 0x1000);
	intvPsgPower(&m->psg);
	memset(m->stic, 0, sizeof(m->stic));
	m->cycle = 0;
	m->busCopy = m->intrm = m->handshake = m->displayOn = 0;
	m->colorStack = 1;
	m->fetchesDone = 0;
	memset(m->backtab, 0, sizeof(m->backtab));
	// Every switched ROM shows its page 0; the ECS's PSG and the Intellivoice start again; the JLP board
	// answers from reset in its "on" modes
	memset(m->page, 0, sizeof(m->page));
	intvEcsPsgPower(&m->ecsPsg);
	intvVoiceReset(&m->voice);
	m->voicePhase = 0;
	m->voiceLast = m->voiceNow = 0;
	m->jlpOn = v->layout.jlp == INTV_JLP_ON || v->layout.jlp == INTV_JLP_ON_FLASH;
	// The ECS's port idle (what was printed stays printed)
	m->uartControl[0] = m->uartControl[1] = 0;
	m->uartState = INTV_UART_IDLE;
	m->tapeRecord = INTV_NO_RECORD;
	m->tapeAt = 0;
	// The LTO Flash's map and attributes as their second copies have them
	if (v->lto) {
		memcpy(v->lto->map[0], v->lto->map[1], sizeof(v->lto->map[0]));
		memcpy(v->lto->attributes[0], v->lto->attributes[1], sizeof(v->lto->attributes[0]));
	}
	if (v->kc) {
		kcReset(v);
	}
	intvLinkReset(v);
}

// --- Cartridges ---

struct IntvKnown {
	uint32_t crc;
	uint16_t ramAddress, ramSpan, ramWords;
	uint8_t ramBits;
	bool ecs, synth, voice;
	uint8_t jlp;
	uint16_t jlpFlash;
	int segments;
	const struct IntvSegment* segment;
};
#include "layouts.inc"

// A raw dump with no known layout: of the layouts MAME's list has for cartridges of its size (and the
// common one), the one that puts the most of its jumps' targets in its own ROM or the EXEC's
static int jumpsLanding(const uint8_t* data, size_t words, const struct IntvSegment* segment, int segments) {
	int landed = 0;
	for (size_t i = 0; i + 2 < words; i++) {
		uint16_t const w0 = (uint16_t) (data[i * 2] << 8 | data[i * 2 + 1]);
		uint16_t const w1 = (uint16_t) (data[i * 2 + 2] << 8 | data[i * 2 + 3]);
		uint16_t const w2 = (uint16_t) (data[i * 2 + 4] << 8 | data[i * 2 + 5]);
		if ((w0 & 0x3FF) != 0x004 || (w1 & 3) == 3 || (w1 & 0x3FF) != w1 || (w2 & 0x3FF) != w2) {
			continue;
		}
		uint16_t const target = (uint16_t) ((w1 & 0xFC) << 8 | (w2 & 0x3FF));
		bool inside = target >= 0x1000 && target < 0x2000;
		for (int s = 0; s < segments && !inside; s++) {
			inside = (uint16_t) (target - segment[s].address) < segment[s].words;
		}
		landed += inside ? 1 : -1;
	}
	return landed;
}

static void guessLayout(const uint8_t* data, size_t words, struct IntvLayout* layout) {
	// The common layout: 8K words at $5000, then 4K at $D000, 4K at $F000, then $9000 and on
	static const struct IntvSegment common[] = {
		{ 0x5000, 0x2000, 0 }, { 0xD000, 0x1000, 0 }, { 0xF000, 0x1000, 0 }, { 0x9000, 0x3000, 0 }, { 0x2000, 0x1000, 0 },
		{ 0x7000, 0x1000, 0 },
	};
	memset(layout, 0, sizeof(*layout));
	size_t left = words;
	for (size_t i = 0; i < sizeof(common) / sizeof(*common) && left; i++) {
		uint16_t const n = (uint16_t) (left < common[i].words ? left : common[i].words);
		layout->segment[layout->segments++] = (struct IntvSegment) { common[i].address, n, 0 };
		left -= n;
	}
	int best = jumpsLanding(data, words, layout->segment, layout->segments);
	for (size_t k = 0; k < intvKnownCount; k++) {
		const struct IntvKnown* known = &intvKnownList[k];
		if (known->segments > INTV_SEGMENTS || known->segment[0].page) {
			continue;
		}
		size_t total = 0;
		for (int s = 0; s < known->segments; s++) {
			total += known->segment[s].words;
		}
		if (total != words) {
			continue;
		}
		int const score = jumpsLanding(data, words, known->segment, known->segments);
		if (score > best) {
			best = score;
			memset(layout, 0, sizeof(*layout));
			layout->segments = known->segments;
			memcpy(layout->segment, known->segment, sizeof(known->segment[0]) * (size_t) known->segments);
		}
	}
}

// --- LUIGI files ---
//
// The LTO Flash's own files (note 6 lays them out): a header with what the game needs, then blocks, each
// with its CRCs. The memory map block gives the map, its attributes and the page table; data hunks fill
// the LTO Flash's memory. A file scrambled for one cartridge can't be read without it, and is refused;
// so is anything that doesn't add up, before it reaches the console.

enum { LUIGI_SCRAMBLE = 0x00, LUIGI_MAP = 0x01, LUIGI_HUNK = 0x02, LUIGI_METADATA = 0x03, LUIGI_END = 0xFF };

// The header's CRC and each block's: 8 bits from 0, each bit shifted out at the bottom setting $98 into
// what's left
static uint8_t luigiCrc8(const uint8_t* p, size_t n) {
	unsigned crc = 0;
	for (size_t i = 0; i < n; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++) {
			crc = crc & 1 ? crc >> 1 ^ 0x98 : crc >> 1;
		}
	}
	return (uint8_t) crc;
}

// A payload's: the same over 32 bits with $82F63B78 (Castagnoli's polynomial, bit-reversed), from 0 and
// not inverted at the end
static uint32_t luigiCrc32(const uint8_t* p, size_t n) {
	uint32_t crc = 0;
	for (size_t i = 0; i < n; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++) {
			crc = crc & 1 ? crc >> 1 ^ 0x82F63B78u : crc >> 1;
		}
	}
	return crc;
}

// The memory map block (1280 bytes): for each 256-word page of the map the page of memory it shows (2
// bytes, low first; below $800), then each one's attributes (a byte, INTV_LTO_*), then the page table, 4K
// c's page p at (c * 16 + p) * 2 (2 bytes, low first: the 4K of memory in bits 15-4, below $800, of
// which the mapper keeps bits 10-4; its attributes in bits 3-0)
static const char* luigiMap(const uint8_t* p, size_t n, struct IntvLayout* layout) {
	if (n != 1280) {
		return "its memory map is the wrong size";
	}
	for (unsigned page = 0; page < 256; page++) {
		unsigned const map = p[page * 2] | p[page * 2 + 1] << 8;
		if (map >= 0x800 || (p[512 + page] & 0xF0)) {
			return "its memory map goes past the LTO Flash's memory or has unknown attributes";
		}
		layout->ltoMap[page] = (uint16_t) map;
		layout->ltoAttributes[page] = p[512 + page];
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const entry = p[768 + i * 2] | p[768 + i * 2 + 1] << 8;
		if (entry >> 4 >= 0x800) {
			return "its page table goes past the LTO Flash's memory";
		}
		layout->ltoPageMap[i >> 4][i & 15] = (uint8_t) (entry >> 4 & 0x7F);
		layout->ltoPageAttributes[i >> 4][i & 15] = (uint8_t) (entry & 15);
	}
	return NULL;
}

// A data hunk: where in the LTO Flash's memory its words start (3 bytes, low first), then runs of words,
// each led by a byte with its kind and count: $01-$3F that many words, each but the last a byte; $40-$BF
// that less $3F, each but the last 10 bits: its low 8 a byte, and before each four of them a byte of their
// top two bits (the first's in bits 7-6); $C0-$FD that less $BF, each 2 bytes, low first. The last word
// of the first two kinds is 2 bytes too. The words go into words (big-endian, as a cartridge's are
// passed), top raised past the last.
static const char* luigiHunk(const uint8_t* p, size_t n, uint8_t* words, uint32_t* top) {
	if (n < 3) {
		return "a data hunk is cut short";
	}
	uint32_t at = p[0] | p[1] << 8 | (uint32_t) p[2] << 16;
	size_t i = 3;
	while (i < n) {
		unsigned const kind = p[i++];
		unsigned count;
		size_t bytes;
		if (kind >= 0x01 && kind <= 0x3F) {
			count = kind;
			bytes = count + 1;
		} else if (kind >= 0x40 && kind <= 0xBF) {
			count = kind - 0x3F;
			bytes = (count + 2) / 4 + count + 1;
		} else if (kind >= 0xC0 && kind <= 0xFD) {
			count = kind - 0xBF;
			bytes = count * 2;
		} else {
			return "a data hunk has a run of an unknown kind";
		}
		if (bytes > n - i) {
			return "a data hunk is cut short";
		}
		if (at + count > INTV_LTO_WORDS) {
			return "a data hunk goes past the LTO Flash's memory";
		}
		const uint8_t* q = p + i;
		unsigned tops = 0;
		for (unsigned k = 0; k < count; k++) {
			unsigned word;
			if (kind >= 0xC0 || k == count - 1) {
				word = q[0] | q[1] << 8;
				q += 2;
			} else if (kind < 0x40) {
				word = *q++;
			} else {
				if (k % 4 == 0) {
					tops = *q++;
				}
				word = (tops >> (6 - k % 4 * 2) & 3) << 8 | *q++;
			}
			words[at * 2] = (uint8_t) (word >> 8);
			words[at * 2 + 1] = (uint8_t) word;
			at++;
		}
		i += bytes;
	}
	if (at > *top) {
		*top = at;
	}
	return NULL;
}

static bool isLuigi(const uint8_t* data, size_t size) {
	return size >= 4 && !memcmp(data, "LTO", 3);
}

// A LUIGI file's layout and memory, or why it can't be had
static const char* luigiRead(const uint8_t* data, size_t size, struct IntvLayout* layout, uint8_t** rom, size_t* romSize) {
	memset(layout, 0, sizeof(*layout));
	*rom = NULL;
	*romSize = 0;
	if (data[3] > 1) {
		return "it's a later version of the format";
	}
	size_t const header = data[3] ? 32 : 16;
	if (size < header) {
		return "it's cut short";
	}
	if (luigiCrc8(data, header - 1) != data[header - 1]) {
		return "its header's CRC doesn't match";
	}
	// The feature flags, from bit 0 of byte 4 (64 in version 0, 128 in 1): the Intellivoice's needs in
	// flags 0-1, the ECS's in 2-3, the Keyboard Component's in 6-7 (3: the game needs it), the
	// TutorVision's in 10-11 where 8-9 say they're given; the JLP board's mode in 16-17 and its flash's
	// sectors in 22-31; the LTO Flash's mapper in 32
	const uint8_t* const flags = data + 4;
	layout->voice = (flags[0] & 3) == 3;
	layout->ecs = (flags[0] >> 2 & 3) == 3;
	layout->kcNeeded = (flags[0] >> 6 & 3) == 3;
	layout->tutor = (flags[1] & 3) && (flags[1] >> 2 & 3) == 3;
	layout->jlp = flags[2] & 3;
	layout->jlpFlash = (uint16_t) (flags[2] >> 6 | flags[3] << 2);
	if ((layout->jlp == INTV_JLP_OFF_FLASH || layout->jlp == INTV_JLP_ON_FLASH) && !layout->jlpFlash) {
		layout->jlp = INTV_JLP_ON;
	}
	layout->ltoMapper = flags[4] & 1;
	layout->luigi = true;
	uint8_t* const words = calloc(INTV_LTO_WORDS, 2);
	if (!words) {
		return "there's no memory for it";
	}
	// The blocks: each its type, its payload's length (2 bytes, low first) and the CRC of those three
	// bytes; then with a payload, its CRC (4 bytes, low first) and the payload. A type of $FF alone ends
	// them, as does the file's end.
	const char* fault = NULL;
	bool mapped = false;
	uint32_t top = 0;
	size_t at = header;
	while (!fault && at < size && data[at] != LUIGI_END) {
		if (size - at < 4) {
			fault = "it's cut short";
			break;
		}
		if (luigiCrc8(data + at, 3) != data[at + 3]) {
			fault = "a block's CRC doesn't match";
			break;
		}
		unsigned const type = data[at];
		size_t const length = data[at + 1] | data[at + 2] << 8;
		at += 4;
		if (type == LUIGI_SCRAMBLE) {
			fault = "it's scrambled for one LTO Flash, and plays only on that cartridge";
			break;
		}
		if (length && size - at < length + 4) {
			fault = "it's cut short";
			break;
		}
		const uint8_t* const payload = data + at + 4;
		uint32_t const crc = length ? (uint32_t) data[at] | data[at + 1] << 8 | data[at + 2] << 16 | (uint32_t) data[at + 3] << 24 : 0;
		if (length && luigiCrc32(payload, length) != crc) {
			fault = "a block's CRC doesn't match";
		} else if (type == LUIGI_MAP) {
			fault = luigiMap(payload, length, layout);
			mapped = true;
		} else if (type == LUIGI_HUNK) {
			fault = luigiHunk(payload, length, words, &top);
		} else if (type != LUIGI_METADATA) {
			// (The metadata's names and credits aren't needed: what the game needs is in the header)
			fault = "it has a block of an unknown type";
		}
		at += length ? length + 4 : 0;
	}
	if (!fault && !mapped) {
		fault = "it has no memory map";
	}
	if (fault) {
		free(words);
		return fault;
	}
	*rom = words;
	*romSize = (size_t) top * 2;
	return NULL;
}

const char* intvLuigiFault(const uint8_t* data, size_t size) {
	if (!isLuigi(data, size)) {
		return NULL;
	}
	struct IntvLayout layout;
	uint8_t* rom;
	size_t romSize;
	const char* const fault = luigiRead(data, size, &layout, &rom, &romSize);
	free(rom);
	return fault;
}

bool intvLayoutFor(const uint8_t* data, size_t size, struct IntvLayout* layout, uint8_t** rom, size_t* romSize) {
	memset(layout, 0, sizeof(*layout));
	*rom = NULL;
	*romSize = 0;
	if (isLuigi(data, size)) {
		return !luigiRead(data, size, layout, rom, romSize);
	}
	// A .rom: $A8 (the Intellicart's; $41 for the Cuttle Cart 3), the segment count and its complement;
	// then each segment's first and last 256-word pages, its words (big-endian) and a CRC-16; then the
	// enable tables and their CRC-16
	if (size >= 3 && (data[0] == 0xA8 || data[0] == 0x41) && data[1] && data[1] == (uint8_t) ~data[2]) {
		size_t at = 3;
		uint8_t* words = malloc(0x20000);
		size_t used = 0;
		if (!words) {
			return false;
		}
		for (int s = 0; s < data[1] && s < 16; s++) {
			if (at + 2 > size) {
				free(words);
				return false;
			}
			unsigned const first = data[at], last = data[at + 1];
			at += 2;
			if (last < first) {
				free(words);
				return false;
			}
			size_t const count = (last - first + 1u) * 256u;
			// The segments together fill at most the Intellicart's 64K words (the buffer), and each fits
			// a segment's 16-bit count of words; a file whose segments don't is refused
			if (count > 0xFFFF || used + count > 0x10000 || at + count * 2 + 2 > size) {
				free(words);
				return false;
			}
			memcpy(words + used * 2, data + at, count * 2);
			layout->segment[layout->segments++] = (struct IntvSegment) { (uint16_t) (first * 256), (uint16_t) count, 0 };
			used += count;
			at += count * 2 + 2;
		}
		// The access table, a nibble for each 2K words (bit 0 reads, bit 1 writes, bit 2 8 bits wide for
		// jzIntv, bit 3 bank-switched; the 2Ks at $x000 in the low nibbles), then the fine table, a byte
		// for each 2K words with the first and last of its 256-word pages that answer (the 2Ks at $x000
		// first, then those at $x800)
		layout->intellicart = true;
		if (at + 48 <= size) {
			const uint8_t* const access = data + at;
			const uint8_t* const fine = data + at + 16;
			for (unsigned w = 0; w < 32; w++) {
				unsigned const bits = (access[w >> 1] >> (w & 1) * 4) & 15;
				unsigned const pages = fine[(w & 1) * 16 + (w >> 1)];
				for (unsigned p = (pages >> 4) & 7; p <= (pages & 7); p++) {
					layout->icartPage[w * 8 + p] = (uint8_t) (bits & 7);
				}
				if (bits & 8) {
					layout->icartBanked |= 1u << w;
				}
			}
			// Tags after the tables (jzIntv's .rom metadata): each a length (its first byte's top two bits
			// say how many more bytes it takes), a type, the body and a CRC-16; a 0 ends them. The game
			// attributes' (type 6) fourth and fifth bytes give the JLP board's mode and flash.
			size_t tag = at + 50;
			while (tag < size && data[tag]) {
				unsigned const more = data[tag] >> 6;
				size_t length = data[tag] & 0x3F;
				for (unsigned b = 0; b < more && tag + 1 + b < size; b++) {
					length |= (size_t) data[tag + 1 + b] << (6 + 8 * b);
				}
				size_t const type = tag + 1 + more;
				if (type >= size || length > size - type - 1) {
					break;
				}
				const uint8_t* const body = data + type + 1;
				if (data[type] == 6 && length >= 1) {
					// Byte 0's bits 3-2 the Intellivoice's code: 2 for a game that needs it (1 for one it adds
					// to, 3 for one it breaks). Its top two bits are the ECS's the same way, but aren't taken:
					// homebrew that plays without the ECS often says it needs it
					layout->voice = (body[0] >> 2 & 3) == 2;
					// Bits 1-0 the Keyboard Component's, and byte 1's bits 3-2 the TutorVision's, the same way
					layout->kcNeeded = (body[0] & 3) == 2;
					layout->tutor = length >= 2 && (body[1] >> 2 & 3) == 2;
				}
				if (data[type] == 6 && length >= 4) {
					// Byte 3: the JLP board's mode in its top two bits, then the LTO Flash's mapper
					layout->ltoMapper = body[3] >> 5 & 1;
					layout->jlp = body[3] >> 6;
					layout->jlpFlash = length >= 5 ? (uint16_t) ((body[3] & 3) << 8 | body[4]) : 0;
					if ((layout->jlp == INTV_JLP_OFF_FLASH || layout->jlp == INTV_JLP_ON_FLASH) && !layout->jlpFlash) {
						layout->jlp = INTV_JLP_ON;
					}
				}
				tag = type + 1 + length + 2;
			}
		} else {
			// Without its tables, its segments are read where they load
			for (int s = 0; s < layout->segments; s++) {
				for (unsigned p = 0; p < layout->segment[s].words / 256u; p++) {
					layout->icartPage[(layout->segment[s].address >> 8) + p] = INTV_ICART_READ;
				}
			}
		}
		*rom = words;
		*romSize = used * 2;
		return layout->segments > 0;
	}
	// Raw dumps up to 64K words, or those known to switch pages up to 16 pages of every 4K words
	if (size < 2 || size > 16 * 16 * 0x2000) {
		return false;
	}
	size_t const words = size / 2;
	uint32_t const crc = (uint32_t) crc32(0, data, (uInt) size);
	bool known = false;
	for (size_t k = 0; k < intvKnownCount + intvTwinCount && !known; k++) {
		const struct IntvKnown* entry = k < intvKnownCount ? &intvKnownList[k] : &intvTwinList[k - intvKnownCount];
		if (entry->crc == crc && entry->segments <= INTV_SEGMENTS) {
			layout->segments = entry->segments;
			memcpy(layout->segment, entry->segment, sizeof(entry->segment[0]) * (size_t) entry->segments);
			layout->ecs = entry->ecs;
			layout->synth = entry->synth;
			layout->voice = entry->voice;
			layout->jlp = entry->jlp;
			layout->jlpFlash = entry->jlpFlash;
			if (entry->ramWords) {
				// 8 bits wide through a 2K-word window (MAME's boards), or as the twin .rom of a raw dump
				// has it
				layout->ramAddress = entry->ramAddress;
				layout->ramSpan = entry->ramSpan;
				layout->ramWords = entry->ramWords;
				layout->ramBits = entry->ramBits;
			}
			known = true;
		}
	}
	if (!known && size > 0x20000) {
		return false;
	}
	if (!known) {
		guessLayout(data, words, layout);
	}
	*rom = malloc(size);
	if (!*rom) {
		return false;
	}
	memcpy(*rom, data, size);
	*romSize = words * 2;
	return true;
}

// --- A raw dump's .cfg ---
//
// As the Intellicart's manual gives the file: [mapping] lines "$aaaa - $bbbb = $cccc" load the dump's words
// $aaaa to $bbbb (offsets in it) into the Intellicart's memory from $cccc, and have the map read them there;
// [preload] the same without reading them; [memattr] lines "$aaaa - $bbbb = RAM" have the map read and
// write $aaaa to $bbbb; [bankswitch] lines "$aaaa - $bbbb" bank-switch them, and read them. Numbers are
// hex, and ";" starts a comment. jzIntv's additions: "PAGE n" after a mapping for ROM switched the ECS's
// way, "RAM 8" or "RAM 16" for RAM's width, "WOM" for memory only written, and [vars] lines "name = value"
// (decimal) for what the game needs: ecs (anything but 0 needs it, as as1600 reads it) or ecs_compat (3
// needs it), voice_compat (3 needs the Intellivoice), jlp or jlp_accel (the JLP board's mode, 0-3),
// jlp_flash (its sectors), lto_mapper (1 for the LTO Flash's mapper), tv_compat (3 needs the
// TutorVision) and kc_compat (3 needs the Keyboard Component).

enum { CFG_NONE, CFG_MAPPING, CFG_PRELOAD, CFG_MEMATTR, CFG_BANKSWITCH, CFG_VARS };

static const char* cfgSpace(const char* p, const char* end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) {
		p++;
	}
	return p;
}

// A number (hex unless decimal is asked for; "$" or "0x" before it make it hex) after any spaces
static bool cfgNumber(const char** at, const char* end, bool decimal, unsigned long* value) {
	const char* p = cfgSpace(*at, end);
	unsigned base = decimal ? 10 : 16;
	if (p < end && *p == '$') {
		p++;
		base = 16;
	} else if (end - p > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		p += 2;
		base = 16;
	}
	unsigned long n = 0;
	int digits = 0;
	for (; p < end; p++, digits++) {
		int const c = *p;
		unsigned const d = c >= '0' && c <= '9' ? (unsigned) (c - '0')
			: c >= 'a' && c <= 'f' ? (unsigned) (c - 'a' + 10)
			: c >= 'A' && c <= 'F' ? (unsigned) (c - 'A' + 10)
			: 99;
		if (d >= base) {
			break;
		}
		n = n * base + d;
		if (n > 0xFFFFFF) {
			return false;
		}
	}
	*at = p;
	*value = n;
	return digits > 0;
}

static bool cfgChar(const char** at, const char* end, char c) {
	const char* const p = cfgSpace(*at, end);
	if (p < end && *p == c) {
		*at = p + 1;
		return true;
	}
	return false;
}

// A word (any case) after any spaces
static bool cfgWord(const char** at, const char* end, const char* word) {
	const char* const p = cfgSpace(*at, end);
	size_t const n = strlen(word);
	if ((size_t) (end - p) < n || strncasecmp(p, word, n)) {
		return false;
	}
	if (p + n < end && (isalnum((unsigned char) p[n]) || p[n] == '_')) {
		return false;
	}
	*at = p + n;
	return true;
}

// "RAM 8", "RAM 16", "WOM 8", "WOM 16" or "ROM" as attributes; 0 for none of them
static uint8_t cfgAttributes(const char** at, const char* end) {
	uint8_t attributes = 0;
	if (cfgWord(at, end, "RAM")) {
		attributes = INTV_ICART_READ | INTV_ICART_WRITE;
	} else if (cfgWord(at, end, "WOM")) {
		attributes = INTV_ICART_WRITE;
	} else if (cfgWord(at, end, "ROM")) {
		return INTV_ICART_READ;
	} else {
		return 0;
	}
	const char* p = *at;
	unsigned long bits = 16;
	if (cfgNumber(&p, end, true, &bits)) {
		*at = p;
	}
	return (uint8_t) (attributes | (bits == 8 ? INTV_ICART_NARROW : 0));
}

static void cfgMark(struct IntvLayout* layout, unsigned long first, unsigned long last, uint8_t attributes) {
	for (unsigned long page = first >> 8; page <= (last >> 8) && page < 256; page++) {
		layout->icartPage[page] |= attributes;
	}
}

bool intvLayoutFromCfg(const uint8_t* data, size_t size, const char* cfg, size_t cfgSize, struct IntvLayout* layout, uint8_t** rom,
	size_t* romSize) {
	// A LUIGI file holds its own layout, whatever's beside it
	if (isLuigi(data, size)) {
		return intvLayoutFor(data, size, layout, rom, romSize);
	}
	memset(layout, 0, sizeof(*layout));
	*rom = NULL;
	*romSize = 0;
	size_t const words = size / 2;
	// The words as the segments take them, in the order the file gives them
	uint8_t* out = NULL;
	size_t used = 0;
	int section = CFG_NONE;
	long jlp = -1, jlpFlash = -1;
	bool ok = true;
	for (const char* line = cfg; ok && line < cfg + cfgSize;) {
		const char* end = memchr(line, '\n', (size_t) (cfg + cfgSize - line));
		const char* const next = end ? end + 1 : cfg + cfgSize;
		end = end ? end : cfg + cfgSize;
		const char* const comment = memchr(line, ';', (size_t) (end - line));
		end = comment ? comment : end;
		const char* p = cfgSpace(line, end);
		line = next;
		if (p == end) {
			continue;
		}
		if (*p == '[') {
			const char* const close = memchr(p, ']', (size_t) (end - p));
			size_t const n = close ? (size_t) (close - p + 1) : 0;
			section = n == 9 && !strncasecmp(p, "[mapping]", n) ? CFG_MAPPING
				: n == 9 && !strncasecmp(p, "[preload]", n) ? CFG_PRELOAD
				: n == 9 && !strncasecmp(p, "[memattr]", n) ? CFG_MEMATTR
				: n == 12 && !strncasecmp(p, "[bankswitch]", n) ? CFG_BANKSWITCH
				: n == 6 && !strncasecmp(p, "[vars]", n) ? CFG_VARS
				: CFG_NONE;
			continue;
		}
		if (section == CFG_VARS) {
			static const char* const names[] = { "ecs", "ecs_compat", "voice_compat", "jlp", "jlp_accel", "jlp_flash", "lto_mapper",
				"tv_compat", "kc_compat" };
			for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
				const char* q = p;
				unsigned long value = 0;
				if (!cfgWord(&q, end, names[i]) || !cfgChar(&q, end, '=') || !cfgNumber(&q, end, true, &value)) {
					continue;
				}
				if (i == 0) {
					// as1600's ecs: 0 tolerates the ECS, anything else needs it
					layout->ecs = value != 0;
				} else if (i == 1) {
					layout->ecs = value == 3;
				} else if (i == 2) {
					layout->voice = value == 3;
				} else if (i == 3 || i == 4) {
					jlp = (long) value;
				} else if (i == 5) {
					jlpFlash = (long) value;
				} else if (i == 6) {
					layout->ltoMapper = value != 0;
				} else if (i == 7) {
					layout->tutor = value == 3;
				} else {
					layout->kcNeeded = value == 3;
				}
			}
			continue;
		}
		if (section == CFG_NONE) {
			continue;
		}
		unsigned long first = 0, last = 0, to = 0;
		if (!cfgNumber(&p, end, false, &first) || !cfgChar(&p, end, '-') || !cfgNumber(&p, end, false, &last) || last < first ||
			last > 0xFFFF) {
			continue;
		}
		if (section == CFG_BANKSWITCH) {
			for (unsigned long k = first >> 11; k <= last >> 11; k++) {
				layout->icartBanked |= 1u << k;
			}
			cfgMark(layout, first, last, INTV_ICART_READ);
			continue;
		}
		if (!cfgChar(&p, end, '=')) {
			continue;
		}
		if (section == CFG_MEMATTR) {
			// Switched RAM (a PAGE after it) isn't taken
			uint8_t const attributes = cfgAttributes(&p, end);
			const char* q = p;
			if (!cfgWord(&q, end, "PAGE")) {
				cfgMark(layout, first, last, attributes);
			}
			continue;
		}
		// [mapping] and [preload]: the dump's words first to last, loaded from to
		if (!cfgNumber(&p, end, false, &to) || last >= words || to + (last - first) > 0xFFFF) {
			continue;
		}
		unsigned long page = 0;
		const char* q = p;
		bool const paged = section == CFG_MAPPING && cfgWord(&q, end, "PAGE") && cfgNumber(&q, end, false, &page) && page < 16;
		uint8_t attributes = section == CFG_MAPPING && !paged ? INTV_ICART_READ : 0;
		if (section == CFG_MAPPING && !paged) {
			uint8_t const given = cfgAttributes(&p, end);
			attributes = given ? given : attributes;
		}
		unsigned long const count = last - first + 1;
		uint8_t* const grown = realloc(out, (used + count) * 2);
		if (!grown || used + count > 0x100000) {
			free(grown);
			out = NULL;
			ok = false;
			break;
		}
		out = grown;
		memcpy(out + used * 2, data + first * 2, count * 2);
		used += count;
		// Segments of at most 32K words, as their counts are 16 bits
		for (unsigned long done = 0; done < count && ok; done += 0x8000) {
			if (layout->segments == INTV_SEGMENTS) {
				ok = false;
				break;
			}
			unsigned long const part = count - done < 0x8000 ? count - done : 0x8000;
			layout->segment[layout->segments++] = (struct IntvSegment) { (uint16_t) (to + done), (uint16_t) part,
				(uint8_t) (paged ? page + 1 : 0) };
		}
		cfgMark(layout, to, to + count - 1, attributes);
	}
	if (!ok || !layout->segments) {
		free(out);
		memset(layout, 0, sizeof(*layout));
		return false;
	}
	if (jlp > 0 && jlp <= INTV_JLP_ON_FLASH) {
		layout->jlp = (uint8_t) jlp;
		if (jlp >= INTV_JLP_OFF_FLASH) {
			// Four sectors when it gives none; none at all is no flash
			layout->jlpFlash = (uint16_t) (jlpFlash < 0 ? 4 : jlpFlash > 1023 ? 1023 : jlpFlash);
			if (!layout->jlpFlash) {
				layout->jlp = INTV_JLP_ON;
			}
		}
	}
	layout->intellicart = true;
	*rom = out;
	*romSize = used * 2;
	return true;
}

// The bus's view of the pages the Intellicart answers straight, from its memory
static void icartMirror(struct Intv* v) {
	for (unsigned page = 0; page < 256; page++) {
		if (icartMirrored(v, page)) {
			memcpy(v->rom + page * 256, v->icart + page * 256, 256 * sizeof(uint16_t));
		}
	}
}

// A switched page of 4K words, taken from the block (all ones) the first time it's wanted
static void pageFor(struct Intv* v, unsigned region, unsigned page, size_t* used) {
	if (!v->page[region][page]) {
		v->page[region][page] = v->pages + *used * 0x1000;
		for (int i = 0; i < 0x1000; i++) {
			v->page[region][page][i] = 0xFFFF;
		}
		++*used;
		v->switched |= (uint16_t) (1u << region);
	}
}

// A word of the cartridge into the LTO Flash's memory: where it loads, or for ROM switched the ECS's way
// in a 4K of its own above the first 64K words, one for each page as it comes (bin_to_loc's way, in
// jzIntv: the page table then shows it, and page 0 is in the map from reset)
static void ltoLoadWord(struct Intv* v, uint16_t a, uint8_t page, uint16_t word) {
	struct IntvLto* const lto = v->lto;
	if (!page) {
		lto->ram[a] = word;
		return;
	}
	unsigned const region = a >> 12, p = (page - 1u) & 15;
	if (!lto->pageMap[region][p]) {
		unsigned used = 0;
		for (unsigned i = 0; i < 256; i++) {
			used += lto->pageMap[i >> 4][i & 15] != 0;
		}
		if (0x10 + used > 0x7F) {
			return;
		}
		lto->pageMap[region][p] = (uint8_t) (0x10 + used);
		for (unsigned i = 0; i < 0x1000; i++) {
			lto->ram[(0x10 + used) << 12 | i] = 0xFFFF;
		}
		lto->pageAttributes[region][p] = INTV_LTO_READ | INTV_LTO_SWITCH;
	}
	lto->ram[(uint32_t) lto->pageMap[region][p] << 12 | (a & 0xFFF)] = word;
}

// The LTO Flash's map from the cartridge's attributes: each page that answers shows its own page of the
// first 64K words; a 4K with switched pages shows its page 0 from reset, and switching to a page it
// hasn't makes it read nothing
static void ltoLayout(struct Intv* v) {
	struct IntvLto* const lto = v->lto;
	for (unsigned page = 0; page < 256; page++) {
		uint8_t const attributes = (uint8_t) ((v->layout.icartPage[page] & 7) |
			(v->layout.icartBanked >> (page >> 3) & 1 ? INTV_LTO_SWITCH : 0));
		for (int copy = 0; copy < 2; copy++) {
			lto->attributes[copy][page] = attributes;
			lto->map[copy][page] = attributes & (INTV_LTO_READ | INTV_LTO_WRITE) ? (uint16_t) page : 0;
		}
	}
	for (unsigned region = 1; region < 16; region++) {
		bool any = false;
		for (unsigned p = 0; p < 16; p++) {
			any = any || lto->pageMap[region][p];
		}
		for (unsigned p = 0; any && p < 16; p++) {
			if (!lto->pageMap[region][p]) {
				lto->pageAttributes[region][p] = INTV_LTO_SWITCH;
			}
		}
		if (lto->pageMap[region][0]) {
			for (unsigned i = region == 4 ? 8 : 0; i < 16; i++) {
				for (int copy = 0; copy < 2; copy++) {
					lto->map[copy][region << 4 | i] = (uint16_t) (lto->pageMap[region][0] << 4 | i);
					lto->attributes[copy][region << 4 | i] = lto->pageAttributes[region][0] & (uint8_t) ~INTV_LTO_SWITCH;
				}
			}
		}
	}
	// Every 2K goes the slow way, the map changing as the program likes
	v->cartSlow = 0xFFFFFFFFu;
}

// A LUIGI file's memory and map, as it gives them, both copies of the map the same
static void luigiLayout(struct Intv* v, const uint8_t* rom, size_t size) {
	struct IntvLto* const lto = v->lto;
	for (size_t i = 0; i < size / 2 && i < INTV_LTO_WORDS; i++) {
		lto->ram[i] = (uint16_t) (rom[i * 2] << 8 | rom[i * 2 + 1]);
	}
	for (int copy = 0; copy < 2; copy++) {
		memcpy(lto->map[copy], v->layout.ltoMap, sizeof(lto->map[copy]));
		memcpy(lto->attributes[copy], v->layout.ltoAttributes, sizeof(lto->attributes[copy]));
	}
	memcpy(lto->pageMap, v->layout.ltoPageMap, sizeof(lto->pageMap));
	memcpy(lto->pageAttributes, v->layout.ltoPageAttributes, sizeof(lto->pageAttributes));
	// Every 2K goes the slow way, the map changing as the program likes
	v->cartSlow = 0xFFFFFFFFu;
}

bool intvLoad(struct Intv* v, const uint8_t* exec, const uint8_t* grom, const uint8_t* rom, size_t size, const struct IntvLayout* layout,
	const uint8_t* ecs, const uint8_t* voice) {
	memset(&v->m, 0, sizeof(v->m));
	// The Keyboard Component's put around it afterwards (intvLoadKc)
	intvKcTapeEject(v);
	free(v->kc);
	v->kc = NULL;
	free(v->kcPicture);
	v->kcPicture = NULL;
	// The console's EXEC: the Intellivision II's words at $0400 come before its 4K, the TutorVision's
	// at $2000 after it
	if (v->console > INTV_CONSOLE_TUTOR) {
		v->console = INTV_CONSOLE_INTV;
	}
	const uint8_t* const main = exec + (v->console == INTV_CONSOLE_INTV2 ? 0x200 : 0);
	for (int i = 0; i < 0x1000; i++) {
		v->exec[i] = (uint16_t) (main[i * 2] << 8 | main[i * 2 + 1]);
	}
	memcpy(v->grom, grom, INTV_GROM_SIZE);
	// $0360-$04FF: the TutorVision's RAM, or on the Intellivision II what its RA-3-9600A reads there
	// (jzIntv's notes, from one: a pattern of 8 words over again; writes go nowhere) and its EXEC's 256
	// words
	free(v->low);
	v->low = NULL;
	v->lowRam = false;
	if (v->console != INTV_CONSOLE_INTV) {
		v->low = calloc(0x1A0, sizeof(uint16_t));
		if (!v->low) {
			return false;
		}
		v->lowRam = v->console == INTV_CONSOLE_TUTOR;
	}
	if (v->console == INTV_CONSOLE_INTV2) {
		static const uint16_t pattern[8] = { 0x0204, 0x0255, 0x4104, 0x0020, 0xF460, 0x0080, 0x0120, 0x0404 };
		for (int i = 0; i < 0xA0; i++) {
			v->low[i] = pattern[(0x360 + i) & 7];
		}
		for (int i = 0; i < 0x100; i++) {
			v->low[0xA0 + i] = (uint16_t) (exec[i * 2] << 8 | exec[i * 2 + 1]);
		}
	}
	// GRAM: 64 cards, or more where it's been given more (256 on the TutorVision)
	if (v->console == INTV_CONSOLE_TUTOR) {
		v->gramCards = 256;
	}
	if (v->gramCards != 128 && v->gramCards != 256) {
		v->gramCards = 64;
	}
	free(v->gramMore);
	v->gramMore = NULL;
	v->gram = v->m.gram;
	if (v->gramCards > 64) {
		v->gramMore = calloc((size_t) v->gramCards * 8, 1);
		if (!v->gramMore) {
			return false;
		}
		v->gram = v->gramMore;
	}
	v->gramAddressMask = (uint16_t) (v->gramCards * 8 - 1);
	free(v->rom);
	v->rom = malloc(0x10000 * sizeof(uint16_t));
	if (!v->rom) {
		return false;
	}
	// Where no ROM is, the cartridge port reads all ones
	for (int i = 0; i < 0x10000; i++) {
		v->rom[i] = 0xFFFF;
	}
	memset(v->romPage, 0, sizeof(v->romPage));
	v->layout = *layout;
	if (!v->layout.ramSpan || v->layout.ramWords > 0x1000 || (v->layout.ramWords & (v->layout.ramWords - 1))) {
		v->layout.ramBits = 0;
	}
	if (v->layout.segments > INTV_SEGMENTS) {
		v->layout.segments = INTV_SEGMENTS;
	}
	if (v->layout.jlp > INTV_JLP_ON_FLASH) {
		v->layout.jlp = INTV_JLP_NONE;
	}
	v->ecs = v->layout.ecs && ecs;
	free(v->voiceRom);
	v->voiceRom = NULL;
	if (voice) {
		v->voiceRom = malloc(INTV_VOICE_SIZE);
		if (!v->voiceRom) {
			return false;
		}
		memcpy(v->voiceRom, voice, INTV_VOICE_SIZE);
	}
	v->voice = voice || v->layout.voice;
	// The Intellicart's memory, which its segments load into
	free(v->icart);
	v->icart = NULL;
	v->icartSaved = false;
	v->cartSlow = 0;
	free(v->lto);
	v->lto = NULL;
	if (!v->layout.intellicart && !v->layout.luigi) {
		v->layout.ltoMapper = false;
	}
	if (v->layout.luigi) {
		v->layout.segments = 0;
	}
	if (v->layout.ltoMapper || v->layout.luigi) {
		// The LTO Flash's memory and map (laid out below), in place of the Intellicart's
		v->lto = calloc(1, sizeof(*v->lto));
		if (!v->lto) {
			return false;
		}
	} else if (v->layout.intellicart) {
		v->icart = calloc(0x10000, sizeof(uint16_t));
		if (!v->icart) {
			return false;
		}
		// Its RAM as it comes up, where the segments don't load it (8 bits in an 8-bit page)
		if (v->randomRam) {
			ramFillWords(v->icart, 0x10000, 0xFFFF, RAMFILL_CART);
			for (unsigned a = 0; a < 0x10000; a++) {
				if (v->layout.icartPage[a >> 8] & INTV_ICART_NARROW) v->icart[a] &= 0xFF;
			}
		}
	}
	// Switched ROM: a page for each 4K words a segment or the ECS's ROM puts there
	free(v->pages);
	v->pages = NULL;
	memset(v->page, 0, sizeof(v->page));
	v->switched = 0;
	size_t pages = v->ecs ? 3 : 0;
	for (int s = 0; s < v->layout.segments; s++) {
		const struct IntvSegment* const g = &v->layout.segment[s];
		if (g->page && !v->lto) {
			pages += ((g->address & 0xFFFu) + g->words + 0xFFFu) >> 12;
		}
	}
	if (pages) {
		v->pages = malloc(pages * 0x1000 * sizeof(uint16_t));
		if (!v->pages) {
			return false;
		}
	}
	size_t used = 0;
	size_t at = 0;
	for (int s = 0; s < v->layout.segments; s++) {
		const struct IntvSegment* const g = &v->layout.segment[s];
		for (unsigned i = 0; i < g->words && (at + 1) * 2 <= size; i++, at++) {
			uint16_t const a = (uint16_t) (g->address + i);
			uint16_t const word = (uint16_t) (rom[at * 2] << 8 | rom[at * 2 + 1]);
			if (v->lto) {
				ltoLoadWord(v, a, g->page, word);
			} else if (g->page) {
				pageFor(v, a >> 12, (g->page - 1u) & 15, &used);
				v->page[a >> 12][(g->page - 1u) & 15][a & 0xFFF] = word;
			} else if (v->icart) {
				v->icart[a] = word;
			} else {
				v->rom[a] = word;
				v->romPage[a >> 8] = 1;
			}
		}
	}
	if (v->ecs) {
		// The ECS's ROM: $2000 page 1, $7000 page 0, $E000 page 1
		static const uint8_t where[3][2] = { { 0x2, 1 }, { 0x7, 0 }, { 0xE, 1 } };
		for (int k = 0; k < 3; k++) {
			pageFor(v, where[k][0], where[k][1], &used);
			for (int i = 0; i < 0x1000; i++) {
				v->page[where[k][0]][where[k][1]][i] = (uint16_t) (ecs[k * 0x2000 + i * 2] << 8 | ecs[k * 0x2000 + i * 2 + 1]);
			}
		}
	}
	// The JLP board's flash, erased
	free(v->flash);
	v->flash = NULL;
	v->flashSize = 0;
	if (v->layout.jlp == INTV_JLP_OFF_FLASH || v->layout.jlp == INTV_JLP_ON_FLASH) {
		v->flashSize = (size_t) v->layout.jlpFlash * 8 * JLP_ROW_BYTES;
		v->flash = malloc(v->flashSize);
		if (!v->flash) {
			return false;
		}
		memset(v->flash, 0xFF, v->flashSize);
	}
	if (v->layout.jlp) {
		jlpPower(v);
	}
	// The ECS's cassette, blank, where the saves aren't the JLP board's flash
	free(v->tape);
	v->tape = NULL;
	if (v->ecs && !v->flash) {
		v->tape = calloc(INTV_TAPE_SIZE, 1);
		if (!v->tape) {
			return false;
		}
	}
	// Every RAM undefined as it comes up, if it's chosen to: the scratchpad's 8 bits, the system RAM's
	// 16, GRAM's 8 (as many cards as there are), the cartridge's RAM (as wide as it is), the ECS's 8 bits,
	// the JLP board's RAM (not its registers) and the TutorVision's RAM. The STIC's registers stay clear
	// (a reset clears them here), and the PSGs' as their power on sets them.
	if (v->randomRam) {
		struct IntvMachine* const m = &v->m;
		ramFillBytes(m->ram8, sizeof(m->ram8), 0xFF, RAMFILL_SCRATCH);
		ramFillWords(m->ram16, sizeof(m->ram16) / sizeof(*m->ram16), 0xFFFF, RAMFILL_MAIN);
		ramFillBytes(v->gram, (size_t) v->gramCards * 8, 0xFF, RAMFILL_GRAPHICS);
		if (v->layout.ramBits) {
			uint16_t const mask = v->layout.ramBits == 8 ? 0xFF : 0xFFFF;
			ramFillWords(m->cartRam, sizeof(m->cartRam) / sizeof(*m->cartRam), mask, RAMFILL_EXPANSION);
		}
		if (v->ecs) ramFillBytes(m->ecsRam, sizeof(m->ecsRam), 0xFF, RAMFILL_EXTRA);
		if (v->layout.jlp) ramFillWords(m->jlp + 0x40, 0x1F90 - 0x40, 0xFFFF, RAMFILL_EXTRA2);
		if (v->lowRam) ramFillWords(v->low, 0x1A0, 0xFFFF, RAMFILL_EXTRA3);
	}
	// RAM a raw dump's segments fill (where its .rom twin loads words into its RAM) begins with their words
	for (unsigned i = 0; v->layout.ramBits == 16 && i < v->layout.ramSpan; i++) {
		uint16_t const a = (uint16_t) (v->layout.ramAddress + i);
		if (v->romPage[a >> 8]) {
			v->m.cartRam[i] = v->rom[a];
		}
	}
	if (v->layout.ramBits) {
		unsigned const last = v->layout.ramAddress + v->layout.ramSpan - 1u;
		for (unsigned k = v->layout.ramAddress >> 11; k <= (last > 0xFFFF ? 31 : last >> 11); k++) {
			v->cartSlow |= 1u << k;
		}
	}
	if (v->icart) {
		// The 2Ks that take writes or are switched go the slow way; the bus reads the rest straight, the
		// pages that answer as the Intellicart's memory has them; the bank registers start unswitched
		for (unsigned page = 0; page < 256; page++) {
			if ((v->layout.icartPage[page] & INTV_ICART_WRITE) || (v->layout.icartBanked >> (page >> 3) & 1)) {
				v->cartSlow |= 1u << (page >> 3);
			}
			v->icartSaved = v->icartSaved || (v->layout.icartPage[page] & INTV_ICART_WRITE);
		}
		icartMirror(v);
		for (unsigned i = 0; i < 32; i++) {
			v->m.icartBank[i] = (uint8_t) (i << 3);
		}
	}
	if (v->layout.luigi) {
		luigiLayout(v, rom, size);
	} else if (v->lto) {
		ltoLayout(v);
	}
	// The TutorVision's EXEC at $2000, over any cartridge's there
	if (v->console == INTV_CONSOLE_TUTOR) {
		for (int i = 0; i < 0x1000; i++) {
			v->rom[0x2000 + i] = (uint16_t) (exec[0x2000 + i * 2] << 8 | exec[0x2000 + i * 2 + 1]);
		}
		v->cartSlow &= ~0x30u;
		v->switched &= (uint16_t) ~0x4u;
	}
	// $0400-$04FF on the Intellivision II and the TutorVision: its EXEC's words, or its RAM, over any
	// cartridge's there
	if (v->low) {
		memcpy(v->rom + 0x400, v->low + 0xA0, 0x100 * sizeof(uint16_t));
	}
	// The STIC's and GRAM's aliases: not on the TutorVision (jzIntv's notes), nor GRAM's with the ECS;
	// the 2Ks with the STIC's go the slow way, for the mode register's
	v->sticAliases = v->console != INTV_CONSOLE_TUTOR;
	v->gramAliases = v->sticAliases && !v->ecs;
	if (v->sticAliases) {
		v->cartSlow |= 1u << 8 | 1u << 16 | 1u << 24;
	}
	intvReset(v);
	return true;
}

void intvUnload(struct Intv* v) {
	free(v->rom);
	v->rom = NULL;
	free(v->pages);
	v->pages = NULL;
	memset(v->page, 0, sizeof(v->page));
	v->switched = 0;
	free(v->flash);
	v->flash = NULL;
	v->flashSize = 0;
	free(v->voiceRom);
	v->voiceRom = NULL;
	free(v->icart);
	v->icart = NULL;
	v->icartSaved = false;
	v->cartSlow = 0;
	free(v->tape);
	v->tape = NULL;
	intvKcTapeEject(v);
	free(v->kc);
	v->kc = NULL;
	free(v->kcPicture);
	v->kcPicture = NULL;
	free(v->low);
	v->low = NULL;
	v->lowRam = false;
	free(v->gramMore);
	v->gramMore = NULL;
	v->gram = v->m.gram;
	free(v->lto);
	v->lto = NULL;
	free(v->link);
	v->link = NULL;
}

// After the machine: the Intellicart's memory where it takes writes, the LTO Flash's, the TutorVision's
// RAM at $0360-$04FF, GRAM where there's more than 64 cards of it and Emu-Link's files; then the
// Keyboard Component's, under a tag of its own so neither takes the other's
static size_t icartStateSize(const struct Intv* v) {
	return v->icartSaved ? 0x10000 * sizeof(uint16_t) : 0;
}

static size_t moreStateSize(const struct Intv* v) {
	return icartStateSize(v) + (v->lto ? sizeof(*v->lto) : 0) + (v->lowRam ? 0x1A0 * sizeof(uint16_t) : 0) +
		(v->gramMore ? (size_t) v->gramCards * 8 : 0) + (v->link ? sizeof(*v->link) : 0);
}

size_t intvStateSize(const struct Intv* v) {
	return 8 + sizeof(struct IntvMachine) + moreStateSize(v) + (v->kc ? sizeof(struct IntvKcState) : 0);
}

void intvSave(const struct Intv* v, void* data) {
	uint8_t* p = data;
	memcpy(p, v->kc ? "ARQINTVK" : "ARQINTV3", 8);
	memcpy(p + 8, &v->m, sizeof(v->m));
	p += 8 + sizeof(v->m);
	if (v->icartSaved) {
		memcpy(p, v->icart, 0x10000 * sizeof(uint16_t));
		p += 0x10000 * sizeof(uint16_t);
	}
	if (v->lto) {
		memcpy(p, v->lto, sizeof(*v->lto));
		p += sizeof(*v->lto);
	}
	if (v->lowRam) {
		memcpy(p, v->low, 0x1A0 * sizeof(uint16_t));
		p += 0x1A0 * sizeof(uint16_t);
	}
	if (v->gramMore) {
		memcpy(p, v->gramMore, (size_t) v->gramCards * 8);
		p += (size_t) v->gramCards * 8;
	}
	if (v->link) {
		memcpy(p, v->link, sizeof(*v->link));
		p += sizeof(*v->link);
	}
	if (v->kc) {
		memcpy(p, &v->kc->s, sizeof(v->kc->s));
	}
}

bool intvLoadState(struct Intv* v, const void* data, size_t size) {
	if (size < intvStateSize(v) || memcmp(data, v->kc ? "ARQINTVK" : "ARQINTV3", 8)) {
		return false;
	}
	struct IntvMachine* const m = &v->m;
	const uint8_t* p = (const uint8_t*) data + 8;
	memcpy(m, p, sizeof(*m));
	p += sizeof(*m);
	if (v->icartSaved) {
		memcpy(v->icart, p, 0x10000 * sizeof(uint16_t));
		p += 0x10000 * sizeof(uint16_t);
		icartMirror(v);
	}
	if (v->lto) {
		memcpy(v->lto, p, sizeof(*v->lto));
		p += sizeof(*v->lto);
	}
	if (v->lowRam) {
		memcpy(v->low, p, 0x1A0 * sizeof(uint16_t));
		memcpy(v->rom + 0x400, v->low + 0xA0, 0x100 * sizeof(uint16_t));
		p += 0x1A0 * sizeof(uint16_t);
	}
	if (v->gramMore) {
		memcpy(v->gramMore, p, (size_t) v->gramCards * 8);
		p += (size_t) v->gramCards * 8;
	}
	if (v->link) {
		memcpy(v->link, p, sizeof(*v->link));
		p += sizeof(*v->link);
		intvLinkLoaded(v);
	}
	if (v->kc) {
		memcpy(&v->kc->s, p, sizeof(v->kc->s));
		kcLoaded(v);
	}
	// A state from a file or a netplay host may hold anything: the PSGs' registers and envelopes are
	// brought into their ranges, the Intellivoice's, the pages and the JLP board's settings too (no
	// change to one this core saved)
	intvPsgLoaded(&m->psg);
	intvEcsPsgLoaded(&m->ecsPsg);
	intvVoiceLoaded(&m->voice);
	for (int r = 0; r < 16; r++) {
		m->page[r] &= 15;
	}
	m->jlpOn = v->layout.jlp && m->jlpOn;
	// The CPU's flags are each 0 or 1, and the frame's clock between a few cycles past its start (where
	// an instruction ends) and its end; the sound's counters within a sample, its DC level a sample's
	const struct Timing* const t = v->pal ? &palTiming : v->console == INTV_CONSOLE_TUTOR ? &tutorTiming : &ntscTiming;
	struct Cp1610* const c = &m->cpu;
	c->s &= 1;
	c->z &= 1;
	c->ov &= 1;
	c->c &= 1;
	c->intr &= 1;
	c->sdbd &= 1;
	c->interruptible &= 1;
	c->halted &= 1;
	if (m->cycle < -64 || m->cycle > t->frame) {
		m->cycle = 0;
	}
	m->soundSteps %= INTV_SOUND_DIVIDER / 4;
	if (m->soundSum < -(1 << 24) || m->soundSum > (1 << 24)) {
		m->soundSum = 0;
	}
	m->dcLevel = m->dcLevel < -(32768 << 8) ? -(32768 << 8) : m->dcLevel > (32767 << 8) ? (32767 << 8) : m->dcLevel;
	if (v->layout.jlp) {
		m->jlp[0x23] = v->flash ? JLP_FIRST_ROW : 0;
		m->jlp[0x24] = v->flash ? (uint16_t) (JLP_FIRST_ROW + v->layout.jlpFlash * 8 - 1) : 0;
	}
	intvMutedFrom(v);
	return true;
}

void intvMutedFrom(struct Intv* v) {
	v->heardSum = 0;
	v->heardDcLevel = v->m.dcLevel;
}

// --- Notes ---
//
// 1. The consoles. The Intellivision II's EXEC is MAME's intv2 set (RO-3-9506-010: 256 words for $0400,
//    then the 4K at $1000), mapped as MAME 0.285's intv2 maps it; what $0360-$03FF reads on it (a
//    pattern of 8 words over again, writes going nowhere) is jzIntv's note from one (src/mem/mem.c,
//    mem_make_9600a), which MAME doesn't have. The Sears Super Video Arcade differs only by its EXEC
//    (MAME's intvsrs). The TutorVision isn't in MAME: everything about it is jzIntv 20200712's notes
//    (src/cfg/cfg.c, src/stic/stic.c), which call much of it not yet understood: its EXEC file of 16 KiB
//    (the EXEC, then the WBEXEC for $2000-$2FFF), RAM at $0200-$04FF, 256 cards of GRAM, and its STIC1A:
//    $0022 reading $3FF7, no aliases, foreground/background MOBs reaching all of GRAM, all 160 columns
//    shown, graphics memory open 20 cycles longer, no short bus request, the first fetch 6 cycles later.
//    Its own GROM is taken when given, else the Intellivision's. Nothing here was checked on a
//    TutorVision, nor with its ROMs: none were on hand.
// 2. The STIC's and GRAM's aliases ($4000, $8000, $C000 for its registers; the top 2K of each 16K but
//    the first for GRAM, not with the ECS) and GRAM answering through $3800-$3FFF are jzIntv's
//    (doc/programming/memory_map.txt, src/cfg/cfg.c): writes reach them while they're open, reads of
//    the mode register's aliases select colour stack mode, and what an alias reads is the cartridge's.
//    MAME has none of them; they're kept with the Keyboard Component too (kc.c's note 15).
// 3. GRAM of 128 or 256 cards is jzIntv's --gramsize, a change some have made to their consoles: a card
//    number then reaches that many cards (in colour stack mode and for MOBs; background cards in
//    foreground/background mode still reach only 64).
// 4. The LTO Flash's mapper follows jzIntv's model of the board (src/locutus/locutus.cpp; the .rom tag
//    and .cfg variable from doc/rom_fmt/id_tag.txt), with the cartridge's .rom or .cfg laid out in its
//    memory as jzIntv's own converters do it (rom_to_loc.cpp, bin_to_loc.cpp): each page where it
//    loads, switched ROM above the first 64K words. jzIntv's extended instructions for the board
//    (cp1600/op_exec_ext.c, on whenever its JLP or mapper is) aren't taken: they live in jzIntv's CPU,
//    which a cartridge can't change, and jzIntv's documents don't describe them.
//    Nothing here was checked against an LTO Flash.
// 5. The PAL console's colours are jzIntv's (src/gfx/palette.c, made with Oscar Toledo G.'s help); MAME
//    has no PAL console.
// 6. LUIGI files, the LTO Flash's own, have no document: what's here is read from jzIntv 20200712's
//    reader and the converters that write them (src/locutus/luigi.cpp, locutus.cpp, locutus_types.cpp,
//    crc_calc.hpp; src/util/bin2luigi.cpp, rom2luigi.cpp), no code taken. A file opens with "LTO" and its
//    version (0 or 1); version 0's header is 16 bytes, version 1's 32. Bytes 4 on are feature flags, a
//    bit each from bit 0 of byte 4 (64 in version 0, 128 in 1); version 1 then has a 64-bit serial
//    (bytes 20-27, low first; 0 when it's not for one cartridge) and three zero bytes. The header's last
//    byte is a CRC of the rest of it. The flags: 0-1 the Intellivoice, 2-3 the ECS, 4-5 the
//    Intellivision II, 6-7 the Keyboard Component, each as jzIntv's compatibility levels have it (0
//    incompatible, 1 tolerates, 2 enhanced by, 3 needs); 8-9 non-zero when 10-11 give the TutorVision's
//    the same way; 16-17 the JLP board's mode (0 none, 1 on, 2 off with flash, 3 on with flash), 22-31
//    its flash's sectors; 32 the LTO Flash's mapper; 63 set when the flags were given, not defaulted.
//    Blocks follow: a type byte, the payload's length (2 bytes, low first) and a CRC of those three;
//    then, unless the length is 0, the payload's CRC (4 bytes, low first) and the payload. A type of $FF
//    is one byte alone, and ends the file (anything after it is ignored), as does its end. Type $01 is
//    the memory map, 1280 bytes: the 256 pages of the map's (256 words each) page of memory, 2 bytes
//    each, low first, below $800; their attributes, a byte each (bit 0 read, 1 write, 2 eight bits wide,
//    3 switching; the top 4 bits clear), which the map and its reset copy both start with; then the page
//    table for ECS-style switching, 4K c's page p at entry c * 16 + p, 2 bytes, low first, its 4K of
//    memory in bits 15-4 (below $800; the board keeps 7 bits) and its attributes in bits 3-0. Type $02
//    is a data hunk: where its words go in the 512K words of memory (3 bytes, low first, below $80000),
//    then runs, each led by a byte: $01-$3F for that many words, all but the last a byte each (8 bits);
//    $40-$BF for that less $3F, all but the last 10 bits each, every four of them led by a byte of their
//    top two bits (the first's in bits 7-6), then their low bytes (10 bits); $C0-$FD for that less $BF,
//    2 bytes each, low first (16 bits). The last word of an 8- or 10-bit run is always 2 bytes, low
//    first; $00, $FE and $FF don't lead runs. Memory no hunk fills is 0. Type $03 is the metadata,
//    tagged strings (a tag byte, a length byte, the bytes): name, short name, authors, publisher, dates,
//    licence, description and so on, none of which this core needs. Type $00 is the scrambler's key: the
//    payload after it is scrambled for the LTO Flash with that serial, and jzIntv stops reading there
//    too; it's refused here. The header's CRC and each block's are 8 bits, from 0, shifted right, $98
//    put in for each bit shifted out set; the payload's are 32 bits the same way with $82F63B78
//    (Castagnoli's CRC-32C polynomial, reflected) from 0, not inverted at the end; files jzIntv's
//    converters wrote check out by these. Anything out of range or cut short refuses the file here
//    (jzIntv lets a hunk end a word past the memory), as does a file with no memory map. With the LTO
//    Flash in, reads below $1000 where it doesn't answer give what the console gives without it.
// 7. Power-On Memory's Random (ramfill.h, an idea jzIntv's --rand-mem has too) fills the scratchpad RAM,
//    the system RAM's 16 bits, GRAM (all its cards), a cartridge's RAM at its width, the ECS's RAM, the
//    JLP board's RAM, the TutorVision's RAM, the Intellicart's memory before the game is loaded into it
//    (8 bits in its 8-bit pages) and the Keyboard Component's shared and text RAM. Left out: the STIC's
//    registers (which jzIntv also fills, or sets to all ones without it: a reset clears them here, as
//    before), the PSGs' registers and the CPU's, the Intellicart's bank registers, and the LTO Flash's
//    memory, whose own menu program runs in it before the game and whose leftovers nothing documents.
//    The reset button keeps every RAM, as it did.
// 8. SIN, which GI's manual has only pulse a pin the console leaves unconnected, calls jzIntv's
//    Emu-Link while it's on (emulink.c, whose notes say what's taken from jzIntv): a homebrew
//    program's way to reach the emulator, never the console's. Off, or on with R0 holding neither of
//    its signatures, SIN does nothing but take its 6 cycles, as before.
// 9. A palette file (the Palette option, libretro.c) replaces the 16 colours drawn, not the machine's:
//    its format is jzIntv's (src/gfx/palette.c: #rrggbb or three numbers a line, ; comments), which
//    the core's other consoles share.
// 10. The JLP board's X-registers ($9F90-$9F9F) are from jzIntv 20200712 (src/jlp/jlp.c, which reads
//    and writes them as the CPU's extended registers, src/cp1600/op_exec_ext.c), with no Left Turn
//    Only document on hand. The extended instructions that use them (decoded by jzIntv from MVOI's
//    opcode with bits set above it, when a JLP board or the LTO Flash's mapper is in) aren't modelled:
//    MVOI's opcode stays MVOI here. So the X-registers are 16 words a program writes and reads back,
//    0 from power on, kept by a reset (as the CPU's registers they're not the board's RAM, so Power-On
//    Memory leaves them), answering only while the board does, and saved in states with its words.
// 11. Channel Selection's switches (the PSG's channels, the ECS's PSG's, the Intellivoice) mute only
//    what's heard: the machine's sum and DC level, in its state, always take every channel, and what's
//    heard with any muted is summed and has its DC level followed apart, out of the state, so a state's
//    bytes are the same whatever is muted (netplay between players with different switches stays in
//    step). The muted sound's DC level starts again from the machine's when a state is saved or
//    loaded, so a replay from a state sounds the same; the Intellivoice runs on while muted.
