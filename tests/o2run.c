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
// Chess Module in, naming its NSC800's ROM. CONSOLE=c52 runs the French Videopac C52 (bios its c52.rom),
// and with PLUS, CONSOLE=jopac the Jopac (jopac.bin) and CONSOLE=odyssey3 the Odyssey³ (odyssey3.bin).
// COMPUTER plugs the Home Computer Module in, naming its Z80's ROM (z80_c7420.bin; the game its 8048's
// vp_c7420.bin), with a blank tape in the recorder, or the WAV file TAPE names, and COMPUTER_RAM=32 gives
// it 32K of RAM; TAPE_OUT names a WAV file to get the tape at the end if it was recorded on (TAPE's file
// with the recording written in, in its format, if it can be). STATE=n saves a state before frame n, and after
// the last frame loads it and runs those frames again, saying whether every picture and its sound came
// out the same.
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
		// The Jopac's RGB output
		if (o->console == O2_CONSOLE_JOPAC) {
			uint32_t const c = o2RgbColor(o->picture[i]);
			uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
			fwrite(rgb, 1, 3, f);
		} else {
			fwrite(palette[o->picture[i] & 15], 1, 3, f);
		}
	}
	fclose(f);
}

static struct O2 o2;

// The INPUT file's next line, read ahead
struct Input {
	FILE* f;
	long frame;
	char what[16];
	int n;
	unsigned value;
};

static void readInput(struct Input* in) {
	if (!in->f || fscanf(in->f, "%ld %15s %d %x", &in->frame, in->what, &in->n, &in->value) != 4) {
		in->frame = -1;
	}
}

// The lines for a frame, pressed
static void applyInput(struct Input* in, int frame) {
	while (in->frame == frame) {
		if (!strcmp(in->what, "joy")) {
			o2.joy[in->n & 1] = (uint8_t) in->value;
		} else if (!strcmp(in->what, "key") && in->n >= 0 && in->n < O2_KEYS) {
			uint8_t const bit = (uint8_t) (1 << (in->n & 7));
			o2.keys[in->n >> 3] = in->value ? o2.keys[in->n >> 3] | bit : o2.keys[in->n >> 3] & (uint8_t) ~bit;
		}
		readInput(in);
	}
}

static uint32_t pictureCrc(void) {
	return (uint32_t) crc32(0, o2.picture, sizeof(o2.picture));
}

