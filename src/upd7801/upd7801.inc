/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The uPD7801, an instruction at a time, from NEC's uPD7801 data sheet (1982 Microcomputer Catalog, book
// pages 269-293): its instruction groups with their clock cycles and skip conditions, the program status
// word table, the interrupt structure, the timer, the ports and reset. Included by each machine after it
// defines:
//   UPD7801_NAME(x)              a prefix for the functions made here (e.g. scvCpu##x)
//   UPD7801_BUS                  the type passed through to the pins (the machine)
//   UPD7801_READ(m, a)           the byte at a (16 bits) outside the internal RAM: the internal ROM at
//                                0000-0FFF, which is the machine's, and the external bus
//   UPD7801_WRITE(m, a, v)       a byte written there (one written to the ROM is the machine's to drop)
//   UPD7801_PORT_READ(m, port)   the levels from outside on port B's or C's pins (UPD7801_PB or
//                                UPD7801_PC); only the input pins' bits are used
//   UPD7801_PORT_WRITE(m, port, v)  port A's, B's or C's pins may have changed (its latch or mode
//                                written, or TO or SAK on port C): v has each output pin's level and 1
//                                on each input pin
//   UPD7801_INT_LINES(m)         the levels of INT0, INT1 and INT2 as bits 0, 1 and 2
// and, if it wants them (else they do as said):
//   UPD7801_IN(m, a), UPD7801_OUT(m, a, v)  IN's and OUT's bus cycles (IO/M high) at B and the
//                                instruction's byte; else UPD7801_READ and UPD7801_WRITE at that address
//   UPD7801_SERIAL(m, v)         a serial transfer's end: v went out on SO, and the byte in from SI is
//                                given back; else FF comes in
//   UPD7801_PORT_E(m, mode, v)   PER, PEN or PEX run, with port E's mode and output; else nothing
// It gets UPD7801_NAME(Step)(m, c), which takes an interrupt, or runs one instruction (or skips it, or moves
// one byte of BLOCK), or waits 4 states while halted, and gives the states taken (a state is two periods of
// the crystal, the period of ϕOUT; 4 MHz makes it 500 ns); UPD7801_NAME(Reset)(c); and
// UPD7801_NAME(Loaded)(c) to call after a save state is put back into c (a crafted one checked, a saved one
// unchanged).
//
// Timing. Each instruction takes the clock cycles of NEC's table, prefixed ones included. A skipped
// instruction takes the cycles it would have run in and does nothing else (see the notes); RETS's
// "11+a" is RETS's 11 and then the skipped instruction's own. BLOCK moves one byte a Step, 13 states each,
// so C+1 bytes take 13(C+1) as the table says, and interrupts may come between them. Taking an interrupt
// takes 19 states, SOFTI's. The timer and serial port run on by each Step's states.
//
// Ports. Port A is an output: its latch is on the pins and reads back. Port B's mode register makes a pin an
// input with a 1 and an output with a 0; a read gives the pins of the inputs and the latch of the outputs.
// Port C's mode register works per the data sheet's table: PC0 and PC1 are inputs with a 1 and outputs
// with a 0; PC2 and PC7 are always inputs (SCS and HOLD with a 0, which this core doesn't act on); PC3-PC6
// are always outputs, the latch with a 1, and with a 0 SAK, TO, IO/M and HLDA (here IO/M and HLDA are
// 0: no bus is held, and IN and OUT have their own macros). A read gives an output pin's level, so the
// latch or the control signal. Writing a latch, a mode register, or the arithmetic and logic immediates
// to a port (which read the port as a read does, and write the latch) calls UPD7801_PORT_WRITE. Reset
// doesn't (it has no machine to call): after it, port A drives 00, port B and PC0-PC2 and PC7 are inputs,
// and PC3-PC6 drive 0.
//
// Interrupts. INT0 is a level: its request is its pin, looked at before each instruction (or halted Step).
// INT1 asks on a rising edge and INT2 on the edge ES picks, seen by comparing each look's levels with the
// last, and latched until taken or tested (SKIT, SKNIT). A pulse that ends between two looks isn't seen.
// The timer and the serial port latch theirs. As each Step begins, a request its mask bit lets through
// ends HLT's wait, and with interrupts enabled (and not in the instruction after EI) the highest priority
// one is taken: PSW, then PC's high and low bytes pushed, interrupts disabled, its request cleared, SK,
// L1 and L0 cleared (the PSW on the stack keeps them, so RETI comes back into a skip), and PC to its
// vector (4, 8, 16, 32, 64). The pins are looked at after that, so an edge seen runs one instruction,
// which may test it, before it's taken (see the notes).

#include <string.h>

#ifndef UPD7801_IN
#define UPD7801_IN(m, a) UPD7801_READ(m, a)
#define UPD7801_IN_DEFAULT
#endif
#ifndef UPD7801_OUT
#define UPD7801_OUT(m, a, v) UPD7801_WRITE(m, a, v)
#define UPD7801_OUT_DEFAULT
#endif
#ifndef UPD7801_SERIAL
#define UPD7801_SERIAL(m, v) ((void) (m), (void) (v), 0xFF)
#define UPD7801_SERIAL_DEFAULT
#endif
#ifndef UPD7801_PORT_E
#define UPD7801_PORT_E(m, mode, v) ((void) (m), (void) (mode), (void) (v))
#define UPD7801_PORT_E_DEFAULT
#endif

#define UPD7801_PAIR(n) ((uint16_t) (c->r[n] << 8 | c->r[(n) + 1]))
// The arithmetic and logic operations (by the code in bits 6-3 of their second byte) that write their
// result: ANA, XRA, ORA, ADDNC, SUBNB, ADD, ADC, SUB and SBB; the rest only compare
#define UPD7801_STORES(code) ((0x555Eu >> (code)) & 1u)

// A byte of memory: the internal RAM at FF80-FFFF, the rest through the machine
static inline uint8_t UPD7801_NAME(Read)(UPD7801_BUS* m, struct Upd7801* c, uint16_t a) {
	return a >= 0xFF80 ? c->ram[a & 0x7F] : (uint8_t) (UPD7801_READ(m, a));
}

static inline void UPD7801_NAME(Write)(UPD7801_BUS* m, struct Upd7801* c, uint16_t a, uint8_t v) {
	if (a >= 0xFF80) {
		c->ram[a & 0x7F] = v;
	} else {
		UPD7801_WRITE(m, a, v);
	}
}

// The byte at PC, which counts on
static inline uint8_t UPD7801_NAME(Fetch)(UPD7801_BUS* m, struct Upd7801* c) {
	uint8_t const v = UPD7801_NAME(Read)(m, c, c->pc);
	c->pc++;
	return v;
}

// Two bytes at PC, the low one first
static inline uint16_t UPD7801_NAME(Fetch16)(UPD7801_BUS* m, struct Upd7801* c) {
	uint8_t const low = UPD7801_NAME(Fetch)(m, c);
	return (uint16_t) (UPD7801_NAME(Fetch)(m, c) << 8 | low);
}

static inline uint16_t UPD7801_NAME(Read16)(UPD7801_BUS* m, struct Upd7801* c, uint16_t a) {
	uint8_t const low = UPD7801_NAME(Read)(m, c, a);
	return (uint16_t) (UPD7801_NAME(Read)(m, c, (uint16_t) (a + 1)) << 8 | low);
}

