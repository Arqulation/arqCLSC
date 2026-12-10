/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: o2run <bios> <charset> <game> <frames> [picture.ppm] [sound.raw]
// Runs an Odyssey² game for a number of frames, printing a CRC of each frame's picture, and writes the
// last picture as a PPM and all the sound as raw 16-bit stereo. bios is the 8048's 1K (o2rom.bin),
// charset the 8244's 512 bytes (charset_i8244.bin in MAME's i8244.zip). INPUT names a file of lines
// "frame what n value" pressed from that frame on: what "joy" (n 0 or 1, the one P20-P22 = 0 picks
// first; value the O2_* bits in hex) or "key" (n an O2_KEY_*, value 1 held or 0). PAL=1 runs the
// Videopac (8245). DUMP names a file to get a line a frame: the frame's number, the 8048's PC, A, PSW and
// P1, its 64 bytes of RAM, then the 8244's 256 registers. SHOTS=n keeps every nth frame's picture too, as
// picture.ppm.<frame>. VOICE and VOICE_ROM plug The Voice in (its SP0256B-019's 2K and its 16K speech
// ROM, sp0256b-019.bin and spr128-003.bin in MAME's voice.zip); VOICE_EXTRA adds a game's own speech ROM.
// PLUS runs the Videopac+ (bios its g7400.bin), naming the EF9340/41's character set. CHESS plugs the
// Chess Module in, naming its NSC800's ROM.
#include "o2/o2.h"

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

// The colours MAME gives the Odyssey² (measured from a Videopac's picture), by the 8244's colour number
static const uint8_t palette[16][3] = {
	{ 0x00, 0x00, 0x00 }, { 0x79, 0x00, 0x00 }, { 0x00, 0x6D, 0x07 }, { 0x77, 0x67, 0x0B },
	{ 0x1A, 0x37, 0xBE }, { 0x94, 0x30, 0x9F }, { 0x2A, 0xAA, 0xBE }, { 0xCE, 0xCE, 0xCE },
	{ 0x67, 0x67, 0x67 }, { 0xC7, 0x51, 0x51 }, { 0x56, 0xC4, 0x69 }, { 0xC6, 0xB8, 0x6A },
	{ 0x5C, 0x80, 0xF6 }, { 0xDC, 0x84, 0xE8 }, { 0x77, 0xE6, 0xEB }, { 0xFF, 0xFF, 0xFF },
};

static void writePicture(const struct O2* o, const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", O2_WIDTH, O2_HEIGHT);
	for (int i = 0; i < O2_WIDTH * O2_HEIGHT; i++) {
		fwrite(palette[o->picture[i] & 15], 1, 3, f);
	}
	fclose(f);
}

static struct O2 o2;

