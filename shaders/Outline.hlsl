// Edge-detect outline (Renderer::setEdgeOutline). One fullscreen draw inside the main view's scene pass, after opaque 3D (and ambient occlusion and light shafts)
// and before decals, sprites and particles, reading the depth the scene pass keeps (like decals): it draws ink over the pixel that is NEAREST at a depth edge, so
// object silhouettes against the sky or farther objects and the creases of convex corners get a line, and flat surfaces never do, however steeply they are seen.
// The edge measure is the second difference of the view depth across a pixel (neighbors left + right - 2 center, four directions), in units of what a plane facing
// the camera would change per pixel: zero on any plane, large where the surface bends or ends. Inner lines on convex creases and silhouettes only (a concave crease
// has the center farthest, so it gets none). Output is premultiplied ink (ink * a, a): the scene shows through with 1 - a.

#include "Bindless.hlsli"

struct OutlinePush // 64 bytes (render::Renderer OutlinePush)
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): viewProj 0, depthParams 672
    uint depthTexture;
    uint pad;
    float4 viewport; // x y width height of the scene depth's viewport in pixels
    float4 color;    // ink rgb (linear), opacity
    float4 params;   // x = width in pixels (taps this far from the center), y = threshold (slope change that starts a line), z, w = 0
};
[[vk::push_constant]] ConstantBuffer<OutlinePush> pc : register(b0);

static const float kSkyDepth = 60000.0; // "view depth" for pixels with no geometry (as in Ssao.hlsl)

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

float viewDepthAt(float4 dp, int2 texel)
{
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float z = mkLoad2D(pc.depthTexture, clamp(texel, lo, hi), 0).r;
    return z <= 0.0 ? kSkyDepth : (dp.w > 0.5 ? dp.y / (z - dp.x) : -z * dp.z); // Forward.hlsl depthParams
}

float4 PSMain(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float4 dp = loadFloat4(b, pc.frameOffset + 672);
    int2 p = int2(input.position.xy);
    int w = max(int(pc.params.x + 0.5), 1);
    int2 lo = int2(pc.viewport.xy), hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    if (any(p - w < lo) || any(p + w > hi))
        return float4(0.0, 0.0, 0.0, 0.0); // the taps would leave the picture (clamped ones read a fake edge along the border)
    float c = viewDepthAt(dp, p);
    if (c >= kSkyDepth)
        return float4(0.0, 0.0, 0.0, 0.0); // sky: the line goes on the nearer side
    // What a plane facing the camera changes per pixel step: perspective grows with the depth, orthographic does not
    float p11 = length(float3(loadFloat4(b, pc.frameOffset + 0).y, loadFloat4(b, pc.frameOffset + 16).y, loadFloat4(b, pc.frameOffset + 32).y));
    float footprint = 2.0 * (dp.w > 0.5 ? c : 1.0) / (max(p11, 1e-6) * pc.viewport.w) * float(w);
    int2 d[4] = {int2(w, 0), int2(0, w), int2(w, w), int2(w, -w)};
    float edge = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float s = viewDepthAt(dp, p + d[i]) + viewDepthAt(dp, p - d[i]) - 2.0 * c;
        edge = max(edge, s);
    }
    float t = edge / max(footprint, 1e-6);
    float a = smoothstep(pc.params.y, pc.params.y * 2.0, t) * pc.color.a;
    return float4(pc.color.rgb * a, a);
}
