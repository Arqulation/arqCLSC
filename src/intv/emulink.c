/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "emulink.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

// Emu-Link: jzIntv's way for a program to call the emulator it runs in, through SIN, an instruction
// the console leaves unused. Written from how jzIntv 20200712's documents and SDK macros describe the
// calls (notes at the end); none of its code is here.
//
// A call: R0 holds $4A5A, R1 the call's number, R2 to R5 its arguments, then SIN. A number with no
// call sets C and R0 to $FFFF; a call clears C when it worked, sets it when it failed (R0 then $FFFF),
// and gives its results in R0 to R5. Asking which emulator this is: R0 $656D and R1 $753F ("emu?"),
// then SIN gives this core's name in R0 and its version in R1, C clear. With R0 holding neither, SIN
// does nothing, as on the console. Calls take no time beyond SIN's own 6 cycles.
//
// The calls here: 0 (a ping: R0 0, C clear), 8 (the controllers) and 10 to 18 (files). The rest
// aren't (see the notes).

// The core's name, "AC" (arqCLSC), and its version, 1.0 (major in the high byte)
enum { LINK_ID = 'A' << 8 | 'C', LINK_VERSION = 0x0100 };

enum { LINK_SIGNATURE = 0x4A5A, LINK_ASK_0 = 0x656D, LINK_ASK_1 = 0x753F };

// --- Files ---
//
// The files are the game's own, kept in the state (struct IntvLink): every call works on them there,
// so run-ahead, rewinding and replays go the same way each time. The frontend fills them from the
// game's folder when the game starts and writes them back there (libretro.c).

// A file's name from the program: up to 31 characters of letters, digits, '-', '_' and '.' (not
// first), then a 0, from address on (not running past $FFFF). False for any other.
static bool readName(struct Intv* v, uint16_t address, char name[INTV_LINK_NAME]) {
	for (unsigned i = 0; i < INTV_LINK_NAME; i++) {
		if (address + i > 0xFFFF) {
			return false;
		}
		uint16_t const w = intvBusRead(v, (uint16_t) (address + i));
		if (!w) {
			name[i] = 0;
			return i > 0;
		}
		bool const ok = (w >= '0' && w <= '9') || (w >= 'A' && w <= 'Z') || (w >= 'a' && w <= 'z') || w == '-' ||
			w == '_' || (w == '.' && i > 0);
		if (!ok) {
			return false;
		}
		name[i] = (char) w;
	}
	return false;
}

// The file with that name (letters in either case the same, as on the folders many players' saves
// are on), or -1
static int findFile(const struct IntvLink* l, const char* name) {
	for (int f = 0; f < INTV_LINK_FILES; f++) {
		if (l->file[f].name[0] && !strcasecmp(l->file[f].name, name)) {
			return f;
		}
	}
	return -1;
}

static bool fileOpen(const struct IntvLink* l, int f) {
	for (int d = 0; d < INTV_LINK_FDS; d++) {
		if (l->fdFile[d] == f + 1) {
			return true;
		}
	}
	return false;
}

// A file with no name and no descriptor is gone: cleared, as a free one always is (a file's bytes past
// its length are always 0, so a write past its end leaves 0s between)
static void dropIfGone(struct IntvLink* l, int f) {
	if (!l->file[f].name[0] && !fileOpen(l, f)) {
		memset(&l->file[f], 0, sizeof(l->file[f]));
	}
}

static void unname(struct IntvLink* l, int f) {
	l->file[f].name[0] = 0;
	dropIfGone(l, f);
}

// The descriptor in R2 if it's open, else -1
static int openFd(const struct Intv* v) {
	uint16_t const d = v->m.cpu.r[2];
	return d < INTV_LINK_FDS && v->link->fdFile[d] ? d : -1;
}

