/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_CV_H
#define ARQCLSC_CV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Epoch's Cassette Vision (1981). The console holds no processor: each cartridge carries its own NEC
// microcontroller, a uPD777C (most), uPD774C or uPD778C, which is the CPU, the video chip and the sound
// generator in one, with its program (1920 words of 12 bits) and its sprites' patterns (128 of 7 rows of 8
// dots) in its mask ROM and 32 by 4 words of 7 bits of RAM. The console gives it its clock (a 3.579545
// MHz colour crystal), the keys, levers and knobs, a light gun's connector, power and the RF modulator.
// The three chips run alike; the uPD778's cartridge drives its REV pin from a circuit of its own (cv.c,
// note 8).
//
// After the chip's designer's own notes on it (the "uPD777 Design Note" and his "777 to YUV" system
// design, with his drawings of the console and the cartridges): the instruction set, the raster's
// counters, the line buffers, the pattern shifter, the sound generator and the pins, most as Verilog he
// wrote to reproduce the chip; MAME's cassvisn driver read for how it sees the rest, never for code.
//
// The chip runs one instruction a clock at 3.579545 / 2.5 = 1.431818 MHz, 91 clocks a line, 262.5
// lines a field (59.94 fields a second, interlaced). Its picture is 75 dots across (X 16-90), drawn
// here as 4 columns each so the bent patterns' quarter-dot steps show, and 239 lines from the 24th of
// the field (the last half a line in the odd field, the first half in the even, as it interlaces).
enum { CV_PROGRAM_BYTES = 0xF00, CV_PATTERN_BYTES = 0x4D0, CV_SET_BYTES = CV_PROGRAM_BYTES + CV_PATTERN_BYTES };
enum { CV_LINE_CLOCKS = 91, CV_HALF_LINES = 525 };
enum { CV_DOTS = 75, CV_SUB = 4, CV_WIDTH = CV_DOTS * CV_SUB, CV_HEIGHT = 239, CV_FIRST_LINE = 24 };
#define CV_CLOCK (3579545.0 / 2.5)
#define CV_FPS (CV_CLOCK * 2 / (CV_LINE_CLOCKS * CV_HALF_LINES))
// Two samples a line, as the sound generator's counters count (31468.5 Hz)
#define CV_SOUND_HZ (CV_FPS * CV_HALF_LINES)
// A dot is 2.5 periods of the colour crystal; a square pixel at 240 lines is 6.136 MHz
#define CV_ASPECT ((double) CV_DOTS * (12272727.0 / 2) / CV_CLOCK / CV_HEIGHT)
// The console's controls (held is 1): the four push buttons (1 and 2 on the left, 3 and 4 on the
// right), the two levers (each left, off or right), start, select and option
enum {
	CV_PUSH1 = 0x001, CV_PUSH2 = 0x002, CV_PUSH3 = 0x004, CV_PUSH4 = 0x008, CV_LEVER1_LEFT = 0x010,
	CV_LEVER1_RIGHT = 0x020, CV_LEVER2_LEFT = 0x040, CV_LEVER2_RIGHT = 0x080, CV_START = 0x100,
	CV_SELECT = 0x200, CV_OPTION = 0x400
};
// The four knobs: upper left, lower left, lower right, upper right
enum { CV_KNOB_UL, CV_KNOB_LL, CV_KNOB_LR, CV_KNOB_UR, CV_KNOBS };
// The chips the cartridges hold
enum { CV_UPD777, CV_UPD774, CV_UPD778 };
// The count of HNRM writes kept in a line buffer
enum { CV_LINE_SPRITES = 12 };
// The palette: 0 black, then 1 + hue + 8 * bright + 16 * saturation (0 dense, 1 thin, 2 none)
enum { CV_COLORS = 49 };
enum { CV_SOUND_MAX = CV_HALF_LINES };

// What's saved: everything but the ROMs
struct CvMachine {
	// The sound generator's REV pin level (0-65536); the high-pass filter's last input and output
	int32_t rev, filterIn, filterOut;
	uint32_t frame;
	// The RAM: 32 words (H) of four (L) of 7 bits; sprites 00-18 hold Y and PRIO, X, the pattern, and
	// the row, colour and ySUB
	uint8_t ram[32][4];
	// The line buffers (A and B) of 12 sprite numbers each, [0] the last written
	uint8_t lines[2][12];
	// The program counter (A11 at bit 10, the page at bits 9-7, the polynomial counter at 6-0) and the
	// three-level stack; the half lines of the frame (0-1049, the even field from 525)
	uint16_t pc, stack[3], halfLine;
	// A1-A4, H, L, the HX instruction's other side (X4, X3, X1', A1', L'), the mode register as written
	// and as taken when the picture starts, the sound's frequencies (FLS, FRS) and the strobes
	uint8_t a[4], h, l, x4, x3, x1, a1, l2, mode, shownMode, fls, frs, stb;
	// The HC the gun port latched, the horizontal counter (0-90), the sound's down counters
	uint8_t hcl, hc, lc, rc;
	// The flags the 440 instruction sets: picture on, gun port enable, key input enable, HC latch to M;
	// the next instruction skipped; the gun port latch; the sound's two outputs
	bool disp, gpe, kie, sme, skip, gpl, lso, rso;
	// The HC at which the light gun sees this line's light, as the beam passes where it points (0 none)
	uint8_t gunAt;
	// Always 0 (the struct has no padding)
	uint8_t zero[1];
};

struct Cv {
	struct CvMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The program (12-bit words by address, pages 0-14) and the patterns' rows (128 patterns of 7)
	uint16_t program[0x780];
	uint8_t patterns[128][7];
	// The chip, and how the cartridge wires the console's controls to it: the strobe (1-4, 0 none) at
	// each of the key matrix's columns (A12, A11, A10, A9, A8), the key input (1-7, 0 none) at each of
	// its rows (B9-B15), and the knob (CV_KNOB_* + 1, 0 none) at each PD input
	int chip;
	uint8_t strobe[5], key[7], paddle[4];
	// The controls (CV_* bits), the slide switch (1-5) and the knobs (0-255, 0 fully left)
	uint16_t buttons;
	uint8_t slide;
	uint8_t knobs[CV_KNOBS];
	// The light gun in the console's connector: whether it's plugged in, where it points on the picture
	// (gunX -1 for nowhere) and its trigger
	bool gun, gunTrigger;
	int gunX, gunY;
	// Instructions run that the design note doesn't list (each a no-operation)
	uint32_t unknown;
	// The picture (CV_COLORS) and the field's sound (stereo pairs, the same on both)
	uint8_t picture[CV_WIDTH * CV_HEIGHT];
	int16_t samples[CV_SOUND_MAX * 2];
	int soundFrames;
};

extern const uint32_t cvPalette[CV_COLORS];

// Whether a set (the program and then the patterns, joined) is one MAME's list has
bool cvKnows(const uint8_t* set, size_t size);
// Whether a size is a set's
bool cvIsSet(size_t size);
// False unless size is CV_SET_BYTES: the program (3840 bytes, big-endian words) and then the patterns
bool cvLoad(struct Cv*, const uint8_t* set, size_t size);
void cvPower(struct Cv*);
// The cartridge's AC/ (the console's power switch is its only reset)
void cvReset(struct Cv*);
void cvRunFrame(struct Cv*);
size_t cvStateSize(void);
void cvSaveState(const struct Cv*, uint8_t* out);
bool cvLoadState(struct Cv*, const uint8_t* in, size_t size);

#endif
