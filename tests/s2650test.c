/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 2650's instructions against Signetics' 2650 Microprocessor manual (1975): what each does and its
// condition code, carry, interdigit carry and overflow (with WC and COM), every addressing mode, the 8K
// pages (the program counter and operand addresses wrap within them), Table 2's cycles (two more for an
// indirect address), the stack and its wrap, the program status instructions, the branch forms, I/O,
// HALT, interrupts, reset and save states. Prints what's wrong; exits 1 if anything is.
#include "s2650/s2650.h"

#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t mem[0x8000];
	// What the inputs give
	uint8_t redc, redd, sense, intreq, vector, rede[256];
	// The interrupt request kept through INTACK (else the device drops it there)
	bool hold;
	// The outputs seen (-1: none), INTACKs, memory reads and writes
	int wrtc, wrtd, redePort, wrtePort, wrteValue, acks, reads, writes;
};

// Accesses outside the 15 bits
static int wild;

static uint8_t benchRead(struct Bench* m, unsigned a) {
	m->reads++;
	wild += a > 0x7FFF;
	return m->mem[a & 0x7FFF];
}

static void benchWrite(struct Bench* m, unsigned a, uint8_t v) {
	m->writes++;
	wild += a > 0x7FFF;
	m->mem[a & 0x7FFF] = v;
}

static uint8_t benchRede(struct Bench* m, unsigned port) {
	m->redePort = (int) port;
	return m->rede[port & 0xFF];
}

static void benchWrte(struct Bench* m, unsigned port, uint8_t v) {
	m->wrtePort = (int) port;
	m->wrteValue = v;
}

static uint8_t benchVector(struct Bench* m) {
	m->acks++;
	if (!m->hold) {
		m->intreq = 0;
	}
	return m->vector;
}

#define S2650_NAME(x) test##x
#define S2650_BUS struct Bench
#define S2650_READ(m, a) benchRead(m, a)
#define S2650_WRITE(m, a, v) benchWrite(m, a, v)
#define S2650_REDC(m) (m)->redc
#define S2650_REDD(m) (m)->redd
#define S2650_WRTC(m, v) ((m)->wrtc = (v))
#define S2650_WRTD(m, v) ((m)->wrtd = (v))
#define S2650_REDE(m, port) benchRede(m, port)
#define S2650_WRTE(m, port, v) benchWrte(m, port, v)
#define S2650_SENSE(m) (m)->sense
#define S2650_INTREQ(m) (m)->intreq
#define S2650_VECTOR(m) benchVector(m)
#include "s2650/s2650.inc"

static int failures, checks;
static struct Bench bench;
static struct S2650 cpu;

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

// Bytes at a, on from the page's end to its start
static void poke(uint16_t a, const uint8_t* bytes, size_t n) {
	for (size_t i = 0; i < n; i++) {
		bench.mem[(a & 0x6000) | ((a + i) & 0x1FFF)] = bytes[i];
	}
}

// A program at address at, a fresh chip there (bank 0, PSU and PSL clear)
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	bench.wrtc = bench.wrtd = bench.redePort = bench.wrtePort = bench.wrteValue = -1;
	memset(&cpu, 0, sizeof(cpu));
	cpu.pc = at;
	poke(at, bytes, n);
}

#define PROGRAM(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; load(at, p_, sizeof(p_)); } while (0)
#define POKE(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; poke(at, p_, sizeof(p_)); } while (0)

static int step(void) {
	return testStep(&bench, &cpu);
}

// The condition code: 1 positive (or greater), 0 zero (equal, all selected bits set), 2 negative (less,
// not all set)
enum { ZERO = 0, POS = 1, NEG = 2 };

static int cc(void) {
	return cpu.psl >> 6;
}

static int flag(int bit) {
	return (cpu.psl & bit) != 0;
}

#define SP() (cpu.psu & S2650_SP)

// C, IDC and OVF after an instruction; -1 wants what PSL had before it
static void flags(const char* prefix, uint8_t before, int c, int idc, int ovf) {
	check(at(prefix, "C"), flag(S2650_C), c < 0 ? (before & S2650_C) != 0 : c);
	check(at(prefix, "IDC"), flag(S2650_IDC), idc < 0 ? (before & S2650_IDC) != 0 : idc);
	check(at(prefix, "OVF"), flag(S2650_OVF), ovf < 0 ? (before & S2650_OVF) != 0 : ovf);
}

// One arithmetic group instruction (function f, bits 7-5) on a and b in each of its four forms: Z (R0
// with R1), I (R1 with the immediate byte), R (R2 with the byte at a relative address) and A (R3 with
// the byte at an absolute one), from PSL psl. Checks the register, the condition code, C, IDC and OVF,
// that b is left where it was, the program counter and the cycles.
static void alu(const char* name, unsigned f, uint8_t a, uint8_t b, uint8_t psl, int want, int wantCc, int c,
	int idc, int ovf) {
	static const char* const forms[4] = { "Z", "I", "R", "A" };
	static const int cycles[4] = { 2, 2, 3, 4 }, length[4] = { 1, 2, 2, 3 };
	for (unsigned form = 0; form < 4; form++) {
		char prefix[64];
		snprintf(prefix, sizeof(prefix), "%s%s %02X,%02X", name, forms[form], a, b);
		unsigned const dest = form;
		uint8_t const bytes[3] = {
			(uint8_t) (f << 5 | form << 2 | (form == 0 ? 1 : form)),
			form == 1 ? b : form == 2 ? 0x02 : form == 3 ? 0x01 : 0x00, form == 3 ? 0x50 : 0x00
		};
		load(0x0100, bytes, 3);
		bench.mem[0x0104] = bench.mem[0x0150] = b;
		cpu.psl = psl;
		cpu.r[dest] = a;
		if (form == 0) {
			cpu.r[1] = b;
		}
		check(at(prefix, "cycles"), step(), cycles[form]);
		check(at(prefix, "result"), cpu.r[dest], want);
		check(at(prefix, "CC"), cc(), wantCc);
		flags(prefix, psl, c, idc, ovf);
		check(at(prefix, "WC, COM and RS kept"), cpu.psl & (S2650_WC | S2650_COM | S2650_RS),
			psl & (S2650_WC | S2650_COM | S2650_RS));
		check(at(prefix, "operand kept"), form == 0 ? cpu.r[1] : form == 2 ? bench.mem[0x0104] : bench.mem[0x0150], b);
		check(at(prefix, "PC"), cpu.pc, 0x0100 + length[form]);
	}
}

