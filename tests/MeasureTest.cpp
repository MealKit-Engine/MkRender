// tool/Measure.h: GPU time history, picture sizes, shrinking, the turntable's camera, file names. No window, no GPU.
#include "Measure.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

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

bool near(f32 a, f32 b) { return std::fabs(a - b) < 1e-3f; }

void testHistory() {
    GpuHistory h;
    CHECK(h.size() == 0 && h.latest(0) == 0.0f && h.average(0) == 0.0f && h.maximum(0) == 0.0f);
    f32 passes[kGpuPassCount] = {};
    for (u32 i = 0; i < GpuHistory::kLength + 10; ++i) {
        passes[0] = static_cast<f32>(i) * 2.0f;
        h.push(static_cast<f32>(i), passes);
    }
    CHECK(h.size() == GpuHistory::kLength);
    CHECK(h.at(0, 0) == 10.0f); // the ten oldest fell out
    CHECK(h.latest(0) == static_cast<f32>(GpuHistory::kLength + 9));
    CHECK(h.latest(1) == 2.0f * h.latest(0));
    CHECK(h.maximum(0) == h.latest(0));
    CHECK(near(h.average(0), (10.0f + h.latest(0)) * 0.5f));
    CHECK(h.at(GpuHistory::kSeries, 0) == 0.0f && h.at(0, GpuHistory::kLength) == 0.0f);
    CHECK(axisCeiling(0.0f) == 1.0f && axisCeiling(1.2f) == 2.0f && axisCeiling(5.0f) == 5.0f && axisCeiling(16.7f) == 20.0f && axisCeiling(61.0f) == 100.0f);
}

void testPictureSize() {
    PictureSize s = pictureSize(800, 600, 1600, 4);
    CHECK(s.scale == 2 && s.width == 1600 && s.height == 1200);
    s = pictureSize(800, 600, 1920, 4); // drawn 3x, scaled down
    CHECK(s.scale == 3 && s.width == 1920 && s.height == 1440);
    s = pictureSize(800, 600, 100000, 4);
    CHECK(s.scale == 4 && s.width == 3200 && s.height == 2400);
    s = pictureSize(800, 600, 0, 4);
    CHECK(s.scale == 1 && s.width == 64 && s.height == 48);
    s = pictureSize(5000, 100, 20000, 1);
    CHECK(s.scale == 1 && s.width == 5000);
    CHECK(pictureSize(0, 0, 10, 0).width >= 1);
}

void testShrink() {
    // Black and white side by side: half the light, which is 188 in sRGB (not 128)
    const std::vector<u8> two = {0, 0, 0, 0, 255, 255, 255, 0};
    const std::vector<u8> one = shrinkPicture(two, 2, 1, 1, 1);
    CHECK(one.size() == 4 && one[0] >= 187 && one[0] <= 189 && one[3] == 255);
    // 3 -> 2: the middle pixel is shared half and half
    const std::vector<u8> three = {255, 0, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255};
    const std::vector<u8> half = shrinkPicture(three, 3, 1, 2, 1);
    CHECK(half.size() == 8 && half[0] > 200 && half[2] == 0 && half[4] == 0 && half[6] > 200);
    const std::vector<u8> flat(5 * 3 * 4, 77);
    const std::vector<u8> same = shrinkPicture(flat, 5, 3, 2, 2);
    CHECK(same.size() == 16 && same[0] == 77 && same[13] == 77);
    CHECK(shrinkPicture(flat, 50, 3, 2, 2).empty()); // too little data
}

void testOrbit() {
    const Vec3 center{3, 1, -2};
    for (const Vec3 eye : {Vec3{10, 6, 4}, Vec3{-5, -3, -2}, Vec3{3, 1, -12}}) {
        const Orbit o = orbitFrom(eye, center);
        // App::cameraForward
        const Vec3 f{std::cos(o.pitch) * std::sin(o.yaw), -std::sin(o.pitch), std::cos(o.pitch) * std::cos(o.yaw)};
        CHECK(length(center - f * o.distance - eye) < 1e-3f);
    }
    CHECK(orbitFrom({0, 10, 0}, {0, 0, 0}).pitch <= 1.55f);
    CHECK(near(turntableYaw(1.0f, 0, 36), 1.0f) && near(turntableYaw(0.0f, 9, 36), 1.5708f) && near(turntableYaw(0.0f, 1, 2), 3.14159f));
}

void testNames() {
    std::error_code ec;
    std::filesystem::remove_all("measure_names", ec);
    std::filesystem::create_directories("measure_names", ec);
    CHECK(freeName("measure_names", "shot", ".png") == "shot");
    std::ofstream("measure_names/shot.png") << 'x';
    CHECK(freeName("measure_names", "shot", ".png") == "shot_2");
    std::ofstream("measure_names/shot_2.png") << 'x';
    CHECK(freeName("measure_names", "shot", ".png") == "shot_3");
    CHECK(freeName("measure_names", "shot", "") == "shot");
}

} // namespace

int main() {
    testHistory();
    testPictureSize();
    testShrink();
    testOrbit();
    testNames();
    if (g_failures) std::printf("%d failure(s)\n", g_failures);
    else std::printf("measure: all passed\n");
    return g_failures ? 1 : 0;
}
