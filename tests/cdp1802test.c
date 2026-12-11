/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CDP1802's instructions against RCA's User Manual for the CDP1802 COSMAC Microprocessor (MPM-201A,
// 1976): what each does to the registers, D, DF, IE, T, Q and memory, with the manual's own examples where
// it gives them; the short branches on every condition and at a page's end, the long branches and skips
// with their three cycles, SAV, MARK, RET and DIS, the I/O instructions' memory side, IDL's wait, DMA and
// interrupt cycles, the state sequence a machine runs them in, reset and save states, and Table II's
// cycles for all 256 opcodes. Prints what's wrong; exits 1 if anything is.
#include "cdp1802/cdp1802.h"

#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t mem[0x10000];
	// What the inputs give: the byte INP n reads (in[0] for 68), and the flag lines (EF1 in bit 0, 1 for
	// true, which is the pin low)
	uint8_t in[8], ef;
	// What was seen: the last OUT's lines and byte and the last INP's lines (-1: none), how many OUTs,
	// INPs, EF looks and Q changes, Q's last level, memory reads and writes and their last addresses
	int outN, outV, inN, outs, ins, efs, qs, qLevel, reads, writes, lastRead, lastWrite;
};

// Each pin macro below uses its arguments twice; an argument with a side effect would differ between them
static int twice;

static uint8_t benchRead(struct Bench* m, unsigned a, unsigned again) {
	twice += a != again;
	m->reads++;
	m->lastRead = (int) a;
	return m->mem[a & 0xFFFF];
}

static void benchWrite(struct Bench* m, unsigned a, unsigned again, uint8_t v, uint8_t vAgain) {
	twice += a != again || v != vAgain;
	m->writes++;
	m->lastWrite = (int) a;
	m->mem[a & 0xFFFF] = v;
}

static uint8_t benchIn(struct Bench* m, unsigned n, unsigned again) {
	twice += n != again;
	m->ins++;
	m->inN = (int) n;
	return m->in[n & 7];
}

static void benchOut(struct Bench* m, unsigned n, unsigned again, uint8_t v, uint8_t vAgain) {
	twice += n != again || v != vAgain;
	m->outs++;
	m->outN = (int) n;
	m->outV = v;
}

static unsigned benchEf(struct Bench* m) {
	m->efs++;
	return m->ef;
}

static void benchQ(struct Bench* m, unsigned q, unsigned again) {
	twice += q != again;
	m->qs++;
	m->qLevel = (int) q;
}

#define CDP1802_NAME(x) test##x
#define CDP1802_BUS struct Bench
#define CDP1802_READ(m, a) benchRead(m, a, a)
#define CDP1802_WRITE(m, a, v) benchWrite(m, a, a, v, v)
#define CDP1802_IN(m, n) benchIn(m, n, n)
#define CDP1802_OUT(m, n, v) benchOut(m, n, n, v, v)
#define CDP1802_EF(m) benchEf(m)
#define CDP1802_Q(m, q) benchQ(m, q, q)
#include "cdp1802/cdp1802.inc"

static int failures, checks;
static struct Bench bench;
static struct Cdp1802 cpu;

static void check(const char* what, long got, long want) {
	checks++;
	if (got != want) {
		printf("%s: %ld, not %ld\n", what, got, want);
		failures++;
	}
}

// "prefix item", for a check's name
static char label[128];

static const char* at(const char* prefix, const char* item) {
	snprintf(label, sizeof(label), "%s %s", prefix, item);
	return label;
}

// Every register and flip-flop of the chip against want
static void expect(const char* prefix, const struct Cdp1802* want) {
	char what[128];
	for (unsigned i = 0; i < 16; i++) {
		snprintf(what, sizeof(what), "%s R%X", prefix, i);
		check(what, cpu.r[i], want->r[i]);
	}
	check(at(prefix, "P"), cpu.p, want->p);
	check(at(prefix, "X"), cpu.x, want->x);
	check(at(prefix, "D"), cpu.d, want->d);
	check(at(prefix, "DF"), cpu.df, want->df);
	check(at(prefix, "T"), cpu.t, want->t);
	check(at(prefix, "IE"), cpu.ie, want->ie);
	check(at(prefix, "Q"), cpu.q, want->q);
	check(at(prefix, "mode"), cpu.mode, want->mode);
}

// Bytes at a, on over FFFF to 0000
static void poke(uint16_t a, const uint8_t* bytes, size_t n) {
	for (size_t i = 0; i < n; i++) {
		bench.mem[(a + i) & 0xFFFF] = bytes[i];
	}
}

// A program at address at, run by a fresh chip with R3 as its program counter and R5 as its data
// pointer; every other register points somewhere of its own (n800 plus n0), and D, DF, T, IE and Q are 0
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	bench.outN = bench.outV = bench.inN = bench.lastRead = bench.lastWrite = -1;
	memset(&cpu, 0, sizeof(cpu));
	for (unsigned i = 0; i < 16; i++) {
		cpu.r[i] = (uint16_t) (i << 12 | 0x0800 | i << 4);
	}
	cpu.p = 3;
	cpu.x = 5;
	cpu.r[3] = at;
	cpu.mode = CDP1802_RUN;
	poke(at, bytes, n);
}

#define PROGRAM(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; load(at, p_, sizeof(p_)); } while (0)
#define POKE(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; poke(at, p_, sizeof(p_)); } while (0)

static int step(void) {
	return testStep(&bench, &cpu);
}

// One ALU instruction on D = d and the byte b with DF = df, in its M(R(X)) form (op) and its immediate
// form (op with N's bit 3 set): D and DF after it (wantDf -1 for DF kept), the other registers, the byte
// left where it was, two cycles and the two reads (fetch and operand)
static void alu(const char* name, uint8_t op, uint8_t d, uint8_t b, uint8_t df, uint8_t wantD, int wantDf) {
	for (unsigned form = 0; form < 2; form++) {
		char prefix[64];
		uint8_t const code = (uint8_t) (op | form << 3);
		snprintf(prefix, sizeof(prefix), "%02X %s D=%02X M=%02X DF=%u", code, form ? "immediate" : name, d, b, df);
		PROGRAM(0x0100, code, form ? b : 0x00);
		uint16_t const operand = form ? 0x0101 : cpu.r[5];
		bench.mem[operand] = b;
		cpu.d = d;
		cpu.df = df;
		struct Cdp1802 want = cpu;
		want.r[3] = (uint16_t) (0x0101 + form);
		want.d = wantD;
		want.df = wantDf < 0 ? df : (uint8_t) wantDf;
		check(at(prefix, "cycles"), step(), 2);
		expect(prefix, &want);
		check(at(prefix, "operand kept"), bench.mem[operand], b);
		check(at(prefix, "reads"), bench.reads, 2);
		check(at(prefix, "operand read"), bench.lastRead, operand);
		check(at(prefix, "writes"), bench.writes, 0);
	}
}

