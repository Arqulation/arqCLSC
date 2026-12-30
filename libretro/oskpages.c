/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "oskpages.h"

#include "intv/intv.h"
#include "o2/o2.h"
#include "arcadia/arcadia.h"
#include "vc4000/vc4000.h"
#include "channelf/channelf.h"
#include "astrocade/astrocade.h"
#include "studio2/studio2.h"
#include "scv/scv.h"
#include "cv/cv.h"

// Each console's keys are laid out as its keypads and keyboards have them, in rows of keys whose places
// and widths are counted in half keys. Labels are in capitals, digits and signs; ^ ~ { } are the arrows
// up, down, left and right, * the times sign, / the divide sign and " the umlaut. A page also names the
// keys X and Start press wherever the highlight is, where it has them: the one that deletes or clears, and
// the one that enters.
//
// After a \n comes what the key types with Shift, where that's another sign the font has (it has no cent,
// the Keyboard Component's 6, and no pound, the Videopac+'s 3). \1 marks the Shift key; \3 to \6 are the
// signs whose own characters are arrows here: caret, tilde and the braces.

#define KEY(label, row, x, width, target, code) { label, row, x, width, target, code }
#define PAGE(title, keys, erase, enter) { title, keys, sizeof(keys) / sizeof(*keys), erase, enter }

// The Intellivision's hand controller's keypad, as on the controller
#define INTV_PAD(t) \
	KEY("1", 0, 0, 2, t, INTV_KEY_1), KEY("2", 0, 2, 2, t, INTV_KEY_2), KEY("3", 0, 4, 2, t, INTV_KEY_3), \
	KEY("4", 1, 0, 2, t, INTV_KEY_4), KEY("5", 1, 2, 2, t, INTV_KEY_5), KEY("6", 1, 4, 2, t, INTV_KEY_6), \
	KEY("7", 2, 0, 2, t, INTV_KEY_7), KEY("8", 2, 2, 2, t, INTV_KEY_8), KEY("9", 2, 4, 2, t, INTV_KEY_9), \
	KEY("CLEAR", 3, 0, 2, t, INTV_KEY_CLEAR), KEY("0", 3, 2, 2, t, INTV_KEY_0), KEY("ENTER", 3, 4, 2, t, INTV_KEY_ENTER)
static const struct OskKey intvPad1[] = { INTV_PAD(OSK_INTV_PAD1) };
static const struct OskKey intvPad2[] = { INTV_PAD(OSK_INTV_PAD2) };
const struct OskPage oskIntvPad1 = PAGE("CONTROLLER 1", intvPad1, "CLEAR", "ENTER");
const struct OskPage oskIntvPad2 = PAGE("CONTROLLER 2", intvPad2, "CLEAR", "ENTER");

