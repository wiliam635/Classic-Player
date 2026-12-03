#include "CrashTrace.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "HammondEditorPanel.h"
#include "AnalogEditorPanel.h"
#include "AnalogBrowserPresets.h"
#include <iostream>
#include <stdexcept>
#include <chrono>
#include <array>
#include <utility>
#include <future>
#include <thread>
#include <cstring>
#include <cstdlib>
#include <cmath>
static void check(bool b,const char* message){if(!b)throw std::runtime_error(message);}
struct ContinuousPadRegressionAccess
{
    static void captureSpectrum(ClassicPlayerAudioProcessor& processor, const juce::AudioBuffer<float>& audio)
    { processor.captureSpectrum(audio); }
    static void activateForTest(ClassicPlayerAudioProcessor& processor)
    {
        processor.activated.store(true);
    }
    static void handleIncomingMidiMessage(ClassicPlayerAudioProcessor& processor,
                                          const juce::MidiMessage& message)
    {
        processor.handleIncomingMidiMessage(nullptr, message);
    }
    static void savePadStrip(ClassicPlayerAudioProcessor& processor) { processor.savePadStripSettings(); }
};

static void performanceEffectsRegression()
{
    juce::TemporaryFile storage;
    const auto root = storage.getFile();
    check(root.createDirectory().wasOk(), "performance temporary storage");
    struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);

    const std::array<std::pair<const char*, std::array<float, 2>>, 15> values {{
        { "limiterEnabled", { 0.0f, 1.0f } },
        { "layer1EqLow", { 5.0f, -7.0f } },
        { "layer1EqMidFrequency", { 1800.0f, 420.0f } },
        { "layer1Comp", { 42.0f, 11.0f } },
        { "layer1CompThreshold", { -24.0f, -9.0f } },
        { "layer1CompRatio", { 5.0f, 2.0f } },
        { "layer1CompAttack", { 7.0f, 35.0f } },
        { "layer1CompRelease", { 180.0f, 440.0f } },
        { "layer1CompMakeup", { 3.0f, 9.0f } },
        { "layer1Reverb", { 65.0f, 18.0f } },
        { "layer1ReverbSize", { 83.0f, 32.0f } },
        { "layer1ReverbDamping", { 27.0f, 76.0f } },
        { "layer1ReverbWidth", { 91.0f, 41.0f } },
        { "layer1Dx7Chorus", { 59.0f, 4.0f } },
        { "masterEqHigh", { 3.0f, -4.0f } }
    }};
    const auto set = [&](int performance)
    {
        for (int layer = 0; layer < 3; ++layer)
        {
            processor->setLayerType(layer, ClassicPlayerAudioProcessor::LayerType::nord);
            auto routing = processor->layerConfig(layer);
            routing.pianoTimbre = (performance + layer) % 3;
            routing.pianoSoftRelease = (performance + layer) % 2 != 0;
            routing.pianoDynamicCompression = (performance + layer) % 4;
            routing.pianoPedalResonance = (performance + layer) % 2 == 0;
            processor->setLayerConfig(layer, routing);
        }
        for (const auto& [id, pair] : values)
        {
            auto* parameter = processor->parameters.getParameter(id);
            check(parameter != nullptr, "missing effect parameter");
            parameter->setValueNotifyingHost(parameter->convertTo0to1(pair[(size_t) performance]));
        }
    };
    const auto verify = [&](int performance)
    {
        for (int layer = 0; layer < 3; ++layer)
        {
            check(processor->layerConfig(layer).pianoTimbre == (performance + layer) % 3,
                  "NPNO voicing did not restore with the performance");
            check(processor->layerConfig(layer).pianoSoftRelease == ((performance + layer) % 2 != 0)
                    && processor->layerConfig(layer).pianoDynamicCompression == (performance + layer) % 4
                    && processor->layerConfig(layer).pianoPedalResonance == ((performance + layer) % 2 == 0),
                  "NPNO piano controls did not restore with the performance");
        }
        for (const auto& [id, pair] : values)
            check(std::abs(processor->parameters.getRawParameterValue(id)->load()
                           - pair[(size_t) performance]) < 0.11f,
                  "performance effect did not restore");
    };
    juce::File first, second;
    set(0);
    check(processor->saveProgram("Effects A", first).wasOk(), "save effects A");
    check(processor->assignLiveSetSlot(0, 0, first).wasOk(), "assign effects A");
    set(1);
    check(processor->saveProgram("Effects B", second).wasOk(), "save effects B");
    check(processor->assignLiveSetSlot(0, 1, second).wasOk(), "assign effects B");
    check(processor->loadProgram(first).wasOk(), "menu load effects A");
    verify(0);
    check(processor->loadLiveSetSlot(0, 1).wasOk(), "Live Set load effects B");
    verify(1);
    processor->beginMidiLearn(0, ClassicPlayerAudioProcessor::LearnTarget::reverb);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(
        *processor, juce::MidiMessage::controllerEvent(1, 21, 127));
    check(processor->loadLiveSetSlot(0, 0).wasOk(), "Live Set load effects A");
    processor->consumeMidiControlUpdates();
    verify(0);
    juce::MemoryBlock savedState;
    processor->getStateInformation(savedState);
    processor.reset();
    processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
    processor->setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
    verify(0);
    // Match JUCE standalone startup: filterState arrives before prepareToPlay.
    // Standalone must ignore it and start empty, while keeping saved programs
    // available for explicit selection by the user.
    processor.reset();
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    processor->setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
    check(processor->layerType(0) == ClassicPlayerAudioProcessor::LayerType::sf2,
          "standalone eagerly restored filterState");
    processor->prepareToPlay(48000.0, 256);
    check(processor->activeLayerCount() == 0, "standalone did not start with zero layers");
    bool firstStillAvailable = false;
    for (const auto& file : processor->savedPrograms())
        firstStillAvailable = firstStillAvailable || file == first;
    check(firstStillAvailable, "startup removed the saved performance");
    check(processor->loadProgram(first).wasOk(), "manually select saved performance after launch");
    verify(0);
    processor->releaseResources();
    processor.reset();
    // Even without Startup.xml, never auto-select a saved program. The saved
    // library remains available and can be loaded manually.
    root.getChildFile("Startup.xml").deleteFile();
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    processor->setStateInformation(savedState.getData(), static_cast<int>(savedState.getSize()));
    processor->prepareToPlay(44100.0, 512);
    check(processor->activeLayerCount() == 0, "legacy startup auto-loaded layers");
    firstStillAvailable = false;
    for (const auto& file : processor->savedPrograms())
        firstStillAvailable = firstStillAvailable || file == first;
    check(firstStillAvailable, "legacy startup removed the saved performance");
    check(processor->loadProgram(first).wasOk(), "manually select legacy saved performance");
    verify(0);
    processor->releaseResources();
    check(first.deleteFile() && second.deleteFile(), "remove startup fixtures");
    std::cout << "Performance EQ, compressor, reverb and chorus restore passed\n";
}


