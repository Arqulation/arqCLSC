/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The F8, an instruction at a time, from Fairchild's F8 Guide to Programming (1977), F8 User's Guide (1977)
// and F3850 CPU data sheet (1982). Included by each machine after it defines:
//   F8_NAME(x)            a prefix for the functions made here (e.g. chfCpu##x)
//   F8_BUS                the type passed through to the pins (the machine)
//   F8_READ(m, a)         memory's byte at a (16 bits)
//   F8_WRITE(m, a, v)     memory's byte at a written
//   F8_IN(m, port)        the byte an I/O port (0-255) gives the accumulator
//   F8_OUT(m, port, v)    the accumulator's byte put out to an I/O port
//   F8_INTREQ(m)          nonzero while INT REQ is low: a 3851 PSU or 3853 SMI asks for an interrupt
//   F8_VECTOR(m)          the 16-bit address the interrupting 3851 or 3853 puts out when the CPU
//                         acknowledges it (its low byte with ROMC 0F, its high byte with 13); its call is
//                         the acknowledgment, after which the device drops its request
// and may define, for a machine whose 3851 PSUs sit beside a 3852 DMI or 3853 SMI (see note 9):
//   F8_XDC_SWAPS(m)       nonzero if a 3852 or 3853 holds a DC1 for XDC to swap with its DC0 (else
//                         XDC changes nothing; the default, 1, swaps)
//   F8_DATA_READ(m, c)    the byte memory gives at the data counters, c's dc0 (the 3852's or 3853's)
//                         and dc0p (the 3851s'); the default reads F8_READ at dc0
//   F8_DC0_BUS(m, c)      the DC0 the devices put on the data bus for LR Q,DC and LR H,DC; the default
//                         dc0
// and gets F8_NAME(Step)(m, c), which runs one instruction, takes an interrupt after it if one is due, and
// gives the clock periods they took, F8_NAME(Reset)(c), which does what EXT RES (or power on) does and gives
// its clock periods, and F8_NAME(Loaded)(c) to call after a save state is put back into c (a crafted one
// checked, a saved one unchanged).
//
// Time is counted in periods of the clock (the 3850's Φ output). An instruction is a run of short cycles,
// 4 periods, and long ones, 6 (the manuals' 1 and 1.5 "cycles"), as the data sheet's Table 3 lists them;
// its last cycle, short (long for DS), fetches the next opcode. Step reads its opcode as it begins, that
// fetch having been counted in the instruction before, so what it gives is Table 3's sum for the
// instruction it runs: 4 for the one-cycle instructions, up to 26 for PI.
//
// Memory is read or written once for each cycle in which the ROMC state has a device put a memory byte on
// the data bus or take one off it, so DCI reads each byte of its operand twice (ROMC 11 or 0E, then 03).
// Moves between the scratchpad and PC0, PC1 or DC0 don't touch memory.
//
// I/O ports: 0 and 1 are the 3850's own, which INS and OUTS 0 and 1 reach in two short cycles without the
// data bus. INS and OUTS 2-15, and IN and OUT (whose second byte is the port, 0-255), put the port's number
// on the data bus in a long cycle and move the byte in another (ROMC 1C or 03, then 1B or 1A), and the
// device that has the port answers: a 3851's are its select code times four plus 0 and 1 (ports A and B), 2
// (interrupt control) and 3 (timer); a 3853's are 0C and 0D (the interrupt vector, upper and lower byte), 0E
// (interrupt control) and 0F (timer). Both kinds reach the machine through F8_IN and F8_OUT with the port's
// number, the machine mapping 0 and 1 to the CPU's latches and the rest to its devices. The bytes are the
// accumulator's. At the pins of the 3850's and 3851's ports a 1 is a low level, and each pin is wired AND
// between its output latch and the outside, so an input gives the port's latch ORed with what the outside
// pulls low: the machine keeps each port's last output and gives back that OR (the Guide, 6.16 and 8.1).
//
// Interrupts: at the end of an instruction, if ICB is set and INT REQ is low, unless the instruction is one
// that the Guide (8.2.1) calls privileged: PK, PI, POP, JMP, EI, LR W,J, OUTS 2-15 and OUT to a port other
// than 0 or 1; then another instruction runs first. The instruction's last cycle, which would have fetched
// the next opcode, is ROMC 10 (long) in its place, and three long cycles follow: 1C, 0F (PC1 gets PC0, the
// address of the instruction not fetched, and PC0's low byte the vector's) and 13 (PC0's high byte; ICB
// cleared; the device drops its request); then a short one fetches at the vector. INT REQ is a level,
// looked at as each instruction ends (then only, and only with ICB set), so a request dropped before
// that is lost.

