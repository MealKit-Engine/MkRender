#include "CollisionShape.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace mkrender::tool {
namespace {

constexpr size_t kMaxHullPoints = 1024; // the engine's (asset/ModelImport.cpp)

struct D3 {
    double x, y, z;
};
D3 sub(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double len(D3 a) { return std::sqrt(dot(a, a)); }

struct Face {
    u32 v[3];
    D3 n; // unit, outwards
    double d;
};

std::vector<Vec3> boxEdges(const std::vector<Vec3>& points) {
    Vec3 lo = points[0], hi = points[0];
    for (const Vec3& p : points) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    std::vector<Vec3> out;
    for (int i = 0; i < 8; ++i)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit))
                for (int c : {i, i | bit}) out.push_back({(c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z});
    return out;
}

constexpr size_t kMaxEdgeTriangles = 8000; // more lines than this slow the view and show nothing

// A scene object's rotation in degrees (z, then x, then y), applied to a point
Vec3 turned(Vec3 degrees, Vec3 v) {
    const auto about = [](Vec3 axis, f32 deg, Vec3 p) {
        const f32 half = deg * 3.14159265358979f / 360.0f, s = std::sin(half);
        return rotate(Quat{axis.x * s, axis.y * s, axis.z * s, std::cos(half)}, p);
    };
    return about({0, 1, 0}, degrees.y, about({1, 0, 0}, degrees.x, about({0, 0, 1}, degrees.z, v)));
}

Vec3 times(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

// Part of a circle of this radius about center in the plane of u and v
void arc(std::vector<Vec3>& out, Vec3 center, Vec3 u, Vec3 v, f32 radius, int from, int to) {
    constexpr int kSegments = 24;
    const auto at = [&](int i) {
        const f32 a = 6.2831853071796f * static_cast<f32>(i) / kSegments;
        return center + u * (std::cos(a) * radius) + v * (std::sin(a) * radius);
    };
    for (int i = from; i < to; ++i) out.push_back(at(i)), out.push_back(at(i + 1));
}

// One primitive under an object's scale, as asset/ModelCollision.h stretches it
void shapeLines(std::vector<Vec3>& out, const ImportShape& p, Vec3 scale) {
    const Vec3 s{std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z)};
    const Vec3 center = times(p.center, scale);
    if (p.type == ShapeType::Box) { // the corners stretched: the same as the engine's box or, turned under an uneven scale, its hull
        for (int i = 0; i < 8; ++i)
            for (int bit = 1; bit < 8; bit <<= 1)
                if (!(i & bit))
                    for (int c : {i, i | bit}) {
                        const Vec3 half = p.size * 0.5f;
                        const Vec3 corner{(c & 1) ? half.x : -half.x, (c & 2) ? half.y : -half.y, (c & 4) ? half.z : -half.z};
                        out.push_back(times(p.center + turned(p.rotation, corner), scale));
                    }
        return;
    }
    Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    f32 radius = p.radius, halfHeight = 0.0f;
    if (p.type == ShapeType::Sphere) {
        radius *= std::max({s.x, s.y, s.z});
    } else {
        const Vec3 up = times(turned(p.rotation, {0, 1, 0}), s);
        const f32 along = length(up);
        halfHeight = std::max(p.height * 0.5f - p.radius, 0.0f) * along;
        radius *= std::max(length(times(turned(p.rotation, {1, 0, 0}), s)), length(times(turned(p.rotation, {0, 0, 1}), s)));
        const bool isTurned = p.rotation.x != 0 || p.rotation.y != 0 || p.rotation.z != 0;
        if (isTurned && along > 1.0e-6f) { // from +y onto the stretched axis, by the shortest way
            const Vec3 to = times(turned(p.rotation, {0, 1, 0}), scale) * (1.0f / along);
            Quat q{to.z, 0.0f, -to.x, 1.0f + to.y};
            const f32 l = std::sqrt(q.x * q.x + q.z * q.z + q.w * q.w);
            q = to.y < -0.9999f || l < 1.0e-6f ? Quat{1.0f, 0.0f, 0.0f, 0.0f} : Quat{q.x / l, 0.0f, q.z / l, q.w / l};
            x = rotate(q, x), y = rotate(q, y), z = rotate(q, z);
        }
    }
    const Vec3 top = center + y * halfHeight, bottom = center - y * halfHeight;
    arc(out, top, x, z, radius, 0, 24);
    if (halfHeight > 0.0f) {
        arc(out, bottom, x, z, radius, 0, 24);
        for (const Vec3& side : {x, -x, z, -z}) out.push_back(top + side * radius), out.push_back(bottom + side * radius);
    }
    for (const Vec3& side : {x, z}) {
        arc(out, top, side, y, radius, 0, 12);
        arc(out, bottom, side, y, radius, 12, 24);
    }
}

} // namespace

