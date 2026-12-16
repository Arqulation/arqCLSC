/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "astrocade.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The machine running, for the Z80's bus
static struct Astro* astro;

// The cartridges MAME 0.289's software list has (CRC-32s), but for those that need more than the console
// and a RAM expansion (a second cartridge swapped in, the burn-in tester's board or the switches of the
// 7-ROM cartridge), the dumps that don't run (a bad dump of 8K, a prototype put together from a
// printout, a prototype that's only the first 2K of its game, a BASIC's prototype of 4K, and two
// prototypes of one game that crash as their game starts, returning through a stack they never pushed:
// CRCs 20755476 and face3b05) and the four tools (the system monitor, the machine language manager, the
// sound tool and the hardware tests): the games, the BASICs that need nothing more, the music and the
// demonstrations. Those needing a RAM expansion are in boardRoms. The No-Intro set's are the same dumps
// (but for two bad ones and a few of its own).
static const uint32_t knownRoms[] = {
	0x007E70D5, 0x00B6FE88, 0x0709B022, 0x0B5298BC, 0x0BAC683F, 0x0FC97852, 0x1395B130, 0x1447F854,
	0x14E93A41, 0x14F36ABA, 0x15B1AFEA, 0x16326F8C, 0x16B77B44, 0x17363546, 0x18A2EB1E, 0x1EDEAE0E,
	0x1F8BC8BA, 0x2227F488, 0x2521A6EC, 0x274766CD, 0x286D4DD4, 0x28F9E502, 0x2A77B3FB, 0x2CC8CC3C,
	0x2CF68F93, 0x2D9D9EB0, 0x2FF0FBEF, 0x36A3D077, 0x37670F78, 0x3883484A, 0x3E9F4F0D, 0x3F431613,
	0x49ED3563, 0x4A229478, 0x4F372019, 0x4F5E93D5, 0x519CC707, 0x52964C1F, 0x53F75720, 0x565A644C,
	0x56D28B62, 0x5B946526, 0x5BE548CC, 0x5CB41426, 0x70514687, 0x72DD4512, 0x752D13FD, 0x757BAB8F,
	0x77BED6BA, 0x784B256A, 0x78D45A11, 0x79FE386B, 0x7B1B206A, 0x7B360D3F, 0x7B3B7B70, 0x7C2858DD,
	0x7D30312A, 0x7DE08D9A, 0x8612CC7A, 0x869B692E, 0x8A6ADBFE, 0x90E276AA, 0x9234DDF6, 0x960B6F86,
	0x994661A1, 0xA021735E, 0xA1C7E129, 0xA33CED19, 0xA4EDBA84, 0xA542F4B2, 0xA76828D0, 0xAF649678,
	0xB242EF84, 0xBA558EB7, 0xBAF0019D, 0xBF864C44, 0xC1FAF1BF, 0xCA3A67DD, 0xCC97A150, 0xCD57C485,
	0xCFF3A6CC, 0xD15CE025, 0xD54A74C8, 0xD75E9672, 0xDF6B2304, 0xE1C30EDE, 0xE3D723A0, 0xE4726657,
	0xE4D285E5, 0xF400E5D4, 0xF74385EE, 0xFC4BD27C, 0xFC6F4F7B, 0xFC8998A9, 0xFD633CA9, 0xFE6182B3,
};
// The cartridges that need an expansion board, and the board each gets when the front end leaves it to
// the core: the Blue RAM's BASICs (the 32K Blue RAM, with its I/O chip for their tapes), the VIPER's
// BASIC (the VIPER System 1) and the two that call the BIOS before they set their stack pointer (the
// call's return address goes where the Z80's stack pointer starts, FFFF, which the R&L board fills). The
// Blue RAM's utility (CRC 004ee140) drives something on the INS8154's port A that isn't known, and
// doesn't start (MAME's list marks it unsupported).
static const struct {
	uint32_t crc;
	uint8_t board;
} boardRoms[] = {
	{ 0x50112E64, ASTRO_EXP_BLUE_32K }, { 0x4DA03DFE, ASTRO_EXP_BLUE_32K },
	{ 0x770143C5, ASTRO_EXP_VIPER }, { 0x4CD1EE10, ASTRO_EXP_VIPER },
	{ 0xBC2B6FE3, ASTRO_EXP_RL64 }, { 0x88F56C4E, ASTRO_EXP_RL64 },
};
// The BASIC cartridges with a tape interface: the later one's in the cartridge (2000 baud), the first
// one's in a box of its own (300 baud), which the VIPER's BASIC (and its prototype) loads through too
enum {
	CRC_BASIC_2000 = 0x70514687, CRC_BASIC_300 = 0x90E276AA, CRC_VIPER_BASIC = 0x770143C5,
	CRC_VIPER_BASIC_PROTO = 0x4CD1EE10
};
// Each expansion board's RAM (bytes): none, the Blue RAMs, the VIPER, the Lil' WHITE RAM, the R&L board
static const uint32_t boardRam[ASTRO_EXP_COUNT] = { 0, 0x1000, 0x4000, 0x8000, 0x4000, 0x8000, 0xB000 };
_Static_assert(sizeof(struct AstroExtra) == offsetof(struct AstroExtra, pad) + 1 && sizeof(struct AstroExtra) % 8 == 0,
	"AstroExtra is saved as it is: no padding");
static const char stateMagic[8] = { 'A', 'R', 'Q', 'A', 'S', 'T', 'R', '1' };

