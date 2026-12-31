// tool/TerrainTools.h: the erosion brush, stamps, the limits of scatter painting. No window, no GPU.
#include "TerrainTools.h"

#include <cmath>
#include <cstdio>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("%s(%d): FAILED %s\n", __FILE__, __LINE__, #x); \
            ++g_failures; \
        } \
    } while (0)

const Vec3 kSize{64.0f, 16.0f, 64.0f}; // 0.5 m cells

double volume(const Heightmap& m) {
    double sum = 0.0;
    for (u16 s : m.samples) sum += s;
    return sum;
}

double moved(const Heightmap& a, const Heightmap& b) {
    double sum = 0.0;
    for (size_t i = 0; i < a.samples.size(); ++i) sum += std::abs(static_cast<int>(a.samples[i]) - static_cast<int>(b.samples[i]));
    return sum;
}

// A round hill in the middle
Heightmap hill() {
    Heightmap m = flatHeightmap(129, 16384);
    applyStamp(m, {}, kSize, StampShape::Hill, {}, 12.0f, 8.0f);
    return m;
}

bool outsideUnchanged(const Heightmap& a, const Heightmap& b, Vec3 point, f32 radius) {
    for (u32 z = 0; z < a.size; ++z)
        for (u32 x = 0; x < a.size; ++x) {
            const f32 px = -32.0f + static_cast<f32>(x) * 0.5f - point.x, pz = -32.0f + static_cast<f32>(z) * 0.5f - point.z;
            if (px * px + pz * pz >= radius * radius && a.at(x, z) != b.at(x, z)) return false;
        }
    return true;
}

void testStamp() {
    Heightmap m = flatHeightmap(129, 16384);
    const SampleRect rect = applyStamp(m, {}, kSize, StampShape::Hill, {}, 8.0f, 4.0f);
    CHECK(!rect.empty && rect.x0 == 48 && rect.x1 == 80 && rect.z0 == 48 && rect.z1 == 80);
    CHECK(std::abs(static_cast<int>(m.at(64, 64)) - (16384 + 16384)) <= 2); // 4 m of a 16 m box
    CHECK(m.at(64 + 16, 64) == 16384 && m.at(0, 0) == 16384);
    Heightmap down = flatHeightmap(129, 32768);
    applyStamp(down, {}, kSize, StampShape::Mesa, {}, 8.0f, -4.0f);
    CHECK(down.at(64, 64) < 32768 && down.at(64, 64) == down.at(70, 64)); // flat on top
    for (int s = 0; s < kStampShapes; ++s) CHECK(stampProfile(static_cast<StampShape>(s), 1.0f) == 0.0f && std::fabs(stampProfile(static_cast<StampShape>(s), 0.999f)) < 0.01f);
    CHECK(stampProfile(StampShape::Crater, 0.0f) < 0.0f && stampProfile(StampShape::Crater, 0.75f) > 0.0f);
    Heightmap top = flatHeightmap(129, 65000);
    applyStamp(top, {}, kSize, StampShape::Mountain, {}, 8.0f, 16.0f);
    CHECK(top.at(64, 64) == 65535); // clamped to the box
    CHECK(applyStamp(m, {}, kSize, StampShape::Hill, {500.0f, 0.0f, 0.0f}, 8.0f, 4.0f).empty);
    CHECK(applyStamp(m, {}, kSize, StampShape::Hill, {}, 0.0f, 4.0f).empty);
}

void testErosion() {
    const Heightmap before = hill();
    Heightmap a = before, b = before;
    u64 seedA = 7, seedB = 7;
    const Vec3 point{4.0f, 0.0f, 0.0f};
    SampleRect rect;
    for (int i = 0; i < 20; ++i) rect = erodeBrush(a, {}, kSize, point, 10.0f, 200, seedA);
    for (int i = 0; i < 20; ++i) erodeBrush(b, {}, kSize, point, 10.0f, 200, seedB);
    CHECK(a.samples == b.samples && seedA == seedB && seedA != 7);
    CHECK(!rect.empty && a.samples != before.samples);
    CHECK(outsideUnchanged(before, a, point, 10.0f));
    CHECK(moved(a, before) > volume(before) * 0.002); // and it does move
    // Soil moves; what reaches the rim may be washed away, none is made
    CHECK(volume(a) <= volume(before) * 1.001 && volume(a) > volume(before) * 0.95);
    int lowest = 65535, highest = 0;
    for (u16 s : a.samples) lowest = std::min<int>(lowest, s), highest = std::max<int>(highest, s);
    CHECK(lowest > 16384 - 4096 && highest <= 16384 + 32768 + 1024); // no spikes or bottomless pits
    Heightmap flat = flatHeightmap(129, 16384);
    CHECK(erodeBrush(flat, {}, kSize, {}, 8.0f, 500, seedA).empty); // level ground stays
    CHECK(erodeBrush(a, {}, kSize, {500.0f, 0.0f, 0.0f}, 8.0f, 100, seedA).empty);
    CHECK(erosionDroplets(before, kSize, 4.0f, 0.5f, 1.0f / 60.0f) >= 1);
    CHECK(erosionDroplets(before, kSize, 64.0f, 1.0f, 0.1f) <= 3000);
}

