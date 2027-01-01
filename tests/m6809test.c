/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 6809's instructions against Motorola's MC6809E data sheet and MC6809-MC6809E programming manual:
// what each does to its registers and condition codes (H, N, Z, V and C), every addressing mode and
// indexed postbyte, Table C-1's cycles with Table 2's extra ones for the indexed forms, DAA, MUL, SEX,
// EXG and TFR (8-bit, 16-bit and between), PSH and PUL in their order, the short and long branches on
// every condition, IRQ, FIRQ and NMI (the entire and the fast stacking, E, the masks, NMI's arming), SWI,
// SWI2 and SWI3, SYNC, CWAI, RTI, reset, save states, and the undocumented opcodes as m6809.inc's notes
// have them. Prints what's wrong; exits 1 if anything is.
#include "m6809/m6809.h"

#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t mem[0x10000];
	// The interrupt lines, nonzero while asserted
	uint8_t irq, firq;
	// Memory reads and writes, and the reads of the address watched
	int reads, writes, watched;
	long watch;
	// The cycles the instruction said its operand's bytes are on the bus in
	int times[4], timed;
};

static uint8_t benchRead(struct Bench* m, uint16_t a) {
	m->reads++;
	m->watched += a == m->watch;
	return m->mem[a];
}

static void benchWrite(struct Bench* m, uint16_t a, uint8_t v) {
	m->writes++;
	m->mem[a] = v;
}

#define M6809_NAME(x) test##x
#define M6809_BUS struct Bench
#define M6809_READ(m, a) benchRead(m, a)
#define M6809_WRITE(m, a, v) benchWrite(m, a, v)
#define M6809_TIME(m, k) ((m)->times[(m)->timed++ & 3] = (k))
#define M6809_IRQ(m) (m)->irq
#define M6809_FIRQ(m) (m)->firq
#include "m6809/m6809.inc"

static int failures, checks;
static struct Bench bench;
static struct M6809 cpu;

static void check(const char* what, long got, long want) {
	checks++;
	if (got != want) {
		printf("%s: %ld, not %ld\n", what, got, want);
		failures++;
	}
}

// "prefix item", for a check's name
static char label[160];

static const char* at(const char* prefix, const char* item) {
	snprintf(label, sizeof(label), "%s %s", prefix, item);
	return label;
}

static void poke(uint16_t a, const uint8_t* bytes, size_t n) {
	for (size_t i = 0; i < n; i++) {
		bench.mem[(uint16_t) (a + i)] = bytes[i];
	}
}

static void poke16(uint16_t a, uint16_t v) {
	bench.mem[a] = (uint8_t) (v >> 8);
	bench.mem[(uint16_t) (a + 1)] = (uint8_t) v;
}

static uint16_t peek16(uint16_t a) {
	return (uint16_t) (bench.mem[a] << 8 | bench.mem[(uint16_t) (a + 1)]);
}

// A program at address at, and a fresh chip there: every register 0, CC 0 (no masks), running, NMI
// neither armed nor latched; memory 0, no interrupt line asserted
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	bench.watch = -1;
	memset(&cpu, 0, sizeof(cpu));
	cpu.pc = at;
	poke(at, bytes, n);
}

#define PROGRAM(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; load(at, p_, sizeof(p_)); } while (0)
#define POKE(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; poke(at, p_, sizeof(p_)); } while (0)

static int step(void) {
	return testStep(&bench, &cpu);
}

static uint16_t regD(void) {
	return (uint16_t) (cpu.a << 8 | cpu.b);
}

// The registers by a number of the test's own
enum { RD, RX, RY, RU, RS, RA, RB };

static uint16_t get(int r) {
	switch (r) {
	case RD: return regD();
	case RX: return cpu.x;
	case RY: return cpu.y;
	case RU: return cpu.u;
	case RS: return cpu.s;
	case RA: return cpu.a;
	default: return cpu.b;
	}
}

static void set(int r, uint16_t v) {
	switch (r) {
	case RD: cpu.a = (uint8_t) (v >> 8), cpu.b = (uint8_t) v; break;
	case RX: cpu.x = v; break;
	case RY: cpu.y = v; break;
	case RU: cpu.u = v; break;
	case RS: cpu.s = v; break;
	case RA: cpu.a = (uint8_t) v; break;
	default: cpu.b = (uint8_t) v; break;
	}
}

enum { E = M6809_E, F = M6809_F, H = M6809_H, I = M6809_I, N = M6809_N, Z = M6809_Z, V = M6809_V, C = M6809_C };

// One 8-bit register instruction (base: its A immediate opcode; B's is 40 more) on register value r and
// operand v from CC cc, in its four forms: immediate, direct (DP 12, address 1234), indexed (,X with X
// 1234) and extended (1234). Checks the register (want -1: kept), the other accumulator kept, CC, the
// operand kept, no writes, the cycles (2, 4, 4 and 5) and the length.
static void alu8(const char* name, uint8_t base, uint8_t r, uint8_t v, uint8_t cc, int want, uint8_t wantCc) {
	static const char* const forms[4] = { "#", "<", ",X", ">" };
	static const int cycles[4] = { 2, 4, 4, 5 }, length[4] = { 2, 2, 2, 3 };
	for (unsigned reg = 0; reg < 2; reg++) {
		for (unsigned form = 0; form < 4; form++) {
			char prefix[64];
			snprintf(prefix, sizeof(prefix), "%s%c%s %02X,%02X cc %02X", name, reg ? 'B' : 'A', forms[form], r, v, cc);
			uint8_t const bytes[3] = {
				(uint8_t) (base + reg * 0x40 + form * 0x10),
				form == 0 ? v : form == 1 ? 0x34 : form == 2 ? 0x84 : 0x12, form == 3 ? 0x34 : 0x00
			};
			load(0x0400, bytes, 3);
			bench.mem[0x1234] = v;
			cpu.dp = 0x12, cpu.x = 0x1234, cpu.cc = cc;
			set(reg ? RB : RA, r);
			set(reg ? RA : RB, 0x5A);
			check(at(prefix, "cycles"), step(), cycles[form]);
			check(at(prefix, "result"), get(reg ? RB : RA), want < 0 ? r : want);
			check(at(prefix, "other accumulator kept"), get(reg ? RA : RB), 0x5A);
			check(at(prefix, "CC"), cpu.cc, wantCc);
			check(at(prefix, "operand kept"), bench.mem[0x1234], v);
			check(at(prefix, "no writes"), bench.writes, 0);
			check(at(prefix, "PC"), cpu.pc, 0x0400 + length[form]);
		}
	}
}

// One 16-bit instruction (prefix 0, 10 or 11; base its immediate opcode, n its immediate cycles) on
// register reg's value r and operand v from CC cc, in its four forms: n, n + 2, n + 2 and n + 3 cycles.
// The indexed form is ,X (,Y when the register is X), at 1234. Checks the register (want -1: kept), CC,
// the operand kept, no writes and the length.
static void alu16(const char* name, uint8_t prefix, uint8_t base, int n, int reg, uint16_t r, uint16_t v, uint8_t cc,
	long want, uint8_t wantCc) {
	static const char* const forms[4] = { "#", "<", ",R", ">" };
	static const int more[4] = { 0, 2, 2, 3 }, length[4] = { 3, 2, 2, 3 };
	for (unsigned form = 0; form < 4; form++) {
		char what[64];
		snprintf(what, sizeof(what), "%s%s %04X,%04X cc %02X", name, forms[form], r, v, cc);
		uint8_t bytes[5];
		size_t k = 0;
		if (prefix) {
			bytes[k++] = prefix;
		}
		bytes[k++] = (uint8_t) (base + form * 0x10);
		bytes[k++] = form == 0 ? (uint8_t) (v >> 8) : form == 1 ? 0x34 : form == 2 ? (reg == RX ? 0xA4 : 0x84) : 0x12;
		bytes[k++] = form == 0 ? (uint8_t) v : form == 3 ? 0x34 : 0x00;
		load(0x0400, bytes, k);
		poke16(0x1234, v);
		cpu.dp = 0x12, cpu.cc = cc;
		if (reg == RX) {
			cpu.y = 0x1234;
		} else {
			cpu.x = 0x1234;
		}
		set(reg, r);
		check(at(what, "cycles"), step(), n + more[form]);
		check(at(what, "result"), get(reg), want < 0 ? r : want);
		check(at(what, "CC"), cpu.cc, wantCc);
		check(at(what, "operand kept"), peek16(0x1234), v);
		check(at(what, "no writes"), bench.writes, 0);
		check(at(what, "PC"), cpu.pc, 0x0400 + length[form] + (prefix ? 1 : 0));
	}
}

// A store (prefix 0 or 10; base the opcode before its direct form; n its direct cycles) of register reg
// holding r from CC cc: direct (DP 12), indexed (,X; ,Y when X is stored) and extended, at 1234. Checks
// the bytes written (high first), CC, the register kept, the cycles (n, n, n + 1) and the length.
static void store(const char* name, uint8_t prefix, uint8_t base, int n, int reg, uint16_t r, uint8_t cc, uint8_t wantCc) {
	static const char* const forms[3] = { "<", ",R", ">" };
	static const int length[3] = { 2, 2, 3 };
	bool const wide = reg != RA && reg != RB;
	for (unsigned form = 0; form < 3; form++) {
		char what[64];
		snprintf(what, sizeof(what), "%s%s %04X cc %02X", name, forms[form], r, cc);
		uint8_t bytes[4];
		size_t k = 0;
		if (prefix) {
			bytes[k++] = prefix;
		}
		bytes[k++] = (uint8_t) (base + 0x10 + form * 0x10);
		bytes[k++] = form == 0 ? 0x34 : form == 1 ? (reg == RX ? 0xA4 : 0x84) : 0x12;
		bytes[k++] = form == 2 ? 0x34 : 0x00;
		load(0x0400, bytes, k);
		POKE(0x1234, 0xEE, 0xEE, 0xEE);
		cpu.dp = 0x12, cpu.cc = cc;
		if (reg == RX) {
			cpu.y = 0x1234;
		} else {
			cpu.x = 0x1234;
		}
		set(reg, r);
		check(at(what, "cycles"), step(), n + (form == 2));
		if (wide) {
			check(at(what, "stored"), peek16(0x1234), r);
			check(at(what, "byte after kept"), bench.mem[0x1236], 0xEE);
		} else {
			check(at(what, "stored"), bench.mem[0x1234], r);
			check(at(what, "byte after kept"), bench.mem[0x1235], 0xEE);
		}
		check(at(what, "writes"), bench.writes, wide ? 2 : 1);
		check(at(what, "CC"), cpu.cc, wantCc);
		check(at(what, "register kept"), get(reg), r);
		check(at(what, "PC"), cpu.pc, 0x0400 + length[form] + (prefix ? 1 : 0));
	}
}

