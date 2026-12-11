/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 2650, an instruction at a time, from Signetics' 2650 Microprocessor manual (1975). Included by each
// machine after it defines:
//   S2650_NAME(x)            a prefix for the functions made here (e.g. arcCpu##x)
//   S2650_BUS                the type passed through to the pins (the machine)
//   S2650_READ(m, a)         memory's byte at a (15 bits)
//   S2650_WRITE(m, a, v)     memory's byte at a written
//   S2650_REDC(m), S2650_REDD(m)        a one-byte input (REDC with D/C low, REDD with it high)
//   S2650_WRTC(m, v), S2650_WRTD(m, v)  a one-byte output
//   S2650_REDE(m, port)      an extended input, the instruction's second byte (port) on ADR0-ADR7
//   S2650_WRTE(m, port, v)   an extended output
//   S2650_SENSE(m)           the SENSE pin's level, 0 or 1
//   S2650_INTREQ(m)          nonzero while an interrupt is asked for (INTREQ low)
//   S2650_VECTOR(m)          the byte the interrupting device puts on the data bus with INTACK, the second
//                            byte of the ZBSR the interrupt makes; its call is the acknowledgment, after
//                            which the device may drop its request
// and gets S2650_NAME(Step)(m, c), which runs one instruction, or takes an interrupt, or waits out two
// cycles while halted, and gives the processor cycles it took (a processor cycle is three clock periods),
// S2650_NAME(Reset)(c), and S2650_NAME(Loaded)(c) to call after a save state is put back into c (a crafted
// one checked, a saved one unchanged). The machine reads the FLAG output from PSU.
//
// An instruction takes the cycles of its class (the first byte's bits 4-2; Appendix C), and two more for
// an indirect address it fetches. An interrupt is taken between instructions, from INTREQ as it stands
// when Step begins, while II is clear. Addresses count within their 8K page: the program counter and
// relative, indexed and indirect addresses go from the page's end to its start; only branches (and
// interrupts, to page 0) change the page. SENSE is read by SPSU and TPSU, and PSU's bit 7 keeps what they
// last read.

#include <string.h>

#define S2650_REG(n) c->r[(n) + (((n) != 0 && (c->psl & S2650_RS)) ? 3 : 0)]
#define S2650_IN_PAGE(a, n) ((uint16_t) (((a) & 0x6000) | (((a) + (n)) & 0x1FFF)))

// Each class's cycles without indirect addressing: register, immediate, relative and absolute arithmetic,
// the one-byte control instructions, the others, relative and absolute branches
static const uint8_t S2650_NAME(Cycles)[8] = { 2, 2, 3, 4, 2, 3, 3, 3 };

// The byte at the program counter, which then counts on within its page
static inline uint8_t S2650_NAME(Fetch)(S2650_BUS* m, struct S2650* c) {
	uint8_t const v = (uint8_t) S2650_READ(m, c->pc);
	c->pc = S2650_IN_PAGE(c->pc, 1);
	return v;
}

// An indirect address: 15 bits in the byte at a (whose bit 7 isn't used) and the next within a's page
static inline uint16_t S2650_NAME(Indirect)(S2650_BUS* m, uint16_t a, int* cycles) {
	uint8_t const high = (uint8_t) S2650_READ(m, a);
	uint8_t const low = (uint8_t) S2650_READ(m, S2650_IN_PAGE(a, 1));
	*cycles += 2;
	return (uint16_t) ((high & 0x7F) << 8 | low);
}

// A relative address: bits 6-0 of the second byte (-64 to +63) added to base within its page, then
// through an indirect address if bit 7 is set. The base is the byte after the instruction, or page 0's
// byte 0 for ZBRR, ZBSR and an interrupt.
static inline uint16_t S2650_NAME(Relative)(S2650_BUS* m, uint16_t base, uint8_t second, int* cycles) {
	uint16_t const a = S2650_IN_PAGE(base, (second & 0x7Fu) - ((second & 0x40u) << 1));
	return (second & 0x80) ? S2650_NAME(Indirect)(m, a, cycles) : a;
}

