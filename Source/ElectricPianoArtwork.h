#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Vector artwork shared by the editor and the layer card.
inline void drawClassicElectricPiano(juce::Graphics& g, juce::Rectangle<float> bounds, bool miniature, bool stacked=false)
{
    juce::Graphics::ScopedSaveState save(g);
    g.addTransform(juce::AffineTransform::scale(bounds.getWidth()/1000.f,bounds.getHeight()/300.f)
                       .translated(bounds.getX(),bounds.getY()));
    g.setColour(juce::Colour(0xffadb4b5));
    for(float x:{145.f,855.f})g.drawLine(x,253,x+(x<500?-30:30),299,7);
    juce::Path wood;wood.startNewSubPath(90,12);wood.lineTo(910,12);wood.lineTo(970,110);wood.lineTo(30,110);wood.closeSubPath();
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffa46a3a),0,12,juce::Colour(0xff3b1d0b),0,110,false));g.fillPath(wood);
    g.setColour(juce::Colour(0xffd4a168));g.strokePath(wood,juce::PathStrokeType(2));
    juce::Random grain(1973);
    g.saveState();g.reduceClipRegion(wood);
    for(int i=0;i<150;++i){float x=grain.nextFloat()*1000,y=grain.nextFloat()*110;
        g.setColour(juce::Colour(i%2?0xff2c1409:0xffe0a267).withAlpha(.3f));g.drawLine(x,y,x+40+grain.nextFloat()*220,y+1,1);}
    g.restoreState();
    juce::Path frame;frame.startNewSubPath(30,112);frame.lineTo(970,112);frame.lineTo(990,249);frame.lineTo(10,249);frame.closeSubPath();
    g.setColour(juce::Colour(0xffb8bab6));g.fillPath(frame);
    g.setColour(juce::Colour(0xff202123));g.fillRect(38.f,120.f,924.f,miniature?64.f:stacked?148.f:115.f);
    const float keyY=miniature?171.f:stacked?268.f:233.f,keyH=miniature?62.f:20.f;
    for(int i=0;i<42;++i){const float x=40+i*920.f/42;
        g.setColour(juce::Colour(0xffeeeee7));g.fillRect(x,keyY,920.f/42-1,keyH);
        if(i%7!=2&&i%7!=6){g.setColour(juce::Colour(0xff141618));g.fillRect(x+15,keyY,12.f,keyH*.62f);}}
    g.setColour(juce::Colour(0xff703d1c));g.fillRect(10.f,stacked?289.f:254.f,980.f,stacked?11.f:20.f);
    if(miniature)return;
    g.setColour(juce::Colour(0xff10191a));g.fillEllipse(290.f,23.f,76.f,76.f);
    g.setColour(juce::Colour(0xff16d8ec));g.drawEllipse(294.f,27.f,68.f,68.f,2);
    g.setColour(juce::Colours::ivory);g.setFont(22);g.drawText("CK",300,33,56,34,juce::Justification::centred);
    g.setFont(8);g.drawText("CLASSIC KEYS",296,68,65,14,juce::Justification::centred);
    g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultSerifFontName(),36.f,juce::Font::bold)));
    g.drawText("Classic Rhodes",380,30,510,58,juce::Justification::centredLeft);
}
