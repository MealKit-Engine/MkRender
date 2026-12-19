// Screen space contact shadows (Renderer::setContactShadows). One fullscreen draw inside the main view's scene pass, after opaque 3D and ambient occlusion and before
// light shafts, edge outline, decals, sprites and particles, reading the depth the scene pass keeps (like decals): for every pixel that faces the sun it walks a short
// ray toward the sun (a few steps over world length meters), projects each step to the screen and checks it against the depth buffer: a step that sits just behind the
// visible surface (within thickness) means something small blocks the sun there. The cascaded shadow maps are too coarse for that (a few cm near the camera).
// The result darkens the scene by 1 - a (premultiplied (0, 0, 0, a), like ambient occlusion; PSHalf computes it at half resolution and blurs it first: it can't tell sun light from ambient, so strength stays modest).
// Pixels facing away from the sun (normal from the depth) are skipped: they are already unlit, and their own surface would shadow them.

#include "Bindless.hlsli"

struct ContactPush // 48 bytes (render::Renderer ContactPush)
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): viewProj 0, cameraPos 64, sunDir 80, invViewProj 224, depthParams 672
    uint depthTexture;
    uint steps;
    float4 viewport;  // x y width height of the scene depth's viewport in pixels
    float4 params;    // x = ray length (m), y = strength, z = thickness (m), w = 0
};
[[vk::push_constant]] ConstantBuffer<ContactPush> pc : register(b0);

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

float interleavedGradientNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float3 worldAt(float4x4 invViewProj, int2 pix, float z)
{
    float2 uv = (float2(pix) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float4 w = mul(clip, invViewProj);
    return w.xyz / w.w;
}

float3 neighbour(float4x4 invViewProj, int2 pix, int2 lo, int2 hi, float3 p)
{
    pix = clamp(pix, lo, hi);
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    return z <= 0.0 ? p + float3(1.0e4, 1.0e4, 1.0e4) : worldAt(invViewProj, pix, z);
}

float viewDepthOf(float4 dp, float z) // Forward.hlsl depthParams
{
    return dp.w > 0.5 ? dp.y / (z - dp.x) : -z * dp.z;
}

// The shadow amount (0..1) at a scene pixel; noisePos feeds the per pixel jitter of the ray start
float contactAlpha(int2 pix, float2 noisePos)
{
    const float none = 0.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    if (any(pix < lo + 1) || any(pix > hi - 1)) return none;
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    if (z <= 0.0) return none;
    float4x4 invViewProj = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272));
    float4x4 viewProj = float4x4(loadFloat4(b, f), loadFloat4(b, f + 16), loadFloat4(b, f + 32), loadFloat4(b, f + 48));
    float3 cameraPos = loadFloat4(b, f + 64).xyz;
    float3 toSun = normalize(loadFloat4(b, f + 80).xyz);
    float4 dp = loadFloat4(b, f + 672);
    float3 p = worldAt(invViewProj, pix, z);

    // Normal from the smaller depth difference per axis (as in Ssao.hlsl); skip surfaces that face away from the sun
    // Cheap version of it: the right and lower neighbors only (the line along a silhouette gets a wrong normal, which only matters for one pixel)
    float3 dx = neighbour(invViewProj, pix + int2(1, 0), lo, hi, p) - p;
    float3 dy = neighbour(invViewProj, pix + int2(0, 1), lo, hi, p) - p;
    if (dot(dx, dx) > 0.25 * dot(p - cameraPos, p - cameraPos) || dot(dy, dy) > 0.25 * dot(p - cameraPos, p - cameraPos))
        return none; // a depth jump (silhouette): no usable normal
    float3 n = normalize(cross(dx, dy));
    if (dot(n, cameraPos - p) < 0.0) n = -n;
    float facing = saturate(dot(n, toSun) * 4.0);
    if (facing <= 0.0) return none;

    // Steps: no more than the ray covers in pixels (a far or short ray needs few, a ray under 2 pixels long can't show anything)
    float4 endClip = mul(float4(p + toSun * pc.params.x, 1.0), viewProj);
    int steps = clamp(int(pc.steps), 2, 32);
    if (endClip.w > 1e-4)
    {
        float4 startClip = mul(float4(p, 1.0), viewProj);
        float pixels = length((endClip.xy / endClip.w - startClip.xy / startClip.w) * 0.5 * pc.viewport.zw);
        if (pixels < 2.0)
            return none;
        steps = clamp(int(pixels * 0.5) + 1, 2, steps);
    }
    float jitter = interleavedGradientNoise(noisePos);
    float shadow = 0.0;
    float thickness = pc.params.z;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float t = (float(i) + jitter + 0.25) / float(steps);
        float3 q = p + toSun * (pc.params.x * t);
        float4 clip = mul(float4(q, 1.0), viewProj);
        if (clip.w <= 1e-4)
            break;
        float2 ndc = clip.xy / clip.w;
        if (any(abs(ndc) > 1.0))
            break;
        int2 sp = int2(pc.viewport.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * pc.viewport.zw);
        float sz = mkLoad2D(pc.depthTexture, sp, 0).r;
        if (sz <= 0.0)
            continue; // sky behind the ray
        float rayDepth = viewDepthOf(dp, clip.z / clip.w);
        float sceneDepth = viewDepthOf(dp, sz);
        float behind = rayDepth - sceneDepth;
        float bias = 0.01 + 0.004 * sceneDepth; // keeps the surface itself (and depth precision) from shadowing
        if (behind > bias && behind < thickness)
            shadow = max(shadow, 1.0 - t * 0.6);
    }
    return saturate(shadow * pc.params.y * facing);
}

// Full resolution version: one draw straight into the scene (premultiplied (0, 0, 0, a)). Used only when the half resolution targets can't be made
float4 PSMain(VSOutput input) : SV_Target
{
    return float4(0.0, 0.0, 0.0, contactAlpha(int2(input.position.xy), input.position.xy));
}

// Half resolution version (the default): the ray of the pixel in the middle of each 2x2 block, into an occlusion target (red = amount). Ssao.hlsl's depth-aware blur
// then smooths the per pixel jitter and its composite multiplies the result into the scene, the same two passes ambient occlusion uses
float4 PSHalf(VSOutput input) : SV_Target
{
    return float4(contactAlpha(int2(input.position.xy) * 2 + 1, input.position.xy), 0.0, 0.0, 1.0);
}
