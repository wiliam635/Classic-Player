#!/bin/bash
set -eu
build_dir="${TMPDIR:-/tmp}/classic-android-dsp-tests"
mkdir -p "$build_dir/b3"
root="$PWD"
compiler="${CXX:-clang++}"
object_dir="$build_dir/b3"
if [[ "${1:-}" == --sanitize ]]; then object_dir="$build_dir/b3-sanitize"; fi
mkdir -p "$object_dir"
source_mode=()
if [[ "$(uname -s)" == Darwin ]]; then source_mode=(-x objective-c++); fi
flags=(-std=c++17 -O2 -DDEBUG=1 -Djuce=classic_b3_juce -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_STANDALONE_APPLICATION=1 -DJUCE_USE_CURL=0 -DJUCE_WEB_BROWSER=0 -DJUCE_USE_FLAC=0 -DJUCE_USE_OGGVORBIS=0 -DJUCE_USE_MP3AUDIOFORMAT=0 -I"$root/third_party/juce-dsp/modules")
if [[ "${1:-}" == --sanitize ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi
for mod in juce_core juce_audio_basics juce_audio_formats juce_dsp; do
 if [[ -f "$object_dir/$mod.o" && "$object_dir/$mod.o" -nt "$root/third_party/juce-dsp/modules/$mod/$mod.cpp" && "$object_dir/$mod.o" -nt "$0" ]]; then continue; fi
 "$compiler" "${flags[@]}" "${source_mode[@]}" -c "$root/third_party/juce-dsp/modules/$mod/$mod.cpp" -o "$object_dir/$mod.o"
done
"$compiler" "${flags[@]}" -c "$root/third_party/juce-dsp/modules/juce_core/juce_core_CompilationTime.cpp" -o "$object_dir/compilation.o"
python3 android/tests/host/prepare_desktop_reference.py "$build_dir/reference"
"$compiler" "${flags[@]}" -I"$build_dir/reference" -I"$root/../classic-ep-engine/Source" -c android/tests/host/desktop_reference.cpp -o "$object_dir/desktop_reference.o"
"$compiler" "${flags[@]}" -I"$build_dir/reference" -c "$build_dir/reference/DesktopOrgan.cpp" -o "$object_dir/DesktopOrgan.o"
"$compiler" "${flags[@]}" -Dep=desktop_ep -c "$root/../classic-ep-engine/Source/ElectricPiano/ElectricPiano.cpp" -o "$object_dir/DesktopPiano.o"
for file in OrganEngine AndroidB3 DesktopLayer; do
 "$compiler" "${flags[@]}" -c "$root/android/app/src/main/cpp/b3/$file.cpp" -o "$object_dir/$file.o"
done
ar rcs "$build_dir/libb3.a" "$object_dir"/*.o
