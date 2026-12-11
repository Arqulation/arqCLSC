/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_STUDIO2_H
#define ARQCLSC_STUDIO2_H

#include "cdp1802/cdp1802.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The RCA Studio II: a CDP1802 running the 2K BIOS (four 512-byte ROMs, the second two holding the
// built-in games a cartridge replaces), 512 bytes of RAM, the CDP1861 putting a bit map from memory on
// the screen by DMA, two ten-key keypads, and a beeper the 1802's Q output switches on.
//
// After RCA's data sheet for the CDP1861C (its timing diagrams, Figs. 2 and 4, and its application
// notes) and RCA's User Manual for the CDP1802 (MPM-201A), with MAME's studio2.cpp and cdp1861.cpp
// (BSD-3-Clause, Curt Coder) read for how the console is wired where they are silent, never for code.
// Time is counted in the 1802's machine cycles of 8 clocks. The clock is the data sheet's 1.76064 MHz,
// which gives its 60 fields a second at 14 cycles a line and 262 lines a field (MAME uses 1.76 MHz; the
// console makes its clock with an oscillator circuit rather than a crystal).
#define S2_CLOCK 1760640
enum { S2_CYCLE = 8, S2_LINE = 14, S2_LINES = 262 };
// The 1861's display window: 64 dots (eight bytes, a dot a clock) by its 128 lines. Each dot is about
// 3.5 times as wide as it is tall on a 4:3 television, so the window shows at about 7:4.
enum { S2_WIDTH = 64, S2_HEIGHT = 128 };
#define S2_ASPECT (7.0 / 4.0)
// A sound sample every 40 clocks (five machine cycles), 44,016 a second
enum { S2_SOUND_TICK = 40 };
// The beeper's tone, Hz (see the notes in studio2.c)
enum { S2_TONE = 300 };
// A keypad's keys, as they're given to the machine: bit n for key n (0-9); held is 1
#define S2_KEY(n) (1u << (n))
enum { S2_KEYS = 0x3FF };
// Colours 0 (black) and 1 (white)
enum { S2_COLORS = 2 };
// Most samples in a frame (a frame may run two cycles past its 262 lines)
enum { S2_SOUND_MAX = (S2_LINE * S2_LINES + 2) * S2_CYCLE / S2_SOUND_TICK + 2 };

// What's saved: everything but the ROMs
struct S2Machine {
	struct Cdp1802 cpu;
	uint8_t ram[0x200];
	// The keypads' latch: the key OUT 2 last chose (its byte's low four bits)
	uint8_t keyLatch;
	// The 1861: its display flip-flop (set by INP 1), its count of the cycles in the line (0-13; it skips
	// 1 when the 1802 isn't in an execute cycle at count 0), the requests it made in the last cycle (bit 0
	// INT, bit 1 DMA-OUT), and the line (0-261, the window 80-207)
	uint8_t display, lineCycle, requests;
	// Always 0 (keeps the layout free of padding)
	uint8_t unused;
	// The beeper's oscillator running (Q set)
	uint8_t tone;
	uint16_t line;
	// Machine cycles since the frame began and frames since power
	int32_t clock;
	uint32_t frame;
	// The oscillator's phase (in units of a clock over S2_TONE, S2_CLOCK to a period), the clocks into the
	// frame the sound has been worked out to and the end of the sample being made, and the sample so far
	// (the tone's level, +1 or -1, times the clocks it held, in units of a clock over S2_TONE)
	int32_t phase;
	int32_t soundPos, soundAt, soundSum;
};

struct S2 {
	struct S2Machine m;
	// The BIOS (0000-07FF: 84932, 84933, 85456, 85457) and a cartridge's bytes for 0400-0FFF (0800-0BFF
	// unused), and what each 512 bytes of the 4K address space reads: 0 nothing, 1 the BIOS, 2 the
	// cartridge, 3 RAM
	uint8_t bios[0x800];
	uint8_t cart[0xC00];
	uint8_t map[8];
	bool hasCart;
	// The two keypads' keys (S2_KEY), A and B
	uint16_t keys[2];
	// The window's picture (colours 0-1) and the frame's sound (stereo pairs, a sample each tick)
	uint8_t picture[S2_WIDTH * S2_HEIGHT];
	int16_t samples[S2_SOUND_MAX * 2];
	int soundFrames;
	// The 1861 has finished its field
	bool fieldDone;
};

double s2Fps(void);
double s2SoundHz(void);
// Whether a cartridge (by its image) is one of MAME's list's
bool s2Knows(const uint8_t* rom, size_t size);
// Takes the BIOS (2K, the four ROMs in order) and a cartridge (NULL or empty for none, which leaves the
// built-in games): up to 1K for 0400, 2K for 0400 and 0C00, or an .ST2 file; both are copied. False if
// the cartridge can't be one.
bool s2Load(struct S2*, const uint8_t* bios, const uint8_t* cart, size_t size);
void s2Unload(struct S2*);
// Power on (RAM and registers cleared), and the CLEAR key
void s2Power(struct S2*);
void s2Reset(struct S2*);
void s2RunFrame(struct S2*);
size_t s2StateSize(void);
void s2SaveState(const struct S2*, uint8_t* out);
bool s2LoadState(struct S2*, const uint8_t* in, size_t size);

#endif
