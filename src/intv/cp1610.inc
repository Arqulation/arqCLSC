/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CP1610's instructions (cp1610.h has its registers), one at a time. Included by the machine after it
// defines:
//   CP1610_NAME(x)      a prefix for the functions made here (e.g. intvCpu##x)
//   CP1610_BUS          the type passed through to the bus (the machine)
//   CP1610_RD(m, a)     a read of the 16-bit word at a
//   CP1610_WR(m, a, v)  a write
// and may define CP1610_SIN(m, c), what SIN does besides taking its cycles (nothing without it).
// and gets CP1610_NAME(Step), which runs one instruction and gives its cycles, CP1610_NAME(Interrupt),
// which takes an interrupt to a vector, and CP1610_NAME(Reset).
//
// From GI's CP-1600 Users Manual: an instruction is the low 10 bits of its word. The external
// references (MVO, MVI, ADD, SUB, CMP, AND and XOR) address memory directly (mode 0, the address in
// the next word), through R1 to R3, through R4 and R5 incremented after, through R6 as a stack
// (incremented after a write, decremented before a read) or through R7, which gives the next word as
// immediate data. After SDBD their data is two bytes, the low byte first, from successive words
// through R4, R5 and R7, from the same word twice through R1 to R3.
//
// The cycles are the manual's, with two exceptions documented elsewhere and noted at each: SWAP's
// two-position form copies the low byte to both halves (the manual says it swaps back), and SDBD adds
// 2 cycles to the instruction after it (the manual gives the pair's total).

#define CP1610_R(a) CP1610_RD(m, (uint16_t) (a))
#define CP1610_W(a, v) CP1610_WR(m, (uint16_t) (a), (uint16_t) (v))

static void CP1610_NAME(Reset)(struct Cp1610* c, uint16_t vector) {
	c->r[7] = vector;
	c->intr = 0;
	c->sdbd = 0;
	c->interruptible = 1;
	c->halted = 0;
}

static inline void CP1610_NAME(Sz)(struct Cp1610* c, uint16_t v) {
	c->s = v >> 15;
	c->z = !v;
}

// The shifts right set S from bit 7 of the result
static inline void CP1610_NAME(SzRight)(struct Cp1610* c, uint16_t v) {
	c->s = v >> 7 & 1;
	c->z = !v;
}

// a + b + carry, setting all four flags
static inline uint16_t CP1610_NAME(Add)(struct Cp1610* c, uint16_t a, uint16_t b, unsigned carry) {
	uint32_t const sum = (uint32_t) a + b + carry;
	uint16_t const r = (uint16_t) sum;
	c->c = (uint8_t) (sum >> 16);
	c->ov = (uint8_t) ((~(a ^ b) & (a ^ r)) >> 15 & 1);
	CP1610_NAME(Sz)(c, r);
	return r;
}

// a - b, as the CPU does it: a + ~b + 1, so the carry is set when nothing is borrowed
static inline uint16_t CP1610_NAME(Sub)(struct Cp1610* c, uint16_t a, uint16_t b) {
	return CP1610_NAME(Add)(c, a, (uint16_t) ~b, 1);
}

// The status word, S, Z, OV and C in bits 7 to 4 and again in 15 to 12
static inline uint16_t CP1610_NAME(Status)(const struct Cp1610* c) {
	unsigned const nibble = (unsigned) (c->s << 3 | c->z << 2 | c->ov << 1 | c->c);
#ifdef CP1610_SWD_LOW
	return (uint16_t) (nibble << 4 | nibble << 12 | c->low | c->low << 8);
#else
	return (uint16_t) (nibble << 4 | nibble << 12);
#endif
}