// A minimal valid SoundFont (one looped sine sample) so legacy performances can be restored with real SF2 layers.
static void writeMinimalSf2(const juce::File& file)
{
    auto u16 = [](juce::MemoryOutputStream& s, int v) { s.writeShort((short) v); };
    auto u32 = [](juce::MemoryOutputStream& s, int v) { s.writeInt(v); };
    auto fixedName = [](juce::MemoryOutputStream& s, const char* name)
    { char buffer[20] = {}; std::strncpy(buffer, name, 19); s.write(buffer, 20); };
    auto chunk = [&](juce::MemoryOutputStream& out, const char* id, const juce::MemoryBlock& body)
    {
        out.write(id, 4);
        out.writeInt((int) body.getSize());
        out.write(body.getData(), body.getSize());
        if (body.getSize() % 2 != 0) out.writeByte(0);
    };
    auto list = [&](juce::MemoryOutputStream& out, const char* type, const juce::MemoryBlock& body)
    {
        out.write("LIST", 4);
        out.writeInt((int) body.getSize() + 4);
        out.write(type, 4);
        out.write(body.getData(), body.getSize());
    };
    constexpr int sampleFrames = 64, padding = 46;
    juce::MemoryOutputStream info, sdta, pdta;
    { juce::MemoryOutputStream v; u16(v, 2); u16(v, 1); chunk(info, "ifil", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; v.write("EMU8000\0", 8); chunk(info, "isng", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; v.write("Test\0\0", 6); chunk(info, "INAM", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v;
      for (int i = 0; i < sampleFrames + padding; ++i)
          v.writeShort(i < sampleFrames ? (short) (12000.0 * std::sin(i * 2.0 * 3.14159265358979 / 16.0)) : (short) 0);
      chunk(sdta, "smpl", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v;
      for (int i = 0; i < 2; ++i)
      { fixedName(v, i == 0 ? "Test" : "EOP"); u16(v, 0); u16(v, 0); u16(v, i); u32(v, 0); u32(v, 0); u32(v, 0); }
      chunk(pdta, "phdr", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; u16(v, 0); u16(v, 0); u16(v, 1); u16(v, 0); chunk(pdta, "pbag", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; for (int i = 0; i < 5; ++i) u16(v, 0); chunk(pdta, "pmod", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; u16(v, 41); u16(v, 0); u16(v, 0); u16(v, 0); chunk(pdta, "pgen", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v;
      fixedName(v, "Test"); u16(v, 0); fixedName(v, "EOI"); u16(v, 1); chunk(pdta, "inst", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; u16(v, 0); u16(v, 0); u16(v, 2); u16(v, 0); chunk(pdta, "ibag", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v; for (int i = 0; i < 5; ++i) u16(v, 0); chunk(pdta, "imod", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v;
      u16(v, 54); u16(v, 1); u16(v, 53); u16(v, 0); u16(v, 0); u16(v, 0);
      chunk(pdta, "igen", v.getMemoryBlock()); }
    { juce::MemoryOutputStream v;
      fixedName(v, "Sine"); u32(v, 0); u32(v, sampleFrames); u32(v, 8); u32(v, 56); u32(v, 44100);
      v.writeByte(60); v.writeByte(0); u16(v, 0); u16(v, 1);
      fixedName(v, "EOS"); for (int i = 0; i < 5; ++i) u32(v, 0); v.writeByte(0); v.writeByte(0); u16(v, 0); u16(v, 0);
      chunk(pdta, "shdr", v.getMemoryBlock()); }
    juce::MemoryOutputStream body;
    body.write("sfbk", 4);
    list(body, "INFO", info.getMemoryBlock());
    list(body, "sdta", sdta.getMemoryBlock());
    list(body, "pdta", pdta.getMemoryBlock());
    juce::MemoryOutputStream whole;
    whole.write("RIFF", 4);
    whole.writeInt((int) body.getDataSize());
    whole.write(body.getData(), body.getDataSize());
    check(file.replaceWithData(whole.getData(), whole.getDataSize()), "write minimal SF2");
}

// "TEMPO DA TROCA": the default must stay the original 35 ms / 8 ms behaviour, every preset must be a
// sane fade (out never shorter than in, strictly longer presets in order) and the setting must clamp.
static void liveSetSwapTimingRegression()
{
    using P = ClassicPlayerAudioProcessor;
    const auto standard = P::liveSetSwapTimingFor(0);
    check(standard.fadeOutMs == 35 && standard.fadeInMs == 8, "default swap timing must stay 35 ms out / 8 ms in");
    const auto outOfRange = P::liveSetSwapTimingFor(99);
    check(outOfRange.fadeOutMs == 35 && outOfRange.fadeInMs == 8, "unknown swap mode falls back to the default");
    int previousOut = 0;
    for (int mode : { 1, 0, 2, 3 })
    {
        const auto t = P::liveSetSwapTimingFor(mode);
        check(t.fadeInMs >= 1 && t.fadeOutMs >= t.fadeInMs, "swap fade-out must not be shorter than fade-in");
        check(t.fadeOutMs > previousOut, "swap presets must grow from rapida to longa");
        check(t.fadeOutMs / 2 + 25 >= 27, "swap wait budget must cover the fade");
        previousOut = t.fadeOutMs;
    }
    juce::TemporaryFile storage;
    const auto root = storage.getFile();
    check(root.createDirectory().wasOk(), "swap timing storage");
    struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
    // Heap-allocated like every other test here: the processor is too large for the stack.
    auto processorOwner = std::make_unique<ClassicPlayerAudioProcessor>(root);
    auto& processor = *processorOwner;
    check(processor.liveSetSwapMode() == 0, "a new processor keeps today's swap behaviour");
    processor.setLiveSetSwapMode(3);
    check(processor.liveSetSwapMode() == 3, "swap mode is stored");
    processor.setLiveSetSwapMode(42);
    check(processor.liveSetSwapMode() == P::liveSetSwapModeCount - 1, "swap mode clamps high");
    processor.setLiveSetSwapMode(-5);
    check(processor.liveSetSwapMode() == 0, "swap mode clamps low");
}

// Performances saved by 3.0.3 hold continuous-pad layers (3.1.0 moved them into the pad strip). Restoring
// them removes those layers and shifts the others, reloading SF2s under the audio lock; this once
// deadlocked with Core Audio. Every combination must restore promptly with the audio thread running.
static void legacyPerformanceRestoreMatrix()
{
    using LT = ClassicPlayerAudioProcessor::LayerType;
    juce::TemporaryFile storage;
    const auto root = storage.getFile();
    check(root.createDirectory().wasOk(), "legacy matrix storage");
    struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
    std::array<juce::File, 16> sf2Files;
    for (size_t i = 0; i < sf2Files.size(); ++i)
    {
        sf2Files[i] = root.getChildFile("fixture-" + juce::String((int) i) + ".sf2");
        writeMinimalSf2(sf2Files[i]);
    }

    struct Case { const char* name; std::vector<LT> layers; };
    const std::vector<Case> cases {
        { "pad only", { LT::continuousPads } },
        { "pad then sf2", { LT::continuousPads, LT::sf2 } },
        { "sf2 then pad", { LT::sf2, LT::continuousPads } },
        { "sf2 pad sf2", { LT::sf2, LT::continuousPads, LT::sf2 } },
        { "analog pad hammond sf2", { LT::analog, LT::continuousPads, LT::hammond, LT::sf2 } },
        { "pad sf2 pad sf2", { LT::continuousPads, LT::sf2, LT::continuousPads, LT::sf2 } },
        { "sf2 sf2 pad pad", { LT::sf2, LT::sf2, LT::continuousPads, LT::continuousPads } },
        { "organ pad sf2 sf2", { LT::nordOrgan, LT::continuousPads, LT::sf2, LT::sf2 } },
        { "no pad (control)", { LT::sf2, LT::analog, LT::sf2 } },
        { "pad then 15 sf2", [] { std::vector<LT> v { LT::continuousPads };
                                  for (int i = 0; i < 15; ++i) v.push_back(LT::sf2); return v; }() },
        { "two pads then 14 sf2", [] { std::vector<LT> v { LT::continuousPads, LT::continuousPads };
                                       for (int i = 0; i < 14; ++i) v.push_back(LT::sf2); return v; }() },
    };

    for (const auto& testCase : cases)
    {
        const auto fail = [&](const juce::String& message)
        { throw std::runtime_error((juce::String(testCase.name) + ": " + message).toStdString()); };
        juce::MemoryBlock legacyState;
        std::vector<LT> expectedTypes;
        std::vector<juce::String> expectedPaths;
        {
            auto source = std::make_unique<ClassicPlayerAudioProcessor>(root);
            while (source->activeLayerCount() > 0 && source->removeLayer(0)) {}
            int sf2Index = 0;
            for (const auto type : testCase.layers)
            {
                if (!source->addLayer(type)) fail("addLayer");
                const auto layer = source->activeLayerCount() - 1;
                source->setLayerType(layer, type);
                if (type == LT::sf2)
                {
                    const auto& file = sf2Files[(size_t) sf2Index++];
                    if (source->loadSoundFont(layer, file).failed()) fail("fixture SF2 did not load");
                }
                if (type != LT::continuousPads)
                {
                    expectedTypes.push_back(type);
                    expectedPaths.push_back(type == LT::sf2 ? source->soundFontPath(layer) : juce::String{});
                }
            }
            juce::MemoryBlock current;
            source->getStateInformation(current);
            // Reproduce a 3.0.3 file: it has no PadStrip node.
            auto xml = juce::AudioProcessor::getXmlFromBinary(current.getData(), (int) current.getSize());
            if (xml == nullptr) fail("state xml");
            auto tree = juce::ValueTree::fromXml(*xml);
            for (int i = tree.getNumChildren() - 1; i >= 0; --i)
                if (tree.getChild(i).hasType("PadStrip")) tree.removeChild(i, nullptr);
            if (auto legacyXml = tree.createXml()) juce::AudioProcessor::copyXmlToBinary(*legacyXml, legacyState);
        }

        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        ContinuousPadRegressionAccess::activateForTest(*processor);
        processor->prepareToPlay(48000.0, 256);
        std::atomic<bool> stopAudio { false };
        std::atomic<int> blocks { 0 };
        std::thread audioThread([&]
        {
            juce::AudioBuffer<float> audio(2, 256);
            juce::MidiBuffer midi;
            while (!stopAudio.load())
            {
                audio.clear();
                midi.clear();
                processor->processBlock(audio, midi);
                blocks.fetch_add(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        processor->fillSpareSf2SettingsNow(); // the app's timer does this within a second of starting
        const auto onDemandBefore = processor->sf2OnDemandSettingsCount();
        auto restore = std::async(std::launch::async, [&]
        {
            processor->setStateInformation(legacyState.getData(), (int) legacyState.getSize());
        });
        const auto status = restore.wait_for(std::chrono::seconds(60));
        if (status != std::future_status::ready)
        {
            // A deadlock would hang the process; report and abort without joining the stuck threads.
            std::cerr << "FAIL: " << testCase.name << ": restoring a legacy performance did not finish in 60 s\n";
            std::_Exit(1);
        }
        stopAudio.store(true);
        audioThread.join();
        if (blocks.load() < 1) fail("audio thread processed nothing");
        if (processor->sf2OnDemandSettingsCount() != onDemandBefore)
            fail("a load built FluidSynth settings under the audio lock");
        if ((size_t) processor->activeLayerCount() != expectedTypes.size()) fail("wrong layer count after migration");
        for (size_t i = 0; i < expectedTypes.size(); ++i)
        {
            if (processor->layerType((int) i) != expectedTypes[i]) fail("layer order changed by the migration");
            if (expectedTypes[i] == LT::sf2 && processor->soundFontPath((int) i) != expectedPaths[i])
                fail("an SF2 ended up in the wrong layer after the shift");
        }
        processor->releaseResources();
    }
    std::cout << "Legacy (3.0.3) performance restore matrix passed (" << cases.size() << " combinations)\n";
}

static void continuousPadCutoffRegression()
{
    juce::TemporaryFile fixture(".wav");
    {
        juce::WavAudioFormat format;
        auto stream = fixture.getFile().createOutputStream();
        check(stream != nullptr, "cutoff WAV stream");
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.release(),48000,1,24,{},0));
        check(writer != nullptr, "cutoff WAV writer");
        juce::AudioBuffer<float> source(1,48000);
        for (int i=0;i<source.getNumSamples();++i)
            source.setSample(0,i,.1f*std::sin(juce::MathConstants<float>::twoPi*6000.f*(float)i/48000.f));
        check(writer->writeFromAudioSampleBuffer(source,0,source.getNumSamples()), "cutoff WAV write");
    }
    auto p=std::make_unique<ClassicPlayerAudioProcessor>();
    p->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::continuousPads);
    p->prepareToPlay(48000,256);
    ContinuousPadRegressionAccess::activateForTest(*p);
    p->continuousPads(0).setFadeSeconds(.02);
    check(p->continuousPads(0).load(0,fixture.getFile()).wasOk(), "cutoff pad load");
    p->continuousPads(0).trigger(0);
    juce::AudioBuffer<float> audio(2,256); juce::MidiBuffer midi;
    const auto measure=[&]
    {
        double energy=0;
        for(int block=0;block<120;++block)
        {
            audio.clear();p->processBlock(audio,midi);midi.clear();
            if(block>=100)for(int i=0;i<audio.getNumSamples();++i)
                energy+=audio.getSample(0,i)*audio.getSample(0,i);
        }
        return std::sqrt(energy/(20*256));
    };
    auto* cutoff=p->parameters.getParameter("layer1Cutoff");
    check(cutoff != nullptr, "missing cutoff parameter");
    cutoff->setValueNotifyingHost(cutoff->convertTo0to1(100.f));
    const auto open=measure();
    cutoff->setValueNotifyingHost(cutoff->convertTo0to1(0.f));
    const auto closed=measure();
    check(open>.001 && closed<open*.1, "continuous pad ignores live cutoff parameter");
    p->beginMidiLearn(0,ClassicPlayerAudioProcessor::LearnTarget::cutoff);
    midi.addEvent(juce::MidiMessage::controllerEvent(1,74,127),0);measure();
    midi.addEvent(juce::MidiMessage::controllerEvent(1,74,127),0);
    const auto ccOpen=measure();
    midi.addEvent(juce::MidiMessage::controllerEvent(1,74,0),0);
    const auto ccClosed=measure();
    check(ccOpen>.001 && ccClosed<ccOpen*.1, "continuous pad ignores learned cutoff CC");
    std::cout<<"Continuous pad cutoff RMS: open="<<open<<" closed="<<closed
             <<" MIDI open="<<ccOpen<<" MIDI closed="<<ccClosed<<"\n";
}

static void globalPadStripRegression()
{
    juce::TemporaryFile storage;
    const auto root = storage.getFile();
    check(root.createDirectory().wasOk(), "global pad strip storage");
    struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    auto p = std::make_unique<ClassicPlayerAudioProcessor>(root);
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    // The strip belongs to the app: a program change must neither restore nor clear it.
    p->padStrip().loadFactoryPad(0);
    p->padStrip().learn(0);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p, juce::MidiMessage::controllerEvent(1, 33, 127));
    check(p->padStrip().mapping(0) == 33, "global pad strip Learn failed");
    juce::File program;
    check(p->saveProgram("Global pads A", program).wasOk(), "global pad strip save program");
    p->padStrip().clearMapping(0); // changed after the program was saved
    check(p->loadProgram(program).wasOk(), "global pad strip load program");
    check(p->padStrip().mapping(0) == -1, "a program change restored the pad strip from the file");
    p->padStrip().learn(2);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p, juce::MidiMessage::controllerEvent(1, 44, 127));
    check(p->loadProgram(program).wasOk(), "global pad strip load program again");
    check(p->padStrip().mapping(2) == 44, "a program change cleared the global pad strip");
}

static void padStripRestartRegression()
{
    juce::TemporaryFile storage;
    const auto root = storage.getFile();
    check(root.createDirectory().wasOk(), "pad strip restart storage");
    struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    {
        auto a = std::make_unique<ClassicPlayerAudioProcessor>(root);
        a->padStrip().loadFactoryPad(0);
        a->padStrip().learn(0);
        ContinuousPadRegressionAccess::handleIncomingMidiMessage(*a, juce::MidiMessage::controllerEvent(1, 33, 127));
        check(a->padStrip().mapping(0) == 33, "restart test: Learn failed");
        a->setUiMidiMapString("pk:strip:vol=26:1;pk:strip:cut=27:1;pk:pad:1=40:1;");
        ContinuousPadRegressionAccess::savePadStrip(*a);
        // Without an open slider registration the CC must still move volume and cutoff.
        check(a->applyUiMidiTarget("pk:strip:vol", 0.5f) && std::abs(a->padStripVolumeValue() - 50.0f) < 0.01f,
              "pad strip volume CC must apply through its pk:strip:vol key");
        check(a->applyUiMidiTarget("pk:strip:cut", 0.25f) && std::abs(a->padStripCutoffValue() - 25.0f) < 0.01f,
              "pad strip cutoff CC must apply through its pk:strip:cut key");
    }
    // A program saved before the strip knobs were mapped: loading it must not erase their maps.
    juce::File oldProgram;
    {
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        juce::TemporaryFile emptyStorage;
        const auto emptyRoot = emptyStorage.getFile();
        check(emptyRoot.createDirectory().wasOk(), "old program storage");
        struct EmptyCleanup { juce::File directory; ~EmptyCleanup() { directory.deleteRecursively(); } } emptyCleanup { emptyRoot };
        auto fresh = std::make_unique<ClassicPlayerAudioProcessor>(emptyRoot);
        oldProgram = root.getChildFile("old-program.ckprogram");
        juce::File savedFile;
        check(fresh->saveProgramToFile(oldProgram, savedFile).wasOk(), "old program save");
    }
    // The app was closed and reopened: the saved mapping must trigger the pad with no re-assignment.
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    auto b = std::make_unique<ClassicPlayerAudioProcessor>(root);
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    b->prepareToPlay(48000, 128); // the standalone restores its startup settings here
    check(b->padStrip().mapping(0) == 33, "pad strip mapping lost after restart");
    check(b->uiMidiMapString().contains("pk:strip:vol=26:1"), "pad strip VOLUME CC map lost after restart");
    check(b->uiMidiMapString().contains("pk:strip:cut=27:1"), "pad strip CUTOFF CC map lost after restart");
    check(!b->uiMidiMapString().contains("pk:pad:1"), "a per-program CC map became global");
    ContinuousPadRegressionAccess::activateForTest(*b);
    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*b, juce::MidiMessage::controllerEvent(1, 33, 127));
    for (int i = 0; i < 4; ++i) { audio.clear(); b->processBlock(audio, midi); midi.clear(); }
    check(b->padStrip().selected() == 0, "restored pad strip CC mapping did not trigger the pad after restart");
    check(b->loadProgram(oldProgram).wasOk(), "old program load");
    check(b->uiMidiMapString().contains("pk:strip:vol=26:1") && b->padStrip().mapping(0) == 33,
          "loading a program saved before the mapping erased the pad strip VOLUME map");
}

static void continuousPadRegression()
{
    continuousPadCutoffRegression();
    juce::TemporaryFile fixture(".wav");
    {
        juce::WavAudioFormat format;
        auto stream=fixture.getFile().createOutputStream();check(stream!=nullptr,"pad WAV stream");
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.release(),44100,1,24,{},0));
        check(writer!=nullptr,"pad WAV writer");juce::AudioBuffer<float> source(1,4410);
        for(int i=0;i<source.getNumSamples();++i)source.setSample(0,i,.25f*(float)i/4410.f);
        check(writer->writeFromAudioSampleBuffer(source,0,source.getNumSamples()),"pad WAV write");
    }
    ContinuousPadBank bank;bank.prepare(48000);bank.setFadeSeconds(.02);
    check(bank.load(0,fixture.getFile()).wasOk(),"pad load");
    check(bank.load(1,fixture.getFile()).wasOk(),"second pad load");
    juce::AudioBuffer<float> audio(2,128);
    auto block=[&]{audio.clear();bank.render(audio,1.f,20.f,20000.f,{});};
    block();check(audio.getMagnitude(0,128)==0,"pad autoplays after load");
    bank.trigger(0);float previous=0,maxJump=0;
    for(int b=0;b<400;++b)
    {
        if(b==100)bank.trigger(0);
        block();for(int i=0;i<128;++i){const auto value=audio.getSample(0,i);maxJump=juce::jmax(maxJump,std::abs(value-previous));previous=value;}
    }
    check(maxJump<.001f,"loop seam or repeated trigger discontinuity");
    check(bank.peak()>0,"continuous meter silent");
    bank.trigger(1);block();check(bank.selected()==1,"pad selection did not switch");
    bank.stop();for(int i=0;i<12;++i)block();check(audio.getMagnitude(0,128)<1e-6,"STOP did not fade to silence");
    bank.learn(0);bank.midi(juce::MidiMessage::controllerEvent(10,64,127));check(bank.learningTarget()==0,"pad learned sustain");
    bank.midi(juce::MidiMessage::controllerEvent(10,21,127));check(bank.mapping(0)==21&&bank.selected()==-1,"learn starts playback");
    bank.midi(juce::MidiMessage::controllerEvent(10,21,0));block();check(bank.selected()==-1,"CC release triggered pad");
    bank.midi(juce::MidiMessage::controllerEvent(10,21,127));block();check(bank.selected()==0,"CC press did not trigger pad");
    bank.learn(ContinuousPadBank::count);
    bank.midi(juce::MidiMessage::controllerEvent(10,48,51));
    check(bank.learningTarget()==-1&&bank.mapping(ContinuousPadBank::count)==48,
          "STOP Learn ignored a low-valued CC");
    bank.midi(juce::MidiMessage::controllerEvent(10,48,127));block();
    check(bank.selected()==-1,"learned STOP CC did not stop the active pad");
    bank.trigger(0);block();
    bank.midi(juce::MidiMessage::controllerEvent(10,48,127));block();
    check(bank.selected()==-1,"STOP requires a release message from the controller");
    bank.learn(ContinuousPadBank::count);
    bank.learn(ContinuousPadBank::count);
    check(bank.learningTarget()==-1 && bank.mapping(ContinuousPadBank::count)==48,
          "canceling STOP Learn erased its previous mapping");
    const auto saved=bank.save();bank.restore(saved);block();check(bank.selected()==-1&&audio.getMagnitude(0,128)==0,"restore autoplays");
    check(bank.mapping(0)==21&&bank.mapping(ContinuousPadBank::count)==48
          &&bank.path(0)==fixture.getFile().getFullPathName(),"pad settings lost");
    bank.learn(1);
    bank.midi(juce::MidiMessage::noteOn(2,60,(juce::uint8)100));block();
    check(bank.mapping(1)==188 && bank.selected()==-1,"Note Learn failed or autoplayed");
    bank.midi(juce::MidiMessage::noteOn(3,60,(juce::uint8)100));block();
    check(bank.selected()==-1,"learned note ignored its MIDI channel");
    bank.midi(juce::MidiMessage::noteOn(2,60,(juce::uint8)100));block();
    check(bank.selected()==1,"learned note did not trigger pad");
    bank.midi(juce::MidiMessage::noteOff(2,60));block();
    check(bank.selected()==1,"note release stopped continuous pad");
    const auto noteSaved=bank.save();bank.restore(noteSaved);block();
    check(bank.mapping(1)==188,"note mapping lost on restore");
    bank.setMidiChannel(5);
    bank.stop();block();
    bank.midi(juce::MidiMessage::noteOn(2,60,(juce::uint8)100));block();
    check(bank.selected()==-1,"pad bank ignored its MIDI channel filter");
    const auto channelSaved=bank.save();bank.setMidiChannel(0);bank.restore(channelSaved);
    check(bank.midiChannel()==5,"pad bank MIDI channel lost on restore");
    bank.setMidiChannel(0);
    auto p=std::make_unique<ClassicPlayerAudioProcessor>();
    p->setLayerType(1,ClassicPlayerAudioProcessor::LayerType::continuousPads);
    for (int pad = 0; pad < ContinuousPadBank::count; ++pad)
        check(p->continuousPads(1).path(pad) == "@factory-pad:" + ContinuousPadBank::noteName(pad),
              "factory continuous pad missing or out of chromatic order");
    p->continuousPads(1).restore(saved);
    auto routing=p->layerConfig(1);routing.midiChannel=1;p->setLayerConfig(1,routing);
    p->continuousPads(1).learn(ContinuousPadBank::count);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(
        *p,juce::MidiMessage::controllerEvent(3,55,41));
    check(p->continuousPads(1).mapping(ContinuousPadBank::count)==55,
          "STOP Learn was blocked by the layer MIDI channel filter");
    p->prepareToPlay(48000,128);
    ContinuousPadRegressionAccess::activateForTest(*p);
    juce::AudioBuffer<float> routedAudio(2,128);
    juce::MidiBuffer routedMidi;
    const auto playBlock = [&] { routedAudio.clear();p->processBlock(routedAudio,routedMidi);routedMidi.clear(); };
    p->continuousPads(1).trigger(0);playBlock();
    check(p->continuousPads(1).selected()==0,"pad fixture failed to start");
    p->setLayerMidiDevice(1,"another-controller");
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(
        *p,juce::MidiMessage::controllerEvent(3,55,127));
    playBlock();
    check(p->continuousPads(1).selected()==-1,
          "standalone STOP was filtered by layer MIDI device/channel");
    p->continuousPads(1).trigger(0);playBlock();
    routedMidi.addEvent(juce::MidiMessage::controllerEvent(3,55,127),0);
    playBlock();
    check(p->continuousPads(1).selected()==-1,
          "host STOP was filtered by layer MIDI channel");
    p->continuousPads(1).clearMapping(ContinuousPadBank::count);
    check(p->continuousPads(1).mapping(ContinuousPadBank::count)==-1,
          "STOP mapping could not be removed");
    // Standalone: the host MIDI buffer is empty, so the pad strip must be driven by the incoming callback.
    p->padStrip().loadFactoryPad(0);p->padStrip().loadFactoryPad(1);
    p->padStrip().learn(0);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::controllerEvent(5,22,127));
    check(p->padStrip().mapping(0)==22,"pad strip Learn missed the CC");
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::controllerEvent(5,22,0));
    p->padStrip().stop();playBlock();
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::controllerEvent(5,22,127));
    playBlock();
    check(p->padStrip().selected()==0,"pad strip CC from the standalone callback did not trigger the pad");
    p->padStrip().learn(1);
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::noteOn(2,40,(juce::uint8)100));
    playBlock();
    check(p->padStrip().mapping(1)==168,"pad strip Learn missed the note");
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::noteOn(2,40,(juce::uint8)100));
    playBlock();
    check(p->padStrip().selected()==1,"pad strip note from the standalone callback did not trigger the pad");
    p->beginMidiLearn(1,ClassicPlayerAudioProcessor::LearnTarget::volume);
    p->beginMidiLearn(1,ClassicPlayerAudioProcessor::LearnTarget::volume);
    check(!p->isMidiLearning(1,ClassicPlayerAudioProcessor::LearnTarget::volume),
          "second click did not cancel layer Learn");
    // UI Learn/mapped knobs must see a controller even when every layer listens to another device.
    p->setLayerMidiDevice(0,"another-controller");p->setLayerMidiDevice(1,"another-controller");
    p->setUiMidiLearnActive(true);
    { int a,b,c; while (p->popRawCC(a,b,c)) {} }
    ContinuousPadRegressionAccess::handleIncomingMidiMessage(*p,juce::MidiMessage::controllerEvent(1,30,90));
    { int cc=-1,ch=-1,v=-1; check(p->popRawCC(cc,ch,v)&&cc==30&&v==90,"UI Learn missed a controller from an unrouted device");
      check(!p->popRawCC(cc,ch,v),"UI controller queued twice"); }
    p->setUiMidiLearnActive(false);
    p->beginDrumPadMidiLearn(0);
    p->beginDrumPadMidiLearn(0);
    check(!p->isDrumPadMidiLearning(0), "second click did not cancel drum pad Learn");
    p->beginDrumPadMidiLearn(0);
    p->beginDrumPadMidiLearn(1);
    check(!p->isDrumPadMidiLearning(0) && p->isDrumPadMidiLearning(1),
          "two drum pads stayed in Learn at once");
    p->clearDrumPadMidiLearn(1);
    check(!p->isDrumPadMidiLearning(1) && p->drumPadMidiMapping(1).isEmpty(),
          "drum pad mapping could not be removed");
    juce::MemoryBlock state;p->getStateInformation(state);p->setStateInformation(state.getData(),(int)state.getSize());
    check(p->layerType(1)==ClassicPlayerAudioProcessor::LayerType::continuousPads&&p->continuousPads(1).mapping(0)==21,"program lost continuous pads");
    p->removeLayer(0);check(p->layerType(0)==ClassicPlayerAudioProcessor::LayerType::continuousPads&&p->continuousPads(0).mapping(0)==21,"removal lost pad bank");
    std::cout<<"Continuous pads: looping, resampling, crossfade, STOP, MIDI, persistence and layer move passed\n";
}
struct LiveSetLayoutRegressionAccess
{
    static void analogPolyphonyUi()
    {
        auto processor=std::make_unique<ClassicPlayerAudioProcessor>();
        processor->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::analog);
        auto editor=std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor,false);
        editor->setVisible(true);editor->activationPanel.setVisible(false);
        bool opened=false;
        for(auto* child:editor->strips[0]->getChildren())
            if(auto* button=dynamic_cast<juce::TextButton*>(child))
                if(button->getButtonText()=="EDITAR" && button->onClick)
                {button->onClick();opened=true;break;}
        check(opened,"Analog edit button not found");
        auto* dialog=juce::Component::getCurrentlyModalComponent();
        check(dialog!=nullptr,"Analog editor did not open");
        int selectors=0;
        const auto visit=[&](auto&& self,juce::Component& component)->void
        {
            if(auto* combo=dynamic_cast<juce::ComboBox*>(&component))
                if(combo->getNumItems()>0 && combo->getItemText(0).contains("VOZES"))
                {++selectors;check(!combo->isVisible(),"Moog still exposes polyphony selector");}
            for(auto* child:component.getChildren())self(self,*child);
        };
        visit(visit,*dialog);check(selectors>0,"Analog routing controls not inspected");
        dialog->exitModalState(0);
        juce::Timer::callAfterDelay(150,[]{juce::MessageManager::getInstance()->stopDispatchLoop();});
        juce::MessageManager::getInstance()->runDispatchLoop();
        std::cout<<"Moog editor has no visible polyphony selector; fixed 32-voice routing passed\n";
    }

    static void layerContextMenu()
    {
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>();
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        editor->setSize(1280, 740);
        editor->setVisible(true);
        editor->activationPanel.setVisible(false);
        auto* strip = editor->strips[0].get();
        check(strip != nullptr, "missing layer strip");
        const auto before = processor->activeLayerCount();
        const auto modalBefore = juce::Component::getNumCurrentlyModalComponents();
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<float> point { 10.0f, 10.0f };
        const juce::MouseEvent click(juce::Desktop::getInstance().getMainMouseSource(),
            point, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, strip, strip, now, point, now, 1, false);
        strip->mouseDown(click);
        strip->mouseDown(click); // component + recursive-listener delivery
        check(juce::Component::getNumCurrentlyModalComponents() == modalBefore + 1,
              "duplicate layer context menus were opened");
        auto* popup = juce::Component::getCurrentlyModalComponent();
        check(popup != nullptr, "layer popup was not modal");
        // Use the menu's real selection path, including hiding its window.
        popup->keyPressed(juce::KeyPress(juce::KeyPress::upKey));
        popup->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
        juce::Timer::callAfterDelay(150, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        check(processor->activeLayerCount() == before - 1, "context action did not remove layer");
        check(juce::Component::getNumCurrentlyModalComponents() == modalBefore,
              "context menu remained after deleting the layer");
        std::cout << "Layer context menu duplicate delivery and delete dismissal passed\n";
    }

    static void responsiveUi(const char* screenshot)
    {
        juce::TemporaryFile storage;
        const auto root = storage.getFile();
        check(root.createDirectory().wasOk(), "responsive UI storage");
        struct Cleanup { juce::File root; ~Cleanup() { root.deleteRecursively(); } } cleanup { root };
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
        processor->setLayerType(5, ClassicPlayerAudioProcessor::LayerType::drumPads);
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        editor->setVisible(true);
        editor->activationPanel.setVisible(false);
        for (auto& strip : editor->strips) if (strip) strip->refresh();
        for (const auto size : { juce::Point<int>(1600, 900), juce::Point<int>(1280, 740),
                                 juce::Point<int>(1024, 560), juce::Point<int>(800, 480) })
        {
            editor->setSize(size.x, size.y);
            check(editor->interfaceCanvas.getWidth() >= 1440
                  && editor->interfaceCanvas.getHeight() >= 900, "interface squeezed instead of scaled");
            for (auto* component : std::array<juce::Component*, 6> {
                     &editor->skinSelector, &editor->audioMidiSettingsButton,
                     &editor->keyboardVisibilityButton, &editor->recordingButton,
                     &editor->cpuMeter, &editor->panicButton })
            {
                const auto bounds = editor->getLocalArea(component, component->getLocalBounds());
                check(editor->getLocalBounds().expanded(1).contains(bounds), "scaled control outside window");
            }
            const auto buttonCentre = editor->getLocalPoint(&editor->recordingButton,
                editor->recordingButton.getLocalBounds().getCentre());
            const auto* hit = editor->getComponentAt(buttonCentre);
            check(hit == &editor->recordingButton || editor->recordingButton.isParentOf(hit),
                  "scaled button hit testing incorrect");
            check(!editor->layerViewport.getVerticalScrollBar().isVisible(),
                  "responsive UI added vertical scrolling");
            check(!editor->layerViewport.getHorizontalScrollBar().isVisible(),
                  "six-layer fixture requires horizontal scrolling");
            for (int layer = 0; layer < 6; ++layer)
                check(editor->strips[(size_t) layer]->getHeight() >= 500,
                      "responsive UI flattened a layer");
            if (screenshot != nullptr)
            {
                const auto file = juce::File(juce::String(screenshot) + "-"
                    + juce::String(size.x) + "x" + juce::String(size.y) + ".png");
                juce::FileOutputStream stream(file);
                juce::PNGImageFormat png;
                check(stream.openedOk() && png.writeImageToStream(
                    editor->createComponentSnapshot(editor->getLocalBounds()), stream),
                    "responsive screenshot");
            }
        }
        std::cout << "Proportional UI scaling, visible controls and hit testing passed\n";
    }
    static void layerColours(const char* screenshot)
    {
        juce::TemporaryFile storage;
        const auto root = storage.getFile();
        check(root.createDirectory().wasOk(), "colour test storage");
        struct Cleanup { juce::File root; ~Cleanup() { root.deleteRecursively(); } } cleanup { root };
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        editor->setSize(1280, 720);
        editor->activationPanel.setVisible(false);
        editor->strips[0]->setOutlineColour(juce::Colour(0xff22c58b));
        editor->strips[0]->setChannelColour(juce::Colour(0xffe5394b));
        editor->strips[1]->setOutlineColour(juce::Colour(0xffff9138));
        editor->strips[1]->setChannelColour(juce::Colour(0xff138cff));
        auto before = editor->strips[0]->createComponentSnapshot(editor->strips[0]->getLocalBounds());
        juce::File saved;
        check(processor->saveProgramToFile(root.getChildFile("Colours.ckprogram"), saved).wasOk(), "save channel colours");
        editor->strips[0]->setOutlineColour(juce::Colours::yellow);
        editor->strips[0]->setChannelColour(juce::Colours::blue);
        check(processor->loadProgram(saved).wasOk(), "reload channel colours");
        editor->refreshAfterProgramLoad();
        auto after = editor->strips[0]->createComponentSnapshot(editor->strips[0]->getLocalBounds());
        check(before.getPixelAt(60, 3) == after.getPixelAt(60, 3), "outline colour not restored");
        check(before.getPixelAt(8, 180) == after.getPixelAt(8, 180), "channel colour not restored");
        check(before.getPixelAt(60, 3) != before.getPixelAt(8, 180), "outline and channel colour not independent");
        if (screenshot != nullptr)
        {
            juce::FileOutputStream stream { juce::File(screenshot) };
            juce::PNGImageFormat png;
            check(stream.openedOk() && png.writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds()), stream),
                  "channel colours screenshot");
        }
        check(processor->removeLayer(0), "remove coloured layer");
        check(processor->parameters.state.getProperty("layerChannelColour1").toString()
              == juce::Colour(0xff138cff).toString(), "channel colour did not follow moved layer");
        std::cout << "Independent channel/outline colours, preset persistence and layer removal passed\n";
    }

    static void displayPreferences()
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "Classic Player";
        options.filenameSuffix = "ui-settings";
        options.osxLibrarySubFolder = "Application Support";
        juce::PropertiesFile preferences(options);
        const auto preferenceFile = preferences.getFile();
        struct RestorePreferenceFile
        {
            juce::File file;
            bool existed;
            juce::String original;
            ~RestorePreferenceFile() { if (existed) file.replaceWithText(original); else file.deleteFile(); }
        } restore { preferenceFile, preferenceFile.existsAsFile(), preferenceFile.loadFileAsString() };
        preferences.setValue("uiVirtualKeyboardVisible", true);
        preferences.setValue("uiDisplaySpectrum", false);
        preferences.saveIfNeeded();
        const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("classic-display-" + juce::Uuid().toString());
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        check(editor->virtualKeyboardVisible, "initial keyboard visibility");
        editor->keyboardVisibilityButton.onClick();
        editor->setDisplaySpectrumMode(true);
        check(!editor->virtualKeyboardVisible && editor->chordLabel.spectrumMode, "display toggle");
        editor.reset(); processor.reset();
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        processor->parameters.state.setProperty("uiVirtualKeyboardVisible", true, nullptr);
        processor->parameters.state.setProperty("uiDisplaySpectrum", false, nullptr);
        editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        check(!editor->virtualKeyboardVisible && !editor->keyboard.isVisible()
              && editor->chordLabel.spectrumMode, "fresh standalone lost saved display preferences");
        editor.reset(); processor.reset();
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_VST3);
        processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        processor->parameters.state.setProperty("uiVirtualKeyboardVisible", true, nullptr);
        processor->parameters.state.setProperty("uiDisplaySpectrum", false, nullptr);
        editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        check(editor->virtualKeyboardVisible && !editor->chordLabel.spectrumMode,
              "VST session state must take precedence over global preferences");
        editor.reset(); processor.reset(); root.deleteRecursively();
        std::cout << "Standalone display preferences survive restart; VST session state remains independent\n";
    }

    static void display(const char* screenshot)
    {
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>();
        processor->prepareToPlay(48000, 256);
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        editor->setSize(1280, 720);
        editor->activationPanel.setVisible(false);
        editor->setDisplaySpectrumMode(true);
        check(editor->chordLabel.spectrumMode
              && (bool)processor->parameters.state.getProperty("uiDisplaySpectrum"), "display selection not saved");
        juce::AudioBuffer<float> audio(1, ClassicPlayerAudioProcessor::spectrumSampleCount);
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample(0, i, 0.3f * (float)std::sin(juce::MathConstants<double>::twoPi * i * 1000.0 / 48000.0));
        ContinuousPadRegressionAccess::captureSpectrum(*processor, audio);
        editor->chordLabel.refreshSpectrum(*processor);
        const auto image = editor->chordLabel.createComponentSnapshot(editor->chordLabel.getLocalBounds());
        int colourPixels = 0;
        for (int y = 0; y < image.getHeight() - 20; ++y)
            for (int x = 0; x < image.getWidth(); ++x)
                if (image.getPixelAt(x, y).getSaturation() > 0.4f
                    && image.getPixelAt(x, y).getBrightness() > 0.15f) ++colourPixels;
        check(colourPixels > 100, "spectrum did not draw audio bars");
        if (screenshot != nullptr)
        {
            juce::FileOutputStream stream { juce::File(screenshot) };
            juce::PNGImageFormat png;
            check(stream.openedOk() && png.writeImageToStream(
                editor->createComponentSnapshot(editor->getLocalBounds()), stream), "display screenshot");
        }
        editor.reset();
        editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        check(editor->chordLabel.spectrumMode, "display mode lost when reopening editor");
        editor->setDisplaySpectrumMode(false);
        check(!editor->chordLabel.spectrumMode, "display did not return to chords");
        std::cout << "Spectrum drawing, mode switch and persistence passed\n";
    }

    static void silverUi(const char* screenshot, int skin = 5)
    {
        std::cerr << "[ui-regression] preparing isolated processor" << std::endl;
        juce::TemporaryFile storage;
        const auto root = storage.getFile();
        check(root.createDirectory().wasOk(), "Silver UI temporary storage");
        struct Cleanup { juce::File root; ~Cleanup() { root.deleteRecursively(); } } cleanup { root };
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        processor->setLayerType(0, ClassicPlayerAudioProcessor::LayerType::hammond);
        processor->setLayerType(1, ClassicPlayerAudioProcessor::LayerType::analog);
        processor->setLayerType(2, ClassicPlayerAudioProcessor::LayerType::dx7);
        {
            std::cerr << "[ui-regression] constructing editor" << std::endl;
            // Keep the UI regression offline and prevent a license-validation
            // worker from outliving the short-lived test editor on CI runners.
            auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
            editor->activationPanel.setVisible(false);
            std::cerr << "[ui-regression] applying skin " << skin << std::endl;
            editor->setUiSkin(skin, false);
            for (const auto size : { juce::Point<int>(900, 600), juce::Point<int>(1280, 720) })
            {
                std::cerr << "[ui-regression] checking layout " << size.x << 'x' << size.y << std::endl;
                editor->setSize(size.x, size.y);
                check(editor->languageSelector.getNumChildComponents() == 3, "Three language flags required");
                for (int language = 1; language <= 3; ++language)
                {
                    editor->languageSelector.setSelectedId(language, juce::dontSendNotification);
                    int selected = 0;
                    for (auto* child : editor->languageSelector.getChildren())
                    {
                        check(editor->languageSelector.getLocalBounds().contains(child->getBounds()), "Language flag clipped");
                        check(child->getWidth() >= 35 && child->getHeight() >= 26, "Language flag too small");
                        if (auto* button = dynamic_cast<juce::Button*>(child)) selected += button->getToggleState() ? 1 : 0;
                    }
                    check(selected == 1 && editor->languageSelector.getSelectedId() == language, "Flag selection is not exclusive");
                }
                check(editor->interfaceCanvas.getLocalBounds().contains(editor->cpuMeter.getBounds()), "CPU meter clipped");
            }
            editor->languageSelector.setSelectedId(editor->uiLanguage + 1, juce::dontSendNotification);
            if (screenshot != nullptr)
            {
                juce::FileOutputStream stream { juce::File(screenshot) };
                juce::PNGImageFormat png;
                check(stream.openedOk() && png.writeImageToStream(
                    editor->createComponentSnapshot(editor->getLocalBounds()), stream), "Silver UI screenshot");
            }
        }
        std::cerr << "[ui-regression] editor destroyed" << std::endl;
        std::cout << "Silver skin and language flags layout passed\n";
    }

    static void run(const char* screenshot)
    {
        juce::TemporaryFile storage;
        const auto root=storage.getFile();
        check(root.createDirectory().wasOk(),"Live Set temporary storage");
        struct Cleanup { juce::File directory; ~Cleanup() { directory.deleteRecursively(); } } cleanup { root };
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        auto processor = std::make_unique<ClassicPlayerAudioProcessor>(root);
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
        while (processor->activeLayerCount()>2)
            check(processor->removeLayer(processor->activeLayerCount()-1),"Live Set fixture layers");
        processor->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::hammond);
        processor->setLayerType(1,ClassicPlayerAudioProcessor::LayerType::analog);
        juce::File program;
        check(processor->saveProgram("Test instruments",program).wasOk(),"Live Set fixture program");
        check(processor->assignLiveSetSlot(0,0,program).wasOk(),"Live Set fixture assignment");
        check(processor->liveSetSlotLayerSummary(0,0)=="2 CAMADAS","built-in instruments missing from layer count");
        auto editor = std::make_unique<ClassicPlayerAudioProcessorEditor>(*processor, false);
        editor->showLiveSet(true);
        editor->activationPanel.setVisible(false);
        for (auto size : { juce::Point<int>(1280,700), juce::Point<int>(1000,600) })
        {
            editor->setSize(size.x,size.y);
            editor->showLiveSet(false);
            check(editor->audioMidiSettingsButton.isVisible(),"standalone audio settings button hidden");
            check(editor->audioMidiSettingsButton.getWidth()>=120
                &&editor->audioMidiSettingsButton.getHeight()>=24,"audio settings button collapsed");
            check(editor->interfaceCanvas.getLocalBounds().contains(editor->audioMidiSettingsButton.getBounds()),"audio settings button clipped");
            check(!editor->audioMidiSettingsButton.getBounds().intersects(editor->keyboardVisibilityButton.getBounds()),
                  "audio settings overlaps keyboard toggle");
            const std::array<juce::Component*,10> mixerFooter {{ &editor->recordingButton,
                &editor->recordingStatus, &editor->keyboardVisibilityButton, &editor->audioMidiSettingsButton,
                &editor->skinCaption, &editor->skinSelector, &editor->updateButton, &editor->backupButton,
                &editor->panicButton, &editor->panicLearnButton }};
            int previousRight=0;
            for(auto* control:mixerFooter)
            {
                const auto bounds=control->getBounds();
                if(bounds.isEmpty()) continue; // hidden on purpose (the virtual keyboard toggle is now part of PALCO / MIXER)
                check(editor->interfaceCanvas.getLocalBounds().contains(bounds),"mixer footer clipped");
                check(bounds.getX()>=previousRight,"mixer footer order or overlap");
                check(bounds.getY()==editor->recordingButton.getY(),"mixer footer not on one row");
                check(!bounds.intersects(editor->cpuMeter.getBounds()),"CPU overlaps mixer footer");
                previousRight=bounds.getRight();
            }
            editor->showLiveSet(true);
            check(editor->liveSettingsButton.isVisible(),"Live Set settings entry hidden");
            check(!editor->audioMidiSettingsButton.isVisible(),"mixer audio button overlaps Live Set");
            const std::array<juce::Component*,8> footerControls {{ &editor->livePreviousButton,
                &editor->liveNextButton, &editor->editLiveSetButton, &editor->backupButton,
                &editor->skinCaption, &editor->skinSelector, &editor->panicButton, &editor->panicLearnButton }};
            for(size_t i=0;i<footerControls.size();++i)
            {
                const auto bounds=footerControls[i]->getBounds();
                check(editor->interfaceCanvas.getLocalBounds().contains(bounds),"Live Set footer clipped");
                for(size_t j=i+1;j<footerControls.size();++j)
                    check(!bounds.intersects(footerControls[j]->getBounds()),"Live Set footer controls overlap");
                for(auto& card:editor->liveSetSlotButtons)
                    check(!bounds.intersects(card.getBounds()),"Live Set footer overlaps cards");
            }
            for(auto& bank:editor->liveSetBankButtons)
                check(!editor->userLabel.getBounds().intersects(bank.getBounds()),"Live Set user label overlaps banks");

            for (size_t i=0;i<editor->liveSetSlotButtons.size();++i)
            {
                const auto bounds=editor->liveSetSlotButtons[i].getBounds();
                check(editor->interfaceCanvas.getLocalBounds().contains(bounds),"Live Set card clipped");
                check(bounds.getWidth()>200 && bounds.getHeight()>150,"Live Set card too small");
                check(!editor->liveSetSlotLearnButtons[i].isVisible(),"Learn visible outside edit mode");
                for (size_t j=i+1;j<editor->liveSetSlotButtons.size();++j)
                    check(!bounds.intersects(editor->liveSetSlotButtons[j].getBounds()),"Live Set cards overlap");
            }
        }
        editor->liveSetSlotButtons[0].onClick();
        // Switching uses a short asynchronous fade before loading the slot.
        // Run pending timers so this checks the completed switch, not the
        // state immediately after clicking the card.
        for (int attempt = 0; attempt < 30
             && !(bool) editor->liveSetSlotButtons[0].getProperties()["liveActive"]; ++attempt)
        {
            juce::Thread::sleep(20);
            juce::Timer::callPendingTimersSynchronously();
        }
        check(editor->programBox.getText() == "Test instruments",
              "Live Set selection left the previous program name in Save");
        check(processor->activeLayerCount()==2,"Live Set load changed layer count");
        check(processor->layerType(0)==ClassicPlayerAudioProcessor::LayerType::hammond,
              "Live Set load changed instrument");
        check((bool)editor->liveSetSlotButtons[0].getProperties()["liveActive"],"loaded card not highlighted");
        editor->liveNextButton.onClick();
        check(!(bool)editor->liveSetSlotButtons[0].getProperties()["liveActive"],"wrong bank highlighted");
        editor->livePreviousButton.onClick();
        check((bool)editor->liveSetSlotButtons[0].getProperties()["liveActive"],"loaded card lost on bank return");
        editor->editLiveSetButton.onClick();
        check(editor->liveSetSlotLearnButtons[0].isVisible(),"edit MIDI Learn hidden");
        editor->editLiveSetButton.onClick();
        editor->showLiveSet(false);
        check(editor->master.getSliderStyle()==juce::Slider::RotaryHorizontalVerticalDrag,"mixer master style not restored");
        editor->showLiveSet(true);
        if (screenshot != nullptr)
        {
            editor->setSize(1280,700);
            const char* names[]={"Piano + Pad","Worship Atmosphere","EP + Strings","Organ Leslie",
                                 "Piano Solo","Brass Layer","Synth Lead","Guitar + Pad"};
            for (size_t i=0;i<8;++i)
            {
                auto& props=editor->liveSetSlotButtons[i].getProperties();
                props.set("liveTitle",names[i]);
                props.set("liveSummary",i==4||i==6?"1 CAMADA":i==1?"3 CAMADAS":"2 CAMADAS");
            }
            const auto image=editor->createComponentSnapshot(editor->getLocalBounds());
            juce::FileOutputStream stream{juce::File(screenshot)};
            juce::PNGImageFormat png;
            check(stream.openedOk()&&png.writeImageToStream(image,stream),"Live Set screenshot");
            editor->showLiveSet(false);
            juce::FileOutputStream mixerStream{juce::File(juce::String(screenshot)+".mixer.png")};
            check(mixerStream.openedOk()&&png.writeImageToStream(
                editor->createComponentSnapshot(editor->getLocalBounds()),mixerStream),"mixer audio settings screenshot");
        }
        editor->showLiveSet(false);
        processor->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::drumPads);
        processor->setLayerType(1,ClassicPlayerAudioProcessor::LayerType::continuousPads);
        for(int i=0;i<2;++i)editor->strips[(size_t)i]->refresh();
        editor->setSize(1280,700);editor->layoutLayerStrips();
        check(editor->strips[0]->getWidth()>=420&&editor->strips[1]->getWidth()>=420,"pad strips not widened");
        for(int layer=0;layer<2;++layer)
        {
            int visiblePads=0;
            std::function<void(juce::Component&)> inspect=[&](juce::Component& component)
            {
                for(auto* child:component.getChildren())if(child->isVisible())
                {
                    check(component.getLocalBounds().contains(child->getBounds()),"pad control outside layer");
                    if(child->getName().startsWith("DRUM_PAD_")){++visiblePads;check(child->getWidth()>=50&&child->getHeight()>=30,"pad too small");}
                    if(auto* button=dynamic_cast<juce::TextButton*>(child))
                        check(button->getButtonText()!="LOAD"&&button->getButtonText()!="LEARN","configuration button visible in mixer pad layer");
                    inspect(*child);
                }
            };
            inspect(*editor->strips[(size_t)layer]);check(visiblePads==(layer==0?8:12),"wrong visible pad count");
        }
        if(screenshot)
        {juce::FileOutputStream out{juce::File(juce::String(screenshot)+".pads.png")};juce::PNGImageFormat png;
         check(png.writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds()),out),"pad screenshot");}
        std::cout<<"Live Set and 1280x700 pad layout passed\n";
    }
};
using Configs=std::array<HammondEngine::Config,HammondEngine::layerCount>;
static Configs configs(){
    Configs c;for(auto& x:c)x.routing.enabled=false;
    c[0].routing.enabled=true;c[0].routing.reverb=0;c[0].routing.release=5;c[0].leslie=0;
    c[0].click=c[0].leakage=c[0].drive=0;return c;
}
static std::vector<float> render(int block,double rate,bool routed,bool allBars=false)
{
    auto engine=std::make_unique<HammondEngine>();engine->prepare(rate,block);
    auto c=configs();c[0].bars={0,0,8,0,0,0,0,0,0};if(allBars)c[0].bars.fill(8);
    std::vector<float> result;
    for(int start=0;start<16000;start+=block){
        const int count=std::min(block,16000-start);
        juce::AudioBuffer<float> out(2,count);out.clear();juce::MidiBuffer midi;
        const auto add=[&](int at,juce::MidiMessage m){if(at>=start&&at<start+count)midi.addEvent(m,at-start);};
        add(73,juce::MidiMessage::noteOn(1,71,.8f));add(73,juce::MidiMessage::noteOn(1,72,.8f));
        add(4049,juce::MidiMessage::noteOff(1,71));add(8051,juce::MidiMessage::noteOff(1,72));
        std::array<juce::MidiBuffer,HammondEngine::layerCount> local;
        juce::MidiBuffer empty;
        if(routed)local[0].swapWith(midi);
        engine->process(out,routed?empty:midi,c,routed?&local:nullptr);
        // This legacy test checks envelope shape/discontinuities at the old
        // reference level. Actual output calibration has its own DX7 test.
        for (int i=0;i<count;++i) result.push_back(out.getSample(0,i)/HammondEngine::outputCalibration);
    }
    return result;
}
static float hammondCompressorRms(float mix, float attack, float makeup,
                                  int firstSample, int lastSample)
{
    auto engine = std::make_unique<HammondEngine>();
    engine->prepare(48000.0, 128);
    auto c = configs();
    c[0].bars.fill(8);
    c[0].routing.compressor = mix;
    c[0].routing.compressorThreshold = -45.0f;
    c[0].routing.compressorRatio = 8.0f;
    c[0].routing.compressorAttack = attack;
    c[0].routing.compressorRelease = 180.0f;
    c[0].routing.compressorMakeup = makeup;
    double power = 0.0;
    int count = 0;
    for (int start = 0; start < 16000; start += 128)
    {
        juce::AudioBuffer<float> audio(2, 128);
        audio.clear();
        juce::MidiBuffer midi;
        if (start == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
        engine->process(audio, midi, c);
        for (int sample = 0; sample < 128; ++sample)
            if (start + sample >= firstSample && start + sample < lastSample)
            {
                const auto value = audio.getSample(0, sample);
                power += (double) value * value;
                ++count;
            }
    }
    return (float) std::sqrt(power / (double) std::max(1, count));
}
static void hammondOutputCalibrationRegression()
{
    juce::TemporaryFile fixture(".syx");
    check(fixture.getFile().replaceWithData(
        ClassicPlayerAssets::Classic_Keys_DX7__Divine_Masquerade_1_syx,
        ClassicPlayerAssets::Classic_Keys_DX7__Divine_Masquerade_1_syxSize), "DX7 reference bank fixture");
    const auto measure = [&](bool organ, float gain)
    {
        auto h=std::make_unique<HammondEngine>();auto d=std::make_unique<Dx7Engine>();
        h->prepare(48000,256);d->prepare(48000,256);
        auto hc=configs();hc[0]=HammondEngine::preset(0);hc[0].routing.enabled=true;
        hc[0].routing.gain=gain;hc[0].routing.reverb=0;
        std::array<Sf2Engine::LayerConfig,Sf2Engine::layerCount> dc;
        for(auto& c:dc)c.enabled=false;
        // Mirror the real processor's DX7 calibration; comparing raw engines
        // without this trim would over-amplify Hammond by 18 dB.
        dc[0].enabled=true;dc[0].gain=gain*juce::Decibels::decibelsToGain(-18.0f);
        dc[0].dx7Chorus=0;dc[0].reverb=0;
        check(d->loadSysEx(0,fixture.getFile()).wasOk(),"DX7 reference load");
        double energy=0;int count=0;
        for(int block=0;block<96;++block)
        {
            juce::AudioBuffer<float> audio(2,256);audio.clear();juce::MidiBuffer midi;
            if(block==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,(juce::uint8)100),0);
            if(organ)h->process(audio,midi,hc);else d->process(audio,midi,nullptr,dc);
            if(block>=20)for(int ch=0;ch<2;++ch)for(int i=0;i<256;++i)
            {const auto x=audio.getSample(ch,i);check(std::isfinite(x),"nonfinite calibrated output");energy+=x*x;++count;}
        }
        return std::sqrt(energy/count);
    };
    const auto dx=measure(false,.8f),h=measure(true,.8f),half=measure(true,.4f);
    const auto difference=20*std::log10(h/dx);
    check(std::abs(difference)<3.0,"initial Hammond output is not aligned with DX7 reference");
    check(std::abs(half/h-.5)<.001,"Hammond calibration changed fader response");
    std::cout<<"Hammond/DX7 reference RMS "<<h<<" / "<<dx<<" difference dB "<<difference<<"\n";
}

