// Post-processing (docs/DECISIONS.md 2026-10-27 "Post-processing"): the scene is drawn to an HDR target (R11G11B10F, linear),
// only bloom uses a half-res dual filter chain (PSBloomDown halves each step → PSBloomUp comes back with additive blend), and everything else is one uber pass (PSUber)
// writing sRGB values to the back buffer (or Ldr target): FXAA → chromatic aberration → exposure + bloom → AgX tone mapping (or the neutral curve) → color grading LUT → vignette → grain.
// Integrated graphics are bandwidth-bound, so effects don't bounce between targets. One fullscreen triangle (no vertex buffer).
//
// Read coordinates: the scene is in the HDR target at viewport (editor scene view) pixels × dynamic resolution scale (sceneSize.zw maps output pixels to that uv). Shaders read via SV_Position (target pixels),
// and areas outside (not cleared) are clipped with rect so they don't bleed.

#include "Bindless.hlsli"

struct PostPush // 48 bytes (render::Renderer PostPush)
{
    uint ring;        // upload ring (g_buffers index)
    uint constOffset; // PostConstants ring offset (PSUber)
    uint source;      // texture to read (g_textures index): lower step / scene
    uint first;       // PSBloomDown: 1 = first from the scene (only light over the threshold)
    float4 rect;      // valid uv region of the source texture (min xy, max xy)
    float2 texel;     // texel size of the source texture (1 / size)
    float2 scale;     // target pixels → source texture uv (1 / target size, between chain steps of different sizes)
};
[[vk::push_constant]] ConstantBuffer<PostPush> g_push : register(b0);

// PostConstants in the upload ring (same layout as render::Renderer, 112 bytes)
struct PostConstants
{
    float4 exposure;  // exposure scale (2^EV × brightness setting), bloom strength, vignette strength, vignette softness
    float4 effects;   // grain strength, chromatic aberration strength (fraction of screen width), grain time, sharpening (dynamic resolution)
    uint4 textures;   // top of the bloom chain (0xFFFFFFFF = no bloom), LUT (32³ strip, 0xFFFFFFFF = none), flags, ring offset of the distortion block (0xFFFFFFFF = none)
    float4 bloom;     // bloom color (rgb, linear multiply), threshold
    float4 region;    // scene region uv (min xy, max xy): vignette/chromatic aberration center
    float4 sceneSize; // scene target size (pixels), scale / size (output pixels → scene uv, scale < 1 with dynamic resolution)
    float4 display;   // HDR output: the brightest highlight as a multiple of paper white (0 = ordinary output, values stay in 0..1),
                      // automatic exposure: g_buffers index and byte offset of the view's scale (kPostAutoExposure), 0
};

static const uint kPostToneMap = 1u;   // when off, linear values are only clamped (reflection probe baking, view modes)
static const uint kPostFxaa = 2u;
static const uint kPostDither = 4u;    // reduce 8-bit banding (when tone mapping)
static const uint kPostSharpen = 8u;   // drawn at reduced dynamic resolution: contrast adaptive sharpening after upscaling
static const uint kPostPunchy = 16u;   // AgX "Punchy" look (the base look is flat and pale)
static const uint kPostAutoExposure = 32u; // the exposure scale is also multiplied by what AutoExposure.hlsl wrote
static const uint kPostEdgeUpscale = 64u;  // reduced picture stretched along its edges (Upscaler::Edge)
static const uint kPostNeutral = 128u;     // with kPostToneMap: colors up to 1 stay as they are instead of AgX
static const uint kNoTex = 0xFFFFFFFFu;

PostConstants loadPost()
{
    ByteAddressBuffer b = mkBuffer(g_push.ring);
    uint o = g_push.constOffset;
    PostConstants c;
    c.exposure = loadFloat4(b, o);
    c.effects = loadFloat4(b, o + 16);
    c.textures = b.Load4(o + 32);
    c.bloom = loadFloat4(b, o + 48);
    c.region = loadFloat4(b, o + 64);
    c.sceneSize = loadFloat4(b, o + 80);
    c.display = loadFloat4(b, o + 96);
    return c;
}

// The automatic exposure's factor, 1 when it is off
float autoExposureScale(PostConstants post)
{
#if MKRHI_WEBGPU
    return 1.0; // not there (Renderer::autoExposureSupported)
#else
    return (post.textures.z & kPostAutoExposure) != 0 ? asfloat(mkBufferLoad(uint(post.display.y), uint(post.display.z))) : 1.0;
#endif
}

