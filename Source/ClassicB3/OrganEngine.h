// Classic B3: tonewheel organ engine (91 free-running wheels, one drawbar set).
// Self-contained so another host (e.g. Classic Player) can reuse it: it needs only
// juce_audio_basics, juce_dsp and juce_data_structures, never the app or plug-in wrapper.
// It listens to every MIDI channel; the host filters channel and key range before calling.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_data_structures/juce_data_structures.h>
#include <array>
#include <memory>
#include <vector>

class OrganEngine
{
public:
    struct Params
    {
        std::array<int, 9> bars {8, 8, 8, 0, 0, 0, 0, 0, 0};
        int percussion = 0;            // 0 off, 1 = 2nd harmonic, 2 = 3rd harmonic
        bool percSoft = false, percSlow = false;
        int vibrato = 0;               // 0 off, 1..3 = V1..V3, 4..6 = C1..C3
        int leslie = 1;                // 0 stop, 1 slow, 2 fast
        float drive = 0.1f, click = 0.25f, leakage = 0.15f, reverb = 0.15f;
        float volume = 0.75f;
        // Host options (the Classic B3 app leaves them at the defaults).
        bool velocityFromNote = false; // key level follows the note-on velocity
        float releaseSeconds = 0.006f;
        float attackSeconds = 0.0f;    // longer than the contact closing = swell-in
        // Rotary cabinet. The defaults are the reference voicing.
        bool rotaryPower = true;       // false = speaker simulation bypassed
        int mics = 0;                  // 0 wide pair, 1 XY pair, 2 mono
        float hornSpeed = 0.5f, drumSpeed = 0.5f, drumGain = 0.5f, distance = 0.3f,
              reflections = 0.0f, acceleration = 0.5f;
        // Fine voicing; the defaults keep the previous sound.
        float tune = .5f, clickOff = .3f, percLevel = .5f, percDecay = .5f, vibRate = .5f, vibAmount = .5f, hornWidth = .5f, drumWidth = .5f, dryLevel = 0.f;
    };

    struct Preset { const char* name; Params params; };
    static const std::vector<Preset>& presets();
    static Params validated(Params);
    static juce::ValueTree toValueTree(const Params&);
    static Params fromValueTree(const juce::ValueTree&);   // missing values keep their defaults

    void prepare(double sampleRate, int maxBlock);
    void reset();
    bool isActive() const; // a key is still sounding
    // Adds nothing: overwrites the buffer (1 or 2 channels) with the organ output.
    void process(juce::AudioBuffer<float>&, const juce::MidiBuffer&, const Params&);

private:
    static constexpr int numWheels = 91, lowestWheelNote = 24, numKeys = 128;

    struct Contact { int wheel = 0, delay = 0; float level = 0; };
    struct Key
    {
        bool down = false, sustained = false, sounding = false;
        std::array<Contact, 9> contacts {};
        float noise = 0, gain = 1;
    };

    void handle(const juce::MidiMessage&, const Params&);
    void noteOn(int note, const Params&);
    void noteOff(int note);
    float render(int start, int count, const Params&, double tuning);
    static int wheelFor(int note, int bar);
    float random();
    bool primed = false;
    static float read(const std::vector<float>&, int writePos, float delaySamples);

    double rate = 48000.0;
    std::array<Key, numKeys> keys {};
    std::array<double, numWheels> phase {}, step {};
    std::array<float, numWheels> taper {};
    float lastNoise = 0, offNoise = 0;
    juce::dsp::LinkwitzRileyFilter<float> crossover;
    std::array<float, 2> hornTop {};
    std::array<juce::SmoothedValue<float>, 9> bars;
    juce::SmoothedValue<float> drive, leakage, volume, expression, midiVolume, vibDepth, vibWet;
    bool sustain = false;
    float percEnv = 0, percStep = 1;
    int percHarmonic = 0;
    uint32_t seed = 0x2545f491u;

    std::vector<float> mono;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;

    std::vector<float> vibLine, hornLine, drumLine;
    int vibPos = 0, rotorPos = 0;
    double vibPhase = 0, hornPhase = 0, drumPhase = 0.37;
    float hornSpeed = 0, drumSpeed = 0, dcX = 0, dcY = 0;
    juce::Reverb reverb;
};