// Table 2's cycles: the instructions by first opcode, how many opcodes they take, their cycles and
// bytes (0 for those that may branch)
static const struct {
	const char* name;
	uint8_t op, count, cycles, bytes;
} table2[] = {
	{ "LODZ", 0x00, 4, 2, 1 }, { "LODI", 0x04, 4, 2, 2 }, { "LODR", 0x08, 4, 3, 2 }, { "LODA", 0x0C, 4, 4, 3 },
	{ "SPSU", 0x12, 1, 2, 1 }, { "SPSL", 0x13, 1, 2, 1 }, { "RETC", 0x14, 4, 3, 0 }, { "BCTR", 0x18, 4, 3, 0 },
	{ "BCTA", 0x1C, 4, 3, 0 }, { "EORZ", 0x20, 4, 2, 1 }, { "EORI", 0x24, 4, 2, 2 }, { "EORR", 0x28, 4, 3, 2 },
	{ "EORA", 0x2C, 4, 4, 3 }, { "REDC", 0x30, 4, 2, 1 }, { "RETE", 0x34, 4, 3, 0 }, { "BSTR", 0x38, 4, 3, 0 },
	{ "BSTA", 0x3C, 4, 3, 0 }, { "HALT", 0x40, 1, 2, 1 }, { "ANDZ", 0x41, 3, 2, 1 }, { "ANDI", 0x44, 4, 2, 2 },
	{ "ANDR", 0x48, 4, 3, 2 }, { "ANDA", 0x4C, 4, 4, 3 }, { "RRR", 0x50, 4, 2, 1 }, { "REDE", 0x54, 4, 3, 2 },
	{ "BRNR", 0x58, 4, 3, 0 }, { "BRNA", 0x5C, 4, 3, 0 }, { "IORZ", 0x60, 4, 2, 1 }, { "IORI", 0x64, 4, 2, 2 },
	{ "IORR", 0x68, 4, 3, 2 }, { "IORA", 0x6C, 4, 4, 3 }, { "REDD", 0x70, 4, 2, 1 }, { "CPSU", 0x74, 1, 3, 2 },
	{ "CPSL", 0x75, 1, 3, 2 }, { "PPSU", 0x76, 1, 3, 2 }, { "PPSL", 0x77, 1, 3, 2 }, { "BSNR", 0x78, 4, 3, 0 },
	{ "BSNA", 0x7C, 4, 3, 0 }, { "ADDZ", 0x80, 4, 2, 1 }, { "ADDI", 0x84, 4, 2, 2 }, { "ADDR", 0x88, 4, 3, 2 },
	{ "ADDA", 0x8C, 4, 4, 3 }, { "LPSU", 0x92, 1, 2, 1 }, { "LPSL", 0x93, 1, 2, 1 }, { "DAR", 0x94, 4, 3, 1 },
	{ "BCFR", 0x98, 3, 3, 0 }, { "ZBRR", 0x9B, 1, 3, 0 }, { "BCFA", 0x9C, 3, 3, 0 }, { "BXA", 0x9F, 1, 3, 0 },
	{ "SUBZ", 0xA0, 4, 2, 1 }, { "SUBI", 0xA4, 4, 2, 2 }, { "SUBR", 0xA8, 4, 3, 2 }, { "SUBA", 0xAC, 4, 4, 3 },
	{ "WRTC", 0xB0, 4, 2, 1 }, { "TPSU", 0xB4, 1, 3, 2 }, { "TPSL", 0xB5, 1, 3, 2 }, { "BSFR", 0xB8, 3, 3, 0 },
	{ "ZBSR", 0xBB, 1, 3, 0 }, { "BSFA", 0xBC, 3, 3, 0 }, { "BSXA", 0xBF, 1, 3, 0 }, { "NOP", 0xC0, 1, 2, 1 },
	{ "STRZ", 0xC1, 3, 2, 1 }, { "STRR", 0xC8, 4, 3, 2 }, { "STRA", 0xCC, 4, 4, 3 }, { "RRL", 0xD0, 4, 2, 1 },
	{ "WRTE", 0xD4, 4, 3, 2 }, { "BIRR", 0xD8, 4, 3, 0 }, { "BIRA", 0xDC, 4, 3, 0 }, { "COMZ", 0xE0, 4, 2, 1 },
	{ "COMI", 0xE4, 4, 2, 2 }, { "COMR", 0xE8, 4, 3, 2 }, { "COMA", 0xEC, 4, 4, 3 }, { "WRTD", 0xF0, 4, 2, 1 },
	{ "TMI", 0xF4, 4, 3, 2 }, { "BDRR", 0xF8, 4, 3, 0 }, { "BDRA", 0xFC, 4, 3, 0 },
	// What the manual doesn't list (see the notes in s2650.inc)
	{ "undefined", 0x10, 2, 2, 1 }, { "undefined", 0x90, 2, 2, 1 }, { "undefined", 0xB6, 2, 2, 1 },
	{ "undefined", 0xC4, 4, 2, 1 },
};

// Whether a branch is taken with every register 0 and the condition code 00, by the manual's
// descriptions: on condition true with v 0 or 3, on condition false with v 1 or 2, never on a register
// non-zero, always on incrementing (to 1) or decrementing (to FF) one, and always for ZBRR, ZBSR, BXA and
// BSXA
static int takenFromZero(uint8_t op) {
	unsigned const f = op >> 5, v = op & 3;
	if (f == 0 || f == 1) {
		return v == 0 || v == 3;
	}
	if (f == 4 || f == 5) {
		return v != 0;
	}
	return f >= 6;
}

