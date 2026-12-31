#include "PathPlace.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mkrender::tool {
namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr const char* kFolderRoot = "Along path/";

Quat turnAbout(Vec3 axis, f32 angle) {
    const f32 s = std::sin(angle * 0.5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle * 0.5f)};
}

Vec3 rightOf(Vec3 from, Vec3 to) {
    const Vec3 flat{to.x - from.x, 0.0f, to.z - from.z};
    return length(flat) > 1e-6f ? normalize(cross({0, 1, 0}, flat)) : Vec3{};
}

// The line moved `side` meters to its right; corners are mitered. A closed line has no repeated last point here
std::vector<Vec3> offsetLine(const std::vector<Vec3>& line, bool closed, f32 side) {
    const size_t n = line.size();
    std::vector<Vec3> out = line;
    for (size_t i = 0; i < n; ++i) {
        const Vec3 before = closed || i > 0 ? rightOf(line[(i + n - 1) % n], line[i]) : Vec3{};
        const Vec3 after = closed || i + 1 < n ? rightOf(line[i], line[(i + 1) % n]) : Vec3{};
        const Vec3 sum = before + after;
        if (length(sum) < 1e-6f) continue;
        const Vec3 miter = normalize(sum);
        const Vec3 one = length(before) > 0.0f ? before : after;
        out[i] = line[i] + miter * (side / std::max(dot(miter, one), 0.25f));
    }
    return out;
}

// A stretch of the line, measured along it: in space when the copies tilt, on the ground when they stay upright
struct Run {
    std::vector<Vec3> points;
    std::vector<f32> at; // distance of each point from the start
    bool tilt = true;

    f32 measure(Vec3 d) const { return tilt ? length(d) : std::sqrt(d.x * d.x + d.z * d.z); }
    void add(Vec3 p) {
        const f32 step = points.empty() ? 0.0f : measure(p - points.back());
        at.push_back(at.empty() ? 0.0f : at.back() + step);
        points.push_back(p);
    }
    f32 total() const { return at.empty() ? 0.0f : at.back(); }
    Vec3 point(f32 s) const {
        const size_t i = static_cast<size_t>(std::upper_bound(at.begin(), at.end(), s) - at.begin());
        if (i == 0) return points.front();
        if (i >= points.size()) return points.back();
        const f32 span = at[i] - at[i - 1];
        return points[i - 1] + (points[i] - points[i - 1]) * (span > 0.0f ? (s - at[i - 1]) / span : 0.0f);
    }
};

} // namespace

std::vector<Vec3> pathLine(const Scene& scene, const Entity& path) {
    const Transform w = worldTransform(scene, path);
    std::vector<Vec3> control;
    for (const Vec3& p : parsePathPoints(path.field("points"))) control.push_back(w.position + rotate(w.rotation, {p.x * w.scale.x, p.y * w.scale.y, p.z * w.scale.z}));
    const bool closed = path.field("closed") == "true" && control.size() >= 3;
    const std::string steps = path.field("smoothSteps");
    std::vector<Vec3> line = path.field("smooth") == "true" ? smoothPathPoints(control, closed, steps.empty() ? 8 : std::atoi(steps.c_str())) : control;
    if (closed) line.push_back(line.front());
    return line;
}

int pathStretchAxis(const PathPlaceOptions& options) { return options.forward % 2 ? 0 : 2; }

f32 pathModelLength(Vec3 lo, Vec3 hi, const PathPlaceOptions& options) { return pathStretchAxis(options) == 0 ? hi.x - lo.x : hi.z - lo.z; }

