# The complete JUCE DSP primitives preserve the B3 crossover and 2x IIR drive.
set(JUCE_MODULES "${CMAKE_CURRENT_LIST_DIR}/../../../../../../third_party/juce-dsp/modules")
add_library(classic_b3 STATIC AndroidB3.cpp OrganEngine.cpp DesktopLayer.cpp
    ${JUCE_MODULES}/juce_core/juce_core.cpp
    ${JUCE_MODULES}/juce_core/juce_core_CompilationTime.cpp
    ${JUCE_MODULES}/juce_audio_basics/juce_audio_basics.cpp
    ${JUCE_MODULES}/juce_audio_formats/juce_audio_formats.cpp
    ${JUCE_MODULES}/juce_dsp/juce_dsp.cpp)
set_target_properties(classic_b3 PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(classic_b3 PRIVATE ${JUCE_MODULES})
target_compile_features(classic_b3 PRIVATE cxx_std_17)
target_compile_definitions(classic_b3 PRIVATE juce=classic_b3_juce
    JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 JUCE_STANDALONE_APPLICATION=1
    JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
target_compile_options(classic_b3 PRIVATE -O3 -fno-math-errno)
if(ANDROID)
    # JUCE only recognises Android when told; otherwise __linux__ selects desktop Linux.
    target_compile_definitions(classic_b3 PRIVATE JUCE_ANDROID=1)
    # juce_core needs the NDK's cpufeatures helper, shipped as source.
    target_sources(classic_b3 PRIVATE ${ANDROID_NDK}/sources/android/cpufeatures/cpu-features.c)
    target_include_directories(classic_b3 PRIVATE ${ANDROID_NDK}/sources/android/cpufeatures)
    target_link_libraries(classic_b3 PRIVATE android log)
endif()
