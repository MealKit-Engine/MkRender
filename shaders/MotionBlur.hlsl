// Camera motion blur (Renderer::setMotionBlur). One fullscreen draw at the end of the main view's scene (resolveScene, after TAA and depth of field), reading the
// screen motion of Taa.hlsl PSVelocity (pixels moved since the last frame, camera motion only: objects that move on their own are not blurred): every pixel averages
// 12 taps along its motion, centered on the pixel, over strength (the shutter, a fraction of the frame time) times the motion, at most maxPx long. Slow pixels pass
// through after one read. The taps are jittered per pixel so the 12 steps leave fine noise instead of bands.

#include "Bindless.hlsli"

struct MbPush // 64 bytes (render::Renderer MbPush)
{
    uint ring;
    uint pad0;
    uint current;   // the scene color (the TAA / depth of field output when those are on)
    uint velocity;  // Taa.hlsl PSVelocity target
    float4 viewport; // x y width height of the scene area in pixels
    float4 params;   // shutter fraction, max blur length (px), 0, 0
    float4 pad1;
};
[[vk::push_constant]] ConstantBuffer<MbPush> pc : register(b0);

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

float4 PSBlur(VSOutput input) : SV_Target
{
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    int2 pix = int2(input.position.xy);
    float4 center = mkLoad2D(pc.current, pix, 0);
    if (any(pix < lo) || any(pix > hi))
        return center;
    float4 v = mkLoad2D(pc.velocity, pix, 0);
    uint code = uint(v.z + 0.5);
    float2 vel = v.xy * float2((code & 1u) ? -1.0 : 1.0, (code & 2u) ? -1.0 : 1.0);
    if (code & 4u)
        return center; // no usable motion (reprojected off screen)
    vel *= pc.params.x;
    float len = length(vel);
    if (len < 1.0)
        return center;
    vel *= min(1.0, pc.params.y / len); // longest blur
    float jitter = frac(52.9829189 * frac(dot(input.position.xy, float2(0.06711056, 0.00583715))));
    float3 sum = 0.0;
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        float t = (float(i) + jitter) / 12.0 - 0.5; // -0.5 .. 0.5 along the motion
        int2 sp = clamp(pix + int2(round(vel * t)), lo, hi);
        sum += mkLoad2D(pc.current, sp, 0).rgb;
    }
    return float4(sum / 12.0, 1.0);
}
