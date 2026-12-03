#include "OrganEngine.h"
#include <cmath>

namespace
{
constexpr float twoPi = juce::MathConstants<float>::twoPi;
// 16', 5 1/3', 8', 4', 2 2/3', 2', 1 3/5', 1 1/3', 1'
constexpr std::array<int, 9> barOffsets {-12, 7, 0, 12, 19, 24, 28, 31, 36};
constexpr float wheelGain = 0.055f;   // one drawbar at 8 on one key
constexpr float outputGain = 0.9f;
constexpr float clickLevel = 0.40f;

struct SineTable
{
    std::array<float, 4097> v {};
    SineTable() { for (size_t i = 0; i < v.size(); ++i) v[i] = std::sin(twoPi * (float) i / 4096.0f); }
    float operator()(double p) const
    {
        const double x = p * 4096.0;
        const int i = juce::jlimit(0, 4095, (int) x);
        return v[(size_t) i] + (float) (x - i) * (v[(size_t) i + 1] - v[(size_t) i]);
    }
};
const SineTable sine;

// Generator taper: the lowest wheels are weaker and the level climbs gently with pitch.
float wheelTaper(double hz)
{
    const float low = (float) (hz * hz / (hz * hz + 45.0 * 45.0));
    return low * juce::jlimit(0.7f, 1.3f, (float) std::pow(hz / 440.0, 0.14));
}

float barLevel(int position) { return position <= 0 ? 0.0f : std::pow(10.0f, (float) (position - 8) * 3.0f / 20.0f); }
}

const std::vector<OrganEngine::Preset>& OrganEngine::presets()
{
    const auto make = [](std::array<int, 9> b, int perc, int vib, int rotor,
                         float dr, float ck, float rv)
    {
        Params p;
        p.bars = b;
        p.percussion = perc;
        p.vibrato = vib;
        p.leslie = rotor;
        p.drive = dr;
        p.click = ck;
        p.reverb = rv;
        return p;
    };
    static const std::vector<Preset> list {
        {"Jazz 888",        make({8,8,8,0,0,0,0,0,0}, 2, 0, 1, 0.10f, 0.25f, 0.12f)},
        {"Gospel",          make({8,8,8,8,0,0,0,0,8}, 0, 6, 1, 0.15f, 0.25f, 0.22f)},
        {"Full Organ",      make({8,8,8,8,8,8,8,8,8}, 0, 6, 2, 0.20f, 0.20f, 0.20f)},
        {"Rock",            make({8,8,8,8,6,0,0,0,0}, 0, 0, 2, 0.65f, 0.35f, 0.10f)},
        {"Ballad",          make({8,0,8,0,0,0,0,0,4}, 0, 6, 1, 0.05f, 0.10f, 0.30f)},
        {"Percussive Jazz", make({8,8,8,0,0,0,0,0,0}, 1, 3, 0, 0.12f, 0.30f, 0.12f)},
        {"Cathedral",       make({6,4,8,7,2,4,0,2,3}, 0, 4, 1, 0.00f, 0.05f, 0.65f)},
    };
    return list;
}

OrganEngine::Params OrganEngine::validated(Params p)
{
    const auto unit = [](float x, float fallback) { return std::isfinite(x) ? juce::jlimit(0.0f, 1.0f, x) : fallback; };
    const Params d;
    for (auto& b : p.bars) b = juce::jlimit(0, 8, b);
    p.percussion = juce::jlimit(0, 2, p.percussion);
    p.vibrato = juce::jlimit(0, 6, p.vibrato);
    p.leslie = juce::jlimit(0, 2, p.leslie);
    p.drive = unit(p.drive, d.drive);
    p.click = unit(p.click, d.click);
    p.leakage = unit(p.leakage, d.leakage);
    p.reverb = unit(p.reverb, d.reverb);
    p.volume = unit(p.volume, d.volume);
    p.mics = juce::jlimit(0, 2, p.mics);
    p.hornSpeed = unit(p.hornSpeed, d.hornSpeed);
    p.drumSpeed = unit(p.drumSpeed, d.drumSpeed);
    p.drumGain = unit(p.drumGain, d.drumGain);
    p.distance = unit(p.distance, d.distance);
    p.reflections = unit(p.reflections, d.reflections);
    p.acceleration = unit(p.acceleration, d.acceleration);
    p.tune = unit(p.tune, d.tune);
    p.clickOff = unit(p.clickOff, d.clickOff);
    p.percLevel = unit(p.percLevel, d.percLevel);
    p.percDecay = unit(p.percDecay, d.percDecay);
    p.vibRate = unit(p.vibRate, d.vibRate);
    p.vibAmount = unit(p.vibAmount, d.vibAmount);
    p.hornWidth = unit(p.hornWidth, d.hornWidth);
    p.drumWidth = unit(p.drumWidth, d.drumWidth);
    p.dryLevel = unit(p.dryLevel, d.dryLevel);
    return p;
}

