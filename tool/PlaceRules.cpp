#include "PlaceRules.h"

#include "TerrainTools.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <unordered_map>

namespace mkrender::tool {
namespace {

constexpr const char* kFolderRoot = "Placed by rules/";

// ---------------------------------------------------------------- Randomness: a number for a grid square, the same on every machine
u64 mixed(u64 v) {
    v += 0x9E3779B97F4A7C15ull;
    v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
    return v ^ (v >> 31);
}
u64 squareHash(u32 seed, i64 x, i64 z, u32 use) {
    return mixed(mixed(mixed((static_cast<u64>(seed) << 8) + use) ^ static_cast<u64>(x)) ^ static_cast<u64>(z));
}
f32 part(u64 h) { return static_cast<f32>(h >> 40) / 16777216.0f; } // 0..1, without 1
f32 smooth01(f32 t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// Soft random hills, 0..1, one about every `size` meters
f32 noise(u32 seed, f32 x, f32 z, f32 size) {
    const f32 fx = std::floor(x / size), fz = std::floor(z / size);
    const f32 u = smooth01(x / size - fx), v = smooth01(z / size - fz);
    const i64 ix = static_cast<i64>(fx), iz = static_cast<i64>(fz);
    const auto at = [&](i64 dx, i64 dz) { return part(squareHash(seed, ix + dx, iz + dz, 7)); };
    return lerp(lerp(at(0, 0), at(1, 0), u), lerp(at(0, 1), at(1, 1), u), v);
}

f32 milli(f32 v) { // as the .scatter file writes it, so a saved and an unsaved layer hold the same numbers
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.3f", static_cast<double>(v));
    return std::strtof(buf, nullptr);
}

// ---------------------------------------------------------------- Plane geometry, x/z
f32 segmentDistance2(Vec3 a, Vec3 b, f32 x, f32 z) {
    const f32 dx = b.x - a.x, dz = b.z - a.z, len = dx * dx + dz * dz;
    const f32 t = len > 0.0f ? std::clamp(((x - a.x) * dx + (z - a.z) * dz) / len, 0.0f, 1.0f) : 0.0f;
    const f32 px = a.x + dx * t - x, pz = a.z + dz * t - z;
    return px * px + pz * pz;
}
bool insideOutline(const std::vector<Vec3>& p, f32 x, f32 z) { // any shape, even-odd
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].z > z) != (p[j].z > z) && x < (p[j].x - p[i].x) * (z - p[i].z) / (p[j].z - p[i].z) + p[i].x) in = !in;
    return in;
}
// A box around points that are near each other, to pass over them quickly
struct Bounds {
    f32 x0 = 1e30f, z0 = 1e30f, x1 = -1e30f, z1 = -1e30f;
    void add(Vec3 p) { x0 = std::min(x0, p.x), z0 = std::min(z0, p.z), x1 = std::max(x1, p.x), z1 = std::max(z1, p.z); }
    bool within(f32 x, f32 z, f32 reach) const { return x >= x0 - reach && x <= x1 + reach && z >= z0 - reach && z <= z1 + reach; }
};
// Points found by place
class Near {
public:
    Near(const std::vector<Vec3>& points, f32 reach) : m_points(points), m_cell(std::max(reach, 0.25f)) {
        for (size_t i = 0; i < points.size(); ++i) m_cells[key(cellOf(points[i].x), cellOf(points[i].z))].push_back(static_cast<u32>(i));
    }
    template <class Test>
    bool any(f32 x, f32 z, Test&& test) const {
        if (m_points.empty()) return false;
        const i64 cx = cellOf(x), cz = cellOf(z);
        for (i64 j = cz - 1; j <= cz + 1; ++j)
            for (i64 i = cx - 1; i <= cx + 1; ++i) {
                const auto it = m_cells.find(key(i, j));
                if (it == m_cells.end()) continue;
                for (const u32 n : it->second) {
                    const f32 dx = m_points[n].x - x, dz = m_points[n].z - z;
                    if (test(n, dx * dx + dz * dz)) return true;
                }
            }
        return false;
    }

private:
    i64 cellOf(f32 v) const { return static_cast<i64>(std::floor(v / m_cell)); }
    static u64 key(i64 x, i64 z) { return (static_cast<u64>(x) << 32) ^ (static_cast<u64>(z) & 0xFFFFFFFFull); }
    std::vector<Vec3> m_points;
    f32 m_cell;
    std::unordered_map<u64, std::vector<u32>> m_cells;
};

