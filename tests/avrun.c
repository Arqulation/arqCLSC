/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: avrun <bios> <sound> <game> <frames> [picture.ppm] [sound.raw]
// Runs an Adventure Vision game for a number of frames (56 a second), printing a CRC of each frame's
// picture, and writes the last picture as a PPM and all the sound as raw 16-bit stereo (52,632 Hz). bios
// is the 8048's 1K and sound the COP411L's 512 bytes (ins8048-11kdp_n.u5 and cop411l-kcn_n.u8 in MAME's
// advision.zip). INPUT names a file of lines "frame pad n bits" held from that frame on (n 0; bits the
// AV_* bits in hex). DUMP names a file to get a line a frame: the frame's number, the 8048's PC, A, PSW,
// P1 and P2, its 64 bytes of RAM, then the COP411L's PC, A, B, G, D and whether it's held. SHOTS=n keeps
// every nth frame's picture too, as picture.ppm.<frame>.
#include "av/av.h"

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

// Red LEDs on black
static void writePicture(const struct Av* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", AV_WIDTH, AV_HEIGHT);
	for (int i = 0; i < AV_WIDTH * AV_HEIGHT; i++) {
		uint8_t const v = o->picture[i];
		uint8_t const rgb[3] = { v, (uint8_t) (v / 16), (uint8_t) (v / 12) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static struct Av av;

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "avrun <bios> <sound> <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t biosSize = 0, soundSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(argv[1], &biosSize);
	uint8_t* const soundRom = readFile(argv[2], &soundSize);
	uint8_t* const game = readFile(argv[3], &gameSize);
	bool const loaded = bios && biosSize == 0x400 && soundRom && soundSize == 0x200 && game &&
		avLoad(&av, bios, soundRom, game, gameSize);
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, game && avKnows(game, gameSize) ? ", known" : "");
	free(bios);
	free(soundRom);
	free(game);
	if (!loaded) {
		fprintf(stderr, "bad BIOS, sound ROM or game\n");
		return 1;
	}
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	long nextFrame = -1;
	char what[16] = { 0 };
	int n = 0;
	unsigned value = 0;
	if (input && fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
		nextFrame = -1;
	}
	int const frames = atoi(argv[4]);
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			if (!strcmp(what, "pad")) {
				av.pad = (uint8_t) value;
			}
			if (fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
				nextFrame = -1;
			}
		}
		avRunFrame(&av);
		printf("%d %08lx\n", frame, crc32(0, av.picture, sizeof(av.picture)));
		if (dump) {
			const struct Mcs48* c = &av.m.cpu;
			fprintf(dump, "%d %03x %02x %02x %02x %02x", frame, c->pc, c->a, c->psw, c->p1, c->p2);
			for (int i = 0; i < 64; i++) {
				fprintf(dump, " %02x", c->ram[i]);
			}
			const struct Cop411* s = &av.m.cop;
			fprintf(dump, " cop %03x %x %02x %x %x %d\n", s->pc, s->a, s->b, s->g, s->d, av.m.copHeld);
		}
		if (sound) {
			fwrite(av.samples, sizeof(int16_t) * 2, (size_t) av.soundFrames, sound);
		}
		if (shots > 0 && argc > 5 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[5], frame + 1);
			writePicture(&av, path);
		}
	}
	if (argc > 5) {
		writePicture(&av, argv[5]);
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
	return 0;
}
