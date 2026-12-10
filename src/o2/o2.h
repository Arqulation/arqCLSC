/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_O2_H
#define ARQCLSC_O2_H

#include "mcs48.h"
#include "sp0256.h"
#include "z80.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Magnavox Odyssey² (Philips Videopac G7000): Intel's 8048 running the BIOS in its own 1K of ROM and
// the cartridge, 128 bytes of RAM beside it, and Intel's 8244 drawing the picture (its grid, 12 characters
// and 4 quads of them from its own character set, and 4 sprites) and making the sound; the European
// Videopac's 8245 is its PAL twin. The Videopac+ (G7400) adds Thomson's EF9340 and EF9341, a teletext
// display of 40 characters by 24 rows (and a service row) behind or in front of the 8245's picture, and
// an Intel 8243 whose ports pick which colours of each show.
//
// Time is counted in dots, the 8244's pixel clock (its clock times 2: the NTSC console's 7.159 MHz
// crystal, the PAL one's 17.734 MHz over 5 times 2): 455 a line, 263 lines a frame (the 8245, 456 and
// 313); the 8048's machine cycle (15 of its clock: the crystal times 3/4 over 15, or 17.734 MHz over 3
// over 15) is 20 dots (18 on the PAL console).

// The picture: 360 dots by 243 lines from the top left of the 8244's frame, as MAME shows it; each of the
// 8244's pixels is two dots wide, but a sprite can be shifted by one
enum { O2_WIDTH = 360, O2_HEIGHT = 243 };
#define O2_NTSC_DOT_HZ 7159090.0
#define O2_PAL_DOT_HZ (17734476.0 / 5 * 2)

// The sound, a sample each line (the 8244 clocks its shift register at lines' ends): 15,734 a second,
// 15,556 for PAL
enum { O2_SOUND_MAX = 320 };

// The joysticks' bits, as the 74156 puts them on the BUS (inverted: 0 for held): up, right, down, left,
// the button
enum { O2_UP = 1, O2_RIGHT = 2, O2_DOWN = 4, O2_LEFT = 8, O2_FIRE = 16 };

// The keyboard's keys: row (0-5, P20-P22 pulling one low; 6 and 7 too on the Videopac+'s larger keyboard)
// times 8 plus column (0-7, the 74148's input)
enum {
	O2_KEY_0 = 0, O2_KEY_1, O2_KEY_2, O2_KEY_3, O2_KEY_4, O2_KEY_5, O2_KEY_6, O2_KEY_7,
	O2_KEY_8 = 8, O2_KEY_9, O2_KEY_SPACE = 12, O2_KEY_QUESTION, O2_KEY_L, O2_KEY_P,
	O2_KEY_PLUS = 16, O2_KEY_W, O2_KEY_E, O2_KEY_R, O2_KEY_T, O2_KEY_U, O2_KEY_I, O2_KEY_O,
	O2_KEY_Q = 24, O2_KEY_S, O2_KEY_D, O2_KEY_F, O2_KEY_G, O2_KEY_H, O2_KEY_J, O2_KEY_K,
	O2_KEY_A = 32, O2_KEY_Z, O2_KEY_X, O2_KEY_C, O2_KEY_V, O2_KEY_B, O2_KEY_M, O2_KEY_PERIOD,
	O2_KEY_MINUS = 40, O2_KEY_TIMES, O2_KEY_DIVIDE, O2_KEY_EQUALS, O2_KEY_YES, O2_KEY_NO, O2_KEY_CLEAR,
	O2_KEY_ENTER,
	O2_KEY_RETURN = 48, O2_KEY_LOCK, O2_KEY_COLON, O2_KEY_BAR, O2_KEY_BRACKET, O2_KEY_UMLAUT, O2_KEY_COMMA,
	O2_KEY_LESS,
	O2_KEY_SHIFT = 56, O2_KEY_BREAK, O2_KEY_CONTROL, O2_KEY_ESCAPE = 63,
	O2_KEYS = 64,
};

// The 8244: its registers ($00-$FF as the 8048 reaches them through MOVX with P13 low), and what it keeps
// besides
struct O2Vdc {
	uint8_t reg[0x100];
	// What it sets in its status register ($A1): character overlap (bit 7), VBLANK's start (bit 3) and
	// the sound's 24 shifts (bit 2); and the collisions seen since $A2 was read
	uint8_t status, collisions;
	// The beam's X and Y as last latched (by clearing the control register's bit 1)
	uint8_t xLatch, yLatch;
	// The sound's shift register: lines counted toward its next shift, shifts counted toward its
	// interrupt, a shift due, a write to it since (which holds the shift off once), the bit it gives
	uint8_t soundLines, soundShifts;
	bool soundDue, soundWritten, soundBit;
	// Its interrupt line to the 8048's INT (asserted until $A1 is read)
	bool irq;
};

