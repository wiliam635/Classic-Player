#include "ElectricPianoEngine.h"
#include "ElectricPiano/OutputStage.h"
#include "LayerMix.h"
#include <cmath>

namespace { constexpr double pi=3.14159265358979323846; }
ElectricPianoEngine::Config ElectricPianoEngine::validated(Config c)
{
    for(auto& x:c.controls)x=std::isfinite(x)?juce::jlimit(0.f,1.f,x):0.f;
    for(const auto& p:cr::paramTable) { auto& v=c.panel.*(p.member); v=std::isfinite(v)?juce::jlimit(p.lo,p.hi,v):p.def; if(p.step>0)v=std::round(v); }
    for(size_t i=0;i<c.cc.size();++i){
        if(c.cc[i]<0||c.cc[i]>=120||c.cc[i]==64)c.cc[i]=-1;
        c.channel[i]=juce::jlimit(0,16,c.channel[i]);
    }
    c.learning=juce::jlimit(-1,Config::controlCount-1,c.learning);c.preset=juce::jlimit(-1,6,c.preset);
    if(c.preset>=0){ // still the factory sound?
        Config factory;applyPreset(factory,c.preset);
        if(c.controls!=factory.controls)c.preset=-1;
        else for(const auto& p:cr::paramTable)if(std::abs(c.panel.*(p.member)-factory.panel.*(p.member))>1e-5f){c.preset=-1;break;}
    }
    return c;
}
juce::ValueTree ElectricPianoEngine::save(const Config& source,int layer)
{
    const auto c=validated(source);juce::ValueTree t("ElectricPiano");t.setProperty("layer",layer,nullptr);
    t.setProperty("version",3,nullptr);t.setProperty("preset",c.preset,nullptr);
    for(int i=0;i<6;++i){t.setProperty("control"+juce::String(i),c.controls[(size_t)i],nullptr);
        t.setProperty("cc"+juce::String(i),c.cc[(size_t)i],nullptr);
        t.setProperty("channel"+juce::String(i),c.channel[(size_t)i],nullptr);}
    for(const auto& p:cr::paramTable)t.setProperty(p.id,c.panel.*(p.member),nullptr);
    for(int i=6;i<Config::controlCount;++i){t.setProperty("cc"+juce::String(i),c.cc[(size_t)i],nullptr);t.setProperty("channel"+juce::String(i),c.channel[(size_t)i],nullptr);}
    return t;
}
ElectricPianoEngine::Config ElectricPianoEngine::restore(const juce::ValueTree& t)
{
    Config c;c.panel=cr::Params{}; // saved states keep Vari-Pan off unless they say otherwise
    const bool modern=int(t.getProperty("version",1))>=2;
    c.preset=t.getProperty("preset",-1);
    for(int i=0;i<(modern?6:4);++i){
        c.controls[(size_t)i]=t.getProperty("control"+juce::String(i),c.controls[(size_t)i]);
        c.cc[(size_t)i]=t.getProperty("cc"+juce::String(i),-1);
        c.channel[(size_t)i]=t.getProperty("channel"+juce::String(i),0);}

    for(const auto& p:cr::paramTable)c.panel.*(p.member)=t.getProperty(p.id,c.panel.*(p.member));
    for(int i=6;i<Config::controlCount;++i){c.cc[(size_t)i]=t.getProperty("cc"+juce::String(i),-1);c.channel[(size_t)i]=t.getProperty("channel"+juce::String(i),0);}
    return validated(c);
}
void ElectricPianoEngine::prepare(double rate,int block)
{
    sampleRate=juce::jlimit(32000.,192000.,rate);scratch.setSize(2,std::max(1,block));faders.setSize(2,std::max(1,block));
    for(int i=0;i<layerCount;++i){auto& l=layers[(size_t)i];l.piano.prepare(sampleRate);
        l.panelEffects.prepare(sampleRate);
        l.effects.prepare(sampleRate);l.reverb.setSampleRate(sampleRate);unload(i);}
}
void ElectricPianoEngine::unload(int i)
{
    auto& l=layers[(size_t)i];l.piano.reset();for(auto& ch:l.notes)ch.fill(-1);
    l.volume.fill(1);l.expression.fill(1);
    for(auto& g:l.channelGain){g.reset(sampleRate,.02);g.setCurrentAndTargetValue(1);}
    for(auto* g:{&l.gain,&l.pan,&l.level,&l.brightness,&l.drive,&l.depth}){g->reset(sampleRate,.02);g->setCurrentAndTargetValue(0);}
    l.speed.reset(sampleRate,.02);l.speed.setCurrentAndTargetValue(3.f);
    l.panelEffects.reset();l.pedalEnvelope=0;l.pedal.fill(false);
    l.phase=0;l.tone=0;l.lowpass={};l.compressor={};
    l.eq.reset();l.effects.reset();l.reverb.reset();l.enabled=false;l.tailPending=false;l.quietSamples=0;peaks[(size_t)i].store(0);
}
void ElectricPianoEngine::stopAllSounds(){for(int i=0;i<layerCount;++i)unload(i);}
void ElectricPianoEngine::message(int i,const juce::MidiMessage& m,Config& c)
{
    if(c.routing.midiChannel!=0&&!m.isForChannel(c.routing.midiChannel))return;
    auto& l=layers[(size_t)i];const int ch=juce::jlimit(0,15,m.getChannel()-1);
    if(m.isController()){
        const int cc=m.getControllerNumber(),v=m.getControllerValue();
        if(cc==64){const bool down=c.routing.sustainEnabled&&sustainPedalValue(v)>=64;if(down!=l.pedal[(size_t)ch]){l.pedalEnvelope=c.panel.pedalNoise*.008f;l.pedal[(size_t)ch]=down;}l.piano.sustain(down,ch);return;}
        if(cc==120){l.piano.allNotesOff(ch,true);l.notes[(size_t)ch].fill(-1);return;}
        if(cc==123){for(auto& n:l.notes[(size_t)ch]){if(n>=0)l.piano.noteOff(n,ch);n=-1;}return;}
        if(cc==121){l.piano.sustain(false,ch);l.volume[(size_t)ch]=l.expression[(size_t)ch]=1;return;}
        if(cc>=120)return;
        if(cc==11&&(c.routing.nordMorph.volume.pedal!=0||c.routing.nordMorph.cutoff.pedal!=0))return;
        if(c.learning>=0){for(size_t k=0;k<c.cc.size();++k)if(c.cc[k]==cc&&c.channel[k]==ch+1)c.cc[k]=-1;
            c.cc[(size_t)c.learning]=cc;c.channel[(size_t)c.learning]=ch+1;c.learning=-1;}
        bool mapped=false;for(size_t k=0;k<c.cc.size();++k)if(c.cc[k]==cc&&(c.channel[k]==0||c.channel[k]==ch+1)){
            if(k<6)c.controls[k]=v/127.f;else {const auto& p=cr::paramTable[k-6];float value=p.lo+(p.hi-p.lo)*v/127.f;c.panel.*(p.member)=p.step>0?std::round(value):value;}c.preset=-1;mapped=true;}
        if(!mapped){if(cc==1&&c.routing.modulationEnabled){ // mod wheel = Vari-Pan rate
                for(const auto& p:cr::paramTable)if(juce::String(p.id)=="panRate"){c.panel.panRate=p.lo+(p.hi-p.lo)*v/127.f;c.preset=-1;}}if(cc==7&&!c.routing.ignoreChannelVolumeCC7)l.volume[(size_t)ch]=v/127.f;if(cc==11&&!c.routing.ignoreChannelVolumeCC11)l.expression[(size_t)ch]=v/127.f;}
        return;
    }
    if(!m.isNoteOnOrOff())return;
    const int note=m.getNoteNumber();
    if(m.isNoteOff()){auto& n=l.notes[(size_t)ch][(size_t)note];if(n>=0)l.piano.noteOff(n,ch);n=-1;return;}
    if(!m.isNoteOn()||note<c.routing.lowNote||note>c.routing.highNote||!c.routing.acceptsVelocity(m.getVelocity()))return;
    auto& n=l.notes[(size_t)ch][(size_t)note];if(n>=0)l.piano.noteOff(n,ch);
    n=juce::jlimit(0,127,note+noteShift(c.routing.octave));
    l.piano.setRelease(std::pow(4.,2*c.controls[1]-1)*std::pow(2.,c.panel.damper/100.)*std::max(.1,layerReleaseSeconds(c.routing.release)/.2));
    float velocity=c.routing.velocitySensitivityOff?100.f/127.f:m.getFloatVelocity();
    if(!c.routing.velocitySensitivityOff){
        if(c.routing.velocityCurve==1)velocity=std::sqrt(velocity);
        else if(c.routing.velocityCurve==2)velocity*=velocity;
        else if(c.routing.velocityCurve==4)velocity=c.routing.velocityTable[(size_t)m.getVelocity()]/127.f;
    }
    velocity=cr::velocityResponse(velocity,c.panel);
    l.piano.noteOn(n,velocity*c.routing.nordSplit.gain(note),ch);
}
void ElectricPianoEngine::process(juce::AudioBuffer<float>& mainOutput,const juce::MidiBuffer& host,
    std::array<Config,layerCount>& configs,const std::array<juce::MidiBuffer,layerCount>* routed)
{
    juce::ScopedNoDenormals noDenormals;
    for(int i=0;i<layerCount;++i){auto& c=configs[(size_t)i];auto& l=layers[(size_t)i];
        auto& out=c.routing.mixDestination ? *c.routing.mixDestination : mainOutput;
        if(!c.routing.enabled){if(l.enabled)unload(i);continue;}l.enabled=true;
        const juce::MidiBuffer empty;const auto& local=routed?(*routed)[(size_t)i]:empty;
        auto hi=host.cbegin(),li=local.cbegin();
        if(!c.routing.sustainEnabled)for(int ch=0;ch<16;++ch)l.piano.sustain(false,ch);
        const auto targets=[&]{l.piano.setVoicing(c.panel.tuning,c.panel.mechNoise,c.panel.timbre,c.panel.hardness,c.panel.strike,c.panel.model);l.piano.setRelease(std::pow(4.,2*c.controls[1]-1)*std::pow(2.,c.panel.damper/100.)*std::max(.1,layerReleaseSeconds(c.routing.release)/.2));
            l.gain.setTargetValue(c.routing.gain);l.pan.setTargetValue(c.routing.pan);
            l.level.setTargetValue(c.controls[0]);l.brightness.setTargetValue(c.controls[2]);l.drive.setTargetValue(c.controls[3]);
            l.depth.setTargetValue(c.controls[5]);l.speed.setTargetValue(.5f+11.5f*c.controls[4]);
            for(size_t ch=0;ch<16;++ch)l.channelGain[ch].setTargetValue(l.volume[ch]*l.expression[ch]);};
        targets();
        if(!l.tailPending&&l.piano.activeVoices()==0&&host.isEmpty()&&local.isEmpty()){
            peaks[(size_t)i].store(0,std::memory_order_relaxed);continue;
        }
        // Fixed chunks also handle hosts that exceed their advertised block size.
        float peak=0,effectPeak=0;
        for(int start=0;start<out.getNumSamples();start+=scratch.getNumSamples()){
            const int count=std::min(scratch.getNumSamples(),out.getNumSamples()-start);scratch.clear();
            for(int s=0;s<count;++s){const int pos=start+s;bool event=false;
                while(hi!=host.cend()&&(*hi).samplePosition<=pos){const auto metadata=*hi;if(metadata.numBytes<=3)message(i,metadata.getMessage(),c);++hi;event=true;}
                while(li!=local.cend()&&(*li).samplePosition<=pos){const auto metadata=*li;if(metadata.numBytes<=3)message(i,metadata.getMessage(),c);++li;event=true;}
                if(event)targets();
                for(int ch=0;ch<16;++ch)l.piano.setChannelGain(ch,l.channelGain[(size_t)ch].getNextValue());
                faders.setSample(0,s,l.gain.getNextValue()*l.level.getNextValue());
                faders.setSample(1,s,juce::jlimit(-1.f,1.f,l.pan.getNextValue()));
                float x=0;l.piano.process(&x,1);x*=ep::outputCalibration;
                if(l.pedalEnvelope>1.e-8f){x+=l.noise.next()*l.pedalEnvelope;l.pedalEnvelope*=float(std::exp(-1./(.012*sampleRate)));}
                x*=cr::dbToGain(c.panel.level)*(c.panel.volume/.75f);
                const float drive=l.drive.getNextValue();if(drive>0)x=std::tanh(x*(1+4*drive))/(1+2*drive);
                const float brightness=l.brightness.getNextValue();
                const float coefficient=1.f-float(std::exp(-2*pi*(500*std::pow(30.f,brightness))/sampleRate));
                l.tone+=coefficient*(x-l.tone);x=l.tone;
                // Opposed sine gains preserve the mono sum exactly; smoothing prevents clicks.
                const float depth=l.depth.getNextValue();l.phase+=l.speed.getNextValue()/sampleRate;l.phase-=std::floor(l.phase);
                const auto stereo=LayerMix::autoPan(x,l.phase,depth);
                scratch.setSample(0,s,stereo[0]);
                scratch.setSample(1,s,stereo[1]);
            }
            l.panelEffects.process(scratch.getWritePointer(0),scratch.getWritePointer(1),count,c.panel);
            auto fx=c.routing.nordFx;if(fx.chorusMix<=0){fx.chorusMix=c.routing.sf2Chorus;fx.chorusRate=c.routing.sf2ChorusRate;fx.chorusDepth=c.routing.sf2ChorusDepth;}
            // AudioBuffer view restricts effects to the actual final chunk without allocating.
            float* pointers[2]={scratch.getWritePointer(0),scratch.getWritePointer(1)};
            juce::AudioBuffer<float> view(pointers,2,count);l.effects.process(view,fx);
            juce::Reverb::Parameters rp;rp.roomSize=c.routing.reverbSize/100.f;rp.damping=c.routing.reverbDamping/100.f;rp.width=c.routing.reverbWidth/100.f;
            setLayerReverbMix(rp,c.routing.reverb/100.f,.4f);l.reverb.setParameters(rp);l.reverb.processStereo(pointers[0],pointers[1],count);
            l.eq.setParameters(c.routing.eqLow,c.routing.eqMid,c.routing.eqHigh,sampleRate,c.routing.eqLowFrequency,c.routing.eqMidFrequency,c.routing.eqHighFrequency,c.routing.eqLowQ,c.routing.eqMidQ,c.routing.eqHighQ);
            effectPeak=std::max(effectPeak,view.getMagnitude(0,count));
            for(int s=0;s<count;++s){const float gain=faders.getSample(0,s),pan=faders.getSample(1,s);
                float values[2]={pointers[0][s],pointers[1][s]};
                for(int ch=0;ch<2;++ch){auto& x=values[ch];
                    if(c.routing.cutoff<99.5f){const float f=40.f*std::pow(450.f,c.routing.cutoff/100.f);l.lowpass[(size_t)ch]+=float(1-std::exp(-2*pi*std::min(double(f),sampleRate*.45)/sampleRate))*(x-l.lowpass[(size_t)ch]);x=l.lowpass[(size_t)ch];}
                    if(c.routing.compressor>0){auto& env=l.compressor[(size_t)ch];const float t=std::abs(x)>env?std::max(.1f,c.routing.compressorAttack):std::max(1.f,c.routing.compressorRelease);
                        const float a=float(std::exp(-1/(sampleRate*.001*t)));env=a*env+(1-a)*std::abs(x);
                        const float threshold=juce::Decibels::decibelsToGain(c.routing.compressorThreshold);
                        const float reduction=env>threshold?std::pow(threshold/env,1-1/std::max(1.f,c.routing.compressorRatio)):1;
                        x*=1+(reduction*juce::Decibels::decibelsToGain(c.routing.compressorMakeup)-1)*c.routing.compressor/100.f;}
                    x=l.eq.process(x,ch)*gain*std::sqrt(ch==0?1-pan:1+pan);
                    // Transparent below -2 dBFS; soft knee only catches extreme stacks/settings.
                    x=ep::protectOutput(x);
                    peak=std::max(peak,std::abs(x));}
                if(out.getNumChannels()>1){out.addSample(0,start+s,values[0]);out.addSample(1,start+s,values[1]);}
                else if(out.getNumChannels())out.addSample(0,start+s,.5f*(values[0]+values[1]));
            }
        }
        updateLayerEffectTail(l.tailPending,l.quietSamples,l.piano.activeVoices()>0,effectPeak,out.getNumSamples(),sampleRate);
        peaks[(size_t)i].store(peak,std::memory_order_relaxed);
    }
}

const char* ElectricPianoEngine::presetName(int i)
{
    return i>=0&&i<7?ep::factoryPresetNames[(size_t)i]:"Personalizado";
}
void ElectricPianoEngine::applyPreset(Config& c,int i)
{
    c.preset=juce::jlimit(0,6,i);c.controls=ep::factoryPresets[(size_t)c.preset];c.panel=cr::Params{};c.panel.panOn=1.f; // Vari-Pan comes on by default
    // Presets that moved with the old wheel tremolo keep its depth on the Vari-Pan block;
    // RATE stays at zero (silent) until the player or the mod wheel raises it.
    if(c.controls[5]>0.f){c.panel.panDepth=c.controls[5];c.controls[5]=0.f;}
}