juce::ValueTree OrganEngine::toValueTree(const Params& source)
{
    const auto p = validated(source);
    juce::ValueTree t("OrganParams");
    for (int i = 0; i < 9; ++i) t.setProperty("bar" + juce::String(i), p.bars[(size_t) i], nullptr);
    t.setProperty("perc", p.percussion, nullptr);
    t.setProperty("percSoft", p.percSoft, nullptr);
    t.setProperty("percSlow", p.percSlow, nullptr);
    t.setProperty("vibrato", p.vibrato, nullptr);
    t.setProperty("leslie", p.leslie, nullptr);
    t.setProperty("drive", p.drive, nullptr);
    t.setProperty("click", p.click, nullptr);
    t.setProperty("leakage", p.leakage, nullptr);
    t.setProperty("reverb", p.reverb, nullptr);
    t.setProperty("volume", p.volume, nullptr);
    t.setProperty("rotaryPower", p.rotaryPower, nullptr);
    t.setProperty("mics", p.mics, nullptr);
    t.setProperty("hornSpeed", p.hornSpeed, nullptr);
    t.setProperty("drumSpeed", p.drumSpeed, nullptr);
    t.setProperty("drumGain", p.drumGain, nullptr);
    t.setProperty("distance", p.distance, nullptr);
    t.setProperty("reflections", p.reflections, nullptr);
    t.setProperty("acceleration", p.acceleration, nullptr);
    t.setProperty("tune", p.tune, nullptr);
    t.setProperty("clickOff", p.clickOff, nullptr);
    t.setProperty("percLevel", p.percLevel, nullptr);
    t.setProperty("percDecay", p.percDecay, nullptr);
    t.setProperty("vibRate", p.vibRate, nullptr);
    t.setProperty("vibAmount", p.vibAmount, nullptr);
    t.setProperty("hornWidth", p.hornWidth, nullptr);
    t.setProperty("drumWidth", p.drumWidth, nullptr);
    t.setProperty("dryLevel", p.dryLevel, nullptr);
    return t;
}

OrganEngine::Params OrganEngine::fromValueTree(const juce::ValueTree& t)
{
    Params p;
    for (int i = 0; i < 9; ++i) p.bars[(size_t) i] = t.getProperty("bar" + juce::String(i), p.bars[(size_t) i]);
    p.percussion = t.getProperty("perc", p.percussion);
    p.percSoft = t.getProperty("percSoft", p.percSoft);
    p.percSlow = t.getProperty("percSlow", p.percSlow);
    p.vibrato = t.getProperty("vibrato", p.vibrato);
    p.leslie = t.getProperty("leslie", p.leslie);
    p.drive = t.getProperty("drive", p.drive);
    p.click = t.getProperty("click", p.click);
    p.leakage = t.getProperty("leakage", p.leakage);
    p.reverb = t.getProperty("reverb", p.reverb);
    p.volume = t.getProperty("volume", p.volume);
    p.rotaryPower = t.getProperty("rotaryPower", p.rotaryPower);
    p.mics = t.getProperty("mics", p.mics);
    p.hornSpeed = t.getProperty("hornSpeed", p.hornSpeed);
    p.drumSpeed = t.getProperty("drumSpeed", p.drumSpeed);
    p.drumGain = t.getProperty("drumGain", p.drumGain);
    p.distance = t.getProperty("distance", p.distance);
    p.reflections = t.getProperty("reflections", p.reflections);
    p.acceleration = t.getProperty("acceleration", p.acceleration);
    p.tune = t.getProperty("tune", p.tune);
    p.clickOff = t.getProperty("clickOff", p.clickOff);
    p.percLevel = t.getProperty("percLevel", p.percLevel);
    p.percDecay = t.getProperty("percDecay", p.percDecay);
    p.vibRate = t.getProperty("vibRate", p.vibRate);
    p.vibAmount = t.getProperty("vibAmount", p.vibAmount);
    p.hornWidth = t.getProperty("hornWidth", p.hornWidth);
    p.drumWidth = t.getProperty("drumWidth", p.drumWidth);
    p.dryLevel = t.getProperty("dryLevel", p.dryLevel);
    return validated(p);
}

