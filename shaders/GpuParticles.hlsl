// GPU particles (Renderer::drawGpuParticles): one emitter's state buffer steps by dt in place. Particles are born into the slots after the last ones, round
// and round, so nothing is compacted or counted: the capacity has to hold as many as live at once. Looks like mkfx's CPU step (mkfx/Sim.cpp)
// without being the same bits: view only.
// Collision with the scene: the depth buffer after the opaque 3D. Only what the camera sees is hit, so a particle behind a wall flies on.

#include "Compute.hlsli"
#include "GpuParticles.hlsli"

struct GpuPush // Renderer.cpp GpuPush
{
    uint ring;
    uint frameOffset;  // FrameConstants (Forward.hlsl)
    uint emitter;      // GpuParticles in the ring
    uint state;        // g_rwBuffers index
    uint depthTexture; // 0 = no collision with the scene
    uint3 pad;
    float4 viewport;   // of the scene in the depth texture: x y width height
};
[[vk::push_constant]] ConstantBuffer<GpuPush> pc : register(b0);

float3 randomInBall(inout uint s)
{
    float z = gpuRandom(s) * 2.0 - 1.0, a = gpuRandom(s) * 6.2831853, r = pow(gpuRandom(s), 1.0 / 3.0);
    float k = sqrt(max(1.0 - z * z, 0.0));
    return float3(k * cos(a), k * sin(a), z) * r;
}

float lattice(int3 p, uint what)
{
    uint h = asuint(p.x) * 0x8DA6B343u ^ asuint(p.y) * 0xD8163841u ^ asuint(p.z) * 0xCB1AB31Fu;
    return gpuMix(h, what) * 2.0 - 1.0;
}
float3 noise3(float3 p) // three value noises
{
    float3 cell = floor(p), t = p - cell;
    t = t * t * (3.0 - 2.0 * t);
    int3 i = int3(cell);
    float3 sum = 0.0;
    [unroll] for (uint k = 0; k < 8; ++k)
    {
        int3 c = int3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        float3 w = lerp(1.0 - t, t, float3(c));
        sum += w.x * w.y * w.z * float3(lattice(i + c, 1u), lattice(i + c, 2u), lattice(i + c, 3u));
    }
    return sum;
}
float3 curl(float3 p)
{
    const float e = 0.1;
    float3 dx = noise3(p + float3(e, 0, 0)) - noise3(p - float3(e, 0, 0));
    float3 dy = noise3(p + float3(0, e, 0)) - noise3(p - float3(0, e, 0));
    float3 dz = noise3(p + float3(0, 0, e)) - noise3(p - float3(0, 0, e));
    return float3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x) / (2.0 * e);
}

float linearDepth(float4 params, float z) { return params.w > 0.5 ? params.y / (z - params.x) : -z * params.z; } // Particle.hlsl

float3 worldAt(float4x4 inverse, int2 texel, float z)
{
    float2 uv = (float2(texel) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 p = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0), inverse);
    return p.xyz / p.w;
}

