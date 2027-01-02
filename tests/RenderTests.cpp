// MkRender tests without an engine. GPU checks only report when there's no GPU (CI machines without one still pass).
#include "mkrender/Bake.h"
#include "mkrender/Terrain.h"
#include "mkrhi/BcDecode.h"
#include "mkrhi/Rhi.h"
#if MKRENDER_TESTS_RENDERER
#include "mkrender/DrawList.h"
#include "mkrender/Renderer.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0, checks = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", what);
    }
}

void testFormats() {
    using mkrhi::Format;
    check(mkrhi::textureMipBytes(Format::Rgba8Unorm, 4, 2) == 32, "rgba8 mip bytes");
    check(mkrhi::textureMipBytes(Format::R8Unorm, 3, 3) == 9, "r8 mip bytes");
    check(mkrhi::textureMipBytes(Format::Bc7Srgb, 5, 4) == 32, "bc7 rounds up to 4x4 blocks");
    check(mkrhi::textureMipBytes(Format::Bc5Unorm, 1, 1) == 16, "bc5 one block");
    check(mkrhi::isBlockCompressed(Format::Bc7Unorm) && !mkrhi::isBlockCompressed(Format::Rgb9e5), "block compressed formats");
}

std::string g_lastLog;
void captureLog(mkrhi::LogLevel, const char* message, void* user) {
    g_lastLog = message;
    ++*static_cast<int*>(user);
}

void testGpu() {
    int logs = 0;
    mkrhi::setLog(&captureLog, &logs);
    const char* backend = mkrhi::backendName();
    check(std::strcmp(backend, "dx12") == 0 || std::strcmp(backend, "vulkan") == 0 || std::strcmp(backend, "webgpu") == 0, "backend name");
    // DX12 judges the feature fields; Vulkan records what's missing in GpuInfo::unsupported while querying
    mkrhi::GpuInfo none;
    if (std::strcmp(backend, "dx12") == 0) check(!mkrhi::gpuMinimumError(none).empty(), "an empty GpuInfo is below the minimum spec");
    none.unsupported = "missing feature";
    check(!mkrhi::gpuMinimumError(none).empty(), "a GpuInfo with a missing feature is below the minimum spec");
    mkrhi::GpuInfo gpu;
    std::string error;
    if (mkrhi::queryGpu(gpu, &error)) {
        check(!gpu.adapter.empty() && !gpu.api.empty(), "queryGpu fills adapter and api");
        const std::string why = mkrhi::gpuMinimumError(gpu);
        std::printf("GPU (%s): %s, %s%s%s\n", backend, gpu.adapter.c_str(), gpu.api.c_str(), why.empty() ? "" : " - below minimum: ", why.c_str());
    } else {
        std::printf("GPU (%s): none (%s)\n", backend, error.c_str());
    }
    mkrhi::setLog(nullptr);
}

// mkbake: values the engine's tests check too, plus the file round trips the engine and the scene editor share
// The procedural sky's math (no GPU): its colors at different sun heights
void testSky() {
    using namespace mkrender;
    const ProceduralSky sky{.enabled = true};
    const Vec3 sunColor{1.0f, 0.95f, 0.85f}, ground{0.2f, 0.17f, 0.14f};
    const Vec3 noon{0.0f, 0.7f, 0.7f}, low{0.0f, 0.03f, 1.0f}, night{0.0f, -0.6f, 0.8f};
    const auto at = [&](Vec3 sun, Vec3 d) { return proceduralSkyColor(sky, sun, sunColor, ground, d); };
    const Vec3 zenith = at(noon, {0, 1, 0});
    check(zenith.z > zenith.y && zenith.y > zenith.x && zenith.z > 0.2f && zenith.z < 1.0f, "sky: a blue zenith at noon");
    const Vec3 dusk = at(low, {0.0f, 0.02f, 1.0f});
    check(dusk.x > dusk.z * 3.0f && dusk.x > 0.3f, "sky: a red horizon toward a low sun");
    const Vec3 dark = at(night, {0, 1, 0});
    check(dark.x + dark.y + dark.z < 0.02f && dark.z > 0.0f, "sky: dark at night, not black");
    const Vec3 below = at(noon, {0.0f, -1.0f, 0.0f});
    check(std::abs(below.x - ground.x) < 1e-4f && std::abs(below.z - ground.z) < 1e-4f, "sky: the ground color below the horizon");
    bool finite = true;
    for (int sun = -20; sun <= 20; ++sun)
        for (int view = -20; view <= 20; ++view) {
            const Vec3 c = at({0.0f, static_cast<f32>(sun) / 20.0f, 0.5f}, {0.0f, static_cast<f32>(view) / 20.0f, 0.5f});
            finite = finite && std::isfinite(c.x + c.y + c.z) && c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f;
        }
    check(finite, "sky: finite and never negative");
}

