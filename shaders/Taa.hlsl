// Temporal anti-aliasing (Renderer::setTaa). The main view's projection is jittered by a sub-pixel Halton offset each frame (Renderer::Impl::writeFrameConstants), so
// consecutive frames sample different spots of every pixel. Two fullscreen passes at the end of the main view's scene (resolveScene):
// PSVelocity (inside the depth read, like the AO) reprojects each pixel's world position with the previous frame's unjittered view projection and writes the screen motion
// in pixels: R = |x|, G = |y|, B = sign bits (1 = x negative, 2 = y negative, 4 = reprojected outside the screen or behind the camera). Camera motion only: objects that
// move on their own are not in it, so they trail a little (the clamp below limits that). PSResolve blends the current color with the history (bilinear, reprojected)
// after clamping the history to the color range of the 3x3 neighbourhood of the current frame (variance clip), in a tone mapped space so bright pixels don't dominate.

#include "Bindless.hlsli"

struct TaaPush // 64 bytes (render::Renderer TaaPush)
{
    uint ring;
    uint constOffset;  // TaaConstants in the ring: curViewProj 0 (unjittered), prevViewProj 64
    uint depthTexture; // PSVelocity: scene depth
    uint current;      // PSResolve: the scene color
    float4 viewport;   // x y width height of the scene area in pixels
    uint4 textures;    // PSResolve: x = history, y = velocity, z = frame constants ring offset (PSVelocity), w = 0
    float4 params;     // PSResolve: x = feedback, y = 1 when the history is valid, zw = size of the targets
};
[[vk::push_constant]] ConstantBuffer<TaaPush> pc : register(b0);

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

float4 PSVelocity(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.textures.z;
    float4x4 invViewProj = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272)); // jittered, like the depth
    float4x4 cur = float4x4(loadFloat4(b, pc.constOffset), loadFloat4(b, pc.constOffset + 16), loadFloat4(b, pc.constOffset + 32), loadFloat4(b, pc.constOffset + 48));
    float4x4 prev = float4x4(loadFloat4(b, pc.constOffset + 64), loadFloat4(b, pc.constOffset + 80), loadFloat4(b, pc.constOffset + 96), loadFloat4(b, pc.constOffset + 112));
    int2 pix = int2(input.position.xy);
    float z = mkLoad2D(pc.depthTexture, pix, 0).r; // sky is the far plane (0): it reprojects like a very distant point
    float2 uv = (float2(pix) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 w = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0), invViewProj);
    float4 world = float4(w.xyz / w.w, 1.0);
    float4 c0 = mul(world, cur), c1 = mul(world, prev);
    float code = 0.0;
    float2 vel = 0.0;
    if (c0.w > 1.0e-5 && c1.w > 1.0e-5)
    {
        float2 uvCur = float2(c0.x / c0.w * 0.5 + 0.5, 0.5 - c0.y / c0.w * 0.5);
        float2 uvPrev = float2(c1.x / c1.w * 0.5 + 0.5, 0.5 - c1.y / c1.w * 0.5);
        vel = (uvPrev - uvCur) * pc.viewport.zw;
    }
    else
        code += 4.0;
    code += (vel.x < 0.0 ? 1.0f : 0.0f) + (vel.y < 0.0 ? 2.0f : 0.0f); // f: DXC adds unsuffixed literals as doubles, which many GPUs (Intel) lack: no pipeline on DX12
    return float4(abs(vel), code, 1.0);
}

float3 toneMap(float3 c) { return c / (1.0 + dot(c, float3(0.299, 0.587, 0.114))); }
float3 toneUnmap(float3 c) { return c / max(1.0 - dot(c, float3(0.299, 0.587, 0.114)), 1.0e-3); }

// The history read with a Catmull-Rom filter (5 bilinear reads): bilinear alone blurs a little more every frame
float3 historySharp(float2 uv, float2 size)
{
    float2 pos = uv * size;
    float2 c = floor(pos - 0.5) + 0.5;
    float2 f = pos - c;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 p0 = (c - 1.0) / size, p3 = (c + 2.0) / size, p12 = (c + w2 / w12) / size;
    float4 sum = float4(mkSample2D(pc.textures.x, g_linearClamp, float2(p12.x, p0.y)).rgb, 1.0) * (w12.x * w0.y);
    sum += float4(mkSample2D(pc.textures.x, g_linearClamp, float2(p0.x, p12.y)).rgb, 1.0) * (w0.x * w12.y);
    sum += float4(mkSample2D(pc.textures.x, g_linearClamp, p12).rgb, 1.0) * (w12.x * w12.y);
    sum += float4(mkSample2D(pc.textures.x, g_linearClamp, float2(p3.x, p12.y)).rgb, 1.0) * (w3.x * w12.y);
    sum += float4(mkSample2D(pc.textures.x, g_linearClamp, float2(p12.x, p3.y)).rgb, 1.0) * (w12.x * w3.y);
    return max(sum.rgb / sum.a, 0.0);
}

