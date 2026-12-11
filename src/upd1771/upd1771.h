/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_UPD1771_H
#define ARQCLSC_UPD1771_H

#include <stdbool.h>
#include <stdint.h>

// NEC's uPD1771C, the Super Cassette Vision's sound processor: a small CPU of 16-bit instructions running
// its own masked program (512 words), with 64 bytes of RAM (bytes 20-2F the call stack's eight levels), two
// ports (PA, which the main CPU writes commands to, and PB, whose bit 0 interrupts the main CPU), a timer
// that interrupts it at a tone's period, noise shift registers and an 8-bit DAC with a sign.
//
// NEC published nothing on it that's been found. This follows MAME's upd177x (BSD-3-Clause, Wilbert Pol)
// for how it behaves, read without code taken: MAME models only the instructions and interrupts the
// console's program uses, and so does this; the rest of the instruction set (which MAME's disassembler
// names) does nothing here and is counted in `unknown`. A machine cycle is 8 clocks of its crystal (6
// MHz on the console).
enum { UPD1771_CYCLE = 8, UPD1771_PROGRAM_WORDS = 0x200 };

struct Upd1771 {
	// The program counter (in words), the stack's level (0-7), the accumulator and its copy kept while
	// an interrupt runs, H (6 bits, a RAM address), N (the tone's period), X (7 bits) and Y (5 bits),
	// the ports, the RAM, the two mode registers and the noise shift registers (7 and 3 bits)
	uint16_t pc;
	uint8_t sp, a, aSaved, h, n, x, y, pa, pb;
	uint8_t ram[64];
	uint8_t md0, md1, noise1, noise2;
	// Whether the next instruction is skipped (and its copy kept while an interrupt runs); the tone's
	// and the noise's signs, their sum's sign, the DAC's level and sign; whether a tone interrupt runs
	bool skip, skipSaved, toneSign, noiseSign, sumSign;
	uint8_t dac;
	bool dacSign, inTone;
	// The free-running count of machine cycles (the noise shifts on one of its bits), and the tone timer
	uint16_t counter;
	uint8_t timer;
	// Instructions met that aren't modelled (not saved state's business; a diagnostic)
	uint32_t unknown;
};

void upd1771Reset(struct Upd1771*);
// Runs one instruction (or skips one, or takes a tone interrupt first) from the program (its 512 words)
// and gives the machine cycles it took, 1 or 2
int upd1771Step(struct Upd1771*, const uint16_t* program);
// The DAC's output, -255 to 255
static inline int upd1771Output(const struct Upd1771* c) {
	return c->dacSign ? -(int) c->dac : (int) c->dac;
}
// To call after a save state is put back
void upd1771Loaded(struct Upd1771*);

#endif
