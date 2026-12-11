/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 6522 VIA's workings (m6522.h has its state), from Rockwell's R6522 data sheet: Figure 5 to 8 for
// the ports, 9 to 11 for the handshakes, 12 to 19 for the timers, 20 to 28 for the shift register, 29 and
// 30 for the interrupts, and the RES pin's description for a reset. Included by each machine after it
// defines:
//   M6522_NAME(x)              a prefix for the functions made here (e.g. vxVia##x)
//   M6522_BUS                  the type passed through to the pins (the machine)
//   M6522_PORT_A_IN(m)         (optional) what's on the PA lines from outside: a 0 pulls a line low.
//                              0xFF, nothing pulling, by default
//   M6522_PORT_B_IN(m)         (optional) the same for PB
//   M6522_PORT_A_OUT(m, v, at) (optional) PA's lines changed: the outputs as driven, the inputs as 1
//   M6522_PORT_B_OUT(m, v, at) (optional) the same for PB, PB7 as timer 1 drives it when it does
//   M6522_CA2_OUT(m, l, at)    (optional) CA2's level changed (1 when it's an input)
//   M6522_CB1_OUT(m, l, at)    (optional) CB1's level as the shift clock changed (1 when it's an input)
//   M6522_CB2_OUT(m, l, at)    (optional) CB2's level changed (1 when it's an input)
// where at is the cycle of the change: 0 for a register access, else the cycle into the current Run (1
// its first). It gets M6522_NAME(Power)(v), M6522_NAME(Reset)(m, v), M6522_NAME(Read)(m, v, r) and
// M6522_NAME(Write)(m, v, r, value) for register r (0-15), M6522_NAME(Run)(m, v, cycles) to run the
// timers and the shift register on through that many cycles of phase 2, M6522_NAME(InCa1), InCa2, InCb1
// and InCb2 (m, v, level) for a control line driven from outside, M6522_NAME(InPb6)(v, level, was)
// for timer 2's pulse counting (PB6's level now and before), M6522_NAME(Irq)(v): whether IRQ is
// asserted, M6522_NAME(OutA)(v) and so on: the outputs as they stand, and M6522_NAME(Loaded)(v), after
// a save state is put back. Its pins follow the registers' accesses at once; a machine that times its
// pins to the cycle runs the chip up to each access first.
//
// Time: a timer written (its high-order counter) holds the value written for the cycle after the
// write, then counts down a cycle at a time; it times out as it counts down past 0, its interrupt flag
// set then: N + 2 cycles after the write (the data sheet's N + 1.5, rounded to the cycle). Timer 1
// free-running reloads from its latches as it times out, so N + 2 cycles a period. The shift register
// under phase 2 puts each bit on CB2 two cycles after the one before (CB1 low a cycle, high a cycle),
// the first two cycles after the access that starts it; its flag is set with CB1's eighth rise. Under
// timer 2, each half of CB1's clock is T2's low-order latch plus 2 cycles.

#ifndef M6522_PORT_A_IN
#define M6522_PORT_A_IN(m) 0xFF
#endif
#ifndef M6522_PORT_B_IN
#define M6522_PORT_B_IN(m) 0xFF
#endif
#ifndef M6522_PORT_A_OUT
#define M6522_PORT_A_OUT(m, v, at) ((void) 0)
#endif
#ifndef M6522_PORT_B_OUT
#define M6522_PORT_B_OUT(m, v, at) ((void) 0)
#endif
#ifndef M6522_CA2_OUT
#define M6522_CA2_OUT(m, l, at) ((void) 0)
#endif
#ifndef M6522_CB1_OUT
#define M6522_CB1_OUT(m, l, at) ((void) 0)
#endif
#ifndef M6522_CB2_OUT
#define M6522_CB2_OUT(m, l, at) ((void) 0)
#endif

#include <limits.h>
#include <stdbool.h>
#include <string.h>

// The shift register's mode (ACR bits 4-2): disabled; in under T2, phase 2 or CB1; out free-running at
// T2's rate; out under T2, phase 2 or CB1
enum { M6522_SR_OFF, M6522_SR_IN_T2, M6522_SR_IN_PHI2, M6522_SR_IN_CB1, M6522_SR_FREE, M6522_SR_OUT_T2,
	M6522_SR_OUT_PHI2, M6522_SR_OUT_CB1 };

