# arqCLSC

A libretro core, with its own standalone app, for classic consoles of the late 1970s and early
1980s, for ARM and x86 handhelds. It runs the Mattel Intellivision, the Magnavox Odyssey² (Philips
Videopac G7000) and the Philips Videopac+ (G7400), the Entex Adventure Vision, the Emerson Arcadia
2001 and the Interton VC 4000 (with their clones, and the VC 4000's kin the Elektor TV Games
Computer), the Casio PV-1000, the Fairchild Channel F (with
its European versions), the Bally Astrocade, the RCA Studio II (with its colour clones, the Victory
MPT-02 and the Toshiba Visicom), the GCE Vectrex, the Epoch Cassette Vision and the Epoch Super
Cassette Vision (with its European version); more consoles of its time are to follow, one at a time.

## Legal

- **Your own games.** arqCLSC comes with no games and doesn't download any. Play only games you own,
  dumped from your own cartridges or bought legally. arqCLSC doesn't support or promote piracy.
- **Nothing is shared in netplay.** Each player needs their own copy of the game and of the BIOS.
- **Independent.** arqCLSC is not affiliated with or endorsed by Mattel, Intellivision Entertainment,
  Atari, Magnavox, Philips, Entex, Emerson, Interton, Casio, Fairchild, Bally, RCA, Soundic, Toshiba,
  GCE, Milton Bradley, Epoch or Yeno. Intellivision, Odyssey², Videopac, Adventure Vision, Arcadia, VC
  4000, PV-1000, Channel F, Astrocade, Studio II, Victory, Visicom, Vectrex, Cassette Vision and Super Cassette
  Vision are trademarks of their owners, and the consoles' BIOS ROMs and character sets are their owners'
  copyright.

## What it runs

