/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "files.h"
#include "options.h"
#include "oskpages.h"
#include "stickdpad.h"
#include "intv/intv.h"
#include "o2/o2.h"
#include "av/av.h"
#include "arcadia/arcadia.h"
#include "vc4000/vc4000.h"
#include "pv1000/pv1000.h"
#include "channelf/channelf.h"
#include "astrocade/astrocade.h"
#include "studio2/studio2.h"
#include "vectrex/vectrex.h"
#include "vectrex/overlay.h"
#include "scv/scv.h"
#include "cv/cv.h"
#include "machine.h"

#include <zlib.h>
#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

// The libretro core: the Mattel Intellivision, with its two hand controllers on the pads. Each
// controller's disc is the D-pad (8 directions) or the left stick (all 16); its side buttons are B (the
// top ones), Y (lower left) and A (lower right); its keypad is Start (Enter), Select (Clear), L, R, L2
// and R2 (1 to 4) and the right stick, which points at the keys 1 to 9 as they're laid out, with R3 for
// 5 and L3 for 0 (X for 0 when the stick is off). The keyboard's number pad and its row of digits are the
// first controller's keypad too. A game that needs the ECS has it (or every game, by the ECS option), with
// its ROM from the system folder:
// pads 3 and 4 are its hand controllers, and the keyboard is its keyboard (the number pad staying the
// first controller's keypad); or, for a game played on its music keyboard, that: the bottom row of
// letters (Z to /) and the row above for its black keys from one C, the top row of letters (Q to ]) and
// the digits from the C an octave up, Page Up and Page Down moving both an octave.
//
// And the Magnavox Odyssey² (Philips Videopac), for a .bin that isn't an Intellivision's (whose words
// are 10 bits): its two joysticks on the pads, the D-pad or the left stick, B or A the button; Start its
// key 1 (which starts 129 of the 132 games at the BIOS's prompt, Enter only 110), Select Enter, L, R, L2
// and R2 its keys 1 to 4, L3 and R3 0 and 5 (as on the Intellivision), X Yes and Y No; the keyboard its
// keyboard.
//
// And the Intellivision's Keyboard Component, with the game in its cartridge slot or its BASIC in the
// one at the back: the hand controllers as above, and its keyboard on the computer's: the letters,
// digits and punctuation it has as they are, Return, Backspace or Delete its DEL, Escape, Tab, Ctrl,
// Shift, Caps Lock its LOCK, F1 its REPEAT, Home its CLEAR SCREEN, and the arrows (the number pad stays
// the first controller's keypad).
//
// And the Entex Adventure Vision, its joystick on the D-pad or the left stick and its four buttons B, A,
// Y and X. And the Emerson Arcadia 2001 (and its clones): each controller's stick on the D-pad or the left
// stick, its side buttons (key 2) B and A, its keypad L (Clear), R (Enter), L3 (0), R3 (5) and the right
// stick (1 to 9 as they're laid out); the console's Start, Select and Option are Start, Select and Y. The
// Palladium the same, but B is key 2, A key 16, L2, X and R2 keys 13, 14 and 15, and Y and Select its
// Selector A and B.
// And the Interton VC 4000 (and its clones) the same way, with L Enter and R Clear (as its keypads have
// them, the other way round from the Arcadia's) and no Option.
//
// And the Casio PV-1000: each controller's stick on the D-pad, its two attack buttons B and A, its
// Start and Select Start and Select.

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;

static struct Intv intv;
static struct O2 o2;
static struct Av av;
static struct Arc arc;
static struct Vc vc;
static struct Pv pv;
static struct Chf chf;
static struct Astro astro;
static struct S2 s2;
static struct Vx vx;
// The Vectrex's overlay (what each pixel lets through, as red, green and blue planes), and whether it's
// shown; the 3D imager's picture as shown (VX_VIEW_*); the light pen on the light gun rather than the
// pointer, and its crosshair shown, where it was last pointed (the picture's pixels, -1 off the screen)
static uint8_t* vxOverlay;
static bool vxOverlayOn = true;
static enum { VX_VIEW_LEFT, VX_VIEW_RIGHT, VX_VIEW_ANAGLYPH, VX_VIEW_SIDE } vxView;
static bool vxPenGun, vxCrosshair = true;
static int vxAimX = -1, vxAimY = -1;
// The Vectrex's picture as shown when it's drawn larger than 1x (allocated for its scale: at 1x it's
// video), the game's path (for its overlay, made again at another scale), and the scale chosen
static uint16_t* vxFrame;
// The tiles of the Vectrex's picture as last shown dark all through (each eye's, the imager's two side by
// side), and whether that's known: not after its buffer is made anew, a view changes or the cross is drawn
static uint8_t vxShownDark[2][VX_TILES_MOST];
static bool vxShownKnown;

static char* vxGamePath;
static unsigned vxScale = 1;
// The Astrocade's light pen: whether one is in its socket and on what (the pointer or the light gun), whether
// its cross is drawn, and where it points (-1 off the picture)
static bool astroPen, astroPenGun, astroCrosshair = true;
static int astroAimX = -1, astroAimY = -1;
static struct Scv scv;
static uint16_t scvColors[SCV_COLORS];
static struct Cv cv;
static uint16_t cvColors[CV_COLORS];
// The Cassette Vision's light gun: whether one is in its connector and on what (the pointer or the light
// gun), whether its cross is drawn, and where it points (-1 off the picture)
static bool cvGun = true, cvGunGun, cvCrosshair = true;
static int cvAimX = -1, cvAimY = -1;
// The console the game is for
static enum ClscMachine machine;
enum ClscMachine clscMachine(void) {
	return machine == MACHINE_VC && vc.elektor ? MACHINE_ELEKTOR : machine;
}
static bool loaded;
static uint16_t colors[16];
// The fixed colours drawn for the Arcadia 2001 (its UVI's: bit 0 clear is blue, bit 1 red, bit 2
// green), the VC 4000 (coded as the Arcadia's; bit 3 at half brightness), the PV-1000 (bit 0 red, bit 1
// green, bit 2 blue) and the Channel F (black, white, red, green, blue, light grey, light green, light
// blue: MAME's measured palette), as RGB565; and as drawn, these or a palette file's
static const uint16_t arcBuiltIn[ARC_COLORS] = { 0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F, 0x0000 };
static const uint16_t vcBuiltIn[VC_COLORS] = { 0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F, 0x0000,
	0x7BEF, 0x7BE0, 0x03EF, 0x03E0, 0x780F, 0x7800, 0x000F, 0x0000 };
static const uint16_t pvBuiltIn[PV_COLORS] = { 0x0000, 0xF800, 0x07E0, 0xFFE0, 0x001F, 0xF81F, 0x07FF, 0xFFFF };
#define CHF_RGB(r, g, b) (uint16_t) (((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3)
static const uint16_t chfBuiltIn[CHF_COLORS] = {
	CHF_RGB(0x10, 0x10, 0x10), CHF_RGB(0xFD, 0xFD, 0xFD), CHF_RGB(0xFF, 0x31, 0x53), CHF_RGB(0x02, 0xCC, 0x5D),
	CHF_RGB(0x4B, 0x3F, 0xF3), CHF_RGB(0xE0, 0xE0, 0xE0), CHF_RGB(0x91, 0xFF, 0xA6), CHF_RGB(0xCE, 0xD0, 0xFF),
};
#undef CHF_RGB
static uint16_t arcColors[ARC_COLORS], vcColors[VC_COLORS], pvColors[PV_COLORS], chfColors[CHF_COLORS];
#define MOST(a, b) ((a) > (b) ? (a) : (b))
static uint16_t video[MOST(MOST(MOST(MOST(INTV_KC_WIDTH * INTV_HEIGHT, O2_WIDTH * O2_HEIGHT), AV_WIDTH * AV_HEIGHT),
	ARC_WIDTH * ARC_HEIGHT_MAX), MOST(MOST(VC_WIDTH * VC_HEIGHT, PV_WIDTH * PV_HEIGHT), MOST(MOST(MOST(CHF_WIDTH * CHF_HEIGHT, ASTRO_WIDTH * ASTRO_HEIGHT), S2_WIDTH * S2_MPT_HEIGHT), MOST(2 * VX_WIDTH * VX_HEIGHT, MOST(SCV_WIDTH * SCV_HEIGHT, CV_WIDTH * CV_HEIGHT)))))];

// Controller 1 plays the right hand controller rather than the left; the right stick is the keypad;
// controller 1 plays the Odyssey²'s other joystick
static bool swapControllers, keypadStick = true, swapJoysticks, leftStickDpad = true;

#define CHANNEL_VALUES { { "On", NULL }, { "Off", NULL }, { NULL, NULL } }

// Keys and values match saved configurations; labels are what the menu shows. The sections and their
// order are Arqulators' (docs/OPTIONS.md), the same in every arq emulator.
static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_clsc_intv_console", "Console", NULL,
		"Auto: the Keyboard Component for a cartridge made for its 6502 (its BASIC), the TutorVision for a "
		"game made for it, else the Intellivision (the Intellivision II or the TutorVision if exec.bin is "
		"theirs). Intellivision II: its EXEC, from MAME's intv2.zip. Sears: the Super Video Arcade's EXEC, "
		"from intvsrs.zip. TutorVision: INTV's, with its EXEC as wbexec.bin. Keyboard Component: the console "
		"in it, with every game in its slot; it needs MAME's intvkbd.zip. All in the system folder. Applies "
		"on Restart.",
		NULL, "system",
		{ { "Auto", NULL }, { "Intellivision", NULL }, { "Intellivision II", NULL }, { "Sears", "Sears Super Video Arcade" },
			{ "TutorVision", NULL }, { "Keyboard Component", NULL }, { NULL, NULL } },
		"Auto" },
	{ "arq_clsc_intv_region", "Region", NULL,
		"Auto: a European console for a game whose name says Europe and not USA, else the American one. NTSC: "
		"the American and Japanese consoles, 60 frames a second. PAL: the European ones, 50 a second, games a "
		"little slower and their music a little higher. The TutorVision and the Keyboard Component are always "
		"NTSC. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_intv_gram", "GRAM", NULL,
		"64 Cards: the console's graphics RAM. 128 or 256 Cards: more of it, as jzIntv lets homebrew have "
		"(the TutorVision always has 256). Applies on Restart.",
		NULL, "system", { { "64", "64 Cards" }, { "128", "128 Cards" }, { "256", "256 Cards" }, { NULL, NULL } }, "64" },
	{ "arq_clsc_intv_ecs", "ECS", NULL,
		"Auto: the Entertainment Computer System plugged in for a game whose .cfg or LUIGI file says it "
		"needs it (a .rom's claim isn't taken: homebrew often makes it wrongly). On: always, for one that "
		"needs it but doesn't say so. Off: never. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_intv_ecs_keyboard", "ECS Keyboard", NULL,
		"Which keyboard is plugged into the ECS. Auto: the music keyboard for the games known to be played "
		"on it, else the typing keyboard. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "typing", "Typing" }, { "music", "Music" }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_o2_console", "Console", NULL,
		"Auto: the Videopac+ (G7400) for the games made for it (the Jopac for Brandt's, the Odyssey³ for its "
		"prototypes), else the Odyssey² or Videopac. The others play every game on that console (the French "
		"C52 a little faster, the Jopac in RGB colours, the Odyssey³ at 60 frames a second), each with its "
		"BIOS in the system folder. Applies on Restart.",
		NULL, "system",
		{ { "Auto", NULL }, { "Odyssey2", "Odyssey² / Videopac" }, { "C52", "Videopac C52 (France)" }, { "Videopac+", NULL },
			{ "Jopac", "Jopac (France)" }, { "Odyssey3", "Odyssey³ (Prototype)" }, { NULL, NULL } },
		"Auto" },
	{ "arq_clsc_o2_region", "Region", NULL,
		"Auto: the European Videopac for a game whose name says Europe or France (and not USA), else the "
		"Odyssey². NTSC: the Odyssey², 60 frames a second. PAL: the Videopac, 50 a second, as most European "
		"games want. The Videopac+, C52 and Jopac are always PAL, the Odyssey³ NTSC. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_o2_computer_ram", "Home Computer Module RAM", NULL,
		"16K: the RAM the module was sold with. 32K: with two more chips in its empty sockets, as owners "
		"have added; the BASIC takes the rest after CLEAR 50,-2. Applies on Restart.",
		NULL, "system", { { "16K", NULL }, { "32K", NULL }, { NULL, NULL } }, "16K" },
	{ "arq_clsc_arc_region", "Region", NULL,
		"Auto: a European machine (Tele-Fever, Hanimex, Grandstand and the rest) for a game whose name says "
		"Europe and not USA, else the Arcadia 2001. NTSC: 60 frames a second. PAL: 50 a second, games a "
		"little slower. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_arc_console", "Console", NULL,
		"Auto: the Palladium for its own dictionary cartridge, else the Arcadia 2001. Arcadia 2001: Emerson's "
		"console and the clones made as it is. Palladium: Neckermann's Palladium Video-Computer-Game and its "
		"group (Polybrain, Trakton, Mr. Altus), with 16 keys on each keypad and no side buttons, and room for "
		"bigger cartridges. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "Arcadia 2001", NULL }, { "Palladium", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_chf_region", "Region", NULL,
		"Auto: a European console (SABA, Luxor, ITT, Ingelen) for the German and Swedish cartridges and a "
		"game whose name says Europe and not USA, else the Channel F. NTSC: 1.79 MHz, 60 frames a second. "
		"PAL: 2 MHz, 50 a second, games a little faster and their beeps lower. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_s2_console", "Console", NULL,
		"Studio II: RCA's console, black and white, 60 frames a second. MPT-02: the Victory MPT-02 and the "
		"same console sold by Mustang, Sheen, Conic, Academy and Hanimex, in colour on a PAL set, 50 a "
		"second; it needs MAME's mpt02.zip (or a clone's) in the system folder. Applies on Restart.",
		NULL, "system", { { "Studio II", NULL }, { "MPT-02", "MPT-02 (Colour)" }, { NULL, NULL } }, "Studio II" },
	{ "arq_clsc_scv_region", "Region", NULL,
		"Auto: the European console (Yeno's) for a game whose name says Europe or France and not Japan, else "
		"the Japanese one. NTSC: the Japanese console, 60 frames a second. PAL: the European one, 50 a "
		"second. Applies on Restart.",
		NULL, "system", { { "Auto", NULL }, { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_astro_expansion", "Expansion Port", NULL,
		"The RAM board in the expansion port. Auto: the board a cartridge needs (the Blue RAM's BASICs, the "
		"VIPER's), else none. Blue RAM also has the I/O chip its BASIC saves tapes through. Applies on Restart.",
		NULL, "system",
		{ { "auto", "Auto" }, { "none", "None" }, { "blue4", "Blue RAM 4K" }, { "blue16", "Blue RAM 16K" },
			{ "blue32", "Blue RAM 32K" }, { "viper", "VIPER System 1 (16K)" }, { "white", "Lil' WHITE RAM (32K)" },
			{ "rl64", "R&L 64K RAM (44K)" }, { NULL, NULL } },
		"auto" },
	{ "arq_clsc_astro_ram_protect", "RAM Protect", NULL,
		"The board's write protect switch: On makes its RAM read only, as for a program kept in it; the BASICs "
		"that run from it need it Off.",
		NULL, "system", { { "disabled", "Off" }, { "enabled", "On" }, { NULL, NULL } }, "disabled" },
	{ "arq_clsc_astro_range", "Range Switch", NULL,
		"The board's range switch. 6K: its RAM where the board puts it. 2K: its RAM at 6000-7FFF answers at "
		"the cartridge's 2000-3FFF instead, in place of the cartridge, to run a program loaded there as a "
		"cartridge (with RAM Protect On, then Reset).",
		NULL, "system", { { "6k", "6K" }, { "2k", "2K" }, { NULL, NULL } }, "6k" },
	{ "arq_clsc_ram_init", "Power-On Memory", NULL,
		"Zeroed: every RAM starts clear. Random: RAM starts with the undefined contents real chips come up "
		"with (the same each time, so netplay and replays agree), to test homebrew the way the real "
		"hardware runs it. Applies on Restart.",
		NULL, "system", { { "zeroed", "Zeroed" }, { "random", "Random" }, { NULL, NULL } }, "zeroed" },
	{ "arq_clsc_vx_resolution", "Resolution", NULL,
		"How many times 360 by 480 the Vectrex's picture is drawn at, its lines drawn there from the beam's "
		"own path, sharper on a big screen; the game runs as it does at 1x. 4x takes the most memory and time. "
		"In netplay, every player needs the same Resolution. Applies on Restart.",
		NULL, "video", { { "1x", NULL }, { "2x", NULL }, { "3x", NULL }, { "4x", NULL }, { NULL, NULL } }, "1x" },
	{ "arq_clsc_palette", "Palette", NULL,
		"Built-in: the console's own colours. File: its colours from arq_clsc_<console>.pal in the system "
		"folder (the README gives the names and format), or the built-in ones if it's missing or wrong.",
		NULL, "video", { { "builtin", "Built-in" }, { "file", "File" }, { NULL, NULL } }, "builtin" },
	{ "arq_clsc_vc_brightness", "Background Brightness", NULL,
		"Half: the screen and the background's bars dimmer than the objects, as the Interton VC 4000 itself "
		"shows them. Full: as bright as the objects, as the Fountain and some other clones show them. Only the "
		"picture changes, so states aren't affected.",
		NULL, "video", { { "half", "Half" }, { "full", "Full" }, { NULL, NULL } }, "half" },
	{ "arq_clsc_vx_3d_view", "3D Imager View", NULL,
		"Left Eye or Right Eye: that eye's picture in the disc's colours, without depth. Red-Cyan Anaglyph: both "
		"in depth through red-cyan glasses, without the colours. Side by Side: both in colour, for a stereo viewer.",
		NULL, "video", { { "left", "Left Eye" }, { "right", "Right Eye" }, { "anaglyph", "Red-Cyan Anaglyph" },
			{ "side", "Side by Side" }, { NULL, NULL } }, "left" },
	{ "arq_clsc_vx_overlay", "Overlay", NULL,
		"Tints the picture with the game's overlay, a PNG named as the game is, beside it or in the system "
		"folder's vectrex folder; Off shows it without.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_vx_line_width", "Line Width", NULL,
		"How many of the picture's pixels across the beam draws its lines and spots, for lines as bold as at "
		"1x at a higher resolution. Each pixel more costs about as much drawing again as the lines take.",
		NULL, "video", { { "1", "1 Pixel" }, { "2", "2 Pixels" }, { "3", "3 Pixels" }, { "4", "4 Pixels" }, { NULL, NULL } },
		"1" },
	{ "arq_clsc_vx_glow", "Line Glow", NULL,
		"A soft glow each side of the beam's lines and spots, fading from half their brightness over that many "
		"pixels, as a phosphor's light spreads. Each pixel of it costs about twice the drawing a pixel of width does.",
		NULL, "video", { { "0", "Off" }, { "1", "1 Pixel" }, { "2", "2 Pixels" }, { "3", "3 Pixels" }, { NULL, NULL } },
		"0" },
	{ "arq_clsc_intv_swap", "Swap Controllers", NULL,
		"Off: controller 1 is the left hand controller, as most games want. On: it's the right one, for the "
		"games played from there.",
		NULL, "input", { { "disabled", "Off" }, { "enabled", "On" }, { NULL, NULL } }, "disabled" },
	{ "arq_clsc_intv_keypad_stick", "Keypad on Right Stick", NULL,
		"On: the right stick points at the keypad's keys 1 to 9 as they're laid out, R3 is 5 and L3 is 0. "
		"Off: the stick does nothing, and X is 0.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_left_stick_dpad", "Left Stick as D-Pad", NULL,
		"The left stick presses the D-pad too. Off: the game ignores the left stick.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_o2_swap", "Swap Controllers", NULL,
		"Off: controller 1 is the joystick most one-player games read. On: it's the other joystick, for the "
		"games played with it.",
		NULL, "input", { { "disabled", "Off" }, { "enabled", "On" }, { NULL, NULL } }, "disabled" },
	{ "arq_clsc_vx_port1", "Controller Port 1", NULL,
		"What's plugged into the first controller port. Auto: the light pen for the cartridge made for one there, "
		"else a controller (most pen games use port 2). With the pen here, port 2 can't have a pen too, and "
		"controller 1 plays port 2's controller. Applies on Restart.",
		NULL, "input", { { "auto", "Auto" }, { "controller", "Controller" }, { "pen", "Light Pen" }, { NULL, NULL } },
		"auto" },
	{ "arq_clsc_vx_port2", "Controller Port 2", NULL,
		"What's plugged into the second controller's port. Auto: the light pen, the 3D imager or the speech "
		"add-on for the games made for them, else a controller. Speech: homebrew's VecVoice, an SP0256-AL2 "
		"that needs its ROM in the system folder. Applies on Restart.",
		NULL, "input", { { "auto", "Auto" }, { "controller", "Controller" }, { "pen", "Light Pen" },
			{ "imager", "3D Imager" }, { "speech", "Speech (VecVoice)" }, { NULL, NULL } }, "auto" },
	{ "arq_clsc_osk", "On-Screen Keyboard", NULL,
		"Opens the console's keypads or keyboard over the picture with L2 and R2 pressed together, or a button the "
		"console leaves free; Select closes it. Each stick moves over half of a keyboard and L2 and R2 type, or the D-pad and A. Y "
		"holds a key down, X deletes, Start enters, and L and R change pages. On a touch screen, touch the keys.",
		NULL, "input", { { "enabled", "On" }, { "chord", "On (Only L2 + R2)" }, { "disabled", "Off" }, { NULL, NULL } },
		"enabled" },
	{ "arq_clsc_osk_thumbs", "Two-Thumb Typing", NULL,
		"How two thumbs type on the on-screen keyboard. Buttons, for a controller without sticks: the D-pad moves over the "
		"left half and A, B, X and Y over the right, and L and R type.",
		NULL, "input", { { "sticks", "Sticks" }, { "buttons", "Buttons" }, { NULL, NULL } }, "sticks" },
	{ "arq_clsc_osk_type", "Keyboard Typing Buttons", NULL,
		"Which buttons press the on-screen keyboard's highlighted keys; the other two then do what these did. Auto: L2 and "
		"R2 with the sticks, L and R with Two-Thumb Typing on Buttons.",
		NULL, "input", { { "auto", "Auto" }, { "l_r", "L and R" }, { "l2_r2", "L2 and R2" }, { NULL, NULL } }, "auto" },
	{ "arq_clsc_osk_opacity", "Keyboard Opacity", NULL,
		"How much of the picture the on-screen keyboard's keys hide: at 100% nothing shows through them.",
		NULL, "input", { OSK_OPACITY_VALUES, { NULL, NULL } }, "50" },
	{ "arq_clsc_osk_place", "Keyboard Position", NULL,
		"Where the on-screen keyboard opens on the picture. Top is for games that show what matters at the bottom. "
		"While it's open, R3 (where it doesn't close it) or a touch on the arrow in its corner moves it to the other end.",
		NULL, "input", { { "bottom", "Bottom" }, { "top", "Top" }, { NULL, NULL } }, "bottom" },
	{ "arq_clsc_vx_pen", "Light Pen", NULL,
		"Pointer: the mouse or touchscreen, the pen against the screen while the button is held or the screen "
		"touched. Light Gun: the gun, against the screen while the trigger is held.",
		NULL, "input_guns", { { "pointer", "Pointer" }, { "lightgun", "Light Gun" }, { NULL, NULL } }, "pointer" },
	{ "arq_clsc_vx_crosshair", "Light Pen Crosshair", NULL,
		"Shows a cross where the light pen points, as a mouse or a touch can't be seen the way a pen in the "
		"hand is.",
		NULL, "input_guns", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_astro_pen", "Light Pen", NULL,
		"Off: nothing in the light pen's socket, as no cartridge is known to want one. Pointer: the mouse or "
		"touchscreen, the pen's trigger pressed while the button is held or the screen touched. Light Gun: "
		"the gun, its trigger the pen's.",
		NULL, "input_guns", { { "disabled", "Off" }, { "pointer", "Pointer" }, { "lightgun", "Light Gun" }, { NULL, NULL } },
		"disabled" },
	{ "arq_clsc_astro_crosshair", "Light Pen Crosshair", NULL,
		"Shows a cross where the light pen points, as a mouse or a touch can't be seen the way a pen in the "
		"hand is.",
		NULL, "input_guns", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_cv_gun", "Light Gun", NULL,
		"What's in the console's gun connector. Pointer: the mouse or touchscreen, the trigger pulled while the "
		"button is held or the screen touched. Light Gun: the gun. Off: nothing.",
		NULL, "input_guns", { { "pointer", "Pointer" }, { "lightgun", "Light Gun" }, { "disabled", "Off" }, { NULL, NULL } },
		"pointer" },
	{ "arq_clsc_cv_crosshair", "Light Gun Crosshair", NULL,
		"Shows a cross where the light gun points, as a mouse or a touch can't be seen the way a gun in the "
		"hand is.",
		NULL, "input_guns", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_intv_emu_link", "Emu-Link", NULL,
		"Lets a homebrew program made for jzIntv's Emu-Link ask the emulator for things a console can't give: "
		"which emulator it is, the controllers, and files kept in \"<game> (Emu-Link)\" in the save folder. "
		"Auto: on for a program that uses it. Off: never, as on the console. Applies on Restart.",
		NULL, "media", { { "Auto", NULL }, { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "Auto" },
	{ "arq_clsc_channel_selection", "Channel Selection", NULL,
		"Shows a switch below for each channel, to hear one or a few on their own for ripping music or a "
		"closer listen; Off plays everything. Only the sound changes, so netplay, run-ahead and states aren't "
		"affected.",
		NULL, "advanced", { { "Off", NULL }, { "On", NULL }, { NULL, NULL } }, "Off" },
	{ "arq_clsc_channel_intv_a", "Channel A", NULL, "The PSG's first channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_b", "Channel B", NULL, "The PSG's second channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_c", "Channel C", NULL, "The PSG's third channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_ecs_a", "ECS Channel A", NULL, "The ECS's PSG's first channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_ecs_b", "ECS Channel B", NULL, "The ECS's PSG's second channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_ecs_c", "ECS Channel C", NULL, "The ECS's PSG's third channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_voice", "Intellivoice", NULL, "The Intellivoice's speech.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_tape", "Tape Audio", NULL, "The Keyboard Component's tape's audio tracks.", NULL, "advanced",
		CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_vx_a", "Channel A", NULL, "The PSG's first channel, its tone and the noise mixed into it.", NULL,
		"advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_vx_b", "Channel B", NULL, "The PSG's second channel, its tone and the noise mixed into it.", NULL,
		"advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_vx_c", "Channel C", NULL, "The PSG's third channel, its tone and the noise mixed into it.", NULL,
		"advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_vx_speech", "Speech", NULL, "The speech add-on's chip.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_astro_a", "Tone A", NULL, "The I/O chip's first tone.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_astro_b", "Tone B", NULL, "The I/O chip's second tone.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_astro_c", "Tone C", NULL, "The I/O chip's third tone.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_astro_noise", "Noise", NULL, "The I/O chip's noise.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The console's model and region, its add-ons and expansion RAM, and its memory at power on." },
	{ "video", "Video", "Palettes, the VC 4000's background, and the Vectrex's resolution, lines, 3D imager pictures and overlays." },
	{ "input", "Input", "Which controller plays first, the Intellivision's keypad, the Vectrex's controller ports and the on-screen keyboard." },
	{ "input_guns", "Input: Light Guns and Mice", "The Vectrex's and the Astrocade's light pens and the Cassette Vision's light gun." },
	{ "media", "Media and Saves", "The Intellivision's Emu-Link and the files it keeps." },
	{ "advanced", "Advanced", "Switches to mute sound channels, for ripping music." },
	{ NULL, NULL, NULL },
};

static struct retro_core_options_v2 options = { categories, optionDefinitions };

// Whether the console uses the left stick itself: as the Intellivision's 16-way disc, as the analog stick
// of the Arcadia, the VC 4000 and the Vectrex, or to turn a Cassette Vision's knob
static bool stickOwnJob(void) {
	return machine == MACHINE_INTV || machine == MACHINE_ARC || machine == MACHINE_VC || machine == MACHINE_VX ||
		machine == MACHINE_CV;
}

// The channel switches show under Channel Selection only; each console's options only for its games
static bool showOptions(void) {
	bool const channels = optionIs(environ_cb, "arq_clsc_channel_selection", "On");
	for (const struct retro_core_option_v2_definition* d = optionDefinitions; d->key; d++) {
		bool show = (strncmp(d->key, "arq_clsc_channel_intv_", 22) || (channels && machine == MACHINE_INTV)) &&
			(strncmp(d->key, "arq_clsc_channel_vx_", 20) || (channels && machine == MACHINE_VX)) &&
			(strncmp(d->key, "arq_clsc_channel_astro_", 23) || (channels && machine == MACHINE_ASTRO));
		// The channel switches are the Intellivision's PSGs' and Intellivoice's, the Vectrex's PSG's and the
		// Astrocade's I/O chip's; Channel Selection for those three
		bool const intvOnes = !strncmp(d->key, "arq_clsc_intv_", 14) || !strncmp(d->key, "arq_clsc_channel_intv_", 22);
		if (loaded && ((intvOnes && machine != MACHINE_INTV) ||
			(!strcmp(d->key, "arq_clsc_channel_selection") && machine != MACHINE_INTV && machine != MACHINE_VX &&
				machine != MACHINE_ASTRO) || (!strncmp(d->key, "arq_clsc_o2_", 12) && machine != MACHINE_O2) ||
			(!strncmp(d->key, "arq_clsc_arc_", 13) && machine != MACHINE_ARC) ||
			(!strncmp(d->key, "arq_clsc_chf_", 13) && machine != MACHINE_CHF) ||
			(!strncmp(d->key, "arq_clsc_s2_", 12) && (machine != MACHINE_S2 || s2.model == S2_VISICOM)) ||
			(!strncmp(d->key, "arq_clsc_scv_", 13) && machine != MACHINE_SCV) ||
			(!strncmp(d->key, "arq_clsc_vx_", 12) && machine != MACHINE_VX) ||
			(!strncmp(d->key, "arq_clsc_vc_", 12) && machine != MACHINE_VC) ||
			(!strncmp(d->key, "arq_clsc_astro_", 15) && machine != MACHINE_ASTRO) ||
			(!strncmp(d->key, "arq_clsc_cv_", 12) && machine != MACHINE_CV))) {
			show = false;
		}
		// The Cassette Vision's crosshair only with its light gun
		if (!strcmp(d->key, "arq_clsc_cv_crosshair") && optionIs(environ_cb, "arq_clsc_cv_gun", "disabled")) {
			show = false;
		}
		// The left stick's switch only where it presses the D-pad
		if (loaded && !strcmp(d->key, "arq_clsc_left_stick_dpad") && stickOwnJob()) {
			show = false;
		}
		// The on-screen keyboard only on a console with keys beyond the pad's, and how it looks only while it's on
		if (loaded && !strncmp(d->key, "arq_clsc_osk", 12) && (machine == MACHINE_AV || machine == MACHINE_PV || machine == MACHINE_VX)) {
			show = false;
		}
		if (!strncmp(d->key, "arq_clsc_osk_", 13) &&
			optionIs(environ_cb, "arq_clsc_osk", "disabled")) {
			show = false;
		}
		// Two thumbs only on a keyboard, not on a keypad
		if (loaded && !strcmp(d->key, "arq_clsc_osk_thumbs") && machine != MACHINE_INTV && machine != MACHINE_O2 &&
			!(machine == MACHINE_VC && vc.elektor)) {
			show = false;
		}
		// Palette files only for a console with a palette (the Adventure Vision's LEDs and the Vectrex's
		// beam are shades of one colour)
		if (loaded && !strcmp(d->key, "arq_clsc_palette") && (machine == MACHINE_AV || machine == MACHINE_VX)) {
			show = false;
		}
		// The ECS's keyboard only with the ECS
		if (loaded && !strcmp(d->key, "arq_clsc_intv_ecs_keyboard") && machine == MACHINE_INTV && !intv.ecs) {
			show = false;
		}
		// The ECS's PSG's switches only with the ECS, the Intellivoice's only with it, the tape's only with
		// the Keyboard Component; the Vectrex's speech only with its add-on
		if (loaded && machine == MACHINE_INTV && ((!strncmp(d->key, "arq_clsc_channel_intv_ecs_", 26) && !intv.ecs) ||
			(!strcmp(d->key, "arq_clsc_channel_intv_voice") && !intv.voice) ||
			(!strcmp(d->key, "arq_clsc_channel_intv_tape") && !intv.kc))) {
			show = false;
		}
		if (loaded && machine == MACHINE_VX && !strcmp(d->key, "arq_clsc_channel_vx_speech") && vx.port2 != VX_SPEECH) {
			show = false;
		}
		// The module's RAM only with the module
		if (loaded && !strcmp(d->key, "arq_clsc_o2_computer_ram") && machine == MACHINE_O2 && !o2.computerRom) {
			show = false;
		}
		// The Astrocade's RAM protect and range switches only with a board
		if (loaded && (!strcmp(d->key, "arq_clsc_astro_ram_protect") || !strcmp(d->key, "arq_clsc_astro_range")) &&
			machine == MACHINE_ASTRO && !astro.board) {
			show = false;
		}
		// The Astrocade's crosshair only with its light pen
		if (!strcmp(d->key, "arq_clsc_astro_crosshair") && !optionIs(environ_cb, "arq_clsc_astro_pen", "pointer") &&
			!optionIs(environ_cb, "arq_clsc_astro_pen", "lightgun")) {
			show = false;
		}
		// The imager's view only with the imager, the pen's only with the pen
		if (loaded && machine == MACHINE_VX && ((!strcmp(d->key, "arq_clsc_vx_3d_view") && vx.port2 != VX_IMAGER) ||
			((!strcmp(d->key, "arq_clsc_vx_pen") || !strcmp(d->key, "arq_clsc_vx_crosshair")) && vx.port2 != VX_LIGHT_PEN &&
				vx.port1 != VX_LIGHT_PEN))) {
			show = false;
		}
		struct retro_core_option_display display = { d->key, show };
		environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
	}
	return true;
}

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = true;
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	static const struct retro_controller_description pads[] = {
		{ "Hand Controller", RETRO_DEVICE_JOYPAD },
	};
	static const struct retro_controller_info info[] = {
		{ pads, 1 }, { pads, 1 }, { pads, 1 }, { pads, 1 }, { NULL, 0 },
	};
	cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*) info);
	optionsGive(cb, &options);
	static struct retro_core_options_update_display_callback update = { showOptions };
	cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK, &update);
}

void retro_set_video_refresh(retro_video_refresh_t cb) {
	video_cb = cb;
}

void retro_set_audio_sample(retro_audio_sample_t cb) {
	(void) cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
	audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb) {
	input_poll_cb = cb;
}

// The frontend's input; input_state_cb is it, or padless while the on-screen keyboard has pad 1
static retro_input_state_t frontendInput;

void retro_set_input_state(retro_input_state_t cb) {
	input_state_cb = frontendInput = cb;
}

void retro_init(void) {
}

void retro_deinit(void) {
}

