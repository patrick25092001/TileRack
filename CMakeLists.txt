# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors

cmake_minimum_required(VERSION 3.22)

# The single source of the version number: the plugins, the Standalone, the scanner's version resource, the About
# text (generated BuildInfo.h) and tools/release.ps1 all read it from here.
project(TileRack VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static MSVC runtime: the plugin loads in any DAW without needing the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

#==============================================================================
# Options
#   TILERACK_DEV_TOOLS   ON (default): the demo-script harness (TILERACK_DEMO), fit traces and the other test /
#                        automation hooks are compiled into the plugins. OFF: they don't exist in the binaries (release).
#   TILERACK_BUILD_TESTS ON (default): the test runners (TileRackTests, TRTest_<area>). The test runners always
#                        compile the dev tools in, whatever TILERACK_DEV_TOOLS says.
#   TILERACK_JUCE_DIR    the JUCE source tree (default external/JUCE). When it has no CMakeLists.txt, JUCE 8.0.15 is
#                        fetched from GitHub with FetchContent.
#   TILERACK_SOURCE_URL  optional: where the source code is published. Shown in the About text when set.
option(TILERACK_DEV_TOOLS "Compile the demo harness, traces and test hooks into the plugins" ON)
option(TILERACK_BUILD_TESTS "Build the TileRack test runners" ON)
set(TILERACK_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE" CACHE PATH "JUCE source tree (fetched when empty)")
set(TILERACK_SOURCE_URL "" CACHE STRING "Public source code URL shown in the About text (optional)")

set(TILERACK_JUCE_VERSION 8.0.15)

#==============================================================================
# JUCE
if(EXISTS "${TILERACK_JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${TILERACK_JUCE_DIR}" "${CMAKE_BINARY_DIR}/external/JUCE")
else()
    message(STATUS "TileRack: no JUCE in '${TILERACK_JUCE_DIR}' - fetching JUCE ${TILERACK_JUCE_VERSION}")
    # FetchContent's own error without git ("could not find git for clone of juce-populate") says little.
    find_package(Git QUIET)
    if(NOT GIT_FOUND AND NOT FETCHCONTENT_SOURCE_DIR_JUCE)
        message(FATAL_ERROR
            "TileRack needs JUCE ${TILERACK_JUCE_VERSION}, and '${TILERACK_JUCE_DIR}' has none. Either install Git "
            "(git --version must work in this shell) so it can be downloaded automatically, or put JUCE "
            "${TILERACK_JUCE_VERSION} there yourself (git clone --depth 1 --branch ${TILERACK_JUCE_VERSION} "
            "https://github.com/juce-framework/JUCE external/JUCE), or pass -DTILERACK_JUCE_DIR=<path to JUCE>.")
    endif()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        ${TILERACK_JUCE_VERSION}
        GIT_SHALLOW    TRUE
        GIT_PROGRESS   TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

#==============================================================================
# Generated header with the version and the optional source URL (C++ string literals, escaped here).
string(REPLACE "\\" "\\\\" TR_SOURCE_URL_ESCAPED "${TILERACK_SOURCE_URL}")
string(REPLACE "\"" "\\\"" TR_SOURCE_URL_ESCAPED "${TR_SOURCE_URL_ESCAPED}")
set(TR_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildInfo.h.in" "${TR_GENERATED_DIR}/BuildInfo.h" @ONLY)

set(TR_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source")
set(TR_TESTS_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/Tests")
set(TR_ICON_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons")
set(TR_COPYRIGHT  "Copyright (C) 2026 The TileRack authors")

# Every .cpp/.h under Source/ is part of the plugin (globbed so areas can add files freely).
file(GLOB_RECURSE TILERACK_SOURCES CONFIGURE_DEPENDS
    "${TR_SOURCE_DIR}/*.cpp"
    "${TR_SOURCE_DIR}/*.h")

# Dev-tools-only files: not even compiled into a release build.
if(NOT TILERACK_DEV_TOOLS)
    list(FILTER TILERACK_SOURCES EXCLUDE REGEX "/ui/DemoScript\\.(cpp|h)$")
endif()

set(TILERACK_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_PLUGINHOST_ARA=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1)

if(TILERACK_DEV_TOOLS)
    set(TR_DEV_TOOLS_VALUE 1)
else()
    set(TR_DEV_TOOLS_VALUE 0)
endif()

set(TILERACK_LIBS
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_gui_extra
    juce::juce_dsp)

# Optional metadata: only when a public URL was given (no URLs in the product otherwise).
set(TR_WEBSITE_ARGS "")
if(TILERACK_SOURCE_URL)
    set(TR_WEBSITE_ARGS COMPANY_WEBSITE "${TILERACK_SOURCE_URL}")
endif()

#==============================================================================
# Two plugin variants share every source file:
#   TileRack            - audio effect (stereo in/out + optional sidechain, MIDI in) as VST3 and Standalone
#   TileRackInstrument  - instrument (stereo out, MIDI in) as VST3, so DAWs route MIDI tracks into hosted synths
# The manufacturer code, plugin codes and bundle ids must never change: hosts identify saved plugins by them.
function(tr_add_plugin_variant target)
    cmake_parse_arguments(ARG "" "PRODUCT;CODE;BUNDLE;SYNTH;DESCRIPTION" "FORMATS;CATEGORIES;DEFS" ${ARGN})

    juce_add_plugin(${target}
        COMPANY_NAME "TileRack"
        COMPANY_COPYRIGHT "${TR_COPYRIGHT}"
        ${TR_WEBSITE_ARGS}
        PRODUCT_NAME "${ARG_PRODUCT}"
        DESCRIPTION "${ARG_DESCRIPTION}"
        VERSION ${PROJECT_VERSION}
        ICON_BIG "${TR_ICON_DIR}/TileRack-1024.png"
        ICON_SMALL "${TR_ICON_DIR}/TileRack-64.png"
        IS_SYNTH ${ARG_SYNTH}
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        PLUGIN_MANUFACTURER_CODE Tlrk
        PLUGIN_CODE ${ARG_CODE}
        FORMATS ${ARG_FORMATS}
        VST3_CATEGORIES ${ARG_CATEGORIES}
        BUNDLE_ID ${ARG_BUNDLE})

    target_sources(${target} PRIVATE ${TILERACK_SOURCES})
    target_include_directories(${target} PRIVATE "${TR_SOURCE_DIR}" "${TR_GENERATED_DIR}")
    target_compile_definitions(${target} PUBLIC ${TILERACK_DEFINITIONS} ${ARG_DEFS}
                                                TILERACK_DEV_TOOLS=${TR_DEV_TOOLS_VALUE})

    target_link_libraries(${target}
        PRIVATE
            ${TILERACK_LIBS}
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)
endfunction()

tr_add_plugin_variant(TileRack
    PRODUCT "TileRack" CODE Tlrf BUNDLE com.tilerack.fx SYNTH FALSE
    DESCRIPTION "Tiling plugin host (effect)"
    FORMATS VST3 Standalone
    CATEGORIES Fx Tools
    DEFS TILERACK_INSTRUMENT=0)

tr_add_plugin_variant(TileRackInstrument
    PRODUCT "TileRack Instrument" CODE Tlri BUNDLE com.tilerack.instrument SYNTH TRUE
    DESCRIPTION "Tiling plugin host (instrument)"
    FORMATS VST3
    CATEGORIES Instrument
    DEFS TILERACK_INSTRUMENT=1)

#==============================================================================
# Out-of-process plugin scanner. The plugins launch it once per VST3 file so a crashing plugin can't take the DAW
# down during a scan. It is copied next to the plugin binary inside each .vst3 bundle (and next to the Standalone).
juce_add_console_app(TileRackScanner
    PRODUCT_NAME "TileRackScanner"
    COMPANY_NAME "TileRack"
    COMPANY_COPYRIGHT "${TR_COPYRIGHT}"
    ${TR_WEBSITE_ARGS}
    VERSION ${PROJECT_VERSION})
target_sources(TileRackScanner PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Scanner/ScannerMain.cpp"
    "${TR_SOURCE_DIR}/catalog/ScanProtocol.cpp"
    "${TR_SOURCE_DIR}/catalog/ScanProtocol.h")
target_include_directories(TileRackScanner PRIVATE "${TR_SOURCE_DIR}")
target_compile_definitions(TileRackScanner PRIVATE ${TILERACK_DEFINITIONS} TILERACK_SCANNER=1)
target_link_libraries(TileRackScanner
    PRIVATE
        ${TILERACK_LIBS}
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

if(NOT TILERACK_DEV_TOOLS)
    target_link_libraries(TileRackScanner PUBLIC juce::juce_recommended_lto_flags)
endif()

foreach(variant TileRack TileRackInstrument)
    foreach(format VST3 Standalone)
        if(TARGET ${variant}_${format})
            add_dependencies(${variant}_${format} TileRackScanner)
            add_custom_command(TARGET ${variant}_${format} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:TileRackScanner>" "$<TARGET_FILE_DIR:${variant}_${format}>"
                VERBATIM)
        endif()
    endforeach()
endforeach()

#==============================================================================
# Test runners (console apps). TileRackTests compiles the whole plugin plus every test. The TRTest_<area> targets
# compile only one area's sources and tests, so agents working on different areas in parallel can link and run their
# own tests while other areas are still unfinished (see docs/SPEC.md "Tests").
function(tr_add_test_app target)
    cmake_parse_arguments(ARG "" "" "GLOBS" ${ARGN})
    set(files "")
    foreach(pattern IN LISTS ARG_GLOBS)
        file(GLOB_RECURSE matched CONFIGURE_DEPENDS "${pattern}")
        list(APPEND files ${matched})
    endforeach()
    file(GLOB_RECURSE framework CONFIGURE_DEPENDS "${TR_TESTS_DIR}/framework/*.cpp" "${TR_TESTS_DIR}/framework/*.h")
    list(APPEND files ${framework})
    list(REMOVE_DUPLICATES files)

    juce_add_console_app(${target} PRODUCT_NAME "${target}" VERSION ${PROJECT_VERSION})
    target_sources(${target} PRIVATE ${files})
    target_include_directories(${target} PRIVATE "${TR_SOURCE_DIR}" "${TR_TESTS_DIR}" "${TR_GENERATED_DIR}")
    target_compile_definitions(${target} PRIVATE
        ${TILERACK_DEFINITIONS}
        TILERACK_INSTRUMENT=0
        TILERACK_DEV_TOOLS=1
        JUCE_MODAL_LOOPS_PERMITTED=1
        TILERACK_TESTS=1)
    target_link_libraries(${target}
        PRIVATE
            ${TILERACK_LIBS}
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_dependencies(${target} TileRackScanner)
endfunction()

if(TILERACK_BUILD_TESTS)
    set(SRC "${TR_SOURCE_DIR}")
    set(UT  "${TR_TESTS_DIR}/unit")

    # A plugin for the integration tests to host, which makes every kind of signal visible at its output. Not shipped.
    juce_add_plugin(TileRackTestProbe
        COMPANY_NAME "TileRack"
        PRODUCT_NAME "TileRack Test Probe"
        VERSION ${PROJECT_VERSION}
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        PLUGIN_MANUFACTURER_CODE Tlrk
        PLUGIN_CODE Tlrp
        FORMATS VST3
        BUNDLE_ID com.tilerack.testprobe)
    target_sources(TileRackTestProbe PRIVATE "${TR_TESTS_DIR}/vst3/TestProbe.cpp")
    target_compile_definitions(TileRackTestProbe PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(TileRackTestProbe
        PRIVATE
            juce::juce_audio_processors
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Everything.
    tr_add_test_app(TileRackTests GLOBS "${SRC}/*.cpp" "${SRC}/*.h" "${UT}/*.cpp" "${UT}/*.h")
    add_dependencies(TileRackTests TileRackTestProbe_VST3)

    # One area each (plus the header-only/shared bits it needs).
    tr_add_test_app(TRTest_wm      GLOBS "${SRC}/wm/*.cpp" "${UT}/wm/*.cpp")
    tr_add_test_app(TRTest_cfg     GLOBS "${SRC}/cfg/*.cpp" "${SRC}/util/*.cpp" "${UT}/cfg/*.cpp" "${UT}/util/*.cpp")
    tr_add_test_app(TRTest_engine  GLOBS "${SRC}/engine/*.cpp" "${UT}/engine/*.cpp")
    tr_add_test_app(TRTest_catalog GLOBS "${SRC}/catalog/*.cpp" "${SRC}/util/*.cpp" "${SRC}/cfg/Paths.cpp" "${UT}/catalog/*.cpp")
    tr_add_test_app(TRTest_link    GLOBS "${SRC}/link/*.cpp" "${UT}/link/*.cpp")
    tr_add_test_app(TRTest_session GLOBS
        "${SRC}/session/*.cpp" "${SRC}/wm/*.cpp" "${SRC}/cfg/*.cpp" "${SRC}/engine/*.cpp" "${SRC}/catalog/*.cpp"
        "${SRC}/util/*.cpp" "${SRC}/link/*.cpp" "${UT}/session/*.cpp")
endif()
