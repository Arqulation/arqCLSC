/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: astrorun <bios> <game|-> <frames> [picture.ppm] [sound.raw]
// Runs the Bally Professional Arcade (its BIOS, and a cartridge unless the game is -) for a number of
// frames, printing a CRC of each frame's picture, and writes the last picture as a PPM and all the sound
// as raw 16-bit stereo (two samples a line). INPUT names a file of lines "frame what n hex" held from that
// frame on: handle (controller n's switches, ASTRO_UP ... ASTRO_TRIGGER), knob (controller n's knob,
// 00-FF), keys (n 0; the keypad's ASTRO_KEY_* bits) or pen (n 1 with the trigger held, 0 without; where,
// as XXYY: the pixel then the line). DUMP names a file to get a line a frame: the frame's number, the
// Z80's PC, SP, AF, BC, DE, HL, IX, IY, I, IFF1 and mode, the colour registers, the Data and Address
// chips' ports 9, A, C, D, E and F, and the sound registers. SHOTS=n keeps every nth frame's picture too,
// as picture.ppm.<frame>. STATE=n saves the state before frame n, runs on to the end, then loads it and
// runs frames n on again with the same input, checking each frame's picture and sound are the same.
// EXP=n plugs in expansion board n (ASTRO_EXP_*; by default the one the cartridge needs) and PROTECT=1
// sets its RAM protect switch; with a tape interface (the BASIC cartridges', or the Blue RAM's) a blank
// tape is in the recorder, or the WAV file TAPE names; TAPE_OUT names a WAV file the tape is written to
// at the end, if recorded on. The input file's "tape n 0" line ejects the tape and puts it in again
// rewound (a recording on it kept).
#include "astrocade/astrocade.h"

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

