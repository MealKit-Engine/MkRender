// MealKit 2D UI (mealkit/ui/). After the 3D scene, at native back buffer resolution, no depth.
// One instance = one rectangle on screen (6 vertices via SV_VertexID, no vertex buffer). Shapes are drawn with SDFs in the pixel shader:
// per-corner rounded rectangles, solid/linear/radial gradients, inner borders, blurred shadows, rotation, images (RGBA atlas), text (SDF atlas).
// Colors are sRGB 8-bit as is (overlay view without gamma conversion), output is premultiplied alpha.

#include "Bindless.hlsli"

struct UiQuad // 112 bytes (render::UiQuad)
{
    float4 rect;     // x, y, w, h (pixels, box before rotation)
    float4 clip;     // x0, y0, x1, y1 (pixels, nothing is drawn outside)
    float4 radii;    // top left, top right, bottom right, bottom left (pixels)
    float4 uv;       // atlas u0, v0, u1, v1
    float4 gradient; // linear: start xy, end xy / radial: center xy, radius xy (box 0..1 coordinates)
    uint color0;     // fill (gradient start)
    uint color1;     // gradient end
    uint strokeColor;
    uint flags;      // 0-2 kind (0 shape, 1 image, 2 text, 3 shadow, 4 mask, 5 backdrop blur, 6 layer: both draw pc.layer), 3 inverts and 16-17 add/multiply/screen (their
                     // pipelines' blend, not the shader's), 4-5 fill (0 solid, 1 linear, 2 radial), 6-15 mask, 18-31 shear (signed, 1/2500)
    float strokeWidth;
    float rotation;  // radians (around the box center)
    float softness;  // shadow blur (pixels)
    float sdfScale;  // text: screen pixels per atlas value unit
};

struct PushConstants
{
    float2 screenSize;
    uint ring;       // g_buffers[] index of the upload ring; bits 16-31: HDR output's brightness of the UI, a half that multiplies its colors (0: as is)
    uint quadOffset; // UiQuad array offset
    uint4 glyphAtlas; // g_textures[] index of each page: glyph SDF (R8)
    uint4 imageAtlas; // images (RGBA8)
    uint firstQuad;  // where this draw starts in the array
    uint layer;      // g_textures[] index: what kinds 5 and 6 show, premultiplied; the highest bit: it is opaque
    float2 layerScale; // screen pixels -> its coordinates; 0: those kinds draw nothing
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc : register(b0);

UiQuad loadQuad(uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring & 0xFFFF);
    uint o = pc.quadOffset + index * 112;
    UiQuad q;
    q.rect = loadFloat4(b, o);
    q.clip = loadFloat4(b, o + 16);
    q.radii = loadFloat4(b, o + 32);
    q.uv = loadFloat4(b, o + 48);
    q.gradient = loadFloat4(b, o + 64);
    q.color0 = b.Load(o + 80);
    q.color1 = b.Load(o + 84);
    q.strokeColor = b.Load(o + 88);
    q.flags = b.Load(o + 92);
    q.strokeWidth = asfloat(b.Load(o + 96));
    q.rotation = asfloat(b.Load(o + 100));
    q.softness = asfloat(b.Load(o + 104));
    q.sdfScale = asfloat(b.Load(o + 108));
    return q;
}

// A point of an atlas: the whole part of u is the page (render::UiAtlas)
float4 atlasSample(uint4 pages, UiQuad q, float2 box01)
{
    float2 uv = lerp(q.uv.xy, q.uv.zw, saturate(box01)); // never past the box: the margin around it would reach into the next picture
    uint page = min(uint(max((q.uv.x + q.uv.z) * 0.5, 0.0)), 3u);
    return mkSampleLevel2D(pages[page], g_linearClamp, float2(uv.x - float(page), uv.y), 0);
}

struct VSOutput
{
    float4 position : SV_Position;
    float2 local : LOCAL; // pixels relative to box center (before rotation)
    nointerpolation uint quad : QUAD;
};

float4 unpack(uint c)
{
    return float4(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24) / 255.0;
}

