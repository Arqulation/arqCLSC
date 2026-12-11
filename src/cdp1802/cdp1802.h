/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_CDP1802_H
#define ARQCLSC_CDP1802_H

#include <stdint.h>

// RCA's CDP1802 COSMAC, the processor of the RCA Studio II, after RCA's User Manual for the CDP1802
// COSMAC Microprocessor (MPM-201A, 1976). Its registers; the instructions are in cdp1802.inc, which a
// machine includes after defining its pins (cdp1802.inc lists what).

// A machine cycle is eight clock periods
enum { CDP1802_CLOCKS = 8 };

// What the chip does next when no DMA or interrupt cycle comes first: fetch an instruction; another of
// IDL's execute cycles; the initialization cycle that follows reset; or, just after that cycle, fetch an
// instruction with interrupts held off until it (or a DMA cycle) has run
enum { CDP1802_RUN, CDP1802_IDLE, CDP1802_RESET, CDP1802_START };

struct Cdp1802 {
	// The sixteen scratch-pad registers R0-RF. R(P) is the program counter, R(X) the data pointer, R0
	// the DMA pointer; an interrupt makes R1 the program counter and R2 the data pointer.
	uint16_t r[16];
	// P and X, 4 bits each
	uint8_t p, x;
	// D, the accumulator, and DF, its carry (0 or 1)
	uint8_t d, df;
	// T: X (bits 7-4) and P (bits 3-0) as an interrupt, MARK or the initialization cycle left them
	uint8_t t;
	// The interrupt enable and Q flip-flops, 0 or 1
	uint8_t ie, q;
	// One of the modes above
	uint8_t mode;
};

#endif
