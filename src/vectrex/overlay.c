/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "overlay.h"
#include "vectrex.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// A PNG read after the W3C's PNG specification (second edition): its chunks (IHDR, PLTE, tRNS, IDAT and
// IEND; the rest skipped), its five filters and its fifteen pixel formats, not interlaced. Each row is
// inflated as it's needed, so a big picture never sits in memory whole.

enum { PNG_LARGEST = 16384 };

static uint32_t bigEndian(const uint8_t* p) {
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

struct Png {
	uint32_t width, height;
	uint8_t depth, type, channels;
	// The palette's colours with their alpha, how many, and for grey or RGB pictures the colour that's
	// transparent (tRNS), at the picture's depth
	uint8_t palette[256][4];
	unsigned colours;
	bool keyed;
	uint16_t key[3];
};

// Whether the header's depth goes with its colour type
static bool validFormat(unsigned type, unsigned depth) {
	switch (type) {
	case 0: return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
	case 3: return depth == 1 || depth == 2 || depth == 4 || depth == 8;
	case 2: case 4: case 6: return depth == 8 || depth == 16;
	default: return false;
	}
}

// The predictor the Paeth filter takes: whichever of left, above and upper left is nearest a + b - c
static uint8_t paeth(uint8_t a, uint8_t b, uint8_t c) {
	int const p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
	return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

// A row's filter undone, its bytes after the filter's type byte; prior the row above's (all 0 for the
// first)
static bool unfilter(uint8_t* row, const uint8_t* prior, size_t stride, size_t step) {
	uint8_t const filter = row[0];
	uint8_t* const r = row + 1;
	const uint8_t* const p = prior + 1;
	for (size_t i = 0; i < stride; i++) {
		uint8_t const left = i >= step ? r[i - step] : 0, upLeft = i >= step ? p[i - step] : 0;
		switch (filter) {
		case 0: break;
		case 1: r[i] = (uint8_t) (r[i] + left); break;
		case 2: r[i] = (uint8_t) (r[i] + p[i]); break;
		case 3: r[i] = (uint8_t) (r[i] + ((left + p[i]) >> 1)); break;
		case 4: r[i] = (uint8_t) (r[i] + paeth(left, p[i], upLeft)); break;
		default: return false;
		}
	}
	return true;
}

// Sample n of a row (a channel of a pixel), at the picture's depth
static unsigned sample(const struct Png* png, const uint8_t* r, size_t n) {
	switch (png->depth) {
	case 16: return (unsigned) r[2 * n] << 8 | r[2 * n + 1];
	case 8: return r[n];
	default: {
		size_t const bit = n * png->depth;
		return (unsigned) (r[bit >> 3] >> (8 - png->depth - (bit & 7))) & ((1u << png->depth) - 1);
	}
	}
}

// A sample at the picture's depth as 0 to 255 (a 16-bit one's high byte, a 1, 2 or 4-bit one scaled)
static unsigned eight(const struct Png* png, unsigned v) {
	return png->depth == 16 ? v >> 8 : png->depth == 8 ? v : v * 255 / ((1u << png->depth) - 1);
}

// Pixel x of a row as RGBA
static void rgba(const struct Png* png, const uint8_t* r, uint32_t x, uint8_t out[4]) {
	unsigned v[4] = { 0, 0, 0, 0 };
	for (unsigned c = 0; c < png->channels; c++) {
		v[c] = sample(png, r, (size_t) x * png->channels + c);
	}
	switch (png->type) {
	case 0:
		out[0] = out[1] = out[2] = (uint8_t) eight(png, v[0]);
		out[3] = png->keyed && v[0] == png->key[0] ? 0 : 255;
		break;
	case 2:
		for (int c = 0; c < 3; c++) {
			out[c] = (uint8_t) eight(png, v[c]);
		}
		out[3] = png->keyed && v[0] == png->key[0] && v[1] == png->key[1] && v[2] == png->key[2] ? 0 : 255;
		break;
	case 3:
		memcpy(out, v[0] < png->colours ? png->palette[v[0]] : (const uint8_t[4]) { 0, 0, 0, 255 }, 4);
		break;
	case 4:
		out[0] = out[1] = out[2] = (uint8_t) eight(png, v[0]);
		out[3] = (uint8_t) eight(png, v[1]);
		break;
	default:
		for (int c = 0; c < 4; c++) {
			out[c] = (uint8_t) eight(png, v[c]);
		}
		break;
	}
}

// The header, palette and transparency, and the compressed data (the IDATs joined)
static uint8_t* readChunks(struct Png* png, const uint8_t* data, size_t size, size_t* packedSize) {
	static const uint8_t signature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	if (size < 8 + 25 || memcmp(data, signature, 8)) return NULL;
	uint8_t* const packed = malloc(size);
	if (!packed) return NULL;
	*packedSize = 0;
	bool header = false;
	size_t at = 8;
	while (at + 12 <= size) {
		uint32_t const length = bigEndian(data + at);
		const uint8_t* const type = data + at + 4;
		const uint8_t* const body = data + at + 8;
		if (length > size - at - 12) break;
		if (!header && memcmp(type, "IHDR", 4)) break;
		if (!memcmp(type, "IHDR", 4)) {
			if (header || length != 13) break;
			png->width = bigEndian(body);
			png->height = bigEndian(body + 4);
			png->depth = body[8];
			png->type = body[9];
			// Compression and filter method 0, not interlaced
			if (!png->width || !png->height || png->width > PNG_LARGEST || png->height > PNG_LARGEST ||
				!validFormat(png->type, png->depth) || body[10] || body[11] || body[12]) {
				break;
			}
			static const uint8_t channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
			png->channels = channels[png->type];
			header = true;
		} else if (!memcmp(type, "PLTE", 4)) {
			png->colours = length / 3 > 256 ? 256 : length / 3;
			for (unsigned i = 0; i < png->colours; i++) {
				memcpy(png->palette[i], body + 3 * i, 3);
				png->palette[i][3] = 255;
			}
		} else if (!memcmp(type, "tRNS", 4)) {
			if (png->type == 3) {
				for (unsigned i = 0; i < length && i < png->colours; i++) {
					png->palette[i][3] = body[i];
				}
			} else if ((png->type == 0 && length >= 2) || (png->type == 2 && length >= 6)) {
				png->keyed = true;
				for (unsigned c = 0; c < (png->type == 2 ? 3u : 1u); c++) {
					png->key[c] = (uint16_t) (body[2 * c] << 8 | body[2 * c + 1]);
				}
			}
		} else if (!memcmp(type, "IDAT", 4)) {
			memcpy(packed + *packedSize, body, length);
			*packedSize += length;
		} else if (!memcmp(type, "IEND", 4)) {
			break;
		}
		at += 12 + (size_t) length;
	}
	if (!header || !*packedSize || (png->type == 3 && !png->colours)) {
		free(packed);
		return NULL;
	}
	return packed;
}

// Where the PNG's columns (or rows) that overlay column i covers end: the next one's start, or one past
// its own start when the PNG has fewer than the overlay
static inline uint32_t coverEnd(const uint32_t* from, uint32_t i) {
	return from[i + 1] > from[i] ? from[i + 1] : from[i] + 1;
}

uint8_t* vxOverlayFromPng(const uint8_t* data, size_t size) {
	struct Png png;
	memset(&png, 0, sizeof png);
	size_t packedSize = 0;
	uint8_t* const packed = data ? readChunks(&png, data, size, &packedSize) : NULL;
	if (!packed) return NULL;
	size_t const bits = (size_t) png.channels * png.depth, stride = ((size_t) png.width * bits + 7) / 8;
	size_t const step = bits >= 8 ? bits / 8 : 1;
	// Each of the overlay's columns and rows covers those of the PNG from its first to before its last
	// (at least one)
	uint32_t columnFrom[VX_WIDTH + 1], rowFrom[VX_HEIGHT + 1];
	for (uint32_t i = 0; i <= VX_WIDTH; i++) {
		columnFrom[i] = (uint32_t) ((uint64_t) i * png.width / VX_WIDTH);
	}
	for (uint32_t i = 0; i <= VX_HEIGHT; i++) {
		rowFrom[i] = (uint32_t) ((uint64_t) i * png.height / VX_HEIGHT);
	}
	uint8_t* const rows = calloc(2, stride + 1);
	uint8_t* const line = malloc((size_t) png.width * 3);
	uint32_t* const sums = calloc((size_t) VX_WIDTH * VX_HEIGHT * 3, sizeof(uint32_t));
	uint8_t* out = malloc((size_t) VX_WIDTH * VX_HEIGHT * 3);
	z_stream z;
	memset(&z, 0, sizeof z);
	bool ok = rows && line && sums && out && inflateInit(&z) == Z_OK;
	z.next_in = packed;
	z.avail_in = (uInt) packedSize;
	uint32_t firstRow = 0;
	for (uint32_t y = 0; ok && y < png.height; y++) {
		uint8_t* const row = rows + (y & 1) * (stride + 1);
		const uint8_t* const prior = rows + (~y & 1) * (stride + 1);
		z.next_out = row;
		z.avail_out = (uInt) (stride + 1);
		while (ok && z.avail_out) {
			int const status = inflate(&z, Z_NO_FLUSH);
			ok = status == Z_OK || (status == Z_STREAM_END && !z.avail_out);
		}
		ok = ok && unfilter(row, prior, stride, step);
		if (!ok) break;
		// The row as what it lets through, then added to the overlay's pixels it falls in
		for (uint32_t x = 0; x < png.width; x++) {
			uint8_t pixel[4];
			rgba(&png, row + 1, x, pixel);
			for (int c = 0; c < 3; c++) {
				line[x * 3 + c] = (uint8_t) ((pixel[c] * pixel[3] + 255 * (255 - pixel[3])) / 255);
			}
		}
		while (firstRow < VX_HEIGHT && coverEnd(rowFrom, firstRow) <= y) {
			firstRow++;
		}
		for (uint32_t oy = firstRow; oy < VX_HEIGHT && rowFrom[oy] <= y; oy++) {
			uint32_t* const sum = sums + (size_t) oy * VX_WIDTH * 3;
			for (uint32_t ox = 0; ox < VX_WIDTH; ox++) {
				for (uint32_t x = columnFrom[ox]; x < coverEnd(columnFrom, ox); x++) {
					for (int c = 0; c < 3; c++) {
						sum[ox * 3 + c] += line[x * 3 + c];
					}
				}
			}
		}
	}
	for (uint32_t oy = 0; ok && oy < VX_HEIGHT; oy++) {
		uint32_t const high = coverEnd(rowFrom, oy) - rowFrom[oy];
		for (uint32_t ox = 0; ox < VX_WIDTH; ox++) {
			uint32_t const wide = coverEnd(columnFrom, ox) - columnFrom[ox];
			for (int c = 0; c < 3; c++) {
				size_t const i = ((size_t) oy * VX_WIDTH + ox) * 3 + c;
				out[i] = (uint8_t) (sums[i] / (wide * high));
			}
		}
	}
	inflateEnd(&z);
	free(packed);
	free(rows);
	free(line);
	free(sums);
	if (!ok) {
		free(out);
		out = NULL;
	}
	return out;
}
