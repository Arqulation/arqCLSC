/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_VC4000_H
#define ARQCLSC_VC4000_H

#include "ay8910.h"
#include "wavtape/wavtape.h"
#include "s2650/s2650.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Interton VC 4000 (and its many clones): a Signetics 2650 running the cartridge, and a 2636
// Programmable Video Interface (PVI) making the picture and the sound from its own 256 bytes: four objects
// of 8 clocks by 10 lines (up to eight times larger) that repeat down the screen, a background of
// vertical bars, a four-digit score, and a square wave. The PVI also converts the sticks' pots and
// interrupts the 2650.
//
// After Signetics' 2636 PVI data sheet (a Valvo preliminary specification). The console is PAL only.
// Time is counted in clocks of the PVI's PCK (3.546875 MHz), 227 to a line; the 2650 runs at a quarter of
// that, three clocks to each of its cycles, so a cycle is 12 PCK.
enum { VC_LINE_PCK = 227, VC_CYCLE_PCK = 12, VC_LINES = 312 };
#define VC_PCK 3546875.0
// Lines of vertical reset (the 2650's SENSE pin) at the end of each frame: MAME's (a GPL-2.0+ driver,
// behaviour only); the data sheet leaves it to the 2621 sync generator, which no document here covers
enum { VC_VRST_LINES = 43 };
// The picture: every line that isn't vertical reset, and the 176 clocks from 24 left of the background
// to 24 right of it. A pixel is a PCK clock wide and a line tall.
enum { VC_WIDTH = 176, VC_HEIGHT = VC_LINES - VC_VRST_LINES };
// A controller's keypad, as the bits it's read in (three columns of four keys, a byte each at 1E88-1E8A
// and 1E8C-1E8E, here a nibble each); a key held is 1. The stick's button is wired to key 2.
enum {
	VC_KEY_1 = 0x08, VC_KEY_4 = 0x04, VC_KEY_7 = 0x02, VC_KEY_ENTER = 0x01,
	VC_KEY_2 = 0x80, VC_KEY_5 = 0x40, VC_KEY_8 = 0x20, VC_KEY_0 = 0x10,
	VC_KEY_3 = 0x800, VC_KEY_6 = 0x400, VC_KEY_9 = 0x200, VC_KEY_CLEAR = 0x100,
};
// The console's buttons, as read at 1E8B; a button held is 1. (Its Reset button is vcReset.)
enum { VC_START = 0x40, VC_SELECT = 0x80 };
// The Elektor's Start is the same; its keys beside it, UC where Select is, and LC
enum { VC_ELEKTOR_UC = 0x80, VC_ELEKTOR_LC = 0x20 };
// A stick's pots as the PVI converts them: the data sheet's range, low for left and up, high for right
// and down, and its middle
enum { VC_STICK_MIN = 20, VC_STICK_MAX = 225, VC_STICK_CENTRE = 122 };
// The picture's 3-bit colours, coded as the Arcadia's are: 7 black, 0 white; bit 0 clear is blue, bit 1
// red, bit 2 green; bit 3 set the same at half brightness
enum { VC_COLORS = 16 };
// Most samples in a frame: a line each on the VC 4000, four a line on the Elektor (its PSGs' tones go higher)
enum { VC_SOUND_MAX = (VC_LINES + 4) * 4 };
// The cartridges: 2K or 4K of ROM at 0000; 4K at 0000 with 1K of RAM at 1000 (mirrored to 15FF and at
// 1800-1DFF); up to 5.5K at 0000-15FF with 1K of RAM at 1800 (the chess cartridges)
enum { VC_CART_ROM, VC_CART_RAM, VC_CART_CHESS };

// The Elektor TV Games Computer (1979), a kit with the same 2650 and PVI, run by its own 2K monitor ROM and
// loading its programs from tape into RAM. Its RAM here is the expanded machine's, 0800-1BFF. Its 28 keys
// are read as the keypads are, seven columns of four at 1E88-1E8E, so VC_KEY_* are those at their places.
enum { VC_MONITOR_SIZE = 0x800, VC_ELEKTOR_RAM = 0x0800, VC_ELEKTOR_RAM_SIZE = 0x1400 };