// The palette, by a colour register's value: its top five bits pick one of 32 colours, its low three the
// intensity. The handbook says only that much (the Data chip turns the register into the luminance and
// two colour difference voltages). These are MAME's colours, worked out from its description of them:
// colour 0 grey, the other 31 spaced evenly round the colour difference circle (R-Y 0.75 sin, B-Y 1.15
// cos of the colour's angle), the intensity a luminance of 2/15 a step from 0, made RGB with the NTSC
// weights.
const uint32_t astroPalette[ASTRO_COLORS] = {
	0x000000, 0x222122, 0x444344, 0x666666, 0x888788, 0xAAAAAA, 0xCCCCCC, 0xEEEEEE,
	0x2500FF, 0x4700FF, 0x6900FF, 0x8B1BFF, 0xAD3DFF, 0xCF5FFF, 0xF181FF, 0xFFA3FF,
	0x4900FF, 0x6B00FF, 0x8D00FF, 0xAF0CFF, 0xD12EFF, 0xF350FF, 0xFF72FF, 0xFF94FF,
	0x6A00F3, 0x8C00FF, 0xAE00FF, 0xD000FF, 0xF222FF, 0xFF44FF, 0xFF66FF, 0xFF88FF,
	0x8700CF, 0xA900F1, 0xCB00FF, 0xED00FF, 0xFF1AFF, 0xFF3CFF, 0xFF5EFF, 0xFF80FF,
	0x9F00A2, 0xC100C4, 0xE300E6, 0xFF00FF, 0xFF17FF, 0xFF39FF, 0xFF5BFF, 0xFF7DFF,
	0xB00070, 0xD20092, 0xF400B4, 0xFF00D6, 0xFF18F8, 0xFF3AFF, 0xFF5CFF, 0xFF7EFF,
	0xBB0039, 0xDD005B, 0xFF007D, 0xFF009F, 0xFF1DC1, 0xFF3FE3, 0xFF61FF, 0xFF83FF,
	0xBF0000, 0xE10022, 0xFF0044, 0xFF0466, 0xFF2688, 0xFF48AA, 0xFF6ACC, 0xFF8CEE,
	0xBB0000, 0xDD0000, 0xFF000A, 0xFF112C, 0xFF334E, 0xFF5570, 0xFF7792, 0xFF99B4,
	0xB00000, 0xD20000, 0xF40000, 0xFF2100, 0xFF4317, 0xFF6539, 0xFF875B, 0xFFA97D,
	0x9F0000, 0xC10000, 0xE31200, 0xFF3400, 0xFF5600, 0xFF7807, 0xFF9A29, 0xFFBC4B,
	0x870000, 0xA90500, 0xCB2700, 0xED4900, 0xFF6B00, 0xFF8D00, 0xFFAF00, 0xFFD11E,
	0x6A0000, 0x8C1B00, 0xAE3D00, 0xD05F00, 0xF28100, 0xFFA300, 0xFFC500, 0xFFE700,
	0x490F00, 0x6B3100, 0x8D5300, 0xAF7500, 0xD19700, 0xF3B900, 0xFFDB00, 0xFFFD00,
	0x252400, 0x474600, 0x696800, 0x8B8A00, 0xADAC00, 0xCFCE00, 0xF1F000, 0xFFFF00,
	0x003800, 0x225A00, 0x447C00, 0x669E00, 0x88C000, 0xAAE200, 0xCCFF00, 0xEEFF00,
	0x004A00, 0x006C00, 0x1E8E00, 0x40B000, 0x62D200, 0x84F400, 0xA6FF00, 0xC8FF00,
	0x005900, 0x007B00, 0x009D00, 0x1CBF00, 0x3EE100, 0x60FF00, 0x82FF00, 0xA4FF00,
	0x006500, 0x008700, 0x00A900, 0x00CB00, 0x1DED00, 0x3FFF00, 0x61FF00, 0x83FF00,
	0x006D00, 0x008F00, 0x00B100, 0x00D300, 0x00F500, 0x22FF00, 0x44FF00, 0x66FF1E,
	0x007000, 0x009200, 0x00B400, 0x00D600, 0x00F800, 0x0AFF07, 0x2CFF29, 0x4EFF4B,
	0x006F00, 0x009100, 0x00B300, 0x00D500, 0x00F717, 0x00FF39, 0x1BFF5B, 0x3DFF7D,
	0x006A00, 0x008C00, 0x00AE0A, 0x00D02C, 0x00F24E, 0x00FF70, 0x10FF92, 0x32FFB4,
	0x006100, 0x008322, 0x00A544, 0x00C766, 0x00E988, 0x00FFAA, 0x0CFFCC, 0x2EFFEE,
	0x005439, 0x00765B, 0x00987D, 0x00BA9F, 0x00DCC1, 0x00FEE3, 0x10FFFF, 0x32FFFF,
	0x004470, 0x006692, 0x0088B4, 0x00AAD6, 0x00CCF8, 0x00EEFF, 0x1BFFFF, 0x3DFFFF,
	0x0031A2, 0x0053C4, 0x0075E6, 0x0097FF, 0x00B9FF, 0x0ADBFF, 0x2CFDFF, 0x4EFFFF,
	0x001CCF, 0x003EF1, 0x0060FF, 0x0082FF, 0x00A4FF, 0x22C6FF, 0x44E8FF, 0x66FFFF,
	0x0006F3, 0x0028FF, 0x004AFF, 0x006CFF, 0x1D8EFF, 0x3FB0FF, 0x61D2FF, 0x83F4FF,
	0x0000FF, 0x0012FF, 0x0034FF, 0x1C56FF, 0x3E78FF, 0x609AFF, 0x82BCFF, 0xA4DEFF,
	0x0000FF, 0x0000FF, 0x1E1FFF, 0x4041FF, 0x6263FF, 0x8485FF, 0xA6A7FF, 0xC8C9FF,
};

// The magic register's bits (output port C): the shift (0-3 pixels right), rotate, expand, OR, XOR and
// flop
enum { MAGIC_SHIFT = 0x03, MAGIC_ROTATE = 0x04, MAGIC_EXPAND = 0x08, MAGIC_OR = 0x10, MAGIC_XOR = 0x20, MAGIC_FLOP = 0x40 };
// The interrupt control's bits (output port E): the light pen's mode and enable, the screen's mode and
// enable (mode 1 offers an interrupt for one instruction only, mode 0 holds it until it's taken)
enum { INT_PEN_MODE = 0x01, INT_PEN = 0x02, INT_SCREEN_MODE = 0x04, INT_SCREEN = 0x08, INT_PEN_ANY = 0x10 };
enum { IRQ_SCREEN = 1, IRQ_PEN = 2 };
// The screen RAM's lines are the television's in pairs, the first 204 of the frame; each line's 40 bytes
// are fetched (one every two cycles) from cycle 26 of the line, as its pixels are shown. Where in the
// line is a choice (the handbook doesn't say): a little after the horizontal blanking's 19 cycles, with
// the RAM's 80 cycles centred in what's left.
enum { ACTIVE_LINES = 2 * ASTRO_HEIGHT, LINE_BYTES = ASTRO_WIDTH / 4, FIELD = 26, FETCH_CYCLES = 2 * LINE_BYTES };
// The light pen's horizontal feedback is its pixel plus 8
enum { PEN_PIXEL = 8 };
// The I/O chip's noise and vibrato clock: every 64 cycles
enum { NOISE_CYCLES = 64 };
// The output's scale (the four volumes' sum is at most 60) and the high-pass filter taking out its
// constant part (a pole of 4087/4096, 11 Hz at two samples a line)
enum { SOUND_SCALE = 512, FILTER_POLE = 4087 };

static bool inList(const uint32_t* list, size_t n, uint32_t crc) {
	for (size_t i = 0; i < n; i++) {
		if (list[i] == crc) return true;
	}
	return false;
}

double astroFps(const struct Astro* o) {
	(void) o;
	return ASTRO_CRYSTAL / 2.0 / (455.0 * ASTRO_LINES);
}

double astroSoundHz(const struct Astro* o) {
	(void) o;
	return ASTRO_CRYSTAL / 2.0 / 455.0 * ASTRO_SOUND_PER_LINE;
}

bool astroKnows(const uint8_t* rom, size_t size) {
	if (!size || size > 0x2000) return false;
	return inList(knownRoms, sizeof knownRoms / sizeof *knownRoms, (uint32_t) crc32(0, rom, (uInt) size))
		|| astroWantsBoard(rom, size) != ASTRO_EXP_NONE;
}

uint8_t astroWantsBoard(const uint8_t* rom, size_t size) {
	if (!size || size > 0x2000) return ASTRO_EXP_NONE;
	uint32_t const crc = (uint32_t) crc32(0, rom, (uInt) size);
	for (size_t i = 0; i < sizeof boardRoms / sizeof *boardRoms; i++) {
		if (boardRoms[i].crc == crc) return boardRoms[i].board;
	}
	return ASTRO_EXP_NONE;
}

static bool blueRam(const struct Astro* o) {
	return o->board >= ASTRO_EXP_BLUE_4K && o->board <= ASTRO_EXP_BLUE_32K;
}

// The Z80's cycles since power
static uint64_t cycleNow(const struct AstroMachine* m) {
	return (uint64_t) m->frame * ASTRO_FRAME + (uint64_t) (m->clock < 0 ? 0 : m->clock);
}

// --- The tape

// A tape: as long as 20 minutes at its rate; a blank one's rate; a recorded level (of 127); the level
// the tape must pass to be read as high or low (it keeps the last between)
enum { TAPE_MINUTES = 20, BLANK_RATE = 44100, RECORDED = 100, TAPE_LEVEL = 16 };
// The Z80's cycles a second
#define CYCLES_PER_SECOND ((double) ASTRO_FRAME * ASTRO_CRYSTAL / 2.0 / (455.0 * ASTRO_LINES))

