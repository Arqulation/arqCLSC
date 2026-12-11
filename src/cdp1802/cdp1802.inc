/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CDP1802, an instruction at a time, from RCA's User Manual for the CDP1802 COSMAC Microprocessor
// (MPM-201A, 1976). Included by each machine after it defines:
//   CDP1802_NAME(x)          a prefix for the functions made here (e.g. s2Cpu##x)
//   CDP1802_BUS              the type passed through to the pins (the machine)
//   CDP1802_READ(m, a)       memory's byte at a (16 bits)
//   CDP1802_WRITE(m, a, v)   memory's byte at a written
//   CDP1802_IN(m, n)         the byte a device puts on the bus for INP n, with n (N2-N0) from 1 to 7; n is 0
//                            for 68, which the manual leaves out and which selects no device (see the notes)
//   CDP1802_OUT(m, n, v)     the byte v that OUT n (1 to 7) puts on the bus for a device
//   CDP1802_EF(m)            the four flag inputs, EF1-EF4 as bits 0-3, a bit 1 for a flag that's true. A
//                            flag pin is true when low (the manual: "a low on a flag line places it in its
//                            true state"), so a bit is 1 while its pin is held low; B1-B4 branch on a 1 and
//                            BN1-BN4 on a 0.
//   CDP1802_Q(m, q)          the Q output changed to q (0 or 1); called only when it changes
// No argument given to these has a side effect, so a macro may use one twice. The machine gets:
//   CDP1802_NAME(Step)(m, c)          one instruction, or one more of IDL's execute cycles, or the
//                                     initialization cycle after Reset; gives the machine cycles it took
//   CDP1802_NAME(DmaOut)(m, c)        one DMA-out cycle (S2): M(R0) is put on the bus, R0 counts on, and
//                                     the byte is given back; 1 machine cycle
//   CDP1802_NAME(DmaIn)(m, c, v)      one DMA-in cycle (S2): v is written to M(R0) and R0 counts on; 1
//                                     machine cycle
//   CDP1802_NAME(Interrupt)(m, c)     the interrupt cycle (S3), if IE is set: X and P to T, X = 2, P = 1,
//                                     IE = 0; gives 1, or 0 when it isn't taken (IE clear, or reset not yet
//                                     done with); call it only while INTERRUPT is asserted (low)
//   CDP1802_NAME(Reset)(m, c)         CLEAR asserted: Q = 0 (told to the machine), IE = 1, and the
//                                     initialization cycle to come
//   CDP1802_NAME(Loaded)(c)           to call after a save state is put back into c (a crafted one checked,
//                                     a saved one unchanged)
//
// Timing. A machine cycle is 8 clock periods (CDP1802_CLOCKS). An instruction is a fetch cycle (S0) and an
// execute cycle (S1): 2 machine cycles, or 3 for the long branches, the long skips and NOP (every opcode
// CN, which takes two execute cycles; Table II and Fig. 11). Within Step the fetch is its first cycle and
// everything else (operand reads and writes, the EF lines, IN and OUT, Q) happens in its second; only a long
// branch reads its second address byte in its third. IDL takes 2 (its fetch, and an execute cycle with
// M(R(0)) on the bus) and then waits: each Step after it is one more execute cycle (1 machine cycle,
// reading M(R(0)) again) until a DMA or interrupt cycle ends the wait. Nothing else changes while it
// waits, so a machine may instead move its clock straight on to its next DMA or interrupt request. After
// Reset the first Step is the initialization cycle (1 machine cycle, an S1): T gets X and P, then X, P
// and R0 are cleared; the next Step fetches from 0000.
//
// How a machine interleaves DMA and interrupts. The chip looks at its DMA-IN, DMA-OUT and INTERRUPT
// lines at the end of an instruction's last execute cycle, of each idle execute cycle, of each DMA cycle
// and of each interrupt cycle (they're sampled at TPB, late in the cycle; Appendix B and "Interrupt
// Timing"), and then goes on to a DMA-in cycle if DMA-IN is asserted, else a DMA-out cycle if DMA-OUT is,
// else an interrupt cycle if INTERRUPT is and IE is set, else the next fetch (or after IDL another idle
// cycle). An instruction is never split: a request made during one waits for its end, which is why a
// 3-cycle instruction delays the CDP1861's burst by a cycle. So a machine runs a loop of
//     if DMA-IN is asserted:              DmaIn, 1 cycle
//     else if DMA-OUT is:                 DmaOut, 1 cycle (the CDP1861 takes the byte it gives)
//     else if INTERRUPT is and Interrupt gives 1:  1 cycle
//     else:                               Step, the cycles it gives
// adding up the cycles, and looks at each request line as it stood at the end of the cycle just run: one
// asserted during that cycle (by its TPB) counts. A burst of DMA is back-to-back calls with nothing
// between, and an interrupt may follow a DMA cycle and a DMA cycle an interrupt cycle; an interrupt can't
// follow an interrupt, since it clears IE. A machine that needs the state code at a given cycle (the
// CDP1861 looks for an execute cycle at its horizontal sync) works it out from the calls: a Step's first
// cycle is S0 and the rest S1 (an idle Step and the initialization cycle are S1), DmaIn and DmaOut are S2,
// and an interrupt taken is S3.
//
// Load mode (CLEAR and WAIT both low) is Reset, a Step for the initialization cycle, then DmaIn for each
// byte with no Step between (the chip idles); Reset again to run what was loaded.

