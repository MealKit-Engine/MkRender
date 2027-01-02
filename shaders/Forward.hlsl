// MealKit forward shading.
// Reads instance data (position/rotation/scale/color) from the upload ring and transforms in the vertex shader.
// The CPU builds no matrices and writes only 48-byte instances. Materials are glTF PBR metallic-roughness (vertex material index →
// material table in the upload ring → bindless textures). Lighting: sun (1~4 shadow cascades, drawn first by VSShadow/PSShadow) + point lights (up to 8 per object chosen by the CPU, shadows only from lights with a tile in the local shadow atlas)
// + ambient (SH of the sky HDRI, or a hemisphere gradient without one) + exponential fog.
// With a sky HDRI, VSSky/PSSky draw the skybox before 3D, and reflections read the baked cube (mip = roughness).
// With reflection probes, the vertex shader picks the one probe whose influence box contains the instance position and whose center is closest, and reads that cube instead of the sky reflection.
// Style presets (docs/CODING_MODEL.md "Shader code"): the lighting model is three build-time variants via LIGHTING_MODEL (PSMain),
// material features (outline/wind/rim/dissolve) are chosen in the shader via material table bits. Outline is the VSOutline/PSOutline pass
//   0 PBR: wrapped diffuse (squared half Lambert) + GGX specular   1 Toon: ramp texture diffuse + hard-edged highlight   2 Unlit: color as is

#include "Bindless.hlsli"

#ifndef LIGHTING_MODEL
#define LIGHTING_MODEL 0
#endif
#ifndef MK_BLEND
#define MK_BLEND 0 // 1: PSMain for the see-through part of lit kMaterialBlend materials (premultiplied, after everything solid)
#endif
#ifndef MK_MTOON
#define MK_MTOON 1 // 0: PSMain without the kMaterialToon look, for meshes that have no such material (Renderer.cpp GpuMesh::toon). Its code costs every pixel time, also where it never runs
#endif
#ifndef MK_PLAIN
#define MK_PLAIN 0 // 1: PSMain for the common case, without what !kPlain guards below: the frame uses none of it (Renderer.cpp plainLook). 2: the same plus probe GI and neither does the mesh (GpuMesh::plain)
#endif
static const bool kPlain = MK_PLAIN != 0;
static const bool kProbeGi = MK_PLAIN != 1;
#ifndef DEBUG_VIEWS
#define DEBUG_VIEWS 0 // 1: the view modes that exist only in builds with the debug UI (g_ForwardDebugPS)
#endif

static const uint kMaterialSurfaceVertex = 128u; // its surface shader moves vertices: only that shader's vertex variants draw it
static const uint kAllSurfaces = 0xFFFFFFFFu;     // pc.surface in debug views: draw everything where it stands
static const uint kMaterialOutline = 1u; // render::kMaterial* (Renderer.h)
static const uint kMaterialWind = 2u;
static const uint kMaterialRim = 4u;
static const uint kMaterialDissolve = 8u;
static const uint kMaterialBlend = 16u;
static const uint kMaterialDoubleSided = 32u;
static const uint kMaterialTerrain = 64u;
static const uint kMaterialGlow = 256u;
static const uint kMaterialSubsurface = 512u;
static const uint kMaterialWater = 1024u;
static const uint kMaterialWaterSheet = 8192u; // with kMaterialWater: WaterSurface.h's sheet, warped so its vertices are dense near the camera
static const uint kMaterialToon = 32768u; // the Toon struct below: MToon shading, whatever the lighting model (but Unlit)
static const uint kMaterialLitBlend = 16384u; // kMaterialBlend shaded like the solid materials, not magic (Renderer.cpp toGpu sets it)
static const uint kTerrainLayers8 = 4096u; // terrain with eight layers (Renderer.cpp toGpu)
static const uint kMaterialUnlit = 4096u;  // the same bit on everything else

struct Instance // 64 bytes (render::InstanceData)
{
    float3 position;
    uint color;      // RGBA8 (sRGB), A unused
    float4 rotation; // quaternion
    float3 scale;
    uint flags;      // bit0: checker pattern, bit1: selection highlight, bit2: previous transform set (velocity pass), bit3~7: emissive (render::instanceEmissive), bit8~9: LOD (editor view mode),
                     // bit10~15: glow (render::instanceGlow), bit16~23: flash, bit24~31: dissolve progress (render::instanceFlash/instanceDissolve)
    float3 prevPosition;
    uint prevRotation; // 10:10:10 snorm xyz (render::packRotation)
};

struct FrameConstants // 1056 bytes (Renderer.cpp FrameConstants)
{
    float4x4 viewProj;
    float4 cameraPos;
    float4 sunDir;      // direction toward the sun
    float4 sunColor;
    float4 skyColor;
    float4 groundColor;
    float4 fogColor;    // a = fog density
    float4 screenTint;  // screen flash (rgb linear color, a = strength): flash from the feedback table
    uint4 materials;    // x = material table ring offset, y = count
    float4 wind;        // xy = horizontal direction (world xz), z = strength, w = view time (seconds)
    uint4 style;        // x = toon ramp texture (bindless), y = hatch spacing in pixels (float bits), z = hatch strength (0 = off), w = hatch threshold
    float4x4 invViewProj; // skybox: screen → world
    uint4 env;          // x = sky cube, y = reflection cube (g_cubes), z = reflection mip count, w = present (1 sky HDRI, 2 procedural sky)
    float4 envParams;   // x = intensity, y = cos(rotation), z = sin(rotation)
    float4 sh[9];       // ambient SH (rgb)
    uint4 probes;       // y = reflection probe count (the CPU picks one per instance: the per-instance picks)
    uint4 lights;       // x = point light table ring offset, y = count (64-byte entries: position xyz, range, color rgb (× intensity), cookie texture, direction xyz, cone = cos(outer) | cos(inner) << 16 as 16-bit unorm, 0 = point light, shadow tile or 0xFFFFFFFF, 3 spare); z = local shadow table ring offset (96 bytes per tile: viewProj, atlas rect, params), w = local shadow atlas texture (0 = none)
    float4x4 shadowViewProj[4]; // per cascade world → shadow clip (2 and 3 are loaded from the end of the buffer)
    float4 shadowForward; // camera forward direction (cascade selection)
    float4 shadowSplits;  // x = cascade 0 end distance, y = last cascade end distance, z/w = world size of a cascade 0/1 texel
    uint4 shadow;         // x = shadow map (bindless), y = cascade count (0 = none), z = size of one cascade
    float4 depthParams;   // depth buffer value → view depth (Particle.hlsl linearDepth)
    float4 heightFog;     // x = density at the base height (0 = off), y = base height, z = falloff (1/m), w = max opacity
    uint4 cluster;        // Forward+: x = cluster list buffer (g_buffers index + 1, 0 = off: the per-object picks are used), y = tiles x, z = tiles y, w = slices
    float4 clusterView;   // Forward+: x, y = scene viewport origin in target pixels, z = near depth, w = far depth of the slices
    uint4 cluster2;       // Forward+: x = tile size in pixels, y = lights kept per cluster
    float4 giOrigin;      // probe GI: xyz = where probe cell 0 of every level starts, w = intensity
    float4 giSpacing;     // xyz = distance between the probes of level 0 (doubles per level), w = number of the current grid (1-127)
    uint4 giGrid;         // x = probe buffer (g_buffers index + 1, 0 = off), y = levels, z = ring offset of the level table (giLevel), w = 1: the grid follows the camera
    float4 shadowOrigin;  // xyz = the camera the cascades were planned for (the main view's, also in the probe faces)
    uint4 water;          // x = water ripple table ring offset, y = count (32-byte entries: position xyz, age, strength, 3 spare); z = water area table ring offset, w = count (48-byte entries: min xyz, caustics, max xyz, wet band, flow xyz, 0)
    float4 waterView;     // the view's viewport in scene target pixels x, y, width, height
    uint4 water2;         // x = planar reflection texture (bindless index + 1, 0 = none)
    float4 waterPlane;    // x = mirror height, y = 1 in the mirrored pass (pixels below the height are dropped)
    float4 shadowFar;     // x/y = cascade 1/2 end distance (3 and 4 cascades), z/w = world size of a cascade 2/3 texel
    float4 shadowFilter;  // x = cascade blend fraction (0 = off), y = 1: the 6×6 tent filter
    float4 sky;           // procedural sky: x = haze, y = cos(sun disk radius) (2 = no disk), z = disk brightness, w = intensity
};

static const uint kNoTexture = 0xFFFFFFFFu;
struct Material // the first 224 of 384 bytes (Renderer.cpp MaterialGpu); loadToon, loadHull and loadToonExtras read the rest
{
    float4 baseColor;
    float3 emissive;
    float alphaCutoff;
    float metallic;
    float roughness;
    float normalScale;
    uint features;  // kMaterial* bits
    uint4 textures; // baseColor, normal, metallicRoughness, emissive
    float3 outlineColor;
    float outlineWidth;
    float3 rimColor;
    float rimStrength;
    float3 dissolveColor;
    float dissolveEdge;
    float windStrength;
    float3 glow;    // kMaterialGlow: depth, speed (pulses per second), flicker
    float3 sssTint; // kMaterialSubsurface: color of the wrapped light
    float sssWrap;  // how far past the terminator the light wraps (0..1)
    float4 surfaceParams[4]; // surface shaders' input.params
    uint occlusionTexture;   // R = ambient occlusion (kNoTexture = none); it and the clear coat are read only with physically based shading
    float occlusionStrength;
    float clearcoat;         // 0 = none
    float clearcoatRoughness;
};

struct PushConstants
{
    uint ring;           // g_buffers[] index of the upload ring
    uint frameOffset;    // FrameConstants offset
    uint instanceOffset; // offset of this draw's Instance array
    uint debugView;      // render::DebugView: 0 none, 1 wireframe, 2 normals, 3 LOD, 4 overdraw, 5 material features, 6+ DEBUG_VIEWS only
    uint lightOffset;    // ring offset of the per-instance picks (12 bytes: 8 point light indices (0xFF = end), reflection probe cube + 1)
    uint paletteOffset;  // skinned mesh: ring offset of the joint palette (three rows per joint = 48 bytes)
    uint highlight;      // material table index + 1 to tint (Look Dev [Materials] page), 0 = none
    uint surface; // surface shader id of this draw (0 = none): pixels of materials with another id are dropped. MK_BLEND and PSMagic: the material this draw is for
    float4 boxCenter;    // mesh quantization box: position = boxCenter + snorm * boxExtent (Renderer.cpp GpuVertex); w: vertexOffset below
    float4 boxExtent;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc : register(b0);

FrameConstants loadFrame()
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.frameOffset;
    FrameConstants f;
    // Row-major matrices (a line in CPU memory = a matrix row)
    f.viewProj = float4x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32), loadFloat4(b, o + 48));
    f.cameraPos = loadFloat4(b, o + 64);
    f.sunDir = loadFloat4(b, o + 80);
    f.sunColor = loadFloat4(b, o + 96);
    f.skyColor = loadFloat4(b, o + 112);
    f.groundColor = loadFloat4(b, o + 128);
    f.fogColor = loadFloat4(b, o + 144);
    f.screenTint = loadFloat4(b, o + 160);
    f.materials = b.Load4(o + 176);
    f.wind = loadFloat4(b, o + 192);
    f.style = b.Load4(o + 208);
    f.invViewProj = float4x4(loadFloat4(b, o + 224), loadFloat4(b, o + 240), loadFloat4(b, o + 256), loadFloat4(b, o + 272));
    f.env = b.Load4(o + 288);
    f.envParams = loadFloat4(b, o + 304);
    [unroll] for (uint i = 0; i < 9; ++i)
        f.sh[i] = loadFloat4(b, o + 320 + i * 16);
    f.probes = b.Load4(o + 464);
    f.lights = b.Load4(o + 480);
    [unroll] for (uint c = 0; c < 2; ++c)
        f.shadowViewProj[c] = float4x4(loadFloat4(b, o + 496 + c * 64), loadFloat4(b, o + 512 + c * 64), loadFloat4(b, o + 528 + c * 64),
                                       loadFloat4(b, o + 544 + c * 64));
    f.shadowForward = loadFloat4(b, o + 624);
    f.shadowSplits = loadFloat4(b, o + 640);
    f.shadow = b.Load4(o + 656);
    f.depthParams = loadFloat4(b, o + 672);
    f.heightFog = loadFloat4(b, o + 688);
    f.cluster = b.Load4(o + 704);
    f.clusterView = loadFloat4(b, o + 720);
    f.cluster2 = b.Load4(o + 736);
    f.giOrigin = loadFloat4(b, o + 752);
    f.giSpacing = loadFloat4(b, o + 768);
    f.giGrid = b.Load4(o + 784);
    f.shadowOrigin = loadFloat4(b, o + 800);
    f.water = b.Load4(o + 816);
    f.waterView = loadFloat4(b, o + 832);
    f.water2 = b.Load4(o + 848);
    f.waterPlane = loadFloat4(b, o + 864);
    [unroll] for (uint c = 0; c < 2; ++c)
        f.shadowViewProj[2 + c] = float4x4(loadFloat4(b, o + 880 + c * 64), loadFloat4(b, o + 896 + c * 64), loadFloat4(b, o + 912 + c * 64),
                                           loadFloat4(b, o + 928 + c * 64));
    f.shadowFar = loadFloat4(b, o + 1008);
    f.shadowFilter = loadFloat4(b, o + 1024);
    f.sky = loadFloat4(b, o + 1040);
    return f;
}

static const uint kMaterialBytes = 384u;
Material loadMaterial(FrameConstants frame, uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = frame.materials.x + min(index, frame.materials.y - 1) * kMaterialBytes;
    Material m;
    m.baseColor = loadFloat4(b, o);
    float4 e = loadFloat4(b, o + 16);
    m.emissive = e.xyz;
    m.alphaCutoff = e.w;
    float4 p = loadFloat4(b, o + 32);
    m.metallic = p.x;
    m.roughness = p.y;
    m.normalScale = p.z;
    m.features = asuint(p.w);
    m.textures = b.Load4(o + 48);
    float4 outline = loadFloat4(b, o + 64), rim = loadFloat4(b, o + 80), dissolve = loadFloat4(b, o + 96);
    m.outlineColor = outline.xyz;
    m.outlineWidth = outline.w;
    m.rimColor = rim.xyz;
    m.rimStrength = rim.w;
    m.dissolveColor = dissolve.xyz;
    m.dissolveEdge = dissolve.w;
    m.windStrength = asfloat(b.Load(o + 112));
    m.glow = float3(asfloat(b.Load(o + 116)), asfloat(b.Load(o + 120)), asfloat(b.Load(o + 124)));
    float4 sss = loadFloat4(b, o + 128);
    m.sssTint = sss.xyz;
    m.sssWrap = sss.w;
    [unroll] for (uint i = 0; i < 4; ++i)
        m.surfaceParams[i] = loadFloat4(b, o + 144 + i * 16);
    uint4 extra = b.Load4(o + 208);
    m.occlusionTexture = extra.x;
    m.occlusionStrength = asfloat(extra.y);
    m.clearcoat = asfloat(extra.z);
    m.clearcoatRoughness = asfloat(extra.w);
    return m;
}

// kMaterialToon (MaterialData has what the values mean)
struct Toon
{
    float3 shadeColor;
    float shadingShift;
    float shadingToony;
    float receiveShadow;
    float giEqualization;
    float shadingShiftTextureScale;
    uint3 textures; // shade multiply, shading shift, ramp
};
Toon loadToon(FrameConstants frame, uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = frame.materials.x + min(index, frame.materials.y - 1) * kMaterialBytes + 224;
    float4 shade = loadFloat4(b, o), look = loadFloat4(b, o + 16);
    Toon t;
    t.shadeColor = shade.xyz;
    t.shadingShift = shade.w;
    t.shadingToony = look.x;
    t.receiveShadow = look.y;
    t.giEqualization = look.z;
    t.shadingShiftTextureScale = look.w;
    t.textures = b.Load3(o + 32);
    return t;
}

// How the outline's hull is made: x = width texture, y = width mode (1 = a share of the picture's height), z = lighting mix (float bits), w = smoothed normals
uint4 loadHull(FrameConstants frame, uint index)
{
    return mkBuffer(pc.ring).Load4(frame.materials.x + min(index, frame.materials.y - 1) * kMaterialBytes + 268);
}

// What kMaterialToon adds to MToon's shading, and which of it the material uses (kToon* bits; all off: nothing more is read)
static const uint kToonMatcap = 1u, kToonRim = 2u, kToonHair = 4u, kToonFace = 8u; // Renderer.cpp toGpu
uint toonExtras(FrameConstants frame, uint index)
{
    return mkBufferLoad(pc.ring, frame.materials.x + min(index, frame.materials.y - 1) * kMaterialBytes + 284);
}
struct ToonExtras
{
    float3 matcapColor;
    uint matcapTexture;
    float3 rimColor;
    float rimPower;
    float rimLift;
    float rimLightingMix;
    uint rimTexture;
    uint faceTexture;
    float3 hairColor;
    float hairPosition;
    float hairWidth;
    float hairSoftness;
    uint hairTexture;
    uint hairShiftTexture;
    float hairShiftScale;
    float faceCenter;
};
ToonExtras loadToonExtras(FrameConstants frame, uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = frame.materials.x + min(index, frame.materials.y - 1) * kMaterialBytes + 288;
    float4 matcap = loadFloat4(b, o), rim = loadFloat4(b, o + 16), look = loadFloat4(b, o + 32), hair = loadFloat4(b, o + 48), band = loadFloat4(b, o + 64);
    ToonExtras t;
    t.matcapColor = matcap.xyz;
    t.matcapTexture = asuint(matcap.w);
    t.rimColor = rim.xyz;
    t.rimPower = rim.w;
    t.rimLift = look.x;
    t.rimLightingMix = look.y;
    t.rimTexture = asuint(look.z);
    t.faceTexture = asuint(look.w);
    t.hairColor = hair.xyz;
    t.hairPosition = hair.w;
    t.hairWidth = band.x;
    t.hairSoftness = band.y;
    t.hairTexture = asuint(band.z);
    t.hairShiftTexture = asuint(band.w);
    t.hairShiftScale = asfloat(b.Load(o + 80));
    t.faceCenter = asfloat(b.Load(o + 84));
    return t;
}

// Meters one pixel covers at this clip space w (an orthographic view: 1)
float pixelSize(FrameConstants frame, float w)
{
    float perMeter = length(float3(frame.viewProj[0][1], frame.viewProj[1][1], frame.viewProj[2][1]));
    return 2.0 * abs(w) / max(perMeter * frame.waterView.w, 1e-6);
}

// In pixels: a thinner outline would miss pixels and look dotted. It is drawn this wide, and PSOutline gives it that much less of its color
static const float kThinnestOutline = 1.5;

// The outline's width in meters at a point, as the material has it
float outlineWidthAt(FrameConstants frame, Material mat, uint4 hull, float2 uv, float pixel)
{
    float width = mat.outlineWidth;
    if (hull.y == 1u) // a share of the picture's height
        width *= pixel * frame.waterView.w;
    return hull.x != kNoTexture ? width * mkSampleLevel2D(hull.x, g_linearWrap, uv, 0).g : width;
}

// MK_GPU_CULLED (Renderer::setGpuCulling): the instances and picks come from the culling pass's output buffer (g_buffers[pc.paletteOffset],
// free for static meshes), instanceOffset and lightOffset being offsets in it
#ifndef MK_GPU_CULLED
#define MK_GPU_CULLED 0
#endif

Instance loadInstance(uint index)
{
#if MK_GPU_CULLED
    uint at = pc.instanceOffset + index * 64;
    uint4 a = mkBufferLoad4(pc.paletteOffset, at), r = mkBufferLoad4(pc.paletteOffset, at + 16);
    uint4 s = mkBufferLoad4(pc.paletteOffset, at + 32), p = mkBufferLoad4(pc.paletteOffset, at + 48);
    Instance i;
    i.position = asfloat(a.xyz);
    i.color = a.w;
    i.rotation = asfloat(r);
    i.scale = asfloat(s.xyz);
    i.flags = s.w;
    i.prevPosition = asfloat(p.xyz);
    i.prevRotation = p.w;
    return i;
#else
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.instanceOffset + index * 64;
    Instance i;
    i.position = loadFloat3(b, o);
    i.color = b.Load(o + 12);
    i.rotation = loadFloat4(b, o + 16);
    i.scale = loadFloat3(b, o + 32);
    i.flags = b.Load(o + 44);
    i.prevPosition = loadFloat3(b, o + 48);
    i.prevRotation = b.Load(o + 60);
    return i;
#endif
}

