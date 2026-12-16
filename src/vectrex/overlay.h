/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCLSC_VECTREX_OVERLAY_H
#define ARQCLSC_VECTREX_OVERLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A Vectrex overlay: the coloured plastic sheet a game came with, laid over the screen, given as a
// picture (a PNG) of it. Made into what each of the picture's pixels lets through: its red, green and
// blue (0 to 255, each pixel's three together), the picture's colour where it's opaque, clear (255) where
// it's transparent, between for what's between. Scaled to width by height, each pixel the average of the
// PNG's pixels it covers; where the PNG has fewer (across or down), the nearest one, or with smooth each
// pixel between the nearest four (bilinear). NULL for what isn't a PNG this reads (it reads every kind but
// interlaced ones), in memory the caller frees.
uint8_t* vxOverlayFromPng(const uint8_t* png, size_t size, unsigned width, unsigned height, bool smooth);

#endif
