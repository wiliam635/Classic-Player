#include "HammondEngine.h"
#include "LayerEffects.h"
#include "HammondTonePresets.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr double pi = 3.14159265358979323846;
float unit(float x, float fallback = 0) { return std::isfinite(x) ? juce::jlimit(0.f,1.f,x) : fallback; }
}
juce::StringArray HammondEngine::presetNames() { juce::StringArray names { "Jimmy Gospel","Jazz Ballad","Rock Organ","Percussive B3","Full Drawbar","Jazz Green Onions","The House Is Rockin","The Way It Is","Whiter Shade","Gospel Fullness","Blues 888000000","Cinema Swell","Cathedral Soft","The Ballad","Soul 888","Jazz Rotary","Deep Warmth","Bright Gospel","Soft Strings","Power Chords","Blues Lead","The Boxer","Nights In White","Church Full","Gritty Rock","Funky Clav Organ","Late Night Jazz","Slow Leslie","Fast Leslie","Percussive Jazz","Vintage Combo","Big Theatre","Minimalist","B4 Blues","B4 Captain Phlanger","B4 Cool Cats","B4 Distortet Smile","B4 Gospel","B4 No Cry","B4 Purple","B4 Rock Basic","B4 Soul Explosion","B4 Turn On, Drop Out" };
    for(const auto& p:OrganEngine::presets())names.add("B3 "+juce::String(p.name));
    for(const auto& t:HammondTones::list)names.add(t.name);
    return names; }