std::vector<Vec3> meshEdges(const MeshData& mesh) {
    const size_t triangles = mesh.indices.size() / 3, stride = std::max<size_t>(1, (triangles + kMaxEdgeTriangles - 1) / kMaxEdgeTriangles);
    std::vector<std::pair<u32, u32>> edges;
    for (size_t t = 0; t < triangles; t += stride)
        for (int e = 0; e < 3; ++e) {
            const u32 a = mesh.indices[t * 3 + e], b = mesh.indices[t * 3 + (e + 1) % 3];
            edges.emplace_back(std::min(a, b), std::max(a, b));
        }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    std::vector<Vec3> out;
    out.reserve(edges.size() * 2);
    for (const auto& [a, b] : edges) out.push_back(mesh.vertices[a].position), out.push_back(mesh.vertices[b].position);
    return out;
}

ImportShape fittedShape(ShapeType type, Vec3 lo, Vec3 hi) {
    ImportShape p;
    p.type = type;
    p.center = (lo + hi) * 0.5f;
    const Vec3 half = (hi - lo) * 0.5f;
    p.size = {std::max(half.x * 2.0f, 0.01f), std::max(half.y * 2.0f, 0.01f), std::max(half.z * 2.0f, 0.01f)};
    p.radius = std::max(type == ShapeType::Sphere ? std::max({half.x, half.y, half.z}) : std::max(half.x, half.z), 0.01f);
    p.height = 2.0f * std::max(half.y, p.radius);
    return p;
}

std::vector<Vec3> collisionLines(const ImportSettings& settings, const CollisionModel& model, Vec3 scale) {
    std::vector<Vec3> out;
    switch (settings.kind) {
    case CollisionKind::None: return out;
    case CollisionKind::Shapes:
        for (const ImportShape& p : settings.shapes) shapeLines(out, p, scale);
        return out;
    case CollisionKind::Box: shapeLines(out, fittedShape(ShapeType::Box, model.boundsMin, model.boundsMax), scale); return out;
    case CollisionKind::Sphere: shapeLines(out, fittedShape(ShapeType::Sphere, model.boundsMin, model.boundsMax), scale); return out;
    case CollisionKind::Capsule: shapeLines(out, fittedShape(ShapeType::Capsule, model.boundsMin, model.boundsMax), scale); return out;
    case CollisionKind::Hull:
    case CollisionKind::Mesh: break;
    }
    const std::vector<Vec3>* edges = settings.kind == CollisionKind::Mesh && model.mesh && !model.mesh->empty() ? model.mesh : model.hull;
    if (edges)
        for (const Vec3& p : *edges) out.push_back(times(p, scale));
    return out;
}

std::vector<Vec3> collisionHullPoints(const MeshData& mesh) {
    std::vector<Vec3> out;
    const size_t stride = std::max<size_t>(1, mesh.vertices.size() / kMaxHullPoints);
    for (size_t i = 0; i < mesh.vertices.size(); i += stride) out.push_back(mesh.vertices[i].position);
    return out;
}

