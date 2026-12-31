// Screen space traced global illumination (Renderer::setScreenSpaceGi): one bounce of indirect diffuse light, traced against the depth buffer. It is NOT hardware ray
// tracing: only what is on screen can be hit. A ray that finds nothing takes the ambient the forward shader used (probe volume GI where set, else the sky).
// Forward.hlsl PSNormal draws the opaque meshes into three 8 bit targets (normal; diffuse albedo; ambient), then, all fullscreen draws (Renderer::Impl::resolveScene):
// 1. PSDepth and PSTrace, inside the scene's depth read: the depth as the 32 bits of the float, and one cosine weighted ray per pixel (run once per ray) storing the hit position.
// 2. PSGather, after the scene target is finished: the mean of the scene color at the hits and the ambient for the misses.
// 3. PSTemporal: blends with the reprojected result of the last frame (rejected where the depth there was another surface).
// 4. PSFilter, three times with a growing step: an edge aware blur (normal and plane distance).
// 5. PSComposite: scene + albedo * (traced light - the ambient already in the scene).
// The light is carried through passes 2-4 as its ratio to the ambient, (light + c) / (ambient + c): where every ray misses it is exactly 1, which the 11 / 11 / 10 bit
// targets hold exactly, so those pixels don't drift (a stored amount would be cut to the format's steps again in every pass, mostly losing blue).
#include "Bindless.hlsli"

struct GiPush // 64 bytes (render::Renderer SsgiPush)
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): viewProj 0, cameraPos 64, invViewProj 224, depthParams 672
    uint extra;       // byte offset in the ring: previous viewProj (64 bytes), then the hit textures (4 words)
    uint t0, t1, t2, t3, t4; // textures, see each pass
    float4 viewport;  // x y width height of the scene area in pixels
    float4 params;    // see each pass
};
[[vk::push_constant]] ConstantBuffer<GiPush> pc : register(b0);

static const float kAmbientScale = 4.0; // = Forward.hlsl PSNormal
static const float kRatioBias = 0.05;   // c above

// A pass's result, rounded to the nearest value the R11G11B10 target holds (the hardware may cut instead, and 0.9999999 must stay 1)
float4 ratioOut(float3 v)
{
    uint3 drop = uint3(17, 17, 18);
    return float4(asfloat(((asuint(v) + (uint3(1, 1, 1) << (drop - 1u))) >> drop) << drop), 1.0);
}

struct VSOutput
{
    float4 position : SV_Position;
};

VSOutput VSMain(uint id : SV_VertexID)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    VSOutput o;
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float4x4 loadMatrix4(ByteAddressBuffer b, uint o)
{
    return float4x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32), loadFloat4(b, o + 48));
}

float linearDepth(float4 params, float z)
{
    return params.w > 0.5 ? params.y / (z - params.x) : -z * params.z;
}

float3 decodeOctahedral(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float4 packBits(uint v)
{
    return float4(v >> 24, (v >> 16) & 255u, (v >> 8) & 255u, v & 255u) / 255.0;
}

uint unpackBits(float4 c)
{
    uint4 v = uint4(round(c * 255.0));
    return (v.x << 24) | (v.y << 16) | (v.z << 8) | v.w;
}

float loadPackedDepth(uint texture, int2 pix)
{
    return asfloat(unpackBits(mkLoad2D(texture, pix, 0)));
}

float3 worldAt(float4x4 invViewProj, float2 pix, float z)
{
    float2 uv = (pix - pc.viewport.xy) / pc.viewport.zw;
    float4 w = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0), invViewProj);
    return w.xyz / w.w;
}

float3 ambientFrom(uint texture, int2 pix)
{
    float3 a = mkLoad2D(texture, pix, 0).rgb;
    return a * a * kAmbientScale;
}

uint hash(uint v)
{
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}

// t0 = scene depth
float4 PSDepth(VSOutput input) : SV_Target
{
    return packBits(asuint(mkLoad2D(pc.t0, int2(input.position.xy), 0).r));
}

