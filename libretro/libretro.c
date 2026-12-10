/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "options.h"
#include "intv/intv.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

// The libretro core: the Mattel Intellivision, with its two hand controllers on the pads. Each
// controller's disc is the D-pad (8 directions) or the left stick (all 16); its side buttons are B (the
// top ones), Y (lower left) and A (lower right); its keypad is Start (Enter), Select (Clear), L, R, L2
// and R2 (1 to 4) and the right stick, which points at the keys 1 to 9 as they're laid out, with R3 for
// 5 and L3 for 0 (X for 0 when the stick is off). The keyboard's number pad and its row of digits are the
// first controller's keypad too. A game that needs the ECS has it, with its ROM from the system folder:
// pads 3 and 4 are its hand controllers, and the keyboard is its keyboard (the number pad staying the
// first controller's keypad); or, for a game played on its music keyboard, that: the bottom row of
// letters (Z to /) and the row above for its black keys from one C, the top row of letters (Q to ]) and
// the digits from the C an octave up, Page Up and Page Down moving both an octave.

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;

static struct Intv intv;
static bool loaded;
static uint16_t colors[16];
// The 16 colours' low and high bytes, for looking 16 pixels up at once
static uint8_t colorLow[16], colorHigh[16];
static uint16_t video[INTV_WIDTH * INTV_HEIGHT];

// Controller 1 plays the right hand controller rather than the left; the right stick is the keypad
static bool swapControllers, keypadStick = true;

#define CHANNEL_VALUES { { "On", NULL }, { "Off", NULL }, { NULL, NULL } }

// Keys and values match saved configurations; labels are what the menu shows. The sections and their
// order are Arqulators' (docs/OPTIONS.md), the same in every arq emulator.
static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_clsc_intv_region", "Region", NULL,
		"NTSC: the American and Japanese consoles, 60 frames a second. PAL: the European ones, 50 a second, "
		"games a little slower and their music a little higher. Applies on Restart.",
		NULL, "system", { { "NTSC", NULL }, { "PAL", NULL }, { NULL, NULL } }, "NTSC" },
	{ "arq_clsc_intv_swap", "Swap Controllers", NULL,
		"Off: controller 1 is the left hand controller, as most games want. On: it's the right one, for the "
		"games played from there.",
		NULL, "input", { { "disabled", "Off" }, { "enabled", "On" }, { NULL, NULL } }, "disabled" },
	{ "arq_clsc_intv_keypad_stick", "Keypad on Right Stick", NULL,
		"On: the right stick points at the keypad's keys 1 to 9 as they're laid out, R3 is 5 and L3 is 0. "
		"Off: the stick does nothing, and X is 0.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_clsc_channel_selection", "Channel Selection", NULL,
		"Shows a switch below for each channel, to hear one or a few on their own for ripping music or a "
		"closer listen; Off plays everything. Only the sound changes, so netplay, run-ahead and states aren't "
		"affected.",
		NULL, "advanced", { { "Off", NULL }, { "On", NULL }, { NULL, NULL } }, "Off" },
	{ "arq_clsc_channel_intv_a", "Channel A", NULL, "The PSG's first channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_b", "Channel B", NULL, "The PSG's second channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ "arq_clsc_channel_intv_c", "Channel C", NULL, "The PSG's third channel.", NULL, "advanced", CHANNEL_VALUES, "On" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The console's region." },
	{ "input", "Input", "Which controller plays first, and the keypad." },
	{ "advanced", "Advanced", "Switches to mute sound channels, for ripping music." },
	{ NULL, NULL, NULL },
};

static struct retro_core_options_v2 options = { categories, optionDefinitions };

// The channel switches show under Channel Selection only
static bool showOptions(void) {
	bool const channels = optionIs(environ_cb, "arq_clsc_channel_selection", "On");
	for (const struct retro_core_option_v2_definition* d = optionDefinitions; d->key; d++) {
		bool const show = strncmp(d->key, "arq_clsc_channel_intv_", 22) || channels;
		struct retro_core_option_display display = { d->key, show };
		environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
	}
	return true;
}

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = false;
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

