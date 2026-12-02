#include "LayerMix.h"
#include "ElectricPiano/Presets.h"
#include "ElectricPiano/ElectricPiano.h"
#include <iostream>
#include <stdexcept>
#include <vector>
#include <string>
#include <memory>
static void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
int main(int argc,char** argv){try{
    const std::string mode=argc>1?argv[1]:"all";
    if(mode=="all"||mode=="pan"){
        check(LayerMix::panText(0)=="C" && LayerMix::panText(-50)=="L50" && LayerMix::panText(30)=="R30", "pan readout");
        check(LayerMix::panText(-1000)=="L100" && LayerMix::panText(1000)=="R100", "pan readout limits");
        check(LayerMix::panText(.1)=="C", "rounded centre");
        // Render actual piano, then measure the same final gains used by the mixer.
        auto piano=std::make_unique<ep::ElectricPiano>();piano->prepare(48000);piano->noteOn(60,.8f);
        std::vector<float> audio(48000);piano->process(audio.data(),int(audio.size()));
        double dry=0;for(float x:audio)dry+=x*x;check(dry>0,"piano silent");
        for(float pan:{-1.f,0.f,1.f}){double energy[2]{};
            for(float x:audio)for(int ch=0;ch<2;++ch){const auto v=x*LayerMix::panGain(pan,ch);energy[ch]+=v*v;}
            check(std::abs((energy[0]+energy[1])/(2*dry)-1)<1e-6,"constant power");
            if(pan==0)check(LayerMix::panGain(pan,0)==1&&LayerMix::panGain(pan,1)==1,"centre unity");
            if(pan==-1)check(energy[1]==0,"left isolation");if(pan==1)check(energy[0]==0,"right isolation");}
        for(double hz:{.5,3.,12.})for(float depth:{0.f,.5f,1.f}){
            float previous=1;
            for(int s=0;s<96000;++s){auto v=LayerMix::autoPan(1.,s*hz/48000.,depth);
                check(std::abs((v[0]+v[1])*.5f-1)<2e-7,"mono compatibility");
                if(s)check(std::abs(v[0]-previous)<.002,"sine continuity");previous=v[0];}}
    }
    if(mode=="all"||mode=="presets"){
        for(size_t i=0;i<ep::factoryPresets.size();++i){auto& c=ep::factoryPresets[i];check(c[1]==0,"release default");
            for(float v:c)check(std::isfinite(v)&&v>=0&&v<=1,"preset range");
            for(size_t j=0;j<i;++j)check(c!=ep::factoryPresets[j],"duplicate presets");}
        check(ep::factoryPresets[0][5]==0,"default pan depth");
    }
    if(mode=="all"||mode=="timbre"){
        check(LayerMix::stepIndex(0,-1,7)==6,"previous wrap");check(LayerMix::stepIndex(6,1,7)==0,"next wrap");
        check(LayerMix::stepIndex(-1,-1,7)==6&&LayerMix::stepIndex(-1,1,7)==0,"custom preset navigation");
        const std::vector<std::string> pianos {"Piano A.npno", "Piano B.npno", "Piano C.npno"};
        const std::vector<std::string> samples {"Sample A.nsmp", "Sample B.nsmp3"};
        check(LayerMix::libraryStepIndex(pianos, std::string("Piano C.npno"), 1)==0, "NPNO wrap next");
        check(LayerMix::libraryStepIndex(pianos, std::string("Piano A.npno"), -1)==2, "NPNO wrap previous");
        check(LayerMix::libraryStepIndex(samples, std::string("Sample B.nsmp3"), 1)==0, "NSMP category wrap");
        check(LayerMix::libraryStepIndex(pianos, std::string(), 1)==0, "unloaded starts first");
        check(LayerMix::libraryStepIndex(pianos, std::string("external.npno"), -1)==2, "external starts last");
        check(LayerMix::libraryStepIndex(pianos, pianos[1], 8)==0, "accumulated MIDI steps");
        auto pending = pianos[LayerMix::libraryStepIndex(pianos, pianos[0], 1)];
        pending = pianos[LayerMix::libraryStepIndex(pianos, pending, 1)];
        check(pending==pianos[2], "rapid clicks use pending target");
        check(LayerMix::libraryStepIndex(std::vector<std::string>{}, std::string(), 1)==0, "empty category");
        check(LayerMix::libraryStepIndex(std::vector<std::string>{"one"}, std::string("one"), -100)==0, "single item category");
        check(LayerMix::stepIndex(2,1,32)==3,"analog next");check(LayerMix::stepIndex(0,1,0)==0,"empty list");
    }
    if(mode=="all"||mode=="outputs"){
        float centred=0,cancelled=0;
        LayerMix::addMono(centred,.75f,.75f);LayerMix::addMono(cancelled,1.f,-1.f);
        check(centred==.75f&&cancelled==0,"mono unity and phase cancellation");
        bool active[9]{true,true,true,true};
        for(int channels : {2,8,18})for(int ch=0;ch<channels;++ch){
            const auto r=LayerMix::route(9+ch,true,channels,active,9);
            check(r.bus==0&&r.channel==ch,"physical mono route");
            float out[18]{};
            LayerMix::addMono(out[r.channel],.25f,.75f);
            check(out[ch]==.5f,"arithmetic mono level");
            LayerMix::addMono(out[r.channel],.25f,.75f);
            for(int other=0;other<18;++other)check(out[other]==(other==ch?1.f:0.f),"sum and isolation");
        }
        for(int value=0;value<9;++value)check(LayerMix::validOutput(value)==value,"legacy encoding");
        check(LayerMix::validOutput(-1)==0&&LayerMix::validOutput(27)==0,"invalid encoding");
        check(LayerMix::route(11,false,2,active,9).bus==1,"extra mono bus");
        active[1]=false;
        const auto fallback=LayerMix::route(11,false,2,active,9);
        check(fallback.bus==0&&fallback.channel==-1,"disabled mono fallback");
        for(int channels=0;channels<=22;++channels)
            check(LayerMix::outputPairs(channels)==std::clamp(channels/2,1,9),"standalone output pairs");
        check(LayerMix::outputPairs(4)==2 && LayerMix::outputPairs(6)==3,"pairs 3-4 and 5-6");
        bool enabled[9]{true,true};float buses[9]{};
        buses[LayerMix::destination(1,enabled,9)]+=.25f;
        check(buses[0]==0&&buses[1]==.25f,"bus isolation");
        enabled[1]=false;check(LayerMix::destination(1,enabled,9)==0,"disabled fallback");
        check(LayerMix::destination(0,enabled,9)==0,"default route");
        enabled[8]=true;check(LayerMix::destination(8,enabled,9)==8,"sparse bus");
        check(LayerMix::destination(12,enabled,9)==0,"invalid route");
    }
    std::cout<<"OK: "<<mode<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
