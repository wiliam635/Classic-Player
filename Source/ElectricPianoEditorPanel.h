#pragma once
#include "PluginProcessor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "ElectricPianoArtwork.h"

// Classic Rhodes front panel: presets, a ribbed metal plate with Bass Boost and Volume,
// and two pages (EFFECTS and DETAILS). Every engine control appears exactly once and
// keeps its index, so right-click MIDI Learn mappings stay valid.
class ElectricPianoEditorPanel final : public juce::Component, private juce::Timer
{
    static constexpr int designW = 1036, designH = 420;
    static constexpr int count = ElectricPianoEngine::Config::controlCount;
    using Translate = std::function<juce::String(const juce::String&)>;

    struct KnobLook final : juce::LookAndFeel_V4
    {
        void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float value,
                              float start, float end, juce::Slider&) override
        {
            const auto b = juce::Rectangle<float>((float) x, (float) y, (float) w, (float) h);
            const float r = juce::jmin(b.getWidth(), b.getHeight()) * 0.40f;
            const auto c = b.getCentre();
            g.setColour(juce::Colour(0xff4a4c4e));
            for (int i = 0; i <= 10; ++i)
            {
                const float a = start + (end - start) * (float) i / 10.0f;
                g.drawLine(c.x + std::sin(a) * r * 1.12f, c.y - std::cos(a) * r * 1.12f,
                           c.x + std::sin(a) * r * 1.24f, c.y - std::cos(a) * r * 1.24f, 1.0f);
            }
            g.setColour(juce::Colours::black.withAlpha(0.35f));
            g.fillEllipse(c.x - r, c.y - r + 2.0f, 2 * r, 2 * r);
            g.setGradientFill({ juce::Colour(0xfff4f4f2), c.x - r, c.y - r, juce::Colour(0xff7d8082), c.x + r, c.y + r, false });
            g.fillEllipse(c.x - r, c.y - r, 2 * r, 2 * r);
            g.setColour(juce::Colour(0xff222426));
            g.fillEllipse(c.x - r * 0.64f, c.y - r * 0.64f, r * 1.28f, r * 1.28f);
            const float a = start + value * (end - start);
            g.setColour(juce::Colour(0xffff8a3c));
            g.drawLine(c.x + std::sin(a) * r * 0.30f, c.y - std::cos(a) * r * 0.30f,
                       c.x + std::sin(a) * r * 0.96f, c.y - std::cos(a) * r * 0.96f, 2.6f);
        }
        juce::Label* createSliderTextBox(juce::Slider& s) override
        {
            auto* l = LookAndFeel_V4::createSliderTextBox(s);
            l->setFont(juce::Font(juce::FontOptions(11.0f)));
            l->setColour(juce::Label::textColourId, juce::Colour(0xff17191a));
            l->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
            l->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
            return l;
        }
    };

    struct Knob final : juce::Slider
    {
        std::function<void()> learn;
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (learn) learn(); }
            else Slider::mouseDown(e);
        }
    };
    // Switches and selectors: click steps through the values, right click learns.
    struct Switch final : juce::TextButton
    {
        std::function<void()> learn;
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (learn) learn(); }
            else TextButton::mouseDown(e);
        }
    };