- Intellivision games (`.int`, `.bin`, `.rom` or `.luigi`), with the BIOS in the system folder:
  `exec.bin` and `grom.bin` loose, MAME's `intv.zip`, or No-Intro's `[BIOS] Intellivision Executive
  ROM (World).bin` and `[BIOS] Intellivision Graphic ROM (World).bin` (loose or zipped).
  - The CP1610 CPU, written from General Instrument's CP-1600 manual, with its cycle counts.
  - The STIC's background cards in colour stack and foreground/background modes, its 8 moving
    objects with their sizes, flips and priority, their collisions, the border and its scrolling
    delays, and the bus it takes from the CPU while it draws.
  - The AY-3-8914's three channels, noise and envelope (Arqulators' shared `snd/ay8910`), with the two
    hand controllers on its ports.
  - The American and Japanese console (NTSC), or with Region set to PAL the European one: 50 frames a
    second, its longer vertical blank and the timings around it, its sound clocked from its 4 MHz
    crystal, so music plays a little higher, and its own colours.
  - The other consoles, by the Console option: the Intellivision II (its EXEC, with its words at $0400,
    from MAME's `intv2.zip` or `ro-3-9506-010.ic6` loose), Sears's Super Video Arcade (its EXEC, from
    MAME's `intvsrs.zip`, `searsexc.bin` or No-Intro's `[BIOS] Sears Super Video Arcade (USA,
    Europe).bin`), and INTV's TutorVision of 1989: its EXEC and WBEXEC (16 KiB, as jzIntv takes them) as
    `wbexec.bin` (or `exec.bin`), and its GROM as `wbgrom.bin` if given (else `grom.bin`); its RAM to
    $04FF, 256 cards of GRAM and its STIC1A, as jzIntv has them. Auto takes the TutorVision for a game
    whose tags or `.cfg` say it needs it, and the Intellivision II or the TutorVision when `exec.bin` is
    theirs (by its size, as jzIntv does).
  - The STIC's registers answering in their aliases at $4000, $8000 and $C000, and GRAM in its (the top
    2K of each 16K but the first, without the ECS) and through $3800-$3FFF, as jzIntv has them. GRAM of
    128 or 256 cards (the GRAM option), as jzIntv lets homebrew have.
  - Cartridges as a raw dump (`.int` or `.bin`), placed in memory as MAME's software list or its hash
    file for loose dumps has the cartridge, or as the `.rom` of the same game in No-Intro's set has it,
    found by its CRC, or else where its jumps land; or as an Intellicart `.rom`, which says where its own
    pieces and its RAM go. Boards with RAM have it, and ROM switched in pages (written to `$xFFF`, as
    the ECS switches its own) has it switched. From an archive holding both, the `.rom` is taken.
  - The Intellicart itself, for `.rom` files and `.cfg` ones: its 64K words of RAM, which of its pages
    read, write or take only 8 bits, and its bank switching, where a 2K window shows any of its RAM.
  - A `.cfg` beside a raw dump (the same name; or inside its archive), as the Intellicart's tools and
    jzIntv write them, lays the dump out in place of the table: `[mapping]` (with ECS-style `PAGE`s),
    `[memattr]`, `[bankswitch]`, `[preload]` and `[vars]` (the ECS, the Intellivoice, the JLP board,
    the LTO Flash's mapper, the TutorVision and the Keyboard Component).
  - The LTO Flash's own mapper, for a `.rom` whose tag or a `.cfg` whose `lto_mapper` asks for it: its
    512K words, each 256 words of the map showing any of them as the program sets it through $1000-$14FF,
    with ROM switched the ECS's way and the Intellicart's banks through the same map.
  - The LTO Flash's own LUIGI files (`.luigi`, which much new homebrew ships in): its memory, map and
    page table as the file gives them, the mapper's registers when it asks for them, and the ECS, the
    Intellivoice, the JLP board, the TutorVision or the Keyboard Component when its flags say the game
    needs them (its names and credits aren't shown). A file scrambled for one LTO Flash (locked to that
    cartridge's serial number, as some are sold) can't be read without that cartridge and is refused
    with a message saying so: it plays only on that cartridge. A
    damaged file (a CRC that doesn't match, cut short, out of range) is refused too.
  - The add-ons the games use:
    - The Entertainment Computer System, for the games that need it (or always, or never, by the
      ECS option), with its ROM in the system
      folder (`ecs.bin`, the pieces in MAME's `intv_ecs.zip`, `intvecs.zip` or `intv.zip`, or
      No-Intro's `[BIOS] Entertainment Computer System EXEC-BASIC (USA, Europe).bin`): its RAM, its second PSG, its keyboard (or its music
      keyboard, for the game played on that) and its two more hand controllers. Its cassette: what
      BASIC saves with `CSAV` is kept by name and `CLOD` loads it back, all in the game's save RAM (32
      KiB; not for a game with a JLP board's flash, which is its save RAM); a hand controller's button
      answers the SET and GO prompts. Its printer: what's printed goes on the end of `<game>
      (printer).txt` in the save folder, once however often run-ahead or a rewind runs its frame.
    - The Intellivoice, plugged in whenever its ROM is in the system folder (`ivoice.bin`,
      `sp0256-012.bin` in MAME's `intv.zip`, or No-Intro's `[BIOS] Intellivoice (USA, Europe).bin`):
      its SP0256 speech processor (Arqulators' shared `snd/sp0256`) and the SPB640 buffer in front of
      it, mixed with the PSG.
    - The JLP board of later cartridges: its RAM, multiplier and divider, CRC and random numbers, its
      X-registers (16 words read back as written; jzIntv's extended instructions that use them aren't
      modelled), and its flash, kept as the game's save RAM.
  - The Keyboard Component, Mattel's unreleased computer the console sits in, with MAME's
    `intvkbd.zip` in the system folder: for a cartridge made for its own 6502 (its BASIC,
    found by its 6502 vectors, which point into the Keyboard Component's ROM), or for every game with
    Console set to Keyboard Component, the game then in its cartridge slot. Its 6502 (Arqulators'
    shared `cpu/m6502`) runs beside the CP1610 at the same clock, the 16K words of 10-bit RAM they
    share, its own ROM at `$7000`, its keyboard, its printer port (to `<game> (printer).txt`, as the
    ECS's), and its TMS9927 CRT controller's 40 by 24 characters of white text over the STIC's picture,
    which is twice as wide to fit them. It starts at its own title screen; its index lists its commands
    (`CARTRIDGE` starts the game in its slot, `BASIC` the cartridge at the back). Its tape drive, as
    its 6502's ROM drives it (two data tracks, and two audio tracks played through the console's
    sound while the tape plays, each unless its 6502 mutes it), takes arqCLSC's own tapes (`.kct`,
    described at the end of `src/intv/kc.c`, with or without audio tracks), or a WAV file (8-bit or
    16-bit PCM, its first channel audio track A and its second track B, the data tracks blank; recorded
    on, it's kept beside as a `.kct`): the game's own, `<game> (tape).kct` in the
    save folder, is in the drive (a blank data cassette, as BASIC's came, until something's saved on
    it); others can be added and put in through the frontend's disk control (the app's Tapes). BASIC's
    `PSAV` and `PLOD` (and `VSAV` and `VLOD` for its variables) save to it and load from it. A recording
    is written back into the tape's file each time the motor stops after it, when the tape's taken out
    (by the frontend or by the monitor's `EJECT`) and when the game's closed, through a temporary file;
    a file changed by something else since it went in is left alone, and the tape is written beside it
    as `<tape> (recorded).kct` (or in the save folder), with a message saying why. A save state keeps
    where the tape is and what the drive's doing, not what's on the tape. Always NTSC; the ECS can't be
    used with it. Known gaps: no peripheral on its expansion ports (so their interrupt never comes),
    no microphone (recording an audio track records silence), the CRT controller's self-load PROMs and
    the cursor's look (a solid block) as `src/intv/kc.c`'s notes say. The STIC's and GRAM's aliases
    are kept as the console has them.
  - jzIntv's Emu-Link, through which a homebrew program calls the emulator with SIN: which emulator it
    is, the controllers, and files of its own in the save folder (see [Emu-Link](#emu-link)). On for a
    program that makes the calls; SIN does nothing for any other, as on the console.
- Odyssey² and Videopac games (`.bin`, told from an Intellivision's by their bytes: an Intellivision
  dump is 10-bit words), with the BIOS in the system folder (`o2rom.bin`, `o2bios.rom` in MAME's
  `odyssey2.zip` or `videopac.zip`, or No-Intro's `[BIOS] Magnavox Odyssey2 (USA, Europe).bin`) and
  the 8244's character set (MAME's `i8244.zip`, or `charset_i8244.bin` loose).
  - The 8048 CPU (Arqulators' shared `cpu/mcs48`), written from Intel's MCS-48 manuals.
  - The 8244: its grid, 12 characters and 4 quads of them, 4 sprites with their zoom and shifts,
    the collisions between them all, the beam's position, the brightness from P17, and its sound's
    shift register and noise; with the 128 bytes of RAM, the keyboard and the two joysticks.
  - The Odyssey² (NTSC), or the Videopac (the 8245, PAL: 50 frames a second and 313 lines) for a game
    whose name says it's European only (and Philips' Service Test cartridge, whose timed screens are
    the Videopac's), or as Region says.
  - Cartridges up to 8K, switched in 2K banks by P10 and P11; the board of two of Philips' games
    with a fixed program and its ROM read as data; the 16K board of four Videopac+ games (No-Intro's
    12K dumps of two of them included), with its bank latch, on which two of them play on the
    G7000 too; and the 12K homebrew board of 3K pages.
  - Philips' Service Test cartridges (MAME's `testcart` and `testcartpl`): the Videopac's 7-segment
    digit, latched from the BUS as P10 falls with its point on P11, and the Videopac+ one's two digits
    on its 16K board, written with P11 low, drawn in the picture's top right corner (red where lit)
    as the cartridge shows them.
  - The Voice, Magnavox's speech module, plugged in whenever MAME's `voice.zip` (or its two ROMs,
    `sp0256b-019.bin` and `spr128-003.bin`) is in the system folder: its SP0256B speaks for the ten
    games made for it, through the same chip as the Intellivoice's. The one game that speaks only
    through it has its own speech ROM too, `spr128-004.bin` in MAME's `sidspell.zip`.
  - The Chess Module (C7010), plugged in for its game when MAME's `chess.zip` (or its
    `z80_c7010.bin`) is in the system folder: its NSC800 on Arqulators' shared `cpu/z80`, its own
    ROM and RAM, and the two latches between it and the 8048.
  - The Videopac+ (G7400), for the games made for it (by their CRC, as MAME's list marks them) or
    every game, as Console says, with its BIOS in the system folder (`g7400.bin`, in MAME's
    `videopacp.zip`, or No-Intro's `[BIOS] Philips Videopac+ (Europe).bin`) and the EF9340/41's
    character set (MAME's `ef9340_1.zip`): Thomson's EF9340 and EF9341, a teletext display of 40
    characters by 24 rows and a service row, with its mosaics, double height and width, blinking,
    the cursor, boxing, concealing and underlining, and its 2K of extended characters, with its busy
    flag timed as the data sheet has it (the windows its display leaves free); the 8243 whose
    ports pick which of each chip's colours show and which collide with the 8245's objects; the
    cartridge's B pin; and the larger keyboard.
  - The Videopac C52, the French Videopac, as Console says, with its BIOS in the system folder
    (`c52.rom`, in MAME's `videopacf.zip`, or No-Intro's `[BIOS] Philips C52 (France).bin`): its 8048
    and 8245 on a 17.812 MHz crystal, a little faster than the Videopac's.
  - The Jopac (JO7400), the Videopac+ Brandt sold in France, for Brandt's Videopac+ games (as MAME's list
    has them) or as Console says, with its BIOS (`jopac.bin`, in MAME's `jopac.zip`, or No-Intro's
    `[BIOS] Brandt Jopac (France).bin`): its 8245 and EF9340/41 at 3.5625 MHz against the 8048's
    5.911 MHz, and its colours as its RGB socket gives them.
  - The Odyssey³ (Command Center), Magnavox's American Videopac+ that was never sold, for the prototypes
    made for it (as MAME's list has them) or as Console says, with its BIOS (`odyssey3.bin`, in MAME's
    `odyssey3.zip`): the NTSC 8244 and the Odyssey²'s clocks, 60 frames a second, and its American
    keyboard.
  - The Home Computer Module (C7420) for the Videopac+, with its game (MAME's `homecomp.zip`, which
    holds both its 8048's ROM and its Z80's `z80_c7420.bin`; that ROM beside the game or in the system
    folder will do too): its Z80 on Arqulators' `cpu/z80` with its BASIC and 16K of RAM (or 32K, as
    Home Computer Module RAM says: two more chips in the board's empty sockets, as owners have added
    them; the BASIC uses them after `CLEAR 50,-2`), the two latches between it and the 8048, and its
    data recorder. Tapes are WAV files: the game's own, `<game> (tape).wav` in the save folder, is in
    the recorder (blank until something's saved on it); others can be added and put in through the
    frontend's disk control (the app's Tapes). A recording is written back into the tape's file each
    time the motor stops after it, when the tape's taken out and when the game's closed, in the file's
    own format (its sample size, channels and rate, and its other chunks, kept as they were; only what
    was recorded over changes, and the file grows if the recording went past its end). A file that
    can't take it (one whose data chunk is cut short and must grow, or one changed by something else
    since it went in) is left alone, and the whole tape is written beside it as `<tape> (recorded).wav`
    (or in the save folder if its own folder can't be written to), with a message saying why.
- Adventure Vision games (`.bin`, known by MAME's list's CRCs, or by a folder or name that says
  `advision` or `Adventure Vision`), with MAME's `advision.zip` (the 8048's and the COP411L's ROMs)
  in the system folder:
  - The 8048 at 11 MHz (Arqulators' `cpu/mcs48`) with the BIOS in its own 1K or the cartridge's
    whole 4K (as P12 holds EA), and 1K of RAM in four banks.
  - The display: the column of 40 LEDs, lit from five latches, drawn as the mirror sweeps it across
    a half turn (14 a second; a frame is a quarter of one, 56 a second), each LED as bright as the
    time it was lit in each 20-microsecond column, so a game's own column timing shows as it would.
  - The sound: the COP411L (written from National's data sheet) playing its program on the speaker,
    reset and told which sound by the 8048.
- Arcadia 2001 games (`.bin`, known by the CRCs of MAME's list and No-Intro's set, or by a folder or
  name that says `arcadia`); no BIOS:
  - The Signetics 2650 (written from Signetics' 1975 manual) at a quarter of the video clock, stopped
    for each of the video chip's DMAs, with SENSE on its vertical reset.
  - The 2637 UVI (written from Signetics' preliminary specification): 13 or 26 rows of 16
    characters, 8 or 16 lines high, from its own font and eight programmable characters, both colour
    modes, graphics mode and its switching codes, the row-by-row shift; four objects of 8 by 8 or 8 by
    16, their colours wire-ORed, and the object-object and object-character collisions; the pots read
    in vertical reset through the multiplexer; the keypads; and the square wave and noise at eight
    volumes.
  - Cartridges of 2K to 12K, and the golf game's, whose last 2K is at 4000. NTSC (60 frames a second)
    or PAL (50), by the game's name or the option.
  - The Palladium Video-Computer-Game (Neckermann's, and the Polybrain, Trakton and Mr. Altus made as
    it is), for its own dictionary cartridge (12K: a program and two word lists) or every game, as
    Console says: its keypads' 16 keys (four more than the Arcadia's, read at 1903 and 1907) and no side
    buttons, and cartridge space wherever the UVI isn't, up to 31K, as WinArcadia's guide lays it out.
- VC 4000 games (`.bin`, known by the CRCs of MAME's list, or by a folder or name that says `vc4000`,
  `vc 4000` or `interton`); no BIOS:
  - The same 2650 at a quarter of the 2636 PVI's clock, with SENSE on its vertical reset and its
    interrupts (vector 3) from the PVI.
  - The 2636 PVI (written from its data sheet): four objects of 8 by 10 at four sizes, with their
    duplicates down the screen and the completion interrupts; the background's bars and extensions;
    the four-digit score; the collisions; the pots, chosen by the 2650's FLAG; the square wave.
  - Cartridges of 2K and 4K, 4K with 1K of RAM, and the chess cartridges' 6K with RAM, by MAME's list;
    the clones' own cartridges too, by MAME's lists for the CX 3000, the Database, the H-21, the
    MPU-1000 and the Rowtron. PAL (50 frames a second), as the console was sold only there.
  - The screen and the background's bars as bright as the objects, as the Fountain and some other clones
    show them, or at half brightness, as WinArcadia's guide says the Interton itself does (Background
    Brightness).
- Elektor TV Games Computer programs (`.tvc`, and MAME's `.pgm` snapshots); needs its 2K monitor ROM in
  the system folder: `elektor.rom`, loose or in MAME's `elektor.zip`:
  - The VC 4000's 2650 and PVI with the monitor and the expanded machine's RAM (5K at 0800-1BFF), its
    28-key keyboard and the sound board's two AY-3-8910s, PVI sound switch and explosion.
  - A program is put straight into RAM and started through the monitor, as from its cassette. Reset
    starts it again. One copy known to have lost its last byte is given it back as it loads.
  - Its cassette: the monitor saves (WCAS) and loads (RCAS) through a recorder whose tapes are WAV files.
    The game's own, `<game> (tape).wav` in the save folder, is in it from the start (blank until it's
    recorded on); others can be added and put in through the frontend's disk control (the app's Tapes),
    and taking a tape out and putting it back rewinds it. The recorder runs while the port is used and for
    half a second after. A recording is written back as the Astrocade's is. It keeps its tape's rate,
    and one made on a 22 kHz tape doesn't load back: use 44.1 kHz ones, as the core's own are.
- PV-1000 games (`.bin`, known by the CRCs of MAME's list, which No-Intro's set matches, or by a folder
  or name that says `pv1000` or `pv-1000`); no BIOS:
  - The Z80 (Arqulators' shared one) at 3.58 MHz, held off the bus while the picture's tiles are
    fetched on each of the 192 active lines, and interrupted 16 times a frame for the controllers'
    matrix and once before the picture.
  - The D65010 gate array: 28 by 24 tiles in eight colours from the cartridge's patterns and the RAM's,
    with the tile map and pattern RAM where the game puts them, the pattern base, the border colour,
    the display turned off (and the Z80 running faster then), drawn a line at a time; the three square
    waves, their mute and XOR modes, their levels and the board's filters; the controllers' matrix.
  - Cartridges of 8K and 16K (up to 32K), mirrored; the 2K of RAM at all eight of its places.
- Channel F games (`.bin` or `.chf`, known by the CRCs of MAME's list, which No-Intro's set matches,
  or by a folder or name that says `channelf`, `channel f` or `fairchild`); its BIOS goes in the
  system folder: `sl31253.rom` (or the later `sl90025.rom`) and `sl31254.rom`, loose, in MAME's
  `channelf.zip`, or as No-Intro names them:
  - The F8 (written from Fairchild's F8 manuals and the 3850's data sheet) at 1.79 MHz, or 2 MHz on a
    European console.
  - The video RAM's 128 by 64 pixels written through the ports, in each row's palette of four (chosen by
    columns 125 and 126), drawn a row at a time as the beam reaches it; the three tones, taken from the
    picture's line count, with the beeper's decay; the hand controllers' eight ways and the console's
    four buttons.
  - Cartridges of 2K to 6K, the 2102 RAM on two of them, the 2K of RAM at 2800 that the chess cartridge
    and homebrew games have, and the multicart's banks; the 3853 SMI on the cartridges that carry one
    (the 4K ones, those with RAM, and homebrew), with its timer and interrupt, and XDC as the parts
    have it (the 3853's two data counters swapped, the PSUs' one kept). NTSC (60 frames a second) or PAL (50), by the
    cartridge, its name or the option.
- Astrocade games (`.bin`, known by the CRCs of MAME's list, or by a folder or name that says
  `astrocade`, `astrocde` or `bally`), and the BIOS's own four; its BIOS goes in the system folder:
  `astro.bin` loose or in MAME's `astrocde.zip` (or the earlier `ballyhlc.bin` or `bioswhit.bin`):
  - The Z80 (Arqulators' shared one) at 1.79 MHz, its clock stalled at the start of each line and
    held for the screen RAM as the designers' handbook says.
  - The Data and Address chips: the 160 by 102 picture of 2-bit pixels in eight colours from a palette
    of 256, with the colour boundary, the vertical blank line and the screen interrupt; the magic
    writes (shift, flop, rotate, expand, OR and XOR, with the intercepts); the light pen's feedback.
  - The I/O chip: the master oscillator with its vibrato or noise, the three tones and the noise, each
    at its volume; the four hand controllers' sticks, triggers and knobs, and the 24-key keypad.
  - Cartridges of up to 8K; 102 of the 133 in MAME's list (those needing a second cartridge, a tool's
    own board or switches, or that don't run as dumped, are left out), and the bank-switched 256K and
    512K cartridges (64 or 128 banks of 4K, the last at 2000 and the one picked at 3000, as Bally Alley's
    maps of the flash cartridge give them; named for the Astrocade, as MAME's list has none).
  - The expansion port's RAM boards, as Expansion Port picks them (Auto gives the BASICs that need one
    their board): the Blue RAM (4K, 16K or 32K from 6000, with its INS8154's 128 bytes and two ports),
    the VIPER System 1 (16K from 6000), the Lil' WHITE RAM (32K from 5000, its first 12K again at D000)
    and the R&L 64K board (44K, 5000-FFFF), each with its RAM Protect and Range switches (the range
    switch at 2K moves the board's 6000-7FFF to the cartridge's 2000-3FFF, in place of the cartridge).
  - The tape recorder, for the BASICs that use tapes: the later BASIC cartridge's own 2000-baud
    interface, the Blue RAM's (its INS8154's port B), and the 300-baud box in hand controller port 3
    and the light pen's socket for the first BASIC and the VIPER's (`:PRINT; LIST` saves the listing,
    as the box's instructions have it, and `:INPUT` loads it; the box sends 300 baud, 2400 Hz for a 1
    and 1200 Hz for a 0, and reads a tape either way up). Tapes are WAV files: the game's own, `<game> (tape).wav` in the save folder,
    is in the recorder (blank until something's saved on it); others can be added and put in through
    the frontend's disk control (the app's Tapes). None of the interfaces works the recorder's motor, so
    it runs while the BASIC uses the interface and half a second after. A recording is written back
    into the tape's file when the recorder stops after it (the end of the save), when the tape's taken
    out and when the game's closed, in the file's own format, as on the Home Computer Module: a file
    that can't take it is left alone and the whole tape written beside it as `<tape> (recorded).wav`.
    A recording through the 300-baud box starts as if the recorder had been started 2 seconds before
    (the box's idle tone, as its instructions have the tape run a little before the listing goes).
    A save state keeps where the tape is, not what's on it.
- Studio II games (`.bin`, `.st2`, or MAME's sets of a cartridge's chips; known by the CRCs of MAME's
  list, an `.st2` file's header, or a folder or name that says `studio2` or `studio ii`; a two-chip
  cartridge's in its archive, as one chip alone is half a game); its BIOS goes
  in the system folder: MAME's `studio2.zip`, or its four ROMs (`84932.ic11`, `84933.ic12`,
  `85456.ic13`, `85457.ic14`) loose:
  - The CDP1802 (written from RCA's user manual) at 1.76 MHz, and the CDP1861 putting the RAM's 64 by
    128 dot bit map on the screen by DMA, with its interrupt, its flag lines and its line timing as RCA's
    data sheet draws them; the beeper; the two ten-key keypads.
  - Cartridges of 512 bytes to 2K (at 0400, and at 0C00 for the larger ones), and `.st2` files.
  - The Victory MPT-02 (the same console as the Mustang 9016, the Sheen M1200, the Conic M-1200, the
    Academy Apollo 80 and Hanimex's MPT-02), chosen by the Console option, runs the same games in colour
    at 50 frames a second; its ROMs go in the system folder: MAME's `mpt02.zip` (or `mtc9016.zip`,
    `shmc1200.zip`, `cm1200.zip`, `apollo80.zip`), or `86676.ic13`, `86677b.ic14` and `87201.ic12`
    loose; Hanimex's `mpt02h.zip` has no built-in games (that console had them on a cartridge, which
    MAME's list has). Its CDP1864 (written from RCA's data sheet) with its 64 by 192 dot window, the
    colour RAM giving each 8 by 4 dot cell its colour, the four background colours, and the tone
    generator for the sound.
- Toshiba Visicom games (`.bin` or `.rom`; known by the CRCs of MAME's list, or a folder or name that
  says `visicom`); its BIOS goes in the system folder: MAME's `visicom.zip`, or `visicom.q003` loose. The
  Studio II's CDP1802 and CDP1861, with two bit planes of colour RAM giving each dot one of four
  colours; the built-in games are there with a cartridge in.
- Vectrex games (`.vec`, `.bin`, `.gam`; known by the CRCs of MAME's list, the `g GCE` every cartridge
  starts with, or a folder or name that says `vectrex`); its executive ROM goes in the system folder:
  MAME's `vectrex.zip`, or `exec_rom.bin` loose:
  - The 6809 (written from Motorola's data sheets) at 1.5 MHz; the 6522 VIA (Arqulators' shared
    `io/m6522`, from Rockwell's data sheet and a real chip's measured timing) with its two timers, its
    shift register's eight modes, its ports' latches and its control lines' handshakes; the AY-3-8912
    (Arqulators' shared `snd/ay8910`) reading the buttons.
  - The analog side: the DAC, its multiplexer and sample-and-holds, and the integrators sweeping the
    beam, with the 8.5 µs the analog signals lag the VIA by; the beam's brightness by how long it stays
    lit, and the phosphor's glow fading. The DAC's sound with the AY's.
  - The picture at 360 by 480, or two, three or four times that (Resolution), its lines drawn at that
    size from the beam's own path rather than enlarged, so they stay sharp on a big screen; the game runs
    the same at each. The beam's lines can be drawn wider and with a glow (Line Width, Line Glow).
  - Cartridges of up to 32K, and up to 64K switched by the VIA's PB6 (no such cartridge has been
    dumped, so this is untested); two controllers with their analog sticks.
  - The 3D Imager, plugged into the second controller port for the four games made for it (known by
    their CRCs): its disc spun by its motor as the game drives it, its index mark read by the game to
    keep it in step, and the colour each eye sees through it as the beam draws, for both of GCE's discs
    (the one with a narrow red for the 3D version of the built-in game). The picture is one eye's, a
    red-cyan anaglyph or both side by side (3D Imager View).
  - The light pen, plugged in for the three games made for it (known by their CRCs), on the mouse,
    the touchscreen or a light gun: it sees the beam pass under it as the real one does. It can go in the
    first controller port instead (Controller Port 1), where it pulls the line the schematic wires to
    the 6809's FIRQ, as MAME has it.
  - Cartridges with RAM: MAME's `vec_sram` (a cartridge whose header says `SRAM` where the year goes),
    and the 2K at $2000 that GCE's animation cartridge for the light pen keeps its drawings in (MAME's
    list has it as ROM alone, and it then crashes once its title has gone); homebrew cartridges with a
    1-Wire EEPROM (a DS2430A) for their high scores, found by their code, its 32 bytes the save file
    (`.srm`).
  - Overlays: a PNG of a game's overlay tints its picture, the beam's light through its colour (see
    [Vectrex overlays](#vectrex-overlays)).
  - The speech add-on homebrew calls the VecVoice, in the second controller port: an SP0256-AL2
    (Arqulators' shared `snd/sp0256`) speaking the allophones a game sends it as serial bytes through
    the PSG's port, plugged in for the two games known to use it (by their CRCs) or by Controller Port 2.
    Its ROM goes in the system folder: `sp0256-al2.bin` loose or in MAME's `cpc_dkspeech.zip`, or
    `sp0256a-al2.bin` loose or in MAME's `atom_speech.zip`; without it the add-on is silent.
- Cassette Vision games: MAME's sets (an archive of the program and the patterns, 3840 and 1232
  bytes), or the two joined in that order as one file; known by the CRCs of MAME's list, or a folder or
  name that says `cassvisn` or `cassette vision`. The console needs no BIOS: it has no processor, each
  cartridge carrying its own.
  - NEC's uPD777 in each cartridge (and its uPD774 and uPD778 kin), written from its designer's own
    notes on it: its instructions at 1.43 MHz, one a clock; its 75 dots across and 239 lines
    (interlaced), the sprites' patterns with their bent and repeated rows, the line buffers, the
    colours and the background; its two square-wave tones; the console's push buttons, levers, knobs
    and slide switch, wired to the chip as each cartridge wires them; the light gun in the console's
    connector, on the mouse, the touchscreen or a light gun, for the cartridge that reads it (its
    latch catching the beam as it passes where the gun points). The uPD778's cartridge carries its
    own reverberating circuit on the chip's REV pin, charged by the push buttons, which is modelled;
    the uPD774 runs as the uPD777, as nothing tells them apart.
- Super Cassette Vision games (`.bin`, or MAME's sets, those in two parts put together; known by the
  CRCs of MAME's list, or a folder or name that says `scv` or `super cassette vision`); its ROMs go in
  the system folder: MAME's `scv.zip`, or `upd7801g.s01`, `epochtv.chr.s02` and `upd1771c-017.s03`
  loose:
  - NEC's uPD7801 (written from NEC's data sheet) at 4 MHz, with its ports, timer and interrupts; the
    video chip's background of characters and graphics, and its 128 sprites drawn two lines at a time
    as a probe of the chip found (its budget of 24 to 41 a line, the rows it moves on as it draws, the
    second colours of its two-colour sprites, the pattern reads a CPU access takes); NEC's uPD1771C
    sound processor running its own program, with its tones, noise and DAC (speech included).
  - Cartridges of 8K to 128K, banked as MAME's list has them, with RAM where the cartridge has it, kept
    as the game's save on the three that held it on batteries; the European
    console's 50 frames a second.
  - Started with no game (RetroArch's "Start Core"), the console with its slot empty, which shows its
    own test picture, balloons drifting over a changing background.
- Games inside `.zip` and `.7z` archives. RetroArch unpacks them, so achievements recognize the game;
  a frontend that hands over the archive itself has it opened by the core. An archive of MAME's that
  holds a cartridge's chips one to a file (`.u1`, `.u2`, or `.0`, `.1`, or an Intellivision set's named
  for where each loads, `.50`, `.d0`) is put together as one.
- Save states, run-ahead and netplay; achievements, with memory laid out as RetroAchievements reads an
  Intellivision's and an Odyssey²'s.
- Power-On Memory: RAM starts clear, or with Random as real RAM comes up, its contents undefined, for
  testing homebrew the way the hardware runs it (see below).
- Cheats that write RAM, on every console: `AAAA:VV` at the CPU's address (`AAAA:VVVV` on the
  Intellivision), several joined by `+` (see [Cheats](#cheats)).

## Controls

Each of the two hand controllers is a RetroPad: controller 1 is the left hand controller, which most
games play with, unless Swap Controllers is on.

| Button | What it does |
| --- | --- |
| D-pad | The disc, in 8 directions |
| Left stick | The disc, in all 16 directions |
| B | The top side buttons |
| Y, A | The lower left and lower right side buttons |
| Start, Select | Enter and Clear |
| L, R, L2, R2 | The keys 1, 2, 3 and 4 |
| Right stick | The keys 1 to 9, pointed at as they're laid out (up and left is 1, down is 8) |
| R3, L3 | The keys 5 and 0 |
| X | The key 0, with Keypad on Right Stick off |
| Keyboard | The number pad and the row of digits are controller 1's keypad, the number pad's Enter Enter and its decimal point Clear |

With the ECS, controllers 3 and 4 are its hand controllers, and the keyboard is its keyboard: letters,
digits, punctuation, Return, Esc, Space, Ctrl, Shift and the arrows as they're marked (the number pad
stays controller 1's keypad). For the game played on its music keyboard, the computer's keyboard is
laid out as a tracker's: the bottom row of letters (Z to /) the white keys from a C and the row above
the black keys; the top row of letters (Q to ]) and the digits the same from the C an octave up; Page
Up and Page Down move both an octave.

With the Keyboard Component, the keyboard is its keyboard: letters, digits, punctuation, Return,
Space, Tab, Esc, Ctrl, Shift and the arrows as they're marked; Backspace (or Delete) its DEL, Caps
Lock its LOCK, F1 its REPEAT and Home its CLEAR SCREEN (the number pad stays controller 1's keypad).

On the Odyssey², controller 1 is the joystick most games play with (MAME's player 1), the other
with Swap Controllers on.

| Button | What it does |
| --- | --- |
| D-pad, left stick | The joystick |
| B, A | The button |
| Start | The key 1 (which starts nearly every game at the BIOS's prompt) |
| Select | Enter |
| L, R, L2, R2 | The keys 1, 2, 3 and 4 |
| L3, R3 | The keys 0 and 5 |
| X, Y | Yes and No |
| Keyboard | The console's keyboard: letters (Y and N are Yes and No), digits, Space, Return (Enter), Backspace and Delete (Clear), and `? . + - * / =`; while a key is down the pads' keys are left alone |

The Videopac+'s larger keyboard adds Ret (the number pad's Enter), Lock (Caps Lock), Shift, Cntl
(Ctrl), Esc, Break (End), and `: | ] ¨ , <` on the keys for `; \ ] ' , [`. The Odyssey³'s has an
American typewriter's `] , ; - ' [ =` on those keys (the number pad's - and = are the keyboard's other
ones), and no Ret: the number pad's Enter is Enter. The Home Computer Module's BASIC starts with the
key 0 (L3) at the BIOS's prompt.

On the Adventure Vision, controller 1 is the console's controls (the buttons on its two sides are
wired together).

| Button | What it does |
| --- | --- |
| D-pad, left stick | The joystick (4 ways) |
| B, A, Y, X | Buttons 1, 2, 3 and 4 |

On the Arcadia 2001, controllers 1 and 2 are the console's two (both side buttons are key 2, as on the
real ones), and either one presses the console's buttons.

| Button | What it does |
| --- | --- |
| D-pad, left stick | The stick (the D-pad pushes it all the way) |
| B, A | The side buttons (key 2) |
| L, R | Clear, Enter |
| Right stick | Keys 1 to 9 as they're laid out |
| R3, L3 | 5, 0 |
| Start, Select, Y | The console's Start, Select and Option |

The VC 4000 is the same, with L Enter and R Clear (its keypads have them the other way round from the
Arcadia's) and no Option button.

The Elektor TV Games Computer's keyboard is where the VC 4000's keypads are read: its left half (RCAS,
WCAS, C; BP, REG, 8; PC, MEM, 4; -, +, 0, by rows) is controller 1's 1 to 9, Enter, 0 and Clear, and its
right half (D, E, F; 9, A, B; 5, 6, 7; 1, 2, 3) controller 2's. Start is its Start; the on-screen keyboard
(X) has all 28, with its two unmarked keys as UC (in many programs back to the monitor) and LC. RESET
goes to the monitor from any program, unlike the frontend's reset, which starts the program again. Y is
LC, and Select is RCAS (controller 2's is D): some programs start with it.

The Palladium's keypads have 16 unlabelled keys and no side buttons. They're numbered as its manuals
have them: 1 to 9 where the Arcadia's are, 10, 11 and 12 where its Clear, 0 and Enter are, 13 to 15 in a
row above 1, 16 and 3, and 16 between 1 and 3.

| Button | What it does |
| --- | --- |
| D-pad, left stick | The stick |
| B | Key 2 |
| A | Key 16 |
| L2, X, R2 | Keys 13, 14 and 15 |
| L, R | Keys 10 and 12 |
| Right stick | Keys 1 to 9 as they're laid out |
| R3, L3 | 5, 11 |
| Start, Y, Select | The console's Start, Selector A and Selector B |

On the PV-1000, controllers 1 and 2 are the console's two.

| Button | What it does |
| --- | --- |
| D-pad, left stick | The stick |
| B, A | Attack buttons 1 and 2 |
| Start, Select | Start, Select |

On the Channel F, controller 1 is the right hand controller, which the games give player 1, and
controller 2 the left; the console's buttons answer to either.

| Button | What it does |
| --- | --- |
| D-pad, left stick | The controller pushed forward, back, left and right |
| B, A | Pushed down, pulled up |
| L, R | Twisted left, twisted right |
| Y, X, Select, Start | The console's buttons 1 to 4 (Time, Hold, Mode, Start) |

On the Astrocade, controllers 1 to 4 are its four hand controllers, and the keypad is controller 1's
and the computer's keyboard's (with the first BASIC cartridge or the VIPER's, the 300-baud tape box is
in port 3, so there's no controller 3). With Light Pen set to Pointer or Light Gun, a light pen is in its socket:
the mouse or the touchscreen points it, its trigger held while the button is or the screen is touched,
or the light gun with its trigger; a crosshair shows where it points (Light Pen Crosshair).

| Button | What it does |
| --- | --- |
| D-pad, left stick | The stick |
| B, A | The trigger |
| Right stick | The knob, pointed (it springs back to where L and R left it) |
| L, R | Turn the knob, moving things left and right |
| Y, X, L2, R2 (controller 1) | Keys 1 to 4 |
| Select, Start (controller 1) | Keys 0 and = |
| Keyboard | Every key: the digits, the number pad's signs and Enter (=); Insert, Home and Page Up for C, up and down; Delete, End and Page Down for MR, MS and CH; Backspace for CE; Shift and 5 for % |

On the Studio II (and the MPT-02 and the Visicom), controller 1 is keypad A and controller 2 keypad B;
Restart is the CLEAR key.

| Button | What it does |
| --- | --- |
| D-pad, left stick | Keys 2, 8, 4 and 6; between two, the corner key (1, 3, 7 or 9) |
| B, A | Keys 0 and 5 |
| Y, X, L, R | Keys 1, 3, 7 and 9 |
| Keyboard | The number pad is keypad A, the row of digits keypad B |

On the Vectrex:

| Button | What it does |
| --- | --- |
| Left stick | The stick, as far as it's pushed |
| D-pad | The stick pushed all the way |
| A, B, X, Y | Buttons 1, 2, 3 and 4 |
| L, R, L2, R2 | Buttons 1, 2, 3 and 4 too, in the controller's row's order |

With the light pen or the 3D Imager in the second port there's no second controller; with the light pen
in the first port (Controller Port 1), controller 1 is the second controller. The light pen is
the mouse or the touchscreen (against the screen while the button is held or the screen touched), or,
with Light Pen set to Light Gun, the light gun (against the screen while the trigger is held). A
crosshair shows where it points (Light Pen Crosshair).

On the Cassette Vision, each controller is one side of the console:

| Button | What it does |
| --- | --- |
| D-pad left, right | The lever (both at once is its middle) |
| B, A | Push buttons 1 and 2 (controller 2: 3 and 4) |
| Left stick, right stick (left and right) | Turn the upper and the lower knob |
| Start, Select, X (controller 1) | Start, select and option |
| L, R (controller 1) | Move the slide switch a step left or right |

The knobs and the slide switch stay where they're left, and are kept in the save states. With Light Gun
set to Pointer (the default) or Light Gun, a light gun is in the console's connector: the mouse or the
touchscreen (its trigger pulled while the button is held or the screen touched), or the light gun with
its trigger; a crosshair shows where it points (Light Gun Crosshair). Only one cartridge reads it.

On the Super Cassette Vision, controller 1 also has the console's keypad and Pause button:

| Button | What it does |
| --- | --- |
| D-pad, left stick | The lever |
| B, A | Buttons 1 and 2 |
| Start, Select | EN and CL |
| Y, X, L, R | Keys 1, 2, 3 and 4 |
| L2 | Pause |
| Keyboard | The digits or the number pad, Enter for EN, Backspace or Delete for CL |

### On-screen keyboard

For playing on a handheld without a keyboard, each console's keypads, keyboard or front panel can be
drawn over the bottom of the picture, laid out as the console has them, and played with controller 1.
L2 and R2 pressed together open it on every console, and so does a button of its own where the console
leaves one free (On-Screen Keyboard set to On (Only L2 + R2) leaves that button out). Select closes it.
In the standalone app, Menu: On-Screen Keyboard opens it too. The first three games started that have
one say how (counted in the save folder's `arq_clsc_keyboard_hint.txt`; delete it to be told again):

| Console | Also opens with | What it shows |
| --- | --- | --- |
| Intellivision | X (R3 with Keypad on Right Stick off) | Both hand controllers' keypads, the ECS's keyboard or music keyboard, the Keyboard Component's keyboard |
| Odyssey², Videopac+, Odyssey³ | | The console's keyboard (with the Videopac+'s and the Odyssey³'s extra keys) |
| Arcadia 2001, VC 4000 | X | Both controllers' keypads |
| Elektor TV Games Computer | X | Its keyboard |
| Palladium | | Both controllers' 16-key keypads |
| Channel F | R2 | The console's buttons |
| Astrocade | R3 | The console's 24-key keypad |
| Studio II and its clones | Select | Both keypads |
| Cassette Vision | R2 | The four knobs, each turned left or right while its key is held |
| Super Cassette Vision | R2 | The keypad and Pause |

The Adventure Vision, the PV-1000 and the Vectrex have no keys their pads don't already have, so they
have no keyboard here. While it's open, controller 1 works it and the game doesn't see it:

| Button | What it does |
| --- | --- |
| Left stick, right stick | Each moves its own highlight over its half of the keyboard |
| L2, R2 | Type the left stick's key and the right stick's |
| D-pad, then A or B | Move to the next key (held, it repeats) and press it, for as long as the button's held |
| Y | Hold the key down (Shift, Control and the like) until Y again or the keyboard's closed |
| X | The key that deletes or clears, wherever the highlight is, on a page that has one |
| Start | The key that enters, the same way |
| L, R | The previous and next page (controller 1's keypad, controller 2's, the keyboard) |
| R3 | Move the keyboard to the top or the bottom of the picture, where R3 isn't the button that closes it (on a touch screen, touch the arrow in its corner) |
| Select | Close it (the Astrocade's R3, and the Intellivision's when it opens with it, close it too) |

A keypad has one highlight, which the D-pad and either stick move and A, B, L2 and R2 press. For a
controller without sticks, Two-Thumb Typing set to Buttons has the D-pad move the left half's highlight
and A, B, X and Y the right half's, by where they are; L and R type, L2 deletes, R2 holds a key down and
Start turns the page. On a touch screen, touch the keys, with two fingers for Shift and another key;
a finger drawn across the keys types only the first. Two taps on Shift or Control hold it down, as Y
does, and a third lets it go.
While it's open a light pen or gun is off the screen.

While Shift is held, the keys show what they type with it.

The picture shows through the keys; Keyboard Opacity sets how much. Keyboard Position has the keyboard
open at the top, for a game that shows what matters at the bottom. In the standalone app the
keyboard also opens from the menu (Game, On-Screen Keyboard) and, on a touch screen, with the button
beside the top middle.

Closing it lets go of every key and gives the pad back to the game. Except where R2 alone opens it,
the game gets a press of either alone a twelfth of a second late, so that opening the keyboard presses
neither. What's open, the page, the keys pressed and the cursor are in the save states, so run-ahead,
rewind and netplay see the same.

## Options

| Category | Option | Values (default first) |
| --- | --- | --- |
| System | Console (Intellivision) | Auto, Intellivision, Intellivision II, Sears Super Video Arcade, TutorVision, Keyboard Component (Auto: the Keyboard Component for a cartridge made for its 6502, the TutorVision for a game made for it, else the console `exec.bin` is for; applies on restart) |
| | Region (Intellivision) | Auto, NTSC, PAL (Auto: the European console for a game whose name says it's European only; the TutorVision and the Keyboard Component are always NTSC; applies on restart) |
| | GRAM (Intellivision) | 64 Cards, 128 Cards, 256 Cards (more graphics RAM, as jzIntv allows; the TutorVision always has 256; applies on restart) |
| | ECS (Intellivision) | Auto, On, Off (plugged in for the games whose `.cfg` or LUIGI file says they need it, always or never; applies on restart) |
| | ECS Keyboard (Intellivision) | Auto, Typing, Music (the keyboard plugged into the ECS: Auto gives the music keyboard to the games known to be played on it; applies on restart) |
| | Console (Odyssey²) | Auto, Odyssey² / Videopac, Videopac C52 (France), Videopac+, Jopac (France), Odyssey³ (Prototype) (Auto: the Videopac+ for the games made for it, the Jopac for Brandt's and the Odyssey³ for its prototypes; applies on restart) |
| | Region (Odyssey²) | Auto, NTSC, PAL (Auto: the Videopac for a game whose name says it's European only; the Videopac+, C52 and Jopac are always PAL, the Odyssey³ NTSC; applies on restart) |
| | Home Computer Module RAM (Odyssey²) | 16K, 32K (the RAM the module was sold with, or with two more chips in its empty sockets, at C000-FFFF, which the BASIC takes after `CLEAR 50,-2`; shown with the module; applies on restart) |
| | Console (Arcadia 2001) | Auto, Arcadia 2001, Palladium (Auto: the Palladium for its own dictionary cartridge; applies on restart) |
| | Region (Arcadia 2001) | Auto, NTSC, PAL (Auto: a European machine for a game whose name says it's European only; applies on restart) |
| | Region (Channel F) | Auto, NTSC, PAL (Auto: a European console for the German and Swedish cartridges and a game whose name says it's European only; applies on restart) |
| | Console (Studio II) | Studio II, MPT-02 (Colour) (the Victory MPT-02 and its clones, in colour at 50 frames a second; Visicom games always run on the Visicom; applies on restart) |
| | Region (Super Cassette Vision) | Auto, NTSC, PAL (Auto: the European console for a game whose name says Europe or France and not Japan; applies on restart) |
| | Expansion Port (Astrocade) | Auto, None, Blue RAM 4K, Blue RAM 16K, Blue RAM 32K, VIPER System 1 (16K), Lil' WHITE RAM (32K), R&L 64K RAM (44K) (Auto: the 32K Blue RAM for the Blue RAM's BASICs, the VIPER for its BASIC, the R&L board for the two games that need RAM at FFFF, else none; applies on restart) |
| | RAM Protect (Astrocade) | Off, On (the board's write protect switch; shown with a board) |
| | Range Switch (Astrocade) | 6K, 2K (the board's range switch: at 2K its 6000-7FFF answers at the cartridge's 2000-3FFF instead, to run a program loaded there as a cartridge; shown with a board) |
| | Power-On Memory | Zeroed, Random (every console's RAM clear at power on, or with the undefined contents real RAM comes up with; applies on restart) |
| Video | Resolution (Vectrex) | 1x, 2x, 3x, 4x (360 by 480 times that, the lines drawn at that size; the game runs the same at each; every netplay player needs the same; applies on restart) |
| | Palette | Built-in, File (the console's colours from its palette file in the system folder, see [Palette files](#palette-files); not shown for the Adventure Vision and Vectrex) |
| | Background Brightness (VC 4000) | Half, Full (the screen and the bars at half brightness as on the Interton itself, or as bright as the objects as on some clones) |
| | 3D Imager View (Vectrex) | Left Eye, Right Eye, Red-Cyan Anaglyph, Side by Side (one eye's picture in the disc's colours; both in depth through red-cyan glasses, without the colours; both in colour side by side, for a stereo viewer) |
| | Overlay (Vectrex) | On, Off |
| | Line Width (Vectrex) | 1 Pixel, 2 Pixels, 3 Pixels, 4 Pixels (the beam's lines and spots that many of the picture's pixels across; each pixel more costs about as much drawing again as the lines take) |
| | Line Glow (Vectrex) | Off, 1 Pixel, 2 Pixels, 3 Pixels (a glow each side of the lines, fading out from half their brightness; each pixel of it costs about twice what a pixel of width does) |
| Input | Swap Controllers (Intellivision) | Off, On |
| | Keypad on Right Stick (Intellivision) | On, Off |
| | On-Screen Keyboard | On, On (Only L2 + R2), Off (opened with L2 and R2 together, or the button each console leaves free; not shown for the Adventure Vision, PV-1000 and Vectrex) |
| | Two-Thumb Typing | Sticks, Buttons (how two thumbs type on the on-screen keyboard; shown for the Intellivision, the Odyssey² and its kin, and the Elektor) |
| | Keyboard Typing Buttons | Auto, L and R, L2 and R2 (which buttons press the on-screen keyboard's highlighted keys: Auto is L2 and R2, or L and R with Two-Thumb Typing on Buttons; the other two then do what these did) |
| | Keyboard Opacity | 10% to 100% in tens, 50% unless set (how much of the picture the on-screen keyboard's keys hide) |
| | Keyboard Position | Bottom, Top (where on the picture the on-screen keyboard opens) |
| | Left Stick as D-Pad | On, Off (off, the game ignores the left stick; not shown for the consoles that use the stick itself: the Intellivision, Arcadia 2001, VC 4000, Elektor, Vectrex and Cassette Vision) |
| | Swap Controllers (Odyssey²) | Off, On |
| | Controller Port 1 (Vectrex) | Controller, Light Pen (the pen here answers through FIRQ; no game of GCE's was made for it; applies on restart) |
| | Controller Port 2 (Vectrex) | Auto, Controller, Light Pen, 3D Imager, Speech (VecVoice) (Auto: the light pen, the 3D Imager or the speech add-on for the games made for them, else a controller; applies on restart) |
| Input: Light Guns and Mice | Light Pen (Vectrex) | Pointer, Light Gun |
| | Light Pen Crosshair (Vectrex) | On, Off |
| | Light Pen (Astrocade) | Off, Pointer, Light Gun (no cartridge is known to want one) |
| | Light Pen Crosshair (Astrocade) | On, Off |
| | Light Gun (Cassette Vision) | Pointer, Light Gun, Off |
| | Light Gun Crosshair (Cassette Vision) | On, Off |
| Media and Saves | Emu-Link (Intellivision) | Auto, On, Off (Auto: on for a program that makes Emu-Link's calls; Off: SIN does nothing, as on the console; applies on restart) |
| Advanced | Channel Selection | Off, On (shows a switch for each sound channel: the Intellivision's A, B and C; the Vectrex's A, B and C, each with the noise mixed into it; the Astrocade's three tones and noise) |
| | ECS Channel A, B, C, Intellivoice and Tape Audio (Intellivision) | On, Off (switches under Channel Selection: the ECS's PSG's channels with the ECS in, the Intellivoice's speech with it in, the Keyboard Component's tape audio tracks with it) |
| | Speech (Vectrex) | On, Off (a switch under Channel Selection with the speech add-on in) |

3D Imager View starts as Left Eye: it shows the games' colours on any screen without glasses. The
anaglyph gives the depth instead, as red-cyan glasses can't also show the games' colours. Overlay is on,
as a game shows one only when its PNG is there.

The Vectrex's Resolution starts at 1x, the picture as it has always been. At 2x, 3x or 4x the beam's
lines are drawn at that size, one of its pixels wide, each as bright as at 1x; Line Width brings them
back to the 1x lines' thickness (2 pixels at 2x and so on) or bolder, and Line Glow adds a soft edge.
The overlay is made again from its PNG at that size (averaged where the PNG is larger, smoothly
enlarged where it's smaller), and the light pen and its crosshair stay where they were: the pen is
placed to a pixel of the 1x picture, so the game sees it as it would at 1x. 4x takes about 8 MB more
memory than 1x (17 MB with an overlay, 30 MB with the 3D Imager).

### Power-On Memory

A RAM chip comes up holding whatever its cells settle to as the power comes on: no data sheet for these
consoles' RAMs promises anything, and a program that reads RAM before writing it sees what the chips
came up with. Power-On Memory at Random starts every RAM a console has that way, to test homebrew as the
hardware runs it:

- Intellivision: the scratchpad, the system RAM, GRAM (every card), a cartridge's RAM, the ECS's RAM,
  the JLP board's RAM, the TutorVision's RAM, the Intellicart's memory where the game isn't loaded, and
  the Keyboard Component's shared and text RAM.
- Odyssey² and Videopac+: the 8048's 64 bytes and the 128-byte RAM; the Videopac+'s two 1K RAMs and
  its extended characters' RAM; the Chess Module's and the Home Computer Module's RAM.
- Adventure Vision: the 8048's 64 bytes, the 1K of RAM and the COP411L's 32 digits.
- Arcadia 2001: the UVI's 512 bytes and its eight programmable characters.
- VC 4000: the PVI's objects and background, and a cartridge's RAM. Elektor TV Games Computer: the PVI's,
  and its RAM.
- PV-1000: its 2K. Channel F: the CPU's scratchpad, the video RAM and a cartridge's RAM.
- Astrocade: the 4K, an expansion board's RAM and the Blue RAM's I/O chip's 128 bytes.
- Studio II: the 512 bytes (the Visicom's 256) and the MPT-02's and the Visicom's colour RAM.
- Vectrex: the 1K and a cartridge's 2K. Cassette Vision: the chip's RAM.
- Super Cassette Vision: the CPU's 128 bytes, the video RAM, the sound chip's 64 bytes and a
  cartridge's RAM, but not one kept on batteries.

What a game saves to (a cartridge's battery-backed RAM, the Vectrex's EEPROM, the JLP board's flash)
and the chips' registers are left as they were. No console here has a documented pattern for its RAM at
power on, so the bytes are pseudo-random from a fixed seed: the same each time and on every machine, so
netplay, run-ahead, rewind and replays agree, as one console's chips largely come up the same way every
time. Save states hold the RAM, so loading one is unaffected; the console's reset button keeps the RAM
as it is, as on the hardware. It costs nothing while the game runs. Zeroed starts as the core always has.

Most games clear what they use and run the same either way, or differ only where they take their random
numbers from RAM. Of 775 cartridges run with each (every set on hand for each console), these read RAM
they never wrote, as they would on a console whose chips came up that way:

- Super Cassette Vision, CRC F6395385 (its two ROMs joined): stays on a black screen. It reads two
  places in the video RAM (in 1045-1080) before writing them, and goes on only with some of their
  values.
- Studio II, CRCs AE24D29F and 911154C0: their score digits show garbage; 90CCCB05 leaves stray dots at the screen's sides, where its picture's RAM is never cleared.
- PV-1000, CRC 48C78955: its scores and its stage start from what RAM held (stage 30 here).
- Astrocade, CRC 2CC8CC3C: the cross it shows isn't drawn; 4DA03DFE shows another screen.

### Palette files

With Palette set to File, a console's colours come from a file of them in the system folder in place of
its own, read when the game starts:

| Console | File | Colours |
| --- | --- | --- |
| Intellivision (and the Keyboard Component; NTSC and PAL alike) | `arq_clsc_intv.pal` | 16, in the STIC's order |
| Odyssey², Videopac and Videopac+ (the Jopac too) | `arq_clsc_o2.pal` | 16 |
| Arcadia 2001 | `arq_clsc_arc.pal` | 8, by the UVI's colour number |
| VC 4000 | `arq_clsc_vc.pal` | 16: the 8 colours, then the same at half brightness |
| PV-1000 | `arq_clsc_pv.pal` | 8 |
| Channel F | `arq_clsc_chf.pal` | 8: black, white, red, green, blue, light grey, light green, light blue |
| Astrocade | `arq_clsc_astro.pal` | 256, by the colour byte |
| Studio II, MPT-02 and Visicom | `arq_clsc_s2.pal` | 16 |
| Super Cassette Vision | `arq_clsc_scv.pal` | 16 |
| Cassette Vision | `arq_clsc_cv.pal` | 49 |

A colour a line, as many lines as the console has colours: `RRGGBB` or `#RRGGBB` in hex, or `R G B`, three
numbers from 0 to 255 with spaces or commas between. Blank lines are left out, and so is anything after
a `;`, and a line starting with a `#` that a hex digit doesn't follow (a comment). jzIntv's palette files
(`#rrggbb` or three numbers a line, `;` comments) are read as they are. A file that's missing, has a line
that isn't a colour or has the wrong number of them leaves the console's own colours, with a message
saying which. The Adventure Vision's red LEDs and the Vectrex's beam are shades of one colour rather than
a palette, so they have no file. Only the picture changes: states, replays and netplay are unaffected.
Built-in is the core's colours as they have always been.

### Emu-Link

jzIntv's Emu-Link lets a homebrew Intellivision program call the emulator it runs in, through the SIN
instruction, which the console leaves unused: R0 holds `$4A5A`, R1 the call's number, R2 to R5 its
arguments; C comes back clear when the call worked, set (with R0 `$FFFF`) when it failed or there's no
such call. The calls here are jzIntv's, as its SDK's `emu_link.mac`, `el_joy.mac` and `el_fileio.mac`
describe them:

- Asking which emulator (R0 `$656D`, R1 `$753F`): R0 `$4143` ("AC", arqCLSC), R1 its version (`$0100`).
  Call 0, the ping, clears C and R0.
- Call 8, the controllers: libretro's controllers 1 and 2, each with two sticks (x and y from -32768 to
  32767, or -128 to 128 with the nearest of the disc's 16 directions), the D-pad as a hat and 16
  buttons (bit n libretro's button n). The buttons and sticks the Intellivision's own controls leave
  unnamed are named "Emu-Link: ..." in the frontend's controls, so they can be remapped too.
- Calls 10 to 18, files: open (with jzIntv's flags: read, write, append, create, exclusive, truncate),
  close, read and write as bytes or big-endian words, seek, remove and rename, with up to 8 open at once.

The files are the game's own: those in `<game> (Emu-Link)` in the save folder (made when the program
first writes one), up to 8 of them, each up to 32 KiB, named with letters, digits, `-`, `_` and `.` (31
at most, not starting with a `.`; either case names the same file), so nothing outside that folder can
be reached. They're read when the game starts and kept in the game's state, which every call works on:
save states hold them, and run-ahead, rewinding, replays and netplay go the same way each time. They're
written back to the folder (only what changed; a file removed or renamed is removed there) when the
program closes, removes or renames a file and when the game is closed. Loading an older state puts its
files back, as it does the game's RAM, and they're written back the next time.

Emu-Link is on for a program that makes its calls (one that loads `$4A5A` or `$656D` into R0, as its
macros do), always, or never, by the Emu-Link option; its files then add 256 KiB to a save state. For
every other game SIN does nothing and the state is as it was. Left out of jzIntv's calls: call 9, its
raw events (its own names for its host's keys, from its event queue, which libretro hasn't got and
which netplay and replays couldn't repeat); and the controllers' range is fixed rather than learnt from
a real stick, as libretro gives it already scaled.

### Vectrex overlays

Each Vectrex game came with a sheet of coloured plastic laid over the screen. Give the core a picture
of one as a PNG named as the game is, with `.png` in place of the game's extension, beside the game or
in a `vectrex` folder in the system folder: `Some Game (World).png` for `Some Game (World).vec`, and for
a game in an archive, the archive's name (`somegame.png` for `somegame.zip`). The one beside the game
is taken first. Each part of the screen lets through the PNG's colour there: opaque colours tint the
beam's light, transparent or white parts leave it white, black parts hide it. It's stretched over the
picture (3 wide by 4 high, as the screen); any PNG but an interlaced one is read.

The core puts the overlay into the picture itself rather than leaving it to a frontend's overlay. A
frontend lays its overlay over the picture as a second image, which can only cover or darken what's
there: the black screen would take the plastic's colour while the lines didn't. In the core the beam's
light is multiplied by the colour, as through the plastic, so the screen stays black and only the lines
are coloured. It also lines up with the picture whatever the frontend's scaling, aspect and bezel
settings, needs no overlay configuration files for each game, and shows in screenshots, recordings and
every frontend, the standalone app included.

## Cheats

The frontend's cheats (RetroArch's Cheats menu, a `.cht` file's codes for the core, its "Emulator"
handler) write RAM before every frame. A code is `AAAA:VV`: VV (hex) written at address AAAA (hex),
the address the console's own CPU writes that RAM at. On the Intellivision, with its 16-bit words,
it's `AAAA:VVVV`. `AAAA VV`, `AAAA=VV` and the six digits `AAAAVV` alone (eight, `AAAAVVVV`, on the
Intellivision) are read too, as arqMOS reads them, and several writes are joined by `+` (or put on
lines of their own) in one code. A value wider than the RAM it goes to keeps its low bits (8 for the
Intellivision's 8-bit RAM, as many as a cartridge's narrower RAM has). A code that isn't understood,
or that writes where there's no RAM, is left out with a message saying so. A list can have 65,536
codes, each as long as it needs to be.

Cheats are written at the same point of every frame, before the console runs it, so run-ahead,
rewind and replays see the same; they aren't kept in save states (the frontend sets them again),
and like any frontend's cheats they make a netplay session's machines differ unless every player has
the same ones on. Turning one off stops its writes; RAM keeps what it last held until the game writes
it again. Only RAM is written: there are no patches to a cartridge's ROM (Game Genie style codes).
With no cheat on, the core does nothing for them each frame but test one flag.

RetroArch's cheat search goes through the memory the core gives it (`retro_get_memory_data`, or
the RAM marked as system RAM in its memory map), an offset into that, not always the CPU's address.
What a code writes, and how to turn a search's offset into its address:

| Console | Where codes write (CPU addresses) | Search offset to address |
| --- | --- | --- |
| Intellivision | $0100-$01EF (8-bit), $0200-$035F, a cartridge's RAM where it's mapped, the Intellicart's RAM pages, GRAM at $3800-$39FF (8-bit), the ECS's RAM at $4000-$47FF (8-bit), the JLP's RAM at $8040-$9F7F, the TutorVision's at $0360-$03FF | offset / 4 (each word at 4 times its address) |
| Odyssey², Videopac+ | 00-3F: the 8048's own 64 bytes; 40-BF: the 128 bytes of RAM it reaches with MOVX (its 00-7F) | the same |
| Adventure Vision | 00-3F: the 8048's own 64 bytes; 40-43F: the 1K (its 000-3FF) | the same |
| Arcadia 2001 | 1800-18FF and 1A00-1AFF, and their mirrors | 1800 + offset (offsets 000-0FF and 200-2FF) |
| VC 4000 | a cartridge's RAM at 1800-1BFF (1000 and up, mirrored), the PVI's bytes at 1F00-1FBF | 1800 + offset |
| Elektor TV Games Computer | its RAM at 0800-1BFF, the PVI's bytes at 1F00-1FBF | 0800 + offset |
| PV-1000 | B800-BFFF (and its mirrors from 8000) | B800 + offset |
| Channel F | 00-3F: the F8's 64 bytes of scratchpad (its register numbers, beside the address space); a cartridge's RAM at 2800-2FFF | the same (the search sees the scratchpad) |
| Astrocade | 4000-4FFF; an expansion board's RAM where it's mapped | 4000 + offset |
| Studio II | 0800-09FF (the Visicom's 1000-10FF, and its colour planes at 1100 and 1300); the MPT-02's colour RAM at 0B00-0B3F (3 bits) | 0800 + offset (1000 + offset on the Visicom) |
| Vectrex | C800-CFFF (the 1K twice); a cartridge's RAM where it has it | C800 + offset |
| Super Cassette Vision | FF80-FFFF: the CPU's 128 bytes; the video RAM at 2000-33FF; a cartridge's RAM (E000 or F000 up) | FF80 + offset (the search sees the CPU's RAM) |
| Cassette Vision | 00-7F: the chip's 128 RAM words (7 bits) | the same |

The 8048's, the F8's and the uPD777's RAM are beside their CPUs' address spaces (reached by register
or by their own instructions), so those consoles' codes number it as the search does.

## Building

    git submodule update --init
    cmake -S . -B build
    cmake --build build --target arq_clsc_libretro

This makes `arq_clsc_libretro.so`; `libretro/arq_clsc_libretro.info` goes in RetroArch's info
directory. Each release carries the core for x86-64 and 64-bit ARM Linux, with the AppImages and the
APK.

For RetroArch on Android, build with the NDK. The core is then named `arq_clsc_libretro_android.so`:

    cmake -S . -B build-android -DCMAKE_TOOLCHAIN_FILE=<NDK>/build/cmake/android.toolchain.cmake \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
    cmake --build build-android --target arq_clsc_libretro

The test tools are the `clscrun`, `clsctrace`, `o2run` and `coretest` targets (see Diagnostics).

## Standalone app

`arq_clsc` runs games in a window without RetroArch. It is Arqulators' app (the `arqulators`
submodule), which the arq emulators share; arqCLSC gives it its names and systems (`app.cmake`) and its
achievement hook (`app/`):

    git submodule update --init
    cmake -S . -B build -DARQ_CLSC_APP=ON
    cmake --build build --target arq_clsc-app

`arqulators/package/appimage/build.sh`, then `package.sh` beside it, make AppImages for x86-64 and
64-bit ARM Linux in a Debian 11 container (Docker), with SDL2 built in.
`arqulators/package/android/build.sh` makes the Android APK.

Run `arq_clsc game.int` (or a `.bin`, `.rom`, `.zip` or `.7z` file), or drop a game on the window. Esc,
a controller's Hotkey + X or a right-click opens the menu. The keyboard plays controller 1 with the
arrow keys (the disc), Z, A and X (the top, lower left and lower right buttons), Enter and Backspace
(Enter and Clear), and the row of digits and the number pad (the keypad). The app's settings are in
`~/.config/arq_clsc/frontend.cfg`, the core's options in `~/.config/arq_clsc/arq_clsc.cfg`; the BIOS
goes in `~/.config/arq_clsc/system`, and states and screenshots in `~/.local/share/arq_clsc`.

## Diagnostics

`clscrun <exec.bin> <grom.bin> <game> <frames> [picture.ppm] [sound.raw]` runs a game headless and
prints a CRC of each frame's picture, and the cartridge's layout; it writes the last frame and all the
sound (16-bit stereo) when asked. `INPUT=<file>` presses buttons by a file of lines "frame pad disc
keys" (see the top of `tests/clscrun.c`); `ECS=` and `VOICE=` name the add-ons' ROMs, `CFG=` a `.cfg`
to lay the game out by, `TAPE=` and `PRINTER=` files for the ECS's cassette and printer, and `PAL=1`
runs the European console; an `exec.bin` of 8.5 KiB runs the Intellivision II, of 16 KiB the
TutorVision, and `GRAM=128` or `256` gives that much GRAM. `KC=<folder>` puts the console in the
Keyboard Component, with its ROMs in that folder as `intvkbd.zip` names them; pad 5 is then its
keyboard, `KCTEXT=` writes its text out at the end (and every `KCTEXTS=n` frames too), and `KCTAPE=`
names its cassette, read first if it's there (blank if not) and written at the end or when it's ejected. `STATE=n` saves a state before frame n and
replays the frames after it. `coretest <core> <game>` drives any libretro core and checks that a save
state taken and loaded again replays the same picture and sound; its variables are listed at the top of
`tests/coretest.c`. `intvtest` (no ROMs) checks the JLP board's X-registers through the CPU's bus,
the ECS's channel muting, and the Keyboard Component's tape audio and STIC alias.

`o2run <bios> <charset> <game> <frames> [picture.ppm] [sound.raw]` does the same for the Odyssey²:
`INPUT=<file>` holds lines "frame joy n bits" or "frame key n 1|0", `PAL=1` runs the Videopac,
`SHOTS=n` writes a picture every n frames and `DUMP=<file>` the CPU's and the 8244's registers each
frame, `VOICE=`, `VOICE_ROM=` and `VOICE_EXTRA=` plug The Voice in, `CHESS=` the Chess Module,
`PLUS=` names the EF9340/41's character set to run the Videopac+ (with its BIOS as `bios`),
`CONSOLE=c52|jopac|odyssey3` runs the others, `COMPUTER=` plugs the Home Computer Module in with
`TAPE=` and `TAPE_OUT=` WAV files for its recorder (and `COMPUTER_RAM=32` its 32K), and `STATE=n` saves a state before frame n and
checks that loading it replays the same (see the top of `tests/o2run.c`).

`avrun <bios> <sound> <game> <frames> [picture.ppm] [sound.raw]` does the same for the Adventure
Vision (`INPUT=`, `SHOTS=` and `DUMP=` as `o2run`'s; see the top of `tests/avrun.c`), and `coptest`
checks the COP411L's instructions against National's data sheet.

`arcrun <game> <frames> [picture.ppm] [sound.raw]` does the same for the Arcadia 2001 (`PAL=1`, and
`INPUT=` with lines for the keys, the console's buttons and the sticks; see the top of
`tests/arcrun.c`), and `s2650test` checks the 2650's instructions, cycles and interrupts against
Signetics' manual. `vcrun` runs the VC 4000 the same way (`INPUT=` as `arcrun`'s, the sticks'
horizontal pot first; `STATE=n` checks a save state's replay; `MONITOR=elektor.rom` runs an Elektor
TV Games Computer program, with `TAPE=` and `TAPE_OUT=` WAV files for its recorder; see the top of
`tests/vcrun.c`), and `pvrun` the PV-1000 (`INPUT=` lines `frame pad n hex` with the `PV_*` buttons;
see the top of `tests/pvrun.c`).

`chfrun <bios> <game> <frames> [picture.ppm] [sound.raw]` runs the Channel F the same way (the BIOS's
2K as one file; `PAL=1`, `INPUT=` lines for the hand controllers and the console's buttons, `STATE=n`;
see the top of `tests/chfrun.c`). `f8test`, `cdp1802test` and `m6809test` check the F8's, the
CDP1802's and the 6809's instructions, cycles and interrupts against Fairchild's, RCA's and Motorola's
manuals.

`astrorun <bios> <game|-> <frames> [picture.ppm] [sound.raw]` runs the Astrocade the same way (`-` for
the BIOS's own games; `INPUT=` lines for the hand controllers, the knobs, the keypad and the light pen,
`STATE=n`, `EXP=` for an expansion board, `TAPE=` and `TAPE_OUT=` WAV files for the recorder; see the
top of `tests/astrorun.c`).

`s2run <bios> <game|-> <frames> [picture.ppm] [sound.raw]` runs the Studio II the same way (the BIOS's
four ROMs as one 2K file; `-` for the console's own games; `MODEL=mpt02` or `MODEL=visicom` for the
clones, with their ROMs as one file; `INPUT=` lines for the keypads and the CLEAR key, `STATE=n`; see the
top of `tests/s2run.c`).

`BIOS=<executive ROM> vxrun <game|-> <frames> [picture.ppm] [sound.raw]` runs the Vectrex the same way
(`-` for the executive's own game; `INPUT=` lines for the buttons, the sticks and the light pen,
`ACCESSORY=` for what's in the second port (`SPEECH=` the speech add-on's ROM), `EEPROM=` a cartridge EEPROM's file, `DUMP=` a line a frame
of the CPU's, the VIA's, the beam's and the 3D Imager's state and the game's refresh count and period, `SHOTS=n`, `REPLAY=f`, `FOLLOW=1`, `SCALE=n`,
`LINE=n`, `GLOW=n` and `RESCALE=n` to replay a state at another scale; see the top of `tests/vxrun.c`).

`cvrun <set> <frames> [picture.ppm] [sound.raw]` runs a Cassette Vision cartridge (the program and
the patterns joined; `INPUT=` lines for the buttons, the slide and the knobs, `DUMP=`, `SHOTS=n`,
`STATE=n`, `RESET=n`; see the top of `tests/cvrun.c`), and says how many instructions the design note
doesn't list the game ran.

`scvrun <dir> <game> <frames> [picture.ppm] [sound.raw]` runs the Super Cassette Vision the same way
(the console's three ROMs in the folder by MAME's names; `PAL=1`, `INPUT=` lines for the controllers,
the keypad and Pause, `DUMP=`, `SHOTS=n`, `STATE=n`, `RESET=n`; see the top of `tests/scvrun.c`).
`upd7801test` checks the uPD7801's instructions, states, skips and interrupts against NEC's data
sheet.

`clsctrace` is `clscrun` built to trace each instruction, for comparing the CPU with MAME's:
`tools/intvtrace.lua`, run as MAME's `-autoboot_script` with `-debug -debugger none`, traces MAME and
presses the controllers; `tools/intvtrace.py schedule` takes from its trace where MAME took each
interrupt and input and ended each frame, which `clsctrace` then does at the same instructions, and
`tools/intvtrace.py compare` gives the first instruction whose registers differ and the instructions
whose cycles do (see the top of `tests/clscrun.c`).

`tools/intvsets.py` makes `src/intv/layouts.inc`, the table of where each cartridge's ROM goes and
what it needs, from MAME's software lists (`hash/intv.xml`, `hash/intvecs.xml`) and its hash file for
loose dumps (`hash/intv.hsi`), the layouts found by hand in `tools/intvlayouts.txt` (each with how it
was found; `tools/segfind.py` helps), and the `.rom` twins of raw dumps in a set; with `--check` it
says which files the table knows.

## Known gaps

- The Keyboard Component's tape drive is built from its 6502's ROM alone: its tapes (a program's data
  and sound on each) were dumped by its collectors to 4-track recordings that haven't been published,
  so there's nothing to check it against, and its programs' cassettes can't be played. How fast it
  winds and gets up to speed are chosen to suit the ROM's seeking, and the blank cassette's layout is
  worked out from what the ROM and BASIC ask of it; its audio tracks play silence. `TAPE` with a data
  cassette in starts nothing the console can come back from without a reset. Its cursor's look (a
  solid block here) and where its text sits on the STIC's picture are MAME's choices, not measured (see
  `src/intv/kc.c`).
