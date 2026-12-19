// Screen-space ambient occlusion (Renderer::setAmbientOcclusion). Four draws inside the scene pass of the main view, after opaque 3D and before decals,
// sprites and particles, reading the depth the scene pass keeps (like decals): occlusion at half resolution (PSAo), two depth-aware blurs (PSBlur),
// then PSComposite darkens the HDR scene color where it was occluded (premultiplied blend with black = multiply). It darkens direct light too:
// a stylised look, not a physical one (docs/DECISIONS.md "Ambient occlusion").
// PSAo is a normal-oriented hemisphere estimator (Alchemy style): 4-16 taps (default 8) in a screen-space disc, rotated per pixel by interleaved gradient noise, each tap
// rebuilt to a world position; a tap counts by how much it rises above the surface plane (angle to the normal) and fades out at the world radius.
// The normal comes from the depth neighbours (the smaller difference per axis, so edges don't fold). The occlusion targets hold the occlusion only (not visibility, and not the view depth: R11G11B10F has a 6-bit mantissa, which put bands on flat floors both ways; the blur reads the depth itself).

#include "Bindless.hlsli"

struct SsaoPush // 64 bytes (render::Renderer SsaoPush)
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): viewProj 0, cameraPos 64, invViewProj 224
    uint depthTexture; // scene depth (g_textures index)
    uint source;       // PSBlur / PSComposite: the occlusion target to read
    float4 viewport;   // x y width height of the scene depth's viewport in pixels
    float4 params;     // world radius, strength, bias, taps
    float2 aoSize;     // size of the occlusion targets (half of the scene target)
    float2 blurDir;    // PSBlur: step in texels (1,0) or (0,1)
};
[[vk::push_constant]] ConstantBuffer<SsaoPush> pc : register(b0);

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

static const float kSkyDepth = 60000.0; // "view depth" stored for pixels with no geometry (half float range)

float4x4 loadViewProj()
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    return float4x4(loadFloat4(b, f), loadFloat4(b, f + 16), loadFloat4(b, f + 32), loadFloat4(b, f + 48));
}

float3 worldAt(float4x4 invViewProj, int2 pix, float z)
{
    float2 uv = (float2(pix) + 0.5 - pc.viewport.xy) / pc.viewport.zw;
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float4 w = mul(clip, invViewProj);
    return w.xyz / w.w;
}

// The world position next to P (sky: far away, so the other side of an axis wins when picking the smaller difference)
float3 neighbour(float4x4 invViewProj, int2 pix, int2 lo, int2 hi, float3 p)
{
    pix = clamp(pix, lo, hi);
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    return z <= 0.0 ? p + float3(1.0e4, 1.0e4, 1.0e4) : worldAt(invViewProj, pix, z);
}

float interleavedGradientNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float4 PSAo(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 invViewProj = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272));
    float4x4 viewProj = loadViewProj();
    float3 cameraPos = loadFloat4(b, f + 64).xyz;
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;

    int2 pix = int2(input.position.xy) * 2 + 1; // the scene pixel this half resolution texel stands for
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    if (any(pix < lo) || any(pix > hi)) return none;
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    if (z <= 0.0) return none; // sky (reversed-Z: far is 0)
    float3 p = worldAt(invViewProj, pix, z);
    float viewDepth = dot(p, float3(viewProj[0][3], viewProj[1][3], viewProj[2][3])) + viewProj[3][3];

    float radius = pc.params.x;
    float p11 = length(float3(viewProj[0][1], viewProj[1][1], viewProj[2][1])); // projection y scale
    float pixelRadius = radius * p11 * 0.5 * pc.viewport.w / max(viewDepth, 0.01);
    if (pixelRadius < 1.5) return float4(0.0, 0.0, 0.0, 1.0); // too small to see
    pixelRadius = min(pixelRadius, pc.viewport.w * 0.15);

    float3 pr = neighbour(invViewProj, pix + int2(1, 0), lo, hi, p), pl = neighbour(invViewProj, pix - int2(1, 0), lo, hi, p);
    float3 pd = neighbour(invViewProj, pix + int2(0, 1), lo, hi, p), pu = neighbour(invViewProj, pix - int2(0, 1), lo, hi, p);
    float3 dx = dot(pr - p, pr - p) < dot(p - pl, p - pl) ? pr - p : p - pl;
    float3 dy = dot(pd - p, pd - p) < dot(p - pu, p - pu) ? pd - p : p - pu;
    float3 n = normalize(cross(dx, dy));
    if (dot(n, cameraPos - p) < 0.0) n = -n;

    int taps = clamp(int(pc.params.w), 1, 32);
    float rotation = interleavedGradientNoise(input.position.xy) * 6.2831853;
    float occlusion = 0.0;
    for (int i = 0; i < taps; ++i)
    {
        float angle = rotation + float(i) * 2.3999632; // golden angle
        float reach = sqrt((float(i) + 0.5) / float(taps)) * pixelRadius;
        int2 sp = clamp(pix + int2(round(float2(cos(angle), sin(angle)) * reach)), lo, hi);
        float sz = mkLoad2D(pc.depthTexture, sp, 0).r;
        if (sz <= 0.0) continue;
        float3 v = worldAt(invViewProj, sp, sz) - p;
        float d2 = dot(v, v);
        float rising = saturate(dot(n, v) * rsqrt(d2 + 1.0e-8) - pc.params.z);
        occlusion += rising * saturate(1.0 - d2 / (radius * radius));
    }
    return float4(saturate(pc.params.y * 4.0 * occlusion / float(taps)), 0.0, 0.0, 1.0);
}