// The Voice, Magnavox's speech module in the cartridge slot: an SP0256B-019 whose ALD a MOVX write to
// $80-$FF with P14 low loads (A0-A6 on its A1-A7, D5 low holding it reset) and whose LRQ is T0
struct O2Voice {
	struct Sp0256 chip;
	// The last write held the chip reset
	bool reset;
	// The dot the chip has run to, how far into its next sample (in 1/add dots, below the region's
	// threshold), and its last two samples
	int32_t dot;
	uint32_t phase;
	int16_t last, now;
};

// The Videopac+'s EF9340 (VIN) and EF9341 (GEN), their two 1K RAMs and the extended character RAM, and
// the 8243's ports
struct O2Plus {
	// The RAMs: each character's attributes (A) and code (B), by the EF9340's address of its row and
	// column; and the 2K of extended characters (10 rows each) a code from $A0 up draws
	uint8_t a[0x400], b[0x400];
	uint8_t extended[0x800];
	// The EF9341's registers, TA and TB, through which the 8048 reaches the EF9340
	uint8_t ta, tb;
	// The EF9340's: the cursor's column (X) and row (Y), the display's first row and zoom (Y0), its
	// display register (R) and its mode for the RAMs (M)
	uint8_t x, y, y0, r, mode;
	// Frames toward the next blink, the blink's phase, and whether the line before was the lower half
	// of double-height characters
	uint8_t blinkCount;
	bool blink, lowerHalf;
	// The 8243's ports 4 and 5 (high and low nibbles): the EF9340's colours that put CX high, which the
	// 8245 sees as an object; 6 and 7: the 8245's colours that show in front of the EF9340's
	uint8_t mixPlus, mix8245;
};

// The Chess Module (Philips C7010): an NSC800 (a CMOS Z80) at 4.43 MHz with its own 8K of ROM and 2K of
// RAM, which talks to the 8048 through two latches
struct O2Chess {
	struct Z80 cpu;
	uint8_t ram[0x800];
	// The latch the 8048 writes and the NSC800 reads (an IN from any port), and the one the NSC800
	// writes (an OUT to any port) and the 8048 reads
	uint8_t toModule, fromModule;
	// P11 low holds it reset
	bool held;
	// The dot it has run to, and the clocks it's owed, in 1/(the dot clock times 5) of one
	int32_t dot;
	int64_t credit;
};

// What's saved: everything but the ROMs
struct O2Machine {
	struct Mcs48 cpu;
	struct O2Vdc vdc;
	// The 128 bytes of RAM (MOVX with P14 low, A7 low)
	uint8_t ram[0x80];
	// P1 as the lines drawn so far have it (its bit 7 brightens the picture)
	uint8_t p1;
	// Dots since the frame began (line 0, dot 0), and the lines drawn so far in it
	int32_t dot;
	int16_t drawn;
	struct O2Voice voice;
	// The 16K board's bank latch (O2_BOARD_LATCH)
	uint8_t latch;
	struct O2Plus plus;
	struct O2Chess chess;
};

