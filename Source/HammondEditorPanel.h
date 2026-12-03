#pragma once
#include "PluginProcessor.h"
#include "MidiLearnButton.h"
#include "ClassicPlayerAssets.h"
#include <functional>
#include <utility>

std::unique_ptr<juce::Component> createHammondEditorContent(
    ClassicPlayerAudioProcessor&, int layer,
    std::function<void()> reverbCallback = {},
    std::function<void()> compressorCallback = {},
    std::function<void()> chorusCallback = {},
    std::function<void()> eqCallback = {},
    std::function<void()> savePresetCallback = {},
    std::function<void()> loadPresetCallback = {});

// The Classic B3 console and rotary cabinet pages inside a layer: instrument controls
// only, deliberately without an on-screen keyboard.
class HammondEditorPanel final : public juce::Component, private juce::Timer
{
    static constexpr int faceWidth = 1140, faceHeight = 300;
    static juce::Colour ivory() { return juce::Colour(0xffe6dcc0); }
    static juce::Colour ebony() { return juce::Colour(0xff1c1b1a); }
    static juce::Colour brown() { return juce::Colour(0xff7a3524); }
    static juce::Colour panelDark() { return juce::Colour(0xff222120); }
    static juce::Colour lettering() { return juce::Colour(0xffb9b6b0); }
    static juce::Colour lampRed() { return juce::Colour(0xffff4028); }

