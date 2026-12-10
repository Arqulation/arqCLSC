/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: clscrun <exec.bin> <grom.bin> <game> <frames> [picture.ppm] [sound.raw]
// Runs an Intellivision game for a number of frames, printing a CRC of each frame's picture, and writes
// the last picture as a PPM and all the sound as raw 16-bit stereo. INPUT names a file of lines
// "frame pad disc keys" (pad 0 left, 1 right, 2 and 3 the ECS's; disc 0-16; keys a hex INTV_KEY_* mask)
// to press from that frame on; pad 4 is the ECS's keyboard, disc a key (INTV_ECS_*) and keys 1 to hold
// it, 0 to let it go. DUMP names a file to get a line a frame: the frame's number, R0 to R7, then the
// RAM at $0100-$01EF and $0200-$035F, each a word in hex. ECS names the ECS's ROM, for games that need
// it, and VOICE the Intellivoice's (its SP0256-012's), to plug it in. LAYOUT gives the cartridge's
// layout in place of the one known for it: its segments in the file's order as address:words (hex),
// address:words/page for switched ROM, then any of ram=address:span:words:bits, ecs, synth, voice,
// jlp=mode:sectors (as tools/intvlayouts.txt has them). CFG names a .cfg to lay a raw dump out by, as
// the Intellicart's .cfg files do. PAL=1 runs the PAL console. TAPE names the ECS's cassette, read first
// if it's there and written at the end; PRINTER a file to get what the ECS's printer prints. SHOTS=n
// keeps every nth frame's picture too, as picture.ppm.<frame>.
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

