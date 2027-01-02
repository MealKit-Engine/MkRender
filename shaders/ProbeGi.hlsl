// Probe global illumination (Renderer::setProbeGi, setDynamicGi), the compute half. The renderer draws what a probe sees once (Forward.hlsl PSGiSurface: six 16 x 16 faces,
// +X -X +Y -Y +Z -Z, the same view basis as Renderer.cpp giFaces) and CSCapture keeps it: per texel the surface's color, normal, distance and own light. CSRelight then
// lights those surfaces again whenever the light changes, without drawing anything: sun (with a shadow map of its own), nearby lights, and the light of the probes around
// the surface (so light bounces on over the updates), and sums them into an ambient cube: for each axis the cosine weighted average of the light arriving around it,
// (1 / pi) * sum(L * max(dot(dir, axis), 0) * solid angle). Forward.hlsl giAmbient reads the cubes. One thread group per probe.
#define LIGHTING_MODEL 0
#include "Forward.hlsl"
#include "Compute.hlsli"

static const float3 kForward[6] = {float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1)};
static const float3 kUp[6] = {float3(0, 1, 0), float3(0, 1, 0), float3(0, 0, -1), float3(0, 0, 1), float3(0, 1, 0), float3(0, 1, 0)};
static const uint kFace = 16u;                     // texels across a face (Renderer.cpp kGiFaceSize)
static const uint kTexels = kFace * kFace * 6u;    // per probe
static const uint kSurfaceBytes = kTexels * 12u;   // per texel: color RGB8 | 1 << 24 a surface; normal 8 + 8 bits | distance as a half float << 16; own light RGB9E5
static const float kNear = 0.05, kFar = 200.0;     // of the face cameras

// pc (Forward.hlsl) here: instanceOffset = the table (64 bytes per group: probe, level, cell xyz, 1 = forget the old light, 2 spare, 8 lights as 16 bit indices, 4 spare),
// debugView = probe buffer, lightOffset = surface buffer (both g_rwBuffers),
// CSCapture: paletteOffset, highlight, surface = the normal, color and own light atlases (~0 = no own light), boxCenter.x = the depth atlas
// CSRelight: boxCenter.x = weight of the new light, paletteOffset = ring offset of the sun's shadow matrix, highlight = its map (~0 = none), surface = its size
struct Entry
{
    uint probe, level;
    int3 cell;
    uint4 lights;
    bool fresh;
};
Entry loadEntry(uint group)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.instanceOffset + group * 64u;
    uint4 x = b.Load4(o), y = b.Load4(o + 16u);
    Entry e;
    e.probe = x.x;
    e.level = x.y;
    e.cell = int3(int(x.z), int(x.w), int(y.x));
    e.fresh = y.y != 0u;
    e.lights = b.Load4(o + 32u);
    return e;
}

// Direction through a texel (not normalized: 1 along the face's axis), and the solid angle it covers
float3 texelRay(uint texel)
{
    uint f = texel / (kFace * kFace), r = texel % (kFace * kFace);
    float2 uv = (float2(r % kFace, r / kFace) + 0.5) / float(kFace) * 2.0 - 1.0; // x right, y down in the image
    return kForward[f] + uv.x * cross(kUp[f], kForward[f]) - uv.y * kUp[f];
}

float3 unpackOctahedral8(uint v)
{
    return decodeOctahedral(float2(v & 255u, (v >> 8) & 255u) / 255.0 * 2.0 - 1.0);
}

uint packRgb9e5(float3 c)
{
    c = clamp(c, 0.0, 65408.0);
    float top = max(c.x, max(c.y, c.z));
    if (top < 1e-5)
        return 0u;
    int e = max(-16, int(floor(log2(top)))) + 1 + 15;
    float scale = exp2(float(e - 15 - 9));
    if (uint(top / scale + 0.5) == 512u)
        scale *= 2.0, e += 1;
    uint3 m = uint3(c / scale + 0.5);
    return m.x | (m.y << 9) | (m.z << 18) | (uint(e) << 27);
}
float3 unpackRgb9e5(uint v)
{
    return float3(v & 511u, (v >> 9) & 511u, (v >> 18) & 511u) * exp2(float(v >> 27) - 24.0);
}

groupshared uint g_back;

#if MKRHI_WEBGPU // needs more textures at once than a browser binds: Renderer::probeGiSupported is false there
[numthreads(64, 1, 1)] void CSCapture(uint tid : SV_GroupIndex) {}
[numthreads(64, 1, 1)] void CSRelight(uint tid : SV_GroupIndex) {}
#else

