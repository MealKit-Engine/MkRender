#include "mkrender/Sky.h"

#include <algorithm>
#include <cmath>

// The procedural sky on the CPU. Forward.hlsl (skyRadiance) is the same math: change both together.
// Single scattering in a flat atmosphere: light from the sun is dimmed on its way down (by its air mass), scattered into the view ray by the air (Rayleigh,
// blue) and by haze (Mie, a glow around the sun), and dimmed again on the way to the eye. No textures and nothing baked, so the sun can move every frame
namespace mkrender {
namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kSkyScale = 30.0f; // sunColor -> sky brightness, so that a noon zenith is near the default skyColor
constexpr u32 kSamples = 512;

f32 smoothStep(f32 a, f32 b, f32 x) {
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// How much more air a ray at this height (the y of its direction) goes through than one straight up: 1 up, about 40 along the horizon
f32 airMass(f32 y) {
    const f32 h = std::max(y, 0.0f);
    return 1.0f / (h + 0.025f * std::exp(-11.0f * h));
}

f32 dayAmount(f32 sunY) { return smoothStep(-0.12f, 0.08f, sunY); }

// sun and d are unit vectors
Vec3 radiance(const ProceduralSky& sky, Vec3 sun, Vec3 sunColor, Vec3 ground, Vec3 d) {
    const f32 day = dayAmount(sun.y), intensity = std::max(sky.intensity, 0.0f), haze = std::clamp(sky.haze, 0.0f, 10.0f);
    const f32 mie = 0.025f * haze;
    const f32 c = std::clamp(dot(d, sun), -1.0f, 1.0f);
    const f32 phaseR = 3.0f / (16.0f * kPi) * (1.0f + c * c);
    constexpr f32 g = 0.76f;
    const f32 phaseM = (1.0f - g * g) / (4.0f * kPi * std::pow(1.0f + g * g - 2.0f * g * c, 1.5f));
    const f32 mv = airMass(d.y), ms = airMass(sun.y);
    const f32 rayleigh[3] = {0.046f, 0.108f, 0.264f}, light[3] = {sunColor.x, sunColor.y, sunColor.z};
    f32 out[3];
    for (u32 i = 0; i < 3; ++i) {
        const f32 tau = rayleigh[i] + mie * 1.1f;
        const f32 path = std::abs(mv - ms) < 0.01f ? mv * tau * std::exp(-tau * ms) : (std::exp(-tau * ms) - std::exp(-tau * mv)) * mv / (mv - ms);
        out[i] = light[i] * kSkyScale * path * (rayleigh[i] * phaseR + mie * phaseM) / tau * day * intensity;
    }
    const Vec3 above = Vec3{out[0], out[1], out[2]} + Vec3{0.002f, 0.003f, 0.006f} * intensity; // the night sky isn't black
    if (d.y >= 0.0f) return above;
    return lerp(above, ground * (std::max(day, 0.02f) * intensity), smoothStep(0.0f, 0.03f, -d.y));
}

// Real spherical harmonics, orders 0~2 (the basis of src/mkbake/Bake.cpp and Forward.hlsl evalSh)
void shBasis(Vec3 n, f32 (&y)[9]) {
    y[0] = 0.282095f;
    y[1] = 0.488603f * n.y;
    y[2] = 0.488603f * n.z;
    y[3] = 0.488603f * n.x;
    y[4] = 1.092548f * n.x * n.y;
    y[5] = 1.092548f * n.y * n.z;
    y[6] = 0.315392f * (3.0f * n.z * n.z - 1.0f);
    y[7] = 1.092548f * n.x * n.z;
    y[8] = 0.546274f * (n.x * n.x - n.y * n.y);
}

} // namespace

Vec3 proceduralSkyColor(const ProceduralSky& sky, Vec3 sunDirection, Vec3 sunColor, Vec3 groundColor, Vec3 direction) {
    return radiance(sky, normalize(sunDirection), sunColor, groundColor, normalize(direction));
}

SkyLight proceduralSkyLight(const ProceduralSky& sky, Vec3 sunDirection, Vec3 sunColor, Vec3 groundColor) {
    SkyLight out;
    const Vec3 sun = normalize(sunDirection);
    out.day = dayAmount(sun.y);
    // Points spread evenly over the sphere (a Fibonacci spiral), each worth the same solid angle
    const f32 solid = 4.0f * kPi / static_cast<f32>(kSamples);
    for (u32 i = 0; i < kSamples; ++i) {
        const f32 y = 1.0f - 2.0f * (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kSamples);
        const f32 r = std::sqrt(std::max(1.0f - y * y, 0.0f)), phi = static_cast<f32>(i) * 2.39996323f;
        const Vec3 d{r * std::cos(phi), y, r * std::sin(phi)};
        const Vec3 c = radiance(sky, sun, sunColor, groundColor, d);
        f32 basis[9];
        shBasis(d, basis);
        for (u32 k = 0; k < 9; ++k) {
            out.sh[k][0] += c.x * basis[k] * solid;
            out.sh[k][1] += c.y * basis[k] * solid;
            out.sh[k][2] += c.z * basis[k] * solid;
        }
    }
    const f32 band[9] = {1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f}; // Lambert convolution (A_l / pi)
    f32 basis[9];
    shBasis({0.0f, 1.0f, 0.0f}, basis);
    Vec3 up{};
    for (u32 k = 0; k < 9; ++k) {
        for (u32 c = 0; c < 3; ++c) out.sh[k][c] *= band[k];
        up = up + Vec3{out.sh[k][0], out.sh[k][1], out.sh[k][2]} * basis[k];
    }
    out.up = {std::max(up.x, 0.0f), std::max(up.y, 0.0f), std::max(up.z, 0.0f)};
    Vec3 horizon{};
    constexpr u32 kAround = 16;
    for (u32 i = 0; i < kAround; ++i) {
        const f32 a = static_cast<f32>(i) * 2.0f * kPi / static_cast<f32>(kAround);
        horizon = horizon + radiance(sky, sun, sunColor, groundColor, normalize(Vec3{std::sin(a), 0.03f, std::cos(a)}));
    }
    out.horizon = horizon * (1.0f / static_cast<f32>(kAround));
    return out;
}

} // namespace mkrender
