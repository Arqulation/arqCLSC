/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: clscrun <exec.bin> <grom.bin> <game> <frames> [picture.ppm] [sound.raw]
// Runs an Intellivision game for a number of frames, printing a CRC of each frame's picture, and writes
// the last picture as a PPM and all the sound as raw 16-bit stereo. INPUT names a file of lines
// "frame pad disc keys" (pad 0 left, 1 right; disc 0-16; keys a hex INTV_KEY_* mask) to press from that
// frame on. DUMP names a file to get a line a frame: the frame's number, R0 to R7, then the RAM at
// $0100-$01EF and $0200-$035F, each a word in hex.
//
// clsctrace is the same built to trace, for comparing the CPU with MAME's (tools/intvtrace.lua and
// intvtrace.py). TRACE names a file to get a line before each instruction (not the interrupt, nor one
// after SDBD, which MAME steps as one with it): the cycles since reset in decimal, then R0 to R6 and
// the PC in hex; from frame TRACE_FROM (0) to before TRACE_TO (the end). TRACE_INTERRUPTS names a file
// of instruction numbers (as traced, from 0): the interrupt is taken before each and nowhere else, as
// MAME took it. TRACE_INPUTS names a file of lines "instruction pad disc keys" to press the controllers
// before those instructions, as MAME pressed them, and TRACE_FRAMES a file of instruction numbers to
// end each frame before (VBLANK), where MAME's frames ended. It reads the GROM's upper byte as MAME does
// (1s), and like MAME keeps the low 4 bits RSWD takes for GSWD to give back.
#include "intv/intv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#ifdef INTV_TRACE
static FILE* traceFile;
static uint32_t traceFrom, traceTo = UINT32_MAX;
static FILE* traceInterrupts;
static unsigned long long traced, nextInterrupt = ~0ull;
static struct Intv* traceIntv;
static FILE* traceInputs;
static unsigned long long nextInput = ~0ull;
static int nextInputPad, nextInputDisc;
static unsigned nextInputKeys;

static void readTraceInput(void) {
	if (fscanf(traceInputs, "%llu %d %d %x", &nextInput, &nextInputPad, &nextInputDisc, &nextInputKeys) != 4) {
		nextInput = ~0ull;
	}
}

int intvTraceTake(const struct Intv* v) {
	if (!traceInterrupts) {
		return -1;
	}
	if (traced != nextInterrupt || v->m.cpu.sdbd) {
		return 0;
	}
	if (fscanf(traceInterrupts, "%llu", &nextInterrupt) != 1) {
		nextInterrupt = ~0ull;
	}
	return 1;
}

static FILE* traceFrames;
static unsigned long long frameEnd = ~0ull;

int intvTraceFrame(const struct Intv* v) {
	// Past the last of them, frames end as the machine ends them
	if (!traceFrames || frameEnd == ~0ull) {
		return -1;
	}
	if (traced != frameEnd || v->m.cpu.sdbd) {
		return 0;
	}
	if (fscanf(traceFrames, "%llu", &frameEnd) != 1) {
		frameEnd = ~0ull;
	}
	return 1;
}

void INTV_TRACE(const struct Intv* v) {
	const struct IntvMachine* m = &v->m;
	while (traceInputs && !m->cpu.sdbd && traced == nextInput) {
		traceIntv->pad[nextInputPad & 1].disc = (uint8_t) nextInputDisc;
		traceIntv->pad[nextInputPad & 1].keys = (uint16_t) nextInputKeys;
		readTraceInput();
	}
	if (!m->cpu.sdbd) {
		traced++;
	}
	// MAME steps SDBD and the instruction after it as one, so the second isn't traced
	if (traceFile && !m->cpu.sdbd && m->frames >= traceFrom && m->frames < traceTo) {
		const uint16_t* r = m->cpu.r;
		fprintf(traceFile, "%llu %04x %04x %04x %04x %04x %04x %04x %04x\n",
			(unsigned long long) m->frames * INTV_FRAME_CYCLES + (unsigned long long) m->cycle,
			r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
	}
}
#endif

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

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "usage: clscrun exec.bin grom.bin game frames [picture.ppm] [sound.raw]\n");
		return 1;
	}
	size_t execSize, gromSize, gameSize;
	uint8_t* exec = readFile(argv[1], &execSize);
	uint8_t* grom = readFile(argv[2], &gromSize);
	uint8_t* game = readFile(argv[3], &gameSize);
	if (!exec || execSize != INTV_EXEC_SIZE || !grom || gromSize != INTV_GROM_SIZE || !game) {
		fprintf(stderr, "clscrun: can't read the EXEC (8 KiB), GROM (2 KiB) or game\n");
		return 1;
	}
	struct IntvLayout layout;
	uint8_t* rom;
	size_t romSize;
	if (!intvLayoutFor(game, gameSize, &layout, &rom, &romSize)) {
		fprintf(stderr, "clscrun: not a cartridge\n");
		return 1;
	}
	fprintf(stderr, "layout:");
	for (int s = 0; s < layout.segments; s++) {
		fprintf(stderr, " %04x:%x", layout.segment[s].address, layout.segment[s].words);
	}
	if (layout.ramBits) {
		fprintf(stderr, " ram %04x:%x/%d", layout.ramAddress, layout.ramWords, layout.ramBits);
	}
	fprintf(stderr, "\n");
	static struct Intv intv;
	if (!intvLoad(&intv, exec, grom, rom, romSize, &layout)) {
		fprintf(stderr, "clscrun: can't load\n");
		return 1;
	}
	int const frames = atoi(argv[4]);
	FILE* sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	FILE* input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