static inline void UPD7801_NAME(SetPair)(struct Upd7801* c, unsigned n, uint16_t v) {
	c->r[n] = (uint8_t) (v >> 8);
	c->r[n + 1] = (uint8_t) v;
}

// A word pushed: (SP-1) the high byte, (SP-2) the low
static inline void UPD7801_NAME(Push)(UPD7801_BUS* m, struct Upd7801* c, uint16_t v) {
	c->sp--;
	UPD7801_NAME(Write)(m, c, c->sp, (uint8_t) (v >> 8));
	c->sp--;
	UPD7801_NAME(Write)(m, c, c->sp, (uint8_t) v);
}

static inline uint16_t UPD7801_NAME(Pop)(UPD7801_BUS* m, struct Upd7801* c) {
	uint16_t const v = UPD7801_NAME(Read16)(m, c, c->sp);
	c->sp = (uint16_t) (c->sp + 2);
	return v;
}

// A subroutine called: the address after the instruction pushed
static inline void UPD7801_NAME(Call)(UPD7801_BUS* m, struct Upd7801* c, uint16_t target) {
	UPD7801_NAME(Push)(m, c, c->pc);
	c->pc = target;
}

// A working register's address: V and the instruction's byte
static inline uint16_t UPD7801_NAME(Working)(UPD7801_BUS* m, struct Upd7801* c) {
	return (uint16_t) (c->r[UPD7801_V] << 8 | UPD7801_NAME(Fetch)(m, c));
}

// A register indirect address, rpa by its number: 1 BC, 2 DE, 3 HL, 4 DE+, 5 HL+, 6 DE-, 7 HL- (the pair
// stepped after it's used)
static inline uint16_t UPD7801_NAME(Indirect)(struct Upd7801* c, unsigned n) {
	unsigned const pair = n == 1 ? UPD7801_B : (n & 1) ? UPD7801_H : UPD7801_D;
	uint16_t const a = UPD7801_PAIR(pair);
	if (n >= 4) {
		UPD7801_NAME(SetPair)(c, pair, (uint16_t) (n < 6 ? a + 1 : a - 1));
	}
	return a;
}

// Z from a logical result
static inline uint8_t UPD7801_NAME(Logic)(struct Upd7801* c, uint8_t v) {
	c->psw = (uint8_t) ((c->psw & ~UPD7801_Z) | (v ? 0 : UPD7801_Z));
	return v;
}

// a + b + carry: Z, HC from bit 3's carry, CY from bit 7's
static inline uint8_t UPD7801_NAME(Add)(struct Upd7801* c, uint8_t a, uint8_t b, unsigned carry) {
	unsigned const sum = a + b + carry;
	uint8_t const v = (uint8_t) sum;
	c->psw = (uint8_t) ((c->psw & ~(UPD7801_Z | UPD7801_HC | UPD7801_CY)) | (v ? 0 : UPD7801_Z)
		| ((a & 15u) + (b & 15u) + carry > 15 ? UPD7801_HC : 0) | (sum >> 8));
	return v;
}

// a - b - borrow: Z, HC from a borrow out of bit 4, CY from one out of bit 8
static inline uint8_t UPD7801_NAME(Sub)(struct Upd7801* c, uint8_t a, uint8_t b, unsigned borrow) {
	unsigned const difference = a - b - borrow;
	uint8_t const v = (uint8_t) difference;
	c->psw = (uint8_t) ((c->psw & ~(UPD7801_Z | UPD7801_HC | UPD7801_CY)) | (v ? 0 : UPD7801_Z)
		| ((a & 15u) < (b & 15u) + borrow ? UPD7801_HC : 0) | ((difference >> 8) & 1));
	return v;
}

static inline void UPD7801_NAME(SkipIf)(struct Upd7801* c, bool skip) {
	c->psw |= skip ? UPD7801_SK : 0;
}

// The arithmetic and logic group, a with b by the code in bits 6-3 of the second byte: 1 ANA, 2 XRA, 3 ORA,
// 4 ADDNC, 5 GTA, 6 SUBNB, 7 LTA, 8 ADD, 9 ONA, 10 ADC, 11 OFFA, 12 SUB, 13 NEA, 14 SBB, 15 EQA. Flags and skips
// per the PSW table: logic sets Z; add and subtract Z, HC and CY; GTA is a - b - 1 and skips with no
// borrow, LTA skips with one, ONA and OFFA skip on a AND b non-zero and zero (setting Z only), NEA and EQA
// skip on a - b non-zero and zero, ADDNC and SUBNB with no carry and no borrow. Gives the result, which
// the caller keeps for the codes UPD7801_STORES names.
static inline uint8_t UPD7801_NAME(Alu)(struct Upd7801* c, unsigned code, uint8_t a, uint8_t b) {
	uint8_t v;
	switch (code) {
	case 1:
		return UPD7801_NAME(Logic)(c, a & b);
	case 2:
		return UPD7801_NAME(Logic)(c, a ^ b);
	case 3:
		return UPD7801_NAME(Logic)(c, a | b);
	case 4:
		v = UPD7801_NAME(Add)(c, a, b, 0);
		UPD7801_NAME(SkipIf)(c, !(c->psw & UPD7801_CY));
		return v;
	case 5:
		v = UPD7801_NAME(Sub)(c, a, b, 1);
		UPD7801_NAME(SkipIf)(c, !(c->psw & UPD7801_CY));
		return v;
	case 6:
		v = UPD7801_NAME(Sub)(c, a, b, 0);
		UPD7801_NAME(SkipIf)(c, !(c->psw & UPD7801_CY));
		return v;
	case 7:
		v = UPD7801_NAME(Sub)(c, a, b, 0);
		UPD7801_NAME(SkipIf)(c, c->psw & UPD7801_CY);
		return v;
	case 8:
		return UPD7801_NAME(Add)(c, a, b, 0);
	case 9:
		v = UPD7801_NAME(Logic)(c, a & b);
		UPD7801_NAME(SkipIf)(c, v != 0);
		return v;
	case 10:
		return UPD7801_NAME(Add)(c, a, b, c->psw & UPD7801_CY);
	case 11:
		v = UPD7801_NAME(Logic)(c, a & b);
		UPD7801_NAME(SkipIf)(c, v == 0);
		return v;
	case 12:
		return UPD7801_NAME(Sub)(c, a, b, 0);
	case 13:
		v = UPD7801_NAME(Sub)(c, a, b, 0);
		UPD7801_NAME(SkipIf)(c, v != 0);
		return v;
	case 14:
		return UPD7801_NAME(Sub)(c, a, b, c->psw & UPD7801_CY);
	default:
		v = UPD7801_NAME(Sub)(c, a, b, 0);
		UPD7801_NAME(SkipIf)(c, v == 0);
		return v;
	}
}

// INR and INRW (skip on the carry) and DCR and DCRW (skip on the borrow): Z and HC set, CY kept
static inline uint8_t UPD7801_NAME(Step1)(struct Upd7801* c, uint8_t v, bool up) {
	uint8_t const cy = c->psw & UPD7801_CY;
	uint8_t const w = up ? UPD7801_NAME(Add)(c, v, 1, 0) : UPD7801_NAME(Sub)(c, v, 1, 0);
	c->psw = (uint8_t) ((c->psw & ~UPD7801_CY) | (c->psw & UPD7801_CY ? UPD7801_SK : 0) | cy);
	return w;
}

