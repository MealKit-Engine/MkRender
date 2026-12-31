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

} // namespace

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
