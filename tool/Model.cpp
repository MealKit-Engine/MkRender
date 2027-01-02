#include "Model.h"

#include "ImportSettings.h"
#include "Retarget.h"
#include "Strings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR // sky HDRIs (Assets::environment)
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace mkrender::tool {
namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

bool readFile(const std::filesystem::path& path, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false; // A file field can hold a folder while its name is typed: reading one throws
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// cgltf file reading through std::filesystem, so UTF-8 paths (non-ASCII folder names) work
cgltf_result cgltfRead(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) {
    std::string bytes;
    if (!readFile(pathOf(path), bytes)) return cgltf_result_file_not_found;
    void* buffer = std::malloc(bytes.size() ? bytes.size() : 1);
    if (!buffer) return cgltf_result_out_of_memory;
    std::memcpy(buffer, bytes.data(), bytes.size());
    *size = bytes.size();
    *data = buffer;
    return cgltf_result_success;
}

void cgltfRelease(const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); }

u16 toHalf(f32 value) {
    u32 bits;
    std::memcpy(&bits, &value, 4);
    const u32 sign = (bits >> 16) & 0x8000u;
    const i32 exponent = static_cast<i32>((bits >> 23) & 0xFFu) - 127 + 15;
    u32 mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0) {
        if (exponent < -10) return static_cast<u16>(sign);
        mantissa |= 0x800000u;
        return static_cast<u16>(sign | (mantissa >> (14 - exponent)));
    }
    if (exponent >= 31) return static_cast<u16>(sign | 0x7C00u);
    return static_cast<u16>(sign | (static_cast<u32>(exponent) << 10) | (mantissa >> 13));
}

u32 encodeColor(const f32 linear[4]) {
    const auto channel = [](f32 v, bool gamma) {
        const f32 c = std::clamp(v, 0.0f, 1.0f);
        return static_cast<u32>(std::lround((gamma ? std::pow(c, 1.0f / 2.2f) : c) * 255.0f));
    };
    return channel(linear[0], true) | (channel(linear[1], true) << 8) | (channel(linear[2], true) << 16) | (channel(linear[3], false) << 24);
}

// Skin reading state: how the joints of each of the file's skins map to the one Skeleton they share
struct SkinState {
    struct Bind {
        const cgltf_skin* skin = nullptr;
        std::vector<u16> remap;       // skin.joints index → Skeleton index
        Mat4 mesh = Mat4::identity(); // moves its vertices to the bind space of the skins before it
    };
    std::vector<Bind> skins;
    std::vector<const cgltf_node*> nodes; // Skeleton index → node (nullptr: a joint's second bind matrix)
    const Bind* of(const cgltf_node& node) const {
        for (const Bind& b : skins)
            if (node.skin && b.skin == node.skin) return &b;
        return nullptr;
    }
    i32 jointOf(const cgltf_node* n) const { // the closest joint among the node or its ancestors (0 if none: root)
        for (; n; n = n->parent)
            for (size_t i = 0; i < nodes.size(); ++i)
                if (nodes[i] == n) return static_cast<i32>(i);
        return 0;
    }
};

u32 packWeights(const f32 w[4]) {
    f32 sum = w[0] + w[1] + w[2] + w[3];
    if (sum <= 0.0f) return 0xFFu;
    u32 q[4], total = 0;
    for (int i = 0; i < 4; ++i) total += q[i] = static_cast<u32>(std::lround(std::clamp(w[i] / sum, 0.0f, 1.0f) * 255.0f));
    // Make the sum 255 (adjusting the largest weight)
    int big = 0;
    for (int i = 1; i < 4; ++i) if (q[i] > q[big]) big = i;
    q[big] = static_cast<u32>(static_cast<i32>(q[big]) + 255 - static_cast<i32>(total));
    return q[0] | (q[1] << 8) | (q[2] << 16) | (q[3] << 24);
}

Quat nlerpQuat(Quat a, Quat b, f32 t) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const f32 s = d < 0.0f ? -1.0f : 1.0f;
    Quat q{a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t};
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return len > 0.0f ? Quat{q.x / len, q.y / len, q.z / len, q.w / len} : Quat{};
}

// glTF column-major matrix → row vector convention Mat4 (memory as is: column i becomes row i)
Mat4 fromGltf(const f32 m[16]) {
    Mat4 r;
    std::memcpy(&r.m[0][0], m, sizeof(f32) * 16);
    return r;
}

// As the engine's asset/ModelImport.cpp
// false: the matrix flattens (left as it is)
bool inverseAffine(const Mat4& in, Mat4& out) {
    const auto& m = in.m;
    f64 c[3][3]; // cofactors, transposed
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) {
            const int a = (i + 1) % 3, b = (i + 2) % 3, d = (k + 1) % 3, e = (k + 2) % 3;
            c[k][i] = static_cast<f64>(m[a][d]) * m[b][e] - static_cast<f64>(m[a][e]) * m[b][d];
        }
    const f64 det = m[0][0] * c[0][0] + m[0][1] * c[1][0] + m[0][2] * c[2][0];
    if (!(std::fabs(det) > 1e-30)) return false;
    Mat4 r = Mat4::identity();
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) r.m[i][k] = static_cast<f32>(c[i][k] / det);
    for (int k = 0; k < 3; ++k) r.m[3][k] = static_cast<f32>(-(m[3][0] * c[0][k] + m[3][1] * c[1][k] + m[3][2] * c[2][k]) / det);
    out = r;
    return true;
}

// The same bind matrix but for rounding (an exporter computes it per skin)
bool sameBind(const Mat4& a, const Mat4& b) {
    f32 turn = 0.0f, move = 0.0f, turned = 0.0f, moved = 0.0f;
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 3; ++k) {
            f32& most = i < 3 ? turn : move;
            f32& apart = i < 3 ? turned : moved;
            most = std::max({most, std::fabs(a.m[i][k]), std::fabs(b.m[i][k])});
            apart = std::max(apart, std::fabs(a.m[i][k] - b.m[i][k]));
        }
    return turned <= 1e-4f * turn && moved <= 1e-4f * (turn + move);
}

// The nodes as a Skeleton, parents first. Nodes between two of them come along, and so do those down from where all of them meet: what moves or
// turns there counts. Inverse binds stay identity
void buildSkeleton(const std::vector<const cgltf_node*>& wanted, std::vector<const cgltf_node*>& nodes, Skeleton& out) {
    std::unordered_set<const cgltf_node*> in;
    std::vector<const cgltf_node*> list, tops;
    for (const cgltf_node* n : wanted)
        if (in.insert(n).second) list.push_back(n);
    for (size_t i = 0, count = list.size(); i < count; ++i) {
        const cgltf_node* above = list[i]->parent;
        while (above && !in.count(above)) above = above->parent;
        if (!above) {
            tops.push_back(list[i]);
            continue;
        }
        for (const cgltf_node* n = list[i]->parent; n != above && in.insert(n).second; n = n->parent) list.push_back(n);
    }
    const cgltf_node* meet = tops.empty() ? nullptr : tops[0]->parent; // the nearest node above all tops (Blender: the armature object)
    for (const cgltf_node* top : tops)
        for (;; meet = meet->parent) {
            const cgltf_node* n = top->parent;
            while (n && n != meet) n = n->parent;
            if (n == meet) break;
        }
    for (const cgltf_node* top : tops)
        for (const cgltf_node* n = top->parent; n != meet && in.insert(n).second; n = n->parent) list.push_back(n);

    std::vector<std::pair<u32, const cgltf_node*>> order;
    for (const cgltf_node* n : list) {
        u32 depth = 0;
        for (const cgltf_node* p = n->parent; p; p = p->parent) depth += in.count(p) ? 1 : 0;
        order.emplace_back(depth, n);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::unordered_map<const cgltf_node*, i32> index;
    nodes.clear();
    out = {};
    for (size_t k = 0; k < order.size(); ++k) {
        const cgltf_node* n = order[k].second;
        index.emplace(n, static_cast<i32>(k));
        nodes.push_back(n);
        Skeleton::Joint j;
        j.name = n->name ? n->name : "joint" + std::to_string(k);
        if (const auto parent = index.find(n->parent); parent != index.end()) j.parent = parent->second;
        if (n->has_translation) j.rest.translation = {n->translation[0], n->translation[1], n->translation[2]};
        if (n->has_rotation) j.rest.rotation = {n->rotation[0], n->rotation[1], n->rotation[2], n->rotation[3]};
        if (n->has_scale) j.rest.scale = {n->scale[0], n->scale[1], n->scale[2]};
        j.inverseBind = Mat4::identity();
        out.joints.push_back(std::move(j));
    }
    if (meet) {
        f32 m[16];
        cgltf_node_transform_world(meet, m);
        out.root = fromGltf(m);
    }
}

// Nodes something is drawn with: joints with a weight, what a mesh without a skin hangs from, and all above them
std::unordered_set<const cgltf_node*> drawnNodes(const cgltf_data& data) {
    std::unordered_set<const cgltf_node*> out;
    const auto mark = [&](const cgltf_node* n) {
        while (n && out.insert(n).second) n = n->parent;
    };
    for (cgltf_size i = 0; i < data.nodes_count; ++i) {
        const cgltf_node& node = data.nodes[i];
        if (!node.mesh) continue;
        if (!node.skin) {
            mark(&node);
            continue;
        }
        for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
            const cgltf_accessor *joints = nullptr, *weights = nullptr;
            const cgltf_primitive& prim = node.mesh->primitives[p];
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                if (prim.attributes[a].index != 0) continue;
                if (prim.attributes[a].type == cgltf_attribute_type_joints) joints = prim.attributes[a].data;
                if (prim.attributes[a].type == cgltf_attribute_type_weights) weights = prim.attributes[a].data;
            }
            for (cgltf_size v = 0; joints && weights && v < joints->count; ++v) {
                cgltf_uint j[4] = {};
                f32 w[4] = {};
                cgltf_accessor_read_uint(joints, v, j, 4);
                cgltf_accessor_read_float(weights, v, w, 4);
                for (int k = 0; k < 4; ++k)
                    if (w[k] > 0.0f && j[k] < node.skin->joints_count) mark(node.skin->joints[j[k]]);
            }
        }
    }
    return out;
}

