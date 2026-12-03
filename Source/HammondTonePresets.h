// Organ registrations. Names are ours; values are plain control positions.
#pragma once
#include <array>

namespace HammondTones
{
struct Tone
{
    const char* name;
    std::array<int, 9> bars;
    int percussion; // 0 off, 2 or 3 = harmonic
    bool percSoft, percSlow;
    float percLevel, percDecay;
    int vibrato;
    float vibRate, drive, click, clickOff, leakage, reverb;
};
inline constexpr std::array<Tone, 36> list {{
    {"Pop Brilho", {4,3,7,6,8,2,4,6,0}, 3, false, true, 0.543f, 0.283f, 1, 0.000f, 0.160f, 0.155f, 0.777f, 0.150f, 0.000f},
    {"Bop Rapido", {8,8,8,4,0,0,0,0,0}, 3, false, false, 0.478f, 0.450f, 6, 0.500f, 0.072f, 0.285f, 0.282f, 0.120f, 0.275f},
    {"Jazz Encorpado", {8,5,8,5,0,5,2,7,2}, 3, false, true, 0.836f, 0.243f, 6, 0.500f, 0.040f, 0.130f, 0.453f, 0.375f, 0.335f},
    {"Blues Solista", {8,5,8,5,0,5,2,7,2}, 0, false, true, 0.923f, 0.243f, 5, 0.500f, 0.400f, 0.300f, 0.304f, 0.150f, 0.000f},
    {"Porta da Catedral", {8,8,8,3,0,4,0,1,3}, 3, true, false, 0.506f, 0.547f, 0, 0.500f, 0.000f, 0.075f, 0.500f, 0.188f, 0.000f},
    {"Funk Seco", {7,7,8,6,0,0,0,0,0}, 3, false, false, 0.966f, 0.708f, 0, 0.424f, 0.000f, 0.100f, 0.616f, 0.150f, 0.250f},
    {"Rock Aberto", {8,8,8,0,0,0,2,1,3}, 3, false, false, 0.500f, 0.500f, 0, 0.500f, 0.328f, 0.250f, 0.300f, 0.150f, 0.270f},
    {"Tonewheel Tradicional", {8,0,7,6,0,0,0,0,0}, 3, false, false, 0.629f, 0.500f, 6, 0.500f, 0.000f, 0.075f, 0.500f, 0.150f, 0.115f},
    {"Valvula Saturada", {8,8,7,5,2,1,0,0,0}, 2, true, false, 0.522f, 0.397f, 6, 0.000f, 0.640f, 0.325f, 0.263f, 0.750f, 0.500f},
    {"Horizonte Distante", {8,7,0,3,1,2,0,1,3}, 3, true, true, 0.711f, 0.839f, 3, 0.724f, 0.176f, 0.500f, 0.434f, 0.188f, 1.000f},
    {"Grande Salao", {8,8,8,7,7,5,5,4,4}, 3, true, false, 0.206f, 0.547f, 0, 0.000f, 0.240f, 0.145f, 0.795f, 0.188f, 0.230f},
    {"Rock Pesado", {8,8,8,7,6,0,0,1,3}, 3, true, false, 0.601f, 0.339f, 6, 0.500f, 0.400f, 0.170f, 0.488f, 0.562f, 0.360f},
    {"Metal Rasgado", {8,8,8,5,6,5,2,4,4}, 3, false, false, 0.554f, 0.397f, 0, 0.500f, 0.584f, 0.350f, 0.306f, 0.150f, 0.395f},
    {"Garagem Alternativa", {8,0,8,0,8,8,0,0,0}, 3, true, true, 0.506f, 0.643f, 4, 0.000f, 0.112f, 0.145f, 0.425f, 0.150f, 0.200f},
    {"Solo de Palco", {0,0,8,5,0,5,0,2,1}, 3, true, true, 0.569f, 0.643f, 4, 0.000f, 0.000f, 0.100f, 0.616f, 0.150f, 0.200f},
    {"Fusion Moderno", {4,4,8,8,6,3,1,1,3}, 3, true, true, 0.696f, 0.178f, 6, 0.500f, 0.456f, 0.205f, 0.456f, 0.180f, 0.325f},
    {"Jazz de Clube", {8,8,8,2,0,0,0,0,0}, 3, false, false, 0.488f, 0.708f, 6, 0.500f, 0.000f, 0.225f, 0.321f, 0.150f, 0.125f},
    {"Trio de Jazz", {8,0,8,8,0,7,0,0,6}, 3, false, false, 0.966f, 0.708f, 0, 0.424f, 0.000f, 0.100f, 0.616f, 0.150f, 0.250f},
    {"Tom Claro", {8,8,8,0,0,0,0,0,0}, 2, false, true, 0.488f, 0.263f, 6, 0.309f, 0.120f, 0.150f, 0.518f, 0.158f, 0.250f},
    {"Flautas Suaves", {0,0,8,6,4,0,0,0,0}, 3, false, true, 0.509f, 0.028f, 0, 0.500f, 0.552f, 0.280f, 0.297f, 0.262f, 0.375f},
    {"Soul da Costa", {8,8,8,0,0,0,0,0,0}, 3, false, false, 0.564f, 0.632f, 6, 0.500f, 0.176f, 0.175f, 0.367f, 0.247f, 0.375f},
    {"Brisa", {6,5,6,7,1,6,0,3,1}, 0, true, true, 0.506f, 1.000f, 5, 0.500f, 0.200f, 0.400f, 0.094f, 0.188f, 0.280f},
    {"Principal", {8,7,0,3,1,2,0,1,3}, 3, true, true, 0.711f, 0.839f, 3, 0.724f, 0.176f, 0.500f, 0.434f, 0.188f, 1.000f},
    {"Acordes Fortes", {8,7,8,8,5,8,3,5,7}, 2, false, false, 0.749f, 0.500f, 6, 0.435f, 0.216f, 0.250f, 0.279f, 0.150f, 0.365f},
    {"Progressivo", {8,8,8,5,2,0,0,0,1}, 3, false, true, 0.488f, 0.263f, 6, 0.309f, 0.448f, 0.250f, 0.386f, 0.315f, 0.270f},
    {"Prototipo", {8,8,8,3,0,0,0,1,3}, 3, true, true, 0.616f, 0.821f, 1, 0.000f, 0.000f, 0.200f, 0.508f, 0.188f, 0.250f},
    {"Ilha Reggae", {8,0,8,6,0,0,0,0,4}, 0, false, false, 0.847f, 0.708f, 1, 0.000f, 0.000f, 0.150f, 0.411f, 0.150f, 0.250f},
    {"Base Ritmica", {8,8,8,8,8,4,0,6,7}, 2, true, true, 0.680f, 0.263f, 6, 0.500f, 0.480f, 0.205f, 0.287f, 0.427f, 0.570f},
    {"Gospel Cheio", {8,7,6,6,1,3,1,5,6}, 2, false, true, 0.966f, 0.643f, 4, 0.000f, 0.000f, 0.100f, 0.616f, 0.150f, 0.200f},
    {"Cinema Espacial", {8,7,0,3,1,2,0,1,3}, 3, true, true, 0.711f, 0.839f, 3, 0.724f, 0.168f, 0.500f, 0.434f, 0.188f, 0.700f},
    {"Acompanhante", {8,8,7,5,2,0,0,0,2}, 2, false, false, 0.629f, 0.632f, 0, 0.500f, 0.360f, 0.270f, 0.407f, 0.255f, 0.425f},
    {"Ska Animado", {8,0,7,6,0,2,0,2,0}, 3, true, true, 0.711f, 1.000f, 6, 0.500f, 0.496f, 0.075f, 0.500f, 0.188f, 0.000f},
    {"Alma Soul", {8,8,8,4,3,3,0,3,4}, 3, false, false, 0.673f, 0.397f, 6, 0.500f, 0.408f, 0.195f, 0.412f, 0.150f, 0.425f},
    {"Rodas Fonicas", {8,8,8,4,1,1,0,0,0}, 3, false, false, 0.423f, 0.450f, 6, 0.500f, 0.424f, 0.175f, 0.276f, 0.120f, 0.370f},
    {"Topo Cintilante", {8,8,8,4,0,0,0,0,1}, 3, true, false, 0.632f, 0.671f, 6, 0.500f, 0.416f, 0.205f, 0.392f, 0.105f, 0.575f},
    {"Cine Antigo", {8,0,8,6,0,4,0,0,0}, 2, false, false, 0.934f, 0.500f, 6, 0.046f, 0.160f, 0.180f, 0.475f, 0.150f, 0.250f},
}};
}
