/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 6809, an instruction at a time, from Motorola's MC6809E data sheet (Table 9 and Figure 18 for the
// instructions and their cycles, Table 2 for the indexed forms, Figures 8, 9 and 16 for the interrupts and
// SYNC) and its MC6809-MC6809E programming manual (Appendix A for what each instruction does to the
// condition codes, Section 3 and Figure 3-1 for the interrupts, Table C-1 for the cycles). Included by
// each machine after it defines:
//   M6809_NAME(x)            a prefix for the functions made here (e.g. vecCpu##x)
//   M6809_BUS                the type passed through to the bus (the machine)
//   M6809_READ(m, a)         memory's byte at a (16 bits)
//   M6809_WRITE(m, a, v)     memory's byte at a written
//   M6809_TIME(m, k)         (optional) the byte an instruction reads or writes next is on the bus in its
//                            k-th cycle (from 1). Said before each byte of an operand in memory; not for
//                            the instruction's own bytes, the stacks, vectors or an indirect's pointer
//   M6809_IRQ(m)             nonzero while IRQ is asserted (low)
//   M6809_FIRQ(m)            nonzero while FIRQ is asserted (low)
// and gets M6809_NAME(Step)(m, c), which runs one instruction, takes an interrupt or waits, and gives the
// E cycles it took; M6809_NAME(Nmi)(c), to call on NMI's falling edge; M6809_NAME(Reset)(m, c), which
// fetches the reset vector; and M6809_NAME(Loaded)(c), to call after a save state is put back into c (a
// crafted one checked, a saved one unchanged).
//
// Time: an instruction takes the cycles in Motorola's tables, its base count, Table 2's extra cycles for
// its indexed postbyte, one more for each byte pushed or pulled, one more for a long conditional branch
// taken, and 15 for RTI with E set, 6 without. An interrupt is taken between instructions, from IRQ and
// FIRQ as they stand when Step begins (levels, not latched) and the NMI edge latched by Nmi: NMI and IRQ
// in 19 cycles (Figure 8), FIRQ in 10 (Figure 9). The waits give one cycle a Step, so a machine's loop
// keeps its time moving: SYNC's Step gives 3 (its fetch, its execute cycle and the first sync acknowledge
// cycle), then 1 for each Step with no interrupt line asserted; when a line is, 1 more (the sync's last
// cycle) if its interrupt is masked, else the interrupt's 19 or 10, whose first cycle is the sync's last
// (Figure 16, note 1). So SYNC takes 4 at the least, as Table C-1 has it. CWAI's Step gives 16 (its fetches,
// a dead cycle and the 12 bytes stacked), then 1 for each Step without an interrupt it can take, then 4
// for the vector fetch (20 at the least). The free-running mode gives 1 a Step until a reset.

#include <string.h>

#ifndef M6809_TIME
#define M6809_TIME(m, k) ((void) (k))
#endif

// The byte at the program counter, which then counts on
static inline uint8_t M6809_NAME(Fetch)(M6809_BUS* m, struct M6809* c) {
	uint16_t const a = c->pc;
	c->pc = (uint16_t) (a + 1);
	return (uint8_t) M6809_READ(m, a);
}

static inline uint16_t M6809_NAME(Fetch16)(M6809_BUS* m, struct M6809* c) {
	unsigned const high = M6809_NAME(Fetch)(m, c);
	return (uint16_t) (high << 8 | M6809_NAME(Fetch)(m, c));
}

static inline uint8_t M6809_NAME(Read)(M6809_BUS* m, uint16_t a) {
	return (uint8_t) M6809_READ(m, a);
}

// A 16-bit operand: the high byte at a, the low at the next address (after FFFF, 0000)
static inline uint16_t M6809_NAME(Read16)(M6809_BUS* m, uint16_t a) {
	unsigned const high = M6809_NAME(Read)(m, a);
	return (uint16_t) (high << 8 | M6809_NAME(Read)(m, (uint16_t) (a + 1)));
}

static inline void M6809_NAME(Write16)(M6809_BUS* m, uint16_t a, uint16_t v) {
	M6809_WRITE(m, a, (uint8_t) (v >> 8));
	M6809_WRITE(m, (uint16_t) (a + 1), (uint8_t) v);
}

// The same for an operand, its (first) byte in cycle k
static inline uint8_t M6809_NAME(ReadAt)(M6809_BUS* m, uint16_t a, int k) {
	M6809_TIME(m, k);
	return M6809_NAME(Read)(m, a);
}

static inline uint16_t M6809_NAME(Read16At)(M6809_BUS* m, uint16_t a, int k) {
	unsigned const high = M6809_NAME(ReadAt)(m, a, k);
	return (uint16_t) (high << 8 | M6809_NAME(ReadAt)(m, (uint16_t) (a + 1), k + 1));
}

static inline void M6809_NAME(WriteAt)(M6809_BUS* m, uint16_t a, uint8_t v, int k) {
	M6809_TIME(m, k);
	M6809_WRITE(m, a, v);
}

static inline void M6809_NAME(Write16At)(M6809_BUS* m, uint16_t a, uint16_t v, int k) {
	M6809_NAME(WriteAt)(m, a, (uint8_t) (v >> 8), k);
	M6809_NAME(WriteAt)(m, (uint16_t) (a + 1), (uint8_t) v, k + 1);
}

static inline uint16_t M6809_NAME(D)(const struct M6809* c) {
	return (uint16_t) (c->a << 8 | c->b);
}

static inline void M6809_NAME(SetD)(struct M6809* c, unsigned v) {
	c->a = (uint8_t) (v >> 8);
	c->b = (uint8_t) v;
}

// An 8-bit two's complement number widened to 16 bits
static inline uint16_t M6809_NAME(Signed)(uint8_t v) {
	return (uint16_t) ((v ^ 0x80u) - 0x80u);
}

// A direct address: DP for the high byte, the byte after the opcode for the low
static inline uint16_t M6809_NAME(Direct)(M6809_BUS* m, struct M6809* c) {
	return (uint16_t) (c->dp << 8 | M6809_NAME(Fetch)(m, c));
}