Transform yawTransform(const ScatterInstance& s) {
    return {s.position, {0.0f, std::sin(s.yaw * 0.5f), 0.0f, std::cos(s.yaw * 0.5f)}, {s.scale, s.scale, s.scale}};
}

} // namespace

// ---------------------------------------------------------------- Text
namespace {
// "slope 0 30": on. "slope off 0 30": off, its numbers kept. Left out: off, with the usual numbers
void word(std::string& out, const char* name, bool on, std::initializer_list<f32> values, std::initializer_list<f32> usual) {
    if (!on && std::equal(values.begin(), values.end(), usual.begin(), usual.end())) return;
    out += std::string("; ") + name + (on ? "" : " off");
    for (const f32 v : values) out += " " + floatText(v);
}
PlaceRules allOff() {
    PlaceRules r;
    r.terrainOnly = r.slope = r.height = r.paint = r.noPaint = r.awayPaths = r.nearPaths = r.awayObjects = r.awayWater = r.awaySpawns = r.awayLayers = r.clumps = false;
    return r;
}
} // namespace

std::string rulesText(const PlaceRules& r) {
    const PlaceRules d;
    std::string out = std::string("as ") + (r.output == PlaceRules::Output::Looks ? "looks" : r.output == PlaceRules::Output::Solid ? "solid" : "decoration");
    if (r.terrainOnly) out += "; terrain";
    word(out, "slope", r.slope, {r.minSlope, r.maxSlope}, {d.minSlope, d.maxSlope});
    word(out, "height", r.height, {r.minHeight, r.maxHeight}, {d.minHeight, d.maxHeight});
    word(out, "only-layer", r.paint, {static_cast<f32>(r.paintLayer)}, {static_cast<f32>(d.paintLayer)});
    word(out, "not-layer", r.noPaint, {static_cast<f32>(r.noPaintLayer)}, {static_cast<f32>(d.noPaintLayer)});
    word(out, "away-paths", r.awayPaths, {r.pathGap}, {d.pathGap});
    word(out, "near-paths", r.nearPaths, {r.pathReach}, {d.pathReach});
    word(out, "away-objects", r.awayObjects, {r.objectGap}, {d.objectGap});
    word(out, "above-water", r.awayWater, {r.waterGap}, {d.waterGap});
    word(out, "away-spawns", r.awaySpawns, {r.spawnGap}, {d.spawnGap});
    word(out, "away-layers", r.awayLayers, {r.layerGap}, {d.layerGap});
    word(out, "clumps", r.clumps, {r.clumpAmount, r.clumpSize}, {d.clumpAmount, d.clumpSize});
    if (r.inside) out += "; inside " + std::to_string(r.inside);
    if (r.sink != 0.0f) out += "; sink " + floatText(r.sink);
    out += "; seed " + std::to_string(r.seed);
    if (!r.others.empty()) out += "; " + r.others;
    if (r.ran) out += std::string("; last ") + (r.ranObjects ? "objects " : "looks ") + floatText(r.ranCell) + " " + r.ranModel;
    return out;
}

