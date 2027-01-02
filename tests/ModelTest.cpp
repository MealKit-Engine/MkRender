// Reading a model's shape keys and pieces (tool/Model.h) without a window.
//   mkrender_model_test   PASS or FAILED at the end
#include "AssetImport.h"
#include "ImportSettings.h"
#include "Model.h"
#include "Retarget.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <tuple>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

bool isNear(Vec3 a, Vec3 b) { return length(a - b) < 1e-4f; }

// Four vertices and two faces: mesh 0 has two shape keys, "open" sparse like Blender writes them; mesh 1 has one of the same name
std::string gltf(const std::string& nodes, const std::string& roots) {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":)" + roots + R"(}],"nodes":)" + nodes + R"(,
"buffers":[{"uri":"model.bin","byteLength":136}],
"bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":24},{"buffer":0,"byteOffset":72,"byteLength":48},
{"buffer":0,"byteOffset":120,"byteLength":2},{"buffer":0,"byteOffset":124,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5125,"count":6,"type":"SCALAR"},
{"bufferView":2,"componentType":5126,"count":4,"type":"VEC3"},
{"componentType":5126,"count":4,"type":"VEC3","sparse":{"count":1,"indices":{"bufferView":3,"componentType":5123},"values":{"bufferView":4}}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":3},{"POSITION":2}]}],"weights":[0,0.25],"extras":{"targetNames":["open","smile"]}},
{"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":2}]}],"extras":{"targetNames":["open"]}}]})";
}

// `count` joints in a chain, each 0.01 higher than the one before, in two skins: the first has the lower half, the second the upper half (top first),
// with its mesh bound `apart` to the right. One triangle per joint, at the joint. mesh false: only the joints and a clip "up" that lifts joint 1 by 1
std::string chain(const std::filesystem::path& folder, const char* name, int count, f32 apart, bool mesh) {
    std::string bin, views, accessors;
    int n = 0;
    const auto add = [&](const std::string& bytes, size_t items, const char* type, int component) {
        views += std::string(n ? "," : "") + R"({"buffer":0,"byteOffset":)" + std::to_string(bin.size()) + R"(,"byteLength":)" + std::to_string(bytes.size()) + "}";
        accessors += std::string(n ? "," : "") + R"({"bufferView":)" + std::to_string(n) + R"(,"componentType":)" + std::to_string(component) + R"(,"count":)" + std::to_string(items) +
                     R"(,"type":")" + type + (std::string(type) == "VEC3" ? R"(","min":[-99,-99,-99],"max":[99,99,99]})" : "\"}");
        bin += bytes;
        return std::to_string(n++);
    };
    const auto raw = [](std::string& to, auto v) { to.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
    std::string nodes, meshes, skins, roots = "0";
    for (int j = 0; j < count; ++j)
        nodes += std::string(j ? "," : "") + R"({"name":"j)" + std::to_string(j) + R"(","translation":[0,0.01,0])" + (j + 1 < count ? R"(,"children":[)" + std::to_string(j + 1) + "]}" : "}");
    for (int s = 0; mesh && s < 2; ++s) {
        const int half = count / 2;
        std::string positions, joints, weights, binds, list;
        for (int i = 0; i < half; ++i) {
            const int joint = s ? count - 1 - i : i;
            list += (i ? "," : "") + std::to_string(joint);
            const f32 x = s ? apart : 0.0f, y = 0.01f * static_cast<f32>(joint + 1);
            for (f32 v : {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, -x, -y, 0.f, 1.f}) raw(binds, v);
            for (Vec3 off : {Vec3{}, Vec3{0.1f, 0, 0}, Vec3{0, 0.1f, 0}}) {
                raw(positions, x + off.x), raw(positions, y + off.y), raw(positions, off.z);
                for (u16 v : {static_cast<u16>(i), u16{0}, u16{0}, u16{0}}) raw(joints, v);
                for (f32 v : {1.f, 0.f, 0.f, 0.f}) raw(weights, v);
            }
        }
        const size_t corners = static_cast<size_t>(half) * 3;
        meshes += std::string(s ? "," : "") + R"({"primitives":[{"attributes":{"POSITION":)" + add(positions, corners, "VEC3", 5126) + R"(,"JOINTS_0":)" + add(joints, corners, "VEC4", 5123) +
                  R"(,"WEIGHTS_0":)" + add(weights, corners, "VEC4", 5126) + "}}]}";
        skins += std::string(s ? "," : "") + R"({"joints":[)" + list + R"(],"inverseBindMatrices":)" + add(binds, static_cast<size_t>(half), "MAT4", 5126) + "}";
        nodes += R"(,{"mesh":)" + std::to_string(s) + R"(,"skin":)" + std::to_string(s) + R"(,"translation":[5,5,5]})";
        roots += "," + std::to_string(count + s);
    }
    std::string more;
    if (mesh) more = R"(,"meshes":[)" + meshes + R"(],"skins":[)" + skins + "]";
    else {
        std::string times, moves;
        for (f32 v : {0.f, 1.f}) raw(times, v);
        for (f32 v : {0.f, 0.01f, 0.f, 0.f, 1.01f, 0.f}) raw(moves, v);
        const std::string input = add(times, 2, "SCALAR", 5126), output = add(moves, 2, "VEC3", 5126);
        more = R"(,"animations":[{"name":"up","samplers":[{"input":)" + input + R"(,"output":)" + output + R"(}],"channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}]}])";
    }
    std::ofstream(folder / (std::string(name) + ".bin"), std::ios::binary) << bin;
    std::ofstream(folder / name, std::ios::binary) << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[)" + roots + R"(]}],"nodes":[)" + nodes + "]" + more + R"(,"buffers":[{"uri":")" +
        name + R"(.bin","byteLength":)" + std::to_string(bin.size()) + R"(}],"bufferViews":[)" + views + R"(],"accessors":[)" + accessors + "]}";
    return (folder / name).string();
}