// An indexed address from its postbyte (Figure 15) and the bytes after it, Table 2's extra cycles for the
// form added to *cycles. Bits 6-5 pick X, Y, U or S. With bit 7 clear, bits 4-0 are an offset (-16 to
// +15). With it set, bits 3-0 give the form and bit 4 makes it indirect: the address is read from the one
// formed, three cycles more. Auto-increment adds after the register is used, auto-decrement takes before.
// A PC-relative offset is from the byte after the offset. Bits 3-0 of 7, A and E, and the forms Motorola
// doesn't list, are in the notes.
static inline uint16_t M6809_NAME(Indexed)(M6809_BUS* m, struct M6809* c, int* cycles) {
	unsigned const post = M6809_NAME(Fetch)(m, c);
	uint16_t* const r = &c->pointer[(post >> 5) & 3];
	if (!(post & 0x80)) {
		*cycles += 1;
		return (uint16_t) (*r + (post & 0x0F) - (post & 0x10));
	}
	uint16_t a;
	int more;
	switch (post & 0x0F) {
	case 0x0: // ,R+
		a = *r;
		*r = (uint16_t) (a + 1);
		more = 2;
		break;
	case 0x1: // ,R++
		a = *r;
		*r = (uint16_t) (a + 2);
		more = 3;
		break;
	case 0x2: // ,-R
		a = *r = (uint16_t) (*r - 1);
		more = 2;
		break;
	case 0x3: // ,--R
		a = *r = (uint16_t) (*r - 2);
		more = 3;
		break;
	case 0x4: // ,R
		a = *r;
		more = 0;
		break;
	case 0x5: // B,R
		a = (uint16_t) (*r + M6809_NAME(Signed)(c->b));
		more = 1;
		break;
	case 0x6: // A,R
		a = (uint16_t) (*r + M6809_NAME(Signed)(c->a));
		more = 1;
		break;
	case 0x8: { // n,R with an 8-bit offset
		uint8_t const offset = M6809_NAME(Fetch)(m, c);
		a = (uint16_t) (*r + M6809_NAME(Signed)(offset));
		more = 1;
		break;
	}
	case 0x9: { // n,R with a 16-bit offset
		uint16_t const offset = M6809_NAME(Fetch16)(m, c);
		a = (uint16_t) (*r + offset);
		more = 4;
		break;
	}
	case 0xB: // D,R
		a = (uint16_t) (*r + M6809_NAME(D)(c));
		more = 4;
		break;
	case 0xC: { // n,PCR with an 8-bit offset
		uint8_t const offset = M6809_NAME(Fetch)(m, c);
		a = (uint16_t) (c->pc + M6809_NAME(Signed)(offset));
		more = 1;
		break;
	}
	case 0xD: { // n,PCR with a 16-bit offset
		uint16_t const offset = M6809_NAME(Fetch16)(m, c);
		a = (uint16_t) (c->pc + offset);
		more = 5;
		break;
	}
	case 0xF: // [n], extended indirect, with bit 4 (5 cycles in all)
		a = M6809_NAME(Fetch16)(m, c);
		more = 2;
		break;
	default: // 7, A and E
		a = 0;
		more = -1;
		break;
	}
	if (post & 0x10) {
		a = M6809_NAME(Read16)(m, a);
		more += 3;
	}
	*cycles += more;
	return a;
}

// Pushes and pulls: S or U counts down before each byte pushed and up after each pulled, so it points at
// the last byte pushed
static inline void M6809_NAME(Push8)(M6809_BUS* m, uint16_t* sp, uint8_t v) {
	*sp = (uint16_t) (*sp - 1);
	M6809_WRITE(m, *sp, v);
}

static inline void M6809_NAME(Push16)(M6809_BUS* m, uint16_t* sp, uint16_t v) {
	M6809_NAME(Push8)(m, sp, (uint8_t) v);
	M6809_NAME(Push8)(m, sp, (uint8_t) (v >> 8));
}

static inline uint8_t M6809_NAME(Pull8)(M6809_BUS* m, uint16_t* sp) {
	uint8_t const v = M6809_NAME(Read)(m, *sp);
	*sp = (uint16_t) (*sp + 1);
	return v;
}

static inline uint16_t M6809_NAME(Pull16)(M6809_BUS* m, uint16_t* sp) {
	unsigned const high = M6809_NAME(Pull8)(m, sp);
	return (uint16_t) (high << 8 | M6809_NAME(Pull8)(m, sp));
}

// PSHS and PSHU, and the stacking of an interrupt: the registers the mask's bits name, from bit 7 to bit 0
// PC, the other stack's pointer (U on S, S on U), Y, X, DP, B, A and CC, so CC ends at the lowest address.
// Gives the bytes pushed.
static inline int M6809_NAME(Push)(M6809_BUS* m, struct M6809* c, uint16_t* sp, unsigned mask) {
	int bytes = 0;
	if (mask & 0x80) {
		M6809_NAME(Push16)(m, sp, c->pc);
		bytes += 2;
	}
	if (mask & 0x40) {
		M6809_NAME(Push16)(m, sp, sp == &c->s ? c->u : c->s);
		bytes += 2;
	}
	if (mask & 0x20) {
		M6809_NAME(Push16)(m, sp, c->y);
		bytes += 2;
	}
	if (mask & 0x10) {
		M6809_NAME(Push16)(m, sp, c->x);
		bytes += 2;
	}
	if (mask & 0x08) {
		M6809_NAME(Push8)(m, sp, c->dp);
		bytes++;
	}
	if (mask & 0x04) {
		M6809_NAME(Push8)(m, sp, c->b);
		bytes++;
	}
	if (mask & 0x02) {
		M6809_NAME(Push8)(m, sp, c->a);
		bytes++;
	}
	if (mask & 0x01) {
		M6809_NAME(Push8)(m, sp, c->cc);
		bytes++;
	}
	return bytes;
}

// PULS and PULU, and RTI: the same registers the other way, CC first. Pulling S (PULU) arms NMI, as a load
// of S. Gives the bytes pulled.
static inline int M6809_NAME(Pull)(M6809_BUS* m, struct M6809* c, uint16_t* sp, unsigned mask) {
	int bytes = 0;
	if (mask & 0x01) {
		c->cc = M6809_NAME(Pull8)(m, sp);
		bytes++;
	}
	if (mask & 0x02) {
		c->a = M6809_NAME(Pull8)(m, sp);
		bytes++;
	}
	if (mask & 0x04) {
		c->b = M6809_NAME(Pull8)(m, sp);
		bytes++;
	}
	if (mask & 0x08) {
		c->dp = M6809_NAME(Pull8)(m, sp);
		bytes++;
	}
	if (mask & 0x10) {
		c->x = M6809_NAME(Pull16)(m, sp);
		bytes += 2;
	}
	if (mask & 0x20) {
		c->y = M6809_NAME(Pull16)(m, sp);
		bytes += 2;
	}
	if (mask & 0x40) {
		if (sp == &c->s) {
			c->u = M6809_NAME(Pull16)(m, sp);
		} else {
			c->s = M6809_NAME(Pull16)(m, sp);
			c->nmiArmed = true;
		}
		bytes += 2;
	}
	if (mask & 0x80) {
		c->pc = M6809_NAME(Pull16)(m, sp);
		bytes += 2;
	}
	return bytes;
}

// The entire state stacked on S (with E set first by the interrupts and SWIs that set it) or only PC and
// CC (FIRQ, E cleared first), then the masks set and the vector fetched
static inline void M6809_NAME(Vector)(M6809_BUS* m, struct M6809* c, uint16_t vector, unsigned masks) {
	c->cc = (uint8_t) (c->cc | masks);
	c->pc = M6809_NAME(Read16)(m, vector);
}

static inline void M6809_NAME(StackEntire)(M6809_BUS* m, struct M6809* c) {
	c->cc = (uint8_t) (c->cc | M6809_E);
	M6809_NAME(Push)(m, c, &c->s, 0xFF);
}

// N and Z from an 8-bit or a 16-bit result
static inline unsigned M6809_NAME(Nz8)(unsigned v) {
	return ((v >> 4) & M6809_N) | ((v & 0xFF) ? 0 : M6809_Z);
}

static inline unsigned M6809_NAME(Nz16)(unsigned v) {
	return ((v >> 12) & M6809_N) | ((v & 0xFFFF) ? 0 : M6809_Z);
}

// The flags in clear replaced by those in set
static inline void M6809_NAME(Flags)(struct M6809* c, unsigned clear, unsigned set) {
	c->cc = (uint8_t) ((c->cc & ~clear) | set);
}

// ADD and ADC: H from bit 3's carry, V when both inputs have one sign and the sum the other, C from bit 7's
// carry
static inline uint8_t M6809_NAME(Add8)(struct M6809* c, unsigned a, unsigned b, unsigned carry) {
	unsigned const r = a + b + carry;
	M6809_NAME(Flags)(c, M6809_H | M6809_N | M6809_Z | M6809_V | M6809_C, (((a ^ b ^ r) & 0x10) << 1)
		| M6809_NAME(Nz8)(r) | (((a ^ r) & (b ^ r) & 0x80) >> 6) | ((r >> 8) & M6809_C));
	return (uint8_t) r;
}

