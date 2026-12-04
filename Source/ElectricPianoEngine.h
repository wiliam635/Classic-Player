#pragma once
#include <juce_data_structures/juce_data_structures.h>
#include "Sf2Engine.h"
#include "LayerEffects.h"
#include "ElectricPiano/ElectricPiano.h"
#include "ElectricPiano/Presets.h"
#include "ElectricPiano/AppEffects.h"

class ElectricPianoEngine
{
public:
    static constexpr int layerCount = Sf2Engine::layerCount;
    struct Config {
        Sf2Engine::LayerConfig routing;
        // Normalised volume, release, brightness, bark, pan rate (0.5..12 Hz), depth.
        ep::Controls controls = ep::factoryPresets[0];
        cr::Params panel = [] { cr::Params p; p.panOn = 1.f; return p; }(); // a new Rhodes starts with Vari-Pan on
        int preset = 0;
        static constexpr int controlCount = 6 + cr::numParams;
        std::array<int,controlCount> cc = [] { std::array<int,controlCount> a {}; a.fill(-1); return a; }(), channel {};
        int learning = -1;
    };
    static Config validated(Config);
    static void applyPreset(Config&, int);
    static const char* presetName(int);
    static juce::ValueTree save(const Config&, int layer);
    static Config restore(const juce::ValueTree&);
    void prepare(double rate, int block);
    void unload(int layer);
    void stopAllSounds();
    float getLayerPeak(int layer) const { return peaks[(size_t)layer].load(); }
    void process(juce::AudioBuffer<float>&, const juce::MidiBuffer&,
                 std::array<Config,layerCount>&,
                 const std::array<juce::MidiBuffer,layerCount>* routed=nullptr);
private:
    struct Layer {
        ep::ElectricPiano piano;
        cr::PanelEffects panelEffects;
        cr::Noise noise; float pedalEnvelope=0; std::array<bool,16> pedal {};
        std::array<std::array<int,128>,16> notes {};
        std::array<float,16> volume {}, expression {};
        std::array<juce::SmoothedValue<float>,16> channelGain;
        juce::SmoothedValue<float> gain, pan, level, brightness, drive, depth, speed;
        double phase=0;
        std::array<float,2> lowpass {}, compressor {};
        float tone=0;
        LayerEqState eq;
        NordLayerEffects effects;
        LayerReverb reverb;
        bool enabled=false, tailPending=false;
        uint64_t quietSamples=0;
    };
    void message(int, const juce::MidiMessage&, Config&);
    std::array<Layer,layerCount> layers;
    std::array<std::atomic<float>,layerCount> peaks {};
    juce::AudioBuffer<float> scratch, faders;
    double sampleRate=48000;
};
