/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_VECTREX_H
#define ARQCLSC_VECTREX_H

#include "ay8910.h"
#include "m6522.h"
#include "m6809/m6809.h"
#include "sp0256.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The GCE Vectrex: a 68A09 running the 8K executive ROM and the cartridge, 1K of RAM, a 6522 VIA whose
// port A feeds a DAC and whose port B selects where the DAC's output goes (through a multiplexer to
// sample-and-holds for the Y deflection, the zero reference, the brightness and the sound), times the
// beam's ramps (timer 1 on PB7) and blanks it (the shift register on CB2), and an AY-3-8912 for sound
// whose I/O port reads the controllers' buttons. The beam's X and Y integrators sweep a vector screen.
//
// GCE published no technical description. From Motorola's 6809 and Rockwell's 6522 data sheets and
// General Instrument's for the AY-3-8912, with MAME's vectrex driver (BSD-3-Clause, Mathis Rosenhauer)
// read for how the rest behaves, never for code. Time is counted in cycles of the 6809's E clock, its
// 6 MHz crystal over 4: 1.5 MHz, the VIA's and the PSG's clock too. The screen has no frame of its own:
// the 6809 and the VIA run on without a break, each game pacing its refresh itself (with timer 2, set by
// the executive ROM to the period the game asks, 30,000 cycles unless it asks another). A frame here is
// only what's shown: the screen as it stands after each 30,000 cycles of that run, 50 a second.
enum { VX_CRYSTAL = 6000000, VX_CPU = 4, VX_HZ = VX_CRYSTAL / VX_CPU, VX_FRAME = VX_HZ / 50 };
// The beam's time is counted in quarter cycles (crystal clocks), and its analog signals follow the VIA's
// outputs 51 of them (8.5 us) late
enum { VX_TICKS = 4, VX_ANALOG_DELAY = 51 };
// The picture: the screen upright (it's taller than wide, 3 by 4), a grey level per pixel; drawn at up to
// VX_SCALES times that across and down, the lines from the beam's own positions
enum { VX_WIDTH = 360, VX_HEIGHT = 480, VX_SCALES = 4 };
// The beam's spot: up to VX_LINE_WIDEST pixels across, with a glow up to VX_GLOW_WIDEST pixels past it
enum { VX_LINE_WIDEST = 4, VX_GLOW_WIDEST = 3 };
// The PSG steps every 8 cycles; a sample is 4 steps (46,875 a second)
enum { VX_PSG_STEP = 8, VX_SOUND_TICK = 32, VX_SOUND_MAX = VX_FRAME / VX_SOUND_TICK + 2 };
// A controller's buttons, as given to the machine; held is 1
enum { VX_BUTTON1 = 0x01, VX_BUTTON2 = 0x02, VX_BUTTON3 = 0x04, VX_BUTTON4 = 0x08 };
// The beam's queued changes: the X integrator's input (the DAC itself), the Y, zero reference and
// brightness sample-and-holds, the ramp (PB7 low) and the integrators held at zero (CA2 low)
enum { VX_EV_X, VX_EV_Y, VX_EV_ZR, VX_EV_Z, VX_EV_RAMP, VX_EV_ZERO, VX_EV_KINDS };
enum { VX_EVENTS = 32 };
// What the second controller's outlet (the left one, which GCE's manuals call the second control
// panel's) has in it: that controller, the light pen, the 3D imager or the speech add-on (homebrew's
// VecVoice: an SP0256-AL2 taking allophones sent to it as serial bytes)
enum { VX_CONTROLLER, VX_LIGHT_PEN, VX_IMAGER, VX_SPEECH };
// Struct Vx's muted bit for the speech add-on (bits 0-2 the PSG's channels)
enum { VX_MUTE_SPEECH = 1 << 3 };
// The speech add-on: its SP0256-AL2's ROM (2K); the chip's samples, one every 150 cycles (its 3.12 MHz
// crystal over 312: 10,000 a second); the serial bytes' bit time, 1.5 MHz over 9,600 baud, in eighths
// of a cycle
enum { VX_SPEECH_ROM = 0x800, VX_SPEECH_SAMPLE = 150, VX_SPEECH_BIT8 = 1250 };
// The imager's discs: each game's has its own colours, in its own widths
enum { VX_DISC_EVEN, VX_DISC_NARROW_RED };
// The imager's picture: an eye's red, green and blue, the left eye's then the right's
enum { VX_EYE_PLANES = 6 };
// The picture in tiles for skipping its dark parts: VX_TILE_COLUMNS across (each width / that pixels) and
// VX_TILE_LINES lines down
enum { VX_TILE_COLUMNS = 9, VX_TILE_LINES = 8 };
enum { VX_TILES_MOST = VX_TILE_COLUMNS * (VX_HEIGHT * VX_SCALES / VX_TILE_LINES) };