VSOutput VSMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    uint index = pc.firstQuad + instanceId;
    UiQuad q = loadQuad(index);
    const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
    float2 c = corners[vertexId];
    float margin = q.softness * 2.0 + 1.0; // half pixel outside the border + shadow blur
    float2 half = q.rect.zw * 0.5;
    float2 local = lerp(-half - margin, half + margin, c);
    float shear = float(asint(q.flags) >> 18) / 2500.0; // flags 18-31: italic shear (mkui::quadShear); the pixel shader works unsheared
    float2 sheared = float2(local.x - shear * local.y, local.y);
    float s = sin(q.rotation), co = cos(q.rotation);
    float2 rotated = float2(sheared.x * co - sheared.y * s, sheared.x * s + sheared.y * co);
    float2 pixel = q.rect.xy + half + rotated;
    VSOutput o;
    o.position = float4(pixel.x / pc.screenSize.x * 2.0 - 1.0, 1.0 - pixel.y / pc.screenSize.y * 2.0, 0.0, 1.0);
    o.local = local;
    o.quad = index;
    return o;
}

// Signed distance of a rounded rectangle with per-corner radii (negative inside)
float roundBox(float2 p, float2 half, float4 r)
{
    float radius = p.x > 0.0 ? (p.y > 0.0 ? r.z : r.y) : (p.y > 0.0 ? r.w : r.x);
    radius = min(radius, min(half.x, half.y));
    float2 d = abs(p) - half + radius;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - radius;
}

// How much of a pixel (its position on the screen) the quad's masks let through. A mask is a quad of kind 4 of the same list that draws nothing:
// a rounded box, with fill bits 1 also a sector (gradient.x: start, gradient.y: length, radians clockwise from the top), with 2 also a
// picture's alpha. Bits 6-15 of the flags name the quad's mask and a mask's own mask: 0 none, n = the list's entry n - 1
float maskCoverage(uint flags, float2 screen)
{
    float a = 1.0;
    uint index = (flags >> 6) & 0x3FF;
    [loop] for (uint i = 0; i < 4 && index != 0; ++i)
    {
        UiQuad m = loadQuad(index - 1);
        index = (m.flags >> 6) & 0x3FF;
        float2 half = m.rect.zw * 0.5;
        float2 off = screen - m.rect.xy - half;
        float s = sin(m.rotation), co = cos(m.rotation);
        float2 p = float2(off.x * co + off.y * s, off.y * co - off.x * s);
        p.x += float(asint(m.flags) >> 18) / 2500.0 * p.y;
        a *= saturate(0.5 - roundBox(p, half, m.radii));
        uint kind = (m.flags >> 4) & 0x3;
        if (kind == 1)
        {
            float middle = m.gradient.x + m.gradient.y * 0.5, h = abs(m.gradient.y) * 0.5;
            float2 dir = float2(sin(middle), -cos(middle)), edge = float2(sin(h), cos(h));
            float2 q = float2(abs(p.x * dir.y - p.y * dir.x), dot(p, dir)); // across the middle, along it
            a *= saturate(0.5 - length(q - edge * max(dot(q, edge), 0.0)) * sign(edge.y * q.x - edge.x * q.y));
        }
        else if (kind == 2)
        {
            a *= atlasSample(pc.imageAtlas, m, (p + half) / max(m.rect.zw, 1e-3)).a;
        }
    }
    return a;
}

float4 quadColor(VSOutput input);

float4 PSMain(VSOutput input) : SV_Target
{
    float4 c = quadColor(input);
    uint bright = pc.ring >> 16;
    if (bright != 0 && (loadQuad(input.quad).flags & 0x7) < 5) c.rgb *= f16tof32(bright); // kinds 5 and 6 show what already has its brightness
    return c;
}

