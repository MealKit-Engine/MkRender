#include "ViewTools.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace mkrender::tool {

std::string clipText(const Scene& scene, const std::vector<u32>& roots) { return writePrefab(copyOut(scene, roots)); }

bool readClip(const std::string& text, std::vector<Entity>& out) {
    Scene scene;
    std::string error;
    if (!readPrefab(text, scene, error) || scene.entities.empty()) return false;
    out = std::move(scene.entities);
    return true;
}

Quat alignUp(Quat rotation, Vec3 normal) {
    const Vec3 up = rotate(rotation, {0, 1, 0});
    const f32 c = dot(up, normal);
    if (c > 0.999999f) return rotation;
    if (c < -0.999999f) return normalizeQuat(mul(rotation, {1, 0, 0, 0})); // upside down: half a turn about its own x
    const Vec3 axis = cross(up, normal);
    return normalizeQuat(mul(normalizeQuat({axis.x, axis.y, axis.z, 1.0f + c}), rotation));
}

f32 restDistance(Vec3 lo, Vec3 hi, const Transform& at, Vec3 normal) {
    f32 lowest = 1e30f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{((i & 1) ? hi.x : lo.x) * at.scale.x, ((i & 2) ? hi.y : lo.y) * at.scale.y, ((i & 4) ? hi.z : lo.z) * at.scale.z};
        lowest = std::min(lowest, dot(rotate(at.rotation, corner), normal));
    }
    return -lowest;
}

bool rayPlane(Vec3 eye, Vec3 dir, Vec3 point, Vec3 normal, Vec3& out) {
    const f32 d = dot(dir, normal);
    if (std::fabs(d) < 1e-6f) return false;
    const f32 t = dot(point - eye, normal) / d;
    if (t < 0.0f) return false;
    out = eye + dir * t;
    return true;
}