    static void ink(juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, float height,
                    juce::Colour c = lettering(), bool bold = false)
    {
        g.setColour(c);
        g.setFont(juce::Font(juce::FontOptions(height, bold ? juce::Font::bold : juce::Font::plain)));
        g.drawFittedText(s, r, juce::Justification::centred, 3, 0.8f);
    }
    // Procedural wood: a warm gradient with irregular grain lines.
    static void wood(juce::Graphics& g, juce::Rectangle<float> r, float corner)
    {
        juce::Path shape;
        shape.addRoundedRectangle(r, corner);
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(shape);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff9a5a34), r.getX(), r.getY(),
                                               juce::Colour(0xff643620), r.getX(), r.getBottom(), false));
        g.fillRect(r);
        juce::Random random(1935);
        for (int i = 0; i < (int) (r.getHeight() / 2.2f); ++i)
        {
            const float y = r.getY() + random.nextFloat() * r.getHeight();
            juce::Path grain;
            grain.startNewSubPath(r.getX(), y);
            for (float x = r.getX(); x < r.getRight(); x += 90.0f)
                grain.quadraticTo(x + 45.0f, y + (random.nextFloat() - 0.5f) * 7.0f, x + 90.0f, y + (random.nextFloat() - 0.5f) * 3.0f);
            g.setColour(juce::Colour(random.nextBool() ? 0xff3d1d0du : 0xffc4814fu).withAlpha(0.10f + random.nextFloat() * 0.16f));
            g.strokePath(grain, juce::PathStrokeType(0.6f + random.nextFloat() * 1.6f));
        }
    }
    static void screw(juce::Graphics& g, float x, float y)
    {
        g.setColour(juce::Colour(0xff8a8884));
        g.fillEllipse(x - 6, y - 6, 12, 12);
        g.setColour(juce::Colour(0xff2a2927));
        g.drawLine(x - 4, y - 4, x + 4, y + 4, 2.0f);
    }

    struct KnobLook final : juce::LookAndFeel_V4
    {
        void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float position,
                              float start, float end, juce::Slider&) override
        {
            const auto area = juce::Rectangle<int>(x, y, w, h).toFloat().reduced(3.0f);
            const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f - 4.0f;
            const auto centre = area.getCentre();
            g.setColour(juce::Colour(0xff6e6c68));
            for (int i = 0; i <= 8; ++i)
            {
                const float a = start + (end - start) * (float) i / 8.0f;
                g.drawLine(juce::Line<float>(centre.getPointOnCircumference(radius + 1.0f, a),
                                             centre.getPointOnCircumference(radius + 5.0f, a)), 1.2f);
            }
            g.setColour(juce::Colours::black.withAlpha(0.45f));
            g.fillEllipse(centre.x - radius + 2, centre.y - radius + 4, radius * 2, radius * 2);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff3a3937), centre.x, centre.y - radius,
                                                   juce::Colour(0xff0d0d0c), centre.x, centre.y + radius, false));
            g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2, radius * 2);
            const float a = start + (end - start) * position;
            g.setColour(juce::Colours::white);
            g.drawLine(juce::Line<float>(centre.getPointOnCircumference(radius * 0.45f, a),
                                         centre.getPointOnCircumference(radius * 0.92f, a)),
                       juce::jmax(2.0f, radius * 0.1f));
        }
    } knobLook;

    // A drawbar is pulled towards the player: 0 pushed in, 8 fully out. It stays a
    // juce::Slider so the program-wide MIDI Learn can drive it.
    struct Drawbar final : juce::Slider
    {
        static constexpr float step = 17.0f, capHeight = 56.0f;
        Drawbar()
        {
            setRange(0, 8, 1);
            setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        }
        void paint(juce::Graphics& g) override
        {
            const int value = juce::roundToInt(getValue());
            const float w = (float) getWidth(), top = (float) value * step;
            const auto stem = juce::Rectangle<float>(w * 0.2f, 0, w * 0.6f, top + 2);
            g.setColour(juce::Colour(0xffd9d6cf));
            g.fillRect(stem);
            g.setColour(ebony());
            g.fillRect(stem.reduced(4.0f, 0));
            for (int i = 1; i <= value; ++i) // the scale slides out with the bar
                ink(g, juce::String(i), {0, (int) (top - (float) i * step), getWidth(), (int) step}, 13.0f, juce::Colours::white, true);
            const auto cap = juce::Rectangle<float>(2, top, w - 4, capHeight);
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillRoundedRectangle(cap.translated(0, 4), 4);
            g.setGradientFill(juce::ColourGradient(colour.brighter(0.15f), 0, cap.getY(), colour.darker(0.35f), 0, cap.getBottom(), false));
            g.fillRoundedRectangle(cap, 4);
            g.setColour(juce::Colours::white.withAlpha(0.16f));
            g.fillRoundedRectangle(cap.withTrimmedTop(capHeight * 0.62f).reduced(3, 3), 3);
            ink(g, foot, getLocalBounds().removeFromBottom(18), 13.0f);
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            dragging = ! e.mods.isPopupMenu();
            if (! dragging) return;
            grab = e.position.y - (float) getValue() * step;
            if (grab < 0 || grab > capHeight) grab = capHeight * 0.5f; // click on the scale: jump there
            mouseDrag(e);
        }
        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (dragging) setValue(juce::jlimit(0, 8, juce::roundToInt((e.position.y - grab) / step)), juce::sendNotificationSync);
        }
        void mouseUp(const juce::MouseEvent&) override { dragging = false; }
        void mouseDoubleClick(const juce::MouseEvent&) override {}
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
        {
            if (std::abs(wheel.deltaY) > 0.0f)
                setValue(getValue() + (wheel.deltaY < 0 ? 1 : -1), juce::sendNotificationSync);
        }
        juce::Colour colour;
        juce::String foot;
        float grab = 0;
        bool dragging = false;
    };

    // Ivory rocker tab with an upper and a lower position.
    struct Rocker final : juce::Component
    {
        Rocker(juce::String upperText, juce::String middleText, juce::String lowerText)
            : upper(std::move(upperText)), middle(std::move(middleText)), lower(std::move(lowerText))
        { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        void setState(bool up) { if (on != up) { on = up; repaint(); } }
        void paint(juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour(juce::Colours::black);
            g.fillRoundedRectangle(r, 4);
            r = r.reduced(3).withTrimmedTop(on ? 0.0f : 5.0f).withTrimmedBottom(on ? 5.0f : 0.0f);
            g.setGradientFill(juce::ColourGradient(on ? ivory() : ivory().darker(0.12f), 0, r.getY(),
                                                   on ? ivory().darker(0.12f) : ivory(), 0, r.getBottom(), false));
            g.fillRoundedRectangle(r, 3);
            auto t = r.toNearestInt();
            const int quarter = t.getHeight() / 4;
            ink(g, upper, t.removeFromTop(quarter), 11.0f, on ? ebony() : ebony().withAlpha(0.4f), true);
            ink(g, lower, t.removeFromBottom(quarter), 11.0f, on ? ebony().withAlpha(0.4f) : ebony(), true);
            ink(g, middle, t, 10.0f, ebony());
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            on = ! on;
            repaint();
            if (onChange) onChange(on);
        }
        juce::String upper, middle, lower;
        std::function<void(bool)> onChange;
        bool on = false;
    };

    // Half-moon lever: off (brake), slow, fast.
    struct Lever final : juce::Component
    {
        Lever() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        void setValue(int v) { if (value != v) { value = v; repaint(); } }
        void paint(juce::Graphics& g) override
        {
            const float w = (float) getWidth();
            const juce::Point<float> pivot(w * 0.16f, 34.0f);
            const juce::Point<float> end(w * (0.48f + 0.17f * (float) value), 34.0f + (value == 1 ? 0.0f : 6.0f));
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.drawLine(juce::Line<float>(pivot, end), 9.0f);
            g.setColour(juce::Colour(0xffa9a6a0));
            g.drawLine(juce::Line<float>(pivot.translated(0, -4), end.translated(0, -4)), 6.0f);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffe8e6e0), end.x - 8, end.y - 18,
                                                   juce::Colour(0xff4a4946), end.x + 10, end.y + 6, false));
            g.fillEllipse(end.x - 14, end.y - 18, 28, 28);
            const char* names[3] {"OFF", "SLOW", "FAST"};
            for (int i = 0; i < 3; ++i)
                ink(g, names[i], {i * getWidth() / 3, getHeight() - 22, getWidth() / 3, 20}, 14.0f,
                    i == value ? juce::Colours::white : lettering().withAlpha(0.55f), i == value);
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            const int next = juce::jlimit(0, 2, e.x * 3 / juce::jmax(1, getWidth()));
            if (next == value) return;
            setValue(next);
            if (onChange) onChange(next);
        }
        void mouseDrag(const juce::MouseEvent& e) override { mouseDown(e); }
        std::function<void(int)> onChange;
        int value = 1;
    };

    // Seven-position vibrato / chorus selector.
    struct Scanner final : juce::Component
    {
        Scanner() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        void setValue(int v) { if (value != v) { value = v; repaint(); } }
        static float angle(int i) { return juce::MathConstants<float>::pi * (-0.75f + 0.25f * (float) i); }
        juce::Point<float> centre() const { return {(float) getWidth() * 0.5f, 58.0f}; }
        void paint(juce::Graphics& g) override
        {
            const char* names[7] {"OFF", "V-1", "V-2", "V-3", "C-1", "C-2", "C-3"};
            const auto c = centre();
            for (int i = 0; i < 7; ++i)
            {
                const auto at = c.getPointOnCircumference(43.0f, angle(i));
                ink(g, names[i], {(int) at.x - 17, (int) at.y - 8, 34, 16}, 12.0f,
                    i == value ? juce::Colours::white : lettering().withAlpha(0.6f), i == value);
            }
            g.setColour(juce::Colour(0xff0d0d0c));
            g.fillEllipse(c.x - 27, c.y - 27, 54, 54);
            g.setColour(juce::Colour(0xffd9d6cf));
            g.drawLine(juce::Line<float>(c, c.getPointOnCircumference(25.0f, angle(value))), 7.0f);
            ink(g, "VIBRATO / CHORUS", getLocalBounds().removeFromBottom(18), 13.0f);
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            int next = (value + 1) % 7;
            if (e.position.getDistanceFrom(centre()) >= 24.0f)
                next = juce::jlimit(0, 6, juce::roundToInt(centre().getAngleToPoint(e.position)
                                                           / (juce::MathConstants<float>::pi * 0.25f)) + 3);
            setValue(next);
            if (onChange) onChange(next);
        }
        std::function<void(int)> onChange;
        int value = 0;
    };

    struct Lamp final : juce::Component
    {
        Lamp() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        void setState(bool v) { if (on != v) { on = v; repaint(); } }
        void paint(juce::Graphics& g) override
        {
            const auto c = juce::Point<float>((float) getWidth() * 0.5f, 24.0f);
            if (on)
            {
                g.setGradientFill(juce::ColourGradient(lampRed().withAlpha(0.6f), c.x, c.y,
                                                       lampRed().withAlpha(0.0f), c.x + 24, c.y, true));
                g.fillEllipse(c.x - 24, c.y - 24, 48, 48);
            }
            g.setColour(on ? lampRed() : juce::Colour(0xff4a1a14));
            g.fillEllipse(c.x - 9, c.y - 9, 18, 18);
            ink(g, "POWER", getLocalBounds().removeFromBottom(18), 14.0f);
        }
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            setState(! on);
            if (onChange) onChange(on);
        }
        std::function<void(bool)> onChange;
        bool on = true;
    };

    struct Face final : juce::Component
    {
        std::function<void(juce::Graphics&)> draw;
        void paint(juce::Graphics& g) override { if (draw) draw(g); }
    };

