# Armored Core 2: Another Age (Deimos), native. Build with engine/tools/port.py,
# which generates the dispatch table and drives this file.

cmake_minimum_required(VERSION 3.20)
project(ac2aa_port LANGUAGES CXX)
if(WIN32)
    enable_language(RC)                     # the icon and version (Windows' resources)
endif()

set(PS2_GENERATED_DIR "" CACHE PATH "dispatch.cpp, from engine/tools/port.py")
option(DEIMOS_ENABLE_AC2_HOOKS
    "Compile and register unported Armored Core 2 guest-address hooks (requires matching F_* symbols)"
    OFF)

# The C and C++ runtime linked in (/MT): the executable runs on a Windows
# without the Visual C++ redistributable - every library here built so too.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Source files' names (__FILE__) from the repository's root, not the folder it
# was built in: a release names no one's folders.
if(MSVC)
    get_filename_component(repo_root ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
    file(TO_NATIVE_PATH "${repo_root}/" repo_root_native)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        # clang-cl (engine/tools/port.py's default when LLVM is installed):
        # the same paths taken off - its own flag, both ways a path is written -
        # and no multiply-add fused into one rounding (MSVC fuses none): the
        # game's floats, and the software GS's, as MSVC's build has them.
        add_compile_options("/clang:-ffile-prefix-map=${repo_root}/=" "/clang:-ffile-prefix-map=${repo_root_native}="
                            "/clang:-ffp-contract=off")
    else()
        add_compile_options("/d1trimfile:${repo_root_native}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    # clang (Android's NDK, Linux: engine/tools/android.py, linux.py) or GCC:
    # the same paths taken off and no multiply-add fused.
    get_filename_component(repo_root ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
    add_compile_options("-ffile-prefix-map=${repo_root}/=" -ffp-contract=off)
endif()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../../engine/host ${CMAKE_BINARY_DIR}/ps2host)
include(${CMAKE_CURRENT_LIST_DIR}/../../../engine/cmake/steam_audio.cmake)

# Generate the in-game settings panel & native Affogato launcher assets
# (directly from launcher/settings.json, embedded OFL fonts, and brand art).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(AC2AA_SETTINGS_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(AC2AA_SETTINGS_CATALOG_INC ${AC2AA_SETTINGS_GEN_DIR}/settings_catalog.inc)
set(AC2AA_SETTINGS_FONTS_INC ${AC2AA_SETTINGS_GEN_DIR}/settings_fonts.inc)
set(AC2AA_PHOBOS_FONTS_INC ${AC2AA_SETTINGS_GEN_DIR}/phobos_fonts.inc)
set(AC2AA_LAUNCHER_ART_INC ${AC2AA_SETTINGS_GEN_DIR}/launcher_art.inc)
set(AC2AA_SETTINGS_JSON ${CMAKE_CURRENT_LIST_DIR}/../../../launcher/settings.json)
set(AC2AA_SETTINGS_FONTS_DIR ${CMAKE_CURRENT_LIST_DIR}/fonts)
set(AC2AA_PHOBOS_FONTS_DIR ${CMAKE_CURRENT_LIST_DIR}/fonts/phobos)
set(AC2AA_ART_ICON ${CMAKE_CURRENT_LIST_DIR}/../../../assets/icon.png)
set(AC2AA_ART_PATCH ${CMAKE_CURRENT_LIST_DIR}/../../../docs/brand/patch/nest-program-deimos-patch-1024.png)
add_custom_command(
    OUTPUT ${AC2AA_SETTINGS_CATALOG_INC} ${AC2AA_SETTINGS_FONTS_INC} ${AC2AA_PHOBOS_FONTS_INC} ${AC2AA_LAUNCHER_ART_INC}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/gen_settings_assets.py
            --catalog ${AC2AA_SETTINGS_JSON}
            --fonts ${AC2AA_SETTINGS_FONTS_DIR}
            --out-catalog ${AC2AA_SETTINGS_CATALOG_INC}
            --out-fonts ${AC2AA_SETTINGS_FONTS_INC}
            --phobos-fonts ${AC2AA_PHOBOS_FONTS_DIR}
            --out-phobos-fonts ${AC2AA_PHOBOS_FONTS_INC}
            --art-icon ${AC2AA_ART_ICON}
            --art-patch ${AC2AA_ART_PATCH}
            --out-art ${AC2AA_LAUNCHER_ART_INC}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/gen_settings_assets.py
            ${AC2AA_SETTINGS_JSON}
            ${AC2AA_SETTINGS_FONTS_DIR}/orbitron-700.ttf
            ${AC2AA_SETTINGS_FONTS_DIR}/orbitron-900.ttf
            ${AC2AA_SETTINGS_FONTS_DIR}/rajdhani-600.ttf
            ${AC2AA_SETTINGS_FONTS_DIR}/rajdhani-700.ttf
            ${AC2AA_PHOBOS_FONTS_DIR}/phobos-ui.ttf
            ${AC2AA_PHOBOS_FONTS_DIR}/phobos-display.ttf
            ${AC2AA_PHOBOS_FONTS_DIR}/phobos-hud.ttf
            ${AC2AA_PHOBOS_FONTS_DIR}/phobos-wide.ttf
            ${AC2AA_ART_ICON}
            ${AC2AA_ART_PATCH}
    COMMENT "Generating Deimos Affogato launcher, settings panel, and font assets")

set(DEIMOS_PORT_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/overrides.cpp
    ${CMAKE_CURRENT_LIST_DIR}/ac2_save_import.cpp
    ${CMAKE_CURRENT_LIST_DIR}/controls.cpp
    ${CMAKE_CURRENT_LIST_DIR}/cutscene_skip.cpp
    ${CMAKE_CURRENT_LIST_DIR}/github_updater.cpp
    ${CMAKE_CURRENT_LIST_DIR}/high_fps.cpp
    ${CMAKE_CURRENT_LIST_DIR}/launcher.cpp
    ${CMAKE_CURRENT_LIST_DIR}/launcher_sfx.cpp
    ${CMAKE_CURRENT_LIST_DIR}/prompts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/settings_panel.cpp
    ${CMAKE_CURRENT_LIST_DIR}/widescreen.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/fs.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/ads.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/apm.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/sdr.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/syn.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/seq.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/mixer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sound/spatial.cpp
    ${AC2AA_SETTINGS_CATALOG_INC}
    ${AC2AA_SETTINGS_FONTS_INC}
    ${AC2AA_PHOBOS_FONTS_INC}
    ${AC2AA_LAUNCHER_ART_INC})

# Reference AC2 guest-address hook modules: add each module back to DEIMOS_PORT_SOURCES
# once its SLUS_202.49 addresses and memory layouts are mapped and verified.
if(DEIMOS_ENABLE_AC2_HOOKS)
    list(APPEND DEIMOS_PORT_SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/fast_save.cpp
        ${CMAKE_CURRENT_LIST_DIR}/hd_fonts.cpp
        ${CMAKE_CURRENT_LIST_DIR}/spatial_audio.cpp)
endif()

ps2_add_port(ac2aa
    GAME ${CMAKE_CURRENT_LIST_DIR}/..
    GENERATED ${PS2_GENERATED_DIR}
    TRANSLATED ${CMAKE_CURRENT_LIST_DIR}/../src/lifted
    SOURCES ${DEIMOS_PORT_SOURCES})
if(DEIMOS_ENABLE_AC2_HOOKS)
    target_compile_definitions(ac2aa PRIVATE DEIMOS_ENABLE_AC2_HOOKS=1)
endif()
target_include_directories(ac2aa PRIVATE ${AC2AA_SETTINGS_GEN_DIR})
target_link_libraries(ac2aa PRIVATE steamaudio_headers)
if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(ac2aa PRIVATE dl)
endif()
ps2_copy_steam_audio_runtime(ac2aa)
if(WIN32)
    target_link_libraries(ac2aa PRIVATE winhttp shell32 ole32)
endif()
