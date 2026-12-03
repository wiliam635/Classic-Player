cmake_minimum_required(VERSION 3.22)

project(ClassicPlayer VERSION 3.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# A macOS host and its plugin carry separate copies of JUCE. Hide implementation
# symbols in BOTH C++ and Objective-C++ translation units: weak/coalesced JUCE
# String/var helpers must never bind to another image's private empty string.
# The VST3/AU entry points explicitly retain their default visibility.
if(APPLE)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN YES)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fvisibility=hidden>"
                        "$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fvisibility-inlines-hidden>")
endif()

# Keep Portuguese UI literals encoded as UTF-8 when compiling with MSVC.
# Without this flag, the Windows code page can turn "ç/ã/é" into mojibake.
if(MSVC)
    add_compile_options(/utf-8)
endif()

function(classic_player_add_layer_mix_tests)
    add_executable(ClassicPlayerElectricPianoPanelTest Source/ElectricPianoPanelTest.cpp Source/ElectricPiano/ElectricPiano.cpp)
    if(MSVC)
        target_link_options(ClassicPlayerElectricPianoPanelTest PRIVATE /STACK:8388608)
    endif()
    add_test(NAME electric-piano-panel COMMAND ClassicPlayerElectricPianoPanelTest)
    set_tests_properties(electric-piano-panel PROPERTIES TIMEOUT 30)
    add_executable(ClassicPlayerLayerMixTest Source/LayerMixRegressionTest.cpp Source/ElectricPiano/ElectricPiano.cpp)
    foreach(mode pan presets timbre outputs)
        add_test(NAME electric-piano-layer-${mode} COMMAND ClassicPlayerLayerMixTest ${mode})
    endforeach()
endfunction()

