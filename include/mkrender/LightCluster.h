// Forward+ light clusters (notes/archive/FORWARD_PLUS_DESIGN_2026-12-17.md): the camera frustum is cut into a grid of screen tiles × exponential depth
// slices, and a compute pass lists the point lights that touch each cluster. This header is the CPU reference of the grid math and of the
// culling; shaders/LightCull.hlsl (writer) and Forward.hlsl (reader) repeat the same formulas, and tests/ComputeTest.cpp compares the GPU
// result with cullLightsCpu. Header only (no link needed), perspective cameras only (an orthographic view keeps the per-object lights).
//
// Coordinates: pixels are relative to the scene viewport, origin top-left (DX12 and Vulkan agree: the Vulkan viewport is flipped), NDC is
// x = px / width * 2 - 1, y = 1 - py / height * 2, reversed-Z (near plane z = 1). Matrices are row-major with row vectors, like the frame
// constants (world = [ndc 1] * invViewProj).
#pragma once

#include "mkrender/Math.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mkrender {

struct ClusterGrid {
    u32 width = 0, height = 0; // scene target size in pixels (after dynamic resolution)
    u32 tilePx = 64;
    u32 tilesX = 0, tilesY = 0, slices = 24;
    f32 zNear = 0.1f, zFar = 200.0f; // view depths: slice 0 starts at the camera, the last slice has no far edge
    u32 count() const { return tilesX * tilesY * slices; }
};

inline ClusterGrid makeClusterGrid(u32 width, u32 height, u32 tilePx, u32 slices, f32 zNear, f32 zFar) {
    ClusterGrid g;
    g.width = std::max(width, 1u);
    g.height = std::max(height, 1u);
    g.tilePx = std::clamp(tilePx, 16u, 256u);
    g.slices = std::clamp(slices, 1u, 64u);
    g.zNear = std::max(zNear, 1e-3f);
    g.zFar = std::max(zFar, g.zNear * 2.0f);
    g.tilesX = (g.width + g.tilePx - 1) / g.tilePx;
    g.tilesY = (g.height + g.tilePx - 1) / g.tilePx;
    return g;
}

inline u32 clusterIndex(const ClusterGrid& g, u32 tx, u32 ty, u32 slice) { return (slice * g.tilesY + ty) * g.tilesX + tx; }

// Near edge of a slice (view depth, meters): 0 for slice 0, zNear · (zFar / zNear)^(s / slices) after that, infinity for slices
inline f32 clusterSliceEdge(const ClusterGrid& g, u32 s) {
    if (s == 0) return 0.0f;
    if (s >= g.slices) return 1e30f;
    return g.zNear * std::pow(g.zFar / g.zNear, static_cast<f32>(s) / static_cast<f32>(g.slices));
}

// The slice a view depth falls in (the pixel shader's lookup)
inline u32 clusterSlice(const ClusterGrid& g, f32 viewDepth) {
    if (viewDepth < g.zNear) return 0;
    const f32 s = std::log(viewDepth / g.zNear) * static_cast<f32>(g.slices) / std::log(g.zFar / g.zNear);
    return std::min(static_cast<u32>(s), g.slices - 1);
}

struct ClusterCamera {
    f32 invViewProj[16];
    Vec3 position;
    Vec3 forward; // unit length, the direction view depth is measured along
};

inline Vec3 clusterUnproject(const f32 m[16], f32 x, f32 y, f32 z) {
    const f32 wx = x * m[0] + y * m[4] + z * m[8] + m[12];
    const f32 wy = x * m[1] + y * m[5] + z * m[9] + m[13];
    const f32 wz = x * m[2] + y * m[6] + z * m[10] + m[14];
    const f32 ww = x * m[3] + y * m[7] + z * m[11] + m[15];
    const f32 inv = 1.0f / ww;
    return {wx * inv, wy * inv, wz * inv};
}

