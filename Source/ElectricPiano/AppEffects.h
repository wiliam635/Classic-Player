#pragma once
#include "AppParams.h"
#include "AppUtil.h"
#include <vector>

namespace cr
{
// LFO que pode seguir o andamento do host. Retorna fase em ciclos [0,1).
struct Lfo
{
    double phase = 0;
    void reset() { phase = 0; }
    float advance(double hz, double sr)
    {
        const double p = phase;
        phase += hz / sr;
        phase -= std::floor(phase);
        return (float) p;
    }
};

// com Sync ligado, o controle Rate escolhe uma divisão do compasso
inline double syncedHz(float rate, float lo, float hi, float tempo)
{
    static const double cyclesPerBeat[] { 0.125, 0.25, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0 };
    const int i = (int) std::lround(clampf((rate - lo) / (hi - lo), 0.f, 1.f) * 7.f);
    return cyclesPerBeat[i] * tempo / 60.0;
}

// Filtro de envelope (auto-wah) + Drive de diodos; processa na taxa sobreamostrada
struct Preamp
{
    double sr = 96000;
    float follower = 0, ic1 = 0, ic2 = 0, dcX = 0, dcY = 0;
    Smoothed drive, env, on;

    void prepare(double s)
    {
        sr = s;
        drive.prepare(s); env.prepare(s); on.prepare(s);
        reset();
    }
    void reset() { follower = ic1 = ic2 = dcX = dcY = 0; }
    void set(const Params& p) { drive.target = p.drive; env.target = p.envelope; on.target = p.preampOn; }
    void snap(const Params& p) { drive.snap(p.drive); env.snap(p.envelope); on.snap(p.preampOn); }

