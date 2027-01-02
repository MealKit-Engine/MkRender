#include "mkrender/Renderer.h"
#include "VirtualShadows.h"
#include "mkrender/Sky.h"

#include "mkrender/DrawList.h"
#include "mkrender/LightCluster.h"
#include "mkrhi/BcDecode.h"
#include "mkrhi/Log.h"

#include <algorithm>
#include <bit>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#if MKRENDER_DEBUG_VIEWS
#include "g_ForwardDebugPS.h"
#endif
#include "g_LightCullCS.h"
#ifndef MKRHI_BACKEND_WEBGPU
#include "g_ForwardCulledVS.h"
#include "g_GpuCullCS.h"
#include "g_DepthPyramidCS.h"
#include "g_OutlineCulledVS.h"
#endif
#include "g_ForwardBlendPbrPS.h"
#include "g_ForwardBlendToonPS.h"
#include "g_ForwardBlendUnlitPS.h"
#include "g_ForwardMagicPS.h"
#include "g_ForwardMToonPbrPS.h"
#include "g_ForwardMToonToonPS.h"
#include "g_ForwardPbrPS.h"
#include "g_ForwardPlainGiPbrPS.h"
#include "g_ForwardPlainGiToonPS.h"
#include "g_ForwardPlainPbrPS.h"
#include "g_ForwardPlainToonPS.h"
#include "g_ForwardToonPS.h"
#include "g_ForwardUnlitPS.h"
#include "g_ForwardVS.h"
#include "g_ContactShadowsPS.h"
#include "g_ContactShadowsHalfPS.h"
#include "g_ContactShadowsVS.h"
#include "g_EdgeOutlinePS.h"
#include "g_EdgeOutlineVS.h"
#include "g_OutlinePS.h"
#include "g_OutlineVS.h"
#include "g_ForwardSkinVS.h"
#include "g_OutlineSkinVS.h"
#include "g_ShadowPS.h"
#include "g_VelocityObjPS.h"
#include "g_VelocitySkinVS.h"
#include "g_NormalPS.h"
#include "g_SsrVS.h"
#include "g_SsrMarchPS.h"
#include "g_SsrCompositePS.h"
#include "g_SsgiVS.h"
#include "g_SsgiDepthPS.h"
#include "g_SsgiTracePS.h"
#include "g_SsgiGatherPS.h"
#include "g_SsgiTemporalPS.h"
#include "g_SsgiFilterPS.h"
#include "g_SsgiCompositePS.h"
#include "g_VelocityVS.h"
#include "g_ShadowSkinVS.h"
#include "g_ShadowVS.h"
#include "g_SkyPS.h"
#include "g_SkyVS.h"
#include "g_ParticlePS.h"
#include "g_ParticleVS.h"
#include "g_ParticleLookPS.h"
#include "g_ParticleLookVS.h"
#include "g_ParticleGpuVS.h"
#include "g_GpuParticlesCS.h"
#ifndef MKRHI_BACKEND_WEBGPU
#include "g_GpuParticlesGraphCS.h"
#endif
#include "g_DecalPS.h"
#include "g_DecalVS.h"
#include "g_SpritePS.h"
#include "g_SpriteVS.h"
#include "g_BloomDownPS.h"
#include "g_BloomUpPS.h"
#include "g_PostVS.h"
#include "g_SsaoAoPS.h"
#include "g_SsaoBlurPS.h"
#ifndef MKRHI_BACKEND_WEBGPU
#include "g_AutoExposureCS.h"
#endif
#include "g_DofCocPS.h"
#include "g_FogApplyPS.h"
#include "g_GiCaptureCS.h"
#include "g_GiRelightCS.h"
#include "g_GiSurfacePS.h"
#include "g_FogCS.h"
#include "g_FogVS.h"
#include "g_MotionBlurPS.h"
#include "g_MotionBlurVS.h"
#include "g_DofGatherPS.h"
#include "g_DofVS.h"
#include "g_TaaResolvePS.h"
#include "g_TaaUpscalePS.h"
#include "g_TaaVS.h"
#include "g_TaaVelocityPS.h"
#include "g_SsaoGtaoPS.h"
#include "g_SsaoCompositePS.h"
#include "g_SsaoVS.h"
#include "g_ShaftCompositePS.h"
#include "g_ShaftMarchPS.h"
#include "g_ShaftVS.h"
#include "g_UberPS.h"
#include "g_UiPS.h"
#include "g_DisplayPS.h"
#include "g_DisplayVS.h"
#include "g_UiBlurVS.h"
#include "g_UiHalfPS.h"
#include "g_UiBlurPS.h"
#include "g_UiVS.h"

namespace mkrender {
namespace {

// Same layout as FrameConstants in shaders/Forward.hlsl (written to the upload ring and read by the shader with Load)
struct FrameConstants {
    f32 viewProj[16];
    f32 cameraPos[4];
    f32 sunDir[4];
    f32 sunColor[4];
    f32 skyColor[4];
    f32 groundColor[4];
    f32 fogColor[4];
    f32 screenTint[4];
    u32 materials[4]; // material table ring offset, count, 0, 0
    f32 wind[4];      // horizontal direction x, z, strength, view time
    u32 style[4];     // toon ramp texture (bindless), hatch spacing (float bits), hatch strength, hatch threshold (0 strength = off)
    f32 invViewProj[16]; // skybox: screen → world direction
    u32 env[4];          // sky cube, reflection cube (g_cubes index), reflection mip count, present (1 sky HDRI, 2 procedural sky)
    f32 envParams[4];    // intensity, cos(rotation), sin(rotation), 0
    f32 sh[9][4];        // ambient SH (rgb, 0)
    u32 probes[4];       // blend table ring offset + 1 (0 = one probe per instance, picked on the CPU: drawInstances), reflection probe count,
                         // texture gradient scale (float bits, 0 = 1: finer mips while upscaling), blend distance (float bits)
    u32 lights[4];       // point light table ring offset, count, local shadow table ring offset, local shadow atlas texture (bindless, 0 = none) (light table: 64 bytes per light: position xyz, range, color rgb, cookie texture, direction xyz, cone, shadow slot, 3 spare; shadow table: 96 bytes per tile)
    f32 shadowViewProj[2][16]; // cascades 0 and 1: world → shadow clip (row-major); 2 and 3 are at the end (shadowViewProjFar)
    f32 shadowForward[4]; // camera forward direction xyz (cascade selection: forward distance), 0
    f32 shadowSplits[4];  // cascade 0 end distance, last cascade end distance, world size of cascade 0/1 texels (normal offset)
    u32 shadow[4];        // shadow map texture (bindless), cascade count (0 = no shadows), size of one cascade, tan of the sun's angular radius (float bits, 0 = plain filter)
    f32 depthParams[4];   // scene depth → view depth (soft particles, linearDepthParams): perspective: x = a, y = b, w = 1 (b / (z - a)); orthographic: z = 1 / scale, w = 0 (-z / scale)
    f32 heightFog[4];     // density at the base height (0 = off), base height (world y), falloff (1/m), max opacity
    u32 cluster[4];       // Forward+: cluster list buffer (g_buffers index + 1, 0 = off), tiles x, tiles y, slices
    f32 clusterView[4];   // Forward+: scene viewport origin x, y (target pixels), near depth, far depth
    u32 cluster2[4];      // Forward+: tile size in pixels, lights kept per cluster, 0, 0
    f32 giOrigin[4];      // probe GI: where probe cell 0 starts xyz, intensity
    f32 giSpacing[4];     // distance between the probes of level 0 xyz, number of the current grid
    u32 giGrid[4];        // probe buffer (g_buffers index + 1, 0 = off), levels, ring offset of the level table, 1 = follows the camera
    f32 shadowOrigin[4];  // the camera the sun shadow cascades were planned for (cascade selection: forward distance from here), 0. The probe faces use the main view's
    u32 water[4];         // water ripple table ring offset, count, water area table ring offset, count
    f32 waterView[4];     // the view's viewport in scene target pixels x, y, width, height (water refraction)
    u32 water2[4];        // planar reflection texture (bindless index + 1, 0 = none), physically based shading (setPhysicalShading), 0, 0
    f32 waterPlane[4];    // planar reflection: mirror height, 1 in the mirrored pass (pixels below the height are dropped), 0, 0
    // Appended so that the offsets above stay
    f32 shadowViewProjFar[2][16]; // cascades 2 and 3
    f32 shadowFar[4];             // cascade 1 and 2 end distances (3 and 4 cascades), world size of a cascade 2/3 texel
    f32 shadowFilter[4];          // cascade blend fraction, smooth filter (1), 0, 0
    f32 sky[4];                   // procedural sky: haze, cos(sun disk radius) (2 = no disk), disk brightness, intensity
};
static_assert(sizeof(FrameConstants) == 1056 && offsetof(FrameConstants, sky) == 1040 && offsetof(FrameConstants, shadowViewProjFar) == 880 && offsetof(FrameConstants, shadowFar) == 1008);
static_assert(offsetof(FrameConstants, lights) == 480 && offsetof(FrameConstants, depthParams) == 672); // GpuParticles.hlsl reads them by offset

// shaders/GpuCull.hlsl: push constants, a mesh's record and the frustum
struct GpuCullPush {
    u32 ring, mesh, view, outBuffer, pass, history, pyramid;
};
constexpr u32 kGpuCullSecondRound = 256, kGpuCullOcclusion = 512, kMaxPyramidLevels = 15;
struct GpuCullRecord {
    f32 bounds[4];
    f32 margin;
    u32 count, instances, picks;
    u32 args, flags, blocks, outInstances;
    u32 outPicks, indexCount, inside, history;
    f32 boxCenter[3];
    u32 firstFlags;
    f32 boxExtent[3];
    f32 hiddenMargin; // meters around the box for the occlusion test: margin, wind and outlines
};
static_assert(sizeof(GpuCullRecord) == 96);
struct GpuCullView {
    u32 count, levels, width, height;
    f32 planes[6][4];
    f32 viewProj[4][4];
    f32 viewport[4];
    u32 levelOffsets[kMaxPyramidLevels + 1];
};
static_assert(sizeof(GpuCullView) == 256);
constexpr u32 kGpuCullArgsBytes = 5 * sizeof(u32);

// Push constants of shaders/LightCull.hlsl (CullPush)
struct CullPush {
    u32 ring, frameOffset, lightOffset, lightCount, outBuffer, tilesX, tilesY, slices, tilePx, maxPerCluster, width, height;
    f32 zNear, zFar;
    u32 pad0, pad1;
};
static_assert(sizeof(CullPush) == 64);

// Depth buffer value → view depth in meters, from viewProj alone (row vectors: clip.z = p·col2 + m32, clip.w = p·col3 + m33).
// Perspective: col2.xyz = (P22/P23)·col3.xyz, so z = a + b / w with a = col2·col3 / |col3|², b = m32 − a·m33, and w / |col3| is the
// view depth. Orthographic (col3.xyz = 0): z changes by |col2| per meter, reversed-Z (farther = smaller), so −z / |col2| up to a constant
void linearDepthParams(const f32 m[4][4], f32 out[4]) {
    const f32 c2[3] = {m[0][2], m[1][2], m[2][2]}, c3[3] = {m[0][3], m[1][3], m[2][3]};
    const f32 c3c3 = c3[0] * c3[0] + c3[1] * c3[1] + c3[2] * c3[2];
    const f32 c2c2 = c2[0] * c2[0] + c2[1] * c2[1] + c2[2] * c2[2];
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    if (c3c3 > 1e-12f) {
        const f32 a = (c2[0] * c3[0] + c2[1] * c3[1] + c2[2] * c3[2]) / c3c3;
        out[0] = a;
        out[1] = (m[3][2] - a * m[3][3]) / std::sqrt(c3c3);
        out[3] = 1.0f;
    } else if (c2c2 > 1e-12f) {
        out[2] = 1.0f / std::sqrt(c2c2);
    }
}

// 4×4 inverse (row-major, row vector convention kept). Identity for singular matrices
void invert(const f32 m[16], f32 out[16]) {
    f32 inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const f32 det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (std::abs(det) < 1e-30f) {
        for (int i = 0; i < 16; ++i) out[i] = (i % 5 == 0) ? 1.0f : 0.0f;
        return;
    }
    for (int i = 0; i < 16; ++i) out[i] = inv[i] / det;
}

// shaders/Forward.hlsl Material, Toon, loadHull and ToonExtras (384 bytes)
struct MaterialGpu {
    f32 baseColor[4];
    f32 emissive[3];
    f32 alphaCutoff;
    f32 metallic, roughness, normalScale;
    u32 features;    // kMaterial* bits
    u32 textures[4]; // baseColor, normal, metallicRoughness, emissive (bindless indices, kNoTexture = none)
    f32 outlineColor[3];
    f32 outlineWidth;
    f32 rimColor[3];
    f32 rimStrength;
    f32 dissolveColor[3];
    f32 dissolveEdge;
    f32 windStrength;
    f32 glowDepth, glowSpeed, glowFlicker; // kMaterialGlow
    f32 subsurfaceTint[3];                 // kMaterialSubsurface
    f32 subsurfaceWrap;
    f32 surfaceParams[kSurfaceParamFloats]; // setMaterialSurfaceParams
    u32 occlusionTexture;                  // physically based shading only
    f32 occlusionStrength, clearcoat, clearcoatRoughness;
    f32 shadeColor[3]; // kMaterialToon from here
    f32 shadingShift;
    f32 shadingToony, receiveShadow, giEqualization, shadingShiftTextureScale;
    u32 toonTextures[3];             // shade multiply, shading shift, ramp
    u32 outlineWidthMultiplyTexture; // kMaterialOutline from here
    u32 outlineWidthMode;
    f32 outlineLightingMix;
    u32 outlineSmoothNormals;
    u32 toonExtras; // kToon*: which of the values from here on are used
    f32 matcapColor[3];
    u32 matcapTexture;
    f32 parametricRimColor[3];
    f32 parametricRimFresnelPower;
    f32 parametricRimLift, rimLightingMix;
    u32 rimMultiplyTexture, faceShadowTexture;
    f32 hairHighlightColor[3];
    f32 hairHighlightPosition;
    f32 hairHighlightWidth, hairHighlightSoftness;
    u32 hairHighlightTexture, hairHighlightShiftTexture;
    f32 hairHighlightShiftTextureScale;
    f32 faceShadowCenter;
    u32 pad[2];
};
static_assert(sizeof(MaterialGpu) == 384);
constexpr u32 kToonMatcap = 1u, kToonRim = 2u, kToonHair = 4u, kToonFace = 8u; // Forward.hlsl
constexpr f32 kSolidAlpha = 0.98f, kBlendShadowAlpha = 0.5f; // Forward.hlsl
constexpr u32 kTerrainLayers8 = kMaterialUnlit; // Forward.hlsl: the bit means this on terrain, set by toGpu only

// Pixel shader variants (LightingModel order, mkrender_shader LIGHTING_MODEL=n in CMakeLists.txt)
const mkrhi::ShaderCode kLightingPS[kLightingModelCount] = {
    {g_ForwardPbrPS, sizeof(g_ForwardPbrPS)}, {g_ForwardToonPS, sizeof(g_ForwardToonPS)}, {g_ForwardUnlitPS, sizeof(g_ForwardUnlitPS)}};
const char* const kLightingDefines[kLightingModelCount] = {"LIGHTING_MODEL=0 -D MK_MTOON=0", "LIGHTING_MODEL=1 -D MK_MTOON=0", "LIGHTING_MODEL=2"};
// Three more variants of the lit ones. Code for a look costs every pixel time, also where it never runs (measured on integrated graphics), so the common
// case gets a shader without the rest. Plain: neither the frame (plainFrame) nor the mesh (GpuMesh::plain) needs more. PlainGi: the same plus
// probe GI, whose frames had nothing but the normal shader before; made when GI is first used (buildGi). MToon: the mesh has a
// kMaterialToon material (GpuMesh::toon). The Unlit model shades nothing, so it has neither
// When a pipeline is built (mkrhi::PipelineDesc::later). What nearly every game draws is there when init returns; the large shaders follow while it loads
enum Later : u32 { kLaterNormal = 1, kLaterLooks, kLaterPost, kLaterViews };
enum Look : u32 { kLookPlain, kLookMToon, kLookPlainGi, kLookCount };
constexpr u32 kLookModelCount = 2;
const mkrhi::ShaderCode kLookPS[kLookCount][kLookModelCount] = {
    {{g_ForwardPlainPbrPS, sizeof(g_ForwardPlainPbrPS)}, {g_ForwardPlainToonPS, sizeof(g_ForwardPlainToonPS)}},
    {{g_ForwardMToonPbrPS, sizeof(g_ForwardMToonPbrPS)}, {g_ForwardMToonToonPS, sizeof(g_ForwardMToonToonPS)}},
    {{g_ForwardPlainGiPbrPS, sizeof(g_ForwardPlainGiPbrPS)}, {g_ForwardPlainGiToonPS, sizeof(g_ForwardPlainGiToonPS)}}};

// Toon ramp texture width. Project images are resampled (down or up) to this width with nearest pixels: step edges don't blur
constexpr u32 kToonRampWidth = 256;

constexpr u32 kAllSurfaces = 0xFFFFFFFFu; // = Forward.hlsl
// A material flag the renderer sets itself (not in Mesh.h, which a host may replace): its surface shader moves vertices
constexpr u32 kMaterialSurfaceVertex = 128u;

struct ForwardPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 instanceOffset = 0;
    u32 debugView = 0;   // render::DebugView (Forward.hlsl PSMain)
    u32 lightOffset = 0; // ring offset of the per-instance picks (InstancePicks, 12 bytes) (read only when the frame has lights or probes)
    u32 paletteOffset = 0; // skinned meshes: ring offset of the palette (48 bytes per joint)
    u32 highlight = 0;   // material table index + 1 to tint (Forward.hlsl PSMain), 0 = none
    u32 surface = 0; // Forward.hlsl pc.surface (kAllSurfaces in debug views)
    f32 boxCenter[4] = {}; // mesh draws: quantization box (GpuVertex position = center + snorm * extent)
    f32 boxExtent[4] = {};
    void setOffsets(u32 at) { // skinned meshes: ring offset of the vertex offsets (~0u = none), in the two spare words (Forward.hlsl vertexOffset)
        if (at == ~0u) return;
        std::memcpy(&boxCenter[3], &at, sizeof(at));
        boxExtent[3] = 1.0f;
    }
};

// GPU vertex (24 bytes, 32 with SkinWeights): Vertex quantized at upload. The CPU Vertex (36 bytes) stays as is
// (asset caches, physics hull points), so only the GPU copy loses precision
struct GpuVertex {
    i16 position[4]; // snorm in the mesh box; w = x of the outline's normal (octahedral snorm: smoothNormals, else the vertex's own)
    i16 normal[2];   // octahedral snorm
    u32 color;
    u32 uv;
    u16 material;
    i16 outlineNormal; // y of the outline's normal
};
static_assert(sizeof(GpuVertex) == 24);
constexpr u32 kGpuSkinnedVertexStride = sizeof(GpuVertex) + sizeof(SkinWeights);

// Rounds half away from zero like std::lround, without the call: cloth and shape keys pack thousands of values every frame
i16 toSnorm16(f32 v) {
    const f32 scaled = std::clamp(v, -1.0f, 1.0f) * 32767.0f;
    return static_cast<i16>(static_cast<i32>(scaled + (scaled < 0.0f ? -0.5f : 0.5f)));
}

// Octahedral normal: project onto the octahedron, fold the lower half over (decoded in Forward.hlsl decodeOctahedral)
void packNormal(Vec3 n, i16& x, i16& y) {
    const f32 l1 = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
    n = l1 > 0.0f ? n * (1.0f / l1) : Vec3{0.0f, 1.0f, 0.0f};
    f32 ox = n.x, oy = n.y;
    if (n.z < 0.0f) {
        ox = (1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f);
        oy = (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f);
    }
    x = toSnorm16(ox);
    y = toSnorm16(oy);
}

GpuVertex quantize(const Vertex& v, Vec3 center, Vec3 invExtent) {
    GpuVertex g{};
    const Vec3 p = v.position - center;
    g.position[0] = toSnorm16(p.x * invExtent.x);
    g.position[1] = toSnorm16(p.y * invExtent.y);
    g.position[2] = toSnorm16(p.z * invExtent.z);
    packNormal(v.normal, g.normal[0], g.normal[1]);
    g.position[3] = g.normal[0];
    g.outlineNormal = g.normal[1];
    g.color = v.color;
    g.uv = v.uv;
    g.material = v.material;
    return g;
}

// Normals for the outline's hull (MaterialData::outlineSmoothNormals): at each point the faces around it, whichever vertices they use, by their angle there.
// Where they cancel out (two sheets back to back) or point away from the vertex's own normal, that one stays
std::vector<Vec3> smoothNormals(const MeshData& data) {
    struct PointHash {
        size_t operator()(const std::array<f32, 3>& p) const {
            size_t h = 0;
            for (const f32 v : p) h = h * 1000003u ^ std::hash<f32>{}(v); // 0 and -0 are equal and hash the same
            return h;
        }
    };
    std::unordered_map<std::array<f32, 3>, u32, PointHash> points;
    points.reserve(data.vertices.size());
    std::vector<u32> pointOf(data.vertices.size());
    for (size_t i = 0; i < data.vertices.size(); ++i) {
        const Vec3 p = data.vertices[i].position;
        pointOf[i] = points.try_emplace({p.x, p.y, p.z}, static_cast<u32>(points.size())).first->second;
    }
    std::vector<Vec3> sums(points.size());
    for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
        const u32 corner[3] = {data.indices[i], data.indices[i + 1], data.indices[i + 2]};
        const Vertex* v[3] = {&data.vertices[corner[0]], &data.vertices[corner[1]], &data.vertices[corner[2]]};
        Vec3 face = cross(v[1]->position - v[0]->position, v[2]->position - v[0]->position);
        const f32 area = length(face);
        if (!(area > 0.0f)) continue;
        face = face * (1.0f / area);
        if (dot(face, v[0]->normal + v[1]->normal + v[2]->normal) < 0.0f) face = face * -1.0f;
        for (u32 k = 0; k < 3; ++k) {
            const Vec3 a = v[(k + 1) % 3]->position - v[k]->position, b = v[(k + 2) % 3]->position - v[k]->position;
            sums[pointOf[corner[k]]] += face * std::atan2(length(cross(a, b)), dot(a, b));
        }
    }
    std::vector<Vec3> out(data.vertices.size());
    for (size_t i = 0; i < out.size(); ++i) {
        const Vec3 sum = sums[pointOf[i]], own = data.vertices[i].normal;
        const f32 size = length(sum);
        out[i] = size > 1e-3f && dot(sum, own) > 0.05f * size * length(own) ? sum * (1.0f / size) : own;
    }
    return out;
}

struct UiPush {
    f32 screenSize[2] = {};
    u32 ring = 0;
    u32 quadOffset = 0;
    u32 glyphAtlas[kUiMaxAtlasPages] = {};
    u32 imageAtlas[kUiMaxAtlasPages] = {};
    u32 firstQuad = 0; // where this draw starts in the list
    u32 layer = 0;     // what a blur draws, the highest bit: opaque
    f32 layerScale[2] = {}; // 0: blurs draw nothing
};
static_assert(sizeof(UiPush) == mkrhi::Device::kPushConstantBytes);

struct UiBlurPush { // shaders/UiBlur.hlsl BlurPush
    f32 area[4] = {};
    f32 scale[2] = {};
    f32 step[2] = {};
    u32 source = 0;
    f32 sigma = 0.0f;
    f32 pad[2] = {};
};
static_assert(sizeof(UiBlurPush) == 48);

// shaders/Post.hlsl PostPush (48 bytes)
struct PostPush {
    u32 ring = 0;
    u32 constOffset = 0;
    u32 source = 0;
    u32 first = 0;
    f32 rect[4] = {};
    f32 texel[2] = {};
    f32 scale[2] = {};
};

// shaders/Ssao.hlsl SsaoPush (push constants, 64 bytes)
struct SsaoPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 source = 0;
    f32 viewport[4] = {};
    f32 params[4] = {}; // world radius, strength, bias, taps
    f32 aoSize[2] = {};
    f32 blurDir[2] = {};
};
static_assert(sizeof(SsaoPush) == 64);

// shaders/Shafts.hlsl ShaftPush (push constants, 64 bytes)
struct ShaftPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 source = 0;
    f32 viewport[4] = {};
    f32 params[4] = {}; // sun screen position x, y (0..1 across the viewport), intensity, length
    f32 targetSize[2] = {};
    f32 fade[2] = {};
};
static_assert(sizeof(ShaftPush) == 64);

// shaders/Outline.hlsl OutlinePush (push constants, 64 bytes)
struct OutlinePush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 pad = 0;
    f32 viewport[4] = {};
    f32 color[4] = {};  // linear ink rgb, opacity
    f32 params[4] = {}; // width in pixels, threshold
};
static_assert(sizeof(OutlinePush) == 64);

// shaders/ContactShadows.hlsl ContactPush (push constants, 48 bytes)
struct ContactPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 steps = 16;
    f32 viewport[4] = {};
    f32 params[4] = {}; // ray length, strength, thickness
};
static_assert(sizeof(ContactPush) == 48);

// shaders/AutoExposure.hlsl AutoExposurePush
struct AutoExposurePush {
    u32 source = 0, outBuffer = 0, offset = 0, reset = 0;
    f32 region[4] = {};
    f32 minEv = 0.0f, maxEv = 0.0f, blendBright = 0.0f, blendDark = 0.0f, low = 0.0f, high = 0.0f, pad = 0.0f;
};
static_assert(sizeof(AutoExposurePush) <= mkrhi::Device::kPushConstantBytes);
constexpr u32 kPostAutoExposure = 32u;     // Post.hlsl
constexpr u32 kAutoExposureBytes = 16;     // per view in autoExposureBuffer

// shaders/Taa.hlsl TaaPush (push constants, 64 bytes)
struct TaaPush {
    u32 ring = 0;
    u32 constOffset = 0;
    u32 depthTexture = 0;
    u32 current = 0;
    f32 viewport[4] = {};
    u32 textures[4] = {}; // history, velocity, frame constants offset, 0
    f32 params[4] = {};   // feedback, history valid, target width, height
};
static_assert(sizeof(TaaPush) == 64);

// shaders/Dof.hlsl DofPush (push constants, 64 bytes)
struct DofPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 current = 0;
    f32 viewport[4] = {};
    u32 textures[4] = {}; // circle of confusion target, 0, 0, 0
    f32 params[4] = {};   // focus distance, max blur px, sharp zone, 0
};
static_assert(sizeof(DofPush) == 64);

// shaders/Fog.hlsl FogPush (push constants, 64 bytes). The volume is a fixed 160 x 90 columns x 32 slices packed into one 1280 x 360 atlas
struct FogPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 atlas = 0;
    u32 depthTexture = 0;
    f32 viewport[4] = {};
    f32 params[4] = {};  // density, anisotropy, max distance, height falloff
    f32 params2[4] = {}; // ambient amount, base height, intensity, 0
};
static_assert(sizeof(FogPush) == 64);
// shaders/GpuParticles.hlsl GpuPush
struct GpuPush {
    u32 ring = 0, frameOffset = 0, emitter = 0, state = 0;
    u32 depthTexture = 0, graph = 0, pad[2] = {};
    f32 viewport[4] = {};
};
constexpr u32 kGpuParticleBytes = 48, kGpuGraphBytes = 32; // GpuParticles.hlsli kGpuState, kGpuGraphState
constexpr u32 kFogAtlasWidth = 160 * 8, kFogAtlasHeight = 90 * 4;

// Probe GI (shaders/ProbeGi.hlsl, Forward.hlsl kGi*): 1 to 4 levels of 8 x 6 x 8 ambient cubes. Per probe 6 float4 of light and 6 x 8 x 8 distance tiles (mean, mean
// square), and in a buffer only compute reads, what it sees: 12 bytes for each texel of its six 16 x 16 faces
constexpr u32 kGiDimX = 8, kGiDimY = 6, kGiDimZ = 8, kGiFaceSize = 16, kGiMaxLevels = 4;
constexpr u32 kGiProbes = kGiDimX * kGiDimY * kGiDimZ; // per level
constexpr u64 kGiProbeBytes = 96 + 6 * 8 * 8 * 8, kGiSurfaceBytes = 6 * kGiFaceSize * kGiFaceSize * 12;
constexpr u32 kGiRelightPerFrame = 128;       // probes lit again in one frame: a level in 4 frames
constexpr u64 kGiUploadBytes = 1u << 20;     // of the frame's upload ring, for what the probes draw
constexpr u32 kGiShadowInterval = 4;         // frames between two draws of the probes' sun shadow map
// shaders/Ssr.hlsl SsrPush (push constants, 64 bytes)
struct SsrPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 depthTexture = 0;
    u32 current = 0;
    u32 normalTexture = 0;
    u32 hitTexture = 0;
    u32 pad[2] = {};
    f32 viewport[4] = {};
    f32 params[4] = {}; // intensity, maximum distance, steps, roughest reflecting surface
};
static_assert(sizeof(SsrPush) == 64);
// shaders/Ssgi.hlsl GiPush (push constants, 64 bytes)
struct SsgiPush {
    u32 ring = 0;
    u32 frameOffset = 0;
    u32 extra = 0; // ring offset of SsgiConstants
    u32 textures[5] = {};
    f32 viewport[4] = {};
    f32 params[4] = {};
};
static_assert(sizeof(SsgiPush) == 64);
struct SsgiConstants {
    f32 prevViewProj[16];
    u32 hits[4];
};
constexpr u32 kSsgiMaxRays = 4;
constexpr u32 kSsgiSteps = 20;
constexpr u32 kMaxNormalDraws = 1024; // opaque meshes per frame that the SSR normal pass draws again
constexpr u32 kMaxVelocityDraws = 256; // meshes with moving instances per frame that the velocity pass draws
constexpr u32 kGiMaxPerFrame = 16; // probes drawn again in one frame
// The six face cameras (+X -X +Y -Y +Z -Z): forward and up, the same basis as ProbeGi.hlsl kForward / kUp
static const Vec3 kGiForward[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
static const Vec3 kGiUp[6] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};

// shaders/MotionBlur.hlsl MbPush (push constants, 64 bytes)
struct MbPush {
    u32 ring = 0;
    u32 pad0 = 0;
    u32 current = 0;
    u32 velocity = 0;
    f32 viewport[4] = {};
    f32 params[4] = {}; // shutter fraction, max length px
    f32 pad1[4] = {};
};
static_assert(sizeof(MbPush) == 64);

// A unit vector as two 16-bit snorm values (octahedral), Forward.hlsl unpackLightAxis
u32 packLightAxis(Vec3 v) {
    const f32 sum = std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    f32 x = v.x / sum, y = v.y / sum;
    if (v.z < 0.0f) {
        const f32 ox = x;
        x = (1.0f - std::abs(y)) * (ox >= 0.0f ? 1.0f : -1.0f);
        y = (1.0f - std::abs(ox)) * (y >= 0.0f ? 1.0f : -1.0f);
    }
    const auto snorm = [](f32 a) { return static_cast<u32>(static_cast<u16>(static_cast<i32>(std::lround(std::clamp(a, -1.0f, 1.0f) * 32767.0f)))); };
    return snorm(x) | snorm(y) << 16;
}

// Halton sequence (radical inverse in the given base), the sub-pixel jitter of the TAA
static f32 halton(u32 index, u32 base) {
    f32 result = 0.0f, f = 1.0f;
    while (index > 0) {
        f /= static_cast<f32>(base);
        result += f * static_cast<f32>(index % base);
        index /= base;
    }
    return result;
}

// shaders/Post.hlsl PostConstants (upload ring, 112 bytes)
struct PostConstants {
    f32 exposure[4]; // exposure scale, bloom strength, vignette strength, vignette softness
    f32 effects[4];  // grain, chromatic aberration, time, sharpening
    u32 textures[4]; // top of the bloom chain, LUT, flags, 0 (none = kNoTexture)
    f32 bloom[4];    // bloom color, threshold
    f32 region[4];   // scene region uv
    f32 sceneSize[4];
    f32 display[4]; // HDR output: the brightest highlight (1 = paper white; 0 = ordinary output)
};
static_assert(sizeof(PostConstants) == 112);
// shaders/Display.hlsl
struct DisplayPush {
    u32 source, mode;
    f32 texel[2], paperWhite, peak, seed, pad;
};
static_assert(sizeof(DisplayPush) == 32);
u16 toHalf(f32 v) { // 0 < v < 65504, normal values only
    int exponent = 0;
    const f32 fraction = std::frexp(v, &exponent); // 0.5..1
    return static_cast<u16>(std::clamp(exponent + 14, 1, 30) << 10 | static_cast<int>((fraction * 2.0f - 1.0f) * 1024.0f));
}
f32 srgbEncode(f32 v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }
constexpr u32 kPostToneMap = 1u, kPostFxaa = 2u, kPostDither = 4u, kPostSharpen = 8u, kPostPunchy = 16u, kPostEdgeUpscale = 64u, kPostNeutral = 128u; // Post.hlsl kPost*
constexpr u32 kLutWidth = kLutSize * kLutSize; // 32³ as a horizontal strip 1024 × 32 (32 cells per blue slice)

// Color blindness correction (Fidaner-style daltonize): simulates the colors that person sees from linear RGB with Machado 2009 (severity 1.0),
// and moves the differences they can't see into channels they can. Input and output are 0..1 sRGB values (LUT cells)
void daltonize(ColorBlindMode mode, f32 c[3]) {
    static const f32 kSimulate[3][9] = {
        {0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f, -0.003882f, -0.048116f, 1.051998f},  // protanopia (red)
        {0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f, -0.011820f, 0.042940f, 0.968881f},   // deuteranopia (green)
        {1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f, 0.004733f, 0.691367f, 0.303900f}}; // tritanopia (blue)
    if (mode == ColorBlindMode::Off) return;
    const f32* s = kSimulate[static_cast<u32>(mode) - 1];
    f32 lin[3];
    for (u32 i = 0; i < 3; ++i) lin[i] = c[i] <= 0.04045f ? c[i] / 12.92f : std::pow((c[i] + 0.055f) / 1.055f, 2.4f);
    f32 err[3];
    for (u32 i = 0; i < 3; ++i) err[i] = lin[i] - (s[i * 3] * lin[0] + s[i * 3 + 1] * lin[1] + s[i * 3 + 2] * lin[2]);
    const f32 out[3] = {lin[0], lin[1] + 0.7f * err[0] + err[1], lin[2] + 0.7f * err[0] + err[2]};
    for (u32 i = 0; i < 3; ++i) {
        const f32 v = std::clamp(out[i], 0.0f, 1.0f);
        c[i] = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }
}

constexpr u32 kRingAlignment = 16;

struct GpuMesh {
    mkrhi::Buffer vertexBuffer;
    mkrhi::Buffer indexBuffer;
    u32 indexCount = 0;
    BoundingSphere bounds;
    bool outline = false; // at least one outline material: drawn once more with the outline pass
    bool skinned = false; // 32-byte vertices (GpuVertex + SkinWeights), drawn with the skin pipeline
    u32 joints = 0;       // palette slots its vertices name (skinned)
    bool water = false;   // a kMaterialWater material: drawn with the scene depth readable (Forward.hlsl waterShade)
    bool blend = false;   // a kMaterialBlend material: a see-through part (blends), drawn after everything solid, back to front
    bool solid = true;    // something for the solid pass: another material, or a lit blend one that is opaque in places
    bool shadow = true;   // something for the shadow maps
    struct Range {
        u16 material = 0;
        u32 first = 0, count = 0; // indices
    };
    std::vector<Range> ranges; // triangles of each material that blended when the mesh was made, at the end of the index buffer
    std::vector<Range> blends; // what the see-through part draws, in material order (the order of the layers on a face is the file's)
    bool doubleSided = false; // a kMaterialDoubleSided material: drawn with the no-cull pipeline (the pixel shader drops back faces of the other materials)
    bool toon = false; // a kMaterialToon material: drawn with the pipelines that have that look (kLookMToon)
    bool plain = true; // no material that the kLookPlain shader leaves out (Forward.hlsl kPlain)
    bool alphaClip = false; // an alpha mask or dissolve material (discard turns off early depth: DrawList draws it last)
    std::vector<u16> materials; // material indices its vertices use (updateMaterial recomputes outline/alphaClip)
    Vec3 boxCenter, boxExtent; // GpuVertex position quantization box (ForwardPush)
    u32 stride() const { return skinned ? kGpuSkinnedVertexStride : sizeof(GpuVertex); }
    void setBox(ForwardPush& push) const {
        push.boxCenter[0] = boxCenter.x, push.boxCenter[1] = boxCenter.y, push.boxCenter[2] = boxCenter.z;
        push.boxExtent[0] = boxExtent.x, push.boxExtent[1] = boxExtent.y, push.boxExtent[2] = boxExtent.z;
    }
};

// The first GpuMesh::joints of it are a mesh's bind pose
const std::vector<BoneMatrix>& identityPalette() {
    static const std::vector<BoneMatrix> identity(kMaxSkinJoints, BoneMatrix{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
    return identity;
}

// Skin pipeline: the same desc with the vertex shader (SKINNED=1) and two joint attributes, 32-byte vertex stride
mkrhi::PipelineDesc skinnedDesc(mkrhi::PipelineDesc d, mkrhi::ShaderCode vs) {
    d.vs = vs;
    d.vertexAttributes.push_back({"JOINTS", mkrhi::VertexFormat::Uint8x4, sizeof(GpuVertex)});
    d.vertexAttributes.push_back({"WEIGHTS", mkrhi::VertexFormat::Unorm8x4, sizeof(GpuVertex) + 4});
    d.vertexStride = kGpuSkinnedVertexStride;
    return d;
}

} // namespace

struct SurfaceShader {
    std::vector<u8> code[kLightingModelCount]; // the pipeline descs point here
    mkrhi::PipelineDesc desc[2][2][kLightingModelCount]; // [skinned][two sided][lighting]
    mkrhi::Pipeline pipeline[2][2][kLightingModelCount];
    // With surfOffset: the other passes need its vertex shader too ([skinned]; normal = the SSR pass, static meshes only)
    bool vertex = false;
    f32 maxOffset = 0.0f;
    std::vector<u8> vsCode[3][2]; // main, outline, velocity
    mkrhi::PipelineDesc outlineDesc[2], shadowDesc[2], velocityDesc[2], normalDesc;
    mkrhi::Pipeline outline[2], shadow[2], velocity[2], normal;
};

struct Renderer::Impl {
    mkrhi::Device device;
    std::vector<std::unique_ptr<SurfaceShader>> surfaces; // id - 1
    CullScratch shadowCull; // drawShadows' per-cascade culling buffers (reused between frames)
    mkrhi::Pipeline forward[kLightingModelCount]; // one per lighting model (init builds all: switching doesn't hitch)
    mkrhi::Pipeline forwardLook[kLookCount][2][2][kLookModelCount]; // [look][skinned][two-sided] the same states with kLookPS
    mkrhi::PipelineDesc forwardLookDesc[kLookCount][2][2][kLookModelCount];
    struct PlainFrame { u64 offset; u32 look; };
    std::vector<PlainFrame> plainFrames; // ring offsets of this frame's constants that a plain shader is enough for, and which (writeFrameConstants)
    mkrhi::Pipeline outline;                      // outline pass (inverted hull)
    mkrhi::Pipeline magic;                        // translucent magic meshes (PSMagic: premultiplied blend, no depth writes, both faces)
    mkrhi::PipelineDesc magicDesc;
    mkrhi::Pipeline blended[2][2][kLightingModelCount]; // [skinned][back faces] lit see-through materials (PSMain with MK_BLEND=1), same state as magic but culled
    mkrhi::PipelineDesc blendedDesc[2][2][kLightingModelCount];
    // Skinned mesh variants (only the vertex shader differs: SKINNED=1). The two view modes only in debug UI builds
    mkrhi::Pipeline forwardTwo[kLightingModelCount], forwardTwoSkin[kLightingModelCount]; // same shaders, back faces not culled (meshes with a double-sided material)
    mkrhi::PipelineDesc forwardTwoDesc[kLightingModelCount], forwardTwoSkinDesc[kLightingModelCount];
    mkrhi::Pipeline forwardSkin[kLightingModelCount], outlineSkin, shadowSkin, wireSkin, overdrawSkin;
    mkrhi::PipelineDesc forwardSkinDesc[kLightingModelCount], outlineSkinDesc, shadowSkinDesc;
    mkrhi::Pipeline forwardWire, forwardOverdraw; // editor view modes (debug UI builds only, PBR shader)
#if MKRENDER_DEBUG_VIEWS
    mkrhi::Pipeline forwardDebug, forwardDebugSkin; // DebugView::BaseColor and later: the PBR shader with DEBUG_VIEWS=1 (g_ForwardDebugPS)
    mkrhi::PipelineDesc forwardDebugDesc, forwardDebugSkinDesc;
#endif
    mkrhi::Pipeline ui, uiInvert, uiAdd, uiMultiply, uiScreen; // one per blend of a quad (kUiBlendMask)
    mkrhi::Pipeline uiHalf, uiBlur; // shaders/UiBlur.hlsl
    mkrhi::PipelineDesc uiHalfDesc, uiBlurDesc;
    // For the UI's blurs, made at the first one: the layers and a copy of the back buffer, then two of each halving (0: whole size)
    static constexpr u32 kUiHalves = 6;
    mkrhi::RenderTarget uiLayers[kUiMaxLayers], uiBehind, uiShrunk[kUiHalves][2];
    u32 uiShrunkSize(u32 halves, bool down) const { return std::max(1u, ((down ? device.height() : device.width()) + (1u << halves) - 1u) >> halves); }
    mkrhi::RenderTarget uiTarget(mkrhi::RenderTarget& target, u32 halves = 0) {
        if (!target) target = device.createRenderTarget(uiShrunkSize(halves, false), uiShrunkSize(halves, true), mkrhi::TargetKind::Canvas);
        return target;
    }
    // HDR output (setHdrOutput): beginFrame picks the display mode (syncDisplay), the overlay then draws to the device's canvas and endFrame turns that
    // into the display's values (shaders/Display.hlsl)
    HdrOutput hdr;
    bool hdrChanged = false;
    mkrhi::DisplayInfo display;
    std::chrono::steady_clock::time_point displayAsked{}; // when display was filled
    mkrhi::DisplayMode displayMode = mkrhi::DisplayMode::Sdr;
    mkrhi::Pipeline encode, encodeSdr; // to the back buffer, to an 8-bit target
    mkrhi::PipelineDesc encodeDesc;
    mkrhi::RenderTarget captureCopy; // 8-bit picture of a HDR frame (requestCapture), that frame only
    bool captureNow = false;         // this frame is drawn without highlights and brightness, for captureFn
    bool captureCodes = false;       // requestDisplayCapture
    const mkrhi::DisplayInfo& displayInfo();
    void syncDisplay();
    void encodeDisplay();
    f32 hdrPeak() const { return hdr.peak > 0.0f ? hdr.peak : display.maxNits > 0.0f ? display.maxNits : 1000.0f; }
    bool hdrFrame() const { return displayMode != mkrhi::DisplayMode::Sdr && (!captureNow || captureCodes); }
    // Blurs a part of a target of the window's size and tells push where the result is
    void blurUi(mkrhi::RenderTarget source, const f32 box[4], f32 radius, UiPush& push);
    // shaders/ParticleLook.hlsl: [0] blends, [1] multiplies, [2] and [3] the same for GPU particles. [0] of the list is the built-in shader, then createParticleShader's
    struct LookShader {
        mkrhi::Pipeline pipeline[4];
        mkrhi::PipelineDesc desc[4];
        std::vector<u8> code;
    };
    std::vector<std::unique_ptr<LookShader>> lookShaders;
    bool buildLook(LookShader& s, const mkrhi::ShaderCode& ps);
    bool gpuLooks = false; // [2], [3] and gpuParticlesCs are built with the first createGpuParticles: a game without GPU particles doesn't need its driver to take them
    bool buildGpuLooks();
    struct GpuParticleBuffer {
        mkrhi::Buffer state;
        u32 capacity = 0;
        bool graph = false; // with room for what a graph needs
        u64 stepped = 0; // gpuFrame of its last step
    };
    std::vector<GpuParticleBuffer> gpuParticles; // id - 1; a destroyed one has capacity 0
    u32 gpuParticlesAlive = 0;
    mkrhi::Pipeline gpuParticlesCs, gpuParticlesGraphCs; // the second: with the first buffer for a graph
    std::vector<ParticleLook> lookScratch; // plain particles in the overdraw view
    mkrhi::Pipeline particles; // shaders/Particle.hlsl (after opaque 3D, no depth writes)
    mkrhi::PipelineDesc particleDesc;
    mkrhi::Pipeline sprites; // shaders/Sprite.hlsl (after opaque 3D, before particles, no depth writes)
    mkrhi::PipelineDesc spriteDesc;
    mkrhi::Pipeline decalPipe; // shaders/Decal.hlsl (after opaque 3D, before sprites; far box faces, no depth test, reads the scene depth)
    mkrhi::PipelineDesc decalDesc;
    // Quality level (setQualityLevel): 2 = every feature as set, 1 = Medium, 0 = Low. A frame runs with the opt-in features cut down (beginFrame saves what the setters
    // stored and switches off what the level excludes, endFrame puts it back), so the setters keep their values and nothing else reads the level
    u32 quality = 2;
    struct QualitySaved {
        bool taa, dof, motionBlur, volFog, ssao, gtao, contact, shafts, gi, ssr;
        ShadowSettings shadows;
        bool ssgi;
    } qualitySaved{};
    bool qualityApplied = false;
    void applyQuality();
    void restoreQuality();
    // Volumetric fog (setVolumetricFog): the compute march (before the scene pass) writes the atlas, the apply draw blends it over the scene
    // Probe GI (setProbeGi: a box, setDynamicGi: levels around the camera). Runs after the main view, in beginOverlay
    struct GiBox { bool on = false; Vec3 center{}, extent{4.0f, 2.0f, 4.0f}; f32 strength = 1.0f; } giSet; // setProbeGi's; a frame can bring its own
    struct GiFollow { bool on = false; f32 distance = 48.0f, strength = 1.0f; } giFollowSet;               // setDynamicGi's
    bool giOn = false, giFollow = false;
    f32 giStrength = 1.0f, giBlend = 0.5f;
    u32 giPerFrame = 2;
    u32 giLevels = 1, giBuiltLevels = 0;
    Vec3 giOrigin{}, giSpacing{1.0f, 1.0f, 1.0f}, giEye{};
    struct GiCell { i32 x = 0, y = 0, z = 0; } giBase[kGiMaxLevels]; // the cell of each level's first probe
    bool giPlaced = false;  // giBase holds the last frame's (a little hysteresis)
    u32 giGridNumber = 1;   // 1-127, another one when the grid is laid out anew: what the probes held before counts as empty
    u64 giTableOffset = 0;  // this frame's level table in the ring
    u64 giTableFrame = ~0ull;
    struct GiSlot {
        u32 stamp = 0;     // giStampOf the cell it was last drawn for
        f32 changed = 0.0f; // above 0: something it sees has changed, about the angle that covers
        u32 waited = 0;    // frames since
    };
    std::vector<GiSlot> giSlots;
    struct GiItem { u64 key; Vec3 center; f32 radius; };
    struct GiItems { u64 sum = 0; std::vector<GiItem> items; };
    std::vector<GiItems> giSeen; // per mesh: the instances the probes were drawn with
    std::vector<GiItem> giChanged, giItems;
    u64 giLightHash = 0, giMaterialHash = 0;
    u32 giQuiet = 0;       // frames since anything changed, to stop lighting a still scene
    u32 giNext[4] = {};    // whose turn it is to be lit, per level
    mkrhi::Buffer giBuffer, giSurfaces;
    mkrhi::RenderTarget giNormalT, giAlbedoT, giEmissiveT, giDepthT; // the faces of the probes drawn in this frame: a row each
    mkrhi::RenderTarget giShadowT;
    u32 giShadowSize = 0;
    u64 giShadowKey = 0;
    u32 giShadowAge = 0;
    Mat4 giShadowVP{};
    f32 giShadowBias[2] = {};
    bool giShadowDrawn = false;
    mkrhi::Pipeline giCapture, giRelight, giSurface;
    mkrhi::PipelineDesc giSurfaceDesc;
    CullScratch giCull;
    void placeGi(const FrameParams& p);
    void ensureGi();
    void destroyGi();
    void layoutGi(u32 levels, Vec3 origin, Vec3 spacing, bool follow);
    u32 giStampOf(GiCell c) const;
    GiCell giCellOf(u32 slot) const; // the cell a probe stands for now
    Vec3 giPositionOf(u32 level, GiCell c) const;
    void noteGiChanges(const DrawList& list);
    bool drawGiShadow(Renderer& r, const DrawList& list);
    bool giPossible() const { return fogCs && ssgiDepth && device.readsEveryTexture(); } // fogCs: compute is available
    bool buildGi(); // the pipelines of probe GI, at its first use: few games have it, and a first start builds every pipeline
    const DrawList* giList = nullptr; // the main view's list of this frame (DrawList::submit)
    bool inOffscreen = false, probeFace = false, overlayBegun = false; // probeFace: culling for a probe's faces (probeFaceRatio)
    // overlayBegun: the probe renders ran in beginOverlay (else endFrame runs them)
    bool volFog = false, volFogDispatched = false;
    f32 volFogParams[8] = {0.02f, 0.5f, 60.0f, 0.0f, 0.15f, 0.0f, 1.0f, 0.0f};
    mkrhi::Texture volFogAtlas; // created on first use (the RHI frees no storage textures: one fixed size)
    mkrhi::Pipeline fogCs, fogApply;
    mkrhi::PipelineDesc fogApplyDesc;
    u32 volFogFrame = 0;
    void dispatchFog();
    mkrhi::Pipeline mbPipe; // shaders/MotionBlur.hlsl
    mkrhi::PipelineDesc mbDesc;
    mkrhi::Pipeline dofCoc, dofGather; // shaders/Dof.hlsl
    mkrhi::PipelineDesc dofCocDesc, dofGatherDesc;
    mkrhi::Pipeline taaVelocity, taaResolve, taaUpscale; // shaders/Taa.hlsl
    mkrhi::PipelineDesc taaVelocityDesc, taaResolveDesc, taaUpscaleDesc;
    bool temporalResolved = false; // this view: the temporal upscaler wrote the display at output resolution
    f32 probeBlend = 0.0f;         // setProbeBlend
    mkrhi::Pipeline ssaoGtao;
    mkrhi::PipelineDesc ssaoGtaoDesc;
    mkrhi::Pipeline ssaoAo, ssaoBlur, ssaoComposite; // shaders/Ssao.hlsl (the first two draw into half resolution targets, the last multiplies into the scene)
    mkrhi::PipelineDesc ssaoAoDesc, ssaoBlurDesc, ssaoCompositeDesc;
    mkrhi::Pipeline shaftMarch, shaftComposite; // shaders/Shafts.hlsl (quarter resolution march, additive composite into the scene)
    mkrhi::PipelineDesc shaftMarchDesc, shaftCompositeDesc;
    mkrhi::Pipeline edgePipe; // shaders/Outline.hlsl (one fullscreen draw into the scene)
    mkrhi::PipelineDesc edgeDesc;
    mkrhi::Pipeline contactHalf;
    mkrhi::PipelineDesc contactHalfDesc;
    mkrhi::Pipeline contactPipe; // shaders/ContactShadows.hlsl (one fullscreen draw into the scene)
    mkrhi::PipelineDesc contactDesc;
    mkrhi::Pipeline sky; // skybox (fullscreen triangle, before 3D without depth)
    mkrhi::PipelineDesc skyDesc;
    struct Environment {
        u32 sky = 0, reflect = 0, reflectMips = 0; // g_cubes indices
        f32 sh[9][3] = {};
    };
    std::vector<Environment> environments; // createEnvironment index - 1
    std::vector<u32> probes;               // createProbe index - 1 → cube index | mip count << 24
    std::vector<PointLight> frameLights;   // point lights written to this frame's constants (drawInstances picks per instance)
    struct ProbePick {
        Vec3 position, halfExtents;
        u32 cube; // cube index | mip count << 24 (the probe table's value)
    };
    std::vector<ProbePick> frameProbes;    // reflection probes in this frame's table (drawInstances picks the nearest per instance)
    std::vector<ProbePick> savedProbes;    // beginView: frameProbes of the main view (as savedLights)
    u32 lightsPerObject = 4;
    // Forward+ (setForwardPlus): the compute pass writes per-cluster light lists into clusterBuffer before the main scene pass
    ForwardPlusSettings forwardPlus;
    mkrhi::Pipeline cullPipeline;          // shaders/LightCull.hlsl (none where compute is not available)
    mkrhi::Buffer clusterBuffer;
    u64 clusterBytes = 0;
    std::vector<mkrhi::Buffer> retiredClusterBuffers; // replaced by a larger one during a frame; destroyed at the next beginFrame
    bool fpActive = false;                 // this frame's main view is lit through the clusters
    bool fpAutoOn = false;                 // automatic mode: the last main view had more lights than the threshold (with hysteresis)
    bool lightLimitWarned = false;         // the "lights dropped" warning was logged and the count hasn't gone back under the limit
    Renderer::LightStats lightStatsLast;   // last main view
    ClusterGrid fpGrid;
    u32 fpLightCount = 0, fpMaxPerCluster = 0;
    u64 fpLightOffset = 0;                 // ring offset of the light table
    bool ensureClusterBuffer(u64 bytes);
    void dispatchLightCull();
    std::vector<u8> instancePicks;         // drawInstances work buffer (kInstancePickBytes per instance)

    // GPU culling (setGpuCulling, shaders/GpuCull.hlsl): one storage buffer holds the draw arguments, the pass's work and the compacted
    // instances and picks. The pipelines are made at the first setGpuCulling(true)
    bool gpuCulling = false;
    mkrhi::Pipeline gpuCullCs, forwardCulled[kLightingModelCount], forwardCulledTwo[kLightingModelCount], forwardCulledLook[kLookCount][2][kLookModelCount], outlineCulled;
    mkrhi::Buffer gpuCullBuffer;
    u64 gpuCullBytes = 0;
    struct GpuCulledMesh {
        MeshId mesh;
        const InstanceData* instances; // the caller's list, valid through DrawList::submit
        GpuCullRecord record, second; // the second round's (occlusion)
    };
    std::vector<GpuCulledMesh> gpuCulled; // the last culling pass's meshes
    // Occlusion: the depth pyramid and one visibility flag per instance kept between frames, a range per mesh
    struct GpuHistoryRange {
        u32 at = 0, capacity = 0;
    };
    bool gpuOcclusion = false;
    bool gpuOcclusionPending = false; // the first round ran, Renderer::finishGpuCulling owes the second
    mkrhi::Pipeline depthPyramidCs, ssrNormalCulled;
    mkrhi::Buffer gpuPyramid, gpuHistory;
    u64 gpuPyramidBytes = 0, gpuHistoryBytes = 0;
    std::vector<GpuHistoryRange> gpuHistoryRanges; // by mesh
    u32 gpuHistoryUsed = 0;
    u32 gpuCullArgsStride = 0; // meshes of the last pass (gpuCullStats: where the second round's arguments start)
    bool ensureGpuBuffer(mkrhi::Buffer& buffer, u64& capacity, u64 bytes);
    bool prepareGpuHistory(const GpuCullMesh* meshes, u32 count);
    void dispatchGpuCull(u32 count, u64 recordsAt, u64 viewAt, u32 flags);
    void drawGpuList(const GpuCulledMesh& culled, const GpuCullRecord& record);
    bool buildGpuCulling();
    bool buildPicks(const GpuMesh& mesh, const InstanceData* instances, u32 count);
    void noteVelocity(MeshId mesh, const InstanceData* instances, u32 count, u32 paletteOffset);

    // Sun shadows: one depth atlas, two cascades per row (cascade i at x = (i % 2) × size, y = (i / 2) × size)
    ShadowSettings shadowSettings;
    mkrhi::RenderTarget shadowTarget;
    u32 shadowTargetSize = 0, shadowTargetCascades = 0;
    mkrhi::Pipeline shadowPipeline;
    mkrhi::PipelineDesc shadowDesc;
    // Instances that carry a previous transform (kInstancePrev), seen while the main view's meshes were drawn: the velocity pass of TAA and motion blur draws them again
    struct VelocityDraw {
        MeshId mesh;
        u32 offset, count; // the copy of the moving instances in the upload ring
        u32 palette = 0, prevPalette = 0; // skinned meshes: this and last frame's palettes (ring offsets), one instance
        u32 vertexOffsets = ~0u;          // and their vertex offsets
    };
    u32 vertexOffsets = ~0u;     // set by drawSkinned around drawMesh: ring offset of the vertex offsets
    u64 frameSerial = 0;         // PackedOffsets::frame
    static constexpr u64 kTextureBytesPerFrame = 4ull << 20; // of the upload ring (8 MB per frame)
    u64 textureUploadFrame = 0, textureUploadBytes = 0;
    // Ring offset of a list's vertex offsets, uploaded by the first pass of the frame that draws them (~0u = none, or the ring is full: drawn unmoved)
    u32 uploadOffsets(const PackedOffsets* offsets) {
        if (!offsets || offsets->empty()) return ~0u;
        if (offsets->frame == frameSerial) return offsets->uploaded;
        const u64 bytes = offsets->words.size() * sizeof(u32);
        u64 at = 0;
        offsets->frame = frameSerial;
        offsets->uploaded = ~0u;
        if (u8* cpu = device.allocUpload(bytes, kRingAlignment, &at)) {
            std::memcpy(cpu, offsets->words.data(), bytes);
            offsets->uploaded = static_cast<u32>(at);
        } else {
            warnOverflow(bytes);
        }
        return offsets->uploaded;
    }
    u32 prevPaletteOffset = ~0u; // set by drawSkinned around drawMesh when the caller gave last frame's palette
    std::vector<VelocityDraw> velocityDraws;
    std::vector<InstanceData> velocityScratch;
    mkrhi::Pipeline velObj, velObjSkin;
    mkrhi::PipelineDesc velObjDesc, velObjSkinDesc;
    // Screen space reflections (setScreenSpaceReflections, shaders/Ssr.hlsl): the opaque meshes drawn again into a normal / roughness / metalness target, a march target, a composite
    struct NormalDraw {
        MeshId mesh;
        u32 offset, count, lightOffset; // the instances and picks of the main draw (the same ring offsets)
        u32 palette = 0, vertexOffsets = ~0u; // skinned meshes (screen space GI only)
        u32 args = ~0u; // drawn by drawGpuCulled: the arguments' offset; offset and lightOffset are in gpuCullBuffer
    };
    bool ssr = false;
    f32 ssrIntensity = 1.0f, ssrDistance = 20.0f, ssrRoughMax = 0.6f;
    std::vector<NormalDraw> normalDraws;
    mkrhi::Pipeline ssrNormal, ssrNormalSkin, ssrMarch, ssrComposite;
    mkrhi::PipelineDesc ssrNormalDesc, ssrNormalSkinDesc, ssrMarchDesc, ssrCompositeDesc;
    mkrhi::RenderTarget ssrNormalT, ssrHitT, ssrOut;
    u32 ssrSize[2] = {};
    // Screen space traced GI (setScreenSpaceGi, shaders/Ssgi.hlsl). Uses the SSR normal pass's draw list (normalDraws)
    bool ssgi = false;
    f32 ssgiIntensity = 1.0f, ssgiRadius = 4.0f;
    u32 ssgiRays = 2;
    mkrhi::Pipeline ssgiDepth, ssgiTrace, ssgiGather, ssgiTemporal, ssgiFilter, ssgiComposite;
    mkrhi::PipelineDesc ssgiDepthDesc, ssgiTraceDesc, ssgiGatherDesc, ssgiTemporalDesc, ssgiFilterDesc, ssgiCompositeDesc;
    mkrhi::RenderTarget ssgiNormalT, ssgiAlbedoT, ssgiAmbientT, ssgiHitT[kSsgiMaxRays];
    mkrhi::RenderTarget ssgiRawT, ssgiFilterT[2], ssgiOut;
    u32 ssgiSize[2] = {};
    bool ssgiActive = false; // this view: between prepareSsgi and resolveSsgi
    SsgiPush ssgiPush;
    void destroySsgiTargets();
    bool prepareSsgi(u32 w, u32 h);  // outside any target: targets and constants
    void drawNormalPass(mkrhi::RenderTarget target, u32 mode, u32 depthTexture, bool skinned); // normalDraws again (mode: Forward.hlsl PSNormal)
    void traceSsgi();                // inside the scene's depth read
    void resolveSsgi();              // after the scene target is finished: sets mainChain.display
    u32 shadowCascades = 0;                    // this frame (0 = not drawn)
    Mat4 shadowViewProj[kMaxShadowCascades];
    Frustum shadowCasters[kMaxShadowCascades]; // the light space box of each cascade, cut down to what can darken something in view (Frustum::addCasterPlanes)
    u64 shadowFrameOffsets[kMaxShadowCascades] = {}; // per cascade, frame constants with only viewProj changed
    bool shadowPending = false;                // this frame's shadow map hasn't been drawn yet
    // Shadow cache (setShadowCache): a hash of everything the shadow passes draw (casters, palettes, materials, light space matrices, wind) per atlas; the same hash as the
    // last drawn frame keeps the atlas as it is (0 = nothing cached: first frame, atlas recreated)
    bool shadowCache = false;
    u64 sunShadowKey = 0, localShadowKey = 0;
    f32 lastWind[4] = {};
    u32 shadowFramesSkipped = 0;
    VirtualShadowPages vsm; // setVirtualShadows
    FrameConstants vsmFrame{}; // the main view's constants, which the page passes copy with their own viewProj
    void planVirtualShadows(const DrawList& list);
    // Local (spot and point) light shadows: one depth atlas 4 tiles wide, a spot light takes one tile and a point light six (the cube faces, +x -x +y -y +z -z)
    struct LocalShadow {
        Mat4 viewProj;
        u32 tile = 0;      // index in the atlas (column tile % 4, row tile / 4)
        f32 texelPerMeter; // world size of a texel one meter from the light
        f32 zNear = 0.0f, zFar = 0.0f;
        u64 frameOffset = 0; // frame constants with only viewProj changed (vertex shader of the shadow pass)
    };
    std::vector<LocalShadow> localShadows; // this frame's
    // A light and a shadow tile as the shaders read them
    struct LightGpu {
        f32 position[3];
        f32 range;
        f32 color[3];
        u32 cookie;
        f32 direction[3];
        u32 cone; // cos(outer), cos(inner) as two 16-bit unorm values (0 = point light)
        u32 shadow; // first tile of the light in the local shadow table (a point light uses six), 0xFFFFFFFF = no shadow
        f32 shadowSize; // light radius in meters for soft shadow edges (0 = fixed filter)
        u32 pad[2];
    };
    static_assert(sizeof(LightGpu) == 64);
    struct LocalShadowGpu {
        f32 viewProj[16];
        f32 rect[4]; // atlas uv offset x, y, size x, y
        f32 params[4]; // texel world size per meter, near plane, tile size in texels, far plane
    };
    static_assert(sizeof(LocalShadowGpu) == 96);
    // Scratch of the per frame work, kept so that a frame allocates nothing
    std::vector<u32> lightSlots;           // per frameLights: the first local shadow tile
    std::vector<LightGpu> lightTable;
    std::vector<LocalShadowGpu> localShadowTable;
    struct ShadowCandidate {
        f32 distance;
        u32 light;
    };
    std::vector<ShadowCandidate> shadowCandidates;
    std::vector<u32> shadowPalettes;       // drawShadows: ring offset per character
    std::vector<PointLight> savedLights;   // beginView: the main view's, while other views write their constants
    mkrhi::RenderTarget localTarget;
    u32 localTargetSize = 0, localTargetSlots = 0;
    void planLocalShadows(const FrameParams& p, std::vector<u32>& slotOf);
    void computeCascades(const FrameParams& p, FrameConstants& fc);

    // Post-processing (shaders/Post.hlsl): HDR scene target + bloom chain (halving from half res, created on first use).
    // The main view is window size (beginFrame matches it); offscreen has a pair of the same size per output target (Ldr)
    static constexpr u32 kBloomLevels = 5;
    struct PostChain {
        mkrhi::RenderTarget scene;
        mkrhi::RenderTarget display; // the target post reads instead of scene when set (the TAA resolve output; main view, this frame only)
        mkrhi::RenderTarget bloom[kBloomLevels];
        mkrhi::RenderTarget refraction; // the scene color as it was before a water draw (made when water is first drawn in this chain)
        mkrhi::RenderTarget reflection; // the mirrored scene of planar reflection, half size (main view, made when first asked for)
        u32 width = 0, height = 0;
        u32 bloomSize[kBloomLevels][2] = {};
        u32 boost = 1; // photo: this many times the usual size, so what is measured in pixels grows along (requestPhoto)
        f32 exposureScale = 1.0f; // the last runPost: what pixelInspect reports
        f32 sampleScale = 1.0f;   // and the render scale (output pixel × scale = scene texel)
    };
    PostChain mainChain;
    struct Offscreen {
        mkrhi::RenderTarget output; // Ldr target given by createRenderTarget (0 = this index is another target)
        PostChain chain;
    };
    std::vector<Offscreen> offscreen; // by RenderTarget::id
    // Automatic exposure (PostParams::autoExposure): each view's value lives in the buffer, written by a compute pass, read by the uber pass
    mkrhi::Pipeline autoExposureCs;
    mkrhi::Buffer autoExposureBuffer;
    u64 exposureFrame[kMaxViews] = {}; // frameSerial the view was last metered in (another one than the previous frame: start over)
    f32 exposureTime[kMaxViews] = {};  // FrameParams::time then
    bool autoExposureOn = false;       // runPost: the main chain's view being sent to post has a value
    void meterExposure(const PostParams& post, const f32 rect[4], f32 scale);
    mkrhi::Pipeline bloomDown, bloomUp, uber;
    mkrhi::PipelineDesc bloomDownDesc, bloomUpDesc, uberDesc;
    PostOptions postOptions;
    struct Lut {
        std::vector<f32> rgb; // kLutSize³ × 3 (recombined when color blindness correction changes)
        mkrhi::Texture texture; // kLutWidth × kLutSize RGBA8
    };
    std::vector<Lut> luts; // 0 = identity (for color blindness correction only)
    void uploadLut(u32 index);
    void resizeChain(PostChain& chain, u32 width, u32 height); // outside a frame (old targets are deleted)
    void ensureBloom(PostChain& chain);
    // Scene target (chain.scene, finished through endTarget) to output (or the rect area of the back buffer if none). timed: measured as GPU pass Post
    // scale: the scene is in the rect × scale area (dynamic resolution; the uber pass stretches it to rect)
    void runPost(PostChain& chain, const PostParams& post, const f32 rect[4], mkrhi::RenderTarget output, bool timed, f32 time,
                 f32 scale = 1.0f);
    // Dynamic resolution (main view only): beginFrame picks the scale from GPU time
    ResolutionSettings resolution;
    f32 renderScale = 1.0f;  // scale chosen by the controller
    f32 sceneScale = 1.0f;   // this frame (1 for view modes)
    f32 gpuAverage = 0.0f;   // exponential average of GPU frame time
    u32 scaleCooldown = 0;   // frames to wait after changing the scale (GPU time lags by kFramesInFlight)
    void updateResolution();
    bool sceneResolved = false; // the main view was sent to the back buffer via post (no main view 3D after this)
    void resolveScene();        // after ensureScene

    // The main view 3D target is bound on first draw (so the shadow pass can draw to another target first)
    bool sceneBound = false;
    // Soft particles (opt-in, Renderer::setSoftParticles): the scene pass keeps its depth so the particle pass can read it
    bool softParticles = false;
    bool decals = false; // setDecals: the scene pass keeps its depth for the decal pass (like softParticles)
    std::vector<Distortion> distortions; // this frame's main view (drawDistortions), read by runPost
    bool ssao = false; // setAmbientOcclusion: the scene pass keeps its depth for the occlusion passes
    f32 ssaoRadius = 0.6f, ssaoStrength = 1.0f;
    u32 ssaoSamples = 8;
    // TAA (setTaa): jittered main view projection, velocity + resolve passes in resolveScene, a ping-pong history
    // Depth of field (setDepthOfField): a circle of confusion target and a gathered output (both full size, made on first use)
    bool motionBlur = false; // setMotionBlur: camera motion from the velocity pass
    f32 mbShutter = 0.5f, mbMaxPx = 20.0f;
    mkrhi::RenderTarget mbOut;
    bool dof = false;
    f32 dofFocus = 6.0f, dofBlur = 6.0f, dofSharp = 0.15f;
    mkrhi::RenderTarget dofCocTarget, dofOut;
    u32 dofSize[2] = {};
    bool taa = false;
    f32 taaFeedback = 0.9f;
    bool taaOn = false;           // this frame: enabled, supported, no dynamic resolution, no view mode (decided in writeFrameConstants)
    f32 taaJitter[2] = {};
    Mat4 taaCurVP;                // unjittered
    struct ViewHistory {          // what a view keeps from its last frame (split screen: every view its own)
        u32 frame = 0;
        bool valid = false;
        f32 layout = 1.0f; // the scale the TAA history was written at: another one starts over
        Mat4 prevVP;              // unjittered
        mkrhi::RenderTarget out[2];
        u32 write = 0;            // the out index written this frame (the other holds the history)
        // Screen space GI: the accumulated light and the depth it belongs to (ping-pong), the frames accumulated and the frame they were last written in
        mkrhi::RenderTarget giLight[2], giDepth[2];
        u32 giWrite = 0, giFrames = 0;
        u64 giSerial = 0;
        Mat4 giPrevVP;
    };
    ViewHistory histories[kMaxViews];
    ViewHistory& history() { return histories[view]; }
    u32 view = 0;                 // the view being drawn (nextView)
    u32 lastViews = 1;            // views of the last frame
    mkrhi::RenderTarget taaVel;
    u32 taaSize[2] = {};
    void dropHistory(u32 from) { // outside a frame
        for (u32 i = from; i < kMaxViews; ++i) {
            for (mkrhi::RenderTarget& t : histories[i].out) device.destroyRenderTarget(t), t = {};
            histories[i].valid = false;
            for (mkrhi::RenderTarget* t : {&histories[i].giLight[0], &histories[i].giLight[1], &histories[i].giDepth[0], &histories[i].giDepth[1]})
                device.destroyRenderTarget(*t), *t = {};
            histories[i].giFrames = 0;
        }
    }
    bool ssaoGtaoOn = false; // setAmbientOcclusion gtao: the horizon based estimator instead of the hemisphere one
    mkrhi::RenderTarget ssaoTarget[2]; // half resolution of the main chain (created on first use, destroyed with the chain)
    u32 ssaoSize[2] = {};
    bool shafts = false; // setLightShafts: the scene pass keeps its depth for the march
    f32 shaftIntensity = 0.5f, shaftLength = 0.8f;
    mkrhi::RenderTarget shaftTarget; // quarter resolution of the main chain (created on first use, destroyed with the chain)
    u32 shaftSize[2] = {};
    bool physicalShading = false; // setPhysicalShading
    bool edge = false; // setEdgeOutline: the scene pass keeps its depth for the edge pass
    f32 edgeWidth = 1.0f, edgeThreshold = 0.5f, edgeOpacity = 1.0f;
    Vec3 edgeColor{0.02f, 0.02f, 0.03f};
    bool contact = false; // setContactShadows: the scene pass keeps its depth for the contact shadow pass
    f32 contactLength = 0.6f, contactStrength = 0.7f, contactThickness = 0.4f;
    u32 contactSteps = 12;
    bool waterMaterials = false; // a kMaterialWater material exists: the scene pass keeps its depth for the water's depth color and foam
    bool keepDepth() const { return (gpuCulling && gpuOcclusion) || ssgi || waterMaterials || softParticles || gpuParticlesAlive || decals || ssao || shafts || edge || contact || taa || resolution.upscaler == Upscaler::Temporal || dof || motionBlur || volFog || ssr; }
    mkrhi::RenderTarget depthTarget{}; // the bound scene target when its depth is kept (invalid otherwise)
    f32 depthViewport[4] = {};         // its viewport in target pixels (x, y, width, height)
    f32 sceneClear[4] = {};
    f32 sceneViewport[4] = {};
    PostChain* sceneChain = nullptr; // the chain whose scene target is being drawn
    bool reflectionPending = false; // this frame's mirrored pass hasn't been drawn yet
    bool reflectionClip = false;    // writeFrameConstants: the constants of the mirrored pass
    u64 reflectionFrameOffset = 0, savedFrameOffset = 0;
    Mat4 reflectionViewProj{};
    Frustum savedFrustum{};
    Vec3 savedCameraPos{}, savedCameraForward{};
    bool savedClusters = false;
    f32 viewRect[4] = {};            // the viewport of the next writeFrameConstants' view in scene target pixels (FrameConstants::waterView)
    bool sceneSky = false;
    FrameParams sceneParams; // environment seen by drawSky (pointer fields aren't used)
    void ensureScene();
    mkrhi::RenderTarget captureSource;       // captureTarget (this endFrame)
    Image* captureOut = nullptr;
    struct PixelRequest {
        bool pending = false;
        mkrhi::RenderTarget target; // none = the main view
        u32 x = 0, y = 0;
    } pixelRequest;
    PixelInspect pixel;
    CaptureFn captureFn = nullptr; // requestCapture (next endFrame)
    CaptureFn photoFn = nullptr; // requestPhoto: the next beginFrame takes it on
    void* photoUser = nullptr;
    u32 photoScale = 1;
    bool photoFrame = false; // this frame is drawn larger and read back at endFrame
    mkrhi::RenderTarget photoTarget; // Ldr, the size of mainChain, that frame only
    void* captureUser = nullptr;
    void drawSky(const FrameParams& p); // after writing frame constants, before 3D (sky HDRI, or the fog → sky color gradient)
    LightingModel lighting = LightingModel::Pbr;
    DebugView debugView = DebugView::None;
    u32 highlight = 0; // FrameParams::highlightMaterial + 1 (0 = none)
    // Shader hot reload swaps only the bytecode and rebuilds. The VS of every forwardDesc[n] is the same
    mkrhi::PipelineDesc forwardDesc[kLightingModelCount], outlineDesc, uiDesc, uiInvertDesc, uiAddDesc, uiMultiplyDesc, uiScreenDesc;
    ShaderReloadAdd shaderReloadAdd; // RendererDesc::shaderReload (host's hot reload)
    ParallelFor parallelFor = nullptr;
    bool debugViews = false; // RendererDesc::debugViews: view mode pipelines exist
    std::vector<GpuMesh> meshes;
    std::vector<u32> surfaceIds; // drawMesh scratch
    std::vector<u32> movedIds;   // drawMoved scratch
    std::vector<MaterialGpu> materials; // 0 = default white. Written to the upload ring every frame
    std::vector<mkrhi::Texture> textures;
    // WebGPU: a material's textures must be pooled ones (square, power of two). For the others, by textureIndex: a square copy's
    // pixels, kept until the first material takes it. Sprites and UI name their textures (useTextures) and read the original
    struct SquareCopy {
        mkrhi::TextureInit init;
        std::vector<u8> pixels;
        mkrhi::Texture texture;
    };
    std::unordered_map<u32, SquareCopy> squareCopies;
    MaterialData withSquareTextures(MaterialData d);
    mkrhi::Texture toonRamp; // kToonRampWidth × 1, contents changed by setToonRamp
    f32 hatchSpacing = 4.0f, hatchStrength = 0.0f, hatchThreshold = 0.6f; // setHatching (strength 0 = off)

    // 2D UI (shaders/Ui.hlsl): glyph SDF atlas + image atlas
    mkrhi::Texture uiAtlas[2][kUiMaxAtlasPages]; // the first page from the start, the others when something is on them
    struct TextureUpload {
        mkrhi::Texture texture;
        u32 bpp;
        u32 x, y, w, h;
        std::vector<u8> pixels;
    };
    std::vector<TextureUpload> uploads; // regions not yet uploaded to the GPU (UI atlases, toon ramp. In order)

    u64 frameOffset = 0; // ring offset of this frame's FrameConstants
    u64 materialOffset = 0; // ring offset of this frame's material table (shared by main view and offscreen)
    u32 frameMaterials = 0; // how many are in it: ones made later in the frame (a model loaded for an offscreen view) come with the next
    // Writes to the upload ring and puts the position in offset. withShadows: main view (decides and fills sun shadow cascades)
    void writeFrameConstants(const FrameParams& p, u64* offset, bool withShadows, bool mainView = false);
    // Textures the scene shaders read that may not be pooled (mkrhi useTextures: WebGPU binds only those): shadow map, sky and
    // reflection cubes, toon ramp. lastFrameTextures is the latest writeFrameConstants call's, sceneTextures the main view's
    std::array<u32, 4> lastFrameTextures{kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    std::array<u32, 4> sceneTextures{kNoTexture, kNoTexture, kNoTexture, kNoTexture};
    bool vsync = true;
    bool inFrame = false;
    f64 waitedMs = 0.0; // Device::waitMs at the last beginFrame (RenderStats::waitMs)
    u64 gpuFrame = 0; // frames begun, so an emitter of GPU particles steps once in each
    bool uploadOverflowWarned = false;
    RenderStats stats;
    Mat4 viewProj{};
    Frustum frustum;
    Vec3 cameraPos; // this frame's (beginFrame)
    Vec3 cameraForward{0.0f, 0.0f, 1.0f};
    i32 openPass = -1; // pass whose GPU time is being measured now (GpuPass, -1 if none)

    mkrhi::PipelineDesc wireDesc() const {
        mkrhi::PipelineDesc d = forwardDesc[0];
        d.wireframe = true;
        d.cullBack = false;
        d.later = kLaterViews;
        return d;
    }
    mkrhi::PipelineDesc overdrawDesc() const {
        mkrhi::PipelineDesc d = forwardDesc[0];
        d.additiveBlend = true;
        d.depthTest = false;
        d.cullBack = false;
        d.later = kLaterViews;
        return d;
    }

    // View mode pipelines (wire/overdraw): built from the PBR shader (forwardDesc[0]). Skin variants use the skin vertex shader
    void recreateViewModePipelines() {
        if (!debugViews) return;
        {
        device.recreatePipeline(forwardWire, wireDesc());
        device.recreatePipeline(forwardOverdraw, overdrawDesc());
        device.recreatePipeline(wireSkin, skinnedDesc(wireDesc(), forwardSkinDesc[0].vs));
        device.recreatePipeline(overdrawSkin, skinnedDesc(overdrawDesc(), forwardSkinDesc[0].vs));
        }
    }

    // Shader hot reload (dev builds: the host recompiles and swaps when shaders/ changes; nothing without RendererDesc::shaderReload). One line per pipeline: put the new bytecode into the desc (the ShaderReloader holds the bytecode)
    // and rebuild. When a PBR variant (normal/skinned) changes, the view mode pipelines derived from it are rebuilt too
    void addShaderReloads() {
        if (!shaderReloadAdd) return;
        // Two defines on one line: "-D" between them
        static const char* const kSkinDefines[kLightingModelCount] = {"LIGHTING_MODEL=0 -D MK_MTOON=0 -D SKINNED=1", "LIGHTING_MODEL=1 -D MK_MTOON=0 -D SKINNED=1",
                                                                      "LIGHTING_MODEL=2 -D SKINNED=1"};
        struct Reload {
            const char* file;
            mkrhi::Pipeline* pipeline;
            mkrhi::PipelineDesc* desc;
            const char* vs;
            const char* ps;
            const char* defines;
        };
        std::vector<Reload> reloads;
        for (u32 i = 0; i < kLightingModelCount; ++i) {
            reloads.push_back({"Forward.hlsl", &forward[i], &forwardDesc[i], "VSMain", "PSMain", kLightingDefines[i]});
            reloads.push_back({"Forward.hlsl", &forwardSkin[i], &forwardSkinDesc[i], "VSMain", "PSMain", kSkinDefines[i]});
            reloads.push_back({"Forward.hlsl", &forwardTwo[i], &forwardTwoDesc[i], "VSMain", "PSMain", kLightingDefines[i]});
            reloads.push_back({"Forward.hlsl", &forwardTwoSkin[i], &forwardTwoSkinDesc[i], "VSMain", "PSMain", kSkinDefines[i]});
        }
        static const char* const kLookDefines[kLookCount][2][kLookModelCount] = {
            {{"LIGHTING_MODEL=0 -D MK_MTOON=0 -D MK_PLAIN=1", "LIGHTING_MODEL=1 -D MK_MTOON=0 -D MK_PLAIN=1"},
             {"LIGHTING_MODEL=0 -D MK_MTOON=0 -D MK_PLAIN=1 -D SKINNED=1", "LIGHTING_MODEL=1 -D MK_MTOON=0 -D MK_PLAIN=1 -D SKINNED=1"}},
            {{"LIGHTING_MODEL=0", "LIGHTING_MODEL=1"}, {"LIGHTING_MODEL=0 -D SKINNED=1", "LIGHTING_MODEL=1 -D SKINNED=1"}},
            {{"LIGHTING_MODEL=0 -D MK_MTOON=0 -D MK_PLAIN=2", "LIGHTING_MODEL=1 -D MK_MTOON=0 -D MK_PLAIN=2"},
             {"LIGHTING_MODEL=0 -D MK_MTOON=0 -D MK_PLAIN=2 -D SKINNED=1", "LIGHTING_MODEL=1 -D MK_MTOON=0 -D MK_PLAIN=2 -D SKINNED=1"}}};
        for (u32 look = 0; look < kLookCount; ++look)
            for (u32 skin = 0; skin < 2; ++skin)
                for (u32 two = 0; two < 2; ++two)
                    for (u32 i = 0; i < kLookModelCount; ++i)
                        reloads.push_back({"Forward.hlsl", &forwardLook[look][skin][two][i], &forwardLookDesc[look][skin][two][i], "VSMain", "PSMain",
                                           kLookDefines[look][skin][i]});
        static const char* const kBlendDefines[2][kLightingModelCount] = {
            {"LIGHTING_MODEL=0 -D MK_BLEND=1", "LIGHTING_MODEL=1 -D MK_BLEND=1", "LIGHTING_MODEL=2 -D MK_BLEND=1"},
            {"LIGHTING_MODEL=0 -D MK_BLEND=1 -D SKINNED=1", "LIGHTING_MODEL=1 -D MK_BLEND=1 -D SKINNED=1", "LIGHTING_MODEL=2 -D MK_BLEND=1 -D SKINNED=1"}};
        for (u32 skin = 0; skin < 2; ++skin)
            for (u32 back = 0; back < 2; ++back)
                for (u32 i = 0; i < kLightingModelCount; ++i)
                    reloads.push_back({"Forward.hlsl", &blended[skin][back][i], &blendedDesc[skin][back][i], "VSMain", "PSMain", kBlendDefines[skin][i]});
        const Reload others[] = {
            {"Forward.hlsl", &outline, &outlineDesc, "VSOutline", "PSOutline", ""},
            {"Forward.hlsl", &magic, &magicDesc, "VSMain", "PSMagic", "LIGHTING_MODEL=1"},
            {"Forward.hlsl", &outlineSkin, &outlineSkinDesc, "VSOutline", "PSOutline", "SKINNED=1"},
            {"Forward.hlsl", &shadowPipeline, &shadowDesc, "VSShadow", "PSShadow", ""},
            {"Forward.hlsl", &shadowSkin, &shadowSkinDesc, "VSShadow", "PSShadow", "SKINNED=1"},
            {"Forward.hlsl", &sky, &skyDesc, "VSSky", "PSSky", ""},
            {"Particle.hlsl", &particles, &particleDesc, "VSMain", "PSMain", ""},
            {"ParticleLook.hlsl", &lookShaders[0]->pipeline[0], &lookShaders[0]->desc[0], "VSLook", "PSLook", ""},
            {"ParticleLook.hlsl", &lookShaders[0]->pipeline[1], &lookShaders[0]->desc[1], "VSLook", "PSLook", ""},
            {"ParticleLook.hlsl", &lookShaders[0]->pipeline[2], &lookShaders[0]->desc[2], "VSGpu", "PSLook", ""},
            {"ParticleLook.hlsl", &lookShaders[0]->pipeline[3], &lookShaders[0]->desc[3], "VSGpu", "PSLook", ""},
            {"Sprite.hlsl", &sprites, &spriteDesc, "VSMain", "PSMain", ""},
            {"Decal.hlsl", &decalPipe, &decalDesc, "VSMain", "PSMain", ""},
            {"Ssao.hlsl", &ssaoAo, &ssaoAoDesc, "VSMain", "PSAo", ""},
            {"Ssao.hlsl", &ssaoGtao, &ssaoGtaoDesc, "VSMain", "PSGtao", ""},
            {"Fog.hlsl", &fogApply, &fogApplyDesc, "VSMain", "PSApply", ""},
            {"MotionBlur.hlsl", &mbPipe, &mbDesc, "VSMain", "PSBlur", ""},
            {"Dof.hlsl", &dofCoc, &dofCocDesc, "VSMain", "PSCoc", ""},
            {"Forward.hlsl", &giSurface, &giSurfaceDesc, "VSMain", "PSGiSurface", ""},
            {"Dof.hlsl", &dofGather, &dofGatherDesc, "VSMain", "PSGather", ""},
            {"Taa.hlsl", &taaVelocity, &taaVelocityDesc, "VSMain", "PSVelocity", ""},
            {"Forward.hlsl", &velObj, &velObjDesc, "VSVelocity", "PSVelocityObj", ""},
            {"Forward.hlsl", &velObjSkin, &velObjSkinDesc, "VSVelocity", "PSVelocityObj", "SKINNED=1"},
            {"Forward.hlsl", &ssrNormal, &ssrNormalDesc, "VSMain", "PSNormal", ""},
            {"Forward.hlsl", &ssrNormalSkin, &ssrNormalSkinDesc, "VSMain", "PSNormal", "SKINNED=1"},
            {"Ssr.hlsl", &ssrMarch, &ssrMarchDesc, "VSMain", "PSMarch", ""},
            {"Ssr.hlsl", &ssrComposite, &ssrCompositeDesc, "VSMain", "PSComposite", ""},
            {"Ssgi.hlsl", &ssgiDepth, &ssgiDepthDesc, "VSMain", "PSDepth", ""},
            {"Ssgi.hlsl", &ssgiTrace, &ssgiTraceDesc, "VSMain", "PSTrace", ""},
            {"Ssgi.hlsl", &ssgiGather, &ssgiGatherDesc, "VSMain", "PSGather", ""},
            {"Ssgi.hlsl", &ssgiTemporal, &ssgiTemporalDesc, "VSMain", "PSTemporal", ""},
            {"Ssgi.hlsl", &ssgiFilter, &ssgiFilterDesc, "VSMain", "PSFilter", ""},
            {"Ssgi.hlsl", &ssgiComposite, &ssgiCompositeDesc, "VSMain", "PSComposite", ""},
            {"Taa.hlsl", &taaResolve, &taaResolveDesc, "VSMain", "PSResolve", ""},
            {"Taa.hlsl", &taaUpscale, &taaUpscaleDesc, "VSMain", "PSUpscale", ""},
            {"Ssao.hlsl", &ssaoBlur, &ssaoBlurDesc, "VSMain", "PSBlur", ""},
            {"Ssao.hlsl", &ssaoComposite, &ssaoCompositeDesc, "VSMain", "PSComposite", ""},
            {"Shafts.hlsl", &shaftMarch, &shaftMarchDesc, "VSMain", "PSMarch", ""},
            {"Shafts.hlsl", &shaftComposite, &shaftCompositeDesc, "VSMain", "PSComposite", ""},
            {"Outline.hlsl", &edgePipe, &edgeDesc, "VSMain", "PSMain", ""},
            {"ContactShadows.hlsl", &contactPipe, &contactDesc, "VSMain", "PSMain", ""},
            {"ContactShadows.hlsl", &contactHalf, &contactHalfDesc, "VSMain", "PSHalf", ""},
            {"Ui.hlsl", &ui, &uiDesc, "VSMain", "PSMain", ""},
            {"Ui.hlsl", &uiInvert, &uiInvertDesc, "VSMain", "PSMain", ""},
            {"Ui.hlsl", &uiAdd, &uiAddDesc, "VSMain", "PSMain", ""},
            {"Ui.hlsl", &uiMultiply, &uiMultiplyDesc, "VSMain", "PSMain", ""},
            {"Ui.hlsl", &uiScreen, &uiScreenDesc, "VSMain", "PSMain", ""},
            {"UiBlur.hlsl", &uiHalf, &uiHalfDesc, "VSMain", "PSHalf", ""},
            {"UiBlur.hlsl", &uiBlur, &uiBlurDesc, "VSMain", "PSBlur", ""},
            {"Post.hlsl", &bloomDown, &bloomDownDesc, "VSMain", "PSBloomDown", ""},
            {"Post.hlsl", &bloomUp, &bloomUpDesc, "VSMain", "PSBloomUp", ""},
            {"Post.hlsl", &uber, &uberDesc, "VSMain", "PSUber", ""},
            {"Display.hlsl", &encode, &encodeDesc, "VSMain", "PSMain", ""},
        };
        reloads.insert(reloads.end(), std::begin(others), std::end(others));
#if MKRENDER_DEBUG_VIEWS
        if (debugViews) {
            reloads.push_back({"Forward.hlsl", &forwardDebug, &forwardDebugDesc, "VSMain", "PSMain", "LIGHTING_MODEL=0 -D DEBUG_VIEWS=1"});
            reloads.push_back({"Forward.hlsl", &forwardDebugSkin, &forwardDebugSkinDesc, "VSMain", "PSMain", "LIGHTING_MODEL=0 -D DEBUG_VIEWS=1 -D SKINNED=1"});
        }
#endif
        for (const Reload& r : reloads) {
            const bool viewModeSource = r.desc == &forwardDesc[0] || r.desc == &forwardSkinDesc[0];
            shaderReloadAdd(r.file, r.vs, r.ps, r.defines, [this, r, viewModeSource](const mkrhi::ShaderCode& vs, const mkrhi::ShaderCode& ps) {
                r.desc->vs = vs;
                r.desc->ps = ps;
                if (!gpuLooks && (r.desc == &lookShaders[0]->desc[2] || r.desc == &lookShaders[0]->desc[3])) return true; // built later, from the desc
                const bool ok = device.recreatePipeline(*r.pipeline, *r.desc);
                if (ok && viewModeSource) recreateViewModePipelines();
                return ok;
            });
        }
    }

    void beginPass(GpuPass pass) {
        endPass();
        if (view > 0 && pass != GpuPass::Ui) return; // a timer is written once per frame: the passes' times are the first view's
        openPass = static_cast<i32>(pass);
        device.cmd().beginTimer(static_cast<u32>(pass));
    }
    void endPass() {
        if (openPass >= 0) device.cmd().endTimer(static_cast<u32>(openPass));
        openPass = -1;
    }

    // Copies pending atlas regions into this frame's upload ring (next frame if there's no room). Up to kTextureBytesPerFrame of
    // them: the frame's own data (materials, instances, lights) comes out of the same ring after this, and would find it full
    void flushUploads() {
        if (textureUploadFrame != frameSerial) textureUploadFrame = frameSerial, textureUploadBytes = 0;
        mkrhi::CommandList& cmd = device.cmd();
        size_t done = 0;
        for (; done < uploads.size(); ++done) {
            const TextureUpload& u = uploads[done];
            const u32 pitch = device.copyPitch(u.w, u.bpp);
            const u64 bytes = static_cast<u64>(pitch) * u.h;
            if (textureUploadBytes && textureUploadBytes + bytes > kTextureBytesPerFrame) break; // the first always goes
            u64 offset = 0;
            u8* dst = device.allocUpload(bytes, device.copyAlignment(), &offset);
            if (!dst) break;
            textureUploadBytes += bytes;
            for (u32 row = 0; row < u.h; ++row)
                std::memcpy(dst + static_cast<size_t>(row) * pitch, u.pixels.data() + static_cast<size_t>(row) * u.w * u.bpp,
                            static_cast<size_t>(u.w) * u.bpp);
            cmd.textureBarrier(u.texture, mkrhi::TextureState::ShaderRead, mkrhi::TextureState::CopyDst);
            cmd.copyToTexture(u.texture, u.x, u.y, u.w, u.h, offset, pitch);
            cmd.textureBarrier(u.texture, mkrhi::TextureState::CopyDst, mkrhi::TextureState::ShaderRead);
        }
        uploads.erase(uploads.begin(), uploads.begin() + static_cast<std::ptrdiff_t>(done));
    }

    mkrhi::Pipeline& scenePipeline(bool skinned = false, bool twoSided = false) {
#if MKRENDER_DEBUG_VIEWS
        if (debugView >= DebugView::BaseColor) return skinned ? forwardDebugSkin : forwardDebug;
#endif
        if (twoSided && debugView == DebugView::None) return skinned ? forwardTwoSkin[static_cast<u32>(lighting)] : forwardTwo[static_cast<u32>(lighting)];
        if (skinned)
            return debugView == DebugView::Wireframe ? wireSkin
                   : debugView == DebugView::Overdraw ? overdrawSkin
                   : debugView == DebugView::None     ? forwardSkin[static_cast<u32>(lighting)]
                                                      : forwardSkin[0];
        return debugView == DebugView::Wireframe ? forwardWire
               : debugView == DebugView::Overdraw ? forwardOverdraw
               : debugView == DebugView::None     ? forward[static_cast<u32>(lighting)]
                                                  : forward[0]; // view modes use colors independent of lighting (inside the PBR shader)
    }
    // The variant that draws a mesh, kLookCount = the normal one. View modes have shaders of their own
    u32 lookOf(const GpuMesh& mesh) const {
        if (debugView != DebugView::None || static_cast<u32>(lighting) >= kLookModelCount) return kLookCount;
        return mesh.toon ? kLookMToon : mesh.plain ? plainLook() : kLookCount;
    }
    u32 plainLook() const {
        for (const PlainFrame& f : plainFrames)
            if (f.offset == frameOffset) return f.look;
        return kLookCount;
    }
    bool buildSurface(SurfaceShader& s, const mkrhi::ShaderCode (&ps)[kLightingModelCount], const SurfaceVertexCode* vertex, bool create) {
        const auto copy = [](const mkrhi::ShaderCode& from, std::vector<u8>& to) {
            if (!from.data || !from.size) return false;
            const u8* bytes = static_cast<const u8*>(from.data);
            to.assign(bytes, bytes + from.size);
            return true;
        };
        std::vector<u8> code[kLightingModelCount], vs[3][2];
        for (u32 i = 0; i < kLightingModelCount; ++i)
            if (!copy(ps[i], code[i])) return false;
        for (u32 skin = 0; vertex && skin < 2; ++skin)
            if (!copy(vertex->main[skin], vs[0][skin]) || !copy(vertex->outline[skin], vs[1][skin]) || !copy(vertex->velocity[skin], vs[2][skin]))
                return false;
        bool ok = true;
        const auto make = [this, &ok, create](mkrhi::Pipeline& pipeline, const mkrhi::PipelineDesc& d) {
            if (create || !pipeline) ok &= static_cast<bool>(pipeline = device.createPipeline(d));
            else ok &= device.recreatePipeline(pipeline, d);
        };
        const auto shader = [](const std::vector<u8>& v) { return mkrhi::ShaderCode{v.data(), v.size()}; };
        for (u32 i = 0; i < kLightingModelCount; ++i) {
            const mkrhi::PipelineDesc* base[2][2] = {{&forwardDesc[i], &forwardTwoDesc[i]}, {&forwardSkinDesc[i], &forwardTwoSkinDesc[i]}};
            for (u32 skin = 0; skin < 2; ++skin) {
                for (u32 two = 0; two < 2; ++two) {
                    mkrhi::PipelineDesc d = *base[skin][two];
                    d.ps = shader(code[i]);
                    if (vertex) d.vs = shader(vs[0][skin]);
                    make(s.pipeline[skin][two][i], d);
                    s.desc[skin][two][i] = d;
                }
            }
        }
        if (vertex) {
            const mkrhi::PipelineDesc* outlineBase[2] = {&outlineDesc, &outlineSkinDesc};
            const mkrhi::PipelineDesc* shadowBase[2] = {&shadowDesc, &shadowSkinDesc};
            const mkrhi::PipelineDesc* velocityBase[2] = {&velObjDesc, &velObjSkinDesc};
            for (u32 skin = 0; skin < 2; ++skin) {
                s.outlineDesc[skin] = *outlineBase[skin], s.outlineDesc[skin].vs = shader(vs[1][skin]);
                s.shadowDesc[skin] = *shadowBase[skin], s.shadowDesc[skin].vs = shader(vs[0][skin]);
                s.velocityDesc[skin] = *velocityBase[skin], s.velocityDesc[skin].vs = shader(vs[2][skin]);
                make(s.outline[skin], s.outlineDesc[skin]);
                make(s.shadow[skin], s.shadowDesc[skin]);
                make(s.velocity[skin], s.velocityDesc[skin]);
            }
            s.normalDesc = ssrNormalDesc, s.normalDesc.vs = shader(vs[0][0]);
            make(s.normal, s.normalDesc);
        }
        // Moving keeps the buffers the descs point at
        for (u32 i = 0; i < kLightingModelCount; ++i) s.code[i] = std::move(code[i]);
        for (u32 k = 0; k < 3; ++k)
            for (u32 skin = 0; skin < 2; ++skin) s.vsCode[k][skin] = std::move(vs[k][skin]);
        s.vertex = vertex && ok;
        s.maxOffset = s.vertex ? std::max(vertex->maxOffset, 0.0f) : 0.0f;
        sunShadowKey = localShadowKey = 0; // cached shadow maps may show the old shape
        vsm.invalidate();
        return ok;
    }
    bool surfaceMoves(u32 id) const { return id && id <= surfaces.size() && surfaces[id - 1]->vertex; }
    // The material flag that makes the other draws leave a moving surface's materials to it
    void flagSurfaceVertex(MaterialGpu& mat) const {
        mat.features = surfaceMoves(mat.features >> 16) ? mat.features | kMaterialSurfaceVertex : mat.features & ~kMaterialSurfaceVertex;
    }
    // Once more per vertex moving surface in the mesh, for one pass; false = the mesh has none (the pipeline is unchanged)
    template <class PipelineOf> bool drawMoved(const GpuMesh& mesh, ForwardPush push, u32 count, PipelineOf&& pipelineOf) {
        if (surfaces.empty()) return false;
        movedIds.clear();
        for (u16 i : mesh.materials) {
            const u32 id = materials[i].features >> 16;
            if (surfaceMoves(id) && std::find(movedIds.begin(), movedIds.end(), id) == movedIds.end()) movedIds.push_back(id);
        }
        mkrhi::CommandList& cmd = device.cmd();
        for (u32 id : movedIds) {
            push.surface = id;
            cmd.setPipeline(pipelineOf(*surfaces[id - 1]));
            cmd.pushConstants(&push, sizeof(push));
            cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
            cmd.setIndexBuffer(mesh.indexBuffer);
            cmd.drawIndexed(mesh.indexCount, count);
            stats.drawCalls += 1;
        }
        return !movedIds.empty();
    }
    void drawMesh(MeshId meshId, const InstanceData* instances, u32 count, u32 paletteOffset, MeshPart part); // drawInstances·drawSkinned
    void drawSeeThrough(const GpuMesh& mesh, const ForwardPush& base, u32 count);
    // PSOutline is one shader for every lighting model: debugView, 0 when outlines are drawn, tells it about Unlit
    ForwardPush outlinePush(ForwardPush push) const {
        push.debugView = lighting == LightingModel::Unlit ? 1u : 0u;
        return push;
    }
    void classify(GpuMesh& mesh) const;

    void warnOverflow(u64 bytes) {
        if (uploadOverflowWarned) return;
        MKRHI_WARN("Upload ring full (%llu bytes requested); raise kUploadBytesPerFrame",
                     static_cast<unsigned long long>(bytes));
        uploadOverflowWarned = true;
    }
};

Renderer::~Renderer() { shutdown(); }

bool Renderer::init(const RendererDesc& desc) {
    m = new Impl();
    m->vsync = desc.vsync;
    m->debugViews = desc.debugViews;
    m->parallelFor = desc.parallelFor;
    m->shaderReloadAdd = desc.shaderReload;
    mkrhi::DeviceDesc deviceDesc;
    deviceDesc.window = desc.window;
    deviceDesc.width = desc.width;
    deviceDesc.height = desc.height;
    deviceDesc.debug = desc.debugLayer;
    deviceDesc.beforeDeviceCreate = desc.beforeDeviceCreate;
    deviceDesc.pipelineCache = desc.pipelineCache;
    if (!m->device.init(deviceDesc)) return false;
    m->device.beginPipelines(); // about seventy: on one core they were nearly all of the start-up time
    m->cullPipeline = m->device.createComputePipeline({{g_LightCullCS, sizeof(g_LightCullCS)}}); // empty where compute is not available
#ifndef MKRHI_BACKEND_WEBGPU // its three storage buffer slots are taken (light clusters, probe volume)
    m->autoExposureCs = m->device.createComputePipeline({{g_AutoExposureCS, sizeof(g_AutoExposureCS)}});
#endif

    // Style presets: all three lighting models + the outline pipeline are built here (once during loading, so no unseen combination appears during play)
    mkrhi::PipelineDesc forward;
    forward.vs = {g_ForwardVS, sizeof(g_ForwardVS)};
    forward.vertexAttributes = {{"POSITION", mkrhi::VertexFormat::Snorm16x4, 0},
                                {"NORMAL", mkrhi::VertexFormat::Snorm16x2, 8},
                                {"COLOR", mkrhi::VertexFormat::Unorm8x4, 12},
                                {"TEXCOORD", mkrhi::VertexFormat::Half2, 16},
                                {"MATERIAL", mkrhi::VertexFormat::Uint16x2, 20}};
    forward.vertexStride = sizeof(GpuVertex);
    forward.target = mkrhi::Target::Scene;
    forward.later = kLaterNormal;
    for (u32 i = 0; i < kLightingModelCount; ++i) {
        m->forwardDesc[i] = forward;
        m->forwardDesc[i].ps = kLightingPS[i];
        m->forward[i] = m->device.createPipeline(m->forwardDesc[i]);
    }
    m->outlineDesc = forward;
    m->outlineDesc.vs = {g_OutlineVS, sizeof(g_OutlineVS)};
    m->outlineDesc.ps = {g_OutlinePS, sizeof(g_OutlinePS)};
    m->outlineDesc.cullFront = true; // only the back faces of the inflated hull: doesn't cover the object in front, remains as a rim around it
    m->outline = m->device.createPipeline(m->outlineDesc);
    m->magicDesc = forward;
    m->magicDesc.ps = {g_ForwardMagicPS, sizeof(g_ForwardMagicPS)};
    m->magicDesc.cullBack = false;
    m->magicDesc.later = kLaterLooks;
    m->magicDesc.premultipliedBlend = true;
    m->magicDesc.depthWrite = false;
    m->magic = m->device.createPipeline(m->magicDesc);
    const mkrhi::ShaderCode blendedPS[kLightingModelCount] = {{g_ForwardBlendPbrPS, sizeof(g_ForwardBlendPbrPS)},
                                                              {g_ForwardBlendToonPS, sizeof(g_ForwardBlendToonPS)},
                                                              {g_ForwardBlendUnlitPS, sizeof(g_ForwardBlendUnlitPS)}};
    for (u32 skin = 0; skin < 2; ++skin)
        for (u32 back = 0; back < 2; ++back)
            for (u32 i = 0; i < kLightingModelCount; ++i) {
                mkrhi::PipelineDesc d = m->magicDesc;
                d.ps = blendedPS[i];
                d.cullBack = !back;
                d.cullFront = back;
                d.depthEqual = true;
                if (skin) d = skinnedDesc(d, {g_ForwardSkinVS, sizeof(g_ForwardSkinVS)});
                m->blended[skin][back][i] = m->device.createPipeline(d);
                m->blendedDesc[skin][back][i] = d;
            }
    if (m->debugViews) {
        m->forwardWire = m->device.createPipeline(m->wireDesc());
        m->forwardOverdraw = m->device.createPipeline(m->overdrawDesc());
#if MKRENDER_DEBUG_VIEWS
        m->forwardDebugDesc = m->forwardDesc[0];
        m->forwardDebugDesc.later = kLaterViews;
        m->forwardDebugDesc.ps = {g_ForwardDebugPS, sizeof(g_ForwardDebugPS)};
        m->forwardDebug = m->device.createPipeline(m->forwardDebugDesc);
#endif
    }

    mkrhi::PipelineDesc ui;
    ui.vs = {g_UiVS, sizeof(g_UiVS)};
    ui.ps = {g_UiPS, sizeof(g_UiPS)};
    ui.target = mkrhi::Target::Overlay;
    ui.cullBack = false;
    ui.premultipliedBlend = true; // premultiplied alpha
    m->ui = m->device.createPipeline(ui);
    m->uiDesc = ui;
    ui.premultipliedBlend = false;
    ui.invertBlend = true;
    m->uiInvert = m->device.createPipeline(ui);
    m->uiInvertDesc = ui;
    ui.invertBlend = false;
    ui.additiveBlend = true;
    m->uiAdd = m->device.createPipeline(ui);
    m->uiAddDesc = ui;
    ui.additiveBlend = false;
    ui.multiplyBlend = true;
    m->uiMultiply = m->device.createPipeline(ui);
    m->uiMultiplyDesc = ui;
    ui.multiplyBlend = false;
    ui.screenBlend = true;
    m->uiScreen = m->device.createPipeline(ui);
    m->uiScreenDesc = ui;
    m->uiHalfDesc.vs = m->uiBlurDesc.vs = {g_UiBlurVS, sizeof(g_UiBlurVS)};
    m->uiHalfDesc.ps = {g_UiHalfPS, sizeof(g_UiHalfPS)}, m->uiBlurDesc.ps = {g_UiBlurPS, sizeof(g_UiBlurPS)};
    m->uiHalfDesc.target = m->uiBlurDesc.target = mkrhi::Target::Overlay;
    m->uiHalfDesc.cullBack = m->uiBlurDesc.cullBack = false;
    m->uiHalf = m->device.createPipeline(m->uiHalfDesc), m->uiBlur = m->device.createPipeline(m->uiBlurDesc);
    mkrhi::PipelineDesc sky;
    sky.vs = {g_SkyVS, sizeof(g_SkyVS)};
    sky.ps = {g_SkyPS, sizeof(g_SkyPS)};
    sky.target = mkrhi::Target::Scene;
    sky.cullBack = false;
    sky.depthTest = false; // drawn first and covered by 3D (no depth writes either)
    m->skyDesc = sky;
    m->sky = m->device.createPipeline(sky);
    mkrhi::PipelineDesc shadow = forward; // shadows: same vertex format, depth only (only alpha mask/dissolve discard in the pixel shader)
    shadow.vs = {g_ShadowVS, sizeof(g_ShadowVS)};
    shadow.ps = {g_ShadowPS, sizeof(g_ShadowPS)};
    shadow.target = mkrhi::Target::Shadow;
    shadow.later = 0;
    shadow.cullBack = false; // double-sided: thin objects and open models cast shadows without gaps (normal offset prevents light leaks)
    m->shadowDesc = shadow;
    m->shadowPipeline = m->device.createPipeline(shadow);
    const mkrhi::ShaderCode skinVS{g_ForwardSkinVS, sizeof(g_ForwardSkinVS)};
    for (u32 i = 0; i < kLightingModelCount; ++i) {
        m->forwardSkinDesc[i] = skinnedDesc(m->forwardDesc[i], skinVS);
        m->forwardSkin[i] = m->device.createPipeline(m->forwardSkinDesc[i]);
        m->forwardTwoDesc[i] = m->forwardDesc[i];
        m->forwardTwoDesc[i].cullBack = false;
        m->forwardTwo[i] = m->device.createPipeline(m->forwardTwoDesc[i]);
        m->forwardTwoSkinDesc[i] = m->forwardSkinDesc[i];
        m->forwardTwoSkinDesc[i].cullBack = false;
        m->forwardTwoSkin[i] = m->device.createPipeline(m->forwardTwoSkinDesc[i]);
        if (i >= kLookModelCount) continue;
        const mkrhi::PipelineDesc* base[2][2] = {{&m->forwardDesc[i], &m->forwardTwoDesc[i]}, {&m->forwardSkinDesc[i], &m->forwardTwoSkinDesc[i]}};
        for (u32 skin = 0; skin < 2; ++skin)
            for (u32 two = 0; two < 2; ++two)
                for (u32 look = 0; look < kLookCount; ++look) {
                    mkrhi::PipelineDesc& d = m->forwardLookDesc[look][skin][two][i] = *base[skin][two];
                    d.ps = kLookPS[look][i];
                    d.later = look == kLookPlain ? 0 : look == kLookPlainGi ? kLaterNormal : kLaterLooks;
                    if (look == kLookPlainGi) continue; // buildGi
                    m->forwardLook[look][skin][two][i] = m->device.createPipeline(d);
                }
    }
    m->outlineSkinDesc = skinnedDesc(m->outlineDesc, {g_OutlineSkinVS, sizeof(g_OutlineSkinVS)});
    m->outlineSkin = m->device.createPipeline(m->outlineSkinDesc);
    m->shadowSkinDesc = skinnedDesc(m->shadowDesc, {g_ShadowSkinVS, sizeof(g_ShadowSkinVS)});
    m->shadowSkin = m->device.createPipeline(m->shadowSkinDesc);
    if (m->debugViews) {
        m->wireSkin = m->device.createPipeline(skinnedDesc(m->wireDesc(), skinVS));
        m->overdrawSkin = m->device.createPipeline(skinnedDesc(m->overdrawDesc(), skinVS));
#if MKRENDER_DEBUG_VIEWS
        m->forwardDebugSkinDesc = skinnedDesc(m->forwardDebugDesc, skinVS);
        m->forwardDebugSkin = m->device.createPipeline(m->forwardDebugSkinDesc);
#endif
    }
    mkrhi::PipelineDesc particles;
    particles.vs = {g_ParticleVS, sizeof(g_ParticleVS)};
    particles.ps = {g_ParticlePS, sizeof(g_ParticlePS)};
    particles.target = mkrhi::Target::Scene;
    particles.cullBack = false;
    particles.premultipliedBlend = true; // additive particles output alpha 0
    particles.depthWrite = false;
    m->particleDesc = particles;
    m->particles = m->device.createPipeline(particles);
    m->lookShaders.push_back(std::make_unique<Impl::LookShader>());
    m->buildLook(*m->lookShaders[0], {g_ParticleLookPS, sizeof(g_ParticleLookPS)});
    mkrhi::PipelineDesc sprites = particles; // same state: scene target, both faces, premultiplied blend, depth test without writes
    sprites.vs = {g_SpriteVS, sizeof(g_SpriteVS)};
    sprites.ps = {g_SpritePS, sizeof(g_SpritePS)};
    m->spriteDesc = sprites;
    m->sprites = m->device.createPipeline(sprites);
    mkrhi::PipelineDesc decals = particles; // scene target, premultiplied blend, no depth writes; it draws only the far faces and reads the depth itself
    decals.vs = {g_DecalVS, sizeof(g_DecalVS)};
    decals.ps = {g_DecalPS, sizeof(g_DecalPS)};
    decals.cullBack = true;
    decals.depthTest = false;
    m->decalDesc = decals;
    m->decalPipe = m->device.createPipeline(decals);
    // Ambient occlusion: fullscreen triangle; the first two draw into HDR targets, the composite multiplies into the scene (black with alpha, premultiplied)
    mkrhi::PipelineDesc ao = particles;
    ao.vs = {g_SsaoVS, sizeof(g_SsaoVS)};
    ao.cullBack = false;
    ao.depthTest = false;
    ao.depthWrite = false;
    ao.premultipliedBlend = false;
    ao.target = mkrhi::Target::Hdr;
    ao.later = kLaterPost;
    ao.ps = {g_SsaoAoPS, sizeof(g_SsaoAoPS)};
    m->ssaoAoDesc = ao;
    ao.ps = {g_SsaoGtaoPS, sizeof(g_SsaoGtaoPS)};
    m->ssaoGtaoDesc = ao;
    ao.ps = {g_SsaoBlurPS, sizeof(g_SsaoBlurPS)};
    m->ssaoBlurDesc = ao;
    ao.target = mkrhi::Target::Scene;
    ao.premultipliedBlend = true;
    ao.ps = {g_SsaoCompositePS, sizeof(g_SsaoCompositePS)};
    m->ssaoCompositeDesc = ao;
    m->ssaoAo = m->device.createPipeline(m->ssaoAoDesc);
    m->ssaoGtao = m->device.createPipeline(m->ssaoGtaoDesc);
    m->ssaoBlur = m->device.createPipeline(m->ssaoBlurDesc);
    m->ssaoComposite = m->device.createPipeline(m->ssaoCompositeDesc);
    // Light shafts: the march writes an HDR target, the composite adds into the scene (premultiplied blend with alpha 0)
    ao.vs = {g_ShaftVS, sizeof(g_ShaftVS)};
    ao.target = mkrhi::Target::Hdr;
    ao.premultipliedBlend = false;
    ao.ps = {g_ShaftMarchPS, sizeof(g_ShaftMarchPS)};
    m->shaftMarchDesc = ao;
    ao.target = mkrhi::Target::Scene;
    ao.premultipliedBlend = true;
    ao.ps = {g_ShaftCompositePS, sizeof(g_ShaftCompositePS)};
    m->shaftCompositeDesc = ao;
    m->shaftMarch = m->device.createPipeline(m->shaftMarchDesc);
    m->shaftComposite = m->device.createPipeline(m->shaftCompositeDesc);
    // Volumetric fog: the apply draw blends (scatter, 1 - transmittance) over the scene (premultiplied); the march is a compute pass (none where compute is not available)
    ao.vs = {g_FogVS, sizeof(g_FogVS)};
    ao.ps = {g_FogApplyPS, sizeof(g_FogApplyPS)};
    m->fogApplyDesc = ao;
    m->fogApply = m->device.createPipeline(m->fogApplyDesc);
    m->fogCs = m->device.createComputePipeline({{g_FogCS, sizeof(g_FogCS)}});
    m->giSurfaceDesc = m->forwardDesc[0];
    m->giSurfaceDesc.ps = {g_GiSurfacePS, sizeof(g_GiSurfacePS)};
    m->giSurfaceDesc.cullBack = false; // a probe that sees back faces is inside something
    // Edge outline: one draw into the scene (premultiplied ink)
    ao.vs = {g_EdgeOutlineVS, sizeof(g_EdgeOutlineVS)};
    ao.ps = {g_EdgeOutlinePS, sizeof(g_EdgeOutlinePS)};
    m->edgeDesc = ao;
    m->edgePipe = m->device.createPipeline(m->edgeDesc);
    // Contact shadows: one draw into the scene (premultiplied (0, 0, 0, a) darkens)
    ao.vs = {g_ContactShadowsVS, sizeof(g_ContactShadowsVS)};
    ao.ps = {g_ContactShadowsPS, sizeof(g_ContactShadowsPS)};
    m->contactDesc = ao;
    m->contactPipe = m->device.createPipeline(m->contactDesc);
    ao = m->ssaoAoDesc; // motion blur: one fullscreen draw into an HDR target
    ao.vs = {g_MotionBlurVS, sizeof(g_MotionBlurVS)};
    ao.ps = {g_MotionBlurPS, sizeof(g_MotionBlurPS)};
    m->mbDesc = ao;
    m->mbPipe = m->device.createPipeline(m->mbDesc);
    ao = m->ssaoAoDesc; // depth of field: two fullscreen draws into HDR targets
    ao.vs = {g_DofVS, sizeof(g_DofVS)};
    ao.ps = {g_DofCocPS, sizeof(g_DofCocPS)};
    m->dofCocDesc = ao;
    ao.ps = {g_DofGatherPS, sizeof(g_DofGatherPS)};
    m->dofGatherDesc = ao;
    m->dofCoc = m->device.createPipeline(m->dofCocDesc);
    m->dofGather = m->device.createPipeline(m->dofGatherDesc);
    ao = m->ssaoAoDesc; // TAA: two fullscreen draws into HDR targets
    ao.vs = {g_TaaVS, sizeof(g_TaaVS)};
    ao.ps = {g_TaaVelocityPS, sizeof(g_TaaVelocityPS)};
    m->taaVelocityDesc = ao;
    ao.ps = {g_TaaResolvePS, sizeof(g_TaaResolvePS)};
    m->taaResolveDesc = ao;
    ao.ps = {g_TaaUpscalePS, sizeof(g_TaaUpscalePS)};
    m->taaUpscaleDesc = ao;
    m->taaVelocity = m->device.createPipeline(m->taaVelocityDesc);
    m->velObjDesc = m->ssaoAoDesc; // moving instances into the velocity target: the scene's vertex layout, no depth (PSVelocityObj tests against the scene depth itself)
    m->velObjDesc.vs = {g_VelocityVS, sizeof(g_VelocityVS)};
    m->velObjDesc.ps = {g_VelocityObjPS, sizeof(g_VelocityObjPS)};
    m->velObjDesc.vertexAttributes = m->forwardDesc[0].vertexAttributes;
    m->velObjDesc.vertexStride = sizeof(GpuVertex);
    m->velObjDesc.cullBack = true;
    m->velObj = m->device.createPipeline(m->velObjDesc);
    m->velObjSkinDesc = skinnedDesc(m->velObjDesc, {g_VelocitySkinVS, sizeof(g_VelocitySkinVS)});
    m->velObjSkin = m->device.createPipeline(m->velObjSkinDesc);
    m->ssrNormalDesc = m->velObjDesc; // SSR: the scene's vertex shader into an 8 bit target (back faces are dropped by the pixel shader, double sided materials keep theirs)
    m->ssrNormalDesc.vs = {g_ForwardVS, sizeof(g_ForwardVS)};
    m->ssrNormalDesc.ps = {g_NormalPS, sizeof(g_NormalPS)};
    m->ssrNormalDesc.target = mkrhi::Target::Overlay;
    m->ssrNormalDesc.cullBack = false;
    m->ssrNormal = m->device.createPipeline(m->ssrNormalDesc);
    m->ssrNormalSkinDesc = skinnedDesc(m->ssrNormalDesc, skinVS);
    m->ssrNormalSkin = m->device.createPipeline(m->ssrNormalSkinDesc);
    ao = m->ssaoAoDesc;
    ao.vs = {g_SsrVS, sizeof(g_SsrVS)};
    ao.ps = {g_SsrMarchPS, sizeof(g_SsrMarchPS)};
    ao.target = mkrhi::Target::Overlay;
    m->ssrMarchDesc = ao;
    m->ssrMarch = m->device.createPipeline(m->ssrMarchDesc);
    ao.ps = {g_SsrCompositePS, sizeof(g_SsrCompositePS)};
    ao.target = mkrhi::Target::Hdr;
    m->ssrCompositeDesc = ao;
    m->ssrComposite = m->device.createPipeline(m->ssrCompositeDesc);
#ifndef MKRHI_BACKEND_WEBGPU // its passes read more render targets at once than WebGPU binds (CommandList::useTextures)
    {
        const auto make = [&](mkrhi::Pipeline& pipeline, mkrhi::PipelineDesc& desc, const mkrhi::PipelineDesc& base, mkrhi::ShaderCode ps) {
            desc = base;
            desc.vs = {g_SsgiVS, sizeof(g_SsgiVS)};
            desc.ps = ps;
            pipeline = m->device.createPipeline(desc);
        };
        make(m->ssgiDepth, m->ssgiDepthDesc, m->ssrMarchDesc, {g_SsgiDepthPS, sizeof(g_SsgiDepthPS)});
        make(m->ssgiTrace, m->ssgiTraceDesc, m->ssrMarchDesc, {g_SsgiTracePS, sizeof(g_SsgiTracePS)});
        make(m->ssgiGather, m->ssgiGatherDesc, m->ssaoAoDesc, {g_SsgiGatherPS, sizeof(g_SsgiGatherPS)});
        make(m->ssgiTemporal, m->ssgiTemporalDesc, m->ssaoAoDesc, {g_SsgiTemporalPS, sizeof(g_SsgiTemporalPS)});
        make(m->ssgiFilter, m->ssgiFilterDesc, m->ssaoAoDesc, {g_SsgiFilterPS, sizeof(g_SsgiFilterPS)});
        make(m->ssgiComposite, m->ssgiCompositeDesc, m->ssaoAoDesc, {g_SsgiCompositePS, sizeof(g_SsgiCompositePS)});
    }
#endif
    m->taaResolve = m->device.createPipeline(m->taaResolveDesc);
    m->taaUpscale = m->device.createPipeline(m->taaUpscaleDesc);
    ao = m->ssaoAoDesc; // the half resolution march draws into an HDR target like the AO
    ao.vs = {g_ContactShadowsVS, sizeof(g_ContactShadowsVS)};
    ao.ps = {g_ContactShadowsHalfPS, sizeof(g_ContactShadowsHalfPS)};
    m->contactHalfDesc = ao;
    m->contactHalf = m->device.createPipeline(m->contactHalfDesc);
    // Post: fullscreen triangle (no vertex buffer/depth). The bloom chain is HDR, the uber pass targets the back buffer/Ldr targets
    mkrhi::PipelineDesc post;
    post.vs = {g_PostVS, sizeof(g_PostVS)};
    post.cullBack = false;
    post.depthTest = false;
    post.target = mkrhi::Target::Hdr;
    m->bloomDownDesc = post;
    m->bloomDownDesc.ps = {g_BloomDownPS, sizeof(g_BloomDownPS)};
    m->bloomUpDesc = post;
    m->bloomUpDesc.ps = {g_BloomUpPS, sizeof(g_BloomUpPS)};
    m->bloomUpDesc.additiveBlend = true; // stacks on top of the value that came down at that step
    m->uberDesc = post;
    m->uberDesc.ps = {g_UberPS, sizeof(g_UberPS)};
    m->uberDesc.target = mkrhi::Target::Overlay;
    m->bloomDown = m->device.createPipeline(m->bloomDownDesc);
    m->bloomUp = m->device.createPipeline(m->bloomUpDesc);
    m->uber = m->device.createPipeline(m->uberDesc);
    m->device.endPipelines();
    m->encodeDesc = post;
    m->encodeDesc.vs = {g_DisplayVS, sizeof(g_DisplayVS)};
    m->encodeDesc.ps = {g_DisplayPS, sizeof(g_DisplayPS)};
    m->encodeDesc.target = mkrhi::Target::Present; // built at the first HDR frame
    m->addShaderReloads();

    createMaterial({}); // index 0: default white (meshes without material, boxes)
    std::vector<f32> identity(static_cast<size_t>(kLutSize) * kLutSize * kLutSize * 3);
    for (u32 i = 0; i < kLutSize * kLutSize * kLutSize; ++i) {
        identity[i * 3 + 0] = static_cast<f32>(i % kLutSize) / (kLutSize - 1);
        identity[i * 3 + 1] = static_cast<f32>(i / kLutSize % kLutSize) / (kLutSize - 1);
        identity[i * 3 + 2] = static_cast<f32>(i / (kLutSize * kLutSize)) / (kLutSize - 1);
    }
    createLut(identity.data()); // index 0: identity (for color blindness correction only)
    m->uiAtlas[0][0] = m->device.createTexture(kUiAtlasSize, kUiAtlasSize, mkrhi::Format::R8Unorm);
    m->uiAtlas[1][0] = m->device.createTexture(kUiAtlasSize, kUiAtlasSize, mkrhi::Format::Rgba8Unorm);
    m->toonRamp = m->device.createTexture(kToonRampWidth, 1, mkrhi::Format::Rgba8Unorm);
    setToonRamp(nullptr);
    return true;
}

void Renderer::setShadows(const ShadowSettings& shadows) {
    if (!m) return;
    m->shadowSettings = shadows;
    m->shadowSettings.cascades = std::clamp<u32>(shadows.cascades, 1, kMaxShadowCascades);
    m->shadowSettings.cascadeBlend = std::clamp(shadows.cascadeBlend, 0.0f, 0.5f);
    m->shadowSettings.splitLambda = std::clamp(shadows.splitLambda, 0.0f, 1.0f);
    m->shadowSettings.size = std::clamp<u32>(shadows.size, 512, 4096);
    m->shadowSettings.distance = std::max(shadows.distance, 1.0f);
}

const ShadowSettings& Renderer::shadows() const {
    static const ShadowSettings none{};
    return m ? m->shadowSettings : none;
}

void Renderer::setLightsPerObject(u32 count) {
    if (m) m->lightsPerObject = std::clamp<u32>(count, 1, kMaxLightsPerObject);
}

void Renderer::setForwardPlus(const ForwardPlusSettings& settings) {
    if (!m) return;
    m->forwardPlus = settings;
    m->forwardPlus.maxPerCluster = std::clamp(settings.maxPerCluster, 4u, 256u);
    m->forwardPlus.maxLights = std::clamp(settings.maxLights, 1u, kMaxForwardPlusLights);
    m->forwardPlus.autoLights = std::max(settings.autoLights, 1u);
}

Renderer::LightStats Renderer::lightStats() const { return m ? m->lightStatsLast : LightStats{}; }

const ForwardPlusSettings& Renderer::forwardPlus() const {
    static const ForwardPlusSettings none{};
    return m ? m->forwardPlus : none;
}

bool Renderer::forwardPlusSupported() const { return m && m->cullPipeline; }
bool Renderer::forwardPlusActive() const { return m && m->fpActive; }

void Renderer::setLightingModel(LightingModel model) {
    if (m && static_cast<u32>(model) < kLightingModelCount) m->lighting = model;
}

void Renderer::setPhysicalShading(bool enabled) {
    if (m) m->physicalShading = enabled;
}
LightingModel Renderer::lightingModel() const { return m ? m->lighting : LightingModel::Pbr; }

void Renderer::setToonRamp(const Image* ramp) {
    if (!m) return;
    Impl::TextureUpload u;
    u.texture = m->toonRamp;
    u.bpp = 4;
    u.x = u.y = 0;
    u.w = kToonRampWidth;
    u.h = 1;
    u.pixels.resize(kToonRampWidth * 4);
    for (u32 x = 0; x < kToonRampWidth; ++x) {
        u8* px = &u.pixels[x * 4];
        if (ramp && ramp->width && ramp->rgba.size() >= static_cast<size_t>(ramp->width) * 4) {
            const u32 sx = std::min(ramp->width - 1, x * ramp->width / kToonRampWidth); // first row, nearest pixel
            std::memcpy(px, &ramp->rgba[sx * 4], 4);
        } else {
            // Engine default 3 steps (sRGB; the shader squares them to linear 0.35 / 0.72 / 1.0): shade → mid → lit
            const f32 t = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kToonRampWidth);
            const u8 v = t < 0.42f ? 151 : t < 0.6f ? 216 : 255;
            px[0] = px[1] = px[2] = v;
            px[3] = 255;
        }
    }
    m->uploads.push_back(std::move(u));
}

void Renderer::shutdown() {
    if (!m) return;
    m->device.shutdown();
    delete m;
    m = nullptr;
}

void Renderer::resize(u32 width, u32 height) {
    if (m) m->device.resize(width, height);
}

bool Renderer::setWindow(void* window, u32 width, u32 height) { return m && m->device.setWindow(window, width, height); }

namespace {
MaterialGpu toGpu(const MaterialData& d) {
    MaterialGpu g{};
    std::memcpy(g.baseColor, d.baseColor, sizeof(g.baseColor));
    std::memcpy(g.emissive, d.emissive, sizeof(g.emissive));
    g.alphaCutoff = d.alphaCutoff;
    g.metallic = d.metallic;
    g.roughness = d.roughness;
    g.normalScale = d.normalScale;
    const u32 textures[4] = {d.baseColorTexture, d.normalTexture, d.metallicRoughnessTexture, d.emissiveTexture};
    std::memcpy(g.textures, textures, sizeof(textures));
    g.features = d.features & ~(kMaterialSurfaceVertex | (d.features & kMaterialTerrain ? kTerrainLayers8 : 0u)); // a host may use the first bit for its own flags (MealKit: noCollide)
    // Without a glow there is nothing magic about it: glass, a veil. With one it stays the magic look, unless the host says otherwise
    if ((d.features & kMaterialBlend) && d.emissive[0] <= 0.0f && d.emissive[1] <= 0.0f && d.emissive[2] <= 0.0f) g.features |= kMaterialLitBlend;
    std::memcpy(g.outlineColor, d.outlineColor, sizeof(g.outlineColor));
    g.outlineWidth = d.outlineWidth;
    std::memcpy(g.rimColor, d.rimColor, sizeof(g.rimColor));
    g.rimStrength = d.rimStrength;
    std::memcpy(g.dissolveColor, d.dissolveColor, sizeof(g.dissolveColor));
    g.dissolveEdge = d.dissolveEdge;
    g.windStrength = d.windStrength;
    g.glowDepth = d.glowDepth;
    g.glowSpeed = d.glowSpeed;
    g.glowFlicker = d.glowFlicker;
    std::memcpy(g.subsurfaceTint, d.subsurfaceTint, sizeof(g.subsurfaceTint));
    g.subsurfaceWrap = d.subsurfaceWrap;
    g.occlusionTexture = d.occlusionTexture;
    g.occlusionStrength = d.occlusionStrength;
    g.clearcoat = d.clearcoat;
    g.clearcoatRoughness = d.clearcoatRoughness;
    std::memcpy(g.shadeColor, d.shadeColor, sizeof(g.shadeColor));
    g.shadingShift = d.shadingShift;
    g.shadingToony = std::clamp(d.shadingToony, 0.0f, 1.0f);
    g.receiveShadow = std::clamp(d.receiveShadow, 0.0f, 1.0f);
    g.giEqualization = std::clamp(d.giEqualization, 0.0f, 1.0f);
    g.shadingShiftTextureScale = d.shadingShiftTextureScale;
    const u32 toonTextures[3] = {d.shadeMultiplyTexture, d.shadingShiftTexture, d.shadingRampTexture};
    std::memcpy(g.toonTextures, toonTextures, sizeof(toonTextures));
    g.outlineWidthMultiplyTexture = d.outlineWidthMultiplyTexture;
    g.outlineWidthMode = d.outlineWidthMode;
    g.outlineLightingMix = std::clamp(d.outlineLightingMix, 0.0f, 1.0f);
    g.outlineSmoothNormals = d.outlineSmoothNormals;
    const auto shines = [](const f32 (&c)[3]) { return c[0] != 0.0f || c[1] != 0.0f || c[2] != 0.0f; };
    g.toonExtras = (d.matcapTexture != kNoTexture && shines(d.matcapColor) ? kToonMatcap : 0u) | (shines(d.parametricRimColor) ? kToonRim : 0u) |
                   (shines(d.hairHighlightColor) ? kToonHair : 0u) | (d.faceShadowTexture != kNoTexture ? kToonFace : 0u);
    std::memcpy(g.matcapColor, d.matcapColor, sizeof(g.matcapColor));
    g.matcapTexture = d.matcapTexture;
    std::memcpy(g.parametricRimColor, d.parametricRimColor, sizeof(g.parametricRimColor));
    g.parametricRimFresnelPower = std::max(d.parametricRimFresnelPower, 1e-5f);
    g.parametricRimLift = d.parametricRimLift;
    g.rimLightingMix = std::clamp(d.rimLightingMix, 0.0f, 1.0f);
    g.rimMultiplyTexture = d.rimMultiplyTexture;
    g.faceShadowTexture = d.faceShadowTexture;
    g.faceShadowCenter = d.faceShadowCenter;
    std::memcpy(g.hairHighlightColor, d.hairHighlightColor, sizeof(g.hairHighlightColor));
    g.hairHighlightPosition = d.hairHighlightPosition;
    g.hairHighlightWidth = std::max(d.hairHighlightWidth, 1e-4f);
    g.hairHighlightSoftness = std::clamp(d.hairHighlightSoftness, 0.0f, 1.0f);
    g.hairHighlightTexture = d.hairHighlightTexture;
    g.hairHighlightShiftTexture = d.hairHighlightShiftTexture;
    g.hairHighlightShiftTextureScale = d.hairHighlightShiftTextureScale;
    if (d.features & kMaterialWater) { // water reuses the style slots (Forward.hlsl waterShade); the features that read them are off
        std::memcpy(g.outlineColor, d.waterDeepColor, sizeof(g.outlineColor));
        g.outlineWidth = d.waterDepth;
        std::memcpy(g.rimColor, d.waterWave, sizeof(g.rimColor));
        g.rimStrength = d.waterWave[3];
        std::memcpy(g.dissolveColor, d.waterSurface, sizeof(g.dissolveColor));
        g.dissolveEdge = d.waterSurface[3];
        g.alphaCutoff = 0.0f;
        g.features &= ~(kMaterialOutline | kMaterialRim | kMaterialDissolve | kMaterialWind | kMaterialGlow | kMaterialSubsurface | kMaterialTerrain | kMaterialToon);
        g.features |= kMaterialBlend;
        g.features &= ~kMaterialLitBlend;
    }
    if (d.features & kMaterialTerrain) { // the style fields are unused by terrain: they carry the four layers' values (Forward.hlsl terrainSurface)
        std::memcpy(g.outlineColor, d.terrainTiling, sizeof(g.outlineColor));
        g.outlineWidth = d.terrainTiling[3];
        std::memcpy(g.rimColor, d.terrainRoughness, sizeof(g.rimColor));
        g.rimStrength = d.terrainRoughness[3];
        std::memcpy(g.dissolveColor, d.terrainRules, sizeof(g.dissolveColor));
        g.dissolveEdge = d.terrainRules[3];
        if (d.terrainSplat2 != kNoTexture && d.terrainSplat2Size >= 2) { // eight layers: the rest in the surface parameters
            // (terrain takes no surface shader). Indices as float values: their bits would be denormals, which a GPU may flush
            for (int i = 0; i < 4; ++i) {
                g.surfaceParams[i] = d.terrainTextures2[i] == kNoTexture ? -1.0f : static_cast<f32>(d.terrainTextures2[i]);
                g.surfaceParams[4 + i] = d.terrainTiling2[i];
                g.surfaceParams[8 + i] = d.terrainRoughness2[i];
            }
            g.surfaceParams[12] = static_cast<f32>(d.terrainSplat2);
            g.surfaceParams[13] = static_cast<f32>(d.terrainSplat2Size);
            g.features |= kTerrainLayers8;
        }
        g.features &= ~(kMaterialOutline | kMaterialRim | kMaterialDissolve | kMaterialWind | kMaterialBlend | kMaterialGlow | kMaterialSubsurface | kMaterialToon);
    }
    return g;
}
} // namespace

u32 Renderer::createSurfaceShader(const mkrhi::ShaderCode (&ps)[kLightingModelCount], const SurfaceVertexCode* vertex) {
    if (!m || m->surfaces.size() >= 0xFFFF) return 0;
    auto s = std::make_unique<SurfaceShader>();
    if (!m->buildSurface(*s, ps, vertex, true)) {
        MKRHI_WARN("createSurfaceShader: pipeline creation failed");
        return 0;
    }
    m->surfaces.push_back(std::move(s));
    return static_cast<u32>(m->surfaces.size());
}

bool Renderer::updateSurfaceShader(u32 surface, const mkrhi::ShaderCode (&ps)[kLightingModelCount], const SurfaceVertexCode* vertex) {
    if (!m || surface == 0 || surface > m->surfaces.size()) return false;
    const bool ok = m->buildSurface(*m->surfaces[surface - 1], ps, vertex, false);
    for (auto& mat : m->materials) m->flagSurfaceVertex(mat); // a saved file may have gained or lost surfOffset
    return ok;
}

void Renderer::setMaterialSurface(u32 material, u32 surface) {
    if (!m || material >= m->materials.size() || surface > m->surfaces.size()) return;
    u32& features = m->materials[material].features;
    if (features & (kMaterialTerrain | kMaterialBlend)) return;
    features = (features & 0xFFFFu) | (surface << 16);
    m->flagSurfaceVertex(m->materials[material]);
}

void Renderer::setMaterialSurfaceParams(u32 material, const f32 (&values)[kSurfaceParamFloats]) {
    if (!m || material >= m->materials.size() || (m->materials[material].features & kMaterialTerrain)) return;
    std::memcpy(m->materials[material].surfaceParams, values, sizeof(values));
}

// The material with the square copies in place of the textures it can't read. Terrain layers 4..7 and their splat map stay
MaterialData Renderer::Impl::withSquareTextures(MaterialData d) {
    if (squareCopies.empty()) return d;
    for (u32* index : {&d.baseColorTexture, &d.normalTexture, &d.metallicRoughnessTexture, &d.emissiveTexture, &d.occlusionTexture, &d.outlineWidthMultiplyTexture,
                       &d.shadeMultiplyTexture, &d.shadingShiftTexture, &d.shadingRampTexture, &d.matcapTexture, &d.rimMultiplyTexture, &d.hairHighlightTexture,
                       &d.hairHighlightShiftTexture, &d.faceShadowTexture}) {
        const auto it = squareCopies.find(*index);
        if (it == squareCopies.end()) continue;
        SquareCopy& copy = it->second;
        if (!copy.texture) {
            copy.init.data = copy.pixels.data();
            copy.texture = device.createTexture(copy.init);
            copy.pixels = {};
        }
        *index = device.textureIndex(copy.texture);
    }
    return d;
}

u32 Renderer::createMaterial(const MaterialData& d) {
    const MaterialGpu g = toGpu(m->withSquareTextures(d));
    if (m->materials.size() >= 0xFFFF) { // vertex material is 16-bit
        MKRHI_WARN("createMaterial: too many materials, using the default");
        return 0;
    }
    m->materials.push_back(g);
    m->waterMaterials |= (g.features & kMaterialWater) != 0;
    return static_cast<u32>(m->materials.size() - 1);
}

// What the mesh's materials ask of the passes
void Renderer::Impl::classify(GpuMesh& mesh) const {
    mesh.outline = mesh.alphaClip = mesh.blend = mesh.doubleSided = mesh.toon = mesh.water = false;
    mesh.plain = true;
    mesh.solid = mesh.shadow = mesh.materials.empty();
    mesh.blends.clear();
    for (u16 i : mesh.materials) {
        const MaterialGpu& mat = materials[i];
        const bool blend = (mat.features & kMaterialBlend) != 0, magicLook = blend && !mesh.skinned && !(mat.features & kMaterialLitBlend);
        mesh.outline |= (mat.features & kMaterialOutline) != 0;
        mesh.alphaClip |= mat.alphaCutoff > 0.0f || (mat.features & kMaterialDissolve) != 0 || (blend && !magicLook);
        mesh.water |= !mesh.skinned && (mat.features & kMaterialWater) != 0;
        mesh.plain &= (mat.features & (kMaterialTerrain | kMaterialSubsurface | kMaterialBlend)) == 0;
        mesh.toon |= (mat.features & kMaterialToon) != 0;
        mesh.doubleSided |= (mat.features & kMaterialDoubleSided) != 0;
        mesh.solid |= !blend || (!magicLook && mat.baseColor[3] >= kSolidAlpha);
        mesh.shadow |= !blend || (!magicLook && mat.baseColor[3] >= kBlendShadowAlpha);
        if (!blend) continue;
        mesh.blend = true;
        const auto own = std::find_if(mesh.ranges.begin(), mesh.ranges.end(), [i](const GpuMesh::Range& r) { return r.material == i; });
        mesh.blends.push_back(own != mesh.ranges.end() ? *own : GpuMesh::Range{i, 0, mesh.indexCount}); // it became one later: the shader picks its triangles
    }
    std::sort(mesh.blends.begin(), mesh.blends.end(), [](const GpuMesh::Range& a, const GpuMesh::Range& b) { return a.material < b.material; });
}

void Renderer::updateMaterial(u32 index, const MaterialData& d) {
    if (!m || index >= m->materials.size()) return;
    const u32 surface = m->materials[index].features & 0xFFFF0000u;
    const MaterialGpu old = m->materials[index];
    m->materials[index] = toGpu(m->withSquareTextures(d));
    if (!(m->materials[index].features & kMaterialTerrain)) // terrain keeps its layers 4..7 there (toGpu)
        std::memcpy(m->materials[index].surfaceParams, old.surfaceParams, sizeof(old.surfaceParams));
    if (!(m->materials[index].features & (kMaterialTerrain | kMaterialBlend))) m->materials[index].features |= surface;
    m->flagSurfaceVertex(m->materials[index]);
    m->waterMaterials |= (m->materials[index].features & kMaterialWater) != 0;
    for (GpuMesh& mesh : m->meshes) {
        if (std::find(mesh.materials.begin(), mesh.materials.end(), index) == mesh.materials.end()) continue;
        m->classify(mesh);
    }
}

namespace {
// A 2D texture stretched to the next power of two square (4 to 512: a layer of the next pool size takes 22 MB), RGBA8, every mip
// bilinear from the given one's. False: it is such a square already (up to 2048), or not a color format
bool squareTexture(const mkrhi::TextureInit& given, mkrhi::TextureInit& square, std::vector<u8>& pixels) {
    const auto powerOfTwo = [](u32 v) { return (v & (v - 1)) == 0; };
    if (given.cube || !given.data || (given.width == given.height && powerOfTwo(given.width) && given.width >= 4 && given.width <= 2048)) return false;
    std::vector<u8> decoded;
    const mkrhi::TextureInit from = mkrhi::textureForGpu(given, false, false, decoded);
    if (from.format != mkrhi::Format::Rgba8Unorm && from.format != mkrhi::Format::Rgba8Srgb) return false;
    constexpr u32 kLargest = 512;
    const u8* src = static_cast<const u8*>(from.data);
    u32 w = from.width, h = from.height, mips = from.mipLevels;
    const auto nextMip = [&] {
        src += mkrhi::textureMipBytes(from.format, w, h);
        w = std::max(1u, w / 2), h = std::max(1u, h / 2);
        --mips;
    };
    while (std::max(w, h) > kLargest && mips > 1) nextMip();
    u32 size = 4;
    while (size < std::max(w, h) && size < kLargest) size *= 2;
    square = {};
    square.width = square.height = size;
    square.mipLevels = mips;
    square.format = from.format;
    for (; mips > 0; nextMip(), size = std::max(1u, size / 2))
        for (u32 y = 0; y < size; ++y)
            for (u32 x = 0; x < size; ++x) {
                const f32 u = std::clamp((static_cast<f32>(x) + 0.5f) * static_cast<f32>(w) / static_cast<f32>(size) - 0.5f, 0.0f, static_cast<f32>(w - 1));
                const f32 v = std::clamp((static_cast<f32>(y) + 0.5f) * static_cast<f32>(h) / static_cast<f32>(size) - 0.5f, 0.0f, static_cast<f32>(h - 1));
                const u32 x0 = static_cast<u32>(u), y0 = static_cast<u32>(v), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
                const f32 fx = u - static_cast<f32>(x0), fy = v - static_cast<f32>(y0);
                for (u32 c = 0; c < 4; ++c) {
                    const auto at = [&](u32 tx, u32 ty) { return static_cast<f32>(src[(static_cast<size_t>(ty) * w + tx) * 4 + c]); };
                    const f32 top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx, bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
                    pixels.push_back(static_cast<u8>(top + (bottom - top) * fy + 0.5f));
                }
            }
    return true;
}
} // namespace

u32 Renderer::createTexture(const mkrhi::TextureInit& init) {
    const mkrhi::Texture t = m->device.createTexture(init);
    m->textures.push_back(t);
    const u32 index = m->device.textureIndex(t);
    Impl::SquareCopy copy;
    if (!m->device.readsEveryTexture() && squareTexture(init, copy.init, copy.pixels)) m->squareCopies[index] = std::move(copy);
    return index;
}

void Renderer::destroyTexture(u32 index) {
    if (!m) return;
    for (size_t i = 0; i < m->textures.size(); ++i) {
        if (m->device.textureIndex(m->textures[i]) != index) continue;
        if (const auto copy = m->squareCopies.find(index); copy != m->squareCopies.end()) {
            if (copy->second.texture) m->device.destroyTexture(copy->second.texture);
            m->squareCopies.erase(copy);
        }
        m->device.destroyTexture(m->textures[i]);
        m->textures[i] = m->textures.back();
        m->textures.pop_back();
        return;
    }
}

void Renderer::replaceMesh(MeshId id, const MeshData& data) {
    if (!m || id >= m->meshes.size() || data.vertices.empty() || data.indices.empty()) return;
    const MeshId fresh = createMesh(data);
    GpuMesh& old = m->meshes[id];
    m->device.destroyBuffer(old.vertexBuffer);
    m->device.destroyBuffer(old.indexBuffer);
    old = m->meshes[fresh];
    m->meshes.pop_back();
}

MeshId Renderer::createMesh(const MeshData& data) {
    if (data.vertices.empty() || data.indices.empty()) {
        MKRHI_WARN("createMesh: empty mesh");
        return 0;
    }
    GpuMesh mesh;
    mesh.skinned = data.skin.size() == data.vertices.size();
    if (mesh.skinned)
        for (const SkinWeights& w : data.skin)
            for (u32 k = 0; k < 4; ++k) mesh.joints = std::max(mesh.joints, ((w.joints >> (8 * k)) & 0xFFu) + 1);
    // Quantization box: the vertices' axis-aligned bounds (a flat axis gets extent 1 so it doesn't divide by zero)
    Vec3 lo = data.vertices[0].position, hi = lo;
    for (const Vertex& v : data.vertices) {
        const Vec3 p = v.position;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    mesh.boxCenter = (lo + hi) * 0.5f;
    mesh.boxExtent = (hi - lo) * 0.5f;
    for (f32* e : {&mesh.boxExtent.x, &mesh.boxExtent.y, &mesh.boxExtent.z})
        if (*e <= 0.0f) *e = 1.0f;
    const Vec3 invExtent{1.0f / mesh.boxExtent.x, 1.0f / mesh.boxExtent.y, 1.0f / mesh.boxExtent.z};
    // GpuVertex, with SkinWeights appended for skinned meshes
    const u32 stride = mesh.stride();
    std::vector<u8> packed(data.vertices.size() * stride);
    const bool smooth = std::any_of(data.vertices.begin(), data.vertices.end(), [&](const Vertex& v) {
        return v.material < m->materials.size() && (m->materials[v.material].features & kMaterialOutline) && m->materials[v.material].outlineSmoothNormals;
    });
    const std::vector<Vec3> hull = smooth ? smoothNormals(data) : std::vector<Vec3>();
    for (size_t i = 0; i < data.vertices.size(); ++i) {
        GpuVertex g = quantize(data.vertices[i], mesh.boxCenter, invExtent);
        if (smooth) packNormal(hull[i], g.position[3], g.outlineNormal);
        std::memcpy(&packed[i * stride], &g, sizeof(GpuVertex));
        if (mesh.skinned) std::memcpy(&packed[i * stride + sizeof(GpuVertex)], &data.skin[i], sizeof(SkinWeights));
    }
    mesh.vertexBuffer = m->device.createBuffer(mkrhi::BufferUsage::Vertex, packed.data(), packed.size());
    // Triangles of see-through materials go to the end, by material, so that part is drawn alone and in that order
    const auto blends = [&](u16 material) { return material < m->materials.size() && (m->materials[material].features & kMaterialBlend); };
    std::vector<u32> regrouped;
    if (std::any_of(data.vertices.begin(), data.vertices.end(), [&](const Vertex& v) { return blends(v.material); })) {
        std::vector<std::pair<u32, u32>> triangles; // material + 1 (0: solid), first index
        for (u32 i = 0; i + 2 < data.indices.size(); i += 3) {
            const u16 material = data.vertices[data.indices[i]].material;
            triangles.emplace_back(blends(material) ? material + 1u : 0u, i);
        }
        std::stable_sort(triangles.begin(), triangles.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        regrouped.reserve(triangles.size() * 3);
        for (const auto& [key, first] : triangles) {
            if (key) {
                if (mesh.ranges.empty() || mesh.ranges.back().material != key - 1) mesh.ranges.push_back({static_cast<u16>(key - 1), static_cast<u32>(regrouped.size()), 0});
                mesh.ranges.back().count += 3;
            }
            regrouped.insert(regrouped.end(), data.indices.begin() + first, data.indices.begin() + first + 3);
        }
    }
    const std::vector<u32>& indices = regrouped.empty() ? data.indices : regrouped;
    // With few vertices, shrink to 16-bit indices to save memory bandwidth (important on integrated graphics)
    if (data.vertices.size() <= 0xFFFF) {
        std::vector<u16> shortIndices(indices.size());
        for (size_t i = 0; i < shortIndices.size(); ++i) shortIndices[i] = static_cast<u16>(indices[i]);
        mesh.indexBuffer = m->device.createBuffer(mkrhi::BufferUsage::Index16, shortIndices.data(),
                                                  shortIndices.size() * sizeof(u16));
    } else {
        mesh.indexBuffer =
            m->device.createBuffer(mkrhi::BufferUsage::Index32, indices.data(), indices.size() * sizeof(u32));
    }
    mesh.indexCount = static_cast<u32>(indices.size());
    std::vector<Vec3> points(data.vertices.size());
    for (size_t i = 0; i < points.size(); ++i) points[i] = data.vertices[i].position;
    mesh.bounds = boundingSphere(points.data(), points.size());
    for (const Vertex& v : data.vertices) {
        if (v.material >= m->materials.size()) continue;
        if (std::find(mesh.materials.begin(), mesh.materials.end(), v.material) == mesh.materials.end()) mesh.materials.push_back(v.material);
    }
    m->classify(mesh);
    m->meshes.push_back(mesh);
    return static_cast<MeshId>(m->meshes.size() - 1);
}

void Renderer::waitForFrame() {
    if (m && !m->inFrame) m->device.waitForFrame();
}

bool Renderer::beginFrame(const FrameParams& p) {
    if (m && width() && height()) {
        m->syncDisplay();
        if (m->captureCopy) m->device.destroyRenderTarget(m->captureCopy), m->captureCopy = {};
        m->captureNow = m->captureFn && m->displayMode != mkrhi::DisplayMode::Sdr && !m->captureOut && !m->photoFn;
        if (m->captureNow && !m->captureCodes) m->captureCopy = m->device.createRenderTarget(width(), height(), mkrhi::TargetKind::Ldr);
        if (m->photoTarget) m->device.destroyRenderTarget(m->photoTarget), m->photoTarget = {};
        m->photoFrame = m->photoFn && !m->captureOut && p.debugView == DebugView::None;
        const u32 boost = m->photoFrame ? std::clamp(std::min(m->photoScale, kMaxPhotoSide / std::max({width(), height(), 1u})), 1u, 4u) : 1u;
        const u32 w = width() * boost, h = height() * boost;
        if (m->mainChain.width != w || m->mainChain.height != h) m->resizeChain(m->mainChain, w, h); // the HDR scene target is window size (deletion happens outside a frame)
        m->mainChain.boost = boost;
        if (m->photoFrame) m->photoTarget = m->device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr);
    }
    if (m) { // cluster buffers replaced last frame (destroying waits for the GPU, which is rare: the buffer only grows)
        for (const mkrhi::Buffer b : m->retiredClusterBuffers) m->device.destroyBuffer(b);
        m->retiredClusterBuffers.clear();
    }
    if (m && m->view + 1 < m->lastViews) m->dropHistory(m->view + 1); // fewer views than the frame before: their pictures aren't needed
    if (m) m->placeGi(p);
    if (m && m->giOn) m->ensureGi(); // outside a frame: the buffer and the face targets wait for the GPU
    if (!m || !m->mainChain.scene || !m->device.beginFrame()) return false;
    m->giList = nullptr;
    m->gpuCulled.clear();
    m->overlayBegun = false;
    m->lastViews = m->view + 1;
    m->view = 0;
    ++m->frameSerial;
    m->applyQuality(); // restored by endFrame
    if (!m->surfaces.empty()) // materials, meshes and shaders change at any time: the margins are recomputed here, before culling
        for (GpuMesh& mesh : m->meshes) {
            mesh.bounds.margin = 0.0f;
            for (u16 i : mesh.materials) {
                const u32 id = m->materials[i].features >> 16;
                if (m->surfaceMoves(id)) mesh.bounds.margin = std::max(mesh.bounds.margin, m->surfaces[id - 1]->maxOffset);
            }
        }
    m->flushUploads(); // toon ramp/UI atlases (copies happen before binding draw targets)
    m->updateResolution();
    m->materialOffset = 0;
    m->frameMaterials = static_cast<u32>(m->materials.size());
    const u64 materialBytes = m->materials.size() * sizeof(MaterialGpu);
    if (u8* mat = m->device.allocUpload(materialBytes, kRingAlignment, &m->materialOffset)) std::memcpy(mat, m->materials.data(), materialBytes);
    else m->warnOverflow(materialBytes);
    m->stats = {};
    const mkrhi::GpuTimes& gpu = m->device.gpuTimes();
    m->stats.gpuValid = gpu.valid;
    m->stats.gpuFrameMs = gpu.frameMs;
    for (u32 i = 0; i < kGpuPassCount; ++i) m->stats.gpuPassMs[i] = gpu.timerMs[i];
    const f64 waited = m->device.waitMs();
    m->stats.waitMs = static_cast<f32>(waited - m->waitedMs);
    m->waitedMs = waited;
    beginView(p);
    m->stats.resolutionScale = m->sceneScale;
    m->inFrame = true;
    ++m->gpuFrame;
    return true;
}

bool Renderer::nextView(const FrameParams& p) {
    // A photo is one view's picture, and what is drawn over the window comes after the last view
    if (!m || !m->inFrame || m->inOffscreen || m->overlayBegun || m->photoFrame || m->view + 1 >= kMaxViews) return false;
    m->ensureScene(); // a view where nothing was drawn has its sky
    m->resolveScene();
    m->endPass();
    ++m->view;
    beginView(p);
    return true;
}

// The part of beginFrame every view needs: where it goes in the window, its camera, constants, lights, shadows and reflection
void Renderer::beginView(const FrameParams& p) {
    const Vec3 sky = lerp(p.fogColor, p.tintColor, std::clamp(p.tintAmount, 0.0f, 1.0f)); // the background gets the flash too
    m->debugView = supportsDebugView(p.debugView) ? p.debugView : DebugView::None;
    m->highlight = p.highlightMaterial == kNoHighlight ? 0 : p.highlightMaterial + 1;
    const bool overdraw = m->debugView == DebugView::Overdraw;
    const f32 clear[4] = {overdraw ? 0.0f : sky.x, overdraw ? 0.0f : sky.y, overdraw ? 0.0f : sky.z, 1.0f};
    std::memcpy(m->sceneClear, clear, sizeof(clear));

    const f32 fullW = static_cast<f32>(width()), fullH = static_cast<f32>(height());
    f32 vx = 0.0f, vy = 0.0f, vw = fullW, vh = fullH;
    if (p.viewport.width >= 1.0f && p.viewport.height >= 1.0f) {
        vx = std::clamp(p.viewport.x, 0.0f, fullW - 1.0f);
        vy = std::clamp(p.viewport.y, 0.0f, fullH - 1.0f);
        vw = std::min(p.viewport.width, fullW - vx);
        vh = std::min(p.viewport.height, fullH - vy);
    }
    const f32 viewport[4] = {vx, vy, vw, vh};
    std::memcpy(m->sceneViewport, viewport, sizeof(viewport));
    m->sceneScale = m->debugView == DebugView::None ? m->renderScale : 1.0f;
    if (m->photoFrame) m->sceneScale = static_cast<f32>(m->mainChain.boost);

    m->shadowCascades = 0;
    m->vsm.upload = nullptr;
    m->velocityDraws.clear();
    m->normalDraws.clear();
    m->localShadows.clear();
    m->reflectionPending = false;
    if (p.planarReflection && m->waterMaterials && m->quality >= 2 && m->debugView == DebugView::None && p.cameraPos.y > p.reflectionHeight) {
        const u32 w = std::max(1u, m->mainChain.width / 2), h = std::max(1u, m->mainChain.height / 2);
        if (!m->mainChain.reflection) m->mainChain.reflection = m->device.createRenderTarget(w, h, mkrhi::TargetKind::Scene);
        m->reflectionPending = static_cast<bool>(m->mainChain.reflection);
    }
    m->writeFrameConstants(p, &m->frameOffset, true, true); // also decides shadow cascades (shadowCascades) and Forward+
    if (m->reflectionPending) { // the mirrored view's constants (drawn by beginReflection)
        // Mirror at the height, then flip clip y: two reflections keep the triangle winding, so culling stays as it is (the shader flips v back)
        FrameParams rp = p;
        Mat4 mirror{};
        for (u32 i = 0; i < 4; ++i) mirror.m[i][i] = i == 1 ? -1.0f : 1.0f;
        mirror.m[3][1] = 2.0f * p.reflectionHeight;
        rp.viewProj = mirror * p.viewProj;
        for (u32 r = 0; r < 4; ++r) rp.viewProj.m[r][1] = -rp.viewProj.m[r][1];
        rp.cameraPos.y = 2.0f * p.reflectionHeight - p.cameraPos.y;
        rp.cameraForward.y = -p.cameraForward.y;
        rp.ripples = nullptr;
        rp.rippleCount = 0;
        m->savedLights.swap(m->frameLights); // the main view's picks, back after the other views' constants
        m->savedProbes.swap(m->frameProbes);
        m->reflectionClip = true;
        m->writeFrameConstants(rp, &m->reflectionFrameOffset, false);
        m->reflectionClip = false;
        m->frameLights.swap(m->savedLights);
        m->frameProbes.swap(m->savedProbes);
        m->reflectionViewProj = rp.viewProj;
    }
    m->sceneTextures = m->lastFrameTextures;
    if (m->shadowCascades || !m->localShadows.empty()) { // per cascade and per local tile, frame constants with only viewProj changed (vertex shader of the shadow pass)
        FrameParams sp = p;
        sp.lights = nullptr;
        sp.lightCount = 0;
        sp.probes = nullptr;
        sp.probeCount = 0;
        m->savedLights.swap(m->frameLights); // the main view's picks, back after the other views' constants
        m->savedProbes.swap(m->frameProbes);
        for (u32 c = 0; c < m->shadowCascades; ++c) {
            sp.viewProj = m->shadowViewProj[c];
            m->writeFrameConstants(sp, &m->shadowFrameOffsets[c], false);
        }
        for (Impl::LocalShadow& ls : m->localShadows) {
            sp.viewProj = ls.viewProj;
            m->writeFrameConstants(sp, &ls.frameOffset, false);
        }
        m->frameLights.swap(m->savedLights);
        m->frameProbes.swap(m->savedProbes);
    }
    m->shadowPending = m->shadowCascades != 0 || !m->localShadows.empty();
    m->sceneBound = false;
    m->sceneResolved = false;
    m->volFogDispatched = false;
    m->distortions.clear();
    m->sceneSky = !overdraw;
    m->sceneParams = p;
    m->sceneParams.probes = nullptr;
    m->sceneParams.lights = nullptr;

    m->frustum = Frustum::fromViewProj(p.viewProj);
    m->viewProj = p.viewProj;
    m->cameraPos = p.cameraPos;
    m->cameraForward = p.cameraForward;
}

bool Renderer::Impl::ensureClusterBuffer(u64 bytes) {
    if (clusterBuffer && clusterBytes >= bytes) return true;
    const u64 grown = bytes + bytes / 4; // headroom, so a window resize doesn't replace it every time
    const mkrhi::Buffer fresh = device.createStorageBuffer(grown);
    if (!fresh) return false;
    if (clusterBuffer) retiredClusterBuffers.push_back(clusterBuffer); // may still be read by a frame in flight
    clusterBuffer = fresh;
    clusterBytes = grown;
    return true;
}

// Forward+ (shaders/LightCull.hlsl): one compute pass writes the light list of every cluster; the scene pass reads them
void Renderer::Impl::dispatchLightCull() {
    mkrhi::CommandList& cmd = device.cmd();
    beginPass(GpuPass::LightCull);
    CullPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), static_cast<u32>(fpLightOffset), fpLightCount,
                  device.storageBufferIndex(clusterBuffer), fpGrid.tilesX, fpGrid.tilesY, fpGrid.slices, fpGrid.tilePx, fpMaxPerCluster,
                  fpGrid.width, fpGrid.height, fpGrid.zNear, fpGrid.zFar, 0, 0};
    cmd.bufferBarrier(clusterBuffer, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    cmd.setPipeline(cullPipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.dispatch((fpGrid.tilesX + 7) / 8, (fpGrid.tilesY + 7) / 8, fpGrid.slices);
    cmd.bufferBarrier(clusterBuffer, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
}

// Medium: volumetric fog, depth of field and motion blur off, the hemisphere AO estimator instead of GTAO, hard sun and local shadow edges. Low also: TAA, ambient
// occlusion, contact shadows and light shafts off, no local light shadows, half size shadow maps
void Renderer::Impl::applyQuality() {
    if (quality >= 2 || qualityApplied) return;
    qualitySaved = {taa, dof, motionBlur, volFog, ssao, ssaoGtaoOn, contact, shafts, giOn, ssr, shadowSettings, ssgi};
    qualityApplied = true;
    dof = motionBlur = volFog = giOn = ssr = ssgi = false;
    ssaoGtaoOn = false;
    shadowSettings.sunSoftness = 0.0f;
    if (quality == 0) {
        shadowSettings.cascadeBlend = 0.0f;
        shadowSettings.smoothFilter = false;
        taa = ssao = contact = shafts = false;
        shadowSettings.localSlots = 0;
        shadowSettings.size = std::max<u32>(512, shadowSettings.size / 2);
    }
}

void Renderer::Impl::restoreQuality() {
    if (!qualityApplied) return;
    qualityApplied = false;
    taa = qualitySaved.taa, dof = qualitySaved.dof, motionBlur = qualitySaved.motionBlur, volFog = qualitySaved.volFog;
    ssao = qualitySaved.ssao, ssaoGtaoOn = qualitySaved.gtao, contact = qualitySaved.contact, shafts = qualitySaved.shafts, giOn = qualitySaved.gi, ssr = qualitySaved.ssr;
    shadowSettings = qualitySaved.shadows;
    ssgi = qualitySaved.ssgi;
}

// One point through a 4×4 matrix (row vector convention, divided by w)
static Vec3 transformPoint(const f32 m[16], Vec3 v) {
    const f32 x = v.x * m[0] + v.y * m[4] + v.z * m[8] + m[12];
    const f32 y = v.x * m[1] + v.y * m[5] + v.z * m[9] + m[13];
    const f32 z = v.x * m[2] + v.y * m[6] + v.z * m[10] + m[14];
    const f32 w = v.x * m[3] + v.y * m[7] + v.z * m[11] + m[15];
    return Vec3{x, y, z} * (1.0f / w);
}

// ---- Probe GI (shaders/ProbeGi.hlsl)
void Renderer::Impl::destroyGi() {
    if (giBuffer) device.destroyBuffer(giBuffer), giBuffer = {};
    if (giSurfaces) device.destroyBuffer(giSurfaces), giSurfaces = {};
    giBuiltLevels = 0;
}

// The buffers and targets, made where something may wait for the GPU: outside a frame
void Renderer::Impl::ensureGi() {
    if (!giPossible()) return;
    if (giBuiltLevels < giLevels) { // never smaller again: going back and forth between a volume and the camera's grid would stall every time
        destroyGi();
        const u64 probes = static_cast<u64>(giLevels) * kGiProbes;
        giBuffer = device.createStorageBuffer(probes * kGiProbeBytes);
        giSurfaces = device.createStorageBuffer(probes * kGiSurfaceBytes);
        if (!giBuffer || !giSurfaces) return destroyGi();
        giBuiltLevels = giLevels;
        giSlots.assign(probes, {});
    }
    constexpr u32 kWidth = kGiFaceSize * 6, kHeight = kGiFaceSize * kGiMaxPerFrame;
    for (mkrhi::RenderTarget* t : {&giNormalT, &giAlbedoT, &giEmissiveT})
        if (!*t) *t = device.createRenderTarget(kWidth, kHeight, mkrhi::TargetKind::Scene);
    if (!giDepthT) giDepthT = device.createRenderTarget(kWidth, kHeight, mkrhi::TargetKind::Ldr);
    const u32 shadowSize = giLevels > 1 ? 2048 : 1024; // about 8 cm a texel at the default distance
    if (shadowSettings.enabled && giShadowSize != shadowSize) {
        if (giShadowT) device.destroyRenderTarget(giShadowT);
        giShadowT = device.createDepthTarget(shadowSize, shadowSize);
        giShadowSize = giShadowT ? shadowSize : 0;
        giShadowDrawn = false;
    }
}

// A grid somewhere else or of another size: everything the probes hold counts as empty
void Renderer::Impl::layoutGi(u32 levels, Vec3 origin, Vec3 spacing, bool follow) {
    const auto same = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (giPlaced && giLevels == levels && giFollow == follow && same(origin, giOrigin) && same(spacing, giSpacing)) return;
    giLevels = levels, giOrigin = origin, giSpacing = spacing, giFollow = follow;
    giGridNumber = giGridNumber % 127 + 1;
    giPlaced = false;
    giShadowDrawn = false;
}

// The grid of this frame: around the camera (setDynamicGi), else the frame's own box, else setProbeGi's
void Renderer::Impl::placeGi(const FrameParams& p) {
    giOn = false;
    if (!giPossible()) return;
    giEye = p.cameraPos;
    if (giFollowSet.on) {
        const f32 finest = giFollowSet.distance / ((static_cast<f32>(kGiDimX) * 0.5f - 1.0f) * static_cast<f32>(1u << (kGiMaxLevels - 1)));
        // Levels are built on whole meters: a grid on those too would put whole layers of probes right into floors and walls
        layoutGi(kGiMaxLevels, Vec3{0.37f, 0.21f, 0.43f} * finest, {finest, finest, finest}, true);
        giStrength = giFollowSet.strength;
        const Vec3 eye = p.cameraPos - giOrigin;
        for (u32 l = 0; l < giLevels; ++l) {
            const f32 spacing = finest * static_cast<f32>(1u << l);
            const auto place = [&](i32& base, f32 at, u32 dim) {
                const f32 want = at / spacing - static_cast<f32>(dim) * 0.5f; // the grid's middle on the camera
                if (!giPlaced || std::abs(want - static_cast<f32>(base)) > 0.65f) base = static_cast<i32>(std::lround(want)); // 0.15 over: no going back and forth on a cell's edge
            };
            place(giBase[l].x, eye.x, kGiDimX), place(giBase[l].y, eye.y, kGiDimY), place(giBase[l].z, eye.z, kGiDimZ);
        }
        giOn = true;
    } else {
        GiBox box = giSet;
        if (p.giHalfExtent.x > 0.0f && p.giHalfExtent.y > 0.0f && p.giHalfExtent.z > 0.0f)
            box = {true, p.giCenter, {std::max(p.giHalfExtent.x, 0.5f), std::max(p.giHalfExtent.y, 0.5f), std::max(p.giHalfExtent.z, 0.5f)}, std::clamp(p.giIntensity, 0.0f, 4.0f)};
        if (!box.on || !buildGi()) return;
        layoutGi(1, box.center - box.extent, {box.extent.x * 2.0f / kGiDimX, box.extent.y * 2.0f / kGiDimY, box.extent.z * 2.0f / kGiDimZ}, false);
        giStrength = box.strength;
        giBase[0] = {};
        giOn = true;
    }
    giPlaced = true;
}

u32 Renderer::Impl::giStampOf(GiCell c) const { // Forward.hlsl giStamp
    const auto turn = [](i32 cell, u32 dim) { return static_cast<u32>(cell >= 0 ? cell / static_cast<i32>(dim) : -((-cell + static_cast<i32>(dim) - 1) / static_cast<i32>(dim))) & 0xFFu; };
    return turn(c.x, kGiDimX) | turn(c.y, kGiDimY) << 8 | turn(c.z, kGiDimZ) << 16 | giGridNumber << 24;
}

Renderer::Impl::GiCell Renderer::Impl::giCellOf(u32 slot) const {
    const GiCell base = giBase[slot / kGiProbes];
    const u32 i = slot % kGiProbes;
    const auto cell = [](i32 first, u32 at, u32 dim) { // the cell from first on that is at modulo dim
        const i32 d = static_cast<i32>(dim);
        return first + ((static_cast<i32>(at) - first) % d + d) % d;
    };
    return {cell(base.x, i % kGiDimX, kGiDimX), cell(base.y, i / kGiDimX % kGiDimY, kGiDimY), cell(base.z, i / (kGiDimX * kGiDimY), kGiDimZ)};
}

Vec3 Renderer::Impl::giPositionOf(u32 level, GiCell c) const {
    const f32 scale = static_cast<f32>(1u << level);
    return giOrigin + Vec3{(static_cast<f32>(c.x) + 0.5f) * giSpacing.x * scale, (static_cast<f32>(c.y) + 0.5f) * giSpacing.y * scale, (static_cast<f32>(c.z) + 0.5f) * giSpacing.z * scale};
}

void Renderer::setProbeGi(bool enabled, Vec3 center, Vec3 halfExtent, u32 probesPerFrame, f32 intensity, f32 blend) {
    if (!m) return;
    m->giSet.on = enabled && m->buildGi();
    m->giSet.center = center;
    m->giSet.extent = {std::max(halfExtent.x, 0.5f), std::max(halfExtent.y, 0.5f), std::max(halfExtent.z, 0.5f)};
    m->giPerFrame = std::clamp<u32>(probesPerFrame, 1, kGiMaxPerFrame);
    m->giSet.strength = std::clamp(intensity, 0.0f, 4.0f);
    m->giBlend = std::clamp(blend, 0.02f, 1.0f);
}

void Renderer::setDynamicGi(bool enabled, f32 distance, f32 intensity) {
    if (!m) return;
    m->giFollowSet = {enabled && m->buildGi(), std::clamp(distance, 12.0f, 240.0f), std::clamp(intensity, 0.0f, 4.0f)};
}

bool Renderer::autoExposureSupported() const { return m && m->autoExposureCs; }

bool Renderer::probeGiSupported() const { return softParticlesSupported() && m && m->giPossible(); }

f32 Renderer::probeFaceRatio() const { return m && m->probeFace ? 0.04f : 0.0f; }

void Renderer::noteMainList(const DrawList& list) {
    if (m && m->giOn && !m->inOffscreen && !m->giList) m->giList = &list;
}

// Compares the list with what the probes were drawn with and marks the probes that see a difference. Only what stands in the scene without bones counts
void Renderer::Impl::noteGiChanges(const DrawList& list) {
    const auto& buckets = list.buckets();
    giChanged.clear();
    giSeen.resize(std::max(giSeen.size(), buckets.size()));
    const auto keyOf = [](const InstanceData& i) { // without what changes every frame and can't be seen in the probes (last frame's place, flash, level of detail)
        const u32 flags = i.flags & (31u << kInstanceEmissiveShift | 63u << kInstanceGlowShift);
        u32 w[12] = {std::bit_cast<u32>(i.position.x), std::bit_cast<u32>(i.position.y), std::bit_cast<u32>(i.position.z), i.color,
                     std::bit_cast<u32>(i.rotation.x), std::bit_cast<u32>(i.rotation.y), std::bit_cast<u32>(i.rotation.z), std::bit_cast<u32>(i.rotation.w),
                     std::bit_cast<u32>(i.scale.x), std::bit_cast<u32>(i.scale.y), std::bit_cast<u32>(i.scale.z), flags};
        u64 h = 1469598103934665603ull;
        for (u32 k = 0; k < 12; k += 2) h = (h ^ (static_cast<u64>(w[k]) << 32 | w[k + 1])) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
        return h;
    };
    for (size_t mesh = 0; mesh < giSeen.size(); ++mesh) {
        static const std::vector<InstanceData> kNone;
        const bool counts = mesh < buckets.size() && mesh < meshes.size() && meshes[mesh].solid && !meshes[mesh].water && !meshes[mesh].skinned;
        const std::vector<InstanceData>& bucket = counts ? buckets[mesh] : kNone;
        GiItems& seen = giSeen[mesh];
        u64 sum = bucket.size();
        for (const InstanceData& i : bucket) sum += keyOf(i); // the order doesn't matter
        if (sum == seen.sum) continue;
        seen.sum = sum;
        giItems.clear();
        for (const InstanceData& i : bucket) {
            const Vec3 s = i.scale;
            const BoundingSphere& b = meshes[mesh].bounds;
            giItems.push_back({keyOf(i), i.position + rotate(i.rotation, Vec3{b.center.x * s.x, b.center.y * s.y, b.center.z * s.z}),
                               b.radius * std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)}) + b.margin});
        }
        const auto byKey = [](const GiItem& a, const GiItem& b) { return a.key < b.key; };
        std::sort(giItems.begin(), giItems.end(), byKey);
        std::set_symmetric_difference(giItems.begin(), giItems.end(), seen.items.begin(), seen.items.end(), std::back_inserter(giChanged), byKey);
        seen.items.swap(giItems);
    }
    // The same object in another mesh is another level of detail of it: no change worth drawing for
    std::sort(giChanged.begin(), giChanged.end(), [](const GiItem& a, const GiItem& b) { return a.key < b.key; });
    size_t kept = 0;
    for (size_t i = 0; i < giChanged.size();) {
        if (i + 1 < giChanged.size() && giChanged[i].key == giChanged[i + 1].key) {
            i += 2;
            continue;
        }
        giChanged[kept++] = giChanged[i++];
    }
    giChanged.resize(kept);
    u64 table = hashBytes(0x2468ull, materials.data(), materials.size() * sizeof(MaterialGpu));
    const u64 meshCount = meshes.size();
    table = hashBytes(table, &meshCount, sizeof(meshCount));
    f32 everywhere = table != giMaterialHash ? 0.1f : 0.0f;
    giMaterialHash = table;
    constexpr size_t kMost = 64; // const-ok: more than that is a level loading or a storm: every probe has its turn again
    if (giChanged.size() > kMost) {
        std::nth_element(giChanged.begin(), giChanged.begin() + kMost, giChanged.end(), [](const GiItem& a, const GiItem& b) { return a.radius > b.radius; });
        giChanged.resize(kMost);
        everywhere = 0.1f;
    }
    if (giChanged.empty() && everywhere <= 0.0f) return;
    giQuiet = 0;
    for (u32 slot = 0; slot < giLevels * kGiProbes; ++slot) {
        f32& changed = giSlots[slot].changed;
        changed = std::max(changed, everywhere);
        if (giChanged.empty()) continue;
        const Vec3 at = giPositionOf(slot / kGiProbes, giCellOf(slot));
        for (const GiItem& item : giChanged) {
            const f32 angle = item.radius / std::max(length(item.center - at), item.radius);
            if (angle > 0.08f) changed = std::max(changed, angle); // about a texel and a half of a face
        }
    }
}

// The sun's shadows for everything the probes see: one map around the whole grid, also behind the camera, drawn again when something in it changes, at most every
// kGiShadowInterval frames
bool Renderer::Impl::drawGiShadow(Renderer& r, const DrawList& list) {
    ++giShadowAge;
    if (!shadowSettings.enabled || !giShadowT || !shadowPipeline) {
        giShadowDrawn = false;
        return false;
    }
    const f32 scale = static_cast<f32>(1u << (giLevels - 1));
    const Vec3 half = Vec3{giSpacing.x * kGiDimX, giSpacing.y * kGiDimY, giSpacing.z * kGiDimZ} * (0.5f * scale);
    Vec3 center = giOrigin + half;
    if (giFollow) center = giPositionOf(giLevels - 1, giBase[giLevels - 1]) + half - giSpacing * (0.5f * scale);
    const f32 radius = giFollow ? half.x * 1.25f : length(half) * 1.1f;
    const Vec3 toSun = normalize(sceneParams.sunDirection);
    u64 key = hashBytes(giMaterialHash, &center, sizeof(center));
    key = hashBytes(key, &radius, sizeof(radius));
    key = hashBytes(key, &toSun, sizeof(toSun));
    for (const GiItems& items : giSeen) key = hashBytes(key, &items.sum, sizeof(items.sum));
    if (giShadowDrawn && (key == giShadowKey || giShadowAge < kGiShadowInterval)) return true;
    giShadowKey = key, giShadowAge = 0;

    const Mat4 view = lookAtLH({}, toSun * -1.0f, std::abs(toSun.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0});
    const Vec3 c = transformPoint(&view.m[0][0], center);
    const f32 zNear = c.z - radius - 200.0f, zFar = c.z + radius;
    Mat4 ortho; // as computeCascades
    ortho.m[0][0] = ortho.m[1][1] = 1.0f / radius;
    ortho.m[2][2] = -1.0f / (zFar - zNear);
    ortho.m[3][0] = -c.x / radius, ortho.m[3][1] = -c.y / radius, ortho.m[3][2] = zFar / (zFar - zNear);
    ortho.m[3][3] = 1.0f;
    giShadowVP = view * ortho;
    const f32 texel = 2.0f * radius / static_cast<f32>(giShadowSize);
    giShadowBias[0] = texel * 2.0f, giShadowBias[1] = texel / (zFar - zNear);

    FrameConstants fc = vsmFrame;
    std::memcpy(fc.viewProj, &giShadowVP.m[0][0], sizeof(fc.viewProj));
    fc.lights[1] = fc.probes[1] = 0;
    u64 frame = 0;
    u8* cpu = device.allocUpload(sizeof(fc), kRingAlignment, &frame);
    if (!cpu) return giShadowDrawn;
    std::memcpy(cpu, &fc, sizeof(fc));
    mkrhi::CommandList& cmd = device.cmd();
    const f32 none[4] = {};
    cmd.beginTarget(giShadowT, none, 0.0f);
    cmd.useTextures(nullptr, 0);
    cmd.setPipeline(shadowPipeline);
    const f32 size = static_cast<f32>(giShadowSize);
    cmd.setViewport(0.0f, 0.0f, size, size);
    const auto& buckets = list.buckets();
    const size_t meshCount = std::min(buckets.size(), meshes.size());
    const Frustum frustum = Frustum::fromViewProj(giShadowVP);
    cullViews(r, buckets, meshCount, &frustum, 1, [&](size_t mesh) { return meshes[mesh].bounds; }, giCull);
    gatherVisible(buckets, meshCount, 0, giCull);
    for (size_t mesh = 0; mesh < meshCount; ++mesh) {
        const GpuMesh& gm = meshes[mesh];
        std::vector<InstanceData>& visible = giCull.visible[mesh];
        if (!gm.shadow || gm.skinned) continue;
        std::erase_if(visible, [&](const InstanceData& i) { // under a texel
            return gm.bounds.radius * std::max({std::abs(i.scale.x), std::abs(i.scale.y), std::abs(i.scale.z)}) < texel;
        });
        if (visible.empty()) continue;
        u64 offset = 0;
        u8* instances = device.allocUpload(visible.size() * sizeof(InstanceData), kRingAlignment, &offset);
        if (!instances) {
            warnOverflow(visible.size() * sizeof(InstanceData));
            break;
        }
        std::memcpy(instances, visible.data(), visible.size() * sizeof(InstanceData));
        ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frame), static_cast<u32>(offset), 0, 0};
        gm.setBox(push);
        push.surface = kAllSurfaces;
        cmd.pushConstants(&push, sizeof(push));
        cmd.setVertexBuffer(gm.vertexBuffer, gm.stride());
        cmd.setIndexBuffer(gm.indexBuffer);
        cmd.drawIndexed(gm.indexCount, static_cast<u32>(visible.size()));
        stats.drawCalls += 1;
    }
    cmd.endTarget(giShadowT);
    giShadowDrawn = true;
    giQuiet = 0;
    return true;
}

// After the main view: draws what a few probes see (new ones, then those around which something moved), and lights a part of all probes again while anything in the
// light changes. The next frame reads the result
void Renderer::updateProbeGi() {
    if (!m || !m->inFrame || !m->giOn || !m->giBuffer || !m->giList || m->inOffscreen || !m->giEmissiveT || !m->giDepthT || m->giTableFrame != m->frameSerial) return;
    m->ensureScene();
    m->resolveScene();
    mkrhi::CommandList& cmd = m->device.cmd();
    const DrawList& list = *m->giList;
    const u32 total = m->giLevels * kGiProbes;
    m->noteGiChanges(list);

    u64 light = hashBytes(0x1357ull, m->frameLights.data(), m->frameLights.size() * sizeof(PointLight));
    const FrameParams& sp = m->sceneParams;
    for (const Vec3& v : {sp.sunDirection, sp.sunColor, sp.skyColor, sp.groundColor}) light = hashBytes(light, &v, sizeof(v));
    const f32 sky[7] = {sp.proceduralSky.enabled ? 1.0f : 0.0f, sp.proceduralSky.intensity, sp.proceduralSky.haze, static_cast<f32>(sp.environment), sp.environmentIntensity,
                        sp.environmentRotation, m->shadowSettings.enabled ? 1.0f : 0.0f};
    light = hashBytes(light, sky, sizeof(sky));
    if (light != m->giLightHash) m->giLightHash = light, m->giQuiet = 0;

    // Whose turn it is to be drawn: probes without a picture of their cell first, the near and fine ones before the others, then by how much changed and for how long
    struct Pick { f32 score; u32 slot; };
    std::vector<Pick> picks;
    u32 missing = 0, big = 0;
    for (u32 slot = 0; slot < total; ++slot) {
        Impl::GiSlot& s = m->giSlots[slot];
        const Impl::GiCell cell = m->giCellOf(slot);
        const bool empty = s.stamp != m->giStampOf(cell);
        if (!empty && s.changed <= 0.0f) continue;
        const u32 level = slot / kGiProbes;
        const f32 cells = length(m->giPositionOf(level, cell) - m->giEye) / (m->giSpacing.x * static_cast<f32>(1u << level)); // away from the eye
        if (empty) {
            picks.push_back({1.0e6f - cells - static_cast<f32>(level), slot});
            ++missing;
        } else {
            picks.push_back({s.changed * static_cast<f32>(++s.waited) / ((1.0f + cells) * static_cast<f32>(1u << level)), slot});
            big += s.changed > 0.25f ? 1 : 0;
        }
    }
    // A new place fills faster, and something big that moved close by is seen faster
    const u32 hurry = missing > m->giPerFrame ? 8 : big > m->giPerFrame * 4 ? m->giPerFrame * 2 : 0;
    const size_t budget = std::min(kGiMaxPerFrame, std::max(m->giPerFrame, hurry));
    const size_t count = std::min(picks.size(), budget);
    std::partial_sort(picks.begin(), picks.begin() + static_cast<std::ptrdiff_t>(count), picks.end(), [](const Pick& a, const Pick& b) { return a.score != b.score ? a.score > b.score : a.slot < b.slot; });

    // What they see, face by face
    struct Draw { u32 mesh, offset, count, frame, x, y; };
    std::vector<Draw> draws;
    std::vector<u32> drawn; // slots, a row of the atlas each
    bool shines = false;
    u64 uploaded = 0;
    const auto& buckets = list.buckets();
    const size_t meshCount = std::min(buckets.size(), m->meshes.size());
    const Vec3 mainEye = m->cameraPos;
    for (size_t i = 0; i < count; ++i) {
        const u32 slot = picks[i].slot, level = slot / kGiProbes;
        const Vec3 position = m->giPositionOf(level, m->giCellOf(slot));
        Mat4 views[6];
        Frustum frustums[6];
        u32 frames[6] = {};
        bool room = uploaded < kGiUploadBytes;
        for (u32 f = 0; f < 6 && room; ++f) {
            views[f] = lookAtLH(position, position + kGiForward[f], kGiUp[f]) * perspectiveReversedZ(1.57079633f, 1.0f, 0.05f, 200.0f);
            frustums[f] = Frustum::fromViewProj(views[f]);
            FrameConstants fc = m->vsmFrame;
            std::memcpy(fc.viewProj, &views[f].m[0][0], sizeof(fc.viewProj));
            fc.cameraPos[0] = position.x, fc.cameraPos[1] = position.y, fc.cameraPos[2] = position.z;
            fc.lights[1] = fc.probes[1] = 0; // no per instance picks
            u64 at = 0;
            u8* cpu = m->device.allocUpload(sizeof(fc), kRingAlignment, &at);
            if (!cpu) room = false;
            else std::memcpy(cpu, &fc, sizeof(fc)), frames[f] = static_cast<u32>(at), uploaded += sizeof(fc);
        }
        if (!room) break;
        m->cameraPos = position;
        m->probeFace = true; // leaves out what is smaller than about half a texel
        cullViews(*this, buckets, meshCount, frustums, 6, [&](size_t mesh) { return m->meshes[mesh].bounds; }, m->giCull);
        m->probeFace = false;
        const size_t first = draws.size();
        for (u32 f = 0; f < 6 && room; ++f) {
            gatherVisible(buckets, meshCount, f, m->giCull);
            for (size_t mesh = 0; mesh < meshCount && room; ++mesh) {
                const std::vector<InstanceData>& visible = m->giCull.visible[mesh];
                const GpuMesh& gm = m->meshes[mesh];
                if (visible.empty() || !gm.solid || gm.water || gm.skinned) continue;
                const u64 bytes = visible.size() * sizeof(InstanceData);
                u64 offset = 0;
                u8* cpu = uploaded + bytes <= kGiUploadBytes * 2 ? m->device.allocUpload(bytes, kRingAlignment, &offset) : nullptr;
                if (!cpu) {
                    room = false;
                    break;
                }
                std::memcpy(cpu, visible.data(), bytes);
                uploaded += bytes;
                draws.push_back({static_cast<u32>(mesh), static_cast<u32>(offset), static_cast<u32>(visible.size()), frames[f], f * kGiFaceSize, static_cast<u32>(drawn.size()) * kGiFaceSize});
                for (const InstanceData& inst : visible) shines |= (inst.flags & (31u << kInstanceEmissiveShift)) != 0;
                for (u16 material : gm.materials) {
                    const MaterialGpu& mat = m->materials[material];
                    shines |= mat.emissive[0] > 0.0f || mat.emissive[1] > 0.0f || mat.emissive[2] > 0.0f || (mat.features & kMaterialUnlit);
                }
            }
        }
        if (!room && !drawn.empty()) { // the ring has no space for all of it: next frame
            draws.resize(first);
            break;
        }
        drawn.push_back(slot); // the first one counts with what fits, or a crowded place would never get its light
    }
    m->cameraPos = mainEye;

    const u32 surfacesIndex = m->device.storageBufferIndex(m->giSurfaces), probesIndex = m->device.storageBufferIndex(m->giBuffer);
    const auto textureOf = [&](mkrhi::RenderTarget t) { return m->device.textureIndex(m->device.renderTargetTexture(t)); };
    if (!drawn.empty()) {
        m->giQuiet = 0;
        const f32 none[4] = {};
        const f32 width = static_cast<f32>(kGiFaceSize * 6), height = static_cast<f32>(kGiFaceSize * kGiMaxPerFrame);
        const auto pass = [&](mkrhi::RenderTarget target, u32 output) {
            cmd.beginTarget(target, none, 0.0f, output == 0);
            cmd.useTextures(nullptr, 0);
            cmd.setPipeline(m->giSurface);
            u32 x = ~0u, y = ~0u;
            for (const Draw& d : draws) {
                const GpuMesh& gm = m->meshes[d.mesh];
                if (d.x != x || d.y != y) cmd.setViewport(static_cast<f32>(d.x), static_cast<f32>(d.y), kGiFaceSize, kGiFaceSize), x = d.x, y = d.y;
                ForwardPush push{m->device.uploadBufferIndex(), d.frame, d.offset, 0, 0};
                push.highlight = output;
                push.surface = kAllSurfaces;
                gm.setBox(push);
                cmd.pushConstants(&push, sizeof(push));
                cmd.setVertexBuffer(gm.vertexBuffer, gm.stride());
                cmd.setIndexBuffer(gm.indexBuffer);
                cmd.drawIndexed(gm.indexCount, d.count);
                m->stats.drawCalls += 1;
            }
        };
        pass(m->giNormalT, 0);
        cmd.beginDepthRead(m->giNormalT); // its depth, as bits in a color target: that one compute can read while the others are finished
        cmd.beginTarget(m->giDepthT, nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, width, height);
        cmd.setPipeline(m->ssgiDepth);
        SsgiPush depth;
        depth.textures[0] = m->device.depthTextureIndex(m->giNormalT);
        cmd.pushConstants(&depth, sizeof(depth));
        cmd.draw(3, 1);
        cmd.endTarget(m->giDepthT);
        cmd.endDepthRead(m->giNormalT);
        cmd.endTarget(m->giNormalT);
        pass(m->giAlbedoT, 1);
        cmd.endTarget(m->giAlbedoT);
        if (shines) {
            pass(m->giEmissiveT, 2);
            cmd.endTarget(m->giEmissiveT);
        }
    }
    const bool shadowed = m->drawGiShadow(*this, list);

    // The probes to light: the ones just drawn, then the next in turn
    struct Entry {
        u32 probe, level;
        i32 cell[3];
        u32 fresh, pad[2];
        u16 lights[8];
        u32 pad2[4];
    };
    static_assert(sizeof(Entry) == 64);
    std::vector<Entry> entries;
    std::vector<std::pair<f32, u32>> reach;
    const auto add = [&](u32 slot, bool fresh) {
        const Impl::GiCell cell = m->giCellOf(slot);
        Entry e{};
        e.probe = slot, e.level = slot / kGiProbes, e.cell[0] = cell.x, e.cell[1] = cell.y, e.cell[2] = cell.z, e.fresh = fresh ? 1u : 0u;
        const Vec3 position = m->giPositionOf(e.level, cell);
        reach.clear(); // the lights nearest to it: with hundreds of them a probe would cost as much as the picture
        for (u32 i = 0; i < m->frameLights.size() && i < 0xFFFFu; ++i) reach.push_back({length(m->frameLights[i].position - position) - m->frameLights[i].range, i});
        const size_t lights = std::min<size_t>(reach.size(), std::size(e.lights));
        std::partial_sort(reach.begin(), reach.begin() + static_cast<std::ptrdiff_t>(lights), reach.end());
        for (size_t i = 0; i < std::size(e.lights); ++i) e.lights[i] = i < lights ? static_cast<u16>(reach[i].second) : u16{0xFFFF};
        entries.push_back(e);
    };
    for (u32 slot : drawn) {
        Impl::GiSlot& s = m->giSlots[slot];
        const u32 stamp = m->giStampOf(m->giCellOf(slot));
        add(slot, s.stamp != stamp);
        s = {stamp, 0.0f, 0};
    }
    // Every other frame the finest level, every fourth the next one, the two coarse ones share the rest: what is near the eye follows the light first
    static constexpr u32 kTurns[8] = {0, 1, 0, 2, 0, 1, 0, 3};
    const u32 level = m->giLevels == 1 ? 0 : std::min(kTurns[m->frameSerial % 8], m->giLevels - 1);
    const u32 round = kGiProbes / kGiRelightPerFrame * (m->giLevels == 1 ? 1 : 8); // frames until every probe had its turn
    if (m->giQuiet++ <= round * (static_cast<u32>(std::ceil(4.0f / m->giBlend)) + 4)) { // the light has settled after a few bounces: a still scene costs nothing
        u32& next = m->giNext[level];
        for (u32 i = 0; i < kGiRelightPerFrame; ++i) {
            const u32 slot = level * kGiProbes + next;
            next = (next + 1) % kGiProbes;
            if (m->giSlots[slot].stamp == m->giStampOf(m->giCellOf(slot)) && std::find(drawn.begin(), drawn.end(), slot) == drawn.end()) add(slot, false);
        }
    }
    if (entries.empty()) return;
    struct Sun { f32 viewProj[16]; f32 bias[4]; } sun{};
    std::memcpy(sun.viewProj, &m->giShadowVP.m[0][0], sizeof(sun.viewProj));
    sun.bias[0] = m->giShadowBias[0], sun.bias[1] = m->giShadowBias[1];
    u64 tableAt = 0, sunAt = 0;
    u8* table = m->device.allocUpload(entries.size() * sizeof(Entry), kRingAlignment, &tableAt);
    u8* sunCpu = m->device.allocUpload(sizeof(sun), kRingAlignment, &sunAt);
    if (!table || !sunCpu) { // what was drawn is lost: draw it again
        for (u32 slot : drawn) m->giSlots[slot].stamp = 0;
        return;
    }
    std::memcpy(table, entries.data(), entries.size() * sizeof(Entry));
    std::memcpy(sunCpu, &sun, sizeof(sun));
    ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), static_cast<u32>(tableAt), probesIndex, surfacesIndex};
    for (const mkrhi::Buffer b : {m->giBuffer, m->giSurfaces}) cmd.bufferBarrier(b, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    if (!drawn.empty()) {
        ForwardPush capture = push;
        capture.paletteOffset = textureOf(m->giNormalT), capture.highlight = textureOf(m->giAlbedoT), capture.surface = shines ? textureOf(m->giEmissiveT) : ~0u;
        capture.boxCenter[0] = static_cast<f32>(textureOf(m->giDepthT));
        cmd.setPipeline(m->giCapture);
        cmd.pushConstants(&capture, sizeof(capture));
        cmd.dispatch(static_cast<u32>(drawn.size()), 1, 1);
        cmd.uavBarrier();
    }
    push.paletteOffset = static_cast<u32>(sunAt);
    push.highlight = shadowed ? textureOf(m->giShadowT) : ~0u;
    push.surface = m->giShadowSize;
    push.boxCenter[0] = m->giBlend;
    cmd.setPipeline(m->giRelight);
    cmd.pushConstants(&push, sizeof(push));
    cmd.dispatch(static_cast<u32>(entries.size()), 1, 1); // one group per probe, all in parallel
    for (const mkrhi::Buffer b : {m->giBuffer, m->giSurfaces}) cmd.bufferBarrier(b, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
}

void Renderer::setQualityLevel(u32 level) {
    if (m) m->quality = std::min<u32>(level, 2);
}

u32 Renderer::qualityLevel() const { return m ? m->quality : 2; }

// Volumetric fog (shaders/Fog.hlsl CSMain): one thread per column of the fixed 160 x 90 grid, before the scene pass (a compute pass can't run inside it)
void Renderer::Impl::dispatchFog() {
    if (!volFogAtlas) volFogAtlas = device.createStorageTexture(kFogAtlasWidth, kFogAtlasHeight, mkrhi::Format::Rgba16Float);
    if (!volFogAtlas) return;
    mkrhi::CommandList& cmd = device.cmd();
    beginPass(GpuPass::LightCull);
    FogPush push;
    push.ring = device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(frameOffset);
    push.atlas = device.storageTextureIndex(volFogAtlas);
    push.viewport[0] = static_cast<f32>(volFogFrame++ & 0xFFFFu);
    for (u32 i = 0; i < 4; ++i) push.params[i] = volFogParams[i];
    for (u32 i = 0; i < 4; ++i) push.params2[i] = volFogParams[4 + i];
    cmd.textureBarrier(volFogAtlas, mkrhi::TextureState::ShaderRead, mkrhi::TextureState::UnorderedAccess);
    cmd.setPipeline(fogCs);
    cmd.useTextures({shadowTarget ? device.textureIndex(device.renderTargetTexture(shadowTarget)) : ~0u});
    cmd.pushConstants(&push, sizeof(push));
    cmd.dispatch(160 / 8, (90 + 7) / 8, 1);
    cmd.textureBarrier(volFogAtlas, mkrhi::TextureState::UnorderedAccess, mkrhi::TextureState::ShaderRead);
    volFogDispatched = true;
}

void Renderer::Impl::ensureScene() {
    if (sceneBound) return;
    sceneBound = true;
    shadowPending = false; // no shadow map drawing after binding the main view (this frame's is empty or already drawn)
    mkrhi::CommandList& cmd = device.cmd();
    if (fpActive) dispatchLightCull(); // a compute pass can't run inside the scene pass
    if (volFog && fogCs && fogApply && volFogParams[0] > 0.0f) dispatchFog();
    beginPass(GpuPass::Opaque);
    cmd.beginTarget(mainChain.scene, sceneClear, 0.0f, keepDepth()); // HDR scene target, reversed-Z: far is 0
    sceneChain = &mainChain;
    depthTarget = keepDepth() && device.depthTextureIndex(mainChain.scene) ? mainChain.scene : mkrhi::RenderTarget{};
    depthViewport[0] = sceneViewport[0] * sceneScale;
    depthViewport[1] = sceneViewport[1] * sceneScale;
    depthViewport[2] = std::max(1.0f, sceneViewport[2] * sceneScale);
    depthViewport[3] = std::max(1.0f, sceneViewport[3] * sceneScale);
    cmd.useTextures(sceneTextures.data(), static_cast<u32>(sceneTextures.size()));
    cmd.setViewport(sceneViewport[0] * sceneScale, sceneViewport[1] * sceneScale, std::max(1.0f, sceneViewport[2] * sceneScale),
                    std::max(1.0f, sceneViewport[3] * sceneScale));
    if (sceneSky) drawSky(sceneParams);
    cmd.setPipeline(scenePipeline());
}

// Cascade splitting (docs/DECISIONS.md 2026-10-27 shadows): a bounding sphere per camera slice → orthographic along the light. The sphere radius and center are snapped
// to texels so shadow edges don't shimmer when the camera rotates or moves. 100 m more toward the light so off-screen objects' shadows are received too
void Renderer::Impl::computeCascades(const FrameParams& p, FrameConstants& fc) {
    const ShadowSettings& s = shadowSettings;
    const bool viewNeedsShadow = debugView == DebugView::None || debugView == DebugView::SunOnly || debugView == DebugView::ShadowCascades;
    if (!s.enabled || !viewNeedsShadow || !shadowPipeline) return;
    const u32 cascades = s.cascades, size = s.size;
    if (!shadowTarget || shadowTargetSize != size || shadowTargetCascades != cascades) {
        shadowTarget = device.createDepthTarget(size * std::min(cascades, 2u), size * ((cascades + 1) / 2));
        sunShadowKey = 0;
        shadowTargetSize = size;
        shadowTargetCascades = cascades;
    }
    f32 inv[16];
    invert(&p.viewProj.m[0][0], inv);
    const Vec3 eye = p.cameraPos;
    const Vec3 ahead = normalize(transformPoint(inv, {0.0f, 0.0f, 1.0f}) - eye); // center of the near plane (reversed-Z)
    Vec3 rays[4];
    const f32 corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (u32 i = 0; i < 4; ++i) {
        const Vec3 d = normalize(transformPoint(inv, {corners[i][0], corners[i][1], 1.0f}) - eye);
        rays[i] = d * (1.0f / std::max(dot(d, ahead), 1e-3f)); // movement per unit of forward distance
    }
    f32 splits[kMaxShadowCascades + 1] = {0.0f, cascades == 1 ? s.distance : s.distance * 0.25f, s.distance};
    if (cascades > 2) { // between even and logarithmic (from 1 m)
        for (u32 i = 1; i < cascades; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(cascades);
            const f32 even = s.distance * t, logarithmic = std::pow(s.distance, t);
            splits[i] = even + (logarithmic - even) * s.splitLambda;
        }
        splits[cascades] = s.distance;
    }
    const Vec3 toSun = normalize(p.sunDirection);
    const Vec3 up = std::abs(toSun.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    const Mat4 lightView = lookAtLH({}, toSun * -1.0f, up); // looks along the light direction from the origin (position decided by the ortho box)
    for (u32 c = 0; c < cascades; ++c) {
        Vec3 points[8];
        // With blending, a cascade is also read in the last part of the one before: its box starts there
        const f32 start = c == 0 ? splits[0] : splits[c] - (splits[c] - splits[c - 1]) * s.cascadeBlend;
        for (u32 i = 0; i < 4; ++i) {
            points[i] = eye + rays[i] * std::max(start, 0.1f);
            points[4 + i] = eye + rays[i] * splits[c + 1];
        }
        Vec3 center{};
        for (const Vec3& q : points) center = center + q * 0.125f;
        f32 radius = 0.0f;
        for (const Vec3& q : points) radius = std::max(radius, length(q - center));
        radius = std::ceil(radius * 16.0f) / 16.0f;
        const f32 texel = 2.0f * radius / static_cast<f32>(size);
        Vec3 c0 = transformPoint(&lightView.m[0][0], center);
        c0.x = std::floor(c0.x / texel) * texel;
        c0.y = std::floor(c0.y / texel) * texel;
        const f32 zNear = c0.z - radius - 100.0f, zFar = c0.z + radius;
        Mat4 ortho; // orthographic (reversed-Z: near plane 1, far plane 0)
        ortho.m[0][0] = 1.0f / radius;
        ortho.m[1][1] = 1.0f / radius;
        ortho.m[2][2] = -1.0f / (zFar - zNear);
        ortho.m[3][0] = -c0.x / radius;
        ortho.m[3][1] = -c0.y / radius;
        ortho.m[3][2] = zFar / (zFar - zNear);
        ortho.m[3][3] = 1.0f;
        shadowViewProj[c] = lightView * ortho;
        std::memcpy(c < 2 ? fc.shadowViewProj[c] : fc.shadowViewProjFar[c - 2], &shadowViewProj[c].m[0][0], sizeof(fc.shadowViewProj[0]));
        (c < 2 ? fc.shadowSplits[2 + c] : fc.shadowFar[c]) = texel;
        shadowCasters[c] = Frustum::fromViewProj(shadowViewProj[c]);
        // The mirrored view looks outside the camera's view with this same map: it needs every caster
        if (!reflectionPending) {
            constexpr f32 kReadTexels = 8.0f, kSoftReadTexels = 16.0f; // const-ok: Forward.hlsl cascadeShadow: normal offset 2 + filter 3, soft filter 9.5; rounded up
            shadowCasters[c].addCasterPlanes(Frustum::fromViewProj(p.viewProj), eye, ahead, start, splits[c + 1], toSun * -1.0f,
                                             texel * (s.sunSoftness > 0.0f ? kSoftReadTexels : kReadTexels));
        }
    }
    const f32 fwd[4] = {ahead.x, ahead.y, ahead.z, 0.0f};
    std::memcpy(fc.shadowForward, fwd, sizeof(fwd));
    fc.shadowSplits[0] = splits[1];
    fc.shadowSplits[1] = s.distance;
    if (cascades > 2) fc.shadowFar[0] = splits[2], fc.shadowFar[1] = splits[3];
    fc.shadowFilter[0] = s.cascadeBlend;
    fc.shadowFilter[1] = s.smoothFilter ? 1.0f : 0.0f;
    fc.shadow[0] = device.textureIndex(device.renderTargetTexture(shadowTarget));
    fc.shadow[1] = cascades;
    fc.shadow[2] = size;
    const f32 tanSun = s.sunSoftness > 0.0f ? std::tan(std::min(s.sunSoftness, 10.0f) * 0.01745329f) : 0.0f;
    std::memcpy(&fc.shadow[3], &tanSun, sizeof(f32));
    shadowCascades = cascades;
#ifndef MKRHI_BACKEND_WEBGPU // the pages are picked by a per pixel texture index
    vsm.upload = nullptr;
    if (vsm.settings.enabled && quality > 0) {
        u64 offset = 0;
        vsm.upload = device.allocUpload(sizeof(VirtualShadowPages::Table), kRingAlignment, &offset);
        if (!vsm.upload) {
            warnOverflow(sizeof(VirtualShadowPages::Table));
            return;
        }
        std::memset(vsm.upload, 0xFF, sizeof(VirtualShadowPages::Table)); // no pages until drawShadows fills it
        vsm.eye = eye, vsm.toSun = toSun, vsm.ahead = ahead, vsm.distance = s.distance;
        std::memcpy(vsm.rays, rays, sizeof(rays));
        const u32 at = static_cast<u32>(offset), levels = std::clamp<u32>(vsm.settings.levels, 1, VirtualShadowPages::kMaxLevels);
        std::memcpy(&fc.shadowFilter[2], &at, sizeof(u32));
        std::memcpy(&fc.shadowFilter[3], &levels, sizeof(u32));
    }
#endif
}

void Renderer::Impl::planVirtualShadows(const DrawList& list) {
    u64 global = hashBytes(0x7654321ull, materials.data(), materials.size() * sizeof(MaterialGpu));
    for (const MaterialGpu& mat : materials)
        if (mat.features & (kMaterialWind | kMaterialSurfaceVertex)) {
            global = hashBytes(global, lastWind, sizeof(lastWind));
            break;
        }
    const u64 meshCount = meshes.size();
    global = hashBytes(global, &meshCount, sizeof(meshCount));
    vsm.plan(
        list, meshes.size(), Frustum::fromViewProj(viewProj), global, [&](size_t mesh) { return meshes[mesh].bounds; },
        [&](size_t mesh) { return meshes[mesh].shadow; },
        [&](VirtualShadowPages::Page& page) {
            page.target = device.createDepthTarget(VirtualShadowPages::kPageTexels, VirtualShadowPages::kPageTexels);
            if (!page.target) return false;
            page.texture = device.textureIndex(device.renderTargetTexture(page.target));
            return true;
        });
    vsm.upload = nullptr;
}

void Renderer::setVirtualShadows(const VirtualShadowSettings& settings) {
    if (!m) return;
    VirtualShadowSettings s = settings;
    s.texel = std::clamp(s.texel, 0.0005f, 1.0f);
    s.levels = std::clamp<u32>(s.levels, 1, VirtualShadowPages::kMaxLevels);
    s.pages = std::clamp<u32>(s.pages, 1, 256);
    m->vsm.settings = s;
    m->vsm.stats = {};
}

VirtualShadowStats Renderer::virtualShadowStats() const { return m ? m->vsm.stats : VirtualShadowStats{}; }

bool Renderer::beginReflection(const DrawList& list) {
    if (!m || !m->inFrame || !m->reflectionPending || m->sceneBound || m->inOffscreen) return false;
    bool water = false; // only with a water mesh on screen
    const auto& buckets = list.buckets();
    for (size_t mesh = 0; mesh < buckets.size() && mesh < m->meshes.size() && !water; ++mesh) {
        if (!m->meshes[mesh].water) continue;
        const BoundingSphere b = meshBounds(static_cast<MeshId>(mesh));
        for (const InstanceData& inst : buckets[mesh]) {
            const Vec3 s = inst.scale;
            const Vec3 c = inst.position + rotate(inst.rotation, Vec3{b.center.x * s.x, b.center.y * s.y, b.center.z * s.z});
            if (m->frustum.sphereVisible(c, b.radius * std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)}) + b.margin)) {
                water = true;
                break;
            }
        }
    }
    if (!water) return false;
    m->reflectionPending = false;
    mkrhi::CommandList& cmd = m->device.cmd();
    Impl::PostChain& chain = m->mainChain;
    m->savedFrameOffset = m->frameOffset;
    m->savedFrustum = m->frustum;
    m->savedCameraPos = m->cameraPos;
    m->savedCameraForward = m->cameraForward;
    m->savedClusters = m->fpActive;
    m->frameOffset = m->reflectionFrameOffset;
    m->fpActive = false; // the mirrored view uses the per-object light picks
    m->frustum = Frustum::fromViewProj(m->reflectionViewProj);
    m->cameraPos.y = 2.0f * m->sceneParams.reflectionHeight - m->cameraPos.y;
    m->cameraForward.y = -m->cameraForward.y;

    const u32 w = std::max(1u, chain.width / 2), height = std::max(1u, chain.height / 2);
    cmd.beginTarget(chain.reflection, m->sceneClear, 0.0f, false);
    cmd.useTextures(m->sceneTextures.data(), static_cast<u32>(m->sceneTextures.size()));
    cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(height));
    if (m->sceneSky) m->drawSky(m->sceneParams); // the mirrored sky where nothing else is
    cmd.setPipeline(m->scenePipeline());
    m->sceneBound = true; // the draws go to this target (ensureScene does nothing)
    m->inOffscreen = true;
    return true;
}

void Renderer::endReflection() {
    if (!m || !m->inFrame) return;
    m->device.cmd().endTarget(m->mainChain.reflection);
    m->sceneBound = false;
    m->inOffscreen = false;
    m->frameOffset = m->savedFrameOffset;
    m->frustum = m->savedFrustum;
    m->cameraPos = m->savedCameraPos;
    m->cameraForward = m->savedCameraForward;
    m->fpActive = m->savedClusters;
}

void Renderer::drawShadows(const DrawList& list) {
    if (!m || !m->inFrame || !m->shadowPending || m->sceneBound) return;
    m->shadowPending = false;
    mkrhi::CommandList& cmd = m->device.cmd();
    m->vsm.draws.clear();
    if (m->vsm.upload) m->planVirtualShadows(list);
    bool drawSun = m->shadowCascades != 0, drawLocal = !m->localShadows.empty() && m->localTarget;
    if (m->shadowCache) {
        // Hash of what the passes would draw: every instance and palette of the list (not only the visible ones: one pass over the memory instead of a cull per tile), the material
        // table, the wind (only when a wind material exists) and, per atlas, the light space matrices. A moving camera changes the sun key (cascades follow it), not the local one
        u64 base = 0x1234567ull;
        for (const auto& bucket : list.buckets()) base = hashBytes(base, bucket.data(), bucket.size() * sizeof(InstanceData));
        for (const DrawList::SkinnedItem& item : list.skinned()) {
            base = hashBytes(base, &item.instance, sizeof(InstanceData));
            base = hashBytes(base, list.bones(item), static_cast<size_t>(std::min(item.boneCount, kMaxSkinJoints)) * sizeof(BoneMatrix));
            if (const PackedOffsets* moved = list.offsets(item)) base = hashBytes(base, moved->words.data(), moved->words.size() * sizeof(u32));
        }
        base = hashBytes(base, m->materials.data(), m->materials.size() * sizeof(MaterialGpu));
        for (const MaterialGpu& mat : m->materials)
            if (mat.features & (kMaterialWind | kMaterialSurfaceVertex)) { // both move with time
                base = hashBytes(base, m->lastWind, sizeof(m->lastWind));
                break;
            }
        const u64 meshCount = m->meshes.size();
        base = hashBytes(base, &meshCount, sizeof(meshCount));
        if (drawSun) {
            u64 key = hashBytes(base, m->shadowViewProj, sizeof(Mat4) * m->shadowCascades);
            key = hashBytes(key, m->shadowCasters, sizeof(Frustum) * m->shadowCascades);
            key = hashBytes(key, &m->shadowTargetSize, sizeof(u32)) | 1ull;
            if (key == m->sunShadowKey) drawSun = false, m->shadowFramesSkipped++;
            else m->sunShadowKey = key;
        }
        if (drawLocal) {
            u64 key = base;
            for (const Impl::LocalShadow& ls : m->localShadows) key = hashBytes(key, &ls.viewProj, sizeof(Mat4));
            key = hashBytes(key, &m->localTargetSize, sizeof(u32)) | 1ull;
            if (key == m->localShadowKey) drawLocal = false, m->shadowFramesSkipped++;
            else m->localShadowKey = key;
        }
        if (!drawSun && !drawLocal && m->vsm.draws.empty()) return;
    }
    m->beginPass(GpuPass::Shadow);
    const f32 none[4] = {};
    // What one shadow map tile draws: every instance inside the light space frustum, skinned meshes one by one with their palettes
    const auto& buckets = list.buckets();
    const size_t meshCount = std::min(buckets.size(), m->meshes.size());
    const auto boundsOf = [&](size_t mesh) { return m->meshes[mesh].bounds; };
    std::vector<u32>& palettes = m->shadowPalettes; // ring offset per character, uploaded for the first tile that draws it
    palettes.assign(list.skinned().size(), ~0u);
    const auto drawCasters = [&](const Frustum& frustum, u64 frameOffset, u32 view) { // view: of the cullViews call before
        gatherVisible(buckets, meshCount, view, m->shadowCull);
        for (size_t mesh = 0; mesh < meshCount; ++mesh) {
            const std::vector<InstanceData>& visible = m->shadowCull.visible[mesh];
            if (visible.empty() || !m->meshes[mesh].shadow) continue; // magic, water, thin glass
            const u64 bytes = visible.size() * sizeof(InstanceData);
            u64 offset = 0;
            u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
            if (!cpu) {
                m->warnOverflow(bytes);
                continue;
            }
            std::memcpy(cpu, visible.data(), bytes);
            const GpuMesh& gm = m->meshes[mesh];
            ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(frameOffset), static_cast<u32>(offset), 0, 0};
            gm.setBox(push);
            if (gm.skinned) { // added without a palette (Renderer::drawInstances): bind pose. The ones with palettes are below
                u64 paletteOffset = 0;
                const std::vector<BoneMatrix>& identity = identityPalette();
                u8* palette = m->device.allocUpload(gm.joints * sizeof(BoneMatrix), kRingAlignment, &paletteOffset);
                if (!palette) {
                    m->warnOverflow(gm.joints * sizeof(BoneMatrix));
                    continue;
                }
                std::memcpy(palette, identity.data(), gm.joints * sizeof(BoneMatrix));
                push.paletteOffset = static_cast<u32>(paletteOffset);
                cmd.setPipeline(m->shadowSkin);
            }
            cmd.pushConstants(&push, sizeof(push));
            cmd.setVertexBuffer(gm.vertexBuffer, gm.stride());
            cmd.setIndexBuffer(gm.indexBuffer);
            cmd.drawIndexed(gm.indexCount, static_cast<u32>(visible.size()));
            m->stats.drawCalls += 1;
            if (m->drawMoved(gm, push, static_cast<u32>(visible.size()), [&](const SurfaceShader& s) { return s.shadow[gm.skinned]; }) || gm.skinned)
                cmd.setPipeline(m->shadowPipeline);
        }
        // Skinned meshes: upload the palette per character, one at a time
        bool skinBound = false;
        for (size_t character = 0; character < list.skinned().size(); ++character) {
            const DrawList::SkinnedItem& item = list.skinned()[character];
            if (item.mesh >= m->meshes.size() || !m->meshes[item.mesh].skinned || !m->meshes[item.mesh].shadow) continue;
            const GpuMesh& gm = m->meshes[item.mesh];
            const InstanceData& inst = item.instance;
            const Vec3 s = inst.scale;
            const f32 scale = std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
            const PackedOffsets* moved = list.offsets(item);
            const f32 radius = gm.bounds.radius * DrawList::kSkinnedBoundsScale + (moved ? moved->reach : 0.0f);
            const Vec3 center = inst.position + rotate(inst.rotation, Vec3{gm.bounds.center.x * s.x, gm.bounds.center.y * s.y, gm.bounds.center.z * s.z});
            if (!frustum.sphereVisible(center, radius * scale + gm.bounds.margin)) continue;
            const u64 paletteBytes = static_cast<u64>(std::min(item.boneCount, kMaxSkinJoints)) * sizeof(BoneMatrix);
            u64 paletteOffset = 0, instanceOffset = 0;
            if (palettes[character] == ~0u) {
                if (u8* palette = m->device.allocUpload(paletteBytes, kRingAlignment, &paletteOffset)) {
                    std::memcpy(palette, list.bones(item), paletteBytes);
                    palettes[character] = static_cast<u32>(paletteOffset);
                }
            }
            u8* instance = palettes[character] != ~0u ? m->device.allocUpload(sizeof(InstanceData), kRingAlignment, &instanceOffset) : nullptr;
            if (!instance) {
                m->warnOverflow(paletteBytes);
                continue;
            }
            std::memcpy(instance, &inst, sizeof(InstanceData));
            if (!skinBound) cmd.setPipeline(m->shadowSkin), skinBound = true;
            ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(frameOffset), static_cast<u32>(instanceOffset), 0, 0};
            push.paletteOffset = palettes[character];
            gm.setBox(push);
            push.setOffsets(m->uploadOffsets(moved));
            cmd.pushConstants(&push, sizeof(push));
            cmd.setVertexBuffer(gm.vertexBuffer, gm.stride());
            cmd.setIndexBuffer(gm.indexBuffer);
            cmd.drawIndexed(gm.indexCount, 1);
            m->stats.drawCalls += 1;
            if (m->drawMoved(gm, push, 1, [](const SurfaceShader& s) { return s.shadow[1]; })) cmd.setPipeline(m->shadowSkin);
        }
        if (skinBound) cmd.setPipeline(m->shadowPipeline);
    };
    if (drawSun) {
        cmd.beginTarget(m->shadowTarget, none, 0.0f);
        cmd.useTextures(nullptr, 0); // alpha tests read pooled material textures only
        cmd.setPipeline(m->shadowPipeline);
        const f32 size = static_cast<f32>(m->shadowTargetSize);
        cullViews(*this, buckets, meshCount, m->shadowCasters, m->shadowCascades, boundsOf, m->shadowCull);
        for (u32 c = 0; c < m->shadowCascades; ++c) {
            cmd.setViewport(size * static_cast<f32>(c % 2), size * static_cast<f32>(c / 2), size, size);
            drawCasters(m->shadowCasters[c], m->shadowFrameOffsets[c], c);
        }
        cmd.endTarget(m->shadowTarget);
    }
    for (const VirtualShadowPages::Draw& draw : m->vsm.draws) { // only the pages whose content changed
        FrameConstants fc = m->vsmFrame;
        std::memcpy(fc.viewProj, &draw.viewProj.m[0][0], sizeof(fc.viewProj));
        u64 offset = 0;
        u8* cpu = m->device.allocUpload(sizeof(fc), kRingAlignment, &offset);
        if (!cpu) {
            m->warnOverflow(sizeof(fc));
            m->vsm.pages[draw.page].content = 0;
            continue;
        }
        std::memcpy(cpu, &fc, sizeof(fc));
        const mkrhi::RenderTarget target = m->vsm.pages[draw.page].target;
        cmd.beginTarget(target, none, 0.0f);
        cmd.useTextures(nullptr, 0);
        cmd.setPipeline(m->shadowPipeline);
        const f32 size = static_cast<f32>(VirtualShadowPages::kPageTexels);
        cmd.setViewport(0.0f, 0.0f, size, size);
        const Frustum frustum = Frustum::fromViewProj(draw.viewProj);
        cullViews(*this, buckets, meshCount, &frustum, 1, boundsOf, m->shadowCull);
        drawCasters(frustum, offset, 0);
        cmd.endTarget(target);
    }
    m->vsm.draws.clear();
    if (drawLocal) { // spot and point light tiles in their own atlas
        cmd.beginTarget(m->localTarget, none, 0.0f);
        cmd.useTextures(nullptr, 0);
        cmd.setPipeline(m->shadowPipeline);
        const f32 size = static_cast<f32>(m->localTargetSize);
        Frustum tiles[8];
        for (size_t first = 0; first < m->localShadows.size(); first += std::size(tiles)) {
            const u32 count = static_cast<u32>(std::min(std::size(tiles), m->localShadows.size() - first));
            for (u32 i = 0; i < count; ++i) tiles[i] = Frustum::fromViewProj(m->localShadows[first + i].viewProj);
            cullViews(*this, buckets, meshCount, tiles, count, boundsOf, m->shadowCull);
            for (u32 i = 0; i < count; ++i) {
                const Impl::LocalShadow& ls = m->localShadows[first + i];
                cmd.setViewport(size * static_cast<f32>(ls.tile % 4), size * static_cast<f32>(ls.tile / 4), size, size);
                drawCasters(tiles[i], ls.frameOffset, i);
            }
        }
        cmd.endTarget(m->localTarget);
    }
}

// Decides which lights get shadow tiles this frame (the nearest visible ones that cast shadows, while tiles last) and makes their light space matrices.
// A spot light looks along its direction with a field of view a little wider than the cone (a margin for the filter), a point light renders six 90 degree faces
void Renderer::Impl::planLocalShadows(const FrameParams& p, std::vector<u32>& slotOf) {
    localShadows.clear();
    const u32 budget = std::min(shadowSettings.localSlots, kMaxLocalShadowSlots);
    const bool viewNeedsShadow = debugView == DebugView::None || debugView == DebugView::SunOnly;
    if (!budget || !viewNeedsShadow || !shadowPipeline) return;
    std::vector<ShadowCandidate>& candidates = shadowCandidates;
    candidates.clear();
    const Frustum frustum = Frustum::fromViewProj(p.viewProj);
    for (u32 i = 0; i < frameLights.size(); ++i) {
        const PointLight& l = frameLights[i];
        if (!l.castShadow || l.range <= 0.0f || !frustum.sphereVisible(l.position, l.range)) continue;
        candidates.push_back({length(l.position - p.cameraPos), i});
    }
    if (candidates.empty()) return;
    std::sort(candidates.begin(), candidates.end(), [](const ShadowCandidate& a, const ShadowCandidate& b) { return a.distance < b.distance; });
    const u32 size = std::clamp<u32>(shadowSettings.localSize, 128, 2048);
    u32 used = 0;
    for (const ShadowCandidate& c : candidates) {
        const PointLight& l = frameLights[c.light];
        const bool spot = l.outerAngle > 0.0f;
        const u32 need = spot ? 1u : 6u;
        if (used + need > budget) continue;
        slotOf[c.light] = used;
        const f32 margin = 1.0f + 6.0f / static_cast<f32>(size);
        const f32 zNear = std::max(0.05f, l.range * 0.01f);
        for (u32 face = 0; face < need; ++face) {
            Vec3 dir, up{0.0f, 1.0f, 0.0f};
            f32 tanHalf = margin;
            if (spot) {
                dir = normalize(l.direction);
                if (std::abs(dir.y) > 0.99f) up = {0.0f, 0.0f, 1.0f};
                tanHalf = std::tan(std::min(l.outerAngle, 1.45f)) * margin;
            } else {
                static const Vec3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                dir = dirs[face];
                if (face == 2 || face == 3) up = {0.0f, 0.0f, 1.0f};
            }
            LocalShadow ls;
            ls.viewProj = lookAtLH(l.position, l.position + dir, up) * perspectiveReversedZ(2.0f * std::atan(tanHalf), 1.0f, zNear, l.range);
            ls.tile = used + face;
            ls.texelPerMeter = 2.0f * tanHalf / static_cast<f32>(size);
            ls.zNear = zNear;
            ls.zFar = l.range;
            localShadows.push_back(ls);
        }
        used += need;
    }
    if (localShadows.empty()) return;
    if (!localTarget || localTargetSize != size || localTargetSlots != budget) {
        if (localTarget) device.destroyRenderTarget(localTarget);
        localTarget = device.createDepthTarget(size * 4, size * ((budget + 3) / 4));
        localShadowKey = 0;
        localTargetSize = size;
        localTargetSlots = budget;
    }
    if (!localTarget) localShadows.clear();
}

void Renderer::Impl::writeFrameConstants(const FrameParams& p, u64* offset, bool withShadows, bool mainView) {
    FrameConstants fc{};
    Mat4 viewProj = p.viewProj; // the main view with TAA gets a sub-pixel shift of the projection (clip x += jx * w), the shadow passes and others none
    if (mainView) {
        const bool temporal = resolution.upscaler == Upscaler::Temporal && taaUpscale;
        taaOn = (temporal || (taa && (sceneScale >= 0.999f || resolution.upscaler == Upscaler::Edge))) && !photoFrame && withShadows && debugView == DebugView::None &&
                device.depthTextureIndex(mainChain.scene) != 0;
        taaJitter[0] = taaJitter[1] = 0.0f;
        if (taaOn || motionBlur) taaCurVP = p.viewProj; // the velocity pass (TAA and motion blur) reprojects with it
        if (taaOn) {
            // The smaller the picture, the more jitter positions it takes to cover every output pixel
            const u32 phases = static_cast<u32>(std::clamp(8.0f / std::max(sceneScale * sceneScale, 0.01f), 8.0f, 32.0f));
            const u32 index = history().frame % phases + 1;
            taaJitter[0] = (halton(index, 2) - 0.5f) * 2.0f / std::max(1.0f, sceneViewport[2] * sceneScale);
            taaJitter[1] = (halton(index, 3) - 0.5f) * 2.0f / std::max(1.0f, sceneViewport[3] * sceneScale);
            for (u32 r = 0; r < 4; ++r) {
                viewProj.m[r][0] += taaJitter[0] * viewProj.m[r][3];
                viewProj.m[r][1] += taaJitter[1] * viewProj.m[r][3];
            }
        }
    }
    std::memcpy(fc.viewProj, viewProj.m, sizeof(fc.viewProj));
    const Vec3 sun = normalize(p.sunDirection);
    const f32 cameraPos[4] = {p.cameraPos.x, p.cameraPos.y, p.cameraPos.z, 0.0f};
    const f32 sunDir[4] = {sun.x, sun.y, sun.z, 0.0f};
    const f32 sunColor[4] = {p.sunColor.x, p.sunColor.y, p.sunColor.z, 0.0f};
    const f32 skyColor[4] = {p.skyColor.x, p.skyColor.y, p.skyColor.z, 0.0f};
    const f32 groundColor[4] = {p.groundColor.x, p.groundColor.y, p.groundColor.z, 0.0f};
    const f32 fogColor[4] = {p.fogColor.x, p.fogColor.y, p.fogColor.z, p.fogDensity};
    const f32 tint[4] = {p.tintColor.x, p.tintColor.y, p.tintColor.z, std::clamp(p.tintAmount, 0.0f, 1.0f)};
    std::memcpy(fc.cameraPos, cameraPos, sizeof(cameraPos));
    std::memcpy(fc.sunDir, sunDir, sizeof(sunDir));
    std::memcpy(fc.sunColor, sunColor, sizeof(sunColor));
    std::memcpy(fc.skyColor, skyColor, sizeof(skyColor));
    std::memcpy(fc.groundColor, groundColor, sizeof(groundColor));
    std::memcpy(fc.fogColor, fogColor, sizeof(fogColor));
    std::memcpy(fc.screenTint, tint, sizeof(tint));
    Vec3 wind{p.windDirection.x, 0.0f, p.windDirection.z};
    const f32 windLength = std::sqrt(wind.x * wind.x + wind.z * wind.z);
    wind = windLength > 1e-6f ? wind * (1.0f / windLength) : Vec3{1.0f, 0.0f, 0.0f};
    const f32 windValues[4] = {wind.x, wind.z, std::max(p.windStrength, 0.0f), p.time};
    std::memcpy(fc.wind, windValues, sizeof(windValues));
    std::memcpy(lastWind, windValues, sizeof(windValues));
    fc.style[0] = device.textureIndex(toonRamp);
    std::memcpy(&fc.style[1], &hatchSpacing, sizeof(f32));
    std::memcpy(&fc.style[2], &hatchStrength, sizeof(f32));
    std::memcpy(&fc.style[3], &hatchThreshold, sizeof(f32));
    invert(&viewProj.m[0][0], fc.invViewProj);
    linearDepthParams(viewProj.m, fc.depthParams);
    // The view direction (water depth, cluster slices); computeCascades writes the same value, but only with shadows on
    const Vec3 ahead = normalize(transformPoint(fc.invViewProj, {0.0f, 0.0f, 1.0f}) - p.cameraPos); // center of the near plane (reversed-Z)
    const f32 viewForward[4] = {ahead.x, ahead.y, ahead.z, 0.0f};
    std::memcpy(fc.shadowForward, viewForward, sizeof(viewForward));
    if (mainView)
        for (u32 i = 0; i < 4; ++i) viewRect[i] = i < 2 ? sceneViewport[i] * sceneScale : std::max(1.0f, sceneViewport[i] * sceneScale);
    std::memcpy(fc.waterView, viewRect, sizeof(viewRect));
    if (waterMaterials && p.ripples && p.rippleCount) {
        struct RippleGpu {
            f32 position[3], age, strength, spare[3];
        };
        static_assert(sizeof(RippleGpu) == 32);
        RippleGpu table[kMaxRipplesPerFrame] = {};
        const u32 count = std::min(p.rippleCount, kMaxRipplesPerFrame);
        for (u32 i = 0; i < count; ++i) {
            const Ripple& r = p.ripples[i];
            table[i] = {{r.position.x, r.position.y, r.position.z}, std::max(r.age, 0.0f), std::max(r.strength, 0.0f), {}};
        }
        u64 rippleOffset = 0;
        if (u8* dst = device.allocUpload(count * sizeof(RippleGpu), kRingAlignment, &rippleOffset)) {
            std::memcpy(dst, table, count * sizeof(RippleGpu));
            fc.water[0] = static_cast<u32>(rippleOffset);
            fc.water[1] = count;
        } else {
            warnOverflow(count * sizeof(RippleGpu));
        }
    }
    if (p.waterAreas && p.waterAreaCount) {
        struct AreaGpu {
            f32 min[3], caustics, max[3], wetBand, flow[3], spare;
        };
        static_assert(sizeof(AreaGpu) == 48);
        AreaGpu table[kMaxWaterAreas] = {};
        const u32 count = std::min(p.waterAreaCount, kMaxWaterAreas);
        for (u32 i = 0; i < count; ++i) {
            const WaterArea& a = p.waterAreas[i];
            table[i] = {{a.min.x, a.min.y, a.min.z}, std::max(a.caustics, 0.0f), {a.max.x, a.max.y, a.max.z},
                        std::max(a.wetBand, 0.0f), {a.flow.x, a.flow.y, a.flow.z}, 0.0f};
        }
        u64 areaOffset = 0;
        if (u8* dst = device.allocUpload(count * sizeof(AreaGpu), kRingAlignment, &areaOffset)) {
            std::memcpy(dst, table, count * sizeof(AreaGpu));
            fc.water[2] = static_cast<u32>(areaOffset);
            fc.water[3] = count;
        } else {
            warnOverflow(count * sizeof(AreaGpu));
        }
    }
    fc.waterPlane[0] = p.reflectionHeight;
    fc.waterPlane[1] = reflectionClip ? 1.0f : 0.0f;
    fc.water2[1] = physicalShading ? 1u : 0u;
    if (mainView && reflectionPending) fc.water2[0] = device.textureIndex(device.renderTargetTexture(mainChain.reflection)) + 1;
    const f32 heightFog[4] = {std::max(p.heightFogDensity, 0.0f), p.heightFogBase, std::max(p.heightFogFalloff, 1e-3f),
                              std::clamp(p.heightFogMaxOpacity, 0.0f, 1.0f)};
    std::memcpy(fc.heightFog, heightFog, sizeof(heightFog));
    if (p.environment && p.environment <= environments.size()) {
        const Environment& e = environments[p.environment - 1];
        const u32 env[4] = {e.sky, e.reflect, e.reflectMips, 1u};
        std::memcpy(fc.env, env, sizeof(env));
        const f32 params[4] = {std::max(p.environmentIntensity, 0.0f), std::cos(p.environmentRotation), std::sin(p.environmentRotation), 0.0f};
        std::memcpy(fc.envParams, params, sizeof(params));
        for (u32 i = 0; i < 9; ++i) std::memcpy(fc.sh[i], e.sh[i], sizeof(e.sh[i]));
    } else if (p.proceduralSky.enabled) {
        const ProceduralSky& s = p.proceduralSky;
        const SkyLight light = proceduralSkyLight(s, p.sunDirection, p.sunColor, p.groundColor);
        fc.env[3] = 2;
        fc.envParams[0] = 1.0f; // the SH already has the intensity
        fc.envParams[1] = 1.0f;
        for (u32 i = 0; i < 9; ++i) std::memcpy(fc.sh[i], light.sh[i], sizeof(light.sh[i]));
        fc.sky[0] = std::clamp(s.haze, 0.0f, 10.0f);
        fc.sky[1] = s.sunDiskSize > 0.0f ? std::cos(std::min(s.sunDiskSize, 90.0f) * 0.5f * 0.017453293f) : 2.0f;
        fc.sky[2] = std::max(s.sunDiskBrightness, 0.0f);
        fc.sky[3] = std::max(s.intensity, 0.0f);
        // What reads the plain sky color (volumetric fog) gets the light from above; the distance fog the horizon
        const f32 up[4] = {light.up.x, light.up.y, light.up.z, 0.0f};
        std::memcpy(fc.skyColor, up, sizeof(up));
        if (s.fog) std::memcpy(fc.fogColor, &light.horizon.x, 3 * sizeof(f32));
    }
    // Reflection probes: kept on the CPU, which picks the nearest per instance (drawInstances); the shaders only see the count
    frameProbes.clear();
    for (u32 i = 0; p.probes && i < p.probeCount && frameProbes.size() < kMaxReflectionProbes; ++i) {
        const ReflectionProbe& probe = p.probes[i];
        if (probe.id && probe.id <= probes.size()) frameProbes.push_back({probe.position, probe.halfExtents, probes[probe.id - 1]});
    }
    fc.probes[1] = static_cast<u32>(frameProbes.size());
    if (probeBlend > 0.0f && !frameProbes.empty()) { // per pixel blending reads the boxes: 32 bytes each, position, cube + 1, half extents
        struct ProbeGpu { f32 position[3]; u32 cube; f32 halfExtents[3]; u32 pad; };
        u64 tableOffset = 0;
        if (u8* dst = device.allocUpload(frameProbes.size() * sizeof(ProbeGpu), kRingAlignment, &tableOffset)) {
            for (size_t i = 0; i < frameProbes.size(); ++i) {
                const ProbePick& probe = frameProbes[i];
                const ProbeGpu gpu{{probe.position.x, probe.position.y, probe.position.z}, probe.cube + 1,
                                   {probe.halfExtents.x, probe.halfExtents.y, probe.halfExtents.z}, 0};
                std::memcpy(dst + i * sizeof(ProbeGpu), &gpu, sizeof(gpu));
            }
            fc.probes[0] = static_cast<u32>(tableOffset) + 1;
            std::memcpy(&fc.probes[3], &probeBlend, sizeof(f32));
        } else {
            warnOverflow(frameProbes.size() * sizeof(ProbeGpu));
        }
    }
    if (mainView && withShadows && resolution.upscaler != Upscaler::Bilinear && sceneScale < 0.999f) {
        const f32 gradScale = sceneScale * (resolution.upscaler == Upscaler::Temporal && taaOn ? 0.75f : 1.0f);
        std::memcpy(&fc.probes[2], &gradScale, sizeof(f32));
    }
    // Forward+ only for the main view and a perspective projection (the cluster rays assume one); others keep the 8-bit per-object picks
    if (mainView) fpActive = false;
    const u32 submitted = p.lights ? p.lightCount : 0u;
    if (mainView) { // automatic: on above the threshold, off again below 90% of it (no flicker around it)
        const u32 on = forwardPlus.autoLights, off = on - on / 10;
        fpAutoOn = forwardPlus.automatic && (fpAutoOn ? submitted > off : submitted > on);
    }
    const bool wantClusters = mainView && (forwardPlus.enabled || fpAutoOn) && cullPipeline && fc.depthParams[3] == 1.0f;
    const u32 lightLimit = wantClusters ? forwardPlus.maxLights : kMaxPointLights;
    frameLights.assign(p.lights, p.lights + std::min(submitted, lightLimit));
    for (PointLight& l : frameLights) // an area light reaches its range from its edges: culling and picking see the wider circle
        if (l.areaWidth > 0.0f && l.areaHeight > 0.0f) l.range += 0.5f * std::sqrt(l.areaWidth * l.areaWidth + l.areaHeight * l.areaHeight);
    bool lightsDropped = false; // no room in the upload ring for the light table
    if (!frameLights.empty()) {
        std::vector<u32>& slotOf = lightSlots;
        slotOf.assign(frameLights.size(), 0xFFFFFFFFu);
        if (mainView && withShadows) planLocalShadows(p, slotOf);
        std::vector<LightGpu>& table = lightTable;
        table.clear();
        u32 lightIndex = 0;
        for (const PointLight& l : frameLights)
        {
            LightGpu g{{l.position.x, l.position.y, l.position.z}, std::max(l.range, 1e-3f), {l.color.x, l.color.y, l.color.z}, 0, {0.0f, -1.0f, 0.0f}, 0, slotOf[lightIndex], quality >= 2 ? std::max(l.shadowSize, 0.0f) : 0.0f, {0, 0}};
            ++lightIndex;
            if (l.outerAngle > 0.0f) {
                const f32 outer = std::min(l.outerAngle, 1.55f), inner = std::clamp(l.innerAngle, 0.0f, outer);
                const auto unorm = [](f32 v) { return static_cast<u32>(std::lround(std::clamp(v, 0.0f, 1.0f) * 65535.0f)); };
                const Vec3 d = normalize(l.direction);
                g.direction[0] = d.x, g.direction[1] = d.y, g.direction[2] = d.z;
                g.cone = std::max(unorm(std::cos(outer)), 1u) | unorm(std::cos(inner)) << 16;
                g.cookie = l.cookie;
            } else if (l.areaWidth > 0.0f && l.areaHeight > 0.0f) { // rectangle: faces direction; the right axis goes where a cookie would
                const Vec3 n = normalize(l.direction);
                Vec3 right = l.areaRight - n * dot(l.areaRight, n);
                if (dot(right, right) < 1.0e-6f) right = std::abs(n.y) < 0.99f ? cross(Vec3{0, 1, 0}, n) : cross(Vec3{1, 0, 0}, n);
                right = normalize(right);
                g.direction[0] = n.x, g.direction[1] = n.y, g.direction[2] = n.z;
                g.cookie = packLightAxis(right);
                const f32 size[2] = {l.areaWidth, l.areaHeight};
                std::memcpy(g.pad, size, sizeof(size));
            }
            table.push_back(g);
        }
        u64 tableOffset = 0;
        const u64 bytes = table.size() * sizeof(LightGpu);
        if (u8* cpu = device.allocUpload(bytes, kRingAlignment, &tableOffset)) {
            std::memcpy(cpu, table.data(), bytes);
            fc.lights[0] = static_cast<u32>(tableOffset);
            fc.lights[1] = static_cast<u32>(table.size());
            if (!localShadows.empty()) { // the shadow table: per tile the light space matrix, the atlas rectangle (uv) and the texel size
                const u32 rows = (localTargetSlots + 3) / 4;
                std::vector<LocalShadowGpu>& shadowTable = localShadowTable;
                shadowTable.assign(localShadows.size(), {});
                for (size_t i = 0; i < localShadows.size(); ++i) {
                    const LocalShadow& ls = localShadows[i];
                    LocalShadowGpu& g = shadowTable[i];
                    std::memcpy(g.viewProj, &ls.viewProj.m[0][0], sizeof(g.viewProj));
                    g.rect[0] = static_cast<f32>(ls.tile % 4) / 4.0f, g.rect[1] = static_cast<f32>(ls.tile / 4) / static_cast<f32>(rows);
                    g.rect[2] = 0.25f, g.rect[3] = 1.0f / static_cast<f32>(rows);
                    g.params[0] = ls.texelPerMeter, g.params[1] = ls.zNear, g.params[2] = static_cast<f32>(localTargetSize), g.params[3] = ls.zFar;
                }
                u64 shadowOffset = 0;
                const u64 shadowBytes = shadowTable.size() * sizeof(LocalShadowGpu);
                if (u8* dst = device.allocUpload(shadowBytes, kRingAlignment, &shadowOffset)) {
                    std::memcpy(dst, shadowTable.data(), shadowBytes);
                    fc.lights[2] = static_cast<u32>(shadowOffset);
                    fc.lights[3] = device.textureIndex(device.renderTargetTexture(localTarget));
                } else {
                    warnOverflow(shadowBytes);
                    localShadows.clear();
                }
            }
        } else {
            warnOverflow(bytes);
            frameLights.clear();
            lightsDropped = true;
        }
    }
    if (wantClusters && !frameLights.empty()) {
        const f32 scale = sceneScale;
        const ClusterGrid grid = makeClusterGrid(static_cast<u32>(std::max(1.0f, sceneViewport[2] * scale)),
                                                 static_cast<u32>(std::max(1.0f, sceneViewport[3] * scale)), forwardPlus.tilePx,
                                                 forwardPlus.slices, forwardPlus.zNear, forwardPlus.zFar);
        const u32 maxPer = std::clamp(forwardPlus.maxPerCluster, 4u, 256u);
        if (ensureClusterBuffer(static_cast<u64>(grid.count()) * clusterStride(maxPer) * 4)) {
            // The cull pass and the pixel shader both measure depth along this direction. computeCascades writes the same value, but only with shadows on
            fc.cluster[0] = device.bufferIndex(clusterBuffer) + 1;
            fc.cluster[1] = grid.tilesX;
            fc.cluster[2] = grid.tilesY;
            fc.cluster[3] = grid.slices;
            fc.clusterView[0] = sceneViewport[0] * scale;
            fc.clusterView[1] = sceneViewport[1] * scale;
            fc.clusterView[2] = grid.zNear;
            fc.clusterView[3] = grid.zFar;
            fc.cluster2[0] = grid.tilePx;
            fc.cluster2[1] = maxPer;
            fpActive = true;
            fpGrid = grid;
            fpMaxPerCluster = maxPer;
            fpLightCount = static_cast<u32>(frameLights.size());
            fpLightOffset = fc.lights[0];
        }
    }
    if (giOn && giBuffer) { // probe GI: every view reads it
        if (giTableFrame != frameSerial) {
            struct Table { i32 levels[kGiMaxLevels][4]; f32 eye[4]; } table{};
            for (u32 l = 0; l < giLevels; ++l) table.levels[l][0] = giBase[l].x, table.levels[l][1] = giBase[l].y, table.levels[l][2] = giBase[l].z;
            table.eye[0] = giEye.x, table.eye[1] = giEye.y, table.eye[2] = giEye.z;
            if (u8* cpu = device.allocUpload(sizeof(table), kRingAlignment, &giTableOffset)) std::memcpy(cpu, &table, sizeof(table)), giTableFrame = frameSerial;
        }
        if (giTableFrame == frameSerial) {
            fc.giOrigin[0] = giOrigin.x, fc.giOrigin[1] = giOrigin.y, fc.giOrigin[2] = giOrigin.z, fc.giOrigin[3] = giStrength;
            fc.giSpacing[0] = giSpacing.x, fc.giSpacing[1] = giSpacing.y, fc.giSpacing[2] = giSpacing.z, fc.giSpacing[3] = static_cast<f32>(giGridNumber);
            fc.giGrid[0] = device.bufferIndex(giBuffer) + 1, fc.giGrid[1] = giLevels, fc.giGrid[2] = static_cast<u32>(giTableOffset), fc.giGrid[3] = giFollow ? 1u : 0u;
        }
    }
    if (mainView && !fpActive && frameLights.size() > kMaxPointLights) frameLights.resize(kMaxPointLights); // 8-bit picks
    if (mainView) {
        lightStatsLast = {submitted, static_cast<u32>(frameLights.size())};
        if (submitted > frameLights.size() && !lightsDropped && !lightLimitWarned) {
            MKRHI_WARN("%u point lights submitted, %zu used: the limit is %u %s", submitted, frameLights.size(), lightLimit,
                       fpActive ? "(Forward+ maxLights)"
                                : "(per frame without Forward+; Forward+ lifts it where compute is supported, in a perspective main view)");
            lightLimitWarned = true;
        } else if (!lightsDropped && submitted <= frameLights.size()) {
            lightLimitWarned = false;
        }
    }
    if (withShadows) computeCascades(p, fc);
    std::memcpy(fc.shadowOrigin, &p.cameraPos, sizeof(f32) * 3);
    fc.materials[0] = static_cast<u32>(materialOffset);
    fc.materials[1] = frameMaterials;
    lastFrameTextures = {withShadows && shadowCascades ? fc.shadow[0] : kNoTexture, fc.env[3] == 1 ? fc.env[0] : kNoTexture,
                         fc.env[3] == 1 ? fc.env[1] : kNoTexture, fc.style[0]};
    if (mainView) vsmFrame = fc; // complete now: the page passes copy it
    if (mainView) plainFrames.clear();
    if (u8* cpu = device.allocUpload(sizeof(fc), kRingAlignment, offset)) {
        std::memcpy(cpu, &fc, sizeof(fc));
        // Every field that Forward.hlsl tests behind !kPlain; probe GI has a plain shader of its own
        const bool area = std::any_of(frameLights.begin(), frameLights.end(), [](const PointLight& l) { return l.areaWidth > 0.0f && l.areaHeight > 0.0f; });
        const bool shadowExtras = fc.shadow[1] && (fc.shadow[3] || fc.shadowFilter[0] > 0.0f || fc.shadowFilter[1] > 0.0f || std::bit_cast<u32>(fc.shadowFilter[3]));
        if (!area && !shadowExtras && !fc.lights[3] && !fc.cluster[0] && !fc.probes[0] && fc.env[3] != 2 && fc.heightFog[0] <= 0.0f &&
            !fc.water[3] && fc.waterPlane[1] == 0.0f && !fc.water2[1])
            if (!fc.giGrid[0] || forwardLook[kLookPlainGi][0][0][0]) plainFrames.push_back({*offset, fc.giGrid[0] ? kLookPlainGi : kLookPlain});
    } else {
        warnOverflow(sizeof(fc));
    }
}

void Renderer::Impl::drawSky(const FrameParams& p) {
    mkrhi::CommandList& cmd = device.cmd(); // without an environment the shader draws the fog → sky color gradient
    cmd.setPipeline(sky);
    const ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), 0, 0, 0};
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    stats.drawCalls += 1;
}

u32 Renderer::createEnvironment(const EnvironmentData& d) {
    if (!m || !d.sky || !d.reflect || !d.skySize || !d.reflectSize || !d.reflectMips) return 0;
    Impl::Environment e;
    mkrhi::TextureInit sky;
    sky.width = sky.height = d.skySize;
    sky.format = mkrhi::Format::Rgb9e5;
    sky.data = d.sky;
    sky.cube = true;
    mkrhi::TextureInit reflect;
    reflect.width = reflect.height = d.reflectSize;
    reflect.mipLevels = d.reflectMips;
    reflect.format = mkrhi::Format::Rgb9e5;
    reflect.data = d.reflect;
    reflect.cube = true;
    e.sky = createTexture(sky);
    e.reflect = createTexture(reflect);
    e.reflectMips = d.reflectMips;
    std::memcpy(e.sh, d.sh, sizeof(e.sh));
    m->environments.push_back(e);
    return static_cast<u32>(m->environments.size());
}

u32 Renderer::createProbe(u32 size, u32 mips, const u32* reflect) {
    if (!m || !reflect || !size || !mips || mips > 255) return 0;
    mkrhi::TextureInit init;
    init.width = init.height = size;
    init.mipLevels = mips;
    init.format = mkrhi::Format::Rgb9e5;
    init.data = reflect;
    init.cube = true;
    m->probes.push_back(createTexture(init) | (mips << 24));
    return static_cast<u32>(m->probes.size());
}

u32 Renderer::createLut(const f32* rgb) {
    if (!m || !rgb) return 0;
    Impl::Lut lut;
    lut.rgb.assign(rgb, rgb + static_cast<size_t>(kLutSize) * kLutSize * kLutSize * 3);
    lut.texture = m->device.createTexture(kLutWidth, kLutSize, mkrhi::Format::Rgba8Unorm);
    m->luts.push_back(std::move(lut));
    m->uploadLut(static_cast<u32>(m->luts.size() - 1));
    return static_cast<u32>(m->luts.size() - 1);
}

void Renderer::Impl::uploadLut(u32 index) {
    const Lut& lut = luts[index];
    TextureUpload u;
    u.texture = lut.texture;
    u.bpp = 4;
    u.x = u.y = 0;
    u.w = kLutWidth;
    u.h = kLutSize;
    u.pixels.resize(static_cast<size_t>(kLutWidth) * kLutSize * 4);
    for (u32 b = 0; b < kLutSize; ++b)
        for (u32 g = 0; g < kLutSize; ++g)
            for (u32 r = 0; r < kLutSize; ++r) {
                const size_t cell = (static_cast<size_t>(b) * kLutSize + g) * kLutSize + r;
                f32 c[3] = {lut.rgb[cell * 3], lut.rgb[cell * 3 + 1], lut.rgb[cell * 3 + 2]};
                daltonize(postOptions.colorBlind, c);
                u8* px = &u.pixels[(static_cast<size_t>(g) * kLutWidth + b * kLutSize + r) * 4];
                for (u32 i = 0; i < 3; ++i) px[i] = static_cast<u8>(std::clamp(c[i], 0.0f, 1.0f) * 255.0f + 0.5f);
                px[3] = 255;
            }
    uploads.push_back(std::move(u));
}

void Renderer::setPostOptions(const PostOptions& options) {
    if (!m) return;
    const bool relut = options.colorBlind != m->postOptions.colorBlind;
    m->postOptions = options;
    m->postOptions.brightness = std::clamp(options.brightness, 0.1f, 4.0f);
    if (relut)
        for (u32 i = 0; i < m->luts.size(); ++i) m->uploadLut(i);
}

const PostOptions& Renderer::postOptions() const {
    static const PostOptions none{};
    return m ? m->postOptions : none;
}

void Renderer::Impl::resizeChain(PostChain& chain, u32 width, u32 height) {
    device.destroyRenderTarget(chain.scene);
    device.destroyRenderTarget(chain.refraction), chain.refraction = {};
    device.destroyRenderTarget(chain.reflection), chain.reflection = {};
    for (mkrhi::RenderTarget& b : chain.bloom) device.destroyRenderTarget(b), b = {};
    if (&chain == &mainChain) {
        for (mkrhi::RenderTarget& t : ssaoTarget) device.destroyRenderTarget(t), t = {};
        ssaoSize[0] = ssaoSize[1] = 0;
        device.destroyRenderTarget(mbOut), mbOut = {};
        for (mkrhi::RenderTarget* t : {&ssrNormalT, &ssrHitT, &ssrOut}) device.destroyRenderTarget(*t), *t = {};
        ssrSize[0] = ssrSize[1] = 0;
        destroySsgiTargets();
        device.destroyRenderTarget(dofCocTarget), dofCocTarget = {};
        device.destroyRenderTarget(dofOut), dofOut = {};
        dofSize[0] = dofSize[1] = 0;
        dropHistory(0);
        device.destroyRenderTarget(taaVel), taaVel = {};
        taaSize[0] = taaSize[1] = 0;
        device.destroyRenderTarget(shaftTarget), shaftTarget = {};
        shaftSize[0] = shaftSize[1] = 0;
        device.destroyRenderTarget(uiBehind), uiBehind = {};
        for (mkrhi::RenderTarget& t : uiLayers) device.destroyRenderTarget(t), t = {};
        for (auto& pair : uiShrunk)
            for (mkrhi::RenderTarget& t : pair) device.destroyRenderTarget(t), t = {};
    }
    chain.scene = device.createRenderTarget(width, height, mkrhi::TargetKind::Scene);
    chain.width = width;
    chain.height = height;
}

// Dynamic resolution controller: GPU time lags 2 frames so it's averaged, and after a change it waits a few frames for the result.
// When over, assumes time is proportional to scale² (pixel count) and corrects in one step; with plenty of headroom it raises slowly (a 75~95% band prevents oscillation)
void Renderer::Impl::updateResolution() {
    const ResolutionSettings& r = resolution;
    const f32 top = std::clamp(r.maxScale, 0.25f, 1.0f), bottom = std::clamp(std::min(r.minScale, top), 0.25f, 1.0f);
    if (!r.dynamic) {
        renderScale = top;
        return;
    }
    renderScale = std::clamp(renderScale, bottom, top);
    const mkrhi::GpuTimes& gpu = device.gpuTimes();
    if (!gpu.valid || gpu.frameMs <= 0.0f || r.budgetMs <= 0.0f) return;
    gpuAverage = gpuAverage > 0.0f ? gpuAverage * 0.8f + gpu.frameMs * 0.2f : gpu.frameMs;
    if (scaleCooldown) {
        --scaleCooldown;
        return;
    }
    f32 next = renderScale;
    if (gpuAverage > r.budgetMs * 0.95f) next = renderScale * std::sqrt(r.budgetMs * 0.85f / gpuAverage);
    else if (gpuAverage < r.budgetMs * 0.75f) next = renderScale + 0.02f;
    next = std::clamp(std::round(next * 64.0f) / 64.0f, bottom, top); // in 1/64 steps (small jitter is dropped)
    if (next != renderScale) {
        renderScale = next;
        gpuAverage = 0.0f;
        scaleCooldown = 8;
    }
}

void Renderer::setDynamicResolution(bool dynamic, f32 minScale, f32 budgetMs, f32 sharpness) {
    if (!m) return;
    m->resolution.dynamic = dynamic;
    m->resolution.minScale = minScale;
    m->resolution.budgetMs = budgetMs;
    m->resolution.sharpness = sharpness;
}

void Renderer::setRenderScale(f32 maxScale) {
    if (m) m->resolution.maxScale = std::clamp(maxScale, 0.25f, 1.0f);
}

void Renderer::setUpscaler(Upscaler upscaler) {
    if (m) m->resolution.upscaler = upscaler;
}

void Renderer::setProbeBlend(f32 distance) {
    if (m) m->probeBlend = std::max(distance, 0.0f);
}

const ResolutionSettings& Renderer::resolution() const {
    static const ResolutionSettings none{};
    return m ? m->resolution : none;
}

void Renderer::Impl::ensureBloom(PostChain& chain) {
    if (chain.bloom[0]) return;
    for (u32 i = 0; i < kBloomLevels; ++i) {
        chain.bloomSize[i][0] = std::max(1u, chain.width / chain.boost >> (i + 1)); // a photo's glow is as wide as on screen
        chain.bloomSize[i][1] = std::max(1u, chain.height / chain.boost >> (i + 1));
        chain.bloom[i] = device.createRenderTarget(chain.bloomSize[i][0], chain.bloomSize[i][1], mkrhi::TargetKind::Hdr);
    }
}

void Renderer::Impl::runPost(PostChain& chain, const PostParams& post, const f32 rect[4], mkrhi::RenderTarget output, bool timed,
                             f32 time, f32 scale) {
    mkrhi::CommandList& cmd = device.cmd();
    if (timed) beginPass(GpuPass::Post);
    const f32 w = static_cast<f32>(chain.width), h = static_cast<f32>(chain.height);
    // Scene region uv (reduced area). The uber pass reads output pixels × scale / size
    const f32 region[4] = {rect[0] * scale / w, rect[1] * scale / h, (rect[0] + std::max(1.0f, rect[2] * scale)) / w,
                           (rect[1] + std::max(1.0f, rect[3] * scale)) / h};
    const bool sharpen = (scale < 0.999f || (&chain == &mainChain && temporalResolved && sceneScale < 0.999f)) && resolution.sharpness > 0.0f;
    const bool edgeUpscale = &chain == &mainChain && scale < 0.999f && resolution.upscaler == Upscaler::Edge;
    const bool tone = post.toneMapping;
    const bool bloom = tone && postOptions.bloom && post.bloomIntensity > 0.0f;
    const u32 lut = post.lut < luts.size() ? post.lut : 0;
    if (bloom) ensureBloom(chain); // on first use (creation is fine inside a frame too: same as shadow maps)
    const bool bloomReady = bloom && chain.bloom[0];

    // Distortions (main view only): converted to the region's centered, height-unit space here (center, radius), looped over by the uber pass
    u32 distortionOffset = kNoTexture;
    if (&chain == &mainChain && !distortions.empty()) {
        const f32 (*m)[4] = sceneParams.viewProj.m;
        const f32 p11 = std::sqrt(m[0][1] * m[0][1] + m[1][1] * m[1][1] + m[2][1] * m[2][1]);
        const f32 aspect = ((region[2] - region[0]) * w) / std::max(1.0f, (region[3] - region[1]) * h);
        struct Entry { f32 center[2], radius, strength, thickness, wobble, pad[2]; };
        Entry entries[kMaxDistortionsPerFrame];
        u32 count = 0;
        for (const Distortion& d : distortions) {
            const f32 cw = d.position.x * m[0][3] + d.position.y * m[1][3] + d.position.z * m[2][3] + m[3][3];
            if (cw <= 0.01f) continue; // behind the camera
            const f32 cx = d.position.x * m[0][0] + d.position.y * m[1][0] + d.position.z * m[2][0] + m[3][0];
            const f32 cy = d.position.x * m[0][1] + d.position.y * m[1][1] + d.position.z * m[2][1] + m[3][1];
            Entry& e = entries[count++];
            e = {};
            e.center[0] = cx / cw * 0.5f, e.center[1] = -cy / cw * 0.5f;
            e.radius = std::max(d.radius * p11 / cw * 0.5f, 1e-4f);
            e.strength = d.strength;
            e.thickness = std::clamp(d.thickness, 0.0f, 1.0f);
            e.wobble = std::clamp(d.wobble, 0.0f, 1.0f);
        }
        if (count) {
            u64 off = 0;
            u8* block = device.allocUpload(16 + count * sizeof(Entry), kRingAlignment, &off);
            if (block) {
                const u32 header[4] = {count, 0, 0, 0};
                const f32 headerF[2] = {std::fmod(time, 4096.0f), aspect};
                std::memcpy(block, header, 4);
                std::memcpy(block + 4, headerF, sizeof(headerF));
                std::memcpy(block + 16, entries, count * sizeof(Entry));
                distortionOffset = static_cast<u32>(off);
            }
        }
    }

    PostConstants pc{};
    const f32 exposure[4] = {std::exp2(post.exposure) * postOptions.brightness, std::max(post.bloomIntensity, 0.0f),
                             std::clamp(post.vignette, 0.0f, 1.0f), std::clamp(post.vignetteSmoothness, 0.0f, 1.0f)};
    const f32 effects[4] = {postOptions.filmGrain ? std::clamp(post.grain, 0.0f, 1.0f) : 0.0f,
                            postOptions.chromaticAberration ? std::clamp(post.chromaticAberration, 0.0f, 0.1f) : 0.0f,
                            std::fmod(time, 64.0f), std::clamp(resolution.sharpness, 0.0f, 1.0f)};
    const bool metered = &chain == &mainChain && autoExposureOn && post.autoExposure && tone;
    const u32 flags = (tone ? kPostToneMap | kPostDither | (postOptions.antiAliasing ? kPostFxaa : 0u) | (post.neutral ? kPostNeutral : post.punchy ? kPostPunchy : 0u) : 0u) |
                      (sharpen ? kPostSharpen : 0u) | (edgeUpscale ? kPostEdgeUpscale : 0u) | (metered ? kPostAutoExposure : 0u);
    const u32 postTextures[4] = {bloomReady ? device.textureIndex(device.renderTargetTexture(chain.bloom[0])) : kNoTexture,
                             tone && (lut != 0 || postOptions.colorBlind != ColorBlindMode::Off) ? device.textureIndex(luts[lut].texture)
                                                                                                 : kNoTexture,
                             flags, distortionOffset};
    const f32 bloomColor[4] = {post.bloomTint.x, post.bloomTint.y, post.bloomTint.z, std::max(post.bloomThreshold, 0.0f)};
    const f32 sceneSize[4] = {w, h, scale / w, scale / h};
    if (!output && tone && hdrFrame()) pc.display[0] = std::max(hdrPeak() / hdr.paperWhite, 1.0f);
    if (metered) {
        pc.display[1] = static_cast<f32>(device.bufferIndex(autoExposureBuffer));
        pc.display[2] = static_cast<f32>(view * kAutoExposureBytes);
    }
    chain.exposureScale = exposure[0];
    chain.sampleScale = scale;
    std::memcpy(pc.exposure, exposure, sizeof(exposure));
    if (tone) std::memcpy(pc.effects, effects, sizeof(effects));
    pc.effects[3] = effects[3];
    std::memcpy(pc.textures, postTextures, sizeof(postTextures));
    std::memcpy(pc.bloom, bloomColor, sizeof(bloomColor));
    std::memcpy(pc.region, region, sizeof(region));
    std::memcpy(pc.sceneSize, sceneSize, sizeof(sceneSize));
    u64 constOffset = 0;
    u8* cpu = device.allocUpload(sizeof(pc), kRingAlignment, &constOffset);
    if (!cpu) {
        warnOverflow(sizeof(pc));
        if (timed) endPass();
        return;
    }
    std::memcpy(cpu, &pc, sizeof(pc));
    PostPush push;
    push.ring = device.uploadBufferIndex();
    push.constOffset = static_cast<u32>(constOffset);
    std::memcpy(push.rect, region, sizeof(region));
    const u32 sceneTexture = device.textureIndex(device.renderTargetTexture(chain.display ? chain.display : chain.scene));

    if (bloomReady) { // dual filter: halve going down (the first step thresholds) and come back up with additive blend
        for (u32 i = 0; i < kBloomLevels; ++i) {
            const f32 srcW = i ? static_cast<f32>(chain.bloomSize[i - 1][0]) : w, srcH = i ? static_cast<f32>(chain.bloomSize[i - 1][1]) : h;
            const f32 dstW = static_cast<f32>(chain.bloomSize[i][0]), dstH = static_cast<f32>(chain.bloomSize[i][1]);
            cmd.beginTarget(chain.bloom[i], nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, dstW, dstH);
            cmd.setPipeline(bloomDown);
            push.source = i ? device.textureIndex(device.renderTargetTexture(chain.bloom[i - 1])) : sceneTexture;
            cmd.useTextures({push.source});
            push.first = i == 0;
            push.texel[0] = 1.0f / srcW, push.texel[1] = 1.0f / srcH;
            push.scale[0] = 1.0f / dstW, push.scale[1] = 1.0f / dstH;
            cmd.pushConstants(&push, sizeof(push));
            cmd.draw(3, 1);
            cmd.endTarget(chain.bloom[i]);
        }
        push.first = 0;
        for (u32 i = kBloomLevels - 1; i-- > 0;) {
            const f32 dstW = static_cast<f32>(chain.bloomSize[i][0]), dstH = static_cast<f32>(chain.bloomSize[i][1]);
            cmd.beginTarget(chain.bloom[i], nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, dstW, dstH);
            cmd.setPipeline(bloomUp);
            push.source = device.textureIndex(device.renderTargetTexture(chain.bloom[i + 1]));
            cmd.useTextures({push.source});
            push.texel[0] = 1.0f / static_cast<f32>(chain.bloomSize[i + 1][0]), push.texel[1] = 1.0f / static_cast<f32>(chain.bloomSize[i + 1][1]);
            push.scale[0] = 1.0f / dstW, push.scale[1] = 1.0f / dstH;
            cmd.pushConstants(&push, sizeof(push));
            cmd.draw(3, 1);
            cmd.endTarget(chain.bloom[i]);
        }
        stats.drawCalls += kBloomLevels * 2 - 1;
    }

    if (output) {
        cmd.beginTarget(output, nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, w, h);
    } else {
        // A view smaller than the window (letterboxed game, editor scene tab) leaves the rest to nobody: black, or old frames show there
        constexpr f32 black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        const bool covers = rect[0] <= 0.0f && rect[1] <= 0.0f && rect[0] + rect[2] >= w && rect[1] + rect[3] >= h;
        cmd.beginOverlay(covers || view > 0 ? nullptr : black);
        cmd.setViewport(rect[0], rect[1], rect[2], rect[3]);
    }
    cmd.setPipeline(uber);
    push.source = sceneTexture;
    cmd.useTextures({sceneTexture, postTextures[0], postTextures[1]});
    push.texel[0] = 1.0f / w, push.texel[1] = 1.0f / h;
    push.scale[0] = 1.0f / w, push.scale[1] = 1.0f / h;
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    stats.drawCalls += 1;
    if (output) cmd.endTarget(output);
    if (timed) endPass();
}

// Before the post pass of a main view: moves its exposure toward the scene's (compute, outside the render passes)
void Renderer::Impl::meterExposure(const PostParams& post, const f32 rect[4], f32 scale) {
    autoExposureOn = false;
    if (!post.autoExposure || !post.toneMapping || !autoExposureCs) return;
    if (!autoExposureBuffer) autoExposureBuffer = device.createStorageBuffer(static_cast<u64>(kMaxViews) * kAutoExposureBytes);
    if (!autoExposureBuffer) return;
    mkrhi::CommandList& cmd = device.cmd();
    const bool reset = exposureFrame[view] == 0 || exposureFrame[view] + 1 != frameSerial;
    const f32 dt = reset || photoFrame ? 0.0f : std::clamp(sceneParams.time - exposureTime[view], 0.0f, 1.0f);
    exposureFrame[view] = frameSerial;
    exposureTime[view] = sceneParams.time;
    const f32 w = static_cast<f32>(mainChain.width), h = static_cast<f32>(mainChain.height);
    AutoExposurePush push;
    push.source = device.textureIndex(device.renderTargetTexture(mainChain.display ? mainChain.display : mainChain.scene));
    push.outBuffer = device.storageBufferIndex(autoExposureBuffer);
    push.offset = view * kAutoExposureBytes;
    push.reset = reset ? 1u : 0u;
    push.region[0] = rect[0] * scale / w, push.region[1] = rect[1] * scale / h;
    push.region[2] = (rect[0] + std::max(1.0f, rect[2] * scale)) / w, push.region[3] = (rect[1] + std::max(1.0f, rect[3] * scale)) / h;
    push.minEv = std::min(post.autoExposureMin, post.autoExposureMax);
    push.maxEv = post.autoExposureMax;
    push.blendBright = 1.0f - std::exp(-std::max(post.autoExposureSpeedBright, 0.0f) * dt);
    push.blendDark = 1.0f - std::exp(-std::max(post.autoExposureSpeedDark, 0.0f) * dt);
    push.low = std::clamp(post.autoExposureLow, 0.0f, 0.99f);
    push.high = std::clamp(post.autoExposureHigh, push.low, 1.0f);
    cmd.bufferBarrier(autoExposureBuffer, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    cmd.setPipeline(autoExposureCs);
    cmd.pushConstants(&push, sizeof(push));
    cmd.dispatch(1, 1, 1);
    cmd.bufferBarrier(autoExposureBuffer, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    autoExposureOn = true;
}

void Renderer::Impl::resolveScene() {
    if (!sceneBound || sceneResolved) return;
    sceneResolved = true;
    mkrhi::CommandList& cmd = device.cmd();
    mainChain.display = {};
    temporalResolved = false;
    const bool depthOk = depthTarget && depthTarget.id == mainChain.scene.id;
    const u32 w = mainChain.width, h = mainChain.height;
    // What the end of the scene does: TAA (velocity, then resolve) and depth of field (circle of confusion, then gather). The depth-reading passes of both run inside one
    // depth read like the AO, the rest after the scene target is finished
    bool resolveTaa = taaOn && depthOk && taaVelocity && taaResolve;
    bool resolveDof = dof && depthOk && dofCoc && dofGather && sceneScale >= 0.999f && debugView == DebugView::None;
    bool resolveMb = motionBlur && depthOk && taaVelocity && mbPipe && sceneScale >= 0.999f && debugView == DebugView::None;
    const bool needVelocity = resolveTaa || resolveMb;
    bool resolveSsr = ssr && depthOk && ssrNormal && ssrMarch && ssrComposite && sceneScale >= 0.999f && debugView == DebugView::None && !normalDraws.empty();
    if (resolveSsr && (!ssrNormalT || ssrSize[0] != w || ssrSize[1] != h)) {
        for (mkrhi::RenderTarget* t : {&ssrNormalT, &ssrHitT, &ssrOut}) device.destroyRenderTarget(*t);
        ssrNormalT = device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr);
        ssrHitT = device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr);
        ssrOut = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        ssrSize[0] = w, ssrSize[1] = h;
    }
    resolveSsr = resolveSsr && ssrNormalT && ssrHitT && ssrOut;
    if (needVelocity && (!taaVel || taaSize[0] != w || taaSize[1] != h)) {
        device.destroyRenderTarget(taaVel);
        dropHistory(0);
        device.destroyRenderTarget(mbOut), mbOut = {};
        taaVel = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        taaSize[0] = w, taaSize[1] = h;
    }
    if (resolveTaa && (!history().out[0] || !history().out[1]))
        for (mkrhi::RenderTarget& t : history().out) t = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
    if (resolveMb && !mbOut) mbOut = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
    if (resolveDof && (!dofCocTarget || dofSize[0] != w || dofSize[1] != h)) {
        device.destroyRenderTarget(dofCocTarget);
        device.destroyRenderTarget(dofOut);
        dofCocTarget = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        dofOut = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        dofSize[0] = w, dofSize[1] = h;
    }
    resolveTaa = resolveTaa && taaVel && history().out[0] && history().out[1];
    resolveMb = resolveMb && taaVel && mbOut;
    resolveDof = resolveDof && dofCocTarget && dofOut;
    ssgiActive = depthOk && prepareSsgi(w, h); // after the velocity targets: making those drops every view's history, this one's too
    TaaPush taaPush;
    bool taaReady = false; // the velocity pass runs (TAA or motion blur needs it)
    const f32 historyLayout = resolution.upscaler == Upscaler::Temporal && taaUpscale ? 1.0f : sceneScale;
    if (resolveTaa && history().layout != historyLayout) history().valid = false, history().layout = historyLayout;
    if (resolveTaa || resolveMb) {
        struct TaaConstants { f32 cur[16], prev[16], viewport[4], output[4], jitter[4]; } constants{}; // viewport: PSVelocityObj, output, jitter: PSUpscale
        std::memcpy(constants.cur, taaCurVP.m, sizeof(constants.cur));
        std::memcpy(constants.prev, history().valid ? history().prevVP.m : taaCurVP.m, sizeof(constants.prev));
        for (u32 i = 0; i < 4; ++i) constants.viewport[i] = depthViewport[i];
        for (u32 i = 0; i < 4; ++i) constants.output[i] = sceneViewport[i];
        // Where this frame's samples sit relative to their pixel centers, in pixels of the reduced picture
        constants.jitter[0] = -taaJitter[0] * 0.5f * depthViewport[2];
        constants.jitter[1] = taaJitter[1] * 0.5f * depthViewport[3];
        u64 constOffset = 0;
        if (u8* cpu = device.allocUpload(sizeof(constants), kRingAlignment, &constOffset)) {
            std::memcpy(cpu, &constants, sizeof(constants));
            taaPush.ring = device.uploadBufferIndex();
            taaPush.constOffset = static_cast<u32>(constOffset);
            taaPush.depthTexture = device.depthTextureIndex(mainChain.scene);
            for (u32 i = 0; i < 4; ++i) taaPush.viewport[i] = depthViewport[i];
            taaPush.textures[2] = static_cast<u32>(frameOffset);
            taaPush.params[0] = taaFeedback, taaPush.params[1] = history().valid ? 1.0f : 0.0f;
            taaPush.params[2] = static_cast<f32>(w), taaPush.params[3] = static_cast<f32>(h);
            taaReady = true;
        } else {
            warnOverflow(sizeof(constants));
        }
    }
    DofPush dofPush;
    if (resolveDof) {
        dofPush.ring = device.uploadBufferIndex();
        dofPush.frameOffset = static_cast<u32>(frameOffset);
        dofPush.depthTexture = device.depthTextureIndex(mainChain.scene);
        for (u32 i = 0; i < 4; ++i) dofPush.viewport[i] = depthViewport[i];
        dofPush.params[0] = dofFocus, dofPush.params[1] = dofBlur * static_cast<f32>(mainChain.boost), dofPush.params[2] = dofSharp;
    }
    SsrPush ssrPush;
    if (resolveSsr) {
        ssrPush.ring = device.uploadBufferIndex();
        ssrPush.frameOffset = static_cast<u32>(frameOffset);
        ssrPush.depthTexture = device.depthTextureIndex(mainChain.scene);
        ssrPush.normalTexture = device.textureIndex(device.renderTargetTexture(ssrNormalT));
        ssrPush.hitTexture = device.textureIndex(device.renderTargetTexture(ssrHitT));
        for (u32 i = 0; i < 4; ++i) ssrPush.viewport[i] = depthViewport[i];
        ssrPush.params[0] = ssrIntensity, ssrPush.params[1] = ssrDistance, ssrPush.params[2] = 32.0f, ssrPush.params[3] = ssrRoughMax;
    }
    if (taaReady || resolveDof || resolveSsr || ssgiActive) {
        cmd.beginDepthRead(mainChain.scene);
        if (ssgiActive) traceSsgi();
        if (resolveSsr) {
            drawNormalPass(ssrNormalT, 0, ssrPush.depthTexture, false); // the surfaces' normal, roughness and metalness (zero = no surface)
            cmd.beginTarget(ssrHitT, nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
            cmd.setPipeline(ssrMarch);
            cmd.useTextures({ssrPush.normalTexture});
            cmd.pushConstants(&ssrPush, sizeof(ssrPush));
            cmd.draw(3, 1);
            cmd.endTarget(ssrHitT);
            stats.drawCalls += 1;
        }
        if (taaReady) {
            cmd.beginTarget(taaVel, nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
            cmd.setPipeline(taaVelocity);
            cmd.pushConstants(&taaPush, sizeof(taaPush));
            cmd.draw(3, 1);
            if (!velocityDraws.empty() && velObj) { // the instances that move on their own: over the camera's part, where they are not hidden
                cmd.setViewport(depthViewport[0], depthViewport[1], depthViewport[2], depthViewport[3]);
                cmd.setPipeline(velObj);
                bool skinBound = false;
                for (const VelocityDraw& d : velocityDraws) {
                    const GpuMesh& mesh = meshes[d.mesh];
                    if (mesh.skinned != skinBound) {
                        cmd.setPipeline(mesh.skinned ? velObjSkin : velObj);
                        skinBound = mesh.skinned;
                    }
                    ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), d.offset, taaPush.depthTexture, taaPush.constOffset};
                    push.paletteOffset = d.palette;
                    push.highlight = d.prevPalette; // the skin velocity shader reads last frame's palette here
                    mesh.setBox(push);
                    push.setOffsets(d.vertexOffsets);
                    cmd.pushConstants(&push, sizeof(push));
                    cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
                    cmd.setIndexBuffer(mesh.indexBuffer);
                    cmd.drawIndexed(mesh.indexCount, d.count);
                    stats.drawCalls += 1;
                    if (drawMoved(mesh, push, d.count, [&](const SurfaceShader& s) { return s.velocity[mesh.skinned]; }))
                        cmd.setPipeline(mesh.skinned ? velObjSkin : velObj);
                }
            }
            cmd.endTarget(taaVel);
        }
        if (resolveDof) {
            cmd.beginTarget(dofCocTarget, nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
            cmd.setPipeline(dofCoc);
            cmd.pushConstants(&dofPush, sizeof(dofPush));
            cmd.draw(3, 1);
            cmd.endTarget(dofCocTarget);
        }
        cmd.endDepthRead(mainChain.scene);
        stats.drawCalls += (taaReady ? 1 : 0) + (resolveDof ? 1 : 0);
    }
    cmd.endTarget(mainChain.scene);
    if (ssgiActive) resolveSsgi();
    if (resolveSsr) { // the color at the hit over the pixel: the later passes (TAA, depth of field, motion blur) take this as the scene
        ssrPush.current = device.textureIndex(device.renderTargetTexture(mainChain.display ? mainChain.display : mainChain.scene));
        cmd.beginTarget(ssrOut, nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
        cmd.setPipeline(ssrComposite);
        cmd.useTextures({ssrPush.current, ssrPush.normalTexture, ssrPush.hitTexture});
        cmd.pushConstants(&ssrPush, sizeof(ssrPush));
        cmd.draw(3, 1);
        cmd.endTarget(ssrOut);
        stats.drawCalls += 1;
        mainChain.display = ssrOut;
    }
    if (taaReady && resolveTaa) {
        const u32 write = history().write ^ 1u; // the history is what the last frame wrote (history().write)
        taaPush.current = device.textureIndex(device.renderTargetTexture(mainChain.display ? mainChain.display : mainChain.scene));
        taaPush.textures[0] = device.textureIndex(device.renderTargetTexture(history().out[history().write]));
        taaPush.textures[1] = device.textureIndex(device.renderTargetTexture(taaVel));
        cmd.beginTarget(history().out[write], nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, taaPush.params[2], taaPush.params[3]);
        temporalResolved = resolution.upscaler == Upscaler::Temporal && taaUpscale;
        cmd.setPipeline(temporalResolved ? taaUpscale : taaResolve);
        cmd.useTextures({taaPush.current, taaPush.textures[0], taaPush.textures[1]});
        cmd.pushConstants(&taaPush, sizeof(taaPush));
        cmd.draw(3, 1);
        cmd.endTarget(history().out[write]);
        stats.drawCalls += 1;
        mainChain.display = history().out[write];
        history().write = write;
        history().frame++;
    }
    if (taaReady) {
        history().prevVP = taaCurVP;
        history().valid = true;
    } else if (!taaOn && !resolveMb) {
        history().valid = false; // the history is stale once TAA and motion blur were off for a frame
    }
    if (resolveDof) {
        dofPush.current = device.textureIndex(device.renderTargetTexture(mainChain.display ? mainChain.display : mainChain.scene));
        dofPush.textures[0] = device.textureIndex(device.renderTargetTexture(dofCocTarget));
        cmd.beginTarget(dofOut, nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
        cmd.setPipeline(dofGather);
        cmd.useTextures({dofPush.current, dofPush.textures[0]});
        cmd.pushConstants(&dofPush, sizeof(dofPush));
        cmd.draw(3, 1);
        cmd.endTarget(dofOut);
        stats.drawCalls += 1;
        mainChain.display = dofOut;
    }
    if (resolveMb && taaReady) {
        MbPush mb;
        mb.ring = device.uploadBufferIndex();
        mb.current = device.textureIndex(device.renderTargetTexture(mainChain.display ? mainChain.display : mainChain.scene));
        mb.velocity = device.textureIndex(device.renderTargetTexture(taaVel));
        for (u32 i = 0; i < 4; ++i) mb.viewport[i] = depthViewport[i];
        mb.params[0] = mbShutter, mb.params[1] = mbMaxPx * static_cast<f32>(mainChain.boost);
        cmd.beginTarget(mbOut, nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h));
        cmd.setPipeline(mbPipe);
        cmd.useTextures({mb.current, mb.velocity});
        cmd.pushConstants(&mb, sizeof(mb));
        cmd.draw(3, 1);
        cmd.endTarget(mbOut);
        stats.drawCalls += 1;
        mainChain.display = mbOut;
    }
    PostParams post = sceneParams.post;
    if (debugView != DebugView::None) post.toneMapping = false; // view modes keep colors as is
    const f32 displayScale = temporalResolved ? 1.0f : sceneScale; // the temporal upscaler's picture is already at output resolution
    meterExposure(post, sceneViewport, displayScale);
    if (photoFrame && photoTarget) {
        const f32 rect[4] = {sceneViewport[0] * sceneScale, sceneViewport[1] * sceneScale, sceneViewport[2] * sceneScale, sceneViewport[3] * sceneScale};
        runPost(mainChain, post, rect, photoTarget, false, sceneParams.time, 1.0f);
    }
    runPost(mainChain, post, sceneViewport, {}, true, sceneParams.time, displayScale);
}

mkrhi::RenderTarget Renderer::createRenderTarget(u32 width, u32 height) {
    if (!m || width == 0 || height == 0) return {};
    Impl::Offscreen o;
    o.output = m->device.createRenderTarget(width, height, mkrhi::TargetKind::Ldr);
    m->resizeChain(o.chain, width, height); // paired HDR scene target
    if (m->offscreen.size() <= o.output.id) m->offscreen.resize(o.output.id + 1);
    m->offscreen[o.output.id] = o;
    return o.output;
}

mkrhi::Texture Renderer::renderTargetTexture(mkrhi::RenderTarget target) const {
    return m ? m->device.renderTargetTexture(target) : mkrhi::Texture{};
}

void Renderer::drawToTarget(mkrhi::RenderTarget target, const FrameParams& p, const DrawList& list, LightingModel lighting) {
    if (!m || !m->inFrame || !target || target.id >= m->offscreen.size() || m->offscreen[target.id].output.id != target.id) return;
    m->ensureScene(); // first, if the main view hasn't been cleared yet
    m->resolveScene(); // the main view goes through post to the back buffer here (no main view 3D after this)
    Impl::PostChain& chain = m->offscreen[target.id].chain;
    mkrhi::CommandList& cmd = m->device.cmd();
    // Temporarily changes the main view state: frame constants, frustum, view mode (offscreen is always the lit image)
    const u64 frameOffset = m->frameOffset;
    const Frustum frustum = m->frustum;
    const Mat4 viewProj = m->viewProj;
    const DebugView debugView = m->debugView;
    const u32 highlight = m->highlight;
    const LightingModel projectLighting = m->lighting;
    std::vector<PointLight> frameLights = m->frameLights;
    auto frameProbes = m->frameProbes;
    const bool clustersOn = m->fpActive;
    m->fpActive = false; // offscreen views keep the per-object picks
    m->debugView = DebugView::None;
    m->highlight = p.highlightMaterial == kNoHighlight ? 0 : p.highlightMaterial + 1;
    m->lighting = lighting;
    m->viewRect[0] = m->viewRect[1] = 0.0f;
    m->viewRect[2] = static_cast<f32>(chain.width);
    m->viewRect[3] = static_cast<f32>(chain.height);
    m->writeFrameConstants(p, &m->frameOffset, false); // offscreen without shadows (lookdev, reflection probe baking)
    m->frustum = Frustum::fromViewProj(p.viewProj);
    m->viewProj = p.viewProj;
    m->cameraPos = p.cameraPos;
    m->cameraForward = p.cameraForward;

    const Vec3 sky = p.fogColor;
    const f32 clear[4] = {sky.x, sky.y, sky.z, 1.0f};
    cmd.beginTarget(chain.scene, clear, 0.0f, m->keepDepth());
    m->sceneChain = &chain;
    m->depthTarget = m->keepDepth() && m->device.depthTextureIndex(chain.scene) ? chain.scene : mkrhi::RenderTarget{};
    m->depthViewport[0] = m->depthViewport[1] = 0.0f;
    m->depthViewport[2] = static_cast<f32>(chain.width);
    m->depthViewport[3] = static_cast<f32>(chain.height);
    cmd.useTextures(m->lastFrameTextures.data(), static_cast<u32>(m->lastFrameTextures.size()));
    const f32 rect[4] = {0.0f, 0.0f, static_cast<f32>(chain.width), static_cast<f32>(chain.height)};
    cmd.setViewport(rect[0], rect[1], rect[2], rect[3]);
    m->drawSky(p);
    cmd.setPipeline(m->scenePipeline());
    m->inOffscreen = true;
    list.submit(*this);
    m->inOffscreen = false;
    m->depthTarget = {};
    cmd.endTarget(chain.scene);
    m->runPost(chain, p.post, rect, target, false, p.time);

    m->frameOffset = frameOffset;
    m->frustum = frustum;
    m->viewProj = viewProj;
    m->debugView = debugView;
    m->highlight = highlight;
    m->lighting = projectLighting;
    m->frameLights = std::move(frameLights);
    m->frameProbes = std::move(frameProbes);
    m->fpActive = clustersOn;
}

void Renderer::drawInstances(MeshId meshId, const InstanceData* instances, u32 count, MeshPart part) {
    if (!m || !m->inFrame || count == 0 || meshId >= m->meshes.size()) return;
    m->ensureScene();
    if (m->meshes[meshId].skinned) { // a skinned mesh added without a palette: bind pose (identity palette)
        const std::vector<BoneMatrix>& identity = identityPalette();
        for (u32 i = 0; i < count; ++i) drawSkinned(meshId, instances[i], identity.data(), m->meshes[meshId].joints, nullptr, nullptr, part);
        return;
    }
    m->drawMesh(meshId, instances, count, 0, part);
}

bool Renderer::meshSkinned(MeshId mesh) const { return m && mesh < m->meshes.size() && m->meshes[mesh].skinned; }

void packVertexOffsets(const VertexOffset* offsets, u32 count, const VertexOffset* previous, PackedOffsets& out) {
    f32 reach2 = 0.0f, position = 0.0f, normal = 0.0f; // largest components: what the snorm16 values are fractions of
    for (const VertexOffset* list : {offsets, previous}) {
        for (u32 i = 0; list && i < count; ++i) {
            const Vec3 p = list[i].position, n = list[i].normal;
            reach2 = std::max(reach2, dot(p, p));
            position = std::max({position, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
            normal = std::max({normal, std::abs(n.x), std::abs(n.y), std::abs(n.z)});
        }
    }
    out.reach = std::sqrt(reach2);
    out.frame = 0;
    out.words.resize(4 + static_cast<size_t>(count) * 3 * (previous ? 2 : 1));
    u32* w = out.words.data();
    w[0] = count;
    std::memcpy(&w[1], &position, sizeof(f32));
    std::memcpy(&w[2], &normal, sizeof(f32));
    w[3] = previous ? 1u : 0u;
    w += 4;
    const f32 ip = position > 0.0f ? 1.0f / position : 0.0f, in = normal > 0.0f ? 1.0f / normal : 0.0f;
    const auto pair = [](f32 low, f32 high) {
        return static_cast<u32>(static_cast<u16>(toSnorm16(low))) | static_cast<u32>(static_cast<u16>(toSnorm16(high))) << 16;
    };
    for (const VertexOffset* list : {offsets, previous})
        for (u32 i = 0; list && i < count; ++i, w += 3) {
            const Vec3 p = list[i].position * ip, n = list[i].normal * in;
            w[0] = pair(p.x, p.y);
            w[1] = pair(p.z, n.x);
            w[2] = pair(n.y, n.z);
        }
}

void Renderer::drawSkinned(MeshId meshId, const InstanceData& instance, const BoneMatrix* bones, u32 boneCount, const BoneMatrix* prevBones,
                           const PackedOffsets* offsets, MeshPart part) {
    if (!m || !m->inFrame || meshId >= m->meshes.size() || !bones || boneCount == 0) return;
    m->ensureScene();
    u64 paletteOffset = 0;
    const u64 bytes = static_cast<u64>(std::min(boneCount, kMaxSkinJoints)) * sizeof(BoneMatrix);
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &paletteOffset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, bones, bytes);
    if (prevBones && part != MeshPart::SeeThrough && (m->taa || m->motionBlur) && !m->inOffscreen && !m->sceneResolved) {
        u64 prevOffset = 0;
        if (u8* prev = m->device.allocUpload(bytes, kRingAlignment, &prevOffset)) {
            std::memcpy(prev, prevBones, bytes);
            m->prevPaletteOffset = static_cast<u32>(prevOffset);
        } else {
            m->warnOverflow(bytes);
        }
    }
    m->vertexOffsets = m->meshes[meshId].skinned ? m->uploadOffsets(offsets) : ~0u;
    m->drawMesh(meshId, &instance, 1, static_cast<u32>(paletteOffset), part);
    m->prevPaletteOffset = m->vertexOffsets = ~0u;
}

// The instances that move on their own, for the velocity pass of TAA and motion blur
void Renderer::Impl::noteVelocity(MeshId meshId, const InstanceData* instances, u32 count, u32 paletteOffset) {
    const GpuMesh& mesh = meshes[meshId];
    const bool skinVelocity = mesh.skinned && prevPaletteOffset != ~0u; // a character with last frame's palette: its own motion, drawn with the skin velocity shader
    if ((taa || motionBlur) && !inOffscreen && !sceneResolved && (!mesh.skinned || skinVelocity) && velocityDraws.size() < kMaxVelocityDraws) {
        velocityScratch.clear();
        for (u32 i = 0; i < count; ++i)
            if (skinVelocity || (instances[i].flags & kInstancePrev)) velocityScratch.push_back(instances[i]);
        u64 velOffset = 0;
        if (!velocityScratch.empty()) {
            if (u8* dst = device.allocUpload(velocityScratch.size() * sizeof(InstanceData), kRingAlignment, &velOffset)) {
                std::memcpy(dst, velocityScratch.data(), velocityScratch.size() * sizeof(InstanceData));
                velocityDraws.push_back({meshId, static_cast<u32>(velOffset), static_cast<u32>(velocityScratch.size()), skinVelocity ? paletteOffset : 0u, skinVelocity ? prevPaletteOffset : 0u,
                                         vertexOffsets});
            } else {
                warnOverflow(velocityScratch.size() * sizeof(InstanceData));
            }
        }
    }
}

// instancePicks for these instances. false: the frame has neither point lights nor probes, so the shaders read none
bool Renderer::Impl::buildPicks(const GpuMesh& mesh, const InstanceData* instances, u32 count) {
    const f32 boundsScale = mesh.skinned ? DrawList::kSkinnedBoundsScale : 1.0f; // light selection (animation margin)
    // Per instance (Forward.hlsl transformVertex): the point lights and the reflection probe, picked here rather than in the vertex
    // shader (a loop over the probe table there doesn't compile on Adreno 6xx Vulkan 1.1 drivers)
    if (!frameLights.empty() || !frameProbes.empty()) {
        instancePicks.assign(static_cast<size_t>(count) * kInstancePickBytes, 0xFF);
        // Reflection probe: the nearest one whose box holds the instance position, cube + 1 (0 = the sky reflection)
        for (u32 i = 0; i < count; ++i) {
            u32 best = 0;
            f32 bestDistance = 3.4e38f;
            for (const ProbePick& probe : frameProbes) {
                const Vec3 d = probe.position - instances[i].position;
                const f32 distance = dot(d, d);
                if (std::abs(d.x) <= probe.halfExtents.x && std::abs(d.y) <= probe.halfExtents.y && std::abs(d.z) <= probe.halfExtents.z &&
                    distance < bestDistance) {
                    bestDistance = distance;
                    best = probe.cube + 1;
                }
            }
            std::memcpy(&instancePicks[static_cast<size_t>(i) * kInstancePickBytes + kMaxLightsPerObject], &best, sizeof(best));
        }
    }
    if (!frameLights.empty() && !fpActive) { // point lights: pick the most influential lights per instance (Forward+ lists them per cluster instead) (lights touching the bounding sphere, by brightness at the center)
        struct Pick {
            f32 score;
            u32 light;
        };
        Pick best[kMaxLightsPerObject];
        for (u32 i = 0; i < count; ++i) {
            const InstanceData& inst = instances[i];
            const Vec3 s = inst.scale;
            const f32 radius = mesh.bounds.radius * boundsScale * std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
            const Vec3 center =
                inst.position + rotate(inst.rotation, Vec3{mesh.bounds.center.x * s.x, mesh.bounds.center.y * s.y, mesh.bounds.center.z * s.z});
            u32 picked = 0;
            for (u32 l = 0; l < frameLights.size(); ++l) {
                const PointLight& light = frameLights[l];
                const Vec3 d = light.position - center;
                const f32 dist = std::sqrt(dot(d, d));
                if (dist > light.range + radius) continue;
                const f32 near = std::max(dist - radius, 0.0f); // the point closest to the object
                const f32 score = (light.color.x + light.color.y + light.color.z) * (1.0f - near / light.range) / (near * near + 1.0f);
                u32 at = picked < lightsPerObject ? picked++ : lightsPerObject;
                if (at == lightsPerObject) { // full: replace the weakest if this one is stronger
                    u32 weakest = 0;
                    for (u32 k = 1; k < picked; ++k)
                        if (best[k].score < best[weakest].score) weakest = k;
                    if (best[weakest].score >= score) continue;
                    at = weakest;
                }
                best[at] = {score, l};
            }
            for (u32 k = 0; k < picked; ++k) instancePicks[static_cast<size_t>(i) * kInstancePickBytes + k] = static_cast<u8>(best[k].light);
        }
    }
    return !frameLights.empty() || !frameProbes.empty();
}

void Renderer::Impl::drawMesh(MeshId meshId, const InstanceData* instances, u32 count, u32 paletteOffset, MeshPart part) {
    // View modes draw every material in the solid pass
    const bool viewMode = debugView != DebugView::None;
    const bool solid = part != MeshPart::SeeThrough && (meshes[meshId].solid || viewMode);
    const bool seeThrough = part != MeshPart::Solid && meshes[meshId].blend && !viewMode;
    if (!solid && !seeThrough) return;
    const u64 bytes = static_cast<u64>(count) * sizeof(InstanceData);
    u64 offset = 0;
    u8* cpu = device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, instances, bytes);

    const GpuMesh& mesh = meshes[meshId];
    if (solid) noteVelocity(meshId, instances, count, paletteOffset);
    u64 lightOffset = 0;
    buildPicks(mesh, instances, count);
    if (!frameLights.empty() || !frameProbes.empty()) {
        if (u8* dst = device.allocUpload(instancePicks.size(), kRingAlignment, &lightOffset)) {
            std::memcpy(dst, instancePicks.data(), instancePicks.size());
        } else {
            warnOverflow(instancePicks.size());
            return;
        }
    }
    if (solid && (ssr || ssgi) && !inOffscreen && !sceneResolved && (!mesh.skinned || ssgi) && normalDraws.size() < kMaxNormalDraws)
        normalDraws.push_back({meshId, static_cast<u32>(offset), count, static_cast<u32>(lightOffset), paletteOffset, vertexOffsets}); // SSR normal pass: the same instances again
    mkrhi::CommandList& cmd = device.cmd();
    ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), static_cast<u32>(offset),
                     static_cast<u32>(debugView), static_cast<u32>(lightOffset)};
    push.paletteOffset = paletteOffset;
    push.highlight = highlight;
    if (debugView != DebugView::None) push.surface = kAllSurfaces; // surface shaders are off: draw their meshes where they stand
    mesh.setBox(push);
    push.setOffsets(vertexOffsets);
    if (solid || !mesh.solid) stats.instances += count; // once, not per part
    if (!solid) {
        drawSeeThrough(mesh, push, count);
        return;
    }
    const bool twoSided = mesh.doubleSided && !viewMode;
    const u32 look = lookOf(mesh);
    if (look != kLookCount) cmd.setPipeline(forwardLook[look][mesh.skinned][twoSided][static_cast<u32>(lighting)]);
    else if (mesh.skinned || twoSided) cmd.setPipeline(scenePipeline(mesh.skinned, twoSided));
    cmd.pushConstants(&push, sizeof(push));
    cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
    cmd.setIndexBuffer(mesh.indexBuffer);
    cmd.drawIndexed(mesh.indexCount, count);
    stats.drawCalls += 1;
    bool surfaceDrawn = false;
    if (!surfaces.empty() && debugView == DebugView::None) { // once more per surface shader in the mesh
        surfaceIds.clear();
        for (u16 i : mesh.materials) {
            const u32 id = materials[i].features >> 16;
            if (id && std::find(surfaceIds.begin(), surfaceIds.end(), id) == surfaceIds.end()) surfaceIds.push_back(id);
        }
        for (u32 id : surfaceIds) {
            push.surface = id;
            cmd.setPipeline(surfaces[id - 1]->pipeline[mesh.skinned][twoSided][static_cast<u32>(lighting)]);
            cmd.pushConstants(&push, sizeof(push));
            cmd.drawIndexed(mesh.indexCount, count);
            stats.drawCalls += 1;
            surfaceDrawn = true;
        }
        push.surface = 0;
    }
    if (mesh.outline && debugView == DebugView::None) { // outline: the same instances once more with the hull pass
        cmd.setPipeline(mesh.skinned ? outlineSkin : outline);
        const ForwardPush hull = outlinePush(push);
        cmd.pushConstants(&hull, sizeof(hull));
        cmd.drawIndexed(mesh.indexCount, count);
        stats.drawCalls += 1;
        drawMoved(mesh, hull, count, [&](const SurfaceShader& s) { return s.outline[mesh.skinned]; });
        cmd.setPipeline(scenePipeline());
    } else if (mesh.skinned || twoSided || look != kLookCount || surfaceDrawn) {
        cmd.setPipeline(scenePipeline());
    }
    if (seeThrough) {
        push.surface = 0;
        drawSeeThrough(mesh, push, count);
    }
}

// The mesh's see-through materials, one after another in the order of the material table. Leaves the scene pipeline bound
void Renderer::Impl::drawSeeThrough(const GpuMesh& mesh, const ForwardPush& base, u32 count) {
    mkrhi::CommandList& cmd = device.cmd();
    for (const GpuMesh::Range& range : mesh.blends) {
        const MaterialGpu& mat = materials[range.material];
        ForwardPush push = base;
        push.surface = range.material;
        const auto draw = [&](mkrhi::Pipeline pipeline) {
            cmd.setPipeline(pipeline);
            cmd.pushConstants(&push, sizeof(push));
            cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
            cmd.setIndexBuffer(mesh.indexBuffer);
            cmd.drawIndexed(range.count, count, range.first);
            stats.drawCalls += 1;
        };
        if (mesh.skinned || (mat.features & kMaterialLitBlend)) {
            const auto& pipelines = blended[mesh.skinned];
            if (mat.features & kMaterialDoubleSided) draw(pipelines[1][static_cast<u32>(lighting)]); // the far side of a veil or a bottle first
            draw(pipelines[0][static_cast<u32>(lighting)]);
            continue;
        }
        // Water: the scene depth is bound read-only for this draw (like the soft particles) so the shader can color by water depth and draw shoreline foam,
        // and the scene as it is now is copied first for it to refract (the draws are far to near, so each water mesh sees the ones behind it)
        const bool waterDepth = (mat.features & kMaterialWater) && depthTarget && device.depthTextureIndex(depthTarget) != 0;
        if (waterDepth) {
            if (sceneChain && !sceneChain->refraction) sceneChain->refraction = device.createRenderTarget(sceneChain->width, sceneChain->height, mkrhi::TargetKind::Hdr);
            if (sceneChain && sceneChain->refraction) {
                cmd.copySceneColor(depthTarget, sceneChain->refraction);
                push.highlight = device.textureIndex(device.renderTargetTexture(sceneChain->refraction)) + 1; // Forward.hlsl waterShade (no look dev highlight on water)
            }
            cmd.beginDepthRead(depthTarget);
            cmd.setViewport(depthViewport[0], depthViewport[1], depthViewport[2], depthViewport[3]);
            push.debugView = device.depthTextureIndex(depthTarget); // Forward.hlsl waterShade: depth texture (debugView is None for this draw)
        }
        draw(magic);
        if (waterDepth) cmd.endDepthRead(depthTarget);
    }
    cmd.setPipeline(scenePipeline());
}

namespace {
// Meters the picture's height spans at the depth of the farthest of the instances (Forward.hlsl transformVertex, kOutlineScreen): what bounds their screen-wide outlines
f32 screenHeightAt(const Mat4& viewProj, const BoundingSphere& bounds, const InstanceData* instances, u32 count) {
    const auto column = [&](int c) { return Vec3{viewProj.m[0][c], viewProj.m[1][c], viewProj.m[2][c]}; };
    const Vec3 depth = column(3);
    const f32 reach = (length(bounds.center) + bounds.radius) * length(depth);
    f32 deepest = 0.0f;
    for (u32 i = 0; i < count; ++i) {
        const Vec3 s = instances[i].scale;
        const f32 scale = std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
        deepest = std::max(deepest, std::abs(dot(instances[i].position, depth) + viewProj.m[3][3]) + reach * scale);
    }
    return 2.0f * deepest / std::max(length(column(1)), 1e-6f);
}
} // namespace

bool Renderer::Impl::buildGi() {
    if (giRelight) return true;
    if (!giPossible()) return false;
    device.beginPipelines();
    giCapture = device.createComputePipeline({{g_GiCaptureCS, sizeof(g_GiCaptureCS)}});
    giRelight = device.createComputePipeline({{g_GiRelightCS, sizeof(g_GiRelightCS)}});
    giSurface = device.createPipeline(giSurfaceDesc);
    for (u32 skin = 0; skin < 2; ++skin)
        for (u32 two = 0; two < 2; ++two)
            for (u32 i = 0; i < kLookModelCount; ++i) {
                forwardLook[kLookPlainGi][skin][two][i] = device.createPipeline(forwardLookDesc[kLookPlainGi][skin][two][i]);
#ifndef MKRHI_BACKEND_WEBGPU
                if (skin || !gpuCullCs) continue;
                mkrhi::PipelineDesc d = forwardLookDesc[kLookPlainGi][0][two][i];
                d.vs = {g_ForwardCulledVS, sizeof(g_ForwardCulledVS)};
                forwardCulledLook[kLookPlainGi][two][i] = device.createPipeline(d);
#endif
            }
    device.endPipelines();
    return giRelight && giCapture && giSurface;
}

bool Renderer::Impl::buildGpuCulling() {
#ifdef MKRHI_BACKEND_WEBGPU
    return false;
#else
    if (gpuCullCs) return true;
    gpuCullCs = device.createComputePipeline({{g_GpuCullCS, sizeof(g_GpuCullCS)}});
    if (!gpuCullCs) return false;
    depthPyramidCs = device.createComputePipeline({{g_DepthPyramidCS, sizeof(g_DepthPyramidCS)}});
    for (u32 i = 0; i < kLightingModelCount; ++i) {
        mkrhi::PipelineDesc d = forwardDesc[i];
        d.vs = {g_ForwardCulledVS, sizeof(g_ForwardCulledVS)};
        forwardCulled[i] = device.createPipeline(d);
        d.cullBack = false;
        forwardCulledTwo[i] = device.createPipeline(d);
        if (i >= kLookModelCount) continue;
        for (u32 look = 0; look < kLookCount; ++look)
            for (u32 two = 0; two < 2; ++two) {
                if (look == kLookPlainGi && !giRelight) continue; // buildGi
                d.ps = forwardLookDesc[look][0][two][i].ps;
                d.cullBack = !two;
                forwardCulledLook[look][two][i] = device.createPipeline(d);
            }
    }
    mkrhi::PipelineDesc d = outlineDesc;
    d.vs = {g_OutlineCulledVS, sizeof(g_OutlineCulledVS)};
    outlineCulled = device.createPipeline(d);
    d = ssrNormalDesc;
    d.vs = {g_ForwardCulledVS, sizeof(g_ForwardCulledVS)};
    ssrNormalCulled = device.createPipeline(d);
    return true;
#endif
}

void Renderer::setGpuCulling(bool enabled, bool occlusion) {
    if (!m) return;
    m->gpuCulling = enabled && m->buildGpuCulling();
    m->gpuOcclusion = m->gpuCulling && occlusion && m->depthPyramidCs && softParticlesSupported();
}

bool Renderer::gpuOcclusionCulling() const { return m && m->gpuOcclusion; }

bool Renderer::gpuCullingSupported() const {
#ifdef MKRHI_BACKEND_WEBGPU
    return false; // its three storage buffers are taken (mkrhi createStorageBuffer)
#else
    return m && m->cullPipeline; // compute
#endif
}

bool Renderer::gpuCulls(MeshId meshId) const {
    if (!m || !m->gpuCulling || !m->inFrame || m->inOffscreen || m->sceneBound || m->debugView != DebugView::None || meshId >= m->meshes.size()) return false;
    const GpuMesh& mesh = m->meshes[meshId];
    if (mesh.skinned || mesh.blend || mesh.water) return false;
    if (!m->surfaces.empty())
        for (u16 i : mesh.materials)
            if (m->materials[i].features >> 16) return false; // surface shaders have no vertex shader for the culled list
    return true;
}

// A storage buffer of at least bytes: a larger one replaces it (its contents are lost; the old one may still be in use by a frame in flight)
bool Renderer::Impl::ensureGpuBuffer(mkrhi::Buffer& buffer, u64& capacity, u64 bytes) {
    if (buffer && capacity >= bytes) return true;
    const u64 grown = bytes + bytes / 2;
    const mkrhi::Buffer fresh = device.createStorageBuffer(grown);
    if (!fresh) return false;
    if (buffer) retiredClusterBuffers.push_back(buffer); // destroyed at the next beginFrame
    buffer = fresh;
    capacity = grown;
    return true;
}

// A range of visibility flags for every mesh. What a new range or buffer holds doesn't matter (GpuCull.hlsl)
bool Renderer::Impl::prepareGpuHistory(const GpuCullMesh* list, u32 count) {
    const auto place = [&] {
        for (u32 i = 0; i < count; ++i) {
            if (list[i].mesh >= gpuHistoryRanges.size()) gpuHistoryRanges.resize(list[i].mesh + 1);
            GpuHistoryRange& r = gpuHistoryRanges[list[i].mesh];
            if (r.capacity >= list[i].count) continue;
            r = {gpuHistoryUsed, list[i].count + list[i].count / 2};
            gpuHistoryUsed += r.capacity;
        }
    };
    place();
    if (gpuHistory && u64{gpuHistoryUsed} * 4 <= gpuHistoryBytes) return true;
    gpuHistoryRanges.clear(); // full: laid out again without the ranges that were outgrown
    gpuHistoryUsed = 0;
    place();
    return ensureGpuBuffer(gpuHistory, gpuHistoryBytes, u64{gpuHistoryUsed} * 4);
}

void Renderer::Impl::dispatchGpuCull(u32 count, u64 recordsAt, u64 viewAt, u32 flags) {
    mkrhi::CommandList& cmd = device.cmd();
    cmd.setPipeline(gpuCullCs);
    GpuCullPush push{device.uploadBufferIndex(), 0, static_cast<u32>(viewAt), device.storageBufferIndex(gpuCullBuffer), 0, 0, 0};
    if (flags & kGpuCullOcclusion) push.history = device.storageBufferIndex(gpuHistory), push.pyramid = device.storageBufferIndex(gpuPyramid);
    for (u32 pass = 0; pass < 4; ++pass) {
        if (pass) cmd.uavBarrier();
        for (u32 i = 0; i < count; ++i) {
            const u32 blocks = (gpuCulled[i].record.count + 63) / 64;
            push.mesh = static_cast<u32>(recordsAt + i * sizeof(GpuCullRecord));
            push.pass = pass | flags;
            cmd.pushConstants(&push, sizeof(push));
            cmd.dispatch(pass == 1 ? (blocks + 63) / 64 : pass == 2 ? 1 : blocks, 1, 1);
        }
    }
}

// The view and the records of one round in the upload ring
static bool uploadGpuCull(mkrhi::Device& device, const GpuCullView& view, u32 count, u64& viewAt, u64& recordsAt, u8*& records) {
    u8* cpu = device.allocUpload(sizeof(view), kRingAlignment, &viewAt);
    records = device.allocUpload(u64{count} * sizeof(GpuCullRecord), kRingAlignment, &recordsAt);
    if (!cpu || !records) return false;
    std::memcpy(cpu, &view, sizeof(view));
    return true;
}

bool Renderer::cullOnGpu(const GpuCullMesh* meshes, u32 count) {
    if (!m || !m->gpuCulling || !m->inFrame || m->inOffscreen || m->sceneBound || !count) return false;
    const auto align16 = [](u64 v) { return (v + 15) & ~u64{15}; };
    m->gpuCulled.clear();
    m->gpuOcclusionPending = false;
    const bool occlusion = m->gpuOcclusion && m->prepareGpuHistory(meshes, count);
    // Uploads the inputs and lays the output buffer out: arguments of every mesh first (both rounds), the counts inside the frustum
    // (gpuCullStats), then each mesh's ranges
    m->gpuCullArgsStride = count;
    u64 size = align16(u64{count} * (2 * kGpuCullArgsBytes + sizeof(u32)));
    for (u32 i = 0; i < count; ++i) {
        const GpuCullMesh& in = meshes[i];
        const GpuMesh& mesh = m->meshes[in.mesh];
        u64 instances = 0, picks = ~0u;
        const u64 bytes = u64{in.count} * sizeof(InstanceData);
        u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &instances);
        if (!cpu) {
            m->warnOverflow(bytes);
            m->gpuCulled.clear();
            return false;
        }
        std::memcpy(cpu, in.instances, bytes);
        if (m->buildPicks(mesh, in.instances, in.count)) {
            u8* dst = m->device.allocUpload(m->instancePicks.size(), kRingAlignment, &picks);
            if (!dst) {
                m->warnOverflow(m->instancePicks.size());
                m->gpuCulled.clear();
                return false;
            }
            std::memcpy(dst, m->instancePicks.data(), m->instancePicks.size());
        }
        GpuCullRecord r{};
        r.bounds[0] = mesh.bounds.center.x, r.bounds[1] = mesh.bounds.center.y, r.bounds[2] = mesh.bounds.center.z, r.bounds[3] = mesh.bounds.radius;
        r.boxCenter[0] = mesh.boxCenter.x, r.boxCenter[1] = mesh.boxCenter.y, r.boxCenter[2] = mesh.boxCenter.z;
        r.boxExtent[0] = mesh.boxExtent.x, r.boxExtent[1] = mesh.boxExtent.y, r.boxExtent[2] = mesh.boxExtent.z;
        r.margin = r.hiddenMargin = mesh.bounds.margin;
        for (const u16 i : mesh.materials) {
            const MaterialGpu& mat = m->materials[i];
            f32 reach = mat.features & kMaterialOutline ? std::abs(mat.outlineWidth) : 0.0f;
            if (reach > 0.0f && mat.outlineWidthMode == kOutlineScreen) reach *= screenHeightAt(m->sceneParams.viewProj, mesh.bounds, in.instances, in.count);
            if (mat.features & kMaterialWind) reach += std::abs(mat.windStrength * m->sceneParams.windStrength);
            r.hiddenMargin = std::max(r.hiddenMargin, mesh.bounds.margin + reach);
        }
        r.count = in.count;
        r.instances = static_cast<u32>(instances);
        r.picks = static_cast<u32>(picks);
        r.indexCount = mesh.indexCount;
        r.history = occlusion ? m->gpuHistoryRanges[in.mesh].at * 4 : 0;
        const auto ranges = [&](GpuCullRecord& to) {
            to.flags = static_cast<u32>(size);
            size += align16(u64{in.count} * 4);
            to.blocks = static_cast<u32>(size);
            size += align16(u64{(in.count + 63) / 64} * 4);
            to.outInstances = static_cast<u32>(size);
            size += align16(bytes);
            to.outPicks = static_cast<u32>(size);
            if (r.picks != ~0u) size += align16(u64{in.count} * kInstancePickBytes);
        };
        r.args = i * kGpuCullArgsBytes;
        r.inside = count * 2 * kGpuCullArgsBytes + i * static_cast<u32>(sizeof(u32));
        ranges(r);
        GpuCullRecord second = r;
        if (occlusion) {
            second.args = (count + i) * kGpuCullArgsBytes;
            second.inside = ~0u;
            second.firstFlags = r.flags;
            ranges(second);
        }
        m->gpuCulled.push_back({in.mesh, in.instances, r, second});
    }
    GpuCullView view{};
    view.count = m->frustum.count;
    std::memcpy(view.planes, m->frustum.planes, sizeof(view.planes));
    u64 viewAt = 0, recordsAt = 0;
    u8* records = nullptr;
    if (!uploadGpuCull(m->device, view, count, viewAt, recordsAt, records) || !m->ensureGpuBuffer(m->gpuCullBuffer, m->gpuCullBytes, size)) {
        m->warnOverflow(u64{count} * sizeof(GpuCullRecord));
        m->gpuCulled.clear();
        return false;
    }
    for (u32 i = 0; i < count; ++i) std::memcpy(records + i * sizeof(GpuCullRecord), &m->gpuCulled[i].record, sizeof(GpuCullRecord));
    if (occlusion) { // the pyramid's size: every level from half size down to one texel
        u64 bytes = 0;
        for (u32 w = m->mainChain.width, h = m->mainChain.height; w > 1 || h > 1;) w = (w + 1) / 2, h = (h + 1) / 2, bytes += u64{w} * h * 4;
        m->gpuOcclusionPending = m->ensureGpuBuffer(m->gpuPyramid, m->gpuPyramidBytes, std::max<u64>(bytes, 16));
    }
    mkrhi::CommandList& cmd = m->device.cmd();
    m->endPass(); // the dispatches aren't part of the pass measured before (the shadows)
    cmd.bufferBarrier(m->gpuCullBuffer, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    if (m->gpuOcclusionPending) cmd.bufferBarrier(m->gpuHistory, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    m->dispatchGpuCull(count, recordsAt, viewAt, m->gpuOcclusionPending ? kGpuCullOcclusion : 0);
    if (m->gpuOcclusionPending) cmd.bufferBarrier(m->gpuHistory, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    cmd.bufferBarrier(m->gpuCullBuffer, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    return true;
}

// drawMesh for one round's list of a mesh: the same draws with the culled vertex shaders and indirect arguments
void Renderer::Impl::drawGpuList(const GpuCulledMesh& culled, const GpuCullRecord& r) {
    const GpuMesh& mesh = meshes[culled.mesh];
    ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), r.outInstances, 0, r.picks != ~0u ? r.outPicks : 0};
    push.paletteOffset = device.bufferIndex(gpuCullBuffer); // MK_GPU_CULLED reads there
    push.highlight = highlight;
    mesh.setBox(push);
    mkrhi::CommandList& cmd = device.cmd();
    const u32 model = static_cast<u32>(lighting);
    const u32 look = lookOf(mesh);
    cmd.setPipeline(look != kLookCount ? forwardCulledLook[look][mesh.doubleSided][model]
                    : mesh.doubleSided ? forwardCulledTwo[model]
                                       : forwardCulled[model]);
    cmd.pushConstants(&push, sizeof(push));
    cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
    cmd.setIndexBuffer(mesh.indexBuffer);
    cmd.drawIndexedIndirect(gpuCullBuffer, r.args);
    stats.drawCalls += 1;
    if (mesh.outline) {
        cmd.setPipeline(outlineCulled);
        const ForwardPush hull = outlinePush(push);
        cmd.pushConstants(&hull, sizeof(hull));
        cmd.drawIndexedIndirect(gpuCullBuffer, r.args);
        stats.drawCalls += 1;
    }
    if ((ssr || ssgi) && !sceneResolved && normalDraws.size() < kMaxNormalDraws)
        normalDraws.push_back({culled.mesh, r.outInstances, r.count, push.lightOffset, 0, ~0u, r.args});
}

void Renderer::drawGpuCulled(MeshId meshId) {
    if (!m || !m->inFrame) return;
    const auto culled = std::lower_bound(m->gpuCulled.begin(), m->gpuCulled.end(), meshId, // in mesh order (DrawList::submit)
                                         [](const Impl::GpuCulledMesh& c, MeshId id) { return c.mesh < id; });
    if (culled == m->gpuCulled.end() || culled->mesh != meshId) return;
    m->ensureScene();
    m->noteVelocity(meshId, culled->instances, culled->record.count, 0); // every moving instance: those outside the view cover no pixels
    m->drawGpuList(*culled, culled->record);
    m->stats.instances += culled->record.count;
    m->device.cmd().setPipeline(m->scenePipeline());
}

// The second round of occlusion culling: the depth drawn so far becomes the pyramid, and what the first round left out but can be seen is drawn
void Renderer::finishGpuCulling() {
    if (!m || !m->inFrame || !m->gpuOcclusionPending) return;
    m->gpuOcclusionPending = false;
    m->ensureScene();
    const u32 count = static_cast<u32>(m->gpuCulled.size());
    GpuCullView view{};
    view.count = m->frustum.count;
    std::memcpy(view.planes, m->frustum.planes, sizeof(view.planes));
    std::memcpy(view.viewProj, m->sceneParams.viewProj.m, sizeof(view.viewProj));
    std::copy(m->depthViewport, m->depthViewport + 4, view.viewport);
    view.width = m->mainChain.width, view.height = m->mainChain.height;
    u32 at = 0;
    for (u32 w = view.width, h = view.height; (w > 1 || h > 1) && view.levels < kMaxPyramidLevels;) {
        w = (w + 1) / 2, h = (h + 1) / 2;
        view.levelOffsets[++view.levels] = at;
        at += w * h * 4;
    }
    u64 viewAt = 0, recordsAt = 0;
    u8* records = nullptr;
    const u32 depth = m->depthTarget ? m->device.depthTextureIndex(m->depthTarget) : 0;
    const bool uploaded = uploadGpuCull(m->device, view, count, viewAt, recordsAt, records);
    if (!uploaded || !depth || !view.levels) { // the upload ring is full (or no depth to read): draws what the first round left out the plain way
        m->warnOverflow(u64{count} * sizeof(GpuCullRecord));
        for (const Impl::GpuCulledMesh& c : m->gpuCulled) drawInstances(c.mesh, c.instances, c.record.count);
        return;
    }
    for (u32 i = 0; i < count; ++i) std::memcpy(records + i * sizeof(GpuCullRecord), &m->gpuCulled[i].second, sizeof(GpuCullRecord));
    mkrhi::CommandList& cmd = m->device.cmd();
    cmd.beginDepthRead(m->depthTarget);
    cmd.bufferBarrier(m->gpuPyramid, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    cmd.setPipeline(m->depthPyramidCs);
    for (u32 level = 1, w = view.width, h = view.height; level <= view.levels; ++level) {
        w = (w + 1) / 2, h = (h + 1) / 2;
        const GpuCullPush push{m->device.uploadBufferIndex(), level, static_cast<u32>(viewAt), depth, 0, 0, m->device.storageBufferIndex(m->gpuPyramid)};
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch((w + 7) / 8, (h + 7) / 8, 1);
        cmd.uavBarrier();
    }
    cmd.bufferBarrier(m->gpuCullBuffer, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    cmd.bufferBarrier(m->gpuHistory, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
    m->dispatchGpuCull(count, recordsAt, viewAt, kGpuCullOcclusion | kGpuCullSecondRound);
    cmd.bufferBarrier(m->gpuHistory, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    cmd.bufferBarrier(m->gpuCullBuffer, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    cmd.bufferBarrier(m->gpuPyramid, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
    cmd.resumeDepthRead(m->depthTarget);
    cmd.endDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    for (const Impl::GpuCulledMesh& c : m->gpuCulled) m->drawGpuList(c, c.second);
    cmd.setPipeline(m->scenePipeline());
}

GpuCullStats Renderer::gpuCullStats() {
    GpuCullStats stats;
    if (!m || m->inFrame || m->gpuCulled.empty()) return stats;
    const size_t count = m->gpuCullArgsStride;
    std::vector<u32> data(count * 11); // two rounds of arguments, then the counts inside the frustum
    if (!m->device.readBuffer(m->gpuCullBuffer, 0, data.data(), data.size() * sizeof(u32))) return stats;
    const bool twoRounds = m->gpuCulled[0].second.args != m->gpuCulled[0].record.args;
    for (size_t i = 0; i < count; ++i) {
        stats.tested += m->gpuCulled[i].record.count;
        stats.drawn += data[i * 5 + 1] + (twoRounds ? data[(count + i) * 5 + 1] : 0);
        stats.inside += data[count * 10 + i];
        ++stats.meshes;
    }
    return stats;
}

void Renderer::drawParticles(const Particle* particles, u32 count) {
    if (!m || !m->inFrame || !particles || count == 0) return;
    if (m->debugView == DebugView::Overdraw) { // counted like the meshes: the built-in look shader has that view
        m->lookScratch.clear();
        for (u32 i = 0; i < count; ++i) m->lookScratch.push_back(particleLook(particles[i]));
        drawParticleLooks(m->lookScratch.data(), nullptr, count);
        return;
    }
    m->ensureScene();
    count = std::min(count, kMaxParticlesPerFrame);
    const u64 bytes = static_cast<u64>(count) * sizeof(Particle);
    u64 offset = 0;
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, particles, bytes);
    // Soft particles: only when the scene pass kept its depth and a particle has a fade distance. Otherwise the shader sees
    // depthTexture 0 and skips the fade (no pass over the upload copy: that memory may be write-combined, slow to read back)
    bool soft = false;
    if (m->depthTarget) {
        for (u32 i = 0; i < count && !soft; ++i) soft = (particles[i].flags >> kParticleSoftShift) != 0;
    }
    mkrhi::CommandList& cmd = m->device.cmd();
    const bool vfxPass = m->openPass == static_cast<i32>(GpuPass::Opaque); // offscreen (lookdev) isn't measured separately
    if (vfxPass) m->beginPass(GpuPass::Vfx);
    cmd.setPipeline(m->particles);
    ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), static_cast<u32>(offset), 0, 0};
    if (soft) {
        cmd.beginDepthRead(m->depthTarget);
        cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
        cmd.setPipeline(m->particles);
        push.debugView = m->device.depthTextureIndex(m->depthTarget); // Particle.hlsl: depth texture
    }
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(6, count);
    if (soft) cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline()); // if more 3D is drawn after (drawToTarget etc.)
    m->stats.drawCalls += 1; // the Vfx section lasts until beginOverlay (UI) (particles are last in DrawList::submit)
}

u32 particleBits(f32 value) {
    u32 bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

u32 packDirection(Vec3 d) {
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const auto part = [len](f32 v) { return static_cast<u32>(static_cast<i32>(std::lround((len > 0.0f ? v / len : 0.0f) * 511.0f))) & 0x3FFu; };
    return part(d.x) | part(d.y) << 10 | part(d.z) << 20;
}

u32 particleLife(f32 life, f32 random) {
    const auto part = [](f32 v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
    return part(life) | part(random) << 16;
}

ParticleLook particleLook(const Particle& p) {
    ParticleLook look;
    look.position = p.position;
    look.size = look.sizeEnd = p.size;
    look.color = look.colorEnd = p.color;
    look.rotation = particleBits(p.rotation);
    look.softness = p.softness;
    look.flags = p.flags; // kParticleAdditive and the soft fade have the same bits
    static_assert(kParticleAdditive == kLookAdditive);
    return look;
}

bool Renderer::Impl::buildLook(LookShader& s, const mkrhi::ShaderCode& ps) {
    if (!ps.data || !ps.size) return false;
    const u8* bytes = static_cast<const u8*>(ps.data);
    std::vector<u8> code(bytes, bytes + ps.size); // kept: shader hot reload builds from the desc again
    bool ok = true;
    for (u32 i = 0; i < 4; ++i) {
        const bool multiply = i & 1;
        mkrhi::PipelineDesc d = particleDesc;
        d.vs = i < 2 ? mkrhi::ShaderCode{g_ParticleLookVS, sizeof(g_ParticleLookVS)} : mkrhi::ShaderCode{g_ParticleGpuVS, sizeof(g_ParticleGpuVS)};
        d.ps = {code.data(), code.size()};
        d.premultipliedBlend = !multiply;
        d.multiplyBlend = multiply;
        s.desc[i] = d;
        if (i >= 2 && !gpuLooks) continue; // buildGpuLooks
        if (!s.pipeline[i]) ok &= static_cast<bool>(s.pipeline[i] = device.createPipeline(d));
        else ok &= device.recreatePipeline(s.pipeline[i], d);
    }
    s.code = std::move(code); // the descs point at the same bytes
    return ok;
}

bool Renderer::Impl::buildGpuLooks() {
    if (gpuLooks) return true;
    if (!gpuParticlesCs) gpuParticlesCs = device.createComputePipeline({{g_GpuParticlesCS, sizeof(g_GpuParticlesCS)}});
    bool ok = static_cast<bool>(gpuParticlesCs);
    for (const auto& s : lookShaders)
        for (u32 i = 2; i < 4; ++i)
            if (ok && !s->pipeline[i]) ok = static_cast<bool>(s->pipeline[i] = device.createPipeline(s->desc[i]));
    return gpuLooks = ok;
}

// The point lights at a place, from all sides alike and without shadows (GpuParticles.hlsl lightsAt is the same sum): a puff has no one side that faces them
static Vec3 lookLight(const std::vector<PointLight>& lights, const Vec3& p) {
    Vec3 sum{0.0f, 0.0f, 0.0f};
    const size_t count = std::min<size_t>(lights.size(), 64);
    for (size_t i = 0; i < count; ++i) {
        const PointLight& l = lights[i];
        const Vec3 way = l.position - p;
        const f32 d2 = dot(way, way), range = std::max(l.range, 1e-3f), range2 = range * range;
        if (d2 >= range2) continue;
        const f32 window = 1.0f - (d2 * d2) / (range2 * range2);
        f32 fall = window * window / (d2 + 1.0f);
        if (l.outerAngle > 0.0f) {
            const f32 outer = std::min(l.outerAngle, 1.55f), inner = std::clamp(l.innerAngle, 0.0f, outer), cosOuter = std::cos(outer);
            const f32 s = std::clamp((dot(way, normalize(l.direction)) / -std::sqrt(std::max(d2, 1e-8f)) - cosOuter) / std::max(std::cos(inner) - cosOuter, 1e-3f), 0.0f, 1.0f);
            fall *= s * s;
        }
        sum += l.color * fall;
    }
    return sum * 0.5f;
}

u32 Renderer::createParticleShader(const mkrhi::ShaderCode& ps) {
    if (!m || m->lookShaders.size() >= 0xFFFF) return 0;
    auto s = std::make_unique<Impl::LookShader>();
    if (!m->buildLook(*s, ps)) {
        MKRHI_WARN("createParticleShader: pipeline creation failed");
        return 0;
    }
    m->lookShaders.push_back(std::move(s));
    return static_cast<u32>(m->lookShaders.size() - 1);
}

bool Renderer::updateParticleShader(u32 shader, const mkrhi::ShaderCode& ps) {
    return m && shader && shader < m->lookShaders.size() && m->buildLook(*m->lookShaders[shader], ps);
}

void Renderer::drawParticleLooks(const ParticleLook* looks, const u16* shaders, u32 count) {
    if (!m || !m->inFrame || !looks || count == 0) return;
    m->ensureScene();
    count = std::min(count, kMaxParticleLooksPerFrame);
    const u64 bytes = static_cast<u64>(count) * sizeof(ParticleLook);
    u64 offset = 0;
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, looks, bytes);
    // The point lights' light on lit ones, summed here rather than in the vertex shader (a loop over the light table there doesn't link on Adreno 6xx)
    u32 lightOffset = 0xFFFFFFFFu;
    if (!m->frameLights.empty() && std::any_of(looks, looks + count, [](const ParticleLook& l) { return (l.flags & kLookLit) != 0; })) {
        const u64 lightBytes = static_cast<u64>(count) * sizeof(Vec3);
        u64 at = 0;
        if (u8* to = m->device.allocUpload(lightBytes, kRingAlignment, &at)) {
            static_assert(sizeof(Vec3) == 12);
            for (u32 i = 0; i < count; ++i) {
                const Vec3 light = looks[i].flags & kLookLit ? lookLight(m->frameLights, looks[i].position) : Vec3{0.0f, 0.0f, 0.0f};
                std::memcpy(to + static_cast<size_t>(i) * sizeof(Vec3), &light, sizeof(Vec3));
            }
            lightOffset = static_cast<u32>(at);
        } else m->warnOverflow(lightBytes);
    }
    bool soft = false; // as in drawParticles
    if (m->depthTarget)
        for (u32 i = 0; i < count && !soft; ++i) soft = (looks[i].flags >> kParticleSoftShift) != 0;
    mkrhi::CommandList& cmd = m->device.cmd();
    if (m->openPass == static_cast<i32>(GpuPass::Opaque)) m->beginPass(GpuPass::Vfx);
    if (soft) {
        cmd.beginDepthRead(m->depthTarget);
        cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    }
    const bool overdraw = m->debugView == DebugView::Overdraw;
    // One draw per run: the order is the picture
    const auto kindOf = [&](u32 i) {
        const u32 shader = shaders && shaders[i] < m->lookShaders.size() ? shaders[i] : 0;
        return shader * 2 + ((looks[i].flags & kLookMultiply) && !overdraw ? 1u : 0u);
    };
    for (u32 first = 0; first < count;) {
        const u32 kind = kindOf(first);
        u32 end = first + 1;
        while (end < count && kindOf(end) == kind) ++end;
        cmd.setPipeline(m->lookShaders[kind / 2]->pipeline[kind & 1]);
        ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), static_cast<u32>(offset), 0, 0};
        if (soft) push.debugView = m->device.depthTextureIndex(m->depthTarget);
        push.lightOffset = lightOffset;
        push.paletteOffset = first;
        push.highlight = overdraw ? 1 : 0;
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(6, end - first);
        m->stats.drawCalls += 1;
        first = end;
    }
    if (soft) cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
}

bool Renderer::gpuParticlesSupported() const { // before the first frame there is no scene target to ask yet
    return m && std::string_view(mkrhi::backendName()) != "webgpu" && (!m->mainChain.scene || softParticlesSupported());
}

u32 Renderer::createGpuParticles(u32 capacity, bool graph) {
    if (!gpuParticlesSupported() || !capacity || !m->buildGpuLooks()) return 0;
#ifndef MKRHI_BACKEND_WEBGPU
    if (graph && !m->gpuParticlesGraphCs) m->gpuParticlesGraphCs = m->device.createComputePipeline({{g_GpuParticlesGraphCS, sizeof(g_GpuParticlesGraphCS)}});
#endif
    if (graph && !m->gpuParticlesGraphCs) return 0;
    Impl::GpuParticleBuffer b;
    b.capacity = std::min(capacity, kMaxGpuParticles);
    b.graph = graph;
    b.state = m->device.createStorageBuffer(static_cast<u64>(b.capacity) * (kGpuParticleBytes + (graph ? kGpuGraphBytes : 0))); // zeros: every slot empty
    if (!b.state) return 0;
    ++m->gpuParticlesAlive;
    for (size_t i = 0; i < m->gpuParticles.size(); ++i)
        if (!m->gpuParticles[i].capacity) {
            m->gpuParticles[i] = b;
            return static_cast<u32>(i + 1);
        }
    m->gpuParticles.push_back(b);
    return static_cast<u32>(m->gpuParticles.size());
}

void Renderer::destroyGpuParticles(u32 buffer) {
    if (!m || !buffer || buffer > m->gpuParticles.size() || !m->gpuParticles[buffer - 1].capacity) return;
    m->device.destroyBuffer(m->gpuParticles[buffer - 1].state);
    m->gpuParticles[buffer - 1] = {};
    --m->gpuParticlesAlive;
}

void Renderer::drawGpuParticles(const GpuParticlesDraw* draws, u32 count) {
    if (!m || !m->inFrame || !draws || !count || !m->depthTarget || !gpuParticlesSupported()) return;
    m->ensureScene();
    struct Ready {
        const Impl::GpuParticleBuffer* buffer;
        const GpuParticlesDraw* draw;
        u32 offset;
        bool step, graphed;
        u32 graph; // in the ring
    };
    std::vector<Ready> ready;
    const u32 depth = m->device.depthTextureIndex(m->depthTarget);
    for (u32 i = 0; i < count; ++i) {
        const GpuParticlesDraw& d = draws[i];
        if (!d.buffer || d.buffer > m->gpuParticles.size() || !m->gpuParticles[d.buffer - 1].capacity) continue;
        Impl::GpuParticleBuffer& b = m->gpuParticles[d.buffer - 1];
        u64 offset = 0;
        u8* cpu = m->device.allocUpload(sizeof(GpuParticles), kRingAlignment, &offset);
        if (!cpu) {
            m->warnOverflow(sizeof(GpuParticles));
            break;
        }
        u64 graph = 0;
        if (const u64 bytes = d.graph.size() * sizeof(u32); b.graph && bytes) {
            if (u8* to = m->device.allocUpload(bytes, kRingAlignment, &graph)) std::memcpy(to, d.graph.data(), bytes);
            else {
                m->warnOverflow(bytes);
                break;
            }
        }
        const bool graphed = b.graph && !d.graph.empty();
        GpuParticles e = d.emitter;
        if (!graphed) e.state &= ~kGpuParticlesGraphLook;
        e.capacity = b.capacity;
        e.births = std::min(e.births, b.capacity);
        std::memcpy(cpu, &e, sizeof(e));
        const bool step = b.stepped != m->gpuFrame && (e.dt > 0.0f || e.births || graphed || (e.state & kGpuParticlesReset)); // the second view draws what the first one moved. A graph's look can change without time
        b.stepped = m->gpuFrame;
        ready.push_back({&b, &d, static_cast<u32>(offset), step, graphed, static_cast<u32>(graph)});
    }
    if (ready.empty()) return;
    mkrhi::CommandList& cmd = m->device.cmd();
    if (m->openPass == static_cast<i32>(GpuPass::Opaque)) m->beginPass(GpuPass::Vfx);
    cmd.beginDepthRead(m->depthTarget);
    bool stepped = false;
    for (const Ready& r : ready) {
        if (!r.step) continue;
        cmd.bufferBarrier(r.buffer->state, mkrhi::BufferState::ShaderRead, mkrhi::BufferState::UnorderedAccess);
        cmd.setPipeline(r.graphed ? m->gpuParticlesGraphCs : m->gpuParticlesCs);
        GpuPush push;
        push.ring = m->device.uploadBufferIndex();
        push.frameOffset = static_cast<u32>(m->frameOffset);
        push.emitter = r.offset;
        push.state = m->device.storageBufferIndex(r.buffer->state);
        push.depthTexture = depth;
        push.graph = r.graph;
        std::copy(m->depthViewport, m->depthViewport + 4, push.viewport);
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch((r.buffer->capacity + 63) / 64, 1, 1);
        cmd.bufferBarrier(r.buffer->state, mkrhi::BufferState::UnorderedAccess, mkrhi::BufferState::ShaderRead);
        stepped = true;
    }
    if (stepped) cmd.resumeDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    const bool overdraw = m->debugView == DebugView::Overdraw;
    for (const Ready& r : ready) {
        const u32 shader = r.draw->shader < m->lookShaders.size() ? r.draw->shader : 0;
        cmd.setPipeline(m->lookShaders[shader]->pipeline[2 + ((r.draw->emitter.look & kLookMultiply) && !overdraw ? 1 : 0)]);
        ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), r.offset, 0, 0};
        push.debugView = depth;
        push.paletteOffset = m->device.bufferIndex(r.buffer->state);
        push.highlight = overdraw ? 1 : 0;
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(6, r.buffer->capacity);
        m->stats.drawCalls += 1;
    }
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
}

void Renderer::setSoftParticles(bool enabled) {
    if (m) m->softParticles = enabled;
}

void Renderer::setDecals(bool enabled) {
    if (m) m->decals = enabled;
}

bool Renderer::decalsSupported() const { return softParticlesSupported(); }

void Renderer::drawDecals(const Decal* decals, u32 count) {
    if (!m || !m->inFrame || !m->decals || !m->depthTarget || !decals || count == 0) return;
    m->ensureScene();
    count = std::min(count, kMaxDecalsPerFrame);
    const u64 bytes = static_cast<u64>(count) * sizeof(Decal);
    u64 offset = 0;
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, decals, bytes);
    mkrhi::CommandList& cmd = m->device.cmd();
    if (m->openPass == static_cast<i32>(GpuPass::Opaque)) m->beginPass(GpuPass::Vfx);
    cmd.beginDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->decalPipe);
    ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), static_cast<u32>(offset), 0, 0};
    push.debugView = m->device.depthTextureIndex(m->depthTarget); // Decal.hlsl: depth texture
    for (u32 i = 0; i < 4; ++i) push.boxCenter[i] = m->depthViewport[i];  // Decal.hlsl: viewport rect
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(36, count);
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 1;
}

void Renderer::setMotionBlur(bool enabled, f32 shutter, f32 maxBlurPx) {
    if (!m) return;
    m->motionBlur = enabled;
    m->mbShutter = std::clamp(shutter, 0.0f, 2.0f);
    m->mbMaxPx = std::clamp(maxBlurPx, 2.0f, 64.0f);
}

bool Renderer::motionBlurSupported() const { return softParticlesSupported(); }

void Renderer::setScreenSpaceReflections(bool enabled, f32 intensity, f32 maxDistance, f32 maxRoughness) {
    if (!m) return;
    m->ssr = enabled;
    m->ssrIntensity = std::clamp(intensity, 0.0f, 2.0f);
    m->ssrDistance = std::clamp(maxDistance, 2.0f, 100.0f);
    m->ssrRoughMax = std::clamp(maxRoughness, 0.05f, 1.0f);
}

bool Renderer::screenSpaceReflectionsSupported() const { return softParticlesSupported(); }

void Renderer::Impl::destroySsgiTargets() {
    for (mkrhi::RenderTarget* t : {&ssgiNormalT, &ssgiAlbedoT, &ssgiAmbientT, &ssgiRawT, &ssgiFilterT[0], &ssgiFilterT[1], &ssgiOut}) device.destroyRenderTarget(*t), *t = {};
    for (mkrhi::RenderTarget& t : ssgiHitT) device.destroyRenderTarget(t), t = {};
    ssgiSize[0] = ssgiSize[1] = 0;
}

void Renderer::Impl::drawNormalPass(mkrhi::RenderTarget target, u32 mode, u32 depthTexture, bool skinned) {
    mkrhi::CommandList& cmd = device.cmd();
    const f32 empty[4] = {}; // no surface: without it, what moved away since the last frame would stay
    cmd.beginTarget(target, empty, 0.0f);
    cmd.setViewport(depthViewport[0], depthViewport[1], depthViewport[2], depthViewport[3]);
    u32 bound = ~0u; // 0 static, 1 GPU culled, 2 skinned
    for (const NormalDraw& d : normalDraws) {
        const GpuMesh& mesh = meshes[d.mesh];
        if (mesh.skinned && !skinned) continue;
        const u32 kind = mesh.skinned ? 2 : d.args != ~0u ? 1 : 0;
        if (bound != kind) cmd.setPipeline(kind == 2 ? ssrNormalSkin : kind == 1 ? ssrNormalCulled : ssrNormal), bound = kind;
        const bool culledBound = kind == 1;
        ForwardPush push{device.uploadBufferIndex(), static_cast<u32>(frameOffset), d.offset, depthTexture, d.lightOffset};
        push.highlight = mode;
        push.paletteOffset = culledBound ? device.bufferIndex(gpuCullBuffer) : d.palette;
        mesh.setBox(push);
        if (mesh.skinned) push.setOffsets(d.vertexOffsets);
        cmd.pushConstants(&push, sizeof(push));
        cmd.setVertexBuffer(mesh.vertexBuffer, mesh.stride());
        cmd.setIndexBuffer(mesh.indexBuffer);
        if (culledBound) {
            cmd.drawIndexedIndirect(gpuCullBuffer, d.args);
            stats.drawCalls += 1;
            continue;
        }
        cmd.drawIndexed(mesh.indexCount, d.count);
        stats.drawCalls += 1;
        if (!mesh.skinned && drawMoved(mesh, push, d.count, [](const SurfaceShader& s) { return s.normal; })) bound = ~0u;
    }
    cmd.endTarget(target);
}

bool Renderer::Impl::prepareSsgi(u32 w, u32 h) {
    if (!ssgi || lighting != LightingModel::Pbr || sceneScale < 0.999f || debugView != DebugView::None || normalDraws.empty() || !ssrNormal || !ssgiDepth ||
        !ssgiTrace || !ssgiGather || !ssgiTemporal || !ssgiFilter || !ssgiComposite)
        return false;
    if (ssgiSize[0] != w || ssgiSize[1] != h) {
        destroySsgiTargets();
        for (mkrhi::RenderTarget* t : {&ssgiNormalT, &ssgiAlbedoT, &ssgiAmbientT}) *t = device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr);
        for (mkrhi::RenderTarget* t : {&ssgiRawT, &ssgiFilterT[0], &ssgiFilterT[1], &ssgiOut}) *t = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        ssgiSize[0] = w, ssgiSize[1] = h;
    }
    for (u32 i = 0; i < ssgiRays; ++i)
        if (!ssgiHitT[i]) ssgiHitT[i] = device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr);
    ViewHistory& hist = history();
    for (u32 i = 0; i < 2; ++i) {
        // A view's own targets: made again when the window size changes (dropHistory in resizeChain)
        if (!hist.giLight[i]) hist.giLight[i] = device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr), hist.giFrames = 0;
        if (!hist.giDepth[i]) hist.giDepth[i] = device.createRenderTarget(w, h, mkrhi::TargetKind::Ldr), hist.giFrames = 0;
        if (!hist.giLight[i] || !hist.giDepth[i]) return false;
    }
    if (!ssgiNormalT || !ssgiAlbedoT || !ssgiAmbientT || !ssgiRawT || !ssgiFilterT[0] || !ssgiFilterT[1] || !ssgiOut) return false;
    for (u32 i = 0; i < ssgiRays; ++i)
        if (!ssgiHitT[i]) return false;
    if (hist.giSerial + 1 != frameSerial) hist.giFrames = 0; // not drawn in the last frame: the history is stale
    SsgiConstants constants{};
    std::memcpy(constants.prevViewProj, hist.giFrames ? hist.giPrevVP.m : viewProj.m, sizeof(constants.prevViewProj));
    for (u32 i = 0; i < ssgiRays; ++i) constants.hits[i] = device.textureIndex(device.renderTargetTexture(ssgiHitT[i]));
    u64 at = 0;
    u8* cpu = device.allocUpload(sizeof(constants), kRingAlignment, &at);
    if (!cpu) {
        warnOverflow(sizeof(constants));
        return false;
    }
    std::memcpy(cpu, &constants, sizeof(constants));
    ssgiPush = {};
    ssgiPush.ring = device.uploadBufferIndex();
    ssgiPush.frameOffset = static_cast<u32>(frameOffset);
    ssgiPush.extra = static_cast<u32>(at);
    for (u32 i = 0; i < 4; ++i) ssgiPush.viewport[i] = depthViewport[i];
    hist.giWrite ^= 1u;
    return true;
}

void Renderer::Impl::traceSsgi() {
    mkrhi::CommandList& cmd = device.cmd();
    const u32 depth = device.depthTextureIndex(mainChain.scene);
    drawNormalPass(ssgiNormalT, 0, depth, true);
    drawNormalPass(ssgiAlbedoT, 1, depth, true);
    drawNormalPass(ssgiAmbientT, 2, depth, true);
    ViewHistory& hist = history();
    SsgiPush push = ssgiPush;
    push.textures[0] = depth;
    push.textures[1] = device.textureIndex(device.renderTargetTexture(ssgiNormalT));
    const auto pass = [&](mkrhi::RenderTarget target, mkrhi::Pipeline pipeline) {
        cmd.beginTarget(target, nullptr, 0.0f);
        cmd.setViewport(depthViewport[0], depthViewport[1], depthViewport[2], depthViewport[3]);
        cmd.setPipeline(pipeline);
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(3, 1);
        cmd.endTarget(target);
        stats.drawCalls += 1;
    };
    pass(hist.giDepth[hist.giWrite], ssgiDepth);
    for (u32 i = 0; i < ssgiRays; ++i) {
        push.params[0] = ssgiRadius, push.params[1] = static_cast<f32>(kSsgiSteps);
        push.params[2] = static_cast<f32>((hist.giFrames % 64u) * kSsgiMaxRays + i);
        pass(ssgiHitT[i], ssgiTrace);
    }
}

void Renderer::Impl::resolveSsgi() {
    mkrhi::CommandList& cmd = device.cmd();
    ViewHistory& hist = history();
    const u32 write = hist.giWrite, read = write ^ 1u;
    const auto index = [&](mkrhi::RenderTarget t) { return device.textureIndex(device.renderTargetTexture(t)); };
    const u32 scene = index(mainChain.scene), normal = index(ssgiNormalT), depth = index(hist.giDepth[write]);
    const auto pass = [&](mkrhi::RenderTarget target, mkrhi::Pipeline pipeline, std::initializer_list<u32> textures, f32 param) {
        SsgiPush push = ssgiPush;
        std::copy(textures.begin(), textures.end(), push.textures);
        push.params[0] = param;
        cmd.beginTarget(target, nullptr, 0.0f);
        cmd.setViewport(depthViewport[0], depthViewport[1], depthViewport[2], depthViewport[3]);
        cmd.setPipeline(pipeline);
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(3, 1);
        cmd.endTarget(target);
        stats.drawCalls += 1;
    };
    pass(ssgiRawT, ssgiGather, {scene, index(ssgiAmbientT)}, static_cast<f32>(ssgiRays));
    // The plain mean of the first frames, then an exponential one: a tenth of every new frame
    const f32 alpha = std::max(1.0f / static_cast<f32>(hist.giFrames + 1u), 0.1f);
    pass(hist.giLight[write], ssgiTemporal, {index(ssgiRawT), index(hist.giLight[read]), depth, index(hist.giDepth[read]), normal}, alpha);
    u32 light = index(hist.giLight[write]); // the history keeps the unfiltered values, so the blur doesn't grow over the frames
    for (u32 i = 0; i < 3; ++i) {
        const mkrhi::RenderTarget target = ssgiFilterT[i & 1u];
        pass(target, ssgiFilter, {light, normal, depth}, static_cast<f32>(1u << i));
        light = index(target);
    }
    // The composite covers the whole target: outside the view's rect the normal target is empty and the scene passes through
    SsgiPush push = ssgiPush;
    const u32 textures[5] = {scene, light, index(ssgiAlbedoT), index(ssgiAmbientT), normal};
    std::memcpy(push.textures, textures, sizeof(textures));
    push.params[0] = ssgiIntensity;
    cmd.beginTarget(ssgiOut, nullptr, 0.0f);
    cmd.setViewport(0.0f, 0.0f, static_cast<f32>(ssgiSize[0]), static_cast<f32>(ssgiSize[1]));
    cmd.setPipeline(ssgiComposite);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endTarget(ssgiOut);
    stats.drawCalls += 1;
    mainChain.display = ssgiOut;
    hist.giPrevVP = viewProj;
    hist.giSerial = frameSerial;
    hist.giFrames++;
}

void Renderer::setScreenSpaceGi(bool enabled, f32 intensity, f32 radius, u32 raysPerPixel) {
    if (!m) return;
    if (enabled && !m->ssgi)
        for (Impl::ViewHistory& h : m->histories) h.giFrames = 0; // the same random sequence every time it is switched on
    m->ssgi = enabled;
    m->ssgiIntensity = std::clamp(intensity, 0.0f, 4.0f);
    m->ssgiRadius = std::clamp(radius, 0.25f, 50.0f);
    m->ssgiRays = std::clamp<u32>(raysPerPixel, 1, kSsgiMaxRays);
}

bool Renderer::screenSpaceGiSupported() const { return softParticlesSupported() && m && m->ssgiComposite; }

void Renderer::setShadowCache(bool enabled) {
    if (!m) return;
    m->shadowCache = enabled;
    if (!enabled) m->sunShadowKey = m->localShadowKey = 0; // the atlases may be drawn over while it is off
}

u32 Renderer::shadowCacheHits() const { return m ? m->shadowFramesSkipped : 0; }

void Renderer::setDepthOfField(bool enabled, f32 focusDistance, f32 maxBlurPx, f32 sharpZone) {
    if (!m) return;
    m->dof = enabled;
    m->dofFocus = std::clamp(focusDistance, 0.1f, 10000.0f);
    m->dofBlur = std::clamp(maxBlurPx, 1.0f, 24.0f);
    m->dofSharp = std::clamp(sharpZone, 0.0f, 0.9f);
}

bool Renderer::depthOfFieldSupported() const { return softParticlesSupported(); }

void Renderer::setTaa(bool enabled, f32 feedback) {
    if (!m) return;
    for (Impl::ViewHistory& h : m->histories) {
        if (m->taa && !enabled) h.valid = false;
        if (!m->taa && enabled) h.frame = 0; // the same jitter sequence every time it is switched on
    }
    m->taa = enabled;
    m->taaFeedback = std::clamp(feedback, 0.0f, 0.98f);
}

bool Renderer::taaSupported() const { return softParticlesSupported(); }

void Renderer::setAmbientOcclusion(bool enabled, f32 radius, f32 strength, u32 samples, bool gtao) {
    if (!m) return;
    m->ssaoGtaoOn = gtao;
    m->ssao = enabled;
    m->ssaoRadius = std::clamp(radius, 0.05f, 10.0f);
    m->ssaoStrength = std::clamp(strength, 0.0f, 4.0f);
    m->ssaoSamples = std::clamp(samples, 4u, 16u);
}

bool Renderer::ambientOcclusionSupported() const { return softParticlesSupported(); }

// Four fullscreen draws: occlusion at half resolution into target 0, a blur along x into 1, along y back into 0, then a multiply into the scene.
// The depth is read-only from beginDepthRead until endDepthRead, so the half resolution passes (other targets) can sample it
void Renderer::drawAmbientOcclusion() {
    if (!m || !m->inFrame || !m->ssao || m->ssaoStrength <= 0.0f || !m->depthTarget || m->depthTarget.id != m->mainChain.scene.id) return;
    m->ensureScene();
    Impl::PostChain& chain = m->mainChain;
    const u32 w = std::max(1u, chain.width >> 1), h = std::max(1u, chain.height >> 1);
    if (!m->ssaoTarget[0]) { // created inside the frame like the bloom chain
        for (mkrhi::RenderTarget& t : m->ssaoTarget) t = m->device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        m->ssaoSize[0] = w, m->ssaoSize[1] = h;
    }
    if (!m->ssaoTarget[0] || !m->ssaoTarget[1]) return;
    mkrhi::CommandList& cmd = m->device.cmd();
    SsaoPush push;
    push.ring = m->device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(m->frameOffset);
    push.depthTexture = m->device.depthTextureIndex(m->depthTarget);
    for (u32 i = 0; i < 4; ++i) push.viewport[i] = m->depthViewport[i];
    push.params[0] = m->ssaoRadius, push.params[1] = m->ssaoStrength, push.params[2] = 0.1f, push.params[3] = static_cast<f32>(m->ssaoSamples);
    push.aoSize[0] = static_cast<f32>(m->ssaoSize[0]), push.aoSize[1] = static_cast<f32>(m->ssaoSize[1]);
    const u32 texture[2] = {m->device.textureIndex(m->device.renderTargetTexture(m->ssaoTarget[0])),
                            m->device.textureIndex(m->device.renderTargetTexture(m->ssaoTarget[1]))};

    cmd.beginDepthRead(m->depthTarget);
    const auto pass = [&](u32 target, mkrhi::Pipeline pipeline, u32 source, f32 dirX, f32 dirY) {
        cmd.beginTarget(m->ssaoTarget[target], nullptr, 0.0f);
        cmd.setViewport(0.0f, 0.0f, push.aoSize[0], push.aoSize[1]);
        cmd.setPipeline(pipeline);
        push.source = source;
        push.blurDir[0] = dirX, push.blurDir[1] = dirY;
        if (source) cmd.useTextures({source});
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(3, 1);
        cmd.endTarget(m->ssaoTarget[target]);
    };
    pass(0, m->ssaoGtaoOn && m->ssaoGtao ? m->ssaoGtao : m->ssaoAo, 0, 0.0f, 0.0f);
    pass(1, m->ssaoBlur, texture[0], 1.0f, 0.0f);
    pass(0, m->ssaoBlur, texture[1], 0.0f, 1.0f);
    cmd.endDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->ssaoComposite);
    push.source = texture[0];
    cmd.useTextures({texture[0]});
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 4;
}

void Renderer::drawDistortions(const Distortion* distortions, u32 count) {
    if (!m || !m->inFrame || m->sceneResolved || !distortions) return; // the main view only: offscreen views draw after resolveScene
    for (u32 i = 0; i < count && m->distortions.size() < kMaxDistortionsPerFrame; ++i) m->distortions.push_back(distortions[i]);
}

void Renderer::setLightShafts(bool enabled, f32 intensity, f32 length) {
    if (!m) return;
    m->shafts = enabled;
    m->shaftIntensity = std::clamp(intensity, 0.0f, 4.0f);
    m->shaftLength = std::clamp(length, 0.1f, 1.0f);
}

bool Renderer::lightShaftsSupported() const { return softParticlesSupported(); }

// The sun's screen position comes from the view-projection of the direction alone (a point at infinity), so it works with the sun far off screen. A sun behind
// the camera (direction · forward <= 0) or far outside the screen gives no shafts
void Renderer::drawLightShafts() {
    if (!m || !m->inFrame || !m->shafts || m->shaftIntensity <= 0.0f || !m->depthTarget || m->depthTarget.id != m->mainChain.scene.id) return;
    const f32 (*vp)[4] = m->sceneParams.viewProj.m;
    const Vec3 d = normalize(m->sceneParams.sunDirection);
    const f32 cw = d.x * vp[0][3] + d.y * vp[1][3] + d.z * vp[2][3];
    const f32 cx = d.x * vp[0][0] + d.y * vp[1][0] + d.z * vp[2][0];
    const f32 cy = d.x * vp[0][1] + d.y * vp[1][1] + d.z * vp[2][1];
    const f32 forward = cw / std::max(1e-6f, std::sqrt(vp[0][3] * vp[0][3] + vp[1][3] * vp[1][3] + vp[2][3] * vp[2][3]));
    if (cw <= 1e-4f || forward <= 0.05f) return;
    const f32 sunX = cx / cw * 0.5f + 0.5f, sunY = 0.5f - cy / cw * 0.5f;
    const f32 outside = std::max({-sunX, sunX - 1.0f, -sunY, sunY - 1.0f, 0.0f}); // how far outside the screen, in screen sizes
    const f32 fade = std::clamp(1.0f - outside / 0.75f, 0.0f, 1.0f) * std::clamp(forward / 0.3f, 0.0f, 1.0f);
    if (fade <= 0.0f) return;
    m->ensureScene();
    Impl::PostChain& chain = m->mainChain;
    const u32 w = std::max(1u, chain.width >> 2), h = std::max(1u, chain.height >> 2);
    if (!m->shaftTarget) { // created inside the frame like the bloom chain
        m->shaftTarget = m->device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
        m->shaftSize[0] = w, m->shaftSize[1] = h;
    }
    if (!m->shaftTarget) return;
    mkrhi::CommandList& cmd = m->device.cmd();
    ShaftPush push;
    push.ring = m->device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(m->frameOffset);
    push.depthTexture = m->device.depthTextureIndex(m->depthTarget);
    for (u32 i = 0; i < 4; ++i) push.viewport[i] = m->depthViewport[i];
    push.params[0] = sunX, push.params[1] = sunY, push.params[2] = m->shaftIntensity, push.params[3] = m->shaftLength;
    push.targetSize[0] = static_cast<f32>(m->shaftSize[0]), push.targetSize[1] = static_cast<f32>(m->shaftSize[1]);
    push.fade[0] = fade;

    cmd.beginDepthRead(m->depthTarget);
    cmd.beginTarget(m->shaftTarget, nullptr, 0.0f);
    cmd.setViewport(0.0f, 0.0f, push.targetSize[0], push.targetSize[1]);
    cmd.setPipeline(m->shaftMarch);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endTarget(m->shaftTarget);
    // The composite reads the depth too (depth-aware upsampling): endDepthRead rebinds the scene, a second beginDepthRead makes the depth readable again
    cmd.endDepthRead(m->depthTarget);
    cmd.beginDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->shaftComposite);
    push.source = m->device.textureIndex(m->device.renderTargetTexture(m->shaftTarget));
    cmd.useTextures({push.source});
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 2;
}

void Renderer::setVolumetricFog(bool enabled, f32 density, f32 anisotropy, f32 maxDistance, f32 heightFalloff, f32 ambient, f32 intensity, f32 baseHeight) {
    if (!m) return;
    m->volFog = enabled;
    m->volFogParams[0] = std::clamp(density, 0.0f, 2.0f);
    m->volFogParams[1] = std::clamp(anisotropy, -0.95f, 0.95f);
    m->volFogParams[2] = std::clamp(maxDistance, 4.0f, 2000.0f);
    m->volFogParams[3] = std::clamp(heightFalloff, 0.0f, 4.0f);
    m->volFogParams[4] = std::clamp(ambient, 0.0f, 4.0f);
    m->volFogParams[5] = baseHeight;
    m->volFogParams[6] = std::clamp(intensity, 0.0f, 4.0f);
}

bool Renderer::volumetricFogSupported() const { return softParticlesSupported() && m && m->fogCs && m->fogApply; }

// The composite of the volume the compute march wrote before the scene pass: scene * transmittance + scatter at each pixel's depth
void Renderer::drawVolumetricFog() {
    if (!m || !m->inFrame || !m->volFogDispatched || !m->volFogAtlas || !m->depthTarget || m->depthTarget.id != m->mainChain.scene.id) return;
    m->ensureScene();
    mkrhi::CommandList& cmd = m->device.cmd();
    FogPush push;
    push.ring = m->device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(m->frameOffset);
    push.atlas = m->device.textureIndex(m->volFogAtlas);
    push.depthTexture = m->device.depthTextureIndex(m->depthTarget);
    for (u32 i = 0; i < 4; ++i) push.viewport[i] = m->depthViewport[i];
    for (u32 i = 0; i < 4; ++i) push.params[i] = m->volFogParams[i];
    for (u32 i = 0; i < 4; ++i) push.params2[i] = m->volFogParams[4 + i];
    cmd.beginDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->fogApply);
    cmd.useTextures({push.atlas});
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 1;
}

void Renderer::setEdgeOutline(bool enabled, f32 widthPx, f32 threshold, Vec3 color, f32 opacity) {
    if (!m) return;
    m->edge = enabled;
    m->edgeWidth = std::clamp(widthPx, 1.0f, 4.0f);
    m->edgeThreshold = std::clamp(threshold, 0.05f, 4.0f);
    m->edgeColor = color;
    m->edgeOpacity = std::clamp(opacity, 0.0f, 1.0f);
}

bool Renderer::edgeOutlineSupported() const { return softParticlesSupported(); }

void Renderer::setHatching(bool enabled, f32 spacingPx, f32 strength, f32 threshold) {
    if (!m) return;
    m->hatchSpacing = std::clamp(spacingPx, 2.0f, 32.0f);
    m->hatchStrength = enabled ? std::clamp(strength, 0.0f, 1.0f) : 0.0f;
    m->hatchThreshold = std::clamp(threshold, 0.02f, 1.0f);
}

void Renderer::setContactShadows(bool enabled, f32 length, f32 strength, u32 steps, f32 thickness) {
    if (!m) return;
    m->contact = enabled;
    m->contactLength = std::clamp(length, 0.05f, 4.0f);
    m->contactStrength = std::clamp(strength, 0.0f, 1.0f);
    m->contactSteps = std::clamp(steps, 2u, 32u);
    m->contactThickness = std::clamp(thickness, 0.02f, 4.0f);
}

bool Renderer::contactShadowsSupported() const { return softParticlesSupported(); }

void Renderer::drawContactShadows() {
    if (!m || !m->inFrame || !m->contact || m->contactStrength <= 0.0f || !m->depthTarget || m->depthTarget.id != m->mainChain.scene.id) return;
    m->ensureScene();
    mkrhi::CommandList& cmd = m->device.cmd();
    ContactPush push;
    push.ring = m->device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(m->frameOffset);
    push.depthTexture = m->device.depthTextureIndex(m->depthTarget);
    push.steps = m->contactSteps;
    for (u32 i = 0; i < 4; ++i) push.viewport[i] = m->depthViewport[i];
    push.params[0] = m->contactLength, push.params[1] = m->contactStrength, push.params[2] = m->contactThickness;
    // Half resolution: march into the AO's targets (the AO has already been composited by now, so they are free), blur depth-aware, multiply into the scene
    Impl::PostChain& chain = m->mainChain;
    const u32 w = std::max(1u, chain.width >> 1), h = std::max(1u, chain.height >> 1);
    if (m->contactHalf && m->ssaoBlur && m->ssaoComposite) {
        if (!m->ssaoTarget[0] || m->ssaoSize[0] != w || m->ssaoSize[1] != h) {
            for (mkrhi::RenderTarget& t : m->ssaoTarget) {
                if (t) m->device.destroyRenderTarget(t);
                t = m->device.createRenderTarget(w, h, mkrhi::TargetKind::Hdr);
            }
            m->ssaoSize[0] = w, m->ssaoSize[1] = h;
        }
        if (m->ssaoTarget[0] && m->ssaoTarget[1]) {
            SsaoPush blur;
            blur.ring = push.ring;
            blur.frameOffset = push.frameOffset;
            blur.depthTexture = push.depthTexture;
            for (u32 i = 0; i < 4; ++i) blur.viewport[i] = push.viewport[i];
            blur.aoSize[0] = static_cast<f32>(w), blur.aoSize[1] = static_cast<f32>(h);
            const u32 texture[2] = {m->device.textureIndex(m->device.renderTargetTexture(m->ssaoTarget[0])),
                                    m->device.textureIndex(m->device.renderTargetTexture(m->ssaoTarget[1]))};
            cmd.beginDepthRead(m->depthTarget);
            cmd.beginTarget(m->ssaoTarget[0], nullptr, 0.0f);
            cmd.setViewport(0.0f, 0.0f, blur.aoSize[0], blur.aoSize[1]);
            cmd.setPipeline(m->contactHalf);
            cmd.pushConstants(&push, sizeof(push));
            cmd.draw(3, 1);
            cmd.endTarget(m->ssaoTarget[0]);
            const auto pass = [&](u32 target, u32 source, f32 dirX, f32 dirY) {
                cmd.beginTarget(m->ssaoTarget[target], nullptr, 0.0f);
                cmd.setViewport(0.0f, 0.0f, blur.aoSize[0], blur.aoSize[1]);
                cmd.setPipeline(m->ssaoBlur);
                blur.source = source;
                blur.blurDir[0] = dirX, blur.blurDir[1] = dirY;
                cmd.useTextures({source});
                cmd.pushConstants(&blur, sizeof(blur));
                cmd.draw(3, 1);
                cmd.endTarget(m->ssaoTarget[target]);
            };
            pass(1, texture[0], 1.0f, 0.0f);
            pass(0, texture[1], 0.0f, 1.0f);
            cmd.endDepthRead(m->depthTarget);
            cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
            cmd.setPipeline(m->ssaoComposite);
            blur.source = texture[0];
            cmd.useTextures({texture[0]});
            cmd.pushConstants(&blur, sizeof(blur));
            cmd.draw(3, 1);
            cmd.setPipeline(m->scenePipeline());
            m->stats.drawCalls += 4;
            return;
        }
    }
    cmd.beginDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->contactPipe);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 1;
}

void Renderer::drawEdgeOutline() {
    if (!m || !m->inFrame || !m->edge || m->edgeOpacity <= 0.0f || !m->depthTarget || m->depthTarget.id != m->mainChain.scene.id) return;
    m->ensureScene();
    mkrhi::CommandList& cmd = m->device.cmd();
    OutlinePush push;
    push.ring = m->device.uploadBufferIndex();
    push.frameOffset = static_cast<u32>(m->frameOffset);
    push.depthTexture = m->device.depthTextureIndex(m->depthTarget);
    for (u32 i = 0; i < 4; ++i) push.viewport[i] = m->depthViewport[i];
    push.color[0] = m->edgeColor.x, push.color[1] = m->edgeColor.y, push.color[2] = m->edgeColor.z, push.color[3] = m->edgeOpacity;
    push.params[0] = m->edgeWidth * static_cast<f32>(m->mainChain.boost), push.params[1] = m->edgeThreshold;
    cmd.beginDepthRead(m->depthTarget);
    cmd.setViewport(m->depthViewport[0], m->depthViewport[1], m->depthViewport[2], m->depthViewport[3]);
    cmd.setPipeline(m->edgePipe);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3, 1);
    cmd.endDepthRead(m->depthTarget);
    cmd.setPipeline(m->scenePipeline());
    m->stats.drawCalls += 1;
}

bool Renderer::softParticlesSupported() const { return m && m->device.depthTextureIndex(m->mainChain.scene) != 0; }

void Renderer::drawSprites(const Sprite* sprites, u32 count) {
    if (!m || !m->inFrame || !sprites || count == 0) return;
    m->ensureScene();
    count = std::min(count, kMaxSpritesPerFrame);
    const u64 bytes = static_cast<u64>(count) * sizeof(Sprite);
    u64 offset = 0;
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, sprites, bytes);
    mkrhi::CommandList& cmd = m->device.cmd();
    if (m->openPass == static_cast<i32>(GpuPass::Opaque)) m->beginPass(GpuPass::Vfx);
    cmd.setPipeline(m->sprites);
    ForwardPush push{m->device.uploadBufferIndex(), static_cast<u32>(m->frameOffset), static_cast<u32>(offset), 0, 0};
    if (m->device.readsEveryTexture()) {
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(6, count);
        m->stats.drawCalls += 1;
    } else {
        // WebGPU reads only pooled textures (square, power of two) and the two 2D textures useTextures names: sprite pictures are
        // mostly neither, so draw runs of sprites (in their back-to-front order) that read at most two textures, naming them
        for (u32 start = 0; start < count;) {
            u32 textures[2] = {kNoTexture, kNoTexture}, used = 0, end = start;
            for (; end < count; ++end) {
                const u32 t = sprites[end].texture;
                if (t == textures[0] || t == textures[1]) continue;
                if (used == 2) break;
                textures[used++] = t;
            }
            cmd.useTextures(textures, used);
            push.instanceOffset = static_cast<u32>(offset + static_cast<u64>(start) * sizeof(Sprite));
            cmd.pushConstants(&push, sizeof(push));
            cmd.draw(6, end - start);
            m->stats.drawCalls += 1;
            start = end;
        }
        cmd.useTextures(m->sceneTextures.data(), static_cast<u32>(m->sceneTextures.size())); // the scene's again for later 3D
    }
    cmd.setPipeline(m->scenePipeline());
}

void Renderer::beginOverlay() {
    if (!m || !m->inFrame) return;
    m->ensureScene();
    m->resolveScene();
    updateProbeGi(); // after the main view is resolved: small offscreen renders and a compute pass
    m->overlayBegun = true;
    m->device.cmd().beginOverlay();
    m->beginPass(GpuPass::Ui); // UI + debug UI
}

u32 Renderer::uiAtlasPages() const {
#if defined(MKRHI_BACKEND_WEBGPU)
    return 1; // a draw there binds two of the textures that aren't pooled
#else
    return kUiMaxAtlasPages;
#endif
}

void Renderer::updateUiAtlas(UiAtlas atlas, u32 x, u32 y, u32 w, u32 h, const u8* pixels) {
    const u32 page = x / kUiAtlasSize;
    x %= kUiAtlasSize;
    if (!m || w == 0 || h == 0 || page >= uiAtlasPages() || x + w > kUiAtlasSize || y + h > kUiAtlasSize) return;
    const u32 bpp = atlas == UiAtlas::Glyphs ? 1u : 4u;
    mkrhi::Texture& texture = m->uiAtlas[static_cast<u32>(atlas)][page];
    if (!texture) texture = m->device.createTexture(kUiAtlasSize, kUiAtlasSize, bpp == 1 ? mkrhi::Format::R8Unorm : mkrhi::Format::Rgba8Unorm);
    // Large regions are split into row batches (so they fit in the frame upload ring)
    const u32 rowsPerPiece = std::max(1u, static_cast<u32>((1u << 20) / (w * bpp)));
    for (u32 row = 0; row < h; row += rowsPerPiece) {
        Impl::TextureUpload u;
        u.texture = texture;
        u.bpp = bpp;
        u.x = x;
        u.y = y + row;
        u.w = w;
        u.h = std::min(rowsPerPiece, h - row);
        u.pixels.assign(pixels + static_cast<size_t>(row) * w * bpp, pixels + static_cast<size_t>(row + u.h) * w * bpp);
        m->uploads.push_back(std::move(u));
    }
}

void Renderer::Impl::blurUi(mkrhi::RenderTarget source, const f32 box[4], f32 radius, UiPush& push) {
    mkrhi::CommandList& cmd = device.cmd();
    // As wide as mkui's own (three box blurs of a third of the radius to each side)
    const f32 third = std::max(radius, 0.0f) / 3.0f, wide = third * (third + 1.0f);
    u32 halves = 0;
    while (halves + 1 < kUiHalves && std::sqrt(wide) / static_cast<f32>(1u << halves) > 4.0f) ++halves;
    const u32 unit = 1u << halves;
    // Halving and stretching blur too: that much less is left to do
    const f32 sigma = std::sqrt(std::max(wide / static_cast<f32>(unit * unit) - (halves ? 0.25f : 0.0f), 0.01f));
    // The part that is needed, in whole pixels of the smallest size
    const f32 reach = sigma * 3.0f * static_cast<f32>(unit) + static_cast<f32>(unit * 2);
    const u32 last[2] = {uiShrunkSize(halves, false), uiShrunkSize(halves, true)};
    u32 from[2], to[2];
    for (u32 i = 0; i < 2; ++i) {
        from[i] = static_cast<u32>(std::clamp((box[i] - reach) / static_cast<f32>(unit), 0.0f, static_cast<f32>(last[i] - 1)));
        to[i] = std::clamp(static_cast<u32>(std::max(std::ceil((box[2 + i] + reach) / static_cast<f32>(unit)), 0.0f)), from[i] + 1, last[i]);
    }
    const auto pass = [&](mkrhi::RenderTarget target, u32 level, mkrhi::Pipeline pipeline, u32 sourceLevel, f32 stepX, f32 stepY) {
        UiBlurPush p;
        const f32 w = static_cast<f32>(uiShrunkSize(sourceLevel, false)), h = static_cast<f32>(uiShrunkSize(sourceLevel, true));
        const f32 times = static_cast<f32>(1u << (level - sourceLevel)), own = static_cast<f32>(1u << (halves - sourceLevel));
        p.scale[0] = times / w, p.scale[1] = times / h;
        // Centers of the texels at the edges: the sampler never mixes in one from outside
        p.area[0] = (static_cast<f32>(from[0]) * own + 0.5f) / w, p.area[1] = (static_cast<f32>(from[1]) * own + 0.5f) / h;
        p.area[2] = (std::min(static_cast<f32>(to[0]) * own, w) - 0.5f) / w, p.area[3] = (std::min(static_cast<f32>(to[1]) * own, h) - 0.5f) / h;
        for (u32 i = 0; i < 2; ++i) p.area[i] -= 1e-6f, p.area[2 + i] += 1e-6f;
        p.step[0] = stepX / w, p.step[1] = stepY / h;
        p.source = device.textureIndex(device.renderTargetTexture(source));
        p.sigma = sigma;
        const u32 size = 1u << (halves - level);
        const f32 x = static_cast<f32>(from[0] * size), y = static_cast<f32>(from[1] * size);
        cmd.beginTarget(target, nullptr, 0.0f);
        cmd.setViewport(x, y, static_cast<f32>(std::min(to[0] * size, uiShrunkSize(level, false)) - from[0] * size), static_cast<f32>(std::min(to[1] * size, uiShrunkSize(level, true)) - from[1] * size));
        cmd.setPipeline(pipeline);
        cmd.useTextures({p.source});
        cmd.pushConstants(&p, sizeof(p));
        cmd.draw(3, 1);
        cmd.endTarget(target);
        stats.drawCalls += 1;
        source = target;
    };
    for (u32 level = 1; level <= halves; ++level) pass(uiTarget(uiShrunk[level][0], level), level, uiHalf, level - 1, 0.0f, 0.0f);
    pass(uiTarget(uiShrunk[halves][1], halves), halves, uiBlur, halves, 1.0f, 0.0f);
    pass(uiTarget(uiShrunk[halves][0], halves), halves, uiBlur, halves, 0.0f, 1.0f);
    push.layer = device.textureIndex(device.renderTargetTexture(source));
    push.layerScale[0] = 1.0f / static_cast<f32>(unit * last[0]), push.layerScale[1] = 1.0f / static_cast<f32>(unit * last[1]);
}

void Renderer::drawUi(const UiQuad* quads, u32 count) {
    if (!m || !m->inFrame) return;
    m->ensureScene();
    m->resolveScene();
    m->flushUploads(); // copies unbind the draw target: the overlay is rebound below
    if (count == 0) return;
    const u64 bytes = static_cast<u64>(count) * sizeof(UiQuad);
    u64 offset = 0;
    u8* cpu = m->device.allocUpload(bytes, kRingAlignment, &offset);
    if (!cpu) {
        m->warnOverflow(bytes);
        return;
    }
    std::memcpy(cpu, quads, bytes);
    mkrhi::CommandList& cmd = m->device.cmd();
    const f32 screenW = static_cast<f32>(width()), screenH = static_cast<f32>(height());
    u32 depth = 0; // layers open
    const auto bind = [&] {
        if (depth) cmd.beginTarget(m->uiLayers[depth - 1], nullptr, 0.0f);
        else cmd.beginOverlay();
        cmd.setViewport(0.0f, 0.0f, screenW, screenH);
    };
    bind();
    UiPush push;
    push.screenSize[0] = screenW;
    push.screenSize[1] = screenH;
    const u32 ring = m->device.uploadBufferIndex();
    // HDR output: the UI's own white. As a factor on sRGB values it is exact for white and close for the rest
    const f32 uiWhite = m->hdrFrame() && m->hdr.uiWhite > 0.0f ? srgbEncode(m->hdr.uiWhite / m->hdr.paperWhite) : 1.0f;
    const u32 bright = std::fabs(uiWhite - 1.0f) > 1e-3f ? static_cast<u32>(toHalf(std::clamp(uiWhite, 0.1f, 8.0f))) << 16 : 0u;
    push.ring = ring;
    push.quadOffset = static_cast<u32>(offset);
    for (u32 page = 0; page < kUiMaxAtlasPages; ++page) {
        push.glyphAtlas[page] = m->device.textureIndex(m->uiAtlas[0][m->uiAtlas[0][page] ? page : 0]);
        push.imageAtlas[page] = m->device.textureIndex(m->uiAtlas[1][m->uiAtlas[1][page] ? page : 0]);
    }
    const auto draw = [&](u32 start, u32 end, bool blurred) {
        const u32 blend = quads[start].flags & kUiBlendMask;
        cmd.setPipeline(blend & kUiInvert ? m->uiInvert : blend == kUiAdd ? m->uiAdd : blend == kUiMultiply ? m->uiMultiply : blend == kUiScreen ? m->uiScreen : m->ui);
        cmd.useTextures({blurred ? push.layer & 0x7FFFFFFFu : push.glyphAtlas[0], push.imageAtlas[0]});
        push.ring = ring | (blend == 0 || blend == kUiAdd ? bright : 0u); // the other blends say how much of what is behind stays
        push.firstQuad = start;
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(6, end - start);
        m->stats.drawCalls += 1;
    };
    const auto blurs = [&](u32 i) { return (quads[i].flags & kUiKinds) == kUiBackdrop || (quads[i].flags & kUiKinds) == kUiLayer; };
    // Runs of quads with the same blend. The whole list stays bound: masks are named by their place in it
    for (u32 start = 0; start < count;) {
        const UiQuad& q = quads[start];
        if (!blurs(start)) {
            u32 end = start + 1;
            while (end < count && !blurs(end) && (quads[end].flags & kUiBlendMask) == (q.flags & kUiBlendMask)) ++end;
            draw(start, end, false);
            start = end;
            continue;
        }
        const u32 at = start++;
        const bool layer = (q.flags & kUiKinds) == kUiLayer;
        if (layer && !(q.flags & kUiLayerEnd)) {
            if (depth == kUiMaxLayers) continue; // mkui never opens more
            if (depth) cmd.endTarget(m->uiLayers[depth - 1]);
            const f32 empty[4] = {};
            cmd.beginTarget(m->uiTarget(m->uiLayers[depth++]), empty, 0.0f);
            cmd.setViewport(0.0f, 0.0f, screenW, screenH);
            continue;
        }
        if (layer && !depth) continue;
        const f32 box[4] = {std::max({q.rect[0], q.clip[0], 0.0f}), std::max({q.rect[1], q.clip[1], 0.0f}), std::min({q.rect[0] + q.rect[2], q.clip[2], screenW}),
                            std::min({q.rect[1] + q.rect[3], q.clip[3], screenH})};
        const bool seen = box[0] < box[2] && box[1] < box[3];
        if (!layer && !seen) continue;
        mkrhi::RenderTarget source = depth ? m->uiLayers[depth - 1] : m->uiTarget(m->uiBehind);
        const bool opaque = depth == 0;
        bool there = seen;
        if (depth) cmd.endTarget(source);
        else { // the part the blur reads
            const f32 reach = q.softness * 1.5f + 64.0f;
            const u32 x = static_cast<u32>(std::max(box[0] - reach, 0.0f)), y = static_cast<u32>(std::max(box[1] - reach, 0.0f));
            const u32 right = static_cast<u32>(std::min(std::ceil(box[2] + reach), screenW)), bottom = static_cast<u32>(std::min(std::ceil(box[3] + reach), screenH));
            there = cmd.copyOverlay(source, x, y, right - x, bottom - y);
        }
        if (layer) --depth;
        if (there) m->blurUi(source, box, q.softness, push);
        bind();
        if (!there) continue;
        if (opaque) push.layer |= 0x80000000u;
        draw(at, at + 1, true);
        push.layerScale[0] = push.layerScale[1] = 0.0f;
    }
    if (depth) { // an end is missing
        cmd.endTarget(m->uiLayers[depth - 1]);
        depth = 0;
        bind();
    }
}

void Renderer::waitIdle() {
    if (m) m->device.waitIdle();
}

mkrhi::Device& Renderer::device() { return m->device; }

u32 Renderer::width() const { return m ? m->device.width() : 0; }
u32 Renderer::height() const { return m ? m->device.height() : 0; }

void Renderer::endFrame() {
    if (!m || !m->inFrame) return;
    m->ensureScene(); // clears even frames where nothing was drawn
    m->resolveScene();
    if (!m->overlayBegun) updateProbeGi(); // a frame without an overlay (no UI drawn)
    m->endPass();
    m->encodeDisplay();
    if (m->captureOut) {
        mkrhi::Capture capture;
        capture.source = m->captureSource;
        m->device.endFrame(m->vsync, &capture);
        m->captureOut->width = capture.width;
        m->captureOut->height = capture.height;
        m->captureOut->rgba = std::move(capture.rgba);
        m->captureOut = nullptr;
    } else if (m->photoFrame) {
        mkrhi::Capture capture;
        capture.source = m->photoTarget;
        m->device.endFrame(m->vsync, &capture);
        // The game's part of the window (all of it, unless the view is letterboxed)
        const f32 scale = m->sceneScale;
        const u32 x = std::min(static_cast<u32>(m->sceneViewport[0] * scale), capture.width), y = std::min(static_cast<u32>(m->sceneViewport[1] * scale), capture.height);
        Image image;
        image.width = std::min(static_cast<u32>(m->sceneViewport[2] * scale), capture.width - x);
        image.height = std::min(static_cast<u32>(m->sceneViewport[3] * scale), capture.height - y);
        if (image.width == capture.width && image.height == capture.height) {
            image.rgba = std::move(capture.rgba);
        } else if (!capture.rgba.empty()) {
            image.rgba.resize(static_cast<size_t>(image.width) * image.height * 4);
            for (u32 row = 0; row < image.height; ++row)
                std::memcpy(&image.rgba[static_cast<size_t>(row) * image.width * 4], &capture.rgba[(static_cast<size_t>(y + row) * capture.width + x) * 4],
                            static_cast<size_t>(image.width) * 4);
        }
        const CaptureFn fn = m->photoFn;
        m->photoFn = nullptr;
        m->photoFrame = false;
        fn(image, m->photoUser);
    } else if (!m->captureFn || (m->displayMode != mkrhi::DisplayMode::Sdr && !m->captureNow)) { // asked for in the middle of a HDR frame: the next one
        if (!m->pixelRequest.pending) {
            m->device.endFrame(m->vsync);
        } else { // the HDR scene color and the final pixel (waits for the GPU, so only while the user picks)
            const Impl::PixelRequest request = m->pixelRequest;
            m->pixelRequest.pending = false;
            const bool offscreen = request.target && request.target.id < m->offscreen.size() && m->offscreen[request.target.id].output.id == request.target.id;
            if (request.target && !offscreen) {
                m->device.endFrame(m->vsync);
            } else {
                const Impl::PostChain& chain = offscreen ? m->offscreen[request.target.id].chain : m->mainChain;
                const f32 scale = chain.sampleScale;
                mkrhi::PixelRead reads[2];
                reads[0].source = chain.scene;
                reads[0].x = std::min(static_cast<u32>(static_cast<f32>(request.x) * scale), chain.width ? chain.width - 1 : 0);
                reads[0].y = std::min(static_cast<u32>(static_cast<f32>(request.y) * scale), chain.height ? chain.height - 1 : 0);
                reads[1].source = request.target; // none = the back buffer
                reads[1].x = request.x;
                reads[1].y = request.y;
                m->device.endFrame(m->vsync, nullptr, reads, 2);
                PixelInspect& out = m->pixel;
                out = {};
                out.x = request.x;
                out.y = request.y;
                if (reads[0].valid && reads[1].valid) {
                    const u32 packed = reads[0].texel[0] | reads[0].texel[1] << 8 | reads[0].texel[2] << 16 | static_cast<u32>(reads[0].texel[3]) << 24;
                    unpackR11G11B10F(packed, out.linear);
                    out.exposure = chain.exposureScale;
                    std::memcpy(out.srgb, reads[1].texel, 3);
                    out.valid = true;
                }
            }
        }
    } else {
        mkrhi::Capture capture;
        capture.source = m->captureCopy;
        m->device.endFrame(m->vsync, &capture);
        Image image;
        image.width = capture.width;
        image.height = capture.height;
        image.rgba = std::move(capture.rgba);
        const CaptureFn fn = m->captureFn;
        m->captureFn = nullptr;
        fn(image, m->captureUser);
    }
    m->inFrame = false;
    m->restoreQuality();
}

// ---------------------------------------------------------------- HDR output

const mkrhi::DisplayInfo& Renderer::Impl::displayInfo() {
    const auto now = std::chrono::steady_clock::now();
    if (displayAsked == std::chrono::steady_clock::time_point{} || now - displayAsked > std::chrono::seconds(1)) {
        display = device.displayInfo();
        displayAsked = now;
    }
    return display;
}

// Before a frame: the display mode follows the setting, the system's HDR switch and the display the window is on
void Renderer::Impl::syncDisplay() {
    using mkrhi::DisplayMode;
    if (hdr.on || device.displayMode() != DisplayMode::Sdr) {
        DisplayMode want = DisplayMode::Sdr;
        if (hdr.on && hdr.simulate) want = DisplayMode::Hdr10;
        else if (hdr.on) want = displayInfo().hdr10 ? DisplayMode::Hdr10 : display.scRgb ? DisplayMode::ScRgb : DisplayMode::Sdr;
        if ((want != device.displayMode() || hdrChanged) && !device.setDisplayMode(want, hdr.simulate)) device.setDisplayMode(DisplayMode::Sdr);
        hdrChanged = false;
    }
    if (device.displayMode() == displayMode) return;
    displayMode = device.displayMode();
    for (mkrhi::RenderTarget& t : uiLayers) device.destroyRenderTarget(t), t = {}; // the canvas's format: made again when needed
    device.destroyRenderTarget(uiBehind), uiBehind = {};
    for (auto& level : uiShrunk)
        for (mkrhi::RenderTarget& t : level) device.destroyRenderTarget(t), t = {};
    if (displayMode == DisplayMode::Sdr) {
        MKRHI_INFO("HDR output off");
        return;
    }
    MKRHI_INFO("HDR output on: %s, display peak %.0f nits%s", displayMode == DisplayMode::Hdr10 ? "HDR10" : "scRGB", static_cast<f64>(hdrPeak()),
               hdr.simulate ? " (simulated)" : "");
    if (encode) device.recreatePipeline(encode, encodeDesc);
    else encode = device.createPipeline(encodeDesc);
    if (!encodeSdr) {
        mkrhi::PipelineDesc desc = encodeDesc;
        desc.target = mkrhi::Target::Overlay;
        encodeSdr = device.createPipeline(desc);
    }
}

// The last pass of a HDR frame: canvas -> display, and the 8-bit picture somebody asked for
void Renderer::Impl::encodeDisplay() {
    if (displayMode == mkrhi::DisplayMode::Sdr) return;
    mkrhi::CommandList& cmd = device.cmd();
    DisplayPush push{};
    push.source = device.textureIndex(device.canvasTexture());
    push.texel[0] = 1.0f / static_cast<f32>(device.width()), push.texel[1] = 1.0f / static_cast<f32>(device.height());
    push.mode = displayMode == mkrhi::DisplayMode::Hdr10 ? 1u : 2u;
    push.paperWhite = hdr.paperWhite;
    push.peak = std::max(hdrPeak(), hdr.paperWhite);
    push.seed = std::fmod(static_cast<f32>(frameSerial % 4096) * 0.37f, 64.0f);
    const auto pass = [&](mkrhi::Pipeline pipeline) {
        cmd.setViewport(0.0f, 0.0f, static_cast<f32>(device.width()), static_cast<f32>(device.height()));
        cmd.setPipeline(pipeline);
        cmd.useTextures({push.source});
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(3, 1);
        stats.drawCalls += 1;
    };
    cmd.beginPresent();
    pass(encode);
    if (!captureCopy) return;
    push.mode = 0;
    cmd.beginTarget(captureCopy, nullptr, 0.0f);
    pass(encodeSdr);
    cmd.endTarget(captureCopy);
}

void Renderer::setHdrOutput(const HdrOutput& output) {
    if (!m) return;
    HdrOutput o = output;
    o.paperWhite = std::clamp(o.paperWhite, 80.0f, 1000.0f);
    o.uiWhite = o.uiWhite > 0.0f ? std::clamp(o.uiWhite, 40.0f, 1000.0f) : 0.0f;
    o.peak = o.peak > 0.0f ? std::clamp(o.peak, o.paperWhite, 10000.0f) : 0.0f;
    m->hdrChanged |= o.on != m->hdr.on || o.simulate != m->hdr.simulate;
    m->hdr = o;
}
const HdrOutput& Renderer::hdrOutput() const {
    static const HdrOutput none;
    return m ? m->hdr : none;
}
bool Renderer::hdrAvailable() const {
    if (!m) return false;
    const mkrhi::DisplayInfo& info = m->displayInfo();
    return info.hdr10 || info.scRgb;
}
bool Renderer::hdrActive() const { return m && m->displayMode != mkrhi::DisplayMode::Sdr; }
f32 Renderer::displayPeak() const { return m ? m->displayInfo().maxNits : 0.0f; }

void Renderer::setVsync(bool enabled) {
    if (m) m->vsync = enabled;
}
bool Renderer::vsync() const { return m && m->vsync; }
void Renderer::requestCapture(CaptureFn fn, void* user) {
    if (!m) return;
    m->captureFn = fn;
    m->captureUser = user;
    m->captureCodes = false;
}
void Renderer::requestDisplayCapture(CaptureFn fn, void* user) {
    requestCapture(fn, user);
    if (m) m->captureCodes = true;
}
void Renderer::requestPhoto(u32 scale, CaptureFn fn, void* user) {
    if (!m || !fn) return;
    m->photoScale = std::clamp(scale, 1u, 4u);
    m->photoFn = fn;
    m->photoUser = user;
}
bool Renderer::photoPending() const { return m && m->photoFn; }
void Renderer::parallelFor(u32 count, u32 minChunk, const std::function<void(u32 begin, u32 end)>& body) const {
    if (m && m->parallelFor) m->parallelFor(count, minChunk, body);
    else if (count) body(0, count);
}
void unpackR11G11B10F(u32 packed, f32 out[3]) {
    // 5-bit exponent (bias 15), 6-bit mantissa for red and green, 5-bit for blue. Exponent 0 is denormal, 31 is infinity/NaN
    const auto decode = [](u32 bits, u32 mantissaBits) {
        const u32 exponent = bits >> mantissaBits, mantissa = bits & ((1u << mantissaBits) - 1u);
        const f32 scale = static_cast<f32>(1u << mantissaBits);
        if (exponent == 0) return std::ldexp(static_cast<f32>(mantissa) / scale, -14);
        if (exponent == 31) return mantissa ? 0.0f : 65504.0f; // NaN reads as black; infinity as the largest finite value
        return std::ldexp(1.0f + static_cast<f32>(mantissa) / scale, static_cast<i32>(exponent) - 15);
    };
    out[0] = decode(packed & 0x7FFu, 6);
    out[1] = decode((packed >> 11) & 0x7FFu, 6);
    out[2] = decode((packed >> 22) & 0x3FFu, 5);
}

void Renderer::inspectPixel(u32 x, u32 y, mkrhi::RenderTarget target) {
    if (!m) return;
    m->pixelRequest = {true, target, x, y};
}
const PixelInspect& Renderer::pixelInspect() const {
    static const PixelInspect none;
    return m ? m->pixel : none;
}

void Renderer::captureTarget(mkrhi::RenderTarget target, Image* out) {
    if (!m || !target || !out) return;
    m->captureSource = target;
    m->captureOut = out;
}
const char* Renderer::adapterName() const { return m ? m->device.gpu().adapter.c_str() : ""; }
bool Renderer::isUma() const { return m && m->device.gpu().uma; }
const GpuInfo& Renderer::gpu() const {
    static const GpuInfo empty{};
    return m ? m->device.gpu() : empty;
}
const char* Renderer::initError() const { return m ? m->device.initError().c_str() : ""; }
const RenderStats& Renderer::stats() const {
    static const RenderStats empty{};
    return m ? m->stats : empty;
}
BoundingSphere Renderer::meshBounds(MeshId mesh) const {
    return m && mesh < m->meshes.size() ? m->meshes[mesh].bounds : BoundingSphere{};
}
bool Renderer::meshBlend(MeshId mesh) const { return meshBlendDraws(mesh) != 0; }
bool Renderer::meshSolid(MeshId mesh) const { return m && mesh < m->meshes.size() && (m->meshes[mesh].solid || m->debugView != DebugView::None); }
bool Renderer::meshWater(MeshId mesh) const { return m && mesh < m->meshes.size() && m->meshes[mesh].water; }

u32 Renderer::meshBlendDraws(MeshId mesh) const {
    if (!m || mesh >= m->meshes.size() || m->debugView != DebugView::None) return 0;
    const GpuMesh& gm = m->meshes[mesh];
    u32 draws = 0;
    for (const GpuMesh::Range& r : gm.blends) {
        const u32 features = m->materials[r.material].features;
        draws += (gm.skinned || (features & kMaterialLitBlend)) && (features & kMaterialDoubleSided) ? 2 : 1;
    }
    return draws;
}
bool Renderer::meshAlphaClip(MeshId mesh) const { return m && mesh < m->meshes.size() && m->meshes[mesh].alphaClip; }
Vec3 Renderer::cameraPos() const { return m ? m->cameraPos : Vec3{}; }
Vec3 Renderer::cameraForward() const { return m ? m->cameraForward : Vec3{0.0f, 0.0f, 1.0f}; }
const Mat4& Renderer::viewProj() const {
    static const Mat4 none{};
    return m ? m->viewProj : none;
}

const Frustum& Renderer::frustum() const {
    static const Frustum none; // with no planes everything is visible
    return m ? m->frustum : none;
}
void Renderer::addCulled(u32 count) {
    if (m) m->stats.culled += count;
}
bool Renderer::supportsDebugView(DebugView view) const {
    if (view == DebugView::None) return true;
    if (!m || view >= DebugView::Count) return false;
#if !MKRENDER_DEBUG_VIEWS
    if (view >= DebugView::BaseColor) return false; // built without their shader (MKRENDER_DEBUG_VIEWS off)
#endif
    return m->debugViews; // without them (shipping builds) only None
}
mkrhi::GpuMemory Renderer::gpuMemory() const { return m ? m->device.gpuMemory() : mkrhi::GpuMemory{}; }

const char* gpuPassName(GpuPass pass) {
    switch (pass) {
    case GpuPass::Opaque: return "opaque";
    case GpuPass::Shadow: return "shadow";
    case GpuPass::Post: return "post";
    case GpuPass::Vfx: return "vfx";
    case GpuPass::Ui: return "ui";
    case GpuPass::LightCull: return "lightcull";
    default: return "?";
    }
}

} // namespace mkrender
