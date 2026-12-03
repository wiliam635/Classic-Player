// Offline measurement utility for comparing the native Hammond with recordings. Never linked into the plugin.
// uso: render saida.wav taxa segundos notas(a,b,c) barras(9 inteiros,) percussao leslie vibrato click leakage drive level balance
#include "HammondEngine.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <cmath>
static std::vector<double> list(const std::string& text){std::vector<double> v;std::stringstream s(text);std::string item;while(std::getline(s,item,','))v.push_back(std::atof(item.c_str()));return v;}

// Varredura de presets e parametros: imprime pico, RMS, oscilacao de pan e falhas (NaN, silencio, estouro).
struct Metrics{float peak=0,rms=0,panLo=9,panHi=-9;bool bad=false;};
static Metrics measure(HammondEngine::Config config,const std::vector<int>& notes,double rate=48000){
    config=HammondEngine::validated(config);const int block=256,total=int(rate*3);
    HammondEngine engine;engine.prepare(rate,block);
    std::array<HammondEngine::Config,HammondEngine::layerCount> configs;configs.fill(config);
    for(auto& c:configs)c.routing.enabled=false;configs[0].routing.enabled=true;
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
    for(int n:notes)midi.addEvent(juce::MidiMessage::noteOn(1,n,1.0f),0);
    Metrics m;double sum=0;long count=0;
    for(int done=0;done<total;done+=block){
        audio.clear();engine.process(audio,midi,configs);midi.clear();
        double el=0,er=0;
        for(int i=0;i<block;++i){const float l=audio.getSample(0,i),r=audio.getSample(1,i);
            if(!std::isfinite(l)||!std::isfinite(r))m.bad=true;
            m.peak=std::max({m.peak,std::abs(l),std::abs(r)});sum+=.5*(l*l+r*r);++count;el+=l*l;er+=r*r;}
        if(done>total/3&&el+er>1e-12){const float p=float((er-el)/(er+el));m.panLo=std::min(m.panLo,p);m.panHi=std::max(m.panHi,p);}
    }
    m.rms=float(std::sqrt(sum/std::max(1L,count)));return m;
}
static void report(const std::string& name,const Metrics& m,int& problems){
    const float peakDb=20*std::log10(std::max(1e-9f,m.peak)),rmsDb=20*std::log10(std::max(1e-9f,m.rms));
    const bool flag=m.bad||m.peak>1.f||rmsDb<-70;problems+=flag;
    std::printf("%-34s pico %6.1f dB  rms %6.1f dB  pan %+.2f..%+.2f %s\n",name.c_str(),peakDb,rmsDb,m.panLo,m.panHi,flag?"  <== PROBLEMA":"");
}
static int sweep(){
    int problems=0;const std::vector<int> chord {48,52,55,60};
    const auto names=HammondEngine::presetNames();
    for(int p=0;p<names.size();++p)for(int les=0;les<3;++les){auto c=HammondEngine::preset(p);c.leslie=les;
        report(names[p].toStdString()+" L"+std::to_string(les),measure(c,chord),problems);}
    auto base=HammondEngine::preset(0);base.leslie=1;
    for(float v:{0.f,.25f,.5f,.75f,1.f}){auto c=base;c.level=v;report("level "+std::to_string(v),measure(c,chord),problems);}
    for(float v:{0.f,.5f,1.f}){auto c=base;c.drive=v;report("drive "+std::to_string(v),measure(c,chord),problems);}
    for(float v:{0.f,.5f,1.f}){auto c=base;c.click=v;report("click "+std::to_string(v),measure(c,chord),problems);}
    for(float v:{0.f,.5f,1.f}){auto c=base;c.leakage=v;report("leakage "+std::to_string(v),measure(c,chord),problems);}
    for(float v:{0.f,.5f,1.f}){auto c=base;c.leslieBalance=v;report("balance "+std::to_string(v),measure(c,chord),problems);}
    for(int v=0;v<=6;++v){auto c=base;c.vibrato=v;report("vibrato "+std::to_string(v),measure(c,chord),problems);}
    for(int v:{0,2,3}){auto c=base;c.percussion=v;report("percussao "+std::to_string(v),measure(c,chord),problems);}
    for(int b=0;b<9;++b){auto c=base;c.bars={};c.bars[(size_t)b]=8;report("so barra "+std::to_string(b+1),measure(c,chord),problems);}
    {auto c=base;c.bars={8,8,8,8,8,8,8,8,8};c.drive=1;c.level=1;report("TUDO no maximo",measure(c,{36,48,52,55,60,64,67,72}),problems);}
    std::printf("problemas: %d\n",problems);return problems?3:0;
}

int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI init;
    if(argc==2&&std::string(argv[1])=="sweep")return sweep();
    if(argc!=14){std::cerr<<"saida.wav taxa segundos notas barras percussao leslie vibrato click leakage drive level balance\n";return 1;}
    const double rate=std::atof(argv[2]),seconds=std::atof(argv[3]);
    const auto notes=list(argv[4]),bars=list(argv[5]);
    if(bars.size()!=9||notes.empty()||seconds<=0||seconds>30)return 2;
    HammondEngine::Config config;
    for(int i=0;i<9;++i)config.bars[(size_t)i]=int(bars[(size_t)i]);
    config.percussion=std::atoi(argv[6]);config.leslie=std::atoi(argv[7]);config.vibrato=std::atoi(argv[8]);
    config.click=float(std::atof(argv[9]));config.leakage=float(std::atof(argv[10]));config.drive=float(std::atof(argv[11]));
    config.level=float(std::atof(argv[12]));config.leslieBalance=float(std::atof(argv[13]));
    config=HammondEngine::validated(config);
    const int block=256,total=int(rate*seconds);
    std::vector<float> left,right;
    for(double note:notes){
        HammondEngine engine;engine.prepare(rate,block);
        std::array<HammondEngine::Config,HammondEngine::layerCount> configs;configs.fill(config);
        for(auto& c:configs)c.routing.enabled=false;
        configs[0].routing.enabled=true;
        juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1,int(note),1.0f),0);
        for(int done=0;done<total;done+=block){
            const int n=std::min(block,total-done);audio.clear();engine.process(audio,midi,configs);midi.clear();
            for(int i=0;i<n;++i){left.push_back(audio.getSample(0,i));right.push_back(audio.getSample(1,i));}
        }
    }
    std::ofstream file(argv[1],std::ios::binary);if(!file)return 2;
    const auto u=[&](uint32_t value,int bytes){for(int i=0;i<bytes;++i)file.put(char(value>>(i*8)));};
    const uint32_t frames=uint32_t(left.size());
    file.write("RIFF",4);u(36+frames*8,4);file.write("WAVEfmt ",8);u(16,4);u(3,2);u(2,2);u(uint32_t(rate),4);u(uint32_t(rate)*8,4);u(8,2);u(32,2);
    file.write("data",4);u(frames*8,4);
    for(uint32_t i=0;i<frames;++i){file.write(reinterpret_cast<const char*>(&left[i]),4);file.write(reinterpret_cast<const char*>(&right[i]),4);}
    return file?0:2;
}
