#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace cr
{
inline constexpr double kPi = 3.14159265358979323846;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float dbToGain(float db) { return std::pow(10.f, db * 0.05f); }
// coeficiente por amostra para uma constante de tempo em segundos
inline float decayCoef(double seconds, double sr) { return (float) std::exp(-1.0 / (std::max(1.0e-5, seconds) * sr)); }

// seno rápido; fase em ciclos [0,1)
inline float fastSin(float phase)
{
    float x = phase - 0.5f;                                  // [-0.5, 0.5)
    float y = 16.f * x * (std::fabs(x) - 0.5f);              // aproximação parabólica
    return y * (0.775f + 0.225f * std::fabs(y));             // sen(2*pi*fase), erro < 0.1 %
}

inline float softClip(float x)
{
    x = clampf(x, -3.f, 3.f);
    return x * (27.f + x * x) / (27.f + 9.f * x * x);
}

struct Noise
{
    uint32_t s = 0x1234567u;
    float next()
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return (float) (int32_t) s * (1.f / 2147483648.f);
    }
};

struct Smoothed
{
    float value = 0.f, target = 0.f, coef = 0.f;
    void prepare(double sr, double seconds = 0.02) { coef = decayCoef(seconds, sr); }
    void snap(float v) { value = target = v; }
    float next()
    {
        value = target + (value - target) * coef;
        if (std::fabs(value - target) < 1.0e-6f) value = target;
        return value;
    }
};

// Biquad (fórmulas RBJ), forma transposta II
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() { z1 = z2 = 0; }
    float process(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2 + 1.0e-20f;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void set(double B0, double B1, double B2, double A0, double A1, double A2)
    {
        b0 = (float) (B0 / A0); b1 = (float) (B1 / A0); b2 = (float) (B2 / A0);
        a1 = (float) (A1 / A0); a2 = (float) (A2 / A0);
    }
    static double w0(double f, double sr) { return 2.0 * kPi * std::min(f, sr * 0.45) / sr; }
    void peak(double sr, double f, double q, double db)
    {
        const double A = std::pow(10.0, db / 40.0), w = w0(f, sr), al = std::sin(w) / (2 * q), c = std::cos(w);
        set(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void shelf(double sr, double f, double db, bool high)
    {
        const double A = std::pow(10.0, db / 40.0), w = w0(f, sr), c = std::cos(w);
        const double al = std::sin(w) / 2.0 * std::sqrt(2.0), k = 2 * std::sqrt(A) * al;
        const double s = high ? -1.0 : 1.0;
        set(A * ((A + 1) - s * (A - 1) * c + k),
            s * 2 * A * ((A - 1) - s * (A + 1) * c),
            A * ((A + 1) - s * (A - 1) * c - k),
            (A + 1) + s * (A - 1) * c + k,
            -s * 2 * ((A - 1) + s * (A + 1) * c),
            (A + 1) + s * (A - 1) * c - k);
    }
    void lowpass(double sr, double f, double q)
    {
        const double w = w0(f, sr), al = std::sin(w) / (2 * q), c = std::cos(w);
        set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void highpass(double sr, double f, double q)
    {
        const double w = w0(f, sr), al = std::sin(w) / (2 * q), c = std::cos(w);
        set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
};

// Decimador 2:1 (FIR meia-banda, janela Blackman)
struct Decimator
{
    static constexpr int taps = 63;
    std::array<float, taps> h {};
    std::array<float, taps * 2> buf {};
    int pos = 0;
    Decimator()
    {
        const int m = (taps - 1) / 2;
        double sum = 0;
        for (int i = 0; i < taps; ++i)
        {
            const int n = i - m;
            const double s = n == 0 ? 0.5 : std::sin(kPi * n * 0.5) / (kPi * n);
            const double w = 0.42 - 0.5 * std::cos(2 * kPi * i / (taps - 1)) + 0.08 * std::cos(4 * kPi * i / (taps - 1));
            h[(size_t) i] = (float) (s * w);
            sum += s * w;
        }
        for (auto& v : h) v = (float) (v / sum);
    }
    void reset() { buf.fill(0.f); pos = 0; }
    void push(float x)
    {
        buf[(size_t) pos] = buf[(size_t) (pos + taps)] = x;
        if (++pos == taps) pos = 0;
    }
    float value() const
    {
        const float* d = buf.data() + pos;
        const int m = (taps - 1) / 2;
        float y = h[(size_t) m] * d[m];
        for (int k = 1; k <= m; k += 2)
            y += h[(size_t) (m + k)] * (d[m - k] + d[m + k]);
        return y;
    }
    void upsample(float x, float& a, float& b) // 1:2
    {
        push(2.f * x); a = value();
        push(0.f);     b = value();
    }
    float process(float a, float b)
    {
        push(a);
        push(b);
        return value();
    }
};
}
