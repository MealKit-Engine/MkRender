#pragma once

#include "mkrender/Config.h"
#include "mkrender/Math.h"
#include "mkrender/Mesh.h"

#include <cmath>
#include <string>
#include <vector>

// mkterrain: heightmap terrain and scatter layers as plain data, the editing half of MealKit's asset/Terrain.h and asset/Scatter.h
// (same sample layout, triangles, brushes and file formats), used by the MkRender scene editor. No GPU, no files: the host reads and writes bytes.
//
// Terrain: 16-bit PNG heights filling an object's box. Sample (x, z) sits at
//   center + (-size.x/2 + x * size.x/(n-1), -size.y/2 + s/65535 * size.y, -size.z/2 + z * size.z/(n-1)), z = 0 at the -z edge (the image's top row is +z).
// Scatter: view-only copies of one model or a mix of several, "@format scatter 1" text with one "i x y z yaw scale" line per instance (world
// positions). Which model an instance is and how it leans on the ground are worked out from where it stands, so the file has neither.
namespace mkrender {

// Holes: the alpha of a gray + alpha PNG (alpha 0 = hole, anything else solid; other PNG kinds have none). A hole sample takes away
// every triangle that uses it, in the chunk meshes, rays and height queries (and in the engine's collision)

// Samples in grid order: index = z * size + x
struct Heightmap {
    u32 size = 0; // samples per side
    std::vector<u16> samples;
    std::vector<u8> holes; // same order, 1 = hole (the height stays in samples). Empty = no holes

