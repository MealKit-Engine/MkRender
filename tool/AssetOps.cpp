#include "AssetOps.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mkrender::tool::assetops {
namespace {

const char* kHex = "0123456789abcdef";

void putHex(std::string& out, u32 v, int digits) {
    for (int i = digits - 1; i >= 0; --i) out += kHex[(v >> (i * 4)) & 15u];
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// "a b c d e rest": five numbers, then the data
struct Header {
    u32 size, x0, z0, w, h;
    std::string_view data;
};

bool parseHeader(std::string_view value, Header& out) {
    u32 v[5];
    size_t at = 0;
    for (u32& n : v) {
        const size_t end = value.find(' ', at);
        if (end == std::string_view::npos || end == at) return false;
        u64 x = 0;
        for (size_t i = at; i < end; ++i) {
            if (value[i] < '0' || value[i] > '9' || x > 100000000) return false;
            x = x * 10 + static_cast<u64>(value[i] - '0');
        }
        n = static_cast<u32>(x);
        at = end + 1;
    }
    out = {v[0], v[1], v[2], v[3], v[4], value.substr(at)};
    return true;
}

bool parseHex(std::string_view s, size_t at, int digits, u32& out) {
    out = 0;
    for (int i = 0; i < digits; ++i) {
        const int d = hexValue(s[at + static_cast<size_t>(i)]);
        if (d < 0) return false;
        out = (out << 4) | static_cast<u32>(d);
    }
    return true;
}

template <class Map, class Get, class Put>
bool applyRect(Map& map, std::string_view value, int digits, bool apply, SampleRect* touched, bool* changed, Inverse* inv, char how, Get get, Put put) {
    Header h;
    if (!parseHeader(value, h) || h.size != map.size || !h.w || !h.h || h.x0 + h.w > map.size || h.z0 + h.h > map.size) return false;
    if (h.data.size() != static_cast<size_t>(h.w) * h.h * static_cast<size_t>(digits)) return false;
    bool differs = false;
    std::string old;
    size_t at = 0;
    for (u32 z = 0; z < h.h; ++z)
        for (u32 x = 0; x < h.w; ++x, at += static_cast<size_t>(digits)) {
            u32 v;
            if (!parseHex(h.data, at, digits, v)) return false;
            const u32 now = get(map, h.x0 + x, h.z0 + z);
            if (inv) putHex(old, now, digits);
            if (now != v) differs = true;
        }
    if (changed) *changed = differs;
    if (inv) {
        inv->how = how;
        inv->value = std::to_string(h.size) + " " + std::to_string(h.x0) + " " + std::to_string(h.z0) + " " + std::to_string(h.w) + " " + std::to_string(h.h) + " " + old;
    }
    if (apply && differs) {
        at = 0;
        for (u32 z = 0; z < h.h; ++z)
            for (u32 x = 0; x < h.w; ++x, at += static_cast<size_t>(digits)) {
                u32 v = 0;
                parseHex(h.data, at, digits, v);
                put(map, h.x0 + x, h.z0 + z, v);
            }
    }
    if (touched) *touched = {h.x0, h.z0, h.x0 + h.w - 1, h.z0 + h.h - 1, false};
    return true;
}

std::string itemText(const ScatterInstance& s) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%.9g %.9g %.9g %.9g %.9g", static_cast<double>(s.position.x), static_cast<double>(s.position.y),
                  static_cast<double>(s.position.z), static_cast<double>(s.yaw), static_cast<double>(s.scale));
    return buf;
}

// Splits on `sep`
std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    if (s.empty()) return out;
    size_t at = 0;
    for (;;) {
        const size_t end = s.find(sep, at);
        out.emplace_back(s.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        if (end == std::string_view::npos) break;
        at = end + 1;
    }
    return out;
}

// `count` floats (and for withIndex a leading index) from one item text
bool parseNumbers(const std::string& s, double* out, int count) {
    const char* p = s.c_str();
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtod(p, &end);
        if (end == p || !std::isfinite(out[i])) return false;
        p = end;
    }
    while (*p == ' ') ++p;
    return *p == 0;
}

bool parseItem(const std::string& s, ScatterInstance& out) {
    double v[5];
    if (!parseNumbers(s, v, 5)) return false;
    out.position = {static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2])};
    out.yaw = static_cast<f32>(v[3]);
    out.scale = static_cast<f32>(v[4]);
    return true;
}

