// Volumetric fog (Renderer::setVolumetricFog), froxel style. The RHI has no 3D textures, so the volume (kColumnsX x kColumnsY columns across the scene viewport, kSlices
// depth slices spaced exponentially: slice 0 ends at kNear, the last at maxDistance) lives in a 2D atlas: slice k is the tile at (k % kAtlasCols, k / kAtlasCols), one texel per column.
// CSMain (compute, one thread per column, before the scene pass like the Forward+ cull; the shadow maps are drawn by then) marches the column front to back. At each slice's
// middle (jittered a little per column) it finds the density (uniform, thinning with height by exp(-falloff * (y - base))), the light scattered toward the camera (the sun
// through its shadow cascades and a Henyey-Greenstein phase, a sky ambient term, and the point and spot lights of the light table without their shadows) and accumulates
// scatter and transmittance. Slice k stores the integral from the camera to the END of slice k: rgb = light scattered in, a = transmittance left.
// PSApply (a fullscreen draw after the opaque 3D, inside a depth read) looks that up at each pixel's view depth (bilinear across columns, linear between the two slice
// ends around it, sky counts as maxDistance) and blends over the scene: scene * transmittance + scatter, as a premultiplied (scatter, 1 - transmittance) output.

#include "Compute.hlsli"

static const uint kColumnsX = 160;
static const uint kColumnsY = 90;
static const uint kSlices = 32;
static const uint kAtlasCols = 8;
static const float kNear = 0.5;

struct FogPush // 64 bytes (render::Renderer FogPush)
{
    uint ring;
    uint frameOffset;  // FrameConstants (Forward.hlsl)
    uint atlas;        // CSMain: storage texture index; PSApply: g_textures index of the atlas
    uint depthTexture; // PSApply: scene depth
    float4 viewport;   // PSApply: x y width height of the scene area in pixels. CSMain: frame counter in x
    float4 params;     // density (1/m), anisotropy g, max distance (m), height falloff (1/m)
    float4 params2;    // ambient amount, base height (world y), intensity, 0
};
[[vk::push_constant]] ConstantBuffer<FogPush> pc : register(b0);

float4x4 loadMatrix(ByteAddressBuffer b, uint o)
{
    return float4x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32), loadFloat4(b, o + 48));
}

float sliceEnd(uint k) // distance (view depth) at the end of slice k: slice 0 reaches kNear, the last one maxDistance
{
    return kNear * pow(pc.params.z / kNear, float(k) / float(kSlices - 1));
}

float hgPhase(float cosTheta, float g) // Henyey-Greenstein times 4 pi (1 = isotropic)
{
    float g2 = g * g;
    return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-3), 1.5);
}

