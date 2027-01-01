# arqCLSC roadmap

Where the core stands and what's left, in the order it's to be done. The README's Known gaps say
in detail what each console lacks; this file says what's to be done about it.

## Where it stands

Version 1.0 was released on 2026-12-18, 1.1 on 2026-12-24, 1.2 on 2026-12-26, 1.2.1 on
2026-12-29 and 1.2.2 on 2027-01-01. Every console planned is in:

- **Intellivision:** with the ECS, the Intellivoice, the JLP board, the Keyboard Component, the LTO
  Flash's mapper, the Intellivision II, Sears's Super Video Arcade and the TutorVision.
- **Odyssey² and Videopac:** with The Voice, the Chess Module, the Videopac+, the C52, the Jopac, the
  Odyssey³ and the Home Computer Module.
- **Adventure Vision.**
- **Arcadia 2001 and VC 4000:** both families, the Palladium and the VC 4000's clones.
- **Elektor TV Games Computer** (new in 1.2): with its sound board, and its cassette for loading and saving.
- **PV-1000.**
- **Channel F:** every kind of cartridge, the 3853 included.
- **Astrocade:** bank-switched cartridges, the expansion RAM boards, the light pen, and both tapes
  (loading and saving).
- **Studio II:** with the MPT-02 family and the Visicom.
- **Vectrex:** the 3D Imager, the light pen, the VecVoice, cartridge RAM, overlays, and a picture of
  up to four times the console's resolution, drawn from the beam.
- **Cassette Vision and Super Cassette Vision.**

Before 1.0, 666 games (one version of each title, from the No-Intro sets and MAME's software lists)
ran 3000 frames each on x86-64, 64-bit ARM and under the sanitizers:

- every game gave the same picture and sound on every build;
- every save state replayed byte for byte;
- the sanitizers found nothing.

Before 1.1 and 1.2 the same games gave the release before's picture and sound on x86-64 and 64-bit ARM.
Before 1.2.2 they did too, but for 34 Vectrex games, which its timing correction changed.

## 1. Before the next release

- The Android app's buttons pressed by hand. The app and the 64-bit ARM core, in RetroArch, have
  been tried on an Anbernic RG477M, with a program pressing the buttons. The other two Android cores
  haven't been run on a device.
- An achievement unlocked in the app with a real account. The core's own have been, in RetroArch, with
  an Elektor program.
- The same library sweep, on every build, against 1.2.2's pictures and sound (the kit and its
  scripts are kept outside the repository).

## 2. Waiting on a dump

- **Intellivision:** the TutorVision checked against its own ROMs, which aren't public.
- **Intellivision:** the Keyboard Component's cassettes. Its collectors dumped them to 4-track
  recordings that haven't been published. Until they are, its tape drive is built from what its ROM
  asks of it, and its programs' tapes can't be played.
- **Arcadia 2001:** the UVI's own font, never dumped.
- **Channel F:** the 3851 PSUs' interrupt vectors, which are mask options no document or dump gives.
  A PSU timer can't be read back, so without its interrupt it would change nothing.

## 3. Waiting on a document or a measurement

Each of these follows MAME or a reasoned guess, and changes only when a source is found:

- **Channel F:** the wait a console needs after each video RAM write; the picture drawn as the beam
  reaches each pixel; the tones' decay and the beeper's shortest sound.
- **Odyssey²:** the PAL console's character height and sound; The Voice against a real module.
- **Videopac+, C52, Jopac, Odyssey³ and the Home Computer Module:** no Philips or Brandt document.
- **Adventure Vision:** the mirror's speed, its sync pulse and the LEDs' decay.
- **Arcadia 2001:** the PAL machines' timing; the MPT-03 group's differences.
- **VC 4000:** the 2621's vertical reset, bit 5 of 1E80, and the dimmer screen and bars.
- **Elektor TV Games Computer:** how its explosion sounds, the sound control's other bits and the PSGs'
  clock; its recorder against a real tape.
- **PV-1000:** the controllers' delay, the Z80's clock and the display's mid-line noise.
- **Astrocade:** the light pen's reach; the sound's noise, its vibrato and the palette.
- **Studio II:** the beeper's tone. For the MPT-02: how CON is wired and where the window sits. For
  the Visicom: anything of Toshiba's.
- **Vectrex:** the 3D Imager's motor line and speed; the light pen's reach and glow; whether RAM
  cartridges had batteries.
- **Cassette Vision and Super Cassette Vision:** Epoch published nothing. Still open are the European
  console's timing, and the video chip's memory accesses placed to the clock rather than the
  instruction.

## Choices made

Decided on 2026-12-16, choosing what is most natural to a player and closest to the hardware:

- **Keyboard Component:** its tape drive is built from what its ROMs do, not left out.
- **Odyssey²:**
  - Auto picks the Jopac for Brandt's Videopac+ games, as they were made for it.
  - The Jopac shows its RGB colours, as it puts them out.
  - The C52 is chosen by hand only, as no game needs it.
  - The Odyssey³'s `-` and `=` are the computer's own.
- **Tapes in save states:** a save state keeps a tape's position, not what's recorded on it, as a
  real cassette would.
- **Vectrex picture:** drawn on the CPU, not the GPU. The picture lives in the save states, so
  reading it back from the GPU would cost what drawing there saves.
