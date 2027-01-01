// Particles with a look of their own (render::ParticleLook): pictures and flipbooks, stretched sparks, ribbon and beam segments, light from the scene,
// multiply blending, and a project's particle shader (shaders/ParticleSurface.hlsli). The plain round ones are Particle.hlsl, which costs less.
// Forward.hlsl is included for the frame constants and its light, shadow and fog functions; its entry points aren't used here.
//
// Output is premultiplied alpha like Particle.hlsl; multiplying ones have a pipeline of their own (mkrhi multiplyBlend).

#ifdef MK_PARTICLE_FILE // a project's particle shader: the wrapper names its file (cmake mkrender_particle_shader)
#include "ParticleSurface.hlsli"
#endif
#define LIGHTING_MODEL 0
#include "Forward.hlsl"
#include "GpuParticles.hlsli"

struct Look // 96 bytes (render::ParticleLook)
{
    float3 position;
    float size;       // across (meters); a segment: at its start
    float3 axis;      // half of the way from its start to its end; 0: a square that faces the camera. kLookFlat: its normal
    float sizeEnd;    // across at the end
    uint color;       // sRGB RGBA8, straight alpha
    uint colorEnd;    // at the end
    uint rotation;    // radians (float bits). A segment: the path's direction at its start, packed (render::packDirection)
    float softness;   // edge blur 0..1
    uint flags;       // kLook*, bits 16..31 = soft fade distance in millimeters
    uint picture;     // texture index, 0xFFFFFFFF = none (round)
    uint frameMix;    // how far to the second cell (float bits). A segment: the path's direction at its end, packed
    uint life;        // unorm16 share of its life | unorm16 random number of its own << 16
    float4 uv0;       // left, top, right, bottom of the cell
    float4 uv1;       // of the next one
};

static const uint kLookAdditive = 1u;
static const uint kLookMultiply = 2u;
static const uint kLookLit = 4u;
static const uint kLookSegment = 8u; // part of a ribbon or a beam
static const uint kLookFlat = 16u;   // a square across the axis
static const uint kLookSheet = 32u;  // a segment whose packed directions are its two edges: it lies in the world instead of facing the camera
static const uint kLookTall = 64u;   // a square with a height of its own: sizeEnd

// pc (Forward.hlsl): instanceOffset = the Look array, paletteOffset = first look of the draw, lightOffset = the point lights' light per look (12
// bytes, for lit ones; ~0 = none), debugView = scene depth (g_textures index, 0 = not readable this draw), highlight = 1: the overdraw view

Look loadLook(uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.instanceOffset + (pc.paletteOffset + index) * 96;
    Look p;
    float4 a = loadFloat4(b, o), c = loadFloat4(b, o + 16);
    p.position = a.xyz, p.size = a.w;
    p.axis = c.xyz, p.sizeEnd = c.w;
    uint4 d = b.Load4(o + 32), e = b.Load4(o + 48);
    p.color = d.x, p.colorEnd = d.y, p.rotation = d.z, p.softness = asfloat(d.w);
    p.flags = e.x, p.picture = e.y, p.frameMix = e.z, p.life = e.w;
    p.uv0 = loadFloat4(b, o + 64);
    p.uv1 = loadFloat4(b, o + 80);
    return p;
}

float4 lookColor(uint c)
{
    float3 srgb = float3(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF) / 255.0;
    return float4(srgb * srgb, (c >> 24) / 255.0); // sRGB -> linear approximation (same as Particle.hlsl)
}

float3 unpackDirection(uint v) // 10:10:10 snorm
{
    int3 i = int3(v << 22, v << 12, v << 2) >> 22;
    return normalize(float3(i) / 511.0 + 1e-6);
}

float4 gpuColor(uint c) { return float4(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu, c >> 24) / 255.0; } // sRGB

struct LookVSOutput
{
    float4 position : SV_Position;
    float2 local : LOCAL; // -1..1, x across and y along
    float4 color : COLOR; // linear rgb, alpha
    float4 uv : TEXCOORD0; // of the two cells
    float3 world : WORLD;
    nointerpolation float3 right : AXIS0; // with up: the plane it lies in, for a rounded normal
    nointerpolation float3 up : AXIS1;
    nointerpolation uint2 what : WHAT; // flags, picture
    nointerpolation float4 style : STYLE; // softness, frame mix, share of life, random
    nointerpolation float3 light : LIGHT; // of the point lights, for a lit one: summed before (a loop over the light table here doesn't link on Adreno 6xx)
};

