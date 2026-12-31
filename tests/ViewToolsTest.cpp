// tool/ViewTools.h: copy and paste text, resting on surfaces, the side views' geometry. No window, no GPU.
#include "ViewTools.h"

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

bool isNear(Vec3 a, Vec3 b) { return length(a - b) < 1e-4f; }

void testClipboard() {
    Scene s;
    Entity& house = s.add("solid", "House");
    house.position = {10, 0, 0};
    house.rotation = normalizeQuat({0, 1, 0, 1}); // a quarter turn: its +x is the world's -z
    house.folder = "Town";
    house.layer = "Buildings";
    const u32 houseId = house.id;
    s.add("solid", "Other");
    Entity& door = s.add("decoration", "Door");
    door.parent = houseId;
    door.position = {2, 0, 0};
    const u32 doorId = door.id;
    std::vector<Entity> back;
    CHECK(readClip(clipText(s, {houseId}), back) && back.size() == 2);
    CHECK(back[0].name == "House" && back[0].folder == "Town" && back[0].layer == "Buildings" && isNear(back[0].position, {10, 0, 0}) && !back[0].parent);
    CHECK(back[1].parent == back[0].id && isNear(back[1].position, {2, 0, 0}));
    // The child alone: where it stands in the world
    CHECK(readClip(clipText(s, {doorId}), back) && back.size() == 1 && !back[0].parent && isNear(back[0].position, {10, 0, -2}));
    CHECK(!readClip("some text", back) && !readClip("", back));
}

void testSurface() {
    for (const Vec3 n : {Vec3{0, 1, 0}, Vec3{1, 0, 0}, Vec3{0, -1, 0}, normalize(Vec3{1, 2, -3})}) {
        const Quat q = alignUp(normalizeQuat({0, 0.4f, 0, 1}), n);
        CHECK(isNear(rotate(q, {0, 1, 0}), n));
        // A box of 2 x 4 x 6 around its middle, standing on the surface: 2 m from it whatever way that faces
        CHECK(std::fabs(restDistance({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, {{}, q, {2, 4, 6}}, n) - 2) < 1e-4f);
    }
    const Quat turned = normalizeQuat({0, 0.4f, 0, 1}), same = alignUp(turned, {0, 1, 0});
    CHECK(same.y == turned.y && same.w == turned.w); // level ground doesn't turn it
    // Not aligned, on a wall: its side touches
    CHECK(std::fabs(restDistance({-0.5f, 0, -0.5f}, {0.5f, 1, 0.5f}, {{}, {}, {2, 4, 6}}, {1, 0, 0}) - 1) < 1e-4f);
    Vec3 hit;
    CHECK(rayPlane({0, 5, 0}, {0, -1, 0}, {3, 1, 3}, {0, 1, 0}, hit) && isNear(hit, {0, 1, 0}));
    CHECK(!rayPlane({0, 5, 0}, {0, 1, 0}, {3, 1, 3}, {0, 1, 0}, hit) && !rayPlane({0, 5, 0}, {1, 0, 0}, {3, 1, 3}, {0, 1, 0}, hit));
}

void testSideViews() {
    SideView v;
    v.center = {1, 2, 3};
    v.x = 100, v.y = 50, v.width = 400, v.height = 200;
    for (const SideAxes& axes : sideAxes()) {
        CHECK(isNear(cross(axes.up, axes.forward), axes.right)); // left-handed like the main camera
        f32 x, y;
        v.project(axes, v.center, x, y);
        CHECK(x == 300 && y == 150);
        const Vec3 p = v.unproject(axes, 120, 60);
        v.project(axes, p + axes.forward * 7.0f, x, y); // depth doesn't matter
        CHECK(std::fabs(x - 120) < 1e-3f && std::fabs(y - 60) < 1e-3f);
        SideView z = v;
        z.zoom(axes, 0.5f, 120, 60);
        CHECK(z.halfHeight == 5 && isNear(z.unproject(axes, 120, 60), p));
    }
    f32 x, y;
    v.project(sideAxes()[0], {1, 0, 13}, x, y); // from above, +z is up: 10 m = the upper edge
    CHECK(x == 300 && std::fabs(y - 50) < 1e-3f);
}

} // namespace

