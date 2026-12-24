/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQ_CLSC_MACHINE_H
#define ARQ_CLSC_MACHINE_H

// The console a game is for, which the core tells from the game as it loads it
enum ClscMachine { MACHINE_INTV, MACHINE_O2, MACHINE_AV, MACHINE_ARC, MACHINE_VC, MACHINE_PV, MACHINE_CHF, MACHINE_ASTRO,
	MACHINE_S2, MACHINE_VX, MACHINE_SCV, MACHINE_CV };

// The loaded game's (for the standalone app's hooks, app/hooks.c)
enum ClscMachine clscMachine(void);

#endif