int OrganEngine::wheelFor(int note, int bar)
{
    int n = note + barOffsets[(size_t) bar];
    while (n < lowestWheelNote) n += 12;                 // foldback, bottom
    while (n >= lowestWheelNote + numWheels) n -= 12;    // foldback, top
    return n - lowestWheelNote;
}

float OrganEngine::random()
{
    seed = seed * 1664525u + 1013904223u;
    return (float) (seed >> 8) / 16777216.0f;
}

float OrganEngine::read(const std::vector<float>& line, int writePos, float delaySamples)
{
    const int size = (int) line.size(), whole = (int) delaySamples;
    const int a = (writePos - whole + size) % size, b = (a + size - 1) % size;
    return line[(size_t) a] + (delaySamples - (float) whole) * (line[(size_t) b] - line[(size_t) a]);
}

void OrganEngine::prepare(double sampleRate, int maxBlock)
{
    rate = sampleRate > 0 ? sampleRate : 48000.0;
    for (int i = 0; i < numWheels; ++i)
    {
        const double hz = 440.0 * std::exp2((lowestWheelNote + i - 69) / 12.0);
        step[(size_t) i] = hz < rate * 0.45 ? hz / rate : 0.0;
        taper[(size_t) i] = wheelTaper(hz);
    }
    mono.assign((size_t) juce::jmax(1, maxBlock), 0.0f);
    oversampling = std::make_unique<juce::dsp::Oversampling<float>>(
        1, 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true);
    oversampling->initProcessing(mono.size());
    vibLine.assign((size_t) (rate * 0.02) + 4, 0.0f);
    hornLine.assign(vibLine.size(), 0.0f);
    drumLine.assign(vibLine.size(), 0.0f);
    for (auto& b : bars) b.reset(rate, 0.01);
    for (auto* s : {&drive, &leakage, &volume, &expression, &midiVolume, &vibDepth, &vibWet}) s->reset(rate, 0.02);
    reverb.setSampleRate(rate);
    crossover.prepare({rate, (juce::uint32) mono.size(), 1});
    crossover.setCutoffFrequency(800.0f);
    reset();
}

void OrganEngine::reset()
{
    keys = {};
    sustain = false;
    percEnv = 0;
    for (int i = 0; i < numWheels; ++i) phase[(size_t) i] = std::fmod(i * 0.61803398875, 1.0);
    for (auto& b : bars) b.setCurrentAndTargetValue(0);
    for (auto* s : {&drive, &leakage, &volume, &vibDepth, &vibWet}) s->setCurrentAndTargetValue(0);
    expression.setCurrentAndTargetValue(1);
    midiVolume.setCurrentAndTargetValue(1);
    std::fill(vibLine.begin(), vibLine.end(), 0.0f);
    std::fill(hornLine.begin(), hornLine.end(), 0.0f);
    std::fill(drumLine.begin(), drumLine.end(), 0.0f);
    vibPos = rotorPos = 0;
    hornSpeed = drumSpeed = dcX = dcY = lastNoise = offNoise = 0;
    crossover.reset();
    hornTop = {};
    if (oversampling) oversampling->reset();
    reverb.reset();
    primed = false;
}