// 10: open the file named at R2 as R3 says (INTV_LINK_O_*: reading, writing or both, and appending,
// creating, only creating, emptying it); its descriptor in R2
static bool linkOpen(struct Intv* v) {
	struct IntvLink* const l = v->link;
	struct Cp1610* const c = &v->m.cpu;
	char name[INTV_LINK_NAME];
	int d = 0;
	while (d < INTV_LINK_FDS && l->fdFile[d]) {
		d++;
	}
	unsigned const flags = c->r[3];
	if (d == INTV_LINK_FDS || !readName(v, c->r[2], name) || (flags & ~0x3Fu) || !(flags & 3)) {
		return false;
	}
	int f = findFile(l, name);
	if (f >= 0 && (flags & INTV_LINK_O_CREATE) && (flags & INTV_LINK_O_EXCLUSIVE)) {
		return false;
	}
	if (f < 0) {
		if (!(flags & INTV_LINK_O_CREATE)) {
			return false;
		}
		for (f = 0; f < INTV_LINK_FILES && (l->file[f].name[0] || fileOpen(l, f)); f++) {
		}
		if (f == INTV_LINK_FILES) {
			return false;
		}
		memset(&l->file[f], 0, sizeof(l->file[f]));
		memcpy(l->file[f].name, name, sizeof(name));
	}
	if ((flags & INTV_LINK_O_TRUNCATE) && (flags & INTV_LINK_O_WRITE)) {
		memset(l->file[f].data, 0, l->file[f].length);
		l->file[f].length = 0;
	}
	l->fdFile[d] = (uint8_t) (f + 1);
	l->fdFlags[d] = (uint8_t) flags;
	l->fdAt[d] = 0;
	c->r[2] = (uint16_t) d;
	return true;
}

// 11: close the descriptor in R2
static bool linkClose(struct Intv* v) {
	int const d = openFd(v);
	if (d < 0) {
		return false;
	}
	int const f = v->link->fdFile[d] - 1;
	v->link->fdFile[d] = 0;
	v->link->fdFlags[d] = 0;
	v->link->fdAt[d] = 0;
	dropIfGone(v->link, f);
	v->linkChanged = true;
	return true;
}

// 12 and 13: read R4 bytes (into the low byte of each word) or words (big-endian, two bytes each) from
// the descriptor in R2 to memory at R3 on, as the CPU writes it; how many in R1. A word cut short by
// the file's end fails, its byte taken.
static bool linkRead(struct Intv* v, bool words) {
	struct Cp1610* const c = &v->m.cpu;
	int const d = openFd(v);
	if (d < 0) {
		return false;
	}
	c->r[1] = 0;
	if (!(v->link->fdFlags[d] & INTV_LINK_O_READ)) {
		return false;
	}
	const struct IntvLinkFile* const file = &v->link->file[v->link->fdFile[d] - 1];
	uint32_t* const at = &v->link->fdAt[d];
	uint16_t const address = c->r[3];
	unsigned done = 0;
	for (unsigned n = c->r[4]; done < n && *at < file->length; done++) {
		uint16_t w = file->data[(*at)++];
		if (words) {
			if (*at >= file->length) {
				c->r[1] = (uint16_t) done;
				return false;
			}
			w = (uint16_t) (w << 8 | file->data[(*at)++]);
		}
		intvBusWrite(v, (uint16_t) (address + done), w);
	}
	c->r[1] = (uint16_t) done;
	return true;
}

// 14 and 15: write R4 bytes (the low byte of each word) or words (big-endian) from memory at R3 on, as
// the CPU reads it, to the descriptor in R2 (at its end if it was opened to append); how many in R1.
// Not past $FFFF, nor past a file's room (INTV_LINK_FILE_SIZE).
static bool linkWrite(struct Intv* v, bool words) {
	struct Cp1610* const c = &v->m.cpu;
	int const d = openFd(v);
	if (d < 0) {
		return false;
	}
	uint16_t const address = c->r[3];
	unsigned const n = c->r[4];
	c->r[1] = 0;
	if (!(v->link->fdFlags[d] & INTV_LINK_O_WRITE) || address + n > 0xFFFF) {
		return false;
	}
	struct IntvLinkFile* const file = &v->link->file[v->link->fdFile[d] - 1];
	uint32_t* const at = &v->link->fdAt[d];
	if (v->link->fdFlags[d] & INTV_LINK_O_APPEND) {
		*at = file->length;
	}
	unsigned const size = words ? 2 : 1;
	for (unsigned done = 0; done < n; done++) {
		if (*at > INTV_LINK_FILE_SIZE - size) {
			c->r[1] = (uint16_t) done;
			return false;
		}
		uint16_t const w = intvBusRead(v, (uint16_t) (address + done));
		if (words) {
			file->data[(*at)++] = (uint8_t) (w >> 8);
		}
		file->data[(*at)++] = (uint8_t) w;
		if (*at > file->length) {
			file->length = *at;
		}
	}
	c->r[1] = (uint16_t) n;
	return true;
}

