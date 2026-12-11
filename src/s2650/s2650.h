/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_S2650_H
#define ARQCLSC_S2650_H

#include <stdbool.h>
#include <stdint.h>

// Signetics' 2650, the processor of the Emerson Arcadia 2001 and the Interton VC 4000, after Signetics'
// 2650 Microprocessor manual (1975). Its registers; the instructions are in s2650.inc, which a machine
// includes after defining its pins (s2650.inc lists what).

// Program status, upper: sense (pin 1), flag (pin 40), interrupt inhibit and the stack pointer (bits 4
// and 3 are unused and read 0)
enum { S2650_S = 0x80, S2650_F = 0x40, S2650_II = 0x20, S2650_SP = 0x07 };

// Program status, lower: the condition code (01 positive, 00 zero, 10 negative; for compares 01 greater,
// 00 equal, 10 less), interdigit carry, register bank select, with carry, overflow, logical compare and
// carry/borrow
enum {
	S2650_CC = 0xC0, S2650_IDC = 0x20, S2650_RS = 0x10, S2650_WC = 0x08, S2650_OVF = 0x04, S2650_COM = 0x02,
	S2650_C = 0x01
};

struct S2650 {
	// The instruction address register: the page (bits 14-13, which only branches change) and the 13
	// bits that count, from the page's end back to its start
	uint16_t pc;
	// R0, then R1-R3 of bank 0 and R1-R3 of bank 1 (RS picks the bank)
	uint8_t r[7];
	uint8_t psu, psl;
	// The return address stack's eight 15-bit addresses; PSU's SP is the level of the last one pushed
	uint16_t ras[8];
	// HALT's wait state, which an interrupt or reset ends
	bool halted;
};

#endif
