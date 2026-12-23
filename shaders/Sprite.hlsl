// Sprites (render::Sprite, DrawList::addSprite): textured quads in the world, after opaque 3D and before particles, depth
// tested without writes, already sorted back to front. One instance = one quad (6 vertices via SV_VertexID, no vertex
// buffer). Textures hold premultiplied alpha in sRGB (render/Sprites.h), so the output is premultiplied too.
// The effects (render::Sprite brightness ... mosaic) are Scratch's graphic effects, in its order; all 0 skips them.
// Glow and motion blur read the texture around the pixel (nothing outside the image's rect), on a quad grown to hold them; both 0 skips that.
// Flag 8 (kSpriteLit) lights the sprite: ambient (the sky/ground colours' mean, or the HDRI's average) plus every point light of the frame
// (the same table and falloff as Forward.hlsl, no normals: a sprite faces the camera). Without the flag the pixel shader never reads the lights.

#include "Bindless.hlsli"

struct Sprite // 112 bytes (render::Sprite)
{
    float3 position;
    uint texture;
    float4 rotation; // quaternion x y z w
    float2 size;
    float2 pivot;
    float4 uv; // u0 v0 u1 v1
    uint color;
    uint flags; // 1 flip x, 2 flip y, 4 point sampling
    int layer;
    float brightness;
    float4 effects; // hue shift (turns), fisheye, whirl (radians), mosaic
    uint glow;      // sRGB colour, alpha = strength
    float glowSize; // meters
    float2 blur;    // meters along the quad's x and y
};

struct PushConstants // same layout as Renderer.cpp ForwardPush
{
    uint ring;
    uint frameOffset;  // FrameConstants (Forward.hlsl): viewProj 0
    uint spriteOffset; // Sprite array offset
    uint3 pad;
    uint2 pad2;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc : register(b0);

Sprite loadSprite(uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.spriteOffset + index * 112;
    Sprite s;
    s.position = loadFloat3(b, o);
    s.texture = b.Load(o + 12);
    s.rotation = loadFloat4(b, o + 16);
    s.size = asfloat(b.Load2(o + 32));
    s.pivot = asfloat(b.Load2(o + 40));
    s.uv = loadFloat4(b, o + 48);
    s.color = b.Load(o + 64);
    s.flags = b.Load(o + 68);
    s.layer = asint(b.Load(o + 72));
    s.brightness = asfloat(b.Load(o + 76));
    s.effects = loadFloat4(b, o + 80);
    s.glow = b.Load(o + 96);
    s.glowSize = asfloat(b.Load(o + 100));
    s.blur = asfloat(b.Load2(o + 104));
    return s;
}

float3 rotateByQuat(float4 q, float3 v)
{
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float4 color : COLOR; // linear rgb, alpha
    nointerpolation uint2 texFlags : TEXFLAGS; // x = texture, y = flags
    float2 local : TEXCOORD1;                  // 0..1 across the image as shown (after flips), v down
    nointerpolation float4 uvRect : TEXCOORD2; // u0 v0 u1 v1
    nointerpolation float4 effects : TEXCOORD3;
    nointerpolation float brightness : TEXCOORD4;
    float3 worldPos : TEXCOORD5;
    nointerpolation float4 glow : TEXCOORD6;   // linear rgb, strength
    nointerpolation float4 spread : TEXCOORD7; // xy = the glow's reach, zw = the blur, in the image's 0..1 square
};

VSOutput VSMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 viewProj = float4x4(loadFloat4(b, f), loadFloat4(b, f + 16), loadFloat4(b, f + 32), loadFloat4(b, f + 48));

    Sprite s = loadSprite(instanceId);
    const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
    float2 c = corners[vertexId];
    float2 size = max(abs(s.size), 1e-6), reach = (s.glow >> 24) != 0 ? s.glowSize.xx : 0.0.xx;
    c += (c * 2.0 - 1.0) * max(reach, abs(s.blur) * 0.5) / size; // room for the light and the smear around the image
    float3 local = float3((c - s.pivot) * s.size, 0.0);
    float3 world = s.position + rotateByQuat(s.rotation, local);

    float2 t = float2((s.flags & 1) ? 1.0 - c.x : c.x, (s.flags & 2) ? c.y : 1.0 - c.y); // image v runs down
    VSOutput o;
    o.position = mul(float4(world, 1.0), viewProj);
    o.uv = lerp(s.uv.xy, s.uv.zw, t);
    float3 srgb = float3(s.color & 0xFF, (s.color >> 8) & 0xFF, (s.color >> 16) & 0xFF) / 255.0;
    o.color = float4(srgb * srgb, (s.color >> 24) / 255.0); // sRGB -> linear approximation (same as Forward.hlsl)
    o.texFlags = uint2(s.texture, s.flags);
    o.local = t;
    o.uvRect = s.uv;
    o.effects = s.effects;
    o.brightness = s.brightness;
    o.worldPos = world;
    float3 glow = float3(s.glow & 0xFF, (s.glow >> 8) & 0xFF, (s.glow >> 16) & 0xFF) / 255.0;
    o.glow = float4(glow * glow, (s.glow >> 24) / 255.0);
    o.spread = float4(reach / size, s.blur / size * float2((s.flags & 1) ? -1.0 : 1.0, (s.flags & 2) ? 1.0 : -1.0));
    return o;
}

