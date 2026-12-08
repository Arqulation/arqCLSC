/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "cp1610.h"
#include "ay8910.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Mattel Intellivision: the CP1610 CPU, the STIC (AY-3-8900) drawing the picture and the AY-3-8914
// PSG, with the EXEC and GROM ROMs, and a cartridge.

// The picture: the STIC's 159 by 96 display (each of its rows two scan lines) in a border, one pixel per
// STIC pixel across and one per scan line down
enum {
	INTV_BORDER_X = 8,
	INTV_BORDER_Y = 16,
	INTV_WIDTH = 160 + 2 * INTV_BORDER_X,
	INTV_HEIGHT = 192 + 2 * INTV_BORDER_Y,
};

// NTSC timing: the CPU at the colour burst's 3.579545 MHz over 4, 57 cycles a scan line, 262 lines a frame
#define INTV_CPU_HZ 894886.25
enum { INTV_FRAME_CYCLES = 262 * 57 };
#define INTV_FPS (INTV_CPU_HZ / INTV_FRAME_CYCLES)
// The sound, a sample for every 5 of the PSG's steps (it takes one every 4 CPU cycles)
enum { INTV_SOUND_DIVIDER = 20 };
#define INTV_SOUND_RATE (INTV_CPU_HZ / INTV_SOUND_DIVIDER)
// Room for a frame's samples (747 a frame), with some to spare
enum { INTV_SOUND_MAX = 800 };

enum {
	INTV_EXEC_SIZE = 0x2000, // 4K 16-bit words, big-endian
	INTV_GROM_SIZE = 0x800,  // 2K bytes
};

// A hand controller: the disc's direction (0 for none, else 1 to 16, clockwise from north), and the
// keypad's and side buttons' keys held (INTV_KEY_*)
enum {
	INTV_KEY_1 = 1 << 0, INTV_KEY_2 = 1 << 1, INTV_KEY_3 = 1 << 2,
	INTV_KEY_4 = 1 << 3, INTV_KEY_5 = 1 << 4, INTV_KEY_6 = 1 << 5,
	INTV_KEY_7 = 1 << 6, INTV_KEY_8 = 1 << 7, INTV_KEY_9 = 1 << 8,
	INTV_KEY_CLEAR = 1 << 9, INTV_KEY_0 = 1 << 10, INTV_KEY_ENTER = 1 << 11,
	INTV_KEY_TOP = 1 << 12, INTV_KEY_LEFT = 1 << 13, INTV_KEY_RIGHT = 1 << 14,
};
struct IntvPad {
	uint8_t disc;
	uint16_t keys;
};

// Where a cartridge's ROM goes: up to 16 segments, each a number of words at an address
struct IntvSegment {
	uint16_t address, words;
};
struct IntvLayout {
	struct IntvSegment segment[16];
	int segments;
	// RAM on the cartridge: its address, the words it answers through from there (its own repeated if
	// fewer), its words and its width in bits (8 or 16), or none
	uint16_t ramAddress, ramSpan, ramWords;
	uint8_t ramBits;
};

// What's saved: everything but the ROMs
struct IntvMachine {
	struct Cp1610 cpu;
	struct Ay8910 psg;
	uint16_t ram16[0x160]; // $0200-$035F, BACKTAB its first 240 words
	uint8_t ram8[0xF0];    // $0100-$01EF
	uint8_t gram[0x200];
	uint16_t stic[0x40];
	uint16_t cartRam[0x1000];
	// The frame: cycles since it began (with VBLANK), whether the CPU can reach the STIC and graphics
	// memory (bus copy, early in VBLANK), whether the interrupt is waiting to be taken, whether $0020
	// has been written (the display enabled) and whether this frame's display is on
	int32_t cycle;
	uint8_t busCopy, intrm, handshake, displayOn;
	// Colour stack mode (read $0021) or foreground/background (written)
	uint8_t colorStack;
	// The bus requests still to come this frame (the STIC fetching BACKTAB), and BACKTAB's rows as
	// fetched for the picture
	uint8_t fetchesDone;
	uint16_t backtab[12][20];
	// The sound: the CPU cycles toward the next PSG step, the steps toward the next sample, and the sum
	uint8_t psgCycles, soundSteps;
	int32_t soundSum;
	int32_t dcLevel;
	uint32_t frames;
};

struct Intv {
	struct IntvMachine m;
	uint16_t exec[0x1000];
	uint8_t grom[INTV_GROM_SIZE];
	uint16_t* rom; // the cartridge's 64K words, NULL where none
	uint8_t romPage[256]; // which 256-word pages it fills
	struct IntvLayout layout;
	// Inputs for the frame running: the left and right hand controllers
	struct IntvPad pad[2];
	// The frame drawn: a colour (0-15) per pixel
	uint8_t picture[INTV_WIDTH * INTV_HEIGHT];
	// The frame's sound, stereo pairs (both sides the same)
	int16_t sound[INTV_SOUND_MAX * 2];
	int soundFrames;
	// Channels muted (bit n channel n)
	uint8_t muted;
	// The CPU cycles the PSG has still to step through: it catches up when it's written and at the
	// frame's end, so none between frames
	int32_t psgPending;
};

// The 16 colours as 0xRRGGBB
uint32_t intvColor(int index);

// exec is the EXEC ROM (8 KiB), grom the GROM (2 KiB); rom the cartridge's words (big-endian) laid out
// as layout says
bool intvLoad(struct Intv*, const uint8_t* exec, const uint8_t* grom, const uint8_t* rom, size_t size, const struct IntvLayout* layout);
void intvUnload(struct Intv*);
void intvReset(struct Intv*);
void intvRunFrame(struct Intv*);

size_t intvStateSize(void);
void intvSave(const struct Intv*, void* data);
bool intvLoadState(struct Intv*, const void* data, size_t size);

// A cartridge's layout from its file: a .rom (Intellicart format) holds its own; for a raw dump (.int or
// .bin), the layout known for it by CRC, else the common one (8K words at $5000, then $D000, $F000)
bool intvLayoutFor(const uint8_t* data, size_t size, struct IntvLayout* layout, uint8_t** rom, size_t* romSize);
