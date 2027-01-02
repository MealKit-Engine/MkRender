// Render goldens without the engine (engine ROADMAP "MkRender leftovers"): a hidden window, fixed scenes built from plain meshes,
// sprites, particles and UI quads, each frame compared with tests/golden/<shot>.png like the engine's graphics regression test
// (engine tools/check.ps1 "Graphics regression": a pixel is off when a channel differs by more than 8, at most 0.5% of pixels off).
// DX12 and Vulkan builds compare against the same images.
//   mkrender_golden            compare; on a difference writes <build>/golden/<shot>.png and <shot>-diff.png (red = off)
//   mkrender_golden --update   writes this run's images into tests/golden (after a change on purpose, checked by eye)
// No GPU (CI runners, software adapters are skipped by mkrhi): prints SKIP and passes, like the GPU checks in RenderTests.cpp.
#include "mkrender/DrawList.h"
#include "mkrender/Renderer.h"
#include "mkrender/Trail.h"
#include "mkrender/WaterSurface.h"
#include "mkrhi/Rhi.h"

#include "g_Rings_Look.h"
#include "g_Stripes_Pbr.h"
#include "g_Stripes_Toon.h"
#include "g_Stripes_Unlit.h"
#include "g_Waves_OutlineSkinVS.h"
#include "g_Waves_OutlineVS.h"
#include "g_Waves_Pbr.h"
#include "g_Waves_SkinVS.h"
#include "g_Waves_Toon.h"
#include "g_Waves_Unlit.h"
#include "g_Waves_VS.h"
#include "g_Waves_VelocitySkinVS.h"
#include "g_Waves_VelocityVS.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#elif defined(__APPLE__)
#include "MetalLayer.h"
#else
#include <X11/Xlib.h>
#endif

// Static stb copies (PNG only) like mkterrain's, so they don't clash with anything linked
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

using namespace mkrender;

namespace {

constexpr u32 kWidth = 640, kHeight = 360;
constexpr int kFrames = 4;      // per shot: the capture is taken at the end of the last one
constexpr int kThreshold = 8;   // per channel, like check.ps1
constexpr double kMaxBadPercent = 0.5;
constexpr f32 kPi = 3.14159265f;

// ---------------------------------------------------------------- meshes

u32 packUv(f32 u, f32 v) {
    // half floats for 0..1 values (exact enough for the test's uvs)
    const auto half = [](f32 f) -> u32 {
        u32 bits;
        std::memcpy(&bits, &f, 4);
        const u32 sign = (bits >> 16) & 0x8000u;
        const int exponent = static_cast<int>((bits >> 23) & 0xFF) - 127 + 15;
        if (f == 0.0f || exponent <= 0) return sign;
        return sign | (static_cast<u32>(exponent) << 10) | ((bits >> 13) & 0x3FFu);
    };
    return half(u) | (half(v) << 16);
}

// Front faces: (b - a) x (c - a) along the normal, the scene editor's rule (tool/Model.cpp fixWinding)
void fixWinding(MeshData& mesh) {
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[i]];
        const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        if (dot(cross(b.position - a.position, c.position - a.position), a.normal + b.normal + c.normal) < 0.0f)
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
    }
}

MeshData boxMesh(u16 material) {
    MeshData m;
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vec3& n : normals) {
        // two axes across the face
        const Vec3 a = std::abs(n.y) > 0.5f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        const Vec3 b = cross(n, a);
        const u32 base = static_cast<u32>(m.vertices.size());
        const f32 corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (const auto& c : corners) {
            Vertex v;
            v.position = n * 0.5f + a * (0.5f * c[0]) + b * (0.5f * c[1]);
            v.normal = n;
            v.uv = packUv(c[0] * 0.5f + 0.5f, c[1] * 0.5f + 0.5f);
            v.material = material;
            m.vertices.push_back(v);
        }
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    fixWinding(m);
    return m;
}

