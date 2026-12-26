/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "osk.h"

#include "intv/intv.h"
#include "o2/o2.h"
#include "arcadia/arcadia.h"
#include "vc4000/vc4000.h"
#include "channelf/channelf.h"
#include "astrocade/astrocade.h"
#include "studio2/studio2.h"
#include "scv/scv.h"
#include "cv/cv.h"

#include <string.h>

// The on-screen keypad. Each console's keys are laid out as its keypads and keyboards have them, in rows
// of keys whose places and widths are counted in half keys. Labels are in capitals, digits and signs;
// ^ ~ { } are the arrows up, down, left and right, & is the divide sign, * the times sign and " the
// umlaut.

#define KEY(label, row, x, width, target, code) { label, row, x, width, target, code }
#define PAGE(title, keys) { title, keys, sizeof(keys) / sizeof(*keys) }

// The Intellivision's hand controller's keypad, as on the controller
#define INTV_PAD(t) \
	KEY("1", 0, 0, 2, t, INTV_KEY_1), KEY("2", 0, 2, 2, t, INTV_KEY_2), KEY("3", 0, 4, 2, t, INTV_KEY_3), \
	KEY("4", 1, 0, 2, t, INTV_KEY_4), KEY("5", 1, 2, 2, t, INTV_KEY_5), KEY("6", 1, 4, 2, t, INTV_KEY_6), \
	KEY("7", 2, 0, 2, t, INTV_KEY_7), KEY("8", 2, 2, 2, t, INTV_KEY_8), KEY("9", 2, 4, 2, t, INTV_KEY_9), \
	KEY("CLEAR", 3, 0, 2, t, INTV_KEY_CLEAR), KEY("0", 3, 2, 2, t, INTV_KEY_0), KEY("ENTER", 3, 4, 2, t, INTV_KEY_ENTER)
static const struct OskKey intvPad1[] = { INTV_PAD(OSK_INTV_PAD1) };
static const struct OskKey intvPad2[] = { INTV_PAD(OSK_INTV_PAD2) };
const struct OskPage oskIntvPad1 = PAGE("CONTROLLER 1", intvPad1);
const struct OskPage oskIntvPad2 = PAGE("CONTROLLER 2", intvPad2);

// The ECS's typing keyboard: its 49 keys in typewriter rows (CTL, SHF and RTN its CTL, SHIFT and RTN)
#define ECS(label, row, x, code) KEY(label, row, x, 2, OSK_ECS, INTV_ECS_##code)
static const struct OskKey ecsKeyboard[] = {
	ECS("ESC", 0, 0, ESC), ECS("1", 0, 2, 1), ECS("2", 0, 4, 2), ECS("3", 0, 6, 3), ECS("4", 0, 8, 4), ECS("5", 0, 10, 5),
	ECS("6", 0, 12, 6), ECS("7", 0, 14, 7), ECS("8", 0, 16, 8), ECS("9", 0, 18, 9), ECS("0", 0, 20, 0),
	ECS("CTL", 1, 0, CTL), ECS("Q", 1, 2, Q), ECS("W", 1, 4, W), ECS("E", 1, 6, E), ECS("R", 1, 8, R), ECS("T", 1, 10, T),
	ECS("Y", 1, 12, Y), ECS("U", 1, 14, U), ECS("I", 1, 16, I), ECS("O", 1, 18, O), ECS("P", 1, 20, P), ECS("^", 1, 22, UP),
	ECS("{", 2, 0, LEFT), ECS("A", 2, 2, A), ECS("S", 2, 4, S), ECS("D", 2, 6, D), ECS("F", 2, 8, F), ECS("G", 2, 10, G),
	ECS("H", 2, 12, H), ECS("J", 2, 14, J), ECS("K", 2, 16, K), ECS("L", 2, 18, L), ECS(";", 2, 20, SEMICOLON),
	ECS("}", 2, 22, RIGHT),
	ECS("SHF", 3, 0, SHIFT), ECS("Z", 3, 2, Z), ECS("X", 3, 4, X), ECS("C", 3, 6, C), ECS("V", 3, 8, V), ECS("B", 3, 10, B),
	ECS("N", 3, 12, N), ECS("M", 3, 14, M), ECS(",", 3, 16, COMMA), ECS(".", 3, 18, PERIOD), ECS("~", 3, 20, DOWN),
	ECS("RTN", 3, 22, RETURN),
	KEY("SPACE", 4, 6, 12, OSK_ECS, INTV_ECS_SPACE),
};
const struct OskPage oskEcsKeyboard = PAGE("ECS KEYBOARD", ecsKeyboard);

// The ECS's music keyboard, an octave to a row from its lowest C (each C named with its octave); the
// code is the note, from 0
#define NOTE(name, octave, i) KEY(name, (octave) - 2, 2 * (i), 2, OSK_SYNTH, ((octave) - 2) * 12 + (i))
#define OCTAVE(n) NOTE("C" #n, n, 0), NOTE("C#", n, 1), NOTE("D", n, 2), NOTE("D#", n, 3), NOTE("E", n, 4), \
	NOTE("F", n, 5), NOTE("F#", n, 6), NOTE("G", n, 7), NOTE("G#", n, 8), NOTE("A", n, 9), NOTE("A#", n, 10), \
	NOTE("B", n, 11)
