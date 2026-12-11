/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "upd1771.h"
#include <string.h>

// MD0's bits used here: ADIMS's 64 steps (else 32), the tone interrupt's enable, NSF1 (the 3-bit noise
// register's feedback, and whether MIX takes its sign) and NSF2; MD1's NSF3. NSF2 and NSF3 pick the
// counter bit the noise registers shift on.
enum { MD0_64 = 0x01, MD0_TONE = 0x02, MD0_NSF1 = 0x08, MD0_NSF2 = 0x10 };
enum { MD1_NSF3 = 0x01 };
enum { STACK = 0x20 };

void upd1771Reset(struct Upd1771* c) {
	memset(c, 0, sizeof *c);
	c->dacSign = true;
	// MAME doesn't set the 7-bit noise register; zero would hold it there (its feedback is an XOR), so
	// this starts it with every bit set
	c->noise1 = 0x7F;
}

void upd1771Loaded(struct Upd1771* c) {
	// The flags are read as bytes and made 0 or 1 (a crafted state could hold any byte)
	bool* const flags[] = {
		&c->skip, &c->skipSaved, &c->toneSign, &c->noiseSign, &c->sumSign, &c->dacSign, &c->inTone,
	};
	for (size_t i = 0; i < sizeof flags / sizeof *flags; i++) {
		unsigned char b;
		memcpy(&b, flags[i], 1);
		*flags[i] = b != 0;
	}
	c->sp &= 7;
	c->h &= 0x3F;
	c->x &= 0x7F;
	c->y &= 0x1F;
	c->noise1 &= 0x7F;
	c->noise2 &= 7;
}

static inline uint16_t fetch(const uint16_t* program, uint16_t word) {
	return program[word & (UPD1771_PROGRAM_WORDS - 1)];
}

static void push(struct Upd1771* c) {
	c->ram[STACK + c->sp * 2] = (uint8_t) c->pc;
	c->ram[STACK + c->sp * 2 + 1] = (uint8_t) (c->pc >> 8);
	c->sp = (c->sp + 1) & 7;
}

static void pop(struct Upd1771* c) {
	c->sp = (c->sp - 1) & 7;
	c->pc = (uint16_t) (c->ram[STACK + c->sp * 2] | c->ram[STACK + c->sp * 2 + 1] << 8);
}

// A machine cycle: the free-running counter counts, and the noise registers shift on its bit the mode
// registers pick
static void cycle(struct Upd1771* c) {
	const uint16_t old = c->counter++;
	const int bit = (c->md0 & MD0_NSF2) ? ((c->md1 & MD1_NSF3) ? 5 : 8) : ((c->md1 & MD1_NSF3) ? 6 : 9);
	if (((old ^ c->counter) >> bit) & 1) {
		c->noise1 = (uint8_t) (((c->noise1 << 1) | (((c->noise1 >> 6) ^ (c->noise1 >> 5)) & 1)) & 0x7F);
		if (c->md0 & MD0_NSF1)
			c->noise2 = (uint8_t) (((c->noise2 << 1) | (~c->noise2 & 1)) & 7);
		else
			c->noise2 = (uint8_t) (((c->noise2 << 1) | (~((c->noise2 >> 2) ^ (c->noise2 >> 1)) & 1)) & 7);
	}
}

// The tone timer, which counts once an instruction while N is 8 or more: at zero it reloads from N (times
// 8, 4, 2 or 1 by N's range) and, if MD0 lets it and no tone interrupt runs, calls the range's vector
static void timer(struct Upd1771* c) {
	if (c->n < 8)
		return;
	if (c->timer != 0 && --c->timer != 0)
		return;
	const int range = c->n >= 0x40 ? 3 : c->n >= 0x20 ? 2 : c->n >= 0x10 ? 1 : 0;
	if ((c->md0 & MD0_TONE) && !c->inTone) {
		push(c);
		c->skipSaved = c->skip;
		c->skip = false;
		c->aSaved = c->a;
		c->pc = (uint16_t) (0x20 + range * 4);
		c->inTone = true;
	}
	c->timer = (uint8_t) (c->n << (3 - range));
}

static uint8_t* reg(struct Upd1771* c, uint16_t op) {
	return &c->ram[(op >> 4) & 0x1F];
}