MeshData sphereMesh(u16 material, u32 rings = 24, u32 segments = 48) {
    MeshData m;
    for (u32 r = 0; r <= rings; ++r) {
        const f32 phi = kPi * static_cast<f32>(r) / static_cast<f32>(rings);
        for (u32 s = 0; s <= segments; ++s) {
            const f32 theta = 2.0f * kPi * static_cast<f32>(s) / static_cast<f32>(segments);
            const Vec3 n{std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
            Vertex v;
            v.position = n * 0.5f;
            v.normal = n;
            v.uv = packUv(static_cast<f32>(s) / static_cast<f32>(segments), static_cast<f32>(r) / static_cast<f32>(rings));
            v.material = material;
            m.vertices.push_back(v);
        }
    }
    for (u32 r = 0; r < rings; ++r)
        for (u32 s = 0; s < segments; ++s) {
            const u32 a = r * (segments + 1) + s, b = a + segments + 1;
            m.indices.insert(m.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    fixWinding(m);
    return m;
}

// A square facing +z (normal +z, 1 x 1 around the origin); the camera of the 3D shots sees its back
MeshData quadMesh(u16 material, f32 x0, f32 x1) {
    MeshData m;
    const f32 corners[4][2] = {{x0, -0.5f}, {x1, -0.5f}, {x1, 0.5f}, {x0, 0.5f}};
    for (const auto& c : corners) {
        Vertex v;
        v.position = {c[0], c[1], 0.0f};
        v.normal = {0, 0, 1};
        v.uv = packUv(0.5f, 0.5f);
        v.material = material;
        m.vertices.push_back(v);
    }
    m.indices = {0, 1, 2, 0, 2, 3};
    fixWinding(m);
    return m;
}

// The whole picture on it, its top at +y
MeshData quadMeshUv(u16 material) {
    MeshData m = quadMesh(material, -0.5f, 0.5f);
    for (Vertex& v : m.vertices) v.uv = packUv(0.5f + 0.96f * v.position.x, 0.5f - 0.96f * v.position.y);
    return m;
}

Quat axisAngle(Vec3 axis, f32 angle) {
    const Vec3 a = normalize(axis);
    const f32 s = std::sin(angle * 0.5f);
    return {a.x * s, a.y * s, a.z * s, std::cos(angle * 0.5f)};
}

Mat4 orthographicReversedZ(f32 halfHeight, f32 aspect, f32 zNear, f32 zFar) {
    Mat4 r;
    r.m[0][0] = 1.0f / (halfHeight * aspect);
    r.m[1][1] = 1.0f / halfHeight;
    r.m[2][2] = -1.0f / (zFar - zNear);
    r.m[3][2] = zFar / (zFar - zNear);
    r.m[3][3] = 1.0f;
    return r;
}

// ---------------------------------------------------------------- scene

struct SceneIds {
    u32 metalMaterial = 0;
    u32 gpuParticles[2] = {}; // gpu_particles: made for that shot
    MeshId quadOne = kNoMesh, quadTwo = kNoMesh, quadMixed = kNoMesh; // back faces: single-sided, double-sided, one mesh with both
    MeshId skinBox = kNoMesh, skinLastBox = kNoMesh; // a box skinned to one joint: the first, the last there can be (skin_mover)
    std::vector<VertexOffset> wedge; // skin_offsets: moves skinBox's vertices into a leaning, wider top
    MeshId wedgeBox = kNoMesh;       // the same shape made into the mesh
    MeshId box = kNoMesh, ball = kNoMesh, metalBall = kNoMesh, toonBox = kNoMesh, glowBox = kNoMesh;
    MeshId glowPulseBox = kNoMesh; // kMaterialGlow: pulse depth 1, one pulse per second
    Renderer* renderer = nullptr;
    MeshId water = kNoMesh; // a 64 x 64 grid sheet with kMaterialWater (the waves need vertices)
    MeshId skinBall = kNoMesh, skinSssBall = kNoMesh, skinUnlitBall = kNoMesh; // the same skin colored ball: plain, kMaterialSubsurface, kMaterialUnlit
    MeshId head = kNoMesh, glass = kNoMesh, maskQuad = kNoMesh, portal = kNoMesh, magicBox = kNoMesh; // see_through shots (makeSeeThrough)
    std::vector<MeshId> toonBalls; // toon_materials (makeToon)
    std::vector<MeshId> shineBalls; // toon_extras: matcap, rim light and hair highlight (makeToonExtras)
    MeshId face = kNoMesh, faceSkinned = kNoMesh, hairSkinned = kNoMesh; // toon_extras: a ball with a face shadow map, the same with a joint, hair with a joint
    MeshId outlineWorld = kNoMesh, outlineSmooth = kNoMesh, outlineScreen = kNoMesh, outlineSkinned = kNoMesh, outlineMasked = kNoMesh, outlineLit = kNoMesh; // toon_outlines
    std::vector<MeshId> outlineThin; // toon_outlines_thin
    u32 spriteTexture = 0, smallTexture = 0;
    u16 roughMaterial = 0; // the surface shot gives it the test surface shader
};
u32 gCookieTexture = 0; // the scene's picture texture, the cookie of the spot_cookie shot

// 8 x 8 sprite: a ring with a transparent middle and corners, a darker top row (shows flips and point sampling); premultiplied alpha
std::vector<u8> spritePixels(u32 size) {
    std::vector<u8> px(static_cast<size_t>(size) * size * 4);
    for (u32 y = 0; y < size; ++y)
        for (u32 x = 0; x < size; ++x) {
            const f32 cx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(size) - 0.5f, cy = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(size) - 0.5f;
            const f32 r = std::sqrt(cx * cx + cy * cy);
            u8 c[4] = {240, 200, 60, 255};
            if (y == 0) c[0] = 60, c[1] = 90, c[2] = 220;
            if (x == 0) c[0] = 220, c[1] = 60, c[2] = 60;
            const bool inside = r < 0.5f && (r > 0.22f || y == 0 || x == 0);
            const u8 a = inside ? 255 : 0;
            u8* p = &px[(static_cast<size_t>(y) * size + x) * 4];
            for (int i = 0; i < 3; ++i) p[i] = static_cast<u8>(c[i] * a / 255);
            p[3] = a;
        }
    return px;
}

void append(MeshData& to, const MeshData& from) {
    const u32 base = static_cast<u32>(to.vertices.size());
    to.vertices.insert(to.vertices.end(), from.vertices.begin(), from.vertices.end());
    for (u32 i : from.indices) to.indices.push_back(base + i);
}

// A patch of a sphere around the y axis, angles in radians: theta 0 = -z (the front of the head), phi 0 = the top
MeshData patchMesh(u16 material, f32 radius, f32 theta0, f32 theta1, f32 phi0, f32 phi1, u32 n = 16) {
    MeshData m;
    for (u32 y = 0; y <= n; ++y)
        for (u32 x = 0; x <= n; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(n), w = static_cast<f32>(y) / static_cast<f32>(n);
            const f32 theta = theta0 + (theta1 - theta0) * u, phi = phi0 + (phi1 - phi0) * w;
            Vertex v;
            v.normal = {std::sin(phi) * std::sin(theta), std::cos(phi), -std::sin(phi) * std::cos(theta)};
            v.position = v.normal * radius;
            v.uv = packUv(0.02f + 0.96f * u, 0.02f + 0.96f * w); // the picture repeats: its edge would show the other one
            v.material = material;
            m.vertices.push_back(v);
        }
    for (u32 y = 0; y < n; ++y)
        for (u32 x = 0; x < n; ++x) {
            const u32 a = y * (n + 1) + x, b = a + n + 1;
            m.indices.insert(m.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    fixWinding(m);
    return m;
}

// see_through: a skinned head in one mesh (face, hair exported as "blend" though it is opaque except at its tips, blush and brows on the face, lashes, a
// double-sided veil), a pane of glass, an alpha mask, and two meshes with the magic look (one with a solid frame)
void makeSeeThrough(Renderer& r, SceneIds& ids) {
    const auto texture = [&](auto&& alphaAt) {
        const u32 size = 64;
        std::vector<u8> px;
        for (u32 y = 0; y < size; ++y)
            for (u32 x = 0; x < size; ++x) {
                const f32 a = alphaAt((static_cast<f32>(x) + 0.5f) / size, (static_cast<f32>(y) + 0.5f) / size);
                px.insert(px.end(), {255, 255, 255, static_cast<u8>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f)});
            }
        mkrhi::TextureInit init;
        init.width = init.height = size;
        init.format = mkrhi::Format::Rgba8Srgb;
        init.data = px.data();
        return r.createTexture(init);
    };
    const u32 disc = texture([](f32 u, f32 v) { return 1.2f - 2.4f * std::sqrt((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)); });
    const u32 strands = texture([](f32 u, f32 v) { // solid at the top, pointed strands with soft edges below
        const f32 across = std::abs(u * 5.0f - std::floor(u * 5.0f) - 0.5f) * 2.0f;
        return v < 0.4f ? 1.0f : (1.0f - (v - 0.4f) / 0.6f - across) * 6.0f;
    });
    const auto material = [&](f32 red, f32 green, f32 blue, f32 alpha, u32 features, u32 picture = kNoTexture) {
        MaterialData m;
        m.baseColor[0] = red, m.baseColor[1] = green, m.baseColor[2] = blue, m.baseColor[3] = alpha;
        m.roughness = 0.6f;
        m.features = features;
        m.baseColorTexture = picture;
        return m;
    };
    const auto add = [&](const MaterialData& m) { return static_cast<u16>(r.createMaterial(m)); };
    const u16 skin = add(material(0.9f, 0.62f, 0.5f, 1.0f, 0));
    MaterialData hairData = material(0.25f, 0.1f, 0.5f, 1.0f, kMaterialBlend | kMaterialOutline, strands);
    hairData.outlineWidth = 0.02f;
    // The order of these materials is the order they cover each other in, not the order of the triangles below
    const u16 blush = add(material(0.95f, 0.15f, 0.15f, 0.7f, kMaterialBlend, disc));
    const u16 brow = add(material(0.1f, 0.03f, 0.2f, 1.0f, kMaterialBlend, disc));
    const MaterialData lashData = material(0.02f, 0.02f, 0.03f, 1.0f, kMaterialBlend | kMaterialDoubleSided, strands);
    const u16 lash = add(material(1.0f, 1.0f, 1.0f, 1.0f, 0)); // solid while the mesh is made, as when a material is edited live
    const u16 hair = add(hairData);
    const u16 veil = add(material(0.95f, 0.95f, 1.0f, 0.35f, kMaterialBlend | kMaterialDoubleSided));
    MeshData head = patchMesh(veil, 0.66f, 0.1f, 3.6f, 0.25f, 2.3f); // over the right half of the face, around to the back
    append(head, sphereMesh(skin));                                  // radius 0.5
    append(head, patchMesh(hair, 0.55f, -2.4f, 2.4f, 0.0f, 1.45f, 24));
    for (f32 side : {-1.0f, 1.0f}) {
        append(head, patchMesh(lash, 0.53f, side * 0.35f - 0.2f, side * 0.35f + 0.2f, 1.5f, 1.72f));
        append(head, patchMesh(brow, 0.5f, side * 0.35f - 0.22f, side * 0.35f + 0.22f, 1.44f, 1.56f)); // right on the face
        append(head, patchMesh(blush, 0.505f, side * 0.5f - 0.25f, side * 0.5f + 0.25f, 1.7f, 2.05f));
    }
    head.skin.assign(head.vertices.size(), SkinWeights{});
    ids.head = r.createMesh(head);
    r.updateMaterial(lash, lashData);
    ids.glass = r.createMesh(boxMesh(add(material(0.2f, 0.75f, 0.5f, 0.4f, kMaterialBlend))));
    MaterialData mask = material(0.9f, 0.7f, 0.1f, 1.0f, kMaterialDoubleSided, strands);
    mask.alphaCutoff = 0.5f;
    ids.maskQuad = r.createMesh(quadMeshUv(add(mask)));
    MaterialData magic = material(0.2f, 0.3f, 0.9f, 0.3f, kMaterialBlend);
    magic.emissive[0] = 0.3f, magic.emissive[1] = 0.8f, magic.emissive[2] = 2.5f;
    const u16 magicId = add(magic);
    ids.magicBox = r.createMesh(boxMesh(magicId));
    MeshData portal = boxMesh(magicId);
    MeshData post = boxMesh(skin);
    for (f32 x : {-0.55f, 0.55f})
        for (const Vertex& v : post.vertices) {
            if (&v == post.vertices.data())
                for (u32 i : post.indices) portal.indices.push_back(static_cast<u32>(portal.vertices.size()) + i);
            Vertex moved = v;
            moved.position = {v.position.x * 0.12f + x, v.position.y * 1.2f, v.position.z * 1.2f};
            portal.vertices.push_back(moved);
        }
    ids.portal = r.createMesh(portal);
}

// Toon materials (kMaterialToon) and outlines for fillToon
void makeToon(Renderer& r, SceneIds& ids) {
    const auto texture = [&](u32 w, u32 h, mkrhi::Format format, auto&& colorAt) {
        std::vector<u8> px;
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w; ++x) {
                const Vec3 c = colorAt(x, y);
                for (f32 v : {c.x, c.y, c.z, 1.0f}) px.push_back(static_cast<u8>(v * 255.0f + 0.5f));
            }
        mkrhi::TextureInit init;
        init.width = w, init.height = h;
        init.format = format;
        init.data = px.data();
        return r.createTexture(init);
    };
    const u32 stripes = texture(32, 8, mkrhi::Format::Rgba8Srgb, [](u32 x, u32) { return x % 2 ? Vec3{1, 1, 1} : Vec3{0.5f, 0.5f, 1.0f}; });
    const u32 halves = texture(8, 8, mkrhi::Format::Rgba8Unorm, [](u32, u32 y) { return y < 4 ? Vec3{1, 0, 0} : Vec3{0, 1, 0}; }); // the top: R, no G
    const u32 ramp = texture(4, 1, mkrhi::Format::Rgba8Srgb, [](u32 x, u32) { return x == 0 ? Vec3{0, 0, 0} : x == 1 ? Vec3{0.8f, 0.2f, 0.2f} : x == 2 ? Vec3{0.9f, 0.8f, 0.5f} : Vec3{1, 1, 1}; });
    MaterialData skin;
    skin.baseColor[0] = 0.95f, skin.baseColor[1] = 0.7f, skin.baseColor[2] = 0.6f;
    skin.roughness = 0.2f; // no highlight or reflection comes of it
    skin.metallic = 1.0f;
    skin.features = kMaterialToon;
    skin.shadeColor[0] = 0.6f, skin.shadeColor[1] = 0.25f, skin.shadeColor[2] = 0.4f;
    const auto ball = [&](auto&& change) {
        MaterialData m = skin;
        change(m);
        ids.toonBalls.push_back(r.createMesh(sphereMesh(static_cast<u16>(r.createMaterial(m)))));
    };
    ball([](MaterialData&) {});
    ball([](MaterialData& m) { m.shadingToony = 0.2f, m.shadingShift = -0.3f; });
    ball([](MaterialData& m) { m.shadingToony = 1.0f, m.shadingShift = 0.3f, m.giEqualization = 0.0f; });
    ball([&](MaterialData& m) { m.shadingToony = 0.4f, m.shadingRampTexture = ramp; });
    ball([&](MaterialData& m) { m.shadeMultiplyTexture = stripes, m.shadingShiftTexture = halves, m.shadingShiftTextureScale = -0.6f; });
    ball([](MaterialData& m) { m.receiveShadow = 0.0f; });

    MaterialData line = skin;
    line.features |= kMaterialOutline;
    line.outlineColor[0] = 0.1f, line.outlineColor[1] = 0.02f, line.outlineColor[2] = 0.3f;
    line.outlineWidth = 0.04f;
    const auto add = [&](const MaterialData& m) { return static_cast<u16>(r.createMaterial(m)); };
    ids.outlineWorld = r.createMesh(boxMesh(add(line)));
    line.outlineSmoothNormals = 1;
    ids.outlineSmooth = r.createMesh(boxMesh(add(line)));
    line.outlineWidthMode = kOutlineScreen;
    line.outlineWidth = 0.01f; // 3.6 pixels
    ids.outlineScreen = r.createMesh(boxMesh(add(line)));
    MeshData skinned = boxMesh(add(line));
    skinned.skin.assign(skinned.vertices.size(), SkinWeights{});
    ids.outlineSkinned = r.createMesh(skinned);
    line.outlineWidthMultiplyTexture = halves;
    ids.outlineMasked = r.createMesh(sphereMesh(add(line)));
    line.outlineWidthMultiplyTexture = kNoTexture;
    line.outlineWidth = 0.02f;
    line.outlineColor[0] = line.outlineColor[1] = line.outlineColor[2] = 0.7f;
    line.outlineLightingMix = 1.0f;
    ids.outlineLit = r.createMesh(sphereMesh(add(line)));
    line.outlineColor[0] = line.outlineColor[1] = line.outlineColor[2] = 0.0f;
    line.outlineLightingMix = 0.0f;
    for (const f32 pixels : {1.0f, 0.5f, 0.15f, 0.5f}) { // the last one without the toon look
        line.outlineWidth = pixels / static_cast<f32>(kHeight);
        if (ids.outlineThin.size() == 3) line.features &= ~kMaterialToon, line.metallic = 0.0f;
        ids.outlineThin.push_back(r.createMesh(sphereMesh(add(line))));
    }
}

// What kMaterialToon adds to the shading: matcap, rim light, hair highlight and the face shadow map, for fillToon
void makeToonExtras(Renderer& r, SceneIds& ids) {
    const auto texture = [&](mkrhi::Format format, auto&& colorAt) {
        constexpr u32 kSize = 64;
        std::vector<u8> px;
        for (u32 y = 0; y < kSize; ++y)
            for (u32 x = 0; x < kSize; ++x) {
                const Vec3 c = colorAt((static_cast<f32>(x) + 0.5f) / kSize, (static_cast<f32>(y) + 0.5f) / kSize);
                for (f32 v : {c.x, c.y, c.z, 1.0f}) px.push_back(static_cast<u8>(v * 255.0f + 0.5f));
            }
        mkrhi::TextureInit init;
        init.width = init.height = kSize;
        init.format = format;
        init.data = px.data();
        return r.createTexture(init);
    };
    // Red at the top, blue at the bottom, green on the right: which way up and round it is shows
    const u32 matcap = texture(mkrhi::Format::Rgba8Srgb, [](f32 u, f32 v) { return v < 0.25f ? Vec3{0.9f, 0.1f, 0.1f} : v > 0.75f ? Vec3{0.1f, 0.2f, 0.9f} : u > 0.75f ? Vec3{0.1f, 0.8f, 0.2f} : Vec3{0, 0, 0}; });
    const u32 mask = texture(mkrhi::Format::Rgba8Srgb, [](f32 u, f32) { return static_cast<int>(u * 16.0f) % 2 ? Vec3{1, 1, 1} : Vec3{0, 0, 0}; });
    const u32 strands = texture(mkrhi::Format::Rgba8Unorm, [](f32 u, f32) { const f32 s = std::abs(u * 16.0f - std::floor(u * 16.0f) - 0.5f) * 2.0f; return Vec3{s, 0, 0}; });
    // The right cheek of the picture stays lit longest; a patch on the left one comes back below the eye
    const u32 map = texture(mkrhi::Format::Rgba8Unorm, [](f32 u, f32 v) {
        const bool patch = v > 0.4f && v < 0.65f && std::abs(u - 0.3f) < 0.4f * (0.65f - v);
        return Vec3{patch ? 0.75f : 0.1f + 0.8f * u, 0, 0};
    });
    MaterialData dark;
    dark.baseColor[0] = 0.25f, dark.baseColor[1] = 0.12f, dark.baseColor[2] = 0.3f;
    dark.features = kMaterialToon;
    dark.shadeColor[0] = 0.08f, dark.shadeColor[1] = 0.03f, dark.shadeColor[2] = 0.12f;
    const auto material = [&](MaterialData m, auto&& change) {
        change(m);
        return static_cast<u16>(r.createMaterial(m));
    };
    const auto white = [](f32 (&c)[3], f32 v) { c[0] = c[1] = c[2] = v; };
    const auto ball = [&](auto&& change) { ids.shineBalls.push_back(r.createMesh(sphereMesh(material(dark, change)))); };
    ball([&](MaterialData& m) { m.matcapTexture = matcap, m.rimLightingMix = 0.0f; });
    ball([&](MaterialData& m) { white(m.parametricRimColor, 0.8f), m.parametricRimFresnelPower = 3.0f; });
    ball([&](MaterialData& m) { m.parametricRimColor[0] = 1.0f, m.parametricRimLift = 0.25f, m.rimLightingMix = 0.0f, m.rimMultiplyTexture = mask; });
    ball([&](MaterialData& m) { white(m.hairHighlightColor, 0.6f); });
    ball([&](MaterialData& m) { white(m.hairHighlightColor, 0.6f), m.hairHighlightSoftness = 0.0f, m.hairHighlightShiftTexture = strands, m.hairHighlightPosition = 0.2f; });
    const auto joints = [&](MeshData m) {
        m.skin.assign(m.vertices.size(), SkinWeights{});
        return r.createMesh(m);
    };
    ids.hairSkinned = joints(sphereMesh(material(dark, [&](MaterialData& m) { white(m.hairHighlightColor, 0.6f), m.hairHighlightTexture = mask; })));
    MeshData face = sphereMesh(material(dark, [&](MaterialData& m) {
        m.baseColor[0] = 0.95f, m.baseColor[1] = 0.7f, m.baseColor[2] = 0.6f;
        m.shadeColor[0] = 0.6f, m.shadeColor[1] = 0.25f, m.shadeColor[2] = 0.4f;
        m.faceShadowTexture = map;
    }));
    for (Vertex& v : face.vertices) v.uv = packUv(0.5f - 0.96f * v.position.x, 0.5f - 0.96f * v.position.y); // seen from the front, which looks along +z
    ids.face = r.createMesh(face);
    ids.faceSkinned = joints(face);
}

SceneIds makeScene(Renderer& r) {
    SceneIds ids;
    ids.renderer = &r;
    MaterialData rough;
    rough.baseColor[0] = 0.8f, rough.baseColor[1] = 0.8f, rough.baseColor[2] = 0.8f;
    rough.roughness = 0.9f;
    const u16 roughId = static_cast<u16>(r.createMaterial(rough));
    ids.roughMaterial = roughId;
    MaterialData metal;
    metal.baseColor[0] = 0.95f, metal.baseColor[1] = 0.75f, metal.baseColor[2] = 0.35f;
    metal.metallic = 1.0f;
    metal.roughness = 0.3f;
    const u16 metalId = static_cast<u16>(r.createMaterial(metal));
    ids.metalMaterial = metalId;
    MaterialData toon;
    toon.baseColor[0] = 0.3f, toon.baseColor[1] = 0.6f, toon.baseColor[2] = 0.9f;
    toon.features = kMaterialOutline | kMaterialRim;
    toon.outlineWidth = 0.03f;
    toon.rimStrength = 0.8f;
    const u16 toonId = static_cast<u16>(r.createMaterial(toon));
    MaterialData glow;
    glow.baseColor[0] = 0.2f, glow.baseColor[1] = 0.2f, glow.baseColor[2] = 0.2f;
    glow.emissive[0] = 6.0f, glow.emissive[1] = 2.0f, glow.emissive[2] = 0.5f; // over the bloom threshold
    const u16 glowId = static_cast<u16>(r.createMaterial(glow));
    MaterialData pulse = glow;
    pulse.features = kMaterialGlow;
    pulse.glowDepth = 1.0f;
    pulse.glowSpeed = 1.0f;
    const u16 pulseId = static_cast<u16>(r.createMaterial(pulse));
    MaterialData skin = rough;
    skin.baseColor[0] = 0.8f, skin.baseColor[1] = 0.5f, skin.baseColor[2] = 0.4f;
    const u16 skinId = static_cast<u16>(r.createMaterial(skin));
    skin.features = kMaterialSubsurface;
    skin.subsurfaceWrap = 0.8f;
    const u16 skinSssId = static_cast<u16>(r.createMaterial(skin));
    skin.features = kMaterialUnlit;
    const u16 skinUnlitId = static_cast<u16>(r.createMaterial(skin));
    MaterialData twoSided = rough;
    twoSided.baseColor[0] = 0.9f, twoSided.baseColor[1] = 0.3f, twoSided.baseColor[2] = 0.3f;
    twoSided.features = kMaterialDoubleSided;
    const u16 twoId = static_cast<u16>(r.createMaterial(twoSided));
    ids.quadOne = r.createMesh(quadMesh(roughId, -0.5f, 0.5f));
    ids.quadTwo = r.createMesh(quadMesh(twoId, -0.5f, 0.5f));
    MeshData mixed = quadMesh(roughId, -0.5f, 0.0f);
    const MeshData right = quadMesh(twoId, 0.0f, 0.5f);
    const u32 base = static_cast<u32>(mixed.vertices.size());
    mixed.vertices.insert(mixed.vertices.end(), right.vertices.begin(), right.vertices.end());
    for (u32 i : right.indices) mixed.indices.push_back(base + i);
    ids.quadMixed = r.createMesh(mixed);
    ids.box = r.createMesh(boxMesh(roughId));
    {
        MeshData skinned = boxMesh(roughId);
        skinned.skin.assign(skinned.vertices.size(), SkinWeights{});
        ids.skinBox = r.createMesh(skinned);
        MeshData last = skinned;
        last.skin.assign(last.vertices.size(), SkinWeights{kMaxSkinJoints - 1});
        ids.skinLastBox = r.createMesh(last);
        for (Vertex& v : skinned.vertices) {
            VertexOffset o{};
            if (v.position.y > 0.0f) o.position = {v.position.x * 0.8f + 0.5f, 0.6f, 0.0f};
            o.normal = Vec3{0.0f, 0.4f, -0.2f};
            ids.wedge.push_back(o);
            v.position = v.position + o.position;
            v.normal = normalize(v.normal + o.normal);
        }
        ids.wedgeBox = r.createMesh(skinned);
    }
    ids.ball = r.createMesh(sphereMesh(roughId));
    ids.metalBall = r.createMesh(sphereMesh(metalId));
    ids.toonBox = r.createMesh(boxMesh(toonId));
    ids.glowBox = r.createMesh(boxMesh(glowId));
    ids.glowPulseBox = r.createMesh(boxMesh(pulseId));
    {
        MaterialData water;
        water.baseColor[0] = 0.10f, water.baseColor[1] = 0.32f, water.baseColor[2] = 0.30f, water.baseColor[3] = 0.35f;
        water.roughness = 0.08f;
        water.features = kMaterialWater;
        water.waterDepth = 0.6f;
        water.waterWave[0] = 0.04f, water.waterWave[1] = 4.0f, water.waterWave[3] = 0.45f;
        const u16 waterId = static_cast<u16>(r.createMaterial(water));
        MeshData grid;
        const u32 n = 64;
        for (u32 z = 0; z <= n; ++z)
            for (u32 x = 0; x <= n; ++x) {
                Vertex v;
                v.position = {static_cast<f32>(x) / n - 0.5f, 0.0f, static_cast<f32>(z) / n - 0.5f};
                v.normal = {0, 1, 0};
                v.uv = packUv(static_cast<f32>(x) / n, static_cast<f32>(z) / n);
                v.material = waterId;
                grid.vertices.push_back(v);
            }
        for (u32 z = 0; z < n; ++z)
            for (u32 x = 0; x < n; ++x) {
                const u32 i = z * (n + 1) + x;
                grid.indices.insert(grid.indices.end(), {i, i + n + 1, i + 1, i + 1, i + n + 1, i + n + 2});
            }
        fixWinding(grid);
        ids.water = r.createMesh(grid);
    }
    ids.skinBall = r.createMesh(sphereMesh(skinId));
    ids.skinSssBall = r.createMesh(sphereMesh(skinSssId));
    ids.skinUnlitBall = r.createMesh(sphereMesh(skinUnlitId));
    for (u32 size : {8u, 4u}) {
        const std::vector<u8> px = spritePixels(size);
        mkrhi::TextureInit init;
        init.width = init.height = size;
        init.format = mkrhi::Format::Rgba8Srgb;
        init.data = px.data();
        (size == 8 ? ids.spriteTexture : ids.smallTexture) = r.createTexture(init);
        if (size == 8) gCookieTexture = ids.spriteTexture;
    }
    makeSeeThrough(r, ids);
    makeToon(r, ids);
    makeToonExtras(r, ids);
    return ids;
}

void fill3d(DrawList& list, const SceneIds& ids, bool withParticles = true) {
    // floor (checker), boxes, a rough and a metal ball, a toon box with outline and rim, a glowing box for bloom
    list.add(ids.box, {{0, -0.25f, 0}, rgba(200, 200, 205), {}, {12, 0.5f, 12}, kInstanceChecker});
    list.add(ids.box, {{-1.6f, 0.5f, 0.4f}, rgba(220, 90, 70), axisAngle({0, 1, 0}, 0.5f), {1, 1, 1}});
    list.add(ids.box, {{-0.4f, 0.35f, 1.8f}, rgba(90, 200, 120), axisAngle({0, 1, 0}, -0.3f), {0.7f, 0.7f, 0.7f}});
    list.add(ids.ball, {{0.3f, 0.6f, -0.2f}, rgba(240, 240, 240), {}, {1.2f, 1.2f, 1.2f}});
    list.add(ids.metalBall, {{1.6f, 0.45f, 0.6f}, rgba(255, 255, 255), {}, {0.9f, 0.9f, 0.9f}});
    list.add(ids.toonBox, {{1.2f, 0.4f, -1.4f}, rgba(255, 255, 255), axisAngle({0, 1, 0}, 0.8f), {0.8f, 0.8f, 0.8f}});
    list.add(ids.glowBox, {{-1.4f, 0.2f, -1.3f}, rgba(255, 255, 255), {}, {0.4f, 0.4f, 0.4f}});
    if (!withParticles) return;
    // particles: normal and additive, soft and hard
    std::vector<Particle> particles;
    for (int i = 0; i < 12; ++i) {
        Particle p;
        const f32 a = static_cast<f32>(i) / 12.0f * 2.0f * kPi;
        p.position = {-1.4f + std::cos(a) * 0.6f, 0.9f + 0.1f * std::sin(a * 3.0f), -1.3f + std::sin(a) * 0.6f};
        p.size = 0.18f;
        p.color = i % 2 ? rgba(255, 180, 80, 255) : rgba(120, 200, 255, 200);
        p.flags = i % 2 ? kParticleAdditive : 0u;
        p.softness = i % 3 == 0 ? 0.0f : 0.6f;
        particles.push_back(p);
    }
    list.addParticles(particles.data(), particles.size());
}

u32 gRings = 0;      // tests/surfaces/Rings.particle.hlsl
u32 gSpriteIndex = ~0u; // SceneIds::spriteTexture as ParticleLook takes it

// Every kind of ParticleLook in front of the usual scene
void fillLooks(DrawList& list, const SceneIds&) {
    // a flipbook: 2 x 2 cells of the sprite picture, the second one half way in; turned, then plain
    for (int i = 0; i < 2; ++i) {
        ParticleLook p;
        p.position = {-3.4f + 1.1f * static_cast<f32>(i), 1.6f, -1.5f};
        p.size = p.sizeEnd = 0.9f;
        p.color = p.colorEnd = rgba(255, 255, 255, 255);
        p.texture = gSpriteIndex;
        p.rotation = particleBits(i ? 0.0f : 0.6f);
        p.frameMix = particleBits(i ? 0.5f : 0.0f);
        const f32 a[4] = {0.0f, 0.0f, 0.5f, 0.5f}, b[4] = {0.5f, 0.0f, 1.0f, 0.5f};
        std::copy(a, a + 4, p.uv0), std::copy(b, b + 4, p.uv1);
        list.addParticleLook(p);
    }
    // stretched sparks, glowing, hot at the front
    for (int i = 0; i < 6; ++i) {
        ParticleLook p;
        const f32 t = static_cast<f32>(i) / 6.0f * 2.0f * kPi;
        p.position = {-0.6f + 0.7f * std::cos(t), 2.1f + 0.5f * std::sin(t), -1.0f};
        p.axis = {0.25f * std::cos(t), 0.18f * std::sin(t), 0.0f};
        p.size = 0.02f, p.sizeEnd = 0.1f;
        p.color = rgba(255, 80, 20, 40), p.colorEnd = rgba(255, 230, 160, 255);
        p.flags = kLookAdditive;
        list.addParticleLook(p);
    }
    // a ribbon in a wave: the pieces meet
    const auto path = [](f32 t) { return Vec3{0.8f + 2.2f * t, 1.9f + 0.35f * std::sin(t * 9.0f), -0.8f + 0.6f * t}; };
    for (int i = 0; i < 16; ++i) {
        const f32 t0 = static_cast<f32>(i) / 16.0f, t1 = static_cast<f32>(i + 1) / 16.0f;
        const Vec3 a = path(t0), b = path(t1);
        ParticleLook p;
        p.position = (a + b) * 0.5f, p.axis = (b - a) * 0.5f;
        p.size = 0.28f * (1.0f - t0), p.sizeEnd = 0.28f * (1.0f - t1);
        p.color = p.colorEnd = rgba(90, 200, 255, 190);
        p.rotation = packDirection(path(t0 + 0.01f) - path(t0 - 0.01f)), p.frameMix = packDirection(path(t1 + 0.01f) - path(t1 - 0.01f));
        p.flags = kLookSegment;
        p.softness = 0.3f;
        list.addParticleLook(p);
    }
    // lit smoke that fades into the floor, a shade that multiplies, and a project's shader
    for (int i = 0; i < 3; ++i) {
        ParticleLook p;
        p.position = {2.6f, 0.4f + 0.45f * static_cast<f32>(i), -1.9f + 0.2f * static_cast<f32>(i)};
        p.size = p.sizeEnd = 1.1f;
        p.color = p.colorEnd = rgba(200, 200, 200, 160);
        p.flags = kLookLit | particleSoftFlags(0.4f);
        p.softness = 0.8f;
        list.addParticleLook(p);
    }
    ParticleLook shade;
    shade.position = {-2.6f, 0.4f, -2.4f};
    shade.size = shade.sizeEnd = 1.5f;
    shade.color = shade.colorEnd = rgba(120, 60, 200, 220);
    shade.flags = kLookMultiply;
    list.addParticleLook(shade);
    ParticleLook rings;
    rings.position = {0.6f, 0.5f, -2.4f};
    rings.size = rings.sizeEnd = 1.0f;
    rings.color = rings.colorEnd = rgba(120, 255, 140, 255);
    rings.life = particleLife(0.5f, 0.3f);
    list.addParticleLook(rings, gRings);
}

// kLookFlat: rings and a picture lying on the floor, and squares across other directions
void fillFlatLooks(DrawList& list) {
    ParticleLook ring;
    ring.flags = kLookFlat | particleSoftFlags(0.0f);
    ring.softness = 0.1f;
    for (int i = 0; i < 3; ++i) { // on the ground (no axis)
        ring.position = {-2.4f + 2.2f * static_cast<f32>(i), 0.0f, -1.6f};
        ring.size = ring.sizeEnd = 1.6f - 0.3f * static_cast<f32>(i);
        ring.color = ring.colorEnd = rgba(255, 200, 80, 220);
        ring.texture = i == 2 ? gSpriteIndex : ~0u;
        ring.rotation = particleBits(0.6f * static_cast<f32>(i));
        list.addParticleLook(ring);
    }
    ring.texture = gSpriteIndex;
    ring.position = {-1.2f, 1.4f, -1.0f}, ring.axis = {1.0f, 0.4f, -0.4f}, ring.size = ring.sizeEnd = 1.0f;
    list.addParticleLook(ring);
    ring.position = {1.4f, 1.5f, -0.6f}, ring.axis = {0.0f, 0.0f, 1.0f}, ring.rotation = particleBits(0.8f);
    ring.flags |= kLookAdditive;
    list.addParticleLook(ring);
}

// Weapon trails (Trail.h): swings of few points, seen from the front and from the side, one glowing, one with a picture, one in two parts
void fillTrails(DrawList& list) {
    const auto swing = [&](Vec3 hand, f32 turn, const TrailLook& look, int cut) {
        std::vector<TrailEdge> edges;
        for (int i = 0; i < 6; ++i) { // 150 degrees in 5 steps
            const f32 a = -1.2f + 0.52f * static_cast<f32>(i), x = std::cos(a), y = std::sin(a);
            const Vec3 blade{x * std::cos(turn), y, x * std::sin(turn)};
            edges.push_back({hand + blade * 0.35f, hand + blade * 1.25f, 0.25f - 0.05f * static_cast<f32>(i), i == cut});
        }
        addTrail(list, edges.data(), edges.size(), look);
    };
    TrailLook look;
    look.color = rgba(120, 220, 255, 230), look.colorEnd = rgba(40, 80, 255, 0);
    swing({-2.6f, 1.3f, -1.2f}, 0.0f, look, -1);
    look.flags = kLookAdditive, look.color = rgba(255, 160, 60, 255), look.colorEnd = rgba(255, 40, 20, 0);
    swing({-0.6f, 1.3f, -1.2f}, 1.2f, look, -1);
    look.flags = 0, look.color = rgba(255, 255, 255, 255), look.colorEnd = rgba(255, 255, 255, 60), look.texture = gSpriteIndex;
    swing({0.5f, 1.3f, -1.2f}, 0.3f, look, -1);
    look.texture = ~0u, look.color = look.colorEnd = rgba(255, 90, 180, 200), look.seconds = 0.22f;
    swing({2.2f, 1.3f, -1.2f}, 0.0f, look, 3);
}

void fillDoubleSided(DrawList& list, const SceneIds& ids) {
    // floor, then three quads seen from behind: the single-sided one vanishes, the double-sided one is drawn (lit as the seen side),
    // the mixed mesh shows only its double-sided half
    list.add(ids.box, {{0, -0.25f, 0}, rgba(200, 200, 205), {}, {12, 0.5f, 12}, kInstanceChecker});
    list.add(ids.quadOne, {{-1.6f, 0.6f, 0}, rgba(255, 255, 255), {}, {1.2f, 1.2f, 1.2f}});
    list.add(ids.quadTwo, {{0, 0.6f, 0}, rgba(255, 255, 255), {}, {1.2f, 1.2f, 1.2f}});
    list.add(ids.quadMixed, {{1.6f, 0.6f, 0}, rgba(255, 255, 255), {}, {1.2f, 1.2f, 1.2f}});
}

void fillSprites(DrawList& list, const SceneIds& ids) {
    // a box behind the sprites (sprites are depth tested), then overlapping sprites: layers, flips, point vs linear, tint alpha, sheet cell
    list.add(ids.box, {{0, 0, 2}, rgba(60, 70, 90), {}, {8, 4.5f, 0.2f}});
    const auto sprite = [&](Vec3 at, f32 size, u32 flags, i32 layer, u32 color, u32 texture) {
        Sprite s;
        s.position = at;
        s.width = s.height = size;
        s.flags = flags;
        s.layer = layer;
        s.color = color;
        s.texture = texture;
        list.addSprite(s);
    };
    sprite({-2.6f, 0.8f, 0}, 1.4f, kSpritePoint, 0, rgba(255, 255, 255), ids.spriteTexture);
    sprite({-1.0f, 0.8f, 0}, 1.4f, 0, 0, rgba(255, 255, 255), ids.spriteTexture);                               // linear filtering
    sprite({0.6f, 0.8f, 0}, 1.4f, kSpritePoint | kSpriteFlipX, 0, rgba(255, 255, 255), ids.spriteTexture);
    sprite({2.2f, 0.8f, 0}, 1.4f, kSpritePoint | kSpriteFlipY, 0, rgba(255, 255, 255), ids.spriteTexture);
    // overlap: the higher layer draws over the lower one even when it is farther away; a half transparent tint on top
    sprite({-1.4f, -0.9f, 0.5f}, 1.6f, kSpritePoint, 2, rgba(255, 255, 255), ids.spriteTexture);
    sprite({-0.8f, -1.1f, -0.5f}, 1.6f, kSpritePoint, 1, rgba(120, 255, 160), ids.spriteTexture);
    sprite({0.0f, -1.0f, 0}, 1.6f, kSpritePoint, 3, rgba(255, 120, 200, 128), ids.spriteTexture);
    // a sheet cell: the top left quarter of the small texture, stretched
    Sprite cell;
    cell.position = {1.9f, -1.0f, 0};
    cell.width = cell.height = 1.4f;
    cell.flags = kSpritePoint;
    cell.u1 = cell.v1 = 0.5f;
    cell.texture = ids.smallTexture;
    list.addSprite(cell);
}

void fillSpriteEffects(DrawList& list, const SceneIds& ids) {
    // one sprite per effect, point sampled; the last two combine effects, with a flip, a sheet cell and linear filtering
    list.add(ids.box, {{0, 0, 2}, rgba(60, 70, 90), {}, {9, 4.5f, 0.2f}});
    const auto sprite = [&](Vec3 at, Sprite s) {
        s.position = at;
        s.width = s.height = 1.5f;
        s.texture = ids.spriteTexture;
        list.addSprite(s);
    };
    Sprite plain;
    plain.flags = kSpritePoint;
    Sprite s = plain;
    sprite({-3.0f, 0.3f, 0}, s);
    s.brightness = 0.4f;
    sprite({-1.0f, 0.3f, 0}, s);
    s.brightness = -0.4f;
    sprite({1.0f, 0.3f, 0}, s);
    s = plain, s.hueShift = 0.25f;
    sprite({3.0f, 0.3f, 0}, s);
    s = plain, s.fisheye = 1.0f;
    sprite({-3.0f, -1.3f, 0}, s);
    s = plain, s.whirl = 3.0f;
    sprite({-1.0f, -1.3f, 0}, s);
    s = plain, s.mosaic = 3.0f;
    sprite({1.0f, -1.3f, 0}, s);
    s = Sprite{};
    s.flags = kSpriteFlipX;
    s.u1 = s.v1 = 0.75f;
    s.mosaic = 2.0f, s.whirl = -2.0f, s.fisheye = -0.6f, s.hueShift = 0.5f, s.brightness = 0.15f;
    sprite({3.0f, -1.3f, 0}, s);
}

// Glow and motion blur: around the shape and past the image's edge, with a flip, a tint, a sheet cell, a turned quad and the other effects
void fillSpriteSpread(DrawList& list, const SceneIds& ids) {
    list.add(ids.box, {{0, 0, 2}, rgba(30, 34, 46), {}, {9, 4.5f, 0.2f}});
    const auto sprite = [&](Vec3 at, Sprite s) {
        s.position = at;
        s.width = s.height = 1.1f;
        s.texture = ids.spriteTexture;
        list.addSprite(s);
    };
    Sprite s;
    s.glow = rgba(255, 0, 0, 255), s.glowSize = 0.4f;
    sprite({-3.0f, 0.4f, 0}, s);
    s.glow = rgba(80, 160, 255, 110), s.glowSize = 0.2f, s.flags = kSpritePoint;
    sprite({-1.0f, 0.4f, 0}, s);
    s = Sprite{};
    s.glow = rgba(255, 210, 60, 255), s.glowSize = 0.3f, s.u1 = s.v1 = 0.5f, s.color = rgba(160, 255, 160, 128);
    sprite({1.0f, 0.4f, 0}, s);
    s = Sprite{};
    s.glow = rgba(120, 255, 120, 255), s.glowSize = 0.3f, s.whirl = 3.0f, s.hueShift = 0.3f;
    sprite({3.0f, 0.4f, 0}, s);
    s = Sprite{};
    s.blurX = 0.8f;
    sprite({-3.0f, -1.4f, 0}, s);
    s.blurX = s.blurY = 0.4f;
    sprite({-1.0f, -1.4f, 0}, s);
    s.flags = kSpriteFlipX; // smeared the same way on the screen
    sprite({1.0f, -1.4f, 0}, s);
    s.flags = 0, s.blurY = 0.0f, s.glow = rgba(255, 255, 255, 200), s.glowSize = 0.25f;
    s.rotation = {0.0f, 0.0f, 0.29552f, 0.95534f}; // 0.6 rad about z
    sprite({3.0f, -1.4f, 0}, s);
}

std::vector<UiQuad> uiQuads() {
    // a rounded panel with a stroke and a vertical gradient, and a shadow under it (UI pass over everything)
    std::vector<UiQuad> quads(2);
    UiQuad& shadow = quads[0];
    shadow.rect[0] = 24, shadow.rect[1] = 28, shadow.rect[2] = 180, shadow.rect[3] = 64;
    for (f32& r : shadow.radii) r = 14;
    shadow.color0 = rgba(0, 0, 0, 140);
    shadow.flags = kUiShadow;
    shadow.softness = 10;
    UiQuad& panel = quads[1];
    panel.rect[0] = 20, panel.rect[1] = 20, panel.rect[2] = 180, panel.rect[3] = 64;
    for (f32& r : panel.radii) r = 14;
    panel.color0 = rgba(40, 44, 60, 230);
    panel.color1 = rgba(70, 90, 160, 230);
    panel.gradient[0] = 0, panel.gradient[1] = 0, panel.gradient[2] = 0, panel.gradient[3] = 1;
    panel.flags = kUiShape | kUiLinear;
    panel.strokeColor = rgba(255, 255, 255, 200);
    panel.strokeWidth = 2;
    return quads;
}

// Every blend of a UI quad over a light and a dark box, and a slanted one through a slanted mask
std::vector<UiQuad> uiBlendQuads() {
    std::vector<UiQuad> quads;
    const auto box = [&](f32 x, f32 y, f32 w, f32 h, u32 color, u32 flags, f32 radius = 0.0f) {
        UiQuad q;
        q.rect[0] = x, q.rect[1] = y, q.rect[2] = w, q.rect[3] = h;
        for (f32& r : q.radii) r = radius;
        q.color0 = color, q.flags = flags;
        quads.push_back(q);
    };
    const auto shear = [](f32 amount) { return static_cast<u32>(static_cast<i32>(amount * 2500.0f)) << 18; };
    box(40, 150, 120, 60, 0, 4u | shear(0.4f), 12); // the mask: kind 4
    box(20, 20, 280, 50, rgba(200, 180, 140, 255), kUiShape);
    box(20, 70, 280, 50, rgba(40, 60, 110, 255), kUiShape);
    const u32 blends[] = {0, kUiInvert, kUiAdd, kUiMultiply, kUiScreen};
    for (u32 i = 0; i < 5; ++i) box(28.0f + 54.0f * static_cast<f32>(i), 30, 44, 80, rgba(230, 120, 60, 200), kUiShape | blends[i], 8);
    box(20, 140, 160, 80, rgba(90, 200, 160, 255), kUiShape | (1u << 6));
    box(200, 150, 80, 60, rgba(250, 210, 90, 255), kUiShape | shear(-0.3f), 6);
    return quads;
}

// Blurred glass over what is behind it (small, large, rounded and at the screen's edge), a blurred layer with another one in it, a layer cut by its
// clip and a mask, and a picture from the last atlas page
std::vector<UiQuad> uiBlurQuads(u32 page) {
    std::vector<UiQuad> quads;
    const auto box = [&](f32 x, f32 y, f32 w, f32 h, u32 color, u32 flags = kUiShape, f32 radius = 0.0f) -> UiQuad& {
        UiQuad q;
        q.rect[0] = x, q.rect[1] = y, q.rect[2] = w, q.rect[3] = h;
        for (f32& r : q.radii) r = radius;
        q.color0 = color, q.flags = flags;
        quads.push_back(q);
        return quads.back();
    };
    const auto blur = [&](f32 x, f32 y, f32 w, f32 h, f32 radius, u32 flags, f32 corner = 0.0f) -> UiQuad& {
        UiQuad& q = box(x, y, w, h, 0, flags, corner);
        q.color1 = 0xFFFFFFFFu, q.softness = radius;
        return q;
    };
    box(230, 150, 60, 60, 0, 4u, 30); // the mask: kind 4
    for (u32 i = 0; i < 8; ++i) box(static_cast<f32>(i) * 40.0f, 0, 20, 120, i % 2 ? rgba(230, 90, 60, 255) : rgba(60, 200, 220, 255));
    blur(10, 10, 70, 60, 4, kUiBackdrop, 12);
    blur(100, 20, 90, 80, 24, kUiBackdrop, 20);
    blur(210, -10, 130, 60, 60, kUiBackdrop);
    blur(8, 128, 104, 94, 6, kUiLayer);
    box(20, 140, 80, 70, rgba(250, 220, 80, 255), kUiShape, 10);
    blur(28, 148, 64, 54, 10, kUiLayer);
    box(44, 164, 32, 22, rgba(200, 30, 90, 255));
    blur(28, 148, 64, 54, 10, kUiLayer | kUiLayerEnd);
    blur(8, 128, 104, 94, 6, kUiLayer | kUiLayerEnd);
    blur(200, 120, 120, 110, 12, kUiLayer);
    box(220, 140, 80, 70, rgba(120, 240, 130, 255));
    UiQuad& end = blur(200, 120, 120, 110, 12, kUiLayer | kUiLayerEnd | (1u << 6));
    end.clip[0] = 200, end.clip[1] = 120, end.clip[2] = 270, end.clip[3] = 230;
    UiQuad& picture = box(140, 150, 40, 40, 0xFFFFFFFFu, kUiImage);
    picture.uv[0] = static_cast<f32>(page) + 100.0f / kUiAtlasSize, picture.uv[1] = 100.0f / kUiAtlasSize;
    picture.uv[2] = static_cast<f32>(page) + 108.0f / kUiAtlasSize, picture.uv[3] = 108.0f / kUiAtlasSize;
    return quads;
}

struct Shot {
    const char* name;
    LightingModel lighting;
    bool sprites; // the 2D front view with sprites instead of the 3D scene
    DebugView view = DebugView{}; // an editor view mode (DebugView::None is an X11 macro here) (built with MKRENDER_DEBUG_VIEWS)
    bool effects = false;         // sprites: the sprite effects instead
    bool bigParticles = false;    // 3D: large particles cutting into the floor (soft particle shots)
    bool soft = false;            // Renderer::setSoftParticles(true) with a fade distance on those particles
    bool doubleSided = false;     // 3D: quads seen from behind (kMaterialDoubleSided)
    bool clusters = false;        // Renderer::setForwardPlus: lit through the cluster lists
    u32 extraLights = 0;          // 3D: this many small lights spread over the scene besides the two main ones
    bool coarse = false;          // clusters: 256 px tiles in one depth slice (each cluster holds nearly every light), the brute force reference
    bool decals = false;          // 3D: Renderer::setDecals(true) and decals on the floor and on the red box
    f32 glowTime = -1.0f;         // 3D: a box with an animated emissive (kMaterialGlow) at this view time (seconds); negative = none
    u32 ssao = 0;                 // 3D: Renderer::setAmbientOcclusion(true), 2 = with gtao
    bool distortion = false;      // 3D: a shockwave ring and a heat haze disc (DrawList::addDistortion)
    bool shafts = false;          // 3D: Renderer::setLightShafts(true) with the sun just above the top of the view
    u32 spot = 0;                 // 3D: 1 = a spot light (cone) over the scene instead of the two point lights, 2 = the same with a cookie picture
    bool outline = false;         // 3D: Renderer::setEdgeOutline(true)
    bool contact = false;         // 3D: Renderer::setContactShadows(true)
    u32 sss = 0;                  // 3D: a skin colored ball where the glow box goes, 1 = plain, 2 = with kMaterialSubsurface, 3 = with kMaterialUnlit
    bool hatch = false;           // 3D: Renderer::setHatching(true) (with Toon lighting)
    bool sunSoft = false;         // 3D: ShadowSettings::sunSoftness 1.5 (soft sun shadow edges)
    bool taa = false;             // 3D: Renderer::setTaa(true)
    bool dof = false;             // 3D: Renderer::setDepthOfField(true, 7 m focus, 8 px)
    bool mblur = false;           // 3D: Renderer::setMotionBlur(true) with a camera that steps sideways every other frame
    bool volfog = false;          // 3D: Renderer::setVolumetricFog(true, 0.06 density)
    bool gi = false;              // 3D: Renderer::setProbeGi(true) over the scene, 16 probes per frame for 20 frames (all of them, then the bounces)
    u32 quality = 2;              // 3D: Renderer::setQualityLevel (the quality shots switch most opt-in features on and cut them down with this)
    bool canopy = false;          // 3D: a slab 2 m over the back left of the floor (probe_gi_shade: the probes under it must not see the sun on the floor around)
    u32 movers = 0;          // 3D: a yellow box that moved 1 m since the last frame (1: setPreviousTransform, 2: a skinned box with last frame's palette): TAA and motion blur must see it move on its own
    bool ssr = false;             // 3D: Renderer::setScreenSpaceReflections(true): the floor and the glossy boxes show what is on screen
    bool shadowCache = false;     // 3D: Renderer::setShadowCache(true): the same picture as lit_pbr, with atlas draws skipped
    bool water = false;           // 3D: a kMaterialWater sheet (vertex waves, detail normals, depth color, foam where the boxes and balls pierce it) over the floor
    u32 waterCase = 0;            // with water: 1 = ripples on the sheet, 2 = the camera below the sheet, looking up, 3 = a water area with planar
                                  // reflection, 4 = the same area with a current, caustics and a wet band, 5 = WaterSurfaces: a sea to the horizon
                                  // (with a box and a ball that shine by themselves, instanceEmissive)
    bool spread = false;          // sprites: glow and motion blur
    bool uiBlends = false;        // uiBlendQuads instead of the panel
    bool uiBlur = false;          // uiBlurQuads
    u32 looks = 0;                // 3D: 1 = particles with a look (ParticleLook), 2 = the plain ones drawn as looks (the same picture as lit_pbr),
                                  // 3 = two emitters of GPU particles that hit the floor and the boxes, 4 = 1 in fog
    u32 cascades = 0;             // 3D: ShadowSettings::cascades with blending and the smooth filter (0 = the default 2 without them)
    u32 sky = 0;                  // 3D: FrameParams::proceduralSky on, the camera raised to see it: 1 = a high sun, 2 = a low sun ahead
    bool physical = false;        // 3D: Renderer::setPhysicalShading(true), the metal with a clear coat
    int upscale = 0;              // 3D: drawn at 60% resolution: 1 = bilinear, 2 = edge (with TAA), 3 = temporal
    int probeBlend = 0;           // 3D: a red and a blue reflection probe, overlapping: 1 = one per object, 2 = blended
    bool area = false;             // 3D: two rectangle lights instead of the two point lights, one casting shadows
    bool vsm = false;             // 3D: Renderer::setVirtualShadows: lit_pbr with sharper sun shadows from cached pages
    u32 seeThrough = 0;           // 3D: fillSeeThrough, 1 = all of it, 2 = the same with a water sheet, 3 = only the magic look
    u32 toon = 0;                 // 3D: fillToon, 1 = shading, 2 = outlines, 3 = thin outlines, 4 = matcap, rim, hair highlight and face shadow maps
    u32 ssgi = 0;                 // 3D: a white floor, box and ball in a red and green corner (fillCorner), 2 = with Renderer::setScreenSpaceGi(true)
    u32 room = 0;                 // 3D: a closed room far from the origin, lit through one window (fillRoom), 2 = with Renderer::setDynamicGi(true)
};
constexpr Shot roomShot(const char* name, LightingModel lighting, u32 room) {
    Shot s{name, lighting, false};
    s.room = room;
    return s;
}
constexpr Shot ssgiShot(const char* name, u32 ssgi) {
    Shot s{name, LightingModel::Pbr, false};
    s.ssgi = ssgi;
    return s;
}
constexpr Shot toonShot(const char* name, LightingModel lighting, u32 toon) {
    Shot s{name, lighting, false};
    s.toon = toon;
    return s;
}
constexpr Shot seeThroughShot(const char* name, LightingModel lighting, u32 seeThrough) {
    Shot s{name, lighting, false};
    s.seeThrough = seeThrough;
    return s;
}
constexpr Shot seeThroughEffectsShot() { // the passes that draw the meshes again or read the depth: the see-through parts must not be in them
    Shot s = seeThroughShot("see_through_effects", LightingModel::Pbr, 1);
    s.taa = s.ssr = s.outline = true;
    s.ssao = 1;
    return s;
}
constexpr Shot lookShot(const char* name, u32 looks, DebugView view = DebugView{}) {
    Shot s{name, LightingModel::Pbr, false, view};
    s.looks = looks;
    s.soft = looks != 2;
    return s;
}

constexpr Shot kShots[] = {
    {"lit_pbr", LightingModel::Pbr, false},
    {"lit_toon", LightingModel::Toon, false},
    {"lit_unlit", LightingModel::Unlit, false},
    seeThroughShot("see_through", LightingModel::Pbr, 1),
    seeThroughShot("see_through_toon", LightingModel::Toon, 1),
    seeThroughShot("see_through_water", LightingModel::Pbr, 2),
    seeThroughEffectsShot(),
    seeThroughShot("magic", LightingModel::Pbr, 3),
    toonShot("toon_materials", LightingModel::Pbr, 1),
    toonShot("toon_materials_toon", LightingModel::Toon, 1), // the same picture but for the floor and the caster
    toonShot("toon_outlines", LightingModel::Pbr, 2),
    toonShot("toon_outlines_thin", LightingModel::Pbr, 3), // a pixel wide and less: lines that fade, no dots
    toonShot("toon_extras", LightingModel::Pbr, 4),
    {"surface", LightingModel::Pbr, false}, // lit_pbr with a project surface shader on the rough material (tests/surfaces)
    {"surface_vertex", LightingModel::Pbr, false}, // a surface shader with surfOffset: moved meshes and their shadows
    {"sprites", LightingModel::Unlit, true},
    {"sprite_effects", LightingModel::Unlit, true, DebugView{}, true},
    {.name = "sprite_spread", .lighting = LightingModel::Unlit, .sprites = true, .effects = true, .spread = true},
    {.name = "ui_blends", .lighting = LightingModel::Unlit, .sprites = true, .uiBlends = true},
    {.name = "ui_blur", .lighting = LightingModel::Unlit, .sprites = true, .uiBlur = true},
    {"particles_hard", LightingModel::Pbr, false, DebugView{}, false, true, false},
    {"particles_soft", LightingModel::Pbr, false, DebugView{}, false, true, true},
    lookShot("particle_looks", 1),
    lookShot("particles_as_looks", 2),
    lookShot("particle_looks_fog", 4),
    lookShot("particle_flat", 5),
    lookShot("weapon_trails", 6),
    lookShot("gpu_particles", 3),
    {"double_sided", LightingModel::Pbr, false, DebugView{}, false, false, false, true},
    {"double_sided_toon", LightingModel::Toon, false, DebugView{}, false, false, false, true},
    {"lit_clusters", LightingModel::Pbr, false, DebugView{}, false, false, false, false, true},       // = lit_pbr (two lights fit the per-object picks)
    {"lit_clusters_toon", LightingModel::Toon, false, DebugView{}, false, false, false, false, true}, // = lit_toon
    {"lit_clusters_many", LightingModel::Pbr, false, DebugView{}, false, false, false, false, true, 300},
    {"lit_clusters_200", LightingModel::Pbr, false, DebugView{}, false, false, false, false, true, 200},                // = the next shot
    {"lit_clusters_200_coarse", LightingModel::Pbr, false, DebugView{}, false, false, false, false, true, 200, true},
    {"decals", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, true},
    {"glow_pulse_high", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, 0.25f}, // sine at its top
    {"glow_pulse_low", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, 0.75f},  // and at its bottom
    {"distortion", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, true}, // the default scene bent
    {"light_shafts", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, true},
    {"spot_light", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 1},
    {"spot_cookie", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 2},
    {"spot_shadow", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 3},
    {"point_light_plain", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 4},
    {"point_shadow", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 5},
    {"point_shadow_soft", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 6},
    {"sun_shadow_soft", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, true},
    {"taa", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, true},
    {"dof", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, true},
    {"motion_blur", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, true},
    {"volumetric_fog", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, true},
    {"probe_gi", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, true},
    {"probe_gi_shade", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, true, 2, true},
    {"mover_plain", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, true},
    {"ssr", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, true},
    ssgiShot("ssgi_off", 1), ssgiShot("ssgi", 2),
    roomShot("gi_room_off", LightingModel::Pbr, 1), roomShot("gi_room", LightingModel::Pbr, 2),
    roomShot("gi_room_toon_off", LightingModel::Toon, 1), roomShot("gi_room_toon", LightingModel::Toon, 2),
    {"shadow_cache", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, true},
    {"water", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, false, true},
    {"water_ripples", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, false, true, 1},
    {"water_under", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, false, true, 2},
    {"water_reflect", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, false, true, 3},
    {"water_flow", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, false, false, false, true, 4},
    {"mover_blur", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, true, false, false, 2, false, true},
    {"skin_mover_plain", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, false, false, false, 2, false, 2},
    {"skin_mover_blur", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, false, false, false, false, true, false, false, 2, false, 2},
    {.name = "area_lights", .lighting = LightingModel::Pbr, .sprites = false, .physical = true, .area = true},
    {.name = "upscale_bilinear", .lighting = LightingModel::Pbr, .sprites = false, .upscale = 1}, // lit_pbr from 60% of the pixels
    {.name = "upscale_edge", .lighting = LightingModel::Pbr, .sprites = false, .upscale = 2},
    {.name = "upscale_temporal", .lighting = LightingModel::Pbr, .sprites = false, .upscale = 3},
    {.name = "probes_nearest", .lighting = LightingModel::Pbr, .sprites = false, .probeBlend = 1},
    {.name = "probes_blended", .lighting = LightingModel::Pbr, .sprites = false, .probeBlend = 2},
    {.name = "pbr_physical", .lighting = LightingModel::Pbr, .sprites = false, .physical = true}, // lit_pbr shaded physically, one material with a clear coat
    {.name = "skin_offsets", .lighting = LightingModel::Pbr, .sprites = false, .movers = 4}, // vertex offsets (faces, cloth): shape, light and shadow
    {.name = "skin_offsets_blur", .lighting = LightingModel::Pbr, .sprites = false, .mblur = true, .movers = 3},
    {"quality_low", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, 2, false, false, 0, false, true, 0, false, true, true, true, false, true, false, 0},
    {"quality_medium", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, 2, false, false, 0, false, true, 0, false, true, true, true, false, true, false, 1},
    {"edge_outline", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, true},
    {"contact_shadows", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, true},
    {"subsurface_off", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 1},
    {"toon_hatch", LightingModel::Toon, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 0, true},
    {"subsurface", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, false, false, false, 0, false, false, 2},
    {.name = "unlit_material", .lighting = LightingModel::Pbr, .sprites = false, .sss = 3},
    {"ssao", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, true},      // the default scene with occlusion
    {"ssao_gtao", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, 0, false, false, -1.0f, 2},      // the same with ground truth AO
    {.name = "virtual_shadows", .lighting = LightingModel::Pbr, .sprites = false, .vsm = true},
    {.name = "virtual_shadows_soft", .lighting = LightingModel::Pbr, .sprites = false, .sunSoft = true, .vsm = true},
    {.name = "sun_shadow_cascades", .lighting = LightingModel::Pbr, .sprites = false, .cascades = 4}, // 4 cascades, blended, 6×6 filter
    lookShot("view_overdraw_particles", 1, DebugView::Overdraw),
    {.name = "water_sheet", .lighting = LightingModel::Pbr, .sprites = false, .water = true, .waterCase = 5, .sky = 1},
    {.name = "sky_day", .lighting = LightingModel::Pbr, .sprites = false, .sky = 1}, // the procedural sky lights the scene
    {.name = "sky_sunset", .lighting = LightingModel::Pbr, .sprites = false, .sky = 2},
#if MKRENDER_DEBUG_VIEWS
    {"view_base_color", LightingModel::Pbr, false, DebugView::BaseColor},
    {"view_roughness", LightingModel::Pbr, false, DebugView::Roughness},
    {"view_sun_only", LightingModel::Pbr, false, DebugView::SunOnly},
    {"view_shadow_cascades", LightingModel::Pbr, false, DebugView::ShadowCascades},
    {"view_light_clusters", LightingModel::Pbr, false, DebugView::LightClusters, false, false, false, false, true, 300},
#endif
};

WaterSurfaces gWaterSurfaces;

std::vector<WaterSheet> seaSheets() {
    WaterSheet sea;
    sea.min = {-1500.0f, -3.0f, -1500.0f}, sea.max = {1500.0f, 0.6f, 1500.0f};
    sea.clearness = 1.2f, sea.waveHeight = 0.12f, sea.waveLength = 9.0f;
    return {sea};
}

constexpr Vec3 kRoom{-41.0f, 0.0f, 23.0f}; // fillRoom: away from the origin, where the probes' cells are negative too

FrameParams frameFor(const Shot& shot, std::vector<PointLight>& lights) {
    FrameParams f;
    const f32 aspect = static_cast<f32>(kWidth) / static_cast<f32>(kHeight);
    if (shot.sprites) {
        // the 2D camera: looks along +z, orthographic, 2.5 m half height
        const Vec3 eye{0, 0, -10};
        f.viewProj = lookAtLH(eye, {0, 0, 0}, {0, 1, 0}) * orthographicReversedZ(2.5f, aspect, 0.1f, 100.0f);
        f.cameraPos = eye;
        f.cameraForward = {0, 0, 1};
        f.post.bloomIntensity = 0.0f;
        f.post.toneMapping = !shot.effects; // the effects' colours as they are in the image
    } else {
        static u32 mblurCalls = 0;
        const f32 sway = shot.mblur && !shot.movers && (mblurCalls++ & 1u) ? 0.35f : 0.0f; // the camera steps 0.35 m sideways every other frame (motion blur needs motion)
        const Vec3 eye{3.8f + sway, 3.2f, -5.2f}, target{0, shot.sky ? 2.2f : 0.4f, 0};
        f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(50.0f * kPi / 180.0f, aspect, 0.1f, 200.0f);
        f.cameraPos = eye;
        f.cameraForward = normalize(target - eye);
        lights = {{{0.2f, 1.4f, -1.6f}, 4.0f, {3.0f, 1.6f, 0.6f}}, {{-2.2f, 1.0f, 1.6f}, 3.5f, {0.4f, 0.8f, 2.4f}}};
        u32 seed = 7;
        auto rnd = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<f32>(seed >> 8) / 16777216.0f;
        };
        for (u32 i = 0; i < shot.extraLights; ++i) // small colored lights over a 24 m square
            lights.push_back({{rnd() * 24.0f - 12.0f, 0.2f + rnd() * 2.3f, rnd() * 24.0f - 12.0f}, 0.8f + rnd() * 1.0f, {rnd() * 0.9f, rnd() * 0.9f, rnd() * 0.9f}});
        f.lights = lights.data();
        f.lightCount = static_cast<u32>(lights.size());
        if (shot.area) { // a wide warm panel facing down over the boxes and a tall cool one facing in from the side
            PointLight panelLight, side;
            panelLight.position = {-1.5f, 2.6f, 0.0f}, panelLight.direction = {0.0f, -1.0f, 0.0f}, panelLight.range = 7.0f;
            panelLight.color = {9.0f, 6.0f, 3.0f}, panelLight.areaWidth = 2.5f, panelLight.areaHeight = 1.0f, panelLight.castShadow = true;
            side.position = {4.0f, 1.2f, 1.0f}, side.direction = {-1.0f, -0.1f, -0.1f}, side.range = 7.0f;
            side.color = {2.0f, 4.0f, 9.0f}, side.areaWidth = 0.4f, side.areaHeight = 2.0f, side.areaRight = {0.0f, 0.0f, 1.0f};
            lights = {panelLight, side};
            f.lights = lights.data();
            f.lightCount = 2;
        }
    }
    if (shot.room) {
        const Vec3 eye = kRoom + Vec3{1.9f, 1.7f, -2.6f}, target = kRoom + Vec3{-1.2f, 1.0f, 2.0f};
        f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(75.0f * kPi / 180.0f, aspect, 0.1f, 200.0f);
        f.cameraPos = eye;
        f.cameraForward = normalize(target - eye);
        f.sunDirection = normalize(Vec3{1.0f, 0.55f, -0.15f});
        f.lights = nullptr;
        f.lightCount = 0;
    }
    if (shot.sky) {
        f.proceduralSky.enabled = true;
        f.sunDirection = shot.sky == 1 ? Vec3{0.4f, 0.8f, -0.3f} : Vec3{-0.36f, 0.07f, 0.93f}; // 2: just inside the left of the view
    }
    if (shot.shafts) f.sunDirection = normalize(Vec3{-1.5f, 3.9f, 8.0f} - Vec3{3.8f, 3.2f, -5.2f}); // right behind the top of the pillar fill() adds
    if (shot.spot) {
        // one wide spot from above the left of the view onto the boxes (the cookie index is filled in by the caller: it needs the scene's texture)
        PointLight spot;
        spot.position = {-1.2f, 3.2f, -1.8f};
        spot.range = 9.0f;
        spot.color = {80.0f, 70.0f, 50.0f};
        spot.direction = normalize(Vec3{0.6f, 0.2f, 1.0f} - spot.position);
        spot.outerAngle = 0.42f;
        spot.innerAngle = 0.25f;
        if (shot.spot == 2) spot.cookie = gCookieTexture;
        spot.castShadow = shot.spot == 3; // spot_shadow: the same light as spot_light, casting shadows
        if (shot.spot >= 4) { // point_light_plain / point_shadow: a point light above the boxes (six cube faces when it casts shadows)
            spot.position = {0.8f, 3.0f, -0.5f};
            spot.range = 10.0f;
            spot.color = {60.0f, 55.0f, 45.0f};
            spot.outerAngle = spot.innerAngle = 0.0f;
            spot.castShadow = shot.spot >= 5;
            spot.shadowSize = shot.spot == 6 ? 0.4f : 0.0f; // point_shadow_soft: a 0.4 m light (PCSS)
        }
        lights = {spot};
        f.lights = lights.data();
        f.lightCount = 1;
    }
    if (shot.waterCase == 1) {
        static const Ripple ripples[] = {{{-1.6f, 0.6f, -1.6f}, 0.5f, 1.0f}, {{1.2f, 0.6f, -2.2f}, 1.0f, 1.0f}, {{2.6f, 0.6f, 0.8f}, 0.25f, 0.6f}};
        f.ripples = ripples;
        f.rippleCount = 3;
    }
    if (shot.waterCase == 2) { // under the sheet (y = 0.6) and over the floor, looking up toward the boxes
        const Vec3 eye{2.6f, 0.15f, -3.6f}, target{0.3f, 2.1f, 0.0f};
        const f32 aspect2 = static_cast<f32>(kWidth) / static_cast<f32>(kHeight);
        f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(70.0f * kPi / 180.0f, aspect2, 0.05f, 200.0f);
        f.cameraPos = eye;
        f.cameraForward = normalize(target - eye);
        f.fogColor = {0.01f, 0.09f, 0.12f};
        f.fogDensity = 0.12f;
    }
    if (shot.waterCase == 3) { // low over the water, where reflections are strong
        const Vec3 eye{4.6f, 1.5f, -6.2f}, target{0.0f, 0.6f, 0.0f};
        const f32 aspect3 = static_cast<f32>(kWidth) / static_cast<f32>(kHeight);
        f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(60.0f * kPi / 180.0f, aspect3, 0.05f, 200.0f);
        f.cameraPos = eye;
        f.cameraForward = normalize(target - eye);
    }
    if (shot.waterCase == 5) {
        const Vec3 eye{4.6f, 2.2f, -7.5f}, target{0.0f, 1.0f, 0.0f};
        f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(60.0f * kPi / 180.0f, static_cast<f32>(kWidth) / static_cast<f32>(kHeight), 0.05f, 4000.0f);
        f.cameraPos = eye;
        f.cameraForward = normalize(target - eye);
        gWaterSurfaces.apply(0, seaSheets(), f);
    }
    if (shot.waterCase == 3 || shot.waterCase == 4) {
        static const WaterArea still{{-6.0f, -0.5f, -6.0f}, {6.0f, 0.6f, 6.0f}, {}, 0.0f, 0.0f};
        static const WaterArea moving{{-6.0f, -0.5f, -6.0f}, {6.0f, 0.6f, 6.0f}, {1.5f, 0.0f, 0.5f}, 1.0f, 0.35f};
        f.waterAreas = shot.waterCase == 3 ? &still : &moving;
        f.waterAreaCount = 1;
        f.planarReflection = shot.waterCase == 3;
        f.reflectionHeight = 0.6f;
    }
    f.debugView = shot.view;
    if (shot.looks == 4) f.fogDensity = 0.12f;
    f.time = shot.glowTime >= 0.0f ? shot.glowTime : shot.water ? 3.0f : 0.0f; // wind and anything time based stay still, except the pulse shots
    return f;
}

constexpr int kGpuParticleFrames = 40;

// A fountain in the world that bounces off what the camera sees, and a turned one that keeps to its place, stretched. frame < 0: paused
void fillGpuParticles(DrawList& list, const SceneIds& ids, int frame) {
    if (!ids.gpuParticles[0] || !ids.gpuParticles[1]) return;
    const auto curve = [](f32 (&to)[16][4], int at, f32 from, f32 end) {
        for (int i = 0; i < 16; ++i) to[i][at] = to[i][at + 1] = from + (end - from) * static_cast<f32>(i) / 15.0f;
    };
    GpuParticlesDraw d;
    d.buffer = ids.gpuParticles[0];
    GpuParticles& e = d.emitter;
    e.position = e.before = {0.0f, 2.2f, 0.5f};
    e.dt = frame < 0 ? 0.0f : 1.0f / 30.0f;
    e.births = frame < 0 ? 0 : 60;
    e.firstBirth = static_cast<u32>(frame < 0 ? 0 : frame) * 60;
    e.seed = 7;
    e.spread = 1.0f;
    e.speed = 2.5f;
    e.speedRandom = 0.5f;
    e.lifetime = 1.6f;
    e.lifetimeRandom = 0.3f;
    e.bounce = 0.5f;
    e.look = kLookAdditive;
    e.state = kGpuParticlesDepth;
    curve(e.sizeGravity, 0, 0.09f, 0.03f);
    curve(e.sizeGravity, 2, 9.0f, 9.0f);
    for (auto& c : e.color) c[0] = rgba(255, 170, 60), c[1] = rgba(255, 60, 20);
    list.addGpuParticles(d);

    d = {};
    d.buffer = ids.gpuParticles[1];
    e.position = e.before = {-2.4f, 1.6f, 0.0f};
    e.rotation[2] = -0.3827f; // turned 45 degrees to the right
    e.rotation[3] = 0.9239f;
    e.dt = frame < 0 ? 0.0f : 1.0f / 30.0f;
    e.births = frame < 0 ? 0 : 20;
    e.firstBirth = static_cast<u32>(frame < 0 ? 0 : frame) * 20;
    e.seed = 11;
    e.shape = 1.0f;
    e.radius = 0.15f;
    e.spread = 0.15f;
    e.speed = 3.0f;
    e.lifetime = 0.8f;
    e.stretch = 0.05f;
    e.noise = 6.0f;
    e.noiseSize = 0.5f;
    e.state = kGpuParticlesLocal;
    curve(e.sizeGravity, 0, 0.06f, 0.02f);
    for (int i = 0; i < 16; ++i) e.color[i][0] = e.color[i][1] = rgba(60, 200, 255, static_cast<u8>(255 - i * 16));
    list.addGpuParticles(d);
}

// Screen space GI: white things in a corner of a red and a green wall, which should color them
void fillCorner(DrawList& list, const SceneIds& ids) {
    const u32 white = rgba(225, 225, 225);
    list.add(ids.box, {{0, -0.25f, 0}, white, {}, {12, 0.5f, 12}});
    list.add(ids.box, {{-2.2f, 1.1f, 0.2f}, rgba(230, 30, 20), {}, {0.3f, 2.2f, 4.4f}});
    list.add(ids.box, {{0.2f, 1.1f, 2.4f}, rgba(30, 210, 40), {}, {4.5f, 2.2f, 0.3f}});
    list.add(ids.box, {{-1.2f, 0.5f, 0.6f}, white, axisAngle({0, 1, 0}, 0.5f), {1, 1, 1}});
    list.add(ids.ball, {{0.6f, 0.55f, 1.3f}, rgba(240, 240, 240), {}, {1.1f, 1.1f, 1.1f}});
}

// A room of 8 x 3 x 6 m with one window the sun comes in through: a red wall, a green one, a box and a ball
void fillRoom(DrawList& list, const SceneIds& ids) {
    const u32 white = rgba(225, 225, 225);
    const auto block = [&](Vec3 center, Vec3 size, u32 color) { list.add(ids.box, {kRoom + center, color, {}, size}); };
    block({0, -0.5f, 0}, {60, 1.0f, 60}, rgba(150, 170, 130)); // the ground outside
    block({0, 0.05f, 0}, {8, 0.1f, 6}, white);
    block({0, 3.1f, 0}, {8.6f, 0.2f, 6.6f}, white);
    block({-4.15f, 1.5f, 0}, {0.3f, 3, 6.6f}, rgba(220, 40, 30));
    block({0, 1.5f, 3.15f}, {8.6f, 3, 0.3f}, white);
    block({0, 1.5f, -3.15f}, {8.6f, 3, 0.3f}, white);
    block({4.15f, 0.4f, 0}, {0.3f, 0.8f, 6.6f}, rgba(40, 190, 60)); // the wall with the window
    block({4.15f, 2.75f, 0}, {0.3f, 0.5f, 6.6f}, rgba(40, 190, 60));
    block({4.15f, 1.65f, -2.3f}, {0.3f, 1.7f, 2.0f}, rgba(40, 190, 60));
    block({4.15f, 1.65f, 2.3f}, {0.3f, 1.7f, 2.0f}, rgba(40, 190, 60));
    list.add(ids.box, {kRoom + Vec3{-1.6f, 0.7f, 1.4f}, white, axisAngle({0, 1, 0}, 0.5f), {1.2f, 1.2f, 1.2f}});
    list.add(ids.ball, {kRoom + Vec3{0.6f, 0.7f, 1.9f}, rgba(240, 240, 240), {}, {1.2f, 1.2f, 1.2f}});
}

u32 gWarmUpItems = ~0u; // how many of fillSeeThrough's things to add (the warm-up before its shots)

void fillSeeThrough(DrawList& list, const SceneIds& ids, u32 kind) {
    const u32 white = rgba(255, 255, 255);
    list.add(ids.box, {{0, -0.25f, 0}, rgba(200, 200, 205), {}, {12, 0.5f, 12}, kInstanceChecker});
    if (kind == 3) {
        list.add(ids.ball, {{0.3f, 0.6f, 1.0f}, rgba(220, 90, 70), {}, {1.2f, 1.2f, 1.2f}});
        list.add(ids.magicBox, {{0.6f, 0.7f, -0.6f}, white, axisAngle({0, 1, 0}, 0.4f), {1.2f, 1.2f, 1.2f}});
        list.add(ids.magicBox, {{-1.2f, 0.5f, 0.2f}, white, {}, {0.9f, 0.9f, 0.9f}});
        return;
    }
    // Added near to far: the order on the picture must come from the distance
    const Quat toCamera = axisAngle({0, 1, 0}, -0.62f);
    const std::function<void()> items[] = {
        [&] { list.add(ids.glass, {{2.05f, 0.75f, -2.35f}, white, toCamera, {1.1f, 1.3f, 0.06f}}); }, // in front of the second head
        [&] { list.add(ids.glass, {{-0.2f, 1.1f, 1.7f}, white, toCamera, {2.4f, 2.2f, 0.06f}}); },    // behind the first
        [&] { list.addSkinned(ids.head, {{1.1f, 0.75f, -1.1f}, white, toCamera, {1.3f, 1.3f, 1.3f}}, nullptr, 0); },
        [&] { list.addSkinned(ids.head, {{-0.6f, 1.05f, 0.1f}, white, toCamera, {2.1f, 2.1f, 2.1f}}, nullptr, 0); },
        [&] { list.add(ids.ball, {{0.9f, 0.5f, 2.6f}, rgba(220, 90, 70), {}, {1.0f, 1.0f, 1.0f}}); },
        [&] { list.add(ids.maskQuad, {{-2.2f, 0.7f, -1.2f}, white, toCamera, {1.1f, 1.4f, 1.0f}}); },
        [&] { list.add(ids.portal, {{2.9f, 0.6f, 0.6f}, white, toCamera, {1.0f, 1.0f, 1.0f}}); },
        [&] { if (kind == 2) list.add(ids.water, {{0.0f, 0.6f, 0.0f}, white, {}, {12.0f, 1.0f, 12.0f}}); },
    };
    for (u32 i = 0; i < std::size(items) && i < gWarmUpItems; ++i) items[i]();
}

void fillToon(DrawList& list, const SceneIds& ids, u32 kind) {
    const u32 white = rgba(255, 255, 255);
    list.add(ids.box, {{0, -0.25f, 0}, rgba(200, 200, 205), {}, {12, 0.5f, 12}, kInstanceChecker});
    const Vec3 right = normalize(cross({0, 1, 0}, Vec3{-3.8f, 0.0f, 5.2f})), away = normalize(Vec3{-3.8f, 0.0f, 5.2f}); // across and into the picture
    const auto at = [&](f32 x, f32 y, f32 z) { return right * x + away * z + Vec3{0.0f, y, 0.0f}; };
    const Quat turn = axisAngle({0, 1, 0}, 0.15f);
    if (kind == 4) {
        // Behind: matcap, rim, masked rim from further in, hair highlight, the same strand by strand, and one on a tilted head (a joint turns it)
        const auto bone = [](const Quat& q) {
            BoneMatrix m{};
            const Vec3 axes[3] = {rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1})};
            for (int c = 0; c < 3; ++c) m.rows[0][c] = axes[c].x, m.rows[1][c] = axes[c].y, m.rows[2][c] = axes[c].z;
            return m;
        };
        const Vec3 size{1.2f, 1.2f, 1.2f};
        for (size_t i = 0; i < ids.shineBalls.size(); ++i) list.add(ids.shineBalls[i], {at(-3.2f + 1.35f * static_cast<f32>(i), 0.6f, 1.6f), white, {}, size});
        const BoneMatrix tilted = bone(axisAngle(away, 0.7f));
        list.addSkinned(ids.hairSkinned, {at(-3.2f + 1.35f * 5.0f, 0.6f, 1.6f), white, {}, size}, &tilted, 1);
        // In front: faces turned from looking left to looking right; the last one is turned by its joint as the one before it by its instance
        const auto looking = [](f32 turned) { return axisAngle({0, 1, 0}, kPi - 0.63f + turned); };
        for (int i = 0; i < 5; ++i) list.add(ids.face, {at(-2.4f + 0.96f * static_cast<f32>(i), 0.5f, -0.9f), white, looking(0.9f - 0.45f * static_cast<f32>(i)), {0.9f, 0.9f, 0.9f}});
        const BoneMatrix turned = bone(looking(-0.9f));
        list.addSkinned(ids.faceSkinned, {at(-2.4f + 0.96f * 5.0f, 0.5f, -0.9f), white, {}, {0.9f, 0.9f, 0.9f}}, &turned, 1);
        return;
    }
    if (kind == 1) { // two rows; the last of each stands in the shadow of a slab: one takes it, one doesn't
        for (size_t i = 0; i < ids.toonBalls.size(); ++i)
            list.add(ids.toonBalls[i], {at(-2.6f + 1.6f * static_cast<f32>(i % 3), 0.7f, i < 3 ? 1.9f : -0.9f), white, {}, {1.4f, 1.4f, 1.4f}});
        list.add(ids.toonBalls[0], {at(2.2f, 0.7f, 1.9f), white, {}, {1.4f, 1.4f, 1.4f}});
        list.add(ids.toonBalls[5], {at(2.2f, 0.7f, -0.9f), rgba(190, 220, 255), {}, {1.4f, 1.4f, 1.4f}}); // tinted by the instance
        list.add(ids.box, {at(2.2f, 2.4f, 0.6f), rgba(200, 200, 205), turn, {1.8f, 0.1f, 4.2f}});
        return;
    }
    if (kind == 3) { // near and far: the lines are a share of the picture, so as thin in both rows
        for (size_t i = 0; i < ids.outlineThin.size(); ++i)
            for (const f32 z : {-0.9f, 3.0f}) list.add(ids.outlineThin[i], {at(-2.1f + 1.4f * static_cast<f32>(i), 0.6f, z), white, {}, {1.1f, 1.1f, 1.1f}});
        return;
    }
    list.add(ids.outlineWorld, {at(-2.3f, 0.5f, -0.9f), white, turn, {0.8f, 0.8f, 0.8f}}); // its corners come apart
    list.add(ids.outlineSmooth, {at(-1.0f, 0.5f, -0.9f), white, turn, {0.8f, 0.8f, 0.8f}});
    list.add(ids.outlineMasked, {at(0.3f, 0.5f, -0.9f), white, {}, {0.9f, 0.9f, 0.9f}}); // no line around the top half
    list.add(ids.outlineLit, {at(1.6f, 0.7f, -0.9f), white, {}, {0.9f, 0.9f, 0.9f}});
    for (int i = 0; i < 4; ++i) list.add(ids.outlineSmooth, {at(-2.6f - 0.6f * static_cast<f32>(i), 0.5f, 1.0f + 3.0f * static_cast<f32>(i)), white, turn, {0.9f, 0.9f, 0.9f}}); // thinner farther away
    for (int i = 0; i < 4; ++i) list.add(ids.outlineScreen, {at(0.0f + 1.0f * static_cast<f32>(i), 0.5f, 1.0f + 3.0f * static_cast<f32>(i)), white, turn, {0.9f, 0.9f, 0.9f}}); // as wide at every distance
    list.addSkinned(ids.outlineSkinned, {at(2.6f, 0.45f, 0.4f), white, turn, {0.9f, 0.6f, 0.9f}}, nullptr, 0);
}