// The rotates and shifts by bits 2-0 of their second byte: bit 0 right, bit 1 C (else A), bit 2 a shift
// (0 comes in) rather than a rotate through CY; CY gets the bit going out, and Z is kept
static inline void UPD7801_NAME(Rotate)(struct Upd7801* c, unsigned kind) {
	uint8_t* const r = &c->r[(kind & 2) ? UPD7801_C : UPD7801_A];
	unsigned const in = (kind & 4) ? 0 : (c->psw & UPD7801_CY);
	unsigned const out = (kind & 1) ? (*r & 1u) : (unsigned) (*r >> 7);
	*r = (kind & 1) ? (uint8_t) (*r >> 1 | in << 7) : (uint8_t) (*r << 1 | in);
	c->psw = (uint8_t) ((c->psw & ~UPD7801_CY) | out);
}

// What the chip drives on a port's pins: the latch on output pins, 1 on input pins; on port C, PC3-PC6 in
// their control modes give SAK (ACK's complement), TO, IO/M (0) and HLDA (0)
static inline uint8_t UPD7801_NAME(PortOut)(const struct Upd7801* c, unsigned port) {
	if (port == UPD7801_PA) {
		return c->port[0];
	}
	if (port == UPD7801_PB) {
		return (uint8_t) (c->port[1] | c->mb);
	}
	uint8_t const control = (uint8_t) (~c->mc & 0x78);
	uint8_t const signals = (uint8_t) ((c->ack ? 0 : 0x08) | (c->to ? 0x10 : 0));
	return (uint8_t) (((c->port[2] | 0x84 | (c->mc & 3)) & ~control) | (signals & control));
}

static inline void UPD7801_NAME(PortChanged)(UPD7801_BUS* m, struct Upd7801* c, unsigned port) {
	UPD7801_PORT_WRITE(m, port, UPD7801_NAME(PortOut)(c, port));
}

// A port read: input pins from outside, output pins as driven
static inline uint8_t UPD7801_NAME(PortIn)(UPD7801_BUS* m, struct Upd7801* c, unsigned port) {
	if (port == UPD7801_PA) {
		return c->port[0];
	}
	if (port == UPD7801_PB) {
		return c->mb ? (uint8_t) (((uint8_t) (UPD7801_PORT_READ(m, UPD7801_PB)) & c->mb) | (c->port[1] & ~c->mb))
			: c->port[1];
	}
	uint8_t const in = (uint8_t) (0x84 | (c->mc & 3));
	return (uint8_t) (((uint8_t) (UPD7801_PORT_READ(m, UPD7801_PC)) & in) | (UPD7801_NAME(PortOut)(c, UPD7801_PC) & ~in));
}

// The special registers sr2 by number: PA, PB, PC, MK
static inline uint8_t UPD7801_NAME(Special)(UPD7801_BUS* m, struct Upd7801* c, unsigned n) {
	return n < 3 ? UPD7801_NAME(PortIn)(m, c, n) : c->mk;
}

static inline void UPD7801_NAME(SetSpecial)(UPD7801_BUS* m, struct Upd7801* c, unsigned n, uint8_t v) {
	if (n < 3) {
		c->port[n] = v;
		UPD7801_NAME(PortChanged)(m, c, n);
	} else {
		c->mk = v;
	}
}

// The ACK flip-flop changed: SAK follows on PC3 in its control mode
static inline void UPD7801_NAME(SetAck)(UPD7801_BUS* m, struct Upd7801* c, bool ack) {
	if (c->ack != ack) {
		c->ack = ack;
		if (!(c->mc & 0x08)) {
			UPD7801_NAME(PortChanged)(m, c, UPD7801_PC);
		}
	}
}

// The timer flip-flop changed: TO follows on PC4 in its control mode
static inline void UPD7801_NAME(SetTo)(UPD7801_BUS* m, struct Upd7801* c, bool to) {
	if (c->to != to) {
		c->to = to;
		if (!(c->mc & 0x10)) {
			UPD7801_NAME(PortChanged)(m, c, UPD7801_PC);
		}
	}
}

// The timer's counter borrowed (more than once if a Step outlasted its count): INTT asked for, the timer
// flip-flop reset, the count reloaded from TM0 and TM1
static __attribute__((noinline)) void UPD7801_NAME(Borrow)(UPD7801_BUS* m, struct Upd7801* c) {
	int32_t const period = (int32_t) ((((c->tm1 & 15u) << 8) | c->tm0) + 1) * 8;
	do {
		c->timer += period;
	} while (c->timer <= 0);
	c->irq |= UPD7801_INTT;
	UPD7801_NAME(SetTo)(m, c, false);
}

// A serial transfer's eighth clock: the byte exchanged, INTS asked for, the ACK flip-flop set (SAK low)
static __attribute__((noinline)) void UPD7801_NAME(Shifted)(UPD7801_BUS* m, struct Upd7801* c) {
	c->serial = 0;
	c->s = (uint8_t) (UPD7801_SERIAL(m, c->s));
	c->irq |= UPD7801_INTS;
	UPD7801_NAME(SetAck)(m, c, true);
}

// The timer and the serial port run on by states
static inline int UPD7801_NAME(Run)(UPD7801_BUS* m, struct Upd7801* c, int states) {
	if (c->timerOn) {
		c->timer -= states;
		if (c->timer <= 0) {
			UPD7801_NAME(Borrow)(m, c);
		}
	}
	if (c->serial) {
		c->serial = (int16_t) (c->serial - states);
		if (c->serial <= 0) {
			UPD7801_NAME(Shifted)(m, c);
		}
	}
	return states;
}

// A skipped instruction's clock cycles (by the first byte; 0 for the prefixes) and length in bits 6-5
#define UPD7801_SKIPPED(states, length) ((states) | (length) << 5)
static const uint8_t UPD7801_NAME(Skipped)[256] = {
#define S UPD7801_SKIPPED
	// 00-0F: NOP, HLT, INX SP, DCX SP, LXI SP, ANIW, -, ANI A, RET, SIO, MOV A,r1
	S(4, 1), S(6, 1), S(7, 1), S(7, 1), S(10, 3), S(16, 3), S(4, 1), S(7, 2),
	S(11, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1),
	// 10-1F: EX, EXX, INX BC, DCX BC, LXI BC, ORIW, XRI A, ORI A, RETS, STM, MOV r1,A
	S(4, 1), S(4, 1), S(7, 1), S(7, 1), S(10, 3), S(16, 3), S(7, 2), S(7, 2),
	S(11, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(4, 1),
	// 20-2F: INRW, TABLE, INX DE, DCX DE, LXI DE, GTIW, ADINC A, GTI A, LDAW, LDAX
	S(13, 2), S(19, 1), S(7, 1), S(7, 1), S(10, 3), S(13, 3), S(7, 2), S(7, 2),
	S(10, 2), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1),
	// 30-3F: DCRW, BLOCK, INX HL, DCX HL, LXI HL, LTIW, SUINB A, LTI A, STAW, STAX
	S(13, 2), S(13, 1), S(7, 1), S(7, 1), S(10, 3), S(13, 3), S(7, 2), S(7, 2),
	S(10, 2), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1), S(7, 1),
	// 40-4F: -, INR, CALL, ONIW, ADI A, ONI A, (48), MVIX, (4C), (4D), JRE
	S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(16, 3), S(13, 3), S(7, 2), S(7, 2),
	0, S(10, 2), S(10, 2), S(10, 2), 0, 0, S(13, 2), S(13, 2),
	// 50-5F: -, DCR, JMP, OFFIW, ACI A, OFFI A, BIT
	S(4, 1), S(4, 1), S(4, 1), S(4, 1), S(10, 3), S(13, 3), S(7, 2), S(7, 2),
	S(10, 2), S(10, 2), S(10, 2), S(10, 2), S(10, 2), S(10, 2), S(10, 2), S(10, 2),
	// 60-6F: (60), DAA, RETI, CALB, (64), NEIW, SUI A, NEI A, MVI
	0, S(4, 1), S(15, 1), S(13, 1), 0, S(13, 3), S(7, 2), S(7, 2),
	S(7, 2), S(7, 2), S(7, 2), S(7, 2), S(7, 2), S(7, 2), S(7, 2), S(7, 2),
	// 70-7F: (70), MVIW, SOFTI, JB, (74), EQIW, SBI A, EQI A, CALF
	0, S(13, 3), S(19, 1), S(4, 1), 0, S(13, 3), S(7, 2), S(7, 2),
	S(16, 2), S(16, 2), S(16, 2), S(16, 2), S(16, 2), S(16, 2), S(16, 2), S(16, 2),
	// 80-BF: CALT
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1), S(19, 1),
	// C0-FF: JR
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
	S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1), S(13, 1),