struct VxEvent {
	int32_t tick;
	uint8_t kind;
	int8_t value;
	uint8_t pad[2];
};

// What's saved (the picture with it): everything but the ROMs
struct VxMachine {
	struct M6809 cpu;
	struct M6522 via;
	struct Ay8910 psg;
	uint8_t ram[0x400];
	// The time in this frame (cycles) and the frames since power
	int32_t cycle;
	uint32_t frame;
	// The VIA's outputs as last seen: port A (the DAC's input) and port B
	uint8_t porta, portb;
	// The analog side: the DAC as the X integrator sees it, the sample-and-holds (Y, zero reference,
	// brightness, sound), the ramp running, the integrators held at zero, the beam unblanked (CB2 high)
	int8_t dacX, shY, shZr, shZ, shAudio;
	uint8_t ramp, zero, blank;
	// The beam: where the integrators stand (each step a DAC value times quarter cycles), the time it's
	// been followed to, and how long it has stood lit in one place
	int32_t beamX, beamY, beamTick, dwell;
	// The beam's changes still to come, in time order
	struct VxEvent events[VX_EVENTS];
	uint8_t eventHead, eventCount;
	// The 6809's FIRQ, held while the PSG's IO3 is low: by the first controller's fourth button, or the
	// light pen in its outlet
	uint8_t firq;
	uint8_t pad;
	// The sound: the time the PSG has run to (cycles), the steps in the sample being made and their sum,
	// and the DC level taken away (a slow follower, in 1/256)
	int32_t psgCycle, soundSum, dcLevel;
	uint8_t soundSteps;
	// The PSG's IO7 as CA1 last had it, with the light pen or the imager plugged in; whether the light
	// pen sees the beam's light; the cartridge EEPROM's status (FF until its application register is
	// locked)
	uint8_t io7, penLit, status;
	// When the pen last saw the beam, and when the VIA pulled the 1-Wire line low (cycles)
	int32_t penSeen, wireFell;
	// The imager's disc: how far round it has turned (a whole turn 2^64, 0 where the index mark ends)
	// and how fast (of the same, a cycle)
	uint64_t discAngle, discSpeed;
	// The cartridge's 1-Wire EEPROM (a DS2430A): its 32 bytes (kept through power, the save file),
	// its scratchpad, its application register (written once) and that register's scratchpad
	uint8_t eeprom[32], scratch[32], appRegister[8], appScratch[8];
	// The 1-Wire line: whether the VIA holds it low, what the EEPROM waits for (vectrex.c's WIRE_*), its
	// byte in or out and the bits of it done, the command, the address, for a search the step in each
	// bit, and the bytes or bits done of a ROM code
	uint8_t wireLow, wirePhase, wireByte, wireBits, wireCommand, wireAddress, wireStep, wireCount;
	// When the EEPROM holds the line low from and to (cycles)
	int32_t wirePullFrom, wirePullTo;
	// The speech add-on: its SP0256-AL2; the cycles into the chip's sample under way and its last two
	// samples; its serial input (the PSG's IO4) as last seen, the bit of the byte coming in it looks at
	// next (0 the start bit to 9 the stop bit, 0xFF waiting for a start bit), the byte so far and when its
	// start bit began (cycles)
	struct Sp0256 speech;
	int32_t speechPhase;
	int16_t speechLast, speechNow;
	uint8_t speechLine, speechBit, speechByte, speechPad;
	int32_t speechStart;
};

