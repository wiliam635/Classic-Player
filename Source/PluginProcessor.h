#pragma once
#include <map>
#include <vector>
#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Sf2Engine.h"
#include "SampleEngine.h"
#include "NordSampleEngine.h"
#include "Dx7Engine.h"
#include "AnalogSynthEngine.h"
#include "HammondEngine.h"
#include "ElectricPianoEngine.h"
#include "NordOrganEngine.h"
#include "ContinuousPadBank.h"
#include "ExternalInstrumentHost.h"
#include <atomic>

class ClassicPlayerAudioProcessor final : public juce::AudioProcessor,
                                          private juce::MidiInputCallback,
                                          private juce::Timer
{
public:
    // Keep existing indices stable because mappings are serialized by index.
    enum class LearnTarget { volume = 0, cutoff, reverb, compressor, release, mute, off, pan, previousTimbre, nextTimbre, count };
    void beginMasterMidiLearn();
    void resetMasterMidiLearn();
    bool isMasterMidiLearning() const { return masterLearning.load(); }
    int masterMidiLearnCC() const { return masterCC.load(); }
    int masterMidiLearnChannel() const { return masterCCChannel.load(); }
    void beginMasterEqMidiLearn(int band);
    void clearMasterEqMidiLearn(int band);
    int masterEqMidiLearnCC(int band) const;
    int masterEqMidiLearnChannel(int band) const;
    bool isMasterEqMidiLearning(int band) const { return activeMasterEqLearn.load() == band; }
    void beginSplitLearn(int layer, bool upper);
    void cancelSplitLearn(int layer);
    bool isSplitLearning(int layer, bool upper) const { return activeSplitLearn.load() == layer * 2 + (upper ? 1 : 0); }
    void resetLayerSplit(int layer);
    void beginPanicMidiLearn();
    void resetPanicMidiLearn();
    bool isPanicMidiLearning() const { return panicLearning.load(); }
    int panicMidiLearnCC() const { return panicCC.load(); }
    int panicMidiLearnChannel() const { return panicCCChannel.load(); }
    juce::String currentSavedProgramName() const { return currentSavedProgram; }
    // Immediate MIDI/audio safety reset exposed to the standalone UI.
    void panic();
    // A source is chosen only when a new layer is created. The initial four
    // layers are SF2 by design.
    enum class LayerType { sf2 = 0, vst, dx7, analog, drumPads, hammond, continuousPads, nord, nordSample, nordOrgan, electricPiano };
    ContinuousPadBank& continuousPads(int layer) { return *continuousBanks[(size_t)layer]; }
    // Standalone pad strip (PADS mode): not tied to any layer.
    ContinuousPadBank& padStrip() { return padStripBank; }
    float padStripVolumeValue() const noexcept { return padStripVolume.load(std::memory_order_relaxed); }
    float padStripCutoffValue() const noexcept { return padStripCutoff.load(std::memory_order_relaxed); }
    void setPadStripVolume(float percent) { padStripVolume.store(juce::jlimit(0.0f, 100.0f, percent)); }
    void setPadStripCutoff(float percent) { padStripCutoff.store(juce::jlimit(0.0f, 100.0f, percent)); }
    // Loads the factory pads (in the background) for every empty slot.
    void ensurePadStripLoaded();
    explicit ClassicPlayerAudioProcessor(juce::File programStorageOverride = {});
    ~ClassicPlayerAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    double maxAudioGapMs() const noexcept { return maxBlockGapMs.load(std::memory_order_relaxed); }
    int audioGapCount() const noexcept { return blockGapCount.load(std::memory_order_relaxed); }
    double audioCpuUsagePercent() const noexcept
    {
        return juce::Time::getMillisecondCounter() - lastAudioBlockMs.load(std::memory_order_relaxed) > 1000
            ? 0.0 : audioLoad.getLoadAsPercentage();
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    juce::Result loadSoundFont(int layer, const juce::File& file,
                               const juce::String& category = {});
    juce::Result loadNordPiano(int layer, const juce::File& file,
                               const juce::String& category = {});
    juce::Result loadNordSample(int layer, const juce::File& file);
    void unloadNordSample(int layer);
    void unloadSoundFont(int layer);

    // Hosting is intentionally available only to the standalone application.
    // The Classic Player VST3/AU remains an instrument for the DAW, not a host.
    bool supportsExternalInstruments() const noexcept;
    juce::Result loadExternalInstrument(int layer, const juce::File& file);
    void unloadExternalInstrument(int layer);
    bool hasExternalInstrument(int layer) const;
    juce::String externalInstrumentName(int layer) const;
    juce::AudioProcessorEditor* createExternalInstrumentEditor(int layer);
    juce::Array<juce::File> availableExternalInstruments() const;
    void refreshExternalInstrumentLibrary();

    juce::String soundFontPath(int layer) const;
    Sf2Engine::LayerConfig layerConfig(int layer) const;
    void setLayerConfig(int layer, const Sf2Engine::LayerConfig& config);
    void setLayerReleaseControl(int layer, float release);
    juce::Result beginNordVelocityCalibration(int layer);
    juce::Result advanceNordVelocityCalibration(int layer);
    juce::Result finishNordVelocityCalibration(int layer);
    void cancelNordVelocityCalibration(int layer);
    int nordVelocityCalibrationStage(int layer) const;
    int nordVelocityCalibrationCount(int layer) const;
    std::vector<Sf2Engine::Preset> layerPresets(int layer) const;
    int layerPresetBank(int layer) const;
    int layerPresetProgram(int layer) const;
    void selectLayerPreset(int layer, int bank, int program);
    void sendLayerController(int layer, int controller, int value);
    float layerPeak(int layer) const;
    SampleEngine::VelocityInfo nordLastVelocity(int layer) const { return sampleEngine.getLastVelocity(layer); }
    float limiterInputLevel() const noexcept { return limiterInputPeak.load(); }
    float limiterOutputLevel() const noexcept { return limiterOutputPeak.load(); }
    float limiterGainReduction() const noexcept { return limiterReduction.load(); }
    static constexpr int spectrumSampleCount = 2048;
    static_assert((spectrumSampleCount & (spectrumSampleCount - 1)) == 0,
                  "Spectrum capture ring size must be a power of two");
    // Copies the latest post-master samples. FFT work is deliberately left to
    // the editor/message thread so the real-time audio callback stays light.
    void copySpectrumSamples(float* destination, int sampleCount) const noexcept;
    void setSpectrumCaptureEnabled(bool enabled) noexcept
    {
        spectrumCaptureEnabled.store(enabled, std::memory_order_release);
    }
    // EQ windows own independent subscriptions; changing the main display
    // must never stop an analyser that is still open.
    void acquireSpectrumCapture() noexcept
    {
        spectrumCaptureConsumers.fetch_add(1, std::memory_order_acq_rel);
    }
    void releaseSpectrumCapture() noexcept
    {
        const auto previous = spectrumCaptureConsumers.fetch_sub(1, std::memory_order_acq_rel);
        jassert(previous > 0);
        juce::ignoreUnused(previous);
    }
    unsigned int spectrumRevision() const noexcept
    {
        return spectrumWritePosition.load(std::memory_order_acquire);
    }
    double spectrumSampleRate() const noexcept
    {
        return analyserSampleRate.load(std::memory_order_relaxed);
    }
    int activeLayerCount() const { return activeLayers.load(std::memory_order_relaxed); }
    int sf2OnDemandSettingsCount() const noexcept { return engine.onDemandSettingsCount(); }
    // What the timer does over its first ticks; tests call it to reach the same steady state.
    void fillSpareSf2SettingsNow() { engine.topUpSpareSettings(64); }
    bool addLayer(LayerType type = LayerType::sf2);
    bool removeLayer(int layer);
    int visualLayerAt(int position) const;
    bool moveLayerVisually(int sourceLayer, int targetLayer);
    LayerType layerType(int layer) const;
    void setLayerType(int layer, LayerType type);
    juce::Result loadDx7(int layer, const juce::File& file);
    void unloadDx7(int layer);
    bool hasDx7(int layer) const;
    bool hasAnalogSynth(int layer) const;
    bool stepLayerTimbre(int layer, int direction);
    bool canStepLayerTimbre(int layer) const;
    void setLayerLibraryCategory(int layer, const juce::String& category);
    juce::String layerLibraryCategory(int layer) const;
    juce::Array<juce::File> layerTimbreLibrary(int layer) const;
    juce::String currentLayerTimbreName(int layer) const;
    // Device channels can be fewer than the internal stereo processing view.
    std::atomic<int> standalonePhysicalOutputChannels { -1 };
    int layerOutputChannelCount() const {
        const int physical=standalonePhysicalOutputChannels.load();
        return wrapperType==wrapperType_Standalone && physical>=0 ? physical : getMainBusNumOutputChannels();
    }
    int availableLayerOutputs() const;
    bool isLayerOutputAvailable(int bus) const;
    ElectricPianoEngine::Config electricPianoConfig(int layer) const;
    void setElectricPianoConfig(int layer, const ElectricPianoEngine::Config&);
    HammondEngine::Config hammondConfig(int layer) const;
    void setHammondConfig(int layer, const HammondEngine::Config&);
    AnalogSynthEngine::Config analogSynthConfig(int layer) const;
    void setAnalogSynthConfig(int layer, const AnalogSynthEngine::Config& config);
    // Preset changes follow the web laboratory and start a clean voice while
    // ordinary knob edits keep the currently held note alive.
    void resetAnalogSynthVoices(int layer);
    juce::String dx7PatchName(int layer) const;
    juce::String dx7PatchName(int layer, int patch) const;
    int dx7PatchCount(int layer) const;
    int dx7SelectedPatch(int layer) const;
    bool selectDx7Patch(int layer, int patch);
    bool dx7PatchRaw(int layer, std::array<uint8_t, 156>& out) const;
    bool setDx7PatchRaw(int layer, const std::array<uint8_t, 156>& raw);
    juce::String dx7Path(int layer) const;
    juce::Result importDx7Bank(const juce::File&, juce::File& importedFile) const;
    juce::Array<juce::File> libraryDx7Banks() const;
    juce::Result deleteLibraryDx7Bank(const juce::File&);

    // Records the final stereo mix to the Desktop without blocking the audio callback.
    juce::Result startAudioRecording();
    void stopAudioRecording();
    bool isAudioRecording() const noexcept;
    juce::String recordingFilePath() const;
    juce::String midiRecordingFilePath() const;

    // Three-band master EQ: low/high shelves plus a variable mid bell.
    float masterEqValue(const juce::String& parameterId) const;
    void setMasterEqValue(const juce::String& parameterId, float value);
    bool masterEqEnabled() const noexcept;
    void setMasterEqEnabled(bool enabled);
    void beginMidiLearn(int layer, LearnTarget target);
    void clearMidiLearn(int layer, LearnTarget target);
    void resetMidiLearn(int layer);
    bool isLayerMuted(int layer) const;
    void setLayerMuted(int layer, bool muted);
    // OFF is not mute: the layer is switched off completely (no rendering, no CPU).
    bool isLayerOff(int layer) const;
    void setLayerOff(int layer, bool off);
    void stopLayerSounds(int layer);
    int midiLearnCC(int layer, LearnTarget target) const;
    int midiLearnChannel(int layer, LearnTarget target) const;
    bool isMidiLearning(int layer, LearnTarget target) const;
    void consumeMidiControlUpdates();
    // Generic CC assignment for any APVTS parameter (right-click on a knob).
    void beginParameterMidiLearn(const juce::String& parameterId);
    void clearParameterMidiLearn(const juce::String& parameterId);
    bool isParameterMidiLearning(const juce::String& parameterId) const;
    int parameterMidiCC(const juce::String& parameterId) const;
    int parameterMidiChannel(const juce::String& parameterId) const;
    void flushParameterMidiUpdates();
    // Raw CC feed for sliders that are not APVTS parameters (editor-side map).
    void setUiMidiWanted(bool wanted) { uiMidiWanted.store(wanted); }
    void setUiMidiLearnActive(bool active) { uiMidiLearnActive.store(active); }
    // The on-screen CC readout needs every controller even when no editor-side map exists.
    void setUiHudWanted(bool wanted) { uiHudWanted.store(wanted); }
    // Processor-side assignments of a physical CC: "layer:<index>:<target>", "master", "panic", "eq:<band>", "param:<name>".
    juce::StringArray describeMappedCC(int cc, int channel) const;
    bool popRawCC(int& cc, int& channel, int& value);
    juce::String uiMidiMapString() const;
    void setUiMidiMapString(const juce::String& text);
    void midiDiagnostic(const juce::String& text);
    int uiMidiMapRevision() const noexcept { return uiMidiRevision.load(); }
    void setUiEditorDraining(bool draining) { uiEditorDraining.store(draining); }
    // Applies a 0..1 CC value to a control that has a processor-side setter ("pk:" keys).
    // Works without any editor open. Message thread only.
    bool applyUiMidiTarget(const juce::String& key, float normalised);
    void attachStandaloneMidiRouting(juce::AudioDeviceManager&, juce::MidiInputCallback& defaultCallback);
    void refreshStandaloneMidiInputs();
    void refreshStandaloneMidiInputs(const juce::Array<juce::MidiDeviceInfo>& devices);
    juce::Array<juce::MidiDeviceInfo> availableMidiDevices() const;
    void setMidiEnumerationSuspended(bool suspended) noexcept
    {
        midiEnumerationSuspended.store(suspended, std::memory_order_release);
    }
    void setLayerMidiDevice(int layer, const juce::String& identifier);
    juce::String layerMidiDevice(int layer) const;
    static juce::StringArray soundFontCategories();
    static juce::StringArray nordSampleCategories();
    juce::Result importSoundFont(const juce::File&, const juce::String& category,
                                 juce::File& importedFile) const;
    juce::Array<juce::File> librarySoundFonts(const juce::String& category) const;
    juce::Result deleteLibrarySoundFont(const juce::File&);
    juce::Result importNordPiano(const juce::File&, const juce::String& category,
                                 juce::File& importedFile) const;
    juce::Result importNordBundle(const juce::File& source, juce::File& importedFolder) const;
    juce::Array<juce::File> libraryNordBundles() const;
    juce::Result deleteNordBundle(const juce::File& bundleFolder);
    // Prepares only the selected program off-thread, then commits on the message thread.
    void loadNordBundleProgram(const juce::File& folder, const juce::String& programPath,
        std::function<void(juce::Result, juce::String)> completion, int scene = -1);
    bool isNordBundleProgramLoading() const noexcept { return nordBundleLoading.load(); }
    unsigned nordBundleProgramRevision() const noexcept { return nordBundleRevision.load(); }
    juce::Array<juce::File> libraryNordPianos(const juce::String& category) const;
    juce::Result deleteLibraryNordPiano(const juce::File&);
    juce::Result importNordSample(const juce::File&, juce::File& importedFile) const;
    juce::Result importNordSample(const juce::File&, const juce::String& category,
                                  juce::File& importedFile) const;
    juce::String nordSampleCategoryForFile(const juce::File&) const;
    juce::Array<juce::File> libraryNordSamples() const;
    juce::Array<juce::File> libraryNordSamples(const juce::String& category) const;
    juce::Result deleteLibraryNordSample(const juce::File&);
    NordOrganEngine::Config nordOrganConfig(int layer) const;
    void setNordOrganConfig(int layer, const NordOrganEngine::Config&);

    // Persistent Classic Player programs are standalone files, independent
    // from DAW session state, and work on both macOS and Windows.
    juce::Array<juce::File> savedPrograms() const;
    juce::Result saveProgram(const juce::String& name, juce::File& savedFile);
    juce::Result saveProgramToFile(const juce::File& destination, juce::File& savedFile);
    juce::Result exportProgramToFile(const juce::File& destination, juce::File& exportedFile);
    juce::Result importProgramFromFile(const juce::File& source, juce::File& importedFile,
                                       bool replaceExisting = false);
    juce::Result deleteProgram(const juce::File& programFile);
    juce::Result loadProgram(const juce::File& programFile);
    void resetToNewProgram();
    juce::Result saveLayerPreset(int layer, const juce::File& destination,
                                 juce::File& savedFile);
    juce::Result loadLayerPreset(int layer, const juce::File& presetFile);

    // Live Set stores only references to saved programs. Instruments are loaded
    // only when a Performance is selected, never when a bank is opened.
    static constexpr int liveSetBankCount = 8;
    static constexpr int liveSetSlotsPerBank = 8;
    juce::File liveSetSlotProgram(int bank, int slot) const;
    juce::String liveSetSlotName(int bank, int slot) const;
    juce::String liveSetSlotLayerSummary(int bank, int slot) const;
    juce::String liveSetSlotLayerVolumes(int bank, int slot) const;
    juce::Result assignLiveSetSlot(int bank, int slot, const juce::File& programFile);
    void clearLiveSetSlot(int bank, int slot);
    juce::Result loadLiveSetSlot(int bank, int slot);
    void beginLiveSetFadeOut(double seconds = 0.25);
    // Live Set switch that waits for the first new note: the old performance keeps sounding
    // (held notes, tails) while the new one is prepared. When the next note-on arrives the
    // audio thread holds that note, the program is swapped on the message thread after a very
    // short fade, and the held notes are then played in the new performance.
    // The callbacks run on the message thread; beforeSwap closes native editors, afterSwap
    // reports the result of loading.
    // The heavy part (decoding SF2/NPNO/NSMP) runs on a background thread so the interface never freezes;
    // onReady runs on the message thread once the slot is ready to take over on the next note.
    juce::Result stageLiveSetSlot(int bank, int slot, std::function<void()> beforeSwap,
                                  std::function<void(juce::Result)> afterSwap,
                                  std::function<void()> onReady = {});
    void cancelStagedLiveSetSwitch();
    // "TEMPO DA TROCA": how long the old performance fades out and the new one fades in when a staged
    // Live Set switch takes over. Mode 0 is the original behaviour (35 ms out, 8 ms in) and the default.
    struct LiveSetSwapTiming { int fadeOutMs; int fadeInMs; };
    static constexpr int liveSetSwapModeCount = 4;
    static LiveSetSwapTiming liveSetSwapTimingFor(int mode) noexcept
    {
        switch (mode)
        {
            case 1: return { 15, 4 };    // rapida
            case 2: return { 120, 40 };  // suave
            case 3: return { 300, 100 }; // longa
            default: return { 35, 8 };   // padrao
        }
    }
    int liveSetSwapMode() const noexcept { return liveSetSwapModeValue.load(std::memory_order_relaxed); }
    void setLiveSetSwapMode(int mode)
    {
        liveSetSwapModeValue.store(juce::jlimit(0, liveSetSwapModeCount - 1, mode), std::memory_order_relaxed);
        startupSettingsDirty.store(true);
    }
    bool isLiveSetPreparing() const noexcept { return liveSetPreparing.load(std::memory_order_acquire); }
    bool hasStagedLiveSetSwitch() const noexcept { return liveSetSwapState.load(std::memory_order_acquire) != 0; }
    // True once the audio thread has faded the old program to silence (set by processBlock).
    bool isLiveSetFadeOutComplete() const noexcept { return liveSetFadeOutDone.load(std::memory_order_acquire); }
    void cancelLiveSetFade();
    // Decode Nord samples used by a Live Set bank on a worker thread. The
    // decoded instruments are held in a bounded cache for fast slot changes.
    void preloadLiveSetBank(int bank);
    void beginLiveSetSlotMidiLearn(int bank, int slot);
    void resetLiveSetSlotMidiLearn(int bank, int slot);
    int liveSetSlotMidiLearnCC(int bank, int slot) const;
    int liveSetSlotMidiLearnChannel(int bank, int slot) const;
    bool isLiveSetSlotMidiLearning(int bank, int slot) const;
    int consumeRequestedLiveSetSlot();
    bool consumeLiveSetSlotMidiLearnChanged();
    void saveLiveSetSlotMidiLearnState() const;

    // Twelve independent drum pads. Pads are triggered by their own UI/MIDI
    // mapping and never enter the melodic keyboard/layer routing.
    static constexpr int drumPadCount = 8;
    juce::String drumPadName(int pad) const;
    juce::String drumPadPath(int pad) const;
    float drumPadVolume(int pad) const;
    void setDrumPadVolume(int pad, float normalizedVolume);
    int drumPadMidiCC(int pad) const;
    juce::String drumPadMidiMapping(int pad) const;
    bool isDrumPadPlaying(int pad) const;
    void triggerDrumPad(int pad);
    void beginDrumPadMidiLearn(int pad);
    void clearDrumPadMidiLearn(int pad);
    bool isDrumPadMidiLearning(int pad) const;
    juce::Result loadDrumPad(int pad, const juce::File& file);

    void refreshActivation();
    bool isActivated() const { return activated.load(); }
    juce::AudioProcessorValueTreeState parameters;
    juce::MidiKeyboardState keyboardState;

juce::File backupDataDirectory() const { return programStorageDirectory(); }

private:
    mutable juce::CriticalSection nordBundleImportLock;
    juce::ThreadPool nordBundlePool { 1 };
    juce::ThreadPool liveSetStagePool { 1 };
    std::shared_ptr<std::atomic<bool>> liveSetStageAlive = std::make_shared<std::atomic<bool>>(true);
    std::atomic<uint64_t> liveSetStageGeneration { 0 };
    std::atomic<bool> liveSetPreparing { false };
    std::shared_ptr<std::atomic<bool>> nordBundleAlive = std::make_shared<std::atomic<bool>>(true);
    std::atomic<bool> nordBundleLoading { false };
    std::atomic<unsigned> nordBundleRevision { 0 };
    struct RealtimeLayerParameters
    {
        std::atomic<float>* Gain = nullptr;
        std::atomic<float>* Pan = nullptr;
        std::atomic<float>* PreGainDb = nullptr;
        std::atomic<float>* Attack = nullptr;
        std::atomic<float>* Decay = nullptr;
        std::atomic<float>* SustainLevel = nullptr;
        std::atomic<float>* Release = nullptr;
        std::atomic<float>* Cutoff = nullptr;
        std::atomic<float>* EqLow = nullptr;
        std::atomic<float>* EqMid = nullptr;
        std::atomic<float>* EqHigh = nullptr;
        std::atomic<float>* EqLowFrequency = nullptr;
        std::atomic<float>* EqMidFrequency = nullptr;
        std::atomic<float>* EqHighFrequency = nullptr;
        std::atomic<float>* EqLowQ = nullptr;
        std::atomic<float>* EqMidQ = nullptr;
        std::atomic<float>* EqHighQ = nullptr;
        std::atomic<float>* Reverb = nullptr;
        std::atomic<float>* ReverbSize = nullptr;
        std::atomic<float>* ReverbDamping = nullptr;
        std::atomic<float>* ReverbWidth = nullptr;
        std::atomic<float>* Comp = nullptr;
        std::atomic<float>* CompThreshold = nullptr;
        std::atomic<float>* CompRatio = nullptr;
        std::atomic<float>* CompAttack = nullptr;
        std::atomic<float>* CompRelease = nullptr;
        std::atomic<float>* CompMakeup = nullptr;
        std::atomic<float>* Dx7Chorus = nullptr;
        std::atomic<float>* Sf2Chorus = nullptr;
        std::atomic<float>* Sf2ChorusRate = nullptr;
        std::atomic<float>* Sf2ChorusDepth = nullptr;
        std::atomic<float>* ModulationEnabled = nullptr;
        std::atomic<float>* PitchBendEnabled = nullptr;
    };
    std::array<RealtimeLayerParameters, Sf2Engine::layerCount> realtimeLayerParameters;
    // Master/limiter/EQ parameters resolved once so processBlock never builds
    // juce::String names or searches the parameter map on the audio thread.
    struct RealtimeMasterParameters
    {
        std::atomic<float>* master = nullptr;
        std::atomic<float>* limiterEnabled = nullptr;
        std::atomic<float>* limiterInput = nullptr;
        std::atomic<float>* limiterCeiling = nullptr;
        std::atomic<float>* limiterRelease = nullptr;
        std::atomic<float>* eqEnabled = nullptr;
        std::atomic<float>* eqLowCut = nullptr;
        std::atomic<float>* eqLow = nullptr;
        std::atomic<float>* eqLowFrequency = nullptr;
        std::atomic<float>* eqMid = nullptr;
        std::atomic<float>* eqFrequency = nullptr;
        std::atomic<float>* eqHigh = nullptr;
        std::atomic<float>* eqHighFrequency = nullptr;
        std::atomic<float>* eqHighCut = nullptr;
    } realtimeMaster;
    friend struct MidiRecordingRegressionAccess;
    friend struct ContinuousPadRegressionAccess;
    void timerCallback() override;
    void processMasterMidiMessage(const juce::MidiMessage&);
    void saveStartupSettings();
public:
    bool sustainPedalInverted() const noexcept { return globalSustainInverted().load(); }
    void setSustainPedalInverted(bool inverted) { globalSustainInverted().store(inverted); saveStartupSettings(); }
    // Global transpose in semitones (-12..+12) for every layer. Held notes are released when it changes, because
    // each engine keys a note-off on the shifted note number.
    int globalTransposeSemitones() const noexcept { return globalTranspose().load(); }
    void setGlobalTransposeSemitones(int semitones)
    {
        const auto value = juce::jlimit(-12, 12, semitones);
        if (globalTranspose().exchange(value) == value) return;
        pendingPanic.store(true);
        startupSettingsDirty.store(true);
    }
private:
    // The standalone pad strip belongs to the app, not to a performance: it is kept in PadStrip.xml and a
    // program change never reloads or clears it.
    juce::File padStripSettingsFile() const;
    void loadPadStripSettings();
    void savePadStripSettings();
    bool padStripConfigured() const;
    juce::String lastPadStripSettings;
    int padStripSaveTicks = 0;
    bool padStripSettingsLoaded = false;
    void restoreStartupSettings();
    juce::Result writeProgramFile(const juce::File& destination, juce::File& savedFile);
    juce::File startupSettingsFile() const;
    juce::File programStorageDirectory() const;
    void installBundledDx7Banks();
    const juce::File programStorageRoot;
    juce::String lastSavedProgram;
    juce::String currentSavedProgram;
    bool startupRestored = false;
    bool applyingProgramState = false;
    bool restoringStartupSettings = false;
    std::atomic<bool> masterLearning { false }, panicLearning { false },
                      startupSettingsDirty { false }, pendingPanic { false },
                      panicCCArmed { true };
    std::atomic<int> masterCC { -1 }, masterCCChannel { -1 };
    std::atomic<int> panicCC { -1 }, panicCCChannel { -1 };
    std::atomic<float> pendingMasterValue { -1.0f };
    std::atomic<int> activeMasterEqLearn { -1 }, activeSplitLearn { -1 }, pendingSplitNote { -1 };
    std::array<std::atomic<int>, 3> masterEqCC {{ -1, -1, -1 }};
    std::array<std::atomic<int>, 3> masterEqCCChannel {{ -1, -1, -1 }};
    std::array<std::atomic<float>, 3> pendingMasterEq {{ -1.0f, -1.0f, -1.0f }};
    std::array<std::atomic<float>, 3> realtimeMasterEq {{ -1.0f, -1.0f, -1.0f }};
    void captureSplitNote(const juce::MidiMessage&);
    juce::SmoothedValue<float> masterGain;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameters();
    using PreparedPianos = std::array<std::shared_ptr<NordPianoDecoder::Instrument>, Sf2Engine::layerCount>;
    using PreparedNordSamples = std::array<std::shared_ptr<NordSampleDecoder::Instrument>, Sf2Engine::layerCount>;
    void restoreLayerPaths(
        const std::array<std::shared_ptr<Sf2Engine::PreparedSoundFont>, Sf2Engine::layerCount>& preparedSoundFonts,
        PreparedPianos& preparedPianos, PreparedNordSamples& preparedNordSamples);
    // Decodes (or maps from the fast cache) the NPNO/NSMP files a saved performance uses, before the audio lock is
    // taken. Layers that already hold a prepared instrument are skipped.
    void prepareNordInstruments(const juce::ValueTree& state, int layerCountToRestore,
                                PreparedPianos& pianos, PreparedNordSamples& samples,
                                std::array<juce::String, Sf2Engine::layerCount>& paths);
    void stopAllSoundsBeforeProgramChange();
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage&) override;
    void processMidiControlMessage(const juce::MidiMessage&, int layerFilter = -1);
    void processLiveSetSlotMidiMessage(const juce::MidiMessage&);
    void applyRealtimeMidiControlUpdates();
    void renderExternalInstruments(juce::AudioBuffer<float>&, const juce::MidiBuffer&);
    void appendExternalMidi(int layer, const juce::MidiBuffer&, juce::MidiBuffer&);
    int liveSetIndex(int bank, int slot) const;
    juce::File liveSetStorageFile() const;
    void loadLiveSetState();
    void saveLiveSetState() const;
    void updateMasterEq();
    void captureSpectrum(const juce::AudioBuffer<float>&) noexcept;
    void processDrumPads(juce::AudioBuffer<float>&, const juce::MidiBuffer&);
    void recordMidiBuffer(const juce::MidiBuffer&, juce::int64 blockStartSample) noexcept;
    bool writeRecordedMidiFile();

    Sf2Engine engine;
    SampleEngine sampleEngine;
    NordSampleEngine nordSampleEngine;
    struct NordVelocityCapture
    {
        mutable juce::SpinLock lock;
        int stage = -1;
        int count = 0;
        std::array<std::array<int, 5>, 3> samples {};
    };
    void captureNordVelocityCalibrationNote(int layer, int velocity) noexcept;
    std::array<NordVelocityCapture, Sf2Engine::layerCount> nordVelocityCaptures;
    std::array<std::atomic<bool>, Sf2Engine::layerCount> nordLoaded {};
    Dx7Engine dx7Engine;
    AnalogSynthEngine analogSynthEngine;
    HammondEngine hammondEngine;
    ElectricPianoEngine electricPianoEngine;
    NordOrganEngine nordOrganEngine;
    // Stored independently from the audio parameters so switching a source
    // never changes the layer routing, split or controller assignments.
    std::array<std::atomic<int>, Sf2Engine::layerCount> layerTypes {};
    std::array<bool, Sf2Engine::layerCount> layerWasOff {};
    std::array<ExternalInstrumentHost, Sf2Engine::layerCount> externalInstruments;
    juce::Array<juce::File> externalInstrumentLibrary;
    std::array<juce::AudioBuffer<float>, Sf2Engine::layerCount> externalScratch;
    std::array<juce::AudioBuffer<float>, Sf2Engine::layerCount> layerMixBuffers;
    std::array<juce::SmoothedValue<float>, Sf2Engine::layerCount> layerPanSmoothing;
    std::array<std::atomic<int>, Sf2Engine::layerCount> pendingTimbreSteps {};
    std::array<juce::String, Sf2Engine::layerCount> timbreLibraryCategories, pendingLibraryPaths, pendingLibraryBasePaths;
    std::array<LayerType, Sf2Engine::layerCount> pendingLibraryTypes {};
    std::array<std::array<std::atomic<bool>,2>,Sf2Engine::layerCount> timbreCCPressed {};
    std::array<int,Sf2Engine::layerCount> analogPresetIndices {};
    std::array<juce::MidiBuffer, Sf2Engine::layerCount> externalMidi;
    std::array<Sf2Engine::LayerConfig, Sf2Engine::layerCount> dx7LayerConfigs {};
    std::array<AnalogSynthEngine::Config, Sf2Engine::layerCount> analogLayerConfigs {};
    std::array<HammondEngine::Config, Sf2Engine::layerCount> hammondLayerConfigs {};
    std::array<ElectricPianoEngine::Config, Sf2Engine::layerCount> electricPianoLayerConfigs {};
    std::array<NordOrganEngine::Config, Sf2Engine::layerCount> nordOrganLayerConfigs {};
    std::array<std::atomic<float>, Sf2Engine::layerCount> externalPeaks {};
    std::array<int, Sf2Engine::layerCount> lastExternalPortamento {};
    double currentSampleRate = 44100.0;
    juce::AudioProcessLoadMeasurer audioLoad;
    std::atomic<juce::uint32> lastAudioBlockMs { 0 };
    double lastBlockStartMs = 0.0;
    std::atomic<double> maxBlockGapMs { 0.0 };
    std::atomic<int> blockGapCount { 0 };
    int currentBlockSize = 512;
    juce::dsp::Limiter<float> outputLimiter;
    std::atomic<float> limiterInputPeak { 0.0f }, limiterOutputPeak { 0.0f }, limiterReduction { 0.0f };
    std::array<juce::dsp::IIR::Filter<float>, 2> masterEqLowCut;
    std::array<juce::dsp::IIR::Filter<float>, 2> masterEqLow;
    std::array<juce::dsp::IIR::Filter<float>, 2> masterEqMid;
    std::array<juce::dsp::IIR::Filter<float>, 2> masterEqHigh;
    std::array<juce::dsp::IIR::Filter<float>, 2> masterEqHighCut;
    juce::SmoothedValue<float> masterEqWet;
    bool masterEqProcessingEnabled = false;
    std::array<float, 8> lastMasterEqValues {
        -999.0f, -999.0f, -999.0f, -999.0f,
        -999.0f, -999.0f, -999.0f, -999.0f
    };
    std::array<std::atomic<float>, spectrumSampleCount> spectrumSamples {};
    std::atomic<bool> spectrumCaptureEnabled { false };
    std::atomic<int> spectrumCaptureConsumers { 0 };
    std::atomic<unsigned int> spectrumWritePosition { 0 };
    std::atomic<double> analyserSampleRate { 48000.0 };
    // Output ramp is applied after rendering; no old voice or pedal state is
    // carried into the next program. Protected by the audio callback lock.
    // Set after a Live Set switch: notes still physically held are re-started in the new
    // program on the next audio block (audio thread, so a release can never be missed).
    int liveSetFadePosition = 0;
    int liveSetFadeFrames = 0;
    bool liveSetFadingOut = false;
    bool liveSetFadingIn = false;
    // Set when a Live Set fade-out starts, cleared when the new program takes over.
    // The message-thread timer uses it to un-mute if the switch never completes.
    std::atomic<juce::uint32> liveSetFadeOutStartMs { 0 };
    std::atomic<bool> liveSetFadeOutDone { false };
    // 0 idle, 1 staged (waiting for the first note), 2 swapping (MIDI is held), 3 replay held MIDI.
    std::atomic<int> liveSetSwapState { 0 };
    std::atomic<int> liveSetSwapModeValue { 0 }; // see liveSetSwapTimingFor
    // Diagnostic: audio behaviour during the 2 s after a staged switch (written to liveset-diagnostico.txt).
    std::atomic<juce::uint32> swapWatchUntilMs { 0 };
    std::atomic<double> swapWatchMaxBlockMs { 0.0 };
    std::atomic<double> swapWatchMaxGapMs { 0.0 };
    std::atomic<int> swapWatchOverruns { 0 };
    std::atomic<int> swapWatchGaps { 0 };
    std::atomic<int> swapWatchBlocks { 0 };
    std::atomic<float> liveSetPostFadePeak { 0.0f }; // output peak of the last block while a switch is active (diagnostic)
    juce::MidiBuffer liveSetHeldMidi;
    juce::File stagedLiveSetProgram;
    std::array<std::shared_ptr<Sf2Engine::PreparedSoundFont>, Sf2Engine::layerCount> stagedSoundFonts {};
    std::array<juce::String, Sf2Engine::layerCount> stagedSoundFontPaths;
    PreparedPianos stagedPianos {};
    PreparedNordSamples stagedNordSamples {};
    std::array<juce::String, Sf2Engine::layerCount> stagedNordPaths;
    std::function<void()> stagedBeforeSwap;
    std::function<void(juce::Result)> stagedAfterSwap;
    void performStagedLiveSetSwap();
    void migrateLegacyContinuousPadLayers(const juce::ValueTree& state);
    void routeIncomingMidiMessage(const juce::String& sourceId, const juce::MidiMessage& message);
    juce::CriticalSection heldInputLock;
    std::vector<std::pair<juce::String, juce::MidiMessage>> heldInputMessages;
    struct LiveSetSwapTrigger : juce::AsyncUpdater
    {
        explicit LiveSetSwapTrigger(ClassicPlayerAudioProcessor& o) : owner(o) {}
        ~LiveSetSwapTrigger() override { cancelPendingUpdate(); }
        void handleAsyncUpdate() override;
        ClassicPlayerAudioProcessor& owner;
    } liveSetSwapTrigger { *this };
    juce::TimeSliceThread recordingThread { "Classic Player WAV Writer" };
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> recordingWriter;
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> activeRecordingWriter { nullptr };
    juce::File recordingFile;
    struct RecordedMidiEvent
    {
        juce::int64 samplePosition = 0;
        std::array<juce::uint8, 3> data {};
        juce::uint8 size = 0;
    };
    static constexpr size_t maximumRecordedMidiEvents = 262144;
    std::array<RecordedMidiEvent, maximumRecordedMidiEvents> recordedMidiEvents {};
    std::atomic<bool> midiRecordingActive { false };
    size_t recordedMidiEventCount = 0;
    juce::int64 recordedMidiSamples = 0;
    bool midiRecordingOverflowed = false;
    juce::File midiRecordingFile;
    std::array<juce::String, Sf2Engine::layerCount> savedPaths;
    std::array<int, Sf2Engine::layerCount> savedSf2Banks {};
    std::array<int, Sf2Engine::layerCount> savedSf2Programs {};
    static constexpr int learnTargetCount = static_cast<int>(LearnTarget::count);
    static_assert(learnTargetCount <= static_cast<int>(std::tuple_size<decltype(Sf2Engine::LayerConfig::learnedControlCCs)>::value),
                  "Sf2Engine::LayerConfig::learnedControlCCs needs one slot per LearnTarget");
    // A MIDI controller is identified by CC *and* channel. Some keyboards
    // send the same CC from several faders on different Part channels.
    std::array<std::array<std::atomic<int>, learnTargetCount>, Sf2Engine::layerCount> learnedCCs {};
    // Generic parameter MIDI map. The tables are sized once in the constructor.
    std::vector<juce::RangedAudioParameter*> genericMidiParams;
    std::map<juce::String, int> genericMidiIndex;
    std::unique_ptr<std::atomic<int>[]> genericMidiCC, genericMidiChannel;
    std::unique_ptr<std::atomic<bool>[]> genericMidiDirty;
    std::atomic<int> genericMidiLearnIndex { -1 };
    std::atomic<bool> genericMidiAnyDirty { false };
    std::atomic<bool> uiMidiWanted { false }, uiMidiLearnActive { false }, uiHudWanted { false };
    std::atomic<bool> uiMidiMapsCC7 { false }, uiMidiMapsCC11 { false };
    std::atomic<int> uiMidiRevision { 0 };
    std::atomic<bool> uiEditorDraining { false };
    int headlessMapRevision = -1;
    struct HeadlessMidiEntry { juce::String key; int cc, channel; };
    std::vector<HeadlessMidiEntry> headlessMidiMap;
    void drainHeadlessUiMidi();
    juce::SpinLock rawCCLock;
    std::array<uint32_t, 512> rawCCRing {};
    int rawCCRead = 0, rawCCWrite = 0;
    mutable juce::CriticalSection uiMidiMapLock;
    juce::String uiMidiMapText;
    // CC maps of the pad strip knobs ("pk:strip:*"). The strip is global in the standalone, so these follow it
    // (PadStrip.xml) instead of being replaced by whatever each program saved.
    juce::String padStripUiMidiText;
    bool transposeCcDefaultApplied = false;
    std::array<std::atomic<bool>, 2> transposeButtonHeld {};
    static juce::String stripUiMidiEntries(const juce::String& text, bool wanted);
    void applyProgramUiMidiMap(const juce::String& text);
    void buildGenericMidiTables();
    void processGenericMidi(int cc, int channel, int value);
    std::array<std::array<std::atomic<int>, learnTargetCount>, Sf2Engine::layerCount> learnedChannels {};
    // Keep audio and UI delivery independent so a timer tick cannot consume
    // a learned value before the next audio block applies it.
    std::array<std::array<std::atomic<float>, learnTargetCount>, Sf2Engine::layerCount> pendingCCValues {};
    std::array<std::array<std::atomic<float>, learnTargetCount>, Sf2Engine::layerCount> realtimeCCValues {};
    // Mute Learn is edge-triggered so a held CC button toggles only once.
    // The toggle count is consumed on the message thread and written to APVTS.
    std::array<std::atomic<bool>, Sf2Engine::layerCount> learnedMuteCCPressed {};
    std::array<std::atomic<int>, Sf2Engine::layerCount> pendingLayerMuteToggles {};
    // Layer ON/OFF MIDI Learn: toggles on the low-to-high edge of the learned CC.
    std::array<std::atomic<bool>, Sf2Engine::layerCount> learnedOffPressed {};
    std::array<std::atomic<int>, Sf2Engine::layerCount> pendingLayerOffToggles {};
    // -1 = unknown, 0 = momentary button, 1 = latched/toggle button.  This lets
    // Mute Learn support both common controller behaviours without requiring a
    // separate preference in the UI.
    std::array<std::atomic<int>, Sf2Engine::layerCount> learnedMuteCCModes {};
    std::array<std::atomic<juce::uint32>, Sf2Engine::layerCount> learnedMuteHighTimes {};
    std::array<std::atomic<int>, Sf2Engine::layerCount> pendingLayerMuteStates {};
    std::atomic<int> activeMidiLearn { -1 };
    static constexpr int liveSetSlotCount = liveSetBankCount * liveSetSlotsPerBank;
    std::array<std::atomic<int>, liveSetSlotCount> learnedLiveSetSlotCCs {};
    std::array<std::atomic<int>, liveSetSlotCount> learnedLiveSetSlotChannels {};
    std::array<std::atomic<bool>, liveSetBankCount> liveSetBankPreloadQueued {};
    std::array<std::atomic<bool>, liveSetBankCount> liveSetBankPreloaded {};
    std::atomic<int> activeLiveSetSlotMidiLearn { -1 };
    std::atomic<int> requestedLiveSetSlot { -1 };
    std::atomic<bool> liveSetSlotMidiLearnChanged { false };
    std::array<juce::MidiMessageCollector, Sf2Engine::layerCount> routedMidiCollectors;
    std::array<juce::MidiBuffer, Sf2Engine::layerCount> routedMidiBuffers;
    std::array<NordMorphState, Sf2Engine::layerCount> nordMorphStates;
    juce::MidiMessageCollector visualMidiCollector;
    // Standalone only: the host MIDI buffer is empty (inputs arrive through our own callback), so the
    // pad strip gets every controller here, unfiltered by the per-layer device/channel routing.
    juce::MidiMessageCollector padStripMidiCollector;
    juce::MidiBuffer padStripMidiBuffer;
    juce::MidiBuffer visualMidiBuffer;
    std::array<juce::String, Sf2Engine::layerCount> layerMidiDeviceIds;
    std::atomic<int> activeLayers { Sf2Engine::defaultLayerCount };
    // Presentation order only: audio, MIDI learn, and saved layer parameters
    // continue to use their stable internal indices.
    std::array<std::atomic<int>, Sf2Engine::layerCount> visualLayerOrder {};
    mutable juce::CriticalSection midiRoutingLock;
    std::atomic<bool> midiEnumerationSuspended { false };
    juce::AudioDeviceManager* standaloneDeviceManager = nullptr;
    juce::MidiInputCallback* standaloneDefaultMidiCallback = nullptr;
    juce::String registeredMidiFingerprint;
    juce::StringArray registeredMidiInputIds;
    std::array<juce::String, liveSetBankCount * liveSetSlotsPerBank> liveSetPrograms;
    mutable juce::CriticalSection liveSetLock;
    struct DrumPadState
    {
        juce::AudioBuffer<float> audio;
        juce::String path;
        std::atomic<int> trigger { 0 };
        std::atomic<int> position { -1 };
        std::atomic<int> midiCC { -1 };
        std::atomic<int> midiNote { -1 };
        std::atomic<bool> learning { false };
        std::atomic<float> volume { 1.0f };
    };
    std::array<DrumPadState, drumPadCount> drumPads;
    friend struct DrumPadRegressionAccess;
    std::array<juce::SmoothedValue<float>, Sf2Engine::layerCount> drumLayerGains;
    std::array<bool, Sf2Engine::layerCount> drumGainReady {};
    juce::AudioBuffer<float> drumGainScratch;
    juce::AudioBuffer<float> drumMixScratch;
    std::array<std::unique_ptr<ContinuousPadBank>, Sf2Engine::layerCount> continuousBanks;
    ContinuousPadBank padStripBank;
    std::atomic<float> padStripVolume { 80.0f }, padStripCutoff { 100.0f };
    juce::ThreadPool padStripPool { 1 };
    std::array<std::atomic<float>, Sf2Engine::layerCount> drumPeaks {};
    juce::AudioFormatManager drumPadFormats;
    mutable juce::CriticalSection drumPadLock;
    std::atomic<bool> activated { false };
    // Declared last so it is destroyed first, joining any decoder job before
    // the sample engines they access are destroyed.
    juce::ThreadPool nordPreloadPool { 1, 3 };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ClassicPlayerAudioProcessor)
};