std::vector<PathPiece> piecesAlongPath(const Scene& scene, const Entity& path, Vec3 lo, Vec3 hi, bool standOn, const PathPlaceOptions& options) {
    std::vector<PathPiece> pieces;
    std::vector<Vec3> line;
    for (const Vec3& p : pathLine(scene, path))
        if (line.empty() || length(p - line.back()) > 1e-4f) line.push_back(p);
    const bool closed = line.size() > 3 && length(line.front() - line.back()) <= 1e-4f;
    if (closed) line.pop_back();
    if (line.size() < 2) return pieces;
    if (options.side != 0.0f) line = offsetLine(line, closed, options.side);
    if (closed) line.push_back(line.front());

    const bool endToEnd = options.spacing <= 0.0f;
    const f32 modelLength = pathModelLength(lo, hi, options);
    const f32 spacing = endToEnd ? modelLength : std::max(options.spacing, 0.05f);
    if (spacing < 0.01f) return pieces; // a flat model has no length to place end to end
    const f32 axisMiddle = pathStretchAxis(options) == 0 ? (lo.x + hi.x) * 0.5f : (lo.z + hi.z) * 0.5f;
    const f32 middle = options.forward >= 2 ? -axisMiddle : axisMiddle; // of the box, along the walking direction
    const Quat facing = turnAbout({0, 1, 0}, -0.5f * kPi * static_cast<f32>(options.forward)); // the chosen axis to +z

    std::vector<Run> runs;
    const bool corners = options.stretch && path.field("smooth") != "true";
    for (size_t i = 0; i < line.size(); ++i) {
        if (runs.empty() || (corners && i + 1 < line.size() && i > 0)) {
            if (!runs.empty()) runs.back().add(line[i]);
            runs.push_back({{}, {}, options.tilt});
        }
        runs.back().add(line[i]);
    }

    const auto put = [&](Vec3 anchor, Vec3 direction, f32 along, f32 stretch) {
        const f32 flat = std::sqrt(direction.x * direction.x + direction.z * direction.z);
        if (flat < 1e-5f && (!options.tilt || std::fabs(direction.y) < 1e-5f)) return;
        const Quat heading = normalizeQuat(mul(turnAbout({0, 1, 0}, std::atan2(direction.x, direction.z)),
                                               turnAbout({1, 0, 0}, options.tilt ? -std::atan2(direction.y, flat) : 0.0f)));
        const f32 lift = options.height - (standOn ? lo.y : 0.0f);
        pieces.push_back({anchor + rotate(heading, {0.0f, lift, -along * stretch}), normalizeQuat(mul(heading, facing)), stretch});
    };

    for (size_t r = 0; r < runs.size(); ++r) {
        const Run& run = runs[r];
        const f32 total = run.total();
        if (total < 1e-4f) continue;
        const f32 fit = std::min(total / spacing, static_cast<f32>(kMaxPathPieces + 1));
        const size_t count = options.stretch ? static_cast<size_t>(std::max(1L, std::lround(fit))) : static_cast<size_t>(fit + 1e-4f);
        const f32 step = options.stretch ? total / static_cast<f32>(count) : spacing;
        if (endToEnd) {
            for (size_t i = 0; i < count && pieces.size() <= kMaxPathPieces; ++i) {
                const Vec3 a = run.point(step * static_cast<f32>(i)), b = run.point(step * static_cast<f32>(i + 1));
                put((a + b) * 0.5f, b - a, middle, options.stretch ? run.measure(b - a) / modelLength : 1.0f);
            }
        } else {
            // One at each step from the start; the end of an open path gets one too (of a closed one it is the start)
            const bool end = !closed && r + 1 == runs.size();
            size_t copies = count;
            if (options.stretch) copies += end ? 1 : 0;
            else copies = static_cast<size_t>((closed ? fit - 1e-4f : fit + 1e-4f)) + 1;
            for (size_t i = 0; i < copies && pieces.size() <= kMaxPathPieces; ++i) {
                const f32 s = std::min(step * static_cast<f32>(i), total);
                const f32 h = std::min(0.05f, total * 0.5f);
                const f32 from = std::clamp(s - h, 0.0f, total - h);
                put(run.point(s), run.point(std::min(s + h, total)) - run.point(from), 0.0f, 1.0f);
            }
        }
    }
    return pieces;
}

std::vector<size_t> stretchPrefab(Scene& prefab, int axis, f32 factor) {
    std::vector<size_t> scaled;
    if (std::fabs(factor - 1.0f) < 1e-4f) return scaled;
    const auto component = [](Vec3& v, int i) -> f32& { return i == 0 ? v.x : i == 1 ? v.y : v.z; };
    for (size_t i = 0; i < prefab.entities.size(); ++i) {
        Entity& e = prefab.entities[i];
        if (e.parent) continue;
        component(e.position, axis) *= factor;
        // The object's own axis that lies closest to the stretched one
        Vec3 local = rotate(Quat{-e.rotation.x, -e.rotation.y, -e.rotation.z, e.rotation.w}, axis == 0 ? Vec3{1, 0, 0} : Vec3{0, 0, 1});
        int best = 0;
        for (int k = 1; k < 3; ++k)
            if (std::fabs(component(local, k)) > std::fabs(component(local, best))) best = k;
        component(e.scale, best) *= factor;
        scaled.push_back(i);
    }
    return scaled;
}

std::string pathSetFolder(const Entity& path) {
    std::string name = path.name;
    std::replace(name.begin(), name.end(), '/', '-');
    return kFolderRoot + name + " #" + std::to_string(path.id);
}

std::vector<u32> pathSet(const Scene& scene, u32 pathId) {
    const std::string root = kFolderRoot, tail = " #" + std::to_string(pathId);
    std::vector<u32> ids;
    for (const Entity& e : scene.entities)
        if (e.id != pathId && e.folder.size() >= root.size() + tail.size() && e.folder.compare(0, root.size(), root) == 0 &&
            e.folder.compare(e.folder.size() - tail.size(), tail.size(), tail) == 0 && !isDescendant(scene, pathId, e.id))
            ids.push_back(e.id);
    return ids;
}

void removePathSet(SceneEdit& edit, const Scene& scene, u32 pathId) {
    const std::vector<u32> ids = pathSet(scene, pathId);
    const auto inSet = [&](u32 id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    std::vector<std::pair<u32, Transform>> keep; // others under them
    for (const Entity& e : scene.entities)
        if (!inSet(e.id) && inSet(e.parent)) keep.push_back({e.id, worldTransform(scene, e)});
    for (const auto& [id, world] : keep) {
        edit.setParent(id, 0);
        edit.setTransform(id, world);
    }
    for (const u32 id : ids) edit.remove(id);
}

} // namespace mkrender::tool
