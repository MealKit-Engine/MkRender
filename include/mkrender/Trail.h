#pragma once

#include "mkrender/DrawList.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

// A weapon trail: the sheet a blade sweeps over, from where its two ends were (oldest first). Between two moments the sheet is rounded, so a fast swing
// at 30 frames a second is an arc too. Drawn as particle looks (kLookSheet): call it again every frame with the points that are left.
namespace mkrender {

struct TrailEdge {
    Vec3 base, tip;
    f32 age = 0.0f;     // seconds ago
    bool first = false; // not joined to the one before
};
struct TrailLook {
    f32 seconds = 0.25f;                         // how long a place stays
    u32 color = 0xFFFFFFFFu, colorEnd = 0x00FFFFFFu; // rgba() at age 0 and at `seconds`
    u32 texture = ~0u;                           // textureIndex: its top is where the blade is now, its bottom the trail's end, its left side the base
    u32 flags = 0;                               // kLookAdditive, particleSoftFlags
    f32 softness = 0.35f;                        // of both sides, without a picture
};
inline constexpr u32 kTrailSteps = 12; // pieces between two points, at most

namespace detail {
inline u32 mixRgba(u32 a, u32 b, f32 t) {
    u32 out = 0;
    for (u32 shift = 0; shift < 32; shift += 8) {
        const f32 x = static_cast<f32>((a >> shift) & 0xFFu), y = static_cast<f32>((b >> shift) & 0xFFu);
        out |= static_cast<u32>(x + (y - x) * t + 0.5f) << shift;
    }
    return out;
}
inline Vec3 trailCurve(Vec3 before, Vec3 a, Vec3 b, Vec3 after, f32 t) { // Catmull-Rom
    const f32 t2 = t * t, t3 = t2 * t;
    return (a * 2.0f + (b - before) * t + (before * 2.0f - a * 5.0f + b * 4.0f - after) * t2 + (a * 3.0f - before - b * 3.0f + after) * t3) * 0.5f;
}
inline f32 trailLength(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
} // namespace detail

inline void addTrail(DrawList& out, const TrailEdge* edges, size_t count, const TrailLook& look, u32 shader = 0) {
    if (!(look.seconds > 0.0f)) return;
    for (size_t i = 1; i < count; ++i) {
        const TrailEdge &a = edges[i - 1], &b = edges[i];
        if (b.first || b.age >= look.seconds || a.age <= b.age) continue;
        const TrailEdge &before = a.first || i < 2 ? a : edges[i - 2], &after = i + 1 < count && !edges[i + 1].first ? edges[i + 1] : b;
        const Vec3 bladeA = a.tip - a.base, bladeB = b.tip - b.base;
        const f32 lengths = detail::trailLength(bladeA) * detail::trailLength(bladeB);
        const f32 turn = lengths > 1e-8f ? std::acos(std::clamp((bladeA.x * bladeB.x + bladeA.y * bladeB.y + bladeA.z * bladeB.z) / lengths, -1.0f, 1.0f)) : 0.0f;
        const f32 way = std::max(detail::trailLength(b.tip - a.tip), detail::trailLength(b.base - a.base));
        if (way < 1e-5f) continue; // the blade stands still
        // Another piece for every 5 degrees, and where its path may bend
        const u32 bend = i >= 2 || i + 1 < count ? static_cast<u32>(way / 0.1f) : 0u;
        const u32 steps = std::clamp(std::max(static_cast<u32>(turn / 0.0873f), std::min(bend, 4u)) + 1u, 1u, kTrailSteps);
        const f32 end = a.age > look.seconds ? (a.age - look.seconds) / (a.age - b.age) : 0.0f; // the trail's end lies in between
        const auto edge = [&](f32 t, Vec3& base, Vec3& tip) {
            base = detail::trailCurve(before.base, a.base, b.base, after.base, t);
            tip = detail::trailCurve(before.tip, a.tip, b.tip, after.tip, t);
        };
        Vec3 base0, tip0;
        edge(end, base0, tip0);
        f32 share0 = std::min(a.age / look.seconds, 1.0f);
        for (u32 s = 1; s <= steps; ++s) {
            const f32 t = end + (1.0f - end) * static_cast<f32>(s) / static_cast<f32>(steps);
            Vec3 base1, tip1;
            edge(t, base1, tip1);
            const f32 share1 = (a.age + (b.age - a.age) * t) / look.seconds;
            ParticleLook p;
            const Vec3 middle0 = (base0 + tip0) * 0.5f, middle1 = (base1 + tip1) * 0.5f;
            p.position = (middle0 + middle1) * 0.5f;
            p.axis = (middle1 - middle0) * 0.5f;
            p.size = detail::trailLength(tip0 - base0), p.sizeEnd = detail::trailLength(tip1 - base1);
            p.rotation = packDirection(tip0 - base0), p.frameMix = packDirection(tip1 - base1);
            p.color = detail::mixRgba(look.color, look.colorEnd, share0), p.colorEnd = detail::mixRgba(look.color, look.colorEnd, share1);
            p.flags = look.flags | kLookSegment | kLookSheet;
            p.softness = look.softness;
            p.texture = look.texture;
            p.life = particleLife((share0 + share1) * 0.5f, 0.0f);
            p.uv0[1] = 0.002f + 0.996f * share1, p.uv0[3] = 0.002f + 0.996f * share0; // its picture repeats along: stay off the seam
            out.addParticleLook(p, shader);
            base0 = base1, tip0 = tip1, share0 = share1;
        }
    }
}

} // namespace mkrender
