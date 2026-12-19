// Sun light shafts (Renderer::setLightShafts). Two draws inside the main view's scene pass, after opaque 3D and before decals, sprites and particles, reading
// the depth the scene pass keeps (like decals and ambient occlusion): PSMarch walks from each quarter resolution texel toward the sun's screen position and
// adds up how much of the way is sky (depth 0: reversed-Z far), fading with the distance walked; PSComposite adds that, tinted by the sun color, into the HDR
// scene. Objects between the camera and the sun cut shafts into the sky glow. No shaft is drawn when the sun is behind the camera, and it fades out as the
// sun leaves the screen. The march jitters its start per pixel (interleaved gradient noise), so the 24 steps leave fine noise instead of bands.

#include "Bindless.hlsli"

struct ShaftPush // 64 bytes (render::Renderer ShaftPush)
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): sunColor 96
    uint depthTexture; // scene depth (g_textures index)
    uint source;       // PSComposite: the shaft target
    float4 viewport;   // x y width height of the scene depth's viewport in pixels
    float4 params;     // sun screen position (0..1 across the viewport, may be outside), intensity, length (fraction of the way to the sun)
    float2 targetSize; // size of the shaft target
    float2 fade;       // x = 0..1 (sun behind the camera or far off screen = 0)
};
[[vk::push_constant]] ConstantBuffer<ShaftPush> pc : register(b0);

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

float4 PSMarch(VSOutput input) : SV_Target
{
    static const int kSteps = 24;
    float2 uv = input.position.xy / pc.targetSize;
    float2 toSun = pc.params.xy - uv;
    float2 step = toSun * pc.params.w / float(kSteps);
    float2 p = uv + step * interleavedGradientNoise(input.position.xy);
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float sum = 0.0, weight = 1.0;
    [loop]
    for (int i = 0; i < kSteps; ++i)
    {
        int2 pix = int2(pc.viewport.xy + p * pc.viewport.zw);
        if (all(pix >= lo) && all(pix <= hi) && mkLoad2D(pc.depthTexture, pix, 0).r <= 0.0)
            sum += weight;
        weight *= 0.93;
        p += step;
    }
    // Glow concentrated around the sun: fades with the distance from this pixel to the sun (in height units)
    float2 aspect = float2(pc.viewport.z / pc.viewport.w, 1.0);
    float closeness = saturate(1.0 - length(toSun * aspect) * 0.6);
    return float4(sum * 0.0848 * closeness * closeness * pc.fade.x, 0.0, 0.0, 1.0); // 0.0848 = 1 / the sum of 0.93^i over the 24 steps
}

// Additive: black + sun color in rgb, alpha 0 leaves the scene as is under the premultiplied blend
float4 PSComposite(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float3 sunColor = loadFloat4(b, pc.frameOffset + 96).rgb;
    float2 uv = (input.position.xy - pc.viewport.xy) / pc.viewport.zw;
    float shaft = mkSample2D(pc.source, g_linearClamp, uv).r;
    return float4(sunColor * (shaft * pc.params.z), 0.0);
}