void testScatterLimits() {
    CHECK(std::fabs(slopeDegrees({0, 1, 0})) < 0.01f);
    CHECK(std::fabs(slopeDegrees({1, 1, 0}) - 45.0f) < 0.01f);
    CHECK(std::fabs(slopeDegrees({1, 0, 0}) - 90.0f) < 0.01f);
    ScatterLimits l;
    CHECK(scatterAllowed(l, 1000.0f, {1, 0, 0})); // nothing limited
    l.slope = true;
    CHECK(scatterAllowed(l, 0.0f, {0, 1, 0}) && !scatterAllowed(l, 0.0f, {1, 1, 0}));
    l.minSlope = 40.0f, l.maxSlope = 50.0f;
    CHECK(!scatterAllowed(l, 0.0f, {0, 1, 0}) && scatterAllowed(l, 0.0f, {1, 1, 0}));
    l.slope = false;
    l.height = true, l.minHeight = 1.0f, l.maxHeight = 2.0f;
    CHECK(!scatterAllowed(l, 0.5f, {0, 1, 0}) && scatterAllowed(l, 1.5f, {0, 1, 0}) && !scatterAllowed(l, 2.5f, {0, 1, 0}));
    std::vector<ScatterInstance> items(2);
    items[0].position.y = items[1].position.y = 5.0f;
    items[1].scale = 2.0f;
    sinkScatter(items, 1, 0.25f);
    CHECK(items[0].position.y == 5.0f && std::fabs(items[1].position.y - 4.5f) < 1e-5f);
}

// Holes (mkterrain): the hole brush, the PNG, height queries, rays and chunk meshes
void testHoles() {
    Heightmap map = flatHeightmap(65, 32768); // 1 m cells
    const Vec3 size{64.0f, 16.0f, 64.0f};
    const std::vector<u8> plain = encodeHeightmap(map);
    CHECK(paintHoles(map, {}, size, {}, 2.5f, true).empty); // nothing to fill
    const SampleRect rect = paintHoles(map, {}, size, {}, 2.5f, false);
    CHECK(!rect.empty && map.hole(32, 32) && !map.hole(36, 32) && paintHoles(map, {}, size, {}, 2.5f, false).empty);

    const std::vector<u8> png = encodeHeightmap(map);
    Heightmap back;
    std::string error;
    CHECK(decodeHeightmap(png.data(), png.size(), back, error) && back.samples == map.samples && back.holes == map.holes);
    CHECK(png[25] == 4 && plain[25] == 0); // gray + alpha only with holes

    f32 y = 0.0f;
    CHECK(!terrainHeightAt(map, {}, size, 0.2f, 0.1f, &y) && terrainHeightAt(map, {}, size, 0.2f, 0.1f, &y, true));
    const Vec3 down{0.0f, -1.0f, 0.0f};
    CHECK(raycastTerrain(map, {}, size, {0.2f, 20.0f, 0.1f}, down, 100.0f) < 0.0f);
    CHECK(raycastTerrain(map, {}, size, {0.2f, 20.0f, 0.1f}, down, 100.0f, true) > 0.0f);
    CHECK(raycastTerrain(map, {}, size, {10.0f, 20.0f, 10.0f}, down, 100.0f) > 0.0f);

    MeshData near, far;
    buildTerrainChunk(map, size, 0, 0, 0, near);
    buildTerrainChunk(map, size, 0, 0, 2, far);
    CHECK(near.indices == far.indices); // full detail at every LOD

    // Filled again: the file is the one from before
    CHECK(!paintHoles(map, {}, size, {}, 3.0f, true).empty && !map.hasHoles() && encodeHeightmap(map) == plain);
    // A brush smaller than a cell takes the sample under it
    paintHoles(map, {}, size, {5.2f, 0.0f, 5.2f}, 0.1f, false);
    CHECK(map.hole(37, 37));
}

} // namespace

int main() {
    testHoles();
    testStamp();
    testErosion();
    testScatterLimits();
    if (g_failures) {
        std::printf("%d failures\n", g_failures);
        return 1;
    }
    std::printf("terrain tools tests passed\n");
    return 0;
}
