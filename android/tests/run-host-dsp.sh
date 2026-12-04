#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
build_dir="${TMPDIR:-/tmp}/classic-android-dsp-tests"
mkdir -p "$build_dir"
python3 android/tests/host/check_rhodes_schema.py
msfa=third_party/msfa
extra_flags=(-fno-omit-frame-pointer)
if [[ "${1:-}" == "--sanitize" ]]; then
  extra_flags=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
bash android/tests/host/build-b3.sh "${1:-}"
platform_libs=()
if [[ "$(uname -s)" == Darwin ]]; then
 platform_libs=(-framework Cocoa -framework Foundation -framework IOKit -framework Security -framework Accelerate -framework AudioToolbox -framework CoreAudio -framework CoreMIDI)
else
 platform_libs=(-lpthread -ldl -lrt)
fi
"${CXX:-clang++}" -std=c++17 -O2 "${extra_flags[@]}" -Iandroid/tests/host -I"$msfa" \
  -Iandroid/app/src/main/cpp/shim -Iandroid/app/src/main/cpp/nsmp \
  android/tests/host/audio_regression.cpp android/app/src/main/cpp/ep/ElectricPiano.cpp \
  android/app/src/main/cpp/NordPianoEngine.cpp android/app/src/main/cpp/NsmpEngine.cpp \
  android/app/src/main/cpp/nsmp/NordSampleDecoder.cpp android/app/src/main/cpp/nsmp/NordLegacySampleDecoder.cpp \
  "$msfa"/{dx7note.cc,env.cc,exp2.cc,fm_core.cc,fm_op_kernel.cc,freqlut.cc,pitchenv.cc,porta.cpp,sin.cc,tuning.cc} \
  "$build_dir/libb3.a" "${platform_libs[@]}" \
  -o "$build_dir/audio-regression"
"$build_dir/audio-regression"
