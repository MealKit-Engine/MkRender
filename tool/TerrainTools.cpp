#include "TerrainTools.h"

#include <algorithm>
#include <cmath>

namespace mkrender::tool {
namespace {

constexpr f32 kMaxSample = 65535.0f;

f32 smooth(f32 t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The samples a circle can touch
struct Circle {
    f32 ox, oz, dx, dz; // world position of sample (0, 0), sample spacing
    i32 x0, z0, x1, z1; // inclusive
    bool empty = true;
};
Circle circleOf(const Heightmap& map, Vec3 center, Vec3 size, Vec3 point, f32 radius) {
    Circle c{};
    if (!map.valid() || radius <= 0.0f || size.x <= 0.0f || size.y <= 0.0f || size.z <= 0.0f) return c;
    const f32 cells = static_cast<f32>(map.size - 1), last = cells;
    c.ox = center.x - size.x * 0.5f;
    c.oz = center.z - size.z * 0.5f;
    c.dx = size.x / cells;
    c.dz = size.z / cells;
    const f32 x0 = std::floor((point.x - radius - c.ox) / c.dx), x1 = std::ceil((point.x + radius - c.ox) / c.dx);
    const f32 z0 = std::floor((point.z - radius - c.oz) / c.dz), z1 = std::ceil((point.z + radius - c.oz) / c.dz);
    if (!(x1 >= 0.0f && z1 >= 0.0f && x0 <= last && z0 <= last)) return c;
    c.x0 = static_cast<i32>(std::max(x0, 0.0f));
    c.x1 = static_cast<i32>(std::min(x1, last));
    c.z0 = static_cast<i32>(std::max(z0, 0.0f));
    c.z1 = static_cast<i32>(std::min(z1, last));
    c.empty = false;
    return c;
}

f32 random01(u64& seed) {
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<f32>(seed >> 40) / 16777216.0f;
}

} // namespace

u32 erosionDroplets(const Heightmap& map, Vec3 size, f32 radius, f32 strength, f32 dt) {
    if (!map.valid() || size.x <= 0.0f || size.z <= 0.0f) return 0;
    const f32 cells = static_cast<f32>(map.size - 1);
    const f32 samples = std::min(3.14159265f * radius * radius / ((size.x / cells) * (size.z / cells)), static_cast<f32>(map.samples.size()));
    // Strength 1: about three droplets a sample each second
    return static_cast<u32>(std::clamp(std::ceil(samples * 3.0f * strength * dt), 0.0f, 3000.0f));
}

SampleRect erodeBrush(Heightmap& map, Vec3 center, Vec3 size, Vec3 point, f32 radius, u32 droplets, u64& seed) {
    const Circle c = circleOf(map, center, size, point, radius);
    if (c.empty || !droplets) return {};
    // Heights of the rectangle in cells (so slopes don't depend on the box's scale) and each sample's share of the brush
    const i32 w = c.x1 - c.x0 + 1, h = c.z1 - c.z0 + 1;
    if (w < 2 || h < 2) return {};
    const f32 cell = (c.dx + c.dz) * 0.5f, toCells = size.y / kMaxSample / cell;
    std::vector<f32> ground(static_cast<size_t>(w) * h), share(ground.size());
    for (i32 z = 0; z < h; ++z)
        for (i32 x = 0; x < w; ++x) {
            const f32 px = c.ox + static_cast<f32>(c.x0 + x) * c.dx - point.x, pz = c.oz + static_cast<f32>(c.z0 + z) * c.dz - point.z;
            ground[z * w + x] = static_cast<f32>(map.at(static_cast<u32>(c.x0 + x), static_cast<u32>(c.z0 + z))) * toCells;
            share[z * w + x] = smooth((1.0f - std::sqrt(px * px + pz * pz) / radius) * 2.0f); // full in the inner half
        }
    const std::vector<f32> before = ground;

    struct Spot {
        i32 i;
        f32 u, v;
    };
    const auto spot = [&](f32 x, f32 z) {
        const i32 ix = std::clamp(static_cast<i32>(x), 0, w - 2), iz = std::clamp(static_cast<i32>(z), 0, h - 2);
        return Spot{iz * w + ix, x - static_cast<f32>(ix), z - static_cast<f32>(iz)};
    };
    const auto heightAt = [&](Spot s) {
        const f32 a = lerp(ground[s.i], ground[s.i + 1], s.u), b = lerp(ground[s.i + w], ground[s.i + w + 1], s.u);
        return lerp(a, b, s.v);
    };
    // Adds `amount` (negative: takes it) around the spot, weighted by the brush; returns what was really moved
    const auto move = [&](Spot s, f32 amount) {
        const i32 at[4] = {s.i, s.i + 1, s.i + w, s.i + w + 1};
        const f32 k[4] = {(1 - s.u) * (1 - s.v), s.u * (1 - s.v), (1 - s.u) * s.v, s.u * s.v};
        f32 moved = 0.0f;
        for (int n = 0; n < 4; ++n) {
            const f32 d = amount * k[n] * share[at[n]];
            ground[at[n]] += d;
            moved += d;
        }
        return moved;
    };

    // Soil comes from a small round patch, not one spot, so droplets cut channels instead of pinholes
    const auto dig = [&](f32 x, f32 z, f32 amount) {
        constexpr f32 kReach = 2.0f; // cells
        const i32 x0 = std::max(static_cast<i32>(std::ceil(x - kReach)), 0), x1 = std::min(static_cast<i32>(x + kReach), w - 1);
        const i32 z0 = std::max(static_cast<i32>(std::ceil(z - kReach)), 0), z1 = std::min(static_cast<i32>(z + kReach), h - 1);
        const auto weight = [&](i32 i, i32 j) {
            const f32 px = static_cast<f32>(i) - x, pz = static_cast<f32>(j) - z;
            return std::max(0.0f, kReach - std::sqrt(px * px + pz * pz));
        };
        f32 sum = 0.0f, taken = 0.0f;
        for (i32 j = z0; j <= z1; ++j)
            for (i32 i = x0; i <= x1; ++i) sum += weight(i, j);
        if (sum <= 0.0f) return taken;
        for (i32 j = z0; j <= z1; ++j)
            for (i32 i = x0; i <= x1; ++i) {
                const f32 d = amount * weight(i, j) / sum * share[j * w + i];
                ground[j * w + i] -= d;
                taken += d;
            }
        return taken;
    };

    const f32 cx = (point.x - c.ox) / c.dx - static_cast<f32>(c.x0), cz = (point.z - c.oz) / c.dz - static_cast<f32>(c.z0);
    const f32 rx = radius / c.dx, rz = radius / c.dz;
    const auto inside = [&](f32 x, f32 z) {
        const f32 px = (x - cx) / rx, pz = (z - cz) / rz;
        return x >= 0.0f && z >= 0.0f && x <= static_cast<f32>(w - 1) && z <= static_cast<f32>(h - 1) && px * px + pz * pz < 1.0f;
    };
    for (u32 drop = 0; drop < droplets; ++drop) {
        const f32 a = random01(seed) * 6.2831853f, r = std::sqrt(random01(seed));
        f32 x = cx + std::cos(a) * r * rx, z = cz + std::sin(a) * r * rz;
        if (!inside(x, z)) continue;
        f32 vx = 0.0f, vz = 0.0f, speed = 1.0f, water = 1.0f, soil = 0.0f;
        for (int step = 0; step < 32; ++step) {
            const Spot s = spot(x, z);
            const f32 gx = lerp(ground[s.i + 1] - ground[s.i], ground[s.i + w + 1] - ground[s.i + w], s.v);
            const f32 gz = lerp(ground[s.i + w] - ground[s.i], ground[s.i + w + 1] - ground[s.i + 1], s.u);
            vx = vx * 0.1f - gx * 0.9f;
            vz = vz * 0.1f - gz * 0.9f;
            const f32 len = std::sqrt(vx * vx + vz * vz);
            if (len < 1e-6f) break; // level: nowhere to run
            const f32 nx = x + vx / len, nz = z + vz / len;
            if (!inside(nx, nz)) break;
            const f32 old = heightAt(s), fall = old - heightAt(spot(nx, nz));
            const f32 room = std::max(fall, 0.02f) * speed * water;
            if (fall < 0.0f || soil > room) { // uphill fills the hollow behind; a slow droplet drops the excess
                const f32 amount = fall < 0.0f ? std::min(-fall, soil) : (soil - room) * 0.3f;
                soil -= move(s, amount);
            } else {
                soil += dig(x, z, std::min((room - soil) * 0.15f, fall)); // never deeper than the drop: no pits
            }
            speed = std::min(std::sqrt(std::max(0.0f, speed * speed + fall)), 2.0f);
            water *= 0.97f;
            x = nx;
            z = nz;
        }
        if (soil > 0.0f) move(spot(x, z), soil); // near the rim part of it is carried away
    }

    bool touched = false;
    for (i32 z = 0; z < h; ++z)
        for (i32 x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(z) * w + x;
            if (ground[i] == before[i]) continue;
            u16& s = map.samples[static_cast<size_t>(c.z0 + z) * map.size + static_cast<size_t>(c.x0 + x)];
            const u16 next = static_cast<u16>(std::lround(std::clamp(ground[i] / toCells, 0.0f, kMaxSample)));
            if (next != s) s = next, touched = true;
        }
    if (!touched) return {};
    return {static_cast<u32>(c.x0), static_cast<u32>(c.z0), static_cast<u32>(c.x1), static_cast<u32>(c.z1), false};
}

f32 stampProfile(StampShape shape, f32 r) {
    if (!(r < 1.0f)) return 0.0f;
    r = std::max(r, 0.0f);
    switch (shape) {
    case StampShape::Hill: return smooth(1.0f - r);
    case StampShape::Mountain: return std::pow(1.0f - r, 1.6f);
    case StampShape::Mesa: return smooth((1.0f - r) / 0.4f); // flat over the inner 60 %
    case StampShape::Crater: // a bowl inside a raised rim
        return r < 0.75f ? lerp(-1.0f, 0.35f, smooth(r / 0.75f)) : 0.35f * smooth((1.0f - r) / 0.25f);
    }
    return 0.0f;
}

SampleRect applyStamp(Heightmap& map, Vec3 center, Vec3 size, StampShape shape, Vec3 point, f32 radius, f32 height) {
    const Circle c = circleOf(map, center, size, point, radius);
    if (c.empty) return {};
    bool touched = false;
    for (i32 z = c.z0; z <= c.z1; ++z)
        for (i32 x = c.x0; x <= c.x1; ++x) {
            const f32 wx = c.ox + static_cast<f32>(x) * c.dx, wz = c.oz + static_cast<f32>(z) * c.dz;
            const f32 px = wx - point.x, pz = wz - point.z;
            f32 k = stampProfile(shape, std::sqrt(px * px + pz * pz) / radius);
            if (k == 0.0f) continue;
            if (shape == StampShape::Mountain) { // ridges, so it isn't a smooth cone
                const f32 f = 6.0f / radius;
                k *= 0.65f + 0.7f * (valueNoise2(wx * f, wz * f) * 0.65f + valueNoise2(wx * f * 2.3f + 17.0f, wz * f * 2.3f - 9.0f) * 0.35f);
            }
            u16& s = map.samples[static_cast<size_t>(z) * map.size + x];
            const f32 value = static_cast<f32>(s) + k * height / size.y * kMaxSample;
            const u16 next = static_cast<u16>(std::lround(std::clamp(value, 0.0f, kMaxSample)));
            if (next != s) s = next, touched = true;
        }
    if (!touched) return {};
    return {static_cast<u32>(c.x0), static_cast<u32>(c.z0), static_cast<u32>(c.x1), static_cast<u32>(c.z1), false};
}

f32 slopeDegrees(Vec3 normal) {
    const f32 len = length(normal);
    if (!(len > 1e-6f)) return 0.0f;
    return std::acos(std::min(std::fabs(normal.y) / len, 1.0f)) * (180.0f / 3.14159265f);
}

bool scatterAllowed(const ScatterLimits& limits, f32 y, Vec3 normal) {
    if (limits.height && (y < limits.minHeight || y > limits.maxHeight)) return false;
    if (!limits.slope) return true;
    const f32 slope = slopeDegrees(normal);
    return slope >= limits.minSlope - 0.05f && slope <= limits.maxSlope + 0.05f;
}

void sinkScatter(std::vector<ScatterInstance>& items, size_t from, f32 sink) {
    for (size_t i = from; i < items.size(); ++i) items[i].position.y -= sink * items[i].scale;
}

} // namespace mkrender::tool
