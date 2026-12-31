#pragma once

#include "SceneFile.h"

#include <string>
#include <vector>

// A three-way merge of one scene, by object and by value instead of by line: two people who changed different objects, or different values of one
// object, get both changes. Where both changed the same value differently, ours is kept and the place is listed.
// Objects both sides added under the same id are all kept: theirs get new ids, and what referred to them (parents, prefab instances) follows.
namespace mkrender::tool {

struct MergedScene {
    Scene scene;
    std::vector<std::string> conflicts; // one line each, "object 7 'Door': position"
};

MergedScene mergeScenes(const Scene& base, const Scene& ours, const Scene& theirs);

// What differs between two versions of a scene, by object and by value
struct SceneChange {
    enum class Kind { Added, Removed, Changed };
    struct Line {
        std::string key, before, after; // a line the file has ("position", "field hp", "post exposure"); empty: not there
    };
    u32 id = 0; // 0: the environment
    Kind kind = Kind::Changed;
    std::string name;        // of the object, as it is now (as it was, when removed)
    std::vector<Line> lines; // Changed only
};

// The environment first, then changed and added objects in the order of `after`, then removed ones
std::vector<SceneChange> diffScenes(const Scene& before, const Scene& after);

// The command line's merge (--merge <base> <ours> <theirs>), made for git's merge driver: the result replaces the ours file.
// 0: merged, 1: merged with conflicts (printed), 2: a file can't be read, or has lines this version would drop: nothing is written
int mergeSceneFiles(const std::string& base, const std::string& ours, const std::string& theirs);

} // namespace mkrender::tool