- A raw dump whose layout MAME doesn't list and can't be told from its jumps, with no `.cfg` beside
  it, starts in the wrong place.
- The LTO Flash's mapper is jzIntv's model of it, checked only by a test program of this core's own,
  not against the cartridge, and jzIntv's extended CPU instructions for it aren't there (see
  `src/intv/intv.c`). LUIGI files follow jzIntv's reader (there's no document for them) and were checked
  only with files jzIntv's converters made; scrambled ones aren't read.
- The TutorVision follows jzIntv's notes alone (MAME doesn't have it), and wasn't checked with its ROMs,
  which weren't on hand. The PAL console's colours are jzIntv's, not measured from a console.
- Of jzIntv's other features, its PC adapters for real hand controllers and Emu-Link's raw event call
  (see [Emu-Link](#emu-link)) aren't there. Its cheats are pokes on a key press; here a code
  holds its value every frame (see [Cheats](#cheats)).
- Cheats write RAM only, not a cartridge's ROM; the Keyboard Component's RAM, the LTO Flash's and the
  Channel F's 2102 cartridges' bits (reached through ports) can't be written by a code.
- The ECS's cassette keeps the bytes saved, not the sound a tape would hold, and its printer takes
  each byte at once.
- Intellivision: the ECS's music keyboard is plugged in by itself only for the games known to want it
  (by CRC); for any other program built for it, the ECS Keyboard option plugs it in.
- Philips' Service Test cartridges: their LED digits are drawn over the picture's top right corner.
- Odyssey²: the PAL console's character height and sound aren't checked against one; the Chess
  Module is known only from MAME's description of it, and the service test cartridges' LED digits too. The Voice's speech isn't checked against a real
  module, only against MAME's.
- Videopac+: the EF9340 draws each line as the 8245 does, at its HBLANK, and does each transfer at
  once; only its busy flag is timed (where its windows fall in the 8245's line is a choice). One of the 16K board's games stops at times, as MAME notes it does there
  too. The C52, the Jopac and the Odyssey³ are known only from MAME's description of them (their
  clocks, the Odyssey³'s picture placing and keyboard), checked against no console; the Jopac's
  colours are the 8245's RGB levels, as MAME has them.
- Home Computer Module: known only from MAME's description of it and TU Wien's measurements of the
  tapes it makes; the recorder's input, a detector of the tone's presence, is fitted to those and to
  the BASIC's routines, not taken from the module's circuit. The 32K is known from MAME's description
  and owners' reports of fitting two more chips (the BASIC then says 30459 bytes free); where the board
  decodes them is inferred (at C000-FFFF, as CLEAR 50,-2 puts the top of the BASIC's memory there).
  A save state holds the tape's position, not what's on it: loading an older state doesn't take a
  recording made since off the tape, as it wouldn't from a real one.
- Adventure Vision: the mirror turns at one speed, 14 half turns a second, as MAME has it (a real one's
  differs a little from console to console), and the picture is each half turn's light held still,
  without the flicker of the real thing. The wiring, the mirror's sync pulse and how soon the LEDs go
  dark are known only from MAME's driver.

- Arcadia 2001: the UVI's own font hasn't been dumped, so its 56 characters are drawn after the
  specification's figures; the length of vertical reset (19 lines) comes from notes measured on a
  console, and the objects' offsets, the pots' 10-line delay and the noise's shift register from
  MAME; the PAL machines' timing is the NTSC one's with 50 more lines, unchecked. The Palladium is
  known only from MAME's keypads and WinArcadia's guide's memory map (no document of Neckermann's has
  been found); the MPT-03 group's differences from the Emerson, which WinArcadia's guide says keep some
  games from running on the other groups, aren't described anywhere found, so they aren't there. The
  console's reset button is the frontend's reset (the 2650 alone, as the guide says a soft reset leaves
  the UVI and RAM as they were).
- VC 4000: the length of vertical reset (43 lines) and the objects' and score's places come from the
  data sheet and MAME where the 2621 sync generator's timing isn't documented here. Bit 5 of 1E80
  isn't wired to the picture: on a clone it's documented to invert the screen's and bars' colours, but
  on the VC 4000 itself it's said to change their brightness, by an amount not found. Background
  Brightness's Half dims the screen and the bars by half, a guess at the amount.
- Elektor TV Games Computer: the sound board's explosion is a guess at how it sounds, its other
  effects (1E80's other bits) aren't known, and its PSGs' clock is taken to be the 2650's; its
  cassette has only been tried with tapes it made; programs start with the interrupt inhibited,
  which two need.
- Channel F: a write to the video RAM takes effect at once (a real console needs a short wait after
  each, or it leaves gaps), the picture is taken a row at a time, and the 3851 PSUs' timers and
  interrupts aren't there (their vectors are mask options nobody has published; no known game uses
  them). The 3853's timer and interrupt follow Fairchild's User's Guide, but no known game uses them
  to check against; what the 3853 holds at power is a choice. One 2K cartridge is taken to carry a
  3853 too, as its program needs XDC to swap (see the notes in `src/channelf/channelf.c`). The tones' decay is MAME's
  measurement and the beeper's least sounding time its estimate. Achievements see the F8's 64 bytes
  of scratchpad, the video RAM and a cartridge's RAM (its 2K, or a 2102's bits) at RetroAchievements'
  addresses.
- PV-1000: the controllers answer at once (the console's take a few dozen of the Z80's clocks), and
  turning the display on in the middle of a line doesn't draw the few pixels of noise the console does.
  The Z80's clock is MAME's (the notes don't give it).
- Astrocade: no cartridge is known to use the light pen, so it was checked only with the BIOS's own
  feedback; how far from the beam a real pen sees it isn't known, so it latches the pixel it points at.
  The commercial machine of the designers' handbook is the high-resolution arcade board (Midway's games
  on these chips, MAME's arcade driver), not a console, so it isn't here. The 300-baud box records and
  loads as its schematic (in the 1979 Bally BASIC Hackers Guide) and the BASICs' routines show: its
  decoder's shift registers and XORs count the tone's edges both ways, so a tape loads either way up.
  The box's oscillator is taken as exactly its 38.4 kHz, and a tape's samples are joined by straight
  lines as they play; the decoder needs each edge within about 50 us of where it belongs, so a square
  wave resampled to a low rate without smoothing may not load (as on the real box). The squarer's
  threshold is the other interfaces' (a recording's level in volts isn't known). When the tone changes
  just as the decoder's counter would reach the middle of a bit, the counter's reset is taken to win
  the race. No tape of any of the BASICs was at hand, so the
  interfaces were checked by saving a program and loading it back (the box also with a tape made for
  the test). The boards' range switch follows the one paragraph known of it (Paul Thacker's notes in
  MAME's source): what happens to a cartridge left in at 2K isn't known, so the board takes its place.
  The VIPER's keyboard isn't there (nor in MAME: the VIPER's BASIC runs from the keypad; no VIPER
  manual or schematic was found to give its keys and their codes); the R&L board is its full 44K (its
  switches for each 2K aren't there), the Blue RAM's I/O chip has no strobed modes (no data sheet was
  found), and the Blue RAM's utility, which drives something unknown on
  its I/O chip, doesn't start. The sound's noise and vibrato are MAME's, and the palette is MAME's.
  Achievements see the 4K of screen RAM, not a board's.
- Studio II: the beeper's tone is MAME's 300 Hz (no schematic or measurement was found). The 1861's
  timing follows RCA's data sheet to the cycle, so a game that holds off its interrupt by a long
  instruction at the wrong moment gets the frame the data sheet warns of; three homebrew games of 2000
  show an all-white frame now and then for it. RCA's documents give that frame; no report from a real
  console says whether those games flash on one. On the MPT-02, colour comes on with the first write to
  the colour RAM, as RCA's data sheet wires the 1864; the games that never write it (25 of the 36
  Studio II cartridges in MAME's list) show white dots on the blue background, where MAME turns colour
  on regardless and shows them in the colour RAM's colour 0 (black); how the console wires it isn't
  known. The MPT-02's window is centred in the picture's unblanked lines, as the data sheet doesn't give
  its place to the line; the background's dimming follows MAME's resistor values for the board. The
  Visicom follows MAME's map and colours, with no document of Toshiba's; its line is kept at the 1861's
  14 cycles, where MAME measured a line a clock longer, and its beeper is MAME's 300 Hz.
- Vectrex: GCE documented neither the 3D Imager's motor nor which line drives it. IO6 drives it here,
  as in MAME (a maker of replica imagers wires IO5, which the games drive the same way), and how fast
  it spins up is a guess that lets the games bring it into step within three seconds. The light pen's
  reach (3 pixels) and how long it keeps seeing the beam after it passes (10 µs) are guesses too. No
  game is known that wants the pen in the first port, so it was checked only with a test program. A
  controller's fourth button in the first port doesn't drive FIRQ, though the schematic wires it there,
  as no game here unmasks FIRQ but a prototype test cartridge. Whether a RAM cartridge
  kept its RAM with a battery isn't known, so it doesn't. No overlays come with the core: the picture
  is white on black until one is given. The screen has no frame of its own: the console runs on without
  a break, each game pacing its refresh with the VIA's timer 2 at the period it sets (some set 45,000
  or 49,152 cycles rather than the executive's 30,000, and run at that speed), and a frame here is the
  screen as it stands after each 30,000 cycles, so a game at another period drifts through the frames
  and may flicker as it does on the screen itself. One prototype's dump calls into
  the middle of an instruction and hangs after about 22 seconds of its attract mode; the other dump of
  the same game plays. Nothing published on the speech add-on was on hand: its wiring (a serial
  receiver at 9,600 baud on the port's first pin, the chip's LRQ on its second) is read from what its
  games do. A third homebrew game sends codes for the later VecVox's different chip (a SpeakJet, which
  isn't emulated), so it stays silent. A state keeps the picture at its Resolution, so it is larger above 1x (up to 16
  times the picture's 172 KB at 4x, six times that with the 3D Imager); one saved at any Resolution
  loads at any other, the phosphor's glow redrawn coarser or finer for the few frames it lasts. Changing
  Resolution while a game runs changes the state's size, which RetroArch's rewind doesn't follow until
  the game is started again. At 1x an overlay PNG smaller than the picture is still enlarged by repeating
  its pixels, as before, so 1x pictures stay as they were.
- Cassette Vision: Epoch published nothing, and the chip's designer's notes don't cover every
  instruction or cartridge. Two subtractions the games use are taken as MAME reads them; that comparing
  a sprite's first word ignores its PRIO bit is inferred from the games; three cartridges' wiring isn't
  in the designer's table and is taken from how their programs read the controls (see the notes at the
  end of `src/cv/cv.c`). The sound's filtering and the knobs' range aren't measured on a console. The
  light gun's latch and trigger are read from the instruction table and the wiring, as the notes don't
  describe them, and how bright a dot it sees is a choice. No NEC document sets the uPD774 and uPD778
  apart from the uPD777; the uPD778 cartridge's reverberating circuit is taken from the designer's
  drawing of it, its effect on the REV pin inferred.
- Super Cassette Vision: Epoch published nothing. The video chip's timing, its hold on the CPU, its
  registers and its sprites follow a probe of a real one; the rest follows MAME, and the European
  console, which nobody has measured, is taken to be the Japanese one at MAME's crystal and 294 lines.
  All 208 by 232 pixels the chip draws are shown, at 1.34:1: a TV hides some of the edges, where a few
  games keep things not meant to be seen. Where in an instruction the CPU's access to the video RAM
  falls, which decides the 4 pixels of a sprite it takes, is placed as closely as the core times the
  CPU, not to the clock. The sound processor's instructions that the console's program doesn't use do
  nothing. The cartridges with batteries for their RAM are the three the time's sources name; the
  other two cartridges with RAM lose it at power off.

## Credits

Code taken from other projects, each under its own license (see License):

- **RetroArch** (MIT, public domain): libretro-common, the LZMA SDK and rcheevos, in Arqulators'
  `deps/`.
- **stb_truetype** (Sean Barrett, public domain or MIT): the app's text, in Arqulators' `app/`.
- **Inter** (The Inter Project Authors) and **Chakra Petch** (The Chakra Petch Project Authors),
  OFL-1.1: the app's fonts.

Written from the manufacturers' documents: General Instrument's CP-1600 Microprocessor Users Manual
(May 1975), its 1978 GIMINI book of TV game circuits (the PAL console's too), and its AY-3-8910 family
data sheet; and Schell's Electronics' manual for the Intellicart, for its `.rom` and `.cfg` files and
its bank switching. For the Keyboard Component, Mattel's Keyboard Component Owner's Book (revised
edition, August 1980), Texas Instruments' TMS9927/TMS9937 Single-Chip Video Timers/Controllers Data
Manual (June 1982) and SMC's CRT5027 data sheet, with Mattel's own 6502 ROM
for how the text's memory and cursor are wired and for its tape drive; what its makers told collectors
(on AtariAge and the Intellivision Wiki) of its clocks and shared RAM, and what collectors measured of
its tape drive (on AtariAge). Read for its tapes' format, without code taken, Frank Palazzolo's
**kctools** (the sync, the rows and the error-correcting code its collectors decoded).

For the Odyssey²: Intel's MCS-48 manuals (the 8048), Dan Boris's Odyssey 2 Technical Specs (the 8244's
registers, the console's wiring and timing) and Paul Robson's disassembly of its BIOS; for the
Videopac+, Thomson-EFCIS's EF9340/EF9341 data sheet (1981) and its application note NA-006A. Read for
how the hardware behaves where those are silent, without code taken, **MAME 0.289's Odyssey² driver**
(BSD-3-Clause: Peter Trauner, Wilbert Pol, hap; the 8244's drawing, collisions, beam, sound and PAL
timing, its palette, the boards, The Voice's and the Chess Module's wiring, the Videopac+'s
wiring and colour mixing, and the C52's, Jopac's and Odyssey³'s clocks and differences),
its **EF9340/41** (BSD-3-Clause: Wilbert Pol, hap), its **Home Computer Module** (homecomp.cpp,
BSD-3-Clause: hap; the module's wiring), and its software list (CC0). For the module's tapes, TU Wien's
measurements of a real G7400 and C7420 (Guttenbrunner, Ghete, John, Lederer and Rauber, "Digital
Archaeology: Recovering Digital Objects from Audio Waveforms", iPRES 2009) and the recordings the project
published.

For the Adventure Vision: National's COP410L/COP411L data sheet (March 1992), and the same 8048. Read
for how the hardware behaves, without code taken, **MAME 0.289's Adventure Vision driver**
(BSD-3-Clause: Dan Boris, hap; the console's wiring, the LEDs' latches and timing, the mirror's sync,
the controller and the sound's volume) and its software list (CC0).

For the Arcadia 2001: Signetics' 2650 Microprocessor manual (1975) and its 1982 MOS Microprocessor
Data Manual, and its 2637 UVI preliminary specification (with the notes measured on a console written
on the copy passed around). Read for how the hardware behaves where those are silent, without code
taken, **MAME 0.289's Arcadia driver** (GPL-2.0-or-later: Peter Trauner, with notes by Manfred
Schneider, Paul Robson and plgDavid; the memory map and keypads, the colours, the objects' offsets,
the pots, the noise, the Palladium's keypads) and its **2650** (BSD-3-Clause), and its software list
(CC0); and James Jacobs' coding guide for WinArcadia (Amigan Software; the Palladium's memory map).

For the VC 4000: Signetics' 2636 PVI data sheet (Valvo's preliminary specification), and, read for
behaviour without code taken, **MAME 0.289's VC 4000 driver** (GPL-2.0-or-later: Peter Trauner and Robbbert,
with thanks to Manfred Schneider) and its **s2636** (BSD-3-Clause, Vas Crabb), and its software lists
(CC0: the VC 4000's and its clones'); and WinArcadia's coding guide (the half-bright background). For the
Elektor TV Games Computer: MAME's **elektor driver** and RetroAchievements' memory map, read the same way.

For the PV-1000 (Casio published nothing): the hardware notes on the Obscure nesdev wiki's Casio PV-1000
pages (measured timings, the gate array's registers, the picture's fetches, the sound's mixing and
filters), and, read for behaviour without code taken where those are silent, **MAME 0.289's PV-1000
driver** (BSD-3-Clause: Wilbert Pol, with plgDavid's and lidnariq's findings) and its software list
(CC0).

For the Channel F (Fairchild published nothing on the console): Fairchild's F8 Guide to Programming
and F8 User's Guide (1977) and its F3850 CPU data sheet (1982), the VES wiki's hardware pages (the video
RAM, the palettes, the tones) and Sean Riddle's Channel F notes (the cartridges, the 2102's wiring);
and, read for behaviour without code taken where those are silent, **MAME 0.289's Channel F driver**
(GPL-2.0-or-later: Juergen Buchmueller, Frank Palazzolo, Sean Riddle; the ports, the palette, the
sound's decay) and its **cartridges** (BSD-3-Clause, Fabio Priuli), and its software list (CC0).

For the Astrocade: Dave Nutting Associates' "Home Video Game System" handbook (1978), the designers' own
manual of the hardware; and, read for behaviour without code taken where it is silent, **MAME 0.289's
Astrocade drivers and sound device** (BSD-3-Clause: Nicola Salmoria, Mike Coates, Frank Palazzolo, Aaron
Giles, Dirk Best; the palette, the noise and vibrato), its **cartridge, expansion and cassette devices**
(BSD-3-Clause: Fabio Priuli, Ryan Holtz; with Paul Thacker's notes on the RAM boards) and its INS8154
(BSD-3-Clause: Dirk Best), and its software list (CC0); Bally Alley's memory maps of the 256K and 512K
flash cartridges, and its notes on the 300-baud interface's sockets; Bally's instructions for the
300-baud audio cassette interface (1978), and the "Bally BASIC Hackers Guide" (1979, Bally Alley's
scan), whose appendix gives the box's schematic, parts list and board.

For the Studio II: RCA's CDP1861C data sheet (its timing diagrams and application notes) and its User
Manual for the CDP1802 COSMAC Microprocessor (MPM-201A); and, read for behaviour without code taken
where those are silent, **MAME 0.289's Studio II driver and CDP1861** (BSD-3-Clause: Curt Coder; the
console's wiring, the beeper's tone) and its software list (CC0). For the MPT-02: RCA's CDP1864C data
sheet (its block diagram, truth table, display and timing diagrams); and, read for how the board is
wired without code taken, MAME 0.289's Studio II driver and **CDP1864** (BSD-3-Clause: Curt Coder; the
memory map, the colour RAM's wiring and the board's resistor values). For the Visicom: MAME 0.289's
Studio II driver, read the same way (its memory map, ports, colour planes and palette, and its board
notes), and its Visicom software list (CC0).

For the Vectrex: Motorola's MC6809 data sheets and programming manual, Rockwell's R6522 data sheet,
General Instrument's AY-3-8910 family data, GCE's service manual and schematic and its light pen and 3D
Imager documents, Dallas Semiconductor's DS2430A data sheet, and GI's SP0256-AL2 data sheet (the speech
add-on's allophones); and, read for behaviour without code
taken where those are silent, **MAME 0.289's Vectrex driver and 6522 VIA** (BSD-3-Clause: Mathis
Rosenhauer, Peter Trauner; the analog side's scale and delay, the ports' wiring, the 3D Imager's discs
and the eye each half turn is for, the RAM cartridges)
and its software list (CC0).

For the Cassette Vision: **the uPD777's designer's notes** (his "uPD777 Design Note", with the
instruction set and the chip as Verilog he wrote to reproduce it, his "777 to YUV" system design, and
his drawings of the console and the cartridges, at oguchi-rd.com); and, read for behaviour without code
taken, **MAME 0.289's cassvisn driver** (the two subtractions the design note leaves out) and its
software list (CC0).

For the Super Cassette Vision: NEC's uPD7801 data sheet (its 1982 Microcomputer Catalog); **David
Hunter's notes on probing a console's TV-1** (`doc/epochtv1.txt` of his SuperCassetteVision_MiSTer
core, GPL-2.0) and that core's TV-1 and console, read for behaviour without code taken (the video
chip's timing, its waits, registers, sprite copy, sprite drawing and address decoding); and, read for behaviour
without code taken (Epoch and NEC published nothing else that's been found), **MAME
0.289's scv driver, its cartridges, its uPD7801 and its uPD1771** (BSD-3-Clause: Wilbert Pol, Fabio
Priuli, Juergen Buchmueller; the video chip, the console's wiring, the sound processor, the opcodes'
encodings the data sheet leaves out) and its software list (CC0).

Read for how the hardware behaves, without code taken: **MAME 0.285's Intellivision driver**
(BSD-3-Clause: Nathan Woods, Frank Palazzolo, Fabio Priuli; its timings, palette, memory map,
cartridge boards, the ECS's keyboards and the Intellivoice's mix) and its software lists and hash file
(CC0), from which `tools/intvsets.py` makes the table of cartridge layouts, and **MAME 0.289's
Keyboard Component** (`intvkbd`, the same authors; its 6502's map and I/O, its keyboard's matrix and
the text's drawing); and **jzIntv's
documentation and source** (GPL-2.0-or-later: Joe Zbiciak and others), for the STIC's and the hand
controllers' details, the ECS (its cassette and printer port), switched ROM, the PAL console's timing
and colours (with Oscar Toledo G.), the `.cfg` and `.rom` files' later additions, the JLP board, the
LTO Flash's mapper and its LUIGI files, the Intellivision II's RAM, the TutorVision, the STIC's
aliases, Emu-Link's calls (with its SDK's macros, CC0) and its palette files' format.

## License

Distributed under the GNU General Public License, version 2 or (at your option) any later version
(`LICENSE`). Each part keeps its own notice:

| Part | License |
| --- | --- |
| `src/`, `libretro/`, `tests/`, `tools/`, `app/`, `app.cmake` | GPL-2.0-or-later |
| `src/intv/layouts.inc` | GPL-2.0-or-later, made from MAME's software list and hash file (CC0-1.0) |
| `arqulators/` | Arqulators' own (see its README) |
