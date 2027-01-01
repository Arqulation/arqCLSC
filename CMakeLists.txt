cmake_minimum_required(VERSION 3.13)
project(arqCLSC C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

set(CORE_SOURCES
	src/intv/intv.c
	src/intv/emulink.c
	src/intv/kc.c
	src/o2/o2.c
	src/o2/chess.c
	src/o2/computer.c
	src/av/av.c
	src/arcadia/arcadia.c
	src/vc4000/vc4000.c
	src/wavtape/wavtape.c
	src/pv1000/pv1000.c
	src/channelf/channelf.c
	src/astrocade/astrocade.c
	src/studio2/studio2.c
	src/vectrex/vectrex.c
	src/vectrex/overlay.c
	src/scv/scv.c
	src/cv/cv.c
	src/upd1771/upd1771.c
)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	include(CheckCSourceCompiles)
	check_c_source_compiles("#if !defined(__ARM_ARCH) || __ARM_ARCH < 7 || __ARM_ARCH_PROFILE == 'M'
#error not ARMv7-A or later
#endif
int main(void) { return 0; }" ARQ_CLSC_THUMB2)
	# Thumb-2's smaller machine code improves i-cache locality and cuts the binary's size by about 20%
	if(ARQ_CLSC_THUMB2)
		add_compile_options(-mthumb)
		add_link_options(-mthumb)
	endif()
endif()

# Arqulators, from the arqulators submodule (git submodule update --init): the shared AY-3-8910 PSG,
# SP0256 speech processor, MCS-48 CPU and 6502, libretro.h and the libretro core's options, RetroArch's
# archive reading, and the app.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqulators/CMakeLists.txt)
	message(FATAL_ERROR "arqCLSC builds with the arqulators submodule: git submodule update --init")
endif()
add_subdirectory(arqulators)

add_library(arq_clsc STATIC ${CORE_SOURCES})
target_include_directories(arq_clsc PUBLIC src)
target_link_libraries(arq_clsc PUBLIC arqulators-ay8910 arqulators-sp0256 arqulators-mcs48 arqulators-z80 arqulators-m6502 arqulators-m6522 ZLIB::ZLIB m)
target_compile_options(arq_clsc PRIVATE -O3 -falign-functions=64)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo)
if(ipo)
	set_property(TARGET arq_clsc PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# Headless runners for games and test ROMs, the Intellivision's (clscrun), the Odyssey²'s (o2run), the
# Adventure Vision's (avrun), the Arcadia 2001's (arcrun), the VC 4000's (vcrun), the PV-1000's
# (pvrun), the Channel F's (chfrun), the Astrocade's (astrorun), the Studio II's (s2run), the
# Vectrex's (vxrun), the Super Cassette Vision's (scvrun) and the Cassette Vision's (cvrun), and clscrun built to trace each
# instruction (for comparing with MAME's debugger), its core compiled apart so the library's has no
# trace in it
add_executable(clscrun tests/clscrun.c)
target_link_libraries(clscrun arq_clsc m)
add_executable(o2run tests/o2run.c)
target_link_libraries(o2run arq_clsc m)
add_executable(avrun tests/avrun.c)
target_link_libraries(avrun arq_clsc m)
add_executable(arcrun tests/arcrun.c)
target_link_libraries(arcrun arq_clsc m)
add_executable(vcrun tests/vcrun.c)
target_link_libraries(vcrun arq_clsc m)
add_executable(pvrun tests/pvrun.c)
target_link_libraries(pvrun arq_clsc m)
add_executable(chfrun tests/chfrun.c)
target_link_libraries(chfrun arq_clsc m)
add_executable(astrorun tests/astrorun.c)
target_link_libraries(astrorun arq_clsc m)
add_executable(s2run tests/s2run.c)
target_link_libraries(s2run arq_clsc m)
add_executable(vxrun tests/vxrun.c)
target_link_libraries(vxrun arq_clsc m)
add_executable(scvrun tests/scvrun.c)
target_link_libraries(scvrun arq_clsc m)
add_executable(cvrun tests/cvrun.c)
target_link_libraries(cvrun arq_clsc m)
# The CPUs' instructions against their makers' manuals: the COP411L's (National's data sheet), the 2650's
# (Signetics'), the F8's (Fairchild's), the CDP1802's (RCA's) and the 6809's (Motorola's)
add_executable(coptest tests/coptest.c)
target_include_directories(coptest PRIVATE src)
add_executable(s2650test tests/s2650test.c)
target_include_directories(s2650test PRIVATE src)
add_executable(f8test tests/f8test.c)
target_include_directories(f8test PRIVATE src)
add_executable(cdp1802test tests/cdp1802test.c)
target_include_directories(cdp1802test PRIVATE src)
add_executable(m6809test tests/m6809test.c)
target_include_directories(m6809test PRIVATE src)
add_executable(upd7801test tests/upd7801test.c)
target_include_directories(upd7801test PRIVATE src)
# The Intellivision's add-ons through its bus (the JLP board's X-registers), no ROMs needed
add_executable(intvtest tests/intvtest.c)
target_link_libraries(intvtest arq_clsc m)
add_executable(clsctrace tests/clscrun.c ${CORE_SOURCES})
target_include_directories(clsctrace PRIVATE src)
target_compile_definitions(clsctrace PRIVATE INTV_TRACE=intvTrace INTV_GROM_HIGH=0xFF00 CP1610_SWD_LOW)
target_link_libraries(clsctrace arqulators-ay8910 arqulators-sp0256 arqulators-mcs48 arqulators-z80 arqulators-m6502 arqulators-m6522 ZLIB::ZLIB m)
target_compile_options(clsctrace PRIVATE -O2)

# The libretro core, with Arqulators' libretro pieces (core options) and RetroArch's archive reading for
# games in a .zip or .7z (arqulators-archive)
add_library(arq_clsc_libretro SHARED libretro/libretro.c libretro/oskpages.c)
if(ANDROID)
	set_target_properties(arq_clsc_libretro PROPERTIES OUTPUT_NAME arq_clsc_libretro_android)
endif()
target_link_libraries(arq_clsc_libretro arq_clsc arqulators-libretro arqulators-archive ZLIB::ZLIB m)
set_target_properties(arq_clsc_libretro PROPERTIES PREFIX "")
if(APPLE)
	# Apple's linker has no version script; it exports by name and refuses undefined names by itself
	target_link_options(arq_clsc_libretro PRIVATE -Wl,-exported_symbol,_retro_*)
else()
	target_link_options(arq_clsc_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)
endif()

# arq_clsc, the standalone app: Arqulators' (arqulators/app) with the core linked in, named by app.cmake
option(ARQ_CLSC_APP "Build arq_clsc, the standalone SDL2 app" OFF)
if(ARQ_CLSC_APP)
	arqulators_app(arq_clsc-app DESCRIPTOR ${CMAKE_CURRENT_SOURCE_DIR}/app.cmake
		SOURCES libretro/libretro.c libretro/oskpages.c app/hooks.c INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/libretro
		LIBS arq_clsc arqulators-libretro)
endif()

# Drives the libretro core like a frontend and checks save states replay exactly
add_executable(coretest tests/coretest.c)
target_include_directories(coretest PRIVATE arqulators/libretro)
target_link_libraries(coretest ZLIB::ZLIB dl)
