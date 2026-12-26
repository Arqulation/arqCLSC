/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "wavtape/wavtape.h"

#include <stdlib.h>
#include <string.h>

// A tape: as long as 20 minutes at its rate; a blank one's rate; a recorded level (of 127)
enum { TAPE_MINUTES = 20, BLANK_RATE = 44100, RECORDED = 100 };

static uint16_t le16(const uint8_t* p) {
	return (uint16_t) (p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t* p) {
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

uint64_t wavTapeMost(const struct WavTape* t) {
	return (uint64_t) TAPE_MINUTES * 60 * t->rate;
}

bool wavTapeRecord(struct WavTape* t, uint64_t from, uint64_t to, bool high) {
	if (to > wavTapeMost(t)) to = wavTapeMost(t);
	if (to <= from) return true;
	if (to > t->capacity || !t->marks) {
		uint64_t more = (uint64_t) t->capacity * 2;
		if (more < to) more = to + t->rate;
		if (more > wavTapeMost(t)) more = wavTapeMost(t);
		if (more < t->capacity) more = t->capacity;
		int8_t* const grown = realloc(t->samples, (size_t) more ? (size_t) more : 1);
		if (!grown) return false;
		t->samples = grown;
		uint8_t* const marks = realloc(t->marks, (size_t) (more + 7) / 8 + 1);
		if (!marks) return false;
		size_t const had = t->marks ? (size_t) (t->capacity + 7) / 8 + 1 : 0;
		memset(marks + had, 0, (size_t) (more + 7) / 8 + 1 - had);
		t->marks = marks;
		t->capacity = (uint32_t) more;
	}
	for (uint64_t i = t->length; i < from; i++) {
		t->samples[i] = 0;
	}
	for (uint64_t i = from; i < to; i++) {
		t->samples[i] = high ? RECORDED : -RECORDED;
	}
	// What's been recorded on (and the silence between the tape's end and a recording past it)
	uint32_t const first = from < t->length ? (uint32_t) from : t->length;
	for (uint32_t i = first; i < to; i++) {
		t->marks[i >> 3] |= (uint8_t) (1 << (i & 7));
	}
	t->changedFrom = t->changed && t->changedFrom < first ? t->changedFrom : first;
	t->changedTo = t->changed && t->changedTo > to ? t->changedTo : (uint32_t) to;
	if (to > t->length) t->length = (uint32_t) to;
	t->changed = true;
	return true;
}

// A RIFF WAVE file's fmt chunk (PCM, or the extensible form of it; 8 or 16 bits) and its data chunk:
// where the data starts, its length and how much of it the file holds
struct Wav {
	unsigned channels, bits;
	uint32_t rate;
	size_t data, length, held;
};

static bool readWav(const uint8_t* wav, size_t size, struct Wav* w) {
	memset(w, 0, sizeof *w);
	if (!wav || size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) return false;
	unsigned format = 0;
	bool found = false;
	for (size_t at = 12; at + 8 <= size;) {
		uint32_t const length = le32(wav + at + 4);
		size_t const room = size - at - 8 < length ? size - at - 8 : length;
		if (!memcmp(wav + at, "fmt ", 4) && room >= 16) {
			format = le16(wav + at + 8);
			w->channels = le16(wav + at + 10);
			w->rate = le32(wav + at + 12);
			w->bits = le16(wav + at + 22);
			if (format == 0xFFFE && room >= 26) format = le16(wav + at + 32);
		} else if (!memcmp(wav + at, "data", 4)) {
			w->data = at + 8;
			w->length = length;
			w->held = room;
			found = true;
		}
		at += 8 + room + (room & 1);
		if (room < length) break;
	}
	return format == 1 && w->channels && (w->bits == 8 || w->bits == 16) && w->rate >= 8000 && w->rate <= 192000 && found;
}

// A frame's first channel, as a 16-bit sample
static int32_t wavSample(const uint8_t* wav, const struct Wav* w, uint32_t frame) {
	const uint8_t* const q = wav + w->data + (size_t) frame * w->channels * (w->bits / 8);
	return w->bits == 8 ? (q[0] - 128) * 256 : (int16_t) le16(q);
}

bool wavTapeInsert(struct WavTape* t, const uint8_t* wav, size_t size) {
	struct WavTape tape = { NULL, 0, 0, BLANK_RATE, false, 0, RECORDED * 256, 0, 0, 0, NULL };
	if (wav) {
		struct Wav w;
		if (!readWav(wav, size, &w)) return false;
		size_t const frames = w.held / (w.channels * (w.bits / 8));
		uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * w.rate;
		tape.length = (uint32_t) (frames < most ? frames : most);
		tape.capacity = tape.length;
		tape.frames = tape.length;
		tape.rate = w.rate;
		tape.samples = malloc(tape.length ? tape.length : 1);
		if (!tape.samples) return false;
		// The first channel, centred on its mean and scaled so that its furthest reach is 127 (a nearly
		// silent tape as it is)
		int64_t sum = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			sum += wavSample(wav, &w, i);
		}
		int32_t const mean = tape.length ? (int32_t) (sum / tape.length) : 0;
		int32_t reach = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			int32_t const v = wavSample(wav, &w, i) - mean;
			reach = v > reach ? v : -v > reach ? -v : reach;
		}
		reach = reach < 1024 ? 32768 : reach;
		for (uint32_t i = 0; i < tape.length; i++) {
			int32_t const v = (wavSample(wav, &w, i) - mean) * 127 / reach;
			tape.samples[i] = (int8_t) (v > 127 ? 127 : v < -127 ? -127 : v);
		}
		tape.mean = mean;
		tape.reach = reach;
	}
	wavTapeEject(t);
	*t = tape;
	return true;
}