static void hammondCompressorRegression()
{
    const auto dry = hammondCompressorRms(0.0f, 0.1f, 0.0f, 8000, 12000);
    const auto wet = hammondCompressorRms(100.0f, 0.1f, 0.0f, 8000, 12000);
    const auto makeup = hammondCompressorRms(100.0f, 0.1f, 12.0f, 8000, 12000);
    check(dry > 0.001f && wet < dry * 0.8f,
          "Hammond COMP did not reduce a sustained signal above threshold");
    check(makeup > wet * 1.5f,
          "Hammond compressor ignored the layer makeup control");
    const auto fast = hammondCompressorRms(100.0f, 0.1f, 0.0f, 1000, 3000);
    const auto slow = hammondCompressorRms(100.0f, 100.0f, 0.0f, 1000, 3000);
    check(slow > fast * 1.05f,
          "Hammond compressor ignored the layer attack control");
}

static void hammondIdleWakeRegression()
{
    auto engine = std::make_unique<HammondEngine>();
    engine->prepare(48000.0, 128);
    auto c = configs();
    c[0].routing.sustainEnabled = true;
    c[0].routing.reverb = 40.0f;
    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    for (int block = 0; block < 100; ++block)
    {
        audio.clear();
        engine->process(audio, midi, c);
        check(audio.getMagnitude(0, 128) == 0.0f, "idle Hammond produced audio");
    }
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 64);
    audio.clear();
    engine->process(audio, midi, c);
    check(audio.getMagnitude(0, 0, 64) == 0.0f, "idle wake ignored MIDI offset");
    midi.clear();
    float sounding = 0.0f;
    for (int block = 0; block < 12; ++block)
    {
        audio.clear();
        engine->process(audio, midi, c);
        sounding = std::max(sounding, audio.getMagnitude(0, 128));
    }
    check(sounding > 0.0001f, "Hammond did not wake for a note");
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    audio.clear();
    engine->process(audio, midi, c);
    midi.clear();
    audio.clear();
    engine->process(audio, midi, c);
    check(audio.getMagnitude(0, 128) > 0.00001f, "idle optimization cut pedal sustain");
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    audio.clear();
    engine->process(audio, midi, c);
    check(audio.getMagnitude(0, 128) > 0.00001f, "idle optimization cut release tail");
    midi.clear();
    for (int block = 0; block < 1500; ++block)
    {
        audio.clear();
        engine->process(audio, midi, c);
    }
    midi.addEvent(juce::MidiMessage::noteOn(1, 67, 0.8f), 0);
    audio.clear();
    engine->process(audio, midi, c);
    midi.clear();
    sounding = 0.0f;
    for (int block = 0; block < 12; ++block)
    {
        audio.clear();
        engine->process(audio, midi, c);
        sounding = std::max(sounding, audio.getMagnitude(0, 128));
    }
    check(sounding > 0.0001f, "Hammond did not wake after its effect tail");
}

