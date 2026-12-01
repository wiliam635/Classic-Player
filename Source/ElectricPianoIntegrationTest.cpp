#include "PluginProcessor.h"
#include "ClassicBackup.h"
#include "ElectricPianoEditorPanel.h"
#include <iostream>
#include <stdexcept>
#include <cmath>

struct ContinuousPadRegressionAccess {
    static void activateForTest(ClassicPlayerAudioProcessor& p){p.activated.store(true);}
};
static void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){juce::ScopedJuceInitialiser_GUI init;try{
    using Type=ClassicPlayerAudioProcessor::LayerType;
    static_assert(int(Type::electricPiano)==10 && int(Type::nordOrgan)==9 && int(Type::hammond)==5);
    // Isolated storage preserves the user's programs and installed settings.
    const auto root=juce::File::getCurrentWorkingDirectory().getChildFile("ep-integration-"+juce::Uuid().toString());
    check(root.createDirectory().wasOk(),"storage");
    auto processor=std::make_unique<ClassicPlayerAudioProcessor>(root.getChildFile("data"));
    processor->setLayerType(0,Type::electricPiano);
    auto c=processor->electricPianoConfig(0);c.controls={.8f,.6f,.7f,.2f,.5f};c.cc[2]=74;c.channel[2]=2;
    processor->setElectricPianoConfig(0,c);
    juce::MemoryBlock state;processor->getStateInformation(state);
    processor->setLayerType(0,Type::sf2);processor->setStateInformation(state.getData(),int(state.getSize()));
    check(processor->layerType(0)==Type::electricPiano,"type restore");
    check(processor->electricPianoConfig(0).controls==c.controls&&processor->electricPianoConfig(0).cc==c.cc,"controls/learn restore");
    juce::File first,second;
    check(processor->saveProgram("Rhodes A",first).wasOk(),"save A");
    check(processor->assignLiveSetSlot(0,0,first).wasOk(),"Live Set A");
    c.controls[2]=.1f;processor->setElectricPianoConfig(0,c);
    check(processor->saveProgram("Rhodes B",second).wasOk(),"save B");
    check(processor->assignLiveSetSlot(0,1,second).wasOk(),"Live Set B");
    check(processor->loadLiveSetSlot(0,0).wasOk(),"load A");
    check(std::abs(processor->electricPianoConfig(0).controls[2]-.7f)<1e-6,"A voicing");
    check(processor->loadProgram(second).wasOk(),"load B");
    check(std::abs(processor->electricPianoConfig(0).controls[2]-.1f)<1e-6,"B voicing");
    // Backup must carry the nested engine state without external timbre assets.
    processor->getStateInformation(state);
    const auto preferences=root.getChildFile("preferences.xml");
    check(preferences.replaceWithText("<PROPERTIES/>"),"backup prefs");
    const auto archive=root.getChildFile("rhodes.zip");
    check(ClassicBackup::create(processor->backupDataDirectory(),preferences,state,archive).wasOk(),"backup create");
    const auto restoredRoot=root.getChildFile("restored");check(restoredRoot.createDirectory().wasOk(),"restore storage");
    juce::File session;
    check(ClassicBackup::restore(archive,restoredRoot,root.getChildFile("restored-preferences.xml"),session).wasOk(),"backup restore");
    bool binary=false;const auto xml=ClassicBackup::readState(session,binary);check(xml!=nullptr&&binary,"backup session");
    const auto restoredTree=juce::ValueTree::fromXml(*xml);
    check(ElectricPianoEngine::restore(restoredTree.getChildWithName("ElectricPiano")).controls==processor->electricPianoConfig(0).controls,"backup voicing");
    // Removing an earlier layer must move engine settings with its source.
    const int added=processor->activeLayerCount();check(processor->addLayer(Type::electricPiano),"add layer");
    processor->setElectricPianoConfig(added,c);check(processor->removeLayer(0),"remove layer");
    check(processor->layerType(added-1)==Type::electricPiano&&processor->electricPianoConfig(added-1).controls==c.controls,"move layer");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    juce::File layerPreset;
    check(processor->saveLayerPreset(0,root.getChildFile("rhodes.cklayer"),layerPreset).wasOk(),"save layer preset");
    processor->setLayerType(2,Type::electricPiano);check(processor->loadLayerPreset(2,layerPreset).wasOk(),"load preset in another layer");
    check(processor->layerType(2)==Type::electricPiano&&processor->electricPianoConfig(2).controls==processor->electricPianoConfig(0).controls,"preset controls/remap");
    check(processor->electricPianoConfig(2).cc==processor->electricPianoConfig(0).cc,"preset CC remap");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    // Old performances have no ElectricPiano child and retain their old source.
    auto legacy=juce::ValueTree::fromXml(*xml);legacy.setProperty("layerType1",0,nullptr);
    for(int i=legacy.getNumChildren();--i>=0;)if(legacy.getChild(i).hasType("ElectricPiano"))legacy.removeChild(i,nullptr);
    juce::MemoryBlock oldState;if(auto oldXml=legacy.createXml())juce::AudioProcessor::copyXmlToBinary(*oldXml,oldState);
    processor->setStateInformation(oldState.getData(),int(oldState.getSize()));check(processor->layerType(0)==Type::sf2,"legacy type");
    check(processor->electricPianoConfig(0).controls==ElectricPianoEngine::Config{}.controls,"legacy defaults");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    ElectricPianoEditorPanel panel(*processor,0);panel.setSize(704,300);
    juce::Image image(juce::Image::ARGB,704,300,true);juce::Graphics g(image);panel.paintEntireComponent(g,true);
    // Engine routing, event timestamps, channel learn and output headroom.
    auto engine=std::make_unique<ElectricPianoEngine>();
    std::array<ElectricPianoEngine::Config,ElectricPianoEngine::layerCount> configs {};
    for(auto& config:configs)config.routing.enabled=false;
    configs[0]=c;auto routing=configs[0].routing;routing.enabled=true;routing.gain=1;routing.pan=0;routing.modulationEnabled=true;
    routing.lowNote=48;routing.highNote=96;routing.lowVelocity=10;routing.highVelocity=127;
    juce::AudioBuffer<float> audio(2,256);juce::MidiBuffer midi;
    for(double rate:{44100.,48000.,96000.}){
        configs[0]=c;configs[0].routing=routing;configs[0].learning=-1;
        engine->prepare(rate,128);audio.clear();midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1,60,1.f),128);
        engine->process(audio,midi,configs);
        check(audio.getMagnitude(0,128)==0,"sample timestamp");check(audio.getMagnitude(128,128)>0,"audible note");
        engine->stopAllSounds();audio.clear();midi.clear();midi.addEvent(juce::MidiMessage::noteOn(1,30,1.f),0);
        engine->process(audio,midi,configs);check(audio.getMagnitude(0,256)==0,"note range");
        midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(1,74,0),0);
        audio.clear();engine->process(audio,midi,configs);check(configs[0].controls[2]==c.controls[2],"CC wrong channel");
        midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(2,74,127),0);
        midi.addEvent(juce::MidiMessage::controllerEvent(1,1,127),17);
        audio.clear();engine->process(audio,midi,configs);midi.clear();
        configs[0].learning=3;midi.addEvent(juce::MidiMessage::controllerEvent(1,71,64),31);
        for(int n:{48,52,55,60,64,67,72,76,79,84})midi.addEvent(juce::MidiMessage::noteOn(1,n,1.f),64);
        float peak=0;for(int b=0;b<150;++b){audio.clear();engine->process(audio,midi,configs);midi.clear();
            peak=std::max(peak,audio.getMagnitude(0,256));for(int ch=0;ch<2;++ch)for(int s=0;s<256;++s)check(std::isfinite(audio.getSample(ch,s)),"finite");}
        check(peak>0&&peak<1,"chord headroom");check(configs[0].controls[2]==1&&configs[0].controls[4]==1,"CC channel/wheel");
        check(configs[0].cc[3]==71&&configs[0].learning==-1,"MIDI learn");
        for(bool inverted:{false,true}){
            engine->stopAllSounds();globalSustainInverted().store(inverted);
            audio.clear();midi.clear();midi.addEvent(juce::MidiMessage::controllerEvent(1,64,inverted?0:127),0);
            midi.addEvent(juce::MidiMessage::noteOn(1,60,1.f),1);midi.addEvent(juce::MidiMessage::noteOff(1,60),100);
            for(int b=0;b<int(rate/256);++b){audio.clear();engine->process(audio,midi,configs);midi.clear();}
            check(audio.getMagnitude(0,256)>1e-5,"sustain/polarity");
            midi.addEvent(juce::MidiMessage::controllerEvent(1,64,inverted?127:0),0);
            for(int b=0;b<int(3*rate/256);++b){audio.clear();engine->process(audio,midi,configs);midi.clear();}
            check(audio.getMagnitude(0,256)<1e-5,"pedal release");
        }
        globalSustainInverted().store(false);
        engine->stopAllSounds();audio.clear();engine->process(audio,midi,configs);check(audio.getMagnitude(0,256)==0,"panic");
    }
    // Actual processor render also follows the saved layer type.
    processor->prepareToPlay(48000,256);ContinuousPadRegressionAccess::activateForTest(*processor);
    audio.clear();midi.addEvent(juce::MidiMessage::noteOn(1,60,1.f),0);processor->processBlock(audio,midi);
    check(processor->layerPeak(0)>0,"processor routing");processor->panic();processor->releaseResources();
    std::cout<<"OK: state, programs, Live Set, panel, MIDI, headroom, sample rate and panic. Storage: "<<root.getFullPathName()<<'\n';
    return 0;
}catch(const std::exception& e){std::cout<<"::error::electric-piano-integration: "<<e.what()<<std::endl;return 1;}}