// The point lights at a place, from all sides alike and without shadows: a puff has no one side that faces them. Here and not in the vertex
// shader, where a loop over the light table doesn't link on Adreno 6xx. The same sum as Renderer.cpp lookLight
float3 lightsAt(ByteAddressBuffer b, uint2 table, float3 p) // ring offset, count
{
    float3 sum = 0.0;
    uint count = min(table.y, 64u);
    [loop] for (uint i = 0; i < count; ++i)
    {
        uint o = table.x + i * 64;
        float4 at = loadFloat4(b, o);
        float3 way = at.xyz - p;
        float d2 = dot(way, way);
        float window = saturate(1.0 - (d2 * d2) / (at.w * at.w * at.w * at.w));
        float fall = window * window / (d2 + 1.0);
        uint cone = b.Load(o + 44);
        if (cone != 0u)
        {
            float cosOuter = float(cone & 0xFFFFu) / 65535.0, cosInner = float(cone >> 16) / 65535.0;
            float s = saturate((dot(-way * rsqrt(max(d2, 1e-8)), loadFloat3(b, o + 32)) - cosOuter) / max(cosInner - cosOuter, 1e-3));
            fall *= s * s;
        }
        sum += loadFloat3(b, o + 16) * fall;
    }
    return sum * 0.5;
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint e = pc.emitter;
    uint4 counts = b.Load4(e + 224); // capacity, first birth, births, random seed
    if (id.x >= counts.x)
        return;
    uint flags = b.Load(e + 216);
    uint o = id.x * kGpuState;
    float4 originDt = loadFloat4(b, e);
    float dt = originDt.w;
    float4 q = loadFloat4(b, e + 16);
    float3 position, velocity;
    float age, lifetime;
    uint random;
    float rotation;

    uint order = (id.x + counts.x - counts.y % counts.x) % counts.x; // 0 = the first one born in this step
    float step = dt;
    if (order < counts.z)
    {
        random = gpuHash(counts.w ^ gpuHash(counts.y + order));
        uint s = random;
        float along = (float(order) + gpuRandom(s)) / float(counts.z);
        float4 inherit = loadFloat4(b, e + 32), shape = loadFloat4(b, e + 48), size = loadFloat4(b, e + 64), dir = loadFloat4(b, e + 80);
        float4 u = loadFloat4(b, e + 96), v = loadFloat4(b, e + 112);
        float radius = shape.y, spread = saturate(shape.z);
        float3 start = randomInBall(s) * radius, main = dir.xyz;
        uint kind = (uint)shape.x;
        if (kind == 1u || kind == 3u) // cone, ring
        {
            float a = gpuRandom(s) * 6.2831853, r = kind == 3u ? 1.0 : sqrt(gpuRandom(s));
            float3 outward = (u.xyz * cos(a) + v.xyz * sin(a)) * r;
            start = outward * radius;
            if (kind == 1u) main = dir.xyz + outward * (spread * 1.7);
        }
        else if (kind == 2u) start = (float3(gpuRandom(s), gpuRandom(s), gpuRandom(s)) - 0.5) * size.xyz;
        else if (kind == 4u) start = size.xyz * (gpuRandom(s) - 0.5);
        float3 any = randomInBall(s);
        any = normalize(any + 1e-6);
        float3 way = kind == 1u ? main : lerp(main, any, spread);
        way = dot(way, way) > 1e-8 ? normalize(way) : any;
        velocity = way * (shape.w * (1.0 - saturate(size.w) * gpuRandom(s)));
        lifetime = max(dir.w * (1.0 - saturate(u.w) * gpuRandom(s)), 0.01);
        rotation = gpuRandom(s) * 6.2831853;
        if (flags & kGpuUpright) rotation = 0.0;
        if (flags & kGpuLocal) position = start;
        else
        {
            position = lerp(loadFloat3(b, e + 240), originDt.xyz, along) + gpuRotate(q, start);
            velocity = gpuRotate(q, velocity) + inherit.xyz;
        }
        age = 0.0;
        step = dt * (1.0 - along); // born on the way through the step
    }
    else
    {
        if (flags & kGpuReset)
        {
            mkRwStore(pc.state, o + 28, 0u); // lifetime 0: empty
            mkRwStore(pc.state, o + 12, 0u);
            return;
        }
        age = asfloat(mkRwLoad(pc.state, o + 12));
        lifetime = asfloat(mkRwLoad(pc.state, o + 28));
        if (age >= lifetime)
            return;
        position = asfloat(uint3(mkRwLoad(pc.state, o), mkRwLoad(pc.state, o + 4), mkRwLoad(pc.state, o + 8)));
        velocity = asfloat(uint3(mkRwLoad(pc.state, o + 16), mkRwLoad(pc.state, o + 20), mkRwLoad(pc.state, o + 24)));
        random = mkRwLoad(pc.state, o + 32);
        rotation = asfloat(mkRwLoad(pc.state, o + 36));
    }

    float life = saturate(age / lifetime);
    float4 first = gpuCurve(b, e, 0u, life), second = gpuCurve(b, e, 1u, life);
    float gravity = lerp(first.z, first.w, gpuMix(random, 2u)), drag = lerp(second.x, second.y, gpuMix(random, 3u)), spin = lerp(second.z, second.w, gpuMix(random, 4u));
    float4 wind = loadFloat4(b, e + 128), pull = loadFloat4(b, e + 144), swirl = loadFloat4(b, e + 160), hit = loadFloat4(b, e + 176);
    bool local = (flags & kGpuLocal) != 0;
    float4 back = float4(-q.xyz, q.w);
    float3 center = local ? 0.0 : originDt.xyz;
    float3 force = float3(0.0, -gravity, 0.0);
    if (local)
    {
        force = gpuRotate(back, force); // down and the wind are the world's
        wind.xyz = gpuRotate(back, wind.xyz);
    }
    if (swirl.x != 0.0)
    {
        float3 axis = loadFloat3(b, e + 80);
        if (!local) axis = gpuRotate(q, axis);
        float3 across = cross(axis, position - center);
        float len = length(across);
        if (len > 1e-5) force += across * (swirl.x / len);
    }
    if (pull.w != 0.0)
    {
        float3 way = pull.xyz - position;
        float len = length(way);
        if (len > 1e-3) force += way * (pull.w / max(len, 0.1)); // softer close by
    }
    if (swirl.y != 0.0) force += curl(position / max(swirl.z, 0.01) + float3(0.0, wind.w * swirl.w, 0.0)) * swirl.y;
    velocity += force * step;
    velocity = wind.xyz + (velocity - wind.xyz) * max(1.0 - drag * step, 0.0);
    float3 from = position;
    position += velocity * step;
    rotation += spin * 6.2831853 * step * ((random & 1u) ? 1.0 : -1.0);
    age += step;

    // What it hits: the floor, or the scene as far as the camera sees it
    float3 normal = 0.0;
    if (local && (flags & (kGpuFloor | kGpuDepth)))
    {
        from = originDt.xyz + gpuRotate(q, from);
        position = originDt.xyz + gpuRotate(q, position);
        velocity = gpuRotate(q, velocity);
    }
    if ((flags & kGpuFloor) && position.y < hit.w && from.y >= hit.w - 1e-3)
    {
        normal = float3(0.0, 1.0, 0.0);
        position.y = hit.w;
    }
    else if ((flags & kGpuDepth) && pc.depthTexture != 0u)
    {
        uint f = pc.frameOffset;
        float4x4 viewProj = float4x4(loadFloat4(b, f), loadFloat4(b, f + 16), loadFloat4(b, f + 32), loadFloat4(b, f + 48));
        float4 clip = mul(float4(position, 1.0), viewProj);
        if (clip.w > 0.01)
        {
            float2 uv = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
            int2 texel = int2(pc.viewport.xy + uv * pc.viewport.zw);
            if (all(uv > 0.0) && all(uv < 1.0))
            {
                float4 params = loadFloat4(b, f + 672);
                float z = mkLoad2D(pc.depthTexture, texel, 0).r;
                float behind = linearDepth(params, clip.z / clip.w) - linearDepth(params, z);
                float thick = max(length(velocity) * step * 2.0, 0.25); // deeper behind the surface: it is behind the object, not in it
                if (z > 0.0 && behind > 0.0 && behind < thick)
                {
                    float4x4 inverse = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272));
                    int2 dx = int2(texel.x + 1 < int(pc.viewport.x + pc.viewport.z) ? 1 : -1, 0), dy = int2(0, texel.y + 1 < int(pc.viewport.y + pc.viewport.w) ? 1 : -1);
                    float3 at = worldAt(inverse, texel, z);
                    float3 side = worldAt(inverse, texel + dx, mkLoad2D(pc.depthTexture, texel + dx, 0).r) - at;
                    float3 down = worldAt(inverse, texel + dy, mkLoad2D(pc.depthTexture, texel + dy, 0).r) - at;
                    float3 n = cross(side, down);
                    float len = length(n);
                    if (len > 1e-12)
                    {
                        n /= len;
                        if (dot(n, loadFloat3(b, f + 64) - at) < 0.0) n = -n;
                        if (dot(velocity, n) < 0.0)
                        {
                            normal = n;
                            position = at + n * 0.002;
                        }
                    }
                }
            }
        }
    }
    if (dot(normal, normal) > 0.0)
    {
        float into = dot(velocity, normal);
        float3 slide = velocity - normal * into;
        velocity = slide * (1.0 - saturate(hit.y)) - normal * (abs(into) < 0.15 ? 0.0 : into * saturate(hit.x));
        age += lifetime * saturate(hit.z);
    }
    if (local && (flags & (kGpuFloor | kGpuDepth)))
    {
        position = gpuRotate(back, position - originDt.xyz);
        velocity = gpuRotate(back, velocity);
    }

    mkRwStore(pc.state, o, asuint(position.x));
    mkRwStore(pc.state, o + 4, asuint(position.y));
    mkRwStore(pc.state, o + 8, asuint(position.z));
    mkRwStore(pc.state, o + 12, asuint(age));
    mkRwStore(pc.state, o + 16, asuint(velocity.x));
    mkRwStore(pc.state, o + 20, asuint(velocity.y));
    mkRwStore(pc.state, o + 24, asuint(velocity.z));
    mkRwStore(pc.state, o + 28, asuint(lifetime));
    mkRwStore(pc.state, o + 32, random);
    mkRwStore(pc.state, o + 36, asuint(rotation));
    if (b.Load(e + 208) & 4u) // kLookLit
    {
        float3 light = min(lightsAt(b, b.Load2(pc.frameOffset + 480), local ? originDt.xyz + gpuRotate(q, position) : position), 65000.0);
        mkRwStore(pc.state, o + 40, f32tof16(light.x) | f32tof16(light.y) << 16);
        mkRwStore(pc.state, o + 44, f32tof16(light.z));
    }
}
