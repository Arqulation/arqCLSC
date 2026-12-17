/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_F8_H
#define ARQCLSC_F8_H

#include <stdint.h>

// Fairchild's F8, the processor of the Fairchild Channel F: the 3850 CPU and the address registers its
// memory devices hold, after Fairchild's F8 Guide to Programming (1977), F8 User's Guide (1977) and F3850
// CPU data sheet (1982). Its registers; the instructions are in f8.inc, which a machine includes after
// defining its pins (f8.inc lists what).

// The status register W: sign (the complement of the result's bit 7), carry, zero, overflow and the
// interrupt control bit, ICB, which lets the CPU take an interrupt when set
enum { F8_S = 0x01, F8_C = 0x02, F8_Z = 0x04, F8_O = 0x08, F8_ICB = 0x10 };

// The scratchpad bytes with names: J, which LR J,W and LR W,J move W to and from, and H, K and Q (upper
// byte first), which move to and from DC0, PC1, PC0 and DC0
enum { F8_J = 9, F8_HU = 10, F8_HL = 11, F8_KU = 12, F8_KL = 13, F8_QU = 14, F8_QL = 15 };

struct F8 {
	// The accumulator; W, five bits, ICB its bit 4; ISAR, six bits, two octal digits of which only the
	// low one counts up and down
	uint8_t a, w, isar;
	// The scratchpad's 64 bytes
	uint8_t r[64];
	// The program counter, the stack register, the data counter and the auxiliary data counter. These
	// aren't on the 3850: each 3851 PSU, 3852 DMI and 3853 SMI keeps its own, and every ROMC state that
	// changes them changes them all alike, so they move in step and one copy stands for all. The one
	// exception: a 3851 has no DC1 and ignores XDC, so after XDC its DC0 differs from a 3852's or
	// 3853's. dc0 and dc1 are the 3852's or 3853's, dc0p the 3851s' DC0 (see the notes in f8.inc).
	uint16_t pc0, pc1, dc0, dc1, dc0p;
	// Nothing more: Step runs whole instructions, taking an interrupt within the same call, so nothing
	// from the middle of one is kept.
};

#endif
