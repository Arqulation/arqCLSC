/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_RAMFILL_H
#define ARQCLSC_RAMFILL_H

#include <stddef.h>
#include <stdint.h>

// The Power-On Memory option's Random: what a console's RAM holds when the power comes on. A static or
// dynamic RAM cell comes up as its own small imbalances tip it, so the contents are undefined (no
// manufacturer's data sheet for these consoles' RAMs promises any), and a program that reads RAM before
// writing it sees whatever the chips came up with. No pattern is documented for any of these consoles,
// so the bytes are pseudo-random: a hash of a fixed seed, the memory (salt) and the byte's place, the
// same on every host and every run, so netplay peers, run-ahead and replays all agree. It stands for one
// console whose chips always come up the same way, as real ones largely do.
enum { RAMFILL_SEED = 0x41524D43u };

static inline uint32_t ramFillHash(uint32_t salt, uint32_t at) {
	uint32_t x = RAMFILL_SEED ^ (salt * 0x9E3779B9u) ^ (at * 0x85EBCA6Bu);
	x ^= x >> 16;
	x *= 0x7FEB352Du;
	x ^= x >> 15;
	x *= 0x846CA68Bu;
	x ^= x >> 16;
	return x;
}

// Bytes, each kept to the bits the RAM has (mask)
static inline void ramFillBytes(uint8_t* p, size_t n, uint8_t mask, uint32_t salt) {
	for (size_t i = 0; i < n; i++) p[i] = (uint8_t) (ramFillHash(salt, (uint32_t) i) & mask);
}

// Words, the same
static inline void ramFillWords(uint16_t* p, size_t n, uint16_t mask, uint32_t salt) {
	for (size_t i = 0; i < n; i++) p[i] = (uint16_t) (ramFillHash(salt, (uint32_t) i) & mask);
}

// The memories' salts, so no two come up as copies of each other
enum {
	RAMFILL_CPU = 1, RAMFILL_MAIN, RAMFILL_VIDEO, RAMFILL_CART, RAMFILL_EXPANSION, RAMFILL_SOUND, RAMFILL_COLOUR,
	RAMFILL_SCRATCH, RAMFILL_GRAPHICS, RAMFILL_EXTRA, RAMFILL_EXTRA2, RAMFILL_EXTRA3,
};

#endif