// SUB, SBC, CMP and NEG: C is the borrow, V set when the inputs' signs differ and the result's is the
// subtrahend's; H is left (the data sheet calls it undefined after a subtraction)
static inline uint8_t M6809_NAME(Sub8)(struct M6809* c, unsigned a, unsigned b, unsigned borrow) {
	unsigned const r = a - b - borrow;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz8)(r)
		| (((a ^ b) & (a ^ r) & 0x80) >> 6) | ((r >> 8) & M6809_C));
	return (uint8_t) r;
}

static inline uint16_t M6809_NAME(Add16)(struct M6809* c, unsigned a, unsigned b) {
	unsigned const r = a + b;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz16)(r)
		| (((a ^ r) & (b ^ r) & 0x8000) >> 14) | ((r >> 16) & M6809_C));
	return (uint16_t) r;
}

static inline uint16_t M6809_NAME(Sub16)(struct M6809* c, unsigned a, unsigned b) {
	unsigned const r = a - b;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz16)(r)
		| (((a ^ b) & (a ^ r) & 0x8000) >> 14) | ((r >> 16) & M6809_C));
	return (uint16_t) r;
}

// AND, OR, EOR, BIT, loads and stores: N and Z from the value, V cleared, C left
static inline uint8_t M6809_NAME(Logic8)(struct M6809* c, unsigned v) {
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_NAME(Nz8)(v));
	return (uint8_t) v;
}

static inline uint16_t M6809_NAME(Logic16)(struct M6809* c, unsigned v) {
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_NAME(Nz16)(v));
	return (uint16_t) v;
}

// The read-modify-write instructions on a byte (Appendix A)
static inline uint8_t M6809_NAME(Neg8)(struct M6809* c, uint8_t v) {
	return M6809_NAME(Sub8)(c, 0, v, 0);
}

static inline uint8_t M6809_NAME(Com8)(struct M6809* c, uint8_t v) {
	unsigned const r = ~v & 0xFFu;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz8)(r) | M6809_C);
	return (uint8_t) r;
}

// LSR: 0 into bit 7, bit 0 into C, N cleared
static inline uint8_t M6809_NAME(Lsr8)(struct M6809* c, uint8_t v) {
	unsigned const r = v >> 1;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_C, M6809_NAME(Nz8)(r) | (v & 1u));
	return (uint8_t) r;
}

// ROR: C into bit 7, bit 0 into C
static inline uint8_t M6809_NAME(Ror8)(struct M6809* c, uint8_t v) {
	unsigned const r = (v >> 1) | (c->cc & M6809_C) << 7;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_C, M6809_NAME(Nz8)(r) | (v & 1u));
	return (uint8_t) r;
}

// ASR: bit 7 kept, bit 0 into C; V left
static inline uint8_t M6809_NAME(Asr8)(struct M6809* c, uint8_t v) {
	unsigned const r = (v >> 1) | (v & 0x80u);
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_C, M6809_NAME(Nz8)(r) | (v & 1u));
	return (uint8_t) r;
}

// ASL (LSL) and ROL: bit 7 into C, V from bit 7 exclusive-or bit 6; ROL takes C into bit 0
static inline uint8_t M6809_NAME(Asl8)(struct M6809* c, uint8_t v) {
	unsigned const r = (unsigned) v << 1;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz8)(r) | (((v ^ r) & 0x80) >> 6)
		| (v >> 7));
	return (uint8_t) r;
}

static inline uint8_t M6809_NAME(Rol8)(struct M6809* c, uint8_t v) {
	unsigned const r = (unsigned) v << 1 | (c->cc & M6809_C);
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_NAME(Nz8)(r) | (((v ^ r) & 0x80) >> 6)
		| (v >> 7));
	return (uint8_t) r;
}

// DEC and INC: V when the result passes between 80 and 7F; C left
static inline uint8_t M6809_NAME(Dec8)(struct M6809* c, uint8_t v) {
	unsigned const r = (v - 1u) & 0xFF;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_NAME(Nz8)(r) | (v == 0x80 ? M6809_V : 0));
	return (uint8_t) r;
}

static inline uint8_t M6809_NAME(Inc8)(struct M6809* c, uint8_t v) {
	unsigned const r = (v + 1u) & 0xFF;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_NAME(Nz8)(r) | (v == 0x7F ? M6809_V : 0));
	return (uint8_t) r;
}

static inline uint8_t M6809_NAME(Clr8)(struct M6809* c, uint8_t v) {
	(void) v;
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V | M6809_C, M6809_Z);
	return 0;
}

// The undocumented ones (see the notes): NEG, or COM with C set (02); DEC with C set if the byte wasn't 0
// (0B); CLR leaving C (4E, 5E)
static inline uint8_t M6809_NAME(Xnc8)(struct M6809* c, uint8_t v) {
	return (c->cc & M6809_C) ? M6809_NAME(Com8)(c, v) : M6809_NAME(Neg8)(c, v);
}

static inline uint8_t M6809_NAME(Xdec8)(struct M6809* c, uint8_t v) {
	M6809_NAME(Flags)(c, M6809_C, v != 0);
	return M6809_NAME(Dec8)(c, v);
}

static inline uint8_t M6809_NAME(Xclr8)(struct M6809* c) {
	M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_Z);
	return 0;
}

// Whether branch condition n (the opcode's bits 3-0) holds. The even ones: always, higher (C and Z
// clear), carry clear, not equal, overflow clear, plus, greater or equal (N equals V), greater (that and Z
// clear); each odd one is the one before it turned round.
static inline bool M6809_NAME(Holds)(unsigned cc, unsigned n) {
	bool holds;
	switch (n >> 1) {
	case 0:
		holds = true;
		break;
	case 1:
		holds = !(cc & (M6809_C | M6809_Z));
		break;
	case 2:
		holds = !(cc & M6809_C);
		break;
	case 3:
		holds = !(cc & M6809_Z);
		break;
	case 4:
		holds = !(cc & M6809_V);
		break;
	case 5:
		holds = !(cc & M6809_N);
		break;
	case 6:
		holds = !((cc >> 3 ^ cc >> 1) & 1);
		break;
	default:
		holds = !((cc >> 3 ^ cc >> 1) & 1) && !(cc & M6809_Z);
		break;
	}
	return holds != (n & 1);
}

// A short branch: its offset added to the program counter (past the offset) if taken; 3 cycles either way
static inline int M6809_NAME(Branch)(M6809_BUS* m, struct M6809* c, bool taken) {
	uint8_t const offset = M6809_NAME(Fetch)(m, c);
	if (taken) {
		c->pc = (uint16_t) (c->pc + M6809_NAME(Signed)(offset));
	}
	return 3;
}

// A long conditional branch (page 2): 5 cycles, 6 if taken
static inline int M6809_NAME(LongBranch)(M6809_BUS* m, struct M6809* c, bool taken) {
	uint16_t const offset = M6809_NAME(Fetch16)(m, c);
	if (taken) {
		c->pc = (uint16_t) (c->pc + offset);
		return 6;
	}
	return 5;
}

// BSR, LBSR and JSR: the return address pushed on S, then the jump
static inline void M6809_NAME(Call)(M6809_BUS* m, struct M6809* c, uint16_t target) {
	M6809_NAME(Push16)(m, &c->s, c->pc);
	c->pc = target;
}

