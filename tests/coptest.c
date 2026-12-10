/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The COP411L's instructions against National's data sheet: what each does, its skips, its cycles (a
// byte each, JID and LQID two), paging (an instruction in a page's last word acts in the next), the
// two-level stack and LQID's leaving SA in SB, LBI's skipping LBIs after it, XIS's and XDS's skips (from
// 15 to 0 and 0 to 15, not 7 to 8), the ports, SIO and reset. Prints what's wrong; exits 1 if anything is.
#include "av/cop411.h"

#include <stdio.h>
#include <string.h>

struct Bench {
	uint8_t rom[0x200];
	uint8_t l, g, si;
};

#define COP411_NAME(x) test##x
#define COP411_BUS struct Bench
#define COP411_ROM(m, a) (m)->rom[(a) & 0x1FF]
#define COP411_L(m) (m)->l
#define COP411_G(m) (m)->g
#define COP411_SI(m) (m)->si
#include "av/cop411.inc"

static int failures, checks;
static struct Bench bench;
static struct Cop411 cpu;

static void check(const char* what, long got, long want) {
	checks++;
	if (got != want) {
		printf("%s: %ld, not %ld\n", what, got, want);
		failures++;
	}
}

// A program at address at, a fresh chip there
static void load(uint16_t at, const uint8_t* bytes, size_t n) {
	memset(&bench, 0, sizeof(bench));
	bench.l = bench.g = 0xFF;
	memcpy(&bench.rom[at], bytes, n);
	memset(&cpu, 0, sizeof(cpu));
	cpu.pc = at;
}

static int step(void) {
	return testStep(&bench, &cpu);
}

#define RAM(br, bd) cpu.ram[(br) << 3 | ((bd) & 7)]

int main(void) {
	// Arithmetic
	{
		const uint8_t p[] = { 0x30, 0x44, 0x30, 0x44 };   // ASC, NOP, ASC, NOP
		load(0, p, sizeof(p));
		cpu.a = 9, cpu.c = 1, cpu.b = 0x12, RAM(1, 2) = 6;
		check("ASC cycles", step(), 1);
		check("ASC 9+1+6", cpu.a, 0);
		check("ASC carry", cpu.c, 1);
		check("ASC skips on carry", cpu.skip, 1);
		check("skipped NOP cycles", step(), 1);
		check("skip passes one byte", cpu.pc, 2);
		cpu.a = 3, cpu.c = 0;
		step();
		check("ASC 3+0+6", cpu.a, 9);
		check("ASC no carry", cpu.c, 0);
		check("ASC no skip", cpu.skip, 0);
	}
	{
		const uint8_t p[] = { 0x31, 0x5F, 0x44, 0x53, 0x40, 0x02, 0x32, 0x22, 0x00 };
		load(0, p, sizeof(p));
		cpu.a = 12, cpu.c = 0, RAM(0, 0) = 7;
		step();   // ADD
		check("ADD 12+7", cpu.a, 3);
		check("ADD leaves C", cpu.c, 0);
		check("ADD doesn't skip", cpu.skip, 0);
		step();   // AISC 15
		check("AISC 3+15", cpu.a, 2);
		check("AISC skips on carry", cpu.skip, 1);
		check("AISC leaves C", cpu.c, 0);
		step();   // NOP skipped
		step();   // AISC 3
		check("AISC 2+3", cpu.a, 5);
		check("AISC no carry", cpu.skip, 0);
		step();   // COMP
		check("COMP", cpu.a, 10);
		RAM(0, 0) = 6;
		step();   // XOR
		check("XOR", cpu.a, 12);
		cpu.c = 1;
		step();   // RC
		check("RC", cpu.c, 0);
		step();   // SC
		check("SC", cpu.c, 1);
		step();   // CLRA
		check("CLRA", cpu.a, 0);
	}
	// Transfers of control
	{
		const uint8_t p[] = { 0x61, 0x23 };   // JMP 123
		load(0x40, p, sizeof(p));
		check("JMP cycles", step(), 2);
		check("JMP", cpu.pc, 0x123);
		const uint8_t q[] = { 0xC5 };   // JP to word 5 of the page
		load(0x150, q, sizeof(q));
		step();
		check("JP within a page", cpu.pc, 0x145);
		load(0x17F, q, sizeof(q));
		step();
		check("JP in a page's last word jumps in the next", cpu.pc, 0x185);
		const uint8_t r[] = { 0x93 };   // in page 2: JP anywhere in pages 2-3
		load(0x0A0, r, sizeof(r));
		step();
		check("JP in page 2 by seven bits", cpu.pc, 0x093);
		const uint8_t s[] = { 0xE0 };
		load(0x0C4, s, sizeof(s));
		step();
		check("JP in page 3 to page 3", cpu.pc, 0x0E0);
		const uint8_t t[] = { 0xA0 };
		load(0x0C4, t, sizeof(t));
		step();
		check("JP in page 3 to page 2", cpu.pc, 0x0A0);
		load(0x07F, t, sizeof(t));
		step();
		check("in page 1's last word, 0xA0 is a JP in page 2", cpu.pc, 0x0A0);
	}
	{
		const uint8_t p[] = { 0x8A };   // JSRP to page 2, word 10
		load(0x1C0, p, sizeof(p));
		cpu.sa = 0x111;
		check("JSRP cycles", step(), 1);
		check("JSRP", cpu.pc, 0x08A);
		check("JSRP pushes", cpu.sa, 0x1C1);
		check("JSRP pushes SA to SB", cpu.sb, 0x111);
		bench.rom[0x08A] = 0x68;   // JSR 0F0
		bench.rom[0x08B] = 0xF0;
		step();
		check("JSR", cpu.pc, 0x0F0);
		check("JSR pushes the next instruction", cpu.sa, 0x08C);
		check("JSR pushes SA to SB", cpu.sb, 0x1C1);
		bench.rom[0x0F0] = 0x48;   // RET
		step();
		check("RET", cpu.pc, 0x08C);
		check("RET pops SB to SA", cpu.sa, 0x1C1);
		bench.rom[0x08C] = 0x49;   // RETSK
		step();
		check("RETSK", cpu.pc, 0x1C1);
		check("RETSK skips", cpu.skip, 1);
	}
	{
		const uint8_t p[] = { 0xFF };   // JID
		load(0x13F, p, sizeof(p));
		cpu.a = 2, cpu.b = 0x05, RAM(0, 5) = 9;
		bench.rom[0x129] = 0x77;
		check("JID cycles", step(), 2);
		check("JID in page 4's last word reads and jumps in page 4's half", cpu.pc, 0x177);
		load(0x0FF, p, sizeof(p));
		cpu.a = 2, cpu.b = 0x05, RAM(0, 5) = 9;
		bench.rom[0x129] = 0x34;
		step();
		check("JID in page 3's last word uses the next group of four pages", cpu.pc, 0x134);
	}
	{
		const uint8_t p[] = { 0xBF };   // LQID
		load(0x010, p, sizeof(p));
		cpu.a = 15, cpu.b = 0x10, RAM(1, 0) = 1, cpu.sa = 0x0AA, cpu.sb = 0x0BB;
		bench.rom[0x0F1] = 0x5C;
		check("LQID cycles", step(), 2);
		check("LQID", cpu.q, 0x5C);
		check("LQID goes on", cpu.pc, 0x011);
		check("LQID leaves SA", cpu.sa, 0x0AA);
		check("LQID leaves SA in SB", cpu.sb, 0x0AA);
	}
	// Memory reference
	{
		const uint8_t p[] = { 0x15, 0x26, 0x34, 0x07, 0x7A, 0x4D, 0x42, 0x23, 0xBF, 0x33, 0x3C };
		load(0, p, sizeof(p));
		cpu.b = 0x13, RAM(1, 3) = 4;
		step();   // LD 1
		check("LD", cpu.a, 4);
		check("LD XORs Br", cpu.b, 0x03);
		RAM(0, 3) = 11;
		step();   // X 2
		check("X gives A", cpu.a, 11);
		check("X takes A", RAM(0, 3), 4);
		check("X XORs Br", cpu.b, 0x23);
		cpu.b = 0x2F, RAM(2, 15) = 2, cpu.a = 5;
		step();   // XIS 3
		check("XIS", cpu.a, 2);
		check("XIS stores", RAM(2, 15), 5);
		check("XIS from 15 wraps Bd and XORs Br", cpu.b, 0x10);
		check("XIS skips from 15", cpu.skip, 1);
		cpu.skip = false;
		cpu.b = 0x08;
		step();   // XDS 0 at Bd 8
		check("XDS 8 to 7", cpu.b, 0x07);
		check("XDS doesn't skip from 8", cpu.skip, 0);
		cpu.b = 0x30;
		step();   // STII 10
		check("STII", RAM(3, 0), 10);
		check("STII moves Bd", cpu.b, 0x31);
		RAM(3, 1) = 0;
		step();   // SMB 0
		step();   // RMB 2 (nothing set)
		check("SMB 0, RMB 2", RAM(3, 1), 1);
		cpu.a = 6, RAM(3, 15) = 13;
		check("XAD cycles", step(), 2);
		check("XAD 3,15", cpu.a, 13);
		check("XAD stores", RAM(3, 7), 6);
		cpu.a = 0xA, cpu.b = 0x00, RAM(0, 0) = 0x5;
		step();   // CAMQ
		check("CAMQ", cpu.q, 0xA5);
	}
	{
		const uint8_t p[] = { 0x04 };   // XIS 0 at Bd 7: on to 8, no skip
		load(0, p, sizeof(p));
		cpu.b = 0x07;
		step();
		check("XIS 7 to 8", cpu.b, 0x08);
		check("XIS doesn't skip from 7", cpu.skip, 0);
		const uint8_t q[] = { 0x07 };
		load(0, q, sizeof(q));
		cpu.b = 0x00;
		step();
		check("XDS 0 to 15", cpu.b, 0x0F);
		check("XDS skips from 0", cpu.skip, 1);
	}
	// Register reference, and LBI's skipping
	{
		const uint8_t p[] = { 0x2F, 0x18, 0x3B, 0x44, 0x08, 0x50, 0x4E };
		load(0, p, sizeof(p));
		step();   // LBI 2,0
		check("LBI 2,0", cpu.b, 0x20);
		check("an LBI after LBI is skipped", step(), 1);
		check("the skipped LBI leaves B", cpu.b, 0x20);
		step();   // LBI 3,12 skipped too
		check("LBIs after an LBI are all skipped", cpu.b, 0x20);
		step();   // NOP runs
		check("skipping stops at what isn't an LBI", cpu.pc, 4);
		step();   // LBI 0,9 runs
		check("LBI 0,9", cpu.b, 0x09);
		cpu.a = 4;
		step();   // CAB
		check("CAB", cpu.b, 0x04);
		cpu.b = 0x3B;
		step();   // CBA
		check("CBA", cpu.a, 11);
	}
	// Tests
	{
		const uint8_t p[] = { 0x20, 0x21, 0x13, 0x01 };
		load(0, p, sizeof(p));
		cpu.c = 0;
		step();
		check("SKC with C 0", cpu.skip, 0);
		cpu.a = 8, RAM(0, 0) = 8;
		step();
		check("SKE", cpu.skip, 1);
		cpu.skip = false;
		RAM(0, 0) = 7;
		step();   // SKMBZ 3
		check("SKMBZ 3 of 7", cpu.skip, 1);
		cpu.skip = false;
		step();   // SKMBZ 0
		check("SKMBZ 0 of 7", cpu.skip, 0);
	}
	// Ports
	{
		const uint8_t p[] = { 0x33, 0x2E, 0x33, 0x66, 0x33, 0x2E, 0x33, 0x2A, 0x33, 0x13, 0x33, 0x21, 0x33, 0x3A,
			0x33, 0x3E };
		load(0, p, sizeof(p));
		bench.l = 0x9C, cpu.b = 0x02, cpu.q = 0x0F;
		check("INL cycles", step(), 2);
		check("INL L3-L0 to A", cpu.a, 0xC);
		check("INL L7-L4 to M", RAM(0, 2), 0x9);
		step();   // LEI 6
		check("LEI", cpu.en, 6);
		step();   // INL with the L drivers putting Q out
		check("INL with EN2 reads Q with the outside", cpu.a, 0xC);
		check("INL with EN2: Q's high bits low", RAM(0, 2), 0);
		cpu.g = 0xB, bench.g = 0x7;
		step();   // ING
		check("ING reads the latch with the outside", cpu.a, 0x3);
		step();   // SKGBZ 3
		check("SKGBZ 3", cpu.skip, 1);
		cpu.skip = false;
		step();   // SKGZ
		check("SKGZ", cpu.skip, 0);
		RAM(0, 2) = 5;
		step();   // OMG
		check("OMG", cpu.g, 5);
		cpu.b = 0x1D;
		step();   // OBD
		check("OBD", cpu.d, 0xD);
	}
	// SIO: a shift register while EN0 is clear, a counter of SI's falls while it's set
	{
		const uint8_t p[] = { 0x44, 0x44, 0x4F, 0x44, 0x44, 0x44, 0x44 };
		load(0, p, sizeof(p));
		cpu.sio = 0, bench.si = 1;
		step();
		step();
		check("SIO shifts SI in each cycle", cpu.sio, 3);
		cpu.a = 9, cpu.c = 1;
		step();   // XAS
		check("XAS gives A SIO (shifted at the cycle's end)", cpu.a, 3);
		check("XAS takes A, then shifts", cpu.sio, (9 << 1 | 1) & 15);
		check("XAS copies C to SKL", cpu.skl, 1);
		cpu.en = 1, cpu.sio = 5, cpu.si = 1;
		bench.si = 0;
		step();
		check("SIO counts a fall of SI", cpu.sio, 4);
		step();
		check("SIO doesn't count SI low", cpu.sio, 4);
		bench.si = 1;
		step();
		bench.si = 0;
		step();
		check("SIO counts the next fall", cpu.sio, 3);
	}
	// Reset
	{
		const uint8_t p[] = { 0x00 };
		load(0x55, p, sizeof(p));
		cpu.a = 3, cpu.b = 0x2A, cpu.c = 1, cpu.d = 3, cpu.en = 9, cpu.g = 7, cpu.q = 0x42, cpu.skip = true;
		RAM(1, 1) = 9;
		testReset(&cpu);
		check("reset PC", cpu.pc, 0);
		check("reset A B C D EN G", cpu.a | cpu.b | cpu.c | cpu.d | cpu.en | cpu.g, 0);
		check("reset keeps RAM", RAM(1, 1), 9);
		check("reset keeps Q", cpu.q, 0x42);
		check("reset clears a skip", cpu.skip, 0);
	}
	// Two-byte instructions skipped: a cycle a byte
	{
		const uint8_t p[] = { 0x22, 0x20, 0x61, 0x00, 0x44 };
		load(0, p, sizeof(p));
		step();
		step();   // SKC: skips the JMP
		check("a skipped JMP's cycles", step(), 2);
		check("a skipped JMP's two bytes", cpu.pc, 4);
		const uint8_t q[] = { 0x22, 0x20, 0xFF, 0x44 };
		load(0, q, sizeof(q));
		step();
		step();
		check("a skipped JID's cycle", step(), 1);
	}
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