// A relative operand's address
static inline uint16_t S2650_NAME(Near)(S2650_BUS* m, struct S2650* c, int* cycles) {
	uint8_t const second = S2650_NAME(Fetch)(m, c);
	return S2650_NAME(Relative)(m, c->pc, second, cycles);
}

// An absolute operand's address, from the two bytes after the opcode: bits 4-0 and the second byte in the
// instruction's page, bit 7 for indirect, bits 6-5 the index control (01 adds one to the index register
// first, 10 takes one from it, 11 neither). Indexed, the register field names the index register and R0
// is the one worked on, so *n becomes 0; the index is added after an indirect address is fetched, within
// that address's page.
static inline uint16_t S2650_NAME(Absolute)(S2650_BUS* m, struct S2650* c, unsigned* n, int* cycles) {
	uint8_t const high = S2650_NAME(Fetch)(m, c);
	uint8_t const low = S2650_NAME(Fetch)(m, c);
	uint16_t a = (uint16_t) ((c->pc & 0x6000) | (high & 0x1F) << 8 | low);
	if (high & 0x80) {
		a = S2650_NAME(Indirect)(m, a, cycles);
	}
	unsigned const control = (high >> 5) & 3;
	if (control) {
		uint8_t* const x = &S2650_REG(*n);
		*x = (uint8_t) (*x + (control == 1) - (control == 2));
		a = S2650_IN_PAGE(a, *x);
		*n = 0;
	}
	return a;
}

// A branch taken; a subroutine branch first pushes the address after it: SP counts on (from 7 back to 0)
// and its level gets the address
static inline void S2650_NAME(Jump)(struct S2650* c, uint16_t target, bool call) {
	if (call) {
		unsigned const sp = (c->psu + 1u) & S2650_SP;
		c->ras[sp] = c->pc;
		c->psu = (uint8_t) ((c->psu & ~S2650_SP) | sp);
	}
	c->pc = target;
}

// A relative branch: the displacement is fetched, its indirect address only when the branch is taken
static inline void S2650_NAME(BranchRelative)(S2650_BUS* m, struct S2650* c, bool taken, bool call, bool zero,
	int* cycles) {
	uint8_t const second = S2650_NAME(Fetch)(m, c);
	if (taken) {
		S2650_NAME(Jump)(c, S2650_NAME(Relative)(m, zero ? 0 : c->pc, second, cycles), call);
	}
}

// An absolute branch: 15 bits in the two bytes after the opcode, bit 7 for indirect; BXA and BSXA add R3
// (after an indirect address is fetched), within the target's page
static inline void S2650_NAME(BranchAbsolute)(S2650_BUS* m, struct S2650* c, bool taken, bool call,
	bool indexed, int* cycles) {
	uint8_t const high = S2650_NAME(Fetch)(m, c);
	uint8_t const low = S2650_NAME(Fetch)(m, c);
	if (taken) {
		uint16_t target = (uint16_t) ((high & 0x7F) << 8 | low);
		if (high & 0x80) {
			target = S2650_NAME(Indirect)(m, target, cycles);
		}
		if (indexed) {
			target = S2650_IN_PAGE(target, S2650_REG(3));
		}
		S2650_NAME(Jump)(c, target, call);
	}
}

// RETC and RETE taken: the address at SP's level, and SP back one
static inline void S2650_NAME(Return)(struct S2650* c) {
	unsigned const sp = c->psu & S2650_SP;
	c->pc = c->ras[sp] & 0x7FFF;
	c->psu = (uint8_t) ((c->psu & ~S2650_SP) | ((sp - 1u) & S2650_SP));
}

// A register loaded or changed, and the condition code from it as a two's complement number
static inline void S2650_NAME(Set)(struct S2650* c, unsigned n, uint8_t v) {
	S2650_REG(n) = v;
	c->psl = (uint8_t) ((c->psl & ~S2650_CC) | (v == 0 ? 0x00 : (v & 0x80) ? 0x80 : 0x40));
}

