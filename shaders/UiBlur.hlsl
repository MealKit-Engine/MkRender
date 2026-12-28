// The blur of the 2D UI (mkui "blur" and "backdropBlur", Renderer::drawUi): the area is halved until the blur is a few pixels wide, then blurred
// across and down. Premultiplied colors. What lies outside the area doesn't count, so the screen's edges don't darken.
#include "Bindless.hlsli"

struct BlurPush // 48 bytes (render::Renderer UiBlurPush)
{
    float4 area;  // of the source, texture coordinates: min xy, max xy
    float2 scale; // target pixels -> source coordinates
    float2 step;  // one source texel along the blur
    uint source;  // g_textures[] index
    float sigma;  // source texels
    float2 pad;
};
[[vk::push_constant]] ConstantBuffer<BlurPush> pc : register(b0);

float4 VSMain(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PSHalf(float4 position : SV_Position) : SV_Target // the middle of the source's 2x2
{
    return mkSampleLevel2D(pc.source, g_linearClamp, clamp(position.xy * pc.scale, pc.area.xy, pc.area.zw), 0);
}

float4 PSBlur(float4 position : SV_Position) : SV_Target
{
    float2 uv = position.xy * pc.scale;
    float4 sum = 0.0;
    float weight = 0.0;
    int reach = min(int(ceil(pc.sigma * 3.0)), 15);
    [loop] for (int i = -reach; i <= reach; ++i)
    {
        float2 at = uv + pc.step * float(i);
        if (any(at < pc.area.xy) || any(at > pc.area.zw)) continue;
        float w = exp(-0.5 * float(i * i) / max(pc.sigma * pc.sigma, 1e-4));
        sum += mkSampleLevel2D(pc.source, g_linearClamp, at, 0) * w;
        weight += w;
    }
    return sum / max(weight, 1e-4);
}