// Nodes that constraints follow come along with the joints (or nodes above them) that follow them
void addFollowed(const cgltf_data& data, const std::vector<JointConstraint>& constraints, std::vector<const cgltf_node*>& wanted) {
    if (constraints.empty() || wanted.empty()) return;
    std::unordered_set<const cgltf_node*> in;
    const auto add = [&](const cgltf_node* n) {
        while (n && in.insert(n).second) n = n->parent;
    };
    for (const cgltf_node* n : wanted) add(n);
    for (bool any = true; any;) {
        any = false;
        for (const JointConstraint& c : constraints) {
            if (c.source >= data.nodes_count || !in.count(&data.nodes[c.joint]) || in.count(&data.nodes[c.source])) continue;
            wanted.push_back(&data.nodes[c.source]);
            add(wanted.back());
            any = true;
        }
    }
}

// The file's constraints, nodes to joints
void addConstraints(const cgltf_data& data, const SkinState& state, const std::vector<JointConstraint>& from, Skeleton& skeleton) {
    const auto jointAt = [&](u32 node) { return node < data.nodes_count ? static_cast<u32>(std::find(state.nodes.begin(), state.nodes.end(), &data.nodes[node]) - state.nodes.begin()) : ~0u; };
    for (JointConstraint c : from) {
        c.joint = jointAt(c.joint);
        if (c.joint >= state.nodes.size()) continue; // moves nothing that is drawn
        c.source = jointAt(c.source);
        skeleton.constraints.push_back(c);
    }
}

// All skins of the file → one Skeleton. Skins that bind a joint another way than the one before them: a mesh bound elsewhere as a whole is moved
// there (Bind::mesh), anything else gets a joint of its own that follows the real one. false if there are too many joints
bool readSkins(const cgltf_data& data, const std::vector<JointConstraint>& constraints, SkinState& state, Skeleton& out, std::string& why, std::vector<std::string>& warnings) {
    std::vector<const cgltf_node*> wanted;
    for (cgltf_size s = 0; s < data.skins_count; ++s) wanted.insert(wanted.end(), data.skins[s].joints, data.skins[s].joints + data.skins[s].joints_count);
    if (wanted.empty()) return false;
    addFollowed(data, constraints, wanted);
    buildSkeleton(wanted, state.nodes, out);
    if (const size_t all = out.joints.size(); all > kMaxJoints) { // leave out what moves no vertex (hair tips, twist helpers of an exporter)
        const std::unordered_set<const cgltf_node*> drawn = drawnNodes(data);
        std::erase_if(wanted, [&](const cgltf_node* n) { return !drawn.count(n); });
        addFollowed(data, constraints, wanted);
        buildSkeleton(wanted, state.nodes, out);
        if (wanted.empty() || out.joints.size() > kMaxJoints) {
            why = trf("%d joints, %d of them move vertices (max %d)", static_cast<int>(all), static_cast<int>(out.joints.size()), static_cast<int>(kMaxJoints));
            out = {};
            return false;
        }
        warnings.push_back(trf("%d joints (max %d): %d that move no vertex are left out", static_cast<int>(all), static_cast<int>(kMaxJoints), static_cast<int>(all - out.joints.size())));
    }
    const size_t joints = out.joints.size();
    std::unordered_map<const cgltf_node*, u16> index;
    for (size_t k = 0; k < joints; ++k) index.emplace(state.nodes[k], static_cast<u16>(k));
    std::vector<u8> bound(joints, 0);
    std::vector<std::pair<u16, u16>> again; // joint → the one with its next bind matrix
    for (cgltf_size s = 0; s < data.skins_count; ++s) {
        const cgltf_skin& skin = data.skins[s];
        SkinState::Bind bind;
        bind.skin = &skin;
        bind.remap.assign(skin.joints_count, 0);
        std::vector<Mat4> binds(skin.joints_count, Mat4::identity());
        bool first = true, whole = true;
        for (size_t i = 0; i < skin.joints_count; ++i) {
            f32 ib[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            if (skin.inverse_bind_matrices) cgltf_accessor_read_float(skin.inverse_bind_matrices, i, ib, 16);
            binds[i] = fromGltf(ib);
            const auto at = index.find(skin.joints[i]);
            if (at == index.end()) { // left out: no vertex asks for it
                bind.remap[i] = 0xFFFF;
                continue;
            }
            bind.remap[i] = at->second;
            if (!bound[at->second]) continue;
            const Mat4& before = out.joints[at->second].inverseBind;
            Mat4 back;
            if (std::exchange(first, false) && !sameBind(binds[i], before) && inverseAffine(before, back)) bind.mesh = binds[i] * back;
            whole = whole && sameBind(binds[i], bind.mesh * before);
        }
        Mat4 toMesh;
        if (!whole || !inverseAffine(bind.mesh, toMesh)) bind.mesh = toMesh = Mat4::identity();
        for (size_t i = 0; i < skin.joints_count; ++i) {
            u16& to = bind.remap[i];
            if (to == 0xFFFF) {
                to = 0;
                continue;
            }
            if (!std::exchange(bound[to], u8{1})) {
                out.joints[to].inverseBind = whole ? toMesh * binds[i] : binds[i];
                continue;
            }
            if (whole || sameBind(binds[i], out.joints[to].inverseBind)) continue;
            u16 have = to;
            for (const auto& [from, next] : again)
                if (from == to && sameBind(binds[i], out.joints[next].inverseBind)) have = next;
            if (have == to) {
                have = static_cast<u16>(out.joints.size());
                again.emplace_back(to, have);
                Skeleton::Joint j;
                j.name = out.joints[to].name + " (bind " + std::to_string(s + 1) + ")";
                j.parent = to;
                j.inverseBind = binds[i];
                out.joints.push_back(std::move(j));
                state.nodes.push_back(nullptr);
            }
            to = have;
        }
        state.skins.push_back(std::move(bind));
    }
    if (out.joints.size() > kMaxJoints) {
        why = std::to_string(out.joints.size()) + " joints with the ones its skins bind differently (max " + std::to_string(kMaxJoints) + ")";
        out = {};
        state = {};
        return false;
    }
    std::vector<Mat4> world;
    std::vector<JointPose> rest;
    restPose(out, rest);
    jointMatrices(out, rest, world);
    for (size_t k = 0; k < joints; ++k) // on no skin: only meshes that hang from it use it, where it stands
        if (!bound[k]) inverseAffine(world[k], out.joints[k].inverseBind);
    return true;
}

// glTF animation → clip baked at 30 Hz. Channels that move non-joint nodes and morph weights are dropped.
// Interpolation: linear (rotations nlerp), step, and cubic spline as linear between key values (tangents unused)
AnimationClip bakeClip(const cgltf_animation& anim, const SkinState& state, const Skeleton& skeleton, size_t index) {
    AnimationClip clip;
    clip.name = anim.name && *anim.name ? anim.name : "clip" + std::to_string(index);
    f32 duration = 0.0f;
    for (cgltf_size c = 0; c < anim.channels_count; ++c) {
        const cgltf_accessor* input = anim.channels[c].sampler->input;
        if (input->count) {
            f32 last = 0.0f;
            cgltf_accessor_read_float(input, input->count - 1, &last, 1);
            duration = std::max(duration, last);
        }
    }
    const u32 joints = static_cast<u32>(skeleton.joints.size());
    clip.frames = static_cast<u32>(std::ceil(duration * static_cast<f32>(kClipFrameRate) - 1e-3f)) + 1;
    clip.duration = static_cast<f32>(clip.frames - 1) / static_cast<f32>(kClipFrameRate);
    clip.poses.resize(static_cast<size_t>(clip.frames) * joints);
    for (u32 f = 0; f < clip.frames; ++f)
        for (u32 j = 0; j < joints; ++j) clip.poses[static_cast<size_t>(f) * joints + j] = skeleton.joints[j].rest;
    clip.keyed.assign(joints, 0);
    for (cgltf_size c = 0; c < anim.channels_count; ++c) {
        const cgltf_animation_channel& ch = anim.channels[c];
        i32 joint = -1;
        for (size_t k = 0; k < state.nodes.size(); ++k)
            if (state.nodes[k] == ch.target_node) joint = static_cast<i32>(k);
        const cgltf_animation_path_type path = ch.target_path;
        if (joint < 0 || path == cgltf_animation_path_type_weights || path == cgltf_animation_path_type_invalid) continue;
        clip.keyed[static_cast<size_t>(joint)] = 1;
        const cgltf_animation_sampler& s = *ch.sampler;
        const size_t keys = s.input->count;
        if (keys == 0) continue;
        const int comps = path == cgltf_animation_path_type_rotation ? 4 : 3;
        const bool cubic = s.interpolation == cgltf_interpolation_type_cubic_spline;
        std::vector<f32> times(keys), values(keys * comps);
        for (size_t k = 0; k < keys; ++k) {
            cgltf_accessor_read_float(s.input, k, &times[k], 1);
            cgltf_accessor_read_float(s.output, cubic ? k * 3 + 1 : k, &values[k * comps], comps);
        }
        for (u32 f = 0; f < clip.frames; ++f) {
            const f32 t = static_cast<f32>(f) / static_cast<f32>(kClipFrameRate);
            size_t k = 0;
            while (k + 1 < keys && times[k + 1] <= t) ++k;
            size_t k1 = std::min(k + 1, keys - 1);
            f32 u = 0.0f;
            if (k1 != k && t > times[k] && s.interpolation != cgltf_interpolation_type_step)
                u = std::clamp((t - times[k]) / std::max(times[k1] - times[k], 1e-6f), 0.0f, 1.0f);
            const f32* a = &values[k * comps];
            const f32* b = &values[k1 * comps];
            JointPose& pose = clip.poses[static_cast<size_t>(f) * joints + static_cast<size_t>(joint)];
            if (path == cgltf_animation_path_type_rotation)
                pose.rotation = nlerpQuat({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, u);
            else {
                const Vec3 v = lerp(Vec3{a[0], a[1], a[2]}, Vec3{b[0], b[1], b[2]}, u);
                if (path == cgltf_animation_path_type_translation) pose.translation = v;
                else pose.scale = v;
            }
        }
    }
    return clip;
}

// Skeleton::Joint::tip: from the vertices a joint moves most, seen from the joint: where their middle is, or the way a long shape (an arm) goes
void findTips(const cgltf_data& data, const std::vector<const cgltf_node*>& nodes, Skeleton& skeleton) {
    std::unordered_map<const cgltf_node*, size_t> index;
    for (size_t j = 0; j < nodes.size(); ++j)
        if (nodes[j]) index.emplace(nodes[j], j);
    struct Cloud {
        f64 count = 0.0, at[3] = {}, by[3][3] = {}; // sums of places and of their products
    };
    std::vector<Cloud> clouds(nodes.size());
    for (cgltf_size n = 0; n < data.nodes_count; ++n) {
        const cgltf_node& node = data.nodes[n];
        if (!node.mesh || !node.skin) continue;
        std::vector<Mat4> binds(node.skin->joints_count, Mat4::identity());
        for (size_t i = 0; i < binds.size() && node.skin->inverse_bind_matrices; ++i) {
            f32 m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            cgltf_accessor_read_float(node.skin->inverse_bind_matrices, i, m, 16);
            binds[i] = fromGltf(m);
        }
        for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
            const cgltf_primitive& prim = node.mesh->primitives[p];
            const cgltf_accessor *places = nullptr, *joints = nullptr, *weights = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                if (prim.attributes[a].index != 0) continue;
                if (prim.attributes[a].type == cgltf_attribute_type_position) places = prim.attributes[a].data;
                if (prim.attributes[a].type == cgltf_attribute_type_joints) joints = prim.attributes[a].data;
                if (prim.attributes[a].type == cgltf_attribute_type_weights) weights = prim.attributes[a].data;
            }
            for (cgltf_size v = 0; places && joints && weights && v < places->count; ++v) {
                cgltf_uint j[4] = {};
                f32 w[4] = {}, at[3] = {};
                cgltf_accessor_read_uint(joints, v, j, 4);
                cgltf_accessor_read_float(weights, v, w, 4);
                const size_t k = static_cast<size_t>(std::max_element(w, w + 4) - w);
                if (w[k] < 0.5f || j[k] >= binds.size()) continue;
                const auto found = index.find(node.skin->joints[j[k]]);
                if (found == index.end()) continue;
                cgltf_accessor_read_float(places, v, at, 3);
                const auto& m = binds[j[k]].m;
                Cloud& c = clouds[found->second];
                f64 local[3];
                for (int k2 = 0; k2 < 3; ++k2) local[k2] = at[0] * m[0][k2] + at[1] * m[1][k2] + at[2] * m[2][k2] + m[3][k2];
                c.count += 1.0;
                for (int r = 0; r < 3; ++r) {
                    c.at[r] += local[r];
                    for (int k2 = 0; k2 < 3; ++k2) c.by[r][k2] += local[r] * local[k2];
                }
            }
        }
    }
    for (size_t j = 0; j < clouds.size(); ++j) {
        const Cloud& c = clouds[j];
        if (c.count < 1.0) continue;
        f64 spread[3][3], all = 0.0;
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k) spread[r][k] = c.by[r][k] / c.count - c.at[r] * c.at[k] / (c.count * c.count);
        for (int r = 0; r < 3; ++r) all += spread[r][r];
        const Vec3 middle{static_cast<f32>(c.at[0] / c.count), static_cast<f32>(c.at[1] / c.count), static_cast<f32>(c.at[2] / c.count)};
        Vec3 way = normalize(middle);
        f32 along = 0.0f;
        for (int i = 0; i < 32; ++i) { // the longest axis
            const auto row = [&](int r) { return static_cast<f32>((spread[r][0] * way.x + spread[r][1] * way.y + spread[r][2] * way.z) / std::max(all, 1e-30)); };
            const Vec3 next{row(0), row(1), row(2)};
            along = length(next);
            if (along > 1e-6f) way = normalize(next);
        }
        skeleton.joints[j].tip = along > 0.75f && dot(way, middle) > 0.0f ? way * length(middle) : middle;
    }
}