static inline unsigned M6522_NAME(SrMode)(const struct M6522* v) {
	return (v->acr >> 2) & 7;
}

// Whether the shift register's mode makes its own clock on CB1 (under T2 or phase 2)
static inline bool M6522_NAME(SrClocked)(unsigned mode) {
	return mode != M6522_SR_OFF && mode != M6522_SR_IN_CB1 && mode != M6522_SR_OUT_CB1;
}

// The interrupt flags with set set and clear cleared, and bit 7 for any set that's enabled
static inline void M6522_NAME(Flag)(struct M6522* v, unsigned set, unsigned clear) {
	unsigned const flags = (v->ifr | set) & ~clear & 0x7Fu;
	v->ifr = (uint8_t) (flags | ((flags & v->ier) ? M6522_IRQ : 0));
}

static inline bool M6522_NAME(Irq)(const struct M6522* v) {
	return (v->ifr & M6522_IRQ) != 0;
}

// The outputs: PA and PB as driven (the inputs as 1), PB7 timer 1's when ACR bit 7 and DDRB bit 7 are
// both set (the data sheet: both must be for PB7 to be the timer's output)
static inline uint8_t M6522_NAME(OutA)(const struct M6522* v) {
	return (uint8_t) ((v->ora & v->ddra) | ~v->ddra);
}

static inline uint8_t M6522_NAME(OutB)(const struct M6522* v) {
	uint8_t pb = (uint8_t) ((v->orb & v->ddrb) | ~v->ddrb);
	if (v->acr & v->ddrb & 0x80) {
		pb = (uint8_t) ((pb & 0x7F) | v->pb7 << 7);
	}
	return pb;
}

// CA2 by PCR bits 3-1: an input (0-3), the handshake or pulse output, held low, held high
static inline unsigned M6522_NAME(OutCa2)(const struct M6522* v) {
	unsigned const mode = (v->pcr >> 1) & 7;
	return mode < 4 ? 1u : mode == 6 ? 0u : mode == 7 ? 1u : v->ca2Hs;
}

static inline unsigned M6522_NAME(OutCb1)(const struct M6522* v) {
	return M6522_NAME(SrClocked)(M6522_NAME(SrMode)(v)) ? v->cb1Out : 1u;
}

// CB2: the shift register's when it shifts out, an input when it shifts in, else as PCR bits 7-5 say
static inline unsigned M6522_NAME(OutCb2)(const struct M6522* v) {
	unsigned const sr = M6522_NAME(SrMode)(v), mode = (v->pcr >> 5) & 7;
	if (sr >= M6522_SR_FREE) {
		return v->srOut;
	}
	if (sr != M6522_SR_OFF) {
		return 1;
	}
	return mode < 4 ? 1u : mode == 6 ? 0u : mode == 7 ? 1u : v->cb2Hs;
}

// Every output in one word, to see what an access or a cycle changed
static inline uint32_t M6522_NAME(Pins)(const struct M6522* v) {
	return (uint32_t) M6522_NAME(OutA)(v) | (uint32_t) M6522_NAME(OutB)(v) << 8 | M6522_NAME(OutCa2)(v) << 16
		| M6522_NAME(OutCb1)(v) << 17 | M6522_NAME(OutCb2)(v) << 18;
}

static inline void M6522_NAME(Notify)(M6522_BUS* m, const struct M6522* v, uint32_t before, int at) {
	uint32_t const now = M6522_NAME(Pins)(v), changed = now ^ before;
	(void) m;
	(void) at;
	if (!changed) {
		return;
	}
	if (changed & 0xFF) {
		M6522_PORT_A_OUT(m, (uint8_t) now, at);
	}
	if (changed & 0xFF00) {
		M6522_PORT_B_OUT(m, (uint8_t) (now >> 8), at);
	}
	if (changed & 0x10000) {
		M6522_CA2_OUT(m, (now >> 16) & 1, at);
	}
	if (changed & 0x20000) {
		M6522_CB1_OUT(m, (now >> 17) & 1, at);
	}
	if (changed & 0x40000) {
		M6522_CB2_OUT(m, (now >> 18) & 1, at);
	}
}

// Whether CA2's or CB2's interrupt is independent (PCR's 001 or 011), so not cleared by the port's access
static inline bool M6522_NAME(Ca2Independent)(const struct M6522* v) {
	return (v->pcr & 0x0A) == 0x02;
}