// Mosaic, whirl, fisheye: where in the image's 0..1 square the texel shown at p comes from
float2 distort(float2 p, float fisheye, float whirl, float mosaic)
{
    if (mosaic > 1.0) p = frac(p * mosaic);
    if (whirl != 0.0)
    {
        float2 d = p - 0.5;
        float f = max(1.0 - length(d) / 0.5, 0.0);
        float s, c;
        sincos(whirl * f * f, s, c);
        p = float2(c * d.x + s * d.y, c * d.y - s * d.x) + 0.5;
    }
    if (fisheye != 0.0)
    {
        float2 d = (p - 0.5) / 0.5;
        float len = max(length(d), 1e-6);
        float r = pow(min(len, 1.0), max(1.0 + fisheye, 0.0)) * max(1.0, len);
        p = 0.5 + r * (d / len) * 0.5;
    }
    return p;
}

float3 linearToSrgb(float3 c)
{
    return lerp(c * 12.92, 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055, step(0.0031308, c));
}

float3 srgbToLinear(float3 c)
{
    return lerp(c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4), step(0.04045, c));
}

float3 rgbToHsv(float3 c)
{
    float top = max(c.r, max(c.g, c.b)), range = top - min(c.r, min(c.g, c.b));
    float h = 0.0;
    if (range > 0.0)
    {
        if (top == c.r) h = (c.g - c.b) / range;
        else if (top == c.g) h = (c.b - c.r) / range + 2.0;
        else h = (c.r - c.g) / range + 4.0;
    }
    return float3(frac(h / 6.0), top > 0.0 ? range / top : 0.0, top);
}