// Where a virtual camera stands at the start of the game, as module-camera's brain places it
void testCameraView() {
    Scene s;
    Entity& cam = s.add("virtual_camera", "Cam");
    cam.position = {0, 5, -10};
    const u32 camId = cam.id;
    const auto view = [&](const char* key, const char* value) {
        s.find(camId)->setField(key, value);
        return cameraView(s, *s.find(camId));
    };
    // Fixed without targets: its own place and rotation
    CameraView v = view("body", "Fixed");
    CHECK(isNear(v.eye, {0, 5, -10}) && isNear(v.forward, {0, 0, 1}) && !v.fromSpawn && v.fov == 60.0f);
    CHECK(view("fov", "40").fov == 40.0f);
    s.add("spawn", "Start").position = {2, 0, 3};
    // Fixed aimed at a named object doesn't involve the player
    s.add("solid", "Mark").position = {0, 5, 0};
    v = view("lookAt", "Mark");
    CHECK(!v.fromSpawn && isNear(v.forward, {0, 0, 1}));
    view("lookAt", "");
    // ThirdPerson behind the player, who starts at the spawn point: yaw 0, level, 10 m
    view("yaw", "0");
    view("pitch", "0");
    view("distance", "10");
    v = view("body", "ThirdPerson");
    CHECK(v.fromSpawn && isNear(v.eye, {2, 0.8f, 13}) && isNear(v.forward, {0, 0, -1}));
    v = view("body", "FirstPerson");
    CHECK(isNear(v.eye, {2, 0.8f, 3}));
    // A named target wins over the spawn point, and the distance stays between the zoom limits
    s.add("solid", "Tower").position = {0, 0, 20};
    view("follow", "Tower");
    view("maxDistance", "8");
    v = view("body", "ThirdPerson");
    CHECK(!v.fromSpawn && isNear(v.eye, {0, 0.8f, 28}));
    // Rail: the point of the path nearest to the target
    Entity& rail = s.add("path", "Rail");
    rail.setField("points", "-10 0 0; 10 0 0");
    view("rail", "Rail");
    v = view("body", "Rail");
    CHECK(isNear(v.eye, {0, 0, 0}) && isNear(v.forward, normalize(Vec3{0, 0.8f, 20})));
}

static void testBlockout() {
    const auto stairs = blockoutStairs({1, 2, 3}, {.steps = 4, .width = 2.0f, .rise = 0.25f, .run = 0.5f});
    CHECK(stairs.size() == 4 && stairs[0].folder == "Stairs" && stairs[0].kind == "solid");
    CHECK(isNear(stairs[0].position, {1, 2.125f, 2.25f}) && isNear(stairs[3].position, {1, 2.5f, 3.75f}) && isNear(stairs[3].scale, {2, 1, 0.5f}));
    const auto room = blockoutRoom({0, 0, 0}, {.width = 8, .depth = 6, .height = 3, .wall = 0.25f, .door = true});
    CHECK(room.size() == 7 && isNear(room[0].position, {0, -0.125f, 0}));
    CHECK(blockoutRoom({0, 0, 0}, {.door = false}).size() == 5);
    CHECK(blockoutStairs({}, {.steps = -3}).size() == 1);

    // A ramp: the two ends of the box's upper face are on the floor at -z and at the height at +z
    const auto ramp = blockoutRamp({1, 2, 3}, {.width = 2, .length = 4, .height = 3, .thickness = 0.25f});
    CHECK(ramp.size() == 1 && ramp[0].kind == "solid" && ramp[0].folder == "Ramp" && isNear(ramp[0].scale, {2, 0.25f, 5}));
    const auto upper = [&](float z) { return ramp[0].position + rotate(ramp[0].rotation, {0.0f, ramp[0].scale.y * 0.5f, ramp[0].scale.z * z}); };
    CHECK(isNear(upper(-0.5f), {1, 2, 1}) && isNear(upper(0.5f), {1, 5, 5}));

    // A cylinder: every box corner is a corner of the 16-sided prism, and together they cover it
    const auto cylinder = blockoutCylinder({1, 0, 0}, {.diameter = 2, .height = 3, .sides = 16});
    CHECK(cylinder.size() == 8 && cylinder[0].folder == "Cylinder" && isNear(cylinder[0].position, {1, 1.5f, 0}));
    const float radius = 1.0f / std::cos(3.14159265f / 16.0f);
    for (const Entity& e : cylinder) {
        const Vec3 corner = rotate(e.rotation, {e.scale.x * 0.5f, 0.0f, e.scale.z * 0.5f});
        CHECK(std::fabs(length(corner) - radius) < 1e-4f);
    }
    for (int i = 0; i < 64; ++i) { // just inside the sides, all the way round
        const float a = static_cast<float>(i) * 6.2831853f / 64.0f;
        const Vec3 p{std::cos(a) * 0.99f, 0.0f, std::sin(a) * 0.99f};
        bool inside = false;
        for (const Entity& e : cylinder) {
            const Vec3 l = rotate({-e.rotation.x, -e.rotation.y, -e.rotation.z, e.rotation.w}, p);
            inside |= std::fabs(l.x) <= e.scale.x * 0.5f && std::fabs(l.z) <= e.scale.z * 0.5f;
        }
        CHECK(inside);
    }
    CHECK(blockoutCylinder({}, {.sides = 7}).size() == 3);
}

int main() {
    testBlockout();
    testClipboard();
    testSurface();
    testSideViews();
    testCameraView();
    std::printf(g_failures ? "FAILED (%d)\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
