#pragma once

#include "mkrender/Renderer.h"

#include <algorithm>
#include <cmath>
#include <vector>

// Post settings per area: inside a box, and fading in over `blend` meters around it, the frame's exposure, bloom, lens effects and fog go over to
// the area's. Pure values worked out once a frame on the CPU for the camera's place, so a scene without areas pays nothing. Shared by the engine
// (module-render addPostAreas) and MkRender's view, which therefore agree.
namespace mkrender {

struct PostArea {
    Vec3 center;
    Quat rotation;
    Vec3 halfSize{1, 1, 1};
    f32 blend = 2.0f; // meters outside the box over which it fades in; 0 = at once
    int priority = 0; // where areas overlap the higher one is applied last; the smaller box among equal ones
    // Which groups the area sets; the others stay the frame's
    bool exposure = false, bloom = false, lens = false, fog = false, heightFog = false;
    PostParams post; // exposure; bloomIntensity, bloomThreshold, bloomTint; vignette, vignetteSmoothness, grain, chromaticAberration
    Vec3 fogColor{0.55f, 0.70f, 0.95f};
    f32 fogDensity = 0.003f;
    f32 heightFogDensity = 0.0f, heightFogBase = 0.0f, heightFogFalloff = 0.5f, heightFogMaxOpacity = 0.92f;
};

// 1 inside the box, 0 from `blend` meters away, smooth between
inline f32 postAreaWeight(const PostArea& a, Vec3 eye) {
    const Vec3 d = rotate({-a.rotation.x, -a.rotation.y, -a.rotation.z, a.rotation.w}, eye - a.center);
    const Vec3 out{std::max(std::fabs(d.x) - a.halfSize.x, 0.0f), std::max(std::fabs(d.y) - a.halfSize.y, 0.0f), std::max(std::fabs(d.z) - a.halfSize.z, 0.0f)};
    const f32 distance = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z);
    if (distance <= 0.0f) return 1.0f;
    if (distance >= a.blend) return 0.0f;
    const f32 t = 1.0f - distance / a.blend;
    return t * t * (3.0f - 2.0f * t);
}

// Changes `frame` for frame.cameraPos. areas is put in the order they are applied in
inline void applyPostAreas(FrameParams& frame, std::vector<PostArea>& areas) {
    std::stable_sort(areas.begin(), areas.end(), [](const PostArea& a, const PostArea& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.halfSize.x * a.halfSize.y * a.halfSize.z > b.halfSize.x * b.halfSize.y * b.halfSize.z;
    });
    for (const PostArea& a : areas) {
        const f32 w = postAreaWeight(a, frame.cameraPos);
        if (w <= 0.0f) continue;
        const auto mix = [w](f32& value, f32 to) { value = w >= 1.0f ? to : value + (to - value) * w; };
        const auto mix3 = [&](Vec3& value, Vec3 to) { mix(value.x, to.x), mix(value.y, to.y), mix(value.z, to.z); };
        if (a.exposure) mix(frame.post.exposure, a.post.exposure);
        if (a.bloom) {
            if (frame.post.bloomIntensity <= 0.0f) frame.post.bloomThreshold = a.post.bloomThreshold, frame.post.bloomTint = a.post.bloomTint; // off until now: only the amount fades
            mix(frame.post.bloomIntensity, a.post.bloomIntensity);
            mix(frame.post.bloomThreshold, a.post.bloomThreshold);
            mix3(frame.post.bloomTint, a.post.bloomTint);
        }
        if (a.lens) {
            if (frame.post.vignette <= 0.0f) frame.post.vignetteSmoothness = a.post.vignetteSmoothness;
            mix(frame.post.vignette, a.post.vignette);
            mix(frame.post.vignetteSmoothness, a.post.vignetteSmoothness);
            mix(frame.post.grain, a.post.grain);
            mix(frame.post.chromaticAberration, a.post.chromaticAberration);
        }
        if (a.fog) {
            mix3(frame.fogColor, a.fogColor);
            mix(frame.fogDensity, a.fogDensity);
        }
        if (a.heightFog) {
            if (frame.heightFogDensity <= 0.0f) frame.heightFogBase = a.heightFogBase, frame.heightFogFalloff = a.heightFogFalloff, frame.heightFogMaxOpacity = a.heightFogMaxOpacity;
            mix(frame.heightFogDensity, a.heightFogDensity);
            mix(frame.heightFogBase, a.heightFogBase);
            mix(frame.heightFogFalloff, a.heightFogFalloff);
            mix(frame.heightFogMaxOpacity, a.heightFogMaxOpacity);
        }
    }
}

// A box with probe global illumination (FrameParams::giCenter). Axis-aligned
struct GiVolume {
    Vec3 center, halfSize{12, 3, 12};
    f32 intensity = 1.0f;
};

// The renderer lights one box at a time: the smallest one the camera is in, else the nearest. Leaves the frame as it is without volumes
inline void applyGiVolumes(FrameParams& frame, const std::vector<GiVolume>& volumes) {
    const GiVolume* best = nullptr;
    f32 bestDistance = 0.0f, bestSize = 0.0f;
    for (const GiVolume& v : volumes) {
        if (v.halfSize.x <= 0.0f || v.halfSize.y <= 0.0f || v.halfSize.z <= 0.0f) continue;
        const Vec3 d = frame.cameraPos - v.center;
        const f32 distance = length(Vec3{std::max(std::fabs(d.x) - v.halfSize.x, 0.0f), std::max(std::fabs(d.y) - v.halfSize.y, 0.0f), std::max(std::fabs(d.z) - v.halfSize.z, 0.0f)});
        const f32 size = v.halfSize.x * v.halfSize.y * v.halfSize.z;
        if (best && (distance > bestDistance || (distance == bestDistance && size >= bestSize))) continue;
        best = &v, bestDistance = distance, bestSize = size;
    }
    if (best) frame.giCenter = best->center, frame.giHalfExtent = best->halfSize, frame.giIntensity = best->intensity;
}

} // namespace mkrender
