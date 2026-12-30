/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The consoles' keypads, keyboards and front panels as pages of Arqulators' on-screen keyboard (osk.h)

#pragma once

#include "osk.h"

// What a key presses: a target (which keypad or keyboard of the machine) and its code there
enum OskTarget {
	OSK_INTV_PAD1, OSK_INTV_PAD2, OSK_ECS, OSK_SYNTH, OSK_KC, OSK_O2, OSK_ARC1, OSK_ARC2, OSK_VC1, OSK_VC2, OSK_VC_PANEL, OSK_VC_RESET,
	OSK_CHF, OSK_ASTRO, OSK_S2A, OSK_S2B, OSK_SCV, OSK_SCV_PAUSE, OSK_CV_KNOB,
};

extern const struct OskPage oskIntvPad1, oskIntvPad2, oskEcsKeyboard, oskSynth, oskKcKeyboard, oskO2Keyboard,
	oskO2PlusKeyboard, oskO2BasicKeyboard, oskO3Keyboard, oskArcPad1, oskArcPad2, oskPalladiumPad1, oskPalladiumPad2, oskVcPad1,
	oskVcPad2, oskElektorKeys, oskChfConsole, oskAstroKeypad, oskS2PadA, oskS2PadB, oskScvKeypad, oskCvKnobs;