struct Vx {
	struct VxMachine m;
	// RAM comes up undefined (ramfill.h) rather than clear: set before power on
	bool randomRam;
	// The executive ROM at $E000-$FFFF, and the cartridge (up to 64K; over 32K, banked by PB6)
	uint8_t bios[0x2000];
	uint8_t* rom;
	uint32_t romSize;
	// The controllers: each one's buttons (VX_BUTTON*), and its stick, X and Y, -128 to 127 (right and up
	// positive, 0 centred)
	uint8_t buttons[2];
	int8_t stick[2][2];
	// The picture (grey levels, the phosphor's glow fading a quarter each frame): width by height, scale
	// times VX_WIDTH by VX_HEIGHT, in picture1 at 1x and allocated larger; the beam's spot, lineWidth
	// pixels across with glow more each side (1 and 0 the plain one); and the frame's sound (stereo pairs)
	uint8_t* picture;
	uint8_t picture1[VX_WIDTH * VX_HEIGHT];
	int32_t width, height, centreX, centreY, beamScale;
	// width times height, for the imager's planes
	size_t plane;
	// Which tiles may hold light (one set for the grey picture or the imager's left eye, one for its right):
	// a tile not marked is dark all through, so the fade and the frontend pass it by. Not saved (set again
	// whenever the picture is put in from elsewhere); a tile's width and how many tiles there are
	uint8_t lit[2][VX_TILES_MOST];
	int32_t tileWidth;
	size_t tiles;
	uint8_t scale, lineWidth, glow;
	int16_t samples[VX_SOUND_MAX * 2];
	int soundFrames;
	// The cycle the VIA's current run started at (not saved: set before each instruction)
	int32_t viaBase;
	// Within an instruction: the cycle of its next access to memory, and how many the VIA has run of it
	int accessCycle, viaRan;
	// What's in the first outlet (VX_CONTROLLER or VX_LIGHT_PEN) and the second (VX_CONTROLLER and the
	// rest) and, for the imager, its disc (VX_DISC_*);
	// whether the cartridge has a 1-Wire EEPROM on PB6, or RAM: over its whole 32K (MAME's "SRAM" header)
	// or a part of it, from ramFrom to before ramTo; whether a light pen is in either outlet (pens)
	uint8_t port1, port2, disc;
	bool eepromCart, ramCart, pens;
	uint16_t ramFrom, ramTo;
	// The light pen as the player holds it: against the screen or not, and where (pixels of the picture at
	// 1x, whatever its scale, so the game sees the same at each)
	bool penDown;
	int16_t penX, penY;
	// The imager's picture in place of the grey one (VX_EYE_PLANES planes the picture's size), allocated
	// while it's plugged in
	uint8_t* eyes;
	// The beam followed up to each instruction (as the pen and the imager need) for a check that the
	// picture comes out the same: set by a runner, never saved
	bool followAlways;
	// The beam's sweep while it's followed an instruction at a time: a lit line begun and not yet drawn,
	// from where and for how long, and in which of the imager's colours (its eye times 3 and the colour's
	// place on the disc), and the colour now
	bool linePending;
	uint8_t lineInk, ink;
	int32_t lineX, lineY, lineTicks;
	// Whether the pen saw the beam since last asked
	bool penSaw;
	// The PSG's channels muted (bit n channel n) and the speech add-on (VX_MUTE_SPEECH), for listening to
	// the others: only the sound, not saved
	uint8_t muted;
	// The speech add-on's SP0256-AL2 ROM, if given (without it the chip is silent, its handshake the same)
	bool speechRomIn;
	uint8_t speechRom[VX_SPEECH_ROM];
};

double vxFps(void);
double vxSoundHz(void);
// Whether a game (by its ROM) is one of the Vectrex's in MAME's list
bool vxKnows(const uint8_t* rom, size_t size);
// What a game wants in the second outlet (VX_CONTROLLER for most; VX_SPEECH for the two known to speak
// through the speech add-on), and the imager's disc for it
unsigned vxAccessoryFor(const uint8_t* rom, size_t size);
// The same for the first outlet: VX_LIGHT_PEN for the one cartridge that reads it there
unsigned vxFirstFor(const uint8_t* rom, size_t size);
unsigned vxDiscFor(const uint8_t* rom, size_t size);
// False for an executive ROM that isn't 8K or a cartridge over 64K; both are copied. No cartridge (size
// 0) leaves the executive's own game.
bool vxLoad(struct Vx*, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t size);
// Plugs an accessory (VX_CONTROLLER and the rest) into the second outlet, with the imager's disc; before
// vxPower, as the state's size depends on it. False if the imager's picture can't be allocated.
bool vxPlug(struct Vx*, unsigned port2, unsigned disc);
// Gives the speech add-on its SP0256-AL2's ROM (VX_SPEECH_ROM bytes, copied), or takes it away (NULL)
void vxSetSpeechRom(struct Vx*, const uint8_t* rom);
// Plugs the light pen (VX_LIGHT_PEN) or a controller into the first outlet, after vxPlug (there's one pen:
// one in the second outlet gives its place to a controller)
void vxPlugFirst(struct Vx*, unsigned port1);
void vxUnload(struct Vx*);
// Draws the picture at a scale, 1 to VX_SCALES (1 as loaded), what's on it now carried over; false if the
// larger picture can't be allocated (it stays as it was). Only the picture changes: the game, the machine
// in its states and the light pen's place are the same at every scale.
bool vxSetScale(struct Vx*, unsigned scale);
// The beam's spot: its width in the picture's pixels (1 to VX_LINE_WIDEST) and its glow (0 to
// VX_GLOW_WIDEST pixels each side, fading out)
void vxSetSpot(struct Vx*, unsigned lineWidth, unsigned glow);
void vxPower(struct Vx*);
void vxReset(struct Vx*);
void vxRunFrame(struct Vx*);
size_t vxStateSize(const struct Vx*);
void vxSaveState(const struct Vx*, uint8_t* out);
bool vxLoadState(struct Vx*, const uint8_t* in, size_t size);

#endif