float3 hsvToRgb(float3 hsv)
{
    float3 k = abs(frac(hsv.x + float3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return hsv.z * lerp(float3(1.0, 1.0, 1.0), saturate(k - 1.0), hsv.y);
}

// Hue shift and brightness on straight sRGB colour, as Scratch does (the texel is premultiplied linear)
float3 recolor(float4 texel, float hueShift, float brightness)
{
    float3 c = saturate(linearToSrgb(texel.rgb / texel.a));
    if (hueShift != 0.0)
    {
        float3 hsv = rgbToHsv(c);
        const float minValue = 0.055, minSaturation = 0.09;
        if (hsv.z < minValue) hsv = float3(0.0, 1.0, minValue);
        else if (hsv.y < minSaturation) hsv = float3(0.0, minSaturation, hsv.z);
        hsv.x = frac(hsv.x + hueShift);
        c = hsvToRgb(hsv);
    }
    c = saturate(c + brightness);
    return srgbToLinear(c) * texel.a;
}

// Ambient + point lights at a world position (FrameConstants offsets: skyColor 112, groundColor 128, env 288, envParams 304, sh[0] 320, lights 480)
float3 spriteLight(float3 worldPos)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float3 ambient;
    if (b.Load(f + 300) != 0) // an HDRI: its average (SH band 0) times the intensity
        ambient = max(loadFloat4(b, f + 320).rgb * 0.282095, 0.0) * loadFloat4(b, f + 304).x;
    else
        ambient = 0.5 * (loadFloat4(b, f + 112).rgb + loadFloat4(b, f + 128).rgb);
    uint2 lights = b.Load2(f + 480); // x = table offset, y = count
    float3 sum = ambient;
    [loop] for (uint i = 0; i < lights.y; ++i)
    {
        uint o = lights.x + i * 32;
        float4 pr = loadFloat4(b, o);
        float3 radiance = loadFloat3(b, o + 16);
        float3 toLight = pr.xyz - worldPos;
        float d2 = dot(toLight, toLight);
        float window = saturate(1.0 - (d2 * d2) / (pr.w * pr.w * pr.w * pr.w));
        sum += radiance * (window * window / (d2 + 1.0));
    }
    return sum;
}

// The texel at p of the image's 0..1 square, nothing outside it
float4 imageTexel(VSOutput input, float2 p, float lod)
{
    float2 inside = step(0.0, p) * step(p, 1.0);
    return mkSampleLevel2D(input.texFlags.x, g_linearClamp, lerp(input.uvRect.xy, input.uvRect.zw, p), lod) * (inside.x * inside.y);
}

// Motion blur and glow: the picture averaged along the blur, then the glow colour under it by how much of the picture is near (and a
// little over it, so the shape itself looks lit). dx, dy: the image's 0..1 square across a pixel
float4 spreadTexel(VSOutput input, float2 dx, float2 dy)
{
    float2 texels = abs(input.uvRect.zw - input.uvRect.xy) * float2(mkTextureSize2D(input.texFlags.x));
    float2 tx = dx * texels, ty = dy * texels;
    float lod = max(0.5 * log2(max(max(dot(tx, tx), dot(ty, ty)), 1e-8)), 0.0);
    float2 p = input.local;
    bool within = all(p >= 0.0) && all(p <= 1.0);
    if (input.effects.y != 0.0 || input.effects.z != 0.0 || input.effects.w > 1.0) p = distort(p, input.effects.y, input.effects.z, within ? input.effects.w : 0.0);
    float4 texel;
    if (any(input.spread.zw != 0.0))
    {
        texel = 0.0;
        [loop] for (uint i = 0; i < 15; ++i) texel += imageTexel(input, p + input.spread.zw * (i / 14.0 - 0.5), lod);
        texel /= 15.0;
    }
    else if (input.texFlags.y & 4)
    {
        uint2 size = mkTextureSize2D(input.texFlags.x);
        int2 at = clamp(int2(floor(lerp(input.uvRect.xy, input.uvRect.zw, p) * float2(size))), int2(0, 0), int2(size) - 1);
        texel = within ? mkLoad2D(input.texFlags.x, at, 0) : 0.0;
    }
    else
        texel = imageTexel(input, p, lod);
    if (texel.a > 0.0 && (input.effects.x != 0.0 || input.brightness != 0.0)) texel.rgb = recolor(texel, input.effects.x, input.brightness);
    texel.rgb *= input.color.rgb;
    if (input.texFlags.y & 8) texel.rgb *= spriteLight(input.worldPos);
    if (input.glow.a > 0.0)
    {
        // Smaller mips for a wide glow, so 20 reads show no dots; a sheet cell stays on its own mip (a smaller one mixes in its neighbours).
        // A compressed picture may leave up to 3 texels of its last block unused at the far edges: still a whole image
        bool whole = all(input.uvRect.xy == 0.0) && all((1.0 - input.uvRect.zw) * float2(mkTextureSize2D(input.texFlags.x)) < 3.5);
        float2 radius = input.spread.xy * texels;
        float wide = whole ? max(lod, log2(max(max(radius.x, radius.y) * 0.3, 1.0))) : lod;
        float sum = 0.0;
        [loop] for (uint i = 0; i < 20; ++i)
        {
            float n = i + 0.5, r = sqrt(n / 20.0), s, c;
            sincos(n * 2.39996323, s, c); // the golden angle: an even disc
            sum += imageTexel(input, p + float2(c, s) * r * input.spread.xy, wide).a * (1.0 - 0.5 * r);
        }
        float light = saturate(sum / 13.5 * input.glow.a);
        texel.rgb = min(texel.rgb + input.glow.rgb * texel.a * 0.2 * input.glow.a, max(texel.rgb, texel.a));
        texel += float4(input.glow.rgb, 1.0) * light * (1.0 - texel.a);
    }
    return texel * input.color.a;
}

float4 PSMain(VSOutput input) : SV_Target
{
    float2 dx = ddx(input.local), dy = ddy(input.local); // outside the branch: derivatives need every pixel of the quad
    if (any(input.spread != 0.0))
    {
        float4 spread = spreadTexel(input, dx, dy);
        if (spread.a <= 0.002) discard;
        return spread;
    }
    float hueShift = input.effects.x, fisheye = input.effects.y, whirl = input.effects.z, mosaic = input.effects.w;
    bool moved = fisheye != 0.0 || whirl != 0.0 || mosaic > 1.0;
    float2 uv = input.uv;
    if (moved) uv = lerp(input.uvRect.xy, input.uvRect.zw, distort(input.local, fisheye, whirl, mosaic));
    float4 texel;
    if (input.texFlags.y & 4)
    {
        uint2 size = mkTextureSize2D(input.texFlags.x);
        int2 p = clamp(int2(floor(uv * float2(size))), int2(0, 0), int2(size) - 1);
        texel = mkLoad2D(input.texFlags.x, p, 0);
    }
    else if (mosaic > 1.0)
    {
        // the mip of the repeated image, taken before frac: its jumps between tiles would pick the smallest one
        float2 size = float2(mkTextureSize2D(input.texFlags.x));
        float2 tiled = input.local * mosaic * (input.uvRect.zw - input.uvRect.xy) * size;
        float2 dx = ddx(tiled), dy = ddy(tiled);
        float lod = max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0);
        texel = mkSampleLevel2D(input.texFlags.x, g_linearClamp, uv, lod);
    }
    else
        texel = mkSample2D(input.texFlags.x, g_linearClamp, uv);
    float a = texel.a * input.color.a;
    if (a <= 0.002) discard;
    if (hueShift != 0.0 || input.brightness != 0.0) texel.rgb = recolor(texel, hueShift, input.brightness);
    float3 rgb = texel.rgb * input.color.rgb * input.color.a;
    if (input.texFlags.y & 8) rgb *= spriteLight(input.worldPos);
    return float4(rgb, a);
}