struct VSInput
{
    float4 position : POSITION; // snorm in the mesh box (pc.boxCenter/boxExtent); w = x of the outline's octahedral normal
    float2 normal : NORMAL;     // octahedral snorm
    float4 color : COLOR; // vertex color (sRGB, glTF COLOR_0). Alpha is wind strength
    float2 uv : TEXCOORD;
    uint2 material : MATERIAL; // x = material table index, y = y of the outline's octahedral normal (snorm16 bits)
#if SKINNED
    uint4 joints : JOINTS;   // four joint indices (palette slots)
    float4 weights : WEIGHTS; // sum 1
    uint vertexId : SV_VertexID; // draws start at vertex 0, so it is the index into the mesh's vertices on every backend
#endif
    uint instanceId : SV_InstanceID;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
    float3 localPos : LOCALPOS; // dissolve pattern (moves with the object)
    float3 normal : NORMAL;
    float3 albedo : COLOR; // instance color × vertex color (material base color is in the pixel shader); terrain: instance color only
    float4 splat : SPLAT;  // raw vertex color: terrain layer weights (kMaterialTerrain)
    float2 uv : TEXCOORD;
    nointerpolation uint flags : FLAGS;
    nointerpolation uint material : MATERIAL;
    nointerpolation uint probe : PROBE; // reflection probe cube index | mip count << 24 (0 = sky reflection)
    nointerpolation uint2 lights : LIGHTS; // 8 point light indices (bytes, 0xFF = end)
    float3 headUp : HEADUP;  // kToonHair: the model's up where its joints and the instance have turned it (else 0)
    float2 faceSun : FACESUN; // kToonFace: the sun's direction as the face has it: to the right of who looks at it, and straight ahead of it (else 0)
};

float3 rotateByQuat(float4 q, float3 v)
{
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// Octahedral normal (Renderer.cpp quantize): unfold the lower half
float3 decodeOctahedral(float2 e)
{
    float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

#if SKINNED
// Offsets of the first vertices of the mesh in its bind pose, added before the skin (blend shapes, cloth: DrawList::addSkinned).
// Ring block at asuint(pc.boxCenter.w) while pc.boxExtent.w is not 0: [count, position scale, normal scale, last frame's vertices follow (0/1)],
// then 12 bytes per vertex: position and normal as six snorm16. Last frame's vertices (velocity) come right after this frame's
bool vertexOffset(uint vertexId, bool previous, out float3 position, out float3 normal)
{
    position = 0.0;
    normal = 0.0;
    if (pc.boxExtent.w == 0.0)
        return false;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = asuint(pc.boxCenter.w);
    uint4 head = b.Load4(o);
    if (vertexId >= head.x)
        return false;
    uint index = vertexId + (previous && head.w != 0 ? head.x : 0);
    uint3 v = b.Load3(o + 16 + index * 12);
    int3 low = int3(v << 16) >> 16, high = int3(v) >> 16;
    position = float3(low.x, high.x, low.y) * (asfloat(head.y) / 32767.0);
    normal = float3(high.y, low.z, high.z) * (asfloat(head.z) / 32767.0);
    return true;
}
#endif

float3 unpackAlbedo(uint c)
{
    float3 srgb = float3(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF) / 255.0;
    return srgb * srgb; // sRGB -> linear approximation (gamma 2.0)
}

// Water waves (kMaterialWater): four directional sines in world xz, so the vertex shader and the pixel shader agree and neighbouring water meshes line up.
// Returns (height, dh/dx, dh/dz). Wavelengths and amplitudes fall off per wave, speed follows deep water (omega = sqrt(g k)) times the material's speed
static const float2 kWaterDir[4] = {float2(0.8, 0.6), float2(-0.6, 0.8), float2(0.28, -0.96), float2(-0.96, -0.28)};
static const float4 kWaterLen = float4(1.0, 0.62, 0.39, 0.23);
static const float4 kWaterAmp = float4(1.0, 0.6, 0.35, 0.2);
// spacing: meters between the points it is taken at; waves too short for that fade out instead of flickering (0 = all of them)
float3 waterWave(float2 xz, float t, float amp, float wavelength, float speed, float spacing)
{
    float3 r = 0.0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float k = 6.2831853 / (wavelength * kWaterLen[i]);
        float a = amp * kWaterAmp[i] * saturate(1.5 - 3.0 * spacing / (wavelength * kWaterLen[i]));
        float phase = k * dot(kWaterDir[i], xz) - speed * sqrt(9.81 * k) * t + float(i) * 1.7;
        float s, c;
        sincos(phase, s, c);
        r.x += a * s;
        r.yz += (a * k * c) * kWaterDir[i];
    }
    return r;
}

// The sheet of a water object (WaterSurface.h, kMaterialWaterSheet): a unit grid stretched over the box, its lines close together near the camera and
// far apart toward the horizon (evenly spaced in asinh of the distance), so one mesh does for a pond and for a sea. The edges stay exactly on the
// box. spacing = meters between neighbouring vertices here
static const float kWaterSheetCells = 160.0; // WaterSurface.h
float2 asinh2(float2 x) { return sign(x) * log(abs(x) + sqrt(x * x + 1.0)); }
float2 waterSheetPoint(float2 unit, float2 size, float2 camera, out float spacing)
{
    const float near = 6.0; // meters around the camera with the finest cells
    float2 c = clamp(camera, -0.5 * size, 0.5 * size);
    float2 lo = asinh2((-0.5 * size - c) / near), hi = asinh2((0.5 * size - c) / near);
    float2 w = lerp(lo, hi, saturate(unit + 0.5));
    float2 away = near * sinh(w);
    float2 cell = (hi - lo) / kWaterSheetCells * sqrt(away * away + near * near);
    spacing = max(cell.x, cell.y);
    return c + away;
}

// Draws of a surface shader that moves vertices keep only its materials; every other draw drops those materials
bool surfaceHidden(uint features)
{
#ifdef MK_SURFACE_VERTEX
    return (features >> 16) != pc.surface;
#else
    return (features & kMaterialSurfaceVertex) != 0 && pc.surface != kAllSurfaces;
#endif
}

// kMaterialBlend materials are drawn in two parts. Where they are as good as opaque they are drawn with the solid meshes and write depth, so hair or a
// whole body exported as "blend" hides what is behind it, casts shadows and gets its outline; the rest is blended after everything solid (MK_BLEND).
// Magic (static meshes only: pc.paletteOffset is 0 for those) and water have no solid part
static const float kSolidAlpha = 0.98; // Renderer.cpp kSolidAlpha
static const float kBlendShadowAlpha = 0.5; // a shadow map has no half shadows: denser parts cast one
bool isMagic(Material mat) { return (mat.features & (kMaterialBlend | kMaterialLitBlend)) == kMaterialBlend && pc.paletteOffset == 0u; }
// The vertex color's alpha is opacity too (glTF), unless it is the wind's strength
float blendAlpha(Material mat, float alpha, float vertexAlpha) { return (mat.features & kMaterialWind) ? alpha : alpha * vertexAlpha; }
bool belowBlend(Material mat, float alpha, float vertexAlpha, float least)
{
    return (mat.features & kMaterialBlend) && (isMagic(mat) || blendAlpha(mat, alpha, vertexAlpha) < least);
}

#ifdef MK_SURFACE_VERTEX // the file's "//@vertex <max meters>"
float3 surfaceOffset(VSInput input, Instance inst, Material mat, FrameConstants frame, float3 world, float3 normal)
{
    VertexInput v;
    v.worldPos = world;
    v.objectPos = inst.position;
    v.normal = normalize(normal);
    v.uv = input.uv;
    v.color = input.color;
    v.time = frame.wind.w;
    v.params = mkSurfaceParams(mat.surfaceParams);
    float3 offset = surfOffset(v);
    float len = length(offset);
    return len > float(MK_SURFACE_VERTEX) ? offset * (float(MK_SURFACE_VERTEX) / len) : offset;
}
#endif

VSOutput transformVertex(VSInput input, bool outline)
{
    Instance inst = loadInstance(input.instanceId);
    FrameConstants frame = loadFrame();
    Material mat = loadMaterial(frame, input.material.x);
    float3 local = pc.boxCenter.xyz + input.position.xyz * pc.boxExtent.xyz, localNormal = decodeOctahedral(input.normal);
    // The outline's hull may follow smoothed normals of its own; the surface's are still what wind, surface shaders and the lighting get
    uint4 hull = outline ? loadHull(frame, input.material.x) : uint4(0u, 0u, 0u, 0u);
    float3 hullNormal = outline ? decodeOctahedral(float2(input.position.w, max(float(int(input.material.y << 16) >> 16) / 32767.0, -1.0))) : localNormal;
    uint extras = (mat.features & kMaterialToon) ? toonExtras(frame, input.material.x) : 0u;
    float3 modelX = float3(1.0, 0.0, 0.0), modelY = float3(0.0, 1.0, 0.0), modelZ = float3(0.0, 0.0, 1.0); // the model's axes where this vertex is
#if SKINNED
    float3 offsetPosition, offsetNormal;
    if (vertexOffset(input.vertexId, false, offsetPosition, offsetNormal))
    {
        local += offsetPosition;
        localNormal = normalize(localNormal + offsetNormal + float3(0.0, 1e-6, 0.0));
        hullNormal = normalize(hullNormal + offsetNormal + float3(0.0, 1e-6, 0.0));
    }
    // Skin: weighted sum of the four joints' palette matrices (CPU asset::skinPalette, MealKit coordinates). Normals use the same matrix (assumes no non-uniform scale)
    {
        ByteAddressBuffer b = mkBuffer(pc.ring);
        float3x4 skin = (float3x4)0;
        [unroll] for (uint k = 0; k < 4; ++k)
        {
            uint o = pc.paletteOffset + input.joints[k] * 48;
            skin += float3x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32)) * input.weights[k];
        }
        local = mul(skin, float4(local, 1.0));
        localNormal = mul((float3x3)skin, localNormal);
        hullNormal = mul((float3x3)skin, hullNormal);
        if (extras & (kToonHair | kToonFace))
        {
            modelX = mul((float3x3)skin, modelX);
            modelY = mul((float3x3)skin, modelY);
            modelZ = mul((float3x3)skin, modelZ);
        }
    }
#endif
    float3 world = rotateByQuat(inst.rotation, local * inst.scale) + inst.position;
    float3 normal = rotateByQuat(inst.rotation, localNormal / inst.scale);

    if (mat.features & kMaterialWind) // wind: vertex alpha = strength (paint root 0, tip 1). Phase varies by position so things don't sway in unison
    {
        float phase = dot(world.xz, float2(0.37, 0.23));
        float t = frame.wind.w;
        float sway = sin(t * 1.7 + phase) * 0.7 + sin(t * 3.3 + phase * 1.9) * 0.3;
        world.xz += frame.wind.xy * (sway * input.color.a * mat.windStrength * frame.wind.z);
    }
    float waterStep = 0.0;
    if ((mat.features & (kMaterialWater | kMaterialWaterSheet)) == (kMaterialWater | kMaterialWaterSheet))
        world.xz = inst.position.xz + waterSheetPoint(local.xz, abs(inst.scale.xz), frame.cameraPos.xz - inst.position.xz, waterStep);
    if ((mat.features & kMaterialWater) && mat.rimColor.x > 0.0 && mat.rimColor.y > 0.01) // water: rimColor = (wave height, wavelength, speed); a horizontal sheet
    {
        float3 w = waterWave(world.xz, frame.wind.w, mat.rimColor.x, mat.rimColor.y, mat.rimColor.z, waterStep);
        world.y += w.x;
        normal = float3(-w.y, 1.0, -w.z);
    }
#ifdef MK_SURFACE_VERTEX
    world += surfaceOffset(input, inst, mat, frame, world, normal);
#endif
    if (outline)
    {
        float pixel = pixelSize(frame, mul(float4(world, 1.0), frame.viewProj).w);
        float width = outlineWidthAt(frame, mat, hull, input.uv, pixel);
        float thinnest = pixel * kThinnestOutline;
        if (width > 0.0 && width < thinnest) // none stays none
            width = lerp(width, thinnest, saturate(width / thinnest * 10.0));
        world += normalize(hull.w != 0u ? rotateByQuat(inst.rotation, hullNormal / inst.scale) : normal) * width;
    }

    VSOutput o;
    o.position = mul(float4(world, 1.0), frame.viewProj);
    if (outline && !(mat.features & kMaterialOutline))
        o.position = float4(0.0, 0.0, 0.0, 0.0); // the rasterizer discards zero-area triangles
    if (surfaceHidden(mat.features))
        o.position = float4(0.0, 0.0, 0.0, 0.0);
    o.worldPos = world;
    o.localPos = local;
    o.normal = normal;
    o.albedo = unpackAlbedo(inst.color) * (input.color.rgb * input.color.rgb);
    o.splat = input.color;
    if (mat.features & kMaterialTerrain)
        o.albedo = unpackAlbedo(inst.color);
    o.uv = input.uv;
    o.flags = inst.flags;
    o.material = input.material.x;
    // Lights and reflection probe picked per instance on the CPU (Renderer::drawInstances)
    uint3 picks = uint3(0xFFFFFFFFu, 0xFFFFFFFFu, 0u);
    if (frame.lights.y != 0 || frame.probes.y != 0)
#if MK_GPU_CULLED
    {
        uint at = pc.lightOffset + input.instanceId * 12;
        picks = uint3(mkBufferLoad(pc.paletteOffset, at), mkBufferLoad(pc.paletteOffset, at + 4), mkBufferLoad(pc.paletteOffset, at + 8));
    }
#else
        picks = mkBuffer(pc.ring).Load3(pc.lightOffset + input.instanceId * 12);
#endif
    o.lights = picks.xy;
    o.probe = picks.z;
    o.headUp = (extras & kToonHair) ? rotateByQuat(inst.rotation, normalize(modelY)) : float3(0.0, 0.0, 0.0);
    o.faceSun = (extras & kToonFace) ? float2(-dot(rotateByQuat(inst.rotation, normalize(modelX)), frame.sunDir.xyz), dot(rotateByQuat(inst.rotation, normalize(modelZ)), frame.sunDir.xyz))
                                     : float2(0.0, 0.0);
    return o;
}

// Velocity of things that move on their own (Renderer::setTaa / setMotionBlur; the camera's part is the fullscreen PSVelocity of Taa.hlsl): the instances that carry a previous
// transform are drawn again into the velocity target. The position is the scene's (same matrix, so the depth is the scene's and PSVelocityObj can test against it),
// cur and prev are the unjittered clip positions now and with last frame's transform and view projection (ring block at pc.lightOffset: cur, prev, viewport)
struct VelocityOut
{
    float4 position : SV_Position;
    float4 cur : CURCLIP;
    float4 prev : PREVCLIP;
};

float4 unpackPrevRotation(uint p)
{
    float3 v = float3(int(p << 22) >> 22, int(p << 12) >> 22, int(p << 2) >> 22) / 511.0;
    return float4(v, sqrt(max(1.0 - dot(v, v), 0.0)));
}

#if SKINNED
// A point skinned by a palette (ring offset), the same weighted sum as transformVertex
float3 skinPoint(VSInput input, float3 p, uint paletteOffset)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float3x4 skin = (float3x4)0;
    [unroll] for (uint k = 0; k < 4; ++k)
    {
        uint o = paletteOffset + input.joints[k] * 48;
        skin += float3x4(loadFloat4(b, o), loadFloat4(b, o + 16), loadFloat4(b, o + 32)) * input.weights[k];
    }
    return mul(skin, float4(p, 1.0));
}
float3 skinDirection(VSInput input, float3 d, uint paletteOffset)
{
    return skinPoint(input, d, paletteOffset) - skinPoint(input, float3(0.0, 0.0, 0.0), paletteOffset);
}
#endif

// Skinned meshes (SKINNED=1): pc.paletteOffset is this frame's palette and pc.highlight last frame's. An instance without kInstancePrev moves only by its animation
VelocityOut VSVelocity(VSInput input)
{
    Instance inst = loadInstance(input.instanceId);
    FrameConstants frame = loadFrame();
    float3 local = pc.boxCenter.xyz + input.position.xyz * pc.boxExtent.xyz;
    float3 prevLocal = local;
#if SKINNED
    float3 offsetPosition, offsetNormal;
    vertexOffset(input.vertexId, true, offsetPosition, offsetNormal);
    prevLocal += offsetPosition;
    vertexOffset(input.vertexId, false, offsetPosition, offsetNormal);
    local += offsetPosition;
    prevLocal = skinPoint(input, prevLocal, pc.highlight);
    local = skinPoint(input, local, pc.paletteOffset);
#endif
    const bool hasPrev = (inst.flags & 4u) != 0; // kInstancePrev
    float3 world = rotateByQuat(inst.rotation, local * inst.scale) + inst.position;
    float3 prevWorld = hasPrev ? rotateByQuat(unpackPrevRotation(inst.prevRotation), prevLocal * inst.scale) + inst.prevPosition
                               : rotateByQuat(inst.rotation, prevLocal * inst.scale) + inst.position;
    Material mat = loadMaterial(frame, input.material.x);
    const bool seeThrough = belowBlend(mat, mat.baseColor.a, 1.0, kSolidAlpha); // the velocity stays that of what shows through
#ifdef MK_SURFACE_VERTEX
    // Both frames with this frame's time: the velocity is the object's movement, not the shader's own
    float3 localNormal = decodeOctahedral(input.normal);
#if SKINNED
    localNormal += offsetNormal;
    localNormal = skinDirection(input, localNormal, pc.paletteOffset);
#endif
    float3 normal = rotateByQuat(inst.rotation, localNormal / inst.scale);
    prevWorld += surfaceOffset(input, inst, mat, frame, prevWorld, normal);
    world += surfaceOffset(input, inst, mat, frame, world, normal);
#endif
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint c = pc.lightOffset;
    float4x4 cur = float4x4(loadFloat4(b, c), loadFloat4(b, c + 16), loadFloat4(b, c + 32), loadFloat4(b, c + 48));
    float4x4 prev = float4x4(loadFloat4(b, c + 64), loadFloat4(b, c + 80), loadFloat4(b, c + 96), loadFloat4(b, c + 112));
    VelocityOut o;
    o.position = mul(float4(world, 1.0), frame.viewProj);
    o.cur = mul(float4(world, 1.0), cur);
    o.prev = mul(float4(prevWorld, 1.0), prev);
    if (seeThrough || surfaceHidden(mat.features))
        o.position = float4(0.0, 0.0, 0.0, 0.0);
    return o;
}

// The same encoding as Taa.hlsl PSVelocity: R = |x|, G = |y| in pixels (previous minus current), B = sign bits (1 = x negative, 2 = y negative, 4 = off screen)
float4 PSVelocityObj(VelocityOut input) : SV_Target
{
    float sceneZ = mkLoad2D(pc.debugView, int2(input.position.xy), 0).r; // pc.debugView: the scene depth texture
    if (input.position.z < sceneZ * 0.995) // hidden behind something nearer (reversed-Z: larger is nearer)
        discard;
    float4 viewport = loadFloat4(mkBuffer(pc.ring), pc.lightOffset + 128);
    float code = 0.0;
    float2 vel = 0.0;
    if (input.cur.w > 1.0e-5 && input.prev.w > 1.0e-5)
    {
        float2 uvCur = float2(input.cur.x / input.cur.w * 0.5 + 0.5, 0.5 - input.cur.y / input.cur.w * 0.5);
        float2 uvPrev = float2(input.prev.x / input.prev.w * 0.5 + 0.5, 0.5 - input.prev.y / input.prev.w * 0.5);
        vel = (uvPrev - uvCur) * viewport.zw;
    }
    else
        code += 4.0;
    code += (vel.x < 0.0 ? 1.0f : 0.0f) + (vel.y < 0.0 ? 2.0f : 0.0f); // f: DXC adds unsuffixed literals as doubles, which many GPUs (Intel) lack: no pipeline on DX12
    return float4(abs(vel), code, 1.0);
}

