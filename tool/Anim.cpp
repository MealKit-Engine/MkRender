#include "Anim.h"

#include "Retarget.h"
#include "Strings.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace mkrender::tool {
namespace {

Quat nlerp(Quat a, Quat b, f32 t) { // shortest way, normalized (the engine's core/Math.h nlerp)
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const f32 s = d < 0.0f ? -1.0f : 1.0f;
    Quat q{a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t};
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len > 0.0f) q = {q.x / len, q.y / len, q.z / len, q.w / len};
    return q;
}

JointPose lerpPose(const JointPose& a, const JointPose& b, f32 t) {
    return {lerp(a.translation, b.translation, t), nlerp(a.rotation, b.rotation, t), lerp(a.scale, b.scale, t)};
}

void framesBetween(const Skeleton& skeleton, const AnimationClip& clip, u32 f0, u32 f1, f32 t, std::vector<JointPose>& out) {
    const u32 count = static_cast<u32>(skeleton.joints.size());
    out.resize(count);
    if (clip.frames == 0 || clip.poses.size() < static_cast<size_t>(clip.frames) * count) {
        restPose(skeleton, out);
        return;
    }
    const JointPose* a = clip.frame(f0, count);
    const JointPose* b = clip.frame(f1, count);
    for (u32 j = 0; j < count; ++j) out[j] = t == 0.0f ? a[j] : lerpPose(a[j], b[j], t);
}