unsigned retro_api_version(void) {
	return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_version = "1.2.2";
	// RetroArch unpacks archives itself, so achievements identify the game inside; a frontend that
	// hands over a whole archive still has it opened here
	info->library_name = "arqCLSC";
	info->valid_extensions = "int|bin|rom|luigi|chf|st2|vec|gam|tvc|pgm|u1|u2|0|1|s01";
	info->need_fullpath = false;
	info->block_extract = false;
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	if (machine == MACHINE_AV) {
		// Three times as wide as high, as MAME shows it
		info->geometry = (struct retro_game_geometry) { AV_WIDTH, AV_HEIGHT, AV_WIDTH, AV_HEIGHT, 3.0f };
		info->timing.fps = AV_FPS;
		info->timing.sample_rate = AV_SOUND_HZ;
		return;
	}
	if (machine == MACHINE_ARC) {
		// A clock of PCK is 12.27/3.58 square pixels wide on an NTSC set (14.75/3.55 on PAL), a line two
		// high
		unsigned const height = (unsigned) arcHeight(&arc);
		double const wide = arc.pal ? 14750000.0 / ARC_PCK_PAL : 12272727.0 / ARC_PCK_NTSC;
		info->geometry = (struct retro_game_geometry) { ARC_WIDTH, height, ARC_WIDTH, ARC_HEIGHT_MAX,
			(float) (ARC_WIDTH * wide / (height * 2.0)) };
		info->timing.fps = arcFps(&arc);
		info->timing.sample_rate = arcSoundHz(&arc);
		return;
	}
	if (machine == MACHINE_VC) {
		// A clock of PCK is 14.75/3.55 square pixels wide on a PAL set, a line two high
		info->geometry = (struct retro_game_geometry) { VC_WIDTH, VC_HEIGHT, VC_WIDTH, VC_HEIGHT,
			(float) (VC_WIDTH * (14750000.0 / VC_PCK) / (VC_HEIGHT * 2.0)) };
		info->timing.fps = vcFps(&vc);
		info->timing.sample_rate = vcSoundHz(&vc);
		return;
	}
	if (machine == MACHINE_PV) {
		// A pixel is 48/35 as wide as high (four clocks of the crystal, five times the colour carrier)
		info->geometry = (struct retro_game_geometry) { PV_WIDTH, PV_HEIGHT, PV_WIDTH, PV_HEIGHT,
			(float) (PV_WIDTH * 48.0 / 35.0 / PV_HEIGHT) };
		info->timing.fps = pvFps();
		info->timing.sample_rate = pvSoundHz();
		return;
	}
	if (machine == MACHINE_CHF) {
		// A pixel is two clocks of the 4.09 MHz dot clock (3 square pixels each on NTSC; 4 MHz and 3.6875 on
		// PAL) wide and 4 lines (5) high, a line two square pixels: taller than wide
		double const wide = chf.pal ? 2.0 * 14750000.0 / 4000000.0 : 2.0 * 3.0, high = chf.pal ? 10.0 : 8.0;
		info->geometry = (struct retro_game_geometry) { CHF_WIDTH, CHF_HEIGHT, CHF_WIDTH, CHF_HEIGHT,
			(float) (CHF_WIDTH * wide / (CHF_HEIGHT * high)) };
		info->timing.fps = chfFps(chf.pal);
		info->timing.sample_rate = chfSoundHz(chf.pal);
		return;
	}
	if (machine == MACHINE_SCV) {
		// MAME's 4:3 for the window: the screen's own figures aren't known
		info->geometry = (struct retro_game_geometry) { SCV_WIDTH, SCV_HEIGHT, SCV_WIDTH, SCV_HEIGHT, (float) SCV_ASPECT };
		info->timing.fps = scvFps(scv.pal);
		info->timing.sample_rate = scvSoundHz(scv.pal);
		return;
	}
	if (machine == MACHINE_CV) {
		// A dot is 2.5 periods of the colour crystal, drawn as 4 columns; 239 lines of the field
		info->geometry = (struct retro_game_geometry) { CV_WIDTH, CV_HEIGHT, CV_WIDTH, CV_HEIGHT, (float) CV_ASPECT };
		info->timing.fps = CV_FPS;
		info->timing.sample_rate = CV_SOUND_HZ;
		return;
	}
	if (machine == MACHINE_VX) {
		// The screen stands upright, 3 wide by 4 high (the imager's two side by side, 6 by 4)
		// at its scale, up to the largest
		unsigned const wide = vx.eyes && vxView == VX_VIEW_SIDE ? 2 : 1;
		info->geometry = (struct retro_game_geometry) { wide * (unsigned) vx.width, (unsigned) vx.height,
			(vx.eyes ? 2 : 1) * VX_WIDTH * VX_SCALES, VX_HEIGHT * VX_SCALES, wide * 3.0f / 4.0f };
		info->timing.fps = vxFps();
		info->timing.sample_rate = vxSoundHz();
		return;
	}
	if (machine == MACHINE_S2) {
		// A dot is a clock of the 1802's, about 3.5 times as wide as a line is high on the Studio II, 3.4 on
		// the Visicom, 4.2 on the MPT-02's PAL set (see studio2.h)
		unsigned const height = (unsigned) s2Height(&s2);
		double const aspect = s2.model == S2_MPT02 ? S2_MPT_ASPECT : s2.model == S2_VISICOM ? S2_VISICOM_ASPECT : S2_ASPECT;
		info->geometry = (struct retro_game_geometry) { S2_WIDTH, height, S2_WIDTH, height, (float) aspect };
		info->timing.fps = s2Fps(&s2);
		info->timing.sample_rate = s2SoundHz(&s2);
		return;
	}
	if (machine == MACHINE_ASTRO) {
		// A pixel is two clocks of 7M (the crystal over 2) wide and two lines high
		info->geometry = (struct retro_game_geometry) { ASTRO_WIDTH, ASTRO_HEIGHT, ASTRO_WIDTH, ASTRO_HEIGHT,
			(float) ASTRO_ASPECT };
		info->timing.fps = astroFps(&astro);
		info->timing.sample_rate = astroSoundHz(&astro);
		return;
	}
	if (machine == MACHINE_O2) {
		info->geometry = (struct retro_game_geometry) { O2_WIDTH, O2_HEIGHT, O2_WIDTH, O2_HEIGHT, 4.0f / 3.0f };
		info->timing.fps = o2Fps(&o2);
		info->timing.sample_rate = o2SoundRate(&o2);
		return;
	}
	// The Keyboard Component's picture twice as wide, for its text
	unsigned const width = intv.kc ? INTV_KC_WIDTH : INTV_WIDTH;
	info->geometry = (struct retro_game_geometry) { width, INTV_HEIGHT, width, INTV_HEIGHT, 4.0f / 3.0f };
	info->timing.fps = intv.pal ? INTV_PAL_FPS : INTV_FPS;
	info->timing.sample_rate = intv.pal ? INTV_PAL_SOUND_RATE : INTV_SOUND_RATE;
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
	(void) port;
	(void) device;
}

void retro_reset(void) {
	if (loaded && machine == MACHINE_AV) {
		avReset(&av);
	} else if (loaded && machine == MACHINE_ARC) {
		arcReset(&arc);
	} else if (loaded && machine == MACHINE_VC && vc.elektor) {
		// Its Reset goes to the monitor; the program is started again
		vcPower(&vc);
	} else if (loaded && machine == MACHINE_VC) {
		vcReset(&vc);
	} else if (loaded && machine == MACHINE_PV) {
		pvReset(&pv);
	} else if (loaded && machine == MACHINE_CHF) {
		chfReset(&chf);
	} else if (loaded && machine == MACHINE_ASTRO) {
		astroReset(&astro);
	} else if (loaded && machine == MACHINE_S2) {
		s2Reset(&s2);
	} else if (loaded && machine == MACHINE_VX) {
		vxReset(&vx);
	} else if (loaded && machine == MACHINE_SCV) {
		scvReset(&scv);
	} else if (loaded && machine == MACHINE_CV) {
		cvReset(&cv);
	} else if (loaded && machine == MACHINE_O2) {
		o2Reset(&o2);
	} else if (loaded) {
		intvReset(&intv);
	}
}

// What each button does, for the frontend's menus: the same on both ports
// A light pen's inputs, on the pointer and on the light gun, after the `count` descriptors already given;
// `against` names what puts it against the screen
static unsigned penDescriptors(struct retro_input_descriptor* descriptors, unsigned count, const char* against) {
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X, "Light Pen X" };
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y, "Light Pen Y" };
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED, against };
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X,
		"Light Pen X" };
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y,
		"Light Pen Y" };
	descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER, against };
	return count;
}

// How many of the Vectrex's controllers are plugged in (the first outlet's, unless the light pen is
// there, and the second's, unless the light pen or the imager is)
static unsigned vxControllers(void) {
	return (vx.port1 == VX_CONTROLLER ? 1u : 0u) + (vx.port2 == VX_CONTROLLER ? 1u : 0u);
}

// --- The on-screen keyboard (Arqulators' osk.c, with this core's pages in oskpages.c) ---
//
// It opens with L2 and R2 pressed together on every console, and with a button the console leaves free: X on the Intellivision (R3 with Keypad on Right Stick
// off, when X is the key 0), the Arcadia 2001 and the VC 4000; R2 on the Channel F and the two Cassette
// Visions (alone, so the two together do too); R3 on the Astrocade; Select on the Studio II. The Odyssey²
// and the Palladium use every button, so there only the two together open it, as on every console with On
// (Only L2 + R2). The Adventure Vision, the PV-1000 and the Vectrex have every control on the pad already, and no keyboard.
// While it's open pad 1 is the keyboard's, X, L2 and R2 among its buttons (they delete and type), so Select
// closes it on every console, and R3 where that opens it. Closing it lets the keys held down go, and pad 1
// is the game's again once its buttons are let go.

// Off, On (L2 and R2 together, or the console's button), or only L2 and R2 together
static enum { OSK_OFF, OSK_ON, OSK_CHORD } oskMode = OSK_ON;

static void oskSetUp(void) {
	static const struct OskPage* list[OSK_PAGES_MOST];
	unsigned n = 0;
	if (loaded && oskMode != OSK_OFF) {
		switch (machine) {
		case MACHINE_INTV:
			if (intv.kc) list[n++] = &oskKcKeyboard;
			list[n++] = &oskIntvPad1;
			list[n++] = &oskIntvPad2;
			if (intv.ecs) list[n++] = intv.layout.synth ? &oskSynth : &oskEcsKeyboard;
			break;
		case MACHINE_O2:
			list[n++] = o2.console == O2_CONSOLE_ODYSSEY3 ? &oskO3Keyboard : !o2.plus ? &oskO2Keyboard
				: o2.computerRom ? &oskO2BasicKeyboard : &oskO2PlusKeyboard;
			break;
		case MACHINE_ARC:
			list[n++] = arc.model == ARC_PALLADIUM ? &oskPalladiumPad1 : &oskArcPad1;
			list[n++] = arc.model == ARC_PALLADIUM ? &oskPalladiumPad2 : &oskArcPad2;
			break;
		case MACHINE_VC:
			if (vc.elektor) {
				list[n++] = &oskElektorKeys;
				break;
			}
			list[n++] = &oskVcPad1;
			list[n++] = &oskVcPad2;
			break;
		case MACHINE_CHF: list[n++] = &oskChfConsole; break;
		case MACHINE_ASTRO: list[n++] = &oskAstroKeypad; break;
		case MACHINE_S2:
			list[n++] = &oskS2PadA;
			list[n++] = &oskS2PadB;
			break;
		case MACHINE_SCV: list[n++] = &oskScvKeypad; break;
		case MACHINE_CV: list[n++] = &oskCvKnobs; break;
		default: break;
		}
	}
	oskUse(list, n);
}

// The console's button that opens it, or -1 where only L2 and R2 together do
static int oskToggle(void) {
	if (oskMode == OSK_CHORD) {
		return -1;
	}
	switch (machine) {
	case MACHINE_INTV: return keypadStick ? RETRO_DEVICE_ID_JOYPAD_X : RETRO_DEVICE_ID_JOYPAD_R3;
	case MACHINE_ARC: return arc.model == ARC_PALLADIUM ? -1 : RETRO_DEVICE_ID_JOYPAD_X;
	case MACHINE_VC: return RETRO_DEVICE_ID_JOYPAD_X;
	case MACHINE_CHF: case MACHINE_SCV: case MACHINE_CV: return RETRO_DEVICE_ID_JOYPAD_R2;
	case MACHINE_ASTRO: return RETRO_DEVICE_ID_JOYPAD_R3;
	case MACHINE_S2: return RETRO_DEVICE_ID_JOYPAD_SELECT;
	default: return -1;
	}
}

// Whether the game waits for L2 and R2 together: everywhere but where R2 opens it alone
static bool oskChord(void) {
	return oskToggle() != RETRO_DEVICE_ID_JOYPAD_R2;
}

// Pad 1 kept from the game while the keyboard has it, and what's pointed at with it: a light pen or gun is
// off the screen, as a touch on the keys isn't the game's
static int16_t padless(unsigned port, unsigned device, unsigned index, unsigned id) {
	if (port == 0 && (device == RETRO_DEVICE_JOYPAD || device == RETRO_DEVICE_ANALOG || device == RETRO_DEVICE_POINTER)) {
		return 0;
	}
	if (port == 0 && device == RETRO_DEVICE_LIGHTGUN) {
		return id == RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN;
	}
	return frontendInput(port, device, index, id);
}

// Whether one of the buttons that open the keyboard is this: L2 too where R2 does alone, as it may be pressed with it
static bool oskOpens(unsigned id) {
	return (int) id == oskToggle() || id == RETRO_DEVICE_ID_JOYPAD_L2 || id == RETRO_DEVICE_ID_JOYPAD_R2;
}

// Pad 1 as the keyboard sees it until the buttons that opened it are let go: without them, as they'd type
static int16_t openerless(unsigned port, unsigned device, unsigned index, unsigned id) {
	return device == RETRO_DEVICE_JOYPAD && oskOpens(id) ? 0 : frontendInput(port, device, index, id);
}

// Whether the keyboard's last frame had OSK_HOLDING, which is then in the save states with the rest of what it
// keeps (its bytes 9 and 10 are the buttons)
static bool oskWasHolding(void) {
	uint8_t state[OSK_STATE_SIZE];
	oskSave(state);
	return (state[9] | state[10] << 8) & OSK_HOLDING;
}

// L2 and R2 are never pressed in quite the same frame, and each may be a key of the console's (the Odyssey²'s 3
// and 4), so where the two together open the keyboard, the game gets either CHORD_FRAMES late: the other one
// following by then opens the keyboard with neither having reached the game. A bit for each frame, the newest
// lowest, L2's and R2's; in the save states, after the keyboard's own part.
enum { CHORD_FRAMES = 5, CHORD_STATE_SIZE = 2 };
static uint8_t chordHeld[CHORD_STATE_SIZE];

static int16_t chordLate(unsigned port, unsigned device, unsigned index, unsigned id) {
	if (port == 0 && device == RETRO_DEVICE_JOYPAD && (id == RETRO_DEVICE_ID_JOYPAD_L2 || id == RETRO_DEVICE_ID_JOYPAD_R2)) {
		return chordHeld[id == RETRO_DEVICE_ID_JOYPAD_R2] >> CHORD_FRAMES & 1;
	}
	return frontendInput(port, device, index, id);
}

// The keyboard's buttons from pad 1, before the game reads its inputs: closed, only those that open it are read
static void oskInput(void) {
	input_state_cb = frontendInput;
	int const toggle = oskToggle();
	bool const chord = oskChord();
	if (!oskHas() || !chord) {
		memset(chordHeld, 0, sizeof(chordHeld));
	}
	if (!oskHas()) {
		return;
	}
	bool const button = toggle >= 0 && frontendInput(0, RETRO_DEVICE_JOYPAD, 0, (unsigned) toggle);
	bool const first = frontendInput(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2) != 0;
	bool const second = frontendInput(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2) != 0;
	if (!oskOpen()) {
		oskUpdate(oskButtons(frontendInput, 0, button || (first && second)));
	} else {
		bool const opening = (button || first || second) && oskWasHolding();
		bool const closes = frontendInput(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT) ||
			(toggle == RETRO_DEVICE_ID_JOYPAD_R3 && button);
		oskUpdate(oskButtons(opening ? openerless : frontendInput, 0, closes) | (opening ? OSK_HOLDING : 0u));
	}
	if (oskTakesPad()) {
		memset(chordHeld, 0, sizeof(chordHeld));
		input_state_cb = padless;
	} else if (chord) {
		chordHeld[0] = (uint8_t) (chordHeld[0] << 1 | first);
		chordHeld[1] = (uint8_t) (chordHeld[1] << 1 | second);
		input_state_cb = chordLate;
	}
}

// Nothing on the picture says how the keyboard opens, so the first few games that have one do as they start. How
// many have is kept in the save folder, for all the consoles together; without one, once a run of the frontend.
enum { OSK_TOLD_MOST = 3 };
static bool oskTelling;

static void oskTell(void) {
	int enabled = 0;
	if (!oskTelling || (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO))) {
		return;   // (run-ahead's frames without a picture, and its second core's, wait for one with it)
	}
	oskTelling = false;
	static int told;
	if (!oskHas()) {
		return;
	}
	const char* folder = NULL;
	char path[4096] = "";
	if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder && folder[0]) {
		snprintf(path, sizeof(path), "%s/arq_clsc_keyboard_hint.txt", folder);
	}
	int kept = 0;
	FILE* file = path[0] ? fopen(path, "r") : NULL;
	if (file) {
		if (fscanf(file, "%d", &kept) != 1) {
			kept = 0;
		}
		fclose(file);
	}
	if (kept >= OSK_TOLD_MOST || told >= OSK_TOLD_MOST) {
		return;
	}
	file = path[0] ? fopen(path, "w") : NULL;
	if (file) {
		fprintf(file, "%d\n", kept + 1);
		fclose(file);
		told++;
	} else {
		told = OSK_TOLD_MOST;
	}
	// Our own app, which alone has a cache folder to give, opens it from its menu too, and may have no pad at all
	const char* cache = NULL;
	bool const app = environ_cb(ARQ_ENVIRONMENT_GET_CACHE_DIRECTORY, &cache) && cache && cache[0];
	struct retro_message message = { app ? "Menu: On-Screen Keyboard"
		: "On-screen keyboard: press L2 + R2 (Select closes it)", 300 };
	environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

// A key the keyboard holds down, on top of what the pads and the keyboard hold
static void oskPress(const struct OskKey* k) {
	uint32_t const code = k->code;
	switch (k->target) {
	case OSK_INTV_PAD1: intv.pad[swapControllers ? 1 : 0].keys |= (uint16_t) code; break;
	case OSK_INTV_PAD2: intv.pad[swapControllers ? 0 : 1].keys |= (uint16_t) code; break;
	case OSK_ECS: intv.keyboard |= 1ull << code; break;
	case OSK_SYNTH: intv.keyboard |= 1ull << (code == INTV_SYNTH_KEYS - 1 ? INTV_SYNTH_TOP : code); break;
	case OSK_KC: intv.kcKeys[code >> 3] |= (uint8_t) (1u << (code & 7)); break;
	case OSK_O2: o2.keys[code >> 3] |= (uint8_t) (1u << (code & 7)); break;
	case OSK_ARC1: arc.keys[0] |= (uint16_t) code; break;
	case OSK_ARC2: arc.keys[1] |= (uint16_t) code; break;
	case OSK_VC1: vc.keys[0] |= (uint16_t) code; break;
	case OSK_VC2: vc.keys[1] |= (uint16_t) code; break;
	case OSK_VC_RESET: vcReset(&vc); break;
	case OSK_VC_PANEL: vc.panel |= (uint8_t) code; break;
	case OSK_CHF: chf.buttons |= (uint8_t) code; break;
	case OSK_ASTRO: astro.keypad |= code; break;
	case OSK_S2A: s2.keys[0] |= (uint16_t) code; break;
	case OSK_S2B: s2.keys[1] |= (uint16_t) code; break;
	case OSK_SCV: scv.keys |= (uint16_t) code; break;
	case OSK_SCV_PAUSE: scv.pause = true; break;
	case OSK_CV_KNOB: {
		// Turned as fast as the stick turns it pushed halfway, 4 a frame
		uint8_t* const knob = &cv.knobs[code & 0xF];
		int const turned = *knob + (code & 0x10 ? 4 : -4);
		*knob = (uint8_t) (turned < 0 ? 0 : turned > 0xFF ? 0xFF : turned);
		break;
	}
	default: break;
	}
}

static void oskApply(void) {
	if (oskOpen()) {
		oskForEachDown(oskPress);
	}
}

// Names pad 1's button or stick, unless the console's names it already
static void oskName(struct retro_input_descriptor* descriptors, unsigned* count, unsigned device, unsigned index, unsigned id,
		const char* name) {
	for (unsigned i = 0; i < *count; i++) {
		if (descriptors[i].port == 0 && descriptors[i].device == device && descriptors[i].index == index && descriptors[i].id == id) {
			return;
		}
	}
	descriptors[(*count)++] = (struct retro_input_descriptor) { 0, device, index, id, name };
}

// With Emu-Link on, a program may read any of controllers 1 and 2's buttons and sticks (emulink.c's call 8):
// those the Intellivision's own controls leave unnamed are named for it, but for the button that opens
// the on-screen keyboard, which giveWith names
static void nameLinkInputs(struct retro_input_descriptor* descriptors, unsigned* count) {
	static const char* const buttons[16] = { "Emu-Link: B", "Emu-Link: Y", "Emu-Link: Select", "Emu-Link: Start",
		"Emu-Link: Up", "Emu-Link: Down", "Emu-Link: Left", "Emu-Link: Right", "Emu-Link: A", "Emu-Link: X",
		"Emu-Link: L", "Emu-Link: R", "Emu-Link: L2", "Emu-Link: R2", "Emu-Link: L3", "Emu-Link: R3" };
	for (unsigned port = 0; port < 2; port++) {
		for (unsigned n = 0; n < 16 + 4; n++) {
			unsigned const device = n < 16 ? RETRO_DEVICE_JOYPAD : RETRO_DEVICE_ANALOG;
			unsigned const index = n < 16 ? 0 : (n - 16) / 2, id = n < 16 ? n : (n - 16) % 2;
			bool named = n < 16 && port == 0 && oskHas() && oskToggle() == (int) id;
			for (unsigned i = 0; i < *count && !named; i++) {
				named = descriptors[i].port == port && descriptors[i].device == device && descriptors[i].index == index &&
					descriptors[i].id == id;
			}
			if (!named) {
				descriptors[(*count)++] = (struct retro_input_descriptor) { port, device, index, id,
					n < 16 ? buttons[n] : index ? "Emu-Link: Right Stick" : "Emu-Link: Left Stick" };
			}
		}
	}
}

// Gives the frontend the `count` descriptors, with the keyboard's buttons where the console doesn't use them
static void giveWith(struct retro_input_descriptor* descriptors, unsigned count) {
	if (oskHas()) {
		int const toggle = oskToggle();
		if (toggle >= 0) {
			oskName(descriptors, &count, RETRO_DEVICE_JOYPAD, 0, (unsigned) toggle, "On-Screen Keyboard");
		}
		if (oskChord()) {
			oskName(descriptors, &count, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "On-Screen Keyboard (L2 + R2)");
			oskName(descriptors, &count, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "On-Screen Keyboard (L2 + R2)");
		}
		static const struct {
			unsigned id;
			const char* name;
		} keyboard[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Keyboard: Move" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Keyboard: Move" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Keyboard: Move" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Keyboard: Move" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Keyboard: Type" }, { RETRO_DEVICE_ID_JOYPAD_A, "Keyboard: Type" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Keyboard: Hold Key" }, { RETRO_DEVICE_ID_JOYPAD_X, "Keyboard: Delete" },
			{ RETRO_DEVICE_ID_JOYPAD_START, "Keyboard: Enter" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Keyboard: Close" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Keyboard: Page" }, { RETRO_DEVICE_ID_JOYPAD_R, "Keyboard: Page" },
			{ RETRO_DEVICE_ID_JOYPAD_L2, "Keyboard: Type (Left)" }, { RETRO_DEVICE_ID_JOYPAD_R2, "Keyboard: Type (Right)" },
		};
		for (size_t i = 0; i < sizeof(keyboard) / sizeof(*keyboard); i++) {
			oskName(descriptors, &count, RETRO_DEVICE_JOYPAD, 0, keyboard[i].id, keyboard[i].name);
		}
		for (unsigned i = 0; i < 4; i++) {
			oskName(descriptors, &count, RETRO_DEVICE_ANALOG, i >> 1, i & 1, i >> 1 ? "Keyboard: Move (Right)" : "Keyboard: Move (Left)");
		}
	}
	descriptors[count] = (struct retro_input_descriptor) { 0, 0, 0, 0, NULL };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void*) descriptors);
}

// Names a port's left stick where it presses the D-pad
static unsigned nameStick(struct retro_input_descriptor* descriptors, unsigned count, unsigned port, const char* x,
		const char* y) {
	if (leftStickDpad) {
		descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
			RETRO_DEVICE_ID_ANALOG_X, x };
		descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
			RETRO_DEVICE_ID_ANALOG_Y, y };
	}
	return count;
}

static void giveDescriptors(void) {
	oskSetUp();
	static const struct {
		unsigned id;
		const char* name;
	} buttons[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, "Disc Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Disc Down" },
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Disc Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Disc Right" },
		{ RETRO_DEVICE_ID_JOYPAD_B, "Top Buttons" }, { RETRO_DEVICE_ID_JOYPAD_Y, "Lower Left Button" },
		{ RETRO_DEVICE_ID_JOYPAD_A, "Lower Right Button" }, { RETRO_DEVICE_ID_JOYPAD_START, "Enter" },
		{ RETRO_DEVICE_ID_JOYPAD_SELECT, "Clear" }, { RETRO_DEVICE_ID_JOYPAD_L, "1" },
		{ RETRO_DEVICE_ID_JOYPAD_R, "2" }, { RETRO_DEVICE_ID_JOYPAD_L2, "3" }, { RETRO_DEVICE_ID_JOYPAD_R2, "4" },
	};
	static struct retro_input_descriptor descriptors[4 * 32 + 1];
	_Static_assert(2 * (14 + 2) <= 4 * 20, "room for the Odyssey²'s descriptors");
	unsigned count = 0;
	if (machine == MACHINE_AV) {
		// The four buttons (both sides' are wired together) in libretro's order
		static const struct {
			unsigned id;
			const char* name;
		} avButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Button 1" }, { RETRO_DEVICE_ID_JOYPAD_A, "Button 2" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Button 3" }, { RETRO_DEVICE_ID_JOYPAD_X, "Button 4" },
		};
		for (size_t i = 0; i < sizeof(avButtons) / sizeof(*avButtons); i++) {
			descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, avButtons[i].id, avButtons[i].name };
		}
		count = nameStick(descriptors, count, 0, "Left / Right", "Up / Down");
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_ARC || machine == MACHINE_VC) {
		static const struct {
			unsigned id;
			const char* name;
		} arcButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Fire (2)" }, { RETRO_DEVICE_ID_JOYPAD_A, "Fire (2)" },
			{ RETRO_DEVICE_ID_JOYPAD_START, "Start" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Option" }, { RETRO_DEVICE_ID_JOYPAD_L, "Clear" },
			{ RETRO_DEVICE_ID_JOYPAD_R, "Enter" }, { RETRO_DEVICE_ID_JOYPAD_L3, "0" },
			{ RETRO_DEVICE_ID_JOYPAD_R3, "5" },
		};
		bool const palladium = machine == MACHINE_ARC && arc.model == ARC_PALLADIUM;
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(arcButtons) / sizeof(*arcButtons); i++) {
				const char* name = arcButtons[i].name;
				if (palladium) {
					// Its keys numbered 1 to 16: 10, 11 and 12 where the Arcadia's Clear, 0 and Enter are;
					// its console's Selector A and B
					switch (arcButtons[i].id) {
					case RETRO_DEVICE_ID_JOYPAD_B: name = "2"; break;
					case RETRO_DEVICE_ID_JOYPAD_A: name = "16"; break;
					case RETRO_DEVICE_ID_JOYPAD_L: name = "10"; break;
					case RETRO_DEVICE_ID_JOYPAD_R: name = "12"; break;
					case RETRO_DEVICE_ID_JOYPAD_L3: name = "11"; break;
					case RETRO_DEVICE_ID_JOYPAD_Y: name = "Selector A"; break;
					case RETRO_DEVICE_ID_JOYPAD_SELECT: name = "Selector B"; break;
					default: break;
					}
				}
				if (machine == MACHINE_VC) {
					// The VC 4000 has no Option, and Enter and Clear the other way round
					if (arcButtons[i].id == RETRO_DEVICE_ID_JOYPAD_Y && !vc.elektor) continue;
					if (arcButtons[i].id == RETRO_DEVICE_ID_JOYPAD_L) name = "Enter";
					if (arcButtons[i].id == RETRO_DEVICE_ID_JOYPAD_R) name = "Clear";
				}
				if (machine == MACHINE_VC && vc.elektor) {
					// The Elektor's keys at those places
					switch (arcButtons[i].id) {
					case RETRO_DEVICE_ID_JOYPAD_B: case RETRO_DEVICE_ID_JOYPAD_A: name = port ? "E" : "WCAS"; break;
					case RETRO_DEVICE_ID_JOYPAD_L: name = port ? "1" : "-"; break;
					case RETRO_DEVICE_ID_JOYPAD_R: name = port ? "3" : "0"; break;
					case RETRO_DEVICE_ID_JOYPAD_L3: name = port ? "2" : "+"; break;
					case RETRO_DEVICE_ID_JOYPAD_R3: name = port ? "A" : "REG"; break;
					case RETRO_DEVICE_ID_JOYPAD_SELECT: name = port ? "D" : "RCAS"; break;
					case RETRO_DEVICE_ID_JOYPAD_Y: name = "LC"; break;
					default: break;
					}
				}
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, arcButtons[i].id, name };
			}
			if (palladium) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "13" };
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "14" };
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "15" };
			}
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X, "Joystick" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_Y, "Joystick" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_X, "Keypad 1-9" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_Y, "Keypad 1-9" };
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_CHF) {
		// Controller 1 is the right hand controller, which the games give player 1
		static const struct {
			unsigned id;
			const char* name;
		} chfButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Push Down" }, { RETRO_DEVICE_ID_JOYPAD_A, "Pull Up" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Twist Left" }, { RETRO_DEVICE_ID_JOYPAD_R, "Twist Right" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Console 1 (Time)" }, { RETRO_DEVICE_ID_JOYPAD_X, "Console 2 (Hold)" },
			{ RETRO_DEVICE_ID_JOYPAD_SELECT, "Console 3 (Mode)" }, { RETRO_DEVICE_ID_JOYPAD_START, "Console 4 (Start)" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(chfButtons) / sizeof(*chfButtons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, chfButtons[i].id, chfButtons[i].name };
			}
			count = nameStick(descriptors, count, port, "Left / Right", "Up / Down");
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_SCV) {
		static const struct {
			unsigned id;
			const char* name;
		} scvButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Button 1" }, { RETRO_DEVICE_ID_JOYPAD_A, "Button 2" },
		};
		static const struct {
			unsigned id;
			const char* name;
		} consoleButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_START, "EN" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "CL" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Key 1" }, { RETRO_DEVICE_ID_JOYPAD_X, "Key 2" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Key 3" }, { RETRO_DEVICE_ID_JOYPAD_R, "Key 4" },
			{ RETRO_DEVICE_ID_JOYPAD_L2, "Pause" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(scvButtons) / sizeof(*scvButtons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, scvButtons[i].id, scvButtons[i].name };
			}
			count = nameStick(descriptors, count, port, "Left / Right", "Up / Down");
		}
		for (size_t i = 0; i < sizeof(consoleButtons) / sizeof(*consoleButtons); i++) {
			descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, consoleButtons[i].id, consoleButtons[i].name };
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_CV) {
		// Each side of the console: its lever, two push buttons and two knobs; on controller 1 also start,
		// select, option and the slide switch
		static const char* const names[2][6] = {
			{ "Left Lever Left", "Left Lever Right", "Push 1", "Push 2", "Upper Left Knob", "Lower Left Knob" },
			{ "Right Lever Left", "Right Lever Right", "Push 3", "Push 4", "Upper Right Knob", "Lower Right Knob" },
		};
		static const unsigned ids[4] = { RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_B,
			RETRO_DEVICE_ID_JOYPAD_A };
		static const struct {
			unsigned id;
			const char* name;
		} consoleButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_START, "Start" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
			{ RETRO_DEVICE_ID_JOYPAD_X, "Option" }, { RETRO_DEVICE_ID_JOYPAD_L, "Slide Switch Left" },
			{ RETRO_DEVICE_ID_JOYPAD_R, "Slide Switch Right" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (unsigned i = 0; i < 4; i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, ids[i], names[port][i] };
			}
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X, names[port][4] };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_X, names[port][5] };
		}
		for (size_t i = 0; i < sizeof(consoleButtons) / sizeof(*consoleButtons); i++) {
			descriptors[count++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, consoleButtons[i].id, consoleButtons[i].name };
		}
		if (cvGun) {
			static const struct {
				unsigned device, id;
				const char* name;
			} gunInputs[] = {
				{ RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_X, "Light Gun X" },
				{ RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_Y, "Light Gun Y" },
				{ RETRO_DEVICE_POINTER, RETRO_DEVICE_ID_POINTER_PRESSED, "Light Gun Trigger" },
				{ RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X, "Light Gun X" },
				{ RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y, "Light Gun Y" },
				{ RETRO_DEVICE_LIGHTGUN, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER, "Light Gun Trigger" },
			};
			for (size_t i = 0; i < sizeof(gunInputs) / sizeof(*gunInputs); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { 0, gunInputs[i].device, 0, gunInputs[i].id,
					gunInputs[i].name };
			}
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_VX) {
		static const struct {
			unsigned id;
			const char* name;
		} vxButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_A, "Button 1" }, { RETRO_DEVICE_ID_JOYPAD_B, "Button 2" },
			{ RETRO_DEVICE_ID_JOYPAD_X, "Button 3" }, { RETRO_DEVICE_ID_JOYPAD_Y, "Button 4" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Button 1" }, { RETRO_DEVICE_ID_JOYPAD_R, "Button 2" },
			{ RETRO_DEVICE_ID_JOYPAD_L2, "Button 3" }, { RETRO_DEVICE_ID_JOYPAD_R2, "Button 4" },
		};
		// The second controller only when it's plugged in (the only one, as controller 1, with the light pen
		// in the first outlet); the light pen on the pointer or the light gun
		for (unsigned port = 0; port < vxControllers(); port++) {
			for (size_t i = 0; i < sizeof(vxButtons) / sizeof(*vxButtons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, vxButtons[i].id, vxButtons[i].name };
			}
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X, "Stick X" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_Y, "Stick Y" };
		}
		if (vx.port2 == VX_LIGHT_PEN || vx.port1 == VX_LIGHT_PEN) {
			count = penDescriptors(descriptors, count, "Light Pen Against the Screen");
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_S2) {
		static const struct {
			unsigned id;
			const char* name;
		} s2Buttons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Key 2 (Up)" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Key 8 (Down)" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Key 4 (Left)" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Key 6 (Right)" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Key 0" }, { RETRO_DEVICE_ID_JOYPAD_A, "Key 5" },
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Key 1" }, { RETRO_DEVICE_ID_JOYPAD_X, "Key 3" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Key 7" }, { RETRO_DEVICE_ID_JOYPAD_R, "Key 9" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(s2Buttons) / sizeof(*s2Buttons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, s2Buttons[i].id, s2Buttons[i].name };
			}
			count = nameStick(descriptors, count, port, "Keys 4 / 6", "Keys 2 / 8");
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_ASTRO) {
		static const struct {
			unsigned id;
			const char* name;
		} astroButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Trigger" }, { RETRO_DEVICE_ID_JOYPAD_A, "Trigger" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "Knob (Left)" }, { RETRO_DEVICE_ID_JOYPAD_R, "Knob (Right)" },
		}, astroKeys[] = {
			{ RETRO_DEVICE_ID_JOYPAD_Y, "Key 1" }, { RETRO_DEVICE_ID_JOYPAD_X, "Key 2" },
			{ RETRO_DEVICE_ID_JOYPAD_L2, "Key 3" }, { RETRO_DEVICE_ID_JOYPAD_R2, "Key 4" },
			{ RETRO_DEVICE_ID_JOYPAD_SELECT, "Key 0" }, { RETRO_DEVICE_ID_JOYPAD_START, "Key =" },
		};
		for (unsigned port = 0; port < 4; port++) {
			for (size_t i = 0; i < sizeof(astroButtons) / sizeof(*astroButtons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, astroButtons[i].id, astroButtons[i].name };
			}
			for (size_t i = 0; port == 0 && i < sizeof(astroKeys) / sizeof(*astroKeys); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, astroKeys[i].id, astroKeys[i].name };
			}
			count = nameStick(descriptors, count, port, "Left / Right", "Up / Down");
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_X, "Knob" };
		}
		if (astroPen) {
			count = penDescriptors(descriptors, count, "Light Pen Trigger");
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_PV) {
		static const struct {
			unsigned id;
			const char* name;
		} pvButtons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Attack 1" }, { RETRO_DEVICE_ID_JOYPAD_A, "Attack 2" },
			{ RETRO_DEVICE_ID_JOYPAD_START, "Start" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(pvButtons) / sizeof(*pvButtons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, pvButtons[i].id, pvButtons[i].name };
			}
			count = nameStick(descriptors, count, port, "Left / Right", "Up / Down");
		}
		giveWith(descriptors, count);
		return;
	}
	if (machine == MACHINE_O2) {
		static const struct {
			unsigned id;
			const char* name;
		} o2Buttons[] = {
			{ RETRO_DEVICE_ID_JOYPAD_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
			{ RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
			{ RETRO_DEVICE_ID_JOYPAD_B, "Button" }, { RETRO_DEVICE_ID_JOYPAD_A, "Button" },
			{ RETRO_DEVICE_ID_JOYPAD_START, "1" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, "Enter" },
			{ RETRO_DEVICE_ID_JOYPAD_L, "1" }, { RETRO_DEVICE_ID_JOYPAD_R, "2" },
			{ RETRO_DEVICE_ID_JOYPAD_L2, "3" }, { RETRO_DEVICE_ID_JOYPAD_R2, "4" },
			{ RETRO_DEVICE_ID_JOYPAD_L3, "0" }, { RETRO_DEVICE_ID_JOYPAD_R3, "5" },
			{ RETRO_DEVICE_ID_JOYPAD_X, "Yes" }, { RETRO_DEVICE_ID_JOYPAD_Y, "No" },
		};
		for (unsigned port = 0; port < 2; port++) {
			for (size_t i = 0; i < sizeof(o2Buttons) / sizeof(*o2Buttons); i++) {
				descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, o2Buttons[i].id, o2Buttons[i].name };
			}
			count = nameStick(descriptors, count, port, "Left / Right", "Up / Down");
		}
		giveWith(descriptors, count);
		return;
	}
	for (unsigned port = 0; port < (intv.ecs ? 4u : 2u); port++) {
		for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++) {
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, buttons[i].name };
		}
		descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
			RETRO_DEVICE_ID_ANALOG_X, "Disc (16 Directions)" };
		descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
			RETRO_DEVICE_ID_ANALOG_Y, "Disc (16 Directions)" };
		if (keypadStick) {
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_X, "Keypad 1-9" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
				RETRO_DEVICE_ID_ANALOG_Y, "Keypad 1-9" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "5" };
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "0" };
		} else {
			descriptors[count++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "0" };
		}
	}
	if (intv.link) {
		nameLinkInputs(descriptors, &count);
	}
	giveWith(descriptors, count);
}

