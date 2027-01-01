#pragma once

#include "mkrender/Math.h"

#include <vector>

// CPU mesh and material data the renderer uploads (Renderer::createMesh, createMaterial).
// A host can use its own types instead (mkrender/Config.h, MKRENDER_HOST_MESH).
#ifndef MKRENDER_HOST_MESH
namespace mkrender {

// 36 bytes: texture coordinates are two halfs, material is an index into the renderer's material table
struct Vertex {
    Vec3 position;
    Vec3 normal;
    u32 color = 0xFFFFFFFF; // RGBA8 sRGB, multiplied with the instance color and material base color
    u32 uv = 0;             // half u | half v << 16
    u16 material = 0;       // Renderer::createMaterial index (0 = default white)
    u16 reserved = 0;
};

// Four joints of a skinned vertex: indices u8 x4, weights unorm8 x4 (sum 255)
struct SkinWeights {
    u32 joints = 0;
    u32 weights = 0xFFu; // first joint 1
};

// What moves one vertex of a skinned mesh in its bind pose, before the skin: blend shapes and cloth, blended on the CPU by the host
struct VertexOffset {
    Vec3 position;
    Vec3 normal; // added to the vertex's normal, then normalized
};

// One slot of the skin palette (48 bytes read by the vertex shader: three rows, p' = (dot(r0, p1), dot(r1, p1), dot(r2, p1)))
struct BoneMatrix {
    f32 rows[3][4];
};

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;      // with fewer than 65536 vertices, uploaded to the GPU as 16-bit
    std::vector<SkinWeights> skin; // empty for static meshes, one per vertex if present (skinned mesh)
};

// Renderer mesh handle (Renderer::createMesh)
using MeshId = u32;
inline constexpr MeshId kNoMesh = 0xFFFFFFFFu; // not drawn

// Textures are bindless indices (Renderer::createTexture); kNoTexture = none
inline constexpr u32 kNoTexture = 0xFFFFFFFFu;

// Material features: chosen inside the shader by material table bits (one draw call even when features mix in a mesh)
inline constexpr u32 kMaterialOutline = 1u;  // inverted hull pass (the mesh is drawn once more)
inline constexpr u32 kMaterialWind = 2u;     // wind sway, strength in vertex color alpha
inline constexpr u32 kMaterialRim = 4u;      // rim light
inline constexpr u32 kMaterialDissolve = 8u; // disappears by the instance's dissolve progress (instanceDissolve)
inline constexpr u32 kMaterialDoubleSided = 32u; // glTF doubleSided: back faces are drawn (normal flipped), not culled
// See-through by the base color's alpha (factor x picture x vertex color, unless kMaterialWind reads that one); set for glTF alphaMode BLEND. Lit like the solid
// materials. Where the alpha is about 1 the surface is drawn as solid: it hides what is behind it and keeps its outline; from alpha 0.5 it casts a shadow.
// See-through materials of one mesh cover each other in the order of their material indices. On a static mesh, one with an emissive color is the magic look
// instead (PSMagic: unlit glowing bands and sparkles, no solid part, no shadow) unless it has kMaterialLitBlend (Renderer.h)
inline constexpr u32 kMaterialBlend = 16u;
// Layered terrain: the four texture slots are four layers (RGB albedo, A height), blended by vertex color RGBA weights (the splat map),
// slope and height rules and the layers' heights; world-space UVs (terrainTiling meters per repeat), normals from the blended height
inline constexpr u32 kMaterialTerrain = 64u;
// Animated emissive: the emissive color (and emissive map) pulses over view time (glowDepth, glowSpeed, glowFlicker); no vertex or pixel cost beyond one multiply
inline constexpr u32 kMaterialGlow = 256u;
// Subsurface wrap: the sun light wraps past the terminator and the wrapped part takes subsurfaceTint (skin, wax, leaves); one extra term in the pixel shader
inline constexpr u32 kMaterialSubsurface = 512u;
// Water surface (Forward.hlsl waterShade, a horizontal sheet): vertex waves, two scrolling detail normals, Fresnel sky/probe reflection, sun glint, depth-based color and
// shoreline foam. Implies kMaterialBlend (drawn with the translucent meshes, no shadow). Depth color and foam read the scene depth, so a scene with a water material keeps its
// depth (no depth read on WebGPU: the color stays at a fixed mid depth and there is no foam). The style slots carry the water fields (Renderer.cpp toGpu)
inline constexpr u32 kMaterialWater = 1024u;
// Unlit by itself (glTF KHR_materials_unlit): base color and emissive as they are under every lighting model. Not on terrain
inline constexpr u32 kMaterialUnlit = 4096u;
// Toon look of its own (the toon* fields; the shading of VRM's MToon 1.0) under the Pbr and Toon lighting models alike, so a toon character can stand in a physically shaded
// world. No highlight and no reflections but the fields' own (matcap, rim, hair highlight); kMaterialRim, emissive and glow work as elsewhere. Lights other than the sun add the lit color on their own lit side
inline constexpr u32 kMaterialToon = 32768u;
// MaterialData::outlineWidthMode
inline constexpr u32 kOutlineWorld = 0u;  // outlineWidth in meters
inline constexpr u32 kOutlineScreen = 1u; // outlineWidth as a share of the picture's height, the same at every distance