// ADD and SUB through the one adder, SUB adding the operand's complement with a carry in of 1 (so a
// borrow is a carry of 0), or with WC the carry: C from bit 7's carry, IDC from bit 3's, OVF when both
// inputs have one sign and the sum the other
static inline void S2650_NAME(Add)(struct S2650* c, unsigned n, uint8_t v, bool subtract) {
	uint8_t const a = S2650_REG(n);
	uint8_t const b = subtract ? (uint8_t) ~v : v;
	unsigned const carry = (c->psl & S2650_WC) ? (c->psl & S2650_C) : subtract;
	unsigned const sum = a + b + carry;
	uint8_t const result = (uint8_t) sum;
	c->psl = (uint8_t) ((c->psl & ~(S2650_C | S2650_IDC | S2650_OVF)) | (sum > 0xFF ? S2650_C : 0)
		| ((a & 15) + (b & 15) + carry > 15 ? S2650_IDC : 0) | ((~(a ^ b) & (a ^ result) & 0x80) ? S2650_OVF : 0));
	S2650_NAME(Set)(c, n, result);
}

// COM: the condition code from a against b, as two's complement numbers or, with COM set, as unsigned ones
// (the sign bits flipped make the one compare the other)
static inline void S2650_NAME(Compare)(struct S2650* c, uint8_t a, uint8_t b) {
	unsigned const sign = (c->psl & S2650_COM) ? 0x00 : 0x80;
	unsigned const x = a ^ sign, y = b ^ sign;
	c->psl = (uint8_t) ((c->psl & ~S2650_CC) | (x > y ? 0x40 : x < y ? 0x80 : 0x00));
}

// TMI, TPSU and TPSL: 00 if every bit the mask selects is set in v, 10 if not
static inline void S2650_NAME(Test)(struct S2650* c, uint8_t v, uint8_t mask) {
	c->psl = (uint8_t) ((c->psl & ~S2650_CC) | ((v & mask) == mask ? 0x00 : 0x80));
}

// RRL and RRR: alone, the eight bits round; with WC through C as a ninth, IDC getting the new bit 5 and
// OVF whether bit 7 changed
static inline void S2650_NAME(Rotate)(struct S2650* c, unsigned n, bool left) {
	uint8_t const v = S2650_REG(n);
	uint8_t w;
	if (c->psl & S2650_WC) {
		unsigned const carry = c->psl & S2650_C;
		w = left ? (uint8_t) (v << 1 | carry) : (uint8_t) (v >> 1 | carry << 7);
		c->psl = (uint8_t) ((c->psl & ~(S2650_C | S2650_IDC | S2650_OVF)) | (left ? v >> 7 : v & 1)
			| ((w & 0x20) ? S2650_IDC : 0) | (((v ^ w) & 0x80) ? S2650_OVF : 0));
	} else {
		w = left ? (uint8_t) (v << 1 | v >> 7) : (uint8_t) (v >> 1 | v << 7);
	}
	S2650_NAME(Set)(c, n, w);
}

static __attribute__((cold, unused)) void S2650_NAME(Reset)(struct S2650* c) {
	// RESET clears II, the interrupt waiting and the program counter, page bits too, and ends HALT's wait.
	// The registers, PSL, the stack, SP and F are kept: the manual doesn't name them, and a machine starts
	// from a zeroed struct.
	c->pc = 0;
	c->psu &= (uint8_t) ~S2650_II;
	c->halted = false;
}

// After a save state is put back into c: what a crafted state could leave wrong is put right, and a
// state the chip saved stays as it was. The bool is read as a byte and made 0 or 1, since a crafted
// state's 2 to 255 isn't a bool.
static __attribute__((cold, unused)) void S2650_NAME(Loaded)(struct S2650* c) {
	unsigned char b;
	_Static_assert(sizeof(bool) == 1, "a bool is a byte");
	memcpy(&b, &c->halted, 1);
	c->halted = b != 0;
	c->pc &= 0x7FFF;
	c->psu &= (uint8_t) ~0x18;
	for (unsigned n = 0; n < 8; n++) {
		c->ras[n] &= 0x7FFF;
	}
}

