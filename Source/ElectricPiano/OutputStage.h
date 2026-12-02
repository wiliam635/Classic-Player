#pragma once
#include <cmath>
namespace ep {
// Trim measured against the raw model's ~2.66 peak in the keyboard sweep.
// The engine applies it before effects; instrument/layer faders follow effects.
inline constexpr float outputCalibration = .24f; // +6 dB over the first release: the Rhodes was too quiet next to the NPNO EP1 Deep
// Identity up to -1.94 dBFS, continuous slope, with an asymptote at .99.
// This catches extreme polyphony and boosted effect settings without clipping
// or compressing ordinary chords below the knee.
inline float protectOutput(float value) noexcept {
    const float magnitude=std::abs(value);
    return magnitude<=.8f?value:std::copysign(.8f+.19f*std::tanh((magnitude-.8f)/.19f),value);
}
}