// The picture as a PPM
static void writePicture(const struct Intv* intv, const char* name) {
	FILE* f = fopen(name, "wb");
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", INTV_WIDTH, INTV_HEIGHT);
		for (int i = 0; i < INTV_WIDTH * INTV_HEIGHT; i++) {
			uint32_t const c = intvColor(intv->picture[i]);
			uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
			fwrite(rgb, 1, 3, f);
		}
		fclose(f);
	}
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
	const char* const given = getenv("LAYOUT");
	if (given) {
		// The file as it is, laid out as given
		memset(&layout, 0, sizeof(layout));
		rom = malloc(gameSize);
		memcpy(rom, game, gameSize);
		romSize = gameSize;
		char words[1024];
		snprintf(words, sizeof(words), "%s", given);
		for (char* item = strtok(words, " "); item; item = strtok(NULL, " ")) {
			unsigned a, b, c, d;
			if (!strcmp(item, "ecs")) {
				layout.ecs = true;
			} else if (!strcmp(item, "synth")) {
				layout.synth = true;
			} else if (!strcmp(item, "voice")) {
				layout.voice = true;
			} else if (sscanf(item, "jlp=%u:%u", &a, &b) == 2) {
				layout.jlp = (uint8_t) a;
				layout.jlpFlash = (uint16_t) b;
			} else if (sscanf(item, "ram=%x:%x:%x:%u", &a, &b, &c, &d) == 4) {
				layout.ramAddress = (uint16_t) a;
				layout.ramSpan = (uint16_t) b;
				layout.ramWords = (uint16_t) c;
				layout.ramBits = (uint8_t) d;
			} else if (layout.segments < INTV_SEGMENTS && sscanf(item, "%x:%x", &a, &b) == 2) {
				const char* const page = strchr(item, '/');
				layout.segment[layout.segments++] = (struct IntvSegment) { (uint16_t) a, (uint16_t) b,
					(uint8_t) (page ? atoi(page + 1) + 1 : 0) };
			}
		}
	} else {
		size_t cfgSize = 0;
		uint8_t* const cfg = getenv("CFG") ? readFile(getenv("CFG"), &cfgSize) : NULL;
		if (getenv("CFG") && !cfg) {
			fprintf(stderr, "clscrun: can't read the .cfg\n");
			return 1;
		}
		bool const laid = cfg ? intvLayoutFromCfg(game, gameSize, (const char*) cfg, cfgSize, &layout, &rom, &romSize)
			: intvLayoutFor(game, gameSize, &layout, &rom, &romSize);
		free(cfg);
		if (!laid) {
			fprintf(stderr, "clscrun: not a cartridge\n");
			return 1;
		}
	}
	fprintf(stderr, "layout:");
	for (int s = 0; s < layout.segments; s++) {
		fprintf(stderr, " %04x:%x", layout.segment[s].address, layout.segment[s].words);
		if (layout.segment[s].page) {
			fprintf(stderr, "/%d", layout.segment[s].page - 1);
		}
	}
	if (layout.ramBits) {
		fprintf(stderr, " ram %04x:%x/%d", layout.ramAddress, layout.ramSpan, layout.ramBits);
	}
	if (layout.ecs) {
		fprintf(stderr, layout.synth ? " ecs synth" : " ecs");
	}
	if (layout.voice) {
		fprintf(stderr, " voice");
	}
	if (layout.jlp) {
		fprintf(stderr, " jlp %d:%d", layout.jlp, layout.jlpFlash);
	}
	if (layout.intellicart) {
		// The Intellicart's attributes, a run of pages at a time
		fprintf(stderr, " intellicart");
		for (unsigned page = 0; page < 256;) {
			unsigned end = page + 1;
			bool const banked = layout.icartBanked >> (page >> 3) & 1;
			while (end < 256 && layout.icartPage[end] == layout.icartPage[page] && (layout.icartBanked >> (end >> 3) & 1) == banked) {
				end++;
			}
			if (layout.icartPage[page] || banked) {
				fprintf(stderr, " %04x-%04x:%s%s%s%s", page * 256, end * 256 - 1, layout.icartPage[page] & INTV_ICART_READ ? "r" : "",
					layout.icartPage[page] & INTV_ICART_WRITE ? "w" : "", layout.icartPage[page] & INTV_ICART_NARROW ? "8" : "",
					banked ? "b" : "");
			}
			page = end;
		}
	}
	fprintf(stderr, "\n");
	size_t ecsSize = 0;
	uint8_t* const ecs = getenv("ECS") ? readFile(getenv("ECS"), &ecsSize) : NULL;
	if (ecs && ecsSize != INTV_ECS_SIZE) {
		fprintf(stderr, "clscrun: the ECS's ROM isn't 24 KiB\n");
		return 1;
	}
	if (layout.ecs && !ecs) {
		fprintf(stderr, "clscrun: this game wants the ECS (ECS names its ROM)\n");
	}
	size_t voiceSize = 0;
	uint8_t* const voice = getenv("VOICE") ? readFile(getenv("VOICE"), &voiceSize) : NULL;
	if (voice && voiceSize != INTV_VOICE_SIZE) {
		fprintf(stderr, "clscrun: the Intellivoice's ROM isn't 2 KiB\n");
		return 1;
	}
	static struct Intv intv;
	intv.pal = getenv("PAL") && getenv("PAL")[0] && strcmp(getenv("PAL"), "0");
	bool const loaded = intvLoad(&intv, exec, grom, rom, romSize, &layout, ecs, voice);
	// The machine keeps its own copies
	free(exec);
	free(grom);
	free(game);
	free(rom);
	free(ecs);
	free(voice);
	if (!loaded) {
		fprintf(stderr, "clscrun: can't load\n");
		return 1;
	}
	const char* const tapeName = getenv("TAPE");
	if (tapeName && intv.tape) {
		size_t tapeSize = 0;
		uint8_t* const tape = readFile(tapeName, &tapeSize);
		if (tape) {
			memcpy(intv.tape, tape, tapeSize < INTV_TAPE_SIZE ? tapeSize : INTV_TAPE_SIZE);
			free(tape);
		}
	}
	FILE* const printer = getenv("PRINTER") ? fopen(getenv("PRINTER"), "wb") : NULL;
	int const frames = atoi(argv[4]);
	FILE* sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	FILE* input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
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
			if (nextPad == 4) {
				uint64_t const bit = 1ull << (nextDisc & 63);
				intv.keyboard = nextKeys ? intv.keyboard | bit : intv.keyboard & ~bit;
			} else {
				intv.pad[nextPad & 3].disc = (uint8_t) nextDisc;
				intv.pad[nextPad & 3].keys = (uint16_t) nextKeys;
			}
			if (fscanf(input, "%d %d %d %x", &nextFrame, &nextPad, &nextDisc, &nextKeys) != 4) {
				nextFrame = -1;
			}
		}
		intvRunFrame(&intv);
		printf("%d %08lx\n", frame, crc32(0, intv.picture, sizeof(intv.picture)));
		if (shots > 0 && argc > 5 && (frame + 1) % shots == 0) {
			char name[4096];
			snprintf(name, sizeof(name), "%s.%d", argv[5], frame + 1);
			writePicture(&intv, name);
		}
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
		if (printer && intv.printoutLength) {
			fwrite(intv.printout, 1, (size_t) intv.printoutLength, printer);
		}
	}
	if (printer) {
		fclose(printer);
	}
	if (tapeName && intv.tape) {
		FILE* const f = fopen(tapeName, "wb");
		if (f) {
			fwrite(intv.tape, 1, INTV_TAPE_SIZE, f);
			fclose(f);
		}
	}
	if (argc > 5) {
		writePicture(&intv, argv[5]);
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
