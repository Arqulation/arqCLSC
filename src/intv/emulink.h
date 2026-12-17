/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "intv.h"

// Emu-Link inside the machine (emulink.c): what intv.c calls, and the bus it gives emulink.c.

// A SIN with Emu-Link on: a call if R0 holds one of its signatures, else nothing
void intvLinkCall(struct Intv*);
// A reset closes every descriptor; a state loaded has its files and descriptors brought into range
void intvLinkReset(struct Intv*);
void intvLinkLoaded(struct Intv*);
// The CPU's bus, read and written as its instructions do (intv.c)
uint16_t intvBusRead(struct Intv*, uint16_t address);
void intvBusWrite(struct Intv*, uint16_t address, uint16_t value);