VSOutput VSMain(VSInput input) { return transformVertex(input, false); }
VSOutput VSShadow(VSInput input) { return transformVertex(input, false); } // frame constant viewProj = shadow cascade
VSOutput VSOutline(VSInput input) { return transformVertex(input, true); }

float4 sampleTexture(uint index, float2 uv, float4 fallback)
{
    return index == kNoTexture ? fallback : mkSample2D(index, g_linearWrap, uv);
}

// Builds tangent space from screen derivatives without tangents (no tangents in vertices, docs/DECISIONS.md 2026-10-21 "Vertex format")
float3 perturbNormal(float3 n, float3 worldPos, float2 uv, float3 mapNormal)
{
    float3 dp1 = ddx(worldPos), dp2 = ddy(worldPos);
    float2 duv1 = ddx(uv), duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    float3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    // z was flipped for the left-handed system, so b points opposite to glTF
    return normalize(mapNormal.x * t * invmax - mapNormal.y * b * invmax + mapNormal.z * n);
}

// ---- Sky HDRI environment (baked by asset/Environment.cpp)

// World direction → environment direction (y-axis rotation)
float3 envDirection(FrameConstants f, float3 d)
{
    return float3(f.envParams.y * d.x - f.envParams.z * d.z, d.y, f.envParams.z * d.x + f.envParams.y * d.z);
}

// Real spherical harmonics, orders 0~2 (same as asset/Environment.cpp shBasis). Coefficients include the Lambert convolution, so the result is the ambient color
float3 evalSh(FrameConstants f, float3 n)
{
    float3 c = f.sh[0].rgb * 0.282095;
    c += f.sh[1].rgb * (0.488603 * n.y) + f.sh[2].rgb * (0.488603 * n.z) + f.sh[3].rgb * (0.488603 * n.x);
    c += f.sh[4].rgb * (1.092548 * n.x * n.y) + f.sh[5].rgb * (1.092548 * n.y * n.z);
    c += f.sh[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0)) + f.sh[7].rgb * (1.092548 * n.x * n.z);
    c += f.sh[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(c, 0.0);
}

// ---- Procedural sky: the same math as src/mkrender/Sky.cpp (which gives its SH), change both together
float skyAirMass(float y)
{
    float h = max(y, 0.0);
    return 1.0 / (h + 0.025 * exp(-11.0 * h));
}

// The sky's light from a unit direction, without the sun disk
float3 skyRadiance(FrameConstants f, float3 d)
{
    float3 sun = f.sunDir.xyz;
    float day = smoothstep(-0.12, 0.08, sun.y), intensity = f.sky.w;
    float mie = 0.025 * f.sky.x;
    float c = clamp(dot(d, sun), -1.0, 1.0);
    float phaseR = 3.0 / (16.0 * 3.14159265) * (1.0 + c * c);
    float phaseM = (1.0 - 0.76 * 0.76) / (4.0 * 3.14159265 * pow(1.0 + 0.76 * 0.76 - 2.0 * 0.76 * c, 1.5));
    float mv = skyAirMass(d.y), ms = skyAirMass(sun.y);
    float3 rayleigh = float3(0.046, 0.108, 0.264);
    float3 tau = rayleigh + mie * 1.1;
    float3 path = abs(mv - ms) < 0.01 ? mv * tau * exp(-tau * ms) : (exp(-tau * ms) - exp(-tau * mv)) * mv / (mv - ms);
    float3 above = f.sunColor.rgb * 30.0 * path * (rayleigh * phaseR + mie * phaseM) / tau * day * intensity + float3(0.002, 0.003, 0.006) * intensity;
    if (d.y >= 0.0)
        return above;
    return lerp(above, f.groundColor.rgb * (max(day, 0.02) * intensity), smoothstep(0.0, 0.03, -d.y));
}

// The sun's disk, dimmed and reddened by the air in front of it; only above the horizon
float3 skySunDisk(FrameConstants f, float3 d)
{
    float inside = smoothstep(f.sky.y - (1.0 - f.sky.y) * 0.15, f.sky.y + (1.0 - f.sky.y) * 0.15, dot(d, f.sunDir.xyz));
    if (f.sky.y > 1.0 || inside <= 0.0 || d.y < 0.0)
        return float3(0.0, 0.0, 0.0);
    float3 tau = float3(0.046, 0.108, 0.264) + 0.025 * f.sky.x * 1.1;
    return f.sunColor.rgb * exp(-tau * skyAirMass(f.sunDir.y)) * (f.sky.z * f.sky.w * inside);
}

// Ambient: SH of the HDRI or the procedural sky, or a sky/ground hemisphere gradient without either
float3 ambientLight(FrameConstants f, float3 n)
{
    if (f.env.w != 0)
        return evalSh(f, envDirection(f, n)) * f.envParams.x;
    return lerp(f.groundColor.rgb, f.skyColor.rgb, n.y * 0.5 + 0.5);
}

// Probe GI (Renderer::setProbeGi, setDynamicGi; shaders/ProbeGi.hlsl fills the probes): 1 to 4 levels of 8 x 6 x 8 ambient cubes, each level with twice the spacing of the one before.
// A probe belongs to the world cell it stands in and sits at the cell modulo the grid, so a grid that follows the camera keeps the probes that stay inside.
// Buffer, per probe kGiProbeBytes: 6 float4 (rgb = light around that axis, w = giStamp of its cell; the top bit: the probe is inside something solid and is left out), then per
// face 8 x 8 tiles of distances (mean, mean square)
static const int3 kGiDims = int3(8, 6, 8); // Renderer.cpp kGiDimX, Y, Z
static const uint kGiProbes = 384u;
static const uint kGiProbeBytes = 3168u;
static const uint kGiSolid = 0x80000000u;

struct GiLevel
{
    int3 base;      // cell of the level's first probe
    float3 spacing;
};
GiLevel giLevel(FrameConstants f, uint level)
{
    GiLevel l;
    l.base = int3(mkBuffer(pc.ring).Load3(f.giGrid.z + level * 16u));
    l.spacing = f.giSpacing.xyz * float(1u << level);
    return l;
}
int3 giWrap(int3 cell) { return cell - kGiDims * int3(floor((float3(cell) + 0.5) / float3(kGiDims))); }
uint giProbe(uint level, int3 cell)
{
    int3 c = giWrap(cell);
    return level * kGiProbes + uint((c.z * kGiDims.y + c.y) * kGiDims.x + c.x);
}
// What a probe of this cell carries once it is lit (Renderer.cpp giStampOf)
uint giStamp(FrameConstants f, int3 cell)
{
    uint3 turn = uint3(int3(floor((float3(cell) + 0.5) / float3(kGiDims)))) & 0xFFu;
    return turn.x | (turn.y << 8) | (turn.z << 16) | (uint(f.giSpacing.w) << 24);
}
float3 giPosition(FrameConstants f, GiLevel l, int3 cell) { return f.giOrigin.xyz + (float3(cell) + 0.5) * l.spacing; }
// How much of a level counts at p: a fixed box fades out over one spacing outside it, a grid around the camera over the last half spacing that is always inside it
float giFade(FrameConstants f, GiLevel l, float3 p)
{
    if (f.giGrid.w != 0u)
    {
        float4 eye = loadFloat4(mkBuffer(pc.ring), f.giGrid.z + 64u); // what the grid is centered on
        float3 d = float3(kGiDims) * 0.5 - 1.15 - abs(p - eye.xyz) / l.spacing;
        return saturate(min(d.x, min(d.y, d.z)) * 2.0);
    }
    float3 g = (p - f.giOrigin.xyz) / l.spacing - 0.5 - float3(l.base);
    float3 outside = max(max(-g, g - (float3(kGiDims) - 1.0)), 0.0);
    return saturate(1.0 - max(outside.x, max(outside.y, outside.z)));
}

// How much of a probe reaches a point (Chebyshev bound on what the probe saw in that direction). It compares 1 / depth along the face's axis: that is linear across a flat
// surface, so the blend of four tiles is exact on walls and floors even at grazing angles, where plain distances let light around a wall's edge
float giVisibility(uint buffer, uint probe, float3 toPoint, float margin)
{
    float dist = length(toPoint);
    float3 a = abs(toPoint);
    uint face;
    float2 uv; // the face cameras of ProbeGi.hlsl kForward / kUp
    if (a.x >= a.y && a.x >= a.z)
    {
        face = toPoint.x >= 0.0 ? 0u : 1u;
        uv = float2(toPoint.x >= 0.0 ? -toPoint.z : toPoint.z, -toPoint.y) / a.x;
    }
    else if (a.y >= a.z)
    {
        face = toPoint.y >= 0.0 ? 2u : 3u;
        uv = float2(toPoint.x, toPoint.y >= 0.0 ? toPoint.z : -toPoint.z) / a.y;
    }
    else
    {
        face = toPoint.z >= 0.0 ? 4u : 5u;
        uv = float2(toPoint.z >= 0.0 ? toPoint.x : -toPoint.x, -toPoint.y) / a.z;
    }
    float2 tile = clamp((uv * 0.5 + 0.5) * 8.0 - 0.5, -0.5, 7.5);
    uint2 t0 = uint2(clamp(floor(tile), 0.0, 6.0));
    float2 k = tile - float2(t0); // past 0 and 1 in the half tile at a face's edge
    uint base = probe * kGiProbeBytes + 96u + face * 512u + (t0.y * 8u + t0.x) * 8u;
    float4 top = asfloat(mkBufferLoad4(buffer, base)), bottom = asfloat(mkBufferLoad4(buffer, base + 64u));
    float2 inside = saturate(k);
    float2 flat = lerp(lerp(top.xy, top.zw, inside.x), lerp(bottom.xy, bottom.zw, inside.x), inside.y);
    float mean = max(lerp(lerp(top.x, top.z, k.x), lerp(bottom.x, bottom.z, k.x), k.y), 0.0);
    float depth = max(a.x, max(a.y, a.z));
    float there = 1.0 / max(depth * (1.0 - margin / max(dist, margin)), 1e-3);
    if (there >= mean)
        return 1.0;
    // what the slope of a flat surface adds to a tile's spread (its four texels stand a quarter tile off its middle) is no doubt about where it is
    float2 slope = 0.5 * float2(top.z - top.x + bottom.z - bottom.x, bottom.x - top.x + bottom.z - top.z);
    float least = 0.5 * margin * mean * mean;
    float variance = max(flat.y - flat.x * flat.x - dot(slope, slope) * 0.0625, least * least);
    float over = mean - there;
    float p = variance / (variance + over * over);
    return p * p * p;
}

// How far off a probe's view of a surface may be: thinner walls than this let light through
float giMargin(GiLevel l) { return min(0.025 * min(l.spacing.x, min(l.spacing.y, l.spacing.z)), 0.08); }

// One level: the 8 probes around worldPos, blended trilinearly, weighted by the normal squared per axis. weight: 0 where they aren't lit yet.
// trust: how many of them see the point
float3 giLevelAmbient(FrameConstants f, uint level, GiLevel l, float3 worldPos, float3 n, out float weight, out float trust)
{
    float3 g = (worldPos - f.giOrigin.xyz) / l.spacing - 0.5 - float3(l.base); // probes sit at integer coordinates
    g = clamp(g, 0.0, float3(kGiDims) - 1.0);
    float3 base = min(floor(g), float3(kGiDims) - 2.0);
    float3 t = g - base;
    uint buffer = f.giGrid.x - 1u; // a storage buffer: read with mkBufferLoad4 (mkBuffer is the upload ring)
    float3 nn = n * n;
    uint sx = n.x >= 0.0 ? 0u : 1u, sy = n.y >= 0.0 ? 2u : 3u, sz = n.z >= 0.0 ? 4u : 5u;
    float3 sum = 0.0;
    float valid = 0.0, total = 0.0, seen = 0.0, sight = 0.0;
    float margin = giMargin(l);
    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        float3 corner = float3(i & 1u, (i >> 1) & 1u, (i >> 2) & 1u);
        float3 wv = lerp(1.0 - t, t, corner);
        float w = wv.x * wv.y * wv.z;
        int3 cell = l.base + int3(base + corner);
        uint probe = giProbe(level, cell), offset = probe * kGiProbeBytes;
        uint4 ax = mkBufferLoad4(buffer, offset + sx * 16u);
        if ((ax.w & ~kGiSolid) != giStamp(f, cell)) // of another cell, or not lit yet
        {
            total += w;
            continue;
        }
        if (ax.w & kGiSolid) // its neighbors take its share
            continue;
        float3 ay = asfloat(mkBufferLoad4(buffer, offset + sy * 16u)).rgb, az = asfloat(mkBufferLoad4(buffer, offset + sz * 16u)).rgb;
        float3 toPoint = worldPos + n * (6.0 * margin) - giPosition(f, l, cell);
        // probes behind the surface count less, and probes that can't see the point almost not at all
        float facing = dot(-normalize(toPoint), n) * 0.5 + 0.5;
        float reach = giVisibility(buffer, probe, toPoint, margin);
        reach = reach < 0.3 ? reach * reach * reach / 0.09 : reach; // a probe on the other side of a wall still gets a little through at grazing angles
        float v = (w + 1e-4) * (facing * facing + 0.05) * max(reach, 1e-5);
        sum += (asfloat(ax.xyz) * nn.x + ay * nn.y + az * nn.z) * v;
        seen += v;
        sight += w * reach;
        valid += w;
        total += w;
    }
    weight = seen > 0.0 ? saturate(valid / max(total, 1e-4)) : 0.0;
    trust = saturate(4.0 * sight / max(valid, 1e-4)) + 1e-3;
    return sum / max(seen, 1e-9);
}

// The finest level that has light at worldPos, fading into the next. weight = how much of the result to trust (the sky's ambient takes the rest)
float3 giAmbient(FrameConstants f, float3 worldPos, float3 n, out float weight)
{
    weight = 0.0;
    if (!kProbeGi || f.giGrid.x == 0u)
        return 0.0;
    float3 sum = 0.0;
    float trusted = 0.0;
    [loop]
    for (uint level = 0; level < f.giGrid.y; ++level)
    {
        GiLevel l = giLevel(f, level);
        float fade = giFade(f, l, worldPos);
        if (fade <= 0.0)
            continue;
        float w, trust;
        float3 light = giLevelAmbient(f, level, l, worldPos, n, w, trust);
        w *= fade * (1.0 - weight);
        weight += w;
        w *= trust; // where a coarse level's probes are all behind walls, the finer one it fades in from keeps its say
        sum += light * w;
        trusted += w;
        if (weight > 0.995)
            break;
    }
    return sum / max(trusted, 1e-6) * f.giOrigin.w;
}

// Ambient at a surface point: the sky ambient, replaced by the probe volume's where it has data
float3 ambientAt(FrameConstants f, float3 worldPos, float3 n)
{
    float3 sky = ambientLight(f, n);
    float w;
    float3 gi = giAmbient(f, worldPos, n, w);
    return lerp(sky, gi, w);
}

// Reflection cube (mip = roughness): the reflection probe's cube if any (world direction, scene baked brightness as is), otherwise the sky HDRI
// Probe blending (Renderer::setProbeBlend): the surface being shaded, set by PSMain
static float3 g_probePoint = 0.0;

// How much of probe i the surface gets: 0 outside its box, 1 from the blend distance inward. cube = its cube + 1 | mip count << 24
float probeWeight(FrameConstants f, uint i, out uint cube)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = f.probes.x - 1 + i * 32;
    float4 a = loadFloat4(b, o);
    float3 inside = loadFloat4(b, o + 16).xyz - abs(g_probePoint - a.xyz);
    cube = asuint(a.w);
    return saturate(min(inside.x, min(inside.y, inside.z)) / asfloat(f.probes.w));
}

bool hasReflection(FrameConstants f, uint probe)
{
    if (f.env.w != 0) return true;
    if (kPlain || f.probes.x == 0) return probe != 0;
    uint cube;
    for (uint i = 0; i < f.probes.y; ++i)
        if (probeWeight(f, i, cube) > 0.0) return true;
    return false;
}

float3 probeReflection(float3 r, float roughness, uint probe)
{
    uint cube = (probe - 1) & 0xFFFFFFu;
    float probeMips = float(max((probe - 1) >> 24, 1u) - 1);
    return mkSampleCubeLevel(cube, g_linearClamp, r, roughness * probeMips).rgb;
}

float3 skyReflection(FrameConstants f, float3 r, float roughness)
{
    if (!kPlain && f.env.w == 2) // procedural sky: sharp where smooth, toward the light on a surface facing that way where rough (the sun's highlight is the sun light's)
        return lerp(skyRadiance(f, r), evalSh(f, r), saturate(roughness * 1.5));
    float mips = float(max(f.env.z, 1u) - 1);
    return mkSampleCubeLevel(f.env.y, g_linearClamp, envDirection(f, r), roughness * mips).rgb * f.envParams.x;
}

float3 reflection(FrameConstants f, float3 r, float roughness, uint probe)
{
    if (!kPlain && f.probes.x != 0) // every probe the surface is in, by weight; what they leave is the sky's
    {
        float3 sum = 0.0;
        float total = 0.0;
        for (uint i = 0; i < f.probes.y; ++i)
        {
            uint cube;
            float w = probeWeight(f, i, cube);
            if (w <= 0.0) continue;
            sum += probeReflection(r, roughness, cube) * w;
            total += w;
        }
        if (total < 1.0 && f.env.w != 0) return sum + skyReflection(f, r, roughness) * (1.0 - total);
        return sum / max(total, 1.0e-4);
    }
    if (probe != 0) return probeReflection(r, roughness, probe);
    return skyReflection(f, r, roughness);
}