    bool hasHoles() const { return !samples.empty() && holes.size() == samples.size(); }
    bool hole(u32 x, u32 z) const { return hasHoles() && holes[static_cast<size_t>(z) * size + x] != 0; }
    bool valid() const { return size >= 2 && samples.size() == static_cast<size_t>(size) * size; }
    u16 at(u32 x, u32 z) const { return samples[static_cast<size_t>(z) * size + x]; }
};

Heightmap flatHeightmap(u32 size, u16 value);
// PNG (16-bit or 8-bit, first channel; holes from gray + alpha) -> heightmap. Must be square
bool decodeHeightmap(const u8* png, size_t bytes, Heightmap& out, std::string& error);
// 16-bit PNG (deflate): grayscale as ever, gray + alpha when there are holes
std::vector<u8> encodeHeightmap(const Heightmap& map);

// Surface height (world y) at world x/z on the collision triangles (diagonal (i, j)-(i+1, j+1) like Jolt). false outside and over a hole.
// closed: as if there were no holes (the hole brush fills what it can't otherwise point at)
bool terrainHeightAt(const Heightmap& map, Vec3 center, Vec3 size, f32 x, f32 z, f32* y, bool closed = false);
// First hit of a ray (dir normalized): distance, or -1 within maxDistance. It passes through holes unless closed
f32 raycastTerrain(const Heightmap& map, Vec3 center, Vec3 size, Vec3 origin, Vec3 dir, f32 maxDistance, bool closed = false);

// Chunk meshes (vertices relative to the box center, skirts hide cracks), the engine's view meshes
// Layer weights (splat map): RGBA8 PNG over the same box, R G B A = weights of the four layers of a kMaterialTerrain material.
// The image's top row is +z like the heightmap. View only (MealKit: TerrainFields::splatmap, asset/Terrain.h Splatmap).
// A second map of the same form holds layers 4..7 (TerrainFields::splatmap2, MaterialData::terrainSplat2)
struct Splatmap {
    u32 size = 0;
    std::vector<u32> texels; // grid order (z = 0 at the -z edge), RGBA8 with R in the low byte
    bool valid() const { return size >= 2 && texels.size() == static_cast<size_t>(size) * size; }
};
Splatmap flatSplatmap(u32 size, u32 rgba = 0x000000FFu);
bool decodeSplatmap(const u8* png, size_t bytes, Splatmap& out, std::string& error);
std::vector<u8> encodeSplatmap(const Splatmap& map); // RGBA8 PNG
u32 sampleSplatmap(const Splatmap& map, f32 u, f32 v); // bilinear at u, v in 0..1 over the box (u along +x, v along +z)

inline constexpr u32 kTerrainChunkCells = 32;
inline constexpr u32 kTerrainLods = 3;
u32 terrainChunks(const Heightmap& map); // per side
bool terrainChunkHoled(const Heightmap& map, u32 cx, u32 cz); // a hole sample in or on the edge of the chunk
// A chunk with holes is built at full detail whatever lod says.
// With a splat map, vertex colors are its weights and every vertex uses `material` (a kMaterialTerrain material)
void buildTerrainChunk(const Heightmap& map, Vec3 size, u32 cx, u32 cz, u32 lod, MeshData& out, const Splatmap* splat = nullptr,
                       u16 material = 0);

// Brushes
// Noise adds rolling ground (value noise, wavelength noiseWavelength) so painted flats don't stay perfectly flat
enum class TerrainBrush : u8 { Raise, Lower, Flatten, Smooth, Noise };
inline constexpr f32 kNoiseWavelength = 7.0f; // m
f32 valueNoise2(f32 x, f32 z); // smooth value noise 0..1 with integer lattice (same on every machine)
struct SampleRect {
    u32 x0 = 0, z0 = 0, x1 = 0, z1 = 0; // inclusive
    bool empty = true;
};
// At a world point (x/z) with radius (m) and smooth falloff. amount: fraction of the box height (Raise/Lower) or blend 0..1 (Flatten/Smooth),
// already times the frame time. Flatten moves toward flattenTo (sample value). Returns the touched samples
SampleRect applyBrush(Heightmap& map, Vec3 center, Vec3 size, TerrainBrush brush, Vec3 point, f32 radius, f32 amount, u16 flattenTo);
// Paints layer `layer` (0..3) into the splat map at a world point: weights move toward that layer by amount × falloff, the four always
// summing to 255. erase moves toward layer 0 instead. Returns the touched texels (in splat texels).
// With `extra` (the weights of layers 4..7, the same size as map) layer is 0..7 and the eight sum to 255; the rect is of both maps
SampleRect paintSplat(Splatmap& map, Vec3 center, Vec3 size, u32 layer, Vec3 point, f32 radius, f32 amount, bool erase,
                      Splatmap* extra = nullptr);
// Heightmap samples a splat texel rect covers (to rebuild the chunks whose vertex weights changed)
SampleRect splatToSamples(const Splatmap& splat, const Heightmap& map, const SampleRect& rect);
// Cuts the samples within radius of the point into holes (the nearest one at least), or fills them again. Returns the touched samples
SampleRect paintHoles(Heightmap& map, Vec3 center, Vec3 size, Vec3 point, f32 radius, bool fill);
// Chunks a change touches (a sample is shared by neighbour chunks and changes their normals): inclusive chunk range, false if none
bool chunksOf(const Heightmap& map, const SampleRect& rect, u32& cx0, u32& cz0, u32& cx1, u32& cz1);

// ---------------------------------------------------------------- Scatter
struct ScatterInstance {
    Vec3 position; // world
    f32 yaw = 0.0f;   // radians around y
    f32 scale = 1.0f;
};
bool readScatter(const std::string& text, std::vector<ScatterInstance>& out, std::string& error);
std::string scatterText(const std::vector<ScatterInstance>& items);

struct ScatterPaint {
    Vec3 center;
    f32 radius = 4.0f;
    f32 density = 0.5f; // per m²
    f32 minScale = 0.8f, maxScale = 1.2f;
    bool randomYaw = true;
};
// Adds up to maxAdd instances at random points in the circle where floorAt(x, z, &y) finds ground, keeping spacing
// 0.75 / sqrt(density). Returns the number added
template <class FloorAt, class Random>
u32 paintScatter(std::vector<ScatterInstance>& items, const ScatterPaint& p, u32 maxAdd, FloorAt&& floorAt, Random&& random01) {
    if (p.density <= 0.0f || p.radius <= 0.0f) return 0;
    const f32 spacing = 0.75f / std::sqrt(p.density), spacing2 = spacing * spacing;
    const f32 reach = (p.radius + spacing) * (p.radius + spacing);
    std::vector<u32> near;
    for (u32 i = 0; i < items.size(); ++i) {
        const f32 dx = items[i].position.x - p.center.x, dz = items[i].position.z - p.center.z;
        if (dx * dx + dz * dz <= reach) near.push_back(i);
    }
    u32 added = 0;
    for (u32 attempt = 0; attempt < maxAdd * 4 && added < maxAdd; ++attempt) {
        const f32 a = random01() * 6.2831853f, r = p.radius * std::sqrt(random01());
        const f32 x = p.center.x + std::cos(a) * r, z = p.center.z + std::sin(a) * r;
        bool crowded = false;
        for (u32 i : near) {
            const f32 dx = items[i].position.x - x, dz = items[i].position.z - z;
            if (dx * dx + dz * dz < spacing2) {
                crowded = true;
                break;
            }
        }
        f32 y = 0.0f;
        if (crowded || !floorAt(x, z, &y)) continue;
        ScatterInstance s;
        s.position = {x, y, z};
        s.yaw = p.randomYaw ? random01() * 6.2831853f : 0.0f;
        s.scale = p.minScale + (p.maxScale - p.minScale) * random01();
        near.push_back(static_cast<u32>(items.size()));
        items.push_back(s);
        ++added;
    }
    return added;
}
u32 eraseScatter(std::vector<ScatterInstance>& items, Vec3 center, f32 radius); // removed count

// Several models in one layer, and instances that lean with the ground. The game does the same sums (MealKit asset/Scatter.h): change both
struct ScatterModel {
    std::string model; // empty: the placeholder box (the first only)
    f32 weight = 1.0f; // its share against the others'; 0 or less: none
};
inline constexpr size_t kMaxScatterModels = 16; // the first one included
// The layer's `model` and `modelWeight`, then the entries of its `models`: "weight path|weight path|..." (a path alone weighs 1)
std::vector<ScatterModel> scatterModels(const std::string& first, f32 firstWeight, const std::string& more);
std::string scatterModelsText(const std::vector<ScatterModel>& all); // the `models` field of these: all but the first
// Which of them stands there: by x and z to the millimeter the file has, so it stays when the heights change
size_t scatterPick(const std::vector<ScatterModel>& models, Vec3 position);

struct ScatterGround { // a terrain: its heights and box
    const Heightmap* map = nullptr;
    Vec3 center, size;
};
// The way up of an instance: straight up, turned toward the slope of the terrain it stands on by align (0..1). "Stands on": no more than
// 0.5 m above it, nor further under it than its size (1 m at least)
Vec3 scatterUp(const ScatterGround* grounds, size_t count, const ScatterInstance& at, f32 align);
Quat scatterRotation(Vec3 up, f32 yaw); // turned by yaw around y, then tipped until y is up

} // namespace mkrender