// The operand of an external reference other than MVO, with the mode's own register changes. *extra
// gets the cycles beyond the instruction's 8 (2 more for direct addressing, 3 for the stack, 2 after
// SDBD).
static inline uint16_t CP1610_NAME(Operand)(CP1610_BUS* m, struct Cp1610* c, int mode, int* extra) {
	if (mode == 0) {
		uint16_t const address = CP1610_R(c->r[7]++);
		*extra = 2;
		if (c->sdbd) {
			// Not a mode the manual supports with SDBD: the two bytes from the address and the next
			*extra += 2;
			return (uint16_t) ((CP1610_R(address) & 0xFF) | (CP1610_R(address + 1) & 0xFF) << 8);
		}
		return CP1610_R(address);
	}
	if (mode == 6) {
		*extra = 3;
		if (c->sdbd) {
			// Not supported by the manual either: the low byte from the top of the stack, the high byte from below it
			*extra += 2;
			uint16_t const low = (uint16_t) (CP1610_R(--c->r[6]) & 0xFF);
			return (uint16_t) (low | (CP1610_R(--c->r[6]) & 0xFF) << 8);
		}
		return CP1610_R(--c->r[6]);
	}
	*extra = 0;
	uint16_t const address = c->r[mode];
	// R4, R5 and R7 (immediate data) step on after each word they give
	bool const steps = mode >= 4;
	if (!c->sdbd) {
		if (steps) {
			c->r[mode]++;
		}
		return CP1610_R(address);
	}
	*extra = 2;
	uint16_t const low = (uint16_t) (CP1610_R(address) & 0xFF);
	if (steps) {
		c->r[mode] = (uint16_t) (address + 2);
		return (uint16_t) (low | (CP1610_R(address + 1) & 0xFF) << 8);
	}
	return (uint16_t) (low | (CP1610_R(address) & 0xFF) << 8);
}

// A shift or rotate of register r (op's low 2 bits), one or two positions; not interruptible
static int CP1610_NAME(Shift)(struct Cp1610* c, unsigned op) {
	int const r = op & 3;
	bool const two = op & 4;
	uint16_t v = c->r[r];
	switch (op >> 3 & 7) {
	case 0:
		// SWAP: the bytes swapped; twice, the low byte copied to both halves (as the CPU does, though the
		// manual says the second swap undoes the first)
		v = two ? (uint16_t) ((v & 0xFF) << 8 | (v & 0xFF)) : (uint16_t) (v << 8 | v >> 8);
		CP1610_NAME(SzRight)(c, v);
		break;
	case 1:
		// SLL
		v = (uint16_t) (v << (two ? 2 : 1));
		CP1610_NAME(Sz)(c, v);
		break;
	case 2:
		// RLC: through C (and OV for two, C the upper of the two bits rotated in)
		if (two) {
			uint16_t const in = (uint16_t) (c->c << 1 | c->ov);
			c->c = v >> 15;
			c->ov = v >> 14 & 1;
			v = (uint16_t) (v << 2 | in);
		} else {
			uint16_t const in = c->c;
			c->c = v >> 15;
			v = (uint16_t) (v << 1 | in);
		}
		CP1610_NAME(Sz)(c, v);
		break;
	case 3:
		// SLLC: the bits shifted out to C (and OV)
		if (two) {
			c->c = v >> 15;
			c->ov = v >> 14 & 1;
			v = (uint16_t) (v << 2);
		} else {
			c->c = v >> 15;
			v = (uint16_t) (v << 1);
		}
		CP1610_NAME(Sz)(c, v);
		break;
	case 4:
		// SLR
		v = (uint16_t) (v >> (two ? 2 : 1));
		CP1610_NAME(SzRight)(c, v);
		break;
	case 5:
		// SAR
		v = (uint16_t) ((int16_t) v >> (two ? 2 : 1));
		CP1610_NAME(SzRight)(c, v);
		break;
	case 6:
		// RRC: through C (and OV for two: C into bit 14, OV into bit 15; bit 0 to C, bit 1 to OV)
		if (two) {
			uint16_t const in = (uint16_t) (c->ov << 15 | c->c << 14);
			c->c = v & 1;
			c->ov = v >> 1 & 1;
			v = (uint16_t) (v >> 2 | in);
		} else {
			uint16_t const in = (uint16_t) (c->c << 15);
			c->c = v & 1;
			v = (uint16_t) (v >> 1 | in);
		}
		CP1610_NAME(SzRight)(c, v);
		break;
	default:
		// SARC: arithmetic, the bits shifted out to C (and OV)
		if (two) {
			c->ov = v >> 1 & 1;
		}
		c->c = v & 1;
		v = (uint16_t) ((int16_t) v >> (two ? 2 : 1));
		CP1610_NAME(SzRight)(c, v);
		break;
	}
	c->r[r] = v;
	return two ? 8 : 6;
}