static inline int S2650_NAME(Step)(S2650_BUS* m, struct S2650* c) {
	if (!(c->psu & S2650_II) && S2650_INTREQ(m)) {
		// An interrupt: II set, and in place of the next instruction a ZBSR whose second byte the device
		// gives with INTACK. Two cycles, the vector's and then the branch's with the next fetch (Figure 12),
		// and two more for an indirect vector. It ends HALT's wait, stacking the address after the HALT.
		int cycles = 2;
		uint8_t const vector = (uint8_t) S2650_VECTOR(m);
		c->psu |= S2650_II;
		c->halted = false;
		S2650_NAME(Jump)(c, S2650_NAME(Relative)(m, 0, vector, &cycles), true);
		return cycles;
	}
	if (c->halted) {
		return 2;
	}
	unsigned const op = S2650_NAME(Fetch)(m, c);
	unsigned const function = op >> 5, type = (op >> 2) & 7, r = op & 3, cc = c->psl >> 6;
	int cycles = S2650_NAME(Cycles)[type];
	if (type < 4 && function != 6 && op != 0x40) {
		// The arithmetic group (but stores, and HALT in ANDZ's place): R0 with register r, the immediate
		// byte, or the byte at a relative or absolute address, with register r
		unsigned n = r;
		uint8_t v;
		if (type == 0) {
			v = S2650_REG(r);
			n = 0;
		} else if (type == 1) {
			v = S2650_NAME(Fetch)(m, c);
		} else if (type == 2) {
			uint16_t const a = S2650_NAME(Near)(m, c, &cycles);
			v = (uint8_t) S2650_READ(m, a);
		} else {
			uint16_t const a = S2650_NAME(Absolute)(m, c, &n, &cycles);
			v = (uint8_t) S2650_READ(m, a);
		}
		switch (function) {
		case 0: // LOD (LODZ 0 too; see the notes)
			S2650_NAME(Set)(c, n, v);
			break;
		case 1: // EOR
			S2650_NAME(Set)(c, n, S2650_REG(n) ^ v);
			break;
		case 2: // AND
			S2650_NAME(Set)(c, n, S2650_REG(n) & v);
			break;
		case 3: // IOR
			S2650_NAME(Set)(c, n, S2650_REG(n) | v);
			break;
		case 4: // ADD
			S2650_NAME(Add)(c, n, v, false);
			break;
		case 5: // SUB
			S2650_NAME(Add)(c, n, v, true);
			break;
		default: // COM: COMZ compares R0 with register r
			S2650_NAME(Compare)(c, S2650_REG(n), v);
			break;
		}
		return cycles;
	}
	if (type >= 6) {
		// The branch group, relative and absolute: on condition true, to subroutine on condition true,
		// on register non-zero, to subroutine on it, on condition false, to subroutine on it, on
		// incrementing register and on decrementing register. Condition 3 is always true; with the false
		// forms it makes ZBRR and ZBSR (relative to page 0's byte 0) and BXA and BSXA (indexed by R3).
		bool taken;
		switch (function) {
		case 0: case 1:
			taken = r == 3 || cc == r;
			break;
		case 2: case 3:
			taken = S2650_REG(r) != 0;
			break;
		case 4: case 5:
			taken = r == 3 || cc != r;
			break;
		case 6:
			taken = ++S2650_REG(r) != 0;
			break;
		default:
			taken = --S2650_REG(r) != 0;
			break;
		}
		bool const call = function == 1 || function == 3 || function == 5;
		bool const special = (function == 4 || function == 5) && r == 3;
		if (type == 6) {
			S2650_NAME(BranchRelative)(m, c, taken, call, special, &cycles);
		} else {
			S2650_NAME(BranchAbsolute)(m, c, taken, call, special, &cycles);
		}
		return cycles;
	}
	uint8_t v;
	switch (op) {
	case 0x12: // SPSU: SENSE as it is now, bits 4 and 3 as 0
		c->psu = (uint8_t) ((c->psu & ~S2650_S) | (S2650_SENSE(m) ? S2650_S : 0));
		S2650_NAME(Set)(c, 0, c->psu);
		break;
	case 0x13: // SPSL
		S2650_NAME(Set)(c, 0, c->psl);
		break;
	case 0x14: case 0x15: case 0x16: case 0x17: // RETC,v
		if (r == 3 || cc == r) {
			S2650_NAME(Return)(c);
		}
		break;
	case 0x30: case 0x31: case 0x32: case 0x33: // REDC,r
		S2650_NAME(Set)(c, r, (uint8_t) S2650_REDC(m));
		break;
	case 0x34: case 0x35: case 0x36: case 0x37: // RETE,v: II cleared when it returns
		if (r == 3 || cc == r) {
			S2650_NAME(Return)(c);
			c->psu &= (uint8_t) ~S2650_II;
		}
		break;
	case 0x40: // HALT: the wait until an interrupt or reset
		c->halted = true;
		break;
	case 0x50: case 0x51: case 0x52: case 0x53: // RRR,r
		S2650_NAME(Rotate)(c, r, false);
		break;
	case 0x54: case 0x55: case 0x56: case 0x57: // REDE,r v
		v = S2650_NAME(Fetch)(m, c);
		S2650_NAME(Set)(c, r, (uint8_t) S2650_REDE(m, v));
		break;
	case 0x70: case 0x71: case 0x72: case 0x73: // REDD,r
		S2650_NAME(Set)(c, r, (uint8_t) S2650_REDD(m));
		break;
	case 0x74: // CPSU: F, II and SP's bits the mask selects cleared (S follows its pin)
		v = S2650_NAME(Fetch)(m, c);
		c->psu &= (uint8_t) ~(v & (S2650_F | S2650_II | S2650_SP));
		break;
	case 0x75: // CPSL
		c->psl &= (uint8_t) ~S2650_NAME(Fetch)(m, c);
		break;
	case 0x76: // PPSU
		v = S2650_NAME(Fetch)(m, c);
		c->psu |= (uint8_t) (v & (S2650_F | S2650_II | S2650_SP));
		break;
	case 0x77: // PPSL
		c->psl |= S2650_NAME(Fetch)(m, c);
		break;
	case 0x92: // LPSU: F, II and SP from R0
		c->psu = (uint8_t) ((c->psu & S2650_S) | (c->r[0] & (S2650_F | S2650_II | S2650_SP)));
		break;
	case 0x93: // LPSL: every bit, RS and the condition code too
		c->psl = c->r[0];
		break;
	case 0x94: case 0x95: case 0x96: case 0x97: // DAR,r: ten added to each digit whose carry is clear,
		// digit by digit (C for bits 7-4, IDC for 3-0); C and IDC kept, and the condition code (see the notes)
		v = S2650_REG(r);
		if (!(c->psl & S2650_C)) {
			v = (uint8_t) (v + 0xA0);
		}
		if (!(c->psl & S2650_IDC)) {
			v = (uint8_t) ((v & 0xF0) | ((v + 0x0A) & 0x0F));
		}
		S2650_REG(r) = v;
		break;
	case 0xB0: case 0xB1: case 0xB2: case 0xB3: // WRTC,r
		S2650_WRTC(m, S2650_REG(r));
		break;
	case 0xB4: // TPSU: SENSE as it is now
		v = S2650_NAME(Fetch)(m, c);
		c->psu = (uint8_t) ((c->psu & ~S2650_S) | (S2650_SENSE(m) ? S2650_S : 0));
		S2650_NAME(Test)(c, c->psu, v);
		break;
	case 0xB5: // TPSL
		S2650_NAME(Test)(c, c->psl, S2650_NAME(Fetch)(m, c));
		break;
	case 0xC0: // NOP (STRZ 0's place)
		break;
	case 0xC1: case 0xC2: case 0xC3: // STRZ r
		S2650_NAME(Set)(c, r, c->r[0]);
		break;
	case 0xC8: case 0xC9: case 0xCA: case 0xCB: { // STRR,r (*)a
		uint16_t const a = S2650_NAME(Near)(m, c, &cycles);
		S2650_WRITE(m, a, S2650_REG(r));
		break;
	}
	case 0xCC: case 0xCD: case 0xCE: case 0xCF: { // STRA,r (*)a(,X)
		unsigned n = r;
		uint16_t const a = S2650_NAME(Absolute)(m, c, &n, &cycles);
		S2650_WRITE(m, a, S2650_REG(n));
		break;
	}
	case 0xD0: case 0xD1: case 0xD2: case 0xD3: // RRL,r
		S2650_NAME(Rotate)(c, r, true);
		break;
	case 0xD4: case 0xD5: case 0xD6: case 0xD7: // WRTE,r v
		v = S2650_NAME(Fetch)(m, c);
		S2650_WRTE(m, v, S2650_REG(r));
		break;
	case 0xF0: case 0xF1: case 0xF2: case 0xF3: // WRTD,r
		S2650_WRTD(m, S2650_REG(r));
		break;
	case 0xF4: case 0xF5: case 0xF6: case 0xF7: // TMI,r v
		S2650_NAME(Test)(c, S2650_REG(r), S2650_NAME(Fetch)(m, c));
		break;
	default:
		// What the manual doesn't list (10, 11, 90, 91, B6, B7, C4-C7): one byte, two cycles, nothing done
		cycles = 2;
		break;
	}
	return cycles;
}