// 16: move the descriptor in R2 to the signed 32-bit offset R4:R3 from the start, where it is, or the
// end (R5 0, 1 or 2); where it now is in R2:R1
static bool linkSeek(struct Intv* v) {
	struct Cp1610* const c = &v->m.cpu;
	int const d = openFd(v);
	if (d < 0 || c->r[5] > 2) {
		return false;
	}
	int32_t const offset = (int32_t) ((uint32_t) c->r[4] << 16 | c->r[3]);
	int64_t const base = c->r[5] == 0 ? 0 : c->r[5] == 1 ? (int64_t) v->link->fdAt[d] : (int64_t) v->link->file[v->link->fdFile[d] - 1].length;
	int64_t const to = base + offset;
	if (to < 0 || to > INT32_MAX) {
		return false;
	}
	v->link->fdAt[d] = (uint32_t) to;
	c->r[1] = (uint16_t) to;
	c->r[2] = (uint16_t) (to >> 16);
	return true;
}

// 17: remove the file named at R2 (a descriptor that has it open still reads and writes it)
static bool linkRemove(struct Intv* v) {
	char name[INTV_LINK_NAME];
	int f;
	if (!readName(v, v->m.cpu.r[2], name) || (f = findFile(v->link, name)) < 0) {
		return false;
	}
	unname(v->link, f);
	v->linkChanged = true;
	return true;
}

// 18: rename the file named at R2 to the name at R3, in place of any file with that name
static bool linkRename(struct Intv* v) {
	char from[INTV_LINK_NAME], to[INTV_LINK_NAME];
	int f, g;
	if (!readName(v, v->m.cpu.r[2], from) || !readName(v, v->m.cpu.r[3], to) || (f = findFile(v->link, from)) < 0) {
		return false;
	}
	if ((g = findFile(v->link, to)) >= 0 && g != f) {
		unname(v->link, g);
	}
	memcpy(v->link->file[f].name, to, sizeof(to));
	v->linkChanged = true;
	return true;
}

// --- The controllers (call 8) ---
//
// R2 picks what's asked, R3 which controller (low byte: libretro's ports 1 and 2 as 0 and 1) and which
// of its sticks (high byte: 0 left, 1 right):
//   0 how many controllers (2), in R0
//   1 its axes (4), balls (0), hats (1, the D-pad) and buttons (16) in R0 to R3
//   2 the stick's x and y in R1 and R2 (-32768 to 32767, down positive); 3, 4 and 5 their least,
//     most and middle (-32768, 32767, 0)
//   6 x and y as -128 to 128 in R1 and R2, and in R0 the disc's 16 directions it's nearest (0 east,
//     counter-clockwise), or $FFFF near the middle
//   7 the buttons held, bit n libretro's button n, in R1 (R2 0: there are only 16)
//   8 the D-pad as hat 0, in R0's low 4 bits: 0 east, counter-clockwise to 7 south-east, 15 centred

static int scaled(int16_t value) {
	return value > 0 ? value * 128 / 32767 : -(-value * 128 / 32768);
}

// The 16 directions as vectors of length 1000 (y down), for the nearest by their dot products: whole
// numbers, so every machine finds the same one
static const int16_t directions[16][2] = {
	{ 1000, 0 }, { 924, -383 }, { 707, -707 }, { 383, -924 }, { 0, -1000 }, { -383, -924 }, { -707, -707 }, { -924, -383 },
	{ -1000, 0 }, { -924, 383 }, { -707, 707 }, { -383, 924 }, { 0, 1000 }, { 383, 924 }, { 707, 707 }, { 924, 383 },
};
// How far along its direction a stick must be for one: 50 of 128 (about two fifths of the way)
enum { DIRECTION_LEAST = 50 * 1000 };