bool parseIndexed(const std::string& s, size_t& index, ScatterInstance& out) {
    double v[6];
    if (!parseNumbers(s, v, 6) || v[0] < 0 || v[0] > 1e9) return false;
    index = static_cast<size_t>(v[0]);
    out.position = {static_cast<f32>(v[1]), static_cast<f32>(v[2]), static_cast<f32>(v[3])};
    out.yaw = static_cast<f32>(v[4]);
    out.scale = static_cast<f32>(v[5]);
    return true;
}

std::string indexedText(const std::vector<std::pair<size_t, ScatterInstance>>& removed) {
    std::string out;
    for (const auto& [i, s] : removed) out += (out.empty() ? "" : ";") + std::to_string(i) + " " + itemText(s);
    return out;
}

} // namespace

namespace {
std::string hashText(u64 h) {
    std::string out;
    putHex(out, static_cast<u32>(h >> 32), 8);
    putHex(out, static_cast<u32>(h), 8);
    return out;
}
void mix(u64& h, u32 v) {
    for (int i = 0; i < 4; ++i) h = (h ^ ((v >> (i * 8)) & 255u)) * 1099511628211ull;
}
} // namespace

std::string hashHeight(const Heightmap& map) {
    u64 h = 14695981039346656037ull;
    mix(h, map.size);
    for (u16 v : map.samples) mix(h, v);
    return hashText(h);
}

std::string hashSplat(const Splatmap& map) {
    u64 h = 14695981039346656037ull;
    mix(h, map.size);
    for (u32 v : map.texels) mix(h, v);
    return hashText(h);
}

std::string hashScatter(const std::vector<ScatterInstance>& items) {
    u64 h = 14695981039346656037ull;
    mix(h, static_cast<u32>(items.size()));
    for (const ScatterInstance& s : items)
        for (f32 f : {s.position.x, s.position.y, s.position.z, s.yaw, s.scale}) {
            u32 bits;
            std::memcpy(&bits, &f, 4);
            mix(h, bits);
        }
    return hashText(h);
}

std::string heightValue(const Heightmap& map, const SampleRect& r) {
    std::string out = std::to_string(map.size) + " " + std::to_string(r.x0) + " " + std::to_string(r.z0) + " " + std::to_string(r.x1 - r.x0 + 1) + " " +
                      std::to_string(r.z1 - r.z0 + 1) + " ";
    for (u32 z = r.z0; z <= r.z1; ++z)
        for (u32 x = r.x0; x <= r.x1; ++x) putHex(out, map.at(x, z), 4);
    return out;
}

std::string splatValue(const Splatmap& map, const SampleRect& r) {
    std::string out = std::to_string(map.size) + " " + std::to_string(r.x0) + " " + std::to_string(r.z0) + " " + std::to_string(r.x1 - r.x0 + 1) + " " +
                      std::to_string(r.z1 - r.z0 + 1) + " ";
    for (u32 z = r.z0; z <= r.z1; ++z)
        for (u32 x = r.x0; x <= r.x1; ++x) putHex(out, map.texels[static_cast<size_t>(z) * map.size + x], 8);
    return out;
}

bool applyHeight(Heightmap& map, std::string_view value, bool apply, SampleRect* touched, bool* changed, Inverse* inv) {
    if (!map.valid()) return false;
    return applyRect(
        map, value, 4, apply, touched, changed, inv, 'h', [](const Heightmap& m, u32 x, u32 z) { return static_cast<u32>(m.at(x, z)); },
        [](Heightmap& m, u32 x, u32 z, u32 v) { m.samples[static_cast<size_t>(z) * m.size + x] = static_cast<u16>(v); });
}

bool applySplat(Splatmap& map, std::string_view value, bool apply, SampleRect* touched, bool* changed, Inverse* inv) {
    if (!map.valid()) return false;
    return applyRect(
        map, value, 8, apply, touched, changed, inv, 's', [](const Splatmap& m, u32 x, u32 z) { return m.texels[static_cast<size_t>(z) * m.size + x]; },
        [](Splatmap& m, u32 x, u32 z, u32 v) { m.texels[static_cast<size_t>(z) * m.size + x] = v; });
}

std::string itemsText(const std::vector<ScatterInstance>& items, size_t from) {
    std::string out;
    for (size_t i = from; i < items.size(); ++i) out += (out.empty() ? "" : ";") + itemText(items[i]);
    return out;
}