// A Vectrex option's number (its value's first digit), fallback when it has none
static unsigned vxOptionNumber(const char* key, unsigned fallback) {
	struct retro_variable var = { key, NULL };
	if (environ_cb && environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && var.value[0] >= '0' &&
		var.value[0] <= '9') {
		return (unsigned) (var.value[0] - '0');
	}
	return fallback;
}

static uint8_t* vxOverlayFor(const char* path);

// The Vectrex's picture drawn at the scale chosen (or the largest there's memory for), its frame and its
// overlay made for that size
static void vxUseScale(void) {
	vxShownKnown = false;
	unsigned scale = vxScale;
	while (scale > 1 && !vxSetScale(&vx, scale)) {
		scale--;
	}
	if (scale == 1) {
		vxSetScale(&vx, 1);
	}
	free(vxFrame);
	vxFrame = NULL;
	while (vx.scale > 1 && !(vxFrame = malloc((vx.eyes ? 2u : 1u) * (size_t) vx.width * vx.height * sizeof(uint16_t)))) {
		vxSetScale(&vx, vx.scale - 1u);
	}
	free(vxOverlay);
	vxOverlay = vxOverlayFor(vxGamePath);
	// Kept as three planes (red, green, blue) rather than in pixels, so the picture goes through it in
	// whole vectors
	uint8_t* const planes = vxOverlay ? malloc(3 * vx.plane) : NULL;
	if (planes) {
		for (size_t i = 0; i < vx.plane; i++) {
			planes[i] = vxOverlay[3 * i];
			planes[vx.plane + i] = vxOverlay[3 * i + 1];
			planes[2 * vx.plane + i] = vxOverlay[3 * i + 2];
		}
	}
	free(vxOverlay);
	vxOverlay = planes;
}

static bool paletteFromFile;
static void setColors(void);

static void readOptions(void) {
	swapControllers = optionIs(environ_cb, "arq_clsc_intv_swap", "enabled");
	swapJoysticks = optionIs(environ_cb, "arq_clsc_o2_swap", "enabled");
	int const osk = optionIs(environ_cb, "arq_clsc_osk", "disabled") ? OSK_OFF : optionIs(environ_cb, "arq_clsc_osk", "chord")
		? OSK_CHORD : OSK_ON;
	oskPadThumbs(optionIs(environ_cb, "arq_clsc_osk_thumbs", "buttons"));
	oskTypeWith(optionIs(environ_cb, "arq_clsc_osk_type", "l_r") ? OSK_TYPE_L_R :
		optionIs(environ_cb, "arq_clsc_osk_type", "l2_r2") ? OSK_TYPE_L2_R2 : OSK_TYPE_AUTO);
	oskAtTop(optionIs(environ_cb, "arq_clsc_osk_place", "top"));
	struct retro_variable opacity = { "arq_clsc_osk_opacity", NULL };
	oskOpacity(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &opacity) && opacity.value ? (unsigned) atoi(opacity.value) : 50);
	if (osk != (int) oskMode) {
		oskMode = osk;
		if (loaded) {
			giveDescriptors();
		}
	}
	bool const stick = !optionIs(environ_cb, "arq_clsc_intv_keypad_stick", "disabled");
	if (stick != keypadStick) {
		keypadStick = stick;
		giveDescriptors();
	}
	bool const dpad = !optionIs(environ_cb, "arq_clsc_left_stick_dpad", "disabled");
	if (dpad != leftStickDpad) {
		leftStickDpad = dpad;
		if (loaded) {
			giveDescriptors();
		}
	}
	// The PSG's channels (bits 0-2), the ECS's PSG's (3-5), the Intellivoice (6) and the Keyboard
	// Component's tape (7), as intv.h has them
	static const char* const channels[8] = { "a", "b", "c", "ecs_a", "ecs_b", "ecs_c", "voice", "tape" };
	bool const selecting = optionIs(environ_cb, "arq_clsc_channel_selection", "On");
	uint8_t muted = 0;
	for (int i = 0; i < 8; i++) {
		char key[40];
		snprintf(key, sizeof(key), "arq_clsc_channel_intv_%s", channels[i]);
		if (selecting && optionIs(environ_cb, key, "Off")) {
			muted |= (uint8_t) (1u << i);
		}
	}
	intv.muted = muted;
	muted = 0;
	for (int i = 0; i < 3; i++) {
		char key[40];
		snprintf(key, sizeof(key), "arq_clsc_channel_vx_%s", channels[i]);
		if (selecting && optionIs(environ_cb, key, "Off")) {
			muted |= (uint8_t) (1u << i);
		}
	}
	if (selecting && optionIs(environ_cb, "arq_clsc_channel_vx_speech", "Off")) {
		muted |= VX_MUTE_SPEECH;
	}
	vx.muted = muted;
	static const char* const astroChannels[4] = { "a", "b", "c", "noise" };
	muted = 0;
	for (int i = 0; i < 4; i++) {
		char key[40];
		snprintf(key, sizeof(key), "arq_clsc_channel_astro_%s", astroChannels[i]);
		if (selecting && optionIs(environ_cb, key, "Off")) {
			muted |= (uint8_t) (1u << i);
		}
	}
	astro.muted = muted;
	vc.halfBright = optionIs(environ_cb, "arq_clsc_vc_brightness", "half");
	bool const fromFile = optionIs(environ_cb, "arq_clsc_palette", "file");
	if (fromFile != paletteFromFile) {
		paletteFromFile = fromFile;
		if (loaded) {
			setColors();
		}
	}
	vxOverlayOn = !optionIs(environ_cb, "arq_clsc_vx_overlay", "disabled");
	vxPenGun = optionIs(environ_cb, "arq_clsc_vx_pen", "lightgun");
	vxCrosshair = !optionIs(environ_cb, "arq_clsc_vx_crosshair", "disabled");
	vxSetSpot(&vx, vxOptionNumber("arq_clsc_vx_line_width", 1), vxOptionNumber("arq_clsc_vx_glow", 0));
	// The resolution is read when a game loads only: the picture is part of the state, so a change during
	// play would change the state's size under rewind, run-ahead and netplay
	// Off unless chosen, as when the frontend gives no value
	// The Cassette Vision's gun on the pointer unless chosen otherwise
	bool const gun = !optionIs(environ_cb, "arq_clsc_cv_gun", "disabled");
	cvGunGun = optionIs(environ_cb, "arq_clsc_cv_gun", "lightgun");
	cvCrosshair = !optionIs(environ_cb, "arq_clsc_cv_crosshair", "disabled");
	if (gun != cvGun) {
		cvGun = gun;
		cvAimX = cvAimY = -1;
		if (loaded && machine == MACHINE_CV) {
			giveDescriptors();
		}
	}
	astroPenGun = optionIs(environ_cb, "arq_clsc_astro_pen", "lightgun");
	bool const pen = astroPenGun || optionIs(environ_cb, "arq_clsc_astro_pen", "pointer");
	astroCrosshair = !optionIs(environ_cb, "arq_clsc_astro_crosshair", "disabled");
	astro.protect = optionIs(environ_cb, "arq_clsc_astro_ram_protect", "enabled");
	astro.range2k = optionIs(environ_cb, "arq_clsc_astro_range", "2k");
	if (pen != astroPen) {
		astroPen = pen;
		astroAimX = astroAimY = -1;
		if (loaded && machine == MACHINE_ASTRO) {
			giveDescriptors();
		}
	}
	unsigned const view = optionIs(environ_cb, "arq_clsc_vx_3d_view", "right") ? VX_VIEW_RIGHT
		: optionIs(environ_cb, "arq_clsc_vx_3d_view", "anaglyph") ? VX_VIEW_ANAGLYPH
		: optionIs(environ_cb, "arq_clsc_vx_3d_view", "side") ? VX_VIEW_SIDE : VX_VIEW_LEFT;
	bool const reshaped = (view == VX_VIEW_SIDE) != (vxView == VX_VIEW_SIDE);
	if (view != vxView) {
		vxShownKnown = false;
	}
	vxView = view;
	if (loaded && machine == MACHINE_VX && vx.eyes && reshaped) {
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info.geometry);
	}
}

// Whether a stick is pushed past halfway
static bool pushed(int x, int y) {
	return (double) x * x + (double) y * y >= (double) 0x4000 * 0x4000;
}

// A stick's direction as one of the disc's 16 (1 north, then clockwise), 0 near the middle
static uint8_t stickDirection(int x, int y) {
	if (!pushed(x, y)) {
		return 0;
	}
	double angle = atan2((double) x, (double) -y);
	if (angle < 0) {
		angle += 2 * M_PI;
	}
	return (uint8_t) ((int) floor(angle / (2 * M_PI) * 16 + 0.5) % 16 + 1);
}

// The keypad key the right stick points at: 1 to 9 laid out three by three, 5 the middle (R3)
static uint16_t stickKey(int x, int y) {
	if (!pushed(x, y)) {
		return 0;
	}
	int const column = x < -0x2000 ? 0 : x > 0x2000 ? 2 : 1;
	int const row = y < -0x2000 ? 0 : y > 0x2000 ? 2 : 1;
	static const uint16_t keys[3][3] = {
		{ INTV_KEY_1, INTV_KEY_2, INTV_KEY_3 },
		{ INTV_KEY_4, 0, INTV_KEY_6 },
		{ INTV_KEY_7, INTV_KEY_8, INTV_KEY_9 },
	};
	return keys[row][column];
}

static struct IntvPad readPad(unsigned port) {
	struct IntvPad pad = { 0, 0 };
	int const dx = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT) -
		input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT);
	int const dy = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN) -
		input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP);
	if (dx || dy) {
		// The D-pad's 8 directions among the disc's 16
		static const uint8_t directions[3][3] = { { 15, 1, 3 }, { 13, 0, 5 }, { 11, 9, 7 } };
		pad.disc = directions[dy + 1][dx + 1];
	} else {
		pad.disc = stickDirection(input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X),
			input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y));
	}
	static const struct {
		unsigned id;
		uint16_t key;
	} buttons[] = {
		{ RETRO_DEVICE_ID_JOYPAD_B, INTV_KEY_TOP }, { RETRO_DEVICE_ID_JOYPAD_Y, INTV_KEY_LEFT },
		{ RETRO_DEVICE_ID_JOYPAD_A, INTV_KEY_RIGHT }, { RETRO_DEVICE_ID_JOYPAD_START, INTV_KEY_ENTER },
		{ RETRO_DEVICE_ID_JOYPAD_SELECT, INTV_KEY_CLEAR }, { RETRO_DEVICE_ID_JOYPAD_L, INTV_KEY_1 },
		{ RETRO_DEVICE_ID_JOYPAD_R, INTV_KEY_2 }, { RETRO_DEVICE_ID_JOYPAD_L2, INTV_KEY_3 },
		{ RETRO_DEVICE_ID_JOYPAD_R2, INTV_KEY_4 },
	};
	for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++) {
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id)) {
			pad.keys |= buttons[i].key;
		}
	}
	if (keypadStick) {
		pad.keys |= stickKey(input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X),
			input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y));
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3)) {
			pad.keys |= INTV_KEY_5;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3)) {
			pad.keys |= INTV_KEY_0;
		}
	} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X)) {
		pad.keys |= INTV_KEY_0;
	}
	if (port == 0) {
		// The number pad: its digits, Enter, and the decimal point as Clear; and the row of digits, for a
		// keyboard without a number pad (unless the ECS's keyboard has them)
		static const struct {
			unsigned key;
			uint16_t intvKey;
		} numberPad[] = {
			{ RETROK_KP0, INTV_KEY_0 }, { RETROK_KP1, INTV_KEY_1 }, { RETROK_KP2, INTV_KEY_2 }, { RETROK_KP3, INTV_KEY_3 },
			{ RETROK_KP4, INTV_KEY_4 }, { RETROK_KP5, INTV_KEY_5 }, { RETROK_KP6, INTV_KEY_6 }, { RETROK_KP7, INTV_KEY_7 },
			{ RETROK_KP8, INTV_KEY_8 }, { RETROK_KP9, INTV_KEY_9 }, { RETROK_KP_ENTER, INTV_KEY_ENTER },
			{ RETROK_KP_PERIOD, INTV_KEY_CLEAR },
			{ RETROK_0, INTV_KEY_0 }, { RETROK_1, INTV_KEY_1 }, { RETROK_2, INTV_KEY_2 }, { RETROK_3, INTV_KEY_3 },
			{ RETROK_4, INTV_KEY_4 }, { RETROK_5, INTV_KEY_5 }, { RETROK_6, INTV_KEY_6 }, { RETROK_7, INTV_KEY_7 },
			{ RETROK_8, INTV_KEY_8 }, { RETROK_9, INTV_KEY_9 },
		};
		size_t const keys = sizeof(numberPad) / sizeof(*numberPad) - (intv.ecs || intv.kc ? 10 : 0);
		for (size_t i = 0; i < keys; i++) {
			if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, numberPad[i].key)) {
				pad.keys |= numberPad[i].intvKey;
			}
		}
	}
	return pad;
}

// The ECS's music keyboard from the computer's, as a tracker lays it out: the lower rows from the C
// synthLow keys above the lowest, the upper ones from the C above that
static int synthLow = 12;
static bool synthShifting;

static uint64_t readSynth(void) {
	static const unsigned lower[] = {
		RETROK_z, RETROK_s, RETROK_x, RETROK_d, RETROK_c, RETROK_v, RETROK_g, RETROK_b, RETROK_h, RETROK_n, RETROK_j,
		RETROK_m, RETROK_COMMA, RETROK_l, RETROK_PERIOD, RETROK_SEMICOLON, RETROK_SLASH,
	};
	static const unsigned upper[] = {
		RETROK_q, RETROK_2, RETROK_w, RETROK_3, RETROK_e, RETROK_r, RETROK_5, RETROK_t, RETROK_6, RETROK_y, RETROK_7,
		RETROK_u, RETROK_i, RETROK_9, RETROK_o, RETROK_0, RETROK_p, RETROK_LEFTBRACKET, RETROK_EQUALS, RETROK_RIGHTBRACKET,
	};
	bool const up = input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_PAGEUP);
	bool const down = input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_PAGEDOWN);
	if ((up || down) && !synthShifting) {
		synthLow += up ? 12 : -12;
		synthLow = synthLow < 0 ? 0 : synthLow > 24 ? 24 : synthLow;
	}
	synthShifting = up || down;
	uint64_t held = 0;
	for (int row = 0; row < 2; row++) {
		const unsigned* const keys = row ? upper : lower;
		int const count = row ? (int) (sizeof(upper) / sizeof(*upper)) : (int) (sizeof(lower) / sizeof(*lower));
		for (int i = 0; i < count; i++) {
			int const note = synthLow + row * 12 + i;
			if (note < INTV_SYNTH_KEYS && input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keys[i])) {
				held |= 1ull << (note == INTV_SYNTH_KEYS - 1 ? INTV_SYNTH_TOP : note);
			}
		}
	}
	return held;
}

// The ECS's keyboard from the computer's: its letters, digits and punctuation as they are; Return,
// Escape, Ctrl, Shift (either), Space and the arrows
static uint64_t readKeyboard(void) {
	static const struct {
		unsigned key;
		uint8_t ecsKey;
	} keys[] = {
		{ RETROK_a, INTV_ECS_A }, { RETROK_b, INTV_ECS_B }, { RETROK_c, INTV_ECS_C }, { RETROK_d, INTV_ECS_D },
		{ RETROK_e, INTV_ECS_E }, { RETROK_f, INTV_ECS_F }, { RETROK_g, INTV_ECS_G }, { RETROK_h, INTV_ECS_H },
		{ RETROK_i, INTV_ECS_I }, { RETROK_j, INTV_ECS_J }, { RETROK_k, INTV_ECS_K }, { RETROK_l, INTV_ECS_L },
		{ RETROK_m, INTV_ECS_M }, { RETROK_n, INTV_ECS_N }, { RETROK_o, INTV_ECS_O }, { RETROK_p, INTV_ECS_P },
		{ RETROK_q, INTV_ECS_Q }, { RETROK_r, INTV_ECS_R }, { RETROK_s, INTV_ECS_S }, { RETROK_t, INTV_ECS_T },
		{ RETROK_u, INTV_ECS_U }, { RETROK_v, INTV_ECS_V }, { RETROK_w, INTV_ECS_W }, { RETROK_x, INTV_ECS_X },
		{ RETROK_y, INTV_ECS_Y }, { RETROK_z, INTV_ECS_Z },
		{ RETROK_0, INTV_ECS_0 }, { RETROK_1, INTV_ECS_1 }, { RETROK_2, INTV_ECS_2 }, { RETROK_3, INTV_ECS_3 },
		{ RETROK_4, INTV_ECS_4 }, { RETROK_5, INTV_ECS_5 }, { RETROK_6, INTV_ECS_6 }, { RETROK_7, INTV_ECS_7 },
		{ RETROK_8, INTV_ECS_8 }, { RETROK_9, INTV_ECS_9 },
		{ RETROK_PERIOD, INTV_ECS_PERIOD }, { RETROK_COMMA, INTV_ECS_COMMA }, { RETROK_SEMICOLON, INTV_ECS_SEMICOLON },
		{ RETROK_RETURN, INTV_ECS_RETURN }, { RETROK_ESCAPE, INTV_ECS_ESC }, { RETROK_SPACE, INTV_ECS_SPACE },
		{ RETROK_LCTRL, INTV_ECS_CTL }, { RETROK_RCTRL, INTV_ECS_CTL },
		{ RETROK_LSHIFT, INTV_ECS_SHIFT }, { RETROK_RSHIFT, INTV_ECS_SHIFT },
		{ RETROK_LEFT, INTV_ECS_LEFT }, { RETROK_RIGHT, INTV_ECS_RIGHT }, { RETROK_UP, INTV_ECS_UP }, { RETROK_DOWN, INTV_ECS_DOWN },
	};
	uint64_t held = 0;
	if (intv.layout.synth) {
		return readSynth();
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keys[i].key)) {
			held |= 1ull << keys[i].ecsKey;
		}
	}
	return held;
}

// The Keyboard Component's keyboard from the computer's (see the top), each key into its line's bits
static void readKcKeyboard(void) {
	static const struct {
		unsigned key;
		uint8_t kcKey;
	} keys[] = {
		{ RETROK_a, INTV_KC_A }, { RETROK_b, INTV_KC_B }, { RETROK_c, INTV_KC_C }, { RETROK_d, INTV_KC_D },
		{ RETROK_e, INTV_KC_E }, { RETROK_f, INTV_KC_F }, { RETROK_g, INTV_KC_G }, { RETROK_h, INTV_KC_H },
		{ RETROK_i, INTV_KC_I }, { RETROK_j, INTV_KC_J }, { RETROK_k, INTV_KC_K }, { RETROK_l, INTV_KC_L },
		{ RETROK_m, INTV_KC_M }, { RETROK_n, INTV_KC_N }, { RETROK_o, INTV_KC_O }, { RETROK_p, INTV_KC_P },
		{ RETROK_q, INTV_KC_Q }, { RETROK_r, INTV_KC_R }, { RETROK_s, INTV_KC_S }, { RETROK_t, INTV_KC_T },
		{ RETROK_u, INTV_KC_U }, { RETROK_v, INTV_KC_V }, { RETROK_w, INTV_KC_W }, { RETROK_x, INTV_KC_X },
		{ RETROK_y, INTV_KC_Y }, { RETROK_z, INTV_KC_Z },
		{ RETROK_0, INTV_KC_0 }, { RETROK_1, INTV_KC_1 }, { RETROK_2, INTV_KC_2 }, { RETROK_3, INTV_KC_3 },
		{ RETROK_4, INTV_KC_4 }, { RETROK_5, INTV_KC_5 }, { RETROK_6, INTV_KC_6 }, { RETROK_7, INTV_KC_7 },
		{ RETROK_8, INTV_KC_8 }, { RETROK_9, INTV_KC_9 },
		{ RETROK_SPACE, INTV_KC_SPACE }, { RETROK_COMMA, INTV_KC_COMMA }, { RETROK_PERIOD, INTV_KC_PERIOD },
		{ RETROK_SLASH, INTV_KC_SLASH }, { RETROK_SEMICOLON, INTV_KC_SEMICOLON }, { RETROK_QUOTE, INTV_KC_QUOTE },
		{ RETROK_MINUS, INTV_KC_MINUS }, { RETROK_EQUALS, INTV_KC_EQUALS },
		{ RETROK_LEFTBRACKET, INTV_KC_LEFT_BRACKET }, { RETROK_RIGHTBRACKET, INTV_KC_RIGHT_BRACKET },
		{ RETROK_RETURN, INTV_KC_RETURN }, { RETROK_BACKSPACE, INTV_KC_DEL }, { RETROK_DELETE, INTV_KC_DEL },
		{ RETROK_ESCAPE, INTV_KC_ESC }, { RETROK_TAB, INTV_KC_TAB },
		{ RETROK_LCTRL, INTV_KC_CTRL }, { RETROK_RCTRL, INTV_KC_CTRL },
		{ RETROK_LSHIFT, INTV_KC_SHIFT }, { RETROK_RSHIFT, INTV_KC_SHIFT },
		{ RETROK_CAPSLOCK, INTV_KC_LOCK }, { RETROK_F1, INTV_KC_REPEAT }, { RETROK_HOME, INTV_KC_CLEAR },
		{ RETROK_LEFT, INTV_KC_LEFT }, { RETROK_RIGHT, INTV_KC_RIGHT }, { RETROK_UP, INTV_KC_UP }, { RETROK_DOWN, INTV_KC_DOWN },
	};
	memset(intv.kcKeys, 0, sizeof(intv.kcKeys));
	for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keys[i].key)) {
			intv.kcKeys[keys[i].kcKey >> 3] |= (uint8_t) (1u << (keys[i].kcKey & 7));
		}
	}
}

// The D-pad directions a pad's left stick presses, a bit at each one's RETRO_DEVICE_ID_JOYPAD_* number
static unsigned dpadStick(unsigned port) {
	return leftStickDpad ? stickDpadHeld(input_state_cb, port) : 0;
}

// Whether a pad's button is held, or its direction by the stick (`stick` is dpadStick's)
static bool padHeld(unsigned port, unsigned id, unsigned stick) {
	return (stick & (1u << id)) || input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id);
}

// The Odyssey²: a pad's joystick (D-pad, or the left stick) and button, and the keys its
// other buttons press on the keyboard
static uint8_t readJoystick(unsigned port) {
	uint8_t bits = 0;
	static const struct {
		unsigned id;
		uint8_t bit;
	} directions[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, O2_UP }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, O2_RIGHT },
		{ RETRO_DEVICE_ID_JOYPAD_DOWN, O2_DOWN }, { RETRO_DEVICE_ID_JOYPAD_LEFT, O2_LEFT },
		{ RETRO_DEVICE_ID_JOYPAD_B, O2_FIRE }, { RETRO_DEVICE_ID_JOYPAD_A, O2_FIRE },
	};
	unsigned const stick = dpadStick(port);
	for (size_t i = 0; i < sizeof(directions) / sizeof(*directions); i++) {
		if (padHeld(port, directions[i].id, stick)) {
			bits |= directions[i].bit;
		}
	}
	return bits;
}

static void readO2Keys(void) {
	static const struct {
		unsigned key;
		uint8_t o2Key;
	} keys[] = {
		{ RETROK_0, O2_KEY_0 }, { RETROK_1, O2_KEY_1 }, { RETROK_2, O2_KEY_2 }, { RETROK_3, O2_KEY_3 },
		{ RETROK_4, O2_KEY_4 }, { RETROK_5, O2_KEY_5 }, { RETROK_6, O2_KEY_6 }, { RETROK_7, O2_KEY_7 },
		{ RETROK_8, O2_KEY_8 }, { RETROK_9, O2_KEY_9 },
		{ RETROK_KP0, O2_KEY_0 }, { RETROK_KP1, O2_KEY_1 }, { RETROK_KP2, O2_KEY_2 }, { RETROK_KP3, O2_KEY_3 },
		{ RETROK_KP4, O2_KEY_4 }, { RETROK_KP5, O2_KEY_5 }, { RETROK_KP6, O2_KEY_6 }, { RETROK_KP7, O2_KEY_7 },
		{ RETROK_KP8, O2_KEY_8 }, { RETROK_KP9, O2_KEY_9 },
		{ RETROK_a, O2_KEY_A }, { RETROK_b, O2_KEY_B }, { RETROK_c, O2_KEY_C }, { RETROK_d, O2_KEY_D },
		{ RETROK_e, O2_KEY_E }, { RETROK_f, O2_KEY_F }, { RETROK_g, O2_KEY_G }, { RETROK_h, O2_KEY_H },
		{ RETROK_i, O2_KEY_I }, { RETROK_j, O2_KEY_J }, { RETROK_k, O2_KEY_K }, { RETROK_l, O2_KEY_L },
		{ RETROK_m, O2_KEY_M }, { RETROK_n, O2_KEY_NO }, { RETROK_o, O2_KEY_O }, { RETROK_p, O2_KEY_P },
		{ RETROK_q, O2_KEY_Q }, { RETROK_r, O2_KEY_R }, { RETROK_s, O2_KEY_S }, { RETROK_t, O2_KEY_T },
		{ RETROK_u, O2_KEY_U }, { RETROK_v, O2_KEY_V }, { RETROK_w, O2_KEY_W }, { RETROK_x, O2_KEY_X },
		{ RETROK_y, O2_KEY_YES }, { RETROK_z, O2_KEY_Z },
		{ RETROK_SPACE, O2_KEY_SPACE }, { RETROK_SLASH, O2_KEY_QUESTION }, { RETROK_QUESTION, O2_KEY_QUESTION },
		{ RETROK_PERIOD, O2_KEY_PERIOD }, { RETROK_KP_PERIOD, O2_KEY_PERIOD },
		{ RETROK_PLUS, O2_KEY_PLUS }, { RETROK_KP_PLUS, O2_KEY_PLUS }, { RETROK_MINUS, O2_KEY_MINUS },
		{ RETROK_KP_MINUS, O2_KEY_MINUS }, { RETROK_ASTERISK, O2_KEY_TIMES }, { RETROK_KP_MULTIPLY, O2_KEY_TIMES },
		{ RETROK_KP_DIVIDE, O2_KEY_DIVIDE }, { RETROK_EQUALS, O2_KEY_EQUALS }, { RETROK_KP_EQUALS, O2_KEY_EQUALS },
		{ RETROK_BACKSPACE, O2_KEY_CLEAR }, { RETROK_DELETE, O2_KEY_CLEAR },
		{ RETROK_RETURN, O2_KEY_ENTER }, { RETROK_KP_ENTER, O2_KEY_ENTER },
	};
	static const struct {
		unsigned id;
		uint8_t o2Key;
	} buttons[] = {
		{ RETRO_DEVICE_ID_JOYPAD_START, O2_KEY_1 }, { RETRO_DEVICE_ID_JOYPAD_SELECT, O2_KEY_ENTER },
		{ RETRO_DEVICE_ID_JOYPAD_L, O2_KEY_1 }, { RETRO_DEVICE_ID_JOYPAD_R, O2_KEY_2 },
		{ RETRO_DEVICE_ID_JOYPAD_L2, O2_KEY_3 }, { RETRO_DEVICE_ID_JOYPAD_R2, O2_KEY_4 },
		{ RETRO_DEVICE_ID_JOYPAD_L3, O2_KEY_0 }, { RETRO_DEVICE_ID_JOYPAD_R3, O2_KEY_5 },
		{ RETRO_DEVICE_ID_JOYPAD_X, O2_KEY_YES }, { RETRO_DEVICE_ID_JOYPAD_Y, O2_KEY_NO },
	};
	// The Videopac+'s keyboard adds two rows; its Return is the number pad's Enter
	static const struct {
		unsigned key;
		uint8_t o2Key;
	} plusKeys[] = {
		{ RETROK_KP_ENTER, O2_KEY_RETURN }, { RETROK_CAPSLOCK, O2_KEY_LOCK }, { RETROK_SEMICOLON, O2_KEY_COLON },
		{ RETROK_BACKSLASH, O2_KEY_BAR }, { RETROK_RIGHTBRACKET, O2_KEY_BRACKET }, { RETROK_QUOTE, O2_KEY_UMLAUT },
		{ RETROK_COMMA, O2_KEY_COMMA }, { RETROK_LEFTBRACKET, O2_KEY_LESS }, { RETROK_LSHIFT, O2_KEY_SHIFT },
		{ RETROK_RSHIFT, O2_KEY_SHIFT }, { RETROK_END, O2_KEY_BREAK }, { RETROK_LCTRL, O2_KEY_CONTROL },
		{ RETROK_RCTRL, O2_KEY_CONTROL }, { RETROK_ESCAPE, O2_KEY_ESCAPE },
	};
	// The Odyssey³'s sixth row is an American typewriter's, with the - and = the main keyboard's are
	// (the number pad's stay the fifth row's); it has no Return, so the number pad's Enter is Enter
	static const struct {
		unsigned key;
		uint8_t o2Key;
	} o3Keys[] = {
		{ RETROK_RIGHTBRACKET, O3_KEY_RIGHT_BRACKET }, { RETROK_CAPSLOCK, O2_KEY_LOCK }, { RETROK_COMMA, O3_KEY_COMMA },
		{ RETROK_SEMICOLON, O3_KEY_SEMICOLON }, { RETROK_MINUS, O3_KEY_MINUS }, { RETROK_QUOTE, O3_KEY_QUOTE },
		{ RETROK_LEFTBRACKET, O3_KEY_LEFT_BRACKET }, { RETROK_EQUALS, O3_KEY_EQUALS }, { RETROK_LSHIFT, O2_KEY_SHIFT },
		{ RETROK_RSHIFT, O2_KEY_SHIFT }, { RETROK_END, O2_KEY_BREAK }, { RETROK_LCTRL, O2_KEY_CONTROL },
		{ RETROK_RCTRL, O2_KEY_CONTROL }, { RETROK_ESCAPE, O2_KEY_ESCAPE },
	};
	bool const o3 = o2.console == O2_CONSOLE_ODYSSEY3;
	memset(o2.keys, 0, sizeof(o2.keys));
	bool typing = false;
	for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		unsigned const key = keys[i].key;
		bool const elsewhere = o3 ? key == RETROK_MINUS || key == RETROK_EQUALS : o2.plus && key == RETROK_KP_ENTER;
		if (!elsewhere && input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, key)) {
			o2.keys[keys[i].o2Key >> 3] |= (uint8_t) (1 << (keys[i].o2Key & 7));
			typing = true;
		}
	}
	for (size_t i = 0; o2.plus && i < sizeof(plusKeys) / sizeof(*plusKeys); i++) {
		unsigned const key = o3 ? o3Keys[i].key : plusKeys[i].key;
		uint8_t const o2Key = o3 ? o3Keys[i].o2Key : plusKeys[i].o2Key;
		if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, key)) {
			o2.keys[o2Key >> 3] |= (uint8_t) (1 << (o2Key & 7));
			typing = true;
		}
	}
	// While the keyboard has a key down, the pads' keys are left alone: a frontend that has Return as
	// Start, or a digit as L, would otherwise press two keys for one
	for (unsigned port = 0; port < 2 && !typing; port++) {
		for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++) {
			if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id)) {
				o2.keys[buttons[i].o2Key >> 3] |= (uint8_t) (1 << (buttons[i].o2Key & 7));
			}
		}
	}
}

// The Odyssey²'s RAM for achievements, as RetroAchievements lays it out: the 8048's 64 bytes, then the
// 128 beside it
static uint8_t o2Memory[0x40 + 0x80];

static void refreshO2Memory(void) {
	memcpy(o2Memory, o2.m.cpu.ram, 0x40);
	memcpy(o2Memory + 0x40, o2.m.ram, 0x80);
}

// For achievements, memory as RetroAchievements reads an Intellivision: 128 bytes of (unused) video
// memory, then each 16-bit word at its address times 4, as a little-endian 32-bit value. Kept up to
// date after each frame.
static uint8_t achievementMemory[0x10000 * 4];
static uint8_t achievementPadding[128];

static void putWord(unsigned address, uint16_t value) {
	uint8_t* at = achievementMemory + (size_t) address * 4;
	at[0] = (uint8_t) value;
	at[1] = (uint8_t) (value >> 8);
}