static uint16_t le16(const uint8_t* p) {
	return (uint16_t) (p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t* p) {
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

// Where the tape is at cycle `now` (its cycles since it went in): it runs from the interface's first use
// until ASTRO_TAPE_HOLD after its last
static uint64_t tapePlace(const struct AstroExtra* x, uint64_t now) {
	if (!x->motor) return x->tapeAt;
	uint64_t const stop = x->tapeUsed + ASTRO_TAPE_HOLD;
	uint64_t const end = now < stop ? now : stop;
	return x->tapeAt + (end > x->tapeSince ? end - x->tapeSince : 0);
}

static uint64_t tapeMost(const struct AstroTape* t) {
	return (uint64_t) TAPE_MINUTES * 60 * t->rate;
}

// The sample at a place on the tape (the longest tape's end for one past it)
static uint64_t tapeSample(const struct AstroTape* t, uint64_t place) {
	double const s = (double) place * t->rate / CYCLES_PER_SECOND;
	return s < (double) tapeMost(t) ? (uint64_t) s : tapeMost(t);
}

// The recording written up to sample `to` at the interface's output (the tape grows as it's recorded past
// its end, silent up to where the recording started, as long as the longest tape)
static void recordTo(struct Astro* o, uint64_t to) {
	struct AstroTape* const t = &o->tape;
	struct AstroExtra* const x = &o->x;
	if (to > tapeMost(t)) to = tapeMost(t);
	if (to <= x->recordedTo) return;
	if (to > t->capacity) {
		uint64_t more = (uint64_t) t->capacity * 2;
		if (more < to) more = to + t->rate;
		if (more > tapeMost(t)) more = tapeMost(t);
		int8_t* const grown = realloc(t->samples, (size_t) more);
		if (!grown) {
			x->recording = 0;
			return;
		}
		t->samples = grown;
		t->capacity = (uint32_t) more;
	}
	for (uint32_t i = t->length; i < x->recordedTo; i++) {
		t->samples[i] = 0;
	}
	int8_t const level = x->out ? RECORDED : -RECORDED;
	for (uint32_t i = x->recordedTo; i < to; i++) {
		t->samples[i] = level;
	}
	x->recordedTo = (uint32_t) to;
	if (to > t->length) t->length = (uint32_t) to;
	t->changed = true;
}

// The recorder stops, ASTRO_TAPE_HOLD after the interface's last use (a recording written to there)
static void tapeStop(struct Astro* o) {
	struct AstroExtra* const x = &o->x;
	uint64_t const place = tapePlace(x, x->tapeUsed + ASTRO_TAPE_HOLD);
	if (x->recording) recordTo(o, tapeSample(&o->tape, place));
	x->tapeAt = place;
	x->motor = 0;
	x->recording = 0;
}

// The interface used at cycle `now`: the recorder runs on, or starts
static void tapeUse(struct Astro* o, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	if (x->motor && now > x->tapeUsed + ASTRO_TAPE_HOLD) tapeStop(o);
	if (!x->motor) {
		x->motor = 1;
		x->tapeSince = now;
		x->decodedTo = (uint32_t) tapeSample(&o->tape, x->tapeAt);
		x->period = 0;
		x->cycles = 0;
	}
	x->tapeUsed = now;
}

// The interface's output to the recorder: it records from its first change (with a tape in)
static void tapeOut(struct Astro* o, uint8_t level, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	tapeUse(o, now);
	if (level == x->out) return;
	uint64_t const at = tapeSample(&o->tape, tapePlace(x, now));
	if (x->recording) {
		recordTo(o, at);
	} else if (o->tape.rate) {
		x->recording = 1;
		x->recordedTo = (uint32_t) at;
	}
	x->out = level;
}

// The recorder's output: the tape's level (what's being recorded while it records)
static uint8_t tapeIn(struct Astro* o, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	tapeUse(o, now);
	if (x->recording) return x->out;
	uint64_t const s = tapeSample(&o->tape, tapePlace(x, now));
	int const v = s < o->tape.length ? o->tape.samples[s] : 0;
	if (v > TAPE_LEVEL) {
		x->in = 1;
	} else if (v < -TAPE_LEVEL) {
		x->in = 0;
	}
	return x->in;
}

bool astroTapeInsert(struct Astro* o, const uint8_t* wav, size_t size) {
	struct AstroTape tape = { NULL, 0, 0, BLANK_RATE, false };
	if (wav) {
		// RIFF WAVE: its fmt chunk (PCM, or the extensible form of it; 8 or 16 bits) and its data
		if (size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) return false;
		unsigned format = 0, channels = 0, bits = 0;
		uint32_t rate = 0;
		const uint8_t* data = NULL;
		size_t dataSize = 0;
		for (size_t at = 12; at + 8 <= size;) {
			uint32_t const length = le32(wav + at + 4);
			size_t const room = size - at - 8 < length ? size - at - 8 : length;
			if (!memcmp(wav + at, "fmt ", 4) && room >= 16) {
				format = le16(wav + at + 8);
				channels = le16(wav + at + 10);
				rate = le32(wav + at + 12);
				bits = le16(wav + at + 22);
				if (format == 0xFFFE && room >= 26) format = le16(wav + at + 32);
			} else if (!memcmp(wav + at, "data", 4)) {
				data = wav + at + 8;
				dataSize = room;
			}
			at += 8 + room + (room & 1);
			if (room < length) break;
		}
		if (format != 1 || !channels || (bits != 8 && bits != 16) || rate < 8000 || rate > 192000 || !data) return false;
		size_t const frames = dataSize / (channels * (bits / 8));
		uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * rate;
		tape.length = (uint32_t) (frames < most ? frames : most);
		tape.capacity = tape.length;
		tape.rate = rate;
		tape.samples = malloc(tape.length ? tape.length : 1);
		if (!tape.samples) return false;
		// The first channel, centred on its mean and scaled so that its furthest reach is 127 (a nearly
		// silent tape as it is)
		int64_t sum = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const q = data + (size_t) i * channels * (bits / 8);
			sum += bits == 8 ? (q[0] - 128) * 256 : (int16_t) le16(q);
		}
		int32_t const mean = tape.length ? (int32_t) (sum / tape.length) : 0;
		int32_t reach = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const q = data + (size_t) i * channels * (bits / 8);
			int32_t const v = (bits == 8 ? (q[0] - 128) * 256 : (int16_t) le16(q)) - mean;
			reach = v > reach ? v : -v > reach ? -v : reach;
		}
		reach = reach < 1024 ? 32768 : reach;
		for (uint32_t i = 0; i < tape.length; i++) {
			const uint8_t* const q = data + (size_t) i * channels * (bits / 8);
			int32_t const v = ((bits == 8 ? (q[0] - 128) * 256 : (int16_t) le16(q)) - mean) * 127 / reach;
			tape.samples[i] = (int8_t) (v > 127 ? 127 : v < -127 ? -127 : v);
		}
	}
	astroTapeEject(o);
	o->tape = tape;
	// Rewound and stopped
	struct AstroExtra* const x = &o->x;
	x->tapeAt = x->tapeSince = x->tapeUsed = 0;
	x->recordedTo = x->decodedTo = 0;
	x->motor = x->recording = 0;
	return true;
}

void astroTapeEject(struct Astro* o) {
	free(o->tape.samples);
	memset(&o->tape, 0, sizeof o->tape);
	o->x.recording = 0;
}

uint8_t* astroTapeWav(const struct Astro* o, size_t* size) {
	const struct AstroTape* const t = &o->tape;
	*size = 44 + (size_t) t->length + (t->length & 1);
	uint8_t* const wav = malloc(*size);
	if (!wav) return NULL;
	// 8-bit mono PCM at the tape's rate: the RIFF header, the fmt chunk (PCM, 1 channel, the rate, the
	// bytes a second, 1 byte a frame of 8 bits), the data chunk
	uint32_t const rate = t->rate ? t->rate : BLANK_RATE;
	struct {
		size_t at;
		uint32_t value;
	} const fields[] = {
		{ 4, (uint32_t) (*size - 8) }, { 16, 16 }, { 20, 1 | 1 << 16 }, { 24, rate }, { 28, rate }, { 32, 1 | 8 << 16 },
		{ 40, t->length },
	};
	memcpy(wav, "RIFF", 4);
	memcpy(wav + 8, "WAVEfmt ", 8);
	memcpy(wav + 36, "data", 4);
	for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
		for (int b = 0; b < 4; b++) {
			wav[fields[i].at + (size_t) b] = (uint8_t) (fields[i].value >> (b * 8));
		}
	}
	for (uint32_t i = 0; i < t->length; i++) {
		wav[44 + i] = (uint8_t) (t->samples[i] + 128);
	}
	if (t->length & 1) wav[44 + t->length] = 0x80;
	return wav;
}