// One read-modify-write instruction (low: its opcode's bits 3-0) on v from CC cc in its five forms: A
// (40 + low) and B (50 + low) in 2 cycles, memory direct (DP 12), indexed (,X) and extended at 1234 in 6, 6
// and 7. Checks the result (want -1: kept and not written), CC, the other accumulator kept, memory read
// once and written once, and the length.
static void modify(const char* name, uint8_t low, uint8_t v, uint8_t cc, int want, uint8_t wantCc) {
	static const char* const forms[5] = { "A", "B", " <", " ,X", " >" };
	static const uint8_t ops[5] = { 0x40, 0x50, 0x00, 0x60, 0x70 };
	static const int cycles[5] = { 2, 2, 6, 6, 7 }, length[5] = { 1, 1, 2, 2, 3 };
	for (unsigned form = 0; form < 5; form++) {
		char what[64];
		snprintf(what, sizeof(what), "%s%s %02X cc %02X", name, forms[form], v, cc);
		uint8_t const bytes[3] = { (uint8_t) (ops[form] | low), form == 2 ? 0x34 : form == 3 ? 0x84 : 0x12, 0x34 };
		load(0x0400, bytes, length[form]);
		cpu.dp = 0x12, cpu.x = 0x1234, cpu.cc = cc;
		bench.mem[0x1234] = 0x77;
		bench.watch = 0x1234;
		if (form == 0) {
			cpu.a = v, cpu.b = 0x5A;
		} else if (form == 1) {
			cpu.b = v, cpu.a = 0x5A;
		} else {
			bench.mem[0x1234] = v;
			cpu.a = cpu.b = 0x5A;
		}
		check(at(what, "cycles"), step(), cycles[form]);
		uint8_t const got = form == 0 ? cpu.a : form == 1 ? cpu.b : bench.mem[0x1234];
		check(at(what, "result"), got, want < 0 ? v : want);
		check(at(what, "CC"), cpu.cc, wantCc);
		if (form < 2) {
			check(at(what, "other accumulator kept"), form == 0 ? cpu.b : cpu.a, 0x5A);
			check(at(what, "memory untouched"), bench.writes + bench.watched, 0);
		} else {
			check(at(what, "read once"), bench.watched, 1);
			check(at(what, "writes"), bench.writes, want < 0 ? 0 : 1);
			check(at(what, "accumulators kept"), regD(), 0x5A5A);
		}
		check(at(what, "PC"), cpu.pc, 0x0400 + length[form]);
	}
}

// Whether a branch on condition n (its opcode's bits 3-0) is taken with CC cc, by the data sheet's
// descriptions (Figure 18's branch table)
static int taken(unsigned n, unsigned cc) {
	int const nf = (cc & N) != 0, zf = (cc & Z) != 0, vf = (cc & V) != 0, cf = (cc & C) != 0;
	switch (n) {
	case 0x0: return 1;              // BRA
	case 0x1: return 0;              // BRN
	case 0x2: return !cf && !zf;     // BHI
	case 0x3: return cf || zf;       // BLS
	case 0x4: return !cf;            // BCC, BHS
	case 0x5: return cf;             // BCS, BLO
	case 0x6: return !zf;            // BNE
	case 0x7: return zf;             // BEQ
	case 0x8: return !vf;            // BVC
	case 0x9: return vf;             // BVS
	case 0xA: return !nf;            // BPL
	case 0xB: return nf;             // BMI
	case 0xC: return nf == vf;       // BGE
	case 0xD: return nf != vf;       // BLT
	case 0xE: return !zf && nf == vf; // BGT
	default: return zf || nf != vf;  // BLE
	}
}

// The entire state as an interrupt stacks it on S at 8000: CC at 7FF4, A, B, DP, X, Y, U and PC last
static void entireStacked(const char* what, uint8_t cc, uint16_t pc) {
	check(at(what, "S"), cpu.s, 0x7FF4);
	check(at(what, "CC stacked"), bench.mem[0x7FF4], cc);
	check(at(what, "A stacked"), bench.mem[0x7FF5], 0x66);
	check(at(what, "B stacked"), bench.mem[0x7FF6], 0x55);
	check(at(what, "DP stacked"), bench.mem[0x7FF7], 0x44);
	check(at(what, "X stacked"), peek16(0x7FF8), 0x3333);
	check(at(what, "Y stacked"), peek16(0x7FFA), 0x2222);
	check(at(what, "U stacked"), peek16(0x7FFC), 0x1111);
	check(at(what, "PC stacked"), peek16(0x7FFE), pc);
}

// Registers to see stacked and restored: S 8000, U 1111, Y 2222, X 3333, DP 44, B 55, A 66, the vectors
// FFF2-FFFF at 5000, 5100, ... 5600 (SWI3, SWI2, FIRQ, IRQ, SWI, NMI, reset)
static void stackable(void) {
	cpu.s = 0x8000, cpu.u = 0x1111, cpu.y = 0x2222, cpu.x = 0x3333, cpu.dp = 0x44, cpu.b = 0x55, cpu.a = 0x66;
	for (uint16_t v = 0; v < 7; v++) {
		poke16((uint16_t) (0xFFF2 + v * 2), (uint16_t) (0x5000 + v * 0x100));
	}
}

// Table C-1's cycles and bytes for every opcode Motorola lists, page 1 then pages 2 and 3, by first opcode
// and how many opcodes in a row share them (bytes 0 for those that jump); the indexed forms with postbyte
// 84 (,X, no extra cycles), PSH and PUL with an empty postbyte. Then the opcodes Motorola calls unused,
// with the cycles the notes in m6809.inc give them.
static const struct {
	const char* name;
	uint16_t op;
	uint8_t count, cycles, bytes;
} tableC1[] = {
	{ "NEG <", 0x00, 1, 6, 2 }, { "COM <", 0x03, 1, 6, 2 }, { "LSR <", 0x04, 1, 6, 2 }, { "ROR <", 0x06, 1, 6, 2 },
	{ "ASR <", 0x07, 1, 6, 2 }, { "ASL <", 0x08, 1, 6, 2 }, { "ROL <", 0x09, 1, 6, 2 }, { "DEC <", 0x0A, 1, 6, 2 },
	{ "INC <", 0x0C, 1, 6, 2 }, { "TST <", 0x0D, 1, 6, 2 }, { "JMP <", 0x0E, 1, 3, 0 }, { "CLR <", 0x0F, 1, 6, 2 },
	{ "NOP", 0x12, 1, 2, 1 }, { "SYNC", 0x13, 1, 4, 1 }, { "LBRA", 0x16, 1, 5, 0 }, { "LBSR", 0x17, 1, 9, 0 },
	{ "DAA", 0x19, 1, 2, 1 }, { "ORCC", 0x1A, 1, 3, 2 }, { "ANDCC", 0x1C, 1, 3, 2 }, { "SEX", 0x1D, 1, 2, 1 },
	{ "EXG", 0x1E, 1, 8, 2 }, { "TFR", 0x1F, 1, 6, 2 }, { "Bcc", 0x20, 16, 3, 2 }, { "LEA", 0x30, 4, 4, 2 },
	{ "PSHS", 0x34, 1, 5, 2 }, { "PULS", 0x35, 1, 5, 2 }, { "PSHU", 0x36, 1, 5, 2 }, { "PULU", 0x37, 1, 5, 2 },
	{ "RTS", 0x39, 1, 5, 0 }, { "ABX", 0x3A, 1, 3, 1 }, { "RTI", 0x3B, 1, 6, 0 }, { "CWAI", 0x3C, 1, 20, 0 },
	{ "MUL", 0x3D, 1, 11, 1 }, { "SWI", 0x3F, 1, 19, 0 },
	{ "NEGA", 0x40, 1, 2, 1 }, { "COMA", 0x43, 1, 2, 1 }, { "LSRA", 0x44, 1, 2, 1 }, { "RORA", 0x46, 1, 2, 1 },
	{ "ASRA", 0x47, 1, 2, 1 }, { "ASLA", 0x48, 1, 2, 1 }, { "ROLA", 0x49, 1, 2, 1 }, { "DECA", 0x4A, 1, 2, 1 },
	{ "INCA", 0x4C, 1, 2, 1 }, { "TSTA", 0x4D, 1, 2, 1 }, { "CLRA", 0x4F, 1, 2, 1 },
	{ "NEGB", 0x50, 1, 2, 1 }, { "COMB", 0x53, 1, 2, 1 }, { "LSRB", 0x54, 1, 2, 1 }, { "RORB", 0x56, 1, 2, 1 },
	{ "ASRB", 0x57, 1, 2, 1 }, { "ASLB", 0x58, 1, 2, 1 }, { "ROLB", 0x59, 1, 2, 1 }, { "DECB", 0x5A, 1, 2, 1 },
	{ "INCB", 0x5C, 1, 2, 1 }, { "TSTB", 0x5D, 1, 2, 1 }, { "CLRB", 0x5F, 1, 2, 1 },
	{ "NEG ,X", 0x60, 1, 6, 2 }, { "COM ,X", 0x63, 1, 6, 2 }, { "LSR ,X", 0x64, 1, 6, 2 }, { "ROR ,X", 0x66, 1, 6, 2 },
	{ "ASR ,X", 0x67, 1, 6, 2 }, { "ASL ,X", 0x68, 1, 6, 2 }, { "ROL ,X", 0x69, 1, 6, 2 }, { "DEC ,X", 0x6A, 1, 6, 2 },
	{ "INC ,X", 0x6C, 1, 6, 2 }, { "TST ,X", 0x6D, 1, 6, 2 }, { "JMP ,X", 0x6E, 1, 3, 0 }, { "CLR ,X", 0x6F, 1, 6, 2 },
	{ "NEG >", 0x70, 1, 7, 3 }, { "COM >", 0x73, 1, 7, 3 }, { "LSR >", 0x74, 1, 7, 3 }, { "ROR >", 0x76, 1, 7, 3 },
	{ "ASR >", 0x77, 1, 7, 3 }, { "ASL >", 0x78, 1, 7, 3 }, { "ROL >", 0x79, 1, 7, 3 }, { "DEC >", 0x7A, 1, 7, 3 },
	{ "INC >", 0x7C, 1, 7, 3 }, { "TST >", 0x7D, 1, 7, 3 }, { "JMP >", 0x7E, 1, 4, 0 }, { "CLR >", 0x7F, 1, 7, 3 },
	{ "SUBA/CMPA/SBCA #", 0x80, 3, 2, 2 }, { "SUBD #", 0x83, 1, 4, 3 }, { "ANDA/BITA/LDA #", 0x84, 3, 2, 2 },
	{ "EORA/ADCA/ORA/ADDA #", 0x88, 4, 2, 2 }, { "CMPX #", 0x8C, 1, 4, 3 }, { "BSR", 0x8D, 1, 7, 0 },
	{ "LDX #", 0x8E, 1, 3, 3 },
	{ "A <", 0x90, 3, 4, 2 }, { "SUBD <", 0x93, 1, 6, 2 }, { "A <", 0x94, 8, 4, 2 }, { "CMPX <", 0x9C, 1, 6, 2 },
	{ "JSR <", 0x9D, 1, 7, 0 }, { "LDX/STX <", 0x9E, 2, 5, 2 },
	{ "A ,X", 0xA0, 3, 4, 2 }, { "SUBD ,X", 0xA3, 1, 6, 2 }, { "A ,X", 0xA4, 8, 4, 2 }, { "CMPX ,X", 0xAC, 1, 6, 2 },
	{ "JSR ,X", 0xAD, 1, 7, 0 }, { "LDX/STX ,X", 0xAE, 2, 5, 2 },
	{ "A >", 0xB0, 3, 5, 3 }, { "SUBD >", 0xB3, 1, 7, 3 }, { "A >", 0xB4, 8, 5, 3 }, { "CMPX >", 0xBC, 1, 7, 3 },
	{ "JSR >", 0xBD, 1, 8, 0 }, { "LDX/STX >", 0xBE, 2, 6, 3 },
	{ "SUBB/CMPB/SBCB #", 0xC0, 3, 2, 2 }, { "ADDD #", 0xC3, 1, 4, 3 }, { "ANDB/BITB/LDB #", 0xC4, 3, 2, 2 },
	{ "EORB/ADCB/ORB/ADDB #", 0xC8, 4, 2, 2 }, { "LDD #", 0xCC, 1, 3, 3 }, { "LDU #", 0xCE, 1, 3, 3 },
	{ "B <", 0xD0, 3, 4, 2 }, { "ADDD <", 0xD3, 1, 6, 2 }, { "B <", 0xD4, 8, 4, 2 }, { "LDD/STD/LDU/STU <", 0xDC, 4, 5, 2 },
	{ "B ,X", 0xE0, 3, 4, 2 }, { "ADDD ,X", 0xE3, 1, 6, 2 }, { "B ,X", 0xE4, 8, 4, 2 },
	{ "LDD/STD/LDU/STU ,X", 0xEC, 4, 5, 2 },
	{ "B >", 0xF0, 3, 5, 3 }, { "ADDD >", 0xF3, 1, 7, 3 }, { "B >", 0xF4, 8, 5, 3 }, { "LDD/STD/LDU/STU >", 0xFC, 4, 6, 3 },
	// Page 2: the long conditional branches 5, or 6 taken (from CC 0 those on even conditions are)
	{ "LBRN", 0x1021, 1, 5, 4 }, { "LBcc", 0x1022, 14, 5, 4 }, { "SWI2", 0x103F, 1, 20, 0 },
	{ "CMPD #", 0x1083, 1, 5, 4 }, { "CMPY #", 0x108C, 1, 5, 4 }, { "LDY #", 0x108E, 1, 4, 4 },
	{ "CMPD <", 0x1093, 1, 7, 3 }, { "CMPY <", 0x109C, 1, 7, 3 }, { "LDY/STY <", 0x109E, 2, 6, 3 },
	{ "CMPD ,X", 0x10A3, 1, 7, 3 }, { "CMPY ,X", 0x10AC, 1, 7, 3 }, { "LDY/STY ,X", 0x10AE, 2, 6, 3 },
	{ "CMPD >", 0x10B3, 1, 8, 4 }, { "CMPY >", 0x10BC, 1, 8, 4 }, { "LDY/STY >", 0x10BE, 2, 7, 4 },
	{ "LDS #", 0x10CE, 1, 4, 4 }, { "LDS/STS <", 0x10DE, 2, 6, 3 }, { "LDS/STS ,X", 0x10EE, 2, 6, 3 },
	{ "LDS/STS >", 0x10FE, 2, 7, 4 },
	// Page 3
	{ "SWI3", 0x113F, 1, 20, 0 }, { "CMPU #", 0x1183, 1, 5, 4 }, { "CMPS #", 0x118C, 1, 5, 4 },
	{ "CMPU <", 0x1193, 1, 7, 3 }, { "CMPS <", 0x119C, 1, 7, 3 }, { "CMPU ,X", 0x11A3, 1, 7, 3 },
	{ "CMPS ,X", 0x11AC, 1, 7, 3 }, { "CMPU >", 0x11B3, 1, 8, 4 }, { "CMPS >", 0x11BC, 1, 8, 4 },
	// The unused ones (see the notes in m6809.inc); the free-running mode's own Step is 1
	{ "x NEG <", 0x01, 1, 6, 2 }, { "x XNC <", 0x02, 1, 6, 2 }, { "x LSR <", 0x05, 1, 6, 2 }, { "x XDEC <", 0x0B, 1, 6, 2 },
	{ "x HCF", 0x14, 2, 1, 0 }, { "x 18", 0x18, 1, 2, 1 }, { "x NOP", 0x1B, 1, 2, 1 }, { "x ANDCC", 0x38, 1, 4, 2 },
	{ "x RES", 0x3E, 1, 19, 0 },
	{ "x NEGA", 0x41, 1, 2, 1 }, { "x XNCA", 0x42, 1, 2, 1 }, { "x LSRA", 0x45, 1, 2, 1 }, { "x XDECA", 0x4B, 1, 2, 1 },
	{ "x XCLRA", 0x4E, 1, 2, 1 },
	{ "x NEGB", 0x51, 1, 2, 1 }, { "x XNCB", 0x52, 1, 2, 1 }, { "x LSRB", 0x55, 1, 2, 1 }, { "x XDECB", 0x5B, 1, 2, 1 },
	{ "x XCLRB", 0x5E, 1, 2, 1 },
	{ "x NEG ,X", 0x61, 1, 6, 2 }, { "x XNC ,X", 0x62, 1, 6, 2 }, { "x LSR ,X", 0x65, 1, 6, 2 },
	{ "x XDEC ,X", 0x6B, 1, 6, 2 },
	{ "x NEG >", 0x71, 1, 7, 3 }, { "x XNC >", 0x72, 1, 7, 3 }, { "x LSR >", 0x75, 1, 7, 3 }, { "x XDEC >", 0x7B, 1, 7, 3 },
	{ "x STA #", 0x87, 1, 2, 2 }, { "x STX #", 0x8F, 1, 3, 3 }, { "x STB #", 0xC7, 1, 2, 2 }, { "x HCF", 0xCD, 1, 1, 0 },
	{ "x STU #", 0xCF, 1, 3, 3 },
	{ "x LBRA", 0x1020, 1, 6, 4 }, { "x SWI2", 0x103E, 1, 20, 0 }, { "x STY #", 0x108F, 1, 4, 4 },
	{ "x ADDD # (flags)", 0x10C3, 1, 5, 4 }, { "x ADDD < (flags)", 0x10D3, 1, 7, 3 }, { "x ADDD ,X (flags)", 0x10E3, 1, 7, 3 },
	{ "x ADDD > (flags)", 0x10F3, 1, 8, 4 }, { "x STS #", 0x10CF, 1, 4, 4 }, { "x FIRQ", 0x113E, 1, 20, 0 },
	{ "x ADDU # (flags)", 0x11C3, 1, 5, 4 }, { "x ADDU < (flags)", 0x11D3, 1, 7, 3 }, { "x ADDU ,X (flags)", 0x11E3, 1, 7, 3 },
	{ "x ADDU > (flags)", 0x11F3, 1, 8, 4 },
};

