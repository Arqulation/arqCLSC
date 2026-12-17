/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Intellivision's add-ons through the CPU's bus, as a program reaches them: the JLP board's
// X-registers at $9F90-$9F9F (written and read back, clear from power on, kept by a reset, answering
// only while the board does, saved in a state) beside its RAM and multiplier; and the ECS's PSG's
// channels muted apart from the console's; and the Keyboard Component's tape's audio tracks (with a
// 6502 program of the test's own playing the tape) and the STIC's alias in it. No ROMs needed: the
// EXEC, GROM and ECS ROM are blank (the CPU halts at once) and the cartridge is the board alone.
// Prints what's wrong; exits 1 if anything is.
#include "intv/emulink.h"
#include "intv/intv.h"
#include "intv/kc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
static uint8_t exec[INTV_EXEC_SIZE], grom[INTV_GROM_SIZE];
static const uint8_t rom[2] = { 0 };

static void check(const char* what, unsigned got, unsigned want) {
	checks++;
	if (got != want) {
		failures++;
		printf("FAIL %s: $%04X, not $%04X\n", what, got, want);
	}
}

// The Keyboard Component with a 6502 program of its own in place of its ROM: it plays the tape (forward
// set before on, as on alone ejects it) with audio track A's mute as given and B's off, then waits,
// its interrupts off. Its CP1610 ROM and characters blank.
static struct Intv* kcWith(uint8_t muteA) {
	static uint8_t roms[INTV_KC_ROM_SIZE];
	static const uint8_t program[] = {
		0x78, 0xA9, 0x00, 0x8D, 0x21, 0x40, 0x8D, 0x24, 0x40, 0xA9, 0x00, 0x8D, 0x25, 0x40,
		0xA9, 0x01, 0x8D, 0x22, 0x40, 0x8D, 0x20, 0x40, 0x4C, 0x16, 0xC0,
	};
	memset(roms, 0, sizeof(roms));
	memcpy(roms + 0x2000, program, sizeof(program));
	roms[0x2000 + 10] = muteA;
	static const uint8_t vectors[6] = { 0x00, 0xC0, 0x00, 0xC0, 0x16, 0xC0 };
	memcpy(roms + 0x4000 - 6, vectors, 6);
	struct IntvLayout layout;
	memset(&layout, 0, sizeof(layout));
	struct Intv* v = calloc(1, sizeof(*v));
	if (!v || !intvLoad(v, exec, grom, rom, 0, &layout, NULL, NULL) || !intvLoadKc(v, roms, NULL, 0)) {
		printf("FAIL loading the Keyboard Component\n");
		exit(1);
	}
	return v;
}

// Frames run, and the sound's last frames: how loud, how many times it crosses 0, and its CRC
struct Heard {
	long energy;
	unsigned crossings;
	uint32_t crc;
};

static struct Heard runFrames(struct Intv* v, int frames, int heard) {
	struct Heard h = { 0, 0, 0 };
	int last = 0;
	for (int frame = 0; frame < frames; frame++) {
		intvRunFrame(v);
		for (int n = 0; frame >= frames - heard && n < v->soundFrames; n++) {
			int const sample = v->sound[n * 2];
			h.energy += labs(sample);
			h.crossings += (sample >= 0) != (last >= 0);
			last = sample;
			h.crc = (h.crc ^ (uint16_t) sample) * 16777619u;
		}
	}
	return h;
}

// A WAV file: 16-bit mono at 22,050 Hz, a 1 kHz square at half scale, 5 seconds
static uint8_t* squareWav(size_t* size) {
	uint32_t const frames = 5 * 22050, bytes = frames * 2;
	uint8_t* const w = calloc(1, 44 + bytes);
	static const uint8_t head[36] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
		1, 0, 1, 0, 0x22, 0x56, 0, 0, 0x44, 0xAC, 0, 0, 2, 0, 16, 0 };
	memcpy(w, head, sizeof(head));
	memcpy(w + 36, "data", 4);
	for (int i = 0; i < 4; i++) {
		w[4 + i] = (uint8_t) ((36 + bytes) >> i * 8);
		w[40 + i] = (uint8_t) (bytes >> i * 8);
	}
	for (uint32_t i = 0; i < frames; i++) {
		int16_t const sample = (int16_t) ((i * 2000u / 22050u) & 1 ? -16000 : 16000);
		w[44 + i * 2] = (uint8_t) sample;
		w[45 + i * 2] = (uint8_t) (sample >> 8);
	}
	*size = 44 + bytes;
	return w;
}

