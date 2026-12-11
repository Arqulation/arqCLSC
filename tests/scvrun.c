/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: scvrun <dir> <game> <frames> [picture.ppm] [sound.raw]
// Runs a Super Cassette Vision game for a number of frames, printing a CRC of each frame's picture, and
// writes the last picture as a PPM and all the sound as raw 16-bit stereo (two samples a line). The
// directory holds the console's ROMs as MAME names them: upd7801g.s01 (the BIOS), epochtv.chr.s02 (the
// characters) and upd1771c-017.s03 (the sound chip's program). The game is one file (a split set's parts
// joined in name order). PAL=1 makes it a European console. INPUT names a file of lines "frame pad n hex"
// (hand controller n's SCV_* bits, 0 player 1's), "frame keys 0 hex" (the keypad's SCV_KEY_* bits) or
// "frame pause 0 n", each holding from that frame on. DUMP names a file to get a line a frame: the
// frame's number, the CPU's PC, PSW, mask register, interrupt enable and requests, ports A and C, the
// cartridge's bank and RAM, the sound chip's PC, PA, PB and output. SHOTS=n keeps every nth frame's
// picture too, as picture.ppm.<frame>. STATE=n saves a state before frame n, and after the last frame
// loads it and runs those frames again, saying whether every picture and its sound came out the same.
// RESET=n presses the console's reset before frame n. At the end it says how loud the sound got and how
// many of the sound chip's instructions weren't modelled.
#include "scv/scv.h"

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

static uint8_t* readRom(const char* dir, const char* name, size_t want) {
	char path[4096];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	size_t size = 0;
	uint8_t* const data = readFile(path, &size);
	if (!data || size != want) {
		fprintf(stderr, "%s must be %zu bytes\n", path, want);
		free(data);
		return NULL;
	}
	return data;
}