// The rotation whose turned x, y, z axes are these (orthonormal, right handed)
Quat quatOfAxes(Vec3 x, Vec3 y, Vec3 z) {
    const f32 trace = x.x + y.y + z.z;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        return {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
    }
    if (x.x > y.y && x.x > z.z) {
        const f32 s = std::sqrt(1.0f + x.x - y.y - z.z) * 2.0f;
        return {0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    }
    if (y.y > z.z) {
        const f32 s = std::sqrt(1.0f + y.y - x.x - z.z) * 2.0f;
        return {(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    }
    const f32 s = std::sqrt(1.0f + z.z - x.x - y.y) * 2.0f;
    return {(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
}

Quat normalize(Quat q) {
    const f32 l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 0.0f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}
Quat operator*(Quat a, Quat b) { // b first, then a
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// Shortest rotation from unit vector a to unit vector b
Quat arc(Vec3 a, Vec3 b) {
    const f32 d = dot(a, b);
    if (d < -0.99999f) {
        const Vec3 axis = normalize(std::fabs(a.x) < 0.9f ? cross(Vec3{1, 0, 0}, a) : cross(Vec3{0, 1, 0}, a));
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const Vec3 c = cross(a, b);
    return normalize(Quat{c.x, c.y, c.z, 1.0f + d});
}

// A joint below Skeleton::root
JointPose placeOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, i32 joint) {
    JointPose p;
    for (i32 j = joint; j >= 0; j = skeleton.joints[static_cast<size_t>(j)].parent) {
        const JointPose& up = pose[static_cast<size_t>(j)];
        const Vec3 v{p.translation.x * up.scale.x, p.translation.y * up.scale.y, p.translation.z * up.scale.z};
        p.translation = rotate(up.rotation, v) + up.translation;
        p.rotation = up.rotation * p.rotation;
    }
    return p;
}

} // namespace

JointPlace jointPlace(const Mat4& jointWorld, Vec3 objectPosition, Quat objectRotation, Vec3 objectScale) {
    const auto& m = jointWorld.m;
    const Vec3 local{m[3][0] * objectScale.x, m[3][1] * objectScale.y, -m[3][2] * objectScale.z}; // glTF to MealKit: z flipped
    // The joint's axes (rows), flipped on both sides (S·M·S), made orthonormal again
    Vec3 x{m[0][0], m[0][1], -m[0][2]}, y{m[1][0], m[1][1], -m[1][2]};
    x = normalize(x);
    y = normalize(y - x * dot(x, y));
    const Quat joint = quatOfAxes(x, y, cross(x, y));
    const Quat a = objectRotation, b = joint; // a * b: b first
    return {objectPosition + rotate(objectRotation, local),
            {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z}};
}

i32 jointNamed(const Skeleton& skeleton, const std::string& name, i32 hint) {
    const i32 count = static_cast<i32>(skeleton.joints.size());
    if (hint >= 0 && hint < count && skeleton.joints[static_cast<size_t>(hint)].name == name) return hint;
    for (i32 j = 0; j < count; ++j)
        if (skeleton.joints[static_cast<size_t>(j)].name == name) return j;
    return name.empty() ? -1 : humanJointLike(skeleton, name);
}

Mat4 composeTrs(const JointPose& p) {
    const Quat q = p.rotation;
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 m; // rows = rotated axes × scale (row vector convention: v * M)
    m.m[0][0] = (1 - 2 * (yy + zz)) * p.scale.x;
    m.m[0][1] = (2 * (xy + wz)) * p.scale.x;
    m.m[0][2] = (2 * (xz - wy)) * p.scale.x;
    m.m[1][0] = (2 * (xy - wz)) * p.scale.y;
    m.m[1][1] = (1 - 2 * (xx + zz)) * p.scale.y;
    m.m[1][2] = (2 * (yz + wx)) * p.scale.y;
    m.m[2][0] = (2 * (xz + wy)) * p.scale.z;
    m.m[2][1] = (2 * (yz - wx)) * p.scale.z;
    m.m[2][2] = (1 - 2 * (xx + yy)) * p.scale.z;
    m.m[3][0] = p.translation.x;
    m.m[3][1] = p.translation.y;
    m.m[3][2] = p.translation.z;
    m.m[3][3] = 1.0f;
    return m;
}

void restPose(const Skeleton& skeleton, std::vector<JointPose>& out) {
    out.resize(skeleton.joints.size());
    for (size_t j = 0; j < out.size(); ++j) out[j] = skeleton.joints[j].rest;
}

void samplePose(const Skeleton& skeleton, const AnimationClip& clip, f32 seconds, bool loop, std::vector<JointPose>& out) {
    if (clip.frames <= 1 || !std::isfinite(seconds)) {
        framesBetween(skeleton, clip, 0, 0, 0.0f, out);
        return;
    }
    if (loop) seconds = std::fmod(std::fmod(seconds, clip.duration) + clip.duration, clip.duration);
    const f32 frame = std::clamp(seconds * static_cast<f32>(kClipFrameRate), 0.0f, static_cast<f32>(clip.frames - 1));
    const u32 f0 = static_cast<u32>(frame);
    const u32 f1 = std::min(f0 + 1, clip.frames - 1);
    framesBetween(skeleton, clip, f0, f1, frame - static_cast<f32>(f0), out);
}

void blendPoses(const std::vector<JointPose>& a, const std::vector<JointPose>& b, f32 weight, std::vector<JointPose>& out) {
    const size_t count = std::min(a.size(), b.size());
    out.resize(count);
    weight = std::clamp(weight, 0.0f, 1.0f);
    for (size_t j = 0; j < count; ++j) out[j] = lerpPose(a[j], b[j], weight);
}

void constrainPose(const Skeleton& skeleton, std::vector<JointPose>& pose) { // as the specification's "Implementation notes"
    if (pose.size() < skeleton.joints.size()) return;
    for (const JointConstraint& c : skeleton.constraints) {
        const Skeleton::Joint& joint = skeleton.joints[c.joint];
        const Quat rest = joint.rest.rotation;
        Quat to;
        if (c.kind == ConstraintKind::Aim) {
            const Quat above = placeOf(skeleton, pose, joint.parent).rotation, now = above * rest;
            const Vec3 d = placeOf(skeleton, pose, static_cast<i32>(c.source)).translation - placeOf(skeleton, pose, static_cast<i32>(c.joint)).translation;
            if (!(lengthSq(d) > 1e-12f)) continue;
            to = conjugate(above) * arc(rotate(now, c.axis), normalize(d)) * now;
        } else {
            const Quat from = skeleton.joints[c.source].rest.rotation, turn = conjugate(from) * pose[c.source].rotation; // in the source's own frame
            to = rest * turn;
            if (c.kind == ConstraintKind::Roll) {
                const Quat here = conjugate(rest) * from * turn * conjugate(from) * rest;
                to = rest * conjugate(arc(c.axis, normalize(rotate(here, c.axis)))) * here;
            }
        }
        pose[c.joint].rotation = c.weight >= 1.0f ? normalize(to) : nlerp(rest, to, c.weight);
    }
}

u32 linkConstraints(Skeleton& skeleton) {
    const size_t count = skeleton.joints.size();
    std::vector<JointConstraint> open, done;
    std::vector<u8> waits(count, 0); // has one that isn't in done yet
    for (JointConstraint c : skeleton.constraints) {
        if (c.joint >= count || c.source >= count || c.joint == c.source || waits[c.joint] || !(c.weight > 0.0f)) continue;
        if (c.kind != ConstraintKind::Rotation && !(std::fabs(lengthSq(c.axis) - 1.0f) < 1e-3f)) continue;
        c.weight = std::min(c.weight, 1.0f);
        waits[c.joint] = 1;
        open.push_back(c);
    }
    for (bool any = true; any && !open.empty();) {
        any = false;
        for (size_t i = 0; i < open.size();) {
            const JointConstraint c = open[i];
            bool ready = true, below = false;
            if (c.kind == ConstraintKind::Aim) { // where both are counts
                for (i32 j = static_cast<i32>(c.source); j >= 0; j = skeleton.joints[static_cast<size_t>(j)].parent) {
                    below = below || static_cast<u32>(j) == c.joint;
                    ready = ready && !waits[static_cast<size_t>(j)];
                }
                for (i32 j = skeleton.joints[c.joint].parent; j >= 0; j = skeleton.joints[static_cast<size_t>(j)].parent) ready = ready && !waits[static_cast<size_t>(j)];
            } else {
                ready = !waits[c.source];
            }
            if (!ready || below) {
                ++i;
                continue;
            }
            waits[c.joint] = 0;
            done.push_back(c);
            open.erase(open.begin() + static_cast<std::ptrdiff_t>(i));
            any = true;
        }
    }
    const u32 left = static_cast<u32>(skeleton.constraints.size() - done.size());
    skeleton.constraints = std::move(done);
    return left;
}

void jointMatrices(const Skeleton& skeleton, const std::vector<JointPose>& pose, std::vector<Mat4>& out) {
    const size_t count = skeleton.joints.size();
    thread_local std::vector<JointPose> turned;
    const bool follow = !skeleton.constraints.empty() && pose.size() >= count;
    if (follow) turned = pose, constrainPose(skeleton, turned);
    const std::vector<JointPose>& from = follow ? turned : pose;
    out.resize(count);
    for (size_t j = 0; j < count; ++j) {
        const Mat4 local = composeTrs(j < from.size() ? from[j] : skeleton.joints[j].rest);
        const i32 parent = skeleton.joints[j].parent;
        out[j] = local * (parent >= 0 ? out[static_cast<size_t>(parent)] : skeleton.root); // parents come first
    }
}

void skinPalette(const Skeleton& skeleton, const std::vector<JointPose>& pose, std::vector<BoneMatrix>& out) {
    std::vector<Mat4> world;
    jointMatrices(skeleton, pose, world);
    out.resize(world.size());
    for (size_t j = 0; j < world.size(); ++j) {
        const Mat4 skin = skeleton.joints[j].inverseBind * world[j]; // vertex: bind → joint → world (row vectors)
        // MealKit has z flipped: S·M·S (S = diag(1, 1, -1)). Shaders multiply with column vectors, so the three rows = columns of the row-vector matrix
        for (int r = 0; r < 3; ++r) {
            const f32 sr = r == 2 ? -1.0f : 1.0f;
            for (int c = 0; c < 4; ++c) {
                const f32 sc = c == 2 ? -1.0f : 1.0f;
                out[j].rows[r][c] = skin.m[c][r] * sr * sc; // c = 3 is translation (row 3)
            }
        }
    }
}

const AnimationClip* findClip(const std::vector<AnimationClip>& clips, const std::string& name) {
    for (const AnimationClip& c : clips)
        if (c.name == name) return &c;
    return nullptr;
}

u32 shareClips(const AnimationFile& file, const Skeleton& skeleton, f32 scale, std::vector<AnimationClip>& clips,
               std::vector<std::string>& problems, bool turned, u32* bones) {
    if (bones) *bones = 0;
    turned = turned || file.turned;
    const auto& theirs = file.skeleton.joints;
    const auto& ours = skeleton.joints;
    const f32 factor = scale == file.scale ? 1.0f : scale / file.scale;
    u32 added = 0;
    if (const std::vector<BonePair> pairs = pairBones(file.skeleton, skeleton); !pairs.empty() && !sameRig(file.skeleton, skeleton, pairs, factor)) {
        if (bones) *bones = static_cast<u32>(pairs.size());
        for (const AnimationClip& c : file.clips) {
            if (c.poses.empty()) continue;
            if (findClip(clips, c.name)) {
                problems.push_back(trf("clip '%s' is left out: the model has one of that name", c.name.c_str()));
                continue;
            }
            AnimationClip made, clip;
            std::vector<i16> moved;
            retargetClip(file.skeleton, c, skeleton, pairs, made, moved);
            if (std::find(made.keyed.begin(), made.keyed.end(), u8{1}) == made.keyed.end()) continue;
            clip.name = c.name;
            clip.frames = c.frames;
            clip.duration = c.duration;
            clip.keyed = std::move(made.keyed);
            clip.poses.resize(static_cast<size_t>(c.frames) * ours.size());
            for (size_t i = 0; i < clip.poses.size(); ++i) clip.poses[i] = ours[i % ours.size()].rest;
            for (size_t i = 0; i < made.poses.size(); ++i) clip.poses[i / moved.size() * ours.size() + static_cast<size_t>(moved[i % moved.size()])] = made.poses[i];
            clips.push_back(std::move(clip));
            ++added;
        }
        return added;
    }
    std::unordered_map<std::string, i32> byName; // the first of each name
    for (size_t j = 0; j < theirs.size(); ++j) byName.emplace(theirs[j].name, static_cast<i32>(j));
    std::vector<i16> joints(ours.size(), -1);
    size_t matched = 0, elsewhere = 0;
    for (size_t j = 0; j < ours.size(); ++j) {
        const auto found = byName.find(ours[j].name);
        if (found == byName.end() || found->second < 0) continue;
        joints[j] = static_cast<i16>(std::exchange(found->second, -1)); // once: a later joint of the same name isn't it
        ++matched;
        const i32 parent = ours[j].parent, from = theirs[static_cast<size_t>(joints[j])].parent;
        if (parent >= 0 && joints[static_cast<size_t>(parent)] >= 0 && from != joints[static_cast<size_t>(parent)]) ++elsewhere;
    }
    if (bones) *bones = static_cast<u32>(matched);
    if (matched == 0) {
        problems.push_back(tr("no joint has a name of this model's skeleton, and not both are known as humans (name the bones in the Animation window)"));
        return 0;
    }
    if (elsewhere) problems.push_back(trf("%d joint(s) hang from another parent than in this model: they may turn wrongly", static_cast<int>(elsewhere)));
    for (size_t j = 0; j < ours.size(); ++j) {
        if (ours[j].parent >= 0 || joints[j] < 0 || theirs[static_cast<size_t>(joints[j])].parent >= 0) continue;
        f32 most = 0.0f, apart = 0.0f;
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k) {
                const f32 a = skeleton.root.m[r][k], b = file.skeleton.root.m[r][k] * (turned && (r + k) % 2 ? -1.0f : 1.0f);
                most = std::max({most, std::fabs(a), std::fabs(b)});
                apart = std::max(apart, std::fabs(a - b));
            }
        if (apart > 0.01f * most) problems.push_back(tr("what its skeleton hangs from is turned or scaled another way than this model's (export both the same way)"));
        break;
    }
    size_t compared = 0, longer = 0;
    for (const AnimationClip& c : file.clips) {
        if (c.poses.empty()) continue;
        if (findClip(clips, c.name)) {
            problems.push_back(trf("clip '%s' is left out: the model has one of that name", c.name.c_str()));
            continue;
        }
        AnimationClip clip;
        clip.name = c.name;
        clip.frames = c.frames;
        clip.duration = c.duration;
        clip.keyed.assign(ours.size(), 0);
        clip.poses.resize(static_cast<size_t>(c.frames) * ours.size());
        for (size_t i = 0; i < clip.poses.size(); ++i) clip.poses[i] = ours[i % ours.size()].rest;
        bool moves = false;
        for (size_t j = 0; j < ours.size(); ++j) {
            const i32 from = joints[j];
            if (from < 0 || static_cast<size_t>(from) >= c.keyed.size() || !c.keyed[static_cast<size_t>(from)]) continue;
            for (u32 f = 0; f < c.frames; ++f) {
                JointPose& pose = clip.poses[static_cast<size_t>(f) * ours.size() + j];
                pose = c.poses[static_cast<size_t>(f) * theirs.size() + static_cast<size_t>(from)];
                pose.translation = pose.translation * factor;
                if (turned) pose = {{-pose.translation.x, pose.translation.y, -pose.translation.z}, {-pose.rotation.x, pose.rotation.y, -pose.rotation.z, pose.rotation.w}, pose.scale};
            }
            clip.keyed[j] = 1;
            moves = true;
            if (ours[j].parent < 0 || ours[static_cast<size_t>(ours[j].parent)].parent < 0) continue; // root and hips travel
            const f32 want = length(ours[j].rest.translation), has = length(c.poses[static_cast<size_t>(from)].translation * factor);
            ++compared;
            if (std::fabs(want - has) > 0.1f * std::max(want, has)) ++longer;
        }
        if (!moves) continue;
        clips.push_back(std::move(clip));
        ++added;
    }
    if (longer * 2 > compared) problems.push_back(tr("its bones have other lengths than this model's: the clips stretch the model to them"));
    return added;
}

} // namespace mkrender::tool
