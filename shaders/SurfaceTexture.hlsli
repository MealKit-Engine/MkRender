// Texture parameters of project surface shaders (part of the public surface API, shaders/Surface.hlsli)
#ifndef MK_SURFACE_TEXTURE_HLSLI
#define MK_SURFACE_TEXTURE_HLSLI

#include "Bindless.hlsli"

struct SurfaceTexture
{
    uint index;      // g_textures[], 0xFFFFFFFF = none
    float4 fallback; // what a material without the texture reads
};

// slot = the material's float for this parameter: the texture index + 1, 0 = none
SurfaceTexture mkSurfaceTexture(float slot, float4 fallback)
{
    SurfaceTexture t;
    t.index = slot < 0.5 ? 0xFFFFFFFF : uint(slot) - 1;
    t.fallback = fallback;
    return t;
}

// Wrapping, mipmapped and anisotropic, like the model's own textures
float4 sampleParam(SurfaceTexture t, float2 uv)
{
    if (t.index == 0xFFFFFFFF)
        return t.fallback;
    return mkSample2D(t.index, g_linearWrap, uv);
}

// A "normal" parameter as a tangent-space vector (z is rebuilt: the map stores x and y)
float3 sampleNormal(SurfaceTexture t, float2 uv)
{
    float2 xy = sampleParam(t, uv).xy * 2.0 - 1.0;
    return float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
}

#endif
