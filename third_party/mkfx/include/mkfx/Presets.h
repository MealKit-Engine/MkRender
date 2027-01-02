#pragma once

// Starting points for a new effect. The first is the engine's defaults.
#include "mkfx/Effect.h"

#include <vector>

namespace mkfx {

struct Preset {
    const char* id;   // the name a new effect gets
    const char* name; // English (tr() in the tool)
    Effect fx;
};
const std::vector<Preset>& presets();

} // namespace mkfx