// A shift of D = d with DF = df: D and DF after it, and no operand read
static void shift(const char* name, uint8_t op, uint8_t d, uint8_t df, uint8_t wantD, uint8_t wantDf) {
	char prefix[64];
	snprintf(prefix, sizeof(prefix), "%s D=%02X DF=%u", name, d, df);
	PROGRAM(0x0100, op);
	cpu.d = d;
	cpu.df = df;
	struct Cdp1802 want = cpu;
	want.r[3] = 0x0101;
	want.d = wantD;
	want.df = wantDf;
	check(at(prefix, "cycles"), step(), 2);
	expect(prefix, &want);
	check(at(prefix, "reads"), bench.reads, 1);
}

// The tests, from Table I: 0 none (always), 1 Q, 2 D = 0, 3 DF, 4 IE, 5-8 EF1-EF4; and whether the
// instruction branches (or skips) when the test holds (1) or when it doesn't (0)
enum { ALWAYS, ON_Q, ON_D0, ON_DF, ON_IE, ON_EF1 };

static const struct {
	const char* name;
	int test, sense;
} shortBranches[16] = {
	{ "BR", ALWAYS, 1 }, { "BQ", ON_Q, 1 }, { "BZ", ON_D0, 1 }, { "BDF", ON_DF, 1 },
	{ "B1", ON_EF1, 1 }, { "B2", ON_EF1 + 1, 1 }, { "B3", ON_EF1 + 2, 1 }, { "B4", ON_EF1 + 3, 1 },
	{ "SKP", ALWAYS, 0 }, { "BNQ", ON_Q, 0 }, { "BNZ", ON_D0, 0 }, { "BNF", ON_DF, 0 },
	{ "BN1", ON_EF1, 0 }, { "BN2", ON_EF1 + 1, 0 }, { "BN3", ON_EF1 + 2, 0 }, { "BN4", ON_EF1 + 3, 0 },
};

// The CN instructions: a long branch (1), a long skip (0) or NOP (-1), its test and when it acts
static const struct {
	const char* name;
	int branch, test, sense;
} longOnes[16] = {
	{ "LBR", 1, ALWAYS, 1 }, { "LBQ", 1, ON_Q, 1 }, { "LBZ", 1, ON_D0, 1 }, { "LBDF", 1, ON_DF, 1 },
	{ "NOP", -1, ALWAYS, 0 }, { "LSNQ", 0, ON_Q, 0 }, { "LSNZ", 0, ON_D0, 0 }, { "LSNF", 0, ON_DF, 0 },
	{ "LSKP", 0, ALWAYS, 1 }, { "LBNQ", 1, ON_Q, 0 }, { "LBNZ", 1, ON_D0, 0 }, { "LBNF", 1, ON_DF, 0 },
	{ "LSIE", 0, ON_IE, 1 }, { "LSQ", 0, ON_Q, 1 }, { "LSZ", 0, ON_D0, 1 }, { "LSDF", 0, ON_DF, 1 },
};

// The chip set up so that test holds (or doesn't): Q, DF and IE are 1 and D 0 when it should, and the
// flag tested true with the other three false (or the other way round)
static void setTest(int test, int holds) {
	cpu.q = cpu.df = cpu.ie = (uint8_t) holds;
	cpu.d = holds ? 0x00 : 0x80;
	if (test >= ON_EF1) {
		unsigned const bit = 1u << (test - ON_EF1);
		bench.ef = (uint8_t) (holds ? bit : 0x0F & ~bit);
	}
}

// Table II: the instructions by first opcode, how many opcodes they take, their machine cycles and bytes
// (0 for those that may branch or skip, checked on their own)
static const struct {
	const char* name;
	uint8_t op, count, cycles, bytes;
} table2[] = {
	{ "IDL", 0x00, 1, 2, 1 }, { "LDN", 0x01, 15, 2, 1 }, { "INC", 0x10, 16, 2, 1 }, { "DEC", 0x20, 16, 2, 1 },
	{ "short branch", 0x30, 16, 2, 0 }, { "LDA", 0x40, 16, 2, 1 }, { "STR", 0x50, 16, 2, 1 },
	{ "IRX", 0x60, 1, 2, 1 }, { "OUT", 0x61, 7, 2, 1 }, { "68 (see the notes)", 0x68, 1, 2, 1 },
	{ "INP", 0x69, 7, 2, 1 }, { "RET", 0x70, 1, 2, 0 }, { "DIS", 0x71, 1, 2, 0 }, { "LDXA", 0x72, 1, 2, 1 },
	{ "STXD", 0x73, 1, 2, 1 }, { "ADC", 0x74, 1, 2, 1 }, { "SDB", 0x75, 1, 2, 1 }, { "SHRC", 0x76, 1, 2, 1 },
	{ "SMB", 0x77, 1, 2, 1 }, { "SAV", 0x78, 1, 2, 1 }, { "MARK", 0x79, 1, 2, 1 }, { "REQ", 0x7A, 1, 2, 1 },
	{ "SEQ", 0x7B, 1, 2, 1 }, { "ADCI", 0x7C, 1, 2, 2 }, { "SDBI", 0x7D, 1, 2, 2 }, { "SHLC", 0x7E, 1, 2, 1 },
	{ "SMBI", 0x7F, 1, 2, 2 }, { "GLO", 0x80, 16, 2, 1 }, { "GHI", 0x90, 16, 2, 1 }, { "PLO", 0xA0, 16, 2, 1 },
	{ "PHI", 0xB0, 16, 2, 1 }, { "long branch or skip", 0xC0, 4, 3, 0 }, { "NOP", 0xC4, 1, 3, 1 },
	{ "long branch or skip", 0xC5, 11, 3, 0 }, { "SEP", 0xD0, 16, 2, 0 }, { "SEX", 0xE0, 16, 2, 1 },
	{ "LDX", 0xF0, 1, 2, 1 }, { "OR", 0xF1, 1, 2, 1 }, { "AND", 0xF2, 1, 2, 1 }, { "XOR", 0xF3, 1, 2, 1 },
	{ "ADD", 0xF4, 1, 2, 1 }, { "SD", 0xF5, 1, 2, 1 }, { "SHR", 0xF6, 1, 2, 1 }, { "SM", 0xF7, 1, 2, 1 },
	{ "LDI", 0xF8, 1, 2, 2 }, { "ORI", 0xF9, 1, 2, 2 }, { "ANI", 0xFA, 1, 2, 2 }, { "XRI", 0xFB, 1, 2, 2 },
	{ "ADI", 0xFC, 1, 2, 2 }, { "SDI", 0xFD, 1, 2, 2 }, { "SHL", 0xFE, 1, 2, 1 }, { "SMI", 0xFF, 1, 2, 2 },
};