std::vector<Vec3> hullEdges(const std::vector<Vec3>& points) {
    if (points.empty()) return {};
    std::vector<D3> p;
    p.reserve(points.size());
    for (const Vec3& v : points) p.push_back({v.x, v.y, v.z});
    const u32 n = static_cast<u32>(p.size());

    // A first tetrahedron from points far apart
    u32 a = 0, b = 0, c = 0, d = 0;
    for (u32 i = 1; i < n; ++i)
        if (len(sub(p[i], p[a])) > len(sub(p[b], p[a]))) b = i;
    const double size = len(sub(p[b], p[a])), eps = std::max(size, 1e-3) * 1e-5;
    if (size <= eps) return boxEdges(points);
    const D3 ab = sub(p[b], p[a]);
    double best = 0.0;
    for (u32 i = 0; i < n; ++i)
        if (const double h = len(cross(ab, sub(p[i], p[a]))) / size; h > best) best = h, c = i;
    if (best <= eps) return boxEdges(points);
    D3 base = cross(ab, sub(p[c], p[a]));
    const double baseLength = len(base);
    base = {base.x / baseLength, base.y / baseLength, base.z / baseLength};
    best = 0.0;
    for (u32 i = 0; i < n; ++i)
        if (const double h = std::fabs(dot(base, sub(p[i], p[a]))); h > best) best = h, d = i;
    if (best <= eps) return boxEdges(points);

    const D3 inside{(p[a].x + p[b].x + p[c].x + p[d].x) * 0.25, (p[a].y + p[b].y + p[c].y + p[d].y) * 0.25,
                    (p[a].z + p[b].z + p[c].z + p[d].z) * 0.25};
    std::vector<Face> faces;
    const auto addFace = [&](u32 i, u32 j, u32 k) {
        Face f{{i, j, k}, cross(sub(p[j], p[i]), sub(p[k], p[i])), 0.0};
        const double l = len(f.n);
        if (l <= 0.0) return;
        f.n = {f.n.x / l, f.n.y / l, f.n.z / l};
        if (dot(f.n, sub(inside, p[i])) > 0.0) std::swap(f.v[1], f.v[2]), f.n = {-f.n.x, -f.n.y, -f.n.z};
        f.d = dot(f.n, p[i]);
        faces.push_back(f);
    };
    addFace(a, b, c), addFace(a, b, d), addFace(a, c, d), addFace(b, c, d);

    // Every point outside replaces the faces it sees with a fan from their rim to itself
    std::vector<Face> keep, seen;
    for (u32 i = 0; i < n; ++i) {
        keep.clear();
        seen.clear();
        for (const Face& f : faces) (dot(f.n, p[i]) - f.d > eps ? seen : keep).push_back(f);
        if (seen.empty()) continue;
        std::map<std::pair<u32, u32>, int> rim; // directed edges of the seen faces
        for (const Face& f : seen)
            for (int e = 0; e < 3; ++e) ++rim[{f.v[e], f.v[(e + 1) % 3]}];
        faces.swap(keep);
        for (const auto& [edge, count] : rim)
            if (!rim.count({edge.second, edge.first})) addFace(edge.first, edge.second, i);
    }

    // An edge between two faces in one plane is a diagonal: not drawn
    std::map<std::pair<u32, u32>, std::vector<D3>> edges;
    for (const Face& f : faces)
        for (int e = 0; e < 3; ++e) {
            const u32 from = f.v[e], to = f.v[(e + 1) % 3];
            edges[{std::min(from, to), std::max(from, to)}].push_back(f.n);
        }
    std::vector<Vec3> out;
    for (const auto& [edge, normals] : edges) {
        if (normals.size() == 2 && dot(normals[0], normals[1]) > 0.99999) continue;
        out.push_back(points[edge.first]);
        out.push_back(points[edge.second]);
    }
    return out;
}

} // namespace mkrender::tool