static bool linkController(struct Intv* v, uint16_t* result) {
	struct Cp1610* const c = &v->m.cpu;
	unsigned const what = c->r[2], pad = c->r[3] & 0xFF, stick = c->r[3] >> 8;
	if (what == 0) {
		*result = 2;
		return true;
	}
	if (what > 8 || pad >= 2 || stick >= 2) {
		return false;
	}
	const struct IntvLinkPad* const p = &v->linkPad[pad];
	int16_t const x = p->stick[stick][0], y = p->stick[stick][1];
	*result = 0;
	switch (what) {
	case 1:
		*result = 4;
		c->r[1] = 0;
		c->r[2] = 1;
		c->r[3] = 16;
		break;
	case 2:
		c->r[1] = (uint16_t) x;
		c->r[2] = (uint16_t) y;
		break;
	case 3:
		c->r[1] = c->r[2] = 0x8000;
		break;
	case 4:
		c->r[1] = c->r[2] = 0x7FFF;
		break;
	case 5:
		c->r[1] = c->r[2] = 0;
		break;
	case 6: {
		int const sx = scaled(x), sy = scaled(y);
		int best = -1, most = DIRECTION_LEAST;
		for (int i = 0; i < 16; i++) {
			int const dot = directions[i][0] * sx + directions[i][1] * sy;
			if (dot > most) {
				most = dot;
				best = i;
			}
		}
		*result = best < 0 ? 0xFFFF : (uint16_t) best;
		c->r[1] = (uint16_t) sx;
		c->r[2] = (uint16_t) sy;
		break;
	}
	case 7:
		c->r[1] = p->buttons;
		c->r[2] = 0;
		break;
	default: {
		// libretro's Up, Down, Left and Right are buttons 4 to 7
		int const dx = (p->buttons >> 7 & 1) - (p->buttons >> 6 & 1), dy = (p->buttons >> 5 & 1) - (p->buttons >> 4 & 1);
		static const uint8_t hat[3][3] = { { 3, 4, 5 }, { 2, 15, 6 }, { 1, 0, 7 } };
		*result = hat[dx + 1][dy + 1];
		break;
	}
	}
	return true;
}

// --- The calls ---

void intvLinkCall(struct Intv* v) {
	struct Cp1610* const c = &v->m.cpu;
	if (c->r[0] == LINK_ASK_0 && c->r[1] == LINK_ASK_1) {
		c->r[0] = LINK_ID;
		c->r[1] = LINK_VERSION;
		c->c = 0;
		return;
	}
	if (c->r[0] != LINK_SIGNATURE) {
		return;
	}
	uint16_t result = 0;
	bool ok;
	switch (c->r[1]) {
	case 0: ok = true; break;
	case 8: ok = linkController(v, &result); break;
	case 10: ok = linkOpen(v); break;
	case 11: ok = linkClose(v); break;
	case 12: ok = linkRead(v, false); break;
	case 13: ok = linkRead(v, true); break;
	case 14: ok = linkWrite(v, false); break;
	case 15: ok = linkWrite(v, true); break;
	case 16: ok = linkSeek(v); break;
	case 17: ok = linkRemove(v); break;
	case 18: ok = linkRename(v); break;
	default: ok = false; break;
	}
	c->r[0] = ok ? result : 0xFFFF;
	c->c = !ok;
}

void intvLinkReset(struct Intv* v) {
	struct IntvLink* const l = v->link;
	if (!l) {
		return;
	}
	memset(l->fdFile, 0, sizeof(l->fdFile));
	memset(l->fdFlags, 0, sizeof(l->fdFlags));
	memset(l->fdAt, 0, sizeof(l->fdAt));
	for (int f = 0; f < INTV_LINK_FILES; f++) {
		dropIfGone(l, f);
	}
}