void wavTapeEject(struct WavTape* t) {
	free(t->samples);
	free(t->marks);
	memset(t, 0, sizeof *t);
}

uint8_t* wavTapeWav(const struct WavTape* t, size_t* size) {
	*size = 44 + (size_t) t->length + (t->length & 1);
	uint8_t* const wav = malloc(*size);
	if (!wav) return NULL;
	// 8-bit mono PCM at the tape's rate: the RIFF header, the fmt chunk (PCM, 1 channel, the rate, the
	// bytes a second, 1 byte a frame of 8 bits), the data chunk
	uint32_t const rate = t->rate ? t->rate : BLANK_RATE;
	struct {
		size_t at;
		uint32_t value;
	} const fields[] = {
		{ 4, (uint32_t) (*size - 8) }, { 16, 16 }, { 20, 1 | 1 << 16 }, { 24, rate }, { 28, rate }, { 32, 1 | 8 << 16 },
		{ 40, t->length },
	};
	memcpy(wav, "RIFF", 4);
	memcpy(wav + 8, "WAVEfmt ", 8);
	memcpy(wav + 36, "data", 4);
	for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
		for (int b = 0; b < 4; b++) {
			wav[fields[i].at + (size_t) b] = (uint8_t) (fields[i].value >> (b * 8));
		}
	}
	for (uint32_t i = 0; i < t->length; i++) {
		wav[44 + i] = (uint8_t) (t->samples[i] + 128);
	}
	if (t->length & 1) wav[44 + t->length] = 0x80;
	return wav;
}

uint8_t* wavTapeRecorded(const struct WavTape* t, const uint8_t* wav, size_t size, size_t* recordedSize) {
	struct Wav w;
	if (!readWav(wav, size, &w) || w.rate != t->rate) return NULL;
	size_t const frame = w.channels * (w.bits / 8);
	size_t const frames = w.held / frame;
	uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * w.rate;
	if ((frames < most ? frames : most) != t->frames) return NULL;
	// Grown past the file's end: only a whole data chunk of whole frames can be
	bool const grown = t->length > frames;
	if (grown && (w.held < w.length || w.length % frame)) return NULL;
	size_t const data = grown ? (size_t) t->length * frame : w.length;
	size_t const after = w.data + w.held + (w.held & 1);
	size_t const rest = after < size ? size - after : 0;
	*recordedSize = grown ? w.data + data + (data & 1) + rest : size;
	uint8_t* const out = malloc(*recordedSize);
	if (!out) return NULL;
	if (!grown) {
		memcpy(out, wav, size);
	} else {
		// The file to its data, the data as it was, then the rest after it; the data chunk's and the
		// RIFF's lengths as they are now
		memcpy(out, wav, w.data + w.held);
		memset(out + w.data + w.held, 0, data - w.held + (data & 1));
		memcpy(out + w.data + data + (data & 1), wav + after, rest);
		for (int b = 0; b < 4; b++) {
			out[w.data - 4 + (size_t) b] = (uint8_t) (data >> (b * 8));
			out[4 + (size_t) b] = (uint8_t) ((*recordedSize - 8) >> (b * 8));
		}
	}
	// What was recorded, in every channel, as the tape's furthest reach either way from its mean (so a
	// recording is as loud as the loudest of the tape, and reads back as it was recorded)
	uint32_t const to = t->changed && t->changedTo < t->length ? t->changedTo : t->length;
	for (uint32_t i = t->changed && t->marks ? t->changedFrom : to; i < to; i++) {
		if (!(t->marks[i >> 3] >> (i & 7) & 1)) continue;
		int32_t v = t->mean + t->samples[i] * t->reach / RECORDED;
		v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		uint8_t* const q = out + w.data + (size_t) i * frame;
		for (unsigned ch = 0; ch < w.channels; ch++) {
			if (w.bits == 8) {
				q[ch] = (uint8_t) ((v >> 8) + 128);
			} else {
				q[ch * 2] = (uint8_t) v;
				q[ch * 2 + 1] = (uint8_t) ((uint32_t) v >> 8);
			}
		}
	}
	return out;
}

void wavTapeKept(struct WavTape* t) {
	if (t->marks) memset(t->marks, 0, (size_t) (t->capacity + 7) / 8 + 1);
	t->frames = t->length;
	t->changed = false;
	t->changedFrom = t->changedTo = 0;
}