// Skeleton::human: from the file's VRM part, the joints' names and the sidecar
void findHuman(const std::vector<std::pair<std::string, u32>>& bones, const cgltf_data& data, const ImportSettings& importing,
               const std::vector<const cgltf_node*>& nodes, Skeleton& skeleton, std::vector<std::string>& problems) {
    std::vector<std::pair<std::string, i32>> known;
    for (const auto& [bone, node] : bones)
        if (const auto at = std::find(nodes.begin(), nodes.end(), &data.nodes[node]); at != nodes.end()) known.emplace_back(bone, static_cast<i32>(at - nodes.begin()));
    mapHumanBones(skeleton, known, importing.bones, problems);
}

// A file without meshes: the clips of its animated nodes, for other models (<model>.import "animations <file>"). Cameras are the cutscene editor's.
// false: nothing moves. An import scale isn't for these files: the model that uses them has one
bool importClips(const cgltf_data& data, const ImportSettings& importing, AnimationFile& model) {
    std::vector<const cgltf_node*> wanted;
    for (cgltf_size s = 0; s < data.skins_count; ++s) wanted.insert(wanted.end(), data.skins[s].joints, data.skins[s].joints + data.skins[s].joints_count);
    const auto camera = [](const cgltf_node& n) {
        return n.camera || std::any_of(n.children, n.children + n.children_count, [](const cgltf_node* c) { return c->camera != nullptr; });
    };
    bool moves = false;
    for (cgltf_size a = 0; a < data.animations_count; ++a)
        for (cgltf_size c = 0; c < data.animations[a].channels_count; ++c) {
            const cgltf_animation_channel& ch = data.animations[a].channels[c];
            if (!ch.target_node || ch.target_path == cgltf_animation_path_type_weights || ch.target_path == cgltf_animation_path_type_invalid || camera(*ch.target_node)) continue;
            wanted.push_back(ch.target_node);
            moves = true;
        }
    model = {};
    if (!moves) return false;
    SkinState state;
    // Without a skin only the moving nodes are known. Which bones of a human they are, and how it stands, takes the others too: all below the armature,
    // or below the first node where there is none
    std::vector<std::string> problems; // shown with the bones
    const std::vector<const cgltf_node*> moving = wanted;
    for (const bool first : {false, true}) {
        if (data.skins_count) break;
        std::unordered_set<const cgltf_node*> in;
        const auto add = [&](const auto& self, const cgltf_node* n) -> void {
            if (n->mesh || n->camera || n->light || !in.insert(n).second) return;
            wanted.push_back(n);
            for (cgltf_size c = 0; c < n->children_count; ++c) self(self, n->children[c]);
        };
        wanted = moving;
        for (const cgltf_node* n : moving) {
            while (n->parent && (first || n->parent->parent)) n = n->parent;
            add(add, n);
        }
        buildSkeleton(wanted, state.nodes, model.skeleton);
        findHuman(humanBones(data), data, importing, state.nodes, model.skeleton, problems);
        if (!model.skeleton.human.empty()) break;
        wanted = moving;
    }
    if (model.skeleton.human.empty()) {
        buildSkeleton(wanted, state.nodes, model.skeleton);
        if (data.skins_count) findHuman(humanBones(data), data, importing, state.nodes, model.skeleton, problems);
    }
    if (state.nodes.size() > 0x7FFF) return false;
    findTips(data, state.nodes, model.skeleton);
    for (cgltf_size a = 0; a < data.animations_count; ++a) {
        AnimationClip clip = bakeClip(data.animations[a], state, model.skeleton, a);
        if (std::find(clip.keyed.begin(), clip.keyed.end(), u8{1}) != clip.keyed.end()) model.clips.push_back(std::move(clip));
    }
    return !model.clips.empty();
}