void fill(DrawList& list, const SceneIds& ids, const Shot& shot, int frame = -1) {
    if (shot.toon) fillToon(list, ids, shot.toon);
    else if (shot.seeThrough) fillSeeThrough(list, ids, shot.seeThrough);
    else if (shot.ssgi) fillCorner(list, ids);
    else if (shot.room) fillRoom(list, ids);
    else if (shot.doubleSided) fillDoubleSided(list, ids);
    else if (shot.spread) fillSpriteSpread(list, ids);
    else if (shot.effects) fillSpriteEffects(list, ids);
    else if (shot.sprites) fillSprites(list, ids);
    else if (shot.looks == 2) {
        DrawList plain;
        fill3d(plain, ids);
        fill3d(list, ids, false);
        for (const Particle& p : plain.particles()) list.addParticleLook(particleLook(p));
    } else fill3d(list, ids);
    if (shot.looks == 1 || shot.looks == 4) fillLooks(list, ids);
    if (shot.looks == 3) fillGpuParticles(list, ids, frame);
    if (shot.looks == 5) fillFlatLooks(list);
    if (shot.looks == 6) fillTrails(list);
    if (shot.movers) {
        InstanceData mover{{1.0f, 0.3f, -2.0f}, rgba(240, 200, 60), {}, {0.6f, 0.6f, 0.6f}};
        if (shot.movers == 2) { // skinned: the palette moved the box 1 m (in the mesh's units: 1 / scale) since the last frame, the instance didn't
            // Its vertices are on the last joint of a full palette, where the others flatten what they move: the whole palette has to arrive
            std::vector<BoneMatrix> now(kMaxSkinJoints, BoneMatrix{}), before;
            now.back().rows[0][0] = now.back().rows[1][1] = now.back().rows[2][2] = 1.0f;
            before = now;
            before.back().rows[0][3] = -1.0f / 0.6f;
            list.addSkinned(ids.skinLastBox, mover, now.data(), kMaxSkinJoints, before.data());
        } else if (shot.movers == 3) { // the vertices themselves moved 1 m: must look like the palette's step
            const std::vector<VertexOffset> now(ids.wedge.size()), before(ids.wedge.size(), VertexOffset{{-1.0f / 0.6f, 0.0f, 0.0f}, {}});
            list.addSkinned(ids.skinBox, mover, nullptr, 0, nullptr, now.data(), static_cast<u32>(now.size()), before.data());
        } else if (shot.movers == 4) {
            list.addSkinned(ids.skinBox, mover, nullptr, 0, nullptr, ids.wedge.data(), static_cast<u32>(ids.wedge.size()));
        } else {
            setPreviousTransform(mover, {0.0f, 0.3f, -2.0f}, {});
            list.add(ids.box, mover);
        }
    }
    if (shot.canopy) list.add(ids.box, {{-2.2f, 2.0f, -2.2f}, rgba(200, 200, 205), {}, {3.4f, 0.2f, 3.4f}});
    if (shot.shafts) list.add(ids.box, {{-1.5f, 1.8f, 8.0f}, rgba(255, 255, 255), {}, {0.25f, 2.1f, 0.25f}}); // a tall pillar the sun sits behind
    if (shot.waterCase == 5) {
        gWaterSurfaces.draw(*ids.renderer, seaSheets(), list);
        list.add(ids.box, {{2.6f, 0.9f, -2.4f}, rgba(255, 170, 60), {}, {0.5f, 0.5f, 0.5f}, instanceEmissive(0, 2.0f)});
        list.add(ids.ball, {{3.6f, 0.9f, -1.6f}, rgba(80, 160, 255), {}, {0.5f, 0.5f, 0.5f}, instanceEmissive(0, 1.0f)});
    }
    if (shot.water && shot.waterCase != 5) list.add(ids.water, {{0.0f, 0.6f, 0.0f}, rgba(255, 255, 255), {}, {12.0f, 1.0f, 12.0f}}); // the floor is the bed, the boxes and balls pierce the surface
    if (shot.sss) list.add(shot.sss == 3 ? ids.skinUnlitBall : shot.sss == 2 ? ids.skinSssBall : ids.skinBall, {{1.9f, 0.5f, -0.2f}, rgba(255, 255, 255), {}, {1.0f, 1.0f, 1.0f}});
    if (shot.glowTime >= 0.0f) list.add(ids.glowPulseBox, {{1.9f, 0.4f, -0.2f}, rgba(255, 255, 255), {}, {0.6f, 0.6f, 0.6f}});
    if (shot.distortion) {
        Distortion ring;
        ring.position = {0.4f, 0.5f, 0.2f};
        ring.radius = 1.6f;
        ring.strength = 0.05f;
        ring.thickness = 0.4f;
        list.addDistortion(ring);
        Distortion haze;
        haze.position = {-1.6f, 0.5f, 0.4f};
        haze.radius = 1.0f;
        haze.strength = 0.03f;
        haze.wobble = 0.8f;
        list.addDistortion(haze);
    }
    if (shot.decals) {
        // a floor decal (its box reaches 0.5 m up and down through the floor top at y = 0), a tinted one turned on the red box's top and its side wall
        // (the wall must stay clean: the surface faces away from the decal's y axis), and one over the ball's edge and the floor
        Decal floorMark;
        floorMark.position = {0.9f, 0.05f, 1.0f};
        floorMark.texture = ids.spriteTexture;
        floorMark.halfExtents = {1.3f, 0.5f, 1.3f};
        list.addDecal(floorMark);
        Decal boxMark;
        boxMark.position = {-1.6f, 1.0f, 0.4f};
        boxMark.texture = ids.spriteTexture;
        boxMark.rotation = axisAngle({0, 1, 0}, 0.9f);
        boxMark.halfExtents = {0.8f, 0.5f, 0.8f};
        boxMark.color = rgba(120, 255, 160, 220);
        list.addDecal(boxMark);
    }
    if (shot.bigParticles) {
        // three large discs that cut through the floor: with soft particles the cut line fades, without it stays a hard line
        std::vector<Particle> big;
        for (int i = 0; i < 3; ++i) {
            Particle p;
            p.position = {1.6f + 1.1f * static_cast<f32>(i), 0.3f, -2.6f + 0.5f * static_cast<f32>(i)};
            p.size = 2.2f;
            p.color = rgba(255, 70, 50, 235);
            p.softness = 0.1f;
            if (shot.soft) p.flags |= particleSoftFlags(0.8f);
            big.push_back(p);
        }
        list.addParticles(big.data(), big.size());
    }
}

