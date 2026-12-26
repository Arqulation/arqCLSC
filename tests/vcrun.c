/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: vcrun <game> <frames> [picture.ppm] [sound.raw]
// Runs a VC 4000 game for a number of frames, printing a CRC of each frame's picture, and writes the last
// picture as a PPM and all the sound as raw 16-bit stereo (a sample a line). INPUT names a file of lines
// "frame what n hex" held from that frame on: keys (controller n's VC_KEY_* bits), panel (n 0; VC_START,
// VC_SELECT), reset (once, the 2650's) or stick (controller n's pots, the horizontal one's value then the
// vertical one's, as 4 hex digits). DUMP names a file to get a line a frame: the frame's number, the 2650's PC, PSU, PSL and
// registers, the PVI's C0-C9 and the objects' HC, HCB, VC and VCB. SHOTS=n keeps every nth frame's
// picture too, as picture.ppm.<frame>. STATE=n saves a state before frame n, and after the last frame
// loads it and runs those frames again, saying whether every picture and its sound came out the same.
// MONITOR names the Elektor TV Games Computer's monitor ROM, to run that with a .tvc or .pgm program;
// TAPE a WAV file for its recorder (a blank one without), TAPE_OUT where its tape goes after the last frame,
// and RAM where its RAM does.
#include "vc4000/vc4000.h"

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

