/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "cp1610.h"
#include "ay8910.h"
#include "sp0256.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The Mattel Intellivision: the CP1610 CPU, the STIC (AY-3-8900) drawing the picture and the AY-3-8914
// PSG, with the EXEC and GROM ROMs, and a cartridge; and the add-ons cartridges use: the ECS, the
// Intellivoice and the JLP board. And the Keyboard Component the console sits in (kc.c), with its
// 6502, its RAM shared with the CP1610, its keyboard and its text over the STIC's picture.

// The picture: the STIC's 159 by 96 display (each of its rows two scan lines) in a border, one pixel per
// STIC pixel across and one per scan line down
enum {
	INTV_BORDER_X = 8,
	INTV_BORDER_Y = 16,
	INTV_WIDTH = 160 + 2 * INTV_BORDER_X,
	INTV_HEIGHT = 192 + 2 * INTV_BORDER_Y,
};

// NTSC timing: the CPU at the colour burst's 3.579545 MHz over 4, 57 cycles a scan line, 262 lines a frame.
// PAL (the AY-3-8900 STIC, GI's 625-line one, where the NTSC consoles' is the AY-3-8900-1): the CPU at
// 4 MHz over 4, 64 cycles a line (PAL's 64 microseconds), 312 lines.
#define INTV_CPU_HZ 894886.25
#define INTV_PAL_CPU_HZ 1000000.0
enum { INTV_FRAME_CYCLES = 262 * 57, INTV_PAL_FRAME_CYCLES = 312 * 64 };
#define INTV_FPS (INTV_CPU_HZ / INTV_FRAME_CYCLES)
#define INTV_PAL_FPS (INTV_PAL_CPU_HZ / INTV_PAL_FRAME_CYCLES)
// The sound, a sample for every 5 of the PSG's steps (it takes one every 4 CPU cycles, either way)
enum { INTV_SOUND_DIVIDER = 20 };
#define INTV_SOUND_RATE (INTV_CPU_HZ / INTV_SOUND_DIVIDER)
#define INTV_PAL_SOUND_RATE (INTV_PAL_CPU_HZ / INTV_SOUND_DIVIDER)
// Room for a frame's samples (747 a frame, 999 for PAL), with some to spare
enum { INTV_SOUND_MAX = 1024 };
// The Intellivoice's SP0256 makes 10,000 samples a second (its 3.12 MHz over 312, its own crystal's
// whichever the console), the sound 44,744 (50,000 for PAL): how far the voice goes for each of the
// sound's samples, in 2^32ths of one of its own (2^32 times 800,000 over 3,579,545, the CPU cycles in
// a sound's sample over those in a voice's, times 40,000; for PAL 2^32 times 10,000 over 50,000)
#define INTV_VOICE_STEP 959891226u
#define INTV_PAL_VOICE_STEP 858993459u

enum {
	INTV_EXEC_SIZE = 0x2000, // 4K 16-bit words, big-endian
	INTV_GROM_SIZE = 0x800,  // 2K bytes
};

