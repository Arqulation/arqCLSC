# arqCLSC roadmap

Where the core stands, and what's left, in the order it's to be done. The README's Known gaps say
in detail what each console lacks; this file says what's to be done about it.

## Where it stands

Every console planned runs on main: the Intellivision (with the ECS, the Intellivoice, the JLP board
and the Keyboard Component), the Odyssey² and Videopac (with The Voice, the Chess Module, the
Videopac+, the C52, the Jopac, the Odyssey³ and the Home Computer Module), the Adventure Vision, the
Arcadia 2001 and VC 4000 families, the PV-1000, the Channel F, the Astrocade (with its light pen),
the Studio II (with the MPT-02 family and the Visicom), the Vectrex (with the 3D Imager, the light
pen, cartridge RAM and overlays), the Cassette Vision and the Super Cassette Vision. Each passes its
runner's checks, the consoles' own hardware test programs, coretest's state replay (under the
sanitizers too), the same pictures and sound on x86 and ARM, optcheck and lrdesc.

There's no versioned release yet, only the nightly.

## 1. Channel F

The Fairchild Channel F runs on main: the F8, the video RAM, the three tones and the beeper, every
kind of cartridge (ROM, the 2102's RAM, the 3853 with 2K and the multicarts) and the European
consoles' clock and lines. Achievements see the scratchpad and a cartridge's RAM. What's left for it
waits on a measurement or a dump:

- The wait a real console needs after each write to the video RAM (a game that writes too soon
  leaves gaps there): the wiki's notes say it's needed, not how long it is.
- The picture drawn as the beam reaches each pixel, not a row at a time: the beam's timing against
  the video RAM isn't documented.
- The 3851 PSUs' and the 3853's timers and interrupts. Fairchild's F8 User's Guide gives the timers
  and the interrupt logic, but an interrupt's address vector is 15 bits of each chip's mask option,
  which no Channel F document gives and no dump holds. A timer can't be read back, so without its
  interrupt it would change nothing.
- The tones' decay and the beeper's shortest sound measured on a console, in place of MAME's.
- The video RAM in the achievements' memory map, once its layout there is known.

## 2. Speed

- Vectrex: games without accessories run 1% slower on a Cortex-A55 than before the 3D Imager and
  light pen came in (2.4% measured once on the RG353M). Taking the pen's test out of the frame's
  loop and the cartridge RAM's out of each write gained nothing; the cause is still to be found.
- Each console's frame on the RG353M, old against new, before every release, as for this round.

## 3. First release

A versioned release with the core for x86-64 and 64-bit ARM Linux, the AppImages and the APK. Every
console is in, so it waits only on Jake's word.

## 4. Choices made

Decided 2026-12-16, for what is most natural to a player and closest to the hardware:

- Keyboard Component: build the tape drive from what its ROMs do (being built), with tapes in a
  documented file format, not left out.
- Odyssey²: Auto picks the Jopac for Brandt's Videopac+ games, as they were made for it; the Jopac
  shows its RGB colours, as it puts them out; the C52 is chosen by hand only, as no game needs it;
  the Odyssey³'s `-` and `=` are the computer's own `-` and `=`. All as main has them now.
- Save states keep a tape's position, not what's recorded on it, as a real cassette would.

## 5. Hardware not there yet

- Intellivision: the TutorVision's ROMs (not dumped publicly); the Keyboard Component's tape drive
  (being built).
- Vectrex: a higher resolution, drawn from the beam (being built).
- Astrocade: saving to the 300-baud tape (it loads only).
- Arcadia 2001: the MPT-03 group's differences, which no document describes.
- The Elektor TV Games Computer, a kit computer on the VC 4000's chips: no software on hand to
  check.
- The app's netplay with RetroArch, not only with another arq_clsc: shared app code, so an
  Arqulators task.

Added since the last roadmap: the LTO Flash's mapper, the Intellivision II, Sears and TutorVision
consoles, the PAL console's colours (jzIntv's), the Astrocade's bank-switched cartridges, expansion
RAM boards and tape, the Palladium and the VC 4000's clones, and the Vectrex light pen in port 1,
LUIGI files, the ECS and ECS Keyboard options, and the Home Computer Module's 32K and kept
recordings.

## 6. Accuracy that needs a document or a measurement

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
