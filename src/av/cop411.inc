/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The COP410L/COP411L's instructions, after National's data sheet (Table III and its notes), for the
// machine that includes this after defining:
//   COP411_NAME(x)   a prefix for the functions made here (e.g. avSound##x)
//   COP411_BUS       the type passed through to the pins (the machine)
//   COP411_ROM(m, a) the ROM's byte at a (9 bits)
//   COP411_L(m)      what drives the L lines from outside: a 1 for each line nothing pulls low (while EN2
//                    has the L drivers putting out Q, a line reads Q's bit and the outside's together)
//   COP411_G(m)      the same for the G lines, which are read with their latch (a G output set to 0
//                    holds its line low)
//   COP411_SI(m)     SI's level, 0 or 1
// and gets COP411_NAME(Step)(m, c), which runs one instruction (or skips one) and gives its instruction
// cycles (1 or 2), COP411_NAME(Reset)(c) and COP411_NAME(Loaded)(c), for after a save state is put back.
// The machine reads the outputs (G, D, Q with EN2, SKL) from the registers.
//
// Every instruction byte takes one cycle, skipped or not, and JID and LQID one more when they run
// (note b). Paging and the stack follow the PC after it's moved on, so a JP, JSRP, JID or LQID in the
// last word of a page acts as in the next (note c). The SIO register shifts left each cycle with SI
// coming in (EN0 clear) or counts down on each fall of SI (EN0 set). Instructions the data sheet doesn't
// list do nothing: one cycle, or two for a second byte after 33.

#define COP411_DIGIT(c) (c)->ram[(((c)->b >> 4) & 3) << 3 | ((c)->b & 7)]

static __attribute__((cold, unused)) void COP411_NAME(Reset)(struct Cop411* c) {
	// "the PC register is cleared to 0 (ROM address 0) and the A, B, C, D, EN, and G registers are
	// cleared"; RAM is kept (and Q, SIO, SKL and the stack, which it doesn't name)
	c->pc = 0;
	c->a = c->b = c->c = c->d = c->en = c->g = 0;
	c->skip = c->lbi = false;
}

static __attribute__((cold, unused)) void COP411_NAME(Loaded)(struct Cop411* c) {
	c->pc &= 0x1FF;
	c->sa &= 0x1FF;
	c->sb &= 0x1FF;
	c->a &= 15;
	c->b &= 0x3F;
	c->c &= 1;
	c->en &= 15;
	c->g &= 15;
	c->d &= 15;
	c->sio &= 15;
	c->skl &= 1;
	c->si &= 1;
	// The bools read as bytes and made 0 or 1, since a crafted state's 2 to 255 isn't a bool
	unsigned char b;
	memcpy(&b, &c->skip, 1);
	c->skip = b != 0;
	memcpy(&b, &c->lbi, 1);
	c->lbi = b != 0;
	for (int i = 0; i < 32; i++) {
		c->ram[i] &= 15;
	}
}

static inline void COP411_NAME(Push)(struct Cop411* c, uint16_t address) {
	c->sb = c->sa;
	c->sa = address & 0x1FF;
}

// The serial register at each cycle's end
static inline void COP411_NAME(Shift)(COP411_BUS* m, struct Cop411* c, int cycles) {
	for (int i = 0; i < cycles; i++) {
		uint8_t const si = (uint8_t) (COP411_SI(m) & 1);
		if (c->en & 1) {
			if (c->si && !si) {
				c->sio = (c->sio - 1) & 15;
			}
		} else {
			c->sio = (uint8_t) (((c->sio << 1) | si) & 15);
		}
		c->si = si;
	}
}