#undef S
};

// The instruction after one that set SK: its length passed over, its clock cycles taken, nothing else done
// but SK cleared and L1 and L0 cleared as it would clear them. A prefix's second byte is read to know
// the instruction; the rest of its bytes aren't.
static __attribute__((noinline)) int UPD7801_NAME(Skip)(UPD7801_BUS* m, struct Upd7801* c, uint8_t op) {
	uint8_t const keep = op == 0x69 ? UPD7801_L1 : (op == 0x6F || op == 0x34) ? UPD7801_L0 : 0;
	c->psw = (uint8_t) ((c->psw & ~(UPD7801_SK | UPD7801_L1 | UPD7801_L0)) | (c->psw & keep));
	unsigned states = UPD7801_NAME(Skipped)[op] & 31, length = UPD7801_NAME(Skipped)[op] >> 5, fetched = 1;
	if (!states) {
		uint8_t const op2 = UPD7801_NAME(Fetch)(m, c);
		unsigned const code = (op2 >> 3) & 15, low = op2 & 7;
		fetched = 2;
		states = 8;
		length = 2;
		switch (op) {
		case 0x48:
			if ((op2 & 0xCE) == 0x0E) {
				states = (op2 & 1) ? 15 : 17;
			} else if (op2 == 0x2C || op2 == 0x2D || op2 == 0x3C) {
				states = 11;
			} else if (op2 == 0x38 || op2 == 0x39) {
				states = 17;
			}
			break;
		case 0x4C:
			states = (op2 < 0xC4 || op2 == 0xC8) ? 10 : 8;
			break;
		case 0x4D:
			states = op2 <= 0xC8 ? 10 : 8;
			break;
		case 0x64:
			if (code && !(op2 & 0x80)) {
				states = 11, length = 3;
			} else if (code && low < 4) {
				states = UPD7801_STORES(code) ? 17 : 14, length = 3;
			}
			break;
		case 0x70:
			if ((op2 & 0xCE) == 0x0E) {
				states = 20, length = 4;
			} else if ((op2 >= 0x68 && op2 <= 0x6F) || (op2 >= 0x78 && op2 <= 0x7F)) {
				states = 17, length = 4;
			} else if (op2 >= 0x88 && low) {
				states = 11;
			}
			break;
		case 0x74:
			if (op2 >= 0x88 && !low) {
				states = 14, length = 3;
			}
			break;
		default: // 60
			break;
		}
	}
	c->pc = (uint16_t) (c->pc + length - fetched);
	return UPD7801_NAME(Run)(m, c, (int) states);
}

static __attribute__((cold, unused)) void UPD7801_NAME(Reset)(struct Upd7801* c) {
	// What RESET does by the data sheet: interrupts disabled and their requests cleared, HALT ended, mode B
	// and mode C FF (port B in, port C's outputs low), every flag 0, the timer's count FFF and its
	// flip-flop reset, the ACK flip-flop set, PC 0. The registers, SP, TM0, TM1, the serial register and
	// the RAM are kept: the data sheet doesn't name them, and a machine starts from a zeroed struct. See
	// the notes for the mask register, the latches and INT1 and INT2's edges.
	c->pc = 0;
	c->psw = 0;
	c->ie = c->eiHold = c->halted = false;
	c->irq = 0;
	c->lines = 0x06;
	c->mb = c->mc = 0xFF;
	c->mk = 0xFF;
	memset(c->port, 0, sizeof(c->port));
	c->timerOn = c->to = false;
	c->timer = 0x1000 * 8;
	c->serial = 0;
	c->ack = true;
	c->peMode = UPD7801_PE_BUS;
}

// After a save state is put back into c: what a crafted state could leave wrong is put right, and a state
// the chip saved stays as it was. The bools are read as bytes and made 0 or 1.
static __attribute__((cold, unused)) void UPD7801_NAME(Loaded)(struct Upd7801* c) {
	bool* const flags[] = { &c->timerOn, &c->to, &c->ack, &c->ie, &c->eiHold, &c->halted };
	_Static_assert(sizeof(bool) == 1, "a bool is a byte");
	for (unsigned n = 0; n < sizeof(flags) / sizeof(flags[0]); n++) {
		unsigned char b;
		memcpy(&b, flags[n], 1);
		*flags[n] = b != 0;
	}
	c->psw &= 0x7D;
	c->irq &= 0x1F;
	c->lines &= 0x06;
	if (c->peMode > UPD7801_PE_PORT) {
		c->peMode = UPD7801_PE_PORT;
	}
	if (c->timer < 1 || c->timer > 0x1000 * 8) {
		c->timer = c->timer < 1 ? 1 : 0x1000 * 8;
	}
	if (c->serial < 0 || c->serial > 16) {
		c->serial = c->serial < 0 ? 0 : 16;
	}
}

