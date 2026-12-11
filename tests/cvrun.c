/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: cvrun <set> <frames> [picture.ppm] [sound.raw]
// Runs a Cassette Vision cartridge for a number of fields, printing a CRC of each field's picture, and
// writes the last picture as a PPM and all the sound as raw 16-bit stereo (two samples a line). The set
// is the program (3840 bytes) and then the patterns (1232 bytes) joined. INPUT names a file of lines
// "frame buttons 0 hex" (the CV_* bits), "frame slide 0 n" (the slide switch, 1-5) or "frame knob n v"
// (knob n, CV_KNOB_*, at 0-255), each holding from that field on. DUMP names a file to get a line a
// field: its number, the program counter, A1-A4, H, L, the mode, the strobes, FLS, FRS, the flags
// (DISP, GPE, KIE, SME) and the stack. SHOTS=n keeps every nth field's picture too, as
// picture.ppm.<field>. STATE=n saves a state before field n, and after the last field loads it and runs
// those fields again, saying whether every picture and its sound came out the same. RESET=n switches
// the console off and on before field n (keeping the RAM). At the end it says how loud the sound got
// and how many instructions the design note doesn't list were run.
#include "cv/cv.h"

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

static void writePicture(const struct Cv* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", CV_WIDTH, CV_HEIGHT);
	for (int i = 0; i < CV_WIDTH * CV_HEIGHT; i++) {
		uint32_t const c = cvPalette[o->picture[i] % CV_COLORS];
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

static void applyEvent(struct Cv* o, const struct Event* e) {
	if (!strcmp(e->what, "buttons")) {
		o->buttons = (uint16_t) (e->value & 0x7FF);
	} else if (!strcmp(e->what, "slide") && e->value >= 1 && e->value <= 5) {
		o->slide = (uint8_t) e->value;
	} else if (!strcmp(e->what, "knob") && e->n >= 0 && e->n < CV_KNOBS) {
		o->knobs[e->n] = (uint8_t) e->value;
	}
}

struct Inputs {
	uint16_t buttons;
	uint8_t slide;
	uint8_t knobs[CV_KNOBS];
};

static uint32_t pictureCrc(const struct Cv* o) {
	return (uint32_t) crc32(0, o->picture, (uInt) sizeof o->picture);
}

static uint32_t soundCrc(const struct Cv* o) {
	return (uint32_t) crc32(0, (const Bytef*) o->samples, (uInt) (o->soundFrames * 2 * sizeof(int16_t)));
}

static struct Cv cv;

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "cvrun <set> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t setSize = 0;
	uint8_t* const set = readFile(argv[1], &setSize);
	bool const loaded = set && cvLoad(&cv, set, setSize);
	fprintf(stderr, "set: %zu bytes%s, chip %d\n", setSize, set && cvKnows(set, setSize) ? ", known" : "", cv.chip);
	free(set);
	if (!loaded) {
		fprintf(stderr, "bad set\n");
		return 1;
	}
	cvPower(&cv);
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
	FILE* const sound = argc > 4 ? fopen(argv[4], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const frames = atoi(argv[2]);
	int const stateFrame = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	int const resetFrame = getenv("RESET") ? atoi(getenv("RESET")) : -1;
	uint8_t* state = NULL;
	struct Inputs stateInputs = { 0, 3, { 0 } };
	size_t stateEvent = 0;
	uint32_t* const crcs = frames > 0 ? calloc((size_t) frames * 2, sizeof *crcs) : NULL;
	size_t next = 0;
	int peak = 0, loudFrames = 0;
	long sampleCount = 0;
	for (int frame = 0; frame < frames; frame++) {
		while (next < eventCount && events[next].frame <= frame) {
			applyEvent(&cv, &events[next++]);
		}
		if (frame == resetFrame) {
			cvReset(&cv);
		}
		if (frame == stateFrame) {
			state = malloc(cvStateSize());
			if (state) {
				cvSaveState(&cv, state);
			}
			stateInputs.buttons = cv.buttons;
			stateInputs.slide = cv.slide;
			memcpy(stateInputs.knobs, cv.knobs, sizeof stateInputs.knobs);
			stateEvent = next;
		}
		cvRunFrame(&cv);
		printf("%d %08lx\n", frame, (unsigned long) pictureCrc(&cv));
		if (crcs) {
			crcs[2 * frame] = pictureCrc(&cv);
			crcs[2 * frame + 1] = soundCrc(&cv);
		}
		int framePeak = 0;
		for (int i = 0; i < cv.soundFrames; i++) {
			int const s = abs(cv.samples[2 * i]);
			if (s > framePeak) framePeak = s;
		}
		if (framePeak > peak) peak = framePeak;
		if (framePeak > 256) loudFrames++;
		sampleCount += cv.soundFrames;
		if (dump) {
			const struct CvMachine* m = &cv.m;
			fprintf(dump, "%d %03x %02x %02x %02x %02x %02x %d %02x %x %02x %02x %d%d%d%d %03x %03x %03x\n", frame, m->pc,
				m->a[0], m->a[1], m->a[2], m->a[3], m->h, m->l, m->mode, m->stb, m->fls, m->frs, m->disp, m->gpe,
				m->kie, m->sme, m->stack[0], m->stack[1], m->stack[2]);
		}
		if (sound) {
			fwrite(cv.samples, sizeof(int16_t) * 2, (size_t) cv.soundFrames, sound);
		}
		if (shots > 0 && argc > 3 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[3], frame + 1);
			writePicture(&cv, path);
		}
	}
	if (argc > 3) {
		writePicture(&cv, argv[3]);
	}
	fprintf(stderr, "sound: %ld samples, peak %d, %d fields past 256; unlisted instructions %lu\n", sampleCount, peak,
		loudFrames, (unsigned long) cv.unknown);
	int status = 0;
	if (state && crcs) {
		if (!cvLoadState(&cv, state, cvStateSize())) {
			printf("state: didn't load\n");
			status = 1;
		} else {
			cv.buttons = stateInputs.buttons;
			cv.slide = stateInputs.slide;
			memcpy(cv.knobs, stateInputs.knobs, sizeof cv.knobs);
			next = stateEvent;
			int differ = 0;
			for (int frame = stateFrame; frame < frames; frame++) {
				while (next < eventCount && events[next].frame <= frame) {
					applyEvent(&cv, &events[next++]);
				}
				if (frame == resetFrame) {
					cvReset(&cv);
				}
				cvRunFrame(&cv);
				if (pictureCrc(&cv) != crcs[2 * frame] || soundCrc(&cv) != crcs[2 * frame + 1]) {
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
	return status;
}
