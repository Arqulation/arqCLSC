/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_M6522_H
#define ARQCLSC_M6522_H

#include <stdint.h>

// The 6522 VIA (versatile interface adapter), after Rockwell's R6522 data sheet (document 29000D47,
// revision 9, 1987): two 8-bit ports, two 16-bit timers, a shift register and four control lines, with
// their interrupts. Its state; the chip's workings are in m6522.inc, which a machine includes after
// defining its pins (m6522.inc lists them).

// The interrupt flags (and enables): CA2, CA1, the shift register, CB2, CB1, timer 2, timer 1, and in
// the flags bit 7 for any enabled one set (the IRQ output, low while it's set)
enum {
	M6522_CA2 = 0x01, M6522_CA1 = 0x02, M6522_SR = 0x04, M6522_CB2 = 0x08, M6522_CB1 = 0x10, M6522_T2 = 0x20,
	M6522_T1 = 0x40, M6522_IRQ = 0x80
};

struct M6522 {
	// The output registers, the data direction registers (1 an output), and the input latches (what the
	// ports held at CA1's or CB1's last active edge, used with latching on)
	uint8_t ora, orb, ddra, ddrb, latchA, latchB;
	// The auxiliary and peripheral control registers, the interrupt flags (bit 7 as above) and enables
	uint8_t acr, pcr, ifr, ier;
	// Timer 1's counter and its latches; timer 2's counter and its low-order latch
	uint16_t t1, t1Latch, t2;
	uint8_t t2Latch;
	// The shift register, and while it shifts on its own clock: the edges of CB1's clock still to come
	// (16 for a byte; with an external clock, the bits still to come), and the cycles to the next
	uint8_t sr, srEdges;
	uint16_t srWait;
	// Each 0 or 1: a timer loaded by the processor, which holds its count for that cycle; a timer whose
	// next time-out interrupts (once a one-shot has, until it's written again); timer 1's level for PB7
	uint8_t t1Load, t2Load, t1Armed, t2Armed, pb7;
	// The control lines as inputs (their levels as last given), and as outputs: CA2's and CB2's levels in
	// the handshake and pulse modes, a pulse to end next cycle, CB1's level as the shift clock, and the
	// last bit shifted out on CB2
	uint8_t ca1, ca2, cb1, cb2;
	uint8_t ca2Hs, cb2Hs, ca2Pulse, cb2Pulse, cb1Out, srOut;
};

#endif
