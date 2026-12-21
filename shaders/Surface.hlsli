// Project surface shaders: the public API. A project writes one pixel function in <name>.surface.hlsl:
//     Surface surf(SurfaceInput input)
// Lighting, shadows and fog stay the renderer's. Every public field here is hard to take back: add, don't change.
#ifndef MK_SURFACE_HLSLI
#define MK_SURFACE_HLSLI

#include "SurfaceTexture.hlsli"

struct Surface
{
    float3 albedo;    // linear color
    float3 normal;    // world space, unit length
    float roughness;  // 0.04..1
    float metallic;   // 0..1
    float3 emissive;  // linear color
};

// A file with parameters gets its own SurfaceParams, defined before this include by whoever compiles it
#ifndef MK_SURFACE_PARAMS
struct SurfaceParams { float none; };
SurfaceParams mkSurfaceParams(float4 values[4])
{
    SurfaceParams p;
    p.none = 0.0;
    return p;
}
#endif

// Vertex movement, optional: a line "//@vertex <max meters>" in the file, and
//     float3 surfOffset(VertexInput input)
// returns how far to move the vertex in world space (cut to that length, so culling knows how far it can go). The lighting
// normal stays the mesh's: set surf()'s normal where the movement should show in the shading. Textures can't be sampled here
// with sampleParam (no screen derivatives in a vertex shader)
struct VertexInput
{
    float3 worldPos;  // before the offset
    float3 objectPos; // the object's origin (for a phase per object)
    float3 normal;    // world space, unit length
    float2 uv;
    float4 color; // vertex color as stored (glTF COLOR_0)
    float time;   // view seconds, as in SurfaceInput
    SurfaceParams params;
};

struct SurfaceInput
{
    float2 uv;
    float3 worldPos;
    float3 viewDir; // from the surface to the camera, unit length
    float time;     // view seconds (not the simulation tick)
    Surface base;   // what the material gives without a surface shader
    SurfaceParams params;
};

#endif