static void refreshAchievementMemory(void) {
	for (unsigned i = 0; i < 0x40; i++) {
		putWord(i, intv.m.stic[i]);
	}
	for (unsigned i = 0; i < sizeof(intv.m.ram8); i++) {
		putWord(0x100 + i, intv.m.ram8[i]);
	}
	for (unsigned i = 0; i < sizeof(intv.m.ram16) / sizeof(*intv.m.ram16); i++) {
		putWord(0x200 + i, intv.m.ram16[i]);
	}
	for (unsigned i = 0; intv.layout.ramBits && i < intv.layout.ramWords && i < intv.layout.ramSpan; i++) {
		putWord(intv.layout.ramAddress + i, intv.m.cartRam[i]);
	}
	// The Intellicart's RAM where the map reads and writes it straight
	for (unsigned page = 0; intv.icartSaved && page < 256; page++) {
		if ((intv.layout.icartPage[page] & INTV_ICART_WRITE) && !(intv.layout.icartBanked >> (page >> 3) & 1)) {
			for (unsigned a = page * 256; a < page * 256 + 256; a++) {
				putWord(a, intv.icart[a]);
			}
		}
	}
	for (unsigned i = 0; i < sizeof(intv.m.gram); i++) {
		putWord(0x3800 + i, intv.m.gram[i]);
	}
	for (unsigned i = 0; intv.ecs && i < sizeof(intv.m.ecsRam); i++) {
		putWord(0x4000 + i, intv.m.ecsRam[i]);
	}
	for (unsigned i = 0x40; intv.layout.jlp && i < 0x1F80; i++) {
		putWord(0x8000 + i, intv.m.jlp[i]);
	}
}

// A picture's colours as RGB565, looked up in a palette of 16 or fewer (palette[pixel & mask], the mask 7
// or 15), 16 pixels at a time: the colours' low bytes and high bytes looked up apart and interleaved
// (ARM's TBL, SSSE3's PSHUFB), else one at a time
static void lookUpScalar(const uint16_t* palette, uint8_t mask, const uint8_t* in, uint16_t* out, size_t n) {
	for (size_t i = 0; i < n; i++) {
		out[i] = palette[in[i] & mask];
	}
}

#if defined(__ARM_NEON) || defined(__x86_64__) || defined(__i386__)
static void splitPalette(const uint16_t* palette, unsigned count, uint8_t* low, uint8_t* high) {
	for (unsigned i = 0; i < count; i++) {
		low[i] = (uint8_t) palette[i];
		high[i] = (uint8_t) (palette[i] >> 8);
	}
}
#endif

#if defined(__ARM_NEON)
static inline uint8x16_t lookUp16(uint8x16_t table, uint8x16_t index) {
#if defined(__aarch64__)
	return vqtbl1q_u8(table, index);
#else
	uint8x8x2_t const halves = { { vget_low_u8(table), vget_high_u8(table) } };
	return vcombine_u8(vtbl2_u8(halves, vget_low_u8(index)), vtbl2_u8(halves, vget_high_u8(index)));
#endif
}

static void lookUp(const uint16_t* palette, uint8_t mask, const uint8_t* in, uint16_t* out, size_t n) {
	uint8_t lows[16] = { 0 }, highs[16] = { 0 };
	splitPalette(palette, mask + 1u, lows, highs);
	uint8x16_t const low = vld1q_u8(lows), high = vld1q_u8(highs), masks = vdupq_n_u8(mask);
	size_t i = 0;
	for (; i + 16 <= n; i += 16) {
		uint8x16_t const index = vandq_u8(vld1q_u8(in + i), masks);
		uint8x16x2_t const pixels = { { lookUp16(low, index), lookUp16(high, index) } };
		vst2q_u8((uint8_t*) (out + i), pixels);
	}
	lookUpScalar(palette, mask, in + i, out + i, n - i);
}
#elif defined(__x86_64__) || defined(__i386__)
__attribute__((target("ssse3"))) static void lookUpSsse3(const uint16_t* palette, uint8_t mask, const uint8_t* in,
		uint16_t* out, size_t n) {
	uint8_t lows[16] = { 0 }, highs[16] = { 0 };
	splitPalette(palette, mask + 1u, lows, highs);
	__m128i const low = _mm_loadu_si128((const __m128i*) lows), high = _mm_loadu_si128((const __m128i*) highs);
	__m128i const masks = _mm_set1_epi8((char) mask);
	size_t i = 0;
	for (; i + 16 <= n; i += 16) {
		__m128i const index = _mm_and_si128(_mm_loadu_si128((const __m128i*) (in + i)), masks);
		__m128i const l = _mm_shuffle_epi8(low, index), h = _mm_shuffle_epi8(high, index);
		_mm_storeu_si128((__m128i*) (out + i), _mm_unpacklo_epi8(l, h));
		_mm_storeu_si128((__m128i*) (out + i + 8), _mm_unpackhi_epi8(l, h));
	}
	lookUpScalar(palette, mask, in + i, out + i, n - i);
}

static bool hasSsse3(void) {
	static int ssse3 = -1;
	if (ssse3 < 0) {
		__builtin_cpu_init();
		ssse3 = __builtin_cpu_supports("ssse3") != 0;
	}
	return ssse3;
}

static void lookUp(const uint16_t* palette, uint8_t mask, const uint8_t* in, uint16_t* out, size_t n) {
	(hasSsse3() ? lookUpSsse3 : lookUpScalar)(palette, mask, in, out, n);
}
#else
#define lookUp lookUpScalar
#endif

// The Cassette Vision's, from its 49 colours: 64-bit ARM's TBL reads a table of 64
static void lookUpCv(const uint8_t* in, uint16_t* out, size_t n) {
	size_t i = 0;
#if defined(__aarch64__)
	uint8_t lows[64] = { 0 }, highs[64] = { 0 };
	splitPalette(cvColors, CV_COLORS, lows, highs);
	uint8x16x4_t const low = vld1q_u8_x4(lows), high = vld1q_u8_x4(highs);
	for (; i + 16 <= n; i += 16) {
		uint8x16_t const index = vld1q_u8(in + i);
		uint8x16x2_t const pixels = { { vqtbl4q_u8(low, index), vqtbl4q_u8(high, index) } };
		vst2q_u8((uint8_t*) (out + i), pixels);
	}
#endif
	for (; i < n; i++) {
		out[i] = cvColors[in[i] % CV_COLORS];
	}
}

// The core's own files (the printer's text, Emu-Link's files, tapes) are named as the game starts, but the
// save folder can change while it runs: the app gives another once a netplay host's game is in the
// console, so that this device's own aren't written over. A path is put in the folder as it is now
// before it's written to; whether it was moved.
static bool followSaveFolder(char path[4096]) {
	const char* folder = NULL;
	if (!path[0] || !environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder || !folder[0]) {
		return false;
	}
	const char* const name = path_basename(path);
	size_t const length = strlen(folder);
	if (!strncmp(path, folder, length) && path[length] == '/' && name == path + length + 1) {
		return false;
	}
	char moved[4096];
	snprintf(moved, sizeof(moved), "%s/%s", folder, name);
	memcpy(path, moved, sizeof(moved));
	return true;
}

// The ECS's printer: what it prints goes on the end of a text file in the save folder, the game's name
// with " (printer).txt". A byte is kept once however often its frame runs (run-ahead, rewinding,
// netplay's replays), by its number among all the bytes printed.
static char printerPath[4096];
static uint32_t printedKept;
static bool printedText;

static void keepPrintout(void) {
	if (!intv.printoutLength || !printerPath[0]) {
		return;
	}
	uint32_t const first = intv.m.printed - (uint32_t) intv.printoutLength;
	if (intv.m.printed <= printedKept) {
		return;
	}
	char text[sizeof(intv.printout)];
	size_t length = 0;
	for (int i = 0; i < intv.printoutLength; i++) {
		uint8_t const c = intv.printout[i];
		// The Keyboard Component resets its printer (00 1E 0D) each time it starts: its control codes
		// aren't text, and a file starts with something printed
		bool const space = c == '\t' || c == '\n' || c == '\f' || c == '\r';
		if (first + (uint32_t) i < printedKept || (intv.kc && c < ' ' && !(space && printedText))) {
			continue;
		}
		printedText = true;
		text[length++] = (char) c;
	}
	printedKept = intv.m.printed;
	if (!length) {
		return;
	}
	followSaveFolder(printerPath);
	FILE* f = fopen(printerPath, "ab");
	if (f) {
		fwrite(text, 1, length, f);
		fclose(f);
	}
}

static void choosePrinterPath(const char* game) {
	printerPath[0] = 0;
	printedKept = 0;
	printedText = false;
	const char* folder = NULL;
	if (!game || !environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder || !folder[0]) {
		return;
	}
	// The game's name: after the last slash (or an archive's #), without its extension
	const char* name = game;
	for (const char* p = game; *p; p++) {
		if (*p == '/' || *p == '\\' || *p == '#') {
			name = p + 1;
		}
	}
	const char* const dot = strrchr(name, '.');
	int const length = dot ? (int) (dot - name) : (int) strlen(name);
	snprintf(printerPath, sizeof(printerPath), "%s/%.*s (printer).txt", folder, length, name);
}

// --- Emu-Link's files ---
//
// The Intellivision's Emu-Link files (src/intv/emulink.c) are kept in its state; on disk they're the
// files in the save folder's "<game> (Emu-Link)" folder. They're read from there once, as the game
// starts, and written back when the program closes, removes or renames a file and when the game is
// unloaded: nothing is read from the folder while the game runs, so run-ahead, rewinding and replays
// always see the files the state holds, and writing a file again however often its frame runs only
// writes what the state then holds. What was last written is remembered (linkOnDisk), so only a file
// that changed is written, and one the program removed or renamed is removed from the folder. Only
// names Emu-Link allows (letters, digits, '-', '_' and '.', 31 at most) are read or written, so
// nothing outside the game's folder can be reached.
static char linkFolder[4096];
static struct IntvLinkFile* linkOnDisk;

static void linkLog(enum retro_log_level level, const char* what, const char* path) {
	struct retro_log_callback log;
	if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) && log.log) {
		log.log(level, "arqCLSC: Emu-Link %s %s\n", what, path);
	}
}

static bool linkName(const char* name) {
	size_t const length = strlen(name);
	if (!length || length >= INTV_LINK_NAME || name[0] == '.') {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		if (!isalnum((unsigned char) name[i]) && name[i] != '-' && name[i] != '_' && name[i] != '.') {
			return false;
		}
	}
	return true;
}

static int compareNames(const void* a, const void* b) {
	return strcmp(*(char* const*) a, *(char* const*) b);
}

// The game's files read into its state (Emu-Link just turned on, with none), up to INTV_LINK_FILES of
// them by name, each up to INTV_LINK_FILE_SIZE bytes
static void linkStart(const char* game) {
	linkFolder[0] = 0;
	free(linkOnDisk);
	linkOnDisk = calloc(INTV_LINK_FILES, sizeof(*linkOnDisk));
	const char* folder = NULL;
	if (!linkOnDisk || !game || !environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder || !folder[0]) {
		return;
	}
	const char* name = game;
	for (const char* p = game; *p; p++) {
		if (*p == '/' || *p == '\\' || *p == '#') {
			name = p + 1;
		}
	}
	const char* const dot = strrchr(name, '.');
	int const length = dot ? (int) (dot - name) : (int) strlen(name);
	snprintf(linkFolder, sizeof(linkFolder), "%s/%.*s (Emu-Link)", folder, length, name);
	DIR* const dir = opendir(linkFolder);
	if (!dir) {
		return;
	}
	// By name, so every machine puts the same files in the same places
	char names[64][INTV_LINK_NAME];
	char* sorted[64];
	int count = 0;
	for (struct dirent* entry; count < 64 && (entry = readdir(dir));) {
		if (linkName(entry->d_name)) {
			memcpy(names[count], entry->d_name, strlen(entry->d_name) + 1);
			sorted[count] = names[count];
			count++;
		}
	}
	closedir(dir);
	qsort(sorted, (size_t) count, sizeof(*sorted), compareNames);
	int f = 0;
	for (int i = 0; i < count; i++) {
		char path[4200];
		snprintf(path, sizeof(path), "%s/%s", linkFolder, sorted[i]);
		struct stat info;
		bool taken = false;
		for (int g = 0; g < f; g++) {
			taken = taken || !strcasecmp(intv.link->file[g].name, sorted[i]);
		}
		FILE* file = NULL;
		// A link is left alone, so the program reads only files in its own folder
#ifdef _WIN32
		if (taken || stat(path, &info) || !S_ISREG(info.st_mode)) {
#else
		if (taken || lstat(path, &info) || !S_ISREG(info.st_mode)) {
#endif
			continue;
		}
		if (f == INTV_LINK_FILES || info.st_size > INTV_LINK_FILE_SIZE || !(file = fopen(path, "rb"))) {
			linkLog(RETRO_LOG_WARN, "leaves out (8 files of 32 KiB at most)", path);
			continue;
		}
		struct IntvLinkFile* const into = &intv.link->file[f];
		snprintf(into->name, sizeof(into->name), "%s", sorted[i]);
		into->length = (uint32_t) fread(into->data, 1, INTV_LINK_FILE_SIZE, file);
		fclose(file);
		linkOnDisk[f++] = *into;
	}
}

// The state's files written to the game's folder where they differ from what it holds
static void linkKeep(void) {
	if (!intv.link || !linkOnDisk || !linkFolder[0]) {
		return;
	}
	// In another folder, none of them is there yet
	if (followSaveFolder(linkFolder)) {
		memset(linkOnDisk, 0, INTV_LINK_FILES * sizeof(*linkOnDisk));
	}
	const struct IntvLinkFile* const files = intv.link->file;
	char path[4200];
	// Files the program removed, or renamed (a change of case too)
	for (int d = 0; d < INTV_LINK_FILES; d++) {
		bool kept = false;
		for (int f = 0; f < INTV_LINK_FILES && linkOnDisk[d].name[0]; f++) {
			kept = kept || !strcmp(files[f].name, linkOnDisk[d].name);
		}
		if (linkOnDisk[d].name[0] && !kept) {
			snprintf(path, sizeof(path), "%s/%s", linkFolder, linkOnDisk[d].name);
			remove(path);
			memset(&linkOnDisk[d], 0, sizeof(linkOnDisk[d]));
		}
	}
	for (int f = 0; f < INTV_LINK_FILES; f++) {
		if (!files[f].name[0]) {
			continue;
		}
		int d = -1;
		for (int i = 0; i < INTV_LINK_FILES && d < 0; i++) {
			d = !strcmp(linkOnDisk[i].name, files[f].name) ? i : -1;
		}
		if (d >= 0 && linkOnDisk[d].length == files[f].length && !memcmp(linkOnDisk[d].data, files[f].data, files[f].length)) {
			continue;
		}
		for (int i = 0; i < INTV_LINK_FILES && d < 0; i++) {
			d = !linkOnDisk[i].name[0] ? i : -1;
		}
		mkdir(linkFolder, 0755);
		snprintf(path, sizeof(path), "%s/%s", linkFolder, files[f].name);
		// Not through a link someone has left there, so the program writes only in its own folder
#ifdef _WIN32
		FILE* const file = fopen(path, "wb");
#else
		int const fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
		FILE* const file = fd >= 0 ? fdopen(fd, "wb") : NULL;
		if (fd >= 0 && !file) {
			close(fd);
		}
#endif
		bool const written = file && fwrite(files[f].data, 1, files[f].length, file) == files[f].length;
		if (file) {
			fclose(file);
		}
		if (written && d >= 0) {
			linkOnDisk[d] = files[f];
		} else if (!written) {
			linkLog(RETRO_LOG_ERROR, "couldn't write", path);
		}
	}
}

static void linkStop(void) {
	linkKeep();
	free(linkOnDisk);
	linkOnDisk = NULL;
	linkFolder[0] = 0;
}

// The controllers as Emu-Link's joystick calls read them in this frame
static void readLinkPads(void) {
	for (unsigned port = 0; port < 2; port++) {
		struct IntvLinkPad* const p = &intv.linkPad[port];
		for (unsigned stick = 0; stick < 2; stick++) {
			p->stick[stick][0] = input_state_cb(port, RETRO_DEVICE_ANALOG, stick, RETRO_DEVICE_ID_ANALOG_X);
			p->stick[stick][1] = input_state_cb(port, RETRO_DEVICE_ANALOG, stick, RETRO_DEVICE_ID_ANALOG_Y);
		}
		p->buttons = 0;
		for (unsigned id = 0; id < 16; id++) {
			p->buttons |= (uint16_t) ((input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id) != 0) << id);
		}
	}
}

static void keepTape(void);
static bool tapeSetEject(bool ejected);

// The on-screen keyboard over the frame in video, when it's open
static void oskDrawOn(unsigned width, unsigned height) {
	// (Told of the picture's size while it's closed too, as a finger's place depends on it)
	oskDraw(video, width, width, height);
}

// A Service Test cartridge's LEDs, drawn in the picture's top right corner as the cartridge shows them:
// each digit 9 by 15 dots, its segments red when lit and dark red when not, its point beside it
static void drawO2Led(void) {
	static const struct {
		uint8_t x, y, w, h;
	} segments[8] = {
		{ 1, 0, 7, 1 }, { 8, 1, 1, 6 }, { 8, 8, 1, 6 }, { 1, 14, 7, 1 }, { 0, 8, 1, 6 }, { 0, 1, 1, 6 }, { 1, 7, 7, 1 },
		{ 10, 14, 1, 1 },
	};
	for (unsigned d = 0; d < o2.ledDigits; d++) {
		unsigned const left = O2_WIDTH - 8 - 13 * (o2.ledDigits - d), top = 6;
		for (unsigned i = 0; i < 8; i++) {
			uint16_t const color = o2.led.segments[d] >> i & 1 ? 0xF800 : 0x3000;
			for (unsigned y = 0; y < segments[i].h; y++) {
				for (unsigned x = 0; x < segments[i].w; x++) {
					video[(top + segments[i].y + y) * O2_WIDTH + left + segments[i].x + x] = color;
				}
			}
		}
	}
}

static void runO2(void) {
	uint8_t const first = readJoystick(0), second = readJoystick(1);
	// Controller 1 is the joystick P20-P22 = 0 picks (the one 77 of the set's 132 games read, 12 the
	// other alone) unless they're swapped
	o2.joy[0] = swapJoysticks ? second : first;
	o2.joy[1] = swapJoysticks ? first : second;
	readO2Keys();
	oskApply();
	o2RunFrame(&o2);
	refreshO2Memory();
	// A recording on the Home Computer Module's tape is kept once its motor stops
	if (o2.tape.changed && !(o2.computer.cassette & 0x81)) {
		keepTape();
	}
	if (o2.soundFrames) {
		audio_batch_cb(o2.sound, (size_t) o2.soundFrames);
	}
	int av = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &av) && !(av & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, O2_WIDTH, O2_HEIGHT, O2_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(colors, 15, o2.picture, video, O2_WIDTH * O2_HEIGHT);
	drawO2Led();
	oskDrawOn(O2_WIDTH, O2_HEIGHT);
	video_cb(video, O2_WIDTH, O2_HEIGHT, O2_WIDTH * sizeof(uint16_t));
}

// The Adventure Vision's controller: the joystick (or the left stick) and its four buttons
static uint8_t readAvPad(void) {
	static const struct {
		unsigned id;
		uint8_t bit;
	} bits[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, AV_UP }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, AV_RIGHT },
		{ RETRO_DEVICE_ID_JOYPAD_DOWN, AV_DOWN }, { RETRO_DEVICE_ID_JOYPAD_LEFT, AV_LEFT },
		{ RETRO_DEVICE_ID_JOYPAD_B, AV_BUTTON_1 }, { RETRO_DEVICE_ID_JOYPAD_A, AV_BUTTON_2 },
		{ RETRO_DEVICE_ID_JOYPAD_Y, AV_BUTTON_3 }, { RETRO_DEVICE_ID_JOYPAD_X, AV_BUTTON_4 },
	};
	uint8_t pad = 0;
	for (size_t i = 0; i < sizeof(bits) / sizeof(*bits); i++) {
		if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, bits[i].id)) {
			pad |= bits[i].bit;
		}
	}
	// The stick's 4 ways, the nearer axis
	if (dpadStick(0)) {
		int const x = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		int const y = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
		pad |= abs(x) > abs(y) ? (x < 0 ? AV_LEFT : AV_RIGHT) : (y < 0 ? AV_UP : AV_DOWN);
	}
	return pad;
}

// For achievements: the 8048's 64 bytes, then the 1K of RAM
static uint8_t avMemory[0x40 + 0x400];

static void runAv(void) {
	av.pad = readAvPad();
	oskApply();
	avRunFrame(&av);
	memcpy(avMemory, av.m.cpu.ram, 0x40);
	memcpy(avMemory + 0x40, av.m.ram, 0x400);
	if (av.soundFrames) {
		audio_batch_cb(av.samples, (size_t) av.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, AV_WIDTH, AV_HEIGHT, AV_WIDTH * sizeof(uint16_t));
		return;
	}
	// Red LEDs: each pixel's brightness, red with a touch of green and blue (as MAME has them)
	// (worked out rather than looked up, so the compiler does many at a time; v * 171 >> 14 is v / 96)
	for (int i = 0; i < AV_WIDTH * AV_HEIGHT; i++) {
		uint16_t const v = av.picture[i];
		video[i] = (uint16_t) ((v & 0xF8) << 8 | v >> 6 << 5 | (uint16_t) (v * 171) >> 14);
	}
	video_cb(video, AV_WIDTH, AV_HEIGHT, AV_WIDTH * sizeof(uint16_t));
}

// A pot's value from a stick's axis: the Arcadia's sticks read 0 (up or left) to 254, about 0x70 in the
// middle (as the notes on the specification's copy and MAME have it)
static uint8_t arcPot(int axis) {
	return (uint8_t) (axis < 0 ? 0x70 + axis * 0x70 / 32768 : 0x70 + axis * 0x8E / 32767);
}

// The keypad key the right stick points at: 1 to 9 laid out three by three (5, the middle, is R3)
static uint16_t arcStickKey(int x, int y) {
	if (!pushed(x, y)) {
		return 0;
	}
	int const column = x < -0x2000 ? 0 : x > 0x2000 ? 2 : 1;
	int const row = y < -0x2000 ? 0 : y > 0x2000 ? 2 : 1;
	static const uint16_t keys[3][3] = {
		{ ARC_KEY_1, ARC_KEY_2, ARC_KEY_3 },
		{ ARC_KEY_4, 0, ARC_KEY_6 },
		{ ARC_KEY_7, ARC_KEY_8, ARC_KEY_9 },
	};
	return keys[row][column];
}

// For achievements: 1800-1AFF as the 2650 sees it (the first RAM, the keypads' area as 0, the UVI's
// 128 bytes, the second RAM)
static uint8_t arcMemory[0x300];

static void refreshArcMemory(void) {
	memcpy(arcMemory, arc.m.ram, 0x100);
	memset(arcMemory + 0x100, 0, 0x80);
	memcpy(arcMemory + 0x180, arc.m.uvi, 0x80);
	memcpy(arcMemory + 0x200, arc.m.ram + 0x100, 0x100);
}

static void runArc(void) {
	arc.panel = 0;
	for (unsigned port = 0; port < 2; port++) {
		int x = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		int y = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT)) {
			x = -32768;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT)) {
			x = 32767;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP)) {
			y = -32768;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN)) {
			y = 32767;
		}
		arc.stick[port][0] = arcPot(y);
		arc.stick[port][1] = arcPot(x);
		static const struct {
			unsigned id;
			uint16_t key;
		} keys[] = {
			{ RETRO_DEVICE_ID_JOYPAD_B, ARC_KEY_2 }, { RETRO_DEVICE_ID_JOYPAD_A, ARC_KEY_2 },
			{ RETRO_DEVICE_ID_JOYPAD_L, ARC_KEY_CLEAR }, { RETRO_DEVICE_ID_JOYPAD_R, ARC_KEY_ENTER },
			{ RETRO_DEVICE_ID_JOYPAD_L3, ARC_KEY_0 }, { RETRO_DEVICE_ID_JOYPAD_R3, ARC_KEY_5 },
		};
		// The Palladium's keypads have no side buttons and four more keys: 13 to 15 in a row above 1, 16
		// and 3, and 16 between 1 and 3
		static const struct {
			unsigned id;
			uint16_t key;
		} palladiumKeys[] = {
			{ RETRO_DEVICE_ID_JOYPAD_B, ARC_KEY_2 }, { RETRO_DEVICE_ID_JOYPAD_A, ARC_KEY_16 },
			{ RETRO_DEVICE_ID_JOYPAD_L, ARC_KEY_CLEAR }, { RETRO_DEVICE_ID_JOYPAD_R, ARC_KEY_ENTER },
			{ RETRO_DEVICE_ID_JOYPAD_L3, ARC_KEY_0 }, { RETRO_DEVICE_ID_JOYPAD_R3, ARC_KEY_5 },
			{ RETRO_DEVICE_ID_JOYPAD_L2, ARC_KEY_13 }, { RETRO_DEVICE_ID_JOYPAD_X, ARC_KEY_14 },
			{ RETRO_DEVICE_ID_JOYPAD_R2, ARC_KEY_15 },
		};
		uint16_t held = arcStickKey(input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X),
			input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y));
		if (arc.model == ARC_PALLADIUM) {
			for (size_t i = 0; i < sizeof(palladiumKeys) / sizeof(*palladiumKeys); i++) {
				if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, palladiumKeys[i].id)) {
					held |= palladiumKeys[i].key;
				}
			}
		} else {
			for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
				if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, keys[i].id)) {
					held |= keys[i].key;
				}
			}
		}
		arc.keys[port] = held;
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START)) {
			arc.panel |= ARC_START;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT)) {
			arc.panel |= ARC_SELECT;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y)) {
			arc.panel |= ARC_OPTION;
		}
	}
	oskApply();
	arcRunFrame(&arc);
	refreshArcMemory();
	if (arc.soundFrames) {
		audio_batch_cb(arc.samples, (size_t) arc.soundFrames);
	}
	unsigned const height = (unsigned) arcHeight(&arc);
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, ARC_WIDTH, height, ARC_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(arcColors, ARC_COLORS - 1, arc.picture, video, ARC_WIDTH * height);
	oskDrawOn(ARC_WIDTH, height);
	video_cb(video, ARC_WIDTH, height, ARC_WIDTH * sizeof(uint16_t));
}

// A pot's value from a stick's axis: the VC 4000's sticks read 20 (left or up) to 225, 122 in the middle
static uint8_t vcPot(int axis) {
	int const middle = VC_STICK_CENTRE;
	return (uint8_t) (axis < 0 ? middle + axis * (middle - VC_STICK_MIN) / 32768
		: middle + axis * (VC_STICK_MAX - middle) / 32767);
}

// For achievements: the cartridge's RAM (1800-1BFF), the keypads' page (1E00-1EFF, as 0) and the PVI's
// 256 bytes (1F00-1FFF), as the 2650 sees them
static uint8_t vcMemory[0x600];
// And the Elektor's, by RetroAchievements' map: its RAM (0800-1BFF), a page unused, its I/O (1D00-1EFF: the
// PSGs' registers, the rest as 0) and the PVI's bytes
static uint8_t elektorMemory[0x1800];

static void refreshVcMemory(void) {
	if (vc.elektor) {
		memcpy(elektorMemory, vc.e.ram, sizeof(vc.e.ram));
		memcpy(elektorMemory + 0x1500, vc.e.psg[0].regs, 16);
		memcpy(elektorMemory + 0x1510, vc.e.psg[1].regs, 16);
		memcpy(elektorMemory + 0x1700, vc.m.pvi, 0x100);
		return;
	}
	memcpy(vcMemory, vc.m.ram, 0x400);
	memset(vcMemory + 0x400, 0, 0x100);
	memcpy(vcMemory + 0x500, vc.m.pvi, 0x100);
}

