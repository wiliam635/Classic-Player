#pragma once
#include <array>
#include <string>
#include <cstdint>

namespace ep {
struct Parameters {
#define PARAM(k,v) double k = v;
#include "Parameters.inc"
#undef PARAM
};
struct Biquad {
    double b0=1,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
    double tick(double x) noexcept;
    double magnitude(double f, double sr) const noexcept;
    static Biquad low(double sr,double f,double q);
    static Biquad high(double sr,double f,double q);
    static Biquad peak(double sr,double f,double q,double db);
};
class ElectricPiano {
public:
    // Controle e áudio devem ser chamados sequencialmente pela mesma thread.
    bool loadParameters(const std::string& path, std::string* error=nullptr);
    void prepare(double sampleRate);
    ElectricPiano();
    void reset() noexcept;
    void allNotesOff(int channel, bool immediate) noexcept;
    void setRelease(double scale) noexcept;
    void setVoicing(float tuning,float noise,float timbre,float hardness,float strike,float model) noexcept { tuning_=tuning;noise_=noise;timbre_=timbre;hardness_=hardness;strike_=strike;model_=model; }
    void setChannelGain(int channel, float gain) noexcept;
    void noteOn(int note, float velocity, int channel=0) noexcept;
    void noteOff(int note, int channel=0) noexcept;
    void pitchBend(int channel,int value) noexcept;
    void setVoiceLimit(int limit) noexcept;
    void sustain(bool down, int channel=0) noexcept;
    void process(float* mono, int n) noexcept;
    int activeVoices() const noexcept;
    double eqMagnitude(double frequency) const noexcept;
    double targetMagnitude(double frequency) const noexcept;
    double sampleRate() const noexcept { return sr_; }
private:
    struct Voice {
        bool active=false, held=false; int note=0, os=1, channel=0;
        std::uint64_t age=0; std::uint32_t rng=1;
        Parameters p;
        struct Partial { double sn=0, cs=1, rs=0, rc=1, amplitude=0, decay=0; };
        std::array<Partial,15> harmonics{};
        int harmonicCount=0;
        std::array<double,4> sn{}, cs{}, rs{}, rc{};
        std::array<bool,4> mode{};
        double e1=1,e2=1,ea=1,eb=1,em2=1,em3=1,eh=1;
        double s1=1,s2=1,sa=1,sb=1,sm2=1,sm3=1,sh=1;
        double time=0, f=0, rate=0, gain=0, mix=0,d1=0,d2=0, drive=0,off=0,wid=1,q=1;
        double m2a=0,m3a=0,m2d=0,m3d=0,ham=0,release=1,relStep=1,relBase=1;
        double prevFlux=0,last=0,tail=0,tailStep=0;
        int tailLeft=0;
        Biquad noise, noiseLow, noiseExtra, noiseLowExtra;
        std::array<Biquad,4> anti;
    };
    std::array<double,16> bend_{};
    void retune(Voice&) noexcept;
    int voiceLimit_=64;
    float tuning_=0,noise_=0,timbre_=0,hardness_=0,strike_=0,model_=4;
    Parameters base_;
    std::array<Parameters,128> notes_{};
    std::array<Voice,64> voices_{};
    std::array<std::array<double,6>, sizeof(Parameters)/sizeof(double)> curves_{};
    std::array<int, sizeof(Parameters)/sizeof(double)> order_{};
    int curveCount_=0;
    bool usePoints_=true; // um JSON carregado substitui o timbre embutido
    bool eqDirty_=true;
    double sr_=44100, releaseScale_=1; std::array<bool,16> pedal_{}; std::array<float,16> channelGain_{}; std::uint64_t age_=0;
    static constexpr int bands=28;
    std::array<Biquad,bands+5> eq_{};
    void buildNotes(); void buildEQ();
    double tick(Voice& v) noexcept;
};
}