// Style preset material features from Blender custom properties (glTF material extras "mealkit_outline" ...), the engine's asset/ModelCache.cpp
struct FeatureKey {
    const char* key;
    const char* label; // Blender panel (English)
    u32 feature;       // kMaterial*
    bool color;        // three linear color values (otherwise a single number)
    size_t offset;     // value within MaterialData
    bool main = true;  // a non-color key that turns the feature on (glowSpeed and glowFlicker only set values)
    enum { Factor, Signed, Whole } number = Factor; // from 0 up, any number, a u32 that is 0 or 1
};
const FeatureKey kFeatureKeys[] = {
    {"outline", "Outline width (m)", kMaterialOutline, false, offsetof(MaterialData, outlineWidth)},
    {"outlineColor", "Outline color", kMaterialOutline, true, offsetof(MaterialData, outlineColor)},
    {"outlineWidthMode", "Outline width: 0 = meters, 1 = share of the picture's height", kMaterialOutline, false, offsetof(MaterialData, outlineWidthMode), false, FeatureKey::Whole},
    {"outlineSmoothNormals", "Outline closes hard edges (0 or 1)", kMaterialOutline, false, offsetof(MaterialData, outlineSmoothNormals), false, FeatureKey::Whole},
    {"outlineLightingMix", "Outline takes the surface's light (0..1, toon)", kMaterialOutline, false, offsetof(MaterialData, outlineLightingMix), false},
    {"toon", "Toon shade edge (0 soft .. 1 hard)", kMaterialToon, false, offsetof(MaterialData, shadingToony)},
    {"shadeColor", "Toon shade color", kMaterialToon, true, offsetof(MaterialData, shadeColor)},
    {"shadingShift", "Toon shade shift (-1..1, above 0 = more lit)", kMaterialToon, false, offsetof(MaterialData, shadingShift), false, FeatureKey::Signed},
    {"receiveShadow", "Toon shadows received (0..1)", kMaterialToon, false, offsetof(MaterialData, receiveShadow), false},
    {"giEqualization", "Toon even ambient light (0..1)", kMaterialToon, false, offsetof(MaterialData, giEqualization), false},
    {"parametricRimColor", "Toon rim light color", kMaterialToon, true, offsetof(MaterialData, parametricRimColor)},
    {"parametricRimFresnelPower", "Toon rim light narrowness", kMaterialToon, false, offsetof(MaterialData, parametricRimFresnelPower), false},
    {"parametricRimLift", "Toon rim light reach (-1..1)", kMaterialToon, false, offsetof(MaterialData, parametricRimLift), false, FeatureKey::Signed},
    {"rimLightingMix", "Toon rim and matcap take the light (0..1)", kMaterialToon, false, offsetof(MaterialData, rimLightingMix), false},
    {"hairHighlightColor", "Toon hair highlight color", kMaterialToon, true, offsetof(MaterialData, hairHighlightColor)},
    {"hairHighlightPosition", "Toon hair highlight height (-1..1)", kMaterialToon, false, offsetof(MaterialData, hairHighlightPosition), false, FeatureKey::Signed},
    {"hairHighlightWidth", "Toon hair highlight width", kMaterialToon, false, offsetof(MaterialData, hairHighlightWidth), false},
    {"hairHighlightSoftness", "Toon hair highlight soft edge (0..1)", kMaterialToon, false, offsetof(MaterialData, hairHighlightSoftness), false},
    {"wind", "Wind sway (m, vertex alpha)", kMaterialWind, false, offsetof(MaterialData, windStrength)},
    {"rim", "Rim light strength", kMaterialRim, false, offsetof(MaterialData, rimStrength)},
    {"rimColor", "Rim light color", kMaterialRim, true, offsetof(MaterialData, rimColor)},
    {"dissolve", "Dissolve edge width", kMaterialDissolve, false, offsetof(MaterialData, dissolveEdge)},
    {"dissolveColor", "Dissolve edge glow", kMaterialDissolve, true, offsetof(MaterialData, dissolveColor)},
    {"glow", "Emissive pulse depth (0..1)", kMaterialGlow, false, offsetof(MaterialData, glowDepth)},
    {"glowSpeed", "Emissive pulse speed (Hz)", kMaterialGlow, false, offsetof(MaterialData, glowSpeed), false},
    {"glowFlicker", "Emissive flicker (0..1)", kMaterialGlow, false, offsetof(MaterialData, glowFlicker), false},
    {"subsurface", "Subsurface wrap (0..1)", kMaterialSubsurface, false, offsetof(MaterialData, subsurfaceWrap)},
    {"subsurfaceTint", "Subsurface tint color", kMaterialSubsurface, true, offsetof(MaterialData, subsurfaceTint)},
    {"water", "Water wave height (m)", kMaterialWater, false, offsetof(MaterialData, waterWave[0])},
    {"waterWaveLength", "Water wavelength (m)", kMaterialWater, false, offsetof(MaterialData, waterWave[1]), false},
    {"waterWaveSpeed", "Water wave speed (1 = deep water)", kMaterialWater, false, offsetof(MaterialData, waterWave[2]), false},
    {"waterFoamWidth", "Water shoreline foam width (m)", kMaterialWater, false, offsetof(MaterialData, waterWave[3]), false},
    {"waterDeepColor", "Water deep color", kMaterialWater, true, offsetof(MaterialData, waterDeepColor)},
    {"waterDepth", "Water depth for the deep color (m)", kMaterialWater, false, offsetof(MaterialData, waterDepth), false},
    {"waterNormalTiling", "Water detail normal tiling (m)", kMaterialWater, false, offsetof(MaterialData, waterSurface[0]), false},
    {"waterFlow", "Water detail scroll (repeats per second)", kMaterialWater, false, offsetof(MaterialData, waterSurface[1]), false},
    {"waterReflection", "Water reflection strength", kMaterialWater, false, offsetof(MaterialData, waterSurface[2]), false},
    {"waterFoam", "Water foam strength (0..1)", kMaterialWater, false, offsetof(MaterialData, waterSurface[3]), false},
};

// Top-level keys and values of an extras JSON object. Only numbers/number arrays are read as values (numbers); other values (strings/objects/booleans) get empty numbers.
// Stops where the format breaks (it's JSON written by the Blender exporter, so no strict validation)
struct ExtraValue {
    std::string key;
    std::vector<f32> numbers;
};

std::vector<ExtraValue> parseExtras(const char* json) {
    std::vector<ExtraValue> out;
    const char* p = json;
    const auto ws = [&] { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p; };
    const auto skipString = [&](std::string* text) { // p is the opening quote
        ++p;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) ++p;
            if (text) text->push_back(*p);
            ++p;
        }
        if (*p == '"') ++p;
    };
    const auto number = [&](f32& v) {
        char* end = nullptr;
        v = std::strtof(p, &end);
        if (end == p) return false;
        p = end;
        return true;
    };
    std::function<void()> skipValue = [&] {
        ws();
        if (*p == '"') return skipString(nullptr);
        if (*p == '{' || *p == '[') {
            const char close = *p == '{' ? '}' : ']';
            ++p;
            for (ws(); *p && *p != close; ws()) {
                if (*p == ',' || *p == ':') ++p;
                else skipValue();
            }
            if (*p) ++p;
            return;
        }
        while (*p && *p != ',' && *p != '}' && *p != ']') ++p; // numbers, true, false, null
    };
    ws();
    if (*p != '{') return out;
    ++p;
    for (;;) {
        ws();
        if (*p != '"') break;
        ExtraValue v;
        skipString(&v.key);
        ws();
        if (*p != ':') break;
        ++p;
        ws();
        f32 n = 0.0f;
        if (*p == '[') {
            const char* start = p++;
            bool numeric = true;
            for (ws(); *p && *p != ']'; ws()) {
                if (*p == ',') { ++p; continue; }
                if (!number(n)) { numeric = false; break; }
                v.numbers.push_back(n);
            }
            if (!numeric) {
                v.numbers.clear();
                p = start;
                skipValue();
            } else if (*p) {
                ++p;
            }
        } else if (!(*p == '-' || (*p >= '0' && *p <= '9')) || !number(n)) {
            skipValue();
        } else {
            v.numbers.push_back(n);
        }
        out.push_back(std::move(v));
        ws();
        if (*p != ',') break;
        ++p;
    }
    return out;
}