static const struct OskKey synth[] = { OCTAVE(2), OCTAVE(3), OCTAVE(4), OCTAVE(5), NOTE("C6", 6, 0) };
const struct OskPage oskSynth = PAGE("MUSIC KEYBOARD", synth);

// The Keyboard Component's keyboard (CLEAR its CLEAR SCREEN, RPT its REPEAT)
#define KC(label, row, x, width, code) KEY(label, row, x, width, OSK_KC, INTV_KC_##code)
static const struct OskKey kcKeyboard[] = {
	KC("ESC", 0, 0, 2, ESC), KC("1", 0, 2, 2, 1), KC("2", 0, 4, 2, 2), KC("3", 0, 6, 2, 3), KC("4", 0, 8, 2, 4),
	KC("5", 0, 10, 2, 5), KC("6", 0, 12, 2, 6), KC("7", 0, 14, 2, 7), KC("8", 0, 16, 2, 8), KC("9", 0, 18, 2, 9),
	KC("0", 0, 20, 2, 0), KC("-", 0, 22, 2, MINUS), KC("=", 0, 24, 2, EQUALS), KC("DEL", 0, 26, 2, DEL),
	KC("TAB", 1, 0, 3, TAB), KC("Q", 1, 3, 2, Q), KC("W", 1, 5, 2, W), KC("E", 1, 7, 2, E), KC("R", 1, 9, 2, R),
	KC("T", 1, 11, 2, T), KC("Y", 1, 13, 2, Y), KC("U", 1, 15, 2, U), KC("I", 1, 17, 2, I), KC("O", 1, 19, 2, O),
	KC("P", 1, 21, 2, P), KC("[", 1, 23, 2, LEFT_BRACKET), KC("]", 1, 25, 2, RIGHT_BRACKET),
	KC("CTRL", 2, 0, 3, CTRL), KC("A", 2, 3, 2, A), KC("S", 2, 5, 2, S), KC("D", 2, 7, 2, D), KC("F", 2, 9, 2, F),
	KC("G", 2, 11, 2, G), KC("H", 2, 13, 2, H), KC("J", 2, 15, 2, J), KC("K", 2, 17, 2, K), KC("L", 2, 19, 2, L),
	KC(";", 2, 21, 2, SEMICOLON), KC("'", 2, 23, 2, QUOTE), KC("RETURN", 2, 25, 3, RETURN),
	KC("SHIFT", 3, 0, 5, SHIFT), KC("Z", 3, 5, 2, Z), KC("X", 3, 7, 2, X), KC("C", 3, 9, 2, C), KC("V", 3, 11, 2, V),
	KC("B", 3, 13, 2, B), KC("N", 3, 15, 2, N), KC("M", 3, 17, 2, M), KC(",", 3, 19, 2, COMMA), KC(".", 3, 21, 2, PERIOD),
	KC("/", 3, 23, 2, SLASH), KC("^", 3, 25, 2, UP),
	KC("LOCK", 4, 0, 4, LOCK), KC("RPT", 4, 4, 4, REPEAT), KC("SPACE", 4, 8, 10, SPACE), KC("CLEAR", 4, 18, 4, CLEAR),
	KC("{", 4, 22, 2, LEFT), KC("~", 4, 24, 2, DOWN), KC("}", 4, 26, 2, RIGHT),
};
const struct OskPage oskKcKeyboard = PAGE("KEYBOARD", kcKeyboard);

// The Odyssey²'s keyboard: digits, then the letters in typewriter rows (YES and NO on the Y and the N)
// with the signs at the ends, Space, Clear and Enter; the Videopac+ and the Odyssey³ add two rows
#define O2(label, row, x, width, code) KEY(label, row, x, width, OSK_O2, O2_KEY_##code)
#define O2_ROWS \
	O2("0", 0, 0, 2, 0), O2("1", 0, 2, 2, 1), O2("2", 0, 4, 2, 2), O2("3", 0, 6, 2, 3), O2("4", 0, 8, 2, 4), \
	O2("5", 0, 10, 2, 5), O2("6", 0, 12, 2, 6), O2("7", 0, 14, 2, 7), O2("8", 0, 16, 2, 8), O2("9", 0, 18, 2, 9), \
	O2("+", 0, 20, 2, PLUS), O2("-", 0, 22, 2, MINUS), \
	O2("Q", 1, 1, 2, Q), O2("W", 1, 3, 2, W), O2("E", 1, 5, 2, E), O2("R", 1, 7, 2, R), O2("T", 1, 9, 2, T), \
	O2("YES", 1, 11, 2, YES), O2("U", 1, 13, 2, U), O2("I", 1, 15, 2, I), O2("O", 1, 17, 2, O), O2("P", 1, 19, 2, P), \
	O2("*", 1, 21, 2, TIMES), \
	O2("A", 2, 2, 2, A), O2("S", 2, 4, 2, S), O2("D", 2, 6, 2, D), O2("F", 2, 8, 2, F), O2("G", 2, 10, 2, G), \
	O2("H", 2, 12, 2, H), O2("J", 2, 14, 2, J), O2("K", 2, 16, 2, K), O2("L", 2, 18, 2, L), O2("&", 2, 20, 2, DIVIDE), \
	O2("=", 2, 22, 2, EQUALS), \
	O2("Z", 3, 3, 2, Z), O2("X", 3, 5, 2, X), O2("C", 3, 7, 2, C), O2("V", 3, 9, 2, V), O2("B", 3, 11, 2, B), \
	O2("NO", 3, 13, 2, NO), O2("M", 3, 15, 2, M), O2(".", 3, 17, 2, PERIOD), O2("?", 3, 19, 2, QUESTION), \
	O2("CLEAR", 3, 21, 3, CLEAR), \
	O2("SPACE", 4, 4, 12, SPACE), O2("ENTER", 4, 16, 6, ENTER)