// Loudness trim (dB) that evens out the presets: measured with the offline sweep, a C-major chord, Leslie slow.
static float presetTrim(int preset)
{
    static const std::array<float,86> db {{ -0.1f,1.6f,-0.7f,0.8f,-4.3f,3.6f,-2.2f,2.6f,1.4f,-1.3f,2.7f,2.3f,4.4f,2.8f,2.7f,1.8f,5.3f,-0.5f,3.6f,-1.6f,4.4f,2.2f,1.7f,-2.6f,-0.9f,3.1f,4.3f,1.8f,0.2f,0.8f,4.1f,-2.0f,5.3f,14.0f,5.4f,5.1f,0.1f,4.3f,5.3f,3.5f,10.5f,6.9f,13.4f,2.6f,2.8f,-1.5f,-1.4f,7.2f,2.6f,5.8f,2.0f,5.2f,4.8f,2.9f,2.2f,2.9f,1.5f,7.8f,2.4f,5.6f,-0.9f,2.2f,-1.0f,3.6f,8.4f,3.3f,5.3f,1.1f,5.3f,2.8f,5.1f,7.2f,5.6f,1.3f,2.9f,2.3f,4.1f,0.0f,5.6f,5.9f,1.3f,4.9f,3.0f,3.2f,3.2f,6.0f }};
    return preset<0||preset>=(int)db.size()?1.f:std::pow(10.f,db[(size_t)preset]/20.f);
}
HammondEngine::Config HammondEngine::preset(int index)
{
    static const std::array<std::array<int,9>,43> bars {{ {8,8,7,6,8,5,4,3,2},{8,6,8,7,5,4,3,2,1},{8,8,8,8,6,5,4,3,2},{8,7,6,8,7,3,2,1,0},{8,8,8,8,8,8,8,8,8},{8,8,5,6,0,0,0,0,0},{8,8,8,8,8,8,4,0,0},{8,6,8,6,5,0,0,0,0},{8,6,8,7,6,4,3,2,1},{8,8,8,7,8,6,5,4,3},{8,8,8,0,0,0,0,0,0},{8,5,8,7,4,3,2,1,0},{8,4,7,6,4,2,1,0,0},{8,5,8,6,5,3,2,1,0},{8,8,8,0,0,0,0,0,0},{8,6,8,7,5,4,0,0,0},{8,3,7,5,3,2,1,0,0},{8,8,8,8,6,4,3,2,1},{8,4,6,7,5,4,3,2,1},{8,8,8,8,8,6,4,2,0},{8,8,6,0,0,0,0,0,0},{8,6,8,6,5,4,3,2,0},{8,5,8,7,6,4,3,2,1},{8,8,8,8,8,8,6,4,2},{8,8,8,8,7,5,3,1,0},{8,8,6,5,4,2,1,0,0},{8,4,7,6,4,3,2,1,0},{8,6,8,7,5,3,2,1,0},{8,8,8,7,6,4,3,2,1},{8,7,6,8,7,4,2,0,0},{8,5,7,6,4,3,1,0,0},{8,8,8,8,8,7,5,3,1},{8,0,8,0,0,0,0,0,0},
        // Fitted to the Classic Keys B4 recordings (mid/upper keyboard): drive, leakage, click, vibrato, Leslie balance.
        {8,0,3,0,0,0,0,0,0},{8,0,8,2,0,4,0,0,2},{6,7,8,2,0,0,0,0,0},{5,3,5,4,8,6,6,4,1},{7,7,7,0,0,0,0,0,3},{6,8,3,0,0,3,0,0,0},{8,3,2,1,2,3,3,3,5},{7,7,6,0,0,0,0,0,0},{7,6,8,2,0,0,0,0,0},{8,0,5,0,0,0,0,0,0} }};
    Config c; c.preset = juce::jlimit(0,presetNames().size()-1,index);
    // Every registration is picked with percussion off and a gentle key click (never above 10%).
    const auto gentle=[](Config x){x.percussion=0;x.click=juce::jmin(x.click,.1f);return x;};
    if(c.preset>=firstListedPreset){
        const auto& t=HammondTones::list[(size_t)(c.preset-firstListedPreset)];
        c.routing.release=0.0f;c.routing.velocitySensitivityOff=true;
        c.bars=t.bars;c.percussion=t.percussion;c.percSoft=t.percSoft;c.percSlow=t.percSlow;
        c.percLevel=t.percLevel;c.percDecay=t.percDecay;c.vibrato=t.vibrato;c.vibRate=t.vibRate;
        c.drive=t.drive;c.click=t.click;c.clickOff=t.clickOff;c.leakage=t.leakage;c.organReverb=t.reverb;c.leslie=1;
        return gentle(c);
    }
    if(c.preset>=43){
        const auto& p=OrganEngine::presets()[(size_t)c.preset-43].params;
        c.routing.release=0.0f;c.routing.velocitySensitivityOff=true;
        c.bars=p.bars;c.percussion=p.percussion==0?0:p.percussion+1;c.percSoft=p.percSoft;c.percSlow=p.percSlow;
        c.vibrato=p.vibrato;c.leslie=p.leslie;c.drive=p.drive;c.click=p.click;c.leakage=p.leakage;c.organReverb=p.reverb;
        return gentle(c);
    }
    c.bars = bars[(size_t)c.preset];
    c.routing.release = 0.0f;
    c.routing.velocitySensitivityOff = true; // a tonewheel organ ignores velocity (measured on the Logic Vintage B3)
    // Extra voicing of the recorded B4 sounds (presets 33..42): drive, leakage, click, vibrato, Leslie balance.
    static const std::array<std::array<float,5>,10> recorded {{ {0.02f,0.30f,0.30f,0,0.70f},{0.00f,0.12f,0.00f,0,0.53f},{0.31f,0.03f,0.07f,0,0.59f},{1.00f,0.09f,0.30f,3,0.47f},{0.52f,0.05f,0.10f,0,0.57f},{0.12f,0.00f,0.30f,0,0.43f},{0.89f,0.30f,0.30f,0,0.57f},{0.00f,0.00f,0.02f,0,0.68f},{0.28f,0.05f,0.00f,0,0.65f},{0.00f,0.30f,0.30f,0,0.70f} }};
    if(c.preset>=33){const auto& r=recorded[(size_t)c.preset-33];c.drive=r[0];c.leakage=r[1];c.click=r[2];c.vibrato=(int)r[3];c.leslieBalance=r[4];}
    c.drumGain = 1.f - c.leslieBalance;
    c.leslie = c.preset == 28 ? 2 : 1;
    c.percussion = c.preset == 3 || c.preset == 29 ? 3 : 0;
    return gentle(c);
}
HammondEngine::Config HammondEngine::validated(Config c)
{
    for(auto& bar:c.bars) bar=juce::jlimit(0,8,bar);
    c.leslie=juce::jlimit(0,2,c.leslie);
    if(c.percussion!=2 && c.percussion!=3)c.percussion=0;
    c.click=unit(c.click);c.leakage=unit(c.leakage);c.drive=unit(c.drive);c.level=unit(c.level,.75f);
    c.preset=juce::jlimit(-1,presetNames().size()-1,c.preset);
    c.organReverb=unit(c.organReverb);c.mics=juce::jlimit(0,2,c.mics);
    c.hornSpeed=unit(c.hornSpeed,.5f);c.drumSpeed=unit(c.drumSpeed,.5f);c.drumGain=unit(c.drumGain,.5f);
    c.distance=unit(c.distance,.3f);c.reflections=unit(c.reflections);c.acceleration=unit(c.acceleration,.5f);
    for(size_t i=0;i<c.cc.size();++i){
        if(c.cc[i]<0||c.cc[i]>=120||c.cc[i]==64)c.cc[i]=-1;
        c.channel[i]=juce::jlimit(0,16,c.channel[i]);
    }
    c.learning=juce::jlimit(-1,Config::learnCount-1,c.learning);
    c.vibrato=juce::jlimit(0,6,c.vibrato);
    c.leslieBalance=unit(c.leslieBalance,.5f);
    c.tune=unit(c.tune,.5f);
    c.clickOff=unit(c.clickOff,.3f);
    c.percLevel=unit(c.percLevel,.5f);
    c.percDecay=unit(c.percDecay,.5f);
    c.vibRate=unit(c.vibRate,.5f);
    c.vibAmount=unit(c.vibAmount,.5f);
    c.hornWidth=unit(c.hornWidth,.5f);
    c.drumWidth=unit(c.drumWidth,.5f);
    c.dryLevel=unit(c.dryLevel,0.f);
    return c;
}
juce::ValueTree HammondEngine::save(const Config& source, int layer)
{
    const auto c=validated(source);
    juce::ValueTree t("Hammond");t.setProperty("layer",layer,nullptr);
    for(int i=0;i<9;++i)t.setProperty("bar"+juce::String(i),c.bars[(size_t)i],nullptr);
    t.setProperty("leslie",c.leslie,nullptr);t.setProperty("percussion",c.percussion,nullptr);
    t.setProperty("click",c.click,nullptr);t.setProperty("leakage",c.leakage,nullptr);
    t.setProperty("drive",c.drive,nullptr);t.setProperty("level",c.level,nullptr);t.setProperty("preset",c.preset,nullptr);
    t.setProperty("vibrato",c.vibrato,nullptr);t.setProperty("percSoft",c.percSoft,nullptr);
    t.setProperty("percSlow",c.percSlow,nullptr);t.setProperty("leslieBalance",c.leslieBalance,nullptr);
    t.setProperty("organReverb",c.organReverb,nullptr);t.setProperty("rotaryPower",c.rotaryPower,nullptr);
    t.setProperty("mics",c.mics,nullptr);t.setProperty("hornSpeed",c.hornSpeed,nullptr);t.setProperty("drumSpeed",c.drumSpeed,nullptr);
    t.setProperty("drumGain",c.drumGain,nullptr);t.setProperty("distance",c.distance,nullptr);
    t.setProperty("reflections",c.reflections,nullptr);t.setProperty("acceleration",c.acceleration,nullptr);
    t.setProperty("tune",c.tune,nullptr);
    t.setProperty("clickOff",c.clickOff,nullptr);
    t.setProperty("percLevel",c.percLevel,nullptr);
    t.setProperty("percDecay",c.percDecay,nullptr);
    t.setProperty("vibRate",c.vibRate,nullptr);
    t.setProperty("vibAmount",c.vibAmount,nullptr);
    t.setProperty("hornWidth",c.hornWidth,nullptr);
    t.setProperty("drumWidth",c.drumWidth,nullptr);
    t.setProperty("dryLevel",c.dryLevel,nullptr);
    for(int i=0;i<Config::learnCount;++i){t.setProperty("cc"+juce::String(i),c.cc[(size_t)i],nullptr);
        t.setProperty("channel"+juce::String(i),c.channel[(size_t)i],nullptr);}
    return t;
}
HammondEngine::Config HammondEngine::restore(const juce::ValueTree& t)
{
    Config c;
    for(int i=0;i<9;++i)c.bars[(size_t)i]=(int)t.getProperty("bar"+juce::String(i),c.bars[(size_t)i]);
    c.leslie=t.getProperty("leslie",c.leslie);c.percussion=t.getProperty("percussion",c.percussion);
    c.click=t.getProperty("click",c.click);c.leakage=t.getProperty("leakage",c.leakage);
    c.drive=t.getProperty("drive",c.drive);c.level=t.getProperty("level",c.level);c.preset=t.getProperty("preset",c.preset);
    c.vibrato=t.getProperty("vibrato",c.vibrato);c.percSoft=(bool)t.getProperty("percSoft",c.percSoft);
    c.percSlow=(bool)t.getProperty("percSlow",c.percSlow);c.leslieBalance=t.getProperty("leslieBalance",c.leslieBalance);
    c.organReverb=t.getProperty("organReverb",0.f);c.rotaryPower=(bool)t.getProperty("rotaryPower",true);
    c.mics=t.getProperty("mics",0);c.hornSpeed=t.getProperty("hornSpeed",.5f);c.drumSpeed=t.getProperty("drumSpeed",.5f);
    c.drumGain=t.getProperty("drumGain",1.f-c.leslieBalance);c.distance=t.getProperty("distance",.3f);
    c.reflections=t.getProperty("reflections",0.f);c.acceleration=t.getProperty("acceleration",.5f);
    c.tune=t.getProperty("tune",.5f);
    c.clickOff=t.getProperty("clickOff",.3f);
    c.percLevel=t.getProperty("percLevel",.5f);
    c.percDecay=t.getProperty("percDecay",.5f);
    c.vibRate=t.getProperty("vibRate",.5f);
    c.vibAmount=t.getProperty("vibAmount",.5f);
    c.hornWidth=t.getProperty("hornWidth",.5f);
    c.drumWidth=t.getProperty("drumWidth",.5f);
    c.dryLevel=t.getProperty("dryLevel",0.f);
    for(int i=0;i<Config::learnCount;++i){c.cc[(size_t)i]=t.getProperty("cc"+juce::String(i),-1);
        c.channel[(size_t)i]=t.getProperty("channel"+juce::String(i),0);}
    return validated(c);
}
void HammondEngine::prepare(double rate,int block)
{
    sampleRate=rate>0?rate:48000;
    scratch.setSize(2,std::max(1,block));
    for(int i=0;i<layerCount;++i){
        auto& l=layers[(size_t)i];
        l.organ.prepare(sampleRate,std::max(1,block));
        l.organMidi.ensureSize(4096);
        l.organEffects.prepare(sampleRate);
        l.reverb.setSampleRate(sampleRate);
        unload(i);
    }
}
void HammondEngine::unload(int index)
{
    if(!juce::isPositiveAndBelow(index,layerCount))return;
    auto& l=layers[(size_t)index];
    l.organ.reset();l.organMidi.clear();
    for(auto& channel:l.sounding)channel.fill(-1);
    l.pedalSent=false;l.volume.fill(1);l.expression.fill(1);
    for(auto* g:{&l.swell,&l.gain,&l.level,&l.pan}){g->reset(sampleRate,.02);g->setCurrentAndTargetValue(0);}
    l.swell.setCurrentAndTargetValue(1);
    l.leslie = 1;
    l.configuredLeslie = -1;
    l.lowpass={};l.compressor={};l.eq.reset();
    l.organEffects.reset();
    l.reverb.reset();l.enabled=false;l.quietSamples=0;l.tailPending=false;
    peaks[(size_t)index].store(0);
}
void HammondEngine::stopAllSounds(){for(int i=0;i<layerCount;++i)unload(i);}
OrganEngine::Params HammondEngine::params(const Config& c,int leslie)
{
    OrganEngine::Params p;
    p.bars=c.bars;p.percussion=c.percussion==0?0:c.percussion-1;p.percSoft=c.percSoft;p.percSlow=c.percSlow;
    p.vibrato=c.vibrato;p.leslie=leslie;p.drive=c.drive;p.click=c.click;p.leakage=c.leakage;
    p.reverb=0.f; // only the layer reverb: the organ's own one doubled it (field kept for old programs)
    p.volume=.78567f; // unity gain inside the organ; the layer fader and level act afterwards
    p.rotaryPower=c.rotaryPower;p.mics=c.mics;p.hornSpeed=c.hornSpeed;p.drumSpeed=c.drumSpeed;p.drumGain=c.drumGain;
    p.distance=c.distance;p.reflections=c.reflections;p.acceleration=c.acceleration;
    p.tune=c.tune;p.clickOff=c.clickOff;p.percLevel=c.percLevel;p.percDecay=c.percDecay;p.vibRate=c.vibRate;p.vibAmount=c.vibAmount;p.hornWidth=c.hornWidth;p.drumWidth=c.drumWidth;p.dryLevel=c.dryLevel;
    p.velocityFromNote=true;
    p.releaseSeconds=juce::jmax(.006f,(float)layerReleaseSeconds(c.routing.release));
    // The default Attack (5) keeps the B3 key contacts; only higher values swell in.
    p.attackSeconds=c.routing.attack>5.f?(float)layerAttackSeconds(c.routing.attack):0.f;
    return p;
}
void HammondEngine::message(int index,const juce::MidiMessage& m,Config& c)
{
    if(c.routing.midiChannel!=0 && !m.isForChannel(c.routing.midiChannel))return;
    auto& l=layers[(size_t)index];const int ch=juce::jlimit(0,15,m.getChannel()-1);
    const auto swell=[&]{l.swell.setTargetValue(l.volume[(size_t)ch]*l.expression[(size_t)ch]);};
    const auto pedal=[&](bool down){l.pedalSent=down;
        l.organMidi.addEvent(juce::MidiMessage::controllerEvent(1,64,down?127:0),0);};
    if(m.isController()){
        const int cc=m.getControllerNumber(), value=m.getControllerValue();
        if(cc==64){pedal(c.routing.sustainEnabled&&sustainPedalValue(value)>=64);return;}
        if(cc>=120){
            if(cc==120||cc==123){l.organMidi.addEvent(juce::MidiMessage::allNotesOff(1),0);
                for(auto& note:l.sounding[(size_t)ch])note=-1;}
            if(cc==121){l.volume[(size_t)ch]=l.expression[(size_t)ch]=1;swell();pedal(false);}
            return;
        }
        // CC1 is the Hammond Leslie speed control. Keep it available even
        // when the same wheel also drives a configured Nord morph.
        const bool pedalMorph = c.routing.nordMorph.volume.pedal != 0 || c.routing.nordMorph.cutoff.pedal != 0;
        if (cc == 11 && pedalMorph) return;
        if(cc==1){
            if (!c.routing.modulationEnabled) return;
            if(c.learning==9){c.cc[9]=1;c.channel[9]=ch+1;c.learning=-1;}
            c.leslie=value>=64?2:1;
            l.leslie=c.leslie;
            return;
        }
        if(c.learning>=0){
            for(size_t i=0;i<c.cc.size();++i)if(c.cc[i]==cc&&c.channel[i]==ch+1)c.cc[i]=-1;
            c.cc[(size_t)c.learning]=cc;c.channel[(size_t)c.learning]=ch+1;c.learning=-1;
        }
        bool mapped=false;
        for(size_t i=0;i<c.cc.size();++i)if(c.cc[i]==cc&&(c.channel[i]==0||c.channel[i]==ch+1)){
            if(i<9){
                const auto bar=(int)std::round(value*8.f/127);
                if(c.bars[i]!=bar){c.bars[i]=bar;c.preset=-1;}
            }
            else if(i==9){c.leslie=value>=64?2:1;l.leslie=c.leslie;}
            else if(i==10)c.level=value/127.f;
            else if(i==11)c.click=value/127.f;
            else if(i==12)c.leakage=value/127.f;
            else if(i==13)c.drive=value/127.f;
            else c.organReverb=value/127.f;
            mapped=true;
        }
        if(!mapped){
            if(cc==7){l.volume[(size_t)ch]=value/127.f;swell();}
            if(cc==11){l.expression[(size_t)ch]=value/127.f;swell();}
        }
        return;
    }
    if(!m.isNoteOnOrOff())return;
    auto& held=l.sounding[(size_t)ch][(size_t)juce::jlimit(0,127,m.getNoteNumber())];
    if(m.isNoteOff()){
        if(held>=0)l.organMidi.addEvent(juce::MidiMessage::noteOff(1,held),0);
        held=-1;
        return;
    }
    if(m.getNoteNumber()<c.routing.lowNote||m.getNoteNumber()>c.routing.highNote)return;
    if(!c.routing.acceptsVelocity((int)m.getVelocity()))return;
    // A tonewheel organ ignores velocity; the layer switch can turn it back on.
    float velocity=c.routing.velocitySensitivityOff ? (100.0f/127.0f) : m.getFloatVelocity();
    velocity*=c.routing.nordSplit.gain(m.getNoteNumber());
    if(velocity<=0.f)return;
    if(held>=0)l.organMidi.addEvent(juce::MidiMessage::noteOff(1,held),0);
    held=juce::jlimit(0,127,m.getNoteNumber()+noteShift(c.routing.octave));
    l.organMidi.addEvent(juce::MidiMessage::noteOn(1,held,juce::jlimit(1.f/127.f,1.f,velocity)),0);
}
void HammondEngine::process(juce::AudioBuffer<float>& mainOutput,const juce::MidiBuffer& host,
    std::array<Config,layerCount>& configs,const std::array<juce::MidiBuffer,layerCount>* routed)
{
    juce::ScopedNoDenormals noDenormals;
    for(int index=0;index<layerCount;++index){
        auto& c=configs[(size_t)index];auto& l=layers[(size_t)index];
        auto& out=c.routing.mixDestination ? *c.routing.mixDestination : mainOutput;
        if(!c.routing.enabled){if(l.enabled)unload(index);continue;}
        const bool starting=!l.enabled;
        l.enabled=true;
        // MIDI changes only update the block-local Config. Keep the Leslie
        // selection in the engine so the next audio block does not restore
        // the preset's original speed and cancel the mod-wheel change.
        const auto configuredLeslie = juce::jlimit(0, 2, c.leslie);
        if (l.configuredLeslie != configuredLeslie)
        {
            l.leslie = configuredLeslie;
            l.configuredLeslie = configuredLeslie;
        }
        const juce::MidiBuffer empty;
        const auto& local=routed?(*routed)[(size_t)index]:empty;
        auto hi=host.cbegin(),li=local.cbegin();
        float peak=0;
        const auto setTargets=[&]{
            l.gain.setTargetValue(c.routing.gain);l.level.setTargetValue(c.level*presetTrim(c.preset));
            l.pan.setTargetValue(c.routing.pan);
        };
        setTargets();
        if(starting)for(auto* g:{&l.gain,&l.level,&l.pan})g->setCurrentAndTargetValue(g->getTargetValue());
        if(!c.routing.sustainEnabled&&l.pedalSent){
            l.pedalSent=false;l.organMidi.addEvent(juce::MidiMessage::controllerEvent(1,64,0),0);}
        // Sleep only after the previous notes and effect tails have drained.
        if (!l.tailPending && !l.organ.isActive() && host.isEmpty() && local.isEmpty() && l.organMidi.isEmpty())
        {
            const auto count = out.getNumSamples();
            for (auto* value : { &l.swell, &l.gain, &l.level, &l.pan }) value->skip(count);
            peaks[(size_t)index].store(0.0f, std::memory_order_relaxed);
            continue;
        }
        const float cross=1.f-(float)std::exp(-2*pi*800/sampleRate);
        const auto cutoffEnabled = c.routing.cutoff < 99.5f;
        const float cutoffHz = cutoffEnabled
            ? 40.f * std::pow(450.f, juce::jlimit(0.f, 100.f, c.routing.cutoff) / 100.f) : 0.0f;
        const float lowpass = cutoffEnabled
            ? 1.f - (float) std::exp(-2 * pi * std::min((double) cutoffHz, sampleRate * .45) / sampleRate)
            : 0.0f;
        juce::Reverb::Parameters rp;
        rp.roomSize=c.routing.reverbSize/100.f;rp.damping=c.routing.reverbDamping/100.f;
        rp.width=c.routing.reverbWidth/100.f;
        setLayerReverbMix(rp, c.routing.reverb / 100.0f, 0.4f);
        l.reverb.setParameters(rp);
        const auto compressorMix = juce::jlimit(0.0f, 1.0f, c.routing.compressor / 100.0f);
        const auto compressorEnabled = compressorMix > 0.0f;
        const auto compressorAttack = compressorEnabled
            ? (float) std::exp(-1.0 / (sampleRate * 0.001
                * juce::jmax(0.1f, c.routing.compressorAttack))) : 0.0f;
        const auto compressorRelease = compressorEnabled
            ? (float) std::exp(-1.0 / (sampleRate * 0.001
                * juce::jmax(1.0f, c.routing.compressorRelease))) : 0.0f;
        const auto compressorThreshold = compressorEnabled
            ? juce::Decibels::decibelsToGain(
                juce::jlimit(-60.0f, 0.0f, c.routing.compressorThreshold)) : 1.0f;
        const auto compressorRatio = compressorEnabled
            ? juce::jlimit(1.0f, 20.0f, c.routing.compressorRatio) : 1.0f;
        const auto compressorMakeup = compressorEnabled
            ? juce::Decibels::decibelsToGain(
                juce::jlimit(0.0f, 24.0f, c.routing.compressorMakeup)) : 1.0f;
        if (!compressorEnabled)
            l.compressor = {};
        l.eq.setParameters(c.routing.eqLow, c.routing.eqMid, c.routing.eqHigh,
                           sampleRate, c.routing.eqLowFrequency,
                           c.routing.eqMidFrequency, c.routing.eqHighFrequency,
                           c.routing.eqLowQ, c.routing.eqMidQ, c.routing.eqHighQ);
        const auto eqEnabled = l.eq.isActive();
        scratch.clear();
        // The organ renders in segments split at the layer's MIDI events (sample accurate).
        const int total=juce::jmin(out.getNumSamples(),scratch.getNumSamples());
        bool audioPathNeeded=l.tailPending||l.organ.isActive();
        for(int position=0;position<total;){
            bool event=false;
            while(hi!=host.cend()&&(*hi).samplePosition<=position){message(index,(*hi).getMessage(),c);++hi;event=true;}
            while(li!=local.cend()&&(*li).samplePosition<=position){message(index,(*li).getMessage(),c);++li;event=true;}
            if(event)setTargets();
            int next=total;
            if(hi!=host.cend())next=juce::jmin(next,(*hi).samplePosition);
            if(li!=local.cend())next=juce::jmin(next,(*li).samplePosition);
            next=juce::jmax(next,position+1);
            audioPathNeeded=audioPathNeeded||!l.organMidi.isEmpty()||l.organ.isActive();
            if(audioPathNeeded){
                float* channels[2]={scratch.getWritePointer(0,position),scratch.getWritePointer(1,position)};
                juce::AudioBuffer<float> segment(channels,2,next-position);
                l.organ.process(segment,l.organMidi,params(c,l.leslie));
                for(int s=0;s<next-position;++s){const float swell=l.swell.getNextValue();
                    channels[0][s]*=swell;channels[1][s]*=swell;}
            }else l.swell.skip(next-position);
            l.organMidi.clear();
            position=next;
        }

        if (!audioPathNeeded)
        {
            peaks[(size_t)index].store(0.0f, std::memory_order_relaxed);
            continue;
        }

        auto organFx = c.routing.nordFx;
        if (organFx.chorusMix <= 0.0f)
        {
            organFx.chorusMix = c.routing.sf2Chorus;
            organFx.chorusRate = c.routing.sf2ChorusRate;
            organFx.chorusDepth = c.routing.sf2ChorusDepth;
        }
        l.organEffects.process(scratch, organFx);
        if(l.reverb.shouldProcess())
            l.reverb.processStereo(scratch.getWritePointer(0),scratch.getWritePointer(1),out.getNumSamples());

        // Use the pre-fader signal as well as the output peak: lowering the
        // layer volume must not discard an effect tail that can still return.
        const auto effectPeak = juce::jmax(scratch.getMagnitude(0, 0, out.getNumSamples()),
                                           scratch.getMagnitude(1, 0, out.getNumSamples()));

        for(int s=0;s<out.getNumSamples();++s){
            float left=scratch.getSample(0,s),right=scratch.getSample(1,s);
            const float gain=l.gain.getNextValue()*l.level.getNextValue()*outputCalibration;
            const float pan=juce::jlimit(-1.f,1.f,l.pan.getNextValue());
            float* values[2]={&left,&right};
            for(int ch=0;ch<2;++ch){
                auto& value = *values[ch];
                if (cutoffEnabled)
                {
                    l.lowpass[(size_t) ch] += lowpass * (value - l.lowpass[(size_t) ch]);
                    value = l.lowpass[(size_t) ch];
                }
                else
                    l.lowpass[(size_t) ch] = value;
                if (compressorEnabled)
                {
                    auto& env = l.compressor[(size_t) ch];
                    const auto dry = value;
                    const auto coefficient = std::abs(value) > env
                        ? compressorAttack : compressorRelease;
                    env = coefficient * env + (1.0f - coefficient) * std::abs(value);
                    const auto reduction = env > compressorThreshold
                        ? std::pow(compressorThreshold / env,
                                   1.0f - 1.0f / compressorRatio) : 1.0f;
                    value = dry + (dry * reduction * compressorMakeup - dry) * compressorMix;
                }
                if (eqEnabled)
                    value = l.eq.process(value, ch);
                value*=gain*(ch==0?std::sqrt(1-pan):std::sqrt(1+pan));
            }
            if(out.getNumChannels()>1){out.addSample(0,s,left);out.addSample(1,s,right);}
            else if(out.getNumChannels()==1)out.addSample(0,s,(left+right)*.5f);
            peak=std::max(peak,std::max(std::abs(left),std::abs(right)));
        }
        if (l.organ.isActive() || effectPeak > 0.000001f || peak > 0.000001f * outputCalibration)
        {
            l.tailPending = true;
            l.quietSamples = 0;
        }
        else if (l.tailPending)
        {
            l.quietSamples += static_cast<uint64_t>(out.getNumSamples());
            if (l.quietSamples >= static_cast<uint64_t>(sampleRate * 2.0))
                l.tailPending = false;
        }
        peaks[(size_t)index].store(peak,std::memory_order_relaxed);
    }
}
