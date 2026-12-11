/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The uPD7801's instructions against NEC's uPD7801 data sheet (1982 Microcomputer Catalog): what each does
// and the flags its PSW table gives it, the arithmetic and logic group in every form, the skips (which
// instructions set SK; a skipped instruction's bytes and clock cycles), the string flags, the alternate
// registers, the stack with the calls and returns, CALT's table and SOFTI, the ports with their mode
// registers, the timer and the serial port, every interrupt with its priority and mask, HLT, reset, save
// states, the internal RAM, and every opcode's clock cycles and length. Prints what's wrong; exits 1 if
// anything is.
#include "upd7801/upd7801.h"

#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t mem[0x10000];
	// What the inputs give: each port's pins (port A's must go unread), the interrupt lines, IN's byte and
	// the byte in from SI
	uint8_t pins[3], lines, inValue, serialIn;
	// What came out (-1: nothing): each port's last write and how many, its pins' reads, IN's and OUT's
	// addresses, OUT's byte, the last byte out on SO and how many transfers, port E's last mode and output
	// and how many
	int portOut[3], portWrites[3], portReads[3], inAddr, outAddr, outValue, serialOut, serials, peMode, pe,
		peCalls;
	// Memory reads and writes
	int reads, writes;
};

// Bus cycles at FF80-FFFF (the internal RAM's, which never reach the bus), and reads of port A's pins
static int high, portAReads;

static uint8_t benchRead(struct Bench* m, unsigned a) {
	m->reads++;
	high += a >= 0xFF80;
	return m->mem[a & 0xFFFF];
}

static void benchWrite(struct Bench* m, unsigned a, uint8_t v) {
	m->writes++;
	high += a >= 0xFF80;
	m->mem[a & 0xFFFF] = v;
}

static uint8_t benchPins(struct Bench* m, unsigned port) {
	m->portReads[port]++;
	portAReads += port == UPD7801_PA;
	return m->pins[port];
}

static void benchPort(struct Bench* m, unsigned port, uint8_t v) {
	m->portOut[port] = v;
	m->portWrites[port]++;
}

static uint8_t benchIn(struct Bench* m, unsigned a) {
	m->inAddr = (int) a;
	return m->inValue;
}

static void benchOut(struct Bench* m, unsigned a, uint8_t v) {
	m->outAddr = (int) a;
	m->outValue = v;
}

static uint8_t benchSerial(struct Bench* m, uint8_t v) {
	m->serialOut = v;
	m->serials++;
	return m->serialIn;
}

static void benchPortE(struct Bench* m, unsigned mode, unsigned v) {
	m->peMode = (int) mode;
	m->pe = (int) v;
	m->peCalls++;
}

#define UPD7801_NAME(x) test##x
#define UPD7801_BUS struct Bench
#define UPD7801_READ(m, a) benchRead(m, a)
#define UPD7801_WRITE(m, a, v) benchWrite(m, a, v)
#define UPD7801_PORT_READ(m, port) benchPins(m, port)
#define UPD7801_PORT_WRITE(m, port, v) benchPort(m, port, v)
#define UPD7801_INT_LINES(m) (m)->lines
#define UPD7801_IN(m, a) benchIn(m, a)
#define UPD7801_OUT(m, a, v) benchOut(m, a, v)
#define UPD7801_SERIAL(m, v) benchSerial(m, v)
#define UPD7801_PORT_E(m, mode, v) benchPortE(m, mode, v)
#include "upd7801/upd7801.inc"

// A second chip with the optional macros left out: IN and OUT on the bus, FF in from SI
#undef UPD7801_NAME
#undef UPD7801_IN
#undef UPD7801_OUT
#undef UPD7801_SERIAL
#undef UPD7801_PORT_E
#define UPD7801_NAME(x) plain##x
#include "upd7801/upd7801.inc"

static int failures, checks;
static struct Bench bench;
static struct Upd7801 cpu;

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

// The registers by their numbers in the data sheet's r (V, A, B-L), and PSW's bits: Z D6, SK D5, HC D4,
// L1 D3, L0 D2, CY D0
enum { V, A, B, C, D, E, H, L };
enum { Z = 0x40, SK = 0x20, HC = 0x10, L1 = 0x08, L0 = 0x04, CY = 0x01 };
// The interrupt requests and the mask register's bits (see the notes in upd7801.inc), and its ES
enum { F0 = 0x01, FT = 0x02, F1 = 0x04, F2 = 0x08, FS = 0x10, ES = 0x20 };
enum { PA, PB, PC };

static const char* const regNames[8] = { "V", "A", "B", "C", "D", "E", "H", "L" };
static const char* const rpaNames[8] = { "", "B", "D", "H", "D+", "H+", "D-", "H-" };
static const char* const sr2Names[4] = { "PA", "PB", "PC", "MK" };
// rpa's addresses with BC 2000, DE 3000 and HL 4000, the pair each uses, and its step after
static const uint16_t rpaAddress[8] = { 0, 0x2000, 0x3000, 0x4000, 0x3000, 0x4000, 0x3000, 0x4000 };
static const unsigned rpaPair[8] = { 0, B, D, H, D, H, D, H };
static const int rpaStep[8] = { 0, 0, 0, 0, 1, 1, -1, -1 };

static void poke(uint16_t a, const uint8_t* bytes, size_t n) {
	for (size_t i = 0; i < n; i++) {
		bench.mem[(uint16_t) (a + i)] = bytes[i];
	}
}

// A program at address at and a chip fresh from reset there: the registers 0, SP 8000 (off the internal
// RAM), interrupts disabled and masked, port B and C's pins inputs, the interrupt lines low and seen low
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	for (int i = 0; i < 3; i++) {
		bench.portOut[i] = -1;
	}
	bench.inAddr = bench.outAddr = bench.outValue = bench.serialOut = bench.peMode = bench.pe = -1;
	memset(&cpu, 0, sizeof(cpu));
	testReset(&cpu);
	cpu.lines = 0;
	cpu.pc = at;
	cpu.sp = 0x8000;
	poke(at, bytes, n);
}

#define PROGRAM(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; load(at, p_, sizeof(p_)); } while (0)
#define POKE(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; poke(at, p_, sizeof(p_)); } while (0)

static int step(void) {
	return testStep(&bench, &cpu);
}

// n Steps, their states together
static int steps(int n) {
	int states = 0;
	while (n-- > 0) {
		states += step();
	}
	return states;
}

// The bytes put at PC and run
static int run(const uint8_t* bytes, size_t n) {
	poke(cpu.pc, bytes, n);
	return step();
}

#define RUN(...) run((const uint8_t[]) { __VA_ARGS__ }, sizeof((const uint8_t[]) { __VA_ARGS__ }))

static uint16_t pair(unsigned n) {
	return (uint16_t) (cpu.r[n] << 8 | cpu.r[n + 1]);
}

static void setPair(unsigned n, uint16_t v) {
	cpu.r[n] = (uint8_t) (v >> 8);
	cpu.r[n + 1] = (uint8_t) v;
}

// The arithmetic and logic group's operations by the code in bits 6-3 of their second byte, which of
// them keep their result (the rest compare), their main-table opcodes with an immediate byte to A (ANI to
// EQI), and those with (V,wa) and a byte (ANIW to EQIW; 0 for none)
static const char* const aluNames[16] = {
	"", "ANA", "XRA", "ORA", "ADDNC", "GTA", "SUBNB", "LTA", "ADD", "ONA", "ADC", "OFFA", "SUB", "NEA", "SBB", "EQA"
};
static const bool aluKeeps[16] = { 0, 1, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0 };
static const uint8_t aluImmediate[16] = {
	0, 0x07, 0x16, 0x17, 0x26, 0x27, 0x36, 0x37, 0x46, 0x47, 0x56, 0x57, 0x66, 0x67, 0x76, 0x77
};
static const uint8_t aluWorking[16] = { 0, 0x05, 0, 0x15, 0, 0x25, 0, 0x35, 0, 0x45, 0, 0x55, 0, 0x65, 0, 0x75 };

// After one arithmetic or logic instruction at 0100: its states, its result, PSW and PC
static void aluCheck(const char* prefix, int states, int wantStates, int length, long got, long want, uint8_t post) {
	check(at(prefix, "states"), states, wantStates);
	check(at(prefix, "result"), got, want);
	check(at(prefix, "PSW"), cpu.psw, post);
	check(at(prefix, "PC"), cpu.pc, 0x0100 + length);
}

// Registers with values unlike the operands' (C1-C8)
static void fill(void) {
	for (unsigned n = 0; n < 8; n++) {
		cpu.r[n] = (uint8_t) (0xC1 + n);
	}
}