// glTF PBR metallic-roughness range plus the style features. Colors are linear (shaders/Forward.hlsl Material, 64 bytes on the GPU)
struct MaterialData {
    f32 baseColor[4] = {1, 1, 1, 1};
    f32 emissive[3] = {0, 0, 0};
    f32 metallic = 0.0f;
    f32 roughness = 1.0f;
    f32 normalScale = 1.0f;
    f32 alphaCutoff = 0.0f; // > 0 means alpha mask
    u32 baseColorTexture = kNoTexture;
    u32 normalTexture = kNoTexture;
    u32 metallicRoughnessTexture = kNoTexture; // G = roughness, B = metal
    u32 emissiveTexture = kNoTexture;
    u32 features = 0; // kMaterial* bits
    f32 outlineWidth = 0.02f; // meters, or a share of the picture's height (outlineWidthMode)
    f32 outlineColor[3] = {0, 0, 0};
    u32 outlineWidthMode = kOutlineWorld;
    u32 outlineWidthMultiplyTexture = kNoTexture; // G multiplies the width (linear, read per vertex): 0 = no outline there
    f32 outlineLightingMix = 0.0f;                // kMaterialToon only: 0 = the color as is, 1 = multiplied with the surface's lit color
    u32 outlineSmoothNormals = 0;                 // 1: the hull follows normals averaged over the vertices at one point, so hard edges and seams don't tear it open.
                                                  // They are made by createMesh: a mesh made while this was 0 keeps its own normals
    f32 windStrength = 0.1f; // meters at vertex alpha 1 and FrameParams::windStrength 1
    f32 rimStrength = 0.5f;
    f32 rimColor[3] = {1, 1, 1};
    f32 dissolveEdge = 0.05f; // glowing width of the disappearing edge (progress units 0..1)
    f32 dissolveColor[3] = {4.0f, 1.6f, 0.4f};
    f32 glowDepth = 0.5f;    // kMaterialGlow: how far the emissive dips (0 = steady, 1 = off at the lowest point)
    f32 glowSpeed = 1.0f;    // pulses per second of FrameParams::time
    f32 glowFlicker = 0.0f;  // 0 = smooth sine pulse, 1 = random flicker (value noise at 8 steps per pulse)
    f32 subsurfaceWrap = 0.5f;                     // kMaterialSubsurface: how far past the terminator the light wraps (0..1)
    f32 subsurfaceTint[3] = {1.0f, 0.35f, 0.25f};  // linear color of the wrapped light
    // kMaterialToon only. Names and values as in VRMC_materials_mtoon 1.0 (without "Factor"), but for receiveShadow and the ramp. The lit color is baseColor
    f32 shadeColor[3] = {0, 0, 0};               // linear color of the side away from the light and of shadows
    u32 shadeMultiplyTexture = kNoTexture;       // sRGB, multiplied with shadeColor
    f32 shadingShift = 0.0f;                     // -1..1: moves the edge of the shade; above 0 more of the surface is lit
    f32 shadingToony = 0.9f;                     // 0..1: 1 = a hard edge, 0 = a gradual one
    u32 shadingShiftTexture = kNoTexture;        // R (linear), times the scale, is added to shadingShift
    f32 shadingShiftTextureScale = 1.0f;
    f32 giEqualization = 0.9f;                   // 0..1: how far the ambient light is the same from every side
    f32 receiveShadow = 1.0f;                    // 0..1: how much shadow maps darken it (MToon 0.x _ReceiveShadowRate)
    u32 shadingRampTexture = kNoTexture;         // sRGB, first row: left (shade) to right (lit), the share of the lit color per channel (none: a straight blend)
    // Added light of kMaterialToon, off while it is black or has no picture. Matcap and rim are MToon's too ("rim" above is the one without kMaterialToon's rules)
    u32 matcapTexture = kNoTexture;              // sRGB, a picture of a ball: the middle faces the camera, the top is up
    f32 matcapColor[3] = {1, 1, 1};              // linear, multiplied with the matcap
    f32 parametricRimColor[3] = {0, 0, 0};       // linear color of the light on the edges
    f32 parametricRimFresnelPower = 5.0f;        // higher: a narrower rim
    f32 parametricRimLift = 0.0f;                // added before the power: above 0 it reaches further in
    u32 rimMultiplyTexture = kNoTexture;         // sRGB, multiplied with matcap and rim: black = none there
    f32 rimLightingMix = 1.0f;                   // 0..1: 0 = matcap and rim shine by themselves, 1 = they are as bright as the light that falls here
    // The band of light around the hair ("angel ring"), around the up axis of the head (the model's up, turned with the joints)
    f32 hairHighlightColor[3] = {0, 0, 0};       // linear
    f32 hairHighlightPosition = 0.35f;           // -1..1: its height, 0 = where the hair stands upright, 1 = the top. It follows the camera halfway up and down
    f32 hairHighlightWidth = 0.1f;               // in the same measure
    f32 hairHighlightSoftness = 0.3f;            // 0..1: 0 = hard edges
    u32 hairHighlightTexture = kNoTexture;       // sRGB, multiplied with the color: black = none there
    u32 hairHighlightShiftTexture = kNoTexture;  // R (linear), times the scale, moves the band up strand by strand
    f32 hairHighlightShiftTextureScale = 0.2f;
    // Face shadow map: R (linear) says for each spot how far the sun may turn away from the face's front until the spot goes dark: 0 = always dark, 0.5 = a quarter
    // turn, 1 = always lit. Painted for a sun on the right of the picture, mirrored around faceShadowCenter for one on the left. It replaces the normals for the sun;
    // shadingShift, shadingToony, the ramp and received shadows still count. The model looks along +z at rest, and the face turns with its joints
    u32 faceShadowTexture = kNoTexture;
    f32 faceShadowCenter = 0.5f; // where the middle of the face is across that picture (0..1): what it is mirrored around
    // Read only with Renderer::setPhysicalShading (not terrain or water)
    u32 occlusionTexture = kNoTexture;             // R = ambient occlusion (glTF occlusionTexture, often the metallicRoughness one)
    f32 occlusionStrength = 1.0f;
    f32 clearcoat = 0.0f;                          // 0..1: a clear lacquer layer on top (car paint, glazed ceramics)
    f32 clearcoatRoughness = 0.1f;
    // kMaterialWater only (baseColor = shallow color and opacity, roughness, normalScale = detail normal strength, normalTexture = detail normals (a procedural noise without one))
    f32 waterDeepColor[3] = {0.01f, 0.05f, 0.07f}; // linear color the water takes with depth
    f32 waterDepth = 2.0f;                         // meters of water for the deep color to reach about 63% (1 - 1/e)
    f32 waterWave[4] = {0.12f, 9.0f, 1.0f, 0.6f};  // wave height (m), longest wavelength (m), wave speed (1 = deep water physics), shoreline foam width (m, 0 = none)
    f32 waterSurface[4] = {6.0f, 0.02f, 1.0f, 0.8f}; // detail normal tiling (m per repeat), detail scroll (repeats per second), reflection strength, foam strength (0..1)
    // kMaterialTerrain only (per layer 0..3; textures = baseColor, normal, metallicRoughness, emissive slots)
    f32 terrainTiling[4] = {4.0f, 4.0f, 4.0f, 4.0f};      // meters per texture repeat
    f32 terrainRoughness[4] = {0.9f, 0.9f, 0.35f, 0.85f};
    f32 terrainRules[4] = {0.35f, -1000.0f, 0.6f, 0.06f}; // rock slope start (1 - normal y) → layer 3, wet height (world y) → layer 2,
                                                          // wet band (m), bump height (m)
    // Layers 4..7, only with terrainSplat2 (without it the terrain has four layers): terrainSplat2 = their weights over the box
    // (square RGBA8 linear, one mip, row 0 = the -z edge; terrainSplat2Size texels per side), read per pixel at the mesh's uv
    u32 terrainSplat2 = kNoTexture;
    u32 terrainSplat2Size = 0;
    u32 terrainTextures2[4] = {kNoTexture, kNoTexture, kNoTexture, kNoTexture}; // base color (A height)
    f32 terrainTiling2[4] = {4.0f, 4.0f, 4.0f, 4.0f};
    f32 terrainRoughness2[4] = {0.9f, 0.9f, 0.9f, 0.9f};
};

} // namespace mkrender
#endif

namespace mkrender {
static_assert(sizeof(Vertex) == 36 && sizeof(SkinWeights) == 8 && sizeof(BoneMatrix) == 48 && sizeof(VertexOffset) == 24, "mkrender mesh layouts");
inline constexpr u32 kMaxSkinJoints = 256; // palette slots of one skinned mesh: SkinWeights::joints has 8 bits for each
} // namespace mkrender