static void runVc(void) {
	vc.panel = 0;
	for (unsigned port = 0; port < 2; port++) {
		int x = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		int y = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT)) {
			x = -32768;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT)) {
			x = 32767;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP)) {
			y = -32768;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN)) {
			y = 32767;
		}
		vc.stick[port][0] = vcPot(x);
		vc.stick[port][1] = vcPot(y);
		static const struct {
			unsigned id;
			uint16_t key;
		} keys[] = {
			{ RETRO_DEVICE_ID_JOYPAD_B, VC_KEY_2 }, { RETRO_DEVICE_ID_JOYPAD_A, VC_KEY_2 },
			{ RETRO_DEVICE_ID_JOYPAD_L, VC_KEY_ENTER }, { RETRO_DEVICE_ID_JOYPAD_R, VC_KEY_CLEAR },
			{ RETRO_DEVICE_ID_JOYPAD_L3, VC_KEY_0 }, { RETRO_DEVICE_ID_JOYPAD_R3, VC_KEY_5 },
		};
		static const uint16_t pad[3][3] = {
			{ VC_KEY_1, VC_KEY_2, VC_KEY_3 },
			{ VC_KEY_4, 0, VC_KEY_6 },
			{ VC_KEY_7, VC_KEY_8, VC_KEY_9 },
		};
		int const kx = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
		int const ky = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
		uint16_t held = pushed(kx, ky) ? pad[ky < -0x2000 ? 0 : ky > 0x2000 ? 2 : 1][kx < -0x2000 ? 0 : kx > 0x2000 ? 2 : 1] : 0;
		for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
			if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, keys[i].id)) {
				held |= keys[i].key;
			}
		}
		vc.keys[port] = held;
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START)) {
			vc.panel |= VC_START;
		}
		if (vc.elektor && input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y)) {
			vc.panel |= VC_ELEKTOR_LC;
		}
		if (vc.elektor && input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT)) {
			vc.keys[port] |= VC_KEY_1;
		}
		if (!vc.elektor && input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT)) {
			vc.panel |= VC_SELECT;
		}
	}
	oskApply();
	vcRunFrame(&vc);
	refreshVcMemory();
	// A recording on the Elektor's tape is kept once the recorder stops
	if (vc.elektor && vc.tape.changed && !vcTapeRunning(&vc)) {
		keepTape();
	}
	if (vc.soundFrames) {
		audio_batch_cb(vc.samples, (size_t) vc.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, VC_WIDTH, VC_HEIGHT, VC_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(vcColors, vc.halfBright ? 15 : 7, vc.picture, video, VC_WIDTH * VC_HEIGHT);
	oskDrawOn(VC_WIDTH, VC_HEIGHT);
	video_cb(video, VC_WIDTH, VC_HEIGHT, VC_WIDTH * sizeof(uint16_t));
}

// The Channel F: each controller's eight ways (the left stick or the pad for the four directions), and the
// console's four buttons from either
static void runChf(void) {
	static const struct {
		unsigned id;
		uint8_t bit;
	} ways[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, CHF_UP }, { RETRO_DEVICE_ID_JOYPAD_DOWN, CHF_DOWN },
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, CHF_LEFT }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, CHF_RIGHT },
		{ RETRO_DEVICE_ID_JOYPAD_B, CHF_PUSH }, { RETRO_DEVICE_ID_JOYPAD_A, CHF_PULL },
		{ RETRO_DEVICE_ID_JOYPAD_L, CHF_TWIST_LEFT }, { RETRO_DEVICE_ID_JOYPAD_R, CHF_TWIST_RIGHT },
	}, console[] = {
		{ RETRO_DEVICE_ID_JOYPAD_Y, CHF_TIME }, { RETRO_DEVICE_ID_JOYPAD_X, CHF_HOLD },
		{ RETRO_DEVICE_ID_JOYPAD_SELECT, CHF_MODE }, { RETRO_DEVICE_ID_JOYPAD_START, CHF_START },
	};
	chf.buttons = 0;
	for (unsigned port = 0; port < 2; port++) {
		uint8_t held = 0;
		unsigned const stick = dpadStick(port);
		for (size_t i = 0; i < sizeof(ways) / sizeof(*ways); i++) {
			if (padHeld(port, ways[i].id, stick)) {
				held |= ways[i].bit;
			}
		}
		chf.pad[port] = held;
		for (size_t i = 0; i < sizeof(console) / sizeof(*console); i++) {
			if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, console[i].id)) {
				chf.buttons |= console[i].bit;
			}
		}
	}
	oskApply();
	chfRunFrame(&chf);
	if (chf.soundFrames) {
		audio_batch_cb(chf.samples, (size_t) chf.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, CHF_WIDTH, CHF_HEIGHT, CHF_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(chfColors, CHF_COLORS - 1, chf.picture, video, CHF_WIDTH * CHF_HEIGHT);
	oskDrawOn(CHF_WIDTH, CHF_HEIGHT);
	video_cb(video, CHF_WIDTH, CHF_HEIGHT, CHF_WIDTH * sizeof(uint16_t));
}

// The Cassette Vision: controller 1 is the console's left side (its lever on the pad, Push 1 on B and Push
// 2 on A, the left stick turning the upper left knob and the right stick the lower left), controller 2
// its right side (the other lever, Push 3 and 4, the upper and lower right knobs); controller 1's Start,
// Select and X are start, select and option, and L and R move the slide switch a step. The knobs and the
// slide stay where they're left, in the states (as the frontend's inputs aren't), with whether L and R
// were held, so a run-ahead or netplay replay moves the slide on the same frame. The light gun in the
// console's connector is the pointer or the light gun (port 1's), as the Light Gun option has it.
static bool cvSlideHeld[2];
static bool aimPen(bool gun, int width, int height, int* aimX, int* aimY, bool* down);
static void drawCrosshair(int width, int height, int aimX, int aimY, bool down);
static void runCv(void) {
	static const uint16_t lever[2][2] = { { CV_LEVER1_LEFT, CV_LEVER1_RIGHT }, { CV_LEVER2_LEFT, CV_LEVER2_RIGHT } };
	static const uint16_t push[2][2] = { { CV_PUSH1, CV_PUSH2 }, { CV_PUSH3, CV_PUSH4 } };
	static const unsigned knob[2][2] = { { CV_KNOB_UL, CV_KNOB_LL }, { CV_KNOB_UR, CV_KNOB_LR } };
	uint16_t held = 0;
	for (unsigned port = 0; port < 2; port++) {
		held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT) ? lever[port][0] : 0;
		held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT) ? lever[port][1] : 0;
		held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B) ? push[port][0] : 0;
		held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A) ? push[port][1] : 0;
		// A lever is left, off or right: both ways held is off
		if ((held & lever[port][0]) && (held & lever[port][1])) held &= (uint16_t) ~(lever[port][0] | lever[port][1]);
		for (unsigned k = 0; k < 2; k++) {
			int const x = input_state_cb(port, RETRO_DEVICE_ANALOG, k ? RETRO_DEVICE_INDEX_ANALOG_RIGHT : RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X);
			if (x < -0x1000 || x > 0x1000) {
				int const turned = cv.knobs[knob[port][k]] + x / 0x1000;
				cv.knobs[knob[port][k]] = (uint8_t) (turned < 0 ? 0 : turned > 0xFF ? 0xFF : turned);
			}
		}
	}
	held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START) ? CV_START : 0;
	held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT) ? CV_SELECT : 0;
	held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X) ? CV_OPTION : 0;
	cv.buttons = held;
	for (unsigned i = 0; i < 2; i++) {
		bool const now = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, i ? RETRO_DEVICE_ID_JOYPAD_R : RETRO_DEVICE_ID_JOYPAD_L) != 0;
		if (now && !cvSlideHeld[i]) {
			cv.slide = (uint8_t) (i ? (cv.slide < 5 ? cv.slide + 1 : 5) : (cv.slide > 1 ? cv.slide - 1 : 1));
		}
		cvSlideHeld[i] = now;
	}
	// The light gun: where it points as the beam passes, and its trigger
	bool gunDown = false;
	if (cvGun) {
		(void) aimPen(cvGunGun, CV_WIDTH, CV_HEIGHT, &cvAimX, &cvAimY, &gunDown);
	}
	cv.gun = cvGun;
	cv.gunX = cvGun ? cvAimX : -1;
	cv.gunY = cvGun ? cvAimY : -1;
	cv.gunTrigger = gunDown;
	oskApply();
	cvRunFrame(&cv);
	if (cv.soundFrames) {
		audio_batch_cb(cv.samples, (size_t) cv.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, CV_WIDTH, CV_HEIGHT, CV_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUpCv(cv.picture, video, CV_WIDTH * CV_HEIGHT);
	if (cvGun && cvCrosshair) {
		drawCrosshair(CV_WIDTH, CV_HEIGHT, cvAimX, cvAimY, gunDown);
	}
	oskDrawOn(CV_WIDTH, CV_HEIGHT);
	video_cb(video, CV_WIDTH, CV_HEIGHT, CV_WIDTH * sizeof(uint16_t));
}

// The Super Cassette Vision: each controller's lever (the pad or the left stick) and two buttons; on
// controller 1 also the console's keypad (Start EN, Select CL, Y, X, L and R the keys 1 to 4) and its
// Pause button (L2), and on the keyboard the keypad: the digits or the number pad, Enter for EN and
// Backspace or Delete for CL
static void runScv(void) {
	for (unsigned port = 0; port < 2; port++) {
		unsigned const stick = dpadStick(port);
		uint8_t pad = 0;
		pad |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_UP, stick) ? SCV_UP : 0;
		pad |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_DOWN, stick) ? SCV_DOWN : 0;
		pad |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_LEFT, stick) ? SCV_LEFT : 0;
		pad |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_RIGHT, stick) ? SCV_RIGHT : 0;
		pad |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B) ? SCV_BUTTON1 : 0;
		pad |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A) ? SCV_BUTTON2 : 0;
		scv.pad[port] = pad;
	}
	static const struct {
		unsigned id;
		uint16_t key;
	} keys[] = {
		{ RETRO_DEVICE_ID_JOYPAD_START, SCV_KEY_EN }, { RETRO_DEVICE_ID_JOYPAD_SELECT, SCV_KEY_CL },
		{ RETRO_DEVICE_ID_JOYPAD_Y, 1u << 1 }, { RETRO_DEVICE_ID_JOYPAD_X, 1u << 2 },
		{ RETRO_DEVICE_ID_JOYPAD_L, 1u << 3 }, { RETRO_DEVICE_ID_JOYPAD_R, 1u << 4 },
	};
	uint16_t held = 0;
	for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, keys[i].id) ? keys[i].key : 0;
	}
	for (unsigned k = 0; k < 10; k++) {
		if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_0 + k) || input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_KP0 + k)) {
			held |= (uint16_t) (1u << k);
		}
	}
	held |= input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_RETURN) || input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_KP_ENTER)
		? SCV_KEY_EN : 0;
	held |= input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_BACKSPACE) || input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_DELETE)
		? SCV_KEY_CL : 0;
	scv.keys = held;
	scv.pause = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2) != 0;
	oskApply();
	scvRunFrame(&scv);
	if (scv.soundFrames) {
		audio_batch_cb(scv.samples, (size_t) scv.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, SCV_WIDTH, SCV_HEIGHT, SCV_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(scvColors, SCV_COLORS - 1, scv.picture, video, SCV_WIDTH * SCV_HEIGHT);
	oskDrawOn(SCV_WIDTH, SCV_HEIGHT);
	video_cb(video, SCV_WIDTH, SCV_HEIGHT, SCV_WIDTH * sizeof(uint16_t));
}

// Where a light pen points on a picture `width` by `height`, from the pointer or the light gun, and whether
// it's against the screen (the pointer pressed, the trigger held); false when it's off the picture
static bool aimPen(bool gun, int width, int height, int* aimX, int* aimY, bool* down) {
	unsigned const device = gun ? RETRO_DEVICE_LIGHTGUN : RETRO_DEVICE_POINTER;
	int16_t const x = input_state_cb(0, device, 0, gun ? RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X : RETRO_DEVICE_ID_POINTER_X);
	int16_t const y = input_state_cb(0, device, 0, gun ? RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y : RETRO_DEVICE_ID_POINTER_Y);
	bool const off = input_state_cb(0, device, 0, gun ? RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN
		: RETRO_DEVICE_ID_POINTER_IS_OFFSCREEN) != 0;
	*down = input_state_cb(0, device, 0, gun ? RETRO_DEVICE_ID_LIGHTGUN_TRIGGER : RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
	// -0x7FFF to 0x7FFF across the picture; 0x8000 (-32768) is off it, and a pointer that's only known
	// while it touches (0, 0 otherwise) is nowhere until then
	if (off || x == -0x8000 || y == -0x8000 || (!gun && !*down && !x && !y)) {
		*aimX = *aimY = -1;
		*down = false;
		return false;
	}
	int const ax = (int) (((int32_t) x + 0x7FFF) * width / 0xFFFF);
	int const ay = (int) (((int32_t) y + 0x7FFF) * height / 0xFFFF);
	*aimX = ax < 0 ? 0 : ax >= width ? width - 1 : ax;
	*aimY = ay < 0 ? 0 : ay >= height ? height - 1 : ay;
	return true;
}

// A pixel of the light pen's cross over the colour `under`: white or light grey over a dark colour, black or
// dark grey over a light one, the first while the pen is against the screen
static uint16_t crossOver(uint16_t under, bool down) {
	unsigned const light = 2 * (under >> 11) + ((under >> 5) & 0x3F) + 2 * (under & 0x1F);
	return light > 93 ? (down ? 0x0000 : 0x4208) : (down ? 0xFFFF : 0x8410);
}

// A pixel of the cross, scale by scale of the picture in `out` (its rows `stride` long)
static void crossPixel(uint16_t* out, int stride, int x, int y, int scale, bool down) {
	for (int j = 0; j < scale; j++) {
		for (int i = 0; i < scale; i++) {
			uint16_t* const p = &out[(y * scale + j) * stride + x * scale + i];
			*p = crossOver(*p, down);
		}
	}
}

// A small cross where a light pen points on a picture (`width` by `height`, drawn `scale` times that in
// `out`, whose rows are `stride` long), standing out from what it's over, and stronger while it's against
// the screen (a mouse's pointer, unlike the pen in a player's hand, can't be seen)
static void drawCrosshairIn(uint16_t* out, int stride, int width, int height, int scale, int aimX, int aimY,
	bool down) {
	if (aimX < 0) {
		return;
	}
	for (int d = -4; d <= 4; d++) {
		if (d >= -1 && d <= 1) {
			continue;
		}
		int const x = aimX + d, y = aimY + d;
		if (x >= 0 && x < width) {
			crossPixel(out, stride, x, aimY, scale, down);
		}
		if (y >= 0 && y < height) {
			crossPixel(out, stride, aimX, y, scale, down);
		}
	}
}

static void drawCrosshair(int width, int height, int aimX, int aimY, bool down) {
	drawCrosshairIn(video, width, width, height, 1, aimX, aimY, down);
}

// The Vectrex's light pen, in pixels of the 1x picture at any scale (with the imager's two pictures side
// by side, of whichever one it points at)
static void readPen(void) {
	bool down;
	aimPen(vxPenGun, (vx.eyes && vxView == VX_VIEW_SIDE ? 2 : 1) * VX_WIDTH, VX_HEIGHT, &vxAimX, &vxAimY, &down);
	vx.penDown = down;
	if (vxAimX >= 0) {
		vx.penX = (int16_t) (vxAimX % VX_WIDTH);
		vx.penY = (int16_t) vxAimY;
	}
}

// One line of a tile of the Vectrex's picture (count pixels from picture index i) into out: grey, through
// the overlay, one eye of the imager's, or the two as an anaglyph
enum { VX_SHOW_GREY, VX_SHOW_OVERLAY, VX_SHOW_EYE, VX_SHOW_ANAGLYPH };

static void vxShowSpan(int how, uint16_t* restrict out, size_t i, size_t count, const uint8_t* restrict p) {
	size_t const n = vx.plane;
	const uint8_t* restrict const overlay = vxOverlay;
	switch (how) {
	case VX_SHOW_OVERLAY:
		// The beam's light through the overlay's colour (x / 255 for x up to 255 * 255 as
		// (x + 1 + (x >> 8)) >> 8, exactly, so it runs in 16-bit lanes)
		for (size_t k = 0; k < count; k++) {
			uint16_t const g = p[i + k];
			uint16_t const xr = (uint16_t) (g * overlay[i + k]), xg = (uint16_t) (g * overlay[n + i + k]),
				xb = (uint16_t) (g * overlay[2 * n + i + k]);
			uint16_t const r = (uint16_t) ((xr + 1 + (xr >> 8)) >> 8), gr = (uint16_t) ((xg + 1 + (xg >> 8)) >> 8),
				b = (uint16_t) ((xb + 1 + (xb >> 8)) >> 8);
			out[k] = (uint16_t) ((r >> 3) << 11 | (gr >> 2) << 5 | b >> 3);
		}
		break;
	case VX_SHOW_EYE:
		for (size_t k = 0; k < count; k++) {
			out[k] = (uint16_t) ((p[i + k] >> 3) << 11 | (p[n + i + k] >> 2) << 5 | p[2 * n + i + k] >> 3);
		}
		break;
	case VX_SHOW_ANAGLYPH: {
		// The left eye's light in red, the right's in green and blue
		const uint8_t* restrict const right = p + 3 * n;
		for (size_t k = 0; k < count; k++) {
			uint8_t const l = MOST(MOST(p[i + k], p[n + i + k]), p[2 * n + i + k]);
			uint8_t const r = MOST(MOST(right[i + k], right[n + i + k]), right[2 * n + i + k]);
			out[k] = (uint16_t) ((l >> 3) << 11 | (r >> 2) << 5 | r >> 3);
		}
		break;
	}
	default:
		// The grey worked out rather than looked up, so the loop runs 8 or 16 pixels at a time
		for (size_t k = 0; k < count; k++) {
			unsigned const g = p[i + k];
			out[k] = (uint16_t) ((g >> 3) << 11 | (g >> 2) << 5 | g >> 3);
		}
		break;
	}
}

// The Vectrex's picture to show, at its scale, into out: the grey one (through the overlay when there is
// one), or the imager's. Only the tiles that may hold light are worked out; a dark one is made black once
// and then left alone. A row of tiles at a time, line by line, each run of tiles side by side that need
// the same done at once, so the memory goes by in long straight runs.
static void vxVideo(uint16_t* restrict out) {
	size_t const width = (size_t) vx.width, tileWidth = (size_t) vx.tileWidth;
	int const how = !vx.eyes ? (vxOverlay && vxOverlayOn ? VX_SHOW_OVERLAY : VX_SHOW_GREY)
		: vxView == VX_VIEW_ANAGLYPH ? VX_SHOW_ANAGLYPH : VX_SHOW_EYE;
	size_t const wide = vx.eyes && vxView == VX_VIEW_SIDE ? 2 : 1;
	for (unsigned eye = 0; eye < wide; eye++) {
		// The eye shown (one view, or each side by side), its planes, its tiles' marks and where its picture
		// goes in out
		unsigned const which = wide == 2 ? eye : vx.eyes && vxView == VX_VIEW_RIGHT ? 1 : 0;
		const uint8_t* const p = vx.eyes ? vx.eyes + which * 3 * vx.plane : vx.picture;
		size_t const offset = wide == 2 ? eye * width : 0;
		for (size_t row = 0; row * VX_TILE_COLUMNS < vx.tiles; row++) {
			// What each tile of the row needs: 2 worked out, 1 made black, 0 nothing
			uint8_t need[VX_TILE_COLUMNS];
			bool some = false;
			for (unsigned c = 0; c < VX_TILE_COLUMNS; c++) {
				size_t const t = row * VX_TILE_COLUMNS + c;
				bool const lit = vx.lit[which][t] || (how == VX_SHOW_ANAGLYPH && vx.lit[1][t]);
				need[c] = lit ? 2 : vxShownKnown && vxShownDark[eye][t] ? 0 : 1;
				vxShownDark[eye][t] = !lit;
				some = some || need[c];
			}
			if (!some) {
				continue;
			}
			for (size_t y = row * VX_TILE_LINES; y < (row + 1) * VX_TILE_LINES; y++) {
				uint16_t* const line = out + y * wide * width + offset;
				for (unsigned c = 0; c < VX_TILE_COLUMNS;) {
					unsigned end = c + 1;
					while (end < VX_TILE_COLUMNS && need[end] == need[c]) end++;
					size_t const left = c * tileWidth, count = (end - c) * tileWidth;
					if (need[c] == 2) {
						vxShowSpan(how, line + left, y * width + left, count, p);
					} else if (need[c] == 1) {
						memset(line + left, 0, count * sizeof(uint16_t));
					}
					c = end;
				}
			}
		}
	}
	vxShownKnown = true;
}

// The light pen's cross, where it points on the picture at 1x (as the game sees it), drawn at the
// picture's scale
static void vxDrawCrosshair(uint16_t* out) {
	if ((vx.port2 == VX_LIGHT_PEN || vx.port1 == VX_LIGHT_PEN) && vxCrosshair) {
		int const wide = vx.eyes && vxView == VX_VIEW_SIDE ? 2 : 1;
		drawCrosshairIn(out, wide * vx.width, wide * VX_WIDTH, VX_HEIGHT, vx.scale, vxAimX, vxAimY, vx.penDown);
		// The cross is over the picture now, so next frame's dark tiles can't be taken as shown
		if (vxAimX >= 0) {
			vxShownKnown = false;
		}
	}
}

// The Vectrex: each controller's stick is the left analog stick, or the pad pushing it all the way, and
// its four buttons A, B, X and Y, or the shoulder buttons in their row's order (L, R, L2, R2). With the
// light pen or the 3D imager in the second port there's no second controller; with the light pen in the
// first, controller 1 is the second controller.
static void runVx(void) {
	static const unsigned buttons[2][4] = {
		{ RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y },
		{ RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2 },
	};
	if (vx.port2 == VX_LIGHT_PEN || vx.port1 == VX_LIGHT_PEN) {
		readPen();
	}
	unsigned const first = vx.port1 == VX_LIGHT_PEN ? 1u : 0u;
	for (unsigned c = 0; c < 2; c++) {
		vx.buttons[c] = 0;
		vx.stick[c][0] = vx.stick[c][1] = 0;
	}
	for (unsigned port = 0; port < vxControllers(); port++) {
		uint8_t held = 0;
		for (unsigned i = 0; i < 4; i++) {
			bool const down = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[0][i]) ||
				input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[1][i]);
			held |= down ? (uint8_t) (1u << i) : 0u;
		}
		vx.buttons[first + port] = held;
		int x = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X) / 256;
		int y = -input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y) / 256;
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT)) {
			x = -128;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT)) {
			x = 127;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP)) {
			y = 127;
		} else if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN)) {
			y = -128;
		}
		vx.stick[first + port][0] = (int8_t) (x < -128 ? -128 : x > 127 ? 127 : x);
		vx.stick[first + port][1] = (int8_t) (y < -128 ? -128 : y > 127 ? 127 : y);
	}
	vxRunFrame(&vx);
	if (vx.soundFrames) {
		audio_batch_cb(vx.samples, (size_t) vx.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	unsigned const width = (vx.eyes && vxView == VX_VIEW_SIDE ? 2 : 1) * (unsigned) vx.width;
	unsigned const height = (unsigned) vx.height;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, width, height, width * sizeof(uint16_t));
		return;
	}
	uint16_t* const out = vx.scale > 1 ? vxFrame : video;
	vxVideo(out);
	vxDrawCrosshair(out);
	video_cb(out, width, height, width * sizeof(uint16_t));
}

// The Studio II's colours (and its clones'), as the frontend's
static uint16_t s2Colors565[S2_COLORS];

// The Studio II (and the MPT-02 and the Visicom): controller 1 is keypad A and controller 2 keypad B. The
// pad (or the left stick) presses the key in its direction, 2, 8, 4 or 6, or the corner key between two,
// 1, 3, 7 or 9; the buttons press 0, 5 and the corner keys. The number pad is keypad A's keys and the row
// of digits keypad B's.
static void runS2(void) {
	static const struct {
		unsigned id;
		uint8_t key;
	} buttons[] = {
		{ RETRO_DEVICE_ID_JOYPAD_B, 0 }, { RETRO_DEVICE_ID_JOYPAD_A, 5 }, { RETRO_DEVICE_ID_JOYPAD_Y, 1 },
		{ RETRO_DEVICE_ID_JOYPAD_X, 3 }, { RETRO_DEVICE_ID_JOYPAD_L, 7 }, { RETRO_DEVICE_ID_JOYPAD_R, 9 },
	};
	// The key for each way the pad points (bit 0 up, 1 down, 2 left, 3 right), none for none or opposites
	static const int8_t pointed[16] = { -1, 2, 8, -1, 4, 1, 7, 4, 6, 3, 9, 6, -1, 2, 8, -1 };
	for (unsigned port = 0; port < 2; port++) {
		unsigned const stick = dpadStick(port);
		unsigned ways = 0;
		ways |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_UP, stick) ? 1u : 0u;
		ways |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_DOWN, stick) ? 2u : 0u;
		ways |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_LEFT, stick) ? 4u : 0u;
		ways |= padHeld(port, RETRO_DEVICE_ID_JOYPAD_RIGHT, stick) ? 8u : 0u;
		uint16_t keys = 0;
		if (pointed[ways] >= 0) {
			keys |= (uint16_t) S2_KEY(pointed[ways]);
		}
		for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++) {
			if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id)) {
				keys |= (uint16_t) S2_KEY(buttons[i].key);
			}
		}
		for (unsigned k = 0; k < 10; k++) {
			if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, port ? RETROK_0 + k : RETROK_KP0 + k)) {
				keys |= (uint16_t) S2_KEY(k);
			}
		}
		s2.keys[port] = keys;
	}
	oskApply();
	s2RunFrame(&s2);
	if (s2.soundFrames) {
		audio_batch_cb(s2.samples, (size_t) s2.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, S2_WIDTH, (unsigned) s2Height(&s2), S2_WIDTH * sizeof(uint16_t));
		return;
	}
	unsigned const height = (unsigned) s2Height(&s2);
	if (s2.model == S2_STUDIO2) {
		// Its two colours as a choice between them, which the compiler makes many dots at a time (a lookup
		// it makes one at a time, a sixth of the Studio II's frame on a small ARM core)
		uint16_t const off = s2Colors565[0], on = s2Colors565[1];
		for (unsigned i = 0; i < S2_WIDTH * S2_HEIGHT; i++) {
			video[i] = s2.picture[i] ? on : off;
		}
	} else {
		lookUp(s2Colors565, S2_COLORS - 1, s2.picture, video, S2_WIDTH * height);
	}
	oskDrawOn(S2_WIDTH, height);
	video_cb(video, S2_WIDTH, height, S2_WIDTH * sizeof(uint16_t));
}

// The Astrocade's knobs as L and R have turned them, kept in its states (as the frontend's inputs aren't)
// so that run-ahead and netplay turn them the same; and its palette as the frontend's colours
static uint8_t astroKnob[4];
static uint16_t astroColors[ASTRO_COLORS];

// The Astrocade's picture from its 256 colours. On 64-bit ARM a line at a time, its colours' low bytes and
// then their high bytes, each from four tables of 64 (TBL and TBX, which leaves what's outside its table)
#if defined(__aarch64__)
static inline void lookUpAstroBytes(const uint8_t* table, const uint8_t* in, uint8_t* out) {
	uint8x16x4_t const t0 = vld1q_u8_x4(table), t1 = vld1q_u8_x4(table + 64), t2 = vld1q_u8_x4(table + 128),
		t3 = vld1q_u8_x4(table + 192);
	for (unsigned i = 0; i < ASTRO_WIDTH; i += 16) {
		uint8x16_t const index = vld1q_u8(in + i);
		uint8x16_t v = vqtbl4q_u8(t0, index);
		v = vqtbx4q_u8(v, t1, veorq_u8(index, vdupq_n_u8(0x40)));
		v = vqtbx4q_u8(v, t2, veorq_u8(index, vdupq_n_u8(0x80)));
		v = vqtbx4q_u8(v, t3, veorq_u8(index, vdupq_n_u8(0xC0)));
		vst1q_u8(out + i, v);
	}
}

_Static_assert(ASTRO_WIDTH % 16 == 0, "a line is whole vectors");
static void lookUpAstro(const uint8_t* in, uint16_t* out) {
	uint8_t lows[ASTRO_COLORS], highs[ASTRO_COLORS], low[ASTRO_WIDTH], high[ASTRO_WIDTH];
	splitPalette(astroColors, ASTRO_COLORS, lows, highs);
	for (unsigned y = 0; y < ASTRO_HEIGHT; y++, in += ASTRO_WIDTH, out += ASTRO_WIDTH) {
		lookUpAstroBytes(lows, in, low);
		lookUpAstroBytes(highs, in, high);
		for (unsigned i = 0; i < ASTRO_WIDTH; i += 16) {
			uint8x16x2_t const pixels = { { vld1q_u8(low + i), vld1q_u8(high + i) } };
			vst2q_u8((uint8_t*) (out + i), pixels);
		}
	}
}
#else
static void lookUpAstro(const uint8_t* in, uint16_t* out) {
	for (unsigned i = 0; i < ASTRO_WIDTH * ASTRO_HEIGHT; i++) {
		out[i] = astroColors[in[i]];
	}
}
#endif

// The Astrocade: each hand controller's stick (the pad or the left stick), trigger (B or A) and knob (the
// right stick, pushed, points it, and springs back to where L and R, held, have turned it); and the
// keypad from controller 1's buttons (1-4, 0 and =) and the computer's keyboard (all 24 keys)
static void runAstro(void) {
	static const struct {
		unsigned id;
		uint8_t bit;
	} ways[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, ASTRO_UP }, { RETRO_DEVICE_ID_JOYPAD_DOWN, ASTRO_DOWN },
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, ASTRO_LEFT }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, ASTRO_RIGHT },
		{ RETRO_DEVICE_ID_JOYPAD_B, ASTRO_TRIGGER }, { RETRO_DEVICE_ID_JOYPAD_A, ASTRO_TRIGGER },
	};
	static const struct {
		unsigned id;
		uint32_t key;
	} padKeys[] = {
		{ RETRO_DEVICE_ID_JOYPAD_Y, ASTRO_KEY_1 }, { RETRO_DEVICE_ID_JOYPAD_X, ASTRO_KEY_2 },
		{ RETRO_DEVICE_ID_JOYPAD_L2, ASTRO_KEY_3 }, { RETRO_DEVICE_ID_JOYPAD_R2, ASTRO_KEY_4 },
		{ RETRO_DEVICE_ID_JOYPAD_SELECT, ASTRO_KEY_0 }, { RETRO_DEVICE_ID_JOYPAD_START, ASTRO_KEY_EQUALS },
	};
	// The digits, the number pad's signs, and the block above the arrows as the keypad's top two rows
	// (Insert C, Home up, Page Up down; Delete MR, End MS, Page Down CH); Backspace is CE, Shift and 5 %
	static const struct {
		unsigned key;
		uint32_t astroKey;
	} keyboard[] = {
		{ RETROK_KP0, ASTRO_KEY_0 }, { RETROK_KP1, ASTRO_KEY_1 }, { RETROK_KP2, ASTRO_KEY_2 }, { RETROK_KP3, ASTRO_KEY_3 },
		{ RETROK_KP4, ASTRO_KEY_4 }, { RETROK_KP5, ASTRO_KEY_5 }, { RETROK_KP6, ASTRO_KEY_6 }, { RETROK_KP7, ASTRO_KEY_7 },
		{ RETROK_KP8, ASTRO_KEY_8 }, { RETROK_KP9, ASTRO_KEY_9 },
		{ RETROK_0, ASTRO_KEY_0 }, { RETROK_1, ASTRO_KEY_1 }, { RETROK_2, ASTRO_KEY_2 }, { RETROK_3, ASTRO_KEY_3 },
		{ RETROK_4, ASTRO_KEY_4 }, { RETROK_6, ASTRO_KEY_6 }, { RETROK_7, ASTRO_KEY_7 },
		{ RETROK_8, ASTRO_KEY_8 }, { RETROK_9, ASTRO_KEY_9 },
		{ RETROK_KP_PERIOD, ASTRO_KEY_POINT }, { RETROK_PERIOD, ASTRO_KEY_POINT },
		{ RETROK_KP_ENTER, ASTRO_KEY_EQUALS }, { RETROK_KP_EQUALS, ASTRO_KEY_EQUALS }, { RETROK_EQUALS, ASTRO_KEY_EQUALS },
		{ RETROK_KP_PLUS, ASTRO_KEY_PLUS }, { RETROK_KP_MINUS, ASTRO_KEY_MINUS }, { RETROK_MINUS, ASTRO_KEY_MINUS },
		{ RETROK_KP_MULTIPLY, ASTRO_KEY_TIMES }, { RETROK_KP_DIVIDE, ASTRO_KEY_DIVIDE }, { RETROK_SLASH, ASTRO_KEY_DIVIDE },
		{ RETROK_INSERT, ASTRO_KEY_C }, { RETROK_HOME, ASTRO_KEY_UP }, { RETROK_PAGEUP, ASTRO_KEY_DOWN },
		{ RETROK_DELETE, ASTRO_KEY_MR }, { RETROK_END, ASTRO_KEY_MS }, { RETROK_PAGEDOWN, ASTRO_KEY_CH },
		{ RETROK_BACKSPACE, ASTRO_KEY_CE },
	};
	for (unsigned port = 0; port < 4; port++) {
		uint8_t held = 0;
		unsigned const stick = dpadStick(port);
		for (size_t i = 0; i < sizeof(ways) / sizeof(*ways); i++) {
			if (padHeld(port, ways[i].id, stick)) {
				held |= ways[i].bit;
			}
		}
		astro.handle[port] = held;
		// The games move things left as the knob's reading rises, so L raises it and the stick's right lowers
		int turned = astroKnob[port];
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L)) {
			turned += 4;
		}
		if (input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R)) {
			turned -= 4;
		}
		astroKnob[port] = (uint8_t) (turned < 0 ? 0 : turned > 0xFF ? 0xFF : turned);
		int const knob = input_state_cb(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
		int const pointed = 0x80 - knob / 256;
		astro.knob[port] = knob < -0x1000 || knob > 0x1000 ? (uint8_t) (pointed < 0 ? 0 : pointed > 0xFF ? 0xFF : pointed)
			: astroKnob[port];
	}
	astro.keypad = 0;
	for (size_t i = 0; i < sizeof(padKeys) / sizeof(*padKeys); i++) {
		if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, padKeys[i].id)) {
			astro.keypad |= padKeys[i].key;
		}
	}
	for (size_t i = 0; i < sizeof(keyboard) / sizeof(*keyboard); i++) {
		if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keyboard[i].key)) {
			astro.keypad |= keyboard[i].astroKey;
		}
	}
	if (input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_5)) {
		bool const shift = input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_LSHIFT) ||
			input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_RSHIFT);
		astro.keypad |= shift ? ASTRO_KEY_PERCENT : ASTRO_KEY_5;
	}
	// The light pen: its trigger held as the scan crosses where it points
	bool penDown = false;
	if (astroPen && aimPen(astroPenGun, ASTRO_WIDTH, ASTRO_HEIGHT, &astroAimX, &astroAimY, &penDown)) {
		astro.penX = (int16_t) astroAimX;
		astro.penY = (int16_t) astroAimY;
	}
	astro.penTrigger = penDown;
	oskApply();
	astroRunFrame(&astro);
	// A recording on the tape is kept once the recorder stops
	if (astro.tape.changed && !astroTapeRunning(&astro)) {
		keepTape();
	}
	if (astro.soundFrames) {
		audio_batch_cb(astro.samples, (size_t) astro.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, ASTRO_WIDTH, ASTRO_HEIGHT, ASTRO_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUpAstro(astro.picture, video);
	if (astroPen && astroCrosshair) {
		drawCrosshair(ASTRO_WIDTH, ASTRO_HEIGHT, astroAimX, astroAimY, penDown);
	}
	oskDrawOn(ASTRO_WIDTH, ASTRO_HEIGHT);
	video_cb(video, ASTRO_WIDTH, ASTRO_HEIGHT, ASTRO_WIDTH * sizeof(uint16_t));
}

static void runPv(void) {
	static const struct {
		unsigned id;
		uint8_t button;
	} buttons[] = {
		{ RETRO_DEVICE_ID_JOYPAD_UP, PV_UP }, { RETRO_DEVICE_ID_JOYPAD_DOWN, PV_DOWN },
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, PV_LEFT }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, PV_RIGHT },
		{ RETRO_DEVICE_ID_JOYPAD_B, PV_ATTACK1 }, { RETRO_DEVICE_ID_JOYPAD_A, PV_ATTACK2 },
		{ RETRO_DEVICE_ID_JOYPAD_START, PV_START }, { RETRO_DEVICE_ID_JOYPAD_SELECT, PV_SELECT },
	};
	for (unsigned port = 0; port < 2; port++) {
		uint8_t held = 0;
		unsigned const stick = dpadStick(port);
		for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++) {
			if (padHeld(port, buttons[i].id, stick)) {
				held |= buttons[i].button;
			}
		}
		pv.pad[port] = held;
	}
	pvRunFrame(&pv);
	if (pv.soundFrames) {
		audio_batch_cb(pv.samples, (size_t) pv.soundFrames);
	}
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, PV_WIDTH, PV_HEIGHT, PV_WIDTH * sizeof(uint16_t));
		return;
	}
	lookUp(pvColors, PV_COLORS - 1, pv.picture, video, PV_WIDTH * PV_HEIGHT);
	video_cb(video, PV_WIDTH, PV_HEIGHT, PV_WIDTH * sizeof(uint16_t));
}

// --- Cheats: the frontend's codes, each AAAA:VV (AAAA:VVVV on the Intellivision), several joined by +
// or new lines, written into RAM before every frame. AAAA is the address the console's CPU writes the
// RAM at (on the 8048 consoles and the Channel F, whose RAM is beside the CPU's address space, its
// place in the RAM retro_get_memory_data gives; the README's Cheats section has each console's).
// They're kept by the frontend's index and parsed again when one changes, as arqGEN does (the format is
// arqMOS's); save states don't hold them, and nothing else is changed by them. RetroArch's cheat search
// reads the RAM retro_get_memory_data gives, or with a memory map only the parts marked system RAM (its
// cheat_manager.c), so its offsets are these addresses only where that RAM is laid out as the CPU sees
// it. jzIntv's cheats (its doc/jzintv/cheat.txt) are pokes of an address and data bound to a key; here
// a code holds its value every frame instead.

// As many as Arqulators' app takes from a file. The lists grow as they're needed.
enum { CHEATS_MOST = 65536 };
static struct CheatCode {
	char* text;
	bool on;
}* cheatCodes;
static unsigned cheatCodeRoom, cheatsOnCount;
static struct CheatWrite {
	uint16_t address, value;
}* cheatWrites;
static size_t cheatWriteCount, cheatWriteRoom;
// Whether any cheat is on (the frame's one test), and whether they've changed since last parsed
static bool cheatsOn, cheatsChanged;

// Where a cheat at a CPU address writes: a byte or a word of RAM and the bits it has; false for an
// address that isn't RAM. The Intellivision's 8-bit RAM is a byte, its narrower RAM a word with fewer
// bits.
struct CheatTarget {
	uint8_t* byte;
	uint16_t* word;
	uint16_t mask;
};

static bool intvCheatTarget(unsigned a, struct CheatTarget* t) {
	t->mask = 0xFFFF;
	if (a >= 0x100 && a < 0x1F0) {
		t->byte = &intv.m.ram8[a - 0x100];
		return true;
	}
	if (a >= 0x200 && a < 0x360) {
		t->word = &intv.m.ram16[a - 0x200];
		return true;
	}
	if (a >= 0x360 && a < 0x400 && intv.lowRam) {
		t->word = &intv.low[a - 0x360];
		return true;
	}
	if (a >= intv.layout.ramAddress && intv.layout.ramBits && a - intv.layout.ramAddress < intv.layout.ramWords &&
		a - intv.layout.ramAddress < intv.layout.ramSpan) {
		t->word = &intv.m.cartRam[a - intv.layout.ramAddress];
		t->mask = (uint16_t) ((1u << intv.layout.ramBits) - 1);
		return true;
	}
	unsigned const page = a >> 8;
	if (intv.icartSaved && (intv.layout.icartPage[page] & INTV_ICART_WRITE) && !(intv.layout.icartBanked >> (page >> 3) & 1)) {
		t->word = &intv.icart[a];
		t->mask = intv.layout.icartPage[page] & INTV_ICART_NARROW ? 0xFF : 0xFFFF;
		return true;
	}
	if (a >= 0x3800 && a < 0x3A00 && intv.gram) {
		t->byte = &intv.gram[a & intv.gramAddressMask];
		return true;
	}
	if (a >= 0x4000 && a < 0x4800 && intv.ecs) {
		t->byte = &intv.m.ecsRam[a - 0x4000];
		return true;
	}
	if (a >= 0x8040 && a < 0x9F80 && intv.layout.jlp) {
		t->word = &intv.m.jlp[a - 0x8000];
		return true;
	}
	return false;
}

static bool cheatTarget(unsigned a, struct CheatTarget* t) {
	t->byte = NULL;
	t->word = NULL;
	t->mask = 0xFF;
	switch (machine) {
	case MACHINE_ELEKTOR: // Only what clscMachine says: it's MACHINE_VC here
		return false;
	case MACHINE_INTV:
		return intvCheatTarget(a, t);
	case MACHINE_O2:
		// The 8048's 64 bytes at 00-3F, then the 128 it reaches with MOVX at 40-BF
		t->byte = a < 0x40 ? &o2.m.cpu.ram[a] : a < 0xC0 ? &o2.m.ram[a - 0x40] : NULL;
		break;
	case MACHINE_AV:
		// The 8048's 64 bytes at 00-3F, then the 1K at 40-43F
		t->byte = a < 0x40 ? &av.m.cpu.ram[a] : a < 0x440 ? &av.m.ram[a - 0x40] : NULL;
		break;
	case MACHINE_ARC: {
		// The two 256-byte RAMs in the UVI's 1K (1800-18FF and 1A00-1AFF), wherever the 2650 sees it
		bool uvi;
		if (arc.model == ARC_PALLADIUM) {
			uvi = (a & 0x7C00) == 0x1800;
		} else {
			unsigned const piece = (a & 0x3FFF) >> 12;
			uvi = a < 0x8000 && (piece == 1 || (piece == 3 && arc.romSize <= 0x2000));
		}
		unsigned const which = a >> 8 & 3;
		if (uvi && (which == 0 || which == 2)) {
			t->byte = &arc.m.ram[(which ? 0x100 : 0) | (a & 0xFF)];
		}
		break;
	}
	case MACHINE_VC: {
		// The PVI's bytes below its I/O ones (1F00-1FBF), and a cartridge's RAM, as the 2650 sees them
		unsigned const b = a & 0x1FFF;
		if (a >= 0x8000) {
			break;
		}
		if (vc.elektor) {
			t->byte = b >= 0x800 && b < 0x1C00 ? &vc.e.ram[b - 0x800] : b >= 0x1F00 && b < 0x1FC0 ? &vc.m.pvi[b & 0xFF] : NULL;
		} else if ((b & 0x1700) == 0x1700) {
			t->byte = (b & 0xFF) < 0xC0 ? &vc.m.pvi[b & 0xFF] : NULL;
		} else if ((b & 0x1700) != 0x1600 && (vc.cart == VC_CART_CHESS ? b >= 0x1800 : vc.cart == VC_CART_RAM && b >= 0x1000)) {
			t->byte = &vc.m.ram[b & 0x3FF];
		}
		break;
	}
	case MACHINE_PV:
		t->byte = a >= 0x8000 && a < 0xC000 ? &pv.m.ram[a & 0x7FF] : NULL;
		break;
	case MACHINE_CHF:
		// The scratchpad's 64 bytes at 00-3F (beside the F8's address space), and a cartridge's RAM at
		// 2800-2FFF
		if (a < 0x40) {
			t->byte = &chf.m.cpu.r[a];
		} else if (a >= 0x2800 && a < 0x3000 &&
			(chf.cart == CHF_CART_RAM || chf.cart == CHF_CART_MULTI || chf.cart == CHF_CART_MULTI_OLD)) {
			t->byte = &chf.m.ram[a & 0x7FF];
		}
		break;
	case MACHINE_ASTRO:
		t->byte = a >= 0x4000 && a < 0x5000 ? &astro.m.ram[a & 0xFFF] : astroExpRam(&astro, (uint16_t) a);
		break;
	case MACHINE_S2:
		// The pages the 1802's writes reach, and the MPT-02's colour RAM (3 bits)
		if (s2.writes[a >> 8 & 0xFF]) {
			t->byte = &s2.writes[a >> 8 & 0xFF][a & 0xFF];
		} else if (s2.model == S2_MPT02 && (a & 0xFC0) == 0xB00) {
			t->byte = &s2.m.color[a & 0x3F];
			t->mask = 7;
		}
		break;
	case MACHINE_VX:
		// The 1K at C800 (twice), and a cartridge's RAM where it has it
		if (a >= 0xC800 && a < 0xD000) {
			t->byte = &vx.m.ram[a & 0x3FF];
		} else if (a < 0x8000 && a >= vx.ramFrom && a < vx.ramTo) {
			t->byte = &vx.rom[a];
		}
		break;
	case MACHINE_SCV:
		// The CPU's 128 bytes at FF80, a cartridge's RAM, and the video chip's RAM (2000-33FF, repeated
		// through 0000-7FFF above the BIOS)
		if (a >= 0xFF80) {
			t->byte = &scv.m.cpu.ram[a - 0xFF80];
		} else if (a >= 0xE000 && scv.cart == SCV_CART_32K_RAM) {
			t->byte = &scv.m.cartRam[a - 0xE000];
		} else if (a >= 0xF000 && scv.cart == SCV_CART_128K_RAM) {
			t->byte = &scv.m.cartRam[a - 0xF000];
		} else if (a >= 0x1000 && a < 0x8000 && (a & 0x1FFF) < 0x1400) {
			t->byte = &scv.m.vram[a & 0x1FFF];
		}
		break;
	case MACHINE_CV:
		// The chip's 128 words, a byte each with 7 bits
		if (a < 0x80) {
			t->byte = &cv.m.ram[a >> 2][a & 3];
			t->mask = 0x7F;
		}
		break;
	}
	return t->byte != NULL;
}