int main(int argc, char** argv) {
	if (argc < 5) {
		fprintf(stderr, "o2run <bios> <charset> <game> <frames> [picture.ppm] [sound.raw]\n");
		return 2;
	}
	size_t biosSize = 0, charsetSize = 0, gameSize = 0;
	uint8_t* const bios = readFile(argv[1], &biosSize);
	uint8_t* const charset = readFile(argv[2], &charsetSize);
	uint8_t* const game = readFile(argv[3], &gameSize);
	if (!bios || biosSize != 0x400 || !charset || charsetSize != 0x200 || !game) {
		fprintf(stderr, "bad BIOS, character set or game\n");
		free(bios);
		free(charset);
		free(game);
		return 1;
	}
	memcpy(o2.bios, bios, sizeof(o2.bios));
	memcpy(o2.charset, charset, sizeof(o2.charset));
	free(bios);
	free(charset);
	o2.pal = getenv("PAL") && getenv("PAL")[0] && strcmp(getenv("PAL"), "0");
	bool const loaded = o2Load(&o2, game, gameSize);
	// The Chess Module: CHESS names its NSC800's 8K (z80_c7010.bin in MAME's chess.zip)
	if (loaded && getenv("CHESS")) {
		size_t chessSize = 0;
		uint8_t* const chessRom = readFile(getenv("CHESS"), &chessSize);
		bool const plugged = chessRom && chessSize == 0x2000 && o2PlugChess(&o2, chessRom);
		fprintf(stderr, "chess module: %s\n", plugged ? "plugged in" : "not plugged in");
		free(chessRom);
	}
	// The Videopac+: PLUS names the EF9340/41's character set (charset_ef9340_1.rom in MAME's
	// ef9340_1.zip), bios being its BIOS; the B pin is set for the games MAME's list sets it for
	if (loaded && getenv("PLUS")) {
		size_t plusSize = 0;
		uint8_t* const plusCharset = readFile(getenv("PLUS"), &plusSize);
		if (!plusCharset || plusSize != 0xA00) {
			fprintf(stderr, "can't read the EF9340/41's character set\n");
			return 1;
		}
		o2PlugPlus(&o2, plusCharset, o2ForPlus(game, gameSize));
		fprintf(stderr, "videopac+%s\n", o2.bPin ? ", B pin" : "");
		free(plusCharset);
	}
	free(game);
	if (!loaded) {
		fprintf(stderr, "can't load the game\n");
		return 1;
	}
	// The Voice: VOICE names the SP0256B-019's 2K, VOICE_ROM the module's 16K, VOICE_EXTRA a game's own
	if (getenv("VOICE") && getenv("VOICE_ROM")) {
		size_t chipSize = 0, romSize = 0, extraSize = 0;
		uint8_t* const chip = readFile(getenv("VOICE"), &chipSize);
		uint8_t* const rom = readFile(getenv("VOICE_ROM"), &romSize);
		uint8_t* const extra = getenv("VOICE_EXTRA") ? readFile(getenv("VOICE_EXTRA"), &extraSize) : NULL;
		bool const plugged = chip && chipSize == 0x800 && rom && romSize == 0x4000 && o2PlugVoice(&o2, chip, rom, extra, extraSize);
		fprintf(stderr, "the voice: %s\n", plugged ? "plugged in" : "not plugged in");
		free(chip);
		free(rom);
		free(extra);
	}
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, o2.pal ? " pal" : "");
	o2Power(&o2);
	FILE* const input = getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL;
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	long nextFrame = -1;
	char what[16] = { 0 };
	int n = 0;
	unsigned value = 0;
	if (input && fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
		nextFrame = -1;
	}
	int const frames = atoi(argv[4]);
	for (int frame = 0; frame < frames; frame++) {
		while (nextFrame == frame) {
			if (!strcmp(what, "joy")) {
				o2.joy[n & 1] = (uint8_t) value;
			} else if (!strcmp(what, "key") && n >= 0 && n < O2_KEYS) {
				uint8_t const bit = (uint8_t) (1 << (n & 7));
				o2.keys[n >> 3] = value ? o2.keys[n >> 3] | bit : o2.keys[n >> 3] & (uint8_t) ~bit;
			}
			if (fscanf(input, "%ld %15s %d %x", &nextFrame, what, &n, &value) != 4) {
				nextFrame = -1;
			}
		}
		o2RunFrame(&o2);
		printf("%d %08lx\n", frame, crc32(0, o2.picture, sizeof(o2.picture)));
		if (dump) {
			const struct Mcs48* c = &o2.m.cpu;
			fprintf(dump, "%d %03x %02x %02x %02x", frame, c->pc, c->a, c->psw, c->p1);
			for (int i = 0; i < 64; i++) {
				fprintf(dump, " %02x", c->ram[i]);
			}
			for (int i = 0; i < 256; i++) {
				fprintf(dump, " %02x", o2.m.vdc.reg[i]);
			}
			fputc('\n', dump);
		}
		if (sound) {
			fwrite(o2.sound, sizeof(int16_t) * 2, (size_t) o2.soundFrames, sound);
		}
		if (shots > 0 && argc > 5 && (frame + 1) % shots == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s.%d", argv[5], frame + 1);
			writePicture(&o2, path);
		}
	}
	if (argc > 5) {
		writePicture(&o2, argv[5]);
	}
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	if (input) {
		fclose(input);
	}
	o2Unload(&o2);
	return 0;
}
