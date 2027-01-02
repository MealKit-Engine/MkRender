#include "mkrender/Terrain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Static stb copies (PNG only), so they don't clash with a host's stb_image
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

// Moved from MealKit's modules/asset (Terrain.cpp, Scatter.cpp): same samples, triangles, brushes and file bytes.
namespace mkrender {
namespace {

constexpr f32 kMaxSample = 65535.0f;

struct Grid { // sample spacing of a placed heightmap
    Vec3 origin; // world position of sample (0, 0) at height 0
    f32 dx, dz, height;
};

Grid gridOf(const Heightmap& map, Vec3 center, Vec3 size) {
    const f32 cells = static_cast<f32>(map.size - 1);
    return {center - size * 0.5f, size.x / cells, size.z / cells, size.y};
}

f32 sampleMeters(const Heightmap& map, u32 x, u32 z, f32 height) { return static_cast<f32>(map.at(x, z)) * (height / kMaxSample); }

u32 crc32(const u8* data, size_t size) {
    static u32 table[256] = {};
    if (!table[1])
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    u32 c = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void putU32(std::vector<u8>& out, u32 v) {
    for (int i = 3; i >= 0; --i) out.push_back(static_cast<u8>(v >> (i * 8)));
}

void chunk(std::vector<u8>& out, const char* type, const u8* data, size_t size) {
    putU32(out, static_cast<u32>(size));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (size) out.insert(out.end(), data, data + size);
    putU32(out, crc32(out.data() + start, out.size() - start));
}

// The engine's half float (asset/MeshData.cpp)
u16 toHalf(f32 f) {
    u32 x;
    std::memcpy(&x, &f, 4);
    const u32 sign = (x >> 16) & 0x8000u;
    const i32 exp = static_cast<i32>((x >> 23) & 0xFF) - 127 + 15;
    u32 mant = x & 0x7FFFFFu;
    if (exp <= 0) { // very small value: denormal half or 0
        if (exp < -10) return static_cast<u16>(sign);
        mant |= 0x800000u;
        const u32 shift = static_cast<u32>(14 - exp);
        return static_cast<u16>(sign | ((mant + (1u << (shift - 1))) >> shift));
    }
    if (exp >= 31) return static_cast<u16>(sign | 0x7C00u); // infinity (NaN too)
    const u32 h = sign | (static_cast<u32>(exp) << 10) | (mant >> 13);
    return static_cast<u16>(h + ((mant >> 12) & 1u)); // rounding (correct even if the carry overflows into the exponent)
}
u32 packHalf2(f32 u, f32 v) { return static_cast<u32>(toHalf(u)) | (static_cast<u32>(toHalf(v)) << 16); }

} // namespace

Heightmap flatHeightmap(u32 size, u16 value) {
    Heightmap map;
    map.size = std::max(size, 2u);
    map.samples.assign(static_cast<size_t>(map.size) * map.size, value);
    return map;
}

bool decodeHeightmap(const u8* png, size_t bytes, Heightmap& out, std::string& error) {
    int w = 0, h = 0, channels = 0;
    // Gray + alpha carries the holes; every other kind is read as one channel
    const bool alpha = stbi_info_from_memory(png, static_cast<int>(bytes), &w, &h, &channels) && channels == 2;
    stbi_us* pixels = stbi_load_16_from_memory(png, static_cast<int>(bytes), &w, &h, &channels, alpha ? 2 : 1);
    if (!pixels) {
        error = std::string("not a readable PNG (") + stbi_failure_reason() + ")";
        return false;
    }
    if (w != h || w < 2) {
        stbi_image_free(pixels);
        error = "heightmap must be square with at least 2 samples per side (got " + std::to_string(w) + "x" +
                std::to_string(h) + ")";
        return false;
    }
    out.size = static_cast<u32>(w);
    out.samples.resize(static_cast<size_t>(w) * w);
    out.holes.clear();
    const size_t step = alpha ? 2 : 1;
    bool anyHole = false;
    std::vector<u8> holes(alpha ? out.samples.size() : 0);
    for (int row = 0; row < h; ++row) { // image top row = +z edge
        const size_t to = static_cast<size_t>(h - 1 - row) * w;
        for (int x = 0; x < w; ++x) {
            const stbi_us* p = pixels + (static_cast<size_t>(row) * w + x) * step;
            out.samples[to + x] = p[0];
            if (alpha && p[1] == 0) holes[to + x] = 1, anyHole = true;
        }
    }
    if (anyHole) out.holes = std::move(holes);
    stbi_image_free(pixels);
    return true;
}

std::vector<u8> encodeHeightmap(const Heightmap& map) {
    const u32 n = map.size;
    const bool alpha = std::find(map.holes.begin(), map.holes.end(), u8{1}) != map.holes.end() && map.hasHoles();
    std::vector<u8> raw; // filter byte 0 + big-endian 16-bit samples per row (with holes: sample, alpha)
    raw.reserve(static_cast<size_t>(n) * (n * (alpha ? 4 : 2) + 1));
    for (u32 row = 0; row < n; ++row) {
        raw.push_back(0);
        const u32 z = n - 1 - row;
        for (u32 x = 0; x < n; ++x) {
            const u16 s = map.at(x, z);
            raw.push_back(static_cast<u8>(s >> 8));
            raw.push_back(static_cast<u8>(s & 0xFF));
            if (alpha) raw.insert(raw.end(), 2, map.hole(x, z) ? u8{0} : u8{0xFF});
        }
    }
    int zlen = 0;
    unsigned char* zlib = stbi_zlib_compress(raw.data(), static_cast<int>(raw.size()), &zlen, 8);
    std::vector<u8> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<u8> header;
    putU32(header, n);
    putU32(header, n);
    header.insert(header.end(), {16, static_cast<u8>(alpha ? 4 : 0), 0, 0, 0}); // 16-bit, grayscale (+ alpha), deflate, adaptive filters, no interlace
    chunk(out, "IHDR", header.data(), header.size());
    chunk(out, "IDAT", zlib, static_cast<size_t>(zlen));
    chunk(out, "IEND", nullptr, 0);
    STBIW_FREE(zlib);
    return out;
}

namespace {

// The surface with the holes closed; solid: whether the triangle there exists
bool surfaceAt(const Heightmap& map, Vec3 center, Vec3 size, f32 x, f32 z, f32* y, bool* solid) {
    if (!map.valid()) return false;
    const Grid g = gridOf(map, center, size);
    const f32 fx = (x - g.origin.x) / g.dx, fz = (z - g.origin.z) / g.dz;
    const f32 cells = static_cast<f32>(map.size - 1);
    if (!(fx >= 0.0f && fz >= 0.0f && fx <= cells && fz <= cells)) return false;
    const u32 i = std::min(static_cast<u32>(fx), map.size - 2), j = std::min(static_cast<u32>(fz), map.size - 2);
    const f32 u = fx - static_cast<f32>(i), v = fz - static_cast<f32>(j);
    const f32 a = sampleMeters(map, i, j, g.height), b = sampleMeters(map, i + 1, j, g.height);
    const f32 c = sampleMeters(map, i + 1, j + 1, g.height), d = sampleMeters(map, i, j + 1, g.height);
    // Same diagonal as Jolt's height field: (i, j) - (i + 1, j + 1)
    const f32 h = v >= u ? a + (c - d) * u + (d - a) * v : a + (b - a) * u + (c - b) * v;
    *y = g.origin.y + h;
    *solid = !(map.hole(i, j) || map.hole(i + 1, j + 1) || (v >= u ? map.hole(i, j + 1) : map.hole(i + 1, j)));
    return true;
}

} // namespace

bool terrainHeightAt(const Heightmap& map, Vec3 center, Vec3 size, f32 x, f32 z, f32* y, bool closed) {
    f32 h = 0.0f;
    bool solid = false;
    if (!surfaceAt(map, center, size, x, z, &h, &solid) || !(solid || closed)) return false;
    *y = h;
    return true;
}

f32 raycastTerrain(const Heightmap& map, Vec3 center, Vec3 size, Vec3 origin, Vec3 dir, f32 maxDistance, bool closed) {
    if (!map.valid()) return -1.0f;
    const Vec3 lo = center - size * 0.5f, hi = center + size * 0.5f;
    f32 t0 = 0.0f, t1 = maxDistance; // clip to the box
    const f32 o[3] = {origin.x, origin.y, origin.z}, d[3] = {dir.x, dir.y, dir.z}, l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
    for (int k = 0; k < 3; ++k) {
        if (std::fabs(d[k]) < 1e-8f) {
            if (o[k] < l[k] || o[k] > h[k]) return -1.0f;
            continue;
        }
        f32 a = (l[k] - o[k]) / d[k], b = (h[k] - o[k]) / d[k];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return -1.0f;
    }
    const Grid g = gridOf(map, center, size);
    const f32 step = std::max(0.05f, std::min(g.dx, g.dz) * 0.5f);
    const bool cut = map.hasHoles() && !closed;
    bool solid = false;
    auto above = [&](f32 t, bool* inside) {
        const Vec3 p = origin + dir * t;
        f32 y = 0.0f;
        *inside = surfaceAt(map, center, size, p.x, p.z, &y, &solid);
        solid = solid || closed;
        return p.y - y;
    };
    bool inside = false;
    f32 prevT = t0, prev = above(t0, &inside);
    if (inside && solid && prev <= 0.0f) return t0;
    for (f32 t = t0 + step;; t += step) {
        const f32 tc = std::min(t, t1);
        const f32 cur = above(tc, &inside);
        // With holes the ray can be under the ground without having hit it: only a crossing from above counts
        if (inside && cur <= 0.0f && (!cut || prev > 0.0f)) { // bisect between prevT and tc
            f32 a = prevT, b = tc;
            for (int k = 0; k < 16; ++k) {
                const f32 m = (a + b) * 0.5f;
                bool in = false;
                (above(m, &in) > 0.0f ? a : b) = m;
            }
            bool in = false;
            above(b, &in);
            if (solid) return b;
        }
        prevT = tc;
        prev = cur;
        if (tc >= t1) return -1.0f;
    }
}

u32 terrainChunks(const Heightmap& map) {
    return map.valid() ? (map.size - 1 + kTerrainChunkCells - 1) / kTerrainChunkCells : 0;
}

bool terrainChunkHoled(const Heightmap& map, u32 cx, u32 cz) {
    if (!map.valid() || !map.hasHoles()) return false;
    const u32 cells = map.size - 1;
    for (u32 z = cz * kTerrainChunkCells; z <= std::min((cz + 1) * kTerrainChunkCells, cells); ++z)
        for (u32 x = cx * kTerrainChunkCells; x <= std::min((cx + 1) * kTerrainChunkCells, cells); ++x)
            if (map.hole(x, z)) return true;
    return false;
}

bool chunksOf(const Heightmap& map, const SampleRect& rect, u32& cx0, u32& cz0, u32& cx1, u32& cz1) {
    const u32 chunks = terrainChunks(map);
    if (rect.empty || chunks == 0) return false;
    const auto chunkOf = [&](u32 s) { return std::min(s / kTerrainChunkCells, chunks - 1); };
    cx0 = chunkOf(rect.x0 > 0 ? rect.x0 - 1 : 0);
    cx1 = chunkOf(rect.x1 + 1);
    cz0 = chunkOf(rect.z0 > 0 ? rect.z0 - 1 : 0);
    cz1 = chunkOf(rect.z1 + 1);
    return true;
}

Splatmap flatSplatmap(u32 size, u32 rgba) {
    Splatmap map;
    map.size = std::max(size, 2u);
    map.texels.assign(static_cast<size_t>(map.size) * map.size, rgba);
    return map;
}

bool decodeSplatmap(const u8* png, size_t bytes, Splatmap& out, std::string& error) {
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(png, static_cast<int>(bytes), &w, &h, &channels, 4);
    if (!pixels) return error = std::string("not a readable PNG (") + stbi_failure_reason() + ")", false;
    if (w != h || w < 2) {
        stbi_image_free(pixels);
        return error = "splat map must be square", false;
    }
    out.size = static_cast<u32>(w);
    out.texels.resize(static_cast<size_t>(w) * h);
    for (int z = 0; z < h; ++z)
        std::memcpy(&out.texels[static_cast<size_t>(z) * w], pixels + static_cast<size_t>(h - 1 - z) * w * 4, static_cast<size_t>(w) * 4);
    stbi_image_free(pixels);
    return true;
}

std::vector<u8> encodeSplatmap(const Splatmap& map) {
    const u32 n = map.size;
    std::vector<u32> rows(static_cast<size_t>(n) * n);
    for (u32 z = 0; z < n; ++z) std::memcpy(&rows[static_cast<size_t>(n - 1 - z) * n], &map.texels[static_cast<size_t>(z) * n], n * 4);
    std::vector<u8> out;
    stbi_write_png_to_func([](void* context, void* data, int size) {
        auto* o = static_cast<std::vector<u8>*>(context);
        o->insert(o->end(), static_cast<u8*>(data), static_cast<u8*>(data) + size);
    }, &out, static_cast<int>(n), static_cast<int>(n), 4, rows.data(), static_cast<int>(n * 4));
    return out;
}

u32 sampleSplatmap(const Splatmap& map, f32 u, f32 v) {
    if (!map.valid()) return 0x000000FFu;
    const f32 last = static_cast<f32>(map.size - 1);
    const f32 fx = std::clamp(u, 0.0f, 1.0f) * last, fz = std::clamp(v, 0.0f, 1.0f) * last;
    const u32 x0 = static_cast<u32>(fx), z0 = static_cast<u32>(fz);
    const u32 x1 = std::min(x0 + 1, map.size - 1), z1 = std::min(z0 + 1, map.size - 1);
    const f32 tx = fx - static_cast<f32>(x0), tz = fz - static_cast<f32>(z0);
    auto at = [&](u32 x, u32 z, int c) { return static_cast<f32>((map.texels[static_cast<size_t>(z) * map.size + x] >> (c * 8)) & 0xFFu); };
    u32 out = 0;
    for (int c = 0; c < 4; ++c) {
        const f32 a = at(x0, z0, c) + (at(x1, z0, c) - at(x0, z0, c)) * tx;
        const f32 b = at(x0, z1, c) + (at(x1, z1, c) - at(x0, z1, c)) * tx;
        out |= static_cast<u32>(std::lround(std::clamp(a + (b - a) * tz, 0.0f, 255.0f))) << (c * 8);
    }
    return out;
}

SampleRect paintSplat(Splatmap& map, Vec3 center, Vec3 size, u32 layer, Vec3 point, f32 radius, f32 amount, bool erase, Splatmap* extra) {
    SampleRect rect;
    if (extra && (!extra->valid() || extra->size != map.size)) return rect;
    const int layers = extra ? 8 : 4;
    if (!map.valid() || radius <= 0.0f || layer >= static_cast<u32>(layers)) return rect;
    const f32 cells = static_cast<f32>(map.size - 1);
    const f32 dx = size.x / cells, dz = size.z / cells;
    const f32 ox = center.x - size.x * 0.5f, oz = center.z - size.z * 0.5f;
    const i32 last = static_cast<i32>(map.size - 1);
    const i32 x0 = std::clamp(static_cast<i32>(std::floor((point.x - radius - ox) / dx)), 0, last);
    const i32 x1 = std::clamp(static_cast<i32>(std::ceil((point.x + radius - ox) / dx)), 0, last);
    const i32 z0 = std::clamp(static_cast<i32>(std::floor((point.z - radius - oz) / dz)), 0, last);
    const i32 z1 = std::clamp(static_cast<i32>(std::ceil((point.z + radius - oz) / dz)), 0, last);
    if (x0 > x1 || z0 > z1) return rect;
    const u32 target = erase ? 0u : layer;
    bool touched = false;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 x = x0; x <= x1; ++x) {
            const f32 px = ox + static_cast<f32>(x) * dx - point.x, pz = oz + static_cast<f32>(z) * dz - point.z;
            const f32 dist = std::sqrt(px * px + pz * pz);
            if (dist >= radius) continue;
            const f32 t = 1.0f - dist / radius, k = std::min(1.0f, amount * t * t * (3.0f - 2.0f * t));
            const size_t at = static_cast<size_t>(z) * map.size + x;
            u32& texel = map.texels[at];
            u32 high = extra ? extra->texels[at] : 0u; // layers 4..7
            f32 w[8] = {};
            for (int c = 0; c < layers; ++c) w[c] = static_cast<f32>(((c < 4 ? texel : high) >> ((c & 3) * 8)) & 0xFFu) * (1.0f - k);
            w[target] += 255.0f * k;
            f32 sum = 0.0f;
            for (int c = 0; c < layers; ++c) sum += w[c];
            if (sum < 1.0f) w[0] = sum = 255.0f;
            // One layer takes what rounding leaves, so the weights sum to 255: the fourth, with eight layers the largest (a layer
            // that was never painted stays at 0)
            int rest = 3;
            if (extra)
                for (int c = 0; c < layers; ++c)
                    if (w[c] > w[rest]) rest = c;
            u32 next[2] = {0, 0}, total = 0;
            for (int c = 0; c < layers; ++c) {
                if (c == rest) continue;
                const u32 v = std::min(static_cast<u32>(std::lround(w[c] * 255.0f / sum)), 255u - total);
                next[c / 4] |= v << ((c & 3) * 8);
                total += v;
            }
            next[rest / 4] |= (255u - total) << ((rest & 3) * 8);
            if (next[0] == texel && next[1] == high) continue;
            texel = next[0];
            if (extra) extra->texels[at] = next[1];
            touched = true;
        }
    if (touched) rect = {static_cast<u32>(x0), static_cast<u32>(z0), static_cast<u32>(x1), static_cast<u32>(z1), false};
    return rect;
}

SampleRect splatToSamples(const Splatmap& splat, const Heightmap& map, const SampleRect& rect) {
    if (rect.empty || !splat.valid() || !map.valid()) return {};
    const f32 scale = static_cast<f32>(map.size - 1) / static_cast<f32>(splat.size - 1);
    const u32 last = map.size - 1;
    return {std::min(static_cast<u32>(std::floor(static_cast<f32>(rect.x0) * scale)), last),
            std::min(static_cast<u32>(std::floor(static_cast<f32>(rect.z0) * scale)), last),
            std::min(static_cast<u32>(std::ceil(static_cast<f32>(rect.x1) * scale)), last),
            std::min(static_cast<u32>(std::ceil(static_cast<f32>(rect.z1) * scale)), last), false};
}

void buildTerrainChunk(const Heightmap& map, Vec3 size, u32 cx, u32 cz, u32 lod, MeshData& out, const Splatmap* splat, u16 material) {
    out.vertices.clear();
    out.indices.clear();
    out.skin.clear();
    if (!map.valid()) return;
    const u32 cells = map.size - 1;
    u32 step = 1u << std::min(lod, kTerrainLods - 1);
    const bool holes = terrainChunkHoled(map, cx, cz);
    if (holes) step = 1;
    auto axis = [&](u32 c, std::vector<u32>& list) {
        const u32 a = c * kTerrainChunkCells, b = std::min(a + kTerrainChunkCells, cells);
        list.clear();
        for (u32 i = a; i < b; i += step) list.push_back(i);
        list.push_back(b);
    };
    thread_local std::vector<u32> xs, zs;
    axis(cx, xs);
    axis(cz, zs);
    const Grid g = gridOf(map, {}, size);
    const f32 uvScale = 1.0f / static_cast<f32>(cells);
    auto h = [&](u32 x, u32 z) { return sampleMeters(map, x, z, g.height); };
    auto vertex = [&](u32 x, u32 z, f32 drop) {
        const u32 xl = x > 0 ? x - 1 : x, xr = std::min(x + 1, cells), zd = z > 0 ? z - 1 : z, zu = std::min(z + 1, cells);
        const Vec3 n = normalize(Vec3{-(h(xr, z) - h(xl, z)) / (static_cast<f32>(xr - xl) * g.dx), 1.0f,
                                  -(h(x, zu) - h(x, zd)) / (static_cast<f32>(zu - zd) * g.dz)});
        Vertex v;
        v.position = {g.origin.x + static_cast<f32>(x) * g.dx, g.origin.y + h(x, z) - drop, g.origin.z + static_cast<f32>(z) * g.dz};
        v.normal = n;
        v.uv = packHalf2(static_cast<f32>(x) * uvScale, static_cast<f32>(z) * uvScale);
        if (splat && splat->valid()) {
            v.color = sampleSplatmap(*splat, static_cast<f32>(x) * uvScale, static_cast<f32>(z) * uvScale);
            v.material = material;
        }
        out.vertices.push_back(v);
    };
    const u32 w = static_cast<u32>(xs.size());
    for (u32 z : zs)
        for (u32 x : xs) vertex(x, z, 0.0f);
    // The two triangles of cell (i, j): the one along its -x/+z sides (a, d, c) and along its +x/-z sides (a, c, b)
    auto left = [&](u32 i, u32 j) { return !holes || !(map.hole(xs[i], zs[j]) || map.hole(xs[i], zs[j + 1]) || map.hole(xs[i + 1], zs[j + 1])); };
    auto right = [&](u32 i, u32 j) { return !holes || !(map.hole(xs[i], zs[j]) || map.hole(xs[i + 1], zs[j + 1]) || map.hole(xs[i + 1], zs[j])); };
    for (u32 j = 0; j + 1 < zs.size(); ++j)
        for (u32 i = 0; i + 1 < w; ++i) {
            const u32 a = j * w + i, b = a + 1, d = a + w, c = d + 1;
            // front face clockwise from above (makeBox)
            if (left(i, j)) out.indices.insert(out.indices.end(), {a, d, c});
            if (right(i, j)) out.indices.insert(out.indices.end(), {a, c, b});
        }
    // Skirts: each edge copied downward, both windings (seen from either side)
    const f32 drop = g.height * 0.02f + std::max(g.dx, g.dz) * static_cast<f32>(step);
    auto skirt = [&](auto index, u32 count, auto present) {
        const u32 base = static_cast<u32>(out.vertices.size());
        for (u32 k = 0; k < count; ++k) {
            Vertex v = out.vertices[index(k)];
            v.position.y -= drop;
            out.vertices.push_back(v);
        }
        for (u32 k = 0; k + 1 < count; ++k) {
            if (!present(k)) continue;
            const u32 a = index(k), b = index(k + 1), a2 = base + k, b2 = base + k + 1;
            out.indices.insert(out.indices.end(), {a, b, b2, a, b2, a2, a, b2, b, a, a2, b2});
        }
    };
    const u32 rows = static_cast<u32>(zs.size());
    skirt([&](u32 k) { return k; }, w, [&](u32 k) { return right(k, 0); });
    skirt([&](u32 k) { return (rows - 1) * w + k; }, w, [&](u32 k) { return left(k, rows - 2); });
    skirt([&](u32 k) { return k * w; }, rows, [&](u32 k) { return left(0, k); });
    skirt([&](u32 k) { return k * w + w - 1; }, rows, [&](u32 k) { return right(w - 2, k); });
    if (out.indices.empty()) out.indices = {0, 0, 0}; // all hole: the renderer takes no empty mesh
}

namespace {
f32 hash2(i32 x, i32 z) {
    u32 h = static_cast<u32>(x) * 0x8da6b343u ^ static_cast<u32>(z) * 0xd8163841u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return static_cast<f32>(h & 0xFFFFFFu) / 16777215.0f;
}
} // namespace

f32 valueNoise2(f32 x, f32 z) {
    const f32 fx = std::floor(x), fz = std::floor(z);
    const i32 ix = static_cast<i32>(fx), iz = static_cast<i32>(fz);
    f32 tx = x - fx, tz = z - fz;
    tx = tx * tx * (3.0f - 2.0f * tx);
    tz = tz * tz * (3.0f - 2.0f * tz);
    const f32 a = hash2(ix, iz) + (hash2(ix + 1, iz) - hash2(ix, iz)) * tx;
    const f32 b = hash2(ix, iz + 1) + (hash2(ix + 1, iz + 1) - hash2(ix, iz + 1)) * tx;
    return a + (b - a) * tz;
}

SampleRect applyBrush(Heightmap& map, Vec3 center, Vec3 size, TerrainBrush brush, Vec3 point, f32 radius, f32 amount,
                      u16 flattenTo) {
    SampleRect rect;
    if (!map.valid() || radius <= 0.0f) return rect;
    const Grid g = gridOf(map, center, size);
    const i32 last = static_cast<i32>(map.size - 1);
    const i32 x0 = std::clamp(static_cast<i32>(std::floor((point.x - radius - g.origin.x) / g.dx)), 0, last);
    const i32 x1 = std::clamp(static_cast<i32>(std::ceil((point.x + radius - g.origin.x) / g.dx)), 0, last);
    const i32 z0 = std::clamp(static_cast<i32>(std::floor((point.z - radius - g.origin.z) / g.dz)), 0, last);
    const i32 z1 = std::clamp(static_cast<i32>(std::ceil((point.z + radius - g.origin.z) / g.dz)), 0, last);
    if (x0 > x1 || z0 > z1) return rect;
    thread_local std::vector<u16> source;
    if (brush == TerrainBrush::Smooth) source = map.samples;
    bool touched = false;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 x = x0; x <= x1; ++x) {
            const f32 px = g.origin.x + static_cast<f32>(x) * g.dx - point.x, pz = g.origin.z + static_cast<f32>(z) * g.dz - point.z;
            const f32 dist = std::sqrt(px * px + pz * pz);
            if (dist >= radius) continue;
            const f32 t = 1.0f - dist / radius, weight = t * t * (3.0f - 2.0f * t);
            u16& s = map.samples[static_cast<size_t>(z) * map.size + x];
            f32 value = static_cast<f32>(s);
            switch (brush) {
            case TerrainBrush::Raise: value += amount * weight * kMaxSample; break;
            case TerrainBrush::Lower: value -= amount * weight * kMaxSample; break;
            case TerrainBrush::Noise: {
                const f32 wx = (g.origin.x + static_cast<f32>(x) * g.dx) / kNoiseWavelength;
                const f32 wz = (g.origin.z + static_cast<f32>(z) * g.dz) / kNoiseWavelength;
                const f32 n = valueNoise2(wx, wz) * 0.65f + valueNoise2(wx * 2.3f + 17.0f, wz * 2.3f - 9.0f) * 0.35f;
                value += amount * weight * kMaxSample * (n - 0.5f) * 2.0f;
                break;
            }
            case TerrainBrush::Flatten: value = lerp(value, static_cast<f32>(flattenTo), std::min(1.0f, amount * weight)); break;
            case TerrainBrush::Smooth: {
                f32 sum = 0.0f;
                u32 count = 0;
                for (i32 dz = -1; dz <= 1; ++dz)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const i32 sx = x + dx, sz = z + dz;
                        if (sx < 0 || sz < 0 || sx > last || sz > last) continue;
                        sum += static_cast<f32>(source[static_cast<size_t>(sz) * map.size + sx]);
                        ++count;
                    }
                value = lerp(value, sum / static_cast<f32>(count), std::min(1.0f, amount * weight));
                break;
            }
            }
            const u16 next = static_cast<u16>(std::lround(std::clamp(value, 0.0f, kMaxSample)));
            if (next == s) continue;
            s = next;
            touched = true;
        }
    if (touched) rect = {static_cast<u32>(x0), static_cast<u32>(z0), static_cast<u32>(x1), static_cast<u32>(z1), false};
    return rect;
}