bool parseRules(std::string_view text, PlaceRules& out) {
    out = allOff();
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) return false;
    while (!text.empty()) {
        const size_t end = std::min(text.find(';'), text.size());
        std::string one(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        one.erase(0, one.find_first_not_of(" \t"));
        one.erase(one.find_last_not_of(" \t\r\n") + 1);
        if (one.empty()) continue;
        std::istringstream in(one);
        std::string name, token;
        in >> name;
        bool on = true;
        std::vector<std::string> rest;
        while (in >> token) {
            if (rest.empty() && token == "off" && on) on = false;
            else rest.push_back(token);
        }
        const auto number = [&](size_t i, f32& v, f32 lo, f32 hi) {
            if (i >= rest.size()) return;
            const f32 n = std::strtof(rest[i].c_str(), nullptr);
            if (std::isfinite(n)) v = std::clamp(n, lo, hi);
        };
        const auto layer = [&](int& v) {
            f32 n = static_cast<f32>(v);
            number(0, n, 1.0f, 8.0f);
            v = static_cast<int>(n);
        };
        constexpr f32 kFar = 1e6f;
        if (name == "as") {
            const std::string as = rest.empty() ? "" : rest[0];
            out.output = as == "solid" ? PlaceRules::Output::Solid : as == "decoration" ? PlaceRules::Output::Decoration : PlaceRules::Output::Looks;
        } else if (name == "terrain") out.terrainOnly = on;
        else if (name == "slope") out.slope = on, number(0, out.minSlope, 0, 90), number(1, out.maxSlope, 0, 90);
        else if (name == "height") out.height = on, number(0, out.minHeight, -kFar, kFar), number(1, out.maxHeight, -kFar, kFar);
        else if (name == "only-layer") out.paint = on, layer(out.paintLayer);
        else if (name == "not-layer") out.noPaint = on, layer(out.noPaintLayer);
        else if (name == "away-paths") out.awayPaths = on, number(0, out.pathGap, 0, kFar);
        else if (name == "near-paths") out.nearPaths = on, number(0, out.pathReach, 0, kFar);
        else if (name == "away-objects") out.awayObjects = on, number(0, out.objectGap, 0, kFar);
        else if (name == "above-water") out.awayWater = on, number(0, out.waterGap, -kFar, kFar);
        else if (name == "away-spawns") out.awaySpawns = on, number(0, out.spawnGap, 0, kFar);
        else if (name == "away-layers") out.awayLayers = on, number(0, out.layerGap, 0, kFar);
        else if (name == "clumps") out.clumps = on, number(0, out.clumpAmount, 0, 1), number(1, out.clumpSize, 0.5f, kFar);
        else if (name == "inside") out.inside = rest.empty() ? 0 : static_cast<u32>(std::strtoul(rest[0].c_str(), nullptr, 10));
        else if (name == "sink") number(0, out.sink, -kFar, kFar);
        else if (name == "seed") out.seed = rest.empty() ? 1 : static_cast<u32>(std::strtoul(rest[0].c_str(), nullptr, 10));
        else if (name == "last" && rest.size() >= 2) {
            out.ran = true;
            out.ranObjects = rest[0] == "objects";
            number(1, out.ranCell, 0, kFar);
            const size_t at = one.find(rest[1], one.find(rest[0]) + rest[0].size()) + rest[1].size();
            out.ranModel = at < one.size() ? one.substr(at + 1) : std::string(); // spaces in a file name
        } else out.others += (out.others.empty() ? "" : "; ") + one;
    }
    return true;
}

// ---------------------------------------------------------------- Places
Footprint footprint(const Transform& w, Vec3 lo, Vec3 hi) {
    Footprint f;
    f.bottom = 1e30f, f.top = -1e30f;
    std::vector<Vec3> p;
    for (int corner = 0; corner < 8; ++corner) {
        const Vec3 q = w.position + rotate(w.rotation, {(corner & 1 ? hi.x : lo.x) * w.scale.x, (corner & 2 ? hi.y : lo.y) * w.scale.y, (corner & 4 ? hi.z : lo.z) * w.scale.z});
        f.bottom = std::min(f.bottom, q.y), f.top = std::max(f.top, q.y);
        p.push_back(q);
    }
    // The convex outline of the corners (Andrew's monotone chain)
    std::sort(p.begin(), p.end(), [](Vec3 a, Vec3 b) { return a.x < b.x || (a.x == b.x && a.z < b.z); });
    const auto turn = [](Vec3 o, Vec3 a, Vec3 b) { return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x); };
    std::vector<Vec3> hull;
    for (int side = 0; side < 2; ++side) {
        const size_t start = hull.size();
        for (const Vec3& q : p) {
            while (hull.size() >= start + 2 && turn(hull[hull.size() - 2], hull.back(), q) <= 0.0f) hull.pop_back();
            hull.push_back(q);
        }
        hull.pop_back();
        std::reverse(p.begin(), p.end());
    }
    f.outline = std::move(hull);
    f.lo = {1e30f, 0, 1e30f}, f.hi = {-1e30f, 0, -1e30f};
    for (const Vec3& q : p) {
        f.lo.x = std::min(f.lo.x, q.x), f.lo.z = std::min(f.lo.z, q.z);
        f.hi.x = std::max(f.hi.x, q.x), f.hi.z = std::max(f.hi.z, q.z);
    }
    return f;
}