struct PostVSOut
{
    float4 position : SV_Position;
};

PostVSOut VSMain(uint id : SV_VertexID)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    PostVSOut o;
    o.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 sampleSource(float2 uv)
{
    uv = clamp(uv, g_push.rect.xy + g_push.texel * 0.5, g_push.rect.zw - g_push.texel * 0.5);
    return mkSampleLevel2D(g_push.source, g_linearClamp, uv, 0).rgb;
}

float luminance(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// ---------------------------------------------------------------- Bloom (dual filter, Marius Bjørge 2015)

float4 PSBloomDown(PostVSOut input) : SV_Target
{
    float2 uv = input.position.xy * g_push.scale; // target pixel center = center of the source texture's 2×2
    float2 h = g_push.texel; // one source texel (four diagonal half texels + center)
    float3 c = sampleSource(uv) * 4.0;
    c += sampleSource(uv + float2(-h.x, -h.y));
    c += sampleSource(uv + float2(h.x, -h.y));
    c += sampleSource(uv + float2(-h.x, h.y));
    c += sampleSource(uv + float2(h.x, h.y));
    c *= 0.125;
    if (g_push.first != 0) { // threshold: soft knee (radius 0.5); weights divided by brightness reduce flicker from sparkling points
        PostConstants post = loadPost();
        float threshold = post.bloom.w;
        float l = luminance(c) * autoExposureScale(post); // the threshold is meant for the adapted picture
        float soft = clamp(l - threshold + 0.5, 0.0, 1.0);
        float contribution = max(soft * soft * 0.5, l - threshold) / max(l, 1e-4);
        c *= contribution / (1.0 + l * 0.05);
    }
    return float4(c, 1.0);
}

float4 PSBloomUp(PostVSOut input) : SV_Target
{
    float2 uv = input.position.xy * g_push.scale;
    float2 h = g_push.texel; // texel of the smaller side
    float3 c = 0.0;
    c += sampleSource(uv + float2(-h.x * 2.0, 0.0));
    c += sampleSource(uv + float2(h.x * 2.0, 0.0));
    c += sampleSource(uv + float2(0.0, -h.y * 2.0));
    c += sampleSource(uv + float2(0.0, h.y * 2.0));
    c += sampleSource(uv + float2(-h.x, -h.y)) * 2.0;
    c += sampleSource(uv + float2(h.x, -h.y)) * 2.0;
    c += sampleSource(uv + float2(-h.x, h.y)) * 2.0;
    c += sampleSource(uv + float2(h.x, h.y)) * 2.0;
    return float4(c / 12.0, 1.0); // additive blend: stacks on top of the value that came down at this step
}

// ---------------------------------------------------------------- Tone mapping (AgX, same family as the Blender 4 default)
// Benjamin Wrensch's polynomial approximation (MIT, iolite-engine.com/blog_posts/minimal_agx_implementation): input is linear Rec.709

float3 agxContrast(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 agx(float3 c) // linear → display (close to gamma-encoded sRGB, 0..1)
{
    const float3x3 inset = float3x3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                                    0.0784335999999992, 0.878468636469772, 0.0784336,
                                    0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const float minEv = -12.47393, maxEv = 4.026069;
    c = mul(max(c, 0.0), inset);
    c = clamp(log2(max(c, 1e-10)), minEv, maxEv);
    c = (c - minEv) / (maxEv - minEv);
    return agxContrast(c);
}

float3 agxPunchy(float3 c) // the "Punchy" look from the same implementation: power 1.35, saturation 1.4 (in AgX display space)
{
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = pow(max(c, 0.0), 1.35);
    return luma + 1.4 * (c - luma);
}

float3 agxEotf(float3 c) // AgX display value → linear Rec.709 (undoes the outset primaries)
{
    const float3x3 outset = float3x3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                                     -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                                     -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    c = mul(c, outset);
    return pow(max(c, 0.0), 2.2);
}

// Neutral: a color whose brightest channel is at most 1 passes through untouched. Brighter ones keep their hue (all channels scaled down together)
// and go slowly to white. excess: how many times over white the color was, at least 1
float3 neutralCurve(float3 c, out float excess)
{
    c = max(c, 0.0);
    excess = max(1.0, max(c.r, max(c.g, c.b)));
    return lerp((1.0).xxx, c / excess, 1.0 / (1.0 + 0.15 * (excess - 1.0)));
}

float3 toSrgb(float3 linearColor)
{
    linearColor = saturate(linearColor);
    return select(linearColor <= 0.0031308, linearColor * 12.92, 1.055 * pow(linearColor, 1.0 / 2.4) - 0.055);
}

// 32³ LUT as a 1024×32 strip (x = blue slice × 32 + red, y = green). Blends two blue slices
float3 applyLut(uint lut, float3 c)
{
    c = saturate(c);
    float slice = c.b * 31.0;
    float s0 = floor(slice);
    float s1 = min(s0 + 1.0, 31.0);
    float u = c.r * 31.0 + 0.5;
    float v = (c.g * 31.0 + 0.5) / 32.0;
    float3 a = mkSampleLevel2D(lut, g_linearClamp, float2((s0 * 32.0 + u) / 1024.0, v), 0).rgb;
    float3 b = mkSampleLevel2D(lut, g_linearClamp, float2((s1 * 32.0 + u) / 1024.0, v), 0).rgb;
    return lerp(a, b, slice - s0);
}

float hash12(float2 p) // evenly scattered 0..1 per pixel (Dave Hoskins hash without sine, MIT)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

// FXAA (Timothy Lottes console variant family, 9 taps): HDR values are divided by brightness (reversible Reinhard) before blending so bright points don't smear
float3 compress(float3 c) { return c / (1.0 + luminance(c)); }
float3 uncompress(float3 c) { return c / max(1.0 - luminance(c), 1e-4); }
float edgeLuma(float3 c) { return sqrt(luminance(compress(c))); }

float3 fxaa(float2 uv)
{
    float2 t = g_push.texel;
    float3 rgbM = sampleSource(uv);
    float lumaNW = edgeLuma(sampleSource(uv + float2(-t.x, -t.y)));
    float lumaNE = edgeLuma(sampleSource(uv + float2(t.x, -t.y)));
    float lumaSW = edgeLuma(sampleSource(uv + float2(-t.x, t.y)));
    float lumaSE = edgeLuma(sampleSource(uv + float2(t.x, t.y)));
    float lumaM = edgeLuma(rgbM);
    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    if (lumaMax - lumaMin < max(0.0312, lumaMax * 0.125)) return rgbM; // not an edge

    float2 dir = float2(-((lumaNW + lumaNE) - (lumaSW + lumaSE)), (lumaNW + lumaSW) - (lumaNE + lumaSE));
    float reduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * 0.125), 1.0 / 128.0);
    float rcpMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcpMin, -8.0, 8.0) * t;
    float3 a = 0.5 * (compress(sampleSource(uv + dir * (1.0 / 3.0 - 0.5))) + compress(sampleSource(uv + dir * (2.0 / 3.0 - 0.5))));
    float3 b = a * 0.5 + 0.25 * (compress(sampleSource(uv - dir * 0.5)) + compress(sampleSource(uv + dir * 0.5)));
    float lumaB = sqrt(luminance(b));
    return uncompress(lumaB < lumaMin || lumaB > lumaMax ? a : b);
}

