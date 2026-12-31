#include "CameraClip.h"

#include <cgltf.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace mkrender::tool {
namespace {

constexpr f32 kRate = 30.0f;
constexpr f32 kRadToDeg = 57.2957795f;
constexpr u32 kMostFrames = 30 * 60 * 30; // half an hour; a longer (damaged) animation is cut there

Quat normalized(Quat q) {
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return len > 0.0f ? Quat{q.x / len, q.y / len, q.z / len, q.w / len} : Quat{};
}

Quat blend(Quat a, Quat b, f32 t) { // the engine's nlerp: the shortest way
    const f32 s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -1.0f : 1.0f;
    return normalized({a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t});
}

// Rotation of a column-major glTF matrix, scale removed
Quat rotationOf(const f32 m[16]) {
    const Vec3 c0 = normalize(Vec3{m[0], m[1], m[2]}), c1 = normalize(Vec3{m[4], m[5], m[6]}), c2 = normalize(Vec3{m[8], m[9], m[10]});
    const f32 trace = c0.x + c1.y + c2.z;
    Quat q;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(c1.z - c2.y) / s, (c2.x - c0.z) / s, (c0.y - c1.x) / s, 0.25f * s};
    } else if (c0.x > c1.y && c0.x > c2.z) {
        const f32 s = std::sqrt(1.0f + c0.x - c1.y - c2.z) * 2.0f;
        q = {0.25f * s, (c1.x + c0.y) / s, (c2.x + c0.z) / s, (c1.z - c2.y) / s};
    } else if (c1.y > c2.z) {
        const f32 s = std::sqrt(1.0f + c1.y - c0.x - c2.z) * 2.0f;
        q = {(c1.x + c0.y) / s, 0.25f * s, (c2.y + c1.z) / s, (c2.x - c0.z) / s};
    } else {
        const f32 s = std::sqrt(1.0f + c2.z - c0.x - c1.y) * 2.0f;
        q = {(c2.x + c0.z) / s, (c2.y + c1.z) / s, 0.25f * s, (c0.y - c1.x) / s};
    }
    return normalized(q);
}

CameraKey keyOf(const cgltf_node& node, f32 fovDegrees) {
    f32 m[16];
    cgltf_node_transform_world(&node, m);
    const Quat q = rotationOf(m);
    return {{m[12], m[13], -m[14]}, {-q.x, -q.y, q.z, q.w}, fovDegrees}; // glTF cameras look along -z; after the flip that is +z
}

// A channel's value at time t (cubic splines as straight lines between their keys, like the engine)
void sampleChannel(const cgltf_animation_sampler& s, int comps, f32 t, f32* out) {
    const size_t keys = s.input->count;
    const bool cubic = s.interpolation == cgltf_interpolation_type_cubic_spline;
    size_t k = 0;
    f32 time = 0.0f, next = 0.0f;
    for (; k + 1 < keys; ++k) {
        cgltf_accessor_read_float(s.input, k + 1, &next, 1);
        if (next > t) break;
    }
    const size_t k1 = std::min(k + 1, keys - 1);
    cgltf_accessor_read_float(s.input, k, &time, 1);
    cgltf_accessor_read_float(s.input, k1, &next, 1);
    f32 a[4] = {}, b[4] = {};
    cgltf_accessor_read_float(s.output, cubic ? k * 3 + 1 : k, a, static_cast<cgltf_size>(comps));
    cgltf_accessor_read_float(s.output, cubic ? k1 * 3 + 1 : k1, b, static_cast<cgltf_size>(comps));
    const f32 u = k1 != k && t > time && s.interpolation != cgltf_interpolation_type_step ? std::clamp((t - time) / std::max(next - time, 1e-6f), 0.0f, 1.0f) : 0.0f;
    if (comps == 4) {
        const Quat q = blend({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, u);
        out[0] = q.x, out[1] = q.y, out[2] = q.z, out[3] = q.w;
    } else
        for (int i = 0; i < comps; ++i) out[i] = a[i] + (b[i] - a[i]) * u;
}

} // namespace

