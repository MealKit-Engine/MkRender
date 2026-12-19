// Depth of field (Renderer::setDepthOfField). Two passes at the end of the main view's scene (resolveScene), before bloom and the uber pass:
// PSCoc (inside the depth read, like the AO) turns each pixel's view depth into a circle of confusion in pixels: R = far blur (behind the focus), G = near blur (in
// front of it). The thin lens shape is blurPx * (1 - focus / depth) behind the focus and blurPx * (focus / depth - 1) in front of it, minus a sharp zone around the focus
// (focusRange, a fraction of blurPx), both capped at blurPx. PSGather then blurs with a disc of 16 golden angle taps (rotated per pixel) scaled by the pixel's own circle,
// where a tap counts only if its own circle reaches this pixel (so a sharp foreground doesn't bleed into the blurred background), except that a blurred foreground pixel
// takes every tap (soft edges over the sharp background behind it). A pixel next to a blurred near object grows its disc to that object's (the halo). Taps are weighted by
// 1 / (1 + luma) so highlights don't turn into hard bright discs. Pixels with no blur around them pass through after two cheap reads.

#include "Bindless.hlsli"

struct DofPush // 64 bytes (render::Renderer DofPush)
{
    uint ring;
    uint frameOffset;  // FrameConstants (Forward.hlsl): depthParams 672
    uint depthTexture; // PSCoc: scene depth
    uint current;      // PSGather: the scene color (the TAA output when TAA is on)
    float4 viewport;   // x y width height of the scene area in pixels
    uint4 textures;    // PSGather: x = the circle of confusion target
    float4 params;     // focus distance (m), max blur (px), sharp zone (fraction of the blur), 0
};
[[vk::push_constant]] ConstantBuffer<DofPush> pc : register(b0);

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

static const float kSkyDepth = 60000.0;

float4 PSCoc(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float4 dp = loadFloat4(b, pc.frameOffset + 672); // Forward.hlsl depthParams
    float z = mkLoad2D(pc.depthTexture, int2(input.position.xy), 0).r;
    float depth = z <= 0.0 ? kSkyDepth : (dp.w > 0.5 ? dp.y / (z - dp.x) : -z * dp.z);
    depth = max(depth, 0.01);
    float focus = pc.params.x, blurPx = pc.params.y;
    float far = blurPx * saturate(1.0 - focus / depth);
    float near = blurPx * saturate(focus / depth - 1.0);
    float sharp = pc.params.z * blurPx;
    return float4(max(far - sharp, 0.0), max(near - sharp, 0.0), 0.0, 1.0);
}

float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float4 PSGather(VSOutput input) : SV_Target
{
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    int2 pix = int2(input.position.xy);
    float4 center = mkLoad2D(pc.current, pix, 0);
    if (any(pix < lo) || any(pix > hi))
        return center;
    float2 selfCoc = mkLoad2D(pc.textures.x, pix, 0).rg;
    // The near blur of the surroundings: a few reads around the pixel, so a sharp pixel next to a blurred foreground object gets its halo
    float nearAround = 0.0;
    float reach = pc.params.y * 0.7;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        float2 d = float2((k & 1) ? 1.0 : -1.0, (k & 2) ? 1.0 : -1.0) * reach;
        nearAround = max(nearAround, mkLoad2D(pc.textures.x, clamp(pix + int2(d), lo, hi), 0).g);
    }
    bool selfNear = selfCoc.y > selfCoc.x;
    float radius = max(max(selfCoc.x, selfCoc.y), nearAround * 0.6);
    if (radius < 0.75)
        return center;

    float angle = frac(52.9829189 * frac(dot(input.position.xy, float2(0.06711056, 0.00583715)))) * 6.2831853;
    float3 sum = center.rgb / (1.0 + luma(center.rgb));
    float weights = 1.0 / (1.0 + luma(center.rgb));
    [loop]
    for (int i = 0; i < 16; ++i)
    {
        float a = angle + float(i) * 2.3999632;
        float r = sqrt((float(i) + 0.5) / 16.0) * radius;
        int2 sp = clamp(pix + int2(round(float2(cos(a), sin(a)) * r)), lo, hi);
        float2 tapCoc = mkLoad2D(pc.textures.x, sp, 0).rg;
        float cover = max(tapCoc.x, tapCoc.y);
        float w = (selfNear || nearAround > selfCoc.x) ? 1.0 : saturate(cover - r + 1.0); // a far pixel takes only taps whose circle reaches it
        float3 c = mkLoad2D(pc.current, sp, 0).rgb;
        w *= 1.0 / (1.0 + luma(c));
        sum += c * w;
        weights += w;
    }
    return float4(sum / weights, 1.0); // a weighted mean: every tap has the weight 1 / (1 + luma) times its coverage
}