static void benchmarkIdleHammond()
{
    constexpr int blocks = 3000;
    constexpr int blockSize = 512;
    constexpr double rate = 48000.0;
    const auto measure = [](bool forceFullPath)
    {
        auto engine = std::make_unique<HammondEngine>();
        engine->prepare(rate, blockSize);
        auto c = configs();
        juce::AudioBuffer<float> audio(2, blockSize);
        juce::MidiBuffer midi;
        // A harmless unmapped CC keeps the previous full processing path
        // active without creating notes; it adds a small MIDI handling cost.
        if (forceFullPath)
            midi.addEvent(juce::MidiMessage::controllerEvent(1, 99, 0), 0);
        const auto start = std::chrono::steady_clock::now();
        for (int block = 0; block < blocks; ++block)
        {
            audio.clear();
            engine->process(audio, midi, c);
        }
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    const auto full = measure(true);
    const auto idle = measure(false);
    const auto audioSeconds = blocks * blockSize / rate;
    std::cout << "Hammond idle benchmark: full path " << full / audioSeconds * 100.0
              << "% of audio deadline; sleeping path " << idle / audioSeconds * 100.0
              << "%; elapsed ratio " << idle / full << '\n';
}
static void nativeWindowStyle()
{
    auto processor = std::make_unique<ClassicPlayerAudioProcessor>();
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    const auto flags = editor->getLookAndFeel().getAlertBoxWindowFlags();
    check((flags & juce::ComponentPeer::windowHasTitleBar) != 0, "missing native dialog title bar");
    check((flags & juce::ComponentPeer::windowHasCloseButton) != 0, "missing native dialog close button");
    // AlertWindow's layout dereferences the primary display. Headless CI and
    // sandboxed macOS tests can have no display; still verify the style flags.
    if (!juce::Desktop::getInstance().getDisplays().displays.isEmpty())
    {
        juce::AlertWindow dialog("Window style test", {}, juce::MessageBoxIconType::NoIcon);
        dialog.setLookAndFeel(&editor->getLookAndFeel());
        const auto native = dialog.isUsingNativeTitleBar();
        dialog.setLookAndFeel(nullptr);
        check(native, "dialog did not adopt native title bar");
    }
    else
        std::cout << "No display: native dialog instantiation skipped\n";
    std::cout << "Native dialog title bar and close flags passed\n";
}

static void analogEditorLifecycle()
{
    auto processor=std::make_unique<ClassicPlayerAudioProcessor>();
    processor->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::analog);
    check(processor->layerConfig(0).polyphony==32,"new Analog layer not fixed at 32 voices");
    auto legacyRouting=processor->layerConfig(0);legacyRouting.polyphony=256;
    processor->setLayerConfig(0,legacyRouting);
    check(processor->layerConfig(0).polyphony==32,"legacy Analog routing escaped 32 voices");
    juce::MemoryBlock state;processor->getStateInformation(state);
    auto restored=std::make_unique<ClassicPlayerAudioProcessor>();
    restored->setStateInformation(state.getData(),(int)state.getSize());
    check(restored->layerConfig(0).polyphony==32
          &&restored->analogSynthConfig(0).routing.polyphony==32,"restored Analog limit changed");
    const auto parameter=[&](const char* suffix) {
        return processor->parameters.getParameter("layer1"+juce::String(suffix));
    };
    const auto read=[&](const char* suffix) {
        return processor->parameters.getRawParameterValue("layer1"+juce::String(suffix))->load();
    };
    const auto slider=[](juce::Component& panel,int index) {
        int count=0;
        for(int i=0;i<panel.getNumChildComponents();++i)
            if(auto* s=dynamic_cast<juce::Slider*>(panel.getChildComponent(i)))
                if(count++==index)return s;
        throw std::runtime_error("Analog slider missing");
    };
    for(size_t preset:{size_t(0),size_t(10),size_t(18),size_t(31)})
    {
        parameter("Cutoff")->setValueNotifyingHost(parameter("Cutoff")->convertTo0to1(100));
        auto panel=createAnalogCommonControls(*processor,0);
        const auto selected=AnalogBrowserPresets::config(preset,Sf2Engine::LayerConfig{});
        processor->setAnalogSynthConfig(0,selected);
        // The compact panel orders Volume, Attack, Release, then Cutoff.
        check(std::abs(slider(*panel,3)->getValue()-selected.cutoff)<0.0001,
              "preset did not update visible cutoff");
        slider(*panel,0)->setValue(37,juce::sendNotificationSync);
        check(std::abs(read("Cutoff")-selected.cutoff)<0.0001,
              "volume change restored stale cutoff");
        parameter("Gain")->setValueNotifyingHost(parameter("Gain")->convertTo0to1(61));
        parameter("Reverb")->setValueNotifyingHost(parameter("Reverb")->convertTo0to1(29));
        check(std::abs(slider(*panel,0)->getValue()-61)<0.001,"MIDI/host value not reflected");
        panel.reset();
        check(std::abs(read("Cutoff")-selected.cutoff)<0.0001,"closing changed preset cutoff");
        check(std::abs(read("Gain")-61)<0.001&&std::abs(read("Reverb")-29)<0.001,
              "closing restored stale mix values");
        panel=createAnalogCommonControls(*processor,0);
        check(std::abs(slider(*panel,3)->getValue()-selected.cutoff)<0.0001,
              "reopening rounded or reset cutoff");
        check(processor->analogSynthConfig(0).browserCompatible,"closing changed synth mode");
        check(processor->analogSynthConfig(0).routing.polyphony==32,"factory Analog preset changed fixed limit");
    }
    std::cout<<"Analog editor preset/volume/host updates and close/reopen lifecycle passed\n";
}