// One arithmetic or logic operation (its code) with a the operand it works on and b the other, from PSW
// pre: result is what it works out and post the PSW after. Every form: A,r and r,A (60), A,byte, r,byte
// and sr2,byte (64), wa,byte, A,(rpa) (70) and A,(V,wa) (74). Checks the states, where the result goes
// (or that a compare leaves its operand), PSW, PC, the other registers and that b is left.
static void alu(unsigned code, uint8_t a, uint8_t b, uint8_t pre, uint8_t result, uint8_t post) {
	uint8_t const want = aluKeeps[code] ? result : a;
	char prefix[64];
	uint8_t regs[8];
	// A,r and r,A, with each register but A
	for (unsigned form = 0; form < 2; form++) {
		if (form == 1 && (code == 9 || code == 11)) {
			break;   // ONA and OFFA have no r,A form
		}
		for (unsigned n = 0; n < 8; n++) {
			if (n == A) {
				continue;
			}
			if (form == 0) {
				snprintf(prefix, sizeof(prefix), "%s A,%s %02X,%02X", aluNames[code], regNames[n], a, b);
			} else {
				snprintf(prefix, sizeof(prefix), "%s %s,A %02X,%02X", aluNames[code], regNames[n], a, b);
			}
			unsigned const dest = form ? n : A, source = form ? A : n;
			PROGRAM(0x0100, 0x60, (uint8_t) ((form ? 0 : 0x80) | code << 3 | n));
			fill();
			cpu.r[dest] = a, cpu.r[source] = b, cpu.psw = pre;
			memcpy(regs, cpu.r, 8);
			regs[dest] = want;
			int const states = step();
			aluCheck(prefix, states, 8, 2, cpu.r[dest], want, post);
			check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
		}
	}
	// A,byte
	snprintf(prefix, sizeof(prefix), "%s A,byte %02X,%02X", aluNames[code], a, b);
	PROGRAM(0x0100, aluImmediate[code], b);
	fill();
	cpu.r[A] = a, cpu.psw = pre;
	memcpy(regs, cpu.r, 8);
	regs[A] = want;
	int states = step();
	aluCheck(prefix, states, 7, 2, cpu.r[A], want, post);
	check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
	// r,byte, every register
	for (unsigned n = 0; n < 8; n++) {
		snprintf(prefix, sizeof(prefix), "%s %s,byte %02X,%02X", aluNames[code], regNames[n], a, b);
		PROGRAM(0x0100, 0x64, (uint8_t) (code << 3 | n), b);
		fill();
		cpu.r[n] = a, cpu.psw = pre;
		memcpy(regs, cpu.r, 8);
		regs[n] = want;
		states = step();
		aluCheck(prefix, states, 11, 3, cpu.r[n], want, post);
		check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
	}
	// sr2,byte: port A's latch; port B all outputs; port C with PC0, PC1 and PC3-PC6 outputs from the latch
	// and its pins as the latch (PC2 and PC7 inputs); MK. A result kept is written to the latch (and its
	// pins) or MK.
	for (unsigned n = 0; n < 4; n++) {
		snprintf(prefix, sizeof(prefix), "%s %s,byte %02X,%02X", aluNames[code], sr2Names[n], a, b);
		PROGRAM(0x0100, 0x64, (uint8_t) (0x80 | code << 3 | n), b);
		fill();
		cpu.psw = pre;
		bench.pins[PA] = bench.pins[PB] = (uint8_t) ~a;
		if (n == 3) {
			cpu.mk = a;
		} else {
			cpu.port[n] = a;
		}
		cpu.mb = 0, cpu.mc = 0x78, bench.pins[PC] = a;
		states = step();
		aluCheck(prefix, states, aluKeeps[code] ? 17 : 14, 3, n == 3 ? cpu.mk : cpu.port[n], want, post);
		if (n < 3) {
			check(at(prefix, "port writes"), bench.portWrites[n], aluKeeps[code]);
			check(at(prefix, "pins"), bench.portOut[n], aluKeeps[code] ? want | (n == PC ? 0x84 : 0) : -1);
		}
	}
	// wa,byte with V,wa 1234
	if (aluWorking[code]) {
		snprintf(prefix, sizeof(prefix), "%s wa,byte %02X,%02X", aluNames[code], a, b);
		PROGRAM(0x0100, aluWorking[code], 0x34, b);
		fill();
		cpu.r[V] = 0x12, cpu.psw = pre;
		bench.mem[0x1234] = a;
		memcpy(regs, cpu.r, 8);
		states = step();
		aluCheck(prefix, states, aluKeeps[code] ? 16 : 13, 3, bench.mem[0x1234], want, post);
		check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
	}
	// A,(rpa), each rpa, the pair stepped after
	for (unsigned n = 1; n < 8; n++) {
		snprintf(prefix, sizeof(prefix), "%s A,(%s) %02X,%02X", aluNames[code], rpaNames[n], a, b);
		PROGRAM(0x0100, 0x70, (uint8_t) (0x80 | code << 3 | n));
		fill();
		setPair(B, 0x2000), setPair(D, 0x3000), setPair(H, 0x4000);
		cpu.r[A] = a, cpu.psw = pre;
		bench.mem[rpaAddress[n]] = b;
		memcpy(regs, cpu.r, 8);
		uint16_t const stepped = (uint16_t) (rpaAddress[n] + rpaStep[n]);
		regs[A] = want, regs[rpaPair[n]] = (uint8_t) (stepped >> 8), regs[rpaPair[n] + 1] = (uint8_t) stepped;
		states = step();
		aluCheck(prefix, states, 11, 2, cpu.r[A], want, post);
		check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
		check(at(prefix, "operand"), bench.mem[rpaAddress[n]], b);
	}
	// A,(V,wa) with V,wa 1234
	snprintf(prefix, sizeof(prefix), "%s A,(V,wa) %02X,%02X", aluNames[code], a, b);
	PROGRAM(0x0100, 0x74, (uint8_t) (0x80 | code << 3), 0x34);
	fill();
	cpu.r[V] = 0x12, cpu.r[A] = a, cpu.psw = pre;
	bench.mem[0x1234] = b;
	memcpy(regs, cpu.r, 8);
	regs[A] = want;
	states = step();
	aluCheck(prefix, states, 14, 3, cpu.r[A], want, post);
	check(at(prefix, "registers"), memcmp(cpu.r, regs, 8) != 0, 0);
	check(at(prefix, "operand"), bench.mem[0x1234], b);
}

// INR and DCR (op) on register n, or INRW and DCRW on (V,wa) with n 8, from v and PSW pre
static void incDec(const char* name, uint8_t op, unsigned n, uint8_t v, uint8_t pre, uint8_t want, uint8_t post) {
	char prefix[48];
	snprintf(prefix, sizeof(prefix), "%s %02X", name, v);
	PROGRAM(0x0100, op, 0x40);
	fill();
	cpu.psw = pre;
	if (n < 8) {
		cpu.r[n] = v;
	} else {
		cpu.r[V] = 0x12;
		bench.mem[0x1240] = v;
	}
	int const states = step();
	aluCheck(prefix, states, n < 8 ? 4 : 13, n < 8 ? 1 : 2, n < 8 ? cpu.r[n] : bench.mem[0x1240], want, post);
}

// A rotate or shift (48 op2) on register n
static void rotate(const char* name, uint8_t op2, unsigned n, uint8_t v, uint8_t pre, uint8_t want, uint8_t post) {
	char prefix[48];
	snprintf(prefix, sizeof(prefix), "%s %02X", name, v);
	PROGRAM(0x0100, 0x48, op2);
	fill();
	cpu.r[n] = v, cpu.psw = pre;
	int const states = step();
	aluCheck(prefix, states, 8, 2, cpu.r[n], want, post);
	check(at(prefix, "the other register"), cpu.r[n == A ? C : A], n == A ? 0xC4 : 0xC2);
}

static void daa(uint8_t a, uint8_t pre, uint8_t want, uint8_t post) {
	char prefix[32];
	snprintf(prefix, sizeof(prefix), "DAA %02X", a);
	PROGRAM(0x0100, 0x61);
	cpu.r[A] = a, cpu.psw = pre;
	int const states = step();
	aluCheck(prefix, states, 4, 1, cpu.r[A], want, post);
}

// The data sheet's clock cycles and bytes for each opcode by page (the main table, then those after 48,
// 4C, 4D, 60, 64, 70 and 74), and whether it may take PC elsewhere when run
enum { MAIN, P48, P4C, P4D, P60, P64, P70, P74 };
static const uint8_t prefixes[8] = { 0, 0x48, 0x4C, 0x4D, 0x60, 0x64, 0x70, 0x74 };

static struct {
	const char* name;
	uint8_t states, length;
	bool branch;
	int set;
} table[8][256];

static void expect(unsigned page, unsigned op, unsigned count, const char* name, unsigned states, unsigned length,
	bool branch) {
	for (unsigned k = 0; k < count; k++) {
		table[page][op + k].name = name;
		table[page][op + k].states = (uint8_t) states;
		table[page][op + k].length = (uint8_t) length;
		table[page][op + k].branch = branch;
		table[page][op + k].set++;
	}
}

static void fillTable(void) {
	expect(MAIN, 0x00, 1, "NOP", 4, 1, false);
	expect(MAIN, 0x01, 1, "HLT", 6, 1, false);
	expect(MAIN, 0x02, 1, "INX SP", 7, 1, false);
	expect(MAIN, 0x03, 1, "DCX SP", 7, 1, false);
	expect(MAIN, 0x04, 1, "LXI SP", 10, 3, false);
	expect(MAIN, 0x05, 1, "ANIW", 16, 3, false);
	expect(MAIN, 0x07, 1, "ANI A", 7, 2, false);
	expect(MAIN, 0x08, 1, "RET", 11, 1, true);
	expect(MAIN, 0x09, 1, "SIO", 4, 1, false);
	expect(MAIN, 0x0A, 6, "MOV A,r1", 4, 1, false);
	expect(MAIN, 0x10, 1, "EX", 4, 1, false);
	expect(MAIN, 0x11, 1, "EXX", 4, 1, false);
	expect(MAIN, 0x12, 1, "INX BC", 7, 1, false);
	expect(MAIN, 0x13, 1, "DCX BC", 7, 1, false);
	expect(MAIN, 0x14, 1, "LXI BC", 10, 3, false);
	expect(MAIN, 0x15, 1, "ORIW", 16, 3, false);
	expect(MAIN, 0x16, 1, "XRI A", 7, 2, false);
	expect(MAIN, 0x17, 1, "ORI A", 7, 2, false);
	expect(MAIN, 0x18, 1, "RETS", 11, 1, true);
	expect(MAIN, 0x19, 1, "STM", 4, 1, false);
	expect(MAIN, 0x1A, 6, "MOV r1,A", 4, 1, false);
	expect(MAIN, 0x20, 1, "INRW", 13, 2, false);
	expect(MAIN, 0x21, 1, "TABLE", 19, 1, false);
	expect(MAIN, 0x22, 1, "INX DE", 7, 1, false);
	expect(MAIN, 0x23, 1, "DCX DE", 7, 1, false);
	expect(MAIN, 0x24, 1, "LXI DE", 10, 3, false);
	expect(MAIN, 0x25, 1, "GTIW", 13, 3, false);
	expect(MAIN, 0x26, 1, "ADINC A", 7, 2, false);
	expect(MAIN, 0x27, 1, "GTI A", 7, 2, false);
	expect(MAIN, 0x28, 1, "LDAW", 10, 2, false);
	expect(MAIN, 0x29, 7, "LDAX", 7, 1, false);
	expect(MAIN, 0x30, 1, "DCRW", 13, 2, false);
	expect(MAIN, 0x31, 1, "BLOCK", 13, 1, false);   // C 0: one byte
	expect(MAIN, 0x32, 1, "INX HL", 7, 1, false);
	expect(MAIN, 0x33, 1, "DCX HL", 7, 1, false);
	expect(MAIN, 0x34, 1, "LXI HL", 10, 3, false);
	expect(MAIN, 0x35, 1, "LTIW", 13, 3, false);
	expect(MAIN, 0x36, 1, "SUINB A", 7, 2, false);
	expect(MAIN, 0x37, 1, "LTI A", 7, 2, false);
	expect(MAIN, 0x38, 1, "STAW", 10, 2, false);
	expect(MAIN, 0x39, 7, "STAX", 7, 1, false);
	expect(MAIN, 0x41, 3, "INR", 4, 1, false);
	expect(MAIN, 0x44, 1, "CALL", 16, 3, true);
	expect(MAIN, 0x45, 1, "ONIW", 13, 3, false);
	expect(MAIN, 0x46, 1, "ADI A", 7, 2, false);
	expect(MAIN, 0x47, 1, "ONI A", 7, 2, false);
	expect(MAIN, 0x49, 3, "MVIX", 10, 2, false);
	expect(MAIN, 0x4E, 2, "JRE", 13, 2, true);
	expect(MAIN, 0x51, 3, "DCR", 4, 1, false);
	expect(MAIN, 0x54, 1, "JMP", 10, 3, true);
	expect(MAIN, 0x55, 1, "OFFIW", 13, 3, false);
	expect(MAIN, 0x56, 1, "ACI A", 7, 2, false);
	expect(MAIN, 0x57, 1, "OFFI A", 7, 2, false);
	expect(MAIN, 0x58, 8, "BIT", 10, 2, false);
	expect(MAIN, 0x61, 1, "DAA", 4, 1, false);
	expect(MAIN, 0x62, 1, "RETI", 15, 1, true);
	expect(MAIN, 0x63, 1, "CALB", 13, 1, true);
	expect(MAIN, 0x65, 1, "NEIW", 13, 3, false);
	expect(MAIN, 0x66, 1, "SUI A", 7, 2, false);
	expect(MAIN, 0x67, 1, "NEI A", 7, 2, false);
	expect(MAIN, 0x68, 8, "MVI", 7, 2, false);
	expect(MAIN, 0x71, 1, "MVIW", 13, 3, false);
	expect(MAIN, 0x72, 1, "SOFTI", 19, 1, true);
	expect(MAIN, 0x73, 1, "JB", 4, 1, true);
	expect(MAIN, 0x75, 1, "EQIW", 13, 3, false);
	expect(MAIN, 0x76, 1, "SBI A", 7, 2, false);
	expect(MAIN, 0x77, 1, "EQI A", 7, 2, false);
	expect(MAIN, 0x78, 8, "CALF", 16, 2, true);
	expect(MAIN, 0x80, 64, "CALT", 19, 1, true);
	expect(MAIN, 0xC0, 64, "JR", 13, 1, true);
	for (unsigned page = 1; page < 8; page++) {
		expect(MAIN, prefixes[page], 1, "prefix", 0, 0, false);
	}
	// What the data sheet doesn't list (see the notes in upd7801.inc)
	expect(MAIN, 0x06, 1, "undefined", 4, 1, false);
	expect(MAIN, 0x40, 1, "undefined", 4, 1, false);
	expect(MAIN, 0x50, 1, "undefined", 4, 1, false);
	expect(P48, 0x00, 5, "SKIT", 8, 2, false);
	expect(P48, 0x0A, 1, "SKC", 8, 2, false);
	expect(P48, 0x0C, 1, "SKZ", 8, 2, false);
	expect(P48, 0x10, 5, "SKNIT", 8, 2, false);
	expect(P48, 0x1A, 1, "SKNC", 8, 2, false);
	expect(P48, 0x1C, 1, "SKNZ", 8, 2, false);
	for (unsigned n = 0; n < 4; n++) {
		expect(P48, 0x0E + 0x10 * n, 1, "PUSH", 17, 2, false);
		expect(P48, 0x0F + 0x10 * n, 1, "POP", 15, 2, false);
		expect(P70, 0x0E + 0x10 * n, 1, "SSPD-SHLD", 20, 4, false);
		expect(P70, 0x0F + 0x10 * n, 1, "LSPD-LHLD", 20, 4, false);
	}
	expect(P48, 0x20, 1, "EI", 8, 2, false);
	expect(P48, 0x24, 1, "DI", 8, 2, false);
	expect(P48, 0x2A, 1, "CLC", 8, 2, false);
	expect(P48, 0x2B, 1, "STC", 8, 2, false);
	expect(P48, 0x2C, 1, "PEN", 11, 2, false);
	expect(P48, 0x2D, 1, "PEX", 11, 2, false);
	expect(P48, 0x30, 8, "RAL-SHCR", 8, 2, false);
	expect(P48, 0x38, 1, "RLD", 17, 2, false);
	expect(P48, 0x39, 1, "RRD", 17, 2, false);
	expect(P48, 0x3C, 1, "PER", 11, 2, false);
	expect(P4C, 0x00, 0xC0, "IN", 10, 2, false);
	expect(P4C, 0xC0, 4, "MOV A,sr1", 10, 2, false);
	expect(P4C, 0xC8, 1, "MOV A,S", 10, 2, false);
	expect(P4D, 0x00, 0xC0, "OUT", 10, 2, false);
	expect(P4D, 0xC0, 9, "MOV sr,A", 10, 2, false);
	for (unsigned code = 1; code < 16; code++) {
		expect(P60, 0x80 | code << 3, 8, "A,r", 8, 2, false);
		if (code != 9 && code != 11) {
			expect(P60, code << 3, 8, "r,A", 8, 2, false);
		}
		expect(P64, code << 3, 8, "r,byte", 11, 3, false);
		expect(P64, 0x80 | code << 3, 4, "sr2,byte", aluKeeps[code] ? 17 : 14, 3, false);
		expect(P70, 0x80 | code << 3 | 1, 7, "A,(rpa)", 11, 2, false);
		expect(P74, 0x80 | code << 3, 1, "A,(V,wa)", 14, 3, false);
	}
	expect(P70, 0x68, 8, "MOV r,word", 17, 4, false);
	expect(P70, 0x78, 8, "MOV word,r", 17, 4, false);
	for (unsigned page = 1; page < 8; page++) {
		for (unsigned op = 0; op < 256; op++) {
			if (!table[page][op].set) {
				expect(page, op, 1, "undefined", 8, 2, false);
			}
		}
	}
}

