#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
build_dir="${TMPDIR:-/tmp}/classic-android-dsp-tests"
mkdir -p "$build_dir"
msfa=third_party/msfa
"${CXX:-clang++}" -std=c++17 -O2 -Iandroid/tests/host -I"$msfa" \
  -Iandroid/app/src/main/cpp/shim -Iandroid/app/src/main/cpp/nsmp \
  android/tests/host/audio_regression.cpp android/app/src/main/cpp/ep/ElectricPiano.cpp \
  android/app/src/main/cpp/NordPianoEngine.cpp android/app/src/main/cpp/NsmpEngine.cpp \
  android/app/src/main/cpp/nsmp/NordSampleDecoder.cpp android/app/src/main/cpp/nsmp/NordLegacySampleDecoder.cpp \
  "$msfa"/{dx7note.cc,env.cc,exp2.cc,fm_core.cc,fm_op_kernel.cc,freqlut.cc,pitchenv.cc,porta.cpp,sin.cc,tuning.cc} \
  -o "$build_dir/audio-regression"
"$build_dir/audio-regression"