f32 distanceTo(const Footprint& f, f32 x, f32 z) {
    if (f.outline.size() >= 3 && insideOutline(f.outline, x, z)) return 0.0f;
    f32 best = 1e30f;
    for (size_t i = 0; i < f.outline.size(); ++i) best = std::min(best, segmentDistance2(f.outline[i], f.outline[(i + 1) % f.outline.size()], x, z));
    return std::sqrt(best);
}

f32 PlaceDensity::cell() const { return 1.0f / std::sqrt(std::clamp(density, 1e-6f, 1e4f)); }

PlaceResult placeByRules(const PlaceRules& r, const PlaceDensity& d, const PlaceSite& site, const std::vector<ScatterInstance>& taken,
                         const std::vector<ScatterInstance>& cleared, size_t limit) {
    PlaceResult out;
    if (d.density <= 0.0f || !site.ground || !(site.hi.x > site.lo.x) || !(site.hi.z > site.lo.z)) return out;
    const f32 cell = d.cell(), spacing = d.spacing();
    const i64 x0 = static_cast<i64>(std::floor(site.lo.x / cell)), x1 = static_cast<i64>(std::floor(site.hi.x / cell));
    const i64 z0 = static_cast<i64>(std::floor(site.lo.z / cell)), z1 = static_cast<i64>(std::floor(site.hi.z / cell));
    const i64 nx = x1 - x0 + 1, nz = z1 - z0 + 1;
    if (static_cast<double>(nx) * static_cast<double>(nz) > static_cast<double>(kMaxPlaceSpots)) {
        out.tooMany = true;
        return out;
    }
    const auto no = [&](PlaceNo why) { ++out.no[static_cast<size_t>(why)]; };

    std::vector<Bounds> pathBounds(site.paths.size());
    for (size_t i = 0; i < site.paths.size(); ++i)
        for (const Vec3& p : site.paths[i]) pathBounds[i].add(p);
    const auto pathWithin = [&](f32 x, f32 z, f32 reach) {
        for (size_t i = 0; i < site.paths.size(); ++i) {
            const std::vector<Vec3>& line = site.paths[i];
            if (line.empty() || !pathBounds[i].within(x, z, reach)) continue;
            if (line.size() == 1 && segmentDistance2(line[0], line[0], x, z) < reach * reach) return true;
            for (size_t k = 1; k < line.size(); ++k)
                if (segmentDistance2(line[k - 1], line[k], x, z) < reach * reach) return true;
        }
        return false;
    };
    const auto closer = [](f32 reach) { return [reach](u32, f32 d2) { return d2 < reach * reach; }; };
    const Near spawns(r.awaySpawns ? site.spawns : std::vector<Vec3>{}, r.spawnGap);
    const Near layers(r.awayLayers ? site.layers : std::vector<Vec3>{}, r.layerGap);

    struct Spot {
        i64 x, z;
        u64 order;
        ScatterInstance at;
    };
    std::vector<Spot> spots;
    for (i64 iz = z0; iz <= z1; ++iz)
        for (i64 ix = x0; ix <= x1; ++ix) {
            const auto random = [&](u32 use) { return part(squareHash(r.seed, ix, iz, use)); };
            const f32 x = milli((static_cast<f32>(ix) + random(0)) * cell), z = milli((static_cast<f32>(iz) + random(1)) * cell);
            if (x < site.lo.x || x > site.hi.x || z < site.lo.z || z > site.hi.z) continue;
            ++out.spots;
            if (!site.region.empty() && !insideOutline(site.region, x, z)) { no(PlaceNo::Region); continue; }
            if (r.clumps) {
                const f32 open = smooth01((noise(r.seed, x, z, r.clumpSize) - 0.5f) * 3.0f + 0.5f);
                if (random(2) >= lerp(1.0f, open, r.clumpAmount)) { no(PlaceNo::Clumps); continue; }
            }
            if (spawns.any(x, z, closer(r.spawnGap))) { no(PlaceNo::Spawns); continue; }
            if ((r.awayPaths && pathWithin(x, z, r.pathGap)) || (r.nearPaths && !pathWithin(x, z, r.pathReach))) { no(PlaceNo::Paths); continue; }
            if (layers.any(x, z, closer(r.layerGap))) { no(PlaceNo::Layers); continue; }
            PlaceGround g;
            if (!site.ground(x, z, g) || (r.terrainOnly && !g.terrain)) { no(PlaceNo::Ground); continue; }
            if (r.slope) {
                const f32 degrees = slopeDegrees(g.normal);
                if (degrees < r.minSlope || degrees > r.maxSlope) { no(PlaceNo::Slope); continue; }
            }
            if (r.height && (g.y < r.minHeight || g.y > r.maxHeight)) { no(PlaceNo::Height); continue; }
            if ((r.paint && random(3) >= g.layers[static_cast<size_t>(std::clamp(r.paintLayer, 1, 8) - 1)]) ||
                (r.noPaint && g.layers[static_cast<size_t>(std::clamp(r.noPaintLayer, 1, 8) - 1)] > 0.3f)) { no(PlaceNo::Paint); continue; }
            if (r.awayWater && std::any_of(site.water.begin(), site.water.end(), [&](const Footprint& f) {
                    return g.y < f.top + r.waterGap && x >= f.lo.x && x <= f.hi.x && z >= f.lo.z && z <= f.hi.z && distanceTo(f, x, z) <= 0.0f;
                })) { no(PlaceNo::Water); continue; }
            bool blocked = false;
            for (size_t i = 0; r.awayObjects && i < site.objects.size() && !blocked; ++i) {
                const Footprint& f = site.objects[i];
                // Not what it stands on, nor what lies level with the ground or hangs high above it
                if (static_cast<int>(i) == g.object || f.top < g.y + 0.05f || f.bottom > g.y + 4.0f) continue;
                if (x < f.lo.x - r.objectGap || x > f.hi.x + r.objectGap || z < f.lo.z - r.objectGap || z > f.hi.z + r.objectGap) continue;
                blocked = distanceTo(f, x, z) <= r.objectGap;
            }
            if (blocked) { no(PlaceNo::Objects); continue; }
            ScatterInstance s;
            s.scale = milli(lerp(d.minScale, d.maxScale, random(4)));
            s.yaw = d.randomYaw ? milli(random(5) * 6.283f) : 0.0f;
            s.position = {x, milli(g.y - r.sink * s.scale), z};
            spots.push_back({ix, iz, squareHash(r.seed, ix, iz, 6), s});
        }

    // Two spots too close to each other: the one with the higher number stays. Handwork comes after this, so that erasing one thing
    // doesn't let another one in beside it
    std::vector<u32> order(spots.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<u32>(i);
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return spots[a].order > spots[b].order || (spots[a].order == spots[b].order && a < b); });
    std::vector<u32> grid(static_cast<size_t>(nx * nz), 0); // spot + 1 in each square
    std::vector<u8> stays(spots.size(), 0);
    for (const u32 i : order) {
        const Spot& s = spots[i];
        bool crowded = false;
        for (i64 z = std::max(s.z - 1, z0); z <= std::min(s.z + 1, z1) && !crowded; ++z)
            for (i64 x = std::max(s.x - 1, x0); x <= std::min(s.x + 1, x1) && !crowded; ++x) {
                const u32 n = grid[static_cast<size_t>((z - z0) * nx + (x - x0))];
                if (!n) continue;
                const Vec3 o = spots[n - 1].at.position - s.at.position;
                crowded = o.x * o.x + o.z * o.z < spacing * spacing;
            }
        if (crowded) { no(PlaceNo::Crowded); continue; }
        grid[static_cast<size_t>((s.z - z0) * nx + (s.x - x0))] = i + 1;
        stays[i] = 1;
    }

    std::vector<Vec3> handPoints, clearedPoints;
    f32 clearedReach = 0.0f;
    for (const ScatterInstance& s : taken) handPoints.push_back(s.position);
    for (const ScatterInstance& s : cleared) clearedPoints.push_back(s.position), clearedReach = std::max(clearedReach, s.yaw);
    const f32 handReach = spacing * 0.5f;
    const Near hand(handPoints, handReach), empty(clearedPoints, clearedReach);
    for (size_t i = 0; i < spots.size(); ++i) {
        if (!stays[i]) continue;
        const Vec3 p = spots[i].at.position;
        if (hand.any(p.x, p.z, closer(handReach)) || empty.any(p.x, p.z, [&](u32 n, f32 d2) { return d2 <= cleared[n].yaw * cleared[n].yaw; })) {
            no(PlaceNo::ByHand);
            continue;
        }
        out.items.push_back(spots[i].at);
    }
    if (out.items.size() > limit) {
        out.items.clear();
        out.tooMany = true;
    }
    return out;
}