#include <stdbool.h>

#ifndef F8_XDC_SWAPS
#define F8_XDC_SWAPS(m) ((void) (m), 1)
#endif
#ifndef F8_DATA_READ
#define F8_DATA_READ(m, c) F8_READ((m), (c)->dc0)
#endif
#ifndef F8_DC0_BUS
#define F8_DC0_BUS(m, c) ((void) (m), (c)->dc0)
#endif

#define F8_SHORT 4
#define F8_LONG 6
// The 16-bit value of two scratchpad bytes, upper first
#define F8_PAIR(c, n) ((uint16_t) ((c)->r[n] << 8 | (c)->r[(n) + 1]))
// ISAR with its low octal digit d up (or down), the high digit kept
#define F8_ISAR_STEP(i, d) ((uint8_t) (((i) & 0x38) | (((i) + (d)) & 7)))

// The byte at PC0, which then counts on: an opcode or an immediate operand (ROMC 00 or 03)
static inline uint8_t F8_NAME(Fetch)(F8_BUS* m, struct F8* c) {
	uint8_t const v = (uint8_t) F8_READ(m, c->pc0);
	c->pc0 = (uint16_t) (c->pc0 + 1);
	return v;
}

// The byte at DC0, which then counts on (ROMC 02, a long cycle), in every device
static inline uint8_t F8_NAME(Data)(F8_BUS* m, struct F8* c) {
	uint8_t const v = (uint8_t) F8_DATA_READ(m, c);
	c->dc0 = (uint16_t) (c->dc0 + 1);
	c->dc0p = (uint16_t) (c->dc0p + 1);
	return v;
}

// DC0 loaded, in every device alike (ROMC 16 and 19, 11 and 0E)
static inline void F8_NAME(LoadDc0)(struct F8* c, uint16_t v) {
	c->dc0 = c->dc0p = v;
}

// The status from an ALU result v: Z if it's 0, S the complement of its bit 7, O and C as given; ICB kept
static inline void F8_NAME(Status)(struct F8* c, uint8_t v, unsigned oc) {
	c->w = (uint8_t) ((c->w & F8_ICB) | oc | (v == 0 ? F8_Z : 0) | ((v & 0x80) ? 0 : F8_S));
}

// A logical result into the accumulator, O and C cleared: the shifts, COM, the ANDs, ORs and
// exclusive-ORs, and the inputs
static inline void F8_NAME(Logic)(struct F8* c, uint8_t v) {
	c->a = v;
	F8_NAME(Status)(c, v, 0);
}

// Binary addition, a + b + carry, and its status: C the carry out of bit 7, O the exclusive-OR of the
// carries out of bits 6 and 7 (the Guide's Table 2-1)
static inline uint8_t F8_NAME(Add)(struct F8* c, uint8_t a, uint8_t b, unsigned carry) {
	unsigned const sum = a + b + carry;
	unsigned const into7 = ((a & 0x7Fu) + (b & 0x7Fu) + carry) >> 7, out7 = sum >> 8;
	F8_NAME(Status)(c, (uint8_t) sum, (out7 ? F8_C : 0) | ((into7 ^ out7) ? F8_O : 0));
	return (uint8_t) sum;
}

// Decimal addition, AMD and ASD: steps 2 and 3 of the Guide's three (6.4), the program having added 66 to
// a first. The binary sum, with its status (see the notes); then a factor added to each digit, no carry
// passing between them: A to the high digit unless it carried out (C), A to the low unless it carried
// into the high (the intermediate carry), which takes back the 6 added to each digit that didn't carry.
static inline uint8_t F8_NAME(Decimal)(struct F8* c, uint8_t a, uint8_t b) {
	unsigned const sum = F8_NAME(Add)(c, a, b, 0);
	unsigned const high = (c->w & F8_C) ? 0x00 : 0xA0, low = (a & 15u) + (b & 15u) > 15 ? 0x00 : 0x0A;
	return (uint8_t) (((sum + high) & 0xF0) | ((sum + low) & 0x0F));
}