bool applyScatter(std::vector<ScatterInstance>& items, char how, std::string_view value, bool apply, bool* changed, Inverse* inv) {
    if (changed) *changed = false;
    const auto removeWhere = [&](auto&& pred) {
        std::vector<std::pair<size_t, ScatterInstance>> removed;
        for (size_t i = 0; i < items.size(); ++i)
            if (pred(items[i])) removed.emplace_back(i, items[i]);
        if (changed) *changed = !removed.empty();
        if (inv) *inv = {'r', indexedText(removed)};
        if (apply && !removed.empty()) {
            std::vector<ScatterInstance> kept;
            kept.reserve(items.size() - removed.size());
            size_t next = 0;
            for (size_t i = 0; i < items.size(); ++i) {
                if (next < removed.size() && removed[next].first == i) ++next;
                else kept.push_back(items[i]);
            }
            items = std::move(kept);
        }
        return true;
    };
    switch (how) {
    case 'a': {
        std::vector<ScatterInstance> add;
        for (const std::string& t : split(value, ';')) {
            ScatterInstance s;
            if (!parseItem(t, s)) return false;
            add.push_back(s);
        }
        if (add.empty()) return true;
        if (changed) *changed = true;
        if (inv) *inv = {'t', std::to_string(add.size())};
        if (apply) items.insert(items.end(), add.begin(), add.end());
        return true;
    }
    case 'e': {
        double v[3];
        if (!parseNumbers(std::string(value), v, 3) || v[2] < 0) return false;
        const f32 cx = static_cast<f32>(v[0]), cz = static_cast<f32>(v[1]), r = static_cast<f32>(v[2]);
        return removeWhere([&](const ScatterInstance& s) {
            const f32 dx = s.position.x - cx, dz = s.position.z - cz;
            return dx * dx + dz * dz < r * r; // the same test as eraseScatter
        });
    }
    case 'c': return removeWhere([](const ScatterInstance&) { return true; });
    case 't': {
        double v[1];
        if (!parseNumbers(std::string(value), v, 1) || v[0] < 0 || v[0] > static_cast<double>(items.size())) return false;
        const size_t n = static_cast<size_t>(v[0]);
        if (!n) return true;
        std::vector<std::pair<size_t, ScatterInstance>> removed;
        for (size_t i = items.size() - n; i < items.size(); ++i) removed.emplace_back(i, items[i]);
        if (changed) *changed = true;
        if (inv) *inv = {'r', indexedText(removed)};
        if (apply) items.resize(items.size() - n);
        return true;
    }
    case 'r': {
        std::vector<std::pair<size_t, ScatterInstance>> put;
        size_t size = items.size();
        for (const std::string& t : split(value, ';')) {
            size_t at;
            ScatterInstance s;
            if (!parseIndexed(t, at, s) || at > size || (!put.empty() && at <= put.back().first)) return false;
            put.emplace_back(at, s);
            ++size;
        }
        if (put.empty()) return true;
        if (changed) *changed = true;
        if (inv) {
            std::string idx;
            for (const auto& [i, s] : put) idx += (idx.empty() ? "" : ";") + std::to_string(i);
            *inv = {'x', idx};
        }
        if (apply) { // in one pass: placement rules move thousands at once
            std::vector<ScatterInstance> merged;
            merged.reserve(size);
            size_t from = 0;
            for (const auto& [i, s] : put) {
                while (merged.size() < i) merged.push_back(items[from++]);
                merged.push_back(s);
            }
            merged.insert(merged.end(), items.begin() + static_cast<std::ptrdiff_t>(from), items.end());
            items = std::move(merged);
        }
        return true;
    }
    case 'x': {
        std::vector<size_t> at;
        for (const std::string& t : split(value, ';')) {
            double v[1];
            if (!parseNumbers(t, v, 1) || v[0] < 0 || v[0] >= static_cast<double>(items.size())) return false;
            const size_t i = static_cast<size_t>(v[0]);
            if (!at.empty() && i <= at.back()) return false;
            at.push_back(i);
        }
        if (at.empty()) return true;
        std::vector<std::pair<size_t, ScatterInstance>> removed;
        for (size_t i : at) removed.emplace_back(i, items[i]);
        if (changed) *changed = true;
        if (inv) *inv = {'r', indexedText(removed)};
        if (apply) {
            size_t next = 0, to = 0;
            for (size_t i = 0; i < items.size(); ++i) {
                if (next < at.size() && at[next] == i) ++next;
                else items[to++] = items[i];
            }
            items.resize(to);
        }
        return true;
    }
    }
    return false;
}

} // namespace mkrender::tool::assetops