struct DrumPadRegressionAccess
{
    static void run()
    {
        auto p=std::make_unique<ClassicPlayerAudioProcessor>();
        // This fixture renders through processBlock when exercising MIDI
        // triggers. Use the existing test-only activation hook, as the
        // continuous-pad fixture does, rather than relying on a CI license.
        ContinuousPadRegressionAccess::activateForTest(*p);
        p->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::drumPads);
        p->prepareToPlay(48000,128);
        auto& pad=p->drumPads[0];pad.audio.setSize(2,48000);
        for(int ch=0;ch<2;++ch)for(int i=0;i<48000;++i)pad.audio.setSample(ch,i,.25f);
        pad.position.store(0);
        const auto gain=[&](float value){auto* g=p->parameters.getParameter("layer1Gain");g->setValueNotifyingHost(g->convertTo0to1(value));};
        const auto block=[&]{
            juce::AudioBuffer<float> b(2,128);b.clear();juce::MidiBuffer m;
            p->layerMixBuffers[0].setSize(2,128,false,false,true);p->layerMixBuffers[0].clear(); // a bateria agora grava na mistura da layer
            p->processDrumPads(b,m);return p->layerMixBuffers[0].getSample(0,127);
        };
        gain(100);check(std::abs(block()-.25f)<1e-6,"drum unity gain");
        check(std::abs(p->layerPeak(0)-.25f)<1e-6,"drum meter unity gain");
        p->setDrumPadVolume(0,.4f);pad.position.store(0);
        check(std::abs(block()-.1f)<1e-6,"individual drum pad volume");
        check(std::abs(p->layerPeak(0)-.1f)<1e-6,"drum meter ignores individual pad volume");
        p->setDrumPadVolume(0,1.f);pad.position.store(0);
        gain(50);const auto transition=block();check(transition>.125f&&transition<.25f,"drum gain not smoothed");
        for(int i=0;i<10;++i)block();
        check(std::abs(block()-.125f)<1e-6,"drum half gain");
        check(std::abs(p->layerPeak(0)-.125f)<1e-6,"drum meter ignores layer gain");
        gain(0);
        check(p->layerPeak(0)<1e-6,"zero-volume layer meter still modulates");
        gain(50);
        p->setLayerMuted(0,true);
        check(p->layerPeak(0)<1e-6,"muted layer meter still shows a peak");
        p->setLayerMuted(0,false);
        check(std::abs(p->layerPeak(0)-.125f)<1e-6,"unmuted layer meter did not recover");
        gain(0);for(int i=0;i<10;++i)block();check(std::abs(block())<1e-6,"drum mute gain");
        check(p->layerPeak(0)<1e-6,"muted drum meter not silent");
        gain(50);auto config=p->layerConfig(0);config.enabled=false;p->setLayerConfig(0,config);
        for(int i=0;i<10;++i)block();check(std::abs(block())<1e-6,"drum layer mute ignored");
        config.enabled=true;p->setLayerConfig(0,config);for(int i=0;i<10;++i)block();
        check(std::abs(block()-.125f)<1e-6,"drum layer unmute failed");
        p->setDrumPadVolume(0,.37f);
        juce::MemoryBlock state;p->getStateInformation(state);
        p->setStateInformation(state.getData(),(int)state.getSize());
        check(std::abs(p->parameters.getRawParameterValue("layer1Gain")->load()-50)<1e-6,"drum gain persistence");
        check(std::abs(p->drumPadVolume(0)-.37f)<1e-6,"individual drum pad volume persistence");
        p->setDrumPadVolume(0,1.f);
        check(p->moveLayerVisually(0,2),"visual layer move failed");
        check(p->visualLayerAt(0)==1 && p->visualLayerAt(1)==2 && p->visualLayerAt(2)==0,
              "visual layer order incorrect");
        juce::MemoryBlock reorderedState;
        p->getStateInformation(reorderedState);
        p->setStateInformation(reorderedState.getData(),(int)reorderedState.getSize());
        check(p->visualLayerAt(0)==1 && p->visualLayerAt(1)==2 && p->visualLayerAt(2)==0,
              "visual layer order was not saved");
        pad.audio.setSize(2,48000);
        for(int ch=0;ch<2;++ch)for(int i=0;i<48000;++i)pad.audio.setSample(ch,i,.25f);
        const auto sendCC=[&](int cc,int value,int channel=10){
            juce::AudioBuffer<float> audio(2,128);audio.clear();juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::controllerEvent(channel,cc,value),0);p->processBlock(audio,midi);
        };
        pad.midiCC.store(-1);pad.trigger.store(0);p->beginDrumPadMidiLearn(0);
        sendCC(64,127);
        check(p->isDrumPadMidiLearning(0)&&p->drumPadMidiCC(0)<0,"sustain captured by drum learn");
        sendCC(123,0);
        check(p->isDrumPadMidiLearning(0)&&p->drumPadMidiCC(0)<0,"channel mode captured by drum learn");
        sendCC(73,127);
        check(!p->isDrumPadMidiLearning(0)&&p->drumPadMidiCC(0)==73,"valid drum CC not learned");
        pad.position.store(-1);sendCC(64,127);check(!p->isDrumPadPlaying(0),"sustain triggered drum pad");
        sendCC(73,127);check(p->isDrumPadPlaying(0),"learned CC did not trigger drum pad");
        p->beginDrumPadMidiLearn(0);
        const auto sendNote=[&](int channel,int note){
            juce::AudioBuffer<float> audio(2,128);audio.clear();juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(channel,note,(juce::uint8)110),0);p->processBlock(audio,midi);
        };
        sendNote(1,36);
        check(p->isDrumPadMidiLearning(0),"melodic channel captured by drum learn");
        sendNote(10,36);
        check(!p->isDrumPadMidiLearning(0)&&pad.midiNote.load()==36,"channel 10 note not learned");
        pad.position.store(-1);sendNote(1,36);check(!p->isDrumPadPlaying(0),"melodic note triggered drum pad");
        sendNote(10,36);check(p->isDrumPadPlaying(0),"channel 10 note did not trigger drum pad");
        std::cout<<"Drum volume, channel 10 note and sustain-safe CC Learn passed\n";
    }
};