// PSGtao: ground truth AO (Jimenez et al. 2016), the horizon based alternative to PSAo (Renderer::setAmbientOcclusion gtao = true). Two slices through the pixel
// (rotated per pixel), each searched for its highest horizon on both sides; the visible arc between the two horizons, cosine weighted around the normal projected into
// the slice, is the visibility. Unlike the hemisphere estimator it has no angular bias and is energy correct, so flat walls stay clean and creases get the right shape.
// Samples are spread over both sides and both slices (taps / 4 per side). The horizon of a tap fades to "open" with its distance, so thin occluders far off don't count.
float4 PSGtao(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 invViewProj = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272));
    float4x4 viewProj = loadViewProj();
    float3 cameraPos = loadFloat4(b, f + 64).xyz;
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;

    int2 pix = int2(input.position.xy) * 2 + 1;
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    if (any(pix < lo) || any(pix > hi)) return none;
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    if (z <= 0.0) return none;
    float3 p = worldAt(invViewProj, pix, z);
    float viewDepth = dot(p, float3(viewProj[0][3], viewProj[1][3], viewProj[2][3])) + viewProj[3][3];

    float radius = pc.params.x;
    float p11 = length(float3(viewProj[0][1], viewProj[1][1], viewProj[2][1]));
    float pixelRadius = radius * p11 * 0.5 * pc.viewport.w / max(viewDepth, 0.01);
    if (pixelRadius < 1.5) return none;
    pixelRadius = min(pixelRadius, pc.viewport.w * 0.15);

    float3 pr = neighbour(invViewProj, pix + int2(1, 0), lo, hi, p), pl = neighbour(invViewProj, pix - int2(1, 0), lo, hi, p);
    float3 pd = neighbour(invViewProj, pix + int2(0, 1), lo, hi, p), pu = neighbour(invViewProj, pix - int2(0, 1), lo, hi, p);
    // at the border the clamped neighbour is the pixel itself (a zero tangent): take the other side there
    float3 dx = (dot(pr - p, pr - p) < dot(p - pl, p - pl) && pix.x < hi.x) || pix.x <= lo.x ? pr - p : p - pl;
    float3 dy = (dot(pd - p, pd - p) < dot(p - pu, p - pu) && pix.y < hi.y) || pix.y <= lo.y ? pd - p : p - pu;
    if (dot(cross(dx, dy), cross(dx, dy)) < 1.0e-14) return none;
    float3 n = normalize(cross(dx, dy));
    float3 v = normalize(cameraPos - p);
    if (dot(n, v) < 0.0) n = -n;

    // The world directions of a step right and a step down on the screen (a pixel offset (a, b) moves along right * a + down * b)
    float3 right, down;
    float3 c0 = worldAt(invViewProj, pix, z), c1 = worldAt(invViewProj, pix + int2(8, 0), z), c2 = worldAt(invViewProj, pix + int2(0, 8), z);
    right = normalize(c1 - c0);
    down = normalize(c2 - c0);

    int steps = clamp(int(pc.params.w) / 4, 1, 8);
    float noiseA = interleavedGradientNoise(input.position.xy);
    float noiseB = frac(interleavedGradientNoise(input.position.xy + 17.0) * 7.0 + noiseA);
    float visibility = 0.0;
    [unroll]
    for (int slice = 0; slice < 2; ++slice)
    {
        float phi = (float(slice) + noiseA) * 1.5707963; // slices over half a turn: each is searched on both sides
        float2 dir2 = float2(cos(phi), sin(phi));
        float3 dir3 = right * dir2.x + down * dir2.y;
        float3 axis = normalize(cross(dir3, v));
        float3 orth = dir3 - dot(dir3, v) * v;
        float3 projN = n - axis * dot(n, axis);
        float projLen = length(projN);
        float cosN = saturate(dot(projN, v) / max(projLen, 1.0e-4));
        float sgn = dot(orth, projN) < 0.0 ? -1.0 : 1.0;
        float nAngle = sgn * acos(cosN);
        float horizon[2] = {-1.0, -1.0}; // cosine of the horizon angle on the side -dir (0) and +dir (1)
        [unroll]
        for (int side = 0; side < 2; ++side)
        {
            float sideSign = side == 0 ? -1.0 : 1.0;
            for (int s = 0; s < steps; ++s)
            {
                float t = (float(s) + noiseB) / float(steps);
                float reach = max(t * t * pixelRadius, 1.0 + float(s));
                int2 sp = clamp(pix + int2(round(dir2 * (sideSign * reach))), lo, hi);
                float sz = mkLoad2D(pc.depthTexture, sp, 0).r;
                if (sz <= 0.0) continue;
                float3 sv = worldAt(invViewProj, sp, sz) - p;
                float d2 = dot(sv, sv);
                float shc = dot(sv, v) * rsqrt(d2 + 1.0e-8) - 0.1 * pc.params.z * 10.0 * 0.5; // a bias (params.z, 0.1): depth noise must not raise the horizon of a flat floor
                float fall = saturate(1.0 - d2 / (radius * radius));
                horizon[side] = max(horizon[side], lerp(-1.0, shc, fall));
            }
        }
        float h0 = -acos(clamp(horizon[0], -1.0, 1.0)); // the side -dir lies at negative angles
        float h1 = acos(clamp(horizon[1], -1.0, 1.0));
        h0 = nAngle + max(h0 - nAngle, -1.5707963);
        h1 = nAngle + min(h1 - nAngle, 1.5707963);
        float sinN = sin(nAngle);
        float arc = (cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - nAngle)) + (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - nAngle));
        visibility += projLen * 0.25 * arc;
    }
    visibility *= 0.5; // two slices
    // a dead zone of 5%: the depth noise of a flat floor leaves up to that much occlusion on it
    return float4(saturate((1.0 - saturate(visibility) - 0.05) * pc.params.y * 2.6), 0.0, 0.0, 1.0);
}