bool astroTapeRunning(const struct Astro* o) {
	return o->x.motor != 0;
}

// --- The sound

// Where sample n of the frame ends: two a line, the first after 56 of its cycles, the second at its end
static int32_t sampleEnd(int32_t n) {
	return (n >> 1) * ASTRO_LINE + ((n & 1) ? ASTRO_LINE : ASTRO_LINE / 2);
}

// The output: the three tones at their volumes, and the noise at its own if its AM is on
static int32_t soundLevel(const struct AstroMachine* m) {
	int32_t level = 0;
	if (m->tone[0]) level += m->sound[6] & 0x0F;
	if (m->tone[1]) level += m->sound[6] >> 4;
	if (m->tone[2]) level += m->sound[5] & 0x0F;
	if ((m->sound[5] & 0x20) && (m->noise & 0x4000)) level += m->sound[7] >> 4;
	return level;
}

static uint8_t reverse8(unsigned v) {
	v = (v & 0xF0) >> 4 | (v & 0x0F) << 4;
	v = (v & 0xCC) >> 2 | (v & 0x33) << 2;
	v = (v & 0xAA) >> 1 | (v & 0x55) << 1;
	return (uint8_t) v;
}

// The master oscillator's pulse: it starts its next period, the master oscillator register (port 10H)
// plus the modulation (8 bits) and one, the modulation from the vibrato (0, or the vibrato's depth while
// its square wave is low) or the noise (its shift register's bits 14-7, ANDed with the noise volume
// register); and the tone generators count it, each changing its output every N + 1 pulses
static void masterPulse(struct AstroMachine* m) {
	unsigned modulation;
	if (m->sound[5] & 0x10) {
		modulation = reverse8((unsigned) m->noise >> 7) & m->sound[7];
	} else {
		bool const high = (m->vibrato >> (m->sound[4] >> 6)) & 0x200;
		modulation = high ? 0 : m->sound[4] & 0x3Fu;
	}
	m->masterLeft = (int32_t) ((m->sound[0] + modulation) & 0xFF) + 1;
	for (int i = 0; i < 3; i++) {
		if (--m->toneLeft[i] == 0) {
			m->tone[i] ^= 1;
			m->toneLeft[i] = (uint16_t) (m->sound[1 + i] + 1);
		}
	}
}

// A sample finished: the output's mean over it, less its constant part
static void putSample(struct Astro* o, int32_t cycles) {
	struct AstroMachine* const m = &o->m;
	int32_t const in = m->sum * SOUND_SCALE / cycles;
	m->filterOut = (int32_t) ((int64_t) m->filterOut * FILTER_POLE / 4096) + in - m->filterIn;
	m->filterIn = in;
	m->sum = 0;
	if (o->soundFrames >= ASTRO_SOUND_MAX) return;
	int32_t const s = m->filterOut;
	int16_t const v = (int16_t) (s > INT16_MAX ? INT16_MAX : s < INT16_MIN ? INT16_MIN : s);
	o->samples[o->soundFrames * 2] = o->samples[o->soundFrames * 2 + 1] = v;
	o->soundFrames++;
}

// The I/O chip's sound up to cycle `to`, from one change to the next: the master oscillator's pulses, the
// noise's clock and the samples' ends
static void runSound(struct Astro* o, int32_t to) {
	struct AstroMachine* const m = &o->m;
	while (m->soundAt < to) {
		int32_t const end = sampleEnd(m->sample);
		int32_t step = to - m->soundAt;
		if (end - m->soundAt < step) step = end - m->soundAt;
		if (m->masterLeft < step) step = m->masterLeft;
		if (m->noiseLeft < step) step = m->noiseLeft;
		m->sum += soundLevel(m) * step;
		m->soundAt += step;
		m->masterLeft -= step;
		m->noiseLeft -= step;
		if (!m->noiseLeft) {
			// The noise: a 15-bit shift register taking the XNOR of its top two bits; the vibrato's
			// counter counts the same clock
			unsigned const bit = ~((unsigned) m->noise >> 14 ^ (unsigned) m->noise >> 13) & 1;
			m->noise = (uint16_t) ((m->noise << 1 | bit) & 0x7FFF);
			m->vibrato = (uint16_t) ((m->vibrato + 1) & 0x1FFF);
			m->noiseLeft = NOISE_CYCLES;
		}
		if (!m->masterLeft) masterPulse(m);
		if (m->soundAt == end) {
			putSample(o, end - (m->sample ? sampleEnd(m->sample - 1) : 0));
			m->sample++;
		}
	}
}

// --- The bus

// The waits the Address chip adds to a RAM access (read, write or opcode fetch) at cycle `at` of the
// frame: one always (the microcycler is slow), and one more when the access meets one of the video's
// fetches (every other cycle of the 80 from FIELD, on the screen's lines)
static void ramWait(struct AstroMachine* m, int32_t at) {
	m->clock++;
	if (at < 0 || at >= ACTIVE_LINES * ASTRO_LINE) return;
	int32_t const cycle = at % ASTRO_LINE - FIELD;
	if (cycle >= 0 && cycle < FETCH_CYCLES && !(cycle & 1)) m->clock++;
}

static void lightPen(struct Astro* o, int32_t line, int x);

// The cartridge past the bytes read straight: a bank-switched one's banks (the last always at 2000, the
// one picked at 3000; a read of one of the last 64 or 128 bytes picks the bank by its offset there, the
// byte read coming from the bank picked before), the 2000-baud BASIC's tape interface (a read of
// 3800-3BFF puts its output high, of 3C00-3FFF low, and gives the tape's level, inverted, in bit 0), and
// all ones past a cartridge's end
static uint8_t cartRead(struct Astro* o, uint32_t offset) {
	if (o->banks) {
		uint32_t const last = o->banks - 1;
		if (offset < 0x1000) return o->rom[last * 0x1000 + offset];
		uint8_t const v = o->rom[o->x.bank * 0x1000u + (offset & 0xFFF)];
		if (offset >= 0x2000 - o->banks) o->x.bank = (uint8_t) (offset & last);
		return v;
	}
	if (o->cartJack == ASTRO_JACK_CART && offset >= 0x1800) {
		uint64_t const now = cycleNow(&o->m);
		if (offset < 0x1C00) {
			tapeOut(o, 1, now);
			return 0xFF;
		}
		tapeOut(o, 0, now);
		return (uint8_t) !tapeIn(o, now);
	}
	return 0xFF;
}

// The expansion board's byte at an address of 5000-FFFF (NULL for none there), and whether its RAM
// protect switch covers it (the Blue RAM's INS8154's RAM, after the board's own, it doesn't)
static uint8_t* expByte(struct Astro* o, uint16_t a, bool* guarded) {
	*guarded = true;
	switch (o->board) {
	case ASTRO_EXP_BLUE_4K: case ASTRO_EXP_BLUE_16K: case ASTRO_EXP_BLUE_32K: {
		if (a < 0x6000) return NULL;
		uint32_t const offset = a - 0x6000u;
		if (offset < o->expSize) return &o->expRam[offset];
		if (offset - o->expSize < sizeof o->x.pioRam) {
			*guarded = false;
			return &o->x.pioRam[offset - o->expSize];
		}
		return NULL;
	}
	case ASTRO_EXP_VIPER: return a >= 0x6000 && a < 0xA000 ? &o->expRam[a - 0x6000u] : NULL;
	case ASTRO_EXP_WHITE: return &o->expRam[(a - 0x5000u) % 0x8000u];
	case ASTRO_EXP_RL64: return &o->expRam[a - 0x5000u];
	default: return NULL;
	}
}

static uint8_t expRead(struct Astro* o, uint16_t a) {
	bool guarded;
	uint8_t const* const p = expByte(o, a, &guarded);
	return p ? *p : 0xFF;
}

static void expWrite(struct Astro* o, uint16_t a, uint8_t v) {
	bool guarded;
	uint8_t* const p = expByte(o, a, &guarded);
	if (p && !(guarded && o->protect)) *p = v;
}