bool OrganEngine::isActive() const
{
    for (const auto& k : keys)
        if (k.sounding) return true;
    return false;
}

void OrganEngine::noteOn(int note, const Params& p)
{
    bool anyHeld = false;
    for (const auto& k : keys) anyHeld = anyHeld || k.down;
    auto& k = keys[(size_t) note];
    k.down = true;
    k.sustained = false;
    k.sounding = true;
    // Nine contacts that do not close at the same instant: that is the key click.
    for (int b = 0; b < 9; ++b)
    {
        auto& c = k.contacts[(size_t) b];
        c.wheel = wheelFor(note, b);
        c.delay = (int) (random() * p.click * 0.006 * rate);
    }
    k.noise = p.click * clickLevel;
    if (! anyHeld && p.percussion != 0)    // single-triggered, like the B3
    {
        percHarmonic = p.percussion;
        percEnv = (p.percSoft ? 0.5f : 1.0f) * 2.0f * p.percLevel;
        percStep = (float) std::exp(std::log(0.001) / (rate * (p.percSlow ? 1.1 : 0.35) * std::pow(4.0, (double) p.percDecay - 0.5)));
    }
}

void OrganEngine::noteOff(int note)
{
    auto& k = keys[(size_t) note];
    if (! k.down) return;
    k.down = false;
    k.sustained = sustain;
    if (! sustain) k.noise = juce::jmax(k.noise, offNoise);   // contacts opening
}

