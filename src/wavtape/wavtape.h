/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A cassette kept in a WAV file: its sound for a machine to read, and what the machine records on it
// written back in the file's own format. Taken from the Astrocade's recorder, for machines after it.
#ifndef WAVTAPE_H
#define WAVTAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Signed 8-bit samples, rate a second (0 with no tape in), centred and scaled so that the furthest reach is
// 127; whether it's been recorded on since it was put in or kept; the file's mean and reach (as 16-bit
// samples), its frames, and the samples recorded on (from and to, and a bit for each)
struct WavTape {
	int8_t* samples;
	uint32_t length, capacity, rate;
	bool changed;
	int32_t mean, reach;
	uint32_t frames, changedFrom, changedTo;
	uint8_t* marks;
};

// A tape put in (a WAV file of 8-bit or 16-bit PCM, or a blank one for NULL; false for a file it can't
// read, or without the memory), and taken out
bool wavTapeInsert(struct WavTape*, const uint8_t* wav, size_t size);
void wavTapeEject(struct WavTape*);
// The samples in the longest tape
uint64_t wavTapeMost(const struct WavTape*);
// A level recorded over the samples [from, to), the tape growing as it needs to; false without the memory
bool wavTapeRecord(struct WavTape*, uint64_t from, uint64_t to, bool high);
// The tape as a WAV file, and the file it went in from with what's been recorded since in its own format
// (NULL if it isn't that file, or can't be extended); both malloc'd
uint8_t* wavTapeWav(const struct WavTape*, size_t* size);
uint8_t* wavTapeRecorded(const struct WavTape*, const uint8_t* wav, size_t size, size_t* recordedSize);
// Written back to its file, which is as long as the tape now
void wavTapeKept(struct WavTape*);

#endif
