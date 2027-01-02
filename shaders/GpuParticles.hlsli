// The emitter of GPU particles as the ring has it (render::GpuParticles, 896 bytes) and one particle's state (48 bytes): shared by the step
// (GpuParticles.hlsl) and the drawing (ParticleLook.hlsl VSGpu)
#ifndef MK_GPU_PARTICLES
#define MK_GPU_PARTICLES

static const uint kGpuState = 48u; // position age | velocity lifetime | random bits, rotation, light of the point lights (3 half floats, for lit ones)
// After all of those, for an emitter with a node graph: what it remembers (4 numbers), its number | size, color (RGBA8), rotation as the graph gives them
static const uint kGpuGraphState = 32u;
static const uint kGpuCurves = 256u;
static const uint kGpuCurveSteps = 16u;
static const uint kGpuColors = 768u;
static const uint kGpuLocal = 1u, kGpuReset = 2u, kGpuFloor = 4u, kGpuDepth = 8u, kGpuCellBlend = 64u, kGpuCellRandom = 128u, kGpuUpright = 256u, kGpuGraphLook = 512u; // GpuParticles::state

uint gpuHash(uint v) // PCG
{
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float gpuRandom(inout uint s) // 0..1
{
    s = gpuHash(s);
    return float(s >> 8) / 16777216.0;
}

float3 gpuRotate(float4 q, float3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }

// The two sides of a value at a share of life: `table` 0 = size | gravity, 1 = drag | spin. xy = first pair (value, other side), zw = second
float4 gpuCurve(ByteAddressBuffer b, uint emitter, uint table, float life)
{
    float at = saturate(life) * float(kGpuCurveSteps - 1u);
    uint i = min((uint)at, kGpuCurveSteps - 2u);
    uint o = emitter + kGpuCurves + table * 256u + i * 16u;
    return lerp(asfloat(b.Load4(o)), asfloat(b.Load4(o + 16u)), at - float(i));
}
// A particle's own mix of the two sides, another one per value
float gpuMix(uint random, uint what) { return float(gpuHash(random ^ (what * 0x9E3779B9u)) >> 8) / 16777216.0; }

float4 gpuColor(uint c) { return float4(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu, c >> 24) / 255.0; } // sRGB

// A particle's size and color by the emitter's fields
float4 gpuLook(ByteAddressBuffer b, uint emitter, float life, uint random, out float size)
{
    float4 sizes = gpuCurve(b, emitter, 0u, life);
    size = max(lerp(sizes.x, sizes.y, gpuMix(random, 1u)), 0.0);
    float t = life * float(kGpuCurveSteps - 1u);
    uint i = min((uint)t, kGpuCurveSteps - 2u);
    uint4 c = b.Load4(emitter + kGpuColors + i * 8u); // this step's two sides, the next one's
    float mixed = gpuMix(random, 5u);
    return lerp(lerp(gpuColor(c.x), gpuColor(c.y), mixed), lerp(gpuColor(c.z), gpuColor(c.w), mixed), t - float(i));
}

#endif