// ---------------------------------------------------------------- Running again
namespace {
// Things that stand in the same spot, to the millimeter the file has (and its neighbor: a number may round either way)
struct SpotKey {
    i64 x, y, z;
    bool operator==(const SpotKey&) const = default;
};
struct SpotHash {
    size_t operator()(const SpotKey& k) const { return static_cast<size_t>(mixed(mixed(mixed(static_cast<u64>(k.x)) ^ static_cast<u64>(k.y)) ^ static_cast<u64>(k.z))); }
};
SpotKey spotKey(Vec3 p) { return {std::llround(static_cast<double>(p.x) * 1000.0), std::llround(static_cast<double>(p.y) * 1000.0), std::llround(static_cast<double>(p.z) * 1000.0)}; }

bool sameLook(const ScatterInstance& a, const ScatterInstance& b) {
    const f32 turn = std::fabs(a.yaw - b.yaw);
    return std::min(turn, std::fabs(turn - 6.2831853f)) < 0.003f && std::fabs(a.scale - b.scale) < 0.002f;
}
class SpotIndex {
public:
    explicit SpotIndex(const std::vector<ScatterInstance>& items) : m_items(items), m_used(items.size(), 0) {
        for (size_t i = 0; i < items.size(); ++i)
            if (!isCleared(items[i])) m_at[spotKey(items[i].position)].push_back(i);
    }
    // The first one not taken yet that is the same as s; items.size() when there is none
    size_t take(const ScatterInstance& s) {
        const SpotKey k = spotKey(s.position);
        for (i64 n = 0; n < 27; ++n) { // itself first
            const i64 m = (n + 13) % 27;
            const auto it = m_at.find({k.x + m % 3 - 1, k.y + m / 3 % 3 - 1, k.z + m / 9 - 1});
            if (it == m_at.end()) continue;
            for (const size_t i : it->second)
                if (!m_used[i] && sameLook(m_items[i], s)) return m_used[i] = 1, i;
        }
        return m_items.size();
    }
    bool used(size_t i) const { return m_used[i] != 0; }

private:
    const std::vector<ScatterInstance>& m_items;
    std::vector<u8> m_used;
    std::unordered_map<SpotKey, std::vector<size_t>, SpotHash> m_at;
};
} // namespace

