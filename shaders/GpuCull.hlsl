// GPU culling of static instances (Renderer::setGpuCulling): tests each instance's bounding sphere against the frustum planes and writes
// the visible ones, in their input order, into a compacted list with one indirect draw argument per mesh. Four passes, a uavBarrier between
// them (the input order is kept, so the picture is the CPU path's, with no dependence on how the GPU schedules threads):
//   0 visibility flag per instance   1 visible count per block of 64   2 block starts (serial, one thread per mesh) and draw arguments
//   3 copy each visible instance (and its light / probe picks) to block start + visible ones before it in the block
//
// With occlusion culling the four passes run twice in a frame. The first round, before anything is drawn, keeps the instances that were
// visible last frame (a flag per instance in the history buffer). What they and the other solid things drew is the depth CSPyramid reduces:
// each level holds the farthest depth of 2x2 texels of the one before. The second round tests every instance in the view against that,
// writes the flags for the next frame and keeps the visible ones the first round left out. A wrong or missing flag (new instances, a
// changed order, a camera cut) only moves an instance from one round to the other, so nothing pops
#include "Compute.hlsli"

struct CullPush
{
    uint ring;      // upload ring buffer index
    uint mesh;      // ring offset of this mesh's record (below); CSPyramid: the level to write (1 = half size)
    uint view;      // ring offset of the view (below)
    uint outBuffer; // g_rwBuffers index of the output buffer; CSPyramid: g_textures index of the depth
    uint pass;      // 0..3, + kSecondRound, + kOcclusion
    uint history;   // g_rwBuffers index of the visibility flags of last frame (kOcclusion)
    uint pyramid;   // g_rwBuffers index of the depth pyramid (kSecondRound and CSPyramid)
};
static const uint kSecondRound = 256, kOcclusion = 512;
[[vk::push_constant]] ConstantBuffer<CullPush> pc : register(b0);

// The view: uint plane count, pyramid levels, target width, height; 6 x float4 planes (positive inside); 4 x float4 viewProj rows;
// float4 viewport in target pixels; 16 x uint byte offsets of the pyramid's levels
static const uint kViewPlanes = 16, kViewMatrix = 112, kViewRect = 176, kViewLevels = 192;

struct Mesh // 96 bytes (Renderer.cpp GpuCullRecord)
{
    float4 bounds;     // local sphere: center, radius
    float margin;      // added after scaling
    uint count;        // instances
    uint instances;    // ring offset of the input instances (64 bytes each)
    uint picks;        // ring offset of the input picks (12 bytes each), ~0 = none
    uint args;         // byte offsets in the output buffer: draw arguments, flags, block counts, instances, picks
    uint flags;
    uint blocks;
    uint outInstances;
    uint outPicks;
    uint indexCount;
    uint inside;     // output byte offset of the count of instances in the frustum, ~0 = not wanted
    uint history;    // byte offset of this mesh's flags in the history buffer
    float3 boxCenter; // local box around every vertex
    uint firstFlags; // second round: the first round's flags
    float3 boxExtent;
    float hiddenMargin; // around the box, meters: wind, outlines
};

Mesh loadMesh()
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint4 a = b.Load4(pc.mesh), c = b.Load4(pc.mesh + 16), d = b.Load4(pc.mesh + 32), e = b.Load4(pc.mesh + 48);
    Mesh m;
    m.bounds = asfloat(a);
    m.margin = asfloat(c.x), m.count = c.y, m.instances = c.z, m.picks = c.w;
    m.args = d.x, m.flags = d.y, m.blocks = d.z, m.outInstances = d.w;
    m.outPicks = e.x, m.indexCount = e.y, m.inside = e.z, m.history = e.w;
    uint4 f = b.Load4(pc.mesh + 64);
    m.boxCenter = asfloat(f.xyz), m.firstFlags = f.w;
    float4 g = loadFloat4(b, pc.mesh + 80);
    m.boxExtent = g.xyz, m.hiddenMargin = g.w;
    return m;
}