static void writePicture(const struct Astro* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", ASTRO_WIDTH, ASTRO_HEIGHT);
	for (int i = 0; i < ASTRO_WIDTH * ASTRO_HEIGHT; i++) {
		uint32_t const c = astroPalette[o->picture[i]];
		uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

// The INPUT file's events, in order
struct Event {
	long frame;
	char what[16];
	int n;
	unsigned value;
};

// The inputs, as the runner holds them (they aren't in a save state)
struct Inputs {
	uint8_t handle[4], knob[4];
	uint32_t keypad;
	bool penTrigger;
	int16_t penX, penY;
};

static void takeInputs(struct Inputs* in, const struct Astro* o) {
	memcpy(in->handle, o->handle, sizeof in->handle);
	memcpy(in->knob, o->knob, sizeof in->knob);
	in->keypad = o->keypad;
	in->penTrigger = o->penTrigger;
	in->penX = o->penX;
	in->penY = o->penY;
}

static void putInputs(struct Astro* o, const struct Inputs* in) {
	memcpy(o->handle, in->handle, sizeof in->handle);
	memcpy(o->knob, in->knob, sizeof in->knob);
	o->keypad = in->keypad;
	o->penTrigger = in->penTrigger;
	o->penX = in->penX;
	o->penY = in->penY;
}

static void apply(struct Astro* o, const struct Event* e) {
	if (!strcmp(e->what, "tape")) {
		// Ejected and put in again, rewound, keeping what was recorded
		size_t size = 0;
		uint8_t* const wav = astroTapeWav(o, &size);
		bool const changed = o->tape.changed;
		if (wav && astroTapeInsert(o, wav, size)) o->tape.changed = changed;
		free(wav);
	} else if (!strcmp(e->what, "handle") && e->n >= 0 && e->n < 4) {
		o->handle[e->n] = (uint8_t) e->value;
	} else if (!strcmp(e->what, "knob") && e->n >= 0 && e->n < 4) {
		o->knob[e->n] = (uint8_t) e->value;
	} else if (!strcmp(e->what, "keys")) {
		o->keypad = e->value;
	} else if (!strcmp(e->what, "pen")) {
		o->penTrigger = e->n != 0;
		o->penX = (int16_t) (e->value >> 8 & 0xFF);
		o->penY = (int16_t) (e->value & 0xFF);
	}
}

static void dumpLine(FILE* dump, int frame, const struct Astro* o) {
	const struct AstroMachine* m = &o->m;
	const struct Z80* c = &m->cpu;
	unsigned const f = (unsigned) (c->cf | c->nf << 1 | c->pf << 2 | c->xf << 3 | c->hf << 4 | c->yf << 5 | c->zf << 6
		| c->sf << 7);
	fprintf(dump, "%d %04x %04x %02x%02x %04x %04x %04x %04x %04x %02x %d %d", frame, c->pc, c->sp, c->af.byte.hi, f,
		c->bc.word, c->de.word, c->hl.word, c->ix.word, c->iy.word, c->ir.byte.hi, c->iff1, c->im);
	fprintf(dump, " col");
	for (int i = 0; i < 8; i++) {
		fprintf(dump, " %02x", m->colour[i]);
	}
	fprintf(dump, " dc %02x %02x %02x %02x %02x %02x snd", m->boundary, m->blank, m->magic, m->feedback,
		m->intControl, m->intLine);
	for (int i = 0; i < 8; i++) {
		fprintf(dump, " %02x", m->sound[i]);
	}
	fprintf(dump, "\n");
}

static struct Astro astro;

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "astrorun <bios> <game|-> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t biosSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(argv[1], &biosSize);
	uint8_t* const game = strcmp(argv[2], "-") ? readFile(argv[2], &gameSize) : NULL;
	if (strcmp(argv[2], "-") && !game) {
		fprintf(stderr, "can't read the game\n");
		return 1;
	}
	bool const loaded = bios && astroLoad(&astro, bios, biosSize, game, gameSize);
	fprintf(stderr, "bios: %zu bytes, cart: %zu bytes%s\n", biosSize, gameSize,
		game && astroKnows(game, gameSize) ? ", known" : "");
	free(bios);
	if (!loaded) {
		fprintf(stderr, "bad bios or game\n");
		return 1;
	}
	uint8_t const board = getenv("EXP") ? (uint8_t) atoi(getenv("EXP")) : astroWantsBoard(game, gameSize);
	free(game);
	if (!astroPlug(&astro, board)) {
		fprintf(stderr, "no memory for the board\n");
		return 1;
	}
	astro.protect = getenv("PROTECT") && atoi(getenv("PROTECT"));
	astroPower(&astro);
	uint8_t* tapeFile = NULL;
	size_t tapeSize = 0;
	if (astro.jack != ASTRO_JACK_NONE) {
		tapeFile = getenv("TAPE") ? readFile(getenv("TAPE"), &tapeSize) : NULL;
		if (!astroTapeInsert(&astro, tapeFile, tapeSize)) {
			fprintf(stderr, "can't read the tape\n");
			return 1;
		}
		fprintf(stderr, "recorder in jack %d, board %d\n", astro.jack, astro.board);
	}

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
	FILE* const sound = argc > 5 ? fopen(argv[5], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const stateFrame = getenv("STATE") && *getenv("STATE") ? atoi(getenv("STATE")) : -1;
	int const frames = atoi(argv[3]);

	uint8_t* state = NULL;
	struct Inputs stateInputs = { 0 };
	size_t stateEvent = 0;
	uLong* pictureCrc = calloc((size_t) (frames > 0 ? frames : 1), sizeof *pictureCrc);
	uLong* soundCrc = calloc((size_t) (frames > 0 ? frames : 1), sizeof *soundCrc);
	size_t next = 0;
	for (int frame = 0; frame < frames; frame++) {
		while (next < eventCount && events[next].frame <= frame) {
			apply(&astro, &events[next++]);
		}
		if (frame == stateFrame) {
			state = malloc(astroStateSize(&astro));
			if (state) {
				astroSaveState(&astro, state);
				takeInputs(&stateInputs, &astro);
				stateEvent = next;
			}
		}
		astroRunFrame(&astro);
		pictureCrc[frame] = crc32(0, astro.picture, ASTRO_WIDTH * ASTRO_HEIGHT);
		soundCrc[frame] = crc32(0, (const Bytef*) astro.samples, (uInt) (astro.soundFrames * 4));
		printf("%d %08lx\n", frame, pictureCrc[frame]);
		if (dump) {
			dumpLine(dump, frame, &astro);
		}
		if (sound) {
			fwrite(astro.samples, sizeof(int16_t) * 2, (size_t) astro.soundFrames, sound);
		}
		if (shots > 0 && argc > 4 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[4], frame + 1);
			writePicture(&astro, path);
		}
	}
	if (argc > 4) {
		writePicture(&astro, argv[4]);
	}
	int result = 0;
	if (state) {
		// The state saved, loaded and saved again is the same; then frames from it are the same again
		size_t const size = astroStateSize(&astro);
		uint8_t* const again = malloc(size);
		bool const loads = astroLoadState(&astro, state, size);
		if (again) {
			astroSaveState(&astro, again);
		}
		bool const same = loads && again && !memcmp(state, again, size);
		free(again);
		putInputs(&astro, &stateInputs);
		next = stateEvent;
		int bad = -1;
		for (int frame = stateFrame; frame < frames && same; frame++) {
			while (next < eventCount && events[next].frame <= frame) {
				apply(&astro, &events[next++]);
			}
			astroRunFrame(&astro);
			uLong const p = crc32(0, astro.picture, ASTRO_WIDTH * ASTRO_HEIGHT);
			uLong const s = crc32(0, (const Bytef*) astro.samples, (uInt) (astro.soundFrames * 4));
			if (p != pictureCrc[frame] || s != soundCrc[frame]) {
				bad = frame;
				break;
			}
		}
		if (!same) {
			fprintf(stderr, "state: loading or saving again changed it\n");
			result = 1;
		} else if (bad >= 0) {
			fprintf(stderr, "state: frame %d differs after loading the state of frame %d\n", bad, stateFrame);
			result = 1;
		} else {
			fprintf(stderr, "state: frames %d-%d the same after loading (%zu bytes)\n", stateFrame, frames - 1, size);
		}
		free(state);
	}
	free(pictureCrc);
	free(soundCrc);
	free(events);
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	if (getenv("TAPE_OUT") && astro.tape.changed) {
		size_t size = 0;
		uint8_t* const wav = astroTapeWav(&astro, &size);
		FILE* const f = wav ? fopen(getenv("TAPE_OUT"), "wb") : NULL;
		if (f) {
			fwrite(wav, 1, size, f);
			fclose(f);
		}
		free(wav);
	}
	free(tapeFile);
	astroUnload(&astro);
	return result;
}