// The ECS's typing keyboard: its 49 keys in typewriter rows (CTL, SHF and RTN its CTL, SHIFT and RTN)
#define ECS(label, row, x, code) KEY(label, row, x, 2, OSK_ECS, INTV_ECS_##code)
static const struct OskKey ecsKeyboard[] = {
	ECS("ESC", 0, 0, ESC), ECS("1\n=", 0, 2, 1), ECS("2\n\"", 0, 4, 2), ECS("3\n#", 0, 6, 3), ECS("4\n$", 0, 8, 4), ECS("5\n+", 0, 10, 5),
	ECS("6\n-", 0, 12, 6), ECS("7\n/", 0, 14, 7), ECS("8\n*", 0, 16, 8), ECS("9\n(", 0, 18, 9), ECS("0\n)", 0, 20, 0),
	ECS("CTL", 1, 0, CTL), ECS("Q", 1, 2, Q), ECS("W", 1, 4, W), ECS("E", 1, 6, E), ECS("R", 1, 8, R), ECS("T", 1, 10, T),
	ECS("Y", 1, 12, Y), ECS("U", 1, 14, U), ECS("I", 1, 16, I), ECS("O", 1, 18, O), ECS("P", 1, 20, P), ECS("^\n\3", 1, 22, UP),
	ECS("{\n%", 2, 0, LEFT), ECS("A", 2, 2, A), ECS("S", 2, 4, S), ECS("D", 2, 6, D), ECS("F", 2, 8, F), ECS("G", 2, 10, G),
	ECS("H", 2, 12, H), ECS("J", 2, 14, J), ECS("K", 2, 16, K), ECS("L", 2, 18, L), ECS(";\n:", 2, 20, SEMICOLON),
	ECS("}\n'", 2, 22, RIGHT),
	ECS("SHF\n\1", 3, 0, SHIFT), ECS("Z", 3, 2, Z), ECS("X", 3, 4, X), ECS("C", 3, 6, C), ECS("V", 3, 8, V), ECS("B", 3, 10, B),
	ECS("N", 3, 12, N), ECS("M", 3, 14, M), ECS(",\n<", 3, 16, COMMA), ECS(".\n>", 3, 18, PERIOD), ECS("~\n?", 3, 20, DOWN),
	ECS("RTN", 3, 22, RETURN),
	KEY("SPACE", 4, 6, 12, OSK_ECS, INTV_ECS_SPACE),
};
const struct OskPage oskEcsKeyboard = PAGE("ECS KEYBOARD", ecsKeyboard, "{", "RTN");

// The ECS's music keyboard, an octave to a row from its lowest C (each C named with its octave); the
// code is the note, from 0
#define NOTE(name, octave, i) KEY(name, (octave) - 2, 2 * (i), 2, OSK_SYNTH, ((octave) - 2) * 12 + (i))
#define OCTAVE(n) NOTE("C" #n, n, 0), NOTE("C#", n, 1), NOTE("D", n, 2), NOTE("D#", n, 3), NOTE("E", n, 4), \
	NOTE("F", n, 5), NOTE("F#", n, 6), NOTE("G", n, 7), NOTE("G#", n, 8), NOTE("A", n, 9), NOTE("A#", n, 10), \
	NOTE("B", n, 11)
static const struct OskKey synth[] = { OCTAVE(2), OCTAVE(3), OCTAVE(4), OCTAVE(5), NOTE("C6", 6, 0) };
const struct OskPage oskSynth = PAGE("MUSIC KEYBOARD", synth, NULL, NULL);