// t0 = scene depth, t1 = normal. params: x = ray length (m), y = steps, z = random seed (another for every ray and frame)
float4 PSTrace(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float4 nr = mkLoad2D(pc.t1, pix, 0);
    float z = mkLoad2D(pc.t0, pix, 0).r;
    if (nr.a < 0.5 || z <= 0.0)
        return 0.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 viewProj = loadMatrix4(b, f);
    float4 depthParams = loadFloat4(b, f + 672);
    float3 world = worldAt(loadMatrix4(b, f + 224), float2(pix) + 0.5, z);
    float3 n = decodeOctahedral(nr.xy * 2.0 - 1.0);

    // cosine weighted direction about n: the plain mean of what the rays bring is then the diffuse light
    uint h = hash(uint(pix.x) + hash(uint(pix.y) + hash(uint(pc.params.z))));
    float u1 = float(h >> 8) / 16777216.0;
    float u2 = float(hash(h) >> 8) / 16777216.0;
    float phi = 6.2831853 * u2, radial = sqrt(u1);
    float3 tangent = normalize(cross(abs(n.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0), n));
    float3 r = tangent * (radial * cos(phi)) + cross(n, tangent) * (radial * sin(phi)) + n * sqrt(1.0 - u1);

    float jitter = float(hash(h + 1u) >> 8) / 16777216.0;
    uint steps = (uint)pc.params.y;
    float3 origin = world + n * 0.03;
    float prevT = 0.0;
    [loop]
    for (uint i = 0; i < steps; ++i)
    {
        float s = (float(i) + jitter) / float(steps);
        float t = pc.params.x * s * s + 0.02;
        float4 c = mul(float4(origin + r * t, 1.0), viewProj);
        if (c.w <= 1.0e-4)
            break;
        float2 suv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (any(suv < 0.0) || any(suv >= 1.0))
            break;
        float sz = mkLoad2D(pc.t0, int2(pc.viewport.xy + suv * pc.viewport.zw), 0).r;
        float sceneD = sz > 0.0 ? linearDepth(depthParams, sz) : 1.0e9;
        float diff = linearDepth(depthParams, c.z / c.w) - sceneD; // > 0: the ray is behind the surface
        if (diff > 0.0 && diff < 0.15 + 0.08 * sceneD)
        {
            float lo = prevT, hi = t;
            [unroll]
            for (uint k = 0; k < 4; ++k)
            {
                float mid = 0.5 * (lo + hi);
                float4 cm = mul(float4(origin + r * mid, 1.0), viewProj);
                float2 muv = float2(cm.x / cm.w * 0.5 + 0.5, 0.5 - cm.y / cm.w * 0.5);
                float mz = mkLoad2D(pc.t0, int2(pc.viewport.xy + saturate(muv) * pc.viewport.zw), 0).r;
                float md = mz > 0.0 ? linearDepth(depthParams, mz) : 1.0e9;
                if (linearDepth(depthParams, cm.z / cm.w) - md > 0.0)
                    hi = mid;
                else
                    lo = mid;
            }
            float4 ch = mul(float4(origin + r * hi, 1.0), viewProj);
            float2 huv = saturate(float2(ch.x / ch.w * 0.5 + 0.5, 0.5 - ch.y / ch.w * 0.5));
            float4 hn = mkLoad2D(pc.t1, int2(pc.viewport.xy + min(huv, 0.9999) * pc.viewport.zw), 0);
            if (hn.a >= 0.5 && dot(decodeOctahedral(hn.xy * 2.0 - 1.0), r) > 0.1)
                return 0.0; // the back of a surface: its color on screen is another side's
            uint2 q = uint2(huv * 65534.0 + 1.0); // 0 stays "no hit"
            return packBits((q.x << 16) | q.y);
        }
        prevT = t;
    }
    return 0.0;
}

// t0 = scene color, t1 = ambient; the hit textures after the matrix at extra. params: x = rays
float4 PSGather(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float3 ambient = ambientFrom(pc.t1, pix);
    uint4 hits = mkBuffer(pc.ring).Load4(pc.extra + 64);
    uint rays = (uint)pc.params.x;
    int2 lo = int2(pc.viewport.xy), hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float3 sum = 0.0;
    [loop]
    for (uint i = 0; i < rays; ++i)
    {
        uint v = unpackBits(mkLoad2D(hits[i], pix, 0));
        if (v == 0u)
        {
            sum += ambient;
            continue;
        }
        float2 uv = (float2(v >> 16, v & 65535u) - 1.0) / 65534.0;
        sum += min(mkLoad2D(pc.t0, clamp(int2(pc.viewport.xy + uv * pc.viewport.zw), lo, hi), 0).rgb, 8.0);
    }
    return ratioOut((sum / float(rays) + kRatioBias) / (ambient + kRatioBias));
}