void applyMaterialExtras(const char* json, MaterialData& material, std::vector<std::string>& problems) {
    if (!json) return;
    for (const ExtraValue& v : parseExtras(json)) {
        if (v.key.rfind("mealkit_", 0) != 0) continue;
        const std::string name = v.key.substr(8);
        if (name.rfind("cloth", 0) == 0) continue; // the running game moves it (engine asset/Cloth.h): here it stands in its modeled shape
        const FeatureKey* key = nullptr;
        for (const FeatureKey& k : kFeatureKeys)
            if (name == k.key) key = &k;
        if (!key) {
            problems.push_back(trf("unknown engine feature '%s' (ignored)", v.key.c_str()));
            continue;
        }
        const size_t want = key->color ? 3 : 1;
        if (v.numbers.size() != want) {
            problems.push_back(trf(key->color ? trn("'%s' needs a color (3 numbers) (ignored)") : trn("'%s' needs a number (ignored)"), v.key.c_str()));
            continue;
        }
        u8* target = reinterpret_cast<u8*>(&material) + key->offset;
        if (key->number == FeatureKey::Whole) {
            const u32 whole = v.numbers[0] >= 0.5f ? 1u : 0u;
            std::memcpy(target, &whole, sizeof(whole));
        } else {
            for (size_t i = 0; i < want; ++i) {
                const f32 number = key->number == FeatureKey::Signed ? v.numbers[i] : std::max(v.numbers[i], 0.0f);
                std::memcpy(target + i * sizeof(f32), &number, sizeof(number));
            }
        }
        if (!key->color && key->main) material.features |= key->feature; // only main keys turn features on (color alone leaves it off by default)
    }
}

// Where a texture reads the vertices' coordinates: which set, and its place on them (KHR_texture_transform: scaled, turned, moved)
struct TexturePlace {
    cgltf_int set = 0;
    f32 x[3] = {1, 0, 0}, y[3] = {0, 1, 0};
    explicit TexturePlace(const cgltf_texture_view* view) {
        if (!view) return;
        set = view->texcoord;
        if (!view->has_transform) return;
        const cgltf_texture_transform& t = view->transform;
        if (t.has_texcoord) set = t.texcoord;
        const f32 c = std::cos(t.rotation), s = std::sin(t.rotation);
        x[0] = c * t.scale[0], x[1] = -s * t.scale[1], x[2] = t.offset[0];
        y[0] = s * t.scale[0], y[1] = c * t.scale[1], y[2] = t.offset[1];
    }
    bool same(const TexturePlace& o) const {
        for (int i = 0; i < 3; ++i)
            if (std::fabs(x[i] - o.x[i]) > 1e-5f || std::fabs(y[i] - o.y[i]) > 1e-5f) return false;
        return set == o.set;
    }
};

// A vertex has one pair of texture coordinates: those of the base color, or of the first texture there is without one
const cgltf_texture_view* leadingTexture(const cgltf_material* m) {
    if (!m) return nullptr;
    for (const cgltf_texture_view* v : {&m->pbr_metallic_roughness.base_color_texture, &m->normal_texture, &m->emissive_texture,
                                        &m->pbr_metallic_roughness.metallic_roughness_texture, &m->occlusion_texture})
        if (v->texture) return v;
    return nullptr;
}

struct Loader {
    ModelData& out;
    std::string path;
    std::vector<const cgltf_material*> materials;
    std::vector<std::pair<const cgltf_image*, u8>> imageKeys; // (image, usage) -> out.images index
    const SkinState* skin = nullptr; // the model's skins (every vertex gets weights then)
    const SkinState::Bind* bind = nullptr; // the skin of the node being read
    i32 rigidJoint = 0;              // joint of the node being read (primitives without joints follow it)
    MeshData* target = nullptr;      // out.mesh, or out.pieces while a piece is read
    u32 textureSize = 0;             // the model's import setting
    const cgltf_data* data = nullptr;
    VrmSource vrm;

    u16 material(const cgltf_material* m) {
        for (size_t i = 0; i < materials.size(); ++i)
            if (materials[i] == m) return static_cast<u16>(i);
        materials.push_back(m);
        return static_cast<u16>(materials.size() - 1);
    }