#define O2_MORE \
	O2("LOCK", 5, 0, 4, LOCK), O2("SHIFT", 5, 4, 4, SHIFT), O2("CNTL", 5, 8, 4, CONTROL), O2("ESC", 5, 12, 4, ESCAPE), \
	O2("BREAK", 5, 16, 4, BREAK)
static const struct OskKey o2Keyboard[] = { O2_ROWS };
static const struct OskKey o2PlusKeyboard[] = {
	O2_ROWS, O2_MORE, O2("RET", 5, 20, 4, RETURN),
	O2(":", 6, 0, 2, COLON), O2("|", 6, 2, 2, BAR), O2("]", 6, 4, 2, BRACKET), O2("\"", 6, 6, 2, UMLAUT),
	O2(",", 6, 8, 2, COMMA), O2("<", 6, 10, 2, LESS),
};
#define O3(label, x, code) KEY(label, 6, x, 2, OSK_O2, O3_KEY_##code)
static const struct OskKey o3Keyboard[] = {
	O2_ROWS, O2_MORE,
	O3("]", 0, RIGHT_BRACKET), O3(",", 2, COMMA), O3(";", 4, SEMICOLON), O3("-", 6, MINUS), O3("'", 8, QUOTE),
	O3("[", 10, LEFT_BRACKET), O3("=", 12, EQUALS),
};
const struct OskPage oskO2Keyboard = PAGE("KEYBOARD", o2Keyboard);
const struct OskPage oskO2PlusKeyboard = PAGE("KEYBOARD", o2PlusKeyboard);
const struct OskPage oskO3Keyboard = PAGE("KEYBOARD", o3Keyboard);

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
const struct OskPage oskArcPad1 = PAGE("KEYPAD 1", arcPad1);
const struct OskPage oskArcPad2 = PAGE("KEYPAD 2", arcPad2);
const struct OskPage oskVcPad1 = PAGE("KEYPAD 1", vcPad1);
const struct OskPage oskVcPad2 = PAGE("KEYPAD 2", vcPad2);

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
const struct OskPage oskElektorKeys = PAGE("KEYBOARD", elektorKeys);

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
const struct OskPage oskPalladiumPad1 = PAGE("KEYPAD 1", palladiumPad1);
const struct OskPage oskPalladiumPad2 = PAGE("KEYPAD 2", palladiumPad2);

// The Channel F's console buttons, 1 to 4
static const struct OskKey chfConsole[] = {
	KEY("TIME", 0, 0, 2, OSK_CHF, CHF_TIME), KEY("HOLD", 0, 2, 2, OSK_CHF, CHF_HOLD),
	KEY("MODE", 0, 4, 2, OSK_CHF, CHF_MODE), KEY("START", 0, 6, 2, OSK_CHF, CHF_START),
};
const struct OskPage oskChfConsole = PAGE("CONSOLE", chfConsole);

// The Astrocade's keypad, its 24 keys in the six rows of four the console has (as its scan reads them)
#define ASTRO(label, row, x, code) KEY(label, row, x, 2, OSK_ASTRO, ASTRO_KEY_##code)
static const struct OskKey astroKeypad[] = {
	ASTRO("C", 0, 0, C), ASTRO("^", 0, 2, UP), ASTRO("~", 0, 4, DOWN), ASTRO("%", 0, 6, PERCENT),
	ASTRO("MR", 1, 0, MR), ASTRO("MS", 1, 2, MS), ASTRO("CH", 1, 4, CH), ASTRO("&", 1, 6, DIVIDE),
	ASTRO("7", 2, 0, 7), ASTRO("8", 2, 2, 8), ASTRO("9", 2, 4, 9), ASTRO("*", 2, 6, TIMES),
	ASTRO("4", 3, 0, 4), ASTRO("5", 3, 2, 5), ASTRO("6", 3, 4, 6), ASTRO("-", 3, 6, MINUS),
	ASTRO("1", 4, 0, 1), ASTRO("2", 4, 2, 2), ASTRO("3", 4, 4, 3), ASTRO("+", 4, 6, PLUS),
	ASTRO("CE", 5, 0, CE), ASTRO("0", 5, 2, 0), ASTRO(".", 5, 4, POINT), ASTRO("=", 5, 6, EQUALS),
};
const struct OskPage oskAstroKeypad = PAGE("KEYPAD", astroKeypad);