float4 quadColor(VSOutput input)
{
    UiQuad q = loadQuad(input.quad);
    float2 screen = input.position.xy;
    if (screen.x < q.clip.x || screen.y < q.clip.y || screen.x >= q.clip.z || screen.y >= q.clip.w) discard;

    uint kind = q.flags & 0x7;
    if (kind == 4 || (kind >= 5 && pc.layerScale.x == 0.0)) discard; // a mask, a blur that isn't drawn
    float masked = maskCoverage(q.flags, screen);
    float2 half = q.rect.zw * 0.5;
    float2 box01 = (input.local + half) / max(q.rect.zw, 1e-3);
    float d = roundBox(input.local, half, q.radii);
    float coverage = saturate(0.5 - d);

    if (kind >= 5) // what is behind the box, or a layer: already blurred
    {
        float4 c = mkSampleLevel2D(pc.layer & 0x7FFFFFFFu, g_linearClamp, screen * pc.layerScale, 0);
        if (pc.layer >> 31) c.a = 1.0;
        return c * (unpack(q.color1).a * coverage * masked);
    }
    if (kind == 3) // shadow
    {
        float blur = max(q.softness, 0.5);
        float a = 1.0 - smoothstep(-blur, blur, d);
        float4 c = unpack(q.color0);
        return float4(c.rgb, 1.0) * (c.a * a * masked);
    }
    if (kind == 2) // text (SDF, 0.5 = edge)
    {
        float s = atlasSample(pc.glyphAtlas, q, box01).r;
        float inside = (s - 0.5) * q.sdfScale; // screen px inside the edge
        float a = saturate(inside + 0.5);
        float4 c = unpack(q.color0);
        if (((q.flags >> 4) & 0x3) == 1) // linear, over the glyph's box (mkui textFill)
        {
            float2 from = q.gradient.xy, along = q.gradient.zw - q.gradient.xy;
            c = lerp(c, unpack(q.color1), saturate(dot(box01 - from, along) / max(dot(along, along), 1e-6)));
        }
        if (q.strokeWidth > 0.0) // outline (mkui text `outline`): strokeWidth screen px outside the edge in strokeColor
        {
            float o = saturate(inside + 0.5 + q.strokeWidth) - a;
            float4 k = unpack(q.strokeColor);
            return float4(c.rgb * c.a * a + k.rgb * k.a * o, c.a * a + k.a * o) * masked;
        }
        return float4(c.rgb, 1.0) * (c.a * a * masked);
    }

    float4 fill;
    if (kind == 1) // image (multiplied by color)
    {
        float4 tint = unpack(q.color0);
        if (((q.flags >> 4) & 0x3) == 1) // linear: the tint runs from color0 to strokeColor (mkui gradientField)
        {
            float2 a = q.gradient.xy, ab = q.gradient.zw - q.gradient.xy;
            tint = lerp(tint, unpack(q.strokeColor), saturate(dot(box01 - a, ab) / max(dot(ab, ab), 1e-6)));
        }
        fill = atlasSample(pc.imageAtlas, q, box01) * tint;
        float4 bright = unpack(q.color1); // brightness: toward white or black by its alpha
        fill.rgb = lerp(fill.rgb, bright.rgb, bright.a);
    }
    else
    {
        uint paint = (q.flags >> 4) & 0x3;
        float4 c0 = unpack(q.color0);
        fill = c0;
        if (paint == 1)
        {
            float2 a = q.gradient.xy, b = q.gradient.zw;
            float2 ab = b - a;
            float t = saturate(dot(box01 - a, ab) / max(dot(ab, ab), 1e-6));
            fill = lerp(c0, unpack(q.color1), t);
        }
        else if (paint == 2)
        {
            float t = saturate(length((box01 - q.gradient.xy) / max(q.gradient.zw, 1e-4)));
            fill = lerp(c0, unpack(q.color1), t);
        }
    }

    // Inner border: from the outer edge to strokeWidth inward
    float inner = q.strokeWidth > 0.0 ? saturate(0.5 - (d + q.strokeWidth)) : coverage;
    float strokeCoverage = coverage - inner;
    float4 stroke = unpack(q.strokeColor);
    float3 rgb = fill.rgb * fill.a * inner + stroke.rgb * stroke.a * strokeCoverage;
    float alpha = fill.a * inner + stroke.a * strokeCoverage;
    return float4(rgb, alpha) * masked;
}
