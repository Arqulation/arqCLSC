/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "astrocade.h"
#include "ramfill.h"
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
_Static_assert(sizeof(struct AstroExtra) == offsetof(struct AstroExtra, pad) + sizeof(((struct AstroExtra*) 0)->pad)
		&& sizeof(struct AstroExtra) % 8 == 0,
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

// --- The 300-baud box's output
//
// Its own clock (an RC oscillator set to 38.4 kHz, counted down by a 4024) gives 2400 Hz, 1200 Hz and
// 300 Hz. While the 300 Hz is high, each read of hand controller port 3 (its select line rising) toggles
// a flip-flop the Z80 sees in the port's bit 1; as the 300 Hz rises a second flip-flop takes it, and
// picks the tone sent to the recorder for the next 1/300 s: 1200 Hz while it's 1, 2400 Hz while it's 0.
// The counter's steps in a Z80 cycle: 38400 over CYCLES_PER_SECOND, 4576/211875.
enum { BOX_STEPS = 4576, BOX_CYCLES = 211875 };
// The tape recorded as if it had been started this long (2 s) before the first bit (the box sends 2400 Hz
// while idle; its instructions have the tape run a few feet before the BASIC's listing goes out)
#define BOX_LEAD ((uint64_t) (2 * CYCLES_PER_SECOND))

// The box's count at a cycle (of the Z80's since power; before it for the lead in)
static int64_t boxCount(int64_t cycle) {
	int64_t const n = (int64_t) ((uint64_t) cycle * BOX_STEPS);
	return (n >= 0 ? n : n - (BOX_CYCLES - 1)) / BOX_CYCLES;
}

// The cycle at which the box's count reaches n
static uint64_t boxCycle(int64_t n) {
	return (uint64_t) ((n * BOX_CYCLES + BOX_STEPS - 1) / BOX_STEPS);
}

// The level recorded at sample i of the tape (while the recorder runs): the tone the box sends then, high
// while the counter's output it picks is (its NANDs don't invert it, nor its divider to the MIC socket),
// taken over the sample's time (so a tone's edges fall between samples where they fall, and a recording
// at a low rate reads back, as the decoder's edges must come within a step of its 19.2 kHz)
static int8_t boxLevel(const struct Astro* o, uint32_t i) {
	const struct AstroExtra* const x = &o->x;
	int64_t const start = (int64_t) x->tapeSince - (int64_t) x->tapeAt;
	int64_t const from = start + (int64_t) ((double) i * CYCLES_PER_SECOND / o->tape.rate);
	int64_t const to = start + (int64_t) ((double) (i + 1) * CYCLES_PER_SECOND / o->tape.rate);
	if (to <= from) return (boxCount(from) >> (x->held ? 4 : 3) & 1) ? RECORDED : -RECORDED;
	int const shift = x->held ? 4 : 3;
	int64_t sum = 0;
	for (int64_t at = from; at < to;) {
		int64_t const n = boxCount(at);
		int64_t const step = ((n >> shift) + 1) * ((int64_t) 1 << shift) * BOX_CYCLES;
		int64_t const next = step >= 0 ? (step + BOX_STEPS - 1) / BOX_STEPS : -(-step / BOX_STEPS);
		int64_t const end = next < to ? next : to;
		sum += (n >> shift & 1) ? end - at : at - end;
		at = end;
	}
	int64_t const level = sum * RECORDED * 2 + (sum < 0 ? -(to - from) : to - from);
	return (int8_t) (level / ((to - from) * 2));
}

// The recording written up to sample `to` at the interface's output (the tape grows as it's recorded past
// its end, silent up to where the recording started, as long as the longest tape)
static void recordTo(struct Astro* o, uint64_t to) {
	struct AstroTape* const t = &o->tape;
	struct AstroExtra* const x = &o->x;
	if (to > tapeMost(t)) to = tapeMost(t);
	if (to <= x->recordedTo) return;
	if (to > t->capacity || !t->marks) {
		uint64_t more = (uint64_t) t->capacity * 2;
		if (more < to) more = to + t->rate;
		if (more > tapeMost(t)) more = tapeMost(t);
		if (more < t->capacity) more = t->capacity;
		int8_t* const grown = realloc(t->samples, (size_t) more ? (size_t) more : 1);
		if (!grown) {
			x->recording = 0;
			return;
		}
		t->samples = grown;
		uint8_t* const marks = realloc(t->marks, (size_t) (more + 7) / 8 + 1);
		if (!marks) {
			x->recording = 0;
			return;
		}
		size_t const had = t->marks ? (size_t) (t->capacity + 7) / 8 + 1 : 0;
		memset(marks + had, 0, (size_t) (more + 7) / 8 + 1 - had);
		t->marks = marks;
		t->capacity = (uint32_t) more;
	}
	for (uint32_t i = t->length; i < x->recordedTo; i++) {
		t->samples[i] = 0;
	}
	if (o->jack == ASTRO_JACK_300) {
		for (uint32_t i = x->recordedTo; i < to; i++) {
			t->samples[i] = boxLevel(o, i);
		}
	} else {
		int8_t const level = x->out ? RECORDED : -RECORDED;
		for (uint32_t i = x->recordedTo; i < to; i++) {
			t->samples[i] = level;
		}
	}
	// What's been recorded on (and the silence between the tape's end and a recording past it)
	uint32_t const from = x->recordedTo < t->length ? x->recordedTo : t->length;
	for (uint32_t i = from; i < to; i++) {
		t->marks[i >> 3] |= (uint8_t) (1 << (i & 7));
	}
	t->changedFrom = t->changed && t->changedFrom < from ? t->changedFrom : from;
	t->changedTo = t->changed && t->changedTo > to ? t->changedTo : (uint32_t) to;
	x->recordedTo = (uint32_t) to;
	if (to > t->length) t->length = (uint32_t) to;
	t->changed = true;
}

// --- The 300-baud box's input
//
// The tape comes in through a 0.1 uF capacitor and 10K (a 1 ms time constant into the squarer's input,
// held at half the supply by its first inverter's 100K feedback), and is squared by two of the 4572's
// inverters with 1M of positive feedback. The 4015's two 4-bit shift registers, chained, take the square
// wave in on each rise of the counter's 19.2 kHz output. Two of the 4070's XORs see an edge between the
// second and third stages and between the sixth and seventh, and the 4572's NOR of them falls as either
// does: once each half cycle of 2400 Hz (4 stages long, so both see it at once), twice each half cycle
// of 1200 Hz (8 stages). So the NOR falls at 4800 Hz for both tones, whichever way up they are. As it
// falls, it clocks a 4024 and (through one of the 4572's inverters) the 4013's first flip-flop, which
// takes a third XOR of the first and eighth stages: 0 for 2400 Hz, 1 for 1200 Hz. The 4013's second
// flip-flop takes the first on the 19.2 kHz's next rise, and its inverse is the port's bit 0 (a 1 for
// 2400 Hz); while the two differ (the tone has just changed), the last XOR holds the 4024 reset. The
// 4024's fourth output, through the 4572's NAND (its inputs tied) and a 4503 buffer, is the light pen's
// line: it falls 8 counts (1/600 s, the middle of a bit) after the tone changes, then each 1/300 s, and
// the light pen's interrupt is asked for as it falls. Its third output lights the LED, through a one-shot.
static void lightPen(struct Astro* o, int32_t line, int x);

// The coupling's 1 ms, as its rate (per second). The squarer's hysteresis is the other interfaces'
// thresholds (note 31): its 1M against the 10K puts it about 25 mV either side, but a tape's level in
// volts is the recorder's.
enum { BOX_COUPLING = 1000 };

// An edge between the shift register's second and third stages, or its sixth and seventh (the NOR low)
static int boxEdge(uint8_t stages) {
	return ((stages >> 1 ^ stages >> 2) | (stages >> 5 ^ stages >> 6)) & 1;
}

// The box's decoder from cycle `from` to `now`: each rise of the 19.2 kHz (the counter's odd counts)
// shifts in the squarer's output, with the tape heard to there. The tape plays its samples joined by
// straight lines (as a player's filter smooths them), so a tone's edges fall where the samples say even
// at a low rate (held as steps, at 11025 Hz they'd move up to 1.7 of the shift register's steps).
static void boxHear(struct Astro* o, uint64_t from, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	const struct AstroTape* const t = &o->tape;
	int32_t const step = (int32_t) (65536LL * BOX_COUPLING / (t->rate ? t->rate : BLANK_RATE));
	int64_t const to = boxCount((int64_t) now);
	for (int64_t n = (boxCount((int64_t) from) + 1) | 1; n <= to; n += 2) {
		uint64_t const at = boxCycle(n);
		// The tape plays from the recorder's start until it stops; nothing comes off one being recorded on
		bool const playing = x->motor && !x->recording && t->rate && at >= x->tapeSince
			&& at <= x->tapeUsed + ASTRO_TAPE_HOLD;
		uint8_t level = x->in;
		if (playing) {
			// The samples to the one at or before here, and the line from it to the next
			double const place = (double) tapePlace(x, at) * t->rate / CYCLES_PER_SECOND;
			uint64_t const at0 = place < (double) t->length ? (uint64_t) place : t->length;
			for (; x->decodedTo <= at0 && x->decodedTo < t->length; x->decodedTo++) {
				int32_t const v = t->samples[x->decodedTo] * 65536 - x->charge;
				x->charge += (int32_t) ((int64_t) v * step >> 16);
				if (v > TAPE_LEVEL * 65536) {
					x->in = 1;
				} else if (v < -TAPE_LEVEL * 65536) {
					x->in = 0;
				}
			}
			level = x->in;
			if (at0 + 1 < t->length && x->decodedTo == at0 + 1) {
				int32_t const part = (int32_t) ((place - (double) at0) * 65536);
				int32_t const v0 = t->samples[at0] * 65536 - x->charge, v1 = t->samples[at0 + 1] * 65536 - x->charge;
				int32_t const v = v0 + (int32_t) ((int64_t) (v1 - v0) * part >> 16);
				level = v > TAPE_LEVEL * 65536 ? 1 : v < -TAPE_LEVEL * 65536 ? 0 : x->in;
			}
		} else if (x->stages == (x->in ? 0xFF : 0)) {
			// Nothing to hear, and the stages all hold the squarer's output: nothing changes until the
			// tape plays again
			if (!x->motor || x->recording || !t->rate || at >= x->tapeSince) break;
			n = ((boxCount((int64_t) x->tapeSince - 1) + 1) | 1) - 2;
			continue;
		}
		uint8_t const before = x->stages;
		// The second flip-flop takes the first, as the stages shift
		x->flops = (uint8_t) ((x->flops & 1) * 3);
		x->stages = (uint8_t) (before << 1 | level);
		if (boxEdge(before) || !boxEdge(x->stages)) continue;
		uint8_t const first = (x->stages ^ x->stages >> 7) & 1;
		x->flops = (uint8_t) ((x->flops & 2) | first);
		if (first != x->flops >> 1) {
			// The reset (an inverter, the flip-flop and an XOR) beats the count's ripple to the fourth
			// output (four of the 4024's stages)
			x->count = 0;
		} else if (((x->count = (uint8_t) ((x->count + 1) & 0x7F)) & 15) == 8) {
			uint64_t const frameAt = (uint64_t) o->m.frame * ASTRO_FRAME;
			uint64_t const line = at > frameAt ? (at - frameAt) / ASTRO_LINE : 0;
			lightPen(o, line < ASTRO_LINES ? (int32_t) line : ASTRO_LINES - 1, 0);
		}
	}
}

// The box followed up to cycle `now`: what its decoder hears, its 300 Hz clock's first rise since (the
// second flip-flop taking the first, which reads of port 3 alone change), and what it sends recorded to
// there
static void boxFollow(struct Astro* o, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	if (now <= x->boxAt) return;
	boxHear(o, x->boxAt, now);
	uint64_t const riseAt = boxCycle((boxCount((int64_t) x->boxAt) + 64) / 128 * 128 + 64);
	if (riseAt <= now) {
		if (x->recording) recordTo(o, tapeSample(&o->tape, tapePlace(x, riseAt)));
		x->held = x->sync;
	}
	if (x->recording) recordTo(o, tapeSample(&o->tape, tapePlace(x, now)));
	x->boxAt = now;
}

// The recorder stops, ASTRO_TAPE_HOLD after the interface's last use (a recording written to there)
static void tapeStop(struct Astro* o) {
	struct AstroExtra* const x = &o->x;
	if (o->jack == ASTRO_JACK_300) boxFollow(o, x->tapeUsed + ASTRO_TAPE_HOLD);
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
		// The box's decoder hears on from the sample here (or the one after, where it stopped)
		uint32_t const at = (uint32_t) tapeSample(&o->tape, x->tapeAt);
		if (x->decodedTo != at + 1) x->decodedTo = at;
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

// The box starts recording the BASIC's save: the tape recorded on from as if it had been started
// BOX_LEAD before the byte's start bit (from the clock's rise in the window after boxStart), the byte's
// start bit (to the next rise) and its first bit as they went out, and on from there
static void boxRecord(struct Astro* o, uint64_t now) {
	struct AstroExtra* const x = &o->x;
	uint64_t const start = boxCycle((int64_t) x->boxStart * 128 + 192), first = boxCycle((int64_t) x->boxStart * 128 + 320);
	uint8_t const held = x->held;
	// The recorder running from then (as long as it wasn't stopped since), and recording
	if (x->motor && now > x->tapeUsed + ASTRO_TAPE_HOLD) tapeStop(o);
	tapeUse(o, x->motor ? now : start);
	x->tapeUsed = now;
	x->recording = 1;
	x->recordedTo = (uint32_t) tapeSample(&o->tape, tapePlace(x, start));
	x->tapeAt += BOX_LEAD;
	x->held = x->boxBefore;
	recordTo(o, tapeSample(&o->tape, tapePlace(x, start)));
	x->held = 1;
	recordTo(o, tapeSample(&o->tape, tapePlace(x, first)));
	x->held = held;
	recordTo(o, tapeSample(&o->tape, tapePlace(x, now)));
}

// A read of hand controller port 3 with the box in it: its select line rises, toggling the first flip-flop
// while the 300 Hz is high; the box gives that in bit 1, and its decoder's bit (note 33) in bit 0.
// The recorder runs and records once the BASIC is sending bytes (and isn't listening for the tape, with
// the light pen's interrupt enabled): a toggle to 1 in one window of the 300 Hz (a start bit) kept to
// its end, then toggles in the next two (the BASIC's start and :RETURN toggle to 0, at most one window
// after); the reads keep it running while it records.
static uint8_t boxRead(struct Astro* o) {
	struct AstroExtra* const x = &o->x;
	uint64_t const now = cycleNow(&o->m);
	boxFollow(o, now);
	if (x->recording) tapeUse(o, now);
	int64_t const count = boxCount((int64_t) now);
	if (count >> 6 & 1) {
		x->sync ^= 1;
		uint64_t const window = (uint64_t) (count >> 7);
		if (x->recording || !o->tape.rate || (o->m.intControl & (INT_PEN | INT_PEN_ANY))) {
			x->boxSent = 0;
		} else if (!x->boxSent || window > x->boxStart + x->boxSent) {
			x->boxSent = x->sync;
			x->boxStart = window;
			x->boxBefore = x->held;
		} else if (window == x->boxStart) {
			x->boxSent = x->sync;
		} else if (window == x->boxStart + 1) {
			x->boxSent = 2;
		} else {
			x->boxSent = 0;
			boxRecord(o, now);
		}
	}
	return (uint8_t) (x->sync << 1 | (~x->flops >> 1 & 1));
}

// A RIFF WAVE file's fmt chunk (PCM, or the extensible form of it; 8 or 16 bits) and its data chunk:
// where the data starts, its length and how much of it the file holds
struct Wav {
	unsigned channels, bits;
	uint32_t rate;
	size_t data, length, held;
};

static bool readWav(const uint8_t* wav, size_t size, struct Wav* w) {
	memset(w, 0, sizeof *w);
	if (!wav || size < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) return false;
	unsigned format = 0;
	bool found = false;
	for (size_t at = 12; at + 8 <= size;) {
		uint32_t const length = le32(wav + at + 4);
		size_t const room = size - at - 8 < length ? size - at - 8 : length;
		if (!memcmp(wav + at, "fmt ", 4) && room >= 16) {
			format = le16(wav + at + 8);
			w->channels = le16(wav + at + 10);
			w->rate = le32(wav + at + 12);
			w->bits = le16(wav + at + 22);
			if (format == 0xFFFE && room >= 26) format = le16(wav + at + 32);
		} else if (!memcmp(wav + at, "data", 4)) {
			w->data = at + 8;
			w->length = length;
			w->held = room;
			found = true;
		}
		at += 8 + room + (room & 1);
		if (room < length) break;
	}
	return format == 1 && w->channels && (w->bits == 8 || w->bits == 16) && w->rate >= 8000 && w->rate <= 192000 && found;
}

// A frame's first channel, as a 16-bit sample
static int32_t wavSample(const uint8_t* wav, const struct Wav* w, uint32_t frame) {
	const uint8_t* const q = wav + w->data + (size_t) frame * w->channels * (w->bits / 8);
	return w->bits == 8 ? (q[0] - 128) * 256 : (int16_t) le16(q);
}

bool astroTapeInsert(struct Astro* o, const uint8_t* wav, size_t size) {
	struct AstroTape tape = { NULL, 0, 0, BLANK_RATE, false, 0, RECORDED * 256, 0, 0, 0, NULL };
	if (wav) {
		struct Wav w;
		if (!readWav(wav, size, &w)) return false;
		size_t const frames = w.held / (w.channels * (w.bits / 8));
		uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * w.rate;
		tape.length = (uint32_t) (frames < most ? frames : most);
		tape.capacity = tape.length;
		tape.frames = tape.length;
		tape.rate = w.rate;
		tape.samples = malloc(tape.length ? tape.length : 1);
		if (!tape.samples) return false;
		// The first channel, centred on its mean and scaled so that its furthest reach is 127 (a nearly
		// silent tape as it is)
		int64_t sum = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			sum += wavSample(wav, &w, i);
		}
		int32_t const mean = tape.length ? (int32_t) (sum / tape.length) : 0;
		int32_t reach = 0;
		for (uint32_t i = 0; i < tape.length; i++) {
			int32_t const v = wavSample(wav, &w, i) - mean;
			reach = v > reach ? v : -v > reach ? -v : reach;
		}
		reach = reach < 1024 ? 32768 : reach;
		for (uint32_t i = 0; i < tape.length; i++) {
			int32_t const v = (wavSample(wav, &w, i) - mean) * 127 / reach;
			tape.samples[i] = (int8_t) (v > 127 ? 127 : v < -127 ? -127 : v);
		}
		tape.mean = mean;
		tape.reach = reach;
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
	free(o->tape.marks);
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

uint8_t* astroTapeRecorded(const struct Astro* o, const uint8_t* wav, size_t size, size_t* recordedSize) {
	const struct AstroTape* const t = &o->tape;
	struct Wav w;
	if (!readWav(wav, size, &w) || w.rate != t->rate) return NULL;
	size_t const frame = w.channels * (w.bits / 8);
	size_t const frames = w.held / frame;
	uint64_t const most = (uint64_t) TAPE_MINUTES * 60 * w.rate;
	if ((frames < most ? frames : most) != t->frames) return NULL;
	// Grown past the file's end: only a whole data chunk of whole frames can be
	bool const grown = t->length > frames;
	if (grown && (w.held < w.length || w.length % frame)) return NULL;
	size_t const data = grown ? (size_t) t->length * frame : w.length;
	size_t const after = w.data + w.held + (w.held & 1);
	size_t const rest = after < size ? size - after : 0;
	*recordedSize = grown ? w.data + data + (data & 1) + rest : size;
	uint8_t* const out = malloc(*recordedSize);
	if (!out) return NULL;
	if (!grown) {
		memcpy(out, wav, size);
	} else {
		// The file to its data, the data as it was, then the rest after it; the data chunk's and the
		// RIFF's lengths as they are now
		memcpy(out, wav, w.data + w.held);
		memset(out + w.data + w.held, 0, data - w.held + (data & 1));
		memcpy(out + w.data + data + (data & 1), wav + after, rest);
		for (int b = 0; b < 4; b++) {
			out[w.data - 4 + (size_t) b] = (uint8_t) (data >> (b * 8));
			out[4 + (size_t) b] = (uint8_t) ((*recordedSize - 8) >> (b * 8));
		}
	}
	// What was recorded, in every channel, as the tape's furthest reach either way from its mean (so a
	// recording is as loud as the loudest of the tape, and reads back as it was recorded)
	uint32_t const to = t->changed && t->changedTo < t->length ? t->changedTo : t->length;
	for (uint32_t i = t->changed && t->marks ? t->changedFrom : to; i < to; i++) {
		if (!(t->marks[i >> 3] >> (i & 7) & 1)) continue;
		int32_t v = t->mean + t->samples[i] * t->reach / RECORDED;
		v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		uint8_t* const q = out + w.data + (size_t) i * frame;
		for (unsigned ch = 0; ch < w.channels; ch++) {
			if (w.bits == 8) {
				q[ch] = (uint8_t) ((v >> 8) + 128);
			} else {
				q[ch * 2] = (uint8_t) v;
				q[ch * 2 + 1] = (uint8_t) ((uint32_t) v >> 8);
			}
		}
	}
	return out;
}

void astroTapeKept(struct Astro* o) {
	struct AstroTape* const t = &o->tape;
	if (t->marks) memset(t->marks, 0, (size_t) (t->capacity + 7) / 8 + 1);
	t->frames = t->length;
	t->changed = false;
	t->changedFrom = t->changedTo = 0;
}

bool astroTapeRunning(const struct Astro* o) {
	return o->x.motor != 0;
}

// --- The sound

// Where sample n of the frame ends: two a line, the first after 56 of its cycles, the second at its end
static int32_t sampleEnd(int32_t n) {
	return (n >> 1) * ASTRO_LINE + ((n & 1) ? ASTRO_LINE : ASTRO_LINE / 2);
}

// The output: the three tones at their volumes, and the noise at its own if its AM is on; those not
// muted (bits 0-2 tones A-C, bit 3 the noise)
static int32_t soundLevel(const struct AstroMachine* m, unsigned muted) {
	int32_t level = 0;
	if (m->tone[0] && !(muted & 1)) level += m->sound[6] & 0x0F;
	if (m->tone[1] && !(muted & 2)) level += m->sound[6] >> 4;
	if (m->tone[2] && !(muted & 4)) level += m->sound[5] & 0x0F;
	if ((m->sound[5] & 0x20) && (m->noise & 0x4000) && !(muted & 8)) level += m->sound[7] >> 4;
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

// A sample finished: the output's mean over it, less its constant part. With channels muted, what's
// heard goes through a filter of its own, kept out of the state (the machine's own always takes every
// channel, so a state is the same whatever is muted); it starts from its first sample, without a click.
static void putSample(struct Astro* o, int32_t cycles) {
	struct AstroMachine* const m = &o->m;
	int32_t const in = m->sum * SOUND_SCALE / cycles;
	m->filterOut = (int32_t) ((int64_t) m->filterOut * FILTER_POLE / 4096) + in - m->filterIn;
	m->filterIn = in;
	m->sum = 0;
	int32_t s = m->filterOut;
	if (o->muted) {
		int32_t const heard = o->heardSum * SOUND_SCALE / cycles;
		if (o->muted != o->mutedWas) {
			o->heardIn = heard;
			o->heardOut = 0;
		}
		o->heardOut = (int32_t) ((int64_t) o->heardOut * FILTER_POLE / 4096) + heard - o->heardIn;
		o->heardIn = heard;
		s = o->heardOut;
	}
	o->mutedWas = o->muted;
	o->heardSum = 0;
	if (o->soundFrames >= ASTRO_SOUND_MAX) return;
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
		m->sum += soundLevel(m, 0) * step;
		if (o->muted) o->heardSum += soundLevel(m, o->muted) * step;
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

// The expansion board's RAM byte at an address, NULL for none (for the frontend's cheats, which the
// protect switch doesn't stop)
uint8_t* astroExpRam(struct Astro* o, uint16_t a) {
	bool guarded;
	return a >= 0x5000 ? expByte(o, a, &guarded) : NULL;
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
		// The board's 6000-7FFF here instead with its range switch at 2K (note 28)
		if (o->range2k && o->board) return expRead(o, (uint16_t) (a + 0x4000));
		uint32_t const offset = a - 0x2000u;
		return offset < o->romWindow ? o->rom[offset] : cartRead(o, offset);
	}
	if (a < 0x5000) {
		ramWait(&o->m, o->m.clock - back);
		return o->m.ram[a & 0xFFF];
	}
	return o->board && !(o->range2k && (a & 0xE000) == 0x6000) ? expRead(o, a) : 0xFF;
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
	} else if (a >= 0x5000 && o->board && !(o->range2k && (a & 0xE000) == 0x6000)) {
		expWrite(o, a, v);
	} else if (a >= 0x2000 && a < 0x4000 && o->range2k && o->board) {
		expWrite(o, (uint16_t) (a + 0x4000), v);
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
		// The 300-baud box in port 3
		if (o->jack == ASTRO_JACK_300) return boxRead(o);
		return (uint8_t) (o->handle[2] & 0x1F);
	case 0x10: case 0x11: case 0x13: return (uint8_t) (o->handle[p - 0x10] & 0x1F);
	case 0x14: case 0x15: case 0x16: case 0x17: return (uint8_t) (o->keypad >> (6 * (p - 0x14)) & 0x3F);
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return o->knob[p - 0x1C];
	case 0x48: case 0x49: case 0x4A:
		// The VIPER's keyboard (not here, note 28) as if no key were pressed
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

// The 300-baud box, at the end of a line: the recorder runs while the light pen's interrupt is enabled
// (the BASIC listening)
static void box300(struct Astro* o) {
	struct AstroMachine* const m = &o->m;
	if (!(m->intControl & (INT_PEN | INT_PEN_ANY))) return;
	uint64_t const now = cycleNow(m);
	boxFollow(o, now);
	tapeUse(o, now);
}

// The Z80 up to cycle `to` with the box in: while the BASIC listens, stopping at each rise of the box's
// 19.2 kHz, for the light pen's interrupt as the box asks for it
static void boxRun(struct Astro* o, int32_t to) {
	struct AstroMachine* const m = &o->m;
	while (m->intControl & (INT_PEN | INT_PEN_ANY)) {
		uint64_t const frameAt = (uint64_t) m->frame * ASTRO_FRAME;
		uint64_t const at = boxCycle((boxCount((int64_t) o->x.boxAt) + 1) | 1);
		if (at >= frameAt + (uint64_t) to) break;
		if (at > frameAt) run(o, (int32_t) (at - frameAt));
		boxFollow(o, cycleNow(m));
	}
	run(o, to);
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
		if (o->jack == ASTRO_JACK_300) {
			boxRun(o, start + ASTRO_LINE);
		} else {
			run(o, start + ASTRO_LINE);
		}
		// The screen interrupt, as the scan finishes the interrupt line
		if (line == m->intLine && (m->intControl & INT_SCREEN)) m->irq |= IRQ_SCREEN;
		runSound(o, start + ASTRO_LINE);
		if (o->jack == ASTRO_JACK_300) box300(o);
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
	if (o->randomRam) {
		// The 4K of screen RAM, the board's RAM and the Blue RAM's INS8154's 128 bytes
		ramFillBytes(m->ram, sizeof m->ram, 0xFF, RAMFILL_MAIN);
		if (o->expRam) ramFillBytes(o->expRam, o->expSize, 0xFF, RAMFILL_EXPANSION);
		if (blueRam(o)) ramFillBytes(o->x.pioRam, sizeof o->x.pioRam, 0xFF, RAMFILL_EXTRA);
	}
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
		x->flops &= 3;
		x->count &= 0x7F;
		if (x->charge > 127 * 65536 || x->charge < -128 * 65536) x->charge = 0;
		x->sync &= 1;
		x->held &= 1;
		x->boxBefore &= 1;
		if (x->boxSent > 2) x->boxSent = 0;
		x->recording = (uint8_t) (x->recording && x->motor && o->tape.rate);
		if (o->tape.rate && x->recordedTo > tapeMost(&o->tape)) x->recording = 0;
		memset(x->pad, 0, sizeof x->pad);
	}
	astro = o;
	z80Loaded();
	// Keep a crafted state's counts in range
	if (m->clock < 0 || m->clock >= ASTRO_FRAME) m->clock = 0;
	// The tape's times are in the past, and the 300-baud box at most a full tape's time (20 minutes) and
	// its hold behind, so the box catching up can't take longer than playing one through
	uint64_t const now = cycleNow(m), most = (uint64_t) CYCLES_PER_SECOND * 1200 + ASTRO_TAPE_HOLD;
	if (o->x.boxAt > now) o->x.boxAt = now;
	if (now - o->x.boxAt > most) o->x.boxAt = now - most;
	if (o->x.tapeUsed > now) o->x.tapeUsed = now;
	if (o->x.tapeSince > now) o->x.tapeSince = now;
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
//     Hz), with an 11 Hz high-pass taking out the constant part; the same in both channels. Channel
//     Selection's switches (tones A-C, the noise) mute only what's heard: the machine's sum and filter,
//     in its state, take every voice, and what's heard has a filter of its own, so states don't change.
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
//     guard them. The range switch is from the same notes (MAME leaves it out): at 6K, where the board
//     puts its RAM; at 2K, "the expanded memory starting at $6000" answers at the cartridge's 2000
//     instead, so a program loaded there runs as a cartridge. They say no more, so: the board's 6000-
//     7FFF (whatever it has there: the 4K Blue RAM's I/O chip's bytes come to 3000) moves to 2000-3FFF,
//     and 6000-7FFF then answers nothing; the rest of the board stays where it was; the board wins over
//     a cartridge left in (on the console both would answer; a cartridge is always in the core, so its
//     ROM, bank switching and tape interface go quiet). It's a switch, moved any time, kept out of the
//     state as RAM Protect is. The R&L board's switches for each 2K aren't here (nor in MAME), nor
//     their settings known. The VIPER's keyboard isn't here either: no document of the VIPER
//     System 1 (manual, schematic) was at hand, so its keys, their layout and codes aren't known. Its
//     BASIC's routine (at 3BD6 in the cartridge's image) shows only how it's read: I/O 48H's bit 6 set
//     while a key is waiting; then nine reads of 4AH, each giving one bit in bit 0, the first eight a
//     code from its lowest bit and the ninth a flag kept with it; a write to C0H after (and after the
//     bit falls again) to let it go. The code looks like ASCII (20H and over taken as typed; under 20H
//     through a table, which keeps 0DH and turns 08H into 1FH). That isn't enough to say which keys
//     there are, what each sends or what the ninth bit is, so 48H-4AH read 0 with the
//     VIPER in, no key waiting, as MAME's unmapped ports read; else the BASIC waits for ever for a key
//     that isn't let go. Its BASIC is typed on the keypad, as the other BASICs are. Which
//     board Auto gives a cartridge is a choice: the 32K Blue RAM for the Blue RAM's BASICs, the VIPER
//     for its BASIC, the R&L board for the two games that call the BIOS before setting their stack
//     pointer (the call's return goes to FFFF).
// 29. The INS8154, as MAME has it where no data sheet was at hand: registers 00-0F read a line in bit 7
//     (port B's from 08) and written clear its output latch, 10-1F set it, 20 and 21 the ports, 22 and 23
//     their directions (1 an output), 24 the mode (kept). The strobed modes aren't here: no data sheet
//     of National's was at hand to give their lines, flags and timing, and none of the Blue RAM's known
//     uses (the recorder's line) needs one.
//     A port reads its outputs where it drives them (MAME reads 0 there). On the Blue RAM, port B's line
//     0 is the recorder's input and output (MAME's wiring); every other input reads 0. It's reset with
//     the console.
// 30. The tape interfaces: the 2000-baud BASIC's in its cartridge (MAME's map: a read of 3800-3BFF puts
//     the output high, of 3C00-3FFF low, and gives the tape's level inverted in bit 0); the Blue RAM's
//     (note 29); and the first BASIC's 300-baud box, in hand controller port 3 and the light pen's socket
//     (Bally Alley's notes). The box's decoder (note 33) gives each bit it hears in port 3's bit 0, and
//     its light pen line falls in the middle of each bit; the BASIC reads the bit in the light pen's
//     interrupt. The BASIC's own decoding sets the framing: four 1s, then a 0 start bit and 8 bits from
//     the lowest.
// 31. No interface works the recorder's motor, so the recorder runs while its interface is used (for
//     the box, while the light pen's interrupt is enabled or the BASIC saves) and half a second after; it
//     records from the interface's first change of its output (loading leaves the output alone; for the
//     box, note 32). A tape reads high past 16 of its 127 and low below -16, keeping its last level
//     between (for the box, after its input's coupling, note 33).
// 32. The box's recording is its schematic's (the 1979 "Bally BASIC Hackers Guide", appendix A, which
//     gives its circuit, parts list and board) and the BASIC's save routine (the same in the VIPER's).
//     An RC oscillator set to 38.4 kHz (19.2 kHz at the 4024's first output) clocks a 4024: its 2400 Hz,
//     1200 Hz and 300 Hz outputs. Port 3's select line (high while the Z80 reads port 12H, which enables
//     the box's 4503 buffers onto the port's bits 0 and 1) clocks a 4027 flip-flop whose J and K are the
//     300 Hz: each read toggles it while the 300 Hz is high, and it's the port's bit 1. The 300 Hz also
//     clocks the 4027's second flip-flop, which takes the first as it rises; its output picks, through
//     the 4011's NANDs, 1200 Hz (while it's 1) or 2400 Hz (0) for the recorder's MIC socket, and is the
//     printer's 300-baud serial line the guide adds. The BASIC sends each bit by the toggles' parity: it
//     waits for bit 1 to change (the first read since the 300 Hz rose), and reads once more if the level
//     before differs from the bit to send, leaving the flip-flop at the bit's inverse, then waits about
//     1.7 ms (past the 1.67 ms the 300 Hz is high). Before each byte it toggles the flip-flop to 1 (a 0
//     start bit), then sends its 8 bits from the lowest and a 1 (the stop bit); :RETURN toggles it back
//     to 0. So the box sends at 300 baud, 2400 Hz for a 1 and 1200 Hz for a 0, each bit 8 or 4 whole
//     cycles from the 300 Hz's rise: the inverse of what the BASIC's loader reads. The tape gets the
//     listing as text (:PRINT; LIST), and the :RETURN typed after it, which ends the loading. Choices:
//     the box's counter starts at power with the console's, its flip-flops at 0 (2400 Hz); the recorder
//     records (as its user would press record) once the BASIC sends bytes, not while it's listening for
//     the tape (boxRead), as if started 2 s before the first byte (the box sends 2400 Hz while idle); each
//     sample takes the tone's level over its time (note at boxLevel). The box's bit 1 being the
//     flip-flop, the BASIC's start and :RETURN, which toggle it to 0, may wait up to 1/300 s for it.
//     MAME's box can't save.
// 33. The box's decoder is its schematic's too (the guide's appendix A; the parts list gives the values).
//     The tape comes through a 0.1 uF capacitor and 10K into a squarer (two of the 4572's inverters, the
//     first held at its midpoint by 100K, the pair with 1M of positive feedback). The 4015's two shift
//     registers, chained into eight stages, take the square wave on each rise of the counter's 19.2 kHz.
//     Three of the 4070's XORs look at the stages: the second against the third and the sixth against
//     the seventh (an edge passing, either way), and the first against the eighth (the level 7 steps
//     apart). The 4572's NOR of the first two falls whenever an edge reaches either place: an edge of
//     2400 Hz (4 steps a half cycle) reaches the sixth as the next reaches the second, so the NOR falls
//     once a half cycle; one of 1200 Hz (8 steps) reaches them 4 steps apart, so twice a half cycle. It
//     falls at 4800 Hz for both tones. As it falls it clocks the 4024 (the decoder's counter), and through
//     an inverter the 4013's first flip-flop, which takes the third XOR: 0 within a 2400 Hz tone, 1 within
//     1200 Hz. The 4013's second flip-flop takes the first on the 19.2 kHz's next rise; its inverse is the
//     port's bit 0 through a 4503 buffer (1 for 2400 Hz, a 1 bit). The fourth XOR, of the two flip-flops,
//     holds the counter reset while they differ, so the counter starts again at each change of tone. The
//     counter's fourth output (8 of 4800 Hz, 1/600 s), inverted by the 4572's NAND (its inputs tied) and
//     buffered, is the light pen's line: it falls in the middle of the bit after a change of tone, and
//     each 1/300 s after while the tone stays (a run of the same bits). Its third output only lights the
//     LED (through a one-shot). The light pen's interrupt is asked for as the line falls (the handbook:
//     the scan address is saved when LIGHT PEN# goes low), with the pixel taken as 0 (where the beam is
//     isn't modelled; the BASIC doesn't read it); while the BASIC listens the Z80 stops at each rise of
//     the 19.2 kHz so the interrupt comes when the box asks for it. Choices: the decoder starts at power
//     with its stages, flip-flops and counter at 0; the squarer's thresholds are the other interfaces'
//     (the 1M against the 10K puts its hysteresis about 25 mV either side, but a tape's level in volts
//     isn't known); a tape's samples are joined by straight lines as it plays; the squarer's own delay
//     is left out; when a tone change and the count's step to 8 come on the same fall of the NOR, the
//     reset (an inverter, a flip-flop and an XOR) is taken to beat the count's ripple through four of
//     the 4024's stages, so no interrupt is asked for. MAME
//     models the box by counting the tone's rising edges at 48 kHz, so it reads a tape only one way up.
