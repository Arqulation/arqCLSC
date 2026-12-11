/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: pvrun <game> <frames> [picture.ppm] [sound.raw]
// Runs a PV-1000 game for a number of frames, printing a CRC of each frame's picture, and writes the last
// picture as a PPM and all the sound as raw 16-bit stereo (at the crystal over 1,024). INPUT names a file
// of lines "frame pad n hex" holding controller n's PV_* buttons from that frame on. DUMP names a file to
// get a line a frame: the frame's number, the Z80's PC and SP, the gate array's registers ($FC enabled
// and asked for, $FD, $FE, $FF, $FB) and the squares' periods. SHOTS=n keeps every nth frame's picture
// too, as picture.ppm.<frame>.
#include "pv1000/pv1000.h"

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

// Bit 0 red, bit 1 green, bit 2 blue
static void writePicture(const struct Pv* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", PV_WIDTH, PV_HEIGHT);
	for (int i = 0; i < PV_WIDTH * PV_HEIGHT; i++) {
		uint8_t const c = o->picture[i];
		uint8_t const rgb[3] = { (c & 1) ? 255 : 0, (c & 2) ? 255 : 0, (c & 4) ? 255 : 0 };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static struct Pv pv;

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "pvrun <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t gameSize = 0;
	uint8_t* const game = readFile(argv[1], &gameSize);
	bool const loaded = game && pvLoad(&pv, game, gameSize);
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, game && pvKnows(game, gameSize) ? ", known" : "");
	free(game);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	pvPower(&pv);
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 4 ? fopen(argv[4], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	long nextFrame = -1;
	char what[16] = { 0 };
	int n = 0;
	unsigned value = 0;
	if (input && fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
		nextFrame = -1;
	}
	int const frames = atoi(argv[2]);
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			if (!strcmp(what, "pad") && n >= 0 && n < 2) {
				pv.pad[n] = (uint8_t) value;
			}
			if (fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
				nextFrame = -1;
			}
		}
		pvRunFrame(&pv);
		printf("%d %08lx\n", frame, crc32(0, pv.picture, (uInt) (PV_WIDTH * PV_HEIGHT)));
		if (dump) {
			const struct PvMachine* m = &pv.m;
			fprintf(dump, "%d %04x %04x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n", frame, m->cpu.pc, m->cpu.sp,
				m->enable, m->status, m->rows, m->map, m->display, m->sound, m->period[0], m->period[1], m->period[2]);
		}
		if (sound) {
			fwrite(pv.samples, sizeof(int16_t) * 2, (size_t) pv.soundFrames, sound);
		}
		if (shots > 0 && argc > 3 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[3], frame + 1);
			writePicture(&pv, path);
		}
	}
	if (argc > 3) {
		writePicture(&pv, argv[3]);
	}
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	if (input) {
		fclose(input);
	}
	pvUnload(&pv);
	return 0;
}
