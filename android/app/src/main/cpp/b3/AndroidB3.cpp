#include "AndroidB3.h"
#include "OrganEngine.h"
struct AndroidB3::Impl {OrganEngine organ;juce::MidiBuffer midi;std::array<float,2048> l{},r{};Impl(){organ.prepare(44100,2048);midi.ensureSize(65536);}};
AndroidB3::AndroidB3():impl(std::make_unique<Impl>()){} AndroidB3::~AndroidB3()=default;
void AndroidB3::reset(){impl->organ.reset();impl->midi.clear();}
int AndroidB3::activeVoiceCount() const{return impl->organ.activeVoiceCount();}
bool AndroidB3::active() const{return impl->organ.isActive()||!impl->midi.isEmpty();}
void AndroidB3::midi(int status,int a,int b){impl->midi.addEvent(juce::MidiMessage(status,a,b),0);}
void AndroidB3::process(float* output,int frames,const Controls& c){
 OrganEngine::Params p;p.bars=c.bars;p.percussion=c.percussion?c.percussion-1:0;p.percSoft=c.soft;p.percSlow=c.slow;
 p.vibrato=c.vibrato;p.leslie=c.leslie;p.click=c.click;p.leakage=c.leak;p.drive=c.drive;p.reverb=0;p.volume=.78567f;
 p.rotaryPower=c.extra[0]>.5f;p.mics=(int)c.extra[1];p.hornSpeed=c.extra[2];p.drumSpeed=c.extra[3];p.drumGain=c.extra[4];p.distance=c.extra[5];p.reflections=c.extra[6];p.acceleration=c.extra[7];
 p.tune=c.extra[8];p.clickOff=c.extra[9];p.percLevel=c.extra[10];p.percDecay=c.extra[11];p.vibRate=c.extra[12];p.vibAmount=c.extra[13];p.hornWidth=c.extra[14];p.drumWidth=c.extra[15];p.dryLevel=c.extra[17];p.velocityFromNote=true;p.attackSeconds=c.attack;p.releaseSeconds=c.release;
 float* ptr[]={impl->l.data(),impl->r.data()};juce::AudioBuffer<float> out(ptr,2,frames);
 impl->organ.process(out,impl->midi,p);impl->midi.clear();
 for(int i=0;i<frames;++i){output[2*i]=ptr[0][i]*c.level;output[2*i+1]=ptr[1][i]*c.level;}
}