void testBake() {
    using namespace mkrender;
    f32 back[3];
    unpackRgb9e5(packRgb9e5(1.5f, 0.75f, 0.0f), back);
    check(std::abs(back[0] - 1.5f) < 0.01f && std::abs(back[1] - 0.75f) < 0.01f && back[2] == 0.0f, "rgb9e5 round trip");
    const Vec3 px = cubeDirection(0, 0, 0), nz = cubeDirection(5, 0, 0);
    check(px.x > 0.99f && nz.z < -0.99f, "cube face directions");
    for (u32 face = 0; face < 6; ++face) {
        const Vec3 f = cubeFaceForward(face), d = cubeDirection(face, 0, 0);
        check(dot(f, d) > 0.99f, "cube face camera looks at the face center");
    }
    // Flat grey sky: ambient equals the radiance in every direction
    std::vector<f32> flat(64 * 32 * 3, 0.5f);
    EnvironmentMap env;
    bakeEnvironment(flat.data(), 64, 32, env);
    const Vec3 up = evalSh(env.sh, {0, 1, 0}), side = evalSh(env.sh, {1, 0, 0});
    check(std::abs(up.x - 0.5f) < 0.02f && std::abs(side.y - 0.5f) < 0.02f, "flat sky ambient");
    EnvironmentMap read;
    check(readEnvironmentFile(environmentFileBytes(env), read) && read.reflect == env.reflect && read.sky == env.sky, "environment file round trip");
    check(!readEnvironmentFile("nope", read), "environment file rejects other bytes");
    check(environmentCacheName("abc") == environmentCacheName("abc") && environmentCacheName("abc") != environmentCacheName("abd") &&
              environmentCacheName("abc").size() == 22,
          "environment cache names");
    // Probe: six flat faces, file round trip
    const u32 size = 16;
    std::vector<f32> faces(static_cast<size_t>(size) * size * 18, 0.25f);
    ProbeMap probe, probeRead;
    bakeProbe(faces.data(), size, probe);
    std::string error;
    check(probe.size == 16 && probe.mips == 3 && readProbeFile(probeFileBytes(probe), probeRead, error) && probeRead.reflect == probe.reflect,
          "probe bake and file round trip");
    // LUT: the neutral table reads back as identity
    std::vector<f32> lut;
    check(parseCubeLut(neutralCubeLut(8), 32, lut, error) && lut.size() == 32 * 32 * 32 * 3, "neutral LUT parses");
    check(std::abs(lut[(5 * 32 * 32 + 9 * 32 + 20) * 3 + 0] - 20.0f / 31.0f) < 1e-4f, "neutral LUT is identity");
    check(!parseCubeLut("LUT_1D_SIZE 4\n0 0 0\n", 32, lut, error), "1D LUTs are refused");
    // Textures: mips, compression, cache file
    std::vector<u8> rgba(8 * 4 * 4, 200);
    std::vector<std::vector<u8>> mips;
    buildMips(rgba.data(), 8, 4, true, false, mips);
    check(mips.size() == 4 && mips.back().size() == 4, "mips down to 1x1");
    CompressedTexture tex, texRead;
    if (hasTextureCompression(TextureBlocks::Astc)) { // for phones: sizes, file, name, and the pixels that come back
        std::vector<u8> picture(20 * 12 * 4), back(20 * 12 * 4);
        for (u32 i = 0; i < 20 * 12; ++i) {
            picture[i * 4] = static_cast<u8>(40 + i % 20 * 8), picture[i * 4 + 1] = static_cast<u8>(200 - i / 20 * 9), picture[i * 4 + 2] = 90, picture[i * 4 + 3] = 255;
        }
        const std::string bcName = textureCacheName("x", 1, TextureUsage::Color);
        setTextureBlocks(TextureBlocks::Astc);
        check(textureCacheName("x", 1, TextureUsage::Color) != bcName, "ASTC textures have names of their own");
        for (const TextureUsage usage : {TextureUsage::Color, TextureUsage::Normal, TextureUsage::Linear}) {
            check(compressTexture(picture.data(), 20, 12, usage, tex) && tex.mipLevels == 5 && tex.data.size() == (15 + 6 + 2 + 1 + 1) * 16, "ASTC sizes");
            check(tex.format == (usage == TextureUsage::Color ? mkrhi::Format::Astc4x4Srgb : mkrhi::Format::Astc4x4Unorm), "ASTC formats");
            check(readTextureFile(textureFileBytes(tex), texRead) && texRead.data == tex.data && texRead.format == tex.format, "ASTC file round trip");
            check(mkrhi::decodeBlocksToRgba8(tex.format, 20, 12, tex.data.data(), back.data()), "ASTC decoder built in");
            int off = 0;
            for (size_t i = 0; i < back.size(); ++i) {
                const int want = usage == TextureUsage::Normal && i % 4 == 2 ? 0 : picture[i];
                off = std::max(off, std::abs(back[i] - want));
            }
            check(off <= 8, "ASTC keeps a smooth picture");
        }
        setTextureBlocks(TextureBlocks::Bc);
        check(textureCacheName("x", 1, TextureUsage::Color) == bcName, "BC names are as before");
    }
    if (compressTexture(rgba.data(), 8, 4, TextureUsage::Color, tex)) {
        check(tex.format == mkrhi::Format::Bc7Srgb && tex.mipLevels == 4 && tex.data.size() == 32 + 16 * 3, "BC7 sizes");
        check(readTextureFile(textureFileBytes(tex), texRead) && texRead.data == tex.data, "texture file round trip");
        // An opaque dark gradient: alpha stays exactly 255 (254 lets a bright picture behind it through), colors stay close
        std::vector<u8> dark(64 * 64 * 4), back(64 * 64 * 4);
        for (u32 i = 0; i < 64 * 64; ++i) {
            dark[i * 4] = static_cast<u8>(i % 64 / 2), dark[i * 4 + 1] = static_cast<u8>(i / 64), dark[i * 4 + 2] = 20, dark[i * 4 + 3] = 255;
        }
        bool opaque = compressTexture(dark.data(), 64, 64, TextureUsage::Color, tex);
        mkrhi::decodeBcToRgba8(tex.format, 64, 64, tex.data.data(), back.data());
        int off = 0;
        for (size_t i = 0; i < back.size(); ++i) {
            if (i % 4 == 3) opaque &= back[i] == 255;
            else off = std::max(off, std::abs(back[i] - dark[i]));
        }
        check(opaque && off <= 4, "BC7 keeps an opaque picture opaque");
    } else {
        check(!hasTextureCompression(), "compressTexture fails only without MKBAKE_BC");
    }
    check(textureCacheName("x", 1, TextureUsage::Color) != textureCacheName("x", 1, TextureUsage::Normal), "texture cache names include the usage");
}

