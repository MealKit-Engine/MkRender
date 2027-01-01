#pragma once

#include "mkrender/Math.h"

#include <mkcontract/References.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What a model collides with in the game, kept next to it in "<model file>.import" (the engine's asset/CollisionImport.h reads it):
//   @format import 1
//   collision box                   hull (default) | box | sphere | capsule | mesh | none
// or shapes placed by hand, which replace that choice (model space meters, whole sizes, rotation in degrees like a scene object's):
//   box <x y z> <size x y z> [<rotation x y z>]
//   sphere <x y z> <radius>
//   capsule <x y z> <radius> <height> [<rotation x y z>]
// The same file says how the model is imported (all optional):
//   scale <factor>                  multiplies every length; hand-placed shapes are in the scaled space
//   lods off                        no simpler versions for far away
//   texturesize <pixels>            textures at most this wide and high
//   attach <name> <x y z> <rotation x y z> <joint>   a named place on a joint where something is held (meters and degrees in the joint's frame;
//                                                    the joint's name is the rest of the line)
//   animations <file>               a glTF file (path under assets, the rest of the line) whose clips this model plays too, fitted when
//                                   the skeletons differ
//   bone <human bone> <joint>       which joint (the rest of the line, or none) is hips, leftUpperArm ... where the names don't say it (Retarget.h)
//   effect <effect> <attach point> [on <event>] [off <event>] [stay]
//   trail <attach point> <attach point> <seconds> <color> [<end color>] [add] [picture <file>] [on <event>] [off <event>] [stay]
//                                   particle effects and weapon trails that stay at attach points, switched by animation events (asset/Attached.h)
//   hold <model file> <attach point> [on <event>] [off <event>] [stay]   another model held there, a path under assets without spaces
//   material <file.material> <material name>
//                                   that material of the model (the name is the rest of the line) is drawn with a material instance (MaterialFile.h,
//                                   a path under assets without spaces), the others stay as they are
// A picture a glTF refers to can have its own "<picture>.import" with a texturesize line.
// Lines this doesn't know are kept. No window, no GPU.
namespace mkrender::tool {

inline constexpr const char* kImportSuffix = ".import";

// Shapes: placed by hand (in the file it is the shape lines, not a word)
enum class CollisionKind { Hull, Box, Sphere, Capsule, Mesh, None, Shapes };
enum class ShapeType { Box, Sphere, Capsule };

struct ImportShape {
    ShapeType type = ShapeType::Box;
    Vec3 center;
    Vec3 size{1.0f, 1.0f, 1.0f}; // box
    f32 radius = 0.5f;           // sphere, capsule
    f32 height = 2.0f;           // capsule, the round ends included
    Vec3 rotation;               // box, capsule: degrees
};

struct ImportAttach {
    std::string name, joint; // name: one word
    Vec3 position, rotation; // rotation in degrees
};

struct ImportEffect {
    std::string effect;     // empty: a trail, or model
    std::string model;      // a held model
    std::string point, tip; // attach points; tip: a trail's other edge
    std::string on, off;    // animation events; on empty: always
    bool stay = false;      // stays on when the state whose event started it ends
    f32 seconds = 0.25f;    // from here on: a trail
    u32 color = 0xFFFFFFFFu, colorEnd = 0x00FFFFFFu; // rgba()
    bool add = false;
    std::string picture;    // under assets, without spaces
    bool trail() const { return effect.empty() && model.empty(); }
};
inline constexpr size_t kMaxImportEffects = 32; // the engine's

struct ImportSettings {
    CollisionKind kind = CollisionKind::Hull;
    std::vector<ImportShape> shapes;  // used when kind is Shapes
    f32 scale = 1.0f;
    bool lods = true;
    u32 textureSize = 0;              // 0: as in the file
    std::vector<ImportAttach> attach;
    std::vector<ImportEffect> effects;
    std::vector<std::string> animations; // paths under assets
    std::vector<std::pair<std::string, std::string>> bones; // human bone, joint ("none": no joint)
    std::vector<std::pair<std::string, std::string>> materials; // material name, .material file (Assets::model)
    std::vector<std::string> others;  // comments and lines of other settings, written back as they are
};

ImportSettings parseImport(std::string_view text);
// The file's text; "" when there is nothing to say (the default and no other lines): then there is no file
std::string importText(const ImportSettings& settings);
// The sidecar of a model or picture file (full path): read ("" text and default settings without one), and write or, for "", delete
std::string readImportText(const std::string& modelFile);
bool writeImportText(const std::string& modelFile, const std::string& text);
// The settings in the sidecar (the defaults without one)
ImportSettings readImport(const std::string& file);
// The smaller of two texture size limits (0: none)
u32 smallerLimit(u32 a, u32 b);
// Files that can have a sidecar: models and pictures
bool takesImport(std::string_view file);

// After mkcontract renamed or moved assets (done.moves), takes each moved file's sidecar along (mkkit::AssetRename::undo
// gives the moves of the way back, so an undone rename is the same call).
// A sidecar already at the new place is not written over. "" or the sidecar that stayed behind
std::string moveImports(const std::string& project, const std::vector<mkcontract::AssetRename::Move>& moves);

} // namespace mkrender::tool