// Shadow of a spot or point light from the local shadow atlas (Renderer::planLocalShadows): slot is the light's first tile, a point light picks one of its six cube faces by the
// major axis of the direction from the light. The receiver is pushed along its normal by about 1.5 texels (the world size of a texel grows with the distance) and compared
// with the stored depth by four bilinear gathers (4x4 texels), like the sun's. Outside the tile (the light's frustum has a small margin) it is lit. WebGPU: no local shadows
float localShadow(FrameConstants f, ByteAddressBuffer b, uint slot, float3 lightPos, float3 worldPos, float3 n, bool isPointLight, float lightSize)
{
#if MKRHI_WEBGPU
    return 1.0;
#else
    if (kPlain || f.lights.w == 0)
        return 1.0;
    float3 toP = worldPos - lightPos;
    if (isPointLight)
    {
        float3 a = abs(toP);
        uint face = (a.x >= a.y && a.x >= a.z) ? (toP.x > 0.0 ? 0u : 1u) : (a.y >= a.z ? (toP.y > 0.0 ? 2u : 3u) : (toP.z > 0.0 ? 4u : 5u));
        slot += face;
    }
    uint so = f.lights.z + slot * 96;
    float4x4 vp = float4x4(loadFloat4(b, so), loadFloat4(b, so + 16), loadFloat4(b, so + 32), loadFloat4(b, so + 48));
    float4 rect = loadFloat4(b, so + 64);
    float4 prm = loadFloat4(b, so + 80); // x = texel world size per meter, z = tile size in texels
    float3 p = worldPos + n * (length(toP) * prm.x * 1.5);
    float4 clip = mul(float4(p, 1.0), vp);
    if (clip.w <= 1e-4)
        return 1.0;
    float2 tileUv = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
    float2 dims = prm.z / rect.zw; // atlas size in texels
    float2 texel = (rect.xy + tileUv * rect.zw) * dims - 0.5;
    float receiver = clip.z / clip.w * 1.004; // reversed-Z perspective: closer to the light = larger; a relative bias
    // Soft edges (lightSize > 0, the light's radius in meters): PCSS. A blocker search around the pixel gives the average blocker distance, the penumbra
    // width follows from similar triangles (lightSize * (receiver - blocker) / blocker), and a rotated disk of bilinear taps of that radius filters it.
    // clip.w is the distance along the face axis (the linear depth), and the texel's world size there is prm.x * clip.w
    float radius = 1.0;
    if (lightSize > 0.0)
    {
        float texelWorld = prm.x * clip.w;
        float searchR = clamp(lightSize / texelWorld, 1.5, 12.0);
        float angle = frac(sin(dot(floor(texel), float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
        float sumZ = 0.0, count = 0.0;
        [unroll] for (uint k = 0; k < 8; ++k)
        {
            float a = angle + float(k) * 2.3999632, r = sqrt((float(k) + 0.5) / 8.0) * searchR;
            float2 t = texel + 1.0 + float2(cos(a), sin(a)) * r;
            float4 s = mkShadowDepths(f.lights.w, floor(t), dims);
            [unroll] for (uint c = 0; c < 4; ++c)
            {
                if (s[c] > receiver)
                {
                    sumZ += prm.y * prm.w / (s[c] * (prm.w - prm.y) + prm.y); // linear depth of the blocker
                    count += 1.0;
                }
            }
        }
        if (count < 0.5)
            return 1.0;
        float blockerZ = sumZ / count;
        radius = clamp(lightSize * max(clip.w - blockerZ, 0.0) / (max(blockerZ, 1e-3) * texelWorld), 1.0, 12.0);
    }
    float margin = (radius + 1.5) / prm.z;
    if (any(tileUv < margin) || any(tileUv > 1.0 - margin))
        return 1.0;
    if (lightSize > 0.0)
    {
        float angle = frac(sin(dot(floor(texel), float2(78.233, 12.9898))) * 43758.5453) * 6.2831853;
        float lit = 0.0;
        [unroll] for (uint k = 0; k < 12; ++k)
        {
            float a = angle + float(k) * 2.3999632, r = sqrt((float(k) + 0.5) / 12.0) * radius;
            float2 t = texel + float2(cos(a), sin(a)) * r;
            float2 base = floor(t), w = t - base;
            float4 s = mkShadowGather(f.lights.w, (base + 1.0) / dims, receiver);
            lit += lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
        }
        return lit / 12.0;
    }
    float lit = 0.0;
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        float2 offset = float2((i & 1u) ? 1.0 : -1.0, (i & 2u) ? 1.0 : -1.0);
        float2 t = texel + offset;
        float2 base = floor(t), w = t - base;
        float4 s = mkShadowGather(f.lights.w, (base + 1.0) / dims, receiver);
        lit += lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
    }
    return lit * 0.25;
#endif
}

#if LIGHTING_MODEL == 0
// Physically based shading (Renderer::setPhysicalShading; frame.water2.y). PSMain fills these for its pixel, the light functions read them.
static bool g_physical = false;
static float3 g_energy = 1.0;     // specular energy lost between microfacets, given back (multiple scattering)
static float g_coat = 0.0;        // clear coat: a second, smooth layer on top
static float g_coatRoughness = 0.1;
static float3 g_coatNormal = float3(0, 1, 0); // the mesh's normal: the coat is flat over the normal map's detail

float ggxD(float ndh, float a2)
{
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / (3.14159265 * d * d);
}

// Height-correlated Smith visibility (Heitz 2014), including 1 / (4 ndl ndv)
float ggxVisibility(float ndl, float ndv, float a2)
{
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-5);
}

// Disney's diffuse (Burley 2012): flatter than Lambert on rough surfaces seen at grazing angles. 1 where Lambert is 1
float burley(float ndl, float ndv, float ldh, float roughness)
{
    float f90 = 0.5 + 2.0 * ldh * ldh * roughness;
    float light = 1.0 + (f90 - 1.0) * pow(1.0 - ndl, 5.0);
    float view = 1.0 + (f90 - 1.0) * pow(1.0 - ndv, 5.0);
    return light * view;
}

// The clear coat's highlight from one light, times its n.l, and the share it reflects (what the layers under it don't get)
float coatLight(float3 v, float3 l, out float reflected)
{
    float3 h = normalize(l + v);
    float ndl = saturate(dot(g_coatNormal, l)), ndv = max(dot(g_coatNormal, v), 1e-4);
    float a = g_coatRoughness * g_coatRoughness, a2 = max(a * a, 1e-7);
    reflected = g_coat * (0.04 + 0.96 * pow(1.0 - saturate(dot(l, h)), 5.0));
    return ggxD(saturate(dot(g_coatNormal, h)), a2) * ggxVisibility(ndl, ndv, a2) * 3.14159265 * reflected * ndl;
}

// One direct light on a physically based surface, times n.l: diffuse and specular apart (the view modes want them so), the clear coat over both.
// radiance uses the renderer's convention (a white Lambert surface facing the light has that brightness), so the specular lobes are multiplied by pi
void physicalLight(float3 n, float3 v, float3 l, float3 diffuseColor, float3 f0, float roughness, out float3 diffuse, out float3 specular)
{
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l)), ndv = max(dot(n, v), 1e-4), ndh = saturate(dot(n, h)), ldh = saturate(dot(l, h));
    float a = roughness * roughness, a2 = max(a * a, 1e-7);
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - ldh, 5.0);
    diffuse = diffuseColor * (burley(ndl, ndv, ldh, roughness) * ndl);
    specular = fresnel * g_energy * (ggxD(ndh, a2) * ggxVisibility(ndl, ndv, a2) * 3.14159265 * ndl);
    if (g_coat > 0.0)
    {
        float reflected;
        float coat = coatLight(v, l, reflected);
        diffuse *= 1.0 - reflected;
        specular = specular * (1.0 - reflected) + coat;
    }
}
#endif

float3 unpackLightAxis(uint p)
{
    float2 e = float2((int)(p << 16) >> 16, (int)p >> 16) / 32767.0;
    float3 v = float3(e, 1.0 - abs(e.x) - abs(e.y));
    if (v.z < 0.0)
        v.xy = (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
    return normalize(v);
}

// Set by toonShade: the lights that follow in this pixel use the material's own toon steps (kMaterialToon)
static bool g_toon = false;
static float g_toonShift = 0.0, g_toonFeather = 0.1, g_toonReceive = 1.0;
static uint g_toonRamp = kNoTexture;
// How much of the lit color shows, per channel
float3 toonRamp(float x)
{
    return g_toonRamp == kNoTexture ? float3(x, x, x) : mkSampleLevel2D(g_toonRamp, g_linearClamp, float2(x, 0.5), 0).rgb;
}
float3 toonSteps(float ndl, float shadow) { return toonRamp(saturate((ndl + g_toonShift + g_toonFeather) / (2.0 * g_toonFeather)) * shadow); }
float receivedShadow(float shadow) { return g_toon ? lerp(1.0, shadow, g_toonReceive) : shadow; }

// A rectangle light (PointLight::areaWidth): diffuse comes from the point of the rectangle nearest the surface, the highlight from the point the mirrored view
// ray meets (or passes closest to), with the lobe widened and dimmed by how big the light looks from here
float3 shadeAreaLight(FrameConstants f, ByteAddressBuffer b, uint o, float2 size, float3 worldPos, float3 n, float3 v, float3 diffuseColor, float3 f0, float roughness)
{
    float4 pr = loadFloat4(b, o);
    float3 radiance = loadFloat3(b, o + 16);
    float3 facing = loadFloat3(b, o + 32);
    float3 right = unpackLightAxis(b.Load(o + 28));
    float3 up = cross(facing, right);
    float2 half = size * 0.5;
    float3 p = worldPos - pr.xyz;
    float front = dot(p, facing);
    if (front <= 0.0)
        return 0.0;
    float3 q = pr.xyz + right * clamp(dot(p, right), -half.x, half.x) + up * clamp(dot(p, up), -half.y, half.y);
    float3 toLight = q - worldPos;
    float d2 = dot(toLight, toLight);
    float range = max(pr.w - length(half), 1.0e-3);
    float window = saturate(1.0 - (d2 * d2) / (range * range * range * range));
    float atten = window * window / (d2 + 1.0) * saturate(front / sqrt(max(d2, 1e-8)) * 4.0); // fades toward the light's own plane
    float3 l = toLight * rsqrt(max(d2, 1e-8));
    uint shadowSlot = b.Load(o + 48);
    if (shadowSlot != 0xFFFFFFFFu && atten > 0.0)
        atten *= receivedShadow(localShadow(f, b, shadowSlot, pr.xyz, worldPos, n, true, asfloat(b.Load(o + 52))));
    // the middle of the rectangle too, so a surface is not lit by an edge grazing its horizon alone
    float3 toCenter = normalize(pr.xyz - worldPos);
    float ndl = saturate(dot(n, normalize(l + toCenter)));
    if (g_toon)
        return diffuseColor * toonSteps(dot(n, l), 1.0) * radiance * atten;
#if LIGHTING_MODEL == 1
    float3 ramp = mkSampleLevel2D(f.style.x, g_linearClamp, float2(saturate(dot(n, l) * 0.5 + 0.5), 0.5), 0).rgb;
    return diffuseColor * ramp * ramp * radiance * atten;
#else
    float3 r = reflect(-v, n);
    float along = dot(r, facing);
    float3 aim = along < -1.0e-4 ? worldPos + r * (-front / along) : worldPos + r * sqrt(d2);
    float3 a0 = aim - pr.xyz;
    float3 s = pr.xyz + right * clamp(dot(a0, right), -half.x, half.x) + up * clamp(dot(a0, up), -half.y, half.y);
    float3 toS = s - worldPos;
    float3 ls = toS * rsqrt(max(dot(toS, toS), 1e-8));
    float a = max(roughness * roughness, 0.002);
    float wide = saturate(a + sqrt(half.x * half.y) / (2.0 * max(length(toS), 1e-3)));
    float energy = a / wide;
    energy *= energy;
    float wideRoughness = sqrt(wide);
    float3 h = normalize(ls + v);
    float ndls = saturate(dot(n, ls)), ndh = saturate(dot(n, h)), ndv = max(dot(n, v), 1e-4), vdh = saturate(dot(v, h));
    float a2 = wide * wide;
    float d = a2 / (3.14159265 * pow(ndh * ndh * (a2 - 1.0) + 1.0, 2.0));
    float k = wide * 0.5;
    float vis = 1.0 / ((ndls * (1.0 - k) + k) * (ndv * (1.0 - k) + k) * 4.0);
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
#if LIGHTING_MODEL == 0
    if (g_physical)
    {
        float3 diffuse, specular, unused;
        physicalLight(n, v, normalize(l + toCenter), diffuseColor, f0, roughness, diffuse, unused);
        physicalLight(n, v, ls, diffuseColor, f0, wideRoughness, unused, specular);
        return (diffuse + specular * energy) * radiance * atten;
    }
#endif
    return (diffuseColor * ndl + d * vis * fresnel * (ndls * energy)) * radiance * atten;
#endif
}

// One point light's contribution: distance attenuation is inverse square times a window function (0 at range). Diffuse is Lambert, PBR also GGX specular
float3 shadeLight(FrameConstants f, ByteAddressBuffer b, uint index, float3 worldPos, float3 n, float3 v, float3 diffuseColor, float3 f0, float roughness)
{
    float3 color = 0.0;
    uint o = f.lights.x + index * 64;
    float2 area = asfloat(b.Load2(o + 56));
    if (!kPlain && area.x > 0.0)
        return shadeAreaLight(f, b, o, area, worldPos, n, v, diffuseColor, f0, roughness);
    float4 pr = loadFloat4(b, o);
    float3 radiance = loadFloat3(b, o + 16);
    float3 toLight = pr.xyz - worldPos;
    float d2 = dot(toLight, toLight);
    float window = saturate(1.0 - (d2 * d2) / (pr.w * pr.w * pr.w * pr.w));
    float atten = window * window / (d2 + 1.0);
    float3 l = toLight * rsqrt(max(d2, 1e-8));
    float ndl = saturate(dot(n, l));
    uint cone = b.Load(o + 44);
    if (cone != 0u) // spot light: fade between the inner and outer angle, and an optional cookie picture across the cone
    {
        float3 dir = loadFloat3(b, o + 32);
        float cosOuter = float(cone & 0xFFFFu) / 65535.0, cosInner = float(cone >> 16) / 65535.0;
        float s = saturate((dot(-l, dir) - cosOuter) / max(cosInner - cosOuter, 1e-3));
        atten *= s * s;
        uint cookie = b.Load(o + 28);
        if (cookie != 0u && atten > 0.0)
        {
            float3 up = abs(dir.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0);
            float3 right = normalize(cross(up, dir));
            up = cross(dir, right);
            float3 local = -toLight;
            float z = max(dot(local, dir), 1e-3);
            float tanOuter = sqrt(max(1.0 - cosOuter * cosOuter, 0.0)) / max(cosOuter, 1e-3);
            float2 uv = float2(dot(local, right), -dot(local, up)) / (z * tanOuter) * 0.5 + 0.5;
            radiance *= mkSampleLevel2D(cookie, g_linearClamp, uv, 0).rgb;
        }
    }
    uint shadowSlot = b.Load(o + 48);
    if (shadowSlot != 0xFFFFFFFFu && atten > 0.0)
        atten *= receivedShadow(localShadow(f, b, shadowSlot, pr.xyz, worldPos, n, cone == 0u, asfloat(b.Load(o + 52))));
    if (g_toon)
        return diffuseColor * toonSteps(dot(n, l), 1.0) * radiance * atten;
#if LIGHTING_MODEL == 1
    // Toon: diffuse via the ramp (same color steps as the sun), no highlight
    float3 ramp = mkSampleLevel2D(f.style.x, g_linearClamp, float2(saturate(dot(n, l) * 0.5 + 0.5), 0.5), 0).rgb;
    color += diffuseColor * ramp * ramp * radiance * atten;
#else
    float3 h = normalize(l + v);
    float ndh = saturate(dot(n, h)), ndv = max(dot(n, v), 1e-4), vdh = saturate(dot(v, h));
    float a = roughness * roughness, a2 = a * a;
    float d = a2 / (3.14159265 * pow(ndh * ndh * (a2 - 1.0) + 1.0, 2.0));
    float k = a * 0.5;
    float vis = 1.0 / ((ndl * (1.0 - k) + k) * (ndv * (1.0 - k) + k) * 4.0);
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
#if LIGHTING_MODEL == 0
    if (g_physical)
    {
        float3 diffuse, specular;
        physicalLight(n, v, l, diffuseColor, f0, roughness, diffuse, specular);
        return (diffuse + specular) * radiance * atten;
    }
#endif
    color += (diffuseColor + d * vis * fresnel) * radiance * (atten * ndl);
#endif
    return color;
}

// Forward+: byte offset of the pixel's cluster list in the cluster buffer (same grid math as include/mkrender/LightCluster.h)
uint clusterListBase(FrameConstants f, float2 fragXY, float3 worldPos)
{
    uint2 tile = min(uint2(max(fragXY - f.clusterView.xy, 0.0) / (float)f.cluster2.x), f.cluster.yz - 1u);
    float depth = dot(worldPos - f.cameraPos.xyz, f.shadowForward.xyz);
    uint slice = 0;
    if (depth >= f.clusterView.z)
        slice = min((uint)(log(depth / f.clusterView.z) * (float)f.cluster.w / log(f.clusterView.w / f.clusterView.z)), f.cluster.w - 1u);
    return ((slice * f.cluster.z + tile.y) * f.cluster.y + tile.x) * (1u + f.cluster2.y) * 4u;
}

// Point lights (shadows from the local atlas where assigned). Forward+ on (f.cluster.x != 0): the lights of the pixel's cluster (shaders/LightCull.hlsl, same grid math as
// include/mkrender/LightCluster.h: tile from the pixel, slice from the view depth along the camera forward); off: the 8 per-object picks.
// diffuseColor = albedo × (1 − metallic). Not called by the unlit model
float3 pointLights(FrameConstants f, uint2 lights, float2 fragXY, float3 worldPos, float3 n, float3 v, float3 diffuseColor, float3 f0, float roughness)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    float3 color = 0.0;
    if (!kPlain && f.cluster.x != 0u)
    {
        uint base = clusterListBase(f, fragXY, worldPos);
        uint count = min(mkBufferLoad(f.cluster.x - 1u, base), f.cluster2.y);
        [loop] for (uint i = 0; i < count; ++i)
            color += shadeLight(f, b, mkBufferLoad(f.cluster.x - 1u, base + (1u + i) * 4u), worldPos, n, v, diffuseColor, f0, roughness);
        return color;
    }
    [loop] for (uint i = 0; i < 8; ++i)
    {
        uint index = ((i < 4 ? lights.x : lights.y) >> ((i & 3u) * 8)) & 0xFFu;
        if (index == 0xFFu || index >= f.lights.y)
            break;
        color += shadeLight(f, b, index, worldPos, n, v, diffuseColor, f0, roughness);
    }
    return color;
}

