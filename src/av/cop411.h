/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_COP411_H
#define ARQCLSC_COP411_H

#include <stdbool.h>
#include <stdint.h>

// National's COP410L, and the COP411L (the same chip in 20 pins, without D2, D3 and G3): a 4-bit
// microcontroller with 512 bytes of ROM and 32 digits of RAM, after National's data sheet (March 1992).
// Its registers; the instructions are in cop411.inc, which a machine includes after defining its pins.
struct Cop411 {
	// The program counter's 9 bits, and the two subroutine save registers
	uint16_t pc, sa, sb;
	// The accumulator (4 bits), B (Br in bits 5-4, Bd in bits 3-0) and the carry (0 or 1)
	uint8_t a, b, c;
	// The enable register, the G and D outputs' latches (4 bits each), the 8-bit Q latch the L drivers
	// put out when EN2 is set, the serial register/counter and SKL (the latch XAS copies C to)
	uint8_t en, g, d, q, sio, skl;
	// SI's level at the last cycle's end (the counter counts its falls)
	uint8_t si;
	// The next instruction is skipped; the last one was an LBI, so a following LBI is skipped too
	bool skip, lbi;
	// The 32 digits: four registers (Br) of eight (Bd's low three bits)
	uint8_t ram[32];
};

#endif