// The picture's colours: bit 0 clear is blue, bit 1 red, bit 2 green
static void writePicture(const struct Vc* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	int const height = vcHeight(o);
	fprintf(f, "P6\n%d %d\n255\n", VC_WIDTH, height);
	for (int i = 0; i < VC_WIDTH * height; i++) {
		uint8_t const c = o->picture[i];
		uint8_t const on = (c & 8) ? 128 : 255;
		uint8_t const rgb[3] = { (c & 2) ? 0 : on, (c & 4) ? 0 : on, (c & 1) ? 0 : on };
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

// The controls as the events leave them
struct Controls {
	uint16_t keys[2];
	uint8_t panel;
	uint8_t stick[2][2];
};

static void applyEvent(struct Vc* o, const struct Event* e) {
	if (!strcmp(e->what, "keys") && e->n >= 0 && e->n < 2) {
		o->keys[e->n] = (uint16_t) e->value;
	} else if (!strcmp(e->what, "panel")) {
		o->panel = (uint8_t) e->value;
	} else if (!strcmp(e->what, "reset")) {
		vcReset(o);
	} else if (!strcmp(e->what, "stick") && e->n >= 0 && e->n < 2) {
		o->stick[e->n][0] = (uint8_t) (e->value >> 8);
		o->stick[e->n][1] = (uint8_t) e->value;
	}
}

static void getControls(const struct Vc* o, struct Controls* c) {
	memcpy(c->keys, o->keys, sizeof c->keys);
	c->panel = o->panel;
	memcpy(c->stick, o->stick, sizeof c->stick);
}

static void setControls(struct Vc* o, const struct Controls* c) {
	memcpy(o->keys, c->keys, sizeof o->keys);
	o->panel = c->panel;
	memcpy(o->stick, c->stick, sizeof o->stick);
}

static uint32_t pictureCrc(const struct Vc* o) {
	return (uint32_t) crc32(0, o->picture, (uInt) (VC_WIDTH * vcHeight(o)));
}

static uint32_t soundCrc(const struct Vc* o) {
	return (uint32_t) crc32(0, (const uint8_t*) o->samples, (uInt) (o->soundFrames * 2 * sizeof(int16_t)));
}

static struct Vc vc;

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "vcrun <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t gameSize = 0;
	uint8_t* const game = readFile(argv[1], &gameSize);
	size_t monitorSize = 0;
	uint8_t* const monitor = getenv("MONITOR") ? readFile(getenv("MONITOR"), &monitorSize) : NULL;
	bool const loaded = game && (monitor ? monitorSize == VC_MONITOR_SIZE && vcElektorLoad(&vc, monitor, game, gameSize)
		: vcLoad(&vc, game, gameSize));
	free(monitor);
	static const char* const carts[] = { "ROM", "ROM and RAM", "chess" };
	fprintf(stderr, "cart: %zu bytes%s, %s\n", gameSize, game && vcKnows(game, gameSize) ? ", known" : "",
		carts[vc.cart]);
	free(game);
	if (!loaded) {
		fprintf(stderr, "bad game\n");
		return 1;
	}
	vcPower(&vc);
	if (vc.elektor) {
		size_t tapeSize = 0;
		uint8_t* const tape = getenv("TAPE") ? readFile(getenv("TAPE"), &tapeSize) : NULL;
		if (!vcTapeInsert(&vc, tape, tapeSize)) fprintf(stderr, "bad tape\n");
		free(tape);
	}
	// The input's events, all read at the start so that a state's frames can be run again with them
	struct Event* events = NULL;
	size_t eventCount = 0;
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	if (input) {
		struct Event e;
		while (fscanf(input, "%ld %15s %d %x", &e.frame, e.what, &e.n, &e.value) == 4) {
			struct Event* const more = realloc(events, (eventCount + 1) * sizeof *events);
			if (!more) {
				break;
			}
			events = more;
			events[eventCount++] = e;
		}
		fclose(input);
	}
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 4 ? fopen(argv[4], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const frames = atoi(argv[2]);
	int const stateFrame = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	uint8_t* state = NULL;
	struct Controls stateControls;
	size_t stateEvent = 0;
	uint32_t* crcs = frames > 0 ? calloc((size_t) frames * 2, sizeof *crcs) : NULL;
	size_t next = 0;
	for (int frame = 0; frame < frames; frame++) {
		while (next < eventCount && events[next].frame <= frame) {
			applyEvent(&vc, &events[next++]);
		}
		if (frame == stateFrame) {
			state = malloc(vcStateSize(&vc));
			if (state) {
				vcSaveState(&vc, state);
			}
			getControls(&vc, &stateControls);
			stateEvent = next;
		}
		vcRunFrame(&vc);
		printf("%d %08lx\n", frame, (unsigned long) pictureCrc(&vc));
		if (crcs) {
			crcs[2 * frame] = pictureCrc(&vc);
			crcs[2 * frame + 1] = soundCrc(&vc);
		}
		if (dump) {
			const struct S2650* c = &vc.m.cpu;
			fprintf(dump, "%d %04x %02x %02x", frame, c->pc, c->psu, c->psl);
			for (int i = 0; i < 7; i++) {
				fprintf(dump, " %02x", c->r[i]);
			}
			fprintf(dump, " pvi");
			for (int i = 0xC0; i < 0xCA; i++) {
				fprintf(dump, " %02x", vc.m.pvi[i]);
			}
			fprintf(dump, " obj");
			static const int at[4] = { 0x00, 0x10, 0x20, 0x40 };
			for (int i = 0; i < 4; i++) {
				fprintf(dump, " %02x%02x%02x%02x", vc.m.pvi[at[i] + 10], vc.m.pvi[at[i] + 11], vc.m.pvi[at[i] + 12],
					vc.m.pvi[at[i] + 13]);
			}
			fprintf(dump, "\n");
		}
		if (sound) {
			fwrite(vc.samples, sizeof(int16_t) * 2, (size_t) vc.soundFrames, sound);
		}
		if (shots > 0 && argc > 3 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[3], frame + 1);
			writePicture(&vc, path);
		}
	}
	if (argc > 3) {
		writePicture(&vc, argv[3]);
	}
	int status = 0;
	if (state && crcs) {
		// The state put back, through a copy so that what's loaded is only what was saved
		size_t const size = vcStateSize(&vc);
		uint8_t* const copy = malloc(size);
		bool ok = copy != NULL;
		if (ok) {
			memcpy(copy, state, size);
			memset(&vc.m, 0x5A, sizeof vc.m);
			ok = vcLoadState(&vc, copy, size);
		}
		int differ = 0;
		if (ok) {
			setControls(&vc, &stateControls);
			next = stateEvent;
			for (int frame = stateFrame; frame < frames; frame++) {
				while (next < eventCount && events[next].frame <= frame) {
					applyEvent(&vc, &events[next++]);
				}
				vcRunFrame(&vc);
				if (pictureCrc(&vc) != crcs[2 * frame] || soundCrc(&vc) != crcs[2 * frame + 1]) {
					if (!differ) {
						fprintf(stderr, "state: frame %d differs\n", frame);
					}
					differ++;
				}
			}
		}
		fprintf(stderr, "state: %s, %d of %d frames replayed differ\n", ok ? "loaded" : "not loaded", differ,
			frames - stateFrame);
		status = ok && !differ ? 0 : 3;
		free(copy);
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
	if (vc.elektor && getenv("TAPE_OUT")) {
		size_t size = 0;
		uint8_t* const wav = wavTapeWav(&vc.tape, &size);
		FILE* const f = wav ? fopen(getenv("TAPE_OUT"), "wb") : NULL;
		if (f) {
			fwrite(wav, 1, size, f);
			fclose(f);
		}
		free(wav);
	}
	if (vc.elektor && getenv("RAM")) {
		FILE* const f = fopen(getenv("RAM"), "wb");
		if (f) {
			fwrite(vc.e.ram, 1, sizeof vc.e.ram, f);
			fclose(f);
		}
	}
	vcUnload(&vc);
	return status;
}