    void primitive(const cgltf_primitive& prim, const cgltf_node& from, const f32 m[16]) {
        const TexturePlace place(leadingTexture(prim.material));
        if (prim.type != cgltf_primitive_type_triangles) return;
        const cgltf_accessor *positions = nullptr, *normals = nullptr, *colors = nullptr, *texcoords = nullptr;
        const cgltf_accessor *jointsAttr = nullptr, *weightsAttr = nullptr;
        for (cgltf_size i = 0; i < prim.attributes_count; ++i) {
            const cgltf_attribute& a = prim.attributes[i];
            if (a.type == cgltf_attribute_type_position) positions = a.data;
            else if (a.type == cgltf_attribute_type_normal) normals = a.data;
            else if (a.type == cgltf_attribute_type_color && a.index == 0) colors = a.data;
            else if (a.type == cgltf_attribute_type_texcoord && a.index == place.set) texcoords = a.data;
            else if (a.type == cgltf_attribute_type_joints && a.index == 0) jointsAttr = a.data;
            else if (a.type == cgltf_attribute_type_weights && a.index == 0) weightsAttr = a.data;
        }
        if (!positions) return;
        const u16 mat = material(prim.material);
        if (prim.material && vrm.materials[static_cast<size_t>(prim.material - data->materials)].mtoon.used) colors = nullptr; // MToon doesn't read them
        // Column-major matrix; a negative determinant mirrors, so the winding flips once more
        const f32 det = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
        MeshData& mesh = *target;
        const u32 base = static_cast<u32>(mesh.vertices.size());
        const bool needNormals = normals == nullptr;
        for (cgltf_size i = 0; i < positions->count; ++i) {
            f32 p[3] = {}, n[3] = {0, 1, 0}, c[4] = {1, 1, 1, 1}, t[2] = {};
            cgltf_accessor_read_float(positions, i, p, 3);
            if (normals) cgltf_accessor_read_float(normals, i, n, 3);
            if (colors) cgltf_accessor_read_float(colors, i, c, cgltf_num_components(colors->type));
            if (texcoords) cgltf_accessor_read_float(texcoords, i, t, 2);
            const Vec3 wp{m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12], m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
                          m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]};
            const Vec3 wn = normalize(Vec3{m[0] * n[0] + m[4] * n[1] + m[8] * n[2], m[1] * n[0] + m[5] * n[1] + m[9] * n[2],
                                           m[2] * n[0] + m[6] * n[1] + m[10] * n[2]});
            // glTF is right-handed: flip z (texture coordinates stay, v down like DX12)
            Vertex v;
            v.position = {wp.x, wp.y, -wp.z};
            v.normal = {wn.x, wn.y, -wn.z};
            v.color = encodeColor(c);
            v.uv = packHalf2(place.x[0] * t[0] + place.x[1] * t[1] + place.x[2], place.y[0] * t[0] + place.y[1] * t[1] + place.y[2]);
            v.material = mat;
            mesh.vertices.push_back(v);
            if (skin && target == &out.mesh) {
                SkinWeights sw;
                sw.joints = static_cast<u32>(rigidJoint);
                if (bind && jointsAttr && weightsAttr) {
                    cgltf_uint j[4] = {};
                    f32 w[4] = {};
                    cgltf_accessor_read_uint(jointsAttr, i, j, 4);
                    cgltf_accessor_read_float(weightsAttr, i, w, 4);
                    sw.joints = 0;
                    for (int k = 0; k < 4; ++k) sw.joints |= static_cast<u32>(j[k] < bind->remap.size() ? bind->remap[j[k]] : 0) << (8 * k);
                    sw.weights = packWeights(w);
                }
                mesh.skin.push_back(sw);
            }
        }
        const cgltf_size indexCount = prim.indices ? prim.indices->count : positions->count;
        const bool flip = det >= 0.0f;
        const size_t firstIndex = mesh.indices.size();
        for (cgltf_size i = 0; i + 2 < indexCount; i += 3) {
            u32 tri[3];
            for (int k = 0; k < 3; ++k) tri[k] = static_cast<u32>(prim.indices ? cgltf_accessor_read_index(prim.indices, i + k) : i + k);
            mesh.indices.push_back(base + tri[0]);
            mesh.indices.push_back(base + (flip ? tri[2] : tri[1]));
            mesh.indices.push_back(base + (flip ? tri[1] : tri[2]));
        }
        if (needNormals) { // flat-ish normals from the triangles of this primitive
            for (size_t v = base; v < mesh.vertices.size(); ++v) mesh.vertices[v].normal = {};
            for (size_t i = firstIndex; i + 2 < mesh.indices.size(); i += 3) {
                Vertex& a = mesh.vertices[mesh.indices[i]];
                Vertex& b = mesh.vertices[mesh.indices[i + 1]];
                Vertex& c = mesh.vertices[mesh.indices[i + 2]];
                const Vec3 n = cross(b.position - a.position, c.position - a.position);
                a.normal += n;
                b.normal += n;
                c.normal += n;
            }
            for (size_t v = base; v < mesh.vertices.size(); ++v) mesh.vertices[v].normal = normalize(mesh.vertices[v].normal);
        }
        if (target != &out.mesh) return;
        for (size_t e = 0; e < vrm.expressions.size(); ++e) { // the first shape keys: all that one moves, added up
            std::vector<ShapeKey::Move> sum(positions->count);
            bool any = false;
            for (const VrmSource::Bind& b : vrm.expressions[e].binds) {
                const bool here = b.node >= 0 ? static_cast<cgltf_size>(b.node) < data->nodes_count && &data->nodes[b.node] == &from
                                              : static_cast<cgltf_size>(b.mesh) < data->meshes_count && &data->meshes[b.mesh] == from.mesh;
                if (here && b.target < prim.targets_count && b.weight > 0.0f) addMoves(prim.targets[b.target], m, b.weight, sum), any = true;
            }
            if (any) keepMoves(sum, base, out.shapeKeys[e]);
        }
        for (cgltf_size t = 0; t < prim.targets_count; ++t) shapeKey(prim.targets[t], *from.mesh, t, m, base, positions->count);
    }

    // How far a morph target moves each vertex: the node's matrix without its place, z flipped like the vertices
    static void addMoves(const cgltf_morph_target& from, const f32 m[16], f32 weight, std::vector<ShapeKey::Move>& sum) {
        for (cgltf_size a = 0; a < from.attributes_count; ++a) {
            const cgltf_attribute& attribute = from.attributes[a];
            if ((attribute.type != cgltf_attribute_type_position && attribute.type != cgltf_attribute_type_normal) || attribute.data->count != sum.size()) continue;
            std::vector<f32> v(sum.size() * 3);
            if (cgltf_accessor_unpack_floats(attribute.data, v.data(), v.size()) != v.size()) continue;
            for (size_t i = 0; i < sum.size(); ++i) {
                const f32* p = &v[i * 3];
                (attribute.type == cgltf_attribute_type_position ? sum[i].position : sum[i].normal) +=
                    Vec3{m[0] * p[0] + m[4] * p[1] + m[8] * p[2], m[1] * p[0] + m[5] * p[1] + m[9] * p[2], -(m[2] * p[0] + m[6] * p[1] + m[10] * p[2])} * weight;
            }
        }
    }
    static void keepMoves(const std::vector<ShapeKey::Move>& sum, u32 base, ShapeKey& key) {
        for (size_t i = 0; i < sum.size(); ++i)
            if (dot(sum[i].position, sum[i].position) > 1e-12f) key.moves.push_back({base + static_cast<u32>(i), sum[i].position, sum[i].normal});
    }

    void shapeKey(const cgltf_morph_target& from, const cgltf_mesh& owner, cgltf_size index, const f32 m[16], u32 base, cgltf_size count) {
        const std::string name = index < owner.target_names_count && owner.target_names[index] ? owner.target_names[index] : "target" + std::to_string(index);
        auto key = std::find_if(out.shapeKeys.begin(), out.shapeKeys.end(), [&](const ShapeKey& k) { return k.name == name; });
        if (key == out.shapeKeys.end()) {
            key = out.shapeKeys.insert(key, ShapeKey{});
            key->name = name;
            if (index < owner.weights_count) key->rest = owner.weights[index];
        }
        if (static_cast<size_t>(key - out.shapeKeys.begin()) < vrm.expressions.size()) return; // the expression of that name has it
        std::vector<ShapeKey::Move> sum(count);
        addMoves(from, m, 1.0f, sum);
        keepMoves(sum, base, *key);
    }

    // Blender's object property mealkit_piece, any number but 0 (engine asset/ModelImport.cpp isPiece)
    static bool isPiece(const cgltf_node* n) {
        const char* at = n->extras.data ? std::strstr(n->extras.data, "\"mealkit_piece\"") : nullptr;
        if (!at) return false;
        at += std::strlen("\"mealkit_piece\"");
        while (*at == ' ' || *at == ':' || *at == '\t' || *at == '\n' || *at == '\r') ++at;
        return std::strncmp(at, "true", 4) == 0 || std::strtof(at, nullptr) != 0.0f;
    }

    void piece(const cgltf_node* n) {
        const size_t first = out.pieces.vertices.size();
        target = &out.pieces;
        node(n);
        target = &out.mesh;
        if (out.pieces.vertices.size() == first) return;
        Vec3 lo = out.pieces.vertices[first].position, hi = lo;
        for (size_t v = first; v < out.pieces.vertices.size(); ++v) {
            const Vec3 p = out.pieces.vertices[v].position;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        out.pieceCenters.resize(out.pieces.vertices.size(), (lo + hi) * 0.5f);
        ++out.pieceCount;
    }

    void node(const cgltf_node* n) {
        if (target == &out.mesh && isPiece(n)) {
            piece(n);
            return;
        }
        if (n->mesh) {
            f32 world[16];
            cgltf_node_transform_world(n, world);
            bind = skin ? skin->of(*n) : nullptr;
            if (bind) std::memcpy(world, &bind->mesh.m[0][0], sizeof(world));
            else if (n->skin) { // skinned mesh vertices are in bind space: the node transform isn't used
                std::memset(world, 0, sizeof(world));
                world[0] = world[5] = world[10] = world[15] = 1.0f;
            }
            rigidJoint = skin ? skin->jointOf(n) : 0;
            for (cgltf_size i = 0; i < n->mesh->primitives_count; ++i) primitive(n->mesh->primitives[i], *n, world);
        }
        for (cgltf_size i = 0; i < n->children_count; ++i) node(n->children[i]);
    }

    u32 texture(const cgltf_texture_view& view, u8 usage) { // 0 color (sRGB), 1 linear, 2 normal
        const bool srgb = usage == 0;
        const cgltf_image* image = view.texture ? view.texture->image : nullptr;
        if (!image) return kNoTexture;
        for (size_t i = 0; i < imageKeys.size(); ++i)
            if (imageKeys[i].first == image && imageKeys[i].second == usage) return static_cast<u32>(i);
        const std::string name = image->name ? image->name : image->uri ? image->uri : "?";
        std::string storage;
        const u8* bytes = nullptr;
        size_t size = 0;
        const bool embedded = image->uri && std::strncmp(image->uri, "data:", 5) == 0;
        if (embedded) { // "data:image/png;base64,...": shown here, but the game reads only image files and .glb
            const char* comma = std::strchr(image->uri, ',');
            if (comma && comma - image->uri >= 7 && std::strncmp(comma - 7, ";base64", 7) == 0) {
                const char* text = comma + 1;
                size_t length = std::strlen(text);
                while (length && text[length - 1] == '=') --length;
                const size_t decoded = length * 3 / 4;
                cgltf_options options{};
                void* buffer = nullptr;
                if (decoded && cgltf_load_buffer_base64(&options, decoded, text, &buffer) == cgltf_result_success) {
                    storage.assign(static_cast<const char*>(buffer), decoded);
                    std::free(buffer);
                    bytes = reinterpret_cast<const u8*>(storage.data());
                    size = storage.size();
                }
            }
        } else if (image->buffer_view && image->buffer_view->buffer->data) {
            bytes = static_cast<const u8*>(image->buffer_view->buffer->data) + image->buffer_view->offset;
            size = image->buffer_view->size;
        } else if (image->uri) {
            std::string uri = image->uri;
            cgltf_decode_uri(uri.data());
            uri.resize(std::strlen(uri.c_str()));
            if (readFile(pathOf(path).parent_path() / pathOf(uri), storage)) {
                bytes = reinterpret_cast<const u8*>(storage.data());
                size = storage.size();
            }
        }
        TextureImage t;
        t.srgb = srgb;
        t.usage = usage;
        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = bytes ? stbi_load_from_memory(bytes, static_cast<int>(size), &w, &h, &comp, 4) : nullptr;
        if (!pixels) {
            out.warnings.push_back(trf("texture %s: %s", embedded ? "(data URI)" : name.c_str(), bytes ? stbi_failure_reason() : tr("image data not found")));
            return kNoTexture;
        }
        if (embedded)
            out.warnings.push_back(trf("texture %s is inside the .gltf as a data URI: the game does not read it (export a .glb, or the images as files)", image->name ? image->name : "(data URI)"));
        t.width = static_cast<u32>(w);
        t.height = static_cast<u32>(h);
        t.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
        stbi_image_free(pixels);
        t.encoded.assign(reinterpret_cast<const char*>(bytes), size);
        t.maxSize = textureSize;
        if (image->uri && std::strncmp(image->uri, "data:", 5) != 0) { // a file of its own can have its own settings
            std::string uri = image->uri;
            cgltf_decode_uri(uri.data());
            uri.resize(std::strlen(uri.c_str()));
            t.maxSize = smallerLimit(textureSize, readImport(utf8Of(pathOf(path).parent_path() / pathOf(uri))).textureSize);
        }
        imageKeys.emplace_back(image, usage);
        out.images.push_back(std::move(t));
        return static_cast<u32>(out.images.size() - 1);
    }

    void warnUnsupported(const cgltf_material& m) {
        const std::string name = m.name ? m.name : "?";
        const auto warn = [&](const char* what) { out.warnings.push_back(trf("material %s: %s is not supported (ignored)", name.c_str(), tr(what))); };
        if (m.has_pbr_specular_glossiness) warn(trn("specular-glossiness"));
        if (m.has_transmission || m.has_diffuse_transmission || m.has_volume) warn(trn("transmission"));
        if (m.has_sheen) warn(trn("sheen"));
        for (const std::string& what : vrm.materials[static_cast<size_t>(&m - data->materials)].ignored) out.warnings.push_back(trf("material %s: %s", name.c_str(), what.c_str()));
    }

    // Like texture(), but a vertex has one place on its pictures: the base color's
    u32 placed(const cgltf_material& m, const cgltf_texture_view& view, u8 usage, const char* what) {
        if (!view.texture || TexturePlace(&view).same(TexturePlace(leadingTexture(&m)))) return texture(view, usage);
        out.warnings.push_back(trf("material %s: the %s texture has a place or texture coordinates of its own, other than the material's first one (left out)", m.name ? m.name : "?", tr(what)));
        return kNoTexture;
    }
};