// A code's writes into the list: false if it isn't understood (bad is then 1) or one isn't RAM (2)
static bool cheatParse(const char* code, int* bad) {
	unsigned const valueDigits = machine == MACHINE_INTV ? 4 : 2;
	while (*code) {
		while (*code == ' ' || *code == '\t' || *code == '+' || *code == '\n' || *code == '\r' || *code == ',' || *code == ';') {
			code++;
		}
		if (!*code) {
			break;
		}
		char* end;
		unsigned long address = strtoul(code, &end, 16), value;
		if ((size_t) (end - code) == 4 + valueDigits && !isspace((unsigned char) *code) && *code != '-') {
			value = address & (valueDigits == 4 ? 0xFFFF : 0xFF);
			address >>= 4 * valueDigits;
		} else if (end - code >= 1 && end - code <= 4 && *code != '-' && (*end == ':' || *end == ' ' || *end == '=')) {
			const char* digits = end + 1;
			value = strtoul(digits, &end, 16);
			if (end == digits || (size_t) (end - digits) > valueDigits || !isxdigit((unsigned char) *digits)) {
				*bad = 1;
				return false;
			}
		} else {
			*bad = 1;
			return false;
		}
		struct CheatTarget t;
		if (!cheatTarget((unsigned) address, &t)) {
			*bad = 2;
			return false;
		}
		if (cheatWriteCount == cheatWriteRoom) {
			size_t const room = cheatWriteRoom ? cheatWriteRoom * 2 : 64;
			struct CheatWrite* const grown = realloc(cheatWrites, room * sizeof *grown);
			if (!grown) {
				return false;
			}
			cheatWrites = grown;
			cheatWriteRoom = room;
		}
		cheatWrites[cheatWriteCount++] = (struct CheatWrite) { (uint16_t) address, (uint16_t) value };
		code = end;
		while (*code == ' ' || *code == '\t') {
			code++;
		}
		if (*code && *code != '+' && *code != '\n' && *code != '\r' && *code != ',' && *code != ';') {
			*bad = 1;
			return false;
		}
	}
	return true;
}

// Before a frame: the codes parsed again if they've changed, then written. A target is found each
// frame, as an option's reset can move what's behind an address (an expansion board, a TutorVision).
static void cheatsApply(void) {
	if (cheatsChanged) {
		cheatsChanged = false;
		cheatWriteCount = 0;
		int bad = 0;
		for (unsigned i = 0; i < cheatCodeRoom; i++) {
			if (cheatCodes[i].on) {
				size_t const before = cheatWriteCount;
				if (!cheatParse(cheatCodes[i].text, &bad)) {
					// A code with a part that's wrong is left out whole
					cheatWriteCount = before;
				}
			}
		}
		if (bad) {
			struct retro_message message = { bad == 2 ? "arqCLSC: a cheat's address isn't RAM on this console" : machine == MACHINE_INTV
				? "arqCLSC: a cheat code wasn't understood (AAAA:VVVV writes VVVV to RAM at AAAA)"
				: "arqCLSC: a cheat code wasn't understood (AAAA:VV writes VV to RAM at AAAA)", 240 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
	}
	for (size_t i = 0; i < cheatWriteCount; i++) {
		struct CheatTarget t;
		if (cheatTarget(cheatWrites[i].address, &t)) {
			if (t.word) {
				*t.word = (uint16_t) (cheatWrites[i].value & t.mask);
			} else {
				*t.byte = (uint8_t) (cheatWrites[i].value & t.mask);
			}
		}
	}
}

static void cheatsForget(void) {
	for (unsigned i = 0; i < cheatCodeRoom; i++) {
		free(cheatCodes[i].text);
	}
	free(cheatCodes);
	free(cheatWrites);
	cheatCodes = NULL;
	cheatWrites = NULL;
	cheatCodeRoom = cheatsOnCount = 0;
	cheatWriteCount = cheatWriteRoom = 0;
	cheatsOn = cheatsChanged = false;
}

void retro_cheat_reset(void) {
	cheatsForget();
}

void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	if (index >= CHEATS_MOST) {
		return;
	}
	if (index >= cheatCodeRoom) {
		unsigned const room = index + index / 2 + 16;
		struct CheatCode* const grown = realloc(cheatCodes, room * sizeof *grown);
		if (!grown) {
			return;
		}
		memset(grown + cheatCodeRoom, 0, (room - cheatCodeRoom) * sizeof *grown);
		cheatCodes = grown;
		cheatCodeRoom = room;
	}
	struct CheatCode* const c = &cheatCodes[index];
	cheatsOnCount -= c->on;
	free(c->text);
	c->text = code ? strdup(code) : NULL;
	c->on = enabled && c->text;
	cheatsOnCount += c->on;
	cheatsOn = cheatsOnCount != 0;
	cheatsChanged = true;
}

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		readOptions();
	}
	oskInput();
	oskTell();
	if (cheatsOn) {
		cheatsApply();
	}
	if (machine == MACHINE_AV) {
		runAv();
		return;
	}
	if (machine == MACHINE_ARC) {
		runArc();
		return;
	}
	if (machine == MACHINE_VC) {
		runVc();
		return;
	}
	if (machine == MACHINE_PV) {
		runPv();
		return;
	}
	if (machine == MACHINE_CHF) {
		runChf();
		return;
	}
	if (machine == MACHINE_ASTRO) {
		runAstro();
		return;
	}
	if (machine == MACHINE_S2) {
		runS2();
		return;
	}
	if (machine == MACHINE_VX) {
		runVx();
		return;
	}
	if (machine == MACHINE_CV) {
		runCv();
		return;
	}
	if (machine == MACHINE_SCV) {
		runScv();
		return;
	}
	if (machine == MACHINE_O2) {
		runO2();
		return;
	}
	struct IntvPad const first = readPad(0), second = readPad(1);
	// Controller 1 is the left hand controller unless they're swapped
	intv.pad[0] = swapControllers ? second : first;
	intv.pad[1] = swapControllers ? first : second;
	if (intv.ecs) {
		intv.pad[2] = readPad(2);
		intv.pad[3] = readPad(3);
		intv.keyboard = readKeyboard();
	}
	if (intv.kc) {
		readKcKeyboard();
	}
	oskApply();
	if (intv.link) {
		readLinkPads();
	}
	intvRunFrame(&intv);
	if (intv.linkChanged) {
		linkKeep();
	}
	if (intv.kc) {
		// The cassette the Keyboard Component ejected is taken out (kept first if recorded on); a recording
		// is kept once the tape stops
		if (intvKcTapeEjected(&intv)) {
			tapeSetEject(true);
		} else if (*intvKcTapeChanged(&intv) && !intvKcTapeMoving(&intv)) {
			keepTape();
		}
	}
	keepPrintout();
	refreshAchievementMemory();
	if (intv.soundFrames) {
		audio_batch_cb(intv.sound, (size_t) intv.soundFrames);
	}
	unsigned const width = intv.kc ? INTV_KC_WIDTH : INTV_WIDTH;
	int av = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &av) && !(av & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, width, INTV_HEIGHT, width * sizeof(uint16_t));
		return;
	}
	lookUp(colors, 15, intv.kc ? intv.kcPicture : intv.picture, video, width * INTV_HEIGHT);
	oskDrawOn(width, INTV_HEIGHT);
	video_cb(video, width, INTV_HEIGHT, width * sizeof(uint16_t));
}

// --- Loading ---

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* f = path ? fopen(path, "rb") : NULL;
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long const length = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = length > 0 ? malloc((size_t) length) : NULL;
	if (data && fread(data, 1, (size_t) length, f) != (size_t) length) {
		free(data);
		data = NULL;
	}
	fclose(f);
	*size = data ? (size_t) length : 0;
	return data;
}

// A file in a .zip or .7z
static uint8_t* archiveRead(const char* archive, const char* name, size_t* size) {
	char inner[4096];
	int const written = snprintf(inner, sizeof(inner), "%s#%s", archive, name);
	if (written < 0 || (size_t) written >= sizeof(inner)) {
		return NULL;
	}
	void* data = NULL;
	int64_t length = 0;
	if (!file_archive_compressed_read(inner, &data, NULL, &length) || length <= 0) {
		free(data);
		return NULL;
	}
	*size = (size_t) length;
	return data;
}

// A raw dump's .cfg: the name with .cfg in place of its extension, in the archive named or loose
static char* cfgFor(const char* archive, const char* name, size_t* size) {
	char cfg[4096];
	const char* const dot = strrchr(name, '.');
	const char* const slash = strrchr(name, '/');
	if (!dot || (slash && dot < slash) || !strcasecmp(dot, ".rom") || (size_t) (dot - name) + 5 > sizeof(cfg)) {
		return NULL;
	}
	snprintf(cfg, sizeof(cfg), "%.*s.cfg", (int) (dot - name), name);
	if (archive) {
		return (char*) archiveRead(archive, cfg, size);
	}
	return path_is_valid(cfg) ? (char*) readFile(cfg, size) : NULL;
}

// The game's file, which a frontend may hand over as a whole .zip or .7z: then the first .rom in it,
// which says where its words go and what RAM its board has, or else the first file with a game's
// extension (No-Intro's zips of aftermarket games hold a .rom and a raw .bin of the same game). A raw
// dump's .cfg beside it, or in the archive with it, comes too (NULL without one).
static uint8_t* unpacked;
static char* unpackedCfg;
static size_t unpackedCfgSize;

// MAME's sets split some cartridges over their chips' dumps, named for the sockets (.u1, .u2) or numbered
// (.0, .1): a name ending in a dot, perhaps a u, and digits; or, for the Intellivision's, for the
// address each loads at (.50, .d0: two hex digits), which in their names' order are in its list's
static bool isPart(const char* name) {
	const char* const dot = strrchr(name, '.');
	if (dot && strlen(dot) == 3 && isxdigit((unsigned char) dot[1]) && isxdigit((unsigned char) dot[2])) {
		return true;
	}
	const char* p = dot ? dot + 1 : NULL;
	if (p && (*p == 'u' || *p == 'U')) {
		p++;
	}
	if (!p || !*p) {
		return false;
	}
	for (; *p; p++) {
		if (!isdigit((unsigned char) *p)) {
			return false;
		}
	}
	return true;
}

// A Cassette Vision set as MAME's list has it: an archive of just the program (3840 bytes) and the
// patterns (1232), joined in that order. NULL for any other archive.
static uint8_t* cvJoin(const char* archive, size_t* size) {
	struct string_list* const files = file_archive_get_file_list(archive, NULL);
	uint8_t* joined = NULL;
	if (files && files->size == 2) {
		size_t sizes[2] = { 0, 0 };
		uint8_t* parts[2];
		for (unsigned i = 0; i < 2; i++) {
			parts[i] = archiveRead(archive, files->elems[i].data, &sizes[i]);
		}
		int const program = sizes[0] == CV_PROGRAM_BYTES ? 0 : sizes[1] == CV_PROGRAM_BYTES ? 1 : -1;
		if (parts[0] && parts[1] && program >= 0 && sizes[!program] == CV_PATTERN_BYTES && (joined = malloc(CV_SET_BYTES))) {
			memcpy(joined, parts[program], CV_PROGRAM_BYTES);
			memcpy(joined + CV_PROGRAM_BYTES, parts[!program], CV_PATTERN_BYTES);
			*size = CV_SET_BYTES;
		}
		free(parts[0]);
		free(parts[1]);
	}
	string_list_free(files);
	return joined;
}

// Parts in their names' order, but those named for addresses by the address first (an Intellivision
// set's switched pages, "(page 0).f0", come after its ".d0", as its list has them)
static int byPart(const void* a, const void* b) {
	const char* const x = *(const char* const*) a;
	const char* const y = *(const char* const*) b;
	const char* const dx = strrchr(x, '.');
	const char* const dy = strrchr(y, '.');
	if (dx && dy && strlen(dx) == 3 && strlen(dy) == 3) {
		int const order = strcasecmp(dx, dy);
		if (order) {
			return order;
		}
	}
	return strcmp(x, y);
}

// An archive holding only such parts, as one image: the parts joined in their names' order, as the
// Studio II's and the Super Cassette Vision's machines take them. NULL for any other archive.
static uint8_t* joinParts(const char* archive, size_t* size) {
	struct string_list* const files = file_archive_get_file_list(archive, NULL);
	const char* names[16];
	size_t const count = files ? files->size : 0;
	bool ok = count && count <= sizeof(names) / sizeof(*names);
	for (size_t i = 0; ok && i < count; i++) {
		names[i] = files->elems[i].data;
		ok = isPart(names[i]);
	}
	uint8_t* joined = NULL;
	size_t total = 0;
	if (ok) {
		qsort(names, count, sizeof(*names), byPart);
	}
	for (size_t i = 0; ok && i < count; i++) {
		size_t partSize = 0;
		uint8_t* const part = archiveRead(archive, names[i], &partSize);
		uint8_t* const grown = part && total + partSize <= 0x100000 ? realloc(joined, total + partSize) : NULL;
		ok = grown != NULL;
		if (ok) {
			memcpy(grown + total, part, partSize);
			joined = grown;
			total += partSize;
		}
		free(part);
	}
	string_list_free(files);
	if (!ok) {
		free(joined);
		return NULL;
	}
	*size = total;
	return joined;
}

// The type of the file last unpacked from an archive, .tvc or .pgm, or nothing for any other
static char unpackedType[8];

static bool unpack(const struct retro_game_info* game, const uint8_t** data, size_t* size) {
	unpackedType[0] = 0;
	free(unpacked);
	unpacked = NULL;
	free(unpackedCfg);
	unpackedCfg = NULL;
	unpackedCfgSize = 0;
	if (game->path && path_is_compressed_file(game->path)) {
		struct string_list* games = file_archive_get_file_list(game->path, "int|bin|rom|luigi|chf|st2|vec|gam|tvc|pgm");
		if (!games || !games->size) {
			unpacked = cvJoin(game->path, size);
			if (!unpacked) {
				unpacked = joinParts(game->path, size);
			}
		} else {
			size_t pick = 0;
			for (size_t i = games->size; i-- > 0;) {
				const char* const dot = strrchr(games->elems[i].data, '.');
				if (dot && !strcasecmp(dot, ".rom")) {
					pick = i;
				}
			}
			unpacked = archiveRead(game->path, games->elems[pick].data, size);
			const char* const type = strrchr(games->elems[pick].data, '.');
			if (type && (!strcasecmp(type, ".tvc") || !strcasecmp(type, ".pgm"))) {
				snprintf(unpackedType, sizeof(unpackedType), "%s", strcasecmp(type, ".tvc") ? ".pgm" : ".tvc");
			}
			unpackedCfg = unpacked ? cfgFor(game->path, games->elems[pick].data, &unpackedCfgSize) : NULL;
		}
		string_list_free(games);
		*data = unpacked;
		return *data != NULL;
	}
	if (game->path) {
		// A file a frontend took from an archive is named archive#file
		const char* const hash = strrchr(game->path, '#');
		char archive[4096];
		if (hash && (size_t) (hash - game->path) < sizeof(archive)) {
			snprintf(archive, sizeof(archive), "%.*s", (int) (hash - game->path), game->path);
		}
		// One of a Cassette Vision set's two files: both, joined
		uint8_t* const pair = hash && (size_t) (hash - game->path) < sizeof(archive) && path_is_compressed_file(archive)
			? cvJoin(archive, size) : NULL;
		if (pair) {
			unpacked = pair;
			*data = unpacked;
			return true;
		}
		if (hash && (size_t) (hash - game->path) < sizeof(archive) && path_is_compressed_file(archive) && isPart(hash + 1)) {
			// A chip's dump of a cartridge split over several: all of them, joined
			unpacked = joinParts(archive, size);
			if (unpacked) {
				*data = unpacked;
				return true;
			}
		} else if (hash && (size_t) (hash - game->path) < sizeof(archive) && path_is_compressed_file(archive)) {
			unpackedCfg = cfgFor(archive, hash + 1, &unpackedCfgSize);
		} else {
			unpackedCfg = cfgFor(NULL, game->path, &unpackedCfgSize);
		}
	}
	if (game->data) {
		*data = game->data;
		*size = game->size;
	} else {
		unpacked = readFile(game->path, size);
		*data = unpacked;
	}
	return *data != NULL;
}

// A BIOS from the system folder, wanted bytes long: by the usual loose name, or in MAME's zip (mameZip)
// under the name it has there; or by No-Intro's, loose or in its own .zip. NULL without it.
static uint8_t* biosIn(const char* mameZip, const char* loose, const char* inZip, const char* noIntro, size_t wanted) {
	const char* system = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) || !system) {
		return NULL;
	}
	char path[4096];
	for (int i = 0; i < 4; i++) {
		size_t size = 0;
		uint8_t* data = NULL;
		if (i == 0 || i == 2) {
			snprintf(path, sizeof(path), "%s/%s", system, i == 0 ? loose : noIntro);
			data = path_is_valid(path) ? readFile(path, &size) : NULL;
		} else if (i == 1 && !inZip) {
			continue;
		} else {
			if (i == 1) {
				snprintf(path, sizeof(path), "%s/%s", system, mameZip);
			} else {
				// The name without its extension, whatever its length
				const char* const dot = strrchr(noIntro, '.');
				snprintf(path, sizeof(path), "%s/%.*s.zip", system, (int) (dot ? (size_t) (dot - noIntro) : strlen(noIntro)), noIntro);
			}
			data = path_is_valid(path) ? archiveRead(path, i == 1 ? inZip : noIntro, &size) : NULL;
		}
		if (data && size == wanted) {
			return data;
		}
		free(data);
	}
	return NULL;
}

static uint8_t* bios(const char* loose, const char* inZip, const char* noIntro, size_t wanted) {
	return biosIn("intv.zip", loose, inZip, noIntro, wanted);
}

// The Intellivision II's EXEC (its words for $0400, then its 4K) as intvLoad takes it, big-endian: a
// dump in either byte order (MAME's is little-endian), told by the words' top 6 bits, all 0
static void swapExec2(uint8_t* exec) {
	unsigned high = 0;
	for (size_t i = 0; i < INTV_EXEC2_SIZE; i += 2) {
		high |= exec[i + 1] & 0xFCu;
	}
	for (size_t i = 0; high == 0 && i < INTV_EXEC2_SIZE; i += 2) {
		uint8_t const b = exec[i];
		exec[i] = exec[i + 1];
		exec[i + 1] = b;
	}
}

static uint8_t* intv2Exec(void) {
	uint8_t* const exec = biosIn("intv2.zip", "ro-3-9506-010.ic6", "ro-3-9506-010.ic6", "exec2.bin", INTV_EXEC2_SIZE);
	if (exec) {
		swapExec2(exec);
	}
	return exec;
}

// exec.bin when it's wanted bytes long (the Intellivision II's or the TutorVision's, as jzIntv takes it)
static uint8_t* execOfSize(size_t wanted) {
	return biosIn("intv.zip", "exec.bin", NULL, "exec.bin", wanted);
}

// The TutorVision's EXEC with its WBEXEC after it, as jzIntv takes it
static uint8_t* tutorExec(void) {
	uint8_t* const exec = biosIn("tutorvision.zip", "wbexec.bin", "wbexec.bin", "wbexec.bin", INTV_TUTOR_EXEC_SIZE);
	return exec ? exec : execOfSize(INTV_TUTOR_EXEC_SIZE);
}

// The Keyboard Component's ROMs from MAME's intvkbd.zip, in one block as intvLoadKc takes them (the
// CP1610's 4K words, its high bytes and low ones in two pieces at $7800; the 6502's; the characters)
static uint8_t* kcRoms(void) {
	const char* system = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) || !system) {
		return NULL;
	}
	char path[4096];
	snprintf(path, sizeof(path), "%s/intvkbd.zip", system);
	if (!path_is_valid(path)) {
		return NULL;
	}
	static const struct {
		const char* name;
		size_t at, size, step;
	} pieces[] = {
		{ "024.u60", 0, 0x1000, 1 }, { "4d72.u62", 0x1000, 0x800, 2 }, { "4d71.u63", 0x1001, 0x800, 2 },
		{ "0104.u20", 0x2000, 0x1000, 1 }, { "cpu2d.u21", 0x3000, 0x1000, 1 }, { "4c52.u34", 0x4000, 0x800, 1 },
	};
	uint8_t* roms = malloc(INTV_KC_ROM_SIZE);
	for (size_t k = 0; roms && k < sizeof(pieces) / sizeof(*pieces); k++) {
		size_t size = 0;
		uint8_t* const piece = archiveRead(path, pieces[k].name, &size);
		if (piece && size == pieces[k].size) {
			for (size_t i = 0; i < size; i++) {
				roms[pieces[k].at + i * pieces[k].step] = piece[i];
			}
		} else {
			free(roms);
			roms = NULL;
		}
		free(piece);
	}
	return roms;
}

// The ECS's ROM: as jzIntv names it, or No-Intro, or the three pieces of MAME's intv.zip
static uint8_t* ecsRom(void) {
	uint8_t* ecs = bios("ecs.bin", NULL, "[BIOS] Entertainment Computer System EXEC-BASIC (USA, Europe).bin", INTV_ECS_SIZE);
	const char* system = NULL;
	if (ecs || !environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) || !system) {
		return ecs;
	}
	// MAME's three pieces: in its split set the ECS device's own zip has them, in a non-merged one the
	// ECS console's, and in a merged one the Intellivision's
	static const char* const zips[] = { "intv_ecs.zip", "intvecs.zip", "intv.zip" };
	static const char* const pieces[] = { "ecs_rom.20", "ecs_rom.70", "ecs_rom.e0" };
	for (size_t z = 0; z < sizeof(zips) / sizeof(*zips) && !ecs; z++) {
		char path[4096];
		snprintf(path, sizeof(path), "%s/%s", system, zips[z]);
		ecs = path_is_valid(path) ? malloc(INTV_ECS_SIZE) : NULL;
		for (int k = 0; k < 3 && ecs; k++) {
			size_t size = 0;
			uint8_t* const piece = archiveRead(path, pieces[k], &size);
			if (piece && size == INTV_ECS_SIZE / 3) {
				memcpy(ecs + k * (INTV_ECS_SIZE / 3), piece, size);
			} else {
				free(ecs);
				ecs = NULL;
			}
			free(piece);
		}
	}
	return ecs;
}

// A file beside the game: in the archive it's in (one a frontend handed over whole, or took it from), or
// in its folder; NULL without one wanted bytes long
static uint8_t* besideGame(const char* path, const char* name, size_t wanted) {
	if (!path) {
		return NULL;
	}
	char where[4096];
	const char* const hash = strrchr(path, '#');
	size_t size = 0;
	uint8_t* data = NULL;
	if (path_is_compressed_file(path)) {
		data = archiveRead(path, name, &size);
	} else if (hash && (size_t) (hash - path) < sizeof(where)) {
		snprintf(where, sizeof(where), "%.*s", (int) (hash - path), path);
		data = path_is_compressed_file(where) ? archiveRead(where, name, &size) : NULL;
	} else {
		const char* const slash = strrchr(path, '/');
		snprintf(where, sizeof(where), "%.*s%s", slash ? (int) (slash - path + 1) : 0, path, name);
		data = path_is_valid(where) ? readFile(where, &size) : NULL;
	}
	if (data && size == wanted) {
		return data;
	}
	free(data);
	return NULL;
}

// The recorder of the Home Computer Module, of the Astrocade or of the Elektor TV Games Computer, or the Keyboard Component's tape drive,
// through the frontend's disk control: the recorders' tapes are WAV files, the drive's its own (.kct, as
// kc.c's notes have it, or a WAV file for its audio tracks alone, kept as a .kct beside it). The first
// is the game's own in the save folder (a blank one until it's recorded on); the others are files added.
// A recording is written back into the tape's file (in its own format) when the motor stops (on the
// Astrocade, whose interfaces have no motor line, when the recorder stops after the save), the tape's
// taken out or the game's closed, or if the file can't take it, beside it as "<tape> (recorded).wav"
// (or .kct).
enum { TAPES_MOST = 16 };
static char tapePaths[TAPES_MOST][4096];
static unsigned tapeCount, tapeIndex;
static bool tapeOut;
// The module's tape in the recorder: its file's length and CRC when it went in or was last written (to
// know it's still the file the tape was read from), whether it came from a file, and where its
// recordings go instead when they can't go into it (empty while they can)
static size_t tapeFileSize;
static uint32_t tapeFileCrc;
static bool tapeFromFile;
static char tapeBeside[4096];
// The save folder as the game started. Once it's another, a recording goes there under the tape's name,
// and the tape's own file, wherever it is, stays as it was.
static char tapeSaveFolder[4096];

// The machine's recorder: whether it has one, its tape changed, put in and taken out
static bool hasRecorder(void) {
	return (machine == MACHINE_O2 && o2.computerRom) || (machine == MACHINE_ASTRO && astro.jack != ASTRO_JACK_NONE) ||
		(machine == MACHINE_INTV && intv.kc) || (machine == MACHINE_VC && vc.elektor);
}

static bool* tapeChanged(void) {
	return machine == MACHINE_INTV ? intvKcTapeChanged(&intv) : machine == MACHINE_ASTRO ? &astro.tape.changed
		: machine == MACHINE_VC ? &vc.tape.changed : &o2.tape.changed;
}

static bool recorderInsert(const uint8_t* wav, size_t size) {
	return machine == MACHINE_INTV ? intvKcTapeInsert(&intv, wav, size)
		: machine == MACHINE_ASTRO ? astroTapeInsert(&astro, wav, size)
		: machine == MACHINE_VC ? vcTapeInsert(&vc, wav, size) : o2TapeInsert(&o2, wav, size);
}

static void recorderEject(void) {
	if (machine == MACHINE_INTV) {
		intvKcTapeEject(&intv);
	} else if (machine == MACHINE_ASTRO) {
		astroTapeEject(&astro);
	} else if (machine == MACHINE_VC) {
		vcTapeEject(&vc);
	} else {
		o2TapeEject(&o2);
	}
}

// A file written whole, through another beside it so that a failed write leaves the old one as it was
static bool writeWhole(const char* path, const uint8_t* data, size_t size) {
	char temporary[4096 + 8];
	snprintf(temporary, sizeof(temporary), "%s.part", path);
	FILE* const f = fopen(temporary, "wb");
	if (!f) {
		return false;
	}
	bool const written = fwrite(data, 1, size, f) == size;
	if (fclose(f) || !written) {
		remove(temporary);
		return false;
	}
	// Windows renames onto no file that's there
	if (rename(temporary, path) && (remove(path) || rename(temporary, path))) {
		remove(temporary);
		return false;
	}
	return true;
}

// The recorder's tape as a WAV file of the core's own; the file it went in from with what's been recorded
// since, in its format; the tape kept
static uint8_t* recorderWav(size_t* size) {
	return machine == MACHINE_ASTRO ? astroTapeWav(&astro, size)
		: machine == MACHINE_VC ? wavTapeWav(&vc.tape, size) : o2TapeWav(&o2, size);
}

static uint8_t* recorderRecorded(const uint8_t* old, size_t size, size_t* recordedSize) {
	return machine == MACHINE_ASTRO ? astroTapeRecorded(&astro, old, size, recordedSize)
		: machine == MACHINE_VC ? wavTapeRecorded(&vc.tape, old, size, recordedSize) : o2TapeRecorded(&o2, old, size, recordedSize);
}

static void recorderKept(void) {
	if (machine == MACHINE_ASTRO) {
		astroTapeKept(&astro);
	} else if (machine == MACHINE_VC) {
		wavTapeKept(&vc.tape);
	} else {
		o2TapeKept(&o2);
	}
}

// The module's or the Astrocade's tape, with a recording on it, written back into its file in its
// format, or (the reason told once) beside it as a WAV file of the core's own
static void keepWavTape(void) {
	const char* const path = tapePaths[tapeIndex];
	const char* reason = NULL;
	if (!tapeBeside[0]) {
		size_t size = 0, recordedSize = 0;
		uint8_t* const old = tapeFromFile ? readFile(path, &size) : NULL;
		uint8_t* wav = NULL;
		if (!tapeFromFile) {
			wav = recorderWav(&recordedSize);
		} else if (!old || size != tapeFileSize || crc32(0, old, (uInt) size) != tapeFileCrc) {
			reason = "its file has changed since the tape went in";
		} else if (!(wav = recorderRecorded(old, size, &recordedSize))) {
			reason = "its WAV file's data can't be extended";
		}
		free(old);
		if (wav && writeWhole(path, wav, recordedSize)) {
			tapeFileSize = recordedSize;
			tapeFileCrc = crc32(0, wav, (uInt) recordedSize);
			tapeFromFile = true;
			recorderKept();
		} else if (!reason) {
			reason = "its file can't be written";
		}
		free(wav);
		if (!reason) {
			return;
		}
		// Beside it: the tape's name and " (recorded).wav", in its folder or else the save folder
		const char* const name = path_basename(path);
		const char* const dot = strrchr(name, '.');
		int const length = dot ? (int) (dot - name) : (int) strlen(name);
		snprintf(tapeBeside, sizeof(tapeBeside), "%.*s%.*s (recorded).wav", (int) (name - path), path, length, name);
	}
	size_t size = 0;
	uint8_t* const wav = recorderWav(&size);
	bool written = wav && writeWhole(tapeBeside, wav, size);
	const char* folder = NULL;
	if (wav && !written && environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder && folder[0]) {
		const char* const name = path_basename(tapeBeside);
		char saved[4096];
		snprintf(saved, sizeof(saved), "%s/%s", folder, name);
		snprintf(tapeBeside, sizeof(tapeBeside), "%s", saved);
		written = writeWhole(tapeBeside, wav, size);
	}
	free(wav);
	// Kept or not, it's not tried again until there's more on it: the file beside has the whole tape
	recorderKept();
	if (!written) {
		reason = reason ? reason : "no file beside it can be written";
	}
	if (reason) {
		char text[4400];
		snprintf(text, sizeof(text), "arqCLSC: the tape's recording is kept in %s, as %s", written ? tapeBeside : "no file", reason);
		struct retro_log_callback log;
		if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) && log.log) {
			log.log(RETRO_LOG_WARN, "%s\n", text);
		}
		struct retro_message message = { text, 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
}

// The Keyboard Component's cassette, recorded on, written back whole into its file, or (the reason told
// once) beside it
static void keepKcTape(void) {
	const char* const path = tapePaths[tapeIndex];
	size_t size = 0;
	uint8_t* const tape = intvKcTapeFile(&intv, &size);
	const char* reason = NULL;
	if (!tapeBeside[0]) {
		size_t oldSize = 0;
		uint8_t* const old = tapeFromFile ? readFile(path, &oldSize) : NULL;
		if (tapeFromFile && (!old || oldSize != tapeFileSize || crc32(0, old, (uInt) oldSize) != tapeFileCrc)) {
			reason = "its file has changed since the tape went in";
		} else if (tapeFromFile && (oldSize < 8 || memcmp(old, "ARQKCTAP", 8))) {
			// A WAV file holds the audio tracks alone: the tape goes beside it as a .kct
			reason = "its WAV file holds only the audio tracks";
		} else if (tape && writeWhole(path, tape, size)) {
			tapeFileSize = size;
			tapeFileCrc = crc32(0, tape, (uInt) size);
			tapeFromFile = true;
			*tapeChanged() = false;
		} else {
			reason = "its file can't be written";
		}
		free(old);
		if (!reason) {
			free(tape);
			return;
		}
		const char* const name = path_basename(path);
		const char* const dot = strrchr(name, '.');
		int const length = dot ? (int) (dot - name) : (int) strlen(name);
		snprintf(tapeBeside, sizeof(tapeBeside), "%.*s%.*s (recorded).kct", (int) (name - path), path, length, name);
	}
	bool written = tape && writeWhole(tapeBeside, tape, size);
	const char* folder = NULL;
	if (tape && !written && environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder && folder[0]) {
		char saved[4096];
		snprintf(saved, sizeof(saved), "%s/%s", folder, path_basename(tapeBeside));
		snprintf(tapeBeside, sizeof(tapeBeside), "%s", saved);
		written = writeWhole(tapeBeside, tape, size);
	}
	free(tape);
	*tapeChanged() = false;
	if (!written) {
		reason = reason ? reason : "no file beside it can be written";
	}
	if (reason) {
		char text[4400];
		snprintf(text, sizeof(text), "arqCLSC: the tape's recording is kept in %s, as %s", written ? tapeBeside : "no file", reason);
		struct retro_log_callback log;
		if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) && log.log) {
			log.log(RETRO_LOG_WARN, "%s\n", text);
		}
		struct retro_message message = { text, 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
}

static void keepTape(void) {
	if (!loaded || !hasRecorder() || !*tapeChanged() || tapeOut || tapeIndex >= tapeCount || !tapePaths[tapeIndex][0]) {
		return;
	}
	const char* folder = NULL;
	if (tapeSaveFolder[0] && environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder && folder[0] &&
			strcmp(folder, tapeSaveFolder) && followSaveFolder(tapePaths[tapeIndex])) {
		tapeFromFile = false;
		tapeBeside[0] = 0;
		// The Keyboard Component's recordings are .kct files, whatever its tape came from
		char* const dot = strrchr(tapePaths[tapeIndex], '.');
		if (machine == MACHINE_INTV && dot && strlen(dot) == 4) {
			memcpy(dot, ".kct", 4);
		}
	}
	if (machine == MACHINE_INTV) {
		keepKcTape();
	} else {
		keepWavTape();
	}
}