public:
    ElectricPianoEditorPanel(ClassicPlayerAudioProcessor& p, int layer,
                             Translate translate = [](const juce::String& key) { return key; })
        : processor(p), index(layer), tr(std::move(translate))
    {
        surface.owner = this;
        addAndMakeVisible(surface);

        for (int i = 0; i < 7; ++i)
        {
            auto& b = presets[(size_t) i];
            b.setButtonText(tr(juce::String::fromUTF8(ElectricPianoEngine::presetName(i))));
            b.setBounds(8 + i * (designW - 16) / 7, 4, (designW - 16) / 7 - 3, 24);
            b.onClick = [this, i]
            {
                auto c = processor.electricPianoConfig(index);
                ElectricPianoEngine::applyPreset(c, i);
                processor.setElectricPianoConfig(index, c);
                timerCallback();
            };
            surface.addAndMakeVisible(b);
        }
        for (int i = 0; i < 2; ++i)
        {
            auto& b = pages[(size_t) i];
            b.setButtonText(i == 0 ? "EFFECTS" : "DETAILS");
            b.setBounds(470 + i * 102, 74, 100, 30);
            b.onClick = [this, i] { showPage(i); };
            surface.addAndMakeVisible(b);
        }

        // ---- face plate
        knob(ids("eqLow"), "BASS BOOST", -1, { 738, 40, 104, 98 });
        knob(0, "VOLUME", -1, { 872, 40, 104, 98 });

        // ---- EFFECTS page
        block(0, "EQ / DRIVE", ids("preampOn"), { 8, 146, 368, 132 });
        row(0, 18, 172, { { ids("eqMidGain"), "MID" }, { ids("eqMidFreq"), "MID FREQ" }, { ids("eqHigh"), "TREBLE" },
                          { ids("drive"), "DRIVE" }, { ids("envelope"), "ENVELOPE" } });
        block(0, "CHORUS", ids("chorusOn"), { 382, 146, 320, 132 });
        toggle(ids("chorusSync"), "SYNC", 0, { 640, 150, 54, 20 });
        row(0, 398, 172, { { ids("chorusRate"), "RATE" }, { ids("chorusDepth"), "DEPTH" },
                           { ids("chorusDelay"), "DELAY" }, { ids("chorusSpread"), "STEREO" } });
        block(0, "PHASER", ids("phaserOn"), { 708, 146, 320, 132 });
        toggle(ids("phaserSync"), "SYNC", 0, { 966, 150, 54, 20 });
        row(0, 724, 172, { { ids("phaserRate"), "RATE" }, { ids("phaserDepth"), "DEPTH" },
                           { ids("phaserRes"), "COLOR" }, { ids("phaserSpread"), "STEREO" } });
        block(0, "VARI-PAN", ids("panOn"), { 8, 282, 508, 134 });
        toggle(ids("panSync"), "SYNC", 0, { 454, 286, 54, 20 });
        row(0, 18, 308, { { ids("panRate"), "RATE" }, { ids("panDepth"), "INTENSITY" }, { ids("panSmooth"), "SMOOTH" } });
        selector(ids("panWave"), "WAVE", 0, { 230, 336, 66, 28 }, { "SINE", "TRI", "SQUARE", "SOFT" });
        row(0, 336, 308, { { 4, "WHEEL RATE" }, { 5, "WHEEL DEPTH" } });
        block(0, "COMP", ids("compOn"), { 522, 282, 232, 134 });
        row(0, 533, 308, { { ids("compAmount"), "AMOUNT" }, { ids("compThresh"), "THRESHOLD" }, { ids("compMakeup"), "MAKEUP" } });
        block(0, "DELAY", ids("delayOn"), { 760, 282, 268, 134 });
        toggle(ids("delayPing"), "PING", 0, { 908, 286, 54, 20 });
        toggle(ids("delaySync"), "SYNC", 0, { 966, 286, 54, 20 });
        row(0, 789, 308, { { ids("delayTime"), "TIME" }, { ids("delayFeed"), "FEEDBACK" }, { ids("delayMix"), "MIX" } });

        // ---- DETAILS page
        block(1, "MODEL", -1, { 8, 146, 420, 270 });
        selector(ids("model"), "MODEL", 1, { 22, 204, 86, 30 }, { "MODEL 1", "MODEL 2", "MODEL 3", "MODEL 4", "MODEL 5", "MODEL 6" });
        row(1, 122, 176, { { ids("timbre"), "TINE" }, { ids("hardness"), "HAMMER" }, { ids("strike"), "STRIKE" } });
        row(1, 22, 300, { { ids("damper"), "DAMPER" }, { ids("mechNoise"), "MECH NOISE" },
                          { ids("pedalNoise"), "PEDAL NOISE" }, { ids("tuning"), "TUNE" } });
        block(1, "SOUND / TOUCH", -1, { 436, 146, 320, 270 });
        row(1, 449, 176, { { 2, "TIMBRE" }, { 3, "BARK" }, { 1, "RELEASE" } });
        row(1, 498, 300, { { ids("velCurve"), "VEL CURVE" }, { ids("velDepth"), "VEL DEPTH" } });
        block(1, "AMP / MIC", -1, { 764, 146, 264, 270 });
        selector(ids("ampType"), "AMP", 1, { 782, 204, 106, 30 }, { "DI", "SUITCASE", "COMBO" });
        selector(ids("micType"), "MIC", 1, { 904, 204, 106, 30 }, { "CONDENSER", "DYNAMIC" });
        row(1, 798, 300, { { ids("volume"), "AMP VOL" }, { ids("level"), "LEVEL" } });

        showPage(0);
        timerCallback();
        startTimerHz(15);
    }

    ~ElectricPianoEditorPanel() override
    {
        for (auto* k : knobs) if (k != nullptr) k->setLookAndFeel(nullptr);
    }

    void resized() override
    {
        const float scale = juce::jmin((float) getWidth() / designW, (float) getHeight() / designH);
        surface.setTransform({});
        surface.setBounds(0, 0, designW, designH);
        surface.setTransform(juce::AffineTransform::scale(scale).translated(
            ((float) getWidth() - designW * scale) * 0.5f, 0.0f));
    }

    // Number of engine controls that have a widget, for tests.
    int boundControls() const
    {
        int n = 0;
        for (const auto& item : items) n += item.control != nullptr ? 1 : 0;
        return n;
    }

    void showPage(int newPage)
    {
        page = newPage;
        for (auto& item : items)
        {
            if (item.control == nullptr) continue;
            const bool visible = item.page < 0 || item.page == page;
            item.control->setVisible(visible);
            if (item.caption != nullptr) item.caption->setVisible(visible);
        }
        for (int i = 0; i < 2; ++i)
        {
            pages[(size_t) i].setColour(juce::TextButton::buttonColourId, juce::Colour(i == page ? 0xffed6827 : 0xff3a3c3e));
            pages[(size_t) i].setColour(juce::TextButton::textColourOffId, juce::Colour(0xfff4f2ee));
        }
        surface.repaint();
    }

