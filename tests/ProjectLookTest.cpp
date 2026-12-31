// The project's look settings and the levels of detail of models in the view (tool/ProjectLook.h, tool/ModelLod.h).
//   mkrender_projectlook_test   PASS or FAILED at the end
#include "Model.h"
#include "ModelLod.h"
#include "ProjectLook.h"

#include <cstdio>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

void testLook() {
    const ProjectLook plain = parseProjectLook("@format project 1\nname Test\n");
    CHECK(plain.shadows && plain.shadowCascades == 2 && !plain.taa && !plain.ambientOcclusion && plain.forwardPlus == "Auto");
    const ProjectLook look = parseProjectLook("# taa true\nshadows false\r\nshadowDistance 90.5\nambientOcclusion true\nambientOcclusionSamples 16\n"
                                              "forwardPlus On\ndepthOfField true\ndepthOfFieldFocus nonsense\nshadowMapSize -4\ntaaFeedback 0.5 \ngame.taa true\n"
                                              "toonRamp textures/my ramp.png\ncullPropsSize 0\nfog yes\nlightShafts yes\n");
    CHECK(!look.shadows && look.shadowDistance == 90.5f && look.ambientOcclusion && look.ambientOcclusionSamples == 16);
    CHECK(look.forwardPlus == "On" && look.depthOfField && look.taaFeedback == 0.5f && look.cullPropsSize == 0.0f);
    CHECK(look.toonRamp == "textures/my ramp.png");
    CHECK(!look.taa && !look.lightShafts && look.depthOfFieldFocus == 8.0f && look.shadowMapSize == 1024); // a comment, unreadable values: the defaults
}

void testViewStyle() {
    const ProjectLook plain = parseProjectLook("");
    CHECK(!plain.physicalShading && !plain.autoExposure && !plain.proceduralSky && plain.shadowCascadeBlend == 0.0f && plain.shadowSplitLambda == 0.8f);
    FrameParams frame;
    frame.post.exposure = 1.5f;
    applyProjectViewStyle(plain, frame);
    CHECK(!frame.proceduralSky.enabled && !frame.post.autoExposure && frame.proceduralSky.fog);

    const ProjectLook look = parseProjectLook("physicalShading true\nshadowCascades 4\nshadowCascadeBlend 0.15\nshadowSplitLambda 0.5\nshadowSmoothFilter true\n"
                                              "autoExposure true\nautoExposureMin -2\nautoExposureMax 1.5\nautoExposureSpeedBright 5\nautoExposureSpeedDark 0.5\n"
                                              "proceduralSky true\nproceduralSkyIntensity 2\nproceduralSkyHaze 4\nproceduralSkySunSize 0\nproceduralSkyFog false\n");
    CHECK(look.physicalShading && look.shadowCascades == 4 && look.shadowCascadeBlend == 0.15f && look.shadowSplitLambda == 0.5f && look.shadowSmoothFilter);
    applyProjectViewStyle(look, frame);
    const ProceduralSky& sky = frame.proceduralSky;
    CHECK(sky.enabled && sky.intensity == 2.0f && sky.haze == 4.0f && sky.sunDiskSize == 0.0f && !sky.fog);
    CHECK(frame.post.autoExposure && frame.post.autoExposureMin == -2.0f && frame.post.autoExposureMax == 1.5f);
    CHECK(frame.post.autoExposureSpeedBright == 5.0f && frame.post.autoExposureSpeedDark == 0.5f && frame.post.exposure == 1.5f); // the scene's stays
}

void testLods() {
    const std::vector<MeshData> lods = makeLods(makeSphere(1.0f, 64, 32, 7));
    CHECK(lods.size() == kMaxLods);
    for (size_t i = 1; i < lods.size(); ++i) CHECK(lods[i].indices.size() < lods[i - 1].indices.size());
    for (const MeshData& m : lods) {
        bool ok = !m.indices.empty();
        for (u32 i : m.indices) ok &= i < m.vertices.size();
        for (const Vertex& v : m.vertices) ok &= v.material == 7 && length(v.position) < 1.01f;
        CHECK(ok);
    }
    CHECK(makeLods(makeBox({1, 1, 1}, 0)).size() == 1); // nothing to leave out
    MeshData skinned = makeSphere(1.0f, 64, 32, 0);
    skinned.skin.resize(skinned.vertices.size());
    const std::vector<MeshData> same = makeLods(skinned);
    CHECK(same.size() == 1 && same[0].vertices.size() == skinned.vertices.size() && same[0].skin.size() == skinned.skin.size());
}

void testPick() {
    CHECK(pickLod(1.0f, 10.0f, 3, 0.004f) == 0 && pickLod(1.0f, 20.0f, 3, 0.004f) == 1 && pickLod(1.0f, 50.0f, 3, 0.004f) == 2);
    CHECK(pickLod(1.0f, 50.0f, 2, 0.004f) == 1 && pickLod(1.0f, 50.0f, 1, 0.004f) == 0);
    CHECK(pickLod(1.0f, 300.0f, 3, 0.004f) == -1 && pickLod(1.0f, 300.0f, 3, 0.0f) == 2 && pickLod(1.0f, 0.0f, 3, 0.004f) == 0);
    CHECK(modelFolder("models/characters/hero.glb") == ModelFolder::Characters && modelFolder("models\\environment\\rock.glb") == ModelFolder::Environment);
    CHECK(modelFolder("models/tree.glb") == ModelFolder::Props && modelFolder("models/charactersx/a.glb") == ModelFolder::Props);
    // Terrain chunks by distance in chunk widths (64 m here): 2.5 and 5, as asset::terrainLod
    const Vec3 box{256, 20, 256}; // 257 samples: 1 m cells, 32 m chunks; chunk (0, 0) has its middle at (-112, 0, -112)
    CHECK(pickTerrainLod({-112, 0, -112}, {}, box, 257, 0, 0) == 0 && pickTerrainLod({-112, 79, -112}, {}, box, 257, 0, 0) == 0);
    CHECK(pickTerrainLod({-112, 81, -112}, {}, box, 257, 0, 0) == 1 && pickTerrainLod({-112, 161, -112}, {}, box, 257, 0, 0) == 2);
    CHECK(scatterDrawn({16, 0, 16}, {16, 0, 16}, 0.0f) && scatterDrawn({1, 0, 1}, {150, 0, 16}, 120.0f) && !scatterDrawn({1, 0, 1}, {170, 0, 16}, 120.0f));
}

} // namespace

int main() {
    testLook();
    testViewStyle();
    testLods();
    testPick();
    std::printf(g_failures ? "FAILED: %d\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
