// GPU culling of static instances (Renderer::setGpuCulling): tests each instance's bounding sphere against the frustum planes and writes
// the visible ones, in their input order, into a compacted list with one indirect draw argument per mesh. Four passes, a uavBarrier between
// them (the input order is kept, so the picture is the CPU path's, with no dependence on how the GPU schedules threads):
//   0 visibility flag per instance   1 visible count per block of 64   2 block starts (serial, one thread per mesh) and draw arguments
//   3 copy each visible instance (and its light / probe picks) to block start + visible ones before it in the block
#include "Compute.hlsli"

struct CullPush
{
    uint ring;      // upload ring buffer index
    uint mesh;      // ring offset of this mesh's record (below)
    uint planes;    // ring offset of the frustum: uint count, 3 spare, then 6 x float4 (positive inside)
    uint outBuffer; // g_rwBuffers index of the output buffer
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<CullPush> pc : register(b0);

struct Mesh // 64 bytes (Renderer.cpp GpuCullRecord)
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
    uint pad0, pad1;
};

Mesh loadMesh()
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint4 a = b.Load4(pc.mesh), c = b.Load4(pc.mesh + 16), d = b.Load4(pc.mesh + 32), e = b.Load4(pc.mesh + 48);
    Mesh m;
    m.bounds = asfloat(a);
    m.margin = asfloat(c.x), m.count = c.y, m.instances = c.z, m.picks = c.w;
    m.args = d.x, m.flags = d.y, m.blocks = d.z, m.outInstances = d.w;
    m.outPicks = e.x, m.indexCount = e.y, m.pad0 = 0, m.pad1 = 0;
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
    uint planes = b.Load(pc.planes);
    for (uint p = 0; p < planes; ++p)
    {
        float4 plane = loadFloat4(b, pc.planes + 16 + p * 16);
        if (dot(plane.xyz, center) + plane.w < -radius)
            return false;
    }
    return true;
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    Mesh m = loadMesh();
    uint blockCount = (m.count + 63) / 64;
    if (pc.pass == 0)
    {
        if (id.x < m.count)
            mkRwStore(pc.outBuffer, m.flags + id.x * 4, visible(m, id.x) ? 1 : 0);
    }
    else if (pc.pass == 1) // one thread per block
    {
        if (id.x >= blockCount)
            return;
        uint n = 0;
        for (uint i = id.x * 64; i < min(id.x * 64 + 64, m.count); ++i)
            n += mkRwLoad(pc.outBuffer, m.flags + i * 4);
        mkRwStore(pc.outBuffer, m.blocks + id.x * 4, n);
    }
    else if (pc.pass == 2)
    {
        if (id.x != 0)
            return;
        uint total = 0;
        for (uint k = 0; k < blockCount; ++k)
        {
            uint n = mkRwLoad(pc.outBuffer, m.blocks + k * 4);
            mkRwStore(pc.outBuffer, m.blocks + k * 4, total);
            total += n;
        }
        mkRwStore(pc.outBuffer, m.args, m.indexCount);
        mkRwStore(pc.outBuffer, m.args + 4, total); // instance count
        mkRwStore(pc.outBuffer, m.args + 8, 0);     // first index, vertex offset, first instance
        mkRwStore(pc.outBuffer, m.args + 12, 0);
        mkRwStore(pc.outBuffer, m.args + 16, 0);
    }
    else if (id.x < m.count && mkRwLoad(pc.outBuffer, m.flags + id.x * 4) != 0)
    {
        uint to = mkRwLoad(pc.outBuffer, m.blocks + id.x / 64 * 4);
        for (uint i = id.x / 64 * 64; i < id.x; ++i)
            to += mkRwLoad(pc.outBuffer, m.flags + i * 4);
        ByteAddressBuffer b = mkBuffer(pc.ring);
        for (uint w = 0; w < 16; ++w)
            mkRwStore(pc.outBuffer, m.outInstances + to * 64 + w * 4, b.Load(m.instances + id.x * 64 + w * 4));
        if (m.picks != 0xFFFFFFFFu)
            for (uint w = 0; w < 3; ++w)
                mkRwStore(pc.outBuffer, m.outPicks + to * 12 + w * 4, b.Load(m.picks + id.x * 12 + w * 4));
    }
}
