# =============================================================================
#  Q Stem — stem separation + BPM/key analysis
#  Builds a VST3 plugin and a standalone app from one codebase (JUCE).
#
#  Local build (Windows, from a "Developer PowerShell for VS"):
#      cmake -B build -A x64
#      cmake --build build --config Release
#
#  Most people never need to build locally: every push to GitHub builds a
#  Windows installer automatically (see .github/workflows/build.yml).
# =============================================================================
cmake_minimum_required(VERSION 3.22)

# Single source of truth for the version number. The installer and the
# plugin's About text both read it from here.
project(QStem VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build both Debug and Release with the static MSVC runtime so the installer
# doesn't depend on a separate Visual C++ redistributable being installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# -----------------------------------------------------------------------------
#  JUCE
#  Pinned to an exact release so every build is reproducible. To build against
#  a local checkout instead, pass -DQSTEM_JUCE_DIR=/path/to/JUCE.
# -----------------------------------------------------------------------------
set(QSTEM_JUCE_VERSION "9.0.7")
set(QSTEM_JUCE_DIR "" CACHE PATH "Optional local JUCE checkout (skips download)")

if(QSTEM_JUCE_DIR)
    add_subdirectory("${QSTEM_JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        ${QSTEM_JUCE_VERSION}
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# Optional build identifier (CI passes the git commit) shown in the UI so a
# bug report always says exactly which build it came from.
set(QSTEM_BUILD_ID "local" CACHE STRING "Build identifier shown in the UI")

# -----------------------------------------------------------------------------
#  The plugin
# -----------------------------------------------------------------------------
juce_add_plugin(QStem
    PRODUCT_NAME                "Q Stem"
    COMPANY_NAME                "Waukfam"
    BUNDLE_ID                   "com.waukfam.qstem"
    PLUGIN_MANUFACTURER_CODE    Wauk      # 4 chars, at least one upper-case
    PLUGIN_CODE                 Qstm      # 4 chars, exactly one upper-case
    FORMATS                     VST3 Standalone
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES             Fx Analyzer
    COPY_PLUGIN_AFTER_BUILD     FALSE
    NEEDS_WEB_BROWSER           FALSE
    NEEDS_CURL                  FALSE)

target_sources(QStem
    PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginEditor.cpp
        Source/UI/LevelMeter.cpp)

target_include_directories(QStem PRIVATE Source)

target_compile_definitions(QStem
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        QSTEM_BUILD_ID="${QSTEM_BUILD_ID}")

target_link_libraries(QStem
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