static inline bool M6522_NAME(Cb2Independent)(const struct M6522* v) {
	return (v->pcr & 0xA0) == 0x20;
}

// A read or write of the shift register starts it: its own clock's 16 edges, or 8 bits of CB1's
static inline void M6522_NAME(StartShift)(struct M6522* v) {
	unsigned const mode = M6522_NAME(SrMode)(v);
	v->cb1Out = 1;
	if (mode == M6522_SR_IN_PHI2 || mode == M6522_SR_OUT_PHI2) {
		v->srEdges = 16;
		v->srWait = 2;
	} else if (M6522_NAME(SrClocked)(mode)) {
		v->srEdges = 16;
		v->srWait = (uint16_t) (v->t2Latch + 2);
	} else {
		v->srEdges = mode == M6522_SR_OFF ? 0 : 8;
	}
}

// One edge of the shift register's own clock: a bit out on CB2 as CB1 falls, or in from CB2 as it rises
// (the bit out goes round into bit 0, Figure 20's note 1); the flag with the 16th edge, but never in
// the free-running mode, which goes on
static inline void M6522_NAME(ShiftEdge)(struct M6522* v) {
	unsigned const mode = M6522_NAME(SrMode)(v);
	v->cb1Out ^= 1;
	if (!v->cb1Out) {
		if (mode >= M6522_SR_FREE) {
			v->srOut = v->sr >> 7;
			v->sr = (uint8_t) (v->sr << 1 | v->srOut);
		}
	} else if (mode < M6522_SR_FREE) {
		v->sr = (uint8_t) (v->sr << 1 | (v->cb2 & 1));
	}
	if (--v->srEdges == 0) {
		if (mode == M6522_SR_FREE) {
			v->srEdges = 16;
		} else {
			M6522_NAME(Flag)(v, M6522_SR, 0);
		}
	}
	v->srWait = (mode == M6522_SR_IN_PHI2 || mode == M6522_SR_OUT_PHI2) ? 1 : (uint16_t) (v->t2Latch + 2);
}

// Cycles until something happens that isn't only a count going down: a timer timing out that sets a
// flag or reloads, a shift clock edge, a pulse ending. INT_MAX for none.
static inline int M6522_NAME(NextEvent)(const struct M6522* v) {
	int next = INT_MAX;
	if ((v->acr & 0x40) || v->t1Armed) {
		next = v->t1 + 1 + v->t1Load;
	}
	if (!(v->acr & 0x20) && v->t2Armed) {
		int const t2 = v->t2 + 1 + v->t2Load;
		next = t2 < next ? t2 : next;
	}
	if (v->srEdges && M6522_NAME(SrClocked)(M6522_NAME(SrMode)(v)) && v->srWait < next) {
		next = v->srWait;
	}
	if (v->ca2Pulse | v->cb2Pulse) {
		next = 1;
	}
	return next;
}

// n cycles in which nothing but counting happens
static inline void M6522_NAME(Advance)(struct M6522* v, int n) {
	unsigned d = (unsigned) n;
	if (v->t1Load) {
		v->t1Load = 0;
		d--;
	}
	v->t1 = (uint16_t) (v->t1 - d);
	if (!(v->acr & 0x20)) {
		d = (unsigned) n;
		if (v->t2Load) {
			v->t2Load = 0;
			d--;
		}
		v->t2 = (uint16_t) (v->t2 - d);
	}
	if (v->srEdges && M6522_NAME(SrClocked)(M6522_NAME(SrMode)(v))) {
		v->srWait = (uint16_t) (v->srWait - n);
	}
}

// One cycle, cycle at of the run, with whatever it brings
static void M6522_NAME(Cycle)(M6522_BUS* m, struct M6522* v, int at) {
	uint32_t const before = M6522_NAME(Pins)(v);
	if (v->t1Load) {
		v->t1Load = 0;
	} else if (v->t1-- == 0) {
		if (v->acr & 0x40) {
			// Free-running: the flag each time, PB7 turned over, the latches into the counter
			M6522_NAME(Flag)(v, M6522_T1, 0);
			v->pb7 ^= 1;
			v->t1 = v->t1Latch;
			v->t1Load = 1;
		} else if (v->t1Armed) {
			// One-shot: the flag and PB7 high once; the counter goes on down
			M6522_NAME(Flag)(v, M6522_T1, 0);
			v->t1Armed = 0;
			v->pb7 = 1;
		}
	}
	if (!(v->acr & 0x20)) {
		if (v->t2Load) {
			v->t2Load = 0;
		} else if (v->t2-- == 0 && v->t2Armed) {
			M6522_NAME(Flag)(v, M6522_T2, 0);
			v->t2Armed = 0;
		}
	}
	if (v->srEdges && M6522_NAME(SrClocked)(M6522_NAME(SrMode)(v)) && --v->srWait == 0) {
		M6522_NAME(ShiftEdge)(v);
	}
	if (v->ca2Pulse) {
		v->ca2Pulse = 0;
		v->ca2Hs = 1;
	}
	if (v->cb2Pulse) {
		v->cb2Pulse = 0;
		v->cb2Hs = 1;
	}
	M6522_NAME(Notify)(m, v, before, at);
}