// ---------------------------------------------------------------- images

bool readFile(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool writePng(const std::filesystem::path& path, const Image& image) {
    std::string bytes;
    stbi_write_png_to_func([](void* user, void* data, int size) { static_cast<std::string*>(user)->append(static_cast<const char*>(data), static_cast<size_t>(size)); },
                           &bytes, static_cast<int>(image.width), static_cast<int>(image.height), 4, image.rgba.data(), static_cast<int>(image.width * 4));
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return !bytes.empty() && static_cast<bool>(out);
}

bool readPng(const std::filesystem::path& path, Image& image) {
    std::string bytes;
    if (!readFile(path, bytes)) return false;
    int w = 0, h = 0, n = 0;
    u8* px = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &n, 4);
    if (!px) return false;
    image.width = static_cast<u32>(w);
    image.height = static_cast<u32>(h);
    image.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
    stbi_image_free(px);
    return true;
}

// Fraction of pixels (percent) with a color channel more than kThreshold apart; diff gets them in red over a dimmed reference
double comparePixels(const Image& golden, const Image& actual, Image& diff) {
    diff.width = golden.width;
    diff.height = golden.height;
    diff.rgba.assign(golden.rgba.size(), 255);
    size_t bad = 0;
    const size_t pixels = static_cast<size_t>(golden.width) * golden.height;
    for (size_t i = 0; i < pixels; ++i) {
        int worst = 0;
        for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(golden.rgba[i * 4 + c] - actual.rgba[i * 4 + c]));
        u8* d = &diff.rgba[i * 4];
        if (worst > kThreshold) {
            ++bad;
            d[0] = 255, d[1] = 0, d[2] = 0;
        } else {
            for (int c = 0; c < 3; ++c) d[c] = static_cast<u8>(golden.rgba[i * 4 + c] / 4);
        }
    }
    return pixels ? 100.0 * static_cast<double>(bad) / static_cast<double>(pixels) : 100.0;
}

