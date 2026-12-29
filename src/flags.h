/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#pragma once

#include "mcs48.h"

#include <stdbool.h>
#include <string.h>

// A flag of a state just loaded made 0 or 1. It's read as a byte, since a damaged state's 2 to 255 isn't
// a bool, and a compiler takes `flag != 0` of one to need no test.
static inline void flagLoaded(bool* flag) {
	_Static_assert(sizeof(bool) == 1, "a bool is a byte");
	unsigned char byte;
	memcpy(&byte, flag, 1);
	*flag = byte != 0;
}

// The 8048's
static inline void mcs48FlagsLoaded(struct Mcs48* c) {
	bool* const flags[] = { &c->f1, &c->dbf, &c->timerFlag, &c->timerRequest, &c->t1, &c->intEnabled, &c->timerIntEnabled,
		&c->inInterrupt, &c->clockOut };
	for (unsigned i = 0; i < sizeof flags / sizeof *flags; i++) {
		flagLoaded(flags[i]);
	}
}
