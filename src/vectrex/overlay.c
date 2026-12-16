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

// The PNG area-averaged into width by height: each pixel the average of the PNG's pixels it covers, the
// nearest one in a direction the PNG has fewer of. Read a row at a time, each of the overlay's rows made
// as its last PNG row comes, so only a row of sums is kept.
static uint8_t* average(struct Png* png, const uint8_t* packed, size_t packedSize, uint32_t width, uint32_t height) {
	size_t const bits = (size_t) png->channels * png->depth, stride = ((size_t) png->width * bits + 7) / 8;
	size_t const step = bits >= 8 ? bits / 8 : 1;
	// Each of the overlay's columns and rows covers those of the PNG from its first to before its last
	// (at least one)
	uint32_t* const columnFrom = malloc((width + 1) * sizeof(uint32_t));
	uint32_t* const rowFrom = malloc((height + 1) * sizeof(uint32_t));
	uint8_t* const rows = calloc(2, stride + 1);
	uint8_t* const line = malloc((size_t) png->width * 3);
	uint32_t* const sum = calloc((size_t) width * 3, sizeof(uint32_t));
	uint8_t* out = malloc((size_t) width * height * 3);
	z_stream z;
	memset(&z, 0, sizeof z);
	bool ok = columnFrom && rowFrom && rows && line && sum && out && inflateInit(&z) == Z_OK;
	for (uint32_t i = 0; ok && i <= width; i++) {
		columnFrom[i] = (uint32_t) ((uint64_t) i * png->width / width);
	}
	for (uint32_t i = 0; ok && i <= height; i++) {
		rowFrom[i] = (uint32_t) ((uint64_t) i * png->height / height);
	}
	z.next_in = (Bytef*) packed;
	z.avail_in = (uInt) packedSize;
	uint32_t oy = 0;
	for (uint32_t y = 0; ok && y < png->height; y++) {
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
		// The row as what it lets through, then added to the overlay's row it falls in, which is made
		// once this is its last (each of several rows over one PNG row in turn)
		for (uint32_t x = 0; x < png->width; x++) {
			uint8_t pixel[4];
			rgba(png, row + 1, x, pixel);
			for (int c = 0; c < 3; c++) {
				line[x * 3 + c] = (uint8_t) ((pixel[c] * pixel[3] + 255 * (255 - pixel[3])) / 255);
			}
		}
		for (; oy < height && rowFrom[oy] <= y; oy++) {
			for (uint32_t ox = 0; ox < width; ox++) {
				for (uint32_t x = columnFrom[ox]; x < coverEnd(columnFrom, ox); x++) {
					for (int c = 0; c < 3; c++) {
						sum[ox * 3 + c] += line[x * 3 + c];
					}
				}
			}
			if (coverEnd(rowFrom, oy) > y + 1) break;
			uint32_t const high = coverEnd(rowFrom, oy) - rowFrom[oy];
			for (uint32_t ox = 0; ox < width; ox++) {
				uint32_t const wide = coverEnd(columnFrom, ox) - columnFrom[ox];
				for (int c = 0; c < 3; c++) {
					out[((size_t) oy * width + ox) * 3 + c] = (uint8_t) (sum[ox * 3 + c] / (wide * high));
				}
			}
			memset(sum, 0, (size_t) width * 3 * sizeof(uint32_t));
		}
	}
	ok = ok && oy == height;
	inflateEnd(&z);
	free(columnFrom);
	free(rowFrom);
	free(rows);
	free(line);
	free(sum);
	if (!ok) {
		free(out);
		out = NULL;
	}
	return out;
}

// Where an overlay pixel's centre falls among a smaller picture's n pixels across, of the overlay's size:
// the pixel before it and how far on to the next (in 1/256)
static inline void between(uint32_t i, uint32_t n, uint32_t size, uint32_t* at, uint32_t* part) {
	int64_t const place = ((int64_t) (2 * i + 1) * n * 256) / (2 * (int64_t) size) - 128;
	if (place <= 0) {
		*at = 0;
		*part = 0;
	} else if (place >= (int64_t) (n - 1) * 256) {
		*at = n - 1;
		*part = 0;
	} else {
		*at = (uint32_t) (place >> 8);
		*part = (uint32_t) (place & 255);
	}
}

// A picture enlarged to width by height, each pixel between the four nearest (bilinear)
static uint8_t* enlarge(const uint8_t* in, uint32_t inWidth, uint32_t inHeight, uint32_t width, uint32_t height) {
	uint8_t* const out = malloc((size_t) width * height * 3);
	uint32_t* const across = malloc((size_t) width * 2 * sizeof(uint32_t));
	if (!out || !across) {
		free(out);
		free(across);
		return NULL;
	}
	for (uint32_t x = 0; x < width; x++) {
		between(x, inWidth, width, &across[2 * x], &across[2 * x + 1]);
	}
	for (uint32_t y = 0; y < height; y++) {
		uint32_t y0, fy;
		between(y, inHeight, height, &y0, &fy);
		uint32_t const y1 = y0 + 1 < inHeight ? y0 + 1 : y0;
		const uint8_t* const top = in + (size_t) y0 * inWidth * 3;
		const uint8_t* const bottom = in + (size_t) y1 * inWidth * 3;
		uint8_t* const o = out + (size_t) y * width * 3;
		for (uint32_t x = 0; x < width; x++) {
			uint32_t const x0 = across[2 * x], fx = across[2 * x + 1], x1 = x0 + 1 < inWidth ? x0 + 1 : x0;
			for (int c = 0; c < 3; c++) {
				uint32_t const upper = top[x0 * 3 + c] * (256 - fx) + top[x1 * 3 + c] * fx;
				uint32_t const lower = bottom[x0 * 3 + c] * (256 - fx) + bottom[x1 * 3 + c] * fx;
				o[x * 3 + c] = (uint8_t) ((upper * (256 - fy) + lower * fy + 32768) >> 16);
			}
		}
	}
	free(across);
	return out;
}

uint8_t* vxOverlayFromPng(const uint8_t* data, size_t size, unsigned width, unsigned height, bool smooth) {
	struct Png png;
	memset(&png, 0, sizeof png);
	size_t packedSize = 0;
	uint8_t* const packed = data && width && height ? readChunks(&png, data, size, &packedSize) : NULL;
	if (!packed) return NULL;
	uint32_t const inWidth = smooth && png.width < width ? png.width : width;
	uint32_t const inHeight = smooth && png.height < height ? png.height : height;
	uint8_t* out = average(&png, packed, packedSize, inWidth, inHeight);
	free(packed);
	if (out && (inWidth != width || inHeight != height)) {
		uint8_t* const larger = enlarge(out, inWidth, inHeight, width, height);
		free(out);
		out = larger;
	}
	return out;
}