// mkterrain: heightmap PNG round trip, heights, ray hits, brushes, scatter text and painting
void testTerrain() {
    using namespace mkrender;
    Heightmap map = flatHeightmap(65, 16384);
    map.samples[10 * 65 + 20] = 60000;
    const std::vector<u8> png = encodeHeightmap(map);
    Heightmap back;
    std::string error;
    check(decodeHeightmap(png.data(), png.size(), back, error) && back.samples == map.samples, "heightmap PNG round trip");
    map = flatHeightmap(65, 32768);
    f32 y = 0.0f;
    check(terrainHeightAt(map, {0, 0, 0}, {64, 10, 64}, 3.0f, -7.0f, &y) && std::abs(y - (32768.0f / 65535.0f * 10.0f - 5.0f)) < 1e-3f, "terrain height");
    const f32 t = raycastTerrain(map, {0, 0, 0}, {64, 10, 64}, {0, 20, 0}, {0, -1, 0}, 100.0f);
    check(std::abs(t - (20.0f - y)) < 0.01f, "terrain ray hit");
    const SampleRect r = applyBrush(map, {0, 0, 0}, {64, 10, 64}, TerrainBrush::Raise, {0, 0, 0}, 4.0f, 0.1f, 0);
    check(!r.empty && map.at(32, 32) > 32768 && map.at(0, 0) == 32768, "raise brush");
    u32 cx0, cz0, cx1, cz1;
    check(terrainChunks(map) == 2 && chunksOf(map, r, cx0, cz0, cx1, cz1) && cx0 == 0 && cx1 == 1, "touched chunks");
    MeshData chunk;
    buildTerrainChunk(map, {64, 10, 64}, 0, 0, 0, chunk);
    check(chunk.vertices.size() > 33 * 33 && !chunk.indices.empty(), "chunk mesh");
    std::vector<ScatterInstance> items;
    u32 seed = 1;
    const auto random01 = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<f32>(seed >> 8) / 16777216.0f; };
    ScatterPaint p;
    p.radius = 5.0f;
    p.density = 1.0f;
    const u32 added = paintScatter(items, p, 40, [](f32, f32, f32* h) { *h = 1.0f; return true; }, random01);
    std::vector<ScatterInstance> read;
    check(added > 10 && readScatter(scatterText(items), read, error) && read.size() == items.size(), "scatter paint and text round trip");
    check(eraseScatter(items, {0, 0, 0}, 100.0f) == added && items.empty(), "scatter erase");
}