    float process(float x)
    {
        const float o = on.next(), e = env.next(), d = drive.next();
        float y = x;

        const float mag = std::fabs(x);
        const float k = mag > follower ? (float) (1.0 - std::exp(-1.0 / (0.004 * sr)))
                                       : (float) (1.0 - std::exp(-1.0 / (0.12 * sr)));
        follower += k * (mag - follower);
        if (e > 1.0e-4f)
        {
            const float open = clampf(follower * 3.2f, 0.f, 1.f);
            const float fc = 220.f * std::pow(2.f, open * (1.5f + 3.2f * e));
            const float g = std::tan((float) kPi * std::min(fc, (float) sr * 0.2f) / (float) sr);
            const float damping = 1.f / (1.2f + 4.5f * e);
            const float a1 = 1.f / (1.f + g * (g + damping)), a2 = g * a1, a3 = g * a2;
            const float v3 = x - ic2;
            const float band = a1 * ic1 + a2 * v3;
            const float low = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * band - ic1 + 1.0e-20f;
            ic2 = 2.f * low - ic2;
            const float wah = (low + band * damping * 1.4f) * 0.9f;
            const float mix = std::min(1.f, e * 2.5f);
            y = x + mix * (wah - x);
        }

        if (d > 1.0e-4f)
        {
            const float gain = 1.f + 22.f * d * d;
            const float in = y * gain + 0.12f * d;
            const float clipped = in >= 0.f ? softClip(in) : softClip(in * 0.75f) / 0.75f;
            // retira o deslocamento da polarização e compensa o volume
            const float shaped = (clipped - softClip(0.12f * d)) / (1.f + 3.2f * d * d);
            y += std::min(1.f, d * 3.f) * (shaped - y);
        }

        // bloqueio de DC
        const float hp = y - dcX + (float) (1.0 - 2.0 * kPi * 12.0 / sr) * dcY;
        dcX = y;
        dcY = hp + 1.0e-20f;
        return x + o * (hp - x);
    }
};

struct Equalizer
{
    double sr = 48000;
    Biquad low, mid, high;
    Smoothed l, mg, mf, h, on;
    void prepare(double s)
    {
        sr = s;
        // atualizado uma vez por bloco interno de 32 amostras
        for (auto* v : { &l, &mg, &mf, &h }) v->prepare(s / 32.0, 0.03);
        on.prepare(s);
        reset();
    }
    void reset() { low.reset(); mid.reset(); high.reset(); }
    void set(const Params& p) { l.target = p.eqLow; mg.target = p.eqMidGain; mf.target = p.eqMidFreq; h.target = p.eqHigh; on.target = p.preampOn; }
    void snap(const Params& p) { l.snap(p.eqLow); mg.snap(p.eqMidGain); mf.snap(p.eqMidFreq); h.snap(p.eqHigh); on.snap(p.preampOn); }
    void update()
    {
        low.shelf(sr, 150.0, l.next(), false);
        mid.peak(sr, mf.next(), 0.9, mg.next());
        high.shelf(sr, 2600.0, h.next(), true);
    }
    float process(float x)
    {
        const float y = high.process(mid.process(low.process(x)));
        return x + on.next() * (y - x);
    }
};

struct Compressor
{
    double sr = 48000;
    float env = 0;
    Smoothed on;
    void prepare(double s) { sr = s; on.prepare(s); reset(); }
    void reset() { env = 0; }
    void process(float* l, float* r, int n, const Params& p)
    {
        on.target = p.compOn;
        const float att = decayCoef(0.008, sr), relc = decayCoef(0.16, sr);
        const float ratio = 1.f + p.compAmount * 9.f, makeup = p.compMakeup;
        for (int i = 0; i < n; ++i)
        {
            const float o = on.next();
            const float peak = std::max(std::fabs(l[i]), std::fabs(r[i]));
            env = peak + (env - peak) * (peak > env ? att : relc);
            if (o <= 0.f) continue;
            const float over = 20.f * std::log10(env + 1.0e-6f) - p.compThresh;
            const float reduction = over > 0.f ? over * (1.f - 1.f / ratio) : 0.f;
            const float g = 1.f + o * (dbToGain(makeup - reduction) - 1.f);
            l[i] *= g;
            r[i] *= g;
        }
    }
};

// Phaser estéreo de 4 estágios
struct Phaser
{
    double sr = 48000;
    float z[2][4] {}, fb[2] {};
    Lfo lfo;
    Smoothed on, depth, res, spread;
    void prepare(double s)
    {
        sr = s;
        for (auto* v : { &on, &depth, &res, &spread }) v->prepare(s);
        reset();
    }
    void reset() { for(auto& channel:z)std::fill(std::begin(channel),std::end(channel),0.f); fb[0] = fb[1] = 0; lfo.reset(); }
    void process(float* l, float* r, int n, const Params& p)
    {
        on.target = p.phaserOn; depth.target = p.phaserDepth; res.target = p.phaserRes; spread.target = p.phaserSpread;
        const double hz = p.phaserSync > 0.5f ? syncedHz(p.phaserRate, 0.05f, 8.f, p.tempo) : p.phaserRate;
        float* ch[2] { l, r };
        for (int i = 0; i < n; ++i)
        {
            const float o = on.next(), d = depth.next(), q = res.next(), sp = spread.next();
            const float ph = lfo.advance(hz, sr);
            if (o <= 0.f) continue;
            for (int c = 0; c < 2; ++c)
            {
                float m = ph + (float) c * 0.5f * sp;
                m -= std::floor(m);
                const float sweep = 0.5f + 0.5f * fastSin(m) * d;
                const float fc = 180.f * std::pow(2.f, sweep * 4.2f);
                const float t = std::tan((float) kPi * fc / (float) sr);
                const float a = (t - 1.f) / (t + 1.f);
                const float x = ch[c][i];
                float y = x + fb[c] * q;
                for (float& state : z[c])
                {
                    const float out = a * y + state;
                    state = y - a * out + 1.0e-20f;
                    y = out;
                }
                fb[c] = y;
                ch[c][i] = x + o * (0.5f * (x + y) * (1.f + 0.15f * q) - x);
            }
        }
    }
};

struct DelayLine
{
    std::vector<float> data;
    int write = 0;
    void prepare(int size) { data.assign((size_t) size, 0.f); write = 0; }
    void reset() { std::fill(data.begin(), data.end(), 0.f); }
    void push(float x)
    {
        data[(size_t) write] = x;
        if (++write >= (int) data.size()) write = 0;
    }
    float read(float samples) const // atraso fracionário (interpolação linear)
    {
        const int size = (int) data.size();
        samples = clampf(samples, 1.f, (float) (size - 2));
        float pos = (float) write - samples;
        if (pos < 0.f) pos += (float) size;
        int i = (int) pos;
        const float frac = pos - (float) i;
        if (i >= size) i -= size;
        const int j = i + 1 >= size ? 0 : i + 1;
        return data[(size_t) i] + frac * (data[(size_t) j] - data[(size_t) i]);
    }
};

// Chorus estéreo no estilo bucket-brigade
struct Chorus
{
    double sr = 48000;
    DelayLine line[2];
    Biquad tone[2];
    Lfo lfo;
    Smoothed on, depth, base, spread;
    void prepare(double s)
    {
        sr = s;
        for (int c = 0; c < 2; ++c) { line[c].prepare((int) (s * 0.06) + 8); tone[c].lowpass(s, 7500.0, 0.7); }
        for (auto* v : { &on, &depth, &spread }) v->prepare(s);
        base.prepare(s, 0.12);
        reset();
    }
    void reset() { for (int c = 0; c < 2; ++c) { line[c].reset(); tone[c].reset(); } lfo.reset(); }
    void process(float* l, float* r, int n, const Params& p)
    {
        on.target = p.chorusOn; depth.target = p.chorusDepth; base.target = p.chorusDelay; spread.target = p.chorusSpread;
        const double hz = p.chorusSync > 0.5f ? syncedHz(p.chorusRate, 0.05f, 8.f, p.tempo) : p.chorusRate;
        float* ch[2] { l, r };
        for (int i = 0; i < n; ++i)
        {
            const float o = on.next(), d = depth.next(), b = base.next(), sp = spread.next();
            const float ph = lfo.advance(hz, sr);
            for (int c = 0; c < 2; ++c)
            {
                const float x = ch[c][i];
                line[c].push(tone[c].process(x));
                if (o <= 0.f) continue;
                float m = ph + (float) c * 0.5f * sp;
                m -= std::floor(m);
                const float ms = b + fastSin(m) * d * std::min(4.5f, b * 0.8f);
                const float wet = line[c].read(ms * 0.001f * (float) sr);
                ch[c][i] = x + o * ((x + wet) * 0.66f - x);
            }
        }
    }
};

// Delay analógico (repetições escurecem e saturam), com ping-pong
struct Echo
{
    double sr = 48000;
    DelayLine line[2];
    float lp[2] {}, hp[2] {};
    Smoothed on, time, feed, mix, ping;
    void prepare(double s)
    {
        sr = s;
        for (auto& d : line) d.prepare((int) (s * 2.1) + 8);
        for (auto* v : { &on, &feed, &mix, &ping }) v->prepare(s);
        time.prepare(s, 0.18);
        reset();
    }
    void reset() { for (auto& d : line) d.reset(); lp[0] = lp[1] = hp[0] = hp[1] = 0; }
    float milliseconds(const Params& p) const
    {
        if (p.delaySync <= 0.5f) return p.delayTime;
        static const double beats[] { 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0, 1.5, 2.0 };
        const int i = (int) std::lround(clampf((p.delayTime - 30.f) / 970.f, 0.f, 1.f) * 7.f);
        return (float) std::min(2000.0, beats[i] * 60000.0 / std::max(20.f, p.tempo));
    }
    void process(float* l, float* r, int n, const Params& p)
    {
        on.target = p.delayOn; feed.target = p.delayFeed; mix.target = p.delayMix; ping.target = p.delayPing;
        time.target = milliseconds(p) * 0.001f * (float) sr;
        const float kl = 1.f - (float) std::exp(-2.0 * kPi * 3200.0 / sr);
        const float kh = 1.f - (float) std::exp(-2.0 * kPi * 90.0 / sr);
        for (int i = 0; i < n; ++i)
        {
            const float o = on.next(), t = time.next(), f = feed.next(), m = mix.next(), pp = ping.next();
            float wet[2];
            for (int c = 0; c < 2; ++c)
            {
                const float raw = line[c].read(t);
                lp[c] += kl * (raw - lp[c]) + 1.0e-20f;
                hp[c] += kh * (lp[c] - hp[c]);
                wet[c] = lp[c] - hp[c];
            }
            const float inL = l[i] * o, inR = r[i] * o;
            const float mono = 0.5f * (inL + inR);
            line[0].push(softClip(inL + pp * (mono - inL) + f * (wet[0] + pp * (wet[1] - wet[0]))));
            line[1].push(softClip(inR * (1.f - pp) + f * (wet[1] + pp * (wet[0] - wet[1]))));
            l[i] += o * m * wet[0];
            r[i] += o * m * wet[1];
        }
    }
};

// Vari-Pan: auto-pan estéreo com quatro formas de onda (quadrada, rampa, triângulo, senoide)
struct VariPan
{
    double sr = 48000;
    Lfo lfo;
    float shaped = 0;
    Smoothed on, depth;
    void prepare(double s) { sr = s; on.prepare(s); depth.prepare(s); reset(); }
    void reset() { lfo.reset(); shaped = 0; }
    void process(float* l, float* r, int n, const Params& p)
    {
        on.target = p.panRate > 0.f ? p.panOn : 0.f; depth.target = p.panDepth; // RATE at zero: no effect
        const double hz = p.panSync > 0.5f ? syncedHz(p.panRate, 0.2f, 12.f, p.tempo) : p.panRate;
        const int wave = (int) std::lround(p.panWave);
        const float k = 1.f - decayCoef(0.0015 + 0.03 * p.panSmooth * p.panSmooth, sr);
        for (int i = 0; i < n; ++i)
        {
            const float o = on.next(), d = depth.next();
            const float ph = lfo.advance(hz, sr);
            float w;
            if (wave == 0)      w = ph < 0.5f ? 1.f : -1.f;
            else if (wave == 1) w = 2.f * ph - 1.f;
            else if (wave == 2) w = 1.f - 4.f * std::fabs(ph - 0.5f);
            else                w = fastSin(ph);
            shaped += k * (w - shaped);
            if (o <= 0.f) continue;
            const float pan = shaped * d * o;
            l[i] *= 1.f - pan;
            r[i] *= 1.f + pan;
        }
    }
};

// Caixa giratória no estilo Leslie, comandada pela roda de modulação (CC1).
// Corneta (agudos) e tambor (graves) giram cada um na sua velocidade, com inércia; dois
// "microfones" a 90 graus captam o efeito Doppler (atraso variável) e a variação de volume.
// Roda embaixo: desligado. Subindo: entra no giro lento (chorale) e acelera até o rápido.
struct Rotary
{
    static constexpr int size = 4096; // potência de 2: folga para 2 ms em qualquer taxa
    struct Rotor { double phase = 0, hz = 0; float buffer[size] {}; };