// The instructions MAME models; for each group, what's left (which MAME's disassembler names but its
// core stops on) does nothing here and is counted
static int group0(struct Upd1771* c, uint16_t op) {
	switch (op) {
	case 0x0000: break;                                   // NOP
	case 0x0002: c->pa = c->a; break;                     // OUT PA
	case 0x0004: c->pb = c->a; break;                     // OUT PB
	case 0x0008: c->x = c->noise1 & 0x7F; break;          // MOV X,RG
	case 0x0201: c->n = c->a; break;                      // MOV N,A
	case 0x0208: c->x = c->a & 0x7F; break;               // MOV X,A
	case 0x0401: c->a = c->pa; break;                     // IN PA
	case 0x0402: c->a = c->pb; break;                     // IN PB
	case 0x0404: c->a = (uint8_t) (c->a >> 1 | c->a << 7); break;  // RAR
	case 0x0408: c->a = (uint8_t) (c->a << 1 | c->a >> 7); break;  // RAL
	case 0x0502:                                          // OUT DA
		c->dac = (c->sumSign ^ c->toneSign) ? (uint8_t) ~c->a : c->a;
		c->dacSign = c->sumSign;
		break;
	case 0x0504:                                          // MUL1
		if (!(c->y & 1))
			c->a >>= 1;
		c->y >>= 1;
		break;
	case 0x050C:                                          // MUL2: five of them make X times Y/32
		c->a = (c->y & 1) ? (uint8_t) ((c->a + c->x) >> 1) : (uint8_t) (c->a >> 1);
		c->y >>= 1;
		break;
	case 0x0800: pop(c); break;                           // RET
	case 0x090F:                                          // RETI
		pop(c);
		c->a = c->aSaved;
		c->skip = c->skipSaved;
		c->inTone = false;
		break;
	default: c->unknown++; break;
	}
	return 1;
}

static int group1(struct Upd1771* c, const uint16_t* program, uint16_t op) {
	uint8_t* const r = reg(c, op);
	switch (op & 0x0E0F) {
	case 0x0000: c->y = *r & 0x1F; break;                 // MOV Y,Rr
	case 0x0005: c->a = *r; break;                        // MOV A,Rr
	case 0x0201: *r = c->a; break;                        // MOV Rr,A
	case 0x0409:                                          // MIX Rr
		c->noiseSign = (c->md0 & MD0_NSF1) ? (c->noise2 >> 2) & 1 : false;
		if (c->toneSign ^ c->noiseSign) {
			c->sumSign = c->toneSign ^ (*r < c->a);
			c->a = (uint8_t) (*r - c->a);
		} else {
			c->sumSign = c->toneSign ^ (*r + c->a > 0xFF);
			c->a = (uint8_t) (*r + c->a);
		}
		break;
	case 0x0601: c->ram[c->h] = c->a; break;              // MOV (H),A
	case 0x0801:                                          // TBL0 A,(Rr): a byte of the program
	case 0x0802: {                                        // TBL0 X,(Rr): its top bit the tone's sign
		const uint8_t* const pair = &c->ram[(op >> 4) & 0x1E];
		const uint16_t address = (uint16_t) (pair[0] | pair[1] << 8);
		const uint16_t word = fetch(program, address >> 1);
		const uint8_t byte = (uint8_t) ((address & 1) ? word >> 8 : word);
		if ((op & 0x0E0F) == 0x0801)
			c->a = byte;
		else {
			c->toneSign = byte >> 7;
			c->x = byte & 0x7F;
		}
		return 2;
	}
	default: c->unknown++; break;
	}
	return 1;
}

static void group89(struct Upd1771* c, uint16_t op) {
	const uint8_t n = (uint8_t) op;
	switch (op & 0x1F00) {
	case 0x0000: c->a += n; break;                        // ADI A,n
	case 0x0200: c->a &= n; break;                        // ANDI A,n
	case 0x0600: c->a |= n; break;                        // ORI A,n
	case 0x0800: c->a += n; c->skip = c->a < n; break;    // ADIS A,n: skips on a carry
	case 0x0C00: c->skip = c->a < n; c->a -= n; break;    // SBIS A,n: skips on a borrow
	case 0x0E00: c->a ^= n; break;                        // XORI A,n
	case 0x1000: c->skip = c->a + n < 0x100; break;       // TADI NC A,n
	case 0x1400: c->skip = c->a >= n; break;              // TSBI NC A,n
	case 0x1600: c->skip = c->a != n; break;              // TSBI NZ A,n
	case 0x1A00: c->skip = (c->a & n) == 0; break;        // TANDI Z A,n
	case 0x1C00: c->skip = c->a < n; break;               // TSBI C A,n
	default: c->unknown++; break;
	}
}

