/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdint.h>

// General Instrument's CP1610, the Intellivision's CPU: eight 16-bit registers (R6 the stack pointer, R7
// the program counter), four flags and 10-bit instructions. Written from GI's CP-1600 Microprocessor
// Users Manual (May 1975). Its instructions are in cp1610.inc, which the machine includes with its bus.
struct Cp1610 {
	uint16_t r[8];
	// The flags, each 0 or 1: sign, zero, overflow and carry
	uint8_t s, z, ov, c;
	// Whether the interrupt system is enabled (EIS, DIS and the jumps that set it)
	uint8_t intr;
	// The last instruction was an SDBD: the next one's data comes as two bytes, low first
	uint8_t sdbd;
	// Whether the last instruction was interruptible: only at the end of one is an interrupt or a bus
	// request taken (SDBD, the shifts, the MVOs and the interrupt-system and carry instructions aren't)
	uint8_t interruptible;
	// HLT: stopped until the machine is reset
	uint8_t halted;
#ifdef CP1610_SWD_LOW
	// A trace build comparing with MAME: the low 4 bits of the word RSWD took, which MAME keeps with the
	// flags and GSWD gives back in bits 0-3 and 8-11 (by GI's manual those bits read 0)
	uint8_t low;
#endif
};