// A state from a file or a netplay host may hold anything: names end and hold only what a program can
// give, lengths fit, descriptors name files, and bytes past a file's end are 0
void intvLinkLoaded(struct Intv* v) {
	struct IntvLink* const l = v->link;
	if (!l) {
		return;
	}
	for (int f = 0; f < INTV_LINK_FILES; f++) {
		struct IntvLinkFile* const file = &l->file[f];
		file->name[INTV_LINK_NAME - 1] = 0;
		for (int i = 0; file->name[i]; i++) {
			char const ch = file->name[i];
			if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '_' ||
				(ch == '.' && i > 0))) {
				file->name[0] = 0;
				break;
			}
		}
		if (file->length > INTV_LINK_FILE_SIZE) {
			file->length = INTV_LINK_FILE_SIZE;
		}
		memset(file->data + file->length, 0, INTV_LINK_FILE_SIZE - file->length);
	}
	for (int d = 0; d < INTV_LINK_FDS; d++) {
		if (l->fdFile[d] > INTV_LINK_FILES) {
			l->fdFile[d] = 0;
		}
		l->fdFlags[d] &= 0x3F;
	}
	for (int f = 0; f < INTV_LINK_FILES; f++) {
		dropIfGone(l, f);
	}
}

bool intvLinkSet(struct Intv* v, bool on) {
	free(v->link);
	v->link = on ? calloc(1, sizeof(*v->link)) : NULL;
	v->linkChanged = false;
	return v->link || !on;
}

// Whether words (n of them) hold MVII #signature,R0 ($02B8 then the word), or SDBD's form of it ($0001,
// $02B8, then the word's low and high bytes)
static bool loadsSignature(const uint16_t* words, size_t n) {
	for (size_t i = 0; words && i + 1 < n; i++) {
		if ((words[i] & 0x3FF) != 0x2B8) {
			continue;
		}
		uint16_t const w = words[i + 1];
		if (w == LINK_SIGNATURE || w == LINK_ASK_0) {
			return true;
		}
		if (i && (words[i - 1] & 0x3FF) == 0x001 && i + 2 < n) {
			uint16_t const sdbd = (uint16_t) ((words[i + 1] & 0xFF) | (words[i + 2] & 0xFF) << 8);
			if (sdbd == LINK_SIGNATURE || sdbd == LINK_ASK_0) {
				return true;
			}
		}
	}
	return false;
}

bool intvLinkWanted(const struct Intv* v) {
	if (loadsSignature(v->rom, v->rom ? 0x10000 : 0) || loadsSignature(v->icart, v->icart ? 0x10000 : 0) ||
		(v->lto && loadsSignature(v->lto->ram, INTV_LTO_WORDS))) {
		return true;
	}
	for (int r = 0; r < 16; r++) {
		for (int p = 0; p < 16; p++) {
			if (loadsSignature(v->page[r][p], v->page[r][p] ? 0x1000 : 0)) {
				return true;
			}
		}
	}
	return false;
}

// --- Notes ---
//
// 1. Emu-Link as jzIntv 20200712 describes it: the calls through SIN with $4A5A in R0 and the
//    number in R1, C and R0 on failure, and the question of which emulator ($656D, $753F) are from its
//    SDK's examples/macro/emu_link.mac (CC0) and src/cp1600/emu_link.h; the controllers' call from
//    examples/macro/el_joy.mac; the files' calls (their numbers, arguments, open flags, the names
//    allowed, 31 characters at most, 8 descriptors) from examples/macro/el_fileio.mac and
//    src/file/elfi.h, and their behaviour where those don't say (R0 $FFFF rather than an errno on
//    failure, a write's check against $FFFF, a word read cut short failing) from what jzIntv does.
// 2. This core's own choices: the name "AC" and version 1.0 its question answers with (jzIntv answers
//    "JZ"); names matched in either case; up to 8 files of 32 KiB each, kept in the state (jzIntv
//    reaches its host's files directly, any number and size); a file emptied by O_TRUNC only when
//    opened for writing; the controllers as libretro gives them (2 of them, 2 sticks, the D-pad as a
//    hat, 16 buttons), their range fixed rather than learnt as jzIntv learns a real stick's, and the
//    nearest direction without jzIntv's separate press and release thresholds (so a call depends only
//    on the frame's input).
// 3. Left out: call 9, jzIntv's raw events (its own names for its host's keys and buttons, from its
//    event queue: neither is in libretro, and keys there arrive outside the frame, so replays and
//    netplay wouldn't see them the same); and jzIntv's extended CPU instructions, which aren't
//    Emu-Link.
