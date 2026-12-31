#include "CameraKeys.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mkrender::tool {
namespace {

constexpr f32 kRate = 30.0f;
constexpr f32 kDegToRad = 0.0174532925f;
constexpr f32 kMostSeconds = 600.0f;
constexpr std::string_view kMark = "\"mkrenderCameraKeys\": \"";

bool same(const PathKey& a, const PathKey& b) {
    return a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z && a.rotation.x == b.rotation.x &&
           a.rotation.y == b.rotation.y && a.rotation.z == b.rotation.z && a.rotation.w == b.rotation.w;
}

std::string number(f32 v) {
    char text[32];
    const auto end = std::to_chars(text, text + sizeof(text), v).ptr; // the same in every locale
    return std::string(text, end);
}

std::string base64(const std::string& bytes) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const size_t n = std::min<size_t>(3, bytes.size() - i);
        u32 v = 0;
        for (size_t k = 0; k < 3; ++k) v = (v << 8) | (k < n ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        for (size_t k = 0; k < 4; ++k) out += k <= n ? kDigits[(v >> (18 - 6 * k)) & 63] : '=';
    }
    return out;
}

void append(std::string& bytes, f32 v) {
    char b[4];
    std::memcpy(b, &v, 4); // glTF buffers are little-endian, like every machine this runs on
    bytes.append(b, 4);
}

} // namespace

f32 pathFrameTime(f32 seconds) { return std::round(std::clamp(seconds, 0.0f, kMostSeconds) * kRate) / kRate; }

int setPathKey(CameraPath& path, const PathKey& key) {
    PathKey k = key;
    k.time = pathFrameTime(k.time);
    size_t i = 0;
    while (i < path.keys.size() && path.keys[i].time < k.time - 0.5f / kRate) ++i;
    if (i < path.keys.size() && path.keys[i].time < k.time + 0.5f / kRate) path.keys[i] = k;
    else path.keys.insert(path.keys.begin() + static_cast<std::ptrdiff_t>(i), k);
    return static_cast<int>(i);
}

PathKey samplePath(const CameraPath& path, f32 seconds) {
    if (path.keys.empty()) return {};
    const std::vector<PathKey>& keys = path.keys;
    size_t b = 0;
    while (b < keys.size() && keys[b].time <= seconds) ++b;
    if (b == 0 || b == keys.size()) {
        PathKey k = keys[b == 0 ? 0 : b - 1];
        k.time = seconds;
        return k;
    }
    const size_t a = b - 1;
    const PathKey &from = keys[a], &to = keys[b];
    const f32 span = to.time - from.time;
    const f32 u = span > 0.0f ? (seconds - from.time) / span : 1.0f;
    PathKey out{seconds, lerp(from.position, to.position, u), {}};
    if (path.smooth && !same(from, to)) {
        // Cubic through the keys (Catmull-Rom for uneven times). The camera starts, ends and leaves a hold from rest
        const auto tangent = [&](size_t i) {
            if (i == 0 || i + 1 == keys.size() || same(keys[i], keys[i - 1]) || same(keys[i], keys[i + 1])) return Vec3{};
            return (keys[i + 1].position - keys[i - 1].position) * (1.0f / (keys[i + 1].time - keys[i - 1].time));
        };
        const f32 u2 = u * u, u3 = u2 * u;
        out.position = from.position * (2 * u3 - 3 * u2 + 1) + tangent(a) * ((u3 - 2 * u2 + u) * span) + to.position * (-2 * u3 + 3 * u2) +
                       tangent(b) * ((u3 - u2) * span);
    }
    const Quat p = from.rotation, q = to.rotation;
    const f32 sign = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0.0f ? -1.0f : 1.0f; // the short way round
    Quat r{lerp(p.x, q.x * sign, u), lerp(p.y, q.y * sign, u), lerp(p.z, q.z * sign, u), lerp(p.w, q.w * sign, u)};
    const f32 length = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    out.rotation = length > 0.0f ? Quat{r.x / length, r.y / length, r.z / length, r.w / length} : Quat{};
    return out;
}

