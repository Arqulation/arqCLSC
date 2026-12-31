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
// And two of its clones. The Victory MPT-02 (and the same board sold as the Mustang 9016, the Sheen
// M1200, the Conic M-1200, the Academy Apollo 80 and Hanimex's MPT-02): the Studio II's games in colour
// on a PAL set, the CDP1864 in the 1861's place with a colour RAM beside it, three 1K ROMs, and the
// 1864's tone generator for the sound. The Toshiba Visicom COM-100: the 1861 again, clocked from a
// colour-burst crystal, with two bit planes of colour RAM giving each dot one of four colours, and its own
// cartridges.
//
// After RCA's data sheets for the CDP1861C (its timing diagrams, Figs. 2 and 4, and its application
// notes) and the CDP1864C (its block diagram, truth table and timing, Figs. 1-6), and RCA's User Manual
// for the CDP1802 (MPM-201A), with MAME's studio2.cpp, cdp1861.cpp and cdp1864.cpp (BSD-3-Clause, Curt
// Coder) read for how the consoles are wired where they are silent, never for code. Time is counted in
// the 1802's machine cycles of 8 clocks. The Studio II's clock is the 1861 data sheet's 1.76064 MHz,
// which gives its 60 fields a second at 14 cycles a line and 262 lines a field (MAME uses 1.76 MHz; the
// console makes its clock with an oscillator circuit rather than a crystal). The MPT-02's is the 1864's
// 1.75 MHz crystal: 14 cycles a line again, 64 µs, and 312 lines a field, 50.08 a second. The Visicom's
// is half its 3.579545 MHz crystal, 1.7897725 MHz, on the 1861's lines, 60.99 a second.
#define S2_CLOCK 1760640
#define S2_MPT_CLOCK 1750000
#define S2_VISICOM_CRYSTAL 3579545
enum { S2_CYCLE = 8, S2_LINE = 14, S2_LINES = 262, S2_MPT_LINES = 312 };
// The consoles: what s2Load is given and the state carries
enum { S2_STUDIO2, S2_MPT02, S2_VISICOM };
// The display window: 64 dots (eight bytes, a dot a clock) by the 1861's 128 lines or the 1864's 192.
// On a 4:3 television a Studio II dot is about 3.5 times as wide as its line is tall, so the window
// shows at about 7:4; a Visicom dot, its clock a little faster, about 3.4 times, so its window shows at
// 12:7; an MPT-02 dot about 4.2 times on a PAL set (13.5 MHz over 1.75 MHz, times PAL's 12:11, over the
// two lines of the frame a field's line is), so its window shows at about 7:5.
enum { S2_WIDTH = 64, S2_HEIGHT = 128, S2_MPT_HEIGHT = 192 };
#define S2_ASPECT (7.0 / 4.0)
#define S2_VISICOM_ASPECT (12.0 / 7.0)
#define S2_MPT_ASPECT (7.0 / 5.0)
// A sound sample every 40 clocks (five machine cycles): 44,016 a second on the Studio II, 43,750 on the
// MPT-02, 44,744 on the Visicom
enum { S2_SOUND_TICK = 40 };
// The beeper's tone, Hz (see the notes in studio2.c)
enum { S2_TONE = 300 };
// A keypad's keys, as they're given to the machine: bit n for key n (0-9); held is 1
#define S2_KEY(n) (1u << (n))
enum { S2_KEYS = 0x3FF };
// The most colours a picture uses: the Studio II's 0 (black) and 1 (white); the Visicom's four; the
// MPT-02's eight at full strength for the dots (bit 0 red, 1 blue, 2 green) and the same eight dimmed
// (8-15) for the background (s2Colors gives them)
enum { S2_COLORS = 16 };
// Most samples in a frame (a frame may run two cycles past its lines)
enum { S2_SOUND_MAX = (S2_LINE * S2_MPT_LINES + 2) * S2_CYCLE / S2_SOUND_TICK + 2 };