// Front faces: cross(b - a, c - a) along the outward normal (D3D clockwise in this left-handed space, like the engine's meshes)
void fixWinding(MeshData& mesh) {
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[i]];
        const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        if (dot(cross(b.position - a.position, c.position - a.position), a.normal + b.normal + c.normal) < 0.0f)
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
    }
}

// Every length of the model times s (a uniform scale about its origin), like the engine's import
void scaleLengths(ModelData& model, f32 s) {
    for (MeshData* mesh : {&model.mesh, &model.pieces})
        for (Vertex& v : mesh->vertices) v.position = v.position * s;
    for (Vec3& c : model.pieceCenters) c = c * s;
    for (ShapeKey& k : model.shapeKeys)
        for (ShapeKey::Move& move : k.moves) move.position = move.position * s;
    for (Skeleton::Joint& j : model.skeleton.joints) {
        j.rest.translation = j.rest.translation * s;
        for (int i = 0; i < 3; ++i) j.inverseBind.m[3][i] *= s; // row vectors: the translation row
    }
    for (int i = 0; i < 3; ++i) model.skeleton.root.m[3][i] *= s;
    for (AnimationClip& c : model.clips)
        for (JointPose& pose : c.poses) pose.translation = pose.translation * s;
}

// Half a turn about y for a VRM 1.0, which looks the other way than every model here (the engine's ModelImport.cpp turnAround)
void turnAround(ModelData& model) {
    const auto turn = [](Vec3& v) { v = {-v.x, v.y, -v.z}; };
    const auto turnMatrix = [](Mat4& m) {
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k)
                if ((i + k) % 2) m.m[i][k] = -m.m[i][k];
    };
    const auto turnPose = [&](JointPose& p) {
        turn(p.translation);
        p.rotation = {-p.rotation.x, p.rotation.y, -p.rotation.z, p.rotation.w};
    };
    for (MeshData* mesh : {&model.mesh, &model.pieces})
        for (Vertex& v : mesh->vertices) turn(v.position), turn(v.normal);
    for (Vec3& c : model.pieceCenters) turn(c);
    for (ShapeKey& k : model.shapeKeys)
        for (ShapeKey::Move& move : k.moves) turn(move.position), turn(move.normal);
    for (Skeleton::Joint& j : model.skeleton.joints) turnPose(j.rest), turnMatrix(j.inverseBind), turn(j.tip);
    turnMatrix(model.skeleton.root);
    for (JointConstraint& c : model.skeleton.constraints) turn(c.axis);
    for (AnimationClip& c : model.clips)
        for (JointPose& pose : c.poses) turnPose(pose);
}

} // namespace

u32 packHalf2(f32 u, f32 v) { return static_cast<u32>(toHalf(u)) | (static_cast<u32>(toHalf(v)) << 16); }

void computeBounds(ModelData& model) {
    model.boundsMin = {1e30f, 1e30f, 1e30f};
    model.boundsMax = {-1e30f, -1e30f, -1e30f};
    for (const Vertex& v : model.mesh.vertices) {
        const Vec3 p = v.position;
        model.boundsMin = {std::min(model.boundsMin.x, p.x), std::min(model.boundsMin.y, p.y), std::min(model.boundsMin.z, p.z)};
        model.boundsMax = {std::max(model.boundsMax.x, p.x), std::max(model.boundsMax.y, p.y), std::max(model.boundsMax.z, p.z)};
    }
    if (model.mesh.vertices.empty()) model.boundsMin = model.boundsMax = {};
}

namespace {
std::string readError(cgltf_result r) {
    return r == cgltf_result_file_not_found ? tr("the file is not there") : trf("invalid or unreadable glTF (cgltf error %d)", static_cast<int>(r));
}
} // namespace

bool loadGltfMaterials(const std::string& path, std::vector<GltfMaterial>& out, std::string& error) {
    out.clear();
    cgltf_options options{};
    options.file.read = cgltfRead;
    options.file.release = cgltfRelease;
    cgltf_data* data = nullptr;
    const cgltf_result r = cgltf_parse_file(&options, path.c_str(), &data);
    if (r != cgltf_result_success) {
        error = readError(r);
        return false;
    }
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const cgltf_material& m = data->materials[i];
        GltfMaterial& g = out.emplace_back();
        g.name = m.name ? m.name : "";
        if (m.has_pbr_metallic_roughness) {
            std::memcpy(g.baseColor, m.pbr_metallic_roughness.base_color_factor, sizeof(g.baseColor));
            g.textured = m.pbr_metallic_roughness.base_color_texture.texture != nullptr;
        }
    }
    cgltf_free(data);
    return true;
}

namespace {
// The description in a .gltf or .glb. The pictures and meshes after it stay unread. cgltf_free it, nullptr: not a model file
cgltf_data* describe(const std::string& path, const char* onlyWith = nullptr) { // onlyWith: a word that has to be in it
    std::ifstream in(pathOf(path), std::ios::binary);
    u32 head[5] = {}; // a .glb: magic, version, length, then the length and the kind of its first part, the JSON
    std::string json;
    if (!in.read(reinterpret_cast<char*>(head), sizeof(head))) return nullptr;
    if (head[0] == 0x46546C67u) {
        if (head[3] > head[2]) return nullptr;
        json.resize(head[3]);
        if (!in.read(json.data(), static_cast<std::streamsize>(json.size()))) return nullptr;
    } else if (!readFile(pathOf(path), json)) {
        return nullptr;
    }
    if (onlyWith && json.find(onlyWith) == std::string::npos) return nullptr;
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    cgltf_data* data = nullptr;
    return cgltf_parse(&options, json.data(), json.size(), &data) == cgltf_result_success ? data : nullptr;
}
} // namespace

u32 countAnimations(const std::string& path) {
    cgltf_data* data = describe(path, "\"animations\"");
    if (!data) return 0;
    const u32 count = static_cast<u32>(data->animations_count);
    cgltf_free(data);
    return count;
}

std::vector<std::string> animationNames(const std::string& path) {
    std::vector<std::string> out;
    cgltf_data* data = describe(path, "\"animations\"");
    if (!data) return out;
    for (cgltf_size i = 0; i < data->animations_count; ++i) out.emplace_back(data->animations[i].name ? data->animations[i].name : "");
    cgltf_free(data);
    return out;
}

VrmAbout vrmAbout(const std::string& path) {
    VrmAbout out;
    if (cgltf_data* data = describe(path, "\"VRM")) {
        out = readVrmAbout(*data); // the text it was read from is gone, but cgltf keeps its own copies of names and extensions
        cgltf_free(data);
    }
    return out;
}

bool loadAnimations(const std::string& path, AnimationFile& out, std::string& error) {
    out = {};
    cgltf_options options{};
    options.file.read = cgltfRead;
    options.file.release = cgltfRelease;
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse_file(&options, path.c_str(), &data);
    if (r == cgltf_result_success) r = cgltf_load_buffers(&options, data, path.c_str());
    if (r == cgltf_result_success) r = cgltf_validate(data);
    if (r != cgltf_result_success) {
        error = readError(r);
        if (data) cgltf_free(data);
        return false;
    }
    VrmSource vrm;
    readVrm(*data, vrm);
    const bool found = importClips(*data, readImport(path), out); // as written, so a scale of the file's own (a character) has nothing to undo
    out.turned = vrm.version == 2;
    cgltf_free(data);
    if (!found) error = tr("no animations");
    return found;
}