// A register by its EXG and TFR code (Appendix A's table: D, X, Y, U, S, PC, then A, B, CC and DP from
// 8). What Motorola calls undefined, as the chip does it (see the notes): an 8-bit register into a 16-bit
// one gives FF in the high byte, or with doubled CC or DP in both bytes; the codes 6, 7 and C-F read FFFF.
static inline uint16_t M6809_NAME(Register)(const struct M6809* c, unsigned code, bool doubled) {
	switch (code & 15) {
	case 0:
		return M6809_NAME(D)(c);
	case 1:
		return c->x;
	case 2:
		return c->y;
	case 3:
		return c->u;
	case 4:
		return c->s;
	case 5:
		return c->pc;
	case 8:
		return (uint16_t) (0xFF00 | c->a);
	case 9:
		return (uint16_t) (0xFF00 | c->b);
	case 10:
		return (uint16_t) ((doubled ? c->cc << 8 : 0xFF00) | c->cc);
	case 11:
		return (uint16_t) ((doubled ? c->dp << 8 : 0xFF00) | c->dp);
	default:
		return 0xFFFF;
	}
}

// A register written by its code; an 8-bit one takes the low byte, the undefined codes nothing. S
// written arms NMI.
static inline void M6809_NAME(SetRegister)(struct M6809* c, unsigned code, uint16_t v) {
	switch (code & 15) {
	case 0:
		M6809_NAME(SetD)(c, v);
		break;
	case 1:
		c->x = v;
		break;
	case 2:
		c->y = v;
		break;
	case 3:
		c->u = v;
		break;
	case 4:
		c->s = v;
		c->nmiArmed = true;
		break;
	case 5:
		c->pc = v;
		break;
	case 8:
		c->a = (uint8_t) v;
		break;
	case 9:
		c->b = (uint8_t) v;
		break;
	case 10:
		c->cc = (uint8_t) v;
		break;
	case 11:
		c->dp = (uint8_t) v;
		break;
	default:
		break;
	}
}

// The addressing forms, as macros of case labels so each opcode's form is known where it's compiled. An
// 8-bit register instruction: immediate, direct, indexed and extended at base, base + 10, base + 20 and
// base + 30, in 2, 4, 4 (plus the postbyte's) and 5 cycles; v is the operand.
#define M6809_FORMS8(base, statement) \
	case (base): { \
		uint8_t const v = M6809_NAME(Fetch)(m, c); \
		statement; \
		return 2; \
	} \
	case (base) + 0x10: { \
		uint8_t const v = M6809_NAME(ReadAt)(m, M6809_NAME(Direct)(m, c), 4); \
		statement; \
		return 4; \
	} \
	case (base) + 0x20: { \
		int cycles = 4; \
		uint16_t const a = M6809_NAME(Indexed)(m, c, &cycles); \
		uint8_t const v = M6809_NAME(ReadAt)(m, a, cycles); \
		statement; \
		return cycles; \
	} \
	case (base) + 0x30: { \
		uint8_t const v = M6809_NAME(ReadAt)(m, M6809_NAME(Fetch16)(m, c), 5); \
		statement; \
		return 5; \
	}

// A 16-bit register instruction the same way, in n cycles immediate, n + 2 direct and indexed (plus the
// postbyte's) and n + 3 extended; the operand's bytes come last, but for dead cycles after them (1 to add,
// subtract or compare, 0 to load)
#define M6809_FORMS16(base, n, dead, statement) \
	case (base): { \
		uint16_t const v = M6809_NAME(Fetch16)(m, c); \
		statement; \
		return (n); \
	} \
	case (base) + 0x10: { \
		uint16_t const v = M6809_NAME(Read16At)(m, M6809_NAME(Direct)(m, c), (n) + 1 - (dead)); \
		statement; \
		return (n) + 2; \
	} \
	case (base) + 0x20: { \
		int cycles = (n) + 2; \
		uint16_t const a = M6809_NAME(Indexed)(m, c, &cycles); \
		uint16_t const v = M6809_NAME(Read16At)(m, a, cycles - 1 - (dead)); \
		statement; \
		return cycles; \
	} \
	case (base) + 0x30: { \
		uint16_t const v = M6809_NAME(Read16At)(m, M6809_NAME(Fetch16)(m, c), (n) + 2 - (dead)); \
		statement; \
		return (n) + 3; \
	}

// A store or JSR: direct, indexed and extended at base + 10, + 20 and + 30, in n, n (plus the postbyte's)
// and n + 1 cycles; a is the address, and cycles how many (a store's last is its last byte's)
#define M6809_ADDRESSES(base, n, statement) \
	case (base) + 0x10: { \
		int const cycles = (n); \
		uint16_t const a = M6809_NAME(Direct)(m, c); \
		statement; \
		return cycles; \
	} \
	case (base) + 0x20: { \
		int cycles = (n); \
		uint16_t const a = M6809_NAME(Indexed)(m, c, &cycles); \
		statement; \
		return cycles; \
	} \
	case (base) + 0x30: { \
		int const cycles = (n) + 1; \
		uint16_t const a = M6809_NAME(Fetch16)(m, c); \
		statement; \
		return cycles; \
	}

// A read-modify-write instruction: memory at a direct (low), indexed (60 + low) and extended (70 + low)
// address in 6, 6 (plus the postbyte's) and 7 cycles, read two before the last and written in the last; A
// (40 + low) and B (50 + low) in 2
#define M6809_MODIFY(low, operation) \
	case (low): { \
		uint16_t const a = M6809_NAME(Direct)(m, c); \
		uint8_t const v = operation(c, M6809_NAME(ReadAt)(m, a, 4)); \
		M6809_NAME(WriteAt)(m, a, v, 6); \
		return 6; \
	} \
	case 0x40 + (low): \
		c->a = operation(c, c->a); \
		return 2; \
	case 0x50 + (low): \
		c->b = operation(c, c->b); \
		return 2; \
	case 0x60 + (low): { \
		int cycles = 6; \
		uint16_t const a = M6809_NAME(Indexed)(m, c, &cycles); \
		uint8_t const v = operation(c, M6809_NAME(ReadAt)(m, a, cycles - 2)); \
		M6809_NAME(WriteAt)(m, a, v, cycles); \
		return cycles; \
	} \
	case 0x70 + (low): { \
		uint16_t const a = M6809_NAME(Fetch16)(m, c); \
		uint8_t const v = operation(c, M6809_NAME(ReadAt)(m, a, 5)); \
		M6809_NAME(WriteAt)(m, a, v, 7); \
		return 7; \
	}

// The undocumented store immediates (see the notes): 8-bit, the byte skipped (2 cycles); 16-bit, the
// first byte read and the register's low byte written over the second (3)
static inline int M6809_NAME(StoreImmediate8)(M6809_BUS* m, struct M6809* c, uint8_t v) {
	(void) M6809_NAME(Fetch)(m, c);
	M6809_NAME(Logic8)(c, v);
	return 2;
}

static inline int M6809_NAME(StoreImmediate16)(M6809_BUS* m, struct M6809* c, uint16_t v) {
	(void) M6809_NAME(Fetch)(m, c);
	M6809_WRITE(m, c->pc, (uint8_t) v);
	c->pc = (uint16_t) (c->pc + 1);
	M6809_NAME(Logic16)(c, v);
	return 3;
}