option(CLASSIC_PLAYER_EP_TEST_ONLY "Build only the dependency-free electric piano regression" OFF)
if(CLASSIC_PLAYER_EP_TEST_ONLY)
    enable_testing()
    classic_player_add_layer_mix_tests()
    add_executable(ClassicPlayerElectricPianoRender Source/ElectricPianoComparisonRender.cpp Source/ElectricPiano/ElectricPiano.cpp)
    add_executable(ClassicPlayerElectricPianoTest Source/ElectricPianoRegressionTest.cpp Source/ElectricPiano/ElectricPiano.cpp)
    target_compile_definitions(ClassicPlayerElectricPianoTest PRIVATE EP_REFERENCE_JSON="${CMAKE_CURRENT_SOURCE_DIR}/Source/ElectricPianoReference.json")
    if(MSVC)
        target_link_options(ClassicPlayerElectricPianoTest PRIVATE /STACK:8388608)
    endif()
    add_test(NAME electric-piano COMMAND ClassicPlayerElectricPianoTest)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ref-ep/testar_curvas.py")
        add_test(NAME electric-piano-curves-generator
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ref-ep/testar_curvas.py")
    endif()
    return()
endif()

option(CLASSIC_PLAYER_FETCH_JUCE "Download JUCE when JUCE_DIR is not supplied" ON)
option(CLASSIC_PLAYER_STANDALONE_ONLY "Build only the standalone application" OFF)
option(CLASSIC_PLAYER_BUILD_TESTS "Build the native SF2 smoke test" OFF)
option(CLASSIC_PLAYER_BUILD_WEBUI_APP "Build the legacy WebUI standalone application instead of the native editor" OFF)
set(CLASSIC_PLAYER_UPDATE_FEED_URL "https://licenca.classickeys.com.br/updates/classic-player.json"
    CACHE STRING "Public HTTPS manifest for stable Classic Player updates")

if(DEFINED JUCE_DIR)
    add_subdirectory("${JUCE_DIR}" JUCE)
elseif(CLASSIC_PLAYER_FETCH_JUCE)
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.0
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    if(APPLE)
        # JUCE 9.0.0 checks for the aggregate drift-quality enum at SDK 13.0,
        # but Apple only exposed that enum in the macOS 14.2 SDK. Older SDKs
        # must keep using kAudioSubDeviceDriftCompensationHighQuality.
        set(_juce_coreaudio_source
            "${CMAKE_BINARY_DIR}/_deps/juce-src/modules/juce_audio_devices/native/juce_CoreAudio_mac.cpp")
        if(EXISTS "${_juce_coreaudio_source}")
            file(READ "${_juce_coreaudio_source}" _juce_coreaudio_contents)
            string(REPLACE
                "#if JUCE_MAC_API_VERSION_CAN_BE_BUILT (13, 0)\n                              kAudioAggregateDriftCompensationHighQuality);"
                "#if JUCE_MAC_API_VERSION_CAN_BE_BUILT (14, 2)\n                              kAudioAggregateDriftCompensationHighQuality);"
                _juce_coreaudio_patched "${_juce_coreaudio_contents}")
            if(NOT _juce_coreaudio_patched STREQUAL _juce_coreaudio_contents)
                file(WRITE "${_juce_coreaudio_source}" "${_juce_coreaudio_patched}")
                message(STATUS "Applied JUCE CoreAudio SDK 14.2 compatibility fix")
            endif()
        endif()
    endif()
else()
    message(FATAL_ERROR "Set JUCE_DIR or enable CLASSIC_PLAYER_FETCH_JUCE")
endif()

# ZIP64 backups: pinned miniz 3.1.0 (MIT), no platform zip executable required.
add_library(ClassicBackupZip STATIC
    third_party/miniz/miniz.c third_party/miniz/miniz_zip.c
    third_party/miniz/miniz_tdef.c third_party/miniz/miniz_tinfl.c)
target_include_directories(ClassicBackupZip PUBLIC third_party/miniz)
target_compile_definitions(ClassicBackupZip PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_STDIO MINIZ_NO_TIME)

find_package(FluidSynth CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)

if(TARGET FluidSynth::libfluidsynth)
    set(CLASSIC_PLAYER_FLUID_TARGET FluidSynth::libfluidsynth)
elseif(TARGET fluidsynth)
    set(CLASSIC_PLAYER_FLUID_TARGET fluidsynth)
else()
    message(FATAL_ERROR "FluidSynth was found, but its CMake target is unknown")
endif()

# The native editor in PluginEditor.cpp is the approved Classic Player interface.
# Only the explicit legacy option builds the separate WebUI executable.
if(CLASSIC_PLAYER_STANDALONE_ONLY)
    set(CLASSIC_PLAYER_FORMATS Standalone)
elseif(CLASSIC_PLAYER_BUILD_WEBUI_APP)
    set(CLASSIC_PLAYER_FORMATS VST3)
else()
    set(CLASSIC_PLAYER_FORMATS Standalone VST3)
    if(APPLE)
        list(APPEND CLASSIC_PLAYER_FORMATS AU)
    endif()
endif()

juce_add_plugin(ClassicPlayer
    COMPANY_NAME "Classic Keys"
    BUNDLE_ID "com.classickeys.classicplayer"
    PLUGIN_MANUFACTURER_CODE ClKy
    PLUGIN_CODE ClPl
    FORMATS ${CLASSIC_PLAYER_FORMATS}
    PRODUCT_NAME "Classic Player"
    DESCRIPTION "Classic Player SF2 workstation"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    ICON_BIG "Resources/classic-player-app-icon.png"
    ICON_SMALL "Resources/classic-player-app-icon.png"
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Synth)

if(TARGET ClassicPlayer_Standalone)
    target_sources(ClassicPlayer_Standalone PRIVATE Source/NativeStandaloneApp.cpp)
    target_compile_definitions(ClassicPlayer_Standalone PRIVATE JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)
endif()

if(APPLE AND TARGET ClassicPlayer_Standalone)
    set_target_properties(ClassicPlayer_Standalone PROPERTIES
        JUCE_BUNDLE_ID "com.classickeys.classicplayer.app")
endif()
if(APPLE AND TARGET ClassicPlayer_VST3)
    set_target_properties(ClassicPlayer_VST3 PROPERTIES
        JUCE_BUNDLE_ID "com.classickeys.classicplayer.vst3")
endif()
if(APPLE AND TARGET ClassicPlayer_AU)
    set_target_properties(ClassicPlayer_AU PROPERTIES
        JUCE_BUNDLE_ID "com.classickeys.classicplayer.au")
endif()

juce_add_binary_data(ClassicPlayerAssets
    HEADER_NAME ClassicPlayerAssets.h
    NAMESPACE ClassicPlayerAssets
    SOURCES
        Resources/classic-player-license-public.pem
        Resources/classic-player-app-icon.png
        Resources/Hammond/drawbar-ivory.png
        Resources/Hammond/drawbar-black.png
        Resources/Hammond/drawbar-red.png
        Resources/WebUI/classic-keys-logo.jpeg
        Resources/WebUI/willam-silva-logo.png
        Resources/CategoryArt/piano-acustico.png
        Resources/CategoryArt/piano-eletrico.png
        Resources/CategoryArt/rhodes-stage.jpg
        Resources/CategoryArt/piano-dx.jpeg
        Resources/CategoryArt/piano-nord.png
        Resources/CategoryArt/strings.png
        Resources/CategoryArt/pad.png
        Resources/CategoryArt/synth.png
        Resources/CategoryArt/brass.png
        Resources/CategoryArt/organ.png
        Resources/CategoryArt/guitar.png
        Resources/CategoryArt/bass.png
        Resources/CategoryArt/bells.png
        Resources/CategoryArt/efeitos.png
        Resources/CategoryArt/outros.png
        "Resources/DX7/Classic Keys DX7 - Divine Masquerade 1.syx"
        "Resources/DX7/Classic Keys DX7 - Divine Masquerade 2.syx")

target_sources(ClassicPlayer PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
    Source/UpdateChecker.cpp
    Source/UpdateChecker.h
    Source/Sf2Engine.cpp
    Source/Sf2Engine.h
    Source/SampleEngine.cpp
    Source/SampleEngine.h
    Source/NordSampleDecoder.cpp
    Source/NordSampleDecoder.h
    Source/NordLegacySampleDecoder.cpp
    Source/NordLegacySampleDecoder.h
    Source/NordSampleExport.cpp
    Source/NordSampleExport.h
    Source/NordSampleEngine.cpp
    Source/NordSampleEngine.h
    Source/NordPianoDecoder.cpp
    Source/NordPianoDecoder.h
    Source/Dx7Engine.cpp
    Source/Dx7Engine.h
    Source/AnalogSynthEngine.cpp
    Source/AnalogSynthEngine.h
    Source/ElectricPianoEngine.cpp Source/ElectricPianoEngine.h
    Source/ElectricPiano/ElectricPiano.cpp Source/ElectricPiano/ElectricPiano.h
    Source/HammondEngine.cpp
    Source/HammondEngine.h
    Source/ClassicB3/OrganEngine.cpp
    Source/ClassicB3/OrganEngine.h
    Source/NordOrganEngine.cpp
    Source/NordOrganEngine.h
    third_party/msfa/dx7note.cc
    third_party/msfa/env.cc
    third_party/msfa/exp2.cc
    third_party/msfa/fm_core.cc
    third_party/msfa/fm_op_kernel.cc
    third_party/msfa/freqlut.cc
    third_party/msfa/pitchenv.cc
    third_party/msfa/porta.cpp
    third_party/msfa/sin.cc
    third_party/msfa/tuning.cc
    Source/ExternalInstrumentHost.cpp
    Source/ExternalInstrumentHost.h
    Source/LicenseVerifier.cpp
    Source/LicenseVerifier.h
    Source/ChordDetector.cpp
    Source/ChordDetector.h)

target_include_directories(ClassicPlayer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/msfa")

target_compile_definitions(ClassicPlayer PUBLIC
    CLASSIC_PLAYER_UPDATE_FEED_URL="${CLASSIC_PLAYER_UPDATE_FEED_URL}"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    CLASSIC_PLAYER_VERSION="${PROJECT_VERSION}")

if(APPLE)
    target_compile_definitions(ClassicPlayer PUBLIC JUCE_PLUGINHOST_AU=1)
endif()

if(WIN32)
    # A local SDK copy may be supplied for developer builds.  It is deliberately
    # not downloaded or redistributed automatically because ASIO has dual
    # licensing obligations (Steinberg proprietary or GPLv3).
    if(NOT DEFINED ASIO_SDK_DIR)
        set(_bundled_asio "${CMAKE_CURRENT_SOURCE_DIR}/third_party/asio-sdk")
        if(EXISTS "${_bundled_asio}/common/asio.h")
            set(ASIO_SDK_DIR "${_bundled_asio}")
        endif()
    endif()
    if(DEFINED ASIO_SDK_DIR AND EXISTS "${ASIO_SDK_DIR}/common/asio.h")
        target_compile_definitions(ClassicPlayer PUBLIC JUCE_ASIO=1)
        target_include_directories(ClassicPlayer PRIVATE "${ASIO_SDK_DIR}/common")
        message(STATUS "Classic Player: ASIO habilitado (ASIO_SDK_DIR=${ASIO_SDK_DIR})")
    else()
        message(WARNING "Classic Player: ASIO desabilitado; forneça ASIO_SDK_DIR apontando para o Steinberg ASIO SDK. WASAPI/WDM permanece disponível.")
    endif()
endif()

target_link_libraries(ClassicPlayer PRIVATE
    ClassicBackupZip
    ClassicPlayerAssets
    ${CLASSIC_PLAYER_FLUID_TARGET}
    OpenSSL::Crypto
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_dsp
    juce::juce_gui_extra
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

# Keep the complete WebUI inside plugin bundles as well.  The VST3/AU editor
# can then resolve resources relative to its own bundle instead of the host's
# working directory.
if(TARGET ClassicPlayer_VST3)
    juce_add_bundle_resources_directory(ClassicPlayer_VST3 Resources/WebUI)
endif()
if(TARGET ClassicPlayer_AU)
    juce_add_bundle_resources_directory(ClassicPlayer_AU Resources/WebUI)
endif()

function(classic_player_attach_continuous_pad_resources target)
    if(NOT TARGET ${target})
        return()
    endif()

    if(APPLE)
        juce_add_bundle_resources_directory(${target} Resources/ContinuousPads)
    else()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Resources/ContinuousPads"
                "$<TARGET_FILE_DIR:${target}>/Resources/ContinuousPads"
            COMMENT "Copying factory continuous-pad samples for ${target}"
            VERBATIM)
    endif()
endfunction()

foreach(continuous_pad_target IN ITEMS ClassicPlayer_Standalone ClassicPlayer_VST3 ClassicPlayer_AU)
    classic_player_attach_continuous_pad_resources(${continuous_pad_target})
endforeach()

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES
    Source/PluginProcessor.cpp Source/PluginProcessor.h
    Source/PluginEditor.cpp Source/PluginEditor.h
    Source/Sf2Engine.cpp Source/Sf2Engine.h
    Source/Dx7Engine.cpp Source/Dx7Engine.h
    Source/AnalogSynthEngine.cpp Source/AnalogSynthEngine.h
    Source/ElectricPianoEngine.cpp Source/ElectricPianoEngine.h
    Source/ElectricPiano/ElectricPiano.cpp Source/ElectricPiano/ElectricPiano.h
    Source/HammondEngine.cpp Source/HammondEngine.h Source/ClassicB3/OrganEngine.cpp
    Source/ExternalInstrumentHost.cpp Source/ExternalInstrumentHost.h
    Source/LicenseVerifier.cpp Source/LicenseVerifier.h
    Source/ChordDetector.cpp Source/ChordDetector.h)

if(CLASSIC_PLAYER_BUILD_WEBUI_APP)
    juce_add_gui_app(ClassicPlayerApp
        PRODUCT_NAME "Classic Player"
        COMPANY_NAME "Classic Keys"
        BUNDLE_ID "com.classickeys.classicplayer"
        VERSION "${PROJECT_VERSION}"
        NEEDS_WEBVIEW2 TRUE
        ICON_BIG "Resources/classic-player-app-icon.png"
        ICON_SMALL "Resources/classic-player-app-icon.png")

    target_sources(ClassicPlayerApp PRIVATE Source/StandaloneMain.cpp)
    target_compile_definitions(ClassicPlayerApp PRIVATE
        JUCE_WEB_BROWSER=1
        JUCE_USE_CURL=0
        CLASSIC_PLAYER_VERSION="${PROJECT_VERSION}")
    target_link_libraries(ClassicPlayerApp PRIVATE
        ClassicBackupZip
        juce::juce_audio_devices
        juce::juce_gui_extra
        PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
    juce_add_bundle_resources_directory(ClassicPlayerApp Resources/WebUI)
    classic_player_attach_continuous_pad_resources(ClassicPlayerApp)
endif()

# Stand-alone tool that converts NPNO / NSMP files into .ckp / .cks, one at a time.
juce_add_gui_app(ClassicConverter
    PRODUCT_NAME "Classic Converter"
    COMPANY_NAME "Classic Keys"
    BUNDLE_ID "com.classickeys.classicconverter"
    VERSION "${PROJECT_VERSION}"
    ICON_BIG "Resources/classic-player-app-icon.png"
    ICON_SMALL "Resources/classic-player-app-icon.png")
target_sources(ClassicConverter PRIVATE
    Source/ClassicConverterApp.cpp Source/ClassicSoundFile.h Source/ClassicSoundConvert.h
    Source/ClassicSf2Export.h Source/NordPianoLoop.h
    Source/NordPianoDecoder.cpp Source/NordSampleDecoder.cpp Source/NordLegacySampleDecoder.cpp)
target_compile_definitions(ClassicConverter PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    CLASSIC_CONVERTER_VERSION="${PROJECT_VERSION}")
target_link_libraries(ClassicConverter PRIVATE
    juce::juce_audio_formats juce::juce_dsp juce::juce_gui_basics
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

if(CLASSIC_PLAYER_BUILD_TESTS)
    add_executable(ClassicPlayerNordProgramTest Source/NordProgramRegressionTest.cpp)
    target_compile_features(ClassicPlayerNordProgramTest PRIVATE cxx_std_17)
    add_test(NAME nord-program-regression COMMAND ClassicPlayerNordProgramTest)

    enable_testing()
    juce_add_console_app(ClassicPlayerSampleEngineTest PRODUCT_NAME "Classic Player NPNO Regression Test")
    target_sources(ClassicPlayerSampleEngineTest PRIVATE
        Source/SampleEngineRegressionTest.cpp Source/SampleEngine.cpp Source/NordPianoDecoder.cpp)
    target_compile_definitions(ClassicPlayerSampleEngineTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClassicPlayerSampleEngineTest PRIVATE
        ${CLASSIC_PLAYER_FLUID_TARGET} juce::juce_audio_formats)
    add_test(NAME npno-regression COMMAND ClassicPlayerSampleEngineTest)
    juce_add_console_app(ClassicPlayerNordSampleTest PRODUCT_NAME "Classic Player Nord Sample Regression Test")
    target_sources(ClassicPlayerNordSampleTest PRIVATE
        Source/NordSampleRegressionTest.cpp Source/NordSampleEngine.cpp Source/NordSampleDecoder.cpp
        Source/NordLegacySampleDecoder.cpp Source/NordSampleExport.cpp Source/NordPianoDecoder.cpp)
    target_compile_definitions(ClassicPlayerNordSampleTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClassicPlayerNordSampleTest PRIVATE
        ${CLASSIC_PLAYER_FLUID_TARGET} juce::juce_audio_basics juce::juce_audio_formats juce::juce_dsp)
    add_test(NAME nord-sample-regression COMMAND ClassicPlayerNordSampleTest)
    if(TARGET ClassicPlayer_VST3)
        juce_add_console_app(ClassicPlayerVst3HostSmokeTest PRODUCT_NAME "Classic Player VST3 Host Smoke Test")
        target_sources(ClassicPlayerVst3HostSmokeTest PRIVATE tools/vst3_host_smoke_test.cpp)
        if(APPLE)
            enable_language(OBJCXX)
            set_target_properties(ClassicPlayerVst3HostSmokeTest PROPERTIES
                OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
            target_sources(ClassicPlayerVst3HostSmokeTest PRIVATE tools/vst3_host_smoke_test.mm)
        endif()
        target_compile_definitions(ClassicPlayerVst3HostSmokeTest PRIVATE
            JUCE_PLUGINHOST_VST3=1 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(ClassicPlayerVst3HostSmokeTest PRIVATE
            juce::juce_audio_utils juce::juce_audio_processors
            PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    endif()
    if(TARGET ClassicPlayer_AU)
        juce_add_console_app(ClassicPlayerAuHostSmokeTest PRODUCT_NAME "Classic Player AU Host Smoke Test")
        target_sources(ClassicPlayerAuHostSmokeTest PRIVATE tools/au_host_smoke_test.cpp)
        target_compile_definitions(ClassicPlayerAuHostSmokeTest PRIVATE JUCE_PLUGINHOST_AU=1)
        target_link_libraries(ClassicPlayerAuHostSmokeTest PRIVATE
            juce::juce_audio_utils juce::juce_audio_processors
            PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    endif()
    add_executable(ClassicPlayerElectricPianoRender Source/ElectricPianoComparisonRender.cpp Source/ElectricPiano/ElectricPiano.cpp)
    add_executable(ClassicPlayerElectricPianoTest Source/ElectricPianoRegressionTest.cpp Source/ElectricPiano/ElectricPiano.cpp)
    target_compile_definitions(ClassicPlayerElectricPianoTest PRIVATE EP_REFERENCE_JSON="${CMAKE_CURRENT_SOURCE_DIR}/Source/ElectricPianoReference.json")
    if(MSVC)
        target_link_options(ClassicPlayerElectricPianoTest PRIVATE /STACK:8388608)
    endif()
    add_test(NAME electric-piano COMMAND ClassicPlayerElectricPianoTest)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ref-ep/testar_curvas.py")
        add_test(NAME electric-piano-curves-generator
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ref-ep/testar_curvas.py")
    endif()

    classic_player_add_layer_mix_tests()
    juce_add_console_app(ClassicPlayerElectricPianoIntegrationTest PRODUCT_NAME "Classic Player Electric Piano Integration Test")
    target_sources(ClassicPlayerElectricPianoIntegrationTest PRIVATE Source/ElectricPianoIntegrationTest.cpp)
    target_include_directories(ClassicPlayerElectricPianoIntegrationTest PRIVATE third_party/msfa)
    target_link_libraries(ClassicPlayerElectricPianoIntegrationTest PRIVATE ClassicPlayer ClassicPlayerAssets ClassicBackupZip ${CLASSIC_PLAYER_FLUID_TARGET}
        juce::juce_audio_utils juce::juce_dsp)
    add_test(NAME electric-piano-integration COMMAND ClassicPlayerElectricPianoIntegrationTest)

    # Offline measurement utility (not part of ctest or the installers).
    juce_add_console_app(ClassicPlayerHammondRender PRODUCT_NAME "Classic Player Hammond Render")
    target_sources(ClassicPlayerHammondRender PRIVATE Source/HammondComparisonRender.cpp)
    target_include_directories(ClassicPlayerHammondRender PRIVATE third_party/msfa)
    target_link_libraries(ClassicPlayerHammondRender PRIVATE ClassicPlayer ClassicPlayerAssets ${CLASSIC_PLAYER_FLUID_TARGET}
        juce::juce_audio_utils juce::juce_dsp)
    juce_add_console_app(ClassicPlayerHammondTest PRODUCT_NAME "Classic Player Hammond Test")
    target_sources(ClassicPlayerHammondTest PRIVATE Source/HammondRegressionTest.cpp)
    target_include_directories(ClassicPlayerHammondTest PRIVATE third_party/msfa)
    target_link_libraries(ClassicPlayerHammondTest PRIVATE ClassicPlayer ClassicPlayerAssets ${CLASSIC_PLAYER_FLUID_TARGET}
        juce::juce_audio_utils juce::juce_dsp)
    add_custom_command(TARGET ClassicPlayerHammondTest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/ContinuousPads"
            "$<TARGET_FILE_DIR:ClassicPlayerHammondTest>/Resources/ContinuousPads"
        COMMENT "Copying factory continuous-pad samples for regression tests"
        VERBATIM)
    add_test(NAME hammond COMMAND ClassicPlayerHammondTest)
    add_test(NAME nord-organ COMMAND ClassicPlayerHammondTest --nord-organ)
    add_test(NAME legacy-restore COMMAND ClassicPlayerHammondTest --legacy-restore)
    add_test(NAME liveset-swap COMMAND ClassicPlayerHammondTest --liveset-swap)
    add_test(NAME ui-silver-flags COMMAND ClassicPlayerHammondTest --silver-ui)
    add_test(NAME ui-dark-steel COMMAND ClassicPlayerHammondTest --dark-steel-ui)
    juce_add_console_app(ClassicPlayerMasterMidiTest PRODUCT_NAME "Classic Player Master MIDI Test")
    target_sources(ClassicPlayerMasterMidiTest PRIVATE Source/MasterMidiRegressionTest.cpp)
    target_include_directories(ClassicPlayerMasterMidiTest PRIVATE third_party/msfa)
    target_link_libraries(ClassicPlayerMasterMidiTest PRIVATE ClassicPlayer ClassicBackupZip ${CLASSIC_PLAYER_FLUID_TARGET}
        juce::juce_audio_utils juce::juce_dsp)
    add_test(NAME backup COMMAND ClassicPlayerMasterMidiTest --backup)
    add_test(NAME master-midi COMMAND ClassicPlayerMasterMidiTest)
    juce_add_console_app(ClassicPlayerUpdateCheckerTest PRODUCT_NAME "Classic Player Update Checker Test")
    target_sources(ClassicPlayerUpdateCheckerTest PRIVATE
        Source/UpdateCheckerRegressionTest.cpp Source/UpdateChecker.cpp)
    target_compile_definitions(ClassicPlayerUpdateCheckerTest PRIVATE
        JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JucePlugin_VersionString="${PROJECT_VERSION}"
        CLASSIC_PLAYER_UPDATE_FEED_URL="${CLASSIC_PLAYER_UPDATE_FEED_URL}")
    target_link_libraries(ClassicPlayerUpdateCheckerTest PRIVATE juce::juce_core)
    add_test(NAME update-feed COMMAND ClassicPlayerUpdateCheckerTest)
    juce_add_console_app(ClassicPlayerAudioRegressionTest PRODUCT_NAME "Classic Player Audio Regression Test")
    target_sources(ClassicPlayerAudioRegressionTest PRIVATE
        Source/AudioRegressionTest.cpp Source/AnalogSynthEngine.cpp Source/Dx7Engine.cpp
        third_party/msfa/dx7note.cc third_party/msfa/env.cc third_party/msfa/exp2.cc
        third_party/msfa/fm_core.cc third_party/msfa/fm_op_kernel.cc third_party/msfa/freqlut.cc
        third_party/msfa/pitchenv.cc third_party/msfa/porta.cpp third_party/msfa/sin.cc third_party/msfa/tuning.cc)
    target_include_directories(ClassicPlayerAudioRegressionTest PRIVATE third_party/msfa)
    target_compile_definitions(ClassicPlayerAudioRegressionTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClassicPlayerAudioRegressionTest PRIVATE ${CLASSIC_PLAYER_FLUID_TARGET} juce::juce_audio_basics juce::juce_core)
    add_test(NAME audio-regression COMMAND ClassicPlayerAudioRegressionTest)
    juce_add_console_app(ClassicPlayerEngineSmokeTest PRODUCT_NAME "Classic Player Engine Smoke Test")
    add_test(NAME sf2-empty-startup COMMAND ClassicPlayerEngineSmokeTest --startup)
    target_sources(ClassicPlayerEngineSmokeTest PRIVATE
        Source/Sf2EngineSmokeTest.cpp
        Source/Sf2Engine.cpp
        Source/Sf2Engine.h)
    target_compile_definitions(ClassicPlayerEngineSmokeTest PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0)
    target_link_libraries(ClassicPlayerEngineSmokeTest PRIVATE
        ${CLASSIC_PLAYER_FLUID_TARGET}
        juce::juce_audio_basics
        juce::juce_core
        PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

    juce_add_console_app(ClassicPlayerChordDetectorTest PRODUCT_NAME "Classic Player Chord Detector Test")
    target_sources(ClassicPlayerChordDetectorTest PRIVATE
        Source/ChordDetectorTest.cpp
        Source/ChordDetector.cpp
        Source/ChordDetector.h)
    target_compile_definitions(ClassicPlayerChordDetectorTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(ClassicPlayerChordDetectorTest PRIVATE
        juce::juce_core
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endif()
