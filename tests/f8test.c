/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The F8's instructions against Fairchild's documents: the example the F8 Guide to Programming (1977) gives
// for each instruction in its Section 6; every pair of operands through the arithmetic and logic, against
// the status Table 2-1 defines (sign, carry, zero, overflow), ICB kept; decimal addition and subtraction for
// every pair of two-digit numbers; the scratchpad through ISAR (its low digit counting round within its
// group of eight); PC0, PC1, DC0 and DC1 (PK, PI, POP, JMP, the LR forms, XDC, ADC, DCI); the branches and
// their conditions (Tables 6-3 to 6-5); the I/O instructions and their ports; the F3850 data sheet's Table
// 3 cycles for every opcode, taken and not; interrupts (ICB, the privileged instructions after which none
// is taken, the acknowledge sequence and its time); reset and save states. Prints what's wrong; exits 1 if
// anything is.
#include "f8/f8.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t mem[0x10000];
	// What each port gives, and the last byte put out to each (-1: none)
	uint8_t in[256];
	int out[256];
	// The ports read and written last (-1: none), and how many inputs and outputs
	int inPort, outPort, ins, outs;
	// INT REQ (nonzero: low, asking), the vector the device gives, whether it keeps asking after the
	// acknowledgment, and the port an output to which raises it (-1: none)
	int intreq;
	uint16_t vector;
	bool hold;
	int raisePort;
	// Acknowledgments, the times INT REQ was looked at, memory reads and writes, and the last eight
	// addresses read
	int acks, looks, reads, writes;
	uint16_t readLog[8];
};

static uint8_t benchRead(struct Bench* m, uint16_t a) {
	m->readLog[m->reads & 7] = a;
	m->reads++;
	return m->mem[a];
}

static void benchWrite(struct Bench* m, uint16_t a, uint8_t v) {
	m->writes++;
	m->mem[a] = v;
}

static uint8_t benchIn(struct Bench* m, unsigned port) {
	m->inPort = (int) port;
	m->ins++;
	return m->in[port & 0xFF];
}

static void benchOut(struct Bench* m, unsigned port, uint8_t v) {
	m->outPort = (int) port;
	m->outs++;
	m->out[port & 0xFF] = v;
	if ((int) port == m->raisePort) {
		m->intreq = 1;
	}
}

static int benchIntreq(struct Bench* m) {
	m->looks++;
	return m->intreq;
}

static uint16_t benchVector(struct Bench* m) {
	m->acks++;
	if (!m->hold) {
		m->intreq = 0;
	}
	return m->vector;
}

#define F8_NAME(x) test##x
#define F8_BUS struct Bench
#define F8_READ(m, a) benchRead(m, a)
#define F8_WRITE(m, a, v) benchWrite(m, a, v)
#define F8_IN(m, port) benchIn(m, port)
#define F8_OUT(m, port, v) benchOut(m, port, v)
#define F8_INTREQ(m) benchIntreq(m)
#define F8_VECTOR(m) benchVector(m)
#include "f8/f8.inc"

static int failures, checks;
static struct Bench bench;
static struct F8 cpu;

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

// A program at address at, a fresh chip there (everything 0), nothing asking for an interrupt
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	for (int i = 0; i < 256; i++) {
		bench.out[i] = -1;
	}
	bench.inPort = bench.outPort = bench.raisePort = -1;
	memset(&cpu, 0, sizeof(cpu));
	cpu.pc0 = at;
	poke(at, bytes, n);
}

#define PROGRAM(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; load(at, p_, sizeof(p_)); } while (0)
#define POKE(at, ...) do { const uint8_t p_[] = { __VA_ARGS__ }; poke(at, p_, sizeof(p_)); } while (0)

static int step(void) {
	return testStep(&bench, &cpu);
}

static int flag(int bit) {
	return (cpu.w & bit) != 0;
}

// O, Z, C and S after an instruction (-1 wants what W had before it), and ICB as it was
static void status(const char* prefix, uint8_t before, int o, int z, int c, int s) {
	check(at(prefix, "O"), flag(F8_O), o < 0 ? (before & F8_O) != 0 : o);
	check(at(prefix, "Z"), flag(F8_Z), z < 0 ? (before & F8_Z) != 0 : z);
	check(at(prefix, "C"), flag(F8_C), c < 0 ? (before & F8_C) != 0 : c);
	check(at(prefix, "S"), flag(F8_S), s < 0 ? (before & F8_S) != 0 : s);
	check(at(prefix, "ICB kept"), cpu.w & F8_ICB, before & F8_ICB);
}

// The status Table 2-1 defines for a + b + carry, worked out another way: C if the sum passes 255, O if
// the sum of the two as signed numbers is out of -128 to 127, Z if the byte is 0, S if its bit 7 is clear
static uint8_t binary(unsigned a, unsigned b, unsigned carry, unsigned* w) {
	unsigned const sum = a + b + carry;
	int const sa = (int) (a ^ 0x80) - 0x80, sb = (int) (b ^ 0x80) - 0x80, signedSum = sa + sb + (int) carry;
	*w = (sum > 255 ? F8_C : 0) | (signedSum < -128 || signedSum > 127 ? F8_O : 0) | ((sum & 0xFF) == 0 ? F8_Z : 0)
		| ((sum & 0x80) ? 0 : F8_S);
	return (uint8_t) sum;
}

// A logical result's status: O and C clear
static unsigned logical(unsigned v) {
	return ((v & 0xFF) == 0 ? F8_Z : 0) | ((v & 0x80) ? 0 : F8_S);
}

// Mismatches in a sweep, and the first
static int sweepFails;
static char sweepFirst[256];

static void sweepStart(void) {
	sweepFails = 0;
	sweepFirst[0] = 0;
}

static void sweepCheck(const char* what, unsigned a, unsigned b, long got, long want) {
	if (got != want) {
		if (!sweepFails) {
			snprintf(sweepFirst, sizeof(sweepFirst), "%s with %02X,%02X: %lX, not %lX", what, a, b, got, want);
		}
		sweepFails++;
	}
}

static void sweepEnd(const char* name) {
	check(name, sweepFails, 0);
	if (sweepFails) {
		printf("  the first: %s\n", sweepFirst);
	}
}

// A two-digit number in BCD
static unsigned bcd(unsigned n) {
	return (n / 10) << 4 | n % 10;
}

