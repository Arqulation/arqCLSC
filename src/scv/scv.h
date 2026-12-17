/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_SCV_H
#define ARQCLSC_SCV_H

#include "upd1771/upd1771.h"
#include "upd7801/upd7801.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Epoch's Super Cassette Vision (and Yeno's European one): NEC's uPD7801G at 4 MHz, its internal ROM the
// BIOS (4K) and its internal RAM 128 bytes; Epoch's TV-1 video chip with 5K of video RAM at 2000-3403 (its
// registers the last four bytes) and a 1K character ROM; a uPD1771C running its own 512-word program for
// the sound, at 6 MHz; cartridges at 8000-FF7F, some with banks or RAM switched by port C.
//
// Epoch published nothing that's been found. After NEC's uPD7801 data sheet for the CPU; for the video
// chip, David Hunter's probe of a console's TV-1 (its timing, bus and drawing measured: doc/epochtv1.txt
// of his MiSTer core); with MAME's scv driver (BSD-3-Clause, Wilbert Pol) and its cartridges
// (BSD-3-Clause, Fabio Priuli) and software list read for how the rest behaves, never for code. The video
// chip puts out a pixel every 3.5 periods of its 14.318 MHz crystal (4.09 MHz), 260 a line, 263 lines a
// frame (59.83 Hz). The European console's TV-1A hasn't been measured: its 13.4 MHz crystal and 294 lines
// are MAME's guesses.
enum { SCV_LINE = 260, SCV_NTSC_LINES = 263, SCV_PAL_LINES = 294 };
#define SCV_NTSC_CRYSTAL 14318181.0
#define SCV_PAL_CRYSTAL 13400000.0
// The picture: all the video chip draws, 208 pixels from the 23rd after horizontal sync and 232 lines
// from the 16th (black around it), which is columns 19-226 and lines 16-247 of MAME's 256 by 256 of
// tiles and sprites. A pixel is 3:2 (6.14 MHz makes square pixels at 240 lines), so the picture is
// 1.34:1; the European console is taken to be the same.
enum { SCV_WIDTH = 208, SCV_HEIGHT = 232, SCV_FIRST_X = 19, SCV_FIRST_Y = 16 };
#define SCV_ASPECT (SCV_WIDTH * 1.5 / SCV_HEIGHT)
// A hand controller's ways and buttons, as they're given to the machine; held is 1
enum { SCV_UP = 0x01, SCV_DOWN = 0x02, SCV_LEFT = 0x04, SCV_RIGHT = 0x08, SCV_BUTTON1 = 0x10, SCV_BUTTON2 = 0x20 };
// The keypad: bits 0-9 its digits, then Cl and En
enum { SCV_KEY_CL = 0x400, SCV_KEY_EN = 0x800 };
// The palette's colours
enum { SCV_COLORS = 16 };
// Most samples in a frame (two a line)
enum { SCV_SOUND_MAX = 2 * SCV_PAL_LINES };
// The cartridges, as MAME's list has them: ROM of 8K, 16K or 32K (repeated through 8000-FF7F); 32K with
// 8K of RAM at E000-FF7F while PC5 is high; 64K or 128K in banks of 32K by PC5 (and PC6); 128K with 4K of
// RAM at F000-FF7F while PC6 is high; or none in the slot
enum {
	SCV_CART_8K, SCV_CART_16K, SCV_CART_32K, SCV_CART_32K_RAM, SCV_CART_64K, SCV_CART_128K, SCV_CART_128K_RAM,
	SCV_CART_NONE
};

