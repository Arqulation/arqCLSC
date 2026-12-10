/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Chess Module (Philips C7010): its NSC800 on Arqulators' Z80, which has the same instructions. It
// runs from its own 4.433619 MHz crystal (the PAL colour subcarrier: 5/8 of the Videopac's dot clock),
// lazily: up to the 8048's time whenever the 8048 reaches a latch or P1, and to each frame's end. Known
// only from MAME's chess.cpp (BSD-3-Clause, hap): the NSC800 reads its ROM at $0000-$1FFF and its RAM at
// $E000-$E7FF (and its mirrors to $FFFF); any IN reads the 8048's latch, any OUT writes its own; P11 low
// holds it reset; the 8048 reaches the latches with P10 and P14 low, reading at $A0-$BF and $E0-$FF and
// writing at $80-$FF.
#include "o2.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The machine whose module runs, for the bus below, and the clocks its instruction took
static struct O2* chess;
static int32_t chessClocks;

static inline uint8_t chessRead(uint16_t a) {
	if (a < 0x2000) {
		return chess->chessRom[a];
	}
	return a >= 0xE000 ? chess->m.chess.ram[a & 0x7FF] : 0xFF;
}

static inline void chessWrite(uint16_t a, uint8_t value) {
	if (a >= 0xE000) {
		chess->m.chess.ram[a & 0x7FF] = value;
	}
}

#define z80 (chess->m.chess.cpu)
#define Z80_STEP(n) (chessClocks += (int32_t) (n))
#define Z80_READ(address) chessRead((uint16_t) (address))
#define Z80_FETCH(address) chessRead((uint16_t) (address))
#define Z80_WRITE(address, data) chessWrite((uint16_t) (address), (uint8_t) (data))
#define Z80_IN(address) ((void) (address), chess->m.chess.toModule)
#define Z80_OUT(address, data) ((void) (address), chess->m.chess.fromModule = (uint8_t) (data))
#include "z80.inc"

bool o2NeedsChess(const uint8_t* cart, size_t size) {
	return size == 0x800 && crc32(0, cart, 0x800) == 0x77066338;
}

bool o2PlugChess(struct O2* o, const uint8_t* rom) {
	free(o->chessRom);
	o->chessRom = malloc(0x2000);
	if (!o->chessRom) {
		return false;
	}
	memcpy(o->chessRom, rom, 0x2000);
	return true;
}

void o2ChessRun(struct O2* o, int32_t dot) {
	struct O2Chess* const c = &o->m.chess;
	if (!o->chessRom || dot <= c->dot) {
		return;
	}
	// Its clock times 5 a dot, against the dot clock times 5 a clock of its own
	int64_t const threshold = o->pal ? 35468952 : 35795450;
	c->credit += (int64_t) (dot - c->dot) * 22168095;
	c->dot = dot;
	if (c->held) {
		c->credit = 0;
		return;
	}
	chess = o;
	while (c->credit >= threshold) {
		chessClocks = 0;
		z80Instruction();
		c->credit -= (int64_t) chessClocks * threshold;
	}
}

void o2ChessPort(struct O2* o, uint8_t p1) {
	if (!o->chessRom) {
		return;
	}
	o2ChessRun(o, o->m.dot);
	o->m.chess.held = !(p1 & 0x02);
	if (o->m.chess.held) {
		chess = o;
		z80Reset();
	}
}

void o2ChessPower(struct O2* o) {
	chess = o;
	z80Power(MOSFET_CMOS);
	// The module wires neither interrupt
	(void) z80Irq;
	(void) z80Nmi;
}

void o2ChessReset(struct O2* o) {
	chess = o;
	z80Reset();
	o->m.chess.held = false;
	o->m.chess.credit = 0;
}

void o2ChessLoaded(struct O2* o) {
	chess = o;
	z80Loaded();
	o->m.chess.held = o->m.chess.held != 0;
	int64_t const limit = (int64_t) 1 << 40;
	if (o->m.chess.credit < -limit || o->m.chess.credit > limit) {
		o->m.chess.credit = 0;
	}
}