SampleRect paintHoles(Heightmap& map, Vec3 center, Vec3 size, Vec3 point, f32 radius, bool fill) {
    SampleRect rect;
    if (!map.valid() || radius <= 0.0f || (fill && !map.hasHoles())) return rect;
    const Grid g = gridOf(map, center, size);
    const i32 last = static_cast<i32>(map.size - 1);
    const auto sample = [last](f32 at) { return static_cast<i32>(std::clamp(at, -1.0f, static_cast<f32>(last) + 1.0f)); };
    const i32 x0 = std::max(sample(std::floor((point.x - radius - g.origin.x) / g.dx)), 0);
    const i32 x1 = std::min(sample(std::ceil((point.x + radius - g.origin.x) / g.dx)), last);
    const i32 z0 = std::max(sample(std::floor((point.z - radius - g.origin.z) / g.dz)), 0);
    const i32 z1 = std::min(sample(std::ceil((point.z + radius - g.origin.z) / g.dz)), last);
    // A brush smaller than a cell still takes the sample it is on
    const i32 nx = sample(std::round((point.x - g.origin.x) / g.dx)), nz = sample(std::round((point.z - g.origin.z) / g.dz));
    const u8 value = fill ? 0 : 1;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 x = x0; x <= x1; ++x) {
            const f32 px = g.origin.x + static_cast<f32>(x) * g.dx - point.x, pz = g.origin.z + static_cast<f32>(z) * g.dz - point.z;
            if (px * px + pz * pz >= radius * radius && !(x == nx && z == nz)) continue;
            if (map.hole(static_cast<u32>(x), static_cast<u32>(z)) == !fill) continue;
            if (!map.hasHoles()) map.holes.assign(map.samples.size(), 0);
            map.holes[static_cast<size_t>(z) * map.size + x] = value;
            const u32 ux = static_cast<u32>(x), uz = static_cast<u32>(z);
            if (rect.empty) rect = {ux, uz, ux, uz, false};
            else rect = {std::min(rect.x0, ux), std::min(rect.z0, uz), std::max(rect.x1, ux), std::max(rect.z1, uz), false};
        }
    if (fill && std::find(map.holes.begin(), map.holes.end(), u8{1}) == map.holes.end()) map.holes.clear();
    return rect;
}

