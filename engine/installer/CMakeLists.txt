# The card's installer, u7jaginstall (engine/tools/install.cpp): the three data tools linked in
# as they are (their mains renamed, and the two drivers' hooks that would clash) and
# adlconvert's library for the rendering.
#
# Part of the PC build (cmake --build build-host --target u7jaginstall), and a project of its
# own for a release, which needs nothing else of the game configured:
#   cmake -S engine/installer -B build-inst -DCMAKE_BUILD_TYPE=Release && cmake --build build-inst
# Needs the upstream submodule and adlconvert's source (https://github.com/slaapliedje/adlconvert)
# beside this checkout, or at -DU7_ADLCONVERT_DIR=. GCC or Clang (MinGW on Windows).
cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(u7jaginstall LANGUAGES C CXX)
    set(U7_INST_ALONE ON)
endif()
get_filename_component(U7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if(NOT U7_UPSTREAM_DIR)
    set(U7_UPSTREAM_DIR "${U7_ROOT}/upstream/ultima7-portable/Black Gate")
endif()
set(U7_ADLCONVERT_DIR "${U7_ROOT}/../adlconvert" CACHE PATH "adlconvert's source")
if(NOT EXISTS "${U7_ADLCONVERT_DIR}/src/render.c" OR NOT EXISTS "${U7_UPSTREAM_DIR}/game/sound/drv/adlib.cpp")
    if(U7_INST_ALONE)
        message(FATAL_ERROR "u7jaginstall needs the upstream submodule (git submodule update --init) "
            "and adlconvert's source at ${U7_ADLCONVERT_DIR} (-DU7_ADLCONVERT_DIR=)")
    endif()
    return()
endif()
set(E "${U7_ROOT}/engine")
set(D "${U7_UPSTREAM_DIR}/game")

add_library(u7inst_adl OBJECT "${U7_ADLCONVERT_DIR}/src/stream.c" "${U7_ADLCONVERT_DIR}/src/import.c"
    "${U7_ADLCONVERT_DIR}/src/render.c" "${U7_ADLCONVERT_DIR}/src/gtl.c" "${U7_ADLCONVERT_DIR}/src/ailopl.c"
    "${U7_ADLCONVERT_DIR}/src/xmidi.c" "${U7_ADLCONVERT_DIR}/third_party/nuked-opl3/opl3.c")
target_include_directories(u7inst_adl PUBLIC "${U7_ADLCONVERT_DIR}/src"
    "${U7_ADLCONVERT_DIR}/third_party/nuked-opl3")

add_library(u7inst_data OBJECT ${E}/tools/jagdata.c ${E}/core/engine.c ${E}/core/shapes.c
    ${E}/core/world.c ${E}/core/kinds.c ${E}/core/usecode.c ${E}/core/held.c ${E}/core/inv.c
    ${E}/core/save.c ${E}/core/opl.c ${E}/core/talk.c ${E}/core/route.c ${E}/tools/musicpcm.c)
target_include_directories(u7inst_data PRIVATE ${E}/core)
set_source_files_properties(${E}/tools/jagdata.c PROPERTIES COMPILE_DEFINITIONS "main=jagdata_main")

add_library(u7inst_sfx OBJECT ${E}/tools/sfxdro.cpp "${D}/sound/drv/adlib.cpp")
target_include_directories(u7inst_sfx PRIVATE "${D}/sound/drv" "${D}/include"
    "${U7_UPSTREAM_DIR}/platform" "${U7_ROOT}/platform/common")
# (and each tool's struct Write a name of its own: one program, one definition)
target_compile_definitions(u7inst_sfx PRIVATE main=sfxdro_main Write=SfxWrite plat_opl_write=sfx_plat_opl_write
    plat_sound_lock=sfx_plat_sound_lock plat_sound_unlock=sfx_plat_sound_unlock
    DriverClaimChannelEntry=sfx_DriverClaimChannelEntry DriverReleaseChannelEntry=sfx_DriverReleaseChannelEntry)

add_library(u7inst_mus OBJECT ${E}/tools/musdro.cpp "${D}/sound/drv/midiplay.cpp" "${D}/sound/drv/adlibdrv.cpp"
    "${D}/sound/drv/mt32drv.cpp")
target_include_directories(u7inst_mus PRIVATE "${D}/sound/drv" "${D}/sound" "${D}/include"
    "${U7_UPSTREAM_DIR}/platform" "${D}/common" "${D}/zevent" "${D}/main/mem" "${D}/main"
    "${U7_ROOT}/platform/common")
target_compile_definitions(u7inst_mus PRIVATE main=musdro_main Write=MusWrite)

add_executable(u7jaginstall ${E}/tools/install.cpp ${E}/tools/hqspeech.cpp $<TARGET_OBJECTS:u7inst_adl>
    $<TARGET_OBJECTS:u7inst_data> $<TARGET_OBJECTS:u7inst_sfx> $<TARGET_OBJECTS:u7inst_mus>)
target_include_directories(u7jaginstall PRIVATE "${U7_ADLCONVERT_DIR}/src")
target_compile_features(u7jaginstall PRIVATE cxx_std_17)
target_compile_options(u7jaginstall PRIVATE -Wall -Wextra)
# The same bytes from every compiler and processor: no fused multiply-adds in the rendering.
foreach(t u7inst_adl u7inst_data u7inst_sfx u7inst_mus u7jaginstall)
    target_compile_options(${t} PRIVATE -O2 -ffp-contract=off)
    if(NOT U7_INST_ALONE)
        set_target_properties(${t} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()
target_compile_options(u7inst_sfx PRIVATE -w)
target_compile_options(u7inst_mus PRIVATE -w)
if(WIN32)
    target_link_options(u7jaginstall PRIVATE -static -s)   # no MinGW DLLs to ship beside it
else()
    target_link_libraries(u7jaginstall PRIVATE m)
    if(APPLE)
        # the core's optional backend hook, left out here: Apple's linker wants it named
        target_link_options(u7jaginstall PRIVATE -Wl,-U,_plat_file_direct)
    endif()
endif()
