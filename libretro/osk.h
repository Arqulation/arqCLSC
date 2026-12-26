/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The on-screen keypad (osk.c): a console's keypads or keyboard drawn over the bottom of its picture,
// for a player with only a pad. Its keys are laid out on pages; the core gives it the pages the console
// has, the pad's buttons each frame, and presses each key it reports held. Everything it keeps between
// frames is in OSK_STATE_SIZE bytes of the save states, so run-ahead, rewind and netplay replay it.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What a key presses: a target (which keypad or keyboard of the machine) and its code there
enum OskTarget {
	OSK_INTV_PAD1, OSK_INTV_PAD2, OSK_ECS, OSK_SYNTH, OSK_KC, OSK_O2, OSK_ARC1, OSK_ARC2, OSK_VC1, OSK_VC2, OSK_VC_PANEL, OSK_VC_RESET,
	OSK_CHF, OSK_ASTRO, OSK_S2A, OSK_S2B, OSK_SCV, OSK_SCV_PAUSE, OSK_CV_KNOB,
};

// A key: its label (see osk.c for the signs), its row, and where it is across the row and how wide, in
// half keys
struct OskKey {
	const char* label;
	uint8_t row, x, width;
	uint8_t target;
	uint32_t code;
};

struct OskPage {
	const char* title;
	const struct OskKey* keys;
	unsigned count;
};

extern const struct OskPage oskIntvPad1, oskIntvPad2, oskEcsKeyboard, oskSynth, oskKcKeyboard, oskO2Keyboard,
	oskO2PlusKeyboard, oskO3Keyboard, oskArcPad1, oskArcPad2, oskPalladiumPad1, oskPalladiumPad2, oskVcPad1,
	oskVcPad2, oskElektorKeys, oskChfConsole, oskAstroKeypad, oskS2PadA, oskS2PadB, oskScvKeypad, oskCvKnobs;

// The pad's buttons as the keypad reads them
enum {
	OSK_UP = 1 << 0, OSK_DOWN = 1 << 1, OSK_LEFT = 1 << 2, OSK_RIGHT = 1 << 3, OSK_PRESS = 1 << 4,
	OSK_LATCH = 1 << 5, OSK_PREVIOUS = 1 << 6, OSK_NEXT = 1 << 7, OSK_TOGGLE = 1 << 8,
	// A button of the toggle held (one of the two of a chord): pad 1 isn't the game's again until it's let go
	OSK_HOLDING = 1 << 9,
};

enum { OSK_PAGES_MOST = 8, OSK_STATE_SIZE = 40 };

// The console's pages (none for a console without a keypad); the keypad starts closed unless the pages
// are the ones it already has
void oskUse(const struct OskPage* const* pages, unsigned count);
bool oskHas(void);
// A frame's buttons (OSK_*): opens or closes the keypad, moves its highlight, presses and latches keys
void oskUpdate(unsigned buttons);
// Whether the keypad is open, or closed but waiting for its buttons to be let go (the game gets no
// pad 1 then)
bool oskOpen(void);
bool oskTakesPad(void);
// Calls press for each key held (the one pressed and those latched)
void oskForEachDown(void (*press)(const struct OskKey*));
// Draws the keypad over the bottom of a frame (RGB565, rows width long)
void oskDraw(uint16_t* frame, unsigned width, unsigned height);
// The state, OSK_STATE_SIZE bytes; loading from fewer (an older state) leaves the keypad closed
void oskSave(uint8_t* out);
void oskLoad(const uint8_t* in, size_t size);