LookVSOutput lookVertex(Look p, uint vertexId, float3 light)
{
    FrameConstants f = loadFrame();
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, -1), float2(1, 1), float2(-1, 1) };
    float2 c = corners[vertexId];
    float3 toCamera = normalize(f.cameraPos.xyz - p.position);
    float3 right, up, world;
    bool segment = (p.flags & kLookSegment) != 0;
    float2 across = float2(p.size, (p.flags & kLookTall) ? p.sizeEnd : p.size); // of a square
    if (p.flags & kLookFlat)
    {
        float3 n = dot(p.axis, p.axis) > 1e-12 ? normalize(p.axis) : float3(0, 1, 0);
        float3 x = normalize(cross(abs(n.y) > 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), n));
        float3 y = cross(n, x);
        float s = sin(asfloat(p.rotation)), co = cos(asfloat(p.rotation));
        right = x * co + y * s;
        up = y * co - x * s;
        // Lifted a little toward the camera, or one that lies on the floor flickers with it
        float side = dot(n, f.cameraPos.xyz - p.position) < 0.0 ? -1.0 : 1.0;
        world = p.position + n * (side * 0.01) + (right * (c.x * across.x) + up * (c.y * across.y)) * 0.5;
    }
    else if (segment || dot(p.axis, p.axis) > 1e-12)
    {
        // Along its axis, turned about it toward the camera. A segment's ends turn with the path, so that the next one goes on without a gap
        up = p.axis;
        float3 along = segment ? unpackDirection(c.y < 0.0 ? p.rotation : p.frameMix) : up;
        float3 end = p.position + up * c.y;
        right = cross(along, normalize(f.cameraPos.xyz - end));
        float len = length(right);
        right = len > 1e-6 ? right / len : float3(1, 0, 0);
        if (p.flags & kLookSheet)
            right = along;
        world = end + right * (c.x * 0.5 * (c.y < 0.0 ? p.size : p.sizeEnd));
        up = normalize(up + 1e-9);
    }
    else
    {
        float s = sin(asfloat(p.rotation)), co = cos(asfloat(p.rotation));
        float2 d = c * across;
        float2 r = float2(d.x * co - d.y * s, d.x * s + d.y * co);
        up = abs(toCamera.y) > 0.99 ? float3(0, 0, 1) : float3(0, 1, 0);
        right = normalize(cross(up, toCamera));
        up = cross(toCamera, right);
        world = p.position + (right * r.x + up * r.y) * 0.5;
        float3 turned = right * co + up * s; // the picture's own axes, for the normal
        up = up * co - right * s;
        right = turned;
    }
    LookVSOutput o;
    o.position = mul(float4(world, 1.0), f.viewProj);
    o.local = c;
    o.color = lerp(lookColor(p.color), lookColor(p.colorEnd), c.y * 0.5 + 0.5);
    float2 t = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    o.uv = float4(lerp(p.uv0.xy, p.uv0.zw, t), lerp(p.uv1.xy, p.uv1.zw, t));
    o.world = world;
    o.right = right;
    o.up = up;
    o.what = uint2(p.flags, p.picture);
    o.style = float4(saturate(p.softness), segment ? 0.0 : saturate(asfloat(p.frameMix)), float(p.life & 0xFFFFu) / 65535.0, float(p.life >> 16) / 65535.0);
    o.light = light;
    return o;
}

LookVSOutput VSLook(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    Look p = loadLook(instanceId);
    bool lit = (p.flags & kLookLit) != 0 && pc.lightOffset != 0xFFFFFFFFu;
    return lookVertex(p, vertexId, lit ? loadFloat3(mkBuffer(pc.ring), pc.lightOffset + (pc.paletteOffset + instanceId) * 12) : 0.0);
}

// The particles of a GPU emitter (GpuParticles.hlsl). pc: instanceOffset = GpuParticles in the ring, paletteOffset = its state (g_buffers index)
LookVSOutput VSGpu(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint e = pc.instanceOffset, o = instanceId * kGpuState;
    float4 at = asfloat(mkBufferLoad4(pc.paletteOffset, o)), velocity = asfloat(mkBufferLoad4(pc.paletteOffset, o + 16u));
    uint4 more = mkBufferLoad4(pc.paletteOffset, o + 32u);
    if (at.w >= velocity.w) // gone, or a slot nothing was born into yet
    {
        LookVSOutput none = (LookVSOutput)0;
        none.position = float4(0.0, 0.0, -1.0, 1.0);
        return none;
    }
    float life = saturate(at.w / velocity.w);
    uint random = more.x;
    float4 style = loadFloat4(b, e + 192); // stretch, softness, cells, cells per second (0: once over its life)
    uint4 look = b.Load4(e + 208);         // flags, picture, state flags, columns | rows << 16
    float4 sizes = gpuCurve(b, e, 0u, life);
    float size = max(lerp(sizes.x, sizes.y, gpuMix(random, 1u)), 0.0);
    float t = life * float(kGpuCurveSteps - 1u);
    uint i = min((uint)t, kGpuCurveSteps - 2u);
    uint4 c = b.Load4(e + kGpuColors + i * 8u); // this step's two sides, the next one's
    float mixed = gpuMix(random, 5u);
    float4 color = lerp(lerp(gpuColor(c.x), gpuColor(c.y), mixed), lerp(gpuColor(c.z), gpuColor(c.w), mixed), t - float(i));
    if (look.z & kGpuLocal)
    {
        float4 q = loadFloat4(b, e + 16);
        at.xyz = loadFloat3(b, e) + gpuRotate(q, at.xyz);
        velocity.xyz = gpuRotate(q, velocity.xyz);
    }
    Look p = (Look)0;
    p.position = at.xyz;
    p.size = p.sizeEnd = size;
    p.axis = style.x > 0.0 && dot(velocity.xyz, velocity.xyz) > 1e-8 ? normalize(velocity.xyz) * (size * 0.5 + length(velocity.xyz) * style.x * 0.5) : 0.0;
    uint4 bytes = (uint4)(saturate(color) * 255.0 + 0.5);
    p.color = p.colorEnd = bytes.x | bytes.y << 8 | bytes.z << 16 | bytes.w << 24;
    p.rotation = more.y;
    p.softness = style.y;
    p.flags = look.x;
    p.picture = look.y;
    p.life = (uint)(life * 65535.0) | (random & 0xFFFF0000u);
    // The cells of the flipbook, row by row
    float cells = max(style.z, 1.0), cell = style.w > 0.0 ? at.w * style.w : life * cells * 0.9999;
    if (look.z & kGpuCellRandom) cell += gpuMix(random, 6u) * cells;
    float first = fmod(floor(cell), cells), next = style.w > 0.0 || (look.z & kGpuCellRandom) ? fmod(first + 1.0, cells) : min(first + 1.0, cells - 1.0);
    float2 grid = float2(max(look.w & 0xFFFFu, 1u), max(look.w >> 16, 1u));
    float2 a = float2(fmod(first, grid.x), floor(first / grid.x)) / grid, z = float2(fmod(next, grid.x), floor(next / grid.x)) / grid;
    p.uv0 = float4(a, a + 1.0 / grid);
    p.uv1 = float4(z, z + 1.0 / grid);
    p.frameMix = asuint(look.z & kGpuCellBlend ? frac(cell) : 0.0);
    return lookVertex(p, vertexId, float3(f16tof32(more.z), f16tof32(more.z >> 16), f16tof32(more.w))); // GpuParticles.hlsl lightsAt
}