#ifdef _WIN32
using NativeWindow = HWND;
NativeWindow makeHiddenWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MkRenderGolden";
    RegisterClassExW(&wc);
    // the client area is the back buffer size (a Vulkan swap chain takes the surface's current extent)
    RECT rect{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    return CreateWindowExW(0, wc.lpszClassName, L"mkrender_golden", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                           rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr); // never shown
}
void* windowHandle(NativeWindow window) { return window; }
void destroyWindow(NativeWindow window) { DestroyWindow(window); }
void pumpMessages(NativeWindow) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
}
#elif defined(__EMSCRIPTEN__)
// Browser: the page's canvas at the shot size (mkrender_golden.html); each frame shows in it
struct NativeWindow {
    mkrhi::WebCanvas handle;
    explicit operator bool() const { return true; }
};
NativeWindow makeHiddenWindow() {
    emscripten_set_canvas_element_size("#canvas", kWidth, kHeight);
    return {};
}
void* windowHandle(NativeWindow& window) { return &window.handle; }
void pumpMessages(NativeWindow&) {}
void destroyWindow(NativeWindow&) {}
#elif defined(__APPLE__)
// macOS: a bare CAMetalLayer at the shot size (tests/MetalLayer.h)
struct NativeWindow {
    void* layer = nullptr;
    explicit operator bool() const { return layer != nullptr; }
};
NativeWindow makeHiddenWindow() { return {mktest::makeMetalLayer(kWidth, kHeight)}; }
void* windowHandle(NativeWindow& window) { return window.layer; }
void pumpMessages(NativeWindow&) {}
void destroyWindow(NativeWindow& window) { mktest::releaseMetalLayer(window.layer); }
#else
// Linux (X11): a window that is never mapped; the Vulkan swap chain takes the surface's size, the window's size
struct NativeWindow {
    Display* display = nullptr;
    Window window = 0;
    mkrhi::XlibWindow handle;
    explicit operator bool() const { return window != 0; }
};
NativeWindow makeHiddenWindow() {
    NativeWindow result;
    result.display = XOpenDisplay(nullptr);
    if (!result.display) return result;
    const int screen = DefaultScreen(result.display);
    result.window = XCreateSimpleWindow(result.display, RootWindow(result.display, screen), 0, 0, kWidth, kHeight, 0, 0, 0);
    XFlush(result.display);
    result.handle.display = result.display;
    result.handle.window = result.window;
    return result;
}
void* windowHandle(NativeWindow& window) { return &window.handle; }
void pumpMessages(NativeWindow& window) {
    if (window.display) XFlush(window.display);
}
void destroyWindow(NativeWindow& window) {
    if (!window.display) return;
    if (window.window) XDestroyWindow(window.display, window.window);
    XCloseDisplay(window.display);
}
#endif

} // namespace

namespace {

// Large texture uploads (a whole UI atlas page, as on a game's first frame) don't take the upload ring from the frame's own data: the
// lights of that frame are still used
int checkUploadBudget(NativeWindow& window, const RendererDesc& desc) {
    Renderer renderer;
    if (!renderer.init(desc)) {
        std::printf("FAIL upload budget: init\n");
        return 1;
    }
    const std::vector<u8> page(static_cast<size_t>(kUiAtlasSize) * kUiAtlasSize * 4, 255);
    renderer.updateUiAtlas(UiAtlas::Images, 0, 0, kUiAtlasSize, kUiAtlasSize, page.data());
    const PointLight lights[3] = {};
    FrameParams frame;
    frame.lights = lights;
    frame.lightCount = 3;
    int failures = 0;
    for (int i = 0; i < 6 && !failures; ++i) { // until the page is through
        if (!renderer.beginFrame(frame)) continue;
        if (renderer.lightStats().used != 3) {
            std::printf("FAIL upload budget: frame %d used %u of 3 lights\n", i, renderer.lightStats().used);
            failures = 1;
        }
        renderer.endFrame();
    }
    renderer.waitIdle();
    renderer.shutdown();
    return failures;
}

// GPU culling (Renderer::setGpuCulling): every scene drawn the CPU way and then through the culling pass has to give the same pixels, and the
// pass has to keep exactly the instances the CPU's frustum test keeps. A renderer of its own, so nothing the shots set lingers
int checkGpuCulling(NativeWindow& window, const RendererDesc& desc) {
    Renderer renderer;
    if (!renderer.init(desc)) {
        std::printf("FAIL gpu culling: init\n");
        return 1;
    }
    if (!renderer.gpuCullingSupported()) {
        std::printf("SKIP gpu culling: not on this backend\n");
        renderer.shutdown();
        return 0;
    }
    const SceneIds ids = makeScene(renderer);
    int failures = 0;
    DrawList list;
    std::vector<PointLight> lights;
    // Thousands of instances reaching far outside the view, in buckets larger than a block of the pass and larger than the sorted ones
    const auto grid = [&ids](DrawList& l) {
        const MeshId meshes[] = {ids.box, ids.ball, ids.toonBox, ids.quadTwo, ids.metalBall, ids.outlineScreen, ids.outlineLit};
        for (int z = 0; z < 40; ++z)
            for (int x = 0; x < 40; ++x) {
                const int k = z * 40 + x;
                const f32 size = 0.3f + 0.05f * static_cast<f32>(k % 7);
                l.add(meshes[(k * 5 + k / 40) % 7], {{static_cast<f32>(x - 20) * 1.1f, 0.3f + 0.1f * static_cast<f32>(k % 4), static_cast<f32>(z - 20) * 1.1f},
                                                    rgba(90 + k % 160, 220 - k % 130, 120 + k % 90), axisAngle({0, 1, 0}, 0.1f * static_cast<f32>(k)),
                                                    {size, size * (1.0f + 0.3f * static_cast<f32>(k % 3)), size}});
            }
    };
    struct Case {
        const char* name;
        LightingModel lighting;
        u32 extraLights;
        bool big, moving, occluder; // the grid (else the usual scene); motion blur over moving instances; an occluder box (the GPU culls its meshes itself)
        bool wall = false, ssr = false, plain = false; // a big wall in front of the grid; screen space reflections; without occlusion
    };
    const Case cases[] = {{"usual scene", LightingModel::Pbr, 0, false, false, false}, {"grid", LightingModel::Pbr, 0, true, false, false},
                          {"grid with 40 lights", LightingModel::Pbr, 40, true, false, false}, {"grid toon outlines", LightingModel::Toon, 0, true, false, false},
                          {"moving instances, motion blur", LightingModel::Pbr, 0, false, true, false}, {"with an occluder", LightingModel::Pbr, 0, true, false, true},
                          {"frustum only", LightingModel::Pbr, 0, true, false, false, false, false, true}, {"grid behind a wall", LightingModel::Pbr, 40, true, false, false, true},
                          {"reflections", LightingModel::Pbr, 0, true, false, false, true, true}};
    for (const Case& c : cases) {
        const Shot shot{"gpu_culling", c.lighting, false, DebugView{}, false, false, false, false, false, c.extraLights};
        renderer.setLightingModel(c.lighting);
        renderer.setMotionBlur(c.moving, 1.0f, 20.0f);
        Image images[2];
        GpuCullStats stats[2];
        size_t total = 0, inside = 0;
        for (int gpu = 0; gpu < 2; ++gpu) {
            renderer.setGpuCulling(gpu == 1, !c.plain);
            renderer.setScreenSpaceReflections(c.ssr);
            for (int frame = 0; frame < 3; ++frame) {
                pumpMessages(window);
                list.clear();
                if (c.big) grid(list);
                else fill3d(list, ids, false);
                if (c.wall) list.add(ids.box, {{0.0f, 1.5f, 3.0f}, rgba(200, 200, 200), {}, {9.0f, 5.0f, 0.2f}});
                if (c.moving) {
                    InstanceData inst{{0.0f, 1.6f, 0.0f}, rgba(250, 210, 60), {}, {0.7f, 0.7f, 0.7f}};
                    setPreviousTransform(inst, {-0.5f, 1.6f, 0.0f}, {});
                    list.add(ids.box, inst);
                }
                if (c.occluder) list.addOccluder({{0.0f, -3.0f, 0.0f}, 0u, {}, {1, 1, 1}}); // in view, under everything: hides nothing that is drawn
                if (!renderer.beginFrame(frameFor(shot, lights))) continue;
                if (gpu && frame == 2) {
                    CullScratch cpu;
                    cullInstances(renderer, list.buckets(), list.buckets().size(), renderer.frustum(), [&](size_t mesh) { return renderer.meshBounds(static_cast<MeshId>(mesh)); }, cpu);
                    for (size_t mesh = 0; mesh < list.buckets().size(); ++mesh) total += list.buckets()[mesh].size(), inside += cpu.visible[mesh].size();
                }
                list.submit(renderer);
                renderer.beginOverlay();
                if (frame == 2) renderer.requestCapture([](const Image& image, void* user) { *static_cast<Image*>(user) = image; }, &images[gpu]);
                renderer.endFrame();
            }
            renderer.waitIdle();
            stats[gpu] = renderer.gpuCullStats();
        }
        size_t off = 0;
        for (size_t i = 0; i < images[0].rgba.size() && i < images[1].rgba.size(); ++i) off += images[0].rgba[i] != images[1].rgba[i] ? 1 : 0;
        const bool same = !images[0].rgba.empty() && images[0].rgba.size() == images[1].rgba.size() && off == 0;
        const GpuCullStats& g = stats[1];
        const bool counts = stats[0].meshes == 0 && g.meshes > 0 && g.tested == total && g.inside == inside && inside > 0 && (!c.big || inside < total) &&
                            g.drawn <= inside && (!c.plain || g.drawn == inside) && (!c.wall || g.drawn < inside);
        std::printf("%s gpu culling, %s: %zu bytes differ from the CPU path; %u meshes, %u instances tested, %u drawn, %u hidden (CPU: %zu of %zu inside)\n",
                    same && counts ? "OK  " : "FAIL", c.name, off, stats[1].meshes, stats[1].tested, stats[1].drawn, g.inside - g.drawn, inside, total);
        failures += same && counts ? 0 : 1;
    }
    renderer.shutdown();
    return failures;
}

// Dynamic GI (Renderer::setDynamicGi) over time, in the room of the gi_room shots: how soon the bounced light follows a lamp, a moved wall and a walking
// camera, compared with a picture that had all the time it wanted, and that a still scene is no longer worked on. A renderer of its own
int checkDynamicGi(NativeWindow& window, const RendererDesc& desc) {
    Renderer renderer;
    if (!renderer.init(desc)) {
        std::printf("FAIL dynamic gi: init\n");
        return 1;
    }
    const SceneIds ids = makeScene(renderer);
    if (renderer.beginFrame(FrameParams{})) renderer.endFrame();
    if (!renderer.probeGiSupported()) {
        std::printf("SKIP dynamic gi: not on this backend\n");
        renderer.shutdown();
        return 0;
    }
    DrawList list;
    std::vector<PointLight> none;
    struct World {
        bool lamp = false;
        f32 wall = 0.0f;   // how far a red wall stands in the room (0 = not there)
        Vec3 walk{};       // the camera, away from its place
    };
    u32 calls = 0; // draw calls of the last frame
    const auto run = [&](const World& w, int frames) {
        Image image;
        for (int i = 0; i < frames; ++i) {
            pumpMessages(window);
            list.clear();
            fillRoom(list, ids);
            if (w.wall > 0.0f) list.add(ids.box, {kRoom + Vec3{w.wall, 1.55f, 0.0f}, rgba(230, 30, 20), {}, {0.2f, 2.8f, 5.8f}});
            FrameParams params = frameFor(roomShot("", LightingModel::Pbr, 2), none);
            const PointLight lamp{kRoom + Vec3{-2.5f, 2.2f, -1.5f}, 6.0f, {9.0f, 6.0f, 2.5f}};
            if (w.lamp) params.lights = &lamp, params.lightCount = 1;
            const Vec3 eye = params.cameraPos + w.walk;
            params.viewProj = lookAtLH(eye, eye + params.cameraForward, {0, 1, 0}) * perspectiveReversedZ(75.0f * kPi / 180.0f, 16.0f / 9.0f, 0.1f, 200.0f);
            params.cameraPos = eye;
            if (!renderer.beginFrame(params)) continue;
            list.submit(renderer);
            renderer.beginOverlay();
            if (i + 1 == frames) renderer.requestCapture([](const Image& got, void* user) { *static_cast<Image*>(user) = got; }, &image);
            renderer.endFrame();
            calls = renderer.stats().drawCalls;
        }
        renderer.waitIdle();
        return image;
    };
    const auto forget = [&] { // the probes start from nothing
        renderer.setDynamicGi(false);
        renderer.setProbeGi(true, {0.0f, 50.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 2);
        run({}, 1);
        renderer.setProbeGi(false, {}, {1.0f, 1.0f, 1.0f});
        renderer.setDynamicGi(true);
    };
    const auto apart = [](const Image& a, const Image& b) { // mean difference in steps of 255
        f64 sum = 0.0;
        for (size_t i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) sum += std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i]));
        return a.rgba.empty() || a.rgba.size() != b.rgba.size() ? 1.0e9 : sum / (static_cast<f64>(a.rgba.size()) * 0.75);
    };
    int failures = 0;
    const auto report = [&](bool ok, const char* what, const char* text) {
        std::printf("%s dynamic gi, %s: %s\n", ok ? "OK  " : "FAIL", what, text);
        failures += ok ? 0 : 1;
    };
    char text[200];
    constexpr int kLong = 200, kSoon = 45;
    renderer.setRenderScale(0.3f); // it is the probes that count

    run({}, 3);
    const u32 plainCalls = calls;
    renderer.setDynamicGi(true);
    const Image dark = run({}, kLong);
    std::snprintf(text, sizeof(text), "%u draw calls, %u without it", calls, plainCalls);
    report(calls == plainCalls, "a still scene is left alone", text);

    const auto follow = [&](const char* what, const World& from, const World& to) {
        run(from, kLong);
        const Image first = run(to, 1), soon = run(to, kSoon - 1);
        forget();
        const Image right = run(to, kLong);
        const f64 before = apart(first, right), after = apart(soon, right);
        std::snprintf(text, sizeof(text), "%.2f steps off in the first frame, %.2f after %d frames", before, after, kSoon);
        report(before < 1.0e6 && after < 1.5 && after < before * 0.5, what, text);
        writePng(std::filesystem::current_path() / "golden" / (std::string("dynamic_gi_") + what + ".png"), soon);
        writePng(std::filesystem::current_path() / "golden" / (std::string("dynamic_gi_") + what + "_right.png"), right);
    };
    World lamp, wall, moved;
    lamp.lamp = true, wall.wall = 3.4f, moved.wall = 2.2f;
    follow("lamp on", {}, lamp);
    follow("lamp off", lamp, {});
    follow("wall moved", wall, moved);
    follow("wall gone", wall, {});

    // A walk of 9 m into the room (from outside, in front of the window), at 6 m a second
    for (int i = 90; i > 0; --i) run({false, 0.0f, Vec3{0.1f * static_cast<f32>(i), 0.0f, 0.0f}}, 1);
    const Image arrived = run({}, 2);
    const f64 off = apart(arrived, dark);
    std::snprintf(text, sizeof(text), "%.2f steps off on arrival", off);
    report(off < 1.0, "walking in", text);
    renderer.shutdown();
    return failures;
}

} // namespace

