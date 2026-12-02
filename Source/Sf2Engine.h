#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <fluidsynth.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>
#include "LayerEffects.h"
#include "VelocityCurve.h"
#include "NordMorph.h"
#include "NordSplit.h"
#include "NordArpeggiator.h"

// Sustain pedal polarity, one setting for the whole instrument: when inverted, CC64 value v is read as 127 - v by every
// engine. Switch-type pedals exist in both polarities, so this is a property of the pedal, not of a layer.
inline std::atomic<bool>& globalSustainInverted() { static std::atomic<bool> flag { false }; return flag; }
// Global transpose in semitones (-12..+12), shared by every engine. It is added to each layer's own octave shift
// after the layer's key range has been checked, so key splits stay on the physical keys.
inline std::atomic<int>& globalTranspose() { static std::atomic<int> semitones { 0 }; return semitones; }
inline int noteShift(int octave) { return octave * 12 + globalTranspose().load(std::memory_order_relaxed); }
inline int sustainPedalValue(int value) { return globalSustainInverted().load(std::memory_order_relaxed) ? 127 - value : value; }

class Sf2Engine
{
public:
    // Six channels are visible on first launch; additional channels can be
    // created with + LAYER without the former eight-layer ceiling.
    static constexpr int defaultLayerCount = 6;
    static constexpr int layerCount = 16;
    static constexpr int polyphonyPerLayer = 128;
    static constexpr int maxPolyphonyPerLayer = 256;

