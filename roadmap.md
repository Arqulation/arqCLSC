# arqCLSC roadmap

Where the core stands, and what's left, in the order it's to be done. The README's Known gaps say
in detail what each console lacks; this file says what's to be done about it.

## Where it stands

Every console planned runs on main: the Intellivision (with the ECS, the Intellivoice, the JLP
board and the Keyboard Component), the Odyssey² and Videopac (with The Voice, the Chess Module, the
Videopac+, the C52, the Jopac, the Odyssey³ and the Home Computer Module), the Adventure Vision,
the Arcadia 2001 and VC 4000 families, the PV-1000, the Channel F, the Astrocade (with its light
pen), the Studio II (with the MPT-02 family and the Visicom), the Vectrex (with the 3D Imager, the
light pen, cartridge RAM and overlays) and the Super Cassette Vision. Each passes its runner's
checks, coretest's state replay (under the sanitizers too), the same pictures and sound on x86 and
ARM, optcheck and lrdesc.

There's no versioned release yet, only the nightly.

## 1. Finish the Cassette Vision

On the branch `cassette-vision-wip`. The uPD777 in each cartridge is written from its designer's
design note; all eleven of MAME's dumps boot and play. Before it goes to main:

- The numbered notes at the end of `src/cv/cv.c` (the comments already cite some), saying what
  follows the design note, what's inferred from the games (the sprite compare that ignores PRIO)
  and where it differs from MAME.
- The README: what it runs, its controls, its gaps and its credits.
- The checks every console has: the sanitizers, x86 against ARM, coretest's replay, lrdesc,
  optcheck, and its speed on the RG353M.
- Code lines kept within 100 columns.

## 2. Channel F

The Fairchild Channel F runs on main: the F8, the video RAM, the three tones and the beeper, every
kind of cartridge (ROM, the 2102's RAM, the 3853 with 2K and the multicarts) and the European
consoles' clock and lines. What's left for it:

- The wait a real console needs after each write to the video RAM: a game that writes too soon
  leaves gaps there, where here every write lands at once.
- The picture drawn as the beam reaches each pixel, not a row at a time.
- The 3851 PSUs' and the 3853's timers and interrupts (no known game uses them yet, but homebrew
  may).
- The tones' decay and the beeper's shortest sound measured on a console, in place of MAME's
  measurement and estimate.
- Achievements that see the cartridge's RAM as well as the F8's 64 bytes of scratchpad.

## 3. Speed

- Vectrex: games without accessories run 2.4% slower through the core on the RG353M than before
  the 3D Imager and light pen came in. It isn't the overlay; the cause is still to be found.
- Each console's frame on the RG353M, old against new, before every release, as for this round.

## 4. First release

A versioned release with the core for x86-64 and 64-bit ARM Linux, the AppImages and the APK, once
the Cassette Vision is in and the speed checks are clean.

## 5. Choices waiting on Jake

- The Keyboard Component's tape drive: build it from the collectors' notes on the tape format,
  with no published tape to check it against (only a save and load of our own), or leave it out.
- Odyssey²: whether Auto should pick the Jopac for Brandt's Videopac+ games (they then show the
  Jopac's RGB colours), whether the Jopac should show RGB colours at all, the C52 being chosen by
  hand only, and where the Odyssey³'s `-` and `=` go on the computer's keyboard.

## 6. Hardware not there yet

- Intellivision: the LTO Flash's own mapper; the PAL console's colours.
- Home Computer Module: the 32K RAM upgrade; keeping recordings made on tapes added through disk
  control.
- Arcadia 2001: the Palladium's and the other clones' extra keys.
- Astrocade: the commercial machine, the bank-switched 256K and 512K cartridges, the cassette
  interface and the expansion port's RAM and I/O.
- Vectrex: a light pen in the first controller port.
- The app's netplay with RetroArch, not only with another arq_clsc.

## 7. Accuracy that needs a document or a measurement

These follow MAME or a guess for want of a source, and change only when one is found:

- Odyssey²: the PAL console's character height and sound; The Voice against a real module.
- Videopac+, C52, Jopac, Odyssey³ and the Home Computer Module: no Philips or Brandt document.
- Adventure Vision: the mirror's speed, its sync pulse and the LEDs' decay.
- Arcadia 2001: the UVI's own font (never dumped) and the PAL machines' timing.
- VC 4000: the 2621's vertical reset, bit 5 of 1E80 and the dimmer screen and bars.
- PV-1000: the controllers' delay, the Z80's clock and the display's mid-line noise.
- Astrocade: the light pen's reach; the sound's noise and vibrato and the palette.
- Studio II: the beeper; whether the three homebrew games' white frames show on a console. MPT-02:
  how CON is wired (white on blue or black dots for the games that never write the colour RAM) and
  the window's place. Visicom: anything of Toshiba's.
- Vectrex: the 3D Imager's motor line and speed; the light pen's reach and glow; whether RAM
  cartridges had batteries.
- Super Cassette Vision: the European console's timing; the CPU's video RAM accesses placed to the
  clock rather than the instruction.