// The byte at R(P), which counts on past it: an immediate operand
static inline uint8_t CDP1802_NAME(Immediate)(CDP1802_BUS* m, struct Cdp1802* c) {
	uint16_t const a = c->r[c->p]++;
	return (uint8_t) CDP1802_READ(m, a);
}

// The operand of the ALU instructions: the immediate byte for those with N's bit 3 set, else M(R(X))
static inline uint8_t CDP1802_NAME(Operand)(CDP1802_BUS* m, struct Cdp1802* c, unsigned n) {
	if (n & 8) {
		return CDP1802_NAME(Immediate)(m, c);
	}
	uint16_t const a = c->r[c->x];
	return (uint8_t) CDP1802_READ(m, a);
}

// a + b + carry into D, and the carry out of bit 7 into DF. A subtraction adds the subtrahend's complement
// with a carry in of 1, or of DF for the forms with borrow, so DF = 0 is a borrow (the manual's
// "Interpretation of DF").
static inline void CDP1802_NAME(Add)(struct Cdp1802* c, unsigned a, unsigned b, unsigned carry) {
	unsigned const sum = a + b + carry;
	c->d = (uint8_t) sum;
	c->df = (uint8_t) (sum >> 8);
}

// The logic and arithmetic instructions by N's low three bits (FN, and 74, 75, 77 and 7C, 7D, 7F with DF
// as their carry): load, OR, AND, XOR, ADD, SD (the byte less D) and SM (D less the byte)
static inline void CDP1802_NAME(Alu)(struct Cdp1802* c, unsigned f, uint8_t v, int withCarry) {
	switch (f) {
	case 0:
		c->d = v;
		break;
	case 1:
		c->d |= v;
		break;
	case 2:
		c->d &= v;
		break;
	case 3:
		c->d ^= v;
		break;
	case 4:
		CDP1802_NAME(Add)(c, v, c->d, withCarry ? c->df : 0);
		break;
	case 5:
		CDP1802_NAME(Add)(c, v, (uint8_t) ~c->d, withCarry ? c->df : 1);
		break;
	default:
		CDP1802_NAME(Add)(c, c->d, (uint8_t) ~v, withCarry ? c->df : 1);
		break;
	}
}

// What a branch or skip tests, by N's low two bits: nothing (always true), Q, D = 0, DF
static inline unsigned CDP1802_NAME(Condition)(struct Cdp1802 const* c, unsigned n) {
	switch (n & 3) {
	case 0:
		return 1;
	case 1:
		return c->q;
	case 2:
		return c->d == 0;
	default:
		return c->df;
	}
}

static inline void CDP1802_NAME(SetQ)(CDP1802_BUS* m, struct Cdp1802* c, uint8_t q) {
	if (c->q != q) {
		c->q = q;
		CDP1802_Q(m, q);
	}
}

// After a DMA cycle the chip fetches: IDL's wait is over, and the hold on interrupts after reset is lifted
static inline void CDP1802_NAME(DmaDone)(struct Cdp1802* c) {
	if (c->mode == CDP1802_IDLE || c->mode == CDP1802_START) {
		c->mode = CDP1802_RUN;
	}
}