// The scene's view depth for the texel of a half resolution target (read from the depth itself: the targets are R11G11B10F, too coarse to carry it)
float depthOf(float4 params, int2 texel)
{
    int2 lo = int2(pc.viewport.xy);
    int2 hi = int2(pc.viewport.xy + pc.viewport.zw) - 1;
    float z = mkLoad2D(pc.depthTexture, clamp(texel * 2 + 1, lo, hi), 0).r;
    return z <= 0.0 ? kSkyDepth : (params.w > 0.5 ? params.y / (z - params.x) : -z * params.z); // Forward.hlsl depthParams
}

// 7 taps along blurDir, weighted by distance and by how close each tap's view depth is (so occlusion doesn't bleed over edges)
float4 PSBlur(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float4 depthParams = loadFloat4(b, pc.frameOffset + 672);
    int2 size = int2(pc.aoSize);
    int2 p = int2(input.position.xy);
    int2 dir = int2(pc.blurDir);
    float centerDepth = depthOf(depthParams, p);
    float tolerance = 0.03 * centerDepth + 0.01;
    float sum = mkLoad2D(pc.source, p, 0).r * 0.25, weights = 0.25;
    static const float kernel[3] = {0.2, 0.15, 0.1};
    [unroll]
    for (int k = 1; k <= 3; ++k)
    {
        [unroll]
        for (int side = -1; side <= 1; side += 2)
        {
            int2 q = clamp(p + dir * (k * side), int2(0, 0), size - 1);
            float w = kernel[k - 1] * exp(-abs(depthOf(depthParams, q) - centerDepth) / tolerance);
            sum += mkLoad2D(pc.source, q, 0).r * w;
            weights += w;
        }
    }
    return float4(sum / weights, 0.0, 0.0, 1.0);
}

// Premultiplied blend: black with alpha = occlusion leaves scene * (1 - alpha) = scene * visibility
float4 PSComposite(VSOutput input) : SV_Target
{
    float2 uv = input.position.xy / (pc.aoSize * 2.0);
    return float4(0.0, 0.0, 0.0, mkSample2D(pc.source, g_linearClamp, uv).r);
}
