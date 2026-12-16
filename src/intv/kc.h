/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "intv.h"
#include "m6502.h"

// The Keyboard Component's parts the console's own code (intv.c) reaches, and what kc.c reaches of it

// What's saved of it (bytes rather than bools, so a crafted state can't hold a bool's impossible values)
struct IntvKcState {
	struct M6502 cpu;
	// The 6502's cycles into the console's frame (its clock is the CP1610's)
	int32_t cycle;
	// The RAM the two CPUs share, 16K words of 10 bits (the CP1610's $8000-$BFFF), and the text's 2K
	// (the 6502's $B800-$BFFF)
	uint16_t ram[0x4000];
	uint8_t text[0x800];
	// The CRT controller: its registers 0 to 8 (8 and 9 the cursor's character and row), the data row it
	// shows at the top, and whether its timing chain is stopped (by its Reset command)
	uint8_t crtc[9];
	uint8_t top, crtcStopped;
	// The keyboard's column the 6502 has picked (4 bits)
	uint8_t column;
	// The 6502's interrupts: the clock's (each frame, from the STIC's SR1) and the tape's waiting, the
	// tape's enabled, the external one's masked ($4042 written 1); and whether the text is shown
	uint8_t clockWaiting, tapeWaiting, tapeEnabled, externalMasked, textOn;
	// The tape drive's controls as last written: its motor (bit 2 on, bit 1 winding, bit 0 forward), record,
	// the two audio tracks' mutes, the mode (which track's data is read or what's recorded), erase and
	// the data bit to write
	uint8_t motor, record, muteA, muteB, mode, erase, writeData;
	// The printer port: whether it reports the printer ready, and whether the printer is (a byte sent
	// makes it busy until its status is next read)
	uint8_t printerReportsReady, printerReady;
	// The tape drive: the 6502's cycle (in the frame, as cycle) its clock next ticks at (INT32_MAX while
	// the tape doesn't move) and the twelve-thousandths of a cycle past it; the cell under the heads
	// (negative on the leader at the start, the tape's length and on at the end), the tape's speed
	// (thousandths of a cell a tick, forward positive) and the thousandths of a cell it's gone past that
	// cell; and the bit the drive read from the last cell played and whether that cell had no signal
	int32_t tapeAt;
	uint32_t tapePhase;
	int32_t tapePosition, tapeSpeed, tapeTravel;
	uint8_t tapeBit, tapeDropout;
};

struct IntvKc {
	struct IntvKcState s;
	// The 6502's ROM at $C000-$DFFF (mirrored at $E000 without a cartridge there), its cartridge's, and
	// the characters (8 bytes each, its top row first, the leftmost pixel bit 7)
	uint8_t rom[0x2000];
	uint8_t cart[INTV_KC_CART_SIZE];
	bool cartIn;
	uint8_t font[0x800];
	// The cassette in the drive (kept out of save states, as a disk is): its two data tracks' cells,
	// each tapeCells long and packed as the tape's file has them (NULL with none in); whether it's been
	// recorded on since it was last kept; and whether the 6502 has ejected it (for the frontend to
	// keep and take out)
	uint8_t* tape;
	uint32_t tapeCells;
	bool tapeChanged, tapeEjected;
};

// Each frame: when VBLANK begins, the 6502 run up to a cycle of the frame, and at the frame's end (kept
// out of the console's frame loop, which only calls them)
void kcVblank(struct Intv*);
void kcRun(struct Intv*, int32_t until);
void kcFrameEnd(struct Intv*, int32_t frame);
void kcReset(struct Intv*);
// The CP1610 writing the shared RAM ($8000-$BFFF)
void kcRamWrite(struct Intv*, uint16_t a, uint16_t value);
// After a state is put back: its values brought into range, the RAM shown to the CP1610 again
void kcLoaded(struct Intv*);

// A byte to the printer (intv.c's, shared with the ECS's)
void intvPrintByte(struct Intv*, uint8_t c);
