/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: BIOS=<executive ROM> vxrun <game|-> <frames> [picture.ppm] [sound.raw]
// Runs a Vectrex game (or, with -, the executive's own) for a number of frames, printing a CRC of each
// frame's picture, and writes the last picture as a PPM and all the sound as raw 16-bit stereo (at
// 46,875 Hz). INPUT names a file of lines "frame what n value": what is pad (controller n's VX_BUTTON*
// buttons, hex), x or y (its stick, -128 to 127), pen (the light pen against the screen, 1, or not, 0),
// penx or peny (where, in the picture's pixels), from that frame on. ACCESSORY says what's in the
// second outlet: auto (what the game wants, the default), controller, pen, imager or speech (SPEECH
// names the speech add-on's SP0256-AL2 ROM, 2K, else it's silent); with the imager
// the CRC is of its two eyes' pictures, and the PPM has them side by side. PORT1=pen puts the light pen
// in the first outlet instead of the first controller. FOLLOW=1 follows the beam up
// to each instruction whatever is plugged in (the picture must come out the same). EEPROM names a file
// holding a cartridge EEPROM's 32 bytes, read first if it's there and written at the end. DUMP names a
// file to get a line a frame: the frame's number, the 6809's PC, S and CC, the VIA's IFR, IER, ACR, PCR,
// timer 1 and timer 2, port A and port B, the beam's X and Y, the imager's disc speed (turns a
// second) and angle (of 360), the executive's loop count (its word at $C825, which each pass through
// its refresh wait counts) and the refresh period it sets timer 2 to (cycles, from $C83D): the game's
// own refresh rate, whatever the frame's; then the speech add-on's last allophone and whether it waits
// (its LRQ). SHOTS=n keeps every nth frame's picture too, as
// picture.ppm.<frame>.
// REPLAY=f saves a state after frame f, and once the run ends loads it into a second machine, runs the
// frames after f again with the same input, and checks each one's picture and sound against the first
// run's (exit 3 if any differs). SCALE=n draws the picture n times as large (1 to VX_SCALES), LINE=n and
// GLOW=n set the beam's spot; with RESCALE=n the replay draws at that scale instead, its sound and machine
// checked against the first run's (its pictures, at another size, are only counted as differing).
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
	int const w = o->width, h = o->height, n = w * h;
	fprintf(f, "P6\n%d %d\n255\n", o->eyes ? 2 * w : w, h);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < (o->eyes ? 2 * w : w); x++) {
			uint8_t rgb[3];
			if (o->eyes) {
				// The left eye's picture, then the right's
				int const eye = x >= w, i = y * w + x % w;
				for (int c = 0; c < 3; c++) {
					rgb[c] = o->eyes[(eye * 3 + c) * n + i];
				}
			} else {
				rgb[0] = rgb[1] = rgb[2] = o->picture[y * w + x];
			}
			fwrite(rgb, 1, 3, f);
		}
	}
	fclose(f);
}