// The sun's shadow cascade lookup of Forward.hlsl sunShadow, without the soft edge (one filtered tap). 1 = lit
float sunVisibility(ByteAddressBuffer b, float3 p, float viewDepth)
{
    uint4 shadow = b.Load4(pc.frameOffset + 656);
    if (shadow.y == 0)
        return 1.0;
    float4 splits = loadFloat4(b, pc.frameOffset + 640);
    if (viewDepth >= splits.y)
        return 1.0;
    uint c = (viewDepth < splits.x || shadow.y == 1) ? 0 : 1;
    if (c == 1 && shadow.y > 2) // FrameConstants::shadowFar: where cascades 1 and 2 end
    {
        float4 far = loadFloat4(b, pc.frameOffset + 1008);
        if (viewDepth >= far.x)
            c = (viewDepth < far.y || shadow.y == 3) ? 2 : 3;
    }
    float4x4 m = loadMatrix(b, pc.frameOffset + (c < 2 ? 496 + c * 64 : 880 + (c - 2) * 64));
    float4 clip = mul(float4(p, 1.0), m);
    float2 uv = clip.xy * float2(0.5, -0.5) + 0.5;
    float size = float(shadow.z);
    if (any(uv < 1.0 / size) || any(uv > 1.0 - 1.0 / size))
        return 1.0;
    float2 dims = float2(size * float(min(shadow.y, 2u)), size * float((shadow.y + 1u) / 2u));
    float2 texel = (uv + float2(float(c & 1u), float(c >> 1u))) * size - 0.5;
    float2 base = floor(texel), w = texel - base;
    float4 s = mkShadowGather(shadow.x, (base + 1.0) / dims, clip.z + 0.0004); // (0,1) (1,1) (1,0) (0,0)
    float lit = lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
    return lerp(1.0, lit, saturate((splits.y - viewDepth) / (splits.y * 0.1)));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kColumnsX || id.y >= kColumnsY)
        return;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float3 camPos = loadFloat3(b, pc.frameOffset + 64);
    float3 sunDir = loadFloat3(b, pc.frameOffset + 80);
    float3 sunColor = loadFloat3(b, pc.frameOffset + 96);
    float3 skyColor = loadFloat3(b, pc.frameOffset + 112);
    float3 forward = loadFloat3(b, pc.frameOffset + 624);
    uint4 lights = b.Load4(pc.frameOffset + 480);
    float4x4 inv = loadMatrix(b, pc.frameOffset + 224);

    // The column's ray: through the center of its screen cell, scaled so its forward component is 1 (a step dz along it moves dz in view depth)
    float2 ndc = (float2(id.xy) + 0.5) / float2(kColumnsX, kColumnsY) * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float4 far = mul(float4(ndc, 1e-4, 1.0), inv);
    float3 dir = far.xyz / far.w - camPos;
    dir /= max(dot(dir, forward), 1e-4);
    float rayLength = length(dir);
    float3 viewDir = normalize(dir);
    float phase = hgPhase(dot(viewDir, sunDir), pc.params.y);

    float jitter = frac(52.9829189 * frac(dot(float2(id.xy) + pc.viewport.x * 17.0, float2(0.06711056, 0.00583715)))) - 0.5;
    float3 scatter = 0.0;
    float transmittance = 1.0;
    float previous = 0.0;
    uint lightCount = min(lights.y, 32u);
    [loop]
    for (uint k = 0; k < kSlices; ++k)
    {
        float end = sliceEnd(k);
        float dz = end - previous;
        float z = previous + dz * (0.5 + jitter * 0.5);
        float3 p = camPos + dir * z;
        float density = pc.params.x * exp(clamp(-pc.params.w * (p.y - pc.params2.y), -20.0, 8.0));
        if (density > 1e-6)
        {
            float3 light = skyColor * pc.params2.x + sunColor * (sunVisibility(b, p, z) * phase);
            [loop]
            for (uint i = 0; i < lightCount; ++i)
            {
                uint o = lights.x + i * 64;
                float4 pr = loadFloat4(b, o);
                float3 toLight = pr.xyz - p;
                float d2 = dot(toLight, toLight);
                float window = saturate(1.0 - (d2 * d2) / (pr.w * pr.w * pr.w * pr.w));
                float atten = window * window / (d2 + 1.0);
                if (atten <= 0.0)
                    continue;
                uint cone = b.Load(o + 44);
                if (cone != 0u)
                {
                    float3 l = toLight * rsqrt(max(d2, 1e-8));
                    float cosOuter = float(cone & 0xFFFFu) / 65535.0, cosInner = float(cone >> 16) / 65535.0;
                    float s = saturate((dot(-l, loadFloat3(b, o + 32)) - cosOuter) / max(cosInner - cosOuter, 1e-3));
                    atten *= s * s;
                }
                light += loadFloat3(b, o + 16) * atten;
            }
            float segment = dz * rayLength; // meters along the ray
            float step = exp(-density * segment);
            scatter += transmittance * light * (1.0 - step);
            transmittance *= step;
        }
        previous = end;
        uint2 texel = uint2(k % kAtlasCols, k / kAtlasCols) * uint2(kColumnsX, kColumnsY) + id.xy;
        mkRwStore2D(pc.atlas, texel, float4(scatter, transmittance));
    }
}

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

// The integral from the camera to the end of slice s at a column position (bilinear across columns of that tile)
float4 sliceAt(uint s, float2 col)
{
    int2 origin = int2(s % kAtlasCols, s / kAtlasCols) * int2(kColumnsX, kColumnsY);
    float2 c = clamp(col - 0.5, 0.0, float2(kColumnsX - 1, kColumnsY - 1));
    int2 c0 = int2(floor(c));
    int2 c1 = min(c0 + 1, int2(kColumnsX - 1, kColumnsY - 1));
    float2 w = c - float2(c0);
    float4 a = lerp(mkLoad2D(pc.atlas, origin + c0, 0), mkLoad2D(pc.atlas, origin + int2(c1.x, c0.y), 0), w.x);
    float4 d = lerp(mkLoad2D(pc.atlas, origin + int2(c0.x, c1.y), 0), mkLoad2D(pc.atlas, origin + c1, 0), w.x);
    return lerp(a, d, w.y);
}

float4 PSApply(VSOutput input) : SV_Target
{
    int2 pix = int2(input.position.xy);
    float4 dp = loadFloat4(mkBuffer(pc.ring), pc.frameOffset + 672); // Forward.hlsl depthParams
    float z = mkLoad2D(pc.depthTexture, pix, 0).r;
    float maxDist = pc.params.z;
    float depth = z <= 0.0 ? maxDist : (dp.w > 0.5 ? dp.y / (z - dp.x) : -z * dp.z);
    depth = clamp(depth, 0.0, maxDist);
    float2 uv = (input.position.xy - pc.viewport.xy) / pc.viewport.zw;
    float2 col = uv * float2(kColumnsX, kColumnsY);
    float4 v;
    if (depth <= kNear) // the first slice reaches kNear: interpolate from the camera
        v = lerp(float4(0, 0, 0, 1), sliceAt(0, col), depth / kNear);
    else
    {
        float sf = log(depth / kNear) / log(maxDist / kNear) * float(kSlices - 1);
        uint k0 = min(uint(floor(sf)), kSlices - 1);
        uint k1 = min(k0 + 1, kSlices - 1);
        v = lerp(sliceAt(k0, col), sliceAt(k1, col), k0 == k1 ? 0.0 : frac(sf));
    }
    return float4(v.rgb * pc.params2.z, 1.0 - v.a);
}