// Page 2, after a 10 prefix: op is the second byte, and the cycles count the prefix's. A byte page 2 has
// no instruction for gives -1 - op, for Step to run it as page 1's a cycle later; a second prefix keeps
// page 2, its next byte coming in the next Step.
static int M6809_NAME(Page2)(M6809_BUS* m, struct M6809* c, unsigned op) {
	switch (op) {
	case 0x10: case 0x11:
		c->state = M6809_PAGE2;
		return 2;
	case 0x20: return M6809_NAME(LongBranch)(m, c, true); // undocumented, as LBRA
	case 0x21: return M6809_NAME(LongBranch)(m, c, false); // LBRN
	case 0x22: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x2)); // LBHI
	case 0x23: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x3)); // LBLS
	case 0x24: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x4)); // LBCC
	case 0x25: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x5)); // LBCS
	case 0x26: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x6)); // LBNE
	case 0x27: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x7)); // LBEQ
	case 0x28: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x8)); // LBVC
	case 0x29: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0x9)); // LBVS
	case 0x2A: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xA)); // LBPL
	case 0x2B: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xB)); // LBMI
	case 0x2C: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xC)); // LBGE
	case 0x2D: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xD)); // LBLT
	case 0x2E: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xE)); // LBGT
	case 0x2F: return M6809_NAME(LongBranch)(m, c, M6809_NAME(Holds)(c->cc, 0xF)); // LBLE
	case 0x3E: // undocumented: SWI2 without setting E
		M6809_NAME(Push)(m, c, &c->s, 0xFF);
		M6809_NAME(Vector)(m, c, 0xFFF4, 0);
		return 20;
	case 0x3F: // SWI2: the masks left
		M6809_NAME(StackEntire)(m, c);
		M6809_NAME(Vector)(m, c, 0xFFF4, 0);
		return 20;
	M6809_FORMS16(0x83, 5, 1, M6809_NAME(Sub16)(c, M6809_NAME(D)(c), v)) // CMPD
	M6809_FORMS16(0x8C, 5, 1, M6809_NAME(Sub16)(c, c->y, v)) // CMPY
	M6809_FORMS16(0x8E, 4, 0, c->y = M6809_NAME(Logic16)(c, v)) // LDY
	case 0x8F: return 1 + M6809_NAME(StoreImmediate16)(m, c, c->y); // undocumented
	M6809_ADDRESSES(0x8F, 6, M6809_NAME(Write16At)(m, a, M6809_NAME(Logic16)(c, c->y), cycles - 1)) // STY
	M6809_FORMS16(0xC3, 5, 1, M6809_NAME(Add16)(c, M6809_NAME(D)(c), v)) // undocumented: ADDD's flags only
	M6809_FORMS16(0xCE, 4, 0, c->s = M6809_NAME(Logic16)(c, v); c->nmiArmed = true) // LDS
	case 0xCF: return 1 + M6809_NAME(StoreImmediate16)(m, c, c->s); // undocumented
	M6809_ADDRESSES(0xCF, 6, M6809_NAME(Write16At)(m, a, M6809_NAME(Logic16)(c, c->s), cycles - 1)) // STS
	default:
		return -1 - (int) op;
	}
}

// Page 3, after an 11 prefix, the same way
static int M6809_NAME(Page3)(M6809_BUS* m, struct M6809* c, unsigned op) {
	switch (op) {
	case 0x10: case 0x11:
		c->state = M6809_PAGE3;
		return 2;
	case 0x3E: // undocumented: through FIRQ's vector, the entire state stacked without setting E
		M6809_NAME(Push)(m, c, &c->s, 0xFF);
		M6809_NAME(Vector)(m, c, 0xFFF6, 0);
		return 20;
	case 0x3F: // SWI3: the masks left
		M6809_NAME(StackEntire)(m, c);
		M6809_NAME(Vector)(m, c, 0xFFF2, 0);
		return 20;
	M6809_FORMS16(0x83, 5, 1, M6809_NAME(Sub16)(c, c->u, v)) // CMPU
	M6809_FORMS16(0x8C, 5, 1, M6809_NAME(Sub16)(c, c->s, v)) // CMPS
	M6809_FORMS16(0xC3, 5, 1, M6809_NAME(Add16)(c, c->u, v)) // undocumented: U added, the flags only
	default:
		return -1 - (int) op;
	}
}