// Contrast adaptive sharpening (AMD FidelityFX CAS / FSR 1 RCAS family, 5 taps): weaker where neighbor contrast is high, preventing edge rings.
// Undoes blur from bilinear upscaling. HDR is blended in compress space
float3 sharpen(float2 uv, float3 c, float amount)
{
    float2 t = g_push.texel;
    float3 m = compress(c);
    float3 n = compress(sampleSource(uv + float2(0.0, -t.y)));
    float3 s = compress(sampleSource(uv + float2(0.0, t.y)));
    float3 e = compress(sampleSource(uv + float2(t.x, 0.0)));
    float3 w = compress(sampleSource(uv + float2(-t.x, 0.0)));
    float3 mn = min(m, min(min(n, s), min(e, w)));
    float3 mx = max(m, max(max(n, s), max(e, w)));
    float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4)));
    float3 wgt = -amp * lerp(0.125, 0.2, amount);
    float3 r = (m + (n + s + e + w) * wgt) / (1.0 + 4.0 * wgt);
    return uncompress(saturate(r));
}

// Upscaling that follows edges (Upscaler::Edge), in the manner of FSR 1's upscaling pass: the 12 texels around the point, weighted by a Lanczos-like kernel that is
// turned to the local edge, narrow across it and long along it, then held inside the range of the 4 nearest so it can't ring
float3 edgeUpscale(float2 uv)
{
    float2 p = uv / g_push.texel - 0.5;
    float2 base = floor(p), f = p - base;
    float3 c[4][4];
    float l[4][4];
    [unroll]
    for (int y = 0; y < 4; ++y)
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            c[y][x] = 0.0;
            l[y][x] = 0.0;
            if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
            c[y][x] = compress(sampleSource((base + float2(x - 1, y - 1) + 0.5) * g_push.texel));
            l[y][x] = luminance(c[y][x]);
        }
    // Brightness gradient at the 4 nearest texels, blended to the point
    float2 g00 = float2(l[1][2] - l[1][0], l[2][1] - l[0][1]);
    float2 g10 = float2(l[1][3] - l[1][1], l[2][2] - l[0][2]);
    float2 g01 = float2(l[2][2] - l[2][0], l[3][1] - l[1][1]);
    float2 g11 = float2(l[2][3] - l[2][1], l[3][2] - l[1][2]);
    float2 g = lerp(lerp(g00, g10, f.x), lerp(g01, g11, f.x), f.y);
    float len = length(g);
    float2 across = len > 1.0e-4 ? g / len : float2(1.0, 0.0);
    float edge = saturate(len * 4.0);
    float3 sum = 0.0;
    float total = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y)
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
            float2 d = float2(x - 1, y - 1) - f;
            float2 r = float2(dot(d, across) * (1.0 + 0.3 * edge), dot(d, float2(-across.y, across.x)) * (1.0 - 0.4 * edge));
            float d2 = min(dot(r, r), 4.0);
            float window = 0.25 * d2 - 1.0, base2 = 0.4 * d2 - 1.0;
            float w = (25.0 / 16.0 * base2 * base2 - 9.0 / 16.0) * window * window; // Lanczos 2 without the sines
            sum += c[y][x] * w;
            total += w;
        }
    float3 mn = min(c[1][1], min(c[1][2], min(c[2][1], c[2][2])));
    float3 mx = max(c[1][1], max(c[1][2], max(c[2][1], c[2][2])));
    return uncompress(clamp(sum / max(total, 1.0e-4), mn, mx));
}