int main(void) {
	// Loads, stores to registers and the condition code: positive 01, zero 00, negative 10. C, IDC and
	// OVF are left.
	{
		PROGRAM(0x0100, 0x05, 0x80, 0x06, 0x00, 0x07, 0x7F, 0x01, 0xC2, 0x04, 0x00, 0xC3, 0x04, 0x05, 0x00);
		cpu.psl = S2650_IDC | S2650_OVF | S2650_C;
		check("LODI cycles", step(), 2);
		check("LODI,R1 80", cpu.r[1], 0x80);
		check("LODI 80 CC", cc(), NEG);
		step();
		check("LODI,R2 0", cpu.r[2], 0);
		check("LODI 0 CC", cc(), ZERO);
		step();
		check("LODI,R3 7F", cpu.r[3], 0x7F);
		check("LODI 7F CC", cc(), POS);
		check("LODZ cycles", step(), 2);
		check("LODZ R1", cpu.r[0], 0x80);
		check("LODZ CC", cc(), NEG);
		check("STRZ cycles", step(), 2);
		check("STRZ R2", cpu.r[2], 0x80);
		check("STRZ sets CC", cc(), NEG);
		step();
		step();
		check("STRZ R3 from R0 0", cpu.r[3], 0);
		check("STRZ 0 CC", cc(), ZERO);
		step();
		step();
		check("LODZ 0 (00) keeps R0", cpu.r[0], 5);
		check("LODZ 0 sets CC", cc(), POS);
		check("loads leave C, IDC and OVF", cpu.psl & 0x3F, S2650_IDC | S2650_OVF | S2650_C);
		check("PC after loads", cpu.pc, 0x010E);
		check("loads don't write memory", bench.writes, 0);
	}
	// The arithmetic group in its four forms. Add: C from bit 7's carry, IDC from bit 3's, OVF for two
	// inputs of one sign and a sum of the other; with WC the carry is added.
	alu("ADD", 4, 0x7C, 0x40, 0, 0xBC, NEG, 0, 0, 1);   // the manual's +124 and +64
	alu("ADD", 4, 0x01, 0xFF, 0, 0x00, ZERO, 1, 1, 0);
	alu("ADD", 4, 0x0E, 0x01, S2650_WC | S2650_C, 0x10, POS, 0, 1, 0);
	alu("ADD", 4, 0x0E, 0x01, S2650_C, 0x0F, POS, 0, 0, 0);   // no WC: C not added, and cleared
	alu("ADD", 4, 0x80, 0x80, S2650_IDC, 0x00, ZERO, 1, 0, 1);
	alu("ADD", 4, 0x7F, 0x00, S2650_WC | S2650_C | S2650_OVF, 0x80, NEG, 0, 1, 1);
	alu("ADD", 4, 0xFF, 0xFF, S2650_WC | S2650_C, 0xFF, NEG, 1, 1, 0);
	alu("ADD", 4, 0x22, 0x33, S2650_C | S2650_IDC | S2650_OVF, 0x55, POS, 0, 0, 0);
	// Subtract: the complement added, C set for no borrow; with WC a C of 0 borrows one more. IDC is bit
	// 3's carry the same way (DAR's table).
	alu("SUB", 5, 0x42, 0x15, 0, 0x2D, POS, 1, 0, 0);
	alu("SUB", 5, 0x00, 0x01, S2650_C, 0xFF, NEG, 0, 0, 0);
	alu("SUB", 5, 0x10, 0x01, S2650_WC, 0x0E, POS, 1, 0, 0);
	alu("SUB", 5, 0x10, 0x01, S2650_WC | S2650_C, 0x0F, POS, 1, 0, 0);
	alu("SUB", 5, 0x10, 0x01, 0, 0x0F, POS, 1, 0, 0);   // no WC: a C of 0 doesn't borrow
	alu("SUB", 5, 0x80, 0x01, 0, 0x7F, POS, 1, 0, 1);
	alu("SUB", 5, 0x7F, 0xFF, 0, 0x80, NEG, 0, 1, 1);
	alu("SUB", 5, 0x05, 0x05, S2650_OVF, 0x00, ZERO, 1, 1, 0);
	alu("SUB", 5, 0x00, 0x00, S2650_WC, 0xFF, NEG, 0, 0, 0);   // the carry table's first row
	alu("SUB", 5, 0x01, 0x00, S2650_WC, 0x00, ZERO, 1, 1, 0);   // its fifth
	// The logical functions and load set only the condition code
	alu("AND", 2, 0xF0, 0x0F, S2650_C | S2650_IDC | S2650_OVF, 0x00, ZERO, -1, -1, -1);
	alu("AND", 2, 0xF3, 0x8F, 0, 0x83, NEG, -1, -1, -1);
	alu("AND", 2, 0x7F, 0x41, S2650_WC | S2650_COM, 0x41, POS, -1, -1, -1);
	alu("IOR", 3, 0x00, 0x00, S2650_C | S2650_IDC | S2650_OVF, 0x00, ZERO, -1, -1, -1);
	alu("IOR", 3, 0x40, 0x01, 0, 0x41, POS, -1, -1, -1);
	alu("IOR", 3, 0x40, 0x80, S2650_OVF, 0xC0, NEG, -1, -1, -1);
	alu("EOR", 1, 0xF0, 0xFF, S2650_C | S2650_IDC | S2650_OVF, 0x0F, POS, -1, -1, -1);
	alu("EOR", 1, 0x5A, 0x5A, 0, 0x00, ZERO, -1, -1, -1);
	alu("EOR", 1, 0x01, 0x81, S2650_WC, 0x80, NEG, -1, -1, -1);
	alu("LOD", 0, 0x55, 0x80, S2650_C | S2650_IDC | S2650_OVF, 0x80, NEG, -1, -1, -1);
	alu("LOD", 0, 0x55, 0x00, 0, 0x00, ZERO, -1, -1, -1);
	alu("LOD", 0, 0x00, 0x7F, S2650_WC, 0x7F, POS, -1, -1, -1);
	// Compare: 01 if the register is greater, 00 equal, 10 less; two's complement numbers with COM clear,
	// unsigned ones with it set. Nothing else changes.
	alu("COM", 7, 0xFF, 0x01, S2650_C, 0xFF, NEG, -1, -1, -1);
	alu("COM", 7, 0xFF, 0x01, S2650_COM | S2650_IDC, 0xFF, POS, -1, -1, -1);
	alu("COM", 7, 0x01, 0xFF, S2650_OVF, 0x01, POS, -1, -1, -1);
	alu("COM", 7, 0x01, 0xFF, S2650_COM, 0x01, NEG, -1, -1, -1);
	alu("COM", 7, 0x80, 0x7F, 0, 0x80, NEG, -1, -1, -1);
	alu("COM", 7, 0x80, 0x7F, S2650_COM, 0x80, POS, -1, -1, -1);
	alu("COM", 7, 0x33, 0x33, S2650_COM, 0x33, ZERO, -1, -1, -1);
	alu("COM", 7, 0x90, 0x90, 0, 0x90, ZERO, -1, -1, -1);
	alu("COM", 7, 0x10, 0x20, 0, 0x10, NEG, -1, -1, -1);
	// R0 as its own operand: EORZ, IORZ, ADDZ, SUBZ, COMZ 0
	{
		PROGRAM(0x0100, 0x60, 0x80, 0xA0, 0xE0, 0x20);
		cpu.r[0] = 0x91;
		step();
		check("IORZ 0", cpu.r[0], 0x91);
		check("IORZ 0 CC", cc(), NEG);
		step();
		check("ADDZ 0 doubles R0", cpu.r[0], 0x22);
		check("ADDZ 0 C", flag(S2650_C), 1);
		check("ADDZ 0 OVF", flag(S2650_OVF), 1);
		step();
		check("SUBZ 0", cpu.r[0], 0);
		check("SUBZ 0 C", flag(S2650_C), 1);
		check("SUBZ 0 IDC", flag(S2650_IDC), 1);
		cpu.r[0] = 0x80;
		step();
		check("COMZ 0", cc(), ZERO);
		step();
		check("EORZ 0", cpu.r[0], 0);
		check("EORZ 0 CC", cc(), ZERO);
	}
	// The register bank: RS picks R1-R3 or R1'-R3'; R0 is shared
	{
		PROGRAM(0x0100, 0x05, 0x11, 0x77, 0x10, 0x05, 0x22, 0x06, 0x33, 0x01, 0x81, 0xC3, 0x75, 0x10, 0x02);
		step();
		step();   // PPSL RS
		step();
		check("LODI,R1 in bank 0", cpu.r[1], 0x11);
		check("LODI,R1 in bank 1 is R1'", cpu.r[4], 0x22);
		step();
		check("LODI,R2 in bank 1 is R2'", cpu.r[5], 0x33);
		check("bank 1 leaves R2", cpu.r[2], 0);
		step();
		check("LODZ R1 in bank 1", cpu.r[0], 0x22);
		step();
		check("ADDZ R1 in bank 1", cpu.r[0], 0x44);
		step();
		check("STRZ R3 in bank 1 is R3'", cpu.r[6], 0x44);
		check("STRZ R3 in bank 1 leaves R3", cpu.r[3], 0);
		step();   // CPSL RS
		step();
		check("LODZ R2 back in bank 0", cpu.r[0], 0);
	}
	// Relative addresses: bits 6-0 of the second byte from the byte after the instruction, within the page
	{
		PROGRAM(0x0200, 0x09, 0x10, 0x0A, 0x7E, 0xC9, 0x3F, 0x0B, 0x40);
		POKE(0x0212, 0xC3);
		POKE(0x01C8, 0x44);
		check("LODR cycles", step(), 3);
		check("LODR +16", cpu.r[1], 0xC3);
		check("LODR CC", cc(), NEG);
		step();
		check("LODR -2 reads its own opcode", cpu.r[2], 0x0A);
		check("STRR cycles", step(), 3);
		check("STRR +63", bench.mem[0x0245], 0xC3);
		check("STRR leaves CC", cc(), POS);
		step();
		check("LODR -64", cpu.r[3], 0x44);
		check("PC after", cpu.pc, 0x0208);
		// Appendix F, note 5: LODR,R2 $+16 at 1FFC reads 000C of the same page (here page 1)
		PROGRAM(0x3FFC, 0x0A, 0x0E);
		POKE(0x200C, 0x5A);
		POKE(0x400C, 0xEE);
		step();
		check("LODR over the page's end wraps to its start", cpu.r[2], 0x5A);
		check("PC after", cpu.pc, 0x3FFE);
		PROGRAM(0x6004, 0x0A, 0x40);
		POKE(0x7FC6, 0x6B);
		step();
		check("LODR back over the page's start wraps to its end", cpu.r[2], 0x6B);
		// The manual's second indirect example: LODR,R2 *(+5) at 10, the address 0128 at 17-18
		PROGRAM(0x0010, 0x0A, 0x85);
		POKE(0x0017, 0x01, 0x28);
		POKE(0x0128, 0x67);
		check("LODR indirect cycles", step(), 5);
		check("LODR indirect", cpu.r[2], 0x67);
		check("LODR indirect PC", cpu.pc, 0x0012);
		check("LODR indirect reads", bench.reads, 5);
		// An indirect address reaches any page (its bit 15 unused); the program's page stays
		PROGRAM(0x0010, 0x0A, 0x85);
		POKE(0x0017, 0xC1, 0x28);
		POKE(0x4128, 0x3E);
		step();
		check("LODR indirect into page 2", cpu.r[2], 0x3E);
		check("LODR indirect leaves the page", cpu.pc, 0x0012);
		PROGRAM(0x0010, 0xCA, 0x85);
		POKE(0x0017, 0x61, 0x28);
		cpu.r[2] = 0x99;
		check("STRR indirect cycles", step(), 5);
		check("STRR indirect into page 3", bench.mem[0x6128], 0x99);
	}
	// Absolute addresses: bits 4-0 of the first byte and the second, in the instruction's page; bit 7
	// indirect; bits 6-5 the index control
	{
		PROGRAM(0x0300, 0x0D, 0x04, 0x50);
		POKE(0x0450, 0x12);
		check("LODA cycles", step(), 4);
		check("LODA", cpu.r[1], 0x12);
		check("LODA CC", cc(), POS);
		check("LODA PC", cpu.pc, 0x0303);
		PROGRAM(0x4300, 0x0D, 0x04, 0x50, 0x0E, 0x1F, 0xFF);
		POKE(0x4450, 0x34);
		POKE(0x0450, 0x99);
		POKE(0x5FFF, 0x56);
		step();
		check("LODA in the instruction's page", cpu.r[1], 0x34);
		step();
		check("LODA's 13 bits", cpu.r[2], 0x56);
		// The manual's first indirect example: LODA,R2 *51 at 10, the address 0128 at 51-52
		PROGRAM(0x0010, 0x0E, 0x80, 0x51);
		POKE(0x0051, 0x01, 0x28);
		POKE(0x0128, 0x67);
		check("LODA indirect cycles", step(), 6);
		check("LODA indirect", cpu.r[2], 0x67);
		check("LODA indirect PC", cpu.pc, 0x0013);
		PROGRAM(0x4010, 0x0E, 0x80, 0x51);
		POKE(0x4051, 0x01, 0x28);
		POKE(0x0128, 0x5D);
		step();
		check("LODA indirect from page 2's pointer into page 0", cpu.r[2], 0x5D);
		check("LODA indirect leaves the page", cpu.pc, 0x4013);
		// An indirect address at a page's last byte: its second byte from the page's first
		PROGRAM(0x0600, 0x0D, 0x9F, 0xFF);
		POKE(0x1FFF, 0x01);
		POKE(0x0000, 0x30);
		POKE(0x2000, 0x50);
		POKE(0x0130, 0xAB);
		POKE(0x0150, 0xCD);
		step();
		check("indirect address over the page's end", cpu.r[1], 0xAB);
		// Indexed: the register field is the index, R0 the register worked on
		PROGRAM(0x0400, 0x0D, 0x64, 0x50);
		POKE(0x0460, 0x21);
		cpu.r[1] = 0x10;
		check("indexed cycles", step(), 4);
		check("indexed loads R0", cpu.r[0], 0x21);
		check("indexed leaves the index", cpu.r[1], 0x10);
		check("indexed CC", cc(), POS);
		PROGRAM(0x0400, 0x0D, 0x24, 0x50);
		POKE(0x0460, 0x22);
		cpu.r[1] = 0x0F;
		check("auto-increment cycles", step(), 4);
		check("auto-increment first", cpu.r[0], 0x22);
		check("auto-increment", cpu.r[1], 0x10);
		PROGRAM(0x0400, 0x0D, 0x44, 0x50);
		POKE(0x0460, 0x23);
		cpu.r[1] = 0x11;
		step();
		check("auto-decrement first", cpu.r[0], 0x23);
		check("auto-decrement", cpu.r[1], 0x10);
		PROGRAM(0x0400, 0x0D, 0x24, 0x50);
		POKE(0x0450, 0x24);
		cpu.r[1] = 0xFF;
		step();
		check("auto-increment from FF", cpu.r[1], 0x00);
		check("auto-increment from FF indexes 0", cpu.r[0], 0x24);
		PROGRAM(0x0400, 0x0D, 0x44, 0x50);
		POKE(0x054F, 0x25);
		step();
		check("auto-decrement from 0", cpu.r[1], 0xFF);
		check("auto-decrement from 0 indexes FF", cpu.r[0], 0x25);
		PROGRAM(0x2400, 0x0D, 0x7F, 0xF0);
		POKE(0x2010, 0x42);
		POKE(0x4010, 0x99);
		cpu.r[1] = 0x20;
		step();
		check("an index doesn't cross the page's end", cpu.r[0], 0x42);
		PROGRAM(0x0400, 0x0D, 0x64, 0x50);
		POKE(0x0460, 0x26);
		POKE(0x0450, 0x27);
		cpu.psl = S2650_RS;
		cpu.r[4] = 0x10;
		step();
		check("the index in bank 1", cpu.r[0], 0x26);
		PROGRAM(0x0400, 0x0C, 0x64, 0x50);
		POKE(0x0460, 0x28);
		cpu.r[0] = 0x10;
		step();
		check("R0 as the index", cpu.r[0], 0x28);
		PROGRAM(0x0400, 0x8E, 0x24, 0x50);
		POKE(0x0461, 0x05);
		cpu.r[2] = 0x10, cpu.r[0] = 0x03;
		step();
		check("ADDA indexed adds to R0", cpu.r[0], 0x08);
		check("ADDA indexed by R2", cpu.r[2], 0x11);
		// Indirect then indexed: the index is added to the indirect address
		PROGRAM(0x0500, 0x0D, 0xE0, 0x60);
		POKE(0x0060, 0x41, 0xF8);
		POKE(0x4208, 0x3C);
		cpu.r[1] = 0x10;
		check("indirect indexed cycles", step(), 6);
		check("indirect indexed", cpu.r[0], 0x3C);
		PROGRAM(0x0500, 0x0D, 0xA0, 0x60);
		POKE(0x0060, 0x41, 0xF8);
		POKE(0x4208, 0x3D);
		cpu.r[1] = 0x0F;
		step();
		check("indirect auto-increment", cpu.r[0], 0x3D);
		check("indirect auto-increment's index", cpu.r[1], 0x10);
		PROGRAM(0x0500, 0x0D, 0xC0, 0x60);
		POKE(0x0060, 0x41, 0xF8);
		POKE(0x4206, 0x3F);
		cpu.r[1] = 0x0F;
		step();
		check("indirect auto-decrement", cpu.r[0], 0x3F);
		PROGRAM(0x0500, 0x0D, 0xE0, 0x60);
		POKE(0x0060, 0x5F, 0xF8);
		POKE(0x4008, 0x3B);
		POKE(0x6008, 0x99);
		cpu.r[1] = 0x10;
		step();
		check("indirect indexed within the indirect address's page", cpu.r[0], 0x3B);
		// Stores
		PROGRAM(0x0700, 0xCE, 0x07, 0x80, 0xCD, 0x67, 0x80, 0xCD, 0x47, 0x80, 0xCE, 0x80, 0x51);
		POKE(0x0051, 0x01, 0x28);
		cpu.r[2] = 0x5E, cpu.r[1] = 4, cpu.r[0] = 0x11;
		cpu.psl = S2650_OVF;
		check("STRA cycles", step(), 4);
		check("STRA", bench.mem[0x0780], 0x5E);
		check("STRA leaves PSL", cpu.psl, S2650_OVF);
		step();
		check("STRA indexed stores R0", bench.mem[0x0784], 0x11);
		check("STRA indexed leaves the index", cpu.r[1], 4);
		step();
		check("STRA auto-decrement", bench.mem[0x0783], 0x11);
		check("STRA auto-decrement's index", cpu.r[1], 3);
		check("STRA indirect cycles", step(), 6);
		check("STRA indirect", bench.mem[0x0128], 0x5E);
		check("stores", bench.writes, 4);
	}
	// The program counter counts within its page: from the last byte back to the first
	{
		PROGRAM(0x5FFF, 0x05, 0x77);
		POKE(0x6000, 0x11);
		step();
		check("an immediate byte past the page's end", cpu.r[1], 0x77);
		check("PC wraps within page 2", cpu.pc, 0x4001);
		PROGRAM(0x3FFE, 0x0D, 0x01, 0x50);
		POKE(0x2150, 0x88);
		step();
		check("absolute bytes over the page's end", cpu.r[1], 0x88);
		check("PC after", cpu.pc, 0x2001);
		PROGRAM(0x7FFF, 0xC0);
		step();
		check("PC from 7FFF", cpu.pc, 0x6000);
	}
	// DAR: ten added to a digit whose carry (C for the high digit, IDC for the low) is clear, the table's
	// four rows after the manual's BCD addition (66 added to the augend first) and subtraction
	{
		static const struct { uint8_t a, b, sum, c; const char* name; } sums[] = {
			{ 0x31, 0x42, 0x73, 0, "31+42 (C 0, IDC 0: AA)" }, { 0x38, 0x45, 0x83, 0, "38+45 (C 0, IDC 1: A0)" },
			{ 0x38, 0x65, 0x03, 1, "38+65 (C 1, IDC 1: 00)" }, { 0x81, 0x42, 0x23, 1, "81+42 (C 1, IDC 0: 0A)" },
			{ 0x99, 0x99, 0x98, 1, "99+99" }, { 0x00, 0x00, 0x00, 0, "0+0" },
		};
		for (unsigned i = 0; i < sizeof(sums) / sizeof(sums[0]); i++) {
			PROGRAM(0x0100, 0x84, 0x66, 0x84, sums[i].b, 0x94);
			cpu.r[0] = sums[i].a;
			step();
			step();
			uint8_t const before = cpu.psl;
			check(at(sums[i].name, "DAR cycles"), step(), 3);
			check(at(sums[i].name, "DAR"), cpu.r[0], sums[i].sum);
			check(at(sums[i].name, "carry"), flag(S2650_C), sums[i].c);
			check(at(sums[i].name, "DAR keeps PSL"), cpu.psl, before);
		}
		PROGRAM(0x0100, 0xA5, 0x15, 0x95);
		cpu.r[1] = 0x42;
		step();
		step();
		check("42-15 DAR", cpu.r[1], 0x27);
		PROGRAM(0x0100, 0xA5, 0x19, 0x95);
		cpu.r[1] = 0x42;
		step();
		step();
		check("42-19 DAR", cpu.r[1], 0x23);
		PROGRAM(0x0100, 0xA5, 0x60, 0x95);
		cpu.r[1] = 0x42;
		step();
		step();
		check("42-60 DAR, borrowing", cpu.r[1], 0x82);
		check("42-60 borrow", flag(S2650_C), 0);
		PROGRAM(0x0100, 0x96);
		cpu.r[2] = 0x00, cpu.psl = 0x40 | S2650_C | S2650_IDC;
		step();
		check("DAR with C and IDC set adds nothing", cpu.r[2], 0x00);
	}
	// Rotates: alone the register's eight bits; with WC through C, IDC the new bit 5, OVF bit 7's change
	{
		PROGRAM(0x0100, 0xD1, 0xD1, 0xD1, 0xD1, 0x52, 0x52, 0x52, 0xD0);
		cpu.r[1] = 0x81, cpu.psl = S2650_IDC;
		check("RRL cycles", step(), 2);
		check("RRL", cpu.r[1], 0x03);
		check("RRL CC", cc(), POS);
		flags("RRL without WC", S2650_IDC, -1, -1, -1);
		cpu.r[1] = 0x90, cpu.psl = S2650_WC | S2650_C;
		step();
		check("RRL with WC", cpu.r[1], 0x21);
		check("RRL with WC CC", cc(), POS);
		flags("RRL with WC 90", 0, 1, 1, 1);
		cpu.r[1] = 0x40, cpu.psl = S2650_WC | S2650_IDC;
		step();
		check("RRL 40 with WC", cpu.r[1], 0x80);
		check("RRL 40 CC", cc(), NEG);
		flags("RRL with WC 40", 0, 0, 0, 1);
		cpu.r[1] = 0x01, cpu.psl = S2650_WC | S2650_OVF;
		step();
		check("RRL 01 with WC", cpu.r[1], 0x02);
		flags("RRL with WC 01", 0, 0, 0, 0);
		cpu.r[2] = 0x01, cpu.psl = S2650_C;
		check("RRR cycles", step(), 2);
		check("RRR", cpu.r[2], 0x80);
		check("RRR CC", cc(), NEG);
		flags("RRR without WC", S2650_C, -1, -1, -1);
		cpu.r[2] = 0x41, cpu.psl = S2650_WC | S2650_C;
		step();
		check("RRR with WC", cpu.r[2], 0xA0);
		flags("RRR with WC 41", 0, 1, 1, 1);
		cpu.r[2] = 0x02, cpu.psl = S2650_WC | S2650_IDC | S2650_OVF;
		step();
		check("RRR 02 with WC", cpu.r[2], 0x01);
		check("RRR 02 CC", cc(), POS);
		flags("RRR with WC 02", 0, 0, 0, 0);
		cpu.r[0] = 0x00, cpu.psl = S2650_WC | S2650_C;
		step();
		check("RRL R0 with WC", cpu.r[0], 0x01);
		check("RRL R0 C", flag(S2650_C), 0);
	}
	// TMI: 00 if every bit the mask selects is set, 10 if not
	{
		PROGRAM(0x0100, 0xF5, 0x50, 0xF5, 0x51, 0xF5, 0x00, 0xF4, 0x01, 0x18, 0x10);
		cpu.r[1] = 0x5A, cpu.psl = S2650_C | S2650_OVF;
		check("TMI cycles", step(), 3);
		check("TMI all set", cc(), ZERO);
		step();
		check("TMI not all set", cc(), NEG);
		step();
		check("TMI nothing selected", cc(), ZERO);
		check("TMI leaves the register", cpu.r[1], 0x5A);
		check("TMI leaves C and OVF", cpu.psl & 0x3F, S2650_C | S2650_OVF);
		cpu.r[0] = 0x0B;   // the manual's parity test: odd
		step();
		step();
		check("TMI,R0 1 then BCTR,EQ", cpu.pc, 0x011A);
	}
	// The program status instructions
	{
		PROGRAM(0x0100, 0x92, 0x12, 0x93, 0x13, 0x92);
		cpu.r[0] = 0xFF;
		check("LPSU cycles", step(), 2);
		check("LPSU: F, II and SP, not S or bits 4-3", cpu.psu, 0x67);
		bench.sense = 1;
		check("SPSU cycles", step(), 2);
		check("SPSU with SENSE high", cpu.r[0], 0xE7);
		check("SPSU CC", cc(), NEG);
		cpu.r[0] = 0xD5;
		check("LPSL cycles", step(), 2);
		check("LPSL: every bit", cpu.psl, 0xD5);
		check("LPSL sets CC 11", cc(), 3);
		check("SPSL cycles", step(), 2);
		check("SPSL", cpu.r[0], 0xD5);
		check("SPSL then sets CC", cpu.psl, 0x95);
		cpu.r[0] = 0x00, bench.sense = 0;
		step();
		check("LPSU leaves S", cpu.psu, S2650_S);
		PROGRAM(0x0100, 0x12, 0x92);
		cpu.psu = 0x25, cpu.r[0] = 0x18;
		step();
		check("SPSU with SENSE low", cpu.r[0], 0x25);
		check("SPSU positive CC", cc(), POS);
		cpu.r[0] = 0x18;
		step();
		check("LPSU leaves bits 4-3 clear", cpu.psu, 0x00);
		PROGRAM(0x0100, 0x76, 0xFF, 0x74, 0xFF, 0x76, 0x40, 0x74, 0x05);
		bench.sense = 1;
		check("PPSU cycles", step(), 3);
		check("PPSU: F, II and SP", cpu.psu, 0x67);
		cpu.psu |= S2650_S;
		check("CPSU cycles", step(), 3);
		check("CPSU leaves S", cpu.psu, S2650_S);
		step();
		check("PPSU F", cpu.psu & S2650_F, S2650_F);
		cpu.psu = 0x07;
		step();
		check("CPSU SP bits 0 and 2", cpu.psu, 0x02);
		PROGRAM(0x0100, 0x77, 0xFF, 0x75, 0x3C, 0x75, 0xFF);
		check("PPSL cycles", step(), 3);
		check("PPSL", cpu.psl, 0xFF);
		check("CPSL cycles", step(), 3);
		check("CPSL", cpu.psl, 0xC3);
		step();
		check("CPSL all", cpu.psl, 0x00);
		PROGRAM(0x0100, 0xB4, 0x80, 0xB4, 0x80, 0xB4, 0x18, 0xB4, 0x00, 0xB4, 0x05, 0xB4, 0x07, 0xB5, 0x49, 0xB5,
			0x0B, 0xB5, 0x80);
		bench.sense = 1;
		check("TPSU cycles", step(), 3);
		check("TPSU S with SENSE high", cc(), ZERO);
		bench.sense = 0;
		step();
		check("TPSU S with SENSE low", cc(), NEG);
		step();
		check("TPSU bits 4-3", cc(), NEG);
		step();
		check("TPSU nothing selected", cc(), ZERO);
		cpu.psu = 0x05;
		step();
		check("TPSU SP 101 with 101", cc(), ZERO);
		step();
		check("TPSU SP 101 with 111", cc(), NEG);
		cpu.psl = 0x49;
		check("TPSL cycles", step(), 3);
		check("TPSL CC 01, WC, C", cpu.psl, 0x09);
		step();
		check("TPSL WC, COM, C without COM", cpu.psl, 0x89);
		step();
		check("TPSL reads CC before it sets it", cc(), ZERO);
		check("FLAG", cpu.psu & S2650_F, 0);
	}
	// I/O
	{
		PROGRAM(0x0100, 0x31, 0x72, 0xB1, 0xF3, 0x55, 0x42, 0xD6, 0x99);
		bench.redc = 0x80, bench.redd = 0x00, bench.rede[0x42] = 0x11;
		cpu.r[3] = 0x3C;
		check("REDC cycles", step(), 2);
		check("REDC,R1", cpu.r[1], 0x80);
		check("REDC CC", cc(), NEG);
		check("REDD cycles", step(), 2);
		check("REDD,R2", cpu.r[2], 0x00);
		check("REDD CC", cc(), ZERO);
		check("WRTC cycles", step(), 2);
		check("WRTC,R1", bench.wrtc, 0x80);
		check("WRTD cycles", step(), 2);
		check("WRTD,R3", bench.wrtd, 0x3C);
		check("REDE cycles", step(), 3);
		check("REDE,R1 42", cpu.r[1], 0x11);
		check("REDE's port", bench.redePort, 0x42);
		check("REDE CC", cc(), POS);
		cpu.r[2] = 0x77;
		check("WRTE cycles", step(), 3);
		check("WRTE's port", bench.wrtePort, 0x99);
		check("WRTE,R2", bench.wrteValue, 0x77);
		check("I/O doesn't reach memory", bench.writes, 0);
		check("I/O reads only the program", bench.reads, 8);
	}
	// Branches on condition: true when the condition code matches v (3 always), false when it doesn't
	{
		PROGRAM(0x0800, 0x19, 0x10);
		cpu.psl = 0x40;
		check("BCTR cycles", step(), 3);
		check("BCTR,1 with CC 01", cpu.pc, 0x0812);
		PROGRAM(0x0800, 0x1A, 0x10);
		cpu.psl = 0x40;
		check("BCTR not taken cycles", step(), 3);
		check("BCTR,2 with CC 01", cpu.pc, 0x0802);
		PROGRAM(0x0800, 0x1B, 0x7C);
		cpu.psl = 0x80;
		step();
		check("BCTR,3 back 4", cpu.pc, 0x07FE);
		PROGRAM(0x0800, 0x1D, 0x0A, 0x00);
		cpu.psl = 0x40;
		check("BCTA cycles", step(), 3);
		check("BCTA,1 with CC 01", cpu.pc, 0x0A00);
		PROGRAM(0x0800, 0x1C, 0x0A, 0x00);
		cpu.psl = 0x40;
		check("BCTA not taken cycles", step(), 3);
		check("BCTA,0 with CC 01", cpu.pc, 0x0803);
		PROGRAM(0x0800, 0x1F, 0x60, 0x10);
		POKE(0x6010, 0x05, 0x01, 0xC0);
		POKE(0x0010, 0x05, 0x02);
		step();
		check("BCTA,3 to page 3", cpu.pc, 0x6010);
		step();
		check("on in page 3", cpu.r[1], 0x01);
		check("PC in page 3", cpu.pc, 0x6012);
		PROGRAM(0x0800, 0x98, 0x10);
		check("BCFR,0 with CC 00", (step(), cpu.pc), 0x0802);
		PROGRAM(0x0800, 0x99, 0x10);
		check("BCFR,1 with CC 00", (step(), cpu.pc), 0x0812);
		PROGRAM(0x0800, 0x9E, 0x0B, 0x00);
		check("BCFA,2 with CC 00", (step(), cpu.pc), 0x0B00);
		PROGRAM(0x0800, 0x9C, 0x0B, 0x00);
		check("BCFA,0 with CC 00", (step(), cpu.pc), 0x0803);
		// Condition code 11 (from LPSL or PPSL): only v 3 matches
		PROGRAM(0x0800, 0x19, 0x10);
		cpu.psl = 0xC0;
		check("BCTR,1 with CC 11", (step(), cpu.pc), 0x0802);
		PROGRAM(0x0800, 0x9A, 0x10);
		cpu.psl = 0xC0;
		check("BCFR,2 with CC 11", (step(), cpu.pc), 0x0812);
		PROGRAM(0x0800, 0x1B, 0x10);
		cpu.psl = 0xC0;
		check("BCTR,3 with CC 11", (step(), cpu.pc), 0x0812);
		// Indirect: two more cycles when taken; not taken, the address isn't fetched
		PROGRAM(0x0010, 0x1B, 0x85);
		POKE(0x0017, 0x01, 0x28);
		check("BCTR indirect cycles", step(), 5);
		check("BCTR indirect", cpu.pc, 0x0128);
		PROGRAM(0x0010, 0x18, 0x85);
		cpu.psl = 0x40;
		check("BCTR indirect not taken cycles", step(), 3);
		check("BCTR indirect not taken", cpu.pc, 0x0012);
		check("BCTR indirect not taken reads", bench.reads, 2);
		PROGRAM(0x0800, 0x1F, 0x80, 0x51);
		POKE(0x0051, 0xDA, 0x00);
		check("BCTA indirect cycles", step(), 5);
		check("BCTA indirect, bit 15 unused", cpu.pc, 0x5A00);
		PROGRAM(0x0800, 0x9C, 0x80, 0x51);
		check("BCFA indirect not taken cycles", step(), 3);
		check("BCFA indirect not taken reads", bench.reads, 3);
		check("BCFA indirect not taken", cpu.pc, 0x0803);
		PROGRAM(0x4800, 0x1B, 0x8F);
		POKE(0x4811, 0x7F, 0xFF);
		step();
		check("BCTR indirect from page 2's pointer", cpu.pc, 0x7FFF);
		// Relative branches wrap within the page
		PROGRAM(0x2001, 0x1B, 0x40);
		step();
		check("BCTR -64 back over the page's start", cpu.pc, 0x3FC3);
		PROGRAM(0x7FFC, 0x1B, 0x3F);
		step();
		check("BCTR +63 over the page's end", cpu.pc, 0x603D);
	}
	// Branches on registers: non-zero; incrementing or decrementing first, taken unless it reaches 0. The
	// condition code is left.
	{
		PROGRAM(0x0900, 0x59, 0x10);
		check("BRNR,1 on 0", (step(), cpu.pc), 0x0902);
		PROGRAM(0x0900, 0x5A, 0x10);
		cpu.r[2] = 0x80;
		check("BRNR cycles", step(), 3);
		check("BRNR,2 on 80", cpu.pc, 0x0912);
		PROGRAM(0x0900, 0x5C, 0x0C, 0x00);
		cpu.r[0] = 1;
		check("BRNA,0 on 1", (step(), cpu.pc), 0x0C00);
		PROGRAM(0x0900, 0x5F, 0x0C, 0x00);
		check("BRNA,3 on 0", (step(), cpu.pc), 0x0903);
		PROGRAM(0x0900, 0xD9, 0x10);
		cpu.r[1] = 0xFF;
		check("BIRR cycles", step(), 3);
		check("BIRR from FF", cpu.r[1], 0x00);
		check("BIRR to 0 falls through", cpu.pc, 0x0902);
		PROGRAM(0x0900, 0xD9, 0x10);
		cpu.r[1] = 0x7F, cpu.psl = 0x00;
		step();
		check("BIRR from 7F", cpu.r[1], 0x80);
		check("BIRR taken", cpu.pc, 0x0912);
		check("BIRR leaves CC", cc(), ZERO);
		PROGRAM(0x0900, 0xDE, 0x0D, 0x00);
		cpu.r[2] = 0x00;
		step();
		check("BIRA from 0", cpu.pc, 0x0D00);
		PROGRAM(0x0900, 0xF9, 0x10);
		cpu.r[1] = 0x01, cpu.psl = 0x80;
		check("BDRR cycles", step(), 3);
		check("BDRR to 0", cpu.r[1], 0x00);
		check("BDRR to 0 falls through", cpu.pc, 0x0902);
		check("BDRR leaves CC", cc(), NEG);
		PROGRAM(0x0900, 0xF9, 0x10);
		step();
		check("BDRR from 0", cpu.r[1], 0xFF);
		check("BDRR from 0 taken", cpu.pc, 0x0912);
		PROGRAM(0x0900, 0xFF, 0x0D, 0x00);
		cpu.r[3] = 2;
		step();
		check("BDRA,3 from 2", cpu.pc, 0x0D00);
		PROGRAM(0x0900, 0xFF, 0x0D, 0x00);
		cpu.r[3] = 1;
		step();
		check("BDRA,3 from 1", cpu.pc, 0x0903);
		// A count: LODI,R1 3; BDRR,R1 to itself
		PROGRAM(0x0300, 0x05, 0x03, 0xF9, 0x7E);
		int cycles = 0, steps = 0;
		while (cpu.pc != 0x0304 && steps < 10) {
			cycles += step();
			steps++;
		}
		check("BDRR loop instructions", steps, 4);
		check("BDRR loop cycles", cycles, 2 + 3 * 3);
		PROGRAM(0x0900, 0xDA, 0x10);
		cpu.psl = S2650_RS, cpu.r[5] = 0xFF, cpu.r[2] = 0x05;
		step();
		check("BIRR,2 in bank 1", cpu.r[5], 0x00);
		check("BIRR,2 in bank 1 leaves R2", cpu.r[2], 0x05);
	}
	// ZBRR and BXA
	{
		PROGRAM(0x2345, 0x9B, 0x34);
		check("ZBRR cycles", step(), 3);
		check("ZBRR +52", cpu.pc, 52);
		PROGRAM(0x6345, 0x9B, 0x78);
		step();
		check("ZBRR -8 from page 3", cpu.pc, 8184);
		PROGRAM(0x0100, 0x9B, 0x85);
		POKE(0x0005, 0x23, 0x45);
		check("ZBRR indirect cycles", step(), 5);
		check("ZBRR indirect", cpu.pc, 0x2345);
		PROGRAM(0x0100, 0x9B, 0xFF);
		POKE(0x1FFF, 0x12);
		POKE(0x0000, 0x34);
		step();
		check("ZBRR indirect at page 0's end", cpu.pc, 0x1234);
		PROGRAM(0x0100, 0x9F, 0x10, 0x00);
		cpu.r[3] = 0x20;
		check("BXA cycles", step(), 3);
		check("BXA", cpu.pc, 0x1020);
		check("BXA leaves R3", cpu.r[3], 0x20);
		PROGRAM(0x0100, 0x9F, 0x50, 0x00);
		cpu.psl = S2650_RS, cpu.r[3] = 0x01, cpu.r[6] = 0x08;
		step();
		check("BXA indexed by R3' in bank 1", cpu.pc, 0x5008);
		PROGRAM(0x0100, 0x9F, 0x3F, 0xF0);
		cpu.r[3] = 0x20;
		step();
		check("BXA within the target's page", cpu.pc, 0x2010);
		PROGRAM(0x0100, 0x9F, 0x80, 0x51);
		POKE(0x0051, 0x41, 0x28);
		cpu.r[3] = 0x04;
		check("BXA indirect cycles", step(), 5);
		check("BXA indirect then indexed", cpu.pc, 0x412C);
	}
	// Subroutines: the stack pointer counts on, then its level gets the address after the branch;
	// returns take that level's address and count back
	{
		PROGRAM(0x0900, 0x3B, 0x10);
		check("BSTR cycles", step(), 3);
		check("BSTR,3", cpu.pc, 0x0912);
		check("BSTR SP", SP(), 1);
		check("BSTR stacks the next address", cpu.ras[1], 0x0902);
		PROGRAM(0x0900, 0x39, 0x10);
		cpu.psl = 0x00;
		step();
		check("BSTR,1 with CC 00", cpu.pc, 0x0902);
		check("BSTR not taken leaves SP", SP(), 0);
		PROGRAM(0x4100, 0x3D, 0x0A, 0x00);
		POKE(0x0A00, 0x17);
		cpu.psl = 0x40;
		check("BSTA cycles", step(), 3);
		check("BSTA,1 with CC 01", cpu.pc, 0x0A00);
		check("BSTA stacks the page", cpu.ras[1], 0x4103);
		check("RETC cycles", step(), 3);
		check("RETC,3 back to page 2", cpu.pc, 0x4103);
		check("RETC SP", SP(), 0);
		PROGRAM(0x0900, 0xB8, 0x10);
		cpu.psl = 0x40;
		step();
		check("BSFR,0 with CC 01", cpu.pc, 0x0912);
		check("BSFR SP", SP(), 1);
		PROGRAM(0x0900, 0xB9, 0x10);
		cpu.psl = 0x40;
		step();
		check("BSFR,1 with CC 01", cpu.pc, 0x0902);
		check("BSFR not taken", SP(), 0);
		PROGRAM(0x0900, 0xBE, 0x0E, 0x00);
		step();
		check("BSFA,2 with CC 00", cpu.pc, 0x0E00);
		check("BSFA stacks", cpu.ras[1], 0x0903);
		PROGRAM(0x0900, 0xBC, 0x0E, 0x00);
		step();
		check("BSFA,0 with CC 00", cpu.pc, 0x0903);
		PROGRAM(0x0900, 0x79, 0x10);
		cpu.r[1] = 0x01;
		step();
		check("BSNR,1 on 1", cpu.pc, 0x0912);
		check("BSNR stacks", cpu.ras[1], 0x0902);
		PROGRAM(0x0900, 0x7A, 0x10);
		step();
		check("BSNR,2 on 0", cpu.pc, 0x0902);
		check("BSNR not taken", SP(), 0);
		PROGRAM(0x0900, 0x7C, 0x0F, 0x00);
		cpu.r[0] = 0x80;
		step();
		check("BSNA,0 on 80", cpu.pc, 0x0F00);
		check("BSNA stacks", cpu.ras[1], 0x0903);
		PROGRAM(0x0900, 0x7F, 0x0F, 0x00);
		step();
		check("BSNA,3 on 0", cpu.pc, 0x0903);
		// ZBSR: the manual's -10 and 31, from page 2
		PROGRAM(0x4200, 0xBB, 0x76);
		check("ZBSR cycles", step(), 3);
		check("ZBSR -10", cpu.pc, 8182);
		check("ZBSR stacks", cpu.ras[1], 0x4202);
		PROGRAM(0x4200, 0xBB, 0x1F);
		step();
		check("ZBSR 31", cpu.pc, 31);
		PROGRAM(0x4200, 0xBB, 0x85);
		POKE(0x0005, 0x6A, 0xBC);
		check("ZBSR indirect cycles", step(), 5);
		check("ZBSR indirect", cpu.pc, 0x6ABC);
		check("ZBSR indirect stacks", cpu.ras[1], 0x4202);
		// BSXA: R3 added
		PROGRAM(0x0100, 0xBF, 0x10, 0x00);
		cpu.r[3] = 4;
		check("BSXA cycles", step(), 3);
		check("BSXA", cpu.pc, 0x1004);
		check("BSXA stacks", cpu.ras[1], 0x0103);
		PROGRAM(0x0100, 0xBF, 0x80, 0x51);
		POKE(0x0051, 0x01, 0x28);
		cpu.r[3] = 4;
		check("BSXA indirect cycles", step(), 5);
		check("BSXA indirect then indexed", cpu.pc, 0x012C);
		// Indirect subroutine branches not taken: no address fetched
		PROGRAM(0x0900, 0x39, 0x85);
		check("BSTR indirect not taken cycles", step(), 3);
		check("BSTR indirect not taken reads", bench.reads, 2);
		PROGRAM(0x0900, 0x3B, 0x85);
		POKE(0x0907, 0x0C, 0x34);
		check("BSTR indirect cycles", step(), 5);
		check("BSTR indirect", cpu.pc, 0x0C34);
		check("BSTR indirect stacks", cpu.ras[1], 0x0902);
		// Returns on condition, RETE clearing II when it returns
		PROGRAM(0x0900, 0x15, 0x14, 0x34, 0x36);
		cpu.psu = S2650_II | 2, cpu.ras[2] = 0x1234, cpu.ras[1] = 0x0903, cpu.psl = 0x00;
		check("RETC not taken cycles", step(), 3);
		check("RETC,1 with CC 00", cpu.pc, 0x0901);
		check("RETC not taken SP", SP(), 2);
		step();
		check("RETC,0 with CC 00", cpu.pc, 0x1234);
		check("RETC SP", SP(), 1);
		check("RETC leaves II", cpu.psu & S2650_II, S2650_II);
		cpu.pc = 0x0902;
		check("RETE cycles", step(), 3);
		check("RETE,0 with CC 00", cpu.pc, 0x0903);
		check("RETE clears II", cpu.psu & S2650_II, 0);
		check("RETE SP", SP(), 0);
		cpu.psu |= S2650_II;
		check("RETE not taken cycles", step(), 3);
		check("RETE,2 with CC 00", cpu.pc, 0x0904);
		check("RETE not taken leaves II", cpu.psu & S2650_II, S2650_II);
		check("RETE not taken leaves SP", SP(), 0);
		// Nine subroutine branches: SP goes round, the ninth level overwriting the first
		PROGRAM(0x0100, 0x3B, 0x00, 0x3B, 0x00, 0x3B, 0x00, 0x3B, 0x00, 0x3B, 0x00, 0x3B, 0x00, 0x3B, 0x00, 0x3B,
			0x00, 0x3B, 0x00);
		POKE(0x0200, 0x17);
		for (int i = 0; i < 8; i++) {
			step();
		}
		check("eight calls: SP back at 0", SP(), 0);
		check("the eighth at level 0", cpu.ras[0], 0x0110);
		check("the first at level 1", cpu.ras[1], 0x0102);
		step();
		check("nine calls: SP", SP(), 1);
		check("the ninth overwrites the first", cpu.ras[1], 0x0112);
		static const uint16_t back[9] = { 0x0112, 0x0110, 0x010E, 0x010C, 0x010A, 0x0108, 0x0106, 0x0104, 0x0112 };
		for (int i = 0; i < 9; i++) {
			cpu.pc = 0x0200;
			step();
			check(i == 8 ? "the ninth return gets the ninth call's address" : "returns in order", cpu.pc, back[i]);
		}
		check("nine returns: SP", SP(), 0);
	}
	// HALT and NOP
	{
		PROGRAM(0x0100, 0xC0, 0x40, 0xC0);
		cpu.r[1] = 0x12, cpu.psl = 0x5A, cpu.psu = 0x41;
		struct S2650 before;
		memcpy(&before, &cpu, sizeof(cpu));
		check("NOP cycles", step(), 2);
		check("NOP moves on", cpu.pc, 0x0101);
		cpu.pc = before.pc;
		check("NOP changes nothing else", memcmp(&cpu, &before, sizeof(cpu)), 0);
		cpu.pc = 0x0101;
		check("HALT cycles", step(), 2);
		check("HALT waits", cpu.halted, 1);
		check("HALT's PC", cpu.pc, 0x0102);
		int const reads = bench.reads;
		check("halted cycles", step(), 2);
		step();
		check("halted: no fetch", bench.reads, reads);
		check("halted: PC kept", cpu.pc, 0x0102);
		cpu.psu |= S2650_II;
		bench.intreq = 1;
		step();
		check("halted with II set stays halted", cpu.halted, 1);
		check("no INTACK with II set", bench.acks, 0);
		cpu.psu &= (uint8_t) ~S2650_II;
		bench.vector = 0x20;
		check("an interrupt ends the wait", step(), 2);
		check("the wait over", cpu.halted, 0);
		check("the interrupt stacks the address after the HALT", cpu.ras[SP()], 0x0102);
		check("to the vector", cpu.pc, 0x0020);
	}
	// Interrupts: with II clear, a ZBSR in place of the next instruction, its second byte from INTACK
	{
		PROGRAM(0x0100, 0xC0, 0xC0);
		cpu.psu = S2650_II;
		bench.intreq = 1;
		step();
		check("II holds off an interrupt", cpu.pc, 0x0101);
		check("II: no INTACK", bench.acks, 0);
		cpu.psu = 0x00;
		check("interrupt cycles", step(), 2);
		check("interrupt to vector 0", cpu.pc, 0x0000);
		check("one INTACK", bench.acks, 1);
		check("the interrupt sets II", cpu.psu & S2650_II, S2650_II);
		check("the interrupt pushes", SP(), 1);
		check("the interrupt stacks the next instruction's address", cpu.ras[1], 0x0101);
		check("interrupt reads no memory", bench.reads, 1);
		static const struct { uint8_t vector; uint16_t to; const char* name; } vectors[] = {
			{ 0x10, 0x0010, "vector +16" }, { 0x3F, 0x003F, "vector +63" }, { 0x7F, 0x1FFF, "vector -1" },
			{ 0x40, 0x1FC0, "vector -64" },
		};
		for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
			PROGRAM(0x4567, 0xC0);
			bench.intreq = 1, bench.vector = vectors[i].vector;
			step();
			check(vectors[i].name, cpu.pc, vectors[i].to);
			check(at(vectors[i].name, "stacks the page"), cpu.ras[1], 0x4567);
		}
		PROGRAM(0x4567, 0xC0);
		POKE(0x0005, 0x4A, 0xBC);
		bench.intreq = 1, bench.vector = 0x85;
		check("indirect vector cycles", step(), 4);
		check("indirect vector", cpu.pc, 0x4ABC);
		PROGRAM(0x4567, 0xC0);
		POKE(0x1FFF, 0x12);
		POKE(0x0000, 0x34);
		bench.intreq = 1, bench.vector = 0xFF;
		step();
		check("indirect vector -1", cpu.pc, 0x1234);
		// A request held after INTACK: II keeps it out until RETE, which lets it in before another
		// instruction runs
		PROGRAM(0x0100, 0xC0, 0xC0);
		POKE(0x0000, 0xC0, 0x37);
		bench.intreq = 1, bench.hold = true;
		step();
		check("held: in", cpu.pc, 0x0000);
		step();
		check("held: the handler's NOP runs", cpu.pc, 0x0001);
		check("held: one INTACK", bench.acks, 1);
		step();
		check("held: RETE returns", cpu.pc, 0x0100);
		check("held: interrupt again", step(), 2);
		check("held: again before the next instruction", cpu.pc, 0x0000);
		check("held: stacks the same address", cpu.ras[1], 0x0100);
		check("held: two INTACKs", bench.acks, 2);
		// CPSU and LPSU clearing II let it in (nested, one level deeper)
		PROGRAM(0x0100, 0xC0);
		POKE(0x0000, 0x74, 0x20);
		bench.intreq = 1, bench.hold = true;
		step();
		step();
		step();
		check("CPSU II: nested", cpu.pc, 0x0000);
		check("CPSU II: SP", SP(), 2);
		check("CPSU II: stacks the address after the CPSU", cpu.ras[2], 0x0002);
		PROGRAM(0x0100, 0xC0);
		POKE(0x0000, 0x92);
		bench.intreq = 1, bench.hold = true;
		step();
		cpu.r[0] = 0x01;
		step();
		check("LPSU II: in", step(), 2);
		check("LPSU II: SP from R0, then pushed", SP(), 2);
		check("LPSU II: stacks the address after the LPSU", cpu.ras[2], 0x0001);
		// The stack wraps for an interrupt too
		PROGRAM(0x0100, 0xC0);
		cpu.psu = 7;
		bench.intreq = 1;
		step();
		check("interrupt from SP 7", SP(), 0);
		check("interrupt at level 0", cpu.ras[0], 0x0100);
		// A request dropped before it's looked at is lost
		PROGRAM(0x0100, 0xC0, 0xC0);
		cpu.psu = S2650_II;
		bench.intreq = 1;
		step();
		bench.intreq = 0;
		cpu.psu = 0;
		step();
		check("a dropped request", cpu.pc, 0x0102);
		check("a dropped request: no INTACK", bench.acks, 0);
	}
	// Reset: II, the program counter and its page cleared, HALT ended; the rest kept
	{
		PROGRAM(0x4567, 0xC0);
		cpu.psu = 0x67, cpu.psl = 0xFF, cpu.halted = true;
		for (int i = 0; i < 7; i++) {
			cpu.r[i] = (uint8_t) (0x11 * (i + 1));
		}
		cpu.ras[7] = 0x1234;
		testReset(&cpu);
		check("reset PC", cpu.pc, 0);
		check("reset clears II, keeps F and SP", cpu.psu, 0x47);
		check("reset ends HALT", cpu.halted, 0);
		check("reset keeps PSL", cpu.psl, 0xFF);
		check("reset keeps R3'", cpu.r[6], 0x77);
		check("reset keeps the stack", cpu.ras[7], 0x1234);
		// With an interrupt asked for, the first instruction is at the vector
		PROGRAM(0x0000, 0xC0);
		cpu.pc = 0x1234, cpu.psu = S2650_II;
		bench.intreq = 1, bench.vector = 0x30;
		testReset(&cpu);
		step();
		check("reset with an interrupt", cpu.pc, 0x0030);
		check("reset with an interrupt stacks 0", cpu.ras[SP()], 0x0000);
	}
	// Save states: a crafted one's bits put right, a saved one unchanged
	{
		PROGRAM(0x4567, 0xC0);
		cpu.psu = 0xE5, cpu.psl = 0xC3, cpu.r[4] = 9, cpu.ras[3] = 0x7123, cpu.halted = true;
		struct S2650 saved;
		memcpy(&saved, &cpu, sizeof(cpu));
		testLoaded(&cpu);
		check("a saved state is kept", memcmp(&cpu, &saved, sizeof(cpu)), 0);
		uint8_t const two = 2;
		cpu.pc = 0xFFFF, cpu.psu = 0xFF;
		for (int i = 0; i < 8; i++) {
			cpu.ras[i] = 0xFFFF;
		}
		memcpy(&cpu.halted, &two, 1);
		testLoaded(&cpu);
		check("crafted PC", cpu.pc, 0x7FFF);
		check("crafted PSU", cpu.psu, 0xE7);
		check("crafted stack", cpu.ras[5], 0x7FFF);
		uint8_t b;
		memcpy(&b, &cpu.halted, 1);
		check("crafted halt", b, 1);
		bench.intreq = 0;
		cpu.halted = false;
		step();
		check("a crafted PC runs in page 3", cpu.pc, 0x6000);
	}
	// Table 2's cycles and the instructions' lengths, for every opcode from zeroed memory and registers
	// (condition code 00); with the indirect bit, two more for an address fetched (not for a branch not
	// taken)
	{
		int covered = 0;
		int seen[256] = { 0 };
		for (unsigned i = 0; i < sizeof(table2) / sizeof(table2[0]); i++) {
			for (unsigned k = 0; k < table2[i].count; k++) {
				uint8_t const op = (uint8_t) (table2[i].op + k);
				unsigned const type = (op >> 2) & 7;
				char name[64];
				snprintf(name, sizeof(name), "%s (%02X)", table2[i].name, op);
				covered++;
				seen[op]++;
				PROGRAM(0x0100, op, 0x00, 0x00);
				cpu.psu = S2650_II;
				check(at(name, "cycles"), step(), table2[i].cycles);
				if (table2[i].bytes) {
					check(at(name, "length"), cpu.pc, 0x0100 + table2[i].bytes);
				}
				bool const operand = (type == 2 || type == 3) && strcmp(table2[i].name, "undefined") != 0;
				if (operand || type >= 6) {
					PROGRAM(0x0100, op, 0x80, 0x00);
					cpu.psu = S2650_II;
					int const more = operand || takenFromZero(op) ? 2 : 0;
					check(at(name, "indirect cycles"), step(), table2[i].cycles + more);
				}
			}
		}
		check("opcodes covered", covered, 256);
		for (unsigned op = 0; op < 256; op++) {
			if (seen[op] != 1) {
				char name[32];
				snprintf(name, sizeof(name), "opcode %02X in Table 2", op);
				check(name, seen[op], 1);
			}
		}
	}
	check("addresses outside 15 bits", wild, 0);
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