static inline void M6522_NAME(Run)(M6522_BUS* m, struct M6522* v, int cycles) {
	int at = 0;
	while (cycles > 0) {
		int const next = M6522_NAME(NextEvent)(v);
		if (next > cycles) {
			M6522_NAME(Advance)(v, cycles);
			return;
		}
		if (next > 1) {
			M6522_NAME(Advance)(v, next - 1);
		}
		at += next;
		cycles -= next;
		M6522_NAME(Cycle)(m, v, at);
	}
}

static __attribute__((unused)) uint8_t M6522_NAME(Read)(M6522_BUS* m, struct M6522* v, unsigned r) {
	uint32_t const before = M6522_NAME(Pins)(v);
	unsigned value;
	switch (r & 15) {
	case 0: { // IRB: the output register's bits for outputs (PB7 timer 1's when it drives it), the pins (or
		// their latch) for inputs; CB1's flag cleared, CB2's unless independent
		unsigned const in = (v->acr & 2) ? v->latchB : (unsigned) (M6522_PORT_B_IN(m));
		value = (v->orb & v->ddrb) | (in & ~v->ddrb);
		if (v->acr & v->ddrb & 0x80) {
			value = (value & 0x7F) | (unsigned) v->pb7 << 7;
		}
		M6522_NAME(Flag)(v, 0, M6522_CB1 | (M6522_NAME(Cb2Independent)(v) ? 0 : M6522_CB2));
		break;
	}
	case 1: { // IRA: the pins (or their latch), outputs and inputs alike; the flags cleared, CA2's
		// handshake or pulse started
		value = (v->acr & 1) ? v->latchA : (unsigned) (M6522_PORT_A_IN(m)) & M6522_NAME(OutA)(v);
		M6522_NAME(Flag)(v, 0, M6522_CA1 | (M6522_NAME(Ca2Independent)(v) ? 0 : M6522_CA2));
		if ((v->pcr & 0x0C) == 0x08) {
			v->ca2Hs = 0;
			v->ca2Pulse = (v->pcr & 0x02) != 0;
		}
		break;
	}
	case 15: // IRA without the handshake
		value = (v->acr & 1) ? v->latchA : (unsigned) (M6522_PORT_A_IN(m)) & M6522_NAME(OutA)(v);
		break;
	case 2:
		value = v->ddrb;
		break;
	case 3:
		value = v->ddra;
		break;
	case 4: // Timer 1's low-order counter, its flag cleared
		value = v->t1 & 0xFF;
		M6522_NAME(Flag)(v, 0, M6522_T1);
		break;
	case 5:
		value = v->t1 >> 8;
		break;
	case 6:
		value = v->t1Latch & 0xFF;
		break;
	case 7:
		value = v->t1Latch >> 8;
		break;
	case 8: // Timer 2's low-order counter, its flag cleared
		value = v->t2 & 0xFF;
		M6522_NAME(Flag)(v, 0, M6522_T2);
		break;
	case 9:
		value = v->t2 >> 8;
		break;
	case 10: // The shift register, its flag cleared and the shifting started
		value = v->sr;
		M6522_NAME(Flag)(v, 0, M6522_SR);
		M6522_NAME(StartShift)(v);
		break;
	case 11:
		value = v->acr;
		break;
	case 12:
		value = v->pcr;
		break;
	case 13:
		value = v->ifr;
		break;
	default: // IER: bit 7 reads 1
		value = v->ier | 0x80u;
		break;
	}
	M6522_NAME(Notify)(m, v, before, 0);
	return (uint8_t) value;
}