void OrganEngine::handle(const juce::MidiMessage& m, const Params& p)
{
    if (m.isNoteOn())
    {
        noteOn(m.getNoteNumber(), p);
        keys[(size_t) m.getNoteNumber()].gain = p.velocityFromNote ? m.getFloatVelocity() : 1.0f;
    }
    else if (m.isNoteOff())
    {
        offNoise = p.click * clickLevel * p.clickOff;
        noteOff(m.getNoteNumber());
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        for (auto& k : keys) k.down = k.sustained = false;
    else if (m.isController())
    {
        const float v = (float) m.getControllerValue() / 127.0f;
        switch (m.getControllerNumber())
        {
            case 7:  midiVolume.setTargetValue(v); break;
            case 11: expression.setTargetValue(v); break;
            case 64:
                sustain = m.getControllerValue() >= 64;
                if (! sustain) for (auto& k : keys) k.sustained = false;
                break;
            case 121:
                sustain = false;
                for (auto& k : keys) k.sustained = false;
                midiVolume.setTargetValue(1);
                expression.setTargetValue(1);
                break;
            default: break;
        }
    }
}

// Tonewheels, percussion, leakage and click into mono[start, start + count).
float OrganEngine::render(int start, int count, const Params& p, double tuning)
{
    const float attack = 1.0f / (float) (rate * 0.0012);
    const float swellIn = p.attackSeconds > 0.0f ? 1.0f / (float) (rate * p.attackSeconds) : 1.0f;
    const float release = 1.0f / (float) (rate * juce::jlimit(0.003, 20.0, (double) p.releaseSeconds));
    const float noiseDecay = (float) std::exp(-1.0 / (rate * 0.0015));
    std::array<int, numKeys> active {};
    int activeCount = 0;
    for (int n = 0; n < numKeys; ++n)
        if (keys[(size_t) n].sounding) active[(size_t) activeCount++] = n;

    float peak = 0;
    std::array<float, numWheels> amp {};
    for (int s = start; s < start + count; ++s)
    {
        std::array<float, 9> bar;
        for (size_t b = 0; b < 9; ++b) bar[b] = bars[b].getNextValue();
        const float leak = leakage.getNextValue();
        amp.fill(0.0f);
        float noise = 0;
        for (int i = 0; i < activeCount; ++i)
        {
            auto& k = keys[(size_t) active[(size_t) i]];
            const bool held = k.down || k.sustained;
            bool alive = held;
            float keyEnv = 0;
            for (size_t b = 0; b < 9; ++b)
            {
                auto& c = k.contacts[b];
                if (held)
                {
                    if (c.delay > 0) --c.delay;
                    else c.level = juce::jmin(1.0f, c.level + juce::jmin(swellIn, p.click > 0.01f ? attack * (1.0f + p.click * 8.0f) : attack * 0.25f));
                }
                else
                    c.level = juce::jmax(0.0f, c.level - release);
                if (c.level > 0)
                {
                    alive = true;
                    amp[(size_t) c.wheel] += bar[b] * c.level * k.gain;
                    keyEnv = juce::jmax(keyEnv, c.level);
                }
            }
            // Percussion taps the 4' (2nd) or 2 2/3' (3rd) wheel of the key.
            if (percEnv > 1.0e-5f)
                amp[(size_t) k.contacts[percHarmonic == 1 ? 3u : 4u].wheel] += percEnv * keyEnv * 1.1f * k.gain;
            // Leakage: neighbouring wheels bleed into the key.
            if (leak > 0 && keyEnv > 0)
            {
                const int w = k.contacts[2].wheel;
                amp[(size_t) juce::jmin(numWheels - 1, w + 1)] += leak * 0.012f * keyEnv;
                amp[(size_t) juce::jmax(0, w - 1)] += leak * 0.012f * keyEnv;
                amp[(size_t) juce::jmin(numWheels - 1, w + 43)] += leak * 0.008f * keyEnv;
            }
            if (k.noise > 1.0e-5f)
            {
                noise += (random() * 2.0f - 1.0f) * k.noise;
                k.noise *= noiseDecay;
            }
            k.sounding = alive;
        }
        percEnv *= percStep;
        if (percEnv < 1.0e-5f) percEnv = 0;

        // Differenced noise: the click is mostly treble.
        float sum = noise - 0.85f * lastNoise;
        lastNoise = noise;
        for (size_t w = 0; w < numWheels; ++w)
        {
            if (amp[w] != 0.0f && step[w] > 0)
                sum += sine(phase[w]) * amp[w] * taper[w] * wheelGain;
            phase[w] += step[w] * tuning;
            if (phase[w] >= 1.0) phase[w] -= 1.0;
        }
        mono[(size_t) s] = sum;
        peak = juce::jmax(peak, std::abs(sum));
    }
    return peak;
}

void OrganEngine::process(juce::AudioBuffer<float>& out, const juce::MidiBuffer& midi, const Params& p)
{
    juce::ScopedNoDenormals noDenormals;
    const int total = out.getNumSamples(), chunk = (int) mono.size();
    if (total <= 0 || chunk <= 0) return;

    for (size_t b = 0; b < 9; ++b)   // percussion borrows the 1' contact: it stays, 10 dB down
        bars[b].setTargetValue(barLevel(p.bars[b]) * (b == 8 && p.percussion != 0 ? 0.32f : 1.0f));
    drive.setTargetValue(juce::jlimit(0.0f, 1.0f, p.drive));
    leakage.setTargetValue(juce::jlimit(0.0f, 1.0f, p.leakage));
    volume.setTargetValue(juce::jlimit(0.0f, 1.0f, p.volume));
    static constexpr std::array<float, 3> depthMs {0.18f, 0.36f, 0.60f};
    vibDepth.setTargetValue(p.vibrato <= 0 ? 0.0f : depthMs[(size_t) ((p.vibrato - 1) % 3)] * 2.0f * p.vibAmount);
    vibWet.setTargetValue(p.vibrato <= 0 ? 0.0f : p.vibrato <= 3 ? 1.0f : 0.35f);

    const double vibHz = 6.9 * std::exp2((double) p.vibRate - 0.5);
    // Master tune: half a semitone either way.
    const double tuning = std::exp2(((double) p.tune - 0.5) / 12.0);
    juce::Reverb::Parameters rp;
    rp.roomSize = 0.55f;
    rp.damping = 0.5f;
    rp.width = 1.0f;
    rp.wetLevel = p.reverb * 0.22f;
    rp.dryLevel = 0.5f;           // juce::Reverb scales dry by 2
    reverb.setParameters(rp);

    const float hornScale = std::exp2(p.hornSpeed - 0.5f), drumScale = std::exp2(p.drumSpeed - 0.5f);
    const float hornTarget = hornScale * (p.leslie == 0 ? 0.0f : p.leslie == 1 ? 1.30f : 6.35f);
    const float drumTarget = drumScale * (p.leslie == 0 ? 0.0f : p.leslie == 1 ? 1.20f : 5.9f);
    const float lag = std::pow(4.0f, 0.5f - p.acceleration);   // higher acceleration = shorter ramps
    const float drumLevel = 2.0f * p.drumGain;
    const float swing = 1.3f - p.distance;                     // far microphones hear less movement
    const float room = 0.45f * p.reflections;
    const double micShift = p.mics == 0 ? 0.30 : p.mics == 1 ? 0.14 : 0.0;
    const float horn6k = 1.0f - std::exp(-twoPi * 6500.0f / (float) rate);
    // One-pole rotor inertia: the light horn speeds up much quicker than the drum.
    const auto inertia = [this](double seconds) { return 1.0f - (float) std::exp(-1.0 / (rate * seconds)); };
    const float hornUp = inertia(0.35 * lag), hornDown = inertia(0.5 * lag), drumUp = inertia(1.8 * lag), drumDown = inertia(1.5 * lag);

    // The first block after a reset starts at the requested settings instead of ramping up from zero.
    if (! primed)
    {
        primed = true;
        for (auto& b : bars) b.setCurrentAndTargetValue(b.getTargetValue());
        for (auto* s : {&drive, &leakage, &volume, &vibDepth, &vibWet}) s->setCurrentAndTargetValue(s->getTargetValue());
        hornSpeed = hornTarget;
        drumSpeed = drumTarget;
    }
    auto event = midi.cbegin();
    for (int offset = 0; offset < total;)
    {
        while (event != midi.cend() && (*event).samplePosition <= offset)
        {
            handle((*event).getMessage(), p);
            ++event;
        }
        int end = juce::jmin(total, offset + chunk);
        if (event != midi.cend()) end = juce::jmin(end, juce::jmax(offset + 1, (*event).samplePosition));
        const int count = end - offset;

        render(0, count, p, tuning);

        // Scanner vibrato / chorus.
        for (int s = 0; s < count; ++s)
        {
            const float dry = mono[(size_t) s];
            vibLine[(size_t) vibPos] = dry;
            const float wet = vibWet.getNextValue(), depth = vibDepth.getNextValue();
            vibPhase += vibHz / rate;
            if (vibPhase >= 1.0) vibPhase -= 1.0;
            const float delay = (float) ((0.0008 + 0.001 * depth * (1.0f + sine(vibPhase))) * rate);
            mono[(size_t) s] = dry + wet * (read(vibLine, vibPos, delay) - dry);
            vibPos = (vibPos + 1) % (int) vibLine.size();
        }

        // Tube-style drive, 2x oversampled to keep the aliasing down.
        {
            float* data = mono.data();
            juce::dsp::AudioBlock<float> block(&data, 1, (size_t) count);
            auto up = oversampling->processSamplesUp(block);
            const float d = drive.skip(count);
            const float pre = 1.0f + d * d * 14.0f, bias = 0.15f * d;
            const float zero = std::tanh(bias), post = (1.0f + d * d * 1.8f) / pre;
            auto* x = up.getChannelPointer(0);
            for (size_t i = 0; i < up.getNumSamples(); ++i)
            {
                const float shaped = (std::tanh(x[i] * pre + bias) - zero) * post;
                x[i] += juce::jmin(1.0f, d * 4.0f) * (shaped - x[i]);
            }
            oversampling->processSamplesDown(block);
        }

        // Leslie: horn above 800 Hz and drum below, each heard by two virtual microphones.
        float* left = out.getWritePointer(0, offset);
        float* right = out.getNumChannels() > 1 ? out.getWritePointer(1, offset) : nullptr;
        for (int s = 0; s < count; ++s)
        {
            const float x = mono[(size_t) s];
            const float y = x - dcX + 0.9995f * dcY;   // DC blocker
            dcX = x;
            dcY = y;
            float low = 0, high = 0;
            crossover.processSample(0, y, low, high);
            hornTop[0] += horn6k * (high - hornTop[0]);
            hornTop[1] += horn6k * (hornTop[0] - hornTop[1]);
            high = hornTop[1];
            hornLine[(size_t) rotorPos] = high;
            drumLine[(size_t) rotorPos] = low;
            hornSpeed += (hornTarget - hornSpeed) * (hornTarget > hornSpeed ? hornUp : hornDown);
            drumSpeed += (drumTarget - drumSpeed) * (drumTarget > drumSpeed ? drumUp : drumDown);
            hornPhase += hornSpeed / rate;
            drumPhase += drumSpeed / rate;
            if (hornPhase >= 1.0) hornPhase -= 1.0;
            if (drumPhase >= 1.0) drumPhase -= 1.0;

            float horns[2], drums[2], walls[2];
            for (int mic = 0; mic < 2; ++mic)
            {
                const double shift = mic == 0 ? 0.0 : micShift;
                const auto wrap = [](double a) { return a - std::floor(a); };
                const float h = sine(wrap(hornPhase + shift)), hc = sine(wrap(hornPhase + shift + 0.25));
                const float ds = sine(wrap(drumPhase + shift)), dc = sine(wrap(drumPhase + shift + 0.25));
                horns[mic] = read(hornLine, rotorPos, (float) ((0.0015 + 0.00022 * swing * h) * rate)) * (0.70f + 0.42f * swing * hc);
                drums[mic] = read(drumLine, rotorPos, (float) ((0.0015 + 0.00012 * swing * ds) * rate)) * (0.88f + 0.07f * swing * dc);
                // Early reflections from the walls around the cabinet.
                walls[mic] = room * (read(hornLine, rotorPos, (float) ((mic == 0 ? 0.0071 : 0.0093) * rate))
                                            + read(drumLine, rotorPos, (float) ((mic == 0 ? 0.0127 : 0.0111) * rate)));
            }
            // Stereo width of each rotor: 0 = mono, 0.5 = as the microphones heard it.
            const auto widen = [](float (&v)[2], float width)
            {
                const float mid = 0.5f * (v[0] + v[1]), side = (v[0] - v[1]) * width;
                v[0] = mid + side;
                v[1] = mid - side;
            };
            widen(horns, p.hornWidth);
            widen(drums, p.drumWidth);
            float lr[2];
            for (int mic = 0; mic < 2; ++mic)
                lr[mic] = p.rotaryPower ? horns[mic] + drumLevel * drums[mic] + walls[mic] + p.dryLevel * y : y;
            rotorPos = (rotorPos + 1) % (int) hornLine.size();
            left[s] = lr[0];
            if (right != nullptr) right[s] = lr[1];
            else left[s] = 0.5f * (lr[0] + lr[1]);
        }

        if (right != nullptr) reverb.processStereo(left, right, count);
        else reverb.processMono(left, count);

        for (int s = 0; s < count; ++s)
        {
            const float v = volume.getNextValue();
            const float swell = expression.getNextValue() * midiVolume.getNextValue();
            const float gain = outputGain * v * v * 1.8f * swell;
            // Transparent below -3 dBFS, rounded off above it so the output never exceeds 0 dBFS.
            const auto limit = [](float a)
            {
                const float m = std::abs(a);
                return m <= 0.7f ? a : std::copysign(0.7f + 0.29f * std::tanh((m - 0.7f) / 0.29f), a);
            };
            left[s] = limit(left[s] * gain);
            if (right != nullptr) right[s] = limit(right[s] * gain);
        }
        offset = end;
    }
    for (int ch = 2; ch < out.getNumChannels(); ++ch) out.clear(ch, 0, total);
}