// What's saved: everything but the ROMs
struct S2Machine {
	struct Cdp1802 cpu;
	// The RAM: 0800-09FF on the Studio II and the MPT-02, the first 256 bytes at 1000-10FF on the Visicom
	uint8_t ram[0x200];
	// The colour RAM: the MPT-02's 64 cells of three bits (0B00-0B3F), or the Visicom's two bit planes
	// (1100-11FF and 1300-13FF)
	uint8_t color[0x200];
	// The keypads' latch: the key OUT 2 last chose (its byte's low four bits)
	uint8_t keyLatch;
	// The 1861 or 1864: its display flip-flop (requests on), its count of the cycles in the line (0-13; it
	// skips 1 when the 1802 isn't in an execute cycle at count 0), the requests it made in the last cycle
	// (bit 0 INT, bit 1 DMA-OUT), and the line (0-261 or 0-311)
	uint8_t display, lineCycle, requests;
	// The console (S2_STUDIO2 and so on): a state loads only into the one it was saved from
	uint8_t model;
	// Q: the beeper's oscillator running, or the 1864's AOE
	uint8_t tone;
	uint16_t line;
	// Machine cycles since the frame began and frames since power
	int32_t clock;
	uint32_t frame;
	// The beeper's oscillator's phase (in units of a clock over its tone's step, a period its modulus; see
	// studio2.c), the clocks into the frame the sound has been worked out to and the end of the sample
	// being made, and the sample so far (the level, +1 or -1, times the clocks it held, in those units)
	int32_t phase;
	int32_t soundPos, soundAt, soundSum;
	// The 1864: colour on (CON seen low since reset), the background colour (0 blue, 1 black, 2 green, 3
	// red), the tone generator's latch, its output flip-flop and the machine cycles to that flip-flop's next
	// toggle
	uint8_t colorOn, background, toneLatch, toneOut;
	uint16_t toneLeft;
	// Always 0 (keeps the layout free of padding)
	uint16_t unused;
};

struct S2 {
	struct S2Machine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The console, as s2Load was given it
	uint8_t model;
	// The ROMs: the Studio II's 0000-07FF (84932, 84933, 85456, 85457); the MPT-02's 86676, 86677b and
	// 87201 for 0000, 0400 and 0C00 (only the first on Hanimex's, which has no built-in games); the
	// Visicom's 0000-07FF. A cartridge's bytes: the Studio II's for 0400-0FFF (0800-0BFF unused), the
	// Visicom's for 0800-0FFF.
	uint8_t bios[0xC00];
	uint8_t cart[0xC00];
	bool hasCart;
	// What each 256 bytes of the 64K reads (NULL for nothing there, the open bus) and where a write there
	// goes (NULL for nowhere), each pointing at the place the page's first byte is
	const uint8_t* reads[256];
	uint8_t* writes[256];
	// The two keypads' keys (S2_KEY), A and B
	uint16_t keys[2];
	// The window's picture (s2Height lines of colours 0 to S2_COLORS - 1) and the frame's sound (stereo
	// pairs, a sample each tick)
	uint8_t picture[S2_WIDTH * S2_MPT_HEIGHT];
	int16_t samples[S2_SOUND_MAX * 2];
	int soundFrames;
	// The 1861 or 1864 has finished its field
	bool fieldDone;
};

double s2Fps(const struct S2*);
double s2SoundHz(const struct S2*);
// The window's lines: 128, or the MPT-02's 192
int s2Height(const struct S2*);
// The picture's colours as 0xRRGGBB
const uint32_t* s2Colors(const struct S2*);
// Whether a cartridge (by its image) is one of MAME's Studio II list's, or of its Visicom list's
bool s2Knows(const uint8_t* rom, size_t size);
bool s2KnowsVisicom(const uint8_t* rom, size_t size);
// Whether an image is only one chip of a cartridge that MAME's Studio II list has on two
bool s2KnowsHalf(const uint8_t* rom, size_t size);
// Takes a console (S2_STUDIO2 and so on), its ROMs, and a cartridge (NULL or empty for none, which
// leaves the built-in games): both are copied. The ROMs: the Studio II's four in order (2K); the
// MPT-02's 86676, 86677b and 87201 in order (3K), or 86676 alone (1K) for Hanimex's; the Visicom's 2K.
// The cartridge, for the Studio II and the MPT-02: up to 1K for 0400, 2K for 0400 and 0C00, or an .ST2
// file; for the Visicom, up to 2K for 0800. False if either can't be one.
bool s2Load(struct S2*, unsigned model, const uint8_t* bios, size_t biosSize, const uint8_t* cart, size_t size);
void s2Unload(struct S2*);
// Power on (RAM and registers cleared), and the CLEAR key
void s2Power(struct S2*);
void s2Reset(struct S2*);
void s2RunFrame(struct S2*);
size_t s2StateSize(void);
void s2SaveState(const struct S2*, uint8_t* out);
bool s2LoadState(struct S2*, const uint8_t* in, size_t size);

#endif