static void writePicture(const struct Scv* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", SCV_WIDTH, SCV_HEIGHT);
	for (int i = 0; i < SCV_WIDTH * SCV_HEIGHT; i++) {
		uint32_t const c = scvPalette[o->picture[i] & 15];
		uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

struct Event {
	long frame;
	char what[16];
	int n;
	unsigned value;
};

static void applyEvent(struct Scv* o, const struct Event* e) {
	if (!strcmp(e->what, "pad") && e->n >= 0 && e->n < 2) {
		o->pad[e->n] = (uint8_t) e->value;
	} else if (!strcmp(e->what, "keys")) {
		o->keys = (uint16_t) (e->value & 0xFFF);
	} else if (!strcmp(e->what, "pause")) {
		o->pause = e->value != 0;
	}
}

static uint32_t pictureCrc(const struct Scv* o) {
	return (uint32_t) crc32(0, o->picture, (uInt) sizeof o->picture);
}

static uint32_t soundCrc(const struct Scv* o) {
	return (uint32_t) crc32(0, (const Bytef*) o->samples, (uInt) (o->soundFrames * 2 * sizeof(int16_t)));
}

static struct Scv scv;

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "scvrun <dir> <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	uint8_t* const bios = readRom(argv[1], "upd7801g.s01", 0x1000);
	uint8_t* const chr = readRom(argv[1], "epochtv.chr.s02", 0x400);
	uint8_t* const program = readRom(argv[1], "upd1771c-017.s03", 0x400);
	size_t gameSize = 0;
	uint8_t* const game = readFile(argv[2], &gameSize);
	if (!bios || !chr || !program) {
		return 1;
	}
	bool const loaded = game && scvLoad(&scv, game, gameSize, bios, chr, program);
	fprintf(stderr, "cart: %zu bytes%s, kind %d\n", gameSize, game && scvKnows(game, gameSize) ? ", known" : "",
		scv.cart);
	free(game);
	free(bios);
	free(chr);
	free(program);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	scvPower(&scv, getenv("PAL") && atoi(getenv("PAL")));
	struct Event* events = NULL;
	size_t eventCount = 0;
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	if (input) {
		struct Event e;
		while (fscanf(input, "%ld %15s %d %x", &e.frame, e.what, &e.n, &e.value) == 4) {
			struct Event* const more = realloc(events, (eventCount + 1) * sizeof *events);
			if (!more) break;
			events = more;
			events[eventCount++] = e;
		}
		fclose(input);
	}
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 5 ? fopen(argv[5], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const frames = atoi(argv[3]);
	int const stateFrame = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	int const resetFrame = getenv("RESET") ? atoi(getenv("RESET")) : -1;
	uint8_t* state = NULL;
	struct { uint8_t pad[2]; uint16_t keys; bool pause; } stateInputs = { { 0, 0 }, 0, false };
	size_t stateEvent = 0;
	uint32_t* const crcs = frames > 0 ? calloc((size_t) frames * 2, sizeof *crcs) : NULL;
	size_t next = 0;
	int peak = 0, loudFrames = 0;
	long sampleCount = 0;
	for (int frame = 0; frame < frames; frame++) {
		while (next < eventCount && events[next].frame <= frame) {
			applyEvent(&scv, &events[next++]);
		}
		if (frame == resetFrame) {
			scvReset(&scv);
		}
		if (frame == stateFrame) {
			state = malloc(scvStateSize());
			if (state) {
				scvSaveState(&scv, state);
			}
			memcpy(stateInputs.pad, scv.pad, sizeof stateInputs.pad);
			stateInputs.keys = scv.keys;
			stateInputs.pause = scv.pause;
			stateEvent = next;
		}
		scvRunFrame(&scv);
		printf("%d %08lx\n", frame, (unsigned long) pictureCrc(&scv));
		if (crcs) {
			crcs[2 * frame] = pictureCrc(&scv);
			crcs[2 * frame + 1] = soundCrc(&scv);
		}
		int framePeak = 0;
		for (int i = 0; i < scv.soundFrames; i++) {
			int const s = abs(scv.samples[2 * i]);
			if (s > framePeak) framePeak = s;
		}
		if (framePeak > peak) peak = framePeak;
		if (framePeak > 256) loudFrames++;
		sampleCount += scv.soundFrames;
		if (dump) {
			const struct ScvMachine* m = &scv.m;
			fprintf(dump, "%d %04x %02x %02x %d %02x %02x %d %d %d %03x %02x %02x %d\n", frame, m->cpu.pc, m->cpu.psw,
				m->cpu.mk, m->cpu.ie, m->cpu.irq, m->portA, m->portC, m->bank, m->ramOn, m->sound.pc, m->sound.pa,
				m->sound.pb, upd1771Output(&m->sound));
		}
		if (sound) {
			fwrite(scv.samples, sizeof(int16_t) * 2, (size_t) scv.soundFrames, sound);
		}
		if (shots > 0 && argc > 4 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[4], frame + 1);
			writePicture(&scv, path);
		}
	}
	if (argc > 4) {
		writePicture(&scv, argv[4]);
	}
	fprintf(stderr, "sound: %ld samples, peak %d, %d frames past 256; sound chip unknown %lu\n", sampleCount, peak,
		loudFrames, (unsigned long) scv.m.sound.unknown);
	int status = 0;
	if (state && crcs) {
		if (!scvLoadState(&scv, state, scvStateSize())) {
			printf("state: didn't load\n");
			status = 1;
		} else {
			memcpy(scv.pad, stateInputs.pad, sizeof scv.pad);
			scv.keys = stateInputs.keys;
			scv.pause = stateInputs.pause;
			next = stateEvent;
			int differ = 0;
			for (int frame = stateFrame; frame < frames; frame++) {
				while (next < eventCount && events[next].frame <= frame) {
					applyEvent(&scv, &events[next++]);
				}
				if (frame == resetFrame) {
					scvReset(&scv);
				}
				scvRunFrame(&scv);
				if (pictureCrc(&scv) != crcs[2 * frame] || soundCrc(&scv) != crcs[2 * frame + 1]) {
					differ++;
				}
			}
			printf("state: replay %s (%d of %d frames differ)\n", differ ? "DIFFERS" : "same", differ, frames - stateFrame);
			status = differ != 0;
		}
	}
	free(state);
	free(crcs);
	free(events);
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	scvUnload(&scv);
	return status;
}