float lookLinearDepth(float4 params, float z) { return params.w > 0.5 ? params.y / (z - params.x) : -z * params.z; } // Particle.hlsl linearDepth

float4 PSLook(LookVSOutput input) : SV_Target
{
    uint flags = input.what.x;
    bool segment = (flags & kLookSegment) != 0;
    float d = segment ? abs(input.local.x) : length(input.local);
    float edge = 1.0 - smoothstep(1.0 - max(input.style.x, 0.02), 1.0, d);
    float4 color = input.color;
    if (input.what.y != kNoTexture)
    {
        // A ribbon's picture repeats along it, not across
        float4 texel = segment ? mkSample2D(input.what.y, g_linearWrap, float2(clamp(input.uv.x, 0.002, 0.998), input.uv.y))
                               : mkSample2D(input.what.y, g_linearClamp, input.uv.xy);
        if (input.style.y > 0.0)
            texel = lerp(texel, mkSample2D(input.what.y, g_linearClamp, input.uv.zw), input.style.y);
        color *= float4(texel.a > 0.0 ? texel.rgb / texel.a : texel.rgb, texel.a); // pictures hold premultiplied alpha (render/Sprites.h)
    }
    else
        color.a *= edge;
#ifdef MK_PARTICLE_FILE
    ParticleSurface s;
    s.color = color.rgb;
    s.alpha = color.a;
    s.uv = input.local * float2(0.5, -0.5) + 0.5;
    s.worldPos = input.world;
    s.life = input.style.z;
    s.random = input.style.w;
    FrameConstants time = loadFrame();
    s.time = time.wind.w;
    surfParticle(s);
    color = float4(max(s.color, 0.0), saturate(s.alpha));
#endif
    if (color.a <= 0.001) discard;
    if (pc.highlight != 0u) // overdraw view: one more layer
        return float4(0.02, 0.008, 0.002, 0.0); // as Forward.hlsl
    FrameConstants f = loadFrame();
    if (flags & kLookLit)
    {
        // A ball seen from the front: its normal bends away to the sides. The light goes around it, as smoke scatters it
        float3 toCamera = normalize(f.cameraPos.xyz - input.world);
        float2 side = segment ? float2(input.local.x, 0.0) : input.local;
        float3 n = normalize(input.right * side.x + input.up * side.y + toCamera * sqrt(max(1.0 - dot(side, side), 0.05)));
        float sun = saturate(dot(n, f.sunDir.xyz) * 0.6 + 0.4) * sunShadow(f, input.world, toCamera);
        color.rgb *= ambientAt(f, input.world, n) + f.sunColor.rgb * sun + input.light;
    }
    float a = color.a * fogTransmittance(f, input.world);
    if ((flags >> 16) != 0u && pc.debugView != 0u)
    {
        float sceneZ = mkLoad2D(pc.debugView, int2(input.position.xy), 0).r;
        float behind = lookLinearDepth(f.depthParams, sceneZ) - lookLinearDepth(f.depthParams, input.position.z);
        a *= saturate(behind / (float(flags >> 16) * 0.001));
    }
    return float4(color.rgb * a, (flags & kLookAdditive) ? 0.0 : a);
}