// The Keyboard Component: its ROMs as one block, the CP1610's 4K words at $7000 (big-endian: 024.u60's
// 2K words, then 4d72.u62's high bytes with 4d71.u63's low ones), the 6502's 8K at $C000 (0104.u20, then
// cpu2d.u21) and its characters' 2K (4c52.u34); and the most a cartridge for its 6502 holds (8K at
// $E000). Its picture is twice as wide as the console's, for its text's 320 pixels across the STIC's 160.
enum {
	INTV_KC_ROM_SIZE = 0x2000 + 0x2000 + 0x800,
	INTV_KC_CART_SIZE = 0x2000,
	INTV_KC_WIDTH = 2 * INTV_WIDTH,
};
// Its keys, numbered by where they are in its keyboard's matrix: line n (the column number its 6502
// writes) bit b is key n * 8 + b
enum {
	INTV_KC_SHIFT = 0, INTV_KC_CTRL,
	INTV_KC_LOCK = 8, INTV_KC_REPEAT,
	INTV_KC_SPACE = 16, INTV_KC_X = 18, INTV_KC_V, INTV_KC_N, INTV_KC_COMMA, INTV_KC_SLASH,
	INTV_KC_CLEAR = 24, INTV_KC_Z = 26, INTV_KC_C, INTV_KC_B, INTV_KC_M, INTV_KC_PERIOD, INTV_KC_RIGHT,
	INTV_KC_TAB = 32, INTV_KC_S = 34, INTV_KC_F, INTV_KC_H, INTV_KC_K, INTV_KC_SEMICOLON, INTV_KC_DOWN,
	INTV_KC_Q = 40, INTV_KC_W = 42, INTV_KC_R, INTV_KC_Y, INTV_KC_I, INTV_KC_P, INTV_KC_RIGHT_BRACKET,
	INTV_KC_1 = 48, INTV_KC_3 = 50, INTV_KC_5, INTV_KC_7, INTV_KC_9, INTV_KC_MINUS, INTV_KC_UP,
	INTV_KC_LEFT_BRACKET = 56, INTV_KC_2 = 58, INTV_KC_4, INTV_KC_6, INTV_KC_8, INTV_KC_0, INTV_KC_EQUALS,
	INTV_KC_ESC = 64, INTV_KC_E = 66, INTV_KC_T, INTV_KC_U, INTV_KC_O, INTV_KC_LEFT, INTV_KC_RETURN,
	INTV_KC_A = 72, INTV_KC_D = 74, INTV_KC_G, INTV_KC_J, INTV_KC_L, INTV_KC_QUOTE, INTV_KC_DEL,
	INTV_KC_LINES = 10,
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

// Where a cartridge's ROM goes: segments, each a number of words at an address. ROM switched the ECS's
// way (a write of $xA5y to $xFFF shows page y of the 4K words at $x000) has its page too.
struct IntvSegment {
	uint16_t address, words;
	uint8_t page; // 0 for ROM that isn't switched, else its page plus 1
};
enum { INTV_SEGMENTS = 64 };
// The JLP board's modes (Left Turn Only's, for new games): its RAM and accelerators answer from reset
// or only after a program turns them on, and it has flash memory for saves or not
enum { INTV_JLP_NONE, INTV_JLP_ON, INTV_JLP_OFF_FLASH, INTV_JLP_ON_FLASH };
struct IntvLayout {
	struct IntvSegment segment[INTV_SEGMENTS];
	int segments;
	// RAM on the cartridge: its address, the words it answers through from there (its own repeated if
	// fewer), its words and its width in bits (8 or 16), or none
	uint16_t ramAddress, ramSpan, ramWords;
	uint8_t ramBits;
	// What the cartridge needs besides: the ECS (with its music keyboard in place of its typing one, for
	// synth), the Intellivoice (voice: a game that can't be played without it; others use it when it's
	// there), and the JLP board (INTV_JLP_*) with its flash's sectors (768 words each)
	bool ecs, synth, voice;
	uint8_t jlp;
	uint16_t jlpFlash;
	// The Intellicart (a .rom's, or a raw dump's .cfg's): the segments' addresses are then in its own 64K
	// words, each 256-word page of the map answers as its attributes say (INTV_ICART_*), and each 2K with
	// its bit in icartBanked (bit n for the 2K at n * $800) is bank-switched, the Intellicart's way: it
	// shows the 2K words from the offset last written to its register (the low byte of $0040 + n / 2, or
	// $0050 + n / 2 for the upper 2K of a 4K) times 256, plus its 256-word page within the 2K
	bool intellicart;
	uint8_t icartPage[256];
	uint32_t icartBanked;
	// The LTO Flash's own mapper (a .rom's tag or a .cfg's lto_mapper): the cartridge then answers as that
	// board does (INTV_LTO_*), its 256-word pages of the map each showing any page of its 512K words, as
	// the program sets them
	bool ltoMapper;
	// A LUIGI file (the LTO Flash's own): the cartridge's words then fill the LTO Flash's memory from its
	// start, with no segments, and the map's pages, their attributes (INTV_LTO_*) and the page table
	// start as the file gives them, as the mapper's registers would hold them (its registers answering
	// as ltoMapper says)
	bool luigi;
	uint16_t ltoMap[256];
	uint8_t ltoAttributes[256];
	uint8_t ltoPageMap[16][16], ltoPageAttributes[16][16];
	// A game that needs the TutorVision, or the Keyboard Component (as jzIntv's tags and variables say)
	bool tutor, kcNeeded;
};
// A page's attributes: read, written, and 8 bits wide (jzIntv's; the Intellicart takes 16 bits)
enum { INTV_ICART_READ = 1, INTV_ICART_WRITE = 2, INTV_ICART_NARROW = 4 };

// The ECS's keyboard: its keys by the row its PSG's port A drives low to read them (0-6) and the bit of
// port B each pulls low, as row * 8 + bit
enum {
	INTV_ECS_LEFT = 0, INTV_ECS_PERIOD, INTV_ECS_SEMICOLON, INTV_ECS_P, INTV_ECS_ESC, INTV_ECS_0, INTV_ECS_RETURN,
	INTV_ECS_COMMA = 8, INTV_ECS_M, INTV_ECS_K, INTV_ECS_I, INTV_ECS_9, INTV_ECS_8, INTV_ECS_O, INTV_ECS_L,
	INTV_ECS_N = 16, INTV_ECS_B, INTV_ECS_H, INTV_ECS_Y, INTV_ECS_7, INTV_ECS_6, INTV_ECS_U, INTV_ECS_J,
	INTV_ECS_V = 24, INTV_ECS_C, INTV_ECS_F, INTV_ECS_R, INTV_ECS_5, INTV_ECS_4, INTV_ECS_T, INTV_ECS_G,
	INTV_ECS_X = 32, INTV_ECS_Z, INTV_ECS_S, INTV_ECS_W, INTV_ECS_3, INTV_ECS_2, INTV_ECS_E, INTV_ECS_D,
	INTV_ECS_SPACE = 40, INTV_ECS_DOWN, INTV_ECS_UP, INTV_ECS_Q, INTV_ECS_1, INTV_ECS_RIGHT, INTV_ECS_CTL, INTV_ECS_A,
	INTV_ECS_SHIFT = 55,
};
// The ECS's music keyboard, scanned the same way: its 49 keys from the lowest up (C2 to C6) on rows 0 to
// 5 a bit each from bit 0, but for the top one, row 6's bit 7
enum { INTV_SYNTH_KEYS = 49, INTV_SYNTH_TOP = 55 };

// The console: the Intellivision (or Sears's Super Video Arcade, the same with its own EXEC), the
// Intellivision II (its EXEC with 256 words more at $0400), or INTV's TutorVision (its EXEC with 4K
// words more at $2000, more RAM and 256 cards of GRAM, and the STIC1A). Their EXECs' sizes, big-endian:
// the Intellivision II's words for $0400 first, the TutorVision's for $2000 last.
enum { INTV_CONSOLE_INTV, INTV_CONSOLE_INTV2, INTV_CONSOLE_TUTOR };
enum { INTV_EXEC2_SIZE = 0x2200, INTV_TUTOR_EXEC_SIZE = 0x4000 };

// The LTO Flash's mapper: its memory (512K words), and for each 256-word page of the map the page of
// its memory it shows and its attributes (INTV_LTO_*), as the program has them now and as a reset puts
// them back; and for each page of ROM switched the ECS's way (4K words at $x000, 16 pages each) the
// 4K of its memory it shows and their attributes. Saved whole.
enum { INTV_LTO_WORDS = 0x80000 };
enum { INTV_LTO_READ = 1, INTV_LTO_WRITE = 2, INTV_LTO_NARROW = 4, INTV_LTO_SWITCH = 8 };
struct IntvLto {
	uint16_t map[2][256];
	uint8_t attributes[2][256];
	uint8_t pageMap[16][16], pageAttributes[16][16];
	uint16_t ram[INTV_LTO_WORDS];
};

// Emu-Link, jzIntv's way for a program to call the emulator (emulink.c): its files, kept here whole so
// a state holds them. Up to INTV_LINK_FILES, each named (up to 31 characters) and up to
// INTV_LINK_FILE_SIZE bytes; one with no name was removed while a descriptor still had it open. And
// the program's open descriptors: the file's number plus 1 (0 for a free one), how it was opened
// (INTV_LINK_O_*) and where in the file it is.
enum { INTV_LINK_FILES = 8, INTV_LINK_FDS = 8, INTV_LINK_NAME = 32, INTV_LINK_FILE_SIZE = 0x8000 };
enum {
	INTV_LINK_O_READ = 1, INTV_LINK_O_WRITE = 2, INTV_LINK_O_APPEND = 4, INTV_LINK_O_CREATE = 8,
	INTV_LINK_O_EXCLUSIVE = 16, INTV_LINK_O_TRUNCATE = 32,
};
struct IntvLinkFile {
	char name[INTV_LINK_NAME];
	uint32_t length;
	uint8_t data[INTV_LINK_FILE_SIZE];
};
struct IntvLink {
	struct IntvLinkFile file[INTV_LINK_FILES];
	uint8_t fdFile[INTV_LINK_FDS], fdFlags[INTV_LINK_FDS];
	uint32_t fdAt[INTV_LINK_FDS];
};
// What Emu-Link's joystick calls read of a controller in the frame running: its two sticks (left then
// right; x then y, libretro's -32768 to 32767, down positive) and its buttons (bit n libretro's
// RETRO_DEVICE_ID_JOYPAD_n)
struct IntvLinkPad {
	int16_t stick[2][2];
	uint16_t buttons;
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
	// The page each 4K words at $x000 shows of switched ROM
	uint8_t page[16];
	// The ECS: its 8-bit RAM at $4000-$47FF and its PSG at $00F0-$00FF
	uint8_t ecsRam[0x800];
	struct Ay8910 ecsPsg;
	// The JLP board: whether it answers, its words at $8000-$9FFF (RAM at $8040-$9F7F, the rest its
	// registers), and its random numbers' state
	uint8_t jlpOn;
	uint16_t jlp[0x2000];
	uint32_t jlpRandom;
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
	// The Intellivoice: its SP0256 with the SPB640 in front, at $0080-$0081; how far it is toward its
	// next sample, in 2^32ths of one; and its last two samples, between which the sound's samples fall
	struct Sp0256 voice;
	uint32_t voicePhase;
	int16_t voiceLast, voiceNow;
	// The Intellicart's bank-switching offsets, for each 2K of the map (a reset leaves them, the Intellicart
	// not seeing it)
	uint8_t icartBank[32];
	// The ECS's tape and printer port (its UART at $00E0-$00E2): the two bytes last written to $00E0 and
	// $00E2, what it's doing (saving to tape, loading or printing), the record on the tape it saves or
	// loads (INTV_NO_RECORD for none) and how far into it it is; and every byte sent to the printer since
	// power on, counted
	uint8_t uartControl[2], uartState;
	uint32_t tapeRecord, tapeAt;
	uint32_t printed;
};
enum { INTV_UART_IDLE, INTV_UART_SAVING, INTV_UART_LOADING, INTV_UART_PRINTING };
#define INTV_NO_RECORD 0xFFFFFFFFu

enum { INTV_MUTE_PSGS = 0x3F, INTV_MUTE_VOICE = 1 << 6, INTV_MUTE_TAPE = 1 << 7 };
struct Intv {
	struct IntvMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	uint16_t exec[0x1000];
	uint8_t grom[INTV_GROM_SIZE];
	uint16_t* rom; // the cartridge's 64K words, NULL where none
	uint8_t romPage[256]; // which 256-word pages it fills
	// Switched ROM: each 4K words' pages (NULL where none), all in one block, and which 4Ks have any
	uint16_t* page[16][16];
	uint16_t* pages;
	uint16_t switched;
	struct IntvLayout layout;
	// Whether the ECS is plugged in (the layout asked for it and its ROM was given)
	bool ecs;
	// Whether the Intellivoice is plugged in (its ROM was given, or the layout needs it; its ROM is at
	// the end)
	bool voice;
	// The JLP board's flash, as jzIntv saves it (each row's 96 words little-endian, erased to $FF), and
	// its size in bytes
	uint8_t* flash;
	size_t flashSize;
	// Inputs for the frame running: the left and right hand controllers, then the ECS's two
	struct IntvPad pad[4];
	// The ECS keyboard's keys held, a bit for each (INTV_ECS_*, or the music keyboard's)
	uint64_t keyboard;
	// The frame drawn: a colour (0-15) per pixel
	uint8_t picture[INTV_WIDTH * INTV_HEIGHT];
	// The frame's sound, stereo pairs (both sides the same)
	int16_t sound[INTV_SOUND_MAX * 2];
	int soundFrames;
	// Sound muted (INTV_MUTE_*: the PSG's channel n bit n, the ECS's PSG's bit 3 + n, the
	// Intellivoice bit 6, the Keyboard Component's tape audio bit 7), the sound alone: the machine runs the same and its state's bytes stay the
	// same, what's heard summed and its DC level followed apart (heardSum, heardDcLevel; not saved)
	uint8_t muted;
	int32_t heardSum, heardDcLevel;
	// The CPU cycles the PSG has still to step through: it catches up when it's written and at the
	// frame's end, so none between frames
	int32_t psgPending;
	// The Intellivoice's SP0256-012's ROM, NULL without it (the words it holds are then silent)
	uint8_t* voiceRom;
	// The PAL console rather than the NTSC one: set before intvLoad
	bool pal;
	// The ECS's cassette, with the ECS and no JLP flash (where it's kept with a game's saves): the
	// programs CSAV saved, each its name (4 bytes, spaces after it), its length (2 bytes, low first) and
	// its bytes, the first name byte 0 after the last; NULL without it
	uint8_t* tape;
	// What the ECS's printer printed in the frame just run (a line feed after each carriage return)
	uint8_t printout[256];
	int printoutLength;
	// The Intellicart's 64K words, NULL without it; and whether a page takes writes, so they're saved
	uint16_t* icart;
	bool icartSaved;
	// The 2Ks of the map read and written through the cartridge's slower path (bit n for the 2K at n *
	// $800): its RAM, the Intellicart's pages that take writes or are bank-switched, and the Keyboard
	// Component's RAM
	uint32_t cartSlow;
	// The Keyboard Component (kc.c), NULL without it; its keys held (a bit for each, INTV_KC_*); and the
	// frame drawn with its text, INTV_KC_WIDTH by INTV_HEIGHT, a colour (0-15) per pixel
	struct IntvKc* kc;
	uint8_t kcKeys[INTV_KC_LINES];
	uint8_t* kcPicture;
	// The console (INTV_CONSOLE_*) and its GRAM's cards (64; 128 or 256 as jzIntv lets them be, or 256 on
	// the TutorVision): set before intvLoad
	uint8_t console;
	uint16_t gramCards;
	// The GRAM the STIC draws from: the machine's own 64 cards, or more (saved after the machine), and
	// which bits of an address reach it
	uint8_t* gram;
	uint8_t* gramMore;
	uint16_t gramAddressMask;
	// $0360-$04FF where the console has something there (NULL where not): the TutorVision's RAM (saved
	// after the machine), or the Intellivision II's (what its RA-3-9600A reads there, then its EXEC's
	// words at $0400)
	uint16_t* low;
	bool lowRam;
	// Whether the STIC's registers and GRAM answer in their aliases (not on the TutorVision, nor in the
	// Keyboard Component; GRAM's not with the ECS)
	bool sticAliases, gramAliases;
	// The LTO Flash's mapper, NULL without it
	struct IntvLto* lto;
	// Emu-Link (emulink.c): its files and descriptors (saved after the machine), NULL while it's off
	// (SIN then does nothing, as on the console); the controllers its joystick calls read in the frame
	// running; and whether a file was closed, removed or renamed in the frame just run (for the frontend
	// to keep the files then)
	struct IntvLink* link;
	struct IntvLinkPad linkPad[2];
	bool linkChanged;
};

// The 16 colours as 0xRRGGBB, the NTSC console's and the PAL one's
uint32_t intvColor(int index);
uint32_t intvPalColor(int index);

// exec is the EXEC ROM (8 KiB; INTV_EXEC2_SIZE or INTV_TUTOR_EXEC_SIZE bytes for those consoles), grom
// the GROM (2 KiB); rom the cartridge's words (big-endian) laid out as layout says. ecs is the ECS's ROM
// (24 KiB: its 4K words for $2000 page 1, $7000 page 0, $E000 page 1), plugged in when the layout asks
// for it, or NULL. voice is the Intellivoice's SP0256-012's ROM (2 KiB), or NULL: with it the
// Intellivoice is plugged in for every game, without it only for those that need it.
bool intvLoad(struct Intv*, const uint8_t* exec, const uint8_t* grom, const uint8_t* rom, size_t size, const struct IntvLayout* layout,
	const uint8_t* ecs, const uint8_t* voice);
enum { INTV_ECS_SIZE = 0x6000, INTV_VOICE_SIZE = 0x800, INTV_TAPE_SIZE = 0x8000 };
// The Keyboard Component, put around the console intvLoad loaded (the ECS and a cartridge's own
// memory at $7000-$BFFF giving way to its ROM and RAM), and reset with it: roms as INTV_KC_ROM_SIZE has
// them, and a cartridge for its 6502 (up to INTV_KC_CART_SIZE bytes, at $E000) or NULL. Always NTSC.
bool intvLoadKc(struct Intv*, const uint8_t* roms, const uint8_t* cart, size_t cartSize);
// Whether a file is a cartridge for the Keyboard Component's 6502: 8K or less whose last 6 bytes, the
// 6502's vectors, point into the Keyboard Component's ROM (its BASIC's do)
bool intvKcCartridge(const uint8_t* data, size_t size);
// The Keyboard Component's tape drive: a cassette rewound and put in from its file (kc.c's notes have its
// format), or a blank one for NULL (a data cassette as BASIC's came: its read-only data track formatted
// and nothing on the other), false for a file that isn't a tape; taken out; the cassette written out
// whole as such a file (malloc'd, NULL with none in); whether it's been recorded on since it was last
// written out (and that cleared once it has); whether the tape is moving; and whether the 6502 has
// ejected it (the frontend then keeps it and takes it out)
bool intvKcTapeInsert(struct Intv*, const uint8_t* file, size_t size);
void intvKcTapeEject(struct Intv*);
uint8_t* intvKcTapeFile(const struct Intv*, size_t* size);
bool* intvKcTapeChanged(struct Intv*);
bool intvKcTapeMoving(const struct Intv*);
bool intvKcTapeEjected(const struct Intv*);
void intvUnload(struct Intv*);
void intvReset(struct Intv*);
// Emu-Link turned on (with no files, the frontend then putting the files it keeps into link->file) or
// off, after intvLoad; false if its memory can't be had. And whether the cartridge looks to use it: it
// loads one of Emu-Link's two signatures into R0 ($4A5A for a call, $656D to ask which emulator).
bool intvLinkSet(struct Intv*, bool on);
bool intvLinkWanted(const struct Intv*);
void intvRunFrame(struct Intv*);

// A state's size: the machine's, the Intellicart's memory where it takes writes, and the Keyboard
// Component's
size_t intvStateSize(const struct Intv*);
void intvSave(const struct Intv*, void* data);
bool intvLoadState(struct Intv*, const void* data, size_t size);
// The muted sound's own DC level (and the sample it's making) started again from the machine's, as a
// state's loading does: the frontend calls it after saving one too, so what's heard after a state's
// saved and after it's loaded again is the same with channels muted (a frame's run-ahead or netplay,
// saving each frame, so has it follow the machine's DC level from each frame's start)
void intvMutedFrom(struct Intv*);

// A cartridge's layout from its file: a .rom (Intellicart format) holds its own, and any tags after it
// say whether it needs the JLP board; a LUIGI file (the LTO Flash's) holds its memory and map whole; for
// a raw dump (.int or .bin), the layout known for it by CRC, else the common one (8K words at $5000,
// then $D000, $F000)
bool intvLayoutFor(const uint8_t* data, size_t size, struct IntvLayout* layout, uint8_t** rom, size_t* romSize);
// Why a LUIGI file (the LTO Flash's own, which intvLayoutFor reads) can't be loaded, as a phrase: NULL if
// it can, or isn't one
const char* intvLuigiFault(const uint8_t* data, size_t size);
// A raw dump's layout from the .cfg file beside it (cfg, cfgSize bytes of text): the Intellicart's, as
// its manual has the file ([mapping], [preload], [memattr], [bankswitch]), with jzIntv's PAGE for
// switched ROM and [vars] for what the game needs. False if it maps nothing of the dump.
bool intvLayoutFromCfg(const uint8_t* data, size_t size, const char* cfg, size_t cfgSize, struct IntvLayout* layout, uint8_t** rom,
	size_t* romSize);