// The Keyboard Component's keyboard (CLEAR its CLEAR SCREEN, RPT its REPEAT)
#define KC(label, row, x, width, code) KEY(label, row, x, width, OSK_KC, INTV_KC_##code)
static const struct OskKey kcKeyboard[] = {
	KC("ESC", 0, 0, 2, ESC), KC("1\n!", 0, 2, 2, 1), KC("2\n@", 0, 4, 2, 2), KC("3\n#", 0, 6, 2, 3), KC("4\n$", 0, 8, 2, 4),
	KC("5\n%", 0, 10, 2, 5), KC("6", 0, 12, 2, 6), KC("7\n&", 0, 14, 2, 7), KC("8\n*", 0, 16, 2, 8), KC("9\n(", 0, 18, 2, 9),
	KC("0\n)", 0, 20, 2, 0), KC("-\n_", 0, 22, 2, MINUS), KC("=\n+", 0, 24, 2, EQUALS), KC("DEL", 0, 26, 2, DEL),
	KC("TAB", 1, 0, 3, TAB), KC("Q", 1, 3, 2, Q), KC("W", 1, 5, 2, W), KC("E", 1, 7, 2, E), KC("R", 1, 9, 2, R),
	KC("T", 1, 11, 2, T), KC("Y", 1, 13, 2, Y), KC("U", 1, 15, 2, U), KC("I", 1, 17, 2, I), KC("O", 1, 19, 2, O),
	KC("P", 1, 21, 2, P), KC("[\n\5", 1, 23, 2, LEFT_BRACKET), KC("]\n\6", 1, 25, 2, RIGHT_BRACKET),
	KC("CTRL", 2, 0, 3, CTRL), KC("A", 2, 3, 2, A), KC("S", 2, 5, 2, S), KC("D", 2, 7, 2, D), KC("F", 2, 9, 2, F),
	KC("G", 2, 11, 2, G), KC("H", 2, 13, 2, H), KC("J", 2, 15, 2, J), KC("K", 2, 17, 2, K), KC("L", 2, 19, 2, L),
	KC(";\n:", 2, 21, 2, SEMICOLON), KC("'\n\"", 2, 23, 2, QUOTE), KC("RETURN", 2, 25, 3, RETURN),
	KC("SHIFT\n\1", 3, 0, 5, SHIFT), KC("Z", 3, 5, 2, Z), KC("X", 3, 7, 2, X), KC("C", 3, 9, 2, C), KC("V", 3, 11, 2, V),
	KC("B", 3, 13, 2, B), KC("N", 3, 15, 2, N), KC("M", 3, 17, 2, M), KC(",", 3, 19, 2, COMMA), KC(".", 3, 21, 2, PERIOD),
	KC("/\n?", 3, 23, 2, SLASH), KC("^\n|", 3, 25, 2, UP),
	KC("LOCK", 4, 0, 4, LOCK), KC("RPT", 4, 4, 4, REPEAT), KC("SPACE", 4, 8, 10, SPACE), KC("CLEAR", 4, 18, 4, CLEAR),
	KC("{\n<", 4, 22, 2, LEFT), KC("~\n\\", 4, 24, 2, DOWN), KC("}\n>", 4, 26, 2, RIGHT),
};
const struct OskPage oskKcKeyboard = PAGE("KEYBOARD", kcKeyboard, "DEL", "RETURN");

// The Odyssey²'s keyboard: digits, then the letters in typewriter rows (YES and NO on the Y and the N)
// with the signs at the ends, Space, Clear and Enter; the Videopac+ and the Odyssey³ add two rows
#define O2(label, row, x, width, code) KEY(label, row, x, width, OSK_O2, O2_KEY_##code)
#define O2_DIGITS \
	O2("0", 0, 0, 2, 0), O2("1", 0, 2, 2, 1), O2("2", 0, 4, 2, 2), O2("3", 0, 6, 2, 3), O2("4", 0, 8, 2, 4), \
	O2("5", 0, 10, 2, 5), O2("6", 0, 12, 2, 6), O2("7", 0, 14, 2, 7), O2("8", 0, 16, 2, 8), O2("9", 0, 18, 2, 9)
#define O2_PLUS_DIGITS \
	O2("0\n#", 0, 0, 2, 0), O2("1\n!", 0, 2, 2, 1), O2("2\n\"", 0, 4, 2, 2), O2("3", 0, 6, 2, 3), O2("4\n$", 0, 8, 2, 4), \
	O2("5\n%", 0, 10, 2, 5), O2("6\n&", 0, 12, 2, 6), O2("7\n'", 0, 14, 2, 7), O2("8\n(", 0, 16, 2, 8), \
	O2("9\n)", 0, 18, 2, 9)
#define O3_DIGITS \
	O2("0\n)", 0, 0, 2, 0), O2("1\n!", 0, 2, 2, 1), O2("2\n@", 0, 4, 2, 2), O2("3\n#", 0, 6, 2, 3), O2("4\n$", 0, 8, 2, 4), \
	O2("5\n%", 0, 10, 2, 5), O2("6\n\3", 0, 12, 2, 6), O2("7\n&", 0, 14, 2, 7), O2("8\n*", 0, 16, 2, 8), \
	O2("9\n(", 0, 18, 2, 9)
