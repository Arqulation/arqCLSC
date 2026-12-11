/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_VECTREX_H
#define ARQCLSC_VECTREX_H

#include "ay8910.h"
#include "m6522/m6522.h"
#include "m6809/m6809.h"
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
// 6 MHz crystal over 4: 1.5 MHz, the VIA's and the PSG's clock too. The screen has no frame of its own
// (the executive ROM paces its refresh with the VIA's timer 2, 30,000 cycles); a frame here is a fixed
// 30,000 cycles, 50 a second.
enum { VX_CRYSTAL = 6000000, VX_CPU = 4, VX_HZ = VX_CRYSTAL / VX_CPU, VX_FRAME = VX_HZ / 50 };
// The beam's time is counted in quarter cycles (crystal clocks), and its analog signals follow the VIA's
// outputs 51 of them (8.5 us) late
enum { VX_TICKS = 4, VX_ANALOG_DELAY = 51 };
// The picture: the screen upright (it's taller than wide, 3 by 4), a grey level per pixel
enum { VX_WIDTH = 360, VX_HEIGHT = 480 };
// The PSG steps every 8 cycles; a sample is 4 steps (46,875 a second)
enum { VX_PSG_STEP = 8, VX_SOUND_TICK = 32, VX_SOUND_MAX = VX_FRAME / VX_SOUND_TICK + 2 };
// A controller's buttons, as given to the machine; held is 1
enum { VX_BUTTON1 = 0x01, VX_BUTTON2 = 0x02, VX_BUTTON3 = 0x04, VX_BUTTON4 = 0x08 };
// The beam's queued changes: the X integrator's input (the DAC itself), the Y, zero reference and
// brightness sample-and-holds, the ramp (PB7 low) and the integrators held at zero (CA2 low)
enum { VX_EV_X, VX_EV_Y, VX_EV_ZR, VX_EV_Z, VX_EV_RAMP, VX_EV_ZERO, VX_EV_KINDS };
enum { VX_EVENTS = 32 };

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
	uint8_t pad[2];
	// The sound: the time the PSG has run to (cycles), the steps in the sample being made and their sum,
	// and the DC level taken away (a slow follower, in 1/256)
	int32_t psgCycle, soundSum, dcLevel;
	uint8_t soundSteps;
	uint8_t pad2[3];
};

struct Vx {
	struct VxMachine m;
	// The executive ROM at $E000-$FFFF, and the cartridge (up to 64K; over 32K, banked by PB6)
	uint8_t bios[0x2000];
	uint8_t* rom;
	uint32_t romSize;
	// The controllers: each one's buttons (VX_BUTTON*), and its stick, X and Y, -128 to 127 (right and up
	// positive, 0 centred)
	uint8_t buttons[2];
	int8_t stick[2][2];
	// The picture (grey levels, the phosphor's glow fading a quarter each frame) and the frame's sound
	// (stereo pairs)
	uint8_t picture[VX_WIDTH * VX_HEIGHT];
	int16_t samples[VX_SOUND_MAX * 2];
	int soundFrames;
	// The cycle the VIA's current run started at (not saved: set before each instruction)
	int32_t viaBase;
};

double vxFps(void);
double vxSoundHz(void);
// Whether a game (by its ROM) is one of the Vectrex's in MAME's list
bool vxKnows(const uint8_t* rom, size_t size);
// False for an executive ROM that isn't 8K or a cartridge over 64K; both are copied. No cartridge (size
// 0) leaves the executive's own game.
bool vxLoad(struct Vx*, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t size);
void vxUnload(struct Vx*);
void vxPower(struct Vx*);
void vxReset(struct Vx*);
void vxRunFrame(struct Vx*);
size_t vxStateSize(void);
void vxSaveState(const struct Vx*, uint8_t* out);
bool vxLoadState(struct Vx*, const uint8_t* in, size_t size);

#endif