public:
    void setUiTextTranslator(std::function<juce::String(const juce::String&)> translator)
    {
        translateUiText = std::move(translator);
        refresh();
    }

    HammondEditorPanel(ClassicPlayerAudioProcessor& p, int layer) : processor(p), index(layer)
    {
        // The preset selector stays the first child of the panel.
        preset.addItem("Personalizado", 1);
        const auto names = HammondEngine::presetNames();
        for (int i = HammondEngine::firstListedPreset; i < names.size(); ++i) preset.addItem(names[i], i + 2);
        addAndMakeVisible(preset);
        preset.onChange = [this]
        {
            if (preset.getSelectedId() < 2) return;
            const int chosen = preset.getSelectedId() - 2;
            processor.setLayerReleaseControl(index, 0.0f);
            const auto old = processor.hammondConfig(index);
            auto c = HammondEngine::preset(chosen);
            c.routing = old.routing; c.routing.release = 0.0f;
            c.cc = old.cc; c.channel = old.channel; c.level = old.level;
            // The cabinet set-up is the player's room, not part of a registration.
            c.rotaryPower = old.rotaryPower; c.mics = old.mics; c.hornSpeed = old.hornSpeed; c.drumSpeed = old.drumSpeed;
            c.distance = old.distance; c.reflections = old.reflections; c.acceleration = old.acceleration;
            c.tune = old.tune; c.hornWidth = old.hornWidth; c.drumWidth = old.drumWidth; c.dryLevel = old.dryLevel;
            if (chosen < 33) { c.vibrato = old.vibrato; c.leslieBalance = old.leslieBalance; }
            if (chosen < 33 || chosen >= 43) c.drumGain = old.drumGain;
            if (chosen < 43) c.organReverb = old.organReverb;
            processor.setHammondConfig(index, c);
            refresh();
        };
        for (size_t i = 0; i < tabs.size(); ++i)
        {
            tabs[i].setButtonText(i == 0 ? "CONSOLE" : i == 1 ? "ROTARY" : "AJUSTES");
            tabs[i].setClickingTogglesState(true);
            tabs[i].setRadioGroupId(8310);
            tabs[i].setConnectedEdges(i == 0 ? juce::Button::ConnectedOnRight : i == 1 ? juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
            tabs[i].onClick = [this, i] { showTab((int) i); };
            addAndMakeVisible(tabs[i]);
        }
        tabs[0].setToggleState(true, juce::dontSendNotification);

        addAndMakeVisible(view);
        view.addAndMakeVisible(holder);
        holder.addAndMakeVisible(console);
        holder.addChildComponent(rotary);
        holder.addChildComponent(voicing);
        voicing.draw = [this](juce::Graphics& g)
        {
            g.fillAll(juce::Colour(0xff191817));
            g.setColour(panelDark());
            g.fillRoundedRectangle(12, 12, 1116, 276, 8);
            const std::array<const char*, 9> names {"AFINAÇÃO", "CLICK AO SOLTAR", "PERC. VOLUME", "PERC. TEMPO", "VIBRATO VELOC.", "VIBRATO INTENS.", "ESTÉREO CORNETA", "ESTÉREO GRAVE", "SOM SECO"};
            for (int i = 0; i < 9; ++i)
                ink(g, translate(juce::String::fromUTF8(names[(size_t) i])), {60 + (i % 5) * 215, 126 + (i / 5) * 136, 120, 18}, 13.0f);
        };
        console.draw = [](juce::Graphics& g) { paintConsole(g); };
        rotary.draw = [this](juce::Graphics& g) { paintRotary(g); };

        const std::array<const char*, 9> feet {"16", "5 1/3", "8", "4", "2 2/3", "2", "1 3/5", "1 1/3", "1"};
        const std::array<juce::Colour, 9> caps {brown(), brown(), ivory(), ivory(), ebony().brighter(0.08f), ivory(),
                                                ebony().brighter(0.08f), ebony().brighter(0.08f), ivory()};
        const auto key = [this](const juce::String& name) { return "pk:ham:" + juce::String(index) + ":" + name; };
        for (size_t i = 0; i < bars.size(); ++i)
        {
            bars[i].foot = feet[i];
            bars[i].colour = caps[i];
            bars[i].getProperties().set("midiKey", key("bar" + juce::String((int) i)));
            bars[i].onValueChange = [this, i]
            {
                auto c = processor.hammondConfig(index);
                const auto value = juce::roundToInt(bars[i].getValue());
                bars[i].repaint();
                if (c.bars[i] == value) return;
                c.bars[i] = value; c.preset = -1;
                processor.setHammondConfig(index, c);
            };
            console.addAndMakeVisible(bars[i]);
        }

        scanner.onChange = [this](int v) { edit([v](Config& c) { c.vibrato = v; }); };
        lever.onChange = rotaryLever.onChange = [this](int v) { edit([v](Config& c) { c.leslie = v; }); refresh(); };
        percOn.onChange = [this](bool on) { edit([this, on](Config& c) { c.percussion = on ? percHarmonic : 0; c.preset = -1; }); };
        percSoft.onChange = [this](bool on) { edit([on](Config& c) { c.percSoft = on; c.preset = -1; }); };
        percSlow.onChange = [this](bool on) { edit([on](Config& c) { c.percSlow = on; c.preset = -1; }); };
        percThird.onChange = [this](bool third)
        {
            percHarmonic = third ? 3 : 2;
            edit([this](Config& c) { if (c.percussion != 0) { c.percussion = percHarmonic; c.preset = -1; } });
        };
        for (auto* c : std::initializer_list<juce::Component*> {&lever, &scanner, &percOn, &percSoft, &percSlow, &percThird})
            console.addAndMakeVisible(c);

        // Percent knobs. The flag marks the ones that belong to the registration (editing them
        // leaves the factory preset); level and cabinet settings do not.
        knob(console, level, &Config::level, "level", false);
        knob(console, leakage, &Config::leakage, "leakage", true);
        knob(console, reverb, &Config::organReverb, "reverb", true);
        knob(console, click, &Config::click, "click", true);
        knob(console, drive, &Config::drive, "drive", true);
        knob(rotary, drumGain, &Config::drumGain, "drumGain", false);
        knob(rotary, reflections, &Config::reflections, "reflections", false);
        knob(rotary, distance, &Config::distance, "distance", false);
        knob(rotary, hornSpeed, &Config::hornSpeed, "hornSpeed", false);
        knob(rotary, drumSpeed, &Config::drumSpeed, "drumSpeed", false);
        knob(rotary, acceleration, &Config::acceleration, "acceleration", false);

        knob(voicing, tune, &Config::tune, "tune", false);
        knob(voicing, clickOff, &Config::clickOff, "clickOff", true);
        knob(voicing, percLevel, &Config::percLevel, "percLevel", true);
        knob(voicing, percDecay, &Config::percDecay, "percDecay", true);
        knob(voicing, vibRate, &Config::vibRate, "vibRate", true);
        knob(voicing, vibAmount, &Config::vibAmount, "vibAmount", true);
        knob(voicing, hornWidth, &Config::hornWidth, "hornWidth", false);
        knob(voicing, drumWidth, &Config::drumWidth, "drumWidth", false);
        knob(voicing, dryLevel, &Config::dryLevel, "dryLevel", false);

        power.onChange = [this](bool on) { edit([on](Config& c) { c.rotaryPower = on; }); };
        mics.addItemList({"Par aberto", "Par XY", "Mono"}, 1);
        mics.onChange = [this] { edit([this](Config& c) { c.mics = juce::jmax(0, mics.getSelectedId() - 1); }); };
        for (auto* c : std::initializer_list<juce::Component*> {&power, &mics, &rotaryLever})
            rotary.addAndMakeVisible(c);

        const std::array<const char*, 9> barNames {"16 ft", "5 1/3 ft", "8 ft", "4 ft", "2 2/3 ft", "2 ft", "1 3/5 ft", "1 1/3 ft", "1 ft"};
        for (int i = 0; i < 9; ++i) target.addItem("Drawbar " + juce::String(barNames[(size_t) i]), i + 1);
        target.addItem("Leslie / Mod wheel", 10);
        target.addItem("Level", 11);
        target.addItem("Click", 12);
        target.addItem("Leakage", 13);
        target.addItem("Drive", 14);
        target.addItem("Reverb", 15);
        target.setSelectedId(1, juce::dontSendNotification);
        for (auto* component : std::initializer_list<juce::Component*> {&target, &learn, &clear, &mapping})
            addAndMakeVisible(component);
        target.onChange = [this] { edit([](Config& c) { c.learning = -1; }); refresh(); };
        learn.onClick = [this] { edit([this](Config& c) { c.learning = c.learning >= 0 ? -1 : target.getSelectedId() - 1; }); refresh(); };
        clear.onClick = [this]
        {
            edit([this](Config& c) { c.cc[(size_t) (target.getSelectedId() - 1)] = -1; c.learning = -1; });
            refresh();
        };
        learn.onClearMapping = clear.onClick;
        applyColours();
        setSize(1036, 300);
        refresh();
        startTimerHz(15);
    }
    ~HammondEditorPanel() override
    {
        stopTimer();
        for (auto* k : knobSliders()) k->setLookAndFeel(nullptr);
        edit([](Config& c) { c.learning = -1; });
    }
    void resized() override
    {
        tabs[0].setBounds(8, 3, 86, 24);
        tabs[1].setBounds(94, 3, 86, 24);
        tabs[2].setBounds(180, 3, 86, 24);
        preset.setBounds(getWidth() - 258, 3, 250, 24);
        // Both pages are drawn at one size and scaled into the free area.
        const float scale = juce::jmin((float) (getWidth() - 8) / faceWidth, (float) (getHeight() - 32) / faceHeight);
        const int w = (int) (faceWidth * scale), h = (int) (faceHeight * scale);
        view.setBounds((getWidth() - w) / 2, 30, w, h);
        holder.setBounds(view.getLocalBounds());
        for (auto* face : {&console, &rotary, &voicing})
        {
            face->setBounds(0, 0, faceWidth, faceHeight);
            face->setTransform(juce::AffineTransform::scale(scale));
        }
        lever.setBounds(32, 44, 200, 72);
        scanner.setBounds(56, 124, 154, 120);
        for (size_t i = 0; i < bars.size(); ++i) bars[i].setBounds(254 + (int) i * 50, 16, 44, 266);
        percOn.setBounds(722, 48, 52, 116);
        percSoft.setBounds(779, 48, 52, 116);
        percSlow.setBounds(836, 48, 52, 116);
        percThird.setBounds(893, 48, 52, 116);
        leakage.setBounds(720, 186, 56, 62);
        reverb.setBounds(778, 186, 56, 62);
        click.setBounds(836, 186, 56, 62);
        drive.setBounds(894, 186, 56, 62);
        level.setBounds(974, 48, 136, 142);
        power.setBounds(70, 30, 110, 80);
        mics.setBounds(45, 152, 160, 30);
        rotaryLever.setBounds(20, 206, 210, 74);
        drumGain.setBounds(560, 28, 120, 96);
        reflections.setBounds(730, 28, 120, 96);
        distance.setBounds(900, 28, 120, 96);
        hornSpeed.setBounds(560, 164, 120, 96);
        drumSpeed.setBounds(730, 164, 120, 96);
        acceleration.setBounds(900, 164, 120, 96);
        tune.setBounds(60, 28, 120, 96);
        clickOff.setBounds(275, 28, 120, 96);
        percLevel.setBounds(490, 28, 120, 96);
        percDecay.setBounds(705, 28, 120, 96);
        vibRate.setBounds(920, 28, 120, 96);
        vibAmount.setBounds(60, 164, 120, 96);
        hornWidth.setBounds(275, 164, 120, 96);
        drumWidth.setBounds(490, 164, 120, 96);
        dryLevel.setBounds(705, 164, 120, 96);
        // MIDI Learn shares the top row, between the page tabs and the presets.
        target.setBounds(278, 3, 140, 24);
        learn.setBounds(424, 3, 100, 24);
        clear.setBounds(530, 3, 72, 24);
        mapping.setBounds(608, 3, juce::jmax(0, getWidth() - 258 - 614), 24);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff161514)); }