static __attribute__((unused)) void M6522_NAME(Write)(M6522_BUS* m, struct M6522* v, unsigned r, uint8_t value) {
	uint32_t const before = M6522_NAME(Pins)(v);
	switch (r & 15) {
	case 0: // ORB: CB1's flag cleared, CB2's unless independent, CB2's handshake or pulse started
		v->orb = value;
		M6522_NAME(Flag)(v, 0, M6522_CB1 | (M6522_NAME(Cb2Independent)(v) ? 0 : M6522_CB2));
		if ((v->pcr & 0xC0) == 0x80) {
			v->cb2Hs = 0;
			v->cb2Pulse = (v->pcr & 0x20) != 0;
		}
		break;
	case 1: // ORA, the same with CA1 and CA2
		v->ora = value;
		M6522_NAME(Flag)(v, 0, M6522_CA1 | (M6522_NAME(Ca2Independent)(v) ? 0 : M6522_CA2));
		if ((v->pcr & 0x0C) == 0x08) {
			v->ca2Hs = 0;
			v->ca2Pulse = (v->pcr & 0x02) != 0;
		}
		break;
	case 15:
		v->ora = value;
		break;
	case 2:
		v->ddrb = value;
		break;
	case 3:
		v->ddra = value;
		break;
	case 4:
	case 6: // Timer 1's low-order latch
		v->t1Latch = (uint16_t) ((v->t1Latch & 0xFF00) | value);
		break;
	case 7: // Its high-order latch, the flag cleared, the counter left
		v->t1Latch = (uint16_t) ((v->t1Latch & 0x00FF) | value << 8);
		M6522_NAME(Flag)(v, 0, M6522_T1);
		break;
	case 5: // Its high-order counter: the latches into the counter, the flag cleared, PB7 low until the
		// time-out
		v->t1Latch = (uint16_t) ((v->t1Latch & 0x00FF) | value << 8);
		v->t1 = v->t1Latch;
		v->t1Load = 1;
		v->t1Armed = 1;
		v->pb7 = 0;
		M6522_NAME(Flag)(v, 0, M6522_T1);
		break;
	case 8: // Timer 2's low-order latch
		v->t2Latch = value;
		break;
	case 9: // Its high-order counter: the low-order latch with it into the counter, the flag cleared
		v->t2 = (uint16_t) (v->t2Latch | value << 8);
		v->t2Load = (v->acr & 0x20) ? 0 : 1;
		v->t2Armed = 1;
		M6522_NAME(Flag)(v, 0, M6522_T2);
		break;
	case 10:
		v->sr = value;
		M6522_NAME(Flag)(v, 0, M6522_SR);
		M6522_NAME(StartShift)(v);
		break;
	case 11: {
		unsigned const was = M6522_NAME(SrMode)(v);
		v->acr = value;
		unsigned const mode = M6522_NAME(SrMode)(v);
		// A clock of its own stops when the mode no longer makes one; disabled, the flag is held at 0
		if (mode != was && !M6522_NAME(SrClocked)(mode)) {
			v->srEdges = 0;
			v->cb1Out = 1;
		}
		if (mode == M6522_SR_OFF) {
			M6522_NAME(Flag)(v, 0, M6522_SR);
		}
		break;
	}
	case 12:
		v->pcr = value;
		break;
	case 13: // A 1 clears its flag
		M6522_NAME(Flag)(v, 0, value);
		break;
	default: // IER: bit 7 says whether the 1s set or clear their enables
		v->ier = (uint8_t) ((value & 0x80) ? (v->ier | (value & 0x7F)) : (v->ier & ~value & 0x7F));
		M6522_NAME(Flag)(v, 0, 0);
		break;
	}
	M6522_NAME(Notify)(m, v, before, 0);
}

// CA1 from outside: its active edge (PCR bit 0: 1 rising) latches PA when latching is on, sets the flag
// and ends CA2's handshake
static __attribute__((unused)) void M6522_NAME(InCa1)(M6522_BUS* m, struct M6522* v, unsigned level) {
	level &= 1;
	if (level == v->ca1) {
		return;
	}
	uint32_t const before = M6522_NAME(Pins)(v);
	v->ca1 = (uint8_t) level;
	if (level == (v->pcr & 1u)) {
		if (v->acr & 1) {
			v->latchA = (uint8_t) ((unsigned) (M6522_PORT_A_IN(m)) & M6522_NAME(OutA)(v));
		}
		M6522_NAME(Flag)(v, M6522_CA1, 0);
		if ((v->pcr & 0x0E) == 0x08) {
			v->ca2Hs = 1;
		}
	}
	M6522_NAME(Notify)(m, v, before, 0);
}