static inline int UPD7801_NAME(Step)(UPD7801_BUS* m, struct Upd7801* c) {
	// A request standing as the last instruction ended (seen before it, or the timer's or the serial
	// port's during it) is taken now
	unsigned const pending = c->irq & ~c->mk & 0x1F;
	if (pending) {
		c->halted = false;
		if (c->ie && !c->eiHold) {
			unsigned const source = pending & -pending;
			c->irq = (uint8_t) (c->irq & ~source);
			c->sp--;
			UPD7801_NAME(Write)(m, c, c->sp, c->psw);
			UPD7801_NAME(Push)(m, c, c->pc);
			c->ie = false;
			c->psw &= (uint8_t) ~(UPD7801_SK | UPD7801_L1 | UPD7801_L0);
			c->pc = (uint16_t) (source << 2);
			return UPD7801_NAME(Run)(m, c, 19);
		}
	}
	{
		// The interrupt inputs: INT0's level, INT1's rising edge, INT2's edge by ES. The instruction about to
		// run sees what's latched here (SKIT and SKNIT can take it) before it can be taken.
		unsigned const lines = (unsigned) (UPD7801_INT_LINES(m)) & 7;
		unsigned const edges = (c->mk & UPD7801_ES) ? lines & ~c->lines : ~lines & c->lines;
		c->irq = (uint8_t) ((c->irq & ~UPD7801_INT0) | (lines & 1) | ((lines & ~c->lines & 2) ? UPD7801_INT1 : 0)
			| ((edges & 4) ? UPD7801_INT2 : 0));
		c->lines = (uint8_t) (lines & 6);
	}
	c->eiHold = false;
	if (c->halted) {
		return UPD7801_NAME(Run)(m, c, 4);
	}
	uint8_t const op = UPD7801_NAME(Fetch)(m, c);
	uint8_t const old = c->psw;
	if ((old & UPD7801_SK) && op != 0x72) {
		return UPD7801_NAME(Skip)(m, c, op);
	}
	// L1 and L0 last one instruction (MVI A, MVI L and LXI H set them again)
	c->psw = (uint8_t) (old & ~(UPD7801_L1 | UPD7801_L0));
	uint8_t* const r = c->r;
	int states;
	uint8_t op2, v;
	uint16_t a;
	switch (op) {
	case 0x00: // NOP
		states = 4;
		break;
	case 0x01: // HLT: the wait until a request its mask lets through, or reset
		c->halted = true;
		states = 6;
		break;
	case 0x02: // INX SP
		c->sp++;
		states = 7;
		break;
	case 0x03: // DCX SP
		c->sp--;
		states = 7;
		break;
	case 0x04: // LXI SP,word
		c->sp = UPD7801_NAME(Fetch16)(m, c);
		states = 10;
		break;
	case 0x05: case 0x15: case 0x25: case 0x35: case 0x45: case 0x55: case 0x65: case 0x75: {
		// ANIW, ORIW, GTIW, LTIW, ONIW, OFFIW, NEIW, EQIW wa,byte: (V,wa) with the byte, ANIW and ORIW
		// writing it back
		unsigned const code = (op >> 3) | 1;
		a = UPD7801_NAME(Working)(m, c);
		v = UPD7801_NAME(Fetch)(m, c);
		v = UPD7801_NAME(Alu)(c, code, UPD7801_NAME(Read)(m, c, a), v);
		if (UPD7801_STORES(code)) {
			UPD7801_NAME(Write)(m, c, a, v);
			states = 16;
		} else {
			states = 13;
		}
		break;
	}
	case 0x07: case 0x16: case 0x17: case 0x26: case 0x27: case 0x36: case 0x37: case 0x46: case 0x47:
	case 0x56: case 0x57: case 0x66: case 0x67: case 0x76: case 0x77: {
		// ANI, XRI, ORI, ADINC, GTI, SUINB, LTI, ADI, ONI, ACI, OFFI, SUI, NEI, SBI, EQI A,byte
		unsigned const code = (op >> 3) | (op & 1);
		v = UPD7801_NAME(Alu)(c, code, r[UPD7801_A], UPD7801_NAME(Fetch)(m, c));
		if (UPD7801_STORES(code)) {
			r[UPD7801_A] = v;
		}
		states = 7;
		break;
	}
	case 0x08: // RET
		c->pc = UPD7801_NAME(Pop)(m, c);
		states = 11;
		break;
	case 0x09: // SIO: eight serial clocks at the internal clock's 1 MHz (two states each)
		c->serial = 16;
		states = 4;
		break;
	case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: // MOV A,r1
		r[UPD7801_A] = r[op & 7];
		states = 4;
		break;
	case 0x10: // EX: V and A with V' and A'
		for (unsigned n = UPD7801_V; n <= UPD7801_A; n++) {
			v = r[n], r[n] = c->alt[n], c->alt[n] = v;
		}
		states = 4;
		break;
	case 0x11: // EXX: BC, DE and HL with their alternates
		for (unsigned n = UPD7801_B; n <= UPD7801_L; n++) {
			v = r[n], r[n] = c->alt[n], c->alt[n] = v;
		}
		states = 4;
		break;
	case 0x12: case 0x22: case 0x32: // INX rp
		UPD7801_NAME(SetPair)(c, op >> 3, (uint16_t) (UPD7801_PAIR(op >> 3) + 1));
		states = 7;
		break;
	case 0x13: case 0x23: case 0x33: // DCX rp
		UPD7801_NAME(SetPair)(c, op >> 3, (uint16_t) (UPD7801_PAIR(op >> 3) - 1));
		states = 7;
		break;
	case 0x14: case 0x24: // LXI rp,word
		UPD7801_NAME(SetPair)(c, op >> 3, UPD7801_NAME(Fetch16)(m, c));
		states = 10;
		break;
	case 0x34: // LXI H,word: L0 set; passed over after MVI L or LXI H (L0 already set)
		if (old & UPD7801_L0) {
			c->pc = (uint16_t) (c->pc + 2);
		} else {
			UPD7801_NAME(SetPair)(c, UPD7801_H, UPD7801_NAME(Fetch16)(m, c));
		}
		c->psw |= UPD7801_L0;
		states = 10;
		break;
	case 0x18: // RETS: a return, and the instruction there skipped
		c->pc = UPD7801_NAME(Pop)(m, c);
		c->psw |= UPD7801_SK;
		states = 11;
		break;
	case 0x19: // STM: the count loaded from TM0 and TM1 and started, the timer flip-flop set
		c->timer = (int32_t) ((((c->tm1 & 15u) << 8) | c->tm0) + 1) * 8;
		c->timerOn = true;
		UPD7801_NAME(SetTo)(m, c, true);
		states = 4;
		break;
	case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: // MOV r1,A
		r[op & 7] = r[UPD7801_A];
		states = 4;
		break;
	case 0x20: case 0x30: // INRW and DCRW wa: skip on the carry or borrow
		a = UPD7801_NAME(Working)(m, c);
		UPD7801_NAME(Write)(m, c, a, UPD7801_NAME(Step1)(c, UPD7801_NAME(Read)(m, c, a), op == 0x20));
		states = 13;
		break;
	case 0x21: // TABLE: C and B from the byte A after the next instruction's address plus one, and the next
		a = (uint16_t) (c->pc + 1 + r[UPD7801_A]);
		r[UPD7801_C] = UPD7801_NAME(Read)(m, c, a);
		r[UPD7801_B] = UPD7801_NAME(Read)(m, c, (uint16_t) (a + 1));
		states = 19;
		break;
	case 0x28: // LDAW wa
		r[UPD7801_A] = UPD7801_NAME(Read)(m, c, UPD7801_NAME(Working)(m, c));
		states = 10;
		break;
	case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x2F: // LDAX rpa
		r[UPD7801_A] = UPD7801_NAME(Read)(m, c, UPD7801_NAME(Indirect)(c, op & 7));
		states = 7;
		break;
	case 0x31: { // BLOCK: (DE)+ from (HL)+ and C counted down, one byte a Step: until C borrows, PC stays
		uint16_t const de = UPD7801_PAIR(UPD7801_D), hl = UPD7801_PAIR(UPD7801_H);
		UPD7801_NAME(Write)(m, c, de, UPD7801_NAME(Read)(m, c, hl));
		UPD7801_NAME(SetPair)(c, UPD7801_D, (uint16_t) (de + 1));
		UPD7801_NAME(SetPair)(c, UPD7801_H, (uint16_t) (hl + 1));
		if (r[UPD7801_C]-- != 0) {
			c->pc--;
		}
		states = 13;
		break;
	}
	case 0x38: // STAW wa
		UPD7801_NAME(Write)(m, c, UPD7801_NAME(Working)(m, c), r[UPD7801_A]);
		states = 10;
		break;
	case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F: // STAX rpa
		UPD7801_NAME(Write)(m, c, UPD7801_NAME(Indirect)(c, op & 7), r[UPD7801_A]);
		states = 7;
		break;
	case 0x41: case 0x42: case 0x43: // INR r2: skip on the carry
		r[op & 3] = UPD7801_NAME(Step1)(c, r[op & 3], true);
		states = 4;
		break;
	case 0x51: case 0x52: case 0x53: // DCR r2: skip on the borrow
		r[op & 3] = UPD7801_NAME(Step1)(c, r[op & 3], false);
		states = 4;
		break;
	case 0x44: // CALL word
		UPD7801_NAME(Call)(m, c, UPD7801_NAME(Fetch16)(m, c));
		states = 16;
		break;
	case 0x48:
		op2 = UPD7801_NAME(Fetch)(m, c);
		states = 8;
		switch (op2) {
		case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: // SKIT f: skip if it's asked for; cleared
			v = (uint8_t) (1u << op2);
			UPD7801_NAME(SkipIf)(c, c->irq & v);
			c->irq &= (uint8_t) ~v;
			break;
		case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: // SKNIT f: skip if it isn't, else cleared
			v = (uint8_t) (1u << (op2 & 7));
			UPD7801_NAME(SkipIf)(c, !(c->irq & v));
			c->irq &= (uint8_t) ~v;
			break;
		case 0x0A: // SKC
			UPD7801_NAME(SkipIf)(c, c->psw & UPD7801_CY);
			break;
		case 0x1A: // SKNC
			UPD7801_NAME(SkipIf)(c, !(c->psw & UPD7801_CY));
			break;
		case 0x0C: // SKZ
			UPD7801_NAME(SkipIf)(c, c->psw & UPD7801_Z);
			break;
		case 0x1C: // SKNZ
			UPD7801_NAME(SkipIf)(c, !(c->psw & UPD7801_Z));
			break;
		case 0x0E: case 0x1E: case 0x2E: case 0x3E: // PUSH rp1 (VA, BC, DE, HL)
			UPD7801_NAME(Push)(m, c, UPD7801_PAIR((op2 >> 3) & 6));
			states = 17;
			break;
		case 0x0F: case 0x1F: case 0x2F: case 0x3F: // POP rp1
			UPD7801_NAME(SetPair)(c, (op2 >> 3) & 6, UPD7801_NAME(Pop)(m, c));
			states = 15;
			break;
		case 0x20: // EI: interrupts let in after the next instruction
			c->ie = c->eiHold = true;
			break;
		case 0x24: // DI
			c->ie = c->eiHold = false;
			break;
		case 0x2A: // CLC
			c->psw &= (uint8_t) ~UPD7801_CY;
			break;
		case 0x2B: // STC
			c->psw |= UPD7801_CY;
			break;
		case 0x2C: // PEN: B's high four bits on PE15-PE12, the rest an address bus
			c->peMode = UPD7801_PE_NIBBLE;
			c->pe = (uint16_t) ((r[UPD7801_B] & 0xF0) << 8);
			UPD7801_PORT_E(m, c->peMode, c->pe);
			states = 11;
			break;
		case 0x2D: // PEX: B on PE15-PE8, C on PE7-PE0
			c->peMode = UPD7801_PE_PORT;
			c->pe = UPD7801_PAIR(UPD7801_B);
			UPD7801_PORT_E(m, c->peMode, c->pe);
			states = 11;
			break;
		case 0x3C: // PER: port E the address bus
			c->peMode = UPD7801_PE_BUS;
			UPD7801_PORT_E(m, c->peMode, c->pe);
			states = 11;
			break;
		case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
			// RAL, RAR, RCL, RCR, SHAL, SHAR, SHCL, SHCR
			UPD7801_NAME(Rotate)(c, op2 & 7);
			break;
		case 0x38: // RLD: (HL)'s low digit to its high, A's low digit to (HL)'s low, (HL)'s high to A's low
			a = UPD7801_PAIR(UPD7801_H);
			v = UPD7801_NAME(Read)(m, c, a);
			UPD7801_NAME(Write)(m, c, a, (uint8_t) (v << 4 | (r[UPD7801_A] & 15)));
			r[UPD7801_A] = (uint8_t) ((r[UPD7801_A] & 0xF0) | v >> 4);
			states = 17;
			break;
		case 0x39: // RRD: A's low digit to (HL)'s high, (HL)'s high to its low, (HL)'s low to A's low
			a = UPD7801_PAIR(UPD7801_H);
			v = UPD7801_NAME(Read)(m, c, a);
			UPD7801_NAME(Write)(m, c, a, (uint8_t) (r[UPD7801_A] << 4 | v >> 4));
			r[UPD7801_A] = (uint8_t) ((r[UPD7801_A] & 0xF0) | (v & 15));
			states = 17;
			break;
		default: // what the data sheet doesn't list: two bytes, nothing done
			break;
		}
		break;
	case 0x49: case 0x4A: case 0x4B: // MVIX rpa1,byte
		v = UPD7801_NAME(Fetch)(m, c);
		UPD7801_NAME(Write)(m, c, UPD7801_NAME(Indirect)(c, op & 3), v);
		states = 10;
		break;
	case 0x4C:
		op2 = UPD7801_NAME(Fetch)(m, c);
		states = 10;
		if (op2 < 0xC0) { // IN byte: from B and the byte
			r[UPD7801_A] = (uint8_t) (UPD7801_IN(m, (uint16_t) (r[UPD7801_B] << 8 | op2)));
		} else if (op2 < 0xC3) { // MOV A,PA / PB / PC
			r[UPD7801_A] = UPD7801_NAME(PortIn)(m, c, op2 & 3);
		} else if (op2 == 0xC3) { // MOV A,MK
			r[UPD7801_A] = c->mk;
		} else if (op2 == 0xC8) { // MOV A,S: SAK high
			r[UPD7801_A] = c->s;
			UPD7801_NAME(SetAck)(m, c, false);
		} else {
			states = 8;
		}
		break;
	case 0x4D:
		op2 = UPD7801_NAME(Fetch)(m, c);
		v = r[UPD7801_A];
		states = 10;
		if (op2 < 0xC0) { // OUT byte
			UPD7801_OUT(m, (uint16_t) (r[UPD7801_B] << 8 | op2), v);
		} else if (op2 < 0xC4) { // MOV PA / PB / PC / MK,A
			UPD7801_NAME(SetSpecial)(m, c, op2 & 3, v);
		} else if (op2 == 0xC4) { // MOV MB,A
			c->mb = v;
			UPD7801_NAME(PortChanged)(m, c, UPD7801_PB);
		} else if (op2 == 0xC5) { // MOV MC,A
			c->mc = v;
			UPD7801_NAME(PortChanged)(m, c, UPD7801_PC);
		} else if (op2 == 0xC6) { // MOV TM0,A
			c->tm0 = v;
		} else if (op2 == 0xC7) { // MOV TM1,A
			c->tm1 = v;
		} else if (op2 == 0xC8) { // MOV S,A: SAK high
			c->s = v;
			UPD7801_NAME(SetAck)(m, c, false);
		} else {
			states = 8;
		}
		break;
	case 0x4E: case 0x4F: // JRE: nine bits, the opcode's bit 0 the sign, from the next instruction
		v = UPD7801_NAME(Fetch)(m, c);
		c->pc = (uint16_t) (c->pc + v - ((op & 1) << 8));
		states = 13;
		break;
	case 0x54: // JMP word
		c->pc = UPD7801_NAME(Fetch16)(m, c);
		states = 10;
		break;
	case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: // BIT bit,wa
		v = UPD7801_NAME(Read)(m, c, UPD7801_NAME(Working)(m, c));
		UPD7801_NAME(SkipIf)(c, (v >> (op & 7)) & 1);
		states = 10;
		break;
	case 0x60: {
		// The arithmetic and logic group on registers: 08-7F r,A (r with A, kept in r), 88-FF A,r
		op2 = UPD7801_NAME(Fetch)(m, c);
		unsigned const code = (op2 >> 3) & 15, n = op2 & 7;
		if (op2 & 0x80) {
			if (code) {
				v = UPD7801_NAME(Alu)(c, code, r[UPD7801_A], r[n]);
				if (UPD7801_STORES(code)) {
					r[UPD7801_A] = v;
				}
			}
		} else if (code && code != 9 && code != 11) {
			v = UPD7801_NAME(Alu)(c, code, r[n], r[UPD7801_A]);
			if (UPD7801_STORES(code)) {
				r[n] = v;
			}
		}
		states = 8;
		break;
	}
	case 0x61: { // DAA: six added to a digit past 9 or that carried, after the decimal adjust table
		uint8_t const cy = c->psw & UPD7801_CY;
		unsigned const low = r[UPD7801_A] & 15u, high = r[UPD7801_A] >> 4;
		unsigned adjust;
		if (!(c->psw & UPD7801_HC)) {
			adjust = low < 10 ? (high >= 10 || cy ? 0x60 : 0x00) : (high < 9 && !cy ? 0x06 : 0x66);
		} else {
			adjust = low < 3 ? (high < 10 && !cy ? 0x06 : 0x66) : 0x00;
		}
		r[UPD7801_A] = UPD7801_NAME(Add)(c, r[UPD7801_A], (uint8_t) adjust, 0);
		c->psw |= cy;
		states = 4;
		break;
	}
	case 0x62: // RETI: PC, then PSW, from the stack
		c->pc = UPD7801_NAME(Pop)(m, c);
		c->psw = UPD7801_NAME(Read)(m, c, c->sp) & 0x7D;
		c->sp++;
		states = 15;
		break;
	case 0x63: // CALB: to BC
		UPD7801_NAME(Call)(m, c, UPD7801_PAIR(UPD7801_B));
		states = 13;
		break;
	case 0x64: {
		// The arithmetic and logic group with an immediate byte: 08-7F on r (11 states), 88-FB on PA, PB,
		// PC and MK (17 when written back, 14 for the compares)
		op2 = UPD7801_NAME(Fetch)(m, c);
		unsigned const code = (op2 >> 3) & 15, n = op2 & 7;
		if (!code || ((op2 & 0x80) && n > 3)) {
			states = 8;
			break;
		}
		v = UPD7801_NAME(Fetch)(m, c);
		if (!(op2 & 0x80)) {
			v = UPD7801_NAME(Alu)(c, code, r[n], v);
			if (UPD7801_STORES(code)) {
				r[n] = v;
			}
			states = 11;
		} else {
			v = UPD7801_NAME(Alu)(c, code, UPD7801_NAME(Special)(m, c, n), v);
			if (UPD7801_STORES(code)) {
				UPD7801_NAME(SetSpecial)(m, c, n, v);
				states = 17;
			} else {
				states = 14;
			}
		}
		break;
	}
	case 0x68: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: // MVI r,byte
		r[op & 7] = UPD7801_NAME(Fetch)(m, c);
		states = 7;
		break;
	case 0x69: case 0x6F: { // MVI A and MVI L: passed over after one that set their string flag
		uint8_t const flag = op == 0x69 ? UPD7801_L1 : UPD7801_L0;
		if (old & flag) {
			c->pc++;
		} else {
			r[op & 7] = UPD7801_NAME(Fetch)(m, c);
		}
		c->psw |= flag;
		states = 7;
		break;
	}
	case 0x70:
		op2 = UPD7801_NAME(Fetch)(m, c);
		if (op2 >= 0x88 && (op2 & 7)) { // the arithmetic and logic group, A with (rpa)
			unsigned const code = (op2 >> 3) & 15;
			v = UPD7801_NAME(Read)(m, c, UPD7801_NAME(Indirect)(c, op2 & 7));
			v = UPD7801_NAME(Alu)(c, code, r[UPD7801_A], v);
			if (UPD7801_STORES(code)) {
				r[UPD7801_A] = v;
			}
			states = 11;
		} else if ((op2 & 0xCE) == 0x0E) { // SSPD, LSPD, SBCD, LBCD, SDED, LDED, SHLD, LHLD word
			unsigned const n = (op2 >> 3) & 6;
			a = UPD7801_NAME(Fetch16)(m, c);
			if (op2 & 1) {
				uint16_t const w = UPD7801_NAME(Read16)(m, c, a);
				if (n) {
					UPD7801_NAME(SetPair)(c, n, w);
				} else {
					c->sp = w;
				}
			} else {
				uint16_t const w = n ? UPD7801_PAIR(n) : c->sp;
				UPD7801_NAME(Write)(m, c, a, (uint8_t) w);
				UPD7801_NAME(Write)(m, c, (uint16_t) (a + 1), (uint8_t) (w >> 8));
			}
			states = 20;
		} else if (op2 >= 0x68 && op2 <= 0x6F) { // MOV r,word
			r[op2 & 7] = UPD7801_NAME(Read)(m, c, UPD7801_NAME(Fetch16)(m, c));
			states = 17;
		} else if (op2 >= 0x78 && op2 <= 0x7F) { // MOV word,r
			UPD7801_NAME(Write)(m, c, UPD7801_NAME(Fetch16)(m, c), r[op2 & 7]);
			states = 17;
		} else {
			states = 8;
		}
		break;
	case 0x71: // MVIW wa,byte
		a = UPD7801_NAME(Working)(m, c);
		UPD7801_NAME(Write)(m, c, a, UPD7801_NAME(Fetch)(m, c));
		states = 13;
		break;
	case 0x72: // SOFTI: PSW and PC pushed, to 0060 (run even with SK set; see the notes)
		c->sp--;
		UPD7801_NAME(Write)(m, c, c->sp, c->psw);
		UPD7801_NAME(Push)(m, c, c->pc);
		c->psw &= (uint8_t) ~UPD7801_SK;
		c->pc = 0x0060;
		states = 19;
		break;
	case 0x73: // JB: to BC
		c->pc = UPD7801_PAIR(UPD7801_B);
		states = 4;
		break;
	case 0x74:
		op2 = UPD7801_NAME(Fetch)(m, c);
		if (op2 >= 0x88 && !(op2 & 7)) { // the arithmetic and logic group, A with (V,wa)
			unsigned const code = (op2 >> 3) & 15;
			v = UPD7801_NAME(Alu)(c, code, r[UPD7801_A], UPD7801_NAME(Read)(m, c, UPD7801_NAME(Working)(m, c)));
			if (UPD7801_STORES(code)) {
				r[UPD7801_A] = v;
			}
			states = 14;
		} else {
			states = 8;
		}
		break;
	case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: // CALF: 0800-0FFF
		v = UPD7801_NAME(Fetch)(m, c);
		UPD7801_NAME(Call)(m, c, (uint16_t) (0x0800 | (op & 7) << 8 | v));
		states = 16;
		break;
	case 0x80 ... 0xBF: // CALT: through the table's word at 0080 plus twice the opcode's low six bits
		a = UPD7801_NAME(Read16)(m, c, (uint16_t) (0x80 + 2 * (op & 0x3F)));
		UPD7801_NAME(Call)(m, c, a);
		states = 19;
		break;
	case 0xC0 ... 0xFF: // JR: -32 to +31 from the next instruction
		c->pc = (uint16_t) (c->pc + ((op & 0x3F) ^ 0x20) - 0x20);
		states = 13;
		break;
	default: // 06, 40, 50, which the data sheet doesn't list: one byte, nothing done
		states = 4;
		break;
	}
	return UPD7801_NAME(Run)(m, c, states);
}