// Screen distortions (render::Distortion). Block in the ring: uint count, float time, float aspect, pad; then per distortion 32 bytes:
// center xy (region centered coordinates, ±0.5 at the edges), radius (fractions of the region height), strength, thickness, wobble.
// Returns the uv to sample (the picture is pushed outward for a positive strength, so the sample comes from nearer the center)
float2 distortUv(PostConstants post, float2 uv, float2 centered, float2 regionSize)
{
    ByteAddressBuffer b = mkBuffer(g_push.ring);
    uint o = post.textures.w;
    uint4 h = b.Load4(o);
    float t = asfloat(h.y), aspect = asfloat(h.z);
    float2 p = centered * float2(aspect, 1.0);
    float2 total = float2(0.0, 0.0);
    for (uint i = 0; i < min(h.x, 16u); ++i)
    {
        float4 a = loadFloat4(b, o + 16 + i * 32);
        float4 c = loadFloat4(b, o + 32 + i * 32);
        float2 d = p - a.xy * float2(aspect, 1.0);
        float len = length(d);
        float r = len / a.z;
        if (r >= 1.0) continue;
        float2 dir = d / max(len, 1e-5);
        float w;
        if (c.x > 0.0)
        {
            float half = c.x * 0.5;
            w = saturate(1.0 - abs(r - (1.0 - half)) / half);
            w = w * w * (3.0 - 2.0 * w);
        }
        else
        {
            w = 1.0 - r;
            w *= w;
        }
        if (c.y > 0.0)
        {
            float2 wave = float2(sin(t * 7.0 + d.y / a.z * 25.0), cos(t * 6.0 + d.x / a.z * 21.0));
            dir = lerp(dir, wave, saturate(c.y));
        }
        total += dir * (w * a.w);
    }
    return uv - total * float2(regionSize.x / aspect, regionSize.y);
}

