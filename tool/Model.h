#pragma once

#include "Anim.h"
#include "Vrm.h"

#include "mkrender/Mesh.h"

#include <string>
#include <vector>

// CPU side of a glTF model before upload (Assets::model), and built-in shapes
namespace mkrender::tool {

// Decoded texture (RGBA8). srgb: base color / emissive, linear: normal and metallic-roughness maps
struct TextureImage {
    u32 width = 0, height = 0;
    bool srgb = true;
    u8 usage = 0;         // mkrender::TextureUsage (Color, Linear, Normal): picks BC7 sRGB / BC7 / BC5
    std::string encoded;  // PNG/JPEG bytes as in the glTF (the texture cache name is their hash, like the engine's)
    std::vector<u8> rgba;
    u32 maxSize = 0;       // import settings: upload without the mip levels larger than this (0: all)
};

// A shape key (glTF morph target): how far it moves which vertices of the mesh at weight 1. Meshes that have one of the same name share it
struct ShapeKey {
    struct Move {
        u32 vertex = 0;
        Vec3 position, normal;
    };
    std::string name;
    f32 rest = 0.0f; // the weight the file gives it
    std::vector<Move> moves;
};

struct ModelData {
    MeshData mesh;                        // vertex material = index into materials (changed to renderer indices on upload)
    std::vector<MaterialData> materials;  // texture fields = index into images until upload
    std::vector<std::string> materialNames;
    std::vector<std::string> gltfNames;   // the same as the file has them ("" without one): what the `material` field names, as in the engine
    bool turned = false;                  // a VRM 1.0: turned to look the way models do here. Its animation files were not
    std::vector<Mtoon> mtoon;             // per material: a VRM's toon values. What is drawn of them is in materials
    std::vector<TextureImage> images;
    Vec3 boundsMin, boundsMax;
    std::vector<std::string> warnings;    // ignored glTF features, unreadable images
    Skeleton skeleton;                    // all its skins as one (empty: static model); mesh.skin has one entry per vertex then
    std::vector<AnimationClip> clips;     // its animations baked at 30 Hz
    std::vector<ShapeKey> shapeKeys;      // a VRM's expressions first, each what its shape keys do together
    MeshData pieces;                      // what it breaks into (nodes with the extra mealkit_piece, like the engine): no part of mesh, unless it has nothing else
    std::vector<Vec3> pieceCenters;       // per vertex of pieces: the middle of its piece
    u32 pieceCount = 0;
    bool lods = true;      // import settings: make simpler versions for far away
};

// Static meshes of the default scene (or first) of a .gltf/.glb, flattened with node transforms, z flipped to left-handed.
// A .vrm is a .glb: it loads the same.
// Skins and animations are read like the engine's asset/ModelImport.cpp
bool loadGltf(const std::string& path, ModelData& out, std::string& error);
// The clips of a file for other models with its skeleton (ImportSettings::animations): mostly one without meshes, whose loadGltf fails
// How many animations the file says it has (0: none, or not a model file). Reads only its description, not the meshes and pictures: for lists of files
u32 countAnimations(const std::string& path);
std::vector<std::string> animationNames(const std::string& path); // the same way
VrmAbout vrmAbout(const std::string& path);                        // the same way: version 0 when it is no VRM
bool loadAnimations(const std::string& path, AnimationFile& out, std::string& error);

// The materials of a .gltf/.glb without its meshes (the Material Library's list)
struct GltfMaterial {
    std::string name; // as the file has it, "" without one
    f32 baseColor[4] = {1.0f, 1.0f, 1.0f, 1.0f}; // linear
    bool textured = false; // it has a base color texture
};
bool loadGltfMaterials(const std::string& path, std::vector<GltfMaterial>& out, std::string& error);

u32 packHalf2(f32 u, f32 v);
void computeBounds(ModelData& model);
// UV sphere / box / floor with one material
MeshData makeSphere(f32 radius, u32 segments, u32 rings, u16 material);
MeshData makeBox(Vec3 half, u16 material);
MeshData makePlane(f32 half, u16 material);

// Full mip chain (box filter, sRGB averaged in linear) back to back from mip 0: mkrhi::TextureInit::data
std::vector<u8> buildMips(const TextureImage& image, u32& mipLevels);

} // namespace mkrender::tool
