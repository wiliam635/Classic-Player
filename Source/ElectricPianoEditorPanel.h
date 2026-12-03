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
            const float r=std::min(b.getWidth(),b.getHeight())*.42f;const auto c=b.getCentre();
            g.setColour(juce::Colour(0xffb9b9b3));for(int i=0;i<=24;++i){const float a=start+(end-start)*i/24.f;g.drawLine(c.x+std::sin(a)*r*1.18f,c.y-std::cos(a)*r*1.18f,c.x+std::sin(a)*r*1.27f,c.y-std::cos(a)*r*1.27f,1);}
            juce::Path ring;ring.addCentredArc(c.x,c.y,r*1.08f,r*1.08f,0,start,start+value*(end-start),true);g.setColour(juce::Colour(0xffed6827));g.strokePath(ring,juce::PathStrokeType(1.6f));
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
        surface.tr=tr;holder.addAndMakeVisible(surface);viewport.setViewedComponent(&holder,false);viewport.setScrollBarsShown(true,false);addAndMakeVisible(viewport);
        const std::array<const char*,6> legacy {"VOLUME","RELEASE","TIMBRE","BARK","VARI-PAN RATE","VARI-PAN DEPTH"};
        for(size_t i=0;i<knobs.size();++i){auto& k=knobs[i];k.setLookAndFeel(&look);k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle(juce::Slider::TextBoxBelow,false,76,18);
            float lo=0,hi=1,def=ep::factoryPresets[0][i<6?i:0];juce::String name;
            if(i<6){name=legacy[i];}else {const auto& info=cr::paramTable[i-6];lo=info.lo;hi=info.hi;def=info.def;name=juce::String::fromUTF8(info.name);}
            k.setRange(lo,hi,i>=6?cr::paramTable[i-6].step:0);k.setDoubleClickReturnValue(true,def);
            k.setTooltip(tr(name)+" - "+tr(juce::String::fromUTF8("Botão direito: MIDI Learn")));
            k.onValueChange=[this,i]{auto c=processor.electricPianoConfig(index);if(i<6)c.controls[i]=float(knobs[i].getValue());else c.panel.*(cr::paramTable[i-6].member)=float(knobs[i].getValue());c.preset=-1;processor.setElectricPianoConfig(index,c);};
            k.learn=[this,i]{juce::PopupMenu m;m.addItem(1,"MIDI Learn");m.addItem(2,tr("Remover MIDI Learn"));
                m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&knobs[i]),[safe=juce::Component::SafePointer<ElectricPianoEditorPanel>(this),i](int choice){
                    if(safe==nullptr||choice==0)return;auto c=safe->processor.electricPianoConfig(safe->index);
                    if(choice==1)c.learning=int(i);else {c.cc[i]=-1;c.channel[i]=0;c.learning=-1;}safe->processor.setElectricPianoConfig(safe->index,c);});};
            surface.addAndMakeVisible(k);labels[i].setText(tr(name),juce::dontSendNotification);labels[i].setFont(juce::Font(10.f));labels[i].setJustificationType(juce::Justification::centred);surface.addAndMakeVisible(labels[i]);}
        for(int i=0;i<7;++i){auto& b=presets[(size_t)i];b.setButtonText(tr(juce::String::fromUTF8(ElectricPianoEngine::presetName(i))));
            b.onClick=[this,i]{auto c=processor.electricPianoConfig(index);ElectricPianoEngine::applyPreset(c,i);processor.setElectricPianoConfig(index,c);timerCallback();};addAndMakeVisible(b);}
        velocityMode.setButtonText("CURVE | DEPTH");velocityMode.onClick=[this]{velocityDepth=!velocityDepth;resized();};surface.addAndMakeVisible(velocityMode);
        for(int i=0;i<4;++i){auto& b=arrows[(size_t)i];b.setButtonText(i%2==0?juce::String::fromUTF8("▲"):juce::String::fromUTF8("▼"));b.onClick=[this,i]{auto c=processor.electricPianoConfig(index);float& value=i<2?c.panel.ampType:c.panel.micType;const int count=i<2?3:2;value=float((int(value)+(i%2==0?1:count-1))%count);c.preset=-1;processor.setElectricPianoConfig(index,c);};surface.addAndMakeVisible(b);}
        timerCallback();startTimerHz(15);
    }
    ~ElectricPianoEditorPanel() override {for(auto& k:knobs)k.setLookAndFeel(nullptr);}
    void resized() override {
        for(int i=0;i<7;++i)presets[(size_t)i].setBounds(8+i*(getWidth()-16)/7,4,(getWidth()-16)/7-2,24);
        viewport.setBounds(0,32,getWidth(),std::max(0,getHeight()-32));
        // The design is 1100x820; scale it to the panel width so nothing is cut off at the sides.
        const int bar=viewport.getScrollBarThickness();
        const float scale=juce::jlimit(.55f,1.5f,float(std::max(1,getWidth()-bar))/1100.f);
        surface.setSize(1100,820);surface.setTransform(juce::AffineTransform::scale(scale));
        holder.setSize(std::max(1,getWidth()-bar),int(820*scale)+4);viewport.setViewPosition(0,viewport.getViewPositionY());
        // Top two rows follow the reference; all remaining functions are below.
        const std::array<const char*,16> front {"tuning","mechNoise","timbre","hardness","strike","damper","level","velCurve","pedalNoise","panSmooth","compThresh","chorusDelay","chorusSpread","phaserRes","phaserSpread","delayPing"};
        int extra=0;
        for(size_t i=0;i<knobs.size();++i){int slot=-1;const juce::String id=i<6?"":cr::paramTable[i-6].id;
            for(int j=0;j<int(front.size());++j)if(id==front[(size_t)j])slot=j;
            if(id=="velDepth")slot=7;
            int x,y;
            if(slot>=0){x=40+(slot<9?slot:slot-9)*105;y=slot<9?55:205;}else {x=28+(extra%10)*105;y=385+(extra/10)*105;++extra;}
            knobs[i].setBounds(x,y,88,77);labels[i].setBounds(x-7,y+77,102,18);
            const bool visible=id=="velCurve"?!velocityDepth:id=="velDepth"?velocityDepth:true;knobs[i].setVisible(visible);labels[i].setVisible(visible);
        }
        velocityMode.setBounds(767,157,100,20);
        for(int i=0;i<4;++i)arrows[(size_t)i].setBounds(i<2?800:950,226+(i%2)*24,26,22);
    }
    void paint(juce::Graphics& g) override {g.fillAll(juce::Colour(0xff626b5a));}