// HDR output: the tone mapped picture (sRGB values, 0..1) with its highlights spread over what the display can show above paper white. Everything up to
// half of paper white is the SDR picture as is, so grading, LUTs and dark scenes look the same. The result is extended sRGB (over 1 = highlights)
float3 expandHighlights(float3 srgb, float headroom)
{
    float3 c = select(srgb <= 0.04045, srgb / 12.92, pow((srgb + 0.055) / 1.055, 2.4));
    float y = lerp(luminance(c), max(c.r, max(c.g, c.b)), 0.5); // colored light (fire, neon) counts as bright too
    float t = saturate((y - 0.5) / 0.5);
    c *= 1.0 + (headroom - 1.0) * t * t / max(y, 1e-3);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055);
}

// The same for the neutral curve, where white is an ordinary color of the picture: only what was over white goes above paper white, by as much as it was
// over it, leveling off toward the peak
float3 expandNeutral(float3 srgb, float excess, float headroom)
{
    float3 c = select(srgb <= 0.04045, srgb / 12.92, pow((srgb + 0.055) / 1.055, 2.4));
    c *= 1.0 + (headroom - 1.0) * (1.0 - exp((1.0 - excess) / (headroom - 1.0)));
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055);
}

float4 PSUber(PostVSOut input) : SV_Target
{
    PostConstants post = loadPost();
    uint flags = post.textures.z;
    float2 uv = input.position.xy * post.sceneSize.zw;
    float2 regionSize = post.region.zw - post.region.xy;
    float2 centered = (uv - post.region.xy) / max(regionSize, 1e-6) - 0.5; // region center 0, edges ±0.5
    if (post.textures.w != kNoTex) uv = distortUv(post, uv, centered, regionSize);

    float3 color = (flags & kPostFxaa) ? fxaa(uv) : sampleSource(uv);
    if (flags & kPostEdgeUpscale)
        color = edgeUpscale(uv); // no FXAA or sharpening on top: both read the reduced picture and leave colored fringes
    if ((flags & kPostSharpen) && !(flags & kPostEdgeUpscale)) color = sharpen(uv, color, post.effects.w);
    if (post.effects.y > 0.0) { // chromatic aberration: spread red/blue toward the edges (center unchanged)
        float2 offset = centered * dot(centered, centered) * post.effects.y * regionSize;
        color.r = sampleSource(uv + offset).r;
        color.b = sampleSource(uv - offset).b;
    }
    if (!(flags & kPostToneMap)) return float4(toSrgb(color), 1.0);

    if (post.textures.x != kNoTex) // top of the bloom chain (half res, same uv)
        color += mkSampleLevel2D(post.textures.x, g_linearClamp, uv, 0).rgb * post.bloom.rgb * post.exposure.y;
    color *= post.exposure.x * autoExposureScale(post);

    float3 display; // 0..1 sRGB values (same space as LUTs and external grading tools)
    float excess = 1.0;
    if (flags & kPostNeutral) {
        display = toSrgb(neutralCurve(color, excess));
    } else {
        float3 mapped = agx(color);
        if (flags & kPostPunchy) mapped = agxPunchy(mapped);
        display = toSrgb(agxEotf(mapped));
    }
    if (post.textures.y != kNoTex) display = applyLut(post.textures.y, display); // project LUT + color blindness correction (one combined by the CPU)
    if (post.exposure.z > 0.0) { // vignette: darken region edges (softness = start radius)
        float r = length(centered * float2(regionSize.x / max(regionSize.y, 1e-6), 1.0)) * 1.41421356;
        display *= 1.0 - post.exposure.z * smoothstep(post.exposure.w, 1.0 + post.exposure.w * 0.5, r);
    }
    float noise = hash12(input.position.xy + post.effects.z * 61.0) - 0.5;
    if (post.effects.x > 0.0) display += noise * post.effects.x * (1.0 - display) * 0.5; // grain: more visible in dark areas
    if (post.display.x > 1.0) { // Display.hlsl dithers for the display's bits
        display = saturate(display);
        return float4((flags & kPostNeutral) ? expandNeutral(display, excess, post.display.x) : expandHighlights(display, post.display.x), 1.0);
    }
    if (flags & kPostDither) display += noise / 255.0;
    return float4(saturate(display), 1.0);
}