// Page 1: the instruction whose opcode, op, has just been fetched; gives its cycles, or from a page 2 or 3
// prefix -1 - the opcode to run as page 1's
static inline int M6809_NAME(Execute)(M6809_BUS* m, struct M6809* c, unsigned op) {
	switch (op) {
	M6809_MODIFY(0x00, M6809_NAME(Neg8)) // NEG
	M6809_MODIFY(0x01, M6809_NAME(Neg8)) // undocumented
	M6809_MODIFY(0x02, M6809_NAME(Xnc8)) // undocumented
	M6809_MODIFY(0x03, M6809_NAME(Com8)) // COM
	M6809_MODIFY(0x04, M6809_NAME(Lsr8)) // LSR
	M6809_MODIFY(0x05, M6809_NAME(Lsr8)) // undocumented
	M6809_MODIFY(0x06, M6809_NAME(Ror8)) // ROR
	M6809_MODIFY(0x07, M6809_NAME(Asr8)) // ASR
	M6809_MODIFY(0x08, M6809_NAME(Asl8)) // ASL, LSL
	M6809_MODIFY(0x09, M6809_NAME(Rol8)) // ROL
	M6809_MODIFY(0x0A, M6809_NAME(Dec8)) // DEC
	M6809_MODIFY(0x0B, M6809_NAME(Xdec8)) // undocumented
	M6809_MODIFY(0x0C, M6809_NAME(Inc8)) // INC
	M6809_MODIFY(0x0F, M6809_NAME(Clr8)) // CLR: memory read, then 0 written
	case 0x0D: // TST: memory read, not written
		M6809_NAME(Logic8)(c, M6809_NAME(ReadAt)(m, M6809_NAME(Direct)(m, c), 4));
		return 6;
	case 0x4D:
		M6809_NAME(Logic8)(c, c->a);
		return 2;
	case 0x5D:
		M6809_NAME(Logic8)(c, c->b);
		return 2;
	case 0x6D: {
		int cycles = 6;
		uint16_t const a = M6809_NAME(Indexed)(m, c, &cycles);
		M6809_NAME(Logic8)(c, M6809_NAME(ReadAt)(m, a, cycles - 2));
		return cycles;
	}
	case 0x7D:
		M6809_NAME(Logic8)(c, M6809_NAME(ReadAt)(m, M6809_NAME(Fetch16)(m, c), 5));
		return 7;
	case 0x0E: // JMP
		c->pc = M6809_NAME(Direct)(m, c);
		return 3;
	case 0x6E: {
		int cycles = 3;
		c->pc = M6809_NAME(Indexed)(m, c, &cycles);
		return cycles;
	}
	case 0x7E:
		c->pc = M6809_NAME(Fetch16)(m, c);
		return 4;
	case 0x4E: // undocumented
		c->a = M6809_NAME(Xclr8)(c);
		return 2;
	case 0x5E:
		c->b = M6809_NAME(Xclr8)(c);
		return 2;
	case 0x10:
		return M6809_NAME(Page2)(m, c, M6809_NAME(Fetch)(m, c));
	case 0x11:
		return M6809_NAME(Page3)(m, c, M6809_NAME(Fetch)(m, c));
	case 0x12: // NOP
	case 0x1B: // undocumented
		return 2;
	case 0x13: // SYNC
		c->state = M6809_SYNC;
		return 3;
	case 0x14: case 0x15: case 0xCD: // undocumented: the free-running mode
		c->state = M6809_FREE;
		return 1;
	case 0x16: { // LBRA
		uint16_t const offset = M6809_NAME(Fetch16)(m, c);
		c->pc = (uint16_t) (c->pc + offset);
		return 5;
	}
	case 0x17: { // LBSR
		uint16_t const offset = M6809_NAME(Fetch16)(m, c);
		M6809_NAME(Call)(m, c, (uint16_t) (c->pc + offset));
		return 9;
	}
	case 0x18: { // undocumented: CC AND the next byte (not taken), shifted left, Z into V
		uint8_t const v = M6809_NAME(Read)(m, c->pc);
		c->cc = (uint8_t) ((c->cc & v) << 1 | (c->cc & M6809_Z) >> 1);
		return 2;
	}
	case 0x19: { // DAA: 6 added to each digit over 9, the low one with H set too, the high one with C set or
		// when the low one's 6 carries into a 9 (see the notes); C kept, or set by the carry
		unsigned const low = c->a & 0x0F, high = c->a >> 4;
		unsigned correction = 0;
		if ((c->cc & M6809_H) || low > 9) {
			correction |= 0x06;
		}
		if ((c->cc & M6809_C) || high > 9 || (high > 8 && low > 9)) {
			correction |= 0x60;
		}
		unsigned const r = c->a + correction;
		M6809_NAME(Flags)(c, M6809_N | M6809_Z | M6809_V, M6809_NAME(Nz8)(r) | ((r >> 8) & M6809_C));
		c->a = (uint8_t) r;
		return 2;
	}
	case 0x1A: // ORCC
		c->cc = (uint8_t) (c->cc | M6809_NAME(Fetch)(m, c));
		return 3;
	case 0x1C: // ANDCC
		c->cc = (uint8_t) (c->cc & M6809_NAME(Fetch)(m, c));
		return 3;
	case 0x38: // undocumented: ANDCC a cycle longer
		c->cc = (uint8_t) (c->cc & M6809_NAME(Fetch)(m, c));
		return 4;
	case 0x1D: // SEX: V left (Appendix A; see the notes)
		c->a = (c->b & 0x80) ? 0xFF : 0x00;
		M6809_NAME(Flags)(c, M6809_N | M6809_Z, M6809_NAME(Nz8)(c->b));
		return 2;
	case 0x1E: { // EXG: the register named first is read the way its size says for both (see the notes)
		uint8_t const post = M6809_NAME(Fetch)(m, c);
		bool const doubled = (post & 0x80) != 0;
		uint16_t const first = M6809_NAME(Register)(c, post >> 4, doubled);
		uint16_t const second = M6809_NAME(Register)(c, post, doubled);
		M6809_NAME(SetRegister)(c, post, first);
		M6809_NAME(SetRegister)(c, post >> 4, second);
		return 8;
	}
	case 0x1F: { // TFR
		uint8_t const post = M6809_NAME(Fetch)(m, c);
		M6809_NAME(SetRegister)(c, post, M6809_NAME(Register)(c, post >> 4, true));
		return 6;
	}
	case 0x20: return M6809_NAME(Branch)(m, c, true); // BRA
	case 0x21: return M6809_NAME(Branch)(m, c, false); // BRN
	case 0x22: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x2)); // BHI
	case 0x23: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x3)); // BLS
	case 0x24: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x4)); // BCC, BHS
	case 0x25: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x5)); // BCS, BLO
	case 0x26: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x6)); // BNE
	case 0x27: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x7)); // BEQ
	case 0x28: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x8)); // BVC
	case 0x29: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0x9)); // BVS
	case 0x2A: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xA)); // BPL
	case 0x2B: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xB)); // BMI
	case 0x2C: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xC)); // BGE
	case 0x2D: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xD)); // BLT
	case 0x2E: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xE)); // BGT
	case 0x2F: return M6809_NAME(Branch)(m, c, M6809_NAME(Holds)(c->cc, 0xF)); // BLE
	case 0x30: { // LEAX and LEAY set Z; LEAS and LEAU set nothing (LEAS arms NMI). The address is formed,
		// an auto-increment made, then the register loaded, so LEAX ,X+ leaves X as it was.
		int cycles = 4;
		c->x = M6809_NAME(Indexed)(m, c, &cycles);
		M6809_NAME(Flags)(c, M6809_Z, c->x ? 0 : M6809_Z);
		return cycles;
	}
	case 0x31: {
		int cycles = 4;
		c->y = M6809_NAME(Indexed)(m, c, &cycles);
		M6809_NAME(Flags)(c, M6809_Z, c->y ? 0 : M6809_Z);
		return cycles;
	}
	case 0x32: {
		int cycles = 4;
		c->s = M6809_NAME(Indexed)(m, c, &cycles);
		c->nmiArmed = true;
		return cycles;
	}
	case 0x33: {
		int cycles = 4;
		c->u = M6809_NAME(Indexed)(m, c, &cycles);
		return cycles;
	}
	case 0x34: // PSHS
		return 5 + M6809_NAME(Push)(m, c, &c->s, M6809_NAME(Fetch)(m, c));
	case 0x35: // PULS
		return 5 + M6809_NAME(Pull)(m, c, &c->s, M6809_NAME(Fetch)(m, c));
	case 0x36: // PSHU
		return 5 + M6809_NAME(Push)(m, c, &c->u, M6809_NAME(Fetch)(m, c));
	case 0x37: // PULU
		return 5 + M6809_NAME(Pull)(m, c, &c->u, M6809_NAME(Fetch)(m, c));
	case 0x39: // RTS
		c->pc = M6809_NAME(Pull16)(m, &c->s);
		return 5;
	case 0x3A: // ABX: B unsigned
		c->x = (uint16_t) (c->x + c->b);
		return 3;
	case 0x3B: // RTI: CC, then the rest of the entire state if its E is set, else PC
		c->cc = M6809_NAME(Pull8)(m, &c->s);
		if (c->cc & M6809_E) {
			M6809_NAME(Pull)(m, c, &c->s, 0xFE);
			return 15;
		}
		c->pc = M6809_NAME(Pull16)(m, &c->s);
		return 6;
	case 0x3C: // CWAI: CC ANDed, E set, the entire state stacked, then the wait
		c->cc = (uint8_t) ((c->cc & M6809_NAME(Fetch)(m, c)) | M6809_E);
		M6809_NAME(Push)(m, c, &c->s, 0xFF);
		c->state = M6809_CWAI;
		return 16;
	case 0x3D: { // MUL: A times B, unsigned, into D; Z from all 16 bits, C from bit 7
		unsigned const d = (unsigned) c->a * c->b;
		M6809_NAME(SetD)(c, d);
		M6809_NAME(Flags)(c, M6809_Z | M6809_C, (d ? 0 : M6809_Z) | ((d >> 7) & M6809_C));
		return 11;
	}
	case 0x3E: // undocumented: through the reset vector, the entire state stacked without setting E
		M6809_NAME(Push)(m, c, &c->s, 0xFF);
		M6809_NAME(Vector)(m, c, 0xFFFE, 0);
		return 19;
	case 0x3F: // SWI: I and F set
		M6809_NAME(StackEntire)(m, c);
		M6809_NAME(Vector)(m, c, 0xFFFA, M6809_I | M6809_F);
		return 19;
	M6809_FORMS8(0x80, c->a = M6809_NAME(Sub8)(c, c->a, v, 0)) // SUBA
	M6809_FORMS8(0x81, M6809_NAME(Sub8)(c, c->a, v, 0)) // CMPA
	M6809_FORMS8(0x82, c->a = M6809_NAME(Sub8)(c, c->a, v, c->cc & M6809_C)) // SBCA
	M6809_FORMS16(0x83, 4, 1, M6809_NAME(SetD)(c, M6809_NAME(Sub16)(c, M6809_NAME(D)(c), v))) // SUBD
	M6809_FORMS8(0x84, c->a = M6809_NAME(Logic8)(c, c->a & v)) // ANDA
	M6809_FORMS8(0x85, M6809_NAME(Logic8)(c, c->a & v)) // BITA
	M6809_FORMS8(0x86, c->a = M6809_NAME(Logic8)(c, v)) // LDA
	case 0x87: return M6809_NAME(StoreImmediate8)(m, c, c->a); // undocumented
	M6809_ADDRESSES(0x87, 4, M6809_NAME(WriteAt)(m, a, M6809_NAME(Logic8)(c, c->a), cycles)) // STA
	M6809_FORMS8(0x88, c->a = M6809_NAME(Logic8)(c, c->a ^ v)) // EORA
	M6809_FORMS8(0x89, c->a = M6809_NAME(Add8)(c, c->a, v, c->cc & M6809_C)) // ADCA
	M6809_FORMS8(0x8A, c->a = M6809_NAME(Logic8)(c, c->a | v)) // ORA
	M6809_FORMS8(0x8B, c->a = M6809_NAME(Add8)(c, c->a, v, 0)) // ADDA
	M6809_FORMS16(0x8C, 4, 1, M6809_NAME(Sub16)(c, c->x, v)) // CMPX
	case 0x8D: { // BSR
		uint8_t const offset = M6809_NAME(Fetch)(m, c);
		M6809_NAME(Call)(m, c, (uint16_t) (c->pc + M6809_NAME(Signed)(offset)));
		return 7;
	}
	M6809_ADDRESSES(0x8D, 7, M6809_NAME(Call)(m, c, a)) // JSR
	M6809_FORMS16(0x8E, 3, 0, c->x = M6809_NAME(Logic16)(c, v)) // LDX
	case 0x8F: return M6809_NAME(StoreImmediate16)(m, c, c->x); // undocumented
	M6809_ADDRESSES(0x8F, 5, M6809_NAME(Write16At)(m, a, M6809_NAME(Logic16)(c, c->x), cycles - 1)) // STX
	M6809_FORMS8(0xC0, c->b = M6809_NAME(Sub8)(c, c->b, v, 0)) // SUBB
	M6809_FORMS8(0xC1, M6809_NAME(Sub8)(c, c->b, v, 0)) // CMPB
	M6809_FORMS8(0xC2, c->b = M6809_NAME(Sub8)(c, c->b, v, c->cc & M6809_C)) // SBCB
	M6809_FORMS16(0xC3, 4, 1, M6809_NAME(SetD)(c, M6809_NAME(Add16)(c, M6809_NAME(D)(c), v))) // ADDD
	M6809_FORMS8(0xC4, c->b = M6809_NAME(Logic8)(c, c->b & v)) // ANDB
	M6809_FORMS8(0xC5, M6809_NAME(Logic8)(c, c->b & v)) // BITB
	M6809_FORMS8(0xC6, c->b = M6809_NAME(Logic8)(c, v)) // LDB
	case 0xC7: return M6809_NAME(StoreImmediate8)(m, c, c->b); // undocumented
	M6809_ADDRESSES(0xC7, 4, M6809_NAME(WriteAt)(m, a, M6809_NAME(Logic8)(c, c->b), cycles)) // STB
	M6809_FORMS8(0xC8, c->b = M6809_NAME(Logic8)(c, c->b ^ v)) // EORB
	M6809_FORMS8(0xC9, c->b = M6809_NAME(Add8)(c, c->b, v, c->cc & M6809_C)) // ADCB
	M6809_FORMS8(0xCA, c->b = M6809_NAME(Logic8)(c, c->b | v)) // ORB
	M6809_FORMS8(0xCB, c->b = M6809_NAME(Add8)(c, c->b, v, 0)) // ADDB
	M6809_FORMS16(0xCC, 3, 0, M6809_NAME(SetD)(c, M6809_NAME(Logic16)(c, v))) // LDD
	M6809_ADDRESSES(0xCD, 5, M6809_NAME(Write16At)(m, a, M6809_NAME(Logic16)(c, M6809_NAME(D)(c)), cycles - 1)) // STD
	M6809_FORMS16(0xCE, 3, 0, c->u = M6809_NAME(Logic16)(c, v)) // LDU
	case 0xCF: return M6809_NAME(StoreImmediate16)(m, c, c->u); // undocumented
	M6809_ADDRESSES(0xCF, 5, M6809_NAME(Write16At)(m, a, M6809_NAME(Logic16)(c, c->u), cycles - 1)) // STU
	default:
		break;
	}
	return 2; // not reached: every byte has its case
}

