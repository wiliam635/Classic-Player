#include "PluginProcessor.h"
#include "LayerMix.h"
#include "ClassicSoundFile.h"
#include "SystemMemory.h"
#include "VelocityCurve.h"
#include "NordBundleProgram.h"
#include "OutputSafety.h"
#include "AnalogBrowserPresets.h"
#include "PluginEditor.h"
#include "LicenseVerifier.h"
#include "ClassicPlayerAssets.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace
{
bool categoryReleaseDefault(const juce::String& category, float& release)
{
    if (category == "Piano Acustico" || category == "Upright Piano")
    {
        release = 55.0f; // ~0.68 s: the hardware Nord SF2 references release in 0.59-0.70 s (was 30 = 0.3 s)
        return true;
    }
    if (category == "Piano Eletrico" || category == "Piano DX" || category == "Organ")
    {
        release = 0.0f;
        return true;
    }
    return false;
}

}

juce::File ClassicPlayerAudioProcessor::startupSettingsFile() const
{
    return programStorageDirectory().getChildFile("Startup.xml");
}

juce::File ClassicPlayerAudioProcessor::programStorageDirectory() const
{
    // Explicit storage injection keeps regression tests out of the user's library.
    return programStorageRoot != juce::File{} ? programStorageRoot
        : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Classic Player");
}

void ClassicPlayerAudioProcessor::installBundledDx7Banks()
{
    // Install the two supplied 32-voice banks once into the normal DX7
    // library. Keeping real files in the library lets the existing editor
    // select patches and preserves the user's ability to remove them later.
    const auto folder = programStorageDirectory().getChildFile("DX7 Banks");
    const auto marker = folder.getChildFile(".bundled-divine-masquerade-v1");
    if (marker.existsAsFile() || folder.createDirectory().failed()) return;

    struct BundledBank { const char* resource; const char* fileName; };
    constexpr BundledBank banks[] {
        { "Classic_Keys_DX7__Divine_Masquerade_1_syx",
          "Classic Keys DX7 - Divine Masquerade 1.syx" },
        { "Classic_Keys_DX7__Divine_Masquerade_2_syx",
          "Classic Keys DX7 - Divine Masquerade 2.syx" }
    };

    bool installed = true;
    for (const auto& bank : banks)
    {
        int size = 0;
        const auto* data = ClassicPlayerAssets::getNamedResource(bank.resource, size);
        const auto destination = folder.getChildFile(bank.fileName);
        if (data == nullptr || size <= 0
            || (!destination.existsAsFile() && !destination.replaceWithData(data, (size_t) size)))
            installed = false;
    }

    if (installed)
        marker.replaceWithText("Bundled DX7 banks installed\n");
}

void ClassicPlayerAudioProcessor::saveStartupSettings()
{
    if (wrapperType != wrapperType_Standalone) return;
    juce::XmlElement settings("ClassicPlayerStartup");
    settings.setAttribute("lastSavedProgram", lastSavedProgram);
    settings.setAttribute("masterCC", masterCC.load());
    settings.setAttribute("masterChannel", masterCCChannel.load());
    for (int band = 0; band < 3; ++band)
    {
        settings.setAttribute("eqCC" + juce::String(band), masterEqCC[(size_t) band].load());
        settings.setAttribute("eqChannel" + juce::String(band), masterEqCCChannel[(size_t) band].load());
    }
    settings.setAttribute("panicCC", panicCC.load());
    settings.setAttribute("sustainInverted", globalSustainInverted().load() ? 1 : 0);
    settings.setAttribute("globalTranspose", globalTranspose().load());
    settings.setAttribute("transposeCcDefault", transposeCcDefaultApplied ? 1 : 0);
    settings.setAttribute("panicChannel", panicCCChannel.load());
    settings.setAttribute("liveSetSwapMode", liveSetSwapMode());
    const auto file = startupSettingsFile();
    if (file.getParentDirectory().createDirectory().failed() || !settings.writeTo(file))
        juce::Logger::writeToLog("Não foi possível salvar as preferências de inicialização.");
}

juce::File ClassicPlayerAudioProcessor::padStripSettingsFile() const
{
    return programStorageDirectory().getChildFile("PadStrip.xml");
}

bool ClassicPlayerAudioProcessor::padStripConfigured() const
{
    // "Configured" = the user chose something: own pad files, a learned CC/note, or a STOP mapping.
    if (padStripBank.mapping(ContinuousPadBank::count) >= 0) return true;
    for (int i = 0; i < ContinuousPadBank::count; ++i)
    {
        const auto path = padStripBank.path(i);
        if (padStripBank.mapping(i) >= 0
            || (path.isNotEmpty() && !path.startsWith("@factory-pad:"))) return true;
    }
    return false;
}

void ClassicPlayerAudioProcessor::savePadStripSettings()
{
    const auto bank = padStripBank.save();
    juce::ValueTree strip("PadStrip");
    strip.copyPropertiesFrom(bank, nullptr);
    for (const auto child : bank) strip.addChild(child.createCopy(), -1, nullptr);
    strip.setProperty("volume", padStripVolume.load(), nullptr);
    strip.setProperty("cutoff", padStripCutoff.load(), nullptr);
    strip.setProperty("uiMidi", padStripUiMidiText, nullptr);
    const auto text = strip.toXmlString();
    if (text == lastPadStripSettings) return;
    const auto file = padStripSettingsFile();
    if (file.getParentDirectory().createDirectory().failed()) return;
    if (file.replaceWithText(text))
    {
        lastPadStripSettings = text;
        juce::String maps;
        for (int i = 0; i <= ContinuousPadBank::count; ++i)
            if (padStripBank.mapping(i) >= 0) maps << i << "=" << padStripBank.mapping(i) << " ";
        midiDiagnostic("faixa de pads gravada | mapeamentos: " + (maps.isEmpty() ? juce::String("(nenhum)") : maps)
                       + "| mapa dos knobs: " + (padStripUiMidiText.isEmpty() ? juce::String("(vazio)") : padStripUiMidiText));
    }
    else
        midiDiagnostic("faixa de pads: FALHA ao gravar " + file.getFullPathName());
}

void ClassicPlayerAudioProcessor::loadPadStripSettings()
{
    padStripSettingsLoaded = true;
    const auto file = padStripSettingsFile();
    if (!file.existsAsFile()) return;
    auto strip = juce::ValueTree::fromXml(file.loadFileAsString());
    if (!strip.isValid() || !strip.hasType("PadStrip")) return;
    padStripBank.restore(strip, false, true, true); // registers the pads; decoding happens in the background
    {
        juce::String maps;
        for (int i = 0; i <= ContinuousPadBank::count; ++i)
            if (padStripBank.mapping(i) >= 0) maps << i << "=" << padStripBank.mapping(i) << " ";
        midiDiagnostic("faixa de pads restaurada | mapeamentos: " + (maps.isEmpty() ? juce::String("(nenhum)") : maps)
                       + "| canal " + juce::String(padStripBank.midiChannel())
                       + "| mapa dos knobs gravado: " + strip.getProperty("uiMidi").toString());
    }
    padStripVolume.store(juce::jlimit(0.0f, 100.0f, (float) strip.getProperty("volume", 80.0f)));
    padStripCutoff.store(juce::jlimit(0.0f, 100.0f, (float) strip.getProperty("cutoff", 100.0f)));
    lastPadStripSettings = strip.toXmlString();
    if (const auto saved = strip.getProperty("uiMidi").toString(); saved.isNotEmpty())
    {
        padStripUiMidiText = saved;
        setUiMidiMapString(stripUiMidiEntries(uiMidiMapString(), false) + saved);
    }
}

void ClassicPlayerAudioProcessor::restoreStartupSettings()
{
    restoringStartupSettings = true;
    if (wrapperType == wrapperType_Standalone)
    {
        loadPadStripSettings();
        ensurePadStripLoaded();
    }
    if (auto settings = juce::XmlDocument::parse(startupSettingsFile());
        settings != nullptr && settings->hasTagName("ClassicPlayerStartup"))
    {
        // Restore controller setup, but leave performances for the user to
        // select explicitly after launch.
        masterCC.store(juce::jlimit(-1, 119, settings->getIntAttribute("masterCC", -1)));
        masterCCChannel.store(juce::jlimit(-1, 16, settings->getIntAttribute("masterChannel", -1)));
        for (int band = 0; band < 3; ++band)
        {
            masterEqCC[(size_t) band].store(juce::jlimit(-1, 119, settings->getIntAttribute("eqCC" + juce::String(band), -1)));
            masterEqCCChannel[(size_t) band].store(juce::jlimit(-1, 16, settings->getIntAttribute("eqChannel" + juce::String(band), -1)));
        }
        panicCC.store(juce::jlimit(-1, 119, settings->getIntAttribute("panicCC", -1)));
        globalSustainInverted().store(settings->getIntAttribute("sustainInverted", 0) != 0);
        globalTranspose().store(juce::jlimit(-12, 12, settings->getIntAttribute("globalTranspose", 0)));
        transposeCcDefaultApplied = settings->getIntAttribute("transposeCcDefault", 0) != 0;
        panicCCChannel.store(juce::jlimit(-1, 16, settings->getIntAttribute("panicChannel", -1)));
        liveSetSwapModeValue.store(juce::jlimit(0, liveSetSwapModeCount - 1,
                                                settings->getIntAttribute("liveSetSwapMode", 0)));
    }
    // Default CC for the global transpose (a rarely used, undefined controller number), offered once: after that the
    // user's own choice, including removing it, is respected. It is skipped when another control already uses that CC.
    if (wrapperType == wrapperType_Standalone && !transposeCcDefaultApplied)
    {
        constexpr int defaultTransposeCC = 85;
        const auto current = uiMidiMapString() + padStripUiMidiText;
        bool taken = current.contains("pk:transpose:");
        for (const auto& entry : juce::StringArray::fromTokens(current, ";", ""))
        {
            const auto eq = entry.lastIndexOfChar('='), colon = entry.lastIndexOfChar(':');
            if (eq > 0 && colon > eq && entry.substring(eq + 1, colon).getIntValue() == defaultTransposeCC) taken = true;
        }
        for (int layer = 0; layer < Sf2Engine::layerCount && !taken; ++layer)
            for (int target = 0; target < learnTargetCount; ++target)
                if (learnedCCs[(size_t) layer][(size_t) target].load(std::memory_order_relaxed) == defaultTransposeCC) taken = true;
        if (masterCC.load() == defaultTransposeCC || panicCC.load() == defaultTransposeCC) taken = true;
        for (const auto& band : masterEqCC) if (band.load() == defaultTransposeCC) taken = true;
        transposeCcDefaultApplied = true;
        startupSettingsDirty.store(true);
        if (!taken)
        {
            padStripUiMidiText += "pk:transpose:0=" + juce::String(defaultTransposeCC) + ":0;";
            setUiMidiMapString(stripUiMidiEntries(uiMidiMapString(), false) + padStripUiMidiText);
        }
    }
    // Start every standalone launch with zero layers and no loaded performance.
    // Saved programs remain in the library and can be selected from the UI.
    resetToNewProgram();
    restoringStartupSettings = false;
}

void ClassicPlayerAudioProcessor::beginMasterMidiLearn()
{
    activeMasterEqLearn.store(-1);
    activeMidiLearn.store(-1);
    panicLearning.store(false);
    masterLearning.store(!masterLearning.load());
}

void ClassicPlayerAudioProcessor::beginPanicMidiLearn()
{
    activeMasterEqLearn.store(-1);
    activeMidiLearn.store(-1);
    masterLearning.store(false);
    panicLearning.store(!panicLearning.load());
}

void ClassicPlayerAudioProcessor::resetPanicMidiLearn()
{
    panicLearning.store(false);
    panicCC.store(-1);
    panicCCChannel.store(-1);
    pendingPanic.store(false);
    startupSettingsDirty.store(true);
}

void ClassicPlayerAudioProcessor::resetMasterMidiLearn()
{
    masterLearning.store(false);
    masterCC.store(-1);
    masterCCChannel.store(-1);
    pendingMasterValue.store(-1.0f);
    startupSettingsDirty.store(true);
}

void ClassicPlayerAudioProcessor::beginMasterEqMidiLearn(int band)
{
    if (!juce::isPositiveAndBelow(band, 3)) return;
    masterLearning.store(false);
    panicLearning.store(false);
    activeMidiLearn.store(-1);
    activeMasterEqLearn.store(activeMasterEqLearn.load() == band ? -1 : band);
}

void ClassicPlayerAudioProcessor::clearMasterEqMidiLearn(int band)
{
    if (!juce::isPositiveAndBelow(band, 3)) return;
    if (isMasterEqMidiLearning(band)) activeMasterEqLearn.store(-1);
    masterEqCC[(size_t) band].store(-1);
    masterEqCCChannel[(size_t) band].store(-1);
    pendingMasterEq[(size_t) band].store(-1.0f);
    realtimeMasterEq[(size_t) band].store(-1.0f);
    startupSettingsDirty.store(true);
}

int ClassicPlayerAudioProcessor::masterEqMidiLearnCC(int band) const
{
    return juce::isPositiveAndBelow(band, 3) ? masterEqCC[(size_t) band].load() : -1;
}

int ClassicPlayerAudioProcessor::masterEqMidiLearnChannel(int band) const
{
    return juce::isPositiveAndBelow(band, 3) ? masterEqCCChannel[(size_t) band].load() : -1;
}

void ClassicPlayerAudioProcessor::beginSplitLearn(int layer, bool upper)
{
    if (!juce::isPositiveAndBelow(layer, activeLayerCount())) return;
    pendingSplitNote.store(-1);
    const auto target = layer * 2 + (upper ? 1 : 0);
    activeSplitLearn.store(activeSplitLearn.load() == target ? -1 : target);
}

void ClassicPlayerAudioProcessor::cancelSplitLearn(int layer)
{
    const auto target = activeSplitLearn.load();
    if (target >= 0 && target / 2 == layer) activeSplitLearn.store(-1);
    const auto pending = pendingSplitNote.load();
    if (pending >= 0 && (pending / 128) / 2 == layer) pendingSplitNote.store(-1);
}

void ClassicPlayerAudioProcessor::resetLayerSplit(int layer)
{
    if (!juce::isPositiveAndBelow(layer, activeLayerCount())) return;
    cancelSplitLearn(layer);
    auto config = layerConfig(layer);
    config.lowNote = 0;
    config.highNote = 127;
    config.nordSplit = {};
    setLayerConfig(layer, config);
}

void ClassicPlayerAudioProcessor::captureSplitNote(const juce::MidiMessage& message)
{
    if (!message.isNoteOn()) return;
    const auto target = activeSplitLearn.exchange(-1);
    if (target >= 0) pendingSplitNote.store(target * 128 + message.getNoteNumber());
}

void ClassicPlayerAudioProcessor::processMasterMidiMessage(const juce::MidiMessage& message)
{
    if (!message.isController()) return;
    const auto cc = message.getControllerNumber();
    // Sustain and MIDI channel-mode messages must not become a volume control.
    if (cc == 64 || cc >= 120) return;
    const auto eqTarget = activeMasterEqLearn.exchange(-1);
    if (juce::isPositiveAndBelow(eqTarget, 3))
    {
        masterEqCC[(size_t) eqTarget].store(cc);
        masterEqCCChannel[(size_t) eqTarget].store(message.getChannel());
        startupSettingsDirty.store(true);
    }
    for (int band = 0; band < 3; ++band)
        if (cc == masterEqCC[(size_t) band].load()
            && message.getChannel() == masterEqCCChannel[(size_t) band].load())
        {
            const auto value = message.getControllerValue() / 127.0f;
            pendingMasterEq[(size_t) band].store(value);
            realtimeMasterEq[(size_t) band].store(value);
        }
    if (panicLearning.exchange(false))
    {
        panicCCChannel.store(message.getChannel());
        panicCC.store(cc);
        panicCCArmed.store(message.getControllerValue() < 64);
        startupSettingsDirty.store(true);
    }
    if (cc == panicCC.load() && message.getChannel() == panicCCChannel.load())
    {
        if (message.getControllerValue() < 64)
            panicCCArmed.store(true);
        else if (panicCCArmed.exchange(false))
            pendingPanic.store(true);
    }
    if (masterLearning.exchange(false))
    {
        masterCCChannel.store(message.getChannel());
        masterCC.store(cc);
        startupSettingsDirty.store(true);
    }
    if (cc == masterCC.load() && message.getChannel() == masterCCChannel.load())
    {
        // A controller assigned to a layer belongs to that layer, even when
        // an older performance/startup setting also assigned it to master.
        // This check is needed on both the standalone and plugin MIDI paths.
        bool assignedToLayer = false;
        for (int layer = 0; layer < activeLayerCount() && !assignedToLayer; ++layer)
            for (int target = 0; target < learnTargetCount; ++target)
                if (learnedCCs[(size_t) layer][(size_t) target].load(std::memory_order_relaxed) == cc)
                {
                    const auto assignedChannel = learnedChannels[(size_t) layer][(size_t) target]
                                                     .load(std::memory_order_relaxed);
                    if (assignedChannel < 0 || assignedChannel == message.getChannel())
                    {
                        assignedToLayer = true;
                        break;
                    }
                }
        if (!assignedToLayer)
            pendingMasterValue.store(message.getControllerValue() / 127.0f);
    }
}

void ClassicPlayerAudioProcessor::timerCallback()
{
    consumeMidiControlUpdates();
    flushParameterMidiUpdates();
    drainHeadlessUiMidi();
    engine.topUpSpareSettings(); // keeps spare FluidSynth settings ready for loads made under the audio lock
    if (wrapperType == wrapperType_Standalone && padStripSettingsLoaded && ++padStripSaveTicks >= 20)
    {
        padStripSaveTicks = 0;
        savePadStripSettings();
    }
    if (pendingPanic.exchange(false)) panic();
    // The editor drives the Live Set switch. If it was closed between the fade-out and
    // the program load, nothing would ever fade back in and the output would stay muted.
    if (const auto fadeStart = liveSetFadeOutStartMs.load(std::memory_order_relaxed);
        fadeStart != 0 && juce::Time::getMillisecondCounter() - fadeStart > 4000)
        cancelLiveSetFade();
    if (const auto until = swapWatchUntilMs.load(std::memory_order_relaxed);
        until != 0 && static_cast<juce::int32>(juce::Time::getMillisecondCounter() - until) > 0)
    {
        swapWatchUntilMs.store(0, std::memory_order_relaxed);
        juce::String line;
        line << "    2,5 s apos a troca: blocos=" << swapWatchBlocks.load()
             << " | maior tempo de processamento de um bloco: "
             << juce::String(swapWatchMaxBlockMs.load(), 2) << " ms | blocos acima de 80% do orcamento: "
             << swapWatchOverruns.load() << " | travadas (intervalos longos): " << swapWatchGaps.load()
             << " | maior travada: " << juce::String(swapWatchMaxGapMs.load(), 1) << " ms\n";
        programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(line);
    }
    // Message-thread updates and file I/O work even with the editor closed.
    if (startupSettingsDirty.exchange(false)) saveStartupSettings();
}

ClassicPlayerAudioProcessor::ClassicPlayerAudioProcessor(juce::File programStorageOverride)
    : AudioProcessor([]{ BusesProperties buses;
        buses=buses.withOutput("Output",juce::AudioChannelSet::stereo(),true); // withOutput devolve uma cópia
        for(int i=2;i<=9;++i)buses=buses.withOutput("Layer Out "+juce::String(i),juce::AudioChannelSet::stereo(),false);
        return buses;}()),
      parameters(*this, nullptr, "CLASSIC_PLAYER", createParameters()),
      programStorageRoot(std::move(programStorageOverride))
{
    analogPresetIndices.fill(-1);
    drumPadFormats.registerBasicFormats();
    buildGenericMidiTables();
    // APVTS parameter objects survive replaceState. Resolve their atomic values
    // once so the audio callback never builds names or searches the parameter map.
    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
    {
        const auto prefix = "layer" + juce::String(layer + 1);
        auto& cached = realtimeLayerParameters[(size_t) layer];
        cached.Pan = parameters.getRawParameterValue(prefix + "Pan");
        cached.Gain = parameters.getRawParameterValue(prefix + "Gain");
        jassert(cached.Gain != nullptr);
        cached.PreGainDb = parameters.getRawParameterValue(prefix + "PreGainDb");
        jassert(cached.PreGainDb != nullptr);
        cached.Attack = parameters.getRawParameterValue(prefix + "Attack");
        jassert(cached.Attack != nullptr);
        cached.Decay = parameters.getRawParameterValue(prefix + "Decay");
        jassert(cached.Decay != nullptr);
        cached.SustainLevel = parameters.getRawParameterValue(prefix + "SustainLevel");
        jassert(cached.SustainLevel != nullptr);
        cached.Release = parameters.getRawParameterValue(prefix + "Release");
        jassert(cached.Release != nullptr);
        cached.Cutoff = parameters.getRawParameterValue(prefix + "Cutoff");
        jassert(cached.Cutoff != nullptr);
        cached.EqLow = parameters.getRawParameterValue(prefix + "EqLow");
        jassert(cached.EqLow != nullptr);
        cached.EqMid = parameters.getRawParameterValue(prefix + "EqMid");
        jassert(cached.EqMid != nullptr);
        cached.EqHigh = parameters.getRawParameterValue(prefix + "EqHigh");
        jassert(cached.EqHigh != nullptr);
        cached.EqLowFrequency = parameters.getRawParameterValue(prefix + "EqLowFrequency");
        jassert(cached.EqLowFrequency != nullptr);
        cached.EqMidFrequency = parameters.getRawParameterValue(prefix + "EqMidFrequency");
        jassert(cached.EqMidFrequency != nullptr);
        cached.EqHighFrequency = parameters.getRawParameterValue(prefix + "EqHighFrequency");
        jassert(cached.EqHighFrequency != nullptr);
        cached.EqLowQ = parameters.getRawParameterValue(prefix + "EqLowQ");
        jassert(cached.EqLowQ != nullptr);
        cached.EqMidQ = parameters.getRawParameterValue(prefix + "EqMidQ");
        jassert(cached.EqMidQ != nullptr);
        cached.EqHighQ = parameters.getRawParameterValue(prefix + "EqHighQ");
        jassert(cached.EqHighQ != nullptr);
        cached.Reverb = parameters.getRawParameterValue(prefix + "Reverb");
        jassert(cached.Reverb != nullptr);
        cached.ReverbSize = parameters.getRawParameterValue(prefix + "ReverbSize");
        jassert(cached.ReverbSize != nullptr);
        cached.ReverbDamping = parameters.getRawParameterValue(prefix + "ReverbDamping");
        jassert(cached.ReverbDamping != nullptr);
        cached.ReverbWidth = parameters.getRawParameterValue(prefix + "ReverbWidth");
        jassert(cached.ReverbWidth != nullptr);
        cached.Comp = parameters.getRawParameterValue(prefix + "Comp");
        jassert(cached.Comp != nullptr);
        cached.CompThreshold = parameters.getRawParameterValue(prefix + "CompThreshold");
        jassert(cached.CompThreshold != nullptr);
        cached.CompRatio = parameters.getRawParameterValue(prefix + "CompRatio");
        jassert(cached.CompRatio != nullptr);
        cached.CompAttack = parameters.getRawParameterValue(prefix + "CompAttack");
        jassert(cached.CompAttack != nullptr);
        cached.CompRelease = parameters.getRawParameterValue(prefix + "CompRelease");
        jassert(cached.CompRelease != nullptr);
        cached.CompMakeup = parameters.getRawParameterValue(prefix + "CompMakeup");
        jassert(cached.CompMakeup != nullptr);
        cached.Dx7Chorus = parameters.getRawParameterValue(prefix + "Dx7Chorus");
        jassert(cached.Dx7Chorus != nullptr);
        cached.Sf2Chorus = parameters.getRawParameterValue(prefix + "Sf2Chorus");
        jassert(cached.Sf2Chorus != nullptr);
        cached.Sf2ChorusRate = parameters.getRawParameterValue(prefix + "Sf2ChorusRate");
        jassert(cached.Sf2ChorusRate != nullptr);
        cached.Sf2ChorusDepth = parameters.getRawParameterValue(prefix + "Sf2ChorusDepth");
        jassert(cached.Sf2ChorusDepth != nullptr);
        cached.ModulationEnabled = parameters.getRawParameterValue(prefix + "ModulationEnabled");
        jassert(cached.ModulationEnabled != nullptr);
        cached.PitchBendEnabled = parameters.getRawParameterValue(prefix + "PitchBendEnabled");
        jassert(cached.PitchBendEnabled != nullptr);
    }
    liveSetHeldMidi.ensureSize(16384); // used on the audio thread; never grows in practice
    realtimeMaster.master = parameters.getRawParameterValue("master");
    realtimeMaster.limiterEnabled = parameters.getRawParameterValue("limiterEnabled");
    realtimeMaster.limiterInput = parameters.getRawParameterValue("limiterInput");
    realtimeMaster.limiterCeiling = parameters.getRawParameterValue("limiterCeiling");
    realtimeMaster.limiterRelease = parameters.getRawParameterValue("limiterRelease");
    realtimeMaster.eqEnabled = parameters.getRawParameterValue("masterEqEnabled");
    realtimeMaster.eqLowCut = parameters.getRawParameterValue("masterEqLowCut");
    realtimeMaster.eqLow = parameters.getRawParameterValue("masterEqLow");
    realtimeMaster.eqLowFrequency = parameters.getRawParameterValue("masterEqLowFrequency");
    realtimeMaster.eqMid = parameters.getRawParameterValue("masterEqMid");
    realtimeMaster.eqFrequency = parameters.getRawParameterValue("masterEqFrequency");
    realtimeMaster.eqHigh = parameters.getRawParameterValue("masterEqHigh");
    realtimeMaster.eqHighFrequency = parameters.getRawParameterValue("masterEqHighFrequency");
    realtimeMaster.eqHighCut = parameters.getRawParameterValue("masterEqHighCut");
    jassert(realtimeMaster.master && realtimeMaster.limiterEnabled && realtimeMaster.limiterInput && realtimeMaster.limiterCeiling && realtimeMaster.limiterRelease && realtimeMaster.eqEnabled && realtimeMaster.eqLowCut && realtimeMaster.eqLow && realtimeMaster.eqLowFrequency && realtimeMaster.eqMid && realtimeMaster.eqFrequency && realtimeMaster.eqHigh && realtimeMaster.eqHighFrequency && realtimeMaster.eqHighCut);
    for(auto& bank:continuousBanks)bank=std::make_unique<ContinuousPadBank>();
    juce::Logger::writeToLog(juce::String::fromUTF8(
        "ClassicPlayer processor criado (instrumento MIDI, saída estéreo)"));
    for (auto& layer : learnedCCs)
        for (auto& cc : layer) cc.store(-1);
    for (auto& layer : learnedChannels)
        for (auto& channel : layer) channel.store(-1);
    for (auto& layer : pendingCCValues)
        for (auto& value : layer) value.store(-1.0f);
    for (auto& layer : realtimeCCValues)
        for (auto& value : layer) value.store(-1.0f);
    for (auto& pressed : learnedMuteCCPressed) pressed.store(false, std::memory_order_relaxed);
    for (auto& toggles : pendingLayerMuteToggles) toggles.store(0, std::memory_order_relaxed);
    for (auto& pressed : learnedOffPressed) pressed.store(false, std::memory_order_relaxed);
    for (auto& toggles : pendingLayerOffToggles) toggles.store(0, std::memory_order_relaxed);
    for (auto& mode : learnedMuteCCModes) mode.store(-1, std::memory_order_relaxed);
    for (auto& time : learnedMuteHighTimes) time.store(0, std::memory_order_relaxed);
    for (auto& state : pendingLayerMuteStates) state.store(-1, std::memory_order_relaxed);
    for (auto& cc : learnedLiveSetSlotCCs) cc.store(-1, std::memory_order_relaxed);
    for (auto& channel : learnedLiveSetSlotChannels) channel.store(-1, std::memory_order_relaxed);
    for (auto& peak : externalPeaks) peak.store(0.0f);
    for (auto& sample : spectrumSamples) sample.store(0.0f, std::memory_order_relaxed);
    for (auto& type : layerTypes) type.store(static_cast<int>(LayerType::sf2));
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
        visualLayerOrder[(size_t) i].store(i, std::memory_order_relaxed);
    for (int layer = Sf2Engine::defaultLayerCount; layer < Sf2Engine::layerCount; ++layer)
    {
        auto config = engine.getConfig(layer);
        config.enabled = false;
        engine.setConfig(layer, config);
    }
    installBundledDx7Banks();
    loadLiveSetState();
    refreshActivation();
    startTimerHz(30);
}

ClassicPlayerAudioProcessor::~ClassicPlayerAudioProcessor()
{
    liveSetSwapTrigger.cancelPendingUpdate();
    liveSetStageAlive->store(false);
    liveSetStagePool.removeAllJobs(true, -1);
    nordBundleAlive->store(false);
    nordBundlePool.removeAllJobs(true, -1);
    stopTimer();
    if (wrapperType == wrapperType_Standalone && padStripSettingsLoaded) savePadStripSettings();
    if (startupSettingsDirty.exchange(false)) saveStartupSettings();
    stopAudioRecording();
    recordingThread.stopThread(2000);
    if (standaloneDeviceManager != nullptr)
    {
        for (const auto& identifier : registeredMidiInputIds)
            standaloneDeviceManager->removeMidiInputDeviceCallback(identifier, this);
        registeredMidiInputIds.clear();
        if (standaloneDefaultMidiCallback != nullptr)
            standaloneDeviceManager->addMidiInputDeviceCallback({}, standaloneDefaultMidiCallback);
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout ClassicPlayerAudioProcessor::createParameters()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> result;
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"master", 1}, "Master", juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 80.0f));
    result.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"masterEqEnabled", 1}, "Master EQ Enabled", false));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"limiterInput", 1}, "Limiter Input dB", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"limiterRelease", 1}, "Limiter Release ms", juce::NormalisableRange<float>(10.0f, 500.0f, 1.0f), 80.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"limiterCeiling", 1}, "Limiter Output Ceiling dB", juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -0.3f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqLow", 1}, "Master EQ Low", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqMid", 1}, "Master EQ Mid", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqFrequency", 1}, "Master EQ Mid Frequency",
        juce::NormalisableRange<float>(200.0f, 6000.0f, 1.0f, 0.35f), 1200.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqLowFrequency", 1}, "Master EQ Low Frequency",
        juce::NormalisableRange<float>(40.0f, 400.0f, 1.0f, 0.45f), 110.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqHigh", 1}, "Master EQ High", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqHighFrequency", 1}, "Master EQ High Frequency",
        juce::NormalisableRange<float>(2000.0f, 16000.0f, 1.0f, 0.45f), 8000.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqLowCut", 1}, "Master EQ Low Cut",
        juce::NormalisableRange<float>(20.0f, 250.0f, 1.0f, 0.5f), 20.0f));
    result.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"masterEqHighCut", 1}, "Master EQ High Cut",
        juce::NormalisableRange<float>(2000.0f, 20000.0f, 1.0f, 0.45f), 20000.0f));
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        const auto n = juce::String(i + 1);
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Gain", 1}, "Layer " + n + " Volume",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 80.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "PreGainDb", 1}, "Layer " + n + " Engine Gain dB",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Attack", 1}, "Layer " + n + " Attack",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 5.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Decay", 1}, "Layer " + n + " Decay ms",
            juce::NormalisableRange<float>(0.0f, 5000.0f, 1.0f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "SustainLevel", 1}, "Layer " + n + " Sustain Level %",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Release", 1}, "Layer " + n + " Release",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 50.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Cutoff", 1}, "Layer " + n + " Cutoff",
            juce::NormalisableRange<float>(0.0f, 100.0f), 100.0f,
            // Display only: whole numbers instead of "100.000000" / "69.3518448".
            // The range and stored value are unchanged, so presets are unaffected.
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float value, int) { return juce::String(juce::roundToInt(value)); })));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqLow", 1}, "Layer " + n + " EQ Low",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqMid", 1}, "Layer " + n + " EQ Mid",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqHigh", 1}, "Layer " + n + " EQ High",
            juce::NormalisableRange<float>(-18.0f, 18.0f, 0.1f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqLowFrequency", 1}, "Layer " + n + " EQ Low Frequency",
            juce::NormalisableRange<float>(40.0f, 2000.0f, 1.0f, 0.45f), 220.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqMidFrequency", 1}, "Layer " + n + " EQ Mid Frequency",
            juce::NormalisableRange<float>(60.0f, 12000.0f, 1.0f, 0.40f), 1200.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqHighFrequency", 1}, "Layer " + n + " EQ High Frequency",
            juce::NormalisableRange<float>(1000.0f, 20000.0f, 1.0f, 0.40f), 4200.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqLowQ", 1}, "Layer " + n + " EQ Low Q",
            juce::NormalisableRange<float>(0.1f, 4.0f, 0.01f, 0.5f), 0.707f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqMidQ", 1}, "Layer " + n + " EQ Mid Q",
            juce::NormalisableRange<float>(0.1f, 20.0f, 0.01f, 0.5f), 1.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "EqHighQ", 1}, "Layer " + n + " EQ High Q",
            juce::NormalisableRange<float>(0.1f, 4.0f, 0.01f, 0.5f), 0.707f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Reverb", 1}, "Layer " + n + " Reverb",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "ReverbSize", 1}, "Layer " + n + " Reverb Size",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 55.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "ReverbDamping", 1}, "Layer " + n + " Reverb Damping",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 45.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "ReverbWidth", 1}, "Layer " + n + " Reverb Width",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
        result.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{"layer" + n + "ReverbPreset", 1}, "Layer " + n + " Reverb Preset",
            -1, 3, -1));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Comp", 1}, "Layer " + n + " Compressor",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "CompThreshold", 1}, "Layer " + n + " Compressor Threshold",
            juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -18.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "CompRatio", 1}, "Layer " + n + " Compressor Ratio",
            juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 4.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "CompAttack", 1}, "Layer " + n + " Compressor Attack",
            juce::NormalisableRange<float>(0.1f, 100.0f, 0.1f, 0.45f), 10.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "CompRelease", 1}, "Layer " + n + " Compressor Release",
            juce::NormalisableRange<float>(5.0f, 1000.0f, 1.0f, 0.45f), 120.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "CompMakeup", 1}, "Layer " + n + " Compressor Makeup",
            juce::NormalisableRange<float>(0.0f, 24.0f, 0.1f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Dx7Chorus", 1}, "Layer " + n + " DX7 Chorus",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 20.0f));
        result.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{"layer" + n + "ModulationEnabled", 1},
            "Layer " + n + " Keyboard Modulation", false));
    }
    // Append new parameters after the existing layer groups so adding Mute
    // does not shift the parameter indices used by existing DAW automation.
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        const auto n = juce::String(i + 1);
        result.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{"layer" + n + "Muted", 1}, "Layer " + n + " Muted", false));
    }
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        const auto n = juce::String(i + 1);
        result.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{"layer" + n + "Off", 1}, "Layer " + n + " Off", false));
    }
    // Append rather than inserting into the existing per-layer group: DAW
    // automation of older projects keeps all of its parameter indices.
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        const auto n = juce::String(i + 1);
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Sf2Chorus", 1}, "Layer " + n + " SF2 Chorus Mix",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 0.0f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Sf2ChorusRate", 1}, "Layer " + n + " SF2 Chorus Rate",
            juce::NormalisableRange<float>(0.1f, 5.0f, 0.01f), 0.8f));
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Sf2ChorusDepth", 1}, "Layer " + n + " SF2 Chorus Depth",
            juce::NormalisableRange<float>(0.0f, 20.0f, 0.1f), 8.0f));
    }
    // Append to preserve parameter indices in existing DAW projects.
    result.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"limiterEnabled", 1}, "Master Limiter Enabled", true));
    // Append new controls so existing DAW automation indices remain stable.
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        const auto n = juce::String(i + 1);
        result.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{"layer" + n + "PitchBendEnabled", 1},
            "Layer " + n + " Pitch Bend Enabled", true));
    }
    // New pan parameters follow all existing parameters to preserve DAW automation indices.
    for(int i=0;i<Sf2Engine::layerCount;++i){const auto n=juce::String(i+1);
        result.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{"layer" + n + "Pan",1}, "Layer " + n + " Pan",
            juce::NormalisableRange<float>(-100.f,100.f,.1f),0.f));
    }
    return { result.begin(), result.end() };
}

void ClassicPlayerAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::Logger::writeToLog("prepareToPlay: sampleRate=" + juce::String(sampleRate)
                             + " buffer=" + juce::String(samplesPerBlock));
    currentSampleRate = sampleRate;
    analyserSampleRate.store(sampleRate, std::memory_order_relaxed);
    currentBlockSize = samplesPerBlock;
    audioLoad.reset(sampleRate, samplesPerBlock);
    lastAudioBlockMs.store(0, std::memory_order_relaxed);
    spectrumWritePosition.store(0, std::memory_order_relaxed);
    for (auto& sample : spectrumSamples) sample.store(0.0f, std::memory_order_relaxed);
    liveSetFadePosition = liveSetFadeFrames = 0;
    liveSetFadingOut = liveSetFadingIn = false;
    engine.prepare(sampleRate, samplesPerBlock);
    sampleEngine.prepare(sampleRate, samplesPerBlock);
    nordSampleEngine.prepare(sampleRate, samplesPerBlock);
    dx7Engine.prepare(sampleRate, samplesPerBlock);
    analogSynthEngine.prepare(sampleRate, samplesPerBlock);
    hammondEngine.prepare(sampleRate, samplesPerBlock);
    electricPianoEngine.prepare(sampleRate, samplesPerBlock);
    for(int i=0;i<Sf2Engine::layerCount;++i){
        layerMixBuffers[(size_t)i].setSize(2,samplesPerBlock);
        layerPanSmoothing[(size_t)i].reset(sampleRate,.02);
        layerPanSmoothing[(size_t)i].setCurrentAndTargetValue(realtimeLayerParameters[(size_t)i].Pan->load()/100.f);
    }
    nordOrganEngine.prepare(sampleRate, samplesPerBlock);
    drumGainScratch.setSize(Sf2Engine::layerCount + 1,samplesPerBlock);
    drumMixScratch.setSize(2,samplesPerBlock);
    for(auto& bank:continuousBanks)bank->prepare(sampleRate);
    padStripBank.prepare(sampleRate);
    for (auto& peak : drumPeaks) peak.store(0.f);
    drumGainReady.fill(false);
    for(auto& gain:drumLayerGains){gain.reset(sampleRate,0.02);gain.setCurrentAndTargetValue(0);}
    for (auto& hosted : externalInstruments) hosted.prepare(sampleRate, samplesPerBlock);
    for (auto& scratch : externalScratch)
        scratch.setSize(2, samplesPerBlock, false, true, true);
    for (auto& midiBuffer : externalMidi) midiBuffer.ensureSize(4096);
    for (auto& collector : routedMidiCollectors) collector.reset(sampleRate);
    visualMidiCollector.reset(sampleRate);
    padStripMidiCollector.reset(sampleRate);
    {
        // Identify the exact build in the Live Set diagnostics (once per process).
        static std::atomic<bool> buildLogged { false };
        if (!buildLogged.exchange(true))
            programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(
                "---- sessao iniciada | build compilado em " __DATE__ " " __TIME__ " | versao "
                + juce::String(JucePlugin_VersionString) + "\n");
    }
    outputLimiter.prepare({ sampleRate, (juce::uint32) samplesPerBlock, 2 });
    outputLimiter.setThreshold(-0.3f);
    outputLimiter.setRelease(80.0f);
    for (int channel = 0; channel < 2; ++channel)
    {
        masterEqLowCut[(size_t) channel].reset();
        masterEqLow[(size_t) channel].reset();
        masterEqMid[(size_t) channel].reset();
        masterEqHigh[(size_t) channel].reset();
        masterEqHighCut[(size_t) channel].reset();
    }
    masterEqWet.reset(sampleRate, 0.015);
    masterEqProcessingEnabled = masterEqEnabled();
    masterEqWet.setCurrentAndTargetValue(masterEqProcessingEnabled ? 1.0f : 0.0f);
    lastMasterEqValues.fill(-999.0f);
    updateMasterEq();
    if (!startupRestored && wrapperType == wrapperType_Standalone)
    {
        startupRestored = true;
        restoreStartupSettings();
    }
    masterGain.reset(sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue(parameters.getRawParameterValue("master")->load() / 100.0f);
}

void ClassicPlayerAudioProcessor::releaseResources()
{
    liveSetFadingOut = liveSetFadingIn = false;
    for(auto& bank:continuousBanks)bank->stopImmediately();
    padStripBank.stopImmediately();
    for (auto& state : nordMorphStates) state.reset();
    for(auto& peak:drumPeaks)peak.store(0.f);
    engine.reset();
    nordSampleEngine.stopAllSounds();
    dx7Engine.stopAllSounds();
    analogSynthEngine.stopAllSounds();
    hammondEngine.stopAllSounds();
    electricPianoEngine.stopAllSounds();
    nordOrganEngine.stopAllSounds();
    for (auto& hosted : externalInstruments) hosted.releaseResources();
    outputLimiter.reset();
}

bool ClassicPlayerAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if(wrapperType==wrapperType_Standalone && layouts.inputBuses.isEmpty() && !layouts.outputBuses.isEmpty()){
        const int channels=layouts.getMainOutputChannelSet().size();
        if(channels>=2 && channels<=18){
            for(int i=1;i<layouts.outputBuses.size();++i)if(!layouts.outputBuses[i].isDisabled())return false;
            return true;
        }
    }
    if(!layouts.inputBuses.isEmpty() || layouts.outputBuses.isEmpty()
       || layouts.outputBuses.size()>9 || layouts.getMainOutputChannelSet()!=juce::AudioChannelSet::stereo())return false;
    for(int i=1;i<layouts.outputBuses.size();++i)
        if(!layouts.outputBuses[i].isDisabled() && layouts.outputBuses[i]!=juce::AudioChannelSet::stereo())return false;
    return true;
}

void ClassicPlayerAudioProcessor::processBlock(juce::AudioBuffer<float>& hostOutput, juce::MidiBuffer& midi)
{
    hostOutput.clear();
    auto mainBus=getBusBuffer(hostOutput,false,0);
    float* mainChannels[]={mainBus.getWritePointer(0),mainBus.getWritePointer(1)};
    juce::AudioBuffer<float> buffer(mainChannels,2,hostOutput.getNumSamples());
    for(auto& mix:layerMixBuffers){mix.setSize(2,buffer.getNumSamples(),false,false,true);mix.clear();}
    juce::AudioProcessLoadMeasurer::ScopedTimer cpuTimer(audioLoad, buffer.getNumSamples());
    lastAudioBlockMs.store(juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
    const auto blockStartHi = juce::Time::getMillisecondCounterHiRes();
    {
        // Diagnostic: a gap far longer than one buffer means the audio thread was
        // blocked (for example by the callback lock during a program restore).
        const auto nowMs = juce::Time::getMillisecondCounterHiRes();
        const auto expectedMs = 1000.0 * buffer.getNumSamples() / juce::jmax(1.0, currentSampleRate);
        const auto gapMs = nowMs - lastBlockStartMs;
        if (lastBlockStartMs > 0.0 && gapMs < 2000.0 && gapMs > expectedMs * 3.0 + 5.0)
        {
            blockGapCount.fetch_add(1, std::memory_order_relaxed);
            if (swapWatchUntilMs.load(std::memory_order_relaxed) != 0)
            {
                swapWatchGaps.fetch_add(1, std::memory_order_relaxed);
                if (gapMs > swapWatchMaxGapMs.load(std::memory_order_relaxed))
                    swapWatchMaxGapMs.store(gapMs, std::memory_order_relaxed);
            }
            if (gapMs > maxBlockGapMs.load(std::memory_order_relaxed))
                maxBlockGapMs.store(gapMs, std::memory_order_relaxed);
        }
        lastBlockStartMs = nowMs;
    }
    juce::ScopedNoDenormals noDenormals;

    // Always consume MIDI before checking activation.  Besides driving the
    // synth, this state feeds the on-screen keyboard and chord detector, so an
    // activation refresh must never make the MIDI UI appear disconnected.
    keyboardState.processNextMidiBuffer(midi, 0, buffer.getNumSamples(), true);

    // Staged Live Set switch (see stageLiveSetSlot): the old performance keeps sounding until the
    // first new note-on arrives. That note and everything after it is held until the new program
    // is in place, then played in it.
    if (const auto swapState = liveSetSwapState.load(std::memory_order_acquire); swapState != 0)
    {
        if (swapState == 1)
        {
            bool hasNoteOn = false;
            for (const auto metadata : midi)
                if (metadata.getMessage().isNoteOn()) { hasNoteOn = true; break; }
            int expected = 1;
            if (hasNoteOn && liveSetSwapState.compare_exchange_strong(expected, 2, std::memory_order_acq_rel))
                liveSetSwapTrigger.triggerAsyncUpdate();
        }
        const auto current = liveSetSwapState.load(std::memory_order_acquire);
        if (current == 2)
        {
            for (const auto metadata : midi)
                liveSetHeldMidi.addEvent(metadata.getMessage(), 0);
            midi.clear();
        }
        else if (current == 3)
        {
            for (const auto metadata : liveSetHeldMidi)
                midi.addEvent(metadata.getMessage(), 0);
            liveSetHeldMidi.clear();
            liveSetSwapState.store(0, std::memory_order_release);
        }
    }

    if (midiRecordingActive.load(std::memory_order_acquire))
        recordMidiBuffer(midi, recordedMidiSamples);

    auto inspectDrumPadMidi = [this](const juce::MidiMessage& message)
    {
        // Drum pads follow the General MIDI percussion channel. This keeps
        // melodic notes from the keyboard (normally channel 1) isolated.
        if (message.getChannel() != 10) return;
        if (message.isNoteOn())
        {
            const auto note = message.getNoteNumber();
            for (auto& pad : drumPads)
            {
                if (pad.learning.exchange(false, std::memory_order_acq_rel))
                {
                    pad.midiNote.store(note, std::memory_order_release);
                    pad.midiCC.store(-1, std::memory_order_release);
                    pad.trigger.store(1, std::memory_order_release);
                }
                else if (pad.midiNote.load(std::memory_order_acquire) == note)
                    pad.trigger.store(1, std::memory_order_release);
            }
            return;
        }
        if (!message.isController()) return;
        const auto cc = message.getControllerNumber();
        // CC64 belongs exclusively to sustain. MIDI channel-mode messages
        // (120-127) are likewise commands, not assignable pad triggers.
        if (cc == 64 || cc >= 120) return;
        for (auto& pad : drumPads)
        {
            if (pad.learning.exchange(false, std::memory_order_acq_rel))
            {
                pad.midiCC.store(cc, std::memory_order_release);
                pad.midiNote.store(-1, std::memory_order_release);
                pad.trigger.store(1, std::memory_order_release);
            }
            else if (pad.midiCC.load(std::memory_order_acquire) == cc
                     && message.getControllerValue() >= 64)
            {
                pad.trigger.store(1, std::memory_order_release);
            }
        }
    };

    for (const auto metadata : midi)
    {
        captureSplitNote(metadata.getMessage());
        processLiveSetSlotMidiMessage(metadata.getMessage());
        inspectDrumPadMidi(metadata.getMessage());
        processMidiControlMessage(metadata.getMessage());
        processMasterMidiMessage(metadata.getMessage());
        if (metadata.getMessage().isNoteOn())
            for (int layer = 0; layer < activeLayerCount(); ++layer)
                captureNordVelocityCalibrationNote(layer, metadata.getMessage().getVelocity());
        // STOP is a safety action for a playing pad. The Learn gesture is
        // captured before MIDI device/channel routing, so playback must see
        // the same CC even if that routing excludes its channel.
        for (int layer = 0; layer < activeLayerCount(); ++layer)
            if (layerType(layer) == LayerType::continuousPads)
                continuousPads(layer).stopFromMidi(metadata.getMessage());
        padStripBank.stopFromMidi(metadata.getMessage());
    }

    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
    {
        routedMidiBuffers[(size_t) layer].clear();
        routedMidiCollectors[(size_t) layer].removeNextBlockOfMessages(
            routedMidiBuffers[(size_t) layer], buffer.getNumSamples());
        for (const auto metadata : routedMidiBuffers[(size_t) layer])
            inspectDrumPadMidi(metadata.getMessage());
    }
    visualMidiBuffer.clear();
    visualMidiCollector.removeNextBlockOfMessages(visualMidiBuffer, buffer.getNumSamples());
    keyboardState.processNextMidiBuffer(visualMidiBuffer, 0, buffer.getNumSamples(), false);
    if (midiRecordingActive.load(std::memory_order_acquire))
    {
        recordMidiBuffer(visualMidiBuffer, recordedMidiSamples);
        recordedMidiSamples += buffer.getNumSamples();
    }

    // Standalone MIDI callbacks can arrive between timer ticks. Apply the
    // learned value before the activation check and rendering so cutoff,
    // reverb and comp changes are never lost even when the UI bridge has not
    // run yet.  Keeping this before the activation check also makes the
    // parameter state deterministic while the standalone is being armed.
    applyRealtimeMidiControlUpdates();

    if (!activated.load())
    {
        buffer.clear();
        return;
    }

    float hostBpm = 0.0f;
    if (auto* playHead = getPlayHead())
    {
        const auto position = playHead->getPosition();
        if (position.hasValue())
        {
            const auto bpm = position->getBpm();
            if (bpm.hasValue() && std::isfinite(*bpm) && *bpm >= 30.0 && *bpm <= 300.0)
                hostBpm = (float) *bpm;
        }
    }

    // CC7 / CC11 drive the NPNO channel volume only while no control of the app is mapped to them.
    bool ccVolumeMapped = uiMidiMapsCC7.load(std::memory_order_relaxed)
        || masterCC.load(std::memory_order_relaxed) == 7 || panicCC.load(std::memory_order_relaxed) == 7;
    bool ccExpressionMapped = uiMidiMapsCC11.load(std::memory_order_relaxed)
        || masterCC.load(std::memory_order_relaxed) == 11 || panicCC.load(std::memory_order_relaxed) == 11;
    for (const auto& band : masterEqCC)
    {
        ccVolumeMapped = ccVolumeMapped || band.load(std::memory_order_relaxed) == 7;
        ccExpressionMapped = ccExpressionMapped || band.load(std::memory_order_relaxed) == 11;
    }
    for (int learnLayer = 0; learnLayer < Sf2Engine::layerCount; ++learnLayer)
        for (int learnTarget = 0; learnTarget < learnTargetCount; ++learnTarget)
        {
            const auto learned = learnedCCs[(size_t) learnLayer][(size_t) learnTarget].load(std::memory_order_relaxed);
            ccVolumeMapped = ccVolumeMapped || learned == 7;
            ccExpressionMapped = ccExpressionMapped || learned == 11;
        }
    std::array<Sf2Engine::LayerConfig, Sf2Engine::layerCount> nordRouting;
    std::array<Sf2Engine::LayerConfig, Sf2Engine::layerCount> nordSampleRouting;
    std::array<NordOrganEngine::Config, Sf2Engine::layerCount> nordOrganRouting;
    std::array<AnalogSynthEngine::Config, Sf2Engine::layerCount> analogRouting;
    std::array<HammondEngine::Config, Sf2Engine::layerCount> hammondRouting;
    std::array<ElectricPianoEngine::Config, Sf2Engine::layerCount> pianoRouting {};
    for(auto& c:pianoRouting)c.routing.enabled=false;
    const auto activeLayers = activeLayerCount();
    for (int i = 0; i < activeLayers; ++i)
        nordMorphStates[(size_t) i].advance(buffer.getNumSamples(), getSampleRate());
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        auto config = engine.getConfig(i);
        const bool layerOff = i < activeLayers && isLayerOff(i);
        if (i >= activeLayers || layerOff)
        {
            if (layerOff && !layerWasOff[(size_t) i])
            {
                layerWasOff[(size_t) i] = true;
                stopLayerSounds(i);
            }
            if (config.enabled)
            {
                config.enabled = false;
                engine.setConfig(i, config);
            }
            nordRouting[(size_t) i] = config;
            nordSampleRouting[(size_t) i] = config;
            dx7LayerConfigs[(size_t) i].enabled = false;
            analogLayerConfigs[(size_t) i].routing.enabled = false;
            hammondLayerConfigs[(size_t) i].routing.enabled = false;
            nordOrganLayerConfigs[(size_t) i].routing.enabled = false;
            nordOrganRouting[(size_t) i] = nordOrganLayerConfigs[(size_t) i];
            hammondRouting[(size_t) i] = hammondLayerConfigs[(size_t) i];
            hammondRouting[(size_t) i].routing.enabled = false;
            analogRouting[(size_t) i] = analogLayerConfigs[(size_t) i];
            analogRouting[(size_t) i].routing.enabled = false;
            continue;
        }
        if (layerWasOff[(size_t) i])
        {
            layerWasOff[(size_t) i] = false;
            config.enabled = true;
            engine.setConfig(i, config);
        }
        const auto& realtime = realtimeLayerParameters[(size_t) i];
        auto layerGain = realtime.Gain->load(std::memory_order_relaxed) / 100.0f;
        layerGain = nordMorphStates[(size_t)i].apply(layerGain, config.nordMorph.volume, 1.0f);
        if (isLayerMuted(i)) layerGain = 0.0f;
        // Keep the DX7 6 dB lower than the previous approved trim.
        // Keep Analog and all other sources at their approved levels.
        const auto type = layerType(i);
        if (type == LayerType::dx7)
            layerGain *= juce::Decibels::decibelsToGain(-18.0f);
        else if (type == LayerType::analog)
            layerGain *= juce::Decibels::decibelsToGain(-6.0f);
        if (type == LayerType::sf2 || type == LayerType::nord || type == LayerType::nordSample || type == LayerType::nordOrgan || type == LayerType::analog
            || type == LayerType::hammond || type == LayerType::electricPiano || type == LayerType::dx7)
            layerGain *= juce::Decibels::decibelsToGain(
                realtime.PreGainDb->load(std::memory_order_relaxed));
        config.gain = layerGain;
        config.pan = 0; // One final mixer pan for every engine, after stereo effects.
        config.mixDestination = &layerMixBuffers[(size_t)i];
        for (int target = 0; target < learnTargetCount; ++target)
        {
            config.learnedControlCCs[(size_t) target] = learnedCCs[(size_t) i][(size_t) target]
                .load(std::memory_order_relaxed);
            config.learnedControlChannels[(size_t) target] = learnedChannels[(size_t) i][(size_t) target]
                .load(std::memory_order_relaxed);
        }
        config.muteCC = learnedCCs[(size_t) i][(size_t) LearnTarget::mute].load(std::memory_order_relaxed);
        config.muteCCChannel = learnedChannels[(size_t) i][(size_t) LearnTarget::mute].load(std::memory_order_relaxed);
        config.attack = realtime.Attack->load(std::memory_order_relaxed);
        config.decayMs = realtime.Decay->load(std::memory_order_relaxed);
        config.sustainLevel = realtime.SustainLevel->load(std::memory_order_relaxed);
        config.release = realtime.Release->load(std::memory_order_relaxed);
        config.cutoff = nordMorphStates[(size_t)i].apply(
            realtime.Cutoff->load(std::memory_order_relaxed), config.nordMorph.cutoff, 100.0f);
        auto& morphState = nordMorphStates[(size_t) i];
        config.nordFx.tremoloMix = morphState.apply(config.nordFx.tremoloMix,
            config.nordMorph.tremoloAmount, 100.0f);
        config.nordFx.tremoloRate = juce::jlimit(0.2f, 12.0f, morphState.apply(
            config.nordFx.tremoloRate, config.nordMorph.tremoloRate, 12.0f));
        config.nordFx.flangerMix = morphState.apply(config.nordFx.flangerMix,
            config.nordMorph.flangerAmount, 100.0f);
        config.nordFx.flangerRate = juce::jlimit(0.05f, 5.0f, morphState.apply(
            config.nordFx.flangerRate, config.nordMorph.flangerRate, 5.0f));
        config.nordFx.chorusMix = morphState.apply(config.nordFx.chorusMix,
            config.nordMorph.chorusAmount, 100.0f);
        config.nordFx.chorusRate = juce::jlimit(0.05f, 5.0f, morphState.apply(
            config.nordFx.chorusRate, config.nordMorph.chorusRate, 5.0f));
        config.nordFx.modulationMix = morphState.apply(config.nordFx.modulationMix,
            config.nordMorph.modulationAmount, 100.0f);
        config.nordFx.modulationRate = juce::jlimit(0.05f, 12.0f, morphState.apply(
            config.nordFx.modulationRate, config.nordMorph.modulationRate, 12.0f));
        config.nordFx.delayMix = morphState.apply(config.nordFx.delayMix, config.nordMorph.delayMix, 100.0f);
        config.nordFx.delayFeedback = morphState.apply(config.nordFx.delayFeedback,
            config.nordMorph.delayFeedback, 95.0f);
        config.nordFx.delayRate = morphState.apply(config.nordFx.delayRate, config.nordMorph.delayRate, 1.0f);
        config.nordFx.ampDrive = morphState.apply(config.nordFx.ampDrive, config.nordMorph.ampDrive, 100.0f);
        if (config.nordArp.syncToClock && hostBpm > 0.0f)
            config.nordArp.bpm = hostBpm;
        if (config.nordFx.delaySync && hostBpm > 0.0f)
            config.nordFx.delayBpm = hostBpm;
        config.eqLow = realtime.EqLow->load(std::memory_order_relaxed);
        config.eqMid = realtime.EqMid->load(std::memory_order_relaxed);
        config.eqHigh = realtime.EqHigh->load(std::memory_order_relaxed);
        config.eqLowFrequency = realtime.EqLowFrequency->load(std::memory_order_relaxed);
        config.eqMidFrequency = realtime.EqMidFrequency->load(std::memory_order_relaxed);
        if (config.nordMorph.ampMidFrequency.active())
        {
            const auto normalizedFrequency = std::log(
                juce::jlimit(250.0f, 6000.0f, config.eqMidFrequency) / 250.0f) / std::log(24.0f);
            config.eqMidFrequency = 250.0f * std::pow(24.0f,
                morphState.apply(normalizedFrequency, config.nordMorph.ampMidFrequency, 1.0f));
        }
        config.eqHighFrequency = realtime.EqHighFrequency->load(std::memory_order_relaxed);
        config.eqLowQ = realtime.EqLowQ->load(std::memory_order_relaxed);
        config.eqMidQ = realtime.EqMidQ->load(std::memory_order_relaxed);
        config.eqHighQ = realtime.EqHighQ->load(std::memory_order_relaxed);
        config.reverb = realtime.Reverb->load(std::memory_order_relaxed);
        config.reverbSize = realtime.ReverbSize->load(std::memory_order_relaxed);
        config.reverbDamping = realtime.ReverbDamping->load(std::memory_order_relaxed);
        config.reverbWidth = realtime.ReverbWidth->load(std::memory_order_relaxed);
        config.compressor = realtime.Comp->load(std::memory_order_relaxed);
        config.compressorThreshold = realtime.CompThreshold->load(std::memory_order_relaxed);
        config.compressorRatio = realtime.CompRatio->load(std::memory_order_relaxed);
        config.compressorAttack = realtime.CompAttack->load(std::memory_order_relaxed);
        config.compressorRelease = realtime.CompRelease->load(std::memory_order_relaxed);
        config.compressorMakeup = realtime.CompMakeup->load(std::memory_order_relaxed);
        config.dx7Chorus = realtime.Dx7Chorus->load(std::memory_order_relaxed);
        config.sf2Chorus = realtime.Sf2Chorus->load(std::memory_order_relaxed);
        config.sf2ChorusRate = realtime.Sf2ChorusRate->load(std::memory_order_relaxed);
        config.sf2ChorusDepth = realtime.Sf2ChorusDepth->load(std::memory_order_relaxed);
        config.modulationEnabled = realtime.ModulationEnabled->load(std::memory_order_relaxed) >= 0.5f;
        config.pitchBendEnabled = realtime.PitchBendEnabled->load(std::memory_order_relaxed) >= 0.5f;
        config.reverb = morphState.apply(config.reverb, config.nordMorph.reverb, 100.0f);
        config.nordArp.rate = morphState.apply(config.nordArp.rate, config.nordMorph.arpRate, 1.0f);
        config.nordArp.rangeSemitones = juce::jlimit(0, 48, juce::roundToInt(morphState.apply(
            (float) config.nordArp.rangeSemitones, config.nordMorph.arpRange, 48.0f)));
        engine.setRuntimeConfig(i, config);
        nordRouting[(size_t) i] = config;
        nordRouting[(size_t) i].ignoreChannelVolumeCC7 = ccVolumeMapped;
        nordRouting[(size_t) i].ignoreChannelVolumeCC11 = ccExpressionMapped;
        nordRouting[(size_t) i].enabled = config.enabled
            && type == LayerType::nord
            && nordLoaded[(size_t) i].load(std::memory_order_relaxed);
        nordSampleRouting[(size_t) i] = config;
        nordSampleRouting[(size_t) i].ignoreChannelVolumeCC7 = ccVolumeMapped;
        nordSampleRouting[(size_t) i].ignoreChannelVolumeCC11 = ccExpressionMapped;
        nordSampleRouting[(size_t) i].enabled = config.enabled
            && type == LayerType::nordSample && !isLayerMuted(i);
        dx7LayerConfigs[(size_t) i] = config;
        auto analogConfig = analogLayerConfigs[(size_t) i];
        analogConfig.routing = config;
        analogConfig.routing.polyphony = AnalogSynthEngine::voicesPerLayer;
        analogConfig.routing.enabled = config.enabled && layerType(i) == LayerType::analog;
        // The Analog filter is rendered from its native cutoff field, while
        // the compact mixer edits the shared APVTS cutoff parameter. Mirror
        // that parameter into the Analog config every audio block so the
        // mixer cutoff knob has an audible effect on Analog layers too.
        analogConfig.cutoff = config.cutoff;
        analogConfig.resonance = morphState.apply(analogConfig.resonance,
            config.nordMorph.synthResonance, 1.0f);
        analogConfig.filterEnvelopeAmount = morphState.apply(analogConfig.filterEnvelopeAmount,
            config.nordMorph.synthFilterEnvelope, 1.0f);
        analogConfig.lfoToFilter = morphState.apply(analogConfig.lfoToFilter,
            config.nordMorph.synthLfoAmount, 1.0f);
        analogConfig.lfoRateHz = juce::jlimit(0.05f, 12.0f, morphState.apply(
            analogConfig.lfoRateHz, config.nordMorph.synthLfoRate, 12.0f));
        analogConfig.nordOscControl = morphState.apply(analogConfig.nordOscControl,
            config.nordMorph.synthOscControl, 127.0f);
        analogConfig.nordOscEnvelopeAmount = morphState.applySigned(analogConfig.nordOscEnvelopeAmount,
            config.nordMorph.synthOscEnvelope, 1.0f);
        analogConfig.ampAttackMs = static_cast<float>(layerAttackSeconds(config.attack) * 1000.0);
        analogConfig.ampReleaseMs = juce::jmax(15.0f, config.release * 10.0f);
        // Analog Mono/Legato intentionally has no portamento mode.  Older
        // saved programs may still carry the shared layer flag; do not let it
        // turn every lead preset into a continuous theremin glide.
        analogConfig.routing.portamento = false;
        analogRouting[(size_t) i] = analogConfig;
        pianoRouting[(size_t)i] = electricPianoLayerConfigs[(size_t)i];
        pianoRouting[(size_t)i].panel.tempo = hostBpm;
        pianoRouting[(size_t)i].routing = config;
        pianoRouting[(size_t)i].routing.ignoreChannelVolumeCC7 = ccVolumeMapped;
        pianoRouting[(size_t)i].routing.ignoreChannelVolumeCC11 = ccExpressionMapped;
        pianoRouting[(size_t)i].routing.enabled = config.enabled && type == LayerType::electricPiano;
        auto hammond = hammondLayerConfigs[(size_t)i];
        hammond.routing = config;
        hammond.routing.enabled = config.enabled && type == LayerType::hammond;
        for (size_t bar = 0; bar < hammond.bars.size(); ++bar)
            hammond.bars[bar] = juce::jlimit(0, 8, juce::roundToInt(morphState.apply(
                (float) hammond.bars[bar], config.nordMorph.drawbars[bar], 8.0f)));
        hammond.leslie = juce::jlimit(0, 2, juce::roundToInt(morphState.apply(
            (float) hammond.leslie, config.nordMorph.leslieSpeed, 2.0f)));
        hammondRouting[(size_t) i] = hammond;
        auto nordOrgan = nordOrganLayerConfigs[(size_t)i];
        nordOrgan.routing = config;
        nordOrgan.routing.enabled = config.enabled && type == LayerType::nordOrgan;
        for (size_t bar = 0; bar < nordOrgan.drawbars.size(); ++bar)
            nordOrgan.drawbars[bar] = juce::jlimit(0, 8, juce::roundToInt(morphState.apply(
                (float) nordOrgan.drawbars[bar], config.nordMorph.drawbars[bar], 8.0f)));
        nordOrgan.rotary = juce::jlimit(0, 2, juce::roundToInt(morphState.apply(
            (float) nordOrgan.rotary, config.nordMorph.leslieSpeed, 2.0f)));
        nordOrganRouting[(size_t)i] = nordOrgan;
    }
    engine.process(buffer, midi, &routedMidiBuffers);
    sampleEngine.process(buffer, midi, routedMidiBuffers, nordRouting);
    nordSampleEngine.process(buffer, midi, routedMidiBuffers, nordSampleRouting);
    renderExternalInstruments(buffer, midi);
    dx7Engine.process(buffer, midi, &routedMidiBuffers, dx7LayerConfigs);
    analogSynthEngine.process(buffer, midi, analogRouting, &routedMidiBuffers);
    // The engine applies MIDI (mod wheel -> Leslie speed, mapped CCs -> drawbars/level, Learn) to the
    // block-local copy only. Write any change back to the stored config so the editor follows the
    // controller; unchanged values are never touched, so morph/preset state is preserved.
    struct HammondLive
    {
        int leslie = 0, preset = 0, learning = -1;
        float level = 0.0f, click = 0.0f, leakage = 0.0f, drive = 0.0f, organReverb = 0.0f;
        std::array<int, 9> bars {};
        std::array<int, HammondEngine::Config::learnCount> cc {}, channel {};
        bool operator==(const HammondLive& o) const noexcept
        { return leslie == o.leslie && preset == o.preset && learning == o.learning && level == o.level
              && click == o.click && leakage == o.leakage && drive == o.drive && organReverb == o.organReverb
              && bars == o.bars && cc == o.cc && channel == o.channel; }
    };
    const auto liveOf = [](const HammondEngine::Config& c)
    { return HammondLive { c.leslie, c.preset, c.learning, c.level, c.click, c.leakage, c.drive, c.organReverb,
                           c.bars, c.cc, c.channel }; };
    std::array<HammondLive, Sf2Engine::layerCount> hammondBefore {};
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
        if (layerType(i) == LayerType::hammond) hammondBefore[(size_t) i] = liveOf(hammondRouting[(size_t) i]);
    hammondEngine.process(buffer, midi, hammondRouting, &routedMidiBuffers);
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        if (layerType(i) != LayerType::hammond) continue;
        const auto after = liveOf(hammondRouting[(size_t) i]);
        if (after == hammondBefore[(size_t) i]) continue;
        auto& stored = hammondLayerConfigs[(size_t) i];
        stored.leslie = after.leslie; stored.preset = after.preset; stored.learning = after.learning;
        stored.level = after.level; stored.bars = after.bars; stored.cc = after.cc; stored.channel = after.channel;
        stored.click = after.click; stored.leakage = after.leakage; stored.drive = after.drive;
        stored.organReverb = after.organReverb;
    }
    electricPianoEngine.process(buffer, midi, pianoRouting, &routedMidiBuffers);
    // A layer that is OFF was never copied into pianoRouting: writing it back would replace the
    // stored sound with the default one.
    for(int i=0;i<activeLayers;++i)if(!layerWasOff[(size_t)i]&&layerType(i)==LayerType::electricPiano){
        auto& stored=electricPianoLayerConfigs[(size_t)i];const auto& live=pianoRouting[(size_t)i];
        stored.controls=live.controls;stored.panel=live.panel;stored.preset=live.preset;stored.cc=live.cc;stored.channel=live.channel;stored.learning=live.learning;
    }
    nordOrganEngine.process(buffer, midi, nordOrganRouting, &routedMidiBuffers);
    // MIDI morphs take effect on the next render block, never before their
    // event timestamp. Engine gain/filter smoothing prevents controller steps.
    for (int i = 0; i < activeLayers; ++i)
    {
        const auto config = engine.getConfig(i);
        if (!config.nordMorph.active()) continue;
        auto& state = nordMorphStates[(size_t)i];
        const auto consume = [&](const juce::MidiBuffer& events)
        {
            for (const auto event : events)
            {
                const auto m = event.getMessage();
                if (config.midiChannel != 0 && m.getChannel() != config.midiChannel) continue;
                if (m.isController()) state.controller(m.getControllerNumber(), m.getControllerValue());
                else if (m.isChannelPressure()) state.pressure(m.getChannelPressureValue());
            }
        };
        consume(midi); consume(routedMidiBuffers[(size_t)i]);
    }
    processDrumPads(buffer, midi);
    for(int layer=0;layer<activeLayerCount();++layer)
    {
        if(layerType(layer)!=LayerType::continuousPads)continue;
        if(isLayerOff(layer))continue; // OFF: no MIDI handling, no filtering, no rendering
        auto& bank=continuousPads(layer);const auto config=engine.getConfig(layer);
        const auto inspect=[&](const juce::MidiBuffer& events){for(const auto event:events)
        {const auto message=event.getMessage();
         // Pad Learn stores the controller's own MIDI channel, so mapped CCs/notes stay usable
         // even when the layer's note input is set to another channel.
         if(message.isController()||message.isNoteOn()||bank.learningTarget()>=0
            ||config.midiChannel==0||message.getChannel()==config.midiChannel)
             bank.midi(message);}};
        inspect(midi);inspect(routedMidiBuffers[(size_t)layer]);
        // getConfig returns the stored routing snapshot, not the values applied
        // by setRuntimeConfig above. Read the live parameter so both the pad
        // slider and MIDI Learn affect the filter during playback.
        const auto cutoff = realtimeLayerParameters[(size_t)layer].Cutoff->load(std::memory_order_relaxed);
        const auto cutoffFrequency = 80.0f * std::pow(250.0f,
            juce::jlimit(0.0f, 100.0f, cutoff) / 100.0f);
        bank.render(layerMixBuffers[(size_t)layer],config.enabled && !isLayerMuted(layer)
                    ? realtimeLayerParameters[(size_t)layer].Gain->load(std::memory_order_relaxed)/100.f:0.f,
                    config.highPassHz,juce::jmin(config.lowPassHz, cutoffFrequency),
                    {config.eqLow,config.eqMid,config.eqHigh,
                     config.eqLowFrequency,config.eqMidFrequency,config.eqHighFrequency,
                     config.eqLowQ,config.eqMidQ,config.eqHighQ});
    }
    {
        // Standalone pad strip: its own CC map, volume and cutoff.
        for (const auto event : midi) padStripBank.midi(event.getMessage());
        padStripMidiBuffer.clear();
        padStripMidiCollector.removeNextBlockOfMessages(padStripMidiBuffer, buffer.getNumSamples());
        for (const auto event : padStripMidiBuffer) padStripBank.midi(event.getMessage());
        const auto cutoffFrequency = 80.0f * std::pow(250.0f,
            juce::jlimit(0.0f, 100.0f, padStripCutoff.load(std::memory_order_relaxed)) / 100.0f);
        padStripBank.render(buffer, padStripVolume.load(std::memory_order_relaxed) / 100.0f,
                            20.0f, cutoffFrequency, ContinuousPadBank::EqSettings{});
    }
    for(int layer=0;layer<activeLayers;++layer){
        auto& mix=layerMixBuffers[(size_t)layer];
        auto& pan=layerPanSmoothing[(size_t)layer];
        const int requested=LayerMix::validOutput(engine.getConfig(layer).outputBus);
        const bool mono=LayerMix::isMono(requested);
        pan.setTargetValue(realtimeLayerParameters[(size_t)layer].Pan->load()/100.f);
        for(int sample=0;sample<mix.getNumSamples();++sample){const auto position=pan.getNextValue();
            if(!mono)for(int ch=0;ch<2;++ch)mix.getWritePointer(ch)[sample]*=LayerMix::panGain(position,ch);}
        const bool standalone=wrapperType==wrapperType_Standalone;
        bool enabled[9]{};
        for(int b=0;b<getBusCount(false)&&b<9;++b)enabled[b]=getBus(false,b)->isEnabled();
        const auto route=LayerMix::route(requested,standalone,layerOutputChannelCount(),enabled,juce::jmin(9,getBusCount(false)));
        auto busView=getBusBuffer(hostOutput,false,route.bus);
        if(route.channel>=0){
            auto* output=busView.getWritePointer(route.channel);
            for(int sample=0;sample<mix.getNumSamples();++sample)
                LayerMix::addMono(output[sample],mix.getSample(0,sample),mix.getSample(1,sample));
        }else{
            const int offset=standalone && isLayerOutputAvailable(requested) ? requested*2 : 0;
            for(int ch=0;ch<2;++ch)busView.addFrom(offset+ch,0,mix,ch,0,buffer.getNumSamples());
        }
    }
    // Layers were summed through hostOutput, not through `buffer`, so JUCE still believes
    // `buffer` is clear and would skip master gain, EQ and limiter. Mark it as written.
    buffer.getWritePointer(0);
    // Physical channels 1/2 also carry mono destinations 9/10 in Standalone.
    // They were summed once above; only this stereo view enters the master chain.
    // Extra physical channels/buses bypass master calibration, EQ and limiter.
    // The master control is calibrated with +6 dB of nominal output gain.
    // With the limiter enabled, its final ceiling keeps this boost clip-safe.
    // With it bypassed, the user accepts peaks above 0 dBFS.
    const auto masterLinear = realtimeMaster.master->load(std::memory_order_relaxed) / 100.0f;
    masterGain.setTargetValue(masterLinear);
    const auto masterTrim = juce::Decibels::decibelsToGain(6.0f);
    if (!masterGain.isSmoothing())
        buffer.applyGain(masterGain.getCurrentValue() * masterTrim);
    else for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        const auto gain = masterGain.getNextValue() * masterTrim;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            buffer.getWritePointer(channel)[sample] *= gain;
    }
    updateMasterEq();
    const auto masterEqIsEnabled = masterEqEnabled();
    if (masterEqIsEnabled != masterEqProcessingEnabled)
    {
        if (masterEqIsEnabled)
        {
            for (int channel = 0; channel < 2; ++channel)
            {
                masterEqLowCut[(size_t) channel].reset();
                masterEqLow[(size_t) channel].reset();
                masterEqMid[(size_t) channel].reset();
                masterEqHigh[(size_t) channel].reset();
                masterEqHighCut[(size_t) channel].reset();
            }
        }
        masterEqProcessingEnabled = masterEqIsEnabled;
        masterEqWet.setTargetValue(masterEqIsEnabled ? 1.0f : 0.0f);
    }
    const bool lowEqEnabled = std::abs(lastMasterEqValues[1]) > 0.0001f;
    const bool midEqEnabled = std::abs(lastMasterEqValues[3]) > 0.0001f;
    const bool highEqEnabled = std::abs(lastMasterEqValues[5]) > 0.0001f;
    const bool lowCutEnabled = lastMasterEqValues[0] > 20.5f;
    const bool highCutEnabled = lastMasterEqValues[7] < 19950.0f;
    const bool masterEqHasActiveBands = lowEqEnabled || midEqEnabled || highEqEnabled
                                     || lowCutEnabled || highCutEnabled;
    if (masterEqHasActiveBands && (masterEqIsEnabled || masterEqWet.isSmoothing()))
    {
        const auto channels = juce::jmin(2, buffer.getNumChannels());
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        {
            const auto wet = masterEqWet.isSmoothing() ? masterEqWet.getNextValue()
                                                       : (masterEqIsEnabled ? 1.0f : 0.0f);
            for (int channel = 0; channel < channels; ++channel)
            {
                auto* samples = buffer.getWritePointer(channel);
                const auto dry = samples[sample];
                auto value = lowCutEnabled
                    ? masterEqLowCut[(size_t) channel].processSample(dry) : dry;
                if (lowEqEnabled) value = masterEqLow[(size_t) channel].processSample(value);
                if (midEqEnabled) value = masterEqMid[(size_t) channel].processSample(value);
                if (highEqEnabled) value = masterEqHigh[(size_t) channel].processSample(value);
                if (highCutEnabled)
                    value = masterEqHighCut[(size_t) channel].processSample(value);
                samples[sample] = dry + (value - dry) * wet;
            }
        }
    }
    else if (masterEqWet.isSmoothing())
        masterEqWet.skip(buffer.getNumSamples());
    juce::dsp::AudioBlock<float> block(buffer);
    juce::dsp::ProcessContextReplacing<float> context(block);
    const auto limiterEnabled = realtimeMaster.limiterEnabled->load(std::memory_order_relaxed) >= 0.5f;
    const auto limiterCeiling = realtimeMaster.limiterCeiling->load(std::memory_order_relaxed);
    if (limiterEnabled)
        buffer.applyGain(juce::Decibels::decibelsToGain(realtimeMaster.limiterInput->load(std::memory_order_relaxed)));
    else
        sanitizeOutput(buffer);
    float inputPeak = 0.0f;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        inputPeak = juce::jmax(inputPeak, buffer.getMagnitude(channel, 0, buffer.getNumSamples()));
    if (limiterEnabled)
    {
        outputLimiter.setThreshold(limiterCeiling);
        outputLimiter.setRelease(realtimeMaster.limiterRelease->load(std::memory_order_relaxed));
        outputLimiter.process(context);
        applyOutputSafety(buffer, limiterCeiling);
    }
    float outputPeak = 0.0f;
    if (limiterEnabled)
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            outputPeak = juce::jmax(outputPeak, buffer.getMagnitude(channel, 0, buffer.getNumSamples()));
    else
        outputPeak = inputPeak; // No processing changes the buffer after this measurement.
    limiterInputPeak.store(inputPeak, std::memory_order_relaxed);
    limiterOutputPeak.store(outputPeak, std::memory_order_relaxed);
    // JUCE's Limiter applies make-up gain after its compressors (7.5 dB from
    // the first stage plus compensation for the threshold). Comparing raw
    // input/output peaks without removing that gain incorrectly reads 0 dB GR.
    const auto makeupDb = 7.5f - limiterCeiling;
    const auto inputDb = juce::Decibels::gainToDecibels(inputPeak, -60.0f);
    const auto outputBeforeMakeupDb = juce::Decibels::gainToDecibels(outputPeak, -60.0f) - makeupDb;
    limiterReduction.store(limiterEnabled && inputPeak > 0.00001f
        ? juce::jlimit(0.0f, 60.0f, inputDb - outputBeforeMakeupDb) : 0.0f,
        std::memory_order_relaxed);

    // The fade-out runs while the old instruments are still playing. Only
    // after it reaches silence does the editor replace the program and clear
    // voices/CC64; the new program then fades in. This avoids the hard cut
    // caused by stopping the old synth before playing any transition audio.
    if (liveSetFadingOut || liveSetFadingIn)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        {
            const auto progress = static_cast<float>(liveSetFadePosition)
                / static_cast<float>(juce::jmax(1, liveSetFadeFrames));
            // Raised-cosine curve: no corner at either end, so the fade has no audible edge.
            const auto clamped = juce::jmin(1.0f, progress);
            const auto smooth = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * clamped);
            const auto gain = liveSetFadingOut ? 1.0f - smooth : smooth;
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                buffer.getWritePointer(channel)[sample] *= gain;
            if (liveSetFadePosition < liveSetFadeFrames)
                ++liveSetFadePosition;
            if (liveSetFadingIn && liveSetFadePosition >= liveSetFadeFrames)
                liveSetFadingIn = false;
        }
    if (liveSetFadingOut && liveSetFadePosition >= liveSetFadeFrames)
        liveSetFadeOutDone.store(true, std::memory_order_release);
    if (liveSetFadingOut || liveSetFadingIn || liveSetSwapState.load(std::memory_order_relaxed) != 0)
    {
        auto postPeak = 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            postPeak = juce::jmax(postPeak, buffer.getMagnitude(channel, 0, buffer.getNumSamples()));
        liveSetPostFadePeak.store(postPeak, std::memory_order_relaxed);
    }

    // Publish the final stereo mix for the visual analyser. The audio callback
    // only performs atomic stores; FFT/windowing runs on the editor thread.
    captureSpectrum(buffer);

    // The threaded writer queues this final post-limiter mix. It never performs
    // disk I/O directly in the real-time audio callback.
    if (auto* writer = activeRecordingWriter.load(std::memory_order_acquire))
        writer->write(buffer.getArrayOfReadPointers(), buffer.getNumSamples());

    if (swapWatchUntilMs.load(std::memory_order_relaxed) != 0)
    {
        const auto took = juce::Time::getMillisecondCounterHiRes() - blockStartHi;
        const auto budgetMs = 1000.0 * buffer.getNumSamples() / juce::jmax(1.0, currentSampleRate);
        if (took > swapWatchMaxBlockMs.load(std::memory_order_relaxed))
            swapWatchMaxBlockMs.store(took, std::memory_order_relaxed);
        if (took > budgetMs * 0.8)
            swapWatchOverruns.fetch_add(1, std::memory_order_relaxed);
        swapWatchBlocks.fetch_add(1, std::memory_order_relaxed);
    }
}

void ClassicPlayerAudioProcessor::captureSpectrum(const juce::AudioBuffer<float>& buffer) noexcept
{
    if ((!spectrumCaptureEnabled.load(std::memory_order_acquire)
         && spectrumCaptureConsumers.load(std::memory_order_acquire) <= 0)
        || buffer.getNumSamples() <= 0 || buffer.getNumChannels() <= 0) return;
    const auto* left = buffer.getReadPointer(0);
    const auto* right = buffer.getNumChannels() > 1 ? buffer.getReadPointer(1) : left;
    auto write = spectrumWritePosition.load(std::memory_order_relaxed);
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
        spectrumSamples[(size_t) (write++ & (spectrumSampleCount - 1))].store(
            0.5f * (left[sample] + right[sample]), std::memory_order_relaxed);
    spectrumWritePosition.store(write, std::memory_order_release);
}

void ClassicPlayerAudioProcessor::copySpectrumSamples(float* destination, int sampleCount) const noexcept
{
    if (destination == nullptr || sampleCount <= 0) return;
    const auto count = juce::jmin(sampleCount, spectrumSampleCount);
    const auto write = spectrumWritePosition.load(std::memory_order_acquire);
    const auto available = static_cast<int>(juce::jmin(
        static_cast<unsigned int>(count), write));
    const auto missing = count - available;
    const auto oldest = write - static_cast<unsigned int>(available);
    std::fill(destination, destination + missing, 0.0f);
    for (int i = 0; i < available; ++i)
        destination[missing + i] = spectrumSamples[(size_t) ((oldest + static_cast<unsigned int>(i))
                                                             & (spectrumSampleCount - 1))].load(std::memory_order_relaxed);
    if (sampleCount > count)
        std::fill(destination + count, destination + sampleCount, 0.0f);
}

float ClassicPlayerAudioProcessor::masterEqValue(const juce::String& parameterId) const
{
    if (const auto* value = parameters.getRawParameterValue(parameterId))
        return value->load();
    return 0.0f;
}

void ClassicPlayerAudioProcessor::setMasterEqValue(const juce::String& parameterId, float value)
{
    if (auto* parameter = parameters.getParameter(parameterId))
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

bool ClassicPlayerAudioProcessor::masterEqEnabled() const noexcept
{
    return realtimeMaster.eqEnabled != nullptr
        && realtimeMaster.eqEnabled->load(std::memory_order_relaxed) >= 0.5f;
}

void ClassicPlayerAudioProcessor::setMasterEqEnabled(bool enabled)
{
    if (auto* parameter = parameters.getParameter("masterEqEnabled"))
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(enabled ? 1.0f : 0.0f);
        parameter->endChangeGesture();
    }
}

void ClassicPlayerAudioProcessor::updateMasterEq()
{
    const std::array<float, 8> values {
        realtimeMaster.eqLowCut->load(std::memory_order_relaxed), realtimeMaster.eqLow->load(std::memory_order_relaxed),
        realtimeMaster.eqLowFrequency->load(std::memory_order_relaxed), realtimeMaster.eqMid->load(std::memory_order_relaxed),
        realtimeMaster.eqFrequency->load(std::memory_order_relaxed), realtimeMaster.eqHigh->load(std::memory_order_relaxed),
        realtimeMaster.eqHighFrequency->load(std::memory_order_relaxed), realtimeMaster.eqHighCut->load(std::memory_order_relaxed)
    };
    if (values == lastMasterEqValues) return;
    const auto previous = lastMasterEqValues;
    lastMasterEqValues = values;

    const auto nyquistSafe = (float) juce::jmax(1000.0, currentSampleRate * 0.45);
    const auto lowCutFrequency = juce::jlimit(20.0f, 250.0f, values[0]);
    const auto lowFrequency = juce::jlimit(40.0f, 400.0f, values[2]);
    const auto midFrequency = juce::jlimit(200.0f, nyquistSafe, values[4]);
    const auto highFrequency = juce::jlimit(2000.0f, nyquistSafe, values[6]);
    const auto highCutFrequency = juce::jlimit(2000.0f, nyquistSafe, values[7]);
    const auto update = [](auto& filters, const auto& coefficients, bool reset = false)
    {
        for (auto& filter : filters)
        {
            filter.coefficients = coefficients;
            if (reset) filter.reset();
        }
    };
    if (values[0] != previous[0])
        update(masterEqLowCut, juce::dsp::IIR::Coefficients<float>::makeHighPass(
            currentSampleRate, lowCutFrequency), values[0] <= 20.5f);
    if (values[1] != previous[1] || values[2] != previous[2])
        update(masterEqLow, juce::dsp::IIR::Coefficients<float>::makeLowShelf(
            currentSampleRate, lowFrequency, 0.7071f,
            juce::Decibels::decibelsToGain(values[1])), std::abs(values[1]) <= 0.0001f);
    if (values[3] != previous[3] || values[4] != previous[4])
        update(masterEqMid, juce::dsp::IIR::Coefficients<float>::makePeakFilter(
            currentSampleRate, midFrequency, 0.85f,
            juce::Decibels::decibelsToGain(values[3])), std::abs(values[3]) <= 0.0001f);
    if (values[5] != previous[5] || values[6] != previous[6])
        update(masterEqHigh, juce::dsp::IIR::Coefficients<float>::makeHighShelf(
            currentSampleRate, highFrequency, 0.7071f,
            juce::Decibels::decibelsToGain(values[5])), std::abs(values[5]) <= 0.0001f);
    if (values[7] != previous[7])
        update(masterEqHighCut, juce::dsp::IIR::Coefficients<float>::makeLowPass(
            currentSampleRate, highCutFrequency), values[7] >= 19950.0f);
}

juce::Result ClassicPlayerAudioProcessor::startAudioRecording()
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (activeRecordingWriter.load(std::memory_order_acquire) != nullptr)
        return juce::Result::fail(juce::String::fromUTF8("A gravação já está em andamento."));

    auto folder = juce::File::getSpecialLocation(juce::File::userDesktopDirectory)
                      .getChildFile("Classic Player Recordings");
    if (!folder.createDirectory())
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível criar a pasta de gravações na Área de Trabalho."));

    const auto timestamp = juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S");
    recordingFile = folder.getNonexistentChildFile("Classic Player " + timestamp, ".wav", false);
    midiRecordingFile = recordingFile.withFileExtension(".mid");
    auto stream = recordingFile.createOutputStream();
    if (stream == nullptr)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível criar o arquivo WAV."));

    juce::WavAudioFormat wav;
    auto writer = std::unique_ptr<juce::AudioFormatWriter>(wav.createWriterFor(
        stream.release(), currentSampleRate, 2, 24, {}, 0));
    if (writer == nullptr)
    {
        recordingFile.deleteFile();
        recordingFile = juce::File{};
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível iniciar o codificador WAV."));
    }

    if (!recordingThread.isThreadRunning()) recordingThread.startThread();
    recordingWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
        writer.release(), recordingThread, 32768);
    recordedMidiEventCount = 0;
    recordedMidiSamples = 0;
    midiRecordingOverflowed = false;
    midiRecordingActive.store(true, std::memory_order_release);
    activeRecordingWriter.store(recordingWriter.get(), std::memory_order_release);
    juce::Logger::writeToLog("Gravação WAV + MIDI iniciada: " + recordingFile.getFullPathName());
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::stopAudioRecording()
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (activeRecordingWriter.exchange(nullptr, std::memory_order_acq_rel) == nullptr) return;
    midiRecordingActive.store(false, std::memory_order_release);
    recordingWriter.reset();
    const auto midiSaved = writeRecordedMidiFile();
    juce::Logger::writeToLog("Gravação WAV finalizada: " + recordingFile.getFullPathName());
    juce::Logger::writeToLog(midiSaved ? "Gravação MIDI finalizada: " + midiRecordingFile.getFullPathName()
                                      : "Falha ao salvar gravação MIDI");
}

bool ClassicPlayerAudioProcessor::isAudioRecording() const noexcept
{
    return activeRecordingWriter.load(std::memory_order_acquire) != nullptr;
}

juce::String ClassicPlayerAudioProcessor::recordingFilePath() const
{
    return recordingFile.getFullPathName();
}

juce::String ClassicPlayerAudioProcessor::midiRecordingFilePath() const
{
    return midiRecordingFile.getFullPathName();
}

void ClassicPlayerAudioProcessor::recordMidiBuffer(const juce::MidiBuffer& source,
                                                    juce::int64 blockStartSample) noexcept
{
    for (const auto metadata : source)
    {
        const auto& message = metadata.getMessage();
        const auto size = message.getRawDataSize();
        if (size < 1 || size > 3 || message.isMidiClock() || message.isActiveSense()) continue;
        if (recordedMidiEventCount >= recordedMidiEvents.size())
        {
            midiRecordingOverflowed = true;
            continue;
        }
        auto& event = recordedMidiEvents[recordedMidiEventCount++];
        event.samplePosition = blockStartSample + metadata.samplePosition;
        event.size = static_cast<juce::uint8>(size);
        std::copy_n(message.getRawData(), size, event.data.begin());
    }
}

bool ClassicPlayerAudioProcessor::writeRecordedMidiFile()
{
    if (midiRecordingFile == juce::File{}) return false;
    juce::MidiMessageSequence track;
    constexpr int ticksPerQuarter = 960;
    constexpr double quartersPerSecond = 2.0; // 120 BPM
    const auto ticksPerSample = ticksPerQuarter * quartersPerSecond
                              / juce::jmax(1.0, currentSampleRate);
    auto tempo = juce::MidiMessage::tempoMetaEvent(500000);
    tempo.setTimeStamp(0.0);
    track.addEvent(tempo);
    for (size_t i = 0; i < recordedMidiEventCount; ++i)
    {
        const auto& event = recordedMidiEvents[i];
        juce::MidiMessage message(event.data.data(), static_cast<int>(event.size),
                                  static_cast<double>(event.samplePosition) * ticksPerSample);
        track.addEvent(message);
    }
    auto end = juce::MidiMessage::endOfTrack();
    end.setTimeStamp(static_cast<double>(recordedMidiSamples) * ticksPerSample);
    track.addEvent(end);
    track.sort();
    track.updateMatchedPairs();

    juce::MidiFile midiFile;
    midiFile.setTicksPerQuarterNote(ticksPerQuarter);
    midiFile.addTrack(track);
    auto output = midiRecordingFile.createOutputStream();
    if (output == nullptr) return false;
    const auto written = midiFile.writeTo(*output);
    output->flush();
    if (!written) midiRecordingFile.deleteFile();
    if (midiRecordingOverflowed)
        juce::Logger::writeToLog("Aviso: limite de eventos da gravação MIDI atingido");
    return written;
}

juce::String ClassicPlayerAudioProcessor::drumPadName(int pad) const
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return {};
    const auto& state = drumPads[(size_t) pad];
    return state.path.isNotEmpty() ? juce::File(state.path).getFileNameWithoutExtension()
                                   : "PAD " + juce::String(pad + 1);
}

juce::String ClassicPlayerAudioProcessor::drumPadPath(int pad) const
{
    return juce::isPositiveAndBelow(pad, drumPadCount) ? drumPads[(size_t) pad].path : juce::String{};
}

float ClassicPlayerAudioProcessor::drumPadVolume(int pad) const
{
    return juce::isPositiveAndBelow(pad, drumPadCount)
        ? drumPads[(size_t) pad].volume.load(std::memory_order_acquire) : 1.0f;
}

void ClassicPlayerAudioProcessor::setDrumPadVolume(int pad, float normalizedVolume)
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return;
    drumPads[(size_t) pad].volume.store(juce::jlimit(0.0f, 1.0f, normalizedVolume),
                                       std::memory_order_release);
}

int ClassicPlayerAudioProcessor::drumPadMidiCC(int pad) const
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return -1;
    const auto cc = drumPads[(size_t) pad].midiCC.load(std::memory_order_acquire);
    return cc == 64 || cc >= 120 ? -1 : cc;
}

juce::String ClassicPlayerAudioProcessor::drumPadMidiMapping(int pad) const
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return {};
    const auto note = drumPads[(size_t) pad].midiNote.load(std::memory_order_acquire);
    if (note >= 0)
        return "N " + juce::MidiMessage::getMidiNoteName(note, true, true, 3);
    const auto cc = drumPadMidiCC(pad);
    return cc >= 0 ? "CC " + juce::String(cc) : juce::String{};
}

bool ClassicPlayerAudioProcessor::isDrumPadPlaying(int pad) const
{
    return juce::isPositiveAndBelow(pad, drumPadCount)
        && drumPads[(size_t) pad].position.load(std::memory_order_acquire) >= 0;
}

void ClassicPlayerAudioProcessor::triggerDrumPad(int pad)
{
    if (juce::isPositiveAndBelow(pad, drumPadCount))
        drumPads[(size_t) pad].trigger.store(1, std::memory_order_release);
}

void ClassicPlayerAudioProcessor::beginDrumPadMidiLearn(int pad)
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return;
    const auto wasLearning = drumPads[(size_t) pad].learning.load(std::memory_order_acquire);
    for (auto& state : drumPads)
        state.learning.store(false, std::memory_order_release);
    drumPads[(size_t) pad].learning.store(!wasLearning, std::memory_order_release);
}

void ClassicPlayerAudioProcessor::clearDrumPadMidiLearn(int pad)
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount)) return;
    auto& state = drumPads[(size_t) pad];
    state.learning.store(false, std::memory_order_release);
    state.midiCC.store(-1, std::memory_order_release);
    state.midiNote.store(-1, std::memory_order_release);
}

bool ClassicPlayerAudioProcessor::isDrumPadMidiLearning(int pad) const
{
    return juce::isPositiveAndBelow(pad, drumPadCount)
        && drumPads[(size_t) pad].learning.load(std::memory_order_acquire);
}

juce::Result ClassicPlayerAudioProcessor::loadDrumPad(int pad, const juce::File& file)
{
    if (!juce::isPositiveAndBelow(pad, drumPadCount) || !file.existsAsFile())
        return juce::Result::fail(juce::String::fromUTF8("Arquivo de pad inválido."));
    std::unique_ptr<juce::AudioFormatReader> reader(drumPadFormats.createReaderFor(file));
    if (reader == nullptr)
        return juce::Result::fail(juce::String::fromUTF8("Formato de áudio não suportado."));

    juce::AudioBuffer<float> decoded(juce::jmin(2, (int) reader->numChannels),
                                     (int) reader->lengthInSamples);
    if (decoded.getNumChannels() == 0 || decoded.getNumSamples() == 0
        || !reader->read(&decoded, 0, decoded.getNumSamples(), 0, true, true))
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível ler o áudio do pad."));

    const juce::ScopedLock lock(drumPadLock);
    auto& state = drumPads[(size_t) pad];
    state.audio = std::move(decoded);
    state.path = file.getFullPathName();
    state.position.store(-1, std::memory_order_release);
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::processDrumPads(juce::AudioBuffer<float>& output,
                                                  const juce::MidiBuffer&)
{
    bool hasDrumPadLayer = false;
    for (int layer = 0; layer < activeLayerCount(); ++layer)
        hasDrumPadLayer = hasDrumPadLayer || layerType(layer) == LayerType::drumPads;
    for (auto& peak : drumPeaks) peak.store(0.f, std::memory_order_relaxed);
    if (!hasDrumPadLayer) return;
    const auto padPlaying = std::any_of(drumPads.begin(), drumPads.end(), [](const auto& pad)
    {
        return pad.trigger.load(std::memory_order_relaxed) != 0
            || pad.position.load(std::memory_order_relaxed) >= 0;
    });
    if (!padPlaying) return;
    const juce::ScopedTryLock lock(drumPadLock);
    if (!lock.isLocked()) return;

    drumGainScratch.setSize(Sf2Engine::layerCount + 1,output.getNumSamples(),false,false,true);
    drumGainScratch.clear();
    drumMixScratch.setSize(2,output.getNumSamples(),false,false,true);
    drumMixScratch.clear();
    for(int layer=0;layer<activeLayerCount();++layer)
    {
        if(layerType(layer)!=LayerType::drumPads)continue;
        const auto target=engine.getConfig(layer).enabled && !isLayerMuted(layer)
            ? realtimeLayerParameters[(size_t)layer].Gain->load(std::memory_order_relaxed)/100.f : 0.f;
        auto& gain=drumLayerGains[(size_t)layer];
        if(!drumGainReady[(size_t)layer]){gain.setCurrentAndTargetValue(target);drumGainReady[(size_t)layer]=true;}
        gain.setTargetValue(target);
        for(int sample=0;sample<output.getNumSamples();++sample)
        {
            const auto value = gain.getNextValue();
            drumGainScratch.addSample(0,sample,value);
            drumGainScratch.setSample(layer+1,sample,value);
        }
    }

    for (auto& state : drumPads)
    {
        if (state.trigger.exchange(0, std::memory_order_acq_rel) != 0
            && state.audio.getNumSamples() > 0)
            state.position.store(0, std::memory_order_release);

        auto position = state.position.load(std::memory_order_acquire);
        if (position < 0 || state.audio.getNumSamples() <= 0) continue;
        const auto channels = juce::jmin(2, state.audio.getNumChannels(), output.getNumChannels());
        const auto padVolume = juce::jlimit(0.0f, 1.0f,
            state.volume.load(std::memory_order_acquire));
        for (int sample = 0; sample < output.getNumSamples() && position < state.audio.getNumSamples(); ++sample, ++position)
            for (int channel = 0; channel < channels; ++channel)
            {
                const auto dry = state.audio.getSample(channel, position) * padVolume;
                drumMixScratch.addSample(channel,sample,dry);
            }
        state.position.store(position < state.audio.getNumSamples() ? position : -1,
                             std::memory_order_release);
    }
    for (int layer=0;layer<activeLayerCount();++layer)
    {
        if (layerType(layer)!=LayerType::drumPads) continue;
        float peak=0.f;
        for(int sample=0;sample<output.getNumSamples();++sample)
            for(int channel=0;channel<juce::jmin(2,output.getNumChannels());++channel)
                peak=juce::jmax(peak,std::abs(drumMixScratch.getSample(channel,sample)
                    *drumGainScratch.getSample(layer+1,sample)));
        for(int channel=0;channel<2;++channel)for(int sample=0;sample<output.getNumSamples();++sample)
            layerMixBuffers[(size_t)layer].addSample(channel,sample,drumMixScratch.getSample(channel,sample)*drumGainScratch.getSample(layer+1,sample));
        drumPeaks[(size_t)layer].store(peak,std::memory_order_relaxed);
    }
}

void ClassicPlayerAudioProcessor::refreshActivation()
{
    activated.store(LicenseVerifier::isActivated());
}

juce::Result ClassicPlayerAudioProcessor::loadSoundFont(int layer, const juce::File& file,
                                                         const juce::String& category)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    if (layerType(layer) != LayerType::sf2)
        return juce::Result::fail("Esta layer aceita arquivos SF2. Use uma layer Nord para importar .npno.");
    if (ClassicSoundFile::isPianoFile(file))
        return juce::Result::fail("Arquivos .npno devem ser carregados em uma layer Nord.");
    if (category.isNotEmpty() && !soundFontCategories().contains(category))
        return juce::Result::fail("Categoria de SoundFont invalida.");
    std::shared_ptr<Sf2Engine::PreparedSoundFont> prepared;
    const auto preparation = engine.prepareSoundFont(layer, file, prepared);
    if (preparation.failed()) return preparation;
    // declared after prepared so retired FluidSynth resources are destroyed
    // only after the callback lock has been released.
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (layerType(layer) != LayerType::sf2)
        return juce::Result::fail("A layer foi alterada durante o carregamento do SF2.");
    const auto result = engine.installSoundFont(layer, prepared);
    if (result.wasOk())
    {
        externalInstruments[(size_t) layer].unload();
        analogSynthEngine.unload(layer);
        hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        nordLoaded[(size_t) layer].store(false, std::memory_order_release);
        sampleEngine.unload(layer);
        nordSampleEngine.unload(layer);
        dx7Engine.unload(layer);
        layerTypes[(size_t) layer].store(static_cast<int>(LayerType::sf2));
        savedPaths[(size_t) layer] = file.getFullPathName();
        if (category.isNotEmpty()) { float release = 0.0f; if (categoryReleaseDefault(category, release)) setLayerReleaseControl(layer, release); }
    }
    return result;
}

juce::Result ClassicPlayerAudioProcessor::loadNordPiano(int layer, const juce::File& file,
                                                         const juce::String& category)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    if (layerType(layer) != LayerType::nord)
        return juce::Result::fail("Adicione uma layer Nord para importar um piano .npno.");
    if (!ClassicSoundFile::isPianoFile(file))
        return juce::Result::fail("A layer Nord aceita somente arquivos .npno ou .ckp.");
    if (category.isNotEmpty() && !soundFontCategories().contains(category))
        return juce::Result::fail(juce::String::fromUTF8("Categoria de piano Nord inválida."));

    std::shared_ptr<NordPianoDecoder::Instrument> prepared;
    const auto preparation = sampleEngine.prepareSample(file, prepared);
    if (preparation.failed()) return preparation;
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (layerType(layer) != LayerType::nord)
        return juce::Result::fail("A layer foi alterada durante o carregamento do piano.");
    sampleEngine.stopLayerSounds(layer);
    const auto result = sampleEngine.loadSample(layer, file, std::move(prepared));
    if (result.failed()) return result;

    externalInstruments[(size_t) layer].unload();
    nordSampleEngine.unload(layer);
    analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
    engine.unloadSoundFont(layer);
    dx7Engine.unload(layer);
    savedPaths[(size_t) layer] = file.getFullPathName();
    if (category.isNotEmpty()) setLayerLibraryCategory(layer, category);
    nordLoaded[(size_t) layer].store(true, std::memory_order_release);

    if (category.isNotEmpty())
    {
        auto routing = layerConfig(layer);
        routing.pianoReleaseSamplesEnabled = category == "Upright Piano";
        // New piano loads use the measured piano model (wider volume range and per-key decay). Saved
        // performances restore their own values and keep the old behaviour.
        routing.pianoDynamicsExponent = 2.2f;
        routing.pianoNaturalDecay = true;
        // Reference model for new loads: fixed velocity law, Dyn 0.82/0.65/0.50, release floor, 3 ms attack, SOFT voicing.
        routing.pianoReferenceModel = true;
        routing.pianoDynamicCompression = 0;
        routing.pianoTimbre = 0;
        routing.attack = 3.0f;
        setLayerConfig(layer, routing);
    }

    // Apply category defaults for a user load; project restoration calls this
    // method without a category and keeps the saved parameter value intact.
    if (category.isNotEmpty()) { float release = 0.0f; if (categoryReleaseDefault(category, release)) setLayerReleaseControl(layer, release); }
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::loadNordSample(int layer, const juce::File& file)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    if (layerType(layer) != LayerType::nordSample)
        return juce::Result::fail("Adicione uma layer Nord Sample (NSMP, NSMP3 ou NSMP4) antes de carregar o arquivo.");

    // Decode the potentially large compressed sample away from the processor
    // callback lock. The new instrument is swapped atomically by the sampler.
    std::shared_ptr<NordSampleDecoder::Instrument> prepared;
    const auto preparation = nordSampleEngine.prepareSample(file, prepared);
    if (preparation.failed()) return preparation;
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (layerType(layer) != LayerType::nordSample)
        return juce::Result::fail(juce::String::fromUTF8("O tipo da layer mudou durante a importação."));
    nordSampleEngine.stopLayerSounds(layer);
    const auto result = nordSampleEngine.loadSample(layer, file, std::move(prepared));
    if (result.failed()) return result;
    externalInstruments[(size_t) layer].unload();
    engine.unloadSoundFont(layer);
    sampleEngine.unload(layer);
    nordLoaded[(size_t) layer].store(false, std::memory_order_release);
    dx7Engine.unload(layer);
    analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
    savedPaths[(size_t) layer] = file.getFullPathName();
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::unloadNordSample(int layer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    nordSampleEngine.unload(layer);
    if (layerType(layer) == LayerType::nordSample) savedPaths[(size_t) layer].clear();
}

void ClassicPlayerAudioProcessor::unloadSoundFont(int layer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    engine.unloadSoundFont(layer);
    nordLoaded[(size_t) layer].store(false, std::memory_order_release);
    sampleEngine.unload(layer);
    nordSampleEngine.unload(layer);
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) savedPaths[(size_t) layer].clear();
}

bool ClassicPlayerAudioProcessor::supportsExternalInstruments() const noexcept
{
    // External VST/AU hosting was removed from Classic Player. The application
    // now has dedicated SF2 and DX7 layer types only, which keeps the layer
    // engine deterministic and prevents hosted plug-ins from destabilising it.
    return false;
}

juce::Result ClassicPlayerAudioProcessor::loadExternalInstrument(int layer, const juce::File& file)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (!supportsExternalInstruments())
        return juce::Result::fail(juce::String::fromUTF8("Instrumentos externos só podem ser carregados no Classic Player standalone."));
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));

    const auto result = externalInstruments[(size_t) layer].loadInstrument(
        file, currentSampleRate, currentBlockSize);
    if (result.wasOk())
    {
        // The callback lock is already held here; do not call unloadSoundFont(),
        // which also locks it. Loading an external instrument replaces the SF2.
        engine.unloadSoundFont(layer);
        nordLoaded[(size_t) layer].store(false, std::memory_order_release);
        sampleEngine.unload(layer);
        nordSampleEngine.unload(layer);
        dx7Engine.unload(layer);
        layerTypes[(size_t) layer].store(static_cast<int>(LayerType::vst));
        savedPaths[(size_t) layer].clear();
    }
    return result;
}

void ClassicPlayerAudioProcessor::unloadExternalInstrument(int layer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        externalInstruments[(size_t) layer].unload();
}

bool ClassicPlayerAudioProcessor::hasExternalInstrument(int layer) const
{
    return juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        && externalInstruments[(size_t) layer].isLoaded();
}

juce::String ClassicPlayerAudioProcessor::externalInstrumentName(int layer) const
{
    return juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        ? externalInstruments[(size_t) layer].getName() : juce::String{};
}

juce::AudioProcessorEditor* ClassicPlayerAudioProcessor::createExternalInstrumentEditor(int layer)
{
    return juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        ? externalInstruments[(size_t) layer].createEditor() : nullptr;
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::availableExternalInstruments() const
{
    return externalInstrumentLibrary;
}

void ClassicPlayerAudioProcessor::refreshExternalInstrumentLibrary()
{
    if (!supportsExternalInstruments())
    {
        externalInstrumentLibrary.clear();
        return;
    }

    externalInstrumentLibrary = ExternalInstrumentHost::findInstalledInstruments();
}

void ClassicPlayerAudioProcessor::appendExternalMidi(int layer, const juce::MidiBuffer& incoming,
                                                      juce::MidiBuffer& destination)
{
    const auto config = engine.getConfig(layer);
    const auto portamento = config.portamento ? 127 : 0;
    if (lastExternalPortamento[(size_t) layer] != portamento)
    {
        destination.addEvent(juce::MidiMessage::controllerEvent(
            config.midiChannel > 0 ? config.midiChannel : 1, 65, portamento), 0);
        destination.addEvent(juce::MidiMessage::controllerEvent(
            config.midiChannel > 0 ? config.midiChannel : 1, 5, 32), 0);
        lastExternalPortamento[(size_t) layer] = portamento;
    }
    for (const auto metadata : incoming)
    {
        auto message = metadata.getMessage();
        // JUCE exposes the channel for every MIDI message. System messages
        // use channel 0, so a channel-specific layer naturally ignores them.
        if (config.midiChannel > 0 && message.getChannel() != config.midiChannel)
            continue;
        if (message.isController() && message.getControllerNumber() == 64 && !config.sustainEnabled)
            continue;

        if (message.isNoteOn() || message.isNoteOff())
        {
            const auto note = message.getNoteNumber();
            if (note < config.lowNote || note > config.highNote) continue;
            message.setNoteNumber(juce::jlimit(0, 127, note + config.octave * 12));
        }
        destination.addEvent(message, metadata.samplePosition);
    }
}

void ClassicPlayerAudioProcessor::renderExternalInstruments(juce::AudioBuffer<float>& output,
                                                             const juce::MidiBuffer& hostMidi)
{
    juce::ignoreUnused(output, hostMidi);
    // External VST/AU hosting was deliberately retired. This no-op keeps
    // projects from older versions safe to load without running third-party
    // code or leaving an audible hidden layer.
}

juce::String ClassicPlayerAudioProcessor::soundFontPath(int layer) const
{
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        && layerType(layer) == LayerType::nordSample)
        return nordSampleEngine.path(layer);
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        && nordLoaded[(size_t) layer].load(std::memory_order_acquire))
        return sampleEngine.path(layer);
    return engine.getSoundFontPath(layer);
}
Sf2Engine::LayerConfig ClassicPlayerAudioProcessor::layerConfig(int layer) const
{
    auto config = engine.getConfig(layer);
    if(juce::isPositiveAndBelow(layer,Sf2Engine::layerCount))config.pan=realtimeLayerParameters[(size_t)layer].Pan->load()/100.f;
    // Shared SF2 bookkeeping has its own range; report the effective Moog ceiling.
    if (layerType(layer) == LayerType::analog) config.polyphony = AnalogSynthEngine::voicesPerLayer;
    return config;
}
void ClassicPlayerAudioProcessor::setLayerConfig(int layer, const Sf2Engine::LayerConfig& c) {
    if(!juce::isPositiveAndBelow(layer,Sf2Engine::layerCount))return;
    auto updated=c;updated.pan=std::isfinite(c.pan)?juce::jlimit(-1.f,1.f,c.pan):0.f;
    updated.mixDestination=nullptr;updated.outputBus=LayerMix::validOutput(c.outputBus);
    engine.setConfig(layer,updated);
    if(auto* p=parameters.getParameter("layer"+juce::String(layer+1)+"Pan"))
        p->setValueNotifyingHost(p->convertTo0to1(updated.pan*100.f));
}
void ClassicPlayerAudioProcessor::setLayerReleaseControl(int layer, float release)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    const auto value = juce::jlimit(0.0f, 100.0f, release);
    if (auto* parameter = parameters.getParameter("layer" + juce::String(layer + 1) + "Release"))
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    auto config = engine.getConfig(layer);
    config.release = value;
    engine.setConfig(layer, config);
}

juce::Result ClassicPlayerAudioProcessor::beginNordVelocityCalibration(int layer)
{
    if (!juce::isPositiveAndBelow(layer, activeLayerCount())
        || layerType(layer) != LayerType::nord || !nordLoaded[(size_t) layer].load())
        return juce::Result::fail("Carregue um piano NPNO na layer antes de calibrar.");
    auto& capture = nordVelocityCaptures[(size_t) layer];
    const juce::SpinLock::ScopedLockType guard(capture.lock);
    capture.stage = 0;
    capture.count = 0;
    for (auto& stage : capture.samples) stage.fill(0);
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::advanceNordVelocityCalibration(int layer)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    auto& capture = nordVelocityCaptures[(size_t) layer];
    const juce::SpinLock::ScopedLockType guard(capture.lock);
    if (capture.stage < 0 || capture.stage >= 2)
        return juce::Result::fail(juce::String::fromUTF8("A calibração não está aguardando esta etapa."));
    if (capture.count < 5)
        return juce::Result::fail("Toque cinco notas para registrar esta etapa.");
    ++capture.stage;
    capture.count = 0;
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::finishNordVelocityCalibration(int layer)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        || layerType(layer) != LayerType::nord)
        return juce::Result::fail(juce::String::fromUTF8("Esta calibração é exclusiva da layer NPNO."));

    std::array<int, 3> medians {};
    auto& capture = nordVelocityCaptures[(size_t) layer];
    {
        const juce::SpinLock::ScopedLockType guard(capture.lock);
        if (capture.stage != 2 || capture.count < 5)
            return juce::Result::fail("Toque cinco notas fortes antes de concluir.");
        for (size_t stage = 0; stage < medians.size(); ++stage)
        {
            auto values = capture.samples[stage];
            std::sort(values.begin(), values.end());
            medians[stage] = values[values.size() / 2];
        }
        if (medians[1] - medians[0] < 8 || medians[2] - medians[1] < 8)
            return juce::Result::fail(juce::String::fromUTF8("As três intensidades ficaram muito próximas. Cancele e repita com toques mais distintos."));
        capture.stage = -1;
        capture.count = 0;
    }

    auto config = engine.getConfig(layer);
    config.velocityCalibrationEnabled = true;
    config.velocitySoftInput = medians[0];
    config.velocityMidInput = medians[1];
    config.velocityHardInput = medians[2];
    config.velocityCurve = 3;
    engine.setConfig(layer, config);
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::cancelNordVelocityCalibration(int layer)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    auto& capture = nordVelocityCaptures[(size_t) layer];
    const juce::SpinLock::ScopedLockType guard(capture.lock);
    capture.stage = -1;
    capture.count = 0;
}

int ClassicPlayerAudioProcessor::nordVelocityCalibrationStage(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return -1;
    const auto& capture = nordVelocityCaptures[(size_t) layer];
    const juce::SpinLock::ScopedLockType guard(capture.lock);
    return capture.stage;
}

int ClassicPlayerAudioProcessor::nordVelocityCalibrationCount(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return 0;
    const auto& capture = nordVelocityCaptures[(size_t) layer];
    const juce::SpinLock::ScopedLockType guard(capture.lock);
    return capture.count;
}

void ClassicPlayerAudioProcessor::captureNordVelocityCalibrationNote(int layer,
                                                                      int velocity) noexcept
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        || layerType(layer) != LayerType::nord) return;
    auto& capture = nordVelocityCaptures[(size_t) layer];
    if (!capture.lock.tryEnter()) return; // Never block a MIDI or audio callback.
    if (capture.stage >= 0 && capture.stage < 3 && capture.count < 5)
        capture.samples[(size_t) capture.stage][(size_t) capture.count++] = juce::jlimit(1, 127, velocity);
    capture.lock.exit();
}

bool ClassicPlayerAudioProcessor::isLayerMuted(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return false;
    if (const auto* value = parameters.getRawParameterValue("layer" + juce::String(layer + 1) + "Muted"))
        return value->load(std::memory_order_relaxed) >= 0.5f;
    return false;
}

bool ClassicPlayerAudioProcessor::isLayerOff(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return false;
    if (const auto* value = parameters.getRawParameterValue("layer" + juce::String(layer + 1) + "Off"))
        return value->load(std::memory_order_relaxed) >= 0.5f;
    return false;
}

void ClassicPlayerAudioProcessor::setLayerOff(int layer, bool off)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    if (auto* parameter = parameters.getParameter("layer" + juce::String(layer + 1) + "Off"))
        parameter->setValueNotifyingHost(off ? 1.0f : 0.0f);
}

void ClassicPlayerAudioProcessor::stopLayerSounds(int layer)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    engine.stopLayerSounds(layer);
    sampleEngine.stopLayerSounds(layer);
    nordSampleEngine.stopLayerSounds(layer);
    dx7Engine.stopLayerSounds(layer);
    analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
    nordOrganEngine.unload(layer);
    switch (layerType(layer))
    {
        case LayerType::continuousPads:
            if (continuousBanks[(size_t) layer] != nullptr) continuousBanks[(size_t) layer]->stopImmediately();
            break;
        case LayerType::drumPads:
            for (auto& pad : drumPads)
            {
                pad.trigger.store(0, std::memory_order_release);
                pad.position.store(-1, std::memory_order_release);
            }
            break;
        default: break;
    }
}

void ClassicPlayerAudioProcessor::setLayerMuted(int layer, bool muted)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    if (auto* parameter = parameters.getParameter("layer" + juce::String(layer + 1) + "Muted"))
        parameter->setValueNotifyingHost(muted ? 1.0f : 0.0f);
}

std::vector<Sf2Engine::Preset> ClassicPlayerAudioProcessor::layerPresets(int layer) const { return engine.getPresets(layer); }
int ClassicPlayerAudioProcessor::layerPresetBank(int layer) const { return engine.getSelectedBank(layer); }
int ClassicPlayerAudioProcessor::layerPresetProgram(int layer) const { return engine.getSelectedProgram(layer); }
void ClassicPlayerAudioProcessor::selectLayerPreset(int layer, int bank, int program) { engine.selectPreset(layer, bank, program); }
void ClassicPlayerAudioProcessor::sendLayerController(int layer, int controller, int value) { engine.sendController(layer, controller, value); }
float ClassicPlayerAudioProcessor::layerPeak(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return 0.0f;
    if (isLayerMuted(layer) || isLayerOff(layer)) return 0.0f;
    // Some sources publish their pre-fader voice peak. This is a post-fader
    // meter: when the layer gain is zero it must read silence immediately.
    const auto* gain = parameters.getRawParameterValue(
        "layer" + juce::String(layer + 1) + "Gain");
    if (gain == nullptr || gain->load(std::memory_order_relaxed) <= 0.0f)
        return 0.0f;
    // Only the source actually selected for this layer is audible. Taking
    // the maximum across all engines could display a stale peak from the
    // previously selected instrument after switching performances.
    switch (layerType(layer))
    {
        case LayerType::sf2: return engine.getLayerPeak(layer);
        case LayerType::nord: return sampleEngine.getLayerPeak(layer);
        case LayerType::nordSample: return nordSampleEngine.getLayerPeak(layer);
        case LayerType::nordOrgan: return nordOrganEngine.getLayerPeak(layer);
        case LayerType::dx7: return dx7Engine.getLayerPeak(layer);
        case LayerType::analog: return analogSynthEngine.getLayerPeak(layer);
        case LayerType::electricPiano: return electricPianoEngine.getLayerPeak(layer);
        case LayerType::hammond: return hammondEngine.getLayerPeak(layer);
        case LayerType::drumPads: return drumPeaks[(size_t) layer].load(std::memory_order_relaxed);
        case LayerType::continuousPads: return continuousBanks[(size_t) layer]->peak();
        case LayerType::vst: return externalPeaks[(size_t) layer].load(std::memory_order_relaxed);
    }
    return 0.0f;
}

ClassicPlayerAudioProcessor::LayerType ClassicPlayerAudioProcessor::layerType(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return LayerType::sf2;
    const auto value = layerTypes[(size_t) layer].load(std::memory_order_relaxed);
    return static_cast<LayerType>(juce::jlimit(0, 10, value));
}

void ClassicPlayerAudioProcessor::setLayerType(int layer, LayerType type)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    if (type == LayerType::vst) type = LayerType::sf2;

    const juce::ScopedLock callbackLock(getCallbackLock());
    const auto previousType = layerType(layer);
    if(previousType!=type)analogPresetIndices[(size_t)layer]=-1;
    if ((type == LayerType::hammond || type == LayerType::electricPiano) && previousType != type)
    {
        const auto id = "layer" + juce::String(layer + 1) + "ModulationEnabled";
        if (auto* parameter = parameters.getParameter(id))
        {
            const auto enabled = parameter->convertTo0to1(1.0f);
            parameter->setValueNotifyingHost(enabled);
            if (auto* raw = parameters.getRawParameterValue(id))
                raw->store(parameter->convertFrom0to1(enabled));
        }
    }
    else if ((previousType == LayerType::hammond || previousType == LayerType::electricPiano) && type != previousType)
    {
        const auto id = "layer" + juce::String(layer + 1) + "ModulationEnabled";
        if (auto* parameter = parameters.getParameter(id))
        {
            const auto disabled = parameter->convertTo0to1(0.0f);
            parameter->setValueNotifyingHost(disabled);
            if (auto* raw = parameters.getRawParameterValue(id))
                raw->store(parameter->convertFrom0to1(disabled));
        }
    }
    if(previousType == LayerType::electricPiano && previousType != type) electricPianoEngine.unload(layer);
    if(type == LayerType::electricPiano && previousType != type){
        externalInstruments[(size_t)layer].unload();engine.unloadSoundFont(layer);
        dx7Engine.unload(layer);analogSynthEngine.unload(layer);hammondEngine.unload(layer);
        electricPianoEngine.unload(layer);electricPianoLayerConfigs[(size_t)layer]={};
        savedPaths[(size_t)layer].clear();
        auto config=engine.getConfig(layer);config.velocitySensitivityOff=false;config.polyphony=64;engine.setConfig(layer,config);
        setLayerReleaseControl(layer,0.0f); // o piano elétrico começa com o release da layer em zero
    }
    if (type != LayerType::nordOrgan) nordOrganEngine.unload(layer);
    if (type != LayerType::nordSample) nordSampleEngine.unload(layer);
    if (previousType == LayerType::nordSample && type != LayerType::nordSample)
        savedPaths[(size_t) layer].clear();
    if (type != LayerType::nord)
    {
        nordLoaded[(size_t) layer].store(false, std::memory_order_release);
        sampleEngine.unload(layer);
    }
    if (type == LayerType::nord && previousType != LayerType::nord)
    {
        externalInstruments[(size_t) layer].unload();
        engine.unloadSoundFont(layer);
        dx7Engine.unload(layer);
        analogSynthEngine.unload(layer);
        hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t) layer].clear();
    }
    if (type == LayerType::nordSample && previousType != LayerType::nordSample)
    {
        externalInstruments[(size_t) layer].unload();
        engine.unloadSoundFont(layer);
        nordLoaded[(size_t) layer].store(false, std::memory_order_release);
        sampleEngine.unload(layer);
        dx7Engine.unload(layer);
        analogSynthEngine.unload(layer);
        hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t) layer].clear();
    }
    if (type == LayerType::nordOrgan && previousType != LayerType::nordOrgan)
    {
        externalInstruments[(size_t)layer].unload();
        engine.unloadSoundFont(layer);
        sampleEngine.unload(layer);
        nordSampleEngine.unload(layer);
        nordLoaded[(size_t)layer].store(false, std::memory_order_release);
        dx7Engine.unload(layer);
        analogSynthEngine.unload(layer);
        hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        nordOrganLayerConfigs[(size_t)layer] = NordOrganEngine::Config{};
        savedPaths[(size_t)layer].clear();
    }
    if(previousType!=type)continuousPads(layer).stopImmediately();
    if(type==LayerType::continuousPads && previousType!=type)
    {
        continuousPads(layer).restore({}, true);
        externalInstruments[(size_t)layer].unload();engine.unloadSoundFont(layer);
        dx7Engine.unload(layer);analogSynthEngine.unload(layer);hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t)layer].clear();
    }
    if (previousType == LayerType::hammond && type != LayerType::hammond) hammondEngine.unload(layer);
    if (type == LayerType::hammond && previousType != type)
    {
        auto config = engine.getConfig(layer);
        config.polyphony = 64;
        config.velocitySensitivityOff = true; // organ: fixed level, like the Logic Vintage B3
        engine.setConfig(layer, config);
        setLayerReleaseControl(layer, 0.0f);
        externalInstruments[(size_t)layer].unload(); engine.unloadSoundFont(layer);
        dx7Engine.unload(layer); analogSynthEngine.unload(layer); hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t)layer].clear(); hammondLayerConfigs[(size_t)layer] = HammondEngine::Config{};
        const auto prefix = "layer" + juce::String(layer + 1);
        if(auto* p = parameters.getParameter(prefix + "Reverb")) p->setValueNotifyingHost(p->convertTo0to1(18.f));
    }
    if (previousType == LayerType::analog && type != LayerType::analog)
        analogSynthEngine.unload(layer);

    // A layer has exactly one source engine. Selecting Analog replaces any
    // older SF2, DX7 or retired external source before it can be rendered.
    if (type == LayerType::analog && previousType != LayerType::analog)
    {
        auto config = engine.getConfig(layer);
        config.polyphony = AnalogSynthEngine::voicesPerLayer;
        engine.setConfig(layer, config);
        setLayerReleaseControl(layer, 0.0f);
        externalInstruments[(size_t) layer].unload();
        engine.unloadSoundFont(layer);
        dx7Engine.unload(layer);
        analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t) layer].clear();
        setAnalogSynthConfig(layer, AnalogBrowserPresets::config(0, engine.getConfig(layer)));
    }

    if (type == LayerType::drumPads && previousType != LayerType::drumPads)
    {
        externalInstruments[(size_t) layer].unload();
        engine.unloadSoundFont(layer);
        dx7Engine.unload(layer);
        analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
        savedPaths[(size_t) layer].clear();
        auto config = engine.getConfig(layer);
        config.enabled = true;
        config.midiChannel = 10;
        engine.setConfig(layer, config);
        analogLayerConfigs[(size_t) layer] = AnalogSynthEngine::Config{};
    }

    layerTypes[(size_t) layer].store(static_cast<int>(type), std::memory_order_relaxed);
}

juce::Result ClassicPlayerAudioProcessor::loadDx7(int layer, const juce::File& file)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    externalInstruments[(size_t) layer].unload();
    engine.unloadSoundFont(layer);
    analogSynthEngine.unload(layer);
    hammondEngine.unload(layer); electricPianoEngine.unload(layer);
    const auto result = dx7Engine.loadSysEx(layer, file);
    if (result.wasOk())
    {
        nordLoaded[(size_t) layer].store(false, std::memory_order_release);
        sampleEngine.unload(layer);
        nordSampleEngine.unload(layer);
        savedPaths[(size_t) layer].clear();
        layerTypes[(size_t) layer].store(static_cast<int>(LayerType::dx7), std::memory_order_relaxed);
    }
    return result;
}

void ClassicPlayerAudioProcessor::unloadDx7(int layer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        dx7Engine.unload(layer);
}

bool ClassicPlayerAudioProcessor::hasDx7(int layer) const { return dx7Engine.isLoaded(layer); }
bool ClassicPlayerAudioProcessor::hasAnalogSynth(int layer) const
{
    return juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        && layerType(layer) == LayerType::analog;
}

AnalogSynthEngine::Config ClassicPlayerAudioProcessor::analogSynthConfig(int layer) const
{
    const juce::ScopedLock lock(getCallbackLock());
    auto config = juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        ? analogLayerConfigs[(size_t) layer] : AnalogSynthEngine::Config{};
    config.routing.polyphony = AnalogSynthEngine::voicesPerLayer;
    return config;
}

void ClassicPlayerAudioProcessor::setAnalogSynthConfig(int layer,
                                                        const AnalogSynthEngine::Config& config)
{
    const juce::ScopedLock lock(getCallbackLock());
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    auto updated = config;
    updated.routing = layerConfig(layer);
    updated.routing.polyphony = AnalogSynthEngine::voicesPerLayer;
    // The compact mixer and the Analog editor share these parameters. Keep
    // the APVTS values in sync so the realtime engine cannot overwrite an
    // Analog-panel change on the next audio block.
    const auto prefix = "layer" + juce::String(layer + 1);
    if (auto* parameter = parameters.getParameter(prefix + "Cutoff"))
        parameter->setValueNotifyingHost(parameter->convertTo0to1(updated.cutoff));
    analogLayerConfigs[(size_t) layer] = updated;
    analogPresetIndices[(size_t)layer]=-1;
    if(updated.browserCompatible)for(size_t i=0;i<AnalogBrowserPresets::bank.size();++i){
        const auto factory=AnalogBrowserPresets::config(i,updated.routing);
        if(factory.oscillator1Wave==updated.oscillator1Wave && factory.oscillator2Wave==updated.oscillator2Wave
           && factory.oscillator3Wave==updated.oscillator3Wave && factory.oscillator1Level==updated.oscillator1Level
           && factory.oscillator2Level==updated.oscillator2Level && factory.oscillator3Level==updated.oscillator3Level
           && factory.oscillator1Semitones==updated.oscillator1Semitones && factory.oscillator2Semitones==updated.oscillator2Semitones
           && factory.oscillator3Semitones==updated.oscillator3Semitones && factory.cutoff==updated.cutoff
           && factory.resonance==updated.resonance && factory.lfoRateHz==updated.lfoRateHz){analogPresetIndices[(size_t)layer]=int(i);break;}}

}

void ClassicPlayerAudioProcessor::resetAnalogSynthVoices(int layer)
{
    const juce::ScopedLock lock(getCallbackLock());
    if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        analogSynthEngine.unload(layer);
}
juce::String ClassicPlayerAudioProcessor::dx7PatchName(int layer) const { return dx7Engine.patchName(layer); }
juce::String ClassicPlayerAudioProcessor::dx7PatchName(int layer, int patch) const { return dx7Engine.patchName(layer, patch); }
int ClassicPlayerAudioProcessor::dx7PatchCount(int layer) const { return dx7Engine.patchCount(layer); }
int ClassicPlayerAudioProcessor::dx7SelectedPatch(int layer) const { return dx7Engine.selectedPatch(layer); }
bool ClassicPlayerAudioProcessor::selectDx7Patch(int layer, int patch) { return dx7Engine.selectPatch(layer, patch); }
void ClassicPlayerAudioProcessor::ensurePadStripLoaded()
{
    // The bank objects live as long as the processor (layer compaction only swaps the pointers), so
    // raw pointers taken here stay valid for the job.
    std::vector<ContinuousPadBank*> banks { &padStripBank };
    for (auto& bank : continuousBanks) banks.push_back(bank.get());
    padStripPool.addJob([this, banks]
    {
        const auto startMs = juce::Time::getMillisecondCounterHiRes();
        int pending = 0;
        // Several decodes at once: a bank can hold 12 pads of up to minutes each.
        juce::ThreadPool decoders(juce::jlimit(1, 4, juce::SystemStats::getNumCpus() - 1));
        for (auto* bank : banks)
            for (int i = 0; i < ContinuousPadBank::count; ++i)
            {
                const auto path = bank->path(i);
                if (bank == banks.front() && path.isEmpty())
                    decoders.addJob([bank, i] { bank->loadFactoryPad(i); }); // the strip always offers its factory pads
                else if (path.startsWith("@factory-pad:") && !bank->hasAudio(i))
                    decoders.addJob([bank, i] { bank->loadFactoryPad(i); });
                else if (path.isNotEmpty() && !bank->hasAudio(i))
                    decoders.addJob([bank, i] { bank->loadPendingUserPad(i); });
                else continue;
                ++pending;
            }
        while (decoders.getNumJobs() > 0) juce::Thread::sleep(20); // wait for every queued and running decode
        if (pending > 0)
            programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(
                "    pads em segundo plano: " + juce::String(pending) + " arquivo(s) prontos em "
                + juce::String(juce::Time::getMillisecondCounterHiRes() - startMs, 0) + " ms\n");
    });
}
bool ClassicPlayerAudioProcessor::dx7PatchRaw(int layer, std::array<uint8_t, 156>& out) const { return dx7Engine.patchRaw(layer, out); }
bool ClassicPlayerAudioProcessor::setDx7PatchRaw(int layer, const std::array<uint8_t, 156>& raw) { return dx7Engine.setPatchRaw(layer, raw); }
juce::String ClassicPlayerAudioProcessor::dx7Path(int layer) const { return dx7Engine.path(layer); }

juce::Result ClassicPlayerAudioProcessor::importDx7Bank(const juce::File& source,
                                                         juce::File& importedFile) const
{
    if (!source.existsAsFile() || source.getFileExtension().toLowerCase() != ".syx")
        return juce::Result::fail("Selecione um banco DX7 SysEx valido.");

    auto folder = programStorageDirectory().getChildFile("DX7 Banks");
    if (const auto result = folder.createDirectory(); result.failed()) return result;

    auto destination = folder.getChildFile(source.getFileName());
    if (destination.existsAsFile())
    {
        if (source.hasIdenticalContentTo(destination))
        {
            importedFile = destination;
            return juce::Result::ok();
        }
        destination = folder.getNonexistentChildFile(source.getFileNameWithoutExtension(), ".syx", true);
    }
    if (!source.copyFileTo(destination))
        return juce::Result::fail("Nao foi possivel copiar o banco DX7 para a biblioteca.");
    importedFile = destination;
    return juce::Result::ok();
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::libraryDx7Banks() const
{
    juce::Array<juce::File> result;
    const auto folder = programStorageDirectory().getChildFile("DX7 Banks");
    folder.findChildFiles(result, juce::File::findFiles, false, "*.syx;*.SYX");
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Result ClassicPlayerAudioProcessor::deleteLibraryDx7Bank(const juce::File& file)
{
    const auto root = programStorageDirectory().getChildFile("DX7 Banks");
    if (!file.existsAsFile() || file.getFileExtension().toLowerCase() != ".syx" || !file.isAChildOf(root))
        return juce::Result::fail("Selecione um banco DX7 valido da biblioteca.");

    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
        if (dx7Path(layer) == file.getFullPathName()) unloadDx7(layer);
    return file.deleteFile() ? juce::Result::ok()
                             : juce::Result::fail("Nao foi possivel excluir o banco DX7.");
}

bool ClassicPlayerAudioProcessor::addLayer(LayerType type)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    if (type == LayerType::vst) type = LayerType::sf2;
    auto count = activeLayers.load(std::memory_order_relaxed);
    while (count < Sf2Engine::layerCount)
    {
        if (activeLayers.compare_exchange_weak(count, count + 1, std::memory_order_relaxed))
        {
            // Inactive slots may still contain routing from an older program
            // or a removed layer. New layers never inherit that state.
            externalInstruments[(size_t) count].unload();
            engine.unloadSoundFont(count);
            nordLoaded[(size_t) count].store(false);
            sampleEngine.unload(count);
            nordSampleEngine.unload(count);
            dx7Engine.unload(count);
            analogSynthEngine.unload(count);
            hammondEngine.unload(count); electricPianoEngine.unload(count);
            analogPresetIndices[(size_t)count]=-1;
            analogLayerConfigs[(size_t) count] = AnalogSynthEngine::Config{};
            hammondLayerConfigs[(size_t) count] = HammondEngine::Config{};
            electricPianoLayerConfigs[(size_t) count] = {};
            nordOrganLayerConfigs[(size_t) count] = NordOrganEngine::Config{};
            continuousPads(count).restore({});
            savedPaths[(size_t) count].clear();
            savedSf2Banks[(size_t) count] = 0;
            savedSf2Programs[(size_t) count] = 0;
            setLayerMidiDevice(count, {});
            {
                const juce::ScopedLock midiLock(midiRoutingLock);
                routedMidiCollectors[(size_t) count].reset(currentSampleRate);
                routedMidiBuffers[(size_t) count].clear();
            }
            resetMidiLearn(count);
            const auto prefix = "layer" + juce::String(count + 1);
            for (auto* parameter : getParameters())
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter))
                    if (ranged->paramID.startsWith(prefix)
                        && ranged->paramID.length() > prefix.length()
                        && !juce::CharacterFunctions::isDigit(ranged->paramID[prefix.length()]))
                    {
                        ranged->setValueNotifyingHost(ranged->getDefaultValue());
                        if (auto* raw = parameters.getRawParameterValue(ranged->paramID))
                            raw->store(ranged->convertFrom0to1(ranged->getDefaultValue()));
                    }
            for (const auto* key : { "layerOutline", "layerChannelColour" })
                parameters.state.setProperty(juce::String(key) + juce::String(count + 1), juce::String{}, nullptr);
            layerTypes[(size_t) count].store(static_cast<int>(LayerType::sf2));
            Sf2Engine::LayerConfig config;
            config.enabled = true;
            config.midiChannel = type == LayerType::drumPads ? 10 : 0;
            engine.setConfig(count, config);
            setLayerType(count, type);
            return true;
        }
    }
    return false;
}

int ClassicPlayerAudioProcessor::visualLayerAt(int position) const
{
    if (!juce::isPositiveAndBelow(position, Sf2Engine::layerCount)) return -1;
    return visualLayerOrder[(size_t) position].load(std::memory_order_relaxed);
}

bool ClassicPlayerAudioProcessor::moveLayerVisually(int sourceLayer, int targetLayer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    const auto count = activeLayerCount();
    if (!juce::isPositiveAndBelow(sourceLayer, count)
        || !juce::isPositiveAndBelow(targetLayer, count) || sourceLayer == targetLayer)
        return false;
    int sourcePosition = -1, targetPosition = -1;
    for (int position = 0; position < count; ++position)
    {
        const auto layer = visualLayerAt(position);
        if (layer == sourceLayer) sourcePosition = position;
        if (layer == targetLayer) targetPosition = position;
    }
    if (sourcePosition < 0 || targetPosition < 0) return false;
    if (sourcePosition < targetPosition)
        for (int position = sourcePosition; position < targetPosition; ++position)
            visualLayerOrder[(size_t) position].store(visualLayerAt(position + 1), std::memory_order_relaxed);
    else
        for (int position = sourcePosition; position > targetPosition; --position)
            visualLayerOrder[(size_t) position].store(visualLayerAt(position - 1), std::memory_order_relaxed);
    visualLayerOrder[(size_t) targetPosition].store(sourceLayer, std::memory_order_relaxed);
    return true;
}

bool ClassicPlayerAudioProcessor::removeLayer(int layer)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    // Index zero is a valid, removable layer, including when it is the only
    // remaining channel. An empty performance can be populated again with + Layer.
    if (layer < 0 || layer >= Sf2Engine::layerCount) return false;
    const auto count = activeLayers.load(std::memory_order_relaxed);
    if (layer >= count || count <= 0) return false;
    activeSplitLearn.store(-1);
    pendingSplitNote.store(-1);
    for(auto& pending:pendingTimbreSteps)pending.store(0);
    for(auto& pressed:timbreCCPressed)for(auto& direction:pressed)direction.store(false);
    const auto last = count - 1;
    // The internal slots below are compacted after removal. Apply the same
    // index shift to the independent visual order and keep inactive slots last.
    std::array<int, Sf2Engine::layerCount> previousVisualOrder {};
    for (int position = 0; position < Sf2Engine::layerCount; ++position)
        previousVisualOrder[(size_t) position] = visualLayerAt(position);
    int visualPosition = 0;
    for (int position = 0; position < count; ++position)
    {
        const auto oldLayer = previousVisualOrder[(size_t) position];
        if (oldLayer != layer)
            visualLayerOrder[(size_t) visualPosition++].store(
                oldLayer > layer ? oldLayer - 1 : oldLayer, std::memory_order_relaxed);
    }
    for (int position = visualPosition; position < Sf2Engine::layerCount; ++position)
        visualLayerOrder[(size_t) position].store(position, std::memory_order_relaxed);
    static constexpr std::array<const char*, 36> parameterSuffixes {
        "Gain", "Pan", "PreGainDb", "Muted", "Off", "Attack", "Decay", "SustainLevel", "Release", "Cutoff", "EqLow", "EqMid", "EqHigh",
        "EqLowFrequency", "EqMidFrequency", "EqHighFrequency", "EqLowQ", "EqMidQ", "EqHighQ",
        "Reverb", "ReverbSize", "ReverbDamping",
        "ReverbWidth", "ReverbPreset", "Comp", "CompThreshold", "CompRatio", "CompAttack",
        "CompRelease", "CompMakeup", "Dx7Chorus", "ModulationEnabled", "PitchBendEnabled",
        "Sf2Chorus", "Sf2ChorusRate", "Sf2ChorusDepth"
    };

    // Preserve the visual and audio order. The previous implementation moved
    // the final layer into the removed slot, which made a newly added DX7
    // appear to have replaced (or been deleted instead of) an earlier SF2.
    for (int destination = layer; destination < last; ++destination)
    {
        const auto source = destination + 1;
        for (const auto* key : { "layerOutline", "layerChannelColour" })
            parameters.state.setProperty(juce::String(key) + juce::String(destination + 1),
                parameters.state.getProperty(juce::String(key) + juce::String(source + 1), juce::String{}), nullptr);
        std::swap(continuousBanks[(size_t)destination],continuousBanks[(size_t)source]);
        const auto sourceType = layerType(source);
        const auto sourcePath = engine.getSoundFontPath(source);
        const auto sourceNordPath = nordLoaded[(size_t) source].load(std::memory_order_acquire)
            ? sampleEngine.path(source) : juce::String{};
        const auto sourceNordSamplePath = sourceType == LayerType::nordSample
            ? nordSampleEngine.path(source) : juce::String{};
        const auto sourceBank = engine.getSelectedBank(source);
        const auto sourceProgram = engine.getSelectedProgram(source);
        const auto sourceDx7Path = dx7Engine.path(source);
        const auto sourceDx7Patch = dx7Engine.selectedPatch(source);
        const auto sourceConfig = engine.getConfig(source);
        const auto sourceAnalogConfig = analogLayerConfigs[(size_t) source];
        const auto sourceHammondConfig = hammondLayerConfigs[(size_t)source];
        const auto sourceAnalogPreset=analogPresetIndices[(size_t)source];
        const auto sourcePianoConfig = electricPianoLayerConfigs[(size_t)source];
        const auto sourceNordOrganConfig = nordOrganLayerConfigs[(size_t)source];
        const auto sourceSavedPath = savedPaths[(size_t) source];
        const auto sourceMidiDevice = layerMidiDeviceIds[(size_t) source];
        const auto movedPiano = sourceType == LayerType::nord ? sampleEngine.loadedInstrument(source)
                                                                : std::shared_ptr<NordPianoDecoder::Instrument>{};
        const auto movedNordSample = sourceType == LayerType::nordSample ? nordSampleEngine.loadedInstrument(source)
                                                                          : std::shared_ptr<NordSampleDecoder::Instrument>{};

        externalInstruments[(size_t) destination].unload();
        engine.unloadSoundFont(destination);
        nordLoaded[(size_t) destination].store(false, std::memory_order_release);
        sampleEngine.unload(destination);
        nordSampleEngine.unload(destination);
        dx7Engine.unload(destination);
        analogSynthEngine.unload(destination);
        hammondEngine.unload(destination); electricPianoEngine.unload(destination);
        nordOrganEngine.unload(destination);

        // Compacting layers must not read the instruments again: hand the already decoded / loaded ones over.
        if (sourceType == LayerType::sf2 && sourcePath.isNotEmpty())
        {
            if (engine.moveSoundFont(source, destination)
                || engine.loadSoundFont(destination, juce::File(sourcePath)).wasOk())
                engine.selectPreset(destination, sourceBank, sourceProgram);
        }
        else if (sourceType == LayerType::nord && sourceNordPath.isNotEmpty())
        {
            if (sampleEngine.loadSample(destination, juce::File(sourceNordPath), movedPiano).wasOk())
                nordLoaded[(size_t) destination].store(true, std::memory_order_release);
        }
        else if (sourceType == LayerType::nordSample && sourceNordSamplePath.isNotEmpty())
            nordSampleEngine.loadSample(destination, juce::File(sourceNordSamplePath), movedNordSample);
        else if (sourceType == LayerType::dx7 && sourceDx7Path.isNotEmpty())
        {
            if (dx7Engine.loadSysEx(destination, juce::File(sourceDx7Path)).wasOk())
            {
                for (int patch = 0; patch < Dx7Engine::maxPatches; ++patch)
                {
                    const auto hex = dx7Engine.editedPatchHex(source, patch);
                    if (hex.isNotEmpty()) dx7Engine.applyEditedPatchHex(destination, patch, hex);
                }
                dx7Engine.selectPatch(destination, sourceDx7Patch);
            }
        }
        // External VST/AU hosting is retired. Older sessions containing one
        // are shifted as an empty SF2 layer rather than loading third-party code.
        const auto restoredType = sourceType == LayerType::vst ? LayerType::sf2 : sourceType;

        engine.setConfig(destination, sourceConfig);
        auto movedAnalogConfig = restoredType == LayerType::analog
            ? sourceAnalogConfig : AnalogSynthEngine::Config{};
        movedAnalogConfig.routing = sourceConfig;
        analogLayerConfigs[(size_t) destination] = movedAnalogConfig;
        hammondLayerConfigs[(size_t)destination] = restoredType == LayerType::hammond ? sourceHammondConfig : HammondEngine::Config{};
        hammondLayerConfigs[(size_t)destination].routing = sourceConfig;
        hammondLayerConfigs[(size_t)destination].learning = -1;
        analogPresetIndices[(size_t)destination]=sourceAnalogPreset;
        electricPianoLayerConfigs[(size_t)destination] = sourcePianoConfig;
        electricPianoLayerConfigs[(size_t)destination].learning = -1;
        nordOrganLayerConfigs[(size_t)destination] = restoredType == LayerType::nordOrgan
            ? sourceNordOrganConfig : NordOrganEngine::Config{};
        nordOrganLayerConfigs[(size_t)destination].routing = sourceConfig;
        savedPaths[(size_t) destination] = (restoredType == LayerType::sf2 || restoredType == LayerType::nord
                                             || restoredType == LayerType::nordSample)
            ? sourceSavedPath : juce::String{};
        savedSf2Banks[(size_t) destination] = sourceBank;
        savedSf2Programs[(size_t) destination] = sourceProgram;
        layerMidiDeviceIds[(size_t) destination] = sourceMidiDevice;
        layerTypes[(size_t) destination].store(static_cast<int>(restoredType), std::memory_order_relaxed);

        for (int target = 0; target < learnTargetCount; ++target)
        {
            learnedCCs[(size_t) destination][(size_t) target].store(
                learnedCCs[(size_t) source][(size_t) target].load(std::memory_order_relaxed),
                std::memory_order_relaxed);
            learnedChannels[(size_t) destination][(size_t) target].store(
                learnedChannels[(size_t) source][(size_t) target].load(std::memory_order_relaxed),
                std::memory_order_relaxed);
            pendingCCValues[(size_t) destination][(size_t) target].store(-1.0f,
                                                                            std::memory_order_relaxed);
            realtimeCCValues[(size_t) destination][(size_t) target].store(-1.0f,
                                                                            std::memory_order_relaxed);
        }
        learnedMuteCCPressed[(size_t) destination].store(false, std::memory_order_relaxed);
        pendingLayerMuteToggles[(size_t) destination].store(0, std::memory_order_relaxed);
        learnedMuteCCModes[(size_t) destination].store(
            learnedMuteCCModes[(size_t) source].load(std::memory_order_relaxed),
            std::memory_order_relaxed);
        learnedMuteHighTimes[(size_t) destination].store(0, std::memory_order_relaxed);
        pendingLayerMuteStates[(size_t) destination].store(-1, std::memory_order_relaxed);

        const auto destinationPrefix = "layer" + juce::String(destination + 1);
        const auto sourcePrefix = "layer" + juce::String(source + 1);
        for (const auto* suffix : parameterSuffixes)
            if (auto* destinationParameter = parameters.getParameter(destinationPrefix + suffix))
                if (auto* sourceParameter = parameters.getParameter(sourcePrefix + suffix))
                    destinationParameter->setValueNotifyingHost(sourceParameter->getValue());
    }

    externalInstruments[(size_t) last].unload();
    engine.unloadSoundFont(last);
    nordLoaded[(size_t) last].store(false, std::memory_order_release);
    sampleEngine.unload(last);
    nordSampleEngine.unload(last);
    dx7Engine.unload(last);
    analogSynthEngine.unload(last);
    hammondEngine.unload(last); electricPianoEngine.unload(last);
    nordOrganEngine.unload(last);
    auto disabled = engine.getConfig(last);
    disabled.enabled = false;disabled.pan=0;disabled.outputBus=0;disabled.mixDestination=nullptr;
    engine.setConfig(last, disabled);
    savedPaths[(size_t) last].clear();
    savedSf2Banks[(size_t) last] = 0;
    savedSf2Programs[(size_t) last] = 0;
    analogLayerConfigs[(size_t) last] = AnalogSynthEngine::Config{};
    hammondLayerConfigs[(size_t)last] = HammondEngine::Config{};
    electricPianoLayerConfigs[(size_t)last] = {};
    nordOrganLayerConfigs[(size_t)last] = NordOrganEngine::Config{};
    layerMidiDeviceIds[(size_t) last].clear();
    layerTypes[(size_t) last].store(static_cast<int>(LayerType::sf2), std::memory_order_relaxed);
    continuousPads(last).restore({});
    for (int target = 0; target < learnTargetCount; ++target)
    {
        learnedCCs[(size_t) last][(size_t) target].store(-1, std::memory_order_relaxed);
        learnedChannels[(size_t) last][(size_t) target].store(-1, std::memory_order_relaxed);
        pendingCCValues[(size_t) last][(size_t) target].store(-1.0f, std::memory_order_relaxed);
        realtimeCCValues[(size_t) last][(size_t) target].store(-1.0f, std::memory_order_relaxed);
    }
    learnedMuteCCPressed[(size_t) last].store(false, std::memory_order_relaxed);
    pendingLayerMuteToggles[(size_t) last].store(0, std::memory_order_relaxed);
    learnedMuteCCModes[(size_t) last].store(-1, std::memory_order_relaxed);
    learnedMuteHighTimes[(size_t) last].store(0, std::memory_order_relaxed);
    pendingLayerMuteStates[(size_t) last].store(-1, std::memory_order_relaxed);
    const auto lastPrefix = "layer" + juce::String(last + 1);
    parameters.state.setProperty("layerOutline" + juce::String(last + 1), juce::String{}, nullptr);
    parameters.state.setProperty("layerChannelColour" + juce::String(last + 1), juce::String{}, nullptr);
    for (const auto* suffix : parameterSuffixes)
        if (auto* parameter = parameters.getParameter(lastPrefix + suffix))
            parameter->setValueNotifyingHost(parameter->getDefaultValue());

    activeLayers.store(last, std::memory_order_relaxed);
    return true;
}

void ClassicPlayerAudioProcessor::buildGenericMidiTables()
{
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter))
        {
            genericMidiIndex[ranged->paramID] = (int) genericMidiParams.size();
            genericMidiParams.push_back(ranged);
        }
    const auto count = genericMidiParams.size();
    genericMidiCC.reset(new std::atomic<int>[count]);
    genericMidiChannel.reset(new std::atomic<int>[count]);
    genericMidiDirty.reset(new std::atomic<bool>[count]);
    for (size_t i = 0; i < count; ++i)
    {
        genericMidiCC[i].store(-1);
        genericMidiChannel[i].store(-1);
        genericMidiDirty[i].store(false);
    }
}

void ClassicPlayerAudioProcessor::beginParameterMidiLearn(const juce::String& parameterId)
{
    const auto found = genericMidiIndex.find(parameterId);
    if (found == genericMidiIndex.end()) return;
    activeMasterEqLearn.store(-1);
    masterLearning.store(false);
    panicLearning.store(false);
    activeMidiLearn.store(-1, std::memory_order_relaxed);
    genericMidiLearnIndex.store(genericMidiLearnIndex.load() == found->second ? -1 : found->second);
}

void ClassicPlayerAudioProcessor::clearParameterMidiLearn(const juce::String& parameterId)
{
    const auto found = genericMidiIndex.find(parameterId);
    if (found == genericMidiIndex.end()) return;
    genericMidiCC[(size_t) found->second].store(-1);
    genericMidiChannel[(size_t) found->second].store(-1);
    auto active = found->second;
    genericMidiLearnIndex.compare_exchange_strong(active, -1);
}

bool ClassicPlayerAudioProcessor::isParameterMidiLearning(const juce::String& parameterId) const
{
    const auto found = genericMidiIndex.find(parameterId);
    return found != genericMidiIndex.end() && genericMidiLearnIndex.load() == found->second;
}

int ClassicPlayerAudioProcessor::parameterMidiCC(const juce::String& parameterId) const
{
    const auto found = genericMidiIndex.find(parameterId);
    return found == genericMidiIndex.end() ? -1 : genericMidiCC[(size_t) found->second].load();
}

int ClassicPlayerAudioProcessor::parameterMidiChannel(const juce::String& parameterId) const
{
    const auto found = genericMidiIndex.find(parameterId);
    return found == genericMidiIndex.end() ? -1 : genericMidiChannel[(size_t) found->second].load();
}

void ClassicPlayerAudioProcessor::processGenericMidi(int cc, int channel, int value)
{
    const auto count = genericMidiParams.size();
    const auto normalised = juce::jlimit(0.0f, 1.0f, (float) value / 127.0f);
    for (size_t i = 0; i < count; ++i)
    {
        if (genericMidiCC[i].load(std::memory_order_relaxed) != cc) continue;
        const auto learnedChannel = genericMidiChannel[i].load(std::memory_order_relaxed);
        if (learnedChannel >= 0 && learnedChannel != channel) continue;
        auto* parameter = genericMidiParams[i];
        parameter->setValue(normalised);
        if (auto* raw = parameters.getRawParameterValue(parameter->paramID))
            raw->store(parameter->convertFrom0to1(normalised), std::memory_order_release);
        genericMidiDirty[i].store(true, std::memory_order_release);
        genericMidiAnyDirty.store(true, std::memory_order_release);
    }
}

bool ClassicPlayerAudioProcessor::applyUiMidiTarget(const juce::String& key, float n)
{
    n = juce::jlimit(0.0f, 1.0f, n);
    const auto parts = juce::StringArray::fromTokens(key, ":", "");
    // pk:<kind>:<layer or index>[:<field>]
    if (parts.size() < 3 || parts[0] != "pk") return false;
    const auto kind = parts[1];
    const auto number = parts[2].getIntValue();
    const auto lerp = [n](float lo, float hi) { return lo + n * (hi - lo); };
    if (kind == "transpose")
    {
        if (parts[2] == "up" || parts[2] == "down")
        {
            // A controller button: one step per press (rising edge), nothing on release.
            const auto index = parts[2] == "up" ? 0u : 1u;
            const auto pressed = n >= 0.5f;
            const auto wasPressed = transposeButtonHeld[index].exchange(pressed);
            if (pressed && !wasPressed)
                setGlobalTransposeSemitones(globalTransposeSemitones() + (index == 0u ? 1 : -1));
            return true;
        }
        setGlobalTransposeSemitones(juce::roundToInt(-12.0f + 24.0f * n));
        return true;
    }
    if (kind == "strip")
    {
        // Keys are "pk:strip:vol" / "pk:strip:cut" (three parts); accept a trailing index too.
        const auto field = parts[2];
        if (field == "vol") setPadStripVolume(n * 100.0f);
        else if (field == "cut") setPadStripCutoff(n * 100.0f);
        else return false;
        return true;
    }
    if (kind == "pad")
    {
        if (!juce::isPositiveAndBelow(number, 12)) return false;
        setDrumPadVolume(number, n);
        return true;
    }
    if (!juce::isPositiveAndBelow(number, Sf2Engine::layerCount)) return false;
    if (kind == "hpf" || kind == "lpf")
    {
        auto config = layerConfig(number);
        if (kind == "hpf") config.highPassHz = lerp(20.0f, 250.0f);
        else config.lowPassHz = lerp(2000.0f, 20000.0f);
        setLayerConfig(number, config);
        return true;
    }
    if (kind == "nfx" && parts.size() >= 4)
    {
        auto config = layerConfig(number);
        auto& f = config.nordFx;
        const auto field = parts[3];
        if (field == "tremoloRate") f.tremoloRate = lerp(0.2f, 12.0f);
        else if (field == "tremoloMix") f.tremoloMix = lerp(0.0f, 100.0f);
        else if (field == "delayBpm") f.delayBpm = lerp(40.0f, 240.0f);
        else if (field == "delayFeedback") f.delayFeedback = lerp(0.0f, 80.0f);
        else if (field == "delayMix") f.delayMix = lerp(0.0f, 100.0f);
        else if (field == "flangerRate") f.flangerRate = lerp(0.05f, 5.0f);
        else if (field == "flangerMix") f.flangerMix = lerp(0.0f, 100.0f);
        else if (field == "chorusRate") f.chorusRate = lerp(0.05f, 5.0f);
        else if (field == "chorusMix") f.chorusMix = lerp(0.0f, 100.0f);
        else return false;
        setLayerConfig(number, config);
        return true;
    }
    if (kind == "vel" && parts.size() >= 4)
    {
        auto config = layerConfig(number);
        const auto field = parts[3];
        if (field == "floor") config.pianoTimbreFloor = juce::roundToInt(lerp(1.0f, 127.0f));
        else
        {
            if (field == "min") config.velocityOutputMin = juce::jlimit(1, 127, juce::roundToInt(lerp(1.0f, 127.0f)));
            else if (field == "max") config.velocityOutputMax = juce::jlimit(1, 127, juce::roundToInt(lerp(1.0f, 127.0f)));
            else if (field == "slope") config.velocitySlope = lerp(-100.0f, 100.0f);
            else return false;
            config.velocityOutputMax = juce::jmax(config.velocityOutputMin, config.velocityOutputMax);
            config.velocityEditorMode = 0;
            config.velocityTable = shapedVelocityTable(config.velocityOutputMin, config.velocityOutputMax,
                                                       config.velocitySlope);
            config.velocityCurve = 4;
        }
        setLayerConfig(number, config);
        return true;
    }
    if (kind == "ana" && parts.size() >= 4)
    {
        auto c = analogSynthConfig(number);
        switch (parts[3].getIntValue())
        {
            case 0: c.oscillator1Level = n; break;
            case 1: c.oscillator2Level = n; break;
            case 2: c.oscillator3Level = n; break;
            case 3: c.oscillator2Semitones = std::round(lerp(-24.0f, 24.0f)); break;
            case 4: c.oscillator3Semitones = std::round(lerp(-24.0f, 24.0f)); break;
            case 5: c.noiseLevel = n; break;
            case 6: c.cutoff = lerp(0.0f, 100.0f); break;
            case 7: c.resonance = n; break;
            case 8: c.filterEnvelopeAmount = n; break;
            case 9: c.ampAttackMs = std::round(lerp(1.0f, 2000.0f)); break;
            case 10: c.ampDecayMs = std::round(lerp(1.0f, 5000.0f)); break;
            case 11: c.ampSustain = n; break;
            case 12: c.ampReleaseMs = std::round(lerp(0.0f, 5000.0f)); break;
            case 13: c.lfoRateHz = lerp(0.05f, 20.0f); break;
            case 14: c.lfoToPitch = lerp(0.0f, 12.0f); break;
            case 15: c.lfoToFilter = lerp(0.0f, 100.0f); break;
            case 16: c.mixerDrive = n; break;
            case 17: c.filterKeyboardTracking = n; break;
            case 18: c.modWheelToFilter = n; break;
            case 19: c.oscillator1Semitones = std::round(lerp(-24.0f, 24.0f)); break;
            case 20: c.glideMs = std::round(lerp(0.0f, 2000.0f)); break;
            case 21: c.filterAttackMs = std::round(lerp(1.0f, 2000.0f)); break;
            case 22: c.filterDecayMs = std::round(lerp(1.0f, 5000.0f)); break;
            case 23: c.filterSustain = n; break;
            default: return false;
        }
        setAnalogSynthConfig(number, c);
        return true;
    }
    if (kind == "ham" && parts.size() >= 4)
    {
        auto c = hammondConfig(number);
        const auto field = parts[3];
        if (field.startsWith("bar"))
        {
            const auto bar = field.substring(3).getIntValue();
            if (!juce::isPositiveAndBelow(bar, 9)) return false;
            const auto value = juce::roundToInt(n * 8.0f);
            if (c.bars[(size_t) bar] == value) return true;
            c.bars[(size_t) bar] = value;
            c.preset = -1;
        }
        else if (field == "click") { c.click = n; c.preset = -1; }
        else if (field == "leakage") { c.leakage = n; c.preset = -1; }
        else if (field == "drive") { c.drive = n; c.preset = -1; }
        else if (field == "level") c.level = n;
        else return false;
        setHammondConfig(number, c);
        return true;
    }
    return false;
}

void ClassicPlayerAudioProcessor::drainHeadlessUiMidi()
{
    if (uiEditorDraining.load()) return;
    if (headlessMapRevision != uiMidiRevision.load())
    {
        headlessMapRevision = uiMidiRevision.load();
        headlessMidiMap.clear();
        for (const auto& entry : juce::StringArray::fromTokens(uiMidiMapString(), ";", ""))
        {
            const auto eq = entry.lastIndexOfChar('=');
            const auto colon = entry.lastIndexOfChar(':');
            if (eq <= 0 || colon <= eq || !entry.startsWith("pk:")) continue;
            headlessMidiMap.push_back({ entry.substring(0, eq), entry.substring(eq + 1, colon).getIntValue(),
                                        entry.substring(colon + 1).getIntValue() });
        }
    }
    int cc, channel, value;
    while (popRawCC(cc, channel, value))
        for (const auto& entry : headlessMidiMap)
            if (entry.cc == cc && (entry.channel <= 0 || entry.channel == channel))
                applyUiMidiTarget(entry.key, (float) value / 127.0f);
}

juce::StringArray ClassicPlayerAudioProcessor::describeMappedCC(int cc, int channel) const
{
    juce::StringArray result;
    bool onLayer = false;
    for (int layer = 0; layer < activeLayerCount(); ++layer)
        for (int target = 0; target < learnTargetCount; ++target)
        {
            if (learnedCCs[(size_t) layer][(size_t) target].load(std::memory_order_relaxed) != cc) continue;
            const auto assigned = learnedChannels[(size_t) layer][(size_t) target].load(std::memory_order_relaxed);
            if (assigned >= 0 && assigned != channel) continue;
            result.add("layer:" + juce::String(layer) + ":" + juce::String(target));
            onLayer = true;
        }
    const auto matches = [&](int mappedCC, int mappedChannel) { return mappedCC == cc && (mappedChannel <= 0 || mappedChannel == channel); };
    if (!onLayer && matches(masterCC.load(), masterCCChannel.load())) result.add("master");
    if (matches(panicCC.load(), panicCCChannel.load())) result.add("panic");
    for (int band = 0; band < 3; ++band)
        if (matches(masterEqCC[(size_t) band].load(), masterEqCCChannel[(size_t) band].load())) result.add("eq:" + juce::String(band));
    if (genericMidiCC != nullptr)
        for (size_t i = 0; i < genericMidiParams.size(); ++i)
            if (matches(genericMidiCC[i].load(std::memory_order_relaxed), genericMidiChannel[i].load(std::memory_order_relaxed)))
                result.add("param:" + genericMidiParams[i]->getName(64));
    return result;
}

bool ClassicPlayerAudioProcessor::popRawCC(int& cc, int& channel, int& value)
{
    const juce::SpinLock::ScopedLockType lock(rawCCLock);
    if (rawCCRead == rawCCWrite) return false;
    const auto packed = rawCCRing[(size_t) rawCCRead];
    rawCCRead = (rawCCRead + 1) % (int) rawCCRing.size();
    cc = (int) (packed >> 16) & 0xff;
    channel = (int) (packed >> 8) & 0xff;
    value = (int) packed & 0xff;
    return true;
}

juce::String ClassicPlayerAudioProcessor::uiMidiMapString() const
{
    const juce::ScopedLock lock(uiMidiMapLock);
    return uiMidiMapText;
}

void ClassicPlayerAudioProcessor::midiDiagnostic(const juce::String& text)
{
    static std::atomic<int> lines { 0 };
    if (lines.fetch_add(1) > 200) return;
    programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(
        "    midi | " + text + "\n");
}

juce::String ClassicPlayerAudioProcessor::stripUiMidiEntries(const juce::String& text, bool wanted)
{
    juce::String result;
    for (const auto& entry : juce::StringArray::fromTokens(text, ";", ""))
        if (entry.isNotEmpty() && (entry.startsWith("pk:strip:") || entry.startsWith("pk:transpose:")) == wanted)
            result << entry << ";";
    return result;
}

// A program restores its own CC maps, but the pad strip knobs belong to the strip, which is global in the
// standalone: their maps are kept (and saved with PadStrip.xml) and win over what the program carried.
void ClassicPlayerAudioProcessor::applyProgramUiMidiMap(const juce::String& text)
{
    const auto globalStrip = wrapperType == wrapperType_Standalone || applyingProgramState;
    if (!globalStrip) { setUiMidiMapString(text); return; }
    if (padStripUiMidiText.isEmpty()) padStripUiMidiText = stripUiMidiEntries(text, true); // seed from the program
    setUiMidiMapString(stripUiMidiEntries(text, false) + padStripUiMidiText);
}

void ClassicPlayerAudioProcessor::setUiMidiMapString(const juce::String& text)
{
    if (const auto strip = stripUiMidiEntries(text, true); strip != padStripUiMidiText)
    {
        padStripUiMidiText = strip;
        if (wrapperType == wrapperType_Standalone && padStripSettingsLoaded) savePadStripSettings();
    }
    midiDiagnostic("mapa dos controles da interface: " + (text.isEmpty() ? juce::String("(vazio)") : text));
    {
        const juce::ScopedLock lock(uiMidiMapLock);
        uiMidiMapText = text;
    }
    uiMidiWanted.store(text.isNotEmpty());
    {
        bool uses7 = false, uses11 = false;
        for (const auto& entry : juce::StringArray::fromTokens(text, ";", ""))
        {
            const auto eq = entry.lastIndexOfChar('=');
            const auto colon = entry.lastIndexOfChar(':');
            if (eq <= 0 || colon <= eq) continue;
            const auto cc = entry.substring(eq + 1, colon).getIntValue();
            uses7 = uses7 || cc == 7;
            uses11 = uses11 || cc == 11;
        }
        uiMidiMapsCC7.store(uses7);
        uiMidiMapsCC11.store(uses11);
    }
    uiMidiRevision.fetch_add(1);
}

void ClassicPlayerAudioProcessor::flushParameterMidiUpdates()
{
    if (!genericMidiAnyDirty.exchange(false, std::memory_order_acq_rel)) return;
    for (size_t i = 0; i < genericMidiParams.size(); ++i)
        if (genericMidiDirty[i].exchange(false, std::memory_order_acq_rel))
            genericMidiParams[i]->setValueNotifyingHost(genericMidiParams[i]->getValue());
}

void ClassicPlayerAudioProcessor::beginMidiLearn(int layer, LearnTarget target)
{
    genericMidiLearnIndex.store(-1);
    activeMasterEqLearn.store(-1);
    masterLearning.store(false);
    panicLearning.store(false);
    const auto targetIndex = static_cast<int>(target);
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount) ||
        !juce::isPositiveAndBelow(targetIndex, learnTargetCount)) return;
    if (target == LearnTarget::mute)
    {
        learnedMuteCCPressed[(size_t) layer].store(false, std::memory_order_relaxed);
        learnedMuteCCModes[(size_t) layer].store(-1, std::memory_order_relaxed);
        learnedMuteHighTimes[(size_t) layer].store(0, std::memory_order_relaxed);
        pendingLayerMuteStates[(size_t) layer].store(-1, std::memory_order_relaxed);
    }
    const auto requested = layer * learnTargetCount + targetIndex;
    activeMidiLearn.store(activeMidiLearn.load(std::memory_order_relaxed) == requested ? -1 : requested,
                          std::memory_order_relaxed);
}

void ClassicPlayerAudioProcessor::clearMidiLearn(int layer, LearnTarget target)
{
    const auto targetIndex = static_cast<int>(target);
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        || !juce::isPositiveAndBelow(targetIndex, learnTargetCount)) return;
    learnedCCs[(size_t) layer][(size_t) targetIndex].store(-1, std::memory_order_relaxed);
    learnedChannels[(size_t) layer][(size_t) targetIndex].store(-1, std::memory_order_relaxed);
    pendingCCValues[(size_t) layer][(size_t) targetIndex].store(-1.0f, std::memory_order_relaxed);
    realtimeCCValues[(size_t) layer][(size_t) targetIndex].store(-1.0f, std::memory_order_relaxed);
    if (target == LearnTarget::off)
    {
        learnedOffPressed[(size_t) layer].store(false, std::memory_order_relaxed);
        pendingLayerOffToggles[(size_t) layer].store(0, std::memory_order_relaxed);
    }
    if (target == LearnTarget::mute)
    {
        learnedMuteCCPressed[(size_t) layer].store(false, std::memory_order_relaxed);
        pendingLayerMuteToggles[(size_t) layer].store(0, std::memory_order_relaxed);
        learnedMuteCCModes[(size_t) layer].store(-1, std::memory_order_relaxed);
        learnedMuteHighTimes[(size_t) layer].store(0, std::memory_order_relaxed);
        pendingLayerMuteStates[(size_t) layer].store(-1, std::memory_order_relaxed);
    }
    auto active = activeMidiLearn.load(std::memory_order_relaxed);
    if (active == layer * learnTargetCount + targetIndex)
        activeMidiLearn.compare_exchange_strong(active, -1, std::memory_order_relaxed);
}

void ClassicPlayerAudioProcessor::resetMidiLearn(int layer)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;

    const juce::ScopedLock callbackLock(getCallbackLock());
    auto& piano=electricPianoLayerConfigs[(size_t)layer];
    piano.cc.fill(-1);piano.channel.fill(0);piano.learning=-1;
    for (int target = 0; target < learnTargetCount; ++target)
    {
        learnedCCs[(size_t) layer][(size_t) target].store(-1, std::memory_order_relaxed);
        learnedChannels[(size_t) layer][(size_t) target].store(-1, std::memory_order_relaxed);
        pendingCCValues[(size_t) layer][(size_t) target].store(-1.0f, std::memory_order_relaxed);
        realtimeCCValues[(size_t) layer][(size_t) target].store(-1.0f, std::memory_order_relaxed);
    }
    learnedMuteCCPressed[(size_t) layer].store(false, std::memory_order_relaxed);
    pendingLayerMuteToggles[(size_t) layer].store(0, std::memory_order_relaxed);
    learnedMuteCCModes[(size_t) layer].store(-1, std::memory_order_relaxed);
    learnedMuteHighTimes[(size_t) layer].store(0, std::memory_order_relaxed);
    pendingLayerMuteStates[(size_t) layer].store(-1, std::memory_order_relaxed);
    learnedOffPressed[(size_t) layer].store(false, std::memory_order_relaxed);
    pendingLayerOffToggles[(size_t) layer].store(0, std::memory_order_relaxed);

    auto active = activeMidiLearn.load(std::memory_order_relaxed);
    if (active >= 0 && active / learnTargetCount == layer)
        activeMidiLearn.compare_exchange_strong(active, -1, std::memory_order_relaxed);
}

int ClassicPlayerAudioProcessor::midiLearnCC(int layer, LearnTarget target) const
{
    const auto targetIndex = static_cast<int>(target);
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount) ||
        !juce::isPositiveAndBelow(targetIndex, learnTargetCount)) return -1;
    const auto cc = learnedCCs[(size_t) layer][(size_t) targetIndex].load(std::memory_order_relaxed);
    return cc == 64 ? -1 : cc;
}

int ClassicPlayerAudioProcessor::midiLearnChannel(int layer, LearnTarget target) const
{
    const auto targetIndex = static_cast<int>(target);
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount) ||
        !juce::isPositiveAndBelow(targetIndex, learnTargetCount)) return -1;
    return learnedChannels[(size_t) layer][(size_t) targetIndex].load(std::memory_order_relaxed);
}

bool ClassicPlayerAudioProcessor::isMidiLearning(int layer, LearnTarget target) const
{
    return activeMidiLearn.load(std::memory_order_relaxed) ==
           layer * learnTargetCount + static_cast<int>(target);
}

void ClassicPlayerAudioProcessor::consumeMidiControlUpdates()
{
    const auto split = pendingSplitNote.exchange(-1);
    if (split >= 0)
    {
        const auto target = split / 128;
        const auto layer = target / 2;
        if (juce::isPositiveAndBelow(layer, activeLayerCount()))
        {
            auto config = layerConfig(layer);
            const auto note = split % 128;
            config.nordSplit = {};
            if ((target & 1) != 0)
            {
                config.highNote = note;
                config.lowNote = juce::jmin(config.lowNote, note);
            }
            else
            {
                config.lowNote = note;
                config.highNote = juce::jmax(config.highNote, note);
            }
            setLayerConfig(layer, config);
        }
    }
    static const std::array<const char*, 3> eqIds { "masterEqLow", "masterEqMid", "masterEqHigh" };
    for (int band = 0; band < 3; ++band)
    {
        const auto value = pendingMasterEq[(size_t) band].exchange(-1.0f);
        if (value >= 0.0f) parameters.getParameter(eqIds[(size_t) band])->setValueNotifyingHost(value);
    }
    const auto masterValue = pendingMasterValue.exchange(-1.0f);
    if (masterValue >= 0.0f)
        parameters.getParameter("master")->setValueNotifyingHost(masterValue);
    static const std::array<const char*, 8> suffixes { "Gain", "Cutoff", "Reverb", "Comp", "Release", "", "", "Pan" };
    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
    {
        const auto steps=pendingTimbreSteps[(size_t)layer].exchange(0);
        if(steps!=0)stepLayerTimbre(layer,steps);
        auto& pendingPath = pendingLibraryPaths[(size_t)layer];
        if (pendingPath.isNotEmpty())
        {
            const auto file = juce::File(pendingPath);
            pendingPath.clear();
            // Timer/message thread only: coalesce requests before doing manual-load work.
            if (layerType(layer) == pendingLibraryTypes[(size_t)layer]
                && soundFontPath(layer) == pendingLibraryBasePaths[(size_t)layer])
            {
                if (layerType(layer) == LayerType::nord)
                    loadNordPiano(layer, file, layerLibraryCategory(layer));
                else if (layerType(layer) == LayerType::nordSample)
                    loadNordSample(layer, file);
            }
        }
        const auto muteToggles = pendingLayerMuteToggles[(size_t) layer].exchange(0,
                                                                                   std::memory_order_acq_rel);
        const auto muteState = pendingLayerMuteStates[(size_t) layer].exchange(
            -1, std::memory_order_acq_rel);
        if (muteState >= 0)
            setLayerMuted(layer, muteState != 0);
        else if ((muteToggles & 1) != 0)
            setLayerMuted(layer, !isLayerMuted(layer));

        if ((pendingLayerOffToggles[(size_t) layer].exchange(0, std::memory_order_acq_rel) & 1) != 0)
            setLayerOff(layer, !isLayerOff(layer));

        const auto prefix = "layer" + juce::String(layer + 1);
        for (int target = 0; target < static_cast<int>(suffixes.size()); ++target)
        {
            const auto value = pendingCCValues[(size_t) layer][(size_t) target].exchange(-1.0f);
            if (value < 0.0f) continue;
            if (auto* parameter = parameters.getParameter(prefix + suffixes[(size_t) target]))
                parameter->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
        }
    }
}

void ClassicPlayerAudioProcessor::applyRealtimeMidiControlUpdates()
{
    static const std::array<const char*, 3> eqIds { "masterEqLow", "masterEqMid", "masterEqHigh" };
    for (int band = 0; band < 3; ++band)
    {
        const auto value = realtimeMasterEq[(size_t) band].exchange(-1.0f);
        if (value < 0.0f) continue;
        auto* parameter = parameters.getParameter(eqIds[(size_t) band]);
        parameter->setValue(value);
        parameters.getRawParameterValue(eqIds[(size_t) band])->store(parameter->convertFrom0to1(value));
    }
    static const std::array<const char*, 8> suffixes { "Gain", "Cutoff", "Reverb", "Comp", "Release", "", "", "Pan" };
    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
    {
        const auto prefix = "layer" + juce::String(layer + 1);
        for (int target = 0; target < static_cast<int>(suffixes.size()); ++target)
        {
            const auto value = realtimeCCValues[(size_t) layer][(size_t) target].exchange(
                -1.0f, std::memory_order_acq_rel);
            if (value < 0.0f) continue;
            if (auto* parameter = parameters.getParameter(prefix + suffixes[(size_t) target]))
            {
                const auto normalised = juce::jlimit(0.0f, 1.0f, value);
                // AudioParameterFloat::setValue updates the parameter's
                // internal value but deliberately does not notify the APVTS
                // adapter.  The renderer reads the adapter's raw atomic, so
                // mirror the denormalised value there for immediate audio
                // response.  The message-thread queue separately calls
                // setValueNotifyingHost for the UI/host attachment.
                parameter->setValue(normalised);
                if (auto* raw = parameters.getRawParameterValue(prefix + suffixes[(size_t) target]))
                    raw->store(parameter->convertFrom0to1(normalised), std::memory_order_release);
            }
        }
    }
}

// Set while the standalone callback has already queued this controller for the UI (see
// routeIncomingMidiMessage), so the per-layer calls do not queue it again.
static thread_local bool rawCCAlreadyQueued = false;

void ClassicPlayerAudioProcessor::processMidiControlMessage(const juce::MidiMessage& message,
                                                             int layerFilter)
{
    auto active = activeMidiLearn.load(std::memory_order_relaxed);
    const auto wasLearning = active >= 0;

    // Preserve a useful diagnosis in the application log when a controller
    // sends something other than a normal CC (for example NRPN/SysEx).
    if (!message.isController())
    {
        if (active >= 0)
            juce::Logger::writeToLog("MIDI Learn ignorou mensagem não-CC: "
                                     + message.getDescription());
        return;
    }

    const auto cc = message.getControllerNumber();
    const auto channel = message.getChannel();
    const auto controllerValue = message.getControllerValue();

    // CC64 is reserved for sustain. It never participates in MIDI Learn or
    // parameter automation, so a pedal cannot alter a learned layer control.
    if (cc == 64)
    {
        if (active >= 0)
            juce::Logger::writeToLog("MIDI Learn ignores CC64 because it is reserved for sustain");
        return;
    }

    {
        auto genericLearn = genericMidiLearnIndex.load(std::memory_order_relaxed);
        if (genericLearn >= 0 && (size_t) genericLearn < genericMidiParams.size())
        {
            // A CC already owned by another generic control moves to this one.
            for (size_t i = 0; i < genericMidiParams.size(); ++i)
                if (genericMidiCC[i].load() == cc && (int) i != genericLearn)
                {
                    genericMidiCC[i].store(-1);
                    genericMidiChannel[i].store(-1);
                }
            const auto learnedIndex = (size_t) genericLearn;
            genericMidiCC[learnedIndex].store(cc);
            genericMidiChannel[learnedIndex].store(channel);
            genericMidiLearnIndex.compare_exchange_strong(genericLearn, -1);
            juce::Logger::writeToLog("MIDI Learn: " + genericMidiParams[learnedIndex]->paramID
                                     + " CC=" + juce::String(cc) + " canal=" + juce::String(channel));
            return;
        }
        processGenericMidi(cc, channel, controllerValue);
    }

    if (uiMidiWanted.load(std::memory_order_relaxed) || uiHudWanted.load(std::memory_order_relaxed) || uiMidiLearnActive.load(std::memory_order_relaxed))
    {
        if (!rawCCAlreadyQueued)
        {
            const juce::SpinLock::ScopedLockType lock(rawCCLock);
            const auto next = (rawCCWrite + 1) % (int) rawCCRing.size();
            if (next != rawCCRead)
            {
                rawCCRing[(size_t) rawCCWrite] = ((uint32_t) cc << 16) | ((uint32_t) channel << 8)
                                                  | (uint32_t) controllerValue;
                rawCCWrite = next;
            }
        }
        // While the user is assigning a slider, that CC must not also move
        // anything it happens to be mapped to already.
        if (uiMidiLearnActive.load(std::memory_order_relaxed)) return;
    }

    if (active >= 0)
    {
        const auto layer = active / learnTargetCount;
        const auto target = active % learnTargetCount;
        // Learn is a setup action, so it must capture the physical CC even
        // when the layer is currently routed to another MIDI device/channel.
        // The device/channel restrictions remain active for playback below.
        if (juce::isPositiveAndBelow(layer, Sf2Engine::layerCount) &&
            juce::isPositiveAndBelow(target, learnTargetCount))
        {
            learnedCCs[(size_t) layer][(size_t) target].store(cc, std::memory_order_relaxed);
            learnedChannels[(size_t) layer][(size_t) target].store(channel, std::memory_order_relaxed);
            // A timbre arrow owns its button: an older job on the same CC would
            // fire together with it (layer off) or block it (mute), and vice versa.
            const auto isArrow = [](int t) { return t == (int) LearnTarget::previousTimbre
                                                 || t == (int) LearnTarget::nextTimbre; };
            for (int otherLayer = 0; otherLayer < Sf2Engine::layerCount; ++otherLayer)
                for (int other = 0; other < learnTargetCount; ++other)
                {
                    const auto otherChannel = learnedChannels[(size_t) otherLayer][(size_t) other].load();
                    if (other != target && (isArrow(target) || isArrow(other))
                        && learnedCCs[(size_t) otherLayer][(size_t) other].load() == cc
                        && (otherChannel < 0 || otherChannel == channel))
                    {
                        learnedCCs[(size_t) otherLayer][(size_t) other].store(-1);
                        learnedChannels[(size_t) otherLayer][(size_t) other].store(-1);
                    }
                }
            // A captured CC is a setup gesture, not a mute action. Mark any
            // matching mute assignments as already held so duplicate host/
            // standalone deliveries of this event cannot toggle them either.
            const auto muteTarget = static_cast<int>(LearnTarget::mute);
            for (int muteLayer = 0; muteLayer < Sf2Engine::layerCount; ++muteLayer)
            {
                const auto muteCC = learnedCCs[(size_t) muteLayer][(size_t) muteTarget]
                                        .load(std::memory_order_relaxed);
                const auto muteChannel = learnedChannels[(size_t) muteLayer][(size_t) muteTarget]
                                             .load(std::memory_order_relaxed);
                if (muteCC == cc && (muteChannel < 0 || muteChannel == channel))
                {
                    learnedMuteCCPressed[(size_t) muteLayer].store(controllerValue >= 64,
                                                                  std::memory_order_relaxed);
                    learnedMuteCCModes[(size_t) muteLayer].store(-1, std::memory_order_relaxed);
                    learnedMuteHighTimes[(size_t) muteLayer].store(
                        controllerValue >= 64 ? juce::Time::getMillisecondCounter() : 0,
                        std::memory_order_relaxed);
                    pendingLayerMuteStates[(size_t) muteLayer].store(-1,
                                                                     std::memory_order_relaxed);
                }
            }
            juce::Logger::writeToLog("MIDI Learn: layer=" + juce::String(layer + 1)
                                     + " CC=" + juce::String(cc)
                                     + " canal=" + juce::String(channel));
            activeMidiLearn.compare_exchange_strong(active, -1);
        }
    }

    const auto normalised = static_cast<float>(controllerValue) / 127.0f;
    const auto firstLayer = layerFilter >= 0 ? layerFilter : 0;
    const auto lastLayer = layerFilter >= 0 ? layerFilter + 1 : activeLayerCount();
    for (int layer = firstLayer; layer < lastLayer; ++layer)
        for (int target = 0; target < learnTargetCount; ++target)
        {
            const auto learnedCC = learnedCCs[(size_t) layer][(size_t) target].load(std::memory_order_relaxed);
            const auto learnedChannel = learnedChannels[(size_t) layer][(size_t) target].load(std::memory_order_relaxed);
            if (learnedCC != cc || (learnedChannel >= 0 && learnedChannel != channel))
                continue;

            // Mute owns this assignment even if an older preset also mapped
            // the same CC to a fader/effect on this layer.
            if (target != static_cast<int>(LearnTarget::mute)
                && learnedCCs[(size_t) layer][(size_t) LearnTarget::mute].load(std::memory_order_relaxed) == cc)
            {
                const auto muteChannel = learnedChannels[(size_t) layer][(size_t) LearnTarget::mute].load(std::memory_order_relaxed);
                if (muteChannel < 0 || muteChannel == channel) continue;
            }

            if (target == static_cast<int>(LearnTarget::off))
            {
                // Same rules as mute's toggle path: never act on the gesture that just
                // learned the CC, and toggle only on the low-to-high edge (127 on press,
                // 0 on release); duplicate deliveries are absorbed by the latch.
                if (wasLearning) { learnedOffPressed[(size_t) layer].store(controllerValue >= 64, std::memory_order_relaxed); continue; }
                const auto pressed = controllerValue >= 64;
                const auto wasPressed = learnedOffPressed[(size_t) layer].exchange(pressed, std::memory_order_acq_rel);
                if (pressed && !wasPressed)
                    pendingLayerOffToggles[(size_t) layer].fetch_add(1, std::memory_order_release);
                continue;
            }

            if (target == static_cast<int>(LearnTarget::mute))
            {
                // Learning a new CC must not also toggle an existing layer
                // assignment that happens to use this same controller.
                if (wasLearning) continue;
                // MIDI buttons commonly send 127 on press and 0 on release.
                // Toggle only on the low-to-high edge; host and standalone
                // routing may deliver the same event twice, which the latch
                // safely deduplicates.
                const auto pressed = controllerValue >= 64;
                // Latched buttons encode their state, including the first
                // message after restoring a preset. No rising edge is needed.
                if (learnedMuteCCModes[(size_t) layer].load(std::memory_order_relaxed) == 1)
                {
                    learnedMuteCCPressed[(size_t) layer].store(pressed, std::memory_order_relaxed);
                    pendingLayerMuteStates[(size_t) layer].store(pressed ? 1 : 0,
                                                               std::memory_order_release);
                    continue;
                }
                const auto wasPressed = learnedMuteCCPressed[(size_t) layer].exchange(
                    pressed, std::memory_order_acq_rel);
                if (pressed && !wasPressed)
                {
                    learnedMuteHighTimes[(size_t) layer].store(
                        juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
                    if (learnedMuteCCModes[(size_t) layer].load(std::memory_order_relaxed) == 1)
                        pendingLayerMuteStates[(size_t) layer].store(1, std::memory_order_release);
                    else
                        pendingLayerMuteToggles[(size_t) layer].fetch_add(1,
                                                                          std::memory_order_release);
                }
                else if (!pressed && wasPressed)
                {
                    const auto elapsed = juce::Time::getMillisecondCounter()
                        - learnedMuteHighTimes[(size_t) layer].load(std::memory_order_relaxed);
                    auto mode = learnedMuteCCModes[(size_t) layer].load(std::memory_order_relaxed);
                    if (mode < 0)
                    {
                        // A normal key release follows its press almost at once.
                        // A latched controller sends zero only on the user's next
                        // press, normally well after this interval.
                        mode = elapsed >= 500 ? 1 : 0;
                        learnedMuteCCModes[(size_t) layer].store(mode, std::memory_order_relaxed);
                    }
                    if (mode == 1)
                        pendingLayerMuteStates[(size_t) layer].store(0, std::memory_order_release);
                }
                continue;
            }

            if(target==int(LearnTarget::previousTimbre)||target==int(LearnTarget::nextTimbre)){
                const int direction=target==int(LearnTarget::previousTimbre)?-1:1;
                const bool high=controllerValue>=64;
                const bool previous=timbreCCPressed[(size_t)layer][direction<0?0:1].exchange(high);
                if(wasLearning)continue;
                if(high&&!previous)pendingTimbreSteps[(size_t)layer].fetch_add(direction);
                continue;
            }
            pendingCCValues[(size_t) layer][(size_t) target].store(normalised,
                                                                      std::memory_order_relaxed);
            realtimeCCValues[(size_t) layer][(size_t) target].store(normalised,
                                                                       std::memory_order_release);
        }
}

void ClassicPlayerAudioProcessor::processLiveSetSlotMidiMessage(const juce::MidiMessage& message)
{
    if (!message.isController()) return;

    const auto cc = message.getControllerNumber();
    const auto channel = message.getChannel();
    const auto value = message.getControllerValue();

    // CC64 remains exclusively assigned to sustain, including in the Live Set.
    if (cc == 64) return;

    auto learningSlot = activeLiveSetSlotMidiLearn.load(std::memory_order_relaxed);
    if (juce::isPositiveAndBelow(learningSlot, liveSetSlotCount))
    {
        learnedLiveSetSlotCCs[(size_t) learningSlot].store(cc, std::memory_order_relaxed);
        learnedLiveSetSlotChannels[(size_t) learningSlot].store(channel, std::memory_order_relaxed);
        activeLiveSetSlotMidiLearn.compare_exchange_strong(learningSlot, -1,
                                                            std::memory_order_relaxed);
        liveSetSlotMidiLearnChanged.store(true, std::memory_order_release);
        juce::Logger::writeToLog("Live Set MIDI Learn: performance="
                                 + juce::String(learningSlot + 1)
                                 + " CC=" + juce::String(cc)
                                 + " canal=" + juce::String(channel));
        return;
    }

    // Buttons/pads normally send 127 on press and 0 on release. Requiring
    // the upper half prevents the release message from recalling a program.
    if (value < 64) return;
    for (int slot = 0; slot < liveSetSlotCount; ++slot)
    {
        const auto learnedCC = learnedLiveSetSlotCCs[(size_t) slot].load(std::memory_order_relaxed);
        const auto learnedChannel = learnedLiveSetSlotChannels[(size_t) slot].load(std::memory_order_relaxed);
        if (learnedCC == cc && (learnedChannel < 0 || learnedChannel == channel))
        {
            requestedLiveSetSlot.store(slot, std::memory_order_relaxed);
            break;
        }
    }
}

void ClassicPlayerAudioProcessor::beginLiveSetSlotMidiLearn(int bank, int slot)
{
    const auto index = liveSetIndex(bank, slot);
    if (index < 0) return;
    activeLiveSetSlotMidiLearn.store(
        activeLiveSetSlotMidiLearn.load(std::memory_order_relaxed) == index ? -1 : index,
        std::memory_order_relaxed);
}

void ClassicPlayerAudioProcessor::resetLiveSetSlotMidiLearn(int bank, int slot)
{
    const auto index = liveSetIndex(bank, slot);
    if (index < 0) return;
    learnedLiveSetSlotCCs[(size_t) index].store(-1, std::memory_order_relaxed);
    learnedLiveSetSlotChannels[(size_t) index].store(-1, std::memory_order_relaxed);
    auto learningSlot = activeLiveSetSlotMidiLearn.load(std::memory_order_relaxed);
    if (learningSlot == index)
        activeLiveSetSlotMidiLearn.compare_exchange_strong(learningSlot, -1,
                                                            std::memory_order_relaxed);
    saveLiveSetState();
}

int ClassicPlayerAudioProcessor::liveSetSlotMidiLearnCC(int bank, int slot) const
{
    const auto index = liveSetIndex(bank, slot);
    return index >= 0 ? learnedLiveSetSlotCCs[(size_t) index].load(std::memory_order_relaxed) : -1;
}

int ClassicPlayerAudioProcessor::liveSetSlotMidiLearnChannel(int bank, int slot) const
{
    const auto index = liveSetIndex(bank, slot);
    return index >= 0 ? learnedLiveSetSlotChannels[(size_t) index].load(std::memory_order_relaxed) : -1;
}

bool ClassicPlayerAudioProcessor::isLiveSetSlotMidiLearning(int bank, int slot) const
{
    const auto index = liveSetIndex(bank, slot);
    return index >= 0
        && activeLiveSetSlotMidiLearn.load(std::memory_order_relaxed) == index;
}

int ClassicPlayerAudioProcessor::consumeRequestedLiveSetSlot()
{
    return requestedLiveSetSlot.exchange(-1, std::memory_order_relaxed);
}

bool ClassicPlayerAudioProcessor::consumeLiveSetSlotMidiLearnChanged()
{
    return liveSetSlotMidiLearnChanged.exchange(false, std::memory_order_acq_rel);
}

void ClassicPlayerAudioProcessor::saveLiveSetSlotMidiLearnState() const
{
    saveLiveSetState();
}

void ClassicPlayerAudioProcessor::attachStandaloneMidiRouting(
    juce::AudioDeviceManager& manager, juce::MidiInputCallback& defaultCallback)
{
    if (standaloneDeviceManager == &manager) return;
    standaloneDeviceManager = &manager;
    standaloneDefaultMidiCallback = &defaultCallback;

    // The JUCE standalone wrapper normally forwards every enabled MIDI input
    // through this global callback. Remove that route before registering our
    // per-device callbacks, otherwise each note is delivered twice.
    manager.removeMidiInputDeviceCallback({}, &defaultCallback);
    refreshStandaloneMidiInputs();
}

void ClassicPlayerAudioProcessor::refreshStandaloneMidiInputs()
{
    if (standaloneDeviceManager == nullptr || midiEnumerationSuspended.load(std::memory_order_acquire)) return;
    refreshStandaloneMidiInputs(juce::MidiInput::getAvailableDevices());
}

void ClassicPlayerAudioProcessor::refreshStandaloneMidiInputs(
    const juce::Array<juce::MidiDeviceInfo>& devices)
{
    if (standaloneDeviceManager == nullptr || midiEnumerationSuspended.load(std::memory_order_acquire)) return;
    juce::String fingerprint;
    for (const auto& device : devices) fingerprint << device.identifier << ";";
    if (fingerprint == registeredMidiFingerprint) return;

    // Update only the endpoints that actually changed. Reopening every CoreMIDI
    // input while macOS is presenting Bluetooth MIDI Setup can race the native
    // device notification and terminate the app.
    for (int index = registeredMidiInputIds.size(); --index >= 0;)
    {
        const auto identifier = registeredMidiInputIds[index];
        const auto stillAvailable = std::any_of(devices.begin(), devices.end(),
            [&identifier](const auto& device) { return device.identifier == identifier; });
        if (!stillAvailable)
        {
            standaloneDeviceManager->removeMidiInputDeviceCallback(identifier, this);
            registeredMidiInputIds.remove(index);
        }
    }

    for (const auto& device : devices)
    {
        if (!registeredMidiInputIds.contains(device.identifier))
        {
            if (!standaloneDeviceManager->isMidiInputDeviceEnabled(device.identifier))
                standaloneDeviceManager->setMidiInputDeviceEnabled(device.identifier, true);
            standaloneDeviceManager->addMidiInputDeviceCallback(device.identifier, this);
            registeredMidiInputIds.add(device.identifier);
        }
    }
    registeredMidiFingerprint = fingerprint;
}

juce::Array<juce::MidiDeviceInfo> ClassicPlayerAudioProcessor::availableMidiDevices() const
{
    // A plug-in receives its MIDI from the host. Enumerating CoreMIDI from
    // its editor can stall Ableton's message thread during a repaint.
    if (wrapperType != wrapperType_Standalone
        || midiEnumerationSuspended.load(std::memory_order_acquire)) return {};
    return juce::MidiInput::getAvailableDevices();
}

void ClassicPlayerAudioProcessor::setLayerMidiDevice(int layer, const juce::String& identifier)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    const juce::ScopedLock guard(midiRoutingLock);
    layerMidiDeviceIds[(size_t) layer] = identifier;
}

juce::String ClassicPlayerAudioProcessor::layerMidiDevice(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return {};
    const juce::ScopedLock guard(midiRoutingLock);
    return layerMidiDeviceIds[(size_t) layer];
}

juce::StringArray ClassicPlayerAudioProcessor::soundFontCategories()
{
    return { "Piano Acustico", "Upright Piano", "Piano Eletrico", "Piano DX", "Strings", "Pad", "Synth",
             "Brass", "Organ", "Guitar", "Bass", "Bells", "Efeitos", "Outros" };
}

juce::StringArray ClassicPlayerAudioProcessor::nordSampleCategories()
{
    return { "Strings", "Pads", "Metais", "Synth", "Organ", "Guitar", "Bass", "Outros" };
}

juce::Result ClassicPlayerAudioProcessor::importSoundFont(const juce::File& source,
                                                           const juce::String& category,
                                                           juce::File& importedFile) const
{
    if (!source.existsAsFile() || source.getFileExtension().toLowerCase() != ".sf2")
        return juce::Result::fail("Selecione um arquivo SF2 valido");
    if (!soundFontCategories().contains(category))
        return juce::Result::fail("Categoria de SoundFont invalida");

    auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                    .getChildFile("Classic Player").getChildFile("SoundFonts").getChildFile(category);
    const auto directoryResult = folder.createDirectory();
    if (directoryResult.failed()) return directoryResult;

    auto destination = folder.getChildFile(source.getFileName());
    if (destination.existsAsFile())
    {
        if (source.hasIdenticalContentTo(destination))
        {
            importedFile = destination;
            return juce::Result::ok();
        }
        destination = folder.getNonexistentChildFile(source.getFileNameWithoutExtension(), ".sf2", true);
    }
    if (!source.copyFileTo(destination))
        return juce::Result::fail("Nao foi possivel copiar o SF2 para a biblioteca do aplicativo");
    importedFile = destination;
    return juce::Result::ok();
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::librarySoundFonts(
    const juce::String& category) const
{
    juce::Array<juce::File> result;
    if (!soundFontCategories().contains(category)) return result;
    const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("Classic Player").getChildFile("SoundFonts").getChildFile(category);
    folder.findChildFiles(result, juce::File::findFiles, false, "*.sf2;*.SF2");
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Result ClassicPlayerAudioProcessor::deleteLibrarySoundFont(const juce::File& file)
{
    if (!file.existsAsFile() || file.getFileExtension().toLowerCase() != ".sf2")
        return juce::Result::fail("Selecione um SF2 valido da biblioteca");

    const auto libraryRoot = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                 .getChildFile("Classic Player").getChildFile("SoundFonts");
    if (!file.isAChildOf(libraryRoot))
        return juce::Result::fail("Apenas arquivos da biblioteca do Classic Player podem ser excluidos");

    // A library item can be loaded in more than one layer. Unload every
    // matching layer first so FluidSynth never keeps a handle to a deleted file.
    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
        if (soundFontPath(layer) == file.getFullPathName())
            unloadSoundFont(layer);

    return file.deleteFile()
               ? juce::Result::ok()
               : juce::Result::fail("Nao foi possivel excluir o SF2 da biblioteca");
}

juce::Result ClassicPlayerAudioProcessor::importNordPiano(const juce::File& source,
                                                           const juce::String& category,
                                                           juce::File& importedFile) const
{
    if (!source.existsAsFile() || !ClassicSoundFile::isPianoFile(source))
        return juce::Result::fail("Selecione um arquivo de piano .npno ou .ckp valido");
    if (!soundFontCategories().contains(category))
        return juce::Result::fail("Categoria de piano Nord invalida");

    auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                    .getChildFile("Classic Player").getChildFile("NordPianos").getChildFile(category);
    const auto directoryResult = folder.createDirectory();
    if (directoryResult.failed()) return directoryResult;

    auto destination = folder.getChildFile(source.getFileName());
    if (destination.existsAsFile())
    {
        if (source.hasIdenticalContentTo(destination))
        {
            importedFile = destination;
            return juce::Result::ok();
        }
        destination = folder.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension(), true);
    }
    if (!source.copyFileTo(destination))
        return juce::Result::fail("Nao foi possivel copiar o piano Nord para a biblioteca do aplicativo");
    importedFile = destination;
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::importNordBundle(const juce::File& source,
                                                            juce::File& importedFolder) const
{
    const juce::ScopedLock importLock(nordBundleImportLock);
    if (!source.existsAsFile() || !source.hasFileExtension(".ns4pbundle"))
        return juce::Result::fail("Selecione um banco Nord .ns4pbundle.");

    juce::ZipFile archive(source);
    if (archive.getNumEntries() < 1 || archive.getNumEntries() > 2048
        || archive.getIndexOfFileName("meta.xml") < 0)
        return juce::Result::fail("O bundle Nord não contém um índice meta.xml válido.");

    const auto root = programStorageDirectory().getChildFile("Nord Bundles");
    if (auto result = root.createDirectory(); result.failed()) return result;
    auto name = source.getFileNameWithoutExtension().retainCharacters(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_()").trim();
    if (name.isEmpty()) name = "Banco Nord";
    auto destination = root.getChildFile(name);
    const auto fingerprint = source.getFullPathName() + "|" + juce::String(source.getSize()) + "|"
                           + juce::String(source.getLastModificationTime().toMilliseconds());
    if (destination.getChildFile("meta.xml").existsAsFile()
        && destination.getChildFile(".bundle-source").loadFileAsString() == fingerprint)
    {
        importedFolder = destination;
        return juce::Result::ok();
    }
    if (destination.exists()) destination = root.getNonexistentChildFile(name, "", true);

    const auto temporary = root.getNonexistentChildFile(".importando-" + name, "", true);
    if (auto result = temporary.createDirectory(); result.failed()) return result;
    juce::int64 totalBytes = 0;
    int programCount = 0;
    juce::StringArray extractedPaths;
    juce::Result outcome = juce::Result::ok();
    for (int index = 0; index < archive.getNumEntries(); ++index)
    {
        const auto* entry = archive.getEntry(index);
        if (entry == nullptr || entry->isSymbolicLink) { outcome = juce::Result::fail("Entrada inválida no bundle Nord."); break; }
        const auto path = entry->filename.replaceCharacter('\\', '/');
        if (path.endsWithChar('/')) continue;
        if (extractedPaths.contains(path, true))
        { outcome = juce::Result::fail("Bundle Nord contem caminhos duplicados."); break; }
        extractedPaths.add(path);
        const auto segments = juce::StringArray::fromTokens(path, "/", "");
        if (path.startsWithChar('/') || path.containsChar(':') || segments.contains("..")
            || segments.contains(".") || path.isEmpty())
        { outcome = juce::Result::fail("Caminho inseguro no bundle Nord."); break; }
        const bool sound = path.endsWithIgnoreCase(".npno")
                        || path.endsWithIgnoreCase(".nsmp")
                        || path.endsWithIgnoreCase(".nsmp3")
                        || path.endsWithIgnoreCase(".nsmp4");
        if (!sound && !path.endsWithIgnoreCase(".ns4p") && path != "meta.xml") continue;
        if ((path == "meta.xml" && entry->uncompressedSize > 2'000'000)
            || (path.endsWithIgnoreCase(".ns4p") && entry->uncompressedSize > 65536)
            || entry->uncompressedSize < 0 || entry->uncompressedSize > 1'500'000'000LL
            || totalBytes > 4'000'000'000LL - entry->uncompressedSize)
        { outcome = juce::Result::fail("Bundle Nord excede o limite seguro de extração."); break; }
        totalBytes += entry->uncompressedSize;
        const auto outputFile = temporary.getChildFile(path);
        if (auto result = outputFile.getParentDirectory().createDirectory(); result.failed())
        { outcome = result; break; }
        std::unique_ptr<juce::InputStream> input(archive.createStreamForEntry(index));
        std::unique_ptr<juce::FileOutputStream> output(outputFile.createOutputStream());
        if (input == nullptr || output == nullptr
            || output->writeFromInputStream(*input, entry->uncompressedSize) != entry->uncompressedSize)
        { outcome = juce::Result::fail("Falha ao extrair um arquivo do bundle Nord."); break; }
        output->flush();
        if (output->getStatus().failed())
        { outcome = juce::Result::fail("Falha ao gravar um arquivo do bundle Nord."); break; }
        if (path.endsWithIgnoreCase(".ns4p")) ++programCount;
    }
    if (outcome.wasOk() && programCount == 0)
        outcome = juce::Result::fail("Este bundle Nord nao contem programas NS4P.");
    if (outcome.wasOk())
    {
        const auto meta = juce::XmlDocument::parse(temporary.getChildFile("meta.xml"));
        if (meta == nullptr || !meta->hasTagName("bundle"))
            outcome = juce::Result::fail("O índice meta.xml do bundle Nord é inválido.");
    }
    if (outcome.wasOk() && !temporary.getChildFile(".bundle-source").replaceWithText(fingerprint))
        outcome = juce::Result::fail("Falha ao gravar o indice de origem do banco.");
    if (outcome.wasOk() && !temporary.moveFileTo(destination))
        outcome = juce::Result::fail("Não foi possível guardar o bundle Nord na biblioteca.");
    if (outcome.failed()) temporary.deleteRecursively();
    else importedFolder = destination;
    return outcome;
}

juce::Result ClassicPlayerAudioProcessor::deleteNordBundle(const juce::File& bundleFolder)
{
    const juce::ScopedLock importLock(nordBundleImportLock);
    if (nordBundleLoading.load())
        return juce::Result::fail("Aguarde o carregamento do preset Nord antes de excluir o banco.");

    const auto root = programStorageDirectory().getChildFile("Nord Bundles");
    const auto selected = juce::File(bundleFolder.getFullPathName());
    if (!selected.isDirectory() || selected.getParentDirectory().getFullPathName() != root.getFullPathName()
        || !selected.getChildFile("meta.xml").existsAsFile())
        return juce::Result::fail("Selecione um banco válido da biblioteca Nord.");

    if (nordBundleLoading.load())
        return juce::Result::fail("Aguarde o carregamento do preset Nord antes de excluir o banco.");
    if (!selected.deleteRecursively())
        return juce::Result::fail("Não foi possível excluir o banco Nord da biblioteca.");
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::loadNordBundleProgram(const juce::File& folder,
    const juce::String& programPath, std::function<void(juce::Result, juce::String)> completion, int scene)
{
    bool alreadyLoading = false;
    {
        const juce::ScopedLock importLock(nordBundleImportLock);
        alreadyLoading = nordBundleLoading.exchange(true);
    }
    if (alreadyLoading)
    {
        if (completion) completion(juce::Result::fail("Aguarde o carregamento do preset Nord atual."), {});
        return;
    }
    const auto alive = nordBundleAlive;
    nordBundlePool.addJob([this, alive, folder, programPath, scene, completion = std::move(completion)]() mutable
    {
        auto prepared = std::make_shared<NordBundleProgram::Prepared>();
        auto result = juce::Result::ok();
        try
        {
        result = NordBundleProgram::build(folder, programPath, *prepared, scene);
        std::map<std::string, std::shared_ptr<NordPianoDecoder::Instrument>> pianos;
        std::map<std::string, std::shared_ptr<NordSampleDecoder::Instrument>> samples;
        uint64_t decodedBytes = 0;
        const auto memoryBudget = SystemMemory::limitByAvailable(
            NordBundlePolicy::decodedBudgetBytes(juce::SystemStats::getMemorySizeInMegabytes()));
        if (result.wasOk())
        {
            for (auto& part : prepared->parts)
            {
                if (!alive->load()) return;
                const auto key = part.file.getFullPathName().toStdString();
                if (part.source == NordBundleProgram::Source::piano)
                {
                    auto& instrument = pianos[key];
                    if (instrument == nullptr)
                    {
                        const auto remaining = decodedBytes < memoryBudget ? memoryBudget - decodedBytes : 0;
                        result = sampleEngine.prepareSample(part.file, instrument, remaining);
                        if (result.wasOk()) for (const auto& stroke : instrument->strokes)
                            decodedBytes += stroke.interleavedPcm.capacity() * sizeof(int16_t);
                    }
                    part.piano = instrument;
                }
                else if (part.source == NordBundleProgram::Source::sample)
                {
                    auto& instrument = samples[key];
                    if (instrument == nullptr)
                    {
                        const auto remaining = decodedBytes < memoryBudget ? memoryBudget - decodedBytes : 0;
                        result = nordSampleEngine.prepareSample(part.file, instrument, remaining);
                        if (result.wasOk()) for (const auto& zone : instrument->zones)
                            decodedBytes += zone.pcm.capacity() * sizeof(NordSampleDecoder::Pcm);
                    }
                    part.sample = instrument;
                }
                if (result.failed())
                { result = juce::Result::fail(part.name + ": " + result.getErrorMessage()); break; }
                if (decodedBytes > memoryBudget)
                {
                    result = juce::Result::fail("O preset precisa de " + juce::String((juce::int64)((decodedBytes + 1048575) / 1048576))
                        + " MiB de amostras; o limite para este computador e "
                        + juce::String((juce::int64)(memoryBudget / 1048576))
                        + " MiB. O programa atual foi mantido.");
                    break;
                }
            }
        }
        }
        catch (const std::exception&)
        {
            result = juce::Result::fail("Nao foi possivel preparar o preset Nord. Verifique a memoria disponivel e os arquivos do banco.");
        }
        // All expensive file reads and decompression are complete. Keep shared
        // references alive through the swap even if the bounded caches evict them.
        juce::MessageManager::callAsync([this, alive, prepared, result, programPath,
            completion = std::move(completion)]() mutable
        {
            if (!alive->load()) return;
            if (result.wasOk())
            {
                const juce::ScopedLock lock(getCallbackLock());
                stopAllSoundsBeforeProgramChange();
                for (int i = 0; i < Sf2Engine::layerCount; ++i)
                {
                    sampleEngine.unload(i); nordSampleEngine.unload(i);
                    engine.unloadSoundFont(i); dx7Engine.unload(i);
                    analogSynthEngine.unload(i); hammondEngine.unload(i); electricPianoEngine.unload(i); nordOrganEngine.unload(i);
                    externalInstruments[size_t(i)].unload();
                    nordLoaded[size_t(i)].store(false); savedPaths[size_t(i)].clear();
                    auto routing = engine.getConfig(i); routing.enabled = false; engine.setConfig(i, routing);
                    visualLayerOrder[size_t(i)].store(i);
                }
                activeLayers.store(0);
                for (const auto& part : prepared->parts)
                {
                    using Source = NordBundleProgram::Source;
                    const auto type = part.source == Source::piano ? LayerType::nord
                        : part.source == Source::sample ? LayerType::nordSample
                        : part.source == Source::analog ? LayerType::analog
                        : part.source == Source::hammond ? LayerType::hammond : LayerType::nordOrgan;
                    const int index = activeLayerCount();
                    addLayer(type); // A Stage 4 program has at most seven parts; 16 slots are available.
                    auto partRouting = part.routing;
                    if (part.source == Source::piano)
                    {
                        partRouting.pianoDynamicsExponent = 2.2f; // Nord bundle pianos use the piano model too
                        partRouting.pianoNaturalDecay = true;
                    }
                    engine.setConfig(index, partRouting);
                    if (part.source == Source::piano)
                    {
                        sampleEngine.loadSample(index, part.file, part.piano);
                        nordLoaded[size_t(index)].store(true);
                    }
                    else if (part.source == Source::sample)
                        nordSampleEngine.loadSample(index, part.file, part.sample);
                    else if (part.source == Source::analog)
                        analogLayerConfigs[size_t(index)] = part.analog;
                    else if (part.source == Source::hammond)
                        hammondLayerConfigs[size_t(index)] = part.hammond;
                    else nordOrganLayerConfigs[size_t(index)] = part.organ;
                    savedPaths[size_t(index)] = part.file.getFullPathName();
                    const auto prefix = "layer" + juce::String(index+1);
                    const auto set = [&](const char* key, float value)
                    {
                        const auto id = prefix + key;
                        if (auto* parameter = parameters.getParameter(id))
                        {
                            const auto normalized = parameter->convertTo0to1(value);
                            parameter->setValueNotifyingHost(normalized);
                            if (auto* raw = parameters.getRawParameterValue(id))
                                raw->store(parameter->convertFrom0to1(normalized));
                        }
                    };
                    const auto& c = part.routing;
                    set("Pan", c.pan*100.f);set("Gain", c.gain * 100.0f); set("Attack", c.attack); set("Release", c.release);
                    set("Decay", c.decayMs); set("SustainLevel", c.sustainLevel); set("Cutoff", c.cutoff);
                    set("EqMidFrequency", c.eqMidFrequency);
                    set("Reverb", c.reverb); set("ReverbSize", c.reverbSize);
                    set("ReverbDamping", c.reverbDamping); set("ReverbWidth", c.reverbWidth);
                    set("Comp", c.compressor); set("EqLow", c.eqLow); set("EqMid", c.eqMid); set("EqHigh", c.eqHigh);
                    parameters.state.setProperty("nordBundlePart" + juce::String(index+1), part.name, nullptr);
                }
                parameters.state.setProperty("nordBundleScene", prepared->scene, nullptr);
                parameters.state.setProperty("nordBundleBank", prepared->bank, nullptr);
                parameters.state.setProperty("nordBundleProgram", prepared->name, nullptr);
                parameters.state.setProperty("nordBundleProgramPath", programPath, nullptr);
                currentSavedProgram = prepared->name;
                nordBundleRevision.fetch_add(1);
            }
            nordBundleLoading.store(false);
            if (completion) completion(result, prepared->warnings.joinIntoString("\n"));
        });
    });
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::libraryNordBundles() const
{
    juce::Array<juce::File> result;
    programStorageDirectory().getChildFile("Nord Bundles").findChildFiles(
        result, juce::File::findDirectories, false);
    result.removeIf([](const juce::File& folder)
    {
        return folder.getFileName().startsWithChar('.') || !folder.getChildFile("meta.xml").existsAsFile();
    });
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::libraryNordPianos(
    const juce::String& category) const
{
    juce::Array<juce::File> result;
    if (!soundFontCategories().contains(category)) return result;
    const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("Classic Player").getChildFile("NordPianos").getChildFile(category);
    folder.findChildFiles(result, juce::File::findFiles, false, "*.npno;*.NPNO;*.ckp;*.CKP");
    for (const auto& bundle : libraryNordBundles())
    {
        juce::Array<juce::File> files;
        bundle.getChildFile("Piano").findChildFiles(files, juce::File::findFiles, true,
                                                     "*.npno;*.NPNO");
        for (const auto& file : files)
        {
            const auto path = file.getRelativePathFrom(bundle).replaceCharacter('\\', '/');
            const bool upright = path.startsWithIgnoreCase("Piano/Upright/");
            const bool grand = path.startsWithIgnoreCase("Piano/Grand/");
            const bool electric = path.startsWithIgnoreCase("Piano/Electric/");
            const bool digital = path.startsWithIgnoreCase("Piano/Digital/");
            const bool dx = digital && file.getFileName().containsIgnoreCase("DX");
            if ((category == "Upright Piano" && upright)
                || (category == "Piano Acustico" && grand)
                || (category == "Piano Eletrico" && (electric || (digital && !dx)))
                || (category == "Piano DX" && dx))
                result.add(file);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Result ClassicPlayerAudioProcessor::deleteLibraryNordPiano(const juce::File& file)
{
    if (!file.existsAsFile() || !ClassicSoundFile::isPianoFile(file))
        return juce::Result::fail("Selecione um piano .npno ou .ckp valido da biblioteca");

    const auto libraryRoot = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                 .getChildFile("Classic Player").getChildFile("NordPianos");
    if (!file.isAChildOf(libraryRoot))
        return juce::Result::fail("Apenas arquivos da biblioteca Nord do Classic Player podem ser excluidos");

    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
        if (layerType(layer) == LayerType::nord && soundFontPath(layer) == file.getFullPathName())
            unloadSoundFont(layer);

    return file.deleteFile()
               ? juce::Result::ok()
               : juce::Result::fail("Nao foi possivel excluir o piano Nord da biblioteca");
}

juce::Result ClassicPlayerAudioProcessor::importNordSample(const juce::File& source,
                                                            juce::File& importedFile) const
{
    return importNordSample(source, "Outros", importedFile);
}

juce::Result ClassicPlayerAudioProcessor::importNordSample(const juce::File& source,
                                                            const juce::String& category,
                                                            juce::File& importedFile) const
{
    if (!source.existsAsFile() || !ClassicSoundFile::isSampleFile(source))
        return juce::Result::fail(juce::String::fromUTF8("Selecione uma amostra .nsmp, .nsmp3, .nsmp4 ou .cks válida."));
    if (!nordSampleCategories().contains(category))
        return juce::Result::fail(juce::String::fromUTF8("Categoria de amostra Nord inválida."));
    auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                    .getChildFile("Classic Player").getChildFile("Nord Samples").getChildFile(category);
    const auto directoryResult = folder.createDirectory();
    if (directoryResult.failed()) return directoryResult;
    auto destination = folder.getChildFile(source.getFileName());
    if (destination.existsAsFile())
    {
        if (source.hasIdenticalContentTo(destination))
        {
            importedFile = destination;
            return juce::Result::ok();
        }
        destination = folder.getNonexistentChildFile(source.getFileNameWithoutExtension(),
                                                     source.getFileExtension(), true);
    }
    if (!source.copyFileTo(destination))
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível copiar a amostra Nord para a biblioteca."));
    importedFile = destination;
    return juce::Result::ok();
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::libraryNordSamples() const
{
    juce::Array<juce::File> result;
    const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("Classic Player").getChildFile("Nord Samples");
    folder.findChildFiles(result, juce::File::findFiles, true,
                          "*.nsmp;*.NSMP;*.nsmp3;*.NSMP3;*.nsmp4;*.NSMP4;*.cks;*.CKS");
    for (const auto& bundle : libraryNordBundles())
        bundle.getChildFile("Samp Lib").findChildFiles(result, juce::File::findFiles, true,
            "*.nsmp;*.NSMP;*.nsmp3;*.NSMP3;*.nsmp4;*.NSMP4");
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::libraryNordSamples(
    const juce::String& category) const
{
    juce::Array<juce::File> result;
    if (!nordSampleCategories().contains(category)) return result;
    const auto allSamples = libraryNordSamples();
    for (const auto& file : allSamples)
        if (nordSampleCategoryForFile(file) == category) result.add(file);
    return result;
}

juce::String ClassicPlayerAudioProcessor::nordSampleCategoryForFile(const juce::File& file) const
{
    const auto sampleRoot = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                .getChildFile("Classic Player").getChildFile("Nord Samples");
    if (file.isAChildOf(sampleRoot))
    {
        const auto parent = file.getParentDirectory().getFileName();
        return nordSampleCategories().contains(parent) ? parent : juce::String("Outros");
    }

    // Bundled samples stay selectable. Infer a category from their path/name
    // when the bundle does not provide category metadata.
    const auto text = (file.getFullPathName() + " " + file.getFileNameWithoutExtension()).toLowerCase();
    if (text.contains("pad")) return "Pads";
    if (text.contains("string") || text.contains("violin") || text.contains("cello")
        || text.contains("viola") || text.contains("orchestra")) return "Strings";
    if (text.contains("brass") || text.contains("horn") || text.contains("trumpet")
        || text.contains("trombone") || text.contains("tuba")) return "Metais";
    if (text.contains("organ") || text.contains("hammond") || text.contains("b3")) return "Organ";
    if (text.contains("guitar")) return "Guitar";
    if (text.contains("bass")) return "Bass";
    if (text.contains("synth") || text.contains("lead") || text.contains("saw")
        || text.contains("wave") || text.contains("analog")) return "Synth";
    return "Outros";
}

juce::Result ClassicPlayerAudioProcessor::deleteLibraryNordSample(const juce::File& file)
{
    const auto root = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                          .getChildFile("Classic Player").getChildFile("Nord Samples");
    if (!file.existsAsFile() || !ClassicSoundFile::isSampleFile(file) || !file.isAChildOf(root))
        return juce::Result::fail(juce::String::fromUTF8("Só é possível excluir uma amostra da biblioteca Nord do Classic Player."));
    for (int layer = 0; layer < Sf2Engine::layerCount; ++layer)
        if (layerType(layer) == LayerType::nordSample
            && nordSampleEngine.path(layer) == file.getFullPathName())
            unloadNordSample(layer);
    return file.deleteFile() ? juce::Result::ok()
                             : juce::Result::fail(juce::String::fromUTF8("Não foi possível excluir a amostra Nord."));
}

void ClassicPlayerAudioProcessor::handleIncomingMidiMessage(juce::MidiInput* source,
                                                             const juce::MidiMessage& message)
{
    const auto sourceId = source != nullptr ? source->getIdentifier() : juce::String{};
    captureSplitNote(message);
    processLiveSetSlotMidiMessage(message);
    // Staged Live Set switch: the first note-on after the click triggers the swap; it and
    // everything after it is held until the new program is in place (see stageLiveSetSlot).
    if (liveSetSwapState.load(std::memory_order_acquire) == 1 && message.isNoteOn())
    {
        int expected = 1;
        if (liveSetSwapState.compare_exchange_strong(expected, 2, std::memory_order_acq_rel))
            liveSetSwapTrigger.triggerAsyncUpdate();
    }
    if (liveSetSwapState.load(std::memory_order_acquire) == 2)
    {
        const juce::ScopedLock heldLock(heldInputLock);
        heldInputMessages.emplace_back(sourceId, message);
        return;
    }
    routeIncomingMidiMessage(sourceId, message);
}

void ClassicPlayerAudioProcessor::routeIncomingMidiMessage(const juce::String& sourceId,
                                                           const juce::MidiMessage& message)
{
    // Capture the controller used for Learn before applying the per-layer
    // device filter.  A selected layer may be listening to a different input
    // than the one the musician is moving during setup; Learn must still see
    // the physical CC and only the subsequent value updates stay routed.
    if (activeMidiLearn.load(std::memory_order_relaxed) >= 0)
        processMidiControlMessage(message);
    processMasterMidiMessage(message);
    // Continuous-pad Learn must see the physical controller before the
    // per-layer device/channel routing. Use the non-audio capture path so a
    // busy render lock cannot silently discard the Learn event.
    if (padStripBank.learningTarget() >= 0) padStripBank.captureLearnedCC(message);
    for (int layer = 0; layer < activeLayerCount(); ++layer)
        if (layerType(layer) == LayerType::continuousPads)
        {
            auto& bank = continuousPads(layer);
            if (bank.learningTarget() >= 0)
                bank.captureLearnedCC(message);
            // The standalone callback can receive a controller from a device
            // not selected as this layer's note input. Do not discard STOP.
            bank.stopFromMidi(message);
        }
    if (message.isController() || message.isNoteOn()) padStripMidiCollector.addMessageToQueue(message);
    // UI knobs/faders mapped by right-click (and their Learn) must see every physical controller,
    // not only those from a device that some layer happens to listen to.
    const bool rawQueued = message.isController() && message.getControllerNumber() != 64
        && (uiMidiWanted.load(std::memory_order_relaxed) || uiHudWanted.load(std::memory_order_relaxed) || uiMidiLearnActive.load(std::memory_order_relaxed));
    if (rawQueued)
    {
        const juce::SpinLock::ScopedLockType lock(rawCCLock);
        const auto next = (rawCCWrite + 1) % (int) rawCCRing.size();
        if (next != rawCCRead)
        {
            rawCCRing[(size_t) rawCCWrite] = ((uint32_t) message.getControllerNumber() << 16)
                | ((uint32_t) message.getChannel() << 8) | (uint32_t) message.getControllerValue();
            rawCCWrite = next;
        }
    }
    struct RawFlag { bool previous; RawFlag(bool v) : previous(rawCCAlreadyQueued) { rawCCAlreadyQueued = v; }
                     ~RawFlag() { rawCCAlreadyQueued = previous; } } rawFlag(rawQueued);
    const juce::ScopedLock guard(midiRoutingLock);
    auto routed = false;
    for (int layer = 0; layer < activeLayerCount(); ++layer)
    {
        const auto& selected = layerMidiDeviceIds[(size_t) layer];
        if (selected.isNotEmpty() && selected != sourceId) continue;
        if (message.isNoteOn())
            captureNordVelocityCalibrationNote(layer, message.getVelocity());
        routedMidiCollectors[(size_t) layer].addMessageToQueue(message);
        processMidiControlMessage(message, layer);
        routed = true;
    }
    if (routed) visualMidiCollector.addMessageToQueue(message);
}

juce::File ClassicPlayerAudioProcessor::liveSetStorageFile() const
{
    return programStorageDirectory().getChildFile("LiveSet.xml");
}

int ClassicPlayerAudioProcessor::liveSetIndex(int bank, int slot) const
{
    return (juce::isPositiveAndBelow(bank, liveSetBankCount)
            && juce::isPositiveAndBelow(slot, liveSetSlotsPerBank))
        ? bank * liveSetSlotsPerBank + slot : -1;
}

void ClassicPlayerAudioProcessor::loadLiveSetState()
{
    const auto file = liveSetStorageFile();
    if (!file.existsAsFile()) return;

    const std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(file));
    if (xml == nullptr || !xml->hasTagName("CLASSIC_PLAYER_LIVE_SET")) return;

    const juce::ScopedLock lock(liveSetLock);
    forEachXmlChildElementWithTagName(*xml, slot, "SLOT")
    {
        const auto index = liveSetIndex(slot->getIntAttribute("bank", -1),
                                        slot->getIntAttribute("slot", -1));
        if (index < 0) continue;
        liveSetPrograms[(size_t) index] = slot->getStringAttribute("program");
        learnedLiveSetSlotCCs[(size_t) index].store(slot->getIntAttribute("cc", -1),
                                                     std::memory_order_relaxed);
        learnedLiveSetSlotChannels[(size_t) index].store(slot->getIntAttribute("channel", -1),
                                                          std::memory_order_relaxed);
    }
}

void ClassicPlayerAudioProcessor::saveLiveSetState() const
{
    const auto file = liveSetStorageFile();
    if (file.getParentDirectory().createDirectory().failed()) return;

    juce::XmlElement xml("CLASSIC_PLAYER_LIVE_SET");
    xml.setAttribute("version", 2);
    {
        const juce::ScopedLock lock(liveSetLock);
        for (int bank = 0; bank < liveSetBankCount; ++bank)
        {
            for (int slot = 0; slot < liveSetSlotsPerBank; ++slot)
            {
                const auto index = liveSetIndex(bank, slot);
                const auto& path = liveSetPrograms[(size_t) index];
                const auto cc = learnedLiveSetSlotCCs[(size_t) index].load(std::memory_order_relaxed);
                if (path.isEmpty() && cc < 0) continue;
                auto* item = xml.createNewChildElement("SLOT");
                item->setAttribute("bank", bank);
                item->setAttribute("slot", slot);
                item->setAttribute("program", path);
                if (cc >= 0)
                {
                    item->setAttribute("cc", cc);
                    item->setAttribute("channel",
                        learnedLiveSetSlotChannels[(size_t) index].load(std::memory_order_relaxed));
                }
            }
        }
    }
    if (!xml.writeTo(file))
        juce::Logger::writeToLog("Não foi possível salvar o Live Set: " + file.getFullPathName());
}

juce::File ClassicPlayerAudioProcessor::liveSetSlotProgram(int bank, int slot) const
{
    const auto index = liveSetIndex(bank, slot);
    if (index < 0) return {};
    const juce::ScopedLock lock(liveSetLock);
    return juce::File(liveSetPrograms[(size_t) index]);
}

juce::String ClassicPlayerAudioProcessor::liveSetSlotName(int bank, int slot) const
{
    const auto file = liveSetSlotProgram(bank, slot);
    return file.existsAsFile() ? file.getFileNameWithoutExtension() : juce::String{};
}

juce::String ClassicPlayerAudioProcessor::liveSetSlotLayerSummary(int bank, int slot) const
{
    const auto program = liveSetSlotProgram(bank, slot);
    if (!program.existsAsFile()) return {};

    juce::MemoryBlock data;
    if (!program.loadFileAsData(data) || data.getSize() == 0) return {};
    const std::unique_ptr<juce::XmlElement> xml(
        getXmlFromBinary(data.getData(), static_cast<int>(data.getSize())));
    if (xml == nullptr) return {};

    const auto count = juce::jlimit(1, Sf2Engine::layerCount,
        xml->getIntAttribute("activeLayers", Sf2Engine::defaultLayerCount));
    return juce::String(count) + (count == 1 ? " CAMADA" : " CAMADAS");
}

juce::String ClassicPlayerAudioProcessor::liveSetSlotLayerVolumes(int bank, int slot) const
{
    const auto program = liveSetSlotProgram(bank, slot);
    if (!program.existsAsFile()) return {};

    juce::MemoryBlock data;
    if (!program.loadFileAsData(data) || data.getSize() == 0) return {};
    const std::unique_ptr<juce::XmlElement> xml(
        getXmlFromBinary(data.getData(), static_cast<int>(data.getSize())));
    if (xml == nullptr) return {};

    const auto count = juce::jlimit(1, Sf2Engine::layerCount,
        xml->getIntAttribute("activeLayers", Sf2Engine::defaultLayerCount));
    const auto normalizedValues = xml->getIntAttribute("stateVersion", 0) < 160;
    std::function<bool(const juce::XmlElement&, const juce::String&, float&)> findParameter;
    findParameter = [&findParameter](const juce::XmlElement& element,
                                      const juce::String& id, float& result)
    {
        if (element.getStringAttribute("id") == id && element.hasAttribute("value"))
        {
            result = static_cast<float>(element.getDoubleAttribute("value", 0.0));
            return true;
        }
        for (auto* child = element.getFirstChildElement(); child != nullptr; child = child->getNextElement())
            if (findParameter(*child, id, result)) return true;
        return false;
    };

    juce::String result;
    for (int layer = 0; layer < count; ++layer)
    {
        float value = normalizedValues ? 0.8f : 80.0f;
        if (!findParameter(*xml, "layer" + juce::String(layer + 1) + "Gain", value))
            value = normalizedValues ? 0.8f : 80.0f;
        // Older sessions stored normalized values. Current sessions store the
        // displayed percentage, where 1 means 1% (not 100%).
        const auto percent = normalizedValues ? value * 100.0f : value;
        if (result.isNotEmpty()) result << "   ";
        result << "L" << (layer + 1) << " "
               << juce::String(juce::jlimit(0, 100, juce::roundToInt(percent))) << "%";
    }
    return result;
}

juce::Result ClassicPlayerAudioProcessor::assignLiveSetSlot(int bank, int slot,
                                                            const juce::File& programFile)
{
    const auto index = liveSetIndex(bank, slot);
    if (index < 0)
        return juce::Result::fail(juce::String::fromUTF8("Posição inválida no Live Set."));
    if (!programFile.existsAsFile() || programFile.getFileExtension().toLowerCase() != ".ckprogram")
        return juce::Result::fail(juce::String::fromUTF8("Selecione uma programação salva válida."));

    {
        const juce::ScopedLock lock(liveSetLock);
        liveSetPrograms[(size_t) index] = programFile.getFullPathName();
    }
    liveSetBankPreloaded[(size_t) bank].store(false, std::memory_order_release);
    saveLiveSetState();
    preloadLiveSetBank(bank);
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::clearLiveSetSlot(int bank, int slot)
{
    const auto index = liveSetIndex(bank, slot);
    if (index < 0) return;
    {
        const juce::ScopedLock lock(liveSetLock);
        liveSetPrograms[(size_t) index].clear();
    }
    liveSetBankPreloaded[(size_t) bank].store(false, std::memory_order_release);
    saveLiveSetState();
    preloadLiveSetBank(bank);
}

juce::Result ClassicPlayerAudioProcessor::loadLiveSetSlot(int bank, int slot)
{
    const auto program = liveSetSlotProgram(bank, slot);
    if (!program.existsAsFile())
        return juce::Result::fail("Esta posicao do Live Set nao possui uma programacao salva.");
    const auto startedMs = juce::Time::getMillisecondCounterHiRes();
    const auto result = loadProgram(program);
    juce::Logger::writeToLog("Live Set: programa carregado em "
        + juce::String(juce::Time::getMillisecondCounterHiRes() - startedMs, 1) + " ms");
    {
        const juce::ScopedLock callbackLock(getCallbackLock());
        liveSetFadingOut = false;
        liveSetFadingIn = true;
        liveSetFadeOutStartMs.store(0, std::memory_order_relaxed);
        liveSetFadePosition = 0;
        liveSetFadeFrames = juce::jmax(1, juce::roundToInt(currentSampleRate * 0.14));
    }
    return result;
}

juce::Result ClassicPlayerAudioProcessor::stageLiveSetSlot(int bank, int slot, std::function<void()> beforeSwap,
                                                            std::function<void(juce::Result)> afterSwap,
                                                            std::function<void()> onReady)
{
    const auto stageStartMs = juce::Time::getMillisecondCounterHiRes();
    const auto program = liveSetSlotProgram(bank, slot);
    if (!program.existsAsFile())
        return juce::Result::fail("Esta posicao do Live Set nao possui uma programacao salva.");
    if (liveSetSwapState.load(std::memory_order_acquire) >= 2)
        return juce::Result::fail("Aguarde a troca de performance em andamento.");
    juce::MemoryBlock data;
    if (!program.loadFileAsData(data) || data.getSize() == 0)
        return juce::Result::fail("Nao foi possivel ler a programacao.");
    auto xml = getXmlFromBinary(data.getData(), static_cast<int>(data.getSize()));
    if (xml == nullptr)
        return juce::Result::fail("A programacao esta corrompida ou e incompativel.");
    const auto state = juce::ValueTree::fromXml(*xml);

    // Drop any previous staging (and invalidate a preparation still running for another slot).
    cancelStagedLiveSetSwitch();
    liveSetStagePool.removeAllJobs(false, 0);
    const auto generation = liveSetStageGeneration.load(std::memory_order_acquire);
    stagedLiveSetProgram = program;
    stagedBeforeSwap = std::move(beforeSwap);
    stagedAfterSwap = std::move(afterSwap);
    liveSetPreparing.store(true, std::memory_order_release);

    const auto layerCountToRestore = juce::jlimit(
        0, Sf2Engine::layerCount, static_cast<int>(state.getProperty("activeLayers", Sf2Engine::defaultLayerCount)));

    struct Prepared
    {
        std::array<std::shared_ptr<Sf2Engine::PreparedSoundFont>, Sf2Engine::layerCount> soundFonts {};
        std::array<juce::String, Sf2Engine::layerCount> soundFontPaths;
        PreparedPianos pianos {};
        PreparedNordSamples samples {};
        std::array<juce::String, Sf2Engine::layerCount> nordPaths;
    };
    auto prepared = std::make_shared<Prepared>();
    const auto alive = liveSetStageAlive;
    liveSetStagePool.addJob([this, alive, generation, state, layerCountToRestore, prepared, stageStartMs,
                             onReady = std::move(onReady)]() mutable
    {
        if (!alive->load()) return;
        // Everything below reads and decodes files; none of it touches the audio thread or the UI.
        for (int i = 0; i < layerCountToRestore && alive->load(); ++i)
        {
            if (liveSetStageGeneration.load(std::memory_order_acquire) != generation) return; // superseded
            const auto savedType = static_cast<int>(state.getProperty(
                "layerType" + juce::String(i + 1), static_cast<int>(LayerType::sf2)));
            const auto sourcePath = state.getProperty("sf2Layer" + juce::String(i + 1)).toString();
            if (!(savedType == static_cast<int>(LayerType::sf2) || savedType == static_cast<int>(LayerType::vst)))
                continue;
            if (sourcePath.isEmpty() || ClassicSoundFile::isPianoFile(juce::File(sourcePath))
                || ClassicSoundFile::isSampleFile(juce::File(sourcePath))
                || engine.getSoundFontPath(i) == sourcePath)
                continue;
            if (engine.prepareSoundFont(i, juce::File(sourcePath), prepared->soundFonts[(size_t) i]).wasOk())
                prepared->soundFontPaths[(size_t) i] = sourcePath;
            else
                prepared->soundFonts[(size_t) i].reset();
        }
        if (!alive->load() || liveSetStageGeneration.load(std::memory_order_acquire) != generation) return;
        prepareNordInstruments(state, layerCountToRestore, prepared->pianos, prepared->samples, prepared->nordPaths);
        const auto elapsedMs = juce::Time::getMillisecondCounterHiRes() - stageStartMs;
        if (!alive->load()) return;

        juce::MessageManager::callAsync(
            [this, alive, generation, prepared, elapsedMs, onReady = std::move(onReady)]() mutable
            {
                if (!alive->load()) return;
                if (liveSetStageGeneration.load(std::memory_order_acquire) != generation) return; // cancelled meanwhile
                if (liveSetSwapState.load(std::memory_order_acquire) != 0) return;
                stagedSoundFonts = std::move(prepared->soundFonts);
                stagedSoundFontPaths = std::move(prepared->soundFontPaths);
                stagedPianos = std::move(prepared->pianos);
                stagedNordSamples = std::move(prepared->samples);
                stagedNordPaths = std::move(prepared->nordPaths);
                {
                    juce::String line;
                    line << juce::Time::getCurrentTime().toString(true, true)
                         << " | selecao do slot: preparo de SF2/NPNO/NSMP em segundo plano em "
                         << juce::String(elapsedMs, 1) << " ms\n";
                    programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(line);
                }
                liveSetPreparing.store(false, std::memory_order_release);
                liveSetSwapState.store(1, std::memory_order_release);
                if (onReady) onReady();
            });
        // Pad banks of this program: decode their user files while the slot waits for the first note. This
        // runs after the instruments are staged, so the pads never delay the switch itself.
        for (const auto& child : state)
            if ((child.hasType("PadStrip") || child.hasType("ContinuousPads")) && alive->load()
                && liveSetStageGeneration.load(std::memory_order_acquire) == generation)
                ContinuousPadBank::prefetch(child);
    });
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::cancelStagedLiveSetSwitch()
{
    liveSetStageGeneration.fetch_add(1, std::memory_order_acq_rel); // a preparation in flight is discarded
    liveSetPreparing.store(false, std::memory_order_release);
    int expected = 1;
    const auto wasStaged = liveSetSwapState.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
    if (wasStaged || liveSetSwapState.load(std::memory_order_acquire) == 0)
    {
        for (int i = 0; i < Sf2Engine::layerCount; ++i)
        {
            stagedSoundFonts[(size_t) i].reset();
            stagedSoundFontPaths[(size_t) i] = {};
            stagedPianos[(size_t) i].reset();
            stagedNordSamples[(size_t) i].reset();
            stagedNordPaths[(size_t) i] = {};
        }
        stagedBeforeSwap = nullptr;
        stagedAfterSwap = nullptr;
    }
}

void ClassicPlayerAudioProcessor::LiveSetSwapTrigger::handleAsyncUpdate()
{
    owner.performStagedLiveSetSwap();
}

void ClassicPlayerAudioProcessor::performStagedLiveSetSwap()
{
    if (liveSetSwapState.load(std::memory_order_acquire) != 2) return;
    auto before = std::move(stagedBeforeSwap);
    auto after = std::move(stagedAfterSwap);
    stagedBeforeSwap = nullptr;
    stagedAfterSwap = nullptr;
    if (before) before();

    // The old sound ends here: short fade (35 ms by default, see liveSetSwapTimingFor) so the cut itself cannot click. All MIDI is held
    // by the audio thread meanwhile (state 2), including the note that triggered the switch.
    const auto swapStartMs = juce::Time::getMillisecondCounterHiRes();
    const auto gapsBefore = blockGapCount.load(std::memory_order_relaxed);
    const auto timing = liveSetSwapTimingFor(liveSetSwapMode());
    beginLiveSetFadeOut(timing.fadeOutMs / 1000.0);
    int fadeWaits = 0;
    const auto maxFadeWaits = timing.fadeOutMs / 2 + 25; // 2 ms per wait; the default keeps today's 50
    for (; fadeWaits < maxFadeWaits && !isLiveSetFadeOutComplete(); ++fadeWaits)
        juce::Thread::sleep(2);
    const auto fadeDoneMs = juce::Time::getMillisecondCounterHiRes() - swapStartMs;
    const auto peakAtFadeEnd = liveSetPostFadePeak.load(std::memory_order_relaxed);

    const auto loadStartMs = juce::Time::getMillisecondCounterHiRes();
    const auto result = loadProgram(stagedLiveSetProgram);
    const auto loadMs = juce::Time::getMillisecondCounterHiRes() - loadStartMs;
    {
        // Diagnostic written next to the programs so a real switch can be inspected afterwards.
        juce::String line;
        line << juce::Time::getCurrentTime().toString(true, true) << " | fade ate silencio: "
             << juce::String(fadeDoneMs, 1) << " ms (" << fadeWaits << " esperas, concluido="
             << (isLiveSetFadeOutComplete() ? "sim" : "NAO") << ") | pico de saida ao fim do fade: "
             << juce::String(peakAtFadeEnd, 5) << " | loadProgram: " << juce::String(loadMs, 1)
             << " ms | falhas de audio durante a troca: "
             << (blockGapCount.load(std::memory_order_relaxed) - gapsBefore)
             << " | maior intervalo entre blocos: " << juce::String(maxBlockGapMs.load(std::memory_order_relaxed), 1)
             << " ms | resultado: " << (result.wasOk() ? "ok" : result.getErrorMessage()) << "\n";
        programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(line);
    }
    swapWatchMaxBlockMs.store(0.0, std::memory_order_relaxed);
    swapWatchMaxGapMs.store(0.0, std::memory_order_relaxed);
    swapWatchOverruns.store(0, std::memory_order_relaxed);
    swapWatchGaps.store(0, std::memory_order_relaxed);
    swapWatchBlocks.store(0, std::memory_order_relaxed);
    swapWatchUntilMs.store(juce::jmax<juce::uint32>(1, juce::Time::getMillisecondCounter() + 2500),
                           std::memory_order_relaxed);
    {
        const juce::ScopedLock callbackLock(getCallbackLock());
        liveSetFadingOut = false;
        liveSetFadingIn = true; // very short ramp so the new program's first samples never start with an edge
        liveSetFadePosition = 0;
        liveSetFadeFrames = juce::jmax(1, juce::roundToInt(currentSampleRate * timing.fadeInMs / 1000.0));
        liveSetFadeOutStartMs.store(0, std::memory_order_relaxed);
    }
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        stagedSoundFonts[(size_t) i].reset();
        stagedSoundFontPaths[(size_t) i] = {};
        stagedPianos[(size_t) i].reset();
        stagedNordSamples[(size_t) i].reset();
        stagedNordPaths[(size_t) i] = {};
    }
    liveSetSwapState.store(3, std::memory_order_release); // audio thread replays on-screen keyboard MIDI
    std::vector<std::pair<juce::String, juce::MidiMessage>> held;
    {
        const juce::ScopedLock heldLock(heldInputLock);
        held.swap(heldInputMessages);
    }
    for (const auto& item : held)
        routeIncomingMidiMessage(item.first, item.second); // hardware MIDI held before the swap
    if (after) after(result);
}

void ClassicPlayerAudioProcessor::beginLiveSetFadeOut(double seconds)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    liveSetFadingIn = false;
    liveSetFadingOut = true;
    liveSetFadeOutStartMs.store(juce::jmax<juce::uint32>(1, juce::Time::getMillisecondCounter()),
                                std::memory_order_relaxed);
    liveSetFadeOutDone.store(false, std::memory_order_release);
    liveSetFadePosition = 0;
    liveSetFadeFrames = juce::jmax(1, juce::roundToInt(currentSampleRate * seconds));
}

void ClassicPlayerAudioProcessor::cancelLiveSetFade()
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    liveSetFadingOut = liveSetFadingIn = false;
    liveSetFadeOutStartMs.store(0, std::memory_order_relaxed);
}

void ClassicPlayerAudioProcessor::preloadLiveSetBank(int bank)
{
    if (!juce::isPositiveAndBelow(bank, liveSetBankCount)
        || liveSetBankPreloaded[(size_t) bank].load(std::memory_order_acquire))
        return;

    bool expected = false;
    if (!liveSetBankPreloadQueued[(size_t) bank].compare_exchange_strong(
            expected, true, std::memory_order_acq_rel))
        return;

    nordPreloadPool.addJob([this, bank]
    {
        juce::StringArray seenPaths;
        for (int slot = 0; slot < liveSetSlotsPerBank; ++slot)
        {
            const auto program = liveSetSlotProgram(bank, slot);
            if (!program.existsAsFile()) continue;

            juce::MemoryBlock data;
            if (!program.loadFileAsData(data) || data.getSize() == 0) continue;
            const auto xml = getXmlFromBinary(data.getData(), static_cast<int>(data.getSize()));
            if (xml == nullptr) continue;
            const auto state = juce::ValueTree::fromXml(*xml);
            if (!state.isValid()) continue;

            for (int layer = 1; layer <= Sf2Engine::layerCount; ++layer)
            {
                const auto path = state.getProperty("sf2Layer" + juce::String(layer)).toString();
                if (path.isEmpty() || seenPaths.contains(path)) continue;
                seenPaths.add(path);
                const juce::File sample(path);
                if (!sample.existsAsFile()) continue;

                // NPNO and NSMP decoding (including loop preparation) runs on
                // this worker; slot restore then only attaches a shared PCM
                // instrument from the bounded cache.
                if (ClassicSoundFile::isPianoFile(sample))
                    sampleEngine.preloadSample(sample);
                else if (ClassicSoundFile::isSampleFile(sample))
                    nordSampleEngine.preloadSample(sample);
            }
        }
        liveSetBankPreloaded[(size_t) bank].store(true, std::memory_order_release);
        liveSetBankPreloadQueued[(size_t) bank].store(false, std::memory_order_release);
    });
}

juce::Array<juce::File> ClassicPlayerAudioProcessor::savedPrograms() const
{
    juce::Array<juce::File> result;
    const auto folder = programStorageDirectory().getChildFile("Programs");
    folder.findChildFiles(result, juce::File::findFiles, false, "*.ckprogram");
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    {
        return a.getFileName().compareNatural(b.getFileName()) < 0;
    });
    return result;
}

juce::Result ClassicPlayerAudioProcessor::saveProgram(const juce::String& requestedName,
                                                       juce::File& savedFile)
{
    auto name = requestedName.trim();
    name = name.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_()");
    if (name.isEmpty())
        return juce::Result::fail(juce::String::fromUTF8("Digite um nome para a programação."));

    const auto folder = programStorageDirectory().getChildFile("Programs");
    if (const auto result = folder.createDirectory(); result.failed())
        return result;

    return saveProgramToFile(folder.getChildFile(name + ".ckprogram"), savedFile);
}

juce::Result ClassicPlayerAudioProcessor::saveProgramToFile(const juce::File& requestedDestination,
                                                             juce::File& savedFile)
{
    const auto result = writeProgramFile(requestedDestination, savedFile);
    if (result.failed()) return result;

    currentSavedProgram = savedFile.getFileNameWithoutExtension();
    if (wrapperType == wrapperType_Standalone)
    {
        lastSavedProgram = savedFile.getFullPathName();
        saveStartupSettings();
    }
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::exportProgramToFile(const juce::File& destination,
                                                               juce::File& exportedFile)
{
    // Export is a portable copy only; it must not redirect the app's startup
    // performance or move an existing Live Set assignment.
    return writeProgramFile(destination, exportedFile);
}

juce::Result ClassicPlayerAudioProcessor::importProgramFromFile(const juce::File& source,
                                                                 juce::File& importedFile,
                                                                 bool replaceExisting)
{
    if (!source.existsAsFile() || source.getFileExtension().toLowerCase() != ".ckprogram")
        return juce::Result::fail("Selecione um arquivo de performance Classic Player (.ckprogram).");

    juce::MemoryBlock data;
    if (!source.loadFileAsData(data) || data.getSize() == 0)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível ler a performance para importar."));
    const std::unique_ptr<juce::XmlElement> xml(
        getXmlFromBinary(data.getData(), static_cast<int>(data.getSize())));
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType().toString()))
        return juce::Result::fail(juce::String::fromUTF8("O arquivo está corrompido ou não é compatível com esta versão."));

    const auto folder = programStorageDirectory().getChildFile("Programs");
    if (const auto result = folder.createDirectory(); result.failed()) return result;
    const auto destination = folder.getChildFile(source.getFileName());
    if (source == destination)
    {
        importedFile = destination;
        return juce::Result::ok();
    }
    if (destination.existsAsFile() && !replaceExisting)
        return juce::Result::fail(juce::String::fromUTF8("Já existe uma performance com esse nome na biblioteca."));
    if (!destination.replaceWithData(data.getData(), data.getSize()))
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível copiar a performance para a biblioteca do app."));

    importedFile = destination;
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::writeProgramFile(const juce::File& requestedDestination,
                                                            juce::File& savedFile)
{
    if (requestedDestination == juce::File{})
        return juce::Result::fail(juce::String::fromUTF8("Escolha um local para salvar a programação."));

    auto destination = requestedDestination;
    if (destination.getFileExtension().toLowerCase() != ".ckprogram")
        destination = destination.withFileExtension(".ckprogram");

    if (const auto parent = destination.getParentDirectory(); parent != juce::File{}
        && !parent.exists())
        if (const auto result = parent.createDirectory(); result.failed())
            return result;

    // Standalone MIDI callbacks update the audio-facing value immediately and
    // queue the APVTS/host-facing copy for the editor timer. Internal save and
    // export actions run on the message thread, so drain that queue here before
    // serializing a performance that may have just received a learned CC.
    consumeMidiControlUpdates();
    juce::MemoryBlock data;
    getStateInformation(data);
    if (data.getSize() == 0)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível preparar a programação."));

    if (!destination.replaceWithData(data.getData(), data.getSize()))
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível salvar a programação."));

    savedFile = destination;
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::deleteProgram(const juce::File& programFile)
{
    const auto programsFolder = programStorageDirectory().getChildFile("Programs");
    if (!programFile.existsAsFile() || programFile.getParentDirectory() != programsFolder
        || programFile.getFileExtension().toLowerCase() != ".ckprogram")
        return juce::Result::fail("Selecione uma programacao salva valida.");

    if (!programFile.deleteFile())
        return juce::Result::fail("Nao foi possivel excluir a programacao.");
    if (currentSavedProgram == programFile.getFileNameWithoutExtension()) currentSavedProgram.clear();
    if (lastSavedProgram == programFile.getFullPathName())
    {
        lastSavedProgram.clear();
        saveStartupSettings();
    }

    bool liveSetChanged = false;
    {
        const juce::ScopedLock lock(liveSetLock);
        for (auto& path : liveSetPrograms)
        {
            if (path == programFile.getFullPathName())
            {
                path.clear();
                liveSetChanged = true;
            }
        }
    }
    if (liveSetChanged) saveLiveSetState();
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::stopAllSoundsBeforeProgramChange()
{
    activeSplitLearn.store(-1);
    pendingSplitNote.store(-1);
    const juce::ScopedLock callbackLock(getCallbackLock());
    for(auto& bank:continuousBanks)bank->stopImmediately();
    padStripBank.stopImmediately();
    for (auto& state : nordMorphStates) state.reset();
    engine.stopAllSounds();
    sampleEngine.stopAllSounds();
    nordSampleEngine.stopAllSounds();
    dx7Engine.stopAllSounds();
    analogSynthEngine.stopAllSounds();
    hammondEngine.stopAllSounds();
    electricPianoEngine.stopAllSounds();
    nordOrganEngine.stopAllSounds();
    for (auto& instrument : externalInstruments)
        instrument.stopAllSounds();
    for (auto& pad : drumPads)
    {
        pad.trigger.store(0, std::memory_order_release);
        pad.position.store(-1, std::memory_order_release);
    }

    const juce::ScopedLock midiLock(midiRoutingLock);
    for (auto& collector : routedMidiCollectors) collector.reset(currentSampleRate);
    for (auto& buffer : routedMidiBuffers) buffer.clear();
    visualMidiCollector.reset(currentSampleRate);
    padStripMidiCollector.reset(currentSampleRate);
    visualMidiBuffer.clear();
}

void ClassicPlayerAudioProcessor::panic()
{
    cancelStagedLiveSetSwitch();
    cancelLiveSetFade();
    stopAllSoundsBeforeProgramChange();
    keyboardState.reset();
}

juce::Result ClassicPlayerAudioProcessor::loadProgram(const juce::File& programFile)
{
    if (!programFile.existsAsFile() || programFile.getFileExtension().toLowerCase() != ".ckprogram")
        return juce::Result::fail(juce::String::fromUTF8("Selecione uma programação válida do Classic Player."));

    juce::MemoryBlock data;
    if (!programFile.loadFileAsData(data) || data.getSize() == 0)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível ler a programação."));

    if (auto xml = getXmlFromBinary(data.getData(), static_cast<int>(data.getSize()));
        xml == nullptr || !xml->hasTagName(parameters.state.getType().toString()))
        return juce::Result::fail(juce::String::fromUTF8("A programação está corrompida ou é incompatível."));

    // A performance change is a hard stop: sustained notes from the previous
    // SF2 or external instrument must never remain audible in the next one.
    stopAllSoundsBeforeProgramChange();
    {
        const auto stateStartMs = juce::Time::getMillisecondCounterHiRes();
        const juce::ScopedValueSetter<bool> applying(applyingProgramState, true);
        setStateInformation(data.getData(), static_cast<int>(data.getSize()));
        juce::String line;
        line << "    setStateInformation de '" << programFile.getFileName() << "': "
             << juce::String(juce::Time::getMillisecondCounterHiRes() - stateStartMs, 1) << " ms\n";
        programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(line);
    }
    currentSavedProgram = programFile.getFileNameWithoutExtension();
    if (wrapperType == wrapperType_Standalone && !restoringStartupSettings)
    {
        lastSavedProgram = programFile.getFullPathName();
        saveStartupSettings();
    }
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::resetToNewProgram()
{
    panic();

    // Master and Panic mappings belong to the musician's controller setup,
    // not to an individual performance. Keep them while clearing the project.
    const auto savedMasterCC = masterCC.load(std::memory_order_relaxed);
    const auto savedMasterChannel = masterCCChannel.load(std::memory_order_relaxed);
    const auto savedPanicCC = panicCC.load(std::memory_order_relaxed);
    const auto savedPanicChannel = panicCCChannel.load(std::memory_order_relaxed);
    std::array<int, 3> savedEqCC, savedEqChannel;
    for (int band = 0; band < 3; ++band)
    {
        savedEqCC[(size_t) band] = masterEqCC[(size_t) band].load();
        savedEqChannel[(size_t) band] = masterEqCCChannel[(size_t) band].load();
    }

    // Reset every automatable value, then keep only the APVTS parameter nodes
    // and app-wide UI preferences. All performance-specific data (layers,
    // instrument paths, effect state, MIDI learns, and pad assignments) is
    // intentionally omitted from the new state so the normal state loader
    // clears the corresponding engines consistently.
    for (auto* parameter : getParameters())
        if (parameter != nullptr)
            parameter->setValueNotifyingHost(parameter->getDefaultValue());

    auto state = parameters.copyState();
    const auto uiChordColour = state.getProperty("uiChordColour");
    const auto uiKeyColour = state.getProperty("uiKeyColour");
    const auto uiVirtualKeyboardVisible = state.getProperty("uiVirtualKeyboardVisible");
    const auto uiDisplaySpectrum = state.getProperty("uiDisplaySpectrum", false);
    const auto hadUiChordColour = state.hasProperty("uiChordColour");
    const auto hadUiKeyColour = state.hasProperty("uiKeyColour");
    const auto hadUiVirtualKeyboardVisible = state.hasProperty("uiVirtualKeyboardVisible");

    state.removeAllProperties(nullptr);
    for (int child = state.getNumChildren(); --child >= 0;)
        if (!state.getChild(child).hasType("PARAM"))
            state.removeChild(child, nullptr);

    if (hadUiChordColour) state.setProperty("uiChordColour", uiChordColour, nullptr);
    if (hadUiKeyColour) state.setProperty("uiKeyColour", uiKeyColour, nullptr);
    if (hadUiVirtualKeyboardVisible)
        state.setProperty("uiVirtualKeyboardVisible", uiVirtualKeyboardVisible, nullptr);
    state.setProperty("uiDisplaySpectrum", uiDisplaySpectrum, nullptr);
    state.setProperty("stateVersion", 175, nullptr);
    state.setProperty("activeLayers", 0, nullptr);
    state.setProperty("masterLearnCC", savedMasterCC, nullptr);
    state.setProperty("masterLearnChannel", savedMasterChannel, nullptr);
    state.setProperty("panicLearnCC", savedPanicCC, nullptr);
    state.setProperty("panicLearnChannel", savedPanicChannel, nullptr);
    for (int band = 0; band < 3; ++band)
    {
        state.setProperty("masterEqLearnCC" + juce::String(band), savedEqCC[(size_t) band], nullptr);
        state.setProperty("masterEqLearnChannel" + juce::String(band), savedEqChannel[(size_t) band], nullptr);
    }

    if (auto xml = state.createXml())
    {
        juce::MemoryBlock data;
        copyXmlToBinary(*xml, data);
        setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    }

    currentSavedProgram.clear();
    // A blank project is deliberately unsaved. Do not restore a previous
    // performance when the standalone app is opened again before this new
    // project has been saved.
    lastSavedProgram.clear();
    saveStartupSettings();
}

juce::Result ClassicPlayerAudioProcessor::saveLayerPreset(int layer,
                                                            const juce::File& requestedDestination,
                                                            juce::File& savedFile)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("Layer inválida."));
    if (requestedDestination == juce::File{})
        return juce::Result::fail("Escolha um local para salvar o preset da layer.");

    auto destination = requestedDestination;
    if (destination.getFileExtension().toLowerCase() != ".cklayer")
        destination = destination.withFileExtension(".cklayer");
    if (const auto parent = destination.getParentDirectory(); parent != juce::File{}
        && !parent.exists())
        if (const auto result = parent.createDirectory(); result.failed()) return result;

    juce::MemoryBlock programData;
    getStateInformation(programData);
    auto xml = getXmlFromBinary(programData.getData(), static_cast<int>(programData.getSize()));
    if (xml == nullptr)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível preparar o preset da layer."));
    auto state = juce::ValueTree::fromXml(*xml);
    state.setProperty("layerPresetFormat", 1, nullptr);
    state.setProperty("layerPresetSource", layer, nullptr);
    state.setProperty("layerPresetType", static_cast<int>(layerType(layer)), nullptr);
    juce::MemoryBlock presetData;
    if (auto presetXml = state.createXml()) copyXmlToBinary(*presetXml, presetData);
    if (presetData.getSize() == 0
        || !destination.replaceWithData(presetData.getData(), presetData.getSize()))
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível salvar o preset da layer."));
    savedFile = destination;
    return juce::Result::ok();
}

juce::Result ClassicPlayerAudioProcessor::loadLayerPreset(int destinationLayer,
                                                            const juce::File& presetFile)
{
    if (!juce::isPositiveAndBelow(destinationLayer, Sf2Engine::layerCount)
        || !presetFile.existsAsFile()
        || presetFile.getFileExtension().toLowerCase() != ".cklayer")
        return juce::Result::fail(juce::String::fromUTF8("Selecione um preset de layer válido."));

    juce::MemoryBlock presetData;
    if (!presetFile.loadFileAsData(presetData) || presetData.getSize() == 0)
        return juce::Result::fail(juce::String::fromUTF8("Não foi possível ler o preset da layer."));
    auto presetXml = getXmlFromBinary(presetData.getData(), static_cast<int>(presetData.getSize()));
    if (presetXml == nullptr)
        return juce::Result::fail(juce::String::fromUTF8("O preset da layer está corrompido ou é incompatível."));
    auto sourceState = juce::ValueTree::fromXml(*presetXml);
    if ((int) sourceState.getProperty("layerPresetFormat", 0) != 1)
        return juce::Result::fail(juce::String::fromUTF8("O arquivo não é um preset de layer do Classic Player."));
    const auto sourceLayer = (int) sourceState.getProperty("layerPresetSource", -1);
    const auto savedType = (int) sourceState.getProperty("layerPresetType", -1);
    if (!juce::isPositiveAndBelow(sourceLayer, Sf2Engine::layerCount))
        return juce::Result::fail(juce::String::fromUTF8("O preset da layer está incompleto."));
    if (savedType != static_cast<int>(layerType(destinationLayer)))
        return juce::Result::fail("Este preset pertence a outro tipo de layer.");

    juce::MemoryBlock currentData;
    getStateInformation(currentData);
    auto currentXml = getXmlFromBinary(currentData.getData(), static_cast<int>(currentData.getSize()));
    if (currentXml == nullptr) return juce::Result::fail(juce::String::fromUTF8("Não foi possível preparar a layer atual."));
    auto destinationState = juce::ValueTree::fromXml(*currentXml);

    const auto copyProperty = [&sourceState, &destinationState](const juce::String& source,
                                                                const juce::String& destination)
    {
        if (sourceState.hasProperty(source))
            destinationState.setProperty(destination, sourceState.getProperty(source), nullptr);
    };
    const auto sourceOne = juce::String(sourceLayer + 1);
    const auto destinationOne = juce::String(destinationLayer + 1);
    const auto sourceZero = juce::String(sourceLayer);
    const auto destinationZero = juce::String(destinationLayer);
    const juce::StringArray oneBased {
        "layerOutput", "analogPresetIndex", "layerType", "dx7Layer", "dx7Patch", "sf2Layer", "sf2Bank", "sf2Program", "pianoTimbre", "pianoDecaySeconds",
        "pianoSoftRelease", "pianoDynamicCompression", "pianoTimbreFloor", "pianoPedalResonance",
        "pianoDynamicsExponent", "pianoNaturalDecay", "pianoReferenceModel", "pianoLongRelease", "pianoStringRes",
        "nordTremoloMix", "nordTremoloRate", "nordFlangerMix", "nordFlangerRate",
        "nordSplitLowPoint", "nordSplitHighPoint", "nordSplitLowWidth", "nordSplitHighWidth",
        "nordMorphVolumeWheel", "nordMorphVolumePressure", "nordMorphVolumePedal",
        "nordMorphCutoffWheel", "nordMorphCutoffPressure", "nordMorphCutoffPedal",
        "nordDelayRate", "nordDelaySync", "nordDelayPingPong", "nordDelayAnalog", "nordDelayFeedbackFilter",
        "nordAmpEnabled", "nordAmpModel", "nordAmpDrive",
        "nordModulationType", "nordModulationMix", "nordModulationRate",
        "nordChorusMix", "nordChorusRate", "nordChorusDepth", "nordDelayMix", "nordDelayBpm", "nordDelayFeedback",
        "nordArpEnabled", "nordArpMode", "nordArpDirection", "nordArpZigZag", "nordArpSync",
        "nordArpKeyboardSync", "nordArpRate", "nordArpBpm", "nordArpRange", "nordArpGate",
        "nordArpPatternEnabled", "nordArpPatternLength", "nordArpPatternDuration",
        "nordArpPatternAccent", "nordArpPatternPan",
        "externalInstrument", "externalInstrumentState", "analogOsc1Wave", "analogOsc2Wave",
        "analogOsc3Wave", "analogOsc1Level", "analogOsc2Level", "analogOsc3Level",
        "analogOsc1Semitones", "analogOsc2Semitones", "analogOsc3Semitones",
        "analogOsc1Fine", "analogOsc2Fine", "analogOsc3Fine", "analogOsc1Enabled",
        "analogOsc2Enabled", "analogOsc3Enabled", "analogNoise", "analogPinkNoise",
        "analogCutoff", "analogResonance", "analogFilterEnv", "analogFilterDrive",
        "analogAmpAttack", "analogAmpDecay", "analogAmpSustain", "analogAmpRelease",
        "analogFilterAttack", "analogFilterDecay", "analogFilterSustain", "analogFilterRelease",
        "analogLfoRate", "analogLfoPitch", "analogLfoFilter", "analogGlideMs",
        "analogMonophonic", "analogMixerDrive", "analogKeyTrack", "analogModWheelPitch",
        "analogModWheelFilter", "analogAmpDecaySwitch", "analogBrowserCompatible",
        "analogNordSynthType", "analogNordTimbre", "analogNordRetriggerSameNote",
        "analogNordOscControl", "analogNordOscEnvelopeAmount"
    };
    for (const auto& prefix : oneBased)
        copyProperty(prefix + sourceOne, prefix + destinationOne);
    if(!sourceState.hasProperty("layerOutput"+sourceOne))destinationState.setProperty("layerOutput"+destinationOne,0,nullptr);
    if(!sourceState.hasProperty("analogPresetIndex"+sourceOne))destinationState.setProperty("analogPresetIndex"+destinationOne,-1,nullptr);
    bool sourceHasPan=false;
    for(const auto& child:sourceState)if(child.getProperty("id").toString()=="layer"+sourceOne+"Pan")sourceHasPan=true;
    if(!sourceHasPan)for(auto child:destinationState)if(child.getProperty("id").toString()=="layer"+destinationOne+"Pan")child.setProperty("value",0.f,nullptr);
    // Morph depths are stored as separate Wheel/Pressure/Pedal properties;
    // copying the unsuffixed names above cannot preserve a layer preset.
    const juce::StringArray morphDepthNames {
        "nordMorphTremoloAmount", "nordMorphTremoloRate", "nordMorphFlangerAmount", "nordMorphFlangerRate",
        "nordMorphChorusAmount", "nordMorphChorusRate", "nordMorphModulationAmount", "nordMorphModulationRate",
        "nordMorphDelayMix", "nordMorphDelayFeedback", "nordMorphDelayRate", "nordMorphAmpDrive",
        "nordMorphAmpMidFrequency", "nordMorphReverb", "nordMorphSynthResonance", "nordMorphSynthFilterEnvelope",
        "nordMorphSynthLfoAmount", "nordMorphSynthLfoRate", "nordMorphSynthOscControl", "nordMorphSynthOscEnvelope",
        "nordMorphArpRate", "nordMorphArpRange", "nordMorphLeslieSpeed", "nordMorphDrawbar1",
        "nordMorphDrawbar2", "nordMorphDrawbar3", "nordMorphDrawbar4", "nordMorphDrawbar5",
        "nordMorphDrawbar6", "nordMorphDrawbar7", "nordMorphDrawbar8", "nordMorphDrawbar9"
    };
    for (const auto& prefix : morphDepthNames)
        for (const auto* axis : { "Wheel", "Pressure", "Pedal" })
            copyProperty(prefix + axis + sourceOne, prefix + axis + destinationOne);
    const juce::StringArray zeroBased {
        "midiChannel", "low", "high", "velocityLow", "velocityHigh", "octave", "polyphony",
        "velocityCurve", "velocitySensitivityOff", "velocityCalibrated", "velocityEditorMode", "velocityOutputMin",
        "velocityOutputMax", "velocitySlope", "velocityTable",
        "velocitySoftInput", "velocityMidInput", "velocityHardInput", "mono", "portamento",
        "sustain", "highPassHz", "lowPassHz", "midiDevice"
    };
    for (const auto& prefix : zeroBased)
        copyProperty(prefix + sourceZero, prefix + destinationZero);
    if (!sourceState.hasProperty("velocityTable" + sourceZero))
    {
        const auto neutral = linearVelocityTable();
        destinationState.setProperty("velocityTable" + destinationZero,
            juce::MemoryBlock(neutral.data(), neutral.size()).toBase64Encoding(), nullptr);
        destinationState.setProperty("velocityEditorMode" + destinationZero, 0, nullptr);
        destinationState.setProperty("velocityOutputMin" + destinationZero, 1, nullptr);
        destinationState.setProperty("velocityOutputMax" + destinationZero, 127, nullptr);
        destinationState.setProperty("velocitySlope" + destinationZero, 0.0f, nullptr);
    }
    for (int target = 0; target < learnTargetCount; ++target)
    {
        if(target>=int(LearnTarget::pan)){
            destinationState.setProperty("learn"+destinationZero+"_"+juce::String(target),-1,nullptr);
            destinationState.setProperty("learnChannel"+destinationZero+"_"+juce::String(target),-1,nullptr);
        }
        copyProperty("learn" + sourceZero + "_" + juce::String(target),
                     "learn" + destinationZero + "_" + juce::String(target));
        copyProperty("learnChannel" + sourceZero + "_" + juce::String(target),
                     "learnChannel" + destinationZero + "_" + juce::String(target));
    }
    copyProperty("learnMuteMode" + sourceZero, "learnMuteMode" + destinationZero);

    const auto sourceParameterPrefix = "layer" + sourceOne;
    const auto destinationParameterPrefix = "layer" + destinationOne;
    for (const auto& sourceChild : sourceState)
    {
        const auto id = sourceChild.getProperty("id").toString();
        if (!id.startsWith(sourceParameterPrefix)) continue;
        const auto destinationId = destinationParameterPrefix
                                 + id.substring(sourceParameterPrefix.length());
        for (auto destinationChild : destinationState)
            if (destinationChild.getProperty("id").toString() == destinationId)
            {
                destinationChild.setProperty("value", sourceChild.getProperty("value"), nullptr);
                break;
            }
    }
    // Older layer presets predate ADSR Decay/Sustain. Loading one should not
    // borrow these controls from the layer that happened to be selected.
    for (const auto* suffix : { "Decay", "SustainLevel" })
    {
        const auto sourceId = sourceParameterPrefix + suffix;
        const auto destinationId = destinationParameterPrefix + suffix;
        bool found = false;
        for (const auto& sourceChild : sourceState)
            found |= sourceChild.getProperty("id").toString() == sourceId;
        if (found) continue;
        if (auto* parameter = parameters.getParameter(destinationId))
            for (auto destinationChild : destinationState)
                if (destinationChild.getProperty("id").toString() == destinationId)
                {
                    destinationChild.setProperty("value",
                        parameter->convertFrom0to1(parameter->getDefaultValue()), nullptr);
                    break;
                }
    }
    // A preset created before SF2 chorus existed must load dry, rather than
    // inheriting whatever chorus happens to be active in the destination.
    if (savedType == static_cast<int>(LayerType::sf2))
        for (const auto* suffix : { "Sf2Chorus", "Sf2ChorusRate", "Sf2ChorusDepth" })
        {
            const auto sourceId = sourceParameterPrefix + suffix;
            const auto destinationId = destinationParameterPrefix + suffix;
            bool found = false;
            for (const auto& sourceChild : sourceState)
                found |= sourceChild.getProperty("id").toString() == sourceId;
            if (found) continue;
            if (auto* parameter = parameters.getParameter(destinationId))
                for (auto destinationChild : destinationState)
                    if (destinationChild.getProperty("id").toString() == destinationId)
                    {
                        destinationChild.setProperty("value",
                            parameter->convertFrom0to1(parameter->getDefaultValue()), nullptr);
                        break;
                    }
        }

    for (int child = destinationState.getNumChildren(); --child >= 0;)
    {
        const auto item = destinationState.getChild(child);
        if ((item.hasType("ElectricPiano") || item.hasType("Hammond") || item.hasType("ContinuousPads"))
            && (int) item.getProperty("layer", -1) == destinationLayer)
            destinationState.removeChild(child, nullptr);
    }
    for (const auto& sourceChild : sourceState)
        if ((sourceChild.hasType("ElectricPiano") || sourceChild.hasType("Hammond") || sourceChild.hasType("ContinuousPads"))
            && (int) sourceChild.getProperty("layer", -1) == sourceLayer)
        {
            auto copy = sourceChild.createCopy();
            copy.setProperty("layer", destinationLayer, nullptr);
            destinationState.addChild(copy, -1, nullptr);
        }

    juce::MemoryBlock mergedData;
    if (auto mergedXml = destinationState.createXml()) copyXmlToBinary(*mergedXml, mergedData);
    if (mergedData.getSize() == 0) return juce::Result::fail(juce::String::fromUTF8("Não foi possível aplicar o preset."));
    stopAllSoundsBeforeProgramChange();
    setStateInformation(mergedData.getData(), static_cast<int>(mergedData.getSize()));
    return juce::Result::ok();
}

void ClassicPlayerAudioProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    const juce::ScopedLock callbackLock(getCallbackLock());
    auto state = parameters.copyState();
    // The real-time MIDI Learn path writes directly to APVTS raw atomics so
    // audio changes take effect immediately. Snapshot every live parameter
    // into the serialized tree as well, or a save/close/reopen can restore a
    // stale adapter value (notably cutoff, release, and the EQ controls).
    for (int child = 0; child < state.getNumChildren(); ++child)
    {
        auto parameterState = state.getChild(child);
        if (!parameterState.hasType("PARAM")) continue;
        const auto parameterId = parameterState.getProperty("id").toString();
        if (const auto* currentValue = parameters.getRawParameterValue(parameterId))
            parameterState.setProperty("value", currentValue->load(), nullptr);
    }
    state.setProperty("sustainPedalInverted", globalSustainInverted().load(), nullptr);
    state.setProperty("globalTranspose", globalTranspose().load(), nullptr);
    state.setProperty("masterLearnCC", masterCC.load(), nullptr);
    state.setProperty("masterLearnChannel", masterCCChannel.load(), nullptr);
    for (int band = 0; band < 3; ++band)
    {
        state.setProperty("masterEqLearnCC" + juce::String(band), masterEqCC[(size_t) band].load(), nullptr);
        state.setProperty("masterEqLearnChannel" + juce::String(band), masterEqCCChannel[(size_t) band].load(), nullptr);
    }
    state.setProperty("panicLearnCC", panicCC.load(), nullptr);
    state.setProperty("panicLearnChannel", panicCCChannel.load(), nullptr);
    {
        juce::String map;
        for (size_t i = 0; i < genericMidiParams.size(); ++i)
        {
            const auto cc = genericMidiCC[i].load();
            if (cc >= 0)
                map << genericMidiParams[i]->paramID << "=" << cc << ":" << genericMidiChannel[i].load() << ";";
        }
        state.setProperty("parameterMidiMap", map, nullptr);
        state.setProperty("uiMidiMap", uiMidiMapString(), nullptr);
    }
    state.setProperty("stateVersion", 174, nullptr);
    state.setProperty("activeLayers", activeLayerCount(), nullptr);
    for (int position = 0; position < Sf2Engine::layerCount; ++position)
        state.setProperty("visualLayer" + juce::String(position), visualLayerAt(position), nullptr);
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        state.setProperty("layerOutput"+juce::String(i+1),engine.getConfig(i).outputBus,nullptr);
        state.setProperty("analogPresetIndex"+juce::String(i+1),analogPresetIndices[(size_t)i],nullptr);
        state.setProperty("layerType" + juce::String(i + 1),
                          layerTypes[(size_t) i].load(std::memory_order_relaxed), nullptr);
        state.setProperty("dx7Layer" + juce::String(i + 1), dx7Engine.path(i), nullptr);
        state.setProperty("dx7Patch" + juce::String(i + 1), dx7Engine.selectedPatch(i), nullptr);
        for (int patch = 0; patch < Dx7Engine::maxPatches; ++patch)
        {
            const auto editKey = "dx7Edit" + juce::String(i + 1) + "_" + juce::String(patch);
            const auto hex = dx7Engine.editedPatchHex(i, patch);
            if (hex.isNotEmpty()) state.setProperty(editKey, hex, nullptr);
            else state.removeProperty(editKey, nullptr);
        }
        const auto key = "sf2Layer" + juce::String(i + 1);
        const auto path = soundFontPath(i);
        state.setProperty(key, path.isNotEmpty() ? path : savedPaths[(size_t) i], nullptr);
        state.setProperty("sf2Bank" + juce::String(i + 1), engine.getSelectedBank(i), nullptr);
        state.setProperty("sf2Program" + juce::String(i + 1), engine.getSelectedProgram(i), nullptr);
        state.setProperty("externalInstrument" + juce::String(i + 1),
                          externalInstruments[(size_t) i].getPath(), nullptr);
        // Save the instrument's own preset/state separately. Reusing the
        // existing instance avoids plugin crashes while changing programs.
        state.setProperty("externalInstrumentState" + juce::String(i + 1),
                          externalInstruments[(size_t) i].getState().toBase64Encoding(), nullptr);
        const auto config = layerConfig(i);
        state.setProperty("midiChannel" + juce::String(i), config.midiChannel, nullptr);
        state.setProperty("low" + juce::String(i), config.lowNote, nullptr);
        state.setProperty("high" + juce::String(i), config.highNote, nullptr);
        state.setProperty("velocityLow" + juce::String(i), config.lowVelocity, nullptr);
        state.setProperty("velocityHigh" + juce::String(i), config.highVelocity, nullptr);
        state.setProperty("octave" + juce::String(i), config.octave, nullptr);
        state.setProperty("polyphony" + juce::String(i), config.polyphony, nullptr);
        state.setProperty("velocityCurve" + juce::String(i), config.velocityCurve, nullptr);
        state.setProperty("velocitySensitivityOff" + juce::String(i), config.velocitySensitivityOff, nullptr);
        state.setProperty("velocityEditorMode" + juce::String(i), config.velocityEditorMode, nullptr);
        state.setProperty("velocityOutputMin" + juce::String(i), config.velocityOutputMin, nullptr);
        state.setProperty("velocityOutputMax" + juce::String(i), config.velocityOutputMax, nullptr);
        state.setProperty("velocitySlope" + juce::String(i), config.velocitySlope, nullptr);
        state.setProperty("velocityTable" + juce::String(i),
            juce::MemoryBlock(config.velocityTable.data(), config.velocityTable.size()).toBase64Encoding(), nullptr);
        state.setProperty("velocityCalibrated" + juce::String(i), config.velocityCalibrationEnabled, nullptr);
        state.setProperty("velocitySoftInput" + juce::String(i), config.velocitySoftInput, nullptr);
        state.setProperty("velocityMidInput" + juce::String(i), config.velocityMidInput, nullptr);
        state.setProperty("velocityHardInput" + juce::String(i), config.velocityHardInput, nullptr);
        state.setProperty("pianoTimbre" + juce::String(i + 1), config.pianoTimbre, nullptr);
        state.setProperty("pianoDecaySeconds" + juce::String(i + 1), config.pianoDecaySeconds, nullptr);
        state.setProperty("pianoSoftRelease" + juce::String(i + 1), config.pianoSoftRelease, nullptr);
        state.setProperty("pianoDynamicCompression" + juce::String(i + 1), config.pianoDynamicCompression, nullptr);
        state.setProperty("pianoTimbreFloor" + juce::String(i + 1), config.pianoTimbreFloor, nullptr);
        state.setProperty("pianoPedalResonance" + juce::String(i + 1), config.pianoPedalResonance, nullptr);
        state.setProperty("pianoDynamicsExponent" + juce::String(i + 1), config.pianoDynamicsExponent, nullptr);
        state.setProperty("pianoNaturalDecay" + juce::String(i + 1), config.pianoNaturalDecay, nullptr);
        state.setProperty("pianoReferenceModel" + juce::String(i + 1), config.pianoReferenceModel, nullptr);
        state.setProperty("pianoLongRelease" + juce::String(i + 1), config.pianoLongRelease, nullptr);
        state.setProperty("pianoStringRes" + juce::String(i + 1), config.pianoStringRes, nullptr);
        state.setProperty("pianoReleaseSamplesEnabled" + juce::String(i + 1),
                          config.pianoReleaseSamplesEnabled, nullptr);
        const auto fxKey = juce::String(i + 1);
        state.setProperty("nordTremoloMix" + fxKey, config.nordFx.tremoloMix, nullptr);
        state.setProperty("nordTremoloRate" + fxKey, config.nordFx.tremoloRate, nullptr);
        state.setProperty("nordFlangerMix" + fxKey, config.nordFx.flangerMix, nullptr);
        state.setProperty("nordFlangerRate" + fxKey, config.nordFx.flangerRate, nullptr);
        state.setProperty("nordSplitLowPoint" + fxKey, config.nordSplit.lowPoint, nullptr);
        state.setProperty("nordSplitHighPoint" + fxKey, config.nordSplit.highPoint, nullptr);
        state.setProperty("nordSplitLowWidth" + fxKey, config.nordSplit.lowWidth, nullptr);
        state.setProperty("nordSplitHighWidth" + fxKey, config.nordSplit.highWidth, nullptr);
        state.setProperty("nordMorphVolumeWheel" + fxKey, config.nordMorph.volume.wheel, nullptr);
        state.setProperty("nordMorphVolumePressure" + fxKey, config.nordMorph.volume.pressure, nullptr);
        state.setProperty("nordMorphVolumePedal" + fxKey, config.nordMorph.volume.pedal, nullptr);
        state.setProperty("nordMorphCutoffWheel" + fxKey, config.nordMorph.cutoff.wheel, nullptr);
        state.setProperty("nordMorphCutoffPressure" + fxKey, config.nordMorph.cutoff.pressure, nullptr);
        state.setProperty("nordMorphCutoffPedal" + fxKey, config.nordMorph.cutoff.pedal, nullptr);
        const std::array<std::pair<const char*, const NordMorphDepth*>, 32> morphDepths {{
            { "nordMorphTremoloAmount", &config.nordMorph.tremoloAmount },
            { "nordMorphTremoloRate", &config.nordMorph.tremoloRate },
            { "nordMorphFlangerAmount", &config.nordMorph.flangerAmount },
            { "nordMorphFlangerRate", &config.nordMorph.flangerRate },
            { "nordMorphChorusAmount", &config.nordMorph.chorusAmount },
            { "nordMorphChorusRate", &config.nordMorph.chorusRate },
            { "nordMorphModulationAmount", &config.nordMorph.modulationAmount },
            { "nordMorphModulationRate", &config.nordMorph.modulationRate },
            { "nordMorphDelayMix", &config.nordMorph.delayMix },
            { "nordMorphDelayFeedback", &config.nordMorph.delayFeedback },
            { "nordMorphDelayRate", &config.nordMorph.delayRate },
            { "nordMorphAmpDrive", &config.nordMorph.ampDrive },
            { "nordMorphAmpMidFrequency", &config.nordMorph.ampMidFrequency },
            { "nordMorphReverb", &config.nordMorph.reverb },
            { "nordMorphSynthResonance", &config.nordMorph.synthResonance },
            { "nordMorphSynthFilterEnvelope", &config.nordMorph.synthFilterEnvelope },
            { "nordMorphSynthLfoAmount", &config.nordMorph.synthLfoAmount },
            { "nordMorphSynthLfoRate", &config.nordMorph.synthLfoRate },
            { "nordMorphSynthOscControl", &config.nordMorph.synthOscControl },
            { "nordMorphSynthOscEnvelope", &config.nordMorph.synthOscEnvelope },
            { "nordMorphArpRate", &config.nordMorph.arpRate },
            { "nordMorphArpRange", &config.nordMorph.arpRange },
            { "nordMorphLeslieSpeed", &config.nordMorph.leslieSpeed },
            { "nordMorphDrawbar1", &config.nordMorph.drawbars[0] },
            { "nordMorphDrawbar2", &config.nordMorph.drawbars[1] },
            { "nordMorphDrawbar3", &config.nordMorph.drawbars[2] },
            { "nordMorphDrawbar4", &config.nordMorph.drawbars[3] },
            { "nordMorphDrawbar5", &config.nordMorph.drawbars[4] },
            { "nordMorphDrawbar6", &config.nordMorph.drawbars[5] },
            { "nordMorphDrawbar7", &config.nordMorph.drawbars[6] },
            { "nordMorphDrawbar8", &config.nordMorph.drawbars[7] },
            { "nordMorphDrawbar9", &config.nordMorph.drawbars[8] }
        }};
        for (const auto& item : morphDepths)
        {
            const auto prefix = juce::String(item.first);
            state.setProperty(prefix + "Wheel" + fxKey, item.second->wheel, nullptr);
            state.setProperty(prefix + "Pressure" + fxKey, item.second->pressure, nullptr);
            state.setProperty(prefix + "Pedal" + fxKey, item.second->pedal, nullptr);
        }
        state.setProperty("nordModulationType" + fxKey, config.nordFx.modulationType, nullptr);
        state.setProperty("nordModulationMix" + fxKey, config.nordFx.modulationMix, nullptr);
        state.setProperty("nordModulationRate" + fxKey, config.nordFx.modulationRate, nullptr);
        state.setProperty("nordChorusMix" + fxKey, config.nordFx.chorusMix, nullptr);
        state.setProperty("nordChorusRate" + fxKey, config.nordFx.chorusRate, nullptr);
        state.setProperty("nordChorusDepth" + fxKey, config.nordFx.chorusDepth, nullptr);
        state.setProperty("nordDelayMix" + fxKey, config.nordFx.delayMix, nullptr);
        state.setProperty("nordDelayBpm" + fxKey, config.nordFx.delayBpm, nullptr);
        state.setProperty("nordDelayFeedback" + fxKey, config.nordFx.delayFeedback, nullptr);
        state.setProperty("nordDelayRate" + fxKey, config.nordFx.delayRate, nullptr);
        state.setProperty("nordDelaySync" + fxKey, config.nordFx.delaySync, nullptr);
        state.setProperty("nordDelayPingPong" + fxKey, config.nordFx.delayPingPong, nullptr);
        state.setProperty("nordDelayAnalog" + fxKey, config.nordFx.delayAnalog, nullptr);
        state.setProperty("nordDelayFeedbackFilter" + fxKey, config.nordFx.delayFeedbackFilter, nullptr);
        state.setProperty("nordAmpEnabled" + fxKey, config.nordFx.ampEnabled, nullptr);
        state.setProperty("nordAmpModel" + fxKey, config.nordFx.ampModel, nullptr);
        state.setProperty("nordAmpDrive" + fxKey, config.nordFx.ampDrive, nullptr);
        state.setProperty("nordArpEnabled" + fxKey, config.nordArp.enabled, nullptr);
        state.setProperty("nordArpMode" + fxKey, config.nordArp.mode, nullptr);
        state.setProperty("nordArpDirection" + fxKey, config.nordArp.direction, nullptr);
        state.setProperty("nordArpZigZag" + fxKey, config.nordArp.zigZag, nullptr);
        state.setProperty("nordArpSync" + fxKey, config.nordArp.syncToClock, nullptr);
        state.setProperty("nordArpKeyboardSync" + fxKey, config.nordArp.keyboardSync, nullptr);
        state.setProperty("nordArpRate" + fxKey, config.nordArp.rate, nullptr);
        state.setProperty("nordArpBpm" + fxKey, config.nordArp.bpm, nullptr);
        state.setProperty("nordArpRange" + fxKey, config.nordArp.rangeSemitones, nullptr);
        state.setProperty("nordArpGate" + fxKey, config.nordArp.gate, nullptr);
        state.setProperty("nordArpPatternEnabled" + fxKey, config.nordArp.patternEnabled, nullptr);
        state.setProperty("nordArpPatternLength" + fxKey, config.nordArp.patternLength, nullptr);
        state.setProperty("nordArpPatternDuration" + fxKey,
            juce::MemoryBlock(config.nordArp.patternDuration.data(), config.nordArp.patternDuration.size()).toBase64Encoding(), nullptr);
        state.setProperty("nordArpPatternAccent" + fxKey,
            juce::MemoryBlock(config.nordArp.patternAccent.data(), config.nordArp.patternAccent.size()).toBase64Encoding(), nullptr);
        state.setProperty("nordArpPatternPan" + fxKey,
            juce::MemoryBlock(config.nordArp.patternPan.data(), config.nordArp.patternPan.size()).toBase64Encoding(), nullptr);
        // Mono Legato and Portamento are distinct layer modes and must remain
        // distinct when a performance is saved and restored.
        state.setProperty("mono" + juce::String(i), config.mono, nullptr);
        state.setProperty("portamento" + juce::String(i), config.portamento, nullptr);
        state.setProperty("sustain" + juce::String(i), config.sustainEnabled, nullptr);
        state.setProperty("highPassHz" + juce::String(i), config.highPassHz, nullptr);
        state.setProperty("lowPassHz" + juce::String(i), config.lowPassHz, nullptr);
        state.setProperty("midiDevice" + juce::String(i), layerMidiDevice(i), nullptr);
        for(int child = state.getNumChildren(); --child >= 0;)
            if((state.getChild(child).hasType("ElectricPiano") || state.getChild(child).hasType("Hammond") || state.getChild(child).hasType("NordOrgan"))
                && (int)state.getChild(child).getProperty("layer",-1)==i)
                state.removeChild(child,nullptr);
        state.addChild(ElectricPianoEngine::save(electricPianoLayerConfigs[(size_t)i],i),-1,nullptr);
        state.addChild(HammondEngine::save(hammondLayerConfigs[(size_t)i],i),-1,nullptr);
        state.addChild(NordOrganEngine::save(nordOrganLayerConfigs[(size_t)i], i), -1, nullptr);
        const auto& analog = analogLayerConfigs[(size_t) i];
        state.setProperty("analogOsc1Wave" + juce::String(i + 1), static_cast<int>(analog.oscillator1Wave), nullptr);
        state.setProperty("analogOsc2Wave" + juce::String(i + 1), static_cast<int>(analog.oscillator2Wave), nullptr);
        state.setProperty("analogOsc3Wave" + juce::String(i + 1), static_cast<int>(analog.oscillator3Wave), nullptr);
        state.setProperty("analogOsc1Level" + juce::String(i + 1), analog.oscillator1Level, nullptr);
        state.setProperty("analogOsc2Level" + juce::String(i + 1), analog.oscillator2Level, nullptr);
        state.setProperty("analogOsc3Level" + juce::String(i + 1), analog.oscillator3Level, nullptr);
        state.setProperty("analogOsc2Semitones" + juce::String(i + 1), analog.oscillator2Semitones, nullptr);
        state.setProperty("analogOsc3Semitones" + juce::String(i + 1), analog.oscillator3Semitones, nullptr);
        state.setProperty("analogNoise" + juce::String(i + 1), analog.noiseLevel, nullptr);
        state.setProperty("analogCutoff" + juce::String(i + 1), analog.cutoff, nullptr);
        state.setProperty("analogResonance" + juce::String(i + 1), analog.resonance, nullptr);
        state.setProperty("analogFilterEnv" + juce::String(i + 1), analog.filterEnvelopeAmount, nullptr);
        state.setProperty("analogAmpAttack" + juce::String(i + 1), analog.ampAttackMs, nullptr);
        state.setProperty("analogAmpDecay" + juce::String(i + 1), analog.ampDecayMs, nullptr);
        state.setProperty("analogAmpSustain" + juce::String(i + 1), analog.ampSustain, nullptr);
        state.setProperty("analogAmpRelease" + juce::String(i + 1), analog.ampReleaseMs, nullptr);
        state.setProperty("analogFilterAttack" + juce::String(i + 1), analog.filterAttackMs, nullptr);
        state.setProperty("analogFilterDecay" + juce::String(i + 1), analog.filterDecayMs, nullptr);
        state.setProperty("analogFilterSustain" + juce::String(i + 1), analog.filterSustain, nullptr);
        state.setProperty("analogFilterRelease" + juce::String(i + 1), analog.filterReleaseMs, nullptr);
        state.setProperty("analogLfoRate" + juce::String(i + 1), analog.lfoRateHz, nullptr);
        state.setProperty("analogLfoPitch" + juce::String(i + 1), analog.lfoToPitch, nullptr);
        state.setProperty("analogLfoFilter" + juce::String(i + 1), analog.lfoToFilter, nullptr);
        state.setProperty("analogGlideMs" + juce::String(i + 1), analog.glideMs, nullptr);
        state.setProperty("analogMonophonic" + juce::String(i + 1), analog.monophonic, nullptr);
        state.setProperty("analogOsc1Semitones" + juce::String(i + 1), analog.oscillator1Semitones, nullptr);
        state.setProperty("analogOsc1Fine" + juce::String(i + 1), analog.oscillator1FineCents, nullptr);
        state.setProperty("analogOsc2Fine" + juce::String(i + 1), analog.oscillator2FineCents, nullptr);
        state.setProperty("analogOsc3Fine" + juce::String(i + 1), analog.oscillator3FineCents, nullptr);
        state.setProperty("analogOsc1Enabled" + juce::String(i + 1), analog.oscillator1Enabled, nullptr);
        state.setProperty("analogOsc2Enabled" + juce::String(i + 1), analog.oscillator2Enabled, nullptr);
        state.setProperty("analogOsc3Enabled" + juce::String(i + 1), analog.oscillator3Enabled, nullptr);
        state.setProperty("analogPinkNoise" + juce::String(i + 1), analog.pinkNoise, nullptr);
        state.setProperty("analogMixerDrive" + juce::String(i + 1), analog.mixerDrive, nullptr);
        state.setProperty("analogKeyTrack" + juce::String(i + 1), analog.filterKeyboardTracking, nullptr);
        state.setProperty("analogFilterDrive" + juce::String(i + 1), analog.filterDrive, nullptr);
        state.setProperty("analogModWheelPitch" + juce::String(i + 1), analog.modWheelToPitch, nullptr);
        state.setProperty("analogModWheelFilter" + juce::String(i + 1), analog.modWheelToFilter, nullptr);
        state.setProperty("analogAmpDecaySwitch" + juce::String(i + 1), analog.ampDecaySwitch, nullptr);
        state.setProperty("analogBrowserCompatible" + juce::String(i + 1), analog.browserCompatible, nullptr);
        state.setProperty("analogNordSynthType" + juce::String(i + 1), analog.nordSynthType, nullptr);
        state.setProperty("analogNordTimbre" + juce::String(i + 1), analog.nordTimbre, nullptr);
        state.setProperty("analogNordOscControl" + juce::String(i + 1), analog.nordOscControl, nullptr);
        state.setProperty("analogNordOscEnvelopeAmount" + juce::String(i + 1), analog.nordOscEnvelopeAmount, nullptr);
        state.setProperty("analogNordRetriggerSameNote" + juce::String(i + 1), analog.nordRetriggerSameNote, nullptr);
        state.setProperty("learnMuteMode" + juce::String(i),
                          learnedMuteCCModes[(size_t) i].load(std::memory_order_relaxed), nullptr);
        for (int target = 0; target < learnTargetCount; ++target)
        {
            state.setProperty("learn" + juce::String(i) + "_" + juce::String(target),
                              learnedCCs[(size_t) i][(size_t) target].load(), nullptr);
            state.setProperty("learnChannel" + juce::String(i) + "_" + juce::String(target),
                              learnedChannels[(size_t) i][(size_t) target].load(), nullptr);
        }
    }
    for (int pad = 0; pad < drumPadCount; ++pad)
    {
        state.setProperty("drumPadPath" + juce::String(pad + 1), drumPads[(size_t) pad].path, nullptr);
        state.setProperty("drumPadCC" + juce::String(pad + 1), drumPads[(size_t) pad].midiCC.load(), nullptr);
        state.setProperty("drumPadNote" + juce::String(pad + 1), drumPads[(size_t) pad].midiNote.load(), nullptr);
        state.setProperty("drumPadVolume" + juce::String(pad + 1), drumPads[(size_t) pad].volume.load(), nullptr);
    }
    for(int i=state.getNumChildren()-1;i>=0;--i)
        if(state.getChild(i).hasType("ContinuousPads"))state.removeChild(i,nullptr);
    for(int i=0;i<Sf2Engine::layerCount;++i)
    {
        // Only a real pad layer carries pad data; the others would drag stale files into every program.
        auto bank = layerType(i) == LayerType::continuousPads ? continuousPads(i).save() : juce::ValueTree("ContinuousPads");
        bank.setProperty("layer", i, nullptr);
        state.addChild(bank, -1, nullptr);
    }
    for (int i = state.getNumChildren() - 1; i >= 0; --i)
        if (state.getChild(i).hasType("PadStrip")) state.removeChild(i, nullptr);
    {
        const auto bank = padStripBank.save();
        juce::ValueTree strip("PadStrip");
        strip.copyPropertiesFrom(bank, nullptr);
        for (const auto child : bank) strip.addChild(child.createCopy(), -1, nullptr);
        strip.setProperty("volume", padStripVolume.load(), nullptr);
        strip.setProperty("cutoff", padStripCutoff.load(), nullptr);
        state.addChild(strip, -1, nullptr);
    }
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, destination);
}

void ClassicPlayerAudioProcessor::setStateInformation(const void* data, int size)
{
    // Check the standalone startup guard briefly, then release the callback
    // lock before touching files or constructing FluidSynth instances.
    {
        const juce::ScopedLock callbackLock(getCallbackLock());
        if (wrapperType == wrapperType_Standalone && !startupRestored
            && !restoringStartupSettings && !applyingProgramState)
            return;
    }

    // Diagnostic: where the time of a program change goes (written to liveset-diagnostico.txt).
    struct PhaseLog
    {
        ClassicPlayerAudioProcessor& owner;
        double last = juce::Time::getMillisecondCounterHiRes();
        juce::String text;
        void mark(const char* name)
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            text << " " << name << "=" << juce::String(now - last, 0) << "ms";
            last = now;
        }
        ~PhaseLog()
        {
            if (text.isEmpty()) return;
            owner.programStorageDirectory().getChildFile("liveset-diagnostico.txt")
                .appendText("    fases:" + text + "\n");
        }
    } phases { *this };
    auto xml = getXmlFromBinary(data, size);
    if (xml != nullptr)
    {
        auto state = juce::ValueTree::fromXml(*xml);
        if (state.isValid())
        {
            phases.mark("xml");
            // SF2 decoding performs disk I/O, allocation and synth creation.
            // Do that before acquiring the processor callback lock so audio
            // keeps running while a saved performance is being restored.
            std::array<std::shared_ptr<Sf2Engine::PreparedSoundFont>, Sf2Engine::layerCount> preparedSoundFonts {};
            const auto layerCountToRestore = juce::jlimit(
                0, Sf2Engine::layerCount,
                static_cast<int>(state.getProperty("activeLayers", Sf2Engine::defaultLayerCount)));
            for (int i = 0; i < layerCountToRestore; ++i)
            {
                auto savedType = juce::jlimit(0, 10, static_cast<int>(state.getProperty(
                    "layerType" + juce::String(i + 1), static_cast<int>(LayerType::sf2))));
                if (savedType == static_cast<int>(LayerType::vst))
                    savedType = static_cast<int>(LayerType::sf2);
                const auto sourcePath = state.getProperty("sf2Layer" + juce::String(i + 1)).toString();
                if (savedType == static_cast<int>(LayerType::sf2)
                    && (ClassicSoundFile::isPianoFile(juce::File(sourcePath))
                        || ClassicSoundFile::isSampleFile(juce::File(sourcePath))))
                    continue;
                if (savedType != static_cast<int>(LayerType::sf2) || sourcePath.isEmpty()
                    || engine.getSoundFontPath(i) == sourcePath)
                    continue;

                if (stagedSoundFonts[(size_t) i] != nullptr && stagedSoundFontPaths[(size_t) i] == sourcePath)
                {
                    preparedSoundFonts[(size_t) i] = std::move(stagedSoundFonts[(size_t) i]);
                    stagedSoundFontPaths[(size_t) i] = {};
                    continue;
                }
                const auto result = engine.prepareSoundFont(i, juce::File(sourcePath), preparedSoundFonts[(size_t) i]);
                if (result.failed())
                    juce::Logger::writeToLog("Não foi possível preparar o SF2 da layer "
                        + juce::String(i + 1) + ": " + result.getErrorMessage());
            }

            // NPNO / NSMP instruments are decoded (or mapped from the fast cache) here, outside the audio lock, like SF2:
            // doing it inside restoreLayerPaths() froze the audio callback and the UI for the whole read.
            PreparedPianos preparedPianos {};
            PreparedNordSamples preparedNordSamples {};
            std::array<juce::String, Sf2Engine::layerCount> preparedNordPaths;
            for (int i = 0; i < layerCountToRestore; ++i)
                if (stagedNordPaths[(size_t) i].isNotEmpty()
                    && stagedNordPaths[(size_t) i] == state.getProperty("sf2Layer" + juce::String(i + 1)).toString())
                {
                    preparedPianos[(size_t) i] = std::move(stagedPianos[(size_t) i]);
                    preparedNordSamples[(size_t) i] = std::move(stagedNordSamples[(size_t) i]);
                    preparedNordPaths[(size_t) i] = stagedNordPaths[(size_t) i];
                    stagedNordPaths[(size_t) i] = {};
                }
            phases.mark("sf2");
            prepareNordInstruments(state, layerCountToRestore, preparedPianos, preparedNordSamples, preparedNordPaths);
            phases.mark("npno-nsmp-lidos-agora");

            const juce::ScopedLock callbackLock(getCallbackLock());
            phases.mark("esperaLockAudio");
            // Keep an instrument already present in the same layer. Reloading
            // an unchanged SF2 (or decoding a Nord sample) can stall a Live Set
            // change for seconds, even when only its controls have changed.
            std::array<juce::String, Sf2Engine::layerCount> previousSourcePaths;
            std::array<int, Sf2Engine::layerCount> previousSourceTypes;
            for (int i = 0; i < Sf2Engine::layerCount; ++i)
            {
                previousSourceTypes[(size_t) i] = static_cast<int>(layerType(i));
                previousSourcePaths[(size_t) i] = soundFontPath(i);
            }
            // MIDI changes queued for the previous performance must not
            // overwrite the effects and volumes restored below on the next
            // audio block or editor timer tick.
            pendingMasterValue.store(-1.0f, std::memory_order_relaxed);
            for (auto& layer : pendingCCValues)
                for (auto& value : layer) value.store(-1.0f, std::memory_order_relaxed);
            for (auto& layer : realtimeCCValues)
                for (auto& value : layer) value.store(-1.0f, std::memory_order_relaxed);
            std::array<bool, Sf2Engine::layerCount> seenVisualLayers {};
            bool validVisualOrder = true;
            for (int position = 0; position < Sf2Engine::layerCount; ++position)
            {
                const auto layer = (int) state.getProperty("visualLayer" + juce::String(position), position);
                if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
                    || seenVisualLayers[(size_t) layer])
                {
                    validVisualOrder = false;
                    break;
                }
                seenVisualLayers[(size_t) layer] = true;
                visualLayerOrder[(size_t) position].store(layer, std::memory_order_relaxed);
            }
            if (!validVisualOrder)
                for (int position = 0; position < Sf2Engine::layerCount; ++position)
                    visualLayerOrder[(size_t) position].store(position, std::memory_order_relaxed);
            if (wrapperType != wrapperType_Standalone && state.hasProperty("sustainPedalInverted"))
                globalSustainInverted().store((bool) state.getProperty("sustainPedalInverted"));
            if (wrapperType != wrapperType_Standalone && state.hasProperty("globalTranspose"))
                globalTranspose().store(juce::jlimit(-12, 12, (int) state.getProperty("globalTranspose")));
            masterCC.store(juce::jlimit(-1, 119, (int) state.getProperty("masterLearnCC", -1)));
            masterCCChannel.store(juce::jlimit(-1, 16, (int) state.getProperty("masterLearnChannel", -1)));
            masterLearning.store(false);
            pendingMasterValue.store(-1.0f);
            activeMasterEqLearn.store(-1);
            activeSplitLearn.store(-1);
            pendingSplitNote.store(-1);
            for (int band = 0; band < 3; ++band)
            {
                masterEqCC[(size_t) band].store(juce::jlimit(-1, 119, (int) state.getProperty("masterEqLearnCC" + juce::String(band), -1)));
                masterEqCCChannel[(size_t) band].store(juce::jlimit(-1, 16, (int) state.getProperty("masterEqLearnChannel" + juce::String(band), -1)));
                pendingMasterEq[(size_t) band].store(-1.0f);
                realtimeMasterEq[(size_t) band].store(-1.0f);
            }
            if (state.hasProperty("uiMidiMap"))
                applyProgramUiMidiMap(state.getProperty("uiMidiMap").toString());
            else if (padStripUiMidiText.isNotEmpty() && wrapperType == wrapperType_Standalone)
                applyProgramUiMidiMap({});
            if (state.hasProperty("parameterMidiMap"))
            {
                for (size_t i = 0; i < genericMidiParams.size(); ++i)
                {
                    genericMidiCC[i].store(-1);
                    genericMidiChannel[i].store(-1);
                }
                for (const auto& entry : juce::StringArray::fromTokens(state.getProperty("parameterMidiMap").toString(), ";", ""))
                {
                    const auto eq = entry.indexOfChar('=');
                    const auto colon = entry.indexOfChar(':');
                    if (eq <= 0 || colon <= eq) continue;
                    const auto found = genericMidiIndex.find(entry.substring(0, eq));
                    if (found == genericMidiIndex.end()) continue;
                    genericMidiCC[(size_t) found->second].store(juce::jlimit(-1, 119, entry.substring(eq + 1, colon).getIntValue()));
                    genericMidiChannel[(size_t) found->second].store(juce::jlimit(-1, 16, entry.substring(colon + 1).getIntValue()));
                }
            }
            panicCC.store(juce::jlimit(-1, 119, (int) state.getProperty("panicLearnCC", -1)));
            panicCCChannel.store(juce::jlimit(-1, 16, (int) state.getProperty("panicLearnChannel", -1)));
            panicLearning.store(false);
            pendingPanic.store(false);
            panicCCArmed.store(true);
            const auto savedStateVersion = static_cast<int>(state.getProperty("stateVersion", 0));
            auto findParameterState = [&state](const juce::String& parameterId)
            {
                for (int child = 0; child < state.getNumChildren(); ++child)
                {
                    auto parameterState = state.getChild(child);
                    if (parameterState.getProperty("id").toString() == parameterId)
                        return parameterState;
                }
                return juce::ValueTree{};
            };
            auto readParameter = [&state, &findParameterState](const juce::String& parameterId,
                                                                float fallback)
            {
                if (auto parameterState = findParameterState(parameterId); parameterState.isValid())
                    return static_cast<float>(parameterState.getProperty("value", fallback));
                return static_cast<float>(state.getProperty(parameterId, fallback));
            };
            auto writeParameter = [&state, &findParameterState](const juce::String& parameterId,
                                                                 float value)
            {
                if (auto parameterState = findParameterState(parameterId); parameterState.isValid())
                    parameterState.setProperty("value", value, nullptr);
                else
                    state.setProperty(parameterId, value, nullptr);
            };

            if (savedStateVersion < 160)
            {
                const auto masterValue = readParameter("master", 80.0f);
                if (masterValue <= 1.0f) writeParameter("master", masterValue * 100.0f);
                for (int i = 0; i < Sf2Engine::layerCount; ++i)
                {
                    const auto prefix = "layer" + juce::String(i + 1);
                    const auto gainValue = readParameter(prefix + "Gain", 80.0f);
                    if (gainValue <= 1.0f) writeParameter(prefix + "Gain", gainValue * 100.0f);
                    // PAN was replaced by RELEASE in the 1.6.1 parameter set.
                    // Do not attempt to write the removed parameter while
                    // restoring older sessions.
                }
            }

            // Preview 1.6.0 could persist both the master and channel faders at
            // zero.  Repair that one known bad state once; later user changes
            // remain untouched because new saves carry stateVersion 161.
            if (savedStateVersion < 161)
            {
                if (readParameter("master", 80.0f) <= 0.0f)
                    writeParameter("master", 80.0f);
                for (int i = 0; i < Sf2Engine::layerCount; ++i)
                {
                    const auto gainId = "layer" + juce::String(i + 1) + "Gain";
                    if (readParameter(gainId, 80.0f) <= 0.0f)
                        writeParameter(gainId, 80.0f);
                }
            }
            // Programs from before layer mute became a saved parameter need
            // an explicit default entry; a previously loaded muted state must
            // not leak into a legacy performance.
            for (int i = 0; i < Sf2Engine::layerCount; ++i)
            {
                const auto prefix = "layer" + juce::String(i + 1);
                if(!findParameterState(prefix+"Pan").isValid())writeParameter(prefix+"Pan",0.f);
                pendingTimbreSteps[(size_t)i].store(0);
                pendingLibraryPaths[(size_t)i].clear();
                timbreLibraryCategories[(size_t)i].clear();
                for(auto& pressed:timbreCCPressed[(size_t)i])pressed.store(false);
                const auto muteId = "layer" + juce::String(i + 1) + "Muted";
                if (!findParameterState(muteId).isValid())
                {
                    juce::ValueTree muteState("PARAM");
                    muteState.setProperty("id", muteId, nullptr);
                    muteState.setProperty("value", 0.0f, nullptr);
                    state.addChild(muteState, -1, nullptr);
                }
                // Same for OFF: a program saved before it existed must switch every layer on.
                const auto offId = "layer" + juce::String(i + 1) + "Off";
                if (!findParameterState(offId).isValid())
                {
                    juce::ValueTree offState("PARAM");
                    offState.setProperty("id", offId, nullptr);
                    offState.setProperty("value", 0.0f, nullptr);
                    state.addChild(offState, -1, nullptr);
                }

                // The factory-preset marker was added after older saved
                // performances. Give those files an explicit "custom/none"
                // value so the currently selected performance cannot leak
                // this UI state into them when a preset is switched.
                const auto presetId = "layer" + juce::String(i + 1) + "ReverbPreset";
                if (!findParameterState(presetId).isValid())
                {
                    juce::ValueTree presetState("PARAM");
                    presetState.setProperty("id", presetId, nullptr);
                    presetState.setProperty("value", -1.0f, nullptr);
                    state.addChild(presetState, -1, nullptr);
                }

                // Old performances did not store ADSR Decay/Sustain. Restore
                // their neutral values instead of inheriting the prior song.
                for (const auto& setting : { std::pair { "Decay", 0.0f },
                                             std::pair { "SustainLevel", 100.0f } })
                {
                    const auto id = "layer" + juce::String(i + 1) + setting.first;
                    if (!findParameterState(id).isValid())
                    {
                        juce::ValueTree parameterState("PARAM");
                        parameterState.setProperty("id", id, nullptr);
                        parameterState.setProperty("value", setting.second, nullptr);
                        state.addChild(parameterState, -1, nullptr);
                    }
                }

                const auto type = static_cast<int>(state.getProperty(
                    "layerType" + juce::String(i + 1), static_cast<int>(LayerType::sf2)));
                const auto modulationId = prefix + "ModulationEnabled";
                if (!findParameterState(modulationId).isValid())
                {
                    juce::ValueTree modulationState("PARAM");
                    modulationState.setProperty("id", modulationId, nullptr);
                    modulationState.setProperty("value", (type == static_cast<int>(LayerType::hammond) || type == static_cast<int>(LayerType::electricPiano)) ? 1.0f : 0.0f, nullptr);
                    state.addChild(modulationState, -1, nullptr);
                }

                const auto pitchBendId = prefix + "PitchBendEnabled";
                if (!findParameterState(pitchBendId).isValid())
                {
                    juce::ValueTree pitchBendState("PARAM");
                    pitchBendState.setProperty("id", pitchBendId, nullptr);
                    pitchBendState.setProperty("value", 1.0f, nullptr);
                    state.addChild(pitchBendState, -1, nullptr);
                }

            }
            state.setProperty("stateVersion", 174, nullptr);
            // Older performances must restore the previously implicit ON
            // state, even after a newer performance disabled the limiter.
            if (!findParameterState("limiterEnabled").isValid())
            {
                juce::ValueTree enabledState("PARAM");
                enabledState.setProperty("id", "limiterEnabled", nullptr);
                enabledState.setProperty("value", 1.0f, nullptr);
                state.addChild(enabledState, -1, nullptr);
            }
            // The master EQ used to be always in the signal path; the new
            // bypass switch defaults to off. A saved performance that predates
            // the switch and has any EQ stage away from its neutral position
            // must keep sounding the same, so it restores with the EQ enabled.
            if (!findParameterState("masterEqEnabled").isValid())
            {
                const auto savedValue = [&findParameterState](const char* id, float fallback)
                {
                    const auto saved = findParameterState(id);
                    return saved.isValid() ? static_cast<float>(saved.getProperty("value", fallback))
                                           : fallback;
                };
                const auto shapedEq = savedValue("masterEqLowCut", 20.0f) > 20.5f
                    || std::abs(savedValue("masterEqLow", 0.0f)) > 0.0001f
                    || std::abs(savedValue("masterEqMid", 0.0f)) > 0.0001f
                    || std::abs(savedValue("masterEqHigh", 0.0f)) > 0.0001f
                    || savedValue("masterEqHighCut", 20000.0f) < 19950.0f;
                juce::ValueTree eqEnabledState("PARAM");
                eqEnabledState.setProperty("id", "masterEqEnabled", nullptr);
                eqEnabledState.setProperty("value", shapedEq ? 1.0f : 0.0f, nullptr);
                state.addChild(eqEnabledState, -1, nullptr);
            }
            // Discard parameters that no longer exist while retaining all
            // instrument and layer data from older saved performances.
            for (int childIndex = state.getNumChildren(); --childIndex >= 0;)
            {
                const auto child = state.getChild(childIndex);
                if (child.hasType("PARAM")
                    && parameters.getParameter(child.getProperty("id").toString()) == nullptr)
                    state.removeChild(childIndex, nullptr);
            }
            phases.mark("preparoEstado");
            parameters.replaceState(state);
            phases.mark("replaceState");
            // The pad strip is global in the standalone and across program changes: only a DAW project (plug-in
            // host state) restores its own copy.
            const bool globalPads = wrapperType == wrapperType_Standalone || applyingProgramState;
            for(int layer=0;layer<Sf2Engine::layerCount;++layer)
            {
                juce::ValueTree saved;
                for(const auto& child:state)if(child.hasType("ContinuousPads") && (int)child.getProperty("layer",-1)==layer){saved=child;break;}
                const bool savedAsPadLayer = static_cast<int>(state.getProperty(
                    "layerType" + juce::String(layer + 1), 0)) == static_cast<int>(LayerType::continuousPads);
                // Other layers never get pad files from the performance (older files carry stale ones).
                continuousPads(layer).restore(savedAsPadLayer ? saved : juce::ValueTree{}, savedAsPadLayer, true, true);
            }
            if (!globalPads)
            {
                juce::ValueTree strip;
                for (const auto& child : state) if (child.hasType("PadStrip")) { strip = child; break; }
                padStripBank.restore(strip, false, true, true);
                padStripVolume.store(juce::jlimit(0.0f, 100.0f, (float) strip.getProperty("volume", 80.0f)));
                padStripCutoff.store(juce::jlimit(0.0f, 100.0f, (float) strip.getProperty("cutoff", 100.0f)));
                ensurePadStripLoaded();
            }
            for (int pad = 0; pad < drumPadCount; ++pad)
            {
                auto& drumPad = drumPads[(size_t) pad];
                const auto savedCC = static_cast<int>(state.getProperty(
                    "drumPadCC" + juce::String(pad + 1), -1));
                drumPad.midiCC.store(savedCC == 64 || savedCC >= 120 ? -1 : savedCC,
                                     std::memory_order_release);
                drumPad.midiNote.store(static_cast<int>(state.getProperty(
                    "drumPadNote" + juce::String(pad + 1), -1)), std::memory_order_release);
                drumPad.volume.store(juce::jlimit(0.0f, 1.0f, static_cast<float>(state.getProperty(
                    "drumPadVolume" + juce::String(pad + 1), 1.0f))), std::memory_order_release);
                drumPad.learning.store(false, std::memory_order_release);
                const auto path = state.getProperty(
                    "drumPadPath" + juce::String(pad + 1)).toString();
                if (path.isNotEmpty())
                {
                    if (loadDrumPad(pad, juce::File(path)).failed())
                    {
                        const juce::ScopedLock padLock(drumPadLock);
                        drumPad.audio.setSize(0, 0);
                        drumPad.path.clear();
                        drumPad.position.store(-1, std::memory_order_release);
                    }
                }
                else
                {
                    const juce::ScopedLock padLock(drumPadLock);
                    drumPad.audio.setSize(0, 0);
                    drumPad.path.clear();
                    drumPad.position.store(-1, std::memory_order_release);
                }
            }
            for (int i = 0; i < Sf2Engine::layerCount; ++i)
            {
                auto savedType = juce::jlimit(0, 10, static_cast<int>(state.getProperty(
                    "layerType" + juce::String(i + 1), static_cast<int>(LayerType::sf2))));
                // Programs created by older releases may contain VST layers.
                // They are restored as empty SF2 layers rather than loading a
                // third-party instrument in the new SF2/DX7-only application.
                if (savedType == static_cast<int>(LayerType::vst))
                    savedType = static_cast<int>(LayerType::sf2);
                const auto savedSourcePath = state.getProperty(
                    "sf2Layer" + juce::String(i + 1)).toString();
                // Older test builds stored Nord files under the SF2 layer type.
                // Promote those paths to the dedicated type when reopening them.
                if (savedType == static_cast<int>(LayerType::sf2)
                    && ClassicSoundFile::isPianoFile(juce::File(savedSourcePath)))
                    savedType = static_cast<int>(LayerType::nord);
                if (savedType == static_cast<int>(LayerType::sf2)
                    && ClassicSoundFile::isSampleFile(juce::File(savedSourcePath)))
                    savedType = static_cast<int>(LayerType::nordSample);
                const bool keepLoadedSource = savedSourcePath.isNotEmpty()
                    && previousSourceTypes[(size_t) i] == savedType
                    && previousSourcePaths[(size_t) i] == savedSourcePath;
                layerTypes[(size_t) i].store(savedType, std::memory_order_relaxed);
                savedPaths[(size_t) i] = (savedType == static_cast<int>(LayerType::sf2)
                                          || savedType == static_cast<int>(LayerType::nord)
                                          || savedType == static_cast<int>(LayerType::nordSample))
                    ? savedSourcePath : juce::String{};
                savedSf2Banks[(size_t) i] = juce::jlimit(0, 16383, static_cast<int>(
                    state.getProperty("sf2Bank" + juce::String(i + 1), 0)));
                savedSf2Programs[(size_t) i] = juce::jlimit(0, 127, static_cast<int>(
                    state.getProperty("sf2Program" + juce::String(i + 1), 0)));
                const auto externalPath = savedType == static_cast<int>(LayerType::vst)
                    ? state.getProperty("externalInstrument" + juce::String(i + 1)).toString() : juce::String{};
                const auto externalStateText = state.getProperty(
                    "externalInstrumentState" + juce::String(i + 1)).toString();
                juce::MemoryBlock externalState;
                externalState.fromBase64Encoding(externalStateText);

                // Do not destroy/recreate an already loaded VST merely because
                // a Classic Player program is selected. Some instruments,
                // including Pianoteq, keep native window resources that are
                // invalidated by this unnecessary recreation.
                const auto keepLoadedInstrument = externalPath.isNotEmpty()
                    && supportsExternalInstruments()
                    && externalInstruments[(size_t) i].isLoaded()
                    && externalInstruments[(size_t) i].getPath() == externalPath;

                if (!keepLoadedInstrument)
                {
                    externalInstruments[(size_t) i].unload();
                    if (externalPath.isNotEmpty() && supportsExternalInstruments())
                    {
                        const auto result = externalInstruments[(size_t) i].loadInstrument(
                            juce::File(externalPath), currentSampleRate, currentBlockSize);
                        if (result.failed())
                            juce::Logger::writeToLog("Não foi possível restaurar instrumento externo: "
                                                     + result.getErrorMessage());
                    }
                }

                if (externalInstruments[(size_t) i].isLoaded())
                {
                    engine.unloadSoundFont(i);
                    nordSampleEngine.unload(i);
                    nordLoaded[(size_t) i].store(false, std::memory_order_release);
                    sampleEngine.unload(i);
                    savedPaths[(size_t) i].clear();
                    if (externalState.getSize() > 0)
                        externalInstruments[(size_t) i].restoreState(externalState);
                }
                else
                {
                    // A program may have fewer layers than the previously
                    // loaded one. Clear the old SoundFont now; restoreLayerPaths()
                    // below will load only the files explicitly stored by the
                    // selected program.
                    if (!keepLoadedSource)
                    {
                        // Keep the old synth alive until the prepared SF2 is
                        // atomically installed. Unloading here invalidates its
                        // generation token and defeats the off-lock load.
                        if (preparedSoundFonts[(size_t) i] == nullptr)
                            engine.unloadSoundFont(i);
                        sampleEngine.unload(i);
                        nordSampleEngine.unload(i);
                        nordLoaded[(size_t) i].store(false, std::memory_order_release);
                    }
                }
                dx7Engine.unload(i);
                if (savedType == static_cast<int>(LayerType::dx7))
                {
                    const auto dx7Path = state.getProperty("dx7Layer" + juce::String(i + 1)).toString();
                    if (dx7Path.isNotEmpty())
                    {
                        const auto result = dx7Engine.loadSysEx(i, juce::File(dx7Path));
                        if (result.failed()) juce::Logger::writeToLog("Não foi possível restaurar DX7: " + result.getErrorMessage());
                        else
                        {
                            for (int patch = 0; patch < Dx7Engine::maxPatches; ++patch)
                            {
                                const auto hex = state.getProperty("dx7Edit" + juce::String(i + 1) + "_" + juce::String(patch)).toString();
                                if (hex.isNotEmpty()) dx7Engine.applyEditedPatchHex(i, patch, hex);
                            }
                            dx7Engine.selectPatch(i, static_cast<int>(state.getProperty(
                                "dx7Patch" + juce::String(i + 1), 0)));
                        }
                    }
                }
                hammondEngine.unload(i); electricPianoEngine.unload(i);
                electricPianoLayerConfigs[(size_t)i] = {};
                for(const auto& child:state)
                    if(child.hasType("ElectricPiano") && (int)child.getProperty("layer",-1)==i)
                        electricPianoLayerConfigs[(size_t)i]=ElectricPianoEngine::restore(child);
                hammondLayerConfigs[(size_t)i] = HammondEngine::Config{};
                for(const auto child : state)
                    if(child.hasType("Hammond") && (int)child.getProperty("layer",-1)==i)
                        hammondLayerConfigs[(size_t)i] = HammondEngine::restore(child);
                nordOrganEngine.unload(i);
                nordOrganLayerConfigs[(size_t)i] = NordOrganEngine::Config{};
                for (const auto child : state)
                    if (child.hasType("NordOrgan") && (int)child.getProperty("layer", -1) == i)
                        nordOrganLayerConfigs[(size_t)i] = NordOrganEngine::restore(child);
                auto analog = AnalogSynthEngine::Config{};
                const auto analogKey = juce::String(i + 1);
                analog.oscillator1Wave = static_cast<AnalogSynthEngine::Waveform>(juce::jlimit(
                    0, 5, static_cast<int>(state.getProperty("analogOsc1Wave" + analogKey, static_cast<int>(analog.oscillator1Wave)))));
                analog.oscillator2Wave = static_cast<AnalogSynthEngine::Waveform>(juce::jlimit(
                    0, 5, static_cast<int>(state.getProperty("analogOsc2Wave" + analogKey, static_cast<int>(analog.oscillator2Wave)))));
                analog.oscillator3Wave = static_cast<AnalogSynthEngine::Waveform>(juce::jlimit(
                    0, 5, static_cast<int>(state.getProperty("analogOsc3Wave" + analogKey, static_cast<int>(analog.oscillator3Wave)))));
                analog.oscillator1Level = static_cast<float>(state.getProperty("analogOsc1Level" + analogKey, analog.oscillator1Level));
                analog.oscillator2Level = static_cast<float>(state.getProperty("analogOsc2Level" + analogKey, analog.oscillator2Level));
                analog.oscillator3Level = static_cast<float>(state.getProperty("analogOsc3Level" + analogKey, analog.oscillator3Level));
                analog.oscillator2Semitones = static_cast<float>(state.getProperty("analogOsc2Semitones" + analogKey, analog.oscillator2Semitones));
                analog.oscillator3Semitones = static_cast<float>(state.getProperty("analogOsc3Semitones" + analogKey, analog.oscillator3Semitones));
                analog.noiseLevel = static_cast<float>(state.getProperty("analogNoise" + analogKey, analog.noiseLevel));
                analog.cutoff = static_cast<float>(state.getProperty("analogCutoff" + analogKey, analog.cutoff));
                analog.resonance = static_cast<float>(state.getProperty("analogResonance" + analogKey, analog.resonance));
                analog.filterEnvelopeAmount = static_cast<float>(state.getProperty("analogFilterEnv" + analogKey, analog.filterEnvelopeAmount));
                analog.ampAttackMs = static_cast<float>(state.getProperty("analogAmpAttack" + analogKey, analog.ampAttackMs));
                analog.ampDecayMs = static_cast<float>(state.getProperty("analogAmpDecay" + analogKey, analog.ampDecayMs));
                analog.ampSustain = static_cast<float>(state.getProperty("analogAmpSustain" + analogKey, analog.ampSustain));
                analog.ampReleaseMs = static_cast<float>(state.getProperty("analogAmpRelease" + analogKey, analog.ampReleaseMs));
                analog.filterAttackMs = static_cast<float>(state.getProperty("analogFilterAttack" + analogKey, analog.filterAttackMs));
                analog.filterDecayMs = static_cast<float>(state.getProperty("analogFilterDecay" + analogKey, analog.filterDecayMs));
                analog.filterSustain = static_cast<float>(state.getProperty("analogFilterSustain" + analogKey, analog.filterSustain));
                analog.filterReleaseMs = static_cast<float>(state.getProperty("analogFilterRelease" + analogKey, analog.filterReleaseMs));
                analog.lfoRateHz = static_cast<float>(state.getProperty("analogLfoRate" + analogKey, analog.lfoRateHz));
                analog.lfoToPitch = static_cast<float>(state.getProperty("analogLfoPitch" + analogKey, analog.lfoToPitch));
                analog.lfoToFilter = static_cast<float>(state.getProperty("analogLfoFilter" + analogKey, analog.lfoToFilter));
                analog.glideMs = static_cast<float>(state.getProperty("analogGlideMs" + analogKey, analog.glideMs));
                analog.monophonic = state.getProperty("analogMonophonic" + analogKey, analog.monophonic);
                analog.oscillator1Semitones = static_cast<float>(state.getProperty("analogOsc1Semitones" + analogKey, analog.oscillator1Semitones));
                analog.oscillator1FineCents = static_cast<float>(state.getProperty("analogOsc1Fine" + analogKey, analog.oscillator1FineCents));
                analog.oscillator2FineCents = static_cast<float>(state.getProperty("analogOsc2Fine" + analogKey, analog.oscillator2FineCents));
                analog.oscillator3FineCents = static_cast<float>(state.getProperty("analogOsc3Fine" + analogKey, analog.oscillator3FineCents));
                analog.oscillator1Enabled = state.getProperty("analogOsc1Enabled" + analogKey, analog.oscillator1Enabled);
                analog.oscillator2Enabled = state.getProperty("analogOsc2Enabled" + analogKey, analog.oscillator2Enabled);
                analog.oscillator3Enabled = state.getProperty("analogOsc3Enabled" + analogKey, analog.oscillator3Enabled);
                analog.pinkNoise = state.getProperty("analogPinkNoise" + analogKey, analog.pinkNoise);
                analog.mixerDrive = static_cast<float>(state.getProperty("analogMixerDrive" + analogKey, analog.mixerDrive));
                analog.filterKeyboardTracking = static_cast<float>(state.getProperty("analogKeyTrack" + analogKey, analog.filterKeyboardTracking));
                analog.filterDrive = static_cast<float>(state.getProperty("analogFilterDrive" + analogKey, analog.filterDrive));
                analog.modWheelToPitch = static_cast<float>(state.getProperty("analogModWheelPitch" + analogKey, analog.modWheelToPitch));
                analog.modWheelToFilter = static_cast<float>(state.getProperty("analogModWheelFilter" + analogKey, analog.modWheelToFilter));
                analog.ampDecaySwitch = state.getProperty("analogAmpDecaySwitch" + analogKey, analog.ampDecaySwitch);
                analog.browserCompatible = state.getProperty("analogBrowserCompatible" + analogKey, false);
                analog.nordSynthType = juce::jlimit(0, 3, (int)state.getProperty("analogNordSynthType" + analogKey, 0));
                analog.nordTimbre = (int)state.getProperty("analogNordTimbre" + analogKey, 0);
                analog.nordOscControl = juce::jlimit(0.0f, 127.0f,
                    (float) state.getProperty("analogNordOscControl" + analogKey, 64.0f));
                analog.nordOscEnvelopeAmount = juce::jlimit(-1.0f, 1.0f,
                    (float) state.getProperty("analogNordOscEnvelopeAmount" + analogKey, 0.0f));
                analog.nordRetriggerSameNote = state.getProperty("analogNordRetriggerSameNote" + analogKey, false);

                auto config = engine.getConfig(i);
                config.midiChannel = juce::jlimit(0, 16, static_cast<int>(
                    state.getProperty("midiChannel" + juce::String(i),
                        savedType == static_cast<int>(LayerType::drumPads) ? 10 : 0)));
                config.outputBus=LayerMix::validOutput((int)state.getProperty("layerOutput"+juce::String(i+1),0));
                analogPresetIndices[(size_t)i]=juce::jlimit(-1,31,(int)state.getProperty("analogPresetIndex"+juce::String(i+1),-1));
                config.pan=realtimeLayerParameters[(size_t)i].Pan->load()/100.f;
                config.mixDestination=nullptr;
                config.lowNote = state.getProperty("low" + juce::String(i), 0);
                config.highNote = state.getProperty("high" + juce::String(i), 127);
                config.lowVelocity = juce::jlimit(1, 127, (int) state.getProperty(
                    "velocityLow" + juce::String(i), 1));
                config.highVelocity = juce::jlimit(config.lowVelocity, 127, (int) state.getProperty(
                    "velocityHigh" + juce::String(i), 127));
                config.octave = state.getProperty("octave" + juce::String(i), 0);
                config.polyphony = savedType == static_cast<int>(LayerType::analog)
                    ? AnalogSynthEngine::voicesPerLayer
                    : juce::jlimit(64, Sf2Engine::maxPolyphonyPerLayer,
                        static_cast<int>(state.getProperty("polyphony" + juce::String(i),
                                                           Sf2Engine::polyphonyPerLayer)));
                config.velocityCurve = state.getProperty("velocityCurve" + juce::String(i), 0);
                config.velocityEditorMode = juce::jlimit(0, 1, (int) state.getProperty(
                    "velocityEditorMode" + juce::String(i), 0));
                config.velocityOutputMin = juce::jlimit(1, 127, (int) state.getProperty(
                    "velocityOutputMin" + juce::String(i), 1));
                config.velocityOutputMax = juce::jlimit(config.velocityOutputMin, 127, (int) state.getProperty(
                    "velocityOutputMax" + juce::String(i), 127));
                config.velocitySlope = juce::jlimit(-100.0f, 100.0f, (float) state.getProperty(
                    "velocitySlope" + juce::String(i), 0.0f));
                const auto encodedVelocityTable = state.getProperty("velocityTable" + juce::String(i)).toString();
                config.velocityTable = linearVelocityTable();
                juce::MemoryBlock velocityBytes;
                if (velocityBytes.fromBase64Encoding(encodedVelocityTable)
                    && velocityBytes.getSize() == config.velocityTable.size())
                {
                    const auto* values = static_cast<const std::uint8_t*>(velocityBytes.getData());
                    for (int value = 1; value < 128; ++value)
                        config.velocityTable[(size_t) value] = static_cast<std::uint8_t>(
                            juce::jlimit(1, 127, (int) values[value]));
                }
                config.velocityCalibrationEnabled = state.getProperty(
                    "velocityCalibrated" + juce::String(i), false);
                config.velocitySoftInput = juce::jlimit(1, 119, static_cast<int>(state.getProperty(
                    "velocitySoftInput" + juce::String(i), 20)));
                config.velocityMidInput = juce::jlimit(2, 126, static_cast<int>(state.getProperty(
                    "velocityMidInput" + juce::String(i), 64)));
                config.velocityHardInput = juce::jlimit(3, 127, static_cast<int>(state.getProperty(
                    "velocityHardInput" + juce::String(i), 108)));
                config.velocityCurve = juce::jlimit(0,
                    4,
                    config.velocityCurve);
                config.velocitySensitivityOff = static_cast<bool>(state.getProperty(
                    "velocitySensitivityOff" + juce::String(i), false));
                config.pianoTimbre = juce::jlimit(-1, 2, static_cast<int>(state.getProperty(
                    "pianoTimbre" + juce::String(i + 1), config.pianoTimbre)));
                config.pianoDecaySeconds = juce::jlimit(3.0f, 15.0f, static_cast<float>(
                    state.getProperty("pianoDecaySeconds" + juce::String(i + 1), 15.0f)));
                config.pianoSoftRelease = static_cast<bool>(state.getProperty(
                    "pianoSoftRelease" + juce::String(i + 1), false));
                config.pianoDynamicCompression = juce::jlimit(0, 3, static_cast<int>(state.getProperty(
                    "pianoDynamicCompression" + juce::String(i + 1), 0)));
                config.pianoTimbreFloor = juce::jlimit(1, 127, static_cast<int>(state.getProperty(
                    "pianoTimbreFloor" + juce::String(i + 1), 1)));
                config.pianoPedalResonance = static_cast<bool>(state.getProperty(
                    "pianoPedalResonance" + juce::String(i + 1), false));
                // Performances saved before the piano model existed have no value stored: they get the new
                // model too (volume range and per-key decay). A value that was saved is kept as saved.
                config.pianoDynamicsExponent = juce::jlimit(1.0f, 3.0f, static_cast<float>(state.getProperty(
                    "pianoDynamicsExponent" + juce::String(i + 1), 2.2f)));
                config.pianoNaturalDecay = static_cast<bool>(state.getProperty(
                    "pianoNaturalDecay" + juce::String(i + 1), true));
                // Programs saved before the reference model get it too (velocity law, level, release); a value
                // that was saved is kept as saved.
                config.pianoReferenceModel = static_cast<bool>(state.getProperty(
                    "pianoReferenceModel" + juce::String(i + 1), true));
                config.pianoLongRelease = static_cast<bool>(state.getProperty(
                    "pianoLongRelease" + juce::String(i + 1), false));
                config.pianoStringRes = static_cast<bool>(state.getProperty(
                    "pianoStringRes" + juce::String(i + 1), false));
                const auto savedPianoPath = state.getProperty("sf2Layer" + juce::String(i + 1)).toString();
                const auto uprightReleaseDefault = savedPianoPath.containsIgnoreCase("upright");
                config.pianoReleaseSamplesEnabled = static_cast<bool>(state.getProperty(
                    "pianoReleaseSamplesEnabled" + juce::String(i + 1), uprightReleaseDefault));
                const auto fxKey = juce::String(i + 1);
                config.nordFx.tremoloMix = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordTremoloMix" + fxKey, 0.0f));
                config.nordFx.tremoloRate = juce::jlimit(0.2f, 12.0f, (float) state.getProperty("nordTremoloRate" + fxKey, 4.0f));
                config.nordFx.flangerMix = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordFlangerMix" + fxKey, 0.0f));
                config.nordFx.flangerRate = juce::jlimit(0.05f, 5.0f, (float) state.getProperty("nordFlangerRate" + fxKey, 0.35f));
                config.nordSplit.lowPoint = juce::jlimit(-1, 127, (int) state.getProperty("nordSplitLowPoint" + fxKey, -1));
                config.nordSplit.highPoint = juce::jlimit(-1, 127, (int) state.getProperty("nordSplitHighPoint" + fxKey, -1));
                config.nordSplit.lowWidth = juce::jlimit(0, 12, (int) state.getProperty("nordSplitLowWidth" + fxKey, 0));
                config.nordSplit.highWidth = juce::jlimit(0, 12, (int) state.getProperty("nordSplitHighWidth" + fxKey, 0));
                config.nordMorph.volume.wheel = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphVolumeWheel" + fxKey, 0.0f));
                config.nordMorph.volume.pressure = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphVolumePressure" + fxKey, 0.0f));
                config.nordMorph.volume.pedal = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphVolumePedal" + fxKey, 0.0f));
                config.nordMorph.cutoff.wheel = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphCutoffWheel" + fxKey, 0.0f));
                config.nordMorph.cutoff.pressure = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphCutoffPressure" + fxKey, 0.0f));
                config.nordMorph.cutoff.pedal = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty("nordMorphCutoffPedal" + fxKey, 0.0f));
                const auto restoreMorphDepths = [&state, &fxKey](NordMorphSettings& morph)
                {
                const std::array<std::pair<const char*, NordMorphDepth*>, 32> depths {{
                        { "nordMorphTremoloAmount", &morph.tremoloAmount }, { "nordMorphTremoloRate", &morph.tremoloRate },
                        { "nordMorphFlangerAmount", &morph.flangerAmount }, { "nordMorphFlangerRate", &morph.flangerRate },
                        { "nordMorphChorusAmount", &morph.chorusAmount }, { "nordMorphChorusRate", &morph.chorusRate },
                        { "nordMorphModulationAmount", &morph.modulationAmount }, { "nordMorphModulationRate", &morph.modulationRate },
                        { "nordMorphDelayMix", &morph.delayMix }, { "nordMorphDelayFeedback", &morph.delayFeedback },
                        { "nordMorphDelayRate", &morph.delayRate }, { "nordMorphAmpDrive", &morph.ampDrive },
                        { "nordMorphAmpMidFrequency", &morph.ampMidFrequency },
                        { "nordMorphReverb", &morph.reverb }, { "nordMorphSynthResonance", &morph.synthResonance },
                        { "nordMorphSynthFilterEnvelope", &morph.synthFilterEnvelope }, { "nordMorphSynthLfoAmount", &morph.synthLfoAmount },
                        { "nordMorphSynthLfoRate", &morph.synthLfoRate },
                        { "nordMorphSynthOscControl", &morph.synthOscControl },
                        { "nordMorphSynthOscEnvelope", &morph.synthOscEnvelope },
                        { "nordMorphArpRate", &morph.arpRate }, { "nordMorphArpRange", &morph.arpRange },
                        { "nordMorphLeslieSpeed", &morph.leslieSpeed },
                        { "nordMorphDrawbar1", &morph.drawbars[0] }, { "nordMorphDrawbar2", &morph.drawbars[1] },
                        { "nordMorphDrawbar3", &morph.drawbars[2] }, { "nordMorphDrawbar4", &morph.drawbars[3] },
                        { "nordMorphDrawbar5", &morph.drawbars[4] }, { "nordMorphDrawbar6", &morph.drawbars[5] },
                        { "nordMorphDrawbar7", &morph.drawbars[6] }, { "nordMorphDrawbar8", &morph.drawbars[7] },
                        { "nordMorphDrawbar9", &morph.drawbars[8] }
                    }};
                    for (const auto& item : depths)
                    {
                        const auto prefix = juce::String(item.first);
                        item.second->wheel = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty(prefix + "Wheel" + fxKey, 0.0f));
                        item.second->pressure = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty(prefix + "Pressure" + fxKey, 0.0f));
                        item.second->pedal = juce::jlimit(-1.0f, 1.0f, (float) state.getProperty(prefix + "Pedal" + fxKey, 0.0f));
                    }
                };
                restoreMorphDepths(config.nordMorph);
                config.nordFx.modulationType = juce::jlimit(0, 4, (int) state.getProperty("nordModulationType" + fxKey, 0));
                config.nordFx.modulationMix = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordModulationMix" + fxKey, 0.0f));
                config.nordFx.modulationRate = juce::jlimit(0.05f, 12.0f, (float) state.getProperty("nordModulationRate" + fxKey, 0.8f));
                config.nordFx.chorusMix = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordChorusMix" + fxKey, 0.0f));
                config.nordFx.chorusRate = juce::jlimit(0.05f, 5.0f, (float) state.getProperty("nordChorusRate" + fxKey, 0.8f));
                config.nordFx.chorusDepth = juce::jlimit(0.0f, 20.0f, (float) state.getProperty("nordChorusDepth" + fxKey, 8.0f));
                config.nordFx.delayMix = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordDelayMix" + fxKey, 0.0f));
                config.nordFx.delayBpm = juce::jlimit(40.0f, 240.0f, (float) state.getProperty("nordDelayBpm" + fxKey, 120.0f));
                config.nordFx.delayFeedback = juce::jlimit(0.0f, 80.0f, (float) state.getProperty("nordDelayFeedback" + fxKey, 30.0f));
                config.nordFx.delayRate = juce::jlimit(0.0f, 1.0f, (float) state.getProperty("nordDelayRate" + fxKey, 0.0f));
                config.nordFx.delaySync = static_cast<bool>(state.getProperty("nordDelaySync" + fxKey, false));
                config.nordFx.delayPingPong = static_cast<bool>(state.getProperty("nordDelayPingPong" + fxKey, false));
                config.nordFx.delayAnalog = static_cast<bool>(state.getProperty("nordDelayAnalog" + fxKey, false));
                config.nordFx.delayFeedbackFilter = juce::jlimit(0, 3, (int) state.getProperty("nordDelayFeedbackFilter" + fxKey, 0));
                config.nordFx.ampEnabled = static_cast<bool>(state.getProperty("nordAmpEnabled" + fxKey, false));
                config.nordFx.ampModel = juce::jlimit(0, 2, (int) state.getProperty("nordAmpModel" + fxKey, 0));
                config.nordFx.ampDrive = juce::jlimit(0.0f, 100.0f, (float) state.getProperty("nordAmpDrive" + fxKey, 0.0f));
                config.nordArp.enabled = static_cast<bool>(state.getProperty("nordArpEnabled" + fxKey, false));
                config.nordArp.mode = juce::jlimit(0, 2, (int) state.getProperty("nordArpMode" + fxKey, 0));
                config.nordArp.direction = juce::jlimit(0, 3, (int) state.getProperty("nordArpDirection" + fxKey, 0));
                config.nordArp.zigZag = static_cast<bool>(state.getProperty("nordArpZigZag" + fxKey, false));
                config.nordArp.syncToClock = static_cast<bool>(state.getProperty("nordArpSync" + fxKey, false));
                config.nordArp.keyboardSync = static_cast<bool>(state.getProperty("nordArpKeyboardSync" + fxKey, false));
                config.nordArp.rate = juce::jlimit(0.0f, 1.0f, (float) state.getProperty("nordArpRate" + fxKey, 0.0f));
                config.nordArp.bpm = juce::jlimit(30.0f, 300.0f, (float) state.getProperty("nordArpBpm" + fxKey, 120.0f));
                config.nordArp.rangeSemitones = juce::jlimit(0, 48, (int) state.getProperty("nordArpRange" + fxKey, 0));
                config.nordArp.gate = juce::jlimit(0.0f, 1.0f, (float) state.getProperty("nordArpGate" + fxKey, 0.75f));
                config.nordArp.patternEnabled = static_cast<bool>(state.getProperty("nordArpPatternEnabled" + fxKey, false));
                config.nordArp.patternLength = juce::jlimit(1, 16, (int) state.getProperty("nordArpPatternLength" + fxKey, 16));
                const auto restoreArpArray = [&state, &fxKey](const juce::String& name, void* destination, size_t length)
                {
                    juce::MemoryBlock bytes;
                    if (bytes.fromBase64Encoding(state.getProperty(name + fxKey).toString())
                        && bytes.getSize() == length)
                        std::memcpy(destination, bytes.getData(), length);
                };
                config.nordArp.patternDuration.fill(0);
                config.nordArp.patternAccent.fill(0);
                config.nordArp.patternPan.fill(0);
                restoreArpArray("nordArpPatternDuration", config.nordArp.patternDuration.data(), config.nordArp.patternDuration.size());
                restoreArpArray("nordArpPatternAccent", config.nordArp.patternAccent.data(), config.nordArp.patternAccent.size());
                restoreArpArray("nordArpPatternPan", config.nordArp.patternPan.data(), config.nordArp.patternPan.size());
                // State created before the separate Portamento mode used the
                // legacy "mono" property. Preserve it as Mono Legato rather
                // than silently changing the player's selected mode.
                config.mono = state.getProperty("mono" + juce::String(i), false);
                config.portamento = state.getProperty("portamento" + juce::String(i), false);
                config.sustainEnabled = state.getProperty("sustain" + juce::String(i), true);
                config.highPassHz = juce::jlimit(20.0f, 1000.0f, static_cast<float>(state.getProperty("highPassHz" + juce::String(i), 20.0f)));
                config.lowPassHz = juce::jlimit(1000.0f, 20000.0f, static_cast<float>(state.getProperty("lowPassHz" + juce::String(i), 20000.0f)));
                engine.setConfig(i, config);
                analog.routing = config;
                analogLayerConfigs[(size_t) i] = analog;
                if (savedType != static_cast<int>(LayerType::analog))
                    analogSynthEngine.unload(i);
                setLayerMidiDevice(i, state.getProperty("midiDevice" + juce::String(i)).toString());
                for (int target = 0; target < learnTargetCount; ++target)
                {
                    const auto restoredCC = static_cast<int>(state.getProperty(
                        "learn" + juce::String(i) + "_" + juce::String(target), -1));
                    // Migration: old CC64 mappings are removed because CC64 is
                    // exclusively reserved for sustain in Classic Player.
                    learnedCCs[(size_t) i][(size_t) target].store(
                        restoredCC == 64 ? -1 : restoredCC);
                    // Projects saved before channel-aware Learn remain compatible
                    // and continue to accept the learned CC on every channel.
                    learnedChannels[(size_t) i][(size_t) target].store(
                        state.getProperty("learnChannel" + juce::String(i) + "_" + juce::String(target), -1));
                }
                learnedMuteCCPressed[(size_t) i].store(false, std::memory_order_relaxed);
                pendingLayerMuteToggles[(size_t) i].store(0, std::memory_order_relaxed);
                learnedMuteCCModes[(size_t) i].store(juce::jlimit(-1, 1,
                    static_cast<int>(state.getProperty("learnMuteMode" + juce::String(i), -1))),
                    std::memory_order_relaxed);
                learnedMuteHighTimes[(size_t) i].store(0, std::memory_order_relaxed);
                pendingLayerMuteStates[(size_t) i].store(-1, std::memory_order_relaxed);
            }
            const auto restoredLayerCount = juce::jlimit(
                0, Sf2Engine::layerCount,
                static_cast<int>(state.getProperty("activeLayers", Sf2Engine::defaultLayerCount)));
            activeLayers.store(restoredLayerCount, std::memory_order_relaxed);
            for (int position = 0; position < restoredLayerCount; ++position)
                if (visualLayerAt(position) >= restoredLayerCount)
                {
                    for (int reset = 0; reset < Sf2Engine::layerCount; ++reset)
                        visualLayerOrder[(size_t) reset].store(reset, std::memory_order_relaxed);
                    break;
                }
            for (int i = 0; i < Sf2Engine::layerCount; ++i)
            {
                auto config = engine.getConfig(i);
                config.enabled = i < restoredLayerCount;
                if (i >= restoredLayerCount)
                {
                    // Never leave an inactive layer holding the instrument from
                    // the previous performance. This releases both SF2 and VST
                    // resources before the next Live Set selection.
                    engine.unloadSoundFont(i);
                    sampleEngine.unload(i);
                    nordSampleEngine.unload(i);
                    nordLoaded[(size_t) i].store(false, std::memory_order_release);
                    externalInstruments[(size_t) i].unload();
                    dx7Engine.unload(i);
                    analogSynthEngine.unload(i);
    hammondEngine.unload(i); electricPianoEngine.unload(i);
                    nordOrganEngine.unload(i);
                    analogLayerConfigs[(size_t) i] = AnalogSynthEngine::Config{};
                    nordOrganLayerConfigs[(size_t)i] = NordOrganEngine::Config{};
                    savedPaths[(size_t) i].clear();
                    layerTypes[(size_t) i].store(static_cast<int>(LayerType::sf2), std::memory_order_relaxed);
                }
                engine.setConfig(i, config);
            }
            phases.mark("camadasEEfeitos");
            restoreLayerPaths(preparedSoundFonts, preparedPianos, preparedNordSamples);
            phases.mark("restoreLayerPaths");
            migrateLegacyContinuousPadLayers(state);
            phases.mark("migracaoPads");
            ensurePadStripLoaded(); // factory pads of the strip and of any pad layer decode in the background
        }
    }
}

// Performances saved before the standalone PADS strip existed kept their continuous pads in a
// layer of their own. Moving them into the strip (and dropping that layer) keeps a single pad
// engine: otherwise the performance would carry two. Newer files always contain a "PadStrip"
// node, so they are never touched.
void ClassicPlayerAudioProcessor::migrateLegacyContinuousPadLayers(const juce::ValueTree& state)
{
    for (const auto& child : state)
        if (child.hasType("PadStrip")) return;
    const auto count = activeLayers.load(std::memory_order_relaxed);
    int first = -1;
    for (int layer = 0; layer < count; ++layer)
        if (layerType(layer) == LayerType::continuousPads) { first = layer; break; }
    if (first < 0) return;

    juce::ValueTree saved;
    for (const auto& child : state)
        if (child.hasType("ContinuousPads") && static_cast<int>(child.getProperty("layer", -1)) == first)
        { saved = child; break; }
    // The strip is global: a performance's old pad layer only seeds it while the user has not set anything up.
    const bool keepGlobal = wrapperType == wrapperType_Standalone || applyingProgramState;
    if (!keepGlobal || !padStripConfigured())
    {
        if (saved.isValid())
            padStripBank.restore(saved, false, true, true);
        padStripVolume.store(juce::jlimit(0.0f, 100.0f,
            realtimeLayerParameters[(size_t) first].Gain->load(std::memory_order_relaxed)));
        padStripCutoff.store(juce::jlimit(0.0f, 100.0f,
            realtimeLayerParameters[(size_t) first].Cutoff->load(std::memory_order_relaxed)));
    }
    ensurePadStripLoaded();
    // Highest index first so the lower indices stay valid while the layers are compacted.
    for (int layer = count - 1; layer >= 0; --layer)
        if (layerType(layer) == LayerType::continuousPads)
            removeLayer(layer);
}

void ClassicPlayerAudioProcessor::prepareNordInstruments(const juce::ValueTree& state, int layerCountToRestore,
                                                         PreparedPianos& pianos, PreparedNordSamples& samples,
                                                         std::array<juce::String, Sf2Engine::layerCount>& paths)
{
    for (int i = 0; i < layerCountToRestore; ++i)
    {
        if (pianos[(size_t) i] != nullptr || samples[(size_t) i] != nullptr) continue;
        const auto path = state.getProperty("sf2Layer" + juce::String(i + 1)).toString();
        if (path.isEmpty() || soundFontPath(i) == path) continue; // nothing saved, or already loaded in this layer
        const juce::File file(path);
        if (!file.existsAsFile()) continue;
        if (ClassicSoundFile::isPianoFile(file))
        {
            if (sampleEngine.prepareSample(file, pianos[(size_t) i]).wasOk()) paths[(size_t) i] = path;
            else pianos[(size_t) i].reset();
        }
        else if (ClassicSoundFile::isSampleFile(file))
        {
            if (nordSampleEngine.prepareSample(file, samples[(size_t) i]).wasOk()) paths[(size_t) i] = path;
            else samples[(size_t) i].reset();
        }
    }
}

void ClassicPlayerAudioProcessor::restoreLayerPaths(
    const std::array<std::shared_ptr<Sf2Engine::PreparedSoundFont>, Sf2Engine::layerCount>& preparedSoundFonts,
    PreparedPianos& preparedPianos, PreparedNordSamples& preparedNordSamples)
{
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
        if ((layerType(i) == LayerType::sf2 || layerType(i) == LayerType::nord
             || layerType(i) == LayerType::nordSample)
            && savedPaths[(size_t) i].isNotEmpty())
        {
            if (soundFontPath(i) == savedPaths[(size_t) i])
            {
                if (layerType(i) == LayerType::sf2)
                    engine.selectPreset(i, savedSf2Banks[(size_t) i], savedSf2Programs[(size_t) i]);
                continue;
            }
            const auto restoreStartMs = juce::Time::getMillisecondCounterHiRes();
            const bool hadPrepared = preparedPianos[(size_t) i] != nullptr || preparedNordSamples[(size_t) i] != nullptr
                                     || preparedSoundFonts[(size_t) i] != nullptr;
            struct RestoreLog
            {
                ClassicPlayerAudioProcessor& owner; int layer; juce::String path; double start; bool prepared;
                ~RestoreLog()
                {
                    juce::String line;
                    line << "    camada " << (layer + 1) << ": " << juce::File(path).getFileName() << " ("
                         << juce::String((double) juce::File(path).getSize() / 1048576.0, 0) << " MB) | "
                         << (prepared ? "ja preparada em segundo plano" : "NAO estava preparada (leitura na troca)")
                         << " | instalacao: " << juce::String(juce::Time::getMillisecondCounterHiRes() - start, 1) << " ms\n";
                    owner.programStorageDirectory().getChildFile("liveset-diagnostico.txt").appendText(line);
                }
            } restoreLog { *this, i, savedPaths[(size_t) i], restoreStartMs, hadPrepared };
            if (layerType(i) == LayerType::nordSample
                || ClassicSoundFile::isSampleFile(juce::File(savedPaths[(size_t) i])))
            {
                if (nordSampleEngine.loadSample(i, juce::File(savedPaths[(size_t) i]),
                                                std::move(preparedNordSamples[(size_t) i])).failed())
                    juce::Logger::writeToLog("Não foi possível restaurar a amostra Nord da layer " + juce::String(i + 1));
            }
            else if (ClassicSoundFile::isPianoFile(juce::File(savedPaths[(size_t) i])))
            {
                if (sampleEngine.loadSample(i, juce::File(savedPaths[(size_t) i]),
                                            std::move(preparedPianos[(size_t) i])).wasOk())
                {
                    layerTypes[(size_t) i].store(static_cast<int>(LayerType::nord), std::memory_order_relaxed);
                    nordLoaded[(size_t) i].store(true, std::memory_order_release);
                }
            }
            else if (preparedSoundFonts[(size_t) i] != nullptr
                     && engine.installSoundFont(i, preparedSoundFonts[(size_t) i]).wasOk())
            {
                nordLoaded[(size_t) i].store(false, std::memory_order_release);
                engine.selectPreset(i, savedSf2Banks[(size_t) i], savedSf2Programs[(size_t) i]);
            }
            else if (layerType(i) == LayerType::sf2)
                juce::Logger::writeToLog("SF2 da layer " + juce::String(i + 1)
                    + " não foi restaurado; o áudio não será bloqueado por uma segunda leitura síncrona.");
        }
}

juce::AudioProcessorEditor* ClassicPlayerAudioProcessor::createEditor()
{
    juce::Logger::writeToLog("Criando editor do Classic Player");
    return new ClassicPlayerAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ClassicPlayerAudioProcessor();
}

HammondEngine::Config ClassicPlayerAudioProcessor::hammondConfig(int layer) const
{
    const juce::ScopedLock lock(getCallbackLock());
    return juce::isPositiveAndBelow(layer,Sf2Engine::layerCount) ? hammondLayerConfigs[(size_t)layer] : HammondEngine::Config{};
}
void ClassicPlayerAudioProcessor::setHammondConfig(int layer,const HammondEngine::Config& config)
{
    const juce::ScopedLock lock(getCallbackLock());
    if(!juce::isPositiveAndBelow(layer,Sf2Engine::layerCount) || layerType(layer)!=LayerType::hammond)return;
    auto c=HammondEngine::validated(config);c.routing=engine.getConfig(layer);
    hammondLayerConfigs[(size_t)layer]=c;
}

NordOrganEngine::Config ClassicPlayerAudioProcessor::nordOrganConfig(int layer) const
{
    const juce::ScopedLock lock(getCallbackLock());
    return juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        ? nordOrganLayerConfigs[(size_t)layer] : NordOrganEngine::Config{};
}

void ClassicPlayerAudioProcessor::setNordOrganConfig(int layer,
                                                       const NordOrganEngine::Config& config)
{
    const juce::ScopedLock lock(getCallbackLock());
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
        || layerType(layer) != LayerType::nordOrgan) return;
    auto validated = config;
    validated.model = static_cast<NordOrganEngine::Model>(
        juce::jlimit(0, 5, static_cast<int>(validated.model)));
    validated.percussion = validated.percussion == 2 || validated.percussion == 3
        ? validated.percussion : 0;
    validated.vibratoChorus = juce::jlimit(0, 2, validated.vibratoChorus);
    validated.rotary = juce::jlimit(0, 2, validated.rotary);
    validated.drive = juce::jlimit(0.0f, 1.0f, validated.drive);
    for (auto& drawbar : validated.drawbars) drawbar = juce::jlimit(0, 8, drawbar);
    validated.routing = engine.getConfig(layer);
    nordOrganLayerConfigs[(size_t)layer] = validated;
}

ElectricPianoEngine::Config ClassicPlayerAudioProcessor::electricPianoConfig(int layer) const
{
    const juce::ScopedLock lock(getCallbackLock());
    return juce::isPositiveAndBelow(layer,Sf2Engine::layerCount)?electricPianoLayerConfigs[(size_t)layer]:ElectricPianoEngine::Config{};
}
void ClassicPlayerAudioProcessor::setElectricPianoConfig(int layer,const ElectricPianoEngine::Config& c)
{
    const juce::ScopedLock lock(getCallbackLock());
    if(juce::isPositiveAndBelow(layer,Sf2Engine::layerCount)&&layerType(layer)==LayerType::electricPiano)
        electricPianoLayerConfigs[(size_t)layer]=ElectricPianoEngine::validated(c);
}

void ClassicPlayerAudioProcessor::setLayerLibraryCategory(int layer, const juce::String& category)
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return;
    if (timbreLibraryCategories[(size_t)layer] != category)
        pendingLibraryPaths[(size_t)layer].clear();
    timbreLibraryCategories[(size_t)layer] = category;
}
juce::String ClassicPlayerAudioProcessor::layerLibraryCategory(int layer) const
{
    if (!juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)) return {};
    const auto categories = layerType(layer) == LayerType::nordSample ? nordSampleCategories() : soundFontCategories();
    const auto selected = timbreLibraryCategories[(size_t)layer];
    if (categories.contains(selected)) return selected;
    const auto path = soundFontPath(layer);
    if (path.isNotEmpty())
        for (const auto& category : categories)
        {
            const auto files = layerType(layer) == LayerType::nordSample ? libraryNordSamples(category) : libraryNordPianos(category);
            for (const auto& file : files)
                if (file.getFullPathName() == path) return category;
        }
    return categories.isEmpty() ? juce::String{} : categories[0];
}
juce::Array<juce::File> ClassicPlayerAudioProcessor::layerTimbreLibrary(int layer) const
{
    const auto category = layerLibraryCategory(layer);
    return layerType(layer) == LayerType::nordSample ? libraryNordSamples(category) : libraryNordPianos(category);
}

bool ClassicPlayerAudioProcessor::canStepLayerTimbre(int layer) const
{
    if(!juce::isPositiveAndBelow(layer,activeLayerCount()))return false;
    switch(layerType(layer)){
        case LayerType::electricPiano:case LayerType::analog:case LayerType::hammond:return true;
        case LayerType::nord:case LayerType::nordSample:return !layerTimbreLibrary(layer).isEmpty();
        case LayerType::sf2:return engine.hasPresets(layer);
        case LayerType::dx7:return dx7PatchCount(layer)>0;
        default:return false;
    }
}
juce::String ClassicPlayerAudioProcessor::currentLayerTimbreName(int layer) const
{
    switch(layerType(layer)){
        case LayerType::electricPiano:return juce::String::fromUTF8(ElectricPianoEngine::presetName(electricPianoConfig(layer).preset));
        case LayerType::analog:{const int i=analogPresetIndices[(size_t)layer];return i>=0&&i<32?juce::String(AnalogBrowserPresets::bank[(size_t)i].name):juce::String::fromUTF8("Personalizado");}
        case LayerType::dx7:return dx7PatchName(layer);
        case LayerType::hammond:{const int i=hammondConfig(layer).preset;const auto names=HammondEngine::presetNames();return juce::isPositiveAndBelow(i,names.size())?names[i]:juce::String::fromUTF8("Personalizado");}
        case LayerType::nord:{const auto piano=sampleEngine.loadedInstrument(layer);return piano && piano->name.isNotEmpty()?piano->name:juce::File(soundFontPath(layer)).getFileNameWithoutExtension();}
        case LayerType::nordSample:{const auto name=nordSampleEngine.name(layer);return name.isNotEmpty()?name:juce::File(soundFontPath(layer)).getFileNameWithoutExtension();}
        case LayerType::sf2:return engine.getSelectedPresetName(layer);
        default:break;
    }
    return {};
}
bool ClassicPlayerAudioProcessor::stepLayerTimbre(int layer,int direction)
{
    if(!canStepLayerTimbre(layer)||direction==0)return false;
    if (layerType(layer) == LayerType::nord || layerType(layer) == LayerType::nordSample)
    {
        const auto files = layerTimbreLibrary(layer);
        if (files.isEmpty()) return false;
        auto& pending = pendingLibraryPaths[(size_t)layer];
        const auto current = pending.isNotEmpty() ? pending : soundFontPath(layer);
        const int selected = LayerMix::libraryStepIndex(files, juce::File(current), direction);
        pendingLibraryBasePaths[(size_t)layer] = soundFontPath(layer);
        pendingLibraryTypes[(size_t)layer] = layerType(layer);
        pending = files[selected].getFullPathName();
        return true;
    }
    const auto wrap=[direction](int i,int count){return LayerMix::stepIndex(i,direction,count);};
    const auto sf2Presets=layerType(layer)==LayerType::sf2?layerPresets(layer):std::vector<Sf2Engine::Preset>{};
    const juce::ScopedLock lock(getCallbackLock());
    switch(layerType(layer)){
        case LayerType::electricPiano:{auto c=electricPianoConfig(layer);ElectricPianoEngine::applyPreset(c,wrap(c.preset,7));setElectricPianoConfig(layer,c);break;}
        case LayerType::sf2:{const auto& list=sf2Presets;int i=0;for(size_t k=0;k<list.size();++k)if(list[k].bank==layerPresetBank(layer)&&list[k].program==layerPresetProgram(layer)){i=int(k);break;}
            engine.stopLayerSounds(layer);const auto& p=list[(size_t)wrap(i,int(list.size()))];selectLayerPreset(layer,p.bank,p.program);break;}
        case LayerType::dx7:return selectDx7Patch(layer,wrap(dx7SelectedPatch(layer),dx7PatchCount(layer)));
        case LayerType::analog:{const int i=wrap(analogPresetIndices[(size_t)layer],int(AnalogBrowserPresets::bank.size()));
            resetAnalogSynthVoices(layer);setAnalogSynthConfig(layer,AnalogBrowserPresets::config((size_t)i,layerConfig(layer)));analogPresetIndices[(size_t)layer]=i;break;}
        case LayerType::hammond:{const auto old=hammondConfig(layer);constexpr int first=HammondEngine::firstListedPreset;
            const int count=HammondEngine::presetNames().size()-first;
            const int current=old.preset>=first?old.preset-first:(direction>0?count-1:0);
            auto c=HammondEngine::preset(first+wrap(current,count));
            c.cc=old.cc;c.channel=old.channel;setHammondConfig(layer,c);break;}
        default:return false;
    }
    return true;
}
int ClassicPlayerAudioProcessor::availableLayerOutputs() const
{
    if(wrapperType==wrapperType_Standalone)return LayerMix::outputPairs(layerOutputChannelCount());
    int count=1;
    for(int bus=1;bus<getBusCount(false);++bus)if(getBus(false,bus)->isEnabled())count=bus+1;
    return count;
}

bool ClassicPlayerAudioProcessor::isLayerOutputAvailable(int bus) const
{
    if (LayerMix::validOutput(bus) != bus) return false;
    if (bus == 0) return true;
    if (LayerMix::isMono(bus)) {
        const int channel=bus-9;
        if(wrapperType==wrapperType_Standalone)return channel<juce::jmin(18,layerOutputChannelCount());
        const int pair=channel/2;
        return pair<getBusCount(false) && getBus(false,pair)->isEnabled();
    }
    if (wrapperType == wrapperType_Standalone) return bus < availableLayerOutputs();
    return bus < getBusCount(false) && getBus(false, bus)->isEnabled();
}