struct O2 {
	struct O2Machine m;
	// The 8048's 1K of ROM (the BIOS) and the 8244's character set (64 characters of 8 rows, though it
	// shows 7)
	uint8_t bios[0x400];
	uint8_t charset[0x200];
	// The cartridge: its ROM, banks of 2K switched by P10 and P11 (mask for the banks it has); or, on
	// the board two games of Philips' have (O2_BOARD_DATA), 4K whose program is fixed at $400-$FFF and
	// whose whole ROM MOVX reads as data while P11 is high, P2 picking the page; or, on the 16K board
	// of four Videopac+ games (O2_BOARD_LATCH), banks of 2K a latch picks (the last while P10 is high),
	// the 12K ones as 16K with their first 4K twice; or, on the 12K homebrew board (O2_BOARD_PAGES),
	// pages of 3K at $400-$FFF switched by P10 and P11
	uint8_t* cart;
	uint32_t cartSize, cartMask;
	uint8_t board;
	// The Voice's speech memory (64K: the SP0256B-019's own ROM at $1000, the module's at $4000, a
	// game's own at $8000), NULL without The Voice
	uint8_t* speech;
	// The Chess Module's 8K of ROM, NULL without it
	uint8_t* chessRom;
	// The PAL console (8245) rather than the NTSC one: set before o2Reset
	bool pal;
	// The Videopac+ (set by o2PlugPlus) with the EF9340/41's character set (128 characters, then 128
	// mosaics, of 10 rows); and the cartridge's B pin (set for the games made for the Videopac+), which
	// keeps the 8245's colours to where the EF9340 shows a character
	bool plus, bPin;
	uint8_t plusCharset[0xA00];
	// Held: the keyboard's keys (a bit for each column, by row) and the joysticks' bits (O2_*), the one
	// P20-P22 = 0 picks first, which MAME calls left
	uint8_t keys[8];
	uint8_t joy[2];
	// The frame just run: its picture as colours 0 to 15 (the 8244's: bit 0 red, 1 green, 2 blue, 3
	// bright), and its sound, a sample a line, mono as left and right
	uint8_t picture[O2_WIDTH * O2_HEIGHT];
	int16_t sound[O2_SOUND_MAX * 2];
	int soundFrames;
	// For drawing a line: what each dot holds for collisions (a bit for each object: sprites 0-3 bits
	// 0-3, vertical grid bit 4, horizontal grid and dots bit 5, characters bit 7; bit 8 + n for a zoomed
	// sprite n) and which character last took it
	uint16_t lineObjects[512];
	uint8_t lineOwner[512];
};

enum { O2_BOARD_ROM, O2_BOARD_DATA, O2_BOARD_LATCH, O2_BOARD_PAGES };

// The frame's length in dots, frames a second, and sound samples a second (a line's)
int32_t o2FrameDots(const struct O2*);
double o2Fps(const struct O2*);
double o2SoundRate(const struct O2*);
// The colours MAME gives the Odyssey² (measured from a Videopac's picture), by the 8244's colour number,
// as 0xRRGGBB
uint32_t o2Color(int);
// Takes the cartridge (copied), its board known by its CRC (MAME's list); false if it isn't a size it
// can be
bool o2Load(struct O2*, const uint8_t* cart, size_t size);
// Plugs The Voice in (before o2Power): the SP0256B-019's 2K, the module's 16K speech ROM and a game's own
// speech ROM (up to 16K; NULL for none). False if it can't be (the boards of Videopac 31 and 40 and of
// the 16K Videopac+ games, whose pins the module takes, or no memory).
bool o2PlugVoice(struct O2*, const uint8_t* chip, const uint8_t* rom, const uint8_t* extra, size_t extraSize);
// Whether a game (by its ROM) can't do without The Voice, and the CRC of its own speech ROM if it has one
bool o2NeedsVoice(const uint8_t* cart, size_t size, uint32_t* extraCrc);
// Whether a game (by its ROM) is the Chess Module's, and plugging the module in (before o2Power) with its
// NSC800's 8K of ROM; false without the memory
bool o2NeedsChess(const uint8_t* cart, size_t size);
bool o2PlugChess(struct O2*, const uint8_t* rom);
// The module's side, for o2.c (chess.c): run to a dot of the frame, P1 written, power, reset, a state
// put back
void o2ChessRun(struct O2*, int32_t dot);
void o2ChessPort(struct O2*, uint8_t p1);
void o2ChessPower(struct O2*);
void o2ChessReset(struct O2*);
void o2ChessLoaded(struct O2*);
// Whether a game (by its ROM) was made for the Videopac+: its B pin is set, MAME's list says
bool o2ForPlus(const uint8_t* cart, size_t size);
// Makes the console a Videopac+ (before o2Power; the PAL one, its BIOS in bios): the EF9340/41's 2.5K
// character set, and the cartridge's B pin
void o2PlugPlus(struct O2*, const uint8_t* charset, bool bPin);
void o2Unload(struct O2*);
// Power on (RAM and registers cleared) and the console's reset button (the 8048 alone)
void o2Power(struct O2*);
void o2Reset(struct O2*);
void o2RunFrame(struct O2*);
// The state's size, and saving and loading it (false for a state that isn't this machine's)
size_t o2StateSize(const struct O2*);
void o2SaveState(const struct O2*, uint8_t* out);
bool o2LoadState(struct O2*, const uint8_t* in, size_t size);

#endif
