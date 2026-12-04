#pragma once
#include <algorithm>
#include <cmath>
struct PeakCeiling {
    static constexpr float ceiling=0.96605087899f; // -0.3 dBFS
    float gain=1.0f;
    void reset() noexcept { gain=1.0f; }
    void process(float* data,int frames,float rate) noexcept {
        float peak=0;
        for(int i=0;i<frames*2;++i)peak=std::max(peak,std::abs(data[i]));
        const float target=peak>ceiling?ceiling/peak:1.0f;
        // Attack at block start; release over 65 ms, never above this block's safe gain.
        gain=std::min(gain,target);
        const float release=std::exp(-1.0f/(rate*.065f));
        for(int i=0;i<frames;++i){
            gain=std::min(target,1.0f-(1.0f-gain)*release);
            if(gain==1.0f)continue;
            data[i*2]=std::clamp(data[i*2]*gain,-ceiling,ceiling);
            data[i*2+1]=std::clamp(data[i*2+1]*gain,-ceiling,ceiling);
        }
    }
};