int main(int argc, char** argv) {
    const bool update = argc > 1 && std::strcmp(argv[1], "--update") == 0;
    const std::vector<std::string> only(argv + std::min(argc, update ? 2 : 1), argv + argc); // shot names: only these
    // MKRENDER_VALIDATE=1: with the validation layer (it has to be installed), and each of its errors is a failure
    std::setvbuf(stdout, nullptr, _IONBF, 0); // the lines before a lost device are still there
    static int validationErrors = 0;
    const char* validate = std::getenv("MKRENDER_VALIDATE");
    mkrhi::setLog([](mkrhi::LogLevel level, const char* text, void*) {
        if (level != mkrhi::LogLevel::Info) std::printf("[rhi] %s\n", text);
        if (level == mkrhi::LogLevel::Error || std::strstr(text, "layer unavailable")) ++validationErrors;
    });
    NativeWindow window = makeHiddenWindow();
    Renderer renderer;
    RendererDesc desc;
    desc.window = windowHandle(window);
    desc.width = kWidth;
    desc.height = kHeight;
    desc.vsync = false;
    desc.debugViews = true; // the view mode shots
    desc.debugLayer = validate && *validate == '1';
    if (!window || !renderer.init(desc)) {
        std::printf("SKIP mkrender_golden (%s): no GPU device (%s)\n", mkrhi::backendName(), window ? renderer.initError() : "no window");
        return 0;
    }
    std::printf("mkrender_golden: %s, %s, %ux%u\n", mkrhi::backendName(), renderer.adapterName(), kWidth, kHeight);
    SceneIds ids = makeScene(renderer);
    const mkrhi::ShaderCode stripesPs[kLightingModelCount] = {{g_Stripes_Pbr, sizeof(g_Stripes_Pbr)}, {g_Stripes_Toon, sizeof(g_Stripes_Toon)}, {g_Stripes_Unlit, sizeof(g_Stripes_Unlit)}};
    const u32 stripes = renderer.createSurfaceShader(stripesPs);
    if (!stripes) {
        std::printf("FAIL mkrender_golden: createSurfaceShader\n");
        return 1;
    }
    const mkrhi::ShaderCode wavesPs[kLightingModelCount] = {{g_Waves_Pbr, sizeof(g_Waves_Pbr)}, {g_Waves_Toon, sizeof(g_Waves_Toon)}, {g_Waves_Unlit, sizeof(g_Waves_Unlit)}};
    SurfaceVertexCode wavesVs;
    wavesVs.main[0] = {g_Waves_VS, sizeof(g_Waves_VS)};
    wavesVs.main[1] = {g_Waves_SkinVS, sizeof(g_Waves_SkinVS)};
    wavesVs.outline[0] = {g_Waves_OutlineVS, sizeof(g_Waves_OutlineVS)};
    wavesVs.outline[1] = {g_Waves_OutlineSkinVS, sizeof(g_Waves_OutlineSkinVS)};
    wavesVs.velocity[0] = {g_Waves_VelocityVS, sizeof(g_Waves_VelocityVS)};
    wavesVs.velocity[1] = {g_Waves_VelocitySkinVS, sizeof(g_Waves_VelocitySkinVS)};
    wavesVs.maxOffset = 0.6f;
    const u32 waves = renderer.createSurfaceShader(wavesPs, &wavesVs);
    if (!waves) {
        std::printf("FAIL mkrender_golden: createSurfaceShader with a vertex function\n");
        return 1;
    }
    gRings = renderer.createParticleShader({g_Rings_Look, sizeof(g_Rings_Look)});
    gSpriteIndex = ids.spriteTexture;
    if (!gRings) {
        std::printf("FAIL mkrender_golden: createParticleShader\n");
        return 1;
    }
    const std::vector<UiQuad> panel = uiQuads(), blends = uiBlendQuads(), blurred = uiBlurQuads(renderer.uiAtlasPages() - 1);
    std::vector<u8> checker(8 * 8 * 4, 255);
    for (u32 i = 0; i < 64; ++i)
        if ((i % 8 / 4 + i / 32) % 2) checker[i * 4] = 40, checker[i * 4 + 1] = 60;
    renderer.updateUiAtlas(UiAtlas::Images, (renderer.uiAtlasPages() - 1) * kUiAtlasSize + 100, 100, 8, 8, checker.data());
    const std::filesystem::path goldenDir = MKRENDER_GOLDEN_DIR, outDir = std::filesystem::current_path() / "golden";

    struct Captured {
        Image image;
        bool done = false;
    } captured;
    int failures = 0;
    Image cornerPlain; // ssgi_off's capture, compared with ssgi
    Image pulseHigh; // glow_pulse_high's capture, compared with glow_pulse_low
    Image sssOff;    // subsurface_off's capture, compared with subsurface
    Image skinPlain; // skin_mover_plain's capture
    Image skinBlur;   // skin_mover_blur's capture
    Image moverPlain; // mover_plain's capture, compared with mover_blur
    Image spotLit;   // spot_light's capture, compared with spot_shadow
    Image pointPlain; // point_light_plain's capture, compared with point_shadow
    Image pointHard;  // point_shadow's capture, compared with point_shadow_soft
    Image hardParticles; // particles_hard's capture, compared with particles_soft
    Image litPbr, litToon, litClusters, fine200; // lit_pbr / lit_toon / lit_clusters: the cluster shots must match the per-object picks
    // Pixels where a channel differs by more than 8 (the golden tolerance)
    auto differing = [](const Image& a, const Image& b) {
        size_t count = 0;
        for (size_t i = 0; i + 3 < a.rgba.size() && i + 3 < b.rgba.size(); i += 4) {
            int worst = 0;
            for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(static_cast<int>(a.rgba[i + c]) - static_cast<int>(b.rgba[i + c])));
            count += worst > 8 ? 1 : 0;
        }
        return count;
    };
    DrawList list;
    std::vector<PointLight> lights;
    if (renderer.beginFrame(FrameParams{})) renderer.endFrame(); // makes the scene target the *Supported questions below look at
    // Two flat colored probe cubes (RGB9E5), their boxes overlapping in the middle of the scene
    ReflectionProbe probes[2];
    for (u32 p = 0; p < 2; ++p) {
        const u32 value = (p ? 256u << 18 : 256u) | (16u << 27); // blue, red at brightness 1
        const std::vector<u32> texels(6 * (8 * 8 + 4 * 4 + 2 * 2 + 1), value);
        probes[p].id = renderer.createProbe(8, 4, texels.data());
        probes[p].position = {p ? 4.0f : -1.0f, 1.0f, 0.0f}; // the metal ball (x 1.6) is in both, nearer the blue one
        probes[p].halfExtents = {4.0f, 5.0f, 8.0f};
    }
    for (const Shot& shot : kShots) {
        if (!only.empty() && std::find(only.begin(), only.end(), shot.name) == only.end()) continue;
        if (shot.soft && !renderer.softParticlesSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.decals && !renderer.decalsSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.shafts && !renderer.lightShaftsSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.contact && !renderer.contactShadowsSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.outline && !renderer.edgeOutlineSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if ((shot.gi || shot.room == 2) && !renderer.probeGiSupported()) {
            std::printf("SKIP %s: this backend has no compute or can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.volfog && !renderer.volumetricFogSupported()) {
            std::printf("SKIP %s: this backend has no compute or can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.ssgi && !renderer.screenSpaceGiSupported()) {
            std::printf("SKIP %s: this backend has no screen space GI\n", shot.name);
            continue;
        }
        if (shot.ssr && !renderer.screenSpaceReflectionsSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.mblur && !renderer.motionBlurSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.dof && !renderer.depthOfFieldSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.taa && !renderer.taaSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
        if (shot.ssao && !renderer.ambientOcclusionSupported()) {
            std::printf("SKIP %s: this backend can't read the scene depth\n", shot.name);
            continue;
        }
#ifdef MKRHI_BACKEND_WEBGPU
        // Drawn without these on purpose there (shaders/Forward.hlsl, Renderer.cpp): the shadows of spot, point and area lights, the scene seen
        // through water, temporal upscaling, shadow pages. Compared by eye with the references
        static const char* const kReduced[] = {"spot_shadow", "point_shadow", "point_shadow_soft", "area_lights", "water", "water_ripples", "water_under",
                                               "water_reflect", "water_flow", "water_sheet", "see_through_water", "upscale_edge", "upscale_temporal", "virtual_shadows", "virtual_shadows_soft"};
        if (std::any_of(std::begin(kReduced), std::end(kReduced), [&](const char* name) { return std::strcmp(name, shot.name) == 0; })) {
            std::printf("SKIP %s: WebGPU draws it without a part\n", shot.name);
            continue;
        }
#endif
        if (shot.clusters && !renderer.forwardPlusSupported()) {
            std::printf("SKIP %s: this backend has no compute for Forward+\n", shot.name);
            continue;
        }
        renderer.setLightingModel(shot.lighting);
        renderer.setSoftParticles(shot.soft);
        renderer.setDecals(shot.decals);
        renderer.setAmbientOcclusion(shot.ssao != 0, 0.6f, 1.0f, 8, shot.ssao == 2);
        renderer.setLightShafts(shot.shafts);
        renderer.setEdgeOutline(shot.outline);
        renderer.setContactShadows(shot.contact, 0.8f, 1.0f);
        renderer.setHatching(shot.hatch);
        renderer.setPhysicalShading(shot.physical);
        renderer.setRenderScale(shot.upscale ? 0.6f : 1.0f);
        renderer.setUpscaler(shot.upscale == 2 ? Upscaler::Edge : shot.upscale == 3 ? Upscaler::Temporal : Upscaler::Bilinear);
        renderer.setProbeBlend(shot.probeBlend == 2 ? 1.5f : 0.0f);
        { // the physical shot puts a clear coat on the metal, the others have it plain
            MaterialData metal;
            metal.baseColor[0] = 0.95f, metal.baseColor[1] = 0.75f, metal.baseColor[2] = 0.35f;
            metal.metallic = 1.0f;
            metal.roughness = 0.3f;
            if (shot.physical) {
                metal.baseColor[0] = 0.6f, metal.baseColor[1] = 0.05f, metal.baseColor[2] = 0.05f;
                metal.roughness = 0.5f;
                metal.clearcoat = 1.0f;
                metal.clearcoatRoughness = 0.05f;
            }
            if (shot.probeBlend) { // a white mirror shows what the probes hold
                metal.baseColor[0] = metal.baseColor[1] = metal.baseColor[2] = 0.95f;
                metal.roughness = 0.05f;
            }
            renderer.updateMaterial(ids.metalMaterial, metal);
        }
        renderer.setMaterialSurface(ids.roughMaterial, std::strcmp(shot.name, "surface") == 0 ? stripes : std::strcmp(shot.name, "surface_vertex") == 0 ? waves : 0);
        ShadowSettings shadows = renderer.shadows();
        shadows.localSlots = shot.spot == 3 || shot.spot >= 5 || shot.area ? 6 : 0;
        shadows.sunSoftness = shot.sunSoft ? 1.5f : 0.0f;
        shadows.cascades = shot.cascades ? shot.cascades : 2;
        shadows.cascadeBlend = shot.cascades ? 0.2f : 0.0f;
        shadows.smoothFilter = shot.cascades != 0;
        renderer.setTaa(shot.taa || shot.upscale == 2);
        renderer.setDepthOfField(shot.dof, 7.0f, 8.0f, 0.1f);
        renderer.setMotionBlur(shot.mblur, 1.0f, 20.0f);
        renderer.setScreenSpaceReflections(shot.ssr);
        renderer.setScreenSpaceGi(shot.ssgi == 2);
        renderer.setShadowCache(shot.shadowCache);
        VirtualShadowSettings virtualShadows;
        virtualShadows.enabled = shot.vsm;
        renderer.setVirtualShadows(virtualShadows);
        renderer.setQualityLevel(shot.quality);
        renderer.setProbeGi(shot.gi, {0.0f, 1.5f, 0.0f}, {3.0f, 1.5f, 3.0f}, 16, 1.0f, 1.0f);
        renderer.setDynamicGi(shot.room == 2);
        renderer.setVolumetricFog(shot.volfog, 0.06f, 0.6f, 40.0f, 0.0f, 0.3f, 1.0f);
        renderer.setShadows(shadows);
        ForwardPlusSettings forwardPlus;
        forwardPlus.enabled = shot.clusters;
        if (shot.coarse) {
            forwardPlus.tilePx = 256;
            forwardPlus.slices = 1;
            forwardPlus.maxPerCluster = 256;
        }
        renderer.setForwardPlus(forwardPlus);
        if (shot.looks == 3)
            for (u32& b : ids.gpuParticles) b = renderer.createGpuParticles(4096);
        // A pipeline is compiled when it is first drawn, on GitHub's Mac inside the GPU's time limit for one frame: the see-through shots bring a
        // dozen new ones, so first draw their things one more at a time
        if (shot.seeThrough && shot.seeThrough != 3 && !shot.taa) {
            for (gWarmUpItems = 1; gWarmUpItems <= 8; ++gWarmUpItems) {
                pumpMessages(window);
                list.clear();
                fill(list, ids, shot);
                if (!renderer.beginFrame(frameFor(shot, lights))) continue;
                list.submit(renderer);
                renderer.endFrame();
                renderer.waitIdle();
            }
            gWarmUpItems = ~0u;
        }
        captured = {};
        const std::vector<UiQuad>& ui = shot.uiBlur ? blurred : shot.uiBlends ? blends : panel;
        const int frames = shot.ssgi ? 32 : shot.room == 2 ? 300 : shot.gi ? 60 : shot.looks == 3 ? kGpuParticleFrames : kFrames; // every probe has been drawn by then and its light has settled
        for (int frame = 0; frame < frames; ++frame) {
            pumpMessages(window);
            list.clear();
            fill(list, ids, shot, frame);
            FrameParams params = frameFor(shot, lights);
            if (shot.probeBlend) params.probes = probes, params.probeCount = 2;
            if (!renderer.beginFrame(params)) continue;
            list.submit(renderer);
            renderer.beginOverlay();
            renderer.drawUi(ui.data(), static_cast<u32>(ui.size()));
            if (frame + 1 == frames)
                renderer.requestCapture([](const Image& image, void* user) {
                    auto* c = static_cast<Captured*>(user);
                    c->image = image;
                    c->done = true;
                }, &captured);
            renderer.endFrame();
        }
        renderer.waitIdle();
        if (!captured.done || captured.image.width != kWidth || captured.image.height != kHeight) {
            std::printf("FAIL %s: no capture\n", shot.name);
            ++failures;
            continue;
        }
        // Pixel inspector: one more frame of the same shot, read some pixels back and compare the final color with the captured image
        // (dither and grain move with time, so a few steps of difference are fine). The HDR value must be finite and, where the
        // screen isn't black, not zero
        {
            const u32 points[][2] = {{kWidth / 2, kHeight / 2}, {kWidth / 4, kHeight / 3}, {kWidth * 3 / 4, kHeight * 2 / 3}, {10, 10}};
            bool inspected = true;
            int worst = 0;
            for (const auto& point : points) {
                if (shot.mblur) break; // the camera moves every frame: the inspector frame is not the captured one
                pumpMessages(window);
                list.clear();
                fill(list, ids, shot);
                if (!renderer.beginFrame(frameFor(shot, lights))) continue;
                list.submit(renderer);
                renderer.beginOverlay();
                renderer.drawUi(ui.data(), static_cast<u32>(ui.size()));
                renderer.inspectPixel(point[0], point[1]);
                renderer.endFrame();
                const PixelInspect& px = renderer.pixelInspect();
                const u8* want = &captured.image.rgba[(static_cast<size_t>(point[1]) * kWidth + point[0]) * 4];
                bool ok = px.valid && px.x == point[0] && px.y == point[1] && px.exposure > 0.0f;
                for (int c = 0; ok && c < 3; ++c) {
                    ok = std::isfinite(px.linear[c]) && px.linear[c] >= 0.0f;
                    worst = std::max(worst, std::abs(static_cast<int>(px.srgb[c]) - static_cast<int>(want[c])));
                }
                if (ok && worst > 0 && px.linear[0] + px.linear[1] + px.linear[2] == 0.0f && want[0] + want[1] + want[2] > 24) ok = false;
                inspected = inspected && ok;
            }
            renderer.waitIdle();
            const bool ok = inspected && worst <= 3;
            std::printf("%s %s: pixel inspector (final color within %d of the capture)\n", ok ? "OK  " : "FAIL", shot.name, worst);
            failures += ok ? 0 : 1;
        }
        if (shot.clusters) { // the last frame of the shot ran through the cluster pass
            const bool active = renderer.forwardPlusActive();
            std::printf("%s %s: lit through the clusters\n", active ? "OK  " : "FAIL", shot.name);
            failures += active ? 0 : 1;
        }
        if ((std::strcmp(shot.name, "quality_low") == 0 || std::strcmp(shot.name, "quality_medium") == 0) && !litPbr.rgba.empty()) {
            // The same scene with AO, GTAO, contact shadows, soft sun shadows, TAA, depth of field and fog all set. Low cuts every one of them: the image is lit_pbr again
            // (the half size shadow maps move a few edge pixels); Medium keeps TAA, AO (the plain estimator) and contact shadows, so it differs from lit_pbr
            const bool low = std::strcmp(shot.name, "quality_low") == 0;
            const size_t n = std::min(captured.image.rgba.size(), litPbr.rgba.size());
            size_t differ = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < n; i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 9 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const size_t pixels = n / 4;
            const bool close = differ * 64 < pixels && std::abs(sumA - sumB) < 0.01 * sumB;
            const bool ok = low ? close : (differ >= 200 && std::abs(sumA - sumB) < 0.2 * sumB);
            std::printf("%s %s: %zu pixels differ from lit_pbr, mean %+.2f%% (expected %s)\n", ok ? "OK  " : "FAIL", shot.name, differ, 100.0 * (sumA - sumB) / std::max(sumB, 1.0),
                        low ? "under 1/64 of the pixels and the mean within 1%" : "200 or more and the mean within 20%");
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "ssgi_off") == 0) cornerPlain = captured.image;
        if (std::strcmp(shot.name, "ssgi") == 0 && !cornerPlain.rgba.empty()) {
            // The same corner without it: the white things next to the walls take on their colors (red on one side, green on the other), and the picture as a whole stays
            const size_t n = std::min(captured.image.rgba.size(), cornerPlain.rgba.size());
            size_t redder = 0, greener = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < n; i += 4) {
                const u8* a = &captured.image.rgba[i];
                const u8* b = &cornerPlain.rgba[i];
                const int shift = (a[0] - b[0]) - (a[1] - b[1]); // how much more red than green it gained
                redder += shift > 5 ? 1 : 0;
                greener += shift < -5 ? 1 : 0;
                sumA += a[0] + a[1] + a[2], sumB += b[0] + b[1] + b[2];
            }
            const bool ok = redder >= 500 && greener >= 500 && std::abs(sumA - sumB) < 0.2 * sumB;
            std::printf("%s ssgi: %zu pixels turned redder, %zu greener, mean %+.2f%% (expected 500 or more of each, mean within 20%%)\n", ok ? "OK  " : "FAIL", redder, greener, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "probe_gi") == 0 && !litPbr.rgba.empty()) {
            // The lit_pbr scene with the probe volume over it: the ambient light comes from the probes (the sky seen from each point, the colored boxes and the floor as
            // they are lit), so shaded surfaces shift in color and brightness (many pixels change a little) while nothing breaks (the mean stays within 25%, no black or NaN areas)
            const size_t n = std::min(captured.image.rgba.size(), litPbr.rgba.size());
            size_t differ = 0, dark = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < n; i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 9 ? 1 : 0;
                dark += a < 12 && b >= 12 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const bool ok = differ >= 3000 && dark < n / 4 / 200 && std::abs(sumA - sumB) < 0.25 * sumB;
            std::printf("%s probe_gi: %zu pixels differ from lit_pbr, %zu went dark, mean %+.2f%% (expected 3000 or more, few dark, mean within 25%%)\n", ok ? "OK  " : "FAIL", differ, dark, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "volumetric_fog") == 0 && !litPbr.rgba.empty()) {
            // The lit_pbr scene with haze: most of the picture changes (the far floor and the sky fade toward the fog light), the near box in front changes little
            const size_t n = std::min(captured.image.rgba.size(), litPbr.rgba.size());
            size_t differ = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < n; i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 9 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const bool ok = differ >= 20000 && sumA > sumB * 0.7 && sumA < sumB * 1.5;
            std::printf("%s volumetric_fog: %zu pixels differ from lit_pbr, mean %+.2f%% (expected 20000 or more, mean within -30%% and +50%%)\n", ok ? "OK  " : "FAIL", differ, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "skin_mover_plain") == 0) skinPlain = captured.image;
        if (std::strcmp(shot.name, "skin_mover_blur") == 0 && !skinPlain.rgba.empty()) {
            // The same for a skinned box: the instance stands still, its palette moved 1 m, so the streak comes from the skin velocity pass alone
            const size_t count = differing(skinPlain, captured.image);
            const bool local = count >= 400 && count < static_cast<size_t>(kWidth) * kHeight / 12;
            std::printf("%s skin_mover_blur: %zu pixels differ from skin_mover_plain (expected 400 up to a twelfth of the image: the moving box only)\n", local ? "OK  " : "FAIL", count);
            failures += local ? 0 : 1;
        }
        if (std::strcmp(shot.name, "skin_mover_blur") == 0) skinBlur = captured.image;
        if (std::strcmp(shot.name, "skin_offsets_blur") == 0 && !skinBlur.rgba.empty()) {
            const size_t count = differing(skinBlur, captured.image);
            std::printf("%s skin_offsets_blur: %zu pixels differ from skin_mover_blur (at most 200)\n", count <= 200 ? "OK  " : "FAIL", count);
            failures += count <= 200 ? 0 : 1;
        }
        if (std::strcmp(shot.name, "mover_plain") == 0) moverPlain = captured.image;
        if (std::strcmp(shot.name, "mover_blur") == 0 && !moverPlain.rgba.empty()) {
            // The camera stands still, so only the box that carries a previous transform can be blurred: a streak along its 1 m step, and nothing else changes
            const size_t count = differing(moverPlain, captured.image);
            const bool local = count >= 400 && count < static_cast<size_t>(kWidth) * kHeight / 12;
            std::printf("%s mover_blur: %zu pixels differ from mover_plain (expected 400 up to a twelfth of the image: the moving box only)\n", local ? "OK  " : "FAIL", count);
            failures += local ? 0 : 1;
        }
        if (std::strcmp(shot.name, "motion_blur") == 0 && !litPbr.rgba.empty()) {
            // The lit_pbr scene seen from a camera that stepped sideways: the picture is smeared along the motion (many pixels change, edges soften), the average stays
            const size_t n = std::min(captured.image.rgba.size(), litPbr.rgba.size());
            size_t differ = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < n; i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 6 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const bool ok = differ >= 3000 && std::abs(sumA - sumB) < 0.05 * sumB;
            std::printf("%s motion_blur: %zu pixels differ from lit_pbr, mean %.2f%% (expected 3000 or more, mean within 5%%)\n", ok ? "OK  " : "FAIL", differ, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "dof") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr with the focus on the sphere: the near box and the far floor blur (a part of the image changes), the sphere at the focus stays
            // (its middle changes little), and the picture doesn't drift (the average stays within 3%)
            size_t differ = 0, sphereDiffer = 0, sphereTotal = 0;
            double sumA = 0.0, sumB = 0.0;
            for (u32 y = 0; y < kHeight; ++y)
                for (u32 x = 0; x < kWidth; ++x) {
                    const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
                    if (i + 3 >= captured.image.rgba.size() || i + 3 >= litPbr.rgba.size()) continue;
                    const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                    const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                    const bool changed = std::abs(a - b) > 6;
                    differ += changed ? 1 : 0;
                    if (x >= 312 && x < 328 && y >= 152 && y < 168) sphereTotal++, sphereDiffer += changed ? 1 : 0;
                    sumA += a, sumB += b;
                }
            const bool ok = differ >= 2000 && differ < captured.image.rgba.size() / 8 && sphereDiffer * 3 < sphereTotal && std::abs(sumA - sumB) < 0.03 * sumB;
            std::printf("%s dof: %zu pixels differ from lit_pbr, %zu of %zu in the sphere's middle, mean %.2f%% (expected 2000 up to an eighth, under a third at the focus, mean within 3%%)\n", ok ? "OK  " : "FAIL", differ, sphereDiffer, sphereTotal, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "shadow_cache") == 0 && !litPbr.rgba.empty()) {
            // The lit_pbr scene drawn for several frames with the cache on: the atlases are skipped after the first frame and the picture is the same as without it
            size_t differ = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4)
                differ += std::abs(captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2] - litPbr.rgba[i] - litPbr.rgba[i + 1] - litPbr.rgba[i + 2]) > 0 ? 1 : 0;
            const u32 hits = renderer.shadowCacheHits();
            const bool ok = differ < 20 && hits >= 2;
            std::printf("%s shadow_cache: %zu pixels differ from lit_pbr, %u atlas draws skipped (expected under 20 and at least 2)\n", ok ? "OK  " : "FAIL", differ, hits);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "ssr") == 0 && !litPbr.rgba.empty()) {
            // The lit_pbr scene with reflections: the floor and the shiny surfaces show their surroundings (a part of the image changes), and the average stays close
            size_t differ = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 9 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const bool ok = differ >= 300 && differ < captured.image.rgba.size() / 8 && std::abs(sumA - sumB) < 0.1 * sumB;
            std::printf("%s ssr: %zu pixels differ from lit_pbr, mean %+.2f%% (expected 300 up to an eighth of the image, mean within 10%%)\n", ok ? "OK  " : "FAIL", differ, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "taa") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr after four jittered frames: the edges get blended (some pixels differ), the picture doesn't drift (the average stays within 2%)
            // and nothing smears across the frame (under a sixteenth of the pixels differ by more than 6)
            size_t differ = 0;
            double sumA = 0.0, sumB = 0.0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 6 ? 1 : 0;
                sumA += a, sumB += b;
            }
            const bool ok = differ >= 100 && differ < captured.image.rgba.size() / 64 && std::abs(sumA - sumB) < 0.02 * sumB;
            std::printf("%s taa: %zu pixels differ from lit_pbr, mean %.2f%% (expected 100 up to a sixty-fourth of the image, mean within 2%%)\n", ok ? "OK  " : "FAIL", differ, 100.0 * (sumA - sumB) / std::max(sumB, 1.0));
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "sun_shadow_soft") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: the soft edges move some pixels in the penumbra, not most of the image
            size_t differ = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 6 ? 1 : 0;
            }
            const bool ok = differ >= 100 && differ < captured.image.rgba.size() / 16;
            std::printf("%s sun_shadow_soft: %zu pixels differ from lit_pbr (expected 100 up to a sixteenth of the image)\n", ok ? "OK  " : "FAIL", differ);
            failures += ok ? 0 : 1;
        }
        if (shot.vsm && !litPbr.rgba.empty()) {
            // The lit_pbr scene with paged shadows: edges move, the rest stays. A still view draws no page again; a caster that moves redraws some, not all
            const VirtualShadowStats still = renderer.virtualShadowStats();
            const auto frameWith = [&](f32 x, f32 cameraStep) {
                list.clear();
                fill(list, ids, shot);
                list.add(ids.box, {{x, 1.2f, 2.5f}, rgba(240, 200, 60), {}, {0.3f, 0.3f, 0.3f}});
                FrameParams params = frameFor(shot, lights);
                params.cameraPos.x += cameraStep;
                params.viewProj = lookAtLH(params.cameraPos, {cameraStep, 0.4f, 0}, {0, 1, 0}) * perspectiveReversedZ(50.0f * kPi / 180.0f, static_cast<f32>(kWidth) / kHeight, 0.1f, 200.0f);
                pumpMessages(window);
                if (!renderer.beginFrame(params)) return VirtualShadowStats{};
                list.submit(renderer);
                renderer.beginOverlay();
                renderer.endFrame();
                return renderer.virtualShadowStats();
            };
            frameWith(-1.0f, 0.0f);
            const VirtualShadowStats moved = frameWith(-0.6f, 0.0f);
            const VirtualShadowStats walked = frameWith(-0.6f, 0.5f);
            renderer.waitIdle();
            const size_t differ = differing(captured.image, litPbr);
            const bool ok = differ >= 100 && differ < captured.image.rgba.size() / 64 && still.needed > 0 && still.drawn == 0 && still.missing == 0 &&
                            moved.drawn > 0 && moved.drawn < moved.needed && walked.drawn < walked.needed;
            std::printf("%s virtual_shadows: %zu pixels differ from lit_pbr; pages drawn/needed: still %u/%u, a caster moved %u/%u, the camera moved %u/%u, missing %u, resident %u\n",
                        ok ? "OK  " : "FAIL", differ, still.drawn, still.needed, moved.drawn, moved.needed, walked.drawn, walked.needed, still.missing, walked.resident);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "sun_shadow_cascades") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: shadow edges move, the rest stays
            size_t differ = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                differ += std::abs(a - b) > 6 ? 1 : 0;
            }
            const bool ok = differ >= 100 && differ < captured.image.rgba.size() / 16;
            std::printf("%s sun_shadow_cascades: %zu pixels differ from lit_pbr (expected 100 up to a sixteenth of the image)\n", ok ? "OK  " : "FAIL", differ);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "lit_pbr") == 0) litPbr = captured.image;
        if (std::strcmp(shot.name, "lit_toon") == 0) litToon = captured.image;
        if (std::strcmp(shot.name, "lit_clusters") == 0) litClusters = captured.image;
        if ((std::strcmp(shot.name, "lit_clusters") == 0 && !litPbr.rgba.empty()) || (std::strcmp(shot.name, "lit_clusters_toon") == 0 && !litToon.rgba.empty())) {
            // The same two lights through the clusters and through the per-object picks: the images must agree
            const size_t off = differing(std::strcmp(shot.name, "lit_clusters") == 0 ? litPbr : litToon, captured.image);
            const bool same = off <= static_cast<size_t>(kWidth) * kHeight / 1000; // 0.1 %
            std::printf("%s %s: %zu pixels differ from the per-object picks (limit 0.1%%)\n", same ? "OK  " : "FAIL", shot.name, off);
            failures += same ? 0 : 1;
        }
        if (std::strcmp(shot.name, "lit_clusters_200") == 0) fine200 = captured.image;
        if (std::strcmp(shot.name, "lit_clusters_200_coarse") == 0 && !fine200.rgba.empty()) {
            // 64 px × 24 slices and one big cell per 256 px tile hold different lists but must light every pixel the same (lights outside a cell's reach add nothing)
            const size_t off = differing(fine200, captured.image);
            const bool same = off <= static_cast<size_t>(kWidth) * kHeight / 1000;
            std::printf("%s lit_clusters_200_coarse: %zu pixels differ from the fine grid (limit 0.1%%)\n", same ? "OK  " : "FAIL", off);
            failures += same ? 0 : 1;
        }
        if (std::strcmp(shot.name, "lit_clusters_many") == 0 && !litClusters.rgba.empty()) {
            const size_t off = differing(litClusters, captured.image); // 300 more lights must show
            const bool visible = off > static_cast<size_t>(kWidth) * kHeight / 20;
            std::printf("%s lit_clusters_many: %zu pixels differ from lit_clusters (expected more than 5%%)\n", visible ? "OK  " : "FAIL", off);
            failures += visible ? 0 : 1;
        }
        if (std::strcmp(shot.name, "distortion") == 0 && !litPbr.rgba.empty()) {
            const size_t count = differing(litPbr, captured.image);
            const bool changed = count >= 1000 && count < static_cast<size_t>(kWidth) * kHeight / 2;
            std::printf("%s distortion: %zu pixels differ from lit_pbr (expected 1000 up to half of the image)\n", changed ? "OK  " : "FAIL", count);
            failures += changed ? 0 : 1;
        }
        if (std::strcmp(shot.name, "contact_shadows") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: contact shadows only darken, and only near things (a small part of the image)
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                darker += a < b - 15 ? 1 : 0;
                brighter += a > b + 15 ? 1 : 0;
            }
            const bool ok = darker >= 300 && darker < static_cast<size_t>(kWidth) * kHeight / 4 && brighter < 50;
            std::printf("%s contact_shadows: %zu pixels darker, %zu brighter than lit_pbr (expected 300 up to a quarter of the image darker, almost none brighter)\n", ok ? "OK  " : "FAIL", darker, brighter);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "edge_outline") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: ink darkens the edge pixels only (a few percent of the image), and nothing gets brighter
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                darker += a < b - 30 ? 1 : 0;
                brighter += a > b + 30 ? 1 : 0;
            }
            const bool ok = darker >= 300 && darker < static_cast<size_t>(kWidth) * kHeight / 10 && brighter < 50;
            std::printf("%s edge_outline: %zu pixels darker, %zu brighter than lit_pbr (expected 300 up to a tenth of the image darker, almost none brighter)\n", ok ? "OK  " : "FAIL", darker, brighter);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "light_shafts") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr under a different sun: not comparable pixel for pixel, so only that shafts add light somewhere
            size_t brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litPbr.rgba.size(); i += 4)
                brighter += captured.image.rgba[i] > litPbr.rgba[i] + 12 ? 1 : 0;
            const bool added = brighter >= 1000;
            std::printf("%s light_shafts: %zu pixels brighter than lit_pbr (expected at least 1000)\n", added ? "OK  " : "FAIL", brighter);
            failures += added ? 0 : 1;
        }
        if (std::strcmp(shot.name, "ssao_gtao") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: GTAO only darkens (creases, contact points), and no strong frame edge bands (the border pixels only get a faint leftover)
            size_t darker = 0, brighter = 0, edge = 0;
            for (u32 y = 0; y < kHeight; ++y)
                for (u32 x = 0; x < kWidth; ++x) {
                    const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4;
                    if (i + 3 >= captured.image.rgba.size() || i + 3 >= litPbr.rgba.size()) continue;
                    const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                    const int b = litPbr.rgba[i] + litPbr.rgba[i + 1] + litPbr.rgba[i + 2];
                    darker += a < b - 6 ? 1 : 0;
                    brighter += a > b + 6 ? 1 : 0;
                    edge += (y >= kHeight - 6 || x >= kWidth - 6) && a < b - 6 ? 1 : 0;
                }
            const bool ok = darker >= 1000 && darker < static_cast<size_t>(kWidth) * kHeight / 3 && brighter < 100 && edge < 2500;
            std::printf("%s ssao_gtao: %zu pixels darker, %zu brighter than lit_pbr, %zu darker on the last 6 rows and columns (expected 1000 up to a third, almost none brighter, under 2500: a band would be about 6000)\n", ok ? "OK  " : "FAIL", darker, brighter, edge);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "ssao") == 0 && !litPbr.rgba.empty()) {
            // The same scene as lit_pbr: the occlusion changes some pixels (contact shadows), not most of the image
            const size_t count = differing(litPbr, captured.image);
            const bool changed = count >= 1000 && count < static_cast<size_t>(kWidth) * kHeight / 3;
            std::printf("%s ssao: %zu pixels differ from lit_pbr (expected 1000 up to a third of the image)\n", changed ? "OK  " : "FAIL", count);
            failures += changed ? 0 : 1;
        }
        if (std::strcmp(shot.name, "toon_hatch") == 0 && !litToon.rgba.empty()) {
            // The same scene as lit_toon: lines only darken, on the shadow steps (a part of the image)
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < litToon.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = litToon.rgba[i] + litToon.rgba[i + 1] + litToon.rgba[i + 2];
                darker += a < b - 10 ? 1 : 0;
                brighter += a > b + 20 ? 1 : 0;
            }
            const bool ok = darker >= 300 && darker < static_cast<size_t>(kWidth) * kHeight / 3 && brighter < 80;
            std::printf("%s toon_hatch: %zu pixels darker, %zu brighter than lit_toon (expected 300 up to a third of the image darker, almost none brighter)\n", ok ? "OK  " : "FAIL", darker, brighter);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "point_shadow") == 0) pointHard = captured.image;
        if (std::strcmp(shot.name, "point_shadow_soft") == 0 && !pointHard.rgba.empty() && !pointPlain.rgba.empty()) {
            // The soft edges change the penumbra only: some pixels differ from the fixed filter, and the shadow is still there
            size_t differ = 0, darker = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < pointHard.rgba.size() && i + 3 < pointPlain.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int h = pointHard.rgba[i] + pointHard.rgba[i + 1] + pointHard.rgba[i + 2];
                const int p = pointPlain.rgba[i] + pointPlain.rgba[i + 1] + pointPlain.rgba[i + 2];
                differ += std::abs(a - h) > 6 ? 1 : 0;
                darker += a < p - 20 ? 1 : 0;
            }
            const bool ok = differ >= 200 && darker >= 300;
            std::printf("%s point_shadow_soft: %zu pixels differ from point_shadow, %zu darker than point_light_plain (expected at least 200 and 300)\n", ok ? "OK  " : "FAIL", differ, darker);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "point_light_plain") == 0) pointPlain = captured.image;
        if (std::strcmp(shot.name, "point_shadow") == 0 && !pointPlain.rgba.empty()) {
            // The same point light with and without shadows (six cube faces): shadows only remove light
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < pointPlain.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = pointPlain.rgba[i] + pointPlain.rgba[i + 1] + pointPlain.rgba[i + 2];
                darker += a < b - 20 ? 1 : 0;
                brighter += a > b + 20 ? 1 : 0;
            }
            const bool ok = darker >= 300 && brighter < 100;
            std::printf("%s point_shadow: %zu pixels darker, %zu brighter than point_light_plain (expected at least 300 darker, almost none brighter)\n", ok ? "OK  " : "FAIL", darker, brighter);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "spot_light") == 0) spotLit = captured.image;
        if (std::strcmp(shot.name, "spot_shadow") == 0 && !spotLit.rgba.empty()) {
            // The same spot light with and without shadows: shadows only remove light, behind the boxes
            size_t darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < spotLit.rgba.size(); i += 4) {
                const int a = captured.image.rgba[i] + captured.image.rgba[i + 1] + captured.image.rgba[i + 2];
                const int b = spotLit.rgba[i] + spotLit.rgba[i + 1] + spotLit.rgba[i + 2];
                darker += a < b - 20 ? 1 : 0;
                brighter += a > b + 20 ? 1 : 0;
            }
            const bool ok = darker >= 300 && brighter < 100;
            std::printf("%s spot_shadow: %zu pixels darker, %zu brighter than spot_light (expected at least 300 darker, almost none brighter)\n", ok ? "OK  " : "FAIL", darker, brighter);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "subsurface_off") == 0) sssOff = captured.image;
        if (std::strcmp(shot.name, "subsurface") == 0 && !sssOff.rgba.empty()) {
            // The same ball without and with the feature: light is only added (a band around the terminator), red more than blue
            size_t brighter = 0, darker = 0;
            long redGain = 0, blueGain = 0;
            for (size_t i = 0; i + 3 < captured.image.rgba.size() && i + 3 < sssOff.rgba.size(); i += 4) {
                const int dr = captured.image.rgba[i] - sssOff.rgba[i], db = captured.image.rgba[i + 2] - sssOff.rgba[i + 2];
                brighter += dr > 6 ? 1 : 0;
                darker += dr < -6 ? 1 : 0;
                redGain += dr;
                blueGain += db;
            }
            const bool ok = brighter >= 200 && darker < 20 && redGain > blueGain * 2;
            std::printf("%s subsurface: %zu pixels brighter, %zu darker than subsurface_off, red gain %ld, blue gain %ld (expected at least 200 brighter, red gain over twice the blue)\n", ok ? "OK  " : "FAIL", brighter, darker, redGain, blueGain);
            failures += ok ? 0 : 1;
        }
        if (std::strcmp(shot.name, "glow_pulse_high") == 0) pulseHigh = captured.image;
        if (std::strcmp(shot.name, "glow_pulse_low") == 0 && !pulseHigh.rgba.empty()) {
            // Only the pulsing box changes between the two times: some pixels differ, and fewer than a tenth of the image
            const size_t count = differing(pulseHigh, captured.image);
            const bool changed = count >= 100 && count < static_cast<size_t>(kWidth) * kHeight / 10;
            std::printf("%s glow_pulse_low: %zu pixels differ from glow_pulse_high (expected 100 up to a tenth of the image)\n", changed ? "OK  " : "FAIL", count);
            failures += changed ? 0 : 1;
        }
        if (std::strcmp(shot.name, "particles_hard") == 0) hardParticles = captured.image;
        if (std::strcmp(shot.name, "particles_soft") == 0 && !hardParticles.rgba.empty()) {
            // The fade must change the picture where the discs meet the floor, and nowhere else much
            size_t differing = 0;
            for (size_t i = 0; i + 3 < hardParticles.rgba.size() && i + 3 < captured.image.rgba.size(); i += 4) {
                int worst = 0;
                for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(static_cast<int>(hardParticles.rgba[i + c]) - static_cast<int>(captured.image.rgba[i + c])));
                differing += worst > 12 ? 1 : 0;
            }
            const bool changed = differing >= 300 && differing < static_cast<size_t>(kWidth) * kHeight / 4;
            std::printf("%s particles_soft: %zu pixels differ from particles_hard (expected 300 up to a quarter of the image)\n", changed ? "OK  " : "FAIL", differing);
            failures += changed ? 0 : 1;
        }
        const std::filesystem::path golden = goldenDir / (std::string(shot.looks == 2 ? "lit_pbr" : shot.name) + ".png");
        if (update && shot.looks != 2) {
            const bool ok = writePng(golden, captured.image);
            std::printf("%s %s -> %s\n", ok ? "UPDATED" : "FAIL", shot.name, golden.string().c_str());
            failures += ok ? 0 : 1;
            continue;
        }
        Image reference, diff;
        if (!readPng(golden, reference)) {
            std::printf("FAIL %s: no reference image %s (run mkrender_golden --update)\n", shot.name, golden.string().c_str());
            writePng(outDir / (std::string(shot.name) + ".png"), captured.image);
            ++failures;
            continue;
        }
        if (reference.width != kWidth || reference.height != kHeight) {
            std::printf("FAIL %s: reference is %ux%u, expected %ux%u\n", shot.name, reference.width, reference.height, kWidth, kHeight);
            ++failures;
            continue;
        }
        const double badPercent = comparePixels(reference, captured.image, diff);
        const bool ok = badPercent <= kMaxBadPercent;
        std::printf("%s %s: %.3f%% of pixels off (limit %.1f%%)\n", ok ? "OK  " : "FAIL", shot.name, badPercent, kMaxBadPercent);
        if (!ok) {
            ++failures;
            writePng(outDir / (std::string(shot.name) + ".png"), captured.image);
            writePng(outDir / (std::string(shot.name) + "-diff.png"), diff);
        }
    }
    // Light limits and the automatic switch (no images: what the renderer reports after a few frames). lights = the two main lights + extra
    if (renderer.forwardPlusSupported()) {
        auto run = [&](u32 extra, const ForwardPlusSettings& settings) {
            const Shot shot{"light_limits", LightingModel::Pbr, false, DebugView{}, false, false, false, false, false, extra};
            renderer.setForwardPlus(settings);
            for (int frame = 0; frame < 3; ++frame) {
                pumpMessages(window);
                list.clear();
                fill(list, ids, shot);
                if (!renderer.beginFrame(frameFor(shot, lights))) continue;
                list.submit(renderer);
                renderer.endFrame();
            }
            renderer.waitIdle();
        };
        auto expect = [&](const char* what, bool active, u32 submitted, u32 used) {
            const Renderer::LightStats stats = renderer.lightStats();
            const bool ok = renderer.forwardPlusActive() == active && stats.submitted == submitted && stats.used == used;
            std::printf("%s light limits: %s (clusters %d, %u submitted, %u used; wanted %d, %u, %u)\n", ok ? "OK  " : "FAIL", what,
                        renderer.forwardPlusActive(), stats.submitted, stats.used, active, submitted, used);
            failures += ok ? 0 : 1;
        };
        renderer.setLightingModel(LightingModel::Pbr);
        ForwardPlusSettings automatic;
        automatic.automatic = true;
        automatic.autoLights = 100;
        run(10, automatic);
        expect("automatic, 12 lights stay on the per-object picks", false, 12, 12);
        run(150, automatic);
        expect("automatic, 152 lights switch to the clusters", true, 152, 152);
        run(95, automatic); // 97 lights: above 90% of the threshold, stays on
        expect("automatic, 97 lights keep the clusters (hysteresis)", true, 97, 97);
        run(80, automatic); // 82 lights: below 90 of 100
        expect("automatic, 82 lights leave the clusters", false, 82, 82);
        ForwardPlusSettings capped;
        capped.enabled = true;
        capped.maxLights = 50;
        run(100, capped);
        expect("Forward+ with maxLights 50 and 102 lights", true, 102, 50);
        run(300, ForwardPlusSettings{});
        expect("no Forward+, 302 lights stop at kMaxPointLights", false, 302, kMaxPointLights);
        ForwardPlusSettings many;
        many.enabled = true;
        many.maxLights = 4096;
        run(2000, many);
        expect("Forward+ with 2002 lights uses all of them", true, 2002, 2002);
        renderer.setForwardPlus(ForwardPlusSettings{});
    }
    if (only.empty() || std::find(only.begin(), only.end(), "views") != only.end()) {
        // Split screen (nextView): two different cameras in one frame look like each of them alone in the same part of the window, with everything on that
        // keeps something from frame to frame or is shared between the views. The part no view covers is black, the UI goes over all of it
        Shot plain{.name = "views", .lighting = LightingModel::Pbr, .sprites = false, .spot = 3};
        const u32 half = kWidth / 2, low = kHeight * 3 / 4;
        auto viewFrame = [&](u32 view, int frame) {
            FrameParams f = frameFor(plain, lights);
            const Vec3 eye = view ? Vec3{-3.4f + 0.05f * static_cast<f32>(frame), 2.4f, -4.6f} : Vec3{3.8f, 3.2f, -5.2f + 0.05f * static_cast<f32>(frame)}, target{0, 0.4f, 0};
            const u32 height = view ? low : kHeight;
            f.viewport = {static_cast<f32>(view * half), 0.0f, static_cast<f32>(half), static_cast<f32>(height)};
            f.viewProj = lookAtLH(eye, target, {0, 1, 0}) * perspectiveReversedZ(50.0f * kPi / 180.0f, static_cast<f32>(half) / static_cast<f32>(height), 0.1f, 200.0f);
            f.cameraPos = eye;
            f.cameraForward = normalize(target - eye);
            f.time = 0.0f;
            return f;
        };
        DrawList second;
        auto draw = [&](bool first, bool other, u32 level) {
            Image picture;
            renderer.setLightingModel(LightingModel::Pbr);
            ShadowSettings shadows = renderer.shadows();
            shadows.localSlots = 6;
            renderer.setShadows(shadows);
            renderer.setShadowCache(level > 0);
            renderer.setTaa(false); // from the start of the jitter, without the last picture's history
            renderer.setTaa(level > 0 && renderer.taaSupported());
            renderer.setAmbientOcclusion(level > 0 && renderer.ambientOcclusionSupported(), 0.6f, 1.0f, 8, false);
            renderer.setMotionBlur(level > 0 && renderer.motionBlurSupported(), 1.0f, 20.0f);
            for (int frame = 0; frame < 6; ++frame) {
                pumpMessages(window);
                list.clear(), second.clear();
                fill(list, ids, plain);
                fill(second, ids, plain);
                if (!renderer.beginFrame(viewFrame(first ? 0 : 1, frame))) continue;
                (first ? list : second).submit(renderer);
                if (first && other && renderer.nextView(viewFrame(1, frame))) second.submit(renderer);
                renderer.beginOverlay();
                renderer.drawUi(panel.data(), static_cast<u32>(panel.size()));
                if (frame == 5) renderer.requestCapture([](const Image& image, void* user) { *static_cast<Image*>(user) = image; }, &picture);
                renderer.endFrame();
            }
            renderer.waitIdle();
            return picture;
        };
        auto differ = [&](const Image& a, const Image& b, u32 x0, u32 x1, u32 y0, u32 y1) {
            size_t count = 0;
            if (a.rgba.size() != b.rgba.size() || a.rgba.empty()) return static_cast<size_t>(-1);
            for (u32 y = y0; y < y1; ++y)
                for (u32 x = x0; x < x1; ++x) {
                    int worst = 0;
                    for (u32 c = 0; c < 3; ++c) {
                        const size_t i = (static_cast<size_t>(y) * kWidth + x) * 4 + c;
                        worst = std::max(worst, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
                    }
                    count += worst > 3 ? 1 : 0;
                }
            return count;
        };
        for (u32 level = 0; level < 2; ++level) {
            const Image both = draw(true, true, level), left = draw(true, false, level), right = draw(false, false, level);
            const size_t a = differ(both, left, 0, half, 0, kHeight), b = differ(both, right, half, kWidth, 0, kHeight), apart = differ(left, both, half, kWidth, 0, low);
            const bool ok = a <= 20 && b <= 20 && apart > static_cast<size_t>(half) * low / 2;
            std::printf("%s views, %s: left %zu and right %zu pixels differ from the same view alone (at most 20)\n", ok ? "OK  " : "FAIL", level ? "all effects" : "plain", a, b);
            failures += ok ? 0 : 1;
            writePng(outDir / (level ? "views_effects.png" : "views.png"), both);
        }
        renderer.setTaa(false);
        renderer.setAmbientOcclusion(false);
        renderer.setMotionBlur(false);
        renderer.setShadowCache(false);
        // No more than kMaxViews, and none after the overlay
        list.clear();
        fill(list, ids, plain);
        if (renderer.beginFrame(viewFrame(0, 0))) {
            list.submit(renderer);
            u32 views = 1;
            while (views < 10 && renderer.nextView(viewFrame(views % 2, 0))) ++views;
            renderer.beginOverlay();
            const bool ok = views == kMaxViews && !renderer.nextView(viewFrame(0, 0));
            renderer.endFrame();
            std::printf("%s views: %u in one frame, none after the overlay\n", ok ? "OK  " : "FAIL", views);
            failures += ok ? 0 : 1;
        }
        renderer.waitIdle();
    }
    if (only.empty() || std::find(only.begin(), only.end(), "photo") != only.end()) {
        // Vertex offsets against the same shape made into the mesh, and a photo at twice the window's size against the window
        Shot plain{.name = "photo", .lighting = LightingModel::Pbr, .sprites = false};
        auto draw = [&](MeshId mesh, bool offsets, u32 photo, Image& window, Image& picture) {
            renderer.setLightingModel(LightingModel::Pbr);
            for (int frame = 0; frame < kFrames; ++frame) {
                list.clear();
                fill(list, ids, plain);
                const InstanceData box{{1.0f, 0.3f, -2.0f}, rgba(240, 200, 60), {}, {0.6f, 0.6f, 0.6f}};
                list.addSkinned(mesh, box, nullptr, 0, nullptr, offsets ? ids.wedge.data() : nullptr, offsets ? static_cast<u32>(ids.wedge.size()) : 0u);
                const CaptureFn keep = [](const Image& image, void* user) { *static_cast<Image*>(user) = image; };
                if (photo && frame == 2) renderer.requestPhoto(photo, keep, &picture);
                if (!renderer.beginFrame(frameFor(plain, lights))) continue;
                list.submit(renderer);
                renderer.beginOverlay();
                renderer.drawUi(panel.data(), static_cast<u32>(panel.size()));
                if (frame == 3) renderer.requestCapture(keep, &window);
                renderer.endFrame();
            }
            renderer.waitIdle();
        };
        Image baked, moved, after, none, photo;
        draw(ids.wedgeBox, false, 0, baked, none);
        draw(ids.skinBox, true, 0, moved, none);
        const size_t shape = differing(baked, moved);
        std::printf("%s vertex offsets: %zu pixels differ from the same shape in the mesh (at most 100)\n", shape <= 100 ? "OK  " : "FAIL", shape);
        failures += shape <= 100 ? 0 : 1;
        draw(ids.skinBox, true, 2, after, photo);
        const bool size = photo.width == kWidth * 2 && photo.height == kHeight * 2;
        const size_t same = differing(moved, after);
        std::printf("%s photo: %ux%u, the window after it differs in %zu pixels (wanted %ux%u, 0)\n", size && same == 0 ? "OK  " : "FAIL", photo.width, photo.height, same,
                    kWidth * 2, kHeight * 2);
        failures += size && same == 0 ? 0 : 1;
        if (size) {
            // The right half has no panel: there the photo shrunk to the window's size is the window's picture, finer
            f64 difference = 0.0;
            for (u32 y = 0; y < kHeight; ++y)
                for (u32 x = kWidth / 2; x < kWidth; ++x)
                    for (u32 c = 0; c < 3; ++c) {
                        int sum = 0;
                        for (u32 k = 0; k < 4; ++k) sum += photo.rgba[(static_cast<size_t>(y * 2 + k / 2) * kWidth * 2 + x * 2 + k % 2) * 4 + c];
                        difference += std::abs(sum / 4 - static_cast<int>(moved.rgba[(static_cast<size_t>(y) * kWidth + x) * 4 + c]));
                    }
            difference /= kHeight * (kWidth / 2) * 3.0;
            std::printf("%s photo: shrunk, %.2f levels a channel from the window on average (at most 2)\n", difference <= 2.0 ? "OK  " : "FAIL", difference);
            failures += difference <= 2.0 ? 0 : 1;
            writePng(outDir / "photo.png", photo);
        }
    }
#ifdef MKRHI_BACKEND_WEBGPU
    const bool hdrOutput = false; // no HDR window there
#else
    const bool hdrOutput = true;
#endif
    if (hdrOutput && (only.empty() || std::find(only.begin(), only.end(), "hdr") != only.end())) {
        // HDR output, simulated (the HDR10 values land in the 8-bit window): what the display gets, and the ordinary picture a screenshot still is
        Shot plain{.name = "hdr", .lighting = LightingModel::Pbr, .sprites = false};
        std::vector<UiQuad> hud = panel;
        UiQuad white{};
        white.rect[0] = static_cast<f32>(kWidth - 60), white.rect[1] = 10.0f, white.rect[2] = white.rect[3] = 50.0f;
        white.clip[2] = static_cast<f32>(kWidth), white.clip[3] = static_cast<f32>(kHeight);
        white.color0 = rgba(255, 255, 255);
        hud.push_back(white);
        UiQuad frosted = white; // reads the canvas back
        frosted.rect[0] = 200.0f, frosted.rect[1] = 100.0f, frosted.rect[2] = 120.0f, frosted.rect[3] = 80.0f;
        frosted.flags = kUiBackdrop, frosted.softness = 12.0f, frosted.color1 = rgba(255, 255, 255);
        hud.push_back(frosted);
        const CaptureFn keep = [](const Image& image, void* user) { *static_cast<Image*>(user) = image; };
        auto draw = [&](Image& picture, bool codes) {
            for (int frame = 0; frame < kFrames; ++frame) {
                pumpMessages(window);
                list.clear();
                fill(list, ids, plain);
                if (frame == kFrames - 1) codes ? renderer.requestDisplayCapture(keep, &picture) : renderer.requestCapture(keep, &picture);
                FrameParams f = frameFor(plain, lights);
                f.post.exposure += 1.5f; // some of it reaches white
                if (!renderer.beginFrame(f)) continue;
                list.submit(renderer);
                renderer.beginOverlay();
                renderer.drawUi(hud.data(), static_cast<u32>(hud.size()));
                renderer.endFrame();
            }
            renderer.waitIdle();
        };
        auto at = [&](const Image& image, u32 x, u32 y, u32 c) { return static_cast<int>(image.rgba[(static_cast<size_t>(y) * kWidth + x) * 4 + c]); };
        auto pq = [](f64 nits) {
            const f64 y = std::pow(nits / 10000.0, 0.1593017578125);
            return 255.0 * std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
        };
        auto check = [&](bool ok, const char* what, f64 got) {
            std::printf("%s hdr: %s (%.2f)\n", ok ? "OK  " : "FAIL", what, got);
            failures += ok ? 0 : 1;
        };
        Image sdr, codes, dimUi, shot, after;
        draw(sdr, false);
        HdrOutput hdr;
        hdr.on = hdr.simulate = true;
        hdr.paperWhite = 200.0f, hdr.peak = 1000.0f;
        renderer.setHdrOutput(hdr);
        draw(codes, true);
        check(renderer.hdrActive(), "active", renderer.hdrActive());
        draw(shot, false);
        hdr.uiWhite = 100.0f;
        renderer.setHdrOutput(hdr);
        draw(dimUi, true);
        renderer.setHdrOutput({});
        draw(after, false);
        check(!renderer.hdrActive(), "off again", renderer.hdrActive());
        if (sdr.rgba.empty() || codes.rgba.size() != sdr.rgba.size() || shot.rgba.size() != sdr.rgba.size() || dimUi.rgba.size() != sdr.rgba.size()) {
            check(false, "a picture is missing", 0);
        } else {
            const u32 wx = kWidth - 35, wy = 35;
            check(std::abs(at(codes, wx, wy, 1) - pq(200.0)) <= 1.0, "white of the UI is 200 nits", at(codes, wx, wy, 1));
            check(std::abs(at(dimUi, wx, wy, 1) - pq(100.0)) <= 1.0, "and 100 with its own brightness", at(dimUi, wx, wy, 1));
            check(at(dimUi, kWidth / 2, kHeight - 20, 1) == at(codes, kWidth / 2, kHeight - 20, 1), "which leaves the picture alone", at(codes, kWidth / 2, kHeight - 20, 1));
            // Below half of white the display shows exactly the ordinary picture's light; above, more of it, up to the peak
            f64 worst = 0.0;
            int brightest = 0;
            size_t dark = 0, over = 0;
            const f64 m2020[3][3] = {{0.627404, 0.329283, 0.043313}, {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595}};
            for (u32 y = 0; y < kHeight; ++y)
                for (u32 x = kWidth / 2; x < kWidth; ++x) {
                    f64 linear[3];
                    for (u32 c = 0; c < 3; ++c) {
                        const f64 v = at(sdr, x, y, c) / 255.0;
                        linear[c] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
                        brightest = std::max(brightest, at(codes, x, y, c));
                    }
                    over += at(codes, x, y, 1) > static_cast<int>(pq(200.0)) + 2 ? 1 : 0;
                    const f64 most = std::max({linear[0], linear[1], linear[2]});
                    if (most > 0.45 || std::min({linear[0], linear[1], linear[2]}) < 0.02) continue; // 8-bit steps are coarse in the dark
                    ++dark;
                    for (u32 c = 0; c < 3; ++c)
                        worst = std::max(worst, std::abs(at(codes, x, y, c) - pq(200.0 * (m2020[c][0] * linear[0] + m2020[c][1] * linear[1] + m2020[c][2] * linear[2]))));
                }
            check(dark > 1000 && worst <= 2.0, "what is not bright is as bright as in SDR, codes apart", worst);
            check(over > 100 && brightest <= static_cast<int>(pq(1000.0)) + 1, "highlights are over white and under the peak, brightest code", brightest);
            int apart = 0;
            for (size_t i = 0; i < sdr.rgba.size(); ++i) apart = std::max(apart, std::abs(static_cast<int>(sdr.rgba[i]) - static_cast<int>(shot.rgba[i])));
            check(apart <= 2, "a screenshot is the ordinary picture, levels apart", apart);
            check(differing(sdr, after) == 0, "and so is the window afterwards, pixels apart", static_cast<f64>(differing(sdr, after)));
        }
        writePng(outDir / "hdr_codes.png", codes), writePng(outDir / "hdr_sdr.png", sdr);
    }
    if (only.empty() || std::find(only.begin(), only.end(), "neutral") != only.end()) {
        // The neutral curve, without reference images: against the same picture with tone mapping off
        Shot toon{.name = "neutral", .lighting = LightingModel::Toon, .sprites = false};
        const CaptureFn keep = [](const Image& image, void* user) { *static_cast<Image*>(user) = image; };
        renderer.setLightingModel(LightingModel::Toon);
        PostOptions quiet;
        quiet.antiAliasing = false;
        auto draw = [&](bool tone, f32 bloom, const PostOptions& options, bool codes = false) {
            Image picture;
            renderer.setPostOptions(options);
            for (int frame = 0; frame < kFrames; ++frame) {
                pumpMessages(window);
                list.clear();
                fill(list, ids, toon);
                if (frame == kFrames - 1) codes ? renderer.requestDisplayCapture(keep, &picture) : renderer.requestCapture(keep, &picture);
                FrameParams f = frameFor(toon, lights);
                f.post.toneMapping = tone;
                f.post.neutral = true; // means nothing without tone mapping
                f.post.bloomIntensity = bloom;
                f.post.bloomThreshold = 1.5f;
                if (!renderer.beginFrame(f)) continue;
                list.submit(renderer);
                renderer.beginOverlay();
                renderer.endFrame();
            }
            renderer.waitIdle();
            picture.rgba.resize(static_cast<size_t>(kWidth) * kHeight * 4);
            return picture;
        };
        auto check = [&](bool ok, const char* what, f64 got) {
            std::printf("%s neutral: %s (%.2f)\n", ok ? "OK  " : "FAIL", what, got);
            failures += ok ? 0 : 1;
        };
        auto brightest = [](const Image& image, size_t i) { return std::max({image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]}); };
        // The largest difference where `off` is under white, and how many pixels are over it
        auto apart = [&](const Image& off, const Image& other, size_t& over) {
            int worst = 0;
            over = 0;
            for (size_t i = 0; i < off.rgba.size(); i += 4) {
                if (brightest(off, i) == 255) {
                    ++over;
                    continue;
                }
                for (size_t c = 0; c < 3; ++c) worst = std::max(worst, std::abs(static_cast<int>(off.rgba[i + c]) - static_cast<int>(other.rgba[i + c])));
            }
            return worst;
        };
        size_t over = 0;
        const Image off = draw(false, 0.25f, quiet), neutral = draw(true, 0.0f, quiet);
        check(apart(off, neutral, over) <= 1, "up to white the colors are those without tone mapping, levels apart", apart(off, neutral, over));
        check(over >= 100 && over < off.rgba.size() / 8, "pixels over white", static_cast<f64>(over));
        PostOptions options = quiet;
        options.antiAliasing = true;
        const size_t smoothed = differing(neutral, draw(true, 0.0f, options));
        check(smoothed >= 50 && smoothed < off.rgba.size() / 16, "FXAA touches edges only, pixels", static_cast<f64>(smoothed));
        options = quiet;
        options.brightness = 0.5f;
        const Image dark = draw(true, 0.0f, options);
        size_t brighter = 0, darker = 0;
        for (size_t i = 0; i < dark.rgba.size(); i += 4) brighter += brightest(dark, i) > brightest(neutral, i), darker += brightest(dark, i) < brightest(neutral, i);
        check(brighter == 0 && darker > off.rgba.size() / 8, "half the brightness darkens, pixels", static_cast<f64>(darker));
        options = quiet;
        options.colorBlind = ColorBlindMode::Deuteranopia;
        check(differing(neutral, draw(true, 0.0f, options)) > 1000, "the color blindness filter works, pixels", static_cast<f64>(differing(neutral, draw(true, 0.0f, options))));
        check(differing(neutral, draw(true, 1.0f, quiet)) > 100, "bloom works, pixels", static_cast<f64>(differing(neutral, draw(true, 1.0f, quiet))));
        if (hdrOutput) {
            auto pq = [](f64 nits) {
                const f64 y = std::pow(nits / 10000.0, 0.1593017578125);
                return 255.0 * std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
            };
            HdrOutput hdr;
            hdr.on = hdr.simulate = true;
            hdr.paperWhite = 200.0f, hdr.peak = 1000.0f;
            renderer.setHdrOutput(hdr);
            const Image codes = draw(true, 0.0f, quiet, true);
            renderer.setHdrOutput({});
            int under = 0, top = 0;
            for (size_t i = 0; i < codes.rgba.size(); i += 4) {
                int& most = brightest(off, i) == 255 ? top : under;
                most = std::max<int>(most, brightest(codes, i));
            }
            check(under <= static_cast<int>(pq(200.0)) + 1, "HDR: what is under white stays under paper white, brightest code", under);
            check(top > static_cast<int>(pq(200.0)) + 2 && top <= static_cast<int>(pq(1000.0)) + 1, "HDR: light over white goes above it, brightest code", top);
        }
        renderer.setPostOptions({});
        writePng(outDir / "neutral.png", neutral), writePng(outDir / "neutral_off.png", off);
    }
    if ((only.empty() || std::find(only.begin(), only.end(), "exposure") != only.end()) && renderer.autoExposureSupported()) {
        // Automatic exposure, without reference images: what it does to the picture's mean level
        Shot plain{.name = "exposure", .lighting = LightingModel::Pbr, .sprites = false};
        const CaptureFn keep = [](const Image& image, void* user) { *static_cast<Image*>(user) = image; };
        renderer.setLightingModel(LightingModel::Pbr);
        f32 time = 0.0f;
        // frames of the usual scene with the lights times `light`, `step` seconds apart; the mean green level of the last one
        auto draw = [&](bool automatic, f32 light, int frames, f32 step, bool fresh = false) {
            Image picture;
            if (fresh) { // a frame without it: the next one starts at its target
                list.clear();
                fill(list, ids, plain);
                if (renderer.beginFrame(frameFor(plain, lights))) {
                    list.submit(renderer);
                    renderer.endFrame();
                }
            }
            for (int frame = 0; frame < frames; ++frame) {
                pumpMessages(window);
                list.clear();
                fill(list, ids, plain);
                if (frame == frames - 1) renderer.requestCapture(keep, &picture);
                FrameParams f = frameFor(plain, lights);
                f.sunColor = f.sunColor * light, f.skyColor = f.skyColor * light, f.groundColor = f.groundColor * light, f.fogColor = f.fogColor * light;
                f.lightCount = 0;
                f.post.autoExposure = automatic;
                f.post.autoExposureMin = -6.0f, f.post.autoExposureMax = 6.0f;
                f.time = time += step;
                if (!renderer.beginFrame(f)) continue;
                list.submit(renderer);
                renderer.endFrame();
            }
            renderer.waitIdle();
            f64 sum = 0.0;
            for (size_t i = 1; i < picture.rgba.size(); i += 4) sum += picture.rgba[i];
            if (!picture.rgba.empty()) writePng(outDir / (std::string("exposure_") + (automatic ? "auto_" : "manual_") + std::to_string(static_cast<int>(light * 10.0f)) + ".png"), picture);
            return picture.rgba.empty() ? -1.0 : sum / static_cast<f64>(picture.rgba.size() / 4);
        };
        auto check = [&](bool ok, const char* what, f64 got, f64 want) {
            std::printf("%s exposure: %s (%.2f, %.2f)\n", ok ? "OK  " : "FAIL", what, got, want);
            failures += ok ? 0 : 1;
        };
        const f64 usual = draw(false, 1.0f, 2, 0.1f), dim = draw(false, 0.1f, 2, 0.1f), strong = draw(false, 8.0f, 2, 0.1f);
        const f64 autoUsual = draw(true, 1.0f, 3, 0.1f, true), autoDim = draw(true, 0.1f, 3, 0.1f, true), autoStrong = draw(true, 8.0f, 3, 0.1f, true);
        check(autoDim > dim + 20.0, "a dim scene is brightened, level with and without", autoDim, dim);
        check(autoStrong < strong - 20.0, "a bright one darkened", autoStrong, strong);
        check(std::abs(autoDim - autoStrong) < 12.0 && std::abs(autoDim - autoUsual) < 12.0, "and both end up like the usual one", autoDim, autoStrong);
        // Over time: from the bright scene's exposure into the dim one
        draw(true, 8.0f, 3, 0.1f, true);
        const f64 first = draw(true, 0.1f, 1, 0.1f), later = draw(true, 0.1f, 10, 0.1f), settled = draw(true, 0.1f, 8, 1.0f);
        check(first < later - 3.0 && later < settled - 3.0, "going into the dark it takes a while: just in, a second later", first, later);
        check(std::abs(settled - autoDim) < 3.0, "and settles where it would have started", settled, autoDim);
        draw(true, 8.0f, 3, 0.1f, true);
        const f64 frozen = draw(true, 0.1f, 6, 0.0f);
        check(frozen < first + 1.0, "it holds while the time stands still", frozen, first);
        const f64 off = draw(false, 1.0f, 2, 0.1f);
        check(std::abs(off - usual) < 0.5, "off again, the picture is the usual one", off, usual);
    }
    renderer.shutdown();
    if (only.empty() || std::find(only.begin(), only.end(), "upload_budget") != only.end()) failures += checkUploadBudget(window, desc);
    if (only.empty() || std::find(only.begin(), only.end(), "gpu_culling") != only.end()) failures += checkGpuCulling(window, desc);
    if (only.empty() || std::find(only.begin(), only.end(), "dynamic_gi") != only.end()) failures += checkDynamicGi(window, desc);
    destroyWindow(window);
    if (desc.debugLayer) std::printf("validation layer: %d errors\n", validationErrors);
    if (desc.debugLayer) failures += validationErrors;
    std::printf("%s: %d shots, %d failures%s\n", failures ? "FAIL" : "OK", static_cast<int>(sizeof(kShots) / sizeof(kShots[0])), failures,
                failures && !update ? (" (images in " + outDir.string() + ")").c_str() : "");
    return failures ? 1 : 0;
}
