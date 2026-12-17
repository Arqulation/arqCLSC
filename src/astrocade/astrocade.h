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
// The tape recorder runs on for half a second after its interface was last used
enum { ASTRO_TAPE_HOLD = ASTRO_FRAME * 30 };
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

// The boards for the expansion port (on the back, the bus brought out): RAM boards of other makers, as
// MAME 0.289 offers them. Blue RAM: 4K, 16K or 32K from 6000, with an INS8154 (128 bytes of RAM after
// the board's, and two 8-bit ports at I/O 80H-FFH, one of whose lines is a tape recorder's). VIPER System
// 1: 16K from 6000. Lil' WHITE RAM: 32K from 5000, its first 12K again at D000-FFFF. R&L 64K: 44K, all of
// 5000-FFFF.
enum {
	ASTRO_EXP_NONE, ASTRO_EXP_BLUE_4K, ASTRO_EXP_BLUE_16K, ASTRO_EXP_BLUE_32K, ASTRO_EXP_VIPER, ASTRO_EXP_WHITE,
	ASTRO_EXP_RL64, ASTRO_EXP_COUNT
};
// Where the tape recorder is plugged in: nowhere; the 2000-baud BASIC cartridge's own interface; the
// Blue RAM's INS8154; or the first BASIC cartridge's 300-baud interface box (in hand controller port 3
// and the light pen's socket)
enum { ASTRO_JACK_NONE, ASTRO_JACK_CART, ASTRO_JACK_BLUE, ASTRO_JACK_300 };

// The recorder's tape (not saved): signed 8-bit samples, rate a second, centred and scaled so that its
// loudest reaches 127; changed when a recording has been made on it since it went in (or was kept). The
// file's mean and furthest reach from it (what 0 and 127 stand for), its frames, the samples recorded on
// since (from changedFrom to changedTo, a bit each in marks), to write a recording back into the file.
struct AstroTape {
	int8_t* samples;
	uint32_t length, capacity, rate;
	bool changed;
	int32_t mean, reach;
	uint32_t frames, changedFrom, changedTo;
	uint8_t* marks;
};

// What's saved: everything but the ROMs and the inputs (and AstroExtra, after it, for a machine with any
// of it)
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

// What a machine with a bank-switched cartridge, an expansion board or a tape recorder saves besides
// (laid out without padding)
struct AstroExtra {
	// The tape: where it was (in the Z80's cycles since it went in) at the cycle given, the cycle of the
	// interface's last use (the recorder runs while it's used, and stops ASTRO_TAPE_HOLD after), and
	// the sample up to which a recording has been written, or the 300-baud box has listened to
	uint64_t tapeAt, tapeSince, tapeUsed;
	// The 300-baud box: the cycle up to which it has been followed (its latches, what it records and
	// what it hears), and the window of its 300 Hz clock in which a byte may have begun (see boxRead)
	uint64_t boxAt, boxStart;
	uint32_t recordedTo, decodedTo;
	// The 300-baud box's decoder: the charge on its input's coupling capacitor (in 1/65536 of a
	// sample), its 4015's eight stages (bit 0 the first), its 4024's count, and its 4013's flip-flops
	// (bit 0 the first, bit 1 the second, whose inverse is the port's bit 0)
	int32_t charge;
	uint8_t stages, count;
	// The recorder: running, recording (from the interface's first change of its output until it
	// stops), the interface's output and the level last read off the tape (for the box, its squarer's
	// output); the box's decoder's flip-flops
	uint8_t motor, recording, out, in, flops;
	// The 300-baud box's two flip-flops for its output: the one the Z80's reads of port 3 toggle while its
	// 300 Hz clock is high (bit 1 of the port), and the one that takes it as the clock rises (the bit
	// being sent: 1 a 1200 Hz tone, 0 2400 Hz)
	uint8_t sync, held;
	// How far a byte has gone out since boxStart (0 none, 1 its start bit's toggle, 2 its first bit's),
	// and the tone the box sent before it
	uint8_t boxSent, boxBefore;
	// The bank-switched cartridge's bank at 3000
	uint8_t bank;
	// The Blue RAM's INS8154: its ports' output latches and directions (1 an output), its mode, its RAM
	uint8_t pioOut[2], pioDir[2], pioMode;
	uint8_t pioRam[0x80];
	uint8_t pad[3];
};