// The Studio II's two keypads, 1 to 9 and 0 below them
#define S2_PAD(t) \
	KEY("1", 0, 0, 2, t, S2_KEY(1)), KEY("2", 0, 2, 2, t, S2_KEY(2)), KEY("3", 0, 4, 2, t, S2_KEY(3)), \
	KEY("4", 1, 0, 2, t, S2_KEY(4)), KEY("5", 1, 2, 2, t, S2_KEY(5)), KEY("6", 1, 4, 2, t, S2_KEY(6)), \
	KEY("7", 2, 0, 2, t, S2_KEY(7)), KEY("8", 2, 2, 2, t, S2_KEY(8)), KEY("9", 2, 4, 2, t, S2_KEY(9)), \
	KEY("0", 3, 2, 2, t, S2_KEY(0))
static const struct OskKey s2PadA[] = { S2_PAD(OSK_S2A) };
static const struct OskKey s2PadB[] = { S2_PAD(OSK_S2B) };
const struct OskPage oskS2PadA = PAGE("KEYPAD A", s2PadA);
const struct OskPage oskS2PadB = PAGE("KEYPAD B", s2PadB);

// The Super Cassette Vision's keypad and its Pause button
static const struct OskKey scvKeypad[] = {
	KEY("1", 0, 0, 2, OSK_SCV, 1u << 1), KEY("2", 0, 2, 2, OSK_SCV, 1u << 2), KEY("3", 0, 4, 2, OSK_SCV, 1u << 3),
	KEY("4", 1, 0, 2, OSK_SCV, 1u << 4), KEY("5", 1, 2, 2, OSK_SCV, 1u << 5), KEY("6", 1, 4, 2, OSK_SCV, 1u << 6),
	KEY("7", 2, 0, 2, OSK_SCV, 1u << 7), KEY("8", 2, 2, 2, OSK_SCV, 1u << 8), KEY("9", 2, 4, 2, OSK_SCV, 1u << 9),
	KEY("CL", 3, 0, 2, OSK_SCV, SCV_KEY_CL), KEY("0", 3, 2, 2, OSK_SCV, 1u << 0), KEY("EN", 3, 4, 2, OSK_SCV, SCV_KEY_EN),
	KEY("PAUSE", 4, 0, 6, OSK_SCV_PAUSE, 1),
};
const struct OskPage oskScvKeypad = PAGE("KEYPAD", scvKeypad);

// The Cassette Vision's four knobs, each turned left or right while its key is held: the code is the
// knob, plus 0x10 to turn it right
static const struct OskKey cvKnobs[] = {
	KEY("UL<", 0, 0, 2, OSK_CV_KNOB, CV_KNOB_UL), KEY("UL>", 0, 2, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_UL),
	KEY("UR<", 0, 4, 2, OSK_CV_KNOB, CV_KNOB_UR), KEY("UR>", 0, 6, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_UR),
	KEY("LL<", 1, 0, 2, OSK_CV_KNOB, CV_KNOB_LL), KEY("LL>", 1, 2, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_LL),
	KEY("LR<", 1, 4, 2, OSK_CV_KNOB, CV_KNOB_LR), KEY("LR>", 1, 6, 2, OSK_CV_KNOB, 0x10 | CV_KNOB_LR),
};
const struct OskPage oskCvKnobs = PAGE("KNOBS", cvKnobs);

// --- What it keeps ---

enum { NONE = 0xFF, KEYS_MOST = 128, REPEAT_DELAY = 15, REPEAT_RATE = 4 };

static const struct OskPage* pages[OSK_PAGES_MOST];
static unsigned pageCount;
static unsigned firstKey[OSK_PAGES_MOST + 1];

// Whether it's open, its page, whether pad 1 waits to be let go after closing, the frames to a held
// direction's next step, the key pressed (from all pages' keys counted in order), the buttons held last
// frame, the highlighted key on each page and the keys latched
static struct {
	uint8_t open, page, swallow, repeat, pressing;
	uint16_t held;
	uint8_t cursor[OSK_PAGES_MOST];
	uint8_t latched[KEYS_MOST / 8];
} s;

static void closed(void) {
	memset(&s, 0, sizeof(s));
	s.pressing = NONE;
}

void oskUse(const struct OskPage* const* given, unsigned count) {
	count = count > OSK_PAGES_MOST ? OSK_PAGES_MOST : count;
	bool same = count == pageCount;
	for (unsigned i = 0; same && i < count; i++) {
		same = given[i] == pages[i];
	}
	for (unsigned i = 0; i < count; i++) {
		pages[i] = given[i];
	}
	pageCount = count;
	firstKey[0] = 0;
	for (unsigned i = 0; i < count; i++) {
		unsigned const next = firstKey[i] + pages[i]->count;
		firstKey[i + 1] = next > KEYS_MOST ? KEYS_MOST : next;
	}
	// A console without pages is closed too, so its state reads as it does after a load
	if (!same || !count) {
		closed();
	}
}

