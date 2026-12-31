// Material instances: assets/materials/<name>.material, a glTF material with factors of its own (the engine's asset/MaterialInstance.h
// reads the same file). An object's `material` field takes the file's path. View only.
//   @format material 1
//   base models/props/paint.glb#red
//   baseColor 1 0.2 0.2 1     (linear)
//   metallic 0.5
//   roughness 0.3
//   emissive 0 0 0            (linear)
// A line that is left out keeps the base material's value
#pragma once

#include "mkrender/Renderer.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace mkrender::tool {

struct MaterialInstance {
    std::string base; // "<model file>.glb#<material name>"
    std::optional<std::array<f32, 4>> baseColor;
    std::optional<std::array<f32, 3>> emissive;
    std::optional<f32> metallic, roughness;
    std::string comments; // '#' lines, written back under the first line
    bool operator==(const MaterialInstance&) const = default;
};

// false and a reason (English) when the text isn't a material instance of this version
bool parseMaterialInstance(std::string_view text, MaterialInstance& out, std::string& error);
std::string writeMaterialInstance(const MaterialInstance& instance);
// The base material's values with the instance's own over them
void applyMaterialInstance(const MaterialInstance& instance, MaterialData& material);

} // namespace mkrender::tool