#define O2_ROWS(plus, minus, times, divide, equals, period, clear, enter) \
	O2(plus, 0, 20, 2, PLUS), O2(minus, 0, 22, 2, MINUS), \
	O2("Q", 1, 1, 2, Q), O2("W", 1, 3, 2, W), O2("E", 1, 5, 2, E), O2("R", 1, 7, 2, R), O2("T", 1, 9, 2, T), \
	O2("YES", 1, 11, 2, YES), O2("U", 1, 13, 2, U), O2("I", 1, 15, 2, I), O2("O", 1, 17, 2, O), O2("P", 1, 19, 2, P), \
	O2(times, 1, 21, 2, TIMES), \
	O2("A", 2, 2, 2, A), O2("S", 2, 4, 2, S), O2("D", 2, 6, 2, D), O2("F", 2, 8, 2, F), O2("G", 2, 10, 2, G), \
	O2("H", 2, 12, 2, H), O2("J", 2, 14, 2, J), O2("K", 2, 16, 2, K), O2("L", 2, 18, 2, L), O2(divide, 2, 20, 2, DIVIDE), \
	O2(equals, 2, 22, 2, EQUALS), \
	O2("Z", 3, 3, 2, Z), O2("X", 3, 5, 2, X), O2("C", 3, 7, 2, C), O2("V", 3, 9, 2, V), O2("B", 3, 11, 2, B), \
	O2("NO", 3, 13, 2, NO), O2("M", 3, 15, 2, M), O2(period, 3, 17, 2, PERIOD), O2("?", 3, 19, 2, QUESTION), \
	O2(clear, 3, 21, 3, CLEAR), \
	O2("SPACE", 4, 4, 12, SPACE), O2(enter, 4, 16, 6, ENTER)
#define O2_MORE \
	O2("LOCK", 5, 0, 4, LOCK), O2("SHIFT\n\1", 5, 4, 4, SHIFT), O2("CNTL", 5, 8, 4, CONTROL), O2("ESC", 5, 12, 4, ESCAPE), \
	O2("BREAK", 5, 16, 4, BREAK)
static const struct OskKey o2Keyboard[] = { O2_DIGITS, O2_ROWS("+", "-", "*", "/", "=", ".", "CLEAR", "ENTER") };
static const struct OskKey o2PlusKeyboard[] = {
	O2_PLUS_DIGITS, O2_ROWS("+\n^", "-\n~", "*\nHOME", "/\n{", "=\n}", ".", "CLEAR\n;", "ENTER\n_"), O2_MORE,
	O2("RET", 5, 20, 4, RETURN),
	O2(":\n*", 6, 0, 2, COLON), O2("|\n@", 6, 2, 2, BAR), O2("]\n[", 6, 4, 2, BRACKET), O2("\"\n\3", 6, 6, 2, UMLAUT),
	O2(",\n/", 6, 8, 2, COMMA), O2("<\n>", 6, 10, 2, LESS),
};
#define O3(label, x, code) KEY(label, 6, x, 2, OSK_O2, O3_KEY_##code)
static const struct OskKey o3Keyboard[] = {
	O3_DIGITS, O2_ROWS("+", "-", "*", "/", "=", ".\n>", "CLEAR", "ENTER"), O2_MORE,
	O3("]\n\6", 0, RIGHT_BRACKET), O3(",\n<", 2, COMMA), O3(";\n:", 4, SEMICOLON), O3("-\n_", 6, MINUS), O3("'\n\"", 8, QUOTE),
	O3("[\n\5", 10, LEFT_BRACKET), O3("=\n+", 12, EQUALS),
};
const struct OskPage oskO2Keyboard = PAGE("KEYBOARD", o2Keyboard, "CLEAR", "ENTER");
const struct OskPage oskO2PlusKeyboard = PAGE("KEYBOARD", o2PlusKeyboard, "CLEAR", "ENTER");
// The same with the Home Computer Module in, whose BASIC takes its lines by RET
const struct OskPage oskO2BasicKeyboard = PAGE("KEYBOARD", o2PlusKeyboard, "CLEAR", "RET");
const struct OskPage oskO3Keyboard = PAGE("KEYBOARD", o3Keyboard, "CLEAR", "ENTER");

