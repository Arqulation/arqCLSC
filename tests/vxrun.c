/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: BIOS=<executive ROM> vxrun <game|-> <frames> [picture.ppm] [sound.raw]
// Runs a Vectrex game (or, with -, the executive's own) for a number of frames, printing a CRC of each
// frame's picture, and writes the last picture as a PPM and all the sound as raw 16-bit stereo (at
// 46,875 Hz). INPUT names a file of lines "frame what n value": what is pad (controller n's VX_BUTTON*
// buttons, hex), x or y (its stick, -128 to 127), from that frame on. DUMP names a file to get a line a
// frame: the frame's number, the 6809's PC, S and CC, the VIA's IFR, IER, ACR, PCR, timer 1 and timer 2,
// port A and port B, and the beam's X and Y. SHOTS=n keeps every nth frame's picture too, as
// picture.ppm.<frame>. REPLAY=f saves a state after frame f, and once the run ends loads it into a
// second machine, runs the frames after f again with the same input, and checks each one's picture and
// sound against the first run's (exit 3 if any differs).
#include "vectrex/vectrex.h"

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

static void writePicture(const struct Vx* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", VX_WIDTH, VX_HEIGHT);
	for (int i = 0; i < VX_WIDTH * VX_HEIGHT; i++) {
		uint8_t const g = o->picture[i];
		uint8_t const rgb[3] = { g, g, g };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

struct Input {
	long frame;
	char what[16];
	int n;
	long value;
};

static struct Input* inputs;
static int inputCount;

static void readInputs(const char* path) {
	FILE* const f = fopen(path, "r");
	if (!f) {
		return;
	}
	char what[16], value[32];
	long frame;
	int n;
	while (fscanf(f, "%ld %15s %d %31s", &frame, what, &n, value) == 4) {
		struct Input* const grown = realloc(inputs, sizeof(*inputs) * (size_t) (inputCount + 1));
		if (!grown) {
			break;
		}
		inputs = grown;
		struct Input* const in = &inputs[inputCount++];
		in->frame = frame;
		snprintf(in->what, sizeof(in->what), "%s", what);
		in->n = n;
		in->value = strtol(value, NULL, !strcmp(what, "pad") ? 16 : 10);
	}
	fclose(f);
}

static void applyInputs(struct Vx* o, long frame) {
	for (int i = 0; i < inputCount; i++) {
		const struct Input* const in = &inputs[i];
		if (in->frame != frame || in->n < 0 || in->n > 1) {
			continue;
		}
		long const v = in->value;
		if (!strcmp(in->what, "pad")) {
			o->buttons[in->n] = (uint8_t) (v & 0x0F);
		} else if (!strcmp(in->what, "x") || !strcmp(in->what, "y")) {
			o->stick[in->n][in->what[0] == 'y'] = (int8_t) (v < -128 ? -128 : v > 127 ? 127 : v);
		}
	}
}

static uint32_t soundCrc(const struct Vx* o) {
	return (uint32_t) crc32(0, (const Bytef*) o->samples, (uInt) (o->soundFrames * 4));
}

static struct Vx vx, again;

int main(int argc, char** argv) {
	if (argc < 3 || !getenv("BIOS")) {
		fprintf(stderr, "BIOS=<executive ROM> vxrun <game|-> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t biosSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(getenv("BIOS"), &biosSize);
	uint8_t* const game = strcmp(argv[1], "-") ? readFile(argv[1], &gameSize) : NULL;
	if (!bios || (strcmp(argv[1], "-") && !game) || !vxLoad(&vx, bios, biosSize, game, gameSize)) {
		fprintf(stderr, "bad executive ROM or game\n");
		return 1;
	}
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, game && vxKnows(game, gameSize) ? ", known" : "");
	vxPower(&vx);
	if (getenv("INPUT")) {
		readInputs(getenv("INPUT"));
	}
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 4 ? fopen(argv[4], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	int const frames = atoi(argv[2]);
	long const replayAt = getenv("REPLAY") ? atol(getenv("REPLAY")) : -1;
	uint8_t* state = NULL;
	uint8_t savedButtons[2] = { 0, 0 };
	int8_t savedStick[2][2] = { { 0, 0 }, { 0, 0 } };
	uint32_t* pictureCrcs = calloc((size_t) (frames > 0 ? frames : 1), sizeof(uint32_t));
	uint32_t* soundCrcs = calloc((size_t) (frames > 0 ? frames : 1), sizeof(uint32_t));
	for (int frame = 0; frame < frames; frame++) {
		applyInputs(&vx, frame);
		vxRunFrame(&vx);
		uint32_t const crc = (uint32_t) crc32(0, vx.picture, (uInt) (VX_WIDTH * VX_HEIGHT));
		printf("%d %08lx\n", frame, (unsigned long) crc);
		if (pictureCrcs && soundCrcs) {
			pictureCrcs[frame] = crc;
			soundCrcs[frame] = soundCrc(&vx);
		}
		if (dump) {
			const struct VxMachine* m = &vx.m;
			fprintf(dump, "%d %04x %04x %02x %02x %02x %02x %02x %04x %04x %02x %02x %d %d\n", frame, m->cpu.pc,
				m->cpu.s, m->cpu.cc, m->via.ifr, m->via.ier, m->via.acr, m->via.pcr, m->via.t1, m->via.t2, m->porta,
				m->portb, (int) m->beamX, (int) m->beamY);
		}
		if (sound) {
			fwrite(vx.samples, sizeof(int16_t) * 2, (size_t) vx.soundFrames, sound);
		}
		if (shots > 0 && argc > 3 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[3], frame + 1);
			writePicture(&vx, path);
		}
		if (frame == replayAt) {
			state = malloc(vxStateSize());
			if (state) {
				vxSaveState(&vx, state);
				memcpy(savedButtons, vx.buttons, sizeof savedButtons);
				memcpy(savedStick, vx.stick, sizeof savedStick);
			}
		}
	}
	if (argc > 3) {
		writePicture(&vx, argv[3]);
	}
	int status = 0;
	if (state && pictureCrcs && soundCrcs) {
		// A second machine, from the state alone
		if (!vxLoad(&again, bios, biosSize, game, gameSize)) {
			return 1;
		}
		vxPower(&again);
		again.m.frame = 12345;
		if (!vxLoadState(&again, state, vxStateSize())) {
			fprintf(stderr, "replay: state refused\n");
			return 3;
		}
		memcpy(again.buttons, savedButtons, sizeof savedButtons);
		memcpy(again.stick, savedStick, sizeof savedStick);
		int same = 0;
		for (long frame = replayAt + 1; frame < frames; frame++) {
			applyInputs(&again, frame);
			vxRunFrame(&again);
			uint32_t const crc = (uint32_t) crc32(0, again.picture, (uInt) (VX_WIDTH * VX_HEIGHT));
			if (crc != pictureCrcs[frame] || soundCrc(&again) != soundCrcs[frame]) {
				fprintf(stderr, "replay: frame %ld differs (picture %08lx, not %08lx)\n", frame, (unsigned long) crc,
					(unsigned long) pictureCrcs[frame]);
				status = 3;
				break;
			}
			same++;
		}
		if (!status) {
			fprintf(stderr, "replay: %d frames the same\n", same);
		}
		vxUnload(&again);
	}
	free(state);
	free(pictureCrcs);
	free(soundCrcs);
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	free(inputs);
	free(bios);
	free(game);
	vxUnload(&vx);
	return status;
}
