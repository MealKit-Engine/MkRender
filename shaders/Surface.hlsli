// Project surface shaders: the public API. A project writes one pixel function in <name>.surface.hlsl:
//     Surface surf(SurfaceInput input)
// Lighting, shadows and fog stay the renderer's. Every public field here is hard to take back: add, don't change.
#ifndef MK_SURFACE_HLSLI
#define MK_SURFACE_HLSLI

struct Surface
{
    float3 albedo;    // linear color
    float3 normal;    // world space, unit length
    float roughness;  // 0.04..1
    float metallic;   // 0..1
    float3 emissive;  // linear color
};

struct SurfaceInput
{
    float2 uv;
    float3 worldPos;
    float3 viewDir; // from the surface to the camera, unit length
    float time;     // view seconds (not the simulation tick)
    Surface base;   // what the material gives without a surface shader
};

#endif