static uint32_t pictureCrc(const struct Vx* o) {
	if (o->eyes) {
		return (uint32_t) crc32(0, o->eyes, (uInt) (VX_EYE_PLANES * o->width * o->height));
	}
	return (uint32_t) crc32(0, o->picture, (uInt) (o->width * o->height));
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
		} else if (!strcmp(in->what, "pen")) {
			o->penDown = v != 0;
		} else if (!strcmp(in->what, "penx")) {
			o->penX = (int16_t) (v < 0 ? 0 : v >= VX_WIDTH ? VX_WIDTH - 1 : v);
		} else if (!strcmp(in->what, "peny")) {
			o->penY = (int16_t) (v < 0 ? 0 : v >= VX_HEIGHT ? VX_HEIGHT - 1 : v);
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
	const char* const accessory = getenv("ACCESSORY") ? getenv("ACCESSORY") : "auto";
	unsigned const port2 = !strcmp(accessory, "controller") ? VX_CONTROLLER
		: !strcmp(accessory, "pen") ? VX_LIGHT_PEN : !strcmp(accessory, "imager") ? VX_IMAGER
		: !strcmp(accessory, "speech") ? VX_SPEECH : vxAccessoryFor(game, gameSize);
	uint8_t* speechRom = NULL;
	if (getenv("SPEECH")) {
		size_t size = 0;
		speechRom = readFile(getenv("SPEECH"), &size);
		if (!speechRom || size != VX_SPEECH_ROM) {
			fprintf(stderr, "bad speech ROM\n");
			return 1;
		}
	}
	unsigned const disc = vxDiscFor(game, gameSize);
	if (!vxPlug(&vx, port2, disc)) {
		return 1;
	}
	unsigned const port1 = getenv("PORT1") && !strcmp(getenv("PORT1"), "pen") ? VX_LIGHT_PEN : VX_CONTROLLER;
	vxPlugFirst(&vx, port1);
	vxSetSpeechRom(&vx, speechRom);
	unsigned const scale = getenv("SCALE") ? (unsigned) atoi(getenv("SCALE")) : 1;
	unsigned const rescale = getenv("RESCALE") ? (unsigned) atoi(getenv("RESCALE")) : scale;
	unsigned const lineWidth = getenv("LINE") ? (unsigned) atoi(getenv("LINE")) : 1;
	unsigned const glow = getenv("GLOW") ? (unsigned) atoi(getenv("GLOW")) : 0;
	if (!vxSetScale(&vx, scale)) {
		return 1;
	}
	vxSetSpot(&vx, lineWidth, glow);
	vx.followAlways = getenv("FOLLOW") && atoi(getenv("FOLLOW"));
	static const char* const port2Names[] = { "controller", "light pen", "3D imager", "speech" };
	fprintf(stderr, "cart: %zu bytes%s%s%s; outlets: %s, %s\n", gameSize,
		game && vxKnows(game, gameSize) ? ", known" : "", vx.eepromCart ? ", EEPROM" : "",
		vx.ramCart ? ", RAM" : "", port2Names[vx.port1], port2Names[vx.port2]);
	const char* const eepromPath = getenv("EEPROM");
	if (eepromPath) {
		size_t size = 0;
		uint8_t* const saved = readFile(eepromPath, &size);
		if (saved && size == sizeof vx.m.eeprom) {
			memcpy(vx.m.eeprom, saved, sizeof vx.m.eeprom);
		}
		free(saved);
	}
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
	size_t stateSize = 0;
	uint8_t savedButtons[2] = { 0, 0 };
	int8_t savedStick[2][2] = { { 0, 0 }, { 0, 0 } };
	bool savedPenDown = false;
	int16_t savedPen[2] = { 0, 0 };
	uint32_t* pictureCrcs = calloc((size_t) (frames > 0 ? frames : 1), sizeof(uint32_t));
	uint32_t* soundCrcs = calloc((size_t) (frames > 0 ? frames : 1), sizeof(uint32_t));
	for (int frame = 0; frame < frames; frame++) {
		applyInputs(&vx, frame);
		vxRunFrame(&vx);
		uint32_t const crc = pictureCrc(&vx);
		printf("%d %08lx\n", frame, (unsigned long) crc);
		if (pictureCrcs && soundCrcs) {
			pictureCrcs[frame] = crc;
			soundCrcs[frame] = soundCrc(&vx);
		}
		if (dump) {
			const struct VxMachine* m = &vx.m;
			fprintf(dump, "%d %04x %04x %02x %02x %02x %02x %02x %04x %04x %02x %02x %d %d %.3f %.1f %u %u %u %d\n", frame,
				m->cpu.pc, m->cpu.s, m->cpu.cc, m->via.ifr, m->via.ier, m->via.acr, m->via.pcr, m->via.t1, m->via.t2,
				m->porta, m->portb, (int) m->beamX, (int) m->beamY,
				(double) m->discSpeed * VX_HZ / 18446744073709551616.0,
				(double) m->discAngle * 360.0 / 18446744073709551616.0, (unsigned) (m->ram[0x25] << 8 | m->ram[0x26]),
				(unsigned) (m->ram[0x3E] << 8 | m->ram[0x3D]), m->speech.command, m->speech.loaded);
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
			stateSize = vxStateSize(&vx);
			state = malloc(stateSize);
			if (state) {
				vxSaveState(&vx, state);
				memcpy(savedButtons, vx.buttons, sizeof savedButtons);
				memcpy(savedStick, vx.stick, sizeof savedStick);
				savedPenDown = vx.penDown;
				savedPen[0] = vx.penX;
				savedPen[1] = vx.penY;
			}
		}
	}
	if (argc > 3) {
		writePicture(&vx, argv[3]);
	}
	if (eepromPath && vx.eepromCart) {
		FILE* const f = fopen(eepromPath, "wb");
		if (f) {
			fwrite(vx.m.eeprom, 1, sizeof vx.m.eeprom, f);
			fclose(f);
		}
	}
	int status = 0;
	if (state && pictureCrcs && soundCrcs) {
		// A second machine, from the state alone
		if (!vxLoad(&again, bios, biosSize, game, gameSize) || !vxPlug(&again, port2, disc)) {
			return 1;
		}
		vxPlugFirst(&again, port1);
		vxSetSpeechRom(&again, speechRom);
		if (!vxSetScale(&again, rescale)) {
			return 1;
		}
		vxSetSpot(&again, lineWidth, glow);
		again.followAlways = vx.followAlways;
		vxPower(&again);
		again.m.frame = 12345;
		if (!vxLoadState(&again, state, stateSize)) {
			fprintf(stderr, "replay: state refused\n");
			return 3;
		}
		memcpy(again.buttons, savedButtons, sizeof savedButtons);
		memcpy(again.stick, savedStick, sizeof savedStick);
		again.penDown = savedPenDown;
		again.penX = savedPen[0];
		again.penY = savedPen[1];
		int same = 0, otherPictures = 0;
		for (long frame = replayAt + 1; frame < frames; frame++) {
			applyInputs(&again, frame);
			vxRunFrame(&again);
			uint32_t const crc = pictureCrc(&again);
			if (rescale != scale && soundCrc(&again) == soundCrcs[frame]) {
				otherPictures += crc != pictureCrcs[frame];
			} else if (crc != pictureCrcs[frame] || soundCrc(&again) != soundCrcs[frame]) {
				fprintf(stderr, "replay: frame %ld differs (picture %08lx, not %08lx)\n", frame, (unsigned long) crc,
					(unsigned long) pictureCrcs[frame]);
				status = 3;
				break;
			}
			same++;
		}
		if (!status && rescale != scale) {
			// The machines must have come out the same: their states at one scale
			vxSetScale(&vx, 1);
			vxSetScale(&again, 1);
			size_t const size = vxStateSize(&vx);
			uint8_t* const a = malloc(size);
			uint8_t* const b = malloc(vxStateSize(&again));
			if (a && b && size == vxStateSize(&again)) {
				vxSaveState(&vx, a);
				vxSaveState(&again, b);
				size_t const machine = 8 + sizeof(struct VxMachine);
				fprintf(stderr, "rescaled replay at %ux: sound same, %d pictures differ, machine %s\n", rescale,
					otherPictures, memcmp(a, b, machine) ? "DIFFERS" : "same");
				if (memcmp(a, b, machine)) status = 3;
			}
			free(a);
			free(b);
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
	free(speechRom);
	free(bios);
	free(game);
	vxUnload(&vx);
	return status;
}