// Whether an opcode's operand is an indexed postbyte
static bool indexedForm(unsigned op) {
	unsigned const high = op & 0xF0;
	return high == 0x60 || high == 0xA0 || high == 0xE0 || (op >= 0x30 && op <= 0x33);
}

// Table 2's extra cycles for an indexed postbyte's bits 3-0, not indirect and indirect, and the bytes after
// the postbyte; the forms Motorola doesn't list (-1 here, or not allowed) have the notes' cycles
static const struct {
	int8_t plain, indirect, bytes;
} table2[16] = {
	{ 2, 5, 0 }, { 3, 6, 0 }, { 2, 5, 0 }, { 3, 6, 0 }, // ,R+ ([,R+] not allowed), ,R++, ,-R, ,--R
	{ 0, 3, 0 }, { 1, 4, 0 }, { 1, 4, 0 }, { -1, 2, 0 }, // ,R  B,R  A,R  (7)
	{ 1, 4, 1 }, { 4, 7, 2 }, { -1, 2, 0 }, { 4, 7, 0 }, // n,R (8-bit)  n,R (16-bit)  (A)  D,R
	{ 1, 4, 1 }, { 5, 8, 2 }, { -1, 2, 0 }, { 2, 5, 2 }, // n,PCR (8)  n,PCR (16)  (E)  [n] (non-indirect: notes)
};

// When an operand's bytes are on the bus: the first and second's cycles (0 for none), by the data book's
// cycle-by-cycle table. A dead cycle follows the operand of a 16-bit add, subtract or compare; a
// read-modify-write has one between its read and its write; TST has two after its read
static void accessTimes(void) {
	static const struct {
		const char* name;
		uint8_t code[4];
		int cycles, first, second;
	} t[] = {
		{ "LDA <", { 0x96, 0x10 }, 4, 4, 0 }, { "STA <", { 0x97, 0x10 }, 4, 4, 0 }, { "STB >", { 0xF7, 0x20, 0x10 }, 5, 5, 0 },
		{ "LDB ,X", { 0xE6, 0x84 }, 4, 4, 0 }, { "STA ,X+", { 0xA7, 0x80 }, 6, 6, 0 }, { "ADDA 5,X", { 0xAB, 0x05 }, 5, 5, 0 },
		{ "LDD <", { 0xDC, 0x10 }, 5, 4, 5 }, { "STD <", { 0xDD, 0x10 }, 5, 4, 5 }, { "STX >", { 0xBF, 0x20, 0x10 }, 6, 5, 6 },
		{ "STU ,X++", { 0xEF, 0x81 }, 8, 7, 8 }, { "STY <", { 0x10, 0x9F, 0x10 }, 6, 5, 6 }, { "LDS >", { 0x10, 0xFE, 0x20, 0x10 }, 7, 6, 7 },
		{ "SUBD <", { 0x93, 0x10 }, 6, 4, 5 }, { "ADDD >", { 0xF3, 0x20, 0x10 }, 7, 5, 6 }, { "CMPX ,X", { 0xAC, 0x84 }, 6, 4, 5 },
		{ "CMPY <", { 0x10, 0x9C, 0x10 }, 7, 5, 6 }, { "CMPU >", { 0x11, 0xB3, 0x20, 0x10 }, 8, 6, 7 },
		{ "CLR <", { 0x0F, 0x10 }, 6, 4, 6 }, { "DEC <", { 0x0A, 0x10 }, 6, 4, 6 }, { "INC >", { 0x7C, 0x20, 0x10 }, 7, 5, 7 },
		{ "COM ,X+", { 0x63, 0x80 }, 8, 6, 8 }, { "TST <", { 0x0D, 0x10 }, 6, 4, 0 }, { "TST >", { 0x7D, 0x20, 0x10 }, 7, 5, 0 },
		{ "TST ,X", { 0x6D, 0x84 }, 6, 4, 0 }, { "LDA #", { 0x86, 0x10 }, 2, 0, 0 }, { "JSR <", { 0x9D, 0x10 }, 7, 0, 0 },
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		load(0x1000, t[i].code, sizeof(t[i].code));
		cpu.x = 0x3000;
		cpu.s = 0x4000;
		check(at(t[i].name, "cycles"), step(), t[i].cycles);
		check(at(t[i].name, "accesses"), bench.timed, (t[i].first != 0) + (t[i].second != 0));
		check(at(t[i].name, "first byte"), bench.times[0], t[i].first);
		check(at(t[i].name, "second byte"), bench.times[1], t[i].second);
	}
}

