/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_ASTROCADE_H
#define ARQCLSC_ASTROCADE_H

#include "z80.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Bally Professional Arcade (later the Astrocade): a Z80 running the 8K BIOS ROM and the cartridge,
// 4K of screen RAM, and Midway's three custom chips. The Data chip and the Address chip make the picture
// from the RAM (160 by 102 pixels of 2 bits, eight colour registers from a 256-colour palette), write
// the RAM through the "magic" functions (shift, flop, rotate, expand, OR and XOR, with the intercepts) and
// interrupt the Z80; the I/O chip reads the four hand controllers (a stick with a trigger, and a knob) and
// the 24-key keypad, and makes the sound (a master oscillator with vibrato or noise, three tone
// generators and noise, each at its own volume).
//
// After Dave Nutting Associates' "Home Video Game System" handbook (1978), the designers' own manual of
// the hardware; MAME 0.289's Astrocade drivers and sound device (BSD-3-Clause; Nicola Salmoria, Mike
// Coates, Frank Palazzolo, Aaron Giles, Dirk Best) were read for how it behaves where the handbook is
// silent, never for code. The numbered list of where the two disagree, and of the choices made where
// neither says, is at the end of astrocade.c.
//
// Time is counted in the Z80's clock (the 14.31818 MHz crystal over 8, 1.79 MHz). The handbook's video
// timing: a line is 455 clocks of 7M (the crystal over 2) and 113 3/4 of the Z80's, so the Z80's clock is
// stalled for 3 clocks of 7M at the start of each line, leaving it 113 cycles a line; 262 lines a frame.
enum { ASTRO_LINE = 113, ASTRO_LINES = 262, ASTRO_FRAME = ASTRO_LINE * ASTRO_LINES };
#define ASTRO_CRYSTAL (315000000.0 / 22.0)
// The picture: the screen RAM's 160 pixels by 102 lines (each pixel two clocks of 7M wide and each line
// two of the television's), as the consumer machine shows it. On a 4:3 television a pixel is about 0.86
// times as wide as it is tall: the picture's aspect is 1.34.
enum { ASTRO_WIDTH = 160, ASTRO_HEIGHT = 102 };
#define ASTRO_ASPECT 1.34
// The palette: 32 colours (a colour register's top five bits) at 8 intensities (its low three, 000
// darkest)
enum { ASTRO_COLORS = 256 };
// The sound: two samples a line (each the mean of the output over its 56 or 57 cycles)
enum { ASTRO_SOUND_PER_LINE = 2, ASTRO_SOUND_MAX = ASTRO_LINES * ASTRO_SOUND_PER_LINE + 4 };
// A hand controller's switches, as the Z80 reads them (ports 10H-13H); closed is 1
enum { ASTRO_UP = 0x01, ASTRO_DOWN = 0x02, ASTRO_LEFT = 0x04, ASTRO_RIGHT = 0x08, ASTRO_TRIGGER = 0x10 };
// The keypad's 24 keys, by their calculator labels, as bits of one word: the six keys of column c (port
// 14H + c, column 0 the right one) are bits 6c to 6c + 5, from the top row down. A key held is 1.
enum {
	ASTRO_KEY_PERCENT = 1 << 0, ASTRO_KEY_DIVIDE = 1 << 1, ASTRO_KEY_TIMES = 1 << 2,
	ASTRO_KEY_MINUS = 1 << 3, ASTRO_KEY_PLUS = 1 << 4, ASTRO_KEY_EQUALS = 1 << 5,
	ASTRO_KEY_DOWN = 1 << 6, ASTRO_KEY_CH = 1 << 7, ASTRO_KEY_9 = 1 << 8,
	ASTRO_KEY_6 = 1 << 9, ASTRO_KEY_3 = 1 << 10, ASTRO_KEY_POINT = 1 << 11,
	ASTRO_KEY_UP = 1 << 12, ASTRO_KEY_MS = 1 << 13, ASTRO_KEY_8 = 1 << 14,
	ASTRO_KEY_5 = 1 << 15, ASTRO_KEY_2 = 1 << 16, ASTRO_KEY_0 = 1 << 17,
	ASTRO_KEY_C = 1 << 18, ASTRO_KEY_MR = 1 << 19, ASTRO_KEY_7 = 1 << 20,
	ASTRO_KEY_4 = 1 << 21, ASTRO_KEY_1 = 1 << 22, ASTRO_KEY_CE = 1 << 23,
};