// Sun shadow (0 = shade, 1 = lit). Cascade chosen by distance along camera forward; pushed 1.5 texels along the normal to prevent self-shadow acne.
// Filtered read: four Gathers (4×4 texels) compared with bilinear weights and averaged, or nine with a tent weight (ShadowSettings::smoothFilter)
// (reversed-Z: closer to the light = larger depth)
// penumbra: with soft edges, the width of the soft edge here in meters (0 = no blocker found, or hard edges)
float cascadeShadow(FrameConstants f, uint c, float3 worldPos, float3 n, out float penumbra)
{
    penumbra = 0.0;
    float texelWorld = c == 0 ? f.shadowSplits.z : c == 1 ? f.shadowSplits.w : c == 2 ? f.shadowFar.z : f.shadowFar.w;
    bool smoothed = !kPlain && f.shadowFilter.y > 0.0;
    float3 p = worldPos + n * (texelWorld * (smoothed && asfloat(f.shadow.w) <= 0.0 ? 2.0 : 1.5));
    float4 clip = mul(float4(p, 1.0), f.shadowViewProj[c]);
    float2 uv = clip.xy * float2(0.5, -0.5) + 0.5;
    float size = float(f.shadow.z);
    float edge = smoothed ? 3.0 : 2.0; // how far the filter reads, in texels
    if (any(uv < edge / size) || any(uv > 1.0 - edge / size))
        return 1.0;
    float2 dims = float2(size * float(min(f.shadow.y, 2u)), size * float((f.shadow.y + 1u) / 2u));
    float2 texel = ((uv + float2(float(c & 1u), float(c >> 1u))) * size) - 0.5; // atlas pixels (relative to texel center)
    float receiver = clip.z + 0.0002;
    float tanSun = asfloat(f.shadow.w);
    if (!kPlain && tanSun > 0.0)
    {
        // Soft edges (PCSS): blocker search, penumbra radius = blocker distance * tan(sun radius), then a rotated disk of bilinear taps. The ortho depth is linear:
        // one unit of depth is (zFar - zNear) meters, the length of the matrix's z column inverted
        float4x4 m = f.shadowViewProj[c];
        float range = 1.0 / length(float3(m[0][2], m[1][2], m[2][2]));
        float angle = frac(sin(dot(floor(texel), float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
        float searchR = clamp(tanSun * 8.0 / texelWorld, 1.5, 8.0); // blockers up to 8 m away matter
        float sumD = 0.0, count = 0.0;
        [unroll] for (uint k = 0; k < 4; ++k)
        {
            float a = angle + float(k) * 2.3999632, r = sqrt((float(k) + 0.5) / 4.0) * searchR;
            float2 t = texel + 1.0 + float2(cos(a), sin(a)) * r;
            float4 s = mkShadowDepths(f.shadow.x, floor(t), dims);
            [unroll] for (uint q = 0; q < 4; ++q)
            {
                if (s[q] > receiver)
                {
                    sumD += (s[q] - receiver) * range;
                    count += 1.0;
                }
            }
        }
        if (count < 0.5)
            return 1.0;
        penumbra = sumD / count * tanSun;
        float radius = clamp(penumbra / texelWorld, 1.0, 8.0);
        float2 margin = (radius + 1.5) / size;
        if (any(uv < margin) || any(uv > 1.0 - margin))
            return 1.0;
        float lit = 0.0;
        [unroll] for (uint k = 0; k < 8; ++k)
        {
            float a = angle + float(k) * 2.3999632, r = sqrt((float(k) + 0.5) / 8.0) * radius;
            float2 t = texel + float2(cos(a), sin(a)) * r;
            float2 base = floor(t), w = t - base;
            float4 s = mkShadowGather(f.shadow.x, (base + 1.0) / dims, receiver);
            lit += lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
        }
        return lit / 8.0;
    }
    float lit = 0.0;
    if (smoothed)
    {
        // Nine bilinear taps two texels apart, weighted 1 2 1 in each direction
        [unroll] for (int y = -1; y <= 1; ++y)
            [unroll] for (int x = -1; x <= 1; ++x)
            {
                float2 t = texel + float2(x, y) * 2.0;
                float2 base = floor(t), w = t - base;
                float4 s = mkShadowGather(f.shadow.x, (base + 1.0) / dims, receiver);
                lit += lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y) * float((2 - abs(x)) * (2 - abs(y)));
            }
        return lit / 16.0;
    }
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        float2 offset = float2((i & 1u) ? 1.0 : -1.0, (i & 2u) ? 1.0 : -1.0);
        float2 t = texel + offset;
        float2 base = floor(t), w = t - base;
        float4 s = mkShadowGather(f.shadow.x, (base + 1.0) / dims, receiver); // (0,1) (1,1) (1,0) (0,0)
        lit += lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
    }
    return lit * 0.25;
}

float cascadeShadow(FrameConstants f, uint c, float3 worldPos, float3 n)
{
    float penumbra;
    return cascadeShadow(f, c, worldPos, n, penumbra);
}

// Where cascade c ends, along camera forward
float cascadeEnd(FrameConstants f, uint c)
{
    if (c + 1 >= f.shadow.y)
        return f.shadowSplits.y;
    return c == 0 ? f.shadowSplits.x : (c == 1 ? f.shadowFar.x : f.shadowFar.y);
}

uint cascadeFor(FrameConstants f, float viewDepth)
{
    uint c = 0;
    [unroll] for (uint i = 0; i < 3; ++i)
        if (c + 1 < f.shadow.y && viewDepth >= cascadeEnd(f, c))
            ++c;
    return c;
}

#ifndef MKRHI_BACKEND_WEBGPU
// One bilinear tap of the virtual sun map at a place given in pages (light space x and y / page size). -1: no page there
float virtualTap(ByteAddressBuffer b, uint table, uint l, int2 origin, float2 at, float receiver)
{
    float2 page = floor(at);
    int2 cell = int2(page) - origin;
    if (any(cell < 0) || any(cell >= 16))
        return -1.0;
    uint texture = b.Load(table + 144 + (l * 256 + uint(cell.y) * 16 + uint(cell.x)) * 4); // 144 = the 6 level headers end
    if (texture == kNoTexture)
        return -1.0;
    float2 local = at - page;
    float2 t = 4.0 + float2(local.x, 1.0 - local.y) * 504.0 - 0.5; // the page's border: 4 of 512 texels
    float2 base = floor(t), w = t - base;
    float4 s = mkShadowGather(texture, (base + 1.0) / 512.0, receiver);
    return lerp(lerp(s.w, s.z, w.x), lerp(s.x, s.y, w.x), w.y);
}

// Virtual sun shadow (Renderer::setVirtualShadows, table layout: VirtualShadows.h): the finest level for this depth, else a coarser one that has a
// page here. -1: none has, the cascades answer. penumbra (meters) widens the filter up to kPagedSoftTexels; soft: how much of the answer
// should come from the cascades instead because the edge is wider than that
static const float kPagedSoftTexels = 12.0;
float virtualShadow(FrameConstants f, float3 worldPos, float3 n, float viewDepth, float penumbra, out float soft)
{
    soft = 0.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint table = asuint(f.shadowFilter.z), levels = asuint(f.shadowFilter.w);
    float4 right = loadFloat4(b, table), up = loadFloat4(b, table + 16), forward = loadFloat4(b, table + 32);
    uint first = 0;
    while (first + 1 < levels && viewDepth >= right.w / float(1u << (levels - 1 - first)))
        ++first;
    for (uint l = first; l < levels; ++l)
    {
        uint4 level = b.Load4(table + 48 + l * 16); // origin x, y (int), page size, texel size (m)
        float pageWorld = asfloat(level.z), texelWorld = asfloat(level.w);
        float radius = clamp(penumbra / texelWorld, 1.0, kPagedSoftTexels);
        float3 p = worldPos + n * (texelWorld * (1.0 + 0.5 * radius));
        float2 at = float2(dot(p, right.xyz), dot(p, up.xyz)) / pageWorld;
        float receiver = (up.w - dot(p, forward.xyz)) / forward.w + (0.005 + texelWorld * 0.5) / forward.w;
        float2 texel = 1.0 / 504.0; // in pages
        float lit = 0.0, taps = 0.0;
        if (virtualTap(b, table, l, int2(level.xy), at, receiver) < 0.0)
            continue;
        if (radius <= 1.5)
        {
            [unroll] for (uint i = 0; i < 4; ++i)
            {
                float s = virtualTap(b, table, l, int2(level.xy), at + float2((i & 1u) ? 1.0 : -1.0, (i & 2u) ? -1.0 : 1.0) * texel, receiver);
                if (s >= 0.0)
                    lit += s, taps += 1.0;
            }
        }
        else
        {
            float angle = frac(sin(dot(floor(at * 504.0), float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
            for (uint i = 0; i < 12; ++i)
            {
                float a = angle + float(i) * 2.3999632, r = sqrt((float(i) + 0.5) / 12.0) * radius;
                float s = virtualTap(b, table, l, int2(level.xy), at + float2(cos(a), sin(a)) * r * texel, receiver);
                if (s >= 0.0)
                    lit += s, taps += 1.0;
            }
        }
        soft = smoothstep(kPagedSoftTexels * 0.6, kPagedSoftTexels * 1.2, penumbra / texelWorld);
        return taps > 0.0 ? lit / taps : -1.0;
    }
    return -1.0;
}
#endif

float sunShadow(FrameConstants f, float3 worldPos, float3 n)
{
    if (f.shadow.y == 0)
        return 1.0;
    float viewDepth = dot(worldPos - f.shadowOrigin.xyz, f.shadowForward.xyz);
    if (viewDepth >= f.shadowSplits.y)
        return 1.0;
    float fade = saturate((f.shadowSplits.y - viewDepth) / (f.shadowSplits.y * 0.1)); // fades over the last 10%
#ifndef MKRHI_BACKEND_WEBGPU
    if (!kPlain && asuint(f.shadowFilter.w) != 0u)
    {
        float penumbra = 0.0, soft = 0.0, wide = 1.0;
        if (asfloat(f.shadow.w) > 0.0) // soft edges: the cascades know how far away the blocker is, and draw the wide ones
            wide = cascadeShadow(f, cascadeFor(f, viewDepth), worldPos, n, penumbra);
        float paged = virtualShadow(f, worldPos, n, viewDepth, penumbra, soft);
        if (paged >= 0.0)
            return lerp(1.0, lerp(paged, wide, soft), fade);
    }
#endif
    uint c = cascadeFor(f, viewDepth);
    float lit = cascadeShadow(f, c, worldPos, n);
    if (!kPlain && f.shadowFilter.x > 0.0 && c + 1 < f.shadow.y) // crossfade into the next cascade over the end of this one
    {
        float end = cascadeEnd(f, c);
        float band = (end - (c == 0 ? 0.0 : cascadeEnd(f, c - 1))) * f.shadowFilter.x;
        float t = saturate((viewDepth - (end - band)) / band);
        if (t > 0.0)
            lit = lerp(lit, cascadeShadow(f, c + 1, worldPos, n), t);
    }
    return lerp(1.0, lit, fade);
}

#if DEBUG_VIEWS
// Editor view modes that exist only in builds with the debug UI (MKRENDER_DEBUG_VIEWS: g_ForwardDebugPS). 0 blue .. 1 red through cyan, green and yellow
float3 heatRamp(float t)
{
    t = saturate(t) * 4.0;
    float3 c = lerp(float3(0.1, 0.25, 1.0), float3(0.0, 0.85, 0.9), saturate(t));
    c = lerp(c, float3(0.2, 0.85, 0.2), saturate(t - 1.0));
    c = lerp(c, float3(0.95, 0.85, 0.1), saturate(t - 2.0));
    return lerp(c, float3(0.95, 0.15, 0.1), saturate(t - 3.0));
}

// The cascade sunShadow reads for this pixel: 0..3, 4 beyond the shadow distance or with shadows off
uint shadowCascadeAt(FrameConstants f, float3 worldPos)
{
    if (f.shadow.y == 0)
        return 4;
    float viewDepth = dot(worldPos - f.shadowOrigin.xyz, f.shadowForward.xyz);
    if (viewDepth >= f.shadowSplits.y)
        return 4;
    return cascadeFor(f, viewDepth);
}
#endif

// Specular integral over roughness and view angle (Karis's approximation, no lookup texture)
float3 envBrdf(float3 f0, float roughness, float ndv)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// Value noise (integer hash, so the same pattern on every GPU). Used by dissolve
float hash3(uint3 p)
{
    uint h = p.x * 0x8da6b343u ^ p.y * 0xd8163841u ^ p.z * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return float(h & 0xFFFFFFu) / 16777215.0;
}

float valueNoise(float3 p)
{
    float3 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    uint3 c = uint3(int3(i) + 0x4000);
    float x00 = lerp(hash3(c), hash3(c + uint3(1, 0, 0)), f.x);
    float x10 = lerp(hash3(c + uint3(0, 1, 0)), hash3(c + uint3(1, 1, 0)), f.x);
    float x01 = lerp(hash3(c + uint3(0, 0, 1)), hash3(c + uint3(1, 0, 1)), f.x);
    float x11 = lerp(hash3(c + uint3(0, 1, 1)), hash3(c + uint3(1, 1, 1)), f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}

// Dissolve: discard pixels whose noise is below progress; within the remaining edge width return 0..1 (emission strength). Progress 1 removes everything
float dissolveEdge(Material mat, VSOutput input)
{
    float progress = float((input.flags >> 24) & 0xFFu) / 255.0;
    if (!(mat.features & kMaterialDissolve) || progress <= 0.0)
        return 0.0;
    float n = valueNoise(input.localPos * 6.0) * 0.7 + valueNoise(input.localPos * 17.0) * 0.3;
    float cut = progress * (1.0 + mat.dissolveEdge);
    if (n < cut)
        discard;
    return 1.0 - saturate((n - cut) / max(mat.dissolveEdge, 1e-4));
}

// ---- Layered terrain (kMaterialTerrain): four layers in the material's texture slots (RGB albedo, A height), world-space UVs.
// The style fields carry the layers' values (Renderer.cpp toGpu): outline = tiling (m), rim = roughness, dissolve = rules
struct TerrainSurface
{
    float3 albedo;
    float roughness;
    float3 normal;
};

// One layer read at two scales (near detail and a 3.7x larger copy turned 37°): far ground stops showing the tile grid
float4 terrainLayer(uint texture, float2 uv, float farBlend)
{
    if (texture == kNoTexture)
        return float4(0.5, 0.5, 0.5, 0.5);
    float4 nearSample = mkSample2D(texture, g_linearWrap, uv);
    float2 farUv = float2(uv.x * 0.7986 - uv.y * 0.6018, uv.x * 0.6018 + uv.y * 0.7986) * 0.27 + 0.31;
    float4 farSample = mkSample2D(texture, g_linearWrap, farUv);
    return lerp(nearSample, nearSample * 0.5 + farSample * 0.5, farBlend);
}

// Rock (layer 3) on steep slopes: triplanar so walls don't stretch
float4 terrainRock(uint texture, float3 p, float3 n, float tiling, float farBlend)
{
    float3 w = pow(abs(n), 4.0);
    w /= max(w.x + w.y + w.z, 1e-4);
    float4 c = terrainLayer(texture, p.xz / tiling, farBlend) * w.y;
    if (w.x > 0.02)
        c += terrainLayer(texture, p.zy / tiling, farBlend) * w.x;
    if (w.z > 0.02)
        c += terrainLayer(texture, p.xy / tiling, farBlend) * w.z;
    return c;
}

// Eight layers (kTerrainLayers8): weights 0..3 from the vertex color as with four, 4..7 from the second splat map per pixel; their
// textures, tiling, roughness and that map sit in surfaceParams. The same rules, variation and height blend as with four layers
uint terrainTextureIndex(float v)
{
    return v < 0.0 ? kNoTexture : uint(v);
}

TerrainSurface terrainSurface8(FrameConstants frame, Material mat, VSOutput input)
{
    float3 p = input.worldPos;
    float3 n = normalize(input.normal);
    float dist = distance(p, frame.cameraPos.xyz);
    float farBlend = saturate((dist - 6.0) / 40.0);
    float4 tiling = max(float4(mat.outlineColor, mat.outlineWidth), 0.05);
    float4 rough = float4(mat.rimColor, mat.rimStrength);
    float4 rules = float4(mat.dissolveColor, mat.dissolveEdge);
    float4 tex2 = mat.surfaceParams[0], tiling2 = max(mat.surfaceParams[1], 0.05), rough2 = mat.surfaceParams[2];
    float size = mat.surfaceParams[3].y;

    float4 w = input.splat;
    // Texel centers: the map's first and last texels lie on the box's edges, like the vertex weights
    float4 w2 = mkSampleLevel2D(uint(mat.surfaceParams[3].x), g_linearClamp, (saturate(input.uv) * (size - 1.0) + 0.5) / size, 0.0);
    if (dot(w, float4(1.0, 1.0, 1.0, 1.0)) + dot(w2, float4(1.0, 1.0, 1.0, 1.0)) < 0.01)
        w = float4(1.0, 0.0, 0.0, 0.0);
    float slope = 1.0 - n.y;
    float rock = smoothstep(rules.x, rules.x + 0.15, slope);
    float wet = 1.0 - smoothstep(rules.y, rules.y + max(rules.z, 0.01), p.y);
    float wetAmount = wet * 0.85 * (1.0 - rock);
    w = lerp(w, float4(0.0, 0.0, 1.0, 0.0), wetAmount);
    w2 *= 1.0 - wetAmount;
    w = lerp(w, float4(0.0, 0.0, 0.0, 1.0), rock);
    w2 *= 1.0 - rock;
    float macro = valueNoise(float3(p.xz * 0.045, 1.7)) * 0.65 + valueNoise(float3(p.xz * 0.19, 4.1)) * 0.35;
    w.y *= lerp(0.55, 1.45, macro);
    float total = max(dot(w, float4(1.0, 1.0, 1.0, 1.0)) + dot(w2, float4(1.0, 1.0, 1.0, 1.0)), 1e-4);
    w /= total;
    w2 /= total;

    float4 l0 = terrainLayer(mat.textures.x, p.xz / tiling.x, farBlend);
    float4 l1 = terrainLayer(mat.textures.y, p.xz / tiling.y, farBlend);
    float4 l2 = terrainLayer(mat.textures.z, p.xz / tiling.z, farBlend);
    float4 l3 = slope > 0.08 ? terrainRock(mat.textures.w, p, n, tiling.w, farBlend) : terrainLayer(mat.textures.w, p.xz / tiling.w, farBlend);
    float4 l4 = terrainLayer(terrainTextureIndex(tex2.x), p.xz / tiling2.x, farBlend);
    float4 l5 = terrainLayer(terrainTextureIndex(tex2.y), p.xz / tiling2.y, farBlend);
    float4 l6 = terrainLayer(terrainTextureIndex(tex2.z), p.xz / tiling2.z, farBlend);
    float4 l7 = terrainLayer(terrainTextureIndex(tex2.w), p.xz / tiling2.w, farBlend);

    float4 heights = float4(l0.a, l1.a, l2.a, l3.a), heights2 = float4(l4.a, l5.a, l6.a, l7.a);
    float4 score = w + heights * 0.6 * saturate(w * 4.0);
    float4 score2 = w2 + heights2 * 0.6 * saturate(w2 * 4.0);
    float4 highest = max(score, score2);
    float top = max(max(highest.x, highest.y), max(highest.z, highest.w));
    // step: with eight layers the top score can be under the margin, and a layer without weight must not come in
    float4 b = max(score - (top - 0.18), 0.0) * step(1e-4, w);
    float4 b2 = max(score2 - (top - 0.18), 0.0) * step(1e-4, w2);
    float sum = max(dot(b, float4(1.0, 1.0, 1.0, 1.0)) + dot(b2, float4(1.0, 1.0, 1.0, 1.0)), 1e-4);
    b /= sum;
    b2 /= sum;

    TerrainSurface s;
    s.albedo = l0.rgb * b.x + l1.rgb * b.y + l2.rgb * b.z + l3.rgb * b.w + l4.rgb * b2.x + l5.rgb * b2.y + l6.rgb * b2.z + l7.rgb * b2.w;
    s.albedo *= lerp(0.82, 1.12, macro);
    s.roughness = dot(b, rough) + dot(b2, rough2);
    float h = (dot(b, heights) + dot(b2, heights2)) * rules.w;
    float3 dpdx = ddx(p), dpdy = ddy(p);
    float3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    float3 grad = sign(det) * (ddx(h) * r1 + ddy(h) * r2);
    s.normal = normalize(abs(det) * n - grad);
    if (!(dot(s.normal, s.normal) > 0.0))
        s.normal = n;
    return s;
}

TerrainSurface terrainSurface(FrameConstants frame, Material mat, VSOutput input)
{
    if (mat.features & kTerrainLayers8)
        return terrainSurface8(frame, mat, input);
    float3 p = input.worldPos;
    float3 n = normalize(input.normal);
    float dist = distance(p, frame.cameraPos.xyz);
    float farBlend = saturate((dist - 6.0) / 40.0);
    float4 tiling = max(float4(mat.outlineColor, mat.outlineWidth), 0.05);
    float4 rough = float4(mat.rimColor, mat.rimStrength);
    float4 rules = float4(mat.dissolveColor, mat.dissolveEdge);

    // Weights: the painted splat map, plus rock on steep slopes and wet mud below the wet height
    float4 w = input.splat;
    if (dot(w, float4(1.0, 1.0, 1.0, 1.0)) < 0.01)
        w = float4(1.0, 0.0, 0.0, 0.0);
    float slope = 1.0 - n.y;
    float rock = smoothstep(rules.x, rules.x + 0.15, slope);
    float wet = 1.0 - smoothstep(rules.y, rules.y + max(rules.z, 0.01), p.y);
    w = lerp(w, float4(0.0, 0.0, 1.0, 0.0), wet * 0.85 * (1.0 - rock));
    w = lerp(w, float4(0.0, 0.0, 0.0, 1.0), rock);
    // Large-scale variation so painted areas don't end in even bands
    float macro = valueNoise(float3(p.xz * 0.045, 1.7)) * 0.65 + valueNoise(float3(p.xz * 0.19, 4.1)) * 0.35;
    w.y *= lerp(0.55, 1.45, macro);
    w /= max(dot(w, float4(1.0, 1.0, 1.0, 1.0)), 1e-4);

    float4 l0 = terrainLayer(mat.textures.x, p.xz / tiling.x, farBlend);
    float4 l1 = terrainLayer(mat.textures.y, p.xz / tiling.y, farBlend);
    float4 l2 = terrainLayer(mat.textures.z, p.xz / tiling.z, farBlend);
    float4 l3 = slope > 0.08 ? terrainRock(mat.textures.w, p, n, tiling.w, farBlend) : terrainLayer(mat.textures.w, p.xz / tiling.w, farBlend);

    // Height blend: the layer whose height pokes out wins the boundary (moss fills cracks, rock tops show through mud)
    float4 heights = float4(l0.a, l1.a, l2.a, l3.a);
    float4 score = w + heights * 0.6 * saturate(w * 4.0);
    float top = max(max(score.x, score.y), max(score.z, score.w));
    float4 b = max(score - (top - 0.18), 0.0);
    b /= max(dot(b, float4(1.0, 1.0, 1.0, 1.0)), 1e-4);

    TerrainSurface s;
    s.albedo = l0.rgb * b.x + l1.rgb * b.y + l2.rgb * b.z + l3.rgb * b.w;
    s.albedo *= lerp(0.82, 1.12, macro);
    s.roughness = dot(b, rough);
    // Normal from the blended height (surface gradient, no tangents): rules.w = bump height in meters
    float h = dot(b, heights) * rules.w;
    float3 dpdx = ddx(p), dpdy = ddy(p);
    float3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    float3 grad = sign(det) * (ddx(h) * r1 + ddy(h) * r2);
    s.normal = normalize(abs(det) * n - grad);
    // not isnan(): current Tint refuses OpIsNan (no NaN in WGSL); a NaN or zero length fails this comparison the same way
    if (!(dot(s.normal, s.normal) > 0.0))
        s.normal = n;
    return s;
}

// Height fog: density d·exp(-f·(y − base)) integrated from the camera to the point (closed form). Returns optical depth
float heightFogDepth(FrameConstants f, float3 worldPos)
{
    if (kPlain || f.heightFog.x <= 0.0)
        return 0.0;
    float3 ray = worldPos - f.cameraPos.xyz;
    float dist = length(ray);
    float falloff = f.heightFog.z;
    float start = f.heightFog.x * exp(min(-falloff * (f.cameraPos.y - f.heightFog.y), 40.0));
    float t = falloff * ray.y;
    float k = abs(t) > 1e-3 ? (1.0 - exp(-t)) / t : 1.0 - 0.5 * t;
    return start * k * dist;
}

// How much of the surface color survives the fog (1 = clear): distance fog and height fog together
float fogTransmittance(FrameConstants f, float3 worldPos)
{
    float dist = distance(worldPos, f.cameraPos.xyz);
    float heightPart = heightFogDepth(f, worldPos);
    float clear = exp(-dist * f.fogColor.a - heightPart);
    if (!kPlain && f.heightFog.x > 0.0)
        clear = max(clear, 1.0 - f.heightFog.w);
    return clear;
}

// Animated emissive (kMaterialGlow): a factor 0..1 on the emissive color. A sine pulse, or at flicker 1 value noise over 8 steps per pulse,
// dipping by depth: 1 - depth at the lowest point. t is the view time (FrameParams::time: the shipping exe wraps it every 4096 s)
float glowHash(int i)
{
    uint x = asuint(i);
    x = (x ^ (x >> 16)) * 0x45d9f3bu;
    x = (x ^ (x >> 16)) * 0x45d9f3bu;
    x ^= x >> 16;
    return float(x & 0xFFFFFFu) / 16777216.0;
}

float glowScale(float3 g, float t)
{
    float phase = t * g.y;
    float wave = 0.5 + 0.5 * sin(6.2831853 * phase);
    float steps = phase * 8.0;
    float f = frac(steps);
    float noise = lerp(glowHash((int)floor(steps)), glowHash((int)floor(steps) + 1), f * f * (3.0 - 2.0 * f));
    return lerp(1.0, lerp(wave, noise, saturate(g.z)), saturate(g.x));
}

// Hatching (Toon, Renderer::setHatching): the diffuse lighting is multiplied by 1 - strength where a diagonal line falls on a dark step of the toon ramp. r is the ramp
// value (luma of the linear ramp color): below the threshold lines run one way, below half of it a second layer crosses them. Screen space, so the lines stay a fixed size
float hatchFactor(float2 pixel, float r, float3 hatch) // hatch: spacing, strength, threshold
{
    float spacing = max(hatch.x, 1.0);
    float a1 = 1.0 - smoothstep(hatch.z * 0.9, hatch.z, r);
    float a2 = 1.0 - smoothstep(hatch.z * 0.45, hatch.z * 0.5, r);
    float aa = 0.8 / spacing;
    float l1 = 1.0 - smoothstep(0.18 - aa, 0.18 + aa, abs(frac((pixel.x + pixel.y) / spacing) - 0.5));
    float l2 = 1.0 - smoothstep(0.18 - aa, 0.18 + aa, abs(frac((pixel.x - pixel.y) / spacing) - 0.5));
    return 1.0 - hatch.y * max(a1 * l1, a2 * l2);
}

// Subsurface wrap (kMaterialSubsurface): the extra light a soft, scattering material shows past the terminator. The plain Lambert term is subtracted from the wrapped one,
// so what is left is the band around ndl = 0 (zero facing the sun, and again beyond the wrap), colored by the tint (skin turns red there, wax orange)
float3 subsurfaceLight(Material mat, float3 diffuse, float3 sun, float3 n, float3 l, float shadow)
{
    float w = saturate(mat.sssWrap);
    float ndl = dot(n, l);
    float band = saturate((ndl + w) / (1.0 + w)) - saturate(ndl);
    return diffuse * sun * mat.sssTint * (band * shadow);
}

// kToonFace: how lit the sun leaves this spot, from the face shadow map (MaterialData::faceShadowTexture). 0 and 1 in the map stay dark and lit from every side
float faceSteps(VSOutput input, uint map, float center)
{
    float turn = atan2(abs(input.faceSun.x) + 1e-6, input.faceSun.y) / 3.14159265; // 0 = the sun is ahead of the face, 1 = behind it. Straight above it: 0.5
    float2 uv = input.faceSun.x < 0.0 ? float2(2.0 * center - input.uv.x, input.uv.y) : input.uv;
    float soft = min(g_toonFeather * 0.5, 0.15); // wider, and the sun's turning would hardly show
    return saturate((mkSample2D(map, g_linearWrap, uv).r + 0.5 * g_toonShift - lerp(soft, 1.0 - soft, turn)) / (2.0 * soft) + 0.5);
}

// kToonHair: the band around the head, where the hair leans as much as hairPosition says
float3 hairHighlight(ToonExtras t, VSOutput input, float3 n, float3 v)
{
    float3 up = normalize(input.headUp);
    float height = dot(n, up) - t.hairPosition - 0.5 * dot(v, up);
    if (t.hairShiftTexture != kNoTexture)
        height -= mkSample2D(t.hairShiftTexture, g_linearWrap, input.uv).r * t.hairShiftScale;
    float away = abs(height) / (0.5 * t.hairWidth); // 1 = its edge
    float band = 1.0 - smoothstep(1.0 - max(t.hairSoftness, 1e-3), 1.0, away);
    return t.hairColor * sampleTexture(t.hairTexture, input.uv, float4(1, 1, 1, 1)).rgb * (band * smoothstep(0.1, 0.7, dot(n, v))); // fades toward the sides
}

// kToonMatcap and kToonRim: MToon's "Rim Lighting". light = what falls on this spot
float3 toonRim(ToonExtras t, uint extras, VSOutput input, float3 n, float3 v, float3 light)
{
    float3 rim = float3(0.0, 0.0, 0.0);
    if (extras & kToonMatcap)
    {
        float3 x = normalize(float3(-v.z, 0.0, v.x + 1e-6)), y = cross(x, v); // right and up as seen from here
        rim = t.matcapColor * mkSample2D(t.matcapTexture, g_linearClamp, float2(dot(x, n), -dot(y, n)) * 0.495 + 0.5).rgb;
    }
    if (extras & kToonRim)
        rim += t.rimColor * pow(saturate(1.0 - dot(n, v) + t.rimLift), t.rimPower);
    return rim * sampleTexture(t.rimTexture, input.uv, float4(1, 1, 1, 1)).rgb * lerp(float3(1.0, 1.0, 1.0), light, t.rimLightingMix);
}

// What toonShade leaves for addLights
static bool g_shines = false;
static uint g_extras = 0u;
static ToonExtras g_more;
static float3 g_steps, g_ambient;

// kMaterialToon: MToon's shading (VRMC_materials_mtoon 1.0 "Lighting" and "Global Illumination"). lit = the base color, ambient = ambientAt the normal.
// Sets g_toon, so what is shaded after it in this pixel takes the toon way too. Sun and ambient only: the caller adds the point lights, once. A second
// inlined copy of them in one shader made the see-through shots time out on a Mac's GPU (MoltenVK)
float3 toonShade(FrameConstants frame, VSOutput input, float3 lit, float3 n, float3 ambient, float shadow)
{
    Toon t = loadToon(frame, input.material);
    g_toon = true;
    g_toonReceive = t.receiveShadow;
    g_toonFeather = max(1.0 - t.shadingToony, 1e-3);
    g_toonRamp = t.textures.z;
    g_toonShift = t.shadingShift;
    if (t.textures.y != kNoTexture)
        g_toonShift += sampleTexture(t.textures.y, input.uv, float4(0.0, 0.0, 0.0, 0.0)).r * t.shadingShiftTextureScale;
    float3 shade = t.shadeColor * input.albedo * sampleTexture(t.textures.x, input.uv, float4(1, 1, 1, 1)).rgb;
    uint extras = toonExtras(frame, input.material);
    ToonExtras more = (ToonExtras)0;
    if (extras != 0u)
        more = loadToonExtras(frame, input.material);
    float3 steps;
    if (extras & kToonFace)
        steps = toonRamp(faceSteps(input, more.faceTexture, more.faceCenter) * receivedShadow(shadow));
    else
        steps = toonSteps(dot(n, frame.sunDir.xyz), receivedShadow(shadow));
    float3 color = lerp(shade, lit, steps) * frame.sunColor.rgb;
    if (t.giEqualization > 0.0)
        ambient = lerp(ambient, 0.5 * (ambientAt(frame, input.worldPos, float3(0.0, 1.0, 0.0)) + ambientAt(frame, input.worldPos, float3(0.0, -1.0, 0.0))), t.giEqualization);
    // Matcap, rim and hair ring need the point lights too: addLights adds them, with the one copy of the light code
    g_shines = (extras & (kToonMatcap | kToonRim | kToonHair)) != 0u;
    g_extras = extras;
    g_more = more;
    g_steps = steps;
    g_ambient = ambient;
    return color + lit * ambient;
}

float3 rimLight(Material mat, float ndv) { return mat.rimColor * (mat.rimStrength * pow(1.0 - ndv, 3.0)); } // edges nearly perpendicular to the view direction

// The point lights on a surface of color lit, with a toon material's matcap, rim and hair ring. Call it once per shader, after toonShade
float3 addLights(FrameConstants frame, VSOutput input, float3 lit, float3 n, float3 v, float3 f0, float roughness, float shadow)
{
    float3 lights = pointLights(frame, input.lights, input.position.xy, input.worldPos, n, v, g_shines ? float3(1.0, 1.0, 1.0) : lit, f0, roughness);
    if (!g_shines)
        return lights;
    float3 color = lit * lights;
    if (g_extras & (kToonMatcap | kToonRim))
        color += toonRim(g_more, g_extras, input, n, v, frame.sunColor.rgb * receivedShadow(shadow) + g_ambient + lights);
    if (g_extras & kToonHair)
        color += hairHighlight(g_more, input, n, v) * (frame.sunColor.rgb * g_steps + g_ambient + lights);
    return color;
}

// Instance flash + fog + screen flash (shared by main and outline passes)
float4 finishColor(FrameConstants frame, VSOutput input, float3 color)
{
    float flash = float((input.flags >> 16) & 0xFFu) / 255.0;
    color = lerp(color, float3(1.0, 1.0, 1.0), flash);
    float fog = fogTransmittance(frame, input.worldPos);
    return float4(lerp(lerp(frame.fogColor.rgb, color, fog), frame.screenTint.rgb, frame.screenTint.a), 1.0);
}

// Water areas (render::WaterArea)
struct WaterBody
{
    float3 lo, hi, flow;
    float caustics, wetBand;
};
WaterBody loadWaterBody(FrameConstants frame, uint i)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = frame.water.z + i * 48;
    float4 a = loadFloat4(b, o), c = loadFloat4(b, o + 16), d = loadFloat4(b, o + 32);
    WaterBody w;
    w.lo = a.xyz;
    w.caustics = a.w;
    w.hi = c.xyz;
    w.wetBand = c.w;
    w.flow = d.xyz;
    return w;
}

// The thin bright web that waves focus on a bed: two ridged noise layers drifting apart, 0..1
float causticWeb(float2 q, float t)
{
    float a = 1.0 - abs(valueNoise(float3(q * 1.7 + float2(0.21, 0.13) * t, t * 0.55)) * 2.0 - 1.0);
    float b = 1.0 - abs(valueNoise(float3(q.yx * 2.3 - float2(0.17, 0.23) * t, t * 0.7 + 7.3)) * 2.0 - 1.0);
    float web = a * b;
    web *= web;
    return web * web;
}

// The current at a point: areas blend across their shared edges, so neighbors with different currents don't seam
float3 waterCurrent(FrameConstants frame, float3 p)
{
    float3 flow = 0.0;
    float total = 0.0;
    for (uint i = 0; i < frame.water.w; ++i)
    {
        WaterBody w = loadWaterBody(frame, i);
        if (p.y > w.hi.y + 0.6 || p.y < w.lo.y - 0.5)
            continue;
        float2 inside = min(p.xz - w.lo.xz, w.hi.xz - p.xz);
        float share = saturate(0.5 + min(inside.x, inside.y) / 2.0);
        flow += w.flow * share;
        total += share;
    }
    return total > 0.0 ? flow / total : 0.0;
}

// Something carried by a current can't be shifted by flow * time (it would tear where the flow varies): two copies, each shifted for at most
// kFlowPeriod seconds and faded out as it starts over. Returns the two positions; the result is lerp(at second, at first, weight)
static const float kFlowPeriod = 3.0;
float waterCarried(float2 xz, float2 flow, float t, out float2 first, out float2 second)
{
    float a = frac(t / kFlowPeriod), b = frac(t / kFlowPeriod + 0.5);
    first = xz - flow * (a * kFlowPeriod);
    second = xz - flow * (b * kFlowPeriod) + float2(1.37, 2.71);
    return 1.0 - abs(2.0 * a - 1.0);
}

// What water does to a surface point near or under it: moving light (the sun's color), and wet surfaces darker and glossier
void waterSurroundings(inout FrameConstants frame, float3 p, inout float3 albedo, inout float roughness)
{
    for (uint i = 0; i < frame.water.w; ++i)
    {
        WaterBody w = loadWaterBody(frame, i);
        const float margin = 0.06; // the walls of a pool are on the box's faces
        float above = p.y - w.hi.y;
        if (p.x < w.lo.x - margin || p.x > w.hi.x + margin || p.z < w.lo.z - margin || p.z > w.hi.z + margin || p.y < w.lo.y - 0.5 ||
            above > w.wetBand)
            continue;
        if (w.wetBand > 0.0)
        {
            float wet = above <= 0.0 ? 1.0 : 1.0 - smoothstep(0.6, 1.0, above / w.wetBand);
            albedo *= lerp(1.0, 0.6, wet);
            if (above > 0.0)
                roughness = lerp(roughness, min(roughness, 0.12), wet);
        }
        if (w.caustics > 0.0 && above < 0.0)
        {
            float depth = -above;
            float3 l = frame.sunDir.xyz;
            float2 q = p.xz + l.xz / max(l.y, 0.35) * depth; // where the sun's ray entered the surface
            float2 flow = waterCurrent(frame, p).xz;
            float web;
            if (dot(flow, flow) > 0.0025)
            {
                float2 first, second;
                float weight = waterCarried(q, flow, frame.wind.w, first, second);
                web = lerp(causticWeb(second, frame.wind.w), causticWeb(first, frame.wind.w), weight);
            }
            else
                web = causticWeb(q, frame.wind.w);
            float fade = w.caustics * saturate(depth / 0.15) * exp(-depth * 0.22);
            frame.sunColor.rgb *= 1.0 + fade * (web * 5.0 - 0.35);
        }
        return;
    }
}

float4 PSMain(VSOutput input, bool isFront : SV_IsFrontFace) : SV_Target
{
    FrameConstants frame = loadFrame();
    const uint debugView = kPlain ? 0u : pc.debugView;
    g_probePoint = input.worldPos;
    if (frame.probes.z != 0) g_mkGradScale = asfloat(frame.probes.z);
    if (!kPlain && frame.waterPlane.y > 0.0 && input.worldPos.y < frame.waterPlane.x - 0.03) // the mirrored pass: only what is above the surface
        discard;
    Material mat = loadMaterial(frame, input.material);
    // Meshes with a double-sided material are drawn without culling: other materials of the mesh still drop their back faces
    if (!isFront && !(mat.features & kMaterialDoubleSided))
        discard;
    // Materials with a surface shader (id in the upper 16 feature bits) are drawn by their own pipeline, once per id in the mesh.
    // View modes use the built-in pipelines, which then draw every material
#if MK_BLEND
    if (input.material != pc.surface || isMagic(mat))
        discard;
#else
    if (debugView == 0u && (mat.features >> 16) != pc.surface)
        discard;
#endif
    const bool terrain = !kPlain && (mat.features & kMaterialTerrain) != 0;
    float4 base = float4(1, 1, 1, 1);
    float edge = 0.0, alpha = 1.0;
    float3 n = normalize(input.normal);
    float roughness, metallic;
    float3 emissive, albedo;
    if (terrain)
    {
        TerrainSurface ts = terrainSurface(frame, mat, input);
        n = ts.normal;
        roughness = clamp(ts.roughness, 0.04, 1.0);
        metallic = 0.0;
        emissive = 0.0;
        albedo = input.albedo * mat.baseColor.rgb * ts.albedo;
    }
    else
    {
        base = mat.baseColor * sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
        if (mat.alphaCutoff > 0.0 && base.a < mat.alphaCutoff)
            discard;
#if MK_BLEND
        alpha = blendAlpha(mat, base.a, input.splat.a);
        if (alpha >= kSolidAlpha || alpha < 0.002)
            discard;
#else
        if (!kPlain && debugView == 0u && belowBlend(mat, base.a, input.splat.a, kSolidAlpha))
            discard;
#endif
        edge = dissolveEdge(mat, input);
        if (!isFront)
            n = -n; // back face of a double-sided material: light it as the side the camera sees
        if (mat.textures.y != kNoTexture)
        {
            float2 xy = (sampleTexture(mat.textures.y, input.uv, float4(0.5, 0.5, 1, 1)).xy * 2.0 - 1.0) * mat.normalScale;
            float3 mapNormal = float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
            n = perturbNormal(n, input.worldPos, input.uv, mapNormal);
        }
        float4 mr = sampleTexture(mat.textures.z, input.uv, float4(1, 1, 1, 1));
        roughness = clamp(mat.roughness * mr.g, 0.04, 1.0);
        metallic = saturate(mat.metallic * mr.b);
        emissive = mat.emissive * sampleTexture(mat.textures.w, input.uv, float4(1, 1, 1, 1)).rgb;
        if (mat.features & kMaterialGlow)
            emissive *= glowScale(mat.glow, frame.wind.w);
        albedo = input.albedo * base.rgb;
    }
#ifdef MK_SURFACE
    {
        SurfaceInput si;
        si.uv = input.uv;
        si.worldPos = input.worldPos;
        si.viewDir = normalize(frame.cameraPos.xyz - input.worldPos);
        si.time = frame.wind.w;
        si.params = mkSurfaceParams(mat.surfaceParams);
        si.base.albedo = albedo;
        si.base.normal = n;
        si.base.roughness = roughness;
        si.base.metallic = metallic;
        si.base.emissive = emissive;
        Surface s = surf(si);
        albedo = s.albedo;
        n = normalize(s.normal);
        roughness = clamp(s.roughness, 0.04, 1.0);
        metallic = saturate(s.metallic);
        emissive = s.emissive;
    }
#endif

    if (input.flags & 1u)
    {
        float2 cell = floor(input.worldPos.xz * 0.25);
        float checker = fmod(abs(cell.x + cell.y), 2.0);
        albedo *= lerp(1.0, 0.85, checker);
    }

    if (!kPlain && debugView == 0u && frame.water.w != 0u)
        waterSurroundings(frame, input.worldPos, albedo, roughness);

    float3 l = frame.sunDir.xyz;
    float halfLambert = dot(n, l) * 0.5 + 0.5;

    // Editor view modes (no fog/flash)
    if (debugView == 2)
        return float4(n * 0.5 + 0.5, 1.0);
    if (debugView == 4) // additive blend (linear color): one layer is dark brown, over ten layers bright orange
        return float4(0.02, 0.008, 0.002, 1.0);
    if (debugView == 3)
    {
        uint lod = (input.flags >> 8) & 3u;
        float3 tint = lod == 0 ? float3(0.2, 0.8, 0.25) : (lod == 1 ? float3(0.95, 0.8, 0.15) : float3(0.95, 0.25, 0.2));
        return float4(tint * (0.35 + 0.65 * halfLambert), 1.0);
    }
    if (debugView == 5) // material features: outline red, wind green, rim blue, dissolve yellow (summed when combined)
    {
        uint f = mat.features;
        float3 tint = float3((f & kMaterialOutline) ? 0.9 : 0.0, (f & kMaterialWind) ? 0.8 : 0.0, (f & kMaterialRim) ? 0.9 : 0.0);
        if (f & kMaterialDissolve)
            tint += float3(0.8, 0.7, 0.0);
        if (f == 0)
            tint = float3(0.45, 0.45, 0.45);
        return float4(saturate(tint) * (0.35 + 0.65 * halfLambert), 1.0);
    }
#if DEBUG_VIEWS
    if (debugView >= 6 && debugView <= 9) // base color, roughness, metallic, emissive: the surface values before lighting
    {
        if (debugView == 6)
            return float4(albedo, 1.0);
        if (debugView == 7)
            return float4(roughness.xxx, 1.0);
        if (debugView == 8)
            return float4(metallic.xxx, 1.0);
        return float4(emissive, 1.0);
    }
    if (debugView == 13) // shadow cascades: 0 green, 1 yellow, 2 orange, 3 blue, none gray
    {
        uint c = shadowCascadeAt(frame, input.worldPos);
        float3 tint = c == 0 ? float3(0.2, 0.8, 0.25) : (c == 1 ? float3(0.95, 0.8, 0.15) : float3(0.5, 0.5, 0.5));
        if (c == 2 || c == 3)
            tint = c == 2 ? float3(0.95, 0.45, 0.15) : float3(0.25, 0.45, 0.95);
        return float4(tint * (0.35 + 0.65 * halfLambert), 1.0);
    }
    if (debugView == 16) // Forward+ light clusters: lights in this pixel's cluster, blue (1) to red (all kept), magenta where lights were dropped, gray = off
    {
        float3 tint = float3(0.35, 0.35, 0.35);
        if (frame.cluster.x != 0u)
        {
            uint total = mkBufferLoad(frame.cluster.x - 1u, clusterListBase(frame, input.position.xy, input.worldPos));
            tint = total == 0u ? float3(0.12, 0.12, 0.12)
                               : (total > frame.cluster2.y ? float3(1.0, 0.0, 1.0) : heatRamp((float)total / (float)max(frame.cluster2.y, 1u)));
        }
        return float4(tint * (0.35 + 0.65 * halfLambert), 1.0);
    }
    if (debugView == 14 || debugView == 15) // mip level and texel density of the base color texture (dark gray: no texture)
    {
        float3 tint = float3(0.25, 0.25, 0.25);
        if (mat.textures.x != kNoTexture)
        {
            if (debugView == 14)
                tint = heatRamp(mkLod2D(mat.textures.x, g_linearWrap, input.uv) / 5.0);
            else
            {
                float2 size = float2(mkTextureSize2D(mat.textures.x));
                float2 tx = ddx(input.uv) * size, ty = ddy(input.uv) * size;
                float texelArea = abs(tx.x * ty.y - tx.y * ty.x); // texels per pixel
                float worldArea = length(cross(ddx(input.worldPos), ddy(input.worldPos))); // square meters per pixel
                float density = sqrt(texelArea / max(worldArea, 1e-12)); // texels per meter
                tint = heatRamp((log2(max(density, 1.0)) - 4.0) / 8.0); // 16 -> blue, 256 -> green, 4096 -> red
            }
        }
        return float4(tint * (0.35 + 0.65 * halfLambert), 1.0);
    }
#endif

    float3 ambient = ambientAt(frame, input.worldPos, n);
    float3 v = normalize(frame.cameraPos.xyz - input.worldPos);
    float ndv = max(dot(n, v), 1e-4);
#if LIGHTING_MODEL != 2
    // The side facing away from the sun is already dark: removing shadows near the terminator hides shadow map stairs on round surfaces
    float3 geometric = normalize(input.normal);
    float shadow = lerp(1.0, sunShadow(frame, input.worldPos, geometric), saturate(dot(geometric, l) * 4.0));
    float3 color, diffuse = albedo * (1.0 - metallic), f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
#if MK_MTOON
    if (mat.features & kMaterialToon)
    {
        diffuse = albedo;
        color = toonShade(frame, input, albedo, n, ambient, shadow) + emissive;
    }
    else
#endif
    {
#endif

#if LIGHTING_MODEL == 0
    // GGX specular (one sun) + metals put their color into specular with no diffuse. Environment reflection is in the sky HDRI term
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l)), ndh = saturate(dot(n, h)), vdh = saturate(dot(v, h));
    float a = roughness * roughness, a2 = a * a;
    float d = a2 / (3.14159265 * pow(ndh * ndh * (a2 - 1.0) + 1.0, 2.0));
    float k = a * 0.5;
    float vis = 1.0 / ((ndl * (1.0 - k) + k) * (ndv * (1.0 - k) + k) * 4.0);
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
    float3 specular = d * vis * fresnel * ndl;
    float3 ambientSpecular = hasReflection(frame, input.probe) ? reflection(frame, reflect(-v, n), roughness, input.probe) * envBrdf(f0, roughness, ndv)
                                              : f0 * ambient * (1.0 - roughness * 0.7); // old approximation without an HDRI
    float3 sunDiffuse = diffuse * (frame.sunColor.rgb * (halfLambert * halfLambert * shadow));
    float3 sunSpecular = specular * frame.sunColor.rgb * shadow;
    float3 ambientDiffuse = diffuse * ambient;
    g_physical = !kPlain && frame.water2.y != 0u;
    if (g_physical)
    {
        // Specular antialiasing (Tokuyoshi and Kaplanyan 2019): normals that change within a pixel widen the highlight instead of sparkling
        float3 dx = ddx(n), dy = ddy(n);
        float kernel = min(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.18);
        roughness = sqrt(sqrt(saturate(a2 + kernel)));
        float3 ab = envBrdf(1.0, roughness, ndv); // reflected share of white light by one bounce
        g_energy = 1.0 + f0 * (1.0 / max(ab.x, 0.1) - 1.0);
        g_coat = saturate(mat.clearcoat);
        g_coatRoughness = clamp(mat.clearcoatRoughness, 0.04, 1.0);
        g_coatNormal = terrain ? n : normalize(input.normal) * (isFront ? 1.0 : -1.0);
        float occlusion = 1.0;
        if (!terrain && mat.occlusionTexture != kNoTexture)
            occlusion = saturate(1.0 + mat.occlusionStrength * (sampleTexture(mat.occlusionTexture, input.uv, float4(1, 1, 1, 1)).r - 1.0));
        float3 specularColor = envBrdf(f0, roughness, ndv) * g_energy;
        float specularOcclusion = saturate(pow(ndv + occlusion, exp2(-16.0 * roughness - 1.0)) - 1.0 + occlusion); // Lagarde
        ambientSpecular = (hasReflection(frame, input.probe) ? reflection(frame, reflect(-v, n), roughness, input.probe) * specularColor
                                                             : f0 * ambient * (1.0 - roughness * 0.7)) * specularOcclusion;
        ambientDiffuse = diffuse * (1.0 - saturate(specularColor)) * ambient * occlusion;
        physicalLight(n, v, l, diffuse, f0, roughness, sunDiffuse, sunSpecular);
        sunDiffuse *= frame.sunColor.rgb * shadow;
        sunSpecular *= frame.sunColor.rgb * shadow;
        if (g_coat > 0.0)
        {
            // What the coat reflects of the surroundings, taken from what is under it
            float cndv = max(dot(g_coatNormal, v), 1e-4);
            float under = 1.0 - g_coat * (0.04 + 0.96 * pow(1.0 - cndv, 5.0));
            float3 coatEnv = hasReflection(frame, input.probe)
                                 ? reflection(frame, reflect(-v, g_coatNormal), g_coatRoughness, input.probe) * (envBrdf(0.04, g_coatRoughness, cndv).x * g_coat)
                                 : ambient * (1.0 - under);
            ambientDiffuse *= under;
            ambientSpecular = ambientSpecular * under + coatEnv * specularOcclusion;
        }
    }
#if DEBUG_VIEWS
    if (debugView == 10) // sun only: diffuse and specular with the shadow
        return float4(sunDiffuse + sunSpecular, 1.0);
    if (debugView == 11) // ambient only
        return float4(ambientDiffuse, 1.0);
    if (debugView == 12) // reflections only
        return float4(ambientSpecular, 1.0);
#endif
    color = sunDiffuse + ambientDiffuse + sunSpecular +
                   ambientSpecular + emissive;
#elif LIGHTING_MODEL == 1
    // Toon: diffuse via ramp texture (half Lambert → color steps), highlight is a single hard-edged spot. Metals tint highlights/environment
    // Shade goes to the dark side of the ramp (half of half Lambert)
    float3 ramp = mkSampleLevel2D(frame.style.x, g_linearClamp, float2(saturate(halfLambert * lerp(0.5, 1.0, shadow)), 0.5), 0).rgb;
    ramp *= ramp; // sRGB image → linear approximation
    float hatch = 1.0;
    if (asfloat(frame.style.z) > 0.0)
        hatch = hatchFactor(input.position.xy, dot(ramp, float3(0.3333, 0.3333, 0.3333)), float3(asfloat(frame.style.y), asfloat(frame.style.z), asfloat(frame.style.w)));
    float3 h = normalize(l + v);
    float shininess = 2.0 / max(roughness * roughness * roughness * roughness, 1e-3) - 2.0;
    float highlight = smoothstep(0.45, 0.55, pow(saturate(dot(n, h)), shininess)) * step(0.0, dot(n, l)) * (1.0 - roughness * 0.8) * step(0.5, shadow);
    float3 envSpecular = hasReflection(frame, input.probe) ? reflection(frame, reflect(-v, n), roughness, input.probe) * envBrdf(f0, roughness, ndv)
                                          : f0 * ambient * (1.0 - roughness * 0.7);
    color = diffuse * (frame.sunColor.rgb * ramp + ambient) * hatch + highlight * f0 * frame.sunColor.rgb * 4.0 + envSpecular + emissive;
#else
    // Unlit: color as is (still gets rim/fog/flash)
    float3 color = albedo + emissive;
#endif

#if LIGHTING_MODEL != 2
    }
    color += addLights(frame, input, diffuse, n, v, f0, roughness, shadow);
    if (!terrain && (mat.features & kMaterialUnlit))
        color = albedo + emissive;
    if (!kPlain && (mat.features & kMaterialSubsurface))
        color += subsurfaceLight(mat, diffuse, frame.sunColor.rgb, n, l, shadow);
#endif
    if (mat.features & kMaterialRim)
        color += rimLight(mat, ndv);
    float glow = float((input.flags >> 10) & 0x3Fu) / 63.0; // instanceGlow
    if (glow > 0.0)
    {
        float3 tint = (mat.features & kMaterialRim) ? mat.rimColor : lerp(albedo, float3(1.0, 1.0, 1.0), 0.5);
        color += emissive * (3.0 * glow) + tint * (glow * (0.2 + 1.8 * pow(1.0 - ndv, 2.5)));
    }
    color += albedo * (float((input.flags >> 3) & 31u) * 0.25); // instanceEmissive
    color += mat.dissolveColor * edge;

    if (input.flags & 2u) // editor selection highlight
        color = lerp(color, float3(1.0, 0.45, 0.05), 0.45) + float3(0.08, 0.03, 0.0);

    if (pc.highlight != 0u && pc.highlight - 1u == input.material) // Look Dev [Materials] page: the clicked material
        color = lerp(color, float3(0.1, 0.9, 1.0), 0.55) + float3(0.0, 0.05, 0.08);

    return finishColor(frame, input, color) * alpha; // premultiplied (alpha is 1 in the solid pass)
}

// Translucent magic (kMaterialBlend without kMaterialLitBlend on static meshes, drawn after everything opaque, back to front, no depth writes, premultiplied blend).
// Not lit by the sun: the material's emissive color is the glow. Energy bands climb the surface, sparkles drift, the edges seen at a
// grazing angle glow and turn opaque. The base color alpha is how see-through the middle is (1 stays solid, like a frame)
// Water (kMaterialWater). Material fields: baseColor = shallow color + opacity, outlineColor/outlineWidth = deep color / depth scale, rimColor/rimStrength = (wave height, wavelength,
// speed) / foam width, dissolveColor/dissolveEdge = (detail tiling, detail scroll, reflection strength) / foam strength (Renderer.cpp toGpu). pc.debugView = scene depth texture (0 = none)
float waterLinearDepth(float4 params, float z) { return params.y / (z - params.x); } // Particle.hlsl linearDepth, perspective

// Slope of a procedural detail height (value noise) when the material has no normal map
float2 waterNoiseSlope(float2 q)
{
    const float e = 0.07;
    float h = valueNoise(float3(q, 0.0));
    return float2(valueNoise(float3(q + float2(e, 0.0), 0.0)) - h, valueNoise(float3(q + float2(0.0, e), 0.0)) - h) * (1.0 / e) * 0.6;
}

float2 waterDetail(Material mat, float2 uv)
{
    if (mat.textures.y != kNoTexture)
        return mkSample2D(mat.textures.y, g_linearWrap, uv).xy * 2.0 - 1.0;
    return waterNoiseSlope(uv * 5.0);
}

// Splash and wake rings (render::Ripple): each grows from its point and fades over kRippleLife seconds. Returns the slope (dh/dx, dh/dz); crest: 0..1 on a ring
static const float kRippleSpeed = 1.1, kRippleLife = 2.2;
float2 waterRipples(FrameConstants frame, float3 p, out float crest)
{
    float2 slope = 0.0;
    crest = 0.0;
    ByteAddressBuffer b = mkBuffer(pc.ring);
    for (uint i = 0; i < frame.water.y; ++i)
    {
        uint o = frame.water.x + i * 32;
        float4 r = loadFloat4(b, o); // position xyz, age
        float strength = asfloat(b.Load(o + 16));
        if (abs(p.y - r.y) > 1.0 || r.w >= kRippleLife)
            continue;
        float2 d = p.xz - r.xz;
        float dist = length(d);
        float x = dist - r.w * kRippleSpeed - 0.1;
        float env = exp(-x * x * 14.0) * (1.0 - r.w / kRippleLife) * strength / (1.0 + dist);
        float s, c;
        sincos(x * 17.0, s, c);
        slope += d / max(dist, 1e-3) * (env * s);
        crest = max(crest, env * saturate(c));
    }
    return slope;
}

// The pixel where world point q would be, relative to where p is (both in front of the camera)
float2 waterScreenOffset(FrameConstants frame, float3 p, float3 q)
{
    float4 a = mul(float4(p, 1.0), frame.viewProj), b = mul(float4(q, 1.0), frame.viewProj);
    if (a.w <= 1e-3 || b.w <= 1e-3)
        return 0.0;
    return (b.xy / b.w - a.xy / a.w) * float2(0.5, -0.5) * frame.waterView.zw;
}

// The scene copy at a pixel position (bilinear by hand: the copy's size isn't needed), kept inside the view's viewport
float3 waterSceneColor(FrameConstants frame, float2 pixel)
{
    uint index = pc.highlight - 1;
    float2 q = clamp(pixel, frame.waterView.xy + 0.5, frame.waterView.xy + frame.waterView.zw - 0.5) - 0.5;
    int2 i = int2(floor(q));
    float2 f = q - floor(q);
    float3 top = lerp(mkLoad2D(index, i, 0).rgb, mkLoad2D(index, i + int2(1, 0), 0).rgb, f.x);
    float3 bottom = lerp(mkLoad2D(index, i + int2(0, 1), 0).rgb, mkLoad2D(index, i + int2(1, 1), 0).rgb, f.x);
    return lerp(top, bottom, f.y);
}

// How far (view depth, meters) world point q is behind what the screen shows at its pixel (negative: in front of it, or the sky); p is this pixel's point
static const float kWaterOffScreen = -1e9;
float waterBehind(FrameConstants frame, float2 origin, float3 p, float3 q, out float2 pixel)
{
    float4 clip = mul(float4(q, 1.0), frame.viewProj);
    pixel = origin + waterScreenOffset(frame, p, q);
    if (clip.w <= 1e-3 || any(pixel < frame.waterView.xy) || any(pixel >= frame.waterView.xy + frame.waterView.zw))
        return kWaterOffScreen;
    float sceneZ = mkLoad2D(pc.debugView, int2(pixel), 0).r;
    return sceneZ > 0.0 ? waterLinearDepth(frame.depthParams, clip.z / clip.w) - waterLinearDepth(frame.depthParams, sceneZ) : -1.0;
}

// From under the surface: inside Snell's window (about 49 degrees from straight up) the sky and what stands above, outside it the water's own color.
// v: toward the camera (pointing down), n: the wave normal (pointing up)
float4 waterUnderside(FrameConstants frame, Material mat, VSOutput input, float3 v, float3 n)
{
    const float3 p = input.worldPos;
    float3 deep = mat.outlineColor * input.albedo * (ambientAt(frame, p, float3(0.0, 1.0, 0.0)) + frame.sunColor.rgb * 0.25);
    float3 color = deep;
    if (pc.highlight != 0 && pc.debugView != 0) // total internal reflection mirrors the pool: a short march of the reflected ray over the scene depth
    {
        float3 r = reflect(-v, -n);
        float previous = 0.0;
        for (uint i = 1; i <= 12; ++i)
        {
            float along = 0.05 * float(i) * float(i); // fine steps near the surface, 7.2 m at the end
            float2 pixel;
            float behind = waterBehind(frame, input.position.xy, p, p + r * along, pixel);
            if (behind == kWaterOffScreen)
                break;
            if (behind > 0.0) // crossed what is on screen: halve the last step to find where
            {
                float near = previous, far = along;
                [unroll] for (uint k = 0; k < 5; ++k)
                {
                    float middle = 0.5 * (near + far);
                    float2 at;
                    float d = waterBehind(frame, input.position.xy, p, p + r * middle, at);
                    if (d > 0.0) { far = middle; behind = d; pixel = at; }
                    else near = middle;
                }
                if (behind < 0.5) // not a ray that only passes behind something in front
                {
                    float2 inside = (pixel - frame.waterView.xy) / frame.waterView.zw; // fades out toward the screen's edges, past which there is nothing to mirror
                    float fade = saturate(min(min(inside.x, inside.y), min(1.0 - inside.x, 1.0 - inside.y)) * 8.0);
                    color = lerp(deep, waterSceneColor(frame, pixel), 0.45 * fade);
                }
                break;
            }
            previous = along;
        }
    }
    float3 t = refract(-v, -n, 1.333); // water to air; zero = total internal reflection
    if (dot(t, t) > 0.0)
    {
        t = normalize(t);
        float3 above = hasReflection(frame, input.probe) ? reflection(frame, t, 0.05, input.probe)
                                                         : lerp(frame.groundColor.rgb, frame.skyColor.rgb, saturate(t.y * 0.5 + 0.5));
        if (pc.highlight != 0 && pc.debugView != 0) // geometry above the water (the copy's sky is the underwater fog color: keep the sky then)
        {
            float2 shifted = input.position.xy + n.xz * 24.0;
            if (mkLoad2D(pc.debugView, int2(input.position.xy), 0).r > 0.0)
                above = waterSceneColor(frame, shifted);
        }
        float fres = 0.02 + 0.98 * pow(1.0 - saturate(t.y), 5.0);
        color = lerp(above, color, fres);
    }
    return float4(lerp(frame.fogColor.rgb, color, fogTransmittance(frame, p)), 1.0);
}

// The two detail normal layers, scrolling in different directions (scroll = time * the material's speed)
float2 waterFlowDetail(Material mat, float2 uv, float scroll)
{
    return waterDetail(mat, uv + float2(0.8, 0.6) * scroll) + waterDetail(mat, uv * 1.73 + float2(-0.6, 0.8) * (scroll * 1.3) + 0.37);
}

// Foam drawn out along a current
float waterStreak(float2 xz, float2 along, float t)
{
    float2 q = float2(dot(xz, along) * 0.45, dot(xz, float2(-along.y, along.x)) * 2.4);
    return smoothstep(0.66, 0.86, valueNoise(float3(q, t * 0.12)));
}

float4 waterShade(FrameConstants frame, Material mat, VSOutput input)
{
    const float3 p = input.worldPos;
    const float3 toCamera = frame.cameraPos.xyz - p;
    const float dist = length(toCamera);
    const float3 v = toCamera / max(dist, 1e-4);
    const float t = frame.wind.w;
    const float tiling = max(mat.dissolveColor.x, 0.01), flow = mat.dissolveColor.y, reflStrength = mat.dissolveColor.z;
    const float foamWidth = mat.rimStrength, foamStrength = mat.dissolveEdge;
    const float depthScale = max(mat.outlineWidth, 0.01);

    // Normal: the wave slope from the vertex shader plus two detail layers scrolling in different directions and scales (fading out with distance: no shimmer far away)
    const float3 current = waterCurrent(frame, p);
    const float speed = length(current.xz);
    float2 detail;
    if (speed > 0.05)
    {
        float2 first, second;
        float weight = waterCarried(p.xz, current.xz, t, first, second);
        detail = lerp(waterFlowDetail(mat, second / tiling, t * flow), waterFlowDetail(mat, first / tiling, t * flow), weight);
    }
    else
        detail = waterFlowDetail(mat, p.xz / tiling, t * flow);
    float3 nb = normalize(input.normal);
    if ((mat.features & kMaterialWaterSheet) && mat.rimColor.x > 0.0 && mat.rimColor.y > 0.01) // its far vertices are too few for the waves: per pixel
    {
        float2 dx = ddx(p.xz), dy = ddy(p.xz);
        float3 w = waterWave(p.xz, t, mat.rimColor.x, mat.rimColor.y, mat.rimColor.z, 2.0 * sqrt(max(dot(dx, dx), dot(dy, dy))));
        nb = normalize(float3(-w.y, 1.0, -w.z));
    }
    float3 n = normalize(float3(nb.x + detail.x * 0.5 * mat.normalScale * saturate(1.2 - dist / 120.0), nb.y, nb.z + detail.y * 0.5 * mat.normalScale * saturate(1.2 - dist / 120.0)));
    float crest = 0.0;
    float2 ripple = waterRipples(frame, p, crest);
    n = normalize(n - float3(ripple.x, 0.0, ripple.y));
    if (v.y < 0.0) // the camera is below this point of the surface
        return waterUnderside(frame, mat, input, v, n);
    if (dot(n, v) < 0.0) // a grazing wave back: keep the reflection above the horizon
        n = normalize(n + v * (0.05 - dot(n, v)));

    // Water depth under this pixel: the scene depth behind it, along the view ray, down to the bed (vertical distance). Without depth: a fixed mid depth, no foam
    float waterDepth = depthScale * 0.7;
    bool hasDepth = false;
    if (pc.debugView != 0 && frame.depthParams.w > 0.5)
    {
        float sceneZ = mkLoad2D(pc.debugView, int2(input.position.xy), 0).r;
        float3 dir = -v;
        float viewDepth = waterLinearDepth(frame.depthParams, sceneZ);
        float rayLength = viewDepth / max(dot(dir, frame.shadowForward.xyz), 1e-3);
        float bedY = frame.cameraPos.y + dir.y * rayLength;
        waterDepth = (viewDepth > 0.0 && rayLength < 1e5) ? clamp(p.y - bedY, 0.0, 1000.0) : 1000.0; // sky behind (z = 0, infinite far plane): deep
        hasDepth = true;
    }
    float absorb = 1.0 - exp(-waterDepth / depthScale);

    // Light: sky ambient plus the sun (with its shadow) on the wave normal
    float3 l = frame.sunDir.xyz;
    float shadow = sunShadow(frame, p, float3(0.0, 1.0, 0.0));
    float ndl = saturate(dot(n, l));
    float3 light = ambientAt(frame, p, n) + frame.sunColor.rgb * (ndl * shadow * 0.5);

    // Body: shallow color to deep color with depth; opacity grows the same way. A hairline of transparency where the water meets the bed hides the intersection
    float3 body = lerp(mat.baseColor.rgb, mat.outlineColor, absorb) * input.albedo * light;
    float alpha = lerp(mat.baseColor.a, 0.97, absorb);
    if (hasDepth)
        alpha *= saturate(waterDepth / 0.12);

    // Fresnel (Schlick, water f0 0.02) between the body and the reflection of the sky (or the probe); the reflection stays above the horizon
    float ndv = saturate(dot(n, v));
    float fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    float roughness = max(mat.roughness, 0.05);
    float3 r = reflect(-v, n);
    r.y = abs(r.y);
    float3 sky = hasReflection(frame, input.probe) ? reflection(frame, r, roughness, input.probe) : lerp(frame.groundColor.rgb, frame.skyColor.rgb, saturate(r.y * 0.5 + 0.5));
    if (frame.water2.x != 0u && abs(p.y - frame.waterPlane.x) < 0.6) // planar reflection, bent by the waves (its v is mirrored)
    {
        float2 at = (input.position.xy - frame.waterView.xy) / frame.waterView.zw;
        at.y = 1.0 - at.y;
        float4 mirrored = mkSampleLevel2D(frame.water2.x - 1u, g_linearClamp, clamp(at + n.xz * 0.05, 0.002, 0.998), 0);
        sky = mirrored.rgb; // the pass draws the sky too
    }
    float3 refl = sky * (fres * reflStrength);

    // Sun glint: GGX (the roughness is floored so the highlight does not turn into a fire fly), times the sun's shadow
    float3 h = normalize(l + v);
    float a2 = pow(max(roughness, 0.12), 4.0);
    float ndh = saturate(dot(n, h));
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    float spec = a2 / (3.14159265 * d * d) * (0.02 + 0.98 * pow(1.0 - saturate(dot(h, v)), 5.0)) / (4.0 * max(ndv, 0.05)) * step(0.0, dot(n, l));
    float3 glint = frame.sunColor.rgb * (min(spec, 20.0) * shadow);

    // Shoreline foam: a band where the water is shallower than foamWidth, broken up by two moving noise layers and lapping in and out
    float foam = 0.0;
    if (hasDepth && foamWidth > 0.0 && foamStrength > 0.0)
    {
        float shore = 1.0 - saturate(waterDepth / foamWidth);
        float lap = 0.8 + 0.2 * sin(t * 1.3 + waterDepth * 6.0);
        float nz = 0.6 * valueNoise(float3(p.xz * 2.3 + float2(0.7, 0.4) * t * 0.15, t * 0.25)) + 0.4 * valueNoise(float3(p.xz * 6.1 - float2(0.3, 0.6) * t * 0.2, t * 0.4));
        foam = saturate((shore * lap - (1.0 - nz) * 0.55) * 3.0) * foamStrength;
    }
    foam = max(foam, saturate(crest * 0.9)); // a light line on a ripple's crest
    if (speed > 0.05) // foam streaks drawn out along the current
    {
        float2 first, second;
        float weight = waterCarried(p.xz, current.xz, t, first, second);
        float streak = lerp(waterStreak(second, current.xz / speed, t), waterStreak(first, current.xz / speed, t), weight);
        foam = max(foam, streak * saturate(speed / 1.5) * 0.5);
    }
    float3 foamColor = float3(0.92, 0.95, 0.95) * (light * 0.8 + 0.12); // a faint floor so the shoreline still reads on a night map

    // Premultiplied: the body is weighted by its opacity, the reflection, glint and foam are added on top
    float3 color = body * alpha + refl + glint + foamColor * foam;
    float outAlpha = saturate(max(alpha + fres * reflStrength * (1.0 - alpha) + (spec > 0.5 ? 0.3 : 0.0), foam));
    float fogAmount = fogTransmittance(frame, p);
    // Refraction: what is behind the surface comes from the scene copy, shifted by how much the waves bend the view ray compared with flat water
    // (flat water isn't shifted, so nothing slides at the edges). Without depth or a copy the blend does the see-through
    if (pc.highlight != 0 && hasDepth)
    {
        float3 bend = refract(-v, n, 0.75) - refract(-v, float3(0.0, 1.0, 0.0), 0.75);
        float2 shifted = input.position.xy + waterScreenOffset(frame, p, p + bend * min(waterDepth, 1.5));
        if (mkLoad2D(pc.debugView, int2(shifted), 0).r >= input.position.z) // something in front of the water there
            shifted = input.position.xy;
        return float4(color * fogAmount + waterSceneColor(frame, shifted) * (1.0 - outAlpha * fogAmount), 1.0);
    }
    return float4(color * fogAmount, outAlpha * fogAmount);
}

float4 PSMagic(VSOutput input) : SV_Target
{
    FrameConstants frame = loadFrame();
    Material mat = loadMaterial(frame, input.material);
    if (input.material != pc.surface)
        discard;
    if (mat.features & kMaterialWater)
        return waterShade(frame, mat, input);
    float4 base = mat.baseColor * sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
    float3 n = normalize(input.normal);
    float3 v = normalize(frame.cameraPos.xyz - input.worldPos);
    float ndv = abs(dot(n, v));
    float fres = pow(1.0 - ndv, 3.0);
    float t = frame.wind.w;
    float3 p = input.worldPos;
    float bands = 0.5 + 0.5 * sin(p.y * 5.0 - t * 2.2 + (p.x + p.z) * 1.3);
    bands = pow(bands, 3.0);
    float sparkle = valueNoise(p * 6.0 + float3(0.0, -t * 1.4, 0.0));
    sparkle = smoothstep(0.62, 0.95, sparkle);
    float see = 1.0 - base.a; // how see-through this material is
    float alpha = saturate(base.a + see * (0.05 + fres * 0.7 + bands * 0.15 + sparkle * 0.3));
    float3 albedo = input.albedo * base.rgb;
    float3 glow = mat.emissive * (0.12 + 0.55 * bands + 0.8 * sparkle + 1.4 * fres);
    if (mat.features & kMaterialGlow)
        glow *= glowScale(mat.glow, t);
    float3 color = albedo * (0.25 + 0.5 * ambientLight(frame, n)) * alpha + glow * (0.2 + 0.4 * see);
    float fogAmount = fogTransmittance(frame, p); // premultiplied: fog only dims what is added
    return float4(color * fogAmount, alpha * fogAmount);
}

// Outline (inverted hull): discard front faces, draw only inflated back faces in a solid color. Alpha mask/dissolve cut the same as the main pass
float4 PSOutline(VSOutput input) : SV_Target
{
    FrameConstants frame = loadFrame();
    if (frame.waterPlane.y > 0.0 && input.worldPos.y < frame.waterPlane.x - 0.03)
        discard;
    Material mat = loadMaterial(frame, input.material);
    float4 base = mat.baseColor * sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
    if (mat.alphaCutoff > 0.0 && base.a < mat.alphaCutoff)
        discard;
    if (belowBlend(mat, base.a, input.splat.a, kSolidAlpha)) // a solid hull would show through the see-through parts
        discard;
    float edge = dissolveEdge(mat, input);
    float3 color = mat.outlineColor;
    uint4 hull = loadHull(frame, input.material);
    float lit = (mat.features & kMaterialToon) ? asfloat(hull.z) : 0.0; // MToon's outlineLightingMix: times the color the surface has here
    float pixel = pixelSize(frame, mul(float4(input.worldPos, 1.0), frame.viewProj).w);
    float ink = saturate(outlineWidthAt(frame, mat, hull, input.uv, pixel) / (pixel * kThinnestOutline)); // the rest is the surface's color
    if (lit > 0.0 || ink < 1.0)
    {
        float3 albedo = input.albedo * base.rgb;
        float3 emissive = mat.emissive * sampleTexture(mat.textures.w, input.uv, float4(1, 1, 1, 1)).rgb;
        if (mat.features & kMaterialGlow)
            emissive *= glowScale(mat.glow, frame.wind.w);
        float3 surface = albedo;
        float3 n = normalize(input.normal), v = normalize(frame.cameraPos.xyz - input.worldPos);
        if (pc.debugView == 0u && !(mat.features & kMaterialUnlit)) // 1: the Unlit lighting model (Renderer.cpp outlinePush)
        {
            float shadow = lerp(1.0, sunShadow(frame, input.worldPos, n), saturate(dot(n, frame.sunDir.xyz) * 4.0));
            float3 ambient = ambientAt(frame, input.worldPos, n);
            if (mat.features & kMaterialToon)
                surface = toonShade(frame, input, albedo, n, ambient, shadow) +
                          addLights(frame, input, albedo, n, v, float3(0.0, 0.0, 0.0), 1.0, shadow);
            else // about what the lighting models make of it
                surface = albedo * (ambient + frame.sunColor.rgb * (saturate(dot(n, frame.sunDir.xyz)) * shadow));
        }
        if (mat.features & kMaterialRim)
            surface += rimLight(mat, max(dot(n, v), 1e-4));
        color = lerp(surface + emissive, color * lerp(float3(1.0, 1.0, 1.0), surface + emissive, lit), ink);
    }
    return finishColor(frame, input, color + mat.dissolveColor * edge);
}

// Screen space reflections (Ssr.hlsl): the opaque surface's normal, roughness and metalness, drawn again after the scene. Same vertex shader and matrix as VSMain, so the
// depth is the scene's and the pixels that something nearer covers are discarded by comparing with it (pc.debugView: the scene depth texture)
float2 encodeOctahedral(float3 n)
{
    float2 e = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0)
        e = (1.0 - abs(e.yx)) * float2(e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0);
    return e;
}

float4 PSNormal(VSOutput input, bool isFront : SV_IsFrontFace) : SV_Target
{
    float sceneZ = mkLoad2D(pc.debugView, int2(input.position.xy), 0).r;
    if (input.position.z < sceneZ * 0.995)
        discard;
    FrameConstants frame = loadFrame();
    Material mat = loadMaterial(frame, input.material);
    if (!isFront && !(mat.features & kMaterialDoubleSided))
        discard;
    float3 n = normalize(input.normal);
    float roughness, metallic;
    if (mat.features & kMaterialTerrain)
    {
        TerrainSurface ts = terrainSurface(frame, mat, input);
        n = ts.normal;
        roughness = clamp(ts.roughness, 0.04, 1.0);
        metallic = 0.0;
    }
    else
    {
        float4 base = mat.baseColor * sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
        if (mat.alphaCutoff > 0.0 && base.a < mat.alphaCutoff)
            discard;
        if (belowBlend(mat, base.a, input.splat.a, kSolidAlpha))
            discard;
        if (!isFront)
            n = -n;
        if (mat.textures.y != kNoTexture)
        {
            float2 xy = (sampleTexture(mat.textures.y, input.uv, float4(0.5, 0.5, 1, 1)).xy * 2.0 - 1.0) * mat.normalScale;
            float3 mapNormal = float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
            n = perturbNormal(n, input.worldPos, input.uv, mapNormal);
        }
        float4 mr = sampleTexture(mat.textures.z, input.uv, float4(1, 1, 1, 1));
        roughness = clamp(mat.roughness * mr.g, 0.04, 1.0);
        metallic = saturate(mat.metallic * mr.b);
        if (mat.features & kMaterialToon) // no reflections on it
            roughness = 1.0, metallic = 0.0;
    }
    // Screen space GI draws the meshes twice more (pc.highlight): the diffuse albedo, and the ambient the main pass lit them with (square root encoded, Ssgi.hlsl)
    if (pc.highlight == 1u)
    {
        float3 albedo = input.albedo * mat.baseColor.rgb;
        if (mat.features & kMaterialTerrain)
            albedo *= terrainSurface(frame, mat, input).albedo;
        else if (mat.features & kMaterialUnlit) // no light changes it
            return float4(0.0, 0.0, 0.0, 1.0);
        else
            albedo *= sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1)).rgb;
        return float4(sqrt(saturate(albedo * (1.0 - metallic))), 1.0);
    }
    if (pc.highlight == 2u)
        return float4(sqrt(saturate(ambientAt(frame, input.worldPos, n) / 4.0)), 1.0);
    return float4(encodeOctahedral(n) * 0.5 + 0.5, roughness, 0.5 + metallic * 0.5);
}