static inline uint8_t CDP1802_NAME(DmaOut)(CDP1802_BUS* m, struct Cdp1802* c) {
	uint16_t const a = c->r[0]++;
	uint8_t const v = (uint8_t) CDP1802_READ(m, a);
	CDP1802_NAME(DmaDone)(c);
	return v;
}

static inline void CDP1802_NAME(DmaIn)(CDP1802_BUS* m, struct Cdp1802* c, uint8_t v) {
	uint16_t const a = c->r[0]++;
	CDP1802_WRITE(m, a, v);
	CDP1802_NAME(DmaDone)(c);
}

static inline int CDP1802_NAME(Interrupt)(CDP1802_BUS* m, struct Cdp1802* c) {
	(void) m;
	// While IE is clear the line is ignored; from reset until an instruction or DMA cycle has run it isn't
	// looked at ("Interrupts, however, are disabled until the first instruction or DMA request is
	// executed"; Appendix B: after the initialization cycle "S2, if DMA was asserted, but never S3")
	if (!c->ie || c->mode == CDP1802_RESET || c->mode == CDP1802_START) {
		return 0;
	}
	c->t = (uint8_t) (c->x << 4 | c->p);
	c->x = 2;
	c->p = 1;
	c->ie = 0;
	c->mode = CDP1802_RUN;
	return 1;
}

static __attribute__((cold, unused)) void CDP1802_NAME(Reset)(CDP1802_BUS* m, struct Cdp1802* c) {
	// The reset mode clears I, N and Q and sets IE ("Control Interface" and Fig. 87); X, P and R0 are
	// cleared in the initialization cycle, the next Step. D, DF, T and R1-RF are kept: the manual doesn't
	// name them, and a machine starts from a zeroed struct.
	CDP1802_NAME(SetQ)(m, c, 0);
	c->ie = 1;
	c->mode = CDP1802_RESET;
}

// After a save state is put back into c: what a crafted state could leave out of range is put right, and
// a state the chip saved stays as it was
static __attribute__((cold, unused)) void CDP1802_NAME(Loaded)(struct Cdp1802* c) {
	c->p &= 15;
	c->x &= 15;
	c->df = c->df != 0;
	c->ie = c->ie != 0;
	c->q = c->q != 0;
	if (c->mode > CDP1802_START) {
		c->mode = CDP1802_RUN;
	}
}