bool isCleared(const ScatterInstance& s) { return s.scale == 0.0f; }

PlacedBefore placedBefore(const std::vector<ScatterInstance>& now, const std::vector<u8>& changed, const std::vector<ScatterInstance>& record, f32 lastCell) {
    PlacedBefore out;
    for (const ScatterInstance& s : record)
        if (isCleared(s)) out.cleared.push_back(s);
    SpotIndex index(record);
    for (size_t i = 0; i < now.size(); ++i) {
        const bool edited = i < changed.size() && changed[i];
        if (!edited && index.take(now[i]) < record.size()) out.made.push_back(i);
        else out.byHand.push_back(now[i]);
    }
    for (size_t i = 0; i < record.size(); ++i) {
        if (isCleared(record[i]) || index.used(i)) continue;
        // Less than the distance kept between two of them, so the neighbors aren't meant
        out.cleared.push_back({record[i].position, milli(lastCell * 0.49f), 0.0f});
    }
    return out;
}

PlaceUpdate placeUpdate(const std::vector<ScatterInstance>& now, const PlacedBefore& before, const std::vector<ScatterInstance>& wanted, bool renew) {
    PlaceUpdate out;
    SpotIndex index(wanted);
    for (const size_t i : before.made)
        if (renew || index.take(now[i]) >= wanted.size()) out.remove.push_back(i);
    for (size_t i = 0; i < wanted.size(); ++i)
        if (!index.used(i)) out.add.push_back(wanted[i]);
    out.record = wanted;
    out.record.insert(out.record.end(), before.cleared.begin(), before.cleared.end());
    return out;
}

