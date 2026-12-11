/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_M6809_H
#define ARQCLSC_M6809_H

#include <stdbool.h>
#include <stdint.h>

// Motorola's MC6809 and MC6809E, after Motorola's MC6809E data sheet and its MC6809-MC6809E 8-Bit
// Microprocessor Programming Manual (1981, reprinted May 1983). Its registers; the instructions are in
// m6809.inc, which a machine includes after defining its bus and pins (m6809.inc lists what).

// The condition code register: entire state stacked, FIRQ mask, half carry, IRQ mask, negative, zero,
// overflow and carry
enum {
	M6809_E = 0x80, M6809_F = 0x40, M6809_H = 0x20, M6809_I = 0x10, M6809_N = 0x08, M6809_Z = 0x04,
	M6809_V = 0x02, M6809_C = 0x01
};

// What the processor is doing between instructions: running; in SYNC's synchronizing state; in CWAI's
// wait, the entire state already stacked; in the free-running test mode only a reset ends (opcodes 14, 15
// and CD); or part way through an instruction whose page 2 or page 3 prefix was followed by another
// prefix, the next byte still to come
enum { M6809_RUN, M6809_SYNC, M6809_CWAI, M6809_FREE, M6809_PAGE2, M6809_PAGE3, M6809_STATES };

struct M6809 {
	uint16_t pc;
	// X, Y, U and S, also by the number an indexed postbyte's bits 6-5 give them
	union {
		struct {
			uint16_t x, y, u, s;
		};
		uint16_t pointer[4];
	};
	// The accumulators; D is A:B
	uint8_t a, b;
	uint8_t dp, cc;
	// One of the states above
	uint8_t state;
	// NMI: armed by the first load of S after a reset (until then a falling edge is latched but not
	// taken), and the falling edge latched until the interrupt is taken
	bool nmiArmed, nmi;
};

#endif