int main(void) {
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
	// The switches don't touch the state: frames run with everything muted leave the same bytes as
	// the same frames with nothing muted
	{
		size_t const size = intvStateSize(v);
		uint8_t* const start = malloc(size), * const muted = malloc(size), * const heard = malloc(size);
		intvSave(v, start);
		v->muted = 0x7F;
		runFrames(v, 4, 0);
		intvSave(v, muted);
		intvLoadState(v, start, size);
		v->muted = 0;
		runFrames(v, 4, 0);
		intvSave(v, heard);
		check("a state's bytes with everything muted", !memcmp(muted, heard, size), true);
		// And muted, what's heard after a state's saved is heard again after it's loaded (the frontend
		// starting the muted sound's DC level again from the machine's after saving, as loading does)
		v->muted = 7;
		runFrames(v, 2, 0);
		intvSave(v, start);
		intvMutedFrom(v);
		uint32_t const first = runFrames(v, 4, 4).crc;
		intvLoadState(v, start, size);
		check("muted sound replayed from a state", runFrames(v, 4, 4).crc, first);
		free(start);
		free(muted);
		free(heard);
	}
	intvUnload(v);
	free(v);
	// The Keyboard Component's tape's audio tracks: a WAV file's square on track A, heard once the tape
	// has played through its 2-second leader (not before), at its pitch (about 1,000 crossings in its
	// last half second), not with its mute set, nor from a cassette without audio tracks; the same from
	// the tape written out as a .kct and put back; and the same after a state is put back
	size_t wavSize = 0;
	uint8_t* const wav = squareWav(&wavSize);
	v = kcWith(0);
	check("the WAV file as a tape", intvKcTapeInsert(v, wav, wavSize), true);
	struct Heard h = runFrames(v, 100, 100);
	check("tape audio during the leader", h.energy > 0, false);
	h = runFrames(v, 80, 30);
	check("tape audio played", h.energy > 0, true);
	check("tape audio's pitch", h.crossings >= 950 && h.crossings <= 1050, true);
	if (h.crossings < 950 || h.crossings > 1050) {
		printf("  (%u crossings)\n", h.crossings);
	}
	size_t kctSize = 0;
	uint8_t* const kct = intvKcTapeFile(v, &kctSize);
	check("the tape written out with its audio", kct && kctSize > 24 && kct[8] == 2, true);
	size_t const stateSize = intvStateSize(v);
	void* const kcState = malloc(stateSize);
	intvSave(v, kcState);
	struct Heard const after = runFrames(v, 20, 20);
	check("a state put back", intvLoadState(v, kcState, stateSize), true);
	check("tape audio replayed from a state", runFrames(v, 20, 20).crc, after.crc);
	intvUnload(v);
	free(v);
	v = kcWith(0);
	check("the .kct put back", intvKcTapeInsert(v, kct, kctSize), true);
	runFrames(v, 150, 0);
	h = runFrames(v, 30, 30);
	check("tape audio from the .kct", h.crossings >= 950 && h.crossings <= 1050, true);
	intvUnload(v);
	free(v);
	v = kcWith(1);
	intvKcTapeInsert(v, wav, wavSize);
	check("tape audio, track A muted", runFrames(v, 180, 80).energy > 0, false);
	intvUnload(v);
	free(v);
	v = kcWith(0);
	intvKcTapeInsert(v, NULL, 0);
	check("a blank data cassette's audio", runFrames(v, 180, 80).energy > 0, false);
	// The STIC's alias at $8000 kept with it: a write there reaches the STIC (open, the display off) and
	// the Keyboard Component's RAM
	intvBusWrite(v, 0x8001, 0x2A5);
	check("STIC register 1 through its alias", v->m.stic[1], 0x2A5);
	check("the Keyboard Component's RAM at $8001", intvBusRead(v, 0x8001), 0x2A5);
	intvUnload(v);
	free(v);
	free(kct);
	free(kcState);
	free(wav);
	printf("intvtest: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
