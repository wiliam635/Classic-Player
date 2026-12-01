#pragma once
#include <array>
namespace ep {
using Controls=std::array<float,6>;
inline constexpr std::array<Controls,7> factoryPresets {{
    {{.75f,0,.65f,0,.2173913f,0}}, {{.78f,0,.55f,.08f,.26f,.25f}},
    {{.70f,0,.94f,.05f,.2173913f,0}}, {{.82f,0,.30f,0,.13f,0}},
    {{.68f,0,.73f,.55f,.2173913f,0}}, {{.75f,0,.63f,.10f,.3043478f,.8f}},
    {{.72f,0,.77f,.03f,.2173913f,0}}
}};
inline constexpr std::array<const char*,7> factoryPresetNames {
    "Clássico","Suitcase","Brilhante","Suave","Bark","Vari-Pan","Estúdio"
};
}