[numthreads(64, 1, 1)]
void CSCapture(uint tid : SV_GroupIndex, uint3 group : SV_GroupID)
{
    FrameConstants frame = loadFrame();
    Entry e = loadEntry(group.x);
    if (tid == 0u)
        g_back = 0u;
    GroupMemoryBarrierWithGroupSync();
    uint surface = e.probe * kSurfaceBytes, cube = e.probe * kGiProbeBytes;
    uint back = 0u;
    [loop] for (uint f = 0; f < 6u; ++f) // this thread: tile tid (2 x 2 texels) of every face
    {
        float2 moments = 0.0;
        [loop] for (uint i = 0; i < 4u; ++i)
        {
            uint2 t = uint2(tid % 8u, tid / 8u) * 2u + uint2(i & 1u, i >> 1);
            int2 at = int2(f * kFace + t.x, group.x * kFace + t.y);
            uint texel = f * kFace * kFace + t.y * kFace + t.x;
            uint4 bits = uint4(round(mkLoad2D(uint(pc.boxCenter.x), at, 0) * 255.0));
            float z = asfloat((bits.x << 24) | (bits.y << 16) | (bits.z << 8) | bits.w); // Ssgi.hlsl packBits
            float distance = 60000.0;
            uint3 packed = 0u;
            if (z > 0.0)
            {
                float4 normal = mkLoad2D(pc.paletteOffset, at, 0);
                float3 color = mkLoad2D(pc.highlight, at, 0).rgb;
                distance = kNear * kFar / (z * (kFar - kNear) + kNear) * length(texelRay(texel));
                uint2 n = uint2(saturate(normal.xy) * 255.0 + 0.5);
                uint3 c = uint3(saturate(color) * 255.0 + 0.5);
                packed.x = c.x | (c.y << 8) | (c.z << 16) | (1u << 24);
                packed.y = n.x | (n.y << 8) | (f32tof16(distance) << 16);
                packed.z = pc.surface != 0xFFFFFFFFu ? packRgb9e5(mkLoad2D(pc.surface, at, 0).rgb) : 0u;
                back += normal.z > 0.5 ? 1u : 0u;
            }
            uint o = surface + texel * 12u;
            mkRwStore(pc.lightOffset, o, packed.x);
            mkRwStore(pc.lightOffset, o + 4u, packed.y);
            mkRwStore(pc.lightOffset, o + 8u, packed.z);
            float near = z > 0.0 ? min(z * (kFar - kNear) / (kNear * kFar) + 1.0 / kFar, 1.0 / kNear) : 0.0; // 1 / depth along the face's axis
            moments += float2(near, near * near) * 0.25;
        }
        uint m = cube + 96u + f * 512u + tid * 8u;
        mkRwStore(pc.debugView, m, asuint(moments.x));
        mkRwStore(pc.debugView, m + 4u, asuint(moments.y));
    }
    InterlockedAdd(g_back, back);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 6u)
    {
        // Sees the back of things in many directions: it stands inside something solid or under the ground, where its light would only leak out
        uint stamp = giStamp(frame, e.cell), w = cube + tid * 16u + 12u;
        uint old = mkRwLoad(pc.debugView, w);
        if (g_back > kTexels / 5u)
            mkRwStore(pc.debugView, w, stamp | kGiSolid);
        else if (old != stamp) // what it holds belongs to another cell
            mkRwStore(pc.debugView, w, 0u);
    }
}

// The sun's share at a point: four shadow map texels around it. Outside the map it is lit
float giSunLit(float3 p, float3 n)
{
    if (pc.highlight == 0xFFFFFFFFu)
        return 1.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.paletteOffset;
    float4x4 m = float4x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32), loadFloat4(b, o + 48));
    float2 biases = loadFloat4(b, o + 64).xy; // along the normal in meters, in depth
    float4 clip = mul(float4(p + n * biases.x, 1.0), m);
    float2 uv = clip.xy * float2(0.5, -0.5) + 0.5;
    float2 texel = uv * float(pc.surface) - 0.5;
    if (any(texel < 1.0) || any(texel > float(pc.surface) - 2.0))
        return 1.0;
    int2 at = int2(floor(texel));
    float2 k = texel - float2(at);
    float receiver = clip.z + biases.y;
    float4 lit;
    lit.x = receiver >= mkLoad2D(pc.highlight, at, 0).r ? 1.0 : 0.0;
    lit.y = receiver >= mkLoad2D(pc.highlight, at + int2(1, 0), 0).r ? 1.0 : 0.0;
    lit.z = receiver >= mkLoad2D(pc.highlight, at + int2(0, 1), 0).r ? 1.0 : 0.0;
    lit.w = receiver >= mkLoad2D(pc.highlight, at + int2(1, 1), 0).r ? 1.0 : 0.0;
    return lerp(lerp(lit.x, lit.y, k.x), lerp(lit.z, lit.w, k.x), k.y);
}

