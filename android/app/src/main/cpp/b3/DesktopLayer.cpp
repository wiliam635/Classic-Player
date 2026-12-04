#include "DesktopLayer.h"
#include "LayerEffects.h"
#include "../ep/OutputStage.h"
struct DesktopLayer::Impl {
 LayerReverb reverb;NordLayerEffects fx;LayerEqState eq;
 juce::SmoothedValue<float> gain,level,pan;bool primed=false;float peak=0;
 std::array<float,2048> l{},r{};std::array<float,2> lp{},env{};
 Impl(){reverb.setSampleRate(44100);fx.prepare(44100);reset();}
 void reset(){reverb.reset();fx.reset();eq.reset();lp={};env={};primed=false;for(auto* s:{&gain,&level,&pan}){s->reset(44100,.02);s->setCurrentAndTargetValue(0);}}
};
DesktopLayer::DesktopLayer():impl(std::make_unique<Impl>()){} DesktopLayer::~DesktopLayer()=default;
float DesktopLayer::tailPeak() const{return impl->peak;}
void DesktopLayer::reset(){impl->reset();}
void DesktopLayer::process(float* output,int count,const DesktopRouting& c){auto& l=*impl;
 for(int s=0;s<count;s++){l.l[s]=output[2*s];l.r[s]=output[2*s+1];}
 float* ptr[]={l.l.data(),l.r.data()};juce::AudioBuffer<float> view(ptr,2,count);
 NordEffectSettings fx;fx.chorusMix=c.chorus*100; // layer value is 0..1, the desktop effect takes percent
l.fx.process(view,fx);
 juce::Reverb::Parameters rp;rp.roomSize=c.size/100;rp.damping=c.damping/100;rp.width=c.width/100;setLayerReverbMix(rp,c.reverb,.4f);l.reverb.setParameters(rp);l.reverb.processStereo(ptr[0],ptr[1],count);
 l.peak=view.getMagnitude(0,count);
 l.eq.setParameters(c.low,c.mid,c.high,44100,c.lowHz,c.midHz,c.highHz,c.lowQ,c.midQ,c.highQ);
 l.gain.setTargetValue(c.gain);l.level.setTargetValue(c.level);l.pan.setTargetValue(c.pan);
 if(!l.primed){l.primed=true;if(!c.rhodes)for(auto* s:{&l.gain,&l.level,&l.pan})s->setCurrentAndTargetValue(s->getTargetValue());}
 const float f=40.f*std::pow(450.f,c.cutoff/100.f);
 const float lp=float(1-std::exp(-2*3.14159265358979323846*std::min(double(f),44100*.45)/44100));
 for(int s=0;s<count;s++){const float gain=l.gain.getNextValue()*l.level.getNextValue(),pan=l.pan.getNextValue();
  for(int ch=0;ch<2;ch++){float x=ptr[ch][s];if(c.cutoff<99.5f){l.lp[ch]+=lp*(x-l.lp[ch]);x=l.lp[ch];}else l.lp[ch]=x;
   if(c.comp>0){float& env=l.env[ch];float t=std::abs(x)>env?std::max(.0001f,c.attack):std::max(.001f,c.release);float a=float(std::exp(-1/(44100.*.001*(t*1000))));env=a*env+(1-a)*std::abs(x);float reduction=env>c.threshold?std::pow(c.threshold/env,1-1/std::max(1.f,c.ratio)):1;x*=1+(reduction*std::pow(10.f,c.makeup/20)-1)*c.comp;}else l.env[ch]=0;
   x=l.eq.process(x,ch)*gain*std::sqrt(ch==0?1-pan:1+pan);if(c.rhodes)x=ep::protectOutput(x);
   output[2*s+ch]=x/1.995262315f; // mixer adds its global +6 dB after this stage
  }
 }
}