// What's saved: everything but the ROMs and the inputs
struct AstroMachine {
	struct Z80 cpu;
	// The screen RAM (4000-4FFF)
	uint8_t ram[0x1000];
	// The Z80's time in this frame (its cycles) and the frames since power
	int32_t clock;
	uint32_t frame;
	// The Data and Address chips' output ports: the colour registers (0-7: 0-3 right of the boundary, 4-7
	// left), the mode (8), the colour boundary with the background colour (9), the vertical blank line
	// (A), the magic register (C), the interrupt feedback (D), the interrupts' enables and modes (E), the
	// interrupt line (F), and the expand register (19H, in the Data chip)
	uint8_t colour[8];
	uint8_t mode, boundary, blank, magic, feedback, intControl, intLine, expand;
	// The magic system: the expand flip-flop, the rotator's count of writes (0-7) and the four bytes it
	// took, the shifter's last byte, and the intercepts (input port 8)
	uint8_t flip, rotateCount, rotate[4], shifted, intercept;
	// The interrupts asked for and not yet taken (bit 0 the screen's, bit 1 the light pen's), and the
	// light pen's feedback (input ports E and F)
	uint8_t irq, penLine, penPixel;
	// The I/O chip's sound registers (output ports 10H-17H)
	uint8_t sound[8];
	// Its master oscillator and the noise's clock: the cycles until each next counts; the tone generators'
	// counts of the master oscillator's (until each changes) and outputs; the noise's shift register and
	// the vibrato's counter
	int32_t masterLeft, noiseLeft;
	uint16_t toneLeft[3];
	uint8_t tone[3];
	uint16_t noise, vibrato;
	// The sound's time in this frame (cycles), the sample being made (its number in the frame and the
	// output summed over its cycles), and the filter taking out the output's constant part (its last input
	// and output)
	int32_t soundAt, sample, sum;
	int32_t filterIn, filterOut;
};

struct Astro {
	struct AstroMachine m;
	// The BIOS (8K, at 0000) and the cartridge (at most 8K, at 2000; none is all ones)
	uint8_t* bios;
	uint8_t* rom;
	uint32_t romSize;
	// The four hand controllers: each one's switches (ASTRO_UP ... ASTRO_TRIGGER) and its knob (the pot as
	// the Z80 reads it, 0 turned fully counter-clockwise, 255 fully clockwise)
	uint8_t handle[4];
	uint8_t knob[4];
	// The keypad's keys held (ASTRO_KEY_*)
	uint32_t keypad;
	// The light pen: its trigger held, and where it points (the picture's pixel, 0-159, and line, 0-101)
	bool penTrigger;
	int16_t penX, penY;
	// The picture (ASTRO_WIDTH by ASTRO_HEIGHT; each pixel the colour register's value, an index into
	// astroPalette) and the frame's sound (stereo pairs)
	uint8_t picture[ASTRO_WIDTH * ASTRO_HEIGHT];
	int16_t samples[ASTRO_SOUND_MAX * 2];
	int soundFrames;
};

// The palette's colours, 0xRRGGBB
extern const uint32_t astroPalette[ASTRO_COLORS];

// The frame rate and the sound's
double astroFps(const struct Astro*);
double astroSoundHz(const struct Astro*);
// Whether a cartridge (by its ROM) is one of the Astrocade's
bool astroKnows(const uint8_t* rom, size_t size);
// False for a BIOS that isn't 8K or a cartridge that's larger than 8K; the cartridge may be left out (the
// BIOS's own games); both are copied
bool astroLoad(struct Astro*, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t romSize);
void astroUnload(struct Astro*);
void astroPower(struct Astro*);
// The console's reset: the Z80 and the I/O chip
void astroReset(struct Astro*);
void astroRunFrame(struct Astro*);
size_t astroStateSize(const struct Astro*);
void astroSaveState(const struct Astro*, uint8_t* out);
bool astroLoadState(struct Astro*, const uint8_t* in, size_t size);

#endif
