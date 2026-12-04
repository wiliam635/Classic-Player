#pragma once
#include <array>
#include <memory>
// Isolated from the sample-decoder JUCE compatibility namespace.
class AndroidB3 {
public:
 struct Controls {std::array<float,18> extra{1,0,.5f,.5f,.5f,.3f,0,.5f,.5f,.3f,.5f,.5f,.5f,.5f,.5f,.5f,.5f,0};std::array<int,9> bars{};int percussion=0,vibrato=0,leslie=1;bool soft=false,slow=false;float click=.1f,leak=.12f,drive=.12f,level=.8f,balance=.5f,attack=0,release=.006f;};
 AndroidB3();~AndroidB3();
 void reset();void midi(int status,int note,int velocity);bool active() const;int activeVoiceCount() const;
 void process(float* interleaved,int frames,const Controls&);
private:struct Impl;std::unique_ptr<Impl> impl;
};