// The light the probes give a surface, from one of the eight around it: picked by its share, a different one per texel, so that the sum over a probe's texels is the blend
// of all eight for a fraction of the reads. Picks again when the probe stands in a wall or can't see the point
float3 giBounce(FrameConstants f, float3 p, float3 n, uint seed)
{
    uint buffer = pc.debugView;
    [loop] for (uint level = 0; level < f.giGrid.y; ++level)
    {
        GiLevel l = giLevel(f, level);
        if (giFade(f, l, p) < 0.5)
            continue;
        float margin = giMargin(l);
        float3 g = clamp((p - f.giOrigin.xyz) / l.spacing - 0.5 - float3(l.base), 0.0, float3(kGiDims) - 1.001);
        uint h = seed * 747796405u + 2891336453u;
        bool any = false;
        [loop] for (uint tries = 0; tries < 4u; ++tries)
        {
            h = (h ^ (h >> 15)) * 277803737u + 1013904223u;
            float3 r = float3((h >> 2) & 1023u, (h >> 12) & 1023u, (h >> 22) & 1023u) / 1024.0;
            int3 cell = l.base + int3(floor(g + r)); // rounds up as often as the point is close to the next probe
            uint probe = giProbe(level, cell), o = probe * kGiProbeBytes;
            uint stamp = mkRwLoad(buffer, o + 12u), want = giStamp(f, cell);
            if (stamp != want)
                continue;
            any = true;
            float3 toPoint = p + n * (6.0 * margin) - giPosition(f, l, cell);
            // the mean alone, from the texels of the probe's own tile
            float3 a = abs(toPoint);
            uint face = a.x >= a.y && a.x >= a.z ? (toPoint.x >= 0.0 ? 0u : 1u) : a.y >= a.z ? (toPoint.y >= 0.0 ? 2u : 3u) : (toPoint.z >= 0.0 ? 4u : 5u);
            float3 right = cross(kUp[face], kForward[face]);
            float2 uv = float2(dot(toPoint, right), -dot(toPoint, kUp[face])) / max(dot(toPoint, kForward[face]), 1e-4);
            uint2 tile = uint2(clamp((uv * 0.5 + 0.5) * 8.0, 0.0, 7.0));
            float mean = asfloat(mkRwLoad(buffer, o + 96u + face * 512u + (tile.y * 8u + tile.x) * 8u));
            if (mean * (max(a.x, max(a.y, a.z)) - 2.0 * margin) > 1.1)
                continue;
            float3 sum = 0.0;
            [unroll] for (uint axis = 0; axis < 3u; ++axis)
            {
                uint at = o + (axis * 2u + (n[axis] >= 0.0 ? 0u : 1u)) * 16u;
                sum += asfloat(uint3(mkRwLoad(buffer, at), mkRwLoad(buffer, at + 4u), mkRwLoad(buffer, at + 8u))) * (n[axis] * n[axis]);
            }
            return sum;
        }
        if (any)
            return 0.0; // lit probes around it, and none sees it: a corner no light reaches
    }
    return ambientLight(f, n);
}

// The sky in a direction, as PSSky draws it, without the sun's disk (the sun is a light of its own)
float3 giSky(FrameConstants f, float3 d)
{
    if (f.env.w == 2)
        return skyRadiance(f, d);
    if (f.env.w != 0)
        return mkSampleCubeLevel(f.env.y, g_linearClamp, envDirection(f, d), 1.0).rgb * f.envParams.x;
    return ambientLight(f, d); // the same gradient the surfaces outside the grid get
}

groupshared float3 g_sum[64][6];