bool readScatter(const std::string& text, std::vector<ScatterInstance>& out, std::string& error) {
    out.clear();
    bool format = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (!format) {
            if (line.rfind("@format scatter ", 0) != 0) {
                error = "not a scatter file";
                return false;
            }
            format = true;
            continue;
        }
        ScatterInstance s;
        if (std::sscanf(line.c_str(), "i %f %f %f %f %f", &s.position.x, &s.position.y, &s.position.z, &s.yaw, &s.scale) == 5) out.push_back(s);
    }
    return true;
}

std::string scatterText(const std::vector<ScatterInstance>& items) {
    std::string out = "# MealKit scatter layer: i x y z yaw scale (painted in the editor, view only)\n@format scatter 1\n";
    char line[128];
    for (const ScatterInstance& s : items) {
        std::snprintf(line, sizeof(line), "i %.3f %.3f %.3f %.3f %.3f\n", s.position.x, s.position.y, s.position.z, s.yaw, s.scale);
        out += line;
    }
    return out;
}

namespace {
u64 mixBits(u64 v) { // splitmix64
    v += 0x9E3779B97F4A7C15ull;
    v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
    return v ^ (v >> 31);
}
} // namespace

std::vector<ScatterModel> scatterModels(const std::string& first, f32 firstWeight, const std::string& more) {
    std::vector<ScatterModel> out{{first, firstWeight}};
    for (size_t at = 0; at < more.size() && out.size() < kMaxScatterModels;) {
        const size_t end = std::min(more.find('|', at), more.size());
        std::string one = more.substr(at, end - at);
        at = end + 1;
        one.erase(0, one.find_first_not_of(" \t"));
        one.erase(one.find_last_not_of(" \t\r\n") + 1);
        if (one.empty()) continue;
        ScatterModel m{one, 1.0f};
        const size_t space = one.find(' ');
        if (space != std::string::npos) {
            char* stop = nullptr;
            const f32 weight = std::strtof(one.c_str(), &stop);
            if (stop == one.c_str() + space) m = {one.substr(one.find_first_not_of(' ', space)), weight};
        }
        out.push_back(std::move(m));
    }
    return out;
}