bool loadGltf(const std::string& path, ModelData& out, std::string& error) {
    out = {};
    cgltf_options options{};
    options.file.read = cgltfRead;
    options.file.release = cgltfRelease;
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse_file(&options, path.c_str(), &data);
    if (r == cgltf_result_success) r = cgltf_load_buffers(&options, data, path.c_str());
    if (r == cgltf_result_success) r = cgltf_validate(data);
    if (r != cgltf_result_success) {
        error = readError(r);
        if (data) cgltf_free(data);
        return false;
    }
    const ImportSettings settings = readImport(path);
    out.lods = settings.lods;
    Loader loader{out, path, {}, {}};
    loader.textureSize = settings.textureSize;
    loader.target = &out.mesh;
    loader.data = data;
    readVrm(*data, loader.vrm);
    out.warnings.insert(out.warnings.end(), loader.vrm.problems.begin(), loader.vrm.problems.end());
    for (const VrmSource::Expression& e : loader.vrm.expressions) out.shapeKeys.push_back({e.name, 0.0f, {}});
    SkinState skinState;
    if (data->skins_count) {
        std::string why;
        if (readSkins(*data, loader.vrm.constraints, skinState, out.skeleton, why, out.warnings)) {
            findTips(*data, skinState.nodes, out.skeleton);
            findHuman(loader.vrm.bones, *data, settings, skinState.nodes, out.skeleton, out.warnings);
            addConstraints(*data, skinState, loader.vrm.constraints, out.skeleton);
            if (const u32 left = linkConstraints(out.skeleton)) out.warnings.push_back(trf("%u joint constraint(s) can't work (left out)", left));
            for (size_t a = 0; a < data->animations_count; ++a) out.clips.push_back(bakeClip(data->animations[a], skinState, out.skeleton, a));
            loader.skin = &skinState;
        } else if (!why.empty()) {
            out.warnings.push_back(trf("skin not animated: %s", why.c_str()));
        }
    }
    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
    if (scene) {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i) loader.node(scene->nodes[i]);
    } else {
        for (cgltf_size i = 0; i < data->nodes_count; ++i)
            if (!data->nodes[i].parent) loader.node(&data->nodes[i]);
    }
    if (out.mesh.indices.empty()) out.mesh = out.pieces; // it stands as all its pieces together
    // Materials no mesh uses go along too, after the used ones: another model can take them (the object's `material` field)
    for (cgltf_size i = 0; i < data->materials_count; ++i)
        if (std::find(loader.materials.begin(), loader.materials.end(), &data->materials[i]) == loader.materials.end())
            loader.materials.push_back(&data->materials[i]);
    for (const cgltf_material* m : loader.materials) {
        out.gltfNames.push_back(m && m->name ? m->name : "");
        MaterialData md;
        Mtoon toon;
        std::string name = "(default)";
        if (m) {
            loader.warnUnsupported(*m);
            name = m->name && *m->name ? m->name : "material " + std::to_string(out.materials.size());
            const cgltf_pbr_metallic_roughness& pbr = m->pbr_metallic_roughness;
            if (m->has_pbr_metallic_roughness) {
                std::memcpy(md.baseColor, pbr.base_color_factor, sizeof(md.baseColor));
                md.metallic = pbr.metallic_factor;
                md.roughness = pbr.roughness_factor;
                md.baseColorTexture = loader.placed(*m, pbr.base_color_texture, 0, trn("base color"));
                md.metallicRoughnessTexture = loader.placed(*m, pbr.metallic_roughness_texture, 1, trn("metallic-roughness"));
            }
            std::memcpy(md.emissive, m->emissive_factor, sizeof(md.emissive));
            if (m->has_emissive_strength)
                for (f32& e : md.emissive) e *= m->emissive_strength.emissive_strength;
            md.emissiveTexture = loader.placed(*m, m->emissive_texture, 0, trn("emissive"));
            md.normalTexture = loader.placed(*m, m->normal_texture, 2, trn("normal"));
            md.normalScale = m->normal_texture.scale;
            md.occlusionTexture = loader.placed(*m, m->occlusion_texture, 1, trn("occlusion")); // linear data, like metallicRoughness
            if (m->occlusion_texture.texture) md.occlusionStrength = m->occlusion_texture.scale;
            if (m->has_clearcoat) {
                md.clearcoat = m->clearcoat.clearcoat_factor;
                md.clearcoatRoughness = m->clearcoat.clearcoat_roughness_factor;
            }
            if (m->alpha_mode == cgltf_alpha_mode_mask) md.alphaCutoff = std::max(m->alpha_cutoff, 1e-3f);
            if (m->alpha_mode == cgltf_alpha_mode_blend) md.features |= kMaterialBlend;
            if (m->double_sided) md.features |= kMaterialDoubleSided;
            if (m->unlit) md.features |= kMaterialUnlit;
            if (const VrmSource::Material& v = loader.vrm.materials[static_cast<size_t>(m - data->materials)]; v.mtoon.used) {
                toon = v.mtoon;
                const auto picture = [&](i32 index, u8 usage) {
                    cgltf_texture_view view{};
                    if (index >= 0) view.texture = &data->textures[index];
                    return loader.texture(view, usage);
                };
                applyMtoon(toon, md);
                md.shadeMultiplyTexture = toon.shadeTexture = picture(v.shade, 0);
                md.shadingShiftTexture = picture(v.shift, 1);
                md.shadingShiftTextureScale = v.shiftScale;
                md.matcapTexture = picture(v.matcap, 0);
                md.rimMultiplyTexture = picture(v.rim, 0);
                if (md.features & kMaterialOutline) md.outlineWidthMultiplyTexture = picture(v.outlineWidth, 1);
            }
            std::vector<std::string> problems;
            applyMaterialExtras(m->extras.data, md, problems);
            for (const std::string& p : problems) out.warnings.push_back(trf("material %s: %s", name.c_str(), p.c_str()));
        }
        out.materials.push_back(md);
        out.mtoon.push_back(toon);
        out.materialNames.push_back(name);
    }
    cgltf_free(data);
    if (out.mesh.indices.empty()) {
        AnimationFile clips;
        error = loadAnimations(path, clips, error) ? tr("only animations, no mesh: add it to a model under Animation files in the Inspector") : tr("no triangle meshes");
        return false;
    }
    for (size_t e = loader.vrm.expressions.size(); e-- > 0;)
        if (out.shapeKeys[e].moves.empty()) out.shapeKeys.erase(out.shapeKeys.begin() + static_cast<std::ptrdiff_t>(e));
    out.turned = loader.vrm.version == 2;
    if (out.turned) turnAround(out);
    if (settings.scale != 1.0f) scaleLengths(out, settings.scale);
    computeBounds(out);
    return true;
}

MeshData makeSphere(f32 radius, u32 segments, u32 rings, u16 material) {
    MeshData mesh;
    constexpr f32 kPi = 3.14159265358979f;
    for (u32 r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * kPi;
        for (u32 s = 0; s <= segments; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(segments);
            const f32 theta = u * 2.0f * kPi;
            const Vec3 n{std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
            Vertex vert;
            vert.position = n * radius;
            vert.normal = n;
            vert.uv = packHalf2(u, v);
            vert.material = material;
            mesh.vertices.push_back(vert);
        }
    }
    for (u32 r = 0; r < rings; ++r)
        for (u32 s = 0; s < segments; ++s) {
            const u32 a = r * (segments + 1) + s, b = a + segments + 1;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    fixWinding(mesh);
    return mesh;
}

MeshData makeBox(Vec3 h, u16 material) {
    MeshData mesh;
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vec3& n : normals) {
        // Two axes on the face, chosen so (u x v) points along n
        const Vec3 up = std::abs(n.y) > 0.5f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        const Vec3 u = cross(up, n), v = cross(n, u);
        const u32 base = static_cast<u32>(mesh.vertices.size());
        const f32 corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (const auto& c : corners) {
            const Vec3 p = n + u * c[0] + v * c[1];
            Vertex vert;
            vert.position = {p.x * h.x, p.y * h.y, p.z * h.z};
            vert.normal = n;
            vert.uv = packHalf2(c[0] * 0.5f + 0.5f, 0.5f - c[1] * 0.5f);
            vert.material = material;
            mesh.vertices.push_back(vert);
        }
        mesh.indices.insert(mesh.indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
    }
    fixWinding(mesh);
    return mesh;
}

MeshData makePlane(f32 half, u16 material) {
    MeshData mesh;
    const f32 corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (const auto& c : corners) {
        Vertex v;
        v.position = {c[0] * half, 0.0f, c[1] * half};
        v.normal = {0, 1, 0};
        v.uv = packHalf2(c[0] * 0.5f + 0.5f, c[1] * 0.5f + 0.5f);
        v.material = material;
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 2, 1, 0, 3, 2};
    fixWinding(mesh);
    return mesh;
}

std::vector<u8> buildMips(const TextureImage& image, u32& mipLevels) {
    std::vector<u8> out(image.rgba);
    u32 w = image.width, h = image.height;
    mipLevels = 1;
    std::vector<f32> toLinear(256);
    for (int i = 0; i < 256; ++i) toLinear[i] = image.srgb ? std::pow(i / 255.0f, 2.2f) : i / 255.0f;
    size_t prev = 0;
    while (w > 1 || h > 1) {
        const u32 nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        const size_t start = out.size();
        out.resize(start + static_cast<size_t>(nw) * nh * 4);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x)
                for (u32 c = 0; c < 4; ++c) {
                    f32 sum = 0.0f;
                    for (u32 dy = 0; dy < 2; ++dy)
                        for (u32 dx = 0; dx < 2; ++dx) {
                            const u32 sx = std::min(x * 2 + dx, w - 1), sy = std::min(y * 2 + dy, h - 1);
                            const u8 value = out[prev + (static_cast<size_t>(sy) * w + sx) * 4 + c];
                            sum += c == 3 ? value / 255.0f : toLinear[value];
                        }
                    f32 avg = sum * 0.25f;
                    if (c != 3 && image.srgb) avg = std::pow(avg, 1.0f / 2.2f);
                    out[start + (static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<u8>(std::lround(std::clamp(avg, 0.0f, 1.0f) * 255.0f));
                }
        prev = start;
        w = nw;
        h = nh;
        ++mipLevels;
    }
    return out;
}

} // namespace mkrender::tool