static inline int COP411_NAME(Step)(COP411_BUS* m, struct Cop411* c) {
	uint8_t const op = COP411_ROM(m, c->pc);
	uint16_t const next = (c->pc + 1) & 0x1FF;
	bool const twoBytes = op == 0x23 || op == 0x33 || op == 0x60 || op == 0x61 || op == 0x68 || op == 0x69;
	bool const lbi = op < 0x40 && (op & 0x0F) >= 8;
	// A skipped instruction: a cycle a byte
	if (c->skip || (c->lbi && lbi)) {
		c->lbi = c->lbi && lbi && !c->skip;
		c->skip = false;
		c->pc = (c->pc + (twoBytes ? 2 : 1)) & 0x1FF;
		COP411_NAME(Shift)(m, c, twoBytes ? 2 : 1);
		return twoBytes ? 2 : 1;
	}
	c->lbi = false;
	c->pc = next;
	int cycles = 1;
	uint8_t* const digit = &COP411_DIGIT(c);
	uint8_t const r = (op >> 4) & 3;
	if (op >= 0x80 && op != 0xBF && op != 0xFF) {
		if ((next & 0x180) == 0x080) {
			// JP in pages 2 and 3: anywhere in the two
			c->pc = (uint16_t) ((next & 0x180) | (op & 0x7F));
		} else if (op >= 0xC0) {
			// JP within the page
			c->pc = (uint16_t) ((next & 0x1C0) | (op & 0x3F));
		} else {
			// JSRP: into page 2
			COP411_NAME(Push)(c, next);
			c->pc = (uint16_t) (0x080 | (op & 0x3F));
		}
		COP411_NAME(Shift)(m, c, 1);
		return 1;
	}
	if (op < 0x40 && (op & 0x0F) >= 4) {
		uint8_t const low = op & 0x0F;
		if (low >= 8) {
			// LBI r,d: the low four bits are d - 1
			c->b = (uint8_t) (r << 4 | ((low + 1) & 15));
			c->lbi = true;
		} else if (low == 5) {
			// LD r
			c->a = *digit;
			c->b ^= (uint8_t) (r << 4);
		} else {
			// XIS r, X r, XDS r: exchange, then Bd moves on (XIS, XDS) and Br is exclusive-ORed with r
			uint8_t const t = *digit;
			*digit = c->a;
			c->a = t;
			uint8_t const bd = c->b & 15;
			if (low == 4) {
				c->skip = bd == 15;
				c->b = (uint8_t) ((c->b & 0x30) | ((bd + 1) & 15));
			} else if (low == 7) {
				c->skip = bd == 0;
				c->b = (uint8_t) ((c->b & 0x30) | ((bd - 1) & 15));
			}
			c->b ^= (uint8_t) (r << 4);
		}
		COP411_NAME(Shift)(m, c, 1);
		return 1;
	}
	switch (op) {
	case 0x00: // CLRA
		c->a = 0;
		break;
	case 0x01: // SKMBZ 0-3
	case 0x11:
	case 0x03:
	case 0x13:
		c->skip = !((*digit >> ((op >> 4 & 1) | (op & 2))) & 1);
		break;
	case 0x02: // XOR
		c->a ^= *digit;
		break;
	case 0x20: // SKC
		c->skip = c->c != 0;
		break;
	case 0x21: // SKE
		c->skip = c->a == *digit;
		break;
	case 0x22: // SC
		c->c = 1;
		break;
	case 0x23: { // XAD 3,15 (its second byte BF)
		uint8_t* const fixed = &c->ram[3 << 3 | 7];
		uint8_t const t = *fixed;
		*fixed = c->a;
		c->a = t;
		c->pc = (next + 1) & 0x1FF;
		cycles = 2;
		break;
	}
	case 0x30: { // ASC
		uint8_t const sum = (uint8_t) (c->a + c->c + *digit);
		c->a = sum & 15;
		c->c = sum > 15;
		c->skip = c->c != 0;
		break;
	}
	case 0x31: // ADD
		c->a = (c->a + *digit) & 15;
		break;
	case 0x32: // RC
		c->c = 0;
		break;
	case 0x33: {
		uint8_t const second = COP411_ROM(m, next);
		c->pc = (next + 1) & 0x1FF;
		cycles = 2;
		uint8_t const g = (uint8_t) (c->g & COP411_G(m) & 15);
		if (second == 0x01 || second == 0x11 || second == 0x03 || second == 0x13) {
			// SKGBZ 0-3
			c->skip = !((g >> ((second >> 4 & 1) | (second & 2))) & 1);
		} else if (second == 0x21) {
			// SKGZ
			c->skip = g == 0;
		} else if (second == 0x2A) {
			// ING
			c->a = g;
		} else if (second == 0x2E) {
			// INL: L7-L4 to M, L3-L0 to A
			uint8_t const l = (uint8_t) ((c->en & 4) ? (c->q & COP411_L(m)) : COP411_L(m));
			*digit = l >> 4;
			c->a = l & 15;
		} else if (second == 0x3A) {
			// OMG
			c->g = *digit;
		} else if (second == 0x3C) {
			// CAMQ
			c->q = (uint8_t) (c->a << 4 | *digit);
		} else if (second == 0x3E) {
			// OBD
			c->d = c->b & 15;
		} else if ((second & 0xF0) == 0x60) {
			// LEI y
			c->en = second & 15;
		}
		break;
	}
	case 0x40: // COMP
		c->a = ~c->a & 15;
		break;
	case 0x4C: // RMB 0-3
	case 0x45:
	case 0x42:
	case 0x43:
		*digit &= (uint8_t) ~(1 << (op == 0x4C ? 0 : op == 0x45 ? 1 : op == 0x42 ? 2 : 3));
		break;
	case 0x4D: // SMB 0-3
	case 0x47:
	case 0x46:
	case 0x4B:
		*digit |= (uint8_t) (1 << (op == 0x4D ? 0 : op == 0x47 ? 1 : op == 0x46 ? 2 : 3));
		break;
	case 0x48: // RET
	case 0x49: // RETSK
		c->pc = c->sa;
		c->sa = c->sb;
		c->skip = op == 0x49;
		break;
	case 0x4E: // CBA
		c->a = c->b & 15;
		break;
	case 0x4F: { // XAS
		uint8_t const t = c->sio;
		c->sio = c->a;
		c->a = t;
		c->skl = c->c;
		break;
	}
	case 0x50: // CAB
		c->b = (uint8_t) ((c->b & 0x30) | c->a);
		break;
	case 0x60: // JMP
	case 0x61:
		c->pc = (uint16_t) ((op & 1) << 8 | COP411_ROM(m, next));
		cycles = 2;
		break;
	case 0x68: // JSR
	case 0x69:
		COP411_NAME(Push)(c, (next + 1) & 0x1FF);
		c->pc = (uint16_t) ((op & 1) << 8 | COP411_ROM(m, next));
		cycles = 2;
		break;
	case 0xBF: // LQID: the stack pushed and popped leaves SA in SB
		c->q = COP411_ROM(m, (next & 0x100) | c->a << 4 | *digit);
		c->sb = c->sa;
		cycles = 2;
		break;
	case 0xFF: // JID
		c->pc = (uint16_t) ((next & 0x100) | COP411_ROM(m, (next & 0x100) | c->a << 4 | *digit));
		cycles = 2;
		break;
	default:
		if (op >= 0x51 && op <= 0x5F) {
			// AISC y
			uint8_t const sum = (uint8_t) (c->a + (op & 15));
			c->a = sum & 15;
			c->skip = sum > 15;
		} else if (op >= 0x70 && op <= 0x7F) {
			// STII y
			*digit = op & 15;
			c->b = (uint8_t) ((c->b & 0x30) | ((c->b + 1) & 15));
		}
		// NOP (44), and what the data sheet doesn't list
		break;
	}
	COP411_NAME(Shift)(m, c, cycles);
	return cycles;
}

#undef COP411_DIGIT