bool loadCameraClips(const std::string& file, std::vector<CameraClip>& out, std::string& error) {
    out.clear();
    std::ifstream in(std::filesystem::path(std::u8string(file.begin(), file.end())), std::ios::binary);
    if (!in) return error = "can't read the file", false;
    const std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    cgltf_options options{};
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
    if (r == cgltf_result_success) r = cgltf_load_buffers(&options, data, file.c_str());
    if (r == cgltf_result_success) r = cgltf_validate(data); // accessors inside their buffers
    if (r != cgltf_result_success) {
        if (data) cgltf_free(data);
        return error = "invalid glTF", false;
    }
    cgltf_node* node = nullptr;
    for (cgltf_size i = 0; i < data->nodes_count && !node; ++i)
        if (data->nodes[i].camera) node = &data->nodes[i];
    if (!node) {
        cgltf_free(data);
        return error = "no camera node", false;
    }
    const cgltf_camera& camera = *node->camera;
    const f32 fov = camera.type == cgltf_camera_type_perspective ? camera.data.perspective.yfov * kRadToDeg : 60.0f;
    for (cgltf_size a = 0; a < data->animations_count; ++a) {
        const cgltf_animation& anim = data->animations[a];
        CameraClip clip;
        clip.name = anim.name && *anim.name ? anim.name : "clip" + std::to_string(a);
        f32 duration = 0.0f;
        bool moves = false;
        for (cgltf_size c = 0; c < anim.channels_count; ++c) {
            if (anim.channels[c].target_node != node) continue;
            moves = true;
            const cgltf_accessor* input = anim.channels[c].sampler->input;
            f32 last = 0.0f;
            if (input->count) cgltf_accessor_read_float(input, input->count - 1, &last, 1);
            duration = std::max(duration, last);
        }
        if (!moves) continue;
        const f32 count = std::ceil(duration * kRate - 1e-3f);
        const u32 frames = (count > 0.0f ? std::min(static_cast<u32>(std::min(count, 1e9f)), kMostFrames) : 0u) + 1;
        clip.duration = static_cast<f32>(frames - 1) / kRate;
        cgltf_node posed = *node; // the file's node stays at rest for the next animation
        for (u32 f = 0; f < frames; ++f) {
            const f32 t = static_cast<f32>(f) / kRate;
            for (cgltf_size c = 0; c < anim.channels_count; ++c) {
                const cgltf_animation_channel& ch = anim.channels[c];
                if (ch.target_node != node || !ch.sampler->input->count) continue;
                if (ch.target_path == cgltf_animation_path_type_translation) sampleChannel(*ch.sampler, 3, t, posed.translation);
                if (ch.target_path == cgltf_animation_path_type_rotation) sampleChannel(*ch.sampler, 4, t, posed.rotation);
                if (ch.target_path == cgltf_animation_path_type_scale) sampleChannel(*ch.sampler, 3, t, posed.scale);
            }
            posed.has_translation = posed.has_rotation = posed.has_scale = 1;
            clip.keys.push_back(keyOf(posed, fov));
        }
        out.push_back(std::move(clip));
    }
    if (out.empty()) out.push_back({"still", {keyOf(*node, fov)}, 0.0f}); // a camera that doesn't move
    cgltf_free(data);
    return true;
}

CameraKey sampleCamera(const CameraClip& clip, f32 seconds) {
    if (clip.keys.empty()) return {};
    const f32 last = static_cast<f32>(clip.keys.size() - 1);
    const f32 frame = seconds > 0.0f ? std::min(seconds * kRate, last) : 0.0f;
    const size_t a = static_cast<size_t>(frame), b = std::min(a + 1, clip.keys.size() - 1);
    const f32 u = frame - static_cast<f32>(a);
    const CameraKey &ka = clip.keys[a], &kb = clip.keys[b];
    return {lerp(ka.position, kb.position, u), blend(ka.rotation, kb.rotation, u), ka.fovDegrees + (kb.fovDegrees - ka.fovDegrees) * u};
}

} // namespace mkrender::tool