// t0 = this frame's light, t1 = the last result, t2 = depth, t3 = last depth, t4 = normal. params: x = weight of the new value (1 = no history)
float4 PSTemporal(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float3 current = mkLoad2D(pc.t0, pix, 0).rgb;
    float z = loadPackedDepth(pc.t2, pix);
    if (pc.params.x >= 1.0 || z <= 0.0 || mkLoad2D(pc.t4, pix, 0).a < 0.5)
        return ratioOut(current);
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4 depthParams = loadFloat4(b, f + 672);
    float3 world = worldAt(loadMatrix4(b, f + 224), float2(pix) + 0.5, z);
    float4 c = mul(float4(world, 1.0), loadMatrix4(b, pc.extra));
    if (c.w <= 1.0e-4)
        return ratioOut(current);
    float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
    float expected = linearDepth(depthParams, c.z / c.w);
    float2 p = pc.viewport.xy + uv * pc.viewport.zw - 0.5;
    int2 base = int2(floor(p));
    float2 k = p - floor(p);
    int2 lo = int2(pc.viewport.xy), hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float3 history = 0.0;
    float total = 0.0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        int2 q = base + int2(i & 1u, i >> 1);
        if (any(q < lo) || any(q > hi))
            continue;
        float pz = loadPackedDepth(pc.t3, q);
        if (pz <= 0.0 || abs(linearDepth(depthParams, pz) - expected) > 0.02 + 0.02 * abs(expected))
            continue;
        float w = ((i & 1u) ? k.x : 1.0 - k.x) * ((i >> 1) ? k.y : 1.0 - k.y);
        history += mkLoad2D(pc.t1, q, 0).rgb * w;
        total += w;
    }
    if (total < 0.05)
        return ratioOut(current);
    return ratioOut(lerp(history / total, current, pc.params.x));
}

// t0 = light, t1 = normal, t2 = depth. params: x = step in pixels
float4 PSFilter(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float3 center = mkLoad2D(pc.t0, pix, 0).rgb;
    float4 nr = mkLoad2D(pc.t1, pix, 0);
    float z = loadPackedDepth(pc.t2, pix);
    if (nr.a < 0.5 || z <= 0.0)
        return ratioOut(center);
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float4x4 invViewProj = loadMatrix4(b, pc.frameOffset + 224);
    float3 world = worldAt(invViewProj, float2(pix) + 0.5, z);
    float tolerance = 0.01 + 0.005 * length(world - loadFloat3(b, pc.frameOffset + 64));
    float3 n = decodeOctahedral(nr.xy * 2.0 - 1.0);
    int2 lo = int2(pc.viewport.xy), hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float3 sum = center * 0.25;
    float total = 0.25;
    [loop]
    for (int y = -1; y <= 1; ++y)
    {
        [loop]
        for (int x = -1; x <= 1; ++x)
        {
            if (x == 0 && y == 0)
                continue;
            int2 q = pix + int2(x, y) * int(pc.params.x);
            if (any(q < lo) || any(q > hi))
                continue;
            float4 qn = mkLoad2D(pc.t1, q, 0);
            float qz = loadPackedDepth(pc.t2, q);
            if (qn.a < 0.5 || qz <= 0.0)
                continue;
            float3 other = worldAt(invViewProj, float2(q) + 0.5, qz);
            float w = (x == 0 ? 0.5 : 0.25) * (y == 0 ? 0.5 : 0.25);
            w *= pow(saturate(dot(n, decodeOctahedral(qn.xy * 2.0 - 1.0))), 32.0) * exp(-abs(dot(other - world, n)) / tolerance);
            sum += mkLoad2D(pc.t0, q, 0).rgb * w;
            total += w;
        }
    }
    return ratioOut(sum / total);
}

// t0 = scene color, t1 = filtered light, t2 = albedo, t3 = ambient, t4 = normal. params: x = intensity
float4 PSComposite(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float3 color = mkLoad2D(pc.t0, pix, 0).rgb;
    if (mkLoad2D(pc.t4, pix, 0).a < 0.5)
        return float4(color, 1.0);
    float3 albedo = mkLoad2D(pc.t2, pix, 0).rgb;
    float3 delta = (mkLoad2D(pc.t1, pix, 0).rgb - 1.0) * (ambientFrom(pc.t3, pix) + kRatioBias);
    return float4(max(color + albedo * albedo * delta * pc.params.x, 0.0), 1.0);
}