static void spectrumConsumerRegression()
{
    auto processor = std::make_unique<ClassicPlayerAudioProcessor>();
    processor->setSpectrumCaptureEnabled(false);
    juce::AudioBuffer<float> audio(2, ClassicPlayerAudioProcessor::spectrumSampleCount);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < audio.getNumSamples(); ++i) audio.setSample(ch, i, 0.25f);
    std::array<float, ClassicPlayerAudioProcessor::spectrumSampleCount> samples {};
    const auto capture = [&]
    {
        ContinuousPadRegressionAccess::captureSpectrum(*processor, audio);
        processor->copySpectrumSamples(samples.data(), (int)samples.size());
        return samples.back();
    };
    check(capture() == 0.0f, "idle spectrum capture should remain disabled");
    processor->acquireSpectrumCapture();
    check(capture() == 0.25f, "EQ analyser depends on the main spectrum display");
    processor->acquireSpectrumCapture();
    processor->releaseSpectrumCapture();
    audio.applyGain(0.5f);
    check(capture() == 0.125f, "closing one EQ stopped another analyser");
    processor->setSpectrumCaptureEnabled(true);
    processor->setSpectrumCaptureEnabled(false);
    audio.applyGain(0.5f);
    check(capture() == 0.0625f, "switching main display stopped an open EQ");
    processor->releaseSpectrumCapture();
    audio.clear();
    check(capture() == 0.0625f, "capture remained active after the last analyser closed");
    processor->setSpectrumCaptureEnabled(true);
    check(capture() == 0.0f, "closing EQ prevented the main analyser from running");
    std::cout << "Independent main/EQ spectrum capture and multiple-window lifetime passed\n";
}

