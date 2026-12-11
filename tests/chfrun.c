/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: chfrun <bios> <game> <frames> [picture.ppm] [sound.raw]
// Runs a Channel F game for a number of frames, printing a CRC of each frame's picture, and writes the last
// picture as a PPM and all the sound as raw 16-bit stereo (a sample a line). The BIOS is its 2K (sl31253
// or sl90025, then sl31254), as one file. PAL=1 makes it a European console. INPUT names a file of lines
// "frame pad n hex" (hand controller n's CHF_* bits, 0 the right one) or "frame buttons 0 hex" (the
// console's 1-4 as bits 0-3), each holding from that frame on. DUMP names a file to get a line a frame:
// the frame's number, the F8's PC0, A, W and ISAR, the four port latches and the tone. SHOTS=n keeps every
// nth frame's picture too, as picture.ppm.<frame>. STATE=n saves a state before frame n, and after the
// last frame loads it and runs those frames again, saying whether every picture and its sound came out
// the same.
#include "channelf/channelf.h"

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

// The colours as MAME's palette has them
static void writePicture(const struct Chf* o, const char* path) {
	static const uint8_t rgb[CHF_COLORS][3] = {
		{ 0x10, 0x10, 0x10 }, { 0xFD, 0xFD, 0xFD }, { 0xFF, 0x31, 0x53 }, { 0x02, 0xCC, 0x5D },
		{ 0x4B, 0x3F, 0xF3 }, { 0xE0, 0xE0, 0xE0 }, { 0x91, 0xFF, 0xA6 }, { 0xCE, 0xD0, 0xFF },
	};
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", CHF_WIDTH, CHF_HEIGHT);
	for (int i = 0; i < CHF_WIDTH * CHF_HEIGHT; i++) {
		fwrite(rgb[o->picture[i] & 7], 1, 3, f);
	}
	fclose(f);
}

struct Event {
	long frame;
	char what[16];
	int n;
	unsigned value;
};

static void applyEvent(struct Chf* o, const struct Event* e) {
	if (!strcmp(e->what, "pad") && e->n >= 0 && e->n < 2) {
		o->pad[e->n] = (uint8_t) e->value;
	} else if (!strcmp(e->what, "buttons")) {
		o->buttons = (uint8_t) (e->value & 0x0F);
	}
}

static uint32_t pictureCrc(const struct Chf* o) {
	return (uint32_t) crc32(0, o->picture, (uInt) sizeof o->picture);
}

static uint32_t soundCrc(const struct Chf* o) {
	return (uint32_t) crc32(0, (const Bytef*) o->samples, (uInt) (o->soundFrames * 2 * sizeof(int16_t)));
}

static struct Chf chf;

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "chfrun <bios> <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t biosSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(argv[1], &biosSize);
	uint8_t* const game = readFile(argv[2], &gameSize);
	if (!bios || biosSize != 0x800) {
		fprintf(stderr, "the BIOS must be 2K\n");
		return 1;
	}
	bool const loaded = game && chfLoad(&chf, game, gameSize, bios);
	fprintf(stderr, "cart: %zu bytes%s%s, kind %d\n", gameSize, game && chfKnows(game, gameSize) ? ", known" : "",
		game && chfEuropean(game, gameSize) ? ", European" : "", chf.cart);
	free(game);
	free(bios);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	chfPower(&chf, getenv("PAL") && atoi(getenv("PAL")));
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
	uint8_t* state = NULL;
	uint8_t statePads[3] = { 0 };
	size_t stateEvent = 0;
	uint32_t* const crcs = frames > 0 ? calloc((size_t) frames * 2, sizeof *crcs) : NULL;
	size_t next = 0;
	for (int frame = 0; frame < frames; frame++) {
		while (next < eventCount && events[next].frame <= frame) {
			applyEvent(&chf, &events[next++]);
		}
		if (frame == stateFrame) {
			state = malloc(chfStateSize());
			if (state) {
				chfSaveState(&chf, state);
			}
			statePads[0] = chf.pad[0];
			statePads[1] = chf.pad[1];
			statePads[2] = chf.buttons;
			stateEvent = next;
		}
		chfRunFrame(&chf);
		printf("%d %08lx\n", frame, (unsigned long) pictureCrc(&chf));
		if (crcs) {
			crcs[2 * frame] = pictureCrc(&chf);
			crcs[2 * frame + 1] = soundCrc(&chf);
		}
		if (dump) {
			const struct ChfMachine* m = &chf.m;
			fprintf(dump, "%d %04x %02x %02x %02o %02x %02x %02x %02x %d\n", frame, m->cpu.pc0, m->cpu.a, m->cpu.w,
				m->cpu.isar, m->latch[0], m->latch[1], m->latch[2], m->latch[3], m->tone);
		}
		if (sound) {
			fwrite(chf.samples, sizeof(int16_t) * 2, (size_t) chf.soundFrames, sound);
		}
		if (shots > 0 && argc > 4 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[4], frame + 1);
			writePicture(&chf, path);
		}
	}
	if (argc > 4) {
		writePicture(&chf, argv[4]);
	}
	int status = 0;
	if (state && crcs) {
		if (!chfLoadState(&chf, state, chfStateSize())) {
			printf("state: didn't load\n");
			status = 1;
		} else {
			chf.pad[0] = statePads[0];
			chf.pad[1] = statePads[1];
			chf.buttons = statePads[2];
			next = stateEvent;
			int differ = 0;
			for (int frame = stateFrame; frame < frames; frame++) {
				while (next < eventCount && events[next].frame <= frame) {
					applyEvent(&chf, &events[next++]);
				}
				chfRunFrame(&chf);
				if (pictureCrc(&chf) != crcs[2 * frame] || soundCrc(&chf) != crcs[2 * frame + 1]) {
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
	chfUnload(&chf);
	return status;
}
