/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_ARCADIA_H
#define ARQCLSC_ARCADIA_H

#include "s2650/s2650.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Emerson Arcadia 2001 (and its many clones): a Signetics 2650 running the cartridge, and a 2637
// Universal Video Interface (UVI) making the picture and the sound from 512 bytes of RAM: 16 columns by
// 13 rows of characters (or 26 rows, from the second 256 bytes), four objects of 8 by 8 or 8 by 16, and
// a square wave with noise at eight volumes. The UVI also reads the two controllers' sticks (a pair of
// pots each) and selects the keypads.
//
// After Signetics' preliminary specification of the 2637. Time is counted in clocks of the UVI's PCK
// (3.58 MHz, 3.55 MHz on PAL machines), 227 to a line; the 2650 runs at a quarter of that, three clocks to
// each of its cycles, so a cycle is 12 PCK.
enum { ARC_LINE_PCK = 227, ARC_CYCLE_PCK = 12 };
enum { ARC_LINES_NTSC = 262, ARC_LINES_PAL = 312 };
// The PCK of each standard (its USG's input) and the frame and sample (a line) rates they give
#define ARC_PCK_NTSC 3579545.0
#define ARC_PCK_PAL 3546895.0
// Lines of vertical reset (the 2650's SENSE pin; the pots can be read only then) at the end of each
// frame. The specification doesn't say. The notes written on the copy of it that's been passed around
// measure about 360 of the 2650's cycles in vertical reset and 4,100 between, 19 lines and the other
// 243 less the DMAs' pauses; and games put their 208 lines of characters 17 lines down, leaving as many
// below them (MAME's 46 lines would hide the last row's lower half). The same on PAL machines, whose
// 50 more lines are all picture.
enum { ARC_VRST_LINES = 19 };
// The picture: every line that isn't vertical reset, from 24 clocks left of the character field (128
// clocks wide) to 24 right of it
enum { ARC_WIDTH = 176, ARC_HEIGHT_NTSC = ARC_LINES_NTSC - ARC_VRST_LINES };
enum { ARC_HEIGHT_PAL = ARC_LINES_PAL - ARC_VRST_LINES, ARC_HEIGHT_MAX = ARC_HEIGHT_PAL };
// The controller's keypad, as the bits it's read in (three columns of four keys, then the Palladium's
// fourth column); a key held is 1. Both side buttons are wired to key 2. The Palladium's keypads have
// 16 unlabelled keys, numbered 1 to 16, wired as the Arcadia's 12 (its 10, 11 and 12 the Arcadia's Clear,
// 0 and Enter) and four more, read at 1903 and 1907.
enum {
	ARC_KEY_1 = 0x08, ARC_KEY_4 = 0x04, ARC_KEY_7 = 0x02, ARC_KEY_CLEAR = 0x01,
	ARC_KEY_2 = 0x80, ARC_KEY_5 = 0x40, ARC_KEY_8 = 0x20, ARC_KEY_0 = 0x10,
	ARC_KEY_3 = 0x800, ARC_KEY_6 = 0x400, ARC_KEY_9 = 0x200, ARC_KEY_ENTER = 0x100,
	ARC_KEY_13 = 0x1000, ARC_KEY_14 = 0x2000, ARC_KEY_15 = 0x4000, ARC_KEY_16 = 0x8000,
};
// The console's three buttons (on the Palladium Start, Selector A and Selector B)
enum { ARC_START = 1, ARC_OPTION = 2, ARC_SELECT = 4 };
// The machine: the Emerson Arcadia 2001 and the clones made as it is, or the Palladium Video-Computer-
// Game's group, with its 16-key keypads and cartridge space wherever the UVI isn't (up to 31K)
enum { ARC_EMERSON, ARC_PALLADIUM };
// The picture's 3-bit colours (as the UVI's registers give them): 7 black, 0 white; bit 0 clear is
// blue, bit 1 red, bit 2 green
enum { ARC_COLORS = 8 };
// Most samples in a frame: a line each
enum { ARC_SOUND_MAX = ARC_LINES_PAL + 4 };