// Temporal upscaling (Upscaler::Temporal): draws the whole output area from the reduced, jittered picture (pc.viewport). Each output pixel takes this frame's samples
// by how close they landed to it and keeps the rest from the history, so over the jitter cycle every output pixel gets its own sample
float4 PSUpscale(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float4 output = loadFloat4(b, pc.constOffset + 144);
    float2 jitter = loadFloat4(b, pc.constOffset + 160).xy;
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float2 uv = (input.position.xy - output.xy) / output.zw;
    if (any(uv < 0.0) || any(uv > 1.0))
        return float4(0.0, 0.0, 0.0, 1.0);
    float2 at = uv * pc.viewport.zw; // the output pixel center in the reduced picture's pixels
    int2 nearest = int2(floor(at - jitter));
    float2 toOutput = output.zw / pc.viewport.zw;

    float3 m1 = 0.0, m2 = 0.0, cur = 0.0;
    float total = 0.0, confidence = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 k = nearest + int2(x, y);
            float3 s = toneMap(mkLoad2D(pc.current, clamp(lo + k, lo, hi), 0).rgb);
            float2 d = float2(k) + 0.5 + jitter - at;
            float w = exp(-2.29 * dot(d, d));
            float2 o = d * toOutput;
            confidence = max(confidence, exp(-2.29 * dot(o, o)));
            cur += s * w;
            total += w;
            m1 += s;
            m2 += s * s;
        }
    cur /= max(total, 1.0e-5);
    float3 mean = m1 / 9.0;
    float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    float3 boxMin = mean - 1.25 * sigma, boxMax = mean + 1.25 * sigma;

    float4 v = mkLoad2D(pc.textures.y, clamp(lo + int2(floor(at)), lo, hi), 0);
    uint code = uint(v.z + 0.5);
    float2 vel = v.xy * float2((code & 1u) ? -1.0 : 1.0, (code & 2u) ? -1.0 : 1.0) * toOutput;
    float2 histPix = input.position.xy - vel;
    if (pc.params.y < 0.5 || (code & 4u) || any(histPix < output.xy) || any(histPix > output.xy + output.zw))
        return float4(toneUnmap(cur), 1.0);
    float3 hist = toneMap(historySharp(histPix / pc.params.zw, pc.params.zw));
    float3 clamped = clamp(hist, boxMin, boxMax);
    float motion = saturate(length(vel) / 24.0);
    float alpha = max((1.0 - pc.params.x) * confidence, 0.015);
    alpha = lerp(alpha, max(alpha, 0.3), motion);
    float3 result = lerp(clamped, cur, alpha);
    return float4(toneUnmap(result), 1.0);
}

float4 PSResolve(VSOutput input) : SV_Target
{
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    int2 pix = int2(input.position.xy);
    float3 cur = mkLoad2D(pc.current, pix, 0).rgb;
    if (pc.params.y < 0.5 || any(pix < lo) || any(pix > hi))
        return float4(cur, 1.0);

    // The color range of the 3x3 neighbourhood (mean and deviation, in the tone mapped space)
    float3 m1 = 0.0, m2 = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float3 s = toneMap(mkLoad2D(pc.current, clamp(pix + int2(x, y), lo, hi), 0).rgb);
            m1 += s;
            m2 += s * s;
        }
    float3 mean = m1 / 9.0;
    float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    float3 boxMin = mean - 1.25 * sigma, boxMax = mean + 1.25 * sigma;

    float4 v = mkLoad2D(pc.textures.y, pix, 0);
    uint code = uint(v.z + 0.5);
    float2 vel = v.xy * float2((code & 1u) ? -1.0 : 1.0, (code & 2u) ? -1.0 : 1.0);
    float2 histUv = (float2(pix) + 0.5 - vel) / pc.params.zw;
    float feedback = pc.params.x;
    float2 histPix = histUv * pc.params.zw;
    if ((code & 4u) || any(histPix < float2(lo)) || any(histPix > float2(hi) + 1.0))
        return float4(cur, 1.0); // the history point is off screen
    float3 hist = toneMap(mkSample2D(pc.textures.x, g_linearClamp, histUv).rgb);
    float3 clamped = clamp(hist, boxMin, boxMax);
    // Faster motion trusts the history less (its bilinear lookup blurs), and a history that needed a hard clamp counts for less too
    float motion = saturate(length(vel) / 24.0);
    float clipAmount = saturate(length(hist - clamped) / (length(sigma) + 0.02));
    float blend = feedback * (1.0 - 0.5 * motion) * (1.0 - 0.5 * clipAmount);
    float3 result = lerp(toneMap(cur), clamped, blend);
    return float4(toneUnmap(result), 1.0);
}
