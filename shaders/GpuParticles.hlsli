// The emitter of GPU particles as the ring has it (render::GpuParticles, 896 bytes) and one particle's state (48 bytes): shared by the step
// (GpuParticles.hlsl) and the drawing (ParticleLook.hlsl VSGpu)
#ifndef MK_GPU_PARTICLES
#define MK_GPU_PARTICLES

static const uint kGpuState = 48u; // position age | velocity lifetime | random bits, rotation, light of the point lights (3 half floats, for lit ones)
static const uint kGpuCurves = 256u;
static const uint kGpuCurveSteps = 16u;
static const uint kGpuColors = 768u;
static const uint kGpuLocal = 1u, kGpuReset = 2u, kGpuFloor = 4u, kGpuDepth = 8u, kGpuCellBlend = 64u, kGpuCellRandom = 128u, kGpuUpright = 256u; // GpuParticles::state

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

#endif
