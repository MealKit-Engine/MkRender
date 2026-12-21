// Helpers for project surface shaders (part of the public surface API: add, don't change). A shader that wants them writes
//     #include "SurfaceLib.hlsli"
// Values are 0..1 unless said otherwise. Loops count once in the editor's instruction budget.
#ifndef MK_SURFACE_LIB_HLSLI
#define MK_SURFACE_LIB_HLSLI

// ---- noise

// A fixed pseudo-random value per point, without sin (the same on every GPU)
float mkHash(float2 p)
{
    float3 q = frac(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float2 mkHash2(float2 p)
{
    float3 q = frac(p.xyx * float3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return frac((q.xx + q.yz) * q.zy);
}

// Smooth value noise, one feature per unit
float mkNoise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(mkHash(i), mkHash(i + float2(1, 0)), f.x), lerp(mkHash(i + float2(0, 1)), mkHash(i + float2(1, 1)), f.x), f.y);
}

// Layered noise: each octave is twice as fine and half as strong
float mkFbm(float2 p, int octaves)
{
    float sum = 0.0, weight = 0.5, total = 0.0;
    for (int i = 0; i < octaves; ++i)
    {
        sum += mkNoise(p) * weight;
        total += weight;
        p = p * 2.0 + 17.3;
        weight *= 0.5;
    }
    return total > 0.0 ? sum / total : 0.0;
}

// Cells: x = distance to the nearest cell point, y = that cell's random value
float2 mkVoronoi(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 best = float2(8.0, 0.0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            float2 cell = i + float2(x, y);
            float d = length(float2(x, y) + mkHash2(cell) - f);
            if (d < best.x)
                best = float2(d, mkHash(cell));
        }
    return best;
}

// ---- UV

float2 mkPanUv(float2 uv, float2 velocity, float time)
{
    return uv + velocity * time;
}

// angle in radians
float2 mkRotateUv(float2 uv, float angle, float2 center)
{
    float s, c;
    sincos(angle, s, c);
    float2 d = uv - center;
    return float2(d.x * c - d.y * s, d.x * s + d.y * c) + center;
}

// x = angle around the center (0..1), y = distance from it
float2 mkPolarUv(float2 uv, float2 center)
{
    float2 d = uv - center;
    return float2(atan2(d.y, d.x) * 0.15915494 + 0.5, length(d));
}

// ---- color and light

float mkLuminance(float3 color)
{
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

// 0 = gray, 1 = unchanged, above 1 = stronger
float3 mkSaturation(float3 color, float amount)
{
    return max(lerp(mkLuminance(color).xxx, color, amount), 0.0);
}

// turns in full circles (0.5 = the opposite hue)
float3 mkHueShift(float3 color, float turns)
{
    float s, c;
    sincos(turns * 6.2831853, s, c);
    const float3 k = 0.57735027;
    return max(color * c + cross(k, color) * s + k * dot(k, color) * (1.0 - c), 0.0);
}

// value from one range to another, not clamped
float mkRemap(float value, float fromMin, float fromMax, float toMin, float toMax)
{
    return toMin + (value - fromMin) * (toMax - toMin) / (fromMax - fromMin);
}

// 0 facing the camera, 1 at grazing angles
float mkFresnel(float3 normal, float3 viewDir, float power)
{
    return pow(1.0 - saturate(dot(normal, viewDir)), power);
}

#endif