#if MKRENDER_TESTS_RENDERER
// Occlusion culling: a wall in front of the camera hides what is wholly behind it and nothing else
void testOcclusion() {
    using namespace mkrender;
    OcclusionBuffer buffer;
    buffer.begin(lookAtLH({0, 0, -10}, {0, 0, 0}, {0, 1, 0}) * perspectiveReversedZ(1.0f, 16.0f / 9.0f, 0.1f, 100.0f));
    check(buffer.sphereVisible({0, 0, 5}, 0.5f), "occlusion: nothing added, everything visible");
    std::array<Vec3, 8> wall;
    for (int i = 0; i < 8; ++i) wall[static_cast<size_t>(i)] = {i & 1 ? 3.0f : -3.0f, i & 2 ? 3.0f : -3.0f, i & 4 ? 0.5f : -0.5f};
    buffer.addBox(wall);
    check(!buffer.sphereVisible({0, 0, 5}, 0.5f) && !buffer.sphereVisible({1.5f, 1.0f, 8}, 0.5f), "occlusion: behind the wall is hidden");
    check(buffer.sphereVisible({0, 0, -5}, 0.5f) && buffer.sphereVisible({8, 0, 5}, 0.5f), "occlusion: in front and beside stay");
    check(buffer.sphereVisible({4.3f, 0, 5}, 0.8f), "occlusion: peeking past the edge stays");
    check(buffer.sphereVisible({0, 0, 5}, 6.0f) && buffer.sphereVisible({0, 0, -10}, 1.0f), "occlusion: bigger than the wall or around the camera stays");
}