// The scratchpad byte a register field (an instruction's low four bits) names: 0-11 that byte; 12 (S) the
// one ISAR addresses; 13 (I) that one, ISAR's low digit then going up one, and 14 (D) down one, round
// within its group of eight (0'27' goes up to 0'20', 0'20' down to 0'27'). 15 is the unlisted opcodes',
// which don't come here.
static inline uint8_t* F8_NAME(Scratch)(struct F8* c, unsigned r) {
	if (r < 12) {
		return &c->r[r];
	}
	uint8_t* const p = &c->r[c->isar & 0x3F];
	if (r == 13) {
		c->isar = F8_ISAR_STEP(c->isar, 1);
	} else if (r == 14) {
		c->isar = F8_ISAR_STEP(c->isar, 7);
	}
	return p;
}

// A relative branch's second byte, the displacement, read at PC0: if the branch is taken, a long cycle
// adds it as a signed number to PC0, which is the displacement's own address (ROMC 01; the Guide, 6.7);
// if not, a short one steps over it (03). Gives that cycle's length.
static inline int F8_NAME(Branch)(F8_BUS* m, struct F8* c, bool taken) {
	unsigned const d = (uint8_t) F8_READ(m, c->pc0);
	c->pc0 = (uint16_t) (c->pc0 + (taken ? d - ((d & 0x80) << 1) : 1u));
	return taken ? F8_LONG : F8_SHORT;
}

// An interrupt acknowledged: ROMC 1C, then 0F (PC1 gets PC0, PC0's low byte the vector's) and 13 (its high
// byte; ICB cleared), all long, and the short fetch at the vector
static inline int F8_NAME(Interrupt)(F8_BUS* m, struct F8* c) {
	uint16_t const vector = (uint16_t) F8_VECTOR(m);
	c->pc1 = c->pc0;
	c->pc0 = vector;
	c->w &= (uint8_t) ~F8_ICB;
	return 3 * F8_LONG + F8_SHORT;
}

static __attribute__((cold, unused)) int F8_NAME(Reset)(struct F8* c) {
	// EXT RES let go (or power on): ICB cleared, then ROMC 1C (short), 08 (long: every device's PC1 gets
	// its PC0 and PC0 is cleared) and 00 (short, the fetch at 0). The accumulator, the rest of W, ISAR,
	// the scratchpad and the data counters are kept: the manuals don't name them, and a machine starts
	// from a zeroed struct. A 3851's or 3853's interrupt control and timer are the machine's to reset.
	c->w &= (uint8_t) ~F8_ICB;
	c->pc1 = c->pc0;
	c->pc0 = 0;
	return F8_SHORT + F8_LONG + F8_SHORT;
}

// After a save state is put back into c: what a crafted state could leave out of range (W's top three
// bits, ISAR's top two) is cleared; a state the chip saved never has them, so it stays as it was.
static __attribute__((cold, unused)) void F8_NAME(Loaded)(struct F8* c) {
	c->w &= 0x1F;
	c->isar &= 0x3F;
}

// The instructions with a scratchpad register r in their low four bits, r below 15: DS r, LR A,r, LR r,A,
// AS r, ASD r, XS r and NS r (opcodes 3r, 4r, 5r and Cr-Fr)
static inline void F8_NAME(Register)(struct F8* c, unsigned op) {
	uint8_t* const p = F8_NAME(Scratch)(c, op & 15);
	switch (op >> 4) {
	case 0x3: // DS r: the byte with FF added
		*p = F8_NAME(Add)(c, *p, 0xFF, 0);
		break;
	case 0x4: // LR A,r
		c->a = *p;
		break;
	case 0x5: // LR r,A
		*p = c->a;
		break;
	case 0xC: // AS r
		c->a = F8_NAME(Add)(c, c->a, *p, 0);
		break;
	case 0xD: // ASD r
		c->a = F8_NAME(Decimal)(c, c->a, *p);
		break;
	case 0xE: // XS r
		F8_NAME(Logic)(c, (uint8_t) (c->a ^ *p));
		break;
	default: // NS r
		F8_NAME(Logic)(c, (uint8_t) (c->a & *p));
		break;
	}
}