// What Step does when it isn't simply to run the next instruction: take an interrupt, wait in SYNC or
// CWAI or the free-running mode, or go on with a page 2 or 3 instruction after a second prefix. Gives the
// cycles, or -1 - an opcode fetched for Step to run as page 1's.
static __attribute__((noinline, cold)) int M6809_NAME(Special)(M6809_BUS* m, struct M6809* c) {
	bool const nmi = c->nmi && c->nmiArmed;
	switch (c->state) {
	case M6809_PAGE2: case M6809_PAGE3: {
		bool const page2 = c->state == M6809_PAGE2;
		c->state = M6809_RUN;
		unsigned const op = M6809_NAME(Fetch)(m, c);
		int const r = page2 ? M6809_NAME(Page2)(m, c, op) : M6809_NAME(Page3)(m, c, op);
		return r >= 0 ? r - 1 : r; // the prefix's cycle went with the Step before
	}
	case M6809_FREE:
		return 1;
	case M6809_SYNC: {
		// Any interrupt line ends the sync, masked or not (but NMI only when armed)
		bool const firq = M6809_FIRQ(m) != 0, irq = M6809_IRQ(m) != 0;
		if (!nmi && !firq && !irq) {
			return 1;
		}
		c->state = M6809_RUN;
		if (nmi || (firq && !(c->cc & M6809_F)) || (irq && !(c->cc & M6809_I))) {
			break;
		}
		return 1;
	}
	case M6809_CWAI:
		// The entire state is stacked already, E set: the masks and the vector
		if (nmi) {
			c->nmi = false;
			c->state = M6809_RUN;
			M6809_NAME(Vector)(m, c, 0xFFFC, M6809_I | M6809_F);
			return 4;
		}
		if (!(c->cc & M6809_F) && M6809_FIRQ(m)) {
			c->state = M6809_RUN;
			M6809_NAME(Vector)(m, c, 0xFFF6, M6809_I | M6809_F);
			return 4;
		}
		if (!(c->cc & M6809_I) && M6809_IRQ(m)) {
			c->state = M6809_RUN;
			M6809_NAME(Vector)(m, c, 0xFFF8, M6809_I);
			return 4;
		}
		return 1;
	default:
		break;
	}
	// Between instructions: NMI before FIRQ before IRQ
	if (nmi) {
		c->nmi = false;
		M6809_NAME(StackEntire)(m, c);
		M6809_NAME(Vector)(m, c, 0xFFFC, M6809_I | M6809_F);
		return 19;
	}
	if (!(c->cc & M6809_F) && M6809_FIRQ(m)) {
		c->cc = (uint8_t) (c->cc & ~M6809_E);
		M6809_NAME(Push)(m, c, &c->s, 0x81);
		M6809_NAME(Vector)(m, c, 0xFFF6, M6809_I | M6809_F);
		return 10;
	}
	if (!(c->cc & M6809_I) && M6809_IRQ(m)) {
		M6809_NAME(StackEntire)(m, c);
		M6809_NAME(Vector)(m, c, 0xFFF8, M6809_I);
		return 19;
	}
	return -1 - (int) M6809_NAME(Fetch)(m, c);
}