bool oskHas(void) {
	return pageCount != 0;
}

bool oskOpen(void) {
	return s.open;
}

bool oskTakesPad(void) {
	return s.open || s.swallow;
}

static unsigned keysOn(unsigned page) {
	return firstKey[page + 1] - firstKey[page];
}

static const struct OskKey* keyAt(unsigned page, unsigned i) {
	return &pages[page]->keys[i];
}

// The key beside the highlighted one: dx -1 or 1 along its row (round to the other end), dy -1 or 1 the
// nearest to its middle in the row above or below (round to the bottom or top)
static unsigned beside(unsigned page, unsigned at, int dx, int dy) {
	unsigned const n = keysOn(page);
	const struct OskKey* const k = keyAt(page, at);
	if (dx) {
		unsigned first = at, last = at;
		while (first > 0 && keyAt(page, first - 1)->row == k->row) first--;
		while (last + 1 < n && keyAt(page, last + 1)->row == k->row) last++;
		return dx < 0 ? (at == first ? last : at - 1) : (at == last ? first : at + 1);
	}
	unsigned rows = 0;
	for (unsigned i = 0; i < n; i++) {
		rows = keyAt(page, i)->row + 1u > rows ? keyAt(page, i)->row + 1u : rows;
	}
	unsigned const row = (k->row + rows + (unsigned) dy) % rows;
	int const middle = 2 * k->x + k->width;
	unsigned best = at;
	int bestDistance = 1 << 30;
	for (unsigned i = 0; i < n; i++) {
		const struct OskKey* const o = keyAt(page, i);
		int const d = 2 * o->x + o->width - middle;
		if (o->row == row && (d < 0 ? -d : d) < bestDistance) {
			best = i;
			bestDistance = d < 0 ? -d : d;
		}
	}
	return best;
}

void oskUpdate(unsigned buttons) {
	unsigned const pressed = buttons & ~(unsigned) s.held;
	s.held = (uint16_t) buttons;
	if (!s.open) {
		if (s.swallow && !buttons) {
			s.swallow = 0;
		}
		if ((pressed & OSK_TOGGLE) && !s.swallow) {
			s.open = 1;
			s.swallow = 0;
			s.pressing = NONE;
		}
		return;
	}
	if (pressed & OSK_TOGGLE) {
		// Closed: latched keys let go, and pad 1 the game's again once its buttons are let go
		s.open = 0;
		s.pressing = NONE;
		memset(s.latched, 0, sizeof(s.latched));
		s.swallow = 1;
		return;
	}
	if (pressed & (OSK_PREVIOUS | OSK_NEXT)) {
		s.page = (uint8_t) ((s.page + pageCount + ((pressed & OSK_NEXT) ? 1u : pageCount - 1u)) % pageCount);
	}
	unsigned const page = s.page;
	unsigned at = s.cursor[page];
	unsigned const ways = buttons & (OSK_UP | OSK_DOWN | OSK_LEFT | OSK_RIGHT);
	bool step = false;
	if (pressed & ways) {
		step = true;
		s.repeat = REPEAT_DELAY;
	} else if (ways && s.repeat && !--s.repeat) {
		step = true;
		s.repeat = REPEAT_RATE;
	}
	if (step) {
		if (ways & (OSK_UP | OSK_DOWN)) {
			at = beside(page, at, 0, (ways & OSK_UP) ? -1 : 1);
		}
		if (ways & (OSK_LEFT | OSK_RIGHT)) {
			at = beside(page, at, (ways & OSK_LEFT) ? -1 : 1, 0);
		}
		s.cursor[page] = (uint8_t) at;
	}
	unsigned const key = firstKey[page] + at;
	if (!(buttons & OSK_PRESS)) {
		s.pressing = NONE;
	} else if (s.pressing == NONE && key < KEYS_MOST) {
		s.pressing = (uint8_t) key;
	}
	if ((pressed & OSK_LATCH) && key < KEYS_MOST) {
		s.latched[key / 8] ^= (uint8_t) (1u << (key % 8));
	}
}

static const struct OskKey* keyNumbered(unsigned key) {
	for (unsigned page = 0; page < pageCount; page++) {
		if (key < firstKey[page + 1]) {
			return keyAt(page, key - firstKey[page]);
		}
	}
	return NULL;
}

void oskForEachDown(void (*press)(const struct OskKey*)) {
	if (!s.open) {
		return;
	}
	unsigned const total = firstKey[pageCount];
	for (unsigned key = 0; key < total; key++) {
		if ((s.latched[key / 8] >> (key % 8) & 1) || key == s.pressing) {
			press(keyNumbered(key));
		}
	}
}

static const uint8_t magic[4] = { 'O', 'S', 'K', 1 };

