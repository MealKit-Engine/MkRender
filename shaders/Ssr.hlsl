// Screen space reflections (Renderer::setScreenSpaceReflections). Three steps around the end of the main view's scene (Renderer::Impl::resolveScene):
// 1. Forward.hlsl PSNormal draws the opaque meshes again into an 8 bit target (inside the depth read, hidden pixels discarded against the scene depth): the world normal
//    (octahedral, xy), roughness (z) and metalness (w = 0.5 + metallic / 2, so 0 means "no surface here": skinned and translucent meshes, the sky).
// 2. PSMarch (inside the depth read, it reads the scene depth): reflects the view ray about the normal and marches it through the depth buffer (32 steps spaced
//    quadratically with a per pixel jitter, then four bisection steps), writing the hit position as two 16 bit values in RGBA8 (all zero = no hit).
// 3. PSComposite (after the scene target is finished, so its color can be read): blends the color at the hit over the pixel by a Fresnel weight, less for rough surfaces
//    (a few taps spread by the roughness) and near the screen edge. The forward shader already added the environment reflection, so this replaces part of it.
#include "Bindless.hlsli"

struct SsrPush // 64 bytes (render::Renderer SsrPush)
{
    uint ring;
    uint frameOffset;     // FrameConstants (Forward.hlsl): viewProj 0, cameraPos 64, invViewProj 224, depthParams 672
    uint depthTexture;    // PSMarch: scene depth
    uint current;         // PSComposite: scene color
    uint normalTexture;   // PSNormal's target
    uint hitTexture;      // PSMarch's target
    uint2 pad;
    float4 viewport;      // x y width height of the scene area in pixels
    float4 params;        // x = intensity, y = maximum distance (m), z = steps, w = roughest surface that reflects
};
[[vk::push_constant]] ConstantBuffer<SsrPush> pc : register(b0);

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

float3 decodeOctahedral(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float4x4 loadMatrix4(ByteAddressBuffer b, uint o)
{
    return float4x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32), loadFloat4(b, o + 48));
}

// View depth of a depth buffer value (Particle.hlsl linearDepth)
float linearDepth(float4 params, float z)
{
    return params.w > 0.5 ? params.y / (z - params.x) : -z * params.z;
}

float4 packHit(float2 uv)
{
    uint2 q = uint2(saturate(uv) * 65534.0 + 1.0); // 0 stays "no hit"
    return float4(float(q.x >> 8), float(q.x & 255u), float(q.y >> 8), float(q.y & 255u)) / 255.0;
}

float2 unpackHit(float4 h)
{
    uint4 v = uint4(round(h * 255.0));
    return (float2(v.x * 256u + v.y, v.z * 256u + v.w) - 1.0) / 65534.0;
}

float4 PSMarch(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float4 nr = mkLoad2D(pc.normalTexture, pix, 0);
    if (nr.a < 0.5 || nr.b > pc.params.w)
        return 0.0;
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    if (z <= 0.0)
        return 0.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 viewProj = loadMatrix4(b, f), invViewProj = loadMatrix4(b, f + 224);
    float3 camera = loadFloat3(b, f + 64);
    float4 depthParams = loadFloat4(b, f + 672);
    float2 uv = (float2(pix) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 w4 = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0), invViewProj);
    float3 world = w4.xyz / w4.w;
    float3 n = decodeOctahedral(nr.xy * 2.0 - 1.0);
    float3 view = normalize(world - camera);
    float3 r = reflect(view, n);
    float jitter = frac(52.9829189 * frac(dot(float2(pix), float2(0.06711056, 0.00583715))));
    uint steps = (uint)pc.params.z;
    float maxDist = pc.params.y;
    float3 origin = world + n * 0.02;
    float prevT = 0.0;
    [loop]
    for (uint i = 0; i < steps; ++i)
    {
        float s = (float(i) + jitter) / float(steps);
        float t = maxDist * s * s + 0.05;
        float4 c = mul(float4(origin + r * t, 1.0), viewProj);
        if (c.w <= 1.0e-4)
            break;
        float2 suv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (any(suv < 0.0) || any(suv > 1.0))
            break;
        float sz = mkLoad2D(pc.depthTexture, int2(pc.viewport.xy + suv * pc.viewport.zw), 0).r;
        float sceneD = sz > 0.0 ? linearDepth(depthParams, sz) : 1.0e9;
        float diff = c.w - sceneD; // > 0: the ray is behind the surface
        if (diff > 0.0 && diff < 0.15 + 0.08 * c.w)
        {
            float lo = prevT, hi = t; // bisection between the last step in front and this one
            [unroll]
            for (uint k = 0; k < 4; ++k)
            {
                float mid = 0.5 * (lo + hi);
                float4 cm = mul(float4(origin + r * mid, 1.0), viewProj);
                float2 muv = float2(cm.x / cm.w * 0.5 + 0.5, 0.5 - cm.y / cm.w * 0.5);
                float mz = mkLoad2D(pc.depthTexture, int2(pc.viewport.xy + saturate(muv) * pc.viewport.zw), 0).r;
                float md = mz > 0.0 ? linearDepth(depthParams, mz) : 1.0e9;
                if (cm.w - md > 0.0)
                    hi = mid;
                else
                    lo = mid;
            }
            float4 ch = mul(float4(origin + r * hi, 1.0), viewProj);
            return packHit(float2(ch.x / ch.w * 0.5 + 0.5, 0.5 - ch.y / ch.w * 0.5));
        }
        prevT = t;
    }
    return 0.0;
}

float4 PSComposite(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float3 color = mkLoad2D(pc.current, pix, 0).rgb;
    float4 hit = mkLoad2D(pc.hitTexture, pix, 0);
    if (all(hit == 0.0))
        return float4(color, 1.0);
    float2 huv = unpackHit(hit);
    float4 nr = mkLoad2D(pc.normalTexture, pix, 0);
    float3 n = decodeOctahedral(nr.xy * 2.0 - 1.0);
    float roughness = nr.b, metallic = nr.a * 2.0 - 1.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 invViewProj = loadMatrix4(b, f + 224);
    float3 camera = loadFloat3(b, f + 64);
    float2 uv = (float2(pix) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 w4 = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0), invViewProj); // a point on the near plane: the view direction
    float3 view = normalize(w4.xyz / w4.w - camera);
    float cosine = saturate(dot(n, -view));
    float f0 = lerp(0.04, 0.9, metallic);
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
    float edge = saturate(min(min(huv.x, 1.0 - huv.x), min(huv.y, 1.0 - huv.y)) * 10.0);
    float weight = saturate(fresnel * (1.0 - roughness) * (1.0 - roughness) * 1.6 * pc.params.x) * edge;
    float2 spread = roughness * 20.0 * float2(1.0, 1.0);
    int2 base = int2(pc.viewport.xy + huv * pc.viewport.zw);
    int2 lo = int2(pc.viewport.xy), hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float3 reflected = mkLoad2D(pc.current, clamp(base, lo, hi), 0).rgb * 0.4;
    reflected += mkLoad2D(pc.current, clamp(base + int2(spread.x, 0), lo, hi), 0).rgb * 0.15;
    reflected += mkLoad2D(pc.current, clamp(base - int2(spread.x, 0), lo, hi), 0).rgb * 0.15;
    reflected += mkLoad2D(pc.current, clamp(base + int2(0, spread.y), lo, hi), 0).rgb * 0.15;
    reflected += mkLoad2D(pc.current, clamp(base - int2(0, spread.y), lo, hi), 0).rgb * 0.15;
    return float4(lerp(color, min(reflected, 16.0), weight), 1.0);
}
