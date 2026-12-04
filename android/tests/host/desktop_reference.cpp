// Independent reference: original sibling sources, compiled separately from Android.
#include "DesktopOrgan.h"
#include "../../app/src/main/cpp/b3/AndroidB3.h"
#include "../../app/src/main/cpp/b3/DesktopLayer.h"
#define ep desktop_ep
#include "ElectricPiano/ElectricPiano.h"
#include "ElectricPiano/Presets.h"
#include "ElectricPiano/OutputStage.h"
#undef ep
#define cr desktop_cr
#include "ElectricPiano/AppEffects.h"
#undef cr
// Keep the reference's inline DSP symbols separate from the production wrapper.
#define LayerReverb ReferenceLayerReverb
#define NordLayerEffects ReferenceNordLayerEffects
#define LayerEqState ReferenceLayerEqState
#define NordEffectSettings ReferenceNordEffectSettings
#define NordModulation ReferenceNordModulation
#define setLayerReverbMix referenceSetLayerReverbMix
#include "LayerEffects.h"
#include "../../app/src/main/cpp/ep/ElectricPiano.h"
#include <cassert>
#include <iostream>
#include <chrono>
#include "panel_fixture.h"
struct RhodesReference {
 desktop_ep::ElectricPiano piano;desktop_cr::PanelEffects effects;desktop_cr::Params panel;
 desktop_ep::Controls controls;juce::SmoothedValue<float> level,brightness,drive,depth,speed,gain,pan;
 LayerReverb reverb;NordLayerEffects layerEffects;LayerEqState eq;float tone=0;double phase=0;std::array<float,2> lowpass{},compressor{};DesktopRouting c;
 RhodesReference(int preset,const DesktopRouting& routing):c(routing){piano.prepare(44100);effects.prepare(44100);controls=desktop_ep::factoryPresets[preset];panel.panOn=1;if(controls[5]>0){panel.panDepth=controls[5];controls[5]=0;}
  for(auto* v:{&level,&brightness,&drive,&depth,&speed,&gain,&pan}){v->reset(44100,.02);v->setCurrentAndTargetValue(0);}speed.setCurrentAndTargetValue(3);
  reverb.setSampleRate(44100);layerEffects.prepare(44100);reverb.reset();
 }
};
extern "C" void* referenceRhodesCreate(int preset,const DesktopRouting* routing,int variant){auto* l=new RhodesReference(preset,*routing);if(variant)densePanel(l->panel);l->piano.setVoicing(l->panel.tuning,l->panel.mechNoise,l->panel.timbre,l->panel.hardness,l->panel.strike,l->panel.model);return l;}
extern "C" void referenceRhodesDelete(void* p){delete static_cast<RhodesReference*>(p);}
extern "C" void referenceRhodesMidi(void* p,bool on,int note,int velocity){auto& l=*static_cast<RhodesReference*>(p);if(on){l.piano.setRelease(std::pow(4.,2*l.controls[1]-1)*std::pow(2.,l.panel.damper/100.)*.1);l.piano.noteOn(note,desktop_cr::velocityResponse(velocity/127.f,l.panel),0);}else l.piano.noteOff(note,0);}
extern "C" void referenceRhodesRender(void* p,float* output,int n){auto& l=*static_cast<RhodesReference*>(p);auto& c=l.c;
 std::array<float,2048> left{},right{},gains{},pans{};
 l.level.setTargetValue(l.controls[0]);l.brightness.setTargetValue(l.controls[2]);l.drive.setTargetValue(l.controls[3]);l.depth.setTargetValue(l.controls[5]);l.speed.setTargetValue(.5f+11.5f*l.controls[4]);l.gain.setTargetValue(c.gain);l.pan.setTargetValue(c.pan);
 for(int s=0;s<n;s++){float x=0;l.piano.process(&x,1);x*=desktop_ep::outputCalibration;x*=desktop_cr::dbToGain(l.panel.level)*(l.panel.volume/.75f);
  float d=l.drive.getNextValue();if(d>0)x=std::tanh(x*(1+4*d))/(1+2*d);float brightness=l.brightness.getNextValue();float a=1.f-float(std::exp(-2*3.14159265358979323846*(500*std::pow(30.f,brightness))/44100));l.tone+=a*(x-l.tone);x=l.tone;
  float depth=l.depth.getNextValue();l.phase+=l.speed.getNextValue()/44100.0;l.phase-=std::floor(l.phase);float pan=depth*std::sin(2*3.14159265358979323846*l.phase);left[s]=x*(1-pan);right[s]=x*(1+pan);gains[s]=l.gain.getNextValue()*l.level.getNextValue();pans[s]=l.pan.getNextValue();
 }
 for(int start=0;start<n;start+=256)l.effects.process(left.data()+start,right.data()+start,std::min(256,n-start),l.panel);
 float* ptr[]={left.data(),right.data()};juce::AudioBuffer<float> view(ptr,2,n);NordEffectSettings fx;fx.chorusMix=c.chorus*100;l.layerEffects.process(view,fx);
 juce::Reverb::Parameters rp;rp.roomSize=c.size/100;rp.damping=c.damping/100;rp.width=c.width/100;setLayerReverbMix(rp,c.reverb,.4f);l.reverb.setParameters(rp);l.reverb.processStereo(ptr[0],ptr[1],n);
 l.eq.setParameters(c.low,c.mid,c.high,44100,c.lowHz,c.midHz,c.highHz,c.lowQ,c.midQ,c.highQ);
 for(int s=0;s<n;s++)for(int ch=0;ch<2;ch++){float x=ptr[ch][s];if(c.cutoff<99.5f){float f=40.f*std::pow(450.f,c.cutoff/100);float a=float(1-std::exp(-2*3.14159265358979323846*std::min(double(f),44100*.45)/44100));l.lowpass[ch]+=a*(x-l.lowpass[ch]);x=l.lowpass[ch];}
  if(c.comp>0){float& env=l.compressor[ch];float t=std::abs(x)>env?std::max(.1f,c.attack*1000):std::max(1.f,c.release*1000);float a=float(std::exp(-1/(44100*.001*t)));env=a*env+(1-a)*std::abs(x);float reduction=env>c.threshold?std::pow(c.threshold/env,1-1/std::max(1.f,c.ratio)):1;x*=1+(reduction*std::pow(10.f,c.makeup/20)-1)*c.comp;}
  x=l.eq.process(x,ch)*gains[s]*std::sqrt(ch==0?1-pans[s]:1+pans[s]);output[2*s+ch]=desktop_ep::protectOutput(x)/1.995262315f;
 }
}
extern "C" void compareB3(){double error=0,energy=0;int scenarios=0;
 for(int scenario=0;scenario<18;scenario++){AndroidB3 android;DesktopOrgan desktop;desktop.prepare(44100,2048);AndroidB3::Controls c;c.bars={8,8,7,6,8,5,4,3,2};c.drive=scenario%3*.45f;c.vibrato=scenario%7;c.percussion=scenario%3==0?0:scenario%3+1;c.leslie=scenario%3;c.soft=scenario%2;c.slow=scenario%2;c.level=1;
  c.extra={1,float(scenario%3),.3f,.7f,.6f,.8f,.2f,.9f,.52f,.4f,.65f,.8f,.4f,.7f,.3f,.8f,.5f,.2f};
  DesktopOrgan::Params p;p.bars=c.bars;p.rotaryPower=c.extra[0]>.5f;p.mics=(int)c.extra[1];p.hornSpeed=c.extra[2];p.drumSpeed=c.extra[3];p.drumGain=c.extra[4];p.distance=c.extra[5];p.reflections=c.extra[6];p.acceleration=c.extra[7];p.tune=c.extra[8];p.clickOff=c.extra[9];p.percLevel=c.extra[10];p.percDecay=c.extra[11];p.vibRate=c.extra[12];p.vibAmount=c.extra[13];p.hornWidth=c.extra[14];p.drumWidth=c.extra[15];p.dryLevel=c.extra[17];p.drive=c.drive;p.click=c.click;p.leakage=c.leak;p.vibrato=c.vibrato;p.percussion=c.percussion?c.percussion-1:0;p.leslie=c.leslie;p.percSoft=c.soft;p.percSlow=c.slow;p.reverb=0;p.volume=.78567f;p.velocityFromNote=true;
  std::array<float,512> actual{};std::array<float,256> left{},right{};float* ptr[]={left.data(),right.data()};juce::AudioBuffer<float> out(ptr,2,256);
  for(int block=0;block<180;block++){juce::MidiBuffer midi;
   for(int note:{48,60,64,67}){if(block==0){android.midi(0x90,note,100);midi.addEvent(juce::MidiMessage::noteOn(1,note,(juce::uint8)100),0);}if(block==100){android.midi(0x80,note,0);midi.addEvent(juce::MidiMessage::noteOff(1,note),0);}}
   if(block==30||block==110){int value=block==30?127:0;android.midi(0xb0,64,value);midi.addEvent(juce::MidiMessage::controllerEvent(1,64,value),0);}
   if(block==40){android.midi(0xb0,11,80);midi.addEvent(juce::MidiMessage::controllerEvent(1,11,80),0);}
   if(block==70){c.leslie=p.leslie=2;c.drive=p.drive=.7f;}
   android.process(actual.data(),256,c);desktop.process(out,midi,p);for(int s=0;s<256;s++){error=std::max(error,double(std::abs(actual[2*s]-left[s])));error=std::max(error,double(std::abs(actual[2*s+1]-right[s])));energy+=left[s]*left[s]+right[s]*right[s];}
  }++scenarios;
 }assert(energy>1&&error<1e-7);std::cout<<"B3 desktop core: scenarios="<<scenarios<<" max_abs="<<error<<" energy="<<energy<<"\n";
}