struct Astro {
	struct AstroMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	struct AstroExtra x;
	// The expansion board (ASTRO_EXP_*, set before astroPower) and its RAM, its RAM protect switch (any
	// time), and where the recorder is plugged in (set by astroPower)
	uint8_t board;
	bool protect;
	// Its range switch at 2K (any time): its 6000-7FFF answers at 2000-3FFF instead
	bool range2k;
	// The sound's channels muted (any time; bits 0-2 the tones A-C, bit 3 the noise), and what's heard
	// with them muted: its sum over the sample being made and its filter (none of it saved)
	uint8_t muted, mutedWas;
	int32_t heardSum, heardIn, heardOut;
	uint8_t jack;
	uint8_t* expRam;
	uint32_t expSize;
	struct AstroTape tape;
	// The BIOS (8K, at 0000) and the cartridge (at most 8K at 2000, or 256K or 512K of banks; none is all
	// ones)
	uint8_t* bios;
	uint8_t* rom;
	uint32_t romSize;
	// The cartridge's bytes read straight from 2000 (all of a plain one; none of a bank-switched one,
	// whose 4K banks number banks); whether its own tape interface is there (past its ROM, at 3800)
	uint32_t romWindow, banks;
	// The tape interface that comes with the cartridge (ASTRO_JACK_CART on it, ASTRO_JACK_300 in a box
	// for it, or none)
	uint8_t cartJack;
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
// The expansion board, by MAME's list's cartridge that needs one (ASTRO_EXP_NONE for any other)
uint8_t astroWantsBoard(const uint8_t* rom, size_t size);
// False for a BIOS that isn't 8K or a cartridge that's larger than 8K, but for the bank-switched ones of
// 256K and 512K; the cartridge may be left out (the BIOS's own games); both are copied
bool astroLoad(struct Astro*, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t romSize);
void astroUnload(struct Astro*);
// The expansion board's RAM byte at an address of 5000-FFFF, NULL for none
uint8_t* astroExpRam(struct Astro*, uint16_t address);
// The expansion board plugged in (ASTRO_EXP_*), before astroPower; false without the memory
bool astroPlug(struct Astro*, uint8_t board);
void astroPower(struct Astro*);
// The recorder: a tape put in, rewound (a WAV file of 8-bit or 16-bit PCM, or a blank tape for NULL;
// false for a file it can't read, or without the memory), and taken out; the tape as a WAV file
// (malloc'd); whether it's running
bool astroTapeInsert(struct Astro*, const uint8_t* wav, size_t size);
void astroTapeEject(struct Astro*);
uint8_t* astroTapeWav(const struct Astro*, size_t* size);
// The WAV file the tape went in from, with what's been recorded on it since in the file's own format (its
// sample size, channels and rate; its other chunks as they were), the data grown if the recording went
// past its end; NULL if the file isn't the one the tape was read from or can't be extended (a data chunk
// cut short, or one that isn't whole frames), or without the memory
uint8_t* astroTapeRecorded(const struct Astro*, const uint8_t* wav, size_t size, size_t* recordedSize);
// The tape kept: written back to its file, which is as long as the tape now
void astroTapeKept(struct Astro*);
bool astroTapeRunning(const struct Astro*);
// The console's reset: the Z80 and the I/O chip
void astroReset(struct Astro*);
void astroRunFrame(struct Astro*);
size_t astroStateSize(const struct Astro*);
void astroSaveState(const struct Astro*, uint8_t* out);
bool astroLoadState(struct Astro*, const uint8_t* in, size_t size);

#endif