void retro_set_input_state(retro_input_state_t cb) {
	input_state_cb = cb;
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
	info->library_version = "1.0";
	// RetroArch unpacks archives itself, so achievements identify the game inside; a frontend that
	// hands over a whole archive still has it opened here
	info->library_name = "arqCLSC";
	info->valid_extensions = "int|bin|rom";
	info->need_fullpath = false;
	info->block_extract = false;
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry = (struct retro_game_geometry) { INTV_WIDTH, INTV_HEIGHT, INTV_WIDTH, INTV_HEIGHT, 4.0f / 3.0f };
	info->timing.fps = intv.pal ? INTV_PAL_FPS : INTV_FPS;
	info->timing.sample_rate = intv.pal ? INTV_PAL_SOUND_RATE : INTV_SOUND_RATE;
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
	(void) port;
	(void) device;
}

void retro_reset(void) {
	if (loaded) {
		intvReset(&intv);
	}
}

// What each button does, for the frontend's menus: the same on both ports
static void giveDescriptors(void) {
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
	static struct retro_input_descriptor descriptors[4 * 20 + 1];
	unsigned count = 0;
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
	descriptors[count] = (struct retro_input_descriptor) { 0, 0, 0, 0, NULL };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void*) descriptors);
}

static void readOptions(void) {
	swapControllers = optionIs(environ_cb, "arq_clsc_intv_swap", "enabled");
	bool const stick = !optionIs(environ_cb, "arq_clsc_intv_keypad_stick", "disabled");
	if (stick != keypadStick) {
		keypadStick = stick;
		giveDescriptors();
	}
	static const char* const channels[3] = { "a", "b", "c" };
	bool const selecting = optionIs(environ_cb, "arq_clsc_channel_selection", "On");
	uint8_t muted = 0;
	for (int i = 0; i < 3; i++) {
		char key[40];
		snprintf(key, sizeof(key), "arq_clsc_channel_intv_%s", channels[i]);
		if (selecting && optionIs(environ_cb, key, "Off")) {
			muted |= (uint8_t) (1u << i);
		}
	}
	intv.muted = muted;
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
		size_t const keys = sizeof(numberPad) / sizeof(*numberPad) - (intv.ecs ? 10 : 0);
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

// The picture's colours (0 to 15) as RGB565: a table lookup of 16 pixels at a time, the colours' low
// bytes and high bytes looked up apart and interleaved (64-bit ARM's TBL, SSSE3's PSHUFB), else one at
// a time
#if defined(__aarch64__)
static void toRgb565(const uint8_t* in, uint16_t* out, size_t n) {
	uint8x16_t const low = vld1q_u8(colorLow), high = vld1q_u8(colorHigh);
	size_t i = 0;
	for (; i + 16 <= n; i += 16) {
		uint8x16_t const index = vld1q_u8(in + i);
		uint8x16x2_t const pixels = { { vqtbl1q_u8(low, index), vqtbl1q_u8(high, index) } };
		vst2q_u8((uint8_t*) (out + i), pixels);
	}
	for (; i < n; i++) {
		out[i] = colors[in[i]];
	}
}
#else
static void toRgb565Scalar(const uint8_t* in, uint16_t* out, size_t n) {
	for (size_t i = 0; i < n; i++) {
		out[i] = colors[in[i]];
	}
}
#if defined(__x86_64__) || defined(__i386__)
__attribute__((target("ssse3"))) static void toRgb565Ssse3(const uint8_t* in, uint16_t* out, size_t n) {
	__m128i const low = _mm_loadu_si128((const __m128i*) colorLow);
	__m128i const high = _mm_loadu_si128((const __m128i*) colorHigh);
	size_t i = 0;
	for (; i + 16 <= n; i += 16) {
		__m128i const index = _mm_loadu_si128((const __m128i*) (in + i));
		__m128i const l = _mm_shuffle_epi8(low, index), h = _mm_shuffle_epi8(high, index);
		_mm_storeu_si128((__m128i*) (out + i), _mm_unpacklo_epi8(l, h));
		_mm_storeu_si128((__m128i*) (out + i + 8), _mm_unpackhi_epi8(l, h));
	}
	toRgb565Scalar(in + i, out + i, n - i);
}

static void toRgb565(const uint8_t* in, uint16_t* out, size_t n) {
	static int ssse3 = -1;
	if (ssse3 < 0) {
		__builtin_cpu_init();
		ssse3 = __builtin_cpu_supports("ssse3");
	}
	(ssse3 ? toRgb565Ssse3 : toRgb565Scalar)(in, out, n);
}
#else
#define toRgb565 toRgb565Scalar
#endif
#endif

// The ECS's printer: what it prints goes on the end of a text file in the save folder, the game's name
// with " (printer).txt". A byte is kept once however often its frame runs (run-ahead, rewinding,
// netplay's replays), by its number among all the bytes printed.
static char printerPath[4096];
static uint32_t printedKept;

static void keepPrintout(void) {
	if (!intv.printoutLength || !printerPath[0]) {
		return;
	}
	uint32_t const first = intv.m.printed - (uint32_t) intv.printoutLength;
	if (intv.m.printed <= printedKept) {
		return;
	}
	FILE* f = fopen(printerPath, "ab");
	for (int i = 0; f && i < intv.printoutLength; i++) {
		if (first + (uint32_t) i >= printedKept) {
			fputc(intv.printout[i], f);
		}
	}
	if (f) {
		fclose(f);
	}
	printedKept = intv.m.printed;
}

static void choosePrinterPath(const char* game) {
	printerPath[0] = 0;
	printedKept = 0;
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

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		readOptions();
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
	intvRunFrame(&intv);
	keepPrintout();
	refreshAchievementMemory();
	if (intv.soundFrames) {
		audio_batch_cb(intv.sound, (size_t) intv.soundFrames);
	}
	int av = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &av) && !(av & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe) {
		video_cb(NULL, INTV_WIDTH, INTV_HEIGHT, INTV_WIDTH * sizeof(uint16_t));
		return;
	}
	toRgb565(intv.picture, video, INTV_WIDTH * INTV_HEIGHT);
	video_cb(video, INTV_WIDTH, INTV_HEIGHT, INTV_WIDTH * sizeof(uint16_t));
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

static bool unpack(const struct retro_game_info* game, const uint8_t** data, size_t* size) {
	free(unpacked);
	unpacked = NULL;
	free(unpackedCfg);
	unpackedCfg = NULL;
	unpackedCfgSize = 0;
	if (game->path && path_is_compressed_file(game->path)) {
		struct string_list* games = file_archive_get_file_list(game->path, "int|bin|rom");
		if (games && games->size) {
			size_t pick = 0;
			for (size_t i = games->size; i-- > 0;) {
				const char* const dot = strrchr(games->elems[i].data, '.');
				if (dot && !strcasecmp(dot, ".rom")) {
					pick = i;
				}
			}
			unpacked = archiveRead(game->path, games->elems[pick].data, size);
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
		if (hash && (size_t) (hash - game->path) < sizeof(archive) && path_is_compressed_file(archive)) {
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

// A BIOS from the system folder, wanted bytes long: by FreeIntv's and MAME's name, loose, or in MAME's
// intv.zip under the name it has there; or by No-Intro's, loose or in its own .zip. NULL without it.
static uint8_t* bios(const char* loose, const char* inZip, const char* noIntro, size_t wanted) {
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
				snprintf(path, sizeof(path), "%s/intv.zip", system);
			} else {
				snprintf(path, sizeof(path), "%s/%.*s.zip", system, (int) (strlen(noIntro) - 4), noIntro);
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

// The ECS's ROM: as jzIntv names it, or No-Intro, or the three pieces of MAME's intv.zip
static uint8_t* ecsRom(void) {
	uint8_t* ecs = bios("ecs.bin", NULL, "[BIOS] Entertainment Computer System EXEC-BASIC (USA, Europe).bin", INTV_ECS_SIZE);
	const char* system = NULL;
	if (ecs || !environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) || !system) {
		return ecs;
	}
	char path[4096];
	snprintf(path, sizeof(path), "%s/intv.zip", system);
	static const char* const pieces[] = { "ecs_rom.20", "ecs_rom.70", "ecs_rom.e0" };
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
	return ecs;
}

bool retro_load_game(const struct retro_game_info* game) {
	loaded = false;
	if (!game || (!game->data && !game->path)) {
		return false;
	}
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_RGB565;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	uint8_t* exec = bios("exec.bin", "exec.bin", "[BIOS] Intellivision Executive ROM (World).bin", INTV_EXEC_SIZE);
	uint8_t* grom = bios("grom.bin", "ro-3-9503-003.u21", "[BIOS] Intellivision Graphic ROM (World).bin", INTV_GROM_SIZE);
	if (!exec || !grom) {
		free(exec);
		free(grom);
		struct retro_message message = { "arqCLSC: the Intellivision needs its EXEC and GROM in the system folder: exec.bin and "
			"grom.bin, intv.zip, or No-Intro's [BIOS] Intellivision Executive ROM and Graphic ROM", 480 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	const uint8_t* data = NULL;
	size_t size = 0;
	struct IntvLayout layout;
	uint8_t* rom = NULL;
	size_t romSize = 0;
	uint8_t* ecs = NULL;
	bool ok = unpack(game, &data, &size);
	ok = ok && ((unpackedCfg && intvLayoutFromCfg(data, size, unpackedCfg, unpackedCfgSize, &layout, &rom, &romSize)) ||
		intvLayoutFor(data, size, &layout, &rom, &romSize));
	if (ok && layout.ecs) {
		ecs = ecsRom();
		if (!ecs) {
			struct retro_message message = { "arqCLSC: this game needs the ECS's ROM in the system folder: ecs.bin, the pieces "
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
	// The region's read here, as the console's timing can't change while it runs
	intv.pal = optionIs(environ_cb, "arq_clsc_intv_region", "PAL");
	ok = ok && intvLoad(&intv, exec, grom, rom, romSize, &layout, ecs, voice);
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
		struct retro_message message = { "arqCLSC: this Intellivision game couldn't be loaded", 360 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
		return false;
	}
	for (int i = 0; i < 16; i++) {
		uint32_t const c = intvColor(i);
		colors[i] = (uint16_t) ((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F));
		colorLow[i] = (uint8_t) colors[i];
		colorHigh[i] = (uint8_t) (colors[i] >> 8);
	}
	loaded = true;
	choosePrinterPath(game->path);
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
	if (loaded) {
		intvUnload(&intv);
		loaded = false;
	}
}

unsigned retro_get_region(void) {
	return intv.pal ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

size_t retro_serialize_size(void) {
	return loaded ? intvStateSize(&intv) : 0;
}

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < intvStateSize(&intv)) {
		return false;
	}
	intvSave(&intv, data);
	return true;
}

bool retro_unserialize(const void* data, size_t size) {
	if (!loaded || !intvLoadState(&intv, data, size)) {
		return false;
	}
	refreshAchievementMemory();
	return true;
}

void retro_cheat_reset(void) {
}

void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index;
	(void) enabled;
	(void) code;
}

// The memory rcheevos reads, by the regions it knows an Intellivision's by (it has no memory map)
void* retro_get_memory_data(unsigned id) {
	if (!loaded) {
		return NULL;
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
	if (id == RETRO_MEMORY_SAVE_RAM) {
		return intv.flash ? intv.flashSize : intv.tape ? INTV_TAPE_SIZE : 0;
	}
	return id == RETRO_MEMORY_SYSTEM_RAM ? sizeof(achievementMemory) : id == RETRO_MEMORY_VIDEO_RAM ? sizeof(achievementPadding) : 0;
}