// Notes on where the manual leaves a choice, and where MAME's s2650.cpp (0.289) differs from it:
// 1. Rotates without WC change only the register and the condition code, as the manual's description of
//    WC has it; MAME sets OVF from bit 7's change with WC clear too. With WC, OVF is cleared when bit 7
//    doesn't change (the manual says only that it's set when it does).
// 2. RETC takes 3 cycles, returning or not; MAME takes 5 when it returns (RETE 3 either way).
// 3. An interrupt takes 2 cycles (Figure 12 and its text: the vector, then the branch with the fetch at
//    the target), 4 with an indirect vector; MAME 3 and 5.
// 4. BXA and BSXA add R3 within the target's page, as no index crosses a page (Appendix F, note 6); MAME
//    adds it over all 15 bits.
// 5. RESET clears what the manual names, II and the program counter with its page, and ends HALT; MAME
//    also clears the registers, the stack and PSU and sets PSL to COM and WC.
// 6. A branch, subroutine branch or return not taken fetches no indirect address and takes no more
//    cycles; the manual says only that indirect addressing adds two. MAME does the same.
// 7. An indirect address's second byte is the next within the first's page, as the address adder wraps
//    relative and indexed addresses; the manual says only that the two bytes are contiguous. MAME the same.
// 8. SUB's IDC is bit 3's carry as C is bit 7's (1 for no borrow): the manual says "carry or borrow",
//    and DAR's table adds ten to the low digit when IDC is 0. MAME the same.
// 9. DAR leaves the condition code, which the manual calls meaningless, as it was, as MAME does.
// 10. LODZ 0 (00), whose result the manual calls indeterminate, loads R0 into itself and sets the
//    condition code, like IORZ 0 (60), which the assembler makes of it. MAME the same.
// 11. The opcodes the manual doesn't list do nothing in one byte and two cycles, as in MAME.
// 12. A halted Step gives 2 cycles, the shortest instruction's, so an interrupt ends the wait within 2.
// 13. INTREQ is a level, looked at as Step begins and not latched: a request dropped before it's taken
//    is lost (the manual has the device hold it until INTACK), and one waiting when II clears is taken
//    before the next instruction, as the manual says.

#undef S2650_REG
#undef S2650_IN_PAGE
