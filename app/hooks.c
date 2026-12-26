/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What arqCLSC adds to the shared app (app-hooks.h has what each hook is for).

#include "app-hooks.h"
#include "machine.h"
#include "rc_consoles.h"

// The console the core took the game to be for (it's loaded by now), so its achievements read that
// console's memory; 0 for those RetroAchievements doesn't have
static uint32_t cheevosConsole(const uint8_t* data, size_t size) {
	if (!data || !size) {
		return RC_CONSOLE_UNKNOWN;
	}
	switch (clscMachine()) {
	case MACHINE_INTV: return RC_CONSOLE_INTELLIVISION;
	case MACHINE_O2: return RC_CONSOLE_MAGNAVOX_ODYSSEY2;
	case MACHINE_ARC: return RC_CONSOLE_ARCADIA_2001;
	case MACHINE_VC: return RC_CONSOLE_INTERTON_VC_4000;
	case MACHINE_ELEKTOR: return RC_CONSOLE_ELEKTOR_TV_GAMES_COMPUTER;
	case MACHINE_CHF: return RC_CONSOLE_FAIRCHILD_CHANNEL_F;
	case MACHINE_VX: return RC_CONSOLE_VECTREX;
	case MACHINE_SCV: return RC_CONSOLE_SUPER_CASSETTEVISION;
	case MACHINE_CV: return RC_CONSOLE_CASSETTEVISION;
	case MACHINE_AV: case MACHINE_PV: case MACHINE_ASTRO: case MACHINE_S2: break;
	}
	return RC_CONSOLE_UNKNOWN;
}

// The only files the core takes after a game's loaded are the Home Computer Module's tapes
static const char* const tapeFiles[] = { "wav", NULL };

const struct AppHooks appHooks = {
	.cheevosConsole = cheevosConsole,
	.discMenu = "Tapes",
	.disc = "Tape",
	.discFiles = tapeFiles,
};
