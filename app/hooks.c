/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What arqCLSC adds to the shared app (app-hooks.h has what each hook is for).

#include "app-hooks.h"
#include "rc_consoles.h"

// Every game here is an Intellivision's.
static uint32_t cheevosConsole(const uint8_t* data, size_t size) {
	(void) data;
	(void) size;
	return RC_CONSOLE_INTELLIVISION;
}

// The only files the core takes after a game's loaded are the Home Computer Module's tapes
static const char* const tapeFiles[] = { "wav", NULL };

const struct AppHooks appHooks = {
	.cheevosConsole = cheevosConsole,
	.discMenu = "Tapes",
	.disc = "Tape",
	.discFiles = tapeFiles,
};