// The Blue RAM's INS8154 (I/O 80H-FFH, its register the port's low 7 bits): what's on a port's lines, its
// outputs where it drives them, else the inputs: port B's line 0 the tape's (with the recorder plugged
// in there), every other 0
static uint8_t pioPins(struct Astro* o, unsigned port) {
	struct AstroExtra* const x = &o->x;
	uint8_t const in = port == 1 && o->jack == ASTRO_JACK_BLUE ? tapeIn(o, cycleNow(&o->m)) : 0;
	return (uint8_t) ((in & ~x->pioDir[port]) | (x->pioOut[port] & x->pioDir[port]));
}

// Registers 00-1F read one line of a port (8 + the line for port B) in bit 7, 20 and 21 the ports; the
// others all ones
static uint8_t pioRead(struct Astro* o, unsigned r) {
	if (r < 0x20) return (uint8_t) ((pioPins(o, r >> 3 & 1) >> (r & 7) & 1) << 7);
	if (r < 0x22) return pioPins(o, r & 1);
	return 0xFF;
}

// Writes to 00-0F clear one line's output latch, to 10-1F set it; to 20 and 21 the ports' latches, 22 and
// 23 their directions, 24 the mode. Port B's line 0, driven, is the recorder's input.
static void pioWrite(struct Astro* o, unsigned r, uint8_t v) {
	struct AstroExtra* const x = &o->x;
	unsigned port;
	if (r < 0x20) {
		port = r >> 3 & 1;
		uint8_t const bit = (uint8_t) (1u << (r & 7));
		x->pioOut[port] = (uint8_t) ((r & 0x10) ? x->pioOut[port] | bit : x->pioOut[port] & ~bit);
	} else if (r < 0x22) {
		port = r & 1;
		x->pioOut[port] = v;
	} else if (r < 0x24) {
		port = r & 1;
		x->pioDir[port] = v;
	} else {
		if (r == 0x24) x->pioMode = v;
		return;
	}
	if (port == 1 && o->jack == ASTRO_JACK_BLUE) {
		if (x->pioDir[1] & 1) {
			tapeOut(o, x->pioOut[1] & 1, cycleNow(&o->m));
		} else {
			tapeUse(o, cycleNow(&o->m));
		}
	}
}

// The BIOS at 0000-1FFF, the cartridge at 2000-3FFF, the screen RAM at 4000-4FFF, and above the
// expansion board, if any (all ones where there's nothing). The opcode fetch's access is in its cycle's
// second clock, a read's in its first.
static uint8_t busRead(struct Astro* o, uint16_t a, int32_t back) {
	if (a < 0x2000) return o->bios[a];
	if (a < 0x4000) {
		uint32_t const offset = a - 0x2000u;
		return offset < o->romWindow ? o->rom[offset] : cartRead(o, offset);
	}
	if (a < 0x5000) {
		ramWait(&o->m, o->m.clock - back);
		return o->m.ram[a & 0xFFF];
	}
	return o->board ? expRead(o, a) : 0xFF;
}

// A write to magic memory (0000-0FFF): the byte is changed by the magic register's functions, in the
// handbook's order (expand, then rotate or shift, then flop, then OR or XOR), and written to the screen
// RAM at the same offset (4000-4FFF)
static void magicWrite(struct AstroMachine* m, uint16_t a, uint8_t v) {
	uint8_t const r = m->magic;
	unsigned d = v;
	if (r & MAGIC_EXPAND) {
		// The upper half of the byte while the flip-flop is 0, the lower while it's 1, a pixel each bit
		// (bit 3 the leftmost); the expand register's bits 0-1 the pixel for a 0, 2-3 for a 1
		unsigned const half = m->flip ? d & 0x0F : d >> 4;
		d = 0;
		for (int i = 3; i >= 0; i--) {
			d = d << 2 | (((half >> i & 1) ? (unsigned) m->expand >> 2 : m->expand) & 3u);
		}
	}
	// The flip-flop changes after every magic write
	m->flip ^= 1;
	uint8_t const previous = m->shifted;
	m->shifted = (uint8_t) d;
	if (r & MAGIC_ROTATE) {
		// The first four writes of each eight are taken; the next four write the 4 by 4 pixels they made
		// turned a quarter clockwise, a row each: the first the four bytes' leftmost pixels, the last
		// byte's leftmost on the left
		unsigned const n = m->rotateCount;
		m->rotateCount = (uint8_t) ((n + 1) & 7);
		if (n < 4) {
			m->rotate[n] = (uint8_t) d;
			return;
		}
		unsigned const s = 6 - 2 * (n - 4);
		d = (m->rotate[3] >> s & 3u) << 6 | (m->rotate[2] >> s & 3u) << 4 | (m->rotate[1] >> s & 3u) << 2
			| (m->rotate[0] >> s & 3u);
	} else {
		// Shifted right by 0-3 pixels, the last byte's rightmost pixels coming in on the left (zeros
		// after a write to the magic register)
		unsigned const s = 2u * (r & MAGIC_SHIFT);
		if (s) d = (d >> s | (unsigned) previous << (8 - s)) & 0xFF;
	}
	if (r & MAGIC_FLOP) {
		// Mirrored: pixels 0 and 3 swapped, and 1 and 2
		d = (d >> 6 | (d >> 2 & 0x0C) | (d << 2 & 0x30) | d << 6) & 0xFF;
	}
	uint8_t* const p = &m->ram[a & 0xFFF];
	if (r & (MAGIC_OR | MAGIC_XOR)) {
		// The intercepts: a pixel written that isn't 0 where the RAM's isn't 0 either. Bits 4-7 are this
		// write's, bits 0-3 every write's since port 8 was last read; bit 0 and 4 the leftmost pixel.
		unsigned hits = 0;
		for (int i = 0; i < 4; i++) {
			if ((*p >> (2 * i) & 3) && (d >> (2 * i) & 3)) hits |= 8u >> i;
		}
		m->intercept = (uint8_t) ((m->intercept & 0x0F) | hits | hits << 4);
		d = (r & MAGIC_OR) ? d | *p : d ^ *p;
	}
	*p = (uint8_t) d;
}

static void busWrite(struct Astro* o, uint16_t a, uint8_t v) {
	struct AstroMachine* const m = &o->m;
	if (a < 0x1000) {
		ramWait(m, m->clock - 1);
		magicWrite(m, a, v);
	} else if (a >= 0x4000 && a < 0x5000) {
		ramWait(m, m->clock - 1);
		m->ram[a & 0xFFF] = v;
	} else if (a >= 0x5000 && o->board) {
		expWrite(o, a, v);
	}
}

// The Z80's input ports (A0-A7; A8-A15 aren't decoded): the intercepts, the light pen's feedback, the
// hand controllers' switches, the keypad's columns and the knobs. The I/O chip's switch ports take three
// waits (the switches' scan), every other port one.
static uint8_t portRead(struct Astro* o, uint16_t port) {
	struct AstroMachine* const m = &o->m;
	unsigned const p = port & 0xFF;
	m->clock += (p >= 0x10 && p <= 0x17) ? 3 : 1;
	switch (p) {
	case 0x08: {
		// Reading resets the intercepts since the last read (bits 0-3)
		uint8_t const v = m->intercept;
		m->intercept &= 0xF0;
		return v;
	}
	case 0x0E: return m->penLine;
	case 0x0F: return m->penPixel;
	case 0x12:
		// The 300-baud box in port 3: the last bit it took off the tape in bit 0
		if (o->jack == ASTRO_JACK_300) return o->x.bit;
		return (uint8_t) (o->handle[2] & 0x1F);
	case 0x10: case 0x11: case 0x13: return (uint8_t) (o->handle[p - 0x10] & 0x1F);
	case 0x14: case 0x15: case 0x16: case 0x17: return (uint8_t) (o->keypad >> (6 * (p - 0x14)) & 0x3F);
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return o->knob[p - 0x1C];
	case 0x48: case 0x49: case 0x4A:
		// The VIPER's keyboard (not here) as if no key were pressed
		return o->board == ASTRO_EXP_VIPER ? 0 : 0xFF;
	default: return p >= 0x80 && blueRam(o) ? pioRead(o, p & 0x7F) : 0xFF;
	}
}