std::string scatterModelsText(const std::vector<ScatterModel>& all) {
    std::string out;
    char weight[32];
    for (size_t i = 1; i < all.size(); ++i) {
        if (all[i].model.empty()) continue;
        std::snprintf(weight, sizeof(weight), "%g", static_cast<double>(all[i].weight));
        out += (out.empty() ? "" : "|") + std::string(weight) + " " + all[i].model;
    }
    return out;
}

size_t scatterPick(const std::vector<ScatterModel>& models, Vec3 position) {
    if (models.size() < 2) return 0;
    double total = 0.0;
    for (const ScatterModel& m : models) total += m.weight > 0.0f ? static_cast<double>(m.weight) : 0.0;
    const auto millimeters = [](f32 v) { return static_cast<u64>(std::llrint(static_cast<double>(v) * 1000.0)); }; // as "%.3f" rounds
    const u64 hash = mixBits(mixBits(millimeters(position.x)) ^ millimeters(position.z));
    const double spot = static_cast<double>(hash >> 40) / 16777216.0 * total;
    double sum = 0.0;
    size_t last = 0;
    for (size_t i = 0; i < models.size(); ++i) {
        if (!(models[i].weight > 0.0f)) continue;
        sum += static_cast<double>(models[i].weight);
        last = i;
        if (spot < sum) return i;
    }
    return last;
}

