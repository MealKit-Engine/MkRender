// Probe volume global illumination, the compute half (Renderer::setProbeGi). The renderer drew the scene from one probe position into six 32 x 32 HDR faces (+X -X +Y -Y +Z -Z,
// the same view basis as Renderer.cpp giFaces); this pass turns them into an ambient cube: for each of the six axes, the cosine weighted average of the light arriving
// around it, (1 / pi) * sum(L * max(dot(dir, axis), 0) * solid angle). One thread group per probe (all the probes of a frame in one dispatch), 64 threads, each adds up a slice of the 6144 texels, then a tree reduction.
// Output (g_rwBuffers[outBuffer]): per probe 6 float4 (rgb, w = the stamp once written; Forward.hlsl giAmbient reads them). Blends with the old value (temporal smoothing).
#include "Compute.hlsli"

struct GiPush // 28 bytes (render::Renderer GiPush)
{
    uint ring;       // g_ring index
    uint table;      // byte offset in the ring: per probe of this frame 16 words (probe index, the six +X -X +Y -Y +Z -Z face textures, the six distance textures, 0 0 0)
    uint outBuffer;  // g_rwBuffers index of the probe buffer
    float blend;     // weight of the new value (1 = replace)
    uint size;       // face size in texels
    float maxDistance;
    float stamp;     // w of a probe written for the current box
};
[[vk::push_constant]] ConstantBuffer<GiPush> pc : register(b0);

static const float3 kForward[6] = {float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1)};
static const float3 kUp[6] = {float3(0, 1, 0), float3(0, 1, 0), float3(0, 0, -1), float3(0, 0, 1), float3(0, 1, 0), float3(0, 1, 0)};

groupshared float3 g_sum[64][6];

[numthreads(64, 1, 1)]
void CSMain(uint tid : SV_GroupIndex, uint3 group : SV_GroupID)
{
    ByteAddressBuffer ring = mkBuffer(pc.ring);
    uint4 entryA = ring.Load4(pc.table + group.x * 64);
    uint4 entryB = ring.Load4(pc.table + group.x * 64 + 16);
    uint4 entryC = ring.Load4(pc.table + group.x * 64 + 32);
    uint3 entryD = ring.Load3(pc.table + group.x * 64 + 48);
    uint probe = entryA.x;
    uint faces[6] = {entryA.y, entryA.z, entryA.w, entryB.x, entryB.y, entryB.z};
    float3 acc[6];
    [unroll] for (uint a = 0; a < 6; ++a)
        acc[a] = 0.0;
    uint n = pc.size;
    uint perFace = n * n;
    float texel = 2.0 / float(n);
    [loop]
    for (uint t = tid; t < perFace * 6; t += 64)
    {
        uint f = t / perFace;
        uint r = t - f * perFace;
        uint2 p = uint2(r % n, r / n);
        float2 uv = (float2(p) + 0.5) / float(n) * 2.0 - 1.0; // x right, y down in the image
        float3 forward = kForward[f], up = kUp[f];
        float3 right = cross(up, forward);
        float3 dir = forward + uv.x * right - uv.y * up;
        float len2 = dot(dir, dir);
        float3 d = dir * rsqrt(len2);
        float solid = texel * texel / (len2 * sqrt(len2)); // texel area over (1 + x^2 + y^2)^1.5
        float3 L = mkLoad2D(faces[f], int2(p), 0).rgb;
        L = all(abs(L) <= 65504.0) ? min(L, 32.0) : 0.0; // a NaN or infinity fails the comparison (Tint refuses isnan)
        [unroll] for (uint a = 0; a < 6; ++a)
            acc[a] += L * (max(dot(d, kForward[a]), 0.0) * solid * 0.3183099);
    }
    [unroll] for (uint a = 0; a < 6; ++a)
        g_sum[tid][a] = acc[a];
    // The distances: per face 8 x 8 tiles, this thread takes tile tid of each face
    uint distances[6] = {entryB.w, entryC.x, entryC.y, entryC.z, entryC.w, entryD.x};
    uint base = 256u * 96u + probe * 3072u + tid * 8u; // 256 probes (Renderer.cpp kGiDimX * kGiDimY * kGiDimZ)
    uint block = n / 8u;
    bool seen = asfloat(mkRwLoad(pc.outBuffer, probe * 96 + 12)) == pc.stamp;
    [loop] for (uint face = 0; face < 6; ++face)
    {
        float2 moments = 0.0;
        [loop] for (uint i = 0; i < block * block; ++i)
        {
            uint2 p = uint2(tid % 8u, tid / 8u) * block + uint2(i % block, i / block);
            float d = min(mkLoad2D(distances[face], int2(p), 0).r, pc.maxDistance);
            moments += float2(d, d * d);
        }
        moments /= float(block * block);
        uint offset = base + face * 512u;
        if (seen)
        {
            float2 previous = float2(asfloat(mkRwLoad(pc.outBuffer, offset)), asfloat(mkRwLoad(pc.outBuffer, offset + 4)));
            moments = lerp(previous, moments, pc.blend);
        }
        mkRwStore(pc.outBuffer, offset, asuint(moments.x));
        mkRwStore(pc.outBuffer, offset + 4, asuint(moments.y));
    }
    GroupMemoryBarrierWithGroupSync(); // the +X value below (and `seen` above) is written only after every thread has read it
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (tid < s)
        {
            [unroll] for (uint a = 0; a < 6; ++a)
                g_sum[tid][a] += g_sum[tid + s][a];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (tid < 6)
    {
        uint offset = probe * 96 + tid * 16;
        float3 value = g_sum[0][tid];
        float old = asfloat(mkRwLoad(pc.outBuffer, offset + 12));
        if (old == pc.stamp)
        {
            float3 previous = float3(asfloat(mkRwLoad(pc.outBuffer, offset)), asfloat(mkRwLoad(pc.outBuffer, offset + 4)), asfloat(mkRwLoad(pc.outBuffer, offset + 8)));
            value = lerp(previous, value, pc.blend);
        }
        mkRwStore(pc.outBuffer, offset, asuint(value.x));
        mkRwStore(pc.outBuffer, offset + 4, asuint(value.y));
        mkRwStore(pc.outBuffer, offset + 8, asuint(value.z));
        mkRwStore(pc.outBuffer, offset + 12, asuint(pc.stamp));
    }
}
