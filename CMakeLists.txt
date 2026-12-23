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
project(QStem VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build both Debug and Release with the static MSVC runtime so the installer
# doesn't depend on a separate Visual C++ redistributable being installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Static libraries (TagLib) get linked into the plugin, which is a shared
# library, so they must be position-independent (matters on Linux/macOS).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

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

# -----------------------------------------------------------------------------
#  ARA SDK (Celemony, Apache 2.0): makes the VST3 an ARA2 plugin, so in Studio
#  One / Studio Pro it can sit on a clip and read it directly. Pinned release,
#  fetched like JUCE; -DQSTEM_ARA_SDK_DIR=/path uses a local copy, and
#  -DQSTEM_ENABLE_ARA=OFF builds without ARA.
# -----------------------------------------------------------------------------
option(QSTEM_ENABLE_ARA "Build the VST3 as an ARA2 plugin" ON)
set(QSTEM_ARA_SDK_DIR "" CACHE PATH "Optional local ARA_SDK checkout (skips download)")
if(QSTEM_ENABLE_ARA)
    if(NOT QSTEM_ARA_SDK_DIR)
        include(FetchContent)
        FetchContent_Declare(ara_sdk
            GIT_REPOSITORY https://github.com/Celemony/ARA_SDK.git
            GIT_TAG        releases/2.3.0
            GIT_SHALLOW    TRUE
            GIT_SUBMODULES ARA_API ARA_Library)
        FetchContent_MakeAvailable(ara_sdk)   # no CMakeLists at its root: download only
        set(QSTEM_ARA_SDK_DIR "${ara_sdk_SOURCE_DIR}")
    endif()
    juce_set_ara_sdk_path("${QSTEM_ARA_SDK_DIR}")
    message(STATUS "ARA: ${QSTEM_ARA_SDK_DIR}")
endif()

# -----------------------------------------------------------------------------
#  TagLib: reads and writes BPM/key tags (ID3v2 in MP3/WAV/AIFF, Vorbis comments
#  in FLAC). Dual-licensed LGPL/MPL; we use it under the MPL, which allows
#  static linking. Built as a small static library with only the formats we use.
# -----------------------------------------------------------------------------
set(QSTEM_TAGLIB_VERSION "v2.3.2")
set(QSTEM_TAGLIB_DIR "" CACHE PATH "Optional local TagLib checkout (skips download)")

set(BUILD_SHARED_LIBS     OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING         OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES        OFF CACHE BOOL "" FORCE)
set(BUILD_BINDINGS        OFF CACHE BOOL "" FORCE)
set(ENABLE_STATIC_RUNTIME ON  CACHE BOOL "" FORCE)   # match our static MSVC runtime
foreach(unused_format WITH_ZLIB WITH_APE WITH_ASF WITH_DSF WITH_MATROSKA WITH_MOD
                      WITH_MP4 WITH_SHORTEN WITH_TRUEAUDIO)
    set(${unused_format} OFF CACHE BOOL "" FORCE)
endforeach()
set(WITH_RIFF   ON CACHE BOOL "" FORCE)   # WAV + AIFF
set(WITH_VORBIS ON CACHE BOOL "" FORCE)   # FLAC (TagLib groups it with Ogg)

if(QSTEM_TAGLIB_DIR)
    add_subdirectory("${QSTEM_TAGLIB_DIR}" "${CMAKE_BINARY_DIR}/taglib" EXCLUDE_FROM_ALL)
    set(taglib_SOURCE_DIR "${QSTEM_TAGLIB_DIR}")
else()
    include(FetchContent)
    FetchContent_Declare(taglib
        GIT_REPOSITORY https://github.com/taglib/taglib.git
        GIT_TAG        ${QSTEM_TAGLIB_VERSION}
        GIT_SHALLOW    TRUE
        GIT_SUBMODULES "3rdparty/utfcpp")
    FetchContent_MakeAvailable(taglib)
endif()

# TagLib only publishes include paths for installed builds; add the source
# folders our code includes from.
set(QSTEM_TAGLIB_INCLUDE_DIRS
    "${taglib_SOURCE_DIR}/taglib"
    "${taglib_SOURCE_DIR}/taglib/toolkit"
    "${taglib_SOURCE_DIR}/taglib/mpeg"
    "${taglib_SOURCE_DIR}/taglib/mpeg/id3v1"
    "${taglib_SOURCE_DIR}/taglib/mpeg/id3v2"
    "${taglib_SOURCE_DIR}/taglib/mpeg/id3v2/frames"
    "${taglib_SOURCE_DIR}/taglib/flac"
    "${taglib_SOURCE_DIR}/taglib/ogg"
    "${taglib_SOURCE_DIR}/taglib/riff"
    "${taglib_SOURCE_DIR}/taglib/riff/wav"
    "${taglib_SOURCE_DIR}/taglib/riff/aiff")

# Optional build identifier (CI passes the git commit) shown in the UI so a
# bug report always says exactly which build it came from.
set(QSTEM_BUILD_ID "local" CACHE STRING "Build identifier shown in the UI")

# -----------------------------------------------------------------------------
#  The plugin
# -----------------------------------------------------------------------------
juce_add_plugin(QStem
    PRODUCT_NAME                "Q Stem"
    COMPANY_NAME                "Waukfam"
    COMPANY_WEBSITE             "https://github.com/Waukfam"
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
    IS_ARA_EFFECT               ${QSTEM_ENABLE_ARA}
    ARA_ANALYSIS_TYPES          0       # no host-readable analysis (yet)
    ARA_TRANSFORMATION_FLAGS    0       # plays clips as they are
    COPY_PLUGIN_AFTER_BUILD     FALSE
    NEEDS_WEB_BROWSER           FALSE
    NEEDS_CURL                  FALSE)

# Analysis code is shared by the plugin and the unit tests.
set(QSTEM_ANALYSIS_SOURCES
    Source/Analysis/MusicalKey.cpp
    Source/Analysis/TempoDetector.cpp
    Source/Analysis/KeyDetector.cpp
    Source/Analysis/TrackAnalyzer.cpp
    Source/Analysis/Spectrogram.cpp)

# Stem separation (Demucs via ONNX Runtime), shared by the plugin and the tests.
set(QSTEM_SEPARATION_SOURCES
    Source/Separation/DemucsSpectrogram.cpp
    Source/Separation/OnnxEngine.cpp
    Source/Separation/StemSeparator.cpp
    Source/Separation/RoformerSeparator.cpp
    Source/Separation/SeparationSafety.cpp
    Source/Separation/GpuPowerCap.cpp)

# AMD ADLX SDK (MIT), Windows only: lets GPU (gentle) turn an AMD card's
# clocks and power limit down during separation. Only headers + two small
# helper sources; the driver's own amdadlx64.dll is loaded at run time.
set(QSTEM_ADLX_INCLUDE_DIRS "")
if(WIN32)
    set(QSTEM_ADLX_DIR "" CACHE PATH "Optional local ADLX SDK checkout (skips download)")
    if(QSTEM_ADLX_DIR)
        set(adlx_SOURCE_DIR "${QSTEM_ADLX_DIR}")
    else()
        FetchContent_Declare(adlx
            GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/ADLX.git
            GIT_TAG        58f816d5e2d362cdd8ab6962bda0d16d0705d79f
            GIT_SHALLOW    FALSE)
        # No CMakeLists.txt in the SDK, so this only downloads it.
        FetchContent_MakeAvailable(adlx)
    endif()
    list(APPEND QSTEM_SEPARATION_SOURCES
        Source/Separation/GpuAdlx.cpp
        "${adlx_SOURCE_DIR}/SDK/ADLXHelper/Windows/Cpp/ADLXHelper.cpp"
        "${adlx_SOURCE_DIR}/SDK/Platform/Windows/WinAPIs.cpp")
    set(QSTEM_ADLX_INCLUDE_DIRS "${adlx_SOURCE_DIR}")
endif()

# ONNX Runtime headers (the library itself is loaded at run time, never
# linked). CI points this at the DirectML NuGet package's include folder, so
# the headers always match the runtime that ships in the installer.
set(QSTEM_ORT_INCLUDE_DIR "" CACHE PATH "Folder containing onnxruntime_cxx_api.h (and dml_provider_factory.h on Windows)")
if(NOT QSTEM_ORT_INCLUDE_DIR)
    message(FATAL_ERROR "Set QSTEM_ORT_INCLUDE_DIR to the ONNX Runtime headers (see .github/workflows/build.yml)")
endif()

# MP3 stem export: LAME (LGPL), linked if found. CI installs it with vcpkg
# (mp3lame:x64-windows-static-md) and passes CMAKE_PREFIX_PATH. Without it,
# Q Stem builds fine and the MP3 export option is simply greyed out.
find_path(QSTEM_LAME_INCLUDE_DIR lame/lame.h)
find_library(QSTEM_LAME_LIBRARY NAMES mp3lame libmp3lame libmp3lame-static mp3lame-static)
if(QSTEM_LAME_INCLUDE_DIR AND QSTEM_LAME_LIBRARY)
    message(STATUS "MP3 export: LAME at ${QSTEM_LAME_LIBRARY}")
    set(QSTEM_HAS_MP3 1)
    # vcpkg's static build splits LAME's decoder (mpglib) into its own library.
    find_library(QSTEM_MPGHIP_LIBRARY NAMES mpghip libmpghip-static libmpghip)
    if(QSTEM_MPGHIP_LIBRARY)
        list(APPEND QSTEM_LAME_LIBRARY "${QSTEM_MPGHIP_LIBRARY}")
    endif()
else()
    message(STATUS "MP3 export: LAME not found, MP3 export disabled")
    set(QSTEM_HAS_MP3 0)
    set(QSTEM_LAME_INCLUDE_DIR "")
    set(QSTEM_LAME_LIBRARY "")
endif()

# File loading + tag reading/writing + batch comparison, shared by the plugin and the tests.
set(QSTEM_IO_SOURCES
    Source/IO/AudioFileLoader.cpp
    Source/IO/TagIO.cpp
    Source/IO/StemExporter.cpp
    Source/Engine/BatchCompare.cpp
    Source/Engine/PreviewSource.cpp)

target_sources(QStem
    PRIVATE
        ${QSTEM_ANALYSIS_SOURCES}
        ${QSTEM_IO_SOURCES}
        ${QSTEM_SEPARATION_SOURCES}
        Source/Engine/TrackSession.cpp
        Source/Engine/SeparationQueue.cpp
        Source/ARA/QStemARA.cpp
        Source/ARA/ClipStems.cpp
        Source/PluginProcessor.cpp
        Source/PluginEditor.cpp
        Source/UI/QStemLookAndFeel.cpp
        Source/UI/LevelMeter.cpp
        Source/UI/WaveformView.cpp
        Source/UI/StemsPanel.cpp
        Source/UI/AnalysisCards.cpp)

# Standalone app: Q Stem's own app class (one window at a time, see the file).
target_sources(QStem_Standalone PRIVATE Source/StandaloneApp.cpp)
target_include_directories(QStem_Standalone PRIVATE Source)

target_include_directories(QStem PRIVATE Source)
target_include_directories(QStem SYSTEM PRIVATE ${QSTEM_TAGLIB_INCLUDE_DIRS} "${QSTEM_ORT_INCLUDE_DIR}" ${QSTEM_ADLX_INCLUDE_DIRS} ${QSTEM_LAME_INCLUDE_DIR})

target_compile_definitions(QStem
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
        QSTEM_HAS_MP3=${QSTEM_HAS_MP3}
        QSTEM_BUILD_ID="${QSTEM_BUILD_ID}")

target_link_libraries(QStem
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        tag
        ${QSTEM_LAME_LIBRARY}
        ${CMAKE_DL_LIBS}
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# -----------------------------------------------------------------------------
#  Unit tests (analysis engine). Run with:  ctest --test-dir build -C Release
# -----------------------------------------------------------------------------
option(QSTEM_BUILD_TESTS "Build the unit tests" ON)

if(QSTEM_BUILD_TESTS)
    enable_testing()

    juce_add_console_app(QStemTests PRODUCT_NAME "QStemTests")

    target_sources(QStemTests
        PRIVATE
            ${QSTEM_ANALYSIS_SOURCES}
            ${QSTEM_IO_SOURCES}
            ${QSTEM_SEPARATION_SOURCES}
            Tests/AnalysisTests.cpp
            Tests/FileTests.cpp
            Tests/KeyTemplateParity.cpp
            Tests/SeparationTests.cpp
            Source/ARA/ClipStems.cpp)

    target_include_directories(QStemTests PRIVATE Source Tests)
    target_include_directories(QStemTests SYSTEM PRIVATE ${QSTEM_TAGLIB_INCLUDE_DIRS} "${QSTEM_ORT_INCLUDE_DIR}" ${QSTEM_ADLX_INCLUDE_DIRS} ${QSTEM_LAME_INCLUDE_DIR})

    target_compile_definitions(QStemTests
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_USE_MP3AUDIOFORMAT=1
            QSTEM_HAS_MP3=${QSTEM_HAS_MP3}
            QSTEM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests/data")

    target_link_libraries(QStemTests
        PRIVATE
            juce::juce_core
            juce::juce_audio_basics
            juce::juce_audio_formats
            juce::juce_audio_devices
            juce::juce_events
            juce::juce_dsp
            tag
            ${QSTEM_LAME_LIBRARY}
            ${CMAKE_DL_LIBS}
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    add_test(NAME AnalysisTests COMMAND QStemTests)

    # Batch queue, end to end with the real TrackSession (CPU, tiny model).
    juce_add_console_app(QStemQueueTest PRODUCT_NAME "QStemQueueTest")
    target_sources(QStemQueueTest
        PRIVATE
            ${QSTEM_ANALYSIS_SOURCES}
            ${QSTEM_IO_SOURCES}
            ${QSTEM_SEPARATION_SOURCES}
            Source/Engine/TrackSession.cpp
            Source/Engine/SeparationQueue.cpp
            Tests/QueueTest.cpp)
    target_include_directories(QStemQueueTest PRIVATE Source)
    target_include_directories(QStemQueueTest SYSTEM PRIVATE ${QSTEM_TAGLIB_INCLUDE_DIRS} "${QSTEM_ORT_INCLUDE_DIR}" ${QSTEM_ADLX_INCLUDE_DIRS} ${QSTEM_LAME_INCLUDE_DIR})
    target_compile_definitions(QStemQueueTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_USE_MP3AUDIOFORMAT=1
            QSTEM_HAS_MP3=${QSTEM_HAS_MP3}
            JucePlugin_VersionString="${PROJECT_VERSION}"
            JUCE_MODAL_LOOPS_PERMITTED=1
            QSTEM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests/data")
    target_link_libraries(QStemQueueTest
        PRIVATE
            juce::juce_audio_utils
            juce::juce_dsp
            tag
            ${QSTEM_LAME_LIBRARY}
            ${CMAKE_DL_LIBS}
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
    add_test(NAME QueueTest COMMAND QStemQueueTest)

    # GPU diagnosis: CPU vs DirectML, final outputs and intermediate bisection.
    juce_add_console_app(QStemGpuDiag PRODUCT_NAME "QStemGpuDiag")
    target_sources(QStemGpuDiag PRIVATE ${QSTEM_SEPARATION_SOURCES} Tests/GpuDiag.cpp)
    target_include_directories(QStemGpuDiag PRIVATE Source)
    target_include_directories(QStemGpuDiag SYSTEM PRIVATE "${QSTEM_ORT_INCLUDE_DIR}" ${QSTEM_ADLX_INCLUDE_DIRS})
    target_compile_definitions(QStemGpuDiag PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(QStemGpuDiag
        PRIVATE juce::juce_core juce::juce_audio_basics juce::juce_dsp ${CMAKE_DL_LIBS}
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endif()
