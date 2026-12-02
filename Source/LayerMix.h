#pragma once
#include <algorithm>
#include <cmath>
#include <array>
#include <string>

namespace LayerMix {
// Stable state encoding: 0..8 stereo buses; 9..26 physical mono channels.
inline int validOutput(int value) noexcept { return value >= 0 && value <= 26 ? value : 0; }
inline bool isMono(int value) noexcept { return value >= 9 && value <= 26; }
struct Route { int bus; int channel; }; // channel -1 means stereo
inline Route route(int value, bool standalone, int channels, const bool* enabled, int buses) noexcept
{
    value = validOutput(value);
    const bool mono = isMono(value);
    const int channel = mono ? value - 9 : 2 * value;
    const int bus = channel / 2;
    const bool available = standalone ? channel + (mono ? 0 : 1) < std::min(channels,18)
        : bus < buses && enabled[bus];
    return available ? Route{standalone ? 0 : bus, mono ? (standalone ? channel : channel % 2) : -1}
                     : Route{0,-1};
}
// Arithmetic downmix: a centred L=R source retains unity level. Pan is ignored.
inline void addMono(float& output, float left, float right) noexcept { output += (left + right) * .5f; }
inline int outputPairs(int channels) noexcept { return std::clamp(channels / 2, 1, 9); }
inline std::string panText(double value)
{
    const int pan = std::isfinite(value) ? int(std::round(std::clamp(value, -100.0, 100.0))) : 0;
    return pan == 0 ? "C" : std::string(pan < 0 ? "L" : "R") + std::to_string(std::abs(pan));
}
// Constant power, normalised to unity per channel at centre.
inline float panGain(float pan, int channel) noexcept
{
    pan=std::isfinite(pan)?std::clamp(pan,-1.f,1.f):0.f;
    return std::sqrt(channel==0?1.f-pan:1.f+pan);
}
inline std::array<float,2> autoPan(float mono,double phase,float depth) noexcept
{
    const float modulation=std::clamp(depth,0.f,1.f)*float(std::sin(6.2831853071795864769*phase));
    return {mono*(1-modulation),mono*(1+modulation)};
}
inline int stepIndex(int index,int direction,int count) noexcept
{
    if(count<=0)return 0;
    if(index<0||index>=count)return direction<0?count-1:0;
    return ((index+direction)%count+count)%count;
}
// A missing current file starts at the corresponding end of the category.
// The caller supplies stable paths, including a pending target when coalescing clicks.
template <typename List, typename Value>
inline int libraryStepIndex(const List& files, const Value& current, int direction)
{
    int index = -1;
    for (int i = 0; i < static_cast<int>(files.size()); ++i)
        if (files[i] == current) { index = i; break; }
    return stepIndex(index, direction, static_cast<int>(files.size()));
}
inline int destination(int requested, const bool* enabled, int count) noexcept
{
    return requested>0 && requested<count && enabled[requested]?requested:0;
}
}