    struct LayerConfig
    {
        bool enabled = true;
        bool mono = false; // Mono legato: one voice at a time, without a gap.
        bool portamento = false;
        bool sustainEnabled = true;
        // Set by the processor (not saved): this CC is already a mapped control of the app (a learned fader, master, ...),
        // so the NPNO engine must not also apply it as MIDI channel volume / expression.
        bool ignoreChannelVolumeCC7 = false;
        bool ignoreChannelVolumeCC11 = false;
        int midiChannel = 0; // New layers default to OMNI; Drum Pads override to channel 10.
        int muteCC = -1;
        int muteCCChannel = -1;
        // Learned layer controls belong to the Classic mixer, not to every
        // SoundFont listening on the same MIDI channel.
        // One slot per ClassicPlayerAudioProcessor::LearnTarget (static_assert in PluginProcessor.h).
        std::array<int, 10> learnedControlCCs { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
        std::array<int, 10> learnedControlChannels { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
        NordSplit nordSplit;
        NordArpSettings nordArp;
        int lowNote = 0;
        int highNote = 127;
        int lowVelocity = 1;
        int highVelocity = 127;
        // Test the incoming MIDI velocity before any layer-specific curve.
        // Note-off and sustain must never be gated by this range.
        bool acceptsVelocity(int velocity) const noexcept
        {
            return velocity >= lowVelocity && velocity <= highVelocity;
        }
        int octave = 0;
        int polyphony = polyphonyPerLayer;
        int velocityCurve = 0; // 0 linear, 1 soft, 2 hard, 3 calibrated (NPNO)
        bool velocitySensitivityOff = false; // fixed MIDI velocity while preserving the saved curve
        // 4 selects the user curve. Keep the table when another mode is
        // selected so switching back does not erase the user's drawing.
        VelocityTable velocityTable = linearVelocityTable();
        int velocityEditorMode = 0; // 0 shaper, 1 freehand
        int velocityOutputMin = 1, velocityOutputMax = 127;
        float velocitySlope = 0.0f;
        bool velocityCalibrationEnabled = false;
        int velocitySoftInput = 20;
        int velocityMidInput = 64;
        int velocityHardInput = 108;
        int pianoTimbre = -1; // Neutral/OFF until the user explicitly selects Soft/Mid/Bright.
        float pianoDecaySeconds = 15.0f; // NPNO sustained tail; old performances stay unchanged
        bool pianoSoftRelease = false; // optional gentler NPNO key-up, independent of sustain
        int pianoTimbreFloor = 1; // NPNO: lowest velocity (1-127) used to choose the sample layer; volume still follows the real velocity
        int pianoDynamicCompression = 0; // 0 off, 1-3 lift quiet notes without changing sample layer
        bool pianoPedalResonance = false; // opt-in NPNO pedal-down bank; disabled for existing performances
        bool pianoReleaseSamplesEnabled = false; // NPNO key-off bank is reserved for Upright Piano categories
        // NPNO piano model measured against a reference Nord-style player (see docs/NPNO-PIANO-MODEL.md).
        // pianoDynamicsExponent: voice level follows velocity^exponent (1 = old linear law). Only the volume
        // changes; the sample/timbre layer is still chosen from the shaped velocity.
        float pianoDynamicsExponent = 1.0f;
        // pianoNaturalDecay: after the recorded decay ends and the sustain loop starts, the note keeps
        // decaying at a per-key rate (instead of holding the loop level until the global tail fades it).
        bool pianoNaturalDecay = false;
        // Reference model (measured against a reference player with five NPNOs): fixed velocity law and Dyn exponents
        // 0.82/0.65/0.50 applied to the velocity before layer choice, layers normalised so the dynamics do not
        // depend on the file, release floor of ~0.67 s, and a 2 ms attack. Off for saved programs.
        bool pianoReferenceModel = false;
        bool pianoLongRelease = false; // doubles the NPNO release
        bool pianoStringRes = false;   // sympathetic string resonance (follows the sustain pedal)
        NordEffectSettings nordFx;
        NordMorphSettings nordMorph;
        float gain = 0.8f;
        float pan = 0.0f;
        int outputBus = 0; // 0 main, 1..8 additional stereo pairs, 9..26 mono channels
        juce::AudioBuffer<float>* mixDestination = nullptr; // runtime only
        float attack = 5.0f;
        float decayMs = 0.0f; // 0 bypasses the additional ADSR stage for old programs.
        float sustainLevel = 100.0f;
        float release = 50.0f;
        float cutoff = 100.0f;
        float eqLow = 0.0f;
        float eqMid = 0.0f;
        float eqHigh = 0.0f;
        float eqLowFrequency = 220.0f;
        float eqMidFrequency = 1200.0f;
        float eqHighFrequency = 4200.0f;
        float eqLowQ = 0.707f;
        float eqMidQ = 1.0f;
        float eqHighQ = 0.707f;
        // Dedicated source filters.  Their bypass values deliberately sit at
        // the useful ends of the range, so old programs remain unchanged.
        float highPassHz = 20.0f;
        float lowPassHz = 20000.0f;
        // The front-panel REVERB and COMP knobs are the effect mix amounts.
        // Their detailed parameters are kept independently so SF2 and DX7
        // routing remains source-specific and predictable.
        float reverb = 0.0f;
        float reverbSize = 55.0f;
        float reverbDamping = 45.0f;
        float reverbWidth = 100.0f;
        float compressor = 0.0f;
        float compressorThreshold = -18.0f;
        float compressorRatio = 4.0f;
        float compressorAttack = 10.0f;
        float compressorRelease = 120.0f;
        float compressorMakeup = 0.0f;
        float sf2Chorus = 0.0f; // Off by default; independent of DX7 chorus.
        float sf2ChorusRate = 0.8f; // Hz
        float sf2ChorusDepth = 8.0f; // ms
        // Used only by DX7 layers.  Keeping it in the common routing config
        // preserves source-specific controls without mixing their engines.
        float dx7Chorus = 20.0f;
        // Enables the keyboard modulation source (CC1/LFO) for SF2 and DX7.
        bool modulationEnabled = false;
        bool pitchBendEnabled = true;
    };

    struct Preset
    {
        juce::String name;
        int bank = 0;
        int program = 0;
    };

    Sf2Engine();
    ~Sf2Engine();

    void prepare(double sampleRate, int maximumBlockSize);
    void reset();
    // Prepared synths own their resources independently of the rendering lock.
    struct PreparedSoundFont;
    juce::Result prepareSoundFont(int layer, const juce::File& file,
                                 std::shared_ptr<PreparedSoundFont>& prepared);
    juce::Result installSoundFont(int layer, const std::shared_ptr<PreparedSoundFont>& prepared);
    juce::Result loadSoundFont(int layer, const juce::File& file);
    void unloadSoundFont(int layer);
    // Moves the loaded SoundFont (synth, settings, path) of one layer into another without re-reading it;
    // the destination's previous synth ends up in the source layer, which the caller unloads or overwrites.
    bool moveSoundFont(int from, int to);
    // Sends an explicit panic to every synth before a performance is replaced.
    void stopAllSounds();
    void stopLayerSounds(int layer);
    void process(juce::AudioBuffer<float>& output, const juce::MidiBuffer& midi,
                 const std::array<juce::MidiBuffer, layerCount>* routedMidi = nullptr);

    LayerConfig getConfig(int layer) const;
    void setConfig(int layer, const LayerConfig& config);
    void setRuntimeConfig(int layer, const LayerConfig& config);
    juce::String getSoundFontPath(int layer) const;
    std::vector<Preset> getPresets(int layer) const;
    bool hasPresets(int layer) const;
    juce::String getSelectedPresetName(int layer) const;
    int getSelectedBank(int layer) const;
    int getSelectedProgram(int layer) const;
    void selectPreset(int layer, int bank, int program);
    void sendController(int layer, int controller, int value);
    float getLayerPeak(int layer) const;
    // FluidSynth settings enumerate Core Audio devices, which blocks while the audio thread runs a
    // callback. Loading an SF2 under the processor lock (removeLayer, migrations) therefore takes a
    // spare, already-built settings object; this refills the pool from a context that holds no lock.
    void topUpSpareSettings(int maxToCreate = 4);
    // Times a load had to build settings itself (pool empty). Must stay 0 for loads made under the audio lock.
    int onDemandSettingsCount() const noexcept { return onDemandSettings.load(std::memory_order_relaxed); }

private:
    struct SettingsDeleter { void operator()(fluid_settings_t* p) const { if (p) delete_fluid_settings(p); } };
    using SettingsPtr = std::unique_ptr<fluid_settings_t, SettingsDeleter>;
    SettingsPtr takeSpareSettings();
    std::mutex spareSettingsMutex;
    std::vector<SettingsPtr> spareSettings;
    static constexpr size_t spareSettingsTarget = 64;
    static constexpr int spareSettingsAtStartup = 32; // the rest is filled in the background by the timer
    std::atomic<int> onDemandSettings { 0 };
    struct SynthDeleter { void operator()(fluid_synth_t* p) const { if (p) delete_fluid_synth(p); } };

    struct Layer
    {
        std::unique_ptr<fluid_settings_t, SettingsDeleter> settings;
        std::unique_ptr<fluid_synth_t, SynthDeleter> synth;
        LayerConfig config;
        // Keep the last user/state values separate from per-block render
        // values (which can include MIDI morph offsets).
        LayerConfig storedConfig;
        juce::String soundFontPath;
        int soundFontId = -1;
        int selectedBank = 0;
        int selectedProgram = 0;
        int monoNote = -1;
        int monoChannel = 1;
        std::array<bool, 16> sustainDown {};
        std::array<bool, 16 * 128> heldNotes {};
        std::array<float, 16 * 128> heldVelocities {};
        std::array<uint64_t, 16 * 128> heldNoteOrder {};
        uint64_t heldNoteSequence = 0;
        int lastCutoff = -1;
        int lastReverb = -1;
        int lastPortamento = -1;
        int lastMono = -1;
        float lastAppliedAttackTimecents = -100000.0f;
        float lastAppliedDecayTimecents = -100000.0f;
        float lastAppliedSustainCentibels = -100000.0f;
        float lastAppliedReleaseTimecents = -100000.0f;
        std::array<unsigned int, 2> lastMuteVolumeChannels {};
        float modulationAmount = 0.0f;
        double modulationPhase = 0.0;
        bool effectTailPending = false;
        uint64_t effectQuietSamples = 0;
        std::array<float, 2> filterState { 0.0f, 0.0f };
        std::array<float, 2> highPassInput { 0.0f, 0.0f };
        std::array<float, 2> highPassOutput { 0.0f, 0.0f };
        std::array<float, 2> lowPassState { 0.0f, 0.0f };
        juce::SmoothedValue<float> gain;
        std::array<float, 2> compressorEnvelope { 0.0f, 0.0f };
        LayerEqState eq;
        LayerReverb nativeReverb;
        std::array<float, 4> lastReverbParameters { -1.0f, -1.0f, -1.0f, -1.0f };
        std::array<float, 3> lastChorusParameters { -1.0f, -1.0f, -1.0f };
        std::atomic<float> peak { 0.0f };
    };

    void createSynth(Layer& layer, double sampleRate);
    void dispatchMidi(Layer& layer, const juce::MidiMessage& message);

    std::array<Layer, layerCount> layers;
    juce::AudioBuffer<float> scratch;
    std::array<uint64_t, layerCount> loadGenerations {};
    uint64_t prepareGeneration = 0;
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    mutable juce::CriticalSection lock;
};