void oskSave(uint8_t* out) {
	_Static_assert(sizeof(magic) + 5 + 2 + OSK_PAGES_MOST + KEYS_MOST / 8 <= OSK_STATE_SIZE, "the keypad's state fits");
	memset(out, 0, OSK_STATE_SIZE);
	memcpy(out, magic, sizeof(magic));
	uint8_t* p = out + sizeof(magic);
	*p++ = s.open;
	*p++ = s.page;
	*p++ = s.swallow;
	*p++ = s.repeat;
	*p++ = s.pressing;
	*p++ = (uint8_t) s.held;
	*p++ = (uint8_t) (s.held >> 8);
	memcpy(p, s.cursor, sizeof(s.cursor));
	p += sizeof(s.cursor);
	memcpy(p, s.latched, sizeof(s.latched));
}

void oskLoad(const uint8_t* in, size_t size) {
	closed();
	if (!pageCount || size < OSK_STATE_SIZE || memcmp(in, magic, sizeof(magic))) {
		return;
	}
	const uint8_t* p = in + sizeof(magic);
	// Kept in range, for a crafted state
	unsigned const total = firstKey[pageCount];
	s.open = p[0] != 0;
	s.page = (uint8_t) (p[1] < pageCount ? p[1] : 0);
	s.swallow = p[2] != 0;
	s.repeat = (uint8_t) (p[3] <= REPEAT_DELAY ? p[3] : REPEAT_DELAY);
	s.pressing = (uint8_t) (p[4] < total ? p[4] : NONE);
	s.held = (uint16_t) (p[5] | p[6] << 8);
	p += 7;
	for (unsigned i = 0; i < OSK_PAGES_MOST; i++) {
		s.cursor[i] = (uint8_t) (i < pageCount && p[i] < keysOn(i) ? p[i] : 0);
	}
	p += OSK_PAGES_MOST;
	for (unsigned key = 0; key < total; key++) {
		s.latched[key / 8] |= (uint8_t) (p[key / 8] & (1u << (key % 8)));
	}
}

// --- Drawing ---

// The labels' two sizes: the Arcadia's UVI's characters (8 by 8, its digits, letters and some signs),
// with the other signs drawn here the same way; and a small one, 3 by 5, for labels too long for a key
static const char* const moreGlyphs[][9] = {
	{ "-", "........", "........", "........", ".######.", "........", "........", "........", "........" },
	{ "=", "........", "........", ".######.", "........", ".######.", "........", "........", "........" },
	{ "/", "......##", ".....##.", "....##..", "...##...", "..##....", ".##.....", "##......", "........" },
	{ "*", "........", ".##..##.", "..####..", "...##...", "..####..", ".##..##.", "........", "........" },
	{ "&", "........", "...##...", "........", ".######.", "........", "...##...", "........", "........" },
	{ "?", "..####..", ".##..##.", ".....##.", "....##..", "...##...", "........", "...##...", "........" },
	{ ":", "........", "...##...", "...##...", "........", "...##...", "...##...", "........", "........" },
	{ ";", "........", "...##...", "...##...", "........", "...##...", "...##...", "..##....", "........" },
	{ "'", "...##...", "...##...", "..##....", "........", "........", "........", "........", "........" },
	{ "\"", ".##..##.", ".##..##.", "........", "........", "........", "........", "........", "........" },
	{ "[", "..####..", "..##....", "..##....", "..##....", "..##....", "..##....", "..####..", "........" },
	{ "]", "..####..", "....##..", "....##..", "....##..", "....##..", "....##..", "..####..", "........" },
	{ "<", "....##..", "...##...", "..##....", ".##.....", "..##....", "...##...", "....##..", "........" },
	{ ">", "..##....", "...##...", "....##..", ".....##.", "....##..", "...##...", "..##....", "........" },
	{ "|", "...##...", "...##...", "...##...", "...##...", "...##...", "...##...", "...##...", "........" },
	{ "#", ".##.##..", ".##.##..", "#######.", ".##.##..", "#######.", ".##.##..", ".##.##..", "........" },
	{ "%", ".##...##", ".##..##.", "....##..", "...##...", "..##....", ".##..##.", "##...##.", "........" },
	{ "^", "...##...", "..####..", ".######.", "...##...", "...##...", "...##...", "...##...", "........" },
	{ "~", "...##...", "...##...", "...##...", "...##...", ".######.", "..####..", "...##...", "........" },
	{ "{", "........", "..##....", ".##.....", "#######.", ".##.....", "..##....", "........", "........" },
	{ "}", "........", "....##..", ".....##.", "#######.", ".....##.", "....##..", "........", "........" },
};