int main(void) {
	accessTimes();
	// The 8-bit arithmetic, logical and load instructions in their four forms, on A and on B. ADD and ADC
	// set H from bit 3's carry, V when two inputs of one sign give the other, C from bit 7's carry.
	alu8("ADD", 0x8B, 0x7C, 0x40, 0x00, 0xBC, N | V);
	alu8("ADD", 0x8B, 0x08, 0x08, 0x00, 0x10, H);
	alu8("ADD", 0x8B, 0xFF, 0x01, 0x00, 0x00, H | Z | C);
	alu8("ADD", 0x8B, 0x80, 0x80, 0x00, 0x00, Z | V | C);
	alu8("ADD", 0x8B, 0x00, 0x00, 0xFF, 0x00, E | F | I | Z); // C not added; E, F and I kept
	alu8("ADC", 0x89, 0x0E, 0x01, C, 0x10, H);
	alu8("ADC", 0x89, 0xFF, 0x00, C, 0x00, H | Z | C);
	alu8("ADC", 0x89, 0x7F, 0x00, C, 0x80, H | N | V);
	alu8("ADC", 0x89, 0x10, 0x20, 0x00, 0x30, 0x00);
	// SUB, SBC and CMP: C the borrow, V for operands of different signs whose result has the second's; H
	// (undefined) left
	alu8("SUB", 0x80, 0x42, 0x15, H, 0x2D, H);
	alu8("SUB", 0x80, 0x00, 0x01, 0x00, 0xFF, N | C);
	alu8("SUB", 0x80, 0x80, 0x01, 0x00, 0x7F, V);
	alu8("SUB", 0x80, 0x7F, 0xFF, 0x00, 0x80, N | V | C);
	alu8("SUB", 0x80, 0x05, 0x05, N | V | C, 0x00, Z);
	alu8("SBC", 0x82, 0x10, 0x01, C, 0x0E, 0x00);
	alu8("SBC", 0x82, 0x00, 0x00, C, 0xFF, N | C);
	alu8("SBC", 0x82, 0x80, 0x00, C, 0x7F, V);
	alu8("SBC", 0x82, 0x10, 0x01, 0x00, 0x0F, 0x00);
	alu8("CMP", 0x81, 0x10, 0x20, 0x00, -1, N | C);
	alu8("CMP", 0x81, 0x20, 0x20, C, -1, Z);
	alu8("CMP", 0x81, 0x80, 0x01, 0x00, -1, V);
	alu8("CMP", 0x81, 0x01, 0x80, H, -1, H | N | V | C);
	// AND, BIT, LD, EOR and OR: N and Z, V cleared, C and H left
	alu8("AND", 0x84, 0xF0, 0x0F, H | V | C, 0x00, H | Z | C);
	alu8("AND", 0x84, 0xF3, 0x8F, 0x00, 0x83, N);
	alu8("BIT", 0x85, 0x80, 0x80, 0x00, -1, N);
	alu8("BIT", 0x85, 0x01, 0x02, V, -1, Z);
	alu8("LD", 0x86, 0x55, 0x00, N | Z | V | C, 0x00, Z | C);
	alu8("LD", 0x86, 0x00, 0x80, 0x00, 0x80, N);
	alu8("EOR", 0x88, 0x5A, 0x5A, V, 0x00, Z);
	alu8("EOR", 0x88, 0x01, 0x81, 0x00, 0x80, N);
	alu8("OR", 0x8A, 0x40, 0x01, V, 0x41, 0x00);
	alu8("OR", 0x8A, 0x40, 0x80, C, 0xC0, N | C);

	// The 16-bit ones: ADDD and SUBD (H left), the compares, the loads
	alu16("ADDD", 0, 0xC3, 4, RD, 0x7FFF, 0x0001, 0x00, 0x8000, N | V);
	alu16("ADDD", 0, 0xC3, 4, RD, 0xFFFF, 0x0001, H, 0x0000, H | Z | C);
	alu16("ADDD", 0, 0xC3, 4, RD, 0x1200, 0x0034, N | Z | V | C, 0x1234, 0x00);
	alu16("ADDD", 0, 0xC3, 4, RD, 0x00FF, 0x0001, 0x00, 0x0100, 0x00); // the carry between the bytes
	alu16("SUBD", 0, 0x83, 4, RD, 0x0000, 0x0001, 0x00, 0xFFFF, N | C);
	alu16("SUBD", 0, 0x83, 4, RD, 0x8000, 0x0001, H, 0x7FFF, H | V);
	alu16("SUBD", 0, 0x83, 4, RD, 0x1234, 0x1234, N | C, 0x0000, Z);
	alu16("SUBD", 0, 0x83, 4, RD, 0x0100, 0x0001, 0x00, 0x00FF, 0x00);
	alu16("CMPX", 0, 0x8C, 4, RX, 0x1000, 0x2000, 0x00, -1, N | C);
	alu16("CMPX", 0, 0x8C, 4, RX, 0x2000, 0x2000, 0x00, -1, Z);
	alu16("CMPD", 0x10, 0x83, 5, RD, 0x8000, 0x0001, 0x00, -1, V);
	alu16("CMPY", 0x10, 0x8C, 5, RY, 0x4000, 0x4000, C, -1, Z);
	alu16("CMPU", 0x11, 0x83, 5, RU, 0x0001, 0xFFFF, 0x00, -1, C);
	alu16("CMPS", 0x11, 0x8C, 5, RS, 0x7FFF, 0x8000, 0x00, -1, N | V | C);
	alu16("LDD", 0, 0xCC, 3, RD, 0x5555, 0x8000, V | C, 0x8000, N | C);
	alu16("LDD", 0, 0xCC, 3, RD, 0x5555, 0x0000, 0x00, 0x0000, Z);
	alu16("LDX", 0, 0x8E, 3, RX, 0x5555, 0x7FFF, N | Z | V, 0x7FFF, 0x00);
	alu16("LDU", 0, 0xCE, 3, RU, 0x5555, 0xFFFF, 0x00, 0xFFFF, N);
	alu16("LDY", 0x10, 0x8E, 4, RY, 0x5555, 0x0000, V, 0x0000, Z);
	alu16("LDS", 0x10, 0xCE, 4, RS, 0x5555, 0x8001, H, 0x8001, H | N);

	// The stores: N and Z from the value, V cleared, C left
	store("STA", 0, 0x87, 4, RA, 0x80, V | C, N | C);
	store("STB", 0, 0xC7, 4, RB, 0x00, N | V, Z);
	store("STD", 0, 0xCD, 5, RD, 0x8001, 0x00, N);
	store("STX", 0, 0x8F, 5, RX, 0x0000, C, Z | C);
	store("STU", 0, 0xCF, 5, RU, 0x7FFF, V, 0x00);
	store("STY", 0x10, 0x8F, 6, RY, 0xFFFF, 0x00, N);
	store("STS", 0x10, 0xCF, 6, RS, 0x1234, Z | V, 0x00);

	// The read-modify-write instructions on A, B and memory (Appendix A)
	modify("NEG", 0x00, 0x01, 0x00, 0xFF, N | C);
	modify("NEG", 0x00, 0x80, 0x00, 0x80, N | V | C);
	modify("NEG", 0x00, 0x00, C, 0x00, Z);
	modify("NEG", 0x00, 0x7F, H, 0x81, H | N | C);
	modify("COM", 0x03, 0x0F, V, 0xF0, N | C);
	modify("COM", 0x03, 0xFF, 0x00, 0x00, Z | C);
	modify("LSR", 0x04, 0x81, N, 0x40, C);
	modify("LSR", 0x04, 0x01, 0x00, 0x00, Z | C);
	modify("LSR", 0x04, 0x02, V | C, 0x01, V);
	modify("ROR", 0x06, 0x01, C, 0x80, N | C);
	modify("ROR", 0x06, 0x02, V, 0x01, V);
	modify("ROR", 0x06, 0x01, 0x00, 0x00, Z | C);
	modify("ASR", 0x07, 0x81, 0x00, 0xC0, N | C);
	modify("ASR", 0x07, 0x01, V, 0x00, V | Z | C);
	modify("ASR", 0x07, 0x40, H | C, 0x20, H);
	modify("ASL", 0x08, 0x40, 0x00, 0x80, N | V);
	modify("ASL", 0x08, 0x80, 0x00, 0x00, Z | V | C);
	modify("ASL", 0x08, 0xC0, 0x00, 0x80, N | C);
	modify("ASL", 0x08, 0x01, H | V | C, 0x02, H);
	modify("ROL", 0x09, 0x40, C, 0x81, N | V);
	modify("ROL", 0x09, 0x80, 0x00, 0x00, Z | V | C);
	modify("ROL", 0x09, 0x7F, C, 0xFF, N | V);
	modify("DEC", 0x0A, 0x80, C, 0x7F, V | C);
	modify("DEC", 0x0A, 0x01, 0x00, 0x00, Z);
	modify("DEC", 0x0A, 0x00, V, 0xFF, N);
	modify("INC", 0x0C, 0x7F, 0x00, 0x80, N | V);
	modify("INC", 0x0C, 0xFF, V | C, 0x00, Z | C);
	modify("TST", 0x0D, 0x80, V | C, -1, N | C);
	modify("TST", 0x0D, 0x00, 0x00, -1, Z);
	modify("CLR", 0x0F, 0x55, N | V | C, 0x00, Z);
	modify("CLR", 0x0F, 0xAA, E | F | H | I, 0x00, E | F | H | I | Z);

	// Every indexed postbyte form (Figure 15, Table 2): LEAX, or LEAY for the forms on X, with X 1000, Y
	// 2000, U 3000, S 4000, A F0, B 05 at 6000. The address, the register stepped, the cycles (LEA's 4 and
	// Table 2's) and the length. Indirect forms read their address at the one formed.
	{
		static const struct {
			const char* name;
			uint8_t post, b1, b2, length;
			int cycles;
			uint16_t via, want;
			int reg;
			uint16_t regWant;
		} forms[] = {
			{ "0,X (5-bit)", 0x00, 0, 0, 2, 5, 0, 0x1000, -1, 0 },
			{ "15,X", 0x0F, 0, 0, 2, 5, 0, 0x100F, -1, 0 },
			{ "-16,X", 0x10, 0, 0, 2, 5, 0, 0x0FF0, -1, 0 },
			{ "-1,X", 0x1F, 0, 0, 2, 5, 0, 0x0FFF, -1, 0 },
			{ "15,Y", 0x2F, 0, 0, 2, 5, 0, 0x200F, -1, 0 },
			{ "-16,U", 0x50, 0, 0, 2, 5, 0, 0x2FF0, -1, 0 },
			{ "1,S", 0x61, 0, 0, 2, 5, 0, 0x4001, -1, 0 },
			{ ",X+", 0x80, 0, 0, 2, 6, 0, 0x1000, RX, 0x1001 },
			{ ",Y++", 0xA1, 0, 0, 2, 7, 0, 0x2000, RY, 0x2002 },
			{ ",-U", 0xC2, 0, 0, 2, 6, 0, 0x2FFF, RU, 0x2FFF },
			{ ",--S", 0xE3, 0, 0, 2, 7, 0, 0x3FFE, RS, 0x3FFE },
			{ ",X", 0x84, 0, 0, 2, 4, 0, 0x1000, -1, 0 },
			{ ",S", 0xE4, 0, 0, 2, 4, 0, 0x4000, -1, 0 },
			{ "B,Y", 0xA5, 0, 0, 2, 5, 0, 0x2005, -1, 0 },
			{ "A,U (negative)", 0xC6, 0, 0, 2, 5, 0, 0x2FF0, -1, 0 },
			{ "-128,S", 0xE8, 0x80, 0, 3, 5, 0, 0x3F80, -1, 0 },
			{ "127,X", 0x88, 0x7F, 0, 3, 5, 0, 0x107F, -1, 0 },
			{ "-32768,X", 0x89, 0x80, 0x00, 4, 8, 0, 0x9000, -1, 0 },
			{ "D,Y (wraps)", 0xAB, 0, 0, 2, 8, 0, 0x1005, -1, 0 },
			{ "16,PCR", 0x8C, 0x10, 0, 3, 5, 0, 0x6013, -1, 0 },
			{ "-3,PCR (RR ignored)", 0xEC, 0xFD, 0, 3, 5, 0, 0x6000, -1, 0 },
			{ "-256,PCR (16-bit)", 0x8D, 0xFF, 0x00, 4, 9, 0, 0x5F04, -1, 0 },
			{ "[,X]", 0x94, 0, 0, 2, 7, 0x1000, 0x1234, -1, 0 },
			{ "[,Y++]", 0xB1, 0, 0, 2, 10, 0x2000, 0x2345, RY, 0x2002 },
			{ "[,--S]", 0xF3, 0, 0, 2, 10, 0x3FFE, 0x3456, RS, 0x3FFE },
			{ "[B,X]", 0x95, 0, 0, 2, 8, 0x1005, 0x4567, -1, 0 },
			{ "[A,Y]", 0xB6, 0, 0, 2, 8, 0x1FF0, 0x5678, -1, 0 },
			{ "[127,U]", 0xD8, 0x7F, 0, 3, 8, 0x307F, 0x6789, -1, 0 },
			{ "[256,X]", 0x99, 0x01, 0x00, 4, 11, 0x1100, 0x789A, -1, 0 },
			{ "[D,S]", 0xFB, 0, 0, 2, 11, 0x3005, 0x89AB, -1, 0 },
			{ "[32,PCR]", 0x9C, 0x20, 0, 3, 8, 0x6023, 0x9ABC, -1, 0 },
			{ "[4096,PCR]", 0x9D, 0x10, 0x00, 4, 12, 0x7004, 0xABCD, -1, 0 },
			{ "[n]", 0x9F, 0x55, 0x55, 4, 9, 0x5555, 0xBCDE, -1, 0 },
		};
		for (unsigned i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) {
			char what[64];
			snprintf(what, sizeof(what), "indexed %s (%02X)", forms[i].name, forms[i].post);
			bool const onX = (forms[i].post & 0x60) == 0;
			PROGRAM(0x6000, onX ? 0x31 : 0x30, forms[i].post, forms[i].b1, forms[i].b2);
			cpu.x = 0x1000, cpu.y = 0x2000, cpu.u = 0x3000, cpu.s = 0x4000, cpu.a = 0xF0, cpu.b = 0x05;
			if (forms[i].via) {
				poke16(forms[i].via, forms[i].want);
			}
			check(at(what, "cycles"), step(), forms[i].cycles);
			check(at(what, "address"), onX ? cpu.y : cpu.x, forms[i].want);
			if (forms[i].reg >= 0) {
				check(at(what, "register stepped"), get(forms[i].reg), forms[i].regWant);
			}
			check(at(what, "PC"), cpu.pc, 0x6000 + forms[i].length);
		}
		// Wrapping round the 16 bits, and the same addresses read by LDA and written by STA
		PROGRAM(0x6000, 0x30, 0x80, 0x30, 0x1F, 0xA6, 0x80, 0xA7, 0xE2);
		cpu.x = 0xFFFF;
		bench.mem[0xFFFF] = 0x42;
		step();
		check("LEAX ,X+ leaves X (Appendix A)", cpu.x, 0xFFFF);
		step();
		check("LEAX -1,X from FFFF", cpu.x, 0xFFFE);
		cpu.x = 0xFFFF;
		check("LDA ,X+ cycles", step(), 6);
		check("LDA ,X+ reads at X", cpu.a, 0x42);
		check("LDA ,X+ steps X over FFFF", cpu.x, 0x0000);
		cpu.s = 0x0001;
		check("STA ,-S cycles", step(), 6);
		check("STA ,-S writes below", bench.mem[0x0000], 0x42);
		check("STA ,-S steps S", cpu.s, 0x0000);
		// STX ,X++ (the data sheet's example): the address formed, X stepped, then the new X stored there
		PROGRAM(0x6000, 0xAF, 0x81);
		check("STX ,X++ cycles", step(), 8);
		check("STX ,X++ stores the stepped X", peek16(0x0000), 0x0002);
		check("STX ,X++ steps X", cpu.x, 0x0002);
		// LEAX ,-X does step X; LDD [,X] reads two bytes through the pointer
		PROGRAM(0x6000, 0x30, 0x82, 0xEC, 0x94);
		cpu.x = 0x0101;
		poke16(0x0100, 0x0200);
		poke16(0x0200, 0xBEEF);
		step();
		check("LEAX ,-X", cpu.x, 0x0100);
		check("LDD [,X] cycles", step(), 8);
		check("LDD [,X]", regD(), 0xBEEF);
		// A 16-bit operand at FFFF takes its low byte from 0000
		PROGRAM(0x6000, 0xFC, 0xFF, 0xFF);
		bench.mem[0xFFFF] = 0x12;
		bench.mem[0x0000] = 0x34;
		step();
		check("LDD >FFFF wraps", regD(), 0x1234);
		// Every postbyte's cycles and length against Table 2, with LDA (4 and 2 before the postbyte's)
		for (unsigned post = 0; post < 256; post++) {
			char what[64];
			snprintf(what, sizeof(what), "LDA indexed postbyte %02X", post);
			PROGRAM(0x6000, 0xA6, (uint8_t) post, 0x00, 0x00);
			cpu.x = 0x1000, cpu.y = 0x2000, cpu.u = 0x3000, cpu.s = 0x4000;
			int cycles = 4, length = 2;
			if (post & 0x80) {
				cycles += (post & 0x10) ? table2[post & 15].indirect : table2[post & 15].plain;
				length += table2[post & 15].bytes;
			} else {
				cycles += 1;
			}
			check(at(what, "cycles"), step(), cycles);
			check(at(what, "PC"), cpu.pc, 0x6000 + length);
		}
	}

	// The branches: every condition from every combination of N, Z, V and C, short (3 cycles) and long
	// (page 2: 5, 6 taken; 10 20, a long branch always, is one of the notes' unused ones)
	for (unsigned n = 0; n < 16; n++) {
		for (unsigned cc = 0; cc < 16; cc++) {
			char what[64];
			snprintf(what, sizeof(what), "branch %02X with NZVC %X", 0x20 + n, cc);
			int const t = taken(n, cc);
			PROGRAM(0x0800, (uint8_t) (0x20 + n), 0x10);
			cpu.cc = (uint8_t) (cc | 0xF0);
			check(at(what, "cycles"), step(), 3);
			check(at(what, "PC"), cpu.pc, t ? 0x0812 : 0x0802);
			check(at(what, "CC kept"), cpu.cc, cc | 0xF0);
			snprintf(what, sizeof(what), "long branch 10 %02X with NZVC %X", 0x20 + n, cc);
			PROGRAM(0x0800, 0x10, (uint8_t) (0x20 + n), 0x01, 0x00);
			cpu.cc = (uint8_t) cc;
			check(at(what, "cycles"), step(), 5 + t);
			check(at(what, "PC"), cpu.pc, t ? 0x0904 : 0x0804);
		}
	}
	{
		PROGRAM(0x0800, 0x20, 0xFE);
		step();
		check("BRA -2 to itself", cpu.pc, 0x0800);
		PROGRAM(0x0800, 0x20, 0x80);
		step();
		check("BRA -128", cpu.pc, 0x0782);
		PROGRAM(0x0800, 0x20, 0x7F);
		step();
		check("BRA +127", cpu.pc, 0x0881);
		PROGRAM(0xFFF0, 0x20, 0x10);
		step();
		check("BRA over FFFF", cpu.pc, 0x0002);
		PROGRAM(0x0800, 0x16, 0x80, 0x00);
		check("LBRA cycles", step(), 5);
		check("LBRA +8000", cpu.pc, 0x8803);
		PROGRAM(0x0800, 0x16, 0xFF, 0xFD);
		step();
		check("LBRA -3 to itself", cpu.pc, 0x0800);
		PROGRAM(0x0800, 0x10, 0x26, 0xFF, 0xFC);
		cpu.cc = 0;
		step();
		check("LBNE -4 to itself", cpu.pc, 0x0800);
		// BSR, LBSR and JSR push the return address, low byte at the higher address; RTS pulls it
		PROGRAM(0x0800, 0x8D, 0x10);
		cpu.s = 0x8000;
		check("BSR cycles", step(), 7);
		check("BSR PC", cpu.pc, 0x0812);
		check("BSR S", cpu.s, 0x7FFE);
		check("BSR return address", peek16(0x7FFE), 0x0802);
		PROGRAM(0x0800, 0x17, 0x01, 0x00);
		cpu.s = 0x8000;
		check("LBSR cycles", step(), 9);
		check("LBSR PC", cpu.pc, 0x0903);
		check("LBSR return address", peek16(0x7FFE), 0x0803);
		PROGRAM(0x0800, 0x9D, 0x34, 0xAD, 0x84, 0xBD, 0x12, 0x34);
		POKE(0x1234, 0x39);
		cpu.s = 0x8000, cpu.dp = 0x12, cpu.x = 0x1234;
		check("JSR < cycles", step(), 7);
		check("JSR < PC", cpu.pc, 0x1234);
		check("JSR < return address", peek16(0x7FFE), 0x0802);
		check("RTS cycles", step(), 5);
		check("RTS PC", cpu.pc, 0x0802);
		check("RTS S", cpu.s, 0x8000);
		check("JSR ,X cycles", step(), 7);
		check("JSR ,X PC", cpu.pc, 0x1234);
		step();
		check("JSR > cycles", step(), 8);
		check("JSR > return address", peek16(0x7FFE), 0x0807);
		step();
		check("RTS back after JSR >", cpu.pc, 0x0807);
		// JMP in its three forms
		PROGRAM(0x0800, 0x0E, 0x56);
		cpu.dp = 0x34;
		check("JMP < cycles", step(), 3);
		check("JMP <", cpu.pc, 0x3456);
		PROGRAM(0x0800, 0x6E, 0xA8, 0x10);
		cpu.y = 0x2000;
		check("JMP 16,Y cycles", step(), 4);
		check("JMP 16,Y", cpu.pc, 0x2010);
		PROGRAM(0x0800, 0x7E, 0xAB, 0xCD);
		check("JMP > cycles", step(), 4);
		check("JMP >", cpu.pc, 0xABCD);
	}

	// TFR and EXG between registers of one size, CC and PC among them
	{
		PROGRAM(0x0400, 0x1F, 0x89, 0x1F, 0x12, 0x1F, 0x01, 0x1F, 0x30, 0x1F, 0x8A, 0x1F, 0xA9, 0x1F, 0xB8, 0x1F, 0x8B,
			0x1F, 0x51, 0x1F, 0x25);
		cpu.a = 0x81, cpu.x = 0x1234, cpu.u = 0xBEEF, cpu.dp = 0x7E;
		check("TFR cycles", step(), 6);
		check("TFR A,B", cpu.b, 0x81);
		check("TFR A,B leaves A", cpu.a, 0x81);
		step();
		check("TFR X,Y", cpu.y, 0x1234);
		step();
		check("TFR D,X", cpu.x, 0x8181);
		step();
		check("TFR U,D", regD(), 0xBEEF);
		cpu.a = 0x0F;
		step();
		check("TFR A,CC", cpu.cc, 0x0F);
		cpu.cc = 0x2A;
		step();
		check("TFR CC,B", cpu.b, 0x2A);
		step();
		check("TFR DP,A", cpu.a, 0x7E);
		cpu.a = 0x99;
		step();
		check("TFR A,DP", cpu.dp, 0x99);
		step();
		check("TFR PC,X: the address after it", cpu.x, 0x0412);
		cpu.y = 0x2000;
		step();
		check("TFR Y,PC jumps", cpu.pc, 0x2000);
		PROGRAM(0x0400, 0x1E, 0x89, 0x1E, 0x12, 0x1E, 0x03, 0x1E, 0x8A, 0x1E, 0xB9, 0x1E, 0x15);
		cpu.a = 0x11, cpu.b = 0x22, cpu.x = 0x3333, cpu.y = 0x4444, cpu.u = 0x5555, cpu.cc = 0x05, cpu.dp = 0x66;
		check("EXG cycles", step(), 8);
		check("EXG A,B: A", cpu.a, 0x22);
		check("EXG A,B: B", cpu.b, 0x11);
		step();
		check("EXG X,Y: X", cpu.x, 0x4444);
		check("EXG X,Y: Y", cpu.y, 0x3333);
		step();
		check("EXG D,U: D", regD(), 0x5555);
		check("EXG D,U: U", cpu.u, 0x2211);
		step();
		check("EXG A,CC: A", cpu.a, 0x05);
		check("EXG A,CC: CC", cpu.cc, 0x55);
		step();
		check("EXG DP,B: DP", cpu.dp, 0x55);
		check("EXG DP,B: B", cpu.b, 0x66);
		step();
		check("EXG X,PC: PC", cpu.pc, 0x4444);
		check("EXG X,PC: X", cpu.x, 0x040C);
		// Between sizes and with the undefined codes (see the notes): an 8-bit register into a 16-bit one
		// FF high, CC and DP doubled for TFR and for EXG naming the 8-bit one first; the low byte the other
		// way; the undefined codes read FFFF and take nothing
		PROGRAM(0x0400, 0x1F, 0x81, 0x1F, 0x18, 0x1F, 0xA2, 0x1F, 0xB3, 0x1F, 0x90, 0x1F, 0x61, 0x1F, 0x16, 0x1F, 0xC8);
		cpu.a = 0x12, cpu.b = 0x34, cpu.x = 0x5678, cpu.cc = 0x0A, cpu.dp = 0xC3;
		step();
		check("TFR A,X", cpu.x, 0xFF12);
		cpu.x = 0x5678;
		step();
		check("TFR X,A", cpu.a, 0x78);
		step();
		check("TFR CC,Y", cpu.y, 0x0A0A);
		step();
		check("TFR DP,U", cpu.u, 0xC3C3);
		step();
		check("TFR B,D", regD(), 0xFF34);
		step();
		check("TFR 6,X", cpu.x, 0xFFFF);
		uint16_t const pc = cpu.pc;
		struct M6809 before;
		memcpy(&before, &cpu, sizeof(cpu));
		step();
		check("TFR X,6 changes nothing but PC", cpu.pc, pc + 2);
		before.pc = cpu.pc;
		check("TFR X,6 changes nothing", memcmp(&before, &cpu, sizeof(cpu)), 0);
		step();
		check("TFR C,A", cpu.a, 0xFF);
		PROGRAM(0x0400, 0x1E, 0x81, 0x1E, 0x18, 0x1E, 0xA1, 0x1E, 0x1A);
		cpu.a = 0x12, cpu.x = 0x5678;
		step();
		check("EXG A,X: X", cpu.x, 0xFF12);
		check("EXG A,X: A", cpu.a, 0x78);
		cpu.a = 0x12, cpu.x = 0x5678;
		step();
		check("EXG X,A: X", cpu.x, 0xFF12);
		check("EXG X,A: A", cpu.a, 0x78);
		cpu.cc = 0x0A, cpu.x = 0x5678;
		step();
		check("EXG CC,X: X", cpu.x, 0x0A0A);
		check("EXG CC,X: CC", cpu.cc, 0x78);
		cpu.cc = 0x0A, cpu.x = 0x5678;
		step();
		check("EXG X,CC: X", cpu.x, 0xFF0A);
		check("EXG X,CC: CC", cpu.cc, 0x78);
	}

	// PSHS and PSHU, PULS and PULU: PC first (at the highest address), the other stack's pointer, Y, X, DP,
	// B, A and CC last; 5 cycles and one a byte; pulls the other way
	{
		PROGRAM(0x0400, 0x34, 0xFF, 0x35, 0xFF);
		stackable();
		cpu.cc = 0x0F;
		check("PSHS all cycles", step(), 17);
		entireStacked("PSHS all", 0x0F, 0x0402);
		cpu.u = cpu.y = cpu.x = 0, cpu.dp = cpu.a = cpu.b = cpu.cc = 0;
		check("PULS all cycles", step(), 17);
		check("PULS all S", cpu.s, 0x8000);
		check("PULS CC", cpu.cc, 0x0F);
		check("PULS A", cpu.a, 0x66);
		check("PULS B", cpu.b, 0x55);
		check("PULS DP", cpu.dp, 0x44);
		check("PULS X", cpu.x, 0x3333);
		check("PULS Y", cpu.y, 0x2222);
		check("PULS U", cpu.u, 0x1111);
		check("PULS PC", cpu.pc, 0x0402);
		PROGRAM(0x0400, 0x34, 0x06, 0x36, 0x50, 0x37, 0x06, 0x37, 0x40);
		cpu.s = 0x8000, cpu.u = 0x9000, cpu.a = 0xAA, cpu.b = 0xBB, cpu.x = 0x1234;
		check("PSHS A,B cycles", step(), 7);
		check("PSHS A,B: A lower", bench.mem[0x7FFE], 0xAA);
		check("PSHS A,B: B above", bench.mem[0x7FFF], 0xBB);
		check("PSHS A,B S", cpu.s, 0x7FFE);
		check("PSHU S,X cycles", step(), 9);
		check("PSHU S,X: S higher", peek16(0x8FFE), 0x7FFE);
		check("PSHU S,X: X lower", peek16(0x8FFC), 0x1234);
		check("PSHU S,X U", cpu.u, 0x8FFC);
		POKE(0x8FFC, 0x01, 0x02);
		check("PULU A,B cycles", step(), 7);
		check("PULU A", cpu.a, 0x01);
		check("PULU B", cpu.b, 0x02);
		check("PULU S cycles", step(), 7);
		check("PULU S", cpu.s, 0x7FFE);
		check("PULU U", cpu.u, 0x9000);
		PROGRAM(0x0400, 0x35, 0x80);
		cpu.s = 0x7FFE;
		poke16(0x7FFE, 0x4321);
		check("PULS PC cycles", step(), 7);
		check("PULS PC jumps", cpu.pc, 0x4321);
	}

	// DAA: 6 added to each digit over 9, the low one when H is set (see the notes), the high one when C is
	// set or a 6 added below carries into a 9; C kept or set by the carry, N and Z, V cleared, H left
	{
		static const struct {
			uint8_t a, cc, want, wantCc;
		} daa[] = {
			{ 0x11, H, 0x17, H },             // 09 + 08
			{ 0x9A, 0x00, 0x00, Z | C },
			{ 0x15, C, 0x75, C },
			{ 0xA0, 0x00, 0x00, Z | C },
			{ 0x99, V, 0x99, N },
			{ 0x0F, 0x00, 0x15, 0x00 },
			{ 0x11, C, 0x71, C },             // C, not H, set: the low digit isn't corrected
			{ 0x8B, 0x00, 0x91, N },
			{ 0xF3, H | C, 0x59, H | C },
		};
		for (unsigned i = 0; i < sizeof(daa) / sizeof(daa[0]); i++) {
			char what[48];
			snprintf(what, sizeof(what), "DAA %02X cc %02X", daa[i].a, daa[i].cc);
			PROGRAM(0x0400, 0x19);
			cpu.a = daa[i].a, cpu.cc = daa[i].cc;
			check(at(what, "cycles"), step(), 2);
			check(at(what, "A"), cpu.a, daa[i].want);
			check(at(what, "CC"), cpu.cc, daa[i].wantCc);
		}
		PROGRAM(0x0400, 0x8B, 0x38, 0x19, 0x89, 0x99, 0x19);
		cpu.a = 0x45;
		step();
		step();
		check("ADDA then DAA: 45 + 38", cpu.a, 0x83);
		step();
		step();
		check("ADCA then DAA: 83 + 99", cpu.a, 0x82);
		check("ADCA then DAA: the carry", cpu.cc & C, C);
	}
	// MUL: A times B unsigned into D, Z from the 16 bits, C from bit 7; N and V left
	{
		static const struct {
			uint8_t a, b, cc;
			uint16_t want;
			uint8_t wantCc;
		} mul[] = {
			{ 0x0C, 0x64, 0x00, 0x04B0, C },
			{ 0x00, 0x55, N | V | C, 0x0000, N | V | Z },
			{ 0xFF, 0xFF, Z, 0xFE01, 0x00 },
			{ 0x10, 0x08, 0x00, 0x0080, C },
		};
		for (unsigned i = 0; i < sizeof(mul) / sizeof(mul[0]); i++) {
			char what[48];
			snprintf(what, sizeof(what), "MUL %02X,%02X", mul[i].a, mul[i].b);
			PROGRAM(0x0400, 0x3D);
			cpu.a = mul[i].a, cpu.b = mul[i].b, cpu.cc = mul[i].cc;
			check(at(what, "cycles"), step(), 11);
			check(at(what, "D"), regD(), mul[i].want);
			check(at(what, "CC"), cpu.cc, mul[i].wantCc);
		}
	}
	// SEX: B's sign through A; N and Z, V left (Appendix A)
	{
		PROGRAM(0x0400, 0x1D, 0x1D, 0x1D);
		cpu.b = 0x80, cpu.a = 0x12, cpu.cc = V | C;
		check("SEX cycles", step(), 2);
		check("SEX 80", regD(), 0xFF80);
		check("SEX 80 CC", cpu.cc, N | V | C);
		cpu.b = 0x00, cpu.a = 0xFF;
		step();
		check("SEX 00", regD(), 0x0000);
		check("SEX 00 CC", cpu.cc, Z | V | C);
		cpu.b = 0x7F, cpu.cc = N | Z;
		step();
		check("SEX 7F", regD(), 0x007F);
		check("SEX 7F CC", cpu.cc, 0x00);
	}
	// ABX (B unsigned, no flags), ANDCC, ORCC, NOP
	{
		PROGRAM(0x0400, 0x3A, 0x3A, 0x1C, 0xAF, 0x1A, 0x50, 0x12);
		cpu.x = 0x1000, cpu.b = 0xFF, cpu.cc = 0xFF;
		check("ABX cycles", step(), 3);
		check("ABX adds B unsigned", cpu.x, 0x10FF);
		check("ABX leaves CC", cpu.cc, 0xFF);
		cpu.x = 0xFFFF, cpu.b = 0x01;
		step();
		check("ABX over FFFF", cpu.x, 0x0000);
		check("ANDCC cycles", step(), 3);
		check("ANDCC", cpu.cc, 0xAF);
		cpu.cc = 0x00;
		check("ORCC cycles", step(), 3);
		check("ORCC", cpu.cc, 0x50);
		struct M6809 before;
		memcpy(&before, &cpu, sizeof(cpu));
		check("NOP cycles", step(), 2);
		before.pc = 0x0407;
		check("NOP changes only PC", memcmp(&before, &cpu, sizeof(cpu)), 0);
	}

	// IRQ: the entire state stacked with E set, then I set (F left), through FFF8, 19 cycles; RTI with E
	// set pulls it all back in 15
	{
		PROGRAM(0x0400, 0x12);
		stackable();
		POKE(0x5300, 0x3B);
		cpu.cc = 0x0F;
		bench.irq = 1;
		check("IRQ cycles", step(), 19);
		check("IRQ vector", cpu.pc, 0x5300);
		check("IRQ CC: E and I set", cpu.cc, E | I | 0x0F);
		entireStacked("IRQ", E | 0x0F, 0x0400);
		check("IRQ masked now", step(), 15);
		check("RTI E: PC", cpu.pc, 0x0400);
		check("RTI E: S", cpu.s, 0x8000);
		check("RTI E: CC", cpu.cc, E | 0x0F);
		check("RTI E: X", cpu.x, 0x3333);
		bench.irq = 0;
		check("after the IRQ, the instruction", step(), 2);
		check("after the IRQ, PC", cpu.pc, 0x0401);
		// Masked by I; F doesn't mask it
		PROGRAM(0x0400, 0x12, 0x1C, 0xEF, 0x12);
		stackable();
		cpu.cc = I;
		bench.irq = 1;
		check("IRQ masked by I", step(), 2);
		check("IRQ masked: no stacking", cpu.s, 0x8000);
		check("ANDCC clearing I", step(), 3);
		check("IRQ taken once I is clear", step(), 19);
		PROGRAM(0x0400, 0x12);
		stackable();
		cpu.cc = F;
		bench.irq = 1;
		check("IRQ with F set", step(), 19);
		check("IRQ with F set: F kept", cpu.cc, E | F | I);
	}
	// FIRQ: E cleared, PC and CC stacked, F and I set, through FFF6, 10 cycles; RTI with E clear pulls CC
	// and PC in 6
	{
		PROGRAM(0x0400, 0x12);
		stackable();
		POKE(0x5200, 0x3B);
		cpu.cc = E | I | 0x0F;
		bench.firq = 1;
		check("FIRQ cycles", step(), 10);
		check("FIRQ vector", cpu.pc, 0x5200);
		check("FIRQ CC: E cleared, F and I set", cpu.cc, F | I | 0x0F);
		check("FIRQ S", cpu.s, 0x7FFD);
		check("FIRQ CC stacked, E clear", bench.mem[0x7FFD], I | 0x0F);
		check("FIRQ PC stacked", peek16(0x7FFE), 0x0400);
		check("FIRQ masked now; RTI", step(), 6);
		check("RTI fast: PC", cpu.pc, 0x0400);
		check("RTI fast: S", cpu.s, 0x8000);
		check("RTI fast: CC", cpu.cc, I | 0x0F);
		check("RTI fast: A left", cpu.a, 0x66);
		PROGRAM(0x0400, 0x12);
		stackable();
		cpu.cc = F;
		bench.firq = 1;
		check("FIRQ masked by F", step(), 2);
		// FIRQ before IRQ, NMI before both
		PROGRAM(0x0400, 0x12);
		stackable();
		bench.irq = bench.firq = 1;
		step();
		check("FIRQ before IRQ", cpu.pc, 0x5200);
		PROGRAM(0x0400, 0x12);
		stackable();
		bench.irq = bench.firq = 1;
		cpu.nmiArmed = true;
		testNmi(&cpu);
		step();
		check("NMI before FIRQ", cpu.pc, 0x5500);
		check("FIRQ masked by NMI's F: the instruction at the vector", step(), 6);
		check("FIRQ masked by NMI's F: PC", cpu.pc, 0x5502);
	}
	// NMI: the entire state with E set, then F and I, through FFFC, 19 cycles, once per edge
	{
		PROGRAM(0x0400, 0x12, 0x12);
		stackable();
		POKE(0x5500, 0x12);
		cpu.nmiArmed = true;
		cpu.cc = 0x0F;
		testNmi(&cpu);
		check("NMI cycles", step(), 19);
		check("NMI vector", cpu.pc, 0x5500);
		check("NMI CC", cpu.cc, E | F | I | 0x0F);
		entireStacked("NMI", E | 0x0F, 0x0400);
		check("NMI once per edge", step(), 2);
		check("NMI once per edge: PC", cpu.pc, 0x5501);
		// Not taken before S is loaded, but latched: taken after LDS
		PROGRAM(0x0400, 0x12, 0x10, 0xCE, 0x80, 0x00, 0x12);
		stackable();
		cpu.s = 0;
		testNmi(&cpu);
		check("NMI before arming", step(), 2);
		check("NMI before arming: PC", cpu.pc, 0x0401);
		check("LDS", step(), 4);
		check("LDS arms NMI", cpu.nmiArmed, 1);
		check("the latched NMI then", step(), 19);
		check("the latched NMI: vector", cpu.pc, 0x5500);
		// What arms it: LEAS, TFR to S, EXG with S (either way round), PULU S; not PSHS, PULS or SWI
		static const struct {
			const char* name;
			uint8_t bytes[3];
			int arms;
		} arming[] = {
			{ "LEAS", { 0x32, 0x62 }, 1 }, { "TFR X,S", { 0x1F, 0x14 }, 1 }, { "EXG S,X", { 0x1E, 0x41 }, 1 },
			{ "EXG X,S", { 0x1E, 0x14 }, 1 }, { "PULU S", { 0x37, 0x40 }, 1 }, { "LDS <", { 0x10, 0xDE, 0x00 }, 1 },
			{ "PSHS", { 0x34, 0x06 }, 0 }, { "PULS", { 0x35, 0x06 }, 0 }, { "SWI", { 0x3F }, 0 },
			{ "LDX", { 0x8E, 0x12, 0x34 }, 0 }, { "TFR S,X", { 0x1F, 0x41 }, 0 }, { "LEAU", { 0x33, 0x62 }, 0 },
		};
		for (unsigned i = 0; i < sizeof(arming) / sizeof(arming[0]); i++) {
			char what[48];
			snprintf(what, sizeof(what), "%s arming NMI", arming[i].name);
			load(0x0400, arming[i].bytes, 3);
			stackable();
			step();
			check(what, cpu.nmiArmed, arming[i].arms);
		}
	}
	// SWI: the entire state with E, then I and F, through FFFA, 19 cycles; SWI2 and SWI3 leave the masks
	// (FFF4 and FFF2, 20 cycles)
	{
		PROGRAM(0x0400, 0x3F);
		stackable();
		cpu.cc = 0x0F;
		check("SWI cycles", step(), 19);
		check("SWI vector", cpu.pc, 0x5400);
		check("SWI CC", cpu.cc, E | F | I | 0x0F);
		entireStacked("SWI", E | 0x0F, 0x0401);
		PROGRAM(0x0400, 0x10, 0x3F);
		stackable();
		cpu.cc = 0x0F;
		check("SWI2 cycles", step(), 20);
		check("SWI2 vector", cpu.pc, 0x5100);
		check("SWI2 CC: E set, masks left", cpu.cc, E | 0x0F);
		entireStacked("SWI2", E | 0x0F, 0x0402);
		PROGRAM(0x0400, 0x11, 0x3F);
		stackable();
		cpu.cc = F | 0x0F;
		check("SWI3 cycles", step(), 20);
		check("SWI3 vector", cpu.pc, 0x5000);
		check("SWI3 CC: E set, masks left", cpu.cc, E | F | 0x0F);
		entireStacked("SWI3", E | F | 0x0F, 0x0402);
	}
	// SYNC: 3 cycles to the first sync acknowledge, 1 a Step while no line is asserted; a masked line
	// ends it in 1 more (4 at the least, Table C-1) and the next instruction follows; an unmasked one is
	// taken (its first cycle the sync's last)
	{
		PROGRAM(0x0400, 0x13, 0x12);
		stackable();
		cpu.cc = I | F;
		check("SYNC cycles", step(), 3);
		check("SYNC state", cpu.state, M6809_SYNC);
		check("SYNC waiting", step(), 1);
		check("SYNC waiting", step(), 1);
		check("SYNC waiting: PC", cpu.pc, 0x0401);
		bench.irq = 1;
		check("SYNC ended by a masked IRQ", step(), 1);
		check("SYNC ended", cpu.state, M6809_RUN);
		check("SYNC: the next instruction", step(), 2);
		check("SYNC: no stacking", cpu.s, 0x8000);
		PROGRAM(0x0400, 0x13, 0x12);
		stackable();
		cpu.cc = F;
		bench.firq = 1;
		check("SYNC with FIRQ masked already asserted", step() + step(), 4);
		PROGRAM(0x0400, 0x13, 0x12);
		stackable();
		step();
		bench.irq = 1;
		check("SYNC ended by IRQ taken", step(), 19);
		check("SYNC IRQ vector", cpu.pc, 0x5300);
		check("SYNC IRQ return address", peek16(0x7FFE), 0x0401);
		// NMI: only once armed
		PROGRAM(0x0400, 0x13, 0x12);
		stackable();
		step();
		testNmi(&cpu);
		check("SYNC: an NMI not armed", step(), 1);
		check("SYNC: still syncing", cpu.state, M6809_SYNC);
		cpu.nmiArmed = true;
		check("SYNC: the NMI once armed", step(), 19);
		check("SYNC NMI vector", cpu.pc, 0x5500);
	}
	// CWAI: CC ANDed, E set, the entire state stacked (16 cycles), then a wait for an interrupt it can
	// take (1 a Step), then the vector in 4 with nothing more stacked: 20 at the least
	{
		PROGRAM(0x0400, 0x3C, 0xEF, 0x12);
		POKE(0x5300, 0x3B);
		stackable();
		cpu.cc = F | I | 0x0F;
		check("CWAI cycles", step(), 16);
		check("CWAI CC ANDed, E set", cpu.cc, E | F | 0x0F);
		entireStacked("CWAI", E | F | 0x0F, 0x0402);
		check("CWAI state", cpu.state, M6809_CWAI);
		check("CWAI waiting", step(), 1);
		bench.firq = 1;
		check("CWAI: FIRQ masked", step(), 1);
		bench.irq = 1;
		check("CWAI: IRQ", step(), 4);
		check("CWAI IRQ vector", cpu.pc, 0x5300);
		check("CWAI IRQ: nothing more stacked", cpu.s, 0x7FF4);
		check("CWAI IRQ CC", cpu.cc, E | F | I | 0x0F);
		bench.irq = bench.firq = 0;
		check("RTI after CWAI: entire", step(), 15);
		check("RTI after CWAI: PC", cpu.pc, 0x0402);
		// FIRQ in CWAI: the entire state stacked (E set), RTI pulls it all
		PROGRAM(0x0400, 0x3C, 0xAF, 0x12);
		POKE(0x5200, 0x3B);
		stackable();
		cpu.cc = F | I;
		step();
		bench.firq = 1;
		check("CWAI: FIRQ", step(), 4);
		check("CWAI FIRQ vector", cpu.pc, 0x5200);
		check("CWAI FIRQ CC: E kept, F and I set", cpu.cc, E | F | I);
		check("CWAI FIRQ stacked CC", bench.mem[0x7FF4], E);
		bench.firq = 0;
		check("RTI after CWAI and FIRQ: entire", step(), 15);
		check("RTI after CWAI and FIRQ: A", cpu.a, 0x66);
		// NMI in CWAI, whatever the masks
		PROGRAM(0x0400, 0x3C, 0xFF);
		stackable();
		cpu.cc = F | I;
		cpu.nmiArmed = true;
		step();
		check("CWAI #FF waits", step(), 1);
		testNmi(&cpu);
		check("CWAI: NMI", step(), 4);
		check("CWAI NMI vector", cpu.pc, 0x5500);
		check("CWAI NMI CC", cpu.cc, E | F | I);
		check("CWAI NMI latch cleared", cpu.nmi, 0);
	}
	// Reset: PC from FFFE, DP 0, I and F set, NMI disarmed and its latch cleared, the waits ended; the rest
	// kept
	{
		PROGRAM(0x0400, 0x13);
		stackable();
		POKE(0xFFFE, 0xE0, 0x00);
		cpu.dp = 0x55, cpu.cc = 0xA5;
		step();
		cpu.nmiArmed = true;
		testNmi(&cpu);
		testReset(&bench, &cpu);
		check("reset PC", cpu.pc, 0xE000);
		check("reset DP", cpu.dp, 0x00);
		check("reset CC: F and I set", cpu.cc, 0xF5);
		check("reset ends SYNC", cpu.state, M6809_RUN);
		check("reset disarms NMI", cpu.nmiArmed, 0);
		check("reset clears the NMI latch", cpu.nmi, 0);
		check("reset keeps A", cpu.a, 0x66);
		check("reset keeps X", cpu.x, 0x3333);
		check("reset keeps S", cpu.s, 0x8000);
		PROGRAM(0x0400, 0x14);
		POKE(0xFFFE, 0x04, 0x00);
		step();
		testReset(&bench, &cpu);
		check("reset ends the free-running mode", step(), 1);
		check("reset ends the free-running mode: PC", cpu.pc, 0x0401);
		check("reset ends the free-running mode: state", cpu.state, M6809_FREE);
	}
	// Save states: a saved one unchanged, a crafted one's bools and state put right
	{
		PROGRAM(0x0400, 0x12);
		stackable();
		cpu.state = M6809_CWAI, cpu.nmiArmed = true, cpu.cc = 0xD5;
		struct M6809 saved;
		memcpy(&saved, &cpu, sizeof(cpu));
		testLoaded(&cpu);
		check("a saved state is kept", memcmp(&cpu, &saved, sizeof(cpu)), 0);
		uint8_t const two = 2;
		memcpy(&cpu.nmi, &two, 1);
		memcpy(&cpu.nmiArmed, &two, 1);
		cpu.state = 200;
		testLoaded(&cpu);
		uint8_t b;
		memcpy(&b, &cpu.nmi, 1);
		check("crafted NMI latch", b, 1);
		memcpy(&b, &cpu.nmiArmed, 1);
		check("crafted NMI arming", b, 1);
		check("crafted state", cpu.state, M6809_RUN);
		for (unsigned s = 0; s < M6809_STATES; s++) {
			cpu.state = (uint8_t) s;
			testLoaded(&cpu);
			check("a saved state's state kept", cpu.state, s);
		}
	}

	// The unused opcodes, as the notes in m6809.inc have them
	{
		PROGRAM(0x0400, 0x02, 0x34, 0x02, 0x34);
		cpu.dp = 0x12;
		bench.mem[0x1234] = 0x01;
		step();
		check("02 with C clear: NEG", bench.mem[0x1234], 0xFF);
		check("02 with C clear: CC", cpu.cc, N | C);
		step();
		check("02 with C set: COM", bench.mem[0x1234], 0x00);
		check("02 with C set: CC", cpu.cc, Z | C);
		PROGRAM(0x0400, 0x4B, 0x4B, 0x5B);
		cpu.a = 0x00, cpu.b = 0x80;
		step();
		check("4B: DEC", cpu.a, 0xFF);
		check("4B from 0: C clear", cpu.cc, N);
		step();
		check("4B from FF: C set", cpu.cc, N | C);
		step();
		check("5B: DEC", cpu.b, 0x7F);
		check("5B from 80: V, C", cpu.cc, V | C);
		PROGRAM(0x0400, 0x4E, 0x5E, 0x41, 0x45);
		cpu.a = 0x55, cpu.b = 0x66, cpu.cc = N | V | C;
		step();
		check("4E: CLRA", cpu.a, 0x00);
		check("4E leaves C", cpu.cc, Z | C);
		step();
		check("5E: CLRB", cpu.b, 0x00);
		cpu.a = 0x01;
		step();
		check("41: NEGA", cpu.a, 0xFF);
		step();
		check("45: LSRA", cpu.a, 0x7F);
		PROGRAM(0x0400, 0x18, 0x0C, 0x1B, 0x38, 0x0F);
		cpu.cc = 0x0F;
		check("18 cycles", step(), 2);
		check("18: CC AND the next byte, shifted, Z into V", cpu.cc, 0x1A);
		check("18's length", cpu.pc, 0x0401);
		check("0C taken as INC <", step(), 6);
		cpu.cc = 0xFF;
		check("38 cycles", step(), 4);
		check("38: ANDCC", cpu.cc, 0x0F);
		PROGRAM(0x0400, 0x87, 0x99, 0xC7, 0x00);
		cpu.a = 0x80, cpu.b = 0x00, cpu.cc = V;
		check("87 cycles", step(), 2);
		check("87: N from A", cpu.cc, N);
		check("87: no write", bench.writes, 0);
		step();
		check("C7: Z from B", cpu.cc, Z);
		check("C7's length", cpu.pc, 0x0404);
		PROGRAM(0x0400, 0x8F, 0xAA, 0xBB, 0x10, 0xCF, 0xCC, 0xDD);
		cpu.x = 0x1234, cpu.s = 0x8000;
		check("8F cycles", step(), 3);
		check("8F writes X's low byte over the second", bench.mem[0x0402], 0x34);
		check("8F leaves the first", bench.mem[0x0401], 0xAA);
		check("8F's length", cpu.pc, 0x0403);
		check("10 CF cycles", step(), 4);
		check("10 CF writes S's low byte", bench.mem[0x0406], 0x00);
		check("10 CF: N, Z from S", cpu.cc, N);
		PROGRAM(0x0400, 0x3E);
		stackable();
		cpu.cc = 0x0F;
		check("3E cycles", step(), 19);
		check("3E through FFFE", cpu.pc, 0x5600);
		check("3E: CC left", cpu.cc, 0x0F);
		entireStacked("3E", 0x0F, 0x0401);
		PROGRAM(0x0400, 0x10, 0x3E);
		stackable();
		check("10 3E cycles", step(), 20);
		check("10 3E through FFF4", cpu.pc, 0x5100);
		check("10 3E: CC left", cpu.cc, 0x00);
		PROGRAM(0x0400, 0x11, 0x3E);
		stackable();
		check("11 3E cycles", step(), 20);
		check("11 3E through FFF6", cpu.pc, 0x5200);
		entireStacked("11 3E", 0x00, 0x0402);
		PROGRAM(0x0400, 0x10, 0xC3, 0x00, 0x01, 0x11, 0xC3, 0x80, 0x00);
		cpu.a = cpu.b = 0xFF, cpu.u = 0x8000;
		step();
		check("10 C3 leaves D", regD(), 0xFFFF);
		check("10 C3: ADDD's flags", cpu.cc, Z | C);
		step();
		check("11 C3 leaves U", cpu.u, 0x8000);
		check("11 C3: U added's flags", cpu.cc, Z | V | C);
		// The free-running mode: 1 a Step, interrupts not taken, until a reset
		PROGRAM(0x0400, 0xCD);
		stackable();
		check("CD", step(), 1);
		check("CD: free-running", cpu.state, M6809_FREE);
		bench.irq = 1;
		cpu.nmiArmed = true;
		testNmi(&cpu);
		check("free-running ignores interrupts", step(), 1);
		check("free-running ignores interrupts: S", cpu.s, 0x8000);
		// Pages 2 and 3: a byte they don't have runs as page 1's, a cycle more; a second prefix keeps the
		// first's page, its next byte with the next Step, which takes no interrupt between them
		PROGRAM(0x0400, 0x10, 0x86, 0x42, 0x11, 0x4F, 0x10, 0x8B, 0x01);
		check("10 86: LDA # a cycle more", step(), 3);
		check("10 86: LDA", cpu.a, 0x42);
		check("10 86's length", cpu.pc, 0x0403);
		check("11 4F: CLRA a cycle more", step(), 3);
		check("11 4F: CLRA", cpu.a, 0x00);
		check("10 8B: ADDA", step(), 3);
		check("10 8B: ADDA result", cpu.a, 0x01);
		PROGRAM(0x0400, 0x10, 0x10, 0x8E, 0x12, 0x34, 0x11, 0x10, 0x83, 0x00, 0x01, 0x10, 0x11, 0x86, 0x77);
		stackable();
		check("10 10: both prefixes", step(), 2);
		check("10 10: page 2 to come", cpu.state, M6809_PAGE2);
		bench.irq = 1;
		check("10 10 8E: LDY, the rest of it", step(), 3);
		check("10 10 8E: LDY", cpu.y, 0x1234);
		check("10 10 8E: no interrupt in between", cpu.s, 0x8000);
		bench.irq = 0;
		cpu.u = 0x0001;
		step();
		check("11 10 83: CMPU (page 3 kept)", step(), 4);
		check("11 10 83: CMPU's flags", cpu.cc, Z);
		check("11 10 83's length", cpu.pc, 0x040A);
		step();
		check("10 11 86: page 2 kept, then LDA as page 1's", step(), 2);
		check("10 11 86: LDA", cpu.a, 0x77);
		check("10 11 86's length", cpu.pc, 0x040E);
		// The indexed postbytes Motorola doesn't list: 7, A and E give 0000; [,R+] and [,-R] go indirect
		// after the step; 1RR01111 is the extended address itself
		PROGRAM(0x0400, 0x30, 0x87, 0x30, 0xBA, 0x31, 0x90, 0x31, 0xF2, 0x31, 0x8F, 0x12, 0x34, 0x30, 0xDF, 0x56, 0x78);
		poke16(0x0000, 0xCAFE);
		poke16(0x1000, 0x1111);
		poke16(0x3FFF, 0x2222);
		poke16(0x5678, 0x3333);
		cpu.x = 0x1000, cpu.s = 0x4000;
		check("LEAX postbyte 87 cycles", step(), 3);
		check("LEAX postbyte 87: 0000", cpu.x, 0x0000);
		check("LEAX postbyte BA cycles", step(), 6);
		check("LEAX postbyte BA: [0000]", cpu.x, 0xCAFE);
		cpu.x = 0x1000;
		check("LEAY [,X+] cycles", step(), 9);
		check("LEAY [,X+]", cpu.y, 0x1111);
		check("LEAY [,X+] steps X", cpu.x, 0x1001);
		check("LEAY [,-S] cycles", step(), 9);
		check("LEAY [,-S]", cpu.y, 0x2222);
		check("LEAY [,-S] steps S", cpu.s, 0x3FFF);
		check("LEAY postbyte 8F cycles", step(), 6);
		check("LEAY postbyte 8F: the address", cpu.y, 0x1234);
		check("LEAX postbyte DF cycles", step(), 9);
		check("LEAX postbyte DF: [n] with RR 10", cpu.x, 0x3333);
	}

	// Table C-1: every opcode's cycles and length from zeroed registers and memory (CC 0), and that the
	// table covers each page 1 byte once
	{
		int seen[3][256];
		memset(seen, 0, sizeof(seen));
		seen[0][0x10] = seen[0][0x11] = 1; // the prefixes
		for (unsigned i = 0; i < sizeof(tableC1) / sizeof(tableC1[0]); i++) {
			for (unsigned k = 0; k < tableC1[i].count; k++) {
				unsigned const code = tableC1[i].op + k, op = code & 0xFF, page = code >> 8;
				char what[64];
				snprintf(what, sizeof(what), "%s (%s%02X)", tableC1[i].name, page ? (page == 0x10 ? "10 " : "11 ") : "", op);
				seen[page ? page - 0x0F : 0][op]++;
				uint8_t bytes[6] = { 0 };
				size_t n = 0;
				if (page) {
					bytes[n++] = (uint8_t) page;
				}
				bytes[n++] = (uint8_t) op;
				if (indexedForm(op)) {
					bytes[n] = 0x84;
				}
				load(0x1000, bytes, sizeof(bytes));
				int cycles = step();
				if (op == 0x13 && !page) { // SYNC, then a masked IRQ
					cpu.cc = I | F;
					bench.irq = 1;
					cycles += step();
				} else if (op == 0x3C && !page) { // CWAI #0, then an IRQ
					bench.irq = 1;
					cycles += step();
				}
				int want = tableC1[i].cycles;
				if (page == 0x10 && op >= 0x22 && op <= 0x2F && !(op & 1)) {
					want++; // a long branch taken
				}
				check(at(what, "cycles"), cycles, want);
				if (tableC1[i].bytes) {
					check(at(what, "length"), cpu.pc, 0x1000 + tableC1[i].bytes);
				}
			}
		}
		for (unsigned op = 0; op < 256; op++) {
			if (seen[0][op] != 1) {
				char what[48];
				snprintf(what, sizeof(what), "opcode %02X in the table", op);
				check(what, seen[0][op], 1);
			}
			for (unsigned p = 1; p < 3; p++) {
				if (seen[p][op] > 1) {
					char what[48];
					snprintf(what, sizeof(what), "opcode %02X %02X in the table once", 0x0F + p, op);
					check(what, seen[p][op], 1);
				}
			}
		}
	}

	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