static void hammondPresetAndWheel()
{
    auto p=std::make_unique<ClassicPlayerAudioProcessor>();
    p->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::hammond);
    check(p->parameters.getRawParameterValue("layer1ModulationEnabled")->load() >= 0.5f,
          "new Hammond layer did not enable keyboard modulation");
    auto* releaseParameter=p->parameters.getParameter("layer1Release");
    check(releaseParameter!=nullptr,"layer release parameter missing");
    check(std::abs(releaseParameter->convertFrom0to1(releaseParameter->getValue()))<0.001f,
          "new Hammond layer did not default to zero release");
    {
        // The mod wheel (CC1) changes the Leslie speed; the stored config the editor reads must follow.
        p->prepareToPlay(48000,256);
        ContinuousPadRegressionAccess::activateForTest(*p);
        juce::AudioBuffer<float> wheelAudio(2,256);
        const auto wheel=[&](int value){
            wheelAudio.clear();juce::MidiBuffer wheelMidi;
            wheelMidi.addEvent(juce::MidiMessage::controllerEvent(1,1,value),0);
            p->processBlock(wheelAudio,wheelMidi);};
        auto leslieStart=p->hammondConfig(0);leslieStart.leslie=1;p->setHammondConfig(0,leslieStart);
        wheel(127);
        check(p->hammondConfig(0).leslie==2,"mod wheel up did not move the Hammond Leslie to FAST in the stored config");
        wheel(0);
        check(p->hammondConfig(0).leslie==1,"mod wheel down did not move the Hammond Leslie to SLOW in the stored config");
    }
    for(int factoryPreset=0;factoryPreset<HammondEngine::presetNames().size();++factoryPreset)
        check(std::abs(HammondEngine::preset(factoryPreset).routing.release)<0.001f,
              "Hammond factory preset has nonzero release");
    for(size_t factoryPreset=0;factoryPreset<AnalogBrowserPresets::bank.size();++factoryPreset)
    {
        const auto analog=AnalogBrowserPresets::config(factoryPreset,Sf2Engine::LayerConfig{});
        check(std::abs(analog.routing.release)<0.001f
              &&std::abs(analog.ampReleaseMs)<0.001f
              &&std::abs(analog.filterReleaseMs)<0.001f,
              "Moog factory preset has nonzero release");
    }
    for(int preset:{50,53,70,85})
    {
        releaseParameter->setValueNotifyingHost(releaseParameter->convertTo0to1(47.0f));
        auto routing=p->layerConfig(0);routing.release=47.0f;p->setLayerConfig(0,routing);
        p->setHammondConfig(0,HammondEngine::preset(0));
        auto panel=std::make_unique<HammondEditorPanel>(*p,0);
        auto* selection=dynamic_cast<juce::ComboBox*>(panel->getChildComponent(0));
        check(selection!=nullptr,"Hammond preset selector missing");
        selection->setSelectedId(preset+2,juce::sendNotificationSync);
        check(std::abs(releaseParameter->convertFrom0to1(releaseParameter->getValue()))<0.001f,
              "selecting a Hammond preset did not reset shared release");
        // Flush the callbacks used by delayed slider notifications from widget
        // setup, without synthesizing an actual change of value.
        for(int i=0;i<panel->getNumChildComponents();++i)
            if(auto* slider=dynamic_cast<juce::Slider*>(panel->getChildComponent(i)))
                if(slider->onValueChange)slider->onValueChange();
        check(p->hammondConfig(0).preset==preset,"opening panel lost preset name");
        panel.reset();panel=std::make_unique<HammondEditorPanel>(*p,0);
        auto* combo=dynamic_cast<juce::ComboBox*>(panel->getChildComponent(0));
        check(combo&&combo->getSelectedId()==preset+2,"reopened preset label");
        panel.reset();
        juce::MemoryBlock state;p->getStateInformation(state);
        p->setStateInformation(state.getData(),(int)state.getSize());
        check(p->hammondConfig(0).preset==preset,"preset identity persistence");
    }
    {
        auto voiced=HammondEngine::preset(0);
        voiced.tune=.7f;voiced.clickOff=.8f;voiced.percLevel=.2f;voiced.percDecay=.9f;voiced.vibRate=.1f;
        voiced.vibAmount=.6f;voiced.hornWidth=.9f;voiced.drumWidth=.1f;voiced.dryLevel=.4f;
        const auto back=HammondEngine::restore(HammondEngine::save(voiced,0));
        check(back.tune==.7f&&back.clickOff==.8f&&back.percLevel==.2f&&back.percDecay==.9f&&back.vibRate==.1f
              &&back.vibAmount==.6f&&back.hornWidth==.9f&&back.drumWidth==.1f&&back.dryLevel==.4f,"organ voicing persistence");
        const auto old=HammondEngine::restore(juce::ValueTree("Hammond"));
        check(old.tune==.5f&&old.clickOff==.3f&&old.percLevel==.5f&&old.dryLevel==0.f,"older programs keep the previous voicing");
    }
    auto engine=std::make_unique<HammondEngine>();engine->prepare(48000,128);
    auto c=configs();c[0]=HammondEngine::preset(1);c[0].routing.midiChannel=3;
    c[0].routing.modulationEnabled=true; // Match the processor's Hammond layer default.
    c[0].cc[0]=1;c[0].channel[0]=3; // Legacy CC1 drawbar assignment must not steal the wheel.
    const auto bars=c[0].bars;
    const auto send=[&](int channel,int value,bool routed){
        juce::AudioBuffer<float> audio(2,128);audio.clear();juce::MidiBuffer m,empty;
        m.addEvent(juce::MidiMessage::controllerEvent(channel,1,value),0);
        std::array<juce::MidiBuffer,HammondEngine::layerCount> local;
        if(routed)local[0].swapWith(m);
        engine->process(audio,routed?empty:m,c,routed?&local:nullptr);
    };
    send(2,127,false);check(c[0].leslie==1,"wheel wrong channel");
    for(bool routed:{false,true}){
        send(3,64,routed);check(c[0].leslie==2,"wheel fast boundary");
        send(3,63,routed);check(c[0].leslie==1,"wheel slow boundary");
        send(3,127,routed);check(c[0].leslie==2,"wheel maximum");
        send(3,0,routed);check(c[0].leslie==1,"wheel minimum stopped rotor");
    }
    c[0].routing.modulationEnabled=false;
    send(3,127,false);check(c[0].leslie==1,"disabled modulation changed Leslie speed");
    send(3,127,true);check(c[0].leslie==1,"disabled routed modulation changed Leslie speed");
    check(c[0].preset==1&&c[0].bars==bars,"wheel changed registration or preset name");
    std::cout<<"Hammond preset reopen, CC1 channel/threshold and host/routed checks passed\n";
}