int main(void) {
	fillTable();
	// The arithmetic and logic group, by the PSW table: ANA, XRA and ORA set Z only; ADD, ADC, SUB and SBB
	// Z, HC and CY; ADDNC, SUBNB, GTA and LTA those and SK (no carry, no borrow, greater, less); NEA and EQA
	// those and SK (not equal, equal); ONA and OFFA Z and SK (some bit, no bit). L1 and L0 are cleared.
	alu(1, 0xF0, 0x3C, HC | CY, 0x30, HC | CY);
	alu(1, 0x0F, 0xF0, 0, 0x00, Z);
	alu(2, 0xFF, 0x0F, CY, 0xF0, CY);
	alu(2, 0x5A, 0x5A, HC | L1, 0x00, Z | HC);
	alu(3, 0x50, 0x05, Z, 0x55, 0);
	alu(3, 0x00, 0x00, CY | L0, 0x00, Z | CY);
	alu(4, 0x38, 0x08, CY, 0x40, HC | SK);
	alu(4, 0xF0, 0x20, 0, 0x10, CY);
	alu(4, 0x80, 0x80, HC, 0x00, Z | CY);
	alu(5, 0x05, 0x03, CY, 0x01, SK);
	alu(5, 0x03, 0x03, 0, 0xFF, HC | CY);
	alu(5, 0x04, 0x03, 0, 0x00, Z | SK);
	alu(6, 0x10, 0x01, CY, 0x0F, HC | SK);
	alu(6, 0x01, 0x02, 0, 0xFF, HC | CY);
	alu(6, 0x22, 0x22, 0, 0x00, Z | SK);
	alu(7, 0x01, 0x02, 0, 0xFF, HC | CY | SK);
	alu(7, 0x02, 0x01, CY, 0x01, 0);
	alu(8, 0x0F, 0x01, CY, 0x10, HC);
	alu(8, 0xFF, 0x01, 0, 0x00, Z | HC | CY);
	alu(8, 0x70, 0x90, 0, 0x00, Z | CY);
	alu(9, 0x81, 0x01, HC | CY, 0x01, HC | CY | SK);
	alu(9, 0x80, 0x01, 0, 0x00, Z);
	alu(10, 0x0E, 0x01, CY, 0x10, HC);
	alu(10, 0x0E, 0x01, 0, 0x0F, 0);
	alu(10, 0xFF, 0x00, CY, 0x00, Z | HC | CY);
	alu(11, 0x80, 0x01, CY, 0x00, Z | CY | SK);
	alu(11, 0x81, 0x01, 0, 0x01, 0);
	alu(12, 0x10, 0x01, CY, 0x0F, HC);
	alu(12, 0x00, 0x01, 0, 0xFF, HC | CY);
	alu(12, 0x55, 0x55, 0, 0x00, Z);
	alu(13, 0x05, 0x03, 0, 0x02, SK);
	alu(13, 0x03, 0x03, 0, 0x00, Z);
	alu(13, 0x03, 0x05, 0, 0xFE, HC | CY | SK);
	alu(14, 0x10, 0x00, CY, 0x0F, HC);
	alu(14, 0x00, 0x00, CY, 0xFF, HC | CY);
	alu(14, 0x05, 0x04, CY, 0x00, Z);
	alu(14, 0x05, 0x04, 0, 0x01, 0);
	alu(15, 0x03, 0x03, 0, 0x00, Z | SK);
	alu(15, 0x03, 0x05, 0, 0xFE, HC | CY);
	// A with itself
	{
		PROGRAM(0x0100, 0x60, 0xC1, 0x60, 0x09);
		cpu.r[A] = 0x81;
		step();
		check("ADD A,A", cpu.r[A], 0x02);
		check("ADD A,A PSW", cpu.psw, CY);
		step();
		check("ANA A,A", cpu.r[A], 0x02);
		check("ANA A,A PSW", cpu.psw, CY);
	}
	// INR and DCR (A, B, C), INRW and DCRW: Z and HC set, CY kept, a skip on the carry out or borrow
	incDec("INR A", 0x41, A, 0x0F, 0, 0x10, HC);
	incDec("INR B", 0x42, B, 0xFF, CY, 0x00, Z | HC | SK | CY);
	incDec("INR C", 0x43, C, 0x41, Z | HC | L1, 0x42, 0);
	incDec("INR A", 0x41, A, 0xFF, 0, 0x00, Z | HC | SK);
	incDec("DCR A", 0x51, A, 0x10, CY, 0x0F, HC | CY);
	incDec("DCR B", 0x52, B, 0x00, 0, 0xFF, HC | SK);
	incDec("DCR C", 0x53, C, 0x01, HC, 0x00, Z);
	incDec("DCR C", 0x53, C, 0x00, CY, 0xFF, HC | SK | CY);
	incDec("INRW", 0x20, 8, 0xFF, 0, 0x00, Z | HC | SK);
	incDec("INRW", 0x20, 8, 0x7F, CY, 0x80, HC | CY);
	incDec("DCRW", 0x30, 8, 0x00, CY, 0xFF, HC | SK | CY);
	incDec("DCRW", 0x30, 8, 0x02, Z, 0x01, 0);
	// Rotates through CY (RAL, RAR, RCL, RCR) and shifts with 0 in (SHAL, SHAR, SHCL, SHCR), on A or C: CY
	// set, nothing else
	rotate("RAL", 0x30, A, 0x81, 0, 0x02, CY);
	rotate("RAL", 0x30, A, 0x40, CY | Z | HC, 0x81, Z | HC);
	rotate("RAR", 0x31, A, 0x81, 0, 0x40, CY);
	rotate("RAR", 0x31, A, 0x02, CY, 0x81, 0);
	rotate("RCL", 0x32, C, 0x80, CY, 0x01, CY);
	rotate("RCL", 0x32, C, 0x00, 0, 0x00, 0);
	rotate("RCR", 0x33, C, 0x01, 0, 0x00, CY);
	rotate("RCR", 0x33, C, 0x00, CY, 0x80, 0);
	rotate("SHAL", 0x34, A, 0xC1, CY, 0x82, CY);
	rotate("SHAL", 0x34, A, 0x41, CY, 0x82, 0);
	rotate("SHAR", 0x35, A, 0x83, 0, 0x41, CY);
	rotate("SHAR", 0x35, A, 0x82, CY | Z, 0x41, Z);
	rotate("SHCL", 0x36, C, 0x80, 0, 0x00, CY);
	rotate("SHCL", 0x36, C, 0x01, CY, 0x02, 0);
	rotate("SHCR", 0x37, C, 0x02, CY, 0x01, 0);
	rotate("SHCR", 0x37, C, 0x81, HC, 0x40, HC | CY);
	// RLD and RRD: digits around A's low one and (HL)'s two; PSW kept
	{
		PROGRAM(0x0100, 0x48, 0x38, 0x48, 0x39);
		setPair(H, 0x2345);
		bench.mem[0x2345] = 0x34;
		cpu.r[A] = 0x12, cpu.psw = Z | CY;
		check("RLD states", step(), 17);
		check("RLD (HL)", bench.mem[0x2345], 0x42);
		check("RLD A", cpu.r[A], 0x13);
		check("RRD states", step(), 17);
		check("RRD (HL)", bench.mem[0x2345], 0x34);
		check("RRD A", cpu.r[A], 0x12);
		check("RLD and RRD keep PSW", cpu.psw, Z | CY);
		check("RLD and RRD keep HL", pair(H), 0x2345);
		check("PC after RLD and RRD", cpu.pc, 0x0104);
	}
	// DAA: the sums of BCD additions made decimal
	daa(0x3C, 0, 0x42, HC);             // 15 + 27
	daa(0x9A, 0, 0x00, Z | HC | CY);    // 99 + 01
	daa(0x61, HC, 0x67, 0);             // 38 + 29
	daa(0x20, CY, 0x80, CY);            // 90 + 90
	daa(0xB0, 0, 0x10, CY);             // 50 + 60
	daa(0x46, 0, 0x46, 0);              // 12 + 34
	daa(0x32, HC, 0x38, 0);             // 19 + 19
	daa(0x32, HC | CY, 0x98, CY);       // 99 + 99
	// STC and CLC
	{
		PROGRAM(0x0100, 0x48, 0x2B, 0x48, 0x2A);
		cpu.psw = Z | HC;
		check("STC states", step(), 8);
		check("STC", cpu.psw, Z | HC | CY);
		check("CLC states", step(), 8);
		check("CLC", cpu.psw, Z | HC);
	}
	// Moves between A and B-L
	{
		PROGRAM(0x0100, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F);
		for (unsigned n = 0; n < 8; n++) {
			cpu.r[n] = (uint8_t) (0x10 * n + 1);
		}
		cpu.psw = Z | HC | CY;
		char name[32];
		for (unsigned n = B; n <= L; n++) {
			snprintf(name, sizeof(name), "MOV A,%s", regNames[n]);
			check(at(name, "states"), step(), 4);
			check(name, cpu.r[A], 0x10 * n + 1);
		}
		cpu.r[A] = 0x99;
		for (unsigned n = B; n <= L; n++) {
			snprintf(name, sizeof(name), "MOV %s,A", regNames[n]);
			check(at(name, "states"), step(), 4);
			check(name, cpu.r[n], 0x99);
		}
		check("MOV keeps V", cpu.r[V], 0x01);
		check("MOV keeps PSW", cpu.psw, Z | HC | CY);
		check("PC after MOVs", cpu.pc, 0x010C);
	}
	// MVI to each register (V, B-H, A, then L: L1 and L0 are separate flags)
	{
		PROGRAM(0x0100, 0x68, 0x80, 0x6A, 0x82, 0x6B, 0x83, 0x6C, 0x84, 0x6D, 0x85, 0x6E, 0x86, 0x69, 0x81, 0x6F, 0x87);
		cpu.psw = Z | HC | CY;
		for (unsigned i = 0; i < 8; i++) {
			check("MVI states", step(), 7);
		}
		for (unsigned n = 0; n < 8; n++) {
			check(at("MVI", regNames[n]), cpu.r[n], 0x80 + n);
		}
		check("MVI keeps Z, HC and CY", cpu.psw & (Z | HC | CY), Z | HC | CY);
		check("PC after MVIs", cpu.pc, 0x0110);
	}
	// LXI: the low byte first
	{
		PROGRAM(0x0100, 0x04, 0x34, 0x12, 0x14, 0x78, 0x56, 0x24, 0xBC, 0x9A, 0x34, 0xF0, 0xDE);
		check("LXI SP states", step(), 10);
		check("LXI SP", cpu.sp, 0x1234);
		check("LXI BC states", step(), 10);
		check("LXI BC", pair(B), 0x5678);
		check("LXI DE states", step(), 10);
		check("LXI DE", pair(D), 0x9ABC);
		check("LXI HL states", step(), 10);
		check("LXI HL", pair(H), 0xDEF0);
		check("PC after LXIs", cpu.pc, 0x010C);
	}
	// MOV r,word and MOV word,r
	for (unsigned n = 0; n < 8; n++) {
		char name[32];
		snprintf(name, sizeof(name), "MOV %s,word", regNames[n]);
		PROGRAM(0x0100, 0x70, (uint8_t) (0x68 + n), 0x45, 0x23);
		bench.mem[0x2345] = (uint8_t) (0xA0 + n);
		check(at(name, "states"), step(), 17);
		check(name, cpu.r[n], 0xA0 + n);
		check(at(name, "PC"), cpu.pc, 0x0104);
		snprintf(name, sizeof(name), "MOV word,%s", regNames[n]);
		PROGRAM(0x0100, 0x70, (uint8_t) (0x78 + n), 0x45, 0x23);
		cpu.r[n] = (uint8_t) (0xB0 + n);
		check(at(name, "states"), step(), 17);
		check(name, bench.mem[0x2345], 0xB0 + n);
		check(at(name, "PC"), cpu.pc, 0x0104);
	}
	// MVIW, STAW and LDAW at V,wa
	{
		PROGRAM(0x0100, 0x71, 0x10, 0x5A, 0x38, 0x11, 0x28, 0x10);
		cpu.r[V] = 0x22, cpu.r[A] = 0xC3;
		check("MVIW states", step(), 13);
		check("MVIW", bench.mem[0x2210], 0x5A);
		check("STAW states", step(), 10);
		check("STAW", bench.mem[0x2211], 0xC3);
		check("LDAW states", step(), 10);
		check("LDAW", cpu.r[A], 0x5A);
		check("PC after MVIW, STAW and LDAW", cpu.pc, 0x0107);
	}
	// MVIX to (BC), (DE) and (HL)
	{
		PROGRAM(0x0100, 0x49, 0x11, 0x4A, 0x22, 0x4B, 0x33);
		setPair(B, 0x2000), setPair(D, 0x3000), setPair(H, 0x4000);
		check("MVIX B states", step(), 10);
		check("MVIX D states", step(), 10);
		check("MVIX H states", step(), 10);
		check("MVIX B", bench.mem[0x2000], 0x11);
		check("MVIX D", bench.mem[0x3000], 0x22);
		check("MVIX H", bench.mem[0x4000], 0x33);
		check("MVIX keeps the pairs", pair(B) ^ pair(D) ^ pair(H), 0x2000 ^ 0x3000 ^ 0x4000);
		check("PC after MVIX", cpu.pc, 0x0106);
	}
	// LDAX and STAX with each rpa, the pair stepped after
	for (unsigned n = 1; n < 8; n++) {
		char name[32];
		uint16_t const stepped = (uint16_t) (rpaAddress[n] + rpaStep[n]);
		snprintf(name, sizeof(name), "LDAX %s", rpaNames[n]);
		PROGRAM(0x0100, (uint8_t) (0x28 + n));
		setPair(B, 0x2000), setPair(D, 0x3000), setPair(H, 0x4000);
		bench.mem[rpaAddress[n]] = (uint8_t) (0x60 + n);
		check(at(name, "states"), step(), 7);
		check(name, cpu.r[A], 0x60 + n);
		check(at(name, "pair"), pair(rpaPair[n]), stepped);
		snprintf(name, sizeof(name), "STAX %s", rpaNames[n]);
		PROGRAM(0x0100, (uint8_t) (0x38 + n));
		setPair(B, 0x2000), setPair(D, 0x3000), setPair(H, 0x4000);
		cpu.r[A] = (uint8_t) (0x70 + n);
		check(at(name, "states"), step(), 7);
		check(name, bench.mem[rpaAddress[n]], 0x70 + n);
		check(at(name, "pair"), pair(rpaPair[n]), stepped);
	}
	// SSPD, SBCD, SDED, SHLD and their loads: the low byte first
	{
		static const char* const names[4][2] = {
			{ "SSPD", "LSPD" }, { "SBCD", "LBCD" }, { "SDED", "LDED" }, { "SHLD", "LHLD" }
		};
		static const uint16_t values[4] = { 0x1234, 0x5678, 0x9ABC, 0xDEF0 };
		for (unsigned n = 0; n < 4; n++) {
			PROGRAM(0x0100, 0x70, (uint8_t) (0x0E + 0x10 * n), 0x00, 0x30, 0x70, (uint8_t) (0x0F + 0x10 * n), 0x00, 0x31);
			cpu.sp = values[0], setPair(B, values[1]), setPair(D, values[2]), setPair(H, values[3]);
			POKE(0x3100, 0x21, 0x43);
			check(at(names[n][0], "states"), step(), 20);
			check(at(names[n][0], "low byte"), bench.mem[0x3000], values[n] & 0xFF);
			check(at(names[n][0], "high byte"), bench.mem[0x3001], values[n] >> 8);
			check(at(names[n][1], "states"), step(), 20);
			check(names[n][1], n == 0 ? cpu.sp : pair(2 * n), 0x4321);
			check(at(names[n][1], "PC"), cpu.pc, 0x0108);
		}
	}
	// TABLE: C and B from the instruction's address plus 2 plus A, and the byte after (then JB to BC)
	{
		PROGRAM(0x0100, 0x21, 0x73);
		POKE(0x0105, 0x34, 0x12);
		cpu.r[A] = 3;
		check("TABLE states", step(), 19);
		check("TABLE C", cpu.r[C], 0x34);
		check("TABLE B", cpu.r[B], 0x12);
		check("TABLE PC", cpu.pc, 0x0101);
		check("JB states", step(), 4);
		check("JB", cpu.pc, 0x1234);
		PROGRAM(0x01FF, 0x21);
		POKE(0x0300, 0x78, 0x56);
		cpu.r[A] = 0xFF;
		step();
		check("TABLE across a page", pair(B), 0x5678);
	}
	// BLOCK: (DE)+ from (HL)+ for C+1 bytes, 13 states each; CY kept
	{
		PROGRAM(0x0100, 0x31);
		POKE(0x2000, 0x11, 0x22, 0x33, 0x44);
		setPair(H, 0x2000), setPair(D, 0x3000), cpu.r[C] = 2, cpu.psw = CY;
		check("BLOCK states", step(), 13);
		check("BLOCK repeats", cpu.pc, 0x0100);
		check("BLOCK counts C", cpu.r[C], 1);
		check("BLOCK's next two states", steps(2), 26);
		check("BLOCK ends", cpu.pc, 0x0101);
		check("BLOCK's C at the end", cpu.r[C], 0xFF);
		check("BLOCK moves", bench.mem[0x3000] | bench.mem[0x3001] << 8 | bench.mem[0x3002] << 16, 0x332211);
		check("BLOCK moves C+1", bench.mem[0x3003], 0);
		check("BLOCK's HL", pair(H), 0x2003);
		check("BLOCK's DE", pair(D), 0x3003);
		check("BLOCK keeps CY", cpu.psw, CY);
		PROGRAM(0x0100, 0x31);
		cpu.r[C] = 0;
		step();
		check("BLOCK of one byte", cpu.pc, 0x0101);
		check("BLOCK leaves CY clear", cpu.psw, 0);
	}
	// INX and DCX
	{
		PROGRAM(0x0100, 0x02, 0x03, 0x12, 0x13, 0x22, 0x23, 0x32, 0x33);
		cpu.sp = 0xFFFF, setPair(B, 0x12FF), setPair(D, 0xFFFF), setPair(H, 0x8000), cpu.psw = Z | HC | CY;
		check("INX SP states", step(), 7);
		check("INX SP", cpu.sp, 0x0000);
		check("DCX SP states", step(), 7);
		check("DCX SP", cpu.sp, 0xFFFF);
		check("INX BC states", step(), 7);
		check("INX BC", pair(B), 0x1300);
		check("DCX BC states", step(), 7);
		check("DCX BC", pair(B), 0x12FF);
		step();
		check("INX DE", pair(D), 0x0000);
		step();
		check("DCX DE", pair(D), 0xFFFF);
		step();
		check("INX HL", pair(H), 0x8001);
		check("DCX HL states", step(), 7);
		check("DCX HL", pair(H), 0x8000);
		check("INX and DCX keep PSW", cpu.psw, Z | HC | CY);
	}
	// EX swaps V and A with V' and A'; EXX swaps B-L with B'-L'
	{
		PROGRAM(0x0100, 0x10, 0x11, 0x10, 0x11);
		for (unsigned n = 0; n < 8; n++) {
			cpu.r[n] = (uint8_t) (0x10 + n), cpu.alt[n] = (uint8_t) (0x80 + n);
		}
		check("EX states", step(), 4);
		for (unsigned n = 0; n < 8; n++) {
			check(at("EX", regNames[n]), cpu.r[n], n <= A ? 0x80 + n : 0x10 + n);
			check(at("EX alternate", regNames[n]), cpu.alt[n], n <= A ? 0x10 + n : 0x80 + n);
		}
		check("EXX states", step(), 4);
		for (unsigned n = 0; n < 8; n++) {
			check(at("EXX", regNames[n]), cpu.r[n], 0x80 + n);
			check(at("EXX alternate", regNames[n]), cpu.alt[n], 0x10 + n);
		}
		steps(2);
		for (unsigned n = 0; n < 8; n++) {
			check(at("EX, EXX twice", regNames[n]), cpu.r[n], 0x10 + n);
		}
	}
	// SKC, SKNC, SKZ, SKNZ: SK set when the condition holds, the rest of PSW kept
	{
		static const struct {
			const char* name;
			uint8_t op2, flag;
			bool when;
		} tests[4] = { { "SKC", 0x0A, CY, true }, { "SKNC", 0x1A, CY, false }, { "SKZ", 0x0C, Z, true },
			{ "SKNZ", 0x1C, Z, false } };
		for (unsigned i = 0; i < 4; i++) {
			for (unsigned set = 0; set < 2; set++) {
				PROGRAM(0x0100, 0x48, tests[i].op2);
				uint8_t const pre = (uint8_t) (HC | (set ? tests[i].flag : 0));
				cpu.psw = pre;
				check(at(tests[i].name, "states"), step(), 8);
				check(at(tests[i].name, set ? "with the flag" : "without the flag"), cpu.psw,
					pre | (set == tests[i].when ? SK : 0));
			}
		}
	}
	// BIT bit,wa: SK set if the bit of (V,wa) is 1
	for (unsigned bit = 0; bit < 8; bit++) {
		char name[16];
		snprintf(name, sizeof(name), "BIT %u", bit);
		PROGRAM(0x0100, (uint8_t) (0x58 + bit), 0x40);
		cpu.r[V] = 0x12, cpu.psw = CY;
		bench.mem[0x1240] = (uint8_t) (1u << bit);
		check(at(name, "states"), step(), 10);
		check(at(name, "set"), cpu.psw, CY | SK);
		check(at(name, "PC"), cpu.pc, 0x0102);
		PROGRAM(0x0100, (uint8_t) (0x58 + bit), 0x40);
		cpu.r[V] = 0x12;
		bench.mem[0x1240] = (uint8_t) ~(1u << bit);
		step();
		check(at(name, "clear"), cpu.psw, 0);
	}
	// Skips: the instruction after one that set SK is passed over, its bytes and its clock cycles, nothing
	// else done; SK is cleared after it
	{
		PROGRAM(0x0100, 0x67, 0x05, 0x14, 0x34, 0x12, 0x0A);
		cpu.r[A] = 3, cpu.r[B] = 0x77;
		check("NEI skipping states", step(), 7);
		check("NEI sets SK", cpu.psw, SK | HC | CY);
		check("skipped LXI states", step(), 10);
		check("skipped LXI's PC", cpu.pc, 0x0105);
		check("skipped LXI leaves BC", pair(B), 0x7700);
		check("SK cleared after a skip", cpu.psw, HC | CY);
		check("after a skip states", step(), 4);
		check("after a skip runs", cpu.r[A], 0x77);
		// A skipped skip doesn't skip
		PROGRAM(0x0100, 0x48, 0x2B, 0x48, 0x0A, 0x48, 0x0A, 0x69, 0x77);
		steps(2);
		check("SKC skipped states", step(), 8);
		check("SKC skipped clears SK", cpu.psw, CY);
		step();
		check("after a skipped SKC", cpu.r[A], 0x77);
		// Skipped jumps, calls and returns don't go, nor push or pop
		PROGRAM(0x0100, 0x48, 0x2B, 0x48, 0x0A, 0x44, 0x00, 0x20, 0x48, 0x0A, 0x54, 0x00, 0x20, 0x48, 0x0A, 0x08,
			0x48, 0x0A, 0xC5, 0x48, 0x0A, 0x80, 0x48, 0x0A, 0x48, 0x0E, 0x48, 0x0A, 0x70, 0x3E, 0x00, 0x30, 0x48,
			0x0A, 0x64, 0x11, 0x55);
		steps(2);
		check("skipped CALL states", step(), 16);
		check("skipped CALL's PC", cpu.pc, 0x0107);
		steps(1);
		check("skipped JMP states", step(), 10);
		check("skipped JMP's PC", cpu.pc, 0x010C);
		steps(1);
		check("skipped RET states", step(), 11);
		check("skipped RET's PC", cpu.pc, 0x010F);
		steps(1);
		check("skipped JR states", step(), 13);
		check("skipped JR's PC", cpu.pc, 0x0112);
		steps(1);
		check("skipped CALT states", step(), 19);
		check("skipped CALT's PC", cpu.pc, 0x0115);
		steps(1);
		check("skipped PUSH states", step(), 17);
		check("skipped PUSH's PC", cpu.pc, 0x0119);
		steps(1);
		check("skipped SHLD states", step(), 20);
		check("skipped SHLD's PC", cpu.pc, 0x011F);
		steps(1);
		check("skipped XRI A,byte states", step(), 11);
		check("skipped XRI A,byte's PC", cpu.pc, 0x0124);
		check("skipped instructions keep SP", cpu.sp, 0x8000);
		check("skipped instructions write nothing", bench.writes, 0);
		check("skipped XRI keeps A", cpu.r[A], 0);
		// RETS: a return, and the instruction there skipped: 11 states, then the skipped one's
		PROGRAM(0x0100, 0x44, 0x00, 0x20, 0x6A, 0x11, 0x6B, 0x22);
		POKE(0x2000, 0x18);
		step();
		check("RETS states", step(), 11);
		check("RETS returns", cpu.pc, 0x0103);
		check("RETS sets SK", cpu.psw, SK);
		check("RETS's skipped MVI states", step(), 7);
		check("RETS's skipped MVI", cpu.r[B], 0);
		step();
		check("after RETS's skip", cpu.r[C], 0x22);
		check("RETS's SP", cpu.sp, 0x8000);
	}
	// The string flags: MVI A sets L1 and MVI L and LXI H set L0, every other instruction clears both. An
	// MVI A run with L1 set is passed over (its byte too, in its 7 states), as are MVI L and LXI H with L0.
	{
		PROGRAM(0x0100, 0x69, 0x11, 0x69, 0x22, 0x69, 0x33, 0x00, 0x69, 0x44);
		check("MVI A states", step(), 7);
		check("MVI A sets L1", cpu.psw, L1);
		check("MVI A after MVI A states", step(), 7);
		check("MVI A after MVI A", cpu.r[A], 0x11);
		check("MVI A after MVI A's PC", cpu.pc, 0x0104);
		check("MVI A after MVI A keeps L1", cpu.psw, L1);
		step();
		check("a third MVI A", cpu.r[A], 0x11);
		step();
		check("NOP clears L1", cpu.psw, 0);
		step();
		check("MVI A after NOP", cpu.r[A], 0x44);
		PROGRAM(0x0100, 0x34, 0x34, 0x12, 0x6F, 0x56, 0x34, 0x78, 0x9A, 0x69, 0x77, 0x6F, 0x88, 0x34, 0xBC, 0x9A);
		step();
		check("LXI H sets L0", cpu.psw, L0);
		check("MVI L after LXI H states", step(), 7);
		check("MVI L after LXI H", cpu.r[L], 0x34);
		check("MVI L after LXI H's PC", cpu.pc, 0x0105);
		check("LXI H after MVI L states", step(), 10);
		check("LXI H after MVI L", pair(H), 0x1234);
		check("LXI H after MVI L's PC", cpu.pc, 0x0108);
		step();
		check("MVI A after L0", cpu.r[A], 0x77);
		check("MVI A sets L1 and clears L0", cpu.psw, L1);
		step();
		check("MVI L after MVI A", cpu.r[L], 0x88);
		check("MVI L sets L0 and clears L1", cpu.psw, L0);
		step();
		check("LXI H after MVI L (passed over)", pair(H), 0x1288);
		// A skipped MVI A keeps L1, so one after it is passed over; other skipped instructions clear it
		PROGRAM(0x0100, 0x69, 0x11, 0x69, 0x22, 0x00, 0x00);
		cpu.psw = SK | L1;
		check("skipped MVI A states", step(), 7);
		check("skipped MVI A keeps L1", cpu.psw, L1);
		step();
		check("MVI A after a skipped one", cpu.r[A], 0);
		cpu.psw = SK | L1 | L0;
		step();
		check("skipped NOP clears L1 and L0", cpu.psw, 0);
	}
	// PUSH and POP: (SP-1) the high byte, (SP-2) the low
	{
		PROGRAM(0x0100, 0x48, 0x0E, 0x48, 0x1E, 0x48, 0x2E, 0x48, 0x3E, 0x48, 0x0F, 0x48, 0x1F, 0x48, 0x2F, 0x48, 0x3F);
		for (unsigned n = 0; n < 8; n++) {
			cpu.r[n] = (uint8_t) (0x10 + n);
		}
		cpu.psw = Z | CY;
		check("PUSH V states", step(), 17);
		check("PUSH V high", bench.mem[0x7FFF], 0x10);
		check("PUSH V low", bench.mem[0x7FFE], 0x11);
		check("PUSH SP", cpu.sp, 0x7FFE);
		steps(3);
		check("PUSH B", bench.mem[0x7FFD] << 8 | bench.mem[0x7FFC], 0x1213);
		check("PUSH D", bench.mem[0x7FFB] << 8 | bench.mem[0x7FFA], 0x1415);
		check("PUSH H", bench.mem[0x7FF9] << 8 | bench.mem[0x7FF8], 0x1617);
		check("POP V states", step(), 15);
		check("POP V", pair(V), 0x1617);
		step();
		check("POP B", pair(B), 0x1415);
		step();
		check("POP D", pair(D), 0x1213);
		step();
		check("POP H", pair(H), 0x1011);
		check("POP SP", cpu.sp, 0x8000);
		check("PUSH and POP keep PSW", cpu.psw, Z | CY);
	}
	// CALL, RET; CALB to BC; CALF to 0800-0FFF; the address after the call pushed
	{
		PROGRAM(0x0100, 0x44, 0x00, 0x20);
		POKE(0x2000, 0x08);
		cpu.psw = Z | CY;
		check("CALL states", step(), 16);
		check("CALL", cpu.pc, 0x2000);
		check("CALL pushes the high byte", bench.mem[0x7FFF], 0x01);
		check("CALL pushes the low byte", bench.mem[0x7FFE], 0x03);
		check("CALL's SP", cpu.sp, 0x7FFE);
		check("RET states", step(), 11);
		check("RET", cpu.pc, 0x0103);
		check("RET's SP", cpu.sp, 0x8000);
		check("CALL and RET keep PSW", cpu.psw, Z | CY);
		PROGRAM(0x0100, 0x63);
		setPair(B, 0x3456);
		check("CALB states", step(), 13);
		check("CALB", cpu.pc, 0x3456);
		check("CALB pushes", bench.mem[0x7FFF] << 8 | bench.mem[0x7FFE], 0x0101);
		static const uint8_t calf[3][2] = { { 0x78, 0x00 }, { 0x7A, 0x34 }, { 0x7F, 0xFF } };
		static const uint16_t calfTo[3] = { 0x0800, 0x0A34, 0x0FFF };
		for (unsigned i = 0; i < 3; i++) {
			load(0x0100, calf[i], 2);
			check("CALF states", step(), 16);
			check("CALF", cpu.pc, calfTo[i]);
			check("CALF pushes", bench.mem[0x7FFF] << 8 | bench.mem[0x7FFE], 0x0102);
		}
	}
	// CALT: through the word at 0080 plus twice bits 5-0 (the low byte first)
	for (unsigned t = 0; t < 64; t++) {
		char name[16];
		snprintf(name, sizeof(name), "CALT %02X", 0x80 + t);
		PROGRAM(0x0200, (uint8_t) (0x80 + t));
		bench.mem[0x80 + 2 * t] = (uint8_t) t;
		bench.mem[0x81 + 2 * t] = 0x30;
		check(at(name, "states"), step(), 19);
		check(name, cpu.pc, 0x3000 + t);
		check(at(name, "pushes"), bench.mem[0x7FFF] << 8 | bench.mem[0x7FFE], 0x0201);
		check(at(name, "SP"), cpu.sp, 0x7FFE);
	}
	// JMP, JB, JR (bits 5-0 from the next instruction), JRE (nine bits, the opcode's bit 0 the sign)
	{
		PROGRAM(0x0100, 0x54, 0x34, 0x12);
		check("JMP states", step(), 10);
		check("JMP", cpu.pc, 0x1234);
		PROGRAM(0x0100, 0x73);
		setPair(B, 0xBEEF);
		check("JB states", step(), 4);
		check("JB", cpu.pc, 0xBEEF);
		for (unsigned d = 0; d < 64; d++) {
			char name[16];
			snprintf(name, sizeof(name), "JR %02X", 0xC0 + d);
			PROGRAM(0x0100, (uint8_t) (0xC0 + d));
			check(at(name, "states"), step(), 13);
			check(name, cpu.pc, 0x0101 + (d < 32 ? (int) d : (int) d - 64));
		}
		static const uint8_t jre[4][2] = { { 0x4E, 0x10 }, { 0x4E, 0xFF }, { 0x4F, 0xF0 }, { 0x4F, 0x00 } };
		static const uint16_t jreTo[4] = { 0x0112, 0x0201, 0x00F2, 0x0002 };
		for (unsigned i = 0; i < 4; i++) {
			load(0x0100, jre[i], 2);
			check("JRE states", step(), 13);
			check("JRE", cpu.pc, jreTo[i]);
		}
	}
	// SOFTI: PSW, PC's high byte and its low pushed, to 0060, IE kept; RETI: PC, then PSW, popped
	{
		PROGRAM(0x0100, 0x72);
		POKE(0x0060, 0x62);
		cpu.psw = Z | HC | CY, cpu.ie = true;
		check("SOFTI states", step(), 19);
		check("SOFTI", cpu.pc, 0x0060);
		check("SOFTI pushes PSW", bench.mem[0x7FFF], Z | HC | CY);
		check("SOFTI pushes PC's high byte", bench.mem[0x7FFE], 0x01);
		check("SOFTI pushes PC's low byte", bench.mem[0x7FFD], 0x01);
		check("SOFTI's SP", cpu.sp, 0x7FFD);
		check("SOFTI keeps IE", cpu.ie, 1);
		check("SOFTI keeps PSW", cpu.psw, Z | HC | CY);
		cpu.psw = 0;
		check("RETI states", step(), 15);
		check("RETI", cpu.pc, 0x0101);
		check("RETI's PSW", cpu.psw, Z | HC | CY);
		check("RETI's SP", cpu.sp, 0x8000);
		PROGRAM(0x0100, 0x62);
		POKE(0x8000, 0x34, 0x12, 0xFF);
		step();
		check("RETI from a crafted stack", cpu.pc, 0x1234);
		check("RETI's PSW bits", cpu.psw, 0x7D);
		// SOFTI with SK set runs (the PSW pushed has SK, RETI skips the instruction after SOFTI)
		PROGRAM(0x0100, 0x72, 0x69, 0x55, 0x00);
		POKE(0x0060, 0x6A, 0x66, 0x62);
		cpu.psw = SK | CY;
		check("SOFTI with SK states", step(), 19);
		check("SOFTI with SK", cpu.pc, 0x0060);
		check("SOFTI pushes SK", bench.mem[0x7FFF], SK | CY);
		check("SOFTI clears SK", cpu.psw, CY);
		step();
		check("SOFTI's routine runs", cpu.r[B], 0x66);
		step();
		check("RETI back into the skip", cpu.psw, SK | CY);
		step();
		check("the skip after SOFTI", cpu.r[A], 0);
		check("the skip's PC", cpu.pc, 0x0103);
	}
	// The stack in the internal RAM
	{
		PROGRAM(0x0100, 0x48, 0x1E, 0x48, 0x3F);
		cpu.sp = 0x0000, setPair(B, 0xABCD);
		step();
		check("PUSH to FFFF", cpu.ram[0x7F], 0xAB);
		check("PUSH to FFFE", cpu.ram[0x7E], 0xCD);
		check("PUSH to the internal RAM writes no memory", bench.writes, 0);
		step();
		check("POP from the internal RAM", pair(H), 0xABCD);
		check("POP's SP", cpu.sp, 0x0000);
	}
	// The internal RAM at FF80-FFFF: its reads and writes don't reach the bus; FF7F does
	{
		PROGRAM(0x0100, 0x69, 0x5A, 0x38, 0x80, 0x0A, 0x28, 0x80, 0x70, 0x7A, 0xFF, 0xFF, 0x70, 0x7B, 0x7F, 0xFF, 0x70,
			0x6C, 0xFF, 0xFF);
		cpu.r[V] = 0xFF, cpu.r[B] = 0x77, cpu.r[C] = 0x66;
		steps(7);
		check("STAW FF80", cpu.ram[0x00], 0x5A);
		check("LDAW FF80", cpu.r[A], 0x5A);
		check("MOV FFFF,B", cpu.ram[0x7F], 0x77);
		check("MOV D,FFFF", cpu.r[D], 0x77);
		check("MOV FF7F,C", bench.mem[0xFF7F], 0x66);
		check("bus FF80", bench.mem[0xFF80], 0);
		check("bus FFFF", bench.mem[0xFFFF], 0);
		check("bus writes", bench.writes, 1);
	}
	// IN and OUT: at B and the byte
	{
		PROGRAM(0x0100, 0x4C, 0x34, 0x4D, 0x56, 0x4C, 0x90, 0x4C, 0xBF);
		cpu.r[B] = 0x12, cpu.psw = Z | CY;
		bench.inValue = 0xA7;
		check("IN states", step(), 10);
		check("IN", cpu.r[A], 0xA7);
		check("IN address", bench.inAddr, 0x1234);
		check("OUT states", step(), 10);
		check("OUT address", bench.outAddr, 0x1256);
		check("OUT", bench.outValue, 0xA7);
		cpu.r[B] = 0xFF;
		step();
		check("IN at FF90 isn't the internal RAM", bench.inAddr, 0xFF90);
		step();
		check("IN BF", bench.inAddr, 0xFFBF);
		check("IN and OUT keep PSW", cpu.psw, Z | CY);
		check("IN and OUT read and write no memory", bench.writes, 0);
		// Without UPD7801_IN and UPD7801_OUT, on the bus; without UPD7801_SERIAL, FF comes in
		PROGRAM(0x0100, 0x4C, 0x34, 0x4D, 0x56, 0x09, 0x00, 0x00, 0x00);
		cpu.r[B] = 0x12;
		bench.mem[0x1234] = 0x6B;
		plainStep(&bench, &cpu);
		check("default IN", cpu.r[A], 0x6B);
		plainStep(&bench, &cpu);
		check("default OUT", bench.mem[0x1256], 0x6B);
		for (int i = 0; i < 4; i++) {
			plainStep(&bench, &cpu);
		}
		check("default serial byte in", cpu.s, 0xFF);
		check("default serial INTS", cpu.irq, FS);
	}
	// Port A: an output latch, written to the pins and read back (its pins aren't)
	{
		PROGRAM(0x0100, 0x69, 0xA5, 0x4D, 0xC0, 0x0A, 0x4C, 0xC0);
		bench.pins[PA] = 0x3C;
		step();
		check("MOV PA,A states", step(), 10);
		check("MOV PA,A latch", cpu.port[PA], 0xA5);
		check("MOV PA,A pins", bench.portOut[PA], 0xA5);
		check("MOV PA,A writes", bench.portWrites[PA], 1);
		step();
		check("MOV A,PA states", step(), 10);
		check("MOV A,PA reads the latch", cpu.r[A], 0xA5);
	}
	// Port B: MB's 1 bits inputs, 0 bits outputs (after reset all inputs); the latch written in both
	// modes; a read gives the inputs' pins and the outputs' latch
	{
		PROGRAM(0x0100, 0x00);
		bench.pins[PB] = 0x3C;
		check("MOV A,PB states", RUN(0x4C, 0xC1), 10);
		check("MOV A,PB from inputs", cpu.r[A], 0x3C);
		cpu.r[A] = 0xA0;
		check("MOV PB,A states", RUN(0x4D, 0xC1), 10);
		check("MOV PB,A latch", cpu.port[PB], 0xA0);
		check("MOV PB,A with every pin an input", bench.portOut[PB], 0xFF);
		cpu.r[A] = 0x0F;
		check("MOV MB,A states", RUN(0x4D, 0xC4), 10);
		check("MOV MB,A", cpu.mb, 0x0F);
		check("MOV MB,A pins", bench.portOut[PB], 0xAF);
		RUN(0x4C, 0xC1);
		check("MOV A,PB mixed", cpu.r[A], 0xAC);
		check("ORI PB,byte states", RUN(0x64, 0x99, 0x80), 17);
		check("ORI PB,byte latch (from the pins read)", cpu.port[PB], 0xAC);
		check("ORI PB,byte pins", bench.portOut[PB], 0xAF);
		cpu.r[A] = 0;
		RUN(0x4D, 0xC4);
		int const reads = bench.portReads[PB];
		RUN(0x4C, 0xC1);
		check("MOV A,PB from outputs", cpu.r[A], 0xAC);
		check("MOV A,PB from outputs reads no pins", bench.portReads[PB], reads);
		check("port B writes", bench.portWrites[PB], 4);
	}
	// Port C: after reset (MC FF) PC0, PC1, PC2 and PC7 inputs and PC3-PC6 the latch, 0. MC's 0 bits make
	// PC0 and PC1 outputs and PC3-PC6 SAK, TO, IO/M (0) and HLDA (0).
	{
		PROGRAM(0x0100, 0x00);
		cpu.tm0 = 0xFF, cpu.tm1 = 0x0F;
		bench.pins[PC] = 0xFF;
		check("MOV A,PC states", RUN(0x4C, 0xC2), 10);
		check("MOV A,PC after reset", cpu.r[A], 0x87);
		cpu.r[A] = 0xFF;
		RUN(0x4D, 0xC2);
		check("MOV PC,A pins", bench.portOut[PC], 0xFF);
		bench.pins[PC] = 0;
		RUN(0x4C, 0xC2);
		check("MOV A,PC latch outputs", cpu.r[A], 0x78);
		cpu.r[A] = 0x7C;
		check("MOV MC,A states", RUN(0x4D, 0xC5), 10);
		check("MOV MC,A", cpu.mc, 0x7C);
		check("MOV MC,A pins", bench.portOut[PC], 0xFF);
		RUN(0x4C, 0xC2);
		check("MOV A,PC with PC0 and PC1 outputs", cpu.r[A], 0x7B);
		cpu.r[A] = 0;
		RUN(0x4D, 0xC5);
		check("control mode pins (ACK set: SAK low)", bench.portOut[PC], 0x87);
		RUN(0x4C, 0xC2);
		check("MOV A,PC control mode", cpu.r[A], 0x03);
		RUN(0x19);
		check("STM sets TO on PC4", bench.portOut[PC], 0x97);
		RUN(0x4D, 0xC8);
		check("MOV S,A resets ACK: SAK high on PC3", bench.portOut[PC], 0x9F);
		RUN(0x4C, 0xC2);
		check("MOV A,PC reads SAK and TO", cpu.r[A], 0x1B);
		bench.pins[PC] = 0xFF;
		RUN(0x4C, 0xC2);
		check("MOV A,PC with PC2 and PC7 high", cpu.r[A], 0x9F);
		cpu.r[A] = 0x10;
		RUN(0x4D, 0xC5);
		int const writes = bench.portWrites[PC];
		cpu.to = false;
		RUN(0x19);
		check("TO doesn't reach PC4 in latch mode", bench.portWrites[PC], writes);
		check("PC4 the latch", bench.portOut[PC] & 0x10, 0x10);
	}
	// Port E: PEN puts B's high four bits on PE15-PE12, PEX B and C on PE15-PE0, PER the address bus
	{
		PROGRAM(0x0100, 0x48, 0x2C, 0x48, 0x2D, 0x48, 0x3C);
		cpu.r[B] = 0xB7, cpu.r[C] = 0x3C;
		check("PEN states", step(), 11);
		check("PEN mode", bench.peMode, UPD7801_PE_NIBBLE);
		check("PEN", bench.pe, 0xB000);
		check("PEX states", step(), 11);
		check("PEX mode", bench.peMode, UPD7801_PE_PORT);
		check("PEX", bench.pe, 0xB73C);
		check("PER states", step(), 11);
		check("PER mode", bench.peMode, UPD7801_PE_BUS);
		check("PER kept", cpu.peMode, UPD7801_PE_BUS);
		check("port E calls", bench.peCalls, 3);
	}
	// MOV A,MK, MOV MK,A, TM0, TM1
	{
		PROGRAM(0x0100, 0x00);
		check("MOV A,MK after reset", (RUN(0x4C, 0xC3), cpu.r[A]), 0xFF);
		cpu.r[A] = 0x15;
		RUN(0x4D, 0xC3);
		check("MOV MK,A", cpu.mk, 0x15);
		cpu.r[A] = 0x9A;
		RUN(0x4D, 0xC6);
		check("MOV TM0,A", cpu.tm0, 0x9A);
		cpu.r[A] = 0x0B;
		RUN(0x4D, 0xC7);
		check("MOV TM1,A", cpu.tm1, 0x0B);
	}
	// The timer: STM sets the timer flip-flop and counts TM1's low four bits and TM0 down every 8 states;
	// on the borrow after 0, INTT is asked for, the flip-flop reset and the count reloaded
	{
		PROGRAM(0x0100, 0x19);
		cpu.tm0 = 2, cpu.tm1 = 0xF0, cpu.mc = 0x6F;
		check("STM states", step(), 4);
		check("STM sets TO", cpu.to, 1);
		check("TO on PC4", bench.portOut[PC] & 0x10, 0x10);
		steps(4);
		check("no INTT before 3 counts", cpu.irq, 0);
		step();
		check("INTT after 3 counts (24 states)", cpu.irq, FT);
		check("the borrow resets TO", cpu.to, 0);
		check("TO off PC4", bench.portOut[PC] & 0x10, 0);
		cpu.irq = 0;
		steps(5);
		check("no INTT before the reloaded count", cpu.irq, 0);
		step();
		check("INTT after the reloaded count", cpu.irq, FT);
		// The longest count, FFF: 4096 counts
		PROGRAM(0x0100, 0x19);
		cpu.tm0 = 0xFF, cpu.tm1 = 0x0F;
		step();
		steps(8190);
		check("no INTT before 4096 counts", cpu.irq, 0);
		step();
		check("INTT after 4096 counts", cpu.irq, FT);
		// STM again restarts it
		PROGRAM(0x0100, 0x19, 0x00, 0x00, 0x19);
		cpu.tm0 = 1;
		steps(3);
		check("no INTT with STM rerun", (step(), cpu.irq), 0);
		steps(3);
		check("INTT 16 states after the rerun", cpu.irq, FT);
		// The timer doesn't count before STM
		PROGRAM(0x0100, 0x00);
		steps(10000);
		check("no timer before STM", cpu.irq, 0);
		check("no TO before STM", cpu.to, 0);
	}
	// The serial port: SIO sends S out (on SO) and takes eight bits in, at 1 MHz: 16 states; then INTS
	// and the ACK flip-flop set (SAK low); MOV S,A and MOV A,S reset it (SAK high)
	{
		PROGRAM(0x0100, 0x69, 0xA5, 0x4D, 0xC8, 0x09, 0x00, 0x00, 0x00, 0x4C, 0xC8);
		cpu.mc = 0x77;
		bench.serialIn = 0x3C;
		steps(2);
		check("MOV S,A", cpu.s, 0xA5);
		check("MOV S,A: SAK high", bench.portOut[PC] & 0x08, 0x08);
		check("SIO states", step(), 4);
		steps(2);
		check("no transfer before 16 states", bench.serials, 0);
		step();
		check("a transfer in 16 states", bench.serials, 1);
		check("the byte out", bench.serialOut, 0xA5);
		check("the byte in", cpu.s, 0x3C);
		check("INTS", cpu.irq, FS);
		check("ACK set: SAK low", bench.portOut[PC] & 0x08, 0);
		check("MOV A,S states", step(), 10);
		check("MOV A,S", cpu.r[A], 0x3C);
		check("MOV A,S: SAK high", bench.portOut[PC] & 0x08, 0x08);
	}
	// Interrupts, each source alone: when its mask bit is 0 and interrupts are enabled, PSW, PC's high and
	// low bytes pushed, interrupts disabled, its request cleared, SK, L1 and L0 cleared, to its vector in
	// 19 states; when masked or disabled, kept asking
	{
		static const struct {
			const char* name;
			uint8_t flag, line;
			uint16_t vector;
		} sources[5] = { { "INT0", F0, 1, 0x0004 }, { "INTT", FT, 0, 0x0008 }, { "INT1", F1, 0, 0x0010 },
			{ "INT2", F2, 0, 0x0020 }, { "INTS", FS, 0, 0x0040 } };
		for (unsigned i = 0; i < 5; i++) {
			char name[48];
			for (unsigned kind = 0; kind < 4; kind++) {
				PROGRAM(0x0123, 0x00);
				bench.lines = sources[i].line;
				cpu.irq = sources[i].flag, cpu.psw = Z | CY | L1;
				cpu.mk = (uint8_t) (kind == 1 ? 0xFF : kind == 2 ? sources[i].flag : ~sources[i].flag);
				cpu.ie = kind != 3;
				int const states = step();
				if (kind == 0) {
					snprintf(name, sizeof(name), "%s taken", sources[i].name);
					check(at(name, "states"), states, 19);
					check(name, cpu.pc, sources[i].vector);
					check(at(name, "pushes PSW"), bench.mem[0x7FFF], Z | CY | L1);
					check(at(name, "pushes PC"), bench.mem[0x7FFE] << 8 | bench.mem[0x7FFD], 0x0123);
					check(at(name, "SP"), cpu.sp, 0x7FFD);
					check(at(name, "IE"), cpu.ie, 0);
					check(at(name, "request"), cpu.irq, 0);
					check(at(name, "PSW"), cpu.psw, Z | CY);
				} else {
					snprintf(name, sizeof(name), "%s %s", sources[i].name,
						kind == 1 ? "masked" : kind == 2 ? "masked by its own bit" : "disabled");
					check(at(name, "states"), states, 4);
					check(name, cpu.pc, 0x0124);
					check(at(name, "request"), cpu.irq, sources[i].flag);
				}
			}
		}
	}
	// The priority: INT0, INTT, INT1, INT2, INTS
	{
		PROGRAM(0x0100, 0x00);
		bench.lines = 1;
		cpu.irq = F0 | FT | F1 | F2 | FS, cpu.mk = ES, cpu.ie = true;
		step();
		check("first INT0", cpu.pc, 0x0004);
		bench.lines = 0;
		static const uint16_t next[4] = { 0x0008, 0x0010, 0x0020, 0x0040 };
		for (unsigned i = 0; i < 4; i++) {
			cpu.ie = true;
			step();
			check("then INTT, INT1, INT2, INTS", cpu.pc, next[i]);
		}
		check("all taken", cpu.irq, 0);
	}
	// INT0 is a level: its request follows its pin
	{
		PROGRAM(0x0100, 0x00, 0x00, 0x00);
		bench.lines = 1;
		step();
		check("INT0 high asks", cpu.irq, F0);
		bench.lines = 0;
		step();
		check("INT0 low doesn't", cpu.irq, 0);
	}
	// INT1 asks on a rising edge, kept after the pin falls; SKIT tests and clears it
	{
		PROGRAM(0x0100, 0x00, 0x00, 0x00, 0x48, 0x02, 0x00, 0x00, 0x48, 0x02, 0x00);
		bench.lines = 2;
		step();
		check("INT1 rising", cpu.irq, F1);
		bench.lines = 0;
		step();
		check("INT1 kept after falling", cpu.irq, F1);
		step();
		check("INT1 falling doesn't ask", cpu.irq, F1);
		check("SKIT F1 states", step(), 8);
		check("SKIT F1 skips", cpu.psw, SK);
		check("SKIT clears F1", cpu.irq, 0);
		step();
		bench.lines = 2;
		step();
		check("INT1 rising again", cpu.irq, F1);
		cpu.irq = 0;
		step();
		check("INT1 held high doesn't ask again", cpu.irq, 0);
	}
	// INT2 asks on the edge ES picks: rising with ES 1, falling with 0
	{
		PROGRAM(0x0100, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
		cpu.mk = 0xFF;
		bench.lines = 4;
		step();
		check("INT2 rising with ES 1", cpu.irq, F2);
		cpu.irq = 0;
		bench.lines = 0;
		step();
		check("INT2 falling with ES 1", cpu.irq, 0);
		cpu.mk = 0xDF;
		bench.lines = 4;
		step();
		check("INT2 rising with ES 0", cpu.irq, 0);
		bench.lines = 0;
		step();
		check("INT2 falling with ES 0", cpu.irq, F2);
	}
	// SKIT and SKNIT for each flag: SKIT skips if it's asked for, SKNIT if not; both clear it
	{
		static const uint8_t flags[5] = { F0, FT, F1, F2, FS };
		for (unsigned i = 0; i < 5; i++) {
			char name[16];
			for (unsigned set = 0; set < 2; set++) {
				for (unsigned negated = 0; negated < 2; negated++) {
					snprintf(name, sizeof(name), "SK%sIT %u", negated ? "N" : "", i);
					PROGRAM(0x0100, 0x48, (uint8_t) (negated << 4 | i));
					bench.lines = i == 0 && set;
					cpu.irq = set ? flags[i] : 0;
					step();
					check(at(name, set ? "set" : "clear"), cpu.psw, (set != negated) ? SK : 0);
					check(at(name, "clears"), cpu.irq, 0);
				}
			}
		}
	}
	// An edge seen as an instruction begins: that instruction runs first and can test it, then it's taken
	{
		PROGRAM(0x0100, 0x48, 0x03, 0x00, 0x00);
		cpu.mk = (uint8_t) ~F2, cpu.ie = true;
		bench.lines = 4;
		check("SKIT F2 as INT2 rises", step(), 8);
		check("SKIT F2 sees it", cpu.psw, SK);
		check("SKIT F2 takes it", cpu.irq, 0);
		step();
		check("so it isn't taken", cpu.pc, 0x0103);
		PROGRAM(0x0100, 0x00, 0x00);
		cpu.mk = (uint8_t) ~F2, cpu.ie = true;
		bench.lines = 4;
		check("an instruction as INT2 rises", step(), 4);
		check("runs", cpu.pc, 0x0101);
		check("then INT2 is taken", step(), 19);
		check("INT2's return", bench.mem[0x7FFE] << 8 | bench.mem[0x7FFD], 0x0101);
	}
	// EI lets interrupts in after the next instruction; DI keeps them out at once
	{
		PROGRAM(0x0100, 0x48, 0x20, 0x00, 0x00);
		bench.lines = 1;
		cpu.mk = 0xFE;
		check("EI states", step(), 8);
		check("EI", cpu.ie, 1);
		step();
		check("not in the instruction after EI", cpu.pc, 0x0103);
		step();
		check("after it", cpu.pc, 0x0004);
		check("its return", bench.mem[0x7FFE] << 8 | bench.mem[0x7FFD], 0x0103);
		PROGRAM(0x0100, 0x48, 0x24, 0x00);
		cpu.mk = 0xFE, cpu.ie = true;
		check("DI states", step(), 8);
		check("DI", cpu.ie, 0);
		bench.lines = 1;
		step();
		check("not after DI", cpu.pc, 0x0103);
	}
	// An interrupt between an instruction that sets SK and the one it skips: the PSW pushed has SK, and
	// RETI comes back into the skip
	{
		PROGRAM(0x0100, 0x67, 0x05, 0x69, 0x99, 0x00);
		POKE(0x0010, 0x62);
		cpu.r[A] = 3;
		step();
		cpu.irq = F1, cpu.mk = (uint8_t) ~F1, cpu.ie = true;
		check("interrupt into a skip", step(), 19);
		check("its PSW pushed", bench.mem[0x7FFF], SK | HC | CY);
		check("SK cleared in it", cpu.psw, HC | CY);
		step();
		check("RETI back to the skip", cpu.pc, 0x0102);
		check("skip after RETI states", step(), 7);
		check("skip after RETI", cpu.r[A], 3);
		check("skip after RETI's PC", cpu.pc, 0x0104);
	}
	// HLT: 6 states, then 4 a Step until a request its mask lets through, which ends it with interrupts
	// enabled or not
	{
		PROGRAM(0x0100, 0x01, 0x00, 0x00);
		bench.lines = 1;
		check("HLT states", step(), 6);
		check("HLT", cpu.halted, 1);
		check("halted states", step(), 4);
		check("halted PC", cpu.pc, 0x0101);
		check("a masked request doesn't end HLT", (step(), cpu.halted), 1);
		cpu.mk = 0xFE;
		check("an unmasked request ends HLT", step(), 4);
		check("HLT ended", cpu.halted, 0);
		check("after HLT", cpu.pc, 0x0102);
		PROGRAM(0x0100, 0x01, 0x00);
		cpu.mk = 0xFE, cpu.ie = true;
		step();
		step();
		bench.lines = 1;
		check("a request seen while halted", step(), 4);
		check("interrupt from HLT", step(), 19);
		check("its vector", cpu.pc, 0x0004);
		check("its return after HLT", bench.mem[0x7FFE] << 8 | bench.mem[0x7FFD], 0x0101);
		// The timer while halted
		PROGRAM(0x0100, 0x19, 0x01, 0x00);
		cpu.tm0 = 3, cpu.mk = (uint8_t) ~FT;
		step();
		step();
		check("halted for the timer", steps(6), 24);
		check("the timer's request while halted", cpu.irq, FT);
		check("the timer's request ends HLT", step(), 4);
		check("HLT ended by the timer", cpu.halted, 0);
		check("after HLT ended by the timer", cpu.pc, 0x0103);
	}
	// Reset: interrupts disabled with their requests cleared, HLT ended, MB, MC and MK FF, PSW 0, the
	// timer stopped with TO reset, ACK set, port E the address bus, the latches 0, PC 0; the registers, SP,
	// TM0, TM1, S and the RAM kept
	{
		PROGRAM(0x0000, 0x00);
		for (unsigned n = 0; n < 8; n++) {
			cpu.r[n] = (uint8_t) (0x31 + n), cpu.alt[n] = (uint8_t) (0x41 + n);
		}
		cpu.pc = 0x1234, cpu.sp = 0x4567, cpu.psw = 0x7D, cpu.irq = 0x1F, cpu.mb = cpu.mc = cpu.mk = 0x12;
		cpu.port[PA] = cpu.port[PB] = cpu.port[PC] = 0x5A, cpu.tm0 = 0x67, cpu.tm1 = 0x08, cpu.s = 0x99;
		cpu.timerOn = cpu.to = cpu.ie = cpu.eiHold = cpu.halted = true, cpu.ack = false, cpu.timer = 100;
		cpu.serial = 5, cpu.peMode = UPD7801_PE_PORT, cpu.ram[0x40] = 0xEE;
		testReset(&cpu);
		check("reset PC", cpu.pc, 0);
		check("reset PSW", cpu.psw, 0);
		check("reset IE", cpu.ie, 0);
		check("reset requests", cpu.irq, 0);
		check("reset ends HLT", cpu.halted, 0);
		check("reset MB", cpu.mb, 0xFF);
		check("reset MC", cpu.mc, 0xFF);
		check("reset MK", cpu.mk, 0xFF);
		check("reset port A", cpu.port[PA], 0);
		check("reset port B", cpu.port[PB], 0);
		check("reset port C", cpu.port[PC], 0);
		check("reset TO", cpu.to, 0);
		check("reset ACK", cpu.ack, 1);
		check("reset port E", cpu.peMode, UPD7801_PE_BUS);
		check("reset stops the serial port", cpu.serial, 0);
		check("reset keeps A", cpu.r[A], 0x32);
		check("reset keeps L'", cpu.alt[L], 0x48);
		check("reset keeps SP", cpu.sp, 0x4567);
		check("reset keeps TM0", cpu.tm0, 0x67);
		check("reset keeps S", cpu.s, 0x99);
		check("reset keeps the RAM", cpu.ram[0x40], 0xEE);
		steps(10000);
		check("the timer stopped after reset", cpu.irq, 0);
		check("the first instruction from 0", cpu.pc, 10000);
	}
	// Save states: a saved one unchanged, a crafted one's bits put right
	{
		PROGRAM(0x0100, 0x19, 0x09, 0x00);
		cpu.tm0 = 0x40, cpu.mc = 0, cpu.psw = Z | CY, cpu.irq = F1, cpu.ie = true;
		steps(2);
		struct Upd7801 saved;
		memcpy(&saved, &cpu, sizeof(cpu));
		testLoaded(&cpu);
		check("a saved state is kept", memcmp(&cpu, &saved, sizeof(cpu)), 0);
		uint8_t const two = 2;
		memcpy(&cpu.ie, &two, 1);
		memcpy(&cpu.halted, &two, 1);
		cpu.psw = 0xFF, cpu.irq = 0xFF, cpu.lines = 0xFF, cpu.peMode = 9, cpu.timer = -5, cpu.serial = 999;
		testLoaded(&cpu);
		uint8_t b;
		memcpy(&b, &cpu.ie, 1);
		check("crafted IE", b, 1);
		memcpy(&b, &cpu.halted, 1);
		check("crafted halt", b, 1);
		check("crafted PSW", cpu.psw, 0x7D);
		check("crafted requests", cpu.irq, 0x1F);
		check("crafted lines", cpu.lines, 0x06);
		check("crafted port E mode", cpu.peMode, UPD7801_PE_PORT);
		check("crafted timer", cpu.timer, 1);
		check("crafted serial count", cpu.serial, 16);
		cpu.timer = 1 << 30, cpu.serial = -3;
		testLoaded(&cpu);
		check("crafted long timer", cpu.timer, 0x8000);
		check("crafted serial count below 0", cpu.serial, 0);
	}
	// Every opcode's clock cycles and length, from zeroed registers and memory: run, and skipped (all but
	// SOFTI, which is never skipped). A skipped instruction takes the cycles it would have run in and does
	// nothing but pass over its bytes; one the data sheet doesn't list does nothing when run either.
	{
		int covered = 0;
		for (unsigned page = 0; page < 8; page++) {
			for (unsigned op = 0; op < 256; op++) {
				char name[64];
				if (page) {
					snprintf(name, sizeof(name), "%s (%02X %02X)", table[page][op].name, prefixes[page], op);
				} else {
					snprintf(name, sizeof(name), "%s (%02X)", table[page][op].name, op);
				}
				check(at(name, "listed once"), table[page][op].set, 1);
				covered++;
				if (!table[page][op].length) {
					continue;
				}
				uint8_t const bytes[2] = { page ? prefixes[page] : (uint8_t) op, (uint8_t) op };
				for (unsigned skipped = 0; skipped < 2; skipped++) {
					if (skipped && !page && op == 0x72) {
						continue;
					}
					load(0x0100, bytes, page ? 2 : 1);
					cpu.psw = skipped ? SK : 0;
					struct Upd7801 before;
					memcpy(&before, &cpu, sizeof(cpu));
					before.pc = (uint16_t) (0x0100 + table[page][op].length), before.psw = 0;
					int const states = step();
					check(at(name, skipped ? "skipped states" : "states"), states, table[page][op].states);
					if (skipped || !table[page][op].branch) {
						check(at(name, skipped ? "skipped length" : "length"), cpu.pc, before.pc);
					}
					if (skipped || strcmp(table[page][op].name, "undefined") == 0) {
						check(at(name, skipped ? "skipped does nothing" : "does nothing"),
							memcmp(&cpu, &before, sizeof(cpu)) != 0, 0);
						check(at(name, "touches nothing outside"), bench.writes + bench.portWrites[0] + bench.portWrites[1]
							+ bench.portWrites[2] + bench.peCalls + (bench.outAddr >= 0) + (bench.inAddr >= 0), 0);
					}
				}
			}
		}
		check("opcodes covered", covered, 8 * 256);
	}
	check("bus cycles at FF80-FFFF", high, 0);
	check("reads of port A's pins", portAReads, 0);
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