CameraView cameraView(const Scene& scene, const Entity& camera) {
    constexpr f32 kToRad = 3.14159265f / 180.0f;
    const auto number = [&](const char* name, f32 fallback) {
        const std::string text = camera.field(name);
        char* end = nullptr;
        const f32 v = std::strtof(text.c_str(), &end);
        return end != text.c_str() && std::isfinite(v) ? v : fallback;
    };
    const auto find = [&](const std::string& name, Vec3& out) {
        for (const Entity& e : scene.entities)
            if (e.name == name) return out = worldTransform(scene, e).position, true;
        return false;
    };
    const Transform placed = worldTransform(scene, camera);
    CameraView view;
    if (const f32 fov = number("fov", 0.0f); fov > 0.0f) view.fov = fov;

    const std::string body = camera.field("body"), follow = camera.field("follow"), lookAt = camera.field("lookAt");
    Vec3 target = placed.position;
    bool followed = !follow.empty() && find(follow, target);
    if (follow.empty())
        for (const Entity& e : scene.entities)
            if (e.is(kKindSpawn)) {
                target = worldTransform(scene, e).position;
                followed = view.fromSpawn = true;
                break;
            }
    const Vec3 focus = target + Vec3{0.0f, number("height", 0.8f), 0.0f};
    Vec3 lookPoint = focus;
    const bool hasLookAt = !lookAt.empty() && find(lookAt, lookPoint);
    const f32 yaw = number("yaw", 45.0f) * kToRad, pitch = number("pitch", 30.0f) * kToRad;
    const Vec3 arm{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const f32 distance = std::clamp(number("distance", 18.0f), number("minDistance", 4.0f), std::max(number("minDistance", 4.0f), number("maxDistance", 80.0f)));
    const auto looking = [&](Vec3 from, Vec3 at) {
        view.eye = from;
        const Vec3 d = at - from;
        view.forward = length(d) > 1e-4f ? normalize(d) : Vec3{0, 0, 1};
    };

    if (body == "FirstPerson" || body == "Free") {
        view.eye = body == "Free" ? placed.position : focus;
        view.forward = arm * -1.0f;
        view.fromSpawn = view.fromSpawn && body == "FirstPerson";
    } else if (body == "TopDown") {
        looking(focus + arm * distance, hasLookAt ? lookPoint : focus);
    } else if (body == "Orbit") {
        const Vec3 center = followed ? focus : placed.position;
        looking(center + arm * distance, hasLookAt ? lookPoint : center);
    } else if (body == "Rail") {
        std::vector<std::string> names;
        std::istringstream in(camera.field("rail"));
        for (std::string name; in >> name;) names.push_back(name);
        std::vector<Vec3> path;
        if (names.size() == 1) // one path object: the engine walks its points (world positions of the smooth curve)
            for (const Entity& e : scene.entities) {
                if (e.name != names[0] || !e.is(kKindPath)) continue;
                const Transform w = worldTransform(scene, e);
                for (const Vec3& p : parsePathPoints(e.field("points"))) path.push_back(w.position + rotate(w.rotation, {p.x * w.scale.x, p.y * w.scale.y, p.z * w.scale.z}));
                const bool closed = e.field("closed") == "true" && path.size() >= 3;
                if (e.field("smooth") == "true") path = smoothPathPoints(path, closed, std::atoi(e.field("smoothSteps").empty() ? "8" : e.field("smoothSteps").c_str()));
                if (closed) path.push_back(path.front());
            }
        if (path.empty())
            for (const std::string& name : names)
                if (Vec3 p; find(name, p)) path.push_back(p);
        Vec3 at = path.empty() ? placed.position : path.front();
        for (size_t i = 0; i + 1 < path.size(); ++i) { // the closest point to the follow point
            const Vec3 a = path[i], ab = path[i + 1] - path[i];
            const f32 len = dot(ab, ab);
            const Vec3 q = a + ab * (len > 1e-8f ? std::clamp(dot(focus - a, ab) / len, 0.0f, 1.0f) : 0.0f);
            if (length(focus - q) < length(focus - at)) at = q;
        }
        looking(at, hasLookAt ? lookPoint : focus);
    } else if (body == "Fixed") {
        view.fromSpawn = view.fromSpawn && !hasLookAt && !lookAt.empty(); // only a lost target falls back to the player
        view.eye = placed.position;
        view.forward = rotate(placed.rotation, {0, 0, 1});
        // As the engine: any target makes it aim at the look point
        if (!follow.empty() || !lookAt.empty()) looking(placed.position, lookPoint);
    } else { // ThirdPerson, the default
        if (hasLookAt) looking(focus + arm * distance, lookPoint);
        else view.eye = focus + arm * distance, view.forward = arm * -1.0f;
    }
    return view;
}

const std::array<SideAxes, 3>& sideAxes() {
    static const std::array<SideAxes, 3> axes = {{
        {"Top", {1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
        {"Front", {1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
        {"Side", {0, 0, 1}, {0, 1, 0}, {-1, 0, 0}},
    }};
    return axes;
}

void SideView::project(const SideAxes& axes, Vec3 world, f32& sx, f32& sy) const {
    const Vec3 d = world - center;
    const f32 k = 1.0f / metersPerPixel();
    sx = x + width * 0.5f + dot(d, axes.right) * k;
    sy = y + height * 0.5f - dot(d, axes.up) * k;
}

Vec3 SideView::unproject(const SideAxes& axes, f32 sx, f32 sy) const {
    const f32 k = metersPerPixel();
    return center + axes.right * ((sx - x - width * 0.5f) * k) + axes.up * ((y + height * 0.5f - sy) * k);
}

void SideView::zoom(const SideAxes& axes, f32 factor, f32 sx, f32 sy) {
    const Vec3 before = unproject(axes, sx, sy);
    halfHeight = std::clamp(halfHeight * factor, 0.05f, 5000.0f);
    center += before - unproject(axes, sx, sy);
}

namespace {

Entity block(const char* folder, std::string name, Vec3 center, Vec3 size) {
    Entity e;
    e.kind = kKindSolid;
    e.name = std::move(name);
    e.folder = folder;
    e.position = center;
    e.scale = size;
    return e;
}

} // namespace

std::vector<Entity> blockoutStairs(Vec3 at, const BlockoutStairs& s) {
    std::vector<Entity> out;
    const int steps = std::clamp(s.steps, 1, 100);
    const float width = std::max(s.width, 0.1f), rise = std::max(s.rise, 0.02f), run = std::max(s.run, 0.02f);
    for (int i = 0; i < steps; ++i) { // each a box down to the floor, so nothing hangs in the air
        const float height = rise * static_cast<float>(i + 1), z = (static_cast<float>(i) - static_cast<float>(steps - 1) * 0.5f) * run;
        out.push_back(block("Stairs", "Step " + std::to_string(i + 1), at + Vec3{0.0f, height * 0.5f, z}, {width, height, run}));
    }
    return out;
}

std::vector<Entity> blockoutRoom(Vec3 at, const BlockoutRoom& r) {
    const float t = std::clamp(r.wall, 0.02f, 2.0f), w = std::max(r.width, t * 4.0f), d = std::max(r.depth, t * 4.0f), h = std::max(r.height, 0.5f);
    std::vector<Entity> out;
    const auto add = [&](const char* name, Vec3 center, Vec3 size) { out.push_back(block("Room", name, at + center, size)); };
    add("Floor", {0.0f, -t * 0.5f, 0.0f}, {w, t, d}); // its top is the floor `at` names
    add("Wall +z", {0.0f, h * 0.5f, (d - t) * 0.5f}, {w, h, t});
    add("Wall -x", {-(w - t) * 0.5f, h * 0.5f, 0.0f}, {t, h, d - 2.0f * t});
    add("Wall +x", {(w - t) * 0.5f, h * 0.5f, 0.0f}, {t, h, d - 2.0f * t});
    const float front = -(d - t) * 0.5f, doorWidth = std::min(1.2f, w - 2.0f * t), doorHeight = std::min(2.2f, h);
    if (!r.door) {
        add("Wall -z", {0.0f, h * 0.5f, front}, {w, h, t});
        return out;
    }
    const float side = (w - doorWidth) * 0.5f;
    add("Wall -z left", {-(doorWidth + side) * 0.5f, h * 0.5f, front}, {side, h, t});
    add("Wall -z right", {(doorWidth + side) * 0.5f, h * 0.5f, front}, {side, h, t});
    if (h > doorHeight + 0.01f) add("Over the door", {0.0f, (h + doorHeight) * 0.5f, front}, {doorWidth, h - doorHeight, t});
    return out;
}

std::vector<Entity> blockoutRamp(Vec3 at, const BlockoutRamp& r) {
    const float width = std::max(r.width, 0.1f), length = std::max(r.length, 0.1f), height = std::max(r.height, 0.02f);
    const float t = std::clamp(r.thickness, 0.02f, 2.0f), angle = std::atan2(height, length), c = std::cos(angle), s = std::sin(angle);
    // The middle of the upper face, then half the thickness down along its normal (0, c, -s)
    const Vec3 center{0.0f, height * 0.5f - c * t * 0.5f, s * t * 0.5f};
    Entity e = block("Ramp", "Ramp", at + center, {width, t, std::hypot(length, height)});
    e.rotation = {std::sin(-angle * 0.5f), 0.0f, 0.0f, std::cos(angle * 0.5f)}; // about x: +z turns up
    return {e};
}

std::vector<Entity> blockoutCylinder(Vec3 at, const BlockoutCylinder& c) {
    const float diameter = std::max(c.diameter, 0.1f), height = std::max(c.height, 0.02f);
    const int boxes = std::clamp(c.sides, 6, 64) / 2;
    // Each box spans two opposite sides of the prism: as wide as one side, as deep as the diameter
    const float half = 3.14159265f / static_cast<float>(boxes * 2), side = diameter * std::tan(half);
    std::vector<Entity> out;
    for (int i = 0; i < boxes; ++i) {
        Entity e = block("Cylinder", "Cylinder " + std::to_string(i + 1), at + Vec3{0.0f, height * 0.5f, 0.0f}, {side, height, diameter});
        const float angle = half * 2.0f * static_cast<float>(i); // about y, one side further each
        e.rotation = {0.0f, std::sin(angle * 0.5f), 0.0f, std::cos(angle * 0.5f)};
        out.push_back(std::move(e));
    }
    return out;
}

} // namespace mkrender::tool