// World-space box around one cluster: the four tile corner rays cut at the slice's two view depths, then grown by 0.2 % of the far depth (see below) so a pixel
// that lands on the other side of an edge through rounding still sees the lights of its cluster
inline void clusterBounds(const ClusterGrid& g, const ClusterCamera& cam, u32 tx, u32 ty, u32 slice, Vec3& boxMin, Vec3& boxMax) {
    const f32 px0 = static_cast<f32>(tx * g.tilePx), px1 = static_cast<f32>(std::min((tx + 1) * g.tilePx, g.width));
    const f32 py0 = static_cast<f32>(ty * g.tilePx), py1 = static_cast<f32>(std::min((ty + 1) * g.tilePx, g.height));
    const f32 w = static_cast<f32>(g.width), h = static_cast<f32>(g.height);
    const f32 nx[2] = {px0 / w * 2.0f - 1.0f, px1 / w * 2.0f - 1.0f};
    const f32 ny[2] = {1.0f - py0 / h * 2.0f, 1.0f - py1 / h * 2.0f};
    const f32 d0 = clusterSliceEdge(g, slice), d1 = std::min(clusterSliceEdge(g, slice + 1), 1e5f);
    boxMin = {1e30f, 1e30f, 1e30f};
    boxMax = {-1e30f, -1e30f, -1e30f};
    for (u32 c = 0; c < 4; ++c) {
        const Vec3 onNear = clusterUnproject(cam.invViewProj, nx[c & 1], ny[c >> 1], 1.0f);
        const Vec3 dir = normalize(onNear - cam.position);
        const f32 along = std::max(dot(dir, cam.forward), 1e-4f);
        for (const f32 depth : {d0, d1}) {
            const Vec3 p = cam.position + dir * (depth / along);
            boxMin = {std::min(boxMin.x, p.x), std::min(boxMin.y, p.y), std::min(boxMin.z, p.z)};
            boxMax = {std::max(boxMax.x, p.x), std::max(boxMax.y, p.y), std::max(boxMax.z, p.z)};
        }
    }
    // The last slice is open ended (d1 = 1e5 m): growing by its far depth would add 200 m and swallow every light of a scene, so the margin is
    // taken from at most twice the near depth (the other slices have d1 < 2 * d0, slice 0 uses 0.2 m)
    const f32 grow = std::min(d1, std::max(2.0f * d0, 0.2f)) * 0.002f;
    boxMin = boxMin - Vec3{grow, grow, grow};
    boxMax = boxMax + Vec3{grow, grow, grow};
}

inline bool clusterHitsSphere(Vec3 boxMin, Vec3 boxMax, Vec3 center, f32 radius) {
    const Vec3 nearest{std::clamp(center.x, boxMin.x, boxMax.x), std::clamp(center.y, boxMin.y, boxMax.y), std::clamp(center.z, boxMin.z, boxMax.z)};
    return lengthSq(nearest - center) <= radius * radius;
}

// Per cluster the output has 1 + maxPerCluster uints: the number of lights that touch it (not capped, so a debug view can show overflow),
// then the first maxPerCluster light indices in table order. lights is the GPU table (16 floats per light: position xyz, range, then color, cookie, direction, cone and shadow tile that culling does not read)
inline u32 clusterStride(u32 maxPerCluster) { return 1 + maxPerCluster; }

inline void cullLightsCpu(const ClusterGrid& g, const ClusterCamera& cam, const f32* lights, u32 lightCount, u32 maxPerCluster, std::vector<u32>& out) {
    const u32 stride = clusterStride(maxPerCluster);
    out.assign(static_cast<size_t>(g.count()) * stride, 0u);
    for (u32 s = 0; s < g.slices; ++s) {
        for (u32 ty = 0; ty < g.tilesY; ++ty) {
            for (u32 tx = 0; tx < g.tilesX; ++tx) {
                Vec3 lo, hi;
                clusterBounds(g, cam, tx, ty, s, lo, hi);
                u32* dst = &out[static_cast<size_t>(clusterIndex(g, tx, ty, s)) * stride];
                u32 n = 0;
                for (u32 l = 0; l < lightCount; ++l) {
                    const f32* e = lights + static_cast<size_t>(l) * 16;
                    if (!clusterHitsSphere(lo, hi, {e[0], e[1], e[2]}, e[3])) continue;
                    if (n < maxPerCluster) dst[1 + n] = l;
                    ++n;
                }
                dst[0] = n;
            }
        }
    }
}

} // namespace mkrender
