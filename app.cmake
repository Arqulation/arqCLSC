# What the standalone app (Arqulators' app/) is for this core: its names, Android package, look and the
# games it opens. CMake writes them into app-info.h for the C code.
set(APP_ID arq_clsc)
set(APP_NAME arqCLSC)
set(APP_WORDMARK ARQCLSC)
set(APP_ACCENT Tan)
set(APP_JAVA_PACKAGE org.arq_clsc.app)
set(APP_JAVA_CLASS Arq_clsc)
# Its version, and how it's built: the CMake option that turns it on, and its target.
set(APP_VERSION 1.2.2)
set(APP_BUILD_OPTION ARQ_CLSC_APP)
set(APP_BUILD_TARGET arq_clsc-app)
# For the desktop: what it is, and the files it opens.
set(APP_COMMENT "Mattel Intellivision, Magnavox Odyssey2, Entex Adventure Vision, Emerson Arcadia 2001, Interton VC 4000 (and the Elektor TV Games Computer), Casio PV-1000, Fairchild Channel F, Bally Astrocade, RCA Studio II (and its colour MPT-02), Toshiba Visicom, GCE Vectrex, Epoch Cassette Vision and Epoch Super Cassette Vision emulator")
set(APP_MIME application/zip)
# The console's screen: the window is a multiple of it before a game says its own.
set(APP_WINDOW 176 224)
# The game list's files (archives too), and what's looked for inside an archive. A Studio II cartridge of one
# chip is a whole game in its .u1.
set(APP_EXTENSIONS int bin rom luigi chf st2 vec gam tvc pgm u1 zip 7z)
# What the core's .info has that the list leaves out: these are only ever parts of a cartridge's set, which
# the core puts together from the set's archive.
set(APP_UNLISTED u2 0 1 s01)
set(APP_ARCHIVED int bin rom luigi chf st2 vec gam tvc pgm u1 u2 0 1)
# The systems: each one's key (its folder setting is <key>_folder), name, and the folder names it's
# found by in the Games folder (its key and these, any case).
set(APP_SYSTEMS intellivision odyssey2 advision arcadia vc4000 elektor pv1000 channelf astrocade studio2 visicom vectrex cassvisn scv)
set(APP_SYSTEM_intellivision "Intellivision" intv "mattel intellivision")
set(APP_SYSTEM_odyssey2 "Odyssey2" o2 videopac "magnavox odyssey2" "philips videopac" "odyssey 2" "videopac+"
	videopacplus "philips videopac+" g7400)
set(APP_SYSTEM_advision "Adventure Vision" av "entex adventure vision" "adventure vision")
set(APP_SYSTEM_arcadia "Arcadia 2001" arcadia "emerson arcadia 2001" "arcadia 2001")
set(APP_SYSTEM_vc4000 "VC 4000" vc4000 "interton vc 4000" "vc 4000")
set(APP_SYSTEM_elektor "Elektor TV Games Computer" elektor "elektor tv games computer")
set(APP_SYSTEM_channelf "Channel F" channelf "fairchild channel f" "channel f")
set(APP_SYSTEM_pv1000 "PV-1000" pv1000 "casio pv-1000" "pv-1000")
set(APP_SYSTEM_astrocade "Astrocade" astrocde "bally astrocade" "bally professional arcade")
set(APP_SYSTEM_studio2 "Studio II" studio2 "rca studio ii" "studio ii")
set(APP_SYSTEM_visicom "Visicom" visicom "toshiba visicom")
set(APP_SYSTEM_vectrex "Vectrex" vectrex "gce vectrex" "milton bradley vectrex")
set(APP_SYSTEM_cassvisn "Cassette Vision" "epoch cassette vision" "cassette vision" cassettevision)
set(APP_SYSTEM_scv "Super Cassette Vision" scv scv_pal "epoch super cassette vision" "super cassette vision")
# The keyboard's default keys, as SDL names them (NONE for none), in libretro's order: B, Y, Select,
# Start, Up, Down, Left, Right, A, X, L, R, L2, R2, L3, R3. APP_BUTTON_NAMES names them in the menus,
# - for one the core doesn't use, and APP_BUTTON_ORDER lists them by libretro's numbers.
# Z, A and X are the top, lower left and lower right buttons; Enter and Backspace Enter and Clear; 1 to 4,
# 0 and 5 the keys they name (the core takes the whole row of digits and the number pad as the keypad
# too). None is one of the app's own keys (R is Rewind, P Pause, Tab Fast-Forward). On the Odyssey2 the
# keyboard is its keyboard, the pads' keys left alone while a key is down; names after a slash are its.
set(APP_KEYS Z A BACKSPACE RETURN UP DOWN LEFT RIGHT X NONE 1 2 3 4 0 5)
set(APP_BUTTON_NAMES "Top Buttons / Button" "Lower Left Button / No" "Clear / Enter" "Enter / 1" Up Down Left Right
	"Lower Right Button / Button" "0 (Stick Off) / Yes" 1 2 3 4 0 5)
# The side buttons, Enter and Clear, the disc, then the keys.
set(APP_BUTTON_ORDER 0 1 8 3 2 4 5 6 7 10 11 12 13 15 14 9)
# Help texts that name the console's buttons and what the app draws over its picture.
set(APP_HELP_SWAP "Off: A is the lower right button and B the top ones. On: A and B swap, and X and Y.")