    double sr = 48000;
    float wheel = 0, engage = 0, low1 = 0, low2 = 0, dark[2] {};
    int write = 0;
    Rotor horn, drum;

    void prepare(double s) { sr = s; reset(); }
    void reset()
    {
        engage = low1 = low2 = dark[0] = dark[1] = 0;
        write = 0;
        horn = Rotor(); drum = Rotor();
        horn.hz = slowHorn; drum.hz = slowDrum;
        drum.phase = 0.37;
    }

    void process(float* l, float* r, int n)
    {
        if (wheel <= 0.f && engage < 1.0e-5f)
        {
            engage = 0;
            horn.hz = slowHorn; drum.hz = slowDrum; // a próxima entrada começa no giro lento
        }
        const float target = clampf(wheel / 0.12f, 0.f, 1.f);
        const float x = clampf((wheel - 0.12f) / 0.83f, 0.f, 1.f);
        const double speed = x * x * (3.f - 2.f * x);
        const double hornTarget = slowHorn + (6.7 - slowHorn) * speed, drumTarget = slowDrum + (5.8 - slowDrum) * speed;
        // o tambor é pesado e demora mais que a corneta para mudar de velocidade
        const double hornK = 1.0 - decayCoef(hornTarget > horn.hz ? 0.35 : 0.5, sr);
        const double drumK = 1.0 - decayCoef(drumTarget > drum.hz ? 1.3 : 1.6, sr);
        const float engageK = 1.f - decayCoef(0.06, sr);
        const float cross = 1.f - (float) std::exp(-2.0 * 3.14159265358979 * 800.0 / sr);
        const float tone = 1.f - (float) std::exp(-2.0 * 3.14159265358979 * 2600.0 / sr);

        for (int i = 0; i < n; ++i)
        {
            const float input = 0.5f * (l[i] + r[i]);
            low1 += cross * (input - low1);
            low2 += cross * (low1 - low2);
            horn.buffer[write] = input - low2;
            drum.buffer[write] = low2;
            horn.hz += hornK * (hornTarget - horn.hz);
            drum.hz += drumK * (drumTarget - drum.hz);
            horn.phase += horn.hz / sr; horn.phase -= std::floor(horn.phase);
            drum.phase += drum.hz / sr; drum.phase -= std::floor(drum.phase);
            engage += engageK * (target - engage);

            float out[2];
            for (int c = 0; c < 2; ++c)
            {
                const float offset = c == 0 ? 0.f : 0.25f;
                // 1 = virado para o microfone, 0 = de costas
                const float h = 0.5f + 0.5f * fastSin(wrap((float) horn.phase + offset));
                const float d = 0.5f + 0.5f * fastSin(wrap((float) drum.phase - offset));
                const float high = read(horn.buffer, 0.0004f + 0.00060f * (1.f - h));
                const float bass = read(drum.buffer, 0.0004f + 0.00028f * (1.f - d));
                dark[c] += tone * (high - dark[c]); // de costas a corneta soa mais abafada
                const float voiced = dark[c] + (high - dark[c]) * (0.25f + 0.75f * h);
                out[c] = 1.15f * (voiced * (0.45f + 0.75f * h * h) + bass * (0.75f + 0.35f * d));
            }
            write = (write + 1) & (size - 1);
            if (engage < 1.0e-5f) continue;
            l[i] += engage * (out[0] - l[i]);
            r[i] += engage * (out[1] - r[i]);
        }
    }

private:
    static constexpr double slowHorn = 0.83, slowDrum = 0.72;
    static float wrap(float x) { return x - std::floor(x); }
    float read(const float* buffer, float seconds) const
    {
        const float position = (float) write - seconds * (float) sr + (float) size;
        const int i = (int) position;
        const float t = position - (float) i;
        return buffer[i & (size - 1)] * (1.f - t) + buffer[(i + 1) & (size - 1)] * t;
    }
};

// Simulação de amplificador, falante e microfone
struct AmpCab
{
    double sr = 48000;
    Biquad f[2][5];
    int type = -1, mic = -1;
    void prepare(double s) { sr = s; type = mic = -1; reset(); }
    void reset() { for (auto& ch : f) for (auto& b : ch) b.reset(); }
    void process(float* l, float* r, int n, const Params& p)
    {
        const int t = (int) std::lround(p.ampType), m = (int) std::lround(p.micType);
        if (t != type || m != mic)
        {
            type = t; mic = m;
            for (auto& ch : f)
            {
                const bool suitcase = t == 1, dynamic = m == 1;
                ch[0].highpass(sr, suitcase ? 55.0 : 95.0, 0.8);
                ch[1].peak(sr, suitcase ? 120.0 : 420.0, 0.9, suitcase ? 3.5 : -2.5);
                ch[2].peak(sr, dynamic ? 3400.0 : 2200.0, 1.0, dynamic ? 4.0 : 1.0);
                ch[3].lowpass(sr, suitcase ? 4800.0 : 6200.0, 0.75);
                ch[4].shelf(sr, 7000.0, dynamic ? -5.0 : 1.5, true);
            }
        }
        if (t == 0) return;
        const float gain = t == 1 ? 1.35f : 1.7f;
        float* c[2] { l, r };
        for (int s = 0; s < 2; ++s)
            for (int i = 0; i < n; ++i)
            {
                float y = softClip(c[s][i] * gain) / (gain * 0.9f);
                for (auto& b : f[s]) y = b.process(y);
                c[s][i] = y;
            }
    }
};
// Adaptador da cadeia do painel. Memória de delay é reservada somente em prepare.
struct PanelEffects
{
    Preamp pre[2]; Equalizer eq[2]; Compressor comp; Phaser ph;
    Chorus ch; Echo echo; VariPan pan; AmpCab amp;
    int eqCounter=0;
    void prepare(double sr)
    {
        for(auto& f:pre)f.prepare(sr);for(auto& f:eq)f.prepare(sr);
        comp.prepare(sr);ph.prepare(sr);ch.prepare(sr);echo.prepare(sr);pan.prepare(sr);amp.prepare(sr);reset();
    }
    void reset()
    {
        for(auto& f:pre){f.reset();f.snap(Params{});}for(auto& f:eq){f.reset();f.snap(Params{});}
        comp.reset();comp.on.snap(0);ph.reset();ph.on.snap(0);ch.reset();ch.on.snap(0);
        echo.reset();echo.on.snap(0);pan.reset();pan.on.snap(0);amp.reset();eqCounter=0;
    }
    void process(float* l,float* r,int n,const Params& p)
    {
        for(int c=0;c<2;++c){pre[c].set(p);eq[c].set(p);}
        for(int i=0;i<n;++i){if((eqCounter++ & 31)==0)for(auto& e:eq)e.update();
            for(int c=0;c<2;++c){auto& x=(c?r:l)[i];
                // Bypass exato no neutro: não introduzir o DC blocker no timbre legado.
                if(p.preampOn>0 && (p.drive>0 || p.envelope>0))x=pre[c].process(x);
                if(p.preampOn>0 && (p.eqLow!=0 || p.eqMidGain!=0 || p.eqHigh!=0))x=eq[c].process(x);}}
        comp.process(l,r,n,p);ph.process(l,r,n,p);ch.process(l,r,n,p);
        echo.process(l,r,n,p);pan.process(l,r,n,p);amp.process(l,r,n,p);
    }
};

}
