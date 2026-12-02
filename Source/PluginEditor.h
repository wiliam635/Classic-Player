#pragma once
#include <map>

#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "ChordDetector.h"
#include "LayerMix.h"
#include "MidiLearnButton.h"
#include "UpdateChecker.h"
#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <vector>

class ClassicPlayerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                private juce::Timer,
                                                private juce::MidiKeyboardState::Listener,
                                                private juce::AsyncUpdater
{
public:
    explicit ClassicPlayerAudioProcessorEditor(ClassicPlayerAudioProcessor&,
                                                bool shouldValidateOnlineSession = true);
    ~ClassicPlayerAudioProcessorEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    friend struct LiveSetLayoutRegressionAccess;
    friend struct LayerCardRegressionAccess;
    // On-screen readout of the control a physical CC just moved (name, CC, channel, value). Visible on every
    // screen (Mixer, Pads, Stage, Live Set) because it is a child of the editor itself.
    class MidiHud final : public juce::Component, private juce::Timer
    {
    public:
        MidiHud() { setInterceptsMouseClicks(false, false); setVisible(false); }
        void show(const juce::String& name, const juce::String& detail)
        {
            title = name;
            line = detail;
            shownAt = juce::Time::getMillisecondCounterHiRes();
            setVisible(true);
            toFront(false);
            startTimerHz(30);
            repaint();
        }
        void paint(juce::Graphics& g) override
        {
            const auto age = juce::Time::getMillisecondCounterHiRes() - shownAt;
            const auto alpha = age < 1600.0 ? 1.0f : juce::jlimit(0.0f, 1.0f, 1.0f - (float) (age - 1600.0) / 500.0f);
            auto area = getLocalBounds().toFloat().reduced(2.0f);
            g.setColour(juce::Colour(0xf0101821).withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(area, 8.0f);
            g.setColour(juce::Colour(0xffff9d1c).withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(area, 8.0f, 1.5f);
            auto text = getLocalBounds().reduced(12, 5);
            auto titleArea = text.removeFromTop(26);
            g.setColour(juce::Colours::white.withMultipliedAlpha(alpha));
            g.setFont(juce::Font(juce::FontOptions(17.0f, juce::Font::bold)));
            g.drawFittedText(title, titleArea, juce::Justification::centredLeft, 1, 0.7f);
            g.setColour(juce::Colour(0xffff9d1c).withMultipliedAlpha(alpha));
            g.setFont(juce::Font(juce::FontOptions(14.0f)));
            g.drawFittedText(line, text, juce::Justification::centredLeft, 1, 0.7f);
        }
    private:
        void timerCallback() override
        {
            if (juce::Time::getMillisecondCounterHiRes() - shownAt > 2100.0) { stopTimer(); setVisible(false); return; }
            repaint();
        }
        juce::String title, line;
        double shownAt = 0.0;
    };
    MidiHud midiHud;
    class ContextButton final : public juce::TextButton
    {
    public:
        using juce::TextButton::TextButton;
        std::function<void()> onContextMenu;
        void mouseDown(const juce::MouseEvent& event) override
        {
            contextGesture = event.mods.isPopupMenu();
            if (contextGesture)
            {
                if (onContextMenu) onContextMenu();
            }
            else juce::TextButton::mouseDown(event);
        }
        void mouseUp(const juce::MouseEvent& event) override
        {
            if (contextGesture) { contextGesture = false; return; }
            juce::TextButton::mouseUp(event);
        }
    private:
        bool contextGesture = false;
    };
    class ChordDisplay final : public juce::Label
    {
    public:
        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent& event) override
        {
            if (event.mods.isPopupMenu()) { if (onContextMenu) onContextMenu(); }
            else juce::Label::mouseDown(event);
        }
        void refreshSpectrum(const ClassicPlayerAudioProcessor&);
        bool spectrumMode = false;
        std::function<void()> onContextMenu;
    private:
        static constexpr int fftSize = ClassicPlayerAudioProcessor::spectrumSampleCount;
        static constexpr size_t spectrumBandCount = 48;
        juce::dsp::FFT fft { 11 };
        juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann };
        std::array<float, fftSize * 2> fftData {};
        std::array<float, spectrumBandCount> levels {}, peaks {};
        std::array<int, spectrumBandCount> firstBins {}, lastBins {};
        unsigned int lastSpectrumRevision = std::numeric_limits<unsigned int>::max();
        double cachedSampleRate = 0.0;
    };
    void setDisplaySpectrumMode(bool);
    class LanguageFlags final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        LanguageFlags();
        void addItem(const juce::String&, int);
        void setSelectedId(int, juce::NotificationType);
        int getSelectedId() const { return selected; }
        void resized() override;
        std::function<void()> onChange;
    private:
        class Flag final : public juce::Button
        {
        public:
            explicit Flag(int language) : Button(juce::String(language)), index(language) {}
            void paintButton(juce::Graphics&, bool, bool) override;
            int index;
        };
        std::array<std::unique_ptr<Flag>, 3> buttons;
        int selected = 1;
    };
    class LevelMeter final : public juce::Component
    {
    public:
        void setLevel(float newLevel);
        void paint(juce::Graphics&) override;
    private:
        float level = 0.0f;
    };

    class NamedKeyboard final : public juce::MidiKeyboardComponent
    {
    public:
        explicit NamedKeyboard(juce::MidiKeyboardState&);
        void drawWhiteNote(int, juce::Graphics&, juce::Rectangle<float>, bool, bool,
                           juce::Colour, juce::Colour) override;
        void drawBlackNote(int, juce::Graphics&, juce::Rectangle<float>, bool, bool,
                           juce::Colour) override;
        void setActiveColour(juce::Colour colour);
    private:
        static juce::String noteLabel(int);
    };

    // Sliding power switch used for the layer ON/OFF. Toggle state true means the layer is OFF.
    class PowerSwitch final : public juce::Button
    {
    public:
        PowerSwitch() : juce::Button("power") { setClickingTogglesState(true); }
        // Right click opens the MIDI Learn menu instead of toggling the layer.
        std::function<void()> onRightClick;
        // Short text shown instead of ON/OFF (e.g. "CC?" while waiting for a controller).
        void setBadge(const juce::String& text)
        {
            if (text != badge) { badge = text; repaint(); }
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (onRightClick) onRightClick(); return; }
            juce::Button::mouseDown(e);
        }
        void mouseUp(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            juce::Button::mouseUp(e);
        }
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            const bool off = getToggleState();
            const auto b = getLocalBounds().toFloat().reduced(1.0f);
            const auto radius = b.getHeight() * 0.5f;
            const auto track = off ? juce::Colour(0xff6b2128) : juce::Colour(0xff1f8a47);
            g.setColour(track.brighter(over ? 0.18f : 0.0f));
            g.fillRoundedRectangle(b, radius);
            g.setColour(track.darker(0.7f));
            g.drawRoundedRectangle(b, radius, 1.4f);
            const auto knobSize = b.getHeight() - 6.0f;
            const auto knobX = off ? b.getX() + 3.0f : b.getRight() - 3.0f - knobSize;
            g.setColour(juce::Colours::white.withAlpha(down ? 0.78f : 1.0f));
            g.fillEllipse(knobX, b.getY() + 3.0f, knobSize, knobSize);
            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
            g.drawText(badge.isNotEmpty() ? badge : (off ? "OFF" : "ON"),
                       off ? b.withTrimmedLeft(knobSize + 6.0f) : b.withTrimmedRight(knobSize + 6.0f),
                       juce::Justification::centred);
        }
    private:
        juce::String badge;
    };

    class CpuMeter final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        void setUsage(double usage);
        int peakPercentage() const noexcept { return peak; }
        void paint(juce::Graphics&) override;
    private:
        int percentage = 0;
        int peak = 0;
    };

    class DrumPadPanel final : public juce::Component, private juce::Timer
    {
    public:
        explicit DrumPadPanel(ClassicPlayerAudioProcessor&, int layer);
        void resized() override;
        void paintOverChildren(juce::Graphics&) override;
        void refresh();
        void setControlsVisible(bool shouldShow);
        int layerNumber() const noexcept { return layerIndex; }
    private:
        int activePad = -1;
        void chooseSample(int pad);
        void timerCallback() override { if (isShowing()) refresh(); }
        ClassicPlayerAudioProcessor& processor;
        int layerIndex;
        bool continuous() const {return processor.layerType(layerIndex)==ClassicPlayerAudioProcessor::LayerType::continuousPads;}
        int padCount() const {return continuous()?12:8;}
        std::array<LeftClickOnlyButton, 12> pads;
        std::array<juce::TextButton, 12> loadButtons;
        std::array<MidiLearnButton, 12> learnButtons;
        std::array<juce::Slider, 12> padVolumes;
        LeftClickOnlyButton stopButton{"STOP"};
        MidiLearnButton stopLearn{"LEARN STOP"}, volumeLearnButton{"LEARN VOLUME"},
                        cutoffLearnButton{"LEARN CUTOFF"}, muteLearnButton{"LEARN MUTE"};
        juce::Slider fadeSlider, cutoffSlider;
        juce::Label cutoffLabel;
        std::unique_ptr<juce::FileChooser> fileChooser;
        bool controlsVisible = true;
        std::vector<std::unique_ptr<RightClickMidiLearn>> rightClickLearn;
    };

    class LayerStrip final : public juce::Component
    {
        friend struct LayerCardRegressionAccess;
    public:
        LayerStrip(ClassicPlayerAudioProcessor&, int layerIndex, std::function<void()> mixChanged);
        void prepareForNewLayer();
        void openPadEditor() { showDrumPadEditor(); }
        int layerNumber() const noexcept { return index; }
        void paint(juce::Graphics&) override;
        void resized() override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseMove(const juce::MouseEvent&) override;
        void mouseExit(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        void refresh();
        void updateMeter();
        void setOutlineColour(juce::Colour colour, bool useAutomatic = false,
                              bool savePreference = true);
        void setChannelColour(juce::Colour colour, bool useSkin = false, bool savePreference = true);
        void refreshMidiDevices(const juce::Array<juce::MidiDeviceInfo>& devices);
        void refreshExternalInstrumentLibrary();
        void closeExternalInstrumentEditor();
        void setEngineEnabled(bool);
        bool isMuted() const { return muted; }
        bool isSolo() const { return solo; }
        bool isExpanded() const { return expanded; }
        void triggerReset() { resetButton.triggerClick(); }
        void openTabPage(int tab);
        void setLearnVisible(bool shouldShow) { if (learnModeVisible != shouldShow) { learnModeVisible = shouldShow; updateSourceTypeVisibility(); } }
        void setSelected(bool shouldSelect) { if (selected != shouldSelect) { selected = shouldSelect; repaint(); } }
        void setRemoveCallback(std::function<void()> callback) { removeLayerCallback = std::move(callback); }
        void setReorderCallback(std::function<void(int, juce::Point<int>)> callback)
        { reorderCallback = std::move(callback); }
        void setDockCallback(std::function<bool(const juce::String&, std::vector<juce::Component*>, int, bool)> callback)
        { dockCallback = std::move(callback); }
        void setDisplayPosition(int position)
        { layerTitle.setText("LAYER " + juce::String(position + 1), juce::dontSendNotification); }

    private:
        void chooseSoundFont();
        void chooseExternalInstrument();
        void chooseDx7();
        void deleteSelectedDx7Bank();
        void rebuildDx7Library();
        void rebuildDx7Patches();
        void updateSourceTypeVisibility();
        void openExternalInstrumentEditor();
        void deleteSelectedSoundFont();
        void resetLayer();
        void rebuildPresets();
        void rebuildLibrary();
        void selectCurrentCategory();
        void rebuildExternalInstrumentLibrary();
        void applyConfig();
        void initialiseComboBoxes();
        void updateMidiLearnState();
        void showReverbEditor();
        void showAdsrEditor();
        void showVelocityEditor();
        void showCompressorEditor();
        void showEqEditor();
        void showChorusEditor();
        void showNordEffectsEditor();
        void showNordEffectEditor(int effect, std::vector<juce::Component*>* collect = nullptr);
        void showDrumPadEditor();
        void showLayerEditor();
        void showAnalogSynthEditor();
        void showHammondEditor();
        void showElectricPianoEditor();
        void showNordOrganEditor();
        void showDx7Editor();
        void showQuickPresetMenu();
        void saveLayerPreset();
        void loadLayerPreset();
        void saveEffectPreset(const juce::String& effect);
        void loadEffectPreset(const juce::String& effect, std::function<void()> onLoaded);

        ClassicPlayerAudioProcessor& processor;
        const int index;
        std::function<void()> mixStateChanged;
        std::function<void()> removeLayerCallback;
        std::function<void(int, juce::Point<int>)> reorderCallback;
        std::function<bool(const juce::String&, std::vector<juce::Component*>, int, bool)> dockCallback;
        juce::ComponentDragger layerDragger;
        juce::Colour outlineColour;
        bool hasCustomOutlineColour = false;
        juce::Colour channelColour;
        bool hasCustomChannelColour = false;
        bool draggingLayerTitle = false;
        bool layerContextMenuOpen = false;
        bool quickPresetMenuOpen = false;
        bool muted = false;
        bool solo = false;
        bool expanded = false;
        bool selected = false;
        bool openClickPending = false;
        bool learnModeVisible = false;
        std::vector<Sf2Engine::Preset> presets;
        juce::Array<juce::File> libraryFiles;
        juce::Array<juce::File> externalInstrumentFiles;
        juce::Array<juce::File> dx7LibraryFiles;
        int categoryOptionsKind = -1;

        juce::Label layerTitle;
        juce::Rectangle<int> categoryArtworkBounds;
        juce::Rectangle<int> engineTagBounds;
        juce::TextButton muteButton { "M" };
        PowerSwitch offButton;
        void applyOffLook(bool off);
        juce::TextButton soloButton { "S" };
        juce::TextButton resetButton { "RESET" };
        juce::TextButton editButton { "EDITAR" };
        juce::TextButton loadButton { "IMPORTAR SF2" };
        juce::TextButton externalInstrumentButton { "CARREGAR VST" };
        juce::TextButton dx7Button { "IMPORTAR DX7" };
        juce::TextButton deleteDx7LibraryButton { "EXCLUIR DX7" };
        juce::TextButton openExternalEditorButton { "ABRIR EDITOR" };
        juce::ComboBox externalInstrumentBox;
        juce::ComboBox dx7LibraryBox;
        juce::ComboBox dx7PatchBox;
        juce::TextButton deleteLibraryButton { "EXCLUIR SF2" };
        juce::Label fileLabel;
        juce::Label sourceSummary;
        juce::ComboBox categoryBox;
        juce::ComboBox libraryBox;
        juce::ComboBox presetBox;
        class PanKnob final : public juce::Slider
        {
            juce::String getTextFromValue(double value) override { return LayerMix::panText(value); }
            double getValueFromText(const juce::String& text) override
            {
                const auto value = text.trim().toUpperCase();
                if (value == "C") return 0;
                if (value.startsWithChar('L')) return -std::abs(value.substring(1).getDoubleValue());
                if (value.startsWithChar('R')) return std::abs(value.substring(1).getDoubleValue());
                return value.getDoubleValue();
            }
        };
        PanKnob layerPan;
        juce::TextButton previousTimbre { juce::String::fromUTF8("◀") }, nextTimbre { juce::String::fromUTF8("▶") };
        MidiLearnButton panLearn, previousTimbreLearn, nextTimbreLearn;
        juce::ComboBox layerOutput;
        juce::Label outputStatus;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> panAttachment;
        juce::Slider gain;
        juce::Slider attack;
        juce::Slider release;
        juce::Slider cutoff;
        juce::Slider reverb;
        juce::Slider compressor;
        juce::Label attackLabel;
        juce::Label releaseLabel;
        juce::Label cutoffLabel;
        juce::Label reverbLabel;
        juce::Label compressorLabel;
        juce::Label routingLabel;
        juce::TextButton modulationButton { "MOD: ON" };
        MidiLearnButton volumeLearn { "LEARN CC" };
        juce::TextButton resetMidiLearnButton { "RESET CC" };
        MidiLearnButton muteLearn { "LEARN M" };
        MidiLearnButton cutoffLearn { "LEARN" };
        MidiLearnButton reverbLearn { "LEARN" };
        MidiLearnButton compressorLearn { "LEARN" };
        juce::TextButton reverbEditButton { "EDIT" };
        juce::TextButton compressorEditButton { "EDIT" };
        juce::TextButton chorusEditButton { "EDIT" };
        juce::Slider chorus;
        juce::Label chorusLabel;
        juce::ComboBox mode;
        juce::ComboBox sustain;
        juce::ComboBox midiDevice;
        juce::ComboBox midiChannel;
        juce::ComboBox octave;
        juce::ComboBox lowNote;
        juce::ComboBox highNote;
        juce::ComboBox velocityCurve;
        LevelMeter meter;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> gainAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attackAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> releaseAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> cutoffAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> reverbAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> compressorAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> chorusAttachment;
        std::unique_ptr<juce::FileChooser> fileChooser;
        std::unique_ptr<juce::DocumentWindow> externalEditorWindow;
        DrumPadPanel drumPadPanel;
        juce::String midiDeviceFingerprint;
        juce::Array<juce::MidiDeviceInfo> midiDevices;
        std::vector<std::unique_ptr<RightClickMidiLearn>> rightClickLearn; // last: detaches before the controls die
    };

    void timerCallback() override;
    void handleNoteOn(juce::MidiKeyboardState*, int, int, float) override;
    void handleNoteOff(juce::MidiKeyboardState*, int, int, float) override;
    void handleAsyncUpdate() override;
    void applyMixerStates();
    void refreshProgramLibrary();
    void refreshExternalInstrumentLibrary();
    void saveProgram();
    void exportProgram();
    void createNewProgram();
    void deleteSelectedProgram();
    void loadSelectedProgram();
    void importProgramFile();
    void refreshAfterProgramLoad();
    unsigned nordBundleRevisionSeen = 0;
    void showLiveSet(bool show);
    void showAudioMidiSettings();
    void showBackupMenu();
    void chooseBackupFile(bool importing);
    void setUiLanguage(int language);
    void setUiSkin(int skin, bool savePreference = true);
    void dockInspector(int layer, const juce::String& title, std::vector<juce::Component*> panels,
                       int preferredWidth, bool scaleToFit);
    void refreshMidiLearnMode();
    juce::TextButton modeStageButton { "PALCO" };
    juce::TextButton modeMixerButton { "MIXER" };
    juce::TextButton modePadsButton { "PADS" };
    class PadStripPanel;
    std::unique_ptr<PadStripPanel> padStrip;
    bool padStripVisible = false;
    void setPadStripVisible(bool shouldShow);
    juce::TextButton modeLiveButton { "LIVE SET" };
    juce::TextButton midiLearnModeButton { "MIDI LEARN" };
    bool midiLearnMode = false;
    int dockPreferredWidth = 930;
    void refreshDisplayToggle();
    juce::TextButton displayChordButton { "ACORDE" };
    juce::TextButton displaySpectrumButton { "ESPECTRO" };
    int selectedLayer = -1;
    void closeInspector();
    bool canDockInspector(int minWidth) const;
    int layerStripsWidth() const;
    void applyUiLanguage();
    void refreshLiveSet();
    void refreshLiveSetVolumeIndicators();
    void chooseLiveSetSlot(int slot);
    void loadLiveSetSlot(int slot);
    void addLayer(ClassicPlayerAudioProcessor::LayerType type = ClassicPlayerAudioProcessor::LayerType::sf2);
    void removeLayer(int layer);
    void reorderLayerFromDrag(int layer, juce::Point<int> screenPosition);
    void layoutLayerStrips();
    void activate();
    void validateStoredOnlineSession();
    void showMasterEqEditor();
    void showMasterLimiterEditor();
    void checkForUpdates(bool manual);
    void refreshUpdateNotice();
    void showUpdateDetails();
    bool audioMidiSettingsOpen = false;
    bool audioMidiSettingsWindowWasSeen = false;
    int audioMidiSettingsTopLevelCountBefore = 0;
    int audioMidiSettingsWarmupTicks = 0;
    int audioMidiSettingsCloseDelayTicks = 0;
    bool standaloneMidiRoutingAttached = false;
    int standaloneMidiRoutingDelayTicks = 0;
    juce::String detectedChord() const;

    ClassicPlayerAudioProcessor& classicProcessor;
    juce::Label title;
    juce::Label versionLabel;
    juce::Label subtitle; juce::Label userLabel;
    ChordDisplay chordLabel;
    juce::Label chordCaption;
    juce::TextButton chordColourButton { "COR ACORDE" };
    juce::TextButton keyColourButton { "COR TECLAS" };
    juce::TextButton refreshExternalInstrumentButton { "ATUALIZAR VST" };
    juce::ComboBox accidentalStyleBox;
    juce::ComboBox programBox;
    juce::TextButton newProgramButton { "NOVO" };
    juce::TextButton saveProgramButton { "SALVAR" };
    juce::TextButton exportProgramButton { "EXPORTAR" };
    juce::TextButton deleteProgramButton { "EXCLUIR" };
    juce::TextButton importProgramButton { "IMPORTAR" };
    ContextButton nordBanksButton { "BANCOS NORD" };
    juce::TextButton addLayerButton { "+ LAYER" };
    juce::TextButton recordingButton { "GRAVAR WAV+MIDI" };
    juce::TextButton panicButton { "PANIC" };
    MidiLearnButton panicLearnButton { "LEARN" };
    juce::Label recordingStatus;
    juce::TextButton keyboardVisibilityButton { "OCULTAR TECLADO" };
    juce::TextButton audioMidiSettingsButton { "AUDIO / MIDI" };
    LanguageFlags languageSelector;
    juce::Label skinCaption;
    juce::ComboBox skinSelector;
    juce::TextButton liveSetButton { "LIVE SET" };
    juce::TextButton editLiveSetButton { "EDITAR LIVE SET" };
    juce::TextButton livePreviousButton { "<  ANTERIOR" };
    juce::TextButton liveNextButton { "PROXIMO  >" };
    juce::TextButton liveSettingsButton { "CONFIGURACOES" };
    std::array<juce::TextButton, ClassicPlayerAudioProcessor::liveSetBankCount> liveSetBankButtons;
    std::array<juce::TextButton, ClassicPlayerAudioProcessor::liveSetSlotsPerBank> liveSetSlotButtons;
    std::unique_ptr<juce::FileChooser> programFileChooser;
    std::array<MidiLearnButton, ClassicPlayerAudioProcessor::liveSetSlotsPerBank> liveSetSlotLearnButtons;
    juce::Array<juce::File> programFiles;
    juce::Slider master;
    juce::Label masterLabel;
    juce::TextButton masterEqButton { "EQ MASTER" };
    juce::TextButton masterLimiterButton { "LIM" };
    MidiLearnButton masterLearnButton { "LEARN" };
    std::unique_ptr<RightClickMidiLearn> masterRightClickLearn;
    std::unique_ptr<ParameterMidiMenu> parameterMidiMenu;
    std::map<juce::String, std::pair<int, int>> uiMidiMap;
    std::map<juce::String, juce::Component::SafePointer<juce::Slider>> uiMidiSliders;
    juce::String uiMidiLearnKey;
    int uiMidiSeenRevision = -1;
    double uiMidiLastScan = 0.0;
    juce::Component* resolveMidiSlider(juce::Component* source, juce::String& id);
    juce::String autoMidiKey(juce::Component& slider);
    void uiMidiMapLoad();
    void uiMidiMapSave();
    void collectMidiSliders(juce::Component& root);
    void drainUiMidi();
    LevelMeter masterMeter;
    CpuMeter cpuMeter;
    int statsTick = 0;
    juce::TextButton updateButton { "ATUALIZACOES" };
    juce::TextButton backupButton { "BACKUP" };
    juce::TextButton sustainPolarityButton { "PEDAL NORMAL" };
    juce::Slider transposeSlider;
    std::unique_ptr<juce::FileChooser> backupChooser;
    juce::ThreadPool backupJobs { 1 };
    bool backupBusy = false;
    ClassicPlayerUpdateChecker updateChecker;
    ClassicPlayerUpdateChecker::Result latestUpdate;
    double nextUpdateCheckMs = 0.0;
    bool manualUpdateCheck = false, updateDismissed = false;
    juce::ImageComponent appIcon;
    juce::ImageComponent classicKeysLogo;
    juce::ImageComponent willamSilvaLogo;
    juce::Colour chordColour { 0xffffd84a };
    ClassicChordDetector::AccidentalStyle accidentalStyle { ClassicChordDetector::AccidentalStyle::mixed };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> masterAttachment;
    juce::Viewport layerViewport;
    juce::Component interfaceCanvas;
    float interfaceScale = 1.0f;
    juce::Component layerContent;
    std::unique_ptr<juce::Component> inspectorDock;
    std::array<std::unique_ptr<LayerStrip>, Sf2Engine::layerCount> strips;
    NamedKeyboard keyboard;

    juce::Component activationPanel;
    juce::Label activationBackdrop;
    juce::Label activationTitle;
    juce::Label activationHelp;
    juce::TextEditor activationEmail;
    juce::TextEditor activationPassword;
    juce::TextButton activationButton { "ENTRAR E ATIVAR" };
    juce::Label activationStatus;
    std::array<std::atomic<bool>, 128> heldNotes {};
    int timerTicks = 0;
    bool liveSetPreloadStarted = false;
    int displayedLayerCount = Sf2Engine::defaultLayerCount;
    int activeLiveSetBank = 0;
    int activeLiveSetSlot = -1;
    int loadedLiveSetBank = -1;
    unsigned int liveSetSwitchGeneration = 0;
    int liveVolumeTrackedBank = -1;
    int liveVolumeTrackedSlot = -1;
    std::array<float, Sf2Engine::layerCount> liveSetLastVolumes {};
    std::array<juce::int64, Sf2Engine::layerCount> liveSetVolumeHighlightUntil {};
    bool showingLiveSet = false;
    bool editingLiveSet = false;
    bool virtualKeyboardVisible = true;
    int uiLanguage = 0; // 0 = Português, 1 = English, 2 = Español
    int uiSkin = 0; // Graphite Amber, Classic, Black, Red, Purple Blue
    juce::int64 recordingStartedAtMs = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ClassicPlayerAudioProcessorEditor)
};
