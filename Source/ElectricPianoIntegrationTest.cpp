#include "CrashTrace.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ClassicBackup.h"
#include "LayerMix.h"
#include "ElectricPianoEditorPanel.h"
#include <iostream>
#include <stdexcept>
#include <cmath>

struct ContinuousPadRegressionAccess {
    static void cc(ClassicPlayerAudioProcessor& p,int number,int value){p.processMidiControlMessage(juce::MidiMessage::controllerEvent(1,number,value));p.consumeMidiControlUpdates();}
    static void activateForTest(ClassicPlayerAudioProcessor& p){p.activated.store(true);}
};
static void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct LayerCardRegressionAccess {
    static void run(ClassicPlayerAudioProcessor& processor)
    {
        ClassicPlayerAudioProcessorEditor::LayerStrip strip(processor, 0, [] {});
        juce::Slider& pan = strip.layerPan;
        check(pan.getSliderStyle() == juce::Slider::RotaryHorizontalVerticalDrag, "card rotary pan");
        check(pan.getMinimum() == -100 && pan.getMaximum() == 100, "card pan range");
        check(pan.isDoubleClickReturnEnabled() && std::abs(pan.getDoubleClickReturnValue()) < 1e-4, ("card pan reset: "+std::to_string(pan.getDoubleClickReturnValue())).c_str());
        check(pan.getTextFromValue(-50) == "L50" && pan.getTextFromValue(0) == "C"
              && pan.getTextFromValue(30) == "R30", "card pan text");
        for (int width : {130, 320}) {
            strip.setSize(width, 780);
            const auto bounds = pan.getBounds();
            check(!bounds.intersects(strip.previousTimbre.getBounds())
                  && !bounds.intersects(strip.nextTimbre.getBounds())
                  && !bounds.intersects(strip.layerOutput.getBounds())
                  && !bounds.intersects(strip.sourceSummary.getBounds()), "card pan overlaps");
            check(strip.getLocalBounds().contains(bounds), "card pan contained");
        }
        pan.setValue(-50, juce::sendNotificationSync);
        check(std::abs(processor.parameters.getRawParameterValue("layer1Pan")->load() + 50) < .01f,
              "card attachment writes parameter");
    }
};
int main(){CLASSIC_INSTALL_CRASH_TRACE();juce::ScopedJuceInitialiser_GUI init;try{
    using Type=ClassicPlayerAudioProcessor::LayerType;
    static_assert(int(Type::electricPiano)==10 && int(Type::nordOrgan)==9 && int(Type::hammond)==5);
    // Isolated storage preserves the user's programs and installed settings.
    const auto root=juce::File::getCurrentWorkingDirectory().getChildFile("ep-integration-"+juce::Uuid().toString());
    check(root.createDirectory().wasOk(),"storage");
    { // switching a layer OFF and ON again must keep everything the user set
        auto toggled=std::make_unique<ClassicPlayerAudioProcessor>(root.getChildFile("offon"));
        ContinuousPadRegressionAccess::activateForTest(*toggled);
        toggled->prepareToPlay(48000,512);
        juce::AudioBuffer<float> audio(toggled->getTotalNumOutputChannels(),512);juce::MidiBuffer none;
        auto run=[&]{for(int block=0;block<4;++block){audio.clear();none.clear();toggled->processBlock(audio,none);}};
        auto snapshot=[&]{juce::MemoryBlock data;toggled->getStateInformation(data);
            auto xml=juce::AudioProcessor::getXmlFromBinary(data.getData(),int(data.getSize()));
            check(xml!=nullptr,"state xml");return xml->toString();};
        std::string failures;
        for(auto type:{Type::sf2,Type::dx7,Type::analog,Type::drumPads,Type::hammond,Type::continuousPads,
                       Type::nord,Type::nordSample,Type::nordOrgan,Type::electricPiano}){
            toggled->setLayerType(0,type);
            if(type==Type::electricPiano){auto c=toggled->electricPianoConfig(0);c.preset=-1;c.controls[0]=.31f;c.panel.panRate=2.5f;toggled->setElectricPianoConfig(0,c);}
            if(type==Type::hammond){auto c=toggled->hammondConfig(0);c.preset=-1;c.bars={1,2,3,4,5,6,7,8,1};c.drive=.37f;toggled->setHammondConfig(0,c);}
            if(type==Type::analog){auto c=toggled->analogSynthConfig(0);c.oscillator2Enabled=!c.oscillator2Enabled;toggled->setAnalogSynthConfig(0,c);}
            // Settings shared by every kind of layer.
            {auto c=toggled->layerConfig(0);c.octave=1;c.reverb=37.0f;c.midiChannel=3;toggled->setLayerConfig(0,c);}
            run();const auto before=snapshot();
            toggled->setLayerOff(0,true);run();toggled->setLayerOff(0,false);run();
            const auto after=snapshot();
            if(before!=after){
                juce::StringArray a,b;a.addLines(before);b.addLines(after);
                for(int line=0;line<juce::jmin(a.size(),b.size());++line)if(a[line]!=b[line]){
                    failures+="type "+std::to_string(int(type))+": "+a[line].trim().toStdString()+" -> "+b[line].trim().toStdString()+"\n";break;}
                if(a.size()!=b.size())failures+="type "+std::to_string(int(type))+": state size changed\n";
            }
        }
        std::cout<<failures;check(failures.empty(),"off/on changed the layer settings");
    }
    auto processor=std::make_unique<ClassicPlayerAudioProcessor>(root.getChildFile("data"));
    { // arrows learned to controller buttons must change the timbre, even if the CC had another job
        using Target=ClassicPlayerAudioProcessor::LearnTarget;
        auto arrows=std::make_unique<ClassicPlayerAudioProcessor>(root.getChildFile("arrows"));
        ContinuousPadRegressionAccess::activateForTest(*arrows);
        arrows->setLayerType(0,Type::electricPiano);
        auto press=[&](int cc){ContinuousPadRegressionAccess::cc(*arrows,cc,127);ContinuousPadRegressionAccess::cc(*arrows,cc,0);};
        for(auto old:{Target::count,Target::off,Target::mute,Target::volume}){
            arrows->resetMidiLearn(0);
            if(old!=Target::count){arrows->beginMidiLearn(0,old);press(70);}
            arrows->beginMidiLearn(0,Target::nextTimbre);press(70);
            const auto before=arrows->electricPianoConfig(0).preset;press(70);
            std::cout<<"arrow old="<<int(old)<<" preset "<<before<<" -> "<<arrows->electricPianoConfig(0).preset<<std::endl;
            check(arrows->electricPianoConfig(0).preset!=before,"arrow did not change the sound");
            if(old!=Target::count)check(arrows->midiLearnCC(0,old)<0,"button kept its old job");
        }
    }
    processor->setLayerType(0,Type::electricPiano);
    check(std::abs(processor->layerConfig(0).release)<1e-4f,"release da layer deve começar em zero");
    check(processor->electricPianoConfig(0).controls[1]==0,"new release default");
    juce::ValueTree oldPiano("ElectricPiano");oldPiano.setProperty("control1",.63f,nullptr);
    oldPiano.setProperty("control4",1.f,nullptr);oldPiano.setProperty("cc4",1,nullptr);
    const auto migrated=ElectricPianoEngine::restore(oldPiano);
    check(std::abs(migrated.controls[1]-.63f)<1e-6&&migrated.controls[5]==0&&migrated.cc[4]==-1,"old piano migration");
    for(int preset=0;preset<7;++preset){ElectricPianoEngine::Config factory;factory.cc[5]=76;
        ElectricPianoEngine::applyPreset(factory,preset);const auto restored=ElectricPianoEngine::restore(ElectricPianoEngine::save(factory,0));
        check(restored.controls==factory.controls&&restored.preset==preset&&restored.cc[5]==76,"factory preset restore");}
    // All optional panel properties and their learn assignments survive the common tree.
    ElectricPianoEngine::Config complete;
    for(int k=0;k<cr::numParams;++k){const auto& info=cr::paramTable[k];complete.panel.*(info.member)=info.hi;complete.cc[(size_t)k+6]=20+k+(20+k>=64?1:0);complete.channel[(size_t)k+6]=3;}
    const auto completeRoundTrip=ElectricPianoEngine::restore(ElectricPianoEngine::save(complete,0));
    for(const auto& info:cr::paramTable)check(completeRoundTrip.panel.*(info.member)==complete.panel.*(info.member),"all panel fields roundtrip");
    check(completeRoundTrip.cc==complete.cc&&completeRoundTrip.channel==complete.channel,"panel MIDI roundtrip");
    const cr::Params defaults;
    for(const auto& info:cr::paramTable)check(migrated.panel.*(info.member)==defaults.*(info.member),"optional panel migration");
    auto c=processor->electricPianoConfig(0);c.controls={.8f,.6f,.7f,.2f,.5f,0.f};c.cc[2]=74;c.channel[2]=2;c.panel.chorusDelay=17;c.panel.tuning=12;
    processor->setElectricPianoConfig(0,c);
    auto layerRouting=processor->layerConfig(0);layerRouting.pan=-.35f;layerRouting.outputBus=3;processor->setLayerConfig(0,layerRouting);
    using Target=ClassicPlayerAudioProcessor::LearnTarget;
    processor->beginMidiLearn(0,Target::pan);ContinuousPadRegressionAccess::cc(*processor,20,64);
    processor->beginMidiLearn(0,Target::previousTimbre);ContinuousPadRegressionAccess::cc(*processor,21,0);
    processor->beginMidiLearn(0,Target::nextTimbre);ContinuousPadRegressionAccess::cc(*processor,22,0);
    ContinuousPadRegressionAccess::cc(*processor,20,0);check(processor->layerConfig(0).pan==-1,"MIDI pan left");
    ContinuousPadRegressionAccess::cc(*processor,20,127);check(processor->layerConfig(0).pan==1,"MIDI pan right");
    processor->setLayerConfig(0,layerRouting);
    juce::MemoryBlock state;processor->getStateInformation(state);
    processor->setLayerType(0,Type::sf2);processor->setStateInformation(state.getData(),int(state.getSize()));
    check(processor->layerType(0)==Type::electricPiano,"type restore");
    check(std::abs(processor->layerConfig(0).pan+.35f)<1e-5&&processor->layerConfig(0).outputBus==3,"pan/output restore");
    check(processor->midiLearnCC(0,Target::pan)==20&&processor->midiLearnCC(0,Target::previousTimbre)==21&&processor->midiLearnCC(0,Target::nextTimbre)==22,"new learn targets restore");
    check(processor->electricPianoConfig(0).controls==c.controls&&processor->electricPianoConfig(0).cc==c.cc,"controls/learn restore");
    check(processor->electricPianoConfig(0).panel.chorusDelay==17&&processor->electricPianoConfig(0).panel.tuning==12,"processor panel restore");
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
    check(processor->electricPianoConfig(0).panel.chorusDelay==17,"program panel restore");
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
    check(ElectricPianoEngine::restore(restoredTree.getChildWithName("ElectricPiano")).panel.tuning==12,"backup panel");
    // Removing an earlier layer must move engine settings with its source.
    const int added=processor->activeLayerCount();check(processor->addLayer(Type::electricPiano),"add layer");
    processor->setElectricPianoConfig(added,c);processor->setLayerConfig(added,layerRouting);check(processor->removeLayer(0),"remove layer");
    check(processor->layerType(added-1)==Type::electricPiano&&processor->electricPianoConfig(added-1).controls==c.controls,"move layer");
    check(std::abs(processor->layerConfig(added-1).pan+.35f)<1e-5&&processor->layerConfig(added-1).outputBus==3,"remove pan/output move");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    juce::File layerPreset;
    check(processor->saveLayerPreset(0,root.getChildFile("rhodes.cklayer"),layerPreset).wasOk(),"save layer preset");
    processor->setLayerType(2,Type::electricPiano);check(processor->loadLayerPreset(2,layerPreset).wasOk(),"load preset in another layer");
    check(processor->layerType(2)==Type::electricPiano&&processor->electricPianoConfig(2).controls==processor->electricPianoConfig(0).controls,"preset controls/remap");
    check(std::abs(processor->layerConfig(2).pan-processor->layerConfig(0).pan)<1e-5&&processor->layerConfig(2).outputBus==3,"layer preset pan/output remap");
    check(processor->midiLearnCC(2,Target::nextTimbre)==22,"layer preset navigation learn");
    check(processor->electricPianoConfig(2).cc==processor->electricPianoConfig(0).cc,"preset CC remap");
    check(processor->electricPianoConfig(2).panel.chorusDelay==17&&processor->electricPianoConfig(2).panel.tuning==12,"layer preset panel loaded");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    // Old performances have no ElectricPiano child and retain their old source.
    auto legacy=juce::ValueTree::fromXml(*xml);legacy.setProperty("layerType1",0,nullptr);
    for(int i=legacy.getNumChildren();--i>=0;)if(legacy.getChild(i).hasType("ElectricPiano") || legacy.getChild(i).getProperty("id").toString().endsWith("Pan"))legacy.removeChild(i,nullptr);
    for(int i=1;i<=Sf2Engine::layerCount;++i)legacy.removeProperty("layerOutput"+juce::String(i),nullptr);
    juce::MemoryBlock oldState;if(auto oldXml=legacy.createXml())juce::AudioProcessor::copyXmlToBinary(*oldXml,oldState);
    processor->setStateInformation(oldState.getData(),int(oldState.getSize()));check(processor->layerType(0)==Type::sf2,"legacy type");
    check(std::abs(processor->layerConfig(0).pan)<1e-5f,("legacy pan default: "+std::to_string(processor->layerConfig(0).pan)).c_str());check(processor->layerConfig(0).outputBus==0,("legacy output default: "+std::to_string(processor->layerConfig(0).outputBus)).c_str());
    check(processor->electricPianoConfig(0).controls==ElectricPianoEngine::Config{}.controls,"legacy defaults");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    ElectricPianoEditorPanel panel(*processor,0);panel.setSize(704,300);
    check(panel.boundControls()==ElectricPianoEngine::Config::controlCount-2,"every Rhodes control has a widget");
    juce::Image image(juce::Image::ARGB,704,300,true);juce::Graphics g(image);panel.paintEntireComponent(g,true);
    if(const auto* out=std::getenv("CLASSIC_PLAYER_PANEL_PNG")){panel.setSize(1036,420);
        {const auto second=juce::File(juce::String(out)+".details.png");panel.showPage(1);juce::FileOutputStream f{second};f.setPosition(0);f.truncate();juce::PNGImageFormat fmt;fmt.writeImageToStream(panel.createComponentSnapshot(panel.getLocalBounds()),f);panel.showPage(0);}
        const auto shot=panel.createComponentSnapshot(panel.getLocalBounds());juce::PNGImageFormat png;
        juce::FileOutputStream stream{juce::File(out)};stream.setPosition(0);stream.truncate();png.writeImageToStream(shot,stream);panel.setSize(704,300);}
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
        check(peak>0&&peak<1,"chord headroom");check(configs[0].controls[2]==1&&std::abs(configs[0].panel.panRate-12.f)<1e-3f,"CC channel/wheel");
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
    // Exercise the exact file-list adapter used by NPNO/NSMP navigation without banks in CI.
    const auto fakeFilesRoot = juce::File::getSpecialLocation(juce::File::tempDirectory);
    const juce::Array<juce::File> pianoFiles {fakeFilesRoot.getChildFile("a.npno"), fakeFilesRoot.getChildFile("b.npno")};
    const juce::Array<juce::File> sampleFiles {fakeFilesRoot.getChildFile("a.nsmp"), fakeFilesRoot.getChildFile("b.nsmp3")};
    check(LayerMix::libraryStepIndex(pianoFiles, pianoFiles[1], 1)==0, "NPNO file-list wrap");
    check(LayerMix::libraryStepIndex(sampleFiles, sampleFiles[0], -1)==1, "NSMP file-list wrap");
    check(LayerMix::libraryStepIndex(pianoFiles, juce::File{}, 1)==0, "NPNO unloaded file-list");
    check(LayerMix::libraryStepIndex(sampleFiles, juce::File{}, -1)==1, "NSMP unloaded file-list");
    LayerCardRegressionAccess::run(*processor);
    // Actual processor render also follows the saved layer type.
    // Preset navigation and MIDI commands use the same message-thread path.
    check(processor->stepLayerTimbre(0,1),"next Rhodes");
    const auto before=processor->electricPianoConfig(0).preset;
    ContinuousPadRegressionAccess::cc(*processor,22,0);ContinuousPadRegressionAccess::cc(*processor,22,127);
    check(processor->electricPianoConfig(0).preset==(before+1)%7,"MIDI next Rhodes");
    ContinuousPadRegressionAccess::cc(*processor,22,127);
    check(processor->electricPianoConfig(0).preset==(before+1)%7,"MIDI repeat latch");
    processor->setStateInformation(state.getData(),int(state.getSize()));
    processor->prepareToPlay(48000,256);ContinuousPadRegressionAccess::activateForTest(*processor);
    audio.clear();midi.addEvent(juce::MidiMessage::noteOn(1,60,1.f),0);processor->processBlock(audio,midi);
    check(processor->layerPeak(0)>0,"processor routing");processor->panic();processor->releaseResources();
    {// The master fader must scale every layer sent to the main output.
        auto setMaster=[&](float v){for(auto* p:processor->getParameters())if(auto* r=dynamic_cast<juce::RangedAudioParameter*>(p);r&&r->paramID=="master"){r->setValueNotifyingHost(r->convertTo0to1(v));}};
        auto level=[&]{processor->prepareToPlay(48000,256);ContinuousPadRegressionAccess::activateForTest(*processor);
            juce::AudioBuffer<float> out(2,256);juce::MidiBuffer m;m.addEvent(juce::MidiMessage::noteOn(1,60,1.f),0);float peak=0;
            for(int b=0;b<12;++b){processor->processBlock(out,m);m.clear();peak=std::max(peak,out.getMagnitude(0,256));}
            processor->panic();processor->releaseResources();return peak;};
        setMaster(80);const float full=level();setMaster(0);const float zero=level();setMaster(40);const float half=level();
        std::cout<<"master: 80="<<full<<" 0="<<zero<<" 40="<<half<<'\n';
        check(full>0.001f,"master base level");check(zero<1e-5f,"master 0 silences Principal");check(std::abs(half/full-.5f)<.1f,"master scales Principal");setMaster(80);}
    // Real AudioProcessor buses: isolation, centre unity, constant power and fallback.
    for(int i=1;i<processor->activeLayerCount();++i){auto r=processor->layerConfig(i);r.enabled=false;processor->setLayerConfig(i,r);}
    c={};c.controls[5]=0;c.panel.panOn=0;processor->setElectricPianoConfig(0,c); // Vari-Pan would move the pan being measured
    auto render=[&](float pan,int requested,bool extra){
        auto layout=processor->getBusesLayout();layout.outputBuses.set(1,extra?juce::AudioChannelSet::stereo():juce::AudioChannelSet::disabled());
        check(processor->setBusesLayout(layout),"bus layout");
        auto r=processor->layerConfig(0);r.pan=pan;r.outputBus=requested;r.enabled=true;processor->setLayerConfig(0,r);
        processor->prepareToPlay(48000,256);
        juce::AudioBuffer<float> busAudio(extra?4:2,256);juce::MidiBuffer events;
        events.addEvent(juce::MidiMessage::noteOn(1,60,.8f),0);
        std::array<double,4> energy{};
        for(int b=0;b<12;++b){processor->processBlock(busAudio,events);events.clear();
            for(int ch=0;ch<busAudio.getNumChannels();++ch)for(int frame=0;frame<256;++frame){const auto v=busAudio.getSample(ch,frame);energy[(size_t)ch]+=v*v;}}
        processor->releaseResources();return energy;
    };
    const auto centre=render(0,1,true),left=render(-1,1,true),right=render(1,1,true);
    check(centre[0]==0&&centre[1]==0&&centre[2]>0&&centre[3]>0,"extra bus isolation");
    check(left[3]==0&&right[2]==0,"layer pan hard edges");
    const double power=centre[2]+centre[3];
    check(std::abs((left[2]+left[3])/power-1)<1e-4&&std::abs((right[2]+right[3])/power-1)<1e-4,"processor constant power");
    const auto main=render(0,0,false),fallback=render(0,1,false);
    check(main==fallback&&main[0]>0,"disabled bus falls back exactly");
    const auto monoL=render(-1,11,true),monoR=render(1,12,true);
    check(monoL[0]==0&&monoL[1]==0&&monoL[2]>0&&monoL[3]==0,"mono extra L isolation");
    check(monoR[0]==0&&monoR[1]==0&&monoR[2]==0&&monoR[3]>0,"mono extra R isolation");
    check(monoL==render(1,11,true),"mono ignores pan");
    check(render(0,11,false)==main,"disabled mono fallback");
    const auto mainL=render(0,9,false),mainR=render(0,10,false);
    check(mainL[0]>0&&mainL[1]==0&&mainR[0]==0&&mainR[1]>0,"two channel mono isolation");
    auto monoState=processor->layerConfig(0);monoState.outputBus=26;processor->setLayerConfig(0,monoState);
    juce::MemoryBlock monoSaved;processor->getStateInformation(monoSaved);
    processor->setStateInformation(monoSaved.getData(),int(monoSaved.getSize()));
    check(processor->layerConfig(0).outputBus==26,"mono state roundtrip");
    juce::File monoPreset;
    check(processor->saveLayerPreset(0,root.getChildFile("mono.cklayer"),monoPreset).wasOk(),"save mono preset");
    processor->setLayerType(2,Type::electricPiano); // o preset só carrega em layer do mesmo tipo
    { const auto loaded=processor->loadLayerPreset(2,monoPreset); check(loaded.wasOk(),("load mono preset: "+loaded.getErrorMessage().toStdString()).c_str()); }
    check(processor->layerConfig(2).outputBus==26,"mono preset remap");
    check(processor->removeLayer(1),"remove before mono layer");
    check(processor->layerConfig(1).outputBus==26,"mono output moves with layer");
    monoState.outputBus=99;processor->setLayerConfig(0,monoState);
    check(processor->layerConfig(0).outputBus==0,"invalid output defaults main");
    auto sparse=processor->getBusesLayout();sparse.outputBuses.set(8,juce::AudioChannelSet::stereo());
    check(processor->isBusesLayoutSupported(sparse),"sparse layout supported");
    check(processor->setBusesLayout(sparse), "apply sparse layout");
    check(processor->isLayerOutputAvailable(8) && !processor->isLayerOutputAvailable(1), "selector respects sparse enabled buses");
    check(!processor->isLayerOutputAvailable(-1) && !processor->isLayerOutputAvailable(27), "selector invalid buses");
    std::cout<<"OK: state, programs, Live Set, panel, MIDI, headroom, sample rate and panic. Storage: "<<root.getFullPathName()<<'\n';
    return 0;
}catch(const std::exception& e){std::cout<<"::error::electric-piano-integration: "<<e.what()<<std::endl;return 1;}}
