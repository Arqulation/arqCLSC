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
// if it's there and written at the end; PRINTER a file to get what the ECS's (or the Keyboard
// Component's) printer prints. An EXEC of 8.5 KiB is the Intellivision II's, of 16 KiB the
// TutorVision's (with its WBEXEC); GRAM=128 or 256 gives GRAM that many cards. SHOTS=n keeps every
// nth frame's picture too, as picture.ppm.<frame>.
// STATE=n saves a state before frame n, and after the last frame loads it and runs those frames again,
// saying whether every picture and its sound came out the same.
//
// KC names a folder of the Keyboard Component's ROMs, as MAME's intvkbd.zip names them, to put the
// console in it: the game is then the cartridge in its slot, or, if it's a cartridge for the Keyboard
// Component's 6502 (its BASIC), that, with none in the console's slot. Its pictures are twice as wide;
// pad 5 is its keyboard, disc a key (INTV_KC_*) and keys 1 to hold it, 0 to let it go; and at the end
// its text is written out, a row a line, as KCTEXT names (and every KCTEXTS frames as well, if given,
// each after a line with the frame's number). KCTAPE names its cassette (kc.c's format): read first if
// it's there (a blank one if not), and written at the end or when the Keyboard Component ejects it; or
// a WAV file for its audio tracks alone, the tape then written to its name with .kct after it.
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
#include "intv/kc.h"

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
	int const width = intv->kc ? INTV_KC_WIDTH : INTV_WIDTH;
	const uint8_t* const picture = intv->kc ? intv->kcPicture : intv->picture;
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", width, INTV_HEIGHT);
		for (int i = 0; i < width * INTV_HEIGHT; i++) {
			uint32_t const c = intv->pal ? intvPalColor(picture[i]) : intvColor(picture[i]);
			uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
			fwrite(rgb, 1, 3, f);
		}
		fclose(f);
	}
}

static unsigned long pictureCrc(const struct Intv* intv) {
	return intv->kc ? crc32(0, intv->kcPicture, INTV_KC_WIDTH * INTV_HEIGHT) : crc32(0, intv->picture, sizeof(intv->picture));
}

// The Keyboard Component's ROMs from a folder, in one block as intvLoadKc takes them
static uint8_t* readKc(const char* folder) {
	static const struct {
		const char* name;
		size_t at, size, step;
	} pieces[] = {
		{ "024.u60", 0, 0x1000, 1 }, { "4d72.u62", 0x1000, 0x800, 2 }, { "4d71.u63", 0x1001, 0x800, 2 },
		{ "0104.u20", 0x2000, 0x1000, 1 }, { "cpu2d.u21", 0x3000, 0x1000, 1 }, { "4c52.u34", 0x4000, 0x800, 1 },
	};
	uint8_t* const roms = malloc(INTV_KC_ROM_SIZE);
	for (size_t k = 0; roms && k < sizeof(pieces) / sizeof(*pieces); k++) {
		char path[4096];
		snprintf(path, sizeof(path), "%s/%s", folder, pieces[k].name);
		size_t size = 0;
		uint8_t* const piece = readFile(path, &size);
		if (!piece || size != pieces[k].size) {
			fprintf(stderr, "clscrun: the Keyboard Component's %s isn't there or isn't %zu bytes\n", pieces[k].name, pieces[k].size);
			free(piece);
			free(roms);
			return NULL;
		}
		for (size_t i = 0; i < size; i++) {
			roms[pieces[k].at + i * pieces[k].step] = piece[i];
		}
		free(piece);
	}
	return roms;
}

// An input from INPUT: from a frame on, a pad's disc and keys, or a keyboard's key held or let go
struct Event {
	int frame, pad, disc;
	unsigned keys;
};

static void applyEvent(struct Intv* intv, const struct Event* e) {
	if (e->pad == 4) {
		uint64_t const bit = 1ull << (e->disc & 63);
		intv->keyboard = e->keys ? intv->keyboard | bit : intv->keyboard & ~bit;
	} else if (e->pad == 5) {
		unsigned const key = (unsigned) e->disc % (INTV_KC_LINES * 8);
		uint8_t const bit = (uint8_t) (1u << (key & 7));
		intv->kcKeys[key >> 3] = (uint8_t) (e->keys ? intv->kcKeys[key >> 3] | bit : intv->kcKeys[key >> 3] & ~bit);
	} else {
		intv->pad[e->pad & 3].disc = (uint8_t) e->disc;
		intv->pad[e->pad & 3].keys = (uint16_t) e->keys;
	}
}