// 3 by 5: a row to each 3 bits, the top row highest
#define T(a, b, c, d, e) (uint16_t) (0x8000 | a << 12 | b << 9 | c << 6 | d << 3 | e)
static const uint16_t tiny[128] = {
	[' '] = T(0, 0, 0, 0, 0),
	['0'] = T(7, 5, 5, 5, 7), ['1'] = T(2, 6, 2, 2, 7), ['2'] = T(7, 1, 7, 4, 7), ['3'] = T(7, 1, 3, 1, 7),
	['4'] = T(5, 5, 7, 1, 1), ['5'] = T(7, 4, 7, 1, 7), ['6'] = T(7, 4, 7, 5, 7), ['7'] = T(7, 1, 1, 2, 2),
	['8'] = T(7, 5, 7, 5, 7), ['9'] = T(7, 5, 7, 1, 7),
	['A'] = T(2, 5, 7, 5, 5), ['B'] = T(6, 5, 6, 5, 6), ['C'] = T(3, 4, 4, 4, 3), ['D'] = T(6, 5, 5, 5, 6),
	['E'] = T(7, 4, 6, 4, 7), ['F'] = T(7, 4, 6, 4, 4), ['G'] = T(3, 4, 5, 5, 3), ['H'] = T(5, 5, 7, 5, 5),
	['I'] = T(7, 2, 2, 2, 7), ['J'] = T(1, 1, 1, 5, 2), ['K'] = T(5, 5, 6, 5, 5), ['L'] = T(4, 4, 4, 4, 7),
	['M'] = T(5, 7, 7, 5, 5), ['N'] = T(6, 5, 5, 5, 5), ['O'] = T(2, 5, 5, 5, 2), ['P'] = T(6, 5, 6, 4, 4),
	['Q'] = T(2, 5, 5, 6, 3), ['R'] = T(6, 5, 6, 5, 5), ['S'] = T(3, 4, 2, 1, 6), ['T'] = T(7, 2, 2, 2, 2),
	['U'] = T(5, 5, 5, 5, 7), ['V'] = T(5, 5, 5, 5, 2), ['W'] = T(5, 5, 7, 7, 5), ['X'] = T(5, 5, 2, 5, 5),
	['Y'] = T(5, 5, 2, 2, 2), ['Z'] = T(7, 1, 2, 4, 7),
	['.'] = T(0, 0, 0, 0, 2), [','] = T(0, 0, 0, 2, 4), ['+'] = T(0, 2, 7, 2, 0), ['-'] = T(0, 0, 7, 0, 0),
	['='] = T(0, 7, 0, 7, 0), ['/'] = T(1, 1, 2, 4, 4), ['*'] = T(0, 5, 2, 5, 0), ['&'] = T(2, 0, 7, 0, 2),
	['?'] = T(6, 1, 2, 0, 2), [':'] = T(0, 2, 0, 2, 0), [';'] = T(0, 2, 0, 2, 4), ['\''] = T(2, 2, 0, 0, 0),
	['"'] = T(5, 5, 0, 0, 0), ['['] = T(6, 4, 4, 4, 6), [']'] = T(3, 1, 1, 1, 3), ['<'] = T(1, 2, 4, 2, 1),
	['>'] = T(4, 2, 1, 2, 4), ['|'] = T(2, 2, 2, 2, 2), ['#'] = T(2, 7, 2, 7, 2), ['%'] = T(5, 1, 2, 4, 5),
	['^'] = T(2, 7, 2, 2, 2), ['~'] = T(2, 2, 2, 7, 2), ['{'] = T(1, 3, 7, 3, 1), ['}'] = T(4, 6, 7, 6, 4),
};
#undef T

static uint8_t big[128][8];
static bool bigHas[128];

static void glyphFrom(uint8_t* bits, const char* const* rows) {
	for (int r = 0; r < 8; r++) {
		uint8_t b = 0;
		for (int c = 0; c < 8; c++) {
			if (rows[r][c] == '#') b |= (uint8_t) (0x80 >> c);
		}
		bits[r] = b;
	}
}