private:
    using Config = HammondEngine::Config;
    template <typename Change> void edit(Change change)
    {
        auto c = processor.hammondConfig(index);
        change(c);
        processor.setHammondConfig(index, c);
    }
    void knob(Face& face, juce::Slider& slider, float Config::*field, const juce::String& name, bool registration)
    {
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        slider.setRange(0, 100, 1);
        slider.setTextValueSuffix(" %");
        slider.setPopupDisplayEnabled(true, false, this);
        slider.setLookAndFeel(&knobLook);
        slider.getProperties().set("midiKey", "pk:ham:" + juce::String(index) + ":" + name);
        slider.onValueChange = [this, &slider, field, registration]
        {
            auto c = processor.hammondConfig(index);
            const auto value = (float) slider.getValue() / 100.0f;
            // Ignore the rounding of the percent display so a preset is not marked as edited.
            if (std::abs(c.*field - value) < 0.0051f) return;
            c.*field = value;
            if (registration) c.preset = -1;
            processor.setHammondConfig(index, c);
        };
        face.addAndMakeVisible(slider);
    }
    std::array<juce::Slider*, 20> knobSliders()
    {
        return {&level, &leakage, &reverb, &click, &drive, &drumGain, &reflections, &distance, &hornSpeed, &drumSpeed, &acceleration,
                &tune, &clickOff, &percLevel, &percDecay, &vibRate, &vibAmount, &hornWidth, &drumWidth, &dryLevel};
    }
    static void paintConsole(juce::Graphics& g)
    {
        wood(g, {0, 0, (float) faceWidth, (float) faceHeight}, 14);
        g.setColour(panelDark());
        g.fillRoundedRectangle(12, 12, 1116, 276, 8);
        ink(g, "ROTARY", {30, 26, 200, 18}, 13.0f);
        g.setColour(ivory());
        g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultSerifFontName(), 34.0f, juce::Font::bold)));
        g.drawText("Classic B3", 28, 244, 210, 38, juce::Justification::centred);
        ink(g, "PERCUSSION", {720, 26, 224, 18}, 13.0f);
        const std::array<const char*, 4> smallCaptions {"LEAK", "REVERB", "CLICK", "DRIVE"};
        for (int i = 0; i < 4; ++i) ink(g, smallCaptions[(size_t) i], {719 + i * 58, 250, 58, 18}, 13.0f);
        ink(g, "VOLUME", {974, 192, 136, 18}, 13.0f);
    }
    void paintRotary(juce::Graphics& g) const
    {
        g.fillAll(juce::Colour(0xff191817));
        g.setColour(panelDark());
        g.fillRoundedRectangle(12, 12, 1116, 276, 8);
        for (float x : {26.0f, 1114.0f}) for (float y : {26.0f, 274.0f}) screw(g, x, y);
        ink(g, "MIC SETUP", {45, 130, 160, 18}, 14.0f);
        // The rotary cabinet with its two rotors, drawn from scratch.
        wood(g, {270, 40, 110, 226}, 3);
        wood(g, {380, 40, 110, 226}, 3);
        g.setColour(juce::Colours::black.withAlpha(0.28f));
        g.fillRect(380, 40, 110, 226);
        g.setColour(juce::Colour(0xff1a0f09));
        for (int row = 0; row < 3; ++row) for (int x : {282, 392}) g.fillRoundedRectangle((float) x, 56.0f + (float) row * 17, 86, 8, 4);
        for (int row = 0; row < 5; ++row) for (int x : {282, 392}) g.fillRoundedRectangle((float) x, 160.0f + (float) row * 19, 86, 8, 4);
        const std::array<std::pair<const char*, juce::Point<int>>, 6> captions {{
            {"DRUM GAIN", {560, 126}}, {"REFLECTIONS", {730, 126}}, {"DISTANCE", {900, 126}},
            {"HORN SPEED", {560, 262}}, {"DRUM SPEED", {730, 262}}, {"ACCEL. SPEED", {900, 262}}}};
        for (const auto& caption : captions) ink(g, caption.first, {caption.second.x, caption.second.y, 120, 18}, 13.0f);
    }
    void showTab(int tab)
    {
        console.setVisible(tab == 0);
        rotary.setVisible(tab == 1);
        voicing.setVisible(tab == 2);
        tabs[(size_t) tab].setToggleState(true, juce::dontSendNotification);
    }
    void applyColours()
    {
        for (auto* selector : {&preset, &target, &mics})
        {
            selector->setColour(juce::ComboBox::backgroundColourId, ebony());
            selector->setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff6a6864));
            selector->setColour(juce::ComboBox::textColourId, ivory());
            selector->setColour(juce::ComboBox::arrowColourId, ivory());
        }
        for (auto& button : tabs)
        {
            button.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2b1d1a));
            button.setColour(juce::TextButton::buttonOnColourId, ivory());
            button.setColour(juce::TextButton::textColourOffId, ivory());
            button.setColour(juce::TextButton::textColourOnId, ebony());
        }
        mapping.setColour(juce::Label::textColourId, ivory());
    }
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh()
    {
        const auto c = processor.hammondConfig(index);
        if (c.preset >= 0 && c.preset < HammondEngine::firstListedPreset) // an earlier registration, by name only
            preset.setText(HammondEngine::presetNames()[c.preset], juce::dontSendNotification);
        else
            preset.setSelectedId(c.preset + 2, juce::dontSendNotification);
        for (size_t i = 0; i < 9; ++i)
            if (! bars[i].isMouseButtonDown() && juce::roundToInt(bars[i].getValue()) != c.bars[i])
            { bars[i].setValue(c.bars[i], juce::dontSendNotification); bars[i].repaint(); }
        lever.setValue(c.leslie);
        rotaryLever.setValue(c.leslie);
        scanner.setValue(c.vibrato);
        if (c.percussion != 0) percHarmonic = c.percussion;
        percOn.setState(c.percussion != 0);
        percSoft.setState(c.percSoft);
        percSlow.setState(c.percSlow);
        percThird.setState(percHarmonic == 3);
        power.setState(c.rotaryPower);
        mics.setSelectedId(c.mics + 1, juce::dontSendNotification);
        const std::array<float, 20> values {c.level, c.leakage, c.organReverb, c.click, c.drive, c.drumGain,
                                            c.reflections, c.distance, c.hornSpeed, c.drumSpeed, c.acceleration,
                                            c.tune, c.clickOff, c.percLevel, c.percDecay, c.vibRate, c.vibAmount, c.hornWidth, c.drumWidth, c.dryLevel};
        const auto sliders = knobSliders();
        for (size_t i = 0; i < sliders.size(); ++i)
            if (! sliders[i]->isMouseButtonDown()) sliders[i]->setValue(values[i] * 100.0f, juce::dontSendNotification);
        learn.setButtonText(translate(c.learning >= 0 ? "CANCELAR" : "LEARN CC"));
        const auto selected = (size_t) (target.getSelectedId() - 1);
        const auto learned = c.cc[selected] < 0 ? juce::String {}
            : "CC " + juce::String(c.cc[selected]) + " / CH " + juce::String(c.channel[selected]);
        mapping.setText(translate(selected == 9 ? "MOD: CC 1" + (learned.isEmpty() ? juce::String {} : " + " + learned)
                                  : learned.isEmpty() ? juce::String("Sem CC") : learned), juce::dontSendNotification);
    }
    juce::String translate(const juce::String& value) const { return translateUiText ? translateUiText(value) : value; }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::ComboBox preset, target, mics;
    std::array<juce::TextButton, 3> tabs;
    juce::Component view, holder;
    Face console, rotary, voicing;
    juce::Slider tune, clickOff, percLevel, percDecay, vibRate, vibAmount, hornWidth, drumWidth, dryLevel;
    std::array<Drawbar, 9> bars;
    juce::Slider level, leakage, reverb, click, drive, drumGain, reflections, distance, hornSpeed, drumSpeed, acceleration;
    Lever lever, rotaryLever;
    Scanner scanner;
    Rocker percOn {"ON", "PERC", "OFF"}, percSoft {"SOFT", "PERC\nVOL", "NORM"},
           percSlow {"SLOW", "PERC\nDECAY", "FAST"}, percThird {"THIRD", "HARM\nSEL", "SECOND"};
    Lamp power;
    MidiLearnButton learn {"LEARN CC"};
    juce::TextButton clear {"LIMPAR"};
    juce::Label mapping;
    int percHarmonic = 3;
    std::function<juce::String(const juce::String&)> translateUiText;
};