// The Arcadia 2001's and the VC 4000's keypads (Enter and Clear the other way round on the VC 4000)
#define PAD12(t, P, left, right) \
	KEY("1", 0, 0, 2, t, P##1), KEY("2", 0, 2, 2, t, P##2), KEY("3", 0, 4, 2, t, P##3), \
	KEY("4", 1, 0, 2, t, P##4), KEY("5", 1, 2, 2, t, P##5), KEY("6", 1, 4, 2, t, P##6), \
	KEY("7", 2, 0, 2, t, P##7), KEY("8", 2, 2, 2, t, P##8), KEY("9", 2, 4, 2, t, P##9), \
	KEY(#left, 3, 0, 2, t, P##left), KEY("0", 3, 2, 2, t, P##0), KEY(#right, 3, 4, 2, t, P##right)
static const struct OskKey arcPad1[] = { PAD12(OSK_ARC1, ARC_KEY_, CLEAR, ENTER) };
static const struct OskKey arcPad2[] = { PAD12(OSK_ARC2, ARC_KEY_, CLEAR, ENTER) };
static const struct OskKey vcPad1[] = { PAD12(OSK_VC1, VC_KEY_, ENTER, CLEAR) };
static const struct OskKey vcPad2[] = { PAD12(OSK_VC2, VC_KEY_, ENTER, CLEAR) };
const struct OskPage oskArcPad1 = PAGE("KEYPAD 1", arcPad1, "CLEAR", "ENTER");
const struct OskPage oskArcPad2 = PAGE("KEYPAD 2", arcPad2, "CLEAR", "ENTER");
const struct OskPage oskVcPad1 = PAGE("KEYPAD 1", vcPad1, "CLEAR", "ENTER");
const struct OskPage oskVcPad2 = PAGE("KEYPAD 2", vcPad2, "CLEAR", "ENTER");

// The Elektor TV Games Computer's keyboard as on its board; Reset goes to the monitor, UC and LC its unmarked keys, UC the
// one programs take as the way back to the monitor. The keys are where the VC 4000's keypads' are read.
#define ELEK1(label, row, x, width, key) KEY(label, row, x, width, OSK_VC1, VC_KEY_##key)
#define ELEK2(label, row, x, key) KEY(label, row, x, 2, OSK_VC2, VC_KEY_##key)
static const struct OskKey elektorKeys[] = {
	KEY("UC", 0, 0, 4, OSK_VC_PANEL, VC_ELEKTOR_UC), ELEK1("RCAS", 0, 4, 3, 1), ELEK1("WCAS", 0, 7, 3, 2),
	ELEK1("C", 0, 10, 2, 3), ELEK2("D", 0, 12, 1), ELEK2("E", 0, 14, 2), ELEK2("F", 0, 16, 3),
	KEY("START", 1, 0, 4, OSK_VC_PANEL, VC_START), ELEK1("BP", 1, 4, 3, 4), ELEK1("REG", 1, 7, 3, 5),
	ELEK1("8", 1, 10, 2, 6), ELEK2("9", 1, 12, 4), ELEK2("A", 1, 14, 5), ELEK2("B", 1, 16, 6),
	KEY("LC", 2, 0, 4, OSK_VC_PANEL, VC_ELEKTOR_LC), ELEK1("PC", 2, 4, 3, 7), ELEK1("MEM", 2, 7, 3, 8),
	ELEK1("4", 2, 10, 2, 9), ELEK2("5", 2, 12, 7), ELEK2("6", 2, 14, 8), ELEK2("7", 2, 16, 9),
	KEY("RESET", 3, 0, 4, OSK_VC_RESET, 0), ELEK1("-", 3, 4, 3, ENTER), ELEK1("+", 3, 7, 3, 0),
	ELEK1("0", 3, 10, 2, CLEAR), ELEK2("1", 3, 12, ENTER), ELEK2("2", 3, 14, 0), ELEK2("3", 3, 16, CLEAR),
};
const struct OskPage oskElektorKeys = PAGE("KEYBOARD", elektorKeys, NULL, NULL);

// The Palladium's 16 keys by their numbers: 13 to 16 in a row above the Arcadia's twelve places
#define PALLADIUM(t) \
	KEY("13", 0, 0, 2, t, ARC_KEY_13), KEY("14", 0, 2, 2, t, ARC_KEY_14), KEY("15", 0, 4, 2, t, ARC_KEY_15), \
	KEY("16", 0, 6, 2, t, ARC_KEY_16), \
	KEY("1", 1, 1, 2, t, ARC_KEY_1), KEY("2", 1, 3, 2, t, ARC_KEY_2), KEY("3", 1, 5, 2, t, ARC_KEY_3), \
	KEY("4", 2, 1, 2, t, ARC_KEY_4), KEY("5", 2, 3, 2, t, ARC_KEY_5), KEY("6", 2, 5, 2, t, ARC_KEY_6), \
	KEY("7", 3, 1, 2, t, ARC_KEY_7), KEY("8", 3, 3, 2, t, ARC_KEY_8), KEY("9", 3, 5, 2, t, ARC_KEY_9), \
	KEY("10", 4, 1, 2, t, ARC_KEY_CLEAR), KEY("11", 4, 3, 2, t, ARC_KEY_0), KEY("12", 4, 5, 2, t, ARC_KEY_ENTER)
static const struct OskKey palladiumPad1[] = { PALLADIUM(OSK_ARC1) };
static const struct OskKey palladiumPad2[] = { PALLADIUM(OSK_ARC2) };
const struct OskPage oskPalladiumPad1 = PAGE("KEYPAD 1", palladiumPad1, NULL, NULL);
const struct OskPage oskPalladiumPad2 = PAGE("KEYPAD 2", palladiumPad2, NULL, NULL);

// The Channel F's console buttons, 1 to 4
static const struct OskKey chfConsole[] = {
	KEY("TIME", 0, 0, 2, OSK_CHF, CHF_TIME), KEY("HOLD", 0, 2, 2, OSK_CHF, CHF_HOLD),
	KEY("MODE", 0, 4, 2, OSK_CHF, CHF_MODE), KEY("START", 0, 6, 2, OSK_CHF, CHF_START),
};
const struct OskPage oskChfConsole = PAGE("CONSOLE", chfConsole, NULL, NULL);

// The Astrocade's keypad, its 24 keys in the six rows of four the console has (as its scan reads them)
#define ASTRO(label, row, x, code) KEY(label, row, x, 2, OSK_ASTRO, ASTRO_KEY_##code)
static const struct OskKey astroKeypad[] = {
	ASTRO("C", 0, 0, C), ASTRO("^", 0, 2, UP), ASTRO("~", 0, 4, DOWN), ASTRO("%", 0, 6, PERCENT),
	ASTRO("MR", 1, 0, MR), ASTRO("MS", 1, 2, MS), ASTRO("CH", 1, 4, CH), ASTRO("/", 1, 6, DIVIDE),
	ASTRO("7", 2, 0, 7), ASTRO("8", 2, 2, 8), ASTRO("9", 2, 4, 9), ASTRO("*", 2, 6, TIMES),
	ASTRO("4", 3, 0, 4), ASTRO("5", 3, 2, 5), ASTRO("6", 3, 4, 6), ASTRO("-", 3, 6, MINUS),
	ASTRO("1", 4, 0, 1), ASTRO("2", 4, 2, 2), ASTRO("3", 4, 4, 3), ASTRO("+", 4, 6, PLUS),
	ASTRO("CE", 5, 0, CE), ASTRO("0", 5, 2, 0), ASTRO(".", 5, 4, POINT), ASTRO("=", 5, 6, EQUALS),
};
const struct OskPage oskAstroKeypad = PAGE("KEYPAD", astroKeypad, "CE", NULL);

// The Studio II's two keypads, 1 to 9 and 0 below them
#define S2_PAD(t) \
	KEY("1", 0, 0, 2, t, S2_KEY(1)), KEY("2", 0, 2, 2, t, S2_KEY(2)), KEY("3", 0, 4, 2, t, S2_KEY(3)), \
	KEY("4", 1, 0, 2, t, S2_KEY(4)), KEY("5", 1, 2, 2, t, S2_KEY(5)), KEY("6", 1, 4, 2, t, S2_KEY(6)), \
	KEY("7", 2, 0, 2, t, S2_KEY(7)), KEY("8", 2, 2, 2, t, S2_KEY(8)), KEY("9", 2, 4, 2, t, S2_KEY(9)), \
	KEY("0", 3, 2, 2, t, S2_KEY(0))
static const struct OskKey s2PadA[] = { S2_PAD(OSK_S2A) };
static const struct OskKey s2PadB[] = { S2_PAD(OSK_S2B) };
const struct OskPage oskS2PadA = PAGE("KEYPAD A", s2PadA, NULL, NULL);
const struct OskPage oskS2PadB = PAGE("KEYPAD B", s2PadB, NULL, NULL);

// The Super Cassette Vision's keypad and its Pause button
static const struct OskKey scvKeypad[] = {
	KEY("1", 0, 0, 2, OSK_SCV, 1u << 1), KEY("2", 0, 2, 2, OSK_SCV, 1u << 2), KEY("3", 0, 4, 2, OSK_SCV, 1u << 3),
	KEY("4", 1, 0, 2, OSK_SCV, 1u << 4), KEY("5", 1, 2, 2, OSK_SCV, 1u << 5), KEY("6", 1, 4, 2, OSK_SCV, 1u << 6),
	KEY("7", 2, 0, 2, OSK_SCV, 1u << 7), KEY("8", 2, 2, 2, OSK_SCV, 1u << 8), KEY("9", 2, 4, 2, OSK_SCV, 1u << 9),
	KEY("CL", 3, 0, 2, OSK_SCV, SCV_KEY_CL), KEY("0", 3, 2, 2, OSK_SCV, 1u << 0), KEY("EN", 3, 4, 2, OSK_SCV, SCV_KEY_EN),
	KEY("PAUSE", 4, 0, 6, OSK_SCV_PAUSE, 1),
};
const struct OskPage oskScvKeypad = PAGE("KEYPAD", scvKeypad, "CL", "EN");

// The Cassette Vision's four knobs, each turned left or right while its key is held: the code is the
// knob, plus 0x10 to turn it right
static const struct OskKey cvKnobs[] = {
	KEY("UL<", 0, 0, 2, OSK_CV_KNOB, CV_KNOB_UL), KEY("UL>", 0, 2, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_UL),
	KEY("UR<", 0, 4, 2, OSK_CV_KNOB, CV_KNOB_UR), KEY("UR>", 0, 6, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_UR),
	KEY("LL<", 1, 0, 2, OSK_CV_KNOB, CV_KNOB_LL), KEY("LL>", 1, 2, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_LL),
	KEY("LR<", 1, 4, 2, OSK_CV_KNOB, CV_KNOB_LR), KEY("LR>", 1, 6, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_LR),
};
const struct OskPage oskCvKnobs = PAGE("KNOBS", cvKnobs, NULL, NULL);

// Notes on what's inferred here:
// - The keys' positions are the consoles' as near as rows of half-key steps allow. The ECS's, the
//   Keyboard Component's and the Odyssey²'s keyboards are laid out in typewriter order with each
//   console's own legends (the Odyssey²'s YES, NO, CLEAR and ENTER where its keyboard has them), but
//   their staggers and the widths of the wide keys are approximate, not measured from the consoles.
// - The Palladium's 16-key pads are drawn as the Arcadia's 12 keys with the four extra keys in a row
//   above them; where the four sit on the real controller wasn't found.
// - The Cassette Vision's knobs have no keys at all; their page turns a knob 4 steps a frame (as the
//   stick does pushed halfway) while its key is held.
