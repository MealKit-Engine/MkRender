// Forward+ light culling (notes/archive/FORWARD_PLUS_DESIGN_2026-12-17.md): one thread per cluster of the camera frustum (screen tile × depth slice)
// writes the point lights that touch it. The grid math repeats include/mkrender/LightCluster.h (the CPU reference; tests/ComputeTest.cpp compares the two).
// Output (g_rwBuffers[outBuffer]): per cluster 1 + maxPerCluster uints: the count of lights that touch it (not capped), then the first maxPerCluster indices.
#include "Compute.hlsli"

struct CullPush
{
    uint ring;          // upload ring buffer index (frame constants and the light table are in it)
    uint frameOffset;   // ring offset of the frame constants
    uint lightOffset;   // ring offset of the light table (48-byte entries, see Forward.hlsl shadeLight; only position and range are read here)
    uint lightCount;
    uint outBuffer;     // g_rwBuffers index of the cluster lists
    uint tilesX;
    uint tilesY;
    uint slices;
    uint tilePx;
    uint maxPerCluster;
    uint width;         // scene target size in pixels
    uint height;
    float zNear;
    float zFar;
    uint pad0;
    uint pad1;
};
[[vk::push_constant]] ConstantBuffer<CullPush> pc : register(b0);

// Frame constants byte offsets (FrameConstants in Renderer.cpp / Forward.hlsl)
static const uint kCameraPos = 64;
static const uint kInvViewProj = 224;
static const uint kForward = 624; // shadowForward: camera forward direction

float sliceEdge(uint s)
{
    if (s == 0)
        return 0.0;
    if (s >= pc.slices)
        return 1e30;
    return pc.zNear * pow(pc.zFar / pc.zNear, (float)s / (float)pc.slices);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.tilesX || id.y >= pc.tilesY || id.z >= pc.slices)
        return;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float3 camPos = loadFloat3(b, pc.frameOffset + kCameraPos);
    float3 forward = loadFloat3(b, pc.frameOffset + kForward);
    float4x4 inv = float4x4(loadFloat4(b, pc.frameOffset + kInvViewProj), loadFloat4(b, pc.frameOffset + kInvViewProj + 16),
                            loadFloat4(b, pc.frameOffset + kInvViewProj + 32), loadFloat4(b, pc.frameOffset + kInvViewProj + 48));

    float2 p0 = float2(id.xy * pc.tilePx);
    float2 p1 = float2(min((id.xy + 1) * pc.tilePx, uint2(pc.width, pc.height)));
    float2 size = float2(pc.width, pc.height);
    float2 nx = float2(p0.x, p1.x) / size.x * 2.0 - 1.0;
    float2 ny = 1.0 - float2(p0.y, p1.y) / size.y * 2.0;
    float d0 = sliceEdge(id.z);
    float d1 = min(sliceEdge(id.z + 1), 1e5);

    float3 boxMin = 1e30;
    float3 boxMax = -1e30;
    [unroll] for (uint c = 0; c < 4; ++c)
    {
        float4 w = mul(float4(nx[c & 1], ny[c >> 1], 1.0, 1.0), inv);
        float3 dir = normalize(w.xyz / w.w - camPos);
        float along = max(dot(dir, forward), 1e-4);
        float3 a = camPos + dir * (d0 / along);
        float3 e = camPos + dir * (d1 / along);
        boxMin = min(boxMin, min(a, e));
        boxMax = max(boxMax, max(a, e));
    }
    // Same margin as clusterBounds in LightCluster.h: the open ended last slice must not grow by 0.2% of 1e5 m
    float grow = min(d1, max(2.0 * d0, 0.2)) * 0.002;
    boxMin -= grow;
    boxMax += grow;

    uint cluster = (id.z * pc.tilesY + id.y) * pc.tilesX + id.x;
    uint base = cluster * (1 + pc.maxPerCluster) * 4;
    uint n = 0;
    for (uint l = 0; l < pc.lightCount; ++l)
    {
        float4 pr = loadFloat4(b, pc.lightOffset + l * 48);
        float3 nearest = clamp(pr.xyz, boxMin, boxMax);
        float3 d = nearest - pr.xyz;
        if (dot(d, d) <= pr.w * pr.w)
        {
            if (n < pc.maxPerCluster)
                mkRwStore(pc.outBuffer, base + (1 + n) * 4, l);
            ++n;
        }
    }
    mkRwStore(pc.outBuffer, base, n);
}