// ---------------------------------------------------------------- Objects
std::string placedFolder(const Entity& layer) {
    std::string name = layer.name;
    std::replace(name.begin(), name.end(), '/', '-');
    return kFolderRoot + name + " #" + std::to_string(layer.id);
}

u32 placedBy(const Entity& e) {
    const std::string root = kFolderRoot;
    const size_t at = e.folder.rfind(" #");
    if (e.folder.compare(0, root.size(), root) != 0 || at == std::string::npos || at + 2 >= e.folder.size()) return 0;
    if (e.folder.find_first_not_of("0123456789", at + 2) != std::string::npos) return 0;
    return static_cast<u32>(std::strtoul(e.folder.c_str() + at + 2, nullptr, 10));
}

std::vector<u32> placedSet(const Scene& scene, u32 layerId) {
    std::vector<u32> ids;
    for (const Entity& e : scene.entities)
        if (e.id != layerId && placedBy(e) == layerId) ids.push_back(e.id);
    return ids;
}

Entity placedEntity(const Entity& layer, const PlaceRules& rules, const std::string& model, const ScatterInstance& at, TextFields fields, Vec3 up) {
    Entity e;
    e.kind = rules.output == PlaceRules::Output::Decoration ? kKindDecoration : kKindSolid;
    const size_t slash = model.find_last_of('/'), dot = model.find_last_of('.');
    e.name = model.substr(slash == std::string::npos ? 0 : slash + 1);
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) e.name.resize(e.name.size() - (model.size() - dot));
    const Transform w = yawTransform(at);
    e.position = w.position, e.rotation = w.rotation, e.scale = w.scale;
    if (up.x != 0.0f || up.z != 0.0f) e.rotation = scatterRotation(up, at.yaw);
    e.color = 0xFFFFFFFF;
    e.model = model;
    e.folder = placedFolder(layer);
    e.layer = layer.layer;
    e.fields = std::move(fields);
    return e;
}

bool placedInstance(const Scene& scene, const Entity& e, const std::string& model, const TextFields& solid, const TextFields& decoration, ScatterInstance& out,
                    const PlacedLean& lean) {
    const Transform w = worldTransform(scene, e);
    out.position = w.position;
    out.yaw = 2.0f * std::atan2(w.rotation.y, w.rotation.w);
    if (out.yaw < 0.0f) out.yaw += 6.2831853f;
    out.scale = w.scale.x;
    if (std::fabs(w.scale.y - w.scale.x) > 2e-3f || std::fabs(w.scale.z - w.scale.x) > 2e-3f) return false;
    bool turned = std::fabs(w.rotation.x) > 1e-3f || std::fabs(w.rotation.z) > 1e-3f; // from upright
    if (lean.align > 0.0f) {
        const Quat want = scatterRotation(scatterUp(lean.grounds, lean.count, out, lean.align), out.yaw);
        turned = std::fabs(w.rotation.x * want.x + w.rotation.y * want.y + w.rotation.z * want.z + w.rotation.w * want.w) < 0.99999f;
        for (size_t i = 0; turned && i < lean.count; ++i) {
            f32 y = 0.0f;
            const ScatterGround& g = lean.grounds[i];
            if (terrainHeightAt(*g.map, g.center, g.size, out.position.x, out.position.z, &y) && std::fabs(out.position.y - (y - lean.sink * out.scale)) > 0.02f) turned = false;
        }
    }
    if (turned) return false;
    if (e.parent || e.model != model || e.color != 0xFFFFFFFF || e.flags || e.prefab) return false;
    if (!(e.is(kKindSolid) && e.fields == solid) && !(e.is(kKindDecoration) && e.fields == decoration)) return false;
    return std::none_of(scene.entities.begin(), scene.entities.end(), [&](const Entity& o) { return o.parent == e.id; });
}

std::vector<u32> ruleLayers(const Scene& scene) {
    std::vector<u32> ids;
    for (const Entity& e : scene.entities)
        if (e.is(kKindScatter) && !e.field(kRulesField).empty()) ids.push_back(e.id);
    return ids;
}

} // namespace mkrender::tool
