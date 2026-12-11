/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: s2run <bios> <game> <frames> [picture.ppm] [sound.raw]
// Runs a Studio II game for a number of frames, printing a CRC of each frame's picture, and writes the
// last picture as a PPM and all the sound as raw 16-bit stereo (at the clock over 40). bios is the 2K of
// the four BIOS ROMs one after the other; game "-" runs the built-in games. MODEL=mpt02 runs the MPT-02
// instead (bios its three ROMs one after the other, 3K, or 86676 alone, 1K), MODEL=visicom the Visicom
// (bios its 2K). INPUT names a file of lines "frame pad n hex" holding keypad n's S2_KEY bits from that
// frame on, or "frame clear 0 0" pressing CLEAR before that frame. DUMP names a file to get a line a
// frame: the frame's number, the 1802's P, R(P), X, R(X), D, DF, IE, Q, its mode and R0, the display
// chip's display flip-flop and the key latch, and the 1864's colour on, background and tone latch.
// SHOTS=n keeps every nth frame's picture too, as picture.ppm.<frame>. STATE=n saves a state after frame
// n, runs on, then loads it and runs the same frames again with the same input, and prints whether the
// pictures and sound came out the same (exiting 3 if not).
#include "studio2/studio2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long length = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = malloc(length > 0 ? (size_t) length : 1);
	if (data && fread(data, 1, (size_t) length, f) != (size_t) length) {
		free(data);
		data = NULL;
	}
	fclose(f);
	*size = (size_t) length;
	return data;
}

// The window doubled across (a dot is about 3.5 times as wide as a line is tall), or four times on the
// MPT-02 (about 4.2)
static void writePicture(const struct S2* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	int const wide = o->model == S2_MPT02 ? 4 : 2, height = s2Height(o);
	const uint32_t* const colors = s2Colors(o);
	fprintf(f, "P6\n%d %d\n255\n", S2_WIDTH * wide, height);
	for (int i = 0; i < S2_WIDTH * height; i++) {
		uint32_t const c = colors[o->picture[i] & (S2_COLORS - 1)];
		uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
		for (int k = 0; k < wide; k++) {
			fwrite(rgb, 1, 3, f);
		}
	}
	fclose(f);
}

static struct S2 s2;

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "s2run <bios> <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	const char* const modelName = getenv("MODEL") ? getenv("MODEL") : "studio2";
	unsigned const model = !strcmp(modelName, "mpt02") ? S2_MPT02 : !strcmp(modelName, "visicom") ? S2_VISICOM : S2_STUDIO2;
	size_t biosSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(argv[1], &biosSize);
	if (!bios || (model == S2_MPT02 ? biosSize != 0xC00 && biosSize != 0x400 : biosSize != 0x800)) {
		fprintf(stderr, "can't read the BIOS (2K, or the MPT-02's 3K or 1K)\n");
		free(bios);
		return 1;
	}
	uint8_t* const game = strcmp(argv[2], "-") ? readFile(argv[2], &gameSize) : NULL;
	if (strcmp(argv[2], "-") && !game) {
		fprintf(stderr, "can't read the game\n");
		free(bios);
		return 1;
	}
	bool const loaded = s2Load(&s2, model, bios, biosSize, game, gameSize);
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, game && (s2Knows(game, gameSize) || s2KnowsVisicom(game, gameSize)) ? ", known" : "");
	free(bios);
	free(game);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	s2Power(&s2);
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 5 ? fopen(argv[5], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const frames = atoi(argv[3]);
	int const stateAt = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	// The input as it stood at each frame, and each frame's picture and sound CRCs, for STATE
	uint16_t (*const keys)[2] = calloc(frames > 0 ? (size_t) frames : 1, sizeof *keys);
	bool* const clears = calloc(frames > 0 ? (size_t) frames : 1, sizeof *clears);
	uint32_t* const crcs = calloc(frames > 0 ? (size_t) frames * 2 : 2, sizeof *crcs);
	uint8_t* const state = malloc(s2StateSize());
	if (!keys || !clears || !crcs || !state) {
		return 1;
	}
	uInt const pictureSize = (uInt) (S2_WIDTH * s2Height(&s2));
	bool replayed = false;
	long nextFrame = -1;
	char what[16] = { 0 };
	int n = 0;
	unsigned value = 0;
	if (input && fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
		nextFrame = -1;
	}
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			if (!strcmp(what, "pad") && n >= 0 && n < 2) {
				s2.keys[n] = (uint16_t) (value & S2_KEYS);
			} else if (!strcmp(what, "clear")) {
				clears[frame] = true;
			}
			if (fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
				nextFrame = -1;
			}
		}
		if (clears[frame]) {
			s2Reset(&s2);
		}
		keys[frame][0] = s2.keys[0];
		keys[frame][1] = s2.keys[1];
		s2RunFrame(&s2);
		crcs[frame * 2] = (uint32_t) crc32(0, s2.picture, pictureSize);
		crcs[frame * 2 + 1] = (uint32_t) crc32(0, (const uint8_t*) s2.samples, (uInt) (s2.soundFrames * 4));
		printf("%d %08lx\n", frame, (unsigned long) crcs[frame * 2]);
		if (dump) {
			const struct Cdp1802* c = &s2.m.cpu;
			fprintf(dump, "%d %x %04x %x %04x %02x %u %u %u %u %04x %u %x %u %u %02x\n", frame, c->p, c->r[c->p], c->x, c->r[c->x],
				c->d, c->df, c->ie, c->q, c->mode, c->r[0], s2.m.display, s2.m.keyLatch, s2.m.colorOn, s2.m.background,
				s2.m.toneLatch);
		}
		if (sound) {
			fwrite(s2.samples, sizeof(int16_t) * 2, (size_t) s2.soundFrames, sound);
		}
		if (shots > 0 && argc > 4 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[4], frame + 1);
			writePicture(&s2, path);
		}
		if (frame == stateAt) {
			s2SaveState(&s2, state);
		}
	}
	if (argc > 4) {
		writePicture(&s2, argv[4]);
	}
	if (stateAt >= 0 && stateAt + 1 < frames) {
		// Something else first, so that what's loaded has to bring everything back
		s2Reset(&s2);
		s2RunFrame(&s2);
		bool same = s2LoadState(&s2, state, s2StateSize());
		int differ = -1;
		for (int frame = stateAt + 1; frame < frames && same; frame++) {
			if (clears[frame]) {
				s2Reset(&s2);
			}
			s2.keys[0] = keys[frame][0];
			s2.keys[1] = keys[frame][1];
			s2RunFrame(&s2);
			if ((uint32_t) crc32(0, s2.picture, pictureSize) != crcs[frame * 2]
				|| (uint32_t) crc32(0, (const uint8_t*) s2.samples, (uInt) (s2.soundFrames * 4)) != crcs[frame * 2 + 1]) {
				same = false;
				differ = frame;
			}
		}
		replayed = same;
		fprintf(stderr, "state after frame %d: %s", stateAt, same ? "replayed the same\n" : "differs");
		if (!same) {
			fprintf(stderr, " from frame %d\n", differ);
		}
	}
	int const status = stateAt >= 0 && stateAt + 1 < frames && !replayed ? 3 : 0;
	free(keys);
	free(clears);
	free(crcs);
	free(state);
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	if (input) {
		fclose(input);
	}
	s2Unload(&s2);
	return status;
}
