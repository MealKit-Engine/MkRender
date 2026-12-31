#pragma once

#include <mkrender/Terrain.h>

#include <vector>

// The editor's own terrain and foliage tools, on mkterrain's data: the erosion brush, stamps and the limits of scatter painting.
// No window, no GPU. Nothing here is saved: the files keep their formats.
namespace mkrender::tool {

// ---------------------------------------------------------------- Erosion
// Rain on the circle: droplets run downhill, take soil from slopes and leave it where they slow down, which cuts gullies (what they
// carry to the rim is washed away in part).
// Only samples inside the circle change (less toward the rim). The same seed gives the same result; it moves on with every call
SampleRect erodeBrush(Heightmap& map, Vec3 center, Vec3 size, Vec3 point, f32 radius, u32 droplets, u64& seed);
// Droplets for one brush update: by the circle's samples, the strength (0..1) and the frame time
u32 erosionDroplets(const Heightmap& map, Vec3 size, f32 radius, f32 strength, f32 dt);

// ---------------------------------------------------------------- Stamps
enum class StampShape : u8 { Hill, Mountain, Mesa, Crater };
inline constexpr int kStampShapes = 4;
// Height of a shape at r = distance / radius, as a part of the stamp's height (0 from r = 1 on; a crater goes below 0)
f32 stampProfile(StampShape shape, f32 r);
// Adds the shape to the ground once, `height` metres at most (negative: the other way round)
SampleRect applyStamp(Heightmap& map, Vec3 center, Vec3 size, StampShape shape, Vec3 point, f32 radius, f32 height);

// ---------------------------------------------------------------- Scatter limits
struct ScatterLimits {
    bool slope = false;
    f32 minSlope = 0.0f, maxSlope = 35.0f; // degrees from level
    bool height = false;
    f32 minHeight = 0.0f, maxHeight = 10.0f; // world y
    f32 sink = 0.0f; // new instances go this far into the ground, times their scale
};
f32 slopeDegrees(Vec3 normal); // 0 level ground, 90 a wall
bool scatterAllowed(const ScatterLimits& limits, f32 y, Vec3 normal);
void sinkScatter(std::vector<ScatterInstance>& items, size_t from, f32 sink); // the ones added since `from`

} // namespace mkrender::tool
