#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "ClassicPlayerAssets.h"

// Adapted from the user's wood/metal reference, at the layer editor's scale.
class ElectricPianoEditorPanel final : public juce::Component, private juce::Timer
{
    struct KnobLook final : juce::LookAndFeel_V4 {
        void drawRotarySlider(juce::Graphics& g,int x,int y,int w,int h,float value,float start,float end,juce::Slider&) override {
            auto b=juce::Rectangle<float>(float(x),float(y),float(w),float(h)).reduced(8);
            const float r=std::min(b.getWidth(),b.getHeight())*.5f;const auto c=b.getCentre();
            g.setColour(juce::Colours::black);g.fillEllipse(c.x-r-2,c.y-r+2,2*r+4,2*r+4);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffe6e4de),c.x-r,c.y-r,juce::Colour(0xff555453),c.x+r,c.y+r,false));
            g.fillEllipse(c.x-r,c.y-r,2*r,2*r);g.setColour(juce::Colour(0xff151515));
            g.fillEllipse(c.x-r*.72f,c.y-r*.72f,r*1.44f,r*1.44f);
            const float a=start+value*(end-start);g.setColour(juce::Colour(0xfff2e3c7));
            g.drawLine(c.x+std::sin(a)*r*.34f,c.y-std::cos(a)*r*.34f,c.x+std::sin(a)*r*.86f,c.y-std::cos(a)*r*.86f,3);
        }
    } look;
    struct Knob final : juce::Slider {
        std::function<void()> learn;
        void mouseDown(const juce::MouseEvent& e) override {if(e.mods.isPopupMenu()){if(learn)learn();}else Slider::mouseDown(e);}
    };
public:
    ElectricPianoEditorPanel(ClassicPlayerAudioProcessor& p,int layer):processor(p),index(layer){
        const std::array<const char*,5> names {"Volume","Release","Timbre / brilho","Bark","Leslie"};
        for(size_t i=0;i<5;++i){auto& k=knobs[i];k.setLookAndFeel(&look);k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle(juce::Slider::TextBoxBelow,false,64,20);k.setRange(0,1,i==4?.5:.001);
            k.setTooltip(juce::String(names[i])+" — botão direito: MIDI Learn");
            k.onValueChange=[this,i]{auto c=processor.electricPianoConfig(index);c.controls[i]=float(knobs[i].getValue());processor.setElectricPianoConfig(index,c);};
            k.learn=[this,i]{juce::PopupMenu m;m.addItem(1,"MIDI Learn");m.addItem(2,"Remover MIDI Learn");
                m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&knobs[i]),[safe=juce::Component::SafePointer<ElectricPianoEditorPanel>(this),i](int choice){
                    if(safe==nullptr||choice==0)return;auto c=safe->processor.electricPianoConfig(safe->index);
                    if(choice==1)c.learning=int(i);else {c.cc[i]=-1;c.channel[i]=0;c.learning=-1;}safe->processor.setElectricPianoConfig(safe->index,c);});};
            addAndMakeVisible(k);labels[i].setText(names[i],juce::dontSendNotification);labels[i].setJustificationType(juce::Justification::centred);addAndMakeVisible(labels[i]);}
        timerCallback();startTimerHz(15);
    }
    ~ElectricPianoEditorPanel() override {for(auto& k:knobs)k.setLookAndFeel(nullptr);}
    void resized() override {const int cell=(getWidth()-32)/5;for(int i=0;i<5;++i){knobs[(size_t)i].setBounds(16+i*cell,146,cell,112);labels[(size_t)i].setBounds(16+i*cell,262,cell,24);}}
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff171719));auto wood=juce::Rectangle<float>(8,8,float(getWidth()-16),126);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff9a5a2a),0,8,juce::Colour(0xff4d2a13),0,134,false));g.fillRoundedRectangle(wood,8);
        juce::Random random(1973);g.saveState();g.reduceClipRegion(wood.toNearestInt());
        for(int i=0;i<180;++i){float x=random.nextFloat()*getWidth(),y=8+random.nextFloat()*126;
            juce::Path grain;grain.startNewSubPath(x,y);grain.quadraticTo(x+70,y-3,x+140,y+1);
            g.setColour(juce::Colour(i%3?0xff241006:0xffd89455).withAlpha(.22f));g.strokePath(grain,juce::PathStrokeType(.8f));}g.restoreState();
        int logoSize=0;const auto* logoData=ClassicPlayerAssets::getNamedResource("classickeyslogo_jpeg",logoSize);
        const auto logo=logoData?juce::ImageCache::getFromMemory(logoData,logoSize):juce::Image{};
        g.drawImageWithin(logo,28,26,92,86,juce::RectanglePlacement::centred);
        g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultSerifFontName(),38.f,juce::Font::bold)));
        g.setColour(juce::Colour(0xfff3e6cc));g.drawText("Classic Rhodes",136,28,getWidth()-156,65,juce::Justification::centredLeft);
        g.setFont(13);g.drawText("ELECTRIC PIANO  •  LESLIE: OFF / SLOW / FAST",136,93,getWidth()-156,22,juce::Justification::centredLeft);
        g.setColour(juce::Colour(0xffb4b1a9));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(5),8,3);
    }
private:
    void timerCallback() override {const auto c=processor.electricPianoConfig(index);for(size_t i=0;i<5;++i){if(!knobs[i].isMouseButtonDown())knobs[i].setValue(c.controls[i],juce::dontSendNotification);
        labels[i].setColour(juce::Label::textColourId,c.learning==int(i)?juce::Colours::orange:juce::Colour(0xffeee5d6));}}
    ClassicPlayerAudioProcessor& processor;int index;
    std::array<Knob,5> knobs;std::array<juce::Label,5> labels;
};