// The data sheet's Table 3: the instructions by first opcode, how many opcodes they take, their clock
// periods (S 4, L 6) and bytes (0 for those that jump), and their status: '-' W kept, 'L' O and C cleared
// (logic), 'A' arithmetic, 'W' W or ICB loaded, 'B' a branch, whose second time is when it's taken
static const struct {
	const char* name;
	uint8_t op, count, clocks, taken, bytes;
	char status;
} table3[] = {
	{ "LR A,KU-QL", 0x00, 4, 4, 0, 1, '-' }, { "LR KU-QL,A", 0x04, 4, 4, 0, 1, '-' },
	{ "LR K,P", 0x08, 1, 16, 0, 1, '-' }, { "LR P,K", 0x09, 1, 16, 0, 1, '-' }, { "LR A,IS", 0x0A, 1, 4, 0, 1, '-' },
	{ "LR IS,A", 0x0B, 1, 4, 0, 1, '-' }, { "PK", 0x0C, 1, 16, 0, 0, '-' }, { "LR P0,Q", 0x0D, 1, 16, 0, 0, '-' },
	{ "LR Q,DC", 0x0E, 1, 16, 0, 1, '-' }, { "LR DC,Q", 0x0F, 1, 16, 0, 1, '-' },
	{ "LR DC,H", 0x10, 1, 16, 0, 1, '-' }, { "LR H,DC", 0x11, 1, 16, 0, 1, '-' }, { "SR 1", 0x12, 1, 4, 0, 1, 'L' },
	{ "SL 1", 0x13, 1, 4, 0, 1, 'L' }, { "SR 4", 0x14, 1, 4, 0, 1, 'L' }, { "SL 4", 0x15, 1, 4, 0, 1, 'L' },
	{ "LM", 0x16, 1, 10, 0, 1, '-' }, { "ST", 0x17, 1, 10, 0, 1, '-' }, { "COM", 0x18, 1, 4, 0, 1, 'L' },
	{ "LNK", 0x19, 1, 4, 0, 1, 'A' }, { "DI", 0x1A, 1, 8, 0, 1, 'W' }, { "EI", 0x1B, 1, 8, 0, 1, 'W' },
	{ "POP", 0x1C, 1, 8, 0, 0, '-' }, { "LR W,J", 0x1D, 1, 8, 0, 1, 'W' }, { "LR J,W", 0x1E, 1, 4, 0, 1, '-' },
	{ "INC", 0x1F, 1, 4, 0, 1, 'A' }, { "LI", 0x20, 1, 10, 0, 2, '-' }, { "NI", 0x21, 1, 10, 0, 2, 'L' },
	{ "OI", 0x22, 1, 10, 0, 2, 'L' }, { "XI", 0x23, 1, 10, 0, 2, 'L' }, { "AI", 0x24, 1, 10, 0, 2, 'A' },
	{ "CI", 0x25, 1, 10, 0, 2, 'A' }, { "IN", 0x26, 1, 16, 0, 2, 'L' }, { "OUT", 0x27, 1, 16, 0, 2, '-' },
	{ "PI", 0x28, 1, 26, 0, 0, '-' }, { "JMP", 0x29, 1, 22, 0, 0, '-' }, { "DCI", 0x2A, 1, 24, 0, 3, '-' },
	{ "NOP", 0x2B, 1, 4, 0, 1, '-' }, { "XDC", 0x2C, 1, 8, 0, 1, '-' }, { "DS", 0x30, 15, 6, 0, 1, 'A' },
	{ "LR A,r", 0x40, 15, 4, 0, 1, '-' }, { "LR r,A", 0x50, 15, 4, 0, 1, '-' }, { "LISU", 0x60, 8, 4, 0, 1, '-' },
	{ "LISL", 0x68, 8, 4, 0, 1, '-' }, { "LIS", 0x70, 16, 4, 0, 1, '-' }, { "BT", 0x80, 8, 12, 14, 0, 'B' },
	{ "AM", 0x88, 1, 10, 0, 1, 'A' }, { "AMD", 0x89, 1, 10, 0, 1, 'A' }, { "NM", 0x8A, 1, 10, 0, 1, 'L' },
	{ "OM", 0x8B, 1, 10, 0, 1, 'L' }, { "XM", 0x8C, 1, 10, 0, 1, 'L' }, { "CM", 0x8D, 1, 10, 0, 1, 'A' },
	{ "ADC", 0x8E, 1, 10, 0, 1, '-' }, { "BR7", 0x8F, 1, 8, 10, 0, 'B' }, { "BF", 0x90, 16, 12, 14, 0, 'B' },
	{ "INS 0-1", 0xA0, 2, 8, 0, 1, 'L' }, { "INS 2-15", 0xA2, 14, 16, 0, 1, 'L' },
	{ "OUTS 0-1", 0xB0, 2, 8, 0, 1, '-' }, { "OUTS 2-15", 0xB2, 14, 16, 0, 1, '-' }, { "AS", 0xC0, 15, 4, 0, 1, 'A' },
	{ "ASD", 0xD0, 15, 8, 0, 1, 'A' }, { "XS", 0xE0, 15, 4, 0, 1, 'L' }, { "NS", 0xF0, 15, 4, 0, 1, 'L' },
	// What the manuals don't list (see the notes in f8.inc)
	{ "unlisted", 0x2D, 3, 4, 0, 1, '-' }, { "unlisted", 0x3F, 1, 6, 0, 1, '-' }, { "unlisted", 0x4F, 1, 4, 0, 1, '-' },
	{ "unlisted", 0x5F, 1, 4, 0, 1, '-' }, { "unlisted", 0xCF, 1, 4, 0, 1, '-' }, { "unlisted", 0xDF, 1, 4, 0, 1, '-' },
	{ "unlisted", 0xEF, 1, 4, 0, 1, '-' }, { "unlisted", 0xFF, 1, 4, 0, 1, '-' },
};

// The privileged instructions, after which no interrupt is taken (the Guide, 8.2.1): PK, PI, POP, JMP,
// EI, LR W,J, OUTS 2-15, and OUT to a port other than 0 or 1
static bool privileged(uint8_t op, uint8_t port) {
	return op == 0x0C || op == 0x28 || op == 0x1C || op == 0x29 || op == 0x1B || op == 0x1D
		|| (op >= 0xB2 && op <= 0xBF) || (op == 0x27 && port > 1);
}