float3 rotateByQuat(float4 q, float3 v)
{
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// Same test as the CPU's (include/mkrender/DrawList.h cullInstances, Culling.h Frustum::sphereVisible)
bool visible(Mesh m, uint i)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = m.instances + i * 64;
    float3 position = loadFloat3(b, o);
    float4 rotation = loadFloat4(b, o + 16);
    float3 scale = loadFloat3(b, o + 32);
    float3 center = position + rotateByQuat(rotation, m.bounds.xyz * scale);
    float3 a = abs(scale);
    float radius = m.bounds.w * max(a.x, max(a.y, a.z)) + m.margin;
    uint planes = b.Load(pc.view);
    for (uint p = 0; p < planes; ++p)
    {
        float4 plane = loadFloat4(b, pc.view + kViewPlanes + p * 16);
        if (dot(plane.xyz, center) + plane.w < -radius)
            return false;
    }
    return true;
}

uint2 levelSize(uint2 size, uint level) { return (size + (1u << level) - 1) >> level; }

// Whether everything the instance's box covers on screen is nearer than the box. Reversed-Z: nearer = larger. False when unsure
bool hidden(Mesh m, uint i)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = m.instances + i * 64;
    float3 position = loadFloat3(b, o);
    float4 rotation = loadFloat4(b, o + 16);
    float3 scale = loadFloat3(b, o + 32);
    float3 center = m.boxCenter * scale, extent = m.boxExtent * abs(scale) + m.hiddenMargin;
    uint4 head = b.Load4(pc.view);
    float4 r0 = loadFloat4(b, pc.view + kViewMatrix), r1 = loadFloat4(b, pc.view + kViewMatrix + 16);
    float4 r2 = loadFloat4(b, pc.view + kViewMatrix + 32), r3 = loadFloat4(b, pc.view + kViewMatrix + 48);
    float4 rect = loadFloat4(b, pc.view + kViewRect);
    float2 lo = 1e9, hi = -1e9;
    float nearest = 0.0;
    for (uint c = 0; c < 8; ++c)
    {
        float3 corner = center + extent * float3(c & 1 ? 1.0 : -1.0, c & 2 ? 1.0 : -1.0, c & 4 ? 1.0 : -1.0);
        float3 p = position + rotateByQuat(rotation, corner);
        float4 clip = p.x * r0 + p.y * r1 + p.z * r2 + r3;
        if (clip.w <= 1e-4 || clip.z >= clip.w) // reaches the near plane
            return false;
        float3 ndc = clip.xyz / clip.w;
        float2 px = rect.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * rect.zw;
        lo = min(lo, px), hi = max(hi, px);
        nearest = max(nearest, ndc.z);
    }
    lo = max(lo - 1.5, rect.xy), hi = min(hi + 1.5, rect.xy + rect.zw - 1.0); // a pixel around it: rounding and the TAA jitter
    if (any(lo > hi))
        return false;
    uint2 a = uint2(lo), z = min(uint2(hi), head.zw - 1);
    uint level = 1;
    while (level < head.y && any((z >> level) - (a >> level) > 1))
        ++level;
    a >>= level, z >>= level;
    if (any(z - a > 1))
        return false;
    uint base = b.Load(pc.view + kViewLevels + level * 4), width = levelSize(head.zw, level).x;
    float farthest = min(min(asfloat(mkRwLoad(pc.pyramid, base + (a.y * width + a.x) * 4)), asfloat(mkRwLoad(pc.pyramid, base + (a.y * width + z.x) * 4))),
                         min(asfloat(mkRwLoad(pc.pyramid, base + (z.y * width + a.x) * 4)), asfloat(mkRwLoad(pc.pyramid, base + (z.y * width + z.x) * 4))));
    return nearest * 1.0005 < farthest; // a little slack, so a flat thing doesn't hide itself
}

