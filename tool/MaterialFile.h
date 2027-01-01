// Material instances: assets/materials/<name>.material, a glTF material with factors of its own (the engine's asset/MaterialInstance.h
// reads the same file). An object's `material` field takes the file's path. View only.
//   @format material 1
//   base models/props/paint.glb#red
//   baseColor 1 0.2 0.2 1     (linear)
//   metallic 0.5
//   roughness 0.3
//   emissive 0 0 0            (linear)
// Toon look and outline (mkrender/Mesh.h MaterialData has what the values mean; names as in VRM's MToon, without "Factor"):
//   toon 1                          0 or 1: kMaterialToon
//   shadeColor 0.6 0.3 0.4          (linear)
//   shadeMultiplyTexture textures/face_shade.png      a picture under assets, or none
//   shadingShift -0.1
//   shadingToony 0.9
//   shadingShiftTexture textures/face_shift.png
//   shadingShiftTextureScale 1
//   shadingRampTexture textures/skin_ramp.png
//   giEqualization 0.9
//   receiveShadow 1
//   outlineWidthMode screenCoordinates                none, worldCoordinates or screenCoordinates: also turns the outline on and off
//   outlineWidth 0.002              meters, or a share of the picture's height
//   outlineColor 0.1 0 0.2          (linear)
//   outlineWidthMultiplyTexture textures/face_outline.png
//   outlineLightingMix 0
//   outlineSmoothNormals 1          0 or 1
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
    std::optional<bool> toon;
    std::optional<std::array<f32, 3>> shadeColor;
    std::optional<f32> shadingShift, shadingToony, shadingShiftTextureScale, giEqualization, receiveShadow;
    std::optional<std::string> shadeMultiplyTexture, shadingShiftTexture, shadingRampTexture; // "" = none
    enum class Outline : u8 { None, World, Screen };
    std::optional<Outline> outlineWidthMode;
    std::optional<f32> outlineWidth, outlineLightingMix;
    std::optional<std::array<f32, 3>> outlineColor;
    std::optional<std::string> outlineWidthMultiplyTexture;
    std::optional<bool> outlineSmoothNormals;
    std::string comments; // '#' lines, written back under the first line
    bool operator==(const MaterialInstance&) const = default;
};

// false and a reason (English) when the text isn't a material instance of this version
bool parseMaterialInstance(std::string_view text, MaterialInstance& out, std::string& error);
std::string writeMaterialInstance(const MaterialInstance& instance);
// The base material's values with the instance's own over them. Pictures are the caller's (Assets::instance)
void applyMaterialInstance(const MaterialInstance& instance, MaterialData& material);

} // namespace mkrender::tool