[numthreads(64, 1, 1)]
void CSRelight(uint tid : SV_GroupIndex, uint3 group : SV_GroupID)
{
    FrameConstants frame = loadFrame();
    Entry e = loadEntry(group.x);
    ByteAddressBuffer ring = mkBuffer(pc.ring);
    uint surface = e.probe * kSurfaceBytes, cube = e.probe * kGiProbeBytes;
    uint stamp = giStamp(frame, e.cell);
    float3 origin = giPosition(frame, giLevel(frame, e.level), e.cell);
    float3 acc[6];
    [unroll] for (uint a = 0; a < 6u; ++a)
        acc[a] = 0.0;
    const bool solid = (mkRwLoad(pc.debugView, cube + 12u) & kGiSolid) != 0u;
    [loop] for (uint t = tid; t < kTexels && !solid; t += 64u)
    {
        float3 ray = texelRay(t);
        float len2 = dot(ray, ray);
        float3 d = ray * rsqrt(len2);
        float solidAngle = 4.0 / float(kFace * kFace) / (len2 * sqrt(len2)); // texel area over (1 + x^2 + y^2)^1.5
        uint o = surface + t * 12u;
        uint color = mkRwLoad(pc.lightOffset, o);
        float3 L;
        if (color == 0u)
            L = giSky(frame, d);
        else
        {
            uint shape = mkRwLoad(pc.lightOffset, o + 4u);
            float3 albedo = float3(color & 255u, (color >> 8) & 255u, (color >> 16) & 255u) / 255.0;
            albedo = min(albedo * albedo, 0.95);
            float3 n = unpackOctahedral8(shape);
            float3 p = origin + d * f16tof32(shape >> 16);
            L = unpackRgb9e5(mkRwLoad(pc.lightOffset, o + 8u));
            if (any(albedo > 0.0))
            {
                float ndl = dot(n, frame.sunDir.xyz);
                float wrap = frame.water2.y != 0u ? saturate(ndl) : saturate(ndl * 0.5 + 0.5) * saturate(ndl * 0.5 + 0.5); // as PSMain's PBR look
                float3 light = giBounce(frame, p, n, e.probe * kTexels + t);
                if (wrap > 0.0 && any(frame.sunColor.rgb > 0.0))
                    light += frame.sunColor.rgb * (wrap * lerp(1.0, giSunLit(p, n), saturate(ndl * 4.0 + 1.0)));
                [loop] for (uint i = 0; i < 8u; ++i)
                {
                    uint index = (e.lights[i >> 1] >> ((i & 1u) * 16u)) & 0xFFFFu;
                    if (index == 0xFFFFu || index >= frame.lights.y)
                        break;
                    light += shadeLight(frame, ring, index, p, n, n, float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0), 1.0);
                }
                L += albedo * light;
            }
        }
        L = all(abs(L) <= 65504.0) ? min(L, 32.0) : 0.0; // a NaN or infinity fails the comparison
        [unroll] for (uint a = 0; a < 6u; ++a)
            acc[a] += L * (max(dot(d, kForward[a]), 0.0) * solidAngle * 0.3183099);
    }
    [unroll] for (uint a = 0; a < 6u; ++a)
        g_sum[tid][a] = acc[a];
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 32; s > 0; s >>= 1)
    {
        if (tid < s)
        {
            [unroll] for (uint a = 0; a < 6u; ++a)
                g_sum[tid][a] += g_sum[tid + s][a];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (tid < 6u && !solid)
    {
        uint o = cube + tid * 16u;
        float3 value = g_sum[0][tid];
        if (!e.fresh && mkRwLoad(pc.debugView, o + 12u) == stamp)
        {
            // Nothing here is random, so the old light is only kept for a smooth change: a big one (a lamp switched) goes most of the way at once
            float3 old = asfloat(uint3(mkRwLoad(pc.debugView, o), mkRwLoad(pc.debugView, o + 4u), mkRwLoad(pc.debugView, o + 8u)));
            float3 off = abs(value - old);
            float change = max(off.x, max(off.y, off.z)) / max(max(max(value.x, max(value.y, value.z)), max(old.x, max(old.y, old.z))), 1e-4);
            value = lerp(old, value, max(pc.boxCenter.x, min(change * 2.0, 0.9)));
        }
        mkRwStore(pc.debugView, o, asuint(value.x));
        mkRwStore(pc.debugView, o + 4u, asuint(value.y));
        mkRwStore(pc.debugView, o + 8u, asuint(value.z));
        mkRwStore(pc.debugView, o + 12u, stamp);
    }
}
#endif
