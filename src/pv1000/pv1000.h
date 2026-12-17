/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_PV1000_H
#define ARQCLSC_PV1000_H

#include "z80.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Casio PV-1000: a Z80 running the cartridge, 2K of RAM, and NEC's D65010G031 gate array making the
// picture (28 by 24 tiles of 8 by 8 in eight colours, from the cartridge's patterns and 32 of the RAM's)
// and the sound (three square waves), reading the controllers and interrupting the Z80.
//
// Casio published nothing on it. After the hardware notes on the Obscure nesdev wiki (its Casio PV-1000
// pages: measured timings, registers, the picture's fetches, the sound's mixing and filters), with
// MAME's pv1000.cpp (BSD-3-Clause, Wilbert Pol, with plgDavid's and lidnariq's findings) read for how it
// behaves where they are silent, never for code. Time is counted in clocks of the 17.897727 MHz crystal:
// four to a pixel, 288 pixels to a line (1,152 clocks), 262 lines to a frame; the Z80 runs at a fifth of
// it (MAME's; the notes don't give it), 3.58 MHz.
enum { PV_PIXEL = 4, PV_LINE = 288 * PV_PIXEL, PV_LINES = 262, PV_FRAME = PV_LINE * PV_LINES, PV_CPU = 5 };
#define PV_CRYSTAL (315000000.0 / 88.0 * 5.0)
// The sound's dividers count at the crystal over 1,024, and a sample is taken each count
enum { PV_SOUND_TICK = 1024 };
// The picture: the 224 pixels of the tile area by its 192 lines with 10 lines of border above and below
// (26 lines of border are sent each way, most of them hidden on a television)
enum { PV_WIDTH = 224, PV_BORDER = 10, PV_HEIGHT = 192 + 2 * PV_BORDER };
// A controller's buttons, as they're given to the machine; held is 1
enum {
	PV_UP = 0x01, PV_DOWN = 0x02, PV_LEFT = 0x04, PV_RIGHT = 0x08,
	PV_ATTACK1 = 0x10, PV_ATTACK2 = 0x20, PV_SELECT = 0x40, PV_START = 0x80,
};
// Colours 0-7: bit 0 red, bit 1 green, bit 2 blue
enum { PV_COLORS = 8 };
// Most samples in a frame
enum { PV_SOUND_MAX = PV_FRAME / PV_SOUND_TICK + 2 };

// What's saved: everything but the cartridge
struct PvMachine {
	struct Z80 cpu;
	uint8_t ram[0x800];
	// The Z80's time in this frame (crystal clocks) and the frames since power
	int32_t clock;
	uint32_t frame;
	// The gate array's registers: the interrupts enabled ($FC) and asked for (bit 0 the prerender
	// interrupt, bit 1 the matrix scan's), the controllers' rows selected ($FD), the tile map's and
	// pattern RAM's address ($FE), the display's properties ($FF) and the sound's control ($FB)
	uint8_t enable, status, rows, map, display, sound;
	// The three squares: each one's period register (P, 0-63), its count and its output (0 or 1)
	uint8_t period[3], count[3], level[3];
	// When the sound next counts (crystal clocks into the frame), and each output's high-pass filter (its
	// last input and output)
	int32_t soundAt;
	int32_t filterIn[3], filterOut[3];
};

struct Pv {
	struct PvMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The cartridge, mirrored through $0000-$7FFF
	uint8_t* rom;
	uint32_t romSize;
	// The two controllers' buttons (PV_*)
	uint8_t pad[2];
	// The picture (colours 0-7) and the frame's sound (stereo pairs, a sample each count)
	uint8_t picture[PV_WIDTH * PV_HEIGHT];
	int16_t samples[PV_SOUND_MAX * 2];
	int soundFrames;
};

double pvFps(void);
double pvSoundHz(void);
// Whether a game (by its ROM) is one of the PV-1000's
bool pvKnows(const uint8_t* rom, size_t size);
// False for a ROM that's empty or larger than 32K; the ROM is copied
bool pvLoad(struct Pv*, const uint8_t* rom, size_t size);
void pvUnload(struct Pv*);
void pvPower(struct Pv*);
void pvReset(struct Pv*);
void pvRunFrame(struct Pv*);
size_t pvStateSize(void);
void pvSaveState(const struct Pv*, uint8_t* out);
bool pvLoadState(struct Pv*, const uint8_t* in, size_t size);

#endif