void testCulling() {
    using namespace mkrender;
    const Vec3 pts[] = {{-1, 0, 0}, {1, 0, 0}, {0, 2, 0}};
    const BoundingSphere b = boundingSphere(pts, 3);
    check(b.center.y == 1.0f && std::abs(b.radius - std::sqrt(2.0f)) < 1e-5f, "bounding sphere from the vertex box");
    // Camera at the origin looking down +z, 90 degrees, 0.1..100
    const Mat4 vp = lookAtLH({0, 0, 0}, {0, 0, 1}, {0, 1, 0}) * perspectiveReversedZ(1.5707963f, 1.0f, 0.1f, 100.0f);
    const Frustum f = Frustum::fromViewProj(vp);
    check(f.sphereVisible({0, 0, 10}, 0.5f) && !f.sphereVisible({0, 0, -10}, 0.5f) && !f.sphereVisible({50, 0, 10}, 0.5f), "frustum planes");

    // Shadow casters: against random receivers in the slice, whatever lies upstream of one along the light must stay
    const Vec3 light = normalize({0.6f, -0.7f, 0.2f}), ahead{0, 0, 1};
    Frustum casters;
    casters.addCasterPlanes(f, {}, ahead, 5.0f, 20.0f, light, 0.1f);
    u32 random = 1, lost = 0;
    const auto next = [&](f32 lo, f32 hi) { return random = random * 1664525u + 1013904223u, lo + (hi - lo) * static_cast<f32>(random >> 8) / 16777216.0f; };
    for (u32 i = 0; i < 20000; ++i) {
        const Vec3 receiver{next(-20, 20), next(-20, 20), next(5, 20)};
        if (f.sphereVisible(receiver, 0.0f) && !casters.sphereVisible(receiver - light * next(0, 60), 0.0f)) ++lost;
    }
    check(casters.count > 1 && lost == 0, "shadow casters: nothing that darkens the view is left out");
    check(!casters.sphereVisible({30, 0, 10}, 0.5f) && casters.sphereVisible({-30, 35, 2}, 0.5f), "shadow casters: downstream of the view is left out, upstream stays");
    // cullInstances without a device: the renderer's parallel-for runs serially, the result keeps bucket order
    Renderer renderer;
    std::vector<std::vector<InstanceData>> buckets(2);
    InstanceData in, out;
    in.position = {0, 0, 10};
    out.position = {0, 0, -10};
    buckets[0] = {in, out, in};
    buckets[1] = {out};
    CullScratch scratch;
    cullInstances(renderer, buckets, 2, f, [](size_t) { return BoundingSphere{{0, 0, 0}, 0.5f}; }, scratch);
    check(scratch.visible[0].size() == 2 && scratch.visible[1].empty(), "cullInstances keeps the instances inside");
    static_assert(sizeof(InstanceData) == 64 && sizeof(Particle) == 32 && sizeof(Sprite) == 112 && sizeof(UiQuad) == 112);
    // Two views at once: each gets the same lists as alone
    const Frustum behind = Frustum::fromViewProj(lookAtLH({0, 0, 0}, {0, 0, -1}, {0, 1, 0}) * perspectiveReversedZ(1.5707963f, 1.0f, 0.1f, 100.0f));
    const Frustum views[] = {f, behind};
    cullViews(renderer, buckets, 2, views, 2, [](size_t) { return BoundingSphere{{0, 0, 0}, 0.5f}; }, scratch);
    gatherVisible(buckets, 2, 1, scratch);
    check(scratch.visible[0].size() == 1 && scratch.visible[1].size() == 1, "several views: the one behind");
    gatherVisible(buckets, 2, 0, scratch);
    check(scratch.visible[0].size() == 2 && scratch.visible[1].empty(), "several views: the one in front");
}

// The pixel inspector's decoder for the HDR targets' R11G11B10F texels (bits worked out by hand)
void testPixelInspect() {
    using mkrender::unpackR11G11B10F;
    mkrender::f32 v[3];
    unpackR11G11B10F(0x3C0u | (0x400u << 11) | (0x1C0u << 22), v); // 1.0, 2.0, 0.5
    check(v[0] == 1.0f && v[1] == 2.0f && v[2] == 0.5f, "R11G11B10F: powers of two");
    unpackR11G11B10F(0x3E0u | (0x3C0u << 11) | (0x1Eu << 22), v); // red 1.5, green 1.0, blue 1 + 14/32 at exponent 0 is not 1: 0x1E = exp 0, mantissa 30
    check(v[0] == 1.5f && v[1] == 1.0f && std::abs(v[2] - std::ldexp(30.0f / 32.0f, -14)) < 1e-12f, "R11G11B10F: mantissa and denormal");
    unpackR11G11B10F(0, v);
    check(v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f, "R11G11B10F: zero");
    unpackR11G11B10F((30u << 6) | (30u << 17) | (30u << 27), v); // exponent 30: 2^15 x 1
    check(v[0] == 32768.0f && v[1] == 32768.0f && v[2] == 32768.0f, "R11G11B10F: largest exponent");
}
#endif

} // namespace

int main() {
    testFormats();
    testGpu();
    testSky();
    testBake();
    testTerrain();
#if MKRENDER_TESTS_RENDERER
    testCulling();
    testOcclusion();
    testPixelInspect();
#endif
    std::printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "OK", checks, failures);
    return failures ? 1 : 0;
}
