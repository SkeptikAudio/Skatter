# Skatter - phase disperser by Skeptik Audio
# Copyright (C) 2026 Skeptik Audio
# SPDX-License-Identifier: AGPL-3.0-only

cmake_minimum_required(VERSION 3.22)
# Oldest macOS the Mac build runs on (Big Sur, the first with Apple Silicon).
# Must be set before project(); without it the build only loads on the macOS
# version of the machine that compiled it. Ignored on Windows.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

project(Skatter VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Link the Visual C++ runtime STATICALLY (/MT). Otherwise the plugin needs VCRUNTIME140/MSVCP140
# (the "Visual C++ Redistributable") installed on the customer PC, and on a fresh machine the
# plugin silently fails to load. Must be set before any target (incl. JUCE) is created.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# A JUCE checkout next to this repo (../JUCE) only exists on a dev machine —
# anywhere else (CI, a fresh clone) needs JUCE fetched fresh. Reuses the
# local checkout when present (fast, no network) and falls back to cloning
# the exact same tagged version otherwise, so CI and local builds compile
# against identical JUCE code.
include(FetchContent)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../JUCE/CMakeLists.txt")
    FetchContent_Declare(JUCE SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../JUCE")
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.14
        GIT_SHALLOW TRUE
    )
endif()
FetchContent_MakeAvailable(JUCE)

# Dev-time UI file for hot reload (see PluginEditor.cpp): derived from wherever
# this checkout lives, so the repo works from any folder or drive.
add_compile_definitions("SKEPTIK_UI_DEV_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/Source/ui/public/index.html\"")

juce_add_plugin(Skatter
    COMPANY_NAME "SkeptikAudio"
    PLUGIN_MANUFACTURER_CODE Skat
    PLUGIN_CODE Sktr
    FORMATS VST3 AU
    PRODUCT_NAME "Skatter"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    JUCE_GENERATE_JUCE_HEADER ON
    VST3_CATEGORIES "Fx" "Filter"
    NEEDS_WEBVIEW2 TRUE
)

target_sources(Skatter PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

# Ships the actual UI inside the plugin binary instead of loading it from a
# hardcoded dev-machine path — that path only ever exists on the dev
# machine, so any other machine (tester, Mac build) needs this fallback.
# The dev-time file:// hot-reload path (see PluginEditor.cpp) still works
# unchanged when that path happens to exist. Skatter's logo is inline SVG
# inside index.html, so there's no separate logo asset to list here.
juce_add_binary_data(SkatterData SOURCES
    Source/ui/public/index.html
)
target_link_libraries(Skatter PRIVATE SkatterData)

target_compile_definitions(Skatter PUBLIC
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_WEB_BROWSER=1
    JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)

target_link_libraries(Skatter PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_audio_processors
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# Regression suite for the pure all-pass cascade in Source/dsp/DisperserCore.h
# (flat magnitude, group delay vs. the exact formula, fractional-Amount
# continuity). Standalone executable, no plugin/DAW needed.
enable_testing()
add_executable(SkatterTests Tests/DisperserCoreTests.cpp)
target_compile_definitions(SkatterTests PRIVATE JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(SkatterTests PRIVATE juce::juce_core)
add_test(NAME DisperserCoreTests COMMAND SkatterTests)

# Stage layout maths (Tilt spread/warp, Stretch chain) in Source/dsp/StageLayout.h.
add_executable(SkatterLayoutTests Tests/StageLayoutTests.cpp)
target_compile_definitions(SkatterLayoutTests PRIVATE JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(SkatterLayoutTests PRIVATE juce::juce_core)
add_test(NAME StageLayoutTests COMMAND SkatterLayoutTests)

# Display input analysis (hit detection, spectrum bars, audio->UI tap) in Source/dsp/InputAnalysis.h.
add_executable(SkatterAnalysisTests Tests/InputAnalysisTests.cpp)
target_compile_definitions(SkatterAnalysisTests PRIVATE JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(SkatterAnalysisTests PRIVATE juce::juce_core)
add_test(NAME InputAnalysisTests COMMAND SkatterAnalysisTests)

# The page draws its curve from its own JS copy of the stage layout; this proves
# it matches the C++ exactly (see Tests/stage_layout_parity.js). Needs Node.
find_program(SKATTER_LAYOUT_NODE node)
if(SKATTER_LAYOUT_NODE)
    add_test(NAME StageLayoutParity COMMAND ${SKATTER_LAYOUT_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/stage_layout_parity.js $<TARGET_FILE:SkatterLayoutTests>)
    # Dispersion glow maths on the page (see Tests/glow_math_check.js).
    add_test(NAME GlowMathCheck COMMAND ${SKATTER_LAYOUT_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/glow_math_check.js)
    # Knob mouse behaviour: double-click types a value, right-click resets,
    # no browser context menu (see Tests/knob_mouse_check.js). Needs Edge.
    add_test(NAME KnobMouseCheck COMMAND ${SKATTER_LAYOUT_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/knob_mouse_check.js)
    # Spectrum bars only while sound plays: none before audio, none left in silence
    # (see Tests/spectrum_silence_check.js). Needs Edge.
    add_test(NAME SpectrumSilenceCheck COMMAND ${SKATTER_LAYOUT_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/spectrum_silence_check.js)
endif()

# Headless sample-rate / buffer-size sweep, driving the real SkatterProcessor
# (not a reimplementation) directly through processBlock — no DAW, no
# editor window, but compiles PluginEditor.cpp too (createEditor() ties
# them together at link time) so this mirrors production code exactly.
add_executable(SkatterAudioTests
    Tests/AudioProcessingTests.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)
target_link_libraries(SkatterAudioTests PRIVATE SkatterData)
target_compile_definitions(SkatterAudioTests PRIVATE
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=1
    JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)
target_link_libraries(SkatterAudioTests PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_audio_processors
)
if(WIN32)
    # juce_add_plugin(... NEEDS_WEBVIEW2 TRUE) wires this into the main
    # target automatically; a plain add_executable needs both done by hand
    # since PluginEditor.cpp (WebBrowserComponent) is compiled into this too.
    list(APPEND CMAKE_MODULE_PATH "${juce_SOURCE_DIR}/extras/Build/CMake")
    find_package(WebView2 MODULE)
    if(TARGET juce::juce_webview2)
        target_link_libraries(SkatterAudioTests PRIVATE juce::juce_webview2)
    endif()
endif()
add_test(NAME AudioProcessingTests COMMAND SkatterAudioTests)

# GUI fit regression check: loads the real index.html in headless Edge at
# several window sizes and asserts the plugin is never cut off / never shows
# a scrollbar (see the header of Tests/gui_fit_check.js for the FL Studio bug
# it guards against). Skips itself (exit 0) where Edge isn't installed, and is
# only registered when Node is available.
find_program(SKATTER_NODE node)
if(SKATTER_NODE)
    add_test(NAME GuiFitCheck COMMAND ${SKATTER_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/gui_fit_check.js)
    # No text selection anywhere in the GUI (double-click, drag, Ctrl+A); only
    # type-in boxes stay selectable (see Tests/text_select_check.js). Needs Edge.
    add_test(NAME TextSelectCheck COMMAND ${SKATTER_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/Tests/text_select_check.js)
endif()

# End-to-end smoke test of the real editor + real WebView2 + the GUI embedded in
# the binary (see the header of Tests/EditorSmokeTest.cpp). Windows only (WebView2);
# exits 77 = skipped where the WebView2 runtime is missing.
if(WIN32)
    add_executable(SkatterEditorSmokeTest
        Tests/EditorSmokeTest.cpp
        Source/PluginProcessor.cpp
        Source/PluginEditor.cpp
    )
    target_link_libraries(SkatterEditorSmokeTest PRIVATE SkatterData)
    target_compile_definitions(SkatterEditorSmokeTest PRIVATE
        JUCE_STANDALONE_APPLICATION=1
        JUCE_WEB_BROWSER=1
        JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
        JUCE_USE_CURL=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JucePlugin_VersionString="${PROJECT_VERSION}"
        JUCE_MODAL_LOOPS_PERMITTED=1   # the test pumps the message loop with runDispatchLoopUntil
    )
    target_link_libraries(SkatterEditorSmokeTest PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_audio_processors
    )
    if(TARGET juce::juce_webview2)
        target_link_libraries(SkatterEditorSmokeTest PRIVATE juce::juce_webview2)
    endif()
    add_test(NAME EditorSmokeTest COMMAND SkatterEditorSmokeTest)
    # SKATTER_TEXT_PROBE: also capture the real window and check that the display's
    # text gets ClearType (sharp) like the rest of the GUI (see the test's header).
    set_tests_properties(EditorSmokeTest PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90
        ENVIRONMENT "SKATTER_TEXT_PROBE=${CMAKE_CURRENT_BINARY_DIR}/text_probe.png")
endif()
