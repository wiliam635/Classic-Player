// Host DSP regression: exercise the same float mixer and PCM conversion as the APK.
// The JNI declarations are compile-only; no Android output stream is opened.
#include "../../app/src/main/cpp/ClassicPlayerNative.cpp"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <new>
#include "panel_fixture.h"
static bool forbidAllocation=false;
void* operator new(std::size_t n){assert(!forbidAllocation);if(auto p=std::malloc(n))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
// JNI functions are never used by the host tests.
int JNIEnv::GetArrayLength(void*){return 0;}void JNIEnv::GetFloatArrayRegion(void*,int,int,float*){}
void JNIEnv::GetIntArrayRegion(void*,int,int,int*){}short* JNIEnv::GetShortArrayElements(void*,void*){return nullptr;}
const char* JNIEnv::GetStringUTFChars(void*,void*){return nullptr;}void JNIEnv::ReleaseShortArrayElements(void*,short*,int){}
void JNIEnv::ReleaseStringUTFChars(void*,const char*){}void* JNIEnv::NewIntArray(int){return nullptr;}
void* JNIEnv::NewStringUTF(const char*){return nullptr;}void JNIEnv::SetIntArrayRegion(void*,int,int,const int*){}
static void silence(){sendAllNotesOff();for(int i=0;i<6;i++)releaseLayer(i);distributeLayerVoiceBudgets();peakCeiling.reset();}
static double renderEnergy(int frames){
    std::array<int16_t,512> out{};double sum=0;
    while(frames>0){int count=std::min(256,frames);assert(renderClassicPlayerPcm(out.data(),count,false));
        for(int i=0;i<count*2;i++){assert(std::abs((int)out[i])<=int(PeakCeiling::ceiling*32767));sum+=double(out[i])*out[i];}frames-=count;
    }return sum;
}
static void rhodes(){
    silence();++loadRequests[0];
    assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,loadRequests[0]));
    assert(engineTypes[0]==EngineType::electricPiano);assert(layerVoiceBudgets[0]==64);
    layerGains[0]=smoothedLayerGains[0]=.8f;masterGain=smoothedMasterGain=.8f;
    applyControl(64,127,0);applyNoteOn(60,100,0);applyNoteOff(60,0);
    forbidAllocation=true;
    assert(renderEnergy(4410)>1000);assert(epLayers[0]->piano.activeVoices()==1);
    applyControl(64,0,0);renderEnergy(44100);assert(epLayers[0]->piano.activeVoices()==0);
    // Channel volume and panic; transposition routing must preserve the corresponding note-off.
    applyControl(7,0,2);applyNoteOn(65,100,2);renderEnergy(44100);applyControl(120,0,2);
    assert(epLayers[0]->piano.activeVoices()==0);
    for(int note=0;note<128;note++)applyNoteOn(note,90,0);
    assert(epLayers[0]->piano.activeVoices()==64);renderEnergy(2048);
    sendAllNotesOff();assert(epLayers[0]->piano.activeVoices()==0);
    forbidAllocation=false;
    // Stale prepared motor must not replace a newer selection.
    const int stale=loadRequests[0]++;engineTypes[0]=EngineType::analog;
    assert(!Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,stale));
    assert(engineTypes[0]==EngineType::analog);
    silence();
}
static void ceiling(){
    PeakCeiling ceiling;std::array<float,512> signal{},original{};
    for(int i=0;i<512;i++)signal[i]=std::sin(i*.17f)*.8f;
    original=signal;ceiling.process(signal.data(),256,44100);
    assert(std::memcmp(signal.data(),original.data(),sizeof(signal))==0);
    signal.fill(0);signal[16]=8;signal[17]=-4;ceiling.process(signal.data(),256,44100);
    for(auto x:signal)assert(std::abs(x)<=PeakCeiling::ceiling);
    assert(std::abs(signal[16]+2*signal[17])<1e-6); // linked stereo gain
    const float reduced=ceiling.gain;signal.fill(.1f);ceiling.process(signal.data(),256,44100);
    assert(ceiling.gain>reduced&&ceiling.gain<1); // release, no pumping below threshold at startup
    ceiling.reset();signal.fill(PeakCeiling::ceiling);original=signal;ceiling.process(signal.data(),256,44100);assert(signal==original);
}
static void pitchAndChannels(){
    ep::ElectricPiano piano;piano.prepare(44100);piano.setRelease(.1);
    std::array<float,4410> plain{},bent{},reference{};
    piano.noteOn(60,.8f,1);piano.process(plain.data(),4410);piano.reset();
    piano.pitchBend(1,16383);piano.noteOn(60,.8f,1);piano.process(bent.data(),4410);
    assert(plain!=bent);piano.reset();piano.noteOn(60,.8f,1);piano.process(reference.data(),4410);assert(plain==reference);
    piano.reset();piano.sustain(true,1);piano.noteOn(60,.8f,1);piano.noteOn(60,.8f,2);piano.noteOff(60,1);piano.noteOff(60,2);
    for(int n=0;n<10;n++)piano.process(plain.data(),4410);assert(piano.activeVoices()==1);
    piano.sustain(false,1);for(int n=0;n<10;n++)piano.process(plain.data(),4410);assert(piano.activeVoices()==0);
}
static void masterTrim(){
    silence();chorusMix=1;reverbMix=0;reverbBuffer.fill(.1f);effectCursor=0;
    std::array<int16_t,32> out{};assert(renderClassicPlayerPcm(out.data(),16,false));
    const auto expected=static_cast<int16_t>(.1f*.22f*1.995262315f*32767.0f);
    for(auto sample:out)assert(sample==expected);
    chorusMix=0;reverbBuffer.fill(0);
}