// The Z80's output ports. The two block transfers (OTIR to port B or 18H, B counting down from 8) put
// the register's number in A8-A10.
static void portWrite(struct Astro* o, uint16_t port, uint8_t v) {
	struct AstroMachine* const m = &o->m;
	unsigned const p = port & 0xFF;
	m->clock++;
	switch (p) {
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
		m->colour[p] = v;
		break;
	case 0x08: m->mode = v; break;
	case 0x09: m->boundary = v; break;
	case 0x0A: m->blank = v; break;
	case 0x0B: m->colour[port >> 8 & 7] = v; break;
	case 0x0C:
		// The magic register starts the expand flip-flop, the rotator and the shifter again
		m->magic = v;
		m->flip = 0;
		m->rotateCount = 0;
		m->shifted = 0;
		break;
	case 0x0D: m->feedback = v; break;
	case 0x0E:
		// An interrupt asked for is dropped when it's disabled
		m->intControl = v;
		if (!(v & INT_SCREEN)) m->irq &= (uint8_t) ~IRQ_SCREEN;
		if (!(v & (INT_PEN | INT_PEN_ANY))) m->irq &= (uint8_t) ~IRQ_PEN;
		break;
	case 0x0F: m->intLine = v; break;
	case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
		runSound(o, m->clock);
		m->sound[p - 0x10] = v;
		break;
	case 0x18:
		runSound(o, m->clock);
		m->sound[port >> 8 & 7] = v;
		break;
	case 0x19: m->expand = v; break;
	default:
		if (p >= 0x80 && blueRam(o)) pioWrite(o, p & 0x7F, v);
		break;
	}
}

#define z80 (astro->m.cpu)
#define Z80_STEP(n) (astro->m.clock += (int32_t) (n))
#define Z80_READ(address) busRead(astro, (uint16_t) (address), 1)
#define Z80_FETCH(address) busRead(astro, (uint16_t) (address), 2)
#define Z80_WRITE(address, data) busWrite(astro, (uint16_t) (address), (uint8_t) (data))
#define Z80_IN(address) portRead(astro, (uint16_t) (address))
#define Z80_OUT(address, data) portWrite(astro, (uint16_t) (address), (uint8_t) (data))
#include "z80.inc"
#undef z80

// --- The picture

// Line n of the picture (the television's lines 2n and 2n + 1), drawn as its first starts: each byte's
// four pixels (bits 7-6 the leftmost) pick colour register 0-3, or 4-7 for the bytes left of the colour
// boundary (port 9's bits 0-5); from the vertical blank line on (port A, in the television's lines), the
// background colour (port 9's bits 6-7) is shown instead of the RAM
static void drawLine(struct Astro* o, int n) {
	struct AstroMachine* const m = &o->m;
	uint8_t* const out = &o->picture[n * ASTRO_WIDTH];
	unsigned const boundary = m->boundary & 0x3Fu;
	bool const shown = 2 * n < m->blank;
	uint8_t const background = (uint8_t) ((m->boundary >> 6) * 0x55);
	uint8_t const* const row = &m->ram[n * LINE_BYTES];
	for (unsigned b = 0; b < LINE_BYTES; b++) {
		uint8_t const* const c = &m->colour[b < boundary ? 4 : 0];
		uint8_t const d = shown ? row[b] : background;
		uint8_t* const p = &out[4 * b];
		p[0] = c[d >> 6];
		p[1] = c[d >> 4 & 3];
		p[2] = c[d >> 2 & 3];
		p[3] = c[d & 3];
	}
}

// --- Running

// The interrupt asked for, if the Z80 takes it: the screen's first, with the feedback register's byte;
// the light pen's with its top four bits. One in mode 1 is offered once only.
static void interrupt(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	if (m->irq & IRQ_SCREEN) {
		if (z80Irq(m->feedback)) m->irq &= (uint8_t) ~IRQ_SCREEN;
	} else if (m->irq & IRQ_PEN) {
		if (z80Irq((uint8_t) (m->feedback & 0xF0))) m->irq &= (uint8_t) ~IRQ_PEN;
	}
	if (m->intControl & INT_SCREEN_MODE) m->irq &= (uint8_t) ~IRQ_SCREEN;
	if (m->intControl & INT_PEN_MODE) m->irq &= (uint8_t) ~IRQ_PEN;
}

// The Z80 up to cycle `to`
static void run(struct Astro* o, int32_t to) {
	struct AstroMachine* const m = &o->m;
	astro = o;
	while (m->clock < to) {
		if (m->irq) interrupt(o);
		z80Instruction();
	}
}

// The light pen's trigger held as the scan crosses it: its line and pixel are latched, and its interrupt
// asked for (if enabled)
static void lightPen(struct Astro* o, int32_t line, int x) {
	struct AstroMachine* const m = &o->m;
	m->penLine = (uint8_t) line;
	m->penPixel = (uint8_t) (x + PEN_PIXEL);
	if (m->intControl & (INT_PEN | INT_PEN_ANY)) m->irq |= IRQ_PEN;
}

// The 300-baud box, at the end of a line: while the light pen's interrupt is enabled (the BASIC
// listening) the recorder runs, and the box counts the tape's cycles, 8 of 2400 Hz a 1 and 4 of 1200 Hz
// a 0 (a cycle shorter than 1/1800 s the higher tone), putting each bit as it ends in port 3's bit 0 and
// pulsing the light pen's line
static void box300(struct Astro* o, int32_t line) {
	struct AstroMachine* const m = &o->m;
	struct AstroExtra* const x = &o->x;
	if (!(m->intControl & (INT_PEN | INT_PEN_ANY))) return;
	uint64_t const now = cycleNow(m);
	tapeUse(o, now);
	const struct AstroTape* const t = &o->tape;
	uint64_t to = tapeSample(t, tapePlace(x, now));
	if (to > t->length) to = t->length;
	bool strobe = false;
	for (uint32_t s = x->decodedTo; s < to; s++) {
		int const v = t->samples[s];
		uint8_t const level = v > TAPE_LEVEL ? 1 : v < -TAPE_LEVEL ? 0 : x->in;
		if (x->period < 0xFFFF) x->period++;
		if (level && !x->in) {
			uint8_t const tone = (uint32_t) x->period * 1800u < t->rate;
			if (tone != x->tone) {
				x->tone = tone;
				x->cycles = 0;
			}
			if (++x->cycles >= (tone ? 8 : 4)) {
				x->cycles = 0;
				x->bit = tone;
				strobe = true;
			}
			x->period = 0;
		}
		x->in = level;
	}
	if (to > x->decodedTo) x->decodedTo = (uint32_t) to;
	if (strobe) lightPen(o, line, 0);
}

void astroRunFrame(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	astro = o;
	o->soundFrames = 0;
	int const penX = o->penX < 0 ? 0 : o->penX >= ASTRO_WIDTH ? ASTRO_WIDTH - 1 : o->penX;
	int const penY = o->penY < 0 ? 0 : o->penY >= ASTRO_HEIGHT ? ASTRO_HEIGHT - 1 : o->penY;
	for (int32_t line = 0; line < ASTRO_LINES; line++) {
		int32_t const start = line * ASTRO_LINE;
		if (line < ACTIVE_LINES && !(line & 1)) {
			run(o, start + FIELD);
			drawLine(o, line >> 1);
		}
		if (o->penTrigger && line == 2 * penY) {
			run(o, start + FIELD + penX / 2);
			lightPen(o, line, penX);
		}
		run(o, start + ASTRO_LINE);
		// The screen interrupt, as the scan finishes the interrupt line
		if (line == m->intLine && (m->intControl & INT_SCREEN)) m->irq |= IRQ_SCREEN;
		runSound(o, start + ASTRO_LINE);
		if (o->jack == ASTRO_JACK_300) box300(o, line);
	}
	// The recorder stops once its interface hasn't been used for a while
	if (o->x.motor && cycleNow(m) > o->x.tapeUsed + ASTRO_TAPE_HOLD) tapeStop(o);
	m->clock -= ASTRO_FRAME;
	m->soundAt -= ASTRO_FRAME;
	m->sample = 0;
	m->frame++;
}

