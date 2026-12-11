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
	// The tape drive's controls as last written: its motor (bit 2 on, bit 1 forward, bit 0 fast), record,
	// the two audio tracks' mutes, the mode (which track's data is read or what's recorded), erase and
	// the data bit to write
	uint8_t motor, record, muteA, muteB, mode, erase, writeData;
	// The printer port: whether it reports the printer ready, and whether the printer is (a byte sent
	// makes it busy until its status is next read)
	uint8_t printerReportsReady, printerReady;
};

struct IntvKc {
	struct IntvKcState s;
	// The 6502's ROM at $C000-$DFFF (mirrored at $E000 without a cartridge there), its cartridge's, and
	// the characters (8 bytes each, its top row first, the leftmost pixel bit 7)
	uint8_t rom[0x2000];
	uint8_t cart[INTV_KC_CART_SIZE];
	bool cartIn;
	uint8_t font[0x800];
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
