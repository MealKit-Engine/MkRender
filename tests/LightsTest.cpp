// Lights, post areas and the time of day as the tool reads and writes them (tool/Lights.h, include/mkrender/PostArea.h)
#include "Lights.h"

#include <cmath>
#include <cstdio>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #x), ++failures; \
    } while (0)

bool near(f32 a, f32 b, f32 eps = 1e-3f) { return std::fabs(a - b) <= eps; }

void testLights() {
    Scene scene;
    Entity e;
    e.id = 1;
    e.kind = kKindPointLight;
    e.position = {1, 2, 3};
    scene.entities.push_back(e);
    PointLight l;
    CHECK(lightOf(scene, scene.entities[0], l)); // no fields: the engine's defaults
    CHECK(near(l.range, 6) && near(l.color.x, 3) && l.outerAngle == 0.0f && !l.castShadow && l.cookie == 0 && !isSpot(scene.entities[0]));
    Entity& s = scene.entities[0];
    s.rotation = {0.70710677f, 0, 0, 0.70710677f}; // +z turned down
    s.setField("color", "#FFFFFF");
    s.setField("spotAngle", "40");
    s.setField("spotSoftness", "0.25");
    s.setField("castShadow", "true");
    s.setField("lightSize", "0.1");
    s.setField("cookie", "textures/window.png");
    std::string asked;
    CHECK(lightOf(scene, s, l, [&](const std::string& image) { return asked = image, 7u; }));
    CHECK(isSpot(s) && near(l.direction.y, -1) && near(l.outerAngle, 0.698132f) && near(l.innerAngle, 0.698132f * 0.75f));
    CHECK(l.castShadow && near(l.shadowSize, 0.1f) && l.cookie == 7 && asked == "textures/window.png");
    s.setField("spotAngle", "120");
    CHECK(lightOf(scene, s, l) && near(l.outerAngle, 88 * 0.01745329f)); // a cone, never more than half a ball
    s.setField("areaWidth", "2");
    CHECK(isSpot(s) && !isAreaLight(s)); // one size alone: still a spot
    s.setField("areaHeight", "0.5");
    CHECK(isAreaLight(s) && !isSpot(s) && lightOf(scene, s, l) && l.outerAngle == 0.0f && l.areaWidth == 2.0f && l.areaHeight == 0.5f);
    CHECK(near(l.direction.y, -1) && near(l.areaRight.x, 1));
    s.setField("intensity", "0");
    CHECK(!lightOf(scene, s, l));
}

void testPostAreas() {
    Scene scene;
    Entity e;
    e.id = 1;
    e.kind = kKindPostArea;
    e.position = {10, 0, 0};
    e.scale = {4, 4, 4};
    e.setField("blend", "2");
    e.setField("useExposure", "true");
    e.setField("exposure", "2");
    e.setField("fogDensity", "0.5"); // its group is off
    scene.entities.push_back(e);
    std::vector<PostArea> areas{postAreaOf(scene, scene.entities[0])};
    const auto at = [&](Vec3 eye) {
        FrameParams f;
        f.cameraPos = eye;
        applyPostAreas(f, areas);
        return f;
    };
    CHECK(near(at({10, 1, 0}).post.exposure, 2) && near(at({10, 1, 0}).fogDensity, 0.003f));
    CHECK(near(at({13, 0, 0}).post.exposure, 1)); // half way through the blend
    CHECK(at({14.1f, 0, 0}).post.exposure == 0.0f);
    // A turned box: its corner reaches farther along x
    scene.entities[0].rotation = {0, 0.38268343f, 0, 0.9238795f};
    CHECK(postAreaWeight(postAreaOf(scene, scene.entities[0]), {12.7f, 0, 0}) == 1.0f && postAreaWeight(areas[0], {12.7f, 0, 0}) < 1.0f);
    // Overlapping: the higher priority wins whatever the order, among equals the smaller box
    PostArea big = areas[0], small = areas[0];
    big.halfSize = {50, 50, 50};
    big.post.exposure = -3;
    areas = {small, big};
    CHECK(near(at({10, 0, 0}).post.exposure, 2));
    big.priority = 1;
    areas = {big, small};
    CHECK(near(at({10, 0, 0}).post.exposure, -3));
    // Height fog that was off fades in at its own height
    PostArea fog;
    fog.halfSize = {1, 1, 1};
    fog.blend = 2;
    fog.heightFog = true;
    fog.heightFogDensity = 1.0f;
    fog.heightFogBase = 5.0f;
    areas = {fog};
    CHECK(near(at({2, 0, 0}).heightFogBase, 5) && near(at({2, 0, 0}).heightFogDensity, 0.5f));
}

