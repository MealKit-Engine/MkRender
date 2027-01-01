#include "PickMesh.h"

#include "mkrender/Renderer.h"

#include <algorithm>
#include <cmath>

namespace mkrender::tool {
namespace {

constexpr u32 kLeaf = 8; // triangles

Vec3 transform(const BoneMatrix& m, Vec3 p) {
    const auto row = [&](int i) { return m.rows[i][0] * p.x + m.rows[i][1] * p.y + m.rows[i][2] * p.z + m.rows[i][3]; };
    return {row(0), row(1), row(2)};
}

} // namespace

void PickMesh::Box::add(Vec3 p) {
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
}

PickMesh::PickMesh(const MeshData& mesh, const std::vector<MaterialData>& materials) {
    m_points.reserve(mesh.vertices.size());
    for (const Vertex& v : mesh.vertices) m_points.push_back(v.position);
    const auto has = [&](u32 vertex, u32 feature) {
        const u16 material = mesh.vertices[vertex].material;
        return material < materials.size() && (materials[material].features & feature) != 0;
    };
    // The magic look (static, translucent and glowing) and water are drawn with both faces (Renderer.cpp "magic")
    const auto magic = [&](u32 vertex) {
        if (!mesh.skin.empty() || !has(vertex, kMaterialBlend | kMaterialWater) || has(vertex, kMaterialLitBlend)) return false;
        const f32* e = materials[mesh.vertices[vertex].material].emissive;
        return has(vertex, kMaterialWater) || e[0] > 0.0f || e[1] > 0.0f || e[2] > 0.0f;
    };
    m_triangles.reserve(mesh.indices.size() / 3);
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Triangle t{mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2], false};
        if (std::max({t.a, t.b, t.c}) >= m_points.size()) continue;
        m_triangles.push_back(t);
        m_triangles.back().bothSides = has(t.a, kMaterialDoubleSided) || magic(t.a);
    }
    if (m_triangles.empty()) return;
    if (mesh.skin.size() == m_points.size()) {
        m_skin = mesh.skin;
        for (size_t i = 0; i < m_skin.size(); ++i) {
            for (int k = 0; k < 4; ++k) {
                if (((m_skin[i].weights >> (k * 8)) & 0xFFu) == 0) continue;
                const u32 joint = (m_skin[i].joints >> (k * 8)) & 0xFFu;
                if (joint >= m_jointBoxes.size()) m_jointBoxes.resize(joint + 1);
                m_jointBoxes[joint].add(m_points[i]);
            }
        }
        return;
    }
    std::vector<Vec3> centers;
    centers.reserve(m_triangles.size());
    for (const Triangle& t : m_triangles) centers.push_back((m_points[t.a] + m_points[t.b] + m_points[t.c]) * (1.0f / 3.0f));
    m_nodes.reserve(m_triangles.size() / kLeaf * 4 + 1);
    m_nodes.emplace_back();
    split(0, 0, static_cast<u32>(m_triangles.size()), centers);
}

// Halves at the middle triangle along the longest side, so the depth stays at log2 of the count whatever the model looks like
void PickMesh::split(u32 node, u32 first, u32 count, std::vector<Vec3>& centers) {
    Box box, middle;
    for (u32 i = first; i < first + count; ++i) {
        for (u32 p : {m_triangles[i].a, m_triangles[i].b, m_triangles[i].c}) box.add(m_points[p]);
        middle.add(centers[i]);
    }
    m_nodes[node].box = box;
    if (count <= kLeaf) {
        m_nodes[node].first = first;
        m_nodes[node].count = count;
        return;
    }
    const Vec3 size = middle.hi - middle.lo;
    const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
    std::vector<u32> order(count);
    for (u32 i = 0; i < count; ++i) order[i] = first + i;
    const u32 half = count / 2;
    std::nth_element(order.begin(), order.begin() + half, order.end(), [&](u32 a, u32 b) { return (&centers[a].x)[axis] < (&centers[b].x)[axis]; });
    std::vector<Triangle> triangles(count);
    std::vector<Vec3> moved(count);
    for (u32 i = 0; i < count; ++i) triangles[i] = m_triangles[order[i]], moved[i] = centers[order[i]];
    std::copy(triangles.begin(), triangles.end(), m_triangles.begin() + first);
    std::copy(moved.begin(), moved.end(), centers.begin() + first);
    m_nodes.emplace_back();
    split(static_cast<u32>(m_nodes.size()) - 1, first, half, centers);
    m_nodes[node].first = static_cast<u32>(m_nodes.size());
    m_nodes.emplace_back();
    split(m_nodes[node].first, first + half, count - half, centers);
}