private:
    struct Block { int page, control; juce::String title; juce::Rectangle<int> area; };
    struct Item { juce::Component* control = nullptr; juce::Label* caption = nullptr; int page = -1; };

    struct Surface final : juce::Component
    {
        ElectricPianoEditorPanel* owner = nullptr;
        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff1b1c1e));
            const juce::Rectangle<float> plate(8, 34, designW - 16, 106);
            g.setGradientFill({ juce::Colour(0xffdfe1e2), 0, plate.getY(), juce::Colour(0xff9da1a4), 0, plate.getBottom(), false });
            g.fillRoundedRectangle(plate, 5);
            for (float y = plate.getY() + 5; y < plate.getBottom() - 4; y += 6)
            {
                g.setColour(juce::Colours::white.withAlpha(0.55f)); g.fillRect(plate.getX() + 4, y, plate.getWidth() - 8, 1.0f);
                g.setColour(juce::Colours::black.withAlpha(0.18f)); g.fillRect(plate.getX() + 4, y + 2, plate.getWidth() - 8, 1.0f);
            }
            g.setColour(juce::Colour(0xff17191a));
            g.fillRoundedRectangle(26, 50, 300, 74, 6);
            g.setColour(juce::Colour(0xfff1ede4));
            g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultSerifFontName(), 34.0f, juce::Font::bold)));
            g.drawText("Classic Rhodes", 40, 54, 280, 44, juce::Justification::centredLeft);
            g.setFont(juce::Font(juce::FontOptions(11.0f)));
            g.drawText("CLASSIC KEYS  /  ELECTRIC PIANO", 42, 98, 270, 18, juce::Justification::centredLeft);
            g.setColour(juce::Colour(0xfff0f0f0));
            g.fillRoundedRectangle(724, 37, 266, 100, 6);
            g.setColour(juce::Colour(0xff3a3c3e));
            g.drawRoundedRectangle(724, 37, 266, 100, 6, 2);

            for (const auto& b : owner->blocks)
            {
                if (b.page != owner->page) continue;
                const auto a = b.area.toFloat();
                g.setGradientFill({ juce::Colour(0xffe4e5e6), 0, a.getY(), juce::Colour(0xffb9bcbf), 0, a.getBottom(), false });
                g.fillRoundedRectangle(a, 6);
                g.setColour(juce::Colour(0xff55585b));
                g.drawRoundedRectangle(a, 6, 1.5f);
                g.setColour(juce::Colour(0xff17191a));
                g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
                g.drawText(owner->tr(b.title), b.area.getX() + (b.control >= 0 ? 48 : 12), b.area.getY() + 5, 200, 20,
                           juce::Justification::centredLeft);
            }
        }
    } surface;

    static int ids(const char* id)
    {
        for (int i = 0; i < cr::numParams; ++i)
            if (juce::String(cr::paramTable[i].id) == id) return 6 + i;
        jassertfalse;
        return 6;
    }

    static float valueOf(const ElectricPianoEngine::Config& c, int i)
    {
        return i < 6 ? c.controls[(size_t) i] : c.panel.*(cr::paramTable[i - 6].member);
    }

    void setValue(int i, float v)
    {
        auto c = processor.electricPianoConfig(index);
        if (i < 6) c.controls[(size_t) i] = v;
        else c.panel.*(cr::paramTable[i - 6].member) = v;
        // Bass Boost lives on the preamp: turning it switches the preamp on.
        if (i == ids("eqLow") && std::abs(v) > 0.05f) c.panel.preampOn = 1.0f;
        c.preset = -1;
        processor.setElectricPianoConfig(index, c);
    }

    void learnMenu(int i, juce::Component* target)
    {
        juce::PopupMenu m;
        const auto current = processor.electricPianoConfig(index);
        if (current.cc[(size_t) i] >= 0)
            m.addItem(100, "CC " + juce::String(current.cc[(size_t) i]) + " / CH " + juce::String(current.channel[(size_t) i]), false);
        m.addItem(1, "MIDI Learn");
        m.addItem(2, tr("Remover MIDI Learn"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target),
            [safe = juce::Component::SafePointer<ElectricPianoEditorPanel>(this), i](int choice)
            {
                if (safe == nullptr || choice == 0) return;
                auto c = safe->processor.electricPianoConfig(safe->index);
                if (choice == 1) c.learning = i;
                else { c.cc[(size_t) i] = -1; c.channel[(size_t) i] = 0; c.learning = -1; }
                safe->processor.setElectricPianoConfig(safe->index, c);
            });
    }

    juce::Label* caption(const juce::String& text, juce::Rectangle<int> area)
    {
        auto* l = labels.add(new juce::Label({}, tr(text)));
        l->setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        l->setJustificationType(juce::Justification::centred);
        l->setInterceptsMouseClicks(false, false);
        l->setMinimumHorizontalScale(0.7f);
        l->setBounds(area);
        surface.addAndMakeVisible(l);
        return l;
    }

    void knob(int i, const juce::String& name, int onPage, juce::Rectangle<int> area)
    {
        auto* k = new Knob();
        widgets.add(k);
        knobs[(size_t) i] = k;
        auto* label = caption(name, area.removeFromTop(14));
        k->setLookAndFeel(&look);
        k->getProperties().set("midiDedicated", true); // own MIDI menu: no program-wide one on top
        k->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        float lo = 0, hi = 1, def = ep::factoryPresets[0][(size_t) (i < 6 ? i : 0)], step = 0;
        juce::String id;
        if (i >= 6)
        {
            const auto& info = cr::paramTable[i - 6];
            lo = info.lo; hi = info.hi; def = info.def; step = info.step; id = info.id;
        }
        k->textFromValueFunction = [id, lo, hi](double v)
        {
            if (id == "eqLow" || id == "eqMidGain" || id == "eqHigh" || id == "compThresh"
                || id == "compMakeup" || id == "level") return juce::String(v, 1) + " dB";
            if (id == "eqMidFreq") return juce::String(juce::roundToInt(v)) + " Hz";
            if (id == "panRate" || id == "chorusRate" || id == "phaserRate") return juce::String(v, 2) + " Hz";
            if (id == "chorusDelay" || id == "delayTime") return juce::String(juce::roundToInt(v)) + " ms";
            if (lo == 0.0f && hi <= 1.0f) return juce::String(juce::roundToInt(v / hi * 100.0)) + " %";
            return juce::String(juce::roundToInt(v));
        };
        k->setTextBoxStyle(juce::Slider::TextBoxBelow, false, area.getWidth(), 14);
        k->setRange(lo, hi, step);
        k->setDoubleClickReturnValue(true, def);
        k->setTooltip(tr(name) + " - " + tr(juce::String::fromUTF8("Botão direito: MIDI Learn")));
        k->onValueChange = [this, i, k] { setValue(i, (float) k->getValue()); };
        k->learn = [this, i, k] { learnMenu(i, k); };
        k->setBounds(area);
        surface.addAndMakeVisible(k);
        items[(size_t) i] = { k, label, onPage };
    }

    void row(int onPage, int x, int y, std::initializer_list<std::pair<int, const char*>> list)
    {
        const int cellW = onPage == 1 ? 98 : 70;
        for (const auto& entry : list)
        {
            knob(entry.first, entry.second, onPage, { x, y, cellW, 100 });
            x += cellW;
        }
    }

    void addSwitch(int i, Switch* s, juce::Label* label, int onPage)
    {
        s->learn = [this, i, s] { learnMenu(i, s); };
        s->getProperties().set("midiDedicated", true);
        s->setTooltip(tr(juce::String::fromUTF8("Botão direito: MIDI Learn")));
        surface.addAndMakeVisible(s);
        switches[(size_t) i] = s;
        items[(size_t) i] = { s, label, onPage };
    }

    void toggle(int i, const juce::String& name, int onPage, juce::Rectangle<int> area)
    {
        auto* s = new Switch();
        widgets.add(s);
        s->setButtonText(tr(name));
        s->setBounds(area);
        s->onClick = [this, i]
        {
            setValue(i, valueOf(processor.electricPianoConfig(index), i) < 0.5f ? 1.0f : 0.0f);
            timerCallback();
        };
        addSwitch(i, s, nullptr, onPage);
    }

    void selector(int i, const juce::String& name, int onPage, juce::Rectangle<int> area, juce::StringArray choices)
    {
        auto* s = new Switch();
        widgets.add(s);
        s->setBounds(area);
        auto* label = caption(name, area.withY(area.getY() - 18).withHeight(14));
        options[(size_t) i] = choices;
        s->onClick = [this, i, n = choices.size()]
        {
            const auto now = juce::roundToInt(valueOf(processor.electricPianoConfig(index), i));
            setValue(i, (float) ((now + 1) % n));
            timerCallback();
        };
        addSwitch(i, s, label, onPage);
    }

    // A titled box; when it has an engine switch, the on/off button sits beside the title.
    void block(int onPage, const juce::String& title, int control, juce::Rectangle<int> area)
    {
        blocks.push_back({ onPage, control, title, area });
        if (control >= 0)
            toggle(control, "ON", onPage, { area.getX() + 8, area.getY() + 5, 34, 20 });
    }

    void timerCallback() override
    {
        const auto c = processor.electricPianoConfig(index);
        for (int p = 0; p < 7; ++p)
            presets[(size_t) p].setColour(juce::TextButton::buttonColourId, juce::Colour(c.preset == p ? 0xffed6827 : 0xff2b2d2f));
        for (int i = 0; i < count; ++i)
        {
            const auto& item = items[(size_t) i];
            if (auto* k = knobs[(size_t) i])
                if (! k->isMouseButtonDown()) k->setValue(valueOf(c, i), juce::dontSendNotification);
            if (auto* s = switches[(size_t) i])
            {
                const auto& choices = options[(size_t) i];
                const int v = juce::roundToInt(valueOf(c, i));
                const bool lit = choices.isEmpty() && v > 0;
                if (! choices.isEmpty()) s->setButtonText(tr(choices[juce::jlimit(0, choices.size() - 1, v)]));
                s->setColour(juce::TextButton::buttonColourId, juce::Colour(c.learning == i ? 0xffc65300 : lit ? 0xffed6827 : 0xff3a3c3e));
                s->setColour(juce::TextButton::textColourOffId, juce::Colour(0xfff4f2ee));
            }
            if (item.caption != nullptr)
                item.caption->setColour(juce::Label::textColourId, juce::Colour(c.learning == i ? 0xffc65300 : 0xff17191a));
        }
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    Translate tr;
    KnobLook look;
    juce::OwnedArray<juce::Component> widgets;
    juce::OwnedArray<juce::Label> labels;
    std::array<Knob*, count> knobs {};
    std::array<Switch*, count> switches {};
    std::array<juce::StringArray, count> options;
    std::array<Item, count> items {};
    std::vector<Block> blocks;
    std::array<juce::TextButton, 7> presets;
    std::array<juce::TextButton, 2> pages;
    int page = 0;
};