private:
    struct Surface : juce::Component {
        juce::String amp="DI",mic="CONDENSER";
        std::function<juce::String(const juce::String&)> tr=[](const juce::String& text){return text;};
        void paint(juce::Graphics& g) override {
            g.fillAll(juce::Colour(0xff1e1f20));
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffb17642),0,0,juce::Colour(0xff4d2915),16,0,false));g.fillRect(0,0,16,getHeight());g.fillRect(getWidth()-16,0,16,getHeight());
            g.setColour(juce::Colour(0xff473b30));g.drawRoundedRectangle(20,15,1060,325,10,3);
            for(int x:{28,530,1062}){g.setColour(juce::Colour(0xff727675));g.fillEllipse(float(x),2.f,7.f,7.f);g.setColour(juce::Colours::black);g.drawLine(float(x+2),5.f,float(x+5),5.f);}
            g.setColour(juce::Colour(0xff777874));for(int i=0;i<7;++i){float x=22.f+i*2;g.drawLine(x,60,x,310,.5f);}
            g.setColour(juce::Colour(0xffbdbbb5));g.fillRect(16,3,getWidth()-32,5);
            const std::array<const char*,10> titles {"MAIN","VOICING","VELOCITY","PEDAL","PAN","COMP","CHORUS","PHASER","DELAY","AMP / CAB     MIC TYPE"};
            const int xs[]{30,345,765,900,30,135,240,450,660,790};const int ws[]{310,415,130,130,100,100,205,205,120,270};
            for(int i=0;i<10;++i){int y=i<4?27:180;g.setColour(juce::Colour(0xffa9aaa7));g.drawLine(float(xs[i]),float(y+6),float(xs[i]+10),float(y+16));g.drawLine(float(xs[i]+10),float(y+16),float(xs[i]+ws[i]-10),float(y+16));g.drawLine(float(xs[i]+ws[i]-10),float(y+16),float(xs[i]+ws[i]),float(y+6));g.setFont(11.f);g.drawText(tr(titles[(size_t)i]),xs[i],y-1,ws[i],15,juce::Justification::centred);}
            g.setColour(juce::Colours::black);g.fillRoundedRectangle(788,215,280,80,4);
            g.setColour(juce::Colour(0xffff6825));g.setFont(17.f);g.drawText(amp,832,231,100,40,juce::Justification::centred);g.setFont(11.f);g.drawText(mic,978,231,88,40,juce::Justification::centred);
            g.setColour(juce::Colour(0xffbdbbb5));g.drawLine(28,353,1070,353);g.drawText("CLASSIC RHODES  /  "+tr("Controles"),28,357,1040,22,juce::Justification::centred);
        }
    } surface;
    void timerCallback() override {
        const auto c=processor.electricPianoConfig(index);
        surface.amp=c.panel.ampType<.5f?"DI":c.panel.ampType<1.5f?"SUITCASE":"COMBO";surface.mic=tr(c.panel.micType<.5f?"Condensador":juce::String::fromUTF8("Dinâmico"));surface.repaint();
        for(int p=0;p<7;++p)presets[(size_t)p].setColour(juce::TextButton::buttonColourId,c.preset==p?juce::Colour(0xffed6827):juce::Colour(0xff252525));
        for(size_t i=0;i<knobs.size();++i){if(!knobs[i].isMouseButtonDown())knobs[i].setValue(i<6?c.controls[i]:c.panel.*(cr::paramTable[i-6].member),juce::dontSendNotification);labels[i].setColour(juce::Label::textColourId,c.learning==int(i)?juce::Colours::orange:juce::Colour(0xffeee5d6));}
    }
    ClassicPlayerAudioProcessor& processor;int index;
    std::function<juce::String(const juce::String&)> tr;
    std::array<Knob,ElectricPianoEngine::Config::controlCount> knobs;std::array<juce::Label,ElectricPianoEngine::Config::controlCount> labels;
    struct Holder : juce::Component {} holder;juce::Viewport viewport;juce::TextButton velocityMode;bool velocityDepth=false;
    std::array<juce::TextButton,4> arrows;std::array<juce::TextButton,7> presets;
};
