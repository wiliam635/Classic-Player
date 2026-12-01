#pragma once
#include <algorithm>
#include <cmath>
#include <array>

namespace LayerMix {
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
inline int destination(int requested, const bool* enabled, int count) noexcept
{
    return requested>0 && requested<count && enabled[requested]?requested:0;
}
}