// What's saved: everything but the ROMs
struct ScvMachine {
	struct Upd7801 cpu;
	struct Upd1771 sound;
	// The video RAM (its last four bytes the video chip's registers) and the cartridge's RAM
	uint8_t vram[0x1404];
	uint8_t cartRam[0x2000];
	// Port A's and port C's pins as last driven; the cartridge's bank and whether its RAM is in; whether
	// PC3 holds the sound chip in reset; whether INT2 (vertical blank) is high
	uint8_t portA, portC, bank;
	bool ramOn, soundHeld, vblank;
	// A byte written to 3600 on its way to the sound chip's PA
	bool paPending;
	uint8_t paValue;
	// The video chip's registers as it took them at the start of vertical sync (the modes, the graphics'
	// colours, the split and the text's colours), and the sprites' 512 bytes as it last copied them
	uint8_t regs[4];
	uint8_t sprites[0x200];
	// The states the video chip holds the CPU up for in the instruction running
	uint8_t waits;
	// The CPU's and the sound chip's time in this frame and when the byte reaches PA, in units of 1 / (6
	// MHz times the video crystal's frequency in Hz) seconds, so that a CPU state, a sound cycle and a
	// pixel are each a whole number of them
	int64_t cpuTime, soundTime, paTime;
	// The sound chip's output summed over the sample so far and its cycles; the high-pass filter's last
	// input and output
	int32_t sum, cycles, filterIn, filterOut;
	uint32_t frame;
};

struct Scv {
	struct ScvMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The BIOS (the CPU's internal ROM), the character ROM and the sound chip's program
	uint8_t bios[0x1000];
	uint8_t chr[0x400];
	uint16_t soundProgram[UPD1771_PROGRAM_WORDS];
	// The cartridge (a power of two from 8K, banks of 32K past that) and its kind
	uint8_t* rom;
	uint32_t romSize;
	int cart;
	// Whether the cartridge keeps its RAM on batteries
	bool battery;
	// Whether it's the European console (13.4 MHz crystal, 294 lines)
	bool pal;
	// Whether the video chip is copying the sprites (the CPU can't reach them then)
	bool spritesLocked;
	// The hand controllers (SCV_*: 0 player 1's), the keypad (SCV_KEY_*) and the pause button
	uint8_t pad[2];
	uint16_t keys;
	bool pause;
	// The picture (colours 0-15) and the frame's sound (stereo pairs, two samples a line)
	uint8_t picture[SCV_WIDTH * SCV_HEIGHT];
	// The video chip's sprite line buffer: the next two lines' sprites (colour 0 where there's none), by
	// its own columns, and whether any are there
	uint8_t spriteLines[2][256];
	bool spritesDrawn;
	// The sprites there at each pair of lines (bit n of word n / 64 for sprite n), kept over a frame
	uint64_t spriteDue[128][2];
	// While the chip draws a pair of lines' sprites: when it began (in the frame's time), and its bus
	// cycles whose pattern fetch a CPU access to the video RAM took over
	bool spriteWindow;
	int64_t windowStart;
	uint8_t stolen[256];
	// The bus accesses in the instruction running (to place each in time)
	uint8_t accesses;
	int16_t samples[SCV_SOUND_MAX * 2];
	int soundFrames;
};

// The palette's colours, 0xRRGGBB: MAME's, from voltages measured on the video chip's outputs
extern const uint32_t scvPalette[SCV_COLORS];

double scvFps(bool pal);
double scvSoundHz(bool pal);
// Whether a game (by its ROM, the parts of a split set joined) is one MAME's list has
bool scvKnows(const uint8_t* rom, size_t size);
// False for a ROM that's empty or larger than 128K. A set in two parts is its files in name order, joined
// with nothing between: two of 32K make 64K, as they're loaded; 32K and then 8K (40K) are laid out as MAME
// does, the 8K at E000 in the second bank. The ROM, the BIOS (4K), the character ROM (1K) and the sound
// chip's program (1K, little-endian words) are copied. A NULL ROM (size 0) leaves the slot empty, so the
// console shows its own picture.
bool scvLoad(struct Scv*, const uint8_t* rom, size_t size, const uint8_t* bios, const uint8_t* chr,
	const uint8_t* soundProgram);
void scvUnload(struct Scv*);
void scvPower(struct Scv*, bool pal);
// Whether the cartridge kept its RAM on batteries (three of the 32K cartridges with 8K of RAM): the RAM
// is then the game's save, m.cartRam, 8K
bool scvBattery(const struct Scv*);
void scvReset(struct Scv*);
void scvRunFrame(struct Scv*);
size_t scvStateSize(void);
void scvSaveState(const struct Scv*, uint8_t* out);
bool scvLoadState(struct Scv*, const uint8_t* in, size_t size);

#endif