Vec3 scatterUp(const ScatterGround* grounds, size_t count, const ScatterInstance& at, f32 align) {
    Vec3 up{0.0f, 1.0f, 0.0f};
    if (!(align > 0.0f)) return up;
    const Vec3 p = at.position;
    const ScatterGround* on = nullptr;
    f32 height = 0.0f, nearest = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const ScatterGround& g = grounds[i];
        f32 y = 0.0f;
        if (!g.map || !terrainHeightAt(*g.map, g.center, g.size, p.x, p.z, &y)) continue;
        const f32 above = p.y - y;
        if (above > 0.5f || -above > std::max(1.0f, at.scale) || (on && std::fabs(above) >= nearest)) continue;
        on = &g;
        height = y;
        nearest = std::fabs(above);
    }
    if (!on) return up;
    const f32 step = std::max(on->size.x / static_cast<f32>(on->map->size), 0.01f);
    f32 left = height, right = height, back = height, front = height; // stays so past the edge and over a hole
    terrainHeightAt(*on->map, on->center, on->size, p.x - step, p.z, &left);
    terrainHeightAt(*on->map, on->center, on->size, p.x + step, p.z, &right);
    terrainHeightAt(*on->map, on->center, on->size, p.x, p.z - step, &back);
    terrainHeightAt(*on->map, on->center, on->size, p.x, p.z + step, &front);
    const Vec3 normal = normalize(Vec3{left - right, 2.0f * step, back - front});
    return normalize(up + (normal - up) * std::min(align, 1.0f));
}

Quat scatterRotation(Vec3 up, f32 yaw) {
    const f32 s = std::sin(yaw * 0.5f), c = std::cos(yaw * 0.5f);
    // The shortest turn from +y to up: around a level axis
    f32 tx = up.z, tz = -up.x, tw = 1.0f + up.y;
    const f32 length = std::sqrt(tx * tx + tz * tz + tw * tw);
    if (length < 1e-6f) return {0.0f, s, 0.0f, c};
    tx /= length, tz /= length, tw /= length;
    return {tx * c - tz * s, tw * s, tz * c + tx * s, tw * c};
}

u32 eraseScatter(std::vector<ScatterInstance>& items, Vec3 center, f32 radius) {
    const size_t before = items.size();
    std::erase_if(items, [&](const ScatterInstance& s) {
        const f32 dx = s.position.x - center.x, dz = s.position.z - center.z;
        return dx * dx + dz * dz < radius * radius;
    });
    return static_cast<u32>(before - items.size());
}

} // namespace mkrender