// --- Loading, power and states

bool astroLoad(struct Astro* o, const uint8_t* bios, size_t biosSize, const uint8_t* rom, size_t romSize) {
	bool const banked = romSize == 0x40000 || romSize == 0x80000;
	if (!bios || biosSize != 0x2000 || (romSize > 0x2000 && !banked) || (romSize && !rom)) return false;
	astroUnload(o);
	o->bios = malloc(0x2000);
	o->rom = romSize ? malloc(romSize) : NULL;
	if (!o->bios || (romSize && !o->rom)) {
		astroUnload(o);
		return false;
	}
	memcpy(o->bios, bios, 0x2000);
	if (romSize) memcpy(o->rom, rom, romSize);
	o->romSize = (uint32_t) romSize;
	o->banks = banked ? (uint32_t) romSize / 0x1000 : 0;
	o->romWindow = banked ? 0 : (uint32_t) romSize;
	uint32_t const crc = romSize ? (uint32_t) crc32(0, rom, (uInt) romSize) : 0;
	o->cartJack = crc == CRC_BASIC_2000 && romSize == 0x1000 ? ASTRO_JACK_CART
		: (crc == CRC_BASIC_300 && romSize == 0x1000) || crc == CRC_VIPER_BASIC || crc == CRC_VIPER_BASIC_PROTO
			? ASTRO_JACK_300 : ASTRO_JACK_NONE;
	for (int i = 0; i < 4; i++) {
		o->knob[i] = 0x80;
	}
	return true;
}

void astroUnload(struct Astro* o) {
	free(o->bios);
	free(o->rom);
	free(o->expRam);
	astroTapeEject(o);
	o->bios = o->rom = o->expRam = NULL;
	o->romSize = o->romWindow = o->banks = o->expSize = 0;
	o->board = ASTRO_EXP_NONE;
	o->cartJack = o->jack = ASTRO_JACK_NONE;
}

bool astroPlug(struct Astro* o, uint8_t board) {
	if (board >= ASTRO_EXP_COUNT) board = ASTRO_EXP_NONE;
	free(o->expRam);
	o->expRam = boardRam[board] ? calloc(boardRam[board], 1) : NULL;
	bool const ok = !boardRam[board] || o->expRam;
	o->board = ok ? board : ASTRO_EXP_NONE;
	o->expSize = ok ? boardRam[board] : 0;
	return ok;
}

// The I/O chip's reset: its sound registers cleared
static void resetSound(struct AstroMachine* m) {
	memset(m->sound, 0, sizeof m->sound);
}

void astroReset(struct Astro* o) {
	astro = o;
	z80Reset();
	resetSound(&o->m);
	// The bank-switched cartridge's bank and the INS8154's ports, as MAME resets them
	struct AstroExtra* const x = &o->x;
	x->bank = 0;
	memset(x->pioOut, 0, sizeof x->pioOut);
	memset(x->pioDir, 0, sizeof x->pioDir);
	x->pioMode = 0;
}

// Whether the machine saves AstroExtra (and the board's RAM) after AstroMachine
static bool extras(const struct Astro* o) {
	return o->banks || o->board || o->jack;
}

void astroPower(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	memset(m, 0, sizeof *m);
	// The recorder stopped, its tape where it was; the board's RAM and the INS8154's cleared
	uint64_t const tapeAt = o->x.tapeAt;
	memset(&o->x, 0, sizeof o->x);
	o->x.tapeAt = o->tape.rate ? tapeAt : 0;
	if (o->expRam) memset(o->expRam, 0, o->expSize);
	o->jack = o->cartJack ? o->cartJack : blueRam(o) ? ASTRO_JACK_BLUE : ASTRO_JACK_NONE;
	astro = o;
	z80Power(MOSFET_NMOS);
	(void) z80Nmi;
	m->masterLeft = 1;
	m->noiseLeft = NOISE_CYCLES;
	for (int i = 0; i < 3; i++) {
		m->toneLeft[i] = 1;
	}
	// The colour boundary comes up past the last byte (all left of it), the background 0: a cartridge
	// (CRC 5b946526) never sets it and colours its picture with the left registers only
	m->boundary = 0x3F;
	astroReset(o);
}

size_t astroStateSize(const struct Astro* o) {
	return sizeof stateMagic + sizeof(struct AstroMachine) + (extras(o) ? sizeof(struct AstroExtra) + o->expSize : 0);
}

void astroSaveState(const struct Astro* o, uint8_t* out) {
	memcpy(out, stateMagic, sizeof stateMagic);
	memcpy(out + sizeof stateMagic, &o->m, sizeof o->m);
	if (extras(o)) {
		uint8_t* const at = out + sizeof stateMagic + sizeof o->m;
		memcpy(at, &o->x, sizeof o->x);
		if (o->expSize) memcpy(at + sizeof o->x, o->expRam, o->expSize);
	}
}

bool astroLoadState(struct Astro* o, const uint8_t* in, size_t size) {
	if (size < astroStateSize(o) || memcmp(in, stateMagic, sizeof stateMagic)) return false;
	struct AstroMachine* const m = &o->m;
	memcpy(m, in + sizeof stateMagic, sizeof *m);
	if (extras(o)) {
		const uint8_t* const at = in + sizeof stateMagic + sizeof *m;
		memcpy(&o->x, at, sizeof o->x);
		if (o->expSize) memcpy(o->expRam, at + sizeof o->x, o->expSize);
		// Keep a crafted state's in range
		struct AstroExtra* const x = &o->x;
		x->bank = (uint8_t) (o->banks ? x->bank & (o->banks - 1) : 0);
		x->motor &= 1;
		x->out &= 1;
		x->in &= 1;
		x->bit &= 1;
		x->tone &= 1;
		x->recording = (uint8_t) (x->recording && x->motor && o->tape.rate);
		if (o->tape.rate && x->recordedTo > tapeMost(&o->tape)) x->recording = 0;
		x->pad[0] = 0;
	}
	astro = o;
	z80Loaded();
	// Keep a crafted state's counts in range
	if (m->clock < 0 || m->clock >= ASTRO_FRAME) m->clock = 0;
	if (m->sample < 0 || m->sample >= ASTRO_LINES * ASTRO_SOUND_PER_LINE || m->soundAt < 0
		|| m->soundAt >= sampleEnd(m->sample) || (m->sample && m->soundAt < sampleEnd(m->sample - 1))) {
		m->sample = 0;
		m->soundAt = 0;
		m->sum = 0;
	}
	if (m->sum < 0 || m->sum > 60 * ASTRO_LINE) m->sum = 0;
	if (m->masterLeft < 1 || m->masterLeft > 256) m->masterLeft = 1;
	if (m->noiseLeft < 1 || m->noiseLeft > NOISE_CYCLES) m->noiseLeft = NOISE_CYCLES;
	for (int i = 0; i < 3; i++) {
		if (m->toneLeft[i] < 1 || m->toneLeft[i] > 256) m->toneLeft[i] = 1;
		m->tone[i] &= 1;
	}
	m->noise &= 0x7FFF;
	m->vibrato &= 0x1FFF;
	if (m->filterIn < 0 || m->filterIn > 60 * SOUND_SCALE) m->filterIn = 0;
	if (m->filterOut < -2 * 60 * SOUND_SCALE || m->filterOut > 2 * 60 * SOUND_SCALE) m->filterOut = 0;
	m->flip &= 1;
	m->rotateCount &= 7;
	m->irq &= IRQ_SCREEN | IRQ_PEN;
	return true;
}

