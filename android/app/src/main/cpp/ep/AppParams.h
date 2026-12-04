#pragma once
#include <cmath>

// Lista única de parâmetros: usada pelo motor, pelo plug-in, pelos presets e pelos testes.
// X(id, nome, mínimo, máximo, padrão, passo)   passo 1 = valores inteiros / chave
#define CR_PARAMS(X)                                                   \
    X(volume,     "Volume",             0.f,    1.f,    0.75f, 0.f)    \
    X(envelope,   "Envelope",           0.f,    1.f,    0.f,   0.f)    \
    X(drive,      "Drive",              0.f,    1.f,    0.f,   0.f)    \
    X(preampOn,   "Preamp Ligado",      0.f,    1.f,    0.f,   1.f)    \
    X(eqLow,      "EQ Low",           -15.f,   15.f,    0.f,   0.f)    \
    X(eqMidGain,  "EQ Mid Gain",      -15.f,   15.f,    0.f,   0.f)    \
    X(eqMidFreq,  "EQ Mid Freq",      100.f, 2000.f,  500.f,   0.f)    \
    X(eqHigh,     "EQ High",          -15.f,   15.f,    0.f,   0.f)    \
    X(panOn,      "Vari-Pan Ligado",    0.f,    1.f,    0.f,   1.f)    \
    X(panSync,    "Vari-Pan Sync",      0.f,    1.f,    0.f,   1.f)    \
    X(panRate,    "Vari-Pan Rate",    0.2f,   12.f,    4.2f,  0.f)    \
    X(panDepth,   "Vari-Pan Depth",     0.f,    1.f,    0.65f, 0.f)    \
    X(panWave,    "Vari-Pan Onda",      0.f,    3.f,    3.f,   1.f)    \
    X(panSmooth,  "Vari-Pan Suavizar",  0.f,    1.f,    0.25f, 0.f)    \
    X(compOn,     "Comp Ligado",        0.f,    1.f,    0.f,   1.f)    \
    X(compMakeup, "Comp Makeup",        0.f,   18.f,    4.f,   0.f)    \
    X(compAmount, "Comp Amount",        0.f,    1.f,    0.5f,  0.f)    \
    X(compThresh, "Comp Threshold",   -36.f,    0.f,  -18.f,   0.f)    \
    X(chorusOn,   "Chorus Ligado",      0.f,    1.f,    0.f,   1.f)    \
    X(chorusSync, "Chorus Sync",        0.f,    1.f,    0.f,   1.f)    \
    X(chorusRate, "Chorus Rate",      0.05f,    8.f,    0.8f,  0.f)    \
    X(chorusDepth,"Chorus Depth",       0.f,    1.f,    0.5f,  0.f)    \
    X(chorusDelay,"Chorus Delay",       2.f,   30.f,    9.f,   0.f)    \
    X(chorusSpread,"Chorus Spread",     0.f,    1.f,    0.7f,  0.f)    \
    X(phaserOn,   "Phaser Ligado",      0.f,    1.f,    0.f,   1.f)    \
    X(phaserSync, "Phaser Sync",        0.f,    1.f,    0.f,   1.f)    \
    X(phaserRate, "Phaser Rate",      0.05f,    8.f,    0.5f,  0.f)    \
    X(phaserDepth,"Phaser Depth",       0.f,    1.f,    0.7f,  0.f)    \
    X(phaserRes,  "Phaser Resonance",   0.f,    0.9f,   0.4f,  0.f)    \
    X(phaserSpread,"Phaser Spread",     0.f,    1.f,    0.5f,  0.f)    \
    X(delayOn,    "Delay Ligado",       0.f,    1.f,    0.f,   1.f)    \
    X(delaySync,  "Delay Sync",         0.f,    1.f,    0.f,   1.f)    \
    X(delayTime,  "Delay Time",        30.f, 1000.f,  360.f,   0.f)    \
    X(delayFeed,  "Delay Feedback",     0.f,    0.92f,  0.35f, 0.f)    \
    X(delayMix,   "Delay Mix",          0.f,    1.f,    0.25f, 0.f)    \
    X(delayPing,  "Delay Ping-Pong",    0.f,    1.f,    0.f,   1.f)    \
    X(tuning,     "Tuning",           -50.f,   50.f,    0.f,   0.f)    \
    X(mechNoise,  "Mech Noise",       -50.f,   20.f,    0.f,   0.f)    \
    X(timbre,     "Timbre Shift",     -12.f,   12.f,    0.f,   0.f)    \
    X(hardness,   "Hammer Hardness", -100.f,  100.f,    0.f,   0.f)    \
    X(strike,     "Strike Point",     -50.f,   50.f,    0.f,   0.f)    \
    X(damper,     "Release",          -80.f,  400.f,    0.f,   0.f)    \
    X(velCurve,   "Velocity Curve",    -5.f,    5.f,    0.f,   0.f)    \
    X(velDepth,   "Velocity Depth",     0.f,    1.f,    1.f,   0.f)    \
    X(pedalNoise, "Pedal Noise",        0.f,    1.f,    0.35f, 0.f)    \
    X(level,      "Level",            -20.f,   20.f,    0.f,   0.f)    \
    X(ampType,    "Amp / Cab",          0.f,    2.f,    0.f,   1.f)    \
    X(micType,    "Mic",                0.f,    1.f,    0.f,   1.f)   \
    X(model,      "Modelo",             0.f,    5.f,    4.f,   1.f)

namespace cr
{
struct Params
{
#define CR_FIELD(id, name, lo, hi, def, step) float id = def;
    CR_PARAMS(CR_FIELD)
#undef CR_FIELD
    float tempo = 120.f; // BPM do host, não é parâmetro
};

inline float velocityResponse(float velocity,const Params& p) noexcept
{
    return 1.f-p.velDepth+p.velDepth*std::pow(velocity,std::pow(2.f,-p.velCurve*.4f));
}

struct ParamInfo
{
    const char* id;
    const char* name;
    float lo, hi, def, step;
    float Params::* member;
};

inline constexpr ParamInfo paramTable[] = {
#define CR_INFO(id, name, lo, hi, def, step) { #id, name, lo, hi, def, step, &Params::id },
    CR_PARAMS(CR_INFO)
#undef CR_INFO
};

inline constexpr int numParams = (int) (sizeof(paramTable) / sizeof(paramTable[0]));
}