// The tape at tapeIndex into the recorder (none past the last), rewound
static void insertTape(void) {
	size_t size = 0;
	const char* const path = tapeIndex < tapeCount ? tapePaths[tapeIndex] : "";
	uint8_t* const wav = path[0] && path_is_valid(path) ? readFile(path, &size) : NULL;
	bool const blank = tapeIndex == 0 && !wav;
	if (tapeIndex < tapeCount && (wav || blank) && recorderInsert(wav, size)) {
		tapeOut = false;
		tapeFromFile = wav != NULL;
		tapeFileSize = size;
		tapeFileCrc = wav ? (uint32_t) crc32(0, wav, (uInt) size) : 0;
		tapeBeside[0] = 0;
	} else {
		recorderEject();
		tapeOut = true;
		if (tapeIndex < tapeCount) {
			struct retro_message message = { machine == MACHINE_INTV ? "arqCLSC: the Keyboard Component's drive takes arqCLSC's own "
				"tapes (.kct), or WAV files of 8-bit or 16-bit PCM for the audio tracks; that file isn't one"
				: "arqCLSC: the recorder plays WAV files of 8-bit or 16-bit PCM; that tape isn't one", 300 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
	}
	free(wav);
}

static bool tapeSetEject(bool ejected) {
	// Nothing to do with a tape once its game is gone (a frontend may keep the callbacks)
	if (!loaded || !hasRecorder()) {
		return false;
	}
	if (ejected && !tapeOut) {
		keepTape();
		recorderEject();
		tapeOut = true;
	} else if (!ejected && tapeOut) {
		insertTape();
	}
	return true;
}

static bool tapeGetEject(void) {
	return tapeOut;
}

static unsigned tapeGetIndex(void) {
	return tapeIndex;
}

static bool tapeSetIndex(unsigned index) {
	if (!tapeOut || index > tapeCount) {
		return false;
	}
	tapeIndex = index;
	return true;
}

static unsigned tapeGetCount(void) {
	return tapeCount;
}

// The game's own tape stays; another's path is set, or it's taken from the list
static bool tapeReplace(unsigned index, const struct retro_game_info* info) {
	if (!index || index >= tapeCount) {
		return false;
	}
	// The tape in the recorder goes from the list only once it's out, so its recording is kept first
	if (!info && index == tapeIndex && !tapeOut) {
		return false;
	}
	if (info) {
		if (!info->path || strlen(info->path) >= sizeof(tapePaths[index])) {
			return false;
		}
		snprintf(tapePaths[index], sizeof(tapePaths[index]), "%s", info->path);
		return true;
	}
	memmove(tapePaths[index], tapePaths[index + 1], (tapeCount - index - 1) * sizeof(tapePaths[index]));
	tapeCount--;
	if (tapeIndex == index) {
		tapeIndex = tapeCount;
	} else if (tapeIndex > index) {
		tapeIndex--;
	}
	return true;
}

static bool tapeAdd(void) {
	if (tapeCount >= TAPES_MOST) {
		return false;
	}
	tapePaths[tapeCount++][0] = 0;
	return true;
}

static bool tapeGetPath(unsigned index, char* path, size_t length) {
	if (index >= tapeCount || !tapePaths[index][0] || !length) {
		return false;
	}
	snprintf(path, length, "%s", tapePaths[index]);
	return true;
}

// A tape's name: its file's, without the extension
static bool tapeGetLabel(unsigned index, char* label, size_t length) {
	if (index >= tapeCount || !tapePaths[index][0] || !length) {
		return false;
	}
	const char* const name = path_basename(tapePaths[index]);
	const char* const dot = strrchr(name, '.');
	snprintf(label, length, "%.*s", dot ? (int) (dot - name) : (int) strlen(name), name);
	return true;
}

// The game's tape (its name in the save folder, without its extension, then " (tape).wav", or .kct for
// the Keyboard Component) in the recorder, and the frontend told of the recorder
static void setUpTapes(const char* game) {
	static struct retro_disk_control_ext_callback control = {
		tapeSetEject, tapeGetEject, tapeGetIndex, tapeSetIndex, tapeGetCount, tapeReplace, tapeAdd, NULL, tapeGetPath,
		tapeGetLabel,
	};
	tapeCount = 1;
	tapeIndex = 0;
	tapeOut = true;
	tapePaths[0][0] = 0;
	tapeSaveFolder[0] = 0;
	const char* folder = NULL;
	if (game && environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder && folder[0]) {
		snprintf(tapeSaveFolder, sizeof(tapeSaveFolder), "%s", folder);
		const char* name = game;
		for (const char* p = game; *p; p++) {
			if (*p == '/' || *p == '\\' || *p == '#') {
				name = p + 1;
			}
		}
		const char* const dot = strrchr(name, '.');
		int const length = dot ? (int) (dot - name) : (int) strlen(name);
		snprintf(tapePaths[0], sizeof(tapePaths[0]), "%s/%.*s (tape).%s", folder, length, name, machine == MACHINE_INTV ? "kct" : "wav");
	}
	insertTape();
	if (!environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &control)) {
		static struct retro_disk_control_callback plain = {
			tapeSetEject, tapeGetEject, tapeGetIndex, tapeSetIndex, tapeGetCount, tapeReplace, tapeAdd,
		};
		environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &plain);
	}
}

// Whether a game is the Odyssey²'s: whole kilobytes, 16K at most, without a .cfg, and not made of an
// Intellivision's 10-bit words, whose high bytes (0 to 3) are most of an Intellivision dump's even bytes
// (over half in every one there is) but a third at most of an Odyssey² game's
static bool looksLikeO2(const uint8_t* data, size_t size) {
	if (!size || size % 0x400 || size > 0x4000 || unpackedCfg || data[0] == 0xA8 || !memcmp(data, "LTO", 3)) {
		return false;
	}
	size_t low = 0;
	for (size_t i = 0; i < size; i += 2) {
		low += data[i] <= 3;
	}
	return low * 2 * 100 < size * 42;
}

// The Videopac for a game released only in Europe: its name's first region in brackets names a European
// country (or Europe) and no country with an NTSC console
static bool europeanName(const char* path) {
	const char* const name = path ? path_basename(path) : NULL;
	const char* const open = name ? strchr(name, '(') : NULL;
	const char* const close = open ? strchr(open, ')') : NULL;
	if (!close) {
		return false;
	}
	char regions[256];
	snprintf(regions, sizeof(regions), "%.*s", (int) (close - open), open);
	static const char* const ntsc[] = { "USA", "Brazil", "Canada", "Japan" };
	static const char* const pal[] = { "Europe", "France", "Germany", "Netherlands", "Sweden", "Italy", "Spain", "United Kingdom" };
	for (size_t i = 0; i < sizeof(ntsc) / sizeof(*ntsc); i++) {
		if (strstr(regions, ntsc[i])) {
			return false;
		}
	}
	for (size_t i = 0; i < sizeof(pal) / sizeof(*pal); i++) {
		if (strstr(regions, pal[i])) {
			return true;
		}
	}
	return false;
}

// --- Palette files ---
//
// With the Palette option on File, a console's colours come from arq_clsc_<console>.pal in the system
// folder: a colour a line, as RRGGBB or #RRGGBB (hex) or R G B (0 to 255, spaces or commas between),
// as many as the console has; blank lines, anything after a ;, and lines starting with a # that a hex
// digit doesn't follow are left out. jzIntv's palette files (#rrggbb or three numbers, ; comments)
// read the same. A file that's missing or wrong leaves the built-in colours, with a message saying why.
static int hexDigit(char c) {
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// A line's colour as 0xRRGGBB: 1 if it is one, 0 if there's nothing on it, -1 if it's something else
static int paletteLine(const char* line, const char* end, uint32_t* rgb) {
	while (line < end && isspace((unsigned char) *line)) {
		line++;
	}
	const char* stop = line < end ? memchr(line, ';', (size_t) (end - line)) : NULL;
	end = stop ? stop : end;
	while (end > line && isspace((unsigned char) end[-1])) {
		end--;
	}
	if (line == end || (line[0] == '#' && (end - line < 2 || hexDigit(line[1]) < 0))) {
		return 0;
	}
	const char* const hex = line[0] == '#' ? line + 1 : line;
	if (end - hex == 6) {
		uint32_t v = 0;
		int i = 0;
		while (i < 6 && hexDigit(hex[i]) >= 0) {
			v = v << 4 | (uint32_t) hexDigit(hex[i++]);
		}
		if (i == 6) {
			*rgb = v;
			return 1;
		}
	}
	if (hex != line) {
		return -1;
	}
	uint32_t v = 0;
	const char* p = line;
	for (int n = 0; n < 3; n++) {
		while (n && p < end && (isspace((unsigned char) *p) || *p == ',')) {
			p++;
		}
		unsigned c = 0;
		const char* const first = p;
		while (p < end && *p >= '0' && *p <= '9' && p - first < 3) {
			c = c * 10 + (unsigned) (*p++ - '0');
		}
		if (p == first || c > 255 || (p < end && !isspace((unsigned char) *p) && *p != ',')) {
			return -1;
		}
		v = v << 8 | c;
	}
	if (p != end) {
		return -1;
	}
	*rgb = v;
	return 1;
}

static uint16_t rgb565(uint32_t c) {
	return (uint16_t) ((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F));
}

// The console's n colours from its file, as RGB565 in out, if the option asks for it and the file is
// right: true if they were replaced
static bool userPalette(const char* console, uint16_t* out, unsigned n) {
	if (!paletteFromFile) {
		return false;
	}
	char name[64], why[200] = "";
	snprintf(name, sizeof(name), "arq_clsc_%s.pal", console);
	size_t size = 0;
	char* const text = (char*) arqSystemFile(environ_cb, name, &size);
	uint32_t rgb[256];
	unsigned count = 0, line = 0;
	for (const char* p = text; text && p < text + size && !why[0];) {
		const char* end = memchr(p, '\n', (size_t) (text + size - p));
		end = end ? end : text + size;
		line++;
		uint32_t c = 0;
		int const got = paletteLine(p, end, &c);
		if (got < 0) {
			snprintf(why, sizeof(why), "line %u isn't a colour", line);
		} else if (got && count < n) {
			rgb[count] = c;
		}
		count += (unsigned) got;
		p = end + 1;
	}
	free(text);
	if (!text) {
		snprintf(why, sizeof(why), "it isn't in the system folder");
	} else if (!why[0] && count != n) {
		snprintf(why, sizeof(why), "it has %u colours, not %u", count, n);
	}
	if (why[0]) {
		char text2[sizeof(name) + sizeof(why) + 64];
		snprintf(text2, sizeof(text2), "arqCLSC: %s: %s, so the built-in colours are used", name, why);
		struct retro_message message = { text2, 360 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	for (unsigned i = 0; i < n; i++) {
		out[i] = rgb565(rgb[i]);
	}
	return true;
}

// The 16 colours, the console's own or its palette file's (console names the file)
static void giveColors(uint32_t (*color)(int), const char* console) {
	for (int i = 0; i < 16; i++) {
		colors[i] = rgb565(color(i));
	}
	userPalette(console, colors, 16);
}

static uint16_t to565(uint32_t c) {
	return (uint16_t) ((c >> 19 & 0x1F) << 11 | (c >> 10 & 0x3F) << 5 | (c >> 3 & 0x1F));
}

// The machine's colours, its own or its palette file's, as the Palette option says (at load, and again
// when the option changes)
static void setColors(void) {
	switch (machine) {
	case MACHINE_INTV: giveColors(intv.pal ? intvPalColor : intvColor, "intv"); break;
	// The Jopac's picture goes out through its RGB socket; the others' through their TV encoders
	case MACHINE_O2: giveColors(o2.console == O2_CONSOLE_JOPAC ? o2RgbColor : o2Color, "o2"); break;
	case MACHINE_ARC:
		memcpy(arcColors, arcBuiltIn, sizeof(arcColors));
		userPalette("arc", arcColors, ARC_COLORS);
		break;
	case MACHINE_VC:
		memcpy(vcColors, vcBuiltIn, sizeof(vcColors));
		userPalette("vc", vcColors, VC_COLORS);
		break;
	case MACHINE_PV:
		memcpy(pvColors, pvBuiltIn, sizeof(pvColors));
		userPalette("pv", pvColors, PV_COLORS);
		break;
	case MACHINE_CHF:
		memcpy(chfColors, chfBuiltIn, sizeof(chfColors));
		userPalette("chf", chfColors, CHF_COLORS);
		break;
	case MACHINE_ASTRO:
		for (unsigned i = 0; i < ASTRO_COLORS; i++) {
			astroColors[i] = to565(astroPalette[i]);
		}
		userPalette("astro", astroColors, ASTRO_COLORS);
		break;
	case MACHINE_S2:
		for (unsigned i = 0; i < S2_COLORS; i++) {
			s2Colors565[i] = to565(s2Colors(&s2)[i]);
		}
		userPalette("s2", s2Colors565, S2_COLORS);
		break;
	case MACHINE_SCV:
		for (unsigned i = 0; i < SCV_COLORS; i++) {
			scvColors[i] = to565(scvPalette[i]);
		}
		userPalette("scv", scvColors, SCV_COLORS);
		break;
	case MACHINE_CV:
		for (unsigned i = 0; i < CV_COLORS; i++) {
			cvColors[i] = to565(cvPalette[i]);
		}
		userPalette("cv", cvColors, CV_COLORS);
		break;
	default:
		break;
	}
}

// The Odyssey²: its BIOS (O2EM's name, MAME's, or No-Intro's) and the 8244's character set (MAME's
// i8244.zip, or loose) from the system folder
static bool loadO2(const struct retro_game_info* game, const uint8_t* data, size_t size) {
	static const char* const noIntro = "[BIOS] Magnavox Odyssey2 (USA, Europe).bin";
	uint8_t* rom = biosIn("odyssey2.zip", "o2rom.bin", "o2bios.rom", noIntro, 0x400);
	if (!rom) {
		rom = biosIn("videopac.zip", "o2rom.bin", "o2bios.rom", noIntro, 0x400);
	}
	uint8_t* charset = biosIn("i8244.zip", "charset_i8244.bin", "charset_i8244.bin", "charset_i8244.bin", 0x200);
	if (!charset) {
		charset = biosIn("i8245.zip", "charset_i8244.bin", "charset_i8244.bin", "charset_i8244.bin", 0x200);
	}
	if (!rom || !charset) {
		free(rom);
		free(charset);
		struct retro_message message = { "arqCLSC: the Odyssey² needs its BIOS and the 8244's characters in the system "
			"folder: o2rom.bin (or No-Intro's [BIOS] Magnavox Odyssey2) and MAME's i8244.zip", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	memcpy(o2.bios, rom, sizeof(o2.bios));
	memcpy(o2.charset, charset, sizeof(o2.charset));
	free(rom);
	free(charset);
	// The region's read here, as the console's timing can't change while it runs
	o2.pal = optionIs(environ_cb, "arq_clsc_o2_region", "PAL") ||
		(!optionIs(environ_cb, "arq_clsc_o2_region", "NTSC") && (europeanName(game->path) || o2ForPal(data, size)));
	if (!o2Load(&o2, data, size)) {
		return false;
	}
	// The console the option names, or for Auto the one the game was made for: the Videopac+ for its
	// games (Brandt's Jopac for Brandt's, the Odyssey³ for its prototypes), else the Odyssey² or Videopac
	static const struct {
		const char* value;
		int console;
	} consoles[] = {
		{ "Odyssey2", O2_CONSOLE_ODYSSEY2 }, { "C52", O2_CONSOLE_C52 }, { "Videopac+", O2_CONSOLE_G7400 },
		{ "Jopac", O2_CONSOLE_JOPAC }, { "Odyssey3", O2_CONSOLE_ODYSSEY3 },
	};
	bool const forPlus = o2ForPlus(data, size);
	int console = forPlus ? o2PlusConsole(data, size) : O2_CONSOLE_ODYSSEY2;
	bool chosen = false;
	for (size_t i = 0; i < sizeof(consoles) / sizeof(*consoles); i++) {
		if (optionIs(environ_cb, "arq_clsc_o2_console", consoles[i].value)) {
			console = consoles[i].console;
			chosen = true;
		}
	}
	if (console == O2_CONSOLE_C52) {
		// The French Videopac: its BIOS (loose, MAME's, or No-Intro's)
		uint8_t* const c52 = biosIn("videopacf.zip", "c52.rom", "c52.rom", "[BIOS] Philips C52 (France).bin", 0x400);
		if (c52) {
			memcpy(o2.bios, c52, sizeof(o2.bios));
			o2.console = O2_CONSOLE_C52;
		} else {
			struct retro_message message = { "arqCLSC: the C52 needs its BIOS in the system folder: c52.rom (or No-Intro's "
				"[BIOS] Philips C52 (France)) or MAME's videopacf.zip; playing on the Videopac", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
		o2.pal = true;
		free(c52);
	} else if (console != O2_CONSOLE_ODYSSEY2) {
		// The Videopac+: its BIOS (loose, MAME's, or No-Intro's) in place of the Odyssey²'s, or the
		// Jopac's or the Odyssey³'s; and the EF9340/41's characters. Without the Jopac's or the
		// Odyssey³'s BIOS, the Videopac+'s.
		uint8_t* const plusRom = biosIn("videopacp.zip", "g7400.bin", "g7400.bin", "[BIOS] Philips Videopac+ (Europe).bin", 0x400);
		uint8_t* const plusCharset = biosIn("ef9340_1.zip", "charset_ef9340_1.rom", "charset_ef9340_1.rom", "charset_ef9340_1.rom",
			0xA00);
		uint8_t* const own = console == O2_CONSOLE_JOPAC ?
			biosIn("jopac.zip", "jopac.bin", "jopac.bin", "[BIOS] Brandt Jopac (France).bin", 0x400) :
			console == O2_CONSOLE_ODYSSEY3 ? biosIn("odyssey3.zip", "odyssey3.bin", "odyssey3.bin", "odyssey3.bin", 0x400) : NULL;
		if (own && plusCharset) {
			memcpy(o2.bios, own, sizeof(o2.bios));
			o2.console = (uint8_t) console;
			o2PlugPlus(&o2, plusCharset, forPlus);
		} else if (plusRom && plusCharset) {
			if (console == O2_CONSOLE_ODYSSEY3 || (console == O2_CONSOLE_JOPAC && chosen)) {
				struct retro_message message = { console == O2_CONSOLE_JOPAC ?
					"arqCLSC: the Jopac needs its BIOS in the system folder: jopac.bin (or No-Intro's [BIOS] Brandt Jopac "
					"(France)) or MAME's jopac.zip; playing on the Videopac+" :
					"arqCLSC: the Odyssey³ needs its BIOS in the system folder: odyssey3.bin or MAME's odyssey3.zip; playing "
					"on the Videopac+", 480 };
				environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			}
			memcpy(o2.bios, plusRom, sizeof(o2.bios));
			o2PlugPlus(&o2, plusCharset, forPlus);
		} else {
			struct retro_message message = { "arqCLSC: the Videopac+ needs its BIOS and the EF9340's characters in the system "
				"folder: g7400.bin (or No-Intro's [BIOS] Philips Videopac+) and MAME's ef9340_1.zip; playing on the Videopac", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			o2.pal = true;
		}
		free(plusRom);
		free(plusCharset);
		free(own);
	}
	// The Voice, plugged in when its ROMs are in the system folder (MAME's voice.zip, or the two loose),
	// with a game's own speech ROM if it has one (in MAME's zip of the game, or loose)
	uint32_t extraCrc = 0;
	bool const needsVoice = o2NeedsVoice(data, size, &extraCrc);
	uint8_t* const chip = biosIn("voice.zip", "sp0256b-019.bin", "sp0256b-019.bin", "sp0256b-019.bin", 0x800);
	uint8_t* const speech = chip ? biosIn("voice.zip", "spr128-003.bin", "spr128-003.bin", "spr128-003.bin", 0x4000) : NULL;
	uint8_t* const extra = speech && extraCrc == 0xE79DFB75 ?
		biosIn("sidspell.zip", "spr128-004.bin", "spr128-004.bin", "spr128-004.bin", 0x4000) : NULL;
	bool const plugged = chip && speech && (!extraCrc || extra) && o2PlugVoice(&o2, chip, speech, extra, 0x4000);
	free(chip);
	free(speech);
	free(extra);
	if (needsVoice && !plugged) {
		struct retro_message message = { "arqCLSC: this game speaks only through The Voice: MAME's voice.zip in the system "
			"folder, and its own speech ROM, spr128-004.bin from MAME's sidspell.zip", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
	// The Chess Module, for its game: its NSC800's ROM from MAME's chess.zip (or loose)
	if (o2NeedsChess(data, size)) {
		uint8_t* const chessRom = biosIn("chess.zip", "z80_c7010.bin", "z80_c7010.bin", "z80_c7010.bin", 0x2000);
		if (!chessRom || !o2PlugChess(&o2, chessRom)) {
			struct retro_message message = { "arqCLSC: this game plays through the Chess Module: its ROM, z80_c7010.bin in MAME's "
				"chess.zip, in the system folder", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
		free(chessRom);
	}
	// The Home Computer Module, for its 8048's ROM: its Z80's ROM beside it (MAME's homecomp.zip has
	// both), or in the system folder
	if (o2IsComputer(data, size)) {
		uint8_t* computerRom = besideGame(game->path, "z80_c7420.bin", 0x4000);
		if (!computerRom) {
			computerRom = biosIn("homecomp.zip", "z80_c7420.bin", "z80_c7420.bin", "z80_c7420.bin", 0x4000);
		}
		if (!computerRom || !o2PlugComputer(&o2, computerRom)) {
			struct retro_message message = { "arqCLSC: this plays through the Home Computer Module: its Z80's ROM, "
				"z80_c7420.bin in MAME's homecomp.zip, beside it or in the system folder", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		} else if (optionIs(environ_cb, "arq_clsc_o2_computer_ram", "32K")) {
			o2ComputerRam32(&o2);
		}
		free(computerRom);
	}
	o2Power(&o2);
	if (o2.computerRom) {
		setUpTapes(game->path);
	}
	// The Jopac's picture goes out through its RGB socket; the others' through their TV encoders
	setColors();
	return true;
}

// Whether a game's path names the Adventure Vision (MAME's list's name for it, or the console's)
static bool avPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "advision") || strstr(lower, "adventure vision");
}

// One of the Adventure Vision's ROMs from MAME's advision.zip (named as MAME names it now, or as older
// sets did), or loose
static uint8_t* avRom(const char* name, const char* older, size_t wanted) {
	uint8_t* const rom = biosIn("advision.zip", name, name, name, wanted);
	return rom ? rom : biosIn("advision.zip", older, older, older, wanted);
}

static bool loadAv(const uint8_t* data, size_t size) {
	uint8_t* const bios = avRom("ins8048-11kdp_n.u5", "b225__ins8048-11kdp_n.u5", 0x400);
	uint8_t* const sound = avRom("cop411l-kcn_n.u8", "b8223__cop411l-kcn_n.u8", 0x200);
	bool const ok = bios && sound && avLoad(&av, bios, sound, data, size);
	if (!bios || !sound) {
		struct retro_message message = { "arqCLSC: the Adventure Vision needs MAME's advision.zip (its 8048's and COP411L's "
			"ROMs) in the system folder", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	} else if (!ok) {
		struct retro_message message = { "arqCLSC: this Adventure Vision game couldn't be loaded (4K at most)", 360 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
	free(bios);
	free(sound);
	return ok;
}

// Whether a game's path names the Arcadia 2001 (MAME's list's name for it, and the console's)
static bool arcPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "arcadia");
}

static bool loadArc(const struct retro_game_info* game, const uint8_t* data, size_t size) {
	// The region and the console are read here, as they can't change while it runs
	arc.pal = optionIs(environ_cb, "arq_clsc_arc_region", "PAL") ||
		(!optionIs(environ_cb, "arq_clsc_arc_region", "NTSC") && europeanName(game->path));
	arc.model = optionIs(environ_cb, "arq_clsc_arc_console", "Palladium") ? ARC_PALLADIUM
		: optionIs(environ_cb, "arq_clsc_arc_console", "Arcadia 2001") ? ARC_EMERSON : (uint8_t) arcModelFor(data, size);
	if (!arcLoad(&arc, data, size)) {
		struct retro_message message = { arc.model == ARC_PALLADIUM ? "arqCLSC: this Palladium game couldn't be loaded (31K at most)"
			: "arqCLSC: this Arcadia 2001 game couldn't be loaded (16K at most; the Palladium takes 31K)", 360 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	arcPower(&arc);
	refreshArcMemory();
	return true;
}

// Whether a game's path names the VC 4000 (MAME's list's name for it, the console's, its maker's)
static bool vcPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "vc4000") || strstr(lower, "vc 4000") || strstr(lower, "vc-4000") || strstr(lower, "interton");
}

// Whether a game's path names the Elektor TV Games Computer, or a program for it (in an archive too)
static bool elektorPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "elektor") || (n > 4 && (!strcmp(lower + n - 4, ".tvc") || !strcmp(lower + n - 4, ".pgm"))) ||
		(n > 4 && (!strcmp(unpackedType, ".tvc") || !strcmp(unpackedType, ".pgm")));
}

// Whether a game's path names the Channel F (MAME's list's name for it, the console's, its maker's)
static bool chfPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "channelf") || strstr(lower, "channel f") || strstr(lower, "channel-f") || strstr(lower, "fairchild");
}

// The Channel F's BIOS: the first PSU's ROM (SL31253, or the later SL90025 for a European console, either
// standing in for the other) and the second's (SL31254), loose, in MAME's channelf.zip or as No-Intro has
// them
static uint8_t* chfBios(bool pal) {
	static const char* const first[2][2] = {
		{ "sl31253.rom", "[BIOS] Fairchild Channel F (USA) (SL31253).bin" },
		{ "sl90025.rom", "[BIOS] Fairchild Channel F (USA) (SL90025).bin" },
	};
	uint8_t* low = biosIn("channelf.zip", first[pal][0], first[pal][0], first[pal][1], 0x400);
	if (!low) {
		low = biosIn("channelf.zip", first[!pal][0], first[!pal][0], first[!pal][1], 0x400);
	}
	uint8_t* const high = biosIn("channelf.zip", "sl31254.rom", "sl31254.rom", "[BIOS] Fairchild Channel F (USA) (SL31254).bin", 0x400);
	uint8_t* const both = low && high ? malloc(0x800) : NULL;
	if (both) {
		memcpy(both, low, 0x400);
		memcpy(both + 0x400, high, 0x400);
	}
	free(low);
	free(high);
	return both;
}

// Whether a game's path names the Cassette Vision (MAME's list's name for it, or the console's, but not the
// Super Cassette Vision)
static bool cvPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	if (strstr(lower, "cassvisn")) {
		return true;
	}
	for (const char* at = lower; (at = strstr(at, "cassette")) != NULL; at++) {
		bool const super = (at - lower >= 6 && !strncmp(at - 6, "super ", 6)) || (at - lower >= 5 && !strncmp(at - 5, "super", 5));
		if (!super && (!strncmp(at, "cassette vision", 15) || !strncmp(at, "cassettevision", 14))) {
			return true;
		}
	}
	return false;
}

// Whether a game's path names the Super Cassette Vision: a folder or name that says so, or a folder
// named scv (or scv_pal) as MAME's list and frontends name it
static bool scvPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	if (strstr(lower, "cassette vision") || strstr(lower, "cassettevision")) {
		return true;
	}
	for (const char* folder = lower; *folder; folder += strcspn(folder, "/\\"), folder += *folder != 0) {
		size_t const length = strcspn(folder, "/\\");
		if (folder[length] && ((length == 3 && !strncmp(folder, "scv", 3)) || (length == 7 && !strncmp(folder, "scv_pal", 7)))) {
			return true;
		}
	}
	return false;
}

// Whether a game's path names the Vectrex
static bool vxPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "vectrex") != NULL;
}

// The Vectrex game's overlay, if there's one: a PNG named as the game is (as its archive is, for one in an
// archive), beside it or in the system folder's vectrex folder. NULL without one or if it can't be read.
static uint8_t* vxOverlayFor(const char* path) {
	if (!path || !*path) {
		return NULL;
	}
	// A game in an archive comes as "archive.zip#game.vec" (or .7z)
	char file[4096];
	size_t length = strlen(path);
	for (const char* hash = strchr(path, '#'); hash; hash = strchr(hash + 1, '#')) {
		size_t const at = (size_t) (hash - path);
		if ((at > 4 && !strncasecmp(hash - 4, ".zip", 4)) || (at > 3 && !strncasecmp(hash - 3, ".7z", 3))) {
			length = at;
			break;
		}
	}
	snprintf(file, sizeof(file), "%.*s", (int) (length < sizeof(file) ? length : sizeof(file) - 1), path);
	char* const dot = strrchr(file, '.');
	char* const slash = strrchr(file, '/');
	char* const backslash = strrchr(file, '\\');
	char* const base = slash && slash > backslash ? slash + 1 : backslash ? backslash + 1 : file;
	if (dot && dot > base) {
		*dot = 0;
	}
	const char* system = NULL;
	for (int place = 0; place < 2; place++) {
		char png[2 * 4096 + 32];
		if (place == 0) {
			snprintf(png, sizeof(png), "%s.png", file);
		} else if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) && system && strlen(system) < 4096) {
			snprintf(png, sizeof(png), "%s/vectrex/%s.png", system, base);
		} else {
			break;
		}
		size_t size = 0;
		uint8_t* const data = path_is_valid(png) ? readFile(png, &size) : NULL;
		if (!data) {
			continue;
		}
		uint8_t* const overlay = vxOverlayFromPng(data, size, (unsigned) vx.width, (unsigned) vx.height, vx.scale > 1);
		free(data);
		if (!overlay) {
			struct retro_message message = { "arqCLSC: the Vectrex overlay couldn't be read (it must be a PNG, not interlaced)",
				360 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
		return overlay;
	}
	return NULL;
}

// Whether a game's path names the Studio II (MAME's list's name for it, and the console's)
static bool s2Path(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "studio2") || strstr(lower, "studio ii") || strstr(lower, "studio 2") ||
		strstr(lower, "studio-ii") || strstr(lower, "studio-2");
}

// The Studio II's BIOS: its four 512-byte ROMs in order, loose or in MAME's studio2.zip
static uint8_t* s2Bios(void) {
	static const char* const names[4] = { "84932.ic11", "84933.ic12", "85456.ic13", "85457.ic14" };
	uint8_t* const all = malloc(0x800);
	for (unsigned i = 0; all && i < 4; i++) {
		uint8_t* const rom = biosIn("studio2.zip", names[i], names[i], names[i], 0x200);
		if (!rom) {
			free(all);
			return NULL;
		}
		memcpy(all + i * 0x200, rom, 0x200);
		free(rom);
	}
	return all;
}

// The MPT-02's ROMs: 86676, 86677b and 87201 in order (3K), loose or in MAME's mpt02.zip or the zip of
// any of its clones with the built-in games (the same three ROMs); else 86676 alone (1K) from Hanimex's
// mpt02h.zip, which has none. *size is how much was found.
static uint8_t* mptBios(size_t* size) {
	static const char* const zips[] = { "mpt02.zip", "mtc9016.zip", "shmc1200.zip", "cm1200.zip", "apollo80.zip" };
	static const char* const names[3] = { "86676.ic13", "86677b.ic14", "87201.ic12" };
	uint8_t* const all = malloc(0xC00);
	for (size_t z = 0; all && z < sizeof(zips) / sizeof(*zips); z++) {
		unsigned found = 0;
		for (; found < 3; found++) {
			uint8_t* const rom = biosIn(zips[z], names[found], names[found], names[found], 0x400);
			if (!rom) {
				break;
			}
			memcpy(all + found * 0x400, rom, 0x400);
			free(rom);
		}
		if (found == 3) {
			*size = 0xC00;
			return all;
		}
	}
	uint8_t* const first = all ? biosIn("mpt02h.zip", names[0], names[0], names[0], 0x400) : NULL;
	if (first) {
		memcpy(all, first, 0x400);
		free(first);
		*size = 0x400;
		return all;
	}
	free(all);
	return NULL;
}

// Whether a game's path names the Visicom (MAME's list's name for it)
static bool visicomPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "visicom") != NULL;
}

// Whether a game's path names the Astrocade (MAME's list's name for it, the console's, its maker's)
static bool astroPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "astrocade") || strstr(lower, "astrocde") || strstr(lower, "bally");
}

// The Astrocade's expansion board, by the option: Auto gives the board a cartridge needs (wanted), else
// none
static uint8_t astroBoardOption(uint8_t wanted) {
	static const struct {
		const char* value;
		uint8_t board;
	} boards[] = {
		{ "none", ASTRO_EXP_NONE }, { "blue4", ASTRO_EXP_BLUE_4K }, { "blue16", ASTRO_EXP_BLUE_16K },
		{ "blue32", ASTRO_EXP_BLUE_32K }, { "viper", ASTRO_EXP_VIPER }, { "white", ASTRO_EXP_WHITE },
		{ "rl64", ASTRO_EXP_RL64 },
	};
	for (size_t i = 0; i < sizeof(boards) / sizeof(*boards); i++) {
		if (optionIs(environ_cb, "arq_clsc_astro_expansion", boards[i].value)) {
			return boards[i].board;
		}
	}
	return wanted;
}

// The Astrocade's BIOS: the Professional Arcade's (astro.bin), else the earlier Home Library Computer's
// or Computer System's, loose or in MAME's zips (split or merged)
static uint8_t* astroBios(void) {
	static const char* const files[][2] = {
		{ "astrocde.zip", "astro.bin" }, { "astrocdl.zip", "ballyhlc.bin" }, { "astrocde.zip", "ballyhlc.bin" },
		{ "astrocdw.zip", "bioswhit.bin" }, { "astrocde.zip", "bioswhit.bin" },
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
		uint8_t* const rom = biosIn(files[i][0], files[i][1], files[i][1], files[i][1], 0x2000);
		if (rom) {
			return rom;
		}
	}
	return NULL;
}

// Whether a game's path names the PV-1000 (MAME's list's name for it, and the console's)
static bool pvPath(const char* path) {
	char lower[4096];
	size_t n = 0;
	for (; path && path[n] && n < sizeof(lower) - 1; n++) {
		lower[n] = (char) tolower((unsigned char) path[n]);
	}
	lower[n] = 0;
	return strstr(lower, "pv1000") || strstr(lower, "pv-1000");
}