// --- Where the handbook and MAME 0.289 disagree (the handbook followed), and the choices made where the
// handbook says nothing
//
//  1. The Z80's clock: the handbook stalls it for 3 clocks of 7M each line, leaving it 113 cycles of the
//     line's 113 3/4 (29606 a frame); MAME runs it unstalled, 113 3/4 a line.
//  2. Waits: the handbook's Address chip adds one to every RAM access (the slow microcycler) and one more
//     when the access meets the video's fetch, and the I/O chip's switch ports (10H-17H) take three;
//     MAME adds none.
//  3. The screen interrupt is asked for as the scan completes the interrupt line (the handbook's words);
//     MAME asks as the line starts.
//  4. An interrupt in mode 0 is held until the Z80 takes it or its enable is cleared; MAME also drops it
//     on any write to ports D, E or F and at the end of the vertical blank.
//  5. The light pen's horizontal feedback is its pixel plus 8 (the handbook: subtract 8 for the pixel);
//     MAME's is about the pixel plus 20.
//  6. The light pen's feedback is latched whenever its trigger is held as the scan passes (the handbook:
//     the scan address is saved when LIGHT PEN# goes low); MAME latches it only with the light pen's
//     interrupt enabled. Port E's bit 4 enables the light pen's interrupt as bit 1 does: the handbook
//     gives only bit 1, but Bally's first BASIC enables it with bit 4 alone to load tapes, and MAME
//     takes bit 4 as an enable too (in the horizontal blanking as well, which makes no difference here).
//  7. Reading the intercepts (port 8) clears bits 0-3, the writes' since the last read; MAME clears all 8.
//  8. The master oscillator's modulation (vibrato or noise) is added to port 10H's value, lengthening
//     its period (the handbook: added); MAME shortens the period by it.
//  9. The knobs read 0 turned fully counter-clockwise and 255 fully clockwise (the handbook); MAME turns
//     its paddle input round (PORT_INVERT), so its "right" reads lower. Which way a front end's stick
//     turns the knob is left to it.
// 10. Magic writes go to 0000-0FFF only, the handbook's map of the consumer machine (0000-3FFF is the
//     commercial machine's); writes to 1000-3FFF go nowhere. MAME agrees.
// 11. The video's fetches (40 a line, one every other cycle) are taken to start at cycle 26 of each of
//     the picture's 204 television lines, which decides where the second wait falls; reads of the BIOS
//     and the cartridge, and I/O, take no RAM waits.
// 12. The frame starts with the screen RAM's first line (its two television lines are the frame's 0 and
//     1); the interrupt line, the vertical blank and the light pen's line count from there, and lines
//     204-261 are the vertical blanking. MAME counts the same way, from a few lines into its frame.
// 13. A line of the picture is drawn with the colour registers, boundary and vertical blank as they are
//     when its first television line's fetch starts; a change between its two lines shows on the next.
// 14. The vertical blank is compared with the line's first television line (2n), so an odd value (the
//     handbook says to use even ones) shows one line more; MAME blanks the line's second half.
// 15. The colour boundary comes up at 3F (every byte left of it), the background at 0, where MAME's comes
//     up 0 (a cartridge that never sets it is then black); the other registers, the RAM and the sound
//     come up 0. The Z80 comes up as the shared core's NMOS Z80 does (SP and AF FFFF).
// 16. The console's reset is the Z80's and the I/O chip's (its sound registers cleared); the Data and
//     Address chips and the RAM keep their contents.
// 17. Addresses 5000-FFFF read all ones and writes there go nowhere where no expansion board answers
//     (MAME reads 0); a cartridge shorter than 8K reads all ones past its end (as MAME); input ports that
//     aren't decoded read all ones.
// 18. The keypad's keys are read as held whatever else is pressed: the handbook says only that its data
//     isn't right with more than one key held or a hand controller's switch closed.
// 19. The knobs' converter is instant: a knob reads its value as soon as it's set.
// 20. The picture is always the consumer machine's (low resolution); port 8's mode is kept but not used.
// 21. The rotator works in the consumer machine too (the handbook gives it to the commercial machine);
//     OR and XOR together do OR (as MAME).
// 22. OR and XOR take the RAM's byte at the address written as the other operand (the handbook's
//     description; its note that the Data chip latches the RAM's data on a read is how it gets it).
// 23. The I/O chip's sound counts the Z80's (stalled) cycles, 113 a line, 1.778 MHz on average where
//     the handbook gives 1.789 MHz; its noise and vibrato are MAME's: a 15-bit shift register taking the
//     XNOR of bits 14 and 13 and a 13-bit counter, both stepped every 64 cycles; the vibrato's square
//     wave is the counter's bit 9 + its speed (0 the fastest), its depth added while that bit is 0; the
//     noise modulation is the register's bits 14-7 reversed, ANDed with port 17H; the noise's own output
//     is bit 14, at port 17H's top four bits, while port 15H's bit 5 is set.
// 24. The sound out is the four voices' volumes summed (0-60), averaged over two samples a line (31469
//     Hz), with an 11 Hz high-pass taking out the constant part; the same in both channels.
// 25. The palette is MAME's (above).
// 26. Not here: the commercial machine, which is the handbook's high-resolution system (16K of screen
//     RAM, 320 pixels a line): Midway's arcade boards, MAME's arcade driver, not a console.
// 27. The bank-switched cartridges are Bally Alley's flash cartridge as its memory maps give it: 64 or
//     128 banks of 4K, the last always at 2000-2FFF, any at 3000-3FFF, picked by reading 3FC0 + n (or
//     3F80 + n). MAME's list has none, so they're known by their size alone (MAME's way for a file).
//     What the switching read gives isn't documented: here the byte of the bank picked before it (MAME
//     gives the bank's number). Bank 0 is picked at power and on the console's reset, as MAME does.
// 28. The expansion boards are MAME's, from Paul Thacker's notes in its source: where each one's RAM is,
//     the Lil' WHITE RAM's mirror, and the RAM protect switch. The Blue RAM's INS8154 has its 128 bytes
//     right after the board's RAM, as those notes say (MAME leaves them out), and the switch doesn't
//     guard them. The boards' range switch, the VIPER's keyboard and the R&L board's switches for each
//     2K aren't here (nor in MAME). The VIPER's BASIC reads its keyboard at I/O 48H (bit 6 a key
//     waiting) and 4AH (its bits, one a read, in bit 0): those read 0 with the VIPER in, no key waiting,
//     as MAME's unmapped ports read; else the BASIC waits for ever for a key that isn't let go. Which
//     board Auto gives a cartridge is a choice: the 32K Blue RAM for the Blue RAM's BASICs, the VIPER
//     for its BASIC, the R&L board for the two games that call the BIOS before setting their stack
//     pointer (the call's return goes to FFFF).
// 29. The INS8154, as MAME has it where no data sheet was at hand: registers 00-0F read a line in bit 7
//     (port B's from 08) and written clear its output latch, 10-1F set it, 20 and 21 the ports, 22 and 23
//     their directions (1 an output), 24 the mode (kept; the strobed modes aren't here). A port reads its
//     outputs where it drives them (MAME reads 0 there). On the Blue RAM, port B's line 0 is the
//     recorder's input and output (MAME's wiring); every other input reads 0. It's reset with the console.
// 30. The tape interfaces: the 2000-baud BASIC's in its cartridge (MAME's map: a read of 3800-3BFF puts
//     the output high, of 3C00-3FFF low, and gives the tape's level inverted in bit 0); the Blue RAM's
//     (note 29); and the first BASIC's 300-baud box, in hand controller port 3 and the light pen's socket
//     (Bally Alley's notes). The box is MAME's model of it: it counts the tape's cycles, 8 of 2400 Hz a
//     1 and 4 of 1200 Hz a 0, and gives each bit in port 3's bit 0 with a pulse on the light pen's line,
//     whose interrupt the BASIC reads it in. How the box records isn't known, so it can't save (neither
//     can MAME's). The BASIC's own decoding sets the framing: a 0 start bit, 8 bits from the lowest.
// 31. No interface works the recorder's motor, so the recorder runs while its interface is used (for
//     the box, while the light pen's interrupt is enabled) and half a second after; it records from the
//     interface's first change of its output (loading leaves the output alone). A tape reads high past
//     16 of its 127 and low below -16, keeping its last level between.