static void makeBig(void) {
	static bool made;
	if (made) return;
	made = true;
	static const char order[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.,+$";
	for (unsigned i = 0; order[i]; i++) {
		glyphFrom(big[(unsigned char) order[i]], arcGlyphs[0x10 + i]);
		bigHas[(unsigned char) order[i]] = true;
	}
	for (size_t i = 0; i < sizeof(moreGlyphs) / sizeof(*moreGlyphs); i++) {
		unsigned char const c = (unsigned char) moreGlyphs[i][0][0];
		glyphFrom(big[c], &moreGlyphs[i][1]);
		bigHas[c] = true;
	}
	bigHas[' '] = true;
}

// Whether a label can be drawn in the big characters in a key `width` wide
static bool fitsBig(const char* label, int width) {
	int n = 0;
	for (const char* c = label; *c; c++, n++) {
		if ((unsigned char) *c >= 128 || !bigHas[(unsigned char) *c]) return false;
	}
	return n * 8 <= width - 2;
}

static void text(uint16_t* frame, int stride, int x, int y, const char* label, bool large, uint16_t color) {
	for (const char* c = label; *c; c++) {
		unsigned const ch = (unsigned char) *c < 128 ? (unsigned char) *c : '?';
		if (large) {
			for (int r = 0; r < 8; r++) {
				for (int b = 0; b < 8; b++) {
					if (big[ch][r] >> (7 - b) & 1) frame[(y + r) * stride + x + b] = color;
				}
			}
			x += 8;
		} else {
			uint16_t const g = tiny[ch] ? tiny[ch] : tiny['?'];
			for (int r = 0; r < 5; r++) {
				for (int b = 0; b < 3; b++) {
					if (g >> (14 - r * 3 - b) & 1) frame[(y + r) * stride + x + b] = color;
				}
			}
			x += 4;
		}
	}
}

static int textWidth(const char* label, bool large) {
	int const n = (int) strlen(label);
	return large ? n * 8 - 1 : n * 4 - 1;
}

// Half and a quarter of a colour's brightness
static uint16_t half(uint16_t p) {
	return (uint16_t) ((p >> 1) & 0x7BEF);
}

enum { WHITE = 0xFFFF, BLACK = 0x0000, GREY = 0x8410, YELLOW = 0xFFE0, CYAN = 0x07FF, GREEN = 0x07E0 };

void oskDraw(uint16_t* frame, unsigned frameWidth, unsigned frameHeight) {
	if (!s.open || !pageCount) {
		return;
	}
	makeBig();
	int const width = (int) frameWidth, height = (int) frameHeight;
	unsigned const page = s.page;
	unsigned const n = keysOn(page);
	// Half a key's width: as the frame's width allows, at most 22 pixels; the rows 12 high with a big
	// label in them, else (or when that would cover more than two thirds of the picture) 9
	int halves = 0, rows = 0;
	for (unsigned i = 0; i < n; i++) {
		const struct OskKey* const k = keyAt(page, i);
		halves = k->x + k->width > halves ? k->x + k->width : halves;
		rows = k->row + 1 > rows ? k->row + 1 : rows;
	}
	int unit = (width - 4) / (halves ? halves : 1);
	unit = unit > 22 ? 22 : unit;
	bool anyBig = false;
	for (unsigned i = 0; i < n; i++) {
		anyBig = anyBig || fitsBig(keyAt(page, i)->label, keyAt(page, i)->width * unit);
	}
	int const titleHeight = 8;
	int const rowHeight = anyBig && 3 * (titleHeight + rows * 12 + 2) <= 2 * height ? 12 : 9;
	int const panelHeight = titleHeight + rows * rowHeight + 2;
	int const left = (width - unit * halves) / 2;
	int const top = height - panelHeight > 0 ? height - panelHeight : 0;
	// The game through the panel at half brightness
	for (int y = top; y < height; y++) {
		for (int x = 0; x < width; x++) {
			frame[y * width + x] = half(frame[y * width + x]);
		}
	}
	// The title, and which of how many pages
	char title[40];
	const char* const name = pages[page]->title;
	if (pageCount > 1) {
		size_t const length = strlen(name) < 30 ? strlen(name) : 30;
		memcpy(title, name, length);
		title[length] = ' ';
		title[length + 1] = (char) ('1' + page);
		title[length + 2] = '/';
		title[length + 3] = (char) ('0' + pageCount);
		title[length + 4] = 0;
	} else {
		strncpy(title, name, sizeof(title) - 1);
		title[sizeof(title) - 1] = 0;
	}
	int const titleX = left > 2 ? left : 2;
	if (titleX + textWidth(title, false) <= width) {
		text(frame, width, titleX, top + 2, title, false, WHITE);
	}
	for (unsigned i = 0; i < n; i++) {
		const struct OskKey* const k = keyAt(page, i);
		unsigned const key = firstKey[page] + i;
		bool const latched = key < KEYS_MOST && (s.latched[key / 8] >> (key % 8) & 1);
		bool const cursor = i == s.cursor[page];
		bool const down = key == s.pressing;
		int const x0 = left + k->x * unit, x1 = left + (k->x + k->width) * unit - 1;
		int const y0 = top + titleHeight + k->row * rowHeight, y1 = y0 + rowHeight - 1;
		if (x1 >= width || y1 >= height || x0 < 0) {
			continue;
		}
		uint16_t const face = down ? WHITE : cursor ? (latched ? GREEN : YELLOW) : latched ? CYAN : 0;
		for (int y = y0; y < y1; y++) {
			for (int x = x0; x < x1; x++) {
				uint16_t* const p = &frame[y * width + x];
				bool const edge = y == y0 || y == y1 - 1 || x == x0 || x == x1 - 1;
				*p = edge ? (cursor ? YELLOW : GREY) : face ? face : half(*p);
			}
		}
		bool const large = rowHeight == 12 && fitsBig(k->label, x1 - x0);
		int const w = textWidth(k->label, large), h = large ? 7 : 5;
		if (w <= x1 - x0 - 2) {
			text(frame, width, x0 + (x1 - x0 - w) / 2, y0 + (rowHeight - 1 - h) / 2, k->label, large, face ? BLACK : WHITE);
		}
	}
}

// Notes on what's inferred here:
// - The keys' positions are the consoles' as near as rows of half-key steps allow. The ECS's, the
//   Keyboard Component's and the Odyssey²'s keyboards are laid out in typewriter order with each
//   console's own legends (the Odyssey²'s YES, NO, CLEAR and ENTER where its keyboard has them), but
//   their staggers and the widths of the wide keys are approximate, not measured from the consoles.
// - The Palladium's 16-key pads are drawn as the Arcadia's 12 keys with the four extra keys in a row
//   above them; where the four sit on the real controller wasn't found.
// - The Cassette Vision's knobs have no keys at all; their page turns a knob 4 steps a frame (as the
//   stick does pushed halfway) while its key is held.
// - The 3x5 letters are drawn here for this keypad, to fit labels the 8x8 letters can't.