// NMI's falling edge: latched, and taken before the next instruction once NMI is armed
static __attribute__((unused)) void M6809_NAME(Nmi)(struct M6809* c) {
	c->nmi = true;
}

static __attribute__((cold, unused)) void M6809_NAME(Reset)(M6809_BUS* m, struct M6809* c) {
	// The restart (Appendix A and Figure 3-1): DP cleared, I and F set, NMI disarmed and its latch
	// cleared, SYNC and CWAI ended, PC from FFFE. The other registers, and E, are kept: Motorola doesn't
	// name them, and a machine starts from a zeroed struct.
	c->dp = 0;
	c->cc = (uint8_t) (c->cc | M6809_I | M6809_F);
	c->nmiArmed = false;
	c->nmi = false;
	c->state = M6809_RUN;
	c->pc = M6809_NAME(Read16)(m, 0xFFFE);
}

// After a save state is put back into c: what a crafted state could leave wrong is put right, and a
// state the chip saved stays as it was. The bools are read as bytes and made 0 or 1, since a crafted
// state's 2 to 255 isn't a bool.
static __attribute__((cold, unused)) void M6809_NAME(Loaded)(struct M6809* c) {
	unsigned char b;
	_Static_assert(sizeof(bool) == 1, "a bool is a byte");
	memcpy(&b, &c->nmiArmed, 1);
	c->nmiArmed = b != 0;
	memcpy(&b, &c->nmi, 1);
	c->nmi = b != 0;
	if (c->state >= M6809_STATES) {
		c->state = M6809_RUN;
	}
}

static inline int M6809_NAME(Step)(M6809_BUS* m, struct M6809* c) {
	unsigned op;
	if (__builtin_expect(c->state != M6809_RUN || (c->nmi && c->nmiArmed)
			|| (!(c->cc & M6809_F) && M6809_FIRQ(m)) || (!(c->cc & M6809_I) && M6809_IRQ(m)), 0)) {
		int const r = M6809_NAME(Special)(m, c);
		if (r >= 0) {
			return r;
		}
		op = (unsigned) (-1 - r);
	} else {
		op = M6809_NAME(Fetch)(m, c);
	}
	// A page 2 or 3 byte that isn't one of their instructions runs as page 1's, the prefix a cycle more
	int prefix = 0;
	for (;;) {
		int const r = M6809_NAME(Execute)(m, c, op);
		if (r >= 0) {
			return r + prefix;
		}
		op = (unsigned) (-1 - r);
		prefix = 1;
	}
}

// Notes on where Motorola leaves a choice, where its documents disagree, and where MAME's m6809 (0.289)
// differs from them:
// 1. DAA adds 6 to the low digit when H is set (or the digit is over 9). The manual's DAA page (A-36) says
//    C there, which can't be meant: the data sheet says H is there for DAA, and C is the high digit's.
//    MAME uses H.
// 2. DAA clears V, which the manual calls undefined, as MAME does.
// 3. SEX leaves V, as the manual's SEX page (A-62) says; the data sheet's programming aid has it cleared.
//    MAME leaves it.
// 4. H, undefined after SUB, SBC, CMP, NEG and the shifts (the data sheet's note 8), is left as it was,
//    as in MAME.
// 5. NMI is armed by a load of S: LDS, LEAS, TFR and EXG into S (the manual's NMI page, A-75: "LDS; TFR
//    r,s; EXG r,s; etc."), and PULU with S. Pushes, pulls and stacking on S change it without loading it
//    and don't arm it. MAME arms it on LDS, LEAS and TFR only, not on EXG or PULU.
// 6. An NMI edge before NMI is armed is latched and taken once it is (A-75: "any non-maskable interrupt
//    that occurs will be latched"); MAME drops it. A reset clears the latch (Figure 3-1).
// 7. SYNC with the interrupt masked takes 4 cycles at the least (Table C-1; see the timing above); MAME
//    takes 3. With the interrupt taken, 3 and the interrupt's, as in MAME.
// 8. SYNC ends on IRQ or FIRQ asserted whatever the masks (A-70); an NMI edge ends it only once NMI is
//    armed, as one before isn't recognized. MAME the same.
// 9. CWAI's 20 cycles are 16 to the wait and 4 for the vector (Figure 17's sequence); MAME splits them
//    the same way.
// 10. The waits give 1 cycle a Step, one bus cycle, so an interrupt ends them within one.
// 11. IRQ and FIRQ are levels looked at as Step begins and not latched: one dropped before Step looks is
//    lost, as the data sheet warns. The cycle of synchronization the data sheet puts before an interrupt is
//    recognized, and the three cycles IRQ or FIRQ must be held after SYNC to be sure of being taken (Figure
//    16, note 2), aren't modelled: a line asserted when Step looks counts.
// 12. EXG and TFR between an 8-bit and a 16-bit register, which the manual says aren't allowed, do what
//    MAME does: an 8-bit register read into a 16-bit one gives FF in the high byte, except that TFR, and
//    EXG naming an 8-bit register first, read CC and DP into both bytes; a 16-bit one into an 8-bit one
//    gives its low byte. The undefined codes (6, 7, C-F) read FFFF and take nothing.
// 13. The opcodes Motorola calls unused do what MAME has them do: 01, 41, 51, 61, 71 as NEG; 05, 45, 55,
//    65, 75 as LSR; 02, 42, 52, 62, 72 NEG, or COM with C set; 0B, 4B, 5B, 6B, 7B DEC with C set if the
//    byte wasn't 0; 4E and 5E CLR leaving C; 1B NOP; 38 ANDCC in 4 cycles; 18 CC AND the next byte (which
//    isn't taken) shifted left, Z into V, 2 cycles; 3E the entire state stacked without E and the jump
//    through the reset vector, 19 cycles; 87 and C7 skip the byte after and set N and Z from A or B, V 0,
//    in 2 cycles (MAME notes the real flags are more involved); 8F and CF (on page 2, Y and S) read the
//    byte after and write the register's low byte over the next, 3 cycles; 14, 15 and CD the free-running
//    mode, which only a reset ends (MAME counts the address bus up meanwhile; here the bus isn't touched).
// 14. On pages 2 and 3: 10 20 is a long branch always taken (6 cycles); 10 3E SWI2 without setting E; 11
//    3E the same through FIRQ's vector; C3, D3, E3 and F3 add the operand to D (page 2) or U (page 3) for
//    the flags only, a cycle more than ADDD. A second prefix keeps the first's page, a cycle a byte, its
//    instruction's next byte coming with the next Step. Any other byte runs as page 1's instruction, a
//    cycle more: that is what MAME's disassembler says the chip does ("fall through to the first page");
//    MAME's CPU fetches another byte instead.
// 15. Indexed postbytes Motorola doesn't list, as MAME: bits 3-0 of 7, A or E give address 0000, a cycle
//    less than ,R (with bit 4, the address at 0000, two more than ,R); [,R+] and [,-R] go indirect after
//    the step, 5 cycles more; 1RR01111 is the extended address itself, 2 more; 1RR11111 is [n] for any RR.
// 16. CLR on memory reads it first, like the other read-modify-write instructions (Figure 17 lists them
//    together), which a register with a read side effect sees. MAME the same.
// 17. A reset keeps the registers but DP, I and F (the restart's CC X1X1XXXX), as MAME does; its own
//    cycles, the vector fetch's among them, aren't counted, where MAME counts the vector fetch's 4.

#undef M6809_FORMS8
#undef M6809_FORMS16
#undef M6809_ADDRESSES
#undef M6809_MODIFY