// The Keyboard Component's text as shown, a row a line from the top: the characters below $20 and from
// $7F as dots
static void writeKcText(FILE* text, const struct Intv* intv) {
	const struct IntvKcState* const k = &intv->kc->s;
	unsigned const rows = (k->crtc[3] & 0x3Fu) + 1;
	for (unsigned y = 0; y < 24; y++) {
		for (unsigned x = 0; x < 40; x++) {
			uint8_t const c = k->text[(((k->top + y) % rows) * 64 + x) & 0x7FF];
			fputc(c >= 0x20 && c < 0x7F ? c : '.', text);
		}
		fputc('\n', text);
	}
	fprintf(text, "text %s, cursor %u,%u, top %u, 6502 at %04x\n", k->textOn ? "on" : "off", k->crtc[7], k->crtc[8], k->top,
		k->cpu.pc);
}

// (a WAV file, the audio tracks alone, kept: the tape goes to its name with .kct after it)
static void writeKcTape(const char* name, const struct Intv* intv) {
	size_t size = 0;
	uint8_t* const tape = intvKcTapeFile(intv, &size);
	size_t const length = strlen(name);
	char kct[4096];
	bool const wav = length >= 4 && (!strcmp(name + length - 4, ".wav") || !strcmp(name + length - 4, ".WAV"));
	snprintf(kct, sizeof(kct), "%s%s", name, wav ? ".kct" : "");
	FILE* const f = tape ? fopen(kct, "wb") : NULL;
	if (f) {
		fwrite(tape, 1, size, f);
		fclose(f);
	}
	free(tape);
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
	if (!exec || (execSize != INTV_EXEC_SIZE && execSize != INTV_EXEC2_SIZE && execSize != INTV_TUTOR_EXEC_SIZE) || !grom ||
		gromSize != INTV_GROM_SIZE || !game) {
		fprintf(stderr, "clscrun: can't read the EXEC (8 KiB; the Intellivision II's 8.5, the TutorVision's 16), GROM (2 KiB) or game\n");
		return 1;
	}
	// The Intellivision II's EXEC either way round (MAME's little-endian)
	unsigned high = 0;
	for (size_t i = 0; execSize == INTV_EXEC2_SIZE && i < execSize; i += 2) {
		high |= exec[i + 1] & 0xFCu;
	}
	for (size_t i = 0; execSize == INTV_EXEC2_SIZE && !high && i < execSize; i += 2) {
		uint8_t const b = exec[i];
		exec[i] = exec[i + 1];
		exec[i + 1] = b;
	}
	struct IntvLayout layout;
	uint8_t* rom;
	size_t romSize;
	const char* const given = getenv("LAYOUT");
	uint8_t* const kcRoms = getenv("KC") ? readKc(getenv("KC")) : NULL;
	if (getenv("KC") && !kcRoms) {
		return 1;
	}
	bool const kcCart = kcRoms && intvKcCartridge(game, gameSize);
	if (kcCart) {
		// Nothing in the console's slot
		memset(&layout, 0, sizeof(layout));
		rom = NULL;
		romSize = 0;
	} else if (given) {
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
	intv.console = execSize == INTV_EXEC2_SIZE ? INTV_CONSOLE_INTV2 : execSize == INTV_TUTOR_EXEC_SIZE ? INTV_CONSOLE_TUTOR : INTV_CONSOLE_INTV;
	intv.gramCards = (uint16_t) (getenv("GRAM") ? atoi(getenv("GRAM")) : 64);
	bool const loaded = intvLoad(&intv, exec, grom, rom, romSize, &layout, kcRoms ? NULL : ecs, voice) &&
		(!kcRoms || intvLoadKc(&intv, kcRoms, kcCart ? game : NULL, kcCart ? gameSize : 0));
	free(kcRoms);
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
	const char* const kcTapeName = getenv("KCTAPE");
	if (kcTapeName && intv.kc) {
		size_t tapeSize = 0;
		uint8_t* const tape = readFile(kcTapeName, &tapeSize);
		if (!intvKcTapeInsert(&intv, tape, tapeSize)) {
			fprintf(stderr, "clscrun: %s isn't a Keyboard Component tape\n", kcTapeName);
			return 1;
		}
		free(tape);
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
	int const textEvery = getenv("KCTEXTS") ? atoi(getenv("KCTEXTS")) : 0;
	FILE* const texts = textEvery > 0 && getenv("KCTEXT") && intv.kc ? fopen(getenv("KCTEXT"), "w") : NULL;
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
	struct Event* events = NULL;
	size_t eventCount = 0, eventRoom = 0;
	for (struct Event e; input && fscanf(input, "%d %d %d %x", &e.frame, &e.pad, &e.disc, &e.keys) == 4;) {
		if (eventCount == eventRoom) {
			eventRoom = eventRoom ? eventRoom * 2 : 64;
			struct Event* const more = realloc(events, eventRoom * sizeof(*events));
			if (!more) {
				break;
			}
			events = more;
		}
		events[eventCount++] = e;
	}
	if (input) {
		fclose(input);
	}
	int const stateFrame = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	uint8_t* state = NULL;
	struct Intv stateInputs;
	size_t stateEvent = 0;
	uint32_t* const crcs = frames > 0 && stateFrame >= 0 ? calloc((size_t) frames * 2, sizeof(*crcs)) : NULL;
	size_t next = 0;
	for (int frame = 0; frame < frames; frame++) {
		// Inputs in the file's order, each from its frame on (one for a frame already run stops the rest)
		while (next < eventCount && events[next].frame == frame) {
			applyEvent(&intv, &events[next++]);
		}
		if (frame == stateFrame) {
			state = malloc(intvStateSize(&intv));
			if (state) {
				intvSave(&intv, state);
			}
			memcpy(stateInputs.pad, intv.pad, sizeof(intv.pad));
			stateInputs.keyboard = intv.keyboard;
			memcpy(stateInputs.kcKeys, intv.kcKeys, sizeof(intv.kcKeys));
			stateEvent = next;
		}
		intvRunFrame(&intv);
		unsigned long const crc = pictureCrc(&intv);
		printf("%d %08lx\n", frame, crc);
		if (crcs) {
			crcs[2 * frame] = (uint32_t) crc;
			crcs[2 * frame + 1] = (uint32_t) crc32(0, (const uint8_t*) intv.sound, (unsigned) intv.soundFrames * 4u);
		}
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
		if (texts && (frame + 1) % textEvery == 0) {
			fprintf(texts, "frame %d\n", frame + 1);
			writeKcText(texts, &intv);
		}
		if (kcTapeName && intvKcTapeEjected(&intv)) {
			writeKcTape(kcTapeName, &intv);
			intvKcTapeEject(&intv);
			printf("%d cassette ejected\n", frame);
		}
		if (printer && intv.printoutLength) {
			fwrite(intv.printout, 1, (size_t) intv.printoutLength, printer);
		}
	}
	if (printer) {
		fclose(printer);
	}
	int status = 0;
	if (state && crcs) {
		if (!intvLoadState(&intv, state, intvStateSize(&intv))) {
			printf("state: didn't load\n");
			status = 1;
		} else {
			memcpy(intv.pad, stateInputs.pad, sizeof(intv.pad));
			intv.keyboard = stateInputs.keyboard;
			memcpy(intv.kcKeys, stateInputs.kcKeys, sizeof(intv.kcKeys));
			next = stateEvent;
			int differ = 0;
			for (int frame = stateFrame; frame < frames; frame++) {
				while (next < eventCount && events[next].frame == frame) {
					applyEvent(&intv, &events[next++]);
				}
				intvRunFrame(&intv);
				if ((uint32_t) pictureCrc(&intv) != crcs[2 * frame] ||
					(uint32_t) crc32(0, (const uint8_t*) intv.sound, (unsigned) intv.soundFrames * 4u) != crcs[2 * frame + 1]) {
					differ++;
				}
			}
			printf("state: %d of %d frames differ\n", differ, frames - stateFrame);
			status = differ != 0;
		}
	}
	free(state);
	free(crcs);
	free(events);
	const char* const textName = getenv("KCTEXT");
	FILE* const text = textName && intv.kc ? (texts ? texts : fopen(textName, "w")) : NULL;
	if (text) {
		writeKcText(text, &intv);
		fclose(text);
	}
	if (kcTapeName && intv.kc && intv.kc->tape) {
		writeKcTape(kcTapeName, &intv);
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
	return status;
}
