#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "ElectricPianoArtwork.h"

// Adapted from the user's wood/metal reference, at the layer editor's scale.
class ElectricPianoEditorPanel final : public juce::Component, private juce::Timer
{
    struct KnobLook final : juce::LookAndFeel_V4 {
        void drawRotarySlider(juce::Graphics& g,int x,int y,int w,int h,float value,float start,float end,juce::Slider&) override {
            auto b=juce::Rectangle<float>(float(x),float(y),float(w),float(h)).reduced(8);
            const float r=std::min(b.getWidth(),b.getHeight())*.5f;const auto c=b.getCentre();
            g.setColour(juce::Colours::black);g.fillEllipse(c.x-r-2,c.y-r+2,2*r+4,2*r+4);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffe6e4de),c.x-r,c.y-r,juce::Colour(0xff555453),c.x+r,c.y+r,false));
            g.fillEllipse(c.x-r,c.y-r,2*r,2*r);g.setColour(juce::Colour(0xffa6aaa8));
            g.fillEllipse(c.x-r*.72f,c.y-r*.72f,r*1.44f,r*1.44f);
            const float a=start+value*(end-start);g.setColour(juce::Colour(0xff171a1a));
            g.drawLine(c.x+std::sin(a)*r*.34f,c.y-std::cos(a)*r*.34f,c.x+std::sin(a)*r*.86f,c.y-std::cos(a)*r*.86f,3);
        }
    } look;
    struct Knob final : juce::Slider {
        std::function<void()> learn;
        void mouseDown(const juce::MouseEvent& e) override {if(e.mods.isPopupMenu()){if(learn)learn();}else Slider::mouseDown(e);}
    };
public:
    ElectricPianoEditorPanel(ClassicPlayerAudioProcessor& p,int layer,std::function<juce::String(const juce::String&)> translate=[](const juce::String& key){return key;}):processor(p),index(layer),tr(std::move(translate)){
        const std::array<const char*,6> names {"VOLUME","RELEASE","TIMBRE","BARK","VARI-PAN RATE","VARI-PAN DEPTH"};
        for(size_t i=0;i<6;++i){auto& k=knobs[i];k.setLookAndFeel(&look);k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle(juce::Slider::TextBoxBelow,false,64,20);k.setRange(i==4?.5:0,i==4?12:i==5?100:1,.001);
            if(i==4)k.setTextValueSuffix(" Hz");else if(i==5)k.setTextValueSuffix(" %");
            k.setTooltip(tr(names[i])+" - "+tr(juce::String::fromUTF8("Botão direito: MIDI Learn")));
            k.onValueChange=[this,i]{auto c=processor.electricPianoConfig(index);c.controls[i]=float(i==4?(knobs[i].getValue()-.5)/11.5:i==5?knobs[i].getValue()/100:knobs[i].getValue());c.preset=-1;processor.setElectricPianoConfig(index,c);};
            k.learn=[this,i]{juce::PopupMenu m;m.addItem(1,"MIDI Learn");m.addItem(2,tr("Remover MIDI Learn"));
                m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&knobs[i]),[safe=juce::Component::SafePointer<ElectricPianoEditorPanel>(this),i](int choice){
                    if(safe==nullptr||choice==0)return;auto c=safe->processor.electricPianoConfig(safe->index);
                    if(choice==1)c.learning=int(i);else {c.cc[i]=-1;c.channel[i]=0;c.learning=-1;}safe->processor.setElectricPianoConfig(safe->index,c);});};
            addAndMakeVisible(k);labels[i].setText(tr(names[i]),juce::dontSendNotification);labels[i].setJustificationType(juce::Justification::centred);addAndMakeVisible(labels[i]);}
        for(int i=0;i<7;++i){auto& b=presets[(size_t)i];b.setButtonText(tr(juce::String::fromUTF8(ElectricPianoEngine::presetName(i))));
            b.onClick=[this,i]{auto c=processor.electricPianoConfig(index);ElectricPianoEngine::applyPreset(c,i);processor.setElectricPianoConfig(index,c);timerCallback();};addAndMakeVisible(b);}
        presetStatus.setJustificationType(juce::Justification::centred);presetStatus.setColour(juce::Label::textColourId,juce::Colours::ivory);
        addAndMakeVisible(presetStatus);
        timerCallback();startTimerHz(15);
    }
    ~ElectricPianoEditorPanel() override {for(auto& k:knobs)k.setLookAndFeel(nullptr);}
    void resized() override {
        const bool narrow=getWidth()<650;
        const int tabRows=narrow?2:1, tabColumns=narrow?4:7;
        for(int i=0;i<7;++i)presets[(size_t)i].setBounds(8+(i%tabColumns)*(getWidth()-16)/tabColumns,4+(i/tabColumns)*23,(getWidth()-16)/tabColumns-2,22);
        const float top=float(8+23*tabRows),h=getHeight()-top;
        artwork={8,top,float(getWidth()-16),h};
        presetStatus.setBounds(getWidth()/3,getHeight()-20,getWidth()/3,20);
        const int cols=narrow?3:6;
        for(int i=0;i<6;++i){int x=14+(i%cols)*(getWidth()-28)/cols;
            int y=int(top+h*.40f)+(i/cols)*int(h*(narrow?.25f:.39f));
            int kh=int(h*(narrow?.20f:.32f));
            knobs[(size_t)i].setBounds(x,y,(getWidth()-28)/cols,kh);
            labels[(size_t)i].setBounds(x,y+kh,(getWidth()-28)/cols,18);}
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff626b5a));drawClassicElectricPiano(g,artwork,false,getWidth()<650);
    }

private:
    void timerCallback() override {const auto c=processor.electricPianoConfig(index);presetStatus.setText(tr(juce::String::fromUTF8(ElectricPianoEngine::presetName(c.preset))),juce::dontSendNotification);for(int p=0;p<7;++p)presets[(size_t)p].setColour(juce::TextButton::buttonColourId,c.preset==p?juce::Colour(0xffed6827):juce::Colour(0xff252525));for(size_t i=0;i<6;++i){if(!knobs[i].isMouseButtonDown())knobs[i].setValue(i==4?.5+11.5*c.controls[i]:i==5?100*c.controls[i]:c.controls[i],juce::dontSendNotification);
        labels[i].setColour(juce::Label::textColourId,c.learning==int(i)?juce::Colours::orange:juce::Colour(0xffeee5d6));}}
    ClassicPlayerAudioProcessor& processor;int index;
    std::function<juce::String(const juce::String&)> tr;
    std::array<Knob,6> knobs;std::array<juce::Label,6> labels;
    juce::Label presetStatus;std::array<juce::TextButton,7> presets;juce::Rectangle<float> artwork;
};