// A branch, relative to the address after its two words: forward by the displacement, or back by it
// and one more (a ones' complement subtraction)
static int CP1610_NAME(Branch)(CP1610_BUS* m, struct Cp1610* c, unsigned op) {
	uint16_t const displacement = CP1610_R(c->r[7]++);
	bool taken;
	if (op & 0x10) {
		// BEXT: the external conditions, none of which the Intellivision wires
		taken = false;
	} else {
		switch (op & 7) {
		case 0: taken = true; break;
		case 1: taken = c->c; break;
		case 2: taken = c->ov; break;
		case 3: taken = !c->s; break;
		case 4: taken = c->z; break;
		case 5: taken = c->s ^ c->ov; break;
		case 6: taken = c->z | (c->s ^ c->ov); break;
		default: taken = c->s ^ c->c; break;
		}
		taken ^= (op & 8) != 0;
	}
	if (!taken) {
		return 7;
	}
	c->r[7] = op & 0x20 ? (uint16_t) (c->r[7] + (uint16_t) ~displacement) : (uint16_t) (c->r[7] + displacement);
	return 9;
}

// One instruction: its cycles
static int CP1610_NAME(Step)(CP1610_BUS* m, struct Cp1610* c) {
	unsigned const op = CP1610_R(c->r[7]++) & 0x3FF;
	bool const sdbd = c->sdbd;
	c->sdbd = 0;
	c->interruptible = 1;
	if (op < 0x008) {
		c->interruptible = 0;
		switch (op) {
		case 0x000:
			// HLT
			c->halted = 1;
			return 4;
		case 0x001:
			c->sdbd = 1;
			return 4;
		case 0x002:
			c->intr = 1;
			return 4;
		case 0x003:
			c->intr = 0;
			return 4;
		case 0x004: {
			// J, JE, JD, JSR, JSRE, JSRD: bits 9-8 of the second word the register for the return address
			// (R4, R5, R6, or none), 7-2 the address's top 6 bits, 1-0 the interrupt system's change; the
			// third word's 10 bits the address's rest
			uint16_t const second = CP1610_R(c->r[7]), third = CP1610_R(c->r[7] + 1);
			c->r[7] += 2;
			unsigned const save = second >> 8 & 3;
			if (save != 3) {
				c->r[4 + save] = c->r[7];
			}
			if ((second & 3) == 1) {
				c->intr = 1;
			} else if ((second & 3) == 2) {
				c->intr = 0;
			}
			c->r[7] = (uint16_t) ((second & 0xFC) << 8 | (third & 0x3FF));
			c->interruptible = 1;
			return 12;
		}
		case 0x005:
			// TCI: a pulse the Intellivision doesn't use
			return 4;
		case 0x006:
			c->c = 0;
			return 4;
		default:
			c->c = 1;
			return 4;
		}
	}
	if (op < 0x030) {
		// INCR, DECR, COMR, NEGR, ADCR
		int const d = op & 7;
		uint16_t const v = c->r[d];
		switch (op >> 3) {
		case 1: CP1610_NAME(Sz)(c, c->r[d] = (uint16_t) (v + 1)); break;
		case 2: CP1610_NAME(Sz)(c, c->r[d] = (uint16_t) (v - 1)); break;
		case 3: CP1610_NAME(Sz)(c, c->r[d] = (uint16_t) ~v); break;
		case 4: c->r[d] = CP1610_NAME(Add)(c, 0, (uint16_t) ~v, 1); break;
		default: c->r[d] = CP1610_NAME(Add)(c, v, 0, c->c); break;
		}
		return 6;
	}
	if (op < 0x038) {
		// GSWD R0-R3; NOP; SIN (a pulse the Intellivision doesn't use: a machine may define CP1610_SIN(m, c)
		// for it, as the Intellivision's Emu-Link does)
		if (op < 0x034) {
			c->r[op & 3] = CP1610_NAME(Status)(c);
		}
#ifdef CP1610_SIN
		else if (op >= 0x036) {
			CP1610_SIN(m, c);
		}
#endif
		return 6;
	}
	if (op < 0x040) {
		// RSWD
		uint16_t const v = c->r[op & 7];
		c->s = v >> 7 & 1;
		c->z = v >> 6 & 1;
		c->ov = v >> 5 & 1;
		c->c = v >> 4 & 1;
#ifdef CP1610_SWD_LOW
		c->low = v & 15;
#endif
		return 6;
	}
	if (op < 0x080) {
		c->interruptible = 0;
		return CP1610_NAME(Shift)(c, op);
	}
	if (op < 0x200) {
		// MOVR, ADDR, SUBR, CMPR, ANDR, XORR: source in bits 5-3, destination in 2-0
		int const s = op >> 3 & 7, d = op & 7;
		uint16_t const a = c->r[s], b = c->r[d];
		switch (op >> 6) {
		case 2:
			c->r[d] = a;
			CP1610_NAME(Sz)(c, a);
			return d >= 6 ? 7 : 6;
		case 3: c->r[d] = CP1610_NAME(Add)(c, b, a, 0); break;
		case 4: c->r[d] = CP1610_NAME(Sub)(c, b, a); break;
		case 5: CP1610_NAME(Sub)(c, b, a); break;
		case 6: CP1610_NAME(Sz)(c, c->r[d] = a & b); break;
		default: CP1610_NAME(Sz)(c, c->r[d] = a ^ b); break;
		}
		return 6;
	}
	if (op < 0x240) {
		return CP1610_NAME(Branch)(m, c, op);
	}
	int const mode = op >> 3 & 7, reg = op & 7;
	if (op < 0x280) {
		// MVO: not interruptible. Direct, or through a register: R4 and R5 step on after, R6 pushes
		// (stepping on after) and R7 writes the word after the instruction (MVOI).
		c->interruptible = 0;
		uint16_t const v = c->r[reg];
		if (mode == 0) {
			uint16_t const address = CP1610_R(c->r[7]++);
			CP1610_W(address, v);
			return 11;
		}
		uint16_t const address = c->r[mode];
		if (mode >= 4) {
			c->r[mode]++;
		}
		CP1610_W(address, v);
		return 9;
	}
	// MVI, ADD, SUB, CMP, AND, XOR
	c->sdbd = sdbd;
	int extra;
	uint16_t const v = CP1610_NAME(Operand)(m, c, mode, &extra);
	c->sdbd = 0;
	uint16_t const d = c->r[reg];
	switch (op >> 6) {
	case 10: c->r[reg] = v; break;
	case 11: c->r[reg] = CP1610_NAME(Add)(c, d, v, 0); break;
	case 12: c->r[reg] = CP1610_NAME(Sub)(c, d, v); break;
	case 13: CP1610_NAME(Sub)(c, d, v); break;
	case 14: CP1610_NAME(Sz)(c, c->r[reg] = d & v); break;
	default: CP1610_NAME(Sz)(c, c->r[reg] = d ^ v); break;
	}
	return 8 + extra;
}

// An interrupt, taken after an interruptible instruction: the program counter pushed and the vector the
// machine puts on the bus jumped to
static int CP1610_NAME(Interrupt)(CP1610_BUS* m, struct Cp1610* c, uint16_t vector) {
	CP1610_W(c->r[6]++, c->r[7]);
	c->r[7] = vector;
	return 9;
}

#undef CP1610_R
#undef CP1610_W
