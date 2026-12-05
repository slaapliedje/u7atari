cmake_minimum_required(VERSION 3.20)
project(u7atari VERSION 0.3.0 LANGUAGES C CXX ASM)

# Which game: "Black Gate" or "Serpent Isle" (both ultima7-portable trees share plat.h).
set(U7_GAME "Black Gate" CACHE STRING "Upstream ultima7-portable game to build")
set(U7_UPSTREAM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/upstream/ultima7-portable/${U7_GAME}")
if(NOT EXISTS "${U7_UPSTREAM_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Missing ${U7_UPSTREAM_DIR}; run: git submodule update --init")
endif()

# Cross-compiled, this builds the Atari game. Built for the PC, it builds u7host instead: the
# same game with platform/host, the lockstep reference the Atari build is compared with
# (tools/lockstep-compare.sh). Build that 32-bit, as the Atari is:
#   cmake -B build-host -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32
if(CMAKE_CROSSCOMPILING)
    set(U7_HOST OFF)
else()
    set(U7_HOST ON)
endif()

# Upstream builds the game as the u7_game object library; we supply the backend instead of
# libmatoya, munt and Nuked OPL3.
set(U7_BACKEND_MATOYA OFF CACHE BOOL "" FORCE)
# The game's arena: upstream gives it 32 MB, of which the game uses about 2 MB (both games,
# measured under Hatari). 4 MB leaves room to spare and lets a 14 MB Falcon run from ST RAM.
set(U7_ARENA_KB 4096 CACHE STRING "The game's arena, in K")
add_compile_definitions("LINEAR_MEMORY_SIZE=(UINT32_C(${U7_ARENA_KB})<<10)")
set(U7_FAR_HEAP_KB 1024 CACHE STRING "The far heap, part of the arena, in K")
add_compile_definitions("FAR_HEAP_AREA_SIZE=(INT32_C(${U7_FAR_HEAP_KB})<<10)")
set(U7_SHAPE_POOL_KB 570 CACHE STRING "The shape cache, in Voodoo memory, in K")
add_compile_definitions("SHAPE_POOL_SIZE=(INT32_C(${U7_SHAPE_POOL_KB})<<10)")

if(U7_HOST)
    add_subdirectory("${U7_UPSTREAM_DIR}" game)
    file(GLOB U7_HOST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/common/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/host/*.c")
    add_executable(u7host ${U7_HOST_SOURCES} tests/save_test.cpp tests/speech_hook.cpp)
    # The engine test on the PC (engine/README.md): views of the world as pictures.
    add_executable(u7engine EXCLUDE_FROM_ALL engine/core/engine.c engine/core/shapes.c
        engine/core/world.c engine/core/kinds.c engine/core/usecode.c engine/core/held.c engine/core/inv.c engine/core/save.c engine/core/opl.c engine/core/talk.c engine/core/route.c engine/core/front.c engine/core/intro.c engine/core/ending.c engine/core/credits.c
        engine/host/main.c)
    target_include_directories(u7engine PRIVATE engine/core)
    # Its dataset: the shapes converted once, for the Jaguar (U7/ENGINE/SHAPES.FLX).
    add_executable(u7jagdata EXCLUDE_FROM_ALL engine/tools/jagdata.c engine/core/engine.c
        engine/core/shapes.c engine/core/world.c engine/core/kinds.c engine/core/usecode.c engine/core/held.c engine/core/inv.c engine/core/save.c engine/core/opl.c engine/core/talk.c engine/core/route.c)
    target_include_directories(u7jagdata PRIVATE engine/core)
    target_compile_options(u7jagdata PRIVATE -O2 -Wall -Wextra)
    # Its sounds: the original's AdLib effects played by upstream's own effects driver, their
    # register writes as DRO captures for adlconvert to render (engine/tools/mksfx.sh).
    add_executable(u7sfxdro EXCLUDE_FROM_ALL engine/tools/sfxdro.cpp
        "${U7_UPSTREAM_DIR}/game/sound/drv/adlib.cpp")
    target_include_directories(u7sfxdro PRIVATE "${U7_UPSTREAM_DIR}/game/sound/drv"
        "${U7_UPSTREAM_DIR}/game/include" "${U7_UPSTREAM_DIR}/platform" platform/common)
    set_source_files_properties("${U7_UPSTREAM_DIR}/game/sound/drv/adlib.cpp" TARGET_DIRECTORY
        u7sfxdro PROPERTIES COMPILE_OPTIONS "-w")
    # Its music: the original's AdLib songs played by upstream's song player and music driver,
    # their register writes recorded (engine/tools/musdro.cpp).
    add_executable(u7musdro EXCLUDE_FROM_ALL engine/tools/musdro.cpp
        "${U7_UPSTREAM_DIR}/game/sound/drv/midiplay.cpp" "${U7_UPSTREAM_DIR}/game/sound/drv/adlibdrv.cpp")
    target_include_directories(u7musdro PRIVATE "${U7_UPSTREAM_DIR}/game/sound/drv"
        "${U7_UPSTREAM_DIR}/game/sound" "${U7_UPSTREAM_DIR}/game/include" "${U7_UPSTREAM_DIR}/platform"
        "${U7_UPSTREAM_DIR}/game/common" "${U7_UPSTREAM_DIR}/game/zevent" "${U7_UPSTREAM_DIR}/game/main/mem"
        "${U7_UPSTREAM_DIR}/game/main" platform/common)
    set_source_files_properties("${U7_UPSTREAM_DIR}/game/sound/drv/midiplay.cpp"
        "${U7_UPSTREAM_DIR}/game/sound/drv/adlibdrv.cpp" TARGET_DIRECTORY u7musdro PROPERTIES
        COMPILE_OPTIONS "-w")
    if(U7_GAME STREQUAL "Serpent Isle")
        target_compile_definitions(u7host PRIVATE U7_SERPENT_ISLE)
    endif()
    # The card's installer (engine/tools/install.cpp): the three tools above linked in as they
    # are (their mains renamed, and the two drivers' hooks that would clash), adlconvert's
    # library (a checkout beside this one, or -DU7_ADLCONVERT_DIR=) for the rendering.
    set(U7_ADLCONVERT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../adlconvert" CACHE PATH "adlconvert's source")
    if(EXISTS "${U7_ADLCONVERT_DIR}/src/render.c")
        add_library(u7inst_adl OBJECT "${U7_ADLCONVERT_DIR}/src/stream.c" "${U7_ADLCONVERT_DIR}/src/import.c"
            "${U7_ADLCONVERT_DIR}/src/render.c" "${U7_ADLCONVERT_DIR}/src/gtl.c" "${U7_ADLCONVERT_DIR}/src/ailopl.c"
            "${U7_ADLCONVERT_DIR}/src/xmidi.c" "${U7_ADLCONVERT_DIR}/third_party/nuked-opl3/opl3.c")
        target_include_directories(u7inst_adl PUBLIC "${U7_ADLCONVERT_DIR}/src"
            "${U7_ADLCONVERT_DIR}/third_party/nuked-opl3")
        set_target_properties(u7inst_adl PROPERTIES EXCLUDE_FROM_ALL TRUE)
        add_library(u7inst_data OBJECT engine/tools/jagdata.c engine/core/engine.c
            engine/core/shapes.c engine/core/world.c engine/core/kinds.c engine/core/usecode.c engine/core/held.c engine/core/inv.c engine/core/save.c engine/core/opl.c engine/core/talk.c engine/core/route.c)
        target_include_directories(u7inst_data PRIVATE engine/core)
        target_compile_options(u7inst_data PRIVATE -O2)
        set_source_files_properties(engine/tools/jagdata.c TARGET_DIRECTORY u7inst_data PROPERTIES
            COMPILE_DEFINITIONS "main=jagdata_main")
        add_library(u7inst_sfx OBJECT engine/tools/sfxdro.cpp "${U7_UPSTREAM_DIR}/game/sound/drv/adlib.cpp")
        target_include_directories(u7inst_sfx PRIVATE "${U7_UPSTREAM_DIR}/game/sound/drv"
            "${U7_UPSTREAM_DIR}/game/include" "${U7_UPSTREAM_DIR}/platform" platform/common)
        target_compile_definitions(u7inst_sfx PRIVATE main=sfxdro_main plat_opl_write=sfx_plat_opl_write
            plat_sound_lock=sfx_plat_sound_lock plat_sound_unlock=sfx_plat_sound_unlock
            DriverClaimChannelEntry=sfx_DriverClaimChannelEntry DriverReleaseChannelEntry=sfx_DriverReleaseChannelEntry)
        target_compile_options(u7inst_sfx PRIVATE -w)
        add_library(u7inst_mus OBJECT engine/tools/musdro.cpp
            "${U7_UPSTREAM_DIR}/game/sound/drv/midiplay.cpp" "${U7_UPSTREAM_DIR}/game/sound/drv/adlibdrv.cpp")
        target_include_directories(u7inst_mus PRIVATE "${U7_UPSTREAM_DIR}/game/sound/drv"
            "${U7_UPSTREAM_DIR}/game/sound" "${U7_UPSTREAM_DIR}/game/include" "${U7_UPSTREAM_DIR}/platform"
            "${U7_UPSTREAM_DIR}/game/common" "${U7_UPSTREAM_DIR}/game/zevent" "${U7_UPSTREAM_DIR}/game/main/mem"
            "${U7_UPSTREAM_DIR}/game/main" platform/common)
        target_compile_definitions(u7inst_mus PRIVATE main=musdro_main)
        target_compile_options(u7inst_mus PRIVATE -w)
        set_target_properties(u7inst_data u7inst_sfx u7inst_mus PROPERTIES EXCLUDE_FROM_ALL TRUE)
        add_executable(u7jaginstall EXCLUDE_FROM_ALL engine/tools/install.cpp $<TARGET_OBJECTS:u7inst_adl>
            $<TARGET_OBJECTS:u7inst_data> $<TARGET_OBJECTS:u7inst_sfx> $<TARGET_OBJECTS:u7inst_mus>)
        target_include_directories(u7jaginstall PRIVATE "${U7_ADLCONVERT_DIR}/src")
        target_compile_features(u7jaginstall PRIVATE cxx_std_17)
        target_compile_options(u7jaginstall PRIVATE -O2 -Wall -Wextra)
        target_link_libraries(u7jaginstall PRIVATE m)
    endif()
    target_compile_definitions(u7host PRIVATE U7_DEBUG_LOG)
    target_include_directories(u7host PRIVATE platform/common
        "${U7_UPSTREAM_DIR}/platform" "${U7_UPSTREAM_DIR}/platform/matoya")
    target_compile_options(u7host PRIVATE -Wall -Wextra)
    set_source_files_properties(tests/save_test.cpp tests/speech_hook.cpp PROPERTIES
        INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:u7_game,INCLUDE_DIRECTORIES>"
        COMPILE_OPTIONS "$<TARGET_PROPERTY:u7_game,COMPILE_OPTIONS>;-w")
    target_link_libraries(u7host PRIVATE u7_game)
    return()
endif()

# The Atari Jaguar (cmake/m68k-jaguar.cmake): the game runs from cartridge ROM with
# platform/jaguar under it; see platform/jaguar/README.md.
if(U7_JAGUAR)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-msoft-float>)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:--include=${CMAKE_CURRENT_SOURCE_DIR}/platform/atari/rtti_align.h>")
    # For profiles that follow the calls all the way up (--profile, tools/jag-profile.py): every
    # function keeps a frame pointer, a little slower.
    option(U7_JAG_FRAME_POINTERS "Jaguar: frame pointers, for whole call chains in profiles" OFF)
    if(U7_JAG_FRAME_POINTERS)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
    endif()
    add_subdirectory("${U7_UPSTREAM_DIR}" game)
    # The terrain picture goes into the viewport by blitter rectangles (platform/jaguar/blit.c).
    target_compile_definitions(u7_game PRIVATE U7_PLAT_COPY_RECT)
    # Shapes are drawn by the GPU, every mode (platform/jaguar/spans.c and spans_gpu.s).
    target_compile_definitions(u7_game PRIVATE U7_SHAPE_SPANS_BACKEND)
    # Without the original's re-summing of the flags and item lookups at every read and write, a
    # check against stray writes that only ever finds memory gone bad.
    target_compile_definitions(u7_game PRIVATE U7_NO_STRAY_WRITE_CHECKS)
    # The resource cache's entries on 8-byte boundaries, so its compaction is blitted (rescache.cpp).
    target_compile_definitions(u7_game PRIVATE U7_CACHE_ALIGN)
    # -O2, which inlines the game's small accessors (at -Os GCC calls them), about 40% faster than
    # -Os; without strict aliasing, which the game's code does not keep to. The usecode interpreter
    # goes wrong under GCC's global CSE at -O2 (bg-tour diverges), so it is built without it.
    target_compile_options(u7_game PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-O2>
        $<$<COMPILE_LANGUAGE:C,CXX>:-fno-strict-aliasing>)
    set_source_files_properties("${U7_UPSTREAM_DIR}/game/inter/inter.cpp" TARGET_DIRECTORY u7_game
        PROPERTIES COMPILE_OPTIONS -fno-gcse)
    # RetroHQ's GameDrive BIOS bindings and the cartridge boot header are not in this repository
    # (no licence; an Atari-signed stub): name copies of them.
    set(U7_GDBIOS_DIR "$ENV{HOME}/dev/etjag/third_party/JagGD" CACHE PATH
        "Folder with RetroHQ's gdbios_bindings.s")
    set(U7_JAG_HEADER "$ENV{HOME}/dev/etjag/originals/jag_boot_header.bin" CACHE FILEPATH
        "The 8 KB universal homebrew boot header")
    set(U7_RMAC "$ENV{HOME}/dev/toolchains/jaguar-sdk/tools/bin/rmac" CACHE FILEPATH "rmac")
    add_custom_command(OUTPUT gdbios.o
        COMMAND "${U7_RMAC}" -fe -o gdbios.o "${U7_GDBIOS_DIR}/gdbios_bindings.s"
        DEPENDS "${U7_GDBIOS_DIR}/gdbios_bindings.s" VERBATIM)
    add_custom_command(OUTPUT spans_gpu.o
        COMMAND "${U7_RMAC}" -fe -o spans_gpu.o
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/spans_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/spans_gpu.s" VERBATIM)
    if(U7_GAME STREQUAL "Serpent Isle")
        set(U7_PRG_NAME SERPENT)
    else()
        set(U7_PRG_NAME ULTIMA7)
    endif()
    # With U7_DEBUG_LOG (for now always): --lockstep and --script, for tests.
    add_executable(u7 platform/jaguar/startup.S platform/jaguar/main.c platform/jaguar/jaguar.c
        platform/jaguar/timer.c platform/jaguar/input.c platform/jaguar/blit.c
        platform/jaguar/files.c platform/jaguar/syscalls.c platform/jaguar/spans.c
        "${CMAKE_CURRENT_BINARY_DIR}/spans_gpu.o"
        platform/common/console.c platform/common/inputq.c platform/common/lockstep.c
        platform/common/pad.c platform/common/script.c platform/common/gm.c
        tests/save_test.cpp tests/speech_hook.cpp "${CMAKE_CURRENT_BINARY_DIR}/gdbios.o")
    set_source_files_properties(tests/save_test.cpp tests/speech_hook.cpp PROPERTIES
        INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:u7_game,INCLUDE_DIRECTORIES>"
        COMPILE_OPTIONS "$<TARGET_PROPERTY:u7_game,COMPILE_OPTIONS>;-w")
    set_target_properties(u7 PROPERTIES OUTPUT_NAME ${U7_PRG_NAME} SUFFIX ".elf")
    target_compile_definitions(u7 PRIVATE U7_DEBUG_LOG)
    if(U7_JAG_FRAME_POINTERS)
        target_compile_definitions(u7 PRIVATE JAG_PROF_FRAMES)
    endif()
    if(U7_GAME STREQUAL "Serpent Isle")
        target_compile_definitions(u7 PRIVATE U7_SERPENT_ISLE)
    endif()
    target_include_directories(u7 PRIVATE platform/common platform/jaguar
        "${U7_UPSTREAM_DIR}/platform" "${U7_UPSTREAM_DIR}/platform/matoya")
    target_compile_options(u7 PRIVATE -Wall -Wextra)
    target_link_options(u7 PRIVATE -nostartfiles
        "-T${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/jaguar.ld"
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${U7_PRG_NAME}.map" -Wl,--gc-sections
        # big copies and fills on the blitter (platform/jaguar/blit.c)
        -Wl,--wrap=memcpy -Wl,--wrap=memmove -Wl,--wrap=memset)
    set_target_properties(u7 PROPERTIES LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/jaguar.ld")
    target_link_libraries(u7 PRIVATE u7_game)
    add_custom_command(TARGET u7 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env "OBJCOPY=${CMAKE_OBJCOPY}"
            python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/jag-rom.py" "$<TARGET_FILE:u7>"
            "${U7_JAG_HEADER}" "${CMAKE_CURRENT_BINARY_DIR}/${U7_PRG_NAME}.rom"
        VERBATIM)
    # tests: platform/jaguar/gdtest.c, the GameDrive's file calls on their own
    add_executable(jaguar_gdtest EXCLUDE_FROM_ALL platform/jaguar/startup.S
        platform/jaguar/gdtest.c "${CMAKE_CURRENT_BINARY_DIR}/gdbios.o")
    target_include_directories(jaguar_gdtest PRIVATE platform/jaguar)
    target_link_options(jaguar_gdtest PRIVATE -nostartfiles
        "-T${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/jaguar.ld")
    add_custom_command(TARGET jaguar_gdtest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env "OBJCOPY=${CMAKE_OBJCOPY}"
            python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/jag-rom.py" "$<TARGET_FILE:jaguar_gdtest>"
            "${U7_JAG_HEADER}" "${CMAKE_CURRENT_BINARY_DIR}/gdtest.rom"
        VERBATIM)
    # The engine test (engine/README.md): U7ENGINE.rom, the world view drawn Jaguar-first.
    add_custom_command(OUTPUT tiles_gpu.o
        COMMAND "${U7_RMAC}" -fe -o tiles_gpu.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/tiles_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/tiles_gpu.s" VERBATIM)
    add_custom_command(OUTPUT shapes_gpu.o
        COMMAND "${U7_RMAC}" -fe -o shapes_gpu.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/shapes_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/shapes_gpu.s" VERBATIM)
    add_custom_command(OUTPUT convert_gpu.o
        COMMAND "${U7_RMAC}" -fe -o convert_gpu.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/convert_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/convert_gpu.s" VERBATIM)
    add_custom_command(OUTPUT movers_gpu.o
        COMMAND "${U7_RMAC}" -fe -o movers_gpu.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/movers_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/movers_gpu.s" VERBATIM)
    add_custom_command(OUTPUT scale_gpu.o
        COMMAND "${U7_RMAC}" -fe -o scale_gpu.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/scale_gpu.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/scale_gpu.s" VERBATIM)
    add_custom_command(OUTPUT sound_dsp.o
        COMMAND "${U7_RMAC}" -fe -o sound_dsp.o "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/sound_dsp.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine/jaguar/sound_dsp.s" VERBATIM)
    add_executable(u7engine_jag EXCLUDE_FROM_ALL platform/jaguar/startup.S engine/jaguar/main.c
        "${CMAKE_CURRENT_BINARY_DIR}/tiles_gpu.o" "${CMAKE_CURRENT_BINARY_DIR}/shapes_gpu.o"
        "${CMAKE_CURRENT_BINARY_DIR}/convert_gpu.o" "${CMAKE_CURRENT_BINARY_DIR}/movers_gpu.o"
        "${CMAKE_CURRENT_BINARY_DIR}/scale_gpu.o"
        "${CMAKE_CURRENT_BINARY_DIR}/sound_dsp.o" engine/jaguar/stubs.c engine/core/engine.c engine/core/shapes.c engine/core/world.c engine/core/kinds.c engine/core/usecode.c engine/core/held.c engine/core/inv.c engine/core/save.c engine/core/opl.c engine/core/talk.c engine/core/route.c engine/core/front.c engine/core/intro.c engine/core/ending.c engine/core/credits.c
        "${CMAKE_CURRENT_BINARY_DIR}/gdbios.o")
    target_include_directories(u7engine_jag PRIVATE engine/core platform/jaguar)
    if(U7_JAG_FRAME_POINTERS)
        target_compile_definitions(u7engine_jag PRIVATE JAG_PROF_FRAMES)
    endif()
    target_compile_options(u7engine_jag PRIVATE $<$<COMPILE_LANGUAGE:C>:-O2 -g -Wall -Wextra>)
    # The engine's stack: 64 K (the game's 256 K is for its big locals).
    target_link_options(u7engine_jag PRIVATE -nostartfiles -Wl,--defsym=__stack_size=0x10000
        "-T${CMAKE_CURRENT_SOURCE_DIR}/platform/jaguar/jaguar.ld")
    add_custom_command(TARGET u7engine_jag POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env "NM=${CMAKE_NM}"
            python3 "${CMAKE_CURRENT_SOURCE_DIR}/engine/tools/jagcheck.py" "$<TARGET_FILE:u7engine_jag>"
        COMMAND ${CMAKE_COMMAND} -E env "OBJCOPY=${CMAKE_OBJCOPY}"
            python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/jag-rom.py" "$<TARGET_FILE:u7engine_jag>"
            "${U7_JAG_HEADER}" "${CMAKE_CURRENT_BINARY_DIR}/U7ENGINE.rom"
        VERBATIM)
    return()
endif()

# U7_68000=ON builds for a plain 68000 (with -m68000 in the C, C++, assembler and linker flags):
# no 68020 assembly, and GCC's strict alignment kept.
option(U7_68000 "Build for a plain 68000" OFF)
# The 030 reads and writes words and longs at any address, so let GCC do so: with its m68k
# default it copies and compares anything not known to be aligned a byte at a time. A 68000
# cannot: a word or long at an odd address is an address error, and the game's structures are
# packed, so their members can sit at odd addresses.
if(NOT U7_68000)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-mno-strict-align>)
endif()
# No FPU code, so a Falcon without a 68882 runs the game too: the game has no floating point,
# but GCC saves the FPU registers around setjmp. main.c replaces MiNTLib's FPU check.
add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-msoft-float>)
# C++ type_info at even addresses despite upstream's #pragma pack(1): see the header.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:--include=${CMAKE_CURRENT_SOURCE_DIR}/platform/atari/rtti_align.h>")
add_subdirectory("${U7_UPSTREAM_DIR}" game)
# Copy-mode shape spans are drawn by platform/atari/shapes.S, which needs a 68020; for a plain
# 68000 the game's C draws them.
file(GLOB U7_ATARI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/platform/common/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/platform/atari/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/platform/atari/*.S")
if(NOT U7_68000)
    target_compile_definitions(u7_game PRIVATE U7_SHAPE_SPANS_68K)
else()
    list(FILTER U7_ATARI_SOURCES EXCLUDE REGEX "/shapes\\.S$")
endif()
add_executable(u7 ${U7_ATARI_SOURCES})
if(U7_GAME STREQUAL "Serpent Isle")
    set(U7_PRG_NAME SERPENT)
    target_compile_definitions(u7 PRIVATE U7_SERPENT_ISLE)
else()
    set(U7_PRG_NAME ULTIMA7)
endif()
set_target_properties(u7 PROPERTIES OUTPUT_NAME ${U7_PRG_NAME})
# A link map, to turn addresses from Hatari's debugger into function names.
target_link_options(u7 PRIVATE "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${U7_PRG_NAME}.map")
target_include_directories(u7 PRIVATE
    platform/common
    platform/atari
    "${U7_UPSTREAM_DIR}/platform"
    "${U7_UPSTREAM_DIR}/platform/matoya")   # vgafont8.h
target_compile_options(u7 PRIVATE -Wall -Wextra)
option(U7_DEBUG_LOG "Log frame statistics and input to the console" OFF)
if(U7_DEBUG_LOG)
    target_compile_definitions(u7 PRIVATE U7_DEBUG_LOG)
    # --program savetest: the save files' byte order, against a GAMEDAT from the DOS game
    # and the script step "speech N" (tests/speech_hook.cpp)
    target_sources(u7 PRIVATE tests/save_test.cpp tests/speech_hook.cpp)
    set_source_files_properties(tests/save_test.cpp tests/speech_hook.cpp PROPERTIES
        INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:u7_game,INCLUDE_DIRECTORIES>"
        COMPILE_OPTIONS "$<TARGET_PROPERTY:u7_game,COMPILE_OPTIONS>;-w")
endif()
target_link_libraries(u7 PRIVATE u7_game)
set_target_properties(u7 PROPERTIES SUFFIX ".PRG")

# g++ always links -lm. The game uses no floating point, so when the toolchain has no libm
# (fdlibm is a separate MiNT package) an empty archive stands in for it.
execute_process(COMMAND ${CMAKE_C_COMPILER} -m68020-60 -print-file-name=libm.a
    OUTPUT_VARIABLE U7_LIBM OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT IS_ABSOLUTE "${U7_LIBM}")
    set(U7_STUB_LIBDIR "${CMAKE_CURRENT_BINARY_DIR}/stublib")
    file(MAKE_DIRECTORY "${U7_STUB_LIBDIR}")
    execute_process(COMMAND ${CMAKE_AR} rc "${U7_STUB_LIBDIR}/libm.a")
    target_link_directories(u7 PRIVATE "${U7_STUB_LIBDIR}")
    message(STATUS "No libm for the target; linking an empty stand-in")
endif()

# PRG header flags (offset 22): fastload, load into TT-RAM, Malloc from TT-RAM. The 32 MB game
# arena and the code then live in fast RAM; the backend takes screen and DMA sound buffers
# from ST RAM explicitly with Mxalloc.
add_custom_command(TARGET u7 POST_BUILD
    COMMAND sh -c "printf '\\000\\000\\000\\007' | dd of='$<TARGET_FILE:u7>' bs=1 seek=22 conv=notrunc status=none"
    # The TOS loader refuses a fixup at an odd address; Hatari's GEMDOS drive does not check.
    COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tools/prg-relocs.py" "$<TARGET_FILE:u7>"
    VERBATIM)

# Compile-time checks that structs read from the game's files keep the PC's layout here.
add_library(u7_layout_check OBJECT tests/layout_check.cpp)
target_link_libraries(u7_layout_check PRIVATE u7_game)
target_compile_options(u7_layout_check PRIVATE -fpermissive -w
    -include "${U7_UPSTREAM_DIR}/game/include/u7port.h")
add_dependencies(u7 u7_layout_check)

# tests/shapes_test.cpp: shapes.S against the game's C shape drawing, run on the Atari or under
# Hatari (cmake --build build --target shapes_test).
add_executable(shapes_test EXCLUDE_FROM_ALL tests/shapes_test.cpp
    "${U7_UPSTREAM_DIR}/game/main/xmm/shapedraw.cpp"
    platform/atari/shapes.S)
set_target_properties(shapes_test PROPERTIES SUFFIX ".PRG")
target_include_directories(shapes_test PRIVATE $<TARGET_PROPERTY:u7_game,INCLUDE_DIRECTORIES>)
target_compile_options(shapes_test PRIVATE $<TARGET_PROPERTY:u7_game,COMPILE_OPTIONS>)
target_link_directories(shapes_test PRIVATE $<TARGET_PROPERTY:u7,LINK_DIRECTORIES>)
add_custom_command(TARGET shapes_test POST_BUILD
    COMMAND sh -c "printf '\\000\\000\\000\\007' | dd of='$<TARGET_FILE:shapes_test>' bs=1 seek=22 conv=notrunc status=none"
    VERBATIM)

# tests/c2p_frame_test.c: c2p.S against c2p.h, on the Atari or under Hatari.
add_executable(c2p_frame_test EXCLUDE_FROM_ALL tests/c2p_frame_test.c platform/atari/c2p.S)
set_target_properties(c2p_frame_test PROPERTIES SUFFIX ".PRG")
target_include_directories(c2p_frame_test PRIVATE platform/atari)
target_compile_options(c2p_frame_test PRIVATE -Wall -Wextra)
target_link_directories(c2p_frame_test PRIVATE $<TARGET_PROPERTY:u7,LINK_DIRECTORIES>)
# In TT-RAM as the game is, with the planes in ST RAM (the test allocates them there).
add_custom_command(TARGET c2p_frame_test POST_BUILD
    COMMAND sh -c "printf '\\000\\000\\000\\007' | dd of='$<TARGET_FILE:c2p_frame_test>' bs=1 seek=22 conv=notrunc status=none"
    VERBATIM)
