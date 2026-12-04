#include "ElectricPiano/AppEffects.h"
#include "ElectricPiano/ElectricPiano.h"
#include <iostream>
#include <stdexcept>
#include <cstdlib>
#include <new>
#include <memory>

static bool forbidAllocation=false;
void* operator new(std::size_t n) { if(forbidAllocation)throw std::bad_alloc();if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc(); }
void* operator new[](std::size_t n) {return ::operator new(n);}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete[](void* p) noexcept {std::free(p);}
static void check(bool b,const char* text){if(!b)throw std::runtime_error(text);}
static std::array<float,24000> render(cr::Params p,double sr=48000){
    cr::PanelEffects chain;chain.prepare(sr);std::array<float,24000> result{};float l[128],r[128];
    forbidAllocation=true;
    for(int start=0;start<int(result.size());start+=128){int n=std::min(128,int(result.size())-start);for(int i=0;i<n;++i){int t=start+i;l[i]=r[i]=t<4000?.6f*std::sin(float(t)*.057f):0;}
        chain.process(l,r,n,p);for(int i=0;i<n;++i){check(std::isfinite(l[i])&&std::isfinite(r[i]),"finite effects");result[(size_t)(start+i)]=l[i]+.25f*(r[i]-l[i]);}}
    forbidAllocation=false;return result;
}
static double energy(const std::array<float,24000>& x,int begin=0){double e=0;for(int i=begin;i<int(x.size());++i)e+=x[(size_t)i]*x[(size_t)i];return e;}
int main(){try{
    cr::Params p;const auto dry=render(p);for(int i=0;i<24000;++i)check(dry[(size_t)i]==(i<4000?.6f*std::sin(float(i)*.057f):0),"neutral exact bypass");
    for(auto member:{&cr::Params::compOn,&cr::Params::chorusOn,&cr::Params::phaserOn,&cr::Params::delayOn,&cr::Params::panOn,&cr::Params::ampType}){p={};p.panRate=4.2f;p.*member=1;auto wet=render(p);check(wet!=dry,"effect audible");}
    p={};p.compOn=1;p.compMakeup=0;check(energy(render(p))<energy(dry)*.8,"compression reduces energy");
    p={};p.delayOn=1;p.delayTime=100;check(energy(render(p),5000)>1.e-5,"echo tail");
    p={};p.ampType=1;auto condenser=render(p);p.micType=1;check(condenser!=render(p),"microphone response");
    // Change each effect parameter with its section enabled; inspect a weighted stereo sum.
    const auto sensitivity=[&](std::initializer_list<float cr::Params::*> members,cr::Params base){
        for(auto member:members){const cr::ParamInfo* info=nullptr;for(const auto& candidate:cr::paramTable)if(candidate.member==member)info=&candidate;
            check(info!=nullptr,"parameter metadata");auto low=base,high=base;low.*member=info->lo;high.*member=info->hi;
            if(render(low)==render(high))throw std::runtime_error(info->id);}
    };
    p={};p.preampOn=1;p.drive=.4f;p.envelope=.3f;p.eqMidGain=6;
    sensitivity({&cr::Params::drive,&cr::Params::envelope,&cr::Params::preampOn,&cr::Params::eqLow,&cr::Params::eqMidGain,&cr::Params::eqMidFreq,&cr::Params::eqHigh},p);
    p={};p.panOn=1;
    {auto still=p;still.panRate=0;auto off=still;off.panOn=0;check(render(still)==render(off),"rate zero switches Vari-Pan off");}
    p.panRate=4.2f;sensitivity({&cr::Params::panRate,&cr::Params::panDepth,&cr::Params::panWave,&cr::Params::panSmooth,&cr::Params::panSync},p);
    p={};p.compOn=1;sensitivity({&cr::Params::compAmount,&cr::Params::compMakeup,&cr::Params::compThresh},p);
    p={};p.chorusOn=1;sensitivity({&cr::Params::chorusRate,&cr::Params::chorusDepth,&cr::Params::chorusDelay,&cr::Params::chorusSpread,&cr::Params::chorusSync},p);
    p={};p.phaserOn=1;sensitivity({&cr::Params::phaserRate,&cr::Params::phaserDepth,&cr::Params::phaserRes,&cr::Params::phaserSpread,&cr::Params::phaserSync},p);
    p={};p.delayOn=1;sensitivity({&cr::Params::delayTime,&cr::Params::delayFeed,&cr::Params::delayMix,&cr::Params::delayPing,&cr::Params::delaySync},p);
    p={};check(cr::velocityResponse(.2f,p)==.2f,"velocity neutral");p.velCurve=5;check(cr::velocityResponse(.2f,p)>.2f,"soft velocity curve");p.velCurve=-5;check(cr::velocityResponse(.2f,p)<.2f,"hard velocity curve");p.velDepth=0;check(cr::velocityResponse(.2f,p)==1,"velocity depth");
    for(double sr:{32000.,44100.,48000.,96000.,192000.})for(bool high:{false,true}){p={};for(const auto& info:cr::paramTable)p.*(info.member)=high?info.hi:info.lo;render(p,sr);}
    // Every voicing control has an audible effect, while explicit neutral is exact.
    auto piano=std::make_unique<ep::ElectricPiano>();piano->prepare(48000);
    auto voice=[&](float tuning,float noise,float timbre,float hardness,float strike,float model){piano->reset();piano->setVoicing(tuning,noise,timbre,hardness,strike,model);std::array<float,8192> x{};forbidAllocation=true;piano->noteOn(69,.8f);piano->process(x.data(),int(x.size()));forbidAllocation=false;for(float v:x)check(std::isfinite(v),"finite voicing");return x;};
    voice(-50,-50,-12,-100,-50,0);voice(50,20,12,100,50,5);
    auto baseline=voice(0,0,0,0,0,4);check(baseline==voice(0,0,0,0,0,4),"voicing neutral repeat");
    check(baseline!=voice(50,0,0,0,0,4),"tuning");check(baseline!=voice(0,20,0,0,0,4),"mechanical noise");check(baseline!=voice(0,0,12,0,0,4),"timbre");check(baseline!=voice(0,0,0,100,0,4),"hardness");check(baseline!=voice(0,0,0,0,50,4),"strike");check(baseline!=voice(0,0,0,0,0,0),"model");
    auto frequency=[](const auto& x){double best=-1,frequency=0;for(double f=430;f<460;f+=.1){double re=0,im=0;for(size_t i=1024;i<x.size();++i){const double phase=2*cr::kPi*f*double(i)/48000;const double window=.5-.5*std::cos(2*cr::kPi*(i-1024)/double(x.size()-1024));re+=x[i]*window*std::cos(phase);im+=x[i]*window*std::sin(phase);}if(re*re+im*im>best){best=re*re+im*im;frequency=f;}}return frequency;};
    const auto tuned=voice(50,0,0,0,0,4);const double cents=1200*std::log2(frequency(tuned)/frequency(baseline));check(std::abs(cents-50)<4,"tuning in cents");
    std::cout<<"OK: neutral bypass, effects, compression, echo tail, mic, voicing, extremes, allocation guard\n";
    return 0;
}catch(const std::exception& e){forbidAllocation=false;std::cerr<<e.what()<<'\n';return 1;}}
