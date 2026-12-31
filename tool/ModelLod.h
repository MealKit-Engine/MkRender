#pragma once

#include "mkrender/Mesh.h"

#include <string>
#include <vector>

// Levels of detail of static models, made and picked with the engine's rules (asset/ModelImport.cpp makeLod, ModelCache::pickLod), so
// the view changes to a simpler mesh where the game does. Skinned models have none, like in the engine.
namespace mkrender::tool {

inline constexpr u32 kMaxLods = 3;
inline constexpr f32 kScatterCell = 32.0f; // m: the engine draws or skips a scatter layer by cells of this size (asset/Scatter.h)

// The mesh cleaned up like the engine's import, then up to two simpler ones (one that wouldn't save a fifth of the triangles is left out)
std::vector<MeshData> makeLods(const MeshData& mesh);

enum class ModelFolder : u8 { Characters, Props, Environment }; // models/<folder>/...; anything else is a prop
ModelFolder modelFolder(const std::string& path);

// Level for a model of this bounding radius at this distance, or -1: too small on screen to be drawn (cullSize, 0 = never)
int pickLod(f32 radius, f32 distance, u32 levels, f32 cullSize);

// Level of a terrain chunk as the game picks it (asset::terrainLod, render addTerrain): by the distance from the eye to the middle of
// the chunk's part of the terrain box, in chunk widths. center, size: the box; samples: heightmap samples per side
u32 pickTerrainLod(Vec3 eye, Vec3 center, Vec3 size, u32 samples, u32 cx, u32 cz);

// Whether a scatter instance is near enough: by the center of its cell, with the engine's margin
bool scatterDrawn(Vec3 item, Vec3 eye, f32 drawDistance);

} // namespace mkrender::tool