static uint32_t soundCrc(void) {
	return (uint32_t) crc32(0, (const uint8_t*) o2.sound, (uInt) ((size_t) o2.soundFrames * 2 * sizeof(int16_t)));
}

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
	const char* const console = getenv("CONSOLE") ? getenv("CONSOLE") : "";
	if (!strcmp(console, "c52")) {
		o2.console = O2_CONSOLE_C52;
		o2.pal = true;
	} else if (!strcmp(console, "jopac")) {
		o2.console = O2_CONSOLE_JOPAC;
	} else if (!strcmp(console, "odyssey3")) {
		o2.console = O2_CONSOLE_ODYSSEY3;
	}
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
		fprintf(stderr, "videopac+ (%s)%s\n", o2.console == O2_CONSOLE_JOPAC ? "jopac" : o2.console == O2_CONSOLE_ODYSSEY3 ?
			"odyssey3" : "g7400", o2.bPin ? ", B pin" : "");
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
	// The Home Computer Module: COMPUTER names its Z80's 16K, TAPE a WAV file for its recorder
	if (getenv("COMPUTER")) {
		size_t romSize = 0, tapeSize = 0;
		uint8_t* const rom = readFile(getenv("COMPUTER"), &romSize);
		uint8_t* const tape = getenv("TAPE") ? readFile(getenv("TAPE"), &tapeSize) : NULL;
		bool const plugged = rom && romSize == 0x4000 && o2PlugComputer(&o2, rom) &&
			(!getenv("COMPUTER_RAM") || atoi(getenv("COMPUTER_RAM")) != 32 || o2ComputerRam32(&o2));
		bool const taped = plugged && o2TapeInsert(&o2, tape, tapeSize);
		fprintf(stderr, "computer module: %s, %s\n", plugged ? "plugged in" : "not plugged in",
			!taped ? "no tape" : tape ? "the tape in" : "a blank tape in");
		free(rom);
		free(tape);
	}
	fprintf(stderr, "cart: %zu bytes%s\n", gameSize, o2.pal ? " pal" : "");
	o2Power(&o2);
	struct Input input = { getenv("INPUT") ? fopen(getenv("INPUT"), "r") : NULL, -1, { 0 }, 0, 0 };
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "w") : NULL;
	FILE* const sound = argc > 6 ? fopen(argv[6], "wb") : NULL;
	int const shots = getenv("SHOTS") ? atoi(getenv("SHOTS")) : 0;
	readInput(&input);
	int const frames = atoi(argv[4]);
	int const stateFrame = getenv("STATE") ? atoi(getenv("STATE")) : -1;
	uint8_t* state = NULL;
	uint8_t stateJoy[sizeof(o2.joy)], stateKeys[sizeof(o2.keys)];
	struct Input stateInput = input;
	long stateAt = 0;
	uint32_t* const crcs = frames > 0 && stateFrame >= 0 ? calloc((size_t) frames * 2, sizeof(*crcs)) : NULL;
	for (int frame = 0; frame < frames; frame++) {
		applyInput(&input, frame);
		if (frame == stateFrame) {
			state = malloc(o2StateSize(&o2));
			if (state) {
				o2SaveState(&o2, state);
			}
			memcpy(stateJoy, o2.joy, sizeof(stateJoy));
			memcpy(stateKeys, o2.keys, sizeof(stateKeys));
			stateInput = input;
			stateAt = input.f ? ftell(input.f) : 0;
		}
		o2RunFrame(&o2);
		uint32_t const picture = pictureCrc();
		printf("%d %08x\n", frame, picture);
		if (crcs) {
			crcs[2 * frame] = picture;
			crcs[2 * frame + 1] = soundCrc();
		}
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
	int status = 0;
	if (state && crcs) {
		// The state put back, through a copy so that what's loaded is only what was saved
		size_t const size = o2StateSize(&o2);
		uint8_t* const copy = malloc(size);
		bool ok = copy != NULL;
		if (ok) {
			memcpy(copy, state, size);
			memset(&o2.m, 0x5A, sizeof(o2.m));
			memset(&o2.computer, 0x5A, sizeof(o2.computer));
			if (o2.computerHigh) {
				memset(o2.computerHigh, 0x5A, 0x4000);
			}
			ok = o2LoadState(&o2, copy, size);
		}
		int differ = 0;
		if (ok) {
			memcpy(o2.joy, stateJoy, sizeof(stateJoy));
			memcpy(o2.keys, stateKeys, sizeof(stateKeys));
			input = stateInput;
			if (input.f) {
				fseek(input.f, stateAt, SEEK_SET);
			}
			for (int frame = stateFrame; frame < frames; frame++) {
				if (frame > stateFrame) {
					applyInput(&input, frame);
				}
				o2RunFrame(&o2);
				if (pictureCrc() != crcs[2 * frame] || soundCrc() != crcs[2 * frame + 1]) {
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
	if (getenv("TAPE_OUT") && o2.tape.changed) {
		size_t size = 0, tapeSize = 0;
		uint8_t* const tape = getenv("TAPE") ? readFile(getenv("TAPE"), &tapeSize) : NULL;
		uint8_t* wav = tape ? o2TapeRecorded(&o2, tape, tapeSize, &size) : NULL;
		if (tape) {
			fprintf(stderr, "tape: %s\n", wav ? "written into its file" : "its file can't take it: the core's own WAV");
		}
		wav = wav ? wav : o2TapeWav(&o2, &size);
		free(tape);
		FILE* const f = wav ? fopen(getenv("TAPE_OUT"), "wb") : NULL;
		if (f) {
			fwrite(wav, 1, size, f);
			fclose(f);
		}
		free(wav);
		fprintf(stderr, "tape: %u samples at %u a second\n", o2.tape.length, o2.tape.rate);
	}
	if (sound) {
		fclose(sound);
	}
	if (dump) {
		fclose(dump);
	}
	if (input.f) {
		fclose(input.f);
	}
	o2Unload(&o2);
	return status;
}
