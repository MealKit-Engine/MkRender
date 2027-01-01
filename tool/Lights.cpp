#include "Lights.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkrender::tool {
namespace {

constexpr f32 kRadians = 0.01745329f;

f32 number(const Entity& e, const char* key, f32 fallback) {
    const std::string text = e.field(key);
    char* end = nullptr;
    const f32 v = std::strtof(text.c_str(), &end);
    return !text.empty() && end != text.c_str() && std::isfinite(v) ? v : fallback;
}

f32 toLinear(u8 c) {
    const f32 x = static_cast<f32>(c) / 255.0f;
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}

Vec3 linearColor(const Entity& e, const char* key, u8 r, u8 g, u8 b) {
    u8 c[4] = {r, g, b, 255};
    parseColorText(e.field(key), c);
    return {toLinear(c[0]), toLinear(c[1]), toLinear(c[2])};
}

struct SkyKey {
    f32 elevation; // of the sun, degrees
    Vec3 sun, sky, ground, fog;
};
// The last one is a new scene's own light
constexpr SkyKey kSky[] = {
    {-14.0f, {0.030f, 0.045f, 0.090f}, {0.005f, 0.010f, 0.030f}, {0.004f, 0.005f, 0.010f}, {0.010f, 0.015f, 0.035f}},
    {-4.0f, {0.0f, 0.0f, 0.0f}, {0.030f, 0.050f, 0.140f}, {0.015f, 0.015f, 0.025f}, {0.100f, 0.080f, 0.130f}},
    {0.0f, {0.450f, 0.170f, 0.060f}, {0.080f, 0.130f, 0.300f}, {0.060f, 0.050f, 0.050f}, {0.550f, 0.300f, 0.200f}},
    {8.0f, {1.000f, 0.720f, 0.450f}, {0.140f, 0.260f, 0.620f}, {0.150f, 0.120f, 0.100f}, {0.620f, 0.550f, 0.550f}},
    {30.0f, {1.000f, 0.950f, 0.850f}, {0.180f, 0.360f, 0.850f}, {0.200f, 0.170f, 0.140f}, {0.550f, 0.700f, 0.950f}},
};
constexpr f32 kMoonBelow = -4.0f; // where the sun's own light is gone: from there the moon shines, so the change of direction isn't seen

} // namespace

bool isAreaLight(const Entity& e) { return number(e, "areaWidth", 0.0f) > 0.0f && number(e, "areaHeight", 0.0f) > 0.0f; }
bool isSpot(const Entity& e) { return number(e, "spotAngle", 0.0f) > 0.0f && !isAreaLight(e); }

bool lightOf(const Scene& scene, const Entity& e, PointLight& out, const std::function<u32(const std::string& image)>& cookie) {
    const f32 intensity = number(e, "intensity", 3.0f), range = number(e, "range", 6.0f);
    if (intensity <= 0.0f || range <= 0.0f) return false;
    const Transform w = worldTransform(scene, e);
    out = {};
    out.position = w.position;
    out.range = range;
    out.color = linearColor(e, "color", 255, 214, 160) * intensity;
    out.castShadow = e.field("castShadow") == "true";
    out.shadowSize = std::max(number(e, "lightSize", 0.0f), 0.0f);
    if (isAreaLight(e)) {
        out.direction = rotate(w.rotation, {0.0f, 0.0f, 1.0f});
        out.areaRight = rotate(w.rotation, {1.0f, 0.0f, 0.0f});
        out.areaWidth = number(e, "areaWidth", 0.0f);
        out.areaHeight = number(e, "areaHeight", 0.0f);
    } else if (const f32 angle = number(e, "spotAngle", 0.0f); angle > 0.0f) {
        out.direction = rotate(w.rotation, {0.0f, 0.0f, 1.0f});
        out.outerAngle = std::min(angle, 88.0f) * kRadians;
        out.innerAngle = out.outerAngle * (1.0f - std::clamp(number(e, "spotSoftness", 0.3f), 0.0f, 1.0f));
        if (const std::string image = e.field("cookie"); cookie && !image.empty()) out.cookie = cookie(image);
    }
    return true;
}

bool waterSheetOf(const Scene& scene, const Entity& e, WaterSheet& out) {
    const Transform w = worldTransform(scene, e);
    const Vec3 half = Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f;
    if (e.field("surface") != "true" || half.x <= 0.0f || half.z <= 0.0f) return false;
    out = {};
    out.min = w.position - half;
    out.max = w.position + half;
    f32 flow[3] = {};
    if (std::sscanf(e.field("flow").c_str(), "%f %f %f", &flow[0], &flow[1], &flow[2]) == 3) out.flow = {flow[0], 0.0f, flow[2]};
    const Vec3 shallow = linearColor(e, "shallowColor", 89, 153, 149), deep = linearColor(e, "deepColor", 25, 63, 75);
    out.shallowColor[0] = shallow.x, out.shallowColor[1] = shallow.y, out.shallowColor[2] = shallow.z;
    out.deepColor[0] = deep.x, out.deepColor[1] = deep.y, out.deepColor[2] = deep.z;
    out.clearness = std::max(number(e, "clearness", 2.0f), 0.05f);
    out.waveHeight = std::max(number(e, "waveHeight", 0.12f), 0.0f);
    out.waveLength = std::max(number(e, "waveLength", 9.0f), 0.1f);
    out.foamWidth = std::max(number(e, "foamWidth", 0.6f), 0.0f);
    out.caustics = std::max(number(e, "caustics", 0.5f), 0.0f);
    out.wetBand = std::max(number(e, "wetBand", 0.2f), 0.0f);
    out.mirror = e.field("mirror") == "true";
    return true;
}

