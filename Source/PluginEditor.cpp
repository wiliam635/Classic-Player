#include "PluginEditor.h"
#include "ClassicBackup.h"
#include "AnalogEditorPanel.h"
#include "AnalogBrowserPresets.h"
#include "HammondEditorPanel.h"
#include "ElectricPianoEditorPanel.h"
#include "Dx7VoiceEditorPanel.h"
#include "NordFaceplate.h"
#include "LicenseVerifier.h"
#include "ClassicPlayerAssets.h"
#include "ChordDetector.h"
#if JucePlugin_Build_Standalone
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <initializer_list>
#include <limits>
#include <set>
#include <utility>
#if JUCE_MAC
 #include <mach/mach.h>
#elif JUCE_WINDOWS
 #include <windows.h>
 #include <psapi.h>
 #pragma comment(lib, "psapi.lib")
#endif


#if JUCE_ANDROID
namespace
{
// Android's document picker returns content URIs. Engines require seekable local
// files, so stage the selected document in app-private storage without broad
// storage permissions. Retain it for repeated getResult calls in one callback.
juce::File androidChooserInput(const juce::FileChooser& chooser)
{
    const auto url = chooser.getURLResult();
    if (url.isLocalFile()) return url.getLocalFile();
    if (url.isEmpty()) return {};
    static juce::String previousUrl;
    static juce::File previousFile;
    if (previousUrl == url.toString(false) && previousFile.existsAsFile()) return previousFile;
    const auto directory = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                               .getChildFile("ClassicPlayerImports");
    if (directory.createDirectory().failed()) return {};
    const auto name = juce::File::createLegalFileName(url.getFileName());
    auto destination = directory.getNonexistentChildFile(name.isEmpty() ? "document" : name, {}, false);
    auto input = url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress));
    if (input == nullptr) return {};
    bool copied = false;
    {
        juce::FileOutputStream output(destination);
        if (output.openedOk())
        {
            const auto bytes = output.writeFromInputStream(*input, -1);
            output.flush();
            copied = bytes > 0 && output.getStatus().wasOk()
                     && (input->getTotalLength() < 0 || bytes == input->getTotalLength());
        }
    }
    if (!copied) { destination.deleteFile(); return {}; }
    previousUrl = url.toString(false);
    previousFile = destination;
    return destination;
}
}
#endif

namespace
{
// Resident memory of this process in MiB (0 when the platform has no cheap query).
juce::int64 processResidentMiB()
{
#if JUCE_MAC
    mach_task_basic_info_data_t info {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t) &info, &count) == KERN_SUCCESS)
        return (juce::int64) (info.resident_size / (1024 * 1024));
#elif JUCE_WINDOWS
    PROCESS_MEMORY_COUNTERS counters {};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return (juce::int64) (counters.WorkingSetSize / (1024 * 1024));
#elif JUCE_LINUX || JUCE_ANDROID
    juce::int64 pages = 0, resident = 0;
    const auto fields = juce::StringArray::fromTokens(juce::File("/proc/self/statm").loadFileAsString(), " ", "");
    if (fields.size() > 1) { pages = fields[0].getLargeIntValue(); resident = fields[1].getLargeIntValue(); }
    juce::ignoreUnused(pages);
    return resident * 4096 / (1024 * 1024);
#endif
    return 0;
}

void setButtonTextIfChanged(juce::TextButton& button, const juce::String& value)
{
    if (button.getButtonText() != value)
        button.setButtonText(value);
}

void setButtonColourIfChanged(juce::TextButton& button, int colourId, juce::Colour value)
{
    if (button.findColour(colourId) != value)
        button.setColour(colourId, value);
}

struct UiPalette
{
    juce::uint32 background, panel, panelLight, line, accent, highlight, text, mutedText;
};

static constexpr std::array<UiPalette, 5> uiPalettes {{
    { 0xff0f1114, 0xff171a1f, 0xff1f242b, 0xff2b3239, 0xfff5a524, 0xff4cc9f0, 0xffe8ecf1, 0xff8b95a1 },
    { 0xff091018, 0xff151f28, 0xff202c35, 0xff33414c, 0xff13b8ad, 0xffffd84a, 0xffedf4f7, 0xff9eabb5 },
    { 0xff050608, 0xff101216, 0xff1c2025, 0xff565e66, 0xffbec5cc, 0xfff3f5f6, 0xfff6f7f8, 0xffb1b7bd },
    { 0xff22040b, 0xff3b0912, 0xff60101e, 0xff8d7f82, 0xffd51b38, 0xffbec3c8, 0xfffaf7f8, 0xffc9bfc2 },
    { 0xff0d1027, 0xff151a35, 0xff202747, 0xff5d5b88, 0xff6549cf, 0xfff5f2ff, 0xfffbfaff, 0xffc8c4df }
}};
int activeUiPalette = 0;
juce::uint32 background = uiPalettes[0].background;
juce::uint32 panel = uiPalettes[0].panel;
juce::uint32 panelLight = uiPalettes[0].panelLight;
juce::uint32 paletteLine = uiPalettes[0].line;
juce::uint32 teal = uiPalettes[0].accent;
// "On" states (active buttons, tabs, fader fills, level bars) stay amber in every theme.
static constexpr juce::uint32 onAccent = 0xfff5a524;
juce::uint32 yellow = uiPalettes[0].highlight;
juce::uint32 text = uiPalettes[0].text;
juce::uint32 mutedText = uiPalettes[0].mutedText;

// Concept D look (flat fills, 1 px outlines, no textures/gradients) for every theme.
static const bool flatUi = true;

// Shared visual vocabulary: colour comes exclusively from the selected theme.
void paintControlCard(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    if (bounds.isEmpty()) return;
    if (flatUi)
    {
        g.setColour(juce::Colour(panel));
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(juce::Colour(paletteLine));
        g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 1.0f);
        return;
    }
    g.setGradientFill(juce::ColourGradient(juce::Colour(panelLight).withAlpha(0.45f), bounds.getX(), bounds.getY(),
                                           juce::Colour(background).withAlpha(0.35f), bounds.getX(), bounds.getBottom(), false));
    g.fillRoundedRectangle(bounds, 9.0f);
    g.setColour(juce::Colour(teal).withAlpha(0.42f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 9.0f, 1.0f);
}

void paintHeaderRibbon(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    if (flatUi) return; // concept D: no decorative waves
    // Cache the decorative lines; repainting meters never rebuilds these paths.
    static juce::Image artwork;
    static juce::uint32 artworkAccent = 0;
    if (!artwork.isValid() || artworkAccent != teal)
    {
        artworkAccent = teal;
        artwork = juce::Image(juce::Image::ARGB, 480, 80, true);
        juce::Graphics ink(artwork);
        for (int line = 0; line < 14; ++line)
        {
            juce::Path wave;
            for (int x = 0; x <= 480; x += 4)
            {
                const float phase = x / 480.0f;
                const float y = 38.0f + std::sin(phase * juce::MathConstants<float>::twoPi + line * 0.08f)
                    * (13.0f + line * 0.65f);
                if (x == 0) wave.startNewSubPath((float)x, y); else wave.lineTo((float)x, y);
            }
            ink.setColour(juce::Colour(teal).withAlpha(0.12f + line * 0.018f));
            ink.strokePath(wave, juce::PathStrokeType(0.8f));
        }
    }
    g.drawImage(artwork, bounds, juce::RectanglePlacement::stretchToFit);
}

void paintBrushedSteel(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    const bool dark = activeUiPalette == 6;
    juce::ColourGradient finish(juce::Colour(dark ? 0xff292e34 : 0xffa1a7ae), bounds.getX(), bounds.getY(),
                               juce::Colour(dark ? 0xff2b3036 : 0xffa4aab2), bounds.getRight(), bounds.getY(), false);
    finish.addColour(0.25, juce::Colour(dark ? 0xff414850 : 0xffdce0e4));
    finish.addColour(0.53, juce::Colour(dark ? 0xff20252a : 0xffb3bac1));
    finish.addColour(0.72, juce::Colour(dark ? 0xff555d65 : 0xffedf0f2));
    g.setGradientFill(finish); g.fillRect(bounds);
    static const auto grain = []
    {
        juce::Image image(juce::Image::ARGB, 512, 128, true);
        juce::Graphics texture(image);
        juce::Random random(1573);
        for (int row = 0; row < 128; ++row)
            for (int x = 0; x < 512;)
            {
                const auto width = 8 + random.nextInt(48);
                texture.setColour((random.nextBool() ? juce::Colours::white : juce::Colours::black)
                    .withAlpha(0.025f + random.nextFloat() * 0.035f));
                texture.fillRect(x, row, width, 1); x += width;
            }
        return image;
    }();
    g.setTiledImageFill(grain, 0, 0, dark ? 0.65f : 1.0f); g.fillRect(bounds);
}

void setUiPalette(int index)
{
    activeUiPalette = juce::jlimit(0, (int) uiPalettes.size() - 1, index);
    const auto& palette = uiPalettes[(size_t) activeUiPalette];
    background = palette.background;
    panel = palette.panel;
    panelLight = palette.panelLight;
    paletteLine = palette.line;
    teal = palette.accent;
    yellow = palette.highlight;
    text = palette.text;
    mutedText = palette.mutedText;
}

juce::Colour brandTextColour()
{
    return juce::Colour(activeUiPalette == 3 || activeUiPalette == 4 ? text : teal);
}

juce::Colour layerAccentColour(int layer)
{
    static const std::array<juce::Colour, 8> colours {
        juce::Colour(0xff138cff), juce::Colour(0xffd94cff),
        juce::Colour(0xff18d6a4), juce::Colour(0xffff9b42),
        juce::Colour(0xffff4f7b), juce::Colour(0xfff2d13d),
        juce::Colour(0xff27d8ed), juce::Colour(0xff8f72ff)
    };
    return colours[(size_t) juce::jlimit(0, 7, layer)];
}

juce::String layerOutlinePreferenceKey(int layer)
{
    return "layerOutline" + juce::String(layer + 1);
}

void drawCategoryArtwork(juce::Graphics& g, juce::Rectangle<int> bounds,
                         const juce::String& category, juce::Colour accent)
{
    if (bounds.isEmpty()) return;
    const juce::Graphics::ScopedSaveState artworkState(g);
    // Panel dividers use translucent colours. Their drawing opacity must
    // not carry over to the instrument photo.
    g.setOpacity(1.0f);
    static constexpr std::array<const char*, 15> resourceNames {
        "pianoacustico_png", "pianoeletrico_png", "pianodx_jpeg",
        "strings_png", "pad_png", "synth_png", "brass_png", "organ_png",
        "guitar_png", "bass_png", "bells_png", "efeitos_png", "outros_png",
        "pianonord_png", "rhodesstage_jpg"
    };
    static std::array<std::unique_ptr<juce::Image>, resourceNames.size()> images;
    const auto categories = ClassicPlayerAudioProcessor::soundFontCategories();
    auto imageIndex = categories.indexOf(category);
    // Upright shares the acoustic artwork; preserve existing artwork indices
    // for every category following its insertion in the library menu.
    if (category == "Upright Piano") imageIndex = 0;
    else if (imageIndex > 1) --imageIndex;
    if (category == "DX7") imageIndex = 2;
    else if (category == "Nord") imageIndex = 13;
    else if (category == "Classic Rhodes") imageIndex = 14;
    else if (category == "Hammond") imageIndex = 7;
    else if (category == "Moog Analog" || category == "Synth") imageIndex = 5;
    if (juce::isPositiveAndBelow(imageIndex, (int) images.size()))
    {
        auto& image = images[(size_t) imageIndex];
        if (image == nullptr)
        {
            int dataSize = 0;
            const auto* data = ClassicPlayerAssets::getNamedResource(resourceNames[(size_t) imageIndex], dataSize);
            const auto original = data != nullptr
                ? juce::ImageFileFormat::loadFrom(data, (size_t) dataSize) : juce::Image{};
            juce::Image thumbnail;
            if (original.isValid())
            {
                thumbnail = juce::Image(juce::Image::ARGB, 256, 120, true);
                juce::Graphics thumbnailGraphics(thumbnail);
                const auto sourceAspect = (float) original.getWidth() / (float) original.getHeight();
                constexpr auto targetAspect = 256.0f / 120.0f;
                const auto sourceWidth = sourceAspect > targetAspect
                    ? juce::roundToInt((float) original.getHeight() * targetAspect) : original.getWidth();
                const auto sourceHeight = sourceAspect > targetAspect
                    ? original.getHeight() : juce::roundToInt((float) original.getWidth() / targetAspect);
                thumbnailGraphics.drawImage(original, 0, 0, 256, 120,
                    (original.getWidth() - sourceWidth) / 2, (original.getHeight() - sourceHeight) / 2,
                    sourceWidth, sourceHeight);
            }
            image = std::make_unique<juce::Image>(std::move(thumbnail));
        }
        if (image->isValid())
        {
            // Keep the photo inside the frame, including its rounded corners.
            // The image used to reach the frame's outer edge and cover it at
            // the corners, especially on narrow mixer strips.
            {
                juce::Graphics::ScopedSaveState imageState(g);
                juce::Path imageClip;
                imageClip.addRoundedRectangle(bounds.toFloat().reduced(1.0f), 3.0f);
                g.reduceClipRegion(imageClip);
                const auto imageBounds = bounds.reduced(2);
                g.drawImageWithin(*image, imageBounds.getX(), imageBounds.getY(),
                                  imageBounds.getWidth(), imageBounds.getHeight(),
                                  juce::RectanglePlacement::fillDestination);
            }
            g.setColour(accent.withAlpha(0.75f));
            g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 3.0f, 1.0f);
            return;
        }
    }
    auto area = bounds.toFloat();
    const auto centre = area.getCentre();
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff071525), area.getX(), area.getBottom(),
                                           accent.darker(0.45f), area.getRight(), area.getY(), false));
    g.fillRoundedRectangle(area, 3.0f);

    // Soft stage lights give every generated category banner the same visual
    // language as the supplied reference while keeping the asset resolution-independent.
    g.setGradientFill(juce::ColourGradient(accent.withAlpha(0.55f), centre.x, area.getBottom(),
                                           juce::Colours::transparentBlack, centre.x, area.getY(), true));
    g.fillEllipse(area.expanded(area.getWidth() * 0.12f, area.getHeight() * 0.28f));
    g.setColour(accent.withAlpha(0.65f));
    g.drawHorizontalLine(juce::roundToInt(area.getBottom() - 7.0f), area.getX() + 5.0f, area.getRight() - 5.0f);

    const auto key = category.toLowerCase();
    g.setColour(juce::Colours::white.withAlpha(0.9f));
    if (key.contains("dx7"))
    {
        // Six operator blocks and crossing modulation lines identify the FM engine.
        std::array<juce::Point<float>, 6> operators {
            juce::Point<float>(area.getX() + 22.0f, area.getY() + 16.0f),
            juce::Point<float>(centre.x, area.getY() + 12.0f),
            juce::Point<float>(area.getRight() - 22.0f, area.getY() + 16.0f),
            juce::Point<float>(area.getX() + 30.0f, area.getBottom() - 17.0f),
            juce::Point<float>(centre.x, area.getBottom() - 13.0f),
            juce::Point<float>(area.getRight() - 30.0f, area.getBottom() - 17.0f)
        };
        g.setColour(accent.brighter(0.35f).withAlpha(0.9f));
        for (size_t i = 1; i < operators.size(); ++i)
            g.drawLine(operators[i - 1].x, operators[i - 1].y,
                       operators[i].x, operators[i].y, 1.5f);
        g.drawLine(operators[0].x, operators[0].y, operators[4].x, operators[4].y, 1.2f);
        g.drawLine(operators[2].x, operators[2].y, operators[3].x, operators[3].y, 1.2f);
        g.setColour(juce::Colours::white.withAlpha(0.92f));
        for (const auto point : operators)
        {
            g.fillRoundedRectangle(point.x - 6.0f, point.y - 5.0f, 12.0f, 10.0f, 2.0f);
            g.setColour(juce::Colour(0xff14202b));
            g.fillEllipse(point.x - 2.0f, point.y - 2.0f, 4.0f, 4.0f);
            g.setColour(juce::Colours::white.withAlpha(0.92f));
        }
    }
    else if (key.contains("moog") || key.contains("analog"))
    {
        // Three oscillators, a filter sweep and a small keyboard form the analog banner.
        const auto topY = area.getY() + 13.0f;
        for (int oscillator = 0; oscillator < 3; ++oscillator)
        {
            const auto x = area.getX() + 25.0f + static_cast<float>(oscillator) * 25.0f;
            g.drawEllipse(x - 7.0f, topY - 7.0f, 14.0f, 14.0f, 2.0f);
            g.drawLine(x, topY, x + 4.0f, topY - 5.0f, 2.0f);
        }
        auto keyboard = area.reduced(13.0f, 7.0f).removeFromBottom(15.0f);
        g.fillRect(keyboard);
        g.setColour(juce::Colour(0xff101820));
        for (int i = 1; i < 9; ++i)
            g.drawVerticalLine(juce::roundToInt(keyboard.getX() + keyboard.getWidth() * static_cast<float>(i) / 9.0f),
                               keyboard.getY(), keyboard.getBottom());
        g.setColour(accent.brighter(0.35f));
        juce::Path filter;
        filter.startNewSubPath(area.getX() + 15.0f, centre.y + 7.0f);
        filter.cubicTo(centre.x - 8.0f, centre.y + 7.0f, centre.x + 2.0f, centre.y - 9.0f,
                       area.getRight() - 14.0f, centre.y - 9.0f);
        g.strokePath(filter, juce::PathStrokeType(2.2f));
    }
    else if (key.contains("hammond"))
    {
        // Drawbars are the Hammond's strongest visual signature.
        const auto baseY = area.getBottom() - 19.0f;
        for (int i = 0; i < 9; ++i)
        {
            const auto x = area.getX() + 10.0f + static_cast<float>(i) * (area.getWidth() - 20.0f) / 9.0f;
            const auto travel = 13.0f + static_cast<float>((i * 5) % 15);
            g.drawVerticalLine(juce::roundToInt(x), area.getY() + 7.0f, baseY);
            g.fillRoundedRectangle(x - 3.0f, baseY - travel, 6.0f, 9.0f, 1.5f);
        }
        g.setColour(accent.brighter(0.35f));
        g.drawHorizontalLine(juce::roundToInt(area.getBottom() - 10.0f),
                             area.getX() + 8.0f, area.getRight() - 8.0f);
    }
    else if (key.contains("piano") || key.contains("dx"))
    {
        auto keyboard = area.reduced(12.0f, 9.0f).removeFromBottom(17.0f);
        g.fillRect(keyboard);
        g.setColour(juce::Colour(0xff101820));
        for (int i = 1; i < 8; ++i)
            g.drawVerticalLine(juce::roundToInt(keyboard.getX() + keyboard.getWidth() * i / 8.0f),
                               keyboard.getY(), keyboard.getBottom());
        for (int i : { 1, 2, 4, 5, 6 })
            g.fillRect(keyboard.getX() + keyboard.getWidth() * i / 8.0f - 2.0f,
                       keyboard.getY(), 4.0f, keyboard.getHeight() * 0.58f);
        g.setColour(juce::Colours::white.withAlpha(0.9f));
        juce::Path piano;
        piano.startNewSubPath(area.getX() + 18.0f, keyboard.getY());
        piano.lineTo(area.getX() + 26.0f, area.getY() + 11.0f);
        piano.lineTo(area.getRight() - 17.0f, area.getY() + 7.0f);
        piano.lineTo(area.getRight() - 29.0f, keyboard.getY());
        piano.closeSubPath();
        g.fillPath(piano);
    }
    else if (key.contains("string"))
    {
        g.drawEllipse(centre.x - 13.0f, centre.y - 18.0f, 26.0f, 36.0f, 3.0f);
        g.drawLine(centre.x, area.getY() + 5.0f, centre.x, area.getBottom() - 5.0f, 2.0f);
        g.drawLine(centre.x, centre.y - 12.0f, area.getRight() - 18.0f, area.getY() + 8.0f, 2.0f);
    }
    else if (key.contains("organ"))
    {
        const auto baseY = area.getBottom() - 9.0f;
        for (int i = 0; i < 7; ++i)
        {
            const auto x = area.getX() + 16.0f + i * (area.getWidth() - 32.0f) / 7.0f;
            const auto height = 14.0f + static_cast<float>((i * 7) % 19);
            g.fillRoundedRectangle(x, baseY - height, 5.0f, height, 1.0f);
        }
    }
    else if (key.contains("guitar") || key.contains("bass"))
    {
        g.fillEllipse(centre.x - 20.0f, centre.y - 13.0f, 25.0f, 26.0f);
        g.fillEllipse(centre.x - 7.0f, centre.y - 10.0f, 21.0f, 20.0f);
        g.fillRect(centre.x + 7.0f, centre.y - 2.0f, area.getRight() - centre.x - 21.0f, 4.0f);
        g.setColour(juce::Colour(0xff101820));
        g.fillEllipse(centre.x - 3.0f, centre.y - 4.0f, 8.0f, 8.0f);
    }
    else if (key.contains("brass"))
    {
        g.drawLine(area.getX() + 18.0f, centre.y, area.getRight() - 28.0f, centre.y, 6.0f);
        juce::Path bell;
        bell.startNewSubPath(area.getRight() - 31.0f, centre.y - 5.0f);
        bell.lineTo(area.getRight() - 12.0f, centre.y - 15.0f);
        bell.lineTo(area.getRight() - 12.0f, centre.y + 15.0f);
        bell.lineTo(area.getRight() - 31.0f, centre.y + 5.0f);
        bell.closeSubPath();
        g.fillPath(bell);
    }
    else if (key.contains("bell"))
    {
        juce::Path bell;
        bell.addArc(centre.x - 17.0f, centre.y - 18.0f, 34.0f, 36.0f,
                    -juce::MathConstants<float>::pi, 0.0f, true);
        bell.lineTo(centre.x + 21.0f, centre.y + 13.0f);
        bell.lineTo(centre.x - 21.0f, centre.y + 13.0f);
        bell.closeSubPath();
        g.fillPath(bell);
        g.fillEllipse(centre.x - 4.0f, centre.y + 11.0f, 8.0f, 8.0f);
    }
    else if (key.contains("rhodes"))
    {
        drawClassicElectricPiano(g, area.reduced(3), true);
    }
    else
    {
        juce::Path wave;
        wave.startNewSubPath(area.getX() + 10.0f, centre.y);
        for (int x = 10; x <= bounds.getWidth() - 10; x += 3)
        {
            const auto phase = static_cast<float>(x) * 0.22f;
            wave.lineTo(area.getX() + static_cast<float>(x), centre.y + std::sin(phase) * 12.0f);
        }
        g.strokePath(wave, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved));
    }

    g.setColour(accent.withAlpha(0.9f));
    g.drawRoundedRectangle(area.reduced(0.5f), 3.0f, 1.0f);
}

struct UiTranslation
{
    const char* portuguese;
    const char* english;
    const char* spanish;
};

// Portuguese is the source language for UI strings. Keep terminology stable
// across the standalone app and plug-in formats; audio terms such as MIDI,
// REVERB, CUTOFF and PANIC intentionally remain industry-standard labels.
static constexpr UiTranslation uiTranslations[] {
    { "PRESETS ADSR", "ADSR PRESETS", "PRESETS ADSR" },
    { "ESCOLHER PRESET", "CHOOSE PRESET", "ELEGIR PRESET" },
    { "PIANO NATURAL", "NATURAL PIANO", "PIANO NATURAL" },
    { "PIANO SUAVE", "SOFT PIANO", "PIANO SUAVE" },
    { "PLUCK / STACCATO", "PLUCK / STACCATO", "PLUCK / STACCATO" },
    { "ORGAO", "ORGAN", "ORGANO" },
    { "STRINGS / CORDAS", "STRINGS", "CUERDAS" },
    { "PAD AMBIENTE", "AMBIENT PAD", "PAD AMBIENTE" },
    { "SALVAR CONFIG", "SAVE SETTINGS", "GUARDAR CONFIG" },
    { "CARREGAR CONFIG", "LOAD SETTINGS", "CARGAR CONFIG" },
    { "Salvar configuracao ADSR", "Save ADSR settings", "Guardar configuracion ADSR" },
    { "Carregar configuracao ADSR", "Load ADSR settings", "Cargar configuracion ADSR" },
    { "Configuracao ADSR salva", "ADSR settings saved", "Configuracion ADSR guardada" },
    { "Configuracao ADSR carregada", "ADSR settings loaded", "Configuracion ADSR cargada" },
    { "Falha ao salvar configuracao ADSR", "Could not save ADSR settings", "No se pudo guardar la configuracion ADSR" },
    { "Falha ao carregar configuracao ADSR", "Could not load ADSR settings", "No se pudo cargar la configuracion ADSR" },
    { "Arquivo de configuracao ADSR invalido.", "Invalid ADSR settings file.", "Archivo de configuracion ADSR no valido." },
    { "Gráfico do Ciclo ADSR", "ADSR Cycle Graph", "Gráfico del ciclo ADSR" },
    { "Ataque", "Attack", "Ataque" },
    { "Decaimento", "Decay", "Decaimiento" },
    { "Sustentação (Tecla Pressionada)", "Sustain (Key Held)", "Sostenimiento (Tecla presionada)" },
    { "Liberação", "Release", "Liberación" },
    { "Note On", "Note On", "Note On" },
    { "Note Off", "Note Off", "Note Off" },
    { "Tempo", "Time", "Tiempo" },
    { "100%", "100%", "100%" },
    { "Sustain", "Sustain", "Sustain" },
    { "0%", "0%", "0%" },
    { "Attack e Release usam a escala de 0 a 100 da layer; Decay é medido em ms e Sustain em %.",
      "Attack and Release use the layer's 0 to 100 scale; Decay is measured in ms and Sustain in %.",
      "Attack y Release usan la escala de 0 a 100 de la capa; Decay se mide en ms y Sustain en %." },
    { "PRATEADO", "SILVER", "PLATEADO" },
    { "AÇO ESCURO", "DARK STEEL", "ACERO OSCURO" },
    { "ATUALIZACOES", "UPDATES", "ACTUALIZACIONES" },
    { "VERIFICANDO...", "CHECKING...", "COMPROBANDO..." },
    { "ATUALIZACAO DISPONIVEL", "UPDATE AVAILABLE", "ACTUALIZACIÓN DISPONIBLE" },
    { "BAIXAR ATUALIZACAO", "DOWNLOAD UPDATE", "DESCARGAR ACTUALIZACIÓN" },
    { "MAIS TARDE", "LATER", "MÁS TARDE" },
    { "NOTAS DA VERSAO", "RELEASE NOTES", "NOTAS DE LA VERSIÓN" },
    { "Sua versão está atualizada.", "Your version is up to date.", "Tu versión está actualizada." },
    { "Não foi possível verificar as atualizações. Tente novamente mais tarde.", "Could not check for updates. Try again later.", "No se pudieron comprobar las actualizaciones. Inténtalo más tarde." },
    { "Carga do processamento de áudio do Classic Player. 100% indica que o tempo disponível para o buffer foi consumido.", "Classic Player audio processing load. 100% means the available buffer time was used.", "Carga de procesamiento de audio de Classic Player. 100% indica que se utilizó todo el tiempo disponible del búfer." },
    { "CONFIGURACOES", "SETTINGS", "CONFIGURACIÓN" },
    { "SONS QUE INSPIRAM", "SOUNDS THAT INSPIRE", "SONIDOS QUE INSPIRAN" },
    { "NOVO", "NEW", "NUEVO" }, { "SALVAR", "SAVE", "GUARDAR" },
    { "EXPORTAR", "EXPORT", "EXPORTAR" }, { "EXCLUIR", "DELETE", "ELIMINAR" },
    { "IMPORTAR", "IMPORT", "IMPORTAR" }, { "EDITAR", "EDIT", "EDITAR" },
    { "VOLTAR", "BACK", "VOLVER" }, { "ANTERIOR", "PREVIOUS", "ANTERIOR" },
    { "PROXIMO  >", "NEXT  >", "SIGUIENTE  >" },
    { "MISTO", "MIXED", "MIXTO" }, { "SUSTENIDO", "SHARP", "SOSTENIDO" },
    { "BEMOL", "FLAT", "BEMOL" },
    { "COR ACORDE", "CHORD COLOR", "COLOR DEL ACORDE" },
    { "COR TECLAS", "KEY COLOR", "COLOR DE TECLAS" },
    { "PADRÃO", "CLASSIC", "CLÁSICO" },
    { "PRETO", "BLACK", "NEGRO" },
    { "VERMELHO", "RED", "ROJO" },
    { "AZUL ROXO", "PURPLE BLUE", "AZUL VIOLETA" },
    { "BRANCO AZUL", "WHITE BLUE", "BLANCO AZUL" },
    { "TEMA", "THEME", "TEMA" },
    { "COR DO CONTORNO", "LAYER OUTLINE", "CONTORNO DE CAPA" },
    { "Automática", "Automatic", "Automático" },
    { "Vermelho", "Red", "Rojo" }, { "Laranja", "Orange", "Naranja" },
    { "Amarelo", "Yellow", "Amarillo" }, { "Verde", "Green", "Verde" },
    { "Ciano", "Cyan", "Cian" }, { "Azul", "Blue", "Azul" },
    { "Roxo", "Purple", "Morado" }, { "Rosa", "Pink", "Rosa" },
    { "Branco", "White", "Blanco" }, { "Cinza", "Gray", "Gris" },
    { "Escolher outra cor...", "Choose another color...", "Elegir otro color..." },
    { "Tema de cores do aplicativo", "Application color theme", "Tema de color de la aplicación" },
    { "OCULTAR TECLADO", "HIDE KEYBOARD", "OCULTAR TECLADO" },
    { "MOSTRAR TECLADO", "SHOW KEYBOARD", "MOSTRAR TECLADO" },
    { "GRAVAR WAV+MIDI", "RECORD WAV+MIDI", "GRABAR WAV+MIDI" },
    { "PARAR", "STOP", "DETENER" }, { "PANIC", "PANIC", "PANIC" },
    { "MASTER", "MASTER", "MASTER" }, { "VOLUME", "VOLUME", "VOLUMEN" },
    { "LIM", "LIM", "LIM" }, { "EQ", "EQ", "EQ" },
    { "NOVO PROGRAMA", "NEW PERFORMANCE", "NUEVA PERFORMANCE" },
    { "LIVE SET", "LIVE SET", "LIVE SET" },
    { "EDITAR LIVE SET", "EDIT LIVE SET", "EDITAR LIVE SET" },
    { "CONCLUIR EDICAO", "DONE EDITING", "FINALIZAR EDICIÓN" },
    { "BANCO", "BANK", "BANCO" },
    { "Banco:", "Bank:", "Banco:" },
    { "Piano Acustico", "Acoustic Piano", "Piano Acústico" },
    { "Upright Piano", "Upright Piano", "Piano vertical" },
    { "Piano Eletrico", "Electric Piano", "Piano Eléctrico" },
    { "Piano DX", "DX Piano", "Piano DX" },
    { "Strings", "Strings", "Cuerdas" },
    { "Synth", "Synth", "Sintetizador" },
    { "Brass", "Brass", "Metales" },
    { "Organ", "Organ", "Órgano" },
    { "Guitar", "Guitar", "Guitarra" },
    { "Bass", "Bass", "Bajo" },
    { "Bells", "Bells", "Campanas" },
    { "Efeitos", "Effects", "Efectos" },
    { "Outros", "Other", "Otros" },
    { "LAYER SF2", "SF2 LAYER", "CAPA SF2" },
    { "Layer SF2", "SF2 Layer", "Capa SF2" },
    { "Layer SF2 (.sf2)", "SF2 Layer (.sf2)", "Capa SF2 (.sf2)" },
    { "Layer Nord Piano (.npno, .ckp)", "Nord Piano Layer (.npno, .ckp)", "Capa Nord Piano (.npno, .ckp)" },
    { "Layer Nord NSMP (.nsmp, .nsmp3, .nsmp4, .cks)", "Nord NSMP Layer (.nsmp, .nsmp3, .nsmp4, .cks)", "Capa Nord NSMP (.nsmp, .nsmp3, .nsmp4, .cks)" },
    { "Layer DX7 (.syx)", "DX7 Layer (.syx)", "Capa DX7 (.syx)" },
    { "Classic Keys Analog", "Classic Keys Analog", "Classic Keys Analog" },
    { "Layer Drum Pads (8)", "Drum Pads Layer (8)", "Capa Drum Pads (8)" },
    { "Hammond", "Hammond", "Hammond" },
    { "Pad Continuo (12)", "Continuous Pads (12)", "Pads Continuos (12)" },
    { "EDITAR LAYER", "EDIT LAYER", "EDITAR CAPA" },
    { "Excluir layer", "Delete layer", "Eliminar capa" },
    { "EDITAR REVERB", "EDIT REVERB", "EDITAR REVERB" },
    { "EDITAR COMP", "EDIT COMP", "EDITAR COMP" },
    { "EDITAR CHORUS", "EDIT CHORUS", "EDITAR CHORUS" },
    { "EDITAR EQ", "EDIT EQ", "EDITAR EQ" },
    { "EDITAR EQ / FILTROS", "EDIT EQ / FILTERS", "EDITAR EQ / FILTROS" },
    { "CATEGORIA", "CATEGORY", "CATEGORÍA" },
    { "BIBLIOTECA SF2", "SF2 LIBRARY", "BIBLIOTECA SF2" },
    { "PRESET", "PRESET", "PRESET" }, { "MODO", "MODE", "MODO" },
    { "SUSTAIN", "SUSTAIN", "SUSTAIN" }, { "CANAL MIDI", "MIDI CHANNEL", "CANAL MIDI" },
    { "ENTRADA MIDI", "MIDI INPUT", "ENTRADA MIDI" },
    { "OITAVA", "OCTAVE", "OCTAVA" }, { "FAIXA DE NOTAS", "NOTE RANGE", "RANGO DE NOTAS" },
    { "VELOCIDADE", "VELOCITY", "VELOCIDAD" },
    { "TODOS OS CONTROLADORES", "ALL CONTROLLERS", "TODOS LOS CONTROLADORES" },
    { "CONTROLADOR MIDI", "MIDI CONTROLLER", "CONTROLADOR MIDI" },
    { "POLI", "POLY", "POLI" }, { "MONO / LEGATO", "MONO / LEGATO", "MONO / LEGATO" },
    { "MONO LEGATO", "MONO LEGATO", "MONO LEGATO" },
    { "PORTAMENTO", "PORTAMENTO", "PORTAMENTO" },
    { "SUSTAIN ON", "SUSTAIN ON", "SUSTAIN ON" },
    { "SUSTAIN OFF", "SUSTAIN OFF", "SUSTAIN OFF" },
    { "MIDI OMNI", "MIDI OMNI", "MIDI OMNI" },
    { "VEL LINEAR", "LINEAR VEL", "VEL LINEAL" },
    { "VEL SOFT", "SOFT VEL", "VEL SUAVE" },
    { "VEL HARD", "HARD VEL", "VEL FUERTE" },
    { "ESCOLHA O SF2", "CHOOSE AN SF2", "ELIGE UN SF2" },
    { "CATEGORIA VAZIA", "EMPTY CATEGORY", "CATEGORÍA VACÍA" },
    { "BIBLIOTECA DX7 VAZIA", "EMPTY DX7 LIBRARY", "BIBLIOTECA DX7 VACÍA" },
    { "SELECIONE O TIMBRE DX7", "SELECT A DX7 PATCH", "SELECCIONA UN TIMBRE DX7" },
    { "VST INSTALADO", "INSTALLED VST", "VST INSTALADO" },
    { "IMPORTAR SF2", "IMPORT SF2", "IMPORTAR SF2" },
    { "EXCLUIR SF2", "DELETE SF2", "ELIMINAR SF2" },
    { "CARREGAR VST", "LOAD VST", "CARGAR VST" },
    { "ABRIR EDITOR", "OPEN EDITOR", "ABRIR EDITOR" },
    { "IMPORTAR DX7", "IMPORT DX7", "IMPORTAR DX7" },
    { "EXCLUIR DX7", "DELETE DX7", "ELIMINAR DX7" },
    { "BANCO DX7", "DX7 BANK", "BANCO DX7" },
    { "TIMBRE DX7", "DX7 PATCH", "TIMBRE DX7" },
    { "SEM SOUNDFONT", "NO SOUNDFONT", "SIN SOUNDFONT" },
    { "PAD CONTINUO", "CONTINUOUS PADS", "PADS CONTINUOS" },
    { "PADS CONTINUOS", "CONTINUOUS PADS", "PADS CONTINUOS" },
    { "DRUM PADS", "DRUM PADS", "DRUM PADS" },
    { "PAD", "PAD", "PAD" }, { "LOAD", "LOAD", "CARGAR" },
    { "LEARN", "LEARN", "APRENDER" }, { "LEARN CC", "LEARN CC", "APRENDER CC" },
    { "LEARN VOLUME", "LEARN VOLUME", "APRENDER VOLUMEN" },
    { "LEARN MUTE", "LEARN MUTE", "APRENDER MUTE" },
    { "LEARN STOP", "LEARN STOP", "APRENDER STOP" },
    { "LEARN M", "LEARN MUTE", "APRENDER MUTE" },
    { "VOLUME: MOVA O CC", "VOLUME: MOVE A CC", "VOLUMEN: MUEVE UN CC" },
    { "MUTE: MOVA O CC", "MUTE: MOVE A CC", "MUTE: MUEVE UN CC" },
    { "STOP: MOVA O CC", "STOP: MOVE A CC", "STOP: MUEVE UN CC" },
    { "MOVA O CC", "MOVE A CC", "MUEVE UN CC" },
    { "MOVA UM CC", "MOVE A CC", "MUEVE UN CC" },
    { "MOVE CC", "MOVE CC", "MUEVE UN CC" },
    { "AGUARDANDO...", "WAITING...", "ESPERANDO..." },
    { "RESET", "RESET", "RESTABLECER" }, { "RESET CC", "RESET CC", "RESTABLECER CC" },
    { "MUTE", "MUTE", "MUTE" }, { "COMP", "COMP", "COMP" },
    { "REVERB", "REVERB", "REVERB" }, { "CHORUS", "CHORUS", "CHORUS" },
    { "ATTACK", "ATTACK", "ATTACK" }, { "RELEASE", "RELEASE", "RELEASE" },
    { "ROTEAMENTO DA LAYER", "LAYER ROUTING", "RUTEO DE CAPA" },
    { "MODULATION DO TECLADO: ON", "KEYBOARD MODULATION: ON", "MODULACIÓN DEL TECLADO: ON" },
    { "MODULATION DO TECLADO: OFF", "KEYBOARD MODULATION: OFF", "MODULACIÓN DEL TECLADO: OFF" },
    { "EXPORTAR PRESET", "EXPORT PRESET", "EXPORTAR PRESET" },
    { "IMPORTAR PRESET", "IMPORT PRESET", "IMPORTAR PRESET" },
    { "Pan da layer - duplo clique: centro", "Layer pan - double click: centre", "Pan de la capa - doble clic: centro" },
    { "Master", "Master", "Master" },
    { "Dispositivo: menos de 2 canais", "Device: fewer than 2 channels", "Dispositivo: menos de 2 canales" },
    { "Ative buses no host", "Enable host buses", "Active buses en el host" },
    { "Saída única: o dispositivo de áudio tem só um par", "Single output: the audio device has only one pair", "Salida única: el dispositivo de audio solo tiene un par" },
    { "Saída única: ative buses extras no host", "Single output: enable extra buses in the host", "Salida única: active buses adicionales en el host" },
    { "Saída", "Output", "Salida" },
    { "Saída da layer", "Layer output", "Salida de la capa" },
    { "Sem saída extra ativa; usando a principal", "No extra output active; using main", "Sin salida adicional activa; usando principal" },
    { "Sem timbres na categoria atual ou tipo sem lista de timbres", "This type has no sound list", "Este tipo no tiene lista de sonidos" },
    { "Timbre anterior - botão direito: MIDI Learn", "Previous sound - right click: MIDI Learn", "Sonido anterior - clic derecho: MIDI Learn" },
    { "Próximo timbre - botão direito: MIDI Learn", "Next sound - right click: MIDI Learn", "Sonido siguiente - clic derecho: MIDI Learn" },
    { "Clássico", "Classic", "Clásico" },
    { "Brilhante", "Bright", "Brillante" },
    { "Suave", "Soft", "Suave" },
    { "Estúdio", "Studio", "Estudio" },
    { "Personalizado", "Custom", "Personalizado" },
    { "TIMBRE", "TIMBRE", "TIMBRE" },
    { "BARK", "BARK", "BARK" },
    { "Suitcase", "Suitcase", "Suitcase" },
    { "Vari-Pan", "Vari-Pan", "Vari-Pan" },
    { "Controles", "Controls", "Controles" },
    { "MAIN", "MAIN", "PRINCIPAL" },
    { "VOICING", "VOICING", "VOICING" },
    { "VELOCITY", "VELOCITY", "VELOCIDAD" },
    { "Preamp Ligado", "Preamp On", "Preamp Activado" },
    { "Vari-Pan Ligado", "Vari-Pan On", "Vari-Pan Activado" },
    { "Comp Ligado", "Comp On", "Comp Activado" },
    { "Chorus Ligado", "Chorus On", "Chorus Activado" },
    { "Phaser Ligado", "Phaser On", "Phaser Activado" },
    { "Delay Ligado", "Delay On", "Delay Activado" },
    { "Vari-Pan Onda", "Vari-Pan Wave", "Vari-Pan Onda" },
    { "Vari-Pan Suavizar", "Vari-Pan Smooth", "Vari-Pan Suavizar" },
    { "Modelo", "Model", "Modelo" },
    { "Condensador", "Condenser", "Condensador" },
    { "Dinâmico", "Dynamic", "Dinámico" },
    { "VARI-PAN RATE", "VARI-PAN RATE", "VARI-PAN RATE" },
    { "VARI-PAN DEPTH", "VARI-PAN DEPTH", "VARI-PAN DEPTH" },
    { "PIANO ELÉTRICO - TIMBRE - BARK - VARI-PAN", "ELECTRIC PIANO - TIMBRE - BARK - VARI-PAN", "PIANO ELÉCTRICO - TIMBRE - BARK - VARI-PAN" },
    { "Botão direito: MIDI Learn", "Right click: MIDI Learn", "Clic derecho: MIDI Learn" },
    { "Remover MIDI Learn", "Remove MIDI Learn", "Eliminar MIDI Learn" },
    { "Exportar Preset", "Export Preset", "Exportar Preset" },
    { "ESCOLHA UM PRESET", "CHOOSE A PRESET", "ELIGE UN PRESET" },
    { "Exporta um arquivo .ckprogram que pode ser importado em outro Classic Player.",
      "Exports a .ckprogram file that can be imported into another Classic Player.",
      "Exporta un archivo .ckprogram que se puede importar en otro Classic Player." },
    { "GRAVANDO 00:00", "RECORDING 00:00", "GRABANDO 00:00" },
    { "WAV + MIDI: Area de Trabalho", "WAV + MIDI: Desktop", "WAV + MIDI: Escritorio" },
    { "WAV + MIDI salvos na Area de Trabalho", "WAV + MIDI saved to Desktop", "WAV + MIDI guardados en el Escritorio" },
    { "LICENCA CLASSIC PLAYER", "CLASSIC PLAYER LICENSE", "LICENCIA CLASSIC PLAYER" },
    { "Entre com o e-mail e a senha da sua conta para liberar este computador.",
      "Sign in with your account email and password to activate this computer.",
      "Inicia sesión con el correo y la contraseña de tu cuenta para activar este equipo." },
    { "ENTRAR E ATIVAR", "SIGN IN & ACTIVATE", "INICIAR SESIÓN Y ACTIVAR" },
    { "IDIOMA / LANGUAGE / IDIOMA", "LANGUAGE / IDIOMA", "IDIOMA / LANGUAGE" },
    { "APLICAR", "APPLY", "APLICAR" }, { "CANCELAR", "CANCEL", "CANCELAR" },
    { "FECHAR", "CLOSE", "CERRAR" }, { "SUBSTITUIR", "REPLACE", "REEMPLAZAR" },
    { "Salvar", "Save", "Guardar" }, { "Importar", "Import", "Importar" },
    { "Selecionar", "Select", "Seleccionar" },
    { "CANCELAR MIDI LEARN DO VOLUME MASTER", "CANCEL MASTER VOLUME MIDI LEARN", "CANCELAR MIDI LEARN DEL VOLUMEN MASTER" },
    { "MIDI LEARN DO VOLUME MASTER", "MASTER VOLUME MIDI LEARN", "MIDI LEARN DEL VOLUMEN MASTER" },
    { "Equalizador master", "Master equalizer", "Ecualizador master" },
    { "Audio / MIDI", "Audio / MIDI", "Audio / MIDI" },
    { "Clique para atribuir uma programação salva", "Click to assign a saved performance", "Haz clic para asignar una performance guardada" },
    { "Posição vazia", "Empty slot", "Posición vacía" },
    { "Mova agora um controle MIDI CC", "Move a MIDI CC control now", "Mueve ahora un control MIDI CC" },
    { "Clique e mova um controle MIDI para carregar esta performance", "Click and move a MIDI control to load this performance", "Haz clic y mueve un control MIDI para cargar esta performance" },
    { "Clique para reaprender.", "Click to learn again.", "Haz clic para volver a aprender." },
    { "Clique para reaprender.", "Click to learn again.", "Haz clic para volver a aprender." },
    { "Escolha um SoundFont", "Choose a SoundFont", "Elige un SoundFont" },
    { "HAMMOND", "HAMMOND", "HAMMOND" },
    { "CLASSIC KEYS ANALOG", "CLASSIC KEYS ANALOG", "CLASSIC KEYS ANALOG" },
    { "TODOS OS CONTROLADORES", "ALL CONTROLLERS", "TODOS LOS CONTROLADORES" },
    { "PADS CONTINUOS", "CONTINUOUS PADS", "PADS CONTINUOS" },
    { "SUSTAIN ON", "SUSTAIN ON", "SUSTAIN ON" },
    { "AUDIO / MIDI", "AUDIO / MIDI", "AUDIO / MIDI" },
    { "MIDI OMNI", "MIDI OMNI", "MIDI OMNI" },
    { "EXPORTADO:", "EXPORTED:", "EXPORTADO:" },
    { "Carregando...", "Loading...", "Cargando..." },
    { "Carregando instrumento...", "Loading instrument...", "Cargando instrumento..." },
    { "Importando DX7...", "Importing DX7...", "Importando DX7..." },
    { "COMPLETO", "DONE", "COMPLETADO" },
    { "Gravar simultaneamente a saída em WAV e a performance em MIDI",
      "Record the audio output to WAV and the performance to MIDI at the same time",
      "Graba simultáneamente la salida de audio en WAV y la performance en MIDI" },
    { "Configurar dispositivo de audio, taxa de amostragem, buffer e MIDI",
      "Configure the audio device, sample rate, buffer and MIDI",
      "Configura el dispositivo de audio, la frecuencia de muestreo, el búfer y MIDI" },
    { "Ativa ou desativa a modulação recebida pelo teclado",
      "Enable or disable keyboard modulation",
      "Activar o desactivar la modulación recibida del teclado" },
    { "Ativa ou desativa a modulação recebida pelo teclado nesta layer",
      "Enable or disable keyboard modulation for this layer",
      "Activar o desactivar la modulación del teclado en esta capa" },
    { "Mostrar ou ocultar o teclado virtual para liberar espaço para as layers",
      "Show or hide the virtual keyboard to make room for layers",
      "Mostrar u ocultar el teclado virtual para dejar espacio a las capas" },
    { "Formato dos acidentes exibidos no visor de acordes",
      "Accidental style shown in the chord display",
      "Formato de las alteraciones mostrado en el visor de acordes" },
    { "Selecione uma performance para carregá-la imediatamente; digite um nome para salvar uma nova",
      "Select a performance to load it, or type a name to save a new one",
      "Selecciona una performance para cargarla o escribe un nombre para guardar una nueva" },
    { "Criar uma programação vazia do zero", "Create a blank performance", "Crear una performance vacía desde cero" },
    { "Salvar esta performance na biblioteca interna do Classic Player", "Save this performance in the Classic Player library", "Guardar esta performance en la biblioteca de Classic Player" },
    { "Exportar uma cópia portátil da performance para outro computador", "Export a portable copy of this performance for another computer", "Exportar una copia portátil de esta performance para otro equipo" },
    { "Importar uma performance portátil para a biblioteca deste computador e abri-la", "Import a portable performance into this computer's library and open it", "Importar una performance portátil a la biblioteca de este equipo y abrirla" },
    { "Envia All Notes Off/All Sound Off e solta qualquer nota presa", "Sends All Notes Off/All Sound Off and releases any stuck notes", "Envía All Notes Off/All Sound Off y libera cualquier nota atascada" },
    { "Aprender um MIDI CC para acionar o Panic", "Learn a MIDI CC to trigger Panic", "Aprender un MIDI CC para activar Panic" },
    { "Mova um controle MIDI CC; clique novamente para cancelar ou use o botão direito para excluir o mapeamento.",
      "Move a MIDI CC control; click again to cancel or right-click to delete the mapping.",
      "Mueve un control MIDI CC; haz clic de nuevo para cancelar o clic derecho para eliminar el mapeo." },
    { "Apagar todos os endereçamentos MIDI Learn desta layer", "Clear all MIDI Learn mappings for this layer", "Borrar todos los mapeos MIDI Learn de esta capa" },
    { "Excluir o SF2 selecionado da biblioteca", "Delete the selected SF2 from the library", "Eliminar el SF2 seleccionado de la biblioteca" },
    { "Master forte", "Powerful master", "Master potente" },
    { "Preset exportado", "Preset exported", "Preset exportado" },
    { "O arquivo está corrompido.", "The file is corrupted.", "El archivo está dañado." },
    { "Não foi possível exportar o preset.", "Could not export the preset.", "No se pudo exportar el preset." },
    { "Preset inválido", "Invalid preset", "Preset no válido" },
    { "Falha ao salvar", "Failed to save", "Error al guardar" },
    { "Idioma / Language / Idioma", "Language / Idioma", "Idioma / Language" },
    { "Selecionar idioma / Select language / Seleccionar idioma",
      "Select language / Idioma", "Seleccionar idioma / Language" },
    { "Exportar Preset Classic Player", "Export Classic Player Preset", "Exportar preset de Classic Player" },
    { "Importar SoundFont", "Import SoundFont", "Importar SoundFont" },
    { "Escolha um arquivo DX7 SysEx", "Choose a DX7 SysEx file", "Elige un archivo DX7 SysEx" },
    { "Carregar áudio do pad", "Load pad audio", "Cargar audio del pad" },
    { "Exportar preset da layer", "Export layer preset", "Exportar preset de la capa" },
    { "Importar preset da layer", "Import layer preset", "Importar preset de la capa" },
    { "Escolha um instrumento virtual", "Choose a virtual instrument", "Elige un instrumento virtual" },
    { "Exportar performance Classic Player", "Export Classic Player performance", "Exportar performance de Classic Player" },
    { "Importar performance Classic Player", "Import Classic Player performance", "Importar performance de Classic Player" },
    { "Falha ao exportar", "Export failed", "Error al exportar" },
    { "Falha ao exportar preset", "Failed to export preset", "Error al exportar el preset" },
    { "Falha ao importar preset", "Failed to import preset", "Error al importar el preset" },
    { "Preset da layer exportado", "Layer preset exported", "Preset de la capa exportado" },
    { "Arquivo exportado para:", "File exported to:", "Archivo exportado a:" },
    { "Exportação concluída", "Export complete", "Exportación completada" },
    { "Cópia portátil salva em:", "Portable copy saved to:", "Copia portátil guardada en:" },
    { "Falha ao Exportar Performance", "Failed to Export Performance", "Error al exportar la performance" },
    { "Falha ao importar performance", "Failed to import performance", "Error al importar la performance" },
    { "Falha ao carregar performance", "Failed to load performance", "Error al cargar la performance" },
    { "Falha ao substituir performance", "Failed to replace performance", "Error al reemplazar la performance" },
    { "Preset da layer importado", "Layer preset imported", "Preset de la capa importado" },
    { "Importação concluída", "Import complete", "Importación completada" },
    { "Digite o nome da performance", "Enter the performance name", "Escribe el nombre de la performance" },
    { "O carregamento de VST/AU está disponível apenas no aplicativo standalone.", "VST/AU loading is available only in the standalone app.", "La carga de VST/AU solo está disponible en la aplicación independiente." },
    { "Instrumento externo", "External instrument", "Instrumento externo" },
    { "Falha ao carregar instrumento", "Failed to load instrument", "Error al cargar el instrumento" },
    { "Falha ao carregar DX7", "Failed to load DX7", "Error al cargar DX7" },
    { "Falha ao importar DX7", "Failed to import DX7", "Error al importar DX7" },
    { "Limpar posição", "Clear slot", "Limpiar posición" },
    { "Excluir DX7", "Delete DX7", "Eliminar DX7" },
    { "Excluir SF2", "Delete SF2", "Eliminar SF2" },
    { "Falha ao excluir DX7", "Failed to delete DX7", "Error al eliminar DX7" },
    { "Falha ao Salvar Preset", "Failed to Save Preset", "Error al guardar el preset" },
    { "Falha ao Importar Performance", "Failed to Import Performance", "Error al importar la performance" },
    { "Falha ao Abrir Performance", "Failed to Open Performance", "Error al abrir la performance" },
    { "Live Set não atualizado", "Live Set not updated", "Live Set no actualizado" },
    { "Editor indisponível", "Editor unavailable", "Editor no disponible" },
    { "Drum pad", "Drum pad", "Drum pad" },
    { "Excluir programacao", "Delete performance", "Eliminar performance" },
    { "Carregar programação", "Load performance", "Cargar performance" },
    { "Nova programação", "New performance", "Nueva performance" },
    { "Substituir performance?", "Replace performance?", "¿Reemplazar la performance?" },
    { "Excluir", "Delete", "Eliminar" }, { "Cancelar", "Cancel", "Cancelar" },
    { "Começar uma programação vazia? As alterações não salvas e as layers atuais serão removidas desta sessão. Os arquivos salvos e os bancos do Live Set não serão apagados.",
      "Start a blank performance? Unsaved changes and the current layers will be removed from this session. Saved files and Live Set banks will not be deleted.",
      "¿Empezar una performance vacía? Los cambios sin guardar y las capas actuales se quitarán de esta sesión. Los archivos guardados y los bancos del Live Set no se eliminarán." },
    { "Já existe uma performance com esse nome na biblioteca deste computador. Deseja substituí-la?",
      "A performance with this name already exists in this computer's library. Replace it?",
      "Ya existe una performance con este nombre en la biblioteca de este equipo. ¿Quieres reemplazarla?" },
    { "Selecione uma programação salva na lista.", "Select a saved performance from the list.", "Selecciona una performance guardada de la lista." },
    { "Este instrumento virtual não possui uma janela de edição.",
      "This virtual instrument does not provide an editor window.",
      "Este instrumento virtual no tiene una ventana de edición." },
    { "INICIAL", "INITIAL", "INICIAL" },
    { "HIGH PASS: OFF", "HIGH PASS: OFF", "HIGH PASS: OFF" },
    { "LOW PASS: OFF", "LOW PASS: OFF", "LOW PASS: OFF" },
    { "EQ DA LAYER", "LAYER EQ", "EQ DE LA CAPA" },
    { "LOW FREQ Hz", "LOW FREQ Hz", "FREC. BAJA Hz" },
    { "LOW GAIN dB", "LOW GAIN dB", "GANANCIA BAJA dB" },
    { "LOW Q", "LOW Q", "Q BAJA" },
    { "MID FREQ Hz", "MID FREQ Hz", "FREC. MEDIA Hz" },
    { "MID GAIN dB", "MID GAIN dB", "GANANCIA MEDIA dB" },
    { "MID Q", "MID Q", "Q MEDIA" },
    { "HIGH FREQ Hz", "HIGH FREQ Hz", "FREC. ALTA Hz" },
    { "HIGH GAIN dB", "HIGH GAIN dB", "GANANCIA ALTA dB" },
    { "HIGH Q", "HIGH Q", "Q ALTA" },
    { "LOW CUT Hz", "LOW CUT Hz", "CORTE BAJO Hz" },
    { "HIGH CUT Hz", "HIGH CUT Hz", "CORTE ALTO Hz" },
    { "EQ LOW dB", "EQ LOW dB", "EQ BAJO dB" },
    { "EQ MID dB", "EQ MID dB", "EQ MEDIO dB" },
    { "EQ HIGH dB", "EQ HIGH dB", "EQ ALTO dB" },
    { "THRESHOLD dB", "THRESHOLD dB", "UMBRAL dB" },
    { "MAKEUP dB", "MAKEUP dB", "GANANCIA COMP. dB" },
    { "TAMANHO", "SIZE", "TAMAÑO" }, { "TEMPO", "SIZE", "TAMAÑO" },
    { "DIFUSAO", "DAMPING", "DIFUSIÓN" }, { "LARGURA", "WIDTH", "ANCHO" },
    { "Piano Intimo", "Intimate Piano", "Piano Íntimo" },
    { "Sala Clara", "Bright Room", "Sala Brillante" },
    { "Worship Hall", "Worship Hall", "Sala Worship" },
    { "Ambient Grande", "Large Ambient", "Ambiente Amplio" },
    { "Piano Natural", "Natural Piano", "Piano Natural" },
    { "Piano Presenca", "Piano Presence", "Presencia de Piano" },
    { "Worship Suave", "Soft Worship", "Worship Suave" },
    { "Worship Sustentado", "Sustained Worship", "Worship Sostenido" },
    { "INPUT dB", "INPUT dB", "ENTRADA dB" },
    { "OUTPUT dB", "OUTPUT dB", "SALIDA dB" },
    { "Equalizador parametrico de tres bandas: frequencia e ganho independentes.",
      "Three-band parametric equalizer: independent frequency and gain controls.",
      "Ecualizador paramétrico de tres bandas: frecuencia y ganancia independientes." },
    { "REVERB DA LAYER", "LAYER REVERB", "REVERB DE LA CAPA" },
    { "O knob REVERB controla a quantidade. Ajuste o carater da sala abaixo.",
      "The REVERB knob controls the amount. Adjust the room character below.",
      "El knob REVERB controla la cantidad. Ajusta el carácter de la sala abajo." },
    { "COMPRESSOR DA LAYER", "LAYER COMPRESSOR", "COMPRESOR DE LA CAPA" },
    { "O knob COMP controla a mistura. Ajuste a dinamica abaixo.",
      "The COMP knob controls the mix. Adjust the dynamics below.",
      "El knob COMP controla la mezcla. Ajusta la dinámica abajo." },
    { "CHORUS DA LAYER DX7", "DX7 LAYER CHORUS", "CHORUS DE LA CAPA DX7" },
    { "Ajuste o chorus em tempo real.", "Adjust chorus in real time.", "Ajusta el chorus en tiempo real." },
    { "Ajuste os controles desta layer sem expandir o canal.",
      "Adjust this layer's controls without expanding the channel.",
      "Ajusta los controles de esta capa sin expandir el canal." },
    { "Protecao da saida master. OUTPUT define o teto em dBFS.",
      "Protects the master output. OUTPUT sets the ceiling in dBFS.",
      "Protege la salida master. OUTPUT define el límite en dBFS." },
    { "EQ MASTER", "MASTER EQ", "EQ MASTER" },
    { "EQ de cinco estagios: corte baixo, tres bandas e corte alto.",
      "Five-stage EQ: low cut, three bands and high cut.",
      "EQ de cinco etapas: corte bajo, tres bandas y corte alto." },
    { "LIMITER MASTER", "MASTER LIMITER", "LIMITER MASTER" },
    { "Selecione o preset desta camada.", "Select this layer's preset.", "Selecciona el preset de esta capa." },
    { "Selecione o banco e o timbre desta camada.", "Select this layer's bank and patch.", "Selecciona el banco y el timbre de esta capa." },
    { "Exportar somente a configuração desta layer em um arquivo portátil", "Export only this layer's settings to a portable file", "Exportar solo la configuración de esta capa a un archivo portátil" },
    { "Importar uma configuração sem alterar as outras layers", "Import settings without changing other layers", "Importar una configuración sin cambiar las otras capas" },
    { "Exporta a programação completa para um arquivo portátil.", "Exports the complete performance to a portable file.", "Exporta la performance completa a un archivo portátil." },
    { "Clique novamente para cancelar; clique com o botão direito para excluir o mapeamento.", "Click again to cancel; right-click to delete the mapping.", "Haz clic de nuevo para cancelar; clic derecho para eliminar el mapeo." },
    { "Clique novamente para cancelar; botão direito para excluir o mapeamento do STOP.", "Click again to cancel; right-click to delete the STOP mapping.", "Haz clic de nuevo para cancelar; clic derecho para eliminar el mapeo de STOP." },
    { "Aprender um CC para alternar o mute desta layer", "Learn a CC to toggle this layer's mute", "Aprender un CC para alternar el mute de esta capa" },
    { "Aprender um CC de botão para alternar esta layer entre ativa e muda", "Learn a button CC to toggle this layer on and off", "Aprender un CC de botón para activar o silenciar esta capa" },
    { "Ativar ou silenciar esta layer; o volume do fader permanece salvo", "Enable or mute this layer; the fader volume is preserved", "Activar o silenciar esta capa; el volumen del fader se conserva" },
    { "Mostrar ou ocultar os controles desta layer", "Show or hide this layer's controls", "Mostrar u ocultar los controles de esta capa" },
    { "Excluir esta layer", "Delete this layer", "Eliminar esta capa" },
    { "Arraste o nome para mudar a ordem das layers", "Drag the name to reorder the layers", "Arrastra el nombre para cambiar el orden de las capas" },
    { "Escolher manualmente um instrumento VST3/AU", "Choose a VST3/AU instrument manually", "Elegir manualmente un instrumento VST3/AU" },
    { "Abrir a janela de configuração do instrumento virtual", "Open the virtual instrument settings window", "Abrir la ventana de configuración del instrumento virtual" },
    { "Importar banco ou voz DX7 em formato SysEx (.syx)", "Import a DX7 bank or patch in SysEx (.syx) format", "Importar un banco o timbre DX7 en formato SysEx (.syx)" },
    { "Excluir o banco DX7 selecionado da biblioteca", "Delete the selected DX7 bank from the library", "Eliminar el banco DX7 seleccionado de la biblioteca" },
    { "Excluir o SF2 selecionado da biblioteca", "Delete the selected SF2 from the library", "Eliminar el SF2 seleccionado de la biblioteca" },
    { "Clique para tocar este pad", "Click to play this pad", "Haz clic para tocar este pad" },
    { "Carregar MP3/WAV neste pad", "Load an MP3/WAV into this pad", "Cargar un MP3/WAV en este pad" },
    { "Clique para aprender; clique novamente para cancelar; botão direito para excluir o mapeamento.", "Click to learn; click again to cancel; right-click to delete the mapping.", "Haz clic para aprender; haz clic de nuevo para cancelar; clic derecho para eliminar el mapeo." },
    { "Volume da layer de drum pads", "Drum pads layer volume", "Volumen de la capa Drum Pads" },
    { "Volume individual deste pad", "Individual volume for this pad", "Volumen individual de este pad" },
    { "Ajustar com precisão a intensidade do efeito", "Fine-tune the effect amount", "Ajustar con precisión la intensidad del efecto" },
    { "Ajustar chorus da layer DX7", "Adjust the DX7 layer chorus", "Ajustar el chorus de la capa DX7" },
    { "Abrir o equalizador paramétrico da saída master", "Open the master output parametric equalizer", "Abrir el ecualizador paramétrico de la salida master" },
    { "Abrir limiter da saida master", "Open the master output limiter", "Abrir el limiter de la salida master" },
    { "Aprender CC e canal do volume master. Clique novamente para cancelar; Shift+clique apaga o mapeamento. CC64 reservado ao sustain.",
      "Learn the master volume CC and channel. Click again to cancel; Shift-click clears the mapping. CC64 is reserved for sustain.",
      "Aprender CC y canal del volumen master. Haz clic de nuevo para cancelar; Shift+clic borra el mapeo. CC64 reservado para sustain." },
    { "E-mail", "Email", "Correo electrónico" }, { "Senha", "Password", "Contraseña" },
    { "Informe e-mail e senha.", "Enter your email and password.", "Ingresa tu correo y contraseña." },
    { "Conectando ao servidor de licença...", "Connecting to the license server...", "Conectando con el servidor de licencias..." },
    { "Validando a licença deste computador...", "Validating this computer's license...", "Validando la licencia de este equipo..." },
    { "Não foi possível gravar", "Recording failed", "No se pudo grabar" },
    { "Falha ao carregar SF2", "Failed to load SF2", "Error al cargar SF2" },
    { "Falha ao importar SF2", "Failed to import SF2", "Error al importar SF2" },
    { "Falha ao excluir SF2", "Failed to delete SF2", "Error al eliminar SF2" },
    { "Falha ao excluir programacao", "Failed to delete performance", "Error al eliminar la performance" },
    { "Escolha um SoundFont", "Choose a SoundFont", "Elige un SoundFont" },
    { "Limpar posição", "Clear slot", "Limpiar posición" },
    { "EXPORTADO:", "EXPORTED:", "EXPORTADO:" },
    { "MOVA O CC", "MOVE A CC", "MUEVE UN CC" },
    { "MOVA UM CC", "MOVE A CC", "MUEVE UN CC" },
    { "Arraste os pontos para ajustar frequencia e ganho", "Drag the points to adjust frequency and gain", "Arrastra los puntos para ajustar frecuencia y ganancia" },
    { "ANALISADOR MASTER", "MASTER ANALYZER", "ANALIZADOR MASTER" },
    { "COMPRESSOR DA LAYER", "LAYER COMPRESSOR", "COMPRESOR DE LA CAPA" },
    { "CURVA", "CURVE", "CURVA" },
    { "OSCILLOSCOPE", "OSCILLOSCOPE", "OSCILOSCOPIO" },
    { "TODOS OS CONTROLADORES", "ALL CONTROLLERS", "TODOS LOS CONTROLADORES" },
    { "Exportar Preset Classic Player", "Export Classic Player Preset", "Exportar preset de Classic Player" },
    { "Importar SoundFont", "Import SoundFont", "Importar SoundFont" },
    { "Escolha um arquivo DX7 SysEx", "Choose a DX7 SysEx file", "Elige un archivo DX7 SysEx" },
    { "Carregar áudio do pad", "Load pad audio", "Cargar audio del pad" },
    { "Exportar preset da layer", "Export layer preset", "Exportar preset de la capa" },
    { "Importar preset da layer", "Import layer preset", "Importar preset de la capa" },
    { "Escolha um instrumento virtual", "Choose a virtual instrument", "Elige un instrumento virtual" },
    { "Exportar performance Classic Player", "Export Classic Player performance", "Exportar performance de Classic Player" },
    { "Importar performance Classic Player", "Import Classic Player performance", "Importar performance de Classic Player" },
    { "Falha ao exportar", "Export failed", "Error al exportar" },
    { "Falha ao exportar preset", "Failed to export preset", "Error al exportar el preset" },
    { "Falha ao importar preset", "Failed to import preset", "Error al importar el preset" },
    { "Preset da layer exportado", "Layer preset exported", "Preset de la capa exportado" },
    { "Arquivo exportado para:", "File exported to:", "Archivo exportado a:" },
    { "O carregamento de VST/AU está disponível apenas no aplicativo standalone.",
      "VST/AU loading is available only in the standalone app.",
      "La carga de VST/AU solo está disponible en la aplicación independiente." },
    { "Instrumento externo", "External instrument", "Instrumento externo" },
    { "Falha ao carregar instrumento", "Failed to load instrument", "Error al cargar el instrumento" },
    { "Falha ao carregar DX7", "Failed to load DX7", "Error al cargar DX7" },
    { "Falha ao importar DX7", "Failed to import DX7", "Error al importar DX7" },
    { "Falha ao exportar DX7", "Failed to export DX7", "Error al exportar DX7" },
    { "Exportação concluída", "Export complete", "Exportación completada" },
    { "Cópia portátil salva em:", "Portable copy saved to:", "Copia portátil guardada en:" },
    { "Falha ao Exportar Performance", "Failed to Export Performance", "Error al exportar la performance" },
    { "Falha ao importar performance", "Failed to import performance", "Error al importar la performance" },
    { "Falha ao carregar performance", "Failed to load performance", "Error al cargar la performance" },
    { "Falha ao substituir performance", "Failed to replace performance", "Error al reemplazar la performance" },
    { "Preset da layer importado", "Layer preset imported", "Preset de la capa importado" },
    { "Importação concluída", "Import complete", "Importación completada" },
    { "Digite o nome da performance", "Enter the performance name", "Escribe el nombre de la performance" },
    { "Não foi possível excluir", "Could not delete", "No se pudo eliminar" },
    { "INFORME O NOME", "ENTER A NAME", "INGRESA UN NOMBRE" },
    { "NOVO", "NEW", "NUEVO" },
    { "Escolha um SoundFont", "Choose a SoundFont", "Elige un SoundFont" },
    { "MIDI Learn do volume", "Volume MIDI Learn", "MIDI Learn del volumen" },
    { "Selecione o arquivo", "Select a file", "Selecciona un archivo" },
    { "Exportar", "Export", "Exportar" },
    { "Importar", "Import", "Importar" },
    { "Escolha um SoundFont", "Choose a SoundFont", "Elige un SoundFont" },
    { "Protecao transparente", "Transparent protection", "Protección transparente" },
    { "Piano suave", "Soft piano", "Piano suave" },
    { "Piano worship", "Worship piano", "Piano worship" },
    { "Piano presente", "Present piano", "Piano presente" },
    { "Master forte", "Powerful master", "Master potente" },
    { "CLASSIC KEYS SF2 WORKSTATION", "CLASSIC KEYS SF2 WORKSTATION", "ESTACIÓN DE TRABAJO SF2 CLASSIC KEYS" },
    { "Personalizado", "Custom", "Personalizado" },
    { "LIMPAR", "CLEAR", "LIMPIAR" },
    { "Sem CC", "No CC", "Sin CC" },
    { "Level", "Level", "Nivel" },
    { "Leslie / Mod wheel", "Leslie / Mod wheel", "Leslie / rueda de modulación" },
    { "Mod wheel (CC1): 0-63 lento, 64-127 rapido",
      "Mod wheel (CC1): 0-63 slow, 64-127 fast",
      "Rueda Mod (CC1): 0-63 lento, 64-127 rápido" },
    { "KEY CLICK", "KEY CLICK", "CLIC DE TECLA" },
    { "LEAKAGE", "LEAKAGE", "FUGA" },
    { "PINK NOISE", "PINK NOISE", "RUIDO ROSA" },
    { "OSCILLATOR - FILTER - MODULATION", "OSCILLATOR - FILTER - MODULATION", "OSCILADOR - FILTRO - MODULACIÓN" },
    { "BROWSER 12 dB - SOM APROVADO", "BROWSER 12 dB - APPROVED SOUND", "BROWSER 12 dB - SONIDO APROBADO" },
    { "PRESET ANALOG - BROWSER 12 dB", "ANALOG PRESET - BROWSER 12 dB", "PRESET ANALÓGICO - BROWSER 12 dB" },
    { "PRESET ANALOG - LEGADO", "ANALOG PRESET - LEGACY", "PRESET ANALÓGICO - LEGADO" },
    { "Drawbars, Leslie e MIDI. Salve a programação para guardar o timbre.",
      "Drawbars, Leslie and MIDI. Save the performance to store the sound.",
      "Drawbars, Leslie y MIDI. Guarda la performance para conservar el sonido." },
    { "OSC 1 LEVEL", "OSC 1 LEVEL", "NIVEL OSC 1" },
    { "OSC 2 LEVEL", "OSC 2 LEVEL", "NIVEL OSC 2" },
    { "OSC 3 LEVEL", "OSC 3 LEVEL", "NIVEL OSC 3" },
    { "OSC 2 TUNE", "OSC 2 TUNE", "AFINACIÓN OSC 2" },
    { "OSC 3 TUNE", "OSC 3 TUNE", "AFINACIÓN OSC 3" },
    { "NOISE", "NOISE", "RUIDO" },
    { "EMPHASIS", "EMPHASIS", "ÉNFASIS" },
    { "FILTER CONTOUR", "FILTER CONTOUR", "ENVOLVENTE DE FILTRO" },
    { "ATTACK ms", "ATTACK ms", "ATAQUE ms" },
    { "ATTACK", "ATTACK", "ATAQUE" },
    { "DECAY ms", "DECAY ms", "CAÍDA ms" },
    { "RELEASE ms", "RELEASE ms", "LIBERACIÓN ms" },
    { "RELEASE", "RELEASE", "LIBERACIÓN" },
    { "LFO RATE Hz", "LFO RATE Hz", "VELOCIDAD LFO Hz" },
    { "LFO PITCH", "LFO PITCH", "TONO LFO" },
    { "LFO FILTER", "LFO FILTER", "FILTRO LFO" },
    { "KEY TRACK", "KEY TRACK", "SEGUIMIENTO DE TECLA" },
    { "MOD WHEEL", "MOD WHEEL", "RUEDA DE MODULACIÓN" },
    { "OSC 1 ON", "OSC 1 ON", "OSC 1 ACTIVADO" },
    { "OSC 2 ON", "OSC 2 ON", "OSC 2 ACTIVADO" },
    { "OSC 3 ON", "OSC 3 ON", "OSC 3 ACTIVADO" },
    { "Sem SoundFont", "No SoundFont", "Sin SoundFont" },
    { "Sem VST", "No VST", "Sin VST" },
    { "Sem DX7", "No DX7", "Sin DX7" },
    { "ABRIR CLASSIC KEYS ANALOG", "OPEN CLASSIC KEYS ANALOG", "ABRIR CLASSIC KEYS ANALOG" },
    { "ABRIR HAMMOND", "OPEN HAMMOND", "ABRIR HAMMOND" },
    { "EQ PARAMETRICO MASTER", "MASTER PARAMETRIC EQ", "EQ PARAMÉTRICO MASTER" },
    { "EQ PARAMETRICO DA LAYER", "LAYER PARAMETRIC EQ", "EQ PARAMÉTRICO DE LA CAPA" },
    { "MOVA PAD", "MOVE PAD", "MUEVE EL PAD" },
    { "Volume master", "Master volume", "Volumen master" },
    { "COR DO CANAL", "CHANNEL COLOUR", "COLOR DEL CANAL" },
    { "Cor da skin", "Theme colour", "Color del tema" },
    { "Mostrar acordes", "Show chords", "Mostrar acordes" },
    { "Mostrar espectro colorido", "Show coloured spectrum", "Mostrar espectro de colores" },
    { "Botao direito: acordes ou espectro", "Right-click: chords or spectrum", "Boton derecho: acordes o espectro" },
    { "Volume master — use CONFIGURACOES para MIDI Learn",
      "Master volume — use SETTINGS for MIDI Learn",
      "Volumen master — usa CONFIGURACIÓN para MIDI Learn" },
    // Added: remaining buttons, tooltips and status messages
    { "FECHAR EDITOR", "CLOSE EDITOR", "CERRAR EDITOR" },
    { "IMPORTAR BUNDLE", "IMPORT BUNDLE", "IMPORTAR BUNDLE" },
    { "EXCLUIR BUNDLE", "DELETE BUNDLE", "ELIMINAR BUNDLE" },
    { "BANCOS IMPORTADOS", "IMPORTED BANKS", "BANCOS IMPORTADOS" },
    { "EFEITOS NORD", "NORD EFFECTS", "EFECTOS NORD" },
    { "EDITAR ADSR", "EDIT ADSR", "EDITAR ADSR" },
    { "EDITAR CURVA VELOCITY", "EDIT VELOCITY CURVE", "EDITAR CURVA DE VELOCITY" },
    { "DESLIGAR SENSIBILIDADE", "SENSITIVITY OFF", "DESACTIVAR SENSIBILIDAD" },
    { "CONCLUIR CALIBRACAO", "FINISH CALIBRATION", "TERMINAR CALIBRACIÓN" },
    { "EDITAR PADS", "EDIT PADS", "EDITAR PADS" },
    { "ABRIR NORD ORGAN", "OPEN NORD ORGAN", "ABRIR NORD ORGAN" },
    { "EDITAR MOOG", "EDIT MOOG", "EDITAR MOOG" },
    { "CURVAS / PRESETS", "CURVES / PRESETS", "CURVAS / PRESETS" },
    { "USAR ESTA CURVA", "USE THIS CURVE", "USAR ESTA CURVA" },
    { "CALIBRAR VELOCITY", "CALIBRATE VELOCITY", "CALIBRAR VELOCITY" },
    { "AJUSTAR CURVA", "ADJUST CURVE", "AJUSTAR CURVA" },
    { "DESENHAR CURVA", "DRAW CURVE", "DIBUJAR CURVA" },
    { "CURTA 4s", "SHORT 4s", "CORTA 4s" },
    { "MEDIA 8s", "MEDIUM 8s", "MEDIA 8s" },
    { "LONGA 12s", "LONG 12s", "LARGA 12s" },
    { "VEL EDITADA", "EDITED VEL", "VEL EDITADA" },
    { "VEL CALIBRADA", "CALIBRATED VEL", "VEL CALIBRADA" },
    { "TODOS", "ALL", "TODOS" },
    { "INCLINACAO", "SLOPE", "INCLINACIÓN" },
    { "PISO DE TIMBRE (NPNO)", "TIMBRE FLOOR (NPNO)", "PISO DE TIMBRE (NPNO)" },
    { "BANCO IMPORTADO", "IMPORTED BANK", "BANCO IMPORTADO" },
    { "PRESET / PROGRAMA", "PRESET / PROGRAM", "PRESET / PROGRAMA" },
    { "NENHUM BANCO IMPORTADO", "NO BANK IMPORTED", "NINGÚN BANCO IMPORTADO" },
    { "POLIFONIA", "POLYPHONY", "POLIFONÍA" },
    { "CANAL MIDI DOS PADS", "PADS MIDI CHANNEL", "CANAL MIDI DE LOS PADS" },
    { "CAUDA NPNO", "NPNO TAIL", "COLA NPNO" },
    { "ÓRGÃO TONEWHEEL · 9 DRAWBARS · LESLIE E PERCUSSÃO", "TONEWHEEL ORGAN · 9 DRAWBARS · LESLIE AND PERCUSSION", "ÓRGANO TONEWHEEL · 9 DRAWBARS · LESLIE Y PERCUSIÓN" },
    { "GRAFITE ÂMBAR", "GRAPHITE AMBER", "GRAFITO ÁMBAR" },
    { "CLÁSSICO", "CLASSIC", "CLÁSICO" },
    { "PEDAL NORMAL", "NORMAL PEDAL", "PEDAL NORMAL" },
    { "PEDAL INVERTIDO", "INVERTED PEDAL", "PEDAL INVERTIDO" },
    { "Restaurar esta layer ao padrão", "Reset this layer to default", "Restaurar esta capa al valor predeterminado" },
    { "Desligar o limiter e o teto de seguranca da saida master", "Turn off the limiter and the safety ceiling on the master output", "Desactivar el limitador y el techo de seguridad de la salida master" },
    { "OFF: picos podem ultrapassar 0 dBFS e distorcer na saida.", "OFF: peaks can exceed 0 dBFS and distort the output.", "OFF: los picos pueden superar 0 dBFS y distorsionar la salida." },
    { "Importa o .ns4pbundle para a biblioteca do usuario. Depois, abra BANCOS IMPORTADOS e escolha o preset completo.", "Imports the .ns4pbundle into the user library. Then open IMPORTED BANKS and choose the full preset.", "Importa el .ns4pbundle a la biblioteca del usuario. Después, abra BANCOS IMPORTADOS y elija el preset completo." },
    { "Abre os bancos e presets importados. O preset completo cria suas partes em layers separadas.", "Opens the imported banks and presets. A full preset creates its parts on separate layers.", "Abre los bancos y presets importados. El preset completo crea sus partes en capas separadas." },
    { "Encurta o decaimento das notas NPNO, inclusive com o pedal pressionado. Afeta notas novas; Release continua independente.", "Shortens the decay of NPNO notes, even with the pedal down. Affects new notes; Release stays independent.", "Acorta el decaimiento de las notas NPNO, incluso con el pedal pisado. Afecta a notas nuevas; Release sigue siendo independiente." },
    { "Abrir os controles Attack, Decay, Sustain e Release desta layer.", "Open the Attack, Decay, Sustain and Release controls of this layer.", "Abrir los controles Attack, Decay, Sustain y Release de esta capa." },
    { "Abrir o editor da curva de resposta ao velocity desta layer.", "Open the velocity response curve editor of this layer.", "Abrir el editor de la curva de respuesta al velocity de esta capa." },
    { "Clique e toque a nota mais grave no teclado MIDI ou virtual. Clique novamente para cancelar.", "Click and play the lowest note on the MIDI or virtual keyboard. Click again to cancel.", "Haga clic y toque la nota más grave en el teclado MIDI o virtual. Haga clic de nuevo para cancelar." },
    { "Clique e toque a nota mais aguda no teclado MIDI ou virtual. Clique novamente para cancelar.", "Click and play the highest note on the MIDI or virtual keyboard. Click again to cancel.", "Haga clic y toque la nota más aguda en el teclado MIDI o virtual. Haga clic de nuevo para cancelar." },
    { "Restaurar toda a faixa de notas (0 a 127), sem alterar oitava ou canal MIDI.", "Restore the full note range (0 to 127) without changing octave or MIDI channel.", "Restaurar todo el rango de notas (0 a 127) sin cambiar la octava ni el canal MIDI." },
    { "Usa velocity fixa de 100 e preserva a curva editada para reativar depois.", "Uses a fixed velocity of 100 and keeps the edited curve to re-enable later.", "Usa un velocity fijo de 100 y conserva la curva editada para reactivarla después." },
    { "Toca cada nota com velocity fixa de 100; a curva editada fica salva para quando reativar.", "Plays every note at a fixed velocity of 100; the edited curve is kept for when you re-enable it.", "Toca cada nota con velocity fijo de 100; la curva editada se guarda para cuando la reactive." },
    { "Excluir o arquivo selecionado da biblioteca", "Delete the selected file from the library", "Eliminar el archivo seleccionado de la biblioteca" },
    { "Pad contínuo: mostra os pads no lugar do teclado virtual", "Continuous pad: shows the pads in place of the virtual keyboard", "Pad continuo: muestra los pads en lugar del teclado virtual" },
    { "Palco: mixer e teclado virtual visíveis", "Stage: mixer and virtual keyboard visible", "Escenario: mixer y teclado virtual visibles" },
    { "Mixer: oculta o teclado virtual e fecha o inspetor", "Mixer: hides the virtual keyboard and closes the inspector", "Mixer: oculta el teclado virtual y cierra el inspector" },
    { "Abrir o Live Set", "Open the Live Set", "Abrir el Live Set" },
    { "Mostrar os botões de MIDI Learn de volume, master e pânico", "Show the MIDI Learn buttons for volume, master and panic", "Mostrar los botones de MIDI Learn de volumen, master y pánico" },
    { "Mostrar o nome do acorde no display", "Show the chord name on the display", "Mostrar el nombre del acorde en el display" },
    { "Mostrar o analisador de espectro no display", "Show the spectrum analyzer on the display", "Mostrar el analizador de espectro en el display" },
    { "Fazer ou importar um backup completo das bibliotecas e configuracoes", "Create or import a full backup of the libraries and settings", "Crear o importar una copia de seguridad completa de las bibliotecas y ajustes" },
    { "Polaridade do pedal sustain (vale para todos os motores). Use INVERTIDO se o seu pedal solta o som quando está pressionado.", "Sustain pedal polarity (applies to every engine). Use INVERTED if your pedal releases the sound when pressed.", "Polaridad del pedal de sustain (vale para todos los motores). Use INVERTIDO si su pedal suelta el sonido al pisarlo." },
    { "Clique e mova um CC para controlar o ganho. Clique novamente para cancelar; botao direito para excluir o mapeamento.", "Click and move a CC to control the gain. Click again to cancel; right-click to delete the mapping.", "Haga clic y mueva un CC para controlar la ganancia. Haga clic de nuevo para cancelar; clic derecho para eliminar el mapeo." },
    { "Importando banco...", "Importing bank...", "Importando banco..." },
    { "Banco importado. Escolha um preset para carregar.", "Bank imported. Choose a preset to load.", "Banco importado. Elija un preset para cargar." },
    { "Preparando os timbres do preset...", "Preparing the preset sounds...", "Preparando los timbres del preset..." },
    { "Excluindo banco...", "Deleting bank...", "Eliminando banco..." },
    { "Banco excluído da biblioteca.", "Bank deleted from the library.", "Banco eliminado de la biblioteca." },
    { "CUTOFF, ATTACK e RELEASE: controles da camada, abaixo", "CUTOFF, ATTACK and RELEASE: layer controls, below", "CUTOFF, ATTACK y RELEASE: controles de la capa, abajo" },
    { "Cutoff da layer Pad Contínuo; também pode ser controlado por MIDI Learn.", "Continuous Pad layer cutoff; can also be controlled by MIDI Learn.", "Cutoff de la capa Pad Continuo; también se puede controlar con MIDI Learn." },
    { "Liga ou desliga a layer por completo: desligada ela para de processar e não usa CPU. MUTE (M) só silencia.", "Turns the layer fully on or off: when off it stops processing and uses no CPU. MUTE (M) only silences.", "Activa o desactiva la capa por completo: apagada deja de procesar y no usa CPU. MUTE (M) solo silencia." }
};

std::atomic<int> activeUiLanguage { 0 };

juce::String localizedUiText(const juce::String& value, int language)
{
    const auto localeIndex = juce::jlimit(0, 2, language);
    for (const auto& entry : uiTranslations)
    {
        const auto pt = juce::String::fromUTF8(entry.portuguese);
        const auto en = juce::String::fromUTF8(entry.english);
        const auto es = juce::String::fromUTF8(entry.spanish);
        if (value == pt) return localeIndex == 0 ? pt : localeIndex == 1 ? en : es;
        if (value == en || value == es)
            return localeIndex == 0 ? pt : localeIndex == 1 ? en : es;
    }

    // Keep generated labels such as LAYER 3 and BANK 2 translatable without
    // treating performance names or sample paths as UI strings.
    const std::array<std::array<const char*, 3>, 4> prefixes {{
        {{ "CAMADA ", "LAYER ", "CAPA " }},
        {{ "BANCO ", "BANK ", "BANCO " }},
        {{ "CAMADAS", "LAYERS", "CAPAS" }},
        {{ "Drawbar ", "Drawbar ", "Tirador " }}
    }};
    for (const auto& prefix : prefixes)
    {
        for (int source = 0; source < 3; ++source)
        {
            const auto sourcePrefix = juce::String::fromUTF8(prefix[(size_t) source]);
            if (value.startsWith(sourcePrefix))
                return juce::String::fromUTF8(prefix[(size_t) localeIndex])
                     + value.substring(sourcePrefix.length());
        }
    }
    const std::array<std::array<const char*, 3>, 3> layerSuffixes {{
        {{ " CAMADA", " LAYER", " CAPA" }},
        {{ " CAMADAS", " LAYERS", " CAPAS" }},
        {{ " CAMADA(S)", " LAYER(S)", " CAPA(S)" }}
    }};
    for (const auto& suffix : layerSuffixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourceSuffix = juce::String::fromUTF8(suffix[(size_t) source]);
            if (value.endsWith(sourceSuffix))
                return value.dropLastCharacters(sourceSuffix.length())
                     + juce::String::fromUTF8(suffix[(size_t) localeIndex]);
        }
    const std::array<std::array<const char*, 3>, 11> dynamicPrefixes {{
        {{ "CANAL ", "CHANNEL ", "CANAL " }},
        {{ "EXPORTADO: ", "EXPORTED: ", "EXPORTADO: " }},
        {{ "Exportar preset de ", "Export effect preset: ", "Exportar preset de " }},
        {{ "GRAVANDO ", "RECORDING ", "GRABANDO " }},
        {{ "VOLUME / CC ", "VOLUME / CC ", "VOLUMEN / CC " }},
        {{ "VOLUME: CC ", "VOLUME: CC ", "VOLUMEN: CC " }},
        {{ "MUTE: CC ", "MUTE: CC ", "MUTE: CC " }},
        {{ "STOP: CC ", "STOP: CC ", "DETENER: CC " }},
        {{ "Carregar ", "Load ", "Cargar " }},
        {{ "HIGH PASS: ", "HIGH PASS: ", "PASA ALTOS: " }},
        {{ "LOW PASS: ", "LOW PASS: ", "PASA BAJOS: " }}
    }};
    for (const auto& prefix : dynamicPrefixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourcePrefix = juce::String::fromUTF8(prefix[(size_t) source]);
            if (value.startsWith(sourcePrefix))
                return juce::String::fromUTF8(prefix[(size_t) localeIndex])
                     + value.substring(sourcePrefix.length());
        }
    const std::array<std::array<const char*, 3>, 2> pathPrefixes {{
        {{ "Cópia portátil salva em:\n", "Portable copy saved to:\n", "Copia portátil guardada en:\n" }},
        {{ "Arquivo exportado para:\n", "File exported to:\n", "Archivo exportado a:\n" }}
    }};
    for (const auto& prefix : pathPrefixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourcePrefix = juce::String::fromUTF8(prefix[(size_t) source]);
            if (value.startsWith(sourcePrefix))
                return juce::String::fromUTF8(prefix[(size_t) localeIndex])
                     + value.substring(sourcePrefix.length());
        }
    const std::array<std::array<const char*, 3>, 2> deleteMessagePrefixes {{
        {{ "Excluir '", "Delete '", "¿Eliminar '" }},
        {{ "' da biblioteca?", "' from the library?", "' de la biblioteca?" }}
    }};
    for (int source = 0; source < 3; ++source)
    {
        const auto prefix = juce::String::fromUTF8(deleteMessagePrefixes[0][(size_t) source]);
        const auto suffix = juce::String::fromUTF8(deleteMessagePrefixes[1][(size_t) source]);
        if (value.startsWith(prefix) && value.endsWith(suffix)
            && value.length() >= prefix.length() + suffix.length())
        {
            const auto filename = value.substring(prefix.length(), value.length() - suffix.length());
            const auto targetPrefix = juce::String::fromUTF8(deleteMessagePrefixes[0][(size_t) localeIndex]);
            const auto targetSuffix = juce::String::fromUTF8(deleteMessagePrefixes[1][(size_t) localeIndex]);
            return targetPrefix + filename + targetSuffix;
        }
    }
    const std::array<std::array<const char*, 3>, 1> liveSetErrorPrefixes {{
        {{ "A performance foi salva, mas não foi possível atualizar a posição ativa do Live Set: ",
           "The performance was saved, but the active Live Set slot could not be updated: ",
           "La performance se guardó, pero no se pudo actualizar la posición activa del Live Set: " }}
    }};
    for (const auto& prefix : liveSetErrorPrefixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourcePrefix = juce::String::fromUTF8(prefix[(size_t) source]);
            if (value.startsWith(sourcePrefix))
                return juce::String::fromUTF8(prefix[(size_t) localeIndex])
                + value.substring(sourcePrefix.length());
        }
    const std::array<std::array<const char*, 3>, 2> performanceCollision {{
        {{ "Já existe uma performance chamada \"", "A performance named \"", "Ya existe una performance llamada \"" }},
        {{ "\" na biblioteca do app. Deseja substituí-la?", "\" already exists in the app library. Replace it?", "\" en la biblioteca de la aplicación. ¿Quieres reemplazarla?" }}
    }};
    for (int source = 0; source < 3; ++source)
    {
        const auto prefix = juce::String::fromUTF8(performanceCollision[0][(size_t) source]);
        const auto suffix = juce::String::fromUTF8(performanceCollision[1][(size_t) source]);
        if (value.startsWith(prefix) && value.endsWith(suffix)
            && value.length() >= prefix.length() + suffix.length())
        {
            const auto name = value.substring(prefix.length(), value.length() - suffix.length());
            return juce::String::fromUTF8(performanceCollision[0][(size_t) localeIndex])
                 + name + juce::String::fromUTF8(performanceCollision[1][(size_t) localeIndex]);
        }
    }
    const std::array<std::array<const char*, 3>, 1> unitSuffixes {{
        {{ " OIT", " OCT", " OCT" }}
    }};
    for (const auto& suffix : unitSuffixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourceSuffix = juce::String::fromUTF8(suffix[(size_t) source]);
            if (value.endsWith(sourceSuffix))
                return value.dropLastCharacters(sourceSuffix.length())
                     + juce::String::fromUTF8(suffix[(size_t) localeIndex]);
        }
    const std::array<std::array<const char*, 3>, 1> importPrefixes {{
        {{ "Importar preset de ", "Import effect preset: ", "Importar preset de " }}
    }};
    for (const auto& prefix : importPrefixes)
        for (int source = 0; source < 3; ++source)
        {
            const auto sourcePrefix = juce::String::fromUTF8(prefix[(size_t) source]);
            if (value.startsWith(sourcePrefix))
                return juce::String::fromUTF8(prefix[(size_t) localeIndex])
                     + value.substring(sourcePrefix.length());
        }
    return value;
}

// A UTF-8 literal passed through juce::String(const char*) may be decoded as
// single-byte text on some hosts. Decode literals before dictionary lookup.
juce::String localizedUiText(const char* value, int language)
{
    return localizedUiText(juce::String::fromUTF8(value), language);
}

juce::String selectedCategoryId(const juce::ComboBox& box)
{
    const auto categories = ClassicPlayerAudioProcessor::soundFontCategories();
    const auto index = box.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, categories.size()) ? categories[index] : categories[0];
}

juce::String selectedNordSampleCategoryId(const juce::ComboBox& box)
{
    const auto categories = ClassicPlayerAudioProcessor::nordSampleCategories();
    const auto index = box.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, categories.size()) ? categories[index] : "Outros";
}

juce::PropertiesFile::Options uiLanguageFileOptions()
{
    juce::PropertiesFile::Options options;
    options.applicationName = "Classic Player";
    options.filenameSuffix = "ui-settings";
    options.osxLibrarySubFolder = "Application Support";
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    return options;
}

int readUiLanguagePreference()
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    {
       #if JUCE_MAC
        const juce::File folder("/Library/Application Support/Classic Keys/Classic Player");
       #else
        const auto folder = juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory)
            .getChildFile("Classic Keys/Classic Player");
       #endif
        const auto marker = folder.getChildFile("installation-language.txt");
        const auto installed = marker.loadFileAsString().trim();
        if (installed == "brazilianportuguese" || installed == "english" || installed == "spanish")
        {
            const auto installation = juce::String(marker.getLastModificationTime().toMilliseconds()) + ":" + installed;
            if (settings.getValue("installationLanguageApplied") != installation)
            {
                settings.setValue("uiLanguage", installed == "english" ? 1 : installed == "spanish" ? 2 : 0);
                settings.setValue("installationLanguageApplied", installation);
                settings.saveIfNeeded();
            }
        }
    }
    return juce::jlimit(0, 2, settings.getIntValue("uiLanguage", 0));
}

void writeUiLanguagePreference(int language)
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    settings.setValue("uiLanguage", juce::jlimit(0, 2, language));
    settings.saveIfNeeded();
}

bool readUiDisplayPreference(const char* key, bool fallback)
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    return settings.getBoolValue(key, fallback);
}
void writeUiDisplayPreference(const char* key, bool value)
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    settings.setValue(key, value);
    settings.saveIfNeeded();
}

int readUiSkinPreference()
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    if (settings.containsKey("uiSkinV2"))
        return juce::jlimit(0, (int) uiPalettes.size() - 1, settings.getIntValue("uiSkinV2", 0));
    // Old numbering: 0 teal, 1 black, 2 red, 3 purple, 4-6 removed light/steel themes, 7 amber.
    static constexpr int migrated[] { 1, 2, 3, 4, 0, 0, 0, 0 };
    return migrated[juce::jlimit(0, 7, settings.getIntValue("uiSkin", 7))];
}

void writeUiSkinPreference(int skin)
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    settings.setValue("uiSkinV2", juce::jlimit(0, (int) uiPalettes.size() - 1, skin));
    settings.saveIfNeeded();
}

#if JucePlugin_Build_Standalone
juce::Point<int> readStandaloneWindowSize()
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    return { settings.getIntValue("standaloneWindowWidth", 0),
             settings.getIntValue("standaloneWindowHeight", 0) };
}

void writeStandaloneWindowSize(int width, int height)
{
    if (width < 900 || height < 600) return;
    juce::PropertiesFile settings(uiLanguageFileOptions());
    settings.setValue("standaloneWindowWidth", width);
    settings.setValue("standaloneWindowHeight", height);
    settings.saveIfNeeded();
}
#endif

juce::Colour readLayerOutlinePreference(int layer, bool& customColour)
{
    juce::PropertiesFile settings(uiLanguageFileOptions());
    const auto savedColour = settings.getValue(layerOutlinePreferenceKey(layer));
    customColour = savedColour.isNotEmpty();
    return customColour ? juce::Colour::fromString(savedColour) : layerAccentColour(layer);
}

void remapComponentColour(juce::Component& component, int colourId, const UiPalette& newPalette)
{
    const auto current = component.findColour(colourId, false);
    for (const auto& sourcePalette : uiPalettes)
    {
        const std::array<std::pair<juce::uint32, juce::uint32>, 8> replacements {{
            { sourcePalette.background, newPalette.background }, { sourcePalette.panel, newPalette.panel },
            { sourcePalette.panelLight, newPalette.panelLight }, { sourcePalette.line, newPalette.line },
            { sourcePalette.accent, sourcePalette.accent }, { sourcePalette.highlight, newPalette.highlight }, // accent is the same amber in every theme
            { sourcePalette.text, newPalette.text }, { sourcePalette.mutedText, newPalette.mutedText }
        }};
        for (const auto& [sourceColour, targetColour] : replacements)
        {
            if (current == juce::Colour(sourceColour))
            {
                component.setColour(colourId, juce::Colour(targetColour));
                return;
            }
        }
    }
}

void applyUiSkinToComponentTree(juce::Component& component, const UiPalette& newPalette)
{
    // JUCE AlertWindows draw their shell from these three IDs rather than
    // ordinary child-component colours. Keep editor and effect dialogs in
    // sync with the active palette as well as their embedded controls.
    if (dynamic_cast<juce::AlertWindow*>(&component) != nullptr)
    {
        component.setColour(juce::AlertWindow::backgroundColourId,
            juce::Colour(newPalette.panel));
        component.setColour(juce::AlertWindow::textColourId, juce::Colour(newPalette.text));
        component.setColour(juce::AlertWindow::outlineColourId, juce::Colour(newPalette.line));
    }

    if (dynamic_cast<juce::Label*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::Label::textColourId, juce::Label::backgroundColourId,
                                     juce::Label::outlineColourId })
            remapComponentColour(component, colourId, newPalette);
    }
    if (dynamic_cast<juce::Button*>(&component) != nullptr)
    {
        const auto buttonOnColour = component.findColour(juce::TextButton::buttonOnColourId, false);
        const bool usesPaletteAccent = std::any_of(uiPalettes.begin(), uiPalettes.end(),
            [buttonOnColour](const UiPalette& palette)
            {
                return buttonOnColour == juce::Colour(palette.accent);
            });
        for (const auto colourId : { juce::TextButton::buttonColourId, juce::TextButton::buttonOnColourId,
                                     juce::TextButton::textColourOffId, juce::TextButton::textColourOnId })
            remapComponentColour(component, colourId, newPalette);
        if (usesPaletteAccent)
            component.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff0f1114));
    }
    if (dynamic_cast<juce::ComboBox*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::ComboBox::backgroundColourId, juce::ComboBox::textColourId,
                                     juce::ComboBox::outlineColourId, juce::ComboBox::arrowColourId,
                                     juce::ComboBox::focusedOutlineColourId })
            remapComponentColour(component, colourId, newPalette);
    }
    if (dynamic_cast<juce::Slider*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::Slider::backgroundColourId, juce::Slider::thumbColourId,
                                     juce::Slider::trackColourId, juce::Slider::rotarySliderFillColourId,
                                     juce::Slider::rotarySliderOutlineColourId, juce::Slider::textBoxTextColourId,
                                     juce::Slider::textBoxBackgroundColourId, juce::Slider::textBoxOutlineColourId })
            remapComponentColour(component, colourId, newPalette);
    }
    if (dynamic_cast<juce::TextEditor*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::TextEditor::backgroundColourId, juce::TextEditor::textColourId,
                                     juce::TextEditor::highlightColourId, juce::TextEditor::highlightedTextColourId,
                                     juce::TextEditor::outlineColourId, juce::TextEditor::focusedOutlineColourId,
                                     juce::TextEditor::shadowColourId })
            remapComponentColour(component, colourId, newPalette);
    }
    if (dynamic_cast<juce::ScrollBar*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::ScrollBar::thumbColourId, juce::ScrollBar::trackColourId })
            remapComponentColour(component, colourId, newPalette);
    }
    if (dynamic_cast<juce::ColourSelector*>(&component) != nullptr)
    {
        for (const auto colourId : { juce::ColourSelector::backgroundColourId,
                                     juce::ColourSelector::labelTextColourId })
            remapComponentColour(component, colourId, newPalette);
    }

    for (int child = 0; child < component.getNumChildComponents(); ++child)
        if (auto* nested = component.getChildComponent(child))
            applyUiSkinToComponentTree(*nested, newPalette);
    component.repaint();
}

void applyUiLanguageToComponentTree(juce::Component& component, int language)
{
    const auto preserveText = static_cast<bool>(component.getProperties()["uiDataText"]);
    const auto translatedName = localizedUiText(component.getName(), language);
    if (translatedName != component.getName()) component.setName(translatedName);
    if (!static_cast<bool>(component.getProperties()["uiDataTooltip"]))
    {
        if (auto* tooltip = dynamic_cast<juce::SettableTooltipClient*>(&component))
        {
            const auto currentTooltip = tooltip->getTooltip();
            const auto translatedTooltip = localizedUiText(currentTooltip, language);
            if (translatedTooltip != currentTooltip) tooltip->setTooltip(translatedTooltip);
        }
    }

    if (auto* label = dynamic_cast<juce::Label*>(&component))
    {
        if (!preserveText)
        {
            const auto translated = localizedUiText(label->getText(), language);
            if (translated != label->getText()) label->setText(translated, juce::dontSendNotification);
        }
    }
    else if (auto* button = dynamic_cast<juce::TextButton*>(&component))
    {
        if (!preserveText)
        {
            const auto translated = localizedUiText(button->getButtonText(), language);
            if (translated != button->getButtonText()) button->setButtonText(translated);
        }
    }
    else if (auto* combo = dynamic_cast<juce::ComboBox*>(&component))
    {
        const auto selectionId = combo->getSelectedId();
        const auto typedText = combo->getText();
        const auto placeholder = combo->getTextWhenNothingSelected();
        const auto emptyMessage = combo->getTextWhenNoChoicesAvailable();
        const auto translatedPlaceholder = localizedUiText(placeholder, language);
        const auto translatedEmptyMessage = localizedUiText(emptyMessage, language);
        const auto preserveItemText = static_cast<bool>(component.getProperties()["uiDataItems"]);
        bool itemsChanged = false;
        std::vector<std::pair<int, juce::String>> items;
        items.reserve((size_t) combo->getNumItems());
        for (int index = 0; index < combo->getNumItems(); ++index)
        {
            const auto id = combo->getItemId(index);
            const auto oldText = combo->getItemText(index);
            const auto newText = preserveItemText ? oldText : localizedUiText(oldText, language);
            items.emplace_back(id, newText);
            itemsChanged = itemsChanged || oldText != newText;
        }

        if (itemsChanged)
        {
            combo->clear(juce::dontSendNotification);
            for (const auto& item : items)
            {
                if (item.first == 0) combo->addSeparator();
                else combo->addItem(item.second, item.first);
            }
            combo->setSelectedId(selectionId, juce::dontSendNotification);
        }
        if (translatedPlaceholder != placeholder)
            combo->setTextWhenNothingSelected(translatedPlaceholder);
        if (translatedEmptyMessage != emptyMessage)
            combo->setTextWhenNoChoicesAvailable(translatedEmptyMessage);
        if (!preserveItemText && combo->isTextEditable() && selectionId <= 0)
        {
            const auto translatedTypedText = localizedUiText(typedText, language);
            if (translatedTypedText != typedText)
                combo->setText(translatedTypedText, juce::dontSendNotification);
        }
    }
    else if (auto* editor = dynamic_cast<juce::TextEditor*>(&component))
    {
        const auto placeholder = editor->getTextToShowWhenEmpty();
        const auto translated = localizedUiText(placeholder, language);
        if (translated != placeholder) editor->setTextToShowWhenEmpty(translated, juce::Colours::grey);
    }

    for (int child = 0; child < component.getNumChildComponents(); ++child)
        if (auto* nested = component.getChildComponent(child))
            applyUiLanguageToComponentTree(*nested, language);
}

bool isClassicPlayerAlertTitle(const juce::String& title)
{
    static constexpr const char* ownedPrefixes[] {
        "Falha", "Não foi possível", "Instrumento externo", "Preset", "Exportação",
        "Importação", "Excluir", "Exclusão", "Confirmação", "LICENCA CLASSIC PLAYER",
        "Editor indisponível", "Drum pad", "Live Set não atualizado",
        "Carregar programação", "Nova programação", "Substituir performance?"
    };
    for (const auto* prefix : ownedPrefixes)
        if (title.startsWith(juce::String::fromUTF8(prefix))) return true;

    // After changing language, a Classic Player alert's title is translated
    // too. Recognize any translated dictionary entry so a second language
    // change can update that same window without claiming host-owned dialogs.
    for (const auto& entry : uiTranslations)
    {
        const auto pt = juce::String::fromUTF8(entry.portuguese);
        const auto en = juce::String::fromUTF8(entry.english);
        const auto es = juce::String::fromUTF8(entry.spanish);
        if (title == pt || title == en || title == es)
            if (pt != en || en != es) return true;
    }
    if (title == "Live Set") return true;
    return false;
}

juce::Colour drumPadColour(int pad)
{
    static const std::array<juce::Colour, 12> colours {
        juce::Colour(0xff168dff), juce::Colour(0xffb34cff),
        juce::Colour(0xffff526b), juce::Colour(0xffffa03a),
        juce::Colour(0xff19cf86), juce::Colour(0xffffd43a),
        juce::Colour(0xff17cedd), juce::Colour(0xfff05a9d),
        juce::Colour(0xff7f8cff), juce::Colour(0xffff7752),
        juce::Colour(0xff7dde55), juce::Colour(0xffaa75ed)
    };
    return colours[(size_t) juce::jlimit(0, 11, pad)];
}

void flatButton(juce::Button& button)
{
    button.setColour(juce::TextButton::buttonColourId, juce::Colour(panelLight));
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(onAccent));
    button.setColour(juce::TextButton::textColourOffId, juce::Colour(text));
    const auto onText = activeUiPalette == 3 || activeUiPalette == 4 ? text : background;
    button.setColour(juce::TextButton::textColourOnId, juce::Colour(onText));
}

juce::String midiNoteName(int note)
{
    static const char* names[] { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return juce::String(names[note % 12]) + juce::String(note / 12 - 1);
}

juce::Image embeddedImage(const char* resourceName)
{
    int size = 0;
    if (const auto* data = ClassicPlayerAssets::getNamedResource(resourceName, size))
        return juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size));
    return {};
}

juce::String accountIdentityText()
{
    const auto name = LicenseVerifier::storedUserName().trim();
    const auto email = LicenseVerifier::storedUserEmail().trim();
    if (name.isEmpty()) return email;
    if (email.isEmpty() || name == email) return name;
    return name + "\n" + email;
}

class ClassicLookAndFeel : public juce::LookAndFeel_V4
{
public:
    int getAlertBoxWindowFlags() override
    {
        return juce::LookAndFeel_V4::getAlertBoxWindowFlags()
             | juce::ComponentPeer::windowHasTitleBar
             | juce::ComponentPeer::windowHasCloseButton;
    }

    ClassicLookAndFeel()
    {
        applyCurrentPalette();
    }

    void applyCurrentPalette()
    {
        setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
        setColour(juce::ComboBox::outlineColourId, juce::Colour(paletteLine));
        setColour(juce::ComboBox::textColourId, juce::Colour(text));
        setColour(juce::ComboBox::arrowColourId, juce::Colour(onAccent));
        setColour(juce::PopupMenu::backgroundColourId, juce::Colour(panel));
        setColour(juce::PopupMenu::textColourId, juce::Colour(text));
        setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(onAccent));
        setColour(juce::PopupMenu::highlightedTextColourId,
                  juce::Colour(activeUiPalette == 3 || activeUiPalette == 4 ? text : background));
        setColour(juce::Slider::textBoxTextColourId, juce::Colour(text));
        setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(background));
        setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(paletteLine));
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool over, bool down) override
    {
        if (button.getName().startsWith("LIVE_SLOT_")) return;
        const auto caption = button.getButtonText();
        const auto key = caption.toUpperCase();
        const auto iconSize = juce::jmin(19.0f, button.getHeight() * 0.46f);
        const bool roomy = button.getWidth() > 110 && button.getHeight() >= 28;
        int icon = 0;
        if (roomy)
        {
            if (key.contains("IMPORT") || key.contains("CARREGAR")) icon = 1;
            else if (key.contains("EXPORT")) icon = 2;
            else if (key.contains("SALVAR")) icon = 3;
            else if (key.contains("RESET") || key.contains("LIMPAR")) icon = 4;
            else if (key.contains("EDITAR") || key.contains("EFEITOS")) icon = 5;
            else if (key.contains("LEARN")) icon = 6;
            else if (key.contains("CAMADA") || key.contains("BUNDLE")) icon = 7;
        }
        if (icon == 0)
        {
            juce::LookAndFeel_V4::drawButtonText(g, button, over, down);
            return;
        }
        const float x = 12.0f, y = (button.getHeight() - iconSize) * 0.5f;
        const auto u = iconSize;
        juce::Path symbol;
        if (icon == 1 || icon == 2)
        {
            symbol.startNewSubPath(x, y + u * 0.65f);
            symbol.lineTo(x, y + u); symbol.lineTo(x + u, y + u); symbol.lineTo(x + u, y + u * 0.65f);
            const auto tip = icon == 1 ? y + u * 0.65f : y;
            const auto tail = icon == 1 ? y : y + u * 0.65f;
            symbol.startNewSubPath(x + u * 0.5f, tail); symbol.lineTo(x + u * 0.5f, tip);
            const auto wing = icon == 1 ? tip - u * 0.25f : tip + u * 0.25f;
            symbol.startNewSubPath(x + u * 0.22f, wing); symbol.lineTo(x + u * 0.5f, tip); symbol.lineTo(x + u * 0.78f, wing);
        }
        else if (icon == 3)
        {
            symbol.addRoundedRectangle(x, y, u, u, 2.0f);
            symbol.addRectangle(x + u * 0.25f, y, u * 0.5f, u * 0.36f);
            symbol.addRectangle(x + u * 0.23f, y + u * 0.6f, u * 0.54f, u * 0.4f);
        }
        else if (icon == 4)
        {
            symbol.addCentredArc(x + u * 0.5f, y + u * 0.5f, u * 0.4f, u * 0.4f, 0.0f, 0.6f, 5.6f, true);
            symbol.startNewSubPath(x + u * 0.12f, y); symbol.lineTo(x + u * 0.12f, y + u * 0.34f); symbol.lineTo(x + u * 0.45f, y + u * 0.34f);
        }
        else if (icon == 5)
        {
            for (int i = 0; i < 3; ++i)
            {
                const auto yy = y + u * (0.2f + i * 0.3f);
                symbol.startNewSubPath(x, yy); symbol.lineTo(x + u, yy);
                symbol.addEllipse(x + u * (i == 1 ? 0.6f : 0.25f), yy - 2.0f, 4.0f, 4.0f);
            }
        }
        else
        {
            for (int i = 0; i < 3; ++i)
            {
                const auto yy = y + u * i * 0.26f;
                symbol.startNewSubPath(x, yy + u * 0.24f); symbol.lineTo(x + u * 0.5f, yy);
                symbol.lineTo(x + u, yy + u * 0.24f); symbol.lineTo(x + u * 0.5f, yy + u * 0.48f); symbol.closeSubPath();
            }
        }
        g.setColour(button.findColour(button.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId));
        g.strokePath(symbol, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setFont(juce::FontOptions(juce::jmin(15.0f, button.getHeight() * 0.4f), juce::Font::bold));
        g.drawFittedText(caption, (int) (x + u + 9), 2, button.getWidth() - (int) (x + u + 17), button.getHeight() - 4, juce::Justification::centred, 1);
    }

    void drawAlertBox(juce::Graphics& g, juce::AlertWindow& alert,
                      const juce::Rectangle<int>& textArea, juce::TextLayout& layout) override
    {
        if (!flatUi && (activeUiPalette == 5 || activeUiPalette == 6)) paintBrushedSteel(g, alert.getLocalBounds().toFloat());
        juce::LookAndFeel_V4::drawAlertBox(g, alert, textArea, layout);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
        if (button.getName().startsWith("LIVE_SLOT_"))
        {
            const auto bounds = button.getLocalBounds().toFloat().reduced(1.5f);
            const bool active = button.getProperties()["liveActive"];
            g.setColour(juce::Colour(background).brighter(shouldDrawButtonAsDown ? 0.18f : shouldDrawButtonAsHighlighted ? 0.10f : 0.0f));
            g.fillRoundedRectangle(bounds, 6.0f);
            g.setColour(juce::Colour(active ? onAccent : paletteLine));
            g.drawRoundedRectangle(bounds, 6.0f, active ? 2.0f : 1.0f);
            const float w = (float)button.getWidth(), h = (float)button.getHeight();
            g.setColour(juce::Colour(onAccent));
            g.setFont(juce::FontOptions(juce::jlimit(30.0f, 64.0f, h * 0.27f), juce::Font::bold));
            g.drawText(button.getProperties()["liveNumber"].toString(),
                       juce::Rectangle<float>(12, h * 0.06f, w - 24, h * 0.34f), juce::Justification::centred);
            g.setColour(juce::Colour(active ? yellow : onAccent).withAlpha(active ? 1.0f : 0.65f));
            g.fillRect(juce::Rectangle<float>(18, h * 0.43f, w - 36, active ? 3.0f : 1.0f));
            g.setColour(juce::Colour(text));
            g.setFont(juce::FontOptions(juce::jlimit(17.0f, 28.0f, w * 0.085f), juce::Font::bold));
            g.drawFittedText(button.getProperties()["liveTitle"].toString(),
                            14, (int)(h * 0.49f), (int)w - 28, (int)(h * 0.20f), juce::Justification::centred, 2);
            const auto summary = localizedUiText(button.getProperties()["liveSummary"].toString(),
                                                  activeUiLanguage.load());
            const auto volumes = button.getProperties()["liveVolumes"].toString();
            const auto movingLayers = static_cast<int>(button.getProperties()["liveMovingLayers"]);
            auto summaryBounds = juce::Rectangle<float>(14, volumes.isEmpty() ? h * 0.78f : h * 0.70f,
                                                        w - 28, volumes.isEmpty() ? h * 0.12f : h * 0.08f);
            if (summary.endsWith("CAMADA") || summary.endsWith("CAMADAS")
                || summary.endsWith("LAYER") || summary.endsWith("LAYERS")
                || summary.endsWith("CAPA") || summary.endsWith("CAPAS"))
            {
                const float iconX=w*0.5f-70.0f, iconY=summaryBounds.getCentreY()-7.0f;
                juce::Path layers;
                layers.startNewSubPath(iconX,iconY);
                layers.lineTo(iconX+10,iconY-5);
                layers.lineTo(iconX+20,iconY);
                layers.lineTo(iconX+10,iconY+5);
                layers.closeSubPath();
                for (float offset : { 5.0f,10.0f })
                {
                    layers.startNewSubPath(iconX,iconY+offset);
                    layers.lineTo(iconX+10,iconY+offset+5);
                    layers.lineTo(iconX+20,iconY+offset);
                }
                g.setColour(juce::Colour(onAccent));
                g.strokePath(layers,juce::PathStrokeType(1.3f));
                summaryBounds=juce::Rectangle<float>(w*0.5f-40.0f,summaryBounds.getY(),110.0f,summaryBounds.getHeight());
            }
            g.setColour(juce::Colour(mutedText));
            g.setFont(juce::FontOptions(juce::jlimit(11.0f, 15.0f, h * 0.065f)));
            g.drawText(summary, summaryBounds, juce::Justification::centred);
            if (volumes.isNotEmpty())
            {
                juce::StringArray tokens;
                tokens.addTokens(volumes, " ", "");
                std::vector<int> levels;
                for (const auto& token : tokens)
                    if (token.endsWithChar('%'))
                        levels.push_back(juce::jlimit(0, 100, token.dropLastCharacters(1).getIntValue()));
                const auto count = juce::jmin(8, static_cast<int>(levels.size()));
                if (count > 0)
                {
                    const auto bars = juce::Rectangle<float>(w * 0.18f, h * 0.84f,
                                                              w * 0.64f, h * 0.12f);
                    const auto cellWidth = bars.getWidth() / static_cast<float>(count);
                    for (int layer = 0; layer < count; ++layer)
                    {
                        const auto barWidth = juce::jmin(18.0f, cellWidth * 0.48f);
                        const auto x = bars.getX() + cellWidth * (layer + 0.5f) - barWidth * 0.5f;
                        const auto amount = static_cast<float>(levels[(size_t) layer]) / 100.0f;
                        g.setColour(juce::Colour(0xff253943));
                        g.fillRect(juce::Rectangle<float>(x, bars.getY(), barWidth, bars.getHeight()));
                        const auto isMoving = (movingLayers & (1 << layer)) != 0;
                        g.setColour(juce::Colour(isMoving ? yellow : onAccent));
                        g.fillRect(juce::Rectangle<float>(x, bars.getBottom() - bars.getHeight() * amount,
                                                          barWidth, bars.getHeight() * amount));
                        g.setColour(juce::Colour(text));
                        g.setFont(juce::FontOptions(juce::jlimit(8.0f, 11.0f, h * 0.045f), juce::Font::bold));
                        g.drawText("L" + juce::String(layer + 1),
                                   juce::Rectangle<float>(x - 5.0f, bars.getY() - 14.0f,
                                                          barWidth + 10.0f, 12.0f),
                                   juce::Justification::centred);
                    }
                }
            }
            if (button.hasKeyboardFocus(true))
            {
                g.setColour(juce::Colour(text).withAlpha(0.7f));
                g.drawRoundedRectangle(bounds.reduced(4),4,1);
            }
            return;
        }
        auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        auto colour = backgroundColour;
        if (shouldDrawButtonAsDown) colour = colour.darker(0.12f);
        else if (shouldDrawButtonAsHighlighted) colour = colour.brighter(0.08f);
        const auto isDrumPad = button.getName().startsWith("DRUM_PAD");
        if (flatUi && !isDrumPad)
        {
            // Concept D: flat controls, 1 px outline, 4 px corners.
            const auto edges = button.getConnectedEdgeFlags();
            const bool cutLeft = (edges & juce::Button::ConnectedOnLeft) != 0;
            const bool cutRight = (edges & juce::Button::ConnectedOnRight) != 0;
            juce::Path face;
            face.addRoundedRectangle(bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                                     4.0f, 4.0f, !cutLeft, !cutRight, !cutLeft, !cutRight);
            g.setColour(colour);
            g.fillPath(face);
            const bool lit = colour.getPerceivedBrightness() > 0.45f;
            g.setColour(lit ? colour.brighter(0.15f) : juce::Colour(paletteLine).brighter(shouldDrawButtonAsHighlighted ? 0.25f : 0.0f));
            g.strokePath(face, juce::PathStrokeType(1.0f));
            if (button.hasKeyboardFocus(true))
            {
                g.setColour(juce::Colour(yellow).withAlpha(0.8f));
                g.drawRoundedRectangle(bounds.reduced(1.5f), 3.0f, 1.0f);
            }
            return;
        }
        if (isDrumPad)
        {
            // Give every pad its own colour while keeping the centre visibly
            // illuminated.  This makes the pad grid easier to scan and gives
            // a clear visual response when a pad is pressed.
            const auto centre = bounds.getCentre();
            const auto radiusPoint = juce::Point<float>(bounds.getRight(), bounds.getBottom());
            g.setGradientFill(juce::ColourGradient(colour.darker(0.32f), centre,
                                                   colour.brighter(0.22f), radiusPoint, true));
            g.fillRoundedRectangle(bounds, 8.0f);
        }
        else
        {
            juce::ColourGradient face(colour.brighter(0.16f), bounds.getX(), bounds.getY(),
                                      colour.darker(0.28f), bounds.getX(), bounds.getBottom(), false);
            face.addColour(0.48, colour);
            g.setGradientFill(face);
            g.fillRoundedRectangle(bounds, 7.0f);
            g.setColour(juce::Colour(text).withAlpha(shouldDrawButtonAsDown ? 0.03f : 0.12f));
            g.drawRoundedRectangle(bounds.reduced(2.0f), 5.0f, 0.7f);
        }
        const auto outline = isDrumPad ? colour.brighter(0.35f)
                                       : juce::Colour(onAccent).interpolatedWith(backgroundColour, 0.35f);
        g.setColour(outline.withAlpha(0.28f));
        g.drawRoundedRectangle(bounds.reduced(1.0f), isDrumPad ? 8.0f : 5.0f, 3.0f);
        g.setColour(outline.withAlpha(0.92f));
        g.drawRoundedRectangle(bounds.reduced(0.5f), isDrumPad ? 8.0f : 5.0f, 1.2f);
    }

    void drawComboBox(juce::Graphics& g, int width, int height, bool,
                      int, int, int, int, juce::ComboBox& box) override
    {
        const auto bounds = juce::Rectangle<float>(0, 0, (float) width, (float) height).reduced(0.7f);
        const auto face = box.findColour(juce::ComboBox::backgroundColourId);
        if (flatUi)
        {
            g.setColour(face);
            g.fillRoundedRectangle(bounds, 4.0f);
            g.setColour(box.hasKeyboardFocus(true) ? juce::Colour(onAccent) : box.findColour(juce::ComboBox::outlineColourId));
            g.drawRoundedRectangle(bounds, 4.0f, 1.0f);
            const float fx = width - 12.0f, fy = height * 0.5f;
            juce::Path chevron;
            chevron.startNewSubPath(fx - 3.5f, fy - 1.5f); chevron.lineTo(fx, fy + 2.0f); chevron.lineTo(fx + 3.5f, fy - 1.5f);
            g.setColour(juce::Colour(mutedText).withAlpha(box.isEnabled() ? 1.0f : 0.3f));
            g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            return;
        }
        g.setGradientFill(juce::ColourGradient(face.brighter(0.12f), 0, 0,
                                               face.darker(0.2f), 0, (float) height, false));
        g.fillRoundedRectangle(bounds, 5.0f);
        g.setColour(box.findColour(juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle(bounds, 5.0f, box.hasKeyboardFocus(true) ? 1.8f : 1.0f);
        const float cx = width - 15.0f, cy = height * 0.5f;
        juce::Path arrow;
        arrow.startNewSubPath(cx - 5, cy - 2); arrow.lineTo(cx, cy + 3); arrow.lineTo(cx + 5, cy - 2);
        g.setColour(box.findColour(juce::ComboBox::arrowColourId).withAlpha(box.isEnabled() ? 1.0f : 0.3f));
        g.strokePath(arrow, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float position, float startAngle, float endAngle,
                          juce::Slider&) override
    {
        const auto diameter = static_cast<float>(juce::jmin(width, height)) - 8.0f;
        const auto radius = diameter * 0.5f;
        const auto centre = juce::Point<float>(static_cast<float>(x) + static_cast<float>(width) * 0.5f,
                                               static_cast<float>(y) + static_cast<float>(height) * 0.5f);
        const auto bounds = juce::Rectangle<float>(diameter, diameter).withCentre(centre);
        const auto angle = startAngle + position * (endAngle - startAngle);

        if (flatUi)
        {
            juce::Path flatTrack, flatArc;
            flatTrack.addCentredArc(centre.x, centre.y, radius + 2.0f, radius + 2.0f, 0.0f, startAngle, endAngle, true);
            flatArc.addCentredArc(centre.x, centre.y, radius + 2.0f, radius + 2.0f, 0.0f, startAngle, angle, true);
            g.setColour(juce::Colour(paletteLine));
            g.strokePath(flatTrack, juce::PathStrokeType(2.5f));
            g.setColour(juce::Colour(onAccent));
            g.strokePath(flatArc, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(juce::Colour(panelLight));
            g.fillEllipse(bounds.reduced(2.0f));
            g.setColour(juce::Colour(paletteLine));
            g.drawEllipse(bounds.reduced(2.0f), 1.0f);
            g.setColour(juce::Colour(text));
            g.drawLine(centre.x + std::sin(angle) * radius * 0.30f, centre.y - std::cos(angle) * radius * 0.30f,
                       centre.x + std::sin(angle) * radius * 0.78f, centre.y - std::cos(angle) * radius * 0.78f, 2.0f);
            return;
        }
        g.setColour(juce::Colour(0xff080d11));
        g.fillEllipse(bounds.expanded(3.0f));
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff69747c), bounds.getX(), bounds.getY(),
                                               juce::Colour(0xff171e23), bounds.getRight(), bounds.getBottom(), false));
        g.fillEllipse(bounds);
        g.setColour(juce::Colour(0xff88939a));
        g.drawEllipse(bounds, 1.0f);

        g.setColour(juce::Colour(background).withAlpha(0.8f));
        g.drawEllipse(bounds.reduced(2.0f), 2.0f);
        g.setColour(juce::Colour(text).withAlpha(0.16f));
        g.drawEllipse(bounds.reduced(3.5f), 0.7f);
        juce::Path track;
        track.addCentredArc(centre.x, centre.y, radius + 3.0f, radius + 3.0f,
                           0.0f, startAngle, endAngle, true);
        g.setColour(juce::Colour(onAccent).withAlpha(0.18f));
        g.strokePath(track, juce::PathStrokeType(3.0f));
        juce::Path arc;
        arc.addCentredArc(centre.x, centre.y, radius + 3.0f, radius + 3.0f, 0.0f,
                          startAngle, angle, true);
        g.setColour(juce::Colour(onAccent));
        g.strokePath(arc, juce::PathStrokeType(2.6f, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));

        const auto pointer = juce::Point<float>(centre.x + std::sin(angle) * radius * 0.66f,
                                                centre.y - std::cos(angle) * radius * 0.66f);
        g.setColour(juce::Colour(onAccent));
        g.drawLine(centre.x, centre.y, pointer.x, pointer.y, 2.2f);
        g.fillEllipse(pointer.x - 2.0f, pointer.y - 2.0f, 4.0f, 4.0f);
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        if (style == juce::Slider::LinearHorizontal)
        {
            const auto cy = y + height * 0.5f;
            const auto track = juce::Rectangle<float>((float)x, cy - 3.0f, (float)width, 6.0f);
            g.setColour(juce::Colour(paletteLine)); g.fillRoundedRectangle(track, 3.0f);
            g.setColour(juce::Colour(onAccent));
            g.fillRoundedRectangle(track.withWidth(juce::jlimit(0.0f, (float)width, sliderPos - x)), 3.0f);
            const auto thumb = juce::Rectangle<float>(16.0f, 16.0f).withCentre({sliderPos, cy});
            g.setGradientFill(juce::ColourGradient(juce::Colour(text), thumb.getX(), thumb.getY(),
                                                   juce::Colour(onAccent), thumb.getRight(), thumb.getBottom(), false));
            g.fillEllipse(thumb);
            g.setColour(juce::Colour(background)); g.drawEllipse(thumb, 1.0f);
            return;
        }
        if (style != juce::Slider::LinearVertical)
        {
            LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos,
                                             minSliderPos, maxSliderPos, style, slider);
            return;
        }

        const auto centreX = static_cast<float>(x) + static_cast<float>(width) * 0.48f;
        g.setColour(juce::Colour(0xff080c0f));
        g.fillRoundedRectangle(centreX - 5.0f, static_cast<float>(y + 5), 10.0f,
                               static_cast<float>(height - 10), 2.0f);
        g.setColour(juce::Colour(0xff515b62));
        g.drawVerticalLine(static_cast<int>(centreX), static_cast<float>(y + 7),
                           static_cast<float>(y + height - 7));

        const auto trackBottom = static_cast<float>(y + height - 5);
        g.setColour(juce::Colour(onAccent).withAlpha(slider.isEnabled() ? 0.9f : 0.25f));
        g.fillRoundedRectangle(centreX - 2.0f, sliderPos, 4.0f,
                               juce::jmax(0.0f, trackBottom - sliderPos), 2.0f);
        const auto compactThumb = static_cast<bool>(slider.getProperties()["compactLayerFader"]);
        const auto thumbWidth = compactThumb ? 23.0f : 30.0f;
        const auto thumbHeight = compactThumb ? 16.0f : 22.0f;
        const auto thumb = juce::Rectangle<float>(centreX - thumbWidth * 0.5f,
                                                  sliderPos - thumbHeight * 0.5f,
                                                  thumbWidth, thumbHeight);
        if (flatUi)
            g.setColour(juce::Colour(0xffd3d8dc));
        else
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffeef1f2), thumb.getX(), thumb.getY(),
                                                   juce::Colour(0xff929a9f), thumb.getRight(), thumb.getY(), false));
        g.fillRoundedRectangle(thumb, 1.5f);
        g.setColour(juce::Colour(0xff626b70));
        g.drawRoundedRectangle(thumb, 1.5f, 1.0f);
        g.setColour(juce::Colour(0xff555d62));
        const auto grooveExtent = compactThumb ? 4 : 6;
        for (int offset = -grooveExtent; offset <= grooveExtent; offset += 4)
            g.drawHorizontalLine(static_cast<int>(sliderPos) + offset, thumb.getX() + 3.0f,
                                 thumb.getRight() - 3.0f);
    }
};

ClassicLookAndFeel classicLookAndFeel;

// Concept D: layer editor docked inside the main window (replaces the popup).
// Panels carry a "dockTab" property (0 SOM, 1 ENVELOPE, 2 MIDI, 3 EFEITOS) and
// panels carrying "learnPanel" are only shown while MIDI LEARN mode is on.
class InspectorDock final : public juce::Component
{
public:
    InspectorDock(const juce::String& heading, std::vector<juce::Component*> editorPanels,
                  std::function<void()> onClose)
        : title(heading)
    {
        setup(std::move(onClose));
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        for (auto* panelComponent : editorPanels)
        {
            panels.add(panelComponent);
            panelTab.push_back(juce::jlimit(0, 5, (int) panelComponent->getProperties().getWithDefault("dockTab", 0)));
            content.addAndMakeVisible(panelComponent);
            fitToHeight = fitToHeight || static_cast<bool>(panelComponent->getProperties().getWithDefault("dockFit", false));
        }
        for (int tab = 0; tab < 6; ++tab)
            if (std::find(panelTab.begin(), panelTab.end(), tab) != panelTab.end())
                usedTabs.push_back(tab);
        if (usedTabs.size() > 1)
        {
            static const char* names[] = { "SOM", "ENVELOPE", "MIDI", "EFEITOS", "VELOCITY", "OPERADORES" };
            for (size_t k = 0; k < usedTabs.size(); ++k)
            {
                auto* button = tabButtons.add(new juce::TextButton(names[usedTabs[k]]));
                const int edges = (k > 0 ? juce::Button::ConnectedOnLeft : 0)
                                | (k + 1 < usedTabs.size() ? juce::Button::ConnectedOnRight : 0);
                button->setConnectedEdges(edges);
                const int tabValue = usedTabs[k];
                button->onClick = [this, tabValue]
                {
                    if (inSub) leaveSubPage();
                    activeTab = tabValue;
                    resized();
                    if (onTabSelected)
                    {
                        const juce::Component::SafePointer<juce::Component> safeDock(this);
                        juce::MessageManager::callAsync([this, safeDock, tabValue]
                        {
                            if (safeDock != nullptr && onTabSelected) onTabSelected(tabValue);
                        });
                    }
                };
                addAndMakeVisible(button);
            }
            activeTab = usedTabs.front();
        }
        else if (!usedTabs.empty())
            activeTab = usedTabs.front();
    }

    // Fixed-design content (Hammond, Nord Organ) scaled to fit the free area.
    InspectorDock(const juce::String& heading, juce::Component* fixedContent, std::function<void()> onClose)
        : title(heading), scaled(fixedContent)
    {
        setup(std::move(onClose));
        designWidth = juce::jmax(1, fixedContent->getWidth());
        designHeight = juce::jmax(1, fixedContent->getHeight());
        ownedScaled.reset(fixedContent);
        addAndMakeVisible(fixedContent);
    }

    ~InspectorDock() override { setLookAndFeel(nullptr); }

    void setResetAction(std::function<void()> action)
    {
        resetButton.setButtonText("RESET");
        resetButton.setTooltip(juce::String::fromUTF8("Restaurar esta layer ao padrão"));
        resetButton.onClick = std::move(action);
        addAndMakeVisible(resetButton);
        resized();
    }

    void setLearnShown(bool shown)
    {
        learnShown = shown;
        resized();
    }

    // Secondary editors (ADSR, reverb, EQ ...) replace the tab content, with a back button.
    std::function<void(int)> onTabSelected;

    void setSubPage(const juce::String& heading, std::vector<juce::Component*> comps)
    {
        subPanels.clear();
        subRow = !comps.empty() && static_cast<bool>(comps.front()->getProperties().getWithDefault("dockRow", false));
        for (auto* c : comps)
        {
            subPanels.add(c);
            content.addAndMakeVisible(c);
        }
        inSub = true;
        subTitle = heading;
        backButton.setVisible(true);
        if (scaled != nullptr) scaled->setVisible(false);
        resized();
        repaint();
    }

    // Heading as drawn in the dock header ("Instrument" or "Instrument · REVERB"), used by the on-screen MIDI readout.
    juce::String headingText() const
    {
        const auto first = localizedUiText(title, activeUiLanguage.load());
        return inSub ? first + juce::String::fromUTF8(" \xc2\xb7 ") + localizedUiText(subTitle, activeUiLanguage.load()) : first;
    }

    void leaveSubPage()
    {
        subPanels.clear();
        inSub = false;
        backButton.setVisible(false);
        if (scaled != nullptr) scaled->setVisible(true);
        resized();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(panel));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        g.setColour(juce::Colour(paletteLine));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 4.0f, 1.0f);
        g.setColour(juce::Colour(onAccent));
        g.fillRect(juce::Rectangle<float>(1.0f, 6.0f, 3.0f, 16.0f));
        g.setColour(juce::Colour(text));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(inSub ? title + juce::String::fromUTF8(" · ") + subTitle : title, 14, 0, getWidth() - 280, headerHeight, juce::Justification::centredLeft);
        g.setColour(juce::Colour(paletteLine));
        g.drawHorizontalLine(headerHeight - 1, 0.0f, (float) getWidth());
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto header = area.removeFromTop(headerHeight);
        closeButton.setBounds(header.removeFromRight(86).reduced(4, 3));
        resetButton.setBounds(header.removeFromRight(72).reduced(4, 3));
        backButton.setBounds(header.removeFromRight(120).reduced(4, 3));
        viewport.setVisible(scaled == nullptr || inSub);
        if (scaled != nullptr && !inSub)
        {
            const auto fit = juce::jmin(1.0f, (float) area.getWidth() / (float) designWidth,
                                        (float) area.getHeight() / (float) designHeight);
            scaled->setTransform({});
            scaled->setBounds(0, 0, designWidth, designHeight);
            scaled->setTransform(juce::AffineTransform::scale(fit).translated(
                (float) area.getX() + ((float) area.getWidth() - (float) designWidth * fit) * 0.5f,
                (float) area.getY() + ((float) area.getHeight() - (float) designHeight * fit) * 0.5f));
            return;
        }
        if (!tabButtons.isEmpty())
        {
            auto tabRow = area.removeFromTop(32).reduced(8, 4);
            for (int k = 0; k < tabButtons.size(); ++k)
            {
                auto* button = tabButtons[k];
                button->setBounds(tabRow.removeFromLeft(112));
                const bool on = usedTabs[(size_t) k] == activeTab;
                setButtonColourIfChanged(*button, juce::TextButton::buttonColourId, juce::Colour(on ? onAccent : panelLight));
                setButtonColourIfChanged(*button, juce::TextButton::textColourOffId, juce::Colour(on ? background : text));
            }
        }
        viewport.setBounds(area);
        layoutPanels(area.getWidth() - viewport.getScrollBarThickness());
    }

private:
    static constexpr int headerHeight = 28;
    static constexpr int gap = 8;

    void setup(std::function<void()> onClose)
    {
        setLookAndFeel(&classicLookAndFeel);
        closeButton.setButtonText(juce::String::fromUTF8("FECHAR"));
        closeButton.onClick = std::move(onClose);
        addAndMakeVisible(closeButton);
        backButton.setButtonText(juce::String::fromUTF8("FECHAR EDITOR"));
        backButton.onClick = [this] { leaveSubPage(); };
        addChildComponent(backButton);
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
    }

    static void applyLearnVisibility(juce::Component& parent, bool shown)
    {
        for (auto* child : parent.getChildren())
        {
            if (static_cast<bool>(child->getProperties().getWithDefault("learnPanel", false)))
            {
                if (child->isVisible() != shown)
                {
                    child->setVisible(shown);
                    if (auto* owner = child->getParentComponent()) owner->resized();
                }
            }
            else
                applyLearnVisibility(*child, shown);
        }
    }

    void layoutPanels(int width)
    {
        content.setTransform({});
        viewport.setScrollBarsShown(true, false);
        const int y = layoutPanelsInner(width);
        const int viewH = viewport.getHeight();
        if (fitToHeight && scaled == nullptr && viewH > 0 && y > viewH)
        {
            // Keep the whole page visible: scale the content down to the free
            // height instead of scrolling (used by the DX7 page).
            const float factor = juce::jmax(0.6f, (float) viewH / (float) y);
            viewport.setScrollBarsShown(false, false);
            content.setTransform(juce::AffineTransform::scale(factor));
            const int inner = layoutPanelsInner(juce::roundToInt((float) (width + viewport.getScrollBarThickness()) / factor));
            content.setSize(content.getWidth(), juce::jmax(inner, juce::roundToInt((float) viewH / factor)));
        }
    }

    int layoutPanelsInner(int width)
    {
        const auto columnWidth = width - gap * 2;
        int y = gap;
        content.cards.clear();
        for (int i = 0; i < panels.size(); ++i)
        {
            auto* c = panels[i];
            const bool shown = scaled == nullptr && panelTab[(size_t) i] == activeTab;
            c->setVisible(shown);
            if (!shown) continue;
            c->setBounds(gap, y, columnWidth, c->getHeight());
            content.cards.push_back(c->getBounds());
            y += c->getHeight() + gap;
            applyLearnVisibility(*c, learnShown);
        }
        if (subRow && subPanels.size() > 0)
        {
            const int n = subPanels.size();
            const int each = (columnWidth - gap * (n - 1)) / n;
            int rowHeight = 0;
            for (auto* c : subPanels) rowHeight = juce::jmax(rowHeight, c->getHeight());
            for (int k = 0; k < n; ++k)
            {
                auto* c = subPanels[k];
                c->setVisible(true);
                c->setBounds(gap + k * (each + gap), y, each, rowHeight);
                content.cards.push_back(c->getBounds());
            }
            y += rowHeight + gap;
        }
        else
        for (auto* c : subPanels)
        {
            c->setVisible(true);
            c->setBounds(gap, y, columnWidth, c->getHeight());
            content.cards.push_back(c->getBounds());
            y += c->getHeight() + gap;
        }
        content.setSize(width, y);
        content.repaint();
        return y;
    }

    struct Content final : public juce::Component
    {
        void paint(juce::Graphics& g) override
        {
            for (const auto& r : cards)
                paintControlCard(g, r.toFloat().expanded(3.0f, 2.0f));
        }
        std::vector<juce::Rectangle<int>> cards;
    };

    juce::String title;
    juce::Component* scaled = nullptr;
    std::unique_ptr<juce::Component> ownedScaled;
    int designWidth = 1, designHeight = 1;
    juce::TextButton closeButton;
    juce::TextButton resetButton;
    juce::TextButton backButton;
    juce::OwnedArray<juce::Component> subPanels;
    bool inSub = false;
    bool subRow = false;
    juce::String subTitle;
    juce::Viewport viewport;
    Content content;
    juce::Array<juce::Component*> panels;
    std::vector<int> panelTab;
    std::vector<int> usedTabs;
    juce::OwnedArray<juce::TextButton> tabButtons;
    int activeTab = 0;
    bool learnShown = false;
    bool fitToHeight = false;
};

template <typename Callback, typename Dialog>
static bool dockSubAlert(Callback& callback, Dialog* dialog, const juce::String& title)
{
    if (!callback || !callback({}, {}, -1, false)) return false;
    std::vector<juce::Component*> subPanels;
    while (dialog->getNumCustomComponents() > 0)
    {
        subPanels.push_back(dialog->getCustomComponent(0));
        dialog->removeCustomComponent(0);
    }
    delete dialog;
    callback(title, std::move(subPanels), -1, false);
    return true;
}

template <typename Callback, typename Dialog>
static bool dockAlertPanels(Callback& callback, Dialog* dialog, const juce::String& title, int width,
                            std::initializer_list<int> tabs = {})
{
    if (!callback || !callback({}, {}, 600, false)) return false;
    std::vector<juce::Component*> dockedPanels;
    while (dialog->getNumCustomComponents() > 0)
    {
        dockedPanels.push_back(dialog->getCustomComponent(0));
        dialog->removeCustomComponent(0);
    }
    delete dialog;
    if (tabs.size() == dockedPanels.size())
    {
        size_t k = 0;
        for (const auto tab : tabs) dockedPanels[k++]->getProperties().set("dockTab", tab);
    }
    callback(title, std::move(dockedPanels), width, false);
    return true;
}

struct KnobEditorSpec
{
    const char* label;
    float value;
    float minimum;
    float maximum;
    float interval;
    int decimals;
};

// Let the OS provide the title bar and close control: traffic lights on macOS,
// standard caption buttons on Windows. Keep modal cleanup unchanged.
class LayerEditorWindow final : public juce::AlertWindow
{
public:
    LayerEditorWindow(const juce::String& title, const juce::String& message,
                      juce::MessageBoxIconType icon)
        : juce::AlertWindow(localizedUiText(title, activeUiLanguage.load()),
                            localizedUiText(message, activeUiLanguage.load()), icon),
          sourceTitle(title), sourceMessage(message)
    {
        setUsingNativeTitleBar(true);
        // New dialogs should start in the selected palette, including their
        // JUCE-drawn background and frame (not only the embedded controls).
        applyUiSkinToComponentTree(*this, uiPalettes[(size_t) activeUiPalette]);
    }

    void paint(juce::Graphics& g) override
    {
        juce::AlertWindow::paint(g);
        const auto ribbonWidth = juce::jmin(150.0f, getWidth() * 0.17f);
        paintHeaderRibbon(g, { 8.0f, 8.0f, ribbonWidth, 60.0f });
        paintHeaderRibbon(g, { getWidth() - ribbonWidth - 8.0f, 8.0f, ribbonWidth, 60.0f });
        if (sourceTitle == "DX7")
            drawCategoryArtwork(g, { getWidth() - 160, 8, 144, 55 }, "DX7", juce::Colour(onAccent));
        for (int i = 0; i < getNumCustomComponents(); ++i)
            if (auto* child = getCustomComponent(i))
                paintControlCard(g, child->getBoundsInParent().toFloat().expanded(3.0f, 2.0f));
    }

    void userTriedToCloseWindow() override { exitModalState(0); }

    const juce::String& title() const noexcept { return sourceTitle; }
    int midiLayer = -1;

    void applyLanguage()
    {
        setName(localizedUiText(sourceTitle, activeUiLanguage.load()));
        setMessage(localizedUiText(sourceMessage, activeUiLanguage.load()));
        applyUiLanguageToComponentTree(*this, activeUiLanguage.load());
    }

    void visibilityChanged() override
    {
        if (isVisible()) applyLanguage();
        if (customLayoutFitted) fitCustomComponentsVertically();
    }

    void fitWithinApp(juce::Component* owner)
    {
        if (owner == nullptr) return;
        const auto* topLevel = owner->getTopLevelComponent();
        if (topLevel == nullptr) return;
        const auto appBounds = topLevel->getScreenBounds();
        if (appBounds.isEmpty()) return;
        const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(appBounds);
        const auto available = display != nullptr ? appBounds.getIntersection(display->userArea) : appBounds;
        const auto maxWidth = juce::jmax(320, available.getWidth() - 16);
        const auto maxHeight = juce::jmax(280, available.getHeight() - 16);
        const auto desiredWidth = getWidth();
        const auto desiredHeight = getHeight();
        // Editors are laid out to fit the 13-inch app window. Never replace
        // their controls with a scrollable viewport when space is tight.
        const auto width = juce::jmin(desiredWidth, maxWidth);
        const auto height = juce::jmin(desiredHeight, maxHeight);
        setSize(width, height);
        setTopLeftPosition(juce::jlimit(available.getX(), available.getRight() - width,
                                        appBounds.getCentreX() - width / 2),
                           juce::jlimit(available.getY(), available.getBottom() - height,
                                        appBounds.getCentreY() - height / 2));
        // AlertWindow may become visible before callers finish adding custom
        // controls. Translate again now, when the complete dialog tree exists.
        applyLanguage();
    }

    void fitCustomComponentsVertically()
    {
        const auto count = getNumCustomComponents();
        if (count < 2) return;

        const auto* first = getCustomComponent(0);
        if (first == nullptr) return;
        if (!customLayoutFitted) preferredContentTop = first->getY();
        customLayoutFitted = true;
        int contentHeight = 0;
        for (int i = 0; i < count; ++i)
            if (const auto* component = getCustomComponent(i))
                contentHeight += component->getHeight();

        // Fit the complete panels, including the footer, after JUCE has laid
        // out the title/message. Short windows need scaling as well as gaps.
        const auto available = juce::jmax(1, getHeight() - 10 - preferredContentTop);
        const auto gap = juce::jlimit(2, 10, (available - contentHeight) / (count - 1));
        const auto scale = juce::jmin(1.0f,
            static_cast<float>(juce::jmax(1, available - gap * (count - 1)))
                / static_cast<float>(juce::jmax(1, contentHeight)));
        float y = static_cast<float>(preferredContentTop);
        for (int i = 0; i < count; ++i)
            if (auto* component = getCustomComponent(i))
            {
                const auto x = juce::roundToInt((getWidth() - component->getWidth() * scale) * 0.5f);
                const auto top = juce::roundToInt(y);
                component->setTopLeftPosition(x, top);
                component->setTransform(juce::AffineTransform::scale(scale).translated(
                    x * (1.0f - scale), top * (1.0f - scale)));
                y += component->getHeight() * scale + gap;
            }
    }

    void resized() override
    {
        juce::AlertWindow::resized();
        // JUCE applies platform-dependent margins to AlertWindow content.
        // Re-centre every custom panel so macOS and Windows stay aligned.
        for (int i = 0; i < getNumCustomComponents(); ++i)
            if (auto* component = getCustomComponent(i))
            {
                auto bounds = component->getBounds();
                bounds.setX((getWidth() - bounds.getWidth()) / 2);
                component->setBounds(bounds);
            }
        if (customLayoutFitted) fitCustomComponentsVertically();
    }
private:
    juce::String sourceTitle, sourceMessage;
    bool customLayoutFitted = false;
    int preferredContentTop = 0;
};

class KnobEditorPanel final : public juce::Component
{
public:
    KnobEditorPanel(std::initializer_list<KnobEditorSpec> specifications, int requestedColumns)
        : columns(juce::jmax(1, requestedColumns))
    {
        for (const auto& specification : specifications)
        {
            auto* label = labels.add(new juce::Label());
            label->setText(specification.label, juce::dontSendNotification);
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            label->setFont(juce::FontOptions(11.0f, juce::Font::bold));
            addAndMakeVisible(label);

            auto* knob = knobs.add(new juce::Slider());
            knob->setName(specification.label);   // caption used by the on-screen MIDI readout
            knob->setRange(specification.minimum, specification.maximum, specification.interval);
            knob->setValue(specification.value, juce::dontSendNotification);
            knob->setNumDecimalPlacesToDisplay(specification.decimals);
            knob->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            knob->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 20);
            knob->setLookAndFeel(&classicLookAndFeel);
            knob->setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(onAccent));
            addAndMakeVisible(knob);
        }

        const auto rows = juce::jmax(1, (knobs.size() + columns - 1) / columns);
        setSize(columns * 126, rows * 124);
    }

    void paint(juce::Graphics& g) override
    {
        if (externalLayout) return;
        const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(juce::Colour(background).withAlpha(0.35f));
        g.fillRoundedRectangle(bounds, 10.0f);
        g.setColour(juce::Colour(onAccent).withAlpha(0.45f));
        g.drawRoundedRectangle(bounds, 10.0f, 1.0f);
        for (int column = 1; column < columns; ++column)
        {
            const auto x = getWidth() * column / columns;
            g.setColour(juce::Colour(paletteLine).withAlpha(0.6f));
            g.drawVerticalLine(x, 16.0f, (float) getHeight() - 16.0f);
        }
    }

    void useAnalogHardwareLayout(bool shouldUse) { analogHardwareLayout = shouldUse; resized(); }
    // The owner positions every slider and label itself and paints the backdrop.
    void useExternalLayout(bool shouldUse) { externalLayout = shouldUse; }
    juce::Slider& sliderAt(int item) { return *knobs[item]; }
    juce::Label& labelAt(int item) { return *labels[item]; }
    void useCompactGrid(bool shouldUse) { compactGrid = shouldUse; resized(); }
    void useDenseGrid(bool shouldUse) { denseGrid = shouldUse; resized(); }

    float value(int item) const
    {
        return juce::isPositiveAndBelow(item, knobs.size()) ? (float) knobs[item]->getValue() : 0.0f;
    }

    void setValue(int item, float newValue)
    {
        if (juce::isPositiveAndBelow(item, knobs.size()))
            knobs[item]->setValue(newValue, juce::dontSendNotification);
    }

    void setItemProperty(int item, const char* name, const juce::String& value)
    {
        if (juce::isPositiveAndBelow(item, knobs.size())) knobs[item]->getProperties().set(name, value);
    }

    void setOnValueChange(std::function<void()> callback)
    {
        onValueChange = std::move(callback);
        for (auto* knob : knobs)
            knob->onValueChange = [this] { if (onValueChange) onValueChange(); };
    }

    void bindParameter(int item, juce::AudioProcessorValueTreeState& state, const juce::String& id)
    {
        attachments.add(new juce::AudioProcessorValueTreeState::SliderAttachment(state, id, *knobs[item]));
    }

    void resized() override
    {
        if (externalLayout) return;
        if (denseGrid)
        {
            const auto cellWidth = getWidth() / columns;
            const auto rows = juce::jmax(1, (knobs.size() + columns - 1) / columns);
            const auto rowHeight = getHeight() / rows;
            for (int item = 0; item < knobs.size(); ++item)
            {
                auto cell = juce::Rectangle<int>((item % columns) * cellWidth,
                                                 (item / columns) * rowHeight,
                                                 cellWidth, rowHeight).reduced(3, 1);
                labels[item]->setBounds(cell.removeFromTop(14));
                knobs[item]->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 58, 17);
                knobs[item]->setBounds(cell);
            }
            return;
        }
        if (compactGrid)
        {
            const auto cellWidth = getWidth() / juce::jmax(1, columns);
            for (int item = 0; item < knobs.size(); ++item)
            {
                auto cell = juce::Rectangle<int>((item % columns) * cellWidth, 0,
                                                 cellWidth, getHeight()).reduced(2, 1);
                labels[item]->setBounds(cell.removeFromTop(13));
                knobs[item]->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 42, 16);
                knobs[item]->setBounds(cell.reduced(1, 0));
            }
            return;
        }

        if (analogHardwareLayout && knobs.size() == 19)
        {
            // Keep every label and knob inside a predictable three-row grid.
            // The old hand-written coordinates assumed a 1000px panel and
            // overlapped when the editor was resized by JUCE on smaller Macs.
            constexpr int gridColumns = 5;
            const auto cellWidth = getWidth() / gridColumns;
            // Compact four-row grid matching the reference editor.
            const auto rowHeight = juce::jmax(54, getHeight() / 4);
            for (int item = 0; item < knobs.size(); ++item)
            {
                const auto column = item % gridColumns;
                const auto row = item / gridColumns;
                auto cell = juce::Rectangle<int>(column * cellWidth, row * rowHeight,
                                                 cellWidth, rowHeight).reduced(4, 2);
                labels[item]->setBounds(cell.removeFromTop(17));
                knobs[item]->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 58, 18);
                knobs[item]->setBounds(cell.reduced(3, 1));
            }
            return;
        }

        const auto cellWidth = getWidth() / columns;
        const auto rowCount = juce::jmax(1, (knobs.size() + columns - 1) / columns);
        const auto rowHeight = getHeight() / rowCount;
        for (int item = 0; item < knobs.size(); ++item)
        {
            const auto column = item % columns;
            const auto row = item / columns;
            auto cell = juce::Rectangle<int>(column * cellWidth, row * rowHeight, cellWidth, rowHeight).reduced(5, 2);
            labels[item]->setBounds(cell.removeFromTop(21));
            knobs[item]->setBounds(cell.reduced(2, 0));
        }
    }

private:
    int columns = 1;
    bool analogHardwareLayout = false;
    bool externalLayout = false;
    bool compactGrid = false;
    bool denseGrid = false;
    std::function<void()> onValueChange;
    juce::OwnedArray<juce::Label> labels;
    juce::OwnedArray<juce::Slider> knobs;
    // Disconnect listeners before their sliders are destroyed.
    juce::OwnedArray<juce::AudioProcessorValueTreeState::SliderAttachment> attachments;
};

struct AdsrPresetDefinition
{
    const char* name;
    std::array<float, 4> values; // Attack, Decay, Sustain, Release
};

static constexpr std::array<AdsrPresetDefinition, 6> factoryAdsrPresets {{
    { "PIANO NATURAL", { 0.0f, 0.0f, 100.0f, 19.0f } },
    { "PIANO SUAVE", { 4.0f, 260.0f, 72.0f, 28.0f } },
    { "PLUCK / STACCATO", { 0.0f, 220.0f, 0.0f, 5.0f } },
    { "ORGAO", { 0.0f, 0.0f, 100.0f, 5.0f } },
    { "STRINGS / CORDAS", { 24.0f, 700.0f, 82.0f, 48.0f } },
    { "PAD AMBIENTE", { 62.0f, 1800.0f, 78.0f, 78.0f } }
}};

class AdsrPresetPanel final : public juce::Component
{
public:
    AdsrPresetPanel(juce::AudioProcessorValueTreeState& parameterState,
                    juce::String parameterPrefix,
                    std::function<void(const std::array<float, 4>&)> valuesApplied)
        : state(parameterState), prefix(std::move(parameterPrefix)),
          onValuesApplied(std::move(valuesApplied))
    {
        presets.addItem("ESCOLHER PRESET", 1);
        for (size_t i = 0; i < factoryAdsrPresets.size(); ++i)
            presets.addItem(factoryAdsrPresets[i].name, (int) i + 2);
        presets.setSelectedId(1, juce::dontSendNotification);
        presets.onChange = [this]
        {
            const auto index = presets.getSelectedId() - 2;
            if (juce::isPositiveAndBelow(index, (int) factoryAdsrPresets.size()))
                applyValues(factoryAdsrPresets[(size_t) index].values);
        };
        addAndMakeVisible(presets);

        flatButton(saveButton);
        flatButton(loadButton);
        saveButton.onClick = [this] { savePreset(); };
        loadButton.onClick = [this] { loadPreset(); };
        addAndMakeVisible(saveButton);
        addAndMakeVisible(loadButton);
        setSize(720, 42);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced(2, 1);
        presets.setBounds(row.removeFromLeft(270).reduced(2));
        saveButton.setBounds(row.removeFromLeft(220).reduced(2));
        loadButton.setBounds(row.reduced(2));
    }

private:
    static constexpr std::array<const char*, 4> parameterSuffixes {
        "Attack", "Decay", "SustainLevel", "Release"
    };

    static constexpr std::array<float, 4> minimumValues { 0.0f, 0.0f, 0.0f, 0.0f };
    static constexpr std::array<float, 4> maximumValues { 100.0f, 5000.0f, 100.0f, 100.0f };

    static juce::File presetDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Classic Player").getChildFile("ADSR Presets");
    }

    void applyValues(const std::array<float, 4>& requestedValues)
    {
        auto values = requestedValues;
        for (size_t i = 0; i < values.size(); ++i)
        {
            values[i] = juce::jlimit(minimumValues[i], maximumValues[i], values[i]);
            if (auto* parameter = state.getParameter(prefix + parameterSuffixes[i]))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(values[i]));
        }
        if (onValuesApplied) onValuesApplied(values);
    }

    std::array<float, 4> currentValues() const
    {
        std::array<float, 4> values {};
        for (size_t i = 0; i < values.size(); ++i)
            if (const auto* parameter = state.getRawParameterValue(prefix + parameterSuffixes[i]))
                values[i] = parameter->load(std::memory_order_relaxed);
        return values;
    }

    void savePreset()
    {
        presetDirectory().createDirectory();
        chooser = std::make_unique<juce::FileChooser>(
            localizedUiText("Salvar configuracao ADSR", activeUiLanguage.load()),
            presetDirectory().getChildFile("Classic Player ADSR.ckadsr"), "*.ckadsr");
        const juce::Component::SafePointer<AdsrPresetPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
            [safe](const juce::FileChooser& selected)
            {
                if (safe == nullptr || selected.getResult() == juce::File{}) return;
                auto destination = selected.getResult();
                if (destination.getFileExtension().toLowerCase() != ".ckadsr")
                    destination = destination.withFileExtension(".ckadsr");

                juce::ValueTree preset("ClassicPlayerAdsrPreset");
                preset.setProperty("format", 1, nullptr);
                const auto values = safe->currentValues();
                for (size_t i = 0; i < values.size(); ++i)
                    preset.setProperty(parameterSuffixes[i], values[i], nullptr);
                const auto xml = preset.createXml();
                const auto saved = xml != nullptr && destination.replaceWithText(xml->toString());
                juce::AlertWindow::showMessageBoxAsync(
                    saved ? juce::MessageBoxIconType::InfoIcon : juce::MessageBoxIconType::WarningIcon,
                    localizedUiText(saved ? "Configuracao ADSR salva"
                                          : "Falha ao salvar configuracao ADSR", activeUiLanguage.load()),
                    saved ? destination.getFullPathName()
                          : juce::String::fromUTF8("Nao foi possivel gravar o arquivo."));
            });
    }

    void loadPreset()
    {
        chooser = std::make_unique<juce::FileChooser>(
            localizedUiText("Carregar configuracao ADSR", activeUiLanguage.load()),
            presetDirectory(), "*.ckadsr");
        const juce::Component::SafePointer<AdsrPresetPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode
                           | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& selected)
            {
   #if JUCE_ANDROID
                if (safe == nullptr || androidChooserInput(selected) == juce::File{}) return;
   #else
                if (safe == nullptr || selected.getResult() == juce::File{}) return;
   #endif
   #if JUCE_ANDROID
                const auto xml = juce::XmlDocument::parse(androidChooserInput(selected));
   #else
                const auto xml = juce::XmlDocument::parse(selected.getResult());
   #endif
                if (xml == nullptr)
                {
                    safe->showInvalidPreset();
                    return;
                }
                const auto preset = juce::ValueTree::fromXml(*xml);
                if (!preset.hasType("ClassicPlayerAdsrPreset")
                    || (int) preset.getProperty("format", 0) != 1)
                {
                    safe->showInvalidPreset();
                    return;
                }

                std::array<float, 4> values {};
                for (size_t i = 0; i < values.size(); ++i)
                {
                    const auto propertyName = juce::Identifier(parameterSuffixes[i]);
                    if (!preset.hasProperty(propertyName))
                    {
                        safe->showInvalidPreset();
                        return;
                    }
                    values[i] = (float) preset.getProperty(propertyName);
                    if (!std::isfinite(values[i]))
                    {
                        safe->showInvalidPreset();
                        return;
                    }
                }
                safe->applyValues(values);
                safe->presets.setSelectedId(1, juce::dontSendNotification);
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::InfoIcon,
                    localizedUiText("Configuracao ADSR carregada", activeUiLanguage.load()),
   #if JUCE_ANDROID
                    androidChooserInput(selected).getFileName());
   #else
                    selected.getResult().getFileName());
   #endif
            });
    }

    void showInvalidPreset()
    {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            localizedUiText("Falha ao carregar configuracao ADSR", activeUiLanguage.load()),
            localizedUiText("Arquivo de configuracao ADSR invalido.", activeUiLanguage.load()));
    }

    juce::AudioProcessorValueTreeState& state;
    juce::String prefix;
    std::function<void(const std::array<float, 4>&)> onValuesApplied;
    juce::ComboBox presets;
    juce::TextButton saveButton { "SALVAR CONFIG" }, loadButton { "CARREGAR CONFIG" };
    std::unique_ptr<juce::FileChooser> chooser;
};

class AdsrEnvelopeGraph final : public juce::Component, private juce::Timer
{
public:
    AdsrEnvelopeGraph(std::atomic<float>* attackParameter,
                      std::atomic<float>* decayParameter,
                      std::atomic<float>* sustainParameter,
                      std::atomic<float>* releaseParameter)
        : attack(attackParameter), decay(decayParameter), sustain(sustainParameter),
          release(releaseParameter)
    {
        setSize(720, 230);
        startTimerHz(15);
    }

    ~AdsrEnvelopeGraph() override { stopTimer(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(panel));
        g.setColour(juce::Colour(text));
        g.setFont(juce::FontOptions(19.0f, juce::Font::bold));
        g.drawText(localizedUiText("Gráfico do Ciclo ADSR", activeUiLanguage.load()),
                   14, 2, getWidth() - 28, 27, juce::Justification::centredLeft);

        const auto attackValue = read(attack, 5.0f);
        const auto decayValue = read(decay, 0.0f);
        const auto sustainValue = juce::jlimit(0.0f, 100.0f, read(sustain, 100.0f));
        const auto releaseValue = read(release, 50.0f);

        auto plot = getLocalBounds().toFloat().reduced(14.0f, 0.0f);
        plot.setY(39.0f);
        plot.setHeight(juce::jmax(60.0f, static_cast<float>(getHeight()) - 91.0f));
        plot.removeFromLeft(61.0f);
        plot.removeFromRight(20.0f);

        const auto attackSeconds = attackValue <= 50.0f
            ? static_cast<double>(attackValue) * 0.001
            : 0.05 * std::pow(40.0, static_cast<double>(attackValue - 50.0f) / 50.0);
        const auto releaseSeconds = releaseValue <= 50.0f
            ? juce::jmax(0.005, static_cast<double>(releaseValue) * 0.01)
            : 0.5 * std::pow(20.0, static_cast<double>(releaseValue - 50.0f) / 50.0);

        // Keep all four stages visible while letting longer settings occupy
        // more of the timeline. Sustain is shown as a held key interval.
        const std::array<double, 4> weights {
            0.8 + 0.5 * std::sqrt(juce::jmax(0.0, attackSeconds)),
            0.8 + 0.5 * std::sqrt(juce::jmax(0.0, static_cast<double>(decayValue) * 0.001)),
            2.3,
            0.8 + 0.35 * std::sqrt(juce::jmax(0.0, releaseSeconds))
        };
        const auto weightTotal = weights[0] + weights[1] + weights[2] + weights[3];
        const auto usableWidth = plot.getWidth();
        const auto x0 = plot.getX();
        const auto x1 = x0 + usableWidth * static_cast<float>(weights[0] / weightTotal);
        const auto x2 = x1 + usableWidth * static_cast<float>(weights[1] / weightTotal);
        const auto x3 = x2 + usableWidth * static_cast<float>(weights[2] / weightTotal);
        const auto x4 = plot.getRight();
        const auto yTop = plot.getY();
        const auto yBottom = plot.getBottom();
        const auto ySustain = yBottom - (sustainValue * 0.01f) * plot.getHeight();

        const auto grid = juce::Colour(paletteLine).withAlpha(0.54f);
        drawDashed(g, { plot.getX(), yTop }, { plot.getRight(), yTop }, grid);
        drawDashed(g, { plot.getX(), ySustain }, { plot.getRight(), ySustain }, grid);
        g.setColour(juce::Colour(paletteLine).withAlpha(0.8f));
        g.drawHorizontalLine(juce::roundToInt(yBottom), plot.getX(), plot.getRight());
        for (const auto x : { x1, x2, x3 })
            drawDashed(g, { x, yTop }, { x, yBottom }, grid);

        g.setFont(juce::FontOptions(10.0f));
        g.setColour(juce::Colour(mutedText));
        g.drawText(localizedUiText("100%", activeUiLanguage.load()), 0,
                   juce::roundToInt(yTop - 7.0f), juce::roundToInt(plot.getX() - 8.0f), 14,
                   juce::Justification::centredRight);
        g.drawText(localizedUiText("Sustain", activeUiLanguage.load()), 0,
                   juce::roundToInt(ySustain - 7.0f), juce::roundToInt(plot.getX() - 8.0f), 14,
                   juce::Justification::centredRight);
        g.drawText(localizedUiText("0%", activeUiLanguage.load()), 0,
                   juce::roundToInt(yBottom - 7.0f), juce::roundToInt(plot.getX() - 8.0f), 14,
                   juce::Justification::centredRight);

        juce::Path envelope;
        envelope.startNewSubPath(x0, yBottom);
        envelope.lineTo(x1, yTop);
        envelope.lineTo(x2, ySustain);
        envelope.lineTo(x3, ySustain);
        envelope.lineTo(x4, yBottom);
        auto filled = envelope;
        filled.closeSubPath();
        g.setGradientFill(juce::ColourGradient(juce::Colour(onAccent).withAlpha(0.25f), x0, yTop,
                                               juce::Colour(onAccent).withAlpha(0.01f), x0, yBottom, false));
        g.fillPath(filled);
        g.setColour(juce::Colour(onAccent));
        g.strokePath(envelope, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));

        drawMarker(g, { x1, yTop }, juce::Colour(0xffff493f));
        drawMarker(g, { x2, ySustain }, juce::Colour(0xffffc400));
        drawMarker(g, { x3, ySustain }, juce::Colour(0xff38d76b));

        const auto labelY = juce::roundToInt(yBottom + 5.0f);
        drawStageLabel(g, localizedUiText("Ataque", activeUiLanguage.load()), x0, x1, labelY);
        drawStageLabel(g, localizedUiText("Decaimento", activeUiLanguage.load()), x1, x2, labelY);
        drawStageLabel(g, localizedUiText("Sustentação (Tecla Pressionada)", activeUiLanguage.load()),
                       x2, x3, labelY);
        drawStageLabel(g, localizedUiText("Liberação", activeUiLanguage.load()), x3, x4, labelY);

        const auto noteY = labelY + 17;
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.setColour(juce::Colour(0xff1682ff));
        g.drawText(localizedUiText("Note On", activeUiLanguage.load()),
                   juce::roundToInt(x0 - 18.0f), noteY, 68, 14, juce::Justification::left);
        g.setColour(juce::Colour(0xffff493f));
        g.drawText(localizedUiText("Note Off", activeUiLanguage.load()),
                   juce::roundToInt(x3 - 36.0f), noteY, 72, 14, juce::Justification::centred);
        g.setFont(juce::FontOptions(10.0f));
        g.setColour(juce::Colour(mutedText));
        g.drawText(localizedUiText("Tempo", activeUiLanguage.load()),
                   juce::roundToInt(x4 - 42.0f), noteY, 46, 14, juce::Justification::right);
    }

private:
    static float read(const std::atomic<float>* parameter, float fallback) noexcept
    {
        return parameter != nullptr ? parameter->load(std::memory_order_relaxed) : fallback;
    }

    static void drawDashed(juce::Graphics& g, juce::Point<float> from,
                           juce::Point<float> to, juce::Colour colour)
    {
        const auto delta = to - from;
        const auto length = delta.getDistanceFromOrigin();
        if (length <= 0.0f) return;
        const auto direction = delta / length;
        g.setColour(colour);
        for (float offset = 0.0f; offset < length; offset += 7.0f)
        {
            const auto end = juce::jmin(length, offset + 3.5f);
            g.drawLine(from.x + direction.x * offset, from.y + direction.y * offset,
                       from.x + direction.x * end, from.y + direction.y * end, 1.0f);
        }
    }

    static void drawMarker(juce::Graphics& g, juce::Point<float> centre, juce::Colour colour)
    {
        g.setColour(colour);
        g.fillEllipse(centre.x - 5.0f, centre.y - 5.0f, 10.0f, 10.0f);
        g.setColour(juce::Colour(text));
        g.drawEllipse(centre.x - 6.5f, centre.y - 6.5f, 13.0f, 13.0f, 1.1f);
    }

    static void drawStageLabel(juce::Graphics& g, const juce::String& label,
                               float left, float right, int y)
    {
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.setColour(juce::Colour(text));
        const auto labelWidth = juce::roundToInt(right - left);
        g.drawText(label, juce::roundToInt(left), y, labelWidth, 15,
                   juce::Justification::centred, false);
    }

    void timerCallback() override
    {
        if (!isShowing()) return;
        const std::array<float, 4> values {
            read(attack, 5.0f), read(decay, 0.0f),
            read(sustain, 100.0f), read(release, 50.0f)
        };
        bool changed = false;
        for (size_t i = 0; i < values.size(); ++i)
        {
            if (!std::isfinite(lastValues[i]) || std::abs(values[i] - lastValues[i]) > 0.05f)
            {
                lastValues[i] = values[i];
                changed = true;
            }
        }
        if (changed) repaint();
    }

    std::atomic<float>* attack = nullptr;
    std::atomic<float>* decay = nullptr;
    std::atomic<float>* sustain = nullptr;
    std::atomic<float>* release = nullptr;
    std::array<float, 4> lastValues {
        std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()
    };
};

class VelocityCurveEditorPanel final : public juce::Component, private juce::Timer
{
public:
    VelocityCurveEditorPanel(ClassicPlayerAudioProcessor& owner, int layerIndex)
        : processor(owner), index(layerIndex)
    {
        const auto config = processor.layerConfig(index);
        graph.setTable(config.velocityTable);
        graph.onDraw = [this](const VelocityTable& table)
        {
            auto next = processor.layerConfig(index);
            next.velocityTable = table;
            next.velocityEditorMode = 1;
            next.velocityCurve = 4;
            processor.setLayerConfig(index, next);
            updateActiveButton();
        };
        addAndMakeVisible(graph);

        mode.addItem("AJUSTAR CURVA", 1);
        mode.addItem("DESENHAR CURVA", 2);
        mode.setSelectedId(config.velocityEditorMode + 1, juce::dontSendNotification);
        mode.onChange = [this]
        {
            auto next = processor.layerConfig(index);
            next.velocityEditorMode = mode.getSelectedId() == 2 ? 1 : 0;
            if (next.velocityEditorMode == 0)
                next.velocityTable = shapedVelocityTable(next.velocityOutputMin,
                    next.velocityOutputMax, next.velocitySlope);
            next.velocityCurve = 4;
            processor.setLayerConfig(index, next);
            graph.setTable(next.velocityTable);
            updateControls();
        };
        addAndMakeVisible(mode);
        flatButton(presetMenu);
        presetMenu.onClick = [this] { showPresetMenu(); };
        addAndMakeVisible(presetMenu);

        for (auto* slider : { &minimum, &maximum })
        {
            slider->setRange(1, 127, 1);
            slider->setSliderStyle(juce::Slider::LinearVertical);
            slider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 48, 18);
            addAndMakeVisible(*slider);
        }
        minimum.setValue(config.velocityOutputMin, juce::dontSendNotification);
        maximum.setValue(config.velocityOutputMax, juce::dontSendNotification);
        minimum.getProperties().set("midiKey", "pk:vel:" + juce::String(index) + ":min");
        maximum.getProperties().set("midiKey", "pk:vel:" + juce::String(index) + ":max");
        slope.getProperties().set("midiKey", "pk:vel:" + juce::String(index) + ":slope");
        timbreFloor.getProperties().set("midiKey", "pk:vel:" + juce::String(index) + ":floor");
        minimum.onValueChange = [this] { updateShaper(); };
        maximum.onValueChange = [this] { updateShaper(); };
        slope.setRange(-100, 100, 1);
        slope.setValue(config.velocitySlope, juce::dontSendNotification);
        slope.setSliderStyle(juce::Slider::LinearHorizontal);
        slope.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 18);
        slope.onValueChange = [this] { updateShaper(); };
        addAndMakeVisible(slope);

        for (auto* label : { &minimumLabel, &maximumLabel, &slopeLabel })
        {
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            addAndMakeVisible(*label);
        }
        minimumLabel.setText("MIN", juce::dontSendNotification);
        maximumLabel.setText("MAX", juce::dontSendNotification);
        slopeLabel.setText("INCLINACAO", juce::dontSendNotification);

        for (auto* button : { &activate, &reset, &save, &load })
        {
            flatButton(*button);
            addAndMakeVisible(*button);
        }
        activate.onClick = [this]
        {
            auto next = processor.layerConfig(index);
            next.velocityCurve = 4;
            processor.setLayerConfig(index, next);
            updateActiveButton();
        };
        reset.onClick = [this]
        {
            auto next = processor.layerConfig(index);
            next.velocityOutputMin = 1;
            next.velocityOutputMax = 127;
            next.velocitySlope = 0.0f;
            next.velocityTable = linearVelocityTable();
            next.velocityCurve = 4;
            processor.setLayerConfig(index, next);
            minimum.setValue(1, juce::dontSendNotification);
            maximum.setValue(127, juce::dontSendNotification);
            slope.setValue(0, juce::dontSendNotification);
            graph.setTable(next.velocityTable);
            updateActiveButton();
        };
        save.onClick = [this] { saveCurve(); };
        load.onClick = [this] { loadCurve(); };
        floorLabel.setText("PISO DE TIMBRE (NPNO)", juce::dontSendNotification);
        floorLabel.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        floorLabel.setColour(juce::Label::textColourId, juce::Colour(text));
        addAndMakeVisible(floorLabel);
        timbreFloor.setSliderStyle(juce::Slider::LinearHorizontal);
        timbreFloor.setTextBoxStyle(juce::Slider::TextBoxRight, false, 44, 22);
        timbreFloor.setRange(1.0, 127.0, 1.0);
        timbreFloor.setValue(config.pianoTimbreFloor, juce::dontSendNotification);
        timbreFloor.setTooltip("Menor velocity usada para escolher a camada de amostra do NPNO. "
                               "O volume continua seguindo a velocity real. 1 = desligado.");
        timbreFloor.onValueChange = [this]
        {
            auto next = processor.layerConfig(index);
            next.pianoTimbreFloor = (int) timbreFloor.getValue();
            processor.setLayerConfig(index, next);
        };
        const bool isNpno = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
        floorLabel.setVisible(isNpno);
        timbreFloor.setVisible(isNpno);
        addAndMakeVisible(timbreFloor);
        lastTouch.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        lastTouch.setColour(juce::Label::textColourId, juce::Colour(text));
        lastTouch.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(lastTouch);
        updateControls();
        updateLastTouch();
        startTimerHz(10);
        setSize(760, 474);
    }

    ~VelocityCurveEditorPanel() override { stopTimer(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 8);
        lastTouch.setBounds(area.removeFromBottom(24));
        area.removeFromBottom(4);
        auto floorRow = area.removeFromBottom(28);
        floorLabel.setBounds(floorRow.removeFromLeft(170));
        timbreFloor.setBounds(floorRow);
        area.removeFromBottom(4);
        auto top = area.removeFromTop(32);
        presetMenu.setBounds(top.removeFromLeft(152).reduced(2));
        mode.setBounds(top.removeFromLeft(225).reduced(2));
        activate.setBounds(top.removeFromRight(160).reduced(2));
        area.removeFromTop(8);
        auto chart = area.removeFromTop(juce::jmax(180, area.getHeight() - 88));
        auto left = chart.removeFromLeft(64);
        minimumLabel.setBounds(left.removeFromTop(20));
        minimum.setBounds(left.reduced(3, 0));
        auto right = chart.removeFromRight(64);
        maximumLabel.setBounds(right.removeFromTop(20));
        maximum.setBounds(right.reduced(3, 0));
        graph.setBounds(chart.reduced(2));
        area.removeFromTop(6);
        auto slopeRow = area.removeFromTop(36);
        slopeLabel.setBounds(slopeRow.removeFromLeft(105));
        slope.setBounds(slopeRow);
        area.removeFromTop(6);
        auto buttons = area.removeFromTop(34);
        for (auto* button : { &reset, &save, &load })
            button->setBounds(buttons.removeFromLeft(buttons.getWidth()
                / (button == &load ? 1 : button == &save ? 2 : 3)).reduced(2));
    }

private:
    void timerCallback() override { if (isShowing()) updateLastTouch(); }
    // Diagnostic: last note-on received by the NPNO layer, the velocity after
    // this layer's curve, and the sample layer that was actually selected.
    void updateLastTouch()
    {
        if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::nord)
        {
            lastTouch.setText({}, juce::dontSendNotification);
            return;
        }
        const auto info = processor.nordLastVelocity(index);
        juce::String textValue = "ULTIMO TOQUE: ";
        if (info.received <= 0)
            textValue << "toque uma nota para ver a velocity";
        else
        {
            textValue << "recebida " << info.received << "  ->  apos a curva " << info.shaped;
            if (info.strokeLayer >= 0)
                textValue << "  ->  camada " << info.strokeLayer << " de " << info.strokeLayerMax
                          << " (0 = mais forte)";
        }
        lastTouch.setText(textValue, juce::dontSendNotification);
    }

    juce::Label lastTouch, floorLabel;
    juce::Slider timbreFloor;

    class Graph final : public juce::Component
    {
    public:
        std::function<void(const VelocityTable&)> onDraw;
        void setTable(const VelocityTable& next) { table = next; repaint(); }
        void setEditable(bool next) { editable = next; setMouseCursor(next ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor); }
        juce::Rectangle<float> plotBounds() const
        {
            auto r = getLocalBounds().toFloat().reduced(6.0f);
            r.removeFromLeft(36.0f); r.removeFromBottom(27.0f); r.removeFromTop(7.0f);
            return r;
        }
        void paint(juce::Graphics& g) override
        {
            paintControlCard(g, getLocalBounds().toFloat().reduced(1.0f));
            const auto bounds = plotBounds();
            g.setFont(juce::FontOptions(10.0f));
            for (int line = 0; line <= 8; ++line)
            {
                const auto amount = line / 8.0f;
                const auto x = bounds.getX() + bounds.getWidth() * amount;
                const auto y = bounds.getBottom() - bounds.getHeight() * amount;
                g.setColour(juce::Colour(paletteLine).withAlpha(0.65f));
                g.drawVerticalLine(juce::roundToInt(x), bounds.getY(), bounds.getBottom());
                g.drawHorizontalLine(juce::roundToInt(y), bounds.getX(), bounds.getRight());
                const auto value = juce::String(line == 0 ? 1 : line == 8 ? 127 : line * 16);
                g.setColour(juce::Colour(mutedText));
                g.drawText(value, bounds.getX() - 34, y - 6, 29.0f, 12.0f, juce::Justification::centredRight);
                g.drawText(value, x - 12, bounds.getBottom() + 3, 24.0f, 12.0f, juce::Justification::centred);
            }
            juce::Path outline;
            for (int input = 1; input <= 127; ++input)
            {
                const auto x = bounds.getX() + (input - 1) * bounds.getWidth() / 126.0f;
                const auto y = bounds.getBottom() - (table[(size_t) input] - 1) * bounds.getHeight() / 126.0f;
                g.setColour(juce::Colour(onAccent).withAlpha(0.4f));
                g.drawLine(x, bounds.getBottom(), x, y, 1.0f);
                if (input == 1) outline.startNewSubPath(x, y); else outline.lineTo(x, y);
            }
            g.setColour(juce::Colour(onAccent));
            g.strokePath(outline, juce::PathStrokeType(2.0f));
            g.setColour(juce::Colour(mutedText));
            g.drawText("MIDI IN / OUT", bounds.withY(bounds.getBottom() + 16).withHeight(12), juce::Justification::centred);
        }
        void mouseDown(const juce::MouseEvent& event) override
        {
            previous = -1;
            mouseDrag(event);
        }
        void mouseDrag(const juce::MouseEvent& event) override
        {
            if (!editable) return;
            const auto bounds = plotBounds();
            const auto x = juce::jlimit(1, 127, 1 + juce::roundToInt(
                (event.position.x - bounds.getX()) * 126.0f / bounds.getWidth()));
            const auto y = juce::jlimit(1, 127, 1 + juce::roundToInt(
                (bounds.getBottom() - event.position.y) * 126.0f / bounds.getHeight()));
            if (previous >= 1 && previous != x)
            {
                const auto from = juce::jmin(previous, x);
                const auto to = juce::jmax(previous, x);
                for (int input = from; input <= to; ++input)
                    table[(size_t) input] = static_cast<std::uint8_t>(juce::jlimit(1, 127,
                        juce::roundToInt(juce::jmap((float) (input - previous) / (x - previous),
                            (float) previousOutput, (float) y))));
            }
            table[(size_t) x] = static_cast<std::uint8_t>(y);
            previous = x;
            previousOutput = y;
            if (onDraw) onDraw(table);
            repaint();
        }
    private:
        VelocityTable table = linearVelocityTable();
        bool editable = false;
        int previous = -1, previousOutput = 1;
    } graph;

    void updateControls()
    {
        const auto shaper = mode.getSelectedId() != 2;
        minimum.setEnabled(shaper);
        maximum.setEnabled(shaper);
        slope.setEnabled(shaper);
        graph.setEditable(!shaper);
        updateActiveButton();
    }
    void updateActiveButton()
    {
        activate.setButtonText(processor.layerConfig(index).velocityCurve == 4
            ? "CURVA ATIVA" : "USAR ESTA CURVA");
    }
    void updateShaper()
    {
        if (mode.getSelectedId() == 2) return;
        auto next = processor.layerConfig(index);
        next.velocityOutputMin = juce::jlimit(1, 127, (int) minimum.getValue());
        next.velocityOutputMax = juce::jlimit(next.velocityOutputMin, 127, (int) maximum.getValue());
        maximum.setValue(next.velocityOutputMax, juce::dontSendNotification);
        next.velocitySlope = (float) slope.getValue();
        next.velocityEditorMode = 0;
        next.velocityTable = shapedVelocityTable(next.velocityOutputMin,
            next.velocityOutputMax, next.velocitySlope);
        next.velocityCurve = 4;
        processor.setLayerConfig(index, next);
        graph.setTable(next.velocityTable);
        updateActiveButton();
    }
    static juce::File presetDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Classic Player").getChildFile("VelocityCurves");
    }
    void showPresetMenu()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader("CURVAS");
        menu.addItem(1, "Linear");
        menu.addItem(2, "Soft");
        menu.addItem(3, "Hard");
        menu.addItem(4, "Ajustar curva");
        menu.addItem(5, "Desenhar curva");
        menu.addSeparator();
        juce::Array<juce::File> saved;
        presetDirectory().findChildFiles(saved, juce::File::findFiles, false, "*.ckvelocity");
        if (!saved.isEmpty())
        {
            juce::PopupMenu userPresets;
            for (int i = 0; i < saved.size(); ++i)
                userPresets.addItem(100 + i, saved[i].getFileNameWithoutExtension());
            menu.addSubMenu("Presets salvos", userPresets);
        }
        menu.addItem(6, "Salvar curva...");
        menu.addItem(7, "Carregar arquivo...");
        const juce::Component::SafePointer<VelocityCurveEditorPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetMenu),
            [safe, saved](int selection)
            {
                if (safe == nullptr || selection == 0) return;
                if (selection >= 100 && juce::isPositiveAndBelow(selection - 100, saved.size()))
                {
                    safe->readCurveFile(saved[selection - 100]);
                    return;
                }
                if (selection == 6) { safe->saveCurve(); return; }
                if (selection == 7) { safe->loadCurve(); return; }
                auto next = safe->processor.layerConfig(safe->index);
                if (selection == 4 || selection == 5)
                {
                    next.velocityEditorMode = selection == 5 ? 1 : 0;
                    if (selection == 4)
                        next.velocityTable = shapedVelocityTable(next.velocityOutputMin,
                            next.velocityOutputMax, next.velocitySlope);
                }
                else
                {
                    next.velocityEditorMode = 0;
                    next.velocityOutputMin = 1;
                    next.velocityOutputMax = 127;
                    next.velocitySlope = selection == 2 ? 50.0f : selection == 3 ? -50.0f : 0.0f;
                    next.velocityTable = shapedVelocityTable(1, 127, next.velocitySlope);
                }
                next.velocityCurve = 4;
                safe->processor.setLayerConfig(safe->index, next);
                safe->mode.setSelectedId(next.velocityEditorMode + 1, juce::dontSendNotification);
                safe->minimum.setValue(next.velocityOutputMin, juce::dontSendNotification);
                safe->maximum.setValue(next.velocityOutputMax, juce::dontSendNotification);
                safe->slope.setValue(next.velocitySlope, juce::dontSendNotification);
                safe->graph.setTable(next.velocityTable);
                safe->updateControls();
            });
    }
    void saveCurve()
    {
        presetDirectory().createDirectory();
        chooser = std::make_unique<juce::FileChooser>("Salvar curva de velocity",
            presetDirectory(), "*.ckvelocity");
        const juce::Component::SafePointer<VelocityCurveEditorPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::saveMode
            | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting,
            [safe](const juce::FileChooser& selected)
            {
                if (safe == nullptr || selected.getResult() == juce::File{}) return;
                const auto config = safe->processor.layerConfig(safe->index);
                auto* object = new juce::DynamicObject();
                object->setProperty("format", "classic-velocity-1");
                object->setProperty("mode", config.velocityEditorMode);
                object->setProperty("minimum", config.velocityOutputMin);
                object->setProperty("maximum", config.velocityOutputMax);
                object->setProperty("slope", config.velocitySlope);
                object->setProperty("table", juce::MemoryBlock(config.velocityTable.data(),
                    config.velocityTable.size()).toBase64Encoding());
                auto file = selected.getResult();
                if (file.getFileExtension().toLowerCase() != ".ckvelocity")
                    file = file.withFileExtension(".ckvelocity");
                if (!file.replaceWithText(juce::JSON::toString(juce::var(object), true)))
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                        "Velocity", "Nao foi possivel salvar a curva.");
            });
    }
    void loadCurve()
    {
        chooser = std::make_unique<juce::FileChooser>("Abrir curva de velocity",
            presetDirectory(), "*.ckvelocity");
        const juce::Component::SafePointer<VelocityCurveEditorPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& selected)
            {
   #if JUCE_ANDROID
                if (safe == nullptr || androidChooserInput(selected) == juce::File{}) return;
   #else
                if (safe == nullptr || selected.getResult() == juce::File{}) return;
   #endif
   #if JUCE_ANDROID
                safe->readCurveFile(androidChooserInput(selected));
   #else
                safe->readCurveFile(selected.getResult());
   #endif
            });
    }

    void readCurveFile(const juce::File& file)
    {
        const auto data = juce::JSON::parse(file.loadFileAsString());
        auto* object = data.getDynamicObject();
        juce::MemoryBlock bytes;
        if (object == nullptr || object->getProperty("format").toString() != "classic-velocity-1"
            || !bytes.fromBase64Encoding(object->getProperty("table").toString())
            || bytes.getSize() != 128)
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                "Velocity", "Arquivo de curva invalido.");
            return;
        }
        auto next = processor.layerConfig(index);
        next.velocityEditorMode = juce::jlimit(0, 1, (int) object->getProperty("mode"));
        next.velocityOutputMin = juce::jlimit(1, 127, (int) object->getProperty("minimum"));
        next.velocityOutputMax = juce::jlimit(next.velocityOutputMin, 127,
            (int) object->getProperty("maximum"));
        next.velocitySlope = juce::jlimit(-100.0f, 100.0f,
            (float) object->getProperty("slope"));
        const auto* values = static_cast<const std::uint8_t*>(bytes.getData());
        for (int input = 1; input < 128; ++input)
            next.velocityTable[(size_t) input] = static_cast<std::uint8_t>(
                juce::jlimit(1, 127, (int) values[input]));
        next.velocityCurve = 4;
        processor.setLayerConfig(index, next);
        mode.setSelectedId(next.velocityEditorMode + 1, juce::dontSendNotification);
        minimum.setValue(next.velocityOutputMin, juce::dontSendNotification);
        maximum.setValue(next.velocityOutputMax, juce::dontSendNotification);
        slope.setValue(next.velocitySlope, juce::dontSendNotification);
        graph.setTable(next.velocityTable);
        updateControls();
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::ComboBox mode;
    juce::TextButton presetMenu { "CURVAS / PRESETS" };
    juce::Slider minimum, maximum, slope;
    juce::Label minimumLabel, maximumLabel, slopeLabel;
    juce::TextButton activate { "USAR ESTA CURVA" }, reset { "RESET LINEAR" },
                     save { "SALVAR CURVA" }, load { "CARREGAR CURVA" };
    std::unique_ptr<juce::FileChooser> chooser;
};

// Keep response graphs and every numeric control visible together on short
// notebook displays instead of stacking them into a scrolling dialog.
class SideBySideEditorPanel final : public juce::Component
{
public:
    SideBySideEditorPanel(juce::Component* left, juce::Component* right,
                          int preferredWidth, int preferredHeight)
        : leftContent(left), rightContent(right)
    {
        owned.add(left); owned.add(right);
        addAndMakeVisible(left);
        addAndMakeVisible(right);
        setSize(preferredWidth, preferredHeight);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(3);
        if (!rightContent->isVisible())
        {
            leftContent->setBounds(area.reduced(3, 0));
            return;
        }
        const auto leftWidth = area.getWidth() / 2;
        leftContent->setBounds(area.removeFromLeft(leftWidth).reduced(3, 0));
        rightContent->setBounds(area.reduced(3, 0));
    }

private:
    juce::Component* leftContent;
    juce::Component* rightContent;
    juce::OwnedArray<juce::Component> owned;
};

static int editorContentWidth(const juce::Component* owner, int preferred)
{
    if (owner == nullptr || owner->getTopLevelComponent() == nullptr) return preferred;
    return juce::jmin(preferred, juce::jmax(620, owner->getTopLevelComponent()->getWidth() - 72));
}

class ReverbRoomPanel final : public juce::Component
{
public:
    explicit ReverbRoomPanel(juce::Component* controls) : knobs(controls)
    {
        addAndMakeVisible(*knobs); setSize(700, 190);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(8);
        artwork = area.removeFromLeft(area.getWidth() / 5).reduced(2);
        area.removeFromLeft(12); knobs->setBounds(area);
    }
    void paint(juce::Graphics& g) override
    {
        paintControlCard(g, getLocalBounds().toFloat().reduced(1.0f));
        drawCategoryArtwork(g, artwork, "Piano Acustico", juce::Colour(onAccent));
    }
private:
    std::unique_ptr<juce::Component> knobs;
    juce::Rectangle<int> artwork;
};

class EffectPresetPanel final : public juce::Component
{
public:
    EffectPresetPanel(const juce::String& title, const juce::StringArray& names)
    {
        label.setText(title, juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centredRight);
        label.setColour(juce::Label::textColourId, juce::Colour(text));
        label.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        addAndMakeVisible(label);

        for (int item = 0; item < names.size(); ++item)
            presets.addItem(names[item], item + 1);
        presets.setTextWhenNothingSelected("ESCOLHA UM PRESET");
        presets.setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
        presets.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        presets.setColour(juce::ComboBox::outlineColourId, juce::Colour(paletteLine));
        presets.onChange = [this]
        {
            if (onPresetSelected) onPresetSelected(presets.getSelectedItemIndex());
        };
        addAndMakeVisible(presets);
        setSize(620, 38);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(4, 3);
        label.setBounds(area.removeFromLeft(120));
        presets.setBounds(area);
    }

    void setSelectedPreset(int index)
    {
        presets.setSelectedId(index + 1, juce::dontSendNotification);
    }

    std::function<void(int)> onPresetSelected;

private:
    juce::Label label;
    juce::ComboBox presets;
};

static constexpr std::array<std::array<float, 4>, 4> factoryReverbPresets {{
    {{ 32.0f, 55.0f, 70.0f, 14.0f }},
    {{ 45.0f, 75.0f, 85.0f, 18.0f }},
    {{ 72.0f, 68.0f, 100.0f, 28.0f }},
    {{ 92.0f, 82.0f, 100.0f, 42.0f }}
}};
static constexpr std::array<std::array<float, 6>, 4> factoryCompressorPresets {{
    {{ -9.0f,  2.5f, 17.0f, 238.0f, 1.0f, 45.0f }},
    {{ -18.0f, 3.5f,  7.0f, 180.0f, 4.0f, 55.0f }},
    {{ -14.0f, 2.0f, 25.0f, 260.0f, 2.0f, 50.0f }},
    {{ -22.0f, 4.0f, 35.0f, 360.0f, 4.5f, 65.0f }}
}};
static constexpr std::array<std::array<float, 3>, 5> factoryLimiterPresets {{
    {{ 0.0f, 80.0f, -0.3f }},
    {{ 1.0f, 180.0f, -1.0f }},
    {{ 2.0f, 250.0f, -1.0f }},
    {{ 3.0f, 120.0f, -0.7f }},
    {{ 5.0f, 80.0f, -0.5f }}
}};

class MasterLimiterToggle final : public juce::Component, private juce::Timer
{
public:
    explicit MasterLimiterToggle(ClassicPlayerAudioProcessor& processor) : owner(processor)
    {
        flatButton(button);
        button.setClickingTogglesState(true);
        button.setTooltip("Desligar o limiter e o teto de seguranca da saida master");
        addAndMakeVisible(button);
        warning.setText("OFF: picos podem ultrapassar 0 dBFS e distorcer na saida.",
                        juce::dontSendNotification);
        warning.setJustificationType(juce::Justification::centred);
        warning.setColour(juce::Label::textColourId, juce::Colours::orange);
        addAndMakeVisible(warning);
        attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            owner.parameters, "limiterEnabled", button);
        refresh();
        startTimerHz(10);
        setSize(620, 58);
    }

    void resized() override
    {
        button.setBounds(getLocalBounds().removeFromTop(30).withSizeKeepingCentre(260, 30));
        warning.setBounds(0, 32, getWidth(), 22);
    }

private:
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh()
    {
        const bool enabled = owner.parameters.getRawParameterValue("limiterEnabled")->load() >= 0.5f;
        button.setButtonText(enabled ? "LIMITER MASTER: ON" : "LIMITER MASTER: OFF");
        warning.setVisible(!enabled);
    }

    ClassicPlayerAudioProcessor& owner;
    juce::TextButton button;
    juce::Label warning;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
};

class MasterLimiterMeters final : public juce::Component, private juce::Timer
{
public:
    explicit MasterLimiterMeters(ClassicPlayerAudioProcessor& p) : processor(p) { setSize(620, 190); startTimerHz(15); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff191f22));
        const std::array<juce::String, 3> names { "INPUT", "GR", "OUTPUT" };
        const std::array<float, 3> values {
            juce::Decibels::gainToDecibels(processor.limiterInputLevel(), -60.0f),
            processor.limiterGainReduction(),
            juce::Decibels::gainToDecibels(processor.limiterOutputLevel(), -60.0f)
        };
        for (int i = 0; i < 3; ++i)
        {
            const auto x = 115 + i * 150;
            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(12.0f));
            g.drawFittedText(names[(size_t)i], x - 30, 10, 95, 20, juce::Justification::centred, 1);
            const auto db = values[(size_t)i];
            g.drawFittedText(juce::String(db, 1) + " dB", x - 30, 30, 95, 20, juce::Justification::centred, 1);
            auto rail = juce::Rectangle<float>((float)x, 60.0f, 35.0f, 112.0f);
            g.setColour(juce::Colour(0xff0d1216)); g.fillRect(rail);
            g.setColour(juce::Colour(0xff7b8589)); g.drawRect(rail);
            const auto proportion = i == 1 ? juce::jlimit(0.0f, 1.0f, db / 24.0f)
                                           : juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f);
            g.setColour(i == 1 ? juce::Colour(0xffffd75c) : juce::Colour(onAccent));
            g.fillRect(rail.removeFromBottom(110.0f * proportion).reduced(2.0f, 0.0f));
        }
    }
private:
    void timerCallback() override { if (isShowing()) repaint(); }
    ClassicPlayerAudioProcessor& processor;
};

class LayerPresetFilePanel final : public juce::Component
{
public:
    LayerPresetFilePanel(std::function<void()> save, std::function<void()> load)
    {
        flatButton(saveButton);
        flatButton(loadButton);
        saveButton.setTooltip(juce::String::fromUTF8("Exportar somente a configuração desta layer em um arquivo portátil"));
        loadButton.setTooltip(juce::String::fromUTF8("Importar uma configuração sem alterar as outras layers"));
        saveButton.onClick = std::move(save);
        loadButton.onClick = std::move(load);
        addAndMakeVisible(saveButton);
        addAndMakeVisible(loadButton);
        setSize(430, 38);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(2);
        const auto buttonWidth = area.getWidth() > 700 ? area.getWidth() / 2 : 210;
        saveButton.setBounds(area.removeFromLeft(buttonWidth).reduced(2, 0));
        loadButton.setBounds(area.removeFromLeft(buttonWidth).reduced(2, 0));
    }

private:
    juce::TextButton saveButton { "EXPORTAR PRESET" };
    juce::TextButton loadButton { "IMPORTAR PRESET" };
};

// A bank browser is independent of the currently edited engine. Every program
// can therefore create all its parts, including synth-only/organ-only presets.
class NordBundleLibraryPanel final : public juce::Component
{
public:
    explicit NordBundleLibraryPanel(ClassicPlayerAudioProcessor& p) : processor(p)
    {
        for (auto* label : { &bankLabel, &programLabel, &status }) addAndMakeVisible(label);
        bankLabel.setText("BANCO IMPORTADO", juce::dontSendNotification);
        programLabel.setText("PRESET / PROGRAMA", juce::dontSendNotification);
        status.setJustificationType(juce::Justification::topLeft);
        status.setText("Importe um .ns4pbundle, escolha o banco e depois um preset.\nAo selecionar um preset, suas partes sao carregadas em layers separadas.", juce::dontSendNotification);
        for (auto* box : { &bankBox, &programBox }) addAndMakeVisible(box);
        bankBox.setTextWhenNothingSelected("NENHUM BANCO IMPORTADO");
        programBox.setTextWhenNothingSelected("ESCOLHA UM PRESET");
        bankBox.onChange = [this] { refreshPrograms(); deleteButton.setEnabled(bankBox.getSelectedId() > 0); };
        programBox.onChange = [this] { loadSelectedProgram(); };
        flatButton(importButton);
        importButton.setButtonText("IMPORTAR BUNDLE");
        flatButton(deleteButton); deleteButton.setButtonText("EXCLUIR BUNDLE");
        addAndMakeVisible(importButton); addAndMakeVisible(deleteButton);
        importButton.onClick = [this] { chooseBundle(); };
        deleteButton.onClick = [this] { confirmDelete(); };
        refreshBanks({}); setSize(640, 300);
    }
    ~NordBundleLibraryPanel() override { imports.removeAllJobs(true, -1); }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff15232b)); }
    void resized() override
    {
        auto area = getLocalBounds().reduced(18);
        bankLabel.setBounds(area.removeFromTop(22)); bankBox.setBounds(area.removeFromTop(30));
        area.removeFromTop(10); programLabel.setBounds(area.removeFromTop(22));
        programBox.setBounds(area.removeFromTop(30)); area.removeFromTop(12);
        auto buttons = area.removeFromTop(34);
        importButton.setBounds(buttons.removeFromLeft(210)); buttons.removeFromLeft(10); deleteButton.setBounds(buttons);
        area.removeFromTop(10); status.setBounds(area.removeFromTop(68));
    }
private:
    void refreshBanks(const juce::File& selected)
    {
        banks = processor.libraryNordBundles(); bankBox.clear(juce::dontSendNotification);
        int selection = 0;
        for (int i = 0; i < banks.size(); ++i)
        {
            bankBox.addItem(banks[i].getFileName(), i+1);
            if (banks[i] == selected || (selected == juce::File{}
                && banks[i].getFileName() == processor.parameters.state.getProperty("nordBundleBank").toString())) selection = i+1;
        }
        if (selection == 0 && !banks.isEmpty()) selection = 1;
        bankBox.setSelectedId(selection, juce::dontSendNotification);
        deleteButton.setEnabled(selection > 0);
        refreshPrograms();
    }
    void refreshPrograms()
    {
        programPaths.clear(); programBox.clear(juce::dontSendNotification);
        const int bank = bankBox.getSelectedItemIndex();
        if (juce::isPositiveAndBelow(bank, banks.size()))
            if (auto meta = juce::XmlDocument::parse(banks[bank].getChildFile("meta.xml")))
                for (const auto* entry : meta->getChildIterator())
                {
                    const auto path = entry->getStringAttribute("name");
                    if (!entry->hasTagName("file") || !path.endsWithIgnoreCase(".ns4p")) continue;
                    // Display every program, including those without sample dependencies.
                    programPaths.add(path);
                    programBox.addItem(path.fromFirstOccurrenceOf("Program/", false, false).upToLastOccurrenceOf(".ns4p", false, true), programPaths.size());
                }
        const auto current = processor.parameters.state.getProperty("nordBundleProgramPath").toString();
        const int selected = programPaths.indexOf(current);
        if (selected >= 0) programBox.setSelectedId(selected+1, juce::dontSendNotification);
    }
    void chooseBundle()
    {
        chooser = std::make_unique<juce::FileChooser>("Importar banco Nord", juce::File{}, "*.ns4pbundle;*.NS4PBUNDLE");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe = juce::Component::SafePointer<NordBundleLibraryPanel>(this)](const juce::FileChooser& c)
            {
   #if JUCE_ANDROID
                if (safe == nullptr || !androidChooserInput(c).existsAsFile()) return;
   #else
                if (safe == nullptr || !c.getResult().existsAsFile()) return;
   #endif
   #if JUCE_ANDROID
                const auto source = androidChooserInput(c); auto* processor = &safe->processor;
   #else
                const auto source = c.getResult(); auto* processor = &safe->processor;
   #endif
                safe->setBusy(true);
                safe->deleteButton.setEnabled(false);
                safe->status.setText("Importando banco...", juce::dontSendNotification);
                safe->imports.addJob([safe, processor, source]
                {
                    juce::File folder; const auto result = processor->importNordBundle(source, folder);
                    juce::MessageManager::callAsync([safe, result, folder]
                    {
                        if (safe == nullptr) return;
                        safe->setBusy(false);
                        if (result.failed()) safe->status.setText(result.getErrorMessage(), juce::dontSendNotification);
                        else
                        {
                            safe->refreshBanks(folder);
                            safe->status.setText("Banco importado. Escolha um preset para carregar.", juce::dontSendNotification);
                        }
                        if (result.failed()) safe->refreshPrograms();
                        safe->deleteButton.setEnabled(safe->bankBox.getSelectedId() > 0);
                    });
                });
            });
    }
    void setBusy(bool busy)
    {
        bankBox.setEnabled(!busy);
        programBox.setEnabled(!busy);
        importButton.setEnabled(!busy);
        deleteButton.setEnabled(!busy && bankBox.getSelectedId() > 0);
    }
    void loadSelectedProgram()
    {
        const int bank = bankBox.getSelectedItemIndex(), program = programBox.getSelectedItemIndex();
        if (!juce::isPositiveAndBelow(bank, banks.size()) || !juce::isPositiveAndBelow(program, programPaths.size())) return;
        const auto folder = banks[bank]; const auto path = programPaths[program];
        juce::Component::SafePointer<NordBundleLibraryPanel> safe(this);
        setBusy(true);
        status.setText("Preparando os timbres do preset...", juce::dontSendNotification);
        processor.loadNordBundleProgram(folder, path, [safe](juce::Result result, juce::String)
        {
            if (safe == nullptr) return;
            safe->setBusy(false);
            safe->status.setText(result.wasOk() ? "Preset carregado. Salve como uma performance da Classic."
                : result.getErrorMessage(), juce::dontSendNotification);
        });
    }
    void confirmDelete()
    {
        const int bank = bankBox.getSelectedItemIndex();
        if (!juce::isPositiveAndBelow(bank, banks.size())) return;
        const auto folder = banks[bank];
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon,
            "Excluir banco Nord", "Excluir " + folder.getFileName()
                + " da biblioteca? Performances salvas que usam este banco deixarão de encontrar seus arquivos.",
            "Excluir", "Cancelar", this,
            juce::ModalCallbackFunction::create(
                [safe = juce::Component::SafePointer<NordBundleLibraryPanel>(this), folder](int answer)
                {
                    if (safe == nullptr || answer == 0) return;
                    safe->setBusy(true);
                    safe->deleteButton.setEnabled(false);
                    safe->status.setText("Excluindo banco...", juce::dontSendNotification);
                    auto* processor = &safe->processor;
                    safe->imports.addJob([safe, processor, folder]
                    {
                        const auto result = processor->deleteNordBundle(folder);
                        juce::MessageManager::callAsync([safe, result]
                        {
                            if (safe == nullptr) return;
                            safe->setBusy(false);
                            if (result.wasOk())
                            {
                                safe->refreshBanks({});
                                safe->status.setText("Banco excluído da biblioteca.", juce::dontSendNotification);
                            }
                            else
                            {
                                safe->deleteButton.setEnabled(safe->bankBox.getSelectedId() > 0);
                                safe->status.setText(result.getErrorMessage(), juce::dontSendNotification);
                            }
                        });
                    });
                }));
    }
    ClassicPlayerAudioProcessor& processor;
    juce::ComboBox bankBox, programBox;
    juce::Label bankLabel, programLabel, status;
    juce::TextButton importButton, deleteButton;
    juce::Array<juce::File> banks;
    juce::StringArray programPaths;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool imports { 1 };
};

static void showNordBundleLibrary(ClassicPlayerAudioProcessor& processor, juce::Component* parent)
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new NordBundleLibraryPanel(processor));
    options.dialogTitle = "BANCOS NORD IMPORTADOS";
    options.dialogBackgroundColour = juce::Colour(0xff15232b);
    options.componentToCentreAround = parent;
    options.useNativeTitleBar = true; options.resizable = false;
    options.launchAsync();
}

class NordPianoImportPanel final : public juce::Component
{
public:
    NordPianoImportPanel(ClassicPlayerAudioProcessor& p, int layer,
                         const juce::String& selectedCategory,
                         std::function<void(const juce::String&)> onCategoryChanged,
                         std::function<void()> onInstrumentChanged,
                         bool sampleLayer = false)
        : processor(p), index(layer), categoryChanged(std::move(onCategoryChanged)),
          instrumentChanged(std::move(onInstrumentChanged)), isSampleLayer(sampleLayer)
    {
        categoryLabel.setText("CATEGORIA", juce::dontSendNotification);
        categoryLabel.setColour(juce::Label::textColourId, juce::Colour(text));
        categoryLabel.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        addAndMakeVisible(categoryLabel);
        libraryLabel.setText(isSampleLayer ? "BIBLIOTECA NSMP" : "BIBLIOTECA NPNO", juce::dontSendNotification);
        libraryLabel.setColour(juce::Label::textColourId, juce::Colour(text));
        libraryLabel.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        addAndMakeVisible(libraryLabel);

        const auto categories = isSampleLayer
            ? ClassicPlayerAudioProcessor::nordSampleCategories()
            : ClassicPlayerAudioProcessor::soundFontCategories();
        int selectedId = 1;
        for (int i = 0; i < categories.size(); ++i)
        {
            categoryBox.addItem(categories[i], i + 1);
            if (categories[i] == selectedCategory) selectedId = i + 1;
        }
        categoryBox.setSelectedId(selectedId, juce::dontSendNotification);
        categoryBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff1d2a3d));
        categoryBox.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        categoryBox.onChange = [this]
        {
            if (!isSampleLayer && categoryChanged) categoryChanged(categoryBox.getText());
            rebuildLibrary();
        };
        addAndMakeVisible(categoryBox);

        libraryBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff1d2a3d));
        libraryBox.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        libraryBox.getProperties().set("uiDataItems", true);
        libraryBox.onChange = [this]
        {
            const auto selected = libraryBox.getSelectedItemIndex();
            if (!juce::isPositiveAndBelow(selected, libraryFiles.size())) return;
            const auto result = isSampleLayer
                ? processor.loadNordSample(index, libraryFiles.getReference(selected))
                : processor.loadNordPiano(index, libraryFiles.getReference(selected), selectedCategoryId(categoryBox));
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    isSampleLayer ? "Falha ao carregar NSMP" : "Falha ao carregar piano Nord", result.getErrorMessage());
            else
            {
                rebuildLibrary();
                if (instrumentChanged) instrumentChanged();
            }
        };
        addAndMakeVisible(libraryBox);

        flatButton(importButton);
        importButton.setButtonText(isSampleLayer ? "IMPORTAR NSMP" : "IMPORTAR NPNO");
        importButton.setTooltip(isSampleLayer ? "Importar uma amostra Nord (.nsmp, .nsmp3, .nsmp4, .cks)" : "Importar um piano (.npno, .ckp) nesta categoria");
        importButton.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser>(
                isSampleLayer ? "Escolha uma amostra Nord (.nsmp, .nsmp3, .nsmp4, .cks)" : "Escolha um piano (.npno, .ckp)",
                juce::File{}, isSampleLayer ? "*.nsmp;*.NSMP;*.nsmp3;*.NSMP3;*.nsmp4;*.NSMP4;*.cks;*.CKS" : "*.npno;*.NPNO;*.ckp;*.CKP");
            chooser->launchAsync(juce::FileBrowserComponent::openMode
                                     | juce::FileBrowserComponent::canSelectFiles,
                [this](const juce::FileChooser& fileChooser)
                {
   #if JUCE_ANDROID
                    const auto source = androidChooserInput(fileChooser);
   #else
                    const auto source = fileChooser.getResult();
   #endif
                    if (!source.existsAsFile()) return;
                    juce::File imported;
                    auto result = isSampleLayer
                        ? processor.importNordSample(source, selectedNordSampleCategoryId(categoryBox), imported)
                        : processor.importNordPiano(source, selectedCategoryId(categoryBox), imported);
                    if (result.wasOk())
                        result = isSampleLayer ? processor.loadNordSample(index, imported)
                                               : processor.loadNordPiano(index, imported, selectedCategoryId(categoryBox));
                    if (result.failed())
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                            isSampleLayer ? "Falha ao importar NSMP" : "Falha ao importar piano Nord", result.getErrorMessage());
                    else
                    {
                        rebuildLibrary();
                        if (instrumentChanged) instrumentChanged();
                    }
                });
        };
        addAndMakeVisible(importButton);

        flatButton(importBundleButton);
        importBundleButton.setButtonText("IMPORTAR BUNDLE");
        importBundleButton.setTooltip("Importa o .ns4pbundle para a biblioteca do usuario. Depois, abra BANCOS IMPORTADOS e escolha o preset completo.");
        importBundleButton.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser>("Escolha um bundle Nord",
                juce::File{}, "*.ns4pbundle;*.NS4PBUNDLE");
            chooser->launchAsync(juce::FileBrowserComponent::openMode
                                     | juce::FileBrowserComponent::canSelectFiles,
                [safe = juce::Component::SafePointer<NordPianoImportPanel>(this)]
                (const juce::FileChooser& picker)
                {
                    if (safe == nullptr) return;
   #if JUCE_ANDROID
                    const auto source = androidChooserInput(picker);
   #else
                    const auto source = picker.getResult();
   #endif
                    if (!source.existsAsFile()) return;
                    safe->importBundleButton.setEnabled(false);
                    safe->bundlePool.addJob([safe, source]
                    {
                        if (safe == nullptr) return;
                        juce::File folder;
                        const auto result = safe->processor.importNordBundle(source, folder);
                        juce::MessageManager::callAsync([safe, result, folder]
                        {
                            if (safe == nullptr) return;
                            safe->importBundleButton.setEnabled(true);
                            if (result.failed())
                                juce::AlertWindow::showMessageBoxAsync(
                                    juce::MessageBoxIconType::WarningIcon,
                                    "Falha ao importar bundle Nord", result.getErrorMessage());
                            else
                            {
                                safe->rebuildLibrary();
                                juce::AlertWindow::showMessageBoxAsync(
                                    juce::MessageBoxIconType::InfoIcon,
                                    "Bundle Nord importado",
                                    "Banco disponivel em BANCOS IMPORTADOS. Escolha um preset completo.\n\nPasta: "
                                        + folder.getFullPathName());
                            }
                        });
                    });
                });
        };
        addAndMakeVisible(importBundleButton);
        flatButton(bundleMenuButton);
        bundleMenuButton.setButtonText("BANCOS IMPORTADOS");
        bundleMenuButton.setTooltip("Abre os bancos e presets importados. O preset completo cria suas partes em layers separadas.");
        bundleMenuButton.onClick = [this] { showBundleMenu(); };
        addAndMakeVisible(bundleMenuButton);

        flatButton(deleteButton);
        deleteButton.setButtonText(isSampleLayer ? "EXCLUIR NSMP" : "EXCLUIR NPNO");
        deleteButton.setTooltip(isSampleLayer ? "Excluir a amostra Nord selecionada da biblioteca"
                                              : "Excluir o piano Nord selecionado da biblioteca");
        deleteButton.onClick = [this]
        {
            const auto selected = libraryBox.getSelectedItemIndex();
            if (!juce::isPositiveAndBelow(selected, libraryFiles.size())) return;
            const auto file = libraryFiles.getReference(selected);
            const juce::Component::SafePointer<NordPianoImportPanel> safe(this);
            juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon,
                isSampleLayer ? "Excluir NSMP" : "Excluir piano Nord", "Excluir '" + file.getFileName() + "' da biblioteca?",
                "Excluir", "Cancelar", this, juce::ModalCallbackFunction::create(
                    [safe, file](int answer)
                    {
                        if (safe == nullptr || answer == 0) return;
                        const auto result = safe->isSampleLayer
                            ? safe->processor.deleteLibraryNordSample(file)
                            : safe->processor.deleteLibraryNordPiano(file);
                        if (result.failed())
                            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                safe->isSampleLayer ? "Falha ao excluir NSMP" : "Falha ao excluir piano Nord", result.getErrorMessage());
                        safe->rebuildLibrary();
                        if (safe->instrumentChanged) safe->instrumentChanged();
                    }));
        };
        addAndMakeVisible(deleteButton);
        rebuildLibrary();
        setSize(620, 58);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 6);
        auto actions = area.removeFromRight(area.getWidth() * 2 / 5);
        area.removeFromRight(14);
        auto category = area.removeFromLeft(area.getWidth() / 3);
        categoryLabel.setBounds(category.removeFromTop(21));
        categoryBox.setBounds(category.removeFromTop(36).reduced(2));
        area.removeFromLeft(8);
        libraryLabel.setBounds(area.removeFromTop(21));
        libraryBox.setBounds(area.removeFromTop(36).reduced(2));
        auto top = actions.removeFromTop(actions.getHeight() / 2);
        importButton.setBounds(top.removeFromLeft(top.getWidth() / 2).reduced(3));
        importBundleButton.setBounds(top.reduced(3));
        bundleMenuButton.setBounds(actions.removeFromLeft(actions.getWidth() / 2).reduced(3));
        deleteButton.setBounds(actions.reduced(3));
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(nordui::slate));
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 6.0f);
        g.setColour(juce::Colour(nordui::slateLight));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 6.0f, 1.0f);
    }

private:
    void showBundleMenu()
    {
        showNordBundleLibrary(processor, this);
        if (auto* parent = findParentComponentOfClass<juce::AlertWindow>()) parent->exitModalState(0);
    }

    void rebuildLibrary()
    {
        processor.setLayerLibraryCategory(index, isSampleLayer ? selectedNordSampleCategoryId(categoryBox) : selectedCategoryId(categoryBox));
        libraryFiles = isSampleLayer ? processor.libraryNordSamples(selectedNordSampleCategoryId(categoryBox))
                                    : processor.libraryNordPianos(selectedCategoryId(categoryBox));
        libraryBox.clear(juce::dontSendNotification);
        const auto currentPath = processor.soundFontPath(index);
        int selectedId = 0;
        for (int i = 0; i < libraryFiles.size(); ++i)
        {
            const auto& file = libraryFiles.getReference(i);
            libraryBox.addItem(file.getFileNameWithoutExtension(), i + 1);
            if (file.getFullPathName() == currentPath) selectedId = i + 1;
        }
        libraryBox.setTextWhenNothingSelected(libraryFiles.isEmpty()
            ? (isSampleLayer ? "BIBLIOTECA NSMP VAZIA" : "CATEGORIA VAZIA")
            : (isSampleLayer ? "ESCOLHA O NSMP" : "ESCOLHA O NPNO"));
        if (selectedId > 0)
            libraryBox.setSelectedId(selectedId, juce::dontSendNotification);
        const auto selectedFile = juce::isPositiveAndBelow(selectedId - 1, libraryFiles.size())
            ? libraryFiles.getReference(selectedId - 1) : juce::File{};
        const auto bundleRoot = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Classic Player").getChildFile("Nord Bundles");
        deleteButton.setEnabled(selectedId > 0 && !selectedFile.isAChildOf(bundleRoot));
        deleteButton.setTooltip(isSampleLayer ? "Excluir a amostra Nord selecionada da biblioteca"
                                               : "Excluir o piano Nord selecionado da biblioteca");
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    std::function<void(const juce::String&)> categoryChanged;
    std::function<void()> instrumentChanged;
    bool isSampleLayer = false;
    juce::Label categoryLabel, libraryLabel;
    juce::ComboBox categoryBox, libraryBox;
    juce::TextButton importButton, importBundleButton, bundleMenuButton, deleteButton;
    juce::Array<juce::File> libraryFiles;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool bundlePool { 1 };
};

class NordPianoTimbrePanel final : public juce::Component, private juce::Timer
{
public:
    NordPianoTimbrePanel(ClassicPlayerAudioProcessor& p, int layer)
        : processor(p), index(layer)
    {
        title.setText("EQ", juce::dontSendNotification);
        title.setColour(juce::Label::textColourId, juce::Colour(text));
        title.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        title.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(title);

        const std::array<const char*, 4> names {{ "OFF", "SOFT", "MID", "BRIGHT" }};
        const std::array<const char*, 4> hints {{
            "Som original, sem a equalizacao Soft/Mid/Bright.",
            "Som mais quente, com ataque e agudos suavizados; atua tambem com sustain.",
            "Destaca o corpo e os medios do piano Nord.",
            "Realca a clareza e os harmonicos agudos do piano Nord."
        }};
        for (int mode = 0; mode < 4; ++mode)
        {
            auto& button = modes[(size_t) mode];
            button.setButtonText(names[(size_t) mode]);
            button.setTooltip(hints[(size_t) mode]);
            button.setClickingTogglesState(true);
            flatButton(button);
            addAndMakeVisible(button);
            button.onClick = [this, mode] { selectMode(mode - 1); };
        }

        decayLabel.setText("CAUDA NPNO", juce::dontSendNotification);
        decayLabel.setColour(juce::Label::textColourId, juce::Colour(text));
        decayLabel.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        addAndMakeVisible(decayLabel);
        decayBox.getProperties().set("uiDataItems", true);
        decayBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff1d2a3d));
        decayBox.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        decayBox.addItem("CURTA 4s", 4);
        decayBox.addItem("MEDIA 8s", 8);
        decayBox.addItem("LONGA 12s", 12);
        decayBox.addItem("ORIGINAL 15s", 15);
        decayBox.setTooltip("Encurta o decaimento das notas NPNO, inclusive com o pedal pressionado. Afeta notas novas; Release continua independente.");
        decayBox.setSelectedId(juce::roundToInt(processor.layerConfig(index).pianoDecaySeconds),
                               juce::dontSendNotification);
        decayBox.onChange = [this]
        {
            const auto selected = decayBox.getSelectedId();
            if (selected == 0) return;
            auto config = processor.layerConfig(index);
            config.pianoDecaySeconds = static_cast<float>(selected);
            processor.setLayerConfig(index, config);
        };
        addAndMakeVisible(decayBox);

        dynamicLabel.setText("DYN COMP", juce::dontSendNotification);
        dynamicLabel.setColour(juce::Label::textColourId, juce::Colour(text));
        dynamicLabel.setFont(juce::FontOptions(9.0f, juce::Font::bold));
        addAndMakeVisible(dynamicLabel);
        dynamicBox.getProperties().set("uiDataItems", true);
        dynamicBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff1d2a3d));
        dynamicBox.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        dynamicBox.addItem("OFF", 1);
        dynamicBox.addItem("1", 2);
        dynamicBox.addItem("2", 3);
        dynamicBox.addItem("3", 4);
        dynamicBox.setTooltip("Niveis 1 a 3. Realca as notas suaves. Nos pianos carregados agora tambem muda a camada de amostra escolhida; programas antigos mantem a elevacao de volume sem mudar a amostra.");
        dynamicBox.setSelectedId(processor.layerConfig(index).pianoDynamicCompression + 1,
                                 juce::dontSendNotification);
        dynamicBox.onChange = [this]
        {
            auto config = processor.layerConfig(index);
            config.pianoDynamicCompression = juce::jlimit(0, 3, dynamicBox.getSelectedId() - 1);
            processor.setLayerConfig(index, config);
        };
        addAndMakeVisible(dynamicBox);

        const auto setupToggle = [this] (juce::Label& label, juce::TextButton& button,
                                         const juce::String& name, const juce::String& hint)
        {
            label.setText(name, juce::dontSendNotification);
            label.setColour(juce::Label::textColourId, juce::Colour(text));
            label.setFont(juce::FontOptions(9.0f, juce::Font::bold));
            addAndMakeVisible(label);
            button.setClickingTogglesState(true);
            button.setTooltip(hint);
            flatButton(button);
            addAndMakeVisible(button);
        };
        setupToggle(softReleaseLabel, softReleaseButton, "SOFT REL",
                    "Soltura mais suave da nota NPNO. Nao altera o tempo maximo da CAUDA NPNO.");
        softReleaseButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.pianoSoftRelease = softReleaseButton.getToggleState();
            processor.setLayerConfig(index, config);
            refreshToggleLabels(config);
        };
        setupToggle(longReleaseLabel, longReleaseButton, "LONG REL",
                    "Dobra o release dos sons NPNO. Soltar a tecla deixa uma cauda mais longa.");
        longReleaseButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.pianoLongRelease = longReleaseButton.getToggleState();
            processor.setLayerConfig(index, config);
            refreshToggleLabels(config);
        };
        setupToggle(stringResLabel, stringResButton, "STRING RES",
                    "Ressonancia simpatica das cordas: reforca a nota tocada e, com o pedal, as cordas graves livres.");
        stringResButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.pianoStringRes = stringResButton.getToggleState();
            processor.setLayerConfig(index, config);
            refreshToggleLabels(config);
        };
        setupToggle(pedalResonanceLabel, pedalResonanceButton, "REFLEXOES",
                    "SIM ativa as amostras de reflexao do NPNO: Bank 1 com sustain pressionado e Bank 2 ao soltar a tecla. Requer que o arquivo contenha essas amostras.");
        pedalResonanceButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.pianoPedalResonance = pedalResonanceButton.getToggleState();
            processor.setLayerConfig(index, config);
            refreshToggleLabels(config);
        };

        selectMode(processor.layerConfig(index).pianoTimbre, false);
        refreshToggleLabels(processor.layerConfig(index));
        setSize(620, 42);
        startTimerHz(5);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto decayArea = area.removeFromRight(90);
        decayLabel.setBounds(decayArea.removeFromTop(15));
        decayBox.setBounds(decayArea.reduced(2, 1));
        auto stringArea = area.removeFromRight(78);
        stringResLabel.setBounds(stringArea.removeFromTop(15));
        stringResButton.setBounds(stringArea.reduced(2, 1));
        auto longArea = area.removeFromRight(66);
        longReleaseLabel.setBounds(longArea.removeFromTop(15));
        longReleaseButton.setBounds(longArea.reduced(2, 1));
        auto pedalArea = area.removeFromRight(92);
        pedalResonanceLabel.setBounds(pedalArea.removeFromTop(15));
        pedalResonanceButton.setBounds(pedalArea.reduced(2, 1));
        auto softArea = area.removeFromRight(70);
        softReleaseLabel.setBounds(softArea.removeFromTop(15));
        softReleaseButton.setBounds(softArea.reduced(2, 1));
        auto dynamicArea = area.removeFromRight(78);
        dynamicLabel.setBounds(dynamicArea.removeFromTop(15));
        dynamicBox.setBounds(dynamicArea.reduced(2, 1));
        title.setBounds(area.removeFromLeft(20));
        const auto buttonWidth = area.getWidth() / 4;
        for (int mode = 0; mode < 4; ++mode)
        {
            auto buttonArea = mode == 3 ? area : area.removeFromLeft(buttonWidth);
            modes[(size_t) mode].setBounds(buttonArea.reduced(1, 4));
        }
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(nordui::slate));
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 6.0f);
        g.setColour(juce::Colour(nordui::slateLight));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 6.0f, 1.0f);
    }

private:
    void timerCallback() override
    {
        if (!isShowing()) return;
        const auto config = processor.layerConfig(index);
        decayBox.setSelectedId(juce::roundToInt(config.pianoDecaySeconds),
                               juce::dontSendNotification);
        dynamicBox.setSelectedId(config.pianoDynamicCompression + 1, juce::dontSendNotification);
        refreshToggleLabels(config);
    }

    void refreshToggleLabels(const Sf2Engine::LayerConfig& config)
    {
        softReleaseButton.setToggleState(config.pianoSoftRelease, juce::dontSendNotification);
        softReleaseButton.setButtonText(config.pianoSoftRelease ? "SIM" : "NAO");
        pedalResonanceButton.setToggleState(config.pianoPedalResonance, juce::dontSendNotification);
        pedalResonanceButton.setButtonText(config.pianoPedalResonance ? "SIM" : "NAO");
        longReleaseButton.setToggleState(config.pianoLongRelease, juce::dontSendNotification);
        longReleaseButton.setButtonText(config.pianoLongRelease ? "SIM" : "NAO");
        stringResButton.setToggleState(config.pianoStringRes, juce::dontSendNotification);
        stringResButton.setButtonText(config.pianoStringRes ? "SIM" : "NAO");
    }

    void selectMode(int mode, bool updateProcessor = true)
    {
        mode = juce::jlimit(-1, 2, mode);
        for (int i = 0; i < 4; ++i)
            modes[(size_t) i].setToggleState(i - 1 == mode, juce::dontSendNotification);
        if (updateProcessor)
        {
            auto config = processor.layerConfig(index);
            config.pianoTimbre = mode;
            processor.setLayerConfig(index, config);
        }
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::Label title, decayLabel, dynamicLabel, softReleaseLabel, pedalResonanceLabel, longReleaseLabel, stringResLabel;
    juce::ComboBox decayBox, dynamicBox;
    juce::TextButton softReleaseButton, pedalResonanceButton, longReleaseButton, stringResButton;
    std::array<juce::TextButton, 4> modes;
};

class EffectPresetFilePanel final : public juce::Component
{
public:
    EffectPresetFilePanel(std::function<void()> save, std::function<void()> load)
    {
        flatButton(saveButton); flatButton(loadButton);
        saveButton.onClick = std::move(save); loadButton.onClick = std::move(load);
        addAndMakeVisible(saveButton); addAndMakeVisible(loadButton);
        setSize(430, 38);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(2);
        saveButton.setBounds(area.removeFromLeft(210).reduced(2, 0));
        loadButton.setBounds(area.removeFromLeft(210).reduced(2, 0));
    }
private:
    juce::TextButton saveButton { "EXPORTAR PRESET" };
    juce::TextButton loadButton { "IMPORTAR PRESET" };
};

class LayerEffectButtons final : public juce::Component
{
public:
    LayerEffectButtons(std::function<void()> reverbCallback,
                       std::function<void()> compressorCallback,
                       std::function<void()> chorusCallback = {},
                       std::function<void()> eqCallback = {},
                       std::function<void()> nordCallback = {})
        : onReverb(std::move(reverbCallback)), onCompressor(std::move(compressorCallback)),
          onChorus(std::move(chorusCallback)), onEq(std::move(eqCallback)),
          onNord(std::move(nordCallback))
    {
        reverb.setButtonText("EDITAR REVERB");
        compressor.setButtonText("EDITAR COMP");
        chorus.setButtonText("EDITAR CHORUS");
        eq.setButtonText("EDITAR EQ");
        nord.setButtonText("EFEITOS NORD");
        for (auto* button : { &reverb, &compressor, &chorus, &eq, &nord })
        {
            flatButton(*button);
            addAndMakeVisible(*button);
        }
        reverb.onClick = [this] { if (onReverb) onReverb(); };
        compressor.onClick = [this] { if (onCompressor) onCompressor(); };
        chorus.onClick = [this] { if (onChorus) onChorus(); };
        eq.onClick = [this] { if (onEq) onEq(); };
        nord.onClick = [this] { if (onNord) onNord(); };
        chorus.setVisible((bool) onChorus);
        eq.setVisible((bool) onEq);
        nord.setVisible((bool) onNord);
        setSize(460, 38);
    }

    void resized() override
    {
        auto row = getLocalBounds();
        const bool hasChorus = static_cast<bool>(onChorus);
        const bool hasEq = static_cast<bool>(onEq);
        auto columns = (hasChorus ? 1 : 0) + (hasEq ? 1 : 0) + (onNord ? 1 : 0) + 2;
        reverb.setBounds(row.removeFromLeft(row.getWidth() / columns--).reduced(2, 1));
        compressor.setBounds(row.removeFromLeft(row.getWidth() / columns--).reduced(2, 1));
        if (hasChorus)
            chorus.setBounds(row.removeFromLeft(row.getWidth() / columns--).reduced(2, 1));
        if (hasEq)
            eq.setBounds(row.removeFromLeft(row.getWidth() / columns--).reduced(2, 1));
        if (onNord)
            nord.setBounds(row.removeFromLeft(row.getWidth() / columns--).reduced(2, 1));
    }

private:
    std::function<void()> onReverb;
    std::function<void()> onCompressor;
    std::function<void()> onChorus;
    std::function<void()> onEq;
    std::function<void()> onNord;
    juce::TextButton reverb, compressor, chorus, eq, nord;
};

class LayerDynamicsButtons final : public juce::Component
{
public:
    LayerDynamicsButtons(std::function<void()> adsrCallback,
                         std::function<void()> velocityCallback)
        : onAdsr(std::move(adsrCallback)), onVelocity(std::move(velocityCallback))
    {
        adsr.setButtonText("EDITAR ADSR");
        velocity.setButtonText("EDITAR CURVA VELOCITY");
        flatButton(adsr);
        flatButton(velocity);
        adsr.setTooltip("Abrir os controles Attack, Decay, Sustain e Release desta layer.");
        velocity.setTooltip("Abrir o editor da curva de resposta ao velocity desta layer.");
        adsr.onClick = [this] { if (onAdsr) onAdsr(); };
        velocity.onClick = [this] { if (onVelocity) onVelocity(); };
        addAndMakeVisible(adsr);
        addAndMakeVisible(velocity);
        setSize(620, 36);
    }

    // 1 = only the ADSR button, 2 = only the velocity button (used by the docked tabs).
    void showOnly(int which)
    {
        only = which;
        adsr.setVisible(which != 2);
        velocity.setVisible(which != 1);
        resized();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(2);
        if (only == 1) { adsr.setBounds(area.reduced(2, 1)); return; }
        if (only == 2) { velocity.setBounds(area.reduced(2, 1)); return; }
        const auto buttonWidth = (area.getWidth() - 6) / 2;
        adsr.setBounds(area.removeFromLeft(buttonWidth).reduced(2, 1));
        area.removeFromLeft(6);
        velocity.setBounds(area.reduced(2, 1));
    }

private:
    std::function<void()> onAdsr, onVelocity;
    juce::TextButton adsr, velocity;
    int only = 0;
};

class CentredEditorPanel final : public juce::Component
{
public:
    CentredEditorPanel(juce::Component* childToOwn, int panelWidth)
        : child(childToOwn)
    {
        addAndMakeVisible(child.get());
        setSize(panelWidth, child->getHeight());
    }

    void resized() override
    {
        child->setTopLeftPosition((getWidth() - child->getWidth()) / 2, 0);
    }

private:
    std::unique_ptr<juce::Component> child;
};

class ParametricEqGraph final : public juce::Component, private juce::Timer
{
public:
    std::function<void(int, float, float)> onPointChanged;

    ParametricEqGraph(ClassicPlayerAudioProcessor& p, int layerIndex, bool masterEditor = false)
        : processor(p), layer(layerIndex), master(masterEditor)
    {
        processor.acquireSpectrumCapture();
        spectrumBins.fill(-100.0f);
        for (size_t i = 0; i < graphFrequencies.size(); ++i)
            graphFrequencies[i] = 20.0f * std::pow(1000.0f, (float)i / 240.0f);
        setSize(700, 268);
        // The analyser is visual only; 15 Hz keeps it responsive while
        // halving FFT and graph repaints during live EQ adjustments.
        startTimerHz(15);
    }

    ~ParametricEqGraph() override
    {
        stopTimer();
        processor.releaseSpectrumCapture();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(background));
        auto graph = getLocalBounds().toFloat().reduced(42.0f, 22.0f);
        graph.removeFromBottom(24.0f);
        graph.removeFromLeft(8.0f);
        g.setColour(juce::Colour(panel));
        g.fillRect(graph);

        const auto toX = [graph](float frequency)
        {
            const auto normalized = std::log10(juce::jlimit(20.0f, 20000.0f, frequency) / 20.0f)
                                  / std::log10(1000.0f);
            return graph.getX() + normalized * graph.getWidth();
        };
        const auto toY = [graph](float decibels)
        {
            const auto normalized = (juce::jlimit(-18.0f, 18.0f, decibels) + 18.0f) / 36.0f;
            return graph.getBottom() - normalized * graph.getHeight();
        };

        g.setFont(juce::FontOptions(10.0f));
        for (const auto db : { -18.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f, 18.0f })
        {
            const auto y = toY(db);
            g.setColour(db == 0.0f ? juce::Colour(0xff60727e) : juce::Colour(0xff33434e));
            g.drawHorizontalLine(juce::roundToInt(y), graph.getX(), graph.getRight());
            g.setColour(juce::Colour(mutedText));
            g.drawText(juce::String((int) db), 4, juce::roundToInt(y - 7.0f), 34, 14,
                       juce::Justification::centredRight);
        }

        for (const auto frequency : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f,
                                      2000.0f, 5000.0f, 10000.0f, 20000.0f })
        {
            const auto x = toX(frequency);
            g.setColour(juce::Colour(0xff33434e));
            g.drawVerticalLine(juce::roundToInt(x), graph.getY(), graph.getBottom());
            g.setColour(juce::Colour(mutedText));
            g.drawText(formatFrequency(frequency), juce::roundToInt(x - 25.0f),
                       juce::roundToInt(graph.getBottom() + 5.0f), 50, 14,
                       juce::Justification::centred);
        }

        // Live post-master FFT, drawn behind the EQ response so the user can
        // see both the source energy and the filter shape at once. The
        // analyser floor is lifted into the graph's +/-18 dB display range.
        juce::Path spectrum;
        for (int i = 0; i <= 240; ++i)
        {
            const auto frequency = graphFrequencies[(size_t)i];
            const auto level = juce::jlimit(-18.0f, 18.0f,
                spectrumDbAt(frequency) + 24.0f);
            const auto point = juce::Point<float>(toX(frequency), toY(level));
            if (i == 0) spectrum.startNewSubPath(point); else spectrum.lineTo(point);
        }
        auto spectrumArea = spectrum;
        spectrumArea.lineTo(graph.getRight(), toY(-18.0f));
        spectrumArea.lineTo(graph.getX(), toY(-18.0f));
        spectrumArea.closeSubPath();
        g.setColour(juce::Colour(0xff42a8d8).withAlpha(0.18f));
        g.fillPath(spectrumArea);
        g.setColour(juce::Colour(0xff4ba9d0).withAlpha(0.72f));
        g.strokePath(spectrum, juce::PathStrokeType(1.1f));

        const auto curveParameters = currentCurveParameters();
        const auto lowFrequency = curveParameters[0];
        const auto lowGain = curveParameters[1];
        const auto midFrequency = curveParameters[2];
        const auto midGain = curveParameters[3];
        const auto highFrequency = curveParameters[4];
        const auto highGain = curveParameters[5];
        const auto lowQ = curveParameters[6];
        const auto midQ = curveParameters[7];
        const auto highQ = curveParameters[8];
        const auto highPassHz = curveParameters[9];
        const auto lowPassHz = curveParameters[10];
        if (!responseCacheReady || curveParameters != cachedCurveParameters)
        {
            for (size_t i = 0; i < cachedResponse.size(); ++i)
                cachedResponse[i] = responseAt(graphFrequencies[i], lowFrequency, lowGain,
                    midFrequency, midGain, highFrequency, highGain,
                    lowQ, midQ, highQ, highPassHz, lowPassHz);
            cachedCurveParameters = curveParameters;
            responseCacheReady = true;
        }
        juce::Path curve;
        for (int i = 0; i <= 240; ++i)
        {
            const auto frequency = graphFrequencies[(size_t)i];
            const auto response = cachedResponse[(size_t)i];
            const auto point = juce::Point<float>(toX(frequency), toY(response));
            if (i == 0) curve.startNewSubPath(point);
            else curve.lineTo(point);
        }
        g.setColour(juce::Colour(onAccent).withAlpha(0.18f));
        juce::Path area = curve;
        area.lineTo(graph.getRight(), toY(0.0f));
        area.lineTo(graph.getX(), toY(0.0f));
        area.closeSubPath();
        g.fillPath(area);
        g.setColour(juce::Colour(onAccent));
        g.strokePath(curve, juce::PathStrokeType(2.2f));

        drawBandNode(g, graph, toX(lowFrequency), toY(lowGain), "1");
        drawBandNode(g, graph, toX(midFrequency), toY(midGain), "2");
        drawBandNode(g, graph, toX(highFrequency), toY(highGain), "3");
        g.setColour(juce::Colour(text));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(localizedUiText(master ? "EQ PARAMETRICO MASTER" : "EQ PARAMETRICO DA LAYER",
                                   activeUiLanguage.load()),
                   42, 3, getWidth() - 84, 18,
                   juce::Justification::centred);
        g.setFont(juce::FontOptions(10.0f));
        g.setColour(juce::Colour(mutedText));
        g.drawText(localizedUiText("Arraste os pontos para ajustar frequencia e ganho", activeUiLanguage.load()), 42, getHeight() - 18,
                   getWidth() - 84, 14, juce::Justification::centred);
        g.setColour(juce::Colour(0xff74c8e6).withAlpha(0.9f));
        g.drawText(localizedUiText("ANALISADOR MASTER", activeUiLanguage.load()), 10, 4, 120, 14, juce::Justification::left);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        selectedBand = nearestBand(event.position);
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (selectedBand < 0) return;
        auto graph = graphBounds();
        const auto normalizedX = juce::jlimit(0.0f, 1.0f,
            (event.position.x - graph.getX()) / graph.getWidth());
        const auto frequency = 20.0f * std::pow(1000.0f, normalizedX);
        const auto normalizedY = juce::jlimit(0.0f, 1.0f,
            (graph.getBottom() - event.position.y) / graph.getHeight());
        const auto gain = juce::jmap(normalizedY, -18.0f, 18.0f);
        static constexpr std::array<const char*, 3> frequencyNames {
            "EqLowFrequency", "EqMidFrequency", "EqHighFrequency"
        };
        static constexpr std::array<const char*, 3> gainNames { "EqLow", "EqMid", "EqHigh" };
        const std::array<juce::String, 3> masterFrequencyNames {
            "masterEqLowFrequency", "masterEqFrequency", "masterEqHighFrequency"
        };
        const std::array<juce::String, 3> masterGainNames {
            "masterEqLow", "masterEqMid", "masterEqHigh"
        };
        const auto prefix = "layer" + juce::String(layer + 1);
        const auto frequencyId = master ? masterFrequencyNames[(size_t) selectedBand]
                                        : prefix + frequencyNames[(size_t) selectedBand];
        const auto gainId = master ? masterGainNames[(size_t) selectedBand]
                                   : prefix + gainNames[(size_t) selectedBand];
        if (auto* frequencyParameter = processor.parameters.getParameter(frequencyId))
            frequencyParameter->setValueNotifyingHost(frequencyParameter->convertTo0to1(frequency));
        if (auto* gainParameter = processor.parameters.getParameter(gainId))
            gainParameter->setValueNotifyingHost(gainParameter->convertTo0to1(gain));
        if (onPointChanged) onPointChanged(selectedBand, frequency, gain);
    }

private:
    std::array<float, 11> currentCurveParameters() const
    {
        auto highPassHz = 20.0f;
        auto lowPassHz = 20000.0f;
        if (master)
        {
            highPassHz = parameter("LowCut", 20.0f);
            lowPassHz = parameter("HighCut", 20000.0f);
        }
        else
        {
            const auto config = processor.layerConfig(layer);
            highPassHz = config.highPassHz;
            lowPassHz = config.lowPassHz;
        }
        return {
            parameter("EqLowFrequency", 220.0f), parameter("EqLow", 0.0f),
            parameter("EqMidFrequency", 1200.0f), parameter("EqMid", 0.0f),
            parameter("EqHighFrequency", 4200.0f), parameter("EqHigh", 0.0f),
            parameter("EqLowQ", 0.707f), parameter("EqMidQ", 1.0f),
            parameter("EqHighQ", 0.707f), highPassHz, lowPassHz
        };
    }

    juce::String parameterName(const char* suffix) const
    {
        if (master)
        {
            if (juce::String(suffix) == "EqLowFrequency") return "masterEqLowFrequency";
            if (juce::String(suffix) == "EqMidFrequency") return "masterEqFrequency";
            if (juce::String(suffix) == "EqHighFrequency") return "masterEqHighFrequency";
            if (juce::String(suffix) == "EqLow") return "masterEqLow";
            if (juce::String(suffix) == "EqMid") return "masterEqMid";
            if (juce::String(suffix) == "EqHigh") return "masterEqHigh";
            if (juce::String(suffix) == "LowCut") return "masterEqLowCut";
            if (juce::String(suffix) == "HighCut") return "masterEqHighCut";
        }
        return "layer" + juce::String(layer + 1) + suffix;
    }

    float parameter(const char* suffix, float fallback) const
    {
        if (master && juce::String(suffix).endsWithChar('Q'))
            return fallback;
        if (const auto* value = processor.parameters.getRawParameterValue(parameterName(suffix)))
            return value->load();
        return fallback;
    }

    juce::Rectangle<float> graphBounds() const
    {
        auto graph = getLocalBounds().toFloat().reduced(42.0f, 22.0f);
        graph.removeFromBottom(24.0f);
        return graph.withX(graph.getX() + 8.0f).withWidth(graph.getWidth() - 8.0f);
    }

    static juce::String formatFrequency(float frequency)
    {
        if (frequency >= 1000.0f)
            return juce::String(frequency / 1000.0f, frequency >= 10000.0f ? 0 : 1) + "k";
        return juce::String((int) std::round(frequency));
    }

    static float responseAt(float frequency, float lowFrequency, float lowGain,
                            float midFrequency, float midGain,
                            float highFrequency, float highGain,
                            float lowQ, float midQ, float highQ,
                            float highPassHz, float lowPassHz)
    {
        const auto peakingDb = [frequency](float centre, float gainDb, float q)
        {
            constexpr float sampleRate = 48000.0f;
            const auto safeCentre = juce::jlimit(20.0f, sampleRate * 0.49f, centre);
            const auto safeQ = juce::jlimit(0.1f, 20.0f, q);
            const auto amplitude = juce::Decibels::decibelsToGain(0.5f * gainDb);
            const auto omega = juce::MathConstants<float>::twoPi * safeCentre / sampleRate;
            const auto alpha = std::sin(omega) / (2.0f * safeQ);
            const auto cosine = std::cos(omega);
            const auto a0 = 1.0f + alpha / amplitude;
            const std::array<float, 3> b {
                (1.0f + alpha * amplitude) / a0,
                (-2.0f * cosine) / a0,
                (1.0f - alpha * amplitude) / a0
            };
            const std::array<float, 3> a {
                1.0f,
                (-2.0f * cosine) / a0,
                (1.0f - alpha / amplitude) / a0
            };
            const auto probe = juce::MathConstants<float>::twoPi
                             * juce::jlimit(20.0f, sampleRate * 0.49f, frequency) / sampleRate;
            const std::complex<float> z1 { std::cos(probe), -std::sin(probe) };
            const auto z2 = z1 * z1;
            const auto numerator = b[0] + b[1] * z1 + b[2] * z2;
            const auto denominator = a[0] + a[1] * z1 + a[2] * z2;
            return juce::Decibels::gainToDecibels(std::abs(numerator / denominator), -60.0f);
        };
        auto response =
            peakingDb(lowFrequency, lowGain, lowQ)
          + peakingDb(midFrequency, midGain, midQ)
          + peakingDb(highFrequency, highGain, highQ);

        // Match the gentle one-pole filters used by the layer audio path so
        // activating either cutoff is immediately visible in this graph.
        if (highPassHz > 20.5f)
        {
            const auto ratio = frequency / juce::jmax(20.0f, highPassHz);
            response += juce::Decibels::gainToDecibels(
                ratio / std::sqrt(1.0f + ratio * ratio), -60.0f);
        }
        if (lowPassHz < 19950.0f)
        {
            const auto ratio = frequency / juce::jmax(20.0f, lowPassHz);
            response += juce::Decibels::gainToDecibels(
                1.0f / std::sqrt(1.0f + ratio * ratio), -60.0f);
        }
        return juce::jlimit(-18.0f, 18.0f, response);
    }

    void drawBandNode(juce::Graphics& g, juce::Rectangle<float> graph,
                      float x, float y, const char* number) const
    {
        juce::ignoreUnused(graph);
        g.setColour(juce::Colour(0xffd9e4e8));
        g.fillEllipse(x - 7.0f, y - 7.0f, 14.0f, 14.0f);
        g.setColour(juce::Colour(background));
        g.drawEllipse(x - 7.0f, y - 7.0f, 14.0f, 14.0f, 1.0f);
        g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
        g.drawText(number, juce::Rectangle<float>(x - 6.0f, y - 6.0f, 12.0f, 12.0f),
                   juce::Justification::centred);
    }

    int nearestBand(juce::Point<float> position) const
    {
        const auto graph = graphBounds();
        const auto toX = [graph](float frequency)
        {
            return graph.getX() + std::log10(juce::jlimit(20.0f, 20000.0f, frequency) / 20.0f)
                 / std::log10(1000.0f) * graph.getWidth();
        };
        const auto toY = [graph](float gain)
        {
            return graph.getBottom() - (gain + 18.0f) / 36.0f * graph.getHeight();
        };
        const std::array<float, 3> x { toX(parameter("EqLowFrequency", 220.0f)),
                                       toX(parameter("EqMidFrequency", 1200.0f)),
                                       toX(parameter("EqHighFrequency", 4200.0f)) };
        const std::array<float, 3> y { toY(parameter("EqLow", 0.0f)),
                                       toY(parameter("EqMid", 0.0f)),
                                       toY(parameter("EqHigh", 0.0f)) };
        auto selected = -1;
        auto distance = 24.0f;
        for (int band = 0; band < 3; ++band)
        {
            const auto current = position.getDistanceFrom({ x[(size_t) band], y[(size_t) band] });
            if (current < distance) { distance = current; selected = band; }
        }
        return selected;
    }

    float spectrumDbAt(float frequency) const
    {
        const auto bin = juce::jlimit(0.0f, static_cast<float>(spectrumSize / 2),
            frequency / spectrumSampleRate * static_cast<float>(spectrumSize));
        const auto lower = static_cast<int>(std::floor(bin));
        const auto upper = juce::jmin(spectrumSize / 2, lower + 1);
        return juce::jmap(bin - static_cast<float>(lower),
                          spectrumBins[(size_t) lower], spectrumBins[(size_t) upper]);
    }

    void timerCallback() override
    {
        if (!isShowing()) return;
        spectrumSampleRate = static_cast<float>(juce::jmax(1.0, processor.spectrumSampleRate()));
        bool needsRepaint = !responseCacheReady
            || currentCurveParameters() != cachedCurveParameters;
        const auto revision = processor.spectrumRevision();
        if (revision != lastSpectrumRevision)
        {
            processor.copySpectrumSamples(spectrumData.data(), spectrumSize);
            spectrumWindow.multiplyWithWindowingTable(spectrumData.data(), spectrumSize);
            std::fill(spectrumData.begin() + spectrumSize, spectrumData.end(), 0.0f);
            spectrumFft.performFrequencyOnlyForwardTransform(spectrumData.data());
            const auto scale = 2.0f / static_cast<float>(spectrumSize);
            for (int bin = 0; bin <= spectrumSize / 2; ++bin)
                spectrumBins[(size_t) bin] = juce::jlimit(-100.0f, 6.0f,
                    juce::Decibels::gainToDecibels(
                        juce::jmax(1.0e-7f, spectrumData[(size_t) bin] * scale)));
            lastSpectrumRevision = revision;
            needsRepaint = true;
        }
        // Avoid redrawing the graph when neither the live spectrum nor its EQ
        // response changed. Knob changes are still picked up with audio stopped.
        if (needsRepaint) repaint();
    }

    ClassicPlayerAudioProcessor& processor;
    static constexpr int spectrumOrder = 11;
    static constexpr int spectrumSize = 1 << spectrumOrder;
    juce::dsp::FFT spectrumFft { spectrumOrder };
    juce::dsp::WindowingFunction<float> spectrumWindow {
        spectrumSize, juce::dsp::WindowingFunction<float>::hann, true
    };
    std::array<float, spectrumSize * 2> spectrumData {};
    std::array<float, spectrumSize / 2 + 1> spectrumBins {};
    std::array<float, 241> graphFrequencies {}, cachedResponse {};
    std::array<float, 11> cachedCurveParameters {};
    bool responseCacheReady = false;
    unsigned int lastSpectrumRevision = std::numeric_limits<unsigned int>::max();
    float spectrumSampleRate = 48000.0f;
    int layer = 0;
    bool master = false;
    int selectedBand = -1;
};

class CompressorResponseView final : public juce::Component, private juce::Timer
{
public:
    CompressorResponseView(ClassicPlayerAudioProcessor& p, int layerIndex)
        : processor(p), layer(layerIndex)
    {
        setSize(700, 284);
        startTimerHz(15);
    }

    ~CompressorResponseView() override { stopTimer(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff101617));
        auto area = getLocalBounds().toFloat().reduced(18.0f, 24.0f);
        auto graph = area.withX(area.getX() + 74.0f).withWidth(area.getWidth() - 148.0f);
        graph.removeFromBottom(25.0f);
        graph.removeFromTop(4.0f);
        g.setColour(juce::Colour(0xff161d20));
        g.fillRoundedRectangle(area, 10.0f);
        g.setColour(juce::Colour(0xff303a3c));
        g.drawRoundedRectangle(area, 10.0f, 1.0f);

        const auto threshold = parameter("CompThreshold", -18.0f);
        const auto ratio = juce::jmax(1.0f, parameter("CompRatio", 4.0f));
        const auto makeup = parameter("CompMakeup", 0.0f);
        const auto mix = juce::jlimit(0.0f, 1.0f, parameter("Comp", 0.0f) / 100.0f);
        const auto outputDb = juce::jlimit(-60.0f, 6.0f,
            juce::Decibels::gainToDecibels(juce::jmax(1.0e-6f, processor.layerPeak(layer))));
        // Only the post-layer peak is metered. The input and GR indicators are
        // estimates, not measurements of the compressor's detector envelope.
        auto inputDb = outputDb;
        for (int iteration = 0; iteration < 6; ++iteration)
            inputDb = juce::jlimit(-60.0f, 6.0f,
                inputDb + outputDb - transferDb(inputDb, threshold, ratio, makeup, mix));
        const auto reduction = juce::jmax(0.0f,
            inputDb - transferDb(inputDb, threshold, ratio, 0.0f, mix));

        const auto toX = [graph](float db)
        {
            return graph.getX() + (juce::jlimit(-60.0f, 6.0f, db) + 60.0f) / 66.0f * graph.getWidth();
        };
        const auto toY = [graph](float db)
        {
            return graph.getBottom() - (juce::jlimit(-60.0f, 12.0f, db) + 60.0f) / 72.0f * graph.getHeight();
        };
        g.setFont(juce::FontOptions(9.0f));
        for (const auto db : { -60.0f, -45.0f, -30.0f, -15.0f, 0.0f })
        {
            const auto x = toX(db);
            const auto y = toY(db);
            g.setColour(juce::Colour(0xff354346));
            g.drawVerticalLine(juce::roundToInt(x), graph.getY(), graph.getBottom());
            g.drawHorizontalLine(juce::roundToInt(y), graph.getX(), graph.getRight());
            g.setColour(juce::Colour(mutedText));
            g.drawText(juce::String((int) db), juce::roundToInt(x - 14.0f),
                       juce::roundToInt(graph.getBottom() + 4.0f),
                       28, 14, juce::Justification::centred);
        }
        g.setColour(juce::Colour(0xff657578));
        g.drawLine(toX(-60.0f), toY(-60.0f), toX(6.0f), toY(6.0f), 1.0f);

        juce::Path curve;
        for (int i = 0; i <= 120; ++i)
        {
            const auto input = -60.0f + 66.0f * (float) i / 120.0f;
            const auto compressed = transferDb(input, threshold, ratio, makeup, mix);
            const auto point = juce::Point<float>(toX(input), toY(compressed));
            if (i == 0) curve.startNewSubPath(point); else curve.lineTo(point);
        }
        g.setColour(juce::Colour(onAccent).withAlpha(0.22f));
        juce::Path filled = curve;
        filled.lineTo(toX(6.0f), toY(-60.0f));
        filled.lineTo(toX(-60.0f), toY(-60.0f));
        filled.closeSubPath();
        g.fillPath(filled);
        g.setColour(juce::Colour(onAccent));
        g.strokePath(curve, juce::PathStrokeType(2.0f));
        g.setColour(juce::Colour(yellow));
        g.drawLine(toX(threshold), graph.getY(), toX(threshold), graph.getBottom(), 1.5f);
        const auto thresholdPoint = juce::Point<float>(toX(threshold),
            toY(transferDb(threshold, threshold, ratio, makeup, mix)));
        const auto ratioPoint = juce::Point<float>(toX(6.0f),
            toY(transferDb(6.0f, threshold, ratio, makeup, mix)));
        for (const auto& point : { thresholdPoint, ratioPoint })
        {
            g.setColour(juce::Colour(yellow));
            g.fillEllipse(point.x - 8.0f, point.y - 8.0f, 16.0f, 16.0f);
            g.setColour(juce::Colour(0xff101617));
            g.fillEllipse(point.x - 3.0f, point.y - 3.0f, 6.0f, 6.0f);
        }
        g.fillEllipse(toX(inputDb) - 4.5f, toY(outputDb) - 4.5f, 9.0f, 9.0f);

        drawMeter(g, area.getX() + 18.0f, area.getY() + 25.0f, area.getHeight() - 58.0f,
                  inputDb, -60.0f, 0.0f, "INPUT EST.", juce::Colour(0xff4ac0aa));
        drawMeter(g, area.getRight() - 45.0f, area.getY() + 25.0f, area.getHeight() - 58.0f,
                  outputDb, -60.0f, 0.0f, "OUTPUT", juce::Colour(0xff4ac0aa));
        drawReductionMeter(g, area.getX() + 48.0f, area.getY() + 25.0f,
                           area.getHeight() - 58.0f, reduction);
        g.setColour(juce::Colour(text));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(localizedUiText("COMPRESSOR DA LAYER", activeUiLanguage.load()), juce::roundToInt(area.getX()), 4,
                   juce::roundToInt(area.getWidth()), 18,
                   juce::Justification::centred);
        g.setFont(juce::FontOptions(9.0f));
        g.setColour(juce::Colour(mutedText));
        g.drawText(localizedUiText("CURVA", activeUiLanguage.load()), juce::roundToInt(graph.getX()), juce::roundToInt(area.getBottom() - 17.0f),
                   juce::roundToInt(graph.getWidth()), 14,
                   juce::Justification::centred);
        g.setColour(juce::Colour(yellow));
        g.drawText(juce::String(reduction, 1) + " dB GR EST.", juce::roundToInt(graph.getX()),
                   juce::roundToInt(area.getY() + 5.0f), juce::roundToInt(graph.getWidth()), 14,
                   juce::Justification::centred);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const auto graph = graphBounds();
        const auto threshold = parameter("CompThreshold", -18.0f);
        const auto ratio = juce::jmax(1.0f, parameter("CompRatio", 4.0f));
        const auto makeup = parameter("CompMakeup", 0.0f);
        const auto mix = juce::jlimit(0.0f, 1.0f, parameter("Comp", 0.0f) / 100.0f);
        const auto thresholdPoint = juce::Point<float>(toX(graph, threshold),
            toY(graph, transferDb(threshold, threshold, ratio, makeup, mix)));
        const auto ratioPoint = juce::Point<float>(toX(graph, 6.0f),
            toY(graph, transferDb(6.0f, threshold, ratio, makeup, mix)));
        selectedHandle = event.position.getDistanceFrom(thresholdPoint)
                       <= event.position.getDistanceFrom(ratioPoint) ? 0 : 1;
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        const auto graph = graphBounds();
        if (selectedHandle == 0)
        {
            const auto threshold = juce::jmap(juce::jlimit(0.0f, 1.0f,
                (event.position.x - graph.getX()) / graph.getWidth()), -60.0f, 0.0f);
            setParameter("CompThreshold", threshold);
            if (onCurveChanged) onCurveChanged(0, threshold);
        }
        else
        {
            const auto ratio = juce::jmap(juce::jlimit(0.0f, 1.0f,
                (graph.getBottom() - event.position.y) / graph.getHeight()), 1.0f, 20.0f);
            setParameter("CompRatio", ratio);
            if (onCurveChanged) onCurveChanged(1, ratio);
        }
    }

    std::function<void(int, float)> onCurveChanged;

private:
    static float transferDb(float input, float threshold, float ratio,
                            float makeup, float mix) noexcept
    {
        const auto over = juce::jmax(0.0f, input - threshold);
        const auto reduction = over * (1.0f - 1.0f / ratio);
        const auto gain = (1.0f - mix) + mix
            * juce::Decibels::decibelsToGain(makeup - reduction);
        return input + juce::Decibels::gainToDecibels(juce::jmax(1.0e-6f, gain));
    }

    juce::Rectangle<float> graphBounds() const
    {
        auto area = getLocalBounds().toFloat().reduced(18.0f, 24.0f);
        auto graph = area.withX(area.getX() + 74.0f).withWidth(area.getWidth() - 148.0f);
        graph.removeFromBottom(25.0f);
        graph.removeFromTop(4.0f);
        return graph;
    }

    static float toX(juce::Rectangle<float> graph, float db)
    {
        return graph.getX() + (juce::jlimit(-60.0f, 6.0f, db) + 60.0f) / 66.0f * graph.getWidth();
    }

    static float toY(juce::Rectangle<float> graph, float db)
    {
        return graph.getBottom() - (juce::jlimit(-60.0f, 12.0f, db) + 60.0f) / 72.0f * graph.getHeight();
    }

    void setParameter(const char* suffix, float value)
    {
        if (auto* target = processor.parameters.getParameter(parameterName(suffix)))
            target->setValueNotifyingHost(target->convertTo0to1(value));
    }

    juce::String parameterName(const char* suffix) const
    {
        return "layer" + juce::String(layer + 1) + suffix;
    }

    float parameter(const char* suffix, float fallback) const
    {
        if (const auto* value = processor.parameters.getRawParameterValue(parameterName(suffix)))
            return value->load();
        return fallback;
    }

    static void drawMeter(juce::Graphics& g, float x, float y, float height,
                          float levelDb, float minimum, float maximum,
                          const char* label, juce::Colour colour)
    {
        auto meter = juce::Rectangle<float>(x, y, 18.0f, height);
        g.setColour(juce::Colour(0xff090d0f));
        g.fillRect(meter);
        const auto amount = juce::jlimit(0.0f, 1.0f, (levelDb - minimum) / (maximum - minimum));
        g.setColour(colour);
        g.fillRect(meter.withTop(meter.getBottom() - amount * meter.getHeight()));
        g.setColour(juce::Colour(mutedText));
        g.drawRect(meter, 1.0f);
        g.setFont(juce::FontOptions(8.0f, juce::Font::bold));
        g.drawText(label, juce::roundToInt(x - 18.0f), juce::roundToInt(meter.getBottom() + 4.0f), 54, 12,
                   juce::Justification::centred);
    }

    static void drawReductionMeter(juce::Graphics& g, float x, float y, float height, float reduction)
    {
        auto meter = juce::Rectangle<float>(x, y, 12.0f, height);
        g.setColour(juce::Colour(0xff090d0f));
        g.fillRect(meter);
        const auto amount = juce::jlimit(0.0f, 1.0f, reduction / 24.0f);
        g.setColour(juce::Colour(yellow));
        g.fillRect(meter.withTop(meter.getBottom() - amount * meter.getHeight()));
        g.setColour(juce::Colour(mutedText));
        g.drawRect(meter, 1.0f);
        g.setFont(juce::FontOptions(8.0f, juce::Font::bold));
        g.drawText("GR", juce::roundToInt(x - 9.0f), juce::roundToInt(meter.getBottom() + 4.0f), 30, 12,
                   juce::Justification::centred);
    }

    void timerCallback() override { if (isShowing()) repaint(); }

    ClassicPlayerAudioProcessor& processor;
    int layer = 0;
    int selectedHandle = -1;
};

class EqFilterButtonsPanel final : public juce::Component
{
public:
    EqFilterButtonsPanel(ClassicPlayerAudioProcessor& p, int layer)
        : processor(p), index(layer)
    {
        for (auto* button : { &highPass, &lowPass })
        {
            flatButton(*button);
            addAndMakeVisible(*button);
        }
        highPass.onClick = [this] { choose(true); };
        lowPass.onClick = [this] { choose(false); };
        refresh();
        setSize(700, 36);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced(90, 2);
        highPass.setBounds(row.removeFromLeft(row.getWidth() / 2).reduced(3, 0));
        lowPass.setBounds(row.reduced(3, 0));
    }

private:
    void refresh()
    {
        const auto config = processor.layerConfig(index);
        highPass.setButtonText(localizedUiText(config.highPassHz <= 20.5f ? "HIGH PASS: OFF"
            : "HIGH PASS: " + juce::String((int) config.highPassHz) + " Hz", activeUiLanguage.load()));
        lowPass.setButtonText(localizedUiText(config.lowPassHz >= 19950.0f ? "LOW PASS: OFF"
            : "LOW PASS: " + juce::String((int) (config.lowPassHz / 1000.0f)) + " kHz", activeUiLanguage.load()));
    }

    void choose(bool high)
    {
        const std::array<int, 7> highValues { 20, 60, 100, 160, 250, 400, 800 };
        const std::array<int, 7> lowValues { 20000, 16000, 12000, 8000, 6000, 4000, 2000 };
        juce::PopupMenu menu;
        for (int i = 0; i < 7; ++i)
        {
            const auto value = high ? highValues[(size_t) i] : lowValues[(size_t) i];
            menu.addItem(i + 1, (high ? value == 20 : value == 20000) ? "OFF"
                : high ? juce::String(value) + " Hz" : juce::String(value / 1000) + " kHz");
        }
        const juce::Component::SafePointer<EqFilterButtonsPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(high ? highPass : lowPass),
            [safe, high, highValues, lowValues](int chosen)
            {
                if (safe == nullptr || chosen <= 0) return;
                auto config = safe->processor.layerConfig(safe->index);
                if (high) config.highPassHz = (float) highValues[(size_t) (chosen - 1)];
                else config.lowPassHz = (float) lowValues[(size_t) (chosen - 1)];
                safe->processor.setLayerConfig(safe->index, config);
                safe->refresh();
            });
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::TextButton highPass, lowPass;
};

class LayerInputOptionsPanel final : public juce::Component
{
public:
    LayerInputOptionsPanel(ClassicPlayerAudioProcessor& p, int layer)
        : processor(p), index(layer)
    {
        setupToggle(modulationButton, "ModulationEnabled", "MODULATION DO TECLADO");
        setupToggle(pitchBendButton, "PitchBendEnabled", "PITCH BEND");
        refresh();
        setSize(620, 32);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(2, 1);
        const auto half = area.getWidth() / 2;
        modulationButton.setBounds(area.removeFromLeft(half).reduced(2, 0));
        pitchBendButton.setBounds(area.reduced(2, 0));
    }

private:
    void setupToggle(juce::TextButton& button, const juce::String& parameterName,
                     const juce::String& label)
    {
        flatButton(button);
        button.setClickingTogglesState(true);
        button.setTooltip(parameterName == "PitchBendEnabled"
            ? "Ativa ou bloqueia as mensagens MIDI de pitch bend nesta layer"
            : "Ativa ou desativa a modulação recebida pelo teclado");
        auto* target = &button;
        button.onClick = [this, target, parameterName] { apply(parameterName, *target); };
        button.setName(label);
        addAndMakeVisible(button);
    }

    void apply(const juce::String& parameterName, juce::TextButton& button)
    {
        if (auto* parameter = processor.parameters.getParameter(
                "layer" + juce::String(index + 1) + parameterName))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(
                button.getToggleState() ? 1.0f : 0.0f));
        refresh();
    }

    void refresh()
    {
        refreshToggle(modulationButton, "ModulationEnabled", "MODULATION DO TECLADO");
        refreshToggle(pitchBendButton, "PitchBendEnabled", "PITCH BEND");
    }

    void refreshToggle(juce::TextButton& button, const juce::String& parameterName,
                       const juce::String& label)
    {
        const auto* value = processor.parameters.getRawParameterValue(
            "layer" + juce::String(index + 1) + parameterName);
        const auto enabled = value != nullptr && value->load() >= 0.5f;
        button.setToggleState(enabled, juce::dontSendNotification);
        auto text = label + (enabled ? ": ON" : ": OFF");
        if (parameterName == "ModulationEnabled")
            text = localizedUiText(text, activeUiLanguage.load());
        button.setButtonText(text);
        button.setColour(juce::TextButton::buttonColourId,
                         enabled ? juce::Colour(0xff1b554e) : juce::Colour(panelLight));
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::TextButton modulationButton, pitchBendButton;
};

static void showParametricLayerEqEditor(
    ClassicPlayerAudioProcessor& processor, int layer, juce::Component* owner,
    std::function<void()> savePreset,
    std::function<void(std::function<void()>)> loadPreset,
    std::function<bool(const juce::String&, std::vector<juce::Component*>, int, bool)> dock = {})
{
    const auto prefix = "layer" + juce::String(layer + 1);
    const auto layerConfig = processor.layerConfig(layer);
    auto* dialog = new LayerEditorWindow(
        "EQ DA LAYER", "Equalizador parametrico de tres bandas: frequencia e ganho independentes.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = layer;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto value = [&processor, prefix](const juce::String& suffix, float fallback)
    {
        if (auto* parameter = processor.parameters.getRawParameterValue(prefix + suffix))
            return parameter->load();
        return fallback;
    };
    auto* knobs = new KnobEditorPanel({
        { "LOW FREQ Hz", value("EqLowFrequency", 220.0f), 40.0f, 2000.0f, 1.0f, 0 },
        { "LOW GAIN dB", value("EqLow", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "LOW Q", value("EqLowQ", 0.707f), 0.1f, 4.0f, 0.01f, 2 },
        { "MID FREQ Hz", value("EqMidFrequency", 1200.0f), 60.0f, 12000.0f, 1.0f, 0 },
        { "MID GAIN dB", value("EqMid", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "MID Q", value("EqMidQ", 1.0f), 0.1f, 20.0f, 0.01f, 2 },
        { "HIGH FREQ Hz", value("EqHighFrequency", 4200.0f), 1000.0f, 20000.0f, 1.0f, 0 },
        { "HIGH GAIN dB", value("EqHigh", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "HIGH Q", value("EqHighQ", 0.707f), 0.1f, 4.0f, 0.01f, 2 },
        { "LOW CUT Hz", layerConfig.highPassHz, 20.0f, 250.0f, 1.0f, 0 },
        { "HIGH CUT Hz", layerConfig.lowPassHz, 2000.0f, 20000.0f, 1.0f, 0 }
    }, 4);
    auto* graph = new ParametricEqGraph(processor, layer);
    knobs->useDenseGrid(true);
    auto refreshControls = [&processor, layer, prefix, knobs, graph]
    {
        const std::array<const char*, 9> names {
            "EqLowFrequency", "EqLow", "EqLowQ", "EqMidFrequency", "EqMid", "EqMidQ",
            "EqHighFrequency", "EqHigh", "EqHighQ"
        };
        for (int i = 0; i < 9; ++i)
            if (auto* value = processor.parameters.getRawParameterValue(prefix + names[(size_t) i]))
                knobs->setValue(i, value->load());
        const auto config = processor.layerConfig(layer);
        knobs->setValue(9, config.highPassHz);
        knobs->setValue(10, config.lowPassHz);
        graph->repaint();
    };
    dialog->addCustomComponent(new CentredEditorPanel(new EffectPresetFilePanel(
        std::move(savePreset),
        [loadPreset = std::move(loadPreset), refreshControls]
        {
            loadPreset(refreshControls);
        }), 700));
    const auto contentWidth = editorContentWidth(owner, 1050);
    dialog->addCustomComponent(new SideBySideEditorPanel(graph, knobs, contentWidth, 244));
    dialog->setSize(contentWidth + 52, 448);
    graph->onPointChanged = [knobs](int band, float frequency, float gain)
    {
        const auto first = band * 3;
        knobs->setValue(first, frequency);
        knobs->setValue(first + 1, gain);
    };
    const auto apply = [&processor, layer, prefix, knobs]
    {
        const std::array<const char*, 9> names {
            "EqLowFrequency", "EqLow", "EqLowQ", "EqMidFrequency", "EqMid", "EqMidQ",
            "EqHighFrequency", "EqHigh", "EqHighQ"
        };
        for (int i = 0; i < 9; ++i)
            if (auto* parameter = processor.parameters.getParameter(prefix + names[(size_t) i]))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(knobs->value(i)));
        auto config = processor.layerConfig(layer);
        config.highPassHz = juce::jlimit(20.0f, 250.0f, knobs->value(9));
        config.lowPassHz = juce::jlimit(2000.0f, 20000.0f, knobs->value(10));
        processor.setLayerConfig(layer, config);
    };
    knobs->setOnValueChange(apply);
    {
        const std::array<const char*, 9> eqNames {
            "EqLowFrequency", "EqLow", "EqLowQ", "EqMidFrequency", "EqMid", "EqMidQ",
            "EqHighFrequency", "EqHigh", "EqHighQ"
        };
        for (int i = 0; i < 9; ++i) knobs->setItemProperty(i, "midiParameter", prefix + eqNames[(size_t) i]);
        knobs->setItemProperty(9, "midiKey", "pk:hpf:" + juce::String(layer));
        knobs->setItemProperty(10, "midiKey", "pk:lpf:" + juce::String(layer));
    }
    dialog->fitWithinApp(owner);
    if (dockSubAlert(dock, dialog, "EQ")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [&processor](int) { juce::ignoreUnused(processor); }), true);
}

// Black panel knob in the style of the Minimoog Model D: ticked arc, white pointer.
class MoogKnobLook final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float pos,
                          float startAngle, float endAngle, juce::Slider&) override
    {
        const auto bounds = juce::Rectangle<float>((float) x, (float) y, (float) width, (float) height);
        const auto centre = bounds.getCentre();
        const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f - 5.0f;
        g.setColour(juce::Colour(0xffe8dcb8).withAlpha(0.8f));
        for (int i = 0; i < 11; ++i)
        {
            const float a = startAngle + (endAngle - startAngle) * (float) i / 10.0f;
            const juce::Point<float> d(std::sin(a), -std::cos(a));
            g.drawLine({ centre + d * (radius + 1.5f), centre + d * (radius + (i % 5 == 0 ? 5.0f : 3.5f)) }, 1.2f);
        }
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff4c4c4f), centre.x - radius * 0.4f, centre.y - radius * 0.6f,
                                               juce::Colour(0xff0a0a0b), centre.x, centre.y + radius, true));
        g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colour(0xff77777a));
        g.drawEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f, 1.2f);
        g.setColour(juce::Colour(0xff151516));
        g.fillEllipse(centre.x - radius * 0.7f, centre.y - radius * 0.7f, radius * 1.4f, radius * 1.4f);
        const float angle = startAngle + pos * (endAngle - startAngle);
        const juce::Point<float> d(std::sin(angle), -std::cos(angle));
        g.setColour(juce::Colours::white);
        g.drawLine({ centre + d * (radius * 0.2f), centre + d * (radius * 0.92f) }, 2.8f);
    }
};

class AnalogSynthEditorPanel final : public juce::Component, private juce::Timer
{
public:
    explicit AnalogSynthEditorPanel(const AnalogSynthEngine::Config& source, int layer = -1)
        : initial(source),
          sourceAtOpen(source),
          waves { source.oscillator1Wave, source.oscillator2Wave, source.oscillator3Wave },
          knobs({
              { "OSC 1 LEVEL", source.oscillator1Level * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "OSC 2 LEVEL", source.oscillator2Level * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "OSC 3 LEVEL", source.oscillator3Level * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "OSC 2 TUNE", source.oscillator2Semitones, -24.0f, 24.0f, 1.0f, 0 },
              { "OSC 3 TUNE", source.oscillator3Semitones, -24.0f, 24.0f, 1.0f, 0 },
              { "NOISE", source.noiseLevel * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "CUTOFF", source.cutoff, 0.0f, 100.0f, 0.0f, 2 },
              { "EMPHASIS", source.resonance * 100.0f, 0.0f, 100.0f, 0.0f, 2 },
              { "FILTER CONTOUR", source.filterEnvelopeAmount * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "ATTACK ms", source.ampAttackMs, 1.0f, 2000.0f, 1.0f, 0 },
              { "DECAY ms", source.ampDecayMs, 1.0f, 5000.0f, 1.0f, 0 },
              { "SUSTAIN", source.ampSustain * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "RELEASE ms", source.ampReleaseMs, 0.0f, 5000.0f, 1.0f, 0 },
              { "LFO RATE Hz", source.lfoRateHz, 0.05f, 20.0f, 0.01f, 2 },
              { "LFO PITCH", source.lfoToPitch, 0.0f, 12.0f, 0.1f, 1 },
              { "LFO FILTER", source.lfoToFilter, 0.0f, 100.0f, 1.0f, 0 },
              { "DRIVE", source.mixerDrive * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "KEY TRACK", source.filterKeyboardTracking * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "MOD WHEEL", source.modWheelToFilter * 100.0f, 0.0f, 100.0f, 1.0f, 0 },
              { "OSC 1 RANGE", source.oscillator1Semitones, -24.0f, 24.0f, 1.0f, 0 },
              { "GLIDE ms", source.glideMs, 0.0f, 2000.0f, 1.0f, 0 },
              { "FILTER ATTACK", source.filterAttackMs, 1.0f, 2000.0f, 1.0f, 0 },
              { "FILTER DECAY", source.filterDecayMs, 1.0f, 5000.0f, 1.0f, 0 },
              { "FILTER SUSTAIN", source.filterSustain * 100.0f, 0.0f, 100.0f, 1.0f, 0 }
          }, 6)
    {
        configureWaveButton(wave1, 0);
        configureWaveButton(wave2, 1);
        configureWaveButton(wave3, 2);
        configureSwitch(oscillator1On, "OSC 1 ON", source.oscillator1Enabled);
        configureSwitch(oscillator2On, "OSC 2 ON", source.oscillator2Enabled);
        configureSwitch(oscillator3On, "OSC 3 ON", source.oscillator3Enabled);
        configureSwitch(pinkNoise, "PINK NOISE", source.pinkNoise);
        configureMonoPoly(source.monophonic);
        presetBox.addItem("INICIAL", 1);
        for (size_t i = 0; i < AnalogBrowserPresets::bank.size(); ++i)
        {
            const auto& p = AnalogBrowserPresets::bank[i];
            presetBox.addItem("[" + juce::String(p.category) + "] " + p.name, static_cast<int>(i) + 2);
        }
        presetBox.setSelectedId(1, juce::dontSendNotification);
        presetBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
        presetBox.setColour(juce::ComboBox::textColourId, juce::Colour(text));
        presetBox.setColour(juce::ComboBox::outlineColourId, juce::Colour(paletteLine));
        presetBox.onChange = [this]
        {
            applyFactoryPreset(presetBox.getSelectedId());
            // Preset selection is an audible action: update the layer now so
            // changing the name never requires a second confirmation click.
            if (onPresetChanged)
                onPresetChanged(config());
            else if (onConfigChanged)
                onConfigChanged(config());
        };
        addAndMakeVisible(presetBox);
        addAndMakeVisible(wave1);
        addAndMakeVisible(wave2);
        addAndMakeVisible(wave3);
        addAndMakeVisible(oscillator1On);
        addAndMakeVisible(oscillator2On);
        addAndMakeVisible(oscillator3On);
        addAndMakeVisible(pinkNoise);
        addAndMakeVisible(monoPoly);
        if (layer >= 0)
            for (int k = 0; k < 24; ++k)
                knobs.setItemProperty(k, "midiKey", "pk:ana:" + juce::String(layer) + ":" + juce::String(k));
        knobs.useExternalLayout(true);
        knobs.setInterceptsMouseClicks(false, true);
        {
            static const std::array<const char*, 24> names {
                "OSC 1 LEVEL", "OSC 2 LEVEL", "OSC 3 LEVEL", "OSC 2 TUNE", "OSC 3 TUNE", "NOISE",
                "CUTOFF", "EMPHASIS", "CONTOUR AMT", "ATTACK", "AMP DECAY", "AMP SUSTAIN", "RELEASE",
                "LFO RATE", "LFO PITCH", "LFO FILTER", "DRIVE", "KEY TRACK", "MOD WHEEL",
                "OSC 1 RANGE", "GLIDE", "FLT ATTACK", "FLT DECAY", "FLT SUSTAIN" };
            for (int k = 0; k < 24; ++k)
            {
                auto& slider = knobs.sliderAt(k);
                slider.setLookAndFeel(&moogLook);
                slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
                slider.setRotaryParameters(juce::degreesToRadians(-150.0f), juce::degreesToRadians(150.0f), true);
                slider.setPopupDisplayEnabled(true, true, this);
                auto& label = knobs.labelAt(k);
                label.setText(names[(size_t) k], juce::dontSendNotification);
                label.setFont(juce::FontOptions(9.0f, juce::Font::bold));
                label.setColour(juce::Label::textColourId, juce::Colour(0xffe8dcb8));
                label.setInterceptsMouseClicks(false, false);
            }
            // The layer controls below own cutoff, attack and release.
            for (int k : { 6, 9, 12 }) { knobs.sliderAt(k).setVisible(false); knobs.labelAt(k).setVisible(false); }
            hint.setText(juce::String::fromUTF8("CUTOFF, ATTACK e RELEASE: controles da camada, abaixo"), juce::dontSendNotification);
            hint.setFont(juce::FontOptions(8.5f));
            hint.setColour(juce::Label::textColourId, juce::Colour(0xffb59a5c));
            hint.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(hint);
        }
        knobs.setOnValueChange([this] { if (onConfigChanged) onConfigChanged(config()); });
        for (auto* button : { &oscillator1On, &oscillator2On, &oscillator3On, &pinkNoise })
            button->onClick = [this] { if (onConfigChanged) onConfigChanged(config()); };
        addAndMakeVisible(knobs);
        // Four complete rows of hardware-style knobs need this height; a
        // shorter panel clipped the lower controls and made the footer appear
        // to overlap the editor content.
        // Keep the Analog editor compact enough for notebook displays while
        // preserving all four rows of controls and the oscilloscope.
        setSize(760, 330);
    }

    void setPresetOnlyMode()
    {
        presetOnly = true;
        stopTimer(); // No oscilloscope is visible in the preset-only editor.
        for (auto* component : { static_cast<juce::Component*>(&wave1),
                                 static_cast<juce::Component*>(&wave2),
                                 static_cast<juce::Component*>(&wave3),
                                 static_cast<juce::Component*>(&oscillator1On),
                                 static_cast<juce::Component*>(&oscillator2On),
                                 static_cast<juce::Component*>(&oscillator3On),
                                 static_cast<juce::Component*>(&pinkNoise),
                                 static_cast<juce::Component*>(&monoPoly),
                                 static_cast<juce::Component*>(&knobs) })
            component->setVisible(false);
        setSize(600, 86);
        resized();
        repaint();
    }

    AnalogSynthEngine::Config config() const
    {
        auto result = initial;
        result.oscillator1Wave = waves[0]; result.oscillator2Wave = waves[1]; result.oscillator3Wave = waves[2];
        result.oscillator1Level = knobs.value(0) / 100.0f; result.oscillator2Level = knobs.value(1) / 100.0f;
        result.oscillator3Level = knobs.value(2) / 100.0f; result.oscillator2Semitones = knobs.value(3);
        result.oscillator3Semitones = knobs.value(4); result.noiseLevel = knobs.value(5) / 100.0f;
        result.cutoff = knobs.value(6); result.resonance = knobs.value(7) / 100.0f;
        result.filterEnvelopeAmount = knobs.value(8) / 100.0f; result.ampAttackMs = knobs.value(9);
        result.ampDecayMs = knobs.value(10); result.ampSustain = knobs.value(11) / 100.0f;
        result.ampReleaseMs = knobs.value(12); result.lfoRateHz = knobs.value(13);
        result.lfoToPitch = knobs.value(14); result.lfoToFilter = knobs.value(15);
        result.glideMs = knobs.value(20);
        result.oscillator1Semitones = knobs.value(19);
        result.filterAttackMs = knobs.value(21);
        result.filterDecayMs = knobs.value(22);
        result.filterSustain = knobs.value(23) / 100.0f;
        result.mixerDrive = knobs.value(16) / 100.0f;
        result.filterKeyboardTracking = knobs.value(17) / 100.0f;
        result.modWheelToFilter = knobs.value(18) / 100.0f;
        result.oscillator1Enabled = oscillator1On.getToggleState();
        result.oscillator2Enabled = oscillator2On.getToggleState();
        result.oscillator3Enabled = oscillator3On.getToggleState();
        result.pinkNoise = pinkNoise.getToggleState();
        result.monophonic = monoPoly.getToggleState();
        result.routing.mono = result.monophonic;
        // Keep the editor's filter value in the same signal path used by the
        // layer mixer. This makes the common Cutoff control and the Analog
        // panel operate on the same parameter instead of two disconnected
        // filters.
        result.routing.cutoff = result.cutoff;
        return result;
    }

    std::function<void(const AnalogSynthEngine::Config&)> onPresetChanged;
    std::function<void(const AnalogSynthEngine::Config&)> onConfigChanged;

    void paint(juce::Graphics& g) override
    {
        if (presetOnly)
        {
            paintControlCard(g, getLocalBounds().toFloat().reduced(1.0f));
            g.setColour(juce::Colour(mutedText));
            g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
            g.drawText(localizedUiText(initial.browserCompatible ? "PRESET ANALOG - BROWSER 12 dB"
                                                                 : "PRESET ANALOG - LEGADO",
                                        activeUiLanguage.load()),
                       16, 8, juce::jmin(280, getWidth() / 3) - 24,
                       getHeight() - 16, juce::Justification::centredLeft);
            return;
        }

        const auto w = (float) getWidth(), h = (float) getHeight();
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff8f4c22), 0, 0, juce::Colour(0xff4d230d), 0, h, false));
        g.fillAll();
        g.setColour(juce::Colour(0xff2e1507).withAlpha(0.25f));
        for (int y = 3; y < getHeight(); y += 4) g.drawHorizontalLine(y, 0.0f, w);
        g.setColour(juce::Colour(0xffe8dcb8));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText("CLASSIC KEYS ANALOG", 18, 6, 230, 24, juce::Justification::left);
        const auto panel = juce::Rectangle<float>(12.0f, 36.0f, w - 24.0f, h - 44.0f);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff2a2b2e), 0, panel.getY(), juce::Colour(0xff151618), 0, panel.getBottom(), false));
        g.fillRoundedRectangle(panel, 6.0f);
        g.setColour(juce::Colour(0xff050505)); g.drawRoundedRectangle(panel, 6.0f, 2.0f);
        const std::array<const char*, 4> titles { "OSCILLATOR BANK", "MIXER", "MODIFIERS", "OUTPUT" };
        for (size_t i = 0; i < 4; ++i)
        {
            const auto r = sections[i].toFloat();
            g.setColour(juce::Colour(0xff050505).withAlpha(0.45f)); g.fillRoundedRectangle(r, 4.0f);
            g.setColour(juce::Colour(0xff3a3b3f)); g.drawRoundedRectangle(r, 4.0f, 1.0f);
            g.setColour(juce::Colour(0xffb59a5c));
            g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
            g.drawText(titles[i], sections[i].withHeight(22), juce::Justification::centred);
        }
    }

    void timerCallback() override
    {
        stopTimer();
    }

    void resized() override
    {
        if (presetOnly)
        {
            const auto labelWidth = juce::jmin(280, getWidth() / 3);
            presetBox.setBounds(labelWidth, (getHeight() - 34) / 2,
                                juce::jmax(120, getWidth() - labelWidth - 16), 34);
            return;
        }
        const int w = getWidth(), h = getHeight();
        presetBox.setBounds(250, 8, juce::jmin(300, w - 270), 22);
        knobs.setBounds(getLocalBounds());
        const int px = 12, py = 36, pw = w - 24, ph = h - 44, gap = 6;
        const int usable = pw - gap * 5;
        const std::array<float, 4> fractions { 0.27f, 0.21f, 0.29f, 0.23f };
        int x = px + gap;
        for (size_t i = 0; i < 4; ++i)
        {
            const int width = juce::roundToInt((float) usable * fractions[i]);
            sections[i] = { x, py + 5, width, ph - 10 };
            x += width + gap;
        }
        const auto place = [this](int k, const juce::Rectangle<int>& sec, int col, int cols, int row)
        {
            const int rowH = (sec.getHeight() - 30) / 3;
            const int cw = sec.getWidth() / cols;
            const int ks = juce::jmin(54, cw - 6, rowH - 16);
            const int cx = sec.getX() + col * cw;
            const int y = sec.getY() + 26 + row * rowH;
            knobs.sliderAt(k).setBounds(cx + (cw - ks) / 2, y, ks, ks);
            knobs.labelAt(k).setBounds(cx, y + ks, cw, 12);
        };
        const auto& osc = sections[0];
        const int oscRowH = (osc.getHeight() - 30) / 3;
        const std::array<int, 3> oscKnobs { 19, 3, 4 };
        std::array<juce::TextButton*, 3> waveButtons { &wave1, &wave2, &wave3 };
        std::array<juce::TextButton*, 3> onButtons { &oscillator1On, &oscillator2On, &oscillator3On };
        const int leftW = osc.getWidth() * 4 / 10;
        for (int r = 0; r < 3; ++r)
        {
            const int ks = juce::jmin(54, leftW - 6, oscRowH - 16);
            const int y = osc.getY() + 26 + r * oscRowH;
            knobs.sliderAt(oscKnobs[(size_t) r]).setBounds(osc.getX() + (leftW - ks) / 2, y, ks, ks);
            knobs.labelAt(oscKnobs[(size_t) r]).setBounds(osc.getX(), y + ks, leftW, 12);
            const int bx = osc.getX() + leftW + 2, bw = osc.getWidth() - leftW - 8;
            waveButtons[(size_t) r]->setBounds(bx, y + 2, bw, 24);
            onButtons[(size_t) r]->setBounds(bx, y + 30, bw, 20);
        }
        const auto& mix = sections[1];
        place(0, mix, 0, 2, 0); place(1, mix, 1, 2, 0);
        place(2, mix, 0, 2, 1); place(5, mix, 1, 2, 1);
        place(16, mix, 0, 2, 2);
        {
            const int cw = mix.getWidth() / 2, rowH = (mix.getHeight() - 30) / 3;
            pinkNoise.setBounds(mix.getX() + cw + 4, mix.getY() + 26 + 2 * rowH + 10, cw - 8, 24);
        }
        const auto& mod = sections[2];
        place(7, mod, 0, 3, 0); place(8, mod, 1, 3, 0); place(17, mod, 2, 3, 0);
        place(21, mod, 0, 3, 1); place(22, mod, 1, 3, 1); place(23, mod, 2, 3, 1);
        place(10, mod, 0, 3, 2); place(11, mod, 1, 3, 2);
        {
            const int cw = mod.getWidth() / 3, rowH = (mod.getHeight() - 30) / 3;
            hint.setBounds(mod.getX() + 2 * cw, mod.getY() + 26 + 2 * rowH + 6, cw, 48);
        }
        const auto& out = sections[3];
        place(13, out, 0, 2, 0); place(14, out, 1, 2, 0);
        place(15, out, 0, 2, 1); place(18, out, 1, 2, 1);
        place(20, out, 0, 2, 2);
        {
            const int cw = out.getWidth() / 2, rowH = (out.getHeight() - 30) / 3;
            monoPoly.setBounds(out.getX() + cw + 4, out.getY() + 26 + 2 * rowH + 10, cw - 8, 24);
        }
    }

private:
    void applyFactoryPreset(int preset)
    {
        if (preset <= 1)
        {
            setFromConfig(sourceAtOpen);
            return;
        }

        setFromConfig(AnalogBrowserPresets::config(
            static_cast<size_t>(juce::jlimit(2, 33, preset) - 2), sourceAtOpen.routing));
    }

    void setFromConfig(const AnalogSynthEngine::Config& value)
    {
        initial = value; waves = { value.oscillator1Wave, value.oscillator2Wave, value.oscillator3Wave };
        wave1.setButtonText("OSC 1 - " + waveformName(waves[0])); wave2.setButtonText("OSC 2 - " + waveformName(waves[1]));
        wave3.setButtonText("OSC 3 - " + waveformName(waves[2]));
        knobs.setValue(0, value.oscillator1Level * 100.0f); knobs.setValue(1, value.oscillator2Level * 100.0f);
        knobs.setValue(2, value.oscillator3Level * 100.0f); knobs.setValue(3, value.oscillator2Semitones);
        knobs.setValue(4, value.oscillator3Semitones); knobs.setValue(5, value.noiseLevel * 100.0f);
        knobs.setValue(6, value.cutoff); knobs.setValue(7, value.resonance * 100.0f);
        knobs.setValue(8, value.filterEnvelopeAmount * 100.0f); knobs.setValue(9, value.ampAttackMs);
        knobs.setValue(10, value.ampDecayMs); knobs.setValue(11, value.ampSustain * 100.0f);
        knobs.setValue(12, value.ampReleaseMs); knobs.setValue(13, value.lfoRateHz);
        knobs.setValue(14, value.lfoToPitch); knobs.setValue(15, value.lfoToFilter);
        knobs.setValue(16, value.mixerDrive * 100.0f);
        knobs.setValue(17, value.filterKeyboardTracking * 100.0f);
        knobs.setValue(18, value.modWheelToFilter * 100.0f);
        knobs.setValue(19, value.oscillator1Semitones); knobs.setValue(20, value.glideMs);
        knobs.setValue(21, value.filterAttackMs); knobs.setValue(22, value.filterDecayMs);
        knobs.setValue(23, value.filterSustain * 100.0f);
        oscillator1On.setToggleState(value.oscillator1Enabled, juce::dontSendNotification);
        oscillator2On.setToggleState(value.oscillator2Enabled, juce::dontSendNotification);
        oscillator3On.setToggleState(value.oscillator3Enabled, juce::dontSendNotification);
        pinkNoise.setToggleState(value.pinkNoise, juce::dontSendNotification);
        monoPoly.setToggleState(value.monophonic, juce::dontSendNotification);
        updateMonoPolyText();
    }

    static juce::String waveformName(AnalogSynthEngine::Waveform waveform)
    {
        switch (waveform) { case AnalogSynthEngine::Waveform::triangle: return "TRIANGLE"; case AnalogSynthEngine::Waveform::saw: return "SAW"; case AnalogSynthEngine::Waveform::square: return "SQUARE"; case AnalogSynthEngine::Waveform::pulse: return "PULSE"; case AnalogSynthEngine::Waveform::sine: return "SINE"; case AnalogSynthEngine::Waveform::reverseSaw: return "REV SAW"; }
        return "SAW";
    }

    void configureWaveButton(juce::TextButton& button, int oscillator)
    {
        flatButton(button); button.setClickingTogglesState(false); auto* buttonPtr = &button;
        button.onClick = [this, oscillator, buttonPtr]
        {
            auto value = static_cast<int>(waves[(size_t) oscillator]);
            waves[(size_t) oscillator] = static_cast<AnalogSynthEngine::Waveform>((value + 1) % 6);
            buttonPtr->setButtonText("OSC " + juce::String(oscillator + 1) + " - " + waveformName(waves[(size_t) oscillator]));
            if (onConfigChanged) onConfigChanged(config());
        };
        button.setButtonText("OSC " + juce::String(oscillator + 1) + " - " + waveformName(waves[(size_t) oscillator]));
    }

    void configureSwitch(juce::TextButton& button, const juce::String& label, bool enabled)
    {
        flatButton(button);
        button.setClickingTogglesState(true);
        button.setButtonText(label);
        button.setToggleState(enabled, juce::dontSendNotification);
        button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff1f8f89));
        button.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    }

    void configureMonoPoly(bool monophonic)
    {
        flatButton(monoPoly);
        monoPoly.setClickingTogglesState(true);
        monoPoly.setToggleState(monophonic, juce::dontSendNotification);
        monoPoly.onClick = [this] { updateMonoPolyText(); if (onConfigChanged) onConfigChanged(config()); };
        updateMonoPolyText();
    }

    void updateMonoPolyText()
    {
        monoPoly.setButtonText(monoPoly.getToggleState() ? "MONO / LEGATO" : "POLI");
    }

    AnalogSynthEngine::Config initial, sourceAtOpen;
    std::array<AnalogSynthEngine::Waveform, 3> waves;
    juce::ComboBox presetBox;
    juce::TextButton wave1, wave2, wave3;
    juce::TextButton oscillator1On, oscillator2On, oscillator3On, pinkNoise, monoPoly;
    MoogKnobLook moogLook;
    juce::Label hint;
    std::array<juce::Rectangle<int>, 4> sections;
    KnobEditorPanel knobs;
    float scopePhase = 0.0f;
    bool presetOnly = false;
};

class EngineProgramSavePanel final : public juce::Component
{
public:
    EngineProgramSavePanel(ClassicPlayerAudioProcessor& p, int layer, juce::String engine)
        : processor(p), index(layer), engineName(std::move(engine))
    {
        flatButton(saveButton);
        saveButton.setButtonText("Exportar Preset");
        saveButton.setTooltip(juce::String::fromUTF8("Exporta a programação completa para um arquivo portátil."));
        saveButton.onClick = [this]
        {
            auto name = (engineName + " - Layer " + juce::String(index + 1))
                .retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_()");
            const auto destination = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                .getChildFile(name + ".ckprogram");
            chooser = std::make_unique<juce::FileChooser>(localizedUiText("Exportar Preset Classic Player", activeUiLanguage.load()),
                                                          destination, "*.ckprogram");
            const juce::Component::SafePointer<EngineProgramSavePanel> safe(this);
            chooser->launchAsync(juce::FileBrowserComponent::saveMode
                                 | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting,
                [safe](const juce::FileChooser& selectedFile)
                {
                    if (safe == nullptr || selectedFile.getResult() == juce::File{}) return;
                    juce::File saved;
                    const auto result = safe->processor.saveProgramToFile(selectedFile.getResult(), saved);
                    if (result.failed())
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                               "Falha ao exportar", result.getErrorMessage());
                    else
                        safe->status.setText("EXPORTADO: " + saved.getFullPathName(), juce::dontSendNotification);
                });
        };
        status.setJustificationType(juce::Justification::centredLeft);
        status.setColour(juce::Label::textColourId,juce::Colour(mutedText));
        status.setText("Exporta um arquivo .ckprogram que pode ser importado em outro Classic Player.",juce::dontSendNotification);
        addAndMakeVisible(saveButton);addAndMakeVisible(status);setSize(600,36);
    }
    void resized() override
    {
        auto row = getLocalBounds().reduced(2, 0);
        saveButton.setBounds(row.removeFromLeft(row.getWidth() / 4).reduced(1, 0));
        status.setBounds(row.reduced(8, 0));
    }
private:
    ClassicPlayerAudioProcessor& processor;int index;juce::String engineName;juce::TextButton saveButton;juce::Label status;
    std::unique_ptr<juce::FileChooser> chooser;
};

class SplitLearnControls final : public juce::Component, private juce::Timer
{
public:
    SplitLearnControls(ClassicPlayerAudioProcessor& p, int layer,
                       juce::ComboBox& low, juce::ComboBox& high)
        : processor(p), index(layer), lowBox(low), highBox(high)
    {
        for (auto* label : { &lowLabel, &highLabel })
        {
            label->setJustificationType(juce::Justification::centred);
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            label->setFont(juce::FontOptions(9.0f, juce::Font::bold));
            addAndMakeVisible(*label);
        }
        for (auto* button : { &lowButton, &highButton, &resetButton })
        {
            flatButton(*button);
            addAndMakeVisible(*button);
        }
        lowButton.onClick = [this] { processor.beginSplitLearn(index, false); refresh(); };
        highButton.onClick = [this] { processor.beginSplitLearn(index, true); refresh(); };
        resetButton.onClick = [this] { processor.resetLayerSplit(index); refresh(); };
        lowButton.setTooltip("Clique e toque a nota mais grave no teclado MIDI ou virtual. Clique novamente para cancelar.");
        highButton.setTooltip("Clique e toque a nota mais aguda no teclado MIDI ou virtual. Clique novamente para cancelar.");
        resetButton.setTooltip("Restaurar toda a faixa de notas (0 a 127), sem alterar oitava ou canal MIDI.");
        refresh();
        startTimerHz(15);
    }
    ~SplitLearnControls() override { stopTimer(); processor.cancelSplitLearn(index); }
    void resized() override
    {
        auto area = getLocalBounds();
        area.removeFromTop(juce::jmin(14, getHeight() / 4));
        auto labels = area.removeFromTop(juce::jmin(10, area.getHeight() / 3));
        const auto third = labels.getWidth() / 3;
        lowLabel.setBounds(labels.removeFromLeft(third));
        highLabel.setBounds(labels.removeFromLeft(third));
        area = area.removeFromTop(juce::jmin(34, area.getHeight()));
        const auto width = area.getWidth() / 2;
        lowButton.setBounds(area.removeFromLeft(width).reduced(1));
        highButton.setBounds(area.removeFromLeft(width).reduced(1));
        resetButton.setBounds(area.reduced(1));
    }
    void paint(juce::Graphics& g) override
    {
        auto heading = getLocalBounds().removeFromTop(16);
        g.setColour(juce::Colour(mutedText));
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        const auto centre = heading.getCentreX();
        g.drawText("SPLIT POINT", centre - 48, 0, 96, 14, juce::Justification::centred);
        g.setColour(juce::Colour(mutedText).withAlpha(0.65f));
        g.drawLine(2.0f, 8.0f, static_cast<float>(centre - 51), 8.0f);
        g.drawLine(static_cast<float>(centre + 51), 8.0f,
                   static_cast<float>(getWidth() - 2), 8.0f);
    }
private:
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh()
    {
        const auto config = processor.layerConfig(index);
        lowBox.setSelectedId(config.lowNote + 1, juce::dontSendNotification);
        highBox.setSelectedId(config.highNote + 1, juce::dontSendNotification);
        lowButton.setButtonText(processor.isSplitLearning(index, false) ? "TOQUE..." : "GRAVE");
        highButton.setButtonText(processor.isSplitLearning(index, true) ? "TOQUE..." : "AGUDO");
    }
    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::ComboBox& lowBox;
    juce::ComboBox& highBox;
    juce::Label lowLabel { {}, "NOTA BAIXA" }, highLabel { {}, "NOTA ALTA" };
    juce::TextButton lowButton, highButton, resetButton { "RESET" };
};

class Sf2EditorPanel final : public juce::Component
{
public:
    Sf2EditorPanel(ClassicPlayerAudioProcessor& p, int layer,
                   std::function<void()> onInstrumentChanged)
        : processor(p), index(layer), splitControls(p, layer, lowNoteBox, highNoteBox),
          instrumentChanged(std::move(onInstrumentChanged))
    {
        for (auto* box : { &libraryBox, &presetBox, &deviceBox })
            box->getProperties().set("uiDataItems", true);
        for (auto* label : { &categoryLabel, &libraryLabel, &presetLabel, &modeLabel,
                             &sustainLabel, &channelLabel, &deviceLabel, &octaveLabel,
                             &velocityLabel, &polyphonyLabel, &velocityLowLabel, &velocityHighLabel })
        {
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            label->setFont(juce::FontOptions(11.0f, juce::Font::bold));
            addAndMakeVisible(*label);
        }
        categoryLabel.setText("CATEGORIA", juce::dontSendNotification);
        libraryLabel.setText("BIBLIOTECA SF2", juce::dontSendNotification);
        presetLabel.setText("PRESET", juce::dontSendNotification);
        modeLabel.setText("MODO", juce::dontSendNotification);
        sustainLabel.setText("SUSTAIN", juce::dontSendNotification);
        channelLabel.setText("CANAL MIDI", juce::dontSendNotification);
        deviceLabel.setText("ENTRADA MIDI", juce::dontSendNotification);
        octaveLabel.setText("OITAVA", juce::dontSendNotification);
        velocityLabel.setText("VELOCIDADE", juce::dontSendNotification);
        polyphonyLabel.setText("POLIFONIA", juce::dontSendNotification);
        velocityLowLabel.setText("VEL. MIN", juce::dontSendNotification);
        velocityHighLabel.setText("VEL. MAX", juce::dontSendNotification);

        for (const auto& category : ClassicPlayerAudioProcessor::soundFontCategories())
            categoryBox.addItem(category, categoryBox.getNumItems() + 1);
        categoryBox.setSelectedId(1, juce::dontSendNotification);
        categoryBox.onChange = [this] { rebuildLibrary(); };
        libraryBox.onChange = [this]
        {
            const auto selected = libraryBox.getSelectedItemIndex();
            if (juce::isPositiveAndBelow(selected, libraryFiles.size()))
            {
                const auto result = processor.loadSoundFont(index, libraryFiles.getReference(selected),
                                                            selectedCategoryId(categoryBox));
                if (result.failed())
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                           "Falha ao carregar SF2", result.getErrorMessage());
                else
                {
                    rebuildPresets();
                    if (instrumentChanged) instrumentChanged();
                }
            }
        };
        presetBox.onChange = [this]
        {
            const auto selected = presetBox.getSelectedItemIndex();
            if (juce::isPositiveAndBelow(selected, (int) presets.size()))
                processor.selectLayerPreset(index, presets[(size_t) selected].bank,
                                             presets[(size_t) selected].program);
        };
        importButton.setButtonText("IMPORTAR SF2");
        deleteButton.setButtonText("EXCLUIR SF2");
        flatButton(importButton); flatButton(deleteButton);
        importButton.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser>(localizedUiText("Importar SoundFont", activeUiLanguage.load()), juce::File{}, "*.sf2");
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this](const juce::FileChooser& c)
                {
   #if JUCE_ANDROID
                    const auto source = androidChooserInput(c);
   #else
                    const auto source = c.getResult();
   #endif
                    if (!source.existsAsFile()) return;
                    juce::File imported;
                    const auto result = processor.importSoundFont(source, selectedCategoryId(categoryBox), imported);
                    if (result.failed())
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                               "Falha ao importar SF2", result.getErrorMessage());
                    else
                    {
                        const auto loadResult = processor.loadSoundFont(index, imported, selectedCategoryId(categoryBox));
                        if (loadResult.failed())
                            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                   "Falha ao carregar SF2", loadResult.getErrorMessage());
                        else
                        {
                            rebuildLibrary();
                            if (instrumentChanged) instrumentChanged();
                        }
                    }
                });
        };
        deleteButton.onClick = [this]
        {
            const auto selected = libraryBox.getSelectedItemIndex();
            if (juce::isPositiveAndBelow(selected, libraryFiles.size()))
            {
                processor.deleteLibrarySoundFont(libraryFiles.getReference(selected));
                rebuildLibrary();
                if (instrumentChanged) instrumentChanged();
            }
        };
        for (auto* box : { &categoryBox, &libraryBox, &presetBox, &modeBox, &sustainBox,
                           &channelBox, &deviceBox, &octaveBox, &lowNoteBox, &highNoteBox,
                           &velocityBox, &polyphonyBox, &velocityLowBox, &velocityHighBox })
        {
            addAndMakeVisible(*box);
            box->setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
            box->setColour(juce::ComboBox::textColourId, juce::Colour(text));
        }
        velocityLabel.setVisible(false);
        velocityBox.setVisible(false);
        sensitivityButton.setButtonText("DESLIGAR SENSIBILIDADE");
        sensitivityButton.setClickingTogglesState(true);
        sensitivityButton.setTooltip("Usa velocity fixa de 100 e preserva a curva editada para reativar depois.");
        sensitivityButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.velocitySensitivityOff = sensitivityButton.getToggleState();
            processor.setLayerConfig(index, config);
        };
        flatButton(sensitivityButton);
        addAndMakeVisible(sensitivityButton);
        addAndMakeVisible(importButton); addAndMakeVisible(deleteButton);
        addAndMakeVisible(splitControls);
        // Split boundaries are set by playing the desired notes; the old note
        // dropdowns duplicated that function and forced the three learn
        // buttons into a cramped third column.
        lowNoteBox.setVisible(false);
        highNoteBox.setVisible(false);
        modeBox.addItem("POLI", 1); modeBox.addItem("MONO / LEGATO", 2); modeBox.addItem("PORTAMENTO", 3);
        sustainBox.addItem("SUSTAIN ON", 1); sustainBox.addItem("SUSTAIN OFF", 2);
        channelBox.addItem("MIDI OMNI", 1);
        for (int channel = 1; channel <= 16; ++channel) channelBox.addItem("MIDI CH " + juce::String(channel), channel + 1);
        for (int value = -4; value <= 4; ++value) octaveBox.addItem((value > 0 ? "+" : "") + juce::String(value) + " OIT", value + 5);
        for (int note = 0; note < 128; ++note) { lowNoteBox.addItem(midiNoteName(note), note + 1); highNoteBox.addItem(midiNoteName(note), note + 1); }
        velocityBox.addItem("VEL LINEAR", 1); velocityBox.addItem("VEL SOFT", 2); velocityBox.addItem("VEL HARD", 3);
        velocityBox.addItem("VEL EDITADA", 5);
        for (int voices = 64; voices <= Sf2Engine::maxPolyphonyPerLayer; voices += 32)
            polyphonyBox.addItem(juce::String(voices) + " VOZES", voices);
        for (int velocity = 1; velocity <= 127; ++velocity)
        {
            velocityLowBox.addItem(juce::String(velocity), velocity);
            velocityHighBox.addItem(juce::String(velocity), velocity);
        }
        for (auto* box : { &modeBox, &sustainBox, &channelBox, &octaveBox, &lowNoteBox, &highNoteBox,
                           &velocityBox, &polyphonyBox, &velocityLowBox, &velocityHighBox })
            box->onChange = [this] { applyRouting(); };
        deviceBox.addItem("TODOS OS CONTROLADORES", 1);
        for (const auto& device : processor.availableMidiDevices())
            deviceBox.addItem(device.name, deviceBox.getNumItems() + 1);
        deviceBox.setTooltip("Standalone: selecione a porta MIDI que envia as notas. No VST, escolha a porta CONTROLLER do Numa como entrada MIDI da faixa no Ableton/DAW e ajuste aqui o canal da zona.");
        deviceBox.onChange = [this]
        {
            const auto selected = deviceBox.getSelectedId() - 2;
            const auto devices = processor.availableMidiDevices();
            processor.setLayerMidiDevice(index, juce::isPositiveAndBelow(selected, devices.size())
                                                   ? devices.getReference(selected).identifier : juce::String{});
        };
        refreshFromProcessor();
        setSize(700, 430);
    }

    void useCompactLayout(bool shouldUse) { compactLayout = shouldUse; resized(); }

    void paint(juce::Graphics& g) override
    {
        const auto card = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(juce::Colour(0xff2a3a52).withAlpha(0.55f));
        g.fillRoundedRectangle(card, 6.0f);
        g.setColour(juce::Colour(0xff3b4d68));
        g.drawRoundedRectangle(card, 6.0f, 1.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 6);
        auto header = area.removeFromTop(82);
        auto actions = header.removeFromRight(header.getWidth() * 2 / 5);
        header.removeFromRight(12);
        auto category = header.removeFromLeft(header.getWidth() / 3);
        categoryLabel.setBounds(category.removeFromTop(20));
        categoryBox.setBounds(category.removeFromTop(34).reduced(2));
        header.removeFromLeft(8);
        libraryLabel.setBounds(header.removeFromTop(20));
        libraryBox.setBounds(header.removeFromTop(34).reduced(2));
        auto top = actions.removeFromTop(36);
        importButton.setBounds(top.removeFromLeft(top.getWidth() / 2).reduced(2));
        deleteButton.setBounds(top.reduced(2));
        presetLabel.setBounds(actions.removeFromLeft(52));
        presetBox.setBounds(actions.reduced(2, 5));
        const int cell = area.getWidth() / 5;
        auto place = [](juce::Rectangle<int> r, juce::Label& label, juce::ComboBox& box)
        {
            label.setBounds(r.removeFromTop(16));
            box.setBounds(r.removeFromTop(juce::jmin(34, r.getHeight())).reduced(3, 1));
        };
        auto routing = area.removeFromTop(50);
        place(routing.removeFromLeft(cell), modeLabel, modeBox);
        place(routing.removeFromLeft(cell), sustainLabel, sustainBox);
        place(routing.removeFromLeft(cell), channelLabel, channelBox);
        place(routing.removeFromLeft(cell), deviceLabel, deviceBox);
        place(routing, octaveLabel, octaveBox);
        auto split = area.removeFromTop(juce::jlimit(32, 60, area.getHeight() - 46));
        sensitivityButton.setBounds(split.removeFromLeft(area.getWidth() / 3).reduced(3, 8));
        splitControls.setBounds(split.reduced(3, 0));
        auto range = area.removeFromTop(50);
        const int third = range.getWidth() / 3;
        place(range.removeFromLeft(third), polyphonyLabel, polyphonyBox);
        place(range.removeFromLeft(third), velocityLowLabel, velocityLowBox);
        place(range, velocityHighLabel, velocityHighBox);
    }

private:
    void selectCurrentCategory()
    {
        const auto path = processor.soundFontPath(index);
        if (path.isEmpty()) return;

        const auto categories = ClassicPlayerAudioProcessor::soundFontCategories();
        const auto parentCategory = juce::File(path).getParentDirectory().getFileName();
        int selected = categories.indexOf(parentCategory);

        // Imported files from older versions may live directly in the library
        // root, so use the actual file membership as a reliable fallback.
        if (selected < 0)
        {
            for (int category = 0; category < categories.size(); ++category)
            {
                const auto files = processor.librarySoundFonts(categories[category]);
                for (const auto& file : files)
                    if (file.getFullPathName() == path)
                    {
                        selected = category;
                        break;
                    }
                if (selected >= 0) break;
            }
        }
        if (selected >= 0)
            categoryBox.setSelectedId(selected + 1, juce::dontSendNotification);
    }

    void rebuildLibrary()
    {
        libraryFiles = processor.librarySoundFonts(selectedCategoryId(categoryBox));
        libraryBox.clear(juce::dontSendNotification);
        const auto currentPath = processor.soundFontPath(index);
        int selectedId = 0;
        for (int i = 0; i < libraryFiles.size(); ++i)
        {
            const auto& file = libraryFiles.getReference(i);
            libraryBox.addItem(file.getFileNameWithoutExtension(), i + 1);
            if (file.getFullPathName() == currentPath) selectedId = i + 1;
        }
        libraryBox.setTextWhenNothingSelected("ESCOLHA O SF2");
        if (selectedId > 0)
            libraryBox.setSelectedId(selectedId, juce::dontSendNotification);
        rebuildPresets();
    }
    void rebuildPresets()
    {
        presets.clear(); presetBox.clear(juce::dontSendNotification);
        presets = processor.layerPresets(index);
        for (int i = 0; i < (int) presets.size(); ++i) presetBox.addItem(juce::String(presets[(size_t) i].bank) + ": " + presets[(size_t) i].name, i + 1);
        const auto selectedBank = processor.layerPresetBank(index);
        const auto selectedProgram = processor.layerPresetProgram(index);
        for (int i = 0; i < (int) presets.size(); ++i)
            if (presets[(size_t) i].bank == selectedBank && presets[(size_t) i].program == selectedProgram)
            {
                presetBox.setSelectedId(i + 1, juce::dontSendNotification);
                break;
            }
    }
    void refreshFromProcessor()
    {
        const auto config = processor.layerConfig(index);
        modeBox.setSelectedId(config.portamento ? 3 : config.mono ? 2 : 1, juce::dontSendNotification);
        sustainBox.setSelectedId(config.sustainEnabled ? 1 : 2, juce::dontSendNotification);
        channelBox.setSelectedId(config.midiChannel + 1, juce::dontSendNotification);
        octaveBox.setSelectedId(config.octave + 5, juce::dontSendNotification);
        lowNoteBox.setSelectedId(config.lowNote + 1, juce::dontSendNotification);
        highNoteBox.setSelectedId(config.highNote + 1, juce::dontSendNotification);
        velocityBox.setSelectedId(config.velocityCurve + 1, juce::dontSendNotification);
        sensitivityButton.setToggleState(config.velocitySensitivityOff, juce::dontSendNotification);
        polyphonyBox.setSelectedId(config.polyphony, juce::dontSendNotification);
        velocityLowBox.setSelectedId(config.lowVelocity, juce::dontSendNotification);
        velocityHighBox.setSelectedId(config.highVelocity, juce::dontSendNotification);
        const auto selectedDevice = processor.layerMidiDevice(index);
        int selectedDeviceId = 1;
        const auto devices = processor.availableMidiDevices();
        for (int device = 0; device < devices.size(); ++device)
            if (devices.getReference(device).identifier == selectedDevice)
            {
                selectedDeviceId = device + 2;
                break;
            }
        deviceBox.setSelectedId(selectedDeviceId, juce::dontSendNotification);
        selectCurrentCategory();
        rebuildLibrary();
    }
    void applyRouting()
    {
        auto config = processor.layerConfig(index);
        config.mono = modeBox.getSelectedId() == 2; config.portamento = modeBox.getSelectedId() == 3;
        config.sustainEnabled = sustainBox.getSelectedId() != 2; config.midiChannel = channelBox.getSelectedId() - 1;
        config.octave = octaveBox.getSelectedId() - 5; config.lowNote = lowNoteBox.getSelectedId() - 1; config.highNote = highNoteBox.getSelectedId() - 1;
        config.velocityCurve = velocityBox.getSelectedId() - 1;
        if (polyphonyBox.getSelectedId() > 0)
            config.polyphony = juce::jlimit(64, Sf2Engine::maxPolyphonyPerLayer,
                                           polyphonyBox.getSelectedId());
        config.lowVelocity = juce::jlimit(1, 127, velocityLowBox.getSelectedId());
        config.highVelocity = juce::jlimit(config.lowVelocity, 127, velocityHighBox.getSelectedId());
        velocityHighBox.setSelectedId(config.highVelocity, juce::dontSendNotification);
        processor.setLayerConfig(index, config);
    }
    ClassicPlayerAudioProcessor& processor; int index;
    bool compactLayout = false;
    juce::Label categoryLabel, libraryLabel, presetLabel, modeLabel, sustainLabel, channelLabel, deviceLabel, octaveLabel, velocityLabel, polyphonyLabel,
                velocityLowLabel, velocityHighLabel;
    juce::TextButton sensitivityButton;
    juce::ComboBox categoryBox, libraryBox, presetBox, modeBox, sustainBox, channelBox, deviceBox, octaveBox, lowNoteBox, highNoteBox,
                   velocityBox, polyphonyBox, velocityLowBox, velocityHighBox;
    SplitLearnControls splitControls;
    std::function<void()> instrumentChanged;
    juce::TextButton importButton, deleteButton; juce::Array<juce::File> libraryFiles; std::vector<Sf2Engine::Preset> presets;
    std::unique_ptr<juce::FileChooser> chooser;
};

class LayerRoutingEditorPanel final : public juce::Component, private juce::Timer
{
public:
    LayerRoutingEditorPanel(ClassicPlayerAudioProcessor& p, int layer)
        : processor(p), index(layer), splitControls(p, layer, lowNoteBox, highNoteBox)
    {
        const auto layerType = processor.layerType(index);
        fixedAnalogPolyphony = layerType == ClassicPlayerAudioProcessor::LayerType::analog;
        velocityHandledExternally = layerType == ClassicPlayerAudioProcessor::LayerType::nord
            || layerType == ClassicPlayerAudioProcessor::LayerType::nordSample
            || layerType == ClassicPlayerAudioProcessor::LayerType::dx7;
        addAndMakeVisible(splitControls);
        deviceBox.getProperties().set("uiDataItems", true);
        const std::array<std::pair<juce::Label*, const char*>, 9> fields {{
            { &modeLabel, "MODO" }, { &sustainLabel, "SUSTAIN" },
            { &channelLabel, "CANAL MIDI" }, { &deviceLabel, "ENTRADA MIDI" },
            { &octaveLabel, "OITAVA" }, { &velocityLabel, "VELOCIDADE" },
            { &polyphonyLabel, "POLIFONIA" },
            { &velocityLowLabel, "VEL. MIN" }, { &velocityHighLabel, "VEL. MAX" }
        }};
        for (const auto& field : fields)
        {
            field.first->setText(field.second, juce::dontSendNotification);
            field.first->setColour(juce::Label::textColourId, juce::Colour(text));
            field.first->setFont(juce::FontOptions(10.0f, juce::Font::bold));
            addAndMakeVisible(*field.first);
        }
        for (auto* box : { &modeBox, &sustainBox, &channelBox, &deviceBox,
                           &octaveBox, &lowNoteBox, &highNoteBox, &velocityBox, &polyphonyBox,
                           &velocityLowBox, &velocityHighBox })
        {
            box->setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
            box->setColour(juce::ComboBox::textColourId, juce::Colour(text));
            addAndMakeVisible(*box);
        }
        lowNoteBox.setVisible(false);
        highNoteBox.setVisible(false);
        if (velocityHandledExternally)
        {
            velocityLabel.setVisible(false);
            velocityBox.setVisible(false);
        }
        sensitivityButton.setButtonText("DESLIGAR SENSIBILIDADE");
        sensitivityButton.setClickingTogglesState(true);
        sensitivityButton.setTooltip("Toca cada nota com velocity fixa de 100; a curva editada fica salva para quando reativar.");
        sensitivityButton.onClick = [this]
        {
            auto config = processor.layerConfig(index);
            config.velocitySensitivityOff = sensitivityButton.getToggleState();
            processor.setLayerConfig(index, config);
        };
        flatButton(sensitivityButton);
        addAndMakeVisible(sensitivityButton);
        sensitivityButton.setVisible(true);
        modeBox.addItem("POLI", 1); modeBox.addItem("MONO / LEGATO", 2); modeBox.addItem("PORTAMENTO", 3);
        sustainBox.addItem("SUSTAIN ON", 1); sustainBox.addItem("SUSTAIN OFF", 2);
        channelBox.addItem("MIDI OMNI", 1);
        for (int channel = 1; channel <= 16; ++channel)
            channelBox.addItem("MIDI CH " + juce::String(channel), channel + 1);
        deviceBox.addItem("TODOS OS CONTROLADORES", 1);
        for (const auto& device : processor.availableMidiDevices())
            deviceBox.addItem(device.name, deviceBox.getNumItems() + 1);
        deviceBox.setTooltip("Standalone: selecione a porta MIDI que envia as notas. No VST, escolha a porta CONTROLLER do Numa como entrada MIDI da faixa no Ableton/DAW e ajuste aqui o canal da zona.");
        for (int value = -4; value <= 4; ++value)
            octaveBox.addItem((value > 0 ? "+" : "") + juce::String(value) + " OIT", value + 5);
        for (int note = 0; note < 128; ++note)
        {
            lowNoteBox.addItem(midiNoteName(note), note + 1);
            highNoteBox.addItem(midiNoteName(note), note + 1);
        }
        velocityBox.addItem("VEL LINEAR", 1); velocityBox.addItem("VEL SOFT", 2); velocityBox.addItem("VEL HARD", 3);
        velocityBox.addItem("VEL CALIBRADA", 4);
        velocityBox.addItem("VEL EDITADA", 5);
        for (int voices = 64; voices <= Sf2Engine::maxPolyphonyPerLayer; voices += 32)
            polyphonyBox.addItem(juce::String(voices) + " VOZES", voices);
        for (int velocity = 1; velocity <= 127; ++velocity)
        {
            velocityLowBox.addItem(juce::String(velocity), velocity);
            velocityHighBox.addItem(juce::String(velocity), velocity);
        }
        for (auto* box : { &modeBox, &sustainBox, &channelBox, &octaveBox,
                           &lowNoteBox, &highNoteBox, &velocityBox, &polyphonyBox,
                           &velocityLowBox, &velocityHighBox })
            box->onChange = [this] { applyRouting(); };
        deviceBox.onChange = [this]
        {
            const auto selected = deviceBox.getSelectedId() - 2;
            const auto devices = processor.availableMidiDevices();
            processor.setLayerMidiDevice(index, juce::isPositiveAndBelow(selected, devices.size())
                                                   ? devices.getReference(selected).identifier : juce::String{});
        };
        const auto isNord = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
        calibrationButton.onClick = [this] { handleCalibrationButton(); };
        calibrationCancelButton.onClick = [this]
        {
            processor.cancelNordVelocityCalibration(index);
            calibrationFeedback.clear();
            refreshCalibrationControls();
        };
        addAndMakeVisible(calibrationButton);
        addAndMakeVisible(calibrationCancelButton);
        addAndMakeVisible(calibrationStatus);
        calibrationButton.setVisible(false);
        calibrationCancelButton.setVisible(false);
        calibrationStatus.setVisible(false);
        calibrationStatus.setColour(juce::Label::textColourId, juce::Colour(mutedText));
        calibrationStatus.setFont(juce::FontOptions(10.0f));
        polyphonyLabel.setVisible(!fixedAnalogPolyphony);
        polyphonyBox.setVisible(!fixedAnalogPolyphony);
        refresh();
        setSize(700, isNord ? 186 : 160);
        // Legacy calibration is no longer exposed in the NPNO routing panel.
    }

    ~LayerRoutingEditorPanel() override
    {
        stopTimer();
        if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord
            && processor.nordVelocityCalibrationStage(index) >= 0)
            processor.cancelNordVelocityCalibration(index);
    }

    void useDx7Layout() { dx7Layout = true; resized(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(8, 4);
        auto calibration = area.removeFromBottom(calibrationButton.isVisible() ? 28 : 0);
        auto place = [](juce::Rectangle<int> r, juce::Label& label, juce::ComboBox& box)
        {
            label.setBounds(r.removeFromTop(16));
            box.setBounds(r.removeFromTop(juce::jmin(34, r.getHeight())).reduced(3, 1));
        };
        if (dx7Layout)
        {
            const auto quarter = area.getWidth() / 4;
            auto midi = area.removeFromTop(48);
            place(midi.removeFromLeft(quarter), modeLabel, modeBox);
            place(midi.removeFromLeft(quarter), sustainLabel, sustainBox);
            place(midi.removeFromLeft(quarter), channelLabel, channelBox);
            place(midi, deviceLabel, deviceBox);
                area.removeFromTop(7);
            auto split = area.removeFromTop(58);
            place(split.removeFromLeft(quarter), octaveLabel, octaveBox);
            splitControls.setBounds(split.reduced(3, 0));
            area.removeFromTop(7);
            auto velocity = area.removeFromTop(48);
            sensitivityButton.setBounds(velocity.removeFromLeft(quarter).reduced(3, 8));
            place(velocity.removeFromLeft(quarter), polyphonyLabel, polyphonyBox);
            place(velocity.removeFromLeft(quarter), velocityLowLabel, velocityLowBox);
            place(velocity, velocityHighLabel, velocityHighBox);
            velocityLabel.setBounds({}); velocityBox.setBounds({});
            return;
        }
        auto routing = area.removeFromTop(juce::jmin(48, area.getHeight() / 3));
        const auto fifth = routing.getWidth() / 5;
        place(routing.removeFromLeft(fifth), modeLabel, modeBox);
        place(routing.removeFromLeft(fifth), sustainLabel, sustainBox);
        place(routing.removeFromLeft(fifth), channelLabel, channelBox);
        place(routing.removeFromLeft(fifth), deviceLabel, deviceBox);
        place(routing, octaveLabel, octaveBox);
        auto split = area.removeFromTop(juce::jlimit(32, 60, area.getHeight() - 46));
        sensitivityButton.setBounds(split.removeFromLeft(area.getWidth() / 3).reduced(3, 8));
        splitControls.setBounds(split.reduced(3, 0));
        velocityLabel.setBounds({}); velocityBox.setBounds({});
        auto range = area;
        if (fixedAnalogPolyphony)
        {
            polyphonyLabel.setBounds({}); polyphonyBox.setBounds({});
            place(range.removeFromLeft(range.getWidth()/2), velocityLowLabel, velocityLowBox);
            place(range, velocityHighLabel, velocityHighBox);
        }
        else
        {
            const auto third = range.getWidth() / 3;
            place(range.removeFromLeft(third), polyphonyLabel, polyphonyBox);
            place(range.removeFromLeft(third), velocityLowLabel, velocityLowBox);
            place(range, velocityHighLabel, velocityHighBox);
        }
        if (calibrationButton.isVisible())
        {
            calibrationButton.setBounds(calibration.removeFromLeft(168).reduced(2, 1));
            calibrationCancelButton.setBounds(calibration.removeFromLeft(92).reduced(2, 1));
            calibrationStatus.setBounds(calibration.reduced(4, 1));
        }
    }

private:
    bool dx7Layout = false;
    void timerCallback() override { if (isShowing()) refreshCalibrationControls(); }

    void handleCalibrationButton()
    {
        const auto stage = processor.nordVelocityCalibrationStage(index);
        juce::Result result = juce::Result::ok();
        if (stage < 0)
            result = processor.beginNordVelocityCalibration(index);
        else if (processor.nordVelocityCalibrationCount(index) >= 5 && stage < 2)
            result = processor.advanceNordVelocityCalibration(index);
        else if (processor.nordVelocityCalibrationCount(index) >= 5)
            result = processor.finishNordVelocityCalibration(index);
        if (result.failed())
            calibrationFeedback = result.getErrorMessage();
        else
            calibrationFeedback.clear();
        refreshCalibrationControls();
        refresh();
    }

    void refreshCalibrationControls()
    {
        if (!calibrationButton.isVisible()) return;
        const auto stage = processor.nordVelocityCalibrationStage(index);
        const auto count = processor.nordVelocityCalibrationCount(index);
        const auto config = processor.layerConfig(index);
        velocityBox.setItemEnabled(4,
            processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord
                && config.velocityCalibrationEnabled);
        if (stage < 0)
        {
            calibrationButton.setButtonText(config.velocityCalibrationEnabled
                ? "RECALIBRAR VELOCITY" : "CALIBRAR VELOCITY");
            calibrationButton.setEnabled(true);
            calibrationCancelButton.setVisible(false);
            juce::String status = config.velocityCalibrationEnabled
                ? "Perfil salvo para a entrada MIDI selecionada."
                : "Calibre 5 toques suaves, medios e fortes para ativar.";
            if (calibrationFeedback.isNotEmpty()) status = calibrationFeedback;
            calibrationStatus.setText(status, juce::dontSendNotification);
            return;
        }

        const std::array<const char*, 3> levels {{ "suave", "medio", "forte" }};
        calibrationCancelButton.setVisible(true);
        calibrationButton.setEnabled(count >= 5);
        if (stage < 2)
            calibrationButton.setButtonText(stage == 0 ? "PROXIMO: MEDIO" : "PROXIMO: FORTE");
        else
            calibrationButton.setButtonText("CONCLUIR CALIBRACAO");
        auto status = "Toque 5 notas " + juce::String(levels[(size_t) stage])
                    + " (" + juce::String(count) + "/5)";
        if (calibrationFeedback.isNotEmpty()) status = calibrationFeedback;
        calibrationStatus.setText(status, juce::dontSendNotification);
    }

    void refresh()
    {
        const auto config = processor.layerConfig(index);
        modeBox.setSelectedId(config.portamento ? 3 : config.mono ? 2 : 1, juce::dontSendNotification);
        sustainBox.setSelectedId(config.sustainEnabled ? 1 : 2, juce::dontSendNotification);
        channelBox.setSelectedId(config.midiChannel + 1, juce::dontSendNotification);
        octaveBox.setSelectedId(config.octave + 5, juce::dontSendNotification);
        lowNoteBox.setSelectedId(config.lowNote + 1, juce::dontSendNotification);
        highNoteBox.setSelectedId(config.highNote + 1, juce::dontSendNotification);
        velocityBox.setItemEnabled(4,
            processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord
                && config.velocityCalibrationEnabled);
        velocityBox.setSelectedId(config.velocityCurve + 1, juce::dontSendNotification);
        sensitivityButton.setToggleState(config.velocitySensitivityOff, juce::dontSendNotification);
        polyphonyBox.setSelectedId(config.polyphony, juce::dontSendNotification);
        velocityLowBox.setSelectedId(config.lowVelocity, juce::dontSendNotification);
        velocityHighBox.setSelectedId(config.highVelocity, juce::dontSendNotification);
        refreshCalibrationControls();
        int selectedDeviceId = 1;
        const auto selectedDevice = processor.layerMidiDevice(index);
        const auto devices = processor.availableMidiDevices();
        for (int device = 0; device < devices.size(); ++device)
            if (devices.getReference(device).identifier == selectedDevice)
            {
                selectedDeviceId = device + 2;
                break;
            }
        deviceBox.setSelectedId(selectedDeviceId, juce::dontSendNotification);
    }

    void applyRouting()
    {
        auto config = processor.layerConfig(index);
        config.mono = modeBox.getSelectedId() == 2;
        config.portamento = modeBox.getSelectedId() == 3;
        config.sustainEnabled = sustainBox.getSelectedId() != 2;
        config.midiChannel = channelBox.getSelectedId() - 1;
        config.octave = octaveBox.getSelectedId() - 5;
        config.lowNote = lowNoteBox.getSelectedId() - 1;
        config.highNote = highNoteBox.getSelectedId() - 1;
        config.polyphony = fixedAnalogPolyphony ? AnalogSynthEngine::voicesPerLayer
            : juce::jlimit(64, Sf2Engine::maxPolyphonyPerLayer, polyphonyBox.getSelectedId());
        config.lowVelocity = juce::jlimit(1, 127, velocityLowBox.getSelectedId());
        config.highVelocity = juce::jlimit(config.lowVelocity, 127, velocityHighBox.getSelectedId());
        velocityHighBox.setSelectedId(config.highVelocity, juce::dontSendNotification);
        if (!velocityHandledExternally && !config.velocitySensitivityOff)
            config.velocityCurve = juce::jlimit(0, 4,
                                                velocityBox.getSelectedId() - 1);
        processor.setLayerConfig(index, config);
    }

    ClassicPlayerAudioProcessor& processor;
    int index = 0;
    bool velocityHandledExternally = false;
    bool fixedAnalogPolyphony = false;
    juce::Label modeLabel, sustainLabel, channelLabel, deviceLabel, octaveLabel,
                velocityLabel, polyphonyLabel, velocityLowLabel, velocityHighLabel;
    juce::TextButton sensitivityButton;
    juce::ComboBox modeBox, sustainBox, channelBox, deviceBox, octaveBox,
                   lowNoteBox, highNoteBox, velocityBox, polyphonyBox,
                   velocityLowBox, velocityHighBox;
    SplitLearnControls splitControls;
    juce::TextButton calibrationButton { "CALIBRAR VELOCITY" }, calibrationCancelButton { "CANCELAR" };
    juce::Label calibrationStatus;
    juce::String calibrationFeedback;
};

class LayerMidiLearnPanel final : public juce::Component, private juce::Timer
{
public:
    LayerMidiLearnPanel(ClassicPlayerAudioProcessor& p, int layer)
        : processor(p), index(layer)
    {
        const std::array<const char*, 5> names {{ "VOLUME", "CUTOFF", "REVERB", "COMP", "MUTE" }};
        const std::array<ClassicPlayerAudioProcessor::LearnTarget, 5> targets {{
            ClassicPlayerAudioProcessor::LearnTarget::volume,
            ClassicPlayerAudioProcessor::LearnTarget::cutoff,
            ClassicPlayerAudioProcessor::LearnTarget::reverb,
            ClassicPlayerAudioProcessor::LearnTarget::compressor,
            ClassicPlayerAudioProcessor::LearnTarget::mute
        }};
        for (int i = 0; i < 5; ++i)
        {
            labels[(size_t) i].setText(names[(size_t) i], juce::dontSendNotification);
            labels[(size_t) i].setColour(juce::Label::textColourId, juce::Colour(text));
            labels[(size_t) i].setFont(juce::FontOptions(9.0f, juce::Font::bold));
            labels[(size_t) i].setJustificationType(juce::Justification::centred);
            addAndMakeVisible(labels[(size_t) i]);
            flatButton(buttons[(size_t) i]);
            buttons[(size_t) i].setButtonText("LEARN");
            buttons[(size_t) i].setTooltip(juce::String::fromUTF8("Clique novamente para cancelar; clique com o botão direito para excluir o mapeamento."));
            buttons[(size_t) i].onClick = [this, target = targets[(size_t) i]]
            {
                processor.beginMidiLearn(index, target);
                refresh();
            };
            buttons[(size_t) i].onClearMapping = [this, target = targets[(size_t) i]]
            {
                processor.clearMidiLearn(index, target);
                refresh();
            };
            addAndMakeVisible(buttons[(size_t) i]);
        }
        setSize(520, 52);
        refresh();
        startTimerHz(12);
    }

    ~LayerMidiLearnPanel() override { stopTimer(); }

    void timerCallback() override { if (isShowing()) refresh(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(4, 2);
        const auto width = area.getWidth() / 5;
        for (int i = 0; i < 5; ++i)
        {
            auto cell = area.removeFromLeft(width);
            labels[(size_t) i].setBounds(cell.removeFromTop(juce::jmin(12, cell.getHeight() / 3)));
            buttons[(size_t) i].setBounds(cell.reduced(2, 1));
        }
    }

private:
    void refresh()
    {
        using Target = ClassicPlayerAudioProcessor::LearnTarget;
        const std::array<Target, 5> targets {{ Target::volume, Target::cutoff,
                                                Target::reverb, Target::compressor, Target::mute }};
        for (int i = 0; i < 5; ++i)
        {
            const auto cc = processor.midiLearnCC(index, targets[(size_t) i]);
            const auto channel = processor.midiLearnChannel(index, targets[(size_t) i]);
            const auto learning = processor.isMidiLearning(index, targets[(size_t) i]);
            buttons[(size_t) i].setButtonText(localizedUiText(learning ? "MOVA O CC"
                : cc < 0 ? "LEARN" : "CC " + juce::String(cc)
                    + (channel > 0 ? " C" + juce::String(channel) : juce::String{}),
                activeUiLanguage.load()));
        }
    }

    ClassicPlayerAudioProcessor& processor;
    int index = 0;
    std::array<juce::Label, 5> labels;
    std::array<MidiLearnButton, 5> buttons;
};

class Dx7EditorPanel final : public juce::Component
{
public:
    static constexpr int preferredHeight = 94; // Two full-height rows with compact insets.

    Dx7EditorPanel(ClassicPlayerAudioProcessor& p, int layer) : processor(p), index(layer)
    {
        bankBox.getProperties().set("uiDataItems", true);
        patchBox.getProperties().set("uiDataItems", true);
        bankLabel.setText("BANCO DX7", juce::dontSendNotification);
        patchLabel.setText("TIMBRE DX7", juce::dontSendNotification);
        for (auto* label : { &bankLabel, &patchLabel })
        {
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            label->setFont(juce::FontOptions(12.0f, juce::Font::bold));
            addAndMakeVisible(*label);
        }
        flatButton(importButton);
        flatButton(deleteButton);
        importButton.setButtonText("IMPORTAR DX7");
        deleteButton.setButtonText("EXCLUIR DX7");
        importButton.setTooltip("Importar banco ou voz DX7 em formato SysEx (.syx)");
        deleteButton.setTooltip("Excluir o banco DX7 selecionado da biblioteca");
        importButton.onClick = [this] { chooseDx7(); };
        deleteButton.onClick = [this] { deleteSelectedBank(); };
        addAndMakeVisible(importButton);
        addAndMakeVisible(deleteButton);
        rebuildBanks();
        bankBox.onChange = [this]
        {
            const auto selected = bankBox.getSelectedItemIndex();
            const auto banksNow = processor.libraryDx7Banks();
            deleteButton.setEnabled(juce::isPositiveAndBelow(selected, banksNow.size()));
            if (juce::isPositiveAndBelow(selected, banksNow.size()))
            {
                processor.loadDx7(index, banksNow.getReference(selected));
                rebuildPatches();
            }
        };
        patchBox.onChange = [this]
        {
            const auto selected = patchBox.getSelectedItemIndex();
            if (selected >= 0) processor.selectDx7Patch(index, selected);
        };
        addAndMakeVisible(bankBox);
        addAndMakeVisible(patchBox);
        rebuildPatches();
        setSize(560, preferredHeight);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 8);
        auto row = area.removeFromTop(34);
        const auto labelWidth = juce::jmin(116, getWidth() / 6);
        bankLabel.setBounds(row.removeFromLeft(labelWidth));
        auto actions = row.removeFromRight(row.getWidth() * 2 / 5);
        deleteButton.setBounds(actions.removeFromRight(actions.getWidth() / 2).reduced(3, 0));
        importButton.setBounds(actions.reduced(3, 0));
        bankBox.setBounds(row.reduced(3, 0));
        const auto bankFieldWidth = bankBox.getWidth();
        area.removeFromTop(8);
        row = area.removeFromTop(34);
        patchLabel.setBounds(row.removeFromLeft(labelWidth));
        patchBox.setBounds(row.removeFromLeft(bankFieldWidth + 6).reduced(3, 0));
    }

private:
    void deleteSelectedBank()
    {
        const auto selected = bankBox.getSelectedItemIndex();
        const auto banks = processor.libraryDx7Banks();
        if (!juce::isPositiveAndBelow(selected, banks.size())) return;
        const auto file = banks.getReference(selected);
        const juce::Component::SafePointer<Dx7EditorPanel> safe(this);
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon, "Excluir DX7",
            "Excluir '" + file.getFileName() + "' da biblioteca?",
            "Excluir", "Cancelar", this,
            juce::ModalCallbackFunction::create([safe, file](int answer)
            {
                if (safe == nullptr || answer == 0) return;
                const auto result = safe->processor.deleteLibraryDx7Bank(file);
                if (result.failed())
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon, "Falha ao excluir DX7",
                        result.getErrorMessage());
                safe->rebuildBanks();
                safe->rebuildPatches();
            }));
    }

    void rebuildBanks()
    {
        bankBox.clear(juce::dontSendNotification);
        const auto banks = processor.libraryDx7Banks();
        for (int i = 0; i < banks.size(); ++i)
            bankBox.addItem(banks.getReference(i).getFileNameWithoutExtension(), i + 1);
        bankBox.setTextWhenNothingSelected("BIBLIOTECA DX7 VAZIA");
        const auto selected = processor.dx7Path(index).isNotEmpty()
            ? banks.indexOf(juce::File(processor.dx7Path(index))) : -1;
        bankBox.setSelectedItemIndex(selected, juce::dontSendNotification);
        deleteButton.setEnabled(juce::isPositiveAndBelow(selected, banks.size()));
    }

    void chooseDx7()
    {
        fileChooser = std::make_unique<juce::FileChooser>(
            localizedUiText("Escolha um arquivo DX7 SysEx", activeUiLanguage.load()), juce::File{}, "*.syx;*.SYX");
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                                 | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& chooser)
            {
   #if JUCE_ANDROID
                const auto file = androidChooserInput(chooser);
   #else
                const auto file = chooser.getResult();
   #endif
                if (file == juce::File{}) return;
                importButton.setEnabled(false);
                juce::File importedFile;
                auto result = processor.importDx7Bank(file, importedFile);
                if (result.wasOk())
                    result = processor.loadDx7(index, importedFile);
                importButton.setEnabled(true);
                if (result.failed())
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon,
                        "Falha ao carregar DX7", result.getErrorMessage());
                rebuildBanks();
                rebuildPatches();
            });
    }

    void rebuildPatches()
    {
        patchBox.clear(juce::dontSendNotification);
        const auto count = processor.dx7PatchCount(index);
        for (int patch = 0; patch < count; ++patch)
            patchBox.addItem(juce::String(patch + 1) + ": " + processor.dx7PatchName(index, patch), patch + 1);
        if (count > 0)
            patchBox.setSelectedId(processor.dx7SelectedPatch(index) + 1, juce::dontSendNotification);
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    juce::Label bankLabel, patchLabel;
    juce::ComboBox bankBox, patchBox;
    juce::TextButton importButton;
    juce::TextButton deleteButton;
    std::unique_ptr<juce::FileChooser> fileChooser;
};

class ColourPicker final : public juce::Component, private juce::ChangeListener
{
public:
    ColourPicker(juce::Colour initial, std::function<void(juce::Colour)> changed,
                 std::function<void(juce::Colour)> committed = {})
        : callback(std::move(changed)), commitCallback(std::move(committed))
    {
        selector.setCurrentColour(initial);
        selector.setColour(juce::ColourSelector::backgroundColourId, juce::Colour(panel));
        selector.addChangeListener(this);
        addAndMakeVisible(selector);
        setSize(300, 300);
    }

    ~ColourPicker() override
    {
        selector.removeChangeListener(this);
        if (commitCallback && colourWasChanged) commitCallback(selector.getCurrentColour());
    }
    void resized() override { selector.setBounds(getLocalBounds()); }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        colourWasChanged = true;
        if (callback) callback(selector.getCurrentColour());
    }

    juce::ColourSelector selector { juce::ColourSelector::showColourAtTop |
                                    juce::ColourSelector::showSliders |
                                    juce::ColourSelector::showColourspace };
    std::function<void(juce::Colour)> callback;
    std::function<void(juce::Colour)> commitCallback;
    bool colourWasChanged = false;
};
}

ClassicPlayerAudioProcessorEditor::LanguageFlags::LanguageFlags()
{
    for (int i = 0; i < 3; ++i)
    {
        buttons[(size_t) i] = std::make_unique<Flag>(i);
        buttons[(size_t) i]->onClick = [this, i]
        {
            setSelectedId(i + 1, juce::dontSendNotification);
            if (onChange) onChange();
        };
        addAndMakeVisible(*buttons[(size_t) i]);
    }
}
void ClassicPlayerAudioProcessorEditor::LanguageFlags::addItem(const juce::String& name, int id)
{
    if (!juce::isPositiveAndBelow(id - 1, 3)) return;
    buttons[(size_t) (id - 1)]->setName(name);
    buttons[(size_t) (id - 1)]->setTooltip(name);
}
void ClassicPlayerAudioProcessorEditor::LanguageFlags::setSelectedId(int id, juce::NotificationType notification)
{
    if (id < 1 || id > 3) return;
    selected = id;
    for (int i = 0; i < 3; ++i)
        buttons[(size_t) i]->setToggleState(i + 1 == id, juce::dontSendNotification);
    if (notification != juce::dontSendNotification && onChange) onChange();
}
void ClassicPlayerAudioProcessorEditor::LanguageFlags::resized()
{
    for (int i = 0; i < 3; ++i)
        buttons[(size_t) i]->setBounds(i * getWidth() / 3, 0,
            (i + 1) * getWidth() / 3 - i * getWidth() / 3, getHeight());
}
void ClassicPlayerAudioProcessorEditor::LanguageFlags::Flag::paintButton(juce::Graphics& g, bool over, bool)
{
    auto area = getLocalBounds().toFloat().reduced(2.0f);
    g.setColour(juce::Colour(panelLight).brighter(over ? 0.12f : 0.0f));
    g.fillRoundedRectangle(area, 3.0f);
    g.setColour(juce::Colour(getToggleState() ? onAccent : paletteLine));
    g.drawRoundedRectangle(area, 3.0f, getToggleState() ? 2.0f : 1.0f);
    auto flag = area.reduced(4.0f, 3.0f);
    auto label = flag.removeFromBottom(9.0f);
    flag = flag.withSizeKeepingCentre(juce::jmin(27.0f, flag.getWidth()), juce::jmin(15.0f, flag.getHeight()));
    if (index == 0)
    {
        g.setColour(juce::Colour(0xff009b3a)); g.fillRect(flag);
        juce::Path diamond;
        diamond.startNewSubPath(flag.getCentreX(), flag.getY() + 1);
        diamond.lineTo(flag.getRight() - 1, flag.getCentreY());
        diamond.lineTo(flag.getCentreX(), flag.getBottom() - 1);
        diamond.lineTo(flag.getX() + 1, flag.getCentreY()); diamond.closeSubPath();
        g.setColour(juce::Colour(0xffffdf00)); g.fillPath(diamond);
        g.setColour(juce::Colour(0xff002776)); g.fillEllipse(flag.withSizeKeepingCentre(8.0f, 8.0f));
    }
    else if (index == 1)
    {
        g.setColour(juce::Colours::white); g.fillRect(flag);
        g.setColour(juce::Colour(0xffb22234));
        for (int stripe = 0; stripe < 13; stripe += 2)
            g.fillRect(flag.getX(), flag.getY() + flag.getHeight() * (float) stripe / 13.0f,
                       flag.getWidth(), flag.getHeight() / 13.0f);
        g.setColour(juce::Colour(0xff3c3b6e));
        g.fillRect(flag.withWidth(flag.getWidth() * 0.45f).withHeight(flag.getHeight() * 0.54f));
        g.setColour(juce::Colours::white);
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 4; ++column)
                g.fillEllipse(flag.getX() + 1 + (float) column * 2.5f,
                              flag.getY() + 1 + (float) row * 2.0f, 1.0f, 1.0f);
    }
    else
    {
        g.setColour(juce::Colour(0xffaa151b)); g.fillRect(flag);
        g.setColour(juce::Colour(0xfff1bf00)); g.fillRect(flag.reduced(0.0f, flag.getHeight() * 0.25f));
    }
    g.setColour(juce::Colour(uiPalettes[(size_t) activeUiPalette].text));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText(index == 0 ? "BR" : index == 1 ? "US" : "ES", label, juce::Justification::centred);
}

void ClassicPlayerAudioProcessorEditor::LevelMeter::setLevel(float newLevel)
{
    newLevel = juce::jlimit(0.0f, 1.0f, newLevel);
    if (std::abs(newLevel - level) > 0.006f)
    {
        level = newLevel;
        repaint();
    }
}

void ClassicPlayerAudioProcessorEditor::LevelMeter::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour(juce::Colour(0xff080c10));
    g.fillRect(bounds);
    g.setColour(juce::Colour(paletteLine));
    g.drawRect(bounds, 1.0f);
    auto fill = bounds.reduced(2.0f);
    fill.removeFromTop(fill.getHeight() * (1.0f - level));
    g.setColour(level > 0.86f ? juce::Colour(0xffe14d45)
                             : level > 0.66f ? juce::Colour(yellow) : juce::Colour(onAccent));
    g.fillRect(fill);
}

void ClassicPlayerAudioProcessorEditor::CpuMeter::setUsage(double usage)
{
    const auto next = juce::jlimit(0, 100, juce::roundToInt(usage));
    peak = juce::jmax(peak, next);
    if (percentage != next)
    {
        percentage = next;
        repaint();
    }
}

void ClassicPlayerAudioProcessorEditor::CpuMeter::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour(juce::Colour(panel));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(paletteLine));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 1.0f);
    auto bar = bounds.reduced(5.0f, 4.0f);
    auto label = bar.removeFromLeft(62.0f);
    g.setColour(juce::Colour(text));
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    g.drawText("CPU " + juce::String(percentage) + "%", label, juce::Justification::centredLeft);
    g.setColour(juce::Colour(background));
    g.fillRoundedRectangle(bar, 2.0f);
    g.setColour(percentage >= 90 ? juce::Colour(0xffe14d45)
                               : percentage >= 70 ? juce::Colour(yellow) : juce::Colour(onAccent));
    g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * (float) percentage / 100.0f), 2.0f);
}

ClassicPlayerAudioProcessorEditor::NamedKeyboard::NamedKeyboard(juce::MidiKeyboardState& state)
    : MidiKeyboardComponent(state, juce::MidiKeyboardComponent::horizontalKeyboard)
{
    setAvailableRange(21, 108);
    setLowestVisibleKey(21);
    setScrollButtonsVisible(false);
    setColour(keyDownOverlayColourId, juce::Colour(0xff1976d2));
    setColour(mouseOverKeyOverlayColourId, juce::Colour(0x331976d2));
    setColour(textLabelColourId, juce::Colour(0xff15212a));
}

juce::String ClassicPlayerAudioProcessorEditor::NamedKeyboard::noteLabel(int note)
{
    static const char* names[] { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return names[note % 12];
}

void ClassicPlayerAudioProcessorEditor::NamedKeyboard::drawWhiteNote(
    int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
    juce::Colour lineColour, juce::Colour)
{
    auto fill = juce::Colour(0xfff4f4ef);
    if (isDown) fill = findColour(keyDownOverlayColourId);
    else if (isOver) fill = fill.interpolatedWith(findColour(mouseOverKeyOverlayColourId), 0.55f);
    g.setColour(fill);
    g.fillRect(area);
    g.setColour(lineColour);
    g.drawRect(area, 1.0f);
    g.setColour(isDown ? juce::Colours::white : juce::Colour(0xff16222c));
    g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    g.drawText(noteLabel(note), area.removeFromBottom(20.0f), juce::Justification::centred);
}

void ClassicPlayerAudioProcessorEditor::NamedKeyboard::drawBlackNote(
    int, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
    juce::Colour)
{
    auto fill = juce::Colour(0xff10151a);
    if (isDown) fill = findColour(keyDownOverlayColourId);
    else if (isOver) fill = fill.interpolatedWith(findColour(mouseOverKeyOverlayColourId), 0.7f);
    g.setColour(fill);
    g.fillRoundedRectangle(area, 0.0f);
    g.setColour(juce::Colour(0xff56616a));
    g.drawRect(area, 1.0f);
}

void ClassicPlayerAudioProcessorEditor::NamedKeyboard::setActiveColour(juce::Colour colour)
{
    setColour(keyDownOverlayColourId, colour);
    setColour(mouseOverKeyOverlayColourId, colour.withAlpha(0.22f));
    repaint();
}

ClassicPlayerAudioProcessorEditor::DrumPadPanel::DrumPadPanel(ClassicPlayerAudioProcessor& p, int layer)
    : processor(p), layerIndex(layer)
{
    for (int pad = 0; pad < 12; ++pad)
    {
        auto& trigger = pads[(size_t) pad];
        trigger.setName("DRUM_PAD_" + juce::String(pad + 1));
        trigger.getProperties().set("uiDataText", true);
        trigger.setButtonText("PAD " + juce::String(pad + 1));
        trigger.setTooltip("Clique para tocar este pad");
        trigger.setColour(juce::TextButton::buttonColourId, drumPadColour(pad));
        trigger.setColour(juce::TextButton::buttonOnColourId, juce::Colour(yellow));
        trigger.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff15191d));
        trigger.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff15191d));
        trigger.onClick = [this, pad] { if(continuous())processor.continuousPads(layerIndex).trigger(pad);else processor.triggerDrumPad(pad); };
        addAndMakeVisible(trigger);

        auto& load = loadButtons[(size_t) pad];
        load.setButtonText("LOAD");
        load.setTooltip("Carregar MP3/WAV neste pad");
        flatButton(load);
        load.onClick = [this, pad] { chooseSample(pad); };
        addAndMakeVisible(load);

        auto& learn = learnButtons[(size_t) pad];
        learn.setButtonText("LEARN");
        learn.setTooltip(juce::String::fromUTF8("Clique para aprender; clique novamente para cancelar; botão direito para excluir o mapeamento."));
        flatButton(learn);
        learn.onClick = [this, pad] { if(continuous())processor.continuousPads(layerIndex).learn(pad);else processor.beginDrumPadMidiLearn(pad); refresh(); };
        learn.onClearMapping = [this, pad]
        {
            if (continuous()) processor.continuousPads(layerIndex).clearMapping(pad);
            else processor.clearDrumPadMidiLearn(pad);
            refresh();
        };
        addAndMakeVisible(learn);

        auto& padVolume = padVolumes[(size_t) pad];
        padVolume.setSliderStyle(juce::Slider::LinearHorizontal);
        padVolume.setRange(0.0, 100.0, 1.0);
        padVolume.setTextBoxStyle(juce::Slider::TextBoxRight, false, 44, 18);
        padVolume.setTextValueSuffix("%");
        padVolume.setTooltip("Volume individual deste pad");
        padVolume.getProperties().set("midiKey", "pk:pad:" + juce::String(pad));
        padVolume.onValueChange = [this, pad]
        {
            if (!continuous())
                processor.setDrumPadVolume(pad, static_cast<float>(padVolumes[(size_t) pad].getValue() / 100.0));
        };
        addAndMakeVisible(padVolume);
    }
    flatButton(stopButton);addAndMakeVisible(stopButton);
    for(auto* button:{&stopLearn,&volumeLearnButton,&cutoffLearnButton,&muteLearnButton}){flatButton(*button);addAndMakeVisible(*button);}
    stopButton.onClick=[this]{processor.continuousPads(layerIndex).stop();};
    stopLearn.onClick=[this]{processor.continuousPads(layerIndex).learn(12);refresh();};
    stopLearn.setTooltip(juce::String::fromUTF8("Clique novamente para cancelar; botão direito para excluir o mapeamento do STOP."));
    stopLearn.onClearMapping=[this]{processor.continuousPads(layerIndex).clearMapping(12);refresh();};
    volumeLearnButton.onClick=[this]{processor.beginMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::volume);refresh();};
    volumeLearnButton.onClearMapping=[this]{processor.clearMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::volume);refresh();};
    cutoffLearnButton.onClick=[this]{processor.beginMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::cutoff);refresh();};
    cutoffLearnButton.onClearMapping=[this]{processor.clearMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::cutoff);refresh();};
    muteLearnButton.setTooltip("Aprender um CC para alternar o mute desta layer");
    muteLearnButton.onClick=[this]{processor.beginMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::mute);refresh();};
    muteLearnButton.onClearMapping=[this]{processor.clearMidiLearn(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::mute);refresh();};
    for (int pad = 0; pad < 12; ++pad)
        rightClickLearn.push_back(std::make_unique<RightClickMidiLearn>(pads[(size_t) pad], learnButtons[(size_t) pad],
            [this, pad]
            {
                if (pad >= padCount()) return juce::String();
                if (continuous())
                {
                    const int cc = processor.continuousPads(layerIndex).mapping(pad);
                    return cc >= 0 ? ContinuousPadBank::mappingText(cc) : juce::String();
                }
                return processor.drumPadMidiMapping(pad);
            },
            [this, pad] { return continuous() ? processor.continuousPads(layerIndex).learningTarget() == pad
                                              : processor.isDrumPadMidiLearning(pad); }));
    rightClickLearn.push_back(std::make_unique<RightClickMidiLearn>(stopButton, stopLearn,
        [this] { const int cc = continuous() ? processor.continuousPads(layerIndex).mapping(12) : -1;
                 return cc >= 0 ? ContinuousPadBank::mappingText(cc) : juce::String(); },
        [this] { return continuous() && processor.continuousPads(layerIndex).learningTarget() == 12; }));
    {
        using Target = ClassicPlayerAudioProcessor::LearnTarget;
        auto levelMapping = [this](Target t)
        {
            const auto cc = processor.midiLearnCC(layerIndex, t);
            return cc >= 0 ? "CC " + juce::String(cc) : juce::String();
        };
        rightClickLearn.push_back(std::make_unique<RightClickMidiLearn>(fadeSlider, volumeLearnButton,
            [levelMapping] { return levelMapping(Target::volume); },
            [this] { return processor.isMidiLearning(layerIndex, Target::volume); }));
        rightClickLearn.push_back(std::make_unique<RightClickMidiLearn>(cutoffSlider, cutoffLearnButton,
            [levelMapping] { return levelMapping(Target::cutoff); },
            [this] { return processor.isMidiLearning(layerIndex, Target::cutoff); }));
    }
    cutoffSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    cutoffSlider.setRange(0.0, 100.0, 1.0);
    cutoffSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 18);
    cutoffSlider.setTextValueSuffix("%");
    cutoffLabel.setText("CUTOFF", juce::dontSendNotification);
    addAndMakeVisible(cutoffLabel);
    cutoffSlider.setTooltip("Cutoff da layer Pad Contínuo; também pode ser controlado por MIDI Learn.");
    if (const auto* value = processor.parameters.getRawParameterValue(
            "layer" + juce::String(layerIndex + 1) + "Cutoff"))
        cutoffSlider.setValue(value->load(), juce::dontSendNotification);
    cutoffSlider.onValueChange=[this]
    {
        const auto id = "layer" + juce::String(layerIndex + 1) + "Cutoff";
        if (auto* parameter = processor.parameters.getParameter(id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(
                static_cast<float>(cutoffSlider.getValue())));
    };
    addAndMakeVisible(cutoffSlider);
    fadeSlider.setRange(.02,10.0,.01);fadeSlider.setTextValueSuffix(" s crossfade");
    fadeSlider.setValue(processor.continuousPads(layerIndex).fadeSeconds(),juce::dontSendNotification);
    fadeSlider.onValueChange=[this]{processor.continuousPads(layerIndex).setFadeSeconds(fadeSlider.getValue());};
    addAndMakeVisible(fadeSlider);
    setControlsVisible(true);refresh();startTimerHz(10);
}

void ClassicPlayerAudioProcessorEditor::DrumPadPanel::setControlsVisible(bool shouldShow)
{
    controlsVisible = shouldShow;
    for (int pad = 0; pad < 12; ++pad)
    {
        pads[(size_t)pad].setVisible(pad<padCount());
        loadButtons[(size_t) pad].setVisible(controlsVisible && pad<padCount());
        learnButtons[(size_t) pad].setVisible(controlsVisible && pad<padCount());
        padVolumes[(size_t) pad].setVisible(controlsVisible && !continuous() && pad<padCount());
    }
    stopButton.setVisible(continuous());stopLearn.setVisible(controlsVisible&&continuous());
    fadeSlider.setVisible(controlsVisible&&continuous());cutoffLearnButton.setVisible(continuous());
    cutoffSlider.setVisible(continuous());
    cutoffLabel.setVisible(continuous());
    volumeLearnButton.setVisible(controlsVisible);
    muteLearnButton.setVisible(controlsVisible);
    resized();
}

void ClassicPlayerAudioProcessorEditor::DrumPadPanel::chooseSample(int pad)
{
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText(juce::String::fromUTF8("Carregar áudio do pad"), activeUiLanguage.load()), juce::File{}, "*.mp3;*.wav;*.aiff;*.flac");
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                             | juce::FileBrowserComponent::canSelectFiles,
        [this, pad](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            const auto file = androidChooserInput(chooser);
   #else
            const auto file = chooser.getResult();
   #endif
            if (file.existsAsFile())
            {
                const auto result = continuous() ? processor.continuousPads(layerIndex).load(pad,file) : processor.loadDrumPad(pad, file);
                if (result.failed())
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon, "Drum pad", result.getErrorMessage());
                refresh();
            }
        });
}

void ClassicPlayerAudioProcessorEditor::DrumPadPanel::refresh()
{
    int newActivePad = -1;
    const auto volumeCC=processor.midiLearnCC(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::volume);
    setButtonTextIfChanged(volumeLearnButton, localizedUiText(
        processor.isMidiLearning(layerIndex,ClassicPlayerAudioProcessor::LearnTarget::volume)
            ? "VOLUME: MOVA O CC" : volumeCC>=0 ? "VOLUME: CC "+juce::String(volumeCC) : "LEARN VOLUME",
        activeUiLanguage.load()));
    const auto muteTarget = ClassicPlayerAudioProcessor::LearnTarget::mute;
    const auto muteCC = processor.midiLearnCC(layerIndex, muteTarget);
    setButtonTextIfChanged(muteLearnButton, localizedUiText(
        processor.isMidiLearning(layerIndex, muteTarget) ? "MUTE: MOVA O CC"
            : muteCC >= 0 ? "MUTE: CC " + juce::String(muteCC) : "LEARN MUTE",
        activeUiLanguage.load()));
    const auto cutoffTarget = ClassicPlayerAudioProcessor::LearnTarget::cutoff;
    const auto cutoffCC = processor.midiLearnCC(layerIndex, cutoffTarget);
    if (continuous() && !cutoffSlider.isMouseButtonDown())
        if (const auto* value = processor.parameters.getRawParameterValue(
                "layer" + juce::String(layerIndex + 1) + "Cutoff"))
            cutoffSlider.setValue(value->load(), juce::dontSendNotification);
    setButtonTextIfChanged(cutoffLearnButton, localizedUiText(
        processor.isMidiLearning(layerIndex, cutoffTarget) ? "CUTOFF: MOVA O CC"
            : cutoffCC >= 0 ? "CUTOFF: CC " + juce::String(cutoffCC) : "LEARN CUTOFF",
        activeUiLanguage.load()));
    if(continuous())
    {
        const int cc=processor.continuousPads(layerIndex).mapping(12);
        setButtonTextIfChanged(stopLearn, localizedUiText(
            processor.continuousPads(layerIndex).learningTarget()==12 ? "STOP: MOVA O CC"
                : cc>=0 ? "STOP: "+ContinuousPadBank::mappingText(cc) : "LEARN STOP",
            activeUiLanguage.load()));
    }
    for (int pad = 0; pad < padCount(); ++pad)
    {
        auto& trigger = pads[(size_t) pad];
        const auto active = continuous() ? processor.continuousPads(layerIndex).selected()==pad : processor.isDrumPadPlaying(pad);
        if (active) newActivePad = pad;
        const auto samplePath = continuous() ? processor.continuousPads(layerIndex).path(pad) : processor.drumPadPath(pad);
        const auto factoryLabel = samplePath.fromFirstOccurrenceOf("@factory-pad:", false, false);
        const auto baseLabel = continuous() && factoryLabel.isNotEmpty() ? factoryLabel
                                                      : samplePath.isNotEmpty() ? juce::File(samplePath).getFileNameWithoutExtension()
                                                      : "PAD " + juce::String(pad + 1);
        setButtonTextIfChanged(trigger, active && continuous() ? juce::String::fromUTF8("\xe2\x97\x8f ") + baseLabel : baseLabel);
        // The active pad keeps its full colour (plus a ring in paintOverChildren) while
        // the others dim; the old yellow highlight was invisible on the yellow pad.
        const auto dimOthers = continuous() && processor.continuousPads(layerIndex).selected() >= 0;
        setButtonColourIfChanged(trigger, juce::TextButton::buttonColourId,
                          dimOthers && !active ? drumPadColour(pad).darker(0.55f) : drumPadColour(pad));
        setButtonColourIfChanged(trigger, juce::TextButton::textColourOffId,
                                 dimOthers && !active ? juce::Colour(0xffe8edf2) : juce::Colour(0xff101820));
        const int cc=continuous()?processor.continuousPads(layerIndex).mapping(pad):-1;
        const auto mapping = continuous() ? (cc>=0?ContinuousPadBank::mappingText(cc):juce::String{}) : processor.drumPadMidiMapping(pad);
        setButtonTextIfChanged(learnButtons[(size_t) pad], localizedUiText(
            (continuous()?processor.continuousPads(layerIndex).learningTarget()==pad:processor.isDrumPadMidiLearning(pad)) ? "MOVA PAD"
            : mapping.isNotEmpty() ? mapping : "LEARN", activeUiLanguage.load()));
        if (!continuous() && !padVolumes[(size_t) pad].isMouseButtonDown()
            && std::abs(padVolumes[(size_t) pad].getValue() - processor.drumPadVolume(pad) * 100.0f) > 0.0001)
            padVolumes[(size_t) pad].setValue(processor.drumPadVolume(pad) * 100.0f,
                                               juce::dontSendNotification);
    }
    if (newActivePad != activePad) { activePad = newActivePad; repaint(); }
}

void ClassicPlayerAudioProcessorEditor::DrumPadPanel::paintOverChildren(juce::Graphics& g)
{
    if (activePad < 0 || activePad >= 12 || !pads[(size_t) activePad].isVisible()) return;
    const auto bounds = pads[(size_t) activePad].getBounds().toFloat().expanded(1.5f);
    g.setColour(juce::Colours::white);
    g.drawRoundedRectangle(bounds, 5.0f, 3.0f);
}

void ClassicPlayerAudioProcessorEditor::DrumPadPanel::resized()
{
    auto available=getLocalBounds();
    if (continuous())
    {
        auto cutoffRow = available.removeFromBottom(34).reduced(3, 1);
        cutoffLearnButton.setBounds(cutoffRow.removeFromRight(118).reduced(2, 0));
        cutoffLabel.setBounds(cutoffRow.removeFromLeft(66));
        cutoffSlider.setBounds(cutoffRow);
    }
    if(controlsVisible)
    {
        if (continuous())
        {
            auto learnRow = available.removeFromBottom(30).reduced(2, 1);
            const auto half = learnRow.getWidth() / 2;
            volumeLearnButton.setBounds(learnRow.removeFromLeft(half).reduced(1));
            muteLearnButton.setBounds(learnRow.reduced(1));
        }
        else
        {
            cutoffLearnButton.setBounds({});
            muteLearnButton.setBounds(available.removeFromBottom(28).reduced(3));
            volumeLearnButton.setBounds(available.removeFromBottom(28).reduced(3));
        }
        if(continuous())
        {
            fadeSlider.setBounds(available.removeFromBottom(32));
            stopLearn.setBounds(available.removeFromBottom(28).reduced(3));
        }
    }
    if(continuous())stopButton.setBounds(available.removeFromBottom(30).reduced(3));
    const int columns = continuous()?3:2;
    const auto cellWidth = juce::jmax(1, getWidth() / columns);
    // Derive the row height from the panel itself.  A fixed row size made the
    // fourth row extend below compact mixer layers and clip the pads.  The
    // pad body is then explicitly constrained to a square inside each cell.
    const auto rowHeight = juce::jmax(1, available.getHeight() / 4);
    for (int pad = 0; pad < padCount(); ++pad)
    {
        const auto column = pad % columns;
        const auto row = pad / columns;
        const auto cell = juce::Rectangle<int>(column * cellWidth, row * rowHeight,
                                               cellWidth, rowHeight);
        auto cellInner = cell.reduced(5, 3);
        // Reserve the control row before centering the pad.  Centering against
        // the full cell made the square extend into LOAD/LEARN and looked
        // vertically misaligned in the editor dialog.
        auto padAreaBounds = cellInner;
        juce::Rectangle<int> buttons;
        juce::Rectangle<int> volumeRow;
        if (controlsVisible)
        {
            buttons = padAreaBounds.removeFromBottom(25);
            if (!continuous())
                volumeRow = padAreaBounds.removeFromBottom(22);
        }
        // Wide, shallow pad bodies keep each LOAD/LEARN pair in its own column.
        const auto padHeight = juce::jmin(86, padAreaBounds.getHeight());
        auto padArea = padAreaBounds.withHeight(padHeight);
        padArea.setY(cellInner.getY());
        if (controlsVisible)
        {
            pads[(size_t) pad].setBounds(padArea);
            padVolumes[(size_t) pad].setBounds(volumeRow.reduced(1, 1));
            loadButtons[(size_t) pad].setBounds(buttons.removeFromLeft(buttons.getWidth() / 2).reduced(1, 0));
            learnButtons[(size_t) pad].setBounds(buttons.reduced(1, 0));
        }
        else
        {
            pads[(size_t) pad].setBounds(padArea);
            padVolumes[(size_t) pad].setBounds({});
            loadButtons[(size_t) pad].setBounds({});
            learnButtons[(size_t) pad].setBounds({});
        }
    }
}

ClassicPlayerAudioProcessorEditor::LayerStrip::LayerStrip(
    ClassicPlayerAudioProcessor& p, int layerIndex, std::function<void()> mixChanged)
    : processor(p), index(layerIndex), mixStateChanged(std::move(mixChanged)), drumPadPanel(p,layerIndex)
{
        outlineColour = readLayerOutlinePreference(index, hasCustomOutlineColour);
        for (auto* box : { &externalInstrumentBox, &dx7LibraryBox, &dx7PatchBox,
                       &libraryBox, &presetBox, &midiDevice })
        box->getProperties().set("uiDataItems", true);
    layerTitle.setText("LAYER " + juce::String(index + 1), juce::dontSendNotification);
    layerTitle.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    layerTitle.setColour(juce::Label::textColourId, juce::Colour(text));
    layerTitle.setTooltip("Arraste o nome para mudar a ordem das layers");
    layerTitle.setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    addAndMakeVisible(layerTitle);
    addMouseListener(this, true);
    addAndMakeVisible(drumPadPanel);
    drumPadPanel.setVisible(false);

    for (auto* button : { &muteButton, &soloButton, &resetButton, &editButton, &loadButton,
                          &externalInstrumentButton, &dx7Button, &deleteDx7LibraryButton, &openExternalEditorButton, &deleteLibraryButton })
    {
        flatButton(*button);
        addAndMakeVisible(*button);
    }
    muteButton.setClickingTogglesState(true);
    soloButton.setClickingTogglesState(true);
    addAndMakeVisible(offButton);
    offButton.setTooltip(juce::String::fromUTF8("Liga ou desliga a layer por completo: desligada ela para de processar e não usa CPU. MUTE (M) só silencia."));
    offButton.onClick = [this]
    {
        processor.setLayerOff(index, offButton.getToggleState());
        applyOffLook(offButton.getToggleState());
        mixStateChanged();
    };
    offButton.onRightClick = [this]
    {
        using Target = ClassicPlayerAudioProcessor::LearnTarget;
        juce::PopupMenu menu;
        menu.addItem(1, juce::String::fromUTF8("MIDI Learn: ligar/desligar esta layer"));
        menu.addItem(2, juce::String::fromUTF8("Limpar MIDI Learn"), processor.midiLearnCC(index, Target::off) >= 0);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&offButton),
            [safe = juce::Component::SafePointer<LayerStrip>(this)](int choice)
            {
                if (safe == nullptr) return;
                if (choice == 1) safe->processor.beginMidiLearn(safe->index, Target::off);
                else if (choice == 2) safe->processor.clearMidiLearn(safe->index, Target::off);
            });
    };
    muteButton.setTooltip("Ativar ou silenciar esta layer; o volume do fader permanece salvo");
    muteButton.onClick = [this]
    {
        muted = muteButton.getToggleState();
        processor.setLayerMuted(index, muted);
        mixStateChanged();
    };
    soloButton.onClick = [this] { solo = soloButton.getToggleState(); mixStateChanged(); };
    flatButton(modulationButton);
    addAndMakeVisible(modulationButton);
    modulationButton.setClickingTogglesState(true);
    modulationButton.setTooltip(juce::String::fromUTF8("Ativa ou desativa a modulação recebida pelo teclado nesta layer"));
    modulationButton.onClick = [this]
    {
        if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::sf2
            && processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::dx7) return;
        if (auto* parameter = processor.parameters.getParameter(
                "layer" + juce::String(index + 1) + "ModulationEnabled"))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(modulationButton.getToggleState() ? 1.0f : 0.0f));
        refresh();
    };
    resetButton.onClick = [this] { resetLayer(); };
    editButton.setTooltip("Mostrar ou ocultar os controles desta layer");
    editButton.onClick = [this]
    {
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::electricPiano){showElectricPianoEditor();return;}
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::hammond){showHammondEditor();return;}
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::nordOrgan){showNordOrganEditor();return;}
        if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::analog)
        {
            // Analog already has a dedicated, independent editor window.
            showAnalogSynthEditor();
            return;
        }
        if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::dx7)
        {
            showDx7Editor();
            return;
        }
        if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::drumPads || processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::continuousPads)
        {
            showDrumPadEditor();
            return;
        }
        showLayerEditor();
    };
    loadButton.onClick = [this] { chooseSoundFont(); };
    externalInstrumentButton.onClick = [this] { chooseExternalInstrument(); };
    dx7Button.onClick = [this]
    {
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::electricPiano){showElectricPianoEditor();return;}
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::hammond){showHammondEditor();return;}
        if(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::nordOrgan){showNordOrganEditor();return;}
        if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::analog)
            showAnalogSynthEditor();
        else
            chooseDx7();
    };
    openExternalEditorButton.onClick = [this] { openExternalInstrumentEditor(); };
    externalInstrumentButton.setTooltip("Escolher manualmente um instrumento VST3/AU");
    openExternalEditorButton.setTooltip(juce::String::fromUTF8("Abrir a janela de configuração do instrumento virtual"));
    dx7Button.setTooltip("Importar banco ou voz DX7 em formato SysEx (.syx)");
    deleteDx7LibraryButton.setTooltip("Excluir o banco DX7 selecionado da biblioteca");
    deleteDx7LibraryButton.onClick = [this] { deleteSelectedDx7Bank(); };
    dx7LibraryBox.setTextWhenNothingSelected("BIBLIOTECA DX7 VAZIA");
    dx7LibraryBox.onChange = [this]
    {
        const auto selected = dx7LibraryBox.getSelectedItemIndex();
        deleteDx7LibraryButton.setEnabled(juce::isPositiveAndBelow(selected, dx7LibraryFiles.size()));
        if (!juce::isPositiveAndBelow(selected, dx7LibraryFiles.size())) return;
        const auto result = processor.loadDx7(index, dx7LibraryFiles.getReference(selected));
        if (result.failed())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Falha ao carregar DX7", result.getErrorMessage());
        refresh();
    };
    dx7PatchBox.setTextWhenNothingSelected("SELECIONE O TIMBRE DX7");
    dx7PatchBox.onChange = [this]
    {
        const auto patch = dx7PatchBox.getSelectedItemIndex();
        if (processor.selectDx7Patch(index, patch)) refresh();
    };
    addAndMakeVisible(dx7LibraryBox);
    addAndMakeVisible(dx7PatchBox);
    addAndMakeVisible(deleteDx7LibraryButton);
    const auto canHost = processor.supportsExternalInstruments();
    externalInstrumentButton.setVisible(canHost);
    openExternalEditorButton.setVisible(canHost);
    externalInstrumentBox.setVisible(canHost);
    externalInstrumentBox.setTextWhenNothingSelected("VST INSTALADO");
    externalInstrumentBox.onChange = [this]
    {
        const auto selected = externalInstrumentBox.getSelectedItemIndex();
        if (!juce::isPositiveAndBelow(selected, externalInstrumentFiles.size())) return;
        externalEditorWindow.reset();
        const auto result = processor.loadExternalInstrument(index, externalInstrumentFiles.getReference(selected));
        if (result.failed())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Falha ao carregar instrumento", result.getErrorMessage());
        refresh();
    };
    addAndMakeVisible(externalInstrumentBox);
    deleteLibraryButton.setTooltip("Excluir o arquivo selecionado da biblioteca");
    deleteLibraryButton.onClick = [this] { deleteSelectedSoundFont(); };
    deleteLibraryButton.setEnabled(false);

    fileLabel.setJustificationType(juce::Justification::centred);
    fileLabel.getProperties().set("uiDataText", true);
    fileLabel.setMinimumHorizontalScale(0.6f);
    fileLabel.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    addAndMakeVisible(fileLabel);
    sourceSummary.setJustificationType(juce::Justification::centred);
    sourceSummary.getProperties().set("uiDataText", true);
    sourceSummary.getProperties().set("uiDataTooltip", true);
    sourceSummary.setColour(juce::Label::textColourId, juce::Colour(text));
    sourceSummary.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    sourceSummary.setMinimumHorizontalScale(0.45f);
    addAndMakeVisible(sourceSummary);
    for (const auto& category : ClassicPlayerAudioProcessor::soundFontCategories())
        categoryBox.addItem(category, categoryBox.getNumItems() + 1);
    categoryBox.setSelectedId(1, juce::dontSendNotification);
    categoryBox.onChange = [this] { rebuildLibrary(); };
    libraryBox.onChange = [this]
    {
        const auto selected = libraryBox.getSelectedItemIndex();
        deleteLibraryButton.setEnabled(juce::isPositiveAndBelow(selected, libraryFiles.size()));
        if (!juce::isPositiveAndBelow(selected, libraryFiles.size())) return;
        const auto isNord = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
        const auto isNordSample = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample;
        const auto result = isNordSample
            ? processor.loadNordSample(index, libraryFiles.getReference(selected))
            : isNord
                ? processor.loadNordPiano(index, libraryFiles.getReference(selected), selectedCategoryId(categoryBox))
                : processor.loadSoundFont(index, libraryFiles.getReference(selected), selectedCategoryId(categoryBox));
        if (result.failed())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                isNordSample ? "Falha ao carregar Nord NSMP" : isNord ? "Falha ao carregar piano Nord" : "Falha ao carregar SF2",
                result.getErrorMessage());
        refresh();
    };
    addAndMakeVisible(categoryBox);
    addAndMakeVisible(libraryBox);
    addAndMakeVisible(presetBox);

    gain.setSliderStyle(juce::Slider::LinearVertical);
    gain.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 58, 18);
    gain.getProperties().set("compactLayerFader", true);
    gain.setColour(juce::Slider::trackColourId, juce::Colour(onAccent));
    gain.setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8dde0));
    addAndMakeVisible(gain);
    const auto parameterPrefix = "layer" + juce::String(index + 1);
    layerPan.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    layerPan.setTextBoxStyle(juce::Slider::TextBoxRight,false,38,18);
    layerPan.setDoubleClickReturnValue(true,0);
    layerPan.setTooltip(localizedUiText("Pan da layer - duplo clique: centro",activeUiLanguage.load()));
    addAndMakeVisible(layerPan);
    panAttachment=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor.parameters,parameterPrefix+"Pan",layerPan);
    previousTimbre.onClick=[this]{processor.stepLayerTimbre(index,-1);refresh();};
    nextTimbre.onClick=[this]{processor.stepLayerTimbre(index,1);refresh();};
    addAndMakeVisible(previousTimbre);addAndMakeVisible(nextTimbre);
    for(int bus=0;bus<9;++bus)layerOutput.addItem(bus==0?localizedUiText("Master",activeUiLanguage.load()):localizedUiText("Saída",activeUiLanguage.load())+" "+juce::String(bus+1)+" ("+juce::String(bus*2+1)+"-"+juce::String(bus*2+2)+")",bus+1);
    layerOutput.onChange=[this]{auto c=processor.layerConfig(index);c.outputBus=layerOutput.getSelectedId()-1;processor.setLayerConfig(index,c);};
    addAndMakeVisible(layerOutput);
    outputStatus.setFont(juce::Font(10.0f));
    outputStatus.setJustificationType(juce::Justification::centred);
    outputStatus.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(outputStatus);
    gainAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, "layer" + juce::String(index + 1) + "Gain", gain);

    for (auto* envelopeSlider : { &attack, &release })
    {
        envelopeSlider->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        envelopeSlider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
        addAndMakeVisible(*envelopeSlider);
    }
    attack.setRange(0.0, 100.0, 0.1);
    release.setRange(0.0, 100.0, 1.0);
    attack.getProperties().set("midiParameter", parameterPrefix + "Attack");
    release.getProperties().set("midiParameter", parameterPrefix + "Release");
    attackAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Attack", attack);
    releaseAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Release", release);

    cutoff.setRange(0.0, 100.0, 1.0);
    cutoff.setValue(100.0);
    cutoff.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    cutoff.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
    addAndMakeVisible(cutoff);
    reverb.setRange(0.0, 100.0, 1.0);
    reverb.setValue(0.0);
    reverb.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    reverb.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
    addAndMakeVisible(reverb);
    compressor.setRange(0.0, 100.0, 1.0);
    compressor.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    compressor.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
    addAndMakeVisible(compressor);
    cutoffAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Cutoff", cutoff);
    reverbAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Reverb", reverb);
    compressorAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Comp", compressor);
    chorus.setRange(0.0, 100.0, 1.0);
    chorus.setValue(20.0);
    chorus.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    chorus.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
    addAndMakeVisible(chorus);
    chorus.getProperties().set("midiParameter", parameterPrefix + "Dx7Chorus");
    chorusAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterPrefix + "Dx7Chorus", chorus);
    addAndMakeVisible(meter);

    for (auto* label : { &attackLabel, &releaseLabel, &cutoffLabel, &reverbLabel, &compressorLabel, &chorusLabel, &routingLabel })
    {
        label->setJustificationType(juce::Justification::centred);
        label->setColour(juce::Label::textColourId, juce::Colour(mutedText));
        label->setFont(juce::FontOptions(9.5f, juce::Font::bold));
        addAndMakeVisible(*label);
    }
    attackLabel.setText("ATTACK", juce::dontSendNotification);
    releaseLabel.setText("RELEASE", juce::dontSendNotification);
    cutoffLabel.setText("CUTOFF", juce::dontSendNotification);
    reverbLabel.setText("REVERB", juce::dontSendNotification);
    compressorLabel.setText("COMP", juce::dontSendNotification);
    chorusLabel.setText("CHORUS", juce::dontSendNotification);
    routingLabel.setText("ROTEAMENTO DA LAYER", juce::dontSendNotification);

    for (auto* button : { &volumeLearn, &cutoffLearn, &reverbLearn, &compressorLearn })
    {
        flatButton(*button);
        button->setTooltip(juce::String::fromUTF8("Mova um controle MIDI CC; clique novamente para cancelar ou use o botão direito para excluir o mapeamento."));
        addAndMakeVisible(*button);
    }
    volumeLearn.onClick = [this] { processor.beginMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::volume); updateMidiLearnState(); };
    cutoffLearn.onClick = [this] { processor.beginMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::cutoff); updateMidiLearnState(); };
    reverbLearn.onClick = [this] { processor.beginMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::reverb); updateMidiLearnState(); };
    compressorLearn.onClick = [this] { processor.beginMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::compressor); updateMidiLearnState(); };
    volumeLearn.onClearMapping = [this] { processor.clearMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::volume); updateMidiLearnState(); };
    cutoffLearn.onClearMapping = [this] { processor.clearMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::cutoff); updateMidiLearnState(); };
    reverbLearn.onClearMapping = [this] { processor.clearMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::reverb); updateMidiLearnState(); };
    compressorLearn.onClearMapping = [this] { processor.clearMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::compressor); updateMidiLearnState(); };
    for (auto* button : { &reverbEditButton, &compressorEditButton })
    {
        flatButton(*button);
        button->setTooltip(juce::String::fromUTF8("Ajustar com precisão a intensidade do efeito"));
        addAndMakeVisible(*button);
    }
    reverbEditButton.onClick = [this] { showReverbEditor(); };
    compressorEditButton.onClick = [this] { showCompressorEditor(); };
    flatButton(chorusEditButton);
    chorusEditButton.setTooltip("Ajustar chorus da layer DX7");
    chorusEditButton.onClick = [this] { showChorusEditor(); };
    addAndMakeVisible(chorusEditButton);
    flatButton(resetMidiLearnButton);
    resetMidiLearnButton.setTooltip(juce::String::fromUTF8("Apagar todos os endereçamentos MIDI Learn desta layer"));
    resetMidiLearnButton.onClick = [this]
    {
        processor.resetMidiLearn(index);
        refresh();
    };
    addAndMakeVisible(resetMidiLearnButton);
    flatButton(muteLearn);
    muteLearn.setTooltip(juce::String::fromUTF8("Aprender um CC de botão para alternar esta layer entre ativa e muda"));
    muteLearn.onClick = [this]
    {
        processor.beginMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::mute);
        updateMidiLearnState();
    };
    muteLearn.onClearMapping = [this]
    {
        processor.clearMidiLearn(index, ClassicPlayerAudioProcessor::LearnTarget::mute);
        updateMidiLearnState();
    };
    addAndMakeVisible(muteLearn);

    {
        using Target = ClassicPlayerAudioProcessor::LearnTarget;
        auto makeRightClick = [this](juce::Component& control, MidiLearnButton& learnButton, Target t)
        {
            rightClickLearn.push_back(std::make_unique<RightClickMidiLearn>(control, learnButton,
                [this, t]
                {
                    const auto cc = processor.midiLearnCC(index, t);
                    if (cc < 0) return juce::String();
                    const auto channel = processor.midiLearnChannel(index, t);
                    return "CC " + juce::String(cc) + (channel > 0 ? " C" + juce::String(channel) : juce::String());
                },
                [this, t] { return processor.isMidiLearning(index, t); }));
        };
        panLearn.onClick=[this]{processor.beginMidiLearn(index,Target::pan);};
        panLearn.onClearMapping=[this]{processor.clearMidiLearn(index,Target::pan);};
        previousTimbreLearn.onClick=[this]{processor.beginMidiLearn(index,Target::previousTimbre);};
        previousTimbreLearn.onClearMapping=[this]{processor.clearMidiLearn(index,Target::previousTimbre);};
        nextTimbreLearn.onClick=[this]{processor.beginMidiLearn(index,Target::nextTimbre);};
        nextTimbreLearn.onClearMapping=[this]{processor.clearMidiLearn(index,Target::nextTimbre);};
        makeRightClick(layerPan,panLearn,Target::pan);
        makeRightClick(previousTimbre,previousTimbreLearn,Target::previousTimbre);
        makeRightClick(nextTimbre,nextTimbreLearn,Target::nextTimbre);
        makeRightClick(gain, volumeLearn, Target::volume);
        makeRightClick(cutoff, cutoffLearn, Target::cutoff);
        makeRightClick(reverb, reverbLearn, Target::reverb);
        makeRightClick(compressor, compressorLearn, Target::compressor);
        makeRightClick(muteButton, muteLearn, Target::mute);
    }

    initialiseComboBoxes();
    refresh();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::initialiseComboBoxes()
{
    mode.addItem("POLI", 1);
    mode.addItem("MONO LEGATO", 2);
    mode.addItem("PORTAMENTO", 3);
    sustain.addItem("SUSTAIN ON", 1); sustain.addItem("SUSTAIN OFF", 2);
    midiChannel.addItem("MIDI OMNI", 1);
    for (int channel = 1; channel <= 16; ++channel)
        midiChannel.addItem("MIDI CH " + juce::String(channel), channel + 1);
    midiDevice.onChange = [this]
    {
        const auto deviceIndex = midiDevice.getSelectedId() - 2;
        processor.setLayerMidiDevice(index,
            juce::isPositiveAndBelow(deviceIndex, midiDevices.size())
                ? midiDevices.getReference(deviceIndex).identifier : juce::String{});
    };
    addAndMakeVisible(midiDevice);
    for (int value = -4; value <= 4; ++value)
        octave.addItem((value > 0 ? "+" : "") + juce::String(value) + " OIT", value + 5);
    for (int note = 0; note < 128; ++note)
    {
        lowNote.addItem(midiNoteName(note), note + 1);
        highNote.addItem(midiNoteName(note), note + 1);
    }
    velocityCurve.addItem("VEL LINEAR", 1);
    velocityCurve.addItem("VEL SOFT", 2);
    velocityCurve.addItem("VEL HARD", 3);
    velocityCurve.addItem("VEL CALIBRADA", 4);
    velocityCurve.addItem("VEL EDITADA", 5);
    for (auto* box : { &mode, &sustain, &midiChannel, &octave, &lowNote, &highNote, &velocityCurve })
    {
        box->onChange = [this] { applyConfig(); };
        addAndMakeVisible(*box);
    }
    presetBox.onChange = [this]
    {
        const auto selected = presetBox.getSelectedItemIndex();
        if (juce::isPositiveAndBelow(selected, (int) presets.size()))
            processor.selectLayerPreset(index, presets[(size_t) selected].bank,
                                         presets[(size_t) selected].program);
    };
    if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        refreshMidiDevices(processor.availableMidiDevices());
    else
        refreshMidiDevices({});
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::refreshMidiDevices(
    const juce::Array<juce::MidiDeviceInfo>& devices)
{
    juce::String fingerprint;
    for (const auto& device : devices) fingerprint << device.identifier << ";";
    if (fingerprint == midiDeviceFingerprint && midiDevice.getNumItems() > 0) return;
    midiDeviceFingerprint = fingerprint;
    midiDevices = devices;
    const auto selected = processor.layerMidiDevice(index);
    midiDevice.clear(juce::dontSendNotification);
    midiDevice.addItem("TODOS OS CONTROLADORES", 1);
    int selectedId = 1;
    for (int item = 0; item < devices.size(); ++item)
    {
        const auto& device = devices.getReference(item);
        // The item value stores the stable CoreMIDI identifier; its visible
        // label remains the human-readable device name.
        midiDevice.addItem(device.name, item + 2);
        if (device.identifier == selected) selectedId = item + 2;
    }
    midiDevice.setSelectedId(selectedId, juce::dontSendNotification);
    midiDevice.setTextWhenNothingSelected("CONTROLADOR MIDI");
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showLayerEditor()
{
    const auto prefix = "layer" + juce::String(index + 1);
    const auto actionWidth = editorContentWidth(this, 930);
    auto* dialog = new LayerEditorWindow(
        "EDITAR LAYER", "Ajuste os controles desta layer sem expandir o canal.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto valueOf = [this](const juce::String& id, float fallback)
    {
        if (auto* value = processor.parameters.getRawParameterValue(id)) return value->load();
        return fallback;
    };
    const bool dockMode = dockCallback && dockCallback({}, {}, 600, false);
    const int knobsHeight = dockMode ? 230 : 104;
    auto* knobs = new KnobEditorPanel({
        { "VOLUME", valueOf(prefix + "Gain", 80.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "ATTACK", valueOf(prefix + "Attack", 5.0f), 0.0f, 100.0f, 0.1f, 1 },
        { "RELEASE", valueOf(prefix + "Release", 50.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "CUTOFF", valueOf(prefix + "Cutoff", 100.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "REVERB", valueOf(prefix + "Reverb", 0.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "COMP", valueOf(prefix + "Comp", 0.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "EQ LOW dB", valueOf(prefix + "EqLow", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "EQ MID dB", valueOf(prefix + "EqMid", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "EQ HIGH dB", valueOf(prefix + "EqHigh", 0.0f), -18.0f, 18.0f, 0.1f, 1 },
        { "GAIN MOTOR dB", valueOf(prefix + "PreGainDb", 0.0f), -18.0f, 18.0f, 0.1f, 1 }
    }, dockMode ? 5 : 10);
    const std::array<const char*, 10> editorParameterSuffixes {
        "Gain", "Attack", "Release", "Cutoff", "Reverb", "Comp",
        "EqLow", "EqMid", "EqHigh", "PreGainDb"
    };
    for (int control = 0; control < (int) editorParameterSuffixes.size(); ++control)
        knobs->bindParameter(control, processor.parameters,
                             prefix + editorParameterSuffixes[(size_t) control]);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto* sf2Panel = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::sf2
        ? new Sf2EditorPanel(processor, index,
            [safe] { if (safe != nullptr) safe->refresh(); }) : nullptr;
    if (sf2Panel != nullptr)
    {
        sf2Panel->useCompactLayout(true);
        sf2Panel->setSize(actionWidth, 244);
    }
    if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord
        || processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample
        || processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::sf2)
    {
        static MoogKnobLook nordKnobLook;
        for (int control = 0; control < 10; ++control)
            knobs->sliderAt(control).setLookAndFeel(&nordKnobLook);
    }
    knobs->useDenseGrid(!dockMode);
    knobs->setSize(actionWidth, knobsHeight);
    auto* effectButtons = new LayerEffectButtons(
        [safe] { if (safe != nullptr) safe->showReverbEditor(); },
        [safe] { if (safe != nullptr) safe->showCompressorEditor(); },
        processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::sf2
            ? std::function<void()>([safe] { if (safe != nullptr) safe->showChorusEditor(); })
            : std::function<void()>{},
        [safe] { if (safe != nullptr) safe->showEqEditor(); },
        processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord
            || processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample
            ? std::function<void()>([safe] { if (safe != nullptr) safe->showNordEffectsEditor(); })
            : std::function<void()>{});
    auto* midiPanel = new LayerMidiLearnPanel(processor, index);
    midiPanel->getProperties().set("learnPanel", true);

    class CenteredPanel final : public juce::Component
    {
    public:
        CenteredPanel(juce::Component* child, int preferredWidth, int preferredHeight)
            : content(child), width(preferredWidth)
        {
            owned.add(child);
            addAndMakeVisible(child);
            setSize(preferredWidth, preferredHeight);
        }

        void resized() override
        {
            content->setBounds(getLocalBounds().withSizeKeepingCentre(
                juce::jmin(width, getWidth()), getHeight()));
        }

    private:
        juce::Component* content;
        int width;
        juce::OwnedArray<juce::Component> owned;
    };

    const auto isNordLayer = processor.layerType(index)
        == ClassicPlayerAudioProcessor::LayerType::nord;
    if (isNordLayer)
    {
        auto* importNordPanel = new NordPianoImportPanel(processor, index,
            selectedCategoryId(categoryBox),
            [safe](const juce::String& category)
            {
                if (safe == nullptr) return;
                const auto categories = ClassicPlayerAudioProcessor::soundFontCategories();
                const auto selected = categories.indexOf(category);
                if (selected >= 0)
                    safe->categoryBox.setSelectedId(selected + 1, juce::sendNotificationSync);
            },
            [safe] { if (safe != nullptr) safe->refresh(); });
        dialog->addCustomComponent(new CenteredPanel(new NordFaceplate(processor, index, false), actionWidth, 104));
        importNordPanel->setSize(actionWidth, 92);
        dialog->addCustomComponent(new CenteredPanel(importNordPanel, actionWidth, 92));
        auto* nordRouting = new LayerRoutingEditorPanel(processor, index);
        nordRouting->setSize(actionWidth, 164);
        dialog->addCustomComponent(new CenteredPanel(nordRouting, actionWidth, 164));
        auto* nordTimbrePanel = new NordPianoTimbrePanel(processor, index);
        nordTimbrePanel->setSize(actionWidth, 42);
        dialog->addCustomComponent(new CenteredPanel(nordTimbrePanel, actionWidth, 42));
    }
    if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        auto sampleCategory = processor.layerLibraryCategory(index);
        auto* importSamplePanel = new NordPianoImportPanel(processor, index, sampleCategory, {},
            [safe] { if (safe != nullptr) safe->refresh(); }, true);
        dialog->addCustomComponent(new CenteredPanel(new NordFaceplate(processor, index, true), actionWidth, 104));
        importSamplePanel->setSize(actionWidth, 92);
        dialog->addCustomComponent(new CenteredPanel(importSamplePanel, actionWidth, 92));
        auto* nsmpRouting = new LayerRoutingEditorPanel(processor, index);
        nsmpRouting->setSize(actionWidth, 156);
        dialog->addCustomComponent(new CenteredPanel(nsmpRouting, actionWidth, 156));
    }

    // On a 13-inch display the complete editor, including numeric values and
    // footer, must fit without an inner scroll area.
    if (sf2Panel != nullptr)
    {
        dialog->addCustomComponent(new CenteredPanel(new Sf2Faceplate(processor, index), actionWidth, 84));
        dialog->addCustomComponent(new CenteredPanel(sf2Panel, actionWidth, 244));
    }
    const auto layerType = processor.layerType(index);
    bool splitDynamics = false;
    if (layerType == ClassicPlayerAudioProcessor::LayerType::sf2
        || layerType == ClassicPlayerAudioProcessor::LayerType::nord
        || layerType == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        auto* dynamicsButtons = new LayerDynamicsButtons(
            [safe] { if (safe != nullptr) safe->showAdsrEditor(); },
            [safe] { if (safe != nullptr) safe->showVelocityEditor(); });
        splitDynamics = dockCallback && dockCallback({}, {}, 600, false);
        if (splitDynamics) dynamicsButtons->showOnly(1);
        dialog->addCustomComponent(new CenteredPanel(dynamicsButtons, actionWidth, 38));
        if (splitDynamics)
        {
            auto* velocityOnly = new LayerDynamicsButtons(
                [safe] { if (safe != nullptr) safe->showAdsrEditor(); },
                [safe] { if (safe != nullptr) safe->showVelocityEditor(); });
            velocityOnly->showOnly(2);
            dialog->addCustomComponent(new CenteredPanel(velocityOnly, actionWidth, 38));
        }
    }
    dialog->addCustomComponent(new CenteredPanel(new LayerPresetFilePanel(
        [safe] { if (safe != nullptr) safe->saveLayerPreset(); },
        [safe] { if (safe != nullptr) safe->loadLayerPreset(); }), actionWidth, 34));
    dialog->addCustomComponent(new CenteredPanel(new LayerInputOptionsPanel(processor, index), actionWidth, 36));
    dialog->addCustomComponent(new CenteredPanel(knobs, actionWidth, knobsHeight));
    dialog->addCustomComponent(new SideBySideEditorPanel(effectButtons, midiPanel, actionWidth, 54));
    const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds());
    const auto screenHeight = display != nullptr ? display->userArea.getHeight() : 700;
    knobs->setOnValueChange([safe = juce::Component::SafePointer<LayerStrip>(this), knobs, prefix]
    {
        if (safe == nullptr) return;
        const auto set = [safe, prefix](const juce::String& id, float value)
        {
            if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        set("Gain", knobs->value(0)); set("Attack", knobs->value(1));
        set("Release", knobs->value(2)); set("Cutoff", knobs->value(3));
        set("Reverb", knobs->value(4)); set("Comp", knobs->value(5));
        set("EqLow", knobs->value(6)); set("EqMid", knobs->value(7)); set("EqHigh", knobs->value(8));
        set("PreGainDb", knobs->value(9));
    });
    if (dockCallback && dockCallback({}, {}, 600, false))
    {
        std::vector<juce::Component*> dockedPanels;
        while (dialog->getNumCustomComponents() > 0)
        {
            dockedPanels.push_back(dialog->getCustomComponent(0));
            dialog->removeCustomComponent(0);
        }
        delete dialog;
        {
            const auto kind = processor.layerType(index);
            std::vector<int> tabs;
            if (kind == ClassicPlayerAudioProcessor::LayerType::nord)
                tabs = splitDynamics ? std::vector<int>{ 0, 0, 2, 0, 1, 4, 0, 2, 0, 3 } : std::vector<int>{ 0, 0, 2, 0, 1, 0, 2, 0, 3 };
            else if (kind == ClassicPlayerAudioProcessor::LayerType::nordSample)
                tabs = splitDynamics ? std::vector<int>{ 0, 0, 2, 1, 4, 0, 2, 0, 3 } : std::vector<int>{ 0, 0, 2, 1, 0, 2, 0, 3 };
            else
                tabs = splitDynamics ? std::vector<int>{ 0, 1, 4, 0, 2, 0, 3 } : std::vector<int>{ 0, 1, 0, 2, 0, 3 };
            if (kind == ClassicPlayerAudioProcessor::LayerType::sf2)
                tabs.insert(tabs.begin(), 0);
            if (tabs.size() == dockedPanels.size())
                for (size_t k = 0; k < tabs.size(); ++k)
                    dockedPanels[k]->getProperties().set("dockTab", tabs[k]);
        }
        dockCallback(layerTitle.getText(), std::move(dockedPanels), 930, false);
        return;
    }
    dialog->setSize(actionWidth + 52, juce::jmin(730, screenHeight - 12));
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe, dialog, knobs, prefix](int)
        {
            if (safe == nullptr) return;
            const auto set = [safe, prefix](const juce::String& id, float value)
            {
                if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
            };
            set("Gain", knobs->value(0));
            set("Attack", knobs->value(1));
            set("Release", knobs->value(2));
            set("Cutoff", knobs->value(3));
            set("Reverb", knobs->value(4));
            set("Comp", knobs->value(5));
            set("EqLow", knobs->value(6));
            set("EqMid", knobs->value(7));
            set("EqHigh", knobs->value(8));
            set("PreGainDb", knobs->value(9));
            safe->refresh();
        }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showAdsrEditor()
{
    const auto type = processor.layerType(index);
    if (type != ClassicPlayerAudioProcessor::LayerType::sf2
        && type != ClassicPlayerAudioProcessor::LayerType::nord
        && type != ClassicPlayerAudioProcessor::LayerType::nordSample
        && type != ClassicPlayerAudioProcessor::LayerType::dx7) return;

    const auto prefix = "layer" + juce::String(index + 1);
    const auto value = [this, &prefix](const char* suffix)
    {
        return processor.parameters.getRawParameterValue(prefix + suffix)->load();
    };
    auto* dialog = new LayerEditorWindow("ENVELOPE ADSR",
        juce::String::fromUTF8("Attack e Release usam a escala de 0 a 100 da layer; Decay é medido em ms e Sustain em %."),
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* graph = new AdsrEnvelopeGraph(
        processor.parameters.getRawParameterValue(prefix + "Attack"),
        processor.parameters.getRawParameterValue(prefix + "Decay"),
        processor.parameters.getRawParameterValue(prefix + "SustainLevel"),
        processor.parameters.getRawParameterValue(prefix + "Release"));
    dialog->addCustomComponent(graph);
    auto* knobs = new KnobEditorPanel({
        { "ATTACK 0-2s", value("Attack"), 0.0f, 100.0f, 0.1f, 1 },
        { "DECAY ms", value("Decay"), 0.0f, 5000.0f, 1.0f, 0 },
        { "SUSTAIN %", value("SustainLevel"), 0.0f, 100.0f, 1.0f, 0 },
        { "RELEASE 0-100", value("Release"), 0.0f, 100.0f, 1.0f, 0 }
    }, 4);
    for (int i = 0; i < 4; ++i)
        knobs->bindParameter(i, processor.parameters, prefix +
            std::array<const char*, 4> { "Attack", "Decay", "SustainLevel", "Release" }[(size_t) i]);
    auto* presetPanel = new AdsrPresetPanel(processor.parameters, prefix,
        [knobs](const std::array<float, 4>& values)
        {
            for (int i = 0; i < 4; ++i)
                knobs->setValue(i, values[(size_t) i]);
        });
    dialog->addCustomComponent(presetPanel);
    dialog->addCustomComponent(knobs);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    dialog->setSize(770, 560);
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    if (dockSubAlert(dockCallback, dialog, "ENVELOPE ADSR")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showVelocityEditor()
{
    const auto type = processor.layerType(index);
    if (type != ClassicPlayerAudioProcessor::LayerType::sf2
        && type != ClassicPlayerAudioProcessor::LayerType::nord
        && type != ClassicPlayerAudioProcessor::LayerType::nordSample
        && type != ClassicPlayerAudioProcessor::LayerType::dx7) return;
    auto* dialog = new LayerEditorWindow("CURVA DE VELOCITY",
        "Ajuste a resposta ao toque ou desenhe uma curva. Entrada e saida MIDI: 1 a 127.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    dialog->addCustomComponent(new VelocityCurveEditorPanel(processor, index));
    const juce::Component::SafePointer<LayerStrip> safe(this);
    dialog->fitWithinApp(this);
    if (dockSubAlert(dockCallback, dialog, "CURVA DE VELOCITY")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showReverbEditor()
{
    const auto prefix = "layer" + juce::String(index + 1);
    auto* dialog = new LayerEditorWindow(
        "REVERB DA LAYER", "O knob REVERB controla a quantidade. Ajuste o carater da sala abaixo.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* knobs = new KnobEditorPanel({
        { "TAMANHO", processor.parameters.getRawParameterValue(prefix + "ReverbSize")->load(), 0.0f, 100.0f, 1.0f, 0 },
        { "DIFUSAO", 100.0f - processor.parameters.getRawParameterValue(prefix + "ReverbDamping")->load(), 0.0f, 100.0f, 1.0f, 0 },
        { "LARGURA", processor.parameters.getRawParameterValue(prefix + "ReverbWidth")->load(), 0.0f, 100.0f, 1.0f, 0 },
        { "MIX", processor.parameters.getRawParameterValue(prefix + "Reverb")->load(), 0.0f, 100.0f, 1.0f, 0 }
    }, 4);
    knobs->setSize(700, 174);
    // The mix knob is also the layer's learned REVERB target. Keep this
    // editor live when the value comes from a hardware controller.
    knobs->bindParameter(3, processor.parameters, prefix + "Reverb");
    auto* presets = new EffectPresetPanel("PRESET", {
        "Piano Intimo", "Sala Clara", "Worship Hall", "Ambient Grande"
    });
    const auto* savedPresetValue = processor.parameters.getRawParameterValue(prefix + "ReverbPreset");
    auto selectedPreset = savedPresetValue != nullptr ? juce::roundToInt(savedPresetValue->load()) : -1;
    const auto presetMatchesCurrentValues = [&] (int preset)
    {
        if (!juce::isPositiveAndBelow(preset, (int) factoryReverbPresets.size())) return false;
        const auto& values = factoryReverbPresets[(size_t) preset];
        const auto current = [&] (const char* suffix) { return processor.parameters.getRawParameterValue(prefix + suffix)->load(); };
        return std::abs(current("ReverbSize") - values[0]) < 0.1f
            && std::abs(current("ReverbDamping") - (100.0f - values[1])) < 0.1f
            && std::abs(current("ReverbWidth") - values[2]) < 0.1f
            && std::abs(current("Reverb") - values[3]) < 0.1f;
    };
    // Keep the identity of the last chosen preset even if the player fine-tunes
    // its knobs. The four audio parameters are saved separately and must not
    // be reset just to display the preset name after reopening a performance.
    // Older performances without a marker can only be identified when their
    // values still match a factory preset exactly.
    if (selectedPreset < 0)
    {
        for (int preset = 0; preset < (int) factoryReverbPresets.size(); ++preset)
        {
            if (presetMatchesCurrentValues(preset))
            {
                selectedPreset = preset;
                break;
            }
        }
    }
    if (selectedPreset >= 0) presets->setSelectedPreset(selectedPreset);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    dialog->addCustomComponent(new CentredEditorPanel(presets, 700));
    dialog->addCustomComponent(new CentredEditorPanel(new EffectPresetFilePanel(
        [safe] { if (safe != nullptr) safe->saveEffectPreset("REVERB"); },
        [safe, knobs, presets, prefix]
        {
            if (safe == nullptr) return;
            safe->loadEffectPreset("REVERB", [safe, knobs, presets, prefix]
            {
                if (safe == nullptr) return;
                presets->setSelectedPreset(-1);
                knobs->setValue(0, safe->processor.parameters.getRawParameterValue(prefix + "ReverbSize")->load());
                knobs->setValue(1, 100.0f - safe->processor.parameters.getRawParameterValue(prefix + "ReverbDamping")->load());
                knobs->setValue(2, safe->processor.parameters.getRawParameterValue(prefix + "ReverbWidth")->load());
                knobs->setValue(3, safe->processor.parameters.getRawParameterValue(prefix + "Reverb")->load());
            });
        }), 700));
    dialog->addCustomComponent(new CentredEditorPanel(new ReverbRoomPanel(knobs), 700));
    dialog->setSize(760, 440);
    dialog->fitWithinApp(this);
    const auto setParameter = [safe, prefix](const juce::String& id, float value)
    {
        if (safe == nullptr) return;
        if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    presets->onPresetSelected = [safe, knobs, setParameter](int preset)
    {
        if (safe == nullptr || preset < 0) return;
        // Reverb size, damping, width and mix. The four voicings move from a
        // close piano room to the long, wide tail commonly used for worship.
        const auto& selected = factoryReverbPresets[(size_t) juce::jlimit(0, 3, preset)];
        for (int control = 0; control < 4; ++control)
            knobs->setValue(control, selected[(size_t) control]);
        setParameter("ReverbSize", selected[0]);
        setParameter("ReverbDamping", 100.0f - selected[1]);
        setParameter("ReverbWidth", selected[2]);
        setParameter("Reverb", selected[3]);
        setParameter("ReverbPreset", static_cast<float>(preset));
    };
    knobs->setOnValueChange([safe, knobs, prefix]
    {
        if (safe == nullptr) return;
        const auto set = [safe, prefix](const juce::String& id, float value)
        {
            if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        set("ReverbSize", juce::jlimit(0.0f, 100.0f, knobs->value(0)));
        set("ReverbDamping", 100.0f - juce::jlimit(0.0f, 100.0f, knobs->value(1)));
        set("ReverbWidth", juce::jlimit(0.0f, 100.0f, knobs->value(2)));
        set("Reverb", juce::jlimit(0.0f, 100.0f, knobs->value(3)));
    });
    if (dockSubAlert(dockCallback, dialog, "REVERB")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::saveLayerPreset()
{
    juce::String typeName = "Layer";
    switch (processor.layerType(index))
    {
        case ClassicPlayerAudioProcessor::LayerType::sf2: typeName = "SF2"; break;
        case ClassicPlayerAudioProcessor::LayerType::nord: typeName = "Nord"; break;
        case ClassicPlayerAudioProcessor::LayerType::nordSample: typeName = "Nord NSMP"; break;
        case ClassicPlayerAudioProcessor::LayerType::nordOrgan: typeName = "Nord Organ"; break;
        case ClassicPlayerAudioProcessor::LayerType::dx7: typeName = "DX7"; break;
        case ClassicPlayerAudioProcessor::LayerType::analog: typeName = "Moog"; break;
        case ClassicPlayerAudioProcessor::LayerType::electricPiano: typeName = "Classic Rhodes"; break;
        case ClassicPlayerAudioProcessor::LayerType::hammond: typeName = "Hammond"; break;
        default: break;
    }
    const auto defaultFile = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Classic Player " + typeName + ".cklayer");
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText("Exportar preset da layer", activeUiLanguage.load()), defaultFile, "*.cklayer");
    const juce::Component::SafePointer<LayerStrip> safe(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File{}) return;
            juce::File saved;
            const auto result = safe->processor.saveLayerPreset(safe->index, chooser.getResult(), saved);
            juce::AlertWindow::showMessageBoxAsync(
                result.wasOk() ? juce::MessageBoxIconType::InfoIcon
                               : juce::MessageBoxIconType::WarningIcon,
                result.wasOk() ? "Preset da layer exportado" : "Falha ao exportar preset",
                result.wasOk() ? "Arquivo exportado para:\n" + saved.getFullPathName()
                               : result.getErrorMessage());
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::loadLayerPreset()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText("Importar preset da layer", activeUiLanguage.load()), juce::File{}, "*.cklayer");
    const juce::Component::SafePointer<LayerStrip> safe(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                           | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            if (safe == nullptr || androidChooserInput(chooser) == juce::File{}) return;
   #else
            if (safe == nullptr || chooser.getResult() == juce::File{}) return;
   #endif
   #if JUCE_ANDROID
            const auto result = safe->processor.loadLayerPreset(safe->index, androidChooserInput(chooser));
   #else
            const auto result = safe->processor.loadLayerPreset(safe->index, chooser.getResult());
   #endif
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Falha ao importar preset",
                                                       result.getErrorMessage());
            else
                safe->refresh();
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::saveEffectPreset(const juce::String& effect)
{
    const juce::String extension = effect == "EQ" ? ".ckeq"
                                 : effect == "COMP" ? ".ckcomp"
                                 : ".ckreverb";
    const auto defaultFile = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Classic Player " + effect + extension);
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText("Exportar preset de " + effect, activeUiLanguage.load()), defaultFile, "*" + extension);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                           | juce::FileBrowserComponent::canSelectFiles
                           | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe, effect, extension](const juce::FileChooser& chooser)
        {
            if (safe == nullptr || chooser.getResult() == juce::File{}) return;
            auto destination = chooser.getResult();
            if (destination.getFileExtension().toLowerCase() != extension)
                destination = destination.withFileExtension(extension);
            juce::ValueTree preset("ClassicPlayerEffectPreset");
            preset.setProperty("format", 1, nullptr);
            preset.setProperty("effect", effect, nullptr);
            const auto prefix = "layer" + juce::String(safe->index + 1);
            juce::StringArray suffixes;
            if (effect == "EQ")
                suffixes = { "EqLow", "EqMid", "EqHigh", "EqLowFrequency", "EqMidFrequency",
                             "EqHighFrequency", "EqLowQ", "EqMidQ", "EqHighQ" };
            else if (effect == "COMP")
                suffixes = { "Comp", "CompThreshold", "CompRatio", "CompAttack",
                             "CompRelease", "CompMakeup" };
            else
                suffixes = { "Reverb", "ReverbSize", "ReverbDamping", "ReverbWidth" };
            for (const auto& suffix : suffixes)
                if (auto* value = safe->processor.parameters.getRawParameterValue(prefix + suffix))
                    preset.setProperty(suffix, value->load(), nullptr);
            if (effect == "EQ")
            {
                const auto config = safe->processor.layerConfig(safe->index);
                preset.setProperty("LowCut", config.highPassHz, nullptr);
                preset.setProperty("HighCut", config.lowPassHz, nullptr);
            }
            auto xml = preset.createXml();
            const auto ok = xml != nullptr && destination.replaceWithText(xml->toString());
            juce::AlertWindow::showMessageBoxAsync(
                ok ? juce::MessageBoxIconType::InfoIcon : juce::MessageBoxIconType::WarningIcon,
                localizedUiText(ok ? "Preset exportado" : "Falha ao exportar preset", activeUiLanguage.load()),
                ok ? localizedUiText(juce::String::fromUTF8("Arquivo exportado para:\n") + destination.getFullPathName(), activeUiLanguage.load())
                   : localizedUiText(juce::String::fromUTF8("Não foi possível exportar o preset."), activeUiLanguage.load()));
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::loadEffectPreset(
    const juce::String& effect, std::function<void()> onLoaded)
{
    const juce::String extension = effect == "EQ" ? ".ckeq"
                                 : effect == "COMP" ? ".ckcomp"
                                 : ".ckreverb";
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText(juce::String::fromUTF8("Importar preset de ") + effect, activeUiLanguage.load()), juce::File{}, "*" + extension);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                           | juce::FileBrowserComponent::canSelectFiles,
        [safe, effect, onLoaded = std::move(onLoaded)](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            if (safe == nullptr || androidChooserInput(chooser) == juce::File{}) return;
   #else
            if (safe == nullptr || chooser.getResult() == juce::File{}) return;
   #endif
   #if JUCE_ANDROID
            auto xml = juce::XmlDocument::parse(androidChooserInput(chooser));
   #else
            auto xml = juce::XmlDocument::parse(chooser.getResult());
   #endif
            if (xml == nullptr)
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       localizedUiText(juce::String::fromUTF8("Preset inválido"), activeUiLanguage.load()),
                                                       localizedUiText(juce::String::fromUTF8("O arquivo está corrompido."), activeUiLanguage.load()));
                return;
            }
            const auto preset = juce::ValueTree::fromXml(*xml);
            if (!preset.hasType("ClassicPlayerEffectPreset")
                || preset.getProperty("effect").toString() != effect)
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       localizedUiText(juce::String::fromUTF8("Preset incompatível"), activeUiLanguage.load()),
                                                       localizedUiText(juce::String::fromUTF8("Escolha um preset de ") + effect + ".", activeUiLanguage.load()));
                return;
            }
            const auto prefix = "layer" + juce::String(safe->index + 1);
            for (int property = 0; property < preset.getNumProperties(); ++property)
            {
                const auto suffix = preset.getPropertyName(property).toString();
                if (suffix == "format" || suffix == "effect" || suffix == "LowCut" || suffix == "HighCut")
                    continue;
                if (auto* parameter = safe->processor.parameters.getParameter(prefix + suffix))
                {
                    const auto value = static_cast<float>(preset.getProperty(suffix));
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
                }
            }
            if (effect == "REVERB")
            {
                // Imported effect files can contain arbitrary settings; they
                // are not one of the built-in choices shown in the selector.
                if (auto* parameter = safe->processor.parameters.getParameter(prefix + "ReverbPreset"))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(-1.0f));
            }
            if (effect == "EQ")
            {
                auto config = safe->processor.layerConfig(safe->index);
                config.highPassHz = static_cast<float>(preset.getProperty("LowCut", config.highPassHz));
                config.lowPassHz = static_cast<float>(preset.getProperty("HighCut", config.lowPassHz));
                safe->processor.setLayerConfig(safe->index, config);
            }
            if (onLoaded) onLoaded();
            safe->refresh();
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showEqEditor()
{
    const juce::Component::SafePointer<LayerStrip> safe(this);
    showParametricLayerEqEditor(processor, index, this,
        [safe] { if (safe != nullptr) safe->saveEffectPreset("EQ"); },
        [safe](std::function<void()> loaded)
        {
            if (safe != nullptr) safe->loadEffectPreset("EQ", std::move(loaded));
        }, dockCallback);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showCompressorEditor()
{
    const auto prefix = "layer" + juce::String(index + 1);
    auto* dialog = new LayerEditorWindow(
        "COMPRESSOR DA LAYER", "O knob COMP controla a mistura. Ajuste a dinamica abaixo.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* knobs = new KnobEditorPanel({
        { "THRESHOLD dB", processor.parameters.getRawParameterValue(prefix + "CompThreshold")->load(), -60.0f, 0.0f, 0.1f, 1 },
        { "RATIO", processor.parameters.getRawParameterValue(prefix + "CompRatio")->load(), 1.0f, 20.0f, 0.1f, 1 },
        { "ATTACK ms", processor.parameters.getRawParameterValue(prefix + "CompAttack")->load(), 0.1f, 100.0f, 0.1f, 1 },
        { "RELEASE ms", processor.parameters.getRawParameterValue(prefix + "CompRelease")->load(), 5.0f, 1000.0f, 1.0f, 0 },
        { "MAKEUP dB", processor.parameters.getRawParameterValue(prefix + "CompMakeup")->load(), 0.0f, 24.0f, 0.1f, 1 }
    }, 3);
    auto* graph = new CompressorResponseView(processor, index);
    auto* presets = new EffectPresetPanel("PRESET", {
        "Piano Natural", "Piano Presenca", "Worship Suave", "Worship Sustentado"
    });
    for (int preset = 0; preset < (int) factoryCompressorPresets.size(); ++preset)
    {
        const auto& values = factoryCompressorPresets[(size_t) preset];
        const auto current = [&] (const char* suffix) { return processor.parameters.getRawParameterValue(prefix + suffix)->load(); };
        if (std::abs(current("CompThreshold") - values[0]) < 0.1f
            && std::abs(current("CompRatio") - values[1]) < 0.1f
            && std::abs(current("CompAttack") - values[2]) < 0.1f
            && std::abs(current("CompRelease") - values[3]) < 0.1f
            && std::abs(current("CompMakeup") - values[4]) < 0.1f
            && std::abs(current("Comp") - values[5]) < 0.1f)
        {
            presets->setSelectedPreset(preset);
            break;
        }
    }
    const juce::Component::SafePointer<LayerStrip> safe(this);
    dialog->addCustomComponent(new CentredEditorPanel(presets, 700));
    dialog->addCustomComponent(new CentredEditorPanel(new EffectPresetFilePanel(
        [safe] { if (safe != nullptr) safe->saveEffectPreset("COMP"); },
        [safe, knobs, prefix]
        {
            if (safe == nullptr) return;
            safe->loadEffectPreset("COMP", [safe, knobs, prefix]
            {
                if (safe == nullptr) return;
                const std::array<const char*, 5> names {
                    "CompThreshold", "CompRatio", "CompAttack", "CompRelease", "CompMakeup"
                };
                for (int i = 0; i < 5; ++i)
                    knobs->setValue(i, safe->processor.parameters.getRawParameterValue(prefix + names[(size_t) i])->load());
            });
        }), 700));
    knobs->useDenseGrid(true);
    const auto contentWidth = editorContentWidth(this, 1000);
    dialog->addCustomComponent(new SideBySideEditorPanel(graph, knobs, contentWidth, 240));
    dialog->setSize(contentWidth + 52, 448);
    dialog->fitWithinApp(this);
    const auto setParameter = [safe, prefix](const juce::String& id, float value)
    {
        if (safe == nullptr) return;
        if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    presets->onPresetSelected = [safe, knobs, setParameter](int preset)
    {
        if (safe == nullptr || preset < 0) return;
        // Threshold, ratio, attack, release, makeup and parallel mix. The
        // first two start from Yamaha's documented piano compressor programs;
        // the worship variants remain gentle enough to preserve piano attack.
        const auto& selected = factoryCompressorPresets[(size_t) juce::jlimit(0, 3, preset)];
        for (int control = 0; control < 5; ++control)
            knobs->setValue(control, selected[(size_t) control]);
        setParameter("CompThreshold", selected[0]);
        setParameter("CompRatio", selected[1]);
        setParameter("CompAttack", selected[2]);
        setParameter("CompRelease", selected[3]);
        setParameter("CompMakeup", selected[4]);
        setParameter("Comp", selected[5]);
    };
    knobs->setOnValueChange([safe, knobs, prefix]
    {
        if (safe == nullptr) return;
        const auto set = [safe, prefix](const juce::String& id, float value)
        {
            if (auto* parameter = safe->processor.parameters.getParameter(prefix + id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        set("CompThreshold", juce::jlimit(-60.0f, 0.0f, knobs->value(0)));
        set("CompRatio", juce::jlimit(1.0f, 20.0f, knobs->value(1)));
        set("CompAttack", juce::jlimit(0.1f, 100.0f, knobs->value(2)));
        set("CompRelease", juce::jlimit(5.0f, 1000.0f, knobs->value(3)));
        set("CompMakeup", juce::jlimit(0.0f, 24.0f, knobs->value(4)));
    });
    graph->onCurveChanged = [knobs](int handle, float value)
    {
        knobs->setValue(handle, value);
    };
    if (dockSubAlert(dockCallback, dialog, "COMPRESSOR")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

// Editor for the standalone pad strip: load a file into each pad, learn a CC
// for each pad / STOP and set the crossfade. Not tied to any layer.
class PadStripEditorContent final : public juce::Component, private juce::Timer
{
public:
    explicit PadStripEditorContent(ClassicPlayerAudioProcessor& p) : processor(p)
    {
        auto& bank = processor.padStrip();
        for (int pad = 0; pad < 12; ++pad)
        {
            auto& name = names[(size_t) pad];
            name.setColour(juce::Label::textColourId, juce::Colour(0xff15191d));
            name.setColour(juce::Label::backgroundColourId, drumPadColour(pad));
            name.setJustificationType(juce::Justification::centred);
            name.setFont(juce::FontOptions(12.0f, juce::Font::bold));
            addAndMakeVisible(name);
            auto& load = loadButtons[(size_t) pad];
            load.setButtonText("LOAD");
            flatButton(load);
            load.onClick = [this, pad] { chooseSample(pad); };
            addAndMakeVisible(load);
            auto& learn = learnButtons[(size_t) pad];
            learn.setButtonText("LEARN");
            flatButton(learn);
            learn.onClick = [this, pad] { processor.padStrip().learn(pad); refresh(); };
            learn.onClearMapping = [this, pad] { processor.padStrip().clearMapping(pad); refresh(); };
            addAndMakeVisible(learn);
        }
        flatButton(stopLearn);
        stopLearn.onClick = [this] { processor.padStrip().learn(12); refresh(); };
        stopLearn.onClearMapping = [this] { processor.padStrip().clearMapping(12); refresh(); };
        addAndMakeVisible(stopLearn);
        fadeSlider.setRange(0.02, 10.0, 0.01);
        fadeSlider.setTextValueSuffix(" s crossfade");
        fadeSlider.setValue(bank.fadeSeconds(), juce::dontSendNotification);
        fadeSlider.onValueChange = [this] { processor.padStrip().setFadeSeconds(fadeSlider.getValue()); };
        addAndMakeVisible(fadeSlider);
        channelLabel.setText(juce::String::fromUTF8("CANAL MIDI DOS PADS"), juce::dontSendNotification);
        channelLabel.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        addAndMakeVisible(channelLabel);
        channelBox.addItem("TODOS", 1);
        for (int ch = 1; ch <= 16; ++ch) channelBox.addItem("CANAL " + juce::String(ch), ch + 1);
        channelBox.setSelectedId(bank.midiChannel() + 1, juce::dontSendNotification);
        channelBox.onChange = [this] { processor.padStrip().setMidiChannel(channelBox.getSelectedId() - 1); };
        addAndMakeVisible(channelBox);
        setSize(560, 12 * 32 + 84 + 34);
        refresh();
        startTimerHz(8);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(8, 6);
        for (int pad = 0; pad < 12; ++pad)
        {
            auto row = area.removeFromTop(32).reduced(0, 2);
            names[(size_t) pad].setBounds(row.removeFromLeft(row.getWidth() * 45 / 100));
            row.removeFromLeft(6);
            loadButtons[(size_t) pad].setBounds(row.removeFromLeft(row.getWidth() / 2).reduced(1, 0));
            learnButtons[(size_t) pad].setBounds(row.reduced(1, 0));
        }
        area.removeFromTop(6);
        stopLearn.setBounds(area.removeFromTop(30).reduced(2));
        fadeSlider.setBounds(area.removeFromTop(32));
        area.removeFromTop(4);
        auto channelRow = area.removeFromTop(28);
        channelLabel.setBounds(channelRow.removeFromLeft(channelRow.getWidth() * 55 / 100));
        channelBox.setBounds(channelRow.reduced(1, 0));
    }

private:
    void timerCallback() override { if (isShowing()) refresh(); }
    void chooseSample(int pad)
    {
        fileChooser = std::make_unique<juce::FileChooser>(
            localizedUiText(juce::String::fromUTF8("Carregar áudio do pad"), activeUiLanguage.load()),
            juce::File{}, "*.mp3;*.wav;*.aiff;*.flac");
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this, pad](const juce::FileChooser& chooser)
            {
   #if JUCE_ANDROID
                const auto file = androidChooserInput(chooser);
   #else
                const auto file = chooser.getResult();
   #endif
                if (!file.existsAsFile()) return;
                const auto result = processor.padStrip().load(pad, file);
                if (result.failed())
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                           "PADS", result.getErrorMessage());
                refresh();
            });
    }
    void refresh()
    {
        auto& bank = processor.padStrip();
        for (int pad = 0; pad < 12; ++pad)
        {
            const auto path = bank.path(pad);
            const auto factory = path.fromFirstOccurrenceOf("@factory-pad:", false, false);
            const auto label = ContinuousPadBank::noteName(pad) + "  -  "
                + (factory.isNotEmpty() ? juce::String::fromUTF8("padr\xc3\xa3o")
                   : path.isNotEmpty() ? juce::File(path).getFileNameWithoutExtension() : juce::String("vazio"));
            names[(size_t) pad].setText(label, juce::dontSendNotification);
            const int cc = bank.mapping(pad);
            setButtonTextIfChanged(learnButtons[(size_t) pad],
                bank.learningTarget() == pad ? juce::String("MOVA O CC")
                : cc >= 0 ? ContinuousPadBank::mappingText(cc) : juce::String("LEARN"));
        }
        const int stopCC = bank.mapping(12);
        setButtonTextIfChanged(stopLearn,
            bank.learningTarget() == 12 ? juce::String("STOP: MOVA O CC")
            : stopCC >= 0 ? "STOP: " + ContinuousPadBank::mappingText(stopCC) : juce::String("LEARN STOP"));
    }
    ClassicPlayerAudioProcessor& processor;
    std::array<juce::Label, 12> names;
    std::array<juce::TextButton, 12> loadButtons;
    std::array<MidiLearnButton, 12> learnButtons;
    MidiLearnButton stopLearn { "LEARN STOP" };
    juce::Slider fadeSlider;
    juce::Label channelLabel;
    juce::ComboBox channelBox;
    std::unique_ptr<juce::FileChooser> fileChooser;
};

class ClassicPlayerAudioProcessorEditor::PadStripPanel final : public juce::Component, private juce::Timer
{
public:
    explicit PadStripPanel(ClassicPlayerAudioProcessor& p) : processor(p)
    {
        for (int pad = 0; pad < 12; ++pad)
        {
            auto& trigger = pads[(size_t) pad];
            trigger.setName("STRIP_PAD_" + juce::String(pad + 1));
            trigger.getProperties().set("uiDataText", true);
            trigger.setColour(juce::TextButton::buttonColourId, drumPadColour(pad));
            trigger.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff15191d));
            trigger.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff15191d));
            trigger.onClick = [this, pad] { processor.padStrip().trigger(pad); };
            addAndMakeVisible(trigger);
        }
        stopButton.setButtonText("PARAR");
        stopButton.onClick = [this] { processor.padStrip().stop(); };
        addAndMakeVisible(stopButton);
        editButton.setButtonText("EDITAR PADS");
        editButton.onClick = [this]
        {
            juce::DialogWindow::LaunchOptions options;
            auto* content = new PadStripEditorContent(processor);
            content->setLookAndFeel(&classicLookAndFeel);
            options.content.setOwned(content);
            options.dialogTitle = "PADS";
            options.dialogBackgroundColour = juce::Colour(panel);
            options.escapeKeyTriggersCloseButton = true;
            options.useNativeTitleBar = true;
            options.resizable = false;
            options.launchAsync();
        };
        addAndMakeVisible(editButton);
        cutoffLabel.setText("CUTOFF", juce::dontSendNotification);
        volumeLabel.setText("VOLUME", juce::dontSendNotification);
        volumeLabel.setJustificationType(juce::Justification::centred);
        for (auto* label : { &cutoffLabel, &volumeLabel })
        {
            label->setColour(juce::Label::textColourId, juce::Colour(text));
            label->setFont(juce::FontOptions(11.0f, juce::Font::bold));
            addAndMakeVisible(*label);
        }
        cutoffSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        cutoffSlider.setRange(0.0, 100.0, 1.0);
        cutoffSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 18);
        cutoffSlider.setTextValueSuffix("%");
        cutoffSlider.getProperties().set("midiKey", "pk:strip:cut");
        cutoffSlider.onValueChange = [this] { processor.setPadStripCutoff((float) cutoffSlider.getValue()); };
        volumeKnob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        volumeKnob.setRange(0.0, 100.0, 1.0);
        volumeKnob.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 16);
        volumeKnob.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(onAccent));
        volumeKnob.getProperties().set("midiKey", "pk:strip:vol");
        volumeKnob.onValueChange = [this] { processor.setPadStripVolume((float) volumeKnob.getValue()); };
        addAndMakeVisible(cutoffSlider);
        addAndMakeVisible(volumeKnob);
        processor.ensurePadStripLoaded();
        refresh();
        startTimerHz(10);
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(panelLight).withAlpha(0.35f));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(6, 6);
        auto right = area.removeFromRight(juce::jmin(340, area.getWidth() / 2));
        area.removeFromRight(8);
        const auto padWidth = area.getWidth() / 12;
        for (int pad = 0; pad < 12; ++pad)
            pads[(size_t) pad].setBounds(area.getX() + pad * padWidth + 2, area.getY(),
                                         padWidth - 4, area.getHeight());
        auto knobArea = right.removeFromLeft(86);
        volumeLabel.setBounds(knobArea.removeFromTop(14));
        volumeKnob.setBounds(knobArea);
        right.removeFromLeft(8);
        auto row = right.removeFromTop(right.getHeight() / 3);
        stopButton.setBounds(row.reduced(0, 2));
        row = right.removeFromTop(right.getHeight() / 2);
        cutoffLabel.setBounds(row.removeFromLeft(54));
        cutoffSlider.setBounds(row);
        editButton.setBounds(right.reduced(0, 2));
    }

private:
    void timerCallback() override { if (isShowing()) refresh(); }

    void refresh()
    {
        if (!volumeKnob.isMouseButtonDown())
            volumeKnob.setValue(processor.padStripVolumeValue(), juce::dontSendNotification);
        if (!cutoffSlider.isMouseButtonDown())
            cutoffSlider.setValue(processor.padStripCutoffValue(), juce::dontSendNotification);
        auto& bank = processor.padStrip();
        static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const auto selected = bank.selected();
        if (selected != activePad) { activePad = selected; repaint(); }
        for (int pad = 0; pad < 12; ++pad)
        {
            auto& trigger = pads[(size_t) pad];
            const auto label = bank.path(pad).fromFirstOccurrenceOf("@factory-pad:", false, false);
            const auto baseLabel = label.isNotEmpty() ? label : juce::String(names[pad]);
            setButtonTextIfChanged(trigger, selected == pad ? juce::String::fromUTF8("\xe2\x97\x8f ") + baseLabel : baseLabel);
            // Active pad: full colour + white ring; every other pad dims while one is playing.
            setButtonColourIfChanged(trigger, juce::TextButton::buttonColourId,
                                     selected >= 0 && selected != pad ? drumPadColour(pad).darker(0.55f) : drumPadColour(pad));
            setButtonColourIfChanged(trigger, juce::TextButton::textColourOffId,
                                     selected >= 0 && selected != pad ? juce::Colour(0xffe8edf2) : juce::Colour(0xff15191d));
        }
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        if (activePad < 0 || activePad >= 12) return;
        g.setColour(juce::Colours::white);
        g.drawRoundedRectangle(pads[(size_t) activePad].getBounds().toFloat().expanded(1.5f), 5.0f, 3.0f);
    }

    int activePad = -1;

    ClassicPlayerAudioProcessor& processor;
    std::array<LeftClickOnlyButton, 12> pads;
    LeftClickOnlyButton stopButton;
    juce::TextButton editButton;
    juce::Slider cutoffSlider, volumeKnob;
    juce::Label cutoffLabel, volumeLabel;
};

void ClassicPlayerAudioProcessorEditor::LayerStrip::showDrumPadEditor()
{
    if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::drumPads && processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::continuousPads) return;
    auto* dialog = new LayerEditorWindow(processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::continuousPads ? "PADS CONTINUOS" : "DRUM PADS", {}, juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* pads = new DrumPadPanel(processor,index);
    pads->setControlsVisible(true);
    // Leave enough room for both complete columns and their LOAD/LEARN rows;
    // the previous width let the right column run underneath the dialog edge.
    // Keep both pad columns and their LOAD/LEARN rows inside the 678 px
    // dialog shown by the reference layout.
    pads->setSize(560, 430);
    dialog->addCustomComponent(pads);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    if (processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::continuousPads)
    {
        auto* eqButton = new juce::TextButton("EDITAR EQ / FILTROS");
        flatButton(*eqButton);
        eqButton->setSize(440, 34);
        eqButton->onClick = [safe] { if (safe != nullptr) safe->showEqEditor(); };
        dialog->addCustomComponent(eqButton);
    }
    if (dockAlertPanels(dockCallback, dialog, layerTitle.getText(), 700)) return;
    dialog->setSize(678, processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::continuousPads ? 572 : 552);
    dialog->fitWithinApp(this);
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->drumPadPanel.refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showChorusEditor()
{
    const auto type = processor.layerType(index);
    if (type != ClassicPlayerAudioProcessor::LayerType::dx7
        && type != ClassicPlayerAudioProcessor::LayerType::sf2
        && type != ClassicPlayerAudioProcessor::LayerType::hammond
        && type != ClassicPlayerAudioProcessor::LayerType::electricPiano) return;
    const auto prefix = "layer" + juce::String(index + 1);
    if (type == ClassicPlayerAudioProcessor::LayerType::sf2
        || type == ClassicPlayerAudioProcessor::LayerType::hammond
        || type == ClassicPlayerAudioProcessor::LayerType::electricPiano)
    {
        auto* dialog = new LayerEditorWindow(
            type == ClassicPlayerAudioProcessor::LayerType::hammond
                ? "CHORUS DA LAYER HAMMOND" : "CHORUS DA LAYER SF2",
            "Ajuste a intensidade, velocidade e profundidade do chorus.",
            juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
        dialog->setLookAndFeel(&classicLookAndFeel);
        auto* knobs = new KnobEditorPanel({
            { "MIX %", processor.parameters.getRawParameterValue(prefix + "Sf2Chorus")->load(),
              0.0f, 100.0f, 1.0f, 0 },
            { "VELOCIDADE Hz", processor.parameters.getRawParameterValue(prefix + "Sf2ChorusRate")->load(),
              0.1f, 5.0f, 0.01f, 2 },
            { "PROFUNDIDADE ms", processor.parameters.getRawParameterValue(prefix + "Sf2ChorusDepth")->load(),
              0.0f, 20.0f, 0.1f, 1 }
        }, 3);
        knobs->bindParameter(0, processor.parameters, prefix + "Sf2Chorus");
        knobs->bindParameter(1, processor.parameters, prefix + "Sf2ChorusRate");
        knobs->bindParameter(2, processor.parameters, prefix + "Sf2ChorusDepth");
        dialog->addCustomComponent(knobs);
        const juce::Component::SafePointer<LayerStrip> safe(this);
        dialog->fitWithinApp(this);
        if (dockSubAlert(dockCallback, dialog, "CHORUS")) return;
        dialog->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
        return;
    }
    auto* dialog = new LayerEditorWindow(
        "CHORUS DA LAYER DX7", "Ajuste o chorus em tempo real.", juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* knobs = new KnobEditorPanel({
        { "MIX", processor.parameters.getRawParameterValue(prefix + "Dx7Chorus")->load(),
          0.0f, 100.0f, 1.0f, 0 }
    }, 1);
    dialog->addCustomComponent(knobs);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    knobs->setOnValueChange([safe, knobs, prefix]
    {
        if (safe == nullptr) return;
        if (auto* parameter = safe->processor.parameters.getParameter(prefix + "Dx7Chorus"))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(knobs->value(0)));
    });
    dialog->fitWithinApp(this);
    if (dockSubAlert(dockCallback, dialog, "CHORUS")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::openTabPage(int tab)
{
    const auto type = processor.layerType(index);
    const bool nordType = type == ClassicPlayerAudioProcessor::LayerType::nord
                       || type == ClassicPlayerAudioProcessor::LayerType::nordSample;
    if (tab == 4 && (nordType || type == ClassicPlayerAudioProcessor::LayerType::sf2)) showVelocityEditor();
    else if (tab == 1 && (nordType || type == ClassicPlayerAudioProcessor::LayerType::sf2)) showAdsrEditor();
    else if (tab == 3 && (nordType || type == ClassicPlayerAudioProcessor::LayerType::sf2)) showReverbEditor();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showNordEffectsEditor()
{
    const auto type = processor.layerType(index);
    if (type != ClassicPlayerAudioProcessor::LayerType::nord
        && type != ClassicPlayerAudioProcessor::LayerType::nordSample) return;
    if (dockCallback && dockCallback({}, {}, -1, false))
    {
        std::vector<juce::Component*> all;
        for (int effect = 1; effect <= 4; ++effect) showNordEffectEditor(effect, &all);
        if (!all.empty()) all.front()->getProperties().set("dockRow", true);
        dockCallback("EFEITOS NORD", std::move(all), -1, false);
        return;
    }
    auto* dialog = new LayerEditorWindow(
        "EFEITOS NORD", "Selecione o efeito para ajustar nesta layer.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    const juce::Component::SafePointer<LayerEditorWindow> selector(dialog);
    const juce::String names[] { "TREMOLO", "DELAY", "FLANGER", "CHORUS" };
    for (int effect = 1; effect <= 4; ++effect)
    {
        auto* button = new juce::TextButton();
        button->setButtonText(names[effect - 1]);
        flatButton(*button);
        button->setSize(360, 40);
        button->onClick = [safe, selector, effect]
        {
            if (selector != nullptr)
                selector->exitModalState(0);
            juce::MessageManager::callAsync([safe, effect]
            {
                if (safe != nullptr)
                    safe->showNordEffectEditor(effect);
            });
        };
        dialog->addCustomComponent(button);
    }
    dialog->setSize(480, 340);
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    if (dockSubAlert(dockCallback, dialog, "EFEITOS NORD")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create([](int) {}), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showNordEffectEditor(int effect, std::vector<juce::Component*>* collect)
{
    const auto type = processor.layerType(index);
    if ((type != ClassicPlayerAudioProcessor::LayerType::nord
         && type != ClassicPlayerAudioProcessor::LayerType::nordSample)
        || effect < 1 || effect > 4) return;
    const auto fx = processor.layerConfig(index).nordFx;
    const juce::String names[] { {}, "TREMOLO", "DELAY", "FLANGER", "CHORUS" };
    auto* dialog = new LayerEditorWindow(
        names[effect] + " NORD", effect == 2 ? "Tempo por TAP ou BPM manual." : "Ajuste o efeito desta layer.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    KnobEditorPanel* knobs = nullptr;
    switch (effect)
    {
        case 1: knobs = new KnobEditorPanel({
            { "RATE Hz", fx.tremoloRate, 0.2f, 12, 0.1f, 1 },
            { "DEPTH %", fx.tremoloMix, 0, 100, 1, 0 }
        }, 2); break;
        case 2: knobs = new KnobEditorPanel({
            { "DELAY BPM", fx.delayBpm, 40, 240, 1, 0 },
            { "FEEDBACK %", fx.delayFeedback, 0, 80, 1, 0 },
            { "MIX %", fx.delayMix, 0, 100, 1, 0 }
        }, 3); break;
        case 3: knobs = new KnobEditorPanel({
            { "RATE Hz", fx.flangerRate, 0.05f, 5, 0.05f, 2 },
            { "MIX %", fx.flangerMix, 0, 100, 1, 0 }
        }, 2); break;
        default: knobs = new KnobEditorPanel({
            { "RATE Hz", fx.chorusRate, 0.05f, 5, 0.05f, 2 },
            { "MIX %", fx.chorusMix, 0, 100, 1, 0 }
        }, 2); break;
    }
    {
        static const char* fields[5][3] = { {}, { "tremoloRate", "tremoloMix" }, { "delayBpm", "delayFeedback", "delayMix" },
                                            { "flangerRate", "flangerMix" }, { "chorusRate", "chorusMix" } };
        const int slot = (effect >= 1 && effect <= 4) ? effect : 4;
        for (int k = 0; k < 3 && fields[slot][k] != nullptr; ++k)
            knobs->setItemProperty(k, "midiKey", "pk:nfx:" + juce::String(index) + ":" + fields[slot][k]);
    }
    knobs->useDenseGrid(true);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    knobs->setOnValueChange([safe, knobs, effect]
    {
        if (safe == nullptr) return;
        auto config = safe->processor.layerConfig(safe->index);
        auto& settings = config.nordFx;
        switch (effect)
        {
            case 1: settings.tremoloRate = knobs->value(0); settings.tremoloMix = knobs->value(1); break;
            case 2:
                // The editor works in BPM, but the engine only reads BPM when the delay is tempo-synced
                // (otherwise the time comes from the 20 ms..2 s rate curve and BPM/TAP did nothing).
                // A delay that was never given a time becomes a quarter note at the BPM shown.
                if (!settings.delaySync && settings.delayRate <= 0.0f) { settings.delaySync = true; settings.delayRate = 2.0f / 12.0f; }
                settings.delayBpm = knobs->value(0); settings.delayFeedback = knobs->value(1);
                settings.delayMix = knobs->value(2); break;
            case 3: settings.flangerRate = knobs->value(0); settings.flangerMix = knobs->value(1); break;
            case 4: settings.chorusRate = knobs->value(0); settings.chorusMix = knobs->value(1); break;
        }
        safe->processor.setLayerConfig(safe->index, config);
    });
    dialog->addCustomComponent(knobs);
    if (effect == 2)
    {
        auto* tap = new juce::TextButton("TAP TEMPO");
        flatButton(*tap);
        tap->setSize(220, 34);
        auto previousTap = std::make_shared<double>(0.0);
        tap->onClick = [safe, knobs, tap, previousTap]
        {
            if (safe == nullptr) return;
            const auto now = juce::Time::getMillisecondCounterHiRes();
            const auto interval = now - *previousTap;
            *previousTap = now;
            if (interval < 250.0 || interval > 1500.0) return;
            const auto bpm = (float) juce::jlimit(40, 240, juce::roundToInt(60000.0 / interval));
            knobs->setValue(0, bpm);
            auto config = safe->processor.layerConfig(safe->index);
            if (!config.nordFx.delaySync && config.nordFx.delayRate <= 0.0f)
            { config.nordFx.delaySync = true; config.nordFx.delayRate = 2.0f / 12.0f; } // quarter note at the tapped BPM
            config.nordFx.delayBpm = bpm;
            safe->processor.setLayerConfig(safe->index, config);
            tap->setButtonText(juce::String::fromUTF8("TAP TEMPO · ") + juce::String((int) bpm) + " BPM");
        };
        dialog->addCustomComponent(tap);
    }
    dialog->setSize(560, effect == 2 ? 310 : 260);
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    if (collect != nullptr)
    {
        // One column per effect, shown side by side in the docked page.
        struct EffectColumn final : public juce::Component
        {
            EffectColumn(const juce::String& name, std::vector<juce::Component*> parts)
            {
                heading.setText(name, juce::dontSendNotification);
                heading.setFont(juce::FontOptions(12.0f, juce::Font::bold));
                heading.setJustificationType(juce::Justification::centred);
                heading.setColour(juce::Label::textColourId, juce::Colour(onAccent));
                addAndMakeVisible(heading);
                int h = 28;
                for (auto* part : parts) { owned.add(part); addAndMakeVisible(part); h += part->getHeight() + 6; }
                setSize(300, h);
            }
            void resized() override
            {
                auto area = getLocalBounds();
                heading.setBounds(area.removeFromTop(22));
                area.removeFromTop(6);
                for (auto* part : owned)
                {
                    part->setBounds(area.removeFromTop(part->getHeight()));
                    area.removeFromTop(6);
                }
            }
            juce::Label heading;
            juce::OwnedArray<juce::Component> owned;
        };
        std::vector<juce::Component*> parts;
        while (dialog->getNumCustomComponents() > 0)
        {
            parts.push_back(dialog->getCustomComponent(0));
            dialog->removeCustomComponent(0);
        }
        delete dialog;
        collect->push_back(new EffectColumn(names[effect], std::move(parts)));
        return;
    }
    if (dockSubAlert(dockCallback, dialog, "EFEITO NORD")) return;
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::mouseDown(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu())
    {
        // The strip is also a recursive mouse listener. Its own mouse event
        // can arrive through both routes; never leave two popup menus stacked.
        if (layerContextMenuOpen) return;
        // This strip listens to descendants for layer dragging. LEARN owns
        // its context menu, so the recursive listener must not open another.
        for (auto* source = event.originalComponent; source != nullptr && source != this;
             source = source->getParentComponent())
            if (dynamic_cast<MidiLearnButton*>(source) != nullptr
                || dynamic_cast<juce::Slider*>(source) != nullptr
                || dynamic_cast<LeftClickOnlyButton*>(source) != nullptr
                || source == &muteButton
                || source == &offButton // owns its MIDI Learn menu
                || source->getProperties().contains("midiParameter")
                || source->getProperties().contains("conceptParameter")
                || source->getProperties().contains("midiDedicated")) // timbre arrows and other own MIDI menus
                return;
        juce::PopupMenu menu;
        juce::PopupMenu outlineMenu;
        const auto language = activeUiLanguage.load();
        outlineMenu.addItem(10, localizedUiText(juce::String::fromUTF8("Automática"), language),
                            true, !hasCustomOutlineColour);
        const auto addOutlineOption = [&outlineMenu, language, this](int id, const char* label,
                                                                    juce::Colour colour)
        {
            outlineMenu.addColouredItem(id, localizedUiText(juce::String::fromUTF8(label), language),
                                        colour, true, hasCustomOutlineColour && outlineColour == colour);
        };
        addOutlineOption(11, "Vermelho", juce::Colour(0xffe5394b));
        addOutlineOption(12, "Laranja", juce::Colour(0xffff9138));
        addOutlineOption(13, "Amarelo", juce::Colour(0xffffd23f));
        addOutlineOption(14, "Verde", juce::Colour(0xff22c58b));
        addOutlineOption(15, "Ciano", juce::Colour(0xff18c7d9));
        addOutlineOption(16, "Azul", juce::Colour(0xff138cff));
        addOutlineOption(17, "Roxo", juce::Colour(0xff9857ff));
        addOutlineOption(18, "Rosa", juce::Colour(0xffed5aa1));
        addOutlineOption(19, "Branco", juce::Colour(0xfff3f5f7));
        addOutlineOption(20, "Cinza", juce::Colour(0xff9aa3ad));
        outlineMenu.addSeparator();
        outlineMenu.addItem(21, localizedUiText(juce::String::fromUTF8("Escolher outra cor..."), language));
        menu.addSubMenu(localizedUiText(juce::String::fromUTF8("COR DO CONTORNO"), language), outlineMenu);
        juce::PopupMenu channelMenu;
        channelMenu.addItem(30, localizedUiText("Cor da skin", language), true, !hasCustomChannelColour);
        const std::array<const char*, 10> colourNames {
            "Vermelho", "Laranja", "Amarelo", "Verde", "Ciano", "Azul", "Roxo", "Rosa", "Branco", "Cinza"
        };
        const std::array<juce::uint32, 10> colours {
            0xffe5394b, 0xffff9138, 0xffffd23f, 0xff22c58b, 0xff18c7d9,
            0xff138cff, 0xff9857ff, 0xffed5aa1, 0xfff3f5f7, 0xff9aa3ad
        };
        for (size_t i = 0; i < colours.size(); ++i)
            channelMenu.addColouredItem(31 + (int)i, localizedUiText(colourNames[i], language),
                juce::Colour(colours[i]), true, hasCustomChannelColour && channelColour == juce::Colour(colours[i]));
        channelMenu.addSeparator();
        channelMenu.addItem(41, localizedUiText(juce::String::fromUTF8("Escolher outra cor..."), language));
        menu.addSubMenu(localizedUiText("COR DO CANAL", language), channelMenu);
        menu.addSeparator();
        menu.addItem(1, localizedUiText("Excluir layer", language));
        const juce::Component::SafePointer<LayerStrip> safe(this);
        layerContextMenuOpen = true;
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                           [safe](int result)
        {
            if (safe == nullptr) return;
            safe->layerContextMenuOpen = false;
            if (result == 0) return;

            const auto changeChannel = result >= 30 && result <= 41;
            const auto action = changeChannel ? result - 20 : result;
            const auto setColourFromMenu = [safe, changeChannel](juce::Colour colour)
            {
                if (safe != nullptr)
                {
                    if (changeChannel) safe->setChannelColour(colour);
                    else safe->setOutlineColour(colour);
                }
            };
            switch (action)
            {
                case 10:
                    if (changeChannel) safe->setChannelColour(juce::Colour(panel), true);
                    else safe->setOutlineColour(layerAccentColour(safe->index), true);
                    return;
                case 11: setColourFromMenu(juce::Colour(0xffe5394b)); return;
                case 12: setColourFromMenu(juce::Colour(0xffff9138)); return;
                case 13: setColourFromMenu(juce::Colour(0xffffd23f)); return;
                case 14: setColourFromMenu(juce::Colour(0xff22c58b)); return;
                case 15: setColourFromMenu(juce::Colour(0xff18c7d9)); return;
                case 16: setColourFromMenu(juce::Colour(0xff138cff)); return;
                case 17: setColourFromMenu(juce::Colour(0xff9857ff)); return;
                case 18: setColourFromMenu(juce::Colour(0xffed5aa1)); return;
                case 19: setColourFromMenu(juce::Colour(0xfff3f5f7)); return;
                case 20: setColourFromMenu(juce::Colour(0xff9aa3ad)); return;
                case 21:
                {
                    auto picker = std::make_unique<ColourPicker>(
                        changeChannel ? safe->channelColour : safe->outlineColour,
                        [safe, changeChannel](juce::Colour colour)
                        {
                            if (safe != nullptr)
                            {
                                if (changeChannel) safe->setChannelColour(colour, false, false);
                                else safe->setOutlineColour(colour, false, false);
                            }
                        },
                        [setColourFromMenu](juce::Colour colour)
                        {
                            setColourFromMenu(colour);
                        });
                    juce::CallOutBox::launchAsynchronously(std::move(picker), safe->getScreenBounds(), nullptr);
                    return;
                }
                case 1: break;
                default: return;
            }

            // A hosted instrument editor must close before its layer is
            // released, just as it did with the old X button.
            juce::PopupMenu::dismissAllActiveMenus();
            juce::MessageManager::callAsync([safe]
            {
                if (safe == nullptr) return;
                safe->externalEditorWindow.reset();
                if (safe->removeLayerCallback) safe->removeLayerCallback();
            });
        });
        draggingLayerTitle = false;
        return;
    }

    if (event.mods.isLeftButtonDown()
        && categoryArtworkBounds.contains(event.getEventRelativeTo(this).position.toInt()))
    {
        showQuickPresetMenu();
        return;
    }
    draggingLayerTitle = event.originalComponent == &layerTitle && event.mods.isLeftButtonDown();
    if (draggingLayerTitle)
        layerDragger.startDraggingComponent(this, event.getEventRelativeTo(this));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showQuickPresetMenu()
{
    if (quickPresetMenuOpen) return;
    const auto type = processor.layerType(index);
    const auto sourcePath = (type == ClassicPlayerAudioProcessor::LayerType::sf2
        || type == ClassicPlayerAudioProcessor::LayerType::nord
        || type == ClassicPlayerAudioProcessor::LayerType::nordSample) ? processor.soundFontPath(index)
        : type == ClassicPlayerAudioProcessor::LayerType::dx7 ? processor.dx7Path(index) : juce::String{};
    if (type == ClassicPlayerAudioProcessor::LayerType::vst)
    {
        openExternalInstrumentEditor();
        return;
    }
    juce::PopupMenu menu;
    juce::Array<juce::File> banks;
    std::vector<Sf2Engine::Preset> sf2Presets;
    const auto selectedCategory = selectedCategoryId(categoryBox);
    if (type == ClassicPlayerAudioProcessor::LayerType::sf2)
    {
        menu.addSectionHeader(categoryBox.getText());
        sf2Presets = processor.layerPresets(index);
        for (int i = 0; i < (int) sf2Presets.size(); ++i)
            menu.addItem(i + 1, sf2Presets[(size_t) i].name, true,
                sf2Presets[(size_t) i].bank == processor.layerPresetBank(index)
                && sf2Presets[(size_t) i].program == processor.layerPresetProgram(index));
        banks = processor.librarySoundFonts(selectedCategory);
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::nord)
    {
        menu.addSectionHeader(categoryBox.getText());
        banks = processor.libraryNordPianos(selectedCategory);
        for (int i = 0; i < banks.size(); ++i)
            menu.addItem(i + 1, banks.getReference(i).getFileNameWithoutExtension(), true,
                         banks.getReference(i).getFullPathName() == sourcePath);
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        banks = processor.libraryNordSamples();
        for (int i = 0; i < banks.size(); ++i)
            menu.addItem(i + 1, banks.getReference(i).getFileNameWithoutExtension(), true,
                         banks.getReference(i).getFullPathName() == sourcePath);
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::dx7)
    {
        for (int i = 0; i < processor.dx7PatchCount(index); ++i)
            menu.addItem(i + 1, processor.dx7PatchName(index, i), true, i == processor.dx7SelectedPatch(index));
        banks = processor.libraryDx7Banks();
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::hammond)
    {
        const auto names = HammondEngine::presetNames();
        for (int i = HammondEngine::firstListedPreset; i < names.size(); ++i)
            menu.addItem(i + 1, names[i], true, i == processor.hammondConfig(index).preset);
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::analog)
    {
        for (int i = 0; i < (int) AnalogBrowserPresets::bank.size(); ++i)
            menu.addItem(i + 1, AnalogBrowserPresets::bank[(size_t) i].name);
    }
    if (!banks.isEmpty() && type != ClassicPlayerAudioProcessor::LayerType::nord
        && type != ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        juce::PopupMenu bankMenu;
        for (int i = 0; i < banks.size(); ++i)
            bankMenu.addItem(100000 + i, banks[i].getFileNameWithoutExtension());
        menu.addSeparator();
        menu.addSubMenu(localizedUiText(type == ClassicPlayerAudioProcessor::LayerType::sf2
            ? "SF2 LIBRARY" : "DX7", activeUiLanguage.load()), bankMenu);
    }
    if (menu.getNumItems() == 0)
        menu.addItem(999999, localizedUiText("CATEGORIA VAZIA", activeUiLanguage.load()), false);
    quickPresetMenuOpen = true;
    const juce::Component::SafePointer<LayerStrip> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(
        localAreaToGlobal(categoryArtworkBounds)),
        [safe, type, sourcePath, selectedCategory, banks, sf2Presets](int selected)
    {
        if (safe == nullptr) return;
        safe->quickPresetMenuOpen = false;
        // Some native menu backends keep the popup visible after invoking an
        // item callback. Explicitly dismiss the whole menu stack so choosing
        // a timbre is a one-click action for SF2, DX7, Hammond and Moog.
        juce::PopupMenu::dismissAllActiveMenus();
        if (selected == 0 || safe->processor.layerType(safe->index) != type) return;
        auto& p = safe->processor;
        const int layer = safe->index;
        if (type == ClassicPlayerAudioProcessor::LayerType::nord)
        {
            const int piano = selected - 1;
            if (p.soundFontPath(layer) != sourcePath
                || !juce::isPositiveAndBelow(piano, banks.size())) return;
            const auto result = p.loadNordPiano(layer, banks.getReference(piano), selectedCategory);
            safe->refresh();
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Falha ao carregar piano Nord", result.getErrorMessage());
            return;
        }
        if (type == ClassicPlayerAudioProcessor::LayerType::nordSample)
        {
            const int sample = selected - 1;
            if (p.soundFontPath(layer) != sourcePath
                || !juce::isPositiveAndBelow(sample, banks.size())) return;
            const auto result = p.loadNordSample(layer, banks.getReference(sample));
            safe->refresh();
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Falha ao carregar NSMP", result.getErrorMessage());
            return;
        }
        if (selected >= 100000 && juce::isPositiveAndBelow(selected - 100000, banks.size()))
        {
            const auto result = type == ClassicPlayerAudioProcessor::LayerType::sf2
                ? p.loadSoundFont(layer, banks[selected - 100000]) : p.loadDx7(layer, banks[selected - 100000]);
            safe->refresh();
            // Selecting a bank changes the layer source. Leave the selector
            // dismissed; the user can reopen it from the artwork to browse
            // presets in the newly loaded bank.
            if (result.failed()) juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                localizedUiText(type == ClassicPlayerAudioProcessor::LayerType::sf2
                    ? "Falha ao carregar SF2" : "Falha ao carregar DX7", activeUiLanguage.load()), result.getErrorMessage());
            return;
        }
        const int preset = selected - 1;
        if ((type == ClassicPlayerAudioProcessor::LayerType::sf2 && p.soundFontPath(layer) != sourcePath)
            || (type == ClassicPlayerAudioProcessor::LayerType::dx7 && p.dx7Path(layer) != sourcePath)) return;
        if (type == ClassicPlayerAudioProcessor::LayerType::sf2
            && juce::isPositiveAndBelow(preset, (int) sf2Presets.size()))
            p.selectLayerPreset(layer, sf2Presets[(size_t) preset].bank, sf2Presets[(size_t) preset].program);
        else if (type == ClassicPlayerAudioProcessor::LayerType::dx7)
            p.selectDx7Patch(layer, preset);
        else if (type == ClassicPlayerAudioProcessor::LayerType::hammond)
        {
            p.setLayerReleaseControl(layer, 0.0f);
            const auto previous = p.hammondConfig(layer);
            auto config = HammondEngine::preset(preset);
            config.routing = previous.routing; config.routing.release = 0.0f; config.cc = previous.cc;
            config.channel = previous.channel; config.level = previous.level;
            p.setHammondConfig(layer, config);
        }
        else if (type == ClassicPlayerAudioProcessor::LayerType::analog
            && juce::isPositiveAndBelow(preset, (int) AnalogBrowserPresets::bank.size()))
        {
            p.setLayerReleaseControl(layer, 0.0f);
            p.resetAnalogSynthVoices(layer);
            p.setAnalogSynthConfig(layer, AnalogBrowserPresets::config((size_t) preset, p.layerConfig(layer)));
        }
        safe->refresh();
    });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::setOutlineColour(juce::Colour colour,
                                                                      bool useAutomatic,
                                                                      bool savePreference)
{
    hasCustomOutlineColour = !useAutomatic;
    outlineColour = useAutomatic ? layerAccentColour(index) : colour.withAlpha(1.0f);
    if (savePreference)
        processor.parameters.state.setProperty(layerOutlinePreferenceKey(index),
            useAutomatic ? juce::String{} : outlineColour.toString(), nullptr);
    repaint();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::setChannelColour(juce::Colour colour,
                                                                     bool useSkin, bool savePreference)
{
    hasCustomChannelColour = !useSkin;
    channelColour = colour.withAlpha(1.0f);
    if (savePreference)
        processor.parameters.state.setProperty("layerChannelColour" + juce::String(index + 1),
            useSkin ? juce::String{} : channelColour.toString(), nullptr);
    repaint();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::mouseMove(const juce::MouseEvent& event)
{
    setMouseCursor(categoryArtworkBounds.contains(event.getEventRelativeTo(this).position.toInt())
        ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::mouseExit(const juce::MouseEvent&)
{
    setMouseCursor(juce::MouseCursor::NormalCursor);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::mouseDrag(const juce::MouseEvent& event)
{
    if (draggingLayerTitle)
        layerDragger.dragComponent(this, event.getEventRelativeTo(this), nullptr);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::mouseUp(const juce::MouseEvent& event)
{
    const bool clickToOpen = !event.mods.isPopupMenu()
        && !event.mouseWasDraggedSinceMouseDown()
        && (event.originalComponent == this || event.originalComponent == &sourceSummary
            || event.originalComponent == &layerTitle)
        && !categoryArtworkBounds.contains(event.getEventRelativeTo(this).position.toInt());
    if (draggingLayerTitle)
    {
        draggingLayerTitle = false;
        if (event.mouseWasDraggedSinceMouseDown() && reorderCallback)
            reorderCallback(index, event.getScreenPosition());
        else
            if (auto* parent = getParentComponent()) parent->resized();
    }
    if (clickToOpen && !openClickPending)
    {
        // The strip also listens to its descendants, so one click can reach mouseUp twice;
        // opening twice would toggle the inspector straight back closed.
        openClickPending = true;
        const juce::Component::SafePointer<LayerStrip> safe(this);
        juce::MessageManager::callAsync([safe]
        {
            if (safe == nullptr) return;
            safe->openClickPending = false;
            safe->editButton.triggerClick();
        });
    }
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    const auto accent = outlineColour;
    const auto drumLayer = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::drumPads || processor.layerType(index)==ClassicPlayerAudioProcessor::LayerType::continuousPads;
    const auto paintPanel = [&g, bounds, this, accent]
    {
        const auto fill = hasCustomChannelColour
            ? channelColour.interpolatedWith(juce::Colour(text).getBrightness() > 0.5f
                                                ? juce::Colours::black : juce::Colours::white, 0.55f)
            : juce::Colour(panel);
        if (flatUi)
        {
            // Concept D: flat card, 1 px outline, thin header rule.
            g.setColour(fill);
            g.fillRoundedRectangle(bounds, 6.0f);
            g.setColour(selected ? juce::Colour(yellow) : juce::Colour(paletteLine));
            g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, selected ? 2.0f : 1.0f);
            g.setColour(accent.withAlpha(0.9f));
            g.fillRect(juce::Rectangle<float>(bounds.getX() + 1.0f, bounds.getY() + 6.0f, 3.0f, 20.0f));
            g.setColour(juce::Colour(paletteLine));
            g.drawHorizontalLine(31, bounds.getX() + 10.0f, bounds.getRight() - 10.0f);
            return;
        }
        g.setGradientFill(juce::ColourGradient(fill.brighter(0.07f), bounds.getX(), bounds.getY(),
                                               fill.darker(0.22f), bounds.getX(), bounds.getBottom(), false));
        g.fillRoundedRectangle(bounds, 10.0f);
        if (!flatUi && !hasCustomChannelColour && (activeUiPalette == 5 || activeUiPalette == 6))
        {
            const juce::Graphics::ScopedSaveState state(g);
            juce::Path clip; clip.addRoundedRectangle(bounds.reduced(1.0f), 7.0f);
            g.reduceClipRegion(clip);
            paintBrushedSteel(g, bounds);
        }
        g.setColour(juce::Colour(0xff070b10));
        g.drawRoundedRectangle(bounds.reduced(2.5f), 7.0f, 5.0f);
        g.setColour(accent.withAlpha(0.16f));
        g.drawRoundedRectangle(bounds.reduced(5.0f), 8.0f, 5.0f);
        g.setColour(accent);
        g.drawRoundedRectangle(bounds.reduced(2.5f), 8.0f, 2.0f);
        g.setColour(accent.withAlpha(0.35f));
        g.drawHorizontalLine(31, bounds.getX() + 10.0f, bounds.getRight() - 10.0f);
        if (selected)
        {
            g.setColour(juce::Colour(yellow));
            g.drawRoundedRectangle(bounds.reduced(1.5f), 9.0f, 2.0f);
        }
    };
    if (drumLayer)
    {
        paintPanel();
        return;
    }
    paintPanel();
    const auto type = processor.layerType(index);
    auto category = type == ClassicPlayerAudioProcessor::LayerType::sf2 ? selectedCategoryId(categoryBox)
                  : type == ClassicPlayerAudioProcessor::LayerType::nord ? "Nord"
                  : type == ClassicPlayerAudioProcessor::LayerType::nordSample ? "Nord"
                  : type == ClassicPlayerAudioProcessor::LayerType::dx7 ? "DX7"
                  : type == ClassicPlayerAudioProcessor::LayerType::electricPiano ? "Classic Rhodes" : type == ClassicPlayerAudioProcessor::LayerType::hammond ? "Hammond"
                  : type == ClassicPlayerAudioProcessor::LayerType::analog ? "Moog Analog"
                  : type == ClassicPlayerAudioProcessor::LayerType::vst ? "Synth"
                  : "Efeitos";
    drawCategoryArtwork(g, categoryArtworkBounds, category, accent);
    if (!engineTagBounds.isEmpty())
    {
        const char* tag = "";
        switch (type)
        {
            case ClassicPlayerAudioProcessor::LayerType::sf2: tag = "SF2"; break;
            case ClassicPlayerAudioProcessor::LayerType::nord: tag = "NPNO"; break;
            case ClassicPlayerAudioProcessor::LayerType::nordSample: tag = "NSMP"; break;
            case ClassicPlayerAudioProcessor::LayerType::dx7: tag = "DX7"; break;
            case ClassicPlayerAudioProcessor::LayerType::electricPiano: tag = "Classic Rhodes"; break;
            case ClassicPlayerAudioProcessor::LayerType::hammond: tag = "HAMMOND"; break;
            case ClassicPlayerAudioProcessor::LayerType::analog: tag = "MOOG"; break;
            case ClassicPlayerAudioProcessor::LayerType::nordOrgan: tag = "NORD ORGAN"; break;
            case ClassicPlayerAudioProcessor::LayerType::vst: tag = "VST"; break;
            default: break;
        }
        g.setColour(accent);
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.drawText(tag, engineTagBounds, juce::Justification::centredLeft);
    }
    g.setColour(juce::Colour(mutedText));
    g.setFont(9.0f);
    const auto scaleX = gain.getRight() - 22;
    const auto scaleTop = gain.getY() + 8;
    const auto scaleHeight = juce::jmax(80, gain.getHeight() - 42);
    static const std::array<std::pair<float, const char*>, 8> marks {{
        { 0.0f, "-inf" }, { 0.18f, "-40" }, { 0.36f, "-20" }, { 0.52f, "-10" },
        { 0.65f, "-5" }, { 0.77f, "0" }, { 0.88f, "+3" }, { 1.0f, "+6" }
    }};
    for (size_t markIndex = 0; markIndex < marks.size(); ++markIndex)
    {
        const auto [amount, label] = marks[markIndex];
        const auto y = scaleTop + static_cast<int>((1.0f - amount) * static_cast<float>(scaleHeight));
        g.setColour(juce::Colour(markIndex == 5 ? text : mutedText));
        g.drawHorizontalLine(y, static_cast<float>(scaleX - 5), static_cast<float>(scaleX + 2));
        g.drawText(label, scaleX + 4, y - 7, 27, 14, juce::Justification::left);
    }

    g.setColour(juce::Colour(paletteLine));
    g.drawHorizontalLine(routingLabel.getY() - 4, 108.0f, static_cast<float>(getWidth() - 12));
    g.drawHorizontalLine(lowNote.getY() - 9, 108.0f, static_cast<float>(getWidth() - 12));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::resized()
{
    auto area = getLocalBounds().reduced(9);
    auto top = area.removeFromTop(25);
    layerTitle.setBounds(top.removeFromLeft(juce::jmin(68, juce::jmax(54, top.getWidth() - 54))));
    muteButton.setBounds(top.removeFromLeft(27).reduced(1));
    soloButton.setBounds(top.removeFromLeft(27).reduced(1));
    // Click the strip to open the inspector; RESET lives in the inspector header.
    editButton.setVisible(false);
    resetButton.setVisible(false);
    const auto type = processor.layerType(index);
    const bool isPadLayer = type == ClassicPlayerAudioProcessor::LayerType::drumPads
                         || type == ClassicPlayerAudioProcessor::LayerType::continuousPads;
    engineTagBounds = {};
    // Pad layers have no engine tag row: the switch sits at the right end of the title row.
    offButton.setVisible(!isPadLayer || top.getWidth() >= 60);
    if (isPadLayer)
        offButton.setBounds(top.removeFromRight(56).reduced(0, 1));
    else
    {
        auto tagRow = area.removeFromTop(22);
        offButton.setBounds(tagRow.removeFromRight(56));
        engineTagBounds = tagRow.reduced(2, 0);
    }
    area.removeFromTop(5);
    if (isPadLayer)
        categoryArtworkBounds = {};
    else
    {
        categoryArtworkBounds = area.removeFromTop(60).reduced(1, 0);
        area.removeFromTop(5);
    }
    auto navigation=area.removeFromTop(20);
    previousTimbre.setBounds(navigation.removeFromLeft(navigation.getWidth()/2).reduced(1,0));
    nextTimbre.setBounds(navigation.reduced(1,0));
    layerPan.setBounds(area.removeFromTop(42).withSizeKeepingCentre(juce::jmin(92, area.getWidth()), 42));
    layerOutput.setBounds(area.removeFromTop(22));
    outputStatus.setBounds(area.removeFromTop(26));
    auto summaryRow = area.removeFromTop(32);
    sourceSummary.setBounds(summaryRow.reduced(2, 0));
    area.removeFromTop(4);
    modulationButton.setVisible(false);
    if (isPadLayer)
    {
        gain.setSliderStyle(juce::Slider::LinearVertical);
        gain.setTextBoxStyle(juce::Slider::TextBoxBelow,false,58,18);
        gain.setTooltip("Volume da layer de drum pads");
        auto faderArea = area.removeFromRight(100).reduced(8, 4);
        volumeLearn.setBounds(faderArea.removeFromBottom(24).withWidth(juce::jmin(86, faderArea.getWidth())));
        faderArea.removeFromBottom(6);
        meter.setBounds(faderArea.removeFromLeft(18).reduced(1, 2));
        const auto faderWidth = juce::jmin(82, juce::jmax(54, faderArea.getWidth() / 2));
        gain.setBounds(faderArea.removeFromLeft(faderWidth).reduced(4, 2));
        drumPadPanel.setBounds(area);
        return;
    }
    gain.setSliderStyle(juce::Slider::LinearVertical);
    gain.setTextBoxStyle(juce::Slider::TextBoxBelow,false,58,18);
    if (! expanded)
    {
        auto faderArea = area.reduced(8, 4);
        volumeLearn.setBounds(faderArea.removeFromBottom(24).withWidth(juce::jmin(86, faderArea.getWidth())));
        faderArea.removeFromBottom(6);
        meter.setBounds(faderArea.removeFromLeft(18).reduced(1, 2));
        const auto faderWidth = juce::jmin(82, juce::jmax(54, faderArea.getWidth() / 2));
        gain.setBounds(faderArea.removeFromLeft(faderWidth).reduced(4, 2));
        return;
    }
    if (type == ClassicPlayerAudioProcessor::LayerType::sf2)
    {
        loadButton.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        categoryBox.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        auto libraryRow = area.removeFromTop(28);
        deleteLibraryButton.setBounds(libraryRow.removeFromRight(76).reduced(1, 0));
        libraryBox.setBounds(libraryRow);
        area.removeFromTop(4);
        fileLabel.setBounds(area.removeFromTop(27));
        area.removeFromTop(4);
        presetBox.setBounds(area.removeFromTop(28));
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        loadButton.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        categoryBox.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        auto libraryRow = area.removeFromTop(28);
        deleteLibraryButton.setBounds(libraryRow.removeFromRight(76).reduced(1, 0));
        libraryBox.setBounds(libraryRow);
        area.removeFromTop(4);
        fileLabel.setBounds(area.removeFromTop(27));
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::nord)
    {
        loadButton.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        categoryBox.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        auto libraryRow = area.removeFromTop(28);
        deleteLibraryButton.setBounds(libraryRow.removeFromRight(76).reduced(1, 0));
        libraryBox.setBounds(libraryRow);
        area.removeFromTop(4);
        fileLabel.setBounds(area.removeFromTop(27));
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::vst)
    {
        externalInstrumentBox.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        auto externalRow = area.removeFromTop(28);
        externalInstrumentButton.setBounds(externalRow.removeFromLeft(externalRow.getWidth() / 2).reduced(1, 0));
        openExternalEditorButton.setBounds(externalRow.reduced(1, 0));
        area.removeFromTop(4);
        fileLabel.setBounds(area.removeFromTop(27));
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::dx7)
    {
        dx7Button.setBounds(area.removeFromTop(28));
        area.removeFromTop(4);
        auto bankRow = area.removeFromTop(28);
        deleteDx7LibraryButton.setBounds(bankRow.removeFromRight(86).reduced(1, 0));
        dx7LibraryBox.setBounds(bankRow);
        area.removeFromTop(4);
        fileLabel.setBounds(area.removeFromTop(27));
        area.removeFromTop(4);
        dx7PatchBox.setBounds(area.removeFromTop(28));
    }
    else
    {
        dx7Button.setBounds(area.removeFromTop(30));
        area.removeFromTop(5);
        fileLabel.setBounds(area.removeFromTop(28));
    }
    area.removeFromTop(10);

    auto controls = area;
    auto faderColumn = controls.removeFromLeft(96);
    meter.setBounds(faderColumn.removeFromLeft(16).reduced(1, 7));
    volumeLearn.setBounds(faderColumn.removeFromBottom(22).reduced(1, 0));
    gain.setBounds(faderColumn.reduced(1, 0));
    controls.removeFromLeft(4);

    auto knobs = controls.removeFromTop(126);
    const auto knobCount = type == ClassicPlayerAudioProcessor::LayerType::dx7 ? 7 : 6;
    const auto knobWidth = knobs.getWidth() / knobCount;
    auto placeKnob = [knobWidth](juce::Rectangle<int>& row, juce::Label& label,
                                 juce::Slider& slider, juce::TextButton* learn,
                                 juce::TextButton* edit)
    {
        auto cell = row.removeFromLeft(knobWidth).reduced(2, 0);
        auto titleRow = cell.removeFromTop(16);
        if (edit != nullptr)
        {
            edit->setBounds(titleRow.removeFromRight(28).reduced(1, 0));
            label.setBounds(titleRow);
        }
        else
        {
            label.setBounds(titleRow);
        }
        if (learn != nullptr) learn->setBounds(cell.removeFromBottom(20).reduced(1));
        slider.setBounds(cell);
    };
    placeKnob(knobs, attackLabel, attack, nullptr, nullptr);
    placeKnob(knobs, releaseLabel, release, nullptr, nullptr);
    placeKnob(knobs, cutoffLabel, cutoff, &cutoffLearn, nullptr);
    placeKnob(knobs, reverbLabel, reverb, &reverbLearn, &reverbEditButton);
    placeKnob(knobs, compressorLabel, compressor, &compressorLearn, &compressorEditButton);
    if (type == ClassicPlayerAudioProcessor::LayerType::dx7)
        placeKnob(knobs, chorusLabel, chorus, nullptr, &chorusEditButton);
    else
    {
        chorus.setVisible(false);
        chorusEditButton.setVisible(false);
        chorusLabel.setVisible(false);
    }

    controls.removeFromTop(5);
    auto routingRow = controls.removeFromTop(22);
    resetMidiLearnButton.setBounds(routingRow.removeFromRight(76).reduced(1, 1));
    muteLearn.setBounds(routingRow.removeFromRight(74).reduced(1, 1));
    routingLabel.setBounds(routingRow);
    controls.removeFromTop(6);
    auto row = controls.removeFromTop(31);
    mode.setBounds(row.removeFromLeft(row.getWidth() / 2).reduced(2, 1));
    sustain.setBounds(row.reduced(2, 1));
    controls.removeFromTop(7);
    midiDevice.setBounds(controls.removeFromTop(31).reduced(2, 1));
    controls.removeFromTop(7);
    row = controls.removeFromTop(31);
    midiChannel.setBounds(row.removeFromLeft(row.getWidth() / 2).reduced(2, 1));
    octave.setBounds(row.reduced(2, 1));
    controls.removeFromTop(18);
    row = controls.removeFromTop(31);
    lowNote.setBounds(row.removeFromLeft(row.getWidth() / 2).reduced(2, 1));
    highNote.setBounds(row.reduced(2, 1));
    controls.removeFromTop(7);
    velocityCurve.setBounds(controls.removeFromTop(31).reduced(2, 1));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::chooseSoundFont()
{
    const auto isNord = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
    const auto isNordSample = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample;
    const auto title = isNordSample ? "Escolha uma amostra Nord NSMP (.nsmp, .nsmp3, .nsmp4, .cks)"
                     : isNord ? "Escolha um piano (.npno, .ckp)" : "Escolha um SoundFont (.sf2)";
    const auto filter = isNordSample ? "*.nsmp;*.NSMP;*.nsmp3;*.NSMP3;*.nsmp4;*.NSMP4;*.cks;*.CKS"
                      : isNord ? "*.npno;*.NPNO;*.ckp;*.CKP" : "*.sf2;*.SF2";
    fileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText(title, activeUiLanguage.load()), juce::File{}, filter);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode |
                             juce::FileBrowserComponent::canSelectFiles,
        [this, isNord, isNordSample](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            const auto file = androidChooserInput(chooser);
   #else
            const auto file = chooser.getResult();
   #endif
            if (file == juce::File{}) return;
            externalEditorWindow.reset();
            loadButton.setEnabled(false);
            fileLabel.setText(localizedUiText("Carregando...", activeUiLanguage.load()), juce::dontSendNotification);
            juce::File importedFile;
            auto result = juce::Result::ok();
            if (isNordSample)
            {
                result = processor.importNordSample(file, selectedNordSampleCategoryId(categoryBox), importedFile);
                if (result.wasOk()) result = processor.loadNordSample(index, importedFile);
            }
            else if (isNord)
            {
                result = processor.importNordPiano(file, selectedCategoryId(categoryBox), importedFile);
                if (result.wasOk())
                    result = processor.loadNordPiano(index, importedFile, selectedCategoryId(categoryBox));
            }
            else
            {
                result = processor.importSoundFont(file, selectedCategoryId(categoryBox), importedFile);
                if (result.wasOk())
                    result = processor.loadSoundFont(index, importedFile, selectedCategoryId(categoryBox));
            }
            loadButton.setEnabled(true);
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    isNordSample ? "Falha ao importar Nord NSMP" : isNord ? "Falha ao importar piano Nord" : "Falha ao importar SF2",
                    result.getErrorMessage());
            refresh();
        });
}

namespace
{
class HostedInstrumentEditorWindow final : public juce::DocumentWindow
{
public:
    HostedInstrumentEditorWindow(const juce::String& title, juce::AudioProcessorEditor* editor)
        : DocumentWindow(title, juce::Colour(0xff111820), DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(editor, true);
        centreWithSize(juce::jmax(420, getWidth()), juce::jmax(300, getHeight()));
        setVisible(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::chooseExternalInstrument()
{
    if (!processor.supportsExternalInstruments())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Instrumento externo",
                                               juce::String::fromUTF8("O carregamento de VST/AU está disponível apenas no aplicativo standalone."));
        return;
    }

   #if JUCE_MAC
    const auto filters = "*.vst3;*.component";
   #else
    const auto filters = "*.vst3";
   #endif
    fileChooser = std::make_unique<juce::FileChooser>(localizedUiText("Escolha um instrumento virtual", activeUiLanguage.load()),
                                                      juce::File{}, filters);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                             | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            const auto file = androidChooserInput(chooser);
   #else
            const auto file = chooser.getResult();
   #endif
            if (file == juce::File{}) return;
            externalEditorWindow.reset();
            externalInstrumentButton.setEnabled(false);
            fileLabel.setText(localizedUiText("Carregando instrumento...", activeUiLanguage.load()), juce::dontSendNotification);
            const auto result = processor.loadExternalInstrument(index, file);
            externalInstrumentButton.setEnabled(true);
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Falha ao carregar instrumento", result.getErrorMessage());
            refresh();
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::chooseDx7()
{
    fileChooser = std::make_unique<juce::FileChooser>(localizedUiText("Escolha um arquivo DX7 SysEx", activeUiLanguage.load()),
                                                      juce::File{}, "*.syx;*.SYX");
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                             | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            const auto file = androidChooserInput(chooser);
   #else
            const auto file = chooser.getResult();
   #endif
            if (file == juce::File{}) return;
            dx7Button.setEnabled(false);
            fileLabel.setText(localizedUiText("Importando DX7...", activeUiLanguage.load()), juce::dontSendNotification);
            juce::File importedFile;
            auto result = processor.importDx7Bank(file, importedFile);
            if (result.wasOk()) result = processor.loadDx7(index, importedFile);
            dx7Button.setEnabled(true);
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Falha ao carregar DX7", result.getErrorMessage());
            refresh();
        });
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::updateSourceTypeVisibility()
{
    const auto type = processor.layerType(index);
    const auto isSf2 = type == ClassicPlayerAudioProcessor::LayerType::sf2;
    const auto isNord = type == ClassicPlayerAudioProcessor::LayerType::nord;
    const auto isNordSample = type == ClassicPlayerAudioProcessor::LayerType::nordSample;
    const auto isVst = type == ClassicPlayerAudioProcessor::LayerType::vst;
    const auto isDx7 = type == ClassicPlayerAudioProcessor::LayerType::dx7;
    const auto isAnalog = type == ClassicPlayerAudioProcessor::LayerType::analog;
    const auto isElectricPiano = type == ClassicPlayerAudioProcessor::LayerType::electricPiano;
    const auto isHammond = type == ClassicPlayerAudioProcessor::LayerType::hammond;
    const auto isNordOrgan = type == ClassicPlayerAudioProcessor::LayerType::nordOrgan;
    const auto isDrumPads = type == ClassicPlayerAudioProcessor::LayerType::drumPads || type == ClassicPlayerAudioProcessor::LayerType::continuousPads;
    const auto layerConfig = processor.layerConfig(index);
    const auto optionsKind = isNordSample ? 1 : 0;
    if (categoryOptionsKind != optionsKind)
    {
        const auto previousCategory = categoryBox.getText();
        const auto categories = isNordSample
            ? ClassicPlayerAudioProcessor::nordSampleCategories()
            : ClassicPlayerAudioProcessor::soundFontCategories();
        categoryBox.clear(juce::dontSendNotification);
        for (const auto& category : categories)
            categoryBox.addItem(category, categoryBox.getNumItems() + 1);
        auto selectedCategory = categories.indexOf(previousCategory);
        if (selectedCategory < 0)
            selectedCategory = isNordSample ? categories.indexOf("Outros") : 0;
        categoryBox.setSelectedId(selectedCategory + 1, juce::dontSendNotification);
        categoryOptionsKind = optionsKind;
    }
    velocityCurve.setItemEnabled(4, isNord && layerConfig.velocityCalibrationEnabled);
    // Drum samples are edited in their dedicated window. The mixer strip
    // mirrors the other layers: vertical fader, meter and volume CC Learn.
    drumPadPanel.setVisible(isDrumPads);
    drumPadPanel.setControlsVisible(false);

    // Restore the shared layer controls on every non-drum refresh. Without
    // this explicit reset, switching from Drum Pads left the meter, knobs and
    // routing controls hidden in the next SF2/DX7/Analog layer.
    const std::initializer_list<juce::Component*> sharedControls {
        &fileLabel, &gain, &attack, &release, &cutoff, &reverb, &compressor, &mode, &sustain,
        &midiChannel, &octave, &lowNote, &highNote, &velocityCurve, &midiDevice,
        &volumeLearn, &resetMidiLearnButton, &muteLearn, &cutoffLearn, &reverbLearn,
        &compressorLearn, &reverbEditButton, &compressorEditButton, &meter,
        &chorus, &chorusEditButton, &attackLabel, &releaseLabel, &cutoffLabel, &reverbLabel, &compressorLabel,
        &chorusLabel, &routingLabel,
        &modulationButton
    };
    for (auto* control : sharedControls)
        control->setVisible(!isDrumPads);

    loadButton.setButtonText(isNordSample ? "IMPORTAR NSMP" : isNord ? "IMPORTAR NPNO" : "IMPORTAR SF2");
    loadButton.setTooltip(isNordSample ? "Importar uma amostra Nord NSMP (.nsmp, .nsmp3, .nsmp4, .cks)"
                       : isNord ? "Importar um piano (.npno, .ckp)" : "Importar um SoundFont (.sf2)");
    loadButton.setVisible(isSf2 || isNord || isNordSample);
    categoryBox.setVisible(isSf2 || isNord || isNordSample);
    libraryBox.setVisible(isSf2 || isNord || isNordSample);
    deleteLibraryButton.setVisible(isSf2 || isNord || isNordSample);
    deleteLibraryButton.setButtonText(isNordSample ? "EXCLUIR NSMP" : isNord ? "EXCLUIR NPNO" : "EXCLUIR SF2");
    presetBox.setVisible(isSf2);
    externalInstrumentBox.setVisible(isVst && processor.supportsExternalInstruments());
    externalInstrumentButton.setVisible(isVst && processor.supportsExternalInstruments());
    openExternalEditorButton.setVisible(isVst && processor.supportsExternalInstruments());
    dx7Button.setVisible(isDx7 || isAnalog || isHammond || isNordOrgan || isElectricPiano);
    if (isNordOrgan) dx7Button.setButtonText("ABRIR NORD ORGAN");
    else if (isElectricPiano) dx7Button.setButtonText("ABRIR CLASSIC RHODES");
    else if (isHammond) dx7Button.setButtonText("ABRIR HAMMOND");
    else if (isAnalog) dx7Button.setButtonText("EDITAR MOOG");
    else dx7Button.setButtonText("IMPORTAR DX7");
    modulationButton.setVisible(false);
    mode.setEnabled(!isHammond); velocityCurve.setEnabled(!isHammond);
    if (!isNord && layerConfig.velocityCurve == 3)
        velocityCurve.setSelectedId(1, juce::dontSendNotification);
    dx7LibraryBox.setVisible(isDx7);
    dx7PatchBox.setVisible(isDx7);
    deleteDx7LibraryButton.setVisible(isDx7);
    editButton.setVisible(true);
    chorus.setVisible(isDx7 && expanded);
    chorusEditButton.setVisible(isDx7 && expanded);
    chorusLabel.setVisible(isDx7 && expanded);
    sourceSummary.setText(fileLabel.getText().isNotEmpty()
                              ? fileLabel.getText()
                              : (isSf2 ? "SF2" : isNord ? "NORD PIANO" : isNordSample ? "NORD SAMPLE" : isDx7 ? "DX7" : isAnalog ? "CLASSIC KEYS ANALOG"
                                                   : isElectricPiano ? "Classic Rhodes" : isHammond ? "HAMMOND" : isNordOrgan ? "NORD ORGAN" : isVst ? "VST" : "DRUM PADS"),
                          juce::dontSendNotification);
    if (isDrumPads)
    {
        sourceSummary.setText(localizedUiText(
            type==ClassicPlayerAudioProcessor::LayerType::continuousPads ? "PAD CONTINUO" : "DRUM PADS",
            activeUiLanguage.load()), juce::dontSendNotification);
        const std::initializer_list<juce::Component*> controls {
            &loadButton, &externalInstrumentButton, &dx7Button, &deleteDx7LibraryButton,
            &openExternalEditorButton, &deleteLibraryButton, &categoryBox, &libraryBox,
            &presetBox, &externalInstrumentBox, &dx7LibraryBox, &dx7PatchBox, &fileLabel,
            &gain, &attack, &release, &cutoff, &reverb, &compressor, &mode, &sustain, &midiChannel,
            &octave, &lowNote, &highNote, &velocityCurve, &midiDevice,
            &volumeLearn, &resetMidiLearnButton, &muteLearn, &cutoffLearn, &reverbLearn,
            &compressorLearn, &reverbEditButton, &compressorEditButton, &meter,
            &chorus, &chorusEditButton, &attackLabel, &releaseLabel, &cutoffLabel, &reverbLabel, &compressorLabel,
            &chorusLabel, &routingLabel
        };
        for (auto* control : controls)
            control->setVisible(false);
        gain.setVisible(true);
        meter.setVisible(true);
        volumeLearn.setVisible(false);
        sourceSummary.setVisible(true);
        resized();
        return;
    }
    if (! expanded)
    {
        const std::initializer_list<juce::Component*> detailedControls {
            &loadButton, &externalInstrumentButton, &dx7Button, &deleteDx7LibraryButton,
            &openExternalEditorButton, &deleteLibraryButton, &categoryBox, &libraryBox,
            &presetBox, &externalInstrumentBox, &dx7LibraryBox, &dx7PatchBox, &fileLabel,
            &attack, &release, &cutoff, &reverb, &compressor, &mode, &sustain, &midiChannel, &octave,
            &lowNote, &highNote, &velocityCurve, &midiDevice,
            &resetMidiLearnButton, &muteLearn, &cutoffLearn, &reverbLearn, &compressorLearn,
            &reverbEditButton, &compressorEditButton, &chorus, &chorusEditButton,
            &attackLabel, &releaseLabel, &cutoffLabel, &reverbLabel, &compressorLabel, &chorusLabel, &routingLabel
        };
        for (auto* control : detailedControls)
            control->setVisible(false);
        sourceSummary.setVisible(true);
        gain.setVisible(true);
        meter.setVisible(true);
        volumeLearn.setVisible(learnModeVisible);
        resized();
        return;
    }
    sourceSummary.setVisible(false);
    fileLabel.setVisible(true);
    if (isElectricPiano) fileLabel.setText("Classic Rhodes",juce::dontSendNotification);
    if (isHammond) fileLabel.setText(localizedUiText("HAMMOND", activeUiLanguage.load()), juce::dontSendNotification);
    if (isAnalog)
        fileLabel.setText(localizedUiText("CLASSIC KEYS ANALOG", activeUiLanguage.load()), juce::dontSendNotification);
    resized();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::closeExternalInstrumentEditor()
{
    // The plug-in owns this native editor. It must be gone before a saved
    // program can unload, replace, or restore the hosted instrument.
    externalEditorWindow.reset();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::openExternalInstrumentEditor()
{
    // Closing a hosted editor only hides its DocumentWindow. Reuse that same
    // window/editor on the next click: asking JUCE for another editor before
    // destroying the hidden window can hand out the existing editor pointer.
    if (externalEditorWindow != nullptr)
    {
        externalEditorWindow->setVisible(true);
        externalEditorWindow->toFront(true);
        return;
    }

    if (auto* editor = processor.createExternalInstrumentEditor(index))
    {
        externalEditorWindow = std::make_unique<HostedInstrumentEditorWindow>(
            processor.externalInstrumentName(index), editor);
        return;
    }

    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                           juce::String::fromUTF8("Editor indisponível"),
                                           juce::String::fromUTF8("Este instrumento virtual não possui uma janela de edição."));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::deleteSelectedSoundFont()
{
    const auto selected = libraryBox.getSelectedItemIndex();
    if (!juce::isPositiveAndBelow(selected, libraryFiles.size())) return;
    const auto file = libraryFiles.getReference(selected);
    const auto isNord = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
    const auto isNordSample = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample;
    const juce::Component::SafePointer<LayerStrip> safe(this);
    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon,
                                       isNordSample ? "Excluir amostra Nord" : isNord ? "Excluir piano Nord" : "Excluir SF2",
                                       "Excluir '" + file.getFileName() + "' da biblioteca?",
                                       "Excluir", "Cancelar", this,
                                       juce::ModalCallbackFunction::create(
                                           [safe, file, isNord, isNordSample](int answer)
                                           {
                                               if (safe == nullptr || answer == 0) return;
                                               const auto result = isNordSample
                                                   ? safe->processor.deleteLibraryNordSample(file)
                                                   : isNord ? safe->processor.deleteLibraryNordPiano(file)
                                                            : safe->processor.deleteLibrarySoundFont(file);
                                               if (result.failed())
                                                   juce::AlertWindow::showMessageBoxAsync(
                                                       juce::MessageBoxIconType::WarningIcon,
                                                       isNordSample ? "Falha ao excluir amostra Nord" : isNord ? "Falha ao excluir piano Nord" : "Falha ao excluir SF2",
                                                       result.getErrorMessage());
                                               safe->refresh();
                                           }));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::resetLayer()
{
    externalEditorWindow.reset();
    processor.unloadSoundFont(index);
    processor.unloadExternalInstrument(index);
    processor.unloadDx7(index);
    processor.setLayerType(index, ClassicPlayerAudioProcessor::LayerType::sf2);
    muted = solo = false;
    processor.setLayerMuted(index, false);
    muteButton.setToggleState(false, juce::dontSendNotification);
    soloButton.setToggleState(false, juce::dontSendNotification);
    cutoff.setValue(100.0);
    reverb.setValue(0.0);
    compressor.setValue(0.0);
    for (const auto* suffix : { "Sf2Chorus", "Sf2ChorusRate", "Sf2ChorusDepth" })
        if (auto* parameter = processor.parameters.getParameter(
                "layer" + juce::String(index + 1) + suffix))
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
    gain.setValue(80.0);
    mode.setSelectedId(1);
    sustain.setSelectedId(1);
    midiChannel.setSelectedId(1);
    octave.setSelectedId(5);
    lowNote.setSelectedId(1);
    highNote.setSelectedId(128);
    velocityCurve.setSelectedId(1);
    if (auto* parameter = processor.parameters.getParameter(
            "layer" + juce::String(index + 1) + "ModulationEnabled"))
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
    refresh();
    mixStateChanged();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::rebuildPresets()
{
    presets = processor.layerPresets(index);
    presetBox.clear(juce::dontSendNotification);
    for (int i = 0; i < (int) presets.size(); ++i)
    {
        const auto& preset = presets[(size_t) i];
        presetBox.addItem(juce::String(preset.bank) + ":" + juce::String(preset.program)
                          + "  " + preset.name, i + 1);
    }
    const auto selectedBank = processor.layerPresetBank(index);
    const auto selectedProgram = processor.layerPresetProgram(index);
    for (int i = 0; i < (int) presets.size(); ++i)
        if (presets[(size_t) i].bank == selectedBank && presets[(size_t) i].program == selectedProgram)
        {
            presetBox.setSelectedId(i + 1, juce::dontSendNotification);
            break;
        }
    presetBox.setEnabled(!presets.empty());
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::rebuildExternalInstrumentLibrary()
{
    externalInstrumentFiles = processor.availableExternalInstruments();
    externalInstrumentBox.clear(juce::dontSendNotification);
    for (int item = 0; item < externalInstrumentFiles.size(); ++item)
        externalInstrumentBox.addItem(externalInstrumentFiles.getReference(item).getFileNameWithoutExtension(), item + 1);
    externalInstrumentBox.setTextWhenNothingSelected(
        externalInstrumentFiles.isEmpty() ? "NENHUM VST ENCONTRADO" : "VST INSTALADO");
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::refreshExternalInstrumentLibrary()
{
    rebuildExternalInstrumentLibrary();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::rebuildLibrary()
{
    const auto currentPath = processor.soundFontPath(index);
    const auto isNord = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nord;
    const auto isNordSample = processor.layerType(index) == ClassicPlayerAudioProcessor::LayerType::nordSample;
    if (isNord || isNordSample) processor.setLayerLibraryCategory(index, isNordSample ? selectedNordSampleCategoryId(categoryBox) : selectedCategoryId(categoryBox));
    libraryFiles = isNordSample ? processor.libraryNordSamples(selectedNordSampleCategoryId(categoryBox))
                 : isNord ? processor.libraryNordPianos(selectedCategoryId(categoryBox))
                          : processor.librarySoundFonts(selectedCategoryId(categoryBox));
    libraryBox.clear(juce::dontSendNotification);
    auto selectedId = 0;
    for (int item = 0; item < libraryFiles.size(); ++item)
    {
        const auto& file = libraryFiles.getReference(item);
        libraryBox.addItem(file.getFileNameWithoutExtension(), item + 1);
        if (file.getFullPathName() == currentPath) selectedId = item + 1;
    }
    libraryBox.setTextWhenNothingSelected(libraryFiles.isEmpty()
        ? (isNordSample ? "BIBLIOTECA NSMP VAZIA" : "CATEGORIA VAZIA")
        : isNordSample ? "ESCOLHA O NSMP" : isNord ? "ESCOLHA O NPNO" : "ESCOLHA O SF2");
    if (selectedId > 0) libraryBox.setSelectedId(selectedId, juce::dontSendNotification);
    deleteLibraryButton.setEnabled(libraryBox.getSelectedItemIndex() >= 0);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::selectCurrentCategory()
{
    const auto path = processor.soundFontPath(index);
    const auto type = processor.layerType(index);
    if (type == ClassicPlayerAudioProcessor::LayerType::nord || type == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        const auto categories = type == ClassicPlayerAudioProcessor::LayerType::nordSample
            ? ClassicPlayerAudioProcessor::nordSampleCategories() : ClassicPlayerAudioProcessor::soundFontCategories();
        const int selected = categories.indexOf(processor.layerLibraryCategory(index));
        if (selected >= 0) categoryBox.setSelectedId(selected + 1, juce::dontSendNotification);
        return;
    }
    if (path.isEmpty()) return;

    const auto isNordSample = type == ClassicPlayerAudioProcessor::LayerType::nordSample;
    const auto isNord = type == ClassicPlayerAudioProcessor::LayerType::nord;
    const auto categories = isNordSample ? ClassicPlayerAudioProcessor::nordSampleCategories()
                                         : ClassicPlayerAudioProcessor::soundFontCategories();
    const auto parentCategory = juce::File(path).getParentDirectory().getFileName();
    int selected = categories.indexOf(parentCategory);
    if (selected < 0)
    {
        for (int category = 0; category < categories.size(); ++category)
        {
            const auto files = isNordSample ? processor.libraryNordSamples(categories[category])
                              : isNord ? processor.libraryNordPianos(categories[category])
                                      : processor.librarySoundFonts(categories[category]);
            for (const auto& file : files)
                if (file.getFullPathName() == path)
                {
                    selected = category;
                    break;
                }
            if (selected >= 0) break;
        }
    }
    if (selected >= 0)
        categoryBox.setSelectedId(selected + 1, juce::dontSendNotification);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::rebuildDx7Library()
{
    const auto currentPath = processor.dx7Path(index);
    dx7LibraryFiles = processor.libraryDx7Banks();
    dx7LibraryBox.clear(juce::dontSendNotification);
    int selectedId = 0;
    for (int item = 0; item < dx7LibraryFiles.size(); ++item)
    {
        const auto& file = dx7LibraryFiles.getReference(item);
        dx7LibraryBox.addItem(file.getFileNameWithoutExtension(), item + 1);
        if (file.getFullPathName() == currentPath) selectedId = item + 1;
    }
    dx7LibraryBox.setTextWhenNothingSelected(dx7LibraryFiles.isEmpty()
        ? "BIBLIOTECA DX7 VAZIA" : "ESCOLHA O BANCO DX7");
    if (selectedId > 0) dx7LibraryBox.setSelectedId(selectedId, juce::dontSendNotification);
    deleteDx7LibraryButton.setEnabled(dx7LibraryBox.getSelectedItemIndex() >= 0);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::rebuildDx7Patches()
{
    dx7PatchBox.clear(juce::dontSendNotification);
    const auto count = processor.dx7PatchCount(index);
    for (int patch = 0; patch < count; ++patch)
        dx7PatchBox.addItem(juce::String(patch + 1) + ": " + processor.dx7PatchName(index, patch), patch + 1);
    if (count > 0)
        dx7PatchBox.setSelectedId(processor.dx7SelectedPatch(index) + 1, juce::dontSendNotification);
    dx7PatchBox.setEnabled(count > 0);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::deleteSelectedDx7Bank()
{
    const auto selected = dx7LibraryBox.getSelectedItemIndex();
    if (!juce::isPositiveAndBelow(selected, dx7LibraryFiles.size())) return;
    const auto file = dx7LibraryFiles.getReference(selected);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon,
        "Excluir DX7", "Excluir '" + file.getFileName() + "' da biblioteca?",
        "Excluir", "Cancelar", this, juce::ModalCallbackFunction::create(
        [safe, file](int answer)
        {
            if (safe == nullptr || answer == 0) return;
            const auto result = safe->processor.deleteLibraryDx7Bank(file);
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Falha ao excluir DX7", result.getErrorMessage());
            safe->refresh();
        }));
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::prepareForNewLayer()
{
    solo = false;
    soloButton.setToggleState(false, juce::dontSendNotification);
    midiDevice.setSelectedId(1, juce::dontSendNotification);
    categoryBox.setSelectedId(1, juce::dontSendNotification);
    refresh();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::refresh()
{
    const auto state = processor.parameters.state;
    if (state.hasProperty(layerOutlinePreferenceKey(index)))
    {
        const auto saved = state.getProperty(layerOutlinePreferenceKey(index)).toString();
        setOutlineColour(juce::Colour::fromString(saved), saved.isEmpty(), false);
    }
    else outlineColour = readLayerOutlinePreference(index, hasCustomOutlineColour);
    const auto channel = state.getProperty("layerChannelColour" + juce::String(index + 1)).toString();
    setChannelColour(juce::Colour::fromString(channel), channel.isEmpty(), false);
    const auto type = processor.layerType(index);
    updateSourceTypeVisibility();
    muted = processor.isLayerMuted(index);
    muteButton.setToggleState(muted, juce::dontSendNotification);
    offButton.setToggleState(processor.isLayerOff(index), juce::dontSendNotification);
    applyOffLook(processor.isLayerOff(index));
    if (type == ClassicPlayerAudioProcessor::LayerType::drumPads || type == ClassicPlayerAudioProcessor::LayerType::continuousPads)
    {
        updateSourceTypeVisibility();
        drumPadPanel.refresh();
        // Drum-pad layers do not use a SoundFont.  Keep the source label
        // explicit so the mixer never presents them as an empty SF2 layer.
        fileLabel.setText(localizedUiText(
            type==ClassicPlayerAudioProcessor::LayerType::continuousPads ? "PAD CONTINUO" : "DRUM PADS",
            activeUiLanguage.load()), juce::dontSendNotification);
        fileLabel.setColour(juce::Label::backgroundColourId, juce::Colour(yellow));
        fileLabel.setColour(juce::Label::textColourId, juce::Colours::black);
        sourceSummary.setTooltip(fileLabel.getText());
        return;
    }
    const auto path = processor.soundFontPath(index);
    const auto externalName = processor.externalInstrumentName(index);
    const auto dx7Name = processor.dx7PatchName(index);
    dx7Button.setButtonText(type == ClassicPlayerAudioProcessor::LayerType::analog
                                 ? "ABRIR CLASSIC KEYS ANALOG" : type == ClassicPlayerAudioProcessor::LayerType::electricPiano ? "ABRIR CLASSIC RHODES" : type == ClassicPlayerAudioProcessor::LayerType::hammond ? "ABRIR HAMMOND" : "IMPORTAR DX7");
    if (type == ClassicPlayerAudioProcessor::LayerType::sf2
        || type == ClassicPlayerAudioProcessor::LayerType::nord
        || type == ClassicPlayerAudioProcessor::LayerType::nordSample)
    {
        selectCurrentCategory();
        rebuildLibrary();
        if (type == ClassicPlayerAudioProcessor::LayerType::sf2)
            rebuildPresets();
    }
    else if (type == ClassicPlayerAudioProcessor::LayerType::vst)
        rebuildExternalInstrumentLibrary();
    else if (type == ClassicPlayerAudioProcessor::LayerType::dx7)
    {
        rebuildDx7Library();
        rebuildDx7Patches();
    }

    const auto hasSource = (type == ClassicPlayerAudioProcessor::LayerType::sf2
                            || type == ClassicPlayerAudioProcessor::LayerType::nord
                            || type == ClassicPlayerAudioProcessor::LayerType::nordSample) ? path.isNotEmpty()
        : type == ClassicPlayerAudioProcessor::LayerType::vst ? externalName.isNotEmpty()
        : type == ClassicPlayerAudioProcessor::LayerType::dx7 ? processor.hasDx7(index)
        : type == ClassicPlayerAudioProcessor::LayerType::electricPiano || type == ClassicPlayerAudioProcessor::LayerType::hammond
            || type == ClassicPlayerAudioProcessor::LayerType::nordOrgan
            || processor.hasAnalogSynth(index);
    const auto sourceLabel = type == ClassicPlayerAudioProcessor::LayerType::sf2
        ? (path.isNotEmpty() ? juce::File(path).getFileNameWithoutExtension()
                             : localizedUiText("Sem SoundFont", activeUiLanguage.load()))
        : type == ClassicPlayerAudioProcessor::LayerType::nord
            ? (path.isNotEmpty() ? juce::File(path).getFileNameWithoutExtension()
                                 : localizedUiText("Sem piano Nord", activeUiLanguage.load()))
        : type == ClassicPlayerAudioProcessor::LayerType::nordSample
            ? (path.isNotEmpty() ? juce::File(path).getFileNameWithoutExtension()
                                 : localizedUiText("Sem amostra Nord", activeUiLanguage.load()))
        : type == ClassicPlayerAudioProcessor::LayerType::vst
            ? (externalName.isNotEmpty() ? externalName
                                         : localizedUiText("Sem VST", activeUiLanguage.load()))
            : type == ClassicPlayerAudioProcessor::LayerType::dx7
                ? (dx7Name.isNotEmpty() ? dx7Name
                                        : localizedUiText("Sem DX7", activeUiLanguage.load()))
                : type == ClassicPlayerAudioProcessor::LayerType::electricPiano ? "Classic Rhodes" : type == ClassicPlayerAudioProcessor::LayerType::hammond
                    ? "HAMMOND" : type == ClassicPlayerAudioProcessor::LayerType::nordOrgan
                        ? "NORD ORGAN" : "CLASSIC KEYS ANALOG";
    fileLabel.setText(sourceLabel, juce::dontSendNotification);
    fileLabel.setColour(juce::Label::backgroundColourId,
                        hasSource ? juce::Colour(yellow) : juce::Colour(0xff0b1218));
    fileLabel.setColour(juce::Label::textColourId,
                        hasSource ? juce::Colours::black : juce::Colour(mutedText));
    sourceSummary.setText(sourceLabel, juce::dontSendNotification);
    sourceSummary.setTooltip(fileLabel.getText());
    openExternalEditorButton.setEnabled(processor.supportsExternalInstruments()
                                        && processor.hasExternalInstrument(index));
    const auto config = processor.layerConfig(index);
    const auto modulationParameter = processor.parameters.getRawParameterValue(
        "layer" + juce::String(index + 1) + "ModulationEnabled");
    const auto modulationEnabled = modulationParameter == nullptr || modulationParameter->load() >= 0.5f;
    modulationButton.setToggleState(modulationEnabled, juce::dontSendNotification);
    modulationButton.setButtonText(modulationEnabled ? "MOD: ON" : "MOD: OFF");
    modulationButton.setColour(juce::TextButton::buttonColourId,
                               modulationEnabled ? juce::Colour(0xff1b554e)
                                                  : juce::Colour(panelLight));
    mode.setSelectedId(config.portamento ? 3 : (config.mono ? 2 : 1),
                       juce::dontSendNotification);
    sustain.setSelectedId(config.sustainEnabled ? 1 : 2, juce::dontSendNotification);
    midiChannel.setSelectedId(config.midiChannel + 1, juce::dontSendNotification);
    octave.setSelectedId(config.octave + 5, juce::dontSendNotification);
    lowNote.setSelectedId(config.lowNote + 1, juce::dontSendNotification);
    highNote.setSelectedId(config.highNote + 1, juce::dontSendNotification);
    velocityCurve.setItemEnabled(4,
        type == ClassicPlayerAudioProcessor::LayerType::nord && config.velocityCalibrationEnabled);
    velocityCurve.setSelectedId(config.velocityCurve + 1, juce::dontSendNotification);
    repaint();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::applyConfig()
{
    auto config = processor.layerConfig(index);
    config.mono = mode.getSelectedId() >= 2;
    config.portamento = mode.getSelectedId() == 3;
    config.sustainEnabled = sustain.getSelectedId() != 2;
    config.midiChannel = juce::jlimit(0, 16, midiChannel.getSelectedId() - 1);
    config.octave = octave.getSelectedId() - 5;
    config.lowNote = juce::jlimit(0, 127, lowNote.getSelectedId() - 1);
    config.highNote = juce::jlimit(0, 127, highNote.getSelectedId() - 1);
    const auto maxVelocityCurve = 4;
    config.velocityCurve = juce::jlimit(0, maxVelocityCurve, velocityCurve.getSelectedId() - 1);
    if (config.lowNote > config.highNote)
    {
        config.highNote = config.lowNote;
        highNote.setSelectedId(config.highNote + 1, juce::dontSendNotification);
    }
    processor.setLayerConfig(index, config);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::setEngineEnabled(bool enabled)
{
    auto config = processor.layerConfig(index);
    config.enabled = enabled;
    processor.setLayerConfig(index, config);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::applyOffLook(bool off)
{
    juce::ignoreUnused(off);
    offButton.repaint();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::updateMeter()
{
    meter.setLevel(juce::jlimit(0.0f, 1.0f, processor.layerPeak(index)));
    if (offButton.getToggleState() != processor.isLayerOff(index))
    {
        offButton.setToggleState(processor.isLayerOff(index), juce::dontSendNotification);
        applyOffLook(processor.isLayerOff(index));
    }
    const auto processorMuted = processor.isLayerMuted(index);
    if (muted != processorMuted)
    {
        muted = processorMuted;
        muteButton.setToggleState(muted, juce::dontSendNotification);
        mixStateChanged();
    }
    // Knob mirroring and learn-button text are pure display work: skip them
    // while this strip is hidden (Live Set view, another tab). They resync on
    // the first tick after it becomes visible again.
    if (!isShowing()) return;
    const auto currentName=processor.currentLayerTimbreName(index);
    if(currentName.isNotEmpty())sourceSummary.setText(localizedUiText(currentName,activeUiLanguage.load()),juce::dontSendNotification);
    const bool canStep=processor.canStepLayerTimbre(index);
    previousTimbre.setEnabled(canStep);nextTimbre.setEnabled(canStep);
    previousTimbre.setTooltip(localizedUiText(canStep?"Timbre anterior - botão direito: MIDI Learn":"Sem timbres na categoria atual ou tipo sem lista de timbres",activeUiLanguage.load()));
    nextTimbre.setTooltip(localizedUiText(canStep?"Próximo timbre - botão direito: MIDI Learn":"Sem timbres na categoria atual ou tipo sem lista de timbres",activeUiLanguage.load()));
    const auto language = activeUiLanguage.load();
    const bool standalone=processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
    const bool selectable=!standalone || processor.layerOutputChannelCount()>1;
    // Rebuild only when the device/bus layout or language changes.
    juce::StringArray labels;
    std::vector<int> ids;
    for(int value=0;value<=26;++value){
        if(!processor.isLayerOutputAvailable(value))continue;
        juce::String label;
        if(value<9)label=value==0?localizedUiText("Master",language):localizedUiText("Saída",language)+" "+juce::String(value+1)+" ("+juce::String(value*2+1)+"-"+juce::String(value*2+2)+")";
        else {
            const int channel=value-9;
            const auto channelWord=language==1?"Channel ":"Canal ";
            if(standalone)label=juce::String(channelWord)+juce::String(channel+1)+" (mono)";
            else label=(channel<2?juce::String():localizedUiText("Saída",language)+" "+juce::String(channel/2+1)+" - ")
                +channelWord+(channel%2==0?"L":"R")+" (mono)";
        }
        labels.add(label);ids.push_back(value+1);
    }
    bool rebuild=layerOutput.getNumItems()!=labels.size();
    for(int i=0;!rebuild&&i<labels.size();++i)rebuild=layerOutput.getItemText(i)!=labels[i]||layerOutput.getItemId(i)!=ids[(size_t)i];
    if(rebuild){layerOutput.clear(juce::dontSendNotification);for(int i=0;i<labels.size();++i)layerOutput.addItem(labels[i],ids[(size_t)i]);}
    layerOutput.setEnabled(selectable);
    const auto reason=localizedUiText("Dispositivo: menos de 2 canais",language);
    layerOutput.setTooltip(selectable?localizedUiText("Saída da layer",language):reason);
    outputStatus.setText(selectable?juce::String():reason,juce::dontSendNotification);
    outputStatus.setTooltip(selectable?juce::String():reason);
    const int destination=processor.layerConfig(index).outputBus;
    layerOutput.setSelectedId(destination+1,juce::dontSendNotification);
    layerPan.setAlpha(LayerMix::isMono(destination)?.35f:1.f);

    {
        using Target = ClassicPlayerAudioProcessor::LearnTarget;
        const auto offCC = processor.midiLearnCC(index, Target::off);
        offButton.setBadge(processor.isMidiLearning(index, Target::off) ? "CC?" : juce::String());
        const auto offTip = juce::String::fromUTF8("Liga ou desliga a layer por completo: desligada ela para de processar e não usa CPU. MUTE (M) só silencia.")
            + juce::String::fromUTF8("\nBotão direito: MIDI Learn.")
            + (offCC >= 0 ? "  Atribuído: CC " + juce::String(offCC) : juce::String());
        if (offButton.getTooltip() != offTip) offButton.setTooltip(offTip);
    }
    // MIDI Learn updates the processor from the message-thread bridge. Mirror
    // the current parameter values explicitly so the on-screen knobs follow
    // the physical controller even when a host delays attachment callbacks.
    const auto prefix = "layer" + juce::String(index + 1);
    const auto sync = [this, prefix](juce::Slider& slider, const char* suffix)
    {
        if (const auto* parameter = processor.parameters.getParameter(prefix + suffix))
        {
            // MIDI processing updates the parameter object first. Reading its
            // authoritative value prevents an audible CC change from leaving
            // the on-screen knob stationary while an APVTS callback is late.
            const auto value = parameter->convertFrom0to1(parameter->getValue());
            if (std::abs(slider.getValue() - value) > 0.0001)
            {
                slider.setValue(value, juce::dontSendNotification);
            }
        }
    };
    sync(gain, "Gain");
    sync(cutoff, "Cutoff");
    sync(reverb, "Reverb");
    sync(compressor, "Comp");
    sync(release, "Release");
    updateMidiLearnState();
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::updateMidiLearnState()
{
    using Target = ClassicPlayerAudioProcessor::LearnTarget;
    const std::array<std::pair<Target, juce::TextButton*>, 5> controls {{
        { Target::volume, &volumeLearn }, { Target::cutoff, &cutoffLearn },
        { Target::reverb, &reverbLearn }, { Target::compressor, &compressorLearn },
        { Target::mute, &muteLearn }
    }};
    for (const auto& [target, button] : controls)
    {
        const auto learning = processor.isMidiLearning(index, target);
        const auto cc = processor.midiLearnCC(index, target);
        const auto channel = processor.midiLearnChannel(index, target);
        const auto mappingText = cc < 0 ? juce::String("LEARN")
            : "CC " + juce::String(cc) + (channel > 0 ? " C" + juce::String(channel) : juce::String{});
        setButtonTextIfChanged(*button, localizedUiText(learning ? "MOVA O CC" : mappingText,
                                              activeUiLanguage.load()));
        setButtonColourIfChanged(*button, juce::TextButton::buttonColourId,
                          learning ? juce::Colour(yellow)
                                   : cc >= 0 ? juce::Colour(0xff1b554e) : juce::Colour(panelLight));
        setButtonColourIfChanged(*button, juce::TextButton::textColourOffId,
                          learning ? juce::Colour(background) : juce::Colour(text));
    }
}

ClassicPlayerAudioProcessorEditor::ClassicPlayerAudioProcessorEditor(
    ClassicPlayerAudioProcessor& p, bool shouldValidateOnlineSession)
    : AudioProcessorEditor(&p), classicProcessor(p), keyboard(p.keyboardState)
{
    juce::Logger::writeToLog("Editor Classic Player inicializado");
    uiLanguage = readUiLanguagePreference();
    activeUiLanguage.store(uiLanguage);
    uiSkin = readUiSkinPreference();
    setUiPalette(uiSkin);
    classicLookAndFeel.applyCurrentPalette();
    setLookAndFeel(&classicLookAndFeel);
    setOpaque(true);
    // Opening CoreMIDI endpoints can be slow on older Macs and with stale
    // Bluetooth devices. Defer it until the main window is already visible.
    // Scan the standard VST3/AU locations once when the standalone editor opens.
    if (classicProcessor.supportsExternalInstruments())
        classicProcessor.refreshExternalInstrumentLibrary();

    // UI preferences live in the processor state so JUCE's standalone holder
    // persists them together with the current performance when the app exits.
    // Keeping them outside the editor also means reopening the editor in the
    // same session restores the user's choices immediately.
    const auto uiState = classicProcessor.parameters.state;
    chordColour = juce::Colour::fromString(
        uiState.getProperty("uiChordColour", chordColour.toString()).toString());
    const auto savedKeyColour = juce::Colour::fromString(
        uiState.getProperty("uiKeyColour",
                            keyboard.findColour(juce::MidiKeyboardComponent::keyDownOverlayColourId)
                                .toString()).toString());
    keyboard.setActiveColour(savedKeyColour);
    virtualKeyboardVisible = classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone
        ? readUiDisplayPreference("uiVirtualKeyboardVisible", true)
        : static_cast<bool>(uiState.getProperty("uiVirtualKeyboardVisible",
            readUiDisplayPreference("uiVirtualKeyboardVisible", true)));

    appIcon.setImage(embeddedImage("classicplayerappicon_png"), juce::RectanglePlacement::centred);
    appIcon.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(appIcon);


    title.setText("CLASSIC PLAYER", juce::dontSendNotification);
    versionLabel.setText("v" JucePlugin_VersionString, juce::dontSendNotification);
    versionLabel.getProperties().set("uiDataText", true);
    versionLabel.setFont(juce::FontOptions(11.0f));
    versionLabel.setColour(juce::Label::textColourId, juce::Colour(text));
    addAndMakeVisible(versionLabel);
    title.setFont(juce::FontOptions(25.0f, juce::Font::bold));
    title.setColour(juce::Label::textColourId, brandTextColour());
    addAndMakeVisible(title);
    subtitle.setText("CLASSIC KEYS SF2 WORKSTATION", juce::dontSendNotification);
    subtitle.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    addAndMakeVisible(subtitle); userLabel.getProperties().set("uiDataText", true); userLabel.setColour(juce::Label::textColourId, brandTextColour()); userLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold)); userLabel.setJustificationType(juce::Justification::topLeft); userLabel.setText(accountIdentityText(), juce::dontSendNotification); addAndMakeVisible(userLabel);
    chordLabel.setText("-", juce::dontSendNotification);
    chordLabel.setFont(juce::FontOptions(36.0f, juce::Font::bold));
    chordLabel.setJustificationType(juce::Justification::centred);
    chordLabel.setColour(juce::Label::backgroundColourId, flatUi ? juce::Colour(0xff0b0d10) : juce::Colours::black);
    chordLabel.setColour(juce::Label::textColourId, chordColour);
    addAndMakeVisible(chordLabel);
    for (auto* modeButton : { &modeStageButton, &modeMixerButton, &modeLiveButton, &modePadsButton, &midiLearnModeButton })
        addAndMakeVisible(*modeButton);
    modePadsButton.setTooltip(juce::String::fromUTF8("Pad cont\xc3\xadnuo: mostra os pads no lugar do teclado virtual"));
    padStrip = std::make_unique<PadStripPanel>(classicProcessor);
    addChildComponent(*padStrip);
    modePadsButton.onClick = [this]
    {
        if (showingLiveSet) showLiveSet(false);
        setPadStripVisible(!padStripVisible);
    };
    modeStageButton.setTooltip(juce::String::fromUTF8("Palco: mixer e teclado virtual visíveis"));
    modeMixerButton.setTooltip(juce::String::fromUTF8("Mixer: oculta o teclado virtual e fecha o inspetor"));
    modeLiveButton.setTooltip(juce::String::fromUTF8("Abrir o Live Set"));
    midiLearnModeButton.setTooltip(juce::String::fromUTF8("Mostrar os botões de MIDI Learn de volume, master e pânico"));
    modeStageButton.onClick = [this]
    {
        if (showingLiveSet) showLiveSet(false);
        if (padStripVisible) setPadStripVisible(false);
        if (!virtualKeyboardVisible) keyboardVisibilityButton.onClick();
        refreshDisplayToggle();
    };
    modeMixerButton.onClick = [this]
    {
        if (showingLiveSet) showLiveSet(false);
        closeInspector();
        if (padStripVisible) setPadStripVisible(false);
        if (virtualKeyboardVisible) keyboardVisibilityButton.onClick();
        refreshDisplayToggle();
    };
    modeLiveButton.onClick = [this] { showLiveSet(true); };
    midiLearnModeButton.onClick = [this]
    {
        midiLearnMode = !midiLearnMode;
        refreshMidiLearnMode();
    };
    modeStageButton.setConnectedEdges(juce::Button::ConnectedOnRight);
    modeMixerButton.setConnectedEdges(juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    modeLiveButton.setConnectedEdges(juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    modePadsButton.setConnectedEdges(juce::Button::ConnectedOnLeft);
    displayChordButton.setConnectedEdges(juce::Button::ConnectedOnRight);
    displaySpectrumButton.setConnectedEdges(juce::Button::ConnectedOnLeft);
    addAndMakeVisible(displayChordButton);
    addAndMakeVisible(displaySpectrumButton);
    displayChordButton.setTooltip(juce::String::fromUTF8("Mostrar o nome do acorde no display"));
    displaySpectrumButton.setTooltip(juce::String::fromUTF8("Mostrar o analisador de espectro no display"));
    displayChordButton.onClick = [this] { setDisplaySpectrumMode(false); };
    displaySpectrumButton.onClick = [this] { setDisplaySpectrumMode(true); };
    chordLabel.spectrumMode = classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone
        ? readUiDisplayPreference("uiDisplaySpectrum", false)
        : static_cast<bool>(uiState.getProperty("uiDisplaySpectrum",
            readUiDisplayPreference("uiDisplaySpectrum", false)));
    classicProcessor.setSpectrumCaptureEnabled(chordLabel.spectrumMode);
    chordLabel.setTooltip(localizedUiText("Botao direito: acordes ou espectro", uiLanguage));
    chordLabel.onContextMenu = [this]
    {
        juce::PopupMenu menu;
        menu.addItem(1, localizedUiText("Mostrar acordes", uiLanguage), true,
                     !chordLabel.spectrumMode);
        menu.addItem(2, localizedUiText("Mostrar espectro colorido", uiLanguage),
                     true, chordLabel.spectrumMode);
        juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chordLabel),
                          [safe](int result)
        {
            if (safe != nullptr && result != 0) safe->setDisplaySpectrumMode(result == 2);
        });
    };
    // O visor já identifica visualmente a cifra; não exibir um rótulo adicional
    // acima do nome do acorde.
    chordCaption.setVisible(false);
    flatButton(chordColourButton);
    chordColourButton.onClick = [this]
    {
        const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
        auto picker = std::make_unique<ColourPicker>(chordColour, [safe](juce::Colour colour)
        {
            if (safe == nullptr) return;
            safe->chordColour = colour;
            safe->chordLabel.setColour(juce::Label::textColourId, colour);
            safe->chordLabel.repaint();
            safe->classicProcessor.parameters.state.setProperty(
                "uiChordColour", colour.toString(), nullptr);
        });
        juce::CallOutBox::launchAsynchronously(std::move(picker), chordColourButton.getScreenBounds(), nullptr);
    };
    addAndMakeVisible(chordColourButton);

    flatButton(keyColourButton);
    keyColourButton.onClick = [this]
    {
        const auto current = keyboard.findColour(juce::MidiKeyboardComponent::keyDownOverlayColourId);
        const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
        auto picker = std::make_unique<ColourPicker>(current, [safe](juce::Colour colour)
        {
            if (safe == nullptr) return;
            safe->keyboard.setActiveColour(colour);
            safe->classicProcessor.parameters.state.setProperty(
                "uiKeyColour", colour.toString(), nullptr);
        });
        juce::CallOutBox::launchAsynchronously(std::move(picker), keyColourButton.getScreenBounds(), nullptr);
    };
    addAndMakeVisible(keyColourButton);


    accidentalStyleBox.addItem("MISTO", 1);
    accidentalStyleBox.addItem("SUSTENIDO", 2);
    accidentalStyleBox.addItem("BEMOL", 3);
    accidentalStyleBox.setSelectedId(1, juce::dontSendNotification);
    accidentalStyleBox.setTooltip("Formato dos acidentes exibidos no visor de acordes");
    accidentalStyleBox.onChange = [this]
    {
        switch (accidentalStyleBox.getSelectedId())
        {
            case 2: accidentalStyle = ClassicChordDetector::AccidentalStyle::sharp; break;
            case 3: accidentalStyle = ClassicChordDetector::AccidentalStyle::flat; break;
            default: accidentalStyle = ClassicChordDetector::AccidentalStyle::mixed; break;
        }
        // Saved with the performance, so it opens the way it was left.
        classicProcessor.parameters.state.setProperty("uiAccidentalStyle", accidentalStyleBox.getSelectedId(), nullptr);
        triggerAsyncUpdate();
    };
    addAndMakeVisible(accidentalStyleBox);

    programBox.getProperties().set("uiDataItems", true);
    programBox.setEditableText(true);
    programBox.setTextWhenNothingSelected("NOVO PROGRAMA");
    programBox.setTooltip(juce::String::fromUTF8("Selecione uma performance para carregá-la imediatamente; digite um nome para salvar uma nova"));
    programBox.onChange = [this]
    {
        // Text entry is used to name a new performance. Only a real list item
        // selection has a positive ID and should replace the current state.
        if (programBox.getSelectedId() > 0)
            loadSelectedProgram();
    };
    addAndMakeVisible(programBox);
    flatButton(backupButton);
    backupButton.onClick = [this] { showBackupMenu(); };
    backupButton.setTooltip("Fazer ou importar um backup completo das bibliotecas e configuracoes");
    addAndMakeVisible(backupButton);
    flatButton(sustainPolarityButton);
    sustainPolarityButton.setTooltip(juce::String::fromUTF8("Polaridade do pedal sustain (vale para todos os motores). Use INVERTIDO se o seu pedal solta o som quando está pressionado."));
    sustainPolarityButton.onClick = [this]
    {
        classicProcessor.setSustainPedalInverted(!classicProcessor.sustainPedalInverted());
        sustainPolarityButton.setButtonText(classicProcessor.sustainPedalInverted() ? "PEDAL INVERTIDO" : "PEDAL NORMAL");
    };
    sustainPolarityButton.setButtonText(classicProcessor.sustainPedalInverted() ? "PEDAL INVERTIDO" : "PEDAL NORMAL");
    addAndMakeVisible(sustainPolarityButton);
    transposeSlider.setName("TRANSPOSE");
    transposeSlider.setSliderStyle(juce::Slider::IncDecButtons);
    transposeSlider.setIncDecButtonsMode(juce::Slider::incDecButtonsNotDraggable);
    transposeSlider.setRange(-12.0, 12.0, 1.0);
    transposeSlider.setValue(classicProcessor.globalTransposeSemitones(), juce::dontSendNotification);
    transposeSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 96, 24);
    transposeSlider.setDoubleClickReturnValue(true, 0.0);
    transposeSlider.textFromValueFunction = [](double v)
    {
        const auto semitones = juce::roundToInt(v);
        return juce::String("TRANSPOSE ") + (semitones > 0 ? "+" : "") + juce::String(semitones);
    };
    transposeSlider.valueFromTextFunction = [](const juce::String& t)
    {
        return (double) juce::jlimit(-12, 12, t.retainCharacters("-0123456789").getIntValue());
    };
    transposeSlider.updateText();   // the label text only refreshes on a value change otherwise: show "TRANSPOSE 0" from the start
    transposeSlider.getProperties().set("midiKey", "pk:transpose:0");
    transposeSlider.setTooltip(juce::String::fromUTF8("Transpor tudo (todas as camadas e o teclado na tela) de -12 a +12 semitons. Clique com o botão direito para atribuir um CC. Clique duplo volta para 0."));
    transposeSlider.onValueChange = [this] { classicProcessor.setGlobalTransposeSemitones(juce::roundToInt(transposeSlider.getValue())); };
    addAndMakeVisible(transposeSlider);
    flatButton(newProgramButton);
    flatButton(saveProgramButton);
    flatButton(exportProgramButton);
    flatButton(deleteProgramButton);
    flatButton(importProgramButton);
    newProgramButton.setTooltip(juce::String::fromUTF8("Criar uma programação vazia do zero"));
    saveProgramButton.setTooltip("Salvar esta performance na biblioteca interna do Classic Player");
    exportProgramButton.setTooltip(juce::String::fromUTF8("Exportar uma cópia portátil da performance para outro computador"));
    importProgramButton.setTooltip(juce::String::fromUTF8("Importar uma performance portátil para a biblioteca deste computador e abri-la"));
    newProgramButton.onClick = [this] { createNewProgram(); };
    saveProgramButton.onClick = [this] { saveProgram(); };
    exportProgramButton.onClick = [this] { exportProgram(); };
    deleteProgramButton.onClick = [this] { deleteSelectedProgram(); };
    importProgramButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem(1, "IMPORTAR PERFORMANCE CLASSIC");
        menu.addItem(2, "BANCOS NORD / IMPORTAR BUNDLE");
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&importProgramButton),
            [safe = juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor>(this)](int choice)
            {
                if (safe == nullptr) return;
                if (choice == 1) safe->importProgramFile();
                else if (choice == 2) showNordBundleLibrary(safe->classicProcessor, safe);
            });
    };
    addAndMakeVisible(newProgramButton);
    addAndMakeVisible(saveProgramButton);
    addAndMakeVisible(exportProgramButton);
    addAndMakeVisible(deleteProgramButton);
    addAndMakeVisible(importProgramButton);
    refreshProgramLibrary();

    flatButton(addLayerButton);
    addLayerButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem(2, localizedUiText("Layer Nord Piano (.npno, .ckp)", uiLanguage));
        menu.addItem(8, localizedUiText("Layer Nord NSMP (.nsmp, .nsmp3, .nsmp4, .cks)", uiLanguage));
        menu.addItem(1, localizedUiText("Layer SF2 (.sf2)", uiLanguage));
        menu.addItem(3, localizedUiText("Layer DX7 (.syx)", uiLanguage));
        menu.addItem(6, localizedUiText("Hammond", uiLanguage));
        menu.addItem(9, "Classic Rhodes");
        menu.addItem(4, localizedUiText("Moog", uiLanguage));
        menu.addItem(5, localizedUiText("Layer Drum Pads (8)", uiLanguage));
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&addLayerButton),
            [safeThis = juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor>(this)](int choice)
            {
                if (safeThis == nullptr || choice == 0) return;
                const auto type = choice == 1 ? ClassicPlayerAudioProcessor::LayerType::sf2
                                : choice == 2 ? ClassicPlayerAudioProcessor::LayerType::nord
                                : choice == 3 ? ClassicPlayerAudioProcessor::LayerType::dx7
                                : choice == 4 ? ClassicPlayerAudioProcessor::LayerType::analog
                                : choice == 6 ? ClassicPlayerAudioProcessor::LayerType::hammond
                                : choice == 7 ? ClassicPlayerAudioProcessor::LayerType::continuousPads
                                : choice == 9 ? ClassicPlayerAudioProcessor::LayerType::electricPiano
                                : choice == 8 ? ClassicPlayerAudioProcessor::LayerType::nordSample
                                              : ClassicPlayerAudioProcessor::LayerType::drumPads;
                safeThis->addLayer(type);
            });
    };
    addAndMakeVisible(addLayerButton);

    flatButton(recordingButton);
    recordingButton.setTooltip(juce::String::fromUTF8("Gravar simultaneamente a saída em WAV e a performance em MIDI"));
    recordingButton.onClick = [this]
    {
        if (classicProcessor.isAudioRecording())
        {
            classicProcessor.stopAudioRecording();
            recordingStatus.setText(localizedUiText("WAV + MIDI salvos na Area de Trabalho", activeUiLanguage.load()),
                                     juce::dontSendNotification);
            recordingButton.setButtonText(localizedUiText("GRAVAR WAV+MIDI", activeUiLanguage.load()));
            return;
        }

        const auto result = classicProcessor.startAudioRecording();
        if (result.failed())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   juce::String::fromUTF8("Não foi possível gravar"), result.getErrorMessage());
            return;
        }
        recordingStartedAtMs = juce::Time::currentTimeMillis();
        recordingStatus.setText(localizedUiText("GRAVANDO 00:00", activeUiLanguage.load()), juce::dontSendNotification);
        recordingButton.setButtonText(localizedUiText("PARAR", activeUiLanguage.load()));
    };
    addAndMakeVisible(recordingButton);
    recordingStatus.setJustificationType(juce::Justification::centredLeft);
    recordingStatus.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    recordingStatus.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    recordingStatus.setText("WAV + MIDI: Area de Trabalho", juce::dontSendNotification);
    addAndMakeVisible(recordingStatus);

    flatButton(panicButton);
    panicButton.setTooltip("Envia All Notes Off/All Sound Off e solta qualquer nota presa");
    panicButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff7d3540));
    panicButton.onClick = [this] { classicProcessor.panic(); };
    addAndMakeVisible(panicButton);
    flatButton(panicLearnButton);
    panicLearnButton.setTooltip("Aprender um MIDI CC para acionar o Panic");
    panicLearnButton.onClick = [this] { classicProcessor.beginPanicMidiLearn(); };
    panicLearnButton.onClearMapping = [this] { classicProcessor.resetPanicMidiLearn(); };
    addAndMakeVisible(panicLearnButton);

    flatButton(keyboardVisibilityButton);
    keyboardVisibilityButton.setTooltip(juce::String::fromUTF8("Mostrar ou ocultar o teclado virtual para liberar espaço para as layers"));
        keyboardVisibilityButton.setButtonText(localizedUiText(virtualKeyboardVisible ? "OCULTAR TECLADO"
                                                                                      : "MOSTRAR TECLADO",
                                                               activeUiLanguage.load()));
    keyboardVisibilityButton.onClick = [this]
    {
        virtualKeyboardVisible = !virtualKeyboardVisible;
        keyboardVisibilityButton.setButtonText(localizedUiText(virtualKeyboardVisible ? "OCULTAR TECLADO"
                                                                                      : "MOSTRAR TECLADO",
                                                               activeUiLanguage.load()));
        keyboard.setVisible(virtualKeyboardVisible && !padStripVisible && !showingLiveSet);
        classicProcessor.parameters.state.setProperty(
            "uiVirtualKeyboardVisible", virtualKeyboardVisible, nullptr);
        writeUiDisplayPreference("uiVirtualKeyboardVisible", virtualKeyboardVisible);
        resized();
    };
    addAndMakeVisible(keyboardVisibilityButton);

    flatButton(audioMidiSettingsButton);
    audioMidiSettingsButton.setTooltip("Configurar dispositivo de audio, taxa de amostragem, buffer e MIDI");
    audioMidiSettingsButton.onClick = [this] { showAudioMidiSettings(); };
    addChildComponent(audioMidiSettingsButton);

    languageSelector.addItem(juce::String::fromUTF8("PT - Português"), 1);
    languageSelector.addItem("EN - English", 2);
    languageSelector.addItem(juce::String::fromUTF8("ES - Español"), 3);
    languageSelector.setSelectedId(uiLanguage + 1, juce::dontSendNotification);
    languageSelector.setTooltip(juce::String::fromUTF8("Selecionar idioma / Select language / Seleccionar idioma"));
    languageSelector.setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
    languageSelector.setColour(juce::ComboBox::textColourId, juce::Colour(text));
    languageSelector.setColour(juce::ComboBox::outlineColourId, juce::Colour(paletteLine));
    languageSelector.onChange = [this]
    {
        const auto selected = languageSelector.getSelectedId();
        if (selected >= 1 && selected <= 3) setUiLanguage(selected - 1);
    };
    addAndMakeVisible(languageSelector);

    skinSelector.addItem(juce::String::fromUTF8("GRAFITE ÂMBAR"), 1);
    skinSelector.addItem(juce::String::fromUTF8("CLÁSSICO"), 2);
    skinSelector.addItem("PRETO", 3);
    skinSelector.addItem("VERMELHO", 4);
    skinSelector.addItem("AZUL ROXO", 5);
    skinSelector.setSelectedId(uiSkin + 1, juce::dontSendNotification);
    skinSelector.setName(juce::String::fromUTF8("Tema de cores do aplicativo"));
    skinSelector.setTooltip(juce::String::fromUTF8("Tema de cores do aplicativo"));
    skinSelector.setColour(juce::ComboBox::backgroundColourId, juce::Colour(panelLight));
    skinSelector.setColour(juce::ComboBox::textColourId, juce::Colour(text));
    skinSelector.setColour(juce::ComboBox::outlineColourId, juce::Colour(paletteLine));
    skinSelector.onChange = [this]
    {
        const auto selected = skinSelector.getSelectedId();
        if (selected >= 1 && selected <= (int) uiPalettes.size()) setUiSkin(selected - 1);
    };
    addAndMakeVisible(skinSelector);
    skinCaption.setText("TEMA", juce::dontSendNotification);
    skinCaption.setName("TEMA");
    skinCaption.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    skinCaption.setFont(juce::FontOptions(10.0f, juce::Font::bold));
    skinCaption.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(skinCaption);

    flatButton(liveSetButton);
    liveSetButton.onClick = [this] { showLiveSet(!showingLiveSet); };
    addAndMakeVisible(liveSetButton);

    flatButton(editLiveSetButton);
    editLiveSetButton.onClick = [this]
    {
        editingLiveSet = !editingLiveSet;
        editLiveSetButton.setButtonText(localizedUiText(editingLiveSet ? "CONCLUIR EDICAO" : "EDITAR LIVE SET",
                                                        activeUiLanguage.load()));
        refreshLiveSet();
        resized();
    };
    addAndMakeVisible(editLiveSetButton);
    for (auto* button : { &livePreviousButton, &liveNextButton, &liveSettingsButton })
    {
        flatButton(*button);
        addAndMakeVisible(button);
    }
    livePreviousButton.onClick = [this] {
        activeLiveSetBank = juce::jmax(0, activeLiveSetBank - 1);
        classicProcessor.preloadLiveSetBank(activeLiveSetBank);
        refreshLiveSet();
    };
    liveNextButton.onClick = [this] {
        activeLiveSetBank = juce::jmin(ClassicPlayerAudioProcessor::liveSetBankCount - 1, activeLiveSetBank + 1);
        classicProcessor.preloadLiveSetBank(activeLiveSetBank);
        refreshLiveSet();
    };
    liveSettingsButton.onClick = [this] {
        juce::PopupMenu menu;
        juce::PopupMenu languageMenu;
        languageMenu.addItem(10, juce::String::fromUTF8("Português"), uiLanguage == 0);
        languageMenu.addItem(11, "English", uiLanguage == 1);
        languageMenu.addItem(12, juce::String::fromUTF8("Español"), uiLanguage == 2);
        menu.addSubMenu(localizedUiText("IDIOMA / LANGUAGE / IDIOMA", uiLanguage), languageMenu);
        menu.addSeparator();
        if (classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        {
            menu.addItem(3, localizedUiText("Audio / MIDI", uiLanguage));
            menu.addSeparator();
        }
        {
            juce::PopupMenu swapMenu;
            const char* const labels[] { "Padrao (35 ms / 8 ms)", "Rapida (15 ms / 4 ms)",
                                         "Suave (120 ms / 40 ms)", "Longa (300 ms / 100 ms)" };
            for (int mode = 0; mode < ClassicPlayerAudioProcessor::liveSetSwapModeCount; ++mode)
                swapMenu.addItem(20 + mode, juce::String::fromUTF8(labels[mode]), true,
                                 classicProcessor.liveSetSwapMode() == mode);
            menu.addSubMenu("TEMPO DA TROCA", swapMenu);
            menu.addSeparator();
        }
        menu.addItem(1, localizedUiText("Equalizador master", uiLanguage));
        menu.addItem(2, localizedUiText(classicProcessor.isMasterMidiLearning()
                                             ? "CANCELAR MIDI LEARN DO VOLUME MASTER"
                                             : "MIDI LEARN DO VOLUME MASTER", uiLanguage));
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(liveSettingsButton),
            [safe = juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor>(this)](int id) {
                if (safe == nullptr) return;
                if (id == 1) safe->masterEqButton.triggerClick();
                if (id == 2) safe->masterLearnButton.triggerClick();
                if (id == 3) safe->showAudioMidiSettings();
                if (id >= 10 && id <= 12) safe->setUiLanguage(id - 10);
                if (id >= 20 && id < 20 + ClassicPlayerAudioProcessor::liveSetSwapModeCount)
                    safe->classicProcessor.setLiveSetSwapMode(id - 20);
            });
    };

    for (int bank = 0; bank < ClassicPlayerAudioProcessor::liveSetBankCount; ++bank)
    {
        auto& button = liveSetBankButtons[(size_t) bank];
        flatButton(button);
        button.setButtonText("BANCO " + juce::String(bank + 1));
        button.onClick = [this, bank]
        {
            activeLiveSetBank = bank;
            classicProcessor.preloadLiveSetBank(bank);
            refreshLiveSet();
        };
        addAndMakeVisible(button);
    }
    for (int slot = 0; slot < ClassicPlayerAudioProcessor::liveSetSlotsPerBank; ++slot)
    {
        auto& button = liveSetSlotButtons[(size_t) slot];
        button.setName("LIVE_SLOT_" + juce::String(slot));
        button.getProperties().set("uiDataText", true);
        flatButton(button);
        button.onClick = [this, slot]
        {
            if (editingLiveSet) chooseLiveSetSlot(slot);
            else loadLiveSetSlot(slot);
        };
        addAndMakeVisible(button);

        auto& learnButton = liveSetSlotLearnButtons[(size_t) slot];
        flatButton(learnButton);
        learnButton.setButtonText("LEARN CC");
        learnButton.setTooltip("Clique e mova um controle MIDI para carregar esta performance");
        learnButton.onClick = [this, slot]
        {
            classicProcessor.beginLiveSetSlotMidiLearn(activeLiveSetBank, slot);
            refreshLiveSet();
        };
        learnButton.onClearMapping = [this, slot]
        {
            classicProcessor.resetLiveSetSlotMidiLearn(activeLiveSetBank, slot);
            refreshLiveSet();
        };
        addAndMakeVisible(learnButton);
    }
    showLiveSet(false);

    flatButton(masterEqButton);
    masterEqButton.setTooltip(juce::String::fromUTF8("Abrir o equalizador paramétrico da saída master"));
    masterEqButton.onClick = [this] { showMasterEqEditor(); };
    addAndMakeVisible(masterEqButton);
    flatButton(masterLimiterButton);
    masterLimiterButton.setTooltip("Abrir limiter da saida master");
    masterLimiterButton.onClick = [this] { showMasterLimiterEditor(); };
    addAndMakeVisible(masterLimiterButton);

    master.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    master.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 18);
    master.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(onAccent));
    addAndMakeVisible(master);
    masterLabel.setText("MASTER", juce::dontSendNotification);
    masterLabel.setJustificationType(juce::Justification::centred);
    masterLabel.setColour(juce::Label::textColourId, juce::Colour(text));
    addAndMakeVisible(masterLabel);
    flatButton(masterLearnButton);
    masterLearnButton.setTooltip("Aprender CC e canal do volume master. Clique novamente para cancelar; Shift+clique apaga o mapeamento. CC64 reservado ao sustain.");
    masterLearnButton.onClick = [this]
    {
        if (juce::ModifierKeys::getCurrentModifiers().isShiftDown())
            classicProcessor.resetMasterMidiLearn();
        else
            classicProcessor.beginMasterMidiLearn();
    };
    masterLearnButton.onClearMapping = [this] { classicProcessor.resetMasterMidiLearn(); };
    masterRightClickLearn = std::make_unique<RightClickMidiLearn>(master, masterLearnButton,
        [this]
        {
            const auto cc = classicProcessor.masterMidiLearnCC();
            if (cc < 0) return juce::String();
            const auto channel = classicProcessor.masterMidiLearnChannel();
            return "CC " + juce::String(cc) + (channel > 0 ? " C" + juce::String(channel) : juce::String());
        },
        [this] { return classicProcessor.isMasterMidiLearning(); });
    {
        uiMidiMapLoad();
        classicProcessor.setUiEditorDraining(true);
        // "ui:" ids are auto-generated slider paths; "pk:" ids are explicit processor-side targets
        // (pad strip volume/cutoff, filters, analog, FX). Both use the editor's own CC map.
        static const auto isUiMidiId = [](const juce::String& id) { return id.startsWith("ui:") || id.startsWith("pk:"); };
        ParameterMidiMenu::Hooks hooks;
        hooks.resolve = [this](juce::Component* source, juce::String& id) { return resolveMidiSlider(source, id); };
        hooks.mapping = [this](const juce::String& id)
        {
            int cc = -1, channel = -1;
            if (isUiMidiId(id))
            {
                const auto found = uiMidiMap.find(id);
                if (found != uiMidiMap.end()) { cc = found->second.first; channel = found->second.second; }
            }
            else
            {
                cc = classicProcessor.parameterMidiCC(id);
                channel = classicProcessor.parameterMidiChannel(id);
            }
            if (cc < 0) return juce::String();
            return "CC " + juce::String(cc) + (channel > 0 ? " C" + juce::String(channel) : juce::String());
        };
        hooks.isLearning = [this](const juce::String& id)
        {
            return isUiMidiId(id) ? uiMidiLearnKey == id : classicProcessor.isParameterMidiLearning(id);
        };
        hooks.begin = [this](const juce::String& id)
        {
            if (isUiMidiId(id))
            {
                uiMidiLearnKey = id;
                classicProcessor.setUiMidiLearnActive(true);
                int cc, ch, v;
                while (classicProcessor.popRawCC(cc, ch, v)) {}
            }
            else
            {
                uiMidiLearnKey = {};
                classicProcessor.setUiMidiLearnActive(false);
                classicProcessor.beginParameterMidiLearn(id);
            }
        };
        hooks.clear = [this](const juce::String& id)
        {
            if (isUiMidiId(id))
            {
                uiMidiMap.erase(id);
                if (uiMidiLearnKey == id) { uiMidiLearnKey = {}; classicProcessor.setUiMidiLearnActive(false); }
                uiMidiMapSave();
            }
            else classicProcessor.clearParameterMidiLearn(id);
        };
        parameterMidiMenu = std::make_unique<ParameterMidiMenu>(std::move(hooks));
    }

    addAndMakeVisible(masterLearnButton);
    addAndMakeVisible(midiHud);
    classicProcessor.setUiHudWanted(true);
    addAndMakeVisible(masterMeter);
    cpuMeter.setTooltip(juce::String::fromUTF8("Carga do processamento de áudio do Classic Player. 100% indica que o tempo disponível para o buffer foi consumido."));
    addAndMakeVisible(cpuMeter);
    flatButton(updateButton);
    updateButton.onClick = [this]
    {
        if (latestUpdate.available) showUpdateDetails();
        else checkForUpdates(true);
    };
    addAndMakeVisible(updateButton);
    nextUpdateCheckMs = juce::Time::getMillisecondCounterHiRes() + 10000.0;
    masterAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        classicProcessor.parameters, "master", master);

    layerViewport.setViewedComponent(&layerContent, false);
    // Keep all layer controls accessible on compact notebook displays.
    layerViewport.setScrollBarsShown(false, true);
    layerViewport.setScrollBarThickness(9);
    layerViewport.setWantsKeyboardFocus(false);
    addAndMakeVisible(layerViewport);

    const auto visibleLayerCount = classicProcessor.activeLayerCount();
    displayedLayerCount = visibleLayerCount;
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        strips[(size_t) i] = std::make_unique<LayerStrip>(classicProcessor, i,
                                                          [this] { applyMixerStates(); layoutLayerStrips(); });
        strips[(size_t) i]->setRemoveCallback([this, i] { removeLayer(i); });
        strips[(size_t) i]->setDockCallback([this, i](const juce::String& title, std::vector<juce::Component*> panels, int preferredWidth, bool scaleToFit)
        {
            if (preferredWidth == -1)
            {
                const bool open = inspectorDock != nullptr && selectedLayer == i;
                if (panels.empty()) return open;
                if (!open)
                {
                    for (auto* unused : panels) delete unused;
                    return false;
                }
                static_cast<InspectorDock*>(inspectorDock.get())->setSubPage(title, std::move(panels));
                return true;
            }
            if (panels.empty())
            {
                const bool can = canDockInspector(preferredWidth);
                if (!can && inspectorDock != nullptr) closeInspector();
                return can;
            }
            dockInspector(i, title, std::move(panels), preferredWidth, scaleToFit);
            return true;
        });
        strips[(size_t) i]->setReorderCallback([this](int layer, juce::Point<int> position)
        { reorderLayerFromDrag(layer, position); });
        layerContent.addAndMakeVisible(*strips[(size_t) i]);
        strips[(size_t) i]->setVisible(i < visibleLayerCount);
    }
    addLayerButton.setEnabled(visibleLayerCount < Sf2Engine::layerCount);
    addAndMakeVisible(keyboard);
    keyboard.setVisible(virtualKeyboardVisible && !padStripVisible);
    classicProcessor.keyboardState.addListener(this);

    addAndMakeVisible(activationPanel);
    activationBackdrop.setColour(juce::Label::backgroundColourId, juce::Colour(0xff07131c));
    activationPanel.addAndMakeVisible(activationBackdrop);
    activationTitle.setText("LICENCA CLASSIC PLAYER", juce::dontSendNotification);
    activationTitle.setFont(juce::FontOptions(24.0f, juce::Font::bold));
    activationTitle.setJustificationType(juce::Justification::centred);
    activationPanel.addAndMakeVisible(activationTitle);
    activationHelp.setText("Entre com o e-mail e a senha da sua conta para liberar este computador.", juce::dontSendNotification);
    activationHelp.setJustificationType(juce::Justification::centred);
    activationPanel.addAndMakeVisible(activationHelp);
    activationEmail.setMultiLine(false);
    activationEmail.setTextToShowWhenEmpty("E-mail", juce::Colours::grey);
    activationEmail.setInputRestrictions(190, {});
    activationPanel.addAndMakeVisible(activationEmail);
    activationPassword.setMultiLine(false);
    activationPassword.setPasswordCharacter('*');
    activationPassword.setTextToShowWhenEmpty("Senha", juce::Colours::grey);
    activationPanel.addAndMakeVisible(activationPassword);
    activationButton.onClick = [this] { activate(); };
    flatButton(activationButton);
    activationPanel.addAndMakeVisible(activationButton);
    activationStatus.setJustificationType(juce::Justification::centred);
    activationStatus.setColour(juce::Label::textColourId, juce::Colours::salmon);
    activationPanel.addAndMakeVisible(activationStatus);
    activationPanel.setVisible(!classicProcessor.isActivated());
    activationPanel.toFront(false);
    if (activationPanel.isVisible()) languageSelector.toFront(false);
    
        if (shouldValidateOnlineSession)
            validateStoredOnlineSession();

    // Scale one complete interface, including text and hit testing, rather
    // than squeezing individual faders when the usable desktop is smaller.
    const auto interfaceChildren = getChildren();
    for (auto* child : interfaceChildren)
        interfaceCanvas.addChildComponent(child);
    addAndMakeVisible(interfaceCanvas);

    // setSize() invokes resized() immediately. All layer strips must exist
    // before that callback can lay them out.
    setResizable(true, true);
    // Fit inside the usable desktop area (menu bar and Dock excluded).  The
    // standalone window adds its own title bar around this component, so keep
    // a small vertical allowance as well.
    setResizeLimits(800, 480, 1920, 1080);
    const auto display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const auto available = display != nullptr ? display->userBounds.toNearestInt()
                                               : juce::Rectangle<int>(0, 0, 1366, 768);
    const auto initialWidth = juce::roundToInt(static_cast<float>(available.getWidth()) * 0.96f);
    const auto initialHeight = juce::roundToInt(static_cast<float>(available.getHeight()) * 0.88f);
    const auto maximumWidth = juce::jmax(800, juce::jmin(1920, available.getWidth() - 12));
    const auto maximumHeight = juce::jmax(480, juce::jmin(1080, available.getHeight() - 48));
    auto width = juce::jlimit(800, maximumWidth, juce::jmin(1600, initialWidth));
    auto height = juce::jlimit(480, maximumHeight, juce::jmin(900, initialHeight));
#if JucePlugin_Build_Standalone
    const auto savedSize = readStandaloneWindowSize();
    if (savedSize.x > 0 && savedSize.y > 0)
    {
        // The title bar sits outside the editor. Keep a restored window usable
        // when switching to a smaller monitor or changing display scaling.
        width = juce::jlimit(800, maximumWidth, savedSize.x);
        height = juce::jlimit(480, maximumHeight, savedSize.y);
    }
#endif
    setSize(width, height);
    applyUiLanguage();
    startTimerHz(15);
}

// ---- MIDI assignment for sliders that are not APVTS parameters -------------------------
juce::Component* ClassicPlayerAudioProcessorEditor::resolveMidiSlider(juce::Component* source, juce::String& id)
{
    juce::Slider* slider = nullptr;
    for (auto* c = source; c != nullptr; c = c->getParentComponent())
    {
        // The + and - buttons of the transpose control are separate assignments (one step per press).
        if (auto* button = dynamic_cast<juce::Button*>(c); button != nullptr && button->getParentComponent() == &transposeSlider)
        {
            const auto label = button->getButtonText().trim();
            if (label == "+") { id = "pk:transpose:up"; return button; }
            if (label == "-" || label == juce::String::fromUTF8("\xe2\x88\x92")) { id = "pk:transpose:down"; return button; }
        }
        if (c->getProperties().contains("midiDedicated")) return nullptr;
        if (auto* candidate = dynamic_cast<juce::Slider*>(c)) { slider = candidate; break; }
    }
    if (slider == nullptr || !slider->isEnabled()) return nullptr;
    {
        const auto& props = slider->getProperties();
        if (props.contains("midiDedicated")) return nullptr;
        const auto key = props.getWithDefault("midiKey", juce::var()).toString();
        if (key.isNotEmpty()) { id = key; uiMidiSliders[id] = slider; return slider; }
        auto parameter = props.getWithDefault("midiParameter",
            props.getWithDefault("conceptParameter", juce::var())).toString();
        if (parameter.isNotEmpty()) { id = parameter; return slider; }
    }
    id = autoMidiKey(*slider);
    uiMidiSliders[id] = slider;
    return slider;
}

juce::String ClassicPlayerAudioProcessorEditor::autoMidiKey(juce::Component& slider)
{
    juce::String path;
    juce::String anchor = "main";
    int layer = -1;
    for (auto* c = &slider; c != nullptr; c = c->getParentComponent())
    {
        if (auto* window = dynamic_cast<LayerEditorWindow*>(c))
        {
            anchor = "W" + window->title().retainCharacters("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
            if (layer < 0) layer = window->midiLayer;
            break;
        }
        if (auto* strip = dynamic_cast<LayerStrip*>(c)) { layer = strip->layerNumber(); anchor = "S"; break; }
        if (auto* pads = dynamic_cast<DrumPadPanel*>(c)) { layer = pads->layerNumber(); anchor = "P"; break; }
        if (auto* parent = c->getParentComponent())
            path = juce::String(parent->getIndexOfChildComponent(c)) + (path.isEmpty() ? "" : ".") + path;
    }
    return "ui:" + anchor + "/L" + juce::String(layer) + "/" + path;
}

void ClassicPlayerAudioProcessorEditor::uiMidiMapLoad()
{
    uiMidiMap.clear();
    for (const auto& entry : juce::StringArray::fromTokens(classicProcessor.uiMidiMapString(), ";", ""))
    {
        const auto eq = entry.lastIndexOfChar('=');
        const auto colon = entry.lastIndexOfChar(':');
        if (eq <= 0 || colon <= eq) continue;
        uiMidiMap[entry.substring(0, eq)] = { juce::jlimit(-1, 119, entry.substring(eq + 1, colon).getIntValue()),
                                              juce::jlimit(-1, 16, entry.substring(colon + 1).getIntValue()) };
    }
    uiMidiSeenRevision = classicProcessor.uiMidiMapRevision();
    classicProcessor.setUiMidiWanted(!uiMidiMap.empty());
}

void ClassicPlayerAudioProcessorEditor::uiMidiMapSave()
{
    juce::String text;
    for (const auto& item : uiMidiMap)
        text << item.first << "=" << item.second.first << ":" << item.second.second << ";";
    classicProcessor.setUiMidiMapString(text);
    uiMidiSeenRevision = classicProcessor.uiMidiMapRevision();
    classicProcessor.setUiMidiWanted(!uiMidiMap.empty());
}

void ClassicPlayerAudioProcessorEditor::collectMidiSliders(juce::Component& root)
{
    if (auto* slider = dynamic_cast<juce::Slider*>(&root))
    {
        if (slider->getProperties().contains("midiKey"))
            uiMidiSliders[slider->getProperties()["midiKey"].toString()] = slider;
        else if (!slider->getProperties().contains("midiDedicated")
            && !slider->getProperties().contains("midiParameter")
            && !slider->getProperties().contains("conceptParameter"))
            uiMidiSliders[autoMidiKey(*slider)] = slider;
        return;
    }
    for (auto* child : root.getChildren())
        collectMidiSliders(*child);
}

static const juce::String kMidHudDot = juce::String::fromUTF8(" \xc2\xb7 ");
static const juce::String kMidHudArrow = juce::String::fromUTF8("  \xe2\x86\x92  ");

static juce::String hudTr(const char* pt, const char* en, const char* es)
{
    const auto language = activeUiLanguage.load();
    return juce::String::fromUTF8(language == 1 ? en : language == 2 ? es : pt);
}

static juce::String uiMidiDisplayName(const juce::String& key, juce::Slider* slider)
{
    const auto parts = juce::StringArray::fromTokens(key, ":", "");
    const auto layerText = [&] { return hudTr("Camada ", "Layer ", "Capa ") + juce::String(parts[2].getIntValue() + 1); };
    if (parts.size() >= 3 && parts[0] == "pk")
    {
        if (parts[1] == "strip") return hudTr("Pads cont\xc3\xadnuos", "Continuous pads", "Pads continuos") + kMidHudDot
                                                  + (parts[2] == "vol" ? hudTr("Volume", "Volume", "Volumen") : parts[2] == "cut" ? juce::String("Cutoff") : parts[2]);
        if (parts[1] == "transpose") return juce::String("TRANSPOSE") + (parts[2] == "up" ? " +" : parts[2] == "down" ? juce::String::fromUTF8(" \xe2\x88\x92") : juce::String());
        if (parts[1] == "pad") return "Pad " + juce::String(parts[2].getIntValue() + 1) + kMidHudDot + hudTr("Volume", "Volume", "Volumen");
        const auto field = parts.size() >= 4 ? parts[3] : juce::String();
        if (parts[1] == "hpf") return layerText() + kMidHudDot + hudTr("Filtro grave (HPF)", "Low cut (HPF)", "Filtro de graves (HPF)");
        if (parts[1] == "lpf") return layerText() + kMidHudDot + "Cutoff (LPF)";
        if (parts[1] == "nfx")
        {
            static const char* const keys[] = { "tremoloRate", "tremoloMix", "delayBpm", "delayFeedback", "delayMix", "flangerRate", "flangerMix", "chorusRate", "chorusMix" };
            static const char* const pt[] = { "Tremolo velocidade", "Tremolo mix", "Delay tempo (BPM)", "Delay feedback", "Delay mix", "Flanger velocidade", "Flanger mix", "Chorus velocidade", "Chorus mix" };
            static const char* const en[] = { "Tremolo rate", "Tremolo mix", "Delay tempo (BPM)", "Delay feedback", "Delay mix", "Flanger rate", "Flanger mix", "Chorus rate", "Chorus mix" };
            static const char* const es[] = { "Tremolo velocidad", "Tremolo mix", "Delay tempo (BPM)", "Delay feedback", "Delay mix", "Flanger velocidad", "Flanger mix", "Chorus velocidad", "Chorus mix" };
            for (int i = 0; i < 9; ++i) if (field == keys[i]) return layerText() + kMidHudDot + hudTr(pt[i], en[i], es[i]);
        }
        if (parts[1] == "vel")
        {
            if (field == "floor") return layerText() + kMidHudDot + hudTr("Velocity piso do timbre", "Velocity timbre floor", "Velocity piso del timbre");
            if (field == "min") return layerText() + kMidHudDot + hudTr("Velocity m\xc3\xadnima", "Velocity minimum", "Velocity m\xc3\xadnima");
            if (field == "max") return layerText() + kMidHudDot + hudTr("Velocity m\xc3\xa1xima", "Velocity maximum", "Velocity m\xc3\xa1xima");
            if (field == "slope") return layerText() + kMidHudDot + hudTr("Velocity curva", "Velocity slope", "Velocity curva");
        }
        if (parts[1] == "ana")
        {
            static const char* const names[] = { "Osc 1 n\xc3\xadvel", "Osc 2 n\xc3\xadvel", "Osc 3 n\xc3\xadvel", "Osc 2 semitons", "Osc 3 semitons", "Ru\xc3\xad" "do", "Cutoff", "Resson\xc3\xa2ncia",
                "Env. filtro quantidade", "Ataque", "Decay", "Sustain", "Release", "LFO velocidade", "LFO \xe2\x86\x92 pitch", "LFO \xe2\x86\x92 filtro", "Drive", "Keytracking",
                "Mod wheel \xe2\x86\x92 filtro", "Osc 1 semitons", "Glide", "Filtro ataque", "Filtro decay", "Filtro sustain" };
            const auto index = field.getIntValue();
            if (juce::isPositiveAndBelow(index, 24)) return layerText() + kMidHudDot + "Analog " + juce::String::fromUTF8(names[index]);
        }
        if (parts[1] == "ham")
        {
            if (field.startsWith("bar")) return layerText() + kMidHudDot + hudTr("Drawbar ", "Drawbar ", "Drawbar ") + juce::String(field.substring(3).getIntValue() + 1);
            if (field == "click") return layerText() + kMidHudDot + "Click";
            if (field == "leakage") return layerText() + kMidHudDot + hudTr("Vazamento", "Leakage", "Fuga");
            if (field == "drive") return layerText() + kMidHudDot + "Drive";
            if (field == "level") return layerText() + kMidHudDot + hudTr("N\xc3\xadvel", "Level", "Nivel");
        }
        return layerText() + kMidHudDot + parts[1] + (field.isEmpty() ? juce::String() : " " + field);
    }
    if (slider != nullptr)
    {
        // Auto-generated keys carry no name: use the caption printed next to the knob (the closest label above or
        // to the left of it, as the screen shows them) and the layer number from the key ("ui:S/L2/...").
        juce::String caption = slider->getName();
        if (caption.isEmpty())
        {
            const auto box = slider->getScreenBounds();
            int best = 100000;
            for (auto* scope = slider->getParentComponent(); scope != nullptr && scope != slider->getTopLevelComponent();
                 scope = scope->getParentComponent())
            {
                for (auto* child : scope->getChildren())
                {
                    auto* label = dynamic_cast<juce::Label*>(child);
                    if (label == nullptr || !label->isShowing() || label->getText().trim().isEmpty()) continue;
                    const auto lb = label->getScreenBounds();
                    const auto overlapX = juce::jmin(lb.getRight(), box.getRight()) - juce::jmax(lb.getX(), box.getX());
                    const auto overlapY = juce::jmin(lb.getBottom(), box.getBottom()) - juce::jmax(lb.getY(), box.getY());
                    int distance = 100000;
                    if (overlapX > juce::jmin(lb.getWidth(), box.getWidth()) / 3 && lb.getBottom() <= box.getY() + 4)
                        distance = box.getY() - lb.getBottom();                 // caption above the knob
                    else if (overlapY > juce::jmin(lb.getHeight(), box.getHeight()) / 2 && lb.getRight() <= box.getX() + 4)
                        distance = box.getX() - lb.getRight() + 200;            // caption to the left, less likely
                    if (distance < best && distance < 90 + 200) { best = distance; caption = label->getText(); }
                }
                if (best < 100000) break;
            }
        }
        if (caption.isEmpty())
        {
            // Knobs laid out as (label, knob) pairs: the label added just before the slider names it, wherever it is drawn.
            if (auto* parent = slider->getParentComponent())
                for (int i = parent->getIndexOfChildComponent(slider) - 1; i >= 0 && i >= parent->getIndexOfChildComponent(slider) - 2; --i)
                    if (auto* label = dynamic_cast<juce::Label*>(parent->getChildComponent(i)))
                        if (label->getText().trim().isNotEmpty()) { caption = label->getText(); break; }
        }
        if (caption.isNotEmpty()) caption = localizedUiText(caption.trim(), activeUiLanguage.load());
        if (caption.isNotEmpty())
            for (auto* c = slider->getParentComponent(); c != nullptr; c = c->getParentComponent())
                if (auto* dock = dynamic_cast<InspectorDock*>(c))
                {
                    const auto heading = dock->headingText();
                    if (heading.isNotEmpty() && !caption.startsWithIgnoreCase(heading)) caption = heading + kMidHudDot + caption;
                    break;
                }
        if (caption.isEmpty() && slider->getTooltip().isNotEmpty())
            caption = slider->getTooltip().upToFirstOccurrenceOf(".", false, false);
        if (caption.isNotEmpty())
        {
            const auto layerToken = key.fromFirstOccurrenceOf("/L", false, false).upToFirstOccurrenceOf("/", false, false);
            if (key.startsWith("ui:") && layerToken.containsOnly("0123456789") && layerToken.isNotEmpty())
                return hudTr("Camada ", "Layer ", "Capa ") + juce::String(layerToken.getIntValue() + 1) + kMidHudDot + caption;
            return caption;
        }
    }
    return hudTr("Controle ", "Control ", "Control ") + key.fromLastOccurrenceOf("/", false, false);
}

static juce::String processorMappingName(const juce::String& token)
{
    if (token == "master") return hudTr("Volume master", "Master volume", "Volumen master");
    if (token == "panic") return hudTr("P\xc3\xa2nico", "Panic", "P\xc3\xa1nico");
    if (token.startsWith("eq:"))
    {
        const auto band = token.fromFirstOccurrenceOf(":", false, false).getIntValue();
        const auto name = band == 0 ? hudTr("graves", "low", "graves") : band == 1 ? hudTr("m\xc3\xa9" "dios", "mid", "medios") : hudTr("agudos", "high", "agudos");
        return hudTr("EQ master ", "Master EQ ", "EQ master ") + name;
    }
    if (token.startsWith("param:")) return token.fromFirstOccurrenceOf(":", false, false);
    if (token.startsWith("layer:"))
    {
        const auto parts = juce::StringArray::fromTokens(token, ":", "");
        const auto target = parts[2].getIntValue();
        static const char* const pt[] = { "Volume", "Cutoff", "Reverb", "Compressor", "Release", "Mute", "Liga/desliga", "Pan", "Timbre anterior", "Pr\xc3\xb3ximo timbre" };
        static const char* const en[] = { "Volume", "Cutoff", "Reverb", "Compressor", "Release", "Mute", "On/off", "Pan", "Previous sound", "Next sound" };
        static const char* const es[] = { "Volumen", "Cutoff", "Reverb", "Compresor", "Release", "Mute", "Encender/apagar", "Pan", "Sonido anterior", "Sonido siguiente" };
        static_assert(std::size(pt) == (size_t) ClassicPlayerAudioProcessor::LearnTarget::count);
        const auto index = juce::jlimit(0, (int) std::size(pt) - 1, target);
        return hudTr("Camada ", "Layer ", "Capa ") + juce::String(parts[1].getIntValue() + 1) + kMidHudDot + hudTr(pt[index], en[index], es[index]);
    }
    return token;
}

void ClassicPlayerAudioProcessorEditor::drainUiMidi()
{
    if (uiMidiSeenRevision != classicProcessor.uiMidiMapRevision()) uiMidiMapLoad();
    int cc, channel, value;
    while (classicProcessor.popRawCC(cc, channel, value))
    {
        if (uiMidiLearnKey.isNotEmpty())
        {
            for (auto it = uiMidiMap.begin(); it != uiMidiMap.end();)
                it = (it->second.first == cc && it->first != uiMidiLearnKey) ? uiMidiMap.erase(it) : std::next(it);
            uiMidiMap[uiMidiLearnKey] = { cc, channel };
            uiMidiLearnKey = {};
            classicProcessor.setUiMidiLearnActive(false);
            uiMidiMapSave();
            int a, b, c;
            while (classicProcessor.popRawCC(a, b, c)) {}
            return;
        }
        {
            // One line per distinct CC/channel seen, so the log shows every control that arrives (and whether it
            // matched a mapped knob) instead of the first ten messages only.
            static std::set<int> reported;
            const auto code = cc * 32 + channel;
            if (reported.size() < 80 && reported.insert(code).second)
            {
                juce::String hits;
                for (const auto& item : uiMidiMap)
                    if (item.second.first == cc && (item.second.second <= 0 || item.second.second == channel))
                        hits << item.first << " ";
                classicProcessor.midiDiagnostic("CC " + juce::String(cc) + " canal " + juce::String(channel)
                    + (hits.isEmpty() ? juce::String(" nao corresponde a nenhum controle mapeado da interface")
                                      : " mapeado em " + hits + "| valor " + juce::String(value)));
            }
        }
        bool hudShown = false;
        const auto hudDetail = [&] { return "CC " + juce::String(cc) + kMidHudDot + hudTr("canal ", "channel ", "canal ") + juce::String(channel)
                                          + kMidHudDot + hudTr("valor ", "value ", "valor ") + juce::String(value)
                                          + "  (" + juce::String(juce::roundToInt(value * 100.0f / 127.0f)) + "%)"; };
        for (const auto& item : uiMidiMap)
        {
            if (item.second.first != cc || (item.second.second > 0 && item.second.second != channel)) continue;
            auto found = uiMidiSliders.find(item.first);
            if ((found == uiMidiSliders.end() || found->second == nullptr)
                && !item.first.startsWith("pk:")
                && juce::Time::getMillisecondCounterHiRes() - uiMidiLastScan > 750.0)
            {
                // The panel holding this slider was reopened: find the new instance.
                uiMidiLastScan = juce::Time::getMillisecondCounterHiRes();
                auto& desktop = juce::Desktop::getInstance();
                for (int i = 0; i < desktop.getNumComponents(); ++i)
                    if (auto* top = desktop.getComponent(i)) collectMidiSliders(*top);
                found = uiMidiSliders.find(item.first);
            }
            if (found == uiMidiSliders.end() || found->second == nullptr)
            {
                if (item.first.startsWith("pk:"))
                {
                    classicProcessor.applyUiMidiTarget(item.first, value / 127.0f);
                    if (item.first.startsWith("pk:transpose:") && !item.first.endsWith(":0"))
                    {
                        // Button steps: show the resulting value, and stay quiet on release.
                        if (value >= 64)
                        {
                            const auto semitones = classicProcessor.globalTransposeSemitones();
                            midiHud.show("TRANSPOSE " + juce::String(semitones > 0 ? "+" : "") + juce::String(semitones),
                                         "CC " + juce::String(cc) + kMidHudDot + hudTr("canal ", "channel ", "canal ") + juce::String(channel)
                                         + kMidHudDot + (item.first.endsWith(":up") ? "+1" : juce::String::fromUTF8("\xe2\x88\x92" "1")));
                        }
                    }
                    else
                        midiHud.show(uiMidiDisplayName(item.first, nullptr), hudDetail());
                    hudShown = true;
                }
                continue;
            }
            auto& slider = *found->second;
            slider.setValue(slider.proportionOfLengthToValue(juce::jlimit(0.0, 1.0, value / 127.0)),
                            juce::sendNotificationSync);
            midiHud.show(uiMidiDisplayName(item.first, &slider),
                         "CC " + juce::String(cc) + kMidHudDot + hudTr("canal ", "channel ", "canal ") + juce::String(channel) + kMidHudDot + hudTr("valor ", "value ", "valor ")
                         + juce::String(value) + kMidHudArrow + slider.getTextFromValue(slider.getValue())
                         + slider.getTextValueSuffix());
            hudShown = true;
        }
        if (!hudShown && cc != 64 && cc < 120)
        {
            // Controls mapped on the processor side (layer volume/cutoff/..., master, EQ, panic, plugin parameters).
            const auto tokens = classicProcessor.describeMappedCC(cc, channel);
            if (!tokens.isEmpty())
            {
                juce::StringArray names;
                for (const auto& token : tokens) names.add(processorMappingName(token));
                midiHud.show(names.joinIntoString(" + "), hudDetail());
            }
            else
                midiHud.show(hudTr("CC sem fun\xc3\xa7\xc3\xa3o atribu\xc3\xad" "da", "CC with no assigned function", "CC sin funci\xc3\xb3n asignada"), hudDetail());
        }
    }
}

ClassicPlayerAudioProcessorEditor::~ClassicPlayerAudioProcessorEditor()
{
    backupJobs.removeAllJobs(true, -1);
    parameterMidiMenu.reset();
    classicProcessor.setUiEditorDraining(false);
    classicProcessor.setUiMidiLearnActive(false);
    classicProcessor.setUiHudWanted(false);
    classicProcessor.setSpectrumCaptureEnabled(false);
    ++liveSetSwitchGeneration;
    classicProcessor.cancelLiveSetFade();
#if JucePlugin_Build_Standalone
    writeStandaloneWindowSize(getWidth(), getHeight());
#endif
    stopTimer();
    cancelPendingUpdate();
    classicProcessor.keyboardState.removeListener(this);
    setLookAndFeel(nullptr);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showAnalogSynthEditor()
{
    if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::analog) return;

    auto* dialog = new LayerEditorWindow(
        "Classic Keys Analog", "Selecione o preset desta camada.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);

    // The Analog layer intentionally follows the compact DX7 editor: one
    // preset selector, routing, shared layer controls and MIDI learn.  The
    // oscillator controls remain implemented in the engine but are not exposed
    // in this window, avoiding a second, oversized editor layout.
    const auto actionWidth = editorContentWidth(this, 1100);
    auto* controls = new AnalogSynthEditorPanel(processor.analogSynthConfig(index), index);
    auto* routing = new LayerRoutingEditorPanel(processor, index);
    auto* common = createAnalogCommonControls(processor, index).release();
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto* effectButtons = new LayerEffectButtons(
        [safe] { if (safe != nullptr) safe->showReverbEditor(); },
        [safe] { if (safe != nullptr) safe->showCompressorEditor(); }, {},
        [safe] { if (safe != nullptr) safe->showEqEditor(); });
    auto* midiPanel = new LayerMidiLearnPanel(processor, index);
    midiPanel->getProperties().set("learnPanel", true);

    class CenteredPanel final : public juce::Component
    {
    public:
        CenteredPanel(juce::Component* child, int preferredWidth, int preferredHeight)
            : content(child), width(preferredWidth)
        {
            owned.add(child);
            addAndMakeVisible(child);
            setSize(preferredWidth, preferredHeight);
        }
        void resized() override
        {
            content->setBounds(getLocalBounds().withSizeKeepingCentre(
                juce::jmin(width, getWidth()), getHeight()));
        }
    private:
        juce::Component* content;
        int width;
        juce::OwnedArray<juce::Component> owned;
    };

    class TitledPanel final : public juce::Component
    {
    public:
        TitledPanel(juce::Component* controlsToOwn, const juce::String& title, int width, int height)
            : content(controlsToOwn)
        {
            heading.setText(localizedUiText(title, activeUiLanguage.load()), juce::dontSendNotification);
            heading.setFont(juce::FontOptions(14.0f, juce::Font::bold));
            heading.setColour(juce::Label::textColourId, juce::Colour(text));
            addAndMakeVisible(heading); addAndMakeVisible(*content); setSize(width, height);
        }
        void resized() override
        {
            auto area = getLocalBounds().reduced(8, 5);
            heading.setBounds(area.removeFromTop(26));
            area.removeFromTop(3); content->setBounds(area);
        }
        void paint(juce::Graphics& g) override
        {
            paintControlCard(g, getLocalBounds().toFloat().reduced(1.0f));
            g.setColour(juce::Colour(paletteLine));
            g.drawHorizontalLine(32, 12.0f, (float)getWidth() - 12.0f);
        }
    private:
        std::unique_ptr<juce::Component> content;
        juce::Label heading;
    };
    dialog->addCustomComponent(new CenteredPanel(controls, juce::jmin(actionWidth, 940), 336));
    dialog->addCustomComponent(new CenteredPanel(new LayerPresetFilePanel(
        [safe] { if (safe != nullptr) safe->saveLayerPreset(); },
        [safe] { if (safe != nullptr) safe->loadLayerPreset(); }), actionWidth, 40));
    dialog->addCustomComponent(new TitledPanel(routing, "PARAMETROS GERAIS", actionWidth, 200));
    dialog->addCustomComponent(new CenteredPanel(new LayerInputOptionsPanel(processor, index), actionWidth, 40));
    dialog->addCustomComponent(new TitledPanel(common, "CONTROLES DA CAMADA", actionWidth, 160));
    dialog->addCustomComponent(new SideBySideEditorPanel(effectButtons, midiPanel, actionWidth, 54));
    controls->onConfigChanged = [safe](const AnalogSynthEngine::Config& config)
    {
        if (safe != nullptr) safe->processor.setAnalogSynthConfig(safe->index, config);
    };
    controls->onPresetChanged = [safe](const AnalogSynthEngine::Config& config)
    {
        if (safe != nullptr)
        {
            safe->processor.setLayerReleaseControl(safe->index, 0.0f);
            safe->processor.resetAnalogSynthVoices(safe->index);
            auto factoryConfig = config;
            factoryConfig.routing.release = 0.0f;
            safe->processor.setAnalogSynthConfig(safe->index, factoryConfig);
        }
    };
    if (dockAlertPanels(dockCallback, dialog, layerTitle.getText(), 930, { 0, 0, 2, 2, 0, 3 })) return;
    dialog->setSize(actionWidth + 52, 980);
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int)
        {
            if (safe == nullptr) return;
            // Edits are already live. Closing must never replay stale UI values.
            safe->refresh();
        }), true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showDx7Editor()
{
    if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::dx7) return;
    const auto prefix = "layer" + juce::String(index + 1);
    auto* dialog = new LayerEditorWindow(
        "DX7", "Selecione o banco e o timbre desta camada.", juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = index;
    dialog->setLookAndFeel(&classicLookAndFeel);
    const auto actionWidth = editorContentWidth(this, 1100);
    auto* dx7Panel = new Dx7EditorPanel(processor, index);
    auto* routingPanel = new LayerRoutingEditorPanel(processor, index);
    dx7Panel->setSize(actionWidth, Dx7EditorPanel::preferredHeight);
    routingPanel->useDx7Layout();
    auto valueOf = [this, prefix](const juce::String& suffix, float fallback)
    {
        if (auto* value = processor.parameters.getRawParameterValue(prefix + suffix)) return value->load();
        return fallback;
    };
    auto* common = new KnobEditorPanel({
        { "VOLUME", valueOf("Gain", 80.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "ATTACK", valueOf("Attack", 5.0f), 0.0f, 100.0f, 0.1f, 1 },
        { "RELEASE", valueOf("Release", 50.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "CUTOFF", valueOf("Cutoff", 100.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "REVERB", valueOf("Reverb", 0.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "COMP", valueOf("Comp", 0.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "CHORUS", valueOf("Dx7Chorus", 20.0f), 0.0f, 100.0f, 1.0f, 0 },
        { "GAIN MOTOR dB", valueOf("PreGainDb", 0.0f), -18.0f, 18.0f, 0.1f, 1 }
    }, 4);
    const std::array<const char*, 8> commonParameterSuffixes {
        "Gain", "Attack", "Release", "Cutoff", "Reverb", "Comp", "Dx7Chorus", "PreGainDb"
    };
    for (int control = 0; control < (int) commonParameterSuffixes.size(); ++control)
        common->bindParameter(control, processor.parameters,
                              prefix + commonParameterSuffixes[(size_t) control]);
    common->useDenseGrid(true);
    common->setSize(400, 204);
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto* effectButtons = new LayerEffectButtons(
        [safe] { if (safe != nullptr) safe->showReverbEditor(); },
        [safe] { if (safe != nullptr) safe->showCompressorEditor(); },
        [safe] { if (safe != nullptr) safe->showChorusEditor(); },
        [safe] { if (safe != nullptr) safe->showEqEditor(); });
    auto* midiPanel = new LayerMidiLearnPanel(processor, index);
    midiPanel->getProperties().set("learnPanel", true);

    class CenteredPanel final : public juce::Component
    {
    public:
        CenteredPanel(juce::Component* child, int preferredWidth, int preferredHeight)
            : content(child), width(preferredWidth)
        {
            owned.add(child);
            addAndMakeVisible(child);
            setSize(preferredWidth, preferredHeight);
        }

        void resized() override
        {
            content->setBounds(getLocalBounds().withSizeKeepingCentre(
                juce::jmin(width, getWidth()), getHeight()));
        }

    private:
        juce::Component* content;
        int width;
        juce::OwnedArray<juce::Component> owned;
    };

    dialog->addCustomComponent(new CenteredPanel(dx7Panel, actionWidth, Dx7EditorPanel::preferredHeight));
    dialog->addCustomComponent(new CenteredPanel(new Dx7VoiceEditorPanel(processor, index), actionWidth, 360));
    auto* dynamicsButtons = new LayerDynamicsButtons(
        [safe] { if (safe != nullptr) safe->showAdsrEditor(); },
        [safe] { if (safe != nullptr) safe->showVelocityEditor(); });
    dialog->addCustomComponent(new CenteredPanel(dynamicsButtons, actionWidth, 40));
    dialog->addCustomComponent(new CenteredPanel(new EngineProgramSavePanel(processor, index, "DX7"), actionWidth, 32));
    dialog->addCustomComponent(new CenteredPanel(new LayerPresetFilePanel(
        [safe] { if (safe != nullptr) safe->saveLayerPreset(); },
        [safe] { if (safe != nullptr) safe->loadLayerPreset(); }), actionWidth, 34));
    class ControlDeck final : public juce::Component
    {
    public:
        ControlDeck(juce::Component* routing, juce::Component* controls, int width)
            : general(routing), knobs(controls)
        {
            addAndMakeVisible(*general); addAndMakeVisible(*knobs);
            for (auto* label : { &generalTitle, &controlsTitle })
            {
                label->setFont(juce::FontOptions(14.0f, juce::Font::bold));
                label->setColour(juce::Label::textColourId, juce::Colour(text));
                addAndMakeVisible(*label);
            }
            generalTitle.setText(localizedUiText("PARAMETROS GERAIS", activeUiLanguage.load()), juce::dontSendNotification);
            controlsTitle.setText(localizedUiText("CONTROLES DA CAMADA", activeUiLanguage.load()), juce::dontSendNotification);
            setSize(width, 238);
        }
        void resized() override
        {
            auto area = getLocalBounds().reduced(4);
            left = area.removeFromLeft(area.getWidth() * 3 / 5);
            area.removeFromLeft(10); right = area;
            auto generalArea = left.reduced(6);
            auto controlsArea = right.reduced(6);
            generalTitle.setBounds(generalArea.removeFromTop(26));
            controlsTitle.setBounds(controlsArea.removeFromTop(26));
            general->setBounds(generalArea); knobs->setBounds(controlsArea);
        }
        void paint(juce::Graphics& g) override
        {
            paintControlCard(g, left.toFloat()); paintControlCard(g, right.toFloat());
        }
    private:
        std::unique_ptr<juce::Component> general, knobs;
        juce::Label generalTitle, controlsTitle;
        juce::Rectangle<int> left, right;
    };
    dialog->addCustomComponent(new ControlDeck(routingPanel, common, actionWidth));
    common->setOnValueChange([safe = juce::Component::SafePointer<LayerStrip>(this), common, prefix]
    {
        if (safe == nullptr) return;
        const auto set = [safe, prefix](const juce::String& suffix, float value)
        {
            if (auto* parameter = safe->processor.parameters.getParameter(prefix + suffix))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        set("Gain", common->value(0)); set("Attack", common->value(1));
        set("Release", common->value(2)); set("Cutoff", common->value(3));
        set("Reverb", common->value(4)); set("Comp", common->value(5));
        set("Dx7Chorus", common->value(6));
        set("PreGainDb", common->value(7));
    });
    dialog->addCustomComponent(new CenteredPanel(new LayerInputOptionsPanel(processor, index), actionWidth, 38));
    dialog->addCustomComponent(new SideBySideEditorPanel(effectButtons, midiPanel, actionWidth, 54));
    // Reserve a full row for effect controls and MIDI Learn before the
    // footer so FECHAR cannot cover the reverb Learn button.
    for (int k = 0; k < dialog->getNumCustomComponents(); ++k)
        dialog->getCustomComponent(k)->getProperties().set("dockFit", true);
    if (dockAlertPanels(dockCallback, dialog, layerTitle.getText(), 930, { 0, 0, 1, 0, 0, 0, 2, 3 })) return;
    dialog->setSize(actionWidth + 52, 1020);
    dialog->fitWithinApp(this);
    dialog->fitCustomComponentsVertically();
    // Use AlertWindow's footer button so JUCE reserves a dedicated row below
    // the MIDI Learn panel instead of treating FECHAR as another component.
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe, common, prefix](int)
        {
            if (safe == nullptr) return;
            const auto set = [safe, prefix](const juce::String& suffix, float value)
            {
                if (auto* parameter = safe->processor.parameters.getParameter(prefix + suffix))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
            };
            set("Gain", common->value(0));
            set("Attack", common->value(1));
            set("Release", common->value(2));
            set("Cutoff", common->value(3));
            set("Reverb", common->value(4));
            set("Comp", common->value(5));
            set("Dx7Chorus", common->value(6));
            safe->refresh();
        }), true);
}

class MasterEqLearnPanel final : public juce::Component, private juce::Timer
{
public:
    explicit MasterEqLearnPanel(ClassicPlayerAudioProcessor& p) : processor(p)
    {
        for (int band = 0; band < 3; ++band)
        {
            auto& button = buttons[(size_t) band];
            flatButton(button);
            button.setTooltip("Clique e mova um CC para controlar o ganho. Clique novamente para cancelar; botao direito para excluir o mapeamento.");
            button.onClick = [this, band] { processor.beginMasterEqMidiLearn(band); refresh(); };
            button.onClearMapping = [this, band] { processor.clearMasterEqMidiLearn(band); refresh(); };
            addAndMakeVisible(button);
        }
        setSize(620, 30);
        refresh();
        startTimerHz(12);
    }
    ~MasterEqLearnPanel() override
    {
        stopTimer();
        for (int band = 0; band < 3; ++band)
            if (processor.isMasterEqMidiLearning(band)) processor.beginMasterEqMidiLearn(band);
    }
    void resized() override
    {
        auto area = getLocalBounds();
        const auto width = area.getWidth() / 2;
        for (auto& button : buttons) button.setBounds(area.removeFromLeft(width).reduced(3, 2));
    }
private:
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh()
    {
        static const std::array<const char*, 3> names { "LOW", "MID", "HIGH" };
        for (int band = 0; band < 3; ++band)
        {
            const auto cc = processor.masterEqMidiLearnCC(band);
            const auto channel = processor.masterEqMidiLearnChannel(band);
            buttons[(size_t) band].setButtonText(juce::String(names[(size_t) band]) + " GAIN: "
                + (processor.isMasterEqMidiLearning(band) ? juce::String("MOVA O CC")
                   : cc < 0 ? juce::String("LEARN") : "CC " + juce::String(cc) + " C" + juce::String(channel)));
        }
    }
    ClassicPlayerAudioProcessor& processor;
    std::array<MidiLearnButton, 3> buttons;
};

class MasterEqBypassPanel final : public juce::Component, private juce::Timer
{
public:
    explicit MasterEqBypassPanel(ClassicPlayerAudioProcessor& p) : processor(p)
    {
        flatButton(button);
        button.setClickingTogglesState(true);
        button.onClick = [this]
        {
            processor.setMasterEqEnabled(button.getToggleState());
            refresh();
        };
        addAndMakeVisible(button);
        setSize(520, 36);
        refresh();
        startTimerHz(10);
    }

    ~MasterEqBypassPanel() override { stopTimer(); }
    void resized() override { button.setBounds(getLocalBounds().reduced(3, 2)); }

private:
    void timerCallback() override { if (isShowing()) refresh(); }
    void refresh()
    {
        const auto enabled = processor.masterEqEnabled();
        button.setToggleState(enabled, juce::dontSendNotification);
        button.setButtonText(enabled ? "EQ MASTER: LIGADO" : "EQ MASTER: BYPASS");
    }

    ClassicPlayerAudioProcessor& processor;
    juce::TextButton button;
};

void ClassicPlayerAudioProcessorEditor::showMasterEqEditor()
{
    auto* dialog = new LayerEditorWindow(
        "EQ MASTER", "EQ de cinco estagios: corte baixo, tres bandas e corte alto.",
        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = -1;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto* knobs = new KnobEditorPanel({
        { "LOW CUT Hz", classicProcessor.masterEqValue("masterEqLowCut"), 20.0f, 250.0f, 1.0f, 0 },
        { "LOW GAIN dB", classicProcessor.masterEqValue("masterEqLow"), -12.0f, 12.0f, 0.1f, 1 },
        { "LOW FREQ Hz", classicProcessor.masterEqValue("masterEqLowFrequency"), 40.0f, 400.0f, 1.0f, 0 },
        { "MID GAIN dB", classicProcessor.masterEqValue("masterEqMid"), -12.0f, 12.0f, 0.1f, 1 },
        { "MID FREQ Hz", classicProcessor.masterEqValue("masterEqFrequency"), 200.0f, 6000.0f, 1.0f, 0 },
        { "HIGH GAIN dB", classicProcessor.masterEqValue("masterEqHigh"), -12.0f, 12.0f, 0.1f, 1 },
        { "HIGH FREQ Hz", classicProcessor.masterEqValue("masterEqHighFrequency"), 2000.0f, 16000.0f, 1.0f, 0 },
        { "HIGH CUT Hz", classicProcessor.masterEqValue("masterEqHighCut"), 2000.0f, 20000.0f, 1.0f, 0 }
    }, 4);
    auto* graph = new ParametricEqGraph(classicProcessor, 0, true);
    const std::array<const char*, 8> ids { "masterEqLowCut", "masterEqLow", "masterEqLowFrequency",
        "masterEqMid", "masterEqFrequency", "masterEqHigh", "masterEqHighFrequency", "masterEqHighCut" };
    for (int control = 0; control < 8; ++control)
        knobs->bindParameter(control, classicProcessor.parameters, ids[(size_t) control]);
    knobs->useDenseGrid(true);
    const auto contentWidth = editorContentWidth(this, 1000);
    dialog->addCustomComponent(new CentredEditorPanel(
        new MasterEqBypassPanel(classicProcessor), contentWidth));
    dialog->addCustomComponent(new SideBySideEditorPanel(graph, knobs, contentWidth, 240));
    dialog->addCustomComponent(new MasterEqLearnPanel(classicProcessor));
    dialog->setSize(contentWidth + 52, 452);
    dialog->fitWithinApp(this);
    graph->onPointChanged = [knobs](int band, float frequency, float gain)
    {
        static constexpr std::array<int, 3> frequencyKnobs { 2, 4, 6 };
        static constexpr std::array<int, 3> gainKnobs { 1, 3, 5 };
        knobs->setValue(frequencyKnobs[(size_t) band], frequency);
        knobs->setValue(gainKnobs[(size_t) band], gain);
    };
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe](int) { if (safe != nullptr) safe->repaint(); }), true);
}
void ClassicPlayerAudioProcessorEditor::showMasterLimiterEditor()
{
    auto* dialog = new LayerEditorWindow("LIMITER MASTER", "Protecao da saida master. OUTPUT define o teto em dBFS.",
                                        juce::MessageBoxIconType::NoIcon);
    dialog->midiLayer = -1;
    dialog->setLookAndFeel(&classicLookAndFeel);
    auto& state = classicProcessor.parameters;
    const auto current = [&state](const char* id) { return state.getRawParameterValue(id)->load(); };
    auto* meters = new MasterLimiterMeters(classicProcessor);
    auto* knobs = new KnobEditorPanel({
        { "INPUT dB", current("limiterInput"), -12.0f, 12.0f, 0.1f, 1 },
        { "RELEASE ms", current("limiterRelease"), 10.0f, 500.0f, 1.0f, 0 },
        { "OUTPUT dB", current("limiterCeiling"), -12.0f, 0.0f, 0.1f, 1 }
    }, 3);
    knobs->bindParameter(0, state, "limiterInput");
    knobs->bindParameter(1, state, "limiterRelease");
    knobs->bindParameter(2, state, "limiterCeiling");
    auto* presets = new EffectPresetPanel("PRESET", {
        "Protecao transparente", "Piano suave", "Piano worship", "Piano presente", "Master forte"
    });
    for (int preset = 0; preset < (int) factoryLimiterPresets.size(); ++preset)
    {
        const auto& values = factoryLimiterPresets[(size_t) preset];
        if (std::abs(current("limiterInput") - values[0]) < 0.1f
            && std::abs(current("limiterRelease") - values[1]) < 0.1f
            && std::abs(current("limiterCeiling") - values[2]) < 0.1f)
        {
            presets->setSelectedPreset(preset);
            break;
        }
    }
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    presets->onPresetSelected = [safe](int index)
    {
        if (safe == nullptr) return;
        if (!juce::isPositiveAndBelow(index, 5)) return;
        const char* ids[] = { "limiterInput", "limiterRelease", "limiterCeiling" };
        for (int i = 0; i < 3; ++i)
            if (auto* parameter = safe->classicProcessor.parameters.getParameter(ids[i]))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(factoryLimiterPresets[(size_t) index][(size_t) i]));
    };
    dialog->addCustomComponent(new CentredEditorPanel(meters, 650));
    dialog->addCustomComponent(new CentredEditorPanel(new MasterLimiterToggle(classicProcessor), 650));
    dialog->addCustomComponent(new CentredEditorPanel(knobs, 650));
    dialog->addCustomComponent(new CentredEditorPanel(presets, 650));
    dialog->setSize(720, 550);
    dialog->fitWithinApp(this);
    dialog->enterModalState(true, juce::ModalCallbackFunction::create([](int) {}), true);
}
void ClassicPlayerAudioProcessorEditor::paint(juce::Graphics& g)
{
    // Paint the host-provided editor bounds before applying interface scaling.
    // Some DAW hosts invalidate only the newly exposed area after resize; the
    // unscaled fill prevents those areas from retaining the host's black clear.
    g.fillAll(juce::Colour(background));
    g.addTransform(juce::AffineTransform::scale(interfaceScale));
    if (!flatUi && (activeUiPalette == 5 || activeUiPalette == 6))
        paintBrushedSteel(g, interfaceCanvas.getLocalBounds().toFloat());
    else if (!flatUi && activeUiPalette == 2)
    {
        juce::ColourGradient nordGradient(juce::Colour(0xff7a1127), 0.0f, 0.0f,
                                          juce::Colour(background), (float) interfaceCanvas.getWidth(), (float) interfaceCanvas.getHeight(), false);
        nordGradient.addColour(0.46, juce::Colour(0xff3d0914));
        g.setGradientFill(nordGradient);
        g.fillAll();
    }
    else if (!flatUi && activeUiPalette == 3)
    {
        juce::ColourGradient violetGradient(juce::Colour(0xff351083), 0.0f, 0.0f,
                                            juce::Colour(background), (float) interfaceCanvas.getWidth(), (float) interfaceCanvas.getHeight(), false);
        violetGradient.addColour(0.52, juce::Colour(0xff1c1757));
        g.setGradientFill(violetGradient);
        g.fillAll();
    }
    else
        g.fillAll(juce::Colour(background));
    if (showingLiveSet)
    {
        g.setColour(juce::Colour(paletteLine));
        g.drawHorizontalLine(109, 14.0f, (float)interfaceCanvas.getWidth()-14.0f);
        g.drawRoundedRectangle(juce::Rectangle<float>(14, (float)interfaceCanvas.getHeight()-114, (float)interfaceCanvas.getWidth()-28, 100), 5, 1);
        g.setColour(juce::Colour(text));
        g.setFont(juce::FontOptions(34.0f, juce::Font::bold));
        g.drawText(localizedUiText("LIVE SET", activeUiLanguage.load()), interfaceCanvas.getWidth()/2-130, 12, 260, 56, juce::Justification::centred);
        return;
    }
    if (flatUi)
    {
        g.setColour(juce::Colour(panel));
        g.fillRect(0, 0, interfaceCanvas.getWidth(), 142);
    }
    else
    {
        g.setGradientFill(juce::ColourGradient(juce::Colour(panelLight), 0.0f, 0.0f,
                                               juce::Colour(background), (float) interfaceCanvas.getWidth(), 220.0f, false));
        if (activeUiPalette == 5 || activeUiPalette == 6)
            paintBrushedSteel(g, juce::Rectangle<float>(0, 0, (float) interfaceCanvas.getWidth(), 142));
        else
            g.fillRect(0, 0, interfaceCanvas.getWidth(), 142);
    }
    paintHeaderRibbon(g, { 0.0f, 70.0f, 320.0f, 70.0f });
    paintControlCard(g, { 6.0f, (float) interfaceCanvas.getHeight() - 68.0f,
                          (float) interfaceCanvas.getWidth() - 12.0f, 62.0f });
    g.setColour(juce::Colour(paletteLine));
    g.drawHorizontalLine(141, 18.0f, (float) interfaceCanvas.getWidth() - 18.0f);
    g.drawHorizontalLine(interfaceCanvas.getHeight() - 66, 18.0f, (float) interfaceCanvas.getWidth() - 18.0f);
}

void ClassicPlayerAudioProcessorEditor::resized()
{
    interfaceScale = juce::jmax(0.1f, juce::jmin(1.0f,
        juce::jmin((float) getWidth() / 1440.0f, (float) getHeight() / 900.0f)));
    interfaceCanvas.setBounds(0, 0, juce::roundToInt(getWidth() / interfaceScale),
                             juce::roundToInt(getHeight() / interfaceScale));
    interfaceCanvas.setTransform(juce::AffineTransform::scale(interfaceScale));
    midiHud.setBounds(juce::jmax(0, (getWidth() - 480) / 2), 8, juce::jmin(480, getWidth()), 58);
    midiHud.toFront(false);
    auto area = interfaceCanvas.getLocalBounds().reduced(14);
    auto header = area.removeFromTop(120);
    const bool compactHeader = interfaceCanvas.getWidth() < 1100;
    appIcon.setBounds(header.removeFromLeft(compactHeader ? 58 : 70).reduced(4));
    header.removeFromLeft(5);
    const auto brandWidth = compactHeader ? 164 : juce::jlimit(205, 255, interfaceCanvas.getWidth() / 6);
    auto brand = header.removeFromLeft(brandWidth);
    brand.removeFromTop(16);
    title.setFont(juce::FontOptions(compactHeader ? 18.0f : 25.0f, juce::Font::bold));
    auto brandTitle = brand.removeFromTop(38);
    title.setBounds(brandTitle.removeFromTop(26));
    versionLabel.setBounds(brandTitle);
    subtitle.setBounds(brand.removeFromTop(25)); userLabel.setBounds(brand.removeFromTop(34)); userLabel.setVisible(userLabel.getText().isNotEmpty());

    auto masterArea = header.removeFromRight(compactHeader ? 112 : 136);
    masterMeter.setBounds(masterArea.removeFromRight(13).reduced(0, 6));
    masterLabel.setBounds(masterArea.removeFromTop(17));
    auto masterKnobArea = masterArea.removeFromTop(57);
    master.setBounds(masterKnobArea.reduced(3, 0));
    auto masterActions = masterArea.removeFromTop(20);
    masterLearnButton.setBounds(masterActions.removeFromRight(52).reduced(1, 0));
    masterLimiterButton.setBounds(masterActions.removeFromRight(42).reduced(1, 0));
    masterEqButton.setButtonText("EQ");
    masterEqButton.setBounds(masterActions.reduced(1, 0));
    header.removeFromRight(5);
    const auto rightActionsWidth = compactHeader ? 95
        : juce::jlimit(95, 190, juce::roundToInt(95.0f
            + static_cast<float>(interfaceCanvas.getWidth() - 1100) * 0.23f));
    auto rightActions = header.removeFromRight(rightActionsWidth);
    const auto rightActionHeight = 28;
    if (!showingLiveSet) liveSetButton.setBounds({});
    else liveSetButton.setBounds(rightActions.removeFromTop(rightActionHeight).reduced(1));
    addLayerButton.setBounds(rightActions.removeFromTop(rightActionHeight).reduced(1));
    chordColourButton.setBounds(rightActions.removeFromTop(rightActionHeight).reduced(1));
    keyColourButton.setBounds(rightActions.removeFromTop(rightActionHeight).reduced(1));
    header.removeFromRight(5);

    const auto programActionsWidth = compactHeader ? 124
        : juce::jlimit(124, 260, juce::roundToInt(124.0f
            + static_cast<float>(interfaceCanvas.getWidth() - 1100) * 0.43f));
    auto programActions = header.removeFromRight(programActionsWidth);
    const auto actionWidth = programActions.getWidth() / 2;
    auto actionRow = programActions.removeFromTop(27);
    importProgramButton.setBounds(actionRow.removeFromLeft(actionWidth).reduced(1));
    newProgramButton.setBounds(actionRow.reduced(1));
    actionRow = programActions.removeFromTop(27);
    saveProgramButton.setBounds(actionRow.removeFromLeft(actionWidth).reduced(1));
    deleteProgramButton.setBounds(actionRow.reduced(1));
    actionRow = programActions.removeFromTop(27);
    exportProgramButton.setBounds(actionRow.removeFromLeft(actionWidth).reduced(1));
    accidentalStyleBox.setBounds(actionRow.reduced(1));
    languageSelector.setBounds(programActions.removeFromTop(32).reduced(1));
    languageSelector.setVisible(true);
    header.removeFromRight(5);

    auto displayArea = header.reduced(2, 1);
    auto programSelector = displayArea.removeFromBottom(31).reduced(1);
    programBox.setBounds(programSelector.reduced(1));
    chordCaption.setBounds({});
    chordLabel.setBounds(displayArea.reduced(1));

    area.removeFromTop(12);
    auto footer = area.removeFromBottom(54);
    cpuMeter.setBounds(footer.getX(), footer.getY() + 29, 138, 22);
    auto footerRow = footer.removeFromTop(27);
    auto panicArea = footerRow.removeFromRight(166);
    panicLearnButton.setBounds(panicArea.removeFromRight(78).reduced(1, 0));
    panicButton.setBounds(panicArea.reduced(1, 0));
    midiLearnModeButton.setBounds(footerRow.removeFromRight(124).reduced(2, 0));
    recordingButton.setBounds(footerRow.removeFromLeft(156).reduced(1, 0));
    // Keep the requested order on one row. Let the recording path use only
    // the space left after reserving the remaining controls.
    const auto statusWidth = juce::jlimit(140, 230, footerRow.getWidth() - 1098);
    recordingStatus.setBounds(footerRow.removeFromLeft(statusWidth).reduced(6, 0));
    keyboardVisibilityButton.setBounds({}); // the PALCO / MIXER modes now control the virtual keyboard
    audioMidiSettingsButton.setBounds(footerRow.removeFromLeft(140).reduced(2, 0));
    skinCaption.setBounds(footerRow.removeFromLeft(48).reduced(2, 0));
    skinSelector.setBounds(footerRow.removeFromLeft(150).reduced(2, 0));
    footerRow.removeFromLeft(18);
    updateButton.setBounds(footerRow.removeFromLeft(146).reduced(2, 0));
    backupButton.setBounds(footerRow.removeFromLeft(120).reduced(2, 0));
    sustainPolarityButton.setBounds(footerRow.removeFromLeft(150).reduced(2, 0));
    transposeSlider.setBounds(footerRow.removeFromLeft(170).reduced(2, 0));
    skinSelector.setVisible(true);
    audioMidiSettingsButton.setVisible(!showingLiveSet
        && classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone);
    recordingButton.setVisible(!showingLiveSet);
    recordingStatus.setVisible(!showingLiveSet);
    keyboardVisibilityButton.setVisible(false);

    if (showingLiveSet)
    {
        if (inspectorDock != nullptr) inspectorDock->setVisible(false);
        languageSelector.setVisible(false);
        auto liveArea = interfaceCanvas.getLocalBounds().reduced(14);
        auto liveHeader = liveArea.removeFromTop(96);
        cpuMeter.setBounds(350, 20, 140, 22);
        updateButton.setBounds(350, 48, 140, 22);
        appIcon.setBounds(18, 14, 54, 54);
        title.setBounds(82, 20, 260, 28);
        versionLabel.setBounds(18, 76, 64, 14);
        subtitle.setBounds(82, 48, 260, 16); userLabel.setBounds(82, 65, 260, 30); userLabel.setVisible(userLabel.getText().isNotEmpty());
        auto controls = liveHeader.removeFromRight(370);
        liveSetButton.setBounds(controls.removeFromRight(72).reduced(2,16));
        auto volumeArea = controls.removeFromRight(140).reduced(8,8);
        masterLabel.setBounds(volumeArea.removeFromTop(19));
        master.setBounds(volumeArea);
        liveSettingsButton.setBounds(controls.reduced(4,16));
        liveArea.removeFromTop(8);
        auto banks = liveArea.removeFromTop(46);
        const auto bankWidth = banks.getWidth() / ClassicPlayerAudioProcessor::liveSetBankCount;
        for (int bank = 0; bank < ClassicPlayerAudioProcessor::liveSetBankCount; ++bank)
            liveSetBankButtons[(size_t) bank].setBounds(
                banks.removeFromLeft(bank == ClassicPlayerAudioProcessor::liveSetBankCount - 1
                                     ? banks.getWidth() : bankWidth).reduced(2, 2));

        auto liveFooter = liveArea.removeFromBottom(106).reduced(6, 6);
        auto editArea = liveFooter.removeFromTop(48);
        auto utilities = liveFooter.removeFromBottom(32).reduced(2, 1);
        backupButton.setBounds(utilities.removeFromLeft(112).reduced(1, 0));
        sustainPolarityButton.setBounds(utilities.removeFromLeft(150).reduced(1, 0));
        transposeSlider.setBounds(utilities.removeFromLeft(170).reduced(1, 0));
        auto panicControls = utilities.removeFromRight(178);
        panicLearnButton.setBounds(panicControls.removeFromRight(80).reduced(1, 0));
        panicButton.setBounds(panicControls.reduced(1, 0));
        auto theme = utilities.withSizeKeepingCentre(210, 30);
        skinCaption.setBounds(theme.removeFromLeft(48));
        skinSelector.setBounds(theme.reduced(2, 0));
        editLiveSetButton.setBounds(editArea.removeFromRight(224).reduced(4, 3));
        livePreviousButton.setBounds(editArea.removeFromLeft(155).reduced(2,3));
        liveNextButton.setBounds(editArea.removeFromRight(155).reduced(2,3));
        const auto tileHeight = liveArea.getHeight() / 2;
        const auto tileWidth = liveArea.getWidth() / 4;
        for (int slot = 0; slot < ClassicPlayerAudioProcessor::liveSetSlotsPerBank; ++slot)
        {
            const auto column = slot % 4;
            const auto row = slot / 4;
            auto tile = juce::Rectangle<int>(
                liveArea.getX() + column * tileWidth + 3,
                liveArea.getY() + row * tileHeight + 3,
                tileWidth - 6, tileHeight - 6);
            auto learnArea = editingLiveSet ? tile.removeFromBottom(28) : juce::Rectangle<int>{};
            liveSetSlotButtons[(size_t) slot].setBounds(tile);
            liveSetSlotLearnButtons[(size_t) slot].setBounds(learnArea.reduced(0, 2));
        }
    }
    else
    {
        if (padStripVisible && padStrip != nullptr)
        {
            padStrip->setVisible(true);
            padStrip->setBounds(area.removeFromBottom(112).reduced(0, 4));
            area.removeFromBottom(8);
            keyboard.setBounds({});
        }
        else if (virtualKeyboardVisible)
        {
            if (padStrip != nullptr) padStrip->setVisible(false);
            auto keyboardArea = area.removeFromBottom(112);
            keyboard.setBounds(keyboardArea.reduced(0, 4));
            area.removeFromBottom(8);
        }
        else
        {
            if (padStrip != nullptr) padStrip->setVisible(false);
            keyboard.setBounds({});
        }
        if (inspectorDock != nullptr)
        {
            // Only the selected layer stays on the left; its settings fill the rest.
            const auto selectedType = juce::isPositiveAndBelow(selectedLayer, Sf2Engine::layerCount)
                ? classicProcessor.layerType(selectedLayer) : ClassicPlayerAudioProcessor::LayerType::sf2;
            const bool selectedPads = selectedType == ClassicPlayerAudioProcessor::LayerType::drumPads
                                   || selectedType == ClassicPlayerAudioProcessor::LayerType::continuousPads;
            const int soloWidth = selectedPads ? 420 : 142;
            if (area.getWidth() - soloWidth - 8 >= 400)
            {
                auto left = area.removeFromLeft(soloWidth);
                area.removeFromLeft(8);
                inspectorDock->setBounds(area);
                inspectorDock->setVisible(true);
                area = left;
            }
            else
                inspectorDock->setVisible(false);
        }
        layerViewport.setBounds(area);
        layoutLayerStrips();
    }

    {
        const bool showToggle = !showingLiveSet;
        displayChordButton.setVisible(showToggle);
        displaySpectrumButton.setVisible(showToggle);
        // The chord name goes below the mode buttons that sit on top of the display.
        chordLabel.setBorderSize({ showToggle ? 28 : 1, 5, 1, 5 });
        handleAsyncUpdate(); // refit the font to the space left
        if (showToggle)
        {
            const auto b = chordLabel.getBounds();
            displaySpectrumButton.setBounds(b.getRight() - 88, b.getY() + 5, 84, 22);
            displayChordButton.setBounds(b.getRight() - 88 - 66, b.getY() + 5, 66, 22);
            displayChordButton.toFront(false);
            displaySpectrumButton.toFront(false);
            modeStageButton.setBounds(b.getX() + 4, b.getY() + 5, 62, 22);
            modeMixerButton.setBounds(b.getX() + 4 + 62, b.getY() + 5, 62, 22);
            modeLiveButton.setBounds(b.getX() + 4 + 124, b.getY() + 5, 76, 22);
            modePadsButton.setBounds(b.getX() + 4 + 200, b.getY() + 5, 62, 22);
            for (auto* modeButton : { &modeStageButton, &modeMixerButton, &modeLiveButton, &modePadsButton })
                modeButton->toFront(false);
            refreshDisplayToggle();
        }
        for (auto* modeButton : { &modeStageButton, &modeMixerButton, &modeLiveButton, &modePadsButton })
            modeButton->setVisible(showToggle);
        const bool learnTools = !showingLiveSet;
        midiLearnModeButton.setVisible(learnTools);
        masterLearnButton.setVisible(midiLearnMode && !showingLiveSet);
        panicLearnButton.setVisible(midiLearnMode || showingLiveSet);
    }
    activationPanel.setBounds(interfaceCanvas.getLocalBounds());
    activationBackdrop.setBounds(activationPanel.getLocalBounds());
    if (activationPanel.isVisible())
    {
        activationPanel.toFront(false);
        languageSelector.toFront(false);
    }
    auto activation = activationPanel.getLocalBounds().withSizeKeepingCentre(
        juce::jmin(650, interfaceCanvas.getWidth() - 60), 360);
    activationTitle.setBounds(activation.removeFromTop(58));
    activationHelp.setBounds(activation.removeFromTop(38));
    activation.removeFromTop(12);
    activationEmail.setBounds(activation.removeFromTop(44));
    activation.removeFromTop(10);
    activationPassword.setBounds(activation.removeFromTop(44));
    activation.removeFromTop(14);
    activationButton.setBounds(activation.removeFromTop(44).withSizeKeepingCentre(180, 44));
    activationStatus.setBounds(activation.removeFromTop(38));

    keyboard.setKeyWidth(juce::jmax(11.0f, static_cast<float>(keyboard.getWidth()) / 52.0f));
}

void ClassicPlayerAudioProcessorEditor::dockInspector(int layer, const juce::String& title,
                                                      std::vector<juce::Component*> panels,
                                                      int preferredWidth, bool scaleToFit)
{
    dockPreferredWidth = preferredWidth;
    if (inspectorDock != nullptr && selectedLayer == layer)
    {
        // Clicking the selected strip again closes its inspector.
        for (auto* unused : panels) delete unused;
        closeInspector();
        return;
    }
    selectedLayer = layer;
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
        if (strips[(size_t) i] != nullptr) strips[(size_t) i]->setSelected(i == layer);
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    inspectorDock.reset();
    const auto closeAction = [safe]
    {
        juce::MessageManager::callAsync([safe] { if (safe != nullptr) safe->closeInspector(); });
    };
    if (scaleToFit && panels.size() == 1)
        inspectorDock = std::make_unique<InspectorDock>(title, panels.front(), closeAction);
    else
        inspectorDock = std::make_unique<InspectorDock>(title, std::move(panels), closeAction);
    static_cast<InspectorDock*>(inspectorDock.get())->onTabSelected = [safe, layer](int tab)
    {
        if (safe != nullptr && juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
            && safe->strips[(size_t) layer] != nullptr)
            safe->strips[(size_t) layer]->openTabPage(tab);
    };
    static_cast<InspectorDock*>(inspectorDock.get())->setResetAction([safe, layer]
    {
        if (safe != nullptr && juce::isPositiveAndBelow(layer, Sf2Engine::layerCount)
            && safe->strips[(size_t) layer] != nullptr)
            safe->strips[(size_t) layer]->triggerReset();
    });
    interfaceCanvas.addAndMakeVisible(*inspectorDock);
    applyUiSkinToComponentTree(*inspectorDock, uiPalettes[(size_t) activeUiPalette]);
    applyUiLanguageToComponentTree(*inspectorDock, activeUiLanguage.load());
    static_cast<InspectorDock*>(inspectorDock.get())->setLearnShown(midiLearnMode);
    resized();
    repaint();
}

int ClassicPlayerAudioProcessorEditor::layerStripsWidth() const
{
    constexpr int gap = 8, stripWidth = 142;
    int x = 0;
    const auto count = classicProcessor.activeLayerCount();
    for (int position = 0; position < count; ++position)
    {
        const auto i = classicProcessor.visualLayerAt(position);
        if (!juce::isPositiveAndBelow(i, count)) continue;
        const auto type = classicProcessor.layerType(i);
        const bool pads = type == ClassicPlayerAudioProcessor::LayerType::drumPads
                       || type == ClassicPlayerAudioProcessor::LayerType::continuousPads;
        x += (pads ? juce::jmax(420, stripWidth * 2) : stripWidth) + gap;
    }
    return x;
}

bool ClassicPlayerAudioProcessorEditor::canDockInspector(int minWidth) const
{
    const auto available = interfaceCanvas.getWidth() - 28;
    return !showingLiveSet && available - 142 - 8 >= juce::jmin(minWidth, 400);
}

void ClassicPlayerAudioProcessorEditor::closeInspector()
{
    if (juce::isPositiveAndBelow(selectedLayer, Sf2Engine::layerCount) && strips[(size_t) selectedLayer] != nullptr)
        strips[(size_t) selectedLayer]->refresh();
    selectedLayer = -1;
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
        if (strips[(size_t) i] != nullptr) strips[(size_t) i]->setSelected(false);
    inspectorDock.reset();
    resized();
    repaint();
}

void ClassicPlayerAudioProcessorEditor::checkForUpdates(bool manual)
{
    nextUpdateCheckMs = juce::Time::getMillisecondCounterHiRes() + 6.0 * 60.0 * 60.0 * 1000.0;
    if (updateChecker.start())
    {
        manualUpdateCheck = manual;
        refreshUpdateNotice();
    }
}

void ClassicPlayerAudioProcessorEditor::refreshUpdateNotice()
{
    const bool announce = latestUpdate.available && !updateDismissed;
    setButtonTextIfChanged(updateButton, localizedUiText(updateChecker.isChecking() ? "VERIFICANDO..."
        : announce ? "ATUALIZACAO DISPONIVEL" : "ATUALIZACOES", uiLanguage));
   #if JUCE_ANDROID
    updateButton.setEnabled(false);
   #else
    updateButton.setEnabled(!updateChecker.isChecking());
   #endif
    setButtonColourIfChanged(updateButton, juce::TextButton::buttonColourId,
                             juce::Colour(announce ? onAccent : panelLight));
    setButtonColourIfChanged(updateButton, juce::TextButton::textColourOffId,
                             juce::Colour(announce ? background : text));
    updateButton.setTooltip(latestUpdate.available ? "Classic Player " + latestUpdate.version
        : localizedUiText("ATUALIZACOES", uiLanguage) + juce::String::fromUTF8(" — ") + JucePlugin_VersionString);
    cpuMeter.setTooltip(localizedUiText(juce::String::fromUTF8("Carga do processamento de áudio do Classic Player. 100% indica que o tempo disponível para o buffer foi consumido."), uiLanguage));
}

void ClassicPlayerAudioProcessorEditor::showUpdateDetails()
{
    auto* window = new juce::AlertWindow(localizedUiText("ATUALIZACAO DISPONIVEL", uiLanguage),
        "Classic Player " + latestUpdate.version + "\n\n" + latestUpdate.notes,
        juce::MessageBoxIconType::InfoIcon);
    window->setLookAndFeel(&classicLookAndFeel);
    applyUiSkinToComponentTree(*window, uiPalettes[(size_t) activeUiPalette]);
    window->addButton(localizedUiText("BAIXAR ATUALIZACAO", uiLanguage), 1);
    if (latestUpdate.notesUrl.isNotEmpty())
        window->addButton(localizedUiText("NOTAS DA VERSAO", uiLanguage), 2);
    window->addButton(localizedUiText("MAIS TARDE", uiLanguage), 0,
                      juce::KeyPress(juce::KeyPress::escapeKey));
    const auto download = latestUpdate.downloadUrl;
    const auto notes = latestUpdate.notesUrl;
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    window->enterModalState(true, juce::ModalCallbackFunction::create([safe, download, notes](int selected)
    {
        if (selected == 1) juce::URL(download).launchInDefaultBrowser();
        if (selected == 2) juce::URL(notes).launchInDefaultBrowser();
        if (safe != nullptr && selected == 0)
        {
            safe->updateDismissed = true;
            safe->refreshUpdateNotice();
        }
    }), true);
}

void ClassicPlayerAudioProcessorEditor::setPadStripVisible(bool shouldShow)
{
    padStripVisible = shouldShow;
    classicProcessor.parameters.state.setProperty("uiPadStripVisible", shouldShow, nullptr);
    keyboard.setVisible(virtualKeyboardVisible && !padStripVisible && !showingLiveSet);
    resized();
    refreshDisplayToggle();
}

void ClassicPlayerAudioProcessorEditor::timerCallback()
{
    // Performance files carry the keyboard and chord colors. Apply restored
    // preferences after the processor swaps its ValueTree on load.
    const auto& uiState = classicProcessor.parameters.state;
    const auto savedChordColour = uiState.getProperty("uiChordColour").toString();
    if (savedChordColour.isNotEmpty() && savedChordColour != chordColour.toString())
    {
        chordColour = juce::Colour::fromString(savedChordColour);
        chordLabel.setColour(juce::Label::textColourId, chordColour);
        chordLabel.repaint();
    }
    const auto savedKeyColour = uiState.getProperty("uiKeyColour").toString();
    if (savedKeyColour.isNotEmpty()
        && savedKeyColour != keyboard.findColour(juce::MidiKeyboardComponent::keyDownOverlayColourId).toString())
        keyboard.setActiveColour(juce::Colour::fromString(savedKeyColour));
    // The chord accidental style and the PADS view are part of the performance too.
    if (uiState.hasProperty("uiAccidentalStyle"))
    {
        const int id = juce::jlimit(1, 3, (int) uiState.getProperty("uiAccidentalStyle"));
        if (accidentalStyleBox.getSelectedId() != id)
            accidentalStyleBox.setSelectedId(id, juce::sendNotificationSync);
    }
    if (!showingLiveSet && uiState.hasProperty("uiPadStripVisible"))
    {
        const bool wantPads = (bool) uiState.getProperty("uiPadStripVisible");
        if (wantPads != padStripVisible) setPadStripVisible(wantPads);
    }
    if (!liveSetPreloadStarted)
    {
        liveSetPreloadStarted = true;
        classicProcessor.preloadLiveSetBank(activeLiveSetBank);
    }
    if (chordLabel.spectrumMode && chordLabel.isShowing())
        chordLabel.refreshSpectrum(classicProcessor);
#if JucePlugin_Build_Standalone
    if (!standaloneMidiRoutingAttached && isShowing()
        && ++standaloneMidiRoutingDelayTicks >= 10)
    {
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
        {
            standaloneMidiRoutingAttached = true;
            classicProcessor.attachStandaloneMidiRouting(holder->deviceManager, holder->player);
        }
    }
#endif
    cpuMeter.setUsage(classicProcessor.audioCpuUsagePercent());
    if (++statsTick % 20 == 0)
    {
        const auto mib = processResidentMiB();
        juce::String stats = "CPU: " + juce::String(cpuMeter.peakPercentage()) + "% (pico)";
        if (mib > 0) stats += "   |   RAM: " + juce::String(mib) + " MiB";
        if (classicProcessor.audioGapCount() > 0)
            stats += "\nFalhas de audio: " + juce::String(classicProcessor.audioGapCount())
                   + " (maior pausa " + juce::String(juce::roundToInt(classicProcessor.maxAudioGapMs())) + " ms)";
        cpuMeter.setTooltip(localizedUiText(juce::String::fromUTF8("Carga do processamento de áudio do Classic Player. 100% indica que o tempo disponível para o buffer foi consumido."), uiLanguage)
                            + "\n" + stats);
    }
    ClassicPlayerUpdateChecker::Result updateResult;
    if (updateChecker.takeResult(updateResult))
    {
        latestUpdate = std::move(updateResult);
        updateDismissed = false;
        refreshUpdateNotice();
        if (manualUpdateCheck && latestUpdate.available)
            showUpdateDetails();
        else if (manualUpdateCheck)
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                localizedUiText("ATUALIZACOES", uiLanguage),
                localizedUiText(juce::String::fromUTF8(latestUpdate.succeeded ? "Sua versão está atualizada."
                    : "Não foi possível verificar as atualizações. Tente novamente mais tarde."), uiLanguage));
        manualUpdateCheck = false;
    }
    if (juce::Time::getMillisecondCounterHiRes() >= nextUpdateCheckMs)
        checkForUpdates(false);
    const auto panicCC = classicProcessor.panicMidiLearnCC();
    setButtonTextIfChanged(panicLearnButton, localizedUiText(classicProcessor.isPanicMidiLearning() ? "MOVA O CC"
        : panicCC < 0 ? "LEARN" : "CC " + juce::String(panicCC), activeUiLanguage.load()));
    setButtonColourIfChanged(panicLearnButton, juce::TextButton::buttonColourId,
        classicProcessor.isPanicMidiLearning() ? juce::Colour(yellow)
                                               : panicCC >= 0 ? juce::Colour(0xff1b554e)
                                                              : juce::Colour(panelLight));
    const auto masterCC = classicProcessor.masterMidiLearnCC();
    setButtonTextIfChanged(masterLearnButton, localizedUiText(classicProcessor.isMasterMidiLearning() ? "MOVE CC"
        : masterCC < 0 ? "LEARN" : "CC " + juce::String(masterCC), activeUiLanguage.load()));
    if (showingLiveSet)
        masterLabel.setText(localizedUiText(classicProcessor.isMasterMidiLearning() ? "MOVA UM CC"
            : masterCC < 0 ? "VOLUME" : "VOLUME / CC " + juce::String(masterCC), activeUiLanguage.load()),
            juce::dontSendNotification);
    classicProcessor.consumeMidiControlUpdates();
    classicProcessor.flushParameterMidiUpdates();
    drainUiMidi();
    if (juce::roundToInt(transposeSlider.getValue()) != classicProcessor.globalTransposeSemitones())
        transposeSlider.setValue(classicProcessor.globalTransposeSemitones(), juce::dontSendNotification);
    if (showingLiveSet)
        refreshLiveSetVolumeIndicators();
    if (classicProcessor.consumeLiveSetSlotMidiLearnChanged())
    {
        classicProcessor.saveLiveSetSlotMidiLearnState();
        refreshLiveSet();
    }
    if (const auto requested = classicProcessor.consumeRequestedLiveSetSlot();
        juce::isPositiveAndBelow(requested,
                                 ClassicPlayerAudioProcessor::liveSetBankCount
                                 * ClassicPlayerAudioProcessor::liveSetSlotsPerBank))
    {
        activeLiveSetBank = requested / ClassicPlayerAudioProcessor::liveSetSlotsPerBank;
        activeLiveSetSlot = -1;
        if (!showingLiveSet) showLiveSet(true);
        loadLiveSetSlot(requested % ClassicPlayerAudioProcessor::liveSetSlotsPerBank);
    }
    const auto bundleRevision = classicProcessor.nordBundleProgramRevision();
    if (bundleRevision != nordBundleRevisionSeen)
    {
        nordBundleRevisionSeen = bundleRevision;
        activeLiveSetSlot = -1; loadedLiveSetBank = -1;
        for (auto& strip : strips) if (strip != nullptr) strip->prepareForNewLayer();
        refreshProgramLibrary();
        refreshAfterProgramLoad();
    }
    for (int i = 0; i < classicProcessor.activeLayerCount(); ++i)
    {
        if (strips[(size_t) i] != nullptr)
            strips[(size_t) i]->updateMeter();
    }
    if (++timerTicks >= 15)
    {
        timerTicks = 0;
        const auto activeCount = classicProcessor.activeLayerCount();
        if (displayedLayerCount != activeCount)
        {
            displayedLayerCount = activeCount;
            addLayerButton.setEnabled(activeCount < Sf2Engine::layerCount);
            layoutLayerStrips();
        }
        // A hosted plug-in receives MIDI from its DAW. CoreMIDI enumeration on
        // the message thread can stall the plug-in editor while Ableton repaints.
        if (classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        {
            bool audioSettingsWindowOpen = false;
            const auto topLevelWindowCount = juce::TopLevelWindow::getNumTopLevelWindows();
            for (int windowIndex = 0; windowIndex < topLevelWindowCount; ++windowIndex)
            {
                if (const auto* window = juce::TopLevelWindow::getTopLevelWindow(windowIndex))
                {
                    const auto name = window->getName();
                    if (name.containsIgnoreCase("Audio/MIDI") || name.containsIgnoreCase("Audio MIDI Settings"))
                    {
                        audioSettingsWindowOpen = true;
                        break;
                    }
                }
            }

            if (audioMidiSettingsOpen)
            {
                audioMidiSettingsWindowWasSeen = audioMidiSettingsWindowWasSeen
                    || audioSettingsWindowOpen || topLevelWindowCount > audioMidiSettingsTopLevelCountBefore;
                if (audioMidiSettingsWarmupTicks > 0)
                    --audioMidiSettingsWarmupTicks;
                else if (!audioMidiSettingsWindowWasSeen
                         || (!audioSettingsWindowOpen
                             && topLevelWindowCount <= audioMidiSettingsTopLevelCountBefore))
                {
                    audioMidiSettingsOpen = false;
                    audioMidiSettingsCloseDelayTicks = 2;
                }
            }

            const auto suspendEnumeration = audioMidiSettingsOpen || audioMidiSettingsCloseDelayTicks > 0;
            classicProcessor.setMidiEnumerationSuspended(suspendEnumeration);
            if (!suspendEnumeration)
            {
                const auto devices = classicProcessor.availableMidiDevices();
                classicProcessor.refreshStandaloneMidiInputs(devices);
                for (auto& strip : strips)
                    if (strip != nullptr) strip->refreshMidiDevices(devices);
            }
            else if (!audioMidiSettingsOpen)
                --audioMidiSettingsCloseDelayTicks;
        }
    }
    masterMeter.setLevel(juce::jlimit(0.0f, 1.0f, classicProcessor.limiterOutputLevel()));

    if (classicProcessor.isAudioRecording())
    {
        const auto elapsed = juce::jmax<juce::int64>(0, juce::Time::currentTimeMillis() - recordingStartedAtMs) / 1000;
        recordingStatus.setText(localizedUiText("GRAVANDO " + juce::String(elapsed / 60).paddedLeft('0', 2)
                                + ":" + juce::String(elapsed % 60).paddedLeft('0', 2), activeUiLanguage.load()),
                                juce::dontSendNotification);
        setButtonTextIfChanged(recordingButton, localizedUiText("PARAR", activeUiLanguage.load()));
    }
}

void ClassicPlayerAudioProcessorEditor::handleNoteOn(juce::MidiKeyboardState*, int, int note, float)
{
    if (juce::isPositiveAndBelow(note, 128)) heldNotes[(size_t) note].store(true);
    triggerAsyncUpdate();
}

void ClassicPlayerAudioProcessorEditor::handleNoteOff(juce::MidiKeyboardState*, int, int note, float)
{
    if (juce::isPositiveAndBelow(note, 128)) heldNotes[(size_t) note].store(false);
    triggerAsyncUpdate();
}

void ClassicPlayerAudioProcessorEditor::showBackupMenu()
{
    if (backupBusy) return;
    juce::PopupMenu menu;
    menu.addItem(1, "Importar Backup");
    menu.addItem(2, "Fazer Backup");
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&backupButton), [safe](int result)
    {
        if (safe != nullptr && result != 0) safe->chooseBackupFile(result == 1);
    });
}

void ClassicPlayerAudioProcessorEditor::chooseBackupFile(bool importing)
{
    if (backupBusy) return;
    const auto initial = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Classic-Player-Backup-" + juce::Time::getCurrentTime().formatted("%Y-%m-%d-%H%M%S") + ".zip");
    backupChooser = std::make_unique<juce::FileChooser>(importing ? "Importar Backup" : "Fazer Backup", initial, "*.zip");
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    backupChooser->launchAsync((importing ? juce::FileBrowserComponent::openMode : juce::FileBrowserComponent::saveMode)
        | juce::FileBrowserComponent::canSelectFiles
        | (importing ? 0 : juce::FileBrowserComponent::warnAboutOverwriting),
        [safe, importing](const juce::FileChooser& chooser)
    {
   #if JUCE_ANDROID
        if (safe == nullptr) return;
        const auto selected = importing ? androidChooserInput(chooser) : chooser.getResult().withFileExtension(".zip");
        if (selected == juce::File{}) return;
   #else
        if (safe == nullptr || chooser.getResult() == juce::File{}) return;
        const auto selected = importing ? chooser.getResult() : chooser.getResult().withFileExtension(".zip");
   #endif
        const auto begin = [safe, importing, selected]
        {
            if (safe == nullptr || safe->backupBusy) return;
            auto& processor = safe->classicProcessor;
           #if JucePlugin_Build_Standalone
            if (auto* holder = juce::StandalonePluginHolder::getInstance())
            {
                holder->saveAudioDeviceState(); holder->savePluginState();
                if (auto* settings = dynamic_cast<juce::PropertiesFile*>(holder->settings.get())) settings->saveIfNeeded();
            }
           #endif
            juce::MemoryBlock state;
            processor.getStateInformation(state);
            const auto root = processor.backupDataDirectory();
            juce::PropertiesFile settings(uiLanguageFileOptions()); settings.saveIfNeeded();
            const auto uiSettings = settings.getFile();
            safe->backupBusy = true;
            safe->interfaceCanvas.setEnabled(false);
            safe->backupButton.setEnabled(false); safe->backupButton.setButtonText("BACKUP...");
            safe->backupJobs.addJob([safe, importing, selected, root, uiSettings, state]
            {
                juce::File session;
                auto result = juce::Result::ok();
                try { result = importing ? ClassicBackup::restore(selected, root, uiSettings, session)
                                         : ClassicBackup::create(root, uiSettings, state, selected); }
                catch (...) { result = juce::Result::fail("Falha ao processar backup. Verifique os arquivos e o espaco em disco."); }
                juce::MessageManager::callAsync([safe, importing, selected, root, session, result]() mutable
                {
                    if (safe == nullptr) return;
                    safe->backupBusy = false;
                    safe->interfaceCanvas.setEnabled(true);
                    safe->backupButton.setEnabled(true); safe->backupButton.setButtonText("BACKUP");
                    if (result.wasOk() && importing)
                    {
                        result = safe->classicProcessor.loadProgram(session);
                        safe->refreshAfterProgramLoad();
                        safe->virtualKeyboardVisible = readUiDisplayPreference("uiVirtualKeyboardVisible", true);
                        safe->keyboard.setVisible(safe->virtualKeyboardVisible && !safe->padStripVisible && !safe->showingLiveSet);
                        safe->keyboardVisibilityButton.setButtonText(safe->virtualKeyboardVisible ? "OCULTAR TECLADO" : "MOSTRAR TECLADO");
                        safe->setDisplaySpectrumMode(readUiDisplayPreference("uiDisplaySpectrum", false));
                       #if JucePlugin_Build_Standalone
                        if (auto* holder = juce::StandalonePluginHolder::getInstance())
                            if (auto deviceState = juce::XmlDocument::parse(root.getChildFile("Restored Device Settings.xml")))
                                if (holder->settings != nullptr)
                                {
                                    holder->settings->restoreFromXml(*deviceState);
                                    holder->reloadAudioDeviceState(false, {}, nullptr);
                                    holder->savePluginState();
                                }
                       #endif
                        safe->setUiSkin(readUiSkinPreference(), false);
                        safe->setUiLanguage(readUiLanguagePreference());
                        safe->resized();
                    }
                    juce::AlertWindow::showMessageBoxAsync(result.wasOk() ? juce::MessageBoxIconType::InfoIcon
                                                                                       : juce::MessageBoxIconType::WarningIcon,
                        "Backup Classic Player", result.failed() ? result.getErrorMessage()
                        : importing ? "Backup restaurado. A biblioteca anterior foi preservada na pasta ao lado. Confira os dispositivos de audio/MIDI neste computador."
                                    : "Backup completo salvo em: " + selected.getFullPathName());
                });
            });
        };
        if (!importing) { begin(); return; }
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon, "Importar Backup",
            "A biblioteca e as configuracoes atuais serao substituidas. Uma copia da biblioteca anterior sera preservada. Continuar?",
            "IMPORTAR", "CANCELAR", nullptr, juce::ModalCallbackFunction::create([begin](int answer) { if (answer != 0) begin(); }));
    });
}

void ClassicPlayerAudioProcessorEditor::refreshDisplayToggle()
{
    const bool spectrum = chordLabel.spectrumMode;
    const auto paint = [](juce::TextButton& button, bool on)
    {
        setButtonColourIfChanged(button, juce::TextButton::buttonColourId, juce::Colour(on ? onAccent : panelLight));
        setButtonColourIfChanged(button, juce::TextButton::textColourOffId, juce::Colour(on ? background : text));
    };
    paint(displayChordButton, !spectrum);
    paint(displaySpectrumButton, spectrum);
    paint(modeStageButton, !showingLiveSet && virtualKeyboardVisible && !padStripVisible);
    paint(modeMixerButton, !showingLiveSet && !virtualKeyboardVisible && !padStripVisible);
    paint(modePadsButton, !showingLiveSet && padStripVisible);
    paint(modeLiveButton, showingLiveSet);
    paint(midiLearnModeButton, midiLearnMode);
}

void ClassicPlayerAudioProcessorEditor::refreshMidiLearnMode()
{
    for (auto& strip : strips)
        if (strip != nullptr) strip->setLearnVisible(midiLearnMode);
    if (inspectorDock != nullptr)
        static_cast<InspectorDock*>(inspectorDock.get())->setLearnShown(midiLearnMode);
    refreshDisplayToggle();
    resized();
}

void ClassicPlayerAudioProcessorEditor::setDisplaySpectrumMode(bool enabled)
{
    chordLabel.spectrumMode = enabled;
    refreshDisplayToggle();
    classicProcessor.setSpectrumCaptureEnabled(enabled);
    classicProcessor.parameters.state.setProperty("uiDisplaySpectrum", enabled, nullptr);
    writeUiDisplayPreference("uiDisplaySpectrum", enabled);
    chordLabel.repaint();
    if (!enabled) handleAsyncUpdate();
}

void ClassicPlayerAudioProcessorEditor::ChordDisplay::refreshSpectrum(
    const ClassicPlayerAudioProcessor& processor)
{
    const auto rate = juce::jmax(1.0, processor.spectrumSampleRate());
    const auto revision = processor.spectrumRevision();
    const auto hasNewAudio = revision != lastSpectrumRevision;
    if (std::abs(cachedSampleRate - rate) > 0.5)
    {
        const auto maximumHz = juce::jmin(20000.0, rate * 0.5);
        for (size_t bar = 0; bar < levels.size(); ++bar)
        {
            const auto lowHz = 20.0 * std::pow(maximumHz / 20.0, (double) bar / levels.size());
            const auto highHz = 20.0 * std::pow(maximumHz / 20.0, (double) (bar + 1) / levels.size());
            const auto first = juce::jlimit(1, fftSize / 2, (int) (lowHz * fftSize / rate));
            const auto last = juce::jlimit(first, fftSize / 2, (int) std::ceil(highHz * fftSize / rate));
            firstBins[bar] = first;
            lastBins[bar] = last;
        }
        cachedSampleRate = rate;
    }
    if (hasNewAudio)
    {
        processor.copySpectrumSamples(fftData.data(), fftSize);
        window.multiplyWithWindowingTable(fftData.data(), fftSize);
        std::fill(fftData.begin() + fftSize, fftData.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform(fftData.data());
        bool visibleChange = false;
        for (size_t bar = 0; bar < levels.size(); ++bar)
        {
            const auto oldLevel = levels[bar], oldPeak = peaks[bar];
            float magnitude = 0.0f;
            for (int bin = firstBins[bar]; bin <= lastBins[bar]; ++bin)
                magnitude = juce::jmax(magnitude, fftData[(size_t) bin]);
            const auto db = juce::Decibels::gainToDecibels(magnitude * (2.0f / fftSize), -80.0f);
            const auto target = juce::jlimit(0.0f, 1.0f, (db + 72.0f) / 72.0f);
            levels[bar] += (target - levels[bar]) * (target > levels[bar] ? 0.65f : 0.18f);
            peaks[bar] = juce::jmax(levels[bar], peaks[bar] - 0.015f);
            // Only repaint when a bar moved by at least one pixel-ish step; silence repaints nothing.
            visibleChange = visibleChange || std::abs(levels[bar] - oldLevel) > 0.004f
                                          || std::abs(peaks[bar] - oldPeak) > 0.004f;
        }
        lastSpectrumRevision = revision;
        if (visibleChange) repaint();
        return;
    }

    bool visiblePeakChanged = false;
    for (auto& peak : peaks)
    {
        const auto next = juce::jmax(0.0f, peak - 0.015f);
        visiblePeakChanged = visiblePeakChanged || next < peak;
        peak = next;
    }
    if (visiblePeakChanged) repaint();
}

void ClassicPlayerAudioProcessorEditor::ChordDisplay::paint(juce::Graphics& g)
{
    if (!spectrumMode) { juce::Label::paint(g); return; }
    g.fillAll(flatUi ? juce::Colour(0xff0b0d10) : juce::Colours::black);
    const auto graph = getLocalBounds().toFloat().reduced(10.0f, 6.0f).withTrimmedBottom(12.0f);
    g.setColour(juce::Colours::white.withAlpha(0.1f));
    for (int line = 1; line < 4; ++line)
        g.drawHorizontalLine((int) (graph.getY() + graph.getHeight() * line / 4.0f),
                             graph.getX(), graph.getRight());
    const auto width = graph.getWidth() / (float) levels.size();
    for (size_t bar = 0; bar < levels.size(); ++bar)
    {
        const auto colour = juce::Colour::fromHSV((float) bar / (float) levels.size() * 0.78f,
                                                 0.8f, 1.0f, 1.0f);
        const auto x = graph.getX() + (float) bar * width;
        const auto height = graph.getHeight() * levels[bar];
        if (flatUi)
        {
            g.setColour(colour.darker(0.15f));
            g.fillRect(x, graph.getBottom() - height, juce::jmax(1.0f, width - 2.0f), height);
        }
        else
        {
            g.setGradientFill(juce::ColourGradient(colour.darker(0.6f), x, graph.getBottom(),
                                                  colour, x, graph.getBottom() - height, false));
            g.fillRoundedRectangle(x, graph.getBottom() - height, juce::jmax(1.0f, width - 2.0f), height, 1.0f);
        }
        g.setColour(colour.withAlpha(0.75f));
        g.fillRect(x, graph.getBottom() - graph.getHeight() * peaks[bar],
                   juce::jmax(1.0f, width - 2.0f), 1.0f);
    }
    g.setFont(juce::FontOptions(9.0f));
    g.setColour(juce::Colours::white.withAlpha(0.65f));
    const std::array<const char*, 5> labels { "20 Hz", "100", "1 kHz", "5 kHz", "20 kHz" };
    const std::array<float, 5> frequencies { 20, 100, 1000, 5000, 20000 };
    for (size_t i = 0; i < labels.size(); ++i)
        g.drawText(labels[i], (int) juce::jlimit(graph.getX(), graph.getRight() - 42.0f,
                   graph.getX() + graph.getWidth() * std::log(frequencies[i] / 20.0f) / std::log(1000.0f) - 21.0f),
                   (int) graph.getBottom() + 2, 42, 10,
                   juce::Justification::centred);
}

void ClassicPlayerAudioProcessorEditor::handleAsyncUpdate()
{
    const auto chord = ClassicChordDetector::formatAccidentals(detectedChord(), accidentalStyle);
    const auto fontSize = chord.length() <= 5 ? 56.0f
                         : chord.length() <= 9 ? 46.0f
                         : chord.length() <= 13 ? 36.0f
                         : chord.length() <= 18 ? 28.0f : 21.0f;
    const auto room = (float) (chordLabel.getHeight() - chordLabel.getBorderSize().getTopAndBottom());
    chordLabel.setFont(juce::FontOptions(room > 20.0f ? juce::jmin(fontSize, room) : fontSize, juce::Font::bold));
    chordLabel.setText(chord, juce::dontSendNotification);
}

juce::String ClassicPlayerAudioProcessorEditor::detectedChord() const
{
    std::vector<int> notes;
    for (int note = 0; note < 128; ++note)
        if (heldNotes[(size_t) note].load()) notes.push_back(note);
    return ClassicChordDetector::detect(notes);
}

void ClassicPlayerAudioProcessorEditor::refreshExternalInstrumentLibrary()
{
    if (!classicProcessor.supportsExternalInstruments()) return;

    classicProcessor.refreshExternalInstrumentLibrary();
    for (auto& strip : strips)
        if (strip != nullptr)
            strip->refreshExternalInstrumentLibrary();
}

void ClassicPlayerAudioProcessorEditor::refreshProgramLibrary()
{
    programFiles = classicProcessor.savedPrograms();
    const auto currentName = programBox.getText().isEmpty()
        ? classicProcessor.currentSavedProgramName() : programBox.getText();
    programBox.clear(juce::dontSendNotification);
    int selectedId = 0;
    for (int item = 0; item < programFiles.size(); ++item)
    {
        const auto name = programFiles.getReference(item).getFileNameWithoutExtension();
        programBox.addItem(name, item + 1);
        if (name == currentName) selectedId = item + 1;
    }
    programBox.setTextWhenNothingSelected("NOVO PROGRAMA");
    if (selectedId > 0)
        programBox.setSelectedId(selectedId, juce::dontSendNotification);
    else if (currentName.isNotEmpty())
        programBox.setText(currentName, juce::dontSendNotification);
}

void ClassicPlayerAudioProcessorEditor::saveProgram()
{
    auto name = programBox.getText().trim();
    if (name.isEmpty()) name = "Classic Player Preset";
    name = name.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_()");
    if (name.isEmpty()) name = "Classic Player Preset";

    bool replacing = false;
    for (const auto& file : classicProcessor.savedPrograms())
        if (file.getFileNameWithoutExtension().compareIgnoreCase(name) == 0)
        {
            replacing = true;
            break;
        }

    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    const auto saveToLibrary = [safe, name]
    {
        if (safe == nullptr) return;
        juce::File savedFile;
        const auto result = safe->classicProcessor.saveProgram(name, savedFile);
        if (result.failed())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Falha ao Salvar Preset", result.getErrorMessage());
            return;
        }

        // Saving a performance loaded from the Live Set updates its reference
        // to the newly written library file, so reselecting the tile restores
        // the latest settings.
        if (juce::isPositiveAndBelow(safe->activeLiveSetSlot,
                                     ClassicPlayerAudioProcessor::liveSetSlotsPerBank)
            && safe->activeLiveSetBank == safe->loadedLiveSetBank)
        {
            const auto assigned = safe->classicProcessor.assignLiveSetSlot(
                safe->activeLiveSetBank, safe->activeLiveSetSlot, savedFile);
            if (assigned.failed())
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon,
                    localizedUiText(juce::String::fromUTF8("Live Set não atualizado"), activeUiLanguage.load()),
                    localizedUiText(juce::String::fromUTF8("A performance foi salva, mas não foi possível atualizar a posição ativa do Live Set: ")
                        + assigned.getErrorMessage(), activeUiLanguage.load()));
        }

        safe->programBox.setText(savedFile.getFileNameWithoutExtension(), juce::dontSendNotification);
        safe->refreshProgramLibrary();
        safe->refreshLiveSet();
    };

    if (replacing)
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::QuestionIcon, "Substituir performance?",
            localizedUiText(juce::String::fromUTF8("Já existe uma performance chamada \"") + name
                + juce::String::fromUTF8("\" na biblioteca do app. Deseja substituí-la?"), activeUiLanguage.load()),
            "SUBSTITUIR", "CANCELAR", this,
            juce::ModalCallbackFunction::create([saveToLibrary](int answer)
            {
                if (answer != 0) saveToLibrary();
            }));
    else
        saveToLibrary();
}

void ClassicPlayerAudioProcessorEditor::exportProgram()
{
    auto name = programBox.getText().trim();
    if (name.isEmpty()) name = classicProcessor.currentSavedProgramName();
    if (name.isEmpty()) name = "Classic Player Preset";
    name = name.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_()");
    if (name.isEmpty()) name = "Classic Player Preset";

    const auto defaultFile = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile(name + ".ckprogram");
    programFileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText("Exportar performance Classic Player", uiLanguage), defaultFile, "*.ckprogram");
    programFileChooser->launchAsync(
        juce::FileBrowserComponent::saveMode
        | juce::FileBrowserComponent::canSelectFiles
        | juce::FileBrowserComponent::warnAboutOverwriting,
        [this](const juce::FileChooser& chooser)
        {
            const auto destination = chooser.getResult();
            if (destination == juce::File{}) return;

            juce::File exportedFile;
            const auto result = classicProcessor.exportProgramToFile(destination, exportedFile);
            if (result.failed())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Falha ao Exportar Performance", result.getErrorMessage());
            else
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::NoIcon,
                    localizedUiText(juce::String::fromUTF8("Exportação concluída"), activeUiLanguage.load()),
                    localizedUiText(juce::String::fromUTF8("Cópia portátil salva em:\n")
                        + exportedFile.getFullPathName(), activeUiLanguage.load()));
        });
}

void ClassicPlayerAudioProcessorEditor::importProgramFile()
{
    programFileChooser = std::make_unique<juce::FileChooser>(
        localizedUiText("Importar performance Classic Player", uiLanguage), juce::File{}, "*.ckprogram");
    programFileChooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& chooser)
        {
   #if JUCE_ANDROID
            const auto source = androidChooserInput(chooser);
   #else
            const auto source = chooser.getResult();
   #endif
            if (!source.existsAsFile()) return;

            bool alreadyInLibrary = false;
            bool nameCollision = false;
            for (const auto& file : classicProcessor.savedPrograms())
            {
                alreadyInLibrary = alreadyInLibrary || file == source;
                nameCollision = nameCollision || file.getFileName().compareIgnoreCase(source.getFileName()) == 0;
            }

            const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
            const auto importAndOpen = [safe, source](bool replaceExisting)
            {
                if (safe == nullptr) return;
                juce::File importedFile;
                const auto imported = safe->classicProcessor.importProgramFromFile(
                    source, importedFile, replaceExisting);
                if (imported.failed())
                {
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon, "Falha ao Importar Performance",
                        imported.getErrorMessage());
                    return;
                }

                const auto loaded = safe->classicProcessor.loadProgram(importedFile);
                if (loaded.failed())
                {
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon, "Falha ao Abrir Performance",
                        loaded.getErrorMessage());
                    return;
                }
                safe->activeLiveSetSlot = -1;
                safe->loadedLiveSetBank = -1;
                safe->programBox.setText(importedFile.getFileNameWithoutExtension(),
                                          juce::dontSendNotification);
                safe->refreshProgramLibrary();
                safe->refreshAfterProgramLoad();
            };

            if (nameCollision && !alreadyInLibrary)
                juce::AlertWindow::showOkCancelBox(
                    juce::MessageBoxIconType::QuestionIcon, "Substituir performance?",
                    localizedUiText(juce::String::fromUTF8("Já existe uma performance com esse nome na biblioteca deste computador. Deseja substituí-la?"),
                                    activeUiLanguage.load()),
                    "SUBSTITUIR", "CANCELAR", this,
                    juce::ModalCallbackFunction::create([importAndOpen](int answer)
                    {
                        if (answer != 0) importAndOpen(true);
                    }));
            else
                importAndOpen(false);
        });
}

void ClassicPlayerAudioProcessorEditor::createNewProgram()
{
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        juce::String::fromUTF8("Nova programação"),
        juce::String::fromUTF8(
            "Começar uma programação vazia? As alterações não salvas e as layers atuais serão removidas desta sessão. "
            "Os arquivos salvos e os bancos do Live Set não serão apagados."),
        "NOVO", "Cancelar", this,
        juce::ModalCallbackFunction::create([safe](int answer)
        {
            if (safe == nullptr || answer == 0) return;

            for (auto& strip : safe->strips)
                if (strip != nullptr)
                    strip->closeExternalInstrumentEditor();

            safe->classicProcessor.resetToNewProgram();
            safe->activeLiveSetSlot = -1;
            safe->loadedLiveSetBank = -1;
            safe->programBox.setText(juce::String{}, juce::dontSendNotification);
            safe->refreshProgramLibrary();
            safe->refreshAfterProgramLoad();
        }));
}

void ClassicPlayerAudioProcessorEditor::deleteSelectedProgram()
{
    const auto selected = programBox.getSelectedItemIndex();
    if (!juce::isPositiveAndBelow(selected, programFiles.size()))
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                               "Excluir programacao",
                                               "Seleciona uma programacao salva na lista.");
        return;
    }

    const auto result = classicProcessor.deleteProgram(programFiles.getReference(selected));
    if (result.failed())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Falha ao excluir programacao", result.getErrorMessage());
        return;
    }

    programBox.clear(juce::dontSendNotification);
    refreshProgramLibrary();
    refreshLiveSet();
}

void ClassicPlayerAudioProcessorEditor::showAudioMidiSettings()
{
   #if JucePlugin_Build_Standalone
    // Use the running standalone device manager, not a second audio device.
    if (classicProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
        {
            if (audioMidiSettingsOpen) return;
            audioMidiSettingsOpen = true;
            audioMidiSettingsWindowWasSeen = false;
            audioMidiSettingsTopLevelCountBefore = juce::TopLevelWindow::getNumTopLevelWindows();
            audioMidiSettingsWarmupTicks = 3;
            audioMidiSettingsCloseDelayTicks = 0;
            classicProcessor.setMidiEnumerationSuspended(true);
            holder->showAudioSettingsDialog();
        }
   #endif
}

void ClassicPlayerAudioProcessorEditor::setUiLanguage(int language)
{
    uiLanguage = juce::jlimit(0, 2, language);
    activeUiLanguage.store(uiLanguage);
    languageSelector.setSelectedId(uiLanguage + 1, juce::dontSendNotification);
    writeUiLanguagePreference(uiLanguage);
    applyUiLanguage();
    repaint();
}

void ClassicPlayerAudioProcessorEditor::setUiSkin(int skin, bool savePreference)
{
    const auto nextIndex = juce::jlimit(0, (int) uiPalettes.size() - 1, skin);
    if (nextIndex == activeUiPalette && nextIndex == uiSkin) return;
    inspectorDock.reset();

    const auto& nextPalette = uiPalettes[(size_t) nextIndex];
    uiSkin = nextIndex;
    skinSelector.setSelectedId(uiSkin + 1, juce::dontSendNotification);

    // Remap JUCE component colours against every known palette; custom
    // layer/pad/key colours are not palette tokens and remain untouched.
    setUiPalette(nextIndex);
    classicLookAndFeel.applyCurrentPalette();
    applyUiSkinToComponentTree(*this, nextPalette);
    title.setColour(juce::Label::textColourId, brandTextColour());
    userLabel.setColour(juce::Label::textColourId, brandTextColour());

    auto& desktop = juce::Desktop::getInstance();
    for (int index = 0; index < desktop.getNumComponents(); ++index)
    {
        if (auto* window = desktop.getComponent(index))
        {
            if (auto* layerEditor = dynamic_cast<LayerEditorWindow*>(window))
            {
                applyUiSkinToComponentTree(*layerEditor, nextPalette);
                continue;
            }
            const bool isOurAlert = dynamic_cast<juce::AlertWindow*>(window) != nullptr
                                 && isClassicPlayerAlertTitle(window->getName());
            if (isOurAlert || window->getName() == "Hammond")
            {
                if (auto* documentWindow = dynamic_cast<juce::DocumentWindow*>(window))
                    documentWindow->setBackgroundColour(juce::Colour(panel));
                applyUiSkinToComponentTree(*window, nextPalette);
            }
        }
    }

    if (savePreference) writeUiSkinPreference(uiSkin);
    resized();
    repaint();
}

void ClassicPlayerAudioProcessorEditor::applyUiLanguage()
{
    uiLanguage = juce::jlimit(0, 2, activeUiLanguage.load());
    languageSelector.setSelectedId(uiLanguage + 1, juce::dontSendNotification);
    applyUiLanguageToComponentTree(*this, uiLanguage);
    refreshUpdateNotice();

    // Layer editors and Classic Player's own error/confirmation alerts are
    // separate desktop windows rather than children of the plug-in component.
    // A host shares JUCE's Desktop, so leave unrelated host dialogs alone.
    auto& desktop = juce::Desktop::getInstance();
    for (int index = 0; index < desktop.getNumComponents(); ++index)
    {
        if (auto* window = desktop.getComponent(index))
        {
            if (auto* layerEditor = dynamic_cast<LayerEditorWindow*>(window))
            {
                layerEditor->applyLanguage();
                continue;
            }
            const bool isOurAlert = dynamic_cast<juce::AlertWindow*>(window) != nullptr
                                 && isClassicPlayerAlertTitle(window->getName());
            if (isOurAlert || window->getName() == "Hammond")
                applyUiLanguageToComponentTree(*window, uiLanguage);
        }
    }
}

void ClassicPlayerAudioProcessorEditor::showLiveSet(bool show)
{
    if (show) closeInspector();
    showingLiveSet = show;
    title.setColour(juce::Label::textColourId, brandTextColour());
    subtitle.setText(localizedUiText(show ? "SONS QUE INSPIRAM" : "CLASSIC KEYS SF2 WORKSTATION",
                                     activeUiLanguage.load()), juce::dontSendNotification);
    subtitle.setColour(juce::Label::textColourId, juce::Colour(show ? onAccent : mutedText));
    liveSetButton.setButtonText(localizedUiText(show ? "VOLTAR" : "LIVE SET", activeUiLanguage.load()));
    layerViewport.setVisible(!show);
    keyboard.setVisible(!show && virtualKeyboardVisible && !padStripVisible);
    if (padStrip != nullptr && show) padStrip->setVisible(false);
    keyboardVisibilityButton.setVisible(false);
    programBox.setVisible(!show);
    addLayerButton.setVisible(!show);
    newProgramButton.setVisible(!show);
    saveProgramButton.setVisible(!show);
    exportProgramButton.setVisible(!show);
    deleteProgramButton.setVisible(!show);
    importProgramButton.setVisible(!show);
    for (juce::Component* component : std::initializer_list<juce::Component*>{
             &chordLabel, &chordCaption, &chordColourButton, &keyColourButton,
             &accidentalStyleBox, &masterMeter, &masterEqButton, &masterLimiterButton, &masterLearnButton })
        component->setVisible(!show);
    masterLabel.setText(show ? "VOLUME" : "MASTER", juce::dontSendNotification);
    masterLabel.setVisible(true);
    master.setSliderStyle(show ? juce::Slider::LinearHorizontal : juce::Slider::RotaryHorizontalVerticalDrag);
    master.setTextBoxStyle(show ? juce::Slider::NoTextBox : juce::Slider::TextBoxBelow, false, 64, 18);
    master.setTooltip(localizedUiText(juce::String::fromUTF8(show ? "Volume master — use CONFIGURACOES para MIDI Learn"
                                           : "Volume master"), activeUiLanguage.load()));
    livePreviousButton.setVisible(show);
    liveNextButton.setVisible(show);
    liveSettingsButton.setVisible(show);

    editLiveSetButton.setVisible(show);
    for (auto& button : liveSetBankButtons) button.setVisible(show);
    for (auto& button : liveSetSlotButtons) button.setVisible(show);
    for (auto& button : liveSetSlotLearnButtons) button.setVisible(show);
    if (show) refreshLiveSet();
    resized();
    repaint();
}

void ClassicPlayerAudioProcessorEditor::refreshLiveSet()
{
    livePreviousButton.setEnabled(activeLiveSetBank > 0);
    liveNextButton.setEnabled(activeLiveSetBank + 1 < ClassicPlayerAudioProcessor::liveSetBankCount);
    repaint();
    for (int bank = 0; bank < ClassicPlayerAudioProcessor::liveSetBankCount; ++bank)
    {
        auto& button = liveSetBankButtons[(size_t) bank];
        button.setToggleState(bank == activeLiveSetBank, juce::dontSendNotification);
        button.setColour(juce::TextButton::buttonColourId,
                         bank == activeLiveSetBank ? juce::Colour(onAccent) : juce::Colour(panelLight));
        button.setColour(juce::TextButton::buttonOnColourId,
                         bank == activeLiveSetBank ? juce::Colour(onAccent) : juce::Colour(onAccent));
        button.setColour(juce::TextButton::textColourOffId,
                         bank == activeLiveSetBank ? juce::Colour(background) : juce::Colour(text));
    }

    for (int slot = 0; slot < ClassicPlayerAudioProcessor::liveSetSlotsPerBank; ++slot)
    {
        auto& button = liveSetSlotButtons[(size_t) slot];
        const auto name = classicProcessor.liveSetSlotName(activeLiveSetBank, slot);
        const auto layers = classicProcessor.liveSetSlotLayerSummary(activeLiveSetBank, slot);
        const auto volumes = classicProcessor.liveSetSlotLayerVolumes(activeLiveSetBank, slot);
        const auto displayName = name.isNotEmpty() ? name : "-";
        button.setButtonText(juce::String(slot + 1).paddedLeft('0', 2)
                             + "\n" + displayName
                             + (name.isNotEmpty() && layers.isNotEmpty() ? "\n" + layers : juce::String{})
                             + (name.isNotEmpty() && volumes.isNotEmpty() ? "\n" + volumes : juce::String{}));
        const auto active = slot == activeLiveSetSlot && activeLiveSetBank == loadedLiveSetBank;
        button.getProperties().set("liveNumber", juce::String(slot+1).paddedLeft('0',2));
        button.getProperties().set("liveTitle", displayName);
        const auto preparing = active && classicProcessor.isLiveSetPreparing();
        button.getProperties().set("liveSummary", name.isEmpty() ? juce::String{}
                                                  : (preparing ? juce::String("CARREGANDO...") : layers));
        button.getProperties().set("liveVolumes", name.isEmpty() ? juce::String{} : volumes);
        button.getProperties().set("liveMovingLayers", 0);
        button.getProperties().set("liveActive", active);
        button.repaint();
        button.setColour(juce::TextButton::buttonColourId,
                         active ? juce::Colour(yellow) : juce::Colour(panel));
        button.setColour(juce::TextButton::buttonOnColourId,
                         active ? juce::Colour(yellow) : juce::Colour(onAccent));
        button.setColour(juce::TextButton::textColourOffId,
                         active ? juce::Colour(background) : juce::Colour(text));
        button.setTooltip(localizedUiText(editingLiveSet ? juce::String::fromUTF8("Clique para atribuir uma programação salva")
            : (name.isEmpty() ? juce::String::fromUTF8("Posição vazia") : "Carregar " + name), activeUiLanguage.load()));

        auto& learnButton = liveSetSlotLearnButtons[(size_t) slot];
        learnButton.setVisible(showingLiveSet && editingLiveSet);
        const auto cc = classicProcessor.liveSetSlotMidiLearnCC(activeLiveSetBank, slot);
        const auto learning = classicProcessor.isLiveSetSlotMidiLearning(activeLiveSetBank, slot);
        learnButton.setButtonText(localizedUiText(
            learning ? "AGUARDANDO..." : (cc >= 0 ? "CC " + juce::String(cc) : "LEARN CC"),
            activeUiLanguage.load()));
        learnButton.setColour(juce::TextButton::buttonColourId,
                              learning ? juce::Colour(onAccent) : juce::Colour(panelLight));
        learnButton.setColour(juce::TextButton::textColourOffId,
                              learning ? juce::Colour(background) : juce::Colour(text));
        learnButton.setTooltip(learning ? "Mova agora um controle MIDI CC"
                                        : (cc >= 0 ? "CC " + juce::String(cc)
                                                   + " no canal "
                                                   + juce::String(classicProcessor.liveSetSlotMidiLearnChannel(activeLiveSetBank, slot))
                                                   + ". Clique para reaprender."
                                                   : "Clique e mova um controle MIDI para carregar esta performance"));
    }

    refreshLiveSetVolumeIndicators();
}

void ClassicPlayerAudioProcessorEditor::refreshLiveSetVolumeIndicators()
{
    if (!showingLiveSet
        || !juce::isPositiveAndBelow(activeLiveSetSlot,
                                     ClassicPlayerAudioProcessor::liveSetSlotsPerBank)
        || activeLiveSetBank != loadedLiveSetBank)
        return;

    const auto isNewSlot = liveVolumeTrackedBank != activeLiveSetBank
                        || liveVolumeTrackedSlot != activeLiveSetSlot;
    liveVolumeTrackedBank = activeLiveSetBank;
    liveVolumeTrackedSlot = activeLiveSetSlot;

    const auto now = juce::Time::currentTimeMillis();
    if (isNewSlot)
        liveSetVolumeHighlightUntil.fill(0);
    const auto layerCount = juce::jlimit(0, Sf2Engine::layerCount,
                                         classicProcessor.activeLayerCount());
    juce::String volumes;
    int movingLayers = 0;
    for (int position = 0; position < layerCount; ++position)
    {
        const auto layer = classicProcessor.visualLayerAt(position);
        if (!juce::isPositiveAndBelow(layer, layerCount)) continue;
        const auto* value = classicProcessor.parameters.getRawParameterValue(
            "layer" + juce::String(layer + 1) + "Gain");
        const auto current = value != nullptr ? value->load() : 0.0f;
        if (!isNewSlot && std::abs(current - liveSetLastVolumes[(size_t) layer]) > 0.01f)
            liveSetVolumeHighlightUntil[(size_t) layer] = now + 450;
        liveSetLastVolumes[(size_t) layer] = current;
        if (liveSetVolumeHighlightUntil[(size_t) layer] > now)
            movingLayers |= 1 << position;
        if (volumes.isNotEmpty()) volumes << " ";
        volumes << "L" << juce::String(position + 1) << " "
                << juce::String(juce::roundToInt(current)) << "%";
    }

    auto& button = liveSetSlotButtons[(size_t) activeLiveSetSlot];
    const auto volumeChanged = button.getProperties()["liveVolumes"].toString() != volumes;
    const auto movementChanged = static_cast<int>(button.getProperties()["liveMovingLayers"])
                              != movingLayers;
    if (volumeChanged || movementChanged)
    {
        button.getProperties().set("liveVolumes", volumes);
        button.getProperties().set("liveMovingLayers", movingLayers);
        button.repaint();
    }
}

void ClassicPlayerAudioProcessorEditor::chooseLiveSetSlot(int slot)
{
    refreshProgramLibrary();
    juce::PopupMenu menu;
    menu.addItem(1, localizedUiText(juce::String::fromUTF8("Limpar posição"), uiLanguage));
    menu.addSeparator();
    for (int item = 0; item < programFiles.size(); ++item)
        menu.addItem(item + 2, programFiles.getReference(item).getFileNameWithoutExtension());

    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    const auto bank = activeLiveSetBank;
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(liveSetSlotButtons[(size_t) slot]),
        [safe, bank, slot](int selected)
        {
            if (safe == nullptr || selected == 0) return;
            if (selected == 1)
                safe->classicProcessor.clearLiveSetSlot(bank, slot);
            else
            {
                const auto item = selected - 2;
                if (juce::isPositiveAndBelow(item, safe->programFiles.size()))
                {
                    const auto result = safe->classicProcessor.assignLiveSetSlot(
                        bank, slot, safe->programFiles.getReference(item));
                    if (result.failed())
                        juce::AlertWindow::showMessageBoxAsync(
                            juce::MessageBoxIconType::WarningIcon,
                            "Live Set", result.getErrorMessage());
                }
            }
            safe->refreshLiveSet();
        });
}

void ClassicPlayerAudioProcessorEditor::refreshAfterProgramLoad()
{
    displayedLayerCount = classicProcessor.activeLayerCount();
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        if (strips[(size_t) i] == nullptr) continue;
        strips[(size_t) i]->setVisible(i < displayedLayerCount);
        strips[(size_t) i]->refresh();
    }
    addLayerButton.setEnabled(displayedLayerCount < Sf2Engine::layerCount);
    layoutLayerStrips();
    applyMixerStates();
    refreshLiveSet();
}

void ClassicPlayerAudioProcessorEditor::loadLiveSetSlot(int slot)
{
    const auto bank = activeLiveSetBank;
    if (!classicProcessor.liveSetSlotProgram(bank, slot).existsAsFile())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                               "Live Set", "Esta posicao do Live Set esta vazia.");
        return;
    }
    classicProcessor.preloadLiveSetBank(bank);
    // The old performance keeps sounding; the new one takes over when the next note is played.
    const auto safe = juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor>(this);
    const auto staged = classicProcessor.stageLiveSetSlot(bank, slot,
        [safe]
        {
            if (safe == nullptr) return;
            for (auto& strip : safe->strips)
                if (strip != nullptr)
                    strip->closeExternalInstrumentEditor();
        },
        [safe, bank, slot](juce::Result result)
        {
            if (safe == nullptr) return;
            if (result.failed())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                                       "Live Set", result.getErrorMessage());
                return;
            }
            safe->activeLiveSetSlot = slot;
            safe->loadedLiveSetBank = bank;
            safe->programBox.setText(safe->classicProcessor.currentSavedProgramName(), juce::dontSendNotification);
            safe->refreshProgramLibrary();
            safe->refreshAfterProgramLoad();
        },
        [safe]
        {
            if (safe != nullptr) safe->refreshLiveSet();
        });
    if (staged.failed())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                               "Live Set", staged.getErrorMessage());
        return;
    }
    // Highlight the chosen slot right away; the sound changes with the next note.
    activeLiveSetSlot = slot;
    loadedLiveSetBank = bank;
    programBox.setText(classicProcessor.liveSetSlotProgram(bank, slot).getFileNameWithoutExtension(),
                       juce::dontSendNotification);
    refreshLiveSet();
}

void ClassicPlayerAudioProcessorEditor::loadSelectedProgram()
{
    classicProcessor.cancelStagedLiveSetSwitch();
    const auto selected = programBox.getSelectedItemIndex();
    if (!juce::isPositiveAndBelow(selected, programFiles.size()))
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                               juce::String::fromUTF8("Carregar programação"),
                                               juce::String::fromUTF8("Selecione uma programação salva na lista."));
        return;
    }

    // Close every hosted native editor before the processor restores the
    // program. This prevents a VST editor from retaining pointers to an
    // instrument instance that may be replaced by the selected program.
    for (auto& strip : strips)
        if (strip != nullptr)
            strip->closeExternalInstrumentEditor();

    const auto result = classicProcessor.loadProgram(programFiles.getReference(selected));
    if (result.failed())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               juce::String::fromUTF8("Falha ao carregar programação"), result.getErrorMessage());
        return;
    }

    activeLiveSetSlot = -1;
    loadedLiveSetBank = -1;
    displayedLayerCount = classicProcessor.activeLayerCount();
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        if (strips[(size_t) i] == nullptr) continue;
        strips[(size_t) i]->setVisible(i < displayedLayerCount);
        strips[(size_t) i]->refresh();
    }
    addLayerButton.setEnabled(displayedLayerCount < Sf2Engine::layerCount);
    layoutLayerStrips();
    applyMixerStates();
    refreshLiveSet();
}

void ClassicPlayerAudioProcessorEditor::applyMixerStates()
{
    bool anySolo = false;
    const auto count = classicProcessor.activeLayerCount();
    for (int i = 0; i < count; ++i)
        anySolo = anySolo || strips[(size_t) i]->isSolo();
    for (int i = 0; i < count; ++i)
    {
        auto& strip = strips[(size_t) i];
        // Mute is a non-destructive output gate driven by its saved APVTS
        // state; keep the layer rendered so a learned controller works even
        // with the editor hidden. Solo still controls engine note routing.
        strip->setEngineEnabled(anySolo ? strip->isSolo() : true);
    }
}

void ClassicPlayerAudioProcessorEditor::addLayer(ClassicPlayerAudioProcessor::LayerType type)
{
    const auto newLayerIndex = classicProcessor.activeLayerCount();
    if (!classicProcessor.addLayer(type)) return;
    displayedLayerCount = classicProcessor.activeLayerCount();
    if (strips[(size_t) newLayerIndex] != nullptr)
    {
        strips[(size_t) newLayerIndex]->setVisible(true);
        strips[(size_t) newLayerIndex]->prepareForNewLayer();
    }
    addLayerButton.setEnabled(classicProcessor.activeLayerCount() < Sf2Engine::layerCount);
    layoutLayerStrips();
    layerViewport.setViewPosition(juce::jmax(0, layerContent.getWidth() - layerViewport.getWidth()), 0);
    applyMixerStates();
}

void ClassicPlayerAudioProcessorEditor::removeLayer(int layer)
{
    if (!classicProcessor.removeLayer(layer)) return;
    displayedLayerCount = classicProcessor.activeLayerCount();
    for (int i = 0; i < Sf2Engine::layerCount; ++i)
    {
        if (strips[(size_t) i] != nullptr)
        {
            strips[(size_t) i]->setVisible(i < displayedLayerCount);
            if (i < displayedLayerCount)
                strips[(size_t) i]->refresh();
        }
    }
    addLayerButton.setEnabled(displayedLayerCount < Sf2Engine::layerCount);
    layoutLayerStrips();
    applyMixerStates();
}

void ClassicPlayerAudioProcessorEditor::reorderLayerFromDrag(int layer, juce::Point<int> screenPosition)
{
    const auto count = classicProcessor.activeLayerCount();
    if (juce::isPositiveAndBelow(layer, count)
        && layerViewport.getScreenBounds().contains(screenPosition))
    {
        int closestLayer = -1;
        int closestDistance = std::numeric_limits<int>::max();
        for (int position = 0; position < count; ++position)
        {
            const auto candidate = classicProcessor.visualLayerAt(position);
            if (candidate == layer || !juce::isPositiveAndBelow(candidate, count)) continue;
            const auto distance = strips[(size_t) candidate]->getScreenBounds()
                .getCentre().getDistanceSquaredFrom(screenPosition);
            if (distance < closestDistance)
            {
                closestDistance = distance;
                closestLayer = candidate;
            }
        }
        if (closestLayer >= 0)
            classicProcessor.moveLayerVisually(layer, closestLayer);
    }
    layoutLayerStrips();
    refreshLiveSetVolumeIndicators();
}

void ClassicPlayerAudioProcessorEditor::layoutLayerStrips()
{
    const auto count = classicProcessor.activeLayerCount();
    if (count <= 0 || layerViewport.getWidth() <= 0) return;
    constexpr int gap = 8;
    // Keep each layer as a narrow mixer strip.  Empty space to the right is
    // intentional when fewer than eight layers are active; do not stretch the
    // channels merely to fill the viewport.
    const auto availableWidth = juce::jmax(1, layerViewport.getWidth());
    constexpr int expandedHeight = 590;
    const auto viewportHeight = layerViewport.getHeight()
        - layerViewport.getScrollBarThickness();
    // Mixer-style channels fill the complete area above the keyboard instead
    // of collapsing into short horizontal cards at the top.
    const int compactHeight = juce::jmax(148, viewportHeight - gap * 2);
    const int maxStripHeight = juce::jmax(1, viewportHeight - gap * 2);
    // Match the new slim-channel design. Fixed-width compact strips preserve
    // the proportions of the artwork and fader instead of stretching to fill a row.
    constexpr int compactStripWidth = 142;
    const auto stripWidth = juce::jmin(availableWidth, compactStripWidth);
    // Pack variable-width pad strips without stretching ordinary instruments.
    std::vector<juce::Rectangle<int>> bounds;
    const bool solo = inspectorDock != nullptr && inspectorDock->isVisible()
                      && juce::isPositiveAndBelow(selectedLayer, Sf2Engine::layerCount);
    int x = 0;
    int rowHeight = 0;
    for (int position=0;position<count;++position)
    {
        const auto i=classicProcessor.visualLayerAt(position);
        if (!juce::isPositiveAndBelow(i, count)) continue;
        const bool pads=classicProcessor.layerType(i)==ClassicPlayerAudioProcessor::LayerType::drumPads || classicProcessor.layerType(i)==ClassicPlayerAudioProcessor::LayerType::continuousPads;
        const int width=pads ? juce::jmin(availableWidth,juce::jmax(420,stripWidth*2)) : stripWidth;
        const int requestedHeight = strips[(size_t)i] && strips[(size_t)i]->isExpanded()
            ? expandedHeight : juce::jmax(pads ? 322 : 148, compactHeight);
        const int height = juce::jmin(maxStripHeight, requestedHeight);
        if (solo && i != selectedLayer) { bounds.emplace_back(0, gap, 0, 0); continue; }
        bounds.emplace_back(x, gap, width, height);
        x+=width+gap;rowHeight=juce::jmax(rowHeight,height);
    }
    const auto contentWidth = juce::jmax(availableWidth, x > 0 ? x - gap : availableWidth);
    const auto contentHeight = juce::jmax(layerViewport.getHeight()
        - layerViewport.getScrollBarThickness(), rowHeight + gap * 2);
    layerContent.setSize(contentWidth, contentHeight);
    for (int position = 0; position < Sf2Engine::layerCount; ++position)
    {
        const auto i = classicProcessor.visualLayerAt(position);
        if (!juce::isPositiveAndBelow(i, Sf2Engine::layerCount)) continue;
        if (strips[(size_t) i] == nullptr) continue;
        strips[(size_t) i]->setVisible(position < count && (!solo || i == selectedLayer));
        if (position >= count) continue;
        strips[(size_t) i]->setDisplayPosition(position);
        strips[(size_t) i]->setBounds(bounds[(size_t)position]);
    }
}

void ClassicPlayerAudioProcessorEditor::activate()
{
    const auto email = activationEmail.getText().trim();
    const auto password = activationPassword.getText();
    if (email.isEmpty() || password.isEmpty())
    { activationStatus.setText(localizedUiText("Informe e-mail e senha.", activeUiLanguage.load()), juce::dontSendNotification); return; }
    activationButton.setEnabled(false);
    activationStatus.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    activationStatus.setText(localizedUiText(juce::String::fromUTF8("Conectando ao servidor de licença..."), activeUiLanguage.load()), juce::dontSendNotification);
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    juce::Thread::launch([safe, email, password]
    {
        juce::String error;
        const auto ok = LicenseVerifier::loginOnline(email, password, error);
        juce::MessageManager::callAsync([safe, ok, error]
        {
            if (safe == nullptr) return;
            safe->activationButton.setEnabled(true);
            if (ok)
            { safe->classicProcessor.refreshActivation(); safe->userLabel.setText(accountIdentityText(), juce::dontSendNotification); safe->userLabel.setVisible(safe->userLabel.getText().isNotEmpty()); safe->activationPanel.setVisible(false); }
            else
            { safe->activationStatus.setColour(juce::Label::textColourId, juce::Colours::salmon); safe->activationStatus.setText(error, juce::dontSendNotification); }
        });
    });
}

void ClassicPlayerAudioProcessorEditor::validateStoredOnlineSession()
{
    activationButton.setEnabled(false);
    activationStatus.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    activationStatus.setText(localizedUiText(juce::String::fromUTF8("Validando a licença deste computador..."), activeUiLanguage.load()), juce::dontSendNotification);
    const juce::Component::SafePointer<ClassicPlayerAudioProcessorEditor> safe(this);
    juce::Thread::launch([safe]
    {
        juce::String error;
        const auto ok = LicenseVerifier::validateOnlineSession(error);
        juce::MessageManager::callAsync([safe, ok, error]
        {
            if (safe == nullptr) return;
            safe->activationButton.setEnabled(true);
            if (ok)
            { safe->classicProcessor.refreshActivation(); safe->userLabel.setText(accountIdentityText(), juce::dontSendNotification); safe->userLabel.setVisible(safe->userLabel.getText().isNotEmpty()); safe->activationPanel.setVisible(false); }
            else
            {
                // A timeout/DNS failure must not turn a valid cached session
                // into a login prompt.  validateOnlineSession() only removes
                // the session after an explicit server rejection, so this
                // branch cleanly separates offline use from revocation.
                if (LicenseVerifier::hasOnlineSession())
                {
                    safe->classicProcessor.refreshActivation();
                    safe->userLabel.setText(accountIdentityText(), juce::dontSendNotification);
                    safe->userLabel.setVisible(safe->userLabel.getText().isNotEmpty());
                    safe->activationPanel.setVisible(false);
                }
                else
                {
                    safe->classicProcessor.refreshActivation();
                    safe->activationPanel.setVisible(true);
                    safe->activationPanel.toFront(false);
                    safe->languageSelector.toFront(false);
                    safe->activationStatus.setColour(juce::Label::textColourId, juce::Colours::salmon);
                    safe->activationStatus.setText(error.isNotEmpty() ? error
                        : juce::String::fromUTF8("Faça login para ativar este computador."),
                        juce::dontSendNotification);
                }
            }
        });
    });
}

class NordOrganEditorPanel final : public juce::Component
{
public:
    NordOrganEditorPanel(ClassicPlayerAudioProcessor& owner, int layer)
        : processor(owner), index(layer), inputOptions(owner, layer)
    {
        heading.setText(juce::String::fromUTF8("NORD ORGAN · TONEWHEEL / TRANSISTOR"),
                        juce::dontSendNotification);
        heading.setJustificationType(juce::Justification::centred);
        heading.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        addAndMakeVisible(heading);
        addAndMakeVisible(inputOptions);

        const std::array<juce::String, 4> labels { "MODEL", "PERCUSSION", "VIBRATO / CHORUS", "ROTARY" };
        for (size_t i = 0; i < selectors.size(); ++i)
        {
            selectorLabels[i].setText(labels[i], juce::dontSendNotification);
            selectorLabels[i].setJustificationType(juce::Justification::centredLeft);
            selectorLabels[i].setFont(juce::FontOptions(10.0f, juce::Font::bold));
            addAndMakeVisible(selectorLabels[i]);
            addAndMakeVisible(selectors[i]);
        }
        selectors[0].addItem("B3 Tonewheel", 1);
        selectors[0].addItem("VOX Continental", 2);
        selectors[0].addItem("Farfisa Compact", 3);
        selectors[0].addItem("Pipe 1", 4);
        selectors[0].addItem("Pipe 2", 5);
        selectors[0].addItem("B3 Bass", 6);
        selectors[1].addItem("Off", 1); selectors[1].addItem("2nd harmonic", 2);
        selectors[1].addItem("3rd harmonic", 3);
        selectors[2].addItem("Off", 1); selectors[2].addItem("Light", 2);
        selectors[2].addItem("Deep", 3);
        selectors[3].addItem("Stop", 1); selectors[3].addItem("Slow", 2);
        selectors[3].addItem("Fast", 3);
        for (size_t i = 0; i < selectors.size(); ++i)
            selectors[i].onChange = [this, i] { applySelector(i); };

        const std::array<const char*, 9> drawbarNames {
            "16 ft", "5 1/3 ft", "8 ft", "4 ft", "2 2/3 ft", "2 ft", "1 3/5 ft", "1 1/3 ft", "1 ft"
        };
        for (size_t i = 0; i < drawbars.size(); ++i)
        {
            drawbarLabels[i].setText(drawbarNames[i], juce::dontSendNotification);
            drawbarLabels[i].setJustificationType(juce::Justification::centred);
            drawbarLabels[i].setFont(juce::FontOptions(10.0f, juce::Font::bold));
            addAndMakeVisible(drawbarLabels[i]);
            drawbars[i].setSliderStyle(juce::Slider::LinearVertical);
            drawbars[i].setRange(0, 8, 1);
            drawbars[i].setTextBoxStyle(juce::Slider::TextBoxBelow, false, 38, 18);
            drawbars[i].setTooltip("Nord drawbar level, 0–8");
            addAndMakeVisible(drawbars[i]);
            drawbars[i].onValueChange = [this, i]
            {
                auto config = processor.nordOrganConfig(index);
                const auto value = (int) drawbars[i].getValue();
                if (config.drawbars[i] == value) return;
                config.drawbars[i] = value;
                processor.setNordOrganConfig(index, config);
            };
        }
        driveLabel.setText("DRIVE", juce::dontSendNotification);
        driveLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(driveLabel);
        drive.setRange(0.0, 100.0, 1.0);
        drive.setSliderStyle(juce::Slider::LinearHorizontal);
        drive.setTextBoxStyle(juce::Slider::TextBoxRight, false, 54, 20);
        drive.setTextValueSuffix(" %");
        addAndMakeVisible(drive);
        drive.onValueChange = [this]
        {
            auto config = processor.nordOrganConfig(index);
            const auto value = (float) drive.getValue() / 100.0f;
            if (std::abs(config.drive - value) < 0.0001f) return;
            config.drive = value;
            processor.setNordOrganConfig(index, config);
        };
        applyTheme();
        refresh();
        setSize(760, 422);
    }

    void resized() override
    {
        heading.setBounds(12, 4, getWidth() - 24, 25);
        const int gap = 12;
        const int cell = (getWidth() - 24 - gap * 3) / 4;
        for (size_t i = 0; i < selectors.size(); ++i)
        {
            const int x = 12 + (int)i * (cell + gap);
            selectorLabels[i].setBounds(x, 34, cell, 16);
            selectors[i].setBounds(x, 51, cell, 28);
        }
        const int barTop = 94;
        const int barWidth = (getWidth() - 30) / 9;
        for (size_t i = 0; i < drawbars.size(); ++i)
        {
            const int x = 15 + (int)i * barWidth;
            drawbarLabels[i].setBounds(x, barTop, barWidth, 20);
            drawbars[i].setBounds(x + 2, barTop + 20, barWidth - 4, 210);
        }
        driveLabel.setBounds(22, 332, 66, 22);
        drive.setBounds(86, 329, getWidth() - 108, 28);
        inputOptions.setBounds(12, 370, getWidth() - 24, 34);
    }

    void lookAndFeelChanged() override { applyTheme(); repaint(); }

private:
    void applySelector(size_t selector)
    {
        auto config = processor.nordOrganConfig(index);
        const auto selected = selectors[selector].getSelectedId();
        if (selector == 0) config.model = static_cast<NordOrganEngine::Model>(selected - 1);
        else if (selector == 1) config.percussion = selected == 1 ? 0 : selected == 2 ? 2 : 3;
        else if (selector == 2) config.vibratoChorus = selected - 1;
        else config.rotary = selected - 1;
        processor.setNordOrganConfig(index, config);
    }

    void refresh()
    {
        const auto config = processor.nordOrganConfig(index);
        selectors[0].setSelectedId((int)config.model + 1, juce::dontSendNotification);
        selectors[1].setSelectedId(config.percussion == 0 ? 1 : config.percussion == 2 ? 2 : 3,
                                   juce::dontSendNotification);
        selectors[2].setSelectedId(config.vibratoChorus + 1, juce::dontSendNotification);
        selectors[3].setSelectedId(config.rotary + 1, juce::dontSendNotification);
        for (size_t i = 0; i < drawbars.size(); ++i)
            drawbars[i].setValue(config.drawbars[i], juce::dontSendNotification);
        drive.setValue(config.drive * 100.0f, juce::dontSendNotification);
    }

    void applyTheme()
    {
        const auto& look = getLookAndFeel();
        const auto text = look.findColour(juce::ComboBox::textColourId);
        const auto border = look.findColour(juce::ComboBox::outlineColourId);
        const auto accent = look.findColour(juce::ComboBox::arrowColourId);
        heading.setColour(juce::Label::textColourId, text);
        driveLabel.setColour(juce::Label::textColourId, text);
        for (auto& label : selectorLabels) label.setColour(juce::Label::textColourId, text);
        for (auto& label : drawbarLabels) label.setColour(juce::Label::textColourId, text);
        for (auto& box : selectors)
        {
            box.setColour(juce::ComboBox::textColourId, text);
            box.setColour(juce::ComboBox::outlineColourId, border);
            box.setColour(juce::ComboBox::arrowColourId, accent);
        }
        for (auto& slider : drawbars) slider.setColour(juce::Slider::trackColourId, accent);
        drive.setColour(juce::Slider::trackColourId, accent);
    }

    ClassicPlayerAudioProcessor& processor;
    int index;
    LayerInputOptionsPanel inputOptions;
    juce::Label heading, driveLabel;
    std::array<juce::Label, 4> selectorLabels;
    std::array<juce::ComboBox, 4> selectors;
    std::array<juce::Slider, 9> drawbars;
    std::array<juce::Label, 9> drawbarLabels;
    juce::Slider drive;
};

// Stacked page of the Hammond and Classic Rhodes editors. The popup window shows
// it as one page; the docked inspector splits the same panels into the layer tabs.
class EngineEditorPage final : public juce::Component
{
public:
    explicit EngineEditorPage(const juce::String& title)
    {
        heading.setText(title, juce::dontSendNotification);
        heading.setJustificationType(juce::Justification::centred);
        heading.setColour(juce::Label::textColourId,juce::Colour(text));
        addAndMakeVisible(heading);
    }
    void add(juce::Component* child,int height)
    {
        children.add(child);heights.push_back(height);addAndMakeVisible(child);
    }
    // Hands the panels over for the dock: 0 SOM, 2 MIDI, 3 EFEITOS.
    std::vector<juce::Component*> releaseForDock()
    {
        std::vector<juce::Component*> panels;
        for (int i = 0; i < children.size(); ++i)
        {
            auto* child = children[i];
            const int tab = dynamic_cast<LayerRoutingEditorPanel*>(child) != nullptr
                         || dynamic_cast<LayerInputOptionsPanel*>(child) != nullptr ? 2
                         : dynamic_cast<SideBySideEditorPanel*>(child) != nullptr ? 3 : 0;
            removeChildComponent(child);
            child->setTransform({});
            child->setSize(1036, heights[(size_t) i]);
            child->getProperties().set("dockTab", tab);
            child->getProperties().set("dockFit", true);
            panels.push_back(child);
        }
        children.clear(false);
        heights.clear();
        return panels;
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(panel));
        paintHeaderRibbon(g, { 4.0f, 0.0f, 180.0f, 38.0f });
        paintHeaderRibbon(g, { (float)getWidth() - 184.0f, 0.0f, 180.0f, 38.0f });
        for (auto* child : children)
            paintControlCard(g, child->getBoundsInParent().toFloat().expanded(2.0f, 1.0f));
    }
    void resized() override
    {
        heading.setBounds(12,1,getWidth()-24,24);
        int desiredHeight = 28;
        for (const auto h : heights) desiredHeight += h + 2;
        const auto scale = juce::jmin(1.0f, (float)getHeight() / (float)desiredHeight);
        const auto logicalWidth = juce::roundToInt(getWidth() / scale);
        int y = 28;
        for (int i = 0; i < children.size(); ++i)
        {
            children[i]->setTransform(juce::AffineTransform());
            children[i]->setBounds(12, y, logicalWidth - 24, heights[(size_t)i]);
            children[i]->setTransform(juce::AffineTransform::scale(scale));
            y += heights[(size_t)i] + 2;
        }
    }
private:
    juce::OwnedArray<juce::Component> children;
    std::vector<int> heights;
    juce::Label heading;
};

std::unique_ptr<juce::Component> createHammondEditorContent(ClassicPlayerAudioProcessor& processor,
                                                             int index,
                                                             std::function<void()> reverbCallback,
                                                             std::function<void()> compressorCallback,
                                                             std::function<void()> chorusCallback,
                                                             std::function<void()> eqCallback,
                                                             std::function<void()> saveLayerCallback,
                                                             std::function<void()> loadLayerCallback)
{
    auto content=std::make_unique<EngineEditorPage>(
        juce::String::fromUTF8("ÓRGÃO TONEWHEEL · 9 DRAWBARS · LESLIE E PERCUSSÃO"));
    auto* hammondPanel = new HammondEditorPanel(processor,index);
    hammondPanel->setUiTextTranslator([](const juce::String& value)
    {
        return localizedUiText(value, activeUiLanguage.load());
    });
    content->add(hammondPanel,300);
    content->add(new EngineProgramSavePanel(processor,index,"Hammond"),25);
    content->add(new LayerPresetFilePanel(std::move(saveLayerCallback),
                                          std::move(loadLayerCallback)),25);
    content->add(new LayerRoutingEditorPanel(processor,index),156);
    const auto prefix="layer"+juce::String(index+1);
    const auto value=[&processor,prefix](const char* name){return processor.parameters.getRawParameterValue(prefix+name)->load();};
    auto* common=new KnobEditorPanel({
        {"VOLUME",value("Gain"),0,100,1,0},{"ATTACK",value("Attack"),0,100,0.1f,1},
        {"RELEASE",value("Release"),0,100,1,0},{"CUTOFF",value("Cutoff"),0,100,1,0},
        {"REVERB",value("Reverb"),0,100,1,0},{"COMP",value("Comp"),0,100,1,0},
        {"GAIN MOTOR dB",value("PreGainDb"),-18,18,0.1f,1}},7);
    const std::array<const char*,7> commonParameterSuffixes {
        "Gain","Attack","Release","Cutoff","Reverb","Comp","PreGainDb"
    };
    for(int control=0;control<(int)commonParameterSuffixes.size();++control)
        common->bindParameter(control,processor.parameters,
                              prefix+commonParameterSuffixes[(size_t)control]);
    // This layout follows the available height, including each numeric field.
    common->useCompactGrid(true);
    content->add(common,76);
    content->add(new LayerInputOptionsPanel(processor,index),32);
    common->setOnValueChange([&processor,common,prefix]{
        const std::array<const char*,7> names {"Gain","Attack","Release","Cutoff","Reverb","Comp","PreGainDb"};
        for(int i=0;i<7;++i)if(auto* p=processor.parameters.getParameter(prefix+names[(size_t)i]))
            p->setValueNotifyingHost(p->convertTo0to1(common->value(i)));
    });
    auto* learnPanel=new LayerMidiLearnPanel(processor,index);
    learnPanel->getProperties().set("learnPanel", true);
    content->add(new SideBySideEditorPanel(
        new LayerEffectButtons(std::move(reverbCallback), std::move(compressorCallback),
                               {}, std::move(eqCallback)),
        learnPanel, 1032, 45), 45);
    content->setSize(1060,708);
    return content;
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showHammondEditor()
{
    if(processor.layerType(index)!=ClassicPlayerAudioProcessor::LayerType::hammond)return;
    if (dockCallback && dockCallback({}, {}, 880, true))
    {
        const juce::Component::SafePointer<LayerStrip> dockSafe(this);
        auto content = createHammondEditorContent(processor, index,
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showReverbEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showCompressorEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showChorusEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showEqEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->saveLayerPreset(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->loadLayerPreset(); });
        dockCallback(layerTitle.getText(),
                     static_cast<EngineEditorPage&>(*content).releaseForDock(), 1060, false);
        return;
    }
    class Window final : public juce::DocumentWindow
    {
    public:
        Window(std::unique_ptr<juce::Component> content, juce::Component* owner)
            :DocumentWindow("Hammond",juce::Colour(panel),juce::DocumentWindow::closeButton)
        {
            setLookAndFeel(&classicLookAndFeel);
            setUsingNativeTitleBar(true);
            setContentOwned(content.release(),false);
            auto& displays=juce::Desktop::getInstance().getDisplays();
            const auto appBounds=owner!=nullptr&&owner->getTopLevelComponent()!=nullptr
                ? owner->getTopLevelComponent()->getScreenBounds():juce::Rectangle<int>{};
            const auto* display=appBounds.isEmpty()?displays.getPrimaryDisplay()
                                                    :displays.getDisplayForRect(appBounds);
            const auto screen=display!=nullptr?display->userArea.toNearestInt()
                                               :juce::Rectangle<int>(0,0,1280,800);
            const auto usable=screen.reduced(8);
            const auto visibleAppBounds=appBounds.getIntersection(screen);
            const auto centre=visibleAppBounds.isEmpty()?screen.getCentre()
                                                        :visibleAppBounds.getCentre();
            // Keep the SF2-sized editor on a notebook, but use the available
            // desktop area for the larger controls shown in the reference.
            const bool roomyDisplay = usable.getWidth() >= 1400 && usable.getHeight() >= 820;
            const auto width=juce::jmax(1,juce::jmin(roomyDisplay ? 1180 : 982,usable.getWidth()));
            const auto height=juce::jmax(1,juce::jmin(roomyDisplay ? 700 : 570,usable.getHeight()));
            const auto x=juce::jlimit(usable.getX(),usable.getRight()-width,centre.x-width/2);
            const auto y=juce::jlimit(usable.getY(),usable.getBottom()-height,centre.y-height/2);
            setBounds(x,y,width,height);
        }
        ~Window() override { clearContentComponent();setLookAndFeel(nullptr); }
        void resized() override
        {
            DocumentWindow::resized();
            if(auto* content=getContentComponent())
            {
                const auto availableWidth = juce::jmax(1, getWidth() - 12);
                const auto availableHeight = juce::jmax(1, getHeight() - 32);
                const auto scale = juce::jmin((float) availableWidth / 1060.0f,
                                              (float) availableHeight / 708.0f);
                content->setTransform({});
                content->setBounds(0, 0, 1060, 708);
                content->setTransform(juce::AffineTransform::scale(scale).translated(
                    ((float)availableWidth - 1060.0f * scale) * 0.5f,
                    ((float)availableHeight - 708.0f * scale) * 0.5f));
            }
        }
        void closeButtonPressed() override { exitModalState(0); }
    };
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto* window=new Window(createHammondEditorContent(processor, index,
        [safe] { if (safe != nullptr) safe->showReverbEditor(); },
        [safe] { if (safe != nullptr) safe->showCompressorEditor(); },
        [safe] { if (safe != nullptr) safe->showChorusEditor(); },
        [safe] { if (safe != nullptr) safe->showEqEditor(); },
        [safe] { if (safe != nullptr) safe->saveLayerPreset(); },
        [safe] { if (safe != nullptr) safe->loadLayerPreset(); }), this);
    window->enterModalState(true,juce::ModalCallbackFunction::create([safe](int){if(safe!=nullptr)safe->refresh();}),true);
}
std::unique_ptr<juce::Component> createElectricPianoEditorContent(ClassicPlayerAudioProcessor& processor,
                                                             int index,
                                                             std::function<void()> reverbCallback,
                                                             std::function<void()> compressorCallback,
                                                             std::function<void()> chorusCallback,
                                                             std::function<void()> eqCallback,
                                                             std::function<void()> saveLayerCallback,
                                                             std::function<void()> loadLayerCallback)
{
    auto content=std::make_unique<EngineEditorPage>(
        localizedUiText("PIANO ELÉTRICO - TIMBRE - BARK - VARI-PAN",activeUiLanguage.load()));
    content->add(new ElectricPianoEditorPanel(processor,index,[](const juce::String& key){return localizedUiText(key,activeUiLanguage.load());}),420);
    content->add(new LayerPresetFilePanel(std::move(saveLayerCallback),
                                          std::move(loadLayerCallback)),25);
    content->add(new LayerRoutingEditorPanel(processor,index),156);
    const auto prefix="layer"+juce::String(index+1);
    const auto value=[&processor,prefix](const char* name){return processor.parameters.getRawParameterValue(prefix+name)->load();};
    auto* common=new KnobEditorPanel({
        {"VOLUME",value("Gain"),0,100,1,0},
        {"RELEASE",value("Release"),0,100,1,0},{"CUTOFF",value("Cutoff"),0,100,1,0},
        {"REVERB",value("Reverb"),0,100,1,0},{"COMP",value("Comp"),0,100,1,0},
        {"GAIN MOTOR dB",value("PreGainDb"),-18,18,0.1f,1}},6);
    const std::array<const char*,6> commonParameterSuffixes {
        "Gain","Release","Cutoff","Reverb","Comp","PreGainDb"
    };
    for(int control=0;control<(int)commonParameterSuffixes.size();++control)
        common->bindParameter(control,processor.parameters,
                              prefix+commonParameterSuffixes[(size_t)control]);
    // This layout follows the available height, including each numeric field.
    common->useCompactGrid(true);
    content->add(common,76);
    content->add(new LayerInputOptionsPanel(processor,index),32);
    common->setOnValueChange([&processor,common,prefix]{
        const std::array<const char*,6> names {"Gain","Release","Cutoff","Reverb","Comp","PreGainDb"};
        for(int i=0;i<6;++i)if(auto* p=processor.parameters.getParameter(prefix+names[(size_t)i]))
            p->setValueNotifyingHost(p->convertTo0to1(common->value(i)));
    });
    auto* learnPanel=new LayerMidiLearnPanel(processor,index);
    learnPanel->getProperties().set("learnPanel", true);
    content->add(new SideBySideEditorPanel(
        new LayerEffectButtons(std::move(reverbCallback), std::move(compressorCallback),
                               {}, std::move(eqCallback)),
        learnPanel, 1032, 45), 45);
    content->setSize(1060,708);
    return content;
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showElectricPianoEditor()
{
    if(processor.layerType(index)!=ClassicPlayerAudioProcessor::LayerType::electricPiano)return;
    if (dockCallback && dockCallback({}, {}, 880, true))
    {
        const juce::Component::SafePointer<LayerStrip> dockSafe(this);
        auto content = createElectricPianoEditorContent(processor, index,
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showReverbEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showCompressorEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showChorusEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->showEqEditor(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->saveLayerPreset(); },
            [dockSafe] { if (dockSafe != nullptr) dockSafe->loadLayerPreset(); });
        dockCallback(layerTitle.getText(),
                     static_cast<EngineEditorPage&>(*content).releaseForDock(), 1060, false);
        return;
    }
    class Window final : public juce::DocumentWindow
    {
    public:
        Window(std::unique_ptr<juce::Component> content, juce::Component* owner)
            :DocumentWindow("Classic Rhodes",juce::Colour(panel),juce::DocumentWindow::closeButton)
        {
            setLookAndFeel(&classicLookAndFeel);
            setUsingNativeTitleBar(true);
            setContentOwned(content.release(),false);
            auto& displays=juce::Desktop::getInstance().getDisplays();
            const auto appBounds=owner!=nullptr&&owner->getTopLevelComponent()!=nullptr
                ? owner->getTopLevelComponent()->getScreenBounds():juce::Rectangle<int>{};
            const auto* display=appBounds.isEmpty()?displays.getPrimaryDisplay()
                                                    :displays.getDisplayForRect(appBounds);
            const auto screen=display!=nullptr?display->userArea.toNearestInt()
                                               :juce::Rectangle<int>(0,0,1280,800);
            const auto usable=screen.reduced(8);
            const auto visibleAppBounds=appBounds.getIntersection(screen);
            const auto centre=visibleAppBounds.isEmpty()?screen.getCentre()
                                                        :visibleAppBounds.getCentre();
            // Keep the SF2-sized editor on a notebook, but use the available
            // desktop area for the larger controls shown in the reference.
            const bool roomyDisplay = usable.getWidth() >= 1400 && usable.getHeight() >= 820;
            const auto width=juce::jmax(1,juce::jmin(roomyDisplay ? 1180 : 982,usable.getWidth()));
            const auto height=juce::jmax(1,juce::jmin(roomyDisplay ? 700 : 570,usable.getHeight()));
            const auto x=juce::jlimit(usable.getX(),usable.getRight()-width,centre.x-width/2);
            const auto y=juce::jlimit(usable.getY(),usable.getBottom()-height,centre.y-height/2);
            setBounds(x,y,width,height);
        }
        ~Window() override { clearContentComponent();setLookAndFeel(nullptr); }
        void resized() override
        {
            DocumentWindow::resized();
            if(auto* content=getContentComponent())
            {
                const auto availableWidth = juce::jmax(1, getWidth() - 12);
                const auto availableHeight = juce::jmax(1, getHeight() - 32);
                const auto scale = juce::jmin((float) availableWidth / 1060.0f,
                                              (float) availableHeight / 708.0f);
                content->setTransform({});
                content->setBounds(0, 0, 1060, 708);
                content->setTransform(juce::AffineTransform::scale(scale).translated(
                    ((float)availableWidth - 1060.0f * scale) * 0.5f,
                    ((float)availableHeight - 708.0f * scale) * 0.5f));
            }
        }
        void closeButtonPressed() override { exitModalState(0); }
    };
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto* window=new Window(createElectricPianoEditorContent(processor, index,
        [safe] { if (safe != nullptr) safe->showReverbEditor(); },
        [safe] { if (safe != nullptr) safe->showCompressorEditor(); },
        [safe] { if (safe != nullptr) safe->showChorusEditor(); },
        [safe] { if (safe != nullptr) safe->showEqEditor(); },
        [safe] { if (safe != nullptr) safe->saveLayerPreset(); },
        [safe] { if (safe != nullptr) safe->loadLayerPreset(); }), this);
    window->enterModalState(true,juce::ModalCallbackFunction::create([safe](int){if(safe!=nullptr)safe->refresh();}),true);
}

void ClassicPlayerAudioProcessorEditor::LayerStrip::showNordOrganEditor()
{
    if (processor.layerType(index) != ClassicPlayerAudioProcessor::LayerType::nordOrgan) return;
    if (dockCallback && dockCallback({}, {}, 700, true))
    {
        auto content = std::make_unique<NordOrganEditorPanel>(processor, index);
        content->setSize(790, 430);
        dockCallback(layerTitle.getText(), { content.release() }, 790, true);
        return;
    }
    class Window final : public juce::DocumentWindow
    {
    public:
        Window(std::unique_ptr<juce::Component> content, juce::Component* owner)
            : DocumentWindow("Nord Organ", juce::Colour(panel), juce::DocumentWindow::closeButton)
        {
            setLookAndFeel(&classicLookAndFeel);
            setUsingNativeTitleBar(true);
            setContentOwned(content.release(), false);
            auto& displays = juce::Desktop::getInstance().getDisplays();
            const auto appBounds = owner != nullptr && owner->getTopLevelComponent() != nullptr
                ? owner->getTopLevelComponent()->getScreenBounds() : juce::Rectangle<int>{};
            const auto* display = appBounds.isEmpty() ? displays.getPrimaryDisplay()
                                                       : displays.getDisplayForRect(appBounds);
            const auto screen = display != nullptr ? display->userArea.toNearestInt()
                                                    : juce::Rectangle<int>(0, 0, 1280, 800);
            const auto usable = screen.reduced(8);
            const auto width = juce::jmin(790, usable.getWidth());
            const auto height = juce::jmin(466, usable.getHeight());
            const auto centre = appBounds.isEmpty() ? screen.getCentre() : appBounds.getIntersection(screen).getCentre();
            setBounds(juce::jlimit(usable.getX(), usable.getRight() - width, centre.x - width / 2),
                      juce::jlimit(usable.getY(), usable.getBottom() - height, centre.y - height / 2),
                      width, height);
        }
        ~Window() override { clearContentComponent(); setLookAndFeel(nullptr); }
        void closeButtonPressed() override { exitModalState(0); }
    };
    const juce::Component::SafePointer<LayerStrip> safe(this);
    auto content = std::make_unique<NordOrganEditorPanel>(processor, index);
    auto* window = new Window(std::move(content), this);
    window->enterModalState(true,
        juce::ModalCallbackFunction::create([safe](int) { if (safe != nullptr) safe->refresh(); }), true);
}

std::unique_ptr<juce::Component> createAnalogCommonControls(ClassicPlayerAudioProcessor& processor, int layer)
{
    auto controls = std::make_unique<KnobEditorPanel>(std::initializer_list<KnobEditorSpec>{
        { "VOLUME", 80, 0, 100, 1, 0 },
        { "ATTACK", 5, 0, 100, 0.1f, 1 },
        { "RELEASE", 50, 0, 100, 1, 0 },
        { "CUTOFF", 100, 0, 100, 0, 2 },
        { "REVERB", 0, 0, 100, 1, 0 },
        { "COMP", 0, 0, 100, 1, 0 },
        { "GAIN MOTOR dB", 0, -18, 18, 0.1f, 1 }
    }, 7);
    const auto prefix = "layer" + juce::String(layer + 1);
    const std::array<const char*, 7> suffixes { "Gain", "Attack", "Release", "Cutoff", "Reverb", "Comp", "PreGainDb" };
    for (int i = 0; i < 7; ++i)
        controls->bindParameter(i, processor.parameters, prefix + suffixes[(size_t) i]);
    controls->useCompactGrid(false);
    return controls;
}