static inline int CDP1802_NAME(Step)(CDP1802_BUS* m, struct Cdp1802* c) {
	if (c->mode == CDP1802_IDLE) {
		// IDL's wait: another execute cycle with M(R(0)) on the bus
		(void) CDP1802_READ(m, c->r[0]);
		return 1;
	}
	if (c->mode == CDP1802_RESET) {
		// The initialization cycle: X and P to T (see the notes), then X, P and R0 cleared
		c->t = (uint8_t) (c->x << 4 | c->p);
		c->x = c->p = 0;
		c->r[0] = 0;
		c->mode = CDP1802_START;
		return 1;
	}
	c->mode = CDP1802_RUN;
	unsigned const op = CDP1802_NAME(Immediate)(m, c);
	unsigned const n = op & 15;
	uint16_t a;
	uint8_t v;
	switch (op >> 4) {
	case 0x0:
		if (n == 0) {
			// IDL: M(R(0)) on the bus, and the wait for a DMA or interrupt cycle
			(void) CDP1802_READ(m, c->r[0]);
			c->mode = CDP1802_IDLE;
		} else {
			// LDN
			a = c->r[n];
			c->d = (uint8_t) CDP1802_READ(m, a);
		}
		break;
	case 0x1: // INC
		c->r[n]++;
		break;
	case 0x2: // DEC
		c->r[n]--;
		break;
	case 0x3: { // The short branches: the immediate byte replaces R(P)'s low byte when taken (so a branch
		// whose immediate byte is a page's first goes to that page), else R(P) steps past it unread. N's bit 2
		// picks a flag line, bit 3 inverts the test, and 38 (SKP) never branches.
		unsigned const test = (n & 4) ? ((unsigned) CDP1802_EF(m) >> (n & 3)) & 1 : CDP1802_NAME(Condition)(c, n);
		if (test ^ (n >> 3)) {
			a = c->r[c->p];
			v = (uint8_t) CDP1802_READ(m, a);
			c->r[c->p] = (uint16_t) ((a & 0xFF00) | v);
		} else {
			c->r[c->p]++;
		}
		break;
	}
	case 0x4: // LDA
		a = c->r[n]++;
		c->d = (uint8_t) CDP1802_READ(m, a);
		break;
	case 0x5: // STR
		CDP1802_WRITE(m, c->r[n], c->d);
		break;
	case 0x6:
		if (n == 0) {
			// IRX
			c->r[c->x]++;
		} else if (n < 8) {
			// OUT n: M(R(X)) on the bus with N's three bits, and R(X) on
			a = c->r[c->x]++;
			v = (uint8_t) CDP1802_READ(m, a);
			CDP1802_OUT(m, n, v);
		} else {
			// INP n (and 68): the device's byte into M(R(X)) and D; R(X) stays
			unsigned const port = n & 7;
			v = (uint8_t) CDP1802_IN(m, port);
			CDP1802_WRITE(m, c->r[c->x], v);
			c->d = v;
		}
		break;
	case 0x7:
		switch (n) {
		case 0x0: case 0x1: // RET and DIS: X and P from M(R(X)), the old R(X) on; IE set or cleared
			a = c->r[c->x]++;
			v = (uint8_t) CDP1802_READ(m, a);
			c->x = v >> 4;
			c->p = v & 15;
			c->ie = n == 0;
			break;
		case 0x2: // LDXA
			a = c->r[c->x]++;
			c->d = (uint8_t) CDP1802_READ(m, a);
			break;
		case 0x3: // STXD
			CDP1802_WRITE(m, c->r[c->x], c->d);
			c->r[c->x]--;
			break;
		case 0x6: // SHRC (RSHR): DF into bit 7, bit 0 into DF
			v = c->d;
			c->d = (uint8_t) (v >> 1 | c->df << 7);
			c->df = v & 1;
			break;
		case 0x8: // SAV
			CDP1802_WRITE(m, c->r[c->x], c->t);
			break;
		case 0x9: // MARK: X and P to T and to M(R(2)), then P to X and R(2) back one
			c->t = (uint8_t) (c->x << 4 | c->p);
			CDP1802_WRITE(m, c->r[2], c->t);
			c->x = c->p;
			c->r[2]--;
			break;
		case 0xA: // REQ
			CDP1802_NAME(SetQ)(m, c, 0);
			break;
		case 0xB: // SEQ
			CDP1802_NAME(SetQ)(m, c, 1);
			break;
		case 0xE: // SHLC (RSHL): DF into bit 0, bit 7 into DF
			v = c->d;
			c->d = (uint8_t) (v << 1 | c->df);
			c->df = v >> 7;
			break;
		default: // ADC, SDB, SMB with M(R(X)); ADCI, SDBI, SMBI with the immediate byte
			v = CDP1802_NAME(Operand)(m, c, n);
			CDP1802_NAME(Alu)(c, n & 7, v, 1);
			break;
		}
		break;
	case 0x8: // GLO
		c->d = (uint8_t) c->r[n];
		break;
	case 0x9: // GHI
		c->d = (uint8_t) (c->r[n] >> 8);
		break;
	case 0xA: // PLO
		c->r[n] = (uint16_t) ((c->r[n] & 0xFF00) | c->d);
		break;
	case 0xB: // PHI
		c->r[n] = (uint16_t) ((c->r[n] & 0x00FF) | c->d << 8);
		break;
	case 0xC:
		if (!(n & 4)) {
			// The long branches: M(R(P)) and M(R(P)+1) become R(P) when taken (the high byte held until
			// the low is read), else R(P) steps past both unread. Bit 3 inverts the test; C8 (LSKP,
			// NLBR) never branches.
			if (CDP1802_NAME(Condition)(c, n) ^ (n >> 3)) {
				a = c->r[c->p];
				v = (uint8_t) CDP1802_READ(m, a);
				a++;
				c->r[c->p] = (uint16_t) (v << 8 | (uint8_t) CDP1802_READ(m, a));
			} else {
				c->r[c->p] += 2;
			}
		} else {
			// The long skips, R(P) past two bytes unread when the test holds: here bit 3 set is the test
			// as it is (CD LSQ, CE LSZ, CF LSDF) and clear the inverse (C5 LSNQ, C6 LSNZ, C7 LSNF);
			// CC (LSIE) tests IE, and C4 is NOP
			unsigned const skip = (n & 3) ? CDP1802_NAME(Condition)(c, n) ^ (unsigned) !(n & 8)
				: (unsigned) ((n & 8) && c->ie);
			if (skip) {
				c->r[c->p] += 2;
			}
		}
		return 3;
	case 0xD: // SEP
		c->p = (uint8_t) n;
		break;
	case 0xE: // SEX
		c->x = (uint8_t) n;
		break;
	default:
		if (n == 6) {
			// SHR: bit 0 into DF, 0 into bit 7
			c->df = c->d & 1;
			c->d >>= 1;
		} else if (n == 0xE) {
			// SHL: bit 7 into DF, 0 into bit 0
			c->df = c->d >> 7;
			c->d = (uint8_t) (c->d << 1);
		} else {
			// LDX, OR, AND, XOR, ADD, SD, SM with M(R(X)); LDI, ORI, ANI, XRI, ADI, SDI, SMI immediate
			v = CDP1802_NAME(Operand)(m, c, n);
			CDP1802_NAME(Alu)(c, n & 7, v, 0);
		}
		break;
	}
	return 2;
}

