/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_UPD7801_H
#define ARQCLSC_UPD7801_H

#include <stdbool.h>
#include <stdint.h>

// NEC's uPD7801, the single-chip microcomputer of Epoch's Super Cassette Vision, after NEC's uPD7801 data
// sheet (1982 Microcomputer Catalog, book pages 269-293). Its registers, ports, timer, serial port and
// internal RAM; the instructions are in upd7801.inc, which a machine includes after defining its pins
// (upd7801.inc lists what). The 4K internal ROM at 0000-0FFF is the machine's, read through its bus.

// The registers by the number an instruction's register field gives them: V, A, B, C, D, E, H and L. The
// pairs are VA, BC, DE and HL, the even one the high byte.
enum { UPD7801_V, UPD7801_A, UPD7801_B, UPD7801_C, UPD7801_D, UPD7801_E, UPD7801_H, UPD7801_L };

// The program status word: zero, skip, half carry, the string flags (L1 after MVI A, L0 after MVI L and
// LXI H) and carry. Bits 7 and 1 aren't used and read 0.
enum {
	UPD7801_Z = 0x40, UPD7801_SK = 0x20, UPD7801_HC = 0x10, UPD7801_L1 = 0x08, UPD7801_L0 = 0x04,
	UPD7801_CY = 0x01
};

// The interrupt sources, as bits of the mask register (1 masks) and of the request flags, from the
// highest priority: INT0, the timer, INT1, INT2 and the serial port; and the mask register's edge select
// for INT2 (1 rising, 0 falling)
enum {
	UPD7801_INT0 = 0x01, UPD7801_INTT = 0x02, UPD7801_INT1 = 0x04, UPD7801_INT2 = 0x08, UPD7801_INTS = 0x10,
	UPD7801_ES = 0x20
};

// The ports the PORT macros name, and port E's three modes (PER's address bus, PEN's 4-bit port and
// 12-bit bus, PEX's 16-bit port)
enum { UPD7801_PA, UPD7801_PB, UPD7801_PC };
enum { UPD7801_PE_BUS, UPD7801_PE_NIBBLE, UPD7801_PE_PORT };

struct Upd7801 {
	uint16_t pc, sp;
	// V, A, B, C, D, E, H, L, and their alternates in the same order (EX swaps V and A with theirs, EXX
	// the other six)
	uint8_t r[8], alt[8];
	uint8_t psw;
	// The output latches of ports A, B and C, and the mode registers of B and C, whose 1 bits make
	// inputs (port A is only an output)
	uint8_t port[3], mb, mc;
	// The mask register
	uint8_t mk;
	// The interrupt request flags (bits as above; INT0's follows its pin, the others are latched), and
	// the levels INT1 and INT2 had when last looked at (bits 1 and 2), to see their edges
	uint8_t irq, lines;
	// Timer registers 0 and 1: the count the timer reloads is TM1's low four bits and TM0
	uint8_t tm0, tm1;
	// The serial register
	uint8_t s;
	// Port E: its mode, and what PEX and PEN last put out
	uint8_t peMode;
	uint16_t pe;
	// The states until the timer's counter next borrows (counting down every 8 states from its count),
	// and until a serial transfer ends (0 when none runs)
	int32_t timer;
	int16_t serial;
	// The timer running (from STM), the timer flip-flop (TO), the serial port's ACK flip-flop (SAK is
	// its complement), the interrupt enable, EI's one instruction before it lets interrupts in, and HLT's
	// wait
	bool timerOn, to, ack, ie, eiHold, halted;
	// The internal RAM at FF80-FFFF
	uint8_t ram[128];
};

#endif
