#pragma once

#include "mkrender/Culling.h"
#include "mkrender/DrawList.h"
#include "mkrender/Math.h"
#include "mkrender/Renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

// Virtual sun shadows (Renderer::setVirtualShadows), the CPU side: which pages of the clipmap levels the view needs, which of them are still
// right in the cache, and the page table the shader reads (Forward.hlsl virtualShadow). A page is a depth target of its own, so one page can be
// cleared and drawn without touching the others on every backend; the page table holds its texture index
namespace mkrender {

inline u64 hashBytes(u64 h, const void* data, size_t bytes) {
    const u8* p = static_cast<const u8*>(data);
    for (; bytes >= 8; p += 8, bytes -= 8) {
        u64 w;
        std::memcpy(&w, p, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    u64 w = 0;
    if (bytes) std::memcpy(&w, p, bytes);
    h = (h ^ w ^ bytes) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 32);
}

struct VirtualShadowPages {
    static constexpr u32 kPageTexels = 512, kBorder = 4; // the border lets the filter read across a page's edge (Forward.hlsl)
    static constexpr u32 kWindow = 16;                   // the table covers kWindow × kWindow pages per level
    static constexpr u32 kMaxLevels = 6;
    static constexpr u32 kNone = 0xFFFFFFFFu;

    // As the shader reads it (ByteAddressBuffer)
    struct Table {
        f32 right[3], distance;
        f32 up[3], zFar;
        f32 forward[3], range;
        struct Level {
            i32 originX, originY;
            f32 pageWorld, texel;
        } levels[kMaxLevels];
        u32 entries[kMaxLevels][kWindow * kWindow]; // texture index of the page, kNone = no page
    };
    static_assert(sizeof(Table) == 48 + 16 * kMaxLevels + 4 * kWindow * kWindow * kMaxLevels);

    struct Page {
        mkrhi::RenderTarget target;
        u32 texture = 0;
        u64 id = 0;       // which part of the world (level, x, y), 0 = free
        u64 content = 0;  // hash of what is drawn in it, 0 = nothing valid
        u64 wanted = 0;   // hash of what should be in it this frame
        u64 used = 0;     // last plan that needed it
    };
    struct Draw {
        u32 page;
        Mat4 viewProj;
    };

    VirtualShadowSettings settings;
    VirtualShadowStats stats;
    std::vector<Page> pages;
    std::vector<Draw> draws; // this view's pages to draw
    u64 plans = 0;
    // Of this view, set by beginView: the camera and the table's place in the upload ring
    u8* upload = nullptr;
    Vec3 eye, toSun, ahead, rays[4]; // rays: movement per unit of forward distance
    f32 distance = 0.0f;

    void invalidate() {
        for (Page& p : pages) p.content = 0;
    }

    // bounds(mesh) → BoundingSphere, casts(mesh) → whether it throws a shadow. global: hash of what every page depends on (materials, wind).
    // makePage(Page&) creates its depth target, false when that fails. Fills draws and the table
    template <class Bounds, class Casts, class MakePage>
    void plan(const DrawList& list, size_t meshCount, const Frustum& camera, u64 global, const Bounds& bounds, const Casts& casts,
              const MakePage& makePage) {
        draws.clear();
        stats = {};
        ++plans;
        if (!upload) return;
        const u32 levels = std::clamp<u32>(settings.levels, 1, kMaxLevels);
        const Vec3 up0 = std::abs(toSun.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        const Mat4 lightView = lookAtLH({}, toSun * -1.0f, up0);
        const Vec3 right{lightView.m[0][0], lightView.m[1][0], lightView.m[2][0]};
        const Vec3 up{lightView.m[0][1], lightView.m[1][1], lightView.m[2][1]};
        const Vec3 forward{lightView.m[0][2], lightView.m[1][2], lightView.m[2][2]};
        // The depth range moves in 50 m steps, so a moving camera keeps its pages. 100 m more toward the light, like the cascades
        const f32 step = 50.0f;
        const f32 zCenter = std::floor(dot(eye, forward) / step) * step;
        const f32 zNear = zCenter - distance - 100.0f, zFar = zCenter + distance + step;

        Table table{};
        std::memset(table.entries, 0xFF, sizeof(table.entries));
        const auto put = [](f32 (&to)[3], Vec3 v) { to[0] = v.x, to[1] = v.y, to[2] = v.z; };
        put(table.right, right), put(table.up, up), put(table.forward, forward);
        table.distance = distance;
        table.zFar = zFar;
        table.range = zFar - zNear;

        struct Level {
            u64 casters[kWindow * kWindow];
            bool receiver[kWindow * kWindow], inView[kWindow * kWindow];
            f32 pageWorld, coverWorld; // without and with the border
        };
        std::vector<Level> grid(levels);
        for (u32 l = 0; l < levels; ++l) {
            Level& g = grid[l];
            std::memset(&g, 0, sizeof(g));
            const f32 texel = settings.texel * static_cast<f32>(1u << l);
            g.pageWorld = texel * static_cast<f32>(kPageTexels - 2 * kBorder);
            g.coverWorld = texel * static_cast<f32>(kPageTexels);
            // The part of the view this level serves: between these view depths, as a convex outline seen from the sun
            const f32 start = l == 0 ? 0.05f : distance / static_cast<f32>(1u << (levels - l));
            const f32 end = distance / static_cast<f32>(1u << (levels - 1 - l));
            std::vector<std::pair<f32, f32>> points;
            for (const Vec3& r : rays)
                for (const f32 d : {start, end}) {
                    const Vec3 q = eye + r * d;
                    points.push_back({dot(q, right), dot(q, up)});
                }
            std::sort(points.begin(), points.end());
            std::vector<std::pair<f32, f32>> hull(points.size() * 2);
            size_t n = 0;
            const auto turn = [](const std::pair<f32, f32>& o, const std::pair<f32, f32>& a, const std::pair<f32, f32>& b) {
                return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first);
            };
            for (size_t i = 0; i < points.size(); ++i) { // monotone chain, counterclockwise
                while (n >= 2 && turn(hull[n - 2], hull[n - 1], points[i]) <= 0.0f) --n;
                hull[n++] = points[i];
            }
            for (size_t i = points.size() - 1, lower = n + 1; i-- > 0;) {
                while (n >= lower && turn(hull[n - 2], hull[n - 1], points[i]) <= 0.0f) --n;
                hull[n++] = points[i];
            }
            hull.resize(n ? n - 1 : 0);
            f32 minU = points.front().first, maxU = points.back().first, minV = points.front().second, maxV = minV;
            for (const auto& q : points) minV = std::min(minV, q.second), maxV = std::max(maxV, q.second);
            // The window sits on the outline; a view too wide for it loses its far sides (the cascades cover them)
            const auto origin = [&](f32 lo, f32 hi) {
                const i32 a = static_cast<i32>(std::floor(lo / g.pageWorld)), b = static_cast<i32>(std::floor(hi / g.pageWorld));
                return b - a < static_cast<i32>(kWindow) ? a : a + (b - a + 1 - static_cast<i32>(kWindow)) / 2;
            };
            table.levels[l] = {origin(minU, maxU), origin(minV, maxV), g.pageWorld, texel};
            for (u32 y = 0; y < kWindow; ++y)
                for (u32 x = 0; x < kWindow; ++x) { // does the square overlap the outline: its bounds, then each edge of the outline
                    const f32 u0 = static_cast<f32>(table.levels[l].originX + static_cast<i32>(x)) * g.pageWorld, u1 = u0 + g.pageWorld;
                    const f32 v0 = static_cast<f32>(table.levels[l].originY + static_cast<i32>(y)) * g.pageWorld, v1 = v0 + g.pageWorld;
                    bool in = u1 >= minU && u0 <= maxU && v1 >= minV && v0 <= maxV;
                    for (size_t i = 0; in && i < hull.size(); ++i) {
                        const auto &a = hull[i], &b = hull[(i + 1) % hull.size()];
                        const f32 nu = a.second - b.second, nv = b.first - a.first; // points into the outline
                        in = nu * ((nu > 0.0f ? u1 : u0) - a.first) + nv * ((nv > 0.0f ? v1 : v0) - a.second) >= 0.0f;
                    }
                    g.inView[y * kWindow + x] = in;
                }
        }

        // Every instance once: it puts its hash on the pages its bounding sphere reaches (casters), and marks them as holding something to see (receivers)
        const auto add = [&](const InstanceData& inst, const BoundingSphere& b, f32 reachScale, f32 reachMore, bool caster, u64 hash) {
            const Vec3 s = inst.scale;
            const f32 radius = b.radius * reachScale * std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)}) + b.margin + reachMore;
            const Vec3 center = inst.position + rotate(inst.rotation, Vec3{b.center.x * s.x, b.center.y * s.y, b.center.z * s.z});
            const bool seen = camera.sphereVisible(center, radius);
            if (!seen && !caster) return;
            const f32 u = dot(center, right), v = dot(center, up);
            for (u32 l = 0; l < levels; ++l) {
                Level& g = grid[l];
                const f32 reach = radius + (g.coverWorld - g.pageWorld) * 0.5f;
                const f32 w = static_cast<f32>(kWindow);
                const auto cell = [&](f32 at, i32 first) { return std::clamp(std::floor(at / g.pageWorld) - static_cast<f32>(first), -1.0f, w); };
                const i32 x0 = static_cast<i32>(cell(u - reach, table.levels[l].originX)), x1 = static_cast<i32>(cell(u + reach, table.levels[l].originX));
                const i32 y0 = static_cast<i32>(cell(v - reach, table.levels[l].originY)), y1 = static_cast<i32>(cell(v + reach, table.levels[l].originY));
                for (i32 y = std::max(y0, 0); y <= std::min(y1, static_cast<i32>(kWindow) - 1); ++y)
                    for (i32 x = std::max(x0, 0); x <= std::min(x1, static_cast<i32>(kWindow) - 1); ++x) {
                        const u32 at = static_cast<u32>(y) * kWindow + static_cast<u32>(x);
                        if (seen) g.receiver[at] = true;
                        if (caster) g.casters[at] = hashBytes(g.casters[at], &hash, sizeof(hash));
                    }
            }
        };
        const auto& buckets = list.buckets();
        for (size_t mesh = 0; mesh < std::min(buckets.size(), meshCount); ++mesh) {
            const BoundingSphere b = bounds(mesh);
            const bool caster = casts(mesh);
            for (const InstanceData& inst : buckets[mesh]) add(inst, b, 1.0f, 0.0f, caster, hashBytes(mesh + 1, &inst, sizeof(inst)));
        }
        for (const DrawList::SkinnedItem& item : list.skinned()) {
            if (item.mesh >= meshCount) continue;
            u64 hash = hashBytes(item.mesh + 1, &item.instance, sizeof(InstanceData));
            hash = hashBytes(hash, list.bones(item), static_cast<size_t>(std::min(item.boneCount, kMaxSkinJoints)) * sizeof(BoneMatrix));
            const PackedOffsets* moved = list.offsets(item);
            if (moved) hash = hashBytes(hash, moved->words.data(), moved->words.size() * sizeof(u32));
            add(item.instance, bounds(item.mesh), DrawList::kSkinnedBoundsScale, moved ? moved->reach : 0.0f, true, hash);
        }

