#pragma once

#include "mkrender/Renderer.h"

namespace mkrender {

// What the shaders need for a frame with a procedural sky (Renderer.cpp writeFrameConstants)
struct SkyLight {
    f32 sh[9][3] = {}; // the light on a surface = sum of sh[i] * Y_i(normal), the Lambert convolution included (like a baked sky HDRI's)
    Vec3 up;           // that sum for a normal pointing up
    Vec3 horizon;      // the mean color just above the horizon
    f32 day = 0.0f;    // 0 night .. 1 day
};
SkyLight proceduralSkyLight(const ProceduralSky& sky, Vec3 sunDirection, Vec3 sunColor, Vec3 groundColor);

} // namespace mkrender