bool PickMesh::hitsBox(const Box& box, Vec3 origin, Vec3 direction, f32 nearest) {
    f32 t0 = 0.0f, t1 = nearest;
    for (int a = 0; a < 3; ++a) {
        const f32 o = (&origin.x)[a], d = (&direction.x)[a], lo = (&box.lo.x)[a], hi = (&box.hi.x)[a];
        if (d == 0.0f) {
            if (o < lo || o > hi) return false;
            continue;
        }
        const f32 a0 = (lo - o) / d, a1 = (hi - o) / d;
        t0 = std::max(t0, std::min(a0, a1));
        t1 = std::min(t1, std::max(a0, a1));
    }
    return t0 <= t1 * (1.0f + 1e-5f) + 1e-6f; // a flat box is hit too, whatever the rounding does
}

// Moeller-Trumbore. Front faces are clockwise seen from the front with y up, z forward: cross(b - a, c - a) points at the viewer
bool PickMesh::hitTriangle(const Triangle& t, const std::vector<Vec3>& points, Vec3 origin, Vec3 direction, bool mirrored, f32& nearest) {
    const Vec3 a = points[t.a], ab = points[t.b] - a, ac = points[t.c] - a;
    const Vec3 p = cross(direction, ac);
    const f32 det = dot(ab, p); // -dot(direction, normal): above 0 from the front
    if (det == 0.0f || (!t.bothSides && (det > 0.0f) == mirrored)) return false;
    const f32 inv = 1.0f / det;
    const Vec3 s = origin - a;
    const f32 u = dot(s, p) * inv;
    if (!(u >= 0.0f && u <= 1.0f)) return false;
    const Vec3 q = cross(s, ab);
    const f32 v = dot(direction, q) * inv;
    if (!(v >= 0.0f && u + v <= 1.0f)) return false;
    const f32 hit = dot(ac, q) * inv;
    if (!(hit >= 0.0f && hit < nearest)) return false;
    nearest = hit;
    return true;
}

f32 PickMesh::ray(Vec3 origin, Vec3 direction, bool mirrored, Vec3* normal) const {
    f32 nearest = 1e30f;
    const Triangle* face = nullptr;
    u32 stack[64]; // the depth is log2 of the triangle count
    u32 waiting = 0;
    if (!m_nodes.empty()) stack[waiting++] = 0;
    while (waiting) {
        const u32 index = stack[--waiting];
        const Node& node = m_nodes[index];
        if (!hitsBox(node.box, origin, direction, nearest)) continue;
        if (node.count) {
            for (u32 i = node.first; i < node.first + node.count; ++i)
                if (hitTriangle(m_triangles[i], m_points, origin, direction, mirrored, nearest)) face = &m_triangles[i];
        } else {
            stack[waiting++] = node.first;
            stack[waiting++] = index + 1;
        }
    }
    if (face && normal) {
        *normal = normalize(cross(m_points[face->b] - m_points[face->a], m_points[face->c] - m_points[face->a]));
        if (dot(*normal, direction) > 0.0f) *normal = *normal * -1.0f;
    }
    return nearest < 1e29f ? nearest : -1.0f;
}

f32 PickMesh::raySkinned(Vec3 origin, Vec3 direction, const std::vector<BoneMatrix>& palette, bool mirrored) const {
    if (m_skin.empty()) return ray(origin, direction, mirrored);
    // A posed point lies between where its joints put it, so inside the box around all posed joint boxes
    Box posed;
    for (size_t j = 0; j < m_jointBoxes.size() && j < palette.size(); ++j) {
        const Box& b = m_jointBoxes[j];
        if (b.lo.x > b.hi.x) continue; // moves nothing
        for (int k = 0; k < 8; ++k) posed.add(transform(palette[j], {(k & 1) ? b.hi.x : b.lo.x, (k & 2) ? b.hi.y : b.lo.y, (k & 4) ? b.hi.z : b.lo.z}));
    }
    if (posed.lo.x > posed.hi.x || !hitsBox(posed, origin, direction, 1e30f)) return -1.0f;
    std::vector<Vec3> points(m_points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        for (int k = 0; k < 4; ++k) {
            const f32 weight = static_cast<f32>((m_skin[i].weights >> (k * 8)) & 0xFFu) / 255.0f;
            const u32 joint = (m_skin[i].joints >> (k * 8)) & 0xFFu;
            if (weight > 0.0f && joint < palette.size()) points[i] += transform(palette[joint], m_points[i]) * weight;
        }
    }
    f32 nearest = 1e30f;
    for (const Triangle& t : m_triangles) hitTriangle(t, points, origin, direction, mirrored, nearest);
    return nearest < 1e29f ? nearest : -1.0f;
}

} // namespace mkrender::tool