bool retro_load_game(const struct retro_game_info* game) {
	loaded = false;
	oskTelling = true;
	machine = MACHINE_INTV;
	// What every console's RAM holds at power on (ramfill.h)
	bool const randomRam = optionIs(environ_cb, "arq_clsc_ram_init", "random");
	intv.randomRam = o2.randomRam = av.randomRam = arc.randomRam = vc.randomRam = pv.randomRam = randomRam;
	chf.randomRam = astro.randomRam = s2.randomRam = vx.randomRam = scv.randomRam = cv.randomRam = randomRam;
	paletteFromFile = optionIs(environ_cb, "arq_clsc_palette", "file");
	// Started with no game: the Super Cassette Vision with its slot empty, showing its own picture
	bool const noGame = !game || (!game->data && !game->path);
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_RGB565;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	const uint8_t* data = NULL;
	size_t size = 0;
	bool ok = !noGame && unpack(game, &data, &size);
	// A cartridge for the Keyboard Component's 6502 goes to the Intellivision whatever else it might pass for
	bool const kcCart = ok && intvKcCartridge(data, size);
	// The Adventure Vision's games, by MAME's list or by a path that names it (its 4K would pass for the
	// Odyssey²'s)
	if (ok && !kcCart && (avKnows(data, size) || (size <= 0x1000 && avPath(game->path)))) {
		machine = MACHINE_AV;
		ok = loadAv(data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			machine = MACHINE_INTV;
			return false;
		}
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		return true;
	}
	// The Arcadia 2001's, by MAME's list and No-Intro's or by a path that names it
	if (ok && !kcCart && (arcKnows(data, size) || (size <= 0x4000 && arcPath(game->path)))) {
		machine = MACHINE_ARC;
		ok = loadArc(game, data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			machine = MACHINE_INTV;
			return false;
		}
		setColors();
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Elektor TV Games Computer's, by the file's type and what it says of itself
	if (ok && !kcCart && elektorPath(game->path) && vcElektorKnows(data, size)) {
		machine = MACHINE_VC;
		uint8_t* const monitor = biosIn("elektor.zip", "elektor.rom", "elektor.rom", "elektor.rom", VC_MONITOR_SIZE);
		ok = monitor && vcElektorLoad(&vc, monitor, data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { monitor ? "arqCLSC: this Elektor TV Games Computer program couldn't be loaded"
				: "arqCLSC: the Elektor TV Games Computer needs its monitor ROM in the system folder: elektor.rom, or MAME's "
				"elektor.zip", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			free(monitor);
			machine = MACHINE_INTV;
			return false;
		}
		free(monitor);
		vcPower(&vc);
		refreshVcMemory();
		// Where achievements find the RAM, the I/O and the PVI, at the 2650's addresses
		static struct retro_memory_descriptor elektorRegions[3];
		elektorRegions[0] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, vc.e.ram, 0, 0x0800, 0, 0, sizeof(vc.e.ram), NULL };
		elektorRegions[1] = (struct retro_memory_descriptor) { 0, elektorMemory + 0x1500, 0, 0x1D00, 0, 0, 0x200, NULL };
		elektorRegions[2] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, vc.m.pvi, 0, 0x1F00, 0, 0, sizeof(vc.m.pvi), NULL };
		struct retro_memory_map elektorMap = { elektorRegions, 3 };
		environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &elektorMap);
		setColors();
		loaded = true;
		setUpTapes(game->path);
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The VC 4000's, by MAME's list or by a path that names it
	if (ok && !kcCart && (vcKnows(data, size) || (size <= 0x1800 && vcPath(game->path)))) {
		machine = MACHINE_VC;
		ok = vcLoad(&vc, data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { "arqCLSC: this VC 4000 game couldn't be loaded (6K at most)", 360 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		vcPower(&vc);
		refreshVcMemory();
		setColors();
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Channel F's, by MAME's list or by a path that names it
	if (ok && !kcCart && (chfKnows(data, size) || (size <= 0x40000 && chfPath(game->path)))) {
		machine = MACHINE_CHF;
		bool const pal = optionIs(environ_cb, "arq_clsc_chf_region", "PAL") ||
			(!optionIs(environ_cb, "arq_clsc_chf_region", "NTSC") && (chfEuropean(data, size) || europeanName(game->path)));
		uint8_t* const biosRom = chfBios(pal);
		ok = biosRom && chfLoad(&chf, data, size, biosRom);
		free(biosRom);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { biosRom ? "arqCLSC: this Channel F game couldn't be loaded (256K at most)"
				: "arqCLSC: the Channel F needs its BIOS in the system folder: sl31253.rom (or sl90025.rom) and "
				"sl31254.rom, or MAME's channelf.zip, or No-Intro's [BIOS] Fairchild Channel F files", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		chfPower(&chf, pal);
		// Where achievements find the RAM, at RetroAchievements' addresses: the scratchpad at 100000, a
		// cartridge's 2K at 2800 on its bus, a 2102's 1K bits (a bit a byte) at 200000, and the video RAM (a
		// pixel a byte, 128 a row, as FreeChaF's) at 300000
		static struct retro_memory_descriptor chfRegions[3];
		unsigned regions = 0;
		chfRegions[regions++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, chf.m.cpu.r, 0, 0x100000, 0, 0,
			sizeof(chf.m.cpu.r), NULL };
		chfRegions[regions++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_VIDEO_RAM, chf.m.vram, 0, 0x300000, 0, 0,
			sizeof(chf.m.vram), NULL };
		if (chf.cart == CHF_CART_2102_24 || chf.cart == CHF_CART_2102_20) {
			chfRegions[regions++] = (struct retro_memory_descriptor) { 0, chf.m.bits, 0, 0x200000, 0, 0, sizeof(chf.m.bits), NULL };
		} else if (chf.cart == CHF_CART_RAM || chf.cart == CHF_CART_MULTI || chf.cart == CHF_CART_MULTI_OLD) {
			chfRegions[regions++] = (struct retro_memory_descriptor) { 0, chf.m.ram, 0, 0x2800, 0, 0, sizeof(chf.m.ram), NULL };
		}
		struct retro_memory_map chfMap = { chfRegions, regions };
		environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &chfMap);
		setColors();
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// One chip of a two-chip Studio II cartridge, which would run as half a game
	if (ok && !kcCart && s2KnowsHalf(data, size)) {
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		struct retro_message message = { "arqCLSC: this file is one of a Studio II cartridge's two chips: open the game's .zip, "
			"which has both", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	// The Visicom's, by MAME's list or a path that names it; the Studio II's, by MAME's list, an .ST2 file's
	// header, or a path that names it, on the Studio II or the MPT-02 as the option says
	bool const visicom = ok && !kcCart && (s2KnowsVisicom(data, size) || (size <= 0x800 && visicomPath(game->path)));
	if (visicom || (ok && !kcCart && (s2Knows(data, size) || (size >= 4 && !memcmp(data, "RCA2", 4)) || (size <= 0x800 && s2Path(game->path))))) {
		machine = MACHINE_S2;
		unsigned const model = visicom ? S2_VISICOM : optionIs(environ_cb, "arq_clsc_s2_console", "MPT-02") ? S2_MPT02 : S2_STUDIO2;
		size_t biosSize = 0x800;
		uint8_t* const biosRom = model == S2_MPT02 ? mptBios(&biosSize)
			: model == S2_VISICOM ? biosIn("visicom.zip", "visicom.q003", "visicom.q003", "visicom.q003", 0x800) : s2Bios();
		ok = biosRom && s2Load(&s2, model, biosRom, biosSize, data, size);
		free(biosRom);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			static const char* const missing[3] = {
				"arqCLSC: the Studio II needs its BIOS in the system folder: MAME's studio2.zip, or its four ROMs "
				"(84932.ic11, 84933.ic12, 85456.ic13, 85457.ic14) loose",
				"arqCLSC: the MPT-02 needs its ROMs in the system folder: MAME's mpt02.zip (or mtc9016.zip, "
				"shmc1200.zip, cm1200.zip, apollo80.zip, or mpt02h.zip without the built-in games), or 86676.ic13, "
				"86677b.ic14 and 87201.ic12 loose",
				"arqCLSC: the Visicom needs its BIOS in the system folder: MAME's visicom.zip, or visicom.q003 loose",
			};
			struct retro_message message = { biosRom ? model == S2_VISICOM ? "arqCLSC: this Visicom game couldn't be loaded (2K at most)"
				: "arqCLSC: this Studio II game couldn't be loaded (2K at most, or an .ST2 file)" : missing[model], 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		s2Power(&s2);
		setColors();
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		// RetroAchievements has the Studio II (whose games the MPT-02 runs), not the Visicom
		bool achievements = model != S2_VISICOM;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Cassette Vision's, by MAME's list or by a path that names it (the program and then the
	// patterns: a set's two files joined, or MAME's archive of them)
	if (ok && (cvKnows(data, size) || (cvIsSet(size) && cvPath(game->path)))) {
		machine = MACHINE_CV;
		ok = cvLoad(&cv, data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			machine = MACHINE_INTV;
			return false;
		}
		setColors();
		cvPower(&cv);
		cvSlideHeld[0] = cvSlideHeld[1] = false;
		cvAimX = cvAimY = -1;
		// Where achievements find the RAM: the chip's 128 words, from 0
		static struct retro_memory_descriptor cvRegion;
		cvRegion = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, cv.m.ram, 0, 0, 0, 0, sizeof(cv.m.ram), NULL };
		struct retro_memory_map map = { &cvRegion, 1 };
		environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Super Cassette Vision's, by MAME's list or by a path that names it
	if (noGame || (ok && !kcCart && (scvKnows(data, size) || (size >= 0x2000 && size <= 0x20000 && scvPath(game->path))))) {
		machine = MACHINE_SCV;
		uint8_t* const biosRom = biosIn("scv.zip", "upd7801g.s01", "upd7801g.s01", "upd7801g.s01", 0x1000);
		uint8_t* const chr = biosIn("scv.zip", "epochtv.chr.s02", "epochtv.chr.s02", "epochtv.chr.s02", 0x400);
		uint8_t* const sound = biosIn("scv.zip", "upd1771c-017.s03", "upd1771c-017.s03", "upd1771c-017.s03", 0x400);
		bool const firmware = biosRom && chr && sound;
		ok = firmware && scvLoad(&scv, data, size, biosRom, chr, sound);
		free(biosRom);
		free(chr);
		free(sound);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { firmware ? "arqCLSC: this Super Cassette Vision game couldn't be loaded (128K at most)"
				: "arqCLSC: the Super Cassette Vision needs its ROMs in the system folder: MAME's scv.zip, or "
				"upd7801g.s01, epochtv.chr.s02 and upd1771c-017.s03 loose", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		setColors();
		bool const pal = optionIs(environ_cb, "arq_clsc_scv_region", "PAL") ||
			(!optionIs(environ_cb, "arq_clsc_scv_region", "NTSC") && !noGame && europeanName(game->path));
		scvPower(&scv, pal);
		// Where achievements find the RAM: the CPU's 128 bytes at FF80, the video RAM at 2000 and a
		// cartridge's own RAM where it's mapped
		static struct retro_memory_descriptor regions[3];
		unsigned count = 0;
		regions[count++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, scv.m.cpu.ram, 0, 0xFF80, 0, 0,
			sizeof(scv.m.cpu.ram), NULL };
		regions[count++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_VIDEO_RAM, scv.m.vram, 0, 0x2000, 0, 0,
			sizeof(scv.m.vram), NULL };
		if (scv.cart == SCV_CART_32K_RAM || scv.cart == SCV_CART_128K_RAM) {
			unsigned const start = scv.cart == SCV_CART_32K_RAM ? 0xE000 : 0xF000;
			regions[count++] = (struct retro_memory_descriptor) { 0, scv.m.cartRam, 0, start, 0, 0, 0xFF80 - start, NULL };
		}
		struct retro_memory_map map = { regions, count };
		environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Vectrex's, by MAME's list, the "g GCE" every cartridge starts with (the executive ROM won't run
	// one without it), or a path that names it
	if (ok && !kcCart && (vxKnows(data, size) || (size >= 5 && size <= 0x10000 && !memcmp(data, "g GCE", 5)) ||
		(size <= 0x10000 && vxPath(game->path)))) {
		machine = MACHINE_VX;
		uint8_t* const biosRom = biosIn("vectrex.zip", "exec_rom.bin", "exec_rom.bin", "exec_rom.bin", 0x2000);
		ok = biosRom && vxLoad(&vx, biosRom, 0x2000, data, size);
		free(biosRom);
		// The second port's accessory (only on restart, as a state's size depends on it)
		unsigned const port2 = optionIs(environ_cb, "arq_clsc_vx_port2", "controller") ? VX_CONTROLLER
			: optionIs(environ_cb, "arq_clsc_vx_port2", "pen") ? VX_LIGHT_PEN
			: optionIs(environ_cb, "arq_clsc_vx_port2", "imager") ? VX_IMAGER
			: optionIs(environ_cb, "arq_clsc_vx_port2", "speech") ? VX_SPEECH : vxAccessoryFor(data, size);
		// The first port's: a pen chosen for the second stays there
		unsigned const port1 = optionIs(environ_cb, "arq_clsc_vx_port1", "pen") ? VX_LIGHT_PEN
			: optionIs(environ_cb, "arq_clsc_vx_port1", "controller") || port2 == VX_LIGHT_PEN ? VX_CONTROLLER
			: vxFirstFor(data, size);
		unsigned const disc = vxDiscFor(data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { biosRom ? "arqCLSC: this Vectrex game couldn't be loaded (64K at most)"
				: "arqCLSC: the Vectrex needs its executive ROM in the system folder: MAME's vectrex.zip, or "
				"exec_rom.bin loose", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		vxPlug(&vx, port2, disc);
		// The speech add-on's SP0256-AL2 ROM, from MAME's zips of the machines that have the chip (or loose)
		if (port2 == VX_SPEECH) {
			uint8_t* speechRom = biosIn("cpc_dkspeech.zip", "sp0256-al2.bin", "sp0256-al2.bin", "sp0256-al2.bin", 0x800);
			if (!speechRom) speechRom = biosIn("atom_speech.zip", "sp0256a-al2.bin", "sp0256a-al2.bin", "sp0256a-al2.bin", 0x800);
			vxSetSpeechRom(&vx, speechRom);
			if (!speechRom) {
				struct retro_message message = { "arqCLSC: the Vectrex's speech add-on is silent without its SP0256-AL2 ROM: "
					"sp0256-al2.bin loose or in MAME's cpc_dkspeech.zip, or sp0256a-al2.bin in atom_speech.zip, in the "
					"system folder", 480 };
				environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			}
			free(speechRom);
		}
		vxPlugFirst(&vx, port1);
		free(vxGamePath);
		vxGamePath = game->path ? strdup(game->path) : NULL;
		vxScale = vxOptionNumber("arq_clsc_vx_resolution", 1);
		vxUseScale();
		vxAimX = vxAimY = -1;
		vxPower(&vx);
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The Astrocade's, by MAME's list or by a path that names it
	if (ok && !kcCart && (astroKnows(data, size) ||
		((size <= 0x2000 || size == 0x40000 || size == 0x80000) && astroPath(game->path)))) {
		machine = MACHINE_ASTRO;
		uint8_t* const biosRom = astroBios();
		uint8_t const wanted = astroWantsBoard(data, size);
		ok = biosRom && astroLoad(&astro, biosRom, 0x2000, data, size) && astroPlug(&astro, astroBoardOption(wanted));
		free(biosRom);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { biosRom ? "arqCLSC: this Astrocade game couldn't be loaded (8K at most, "
				"or 256K or 512K bank-switched)"
				: "arqCLSC: the Astrocade needs its BIOS in the system folder: astro.bin, or MAME's astrocde.zip", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		setColors();
		astroPower(&astro);
		memset(astroKnob, 0x80, sizeof(astroKnob));
		astroAimX = astroAimY = -1;
		loaded = true;
		if (astro.jack != ASTRO_JACK_NONE) {
			setUpTapes(game->path);
		}
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	// The PV-1000's, by MAME's list or by a path that names it
	if (ok && !kcCart && (pvKnows(data, size) || (size <= 0x8000 && pvPath(game->path)))) {
		machine = MACHINE_PV;
		ok = pvLoad(&pv, data, size);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		if (!ok) {
			struct retro_message message = { "arqCLSC: this PV-1000 game couldn't be loaded (32K at most)", 360 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			machine = MACHINE_INTV;
			return false;
		}
		pvPower(&pv);
		setColors();
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	if (ok && !kcCart && looksLikeO2(data, size)) {
		machine = MACHINE_O2;
		ok = loadO2(game, data, size);
		free(unpacked);
		unpacked = NULL;
		if (!ok) {
			machine = MACHINE_INTV;
			return false;
		}
		loaded = true;
		readOptions();
		giveDescriptors();
		showOptions();
		refreshO2Memory();
		bool achievements = true;
		environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
		return true;
	}
	struct IntvLayout layout;
	memset(&layout, 0, sizeof(layout));
	uint8_t* rom = NULL;
	size_t romSize = 0;
	uint8_t* ecs = NULL;
	// (a Keyboard Component cartridge, or a file that couldn't be read, keeps the empty layout)
	if (!kcCart) {
		ok = ok && ((unpackedCfg && intvLayoutFromCfg(data, size, unpackedCfg, unpackedCfgSize, &layout, &rom, &romSize)) ||
			intvLayoutFor(data, size, &layout, &rom, &romSize));
	}
	// A LUIGI file that can't be read says why (one scrambled for a single LTO Flash plays only on it)
	char fault[200] = "";
	if (!ok && data && !kcCart && intvLuigiFault(data, size)) {
		snprintf(fault, sizeof(fault), "arqCLSC: this LUIGI file can't be loaded: %s", intvLuigiFault(data, size));
	}
	// The console, and its EXEC: Auto takes the Keyboard Component or the TutorVision for a game that
	// needs it, else the console whose EXEC exec.bin is (by its size, as jzIntv tells them)
	int console = INTV_CONSOLE_INTV;
	uint8_t* exec = NULL;
	bool const kcOption = optionIs(environ_cb, "arq_clsc_intv_console", "Keyboard Component");
	bool const tutorOption = optionIs(environ_cb, "arq_clsc_intv_console", "TutorVision");
	bool const intv2Option = optionIs(environ_cb, "arq_clsc_intv_console", "Intellivision II");
	bool const searsOption = optionIs(environ_cb, "arq_clsc_intv_console", "Sears");
	bool const automatic = !kcOption && !tutorOption && !intv2Option && !searsOption &&
		!optionIs(environ_cb, "arq_clsc_intv_console", "Intellivision");
	bool const kcChosen = kcCart || kcOption || (automatic && layout.kcNeeded);
	if (!kcChosen && (tutorOption || (automatic && layout.tutor))) {
		// (Auto, without its EXEC, plays the game on the Intellivision)
		exec = tutorExec();
		console = exec || tutorOption ? INTV_CONSOLE_TUTOR : INTV_CONSOLE_INTV;
	} else if (!kcChosen && intv2Option) {
		console = INTV_CONSOLE_INTV2;
		exec = intv2Exec();
	} else if (!kcChosen && searsOption) {
		exec = biosIn("intvsrs.zip", "searsexc.bin", "searsexc.bin", "[BIOS] Sears Super Video Arcade (USA, Europe).bin", INTV_EXEC_SIZE);
	} else if (!kcChosen && automatic && (exec = execOfSize(INTV_TUTOR_EXEC_SIZE)) != NULL) {
		console = INTV_CONSOLE_TUTOR;
	} else if (!kcChosen && automatic && (exec = execOfSize(INTV_EXEC2_SIZE)) != NULL) {
		console = INTV_CONSOLE_INTV2;
		swapExec2(exec);
	}
	if (!exec && console == INTV_CONSOLE_INTV) {
		exec = bios("exec.bin", "exec.bin", "[BIOS] Intellivision Executive ROM (World).bin", INTV_EXEC_SIZE);
	}
	// The TutorVision's own GROM if it's there, else the Intellivision's (which its games draw with too)
	uint8_t* grom = console == INTV_CONSOLE_TUTOR ? biosIn("tutorvision.zip", "wbgrom.bin", "wbgrom.bin", "wbgrom.bin", INTV_GROM_SIZE) : NULL;
	if (!grom) {
		grom = bios("grom.bin", "ro-3-9503-003.u21", "[BIOS] Intellivision Graphic ROM (World).bin", INTV_GROM_SIZE);
	}
	if (!exec || !grom) {
		free(exec);
		free(grom);
		free(rom);
		free(unpacked);
		unpacked = NULL;
		free(unpackedCfg);
		unpackedCfg = NULL;
		struct retro_message message = { console == INTV_CONSOLE_TUTOR
				? "arqCLSC: the TutorVision needs its EXEC (16 KiB, with its WBEXEC) in the system folder as wbexec.bin, "
				"and grom.bin or wbgrom.bin"
			: console == INTV_CONSOLE_INTV2
				? "arqCLSC: the Intellivision II needs its EXEC in the system folder: MAME's intv2.zip or "
				"ro-3-9506-010.ic6 loose, and grom.bin"
			: searsOption
				? "arqCLSC: the Super Video Arcade needs its EXEC in the system folder: MAME's intvsrs.zip, "
				"searsexc.bin, or No-Intro's [BIOS] Sears Super Video Arcade; and grom.bin"
				: "arqCLSC: the Intellivision needs its EXEC and GROM in the system folder: exec.bin and "
				"grom.bin, intv.zip, or No-Intro's [BIOS] Intellivision Executive ROM and Graphic ROM", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	// The Keyboard Component for a cartridge of its 6502's (nothing in the console's slot then), or for
	// every game when it's chosen; the Intellivision alone without its ROMs, unless the game needs it
	uint8_t* kc = NULL;
	if (ok && kcChosen) {
		kc = kcRoms();
		if (!kc) {
			struct retro_message message = { "arqCLSC: the Keyboard Component needs MAME's intvkbd.zip in the system folder", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
			ok = !kcCart;
		}
	}
	// The ECS as the option has it: Auto takes the game's word for it
	if (optionIs(environ_cb, "arq_clsc_intv_ecs", "enabled") || optionIs(environ_cb, "arq_clsc_intv_ecs", "disabled")) {
		layout.ecs = optionIs(environ_cb, "arq_clsc_intv_ecs", "enabled");
	}
	// And the keyboard plugged into it
	if (optionIs(environ_cb, "arq_clsc_intv_ecs_keyboard", "typing") || optionIs(environ_cb, "arq_clsc_intv_ecs_keyboard", "music")) {
		layout.synth = optionIs(environ_cb, "arq_clsc_intv_ecs_keyboard", "music");
	}
	if (ok && layout.ecs && !kc) {
		ecs = ecsRom();
		if (!ecs) {
			struct retro_message message = { "arqCLSC: the ECS needs its ROM in the system folder: ecs.bin, the pieces "
				"in intv.zip, or No-Intro's [BIOS] Entertainment Computer System EXEC-BASIC", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
	}
	// The Intellivoice, plugged in when its ROM is there (or the game can't do without it)
	uint8_t* const voice = ok ? bios("ivoice.bin", "sp0256-012.bin", "[BIOS] Intellivoice (USA, Europe).bin", INTV_VOICE_SIZE) : NULL;
	if (ok && layout.voice && !voice) {
		struct retro_message message = { "arqCLSC: this game speaks through the Intellivoice: its ROM goes in the system "
			"folder as ivoice.bin, in intv.zip, or as No-Intro's [BIOS] Intellivoice", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
	// The region's read here, as the console's timing can't change while it runs (the TutorVision only
	// NTSC); and how much GRAM it has
	intv.console = (uint8_t) (kc ? INTV_CONSOLE_INTV : console);
	intv.pal = intv.console != INTV_CONSOLE_TUTOR && !kc && (optionIs(environ_cb, "arq_clsc_intv_region", "PAL") ||
		(!optionIs(environ_cb, "arq_clsc_intv_region", "NTSC") && game && europeanName(game->path)));
	intv.gramCards = optionIs(environ_cb, "arq_clsc_intv_gram", "256") ? 256 : optionIs(environ_cb, "arq_clsc_intv_gram", "128") ? 128 : 64;
	ok = ok && intvLoad(&intv, exec, grom, rom, romSize, &layout, ecs, voice) &&
		(!kc || intvLoadKc(&intv, kc, kcCart ? data : NULL, kcCart ? size : 0));
	bool const kcGiven = kc != NULL;
	free(kc);
	free(exec);
	free(grom);
	free(ecs);
	free(voice);
	free(rom);
	free(unpacked);
	unpacked = NULL;
	free(unpackedCfg);
	unpackedCfg = NULL;
	if (!ok) {
		// (A cartridge for the Keyboard Component without its ROMs has had its message)
		if (!kcCart || kcGiven) {
			struct retro_message message = { fault[0] ? fault : "arqCLSC: this Intellivision game couldn't be loaded", 480 };
			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		}
		return false;
	}
	setColors();
	// Emu-Link, for a program that uses it (or always, or never, as the option says), with the game's files
	bool const link = optionIs(environ_cb, "arq_clsc_intv_emu_link", "enabled") ||
		(!optionIs(environ_cb, "arq_clsc_intv_emu_link", "disabled") && intvLinkWanted(&intv));
	if (link && intvLinkSet(&intv, true)) {
		linkStart(game->path);
	}
	loaded = true;
	choosePrinterPath(game->path);
	if (intv.kc) {
		setUpTapes(game->path);
	}
	readOptions();
	giveDescriptors();
	showOptions();
	refreshAchievementMemory();
	bool achievements = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type;
	(void) info;
	(void) num;
	return false;
}

void retro_unload_game(void) {
	cheatsForget();
	memset(chordHeld, 0, sizeof(chordHeld));
	if (loaded && machine == MACHINE_O2) {
		keepTape();
		o2Unload(&o2);
	} else if (loaded && machine == MACHINE_ARC) {
		arcUnload(&arc);
	} else if (loaded && machine == MACHINE_VC) {
		keepTape();
		vcUnload(&vc);
	} else if (loaded && machine == MACHINE_PV) {
		pvUnload(&pv);
	} else if (loaded && machine == MACHINE_CHF) {
		chfUnload(&chf);
	} else if (loaded && machine == MACHINE_ASTRO) {
		keepTape();
		astroUnload(&astro);
	} else if (loaded && machine == MACHINE_S2) {
		s2Unload(&s2);
	} else if (loaded && machine == MACHINE_VX) {
		vxUnload(&vx);
		free(vxOverlay);
		vxOverlay = NULL;
		free(vxFrame);
		vxFrame = NULL;
		free(vxGamePath);
		vxGamePath = NULL;
	} else if (loaded && machine == MACHINE_SCV) {
		scvUnload(&scv);
	} else if (loaded && machine == MACHINE_INTV) {
		keepTape();
		linkStop();
		intvUnload(&intv);
	}
	// The next game starts with no tapes and nothing of this one's in the achievements' memory
	tapeCount = 0;
	tapeIndex = 0;
	tapeOut = true;
	memset(achievementMemory, 0, sizeof(achievementMemory));
	loaded = false;
	machine = MACHINE_INTV;
	oskUse(NULL, 0);
}

unsigned retro_get_region(void) {
	bool const pal = machine == MACHINE_O2 ? o2.pal : machine == MACHINE_ARC ? arc.pal : machine == MACHINE_VC ? true
		: machine == MACHINE_CHF ? chf.pal : machine == MACHINE_S2 ? s2.model == S2_MPT02 : machine == MACHINE_SCV ? scv.pal
		: machine == MACHINE_INTV && intv.pal;
	return pal ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

// The machine's state, before the on-screen keyboard's
static size_t machineStateSize(void) {
	return !loaded ? 0 : machine == MACHINE_AV ? avStateSize(&av) : machine == MACHINE_ARC ? arcStateSize(&arc)
		: machine == MACHINE_VC ? vcStateSize(&vc) : machine == MACHINE_PV ? pvStateSize()
		: machine == MACHINE_CHF ? chfStateSize() : machine == MACHINE_ASTRO ? astroStateSize(&astro) + sizeof(astroKnob)
		: machine == MACHINE_S2 ? s2StateSize() : machine == MACHINE_VX ? vxStateSize(&vx) : machine == MACHINE_SCV ? scvStateSize()
		: machine == MACHINE_CV ? cvStateSize() + CV_KNOBS + 2 : machine == MACHINE_O2 ? o2StateSize(&o2) : intvStateSize(&intv);
}

// Every console's state ends with the on-screen keyboard's, of a fixed size, so a state without it (from an
// earlier version) still loads, with the keyboard closed, and one with it loads in an earlier version
size_t retro_serialize_size(void) {
	return !loaded ? 0 : machineStateSize() + OSK_STATE_SIZE + CHORD_STATE_SIZE;
}

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size()) {
		return false;
	}
	if (machine == MACHINE_AV) {
		avSaveState(&av, data);
	} else if (machine == MACHINE_ARC) {
		arcSaveState(&arc, data);
	} else if (machine == MACHINE_VC) {
		vcSaveState(&vc, data);
	} else if (machine == MACHINE_PV) {
		pvSaveState(&pv, data);
	} else if (machine == MACHINE_CHF) {
		chfSaveState(&chf, data);
	} else if (machine == MACHINE_ASTRO) {
		astroSaveState(&astro, data);
		memcpy((uint8_t*) data + astroStateSize(&astro), astroKnob, sizeof(astroKnob));
	} else if (machine == MACHINE_S2) {
		s2SaveState(&s2, data);
	} else if (machine == MACHINE_VX) {
		vxSaveState(&vx, data);
	} else if (machine == MACHINE_SCV) {
		scvSaveState(&scv, data);
	} else if (machine == MACHINE_CV) {
		cvSaveState(&cv, data);
		memcpy((uint8_t*) data + cvStateSize(), cv.knobs, CV_KNOBS);
		((uint8_t*) data)[cvStateSize() + CV_KNOBS] = cv.slide;
		((uint8_t*) data)[cvStateSize() + CV_KNOBS + 1] = (uint8_t) (cvSlideHeld[0] | cvSlideHeld[1] << 1);
	} else if (machine == MACHINE_O2) {
		o2SaveState(&o2, data);
	} else {
		intvSave(&intv, data);
		intvMutedFrom(&intv);
	}
	oskSave((uint8_t*) data + machineStateSize());
	memcpy((uint8_t*) data + machineStateSize() + OSK_STATE_SIZE, chordHeld, CHORD_STATE_SIZE);
	return true;
}

static bool unserializeMachine(const void* data, size_t size);

bool retro_unserialize(const void* data, size_t size) {
	if (!loaded || !unserializeMachine(data, size)) {
		return false;
	}
	size_t const machineSize = machineStateSize();
	oskLoad(size > machineSize ? (const uint8_t*) data + machineSize : NULL, size > machineSize ? size - machineSize : 0);
	// (States made before this end with the keyboard's part)
	memset(chordHeld, 0, sizeof(chordHeld));
	if (size >= machineSize + OSK_STATE_SIZE + CHORD_STATE_SIZE) {
		memcpy(chordHeld, (const uint8_t*) data + machineSize + OSK_STATE_SIZE, CHORD_STATE_SIZE);
	}
	return true;
}

static bool unserializeMachine(const void* data, size_t size) {
	if (machine == MACHINE_AV) {
		if (!avLoadState(&av, data, size)) {
			return false;
		}
		memcpy(avMemory, av.m.cpu.ram, 0x40);
		memcpy(avMemory + 0x40, av.m.ram, 0x400);
		return true;
	}
	if (machine == MACHINE_ARC) {
		if (!arcLoadState(&arc, data, size)) {
			return false;
		}
		refreshArcMemory();
		return true;
	}
	if (machine == MACHINE_VC) {
		if (!vcLoadState(&vc, data, size)) {
			return false;
		}
		refreshVcMemory();
		return true;
	}
	if (machine == MACHINE_PV) {
		return pvLoadState(&pv, data, size);
	}
	if (machine == MACHINE_CHF) {
		return chfLoadState(&chf, data, size);
	}
	if (machine == MACHINE_ASTRO) {
		size_t const own = astroStateSize(&astro);
		if (size < own + sizeof(astroKnob) || !astroLoadState(&astro, data, own)) {
			return false;
		}
		memcpy(astroKnob, (const uint8_t*) data + own, sizeof(astroKnob));
		return true;
	}
	if (machine == MACHINE_S2) {
		return s2LoadState(&s2, data, size);
	}
	if (machine == MACHINE_VX) {
		return vxLoadState(&vx, data, size);
	}
	if (machine == MACHINE_SCV) {
		return scvLoadState(&scv, data, size);
	}
	if (machine == MACHINE_CV) {
		uint8_t const* const in = data;
		if (size < cvStateSize() + CV_KNOBS + 2 || !cvLoadState(&cv, in, cvStateSize())) {
			return false;
		}
		memcpy(cv.knobs, in + cvStateSize(), CV_KNOBS);
		uint8_t const slide = in[cvStateSize() + CV_KNOBS];
		cv.slide = slide >= 1 && slide <= 5 ? slide : 3;
		cvSlideHeld[0] = in[cvStateSize() + CV_KNOBS + 1] & 1;
		cvSlideHeld[1] = in[cvStateSize() + CV_KNOBS + 1] >> 1 & 1;
		return true;
	}
	if (machine == MACHINE_O2) {
		if (!o2LoadState(&o2, data, size)) {
			return false;
		}
		refreshO2Memory();
		return true;
	}
	if (!intvLoadState(&intv, data, size)) {
		return false;
	}
	refreshAchievementMemory();
	return true;
}

// The memory rcheevos reads, by the regions it knows an Intellivision's by (it has no memory map)
void* retro_get_memory_data(unsigned id) {
	if (!loaded) {
		return NULL;
	}
	if (machine == MACHINE_AV) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? avMemory : NULL;
	}
	if (machine == MACHINE_ARC) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? arcMemory : NULL;
	}
	if (machine == MACHINE_VC) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? (vc.elektor ? elektorMemory : vcMemory) : NULL;
	}
	if (machine == MACHINE_PV) {
		// The 2K of RAM, as the Z80 sees it at $B800-$BFFF
		return id == RETRO_MEMORY_SYSTEM_RAM ? pv.m.ram : NULL;
	}
	if (machine == MACHINE_CHF) {
		// The F8's 64 bytes of scratchpad; the memory map gives achievements a cartridge's RAM too
		return id == RETRO_MEMORY_SYSTEM_RAM ? chf.m.cpu.r : NULL;
	}
	if (machine == MACHINE_ASTRO) {
		// The 4K of screen RAM at 4000, the console's only RAM, which the games keep their variables in too
		return id == RETRO_MEMORY_SYSTEM_RAM ? astro.m.ram : NULL;
	}
	if (machine == MACHINE_S2) {
		// The 512 bytes of RAM at 0800 (the picture's bit map among them), or the Visicom's 256 at 1000
		return id == RETRO_MEMORY_SYSTEM_RAM ? s2.m.ram : NULL;
	}
	if (machine == MACHINE_VX) {
		// The 1K of RAM at $C800, and a cartridge's EEPROM, the save file
		return id == RETRO_MEMORY_SYSTEM_RAM ? vx.m.ram : id == RETRO_MEMORY_SAVE_RAM && vx.eepromCart ? vx.m.eeprom : NULL;
	}
	if (machine == MACHINE_SCV) {
		// The CPU's 128 bytes; the memory map gives achievements the video RAM and a cartridge's RAM too. A
		// cartridge that keeps its RAM on batteries saves it.
		if (id == RETRO_MEMORY_SAVE_RAM) return scvBattery(&scv) ? scv.m.cartRam : NULL;
		return id == RETRO_MEMORY_SYSTEM_RAM ? scv.m.cpu.ram : id == RETRO_MEMORY_VIDEO_RAM ? scv.m.vram : NULL;
	}
	if (machine == MACHINE_CV) {
		// The chip's RAM, 32 words of 4 (a byte each, 7 bits used)
		return id == RETRO_MEMORY_SYSTEM_RAM ? cv.m.ram : NULL;
	}
	if (machine == MACHINE_O2) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? o2Memory : NULL;
	}
	if (id == RETRO_MEMORY_SAVE_RAM) {
		// The JLP board's flash, where a game saves, or the ECS's cassette
		return intv.flash ? (void*) intv.flash : (void*) intv.tape;
	}
	return id == RETRO_MEMORY_SYSTEM_RAM ? achievementMemory : id == RETRO_MEMORY_VIDEO_RAM ? achievementPadding : NULL;
}

size_t retro_get_memory_size(unsigned id) {
	if (!loaded) {
		return 0;
	}
	if (machine == MACHINE_AV) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(avMemory) : 0;
	}
	if (machine == MACHINE_ARC) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(arcMemory) : 0;
	}
	if (machine == MACHINE_VC) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? (vc.elektor ? sizeof(elektorMemory) : sizeof(vcMemory)) : 0;
	}
	if (machine == MACHINE_PV) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(pv.m.ram) : 0;
	}
	if (machine == MACHINE_CHF) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(chf.m.cpu.r) : 0;
	}
	if (machine == MACHINE_ASTRO) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(astro.m.ram) : 0;
	}
	if (machine == MACHINE_S2) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? s2.model == S2_VISICOM ? 0x100 : sizeof(s2.m.ram) : 0;
	}
	if (machine == MACHINE_VX) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(vx.m.ram) : id == RETRO_MEMORY_SAVE_RAM && vx.eepromCart ? sizeof(vx.m.eeprom) : 0;
	}
	if (machine == MACHINE_SCV) {
		if (id == RETRO_MEMORY_SAVE_RAM) return scvBattery(&scv) ? sizeof(scv.m.cartRam) : 0;
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(scv.m.cpu.ram) : id == RETRO_MEMORY_VIDEO_RAM ? sizeof(scv.m.vram) : 0;
	}
	if (machine == MACHINE_CV) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(cv.m.ram) : 0;
	}
	if (machine == MACHINE_O2) {
		return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(o2Memory) : 0;
	}
	if (id == RETRO_MEMORY_SAVE_RAM) {
		return intv.flash ? intv.flashSize : intv.tape ? INTV_TAPE_SIZE : 0;
	}
	return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(achievementMemory) : id == RETRO_MEMORY_VIDEO_RAM ? sizeof(achievementPadding) : 0;
}