// Notes on where NEC's data sheet is silent, and where MAME's upd7810 (0.289, its upd7801_device) differs:
// 1. The data sheet gives no opcodes; the encodings are MAME's tables, checked against the data sheet's
//    mnemonics, lengths and operand lists.
// 2. GTA r,A (60 28-2F) isn't in the data sheet's table, an apparent omission (every other compare has
//    its r,A form); it runs as MAME has it.
// 3. JRE takes 13 states, the data sheet's; MAME 17.
// 4. A skipped instruction takes the clock cycles it would have run in, as MAME has it; the data sheet
//    gives only RETS's "11+a". MAME takes CALB (63) as two bytes when skipping it; it's one, as the data
//    sheet says.
// 5. SOFTI runs even when SK is set, as MAME has it; the data sheet is silent. It pushes PSW with SK and
//    clears SK, so RETI comes back into the skip; MAME leaves SK set, skipping the handler's first
//    instruction. The data sheet's SIRQ, which SOFTI sets and RETI clears, has no effect it describes, and
//    none here (as in MAME). SOFTI leaves the interrupt enable alone, as in MAME.
// 6. The interrupt priority is the data sheet's: INT0, INTT, INT1, INT2, INTS. MAME's upd7801 takes the
//    lowest priority one asked for (its later tests override the earlier).
// 7. Taking an interrupt takes 19 states, SOFTI's (the same three pushes); the data sheet is silent, MAME
//    takes none. It disables interrupts (the data sheet is silent; MAME the same) and clears SK, L1 and L0
//    after pushing PSW (MAME the same). A request is taken only at the end of an instruction, and the pins
//    are looked at as one begins, so the instruction after an edge runs first and can test it with SKIT
//    or SKNIT (as in MAME, which takes interrupts after each instruction; the data sheet is silent). A
//    program waiting in a SKIT loop with that interrupt enabled leaves it on that.
// 8. The mask register's bits (MK0 INT0, MKT, MK1, MK2, MKS from bit 0, ES bit 5) are MAME's; the data sheet
//    names only ES. Reset sets it to FF (all masked, INT2 rising), as MAME; the data sheet is silent.
// 9. EI lets interrupts in after the instruction that follows it, and DI at once, as MAME; the data sheet
//    is silent. RETI doesn't enable them (neither source says it does).
// 10. HLT's wait ends on any request its mask lets through, with interrupts enabled or not (MAME the same;
//    the data sheet is silent); a halted Step takes 4 states, a NOP's, and an edge seen in one ends the
//    wait at the next (MAME at once).
// 11. The timer counts every 8 states and borrows after its count's last, so a count of N takes (N+1) x 8
//    states (a count of 0 takes 4 us, FFF 16.4 ms: the data sheet's "4 us to 16 ms"); MAME takes N x 8 and
//    stops at a count of 0. STM restarts the prescaler, and its own states are the count's first, as in
//    MAME (the data sheet is silent); SIO's are likewise its transfer's first. The timer runs only from the
//    first STM after reset, as in MAME.
// 12. INT0's request follows its pin; SKIT F0 and SKNIT F0 clear it, which lasts only until the next Step
//    looks at the pin again (MAME doesn't clear it). The data sheet says both SKIT and SKNIT reset the flag.
// 13. INT1 and INT2's last levels are taken as high at reset, so a line held high through reset isn't an
//    edge (ES is 1 then); MAME takes them as low.
// 14. Reset clears the port latches (port A's per the data sheet's "or a RESET is issued", port C's "output
//    lines go low"; port B's as MAME) and leaves the registers, SP, the alternates, TM0, TM1, S and the RAM
//    (MAME clears the registers and SP).
// 15. ANI r,byte's table row marks CY as changed; the PSW table says the AND forms keep it, and they do.
//    BLOCK leaves CY (the PSW table's "all other instructions"); MAME sets it when C borrows.
// 16. HC is the true carry out of bit 3 (or borrow into bit 4); MAME compares the result's low digit with
//    the operand's, which differs for ADC and SBB with a digit of F and a carry. GTA's Z is from its 8-bit
//    result; MAME's from 16 bits (A 00, r FF).
// 17. DAA follows MAME's table (the data sheet has none): with HC 0, 06 if the low digit is over 9 and 60 if
//    the high one is over 9 (or over 8 with a low digit over 9) or CY is set; with HC 1 and a low digit
//    under 3, 06, or 66 if the high digit is over 9 or CY is set; otherwise nothing. CY stays set if it was.
// 18. RLD and RRD work on (HL) (the data sheet names no operand), as in MAME.
// 19. The string flags: MVI A, then MVI L or LXI H, pass over an instruction of their kind that follows
//    while their flag is set (taking its time), as in MAME; the data sheet's PSW table only says which flag
//    each sets. A skipped instruction clears L1 and L0 as it would if run (MVI A keeps L1, MVI L and LXI H
//    keep L0), as in MAME.
// 20. RETI keeps PSW's six bits (7 and 1 read 0); MAME loads all eight.
// 21. Port C's control outputs read back as driven (SAK, TO, and 0 for IO/M and HLDA); MAME reads the latch
//    there, and PC2 as 1 and PC7 as 0 in their SCS and HOLD modes, where here they're inputs as the table
//    says.
// 22. The serial port runs at the internal clock's rate whatever the clock source, SCS isn't looked at, and
//    a new SIO restarts a transfer; MAME doesn't implement the serial port (SIO, MOV A,S and MOV S,A do
//    nothing there).
// 23. IN and OUT go to the machine (UPD7801_IN, UPD7801_OUT), never to the internal RAM, as MAME's I/O
//    space. PEN, PEX and PER set port E's mode and output (MAME logs them as unimplemented); the bus
//    macros get the full address whatever the mode.
// 24. The data sheet's memory map puts SOFTI at 56 and calls INT2 INT3: misprints, as its interrupt table
//    and SOFTI's row give 96 (0060) and the pin list INT2.
// 25. CALL's, CALB's, CALF's and CALT's rows push "PC-3", "PC-1", "PC-2" and "PC-1": read here, as in MAME,
//    as the address after the instruction.
// 26. The opcodes the data sheet doesn't list do nothing: 06, 40 and 50 in one byte and 4 states, the
//    prefixed ones in two bytes and 8 states, as in MAME.

#undef UPD7801_PAIR
#undef UPD7801_STORES
#undef UPD7801_SKIPPED
#ifdef UPD7801_IN_DEFAULT
#undef UPD7801_IN
#undef UPD7801_IN_DEFAULT
#endif
#ifdef UPD7801_OUT_DEFAULT
#undef UPD7801_OUT
#undef UPD7801_OUT_DEFAULT
#endif
#ifdef UPD7801_SERIAL_DEFAULT
#undef UPD7801_SERIAL
#undef UPD7801_SERIAL_DEFAULT
#endif
#ifdef UPD7801_PORT_E_DEFAULT
#undef UPD7801_PORT_E
#undef UPD7801_PORT_E_DEFAULT
#endif