extern "C" void compareRawRhodes(){double maximum=0;long samples=0;
 for(double rate:{32000.,44100.,48000.,96000.,192000.}){ep::ElectricPiano android;desktop_ep::ElectricPiano desktop;android.prepare(rate);desktop.prepare(rate);
  {android.setVoicing(12,3,2,15,-10,2);desktop.setVoicing(12,3,2,15,-10,2);android.setRelease(1.7);desktop.setRelease(1.7);}
  std::array<float,127> a{},b{};
  for(int block=0;block<90;block++){
   if(block==0)for(int note:{36,60,64,67,96}){android.noteOn(note,.73f,0);desktop.noteOn(note,.73f,0);}
   if(block==30){android.sustain(true,0);desktop.sustain(true,0);for(int note:{36,60,64,67,96}){android.noteOff(note,0);desktop.noteOff(note,0);}}
   if(block==55){android.sustain(false,0);desktop.sustain(false,0);}
   android.process(a.data(),127);desktop.process(b.data(),127);for(int i=0;i<127;i++){maximum=std::max(maximum,double(std::abs(a[i]-b[i])));++samples;}
  }
 }assert(maximum==0);std::cout<<"Rhodes raw desktop core: rates=32000,44100,48000,96000,192000 max_abs="<<maximum<<" samples="<<samples<<"\n";
}