// Probe GI: what a probe sees (ProbeGi.hlsl CSCapture stores it, CSRelight lights it). Drawn once per output (pc.highlight) into an atlas of the probes' faces:
// 0 = normal (octahedral), blue = 1 on the back of a one-sided surface; 1 = albedo (square root); 2 = own light
float4 PSGiSurface(VSOutput input, bool isFront : SV_IsFrontFace) : SV_Target
{
    FrameConstants frame = loadFrame();
    Material mat = loadMaterial(frame, input.material);
    bool back = !isFront && !(mat.features & kMaterialDoubleSided);
    float3 n = normalize(input.normal);
    float3 albedo = input.albedo * mat.baseColor.rgb;
    if (mat.features & kMaterialTerrain)
    {
        TerrainSurface ts = terrainSurface(frame, mat, input);
        n = ts.normal;
        albedo *= ts.albedo;
    }
    else
    {
        float4 base = sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
        if (mat.alphaCutoff > 0.0 && mat.baseColor.a * base.a < mat.alphaCutoff)
            discard;
        if (belowBlend(mat, mat.baseColor.a * base.a, input.splat.a, kSolidAlpha))
            discard;
        albedo *= base.rgb;
    }
    if (pc.highlight == 0u)
        return float4(encodeOctahedral(isFront ? n : -n) * 0.5 + 0.5, back ? 1.0 : 0.0, 1.0);
    bool unlit = !(mat.features & kMaterialTerrain) && (mat.features & kMaterialUnlit);
    if (pc.highlight == 1u)
        return float4(back || unlit ? float3(0.0, 0.0, 0.0) : sqrt(saturate(albedo)), 1.0);
    if (back)
        return 0.0;
    float3 emissive = 0.0;
    if (!(mat.features & kMaterialTerrain))
    {
        emissive = mat.emissive * sampleTexture(mat.textures.w, input.uv, float4(1, 1, 1, 1)).rgb;
        if (mat.features & kMaterialGlow)
            emissive *= glowScale(mat.glow, frame.wind.w);
    }
    emissive *= 1.0 + 3.0 * float((input.flags >> 10) & 63u) / 63.0;       // instanceGlow
    emissive += albedo * (float((input.flags >> 3) & 31u) * 0.25);         // instanceEmissive
    return float4(min(unlit ? emissive + albedo : emissive, 60.0), 1.0);
}

