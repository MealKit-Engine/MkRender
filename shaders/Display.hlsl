// HDR output (Renderer::setHdrOutput): the last pass turns the canvas everything was drawn to (post, UI, debug UI) into what the display takes.
// The canvas holds extended sRGB values: 1 = paper white, more = highlights, the curve going on past 1. Nothing here changes the picture's look but
// the display's limits. Also makes the ordinary 8-bit picture of a screenshot.
#include "Bindless.hlsli"

struct DisplayPush // 32 bytes (render::Renderer DisplayPush)
{
    uint source;     // g_textures[] index of the canvas
    uint mode;       // 0 the 8-bit picture, 1 HDR10 (BT.2020, PQ), 2 scRGB (linear, 1 = 80 nits)
    float2 texel;    // 1 / its size
    float paperWhite; // nits of a canvas value of 1
    float peak;       // the brightest the display shows, nits
    float seed;       // of the dither
    float pad;
};
[[vk::push_constant]] ConstantBuffer<DisplayPush> pc : register(b0);

float4 VSMain(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 fromSrgb(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4));
}

float3 pq(float3 nits) // SMPTE ST 2084
{
    float3 y = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}

float hash12(float2 p) // Dave Hoskins hash without sine, MIT (Post.hlsl)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float4 PSMain(float4 position : SV_Position) : SV_Target
{
    float3 c = max(mkSampleLevel2D(pc.source, g_linearClamp, position.xy * pc.texel, 0).rgb, 0.0); // blends may leave less than nothing over highlights
    if (pc.mode == 0) return float4(saturate(c), 1.0);
    float3 nits = fromSrgb(c) * pc.paperWhite;
    float most = max(nits.r, max(nits.g, nits.b));
    if (most > pc.peak) nits *= pc.peak / most; // keeps the hue
    if (pc.mode == 2) return float4(nits / 80.0, 1.0);
    const float3x3 toBt2020 = float3x3(0.627404, 0.329283, 0.043313, 0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595);
    float3 code = pq(mul(toBt2020, nits));
    return float4(saturate(code + (hash12(position.xy + pc.seed * 61.0) - 0.5) / 1023.0), 1.0); // 10 bits
}