// CA2 from outside, as an input: its active edge (PCR bit 2: 1 rising) sets the flag
static __attribute__((unused)) void M6522_NAME(InCa2)(M6522_BUS* m, struct M6522* v, unsigned level) {
	(void) m;
	level &= 1;
	if (level == v->ca2) {
		return;
	}
	v->ca2 = (uint8_t) level;
	if (!(v->pcr & 0x08) && level == ((v->pcr >> 2) & 1u)) {
		M6522_NAME(Flag)(v, M6522_CA2, 0);
	}
}

// CB1 from outside: as CA1 for port B, and the shift register's clock in its CB1 modes (and with it
// disabled): a bit in as it rises, out as it falls
static __attribute__((unused)) void M6522_NAME(InCb1)(M6522_BUS* m, struct M6522* v, unsigned level) {
	level &= 1;
	if (level == v->cb1) {
		return;
	}
	uint32_t const before = M6522_NAME(Pins)(v);
	v->cb1 = (uint8_t) level;
	if (level == ((v->pcr >> 4) & 1u)) {
		if (v->acr & 2) {
			v->latchB = (uint8_t) M6522_PORT_B_IN(m);
		}
		M6522_NAME(Flag)(v, M6522_CB1, 0);
		if ((v->pcr & 0xE0) == 0x80) {
			v->cb2Hs = 1;
		}
	}
	unsigned const mode = M6522_NAME(SrMode)(v);
	if (level && (mode == M6522_SR_OFF || (mode == M6522_SR_IN_CB1 && v->srEdges))) {
		v->sr = (uint8_t) (v->sr << 1 | (v->cb2 & 1));
		if (mode == M6522_SR_IN_CB1 && --v->srEdges == 0) {
			M6522_NAME(Flag)(v, M6522_SR, 0);
		}
	} else if (!level && mode == M6522_SR_OUT_CB1) {
		v->srOut = v->sr >> 7;
		v->sr = (uint8_t) (v->sr << 1 | v->srOut);
		if (!v->srEdges || --v->srEdges == 0) {
			M6522_NAME(Flag)(v, M6522_SR, 0);
			v->srEdges = 8;
		}
	}
	M6522_NAME(Notify)(m, v, before, 0);
}

// CB2 from outside, as an input, and the shift register's data in
static __attribute__((unused)) void M6522_NAME(InCb2)(M6522_BUS* m, struct M6522* v, unsigned level) {
	(void) m;
	level &= 1;
	if (level == v->cb2) {
		return;
	}
	v->cb2 = (uint8_t) level;
	if (!(v->pcr & 0x80) && level == ((v->pcr >> 6) & 1u)) {
		M6522_NAME(Flag)(v, M6522_CB2, 0);
	}
}

// PB6's level from outside: timer 2 counting its pulses (ACR bit 5) counts down as it falls, and times
// out as it counts down past 0
static __attribute__((unused)) void M6522_NAME(InPb6)(struct M6522* v, unsigned level, unsigned was) {
	if ((v->acr & 0x20) && was && !level && v->t2-- == 0 && v->t2Armed) {
		M6522_NAME(Flag)(v, M6522_T2, 0);
		v->t2Armed = 0;
	}
}

// RES: every register but the timers' counters and latches and the shift register cleared, the ports
// inputs, and the timers, the shift register and the interrupts stopped
static __attribute__((cold, unused)) void M6522_NAME(Reset)(M6522_BUS* m, struct M6522* v) {
	uint32_t const before = M6522_NAME(Pins)(v);
	v->ora = v->orb = v->ddra = v->ddrb = 0;
	v->latchA = v->latchB = 0;
	v->acr = v->pcr = v->ifr = v->ier = 0;
	v->t1Armed = v->t2Armed = 0;
	v->t1Load = v->t2Load = 0;
	v->srEdges = 0;
	v->srWait = 0;
	v->pb7 = 1;
	v->ca2Hs = v->cb2Hs = 1;
	v->ca2Pulse = v->cb2Pulse = 0;
	v->cb1Out = 1;
	M6522_NAME(Notify)(m, v, before, 0);
}