void testTimeOfDay() {
    CHECK(near(sunAt(12, 0, 0).y, 1) && near(sunAt(6, 40, 0).x, 1) && near(sunAt(18, 40, 0).x, -1)); // up at the equator, east, west
    CHECK(sunAt(12, 40, 0).z < -0.6f && near(sunAt(6, 40, 90).z, -1)); // in the south; north turned to +x: east is -z
    const Environment fresh;
    Environment env;
    env.fogDensity = 0.02f;
    setTimeOfDay(env, 12, 40, 0, true);
    CHECK(near(env.sunColor.y, fresh.sunColor.y) && near(env.skyColor.z, fresh.skyColor.z) && near(env.fogColor.x, fresh.fogColor.x)); // a new scene's own light
    CHECK(env.fogDensity == 0.02f);
    Environment before;
    setTimeOfDay(before, 0, 40, 0, true);
    CHECK(before.sunDirection.y > 0.5f && before.sunColor.x < 0.05f && before.skyColor.z < 0.05f); // moonlight from above
    for (f32 hour = 0.05f; hour <= 24.0f; hour += 0.05f) { // no jumps, also where the sun hands over to the moon
        Environment now;
        setTimeOfDay(now, hour, 40, 0, true);
        const Vec3 step = now.sunColor - before.sunColor, sky = now.skyColor - before.skyColor;
        CHECK(std::fabs(step.x) < 0.08f && std::fabs(sky.z) < 0.05f && now.sunDirection.y > 0.0f);
        if (dot(now.sunDirection, before.sunDirection) < 0.9f) CHECK(now.sunColor.x < 0.1f && before.sunColor.x < 0.1f);
        before = now;
    }
    Environment only = fresh;
    setTimeOfDay(only, 7, 40, 0, false);
    CHECK(only.sunColor.x == fresh.sunColor.x && only.sunDirection.x > 0.8f);
}

void testAnimeLook() {
    Environment env;
    env.sunDirection = {0.0f, 1.0f, 0.0f};
    env.fogDensity = 0.02f;
    setAnimeLook(env);
    CHECK(env.postValue("neutral") == "true" && env.postValue("bloomThreshold") == "1.5"); // the effects work, and white doesn't glow
    CHECK(env.postValue("toneMapping") == "false" && env.sunDirection.y == 1.0f && env.fogDensity == 0.02f && env.postValue("bloomIntensity") == "0.25");
    const Vec3 lit = env.sunColor + (env.skyColor + env.groundColor) * 0.5f; // a wall facing the sun
    CHECK(std::fabs(lit.x - 1.0f) < 0.03f && std::fabs(lit.y - 1.0f) < 0.03f && std::fabs(lit.z - 1.0f) < 0.03f);
    env.setPost("bloomThreshold", "3");
    setAnimeLook(env);
    CHECK(env.postValue("bloomThreshold") == "3");
    CHECK(Environment{}.postValue("toneMapping") == "true" && Environment{}.postValue("neutral") == "false"); // a scene that says nothing looks as before
}

void testKinds() {
    const KindInfo* area = findKind(kKindPostArea);
    CHECK(area && area->area && area->cosmetic && findKindField(kKindPostArea, "useBloom") && findKindField(kKindPointLight, "cookie"));
    for (const char* kind : {kKindPostArea, kKindPointLight}) { // a new object shows the defaults the engine has, and no group of an area is on
        Entity bare, filled;
        bare.kind = filled.kind = kind;
        filled.fields = defaultFields(kind);
        Scene scene;
        if (std::string(kind) == kKindPostArea) {
            const PostArea a = postAreaOf(scene, bare), b = postAreaOf(scene, filled);
            CHECK(near(a.fogColor.x, b.fogColor.x) && a.blend == b.blend && a.post.bloomIntensity == b.post.bloomIntensity && !b.exposure && !b.bloom && !b.lens && !b.fog && !b.heightFog);
        } else {
            PointLight a, b;
            CHECK(lightOf(scene, bare, a) && lightOf(scene, filled, b) && near(a.color.z, b.color.z) && a.range == b.range && b.outerAngle == 0.0f);
        }
    }
}

} // namespace

int main() {
    testLights();
    testPostAreas();
    testTimeOfDay();
    testAnimeLook();
    testKinds();
    std::printf(failures ? "FAILED (%d)\n" : "PASS\n", failures);
    return failures ? 1 : 0;
}