// Shadow pass (depth only): alpha mask and dissolve punch holes the same as the main pass
void PSShadow(VSOutput input)
{
    FrameConstants frame = loadFrame();
    Material mat = loadMaterial(frame, input.material);
    float4 base = mat.baseColor * sampleTexture(mat.textures.x, input.uv, float4(1, 1, 1, 1));
    if (mat.alphaCutoff > 0.0 && base.a < mat.alphaCutoff)
        discard;
    if (belowBlend(mat, base.a, input.splat.a, kBlendShadowAlpha))
        discard;
    dissolveEdge(mat, input);
}

// Skybox: one fullscreen triangle (no vertex buffer). Drawn before 3D without depth; 3D covers it. Doesn't get fog
// Without a sky HDRI it's the procedural sky, or a gradient of the scene's fog and sky colors
struct SkyOutput
{
    float4 position : SV_Position;
    float2 clip : CLIP;
};

SkyOutput VSSky(uint id : SV_VertexID)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    SkyOutput o;
    o.clip = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    o.position = float4(o.clip, 0.0, 1.0);
    return o;
}

float4 PSSky(SkyOutput input) : SV_Target
{
    FrameConstants frame = loadFrame();
    float4 world = mul(float4(input.clip, 1.0, 1.0), frame.invViewProj); // near plane (reversed-Z)
    float3 d = normalize(world.xyz / world.w - frame.cameraPos.xyz);
    float3 color;
    if (frame.env.w == 2)
        color = skyRadiance(frame, d) + skySunDisk(frame, d);
    else if (frame.env.w != 0)
        color = mkSampleCubeLevel(frame.env.x, g_linearClamp, envDirection(frame, d), 0).rgb * frame.envParams.x;
    else // no HDRI: fog color at the horizon (where fogged 3D meets it) up to the sky color overhead
        color = lerp(frame.fogColor.rgb, frame.skyColor.rgb, sqrt(saturate(d.y)));
    return float4(lerp(color, frame.screenTint.rgb, frame.screenTint.a), 1.0);
}
