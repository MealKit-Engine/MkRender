#pragma once

#include "mkrender/Math.h"

#include <algorithm>
#include <array>
#include <vector>

// Software occlusion culling (CPU). Boxes named as occluders (walls, buildings: DrawList::addOccluder) are drawn into a small depth buffer, and an instance whose
// bounds lie wholly behind them is not drawn. Conservative in both directions, so nothing visible disappears: an occluder only covers the pixels it covers
// completely, at the farthest depth it has there, and an instance is tested with its nearest depth over every pixel it touches. Occluders must be solid and
// opaque all over. Reversed-Z (a larger depth is nearer), row vector convention, like Frustum
namespace mkrender {

class OcclusionBuffer {
public:
    static constexpr int kWidth = 256, kHeight = 144;

    void begin(const Mat4& viewProj) {
        m_viewProj = viewProj;
        m_depth.assign(kWidth * kHeight, -1.0e30f);
        m_any = false;
    }
    bool empty() const { return !m_any; }

    // A box by its corners: bit 0 of the index picks the +x side, bit 1 +y, bit 2 +z. A face reaching behind the camera is left out
    void addBox(const std::array<Vec3, 8>& corners) {
        static constexpr int kFaces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        Point p[8];
        for (int i = 0; i < 8; ++i) p[i] = project(corners[static_cast<size_t>(i)]);
        for (const auto& f : kFaces)
            if (p[f[0]].ok && p[f[1]].ok && p[f[2]].ok && p[f[3]].ok) addQuad({p[f[0]], p[f[1]], p[f[2]], p[f[3]]});
    }

    // False only when the sphere is certainly hidden behind the occluders
    bool sphereVisible(Vec3 center, f32 radius) const {
        if (!m_any) return true;
        f32 x0 = 1.0e30f, y0 = 1.0e30f, x1 = -1.0e30f, y1 = -1.0e30f, nearest = -1.0e30f;
        for (int i = 0; i < 8; ++i) { // the box around the sphere
            const Point p = project({center.x + (i & 1 ? radius : -radius), center.y + (i & 2 ? radius : -radius), center.z + (i & 4 ? radius : -radius)});
            if (!p.ok) return true;
            x0 = std::min(x0, p.x), x1 = std::max(x1, p.x), y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
            nearest = std::max(nearest, p.z);
        }
        if (x1 <= 0.0f || y1 <= 0.0f || x0 >= kWidth || y0 >= kHeight) return true; // off screen: the frustum's business
        const int left = std::max(static_cast<int>(x0), 0), right = std::min(static_cast<int>(x1), kWidth - 1);
        const int top = std::max(static_cast<int>(y0), 0), bottom = std::min(static_cast<int>(y1), kHeight - 1);
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x)
                if (m_depth[static_cast<size_t>(y * kWidth + x)] <= nearest) return true;
        return false;
    }

private:
    struct Point {
        f32 x = 0, y = 0, z = 0; // buffer pixels, depth
        bool ok = false;         // in front of the camera
    };

    Point project(Vec3 v) const {
        const f32 (*m)[4] = m_viewProj.m;
        const auto col = [&](int c) { return v.x * m[0][c] + v.y * m[1][c] + v.z * m[2][c] + m[3][c]; };
        const f32 w = col(3);
        if (w < 1.0e-3f) return {};
        return {(col(0) / w * 0.5f + 0.5f) * kWidth, (0.5f - col(1) / w * 0.5f) * kHeight, col(2) / w, true};
    }

    // A convex, flat quad. Depth is linear in screen space across it
    void addQuad(const std::array<Point, 4>& q) {
        f32 area = 0.0f, x0 = q[0].x, x1 = q[0].x, y0 = q[0].y, y1 = q[0].y;
        for (size_t i = 0; i < 4; ++i) {
            const Point &a = q[i], &b = q[(i + 1) % 4];
            area += a.x * b.y - b.x * a.y;
            x0 = std::min(x0, a.x), x1 = std::max(x1, a.x), y0 = std::min(y0, a.y), y1 = std::max(y1, a.y);
        }
        if (std::abs(area) < 2.0f) return; // edge on or tiny
        const f32 sign = area > 0.0f ? 1.0f : -1.0f;
        // The depth plane z = z0 + dx (x - x0) + dy (y - y0), from the corner triple that spans the most
        const Point &a = q[0], &b = q[1], &c = q[2], &d = q[3];
        const f32 det1 = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y), det2 = (c.x - a.x) * (d.y - a.y) - (d.x - a.x) * (c.y - a.y);
        const bool first = std::abs(det1) >= std::abs(det2);
        const Point &u = first ? b : c, &v = first ? c : d;
        const f32 det = first ? det1 : det2;
        if (std::abs(det) < 1.0e-6f) return;
        const f32 dx = ((u.z - a.z) * (v.y - a.y) - (v.z - a.z) * (u.y - a.y)) / det;
        const f32 dy = ((v.z - a.z) * (u.x - a.x) - (u.z - a.z) * (v.x - a.x)) / det;
        const int left = std::max(static_cast<int>(std::max(x0, 0.0f)), 0), right = std::min(static_cast<int>(std::min(x1, static_cast<f32>(kWidth))), kWidth - 1);
        const int top = std::max(static_cast<int>(std::max(y0, 0.0f)), 0), bottom = std::min(static_cast<int>(std::min(y1, static_cast<f32>(kHeight))), kHeight - 1);
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x) {
                bool covered = true;
                for (int k = 0; k < 4 && covered; ++k) { // all four pixel corners inside every edge
                    const f32 px = static_cast<f32>(x + (k & 1)), py = static_cast<f32>(y + (k >> 1));
                    for (size_t i = 0; i < 4 && covered; ++i) {
                        const Point &e0 = q[i], &e1 = q[(i + 1) % 4];
                        covered = ((e1.x - e0.x) * (py - e0.y) - (e1.y - e0.y) * (px - e0.x)) * sign >= 0.0f;
                    }
                }
                if (!covered) continue;
                const f32 farthest = a.z + dx * (static_cast<f32>(x) - a.x) + dy * (static_cast<f32>(y) - a.y) + std::min(dx, 0.0f) + std::min(dy, 0.0f);
                f32& stored = m_depth[static_cast<size_t>(y * kWidth + x)];
                stored = std::max(stored, farthest);
                m_any = true;
            }
    }

    Mat4 m_viewProj;
    std::vector<f32> m_depth;
    bool m_any = false;
};

} // namespace mkrender
