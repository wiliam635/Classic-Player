// Offline measurement utility. Never linked into the audio plugin.
#include "ElectricPiano/ElectricPiano.h"
#include <fstream>
#include <vector>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <cmath>
int main(int argc,char** argv){try{
    ep::ElectricPiano piano;
    if((argc==3||argc==4)&&std::string(argv[1])=="--batch"){
        if(argc==4&&!piano.loadParameters(argv[3]))return 2;
        std::ofstream file(argv[2],std::ios::binary);if(!file)return 2;
        for(double rate:{44100.,48000.,96000.}){piano.prepare(rate);std::vector<float> audio(size_t(rate*1.5));
            for(int note=71;note<=108;++note)for(float velocity:{.2f,.63f,1.f}){piano.reset();piano.noteOn(note,velocity);
                piano.process(audio.data(),int(audio.size()));file.write(reinterpret_cast<const char*>(audio.data()),std::streamsize(audio.size()*sizeof(float)));}}
        return file?0:2;
    }
    if(argc!=7){std::cerr<<"nota velocity segundos saida.wav taxa parametros.json; ou --batch saida.bin\n";return 1;}
    std::string error;if(std::string(argv[6])!="-"&&!piano.loadParameters(argv[6],&error)){std::cerr<<error;return 2;}
    const double rate=std::atof(argv[5]),duration=std::atof(argv[3]);
    if(!std::isfinite(duration)||duration<=0||duration>120)return 2;
    piano.prepare(rate);std::vector<float> audio(size_t(duration*rate));piano.noteOn(std::atoi(argv[1]),std::atof(argv[2]));piano.process(audio.data(),int(audio.size()));
    std::ofstream file(argv[4],std::ios::binary);if(!file)return 2;
    const auto u=[&](uint32_t value,int bytes){for(int i=0;i<bytes;++i)file.put(char(value>>(i*8)));};
    file.write("RIFF",4);u(uint32_t(36+audio.size()*4),4);file.write("WAVEfmt ",8);u(16,4);u(3,2);u(1,2);
    u(uint32_t(rate),4);u(uint32_t(rate)*4,4);u(4,2);u(32,2);file.write("data",4);u(uint32_t(audio.size()*4),4);
    file.write(reinterpret_cast<const char*>(audio.data()),std::streamsize(audio.size()*sizeof(float)));return file?0:2;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