// What's saved: everything but the cartridge's ROM
struct VcMachine {
	struct S2650 cpu;
	// The PVI's 256 bytes (1F00-1FFF) as written, the I/O and control bytes at C0-CF (D0-FF mirror them);
	// the cartridge's RAM
	uint8_t pvi[0x100], ram[0x400];
	// The 2650's time in this frame (PCK; the frame starts with the first picture line) and the frames
	// since power
	int32_t pck;
	uint32_t frame;
	// The status bytes as they'll be read: 1FCA (object-background collisions in bits 7-4, objects 1-4;
	// completions in bits 3-0, objects 1-4) and 1FCB (VRLE in bit 6, inter-object collisions in 5-0)
	uint8_t status, statusObjects;
	// Each object's progress down the screen: the lines still to skip before its next image, how far into
	// the image it is (eighths of a shape byte, -1 while skipping), and whether that image is a duplicate
	int32_t objWait[4], objRow[4];
	uint8_t objDup[4];
	// The interrupt request, held until the 2650 acknowledges it or vertical reset ends
	uint8_t intreq;
	// Which pots the A/D converters read this frame (the 2650's FLAG as the picture started: 0 the
	// sticks' horizontal pots, 1 their vertical ones)
	uint8_t potFlag;
	// The sound: the period the square wave is running at (a change waits for its next edge), the lines
	// counted towards that edge and its level
	uint8_t soundPeriod, soundCount, soundLevel;
};

// The Elektor's own part of what's saved, after VcMachine
struct VcElektor {
	uint8_t ram[VC_ELEKTOR_RAM_SIZE];
	// The expanded machine's two PSGs, at 1D00 and 1D10, and the clocks they're owed (quarters of a PCK)
	struct Ay8910 psg[2];
	int32_t psgOwed;
	// The sound board's control at 1E80, whether the program has used it to turn the PVI's sound on, and the
	// explosion: its level (16.16) and noise
	uint8_t soundControl;
	bool soundGated;
	int32_t explosion;
	uint32_t noise;
	// The cassette recorder: where the tape was (in PCK since it went in) when it started, when that was and
	// the port's last use (PCK since power; it runs while the port's used, and on for half a second), the
	// sample recorded up to, whether it runs and records, and the levels last sent and heard
	uint64_t tapeAt, tapeSince, tapeUsed, recordedTo;
	uint8_t motor, recording, tapeOut, tapeIn;
};

struct Vc {
	struct VcMachine m;
	// The Elektor rather than the VC 4000, with its monitor ROM; its program is kept in rom
	bool elektor;
	struct VcElektor e;
	uint8_t monitor[VC_MONITOR_SIZE];
	// Its tape (not saved)
	struct WavTape tape;
	// While power on starts the program: it goes in as the monitor hands over to it
	bool starting;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The cartridge: its ROM (at most 6K) and its type (VC_CART_*)
	uint8_t* rom;
	uint32_t romSize;
	int cart;
	// The controllers' keys (VC_KEY_*), the console's buttons (VC_START, VC_SELECT), and the sticks: each
	// pot's value as the PVI converts it (VC_STICK_MIN-VC_STICK_MAX), the first controller's horizontal
	// then vertical, then the second's
	uint16_t keys[2];
	uint8_t panel;
	uint8_t stick[2][2];
	// The screen and the background's bars at half brightness (colours 8-15), as WinArcadia's guide has
	// the Interton itself show them, rather than as bright as the objects
	bool halfBright;
	// The picture (VC_WIDTH by VC_HEIGHT, colours 0-7, or 8-15 the same at half brightness) and the
	// frame's sound (stereo pairs at vcSoundHz)
	uint8_t picture[VC_WIDTH * VC_HEIGHT];
	int16_t samples[VC_SOUND_MAX * 2];
	int soundFrames;
};

// The picture's height, the frame rate and the sound's
int vcHeight(const struct Vc*);
double vcFps(const struct Vc*);
double vcSoundHz(const struct Vc*);
// Whether a game (by its ROM) is one of the VC 4000's
bool vcKnows(const uint8_t* rom, size_t size);
// False for a ROM that's empty or larger than 6K; the ROM is copied, and the sticks centred
bool vcLoad(struct Vc*, const uint8_t* rom, size_t size);
// Whether a file is a program for the Elektor (.tvc: 2, the address it loads at, the address it starts at,
// then its bytes; .pgm: 0, the address it starts at, then memory from 0000 up, taken from 08C0)
bool vcElektorKnows(const uint8_t* file, size_t size);
// The Elektor with a program; false if the file isn't one. The program is loaded and started at power on.
bool vcElektorLoad(struct Vc*, const uint8_t monitor[VC_MONITOR_SIZE], const uint8_t* file, size_t size);
// The Elektor's recorder: a tape put in, rewound (as wavTapeInsert), and taken out; whether it's running
bool vcTapeInsert(struct Vc*, const uint8_t* wav, size_t size);
void vcTapeEject(struct Vc*);
bool vcTapeRunning(const struct Vc*);
void vcUnload(struct Vc*);
void vcPower(struct Vc*);
void vcReset(struct Vc*);
void vcRunFrame(struct Vc*);
size_t vcStateSize(const struct Vc*);
void vcSaveState(const struct Vc*, uint8_t* out);
bool vcLoadState(struct Vc*, const uint8_t* in, size_t size);

#endif