// Where the model draws vertex v in a pose
Vec3 posed(const ModelData& m, const std::vector<JointPose>& pose, size_t v) {
    std::vector<BoneMatrix> palette;
    skinPalette(m.skeleton, pose, palette);
    const u32 joint = m.mesh.skin[v].joints & 0xFFu;
    if (joint >= palette.size()) return {999, 999, 999};
    const auto& r = palette[joint].rows;
    const Vec3 p = m.mesh.vertices[v].position;
    return {r[0][0] * p.x + r[0][1] * p.y + r[0][2] * p.z + r[0][3], r[1][0] * p.x + r[1][1] * p.y + r[1][2] * p.z + r[1][3], r[2][0] * p.x + r[2][1] * p.y + r[2][2] * p.z + r[2][3]};
}

} // namespace

int main() {
    const std::filesystem::path folder = "model_test_files";
    std::filesystem::create_directories(folder);
    const auto write = [&](const char* name, const std::string& text) {
        std::ofstream(folder / name, std::ios::binary) << text;
        return (folder / name).string();
    };
    std::string bin;
    const auto put = [&](auto v) { bin.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
    for (f32 v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 0.f}) put(v);
    for (u32 v : {0u, 1u, 2u, 0u, 2u, 3u}) put(v);
    for (int i = 0; i < 4; ++i)
        for (f32 v : {0.f, 0.f, 0.5f}) put(v); // smile: all of it toward the viewer
    put(u16{2}), put(u16{0});
    for (f32 v : {0.f, 1.f, 0.f}) put(v); // open: vertex 2 up
    write("model.bin", bin);

    ModelData m;
    std::string error;
    CHECK(loadGltf(write("face.gltf", gltf(R"([{"mesh":0,"scale":[2,2,2]},{"mesh":1}])", "[0,1]")), m, error));
    CHECK(m.shapeKeys.size() == 2 && m.pieceCount == 0 && m.mesh.vertices.size() == 8);
    if (m.shapeKeys.size() == 2) {
        const ShapeKey &open = m.shapeKeys[0], &smile = m.shapeKeys[1];
        CHECK(open.name == "open" && smile.name == "smile" && open.rest == 0.0f && smile.rest == 0.25f);
        CHECK(open.moves.size() == 5 && open.moves[0].vertex == 2 && isNear(open.moves[0].position, {0, 2, 0})); // the node's scale
        CHECK(open.moves.size() == 5 && open.moves[1].vertex == 4 && isNear(open.moves[4].position, {0, 0, -0.5f})); // the second mesh's, z flipped
        CHECK(smile.moves.size() == 4 && isNear(smile.moves[3].position, {0, 0, -1}));
    }

    // A VRM 1.0: an expression of two shape keys comes first and the avatar is turned to look the way models do here. One material is unlit, the other MToon
    const std::string face = gltf(R"([{"mesh":0},{"mesh":1}])", "[0,1]");
    const auto avatar = [&](const std::string& vrm) {
        std::string text = face;
        text.insert(text.rfind('}'), R"(,"materials":[{"name":"a","extensions":{"KHR_materials_unlit":{}}},{"name":"b","pbrMetallicRoughness":{"metallicFactor":1},"extensions":{"KHR_materials_unlit":{},
"VRMC_materials_mtoon":{"specVersion":"1.0","shadeColorFactor":[0.5,0.25,0.125],"shadingToonyFactor":0.5,"outlineWidthMode":"screenCoordinates","outlineWidthFactor":0.003,"outlineColorFactor":[0.25,0,0],"outlineLightingMixFactor":0.5,
"matcapFactor":[1,0.5,1],"parametricRimColorFactor":[0,0,0.25],"parametricRimFresnelPowerFactor":2,"parametricRimLiftFactor":0.125,"rimLightingMixFactor":0.75}}}],"extensions":{)" + vrm + "}");
        for (const char* m : {"0", "1"}) text.replace(text.find(R"("indices":1,"targets")"), 11, std::string(R"("indices": 1,"material":)") + m);
        return text;
    };
    CHECK(loadGltf(write("one.vrm", avatar(R"("VRMC_vrm":{"specVersion":"1.0","expressions":{"preset":{"happy":{"morphTargetBinds":[{"node":0,"index":0,"weight":0.5},{"node":0,"index":1,"weight":1}]},
"sad":{"morphTargetBinds":[{"node":9,"index":0,"weight":1}]}}}})")), m, error));
    CHECK(m.turned && m.shapeKeys.size() == 3 && m.shapeKeys[0].name == "happy" && m.shapeKeys[0].moves.size() == 4 && m.shapeKeys[1].name == "open" && isNear(m.boundsMin, {-1, 0, 0}));
    if (m.shapeKeys.size() == 3 && m.shapeKeys[0].moves.size() == 4) CHECK(isNear(m.shapeKeys[0].moves[2].position, {0, 0.5f, 0.5f})); // z flipped, then turned
    CHECK(m.materials.size() == 2 && (m.materials[0].features & kMaterialUnlit) && !(m.materials[1].features & kMaterialUnlit) && m.materials[1].metallic == 0.0f && m.mtoon[1].used && m.mtoon[1].shadeColor[1] == 0.25f);
    if (m.materials.size() == 2) { // what is drawn of it
        const MaterialData& toon = m.materials[1];
        CHECK(!(m.materials[0].features & (kMaterialToon | kMaterialOutline)) && (toon.features & kMaterialToon) && (toon.features & kMaterialOutline));
        CHECK(toon.shadeColor[1] == 0.25f && toon.shadingToony == 0.5f && toon.outlineWidthMode == kOutlineScreen && toon.outlineWidth == 0.003f && toon.outlineColor[0] == 0.25f &&
              toon.outlineLightingMix == 0.5f && toon.outlineSmoothNormals == 1);
        CHECK(toon.matcapColor[1] == 0.5f && toon.parametricRimColor[2] == 0.25f && toon.parametricRimFresnelPower == 2.0f && toon.parametricRimLift == 0.125f && toon.rimLightingMix == 0.75f &&
              toon.matcapTexture == kNoTexture && toon.faceShadowTexture == kNoTexture);
    }
    CHECK(loadGltf(write("zero.vrm", avatar(R"("VRM":{"blendShapeMaster":{"blendShapeGroups":[{"name":"Joy","presetName":"joy","binds":[{"mesh":0,"index":0,"weight":100}]}]},
"materialProperties":[{"shader":"VRM_USE_GLTFSHADER"},{"shader":"VRM/MToon","floatProperties":{"_RimFresnelPower":3,"_RimLift":0.5},"vectorProperties":{"_ShadeColor":[1,1,1,1],"_RimColor":[0,1,0,1]}}]})")), m, error));
    CHECK(!m.turned && m.shapeKeys.size() == 3 && m.shapeKeys[0].name == "happy" && m.shapeKeys[0].moves.size() == 1 && isNear(m.boundsMax, {1, 1, 0}) && m.mtoon[1].shadeColor[0] == 1.0f);
    CHECK(m.materials.size() == 2 && (m.materials[1].features & kMaterialToon) && !(m.materials[1].features & kMaterialOutline) && m.materials[1].parametricRimColor[1] == 1.0f &&
          m.materials[1].parametricRimFresnelPower == 3.0f && m.materials[1].parametricRimLift == 0.5f && m.materials[1].rimLightingMix == 0.0f); // no _OutlineWidthMode: no line

    const std::string pieces = R"({"mesh":1,"extras":{"mealkit_piece":1}},{"translation":[3,0,0],"extras":{"a":"b","mealkit_piece": true},"children":[2]},{"mesh":1})";
    CHECK(loadGltf(write("alone.gltf", gltf("[" + pieces + "]", "[0,1]")), m, error));
    CHECK(m.pieceCount == 2 && m.pieces.vertices.size() == 8 && m.mesh.vertices.size() == 8 && m.shapeKeys.empty());
    CHECK(m.pieceCenters.size() == 8 && isNear(m.pieceCenters[0], {0.5f, 0.5f, 0}) && isNear(m.pieceCenters[7], {3.5f, 0.5f, 0}));
    CHECK(loadGltf(write("whole.gltf", gltf("[" + pieces + R"(,{"mesh":0,"extras":{"mealkit_piece":0}}])", "[0,1,3]")), m, error));
    CHECK(m.pieceCount == 2 && m.pieces.vertices.size() == 8 && m.mesh.vertices.size() == 4 && m.shapeKeys.size() == 2);
    CHECK(isNear(m.boundsMax, {1, 1, 0}));

    // A joint that turns with another one (VRMC_node_constraint; the engine's asset tests have the other kinds)
    {
        const std::string file = chain(folder, "follow.gltf", 20, 0.0f, true);
        std::ifstream in(file, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        const size_t at = text.find(R"("name":"j5")");
        CHECK(at != std::string::npos);
        if (at != std::string::npos) text.insert(at, R"("extensions":{"VRMC_node_constraint":{"specVersion":"1.0","constraint":{"rotation":{"source":2}}}},)");
        std::ofstream(file, std::ios::binary) << text;
        CHECK(loadGltf(file, m, error) && m.warnings.empty() && m.skeleton.constraints.size() == 1);
        std::vector<JointPose> pose;
        std::vector<Mat4> world;
        restPose(m.skeleton, pose);
        pose[2].rotation = {0, 0, 0.70710678f, 0.70710678f}; // a quarter turn: up becomes left, and with the second one down
        jointMatrices(m.skeleton, pose, world);
        CHECK(std::fabs(world[5].m[3][0] + 0.03f) < 1e-5f && std::fabs(world[6].m[3][1] - world[5].m[3][1] + 0.01f) < 1e-5f);
        CHECK(pose[5].rotation.w == 1.0f); // the pose itself stays
    }

    // Two skins as one skeleton, more than 64 joints, and the clip of a file without a mesh
    for (const f32 apart : {0.0f, 2.0f}) {
        CHECK(loadGltf(chain(folder, "chain.gltf", 200, apart, true), m, error) && m.warnings.empty());
        CHECK(m.skeleton.joints.size() == 200 && m.mesh.vertices.size() == 600 && m.mesh.skin.size() == 600);
        AnimationFile moves;
        CHECK(loadAnimations(chain(folder, "moves.gltf", 200, 0.0f, false), moves, error) && moves.clips.size() == 1);
        CHECK(countAnimations((folder / "moves.gltf").string()) == 1 && countAnimations((folder / "chain.gltf").string()) == 0 && countAnimations((folder / "none.glb").string()) == 0);
        ModelData none;
        CHECK(!loadGltf((folder / "moves.gltf").string(), none, error) && error.find("only animations") == 0);
        std::vector<std::string> problems;
        CHECK(shareClips(moves, m.skeleton, 1.0f, m.clips, problems) == 1 && problems.empty() && shareClips(moves, m.skeleton, 1.0f, m.clips, problems) == 0);
        if (m.clips.size() != 1 || m.mesh.skin.size() != 600) continue;
        std::vector<JointPose> pose;
        for (const f32 seconds : {0.0f, 1.0f}) {
            samplePose(m.skeleton, m.clips[0], seconds, false, pose);
            bool right = true;
            for (size_t v = 0; v < 600; v += 3) { // first corners: the joint itself, wherever its mesh was bound
                const size_t joint = v < 300 ? v / 3 : 199 - (v - 300) / 3;
                right = right && isNear(posed(m, pose, v), {0, 0.01f * static_cast<f32>(joint + 1) + (joint >= 1 ? seconds : 0.0f), 0});
            }
            CHECK(right);
        }
    }
    CHECK(loadGltf(chain(folder, "long.gltf", 300, 0.0f, true), m, error) && m.skeleton.joints.empty() && m.warnings.size() == 1);
    const std::string settings = "@format import 1\nscale 2\nanimations models/moves of all.glb\nanimations b.glb\n";
    CHECK(parseImport(settings).animations.size() == 2 && parseImport(settings).animations[0] == "models/moves of all.glb" && importText(parseImport(settings)) == settings);
    const std::string bones = "@format import 1\nbone hips my  hip\nbone head none\n";
    CHECK(parseImport(bones).bones.size() == 2 && parseImport(bones).bones[0].second == "my  hip" && importText(parseImport(bones)) == bones);

    const std::string effects = "@format import 1\nattach tip 0 1 0 0 0 0 my hand\ntrail base tip 0.25 #10203040 #FF0000 add picture textures/slash.png on SwordOn off SwordOff\n"
                                "trail base tip 1 #FFFFFF\neffect fx/torch tip on Lit stay\neffect torch tip\nhold models/sword.glb tip\nhold models/bow.glb tip on Draw off Sheathe stay\n";
    const std::string materials = "@format import 1\nmaterial materials/face.material N00  Face (x)\nmaterial materials/hair.material hair\n";
    CHECK(parseImport(materials).materials.size() == 2 && parseImport(materials).materials[0].first == "N00  Face (x)" && importText(parseImport(materials)) == materials);
    CHECK(parseImport("material face.glb a\nmaterial materials/a.material\n").others.size() == 2);
    const ImportSettings effectLines = parseImport(effects);
    CHECK(effectLines.effects.size() == 6 && effectLines.effects[4].model == "models/sword.glb" && effectLines.effects[4].effect.empty() && !effectLines.effects[4].trail() && effectLines.others.empty() && importText(effectLines) == effects);
    CHECK(effectLines.effects.size() == 6 && effectLines.effects[0].color == 0x40302010u && effectLines.effects[0].colorEnd == 0xFF0000FFu && effectLines.effects[1].colorEnd == 0x00FFFFFFu);
    CHECK(parseImport("trail base tip 1 red\neffect torch tip off End\n").others.size() == 2);

    // A clip of a figure with hanging arms on one in a T pose with other names, twice as large (the engine's asset tests have the rest)
    {
        const auto figure = [](std::initializer_list<std::tuple<const char*, i32, Vec3>> joints) {
            Skeleton s;
            for (const auto& [name, parent, at] : joints) {
                Skeleton::Joint j;
                j.name = name, j.parent = parent, j.rest.translation = at;
                s.joints.push_back(j);
            }
            std::vector<std::string> none;
            mapHumanBones(s, {}, {}, none);
            return s;
        };
        AnimationFile moves;
        moves.skeleton = figure({{"hips", -1, {0, 1, 0}}, {"head", 0, {0, 0.6f, 0}}, {"upper_arm.R", 0, {0.2f, 0.5f, 0}}, {"forearm.R", 2, {0, -0.3f, 0}}, {"thigh.L", 0, {-0.1f, 0, 0}}, {"thigh.R", 0, {0.1f, 0, 0}}});
        const Skeleton posed = figure({{"J_Bip_C_Hips", -1, {0, 2, 0}}, {"J_Bip_C_Head", 0, {0, 1.2f, 0}}, {"J_Bip_R_UpperArm", 0, {0.4f, 1, 0}}, {"J_Bip_R_LowerArm", 2, {0.6f, 0, 0}}, {"J_Bip_L_UpperLeg", 0, {-0.2f, 0, 0}}, {"J_Bip_R_UpperLeg", 0, {0.2f, 0, 0}}});
        AnimationClip clip;
        clip.name = "raise", clip.frames = 1, clip.keyed = {1, 0, 1, 0, 0, 0};
        for (const Skeleton::Joint& j : moves.skeleton.joints) clip.poses.push_back(j.rest);
        clip.poses[0].translation = {0, 0.9f, -0.5f};
        clip.poses[2].rotation = {0, 0, 0.70710678f, 0.70710678f}; // from hanging to straight out
        moves.clips.push_back(clip);
        std::vector<AnimationClip> clips;
        std::vector<std::string> problems;
        u32 bones = 0;
        CHECK(shareClips(moves, posed, 1.0f, clips, problems, false, &bones) == 1 && problems.empty() && bones > 0);
        if (clips.size() == 1) {
            std::vector<Mat4> world;
            jointMatrices(posed, clips[0].poses, world);
            CHECK(isNear({world[3].m[3][0], world[3].m[3][1], world[3].m[3][2]}, {1.0f, 2.8f, -1.0f})); // in the T pose again, moved twice as far
        }
        CHECK(jointNamed(posed, "forearm.R", -1) == 3 && jointNamed(posed, "tail", -1) == -1);
    }

    // A picture inside the .gltf as a data URI is read, with a warning (the game does not read it)
    const std::string dot = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";
    std::string textured = gltf(R"([{"mesh":0}])", "[0]");
    textured.insert(textured.size() - 1, R"(,"images":[{"uri":"data:image/png;base64,)" + dot + R"("}],"textures":[{"source":0}],
"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])");
    textured.replace(textured.find(R"("indices":1,)"), 12, R"("indices":1,"material":0,)");
    CHECK(loadGltf(write("inside.gltf", textured), m, error));
    CHECK(m.images.size() == 1 && m.images[0].width == 1 && m.warnings.size() == 1);

    // Import: a .gltf brings the files it names, a taken name is a question, "keep both" leaves the old one
    namespace in = assetimport;
    const std::filesystem::path outside = folder / "outside", assets = folder / "assets";
    std::filesystem::create_directories(outside / "tex");
    std::filesystem::create_directories(assets);
    std::ofstream(outside / "tex" / "a.png", std::ios::binary) << "a";
    std::ofstream(folder / "up.bin", std::ios::binary) << "b"; // beside the model's folder
    std::ofstream(outside / "t.gltf", std::ios::binary)
        << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../up.bin","byteLength":1}],"images":[{"uri":"tex/a.png"},{"uri":"gone.png"}]})";
    const std::string source = (outside / "t.gltf").string(), root = assets.string();
    in::Plan plan = in::plan(source, root, "models");
    CHECK(plan.asset == "models/t.gltf" && plan.copies.size() == 3 && !plan.clash && plan.missing.size() == 1);
    CHECK(in::apply(plan, root).empty());
    CHECK(std::filesystem::exists(assets / "textures" / "t" / "tex" / "a.png") && std::filesystem::exists(assets / "models" / "up.bin"));
    CHECK(!plan.text.empty() && !in::plan(source, root, "models").clash); // the same again: nothing to ask
    CHECK(plan.text.find("\"../textures/t/tex/a.png\"") != std::string::npos && !std::filesystem::exists(assets / "models" / "tex"));
    CHECK(in::homeFolder("x.hdr") == "textures");
    std::ofstream(outside / "tex" / "a.png", std::ios::binary) << "changed";
    CHECK(in::plan(source, root, "models").clash);
    plan = in::plan(source, root, "models", true);
    CHECK(plan.asset == "models/t_2/t.gltf" && !plan.clash);
    CHECK(in::importable("x.GLB") && !in::importable("x.scene") && in::homeFolder("x.png") == "textures");

    std::filesystem::remove_all(folder);
    std::printf(g_failures ? "%d FAILED\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