// Power: the counters and latches at all ones (the data sheet doesn't say what they hold), the input
// lines high; then a reset, without telling the machine (whose outputs start from OutA and the rest)
static __attribute__((cold, unused)) void M6522_NAME(Power)(struct M6522* v) {
	memset(v, 0, sizeof(*v));
	v->t1 = v->t1Latch = v->t2 = 0xFFFF;
	v->t2Latch = 0xFF;
	v->ca1 = v->ca2 = v->cb1 = v->cb2 = 1;
	v->pb7 = 1;
	v->ca2Hs = v->cb2Hs = 1;
	v->cb1Out = 1;
}

// After a save state is put back into v: what a crafted state could leave out of range brought back
// (each flag 0 or 1, the shift's counts in range, IFR's bit 7 as its flags say); a state the chip saved
// stays as it was
static __attribute__((cold, unused)) void M6522_NAME(Loaded)(struct M6522* v) {
	uint8_t* const bits[] = {
		&v->t1Load, &v->t2Load, &v->t1Armed, &v->t2Armed, &v->pb7, &v->ca1, &v->ca2, &v->cb1, &v->cb2,
		&v->ca2Hs, &v->cb2Hs, &v->ca2Pulse, &v->cb2Pulse, &v->cb1Out, &v->srOut,
	};
	for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
		*bits[i] &= 1;
	}
	if (v->srEdges > 16) {
		v->srEdges = 0;
	}
	if (v->srEdges && M6522_NAME(SrClocked)(M6522_NAME(SrMode)(v)) && (v->srWait < 1 || v->srWait > 257)) {
		v->srWait = 1;
	}
	v->ier &= 0x7F;
	M6522_NAME(Flag)(v, 0, 0);
}

// Notes on where the data sheet leaves a choice, and where MAME's 6522 (0.289) differs from it:
// 1. A timer times out N + 2 cycles after its high-order counter is written (Figures 15 and 18 give
//    N + 1.5; the flag is seen from the next whole cycle), and timer 1 free-running every N + 2 (Figure
//    16). MAME's take N + 3 (its IFR_DELAY of 3), from the write and a period.
// 2. PB7 is timer 1's output only with both ACR bit 7 and DDRB bit 7 set, as the data sheet says; MAME
//    lets ACR bit 7 alone do it.
// 3. Writing T1L-H clears timer 1's flag, as Figure 29 and the free-running mode's text say, and as MAME
//    does.
// 4. IRA reads the pins, outputs included (Figure 6): what the chip drives ANDed with what pulls from
//    outside (M6522_PORT_A_IN). With latching on it reads the latch whatever the flag says (Figure 6);
//    MAME reads the latch only while CA1's flag is set.
// 5. With the shift register shifting out (modes 4-7), CB2 is its data whatever PCR says; MAME lets a
//    PCR write set CB2 until the next bit goes out. Shifting in (modes 1-3), CB2 is an input, seen by
//    the machine as 1.
// 6. Under phase 2 the first bit is on CB2 two cycles after the access, each next two after (Figure 27),
//    the flag with CB1's last rise; MAME's first comes three cycles after a write. Under T2 each half
//    of the clock is T2's low-order latch plus 2 cycles (Figures 22, 25, 26), as MAME has it; timer 2
//    itself goes on as a timer meanwhile, which the data sheet doesn't say.
// 7. The shift register's flag in the free-running mode (4) is never set (the data sheet: its counter
//    is disabled), as in MAME.
// 8. A control line that's an input is seen by the machine as 1, as a line nothing drives low.
// 9. Power-on: the data sheet doesn't say what the counters, latches and shift register hold; they
//    start at all ones (MAME's start at its own values) and stopped.
// 10. Disabled (mode 0), the shift register still shifts CB2 in on each rise of CB1, its flag held at 0,
//     as the data sheet's mode 0 text says. Shifting in under CB1 (mode 3) stops after 8 bits until the
//     register is read or written again; shifting out under CB1 (mode 7) goes on, the flag set every 8
//     (the data sheet's mode 3 and mode 7 texts).

#undef M6522_PORT_A_IN
#undef M6522_PORT_B_IN
#undef M6522_PORT_A_OUT
#undef M6522_PORT_B_OUT
#undef M6522_CA2_OUT
#undef M6522_CB1_OUT
#undef M6522_CB2_OUT
