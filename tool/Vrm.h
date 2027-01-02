#pragma once

#include "Anim.h"
#include "mkrender/Mesh.h"

#include <string>
#include <utility>
#include <vector>

struct cgltf_data;

// The VRM part of an avatar file (.vrm = .glb with more in it): what the view needs of it
namespace mkrender::tool {

// The values of an MToon material, as VRMC_materials_mtoon 1.0 means them (0.x ones are converted). Colors are linear. applyMtoon takes
// what is drawn from them; the engine has the same in asset::MtoonData
struct Mtoon {
    enum class Outline : u32 { None, World, Screen }; // outlineWidth: meters, or a part of the screen's height
    u32 used = 0; // 1: the material is MToon
    f32 shadeColor[3] = {0, 0, 0};
    u32 shadeTexture = kNoTexture; // multiplies shadeColor: index into ModelData::images
    f32 shadingShift = 0.0f, shadingToony = 0.9f, giEqualization = 0.9f;
    f32 receiveShadow = 1.0f; // 0.x only
    f32 rimColor[3] = {0, 0, 0};
    f32 rimPower = 5.0f, rimLift = 0.0f, rimLightingMix = 1.0f;
    f32 matcapColor[3] = {1, 1, 1};
    Outline outline = Outline::None;
    f32 outlineWidth = 0.0f;
    f32 outlineColor[3] = {0, 0, 0};
    f32 outlineLightingMix = 1.0f;
    u32 transparentWithZWrite = 0;
    i32 renderQueueOffset = 0;
    f32 uvScroll[2] = {0, 0}, uvRotation = 0.0f; // per second: texture sizes, radians
};

// Who made an avatar and what its file says others may do with it
struct VrmAbout {
    enum class Allowed : u32 { Yes, No, Unsaid };
    u32 version = 0; // as VrmSource
    std::string name, authors, license; // license: a link, or its short name
    bool credit = false;                // the author has to be named
    bool ownLicense = false;            // `license` is a page with terms of its own, which the file doesn't sum up
    Allowed violence = Allowed::Unsaid; // violent scenes with it (VRM 0.x; VRM 1.0 only speaks of excessive violence)
    Allowed others = Allowed::Unsaid;   // people who aren't the author
    Allowed commercial = Allowed::Unsaid, redistribution = Allowed::Unsaid, modification = Allowed::Unsaid;
    u32 springs = 0;                    // strands of hair and cloth that swing
};
VrmAbout readVrmAbout(const cgltf_data& data);

struct VrmSource {
    struct Bind { // a shape key an expression moves, by its mesh (0.x) or node (1.0)
        i32 mesh = -1, node = -1;
        u32 target = 0;
        f32 weight = 1.0f;
    };
    struct Expression {
        std::string name; // a preset of 1.0 ("happy", "aa") or the file's own
        std::vector<Bind> binds;
    };
    struct Material {
        Mtoon mtoon; // shadeTexture is not loaded yet: see shade
        i32 shade = -1, shift = -1, outlineWidth = -1, matcap = -1, rim = -1; // glTF textures
        f32 shiftScale = 1.0f;
        std::vector<std::string> ignored;
    };
    u32 version = 0; // 0: no VRM, 1: 0.x, 2: 1.0 (it looks the other way)
    std::vector<std::pair<std::string, u32>> bones; // human bone, node
    std::vector<Expression> expressions;
    std::vector<Material> materials; // per glTF material
    std::vector<JointConstraint> constraints; // joint, source: glTF nodes
    std::vector<std::string> problems;
    std::vector<std::string> painting; // expressions that also change materials: one line of problems for all of them
};

// Also puts into the glTF materials what 0.x keeps in its own list only: unlit shaders, the place of the textures. What MToon and unlit materials
// don't have is taken out of theirs (metallic and such)
void readVrm(cgltf_data& data, VrmSource& out);
// Only the human bones (bone, node), also of a VRM Animation (VRMC_vrm_animation)
std::vector<std::pair<std::string, u32>> humanBones(const cgltf_data& data);
// The values MkRender draws MToon with: kMaterialToon and the outline. Moving textures are not among them. Pictures are the caller's
void applyMtoon(const Mtoon& m, MaterialData& out);

} // namespace mkrender::tool
