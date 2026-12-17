/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_CHANNELF_H
#define ARQCLSC_CHANNELF_H

#include "f8/f8.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Fairchild Channel F (Video Entertainment System) and its European versions (SABA Videoplay, Luxor,
// ITT, Ingelen): Fairchild's F8 (a 3850 CPU, and two 3851 PSUs holding the 2K BIOS), 2K of video RAM
// holding 128 by 64 pixels of two bits that it writes through its I/O ports and can't read back, and a
// beeper with three tones.
//
// Fairchild published nothing on the console itself. After Fairchild's F8 manuals (for the CPU and its
// ports), the VES wiki's hardware pages and Sean Riddle's notes (the video RAM, the palettes, the tones,
// the cartridges), with MAME's channelf driver (GPL-2.0-or-later: Juergen Buchmueller, Frank Palazzolo,
// Sean Riddle) and its cartridges (BSD-3-Clause, Fabio Priuli) read for how it behaves where they are
// silent, never for code. The video doesn't stop the CPU and can't interrupt it: games time themselves by
// counting, so only the CPU's clock matters to them. It runs at the colour burst over two (1.79 MHz) on the
// American consoles and at 2 MHz on the European ones; the picture's lines are 112 and 128 of its clocks
// long, 264 and 312 to a frame.
enum { CHF_NTSC_LINE = 112, CHF_NTSC_LINES = 264, CHF_PAL_LINE = 128, CHF_PAL_LINES = 312 };
#define CHF_NTSC_CLOCK (3579545.0 / 2.0)
#define CHF_PAL_CLOCK 2000000.0
// The video RAM's 128 by 64; the 102 by 58 of it a television shows, from column 4 and row 4 (MAME's and
// the VES wiki's window; sets differ by a few either way). A row is 4 lines high (5 on PAL)
enum { CHF_COLUMNS = 128, CHF_ROWS = 64, CHF_WIDTH = 102, CHF_HEIGHT = 58, CHF_FIRST_COLUMN = 4, CHF_FIRST_ROW = 4 };
// A hand controller's eight ways, as they're given to the machine; held is 1
enum {
	CHF_RIGHT = 0x01, CHF_LEFT = 0x02, CHF_DOWN = 0x04, CHF_UP = 0x08,
	CHF_TWIST_LEFT = 0x10, CHF_TWIST_RIGHT = 0x20, CHF_PULL = 0x40, CHF_PUSH = 0x80,
};
// The console's four buttons (Time, Hold, Mode, Start: 1 to 4)
enum { CHF_TIME = 0x01, CHF_HOLD = 0x02, CHF_MODE = 0x04, CHF_START = 0x08 };
// The colours the picture holds: black, white, red, green, blue, light grey, light green, light blue
enum { CHF_COLORS = 8 };
// Most samples in a frame (one a line)
enum { CHF_SOUND_MAX = CHF_PAL_LINES };
// The cartridges: ROM alone; ROM with a 2102 (1K by 1 bit of RAM) on its PSU's ports 24 and 25, or 20
// and 21; ROM with a 3853 and 2K of RAM at 2800; the multicarts' banks of 8K (or 4K) chosen by a write
// to 3000-3FFF, with the same RAM. A cartridge that isn't known gets the RAM at 2800 too, as homebrew
// games expect, unless its ROM reaches there. The 4K cartridges, those with RAM at 2800 and those not
// known carry a 3853 SMI, with its timer and interrupt (ports 0C-0F) and its own data counters.
enum { CHF_CART_ROM, CHF_CART_2102_24, CHF_CART_2102_20, CHF_CART_RAM, CHF_CART_MULTI, CHF_CART_MULTI_OLD };
// The 3853 SMI's ports: its interrupt vector's upper and lower bytes, its interrupt control and its timer
enum { CHF_SMI_VECTOR_HIGH = 0x0C, CHF_SMI_VECTOR_LOW = 0x0D, CHF_SMI_CONTROL = 0x0E, CHF_SMI_TIMER = 0x0F };

// What's saved: everything but the cartridge and the BIOS
struct ChfMachine {
	struct F8 cpu;
	// The video RAM, a pixel (0-3) a byte
	uint8_t vram[CHF_COLUMNS * CHF_ROWS];
	// The cartridge's RAM at 2800, and its 2102's bits (a bit a byte)
	uint8_t ram[0x800];
	uint8_t bits[0x400];
	// The output latches of the ports: 0 and 1 (the CPU's), 4 and 5 (the BIOS PSU's)
	uint8_t latch[4];
	// The 2102's: its PSU's port latches, its address as last latched and as used, its read or write, and
	// its data in
	uint8_t ramLatch[2];
	uint16_t ramNext, ramAddress;
	uint8_t ramWrite, ramIn;
	// The multicart's bank (and, on the final one, the half within it)
	uint8_t bank, half;
	// The CPU's time in this frame (its clocks) and the frames since power
	int32_t clock;
	uint32_t frame;
	// The beeper: its tone (port 5's top bits), its level as it decays (16.16), and the lines it's held on
	// after being started whatever the tone
	uint8_t tone;
	int32_t envelope;
	int32_t held;
	// The cartridge's 3853 SMI: its interrupt vector, its interrupt control (bits 1 and 0), its timer (an
	// 8-bit shift register), the timer's prescaler (Φ periods counted to 31), its timer interrupt flip-flop,
	// and two bytes always 0 (so the struct has no padding)
	uint16_t smiVector;
	uint8_t smiControl, smiTimer, smiPrescale, smiTimerInt;
	uint8_t zero[2];
};

struct Chf {
	struct ChfMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The BIOS (two PSUs: 0000-07FF) and the cartridge (from 0800)
	uint8_t bios[0x800];
	uint8_t* rom;
	uint32_t romSize;
	int cart;
	// Whether the cartridge carries a 3853 SMI (see the notes at the end of channelf.c)
	bool smi;
	// Whether it's a European console (2 MHz, 312 lines)
	bool pal;
	// The hand controllers (CHF_*: 0 the right one, which is player 1's, and 1 the left) and the console's
	// buttons
	uint8_t pad[2];
	uint8_t buttons;
	// The picture (colours 0-7) and the frame's sound (stereo pairs, a sample each line)
	uint8_t picture[CHF_WIDTH * CHF_HEIGHT];
	int16_t samples[CHF_SOUND_MAX * 2];
	int soundFrames;
};

double chfFps(bool pal);
double chfSoundHz(bool pal);
// Whether a game (by its ROM) is one of the Channel F's, and whether MAME's list has it as a European
// cartridge
bool chfKnows(const uint8_t* rom, size_t size);
bool chfEuropean(const uint8_t* rom, size_t size);
// False for a ROM that's empty or larger than 256K; the ROM and the BIOS (2K) are copied
bool chfLoad(struct Chf*, const uint8_t* rom, size_t size, const uint8_t* bios);
void chfUnload(struct Chf*);
void chfPower(struct Chf*, bool pal);
void chfReset(struct Chf*);
void chfRunFrame(struct Chf*);
size_t chfStateSize(void);
void chfSaveState(const struct Chf*, uint8_t* out);
bool chfLoadState(struct Chf*, const uint8_t* in, size_t size);

#endif
