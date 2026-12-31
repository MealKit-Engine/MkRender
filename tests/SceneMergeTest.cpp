#include "SceneMerge.h"

#include <cstdio>

using namespace mkrender::tool;

namespace {
int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("FAILED line %d: %s\n", __LINE__, #x), ++g_failed; \
    } while (false)
} // namespace

int main() {
    Scene base;
    const mkrender::u32 door = base.add(kKindSolid, "Door").id, rock = base.add(kKindSolid, "Rock").id;
    Scene ours = base, theirs = base;

    // Different values of one object, and another object: both changes
    ours.find(door)->position = {1, 0, 0};
    theirs.find(door)->color = 0xFF0000FF;
    theirs.find(rock)->name = "Boulder";
    MergedScene m = mergeScenes(base, ours, theirs);
    CHECK(m.conflicts.empty());
    CHECK(m.scene.find(door)->position.x == 1 && m.scene.find(door)->color == 0xFF0000FF);
    CHECK(m.scene.find(rock)->name == "Boulder");

    // The same value: ours stays, and it is said
    theirs.find(door)->position = {2, 0, 0};
    m = mergeScenes(base, ours, theirs);
    CHECK(m.conflicts.size() == 1 && m.scene.find(door)->position.x == 1);

    // Both added under the same id: both are there, a child follows its parent's new id
    ours = base, theirs = base;
    const mkrender::u32 mine = ours.add(kKindSolid, "Lamp").id;
    const mkrender::u32 their = theirs.add(kKindSolid, "Tree").id;
    theirs.add(kKindSolid, "Leaf").parent = their;
    CHECK(mine == their);
    m = mergeScenes(base, ours, theirs);
    CHECK(m.conflicts.empty() && m.scene.entities.size() == 5);
    const Entity *tree = nullptr, *leaf = nullptr;
    for (const Entity& e : m.scene.entities) {
        if (e.name == "Tree") tree = &e;
        if (e.name == "Leaf") leaf = &e;
    }
    CHECK(tree && leaf && tree->id != mine && leaf->parent == tree->id && leaf->id != tree->id && m.scene.nextId > leaf->id);

    // Deleted on one side: gone when the other left it alone, kept when the other changed it
    ours = base, theirs = base;
    std::erase_if(ours.entities, [&](const Entity& e) { return e.id == rock || e.id == door; });
    theirs.find(door)->name = "Gate";
    m = mergeScenes(base, ours, theirs);
    CHECK(m.scene.find(door) && !m.scene.find(rock) && m.conflicts.size() == 1);

    // What differs, object by object and value by value
    ours = base;
    ours.find(door)->position.y += 1.0f;
    std::erase_if(ours.entities, [&](const Entity& e) { return e.id == rock; });
    const auto added = ours.add(kKindSolid, "Crate").id;
    ours.environment.fogDensity = 0.5f;
    const std::vector<SceneChange> changes = diffScenes(base, ours);
    CHECK(changes.size() == 4 && changes[0].id == 0 && changes[0].lines.size() == 1 && changes[0].lines[0].key == "fog");
    CHECK(changes.size() == 4 && changes[1].id == door && changes[1].lines.size() == 1 && changes[1].lines[0].key == "position");
    CHECK(changes.size() == 4 && changes[2].id == added && changes[2].kind == SceneChange::Kind::Added && changes[3].id == rock &&
          changes[3].kind == SceneChange::Kind::Removed);
    CHECK(diffScenes(base, base).empty());

    std::printf(g_failed ? "%d failed\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
