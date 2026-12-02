// Offline measurement utility for comparing the native Hammond with recordings. Never linked into the plugin.
// uso: render saida.wav taxa segundos notas(a,b,c) barras(9 inteiros,) percussao leslie vibrato click leakage drive level balance
#include "HammondEngine.h"
#include <fstream>
#include <sstream>
#include <iostream>
static std::vector<double> list(const std::string& text){std::vector<double> v;std::stringstream s(text);std::string item;while(std::getline(s,item,','))v.push_back(std::atof(item.c_str()));return v;}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI init;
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
