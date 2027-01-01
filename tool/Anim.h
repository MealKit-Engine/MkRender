#pragma once

#include "mkrender/Math.h"
#include "mkrender/Mesh.h"

#include <string>
#include <vector>

// Skeletal animation of glTF models in the MkRender scene editor: the engine's asset/Animation.h view path (clips baked at 30 Hz,
// samplePose by seconds, the same palette), so an object's "anim" field plays like in the editor. Joint values stay in glTF space; z is flipped in the palette.
namespace mkrender::tool {

inline constexpr u32 kClipFrameRate = 30; // frames of baked clips (Hz)
inline constexpr u32 kMaxJoints = kMaxSkinJoints; // all skins of a model together (the engine's; models over it are drawn in the bind pose)

struct JointPose {
    Vec3 translation;
    Quat rotation;
    Vec3 scale{1, 1, 1};
};

struct Skeleton {
    struct Joint {
        std::string name;
        i32 parent = -1;     // index within joints (parents come first), -1 = root
        JointPose rest;      // rest pose (joints without animation use this)
        Mat4 inverseBind;    // glTF inverse bind matrix (converted to the row vector convention)
    };
    std::vector<Joint> joints;
    Mat4 root = Mat4::identity(); // node transform above the root joint (glTF space, row vectors)
    bool valid() const { return !joints.empty(); }
};

struct AnimationClip {
    std::string name;
    u32 frames = 0;               // at least 1 (last frame = length)
    f32 duration = 0.0f;          // seconds = (frames - 1) / kClipFrameRate
    std::vector<JointPose> poses; // frames × joint count
    std::vector<u8> keyed;        // per joint: 1 if the file moves it in this clip
    const JointPose* frame(u32 f, u32 jointCount) const { return &poses[static_cast<size_t>(f) * jointCount]; }
};


// Pose of the clip at a time (seconds). With loop, wraps by length; otherwise stops at the end. out has one entry per joint
void samplePose(const Skeleton& skeleton, const AnimationClip& clip, f32 seconds, bool loop, std::vector<JointPose>& out);
// Rest pose
void restPose(const Skeleton& skeleton, std::vector<JointPose>& out);
// Between two poses, per joint (weight 0 = a, 1 = b; the engine's blendPoses). out may be a or b
void blendPoses(const std::vector<JointPose>& a, const std::vector<JointPose>& b, f32 weight, std::vector<JointPose>& out);
// Joint world matrices (glTF space, row vectors, including the root node transform)
void jointMatrices(const Skeleton& skeleton, const std::vector<JointPose>& pose, std::vector<Mat4>& out);
// View palette: joint world × inverse bind, in MealKit coordinates (z flipped). Passed directly to the renderer's drawSkinned
void skinPalette(const Skeleton& skeleton, const std::vector<JointPose>& pose, std::vector<BoneMatrix>& out);

// Where a model held at a joint stands (the Animation window's preview; the engine has no attach points, so nothing is stored): the joint
// of an object at objectPosition / objectRotation / objectScale, in MealKit coordinates. jointWorld: one of jointMatrices'. The joint's
// own scale is left out (an armature exported at 0.01 does not shrink what it holds), as the engine's jointPosition assumes 1
struct JointPlace {
    Vec3 position;
    Quat rotation;
};
JointPlace jointPlace(const Mat4& jointWorld, Vec3 objectPosition, Quat objectRotation, Vec3 objectScale);
// The joint of that name: `hint` when it has it (names can repeat), else the first; -1 if none
i32 jointNamed(const Skeleton& skeleton, const std::string& name, i32 hint);

Mat4 composeTrs(const JointPose& pose); // row vector convention (v * M = scale → rotate → translate)
// Clips of an animation file for a model whose joints have the same names (the engine's asset/Animation.h; here the poses are copied)
struct AnimationFile {
    Skeleton skeleton;
    std::vector<AnimationClip> clips;
    f32 scale = 1.0f; // its own import scale, already in the lengths above
    bool turned = false; // a VRM 1.0 avatar: its clips look the other way, as written in the file
};
// turned: the model is a VRM 1.0, which loading turned half around (ModelData::turned)
u32 shareClips(const AnimationFile& file, const Skeleton& skeleton, f32 scale, std::vector<AnimationClip>& clips, std::vector<std::string>& problems,
               bool turned = false);

const AnimationClip* findClip(const std::vector<AnimationClip>& clips, const std::string& name); // nullptr if not found

} // namespace mkrender::tool