int main(void) {
	// The Guide's examples, Section 6, an instruction at a time
	{
		// 6.1 ADC: A as a signed number added to every DC0
		PROGRAM(0x0100, 0x8E, 0x8E);
		cpu.a = 0x3E, cpu.dc0 = 0x209A, cpu.w = 0x0F;
		check("ADC cycles", step(), 10);
		check("ADC +3E", cpu.dc0, 0x20D8);
		check("ADC keeps A", cpu.a, 0x3E);
		check("ADC keeps W", cpu.w, 0x0F);
		cpu.a = 0xA2, cpu.dc0 = 0x213E;
		step();
		check("ADC A2 (negative)", cpu.dc0, 0x20E0);
		PROGRAM(0x0100, 0x8E, 0x8E);
		cpu.a = 0x20, cpu.dc0 = 0xFFF0;
		step();
		check("ADC over FFFF", cpu.dc0, 0x0010);
		cpu.a = 0xF0, cpu.dc0 = 0x0005;
		step();
		check("ADC back under 0", cpu.dc0, 0xFFF5);
		check("ADC leaves DC1", cpu.dc1, 0);
		// 6.2 AI: 3F + 7E
		PROGRAM(0x0100, 0x24, 0x7E);
		cpu.a = 0x3F, cpu.w = F8_C | F8_Z;
		check("AI cycles", step(), 10);
		check("AI 7E", cpu.a, 0xBD);
		status("AI 3F+7E", F8_C | F8_Z, 1, 0, 0, 0);
		check("AI PC0", cpu.pc0, 0x0102);
		// 6.3 AM: C2 + the 2A at 213E, DC0 counting on
		PROGRAM(0x0100, 0x88);
		POKE(0x213E, 0x2A);
		cpu.a = 0xC2, cpu.dc0 = 0x213E, cpu.w = F8_ICB | F8_O | F8_C;
		check("AM cycles", step(), 10);
		check("AM", cpu.a, 0xEC);
		check("AM DC0", cpu.dc0, 0x213F);
		check("AM leaves memory", bench.mem[0x213E], 0x2A);
		status("AM C2+2A", F8_ICB | F8_O | F8_C, 0, 0, 0, 0);
		// 6.4 AMD: 51 + 60 = 111 (AI 66 first); and 80 - 79 (COM, AMD, AI 66, ASD 0 with byte 0 at 1)
		PROGRAM(0x0100, 0x24, 0x66, 0x89);
		POKE(0x12FA, 0x60);
		cpu.a = 0x51, cpu.dc0 = 0x12FA;
		step();
		check("AMD cycles", step(), 10);
		check("AMD 51+60", cpu.a, 0x11);
		check("AMD 51+60 C", flag(F8_C), 1);
		check("AMD DC0", cpu.dc0, 0x12FB);
		PROGRAM(0x0100, 0x18, 0x89, 0x24, 0x66, 0xD0);
		POKE(0x32A1, 0x80);
		cpu.a = 0x79, cpu.dc0 = 0x32A1, cpu.r[0] = 0x01;
		step();
		step();
		step();
		check("ASD cycles", step(), 8);
		check("decimal subtract 80-79", cpu.a, 0x01);
		check("decimal subtract 80-79 C", flag(F8_C), 0);
		// 6.5 AS: 34 + byte 11's 72; 7E + A2 through ISAR 0'27', which I takes round to 0'20'
		PROGRAM(0x0100, 0xCB);
		cpu.a = 0x34, cpu.r[11] = 0x72, cpu.w = F8_ICB | F8_Z;
		check("AS cycles", step(), 4);
		check("AS 11", cpu.a, 0xA6);
		status("AS 34+72", F8_ICB | F8_Z, 1, 0, 0, 0);
		check("AS 11 leaves the byte", cpu.r[11], 0x72);
		static const struct { uint8_t op; uint8_t isar; const char* name; } asForms[] = {
			{ 0xCD, 020, "AS I: 0'27' up to 0'20'" }, { 0xCE, 026, "AS D: 0'27' down to 0'26'" },
			{ 0xCC, 027, "AS S: ISAR kept" },
		};
		for (unsigned i = 0; i < sizeof(asForms) / sizeof(asForms[0]); i++) {
			PROGRAM(0x0100, asForms[i].op);
			cpu.a = 0x7E, cpu.isar = 027, cpu.r[027] = 0xA2;
			step();
			check(at(asForms[i].name, "A"), cpu.a, 0x20);
			check(asForms[i].name, cpu.isar, asForms[i].isar);
			status(asForms[i].name, 0, 0, 0, 1, 1);
		}
		// 6.6 ASD: 42 + 83 = 125 through ISAR 0'54', D taking it to 0'53'
		PROGRAM(0x0100, 0x24, 0x66, 0xDE);
		cpu.a = 0x42, cpu.isar = 054, cpu.r[054] = 0x83;
		step();
		step();
		check("ASD 42+83", cpu.a, 0x25);
		check("ASD 42+83 C", flag(F8_C), 1);
		check("ASD D ISAR", cpu.isar, 053);
		// 6.7 BC forward and back: the displacement added to its own address
		PROGRAM(0x4ADF, 0x82, 0x7F);
		cpu.w = F8_C;
		check("BC taken cycles", step(), 14);
		check("BC +7F from 4AE0", cpu.pc0, 0x4B5F);
		PROGRAM(0xB691, 0x82, 0x80);
		cpu.w = F8_C;
		step();
		check("BC -80 from B692", cpu.pc0, 0xB612);
		PROGRAM(0xB691, 0x82, 0x80);
		check("BC not taken cycles", step(), 12);
		check("BC not taken", cpu.pc0, 0xB693);
		// 6.8 CI: D8 minus 1B, for the status only
		PROGRAM(0x0100, 0x25, 0xD8);
		cpu.a = 0x1B, cpu.w = F8_ICB | F8_Z | F8_S;
		check("CI cycles", step(), 10);
		check("CI keeps A", cpu.a, 0x1B);
		status("CI D8-1B", F8_ICB | F8_Z | F8_S, 0, 0, 1, 0);
		// 6.9 CLR (LIS 0)
		PROGRAM(0x0100, 0x70);
		cpu.a = 0xA0, cpu.w = F8_C | F8_S;
		check("CLR cycles", step(), 4);
		check("CLR", cpu.a, 0);
		check("CLR keeps W", cpu.w, F8_C | F8_S);
		// 6.10 CM: the byte at DC0 minus A, DC0 counting on
		PROGRAM(0x0100, 0x8D);
		POKE(0x0300, 0xD8);
		cpu.a = 0x1B, cpu.dc0 = 0x0300;
		check("CM cycles", step(), 10);
		check("CM keeps A", cpu.a, 0x1B);
		check("CM DC0", cpu.dc0, 0x0301);
		status("CM D8-1B", 0, 0, 0, 1, 0);
		// 6.11 COM
		PROGRAM(0x0100, 0x18);
		cpu.a = 0x8B, cpu.w = F8_ICB | F8_O | F8_C | F8_Z;
		check("COM cycles", step(), 4);
		check("COM 8B", cpu.a, 0x74);
		status("COM 8B", F8_ICB | F8_O | F8_C | F8_Z, 0, 0, 0, 1);
		// 6.12 DCI
		PROGRAM(0x0100, 0x2A, 0x23, 0x17);
		check("DCI cycles", step(), 24);
		check("DCI 2317", cpu.dc0, 0x2317);
		check("DCI the PSUs' DC0", cpu.dc0p, 0x2317);
		check("DCI PC0", cpu.pc0, 0x0103);
		check("DCI reads", bench.reads, 5);
		static const uint16_t dciReads[5] = { 0x0100, 0x0101, 0x0101, 0x0102, 0x0102 };
		for (int i = 0; i < 5; i++) {
			check("DCI reads each byte twice", bench.readLog[i], dciReads[i]);
		}
		// 6.13 DI and 6.15 EI
		PROGRAM(0x0100, 0x1B, 0x1A);
		cpu.w = F8_O | F8_S;
		check("EI cycles", step(), 8);
		check("EI sets ICB", cpu.w, F8_ICB | F8_O | F8_S);
		check("DI cycles", step(), 8);
		check("DI clears ICB", cpu.w, F8_O | F8_S);
		// 6.14 DS: byte 0'23' from 17 to 16, ISAR down to 0'22'
		PROGRAM(0x0100, 0x3E);
		cpu.isar = 023, cpu.r[023] = 0x17, cpu.a = 0x55;
		check("DS cycles", step(), 6);
		check("DS D", cpu.r[023], 0x16);
		check("DS D ISAR", cpu.isar, 022);
		check("DS keeps A", cpu.a, 0x55);
		status("DS 17", 0, 0, 0, 1, 1);
		// 6.16 IN: port 10's byte (the pins' C8, complemented: the machine's part)
		PROGRAM(0x0100, 0x26, 0x10);
		bench.in[0x10] = 0x37;
		cpu.w = F8_O | F8_C | F8_Z;
		check("IN cycles", step(), 16);
		check("IN 10", cpu.a, 0x37);
		check("IN port", bench.inPort, 0x10);
		status("IN 37", F8_O | F8_C | F8_Z, 0, 0, 0, 1);
		// 6.17 INC
		PROGRAM(0x0100, 0x1F);
		cpu.a = 0xFF;
		check("INC cycles", step(), 4);
		check("INC FF", cpu.a, 0x00);
		status("INC FF", 0, 0, 1, 1, 1);
		// 6.18 INS: CPU port 1's byte
		PROGRAM(0x0100, 0xA1);
		bench.in[1] = 0x86;
		cpu.w = F8_O | F8_C | F8_ICB;
		check("INS 1 cycles", step(), 8);
		check("INS 1", cpu.a, 0x86);
		status("INS 86", F8_O | F8_C | F8_ICB, 0, 0, 0, 0);
		// 6.19 JMP: A gets the upper byte
		PROGRAM(0x0100, 0x29, 0x03, 0xA4);
		cpu.a = 0xEE, cpu.w = 0x0F;
		check("JMP cycles", step(), 22);
		check("JMP 03A4", cpu.pc0, 0x03A4);
		check("JMP leaves the upper byte in A", cpu.a, 0x03);
		check("JMP keeps PC1", cpu.pc1, 0);
		check("JMP keeps W", cpu.w, 0x0F);
		// 6.20 LI, 6.21 LIS
		PROGRAM(0x0100, 0x20, 0xC7, 0x73);
		cpu.w = 0x0A;
		check("LI cycles", step(), 10);
		check("LI C7", cpu.a, 0xC7);
		check("LIS cycles", step(), 4);
		check("LIS 3", cpu.a, 0x03);
		check("LI and LIS keep W", cpu.w, 0x0A);
		// 6.22 LISL, 6.23 LISU
		PROGRAM(0x0100, 0x6E, 0x63);
		cpu.isar = 072;
		check("LISL cycles", step(), 4);
		check("LISL 6", cpu.isar, 076);
		cpu.isar = 072;
		check("LISU cycles", step(), 4);
		check("LISU 3", cpu.isar, 032);
		// 6.24 LM
		PROGRAM(0x0100, 0x16);
		POKE(0x37A2, 0x2B);
		cpu.dc0 = 0x37A2, cpu.w = 0x15;
		check("LM cycles", step(), 10);
		check("LM", cpu.a, 0x2B);
		check("LM DC0", cpu.dc0, 0x37A3);
		check("LM keeps W", cpu.w, 0x15);
		// 6.25 LNK: 84 and the carry
		PROGRAM(0x0100, 0x19, 0x19);
		cpu.a = 0x84, cpu.w = F8_C;
		check("LNK cycles", step(), 4);
		check("LNK 84 C", cpu.a, 0x85);
		status("LNK 84 C", F8_C, 0, 0, 0, 0);
		step();
		check("LNK 85 no C", cpu.a, 0x85);
		status("LNK 85 no C", 0, 0, 0, 0, 0);
		// 6.26 LR A,IS: ISAR's six bits, the scratchpad and ISAR kept
		PROGRAM(0x0100, 0x0A);
		cpu.isar = 076, cpu.r[076] = 0x99;
		check("LR A,IS cycles", step(), 4);
		check("LR A,IS", cpu.a, 076);
		check("LR A,IS keeps the byte", cpu.r[076], 0x99);
		check("LR A,IS keeps ISAR", cpu.isar, 076);
		// 6.27 NI
		PROGRAM(0x0100, 0x21, 0x36);
		cpu.a = 0x2A, cpu.w = F8_O | F8_C;
		step();
		check("NI 36", cpu.a, 0x22);
		status("NI 2A&36", F8_O | F8_C, 0, 0, 0, 1);
		// 6.28 NM
		PROGRAM(0x0100, 0x8A);
		POKE(0x49AC, 0x67);
		cpu.a = 0xA9, cpu.dc0 = 0x49AC;
		step();
		check("NM", cpu.a, 0x21);
		check("NM DC0", cpu.dc0, 0x49AD);
		status("NM A9&67", 0, 0, 0, 0, 1);
		// 6.29 NOP
		PROGRAM(0x2700, 0x2B);
		cpu.a = 0x12, cpu.w = 0x1A, cpu.isar = 012, cpu.dc0 = 0x3456, cpu.pc1 = 0x789A;
		struct F8 before;
		memcpy(&before, &cpu, sizeof(cpu));
		check("NOP cycles", step(), 4);
		check("NOP", cpu.pc0, 0x2701);
		cpu.pc0 = before.pc0;
		check("NOP changes nothing else", memcmp(&cpu, &before, sizeof(cpu)), 0);
		check("NOP touches no memory", bench.reads + bench.writes, 1);
		// 6.30 NS
		PROGRAM(0x0100, 0xF2);
		cpu.a = 0x2F, cpu.r[2] = 0xF2;
		step();
		check("NS 2", cpu.a, 0x22);
		status("NS 2F&F2", 0, 0, 0, 0, 1);
		// 6.31 OI
		PROGRAM(0x0100, 0x22, 0xA3);
		cpu.a = 0x0A, cpu.w = F8_O | F8_C;
		step();
		check("OI A3", cpu.a, 0xAB);
		status("OI 0A|A3", F8_O | F8_C, 0, 0, 0, 0);
		// 6.32 OM
		PROGRAM(0x0100, 0x8B);
		POKE(0xFC19, 0x16);
		cpu.a = 0xB1, cpu.dc0 = 0xFC19;
		step();
		check("OM", cpu.a, 0xB7);
		check("OM DC0", cpu.dc0, 0xFC1A);
		status("OM B1|16", 0, 0, 0, 0, 0);
		// 6.33 OUT and 6.34 OUTS: the accumulator's byte (the pins' complement is the machine's)
		PROGRAM(0x0100, 0x27, 0xF6, 0xBF);
		cpu.a = 0x2A, cpu.w = 0x0F;
		check("OUT cycles", step(), 16);
		check("OUT F6", bench.out[0xF6], 0x2A);
		check("OUT port", bench.outPort, 0xF6);
		check("OUT keeps W", cpu.w, 0x0F);
		cpu.a = 0x32;
		check("OUTS 15 cycles", step(), 16);
		check("OUTS 15", bench.out[0x0F], 0x32);
		check("OUTS keeps W", cpu.w, 0x0F);
		// 6.35 PI: PC1 gets the address after it, A the upper byte
		PROGRAM(0xABCA, 0x28, 0x32, 0xA1);
		cpu.pc1 = 0x1234, cpu.w = 0x05;
		check("PI cycles", step(), 26);
		check("PI 32A1", cpu.pc0, 0x32A1);
		check("PI PC1", cpu.pc1, 0xABCD);
		check("PI leaves the upper byte in A", cpu.a, 0x32);
		check("PI keeps W", cpu.w, 0x05);
		check("PI reads", bench.reads, 3);
		// 6.36 PK: PC1 gets PC0 (the address after PK), PC0 gets K
		PROGRAM(0x1233, 0x0C);
		cpu.r[12] = 0xAB, cpu.r[13] = 0xCD;
		check("PK cycles", step(), 16);
		check("PK PC1", cpu.pc1, 0x1234);
		check("PK PC0", cpu.pc0, 0xABCD);
		check("PK reads only its opcode", bench.reads, 1);
		// 6.37 POP
		PROGRAM(0x1233, 0x1C);
		cpu.pc1 = 0xABCD;
		check("POP cycles", step(), 8);
		check("POP PC0", cpu.pc0, 0xABCD);
		check("POP keeps PC1", cpu.pc1, 0xABCD);
		// 6.38 SL and 6.39 SR, one and four
		static const struct { uint8_t op, want; const char* name; } shifts[] = {
			{ 0x13, 0x02, "SL 1 81" }, { 0x15, 0x10, "SL 4 81" }, { 0x12, 0x40, "SR 1 81" }, { 0x14, 0x08, "SR 4 81" },
		};
		for (unsigned i = 0; i < sizeof(shifts) / sizeof(shifts[0]); i++) {
			PROGRAM(0x0100, shifts[i].op);
			cpu.a = 0x81, cpu.w = F8_O | F8_C | F8_Z;
			check(at(shifts[i].name, "cycles"), step(), 4);
			check(shifts[i].name, cpu.a, shifts[i].want);
			status(shifts[i].name, F8_O | F8_C | F8_Z, 0, 0, 0, 1);
		}
		// 6.40 ST
		PROGRAM(0x0100, 0x17);
		cpu.a = 0x69, cpu.dc0 = 0xABBE, cpu.w = 0x0F;
		check("ST cycles", step(), 10);
		check("ST", bench.mem[0xABBE], 0x69);
		check("ST DC0", cpu.dc0, 0xABBF);
		check("ST writes once", bench.writes, 1);
		check("ST keeps W", cpu.w, 0x0F);
		// 6.41 XDC
		PROGRAM(0x0100, 0x2C, 0x2C);
		cpu.dc0 = 0xABCD, cpu.dc1 = 0x1234, cpu.dc0p = 0xABCD;
		check("XDC cycles", step(), 8);
		check("XDC DC0", cpu.dc0, 0x1234);
		check("XDC DC1", cpu.dc1, 0xABCD);
		check("XDC keeps the PSUs' DC0", cpu.dc0p, 0xABCD);
		step();
		check("XDC again DC0", cpu.dc0, 0xABCD);
		// 6.42 XI, 6.43 XM, 6.44 XS
		PROGRAM(0x0100, 0x23, 0x42, 0x8C, 0xEA);
		POKE(0x1DE4, 0x1D);
		cpu.a = 0xAB, cpu.dc0 = 0x1DE4, cpu.r[10] = 0x7C, cpu.w = F8_O | F8_C;
		step();
		check("XI 42", cpu.a, 0xE9);
		status("XI AB^42", F8_O | F8_C, 0, 0, 0, 0);
		cpu.a = 0xA8;
		step();
		check("XM", cpu.a, 0xB5);
		check("XM DC0", cpu.dc0, 0x1DE5);
		cpu.a = 0x61;
		step();
		check("XS 10", cpu.a, 0x1D);
		status("XS 61^7C", 0, 0, 0, 0, 1);
	}
	// Every pair of operands through the binary adds, the compares and the logic, against Table 2-1
	// worked out another way; ICB kept
	{
		static const struct { uint8_t op, operand; const char* name; } adds[] = {
			{ 0xC1, 0, "AS 1" }, { 0x24, 1, "AI" }, { 0x88, 2, "AM" }, { 0x25, 1, "CI" }, { 0x8D, 2, "CM" },
			{ 0xF1, 0, "NS 1" }, { 0x21, 1, "NI" }, { 0x8A, 2, "NM" }, { 0x22, 1, "OI" }, { 0x8B, 2, "OM" },
			{ 0xE1, 0, "XS 1" }, { 0x23, 1, "XI" }, { 0x8C, 2, "XM" },
		};
		for (unsigned k = 0; k < sizeof(adds) / sizeof(adds[0]); k++) {
			uint8_t const op = adds[k].op;
			PROGRAM(0x0100, op, 0x00);
			sweepStart();
			for (unsigned a = 0; a < 256; a++) {
				for (unsigned b = 0; b < 256; b++) {
					uint8_t const icb = (a ^ b) & 1 ? F8_ICB : 0;
					cpu.pc0 = 0x0100, cpu.dc0 = 0x0300, cpu.a = (uint8_t) a, cpu.r[1] = (uint8_t) b;
					cpu.w = (uint8_t) (icb | ((a + b) & 0x0F));
					bench.mem[0x0101] = bench.mem[0x0300] = (uint8_t) b;
					step();
					unsigned w;
					uint8_t want;
					if (op == 0xC1 || op == 0x24 || op == 0x88) {
						want = binary(a, b, 0, &w);
					} else if (op == 0x25 || op == 0x8D) {
						(void) binary(b, ~a & 0xFF, 1, &w);
						want = (uint8_t) a;
					} else {
						want = (uint8_t) (op == 0xF1 || op == 0x21 || op == 0x8A ? a & b
							: op == 0xE1 || op == 0x23 || op == 0x8C ? a ^ b : a | b);
						w = logical(want);
					}
					sweepCheck(at(adds[k].name, "A"), a, b, cpu.a, want);
					sweepCheck(at(adds[k].name, "W"), a, b, cpu.w, (long) (w | icb));
				}
			}
			sweepEnd(at(adds[k].name, "every pair"));
		}
		// One operand: INC, LNK with and without carry, DS, COM and the shifts
		sweepStart();
		for (unsigned a = 0; a < 256; a++) {
			unsigned w;
			uint8_t want;
			PROGRAM(0x0100, 0x1F);
			cpu.a = (uint8_t) a, cpu.w = F8_ICB;
			step();
			want = binary(a, 1, 0, &w);
			sweepCheck("INC A", a, 0, cpu.a, want);
			sweepCheck("INC W", a, 0, cpu.w, (long) (w | F8_ICB));
			for (unsigned carry = 0; carry < 2; carry++) {
				PROGRAM(0x0100, 0x19);
				cpu.a = (uint8_t) a, cpu.w = (uint8_t) (carry ? F8_C | F8_O : F8_Z | F8_O);
				step();
				want = binary(a, carry, 0, &w);
				sweepCheck("LNK A", a, carry, cpu.a, want);
				sweepCheck("LNK W", a, carry, cpu.w, (long) w);
			}
			PROGRAM(0x0100, 0x35);
			cpu.r[5] = (uint8_t) a, cpu.a = 0x5A, cpu.w = F8_ICB;
			step();
			want = binary(a, 0xFF, 0, &w);
			sweepCheck("DS 5 byte", a, 0, cpu.r[5], want);
			sweepCheck("DS 5 W", a, 0, cpu.w, (long) (w | F8_ICB));
			sweepCheck("DS 5 keeps A", a, 0, cpu.a, 0x5A);
			static const uint8_t ones[5] = { 0x18, 0x12, 0x13, 0x14, 0x15 };
			for (unsigned i = 0; i < 5; i++) {
				PROGRAM(0x0100, ones[i]);
				cpu.a = (uint8_t) a, cpu.w = F8_ICB | F8_O | F8_C;
				step();
				want = (uint8_t) (i == 0 ? ~a : i == 1 ? a >> 1 : i == 2 ? a << 1 : i == 3 ? a >> 4 : a << 4);
				sweepCheck("COM, SR, SL A", a, ones[i], cpu.a, want);
				sweepCheck("COM, SR, SL W", a, ones[i], cpu.w, (long) (logical(want) | F8_ICB));
			}
		}
		sweepEnd("INC, LNK, DS, COM, SR and SL, every value");
	}
	// Decimal addition, the Guide's way (AI 66, then AMD or ASD), for every pair of two-digit numbers: the
	// sum's last two digits and the carry; subtraction (COM, AMD, AI 66, ASD of a 1) the difference's
	{
		sweepStart();
		for (unsigned x = 0; x < 100; x++) {
			for (unsigned y = 0; y < 100; y++) {
				PROGRAM(0x0100, 0x24, 0x66, 0xD3, 0x24, 0x66, 0x89, 0x18, 0x89, 0x24, 0x66, 0xD0);
				cpu.a = (uint8_t) bcd(x), cpu.r[3] = (uint8_t) bcd(y);
				step();
				step();
				sweepCheck("ASD", x, y, cpu.a, (long) bcd((x + y) % 100));
				sweepCheck("ASD C", x, y, flag(F8_C), x + y >= 100);
				cpu.a = (uint8_t) bcd(x), cpu.dc0 = 0x0300;
				bench.mem[0x0300] = (uint8_t) bcd(y);
				step();
				step();
				sweepCheck("AMD", x, y, cpu.a, (long) bcd((x + y) % 100));
				sweepCheck("AMD C", x, y, flag(F8_C), x + y >= 100);
				cpu.a = (uint8_t) bcd(y), cpu.dc0 = 0x0300, cpu.r[0] = 1;
				bench.mem[0x0300] = (uint8_t) bcd(x);
				step();
				step();
				step();
				step();
				sweepCheck("decimal subtract", x, y, cpu.a, (long) bcd((x + 100 - y) % 100));
			}
		}
		sweepEnd("decimal add and subtract, every pair");
		// The status is the binary sum's (see the notes): 50 + 50 is 00, carried, from a sum of 06 (Z clear);
		// 20 + 30 is 50 from a sum of B6 (S clear)
		PROGRAM(0x0100, 0x24, 0x66, 0xD1);
		cpu.a = 0x50, cpu.r[1] = 0x50;
		step();
		step();
		check("ASD 50+50", cpu.a, 0x00);
		status("ASD 50+50 (B6+50)", 0, 0, 0, 1, 1);
		PROGRAM(0x0100, 0x24, 0x66, 0xD1);
		cpu.a = 0x20, cpu.r[1] = 0x30;
		step();
		step();
		check("ASD 20+30", cpu.a, 0x50);
		status("ASD 20+30 (86+30)", 0, 0, 0, 0, 0);
	}
	// The scratchpad: bytes 0-11 directly, every byte through ISAR, whose low digit I takes up and D down,
	// round within the group of eight, for every form that takes a register
	{
		PROGRAM(0x0100, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B);
		for (int i = 0; i < 12; i++) {
			cpu.a = (uint8_t) (0xA0 + i);
			step();
		}
		bool direct = true;
		for (int i = 0; i < 64; i++) {
			direct = direct && cpu.r[i] == (i < 12 ? 0xA0 + i : 0);
		}
		check("LR r,A reaches bytes 0-11 only", direct, 1);
		PROGRAM(0x0100, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B);
		for (int i = 0; i < 64; i++) {
			cpu.r[i] = (uint8_t) (0x40 + i);
		}
		for (int i = 0; i < 12; i++) {
			step();
			check("LR A,r", cpu.a, 0x40 + i);
		}
		// 12-15 through KU, KL, QU, QL (00-07)
		PROGRAM(0x0100, 0x04, 0x05, 0x06, 0x07, 0x00, 0x01, 0x02, 0x03);
		for (int i = 0; i < 4; i++) {
			cpu.a = (uint8_t) (0xC0 + i);
			step();
			check("LR KU-QL,A", cpu.r[12 + i], 0xC0 + i);
		}
		for (int i = 0; i < 4; i++) {
			cpu.r[12 + i] = (uint8_t) (0x30 + i);
			step();
			check("LR A,KU-QL", cpu.a, 0x30 + i);
		}
		sweepStart();
		for (unsigned isar = 0; isar < 64; isar++) {
			unsigned const up = (isar & 070) | ((isar + 1) & 7), down = (isar & 070) | ((isar - 1) & 7);
			static const struct { uint8_t op; int d; } forms[] = { { 0x4C, 0 }, { 0x4D, 1 }, { 0x4E, -1 } };
			for (unsigned k = 0; k < 3; k++) {
				PROGRAM(0x0100, forms[k].op);
				for (int i = 0; i < 64; i++) {
					cpu.r[i] = (uint8_t) (i ^ 0xA5);
				}
				cpu.isar = (uint8_t) isar;
				step();
				sweepCheck("LR A,S/I/D", isar, forms[k].op, cpu.a, (long) (isar ^ 0xA5));
				sweepCheck("LR A,S/I/D ISAR", isar, forms[k].op, cpu.isar,
					(long) (forms[k].d == 0 ? isar : forms[k].d > 0 ? up : down));
			}
			// Each register form through I and D: the byte ISAR names, then ISAR moved
			static const uint8_t ops[] = { 0x3D, 0x3E, 0x5D, 0x5E, 0xCD, 0xCE, 0xDD, 0xDE, 0xED, 0xEE, 0xFD, 0xFE };
			for (unsigned k = 0; k < sizeof(ops) / sizeof(ops[0]); k++) {
				PROGRAM(0x0100, ops[k]);
				cpu.isar = (uint8_t) isar, cpu.a = 0x11, cpu.r[isar] = 0x22;
				step();
				unsigned const n = ops[k] >> 4;
				long const want = n == 0x3 ? 0x21 : n == 0x5 ? 0x11 : 0x22;
				sweepCheck("register forms: the byte", isar, ops[k], cpu.r[isar], want);
				// AS and XS give 33, NS 00, and ASD without the 66 added first DD (each digit's 6 taken back)
				long const wantA = n == 0x3 || n == 0x5 ? 0x11 : n == 0xD ? 0xDD : n == 0xF ? 0x00 : 0x33;
				sweepCheck("register forms: A", isar, ops[k], cpu.a, wantA);
				sweepCheck("register forms: ISAR", isar, ops[k], cpu.isar, (long) ((ops[k] & 1) ? up : down));
			}
		}
		sweepEnd("ISAR's S, I and D for every ISAR");
		// ISAR's own instructions: LR IS,A takes six bits, LR A,IS gives them with two zeros; LISU and LISL
		// set one digit each
		PROGRAM(0x0100, 0x0B, 0x0A);
		cpu.a = 0xFF;
		step();
		check("LR IS,A FF", cpu.isar, 0x3F);
		cpu.a = 0;
		step();
		check("LR A,IS 0'77'", cpu.a, 0x3F);
		for (unsigned e = 0; e < 8; e++) {
			PROGRAM(0x0100, (uint8_t) (0x60 + e), (uint8_t) (0x68 + (7 - e)));
			cpu.isar = 055;
			step();
			check("LISU e", cpu.isar, (long) (e << 3 | 5));
			step();
			check("LISL e", cpu.isar, (long) (e << 3 | (7 - e)));
		}
		for (unsigned i = 0; i < 16; i++) {
			PROGRAM(0x0100, (uint8_t) (0x70 + i));
			cpu.a = 0xFF, cpu.w = 0x1A;
			step();
			check("LIS i", cpu.a, (long) i);
			check("LIS keeps W", cpu.w, 0x1A);
		}
		// BR7: taken unless ISAR's low digit is 7
		for (unsigned isar = 0; isar < 64; isar++) {
			PROGRAM(0x0100, 0x8F, 0x10);
			cpu.isar = (uint8_t) isar;
			bool const taken = (isar & 7) != 7;
			check("BR7 cycles", step(), taken ? 10 : 8);
			check("BR7", cpu.pc0, taken ? 0x0111 : 0x0102);
		}
	}
	// W and J, H, K and Q with DC0, PC0 and PC1
	{
		PROGRAM(0x0100, 0x1D, 0x1E, 0x1E);
		cpu.r[9] = 0xFF;
		step();
		check("LR W,J: five bits, ICB too", cpu.w, 0x1F);
		cpu.w = 0x15;
		step();
		check("LR J,W", cpu.r[9], 0x15);
		cpu.w = 0x1F, cpu.r[9] = 0xE0;
		step();
		check("LR J,W: upper bits 0", cpu.r[9], 0x1F);
		PROGRAM(0x0100, 0x08, 0x09);
		cpu.pc1 = 0x5AA5;
		step();
		check("LR K,P KU", cpu.r[12], 0x5A);
		check("LR K,P KL", cpu.r[13], 0xA5);
		cpu.r[12] = 0x12, cpu.r[13] = 0x34;
		step();
		check("LR P,K", cpu.pc1, 0x1234);
		check("LR K,P and P,K read only their opcodes", bench.reads, 2);
		PROGRAM(0x0100, 0x0D);
		cpu.r[14] = 0xBE, cpu.r[15] = 0xEF, cpu.pc1 = 0x1111;
		step();
		check("LR P0,Q", cpu.pc0, 0xBEEF);
		check("LR P0,Q keeps PC1", cpu.pc1, 0x1111);
		PROGRAM(0x0100, 0x0E, 0x11, 0x0F, 0x10);
		cpu.dc0 = 0xC0DE;
		step();
		check("LR Q,DC QU", cpu.r[14], 0xC0);
		check("LR Q,DC QL", cpu.r[15], 0xDE);
		step();
		check("LR H,DC HU", cpu.r[10], 0xC0);
		check("LR H,DC HL", cpu.r[11], 0xDE);
		cpu.r[14] = 0x24, cpu.r[15] = 0x68;
		step();
		check("LR DC,Q", cpu.dc0, 0x2468);
		cpu.r[10] = 0x13, cpu.r[11] = 0x57;
		step();
		check("LR DC,H", cpu.dc0, 0x1357);
		check("the LR forms leave DC1", cpu.dc1, 0);
		// A subroutine and back: PI, then LR K,P to keep the return, PK into a second level and POP back
		PROGRAM(0x0100, 0x28, 0x02, 0x00);
		POKE(0x0200, 0x08, 0x0C);
		POKE(0x0300, 0x1C);
		POKE(0x0202, 0x1C);
		cpu.r[12] = 0x03, cpu.r[13] = 0x00;
		step();
		check("PI to 0200", cpu.pc0, 0x0200);
		step();
		check("LR K,P keeps the return", cpu.r[12] << 8 | cpu.r[13], 0x0103);
		cpu.r[12] = 0x03, cpu.r[13] = 0x00;
		step();
		check("PK to 0300", cpu.pc0, 0x0300);
		check("PK's PC1", cpu.pc1, 0x0202);
		step();
		check("POP back after PK", cpu.pc0, 0x0202);
		// Counters wrap at 16 bits
		PROGRAM(0xFFFF, 0x2B);
		step();
		check("PC0 past FFFF", cpu.pc0, 0x0000);
		PROGRAM(0x0100, 0x16, 0x17);
		cpu.dc0 = 0xFFFF;
		bench.mem[0xFFFF] = 0x77;
		step();
		check("LM at FFFF", cpu.a, 0x77);
		check("DC0 past FFFF", cpu.dc0, 0x0000);
		step();
		check("ST at 0000", bench.mem[0x0000], 0x77);
		PROGRAM(0xFFFD, 0x28, 0x12, 0x34);
		step();
		check("PI at FFFD's PC1", cpu.pc1, 0x0000);
		PROGRAM(0xFFFE, 0x90, 0x02);
		step();
		check("BR over FFFF", cpu.pc0, 0x0001);
		PROGRAM(0x0000, 0x90, 0xFE);
		step();
		check("BR back under 0", cpu.pc0, 0xFFFF);
		PROGRAM(0x0100, 0x90, 0xFF);
		step();
		check("BR -1 to itself", cpu.pc0, 0x0100);
	}
	// The branches: BT on any of t's bits set (S, C, Z), BF on all of t's clear (S, C, Z, O), for every
	// W; and the names Table 6-3 gives some of them
	{
		sweepStart();
		for (unsigned w = 0; w < 32; w++) {
			for (unsigned t = 0; t < 16; t++) {
				for (unsigned f = 0; f < 2; f++) {
					if (!f && t > 7) {
						continue;
					}
					uint8_t const op = (uint8_t) ((f ? 0x90 : 0x80) | t);
					PROGRAM(0x0100, op, 0x20);
					cpu.w = (uint8_t) w;
					int const clocks = step();
					bool const taken = f ? (w & t) == 0 : (w & t) != 0;
					sweepCheck("BT/BF PC0", op, w, cpu.pc0, taken ? 0x0121 : 0x0102);
					sweepCheck("BT/BF cycles", op, w, clocks, taken ? 14 : 12);
					sweepCheck("BT/BF keep W", op, w, cpu.w, (long) w);
				}
			}
		}
		sweepEnd("BT and BF for every W");
		static const struct { uint8_t op, w; bool taken; const char* name; } named[] = {
			{ 0x81, F8_S, true, "BP positive" }, { 0x81, F8_O | F8_C | F8_Z, false, "BP negative" },
			{ 0x82, F8_C, true, "BC carry" }, { 0x82, F8_S | F8_Z, false, "BC no carry" },
			{ 0x84, F8_Z, true, "BZ zero" }, { 0x84, F8_C | F8_S | F8_O, false, "BZ not zero" },
			{ 0x91, F8_C | F8_Z | F8_O, true, "BM negative" }, { 0x91, F8_S, false, "BM positive" },
			{ 0x92, F8_S | F8_Z | F8_O, true, "BNC no carry" }, { 0x92, F8_C, false, "BNC carry" },
			{ 0x94, F8_S | F8_C | F8_O, true, "BNZ not zero" }, { 0x94, F8_Z, false, "BNZ zero" },
			{ 0x98, F8_S | F8_C | F8_Z, true, "BNO no overflow" }, { 0x98, F8_O, false, "BNO overflow" },
			{ 0x90, 0x1F, true, "BR always" }, { 0x80, 0x1F, false, "BT 0 never" },
			{ 0x83, F8_C, true, "BT 3: positive or carry" }, { 0x96, F8_S | F8_O, true, "BF 6: no carry, not zero" },
			{ 0x96, F8_Z, false, "BF 6 with zero" },
		};
		for (unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
			PROGRAM(0x0100, named[i].op, 0x7F);
			cpu.w = named[i].w;
			step();
			check(named[i].name, cpu.pc0, named[i].taken ? 0x0180 : 0x0102);
		}
	}
	// I/O: INS and OUTS 0-15, ports 0 and 1 in two short cycles, the rest in two long ones; IN and OUT to
	// any port. Inputs set Z and S and clear O and C; outputs leave W.
	{
		for (unsigned p = 0; p < 16; p++) {
			char name[48];
			PROGRAM(0x0100, (uint8_t) (0xA0 + p), (uint8_t) (0xB0 + p));
			bench.in[p] = (uint8_t) (p * 0x11);
			cpu.w = F8_O | F8_C | F8_ICB;
			snprintf(name, sizeof(name), "INS %u", p);
			check(at(name, "cycles"), step(), p < 2 ? 8 : 16);
			check(at(name, "port"), bench.inPort, (long) p);
			check(name, cpu.a, (long) (p * 0x11));
			status(name, F8_O | F8_C | F8_ICB, 0, p == 0, 0, p < 8);
			cpu.a = (uint8_t) (0xF0 - p);
			snprintf(name, sizeof(name), "OUTS %u", p);
			check(at(name, "cycles"), step(), p < 2 ? 8 : 16);
			check(at(name, "port"), bench.outPort, (long) p);
			check(name, bench.out[p], (long) (0xF0 - p));
			check(at(name, "one output"), bench.outs, 1);
			check(at(name, "keeps W"), cpu.w, logical(p * 0x11) | F8_ICB);
		}
		static const uint8_t ports[] = { 0x00, 0x01, 0x02, 0x0E, 0x10, 0xFF };
		for (unsigned i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
			char name[48];
			PROGRAM(0x0100, 0x26, ports[i], 0x27, ports[i]);
			bench.in[ports[i]] = 0x80;
			snprintf(name, sizeof(name), "IN %02X", ports[i]);
			check(at(name, "cycles"), step(), 16);
			check(at(name, "port"), bench.inPort, ports[i]);
			check(name, cpu.a, 0x80);
			status(name, 0, 0, 0, 0, 0);
			cpu.a = 0x3C;
			snprintf(name, sizeof(name), "OUT %02X", ports[i]);
			check(at(name, "cycles"), step(), 16);
			check(at(name, "port"), bench.outPort, ports[i]);
			check(name, bench.out[ports[i]], 0x3C);
		}
		PROGRAM(0x0100, 0xA4);
		bench.in[4] = 0x00;
		cpu.w = F8_O | F8_C | F8_S;
		step();
		status("INS 4 of 00", F8_O | F8_C | F8_S, 0, 1, 0, 1);
	}
	// Interrupts: with ICB set, at the end of an instruction that isn't privileged, ROMC 10 in place of
	// its fetch, then 1C, 0F and 13 and the fetch at the vector: 24 periods more (22 after DS); PC1 gets
	// the address of the instruction not fetched, PC0 the vector; ICB cleared
	{
		PROGRAM(0x0100, 0x2B, 0x2B, 0x2B);
		POKE(0x0280, 0x70);
		bench.intreq = 1, bench.vector = 0x0280;
		cpu.w = F8_C;
		check("ICB clear: NOP", step(), 4);
		check("ICB clear: no acknowledgment", bench.acks, 0);
		check("ICB clear: INT REQ not looked at", bench.looks, 0);
		cpu.w = F8_ICB | F8_C;
		int const reads = bench.reads;
		check("interrupt after NOP: cycles", step(), 4 + 24);
		check("interrupt: PC0 the vector", cpu.pc0, 0x0280);
		check("interrupt: PC1 the next instruction's address", cpu.pc1, 0x0102);
		check("interrupt: ICB cleared", cpu.w, F8_C);
		check("interrupt: one acknowledgment", bench.acks, 1);
		check("interrupt: no memory read but the NOP's", bench.reads - reads, 1);
		check("interrupt: the handler's first instruction", step(), 4);
		check("interrupt: the handler runs", cpu.pc0, 0x0281);
		check("interrupt: one acknowledgment still", bench.acks, 1);
		// After DS, whose last cycle was long already
		PROGRAM(0x0100, 0x30);
		bench.intreq = 1, bench.vector = 0x1234;
		cpu.w = F8_ICB;
		check("interrupt after DS: cycles", step(), 6 + 22);
		check("interrupt after DS: PC0", cpu.pc0, 0x1234);
		check("interrupt after DS: PC1", cpu.pc1, 0x0101);
		// After a long instruction, a 16-bit vector
		PROGRAM(0x0100, 0x2A, 0x55, 0x66);
		bench.intreq = 1, bench.vector = 0xFEDC;
		cpu.w = F8_ICB;
		check("interrupt after DCI: cycles", step(), 24 + 24);
		check("interrupt after DCI: PC0", cpu.pc0, 0xFEDC);
		check("interrupt after DCI: PC1", cpu.pc1, 0x0103);
		check("interrupt after DCI: DC0", cpu.dc0, 0x5566);
		// The privileged instructions hold it off until another has run
		static const struct { const char* name; uint8_t bytes[3]; } held[] = {
			{ "PK", { 0x0C } }, { "PI", { 0x28, 0x02, 0x00 } }, { "POP", { 0x1C } }, { "JMP", { 0x29, 0x02, 0x00 } },
			{ "EI", { 0x1B } }, { "LR W,J", { 0x1D } }, { "OUTS 2", { 0xB2 } }, { "OUTS 4", { 0xB4 } },
			{ "OUTS 15", { 0xBF } }, { "OUT 02", { 0x27, 0x02 } }, { "OUT FF", { 0x27, 0xFF } },
		};
		for (unsigned i = 0; i < sizeof(held) / sizeof(held[0]); i++) {
			load(0x0100, held[i].bytes, 3);
			POKE(0x0200, 0x2B);
			cpu.r[12] = 0x02, cpu.r[13] = 0x00, cpu.pc1 = 0x0200, cpu.r[9] = F8_ICB;
			bench.intreq = 1, bench.vector = 0x0400;
			cpu.w = F8_ICB;
			step();
			check(at(held[i].name, "holds an interrupt off"), bench.acks, 0);
			check(at(held[i].name, "and INT REQ isn't looked at"), bench.looks, 0);
			uint16_t const next = cpu.pc0;
			step();
			check(at(held[i].name, "then the next instruction lets it in"), bench.acks, 1);
			check(at(held[i].name, "then: PC1"), cpu.pc1, (uint16_t) (next + 1));
		}
		// Not privileged: OUTS and OUT to ports 0 and 1, LR P0,Q, XDC, DI clears ICB first
		static const struct { const char* name; uint8_t bytes[3]; int acks; } free_[] = {
			{ "OUTS 0", { 0xB0 }, 1 }, { "OUTS 1", { 0xB1 }, 1 }, { "OUT 00", { 0x27, 0x00 }, 1 },
			{ "OUT 01", { 0x27, 0x01 }, 1 }, { "LR P0,Q", { 0x0D }, 1 }, { "XDC", { 0x2C }, 1 },
			{ "INS 5", { 0xA5 }, 1 }, { "unlisted 2D", { 0x2D }, 1 }, { "DI", { 0x1A }, 0 },
		};
		for (unsigned i = 0; i < sizeof(free_) / sizeof(free_[0]); i++) {
			load(0x0100, free_[i].bytes, 3);
			bench.intreq = 1, bench.vector = 0x0400;
			cpu.w = F8_ICB;
			step();
			check(at(free_[i].name, "lets an interrupt in"), bench.acks, free_[i].acks);
		}
		// EI, then an instruction, then the interrupt; a request kept up after the acknowledgment waits for
		// EI and the instruction after it, and nests (PC1 overwritten)
		PROGRAM(0x0100, 0x1B, 0x2B, 0x2B);
		POKE(0x0400, 0x1B, 0x2B, 0x2B);
		bench.intreq = 1, bench.vector = 0x0400, bench.hold = true;
		step();
		check("EI: not yet", bench.acks, 0);
		check("EI, NOP: in", step(), 4 + 24);
		check("EI, NOP: at the vector", cpu.pc0, 0x0400);
		check("EI, NOP: PC1", cpu.pc1, 0x0102);
		step();
		check("held request after EI: not yet", bench.acks, 1);
		step();
		check("held request after EI, NOP: nested", bench.acks, 2);
		check("nested: PC1 overwritten", cpu.pc1, 0x0402);
		// A request dropped before an instruction ends is lost
		PROGRAM(0x0100, 0x2B, 0x2B);
		bench.intreq = 1;
		step();
		bench.intreq = 0;
		cpu.w = F8_ICB;
		step();
		check("a dropped request", bench.acks, 0);
		// INT REQ is looked at after the instruction's own output: one raised by OUTS 0 is taken at once,
		// one raised by OUT 0E (privileged) after the next instruction
		PROGRAM(0x0100, 0xB0, 0x2B);
		bench.raisePort = 0, bench.vector = 0x0400;
		cpu.w = F8_ICB;
		check("raised by OUTS 0: cycles", step(), 8 + 24);
		check("raised by OUTS 0: taken", bench.acks, 1);
		check("raised by OUTS 0: PC1", cpu.pc1, 0x0101);
		PROGRAM(0x0100, 0x27, 0x0E, 0x2B);
		bench.raisePort = 0x0E, bench.vector = 0x0400;
		cpu.w = F8_ICB;
		step();
		check("raised by OUT 0E: not yet", bench.acks, 0);
		step();
		check("raised by OUT 0E: after the next", bench.acks, 1);
		check("raised by OUT 0E: PC1", cpu.pc1, 0x0103);
	}
	// Reset: ICB cleared, PC1 gets PC0, PC0 cleared, in S 1C, L 08, S 00; the rest kept
	{
		PROGRAM(0x1234, 0x2B);
		cpu.a = 0x5A, cpu.w = 0x1F, cpu.isar = 055, cpu.r[63] = 0x77, cpu.r[9] = 0x66, cpu.dc0 = 0x4321;
		cpu.dc1 = 0x8765, cpu.pc1 = 0x1111;
		check("reset cycles", testReset(&cpu), 14);
		check("reset PC0", cpu.pc0, 0);
		check("reset pushes PC0 to PC1", cpu.pc1, 0x1234);
		check("reset clears ICB only", cpu.w, 0x0F);
		check("reset keeps A", cpu.a, 0x5A);
		check("reset keeps ISAR", cpu.isar, 055);
		check("reset keeps the scratchpad", cpu.r[63] + cpu.r[9], 0x77 + 0x66);
		check("reset keeps DC0", cpu.dc0, 0x4321);
		check("reset keeps DC1", cpu.dc1, 0x8765);
		// A request waiting: the instruction at 0 runs, ICB being clear
		bench.intreq = 1;
		bench.mem[0] = 0x2B;
		check("after reset: the instruction at 0", step(), 4);
		check("after reset: no interrupt", bench.acks, 0);
		check("after reset: PC0", cpu.pc0, 1);
	}
	// Save states: a crafted one's bits put right, a saved one unchanged
	{
		PROGRAM(0x4567, 0x4C);
		cpu.a = 0x12, cpu.w = 0x1F, cpu.isar = 0x3F, cpu.dc0 = 0xFFFF, cpu.dc1 = 0x8000, cpu.pc1 = 0xFFFF;
		for (int i = 0; i < 64; i++) {
			cpu.r[i] = (uint8_t) (0xFF - i);
		}
		struct F8 saved;
		memcpy(&saved, &cpu, sizeof(cpu));
		testLoaded(&cpu);
		check("a saved state is kept", memcmp(&cpu, &saved, sizeof(cpu)), 0);
		cpu.w = 0xFF, cpu.isar = 0xFF;
		testLoaded(&cpu);
		check("crafted W", cpu.w, 0x1F);
		check("crafted ISAR", cpu.isar, 0x3F);
		step();
		check("a crafted ISAR reads byte 63", cpu.a, 0xC0);
	}
	// Table 3's periods for every opcode, taken and not for the branches, from zeroed memory (so OUT is to
	// port 0); the bytes each takes; what each does to W; ST alone writing; and whether an interrupt is
	// taken after it, with its 24 periods (22 after DS's and 3F's long fetch)
	{
		int covered = 0;
		int seen[256] = { 0 };
		for (unsigned i = 0; i < sizeof(table3) / sizeof(table3[0]); i++) {
			for (unsigned k = 0; k < table3[i].count; k++) {
				uint8_t const op = (uint8_t) (table3[i].op + k);
				char name[48];
				snprintf(name, sizeof(name), "%s (%02X)", table3[i].name, op);
				covered++;
				seen[op]++;
				uint8_t const w = F8_O | F8_S | (op == 0x1A ? F8_ICB : 0);
				PROGRAM(0x0100, op, 0x00, 0x00);
				cpu.w = w;
				if (table3[i].status == 'B') {
					// Not taken: BT with W clear, BF with W set, BR7 with ISAR 7; BT 0 is never taken, BF 0
					// always
					cpu.w = op >= 0x90 ? 0x0F : 0, cpu.isar = 7;
					check(at(name, "cycles"), step(), op == 0x90 ? table3[i].taken : table3[i].clocks);
					PROGRAM(0x0100, op, 0x00, 0x00);
					cpu.w = op >= 0x90 ? 0 : 0x0F;
					check(at(name, "taken cycles"), step(), op == 0x80 ? table3[i].clocks : table3[i].taken);
					continue;
				}
				check(at(name, "cycles"), step(), table3[i].clocks);
				if (table3[i].bytes) {
					check(at(name, "length"), cpu.pc0, 0x0100 + table3[i].bytes);
				}
				check(at(name, "writes"), bench.writes, op == 0x17);
				if (table3[i].status == '-') {
					check(at(name, "keeps W"), cpu.w, w);
				} else if (table3[i].status == 'L') {
					check(at(name, "clears O and C"), cpu.w & (F8_O | F8_C | F8_ICB), 0);
				} else if (table3[i].status == 'A') {
					check(at(name, "keeps ICB clear"), cpu.w & F8_ICB, 0);
				}
				// Again with ICB set and an interrupt asked for
				PROGRAM(0x0100, op, 0x00, 0x00);
				cpu.w = F8_ICB, cpu.r[9] = F8_ICB;
				bench.intreq = 1, bench.vector = 0x0800;
				int const clocks = step();
				bool const in = !privileged(op, 0) && op != 0x1A;
				check(at(name, "interrupt after it"), bench.acks, in);
				check(at(name, "interrupt after it: cycles"), clocks,
					table3[i].clocks + (in ? (op >= 0x30 && op <= 0x3F ? 22 : 24) : 0));
			}
		}
		check("opcodes covered", covered, 256);
		for (unsigned op = 0; op < 256; op++) {
			if (seen[op] != 1) {
				char name[32];
				snprintf(name, sizeof(name), "opcode %02X in Table 3", op);
				check(name, seen[op], 1);
			}
		}
	}
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