// A machine's loop as cdp1802.inc describes it, from machine cycle `from` to `to`, with DMA-OUT asserted
// through cycles 2 to 9 of a 14-cycle line (the CDP1861's eight requests from the line's third cycle):
// a request asserted during the cycle just run gets a DMA-out cycle next. Records the cycles the DMA-out
// cycles fell on.
static int runLine(int from, int to, int* dmaAt) {
	int now = from, dmas = 0;
	while (now < to) {
		int const seen = now - 1;
		if (seen >= 2 && seen <= 9) {
			if (dmas < 16) {
				dmaAt[dmas] = now;
			}
			dmas++;
			(void) testDmaOut(&bench, &cpu);
			now++;
		} else {
			now += step();
		}
	}
	return dmas;
}

int main(void) {
	char name[64];
	// The register operations, for each register but R3 (the program counter, after): INC and DEC over
	// 16 bits, GLO and GHI into D, PLO and PHI from it, nothing else touched
	for (unsigned n = 0; n < 16; n++) {
		if (n == 3) {
			continue;
		}
		static const struct { const char* name; uint8_t op; uint16_t from, to; uint8_t d, wantD; } ops[] = {
			{ "INC", 0x10, 0xFFFF, 0x0000, 0x5A, 0x5A }, { "INC", 0x10, 0x12FF, 0x1300, 0x5A, 0x5A },
			{ "DEC", 0x20, 0x0000, 0xFFFF, 0x5A, 0x5A }, { "DEC", 0x20, 0x1300, 0x12FF, 0x5A, 0x5A },
			{ "GLO", 0x80, 0x1234, 0x1234, 0x5A, 0x34 }, { "GHI", 0x90, 0x1234, 0x1234, 0x5A, 0x12 },
			{ "PLO", 0xA0, 0x1234, 0x12AB, 0xAB, 0xAB }, { "PHI", 0xB0, 0x1234, 0xAB34, 0xAB, 0xAB },
		};
		for (unsigned i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
			snprintf(name, sizeof(name), "%s R%X from %04X", ops[i].name, n, ops[i].from);
			PROGRAM(0x0100, (uint8_t) (ops[i].op | n));
			cpu.r[n] = ops[i].from;
			cpu.d = ops[i].d;
			cpu.df = 1;
			struct Cdp1802 want = cpu;
			want.r[3] = 0x0101;
			want.r[n] = ops[i].to;
			want.d = ops[i].wantD;
			check(at(name, "cycles"), step(), 2);
			expect(name, &want);
			check(at(name, "reads"), bench.reads, 1);
			check(at(name, "writes"), bench.writes, 0);
		}
	}
	// ... and on R3 as the program counter, which has already counted past the opcode
	{
		PROGRAM(0x0100, 0x13, 0xFF, 0xF8, 0x21);
		step();
		check("INC R3 skips a byte", cpu.r[3], 0x0102);
		step();
		check("INC R3 then LDI", cpu.d, 0x21);
		PROGRAM(0x01F0, 0x23);
		check("DEC R3 cycles", step(), 2);
		check("DEC R3 runs itself again", cpu.r[3], 0x01F0);
		PROGRAM(0x12F0, 0x83, 0x93);
		step();
		check("GLO R3 after the fetch", cpu.d, 0xF1);
		step();
		check("GHI R3", cpu.d, 0x12);
		PROGRAM(0x1234, 0xA3);
		cpu.d = 0x80;
		step();
		check("PLO R3 jumps in the page", cpu.r[3], 0x1280);
		PROGRAM(0x1234, 0xB3);
		cpu.d = 0x56;
		step();
		check("PHI R3 jumps to another page", cpu.r[3], 0x5635);
	}
	// IRX: R(X) on, over 16 bits
	{
		PROGRAM(0x0100, 0x60);
		cpu.r[5] = 0xFFFF;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.r[5] = 0x0000;
		check("IRX cycles", step(), 2);
		expect("IRX", &want);
		check("IRX reads", bench.reads, 1);
		check("IRX no I/O", bench.outs + bench.ins, 0);
	}
	// Memory reference: LDN and LDA by register (LDN 0 is IDL), STR, then LDX, LDXA, STXD and LDI; D
	// changes, DF doesn't
	for (unsigned n = 0; n < 16; n++) {
		if (n == 3) {
			continue;
		}
		uint16_t const a = (uint16_t) (n << 12 | 0x0800 | n << 4);
		if (n != 0) {
			snprintf(name, sizeof(name), "LDN R%X", n);
			PROGRAM(0x0100, (uint8_t) n);
			bench.mem[a] = (uint8_t) (0x80 | n);
			cpu.df = 1;
			struct Cdp1802 want = cpu;
			want.r[3] = 0x0101;
			want.d = (uint8_t) (0x80 | n);
			check(at(name, "cycles"), step(), 2);
			expect(name, &want);
			check(at(name, "reads"), bench.reads, 2);
			check(at(name, "address"), bench.lastRead, a);
		}
		snprintf(name, sizeof(name), "LDA R%X", n);
		PROGRAM(0x0100, (uint8_t) (0x40 | n));
		bench.mem[a] = (uint8_t) (0x90 | n);
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.r[n] = (uint16_t) (a + 1);
		want.d = (uint8_t) (0x90 | n);
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		check(at(name, "address"), bench.lastRead, a);
		snprintf(name, sizeof(name), "STR R%X", n);
		PROGRAM(0x0100, (uint8_t) (0x50 | n));
		cpu.d = (uint8_t) (0xA0 | n);
		want = cpu;
		want.r[3] = 0x0101;
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		check(at(name, "stored"), bench.mem[a], 0xA0 | n);
		check(at(name, "writes"), bench.writes, 1);
		check(at(name, "address"), bench.lastWrite, a);
		check(at(name, "reads"), bench.reads, 1);
	}
	{
		PROGRAM(0x0100, 0x03, 0x77);
		step();
		check("LDN R3 reads the next byte", cpu.d, 0x77);
		check("LDN R3 leaves it to run", cpu.r[3], 0x0101);
		PROGRAM(0x0100, 0x43, 0x66, 0x53);
		step();
		check("LDA R3 is an immediate load", cpu.d, 0x66);
		check("LDA R3 PC", cpu.r[3], 0x0102);
		step();
		check("STR R3 writes the next byte", bench.mem[0x0103], 0x66);
		PROGRAM(0x0100, 0x46);
		cpu.r[6] = 0xFFFF;
		bench.mem[0xFFFF] = 0x3C;
		step();
		check("LDA at FFFF", cpu.d, 0x3C);
		check("LDA wraps", cpu.r[6], 0x0000);
		// LDX, LDXA, STXD with R(X); LDI with R(P)
		PROGRAM(0x0100, 0xF0, 0x72, 0x72, 0x73, 0x73, 0xF8, 0xC3, 0x73);
		POKE(0x5850, 0x11, 0x22);
		cpu.df = 1;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.d = 0x11;
		check("LDX cycles", step(), 2);
		expect("LDX", &want);
		want.r[3] = 0x0102;
		want.r[5] = 0x5851;
		check("LDXA cycles", step(), 2);
		expect("LDXA", &want);
		want.r[3] = 0x0103;
		want.r[5] = 0x5852;
		want.d = 0x22;
		step();
		expect("LDXA again", &want);
		want.r[3] = 0x0104;
		want.r[5] = 0x5851;
		check("STXD cycles", step(), 2);
		expect("STXD", &want);
		check("STXD stored", bench.mem[0x5852], 0x22);
		step();
		check("STXD again", bench.mem[0x5851], 0x22);
		check("STXD again R(X)", cpu.r[5], 0x5850);
		want = cpu;
		want.r[3] = 0x0107;
		want.d = 0xC3;
		check("LDI cycles", step(), 2);
		expect("LDI", &want);
		cpu.r[5] = 0x0000;
		step();
		check("STXD at 0000", bench.mem[0x0000], 0xC3);
		check("STXD wraps", cpu.r[5], 0xFFFF);
		PROGRAM(0x0100, 0x72);
		cpu.r[5] = 0xFFFF;
		step();
		check("LDXA wraps", cpu.r[5], 0x0000);
	}
	// Logic: OR, AND, XOR with M(R(X)) or the immediate byte; DF is kept
	alu("OR", 0xF1, 0x0F, 0xF0, 0, 0xFF, -1);
	alu("OR", 0xF1, 0x00, 0x00, 1, 0x00, -1);
	alu("OR", 0xF1, 0x41, 0x14, 1, 0x55, -1);
	alu("AND", 0xF2, 0xF3, 0x8F, 0, 0x83, -1);
	alu("AND", 0xF2, 0xF0, 0x0F, 1, 0x00, -1);
	alu("XOR", 0xF3, 0x5A, 0xFF, 1, 0xA5, -1);
	alu("XOR", 0xF3, 0x5A, 0x5A, 0, 0x00, -1);
	alu("LDX", 0xF0, 0x5A, 0x81, 1, 0x81, -1);
	// Add: DF the carry, whatever it was before (the manual's two examples), and ADC adding DF in (its
	// two examples, and two more)
	alu("ADD", 0xF4, 0x3A, 0x4B, 1, 0x85, 0);
	alu("ADD", 0xF4, 0x3A, 0xF0, 0, 0x2A, 1);
	alu("ADD", 0xF4, 0xFF, 0x01, 0, 0x00, 1);
	alu("ADD", 0xF4, 0x00, 0x00, 1, 0x00, 0);
	alu("ADC", 0x74, 0x2D, 0x3A, 1, 0x68, 0);
	alu("ADC", 0x74, 0x3D, 0xC2, 1, 0x00, 1);
	alu("ADC", 0x74, 0x2D, 0x3A, 0, 0x67, 0);
	alu("ADC", 0x74, 0xFF, 0xFF, 1, 0xFF, 1);
	// Subtract D from the byte: DF 1 for no borrow (the manual's three SD examples, its four SDB cases
	// and its SDBI example)
	alu("SD", 0xF5, 0x0E, 0x42, 0, 0x34, 1);
	alu("SD", 0xF5, 0x42, 0x42, 0, 0x00, 1);
	alu("SD", 0xF5, 0x77, 0x42, 1, 0xCB, 0);
	alu("SDB", 0x75, 0x20, 0x40, 0, 0x1F, 1);
	alu("SDB", 0x75, 0xC1, 0x4A, 0, 0x88, 0);
	alu("SDB", 0x75, 0x32, 0x64, 1, 0x32, 1);
	alu("SDB", 0x75, 0xF2, 0x71, 1, 0x7F, 0);
	alu("SDB", 0x75, 0x00, 0x00, 0, 0xFF, 0);
	// Subtract the byte from D (the manual's SM, SMI, SMB and SMBI examples)
	alu("SM", 0xF7, 0x92, 0x57, 0, 0x3B, 1);
	alu("SM", 0xF7, 0x1B, 0x1A, 0, 0x01, 1);
	alu("SM", 0xF7, 0x00, 0x01, 1, 0xFF, 0);
	alu("SMB", 0x77, 0x4A, 0xC1, 0, 0x88, 0);
	alu("SMB", 0x77, 0x71, 0xF2, 1, 0x7F, 0);
	alu("SMB", 0x77, 0x20, 0x10, 0, 0x0F, 1);
	alu("SMB", 0x77, 0x20, 0x10, 1, 0x10, 1);
	// Shifts: SHR and SHL bring in 0, SHRC and SHLC bring in DF; the bit shifted out goes to DF
	shift("SHR", 0xF6, 0x81, 0, 0x40, 1);
	shift("SHR", 0xF6, 0x02, 1, 0x01, 0);
	shift("SHRC", 0x76, 0x81, 0, 0x40, 1);
	shift("SHRC", 0x76, 0x02, 1, 0x81, 0);
	shift("SHRC", 0x76, 0x01, 1, 0x80, 1);
	shift("SHL", 0xFE, 0x81, 0, 0x02, 1);
	shift("SHL", 0xFE, 0x40, 1, 0x80, 0);
	shift("SHLC", 0x7E, 0x81, 0, 0x02, 1);
	shift("SHLC", 0x7E, 0x40, 1, 0x81, 0);
	shift("SHLC", 0x7E, 0x80, 1, 0x01, 1);
	// The short branches, each with its test holding and not: taken, the immediate byte replaces R(P)'s
	// low byte; not, R(P) steps past it without reading it. Two cycles either way.
	for (unsigned k = 0; k < 16; k++) {
		for (int holds = 0; holds < 2; holds++) {
			uint8_t const op = (uint8_t) (0x30 | k);
			int const test = shortBranches[k].test;
			int const taken = test == ALWAYS ? shortBranches[k].sense : holds == shortBranches[k].sense;
			snprintf(name, sizeof(name), "%02X %s with the test %s", op, shortBranches[k].name, holds ? "true" : "false");
			PROGRAM(0x0100, op, 0x40);
			setTest(test, holds);
			struct Cdp1802 want = cpu;
			want.r[3] = taken ? 0x0140 : 0x0102;
			check(at(name, "cycles"), step(), 2);
			expect(name, &want);
			check(at(name, "reads"), bench.reads, taken ? 2 : 1);
			check(at(name, "EF looks"), bench.efs, test >= ON_EF1);
		}
	}
	// A short branch's page is its immediate byte's: at a page's last two bytes it stays in the page; with
	// the opcode last, it goes to the next page, taken or not (the manual's "special case")
	{
		PROGRAM(0x01FE, 0x30, 0x40);
		step();
		check("BR at 01FE", cpu.r[3], 0x0140);
		PROGRAM(0x01FF, 0x30, 0x40);
		step();
		check("BR at 01FF goes to the next page", cpu.r[3], 0x0240);
		PROGRAM(0x01FF, 0x31, 0x40);
		step();
		check("BQ at 01FF not taken goes on in the next page", cpu.r[3], 0x0201);
		PROGRAM(0xFFFF, 0x30, 0x40);
		step();
		check("BR at FFFF goes to page 0", cpu.r[3], 0x0040);
		PROGRAM(0xFFFE, 0x38);
		step();
		check("SKP at FFFE", cpu.r[3], 0x0000);
		// The manual's flag-line example: BN1 loops while EF1 is high (false) and falls through when it's
		// pulled low (true)
		PROGRAM(0x000A, 0x3C, 0x0A, 0xEA);
		bench.ef = 0x00;
		step();
		check("BN1 with EF1 high loops", cpu.r[3], 0x000A);
		bench.ef = 0x01;
		step();
		check("BN1 with EF1 low falls through", cpu.r[3], 0x000C);
	}
	// The long branches and skips, each with its test holding and not: three cycles always. A branch
	// taken reads both address bytes; one not taken, a skip and NOP read nothing past the opcode.
	for (unsigned k = 0; k < 16; k++) {
		for (int holds = 0; holds < 2; holds++) {
			uint8_t const op = (uint8_t) (0xC0 | k);
			int const test = longOnes[k].test;
			int const acts = longOnes[k].branch < 0 ? 0 : test == ALWAYS ? longOnes[k].sense : holds == longOnes[k].sense;
			snprintf(name, sizeof(name), "%02X %s with the test %s", op, longOnes[k].name, holds ? "true" : "false");
			PROGRAM(0x0100, op, 0x12, 0x34);
			setTest(test, holds);
			struct Cdp1802 want = cpu;
			want.r[3] = longOnes[k].branch == 1 ? (acts ? 0x1234 : 0x0103) : acts ? 0x0103 : 0x0101;
			check(at(name, "cycles"), step(), 3);
			expect(name, &want);
			check(at(name, "reads"), bench.reads, longOnes[k].branch == 1 && acts ? 3 : 1);
			check(at(name, "writes"), bench.writes, 0);
		}
	}
	// The manual's examples (Figs. 52-55 and the skip text), with R2 the program counter
	{
		PROGRAM(0x0030, 0xC0, 0x25, 0x3A);
		cpu.p = 2, cpu.r[2] = 0x0030;
		step();
		check("Fig. 52: C0253A", cpu.r[2], 0x253A);
		PROGRAM(0x0030, 0xC8, 0x5A, 0x2B, 0x23);
		cpu.p = 2, cpu.r[2] = 0x0030;
		step();
		check("Fig. 53: C85A2B23 runs 23 next", cpu.r[2], 0x0033);
		PROGRAM(0x0030, 0xC2, 0x1A, 0x33, 0x43);
		cpu.p = 2, cpu.r[2] = 0x0030, cpu.d = 0x00;
		step();
		check("Fig. 54: C21A33 with D=0", cpu.r[2], 0x1A33);
		PROGRAM(0x0030, 0xC2, 0x1A, 0x33, 0x43);
		cpu.p = 2, cpu.r[2] = 0x0030, cpu.d = 0xF3;
		step();
		check("Fig. 54: C21A33 with D=F3", cpu.r[2], 0x0033);
		PROGRAM(0x0030, 0xCE, 0x05, 0x72, 0x62);
		cpu.p = 2, cpu.r[2] = 0x0030, cpu.d = 0x00;
		step();
		check("Fig. 55: CE with D=0 skips", cpu.r[2], 0x0033);
		PROGRAM(0x0030, 0xCE, 0x05, 0x72, 0x62);
		cpu.p = 2, cpu.r[2] = 0x0030, cpu.d = 0xF7;
		step();
		check("Fig. 55: CE with D=F7 goes on", cpu.r[2], 0x0031);
		PROGRAM(0x0100, 0xCD, 0x55, 0x25, 0xF2);
		cpu.q = 1;
		step();
		check("CD5525F2 with Q=1 runs F2 next", cpu.r[3], 0x0103);
		PROGRAM(0x0100, 0xCD, 0x55, 0x25, 0xF2);
		step();
		check("CD5525F2 with Q=0 runs 55 next", cpu.r[3], 0x0101);
		// Over FFFF: the address's second byte from 0000; a skip wraps too
		PROGRAM(0xFFFE, 0xC0, 0x45, 0x67);
		step();
		check("LBR at FFFE", cpu.r[3], 0x4567);
		PROGRAM(0xFFFF, 0xC0, 0x45, 0x67);
		step();
		check("LBR at FFFF", cpu.r[3], 0x4567);
		PROGRAM(0xFFFE, 0xC8);
		step();
		check("LSKP at FFFE", cpu.r[3], 0x0001);
		PROGRAM(0xFFFE, 0xCA);
		cpu.d = 0;
		step();
		check("LBNZ not taken at FFFE", cpu.r[3], 0x0001);
		// NOP changes nothing but the program counter
		PROGRAM(0x0100, 0xC4);
		cpu.d = 0x4A, cpu.df = 1, cpu.q = 1, cpu.ie = 1, cpu.t = 0x37;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		check("NOP cycles", step(), 3);
		expect("NOP", &want);
	}
	// SEX and SEP for every register: SEX picks the data pointer; SEP the program counter, the next fetch
	// coming from it
	for (unsigned n = 0; n < 16; n++) {
		snprintf(name, sizeof(name), "SEX %X", n);
		PROGRAM(0x0100, (uint8_t) (0xE0 | n));
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.x = (uint8_t) n;
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		snprintf(name, sizeof(name), "SEP %X", n);
		PROGRAM(0x0100, (uint8_t) (0xD0 | n), 0xF8, 0x33);
		uint16_t const a = cpu.r[n];
		if (n != 3) {
			POKE(a, 0xF8, (uint8_t) (0x40 | n));
		}
		want = cpu;
		want.r[3] = 0x0101;
		want.p = (uint8_t) n;
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		step();
		check(at(name, "then LDI from R(N)"), cpu.d, n == 3 ? 0x33 : 0x40 | n);
		check(at(name, "R(N) counts"), cpu.r[n], n == 3 ? 0x0103 : a + 2);
	}
	// SEQ and REQ: Q set and reset, the machine told when it changes
	{
		PROGRAM(0x0100, 0x7A, 0x7B, 0x7B, 0x7A, 0x31, 0x40);
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		check("REQ cycles", step(), 2);
		expect("REQ with Q reset", &want);
		check("REQ with Q reset changes nothing", bench.qs, 0);
		want.r[3] = 0x0102;
		want.q = 1;
		check("SEQ cycles", step(), 2);
		expect("SEQ", &want);
		check("SEQ tells", bench.qs, 1);
		check("SEQ's level", bench.qLevel, 1);
		step();
		check("SEQ with Q set changes nothing", bench.qs, 1);
		step();
		check("REQ", cpu.q, 0);
		check("REQ tells", bench.qs, 2);
		check("REQ's level", bench.qLevel, 0);
		step();
		check("BQ after REQ", cpu.r[3], 0x0106);
	}
	// SAV: T to M(R(X)); MARK: X and P to T and M(R(2)), P to X, R(2) back one (Fig. 62)
	{
		PROGRAM(0x0100, 0x78);
		cpu.t = 0x4D;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		check("SAV cycles", step(), 2);
		expect("SAV", &want);
		check("SAV stored", bench.mem[0x5850], 0x4D);
		check("SAV writes", bench.writes, 1);
		PROGRAM(0x0100, 0x79);
		cpu.x = 2, cpu.r[2] = 0x0071;
		POKE(0x0070, 0x15, 0xF7, 0x48);
		want = cpu;
		want.r[3] = 0x0101;
		want.t = 0x23;
		want.x = 3;
		want.r[2] = 0x0070;
		check("MARK cycles", step(), 2);
		expect("Fig. 62: MARK", &want);
		check("Fig. 62: M(0071)", bench.mem[0x0071], 0x23);
		check("Fig. 62: M(0070) kept", bench.mem[0x0070], 0x15);
		check("Fig. 62: M(0072) kept", bench.mem[0x0072], 0x48);
		PROGRAM(0x0100, 0x79);
		cpu.r[2] = 0x0000;
		step();
		check("MARK with X 5: T", cpu.t, 0x53);
		check("MARK at 0000", bench.mem[0x0000], 0x53);
		check("MARK wraps R(2)", cpu.r[2], 0xFFFF);
		check("MARK leaves R(X)", cpu.r[5], 0x5850);
	}
	// RET and DIS: X and P from M(R(X)), R(X) on, IE set or reset (Fig. 63)
	for (unsigned dis = 0; dis < 2; dis++) {
		char const* const prefix = dis ? "Fig. 63 with DIS" : "Fig. 63: RET";
		PROGRAM(0x0056, (uint8_t) (0x70 | dis));
		cpu.p = 1, cpu.r[1] = 0x0056, cpu.x = 2, cpu.r[2] = 0x0123, cpu.r[3] = 0x023C, cpu.ie = (uint8_t) dis;
		POKE(0x0121, 0x00, 0x00, 0x43, 0x00);
		struct Cdp1802 want = cpu;
		want.r[1] = 0x0057;
		want.x = 4;
		want.p = 3;
		want.r[2] = 0x0124;
		want.ie = (uint8_t) !dis;
		check(at(prefix, "cycles"), step(), 2);
		expect(prefix, &want);
		check(at(prefix, "writes"), bench.writes, 0);
		check(at(prefix, "reads"), bench.reads, 2);
	}
	// I/O. OUT n: M(R(X)) to the device with N's three bits, R(X) on. INP n: the device's byte into M(R(X))
	// and D, R(X) kept. 68 is an input from no device (see the notes in cdp1802.inc).
	for (unsigned n = 1; n < 8; n++) {
		snprintf(name, sizeof(name), "OUT %u", n);
		PROGRAM(0x0100, (uint8_t) (0x60 | n));
		bench.mem[0x5850] = (uint8_t) (0x30 | n);
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.r[5] = 0x5851;
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		check(at(name, "lines"), bench.outN, n);
		check(at(name, "byte"), bench.outV, 0x30 | n);
		check(at(name, "once"), bench.outs, 1);
		check(at(name, "no input"), bench.ins, 0);
		check(at(name, "reads"), bench.reads, 2);
		check(at(name, "writes"), bench.writes, 0);
	}
	for (unsigned n = 8; n < 16; n++) {
		snprintf(name, sizeof(name), "INP %u (%02X)", n & 7, 0x60 | n);
		PROGRAM(0x0100, (uint8_t) (0x60 | n));
		for (unsigned i = 0; i < 8; i++) {
			bench.in[i] = (uint8_t) (0xB0 | i);
		}
		cpu.df = 1;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.d = (uint8_t) (0xB0 | (n & 7));
		check(at(name, "cycles"), step(), 2);
		expect(name, &want);
		check(at(name, "lines"), bench.inN, n & 7);
		check(at(name, "into M(R(X))"), bench.mem[0x5850], 0xB0 | (n & 7));
		check(at(name, "once"), bench.ins, 1);
		check(at(name, "no output"), bench.outs, 0);
		check(at(name, "writes"), bench.writes, 1);
		check(at(name, "reads"), bench.reads, 1);
	}
	{
		// Figs. 64 and 65: OUT 7 and INP 2 with X 2
		PROGRAM(0x0031, 0x67, 0x6A);
		cpu.x = 2, cpu.r[2] = 0x0033;
		POKE(0x0033, 0x56, 0x78);
		bench.in[2] = 0x27;
		step();
		check("Fig. 64: OUT 7 lines", bench.outN, 7);
		check("Fig. 64: OUT 7 byte", bench.outV, 0x56);
		check("Fig. 64: R(2)", cpu.r[2], 0x0034);
		step();
		check("Fig. 65: INP 2 lines", bench.inN, 2);
		check("Fig. 65: M(0034)", bench.mem[0x0034], 0x27);
		check("Fig. 65: D", cpu.d, 0x27);
		check("Fig. 65: R(2)", cpu.r[2], 0x0034);
		// With X = P an output's byte is the one after it (the manual's E3 61 AD)
		PROGRAM(0x0100, 0xE3, 0x61, 0xAD, 0xF8, 0x11);
		step();
		step();
		check("SEX R3; OUT 1: the immediate byte", bench.outV, 0xAD);
		check("SEX R3; OUT 1: past it", cpu.r[3], 0x0103);
		step();
		check("SEX R3; OUT 1: then LDI", cpu.d, 0x11);
		PROGRAM(0x0100, 0x61);
		cpu.r[5] = 0xFFFF;
		bench.mem[0xFFFF] = 0x9C;
		step();
		check("OUT at FFFF", bench.outV, 0x9C);
		check("OUT wraps R(X)", cpu.r[5], 0x0000);
	}
	// IDL: M(R(0)) on the bus, then the wait, each further Step one execute cycle reading M(R(0)) and
	// fetching nothing, until a DMA cycle ends it and the instruction after IDL runs
	{
		PROGRAM(0x0100, 0x00, 0xF8, 0x5A);
		cpu.r[0] = 0x0300;
		bench.mem[0x0300] = 0x77;
		struct Cdp1802 want = cpu;
		want.r[3] = 0x0101;
		want.mode = CDP1802_IDLE;
		check("IDL cycles", step(), 2);
		expect("IDL", &want);
		check("IDL reads M(R(0))", bench.lastRead, 0x0300);
		check("IDL reads", bench.reads, 2);
		for (int i = 0; i < 3; i++) {
			check("idle cycle", step(), 1);
		}
		expect("idle", &want);
		check("idle cycles read M(R(0))", bench.reads, 5);
		check("idle cycles read at R(0)", bench.lastRead, 0x0300);
		check("idle cycles write nothing", bench.writes, 0);
		check("DMA-out from idle", testDmaOut(&bench, &cpu), 0x77);
		want.r[0] = 0x0301;
		want.mode = CDP1802_RUN;
		expect("DMA-out ends the wait", &want);
		check("then the next instruction", step(), 2);
		check("then LDI", cpu.d, 0x5A);
		// DMA-in ends it too
		PROGRAM(0x0100, 0x00, 0xF8, 0x5A);
		cpu.r[0] = 0x0300;
		step();
		testDmaIn(&bench, &cpu, 0x66);
		check("DMA-in from idle", bench.mem[0x0300], 0x66);
		check("DMA-in ends the wait", cpu.mode, CDP1802_RUN);
		step();
		check("after DMA-in, LDI", cpu.d, 0x5A);
		// An interrupt with IE clear doesn't end it; with IE set it's taken, and the handler's RET comes
		// back to the instruction after IDL
		PROGRAM(0x0100, 0x00, 0xF8, 0x5A);
		POKE(0x0400, 0x22, 0x78, 0x70);
		cpu.r[1] = 0x0400, cpu.r[2] = 0x0500;
		step();
		check("idle: an interrupt with IE clear", testInterrupt(&bench, &cpu), 0);
		check("idle: still waiting", cpu.mode, CDP1802_IDLE);
		check("idle: idle cycle after it", step(), 1);
		cpu.ie = 1;
		check("idle: an interrupt with IE set", testInterrupt(&bench, &cpu), 1);
		check("idle: the interrupt ends the wait", cpu.mode, CDP1802_RUN);
		check("idle: T", cpu.t, 0x53);
		step();
		step();
		step();
		check("idle: RET to X", cpu.x, 5);
		check("idle: RET to P", cpu.p, 3);
		check("idle: RET to the instruction after IDL", cpu.r[3], 0x0101);
		check("idle: RET sets IE", cpu.ie, 1);
		check("idle: R2 back", cpu.r[2], 0x0500);
		step();
		check("idle: then LDI", cpu.d, 0x5A);
	}
	// DMA cycles: R0 points, the byte moves, R0 counts on over 16 bits; nothing else changes
	{
		PROGRAM(0x0100, 0xC4);
		cpu.r[0] = 0xFFFF;
		bench.mem[0xFFFF] = 0xA5;
		cpu.d = 0x12, cpu.df = 1, cpu.ie = 1;
		struct Cdp1802 want = cpu;
		want.r[0] = 0x0000;
		check("DMA-out byte", testDmaOut(&bench, &cpu), 0xA5);
		expect("DMA-out", &want);
		check("DMA-out reads", bench.reads, 1);
		check("DMA-out address", bench.lastRead, 0xFFFF);
		check("DMA-out writes", bench.writes, 0);
		cpu.r[0] = 0x1234;
		want.r[0] = 0x1235;
		testDmaIn(&bench, &cpu, 0x6B);
		expect("DMA-in", &want);
		check("DMA-in byte", bench.mem[0x1234], 0x6B);
		check("DMA-in writes", bench.writes, 1);
		check("DMA-in reads nothing", bench.reads, 1);
		cpu.r[0] = 0xFFFF;
		testDmaIn(&bench, &cpu, 0x6C);
		check("DMA-in at FFFF", bench.mem[0xFFFF], 0x6C);
		check("DMA-in wraps", cpu.r[0], 0x0000);
	}
	// The interrupt cycle with IE set: X and P to T, X = 2, P = 1, IE = 0, nothing else (Fig. 61); with IE
	// clear nothing at all, so a second can't follow the first
	{
		PROGRAM(0x023C, 0xC4);
		cpu.x = 4, cpu.r[1] = 0x0056, cpu.r[2] = 0x0124, cpu.ie = 1, cpu.d = 0x99, cpu.df = 1;
		struct Cdp1802 want = cpu;
		want.t = 0x43;
		want.x = 2;
		want.p = 1;
		want.ie = 0;
		check("Fig. 61: interrupt cycles", testInterrupt(&bench, &cpu), 1);
		expect("Fig. 61: interrupt", &want);
		check("interrupt: no memory", bench.reads + bench.writes, 0);
		check("a second interrupt", testInterrupt(&bench, &cpu), 0);
		expect("a second interrupt changes nothing", &want);
		PROGRAM(0x0100, 0xC4);
		want = cpu;
		check("interrupt with IE clear", testInterrupt(&bench, &cpu), 0);
		expect("interrupt with IE clear", &want);
	}
	// The CDP1861 data sheet's interrupt routine for its 64 by 128 display (Fig. 8): from the interrupt
	// cycle 29 cycles to the first DMA burst, with R0 at the display, D, X and P restored and IE set again
	{
		PROGRAM(0x0200, 0xE2, 0xE2, 0xE2);
		POKE(0x0010, 0x72, 0x70, 0xC4, 0x22, 0x78, 0x22, 0x52, 0xE2, 0xE2, 0xF8, 0x03, 0xB0, 0xF8, 0x00, 0xA0,
			0x30, 0x10);
		for (unsigned i = 0; i < 8; i++) {
			bench.mem[0x0300 + i] = (uint8_t) (0xD0 + i);
		}
		cpu.x = 2, cpu.r[1] = 0x0012, cpu.r[2] = 0x00F0, cpu.d = 0x77, cpu.df = 1, cpu.ie = 1;
		int cycles = testInterrupt(&bench, &cpu), steps = 0;
		check("Fig. 8: the interrupt cycle", cycles, 1);
		while (cpu.p != 3 && steps < 100) {
			cycles += step();
			steps++;
		}
		check("Fig. 8: cycles after the interrupt cycle", cycles - 1, 29);
		check("Fig. 8: instructions", steps, 14);
		check("Fig. 8: R0 at the display", cpu.r[0], 0x0300);
		check("Fig. 8: D restored", cpu.d, 0x77);
		check("Fig. 8: X", cpu.x, 2);
		check("Fig. 8: IE", cpu.ie, 1);
		check("Fig. 8: R2", cpu.r[2], 0x00F0);
		check("Fig. 8: R1 ready for the next", cpu.r[1], 0x0012);
		check("Fig. 8: back where it was", cpu.r[3], 0x0200);
		for (unsigned i = 0; i < 8; i++) {
			snprintf(name, sizeof(name), "Fig. 8: DMA-out %u", i);
			check(name, testDmaOut(&bench, &cpu), 0xD0 + i);
		}
		check("Fig. 8: R0 after the burst", cpu.r[0], 0x0308);
	}
	// The machine loop: DMA-OUT asserted through a line's cycles 2-9. With 2-cycle instructions whose
	// execute cycle is cycle 2, the eight DMA-out cycles are cycles 3-10; a 3-cycle NOP there holds them
	// off a cycle (the CDP1861 data sheet's reason for keeping the main program to 2-cycle instructions).
	{
		int dmaAt[16];
		PROGRAM(0x0100, 0xE2, 0xE2, 0xE2, 0xE2, 0xE2, 0xE2);
		int dmas = runLine(1, 15, dmaAt);
		check("line: DMA-out cycles", dmas, 8);
		for (int i = 0; i < 8 && i < dmas; i++) {
			snprintf(name, sizeof(name), "line: DMA-out %d at cycle", i);
			check(name, dmaAt[i], 3 + i);
		}
		check("line: instructions after the burst", cpu.r[3], 0x0103);
		PROGRAM(0x0100, 0xC4, 0xE2, 0xE2, 0xE2, 0xE2);
		dmas = runLine(1, 15, dmaAt);
		check("line with NOP: the burst a cycle late", dmas > 0 ? dmaAt[0] : -1, 4);
	}
	// Reset: Q reset (the machine told), IE set; the initialization cycle (the next Step, 1 cycle) puts X
	// and P in T and clears X, P and R0; interrupts are held off until an instruction or DMA cycle has run.
	// The manual's 71 00 at 0000 then turns IE off.
	{
		PROGRAM(0x0100, 0xC4);
		POKE(0x0000, 0x71, 0x00, 0xF8, 0x12);
		cpu.q = 1, cpu.ie = 0, cpu.d = 0x55, cpu.df = 1, cpu.t = 0x99, cpu.mode = CDP1802_IDLE;
		struct Cdp1802 want = cpu;
		want.q = 0;
		want.ie = 1;
		want.mode = CDP1802_RESET;
		testReset(&bench, &cpu);
		expect("reset", &want);
		check("reset tells Q", bench.qs, 1);
		check("reset's Q level", bench.qLevel, 0);
		check("no interrupt in reset", testInterrupt(&bench, &cpu), 0);
		want.t = 0x53;
		want.x = want.p = 0;
		want.r[0] = 0x0000;
		want.mode = CDP1802_START;
		check("initialization cycle", step(), 1);
		expect("initialization cycle", &want);
		check("initialization cycle: no memory", bench.reads + bench.writes, 0);
		check("no interrupt after the initialization cycle", testInterrupt(&bench, &cpu), 0);
		check("first instruction cycles", step(), 2);
		check("DIS from 0000 reads 0001", bench.lastRead, 0x0001);
		check("71 00: R0", cpu.r[0], 0x0002);
		check("71 00: X", cpu.x, 0);
		check("71 00: P", cpu.p, 0);
		check("71 00: IE", cpu.ie, 0);
		check("71 00: running", cpu.mode, CDP1802_RUN);
		step();
		check("then LDI", cpu.d, 0x12);
		// Once an instruction has run, an interrupt is taken
		PROGRAM(0x0100, 0xC4);
		POKE(0x0000, 0xC4);
		testReset(&bench, &cpu);
		check("reset with Q reset tells nothing", bench.qs, 0);
		step();
		step();
		check("an interrupt after the first instruction", testInterrupt(&bench, &cpu), 1);
		// ... and once a DMA cycle has
		PROGRAM(0x0100, 0xC4);
		testReset(&bench, &cpu);
		step();
		check("DMA-out after the initialization cycle reads 0000", testDmaOut(&bench, &cpu), 0x00);
		check("DMA-out from R0 cleared", cpu.r[0], 0x0001);
		check("an interrupt after the DMA cycle", testInterrupt(&bench, &cpu), 1);
		// A DMA cycle in reset (which a machine shouldn't ask for) moves its byte and leaves the
		// initialization cycle to come
		PROGRAM(0x0100, 0xC4);
		testReset(&bench, &cpu);
		testDmaIn(&bench, &cpu, 0x42);
		check("DMA-in in reset", bench.mem[0x0800], 0x42);
		check("DMA-in in reset: still reset", cpu.mode, CDP1802_RESET);
		check("DMA-in in reset: then the initialization cycle", step(), 1);
	}
	// Save states: a saved one kept as it is, a crafted one put in range
	{
		for (uint8_t mode = CDP1802_RUN; mode <= CDP1802_START; mode++) {
			PROGRAM(0x4567, 0xC4);
			cpu.p = 15, cpu.x = 9, cpu.d = 0xFF, cpu.df = 1, cpu.t = 0xFF, cpu.ie = 1, cpu.q = 1, cpu.mode = mode;
			struct Cdp1802 const saved = cpu;
			testLoaded(&cpu);
			snprintf(name, sizeof(name), "a saved state in mode %u is kept", (unsigned) mode);
			check(name, memcmp(&cpu, &saved, sizeof(cpu)), 0);
		}
		PROGRAM(0x4567, 0xC4);
		cpu.p = 0xF7, cpu.x = 0x2C, cpu.df = 2, cpu.ie = 0x80, cpu.q = 3, cpu.mode = 9;
		testLoaded(&cpu);
		check("crafted P", cpu.p, 7);
		check("crafted X", cpu.x, 0xC);
		check("crafted DF", cpu.df, 1);
		check("crafted IE", cpu.ie, 1);
		check("crafted Q", cpu.q, 1);
		check("crafted mode", cpu.mode, CDP1802_RUN);
		cpu.d = 0xFF;
		cpu.r[0xC] = 0x0300;
		POKE(0x0700, 0x74);
		cpu.r[7] = 0x0700;
		step();
		check("a crafted state runs: ADC with DF 1", cpu.d, 0x00);
		check("a crafted state runs: carry", cpu.df, 1);
	}
	// Table II's cycles, and the instructions' lengths, for every opcode with R3 the program counter and
	// R5 the data pointer (an instruction on R3 moves it itself, so its length isn't checked)
	{
		int covered = 0;
		int seen[256] = { 0 };
		for (unsigned i = 0; i < sizeof(table2) / sizeof(table2[0]); i++) {
			for (unsigned k = 0; k < table2[i].count; k++) {
				uint8_t const op = (uint8_t) (table2[i].op + k);
				snprintf(name, sizeof(name), "%s (%02X)", table2[i].name, op);
				covered++;
				seen[op]++;
				PROGRAM(0x0100, op, 0x00, 0x00);
				check(at(name, "cycles"), step(), table2[i].cycles);
				int const onR3 = op == 0x13 || op == 0x23 || op == 0x43 || op == 0xA3 || op == 0xB3;
				if (table2[i].bytes && !onR3) {
					check(at(name, "length"), cpu.r[3], 0x0100 + table2[i].bytes);
				}
				check(at(name, "mode"), cpu.mode, op == 0x00 ? CDP1802_IDLE : CDP1802_RUN);
			}
		}
		check("opcodes covered", covered, 256);
		for (unsigned op = 0; op < 256; op++) {
			if (seen[op] != 1) {
				snprintf(name, sizeof(name), "opcode %02X in Table II", op);
				check(name, seen[op], 1);
			}
		}
	}
	check("pin arguments with side effects", twice, 0);
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