#ifdef INTV_TRACE
	traceFile = getenv("TRACE") ? fopen(getenv("TRACE"), "w") : NULL;
	traceFrom = getenv("TRACE_FROM") ? (uint32_t) atoi(getenv("TRACE_FROM")) : 0;
	traceTo = getenv("TRACE_TO") ? (uint32_t) atoi(getenv("TRACE_TO")) : UINT32_MAX;
	traceInterrupts = getenv("TRACE_INTERRUPTS") ? fopen(getenv("TRACE_INTERRUPTS"), "r") : NULL;
	traceInputs = getenv("TRACE_INPUTS") ? fopen(getenv("TRACE_INPUTS"), "r") : NULL;
	traceFrames = getenv("TRACE_FRAMES") ? fopen(getenv("TRACE_FRAMES"), "r") : NULL;
	if (traceFrames && fscanf(traceFrames, "%llu", &frameEnd) != 1) {
		frameEnd = ~0ull;
	}
	traceIntv = &intv;
	if (traceInputs) {
		readTraceInput();
	}
	if (traceInterrupts && fscanf(traceInterrupts, "%llu", &nextInterrupt) != 1) {
		nextInterrupt = ~0ull;
	}
#endif
	int nextFrame = -1, nextPad = 0, nextDisc = 0;
	unsigned nextKeys = 0;
	if (input && fscanf(input, "%d %d %d %x", &nextFrame, &nextPad, &nextDisc, &nextKeys) != 4) {
		nextFrame = -1;
	}
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			intv.pad[nextPad & 1].disc = (uint8_t) nextDisc;
			intv.pad[nextPad & 1].keys = (uint16_t) nextKeys;
			if (fscanf(input, "%d %d %d %x", &nextFrame, &nextPad, &nextDisc, &nextKeys) != 4) {
				nextFrame = -1;
			}
		}
		intvRunFrame(&intv);
		printf("%d %08lx\n", frame, crc32(0, intv.picture, sizeof(intv.picture)));
		if (dump) {
			fprintf(dump, "%d", frame);
			for (int r = 0; r < 8; r++) {
				fprintf(dump, " %04x", intv.m.cpu.r[r]);
			}
			for (size_t a = 0; a < sizeof(intv.m.ram8); a++) {
				fprintf(dump, " %04x", intv.m.ram8[a]);
			}
			for (size_t a = 0; a < sizeof(intv.m.ram16) / sizeof(*intv.m.ram16); a++) {
				fprintf(dump, " %04x", intv.m.ram16[a]);
			}
			fprintf(dump, "\n");
		}
		if (sound) {
			fwrite(intv.sound, sizeof(int16_t) * 2, (size_t) intv.soundFrames, sound);
		}
	}
	if (argc > 5) {
		FILE* f = fopen(argv[5], "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", INTV_WIDTH, INTV_HEIGHT);
			for (int i = 0; i < INTV_WIDTH * INTV_HEIGHT; i++) {
				uint32_t const c = intvColor(intv.picture[i]);
				uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
				fwrite(rgb, 1, 3, f);
			}
			fclose(f);
		}
	}
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
#ifdef INTV_TRACE
	if (traceFile) {
		fclose(traceFile);
	}
#endif
	intvUnload(&intv);
	return 0;
}