// One level of the depth pyramid from the one before (level 1: from the depth texture)
[numthreads(8, 8, 1)]
void CSPyramid(uint3 id : SV_DispatchThreadID)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint2 size = b.Load2(pc.view + 8), to = levelSize(size, pc.mesh), from = levelSize(size, pc.mesh - 1);
    if (any(id.xy >= to))
        return;
    uint source = pc.mesh > 1 ? b.Load(pc.view + kViewLevels + pc.mesh * 4 - 4) : 0;
    float farthest = 1.0;
    for (uint i = 0; i < 4; ++i)
    {
        uint2 t = min(id.xy * 2 + uint2(i & 1, i >> 1), from - 1);
        farthest = min(farthest, pc.mesh > 1 ? asfloat(mkRwLoad(pc.pyramid, source + (t.y * from.x + t.x) * 4)) : mkLoad2D(pc.outBuffer, int2(t), 0).r);
    }
    mkRwStore(pc.pyramid, b.Load(pc.view + kViewLevels + pc.mesh * 4) + (id.y * to.x + id.x) * 4, asuint(farthest));
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    Mesh m = loadMesh();
    uint blockCount = (m.count + 63) / 64;
    uint pass = pc.pass & 255;
    if (pass == 0) // flag: bit 0 = in this round's list, bit 1 = inside the frustum
    {
        if (id.x >= m.count)
            return;
        uint flag = 0;
        if (pc.pass & kSecondRound)
        {
            uint first = mkRwLoad(pc.outBuffer, m.firstFlags + id.x * 4);
            bool seen = (first & 2) != 0 && !hidden(m, id.x);
            mkRwStore(pc.history, m.history + id.x * 4, seen ? 1 : 0);
            flag = seen && (first & 1) == 0 ? 3 : 0;
        }
        else if (visible(m, id.x))
        {
            flag = 3;
            if ((pc.pass & kOcclusion) && mkRwLoad(pc.history, m.history + id.x * 4) == 0)
                flag = 2;
        }
        mkRwStore(pc.outBuffer, m.flags + id.x * 4, flag);
    }
    else if (pass == 1) // one thread per block
    {
        if (id.x >= blockCount)
            return;
        uint n = 0;
        for (uint i = id.x * 64; i < min(id.x * 64 + 64, m.count); ++i)
        {
            uint flag = mkRwLoad(pc.outBuffer, m.flags + i * 4);
            n += (flag & 1) + ((flag & 2) << 15); // low half: listed, high half: inside
        }
        mkRwStore(pc.outBuffer, m.blocks + id.x * 4, n);
    }
    else if (pass == 2)
    {
        if (id.x != 0)
            return;
        uint total = 0, inside = 0;
        for (uint k = 0; k < blockCount; ++k)
        {
            uint n = mkRwLoad(pc.outBuffer, m.blocks + k * 4);
            mkRwStore(pc.outBuffer, m.blocks + k * 4, total);
            total += n & 0xFFFF, inside += n >> 16;
        }
        mkRwStore(pc.outBuffer, m.args, m.indexCount);
        mkRwStore(pc.outBuffer, m.args + 4, total); // instance count
        mkRwStore(pc.outBuffer, m.args + 8, 0);     // first index, vertex offset, first instance
        mkRwStore(pc.outBuffer, m.args + 12, 0);
        mkRwStore(pc.outBuffer, m.args + 16, 0);
        if (m.inside != 0xFFFFFFFFu)
            mkRwStore(pc.outBuffer, m.inside, inside);
    }
    else if (id.x < m.count && (mkRwLoad(pc.outBuffer, m.flags + id.x * 4) & 1) != 0)
    {
        uint to = mkRwLoad(pc.outBuffer, m.blocks + id.x / 64 * 4);
        for (uint i = id.x / 64 * 64; i < id.x; ++i)
            to += mkRwLoad(pc.outBuffer, m.flags + i * 4) & 1;
        ByteAddressBuffer b = mkBuffer(pc.ring);
        for (uint w = 0; w < 16; ++w)
            mkRwStore(pc.outBuffer, m.outInstances + to * 64 + w * 4, b.Load(m.instances + id.x * 64 + w * 4));
        if (m.picks != 0xFFFFFFFFu)
            for (uint w = 0; w < 3; ++w)
                mkRwStore(pc.outBuffer, m.outPicks + to * 12 + w * 4, b.Load(m.picks + id.x * 12 + w * 4));
    }
}
