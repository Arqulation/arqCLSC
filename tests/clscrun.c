/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: clscrun <exec.bin> <grom.bin> <game> <frames> [picture.ppm] [sound.raw]
// Runs an Intellivision game for a number of frames, printing a CRC of each frame's picture, and writes
// the last picture as a PPM and all the sound as raw 16-bit stereo. INPUT names a file of lines
// "frame pad disc keys" (pad 0 left, 1 right; disc 0-16; keys a hex INTV_KEY_* mask) to press from that
// frame on; TRACE=1 prints every instruction's PC and registers.
#include "intv/intv.h"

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

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "usage: clscrun exec.bin grom.bin game frames [picture.ppm] [sound.raw]\n");
		return 1;
	}
	size_t execSize, gromSize, gameSize;
	uint8_t* exec = readFile(argv[1], &execSize);
	uint8_t* grom = readFile(argv[2], &gromSize);
	uint8_t* game = readFile(argv[3], &gameSize);
	if (!exec || execSize != INTV_EXEC_SIZE || !grom || gromSize != INTV_GROM_SIZE || !game) {
		fprintf(stderr, "clscrun: can't read the EXEC (8 KiB), GROM (2 KiB) or game\n");
		return 1;
	}
	struct IntvLayout layout;
	uint8_t* rom;
	size_t romSize;
	if (!intvLayoutFor(game, gameSize, &layout, &rom, &romSize)) {
		fprintf(stderr, "clscrun: not a cartridge\n");
		return 1;
	}
	fprintf(stderr, "layout:");
	for (int s = 0; s < layout.segments; s++) {
		fprintf(stderr, " %04x:%x", layout.segment[s].address, layout.segment[s].words);
	}
	if (layout.ramBits) {
		fprintf(stderr, " ram %04x:%x/%d", layout.ramAddress, layout.ramWords, layout.ramBits);
	}
	fprintf(stderr, "\n");
	static struct Intv intv;
	if (!intvLoad(&intv, exec, grom, rom, romSize, &layout)) {
		fprintf(stderr, "clscrun: can't load\n");
		return 1;
	}
	int const frames = atoi(argv[4]);
	FILE* sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	FILE* input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	int nextFrame = -1, nextPad = 0, nextDisc = 0;
	unsigned nextKeys = 0;
	if (input && fscanf(input, "%d %d %d %x", &nextFrame, &nextPad, &nextDisc, &nextKeys) != 4) {
		nextFrame = -1;
	}
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			intv.pad[nextPad & 1].disc = (uint8_t) nextDisc;
			intv.pad[nextPad & 1].keys = (uint16_t) nextKeys;
			if (fscanf(input, "%d %d %d %x", &nextFrame, &nextPad, &nextDisc, &nextKeys) != 4) {
				nextFrame = -1;
			}
		}
		intvRunFrame(&intv);
		printf("%d %08lx\n", frame, crc32(0, intv.picture, sizeof(intv.picture)));
		if (sound) {
			fwrite(intv.sound, sizeof(int16_t) * 2, (size_t) intv.soundFrames, sound);
		}
	}
	if (argc > 5) {
		FILE* f = fopen(argv[5], "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", INTV_WIDTH, INTV_HEIGHT);
			for (int i = 0; i < INTV_WIDTH * INTV_HEIGHT; i++) {
				uint32_t const c = intvColor(intv.picture[i]);
				uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
				fwrite(rgb, 1, 3, f);
			}
			fclose(f);
		}
	}
	if (sound) {
		fclose(sound);
	}
	intvUnload(&intv);
	return 0;
}