// What's saved: everything but the cartridge
struct ArcMachine {
	struct S2650 cpu;
	// The two 256-byte RAMs (1800-18FF and 1A00-1AFF) and the UVI's own 128 bytes (1980-19FF: the eight
	// programmable characters, the first four the objects' shapes, then its registers)
	uint8_t ram[0x200], uvi[0x80];
	// The 2650's time in this frame (PCK) and the frames since power
	int32_t pck;
	uint32_t frame;
	// When the 2650 next stops for the UVI's DMA (from the PCK of the frame, to); none when from is past
	// the frame
	int32_t pauseFrom, pauseTo;
	// What DMA 15 took at the frame's start: the objects' coordinates (vertical, horizontal) and the
	// vertical offset; and what each DMA took: the character row's 16 codes, 18FD and 18FE
	uint8_t objV[4], objH[4], offset;
	uint8_t codes[16], fd, fe;
	// The character display: the line the next row starts on, the row (0-25) the codes are of, and how
	// many lines it is (8 or 16); -1 before the first row
	int32_t rowLine, row, rowHeight;
	// The collision bits (1FC, 1FD), 0 a collision since they were last read
	uint8_t collideChar, collideObject;
	// The pots' multiplexer as the A/D converters have it (1F9's bit 6, 10 lines late), and when a change
	// to it shows (INT32_MAX none)
	uint8_t potSel;
	int32_t potAt;
	// The sound: lines counted, the square wave's level and the noise's shift register
	uint8_t soundCount, tone;
	uint16_t noise;
};

struct Arc {
	struct ArcMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The cartridge (its ROM, at most 16K on the Emerson, 31K on the Palladium), and whether it's mapped
	// as the golf game is (its last 2K at 4000)
	uint8_t* rom;
	uint32_t romSize;
	bool golf;
	// PAL timing (312 lines at 50 Hz) rather than NTSC (262 at 60), and the machine (ARC_EMERSON or
	// ARC_PALLADIUM), set before arcLoad
	bool pal;
	uint8_t model;
	// The controllers' keys (ARC_KEY_*), the console's buttons, and the sticks: each pot's value as the
	// UVI reads it (0-254), the first controller's vertical then horizontal, then the second's
	uint16_t keys[2];
	uint8_t panel;
	uint8_t stick[2][2];
	// The fonts: the 56 characters in the UVI's ROM, and the six-bit codes' blocks in graphics mode
	uint8_t font[0x38][8], blocks[0x40][2];
	// The picture (ARC_WIDTH by the lines of this standard, colours 0-7) and the frame's sound (stereo
	// pairs, a sample each line)
	uint8_t picture[ARC_WIDTH * ARC_HEIGHT_MAX];
	int16_t samples[ARC_SOUND_MAX * 2];
	int soundFrames;
};

// The UVI's 56 characters as drawn here, 8 rows of 8 ('#' lit), the 40 digits, letters and signs from
// 0x10 (also the libretro core's on-screen keypad's letters)
extern const char* const arcGlyphs[0x38][8];

// The lines in a frame, the picture's height, the frame rate and the sound's
int arcLines(const struct Arc*);
int arcHeight(const struct Arc*);
double arcFps(const struct Arc*);
double arcSoundHz(const struct Arc*);
// Whether a game (by its ROM) is one of the Arcadia's, and the machine it was made for (ARC_PALLADIUM for
// the Palladium's own, which won't fit the Emerson's 8K)
bool arcKnows(const uint8_t* rom, size_t size);
unsigned arcModelFor(const uint8_t* rom, size_t size);
// False for a ROM that's empty or larger than the machine takes (16K, or the Palladium's 31K); the ROM
// is copied
bool arcLoad(struct Arc*, const uint8_t* rom, size_t size);
void arcUnload(struct Arc*);
void arcPower(struct Arc*);
void arcReset(struct Arc*);
void arcRunFrame(struct Arc*);
size_t arcStateSize(const struct Arc*);
void arcSaveState(const struct Arc*, uint8_t* out);
bool arcLoadState(struct Arc*, const uint8_t* in, size_t size);

#endif