        // Needed pages, coarse levels first: when the pool runs out, what is left out has a coarser page under it
        const u32 budget = std::clamp<u32>(settings.pages, 1, 256);
        for (u32 l = levels; l-- > 0;) {
            const Level& g = grid[l];
            for (u32 at = 0; at < kWindow * kWindow; ++at) {
                if (!g.inView[at] || !g.receiver[at]) continue;
                ++stats.needed;
                const i32 px = table.levels[l].originX + static_cast<i32>(at % kWindow), py = table.levels[l].originY + static_cast<i32>(at / kWindow);
                const u64 id = (static_cast<u64>(l + 1) << 56) | (static_cast<u64>(static_cast<u32>(px) & 0xFFFFFFFu) << 28) |
                               (static_cast<u32>(py) & 0xFFFFFFFu);
                Page* page = nullptr;
                for (Page& p : pages)
                    if (p.id == id) page = &p;
                if (!page && pages.size() < budget) {
                    Page fresh;
                    if (makePage(fresh)) pages.push_back(fresh), page = &pages.back();
                }
                if (!page) { // take the page unused for the longest
                    for (size_t i = 0; i < std::min<size_t>(pages.size(), budget); ++i)
                        if (pages[i].used != plans && (!page || pages[i].used < page->used)) page = &pages[i];
                    if (page) page->content = 0;
                }
                if (!page) {
                    ++stats.missing;
                    continue;
                }
                page->id = id;
                page->used = plans;
                u64 content = hashBytes(global, &g.casters[at], sizeof(u64));
                const f32 light[6] = {toSun.x, toSun.y, toSun.z, zFar, table.range, settings.texel};
                content = hashBytes(content, light, sizeof(light)) | 1ull;
                table.entries[l][at] = page->texture;
                if (content == page->content) continue;
                page->content = content;
                const f32 half = g.coverWorld * 0.5f;
                const f32 cu = (static_cast<f32>(px) + 0.5f) * g.pageWorld, cv = (static_cast<f32>(py) + 0.5f) * g.pageWorld;
                Mat4 ortho; // orthographic (reversed-Z: near plane 1, far plane 0)
                ortho.m[0][0] = 1.0f / half;
                ortho.m[1][1] = 1.0f / half;
                ortho.m[2][2] = -1.0f / table.range;
                ortho.m[3][0] = -cu / half;
                ortho.m[3][1] = -cv / half;
                ortho.m[3][2] = zFar / table.range;
                ortho.m[3][3] = 1.0f;
                draws.push_back({static_cast<u32>(page - pages.data()), lightView * ortho});
            }
        }
        stats.drawn = static_cast<u32>(draws.size());
        stats.resident = static_cast<u32>(pages.size());
        std::memcpy(upload, &table, sizeof(table));
    }
};

} // namespace mkrender
