#include "HammondEngine.h"
#include "LayerEffects.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr double pi = 3.14159265358979323846;
float unit(float x, float fallback = 0) { return std::isfinite(x) ? juce::jlimit(0.f,1.f,x) : fallback; }
double hz(int note) { return 440.0 * std::exp2((note - 69) / 12.0); }
}
juce::StringArray HammondEngine::presetNames() { return { "Jimmy Gospel","Jazz Ballad","Rock Organ","Percussive B3","Full Drawbar","Jazz Green Onions","The House Is Rockin","The Way It Is","Whiter Shade","Gospel Fullness","Blues 888000000","Cinema Swell","Cathedral Soft","The Ballad","Soul 888","Jazz Rotary","Deep Warmth","Bright Gospel","Soft Strings","Power Chords","Blues Lead","The Boxer","Nights In White","Church Full","Gritty Rock","Funky Clav Organ","Late Night Jazz","Slow Leslie","Fast Leslie","Percussive Jazz","Vintage Combo","Big Theatre","Minimalist","B4 Blues","B4 Captain Phlanger","B4 Cool Cats","B4 Distortet Smile","B4 Gospel","B4 No Cry","B4 Purple","B4 Rock Basic","B4 Soul Explosion","B4 Turn On, Drop Out" }; }
// Loudness trim (dB) that evens out the presets: measured with the offline sweep, a C-major chord, Leslie slow.
static float presetTrim(int preset)
{
    static const std::array<float,43> db {{ 0.0f,0.0f,0.0f,0.0f,-3.1f,3.3f,0.0f,2.2f,0.0f,0.0f,2.3f,1.9f,3.6f,2.2f,2.3f,1.6f,4.1f,0.0f,3.3f,0.0f,3.7f,2.0f,0.0f,-1.7f,0.0f,2.9f,3.5f,1.6f,0.0f,0.0f,3.4f,0.0f,3.6f,12.2f,5.0f,0.0f,-8.0f,-2.0f,4.5f,-5.5f,10.5f,2.6f,11.7f }};
    return preset<0||preset>=(int)db.size()?1.f:std::pow(10.f,db[(size_t)preset]/20.f);
}
HammondEngine::Config HammondEngine::preset(int index)
{
    static const std::array<std::array<int,9>,43> bars {{ {8,8,7,6,8,5,4,3,2},{8,6,8,7,5,4,3,2,1},{8,8,8,8,6,5,4,3,2},{8,7,6,8,7,3,2,1,0},{8,8,8,8,8,8,8,8,8},{8,8,5,6,0,0,0,0,0},{8,8,8,8,8,8,4,0,0},{8,6,8,6,5,0,0,0,0},{8,6,8,7,6,4,3,2,1},{8,8,8,7,8,6,5,4,3},{8,8,8,0,0,0,0,0,0},{8,5,8,7,4,3,2,1,0},{8,4,7,6,4,2,1,0,0},{8,5,8,6,5,3,2,1,0},{8,8,8,0,0,0,0,0,0},{8,6,8,7,5,4,0,0,0},{8,3,7,5,3,2,1,0,0},{8,8,8,8,6,4,3,2,1},{8,4,6,7,5,4,3,2,1},{8,8,8,8,8,6,4,2,0},{8,8,6,0,0,0,0,0,0},{8,6,8,6,5,4,3,2,0},{8,5,8,7,6,4,3,2,1},{8,8,8,8,8,8,6,4,2},{8,8,8,8,7,5,3,1,0},{8,8,6,5,4,2,1,0,0},{8,4,7,6,4,3,2,1,0},{8,6,8,7,5,3,2,1,0},{8,8,8,7,6,4,3,2,1},{8,7,6,8,7,4,2,0,0},{8,5,7,6,4,3,1,0,0},{8,8,8,8,8,7,5,3,1},{8,0,8,0,0,0,0,0,0},
        // Fitted to the Classic Keys B4 recordings (mid/upper keyboard): drive, leakage, click, vibrato, Leslie balance.
        {8,0,3,0,0,0,0,0,0},{8,0,8,2,0,4,0,0,2},{6,7,8,2,0,0,0,0,0},{5,3,5,4,8,6,6,4,1},{7,7,7,0,0,0,0,0,3},{6,8,3,0,0,3,0,0,0},{8,3,2,1,2,3,3,3,5},{7,7,6,0,0,0,0,0,0},{7,6,8,2,0,0,0,0,0},{8,0,5,0,0,0,0,0,0} }};
    Config c; c.preset = juce::jlimit(0,42,index); c.bars = bars[(size_t)c.preset];
    c.routing.release = 0.0f;
    c.routing.velocitySensitivityOff = true; // a tonewheel organ ignores velocity (measured on the Logic Vintage B3)
    // Extra voicing of the recorded B4 sounds (presets 33..42): drive, leakage, click, vibrato, Leslie balance.
    static const std::array<std::array<float,5>,10> recorded {{ {0.02f,0.30f,0.30f,0,0.70f},{0.00f,0.12f,0.00f,0,0.53f},{0.31f,0.03f,0.07f,0,0.59f},{1.00f,0.09f,0.30f,3,0.47f},{0.52f,0.05f,0.10f,0,0.57f},{0.12f,0.00f,0.30f,0,0.43f},{0.89f,0.30f,0.30f,0,0.57f},{0.00f,0.00f,0.02f,0,0.68f},{0.28f,0.05f,0.00f,0,0.65f},{0.00f,0.30f,0.30f,0,0.70f} }};
    if(c.preset>=33){const auto& r=recorded[(size_t)c.preset-33];c.drive=r[0];c.leakage=r[1];c.click=r[2];c.vibrato=(int)r[3];c.leslieBalance=r[4];}
    c.leslie = c.preset == 28 ? 2 : 1;
    c.percussion = c.preset == 3 || c.preset == 29 ? 3 : 0;
    return c;
}
HammondEngine::Config HammondEngine::validated(Config c)
{
    for(auto& bar:c.bars) bar=juce::jlimit(0,8,bar);
    c.leslie=juce::jlimit(0,2,c.leslie);
    if(c.percussion!=2 && c.percussion!=3)c.percussion=0;
    c.click=unit(c.click);c.leakage=unit(c.leakage);c.drive=unit(c.drive);c.level=unit(c.level,.75f);
    c.preset=juce::jlimit(-1,42,c.preset);
    for(size_t i=0;i<c.cc.size();++i){
        if(c.cc[i]<0||c.cc[i]>=120||c.cc[i]==64)c.cc[i]=-1;
        c.channel[i]=juce::jlimit(0,16,c.channel[i]);
    }
    c.learning=juce::jlimit(-1,10,c.learning);
    c.vibrato=juce::jlimit(0,6,c.vibrato);
    c.leslieBalance=unit(c.leslieBalance,.5f);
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
    for(int i=0;i<11;++i){t.setProperty("cc"+juce::String(i),c.cc[(size_t)i],nullptr);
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
    for(int i=0;i<11;++i){c.cc[(size_t)i]=t.getProperty("cc"+juce::String(i),-1);
        c.channel[(size_t)i]=t.getProperty("channel"+juce::String(i),0);}
    return validated(c);
}
void HammondEngine::prepare(double rate,int block)
{
    sampleRate=rate>0?rate:48000;
    percussionDecay = (float) std::exp(std::log(0.0001 / 0.12) / (sampleRate * 0.08));
    // SLOW keeps the same curve but three and a half times longer.
    percussionDecaySlow = (float) std::exp(std::log(0.0001 / 0.12) / (sampleRate * 0.28));
    clickDecay = (float) std::exp(-8.0 / (sampleRate * 0.015));
    for(size_t i=0;i<sineTable.size();++i)sineTable[i]=(float)std::sin(2*pi*(double)i/4096);
    scratch.setSize(2,std::max(1,block));
    for(int i=0;i<layerCount;++i){
        auto& l=layers[(size_t)i];
        for(auto& delay:l.delay)delay.assign((size_t)std::ceil(sampleRate*.025)+4,0.f);
        l.vibDelay.assign((size_t)std::ceil(sampleRate*.01)+4,0.f);
        l.organEffects.prepare(sampleRate);
        l.reverb.setSampleRate(sampleRate);
        unload(i);
    }
}
void HammondEngine::unload(int index)
{
    if(!juce::isPositiveAndBelow(index,layerCount))return;
    auto& l=layers[(size_t)index];
    for(auto& v:l.voices)v=Voice{};
    l.sustain.fill(false);l.volume.fill(1);l.expression.fill(1);
    for(auto& g:l.channelGain){g.reset(sampleRate,.015);g.setCurrentAndTargetValue(1);}
    for(auto& g:l.bars){g.reset(sampleRate,.015);g.setCurrentAndTargetValue(0);}
    for(auto* g:{&l.gain,&l.drive,&l.leakage,&l.level,&l.pan,&l.rotaryDepth,&l.vibDepth,&l.vibWet,&l.balance}){
        g->reset(sampleRate,.02);g->setCurrentAndTargetValue(0);}
    l.leslie = 1;
    l.configuredLeslie = -1;
    for(int r=0;r<2;++r){l.speed[(size_t)r].reset(sampleRate,r==0?2.5:1.0);
        l.speed[(size_t)r].setCurrentAndTargetValue(0);
        std::fill(l.delay[(size_t)r].begin(),l.delay[(size_t)r].end(),0.f);}
    std::fill(l.vibDelay.begin(),l.vibDelay.end(),0.f);l.vibPosition=0;l.vibPhase=0;
    l.rotorPhase={};l.delayPosition=0;l.crossover=0;l.lowpass={};l.compressor={};l.eq.reset();
    l.organEffects.reset();
    l.reverb.reset();l.enabled=false;l.clock=0;l.quietSamples=0;l.tailPending=false;
    peaks[(size_t)index].store(0);
}
void HammondEngine::stopAllSounds(){for(int i=0;i<layerCount;++i)unload(i);}
float HammondEngine::sine(double phase) const
{
    const auto x=phase*4096;const auto i=juce::jlimit(0,4095,(int)x);
    return sineTable[(size_t)i]+(float)(x-i)*(sineTable[(size_t)i+1]-sineTable[(size_t)i]);
}
void HammondEngine::release(Voice& v)
{
    if(!v.active||v.releasing)return;
    v.down=false;v.releasing=true;v.releaseAge=0;v.releaseStart=v.envelope;
}
void HammondEngine::message(int index,const juce::MidiMessage& m,Config& c)
{
    if(c.routing.midiChannel!=0 && !m.isForChannel(c.routing.midiChannel))return;
    auto& l=layers[(size_t)index];const int ch=juce::jlimit(0,15,m.getChannel()-1);
    if(m.isController()){
        const int cc=m.getControllerNumber(), value=m.getControllerValue();
        if(cc==64){
            l.sustain[(size_t)ch]=c.routing.sustainEnabled&&sustainPedalValue(value)>=64;
            if(!l.sustain[(size_t)ch])for(auto& v:l.voices)if(v.channel==ch&&!v.down)release(v);
            return;
        }
        if(cc>=120){
            if(cc==120||cc==123)for(auto& v:l.voices)if(v.channel==ch)release(v);
            if(cc==121){l.sustain[(size_t)ch]=false;l.volume[(size_t)ch]=l.expression[(size_t)ch]=1;
                l.channelGain[(size_t)ch].setTargetValue(1);
                for(auto& v:l.voices)if(v.channel==ch&&!v.down)release(v);}
            return;
        }
        // CC1 is dedicated to Leslie performance control on the layer's MIDI
        // channel, even when an older program assigned CC1 to another target.
        const bool pedalMorph = c.routing.nordMorph.volume.pedal != 0 || c.routing.nordMorph.cutoff.pedal != 0;
        // CC1 is the Hammond Leslie speed control. Keep it available even
        // when the same wheel also drives a configured Nord morph.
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
            else c.level=value/127.f;
            mapped=true;
        }
        if(!mapped){
            if(cc==1)c.leslie=value>=64?2:1;
            if(cc==7)l.volume[(size_t)ch]=value/127.f;
            if(cc==11)l.expression[(size_t)ch]=value/127.f;
            l.channelGain[(size_t)ch].setTargetValue(l.volume[(size_t)ch]*l.expression[(size_t)ch]);
        }
        return;
    }
    if(m.isNoteOff()){
        for(auto& v:l.voices)if(v.active&&v.note==m.getNoteNumber()&&v.channel==ch&&v.down){
            v.down=false;if(!l.sustain[(size_t)ch])release(v);}
        return;
    }
    if(!m.isNoteOn()||m.getNoteNumber()<c.routing.lowNote||m.getNoteNumber()>c.routing.highNote)return;
    if(!c.routing.acceptsVelocity((int)m.getVelocity()))return;
    for(auto& v:l.voices)if(v.active&&v.note==m.getNoteNumber()&&v.channel==ch)release(v);
    bool first = true;
    for (const auto& voice : l.voices)
        if (voice.active && voice.down) { first = false; break; }
    const auto limit=juce::jlimit(64,(int)l.voices.size(),c.routing.polyphony);
    auto* chosen=&l.voices[0];
    for(int i=0;i<limit;++i)if(!l.voices[(size_t)i].active){chosen=&l.voices[(size_t)i];break;}
    if(chosen->active)for(int i=0;i<limit;++i){auto& v=l.voices[(size_t)i];if(v.envelope<chosen->envelope)chosen=&v;}
    auto transition=chosen->transition;
    if(chosen->active)transition.retarget(sampleRate);else transition={};
    *chosen=Voice{};auto& v=*chosen;v.transition=transition;
    v.active=v.down=true;v.note=m.getNoteNumber();v.channel=ch;
    v.velocity=c.routing.velocitySensitivityOff ? (100.0f/127.0f) : m.getFloatVelocity();
    v.velocity *= c.routing.nordSplit.gain(v.note);
    const double base=hz(juce::jlimit(0,127,v.note+noteShift(c.routing.octave)));
    for(size_t i=0;i<ratios.size();++i){
        double f=base*ratios[i];const double high=std::min(hz(114),sampleRate*.45);
        while(f>high)f*=.5;while(f<hz(24))f*=2;
        v.step[i]=f/sampleRate;v.phase[i]=std::fmod((double)l.clock*v.step[i],1.0);
    }
    v.percussion=first&&c.percussion ? (c.percSoft?.072f:.12f):0;
    v.percDecay=c.percSlow?percussionDecaySlow:percussionDecay;
    v.perStep=std::min(base*c.percussion,sampleRate*.45)/sampleRate;
    v.click=c.click*.06f;
}
float HammondEngine::renderVoice(Voice& v,Layer& l,const std::array<float,9>& bars,float leak,int attack,int releaseSamples)
{
    if(!v.active)return 0;
    if(v.releasing){
        if(v.releaseAge>=releaseSamples){v.active=false;v.envelope=0;return 0;}
        const auto releasePhase = static_cast<float>(++v.releaseAge)
            / static_cast<float>(releaseSamples);
        // sin(pi/2 + pi*t) == cos(pi*t); reuse the organ wavetable so the
        // release envelope does not call cos() for every releasing voice/sample.
        v.envelope=v.releaseStart*.5f*(1.f+sine(.25+.5*releasePhase));
    }else v.envelope=.24f*std::min(1.f,(float)++v.age/attack);
    float sum=0;
    for(size_t i=0;i<ratios.size();++i){
        sum+=sine(v.phase[i])*(i<9?bars[i]:leak*.002f);
        v.phase[i]+=v.step[i];v.phase[i]-=std::floor(v.phase[i]);
    }
    if(v.percussion>1e-6f){
        sum+=sine(v.perPhase)*v.percussion;
        v.perPhase+=v.perStep;v.perPhase-=std::floor(v.perPhase);
        v.percussion *= v.percDecay;
    }
    if(v.click>1e-7f){
        l.noise=l.noise*1664525u+1013904223u;
        sum+=((float)(l.noise>>8)/8388608.f-1)*v.click;
        v.click *= clickDecay;
    }
    return v.transition.process(sum*v.envelope*v.velocity);
}
void HammondEngine::process(juce::AudioBuffer<float>& mainOutput,const juce::MidiBuffer& host,
    std::array<Config,layerCount>& configs,const std::array<juce::MidiBuffer,layerCount>* routed)
{
    juce::ScopedNoDenormals noDenormals;
    for(int index=0;index<layerCount;++index){
        auto& c=configs[(size_t)index];auto& l=layers[(size_t)index];
        auto& out=c.routing.mixDestination ? *c.routing.mixDestination : mainOutput;
        if(!c.routing.enabled){if(l.enabled)unload(index);continue;}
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
            for(size_t i=0;i<9;++i){
                const int b=i==8&&c.percussion?0:c.bars[i];
                l.bars[i].setTargetValue(b?.085f*std::pow(10.f,(b-8)*3.f/20):0.f);
            }
            l.gain.setTargetValue(c.routing.gain);l.level.setTargetValue(c.level*presetTrim(c.preset));
            l.leakage.setTargetValue(c.leakage);l.drive.setTargetValue(c.drive);
            l.pan.setTargetValue(c.routing.pan);
            l.rotaryDepth.setTargetValue(l.leslie?1.f:0.f);
            // Scanner depth in ms of delay modulation (V1..V3 / C1..C3);
            // vibrato is fully wet, chorus mixes the dry signal 50/50.
            {
                static constexpr std::array<float,3> depthMs {.12f,.25f,.40f};
                const int v=c.vibrato;
                l.vibDepth.setTargetValue(v==0?0.f:depthMs[(size_t)((v-1)%3)]);
                l.vibWet.setTargetValue(v==0?0.f:v<=3?1.f:.5f);
            }
            l.balance.setTargetValue(c.leslieBalance);
            l.speed[0].setTargetValue(l.leslie==0?0.f:l.leslie==1?.65f:5.4f);
            l.speed[1].setTargetValue(l.leslie==0?0.f:l.leslie==1?.8f:6.2f);
        };
        setTargets();
        if(!c.routing.sustainEnabled)for(int ch=0;ch<16;++ch)if(l.sustain[(size_t)ch]){
            l.sustain[(size_t)ch]=false;for(auto& v:l.voices)if(v.channel==ch&&!v.down)release(v);}
        const auto hasVoices = [&l] {
            return std::any_of(l.voices.begin(), l.voices.end(),
                               [](const auto& voice) { return voice.active; });
        };
        // Sleep only after the previous notes and effect tails have drained.
        // MIDI wakes the normal sample-accurate path on the very next block.
        if (!l.tailPending && !hasVoices() && host.isEmpty() && local.isEmpty())
        {
            const auto count = out.getNumSamples();
            for (auto& value : l.bars) value.skip(count);
            for (auto& value : l.channelGain) value.skip(count);
            for (auto* value : { &l.gain, &l.drive, &l.leakage, &l.level,
                                 &l.pan, &l.rotaryDepth, &l.vibDepth, &l.vibWet, &l.balance }) value->skip(count);
            for (size_t rotor = 0; rotor < l.speed.size(); ++rotor)
            {
                const auto before = l.speed[rotor].getCurrentValue();
                const auto rampSamples = juce::jmin(count, l.speed[rotor].getNumSamplesToReachTarget());
                const auto after = l.speed[rotor].skip(count);
                const auto speedSum = rampSamples > 0
                    ? 0.5 * rampSamples * (before + after) + 0.5 * (after - before)
                        + (count - rampSamples) * after
                    : count * after;
                l.rotorPhase[rotor] += speedSum / sampleRate;
                l.rotorPhase[rotor] -= std::floor(l.rotorPhase[rotor]);
            }
            l.clock += static_cast<uint64_t>(count);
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
        const int attackSamples=std::max(1,(int)(sampleRate*layerAttackSeconds(c.routing.attack)));
        const int releaseSamples=std::max(1,(int)(sampleRate*layerReleaseSeconds(c.routing.release)));
        std::array<Voice*, Sf2Engine::maxPolyphonyPerLayer> activeVoices {};
        size_t activeCount = 0;
        const auto collectActiveVoices = [&]
        {
            activeCount = 0;
            for (auto& voice : l.voices)
                if (voice.active) activeVoices[activeCount++] = &voice;
        };
        collectActiveVoices();
        bool audioPathNeeded = l.tailPending || activeCount > 0;
        for(int s=0;s<out.getNumSamples();++s){
            bool event=false;
            while(hi!=host.cend()&&(*hi).samplePosition<=s){message(index,(*hi).getMessage(),c);++hi;event=true;}
            while(li!=local.cend()&&(*li).samplePosition<=s){message(index,(*li).getMessage(),c);++li;event=true;}
            if(event){setTargets();collectActiveVoices();}
            if (activeCount == 0 && !l.tailPending)
            {
                // Controllers still need sample-accurate state updates, but
                // an idle organ has no oscillators to render. Advance ramps
                // and rotor/delay time while skipping the nonlinear voice,
                // rotary interpolation, and stereo mix work for this sample.
                for (auto& value : l.bars) value.skip(1);
                for (auto& value : l.channelGain) value.skip(1);
                l.leakage.skip(1);
                l.drive.skip(1);
                l.gain.skip(1);
                l.level.skip(1);
                l.pan.skip(1);
                l.rotaryDepth.skip(1);
                l.vibDepth.skip(1);l.vibWet.skip(1);l.balance.skip(1);
                l.vibDelay[(size_t)l.vibPosition]=0.f;
                l.vibPosition=(l.vibPosition+1)%(int)l.vibDelay.size();
                l.vibPhase+=6.9/sampleRate;l.vibPhase-=std::floor(l.vibPhase);
                for (size_t rotor = 0; rotor < l.speed.size(); ++rotor)
                {
                    l.rotorPhase[rotor] += l.speed[rotor].getNextValue() / sampleRate;
                    l.rotorPhase[rotor] -= std::floor(l.rotorPhase[rotor]);
                    l.delay[rotor][(size_t) l.delayPosition] = 0.0f;
                }
                l.crossover += cross * (0.0f - l.crossover);
                l.delayPosition = (l.delayPosition + 1) % (int) l.delay[0].size();
                ++l.clock;
                continue;
            }
            audioPathNeeded = true;
            std::array<float,9> bars;for(size_t i=0;i<9;++i)bars[i]=l.bars[i].getNextValue();
            std::array<float,16> channel;for(size_t i=0;i<16;++i)channel[i]=l.channelGain[i].getNextValue();
            const float leak=l.leakage.getNextValue();float sample=0;
            size_t survivors=0;
            for(size_t i=0;i<activeCount;++i)
            {
                auto& v=*activeVoices[i];
                sample+=renderVoice(v,l,bars,leak,attackSamples,releaseSamples)*channel[(size_t)v.channel];
                if(v.active)activeVoices[survivors++]=&v;
            }
            activeCount=survivors;
            const float drive=l.drive.getNextValue();
            if (drive > 0.0f)
                sample = sample * (1 - drive) + std::tanh(2 * sample * (1 + drive * 8))
                    / std::tanh(2.f) * drive / (1 + drive * 2);
            {
                // Scanner vibrato/chorus on the summed organ signal.
                l.vibDelay[(size_t)l.vibPosition]=sample;
                const float wet=l.vibWet.getNextValue(),depthMs=l.vibDepth.getNextValue();
                l.vibPhase+=6.9/sampleRate;l.vibPhase-=std::floor(l.vibPhase);
                if(wet>0.0001f){
                    const double offset=(.0012+.001*depthMs*(1+sine(l.vibPhase)))*sampleRate;
                    const int whole=(int)std::floor(offset),size=(int)l.vibDelay.size();
                    const int a=(l.vibPosition-whole+size)%size,b=(a+size-1)%size;
                    const float fraction=(float)(offset-whole);
                    const float modulated=l.vibDelay[(size_t)a]+fraction*(l.vibDelay[(size_t)b]-l.vibDelay[(size_t)a]);
                    sample=sample*(1-wet)+modulated*wet;
                }
                l.vibPosition=(l.vibPosition+1)%(int)l.vibDelay.size();
            }
            l.crossover+=cross*(sample-l.crossover);
            const std::array<float,2> bands {l.crossover,sample-l.crossover};
            float left=0,right=0;const float depth=l.rotaryDepth.getNextValue();
            const float balance=l.balance.getNextValue();
            const std::array<float,2> bandGain {std::min(2.f,2*(1-balance)),std::min(2.f,2*balance)};
            for(size_t r=0;r<2;++r){
                l.rotorPhase[r]+=l.speed[r].getNextValue()/sampleRate;
                l.rotorPhase[r]-=std::floor(l.rotorPhase[r]);
                const float mod=sine(l.rotorPhase[r])*depth;
                auto& delay=l.delay[r];delay[(size_t)l.delayPosition]=bands[r];
                // Wrap integer indices, not a floating-point position. At
                // 48 kHz a tiny negative rounding error can otherwise round
                // up to delay.size() after wrapping and read past the buffer.
                const double offset=(.006+mod*(r?.00012:.00006))*sampleRate;
                const int whole=(int)std::floor(offset), size=(int)delay.size();
                const int a=(l.delayPosition-whole+size)%size,b=(a+size-1)%size;
                const float fraction=(float)(offset-whole);
                const float value=(delay[(size_t)a]+fraction*(delay[(size_t)b]-delay[(size_t)a]))
                                  *(.82f+mod*(r?.05f:.03f))*bandGain[r];
                // Rotary speaker as a stereo pan: the horn sweeps wide, the drum opposite and narrower.
                const float pan=juce::jlimit(-1.f,1.f,mod*(r?1.f:-.7f));
                left+=value*std::sqrt(.5f*(1-pan));right+=value*std::sqrt(.5f*(1+pan));
            }
            l.delayPosition=(l.delayPosition+1)%(int)l.delay[0].size();
            scratch.setSample(0,s,left);
            scratch.setSample(1,s,right);
            ++l.clock;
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
        if (hasVoices() || effectPeak > 0.000001f || peak > 0.000001f * outputCalibration)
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
