/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Intellivision's add-ons through the CPU's bus, as a program reaches them: the JLP board's
// X-registers at $9F90-$9F9F (written and read back, clear from power on, kept by a reset, answering
// only while the board does, saved in a state) beside its RAM and multiplier; and the ECS's PSG's
// channels muted apart from the console's. No ROMs needed: the EXEC, GROM and ECS ROM are blank (the
// CPU halts at once) and the cartridge is the board alone. Prints what's wrong; exits 1 if anything is.
#include "intv/emulink.h"
#include "intv/intv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static void check(const char* what, unsigned got, unsigned want) {
	checks++;
	if (got != want) {
		failures++;
		printf("FAIL %s: $%04X, not $%04X\n", what, got, want);
	}
}

int main(void) {
	static uint8_t exec[INTV_EXEC_SIZE], grom[INTV_GROM_SIZE];
	static const uint8_t rom[2] = { 0 };
	struct IntvLayout layout;
	memset(&layout, 0, sizeof(layout));
	layout.jlp = INTV_JLP_OFF_FLASH;
	layout.jlpFlash = 1;
	struct Intv* v = calloc(1, sizeof(*v));
	if (!v || !intvLoad(v, exec, grom, rom, 0, &layout, NULL, NULL)) {
		printf("FAIL loading\n");
		return 1;
	}
	char name[64];
	// Off until $4A5A goes to $8033: writes do nothing
	intvBusWrite(v, 0x9F90, 0x1234);
	intvBusWrite(v, 0x8033, 0x4A5A);
	for (int i = 0; i < 16; i++) {
		snprintf(name, sizeof(name), "X%d from power on", i);
		check(name, intvBusRead(v, (uint16_t) (0x9F90 + i)), 0);
	}
	for (int i = 0; i < 16; i++) {
		intvBusWrite(v, (uint16_t) (0x9F90 + i), (uint16_t) (0xA5C3 ^ i * 0x1111));
	}
	for (int i = 0; i < 16; i++) {
		snprintf(name, sizeof(name), "X%d written", i);
		check(name, intvBusRead(v, (uint16_t) (0x9F90 + i)), (uint16_t) (0xA5C3 ^ i * 0x1111));
	}
	// The RAM and multiplier beside them unchanged by them, and they by those
	intvBusWrite(v, 0x9F7F, 0x5555);
	intvBusWrite(v, 0x9F86, 300);
	intvBusWrite(v, 0x9F87, 400);
	check("RAM at $9F7F", intvBusRead(v, 0x9F7F), 0x5555);
	check("product low", intvBusRead(v, 0x9F8E), (300 * 400) & 0xFFFF);
	check("product high", intvBusRead(v, 0x9F8F), (300 * 400) >> 16);
	check("X0 after the multiplier", intvBusRead(v, 0x9F90), 0xA5C3);
	check("$9FA0 (nothing there)", intvBusRead(v, 0x9FA0), 0xFFFF);
	// Saved in a state, and back from it
	size_t const size = intvStateSize(v);
	void* state = malloc(size);
	intvSave(v, state);
	intvBusWrite(v, 0x9F95, 0xBEEF);
	check("X5 rewritten", intvBusRead(v, 0x9F95), 0xBEEF);
	if (!intvLoadState(v, state, size)) {
		printf("FAIL loading the state\n");
		failures++;
	}
	check("X5 from the state", intvBusRead(v, 0x9F95), (uint16_t) (0xA5C3 ^ 5 * 0x1111));
	// Turned off: they don't answer, nor take writes; on again, they hold what they did
	intvBusWrite(v, 0x8034, 0x6A7A);
	intvBusWrite(v, 0x9F91, 0x0000);
	intvBusWrite(v, 0x8033, 0x4A5A);
	check("X1 kept while off", intvBusRead(v, 0x9F91), (uint16_t) (0xA5C3 ^ 0x1111));
	// A reset keeps them (and turns the board off in this mode)
	intvReset(v);
	intvBusWrite(v, 0x8033, 0x4A5A);
	check("X15 after a reset", intvBusRead(v, 0x9F9F), (uint16_t) (0xA5C3 ^ 15 * 0x1111));
	free(state);
	intvUnload(v);
	free(v);
	// The ECS's PSG muted apart from the console's (intv.h's muted): a tone on its channel A not heard
	// with its bit set (first, before the DC blocker has anything to let go of), then heard, the
	// console's PSG's bits and the Intellivoice's not muting it
	static uint8_t ecsRom[INTV_ECS_SIZE];
	memset(&layout, 0, sizeof(layout));
	layout.ecs = true;
	v = calloc(1, sizeof(*v));
	if (!v || !intvLoad(v, exec, grom, rom, 0, &layout, ecsRom, NULL) || !v->ecs) {
		printf("FAIL loading with the ECS\n");
		return 1;
	}
	intvBusWrite(v, 0x00F0, 0x80);
	intvBusWrite(v, 0x00F4, 0x00);
	intvBusWrite(v, 0x00F8, 0x3E);
	intvBusWrite(v, 0x00FB, 0x0F);
	static const struct {
		const char* what;
		uint8_t muted;
		bool heard;
	} mutes[] = {
		{ "ECS tone, the ECS's channel A muted", 1 << 3, false },
		{ "ECS tone, nothing muted", 0, true },
		{ "ECS tone, the console's channels muted", 7, true },
		{ "ECS tone, the Intellivoice muted", INTV_MUTE_VOICE, true },
	};
	for (unsigned i = 0; i < sizeof(mutes) / sizeof(*mutes); i++) {
		v->muted = mutes[i].muted;
		long energy = 0;
		for (int frame = 0; frame < 4; frame++) {
			intvRunFrame(v);
			for (int n = 0; n < v->soundFrames; n++) {
				energy += labs(v->sound[n * 2]);
			}
		}
		check(mutes[i].what, energy > 0, mutes[i].heard);
	}
	intvUnload(v);
	free(v);
	printf("intvtest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