static void panelEffects(){
    static_assert(cr::numParams==49);
    cr::PanelEffects fx;fx.prepare(44100);cr::Params p;
    std::array<float,256> left{},right{},reference{};
    for(int i=0;i<256;i++)left[i]=right[i]=reference[i]=.03f*std::sin(i*.12f);
    forbidAllocation=true;fx.process(left.data(),right.data(),256,p);assert(left==reference&&right==reference);
    assert(p.panRate==0);
    p.panOn=1;
    fx.process(left.data(),right.data(),256,p);assert(left==reference&&right==reference);
    p.panSync=1;fx.process(left.data(),right.data(),256,p);assert(left==reference&&right==reference);
    p.panSync=0;p.panRate=4.2f;
    fx.process(left.data(),right.data(),256,p);assert(left!=reference||right!=reference);
    p.panRate=4.2f;p.panOn=p.compOn=p.chorusOn=p.phaserOn=p.delayOn=1;p.ampType=2;p.micType=1;
    for(int n=0;n<200;n++){fx.process(left.data(),right.data(),256,p);for(int i=0;i<256;i++)assert(std::isfinite(left[i])&&std::isfinite(right[i]));}
    forbidAllocation=false;
    silence();++loadRequests[0];assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,loadRequests[0]));
    auto& e=*epLayers[0];assert(e.panel.panOn==1&&e.panel.panRate==0);const float depth=e.panel.panDepth;applyControl(1,127,0);assert(e.panel.panRate==12&&e.panel.panDepth==depth);applyControl(1,0,0);assert(e.panel.panRate==0&&e.panel.panDepth==depth);
    layerModulationEnabled[0]=false;applyControl(1,127,0);assert(e.panel.panRate==0);
    layerModulationEnabled[0]=true;applyControl(64,127,0);assert(e.pedalEnvelope>0);sendAllNotesOff();assert(e.pedalEnvelope==0);
    e.panel.panOn=e.panel.chorusOn=e.panel.delayOn=1;applyNoteOn(60,100,0);
    std::array<int16_t,2050> odd{};forbidAllocation=true;
    for(int frames:{1,255,256,257,1025})assert(renderClassicPlayerPcm(odd.data(),frames,false));
    forbidAllocation=false;
    layerReverbSend[0]=.5f;releaseLayer(0);assert(layerReverbSend[0]==.5f);
    ++loadRequests[0];assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,loadRequests[0]));assert(layerReverbSend[0]==.5f);layerReverbSend[0]=0;
    assert(hammondPresetTrim(4)<1&&hammondPresetTrim(16)>1&&hammondPresetTrim(-1)==1);
}
static void organPresets(){
    HammondLayer fresh;assert(fresh.click==.1f&&fresh.percussion==0);
    for(int preset=0;preset<(int)hammondNames.size();++preset){
        hammondLayers[0].click=.8f;hammondLayers[0].percussion=3;
        assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeSetHammondPreset(nullptr,nullptr,0,preset));
        assert(hammondLayers[0].click<=.1f&&hammondLayers[0].percussion==0);
    }
    hammondLayers[0].click=.03f;
    Java_com_classickeys_classicplayer_PolySynthEngine_nativeSetHammondPreset(nullptr,nullptr,0,0);
    assert(hammondLayers[0].click==.1f); // selecting a factory sound resets its voicing
}
extern "C" void compareB3();
extern "C" void compareRawRhodes();
extern "C" void* referenceRhodesCreate(int,const DesktopRouting*,int);
extern "C" void referenceRhodesDelete(void*);
extern "C" void referenceRhodesMidi(void*,bool,int,int);
extern "C" void referenceRhodesRender(void*,float*,int);
static void compareRhodes(){
 double maximum=0,totalError=0;long samples=0;
 for(int variant=0;variant<2;variant++)for(int preset=0;preset<7;preset++){
  silence();++loadRequests[0];assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,loadRequests[0]));
  auto& e=*epLayers[0];e.controls=ep::factoryPresets[preset];if(e.controls[5]>0){e.panel.panDepth=e.controls[5];e.controls[5]=0;}
  if(variant)densePanel(e.panel);
  DesktopRouting c;c.rhodes=true;c.gain=.8f;c.pan=.23f;c.cutoff=73;c.reverb=.32f;c.comp=.44f;c.low=1.5f;c.mid=-2;c.high=1;c.chorus=.15f;
  layerGains[0]=smoothedLayerGains[0]=c.gain;layerPan[0]=smoothedLayerPan[0]=c.pan;layerCutoff[0]=c.cutoff;layerReverbSend[0]=c.reverb;layerCompressorMix[0]=c.comp;layerChorusMix[0]=c.chorus;
  eqLow[0]=c.low;eqMid[0]=c.mid;eqHigh[0]=c.high;layerSensitivityOff[0]=false;layerVelocityCurve[0]=0;
  void* ref=referenceRhodesCreate(preset,&c,variant);std::array<int16_t,512> pcm{};std::array<float,512> expected{};
  for(int block=0;block<260;block++){
   if(block==0||block==90)for(int note:{48,60,64,67}){applyNoteOn(note,100,0);referenceRhodesMidi(ref,true,note,100);}
   if(block==60||block==150)for(int note:{48,60,64,67}){applyNoteOff(note,0);referenceRhodesMidi(ref,false,note,0);}
   assert(renderClassicPlayerPcm(pcm.data(),256,false));referenceRhodesRender(ref,expected.data(),256);
   for(int i=0;i<512;i++){double delta=scratch[i]-expected[i];maximum=std::max(maximum,std::abs(delta));totalError+=delta*delta;++samples;}
  }
  referenceRhodesDelete(ref);
 }
 std::cout<<"Rhodes native chain vs desktop logic: presets=7 panel_variants=2 max_abs="<<maximum<<" rms_error="<<std::sqrt(totalError/samples)<<" samples="<<samples<<"\n";
 assert(maximum<2e-6);
 layerPan[0]=smoothedLayerPan[0]=0;layerCutoff[0]=100;layerReverbSend[0]=layerChorusMix[0]=layerCompressorMix[0]=0;eqLow[0]=eqMid[0]=eqHigh[0]=0;silence();
}
static void nativeB3Midi(){
 silence();Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateHammond(nullptr,nullptr,0);layerGains[0]=smoothedLayerGains[0]=.8f;layerSustainEnabled[0]=true;
 layerModulationEnabled[0]=true;applyControl(1,127,0);assert(hammondLayers[0].leslie==2);applyControl(1,0,0);assert(hammondLayers[0].leslie==1);
 applyControl(64,127,0);applyNoteOn(60,100,0);applyNoteOff(60,0);forbidAllocation=true;assert(renderEnergy(4096)>1000);assert(b3Layers[0]->active());applyControl(64,0,0);renderEnergy(1024);assert(!b3Layers[0]->active());
 applyNoteOn(67,100,0);renderEnergy(256);sendAllNotesOff();assert(!b3Layers[0]->active());forbidAllocation=false;silence();
}
static void benchmark(){
 for(bool organ:{false,true}){
  silence();if(organ)Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateHammond(nullptr,nullptr,0);else{++loadRequests[0];assert(Java_com_classickeys_classicplayer_PolySynthEngine_nativeActivateElectricPiano(nullptr,nullptr,0,loadRequests[0]));}
  layerGains[0]=smoothedLayerGains[0]=.8f;layerReverbSend[0]=.25f;
  for(int note=48;note<60;note++)applyNoteOn(note,100,0);
  std::array<int16_t,512> pcm{};auto start=std::chrono::steady_clock::now();forbidAllocation=true;
  for(int block=0;block<862;block++)assert(renderClassicPlayerPcm(pcm.data(),256,false));
  forbidAllocation=false;double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
  std::cout<<(organ?"B3":"Rhodes")<<" native mixer 12 notes: render_seconds="<<wall<<" audio_seconds="<<862.*256/44100<<" realtime_ratio="<<wall/(862.*256/44100)<<"\n";
 }layerReverbSend[0]=0;silence();
}
int main(){compareB3();compareRawRhodes();compareRhodes();nativeB3Midi();benchmark();organPresets();panelEffects();ceiling();pitchAndChannels();rhodes();masterTrim();std::cout<<"PASS: +6 dB final trim, peak ceiling, neutral bypass, release, Rhodes MIDI routing, channels, pedal, pitch, 64 voices, 49 panel parameters/effects, CC1 rate, reverb reload, Hammond trim, allocation-free audio\n";}