// Notes on where the manual leaves a choice, and where MAME's cosmac.cpp (0.289) differs from it:
// 1. IDL's execute cycle and each idle cycle after it read M(R(0)) (Table I's "M(R(0)) -> BUS", and
//    "Instruction Set Timing": "the CPU is in a memory read/read/read sequence"); the byte goes nowhere.
//    MAME's idle cycles touch no memory.
// 2. 68, which the manual calls illegal and reserved, is taken as an input with N lines 000: CDP1802_IN
//    is asked for port 0 (no device selected, so a machine gives what its bus floats to) and the byte
//    goes to M(R(X)) and D, as MAME does.
// 3. The initialization cycle copies X and P into T before clearing them, as MAME does; the manual
//    doesn't say what happens to T.
// 4. The initialization cycle is one machine cycle (the manual's "special S1 cycle"). MAME counts 8
//    clock periods too, with a comment that the chip takes 9.
// 5. Reset and the initialization cycle leave D, DF, T (but for note 3) and R1-RF as they were: the
//    manual names only I, N, X, P, Q, R0 and IE. MAME the same.
// 6. An interrupt asked for while IE is clear doesn't end IDL's wait: the manual's IDL text says any
//    request ends it, but also that the request must be "acknowledged" and that the line is ignored while
//    IE = 0, and Appendix B's diagram leaves S1 for S3 only on a taken interrupt. MAME the same.
// 7. A long skip whose test fails reads nothing in its two execute cycles. "Instruction Set Timing"
//    lists it in Group 3 (read/read) without saying what's read, though Table II and the text give it
//    three cycles like the other CN instructions; MAME reads nothing and takes three.
// 8. The long branch reads its address high byte first and holds it until the low byte, from the old
//    R(P)+1, is read: "Instruction Set Timing" says the high byte is loaded into R(P).1 in the first
//    execute cycle, but Table I and Fig. 52 have both bytes come from where R(P) pointed. MAME the same.
//    R(P)+1 wraps from FFFF to 0000, like every register count ("FFFF+1=0000").
// 9. Interrupts are held off from Reset until an instruction has been executed or a DMA cycle has run
//    (CDP1802_START), as the manual and Appendix B say; MAME goes from the initialization cycle to a fetch
//    or DMA cycle and looks for an interrupt only after it, the same.
// 10. INTERRUPT, DMA-IN and DMA-OUT are levels the machine looks at between calls, and nothing is latched
//    here: a request dropped before the machine acts on it is lost, as on the chip, which samples them.
// 11. The EF lines are read once, when the instruction tests them, in its execute cycle; MAME samples all
//    four at the start of each instruction's first execute cycle, the same cycle.
// 12. CDP1802_Q is called only when Q changes, so SEQ with Q already set calls nothing; MAME calls its Q
//    output on every SEQ and REQ.
// 13. A DMA cycle asked for in the reset mode (before the initialization cycle's Step) still moves its
//    byte and leaves the initialization cycle to come: the chip acknowledges no DMA in reset, so a machine
//    shouldn't ask.
// 14. OUT reads M(R(X)) and counts R(X) on before CDP1802_OUT is called, and INP calls CDP1802_IN before
//    writing M(R(X)); the manual has the bus and the N lines valid together in the one execute cycle.