static void nordOrganRegression()
{
    NordOrganEngine engine;
    engine.prepare(48000.0, 128);
    std::array<NordOrganEngine::Config, NordOrganEngine::layerCount> configs;
    for (auto& config : configs) config.routing.enabled = false;
    configs[0].routing.enabled = true;
    configs[0].routing.gain = 0.8f;
    configs[0].routing.midiChannel = 2;
    configs[0].routing.attack = 0.0f;
    configs[0].routing.release = 30.0f;
    configs[0].model = NordOrganEngine::Model::vox;

    juce::AudioBuffer<float> audio(2, 128);
    audio.clear();
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.85f), 0);
    engine.process(audio, midi, configs);
    check(audio.getMagnitude(0, audio.getNumSamples()) < 1.0e-6f,
          "Nord organ ignored its configured MIDI channel");

    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(2, 60, 0.85f), 0);
    audio.clear();
    engine.process(audio, midi, configs);
    check(audio.getMagnitude(0, audio.getNumSamples()) > 0.001f,
          "Nord organ did not render a note");
    check(std::isfinite(engine.getLayerPeak(0)) && engine.getLayerPeak(0) > 0.001f,
          "Nord organ meter did not report output");

    const auto renderEvents = [&](juce::MidiBuffer events)
    {
        audio.clear();
        engine.process(audio, events, configs);
        return audio.getMagnitude(0, audio.getNumSamples());
    };
    check(renderEvents(juce::MidiBuffer{}) > 0.001f, "Nord organ note did not sustain while held");
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
    renderEvents(midi);
    float releasedPeak = 1.0f;
    for (int i = 0; i < 150; ++i) releasedPeak = renderEvents(juce::MidiBuffer{});
    check(releasedPeak < 1.0e-5f, "Nord organ release remained latched after key-up");

    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(2, 64, 127), 0);
    renderEvents(midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(2, 62, 0.85f), 0);
    renderEvents(midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(2, 62), 0);
    renderEvents(midi);
    for (int i = 0; i < 14; ++i)
        check(renderEvents(juce::MidiBuffer{}) > 0.001f,
              "Nord organ sustain pedal failed to hold the released note");
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(2, 64, 0), 0);
    renderEvents(midi);
    releasedPeak = 1.0f;
    for (int i = 0; i < 150; ++i) releasedPeak = renderEvents(juce::MidiBuffer{});
    check(releasedPeak < 1.0e-5f, "Nord organ pedal-up did not start the release envelope");

    for (auto& drawbar : configs[0].drawbars) drawbar = 0;
    midi.clear();
    audio.clear();
    engine.process(audio, midi, configs);
    check(audio.getMagnitude(0, audio.getNumSamples()) < 1.0e-6f,
          "Nord organ produced tone with all drawbars closed");

    configs[0].drawbars = { 8, 8, 7, 6, 8, 5, 4, 3, 2 };
    configs[0].routing.gain = 0.0f;
    audio.clear();
    engine.process(audio, midi, configs);
    check(audio.getMagnitude(0, audio.getNumSamples()) < 1.0e-6f,
          "Nord organ ignored zero layer gain");

    NordOrganEngine::Config saved;
    saved.model = NordOrganEngine::Model::farfisa;
    saved.percussion = 3;
    saved.vibratoChorus = 2;
    saved.rotary = 0;
    saved.drive = 0.43f;
    saved.drawbars[0] = 2;
    const auto restored = NordOrganEngine::restore(NordOrganEngine::save(saved, 0));
    check(restored.model == saved.model && restored.percussion == saved.percussion
          && restored.vibratoChorus == saved.vibratoChorus && restored.rotary == saved.rotary
          && restored.drawbars[0] == 2 && std::abs(restored.drive - saved.drive) < 1.0e-6f,
          "Nord organ controls did not persist");

    auto processor = std::make_unique<ClassicPlayerAudioProcessor>();
    processor->setLayerType(0, ClassicPlayerAudioProcessor::LayerType::nordOrgan);
    processor->setNordOrganConfig(0, saved);
    juce::MemoryBlock state;
    processor->getStateInformation(state);
    auto restoredProcessor = std::make_unique<ClassicPlayerAudioProcessor>();
    restoredProcessor->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto restoredConfig = restoredProcessor->nordOrganConfig(0);
    check(restoredProcessor->layerType(0) == ClassicPlayerAudioProcessor::LayerType::nordOrgan
          && restoredConfig.model == saved.model && restoredConfig.percussion == saved.percussion
          && restoredConfig.drawbars[0] == 2,
          "Nord organ did not persist in a saved performance");
    std::cout << "Nord organ render, gain/drawbar control and performance persistence passed\n";
}

int main(int argc, char** argv)
{
    CLASSIC_INSTALL_CRASH_TRACE();
    juce::ScopedJuceInitialiser_GUI init;
    try{
        if (argc > 1 && juce::String(argv[1]) == "--pad-cutoff") { continuousPadCutoffRegression(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--analog-polyphony") { LiveSetLayoutRegressionAccess::analogPolyphonyUi(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--hammond-level") { hammondOutputCalibrationRegression(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--layer-menu") { LiveSetLayoutRegressionAccess::layerContextMenu(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--hammond-midi") { hammondPresetAndWheel(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--ui-preferences") { LiveSetLayoutRegressionAccess::displayPreferences(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--benchmark-idle-hammond")
        {
            benchmarkIdleHammond();
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--responsive-ui")
        {
            LiveSetLayoutRegressionAccess::responsiveUi(argc > 2 ? argv[2] : nullptr);
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--live-layout")
        {
            LiveSetLayoutRegressionAccess::run(argc > 2 ? argv[2] : nullptr);
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--layer-colours")
        {
            LiveSetLayoutRegressionAccess::layerColours(argc > 2 ? argv[2] : nullptr);
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--display")
        {
            LiveSetLayoutRegressionAccess::display(argc > 2 ? argv[2] : nullptr);
            return 0;
        }
        if (argc > 1 && (juce::String(argv[1]) == "--silver-ui" || juce::String(argv[1]) == "--dark-steel-ui"))
        {
            LiveSetLayoutRegressionAccess::silverUi(argc > 2 ? argv[2] : nullptr,
                juce::String(argv[1]) == "--dark-steel-ui" ? 6 : 5);
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--midi-learn")
        {
            continuousPadRegression();
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--legacy-restore") { legacyPerformanceRestoreMatrix(); globalPadStripRegression();
    padStripRestartRegression(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--liveset-swap") { liveSetSwapTimingRegression(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--performance-effects")
        {
            performanceEffectsRegression();
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--nord-organ")
        {
            nordOrganRegression();
            return 0;
        }
        liveSetSwapTimingRegression();
        legacyPerformanceRestoreMatrix();
        globalPadStripRegression();
    padStripRestartRegression();
        performanceEffectsRegression();
        nordOrganRegression();
        DrumPadRegressionAccess::run();
        continuousPadRegression();
        spectrumConsumerRegression();
        hammondPresetAndWheel();
        hammondOutputCalibrationRegression();
        hammondCompressorRegression();
        hammondIdleWakeRegression();
        analogEditorLifecycle();
        nativeWindowStyle();
        LiveSetLayoutRegressionAccess::run(argc>2 ? argv[2] : nullptr);
        for(double rate:{44100.,48000.}){
            const auto a=render(512,rate,false),b=render(127,rate,false),d=render(127,rate,true);
            float error=0,tail=0,signal=0,jump=0;
            for(size_t i=0;i<a.size();++i){
                check(std::isfinite(a[i]),"nonfinite audio");error=std::max(error,std::abs(a[i]-b[i]));
                // Host and routed MIDI at the same block size must match exactly; block sizes are
                // compared with a tolerance below (vectorised DSP may round differently).
                check(b[i]==d[i],"host/routed mismatch");if(i>14000)tail=std::max(tail,std::abs(a[i]));
                signal=std::max(signal,std::abs(a[i]));if(i>0)jump=std::max(jump,std::abs(a[i]-a[i-1]));
            }
            check(error<1e-6,"block-size dependence");check(tail<1e-5,"stuck note");
            std::cout<<"Measured rate "<<rate<<" peak "<<signal<<" jump "<<jump<<"\n";
            if(jump>=.01)for(size_t i=1;i<a.size();++i)if(std::abs(a[i]-a[i-1])>=.01)
                std::cout<<"Jump at "<<i<<" from "<<a[i-1]<<" to "<<a[i]<<"\n";
            check(signal>1e-3,"silent instrument");check(jump<.01,"release discontinuity");
            const auto full=render(128,rate,false,true);
            for(float f:full)check(std::isfinite(f)&&std::abs(f)<1,"full drawbar clipping");
            std::cout<<"B/C release, host/routed, blocks 127/512 @ "<<rate<<" error "<<error<<" jump "<<jump<<"\n";
        }
        auto engine=std::make_unique<HammondEngine>();engine->prepare(48000,128);
        auto c=configs();c[0].learning=0;
        c[0].routing.midiChannel=0; // This test learns from channel 3; new layers default to OMNI.
        juce::AudioBuffer<float> audio(2,128);juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(3,64,127),0);
        audio.clear();engine->process(audio,midi,c);check(c[0].learning==0,"sustain consumed learn");
        midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(3,21,127),0);
        audio.clear();engine->process(audio,midi,c);check(c[0].cc[0]==21&&c[0].channel[0]==3&&c[0].bars[0]==8,"learn");
        midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(2,21,0),0);
        audio.clear();engine->process(audio,midi,c);check(c[0].bars[0]==8,"learn wrong channel");
        midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(3,21,0),0);
        audio.clear();engine->process(audio,midi,c);check(c[0].bars[0]==0,"drawbar CC");
        const auto restored=HammondEngine::restore(HammondEngine::save(c[0],0));
        check(restored.cc==c[0].cc&&restored.bars==c[0].bars,"engine state");
        check(HammondEngine::presetNames().size()==86&&HammondEngine::preset(28).leslie==2,"presets");
        auto p=std::make_unique<ClassicPlayerAudioProcessor>();
        p->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::hammond);
        p->setHammondConfig(0,c[0]);juce::MemoryBlock state;p->getStateInformation(state);
        auto q=std::make_unique<ClassicPlayerAudioProcessor>();
        q->setStateInformation(state.getData(),(int)state.getSize());
        check(q->layerType(0)==ClassicPlayerAudioProcessor::LayerType::hammond,"layer type restore");
        check(q->hammondConfig(0).cc==c[0].cc&&q->hammondConfig(0).bars==c[0].bars,"program config restore");
        check(q->addLayer(ClassicPlayerAudioProcessor::LayerType::hammond),"add layer");
        const int last=q->activeLayerCount()-1;q->setHammondConfig(last,HammondEngine::preset(28));
        q->removeLayer(last-1);
        check(q->layerType(last-1)==ClassicPlayerAudioProcessor::LayerType::hammond&&q->hammondConfig(last-1).leslie==2,"layer removal loses Hammond");
        q->setLayerType(0,ClassicPlayerAudioProcessor::LayerType::analog);
        check(q->layerType(0)==ClassicPlayerAudioProcessor::LayerType::analog,"switch source");
        auto* analogRelease=q->parameters.getParameter("layer1Release");
        check(analogRelease!=nullptr
              &&std::abs(analogRelease->convertFrom0to1(analogRelease->getValue()))<0.001f,
              "new Moog layer did not default to zero release");
        auto analog=q->analogSynthConfig(0);
        analog.browserCompatible=true;analog.ampDecayMs=3900;analog.lfoToFilter=25;
        q->setAnalogSynthConfig(0,analog);
        juce::MemoryBlock analogState;q->getStateInformation(analogState);
        p->setStateInformation(analogState.getData(),(int)analogState.getSize());
        check(p->analogSynthConfig(0).browserCompatible
              &&p->analogSynthConfig(0).ampDecayMs==3900
              &&p->analogSynthConfig(0).lfoToFilter==25,"browser Analog state roundtrip");
        std::cout<<"MIDI learn/channel, 50 presets, state roundtrip, add/remove/switch layers and browser Analog persistence passed\n";
        if(argc>1){
            auto panel=createHammondEditorContent(*q,last-1);
            for(int i=0;i<panel->getNumChildComponents();++i){
                auto* child=panel->getChildComponent(i);
                check(dynamic_cast<juce::MidiKeyboardComponent*>(child)==nullptr,"unexpected keyboard");
                check(panel->getLocalBounds().contains(child->getBounds()),"editor child clipped");
                for(int j=0;j<child->getNumChildComponents();++j)
                    check(child->getLocalBounds().contains(child->getChildComponent(j)->getBounds()),"control clipped");
            }
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds());
            juce::FileOutputStream stream{juce::File(argv[1])};juce::PNGImageFormat png;
            check(stream.openedOk()&&png.writeImageToStream(image,stream),"panel screenshot");
        }
        return 0;
    }catch(const std::exception& e){std::cout<<"::error::FAIL hammond-test: "<<e.what()<<std::endl;return 1;}
}
