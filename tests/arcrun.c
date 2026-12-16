/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: arcrun <game> <frames> [picture.ppm] [sound.raw]
// Runs an Arcadia 2001 game for a number of frames, printing a CRC of each frame's picture, and writes
// the last picture as a PPM and all the sound as raw 16-bit stereo (a sample a line). PAL=1 runs it on a
// PAL machine, PALLADIUM=1 on the Palladium (PALLADIUM=0 the Emerson; else the game's own). INPUT names
// a file of lines "frame what n hex" held from that frame on: keys (controller n's
// ARC_KEY_* bits), panel (n 0; ARC_START, ARC_OPTION, ARC_SELECT) or stick (controller n's pots, the
// vertical one's value then the horizontal one's, as 4 hex digits). DUMP names a file to get a line a
// frame: the frame's number, the 2650's PC, PSU, PSL and registers, the UVI's 1F8-1FB and the RAM's
// F0-FF. SHOTS=n keeps every nth frame's picture too, as picture.ppm.<frame>.
#include "arcadia/arcadia.h"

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

// The UVI's colours: bit 0 clear is blue, bit 1 red, bit 2 green
static void writePicture(const struct Arc* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	int const height = arcHeight(o);
	fprintf(f, "P6\n%d %d\n255\n", ARC_WIDTH, height);
	for (int i = 0; i < ARC_WIDTH * height; i++) {
		uint8_t const c = o->picture[i];
		uint8_t const rgb[3] = { (c & 2) ? 0 : 255, (c & 4) ? 0 : 255, (c & 1) ? 0 : 255 };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static struct Arc arc;

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "arcrun <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t gameSize = 0;
	uint8_t* const game = readFile(argv[1], &gameSize);
	arc.pal = getenv("PAL") && atoi(getenv("PAL"));
	arc.model = getenv("PALLADIUM") ? (atoi(getenv("PALLADIUM")) ? ARC_PALLADIUM : ARC_EMERSON)
		: game ? (uint8_t) arcModelFor(game, gameSize) : ARC_EMERSON;
	bool const loaded = game && arcLoad(&arc, game, gameSize);
	fprintf(stderr, "cart: %zu bytes%s%s\n", gameSize, game && arcKnows(game, gameSize) ? ", known" : "",
		arc.golf ? ", golf's mapping" : "");
	free(game);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	arcPower(&arc);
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
			if (!strcmp(what, "keys") && n >= 0 && n < 2) {
				arc.keys[n] = (uint16_t) value;
			} else if (!strcmp(what, "panel")) {
				arc.panel = (uint8_t) value;
			} else if (!strcmp(what, "stick") && n >= 0 && n < 2) {
				arc.stick[n][0] = (uint8_t) (value >> 8);
				arc.stick[n][1] = (uint8_t) value;
			}
			if (fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
				nextFrame = -1;
			}
		}
		arcRunFrame(&arc);
		printf("%d %08lx\n", frame, crc32(0, arc.picture, (uInt) (ARC_WIDTH * arcHeight(&arc))));
		if (dump) {
			const struct S2650* c = &arc.m.cpu;
			fprintf(dump, "%d %04x %02x %02x", frame, c->pc, c->psu, c->psl);
			for (int i = 0; i < 7; i++) {
				fprintf(dump, " %02x", c->r[i]);
			}
			fprintf(dump, " uvi");
			for (int i = 0x78; i < 0x7C; i++) {
				fprintf(dump, " %02x", arc.m.uvi[i]);
			}
			fprintf(dump, " ram");
			for (int i = 0xF0; i < 0x100; i++) {
				fprintf(dump, " %02x", arc.m.ram[i]);
			}
			fprintf(dump, "\n");
		}
		if (sound) {
			fwrite(arc.samples, sizeof(int16_t) * 2, (size_t) arc.soundFrames, sound);
		}
		if (shots > 0 && argc > 3 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[3], frame + 1);
			writePicture(&arc, path);
		}
	}
	if (argc > 3) {
		writePicture(&arc, argv[3]);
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
	arcUnload(&arc);
	return 0;
}
