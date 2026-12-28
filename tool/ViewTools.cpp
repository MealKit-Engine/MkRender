#include "ViewTools.h"

#include <algorithm>
#include <cmath>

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

} // namespace mkrender::tool
