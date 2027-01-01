#pragma once

#include "SceneFile.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

// Objects placed from a prefab stay linked to it. The scene keeps them whole (the engine plays it without looking at the prefab) and beside
// that where each one comes from (Entity::prefab) and which of its values were changed since (Entity::overrides). When the prefab changes,
// updateFromPrefab gives every instance the new values except the changed ones.
//
// A prefab file is made of the same entity blocks, links included, which gives the rest: a prefab that holds an instance of another one is
// a nested prefab, and a prefab that is nothing but an instance of another one, with its overrides, is a variant of it. The scene's objects
// name only the outermost file. A .scene placed in another scene is an instance too (SubScene.h). No window, no GPU.
namespace mkrender::tool {

// The name of a value in "override" lines for a line key of SceneFile.h entityLines ("position", "field range" -> "field:range"), and back
std::string overrideName(const std::string& lineKey);
std::string overrideKey(const std::string& name);

// Reads prefab files (and placed scenes, with a group over their top objects) with everything they hold brought up to date (nested ones first), and keeps them
class PrefabLibrary {
public:
    using Read = std::function<bool(const std::string& file, std::string& text)>;
    explicit PrefabLibrary(Read read = {}) : m_read(std::move(read)) {}

    // The prefab as it is after its own updates; nullptr: it can't be read (error says why) or it holds itself
    const Scene* get(const std::string& file);
    const std::string& error(const std::string& file);
    bool stale(const std::string& file);       // the file on disk is behind the prefabs it holds: its text should be written again
    std::vector<std::string> uses(const std::string& file); // the files its own objects are linked to
    std::string variantOf(const std::string& file);         // the prefab it is a variant of, "" if it isn't one
    bool holdsItself(const std::string& file); // or holds one that does: nothing is brought up to date from it, it would grow for ever
    bool dropsLines(const std::string& file);  // the reader left lines of it out: writing it would lose them
    void clear() { m_entries.clear(); }

private:
    struct Entry {
        Scene scene;
        bool ok = false, reading = false, stale = false, loops = false, drops = false;
        std::string error;
    };
    Entry& entry(const std::string& file);
    Read m_read;
    std::map<std::string, Entry> m_entries;
};

// The files the scene's objects are linked to
std::vector<std::string> prefabsOf(const Scene& scene);
// The objects of e's instance, in scene order
std::vector<u32> instanceOf(const Scene& scene, const Entity& e);
// The objects of the instance whose prefab object is at the prefab's top level
bool isInstanceRoot(const Entity& e, const Scene& prefab);

// Brings the instances of `file` up to date with `prefab`. allocate: ids for objects the prefab got since (empty: the scene's next ids).
// Returns how many objects changed, appeared or went. An object is left as it is where an override says so; objects added under an instance
// stay, whatever happens to the one they are under
int updateFromPrefab(Scene& scene, const std::string& file, const Scene& prefab, const std::function<u32()>& allocate = {});

// Is this value of a linked object other than its prefab's? false too for what is the instance's own (the place and name of its top objects,
// folder, layer) and for objects that aren't linked or whose prefab object is gone
bool differs(const Scene& scene, const Entity& e, const Scene& prefab, const std::string& lineKey);
// The names of all values that differ (scene check: those without an override line are a change the next update takes back)
std::vector<std::string> differences(const Scene& scene, const Entity& e, const Scene& prefab);
// The value goes back to the prefab's and its override line goes. "removed:<item>": the object comes back
bool revertOverride(Scene& scene, u32 id, const std::string& name, const Scene& prefab, const std::function<u32()>& allocate = {});
// The object's value goes into the prefab (its text is the caller's to write). In a prefab object that is itself an instance's, it becomes an
// override there. "removed:<item>": the object goes from the prefab too. The scene only loses the override line
bool applyOverride(Scene& scene, u32 id, const std::string& name, Scene& prefab, PrefabLibrary& library);
// Every override of the instance, and the objects added under it, go into the prefab
void applyInstance(Scene& scene, const Entity& e, Scene& prefab, PrefabLibrary& library);
// Objects under the instance that don't come from its prefab, topmost only
std::vector<u32> addedTo(const Scene& scene, const Entity& e);
// After objects were deleted: writes on the instance that they are gone on purpose, so an update doesn't bring them back.
// gone: the deleted objects as they were
std::vector<std::pair<u32, std::string>> removedMarks(const Scene& scene, const std::vector<Entity>& gone, PrefabLibrary& library); // (object, name)

// Everything the command line and the editor's "update" do with a scene: every prefab it uses. problems: one line each
int updateScene(Scene& scene, PrefabLibrary& library, std::vector<std::string>* problems = nullptr, const std::function<u32()>& allocate = {});
// What is wrong with the links: a missing prefab, objects behind it, values changed without an override line
std::vector<std::string> checkLinks(const Scene& scene, PrefabLibrary& library);

} // namespace mkrender::tool
