#pragma once

#include "Prefab.h"

#include <functional>
#include <string>
#include <vector>

// Scenes made of smaller scenes. A scene placed in another one is a prefab instance (Prefab.h) whose file is a .scene: its objects are whole
// in the larger scene, so the game plays it without reading the smaller file, and overrides, updates and nesting work as they do for prefabs.
// What is different: a scene has many top objects, so one `group` object stands for the placed scene and they are under it. It isn't in the
// smaller file, only PrefabLibrary's copy has it, as the object kSceneItem. The smaller scene's environment stays its own. No window, no GPU.
namespace mkrender::tool {

inline constexpr u32 kSceneItem = 0xFFFFFFFFu; // the item number of the group in "prefab" lines: no object of a file has it

bool isSceneFile(const std::string& file);
bool isPlacedScene(const Entity& e); // the group that stands for a placed scene
// The outermost placed scene the object is in (or is), 0: none
u32 placedSceneOf(const Scene& scene, u32 id);

// The text of a .scene or .prefab file, and back with the group over a scene's top objects
bool readSource(const std::string& file, std::string text, Scene& out, std::string& error, std::vector<std::string>* warnings = nullptr);
std::string sourceText(const std::string& file, const Scene& source);

// Is `target` the file itself, or held by it at any depth (then it can't be placed in `target`)
bool holdsFile(PrefabLibrary& library, const std::string& file, const std::string& target);

// The scene file `changed` was written: writes those of `files` that hold it, straight or through another one, because the game reads their
// own text. Returns the files written. problems: one line for each that had to be left as it is
using ReadFile = std::function<bool(const std::string& file, std::string& text)>;
using WriteFile = std::function<bool(const std::string& file, const std::string& text)>;
std::vector<std::string> updateHolders(const std::string& changed, const std::vector<std::string>& files, const ReadFile& read, const WriteFile& write,
                                       std::vector<std::string>* problems = nullptr);

// The box around the objects under `id`, in world coordinates, from the unit box of each. False: nothing under it has a size
bool boundsUnder(const Scene& scene, u32 id, Vec3& lo, Vec3& hi);

} // namespace mkrender::tool