static void groupAB(struct Upd1771* c, uint16_t op) {
	switch (op & 0x1F00) {
	case 0x0D00: {                                        // SBS H,n: skips on a borrow
		const uint8_t old = c->h;
		c->h = (c->h - (op & 0x3F)) & 0x3F;
		if (old < c->h)
			c->skip = true;
		break;
	}
	case 0x1200: c->skip = (c->ram[c->h] & op & 0xFF) != 0; break;  // TANDI NZ (H),n
	case 0x1A00: c->skip = (c->ram[c->h] & op & 0xFF) == 0; break;  // TANDI Z (H),n
	case 0x1F00: c->skip = c->h == (op & 0xFF); break;              // TSB Z H,n
	default: c->unknown++; break;
	}
}

static void groupCD(struct Upd1771* c, uint16_t op) {
	uint8_t* const r = reg(c, op);
	switch (op & 0x1E0F) {
	case 0x0000: c->a += *r; break;                       // AD A,Rr
	case 0x0008: *r += c->a; break;                       // AD Rr,A
	case 0x1E00: c->skip = c->a == *r; break;             // TSB Z A,Rr
	default: c->unknown++; break;
	}
}

static void groupEF(struct Upd1771* c, uint16_t op) {
	uint8_t* const r = reg(c, op);
	const uint8_t n = op & 0x0F;
	switch (op & 0x1E00) {
	case 0x0000: *r += n; break;                          // ADI Rr,n
	case 0x0200: *r += n; c->skip = *r < n; break;        // ADIS Rr,n
	case 0x0400: *r -= n; break;                          // SBI Rr,n
	case 0x0600: c->skip = *r < n; *r -= n; break;        // SBIS Rr,n
	case 0x0800: c->skip = *r + n < 0x100; break;         // TADI NC Rr,n
	case 0x0C00: c->skip = *r >= n; break;                // TSBI NC Rr,n
	case 0x0E00: c->skip = *r < n; break;                 // TSBI C Rr,n
	case 0x1200: {                                        // ADIMS Rr,n: counts in the low 6 or 5 bits
		const uint8_t mask = (c->md0 & MD0_64) ? 0x3F : 0x1F;
		c->skip = (*r & mask) + n > mask;
		*r = (uint8_t) ((*r & ~mask) | ((*r + n) & mask));
		break;
	}
	default:
		if (op != 0xFFFF)
			c->unknown++;
		break;
	}
}

int upd1771Step(struct Upd1771* c, const uint16_t* program) {
	timer(c);
	int cycles = 1;
	if (c->skip) {
		c->pc++;
		c->skip = false;
	} else {
		const uint16_t op = fetch(program, c->pc++);
		switch (op >> 12) {
		case 0x0: group0(c, op); break;
		case 0x1: cycles = group1(c, program, op); break;
		case 0x2:
			if ((op & 0x0F00) == 0x0100) {                // MVI MD0,n
				c->md0 = op & 0x7F;
			} else
				c->unknown++;
			break;
		case 0x3:
			if ((op & 0x0F00) == 0x0400)                  // MVI A,n
				c->a = (uint8_t) op;
			else if ((op & 0x0F00) == 0x0800) {           // MVI H,n
				if (!(op & 0xC0))
					c->h = op & 0x3F;
			} else
				c->unknown++;
			break;
		case 0x4: case 0x5: c->ram[(op >> 8) & 0x1F] = (uint8_t) op; break;  // MVI Rr,n
		case 0x6: c->pc = (uint16_t) ((c->pc & 0xF000) | (op & 0x0FFF)); break;  // JMP n
		case 0x7: push(c); c->pc = (uint16_t) ((c->pc & 0xF000) | (op & 0x0FFF)); break;  // CALL n
		case 0x8: case 0x9: group89(c, op); break;
		case 0xA: case 0xB: groupAB(c, op); break;
		case 0xC: case 0xD: groupCD(c, op); break;
		default: groupEF(c, op); break;
		}
	}
	for (int i = 0; i < cycles; i++)
		cycle(c);
	return cycles;
}