bool decalOf(const Scene& scene, const Entity& e, Vec3 eye, Decal& out, int& order, const std::function<u32(const std::string& image)>& picture) {
    const std::string image = e.field("image");
    f32 opacity = std::clamp(number(e, "opacity", 1.0f), 0.0f, 1.0f);
    const f32 far = number(e, "fadeDistance", 0.0f);
    const Transform w = worldTransform(scene, e);
    if (far > 0.0f) opacity *= std::clamp((far - length(w.position - eye)) / (far * 0.2f), 0.0f, 1.0f); // over the last fifth
    const Vec3 half = Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f;
    if (image.empty() || opacity <= 0.0f || half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f) return false;
    out = {};
    out.texture = picture(image);
    if (!out.texture) return false;
    u8 c[4] = {255, 255, 255, 255};
    parseColorText(e.field("tint"), c);
    out.position = w.position;
    out.rotation = w.rotation;
    out.halfExtents = half;
    out.color = rgba(c[0], c[1], c[2], static_cast<u8>(opacity * 255.0f + 0.5f));
    order = static_cast<int>(number(e, "order", 0.0f));
    return true;
}

PostArea postAreaOf(const Scene& scene, const Entity& e) {
    const Transform w = worldTransform(scene, e);
    const auto on = [&](const char* key) { return e.field(key) == "true"; };
    PostArea a;
    a.center = w.position;
    a.rotation = w.rotation;
    a.halfSize = Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f;
    a.blend = std::max(number(e, "blend", 2.0f), 0.0f);
    a.priority = static_cast<int>(number(e, "priority", 0.0f));
    a.exposure = on("useExposure");
    a.post.exposure = number(e, "exposure", 0.0f);
    a.bloom = on("useBloom");
    a.post.bloomIntensity = number(e, "bloomIntensity", 0.25f);
    a.post.bloomThreshold = number(e, "bloomThreshold", 1.0f);
    a.post.bloomTint = linearColor(e, "bloomTint", 255, 255, 255);
    a.lens = on("useLens");
    a.post.vignette = number(e, "vignette", 0.0f);
    a.post.vignetteSmoothness = number(e, "vignetteSmoothness", 0.5f);
    a.post.grain = number(e, "grain", 0.0f);
    a.post.chromaticAberration = number(e, "chromaticAberration", 0.0f);
    a.fog = on("useFog");
    a.fogColor = linearColor(e, "fogColor", 195, 218, 249);
    a.fogDensity = number(e, "fogDensity", 0.003f);
    a.heightFog = on("useHeightFog");
    a.heightFogDensity = number(e, "heightFogDensity", 0.0f);
    a.heightFogBase = number(e, "heightFogBase", 0.0f);
    a.heightFogFalloff = number(e, "heightFogFalloff", 0.5f);
    a.heightFogMaxOpacity = number(e, "heightFogMaxOpacity", 0.92f);
    return a;
}

Vec3 sunAt(f32 hour, f32 latitude, f32 north) {
    const f32 h = (hour - 12.0f) * 15.0f * kRadians, lat = latitude * kRadians, turn = north * kRadians;
    const f32 east = -std::sin(h), northward = -std::sin(lat) * std::cos(h), up = std::cos(lat) * std::cos(h);
    return {northward * std::sin(turn) + east * std::cos(turn), up, northward * std::cos(turn) - east * std::sin(turn)};
}

void setTimeOfDay(Environment& env, f32 hour, f32 latitude, f32 north, bool colors) {
    Vec3 d = sunAt(hour, latitude, north);
    const f32 elevation = std::asin(std::clamp(d.y, -1.0f, 1.0f)) / kRadians;
    if (elevation < kMoonBelow) d = d * -1.0f;
    if (d.y < 0.02f) d.y = 0.02f; // never from under the floor
    d = normalize(d);
    const auto tidy = [](f32 v) { return std::round(v * 10000.0f) / 10000.0f; }; // the scene stays readable
    env.sunDirection = {tidy(d.x), tidy(d.y), tidy(d.z)};
    if (!colors) return;
    const SkyKey* a = &kSky[0];
    const SkyKey* b = a;
    f32 t = 0.0f;
    for (const SkyKey& key : kSky) {
        b = &key;
        if (elevation <= key.elevation) break;
        a = &key;
    }
    if (a != b && b->elevation > a->elevation) t = std::clamp((elevation - a->elevation) / (b->elevation - a->elevation), 0.0f, 1.0f);
    const auto mix = [&](Vec3 x, Vec3 y) { return Vec3{tidy(x.x + (y.x - x.x) * t), tidy(x.y + (y.y - x.y) * t), tidy(x.z + (y.z - x.z) * t)}; };
    env.sunColor = mix(a->sun, b->sun);
    env.skyColor = mix(a->sky, b->sky);
    env.groundColor = mix(a->ground, b->ground);
    env.fogColor = mix(a->fog, b->fog);
}

void setAnimeLook(Environment& env) {
    env.sunColor = {0.76f, 0.74f, 0.7f};
    env.skyColor = {0.22f, 0.28f, 0.4f};
    env.groundColor = {0.26f, 0.24f, 0.22f};
    env.setPost("toneMapping", "false");
    env.setPost("neutral", "true");
    // Bloom starts half a step below its threshold (Post.hlsl PSBloomDown): from 1.5 on, nothing up to white glows
    if (std::strtof(env.postValue("bloomThreshold").c_str(), nullptr) < 1.5f) env.setPost("bloomThreshold", "1.5");
}

} // namespace mkrender::tool