static inline int F8_NAME(Step)(F8_BUS* m, struct F8* c) {
	unsigned const op = F8_NAME(Fetch)(m, c), r = op & 15, high = op >> 4;
	// The cycles before the last, and the last, which fetches the next opcode: short, long for DS's
	int clocks = 0, last = F8_SHORT;
	bool privileged = false;
	uint8_t v;
	if (high == 0x3 || high == 0x4 || high == 0x5 || high >= 0xC) {
		// The scratchpad register group: one short cycle, but DS's is long and ASD has a short one (ROMC
		// 1C) before it. A register field of 15 (3F, 4F, 5F, CF, DF, EF, FF; the data sheet: "r = F is not
		// allowed") does nothing, in the one fetching cycle, long for 3F as for DS (see the notes).
		if (r != 15) {
			F8_NAME(Register)(c, op);
			clocks = high == 0xD ? F8_SHORT : 0;
		}
		last = high == 0x3 ? F8_LONG : F8_SHORT;
	} else if (high == 0x6) {
		// LISU e and LISL e: ISAR's high or low octal digit
		c->isar = (uint8_t) ((op & 8) ? (c->isar & 0x38) | (op & 7) : (c->isar & 7) | (op & 7) << 3);
	} else if (high == 0x7) {
		// LIS a (70 is CLR)
		c->a = (uint8_t) r;
	} else if (high == 0x8 && r < 8) {
		// BT t: taken if W has any of t's bits (S, C, Z) set, after a cycle that tests them (ROMC 1C); BT 0
		// is never taken
		clocks = F8_SHORT + F8_NAME(Branch)(m, c, (c->w & r) != 0);
	} else if (high == 0x9) {
		// BF t: taken if W has all of t's bits (S, C, Z, O) clear; BF 0 is BR
		clocks = F8_SHORT + F8_NAME(Branch)(m, c, (c->w & r) == 0);
	} else if (high == 0xA) {
		// INS p: ports 0 and 1 in a short cycle without the data bus (ROMC 1C), the others in two long ones
		// (1C, 1B)
		clocks = r < 2 ? F8_SHORT : 2 * F8_LONG;
		F8_NAME(Logic)(c, (uint8_t) F8_IN(m, r));
	} else if (high == 0xB) {
		// OUTS p, the same way (ROMC 1C, 1A); privileged but to ports 0 and 1
		clocks = r < 2 ? F8_SHORT : 2 * F8_LONG;
		F8_OUT(m, r, c->a);
		privileged = r > 1;
	} else {
		switch (op) {
		case 0x00: case 0x01: case 0x02: case 0x03: // LR A,KU; LR A,KL; LR A,QU; LR A,QL
			c->a = c->r[F8_KU + r];
			break;
		case 0x04: case 0x05: case 0x06: case 0x07: // LR KU,A; LR KL,A; LR QU,A; LR QL,A
			c->r[F8_KU + r - 4] = c->a;
			break;
		case 0x08: // LR K,P: PC1's upper byte onto the data bus and into KU (ROMC 07), its lower into KL (0B)
			c->r[F8_KU] = (uint8_t) (c->pc1 >> 8);
			c->r[F8_KL] = (uint8_t) c->pc1;
			clocks = 2 * F8_LONG;
			break;
		case 0x09: // LR P,K: KU into PC1's upper byte (ROMC 15), KL into its lower (18)
			c->pc1 = F8_PAIR(c, F8_KU);
			clocks = 2 * F8_LONG;
			break;
		case 0x0A: // LR A,IS
			c->a = c->isar;
			break;
		case 0x0B: // LR IS,A: the accumulator's low six bits
			c->isar = c->a & 0x3F;
			break;
		case 0x0C: // PK: PC1 gets PC0 and PC0's lower byte KL (ROMC 12), its upper KU (14)
			c->pc1 = c->pc0;
			c->pc0 = F8_PAIR(c, F8_KU);
			clocks = 2 * F8_LONG;
			privileged = true;
			break;
		case 0x0D: // LR P0,Q: QL into PC0's lower byte (ROMC 17), QU into its upper (14)
			c->pc0 = F8_PAIR(c, F8_QU);
			clocks = 2 * F8_LONG;
			break;
		case 0x0E: { // LR Q,DC: DC0's upper byte into QU (ROMC 06), its lower into QL (09)
			uint16_t const dc = (uint16_t) F8_DC0_BUS(m, c);
			c->r[F8_QU] = (uint8_t) (dc >> 8);
			c->r[F8_QL] = (uint8_t) dc;
			clocks = 2 * F8_LONG;
			break;
		}
		case 0x0F: // LR DC,Q: QU into DC0's upper byte (ROMC 16), QL into its lower (19)
			F8_NAME(LoadDc0)(c, F8_PAIR(c, F8_QU));
			clocks = 2 * F8_LONG;
			break;
		case 0x10: // LR DC,H (ROMC 16, 19)
			F8_NAME(LoadDc0)(c, F8_PAIR(c, F8_HU));
			clocks = 2 * F8_LONG;
			break;
		case 0x11: { // LR H,DC (ROMC 06, 09)
			uint16_t const dc = (uint16_t) F8_DC0_BUS(m, c);
			c->r[F8_HU] = (uint8_t) (dc >> 8);
			c->r[F8_HL] = (uint8_t) dc;
			clocks = 2 * F8_LONG;
			break;
		}
		case 0x12: // SR 1, a 0 shifted in
			F8_NAME(Logic)(c, (uint8_t) (c->a >> 1));
			break;
		case 0x13: // SL 1
			F8_NAME(Logic)(c, (uint8_t) (c->a << 1));
			break;
		case 0x14: // SR 4
			F8_NAME(Logic)(c, (uint8_t) (c->a >> 4));
			break;
		case 0x15: // SL 4
			F8_NAME(Logic)(c, (uint8_t) (c->a << 4));
			break;
		case 0x16: // LM: the byte at DC0, which counts on (ROMC 02)
			c->a = F8_NAME(Data)(m, c);
			clocks = F8_LONG;
			break;
		case 0x17: // ST: the accumulator to DC0, which counts on (ROMC 05); a 3851 holds only ROM, so the
			// write goes to the 3852's or 3853's DC0
			F8_WRITE(m, c->dc0, c->a);
			c->dc0 = (uint16_t) (c->dc0 + 1);
			c->dc0p = (uint16_t) (c->dc0p + 1);
			clocks = F8_LONG;
			break;
		case 0x18: // COM
			F8_NAME(Logic)(c, (uint8_t) ~c->a);
			break;
		case 0x19: // LNK: the carry added to the accumulator's bit 0
			c->a = F8_NAME(Add)(c, c->a, 0, (c->w & F8_C) ? 1 : 0);
			break;
		case 0x1A: // DI (ROMC 1C)
			c->w &= (uint8_t) ~F8_ICB;
			clocks = F8_SHORT;
			break;
		case 0x1B: // EI (ROMC 1C)
			c->w |= F8_ICB;
			clocks = F8_SHORT;
			privileged = true;
			break;
		case 0x1C: // POP: PC1 into PC0 (ROMC 04)
			c->pc0 = c->pc1;
			clocks = F8_SHORT;
			privileged = true;
			break;
		case 0x1D: // LR W,J: J's low five bits, ICB too (ROMC 1C)
			c->w = c->r[F8_J] & 0x1F;
			clocks = F8_SHORT;
			privileged = true;
			break;
		case 0x1E: // LR J,W: W, its upper three bits 0
			c->r[F8_J] = c->w;
			break;
		case 0x1F: // INC
			c->a = F8_NAME(Add)(c, c->a, 1, 0);
			break;
		case 0x20: // LI: the second byte (ROMC 03)
			c->a = F8_NAME(Fetch)(m, c);
			clocks = F8_LONG;
			break;
		case 0x21: // NI
			F8_NAME(Logic)(c, (uint8_t) (c->a & F8_NAME(Fetch)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x22: // OI
			F8_NAME(Logic)(c, (uint8_t) (c->a | F8_NAME(Fetch)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x23: // XI
			F8_NAME(Logic)(c, (uint8_t) (c->a ^ F8_NAME(Fetch)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x24: // AI
			c->a = F8_NAME(Add)(c, c->a, F8_NAME(Fetch)(m, c), 0);
			clocks = F8_LONG;
			break;
		case 0x25: // CI: the status of the second byte minus the accumulator (the byte, A's complement and
			// 1 added); A kept
			(void) F8_NAME(Add)(c, F8_NAME(Fetch)(m, c), (uint8_t) ~c->a, 1);
			clocks = F8_LONG;
			break;
		case 0x26: // IN p: the port's number from the second byte onto the data bus (ROMC 03), its byte back
			// (1B)
			v = F8_NAME(Fetch)(m, c);
			F8_NAME(Logic)(c, (uint8_t) F8_IN(m, v));
			clocks = 2 * F8_LONG;
			break;
		case 0x27: // OUT p (ROMC 03, 1A); privileged but to ports 0 and 1
			v = F8_NAME(Fetch)(m, c);
			F8_OUT(m, v, c->a);
			clocks = 2 * F8_LONG;
			privileged = v > 1;
			break;
		case 0x28: // PI: the upper byte into A (ROMC 03); PC1 gets PC0 plus 1, the address after PI (0D);
			// the lower byte into PC0's lower byte (0C), A into its upper (14). A keeps the upper byte.
			c->a = F8_NAME(Fetch)(m, c);
			c->pc1 = (uint16_t) (c->pc0 + 1);
			v = (uint8_t) F8_READ(m, c->pc0);
			c->pc0 = (uint16_t) (c->a << 8 | v);
			clocks = 3 * F8_LONG + F8_SHORT;
			privileged = true;
			break;
		case 0x29: // JMP: the same without PC1 (ROMC 03, 0C, 14)
			c->a = F8_NAME(Fetch)(m, c);
			v = (uint8_t) F8_READ(m, c->pc0);
			c->pc0 = (uint16_t) (c->a << 8 | v);
			clocks = 3 * F8_LONG;
			privileged = true;
			break;
		case 0x2A: { // DCI: each byte read into DC0, upper (ROMC 11) then lower (0E), and read again as PC0
			// steps over it (03)
			uint8_t const upper = (uint8_t) F8_READ(m, c->pc0);
			(void) F8_NAME(Fetch)(m, c);
			uint8_t const lower = (uint8_t) F8_READ(m, c->pc0);
			(void) F8_NAME(Fetch)(m, c);
			F8_NAME(LoadDc0)(c, (uint16_t) (upper << 8 | lower));
			clocks = 2 * F8_LONG + 2 * F8_SHORT;
			break;
		}
		case 0x2B: // NOP
			break;
		case 0x2C: // XDC (ROMC 1D): a 3852's or 3853's DC0 and DC1 swapped; a 3851's DC0 kept
			if (F8_XDC_SWAPS(m)) {
				uint16_t const dc0 = c->dc0;
				c->dc0 = c->dc1;
				c->dc1 = dc0;
			}
			clocks = F8_SHORT;
			break;
		case 0x88: // AM (ROMC 02, as for the rest of 88-8D)
			c->a = F8_NAME(Add)(c, c->a, F8_NAME(Data)(m, c), 0);
			clocks = F8_LONG;
			break;
		case 0x89: // AMD
			c->a = F8_NAME(Decimal)(c, c->a, F8_NAME(Data)(m, c));
			clocks = F8_LONG;
			break;
		case 0x8A: // NM
			F8_NAME(Logic)(c, (uint8_t) (c->a & F8_NAME(Data)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x8B: // OM
			F8_NAME(Logic)(c, (uint8_t) (c->a | F8_NAME(Data)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x8C: // XM
			F8_NAME(Logic)(c, (uint8_t) (c->a ^ F8_NAME(Data)(m, c)));
			clocks = F8_LONG;
			break;
		case 0x8D: // CM: the status of the memory byte minus the accumulator, as for CI
			(void) F8_NAME(Add)(c, F8_NAME(Data)(m, c), (uint8_t) ~c->a, 1);
			clocks = F8_LONG;
			break;
		case 0x8E: // ADC: the accumulator, as a signed number, added to DC0 (ROMC 0A), in every device
			c->dc0 = (uint16_t) (c->dc0 + c->a - ((c->a & 0x80u) << 1));
			c->dc0p = (uint16_t) (c->dc0p + c->a - ((c->a & 0x80u) << 1));
			clocks = F8_LONG;
			break;
		case 0x8F: // BR7: taken unless ISAR's low digit is 7, with no cycle to test first
			clocks = F8_NAME(Branch)(m, c, (c->isar & 7) != 7);
			break;
		default:
			// 2D-2F, which the manuals don't list: nothing done, in the one fetching cycle (see the notes)
			break;
		}
	}
	clocks += last;
	if (!privileged && (c->w & F8_ICB) && F8_INTREQ(m)) {
		// The last cycle is ROMC 10, long, instead of the fetch
		clocks += F8_LONG - last + F8_NAME(Interrupt)(m, c);
	}
	return clocks;
}

// Notes on where Fairchild's documents leave a choice or disagree among themselves, and where MAME's f8.cpp
// (0.289) differs from them:
// 1. Taking an interrupt adds 24 periods to the instruction before it, 22 after DS: its last cycle is ROMC
//    10 instead of the fetch, long, as the ROMC tables (the User's Guide's Table 2-5, the data sheet's
//    Table 5) give it, then 1C, 0F, 13 and the fetch at the vector, 22 (the data sheet's INTRPT). The
//    User's Guide's Figures 3-11 and 3-12 draw the ROMC 10 cycle short, which would make it 22 (20 after
//    DS). MAME adds 24, after DS too: there it fetches at the vector with a long cycle, as DS fetches.
// 2. Privileged, as the Guide's list in 8.2.1 has it: PK, PI, POP, JMP, EI, LR W,J, OUTS 2-15 and OUT to a
//    port other than 0 or 1. The data sheet's Table 3 marks OUT whatever its port and OUTS 4-15, and puts
//    the mark for PK on the line of LR P0,Q below it; the Guide's Appendix D marks PK. MAME holds an
//    interrupt off after OUT to any port, and after PK but not LR P0,Q, as here.
// 3. INS and OUTS 2 and 3 are the bus forms, two long cycles, OUTS 2-3 privileged: the Guide has INS and
//    OUTS reach ports 0-15, short only for 0 and 1 (its Appendix D); the data sheet lists only 0-1 and
//    4-15. MAME makes A2, A3, B2 and B3 unused opcodes (nothing, 4 periods).
// 4. IN and OUT pass any port number through, 0-3 too: the Guide gives them ports 4-255, but its
//    privilege list speaks of OUT to ports 0 and 1. The machine decides what ports 0-3 are on the bus
//    forms. MAME passes them through as well.
// 5. The opcodes no manual lists (2D-2F, 3F, 4F, 5F, CF, DF, EF, FF) do nothing in 4 periods, 6 for 3F,
//    and don't hold off an interrupt, as in MAME.
// 6. AMD's and ASD's status is the binary sum's (the second of the Guide's three steps), set before the
//    factor is added: the data sheet's Table 3 shows ASD's flags changing in its first cycle and not its
//    second. The Guide calls ZERO significant, which only the decimal result's zero would be (a sum of
//    00 from 50 + 50 shows Z clear here). MAME takes the binary sum's too.
// 7. DCI reads each operand byte twice, as its cycles (ROMC 11 or 0E, then 03) put it on the data bus
//    twice; the second read's byte isn't used. MAME the same.
// 8. Reset keeps the accumulator, W's other bits, ISAR, the scratchpad, DC0 and DC1, which the manuals
//    don't name, and gives the 14 periods of the sequence (S 1C, L 08, S 00); it is the moment EXT RES
//    goes high again (the idle while it's held low isn't modelled). MAME's reset counts only the fetch.
// 9. Two DC0s: the 3852's or 3853's (dc0, with its DC1) and the 3851 PSUs' (dc0p), which move in step
//    but for XDC: a 3851 has no DC1 and keeps its DC0 through it (the Guide, 2.6.2 and 6.41). A machine
//    with no 3852 or 3853 has no DC1 at all, and XDC changes nothing (F8_XDC_SWAPS 0). After XDC the two
//    DC0s can differ, and each device answers a memory read at its own DC0 when that's in its address
//    space, and puts its own DC0 on the bus for LR Q,DC and LR H,DC (the Guide's warning in 2.6.2): the
//    machine decides what that gives (F8_DATA_READ, F8_DC0_BUS). ST writes at dc0, the 3851s holding
//    only ROM. MAME keeps one DC0, swapped by XDC on every machine.
// 10. The I/O macros carry the accumulator's bytes; the pins' inversion and the latch ORed into an input
//    are the machine's (the Guide's 6.16 example, port 10's pins at C8 giving 37, is a machine's
//    complement). MAME leaves them to its machines too.
// 11. INT REQ is looked at once, as an instruction that can be interrupted ends with ICB set; the 3850's
//    own latching of a request within the last cycle isn't modelled (a 3851 or 3853 holds its request
//    until acknowledged). MAME the same.

#undef F8_SHORT
#undef F8_LONG
#undef F8_XDC_SWAPS
#undef F8_DATA_READ
#undef F8_DC0_BUS
#undef F8_PAIR
#undef F8_ISAR_STEP
