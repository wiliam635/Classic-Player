#pragma once
#include "Sf2Engine.h"
#include "AudioTransition.h"
#include "LayerEffects.h"
#include "ClassicB3/OrganEngine.h"
#include <juce_data_structures/juce_data_structures.h>

// Organ layer: the Classic B3 tonewheel engine plus the layer's routing, MIDI learn and effects.
class HammondEngine
{
public:
    static constexpr int layerCount = Sf2Engine::layerCount;
    // Factory DX7 reference including its processor -18 dB trim, same note/velocity. Applied
    // after tone/effects so registration and drive character are preserved.
    static constexpr float outputCalibration = 1.0f;
    struct Config
    {
        Sf2Engine::LayerConfig routing;
        std::array<int,9> bars {8,8,7,6,8,5,4,3,2};
        int leslie = 1, percussion = 0, preset = 0;
        float click = .15f, leakage = .12f, drive = .08f, level = .75f;
        static constexpr int learnCount = 15;
        std::array<int,15> cc {{-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1}};
        std::array<int,15> channel {};
        int learning = -1; // 0..8 drawbars, 9 Leslie, 10 level, 11 click, 12 leakage, 13 drive, 14 reverb
        // Scanner vibrato/chorus: 0 off, 1..3 = V1..V3, 4..6 = C1..C3.
        int vibrato = 0;
        bool percSoft = false, percSlow = false;
        float leslieBalance = .5f; // older programs; now expressed by drumGain
        // Classic B3 organ reverb and rotary cabinet.
        float organReverb = 0.f;
        bool rotaryPower = true;
        int mics = 0;
        float hornSpeed = .5f, drumSpeed = .5f, drumGain = .5f, distance = .3f, reflections = 0.f, acceleration = .5f;
        // Fine voicing; the defaults keep the previous sound.
        float tune = .5f, clickOff = .3f, percLevel = .5f, percDecay = .5f, vibRate = .5f, vibAmount = .5f, hornWidth = .5f, drumWidth = .5f, dryLevel = 0.f;
    };
    static juce::StringArray presetNames();
    // Earlier registrations keep their index (and level) so saved programs are unchanged;
    // the selectors list only those from this index on.
    static constexpr int firstListedPreset = 50;
    static Config preset(int index);
    static Config validated(Config);
    static juce::ValueTree save(const Config&, int layer);
    static Config restore(const juce::ValueTree&);
    void prepare(double rate, int block);
    void unload(int layer);
    void stopAllSounds();
    float getLayerPeak(int layer) const { return peaks[(size_t)layer].load(); }
    void process(juce::AudioBuffer<float>&, const juce::MidiBuffer&,
                 std::array<Config,layerCount>&,
                 const std::array<juce::MidiBuffer,layerCount>* routed = nullptr);
private:
    struct Layer
    {
        OrganEngine organ;
        juce::MidiBuffer organMidi;
        std::array<std::array<int,128>,16> sounding {}; // output note for each held input note, -1 free
        std::array<float,16> volume {}, expression {};
        juce::SmoothedValue<float> swell, gain, level, pan;
        bool pedalSent = false;
        int leslie = 1;
        int configuredLeslie = -1;
        std::array<float,2> lowpass {}, compressor {};
        LayerEqState eq;
        NordLayerEffects organEffects;
        LayerReverb reverb;
        uint64_t quietSamples = 0;
        bool enabled = false;
        bool tailPending = false;
    };
    void message(int layer, const juce::MidiMessage&, Config&);
    static OrganEngine::Params params(const Config&, int leslie);
    std::array<Layer,layerCount> layers;
    std::array<std::atomic<float>,layerCount> peaks {};
    juce::AudioBuffer<float> scratch;
    double sampleRate = 48000;
};