std::string cameraPathGltf(const CameraPath& path) {
    const f32 duration = path.keys.empty() ? 0.0f : path.keys.back().time;
    const u32 frames = static_cast<u32>(std::lround(duration * kRate)) + 1;
    std::string times, positions, rotations;
    for (u32 f = 0; f < frames; ++f) {
        const f32 t = static_cast<f32>(f) / kRate;
        const PathKey k = samplePath(path, t);
        append(times, t);
        // glTF is right-handed with cameras looking along -z: the reverse of what the engine does when it reads the file
        append(positions, k.position.x), append(positions, k.position.y), append(positions, -k.position.z);
        append(rotations, -k.rotation.x), append(rotations, -k.rotation.y), append(rotations, k.rotation.z), append(rotations, k.rotation.w);
    }
    std::string keys = number(path.fovDegrees) + (path.smooth ? " 1" : " 0");
    for (const PathKey& k : path.keys)
        for (f32 v : {k.time, k.position.x, k.position.y, k.position.z, k.rotation.x, k.rotation.y, k.rotation.z, k.rotation.w}) keys += " " + number(v);
    const std::string count = std::to_string(frames);
    const size_t t = times.size(), p = positions.size(), r = rotations.size();
    const std::string data = base64(times + positions + rotations);
    const auto view = [](size_t offset, size_t length) {
        return "{\"buffer\": 0, \"byteOffset\": " + std::to_string(offset) + ", \"byteLength\": " + std::to_string(length) + "}";
    };
    return "{\n"
           "  \"asset\": {\"version\": \"2.0\", \"generator\": \"MkRender\", \"extras\": {" + std::string(kMark) + keys + "\"}},\n"
           "  \"scene\": 0,\n"
           "  \"scenes\": [{\"nodes\": [0]}],\n"
           "  \"nodes\": [{\"name\": \"Camera\", \"camera\": 0}],\n"
           "  \"cameras\": [{\"type\": \"perspective\", \"perspective\": {\"yfov\": " + number(path.fovDegrees * kDegToRad) + ", \"znear\": 0.05}}],\n"
           "  \"animations\": [{\"name\": \"keys\",\n"
           "    \"samplers\": [{\"input\": 0, \"output\": 1}, {\"input\": 0, \"output\": 2}],\n"
           "    \"channels\": [{\"sampler\": 0, \"target\": {\"node\": 0, \"path\": \"translation\"}}, {\"sampler\": 1, \"target\": {\"node\": 0, \"path\": \"rotation\"}}]}],\n"
           "  \"accessors\": [\n"
           "    {\"bufferView\": 0, \"componentType\": 5126, \"count\": " + count + ", \"type\": \"SCALAR\", \"min\": [0], \"max\": [" +
           number(static_cast<f32>(frames - 1) / kRate) + "]},\n"
           "    {\"bufferView\": 1, \"componentType\": 5126, \"count\": " + count + ", \"type\": \"VEC3\"},\n"
           "    {\"bufferView\": 2, \"componentType\": 5126, \"count\": " + count + ", \"type\": \"VEC4\"}],\n"
           "  \"bufferViews\": [" + view(0, t) + ", " + view(t, p) + ", " + view(t + p, r) + "],\n"
           "  \"buffers\": [{\"byteLength\": " + std::to_string(t + p + r) + ", \"uri\": \"data:application/octet-stream;base64," + data + "\"}]\n"
           "}\n";
}

bool readCameraPath(std::string_view gltf, CameraPath& out) {
    out = {};
    const size_t mark = gltf.find(kMark);
    if (mark == std::string_view::npos) return false;
    const size_t begin = mark + kMark.size(), end = gltf.find('"', begin);
    if (end == std::string_view::npos) return false;
    std::vector<f32> values;
    for (const char *p = gltf.data() + begin, *last = gltf.data() + end; p < last;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        f32 v = 0.0f;
        const auto [next, error] = std::from_chars(p, last, v);
        if (error != std::errc{} || !std::isfinite(v)) return false;
        values.push_back(v), p = next;
    }
    if (values.size() < 10 || (values.size() - 2) % 8 != 0) return false;
    out.fovDegrees = std::clamp(values[0], 1.0f, 170.0f);
    out.smooth = values[1] != 0.0f;
    for (size_t i = 2; i < values.size(); i += 8)
        setPathKey(out, {values[i], {values[i + 1], values[i + 2], values[i + 3]}, {values[i + 4], values[i + 5], values[i + 6], values[i + 7]}});
    return true;
}

} // namespace mkrender::tool
