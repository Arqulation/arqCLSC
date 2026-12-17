/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_AV_H
#define ARQCLSC_AV_H

#include "cop411.h"
#include "mcs48.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Entex Adventure Vision: an 8048 at 11 MHz running the cartridge (and its own 1K of ROM, while P12
// holds EA low), 1K of RAM in four banks of 256 (P10-P11), a column of 40 red LEDs that a spinning mirror
// sweeps across the player's view, and a COP411L playing the sound on a speaker. The 8048 sends each
// column's 40 bits through five latches: a MOVX read with P25-P27 picking latch 1-5 latches the byte read
// (inverted), and P24 rising puts the five out on the LEDs; P25-P27 all 0 turns them off a little later.
// A MOVX read with P25-P27 = 6 holds the COP411L reset by the byte's bit 0 (0 holds it), which reads
// P24-P27 as its L0-L3 (the sound to play) and puts the speaker out on G0, half as loud with D0 set.
//
// Known from MAME's driver (BSD-3-Clause; Dan Boris, hap): the wiring above, the controller's, the mirror's
// sync pulse on T1 (100 microseconds at the start of each half turn, about 14 a second), and the LEDs'
// going dark 39 microseconds after P25-P27 turn to 0. Time is counted in ticks of the 11 MHz crystal:
// the 8048's machine cycle is 15, and the COP411L's instruction cycle 209 (19 microseconds, as National's
// data sheet gives the 82K and 56 pF of its RC oscillator).
enum { AV_TICK_HZ = 11000000, AV_COP_TICKS = 209 };

// A frame is a quarter of the mirror's half turn (so 56 a second), 13,095 machine cycles; the LEDs are
// drawn in the first, which is shown for all four
enum { AV_FRAME_CYCLES = 13095, AV_FRAME_TICKS = AV_FRAME_CYCLES * 15 };
#define AV_FPS ((double) AV_TICK_HZ / AV_FRAME_TICKS)

// What's drawn: the first 9.6 milliseconds of each half turn, after the sync pulse, in columns of 20
// microseconds (a column of the BIOS's 60 is three), each LED's time lit in each column; and the picture
// made of them, each LED four lines (three lit, one dark between LEDs, as MAME shows them)
enum { AV_COLUMN_TICKS = 220, AV_COLUMNS = 480, AV_LEDS = 40 };
enum { AV_WIDTH = AV_COLUMNS, AV_HEIGHT = AV_LEDS * 4 };

// The sound, a sample each COP411L cycle: 52,632 a second
#define AV_SOUND_HZ ((double) AV_TICK_HZ / AV_COP_TICKS)
enum { AV_SOUND_MAX = AV_FRAME_TICKS / AV_COP_TICKS + 4 };

// The controller's bits (both sides' buttons are wired together): held is 1
enum {
	AV_BUTTON_1 = 1, AV_BUTTON_2 = 2, AV_BUTTON_3 = 4, AV_BUTTON_4 = 8,
	AV_DOWN = 16, AV_UP = 32, AV_RIGHT = 64, AV_LEFT = 128,
};

// What's saved: everything but the ROMs
struct AvMachine {
	struct Mcs48 cpu;
	struct Cop411 cop;
	uint8_t ram[0x400];
	// The 8048's time in this frame, the COP411L's, and the frames since power
	int32_t tick, copTick;
	uint32_t frame;
	// The five latches and the LEDs' bits, top eight first (latch 5's), each byte's bit 7 the highest LED;
	// whether the LEDs are lit, P24 as last written, and when they go dark (a tick of the whole run, -1
	// none)
	uint8_t latch[5], leds[5];
	bool lit, strobe;
	int64_t darkAt;
	// The COP411L held reset
	bool copHeld;
	// The tick of the whole run the display is drawn to, and each LED's time lit in each column
	int64_t drawn;
	uint8_t display[AV_LEDS][AV_COLUMNS];
};

struct Av {
	struct AvMachine m;
	// The 8048's 1K, the COP411L's 512 bytes, the cartridge (4K, smaller ones repeated)
	uint8_t bios[0x400], sound[0x200], cart[0x1000];
	// The controller (AV_* bits)
	uint8_t pad;
	// RAM comes up undefined (ramfill.h) rather than clear: set before avLoad
	bool randomRam;
	// The picture (each pixel's brightness, 0-255) and this frame's sound (stereo pairs)
	uint8_t picture[AV_WIDTH * AV_HEIGHT];
	int16_t samples[AV_SOUND_MAX * 2];
	int soundFrames;
};

// Whether a game (by its ROM) is one of the Adventure Vision's
bool avKnows(const uint8_t* cart, size_t size);
// bios and sound are the 8048's 1K and the COP411L's 512 bytes; false for a cartridge that isn't 4K or
// smaller
bool avLoad(struct Av*, const uint8_t* bios, const uint8_t* sound, const uint8_t* cart, size_t size);
void avPower(struct Av*);
void avReset(struct Av*);
void avRunFrame(struct Av*);
size_t avStateSize(const struct Av*);
void avSaveState(const struct Av*, uint8_t* out);
bool avLoadState(struct Av*, const uint8_t* in, size_t size);

#endif
