// tool/Prefab.h: prefab instances that follow their prefab, overrides, nested prefabs and variants. No window, no GPU.
#include "Prefab.h"
#include "SceneEdit.h"
#include "WriteCheck.h"

#include <mkcontract/Files.h>

#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("%s(%d): FAILED %s\n", __FILE__, __LINE__, #x); \
            ++g_failures; \
        } \
    } while (0)

std::map<std::string, std::string> g_files;

PrefabLibrary library() {
    return PrefabLibrary([](const std::string& file, std::string& text) {
        const auto at = g_files.find(file);
        if (at == g_files.end()) return false;
        text = at->second;
        return true;
    });
}

bool isNear(Vec3 a, Vec3 b) { return length(a - b) < 1e-4f; }

// Every scene the tests make must come back from its text
bool roundTrips(const Scene& scene) {
    Scene back;
    std::string error;
    return readScene(writeScene(scene), back, error, nullptr) && writeScene(back) == writeScene(scene);
}

// A lamp post: 1 post, 2 lamp under it, 3 light under the lamp
void makeLamp() {
    Scene s;
    Entity& post = s.add("solid", "Post");
    post.position = {5, 1, 5};
    post.scale = {1, 2, 1};
    const u32 postId = post.id;
    Entity& lamp = s.add("decoration", "Lamp");
    lamp.parent = postId;
    lamp.position = {0, 1, 0};
    lamp.fields = {{"mood", "warm"}};
    const u32 lampId = lamp.id;
    Entity& light = s.add("point_light", "Light");
    light.parent = lampId;
    light.fields = {{"color", "#FFD6A0"}, {"intensity", "3"}, {"range", "6"}};
    g_files["prefabs/lamp.prefab"] = writePrefab(s, {postId});
}

std::vector<u32> place(Scene& scene, const std::string& file, Vec3 at, Quat turn = {}) {
    PrefabLibrary lib = library();
    return placePrefab(scene, *lib.get(file), {at, turn, {1, 1, 1}}, {}, file);
}

void edit(const std::string& file, const std::function<void(Scene&)>& change) {
    Scene s;
    std::string error;
    CHECK(readPrefab(g_files[file], s, error));
    change(s);
    g_files[file] = writePrefab(s.entities);
}

void testUpdate() {
    makeLamp();
    Scene s;
    place(s, "prefabs/lamp.prefab", {0, 0, 0});
    place(s, "prefabs/lamp.prefab", {10, 0, 0}, {0, 1, 0, 0}); // turned round
    CHECK(s.entities.size() == 6 && s.entities[0].prefab.instance == 1 && s.entities[4].prefab.instance == 4 && s.entities[4].prefab.item == 2);
    CHECK(roundTrips(s));
    PrefabLibrary lib = library();
    CHECK(updateScene(s, lib) == 0 && checkLinks(s, lib).empty());

    // One lamp gets its own brightness and a name; then the prefab changes
    s.entities[5].setField("intensity", "9");
    s.entities[5].overrides = {"field:intensity"};
    s.entities[3].name = "By the door"; // a top object's name is its own
    s.entities[3].folder = "Street";
    CHECK(checkLinks(s, lib).empty());
    edit("prefabs/lamp.prefab", [](Scene& p) {
        p.entities[0].scale = {1, 3, 1};
        p.entities[2].setField("intensity", "5");
        p.entities[2].setField("range", "8");
        p.entities[1].fields.clear();
        Entity& sign = p.add("decoration", "Sign");
        sign.parent = 1;
        sign.position = {0, 0.5f, 0};
        Entity& bin = p.add("solid", "Bin"); // beside the post: a second top object
        bin.position = {2, 1, 0};
    });
    lib = library();
    CHECK(!checkLinks(s, lib).empty());
    CHECK(updateScene(s, lib) > 0 && updateScene(s, lib) == 0 && checkLinks(s, lib).empty() && roundTrips(s));
    CHECK(s.entities.size() == 10);
    CHECK(s.entities[2].field("intensity") == "5" && s.entities[5].field("intensity") == "9" && s.entities[5].field("range") == "8");
    CHECK(s.entities[1].fields.empty() && s.entities[3].name == "By the door" && s.entities[3].scale.y == 3);
    Vec3 bins[2];
    int found = 0;
    for (const Entity& e : s.entities)
        if (e.name == "Bin" && found < 2) bins[found++] = worldTransform(s, e).position;
    CHECK(found == 2 && isNear(bins[0], {2, 1, 0}) && isNear(bins[1], {8, 1, 0})); // as it stands to the post in the prefab

    // An object the prefab loses goes from the instances; one that was added under it stays where it is
    Entity mine;
    mine.id = s.nextId++;
    mine.parent = s.entities[1].id;
    mine.position = {0, 1, 0};
    s.entities.push_back(mine);
    const Vec3 was = worldTransform(s, s.entities.back()).position;
    edit("prefabs/lamp.prefab", [](Scene& p) { std::erase_if(p.entities, [](const Entity& e) { return e.id == 2 || e.id == 3; }); });
    lib = library();
    updateScene(s, lib);
    CHECK(s.entities.size() == 7 && s.entities.back().parent == 0 && isNear(worldTransform(s, s.entities.back()).position, was));
}

void testOverrides() {
    makeLamp();
    Scene s;
    place(s, "prefabs/lamp.prefab", {0, 0, 0});
    PrefabLibrary lib = library();
    const Scene& lamp = *lib.get("prefabs/lamp.prefab");
    // The names of what differs, as the editor writes them after a change
    s.entities[2].setField("range", "12");
    s.entities[2].setField("extra", "1");
    s.entities[1].position = {0, 2, 0};
    CHECK((differences(s, s.entities[2], lamp) == std::vector<std::string>{"field:range", "field:extra"}));
    CHECK(differs(s, s.entities[1], lamp, "position") && !differs(s, s.entities[1], lamp, "scale"));
    s.entities[2].overrides = {"field:range", "field:extra"};
    s.entities[1].overrides = {"position"};
    CHECK(updateScene(s, lib) == 0);
    // Reverted one by one
    CHECK(revertOverride(s, 3, "field:range", lamp) && s.entities[2].field("range") == "6" && (s.entities[2].overrides == std::vector<std::string>{"field:extra"}));
    CHECK(revertOverride(s, 3, "field:extra", lamp) && s.entities[2].fields.size() == 3 && s.entities[2].overrides.empty());
    CHECK(!revertOverride(s, 3, "field:extra", lamp));
    // Applied: the prefab has it, the other instances get it
    place(s, "prefabs/lamp.prefab", {9, 0, 0});
    Scene changed = lamp;
    CHECK(applyOverride(s, 2, "position", changed, lib) && s.entities[1].overrides.empty() && changed.entities[1].position.y == 2);
    CHECK(updateFromPrefab(s, "prefabs/lamp.prefab", changed) == 1 && s.entities[4].position.y == 2);

    // Deleted from one instance: it stays away until that is reverted
    const Entity light = s.entities[2];
    s.entities.erase(s.entities.begin() + 2);
    const auto marks = removedMarks(s, {light}, lib);
    CHECK(marks.size() == 1 && marks[0].first == 2 && marks[0].second == "removed:3");
    s.entities[1].overrides.push_back("removed:3");
    CHECK(updateFromPrefab(s, "prefabs/lamp.prefab", changed) == 0 && s.entities.size() == 5 && roundTrips(s));
    CHECK(revertOverride(s, 2, "removed:3", changed) && s.entities.size() == 6 && s.entities.back().parent == 2 && s.entities.back().prefab.item == 3);
    // ... or applied: the prefab loses it as well
    s.entities.pop_back();
    s.entities[1].overrides.push_back("removed:3");
    CHECK(applyOverride(s, 2, "removed:3", changed, lib) && changed.entities.size() == 2 && s.entities[1].overrides.empty());
    updateFromPrefab(s, "prefabs/lamp.prefab", changed);
    CHECK(s.entities.size() == 4);
    CHECK(removedMarks(Scene{}, {light}, lib).empty()); // the whole instance is gone

    // A whole instance with an object added to it
    Entity& flower = s.add("decoration", "Flower");
    flower.parent = 2;
    s.find(1)->color = 0xFF0000FF;
    s.find(1)->overrides = {"color"};
    CHECK((addedTo(s, *s.find(1)) == std::vector<u32>{flower.id}));
    const u32 flowerId = flower.id;
    applyInstance(s, *s.find(1), changed, lib);
    CHECK(changed.entities.size() == 3 && changed.entities[2].name == "Flower" && changed.entities[2].parent == 2 && changed.entities[0].color == 0xFF0000FF);
    CHECK(s.find(flowerId)->prefab.item == changed.entities[2].id && s.find(flowerId)->prefab.instance == 1);
    CHECK(updateFromPrefab(s, "prefabs/lamp.prefab", changed) == 2 && s.entities.size() == 6); // the other one: the color, the flower
}

void testNested() {
    makeLamp();
    // A gate with two lamps, one of them brighter; and a red variant of the lamp
    Scene s;
    Entity& gate = s.add("solid", "Gate");
    const u32 gateId = gate.id;
    for (const f32 x : {-2.0f, 2.0f}) {
        const std::vector<u32> roots = place(s, "prefabs/lamp.prefab", {x, 0, 0});
        s.find(roots[0])->parent = gateId;
    }
    s.entities.back().setField("intensity", "9");
    s.entities.back().overrides = {"field:intensity"};
    g_files["prefabs/gate.prefab"] = writePrefab(s, {gateId});
    Scene v;
    const u32 red = place(v, "prefabs/lamp.prefab", {3, 0, 0})[0];
    v.find(red)->color = 0xFF0000FF;
    v.find(red)->overrides = {"color"};
    g_files["prefabs/red_lamp.prefab"] = writePrefab(v, {red});

    PrefabLibrary lib = library();
    CHECK(lib.variantOf("prefabs/red_lamp.prefab") == "prefabs/lamp.prefab" && lib.variantOf("prefabs/gate.prefab").empty() && lib.variantOf("prefabs/lamp.prefab").empty());
    CHECK((lib.uses("prefabs/gate.prefab") == std::vector<std::string>{"prefabs/lamp.prefab"}) && !lib.stale("prefabs/gate.prefab"));

    Scene scene;
    place(scene, "prefabs/gate.prefab", {0, 0, 0});
    place(scene, "prefabs/red_lamp.prefab", {0, 0, 9});
    CHECK(scene.entities.size() == 10 && scene.entities[1].prefab.file == "prefabs/gate.prefab" && scene.entities[1].overrides.empty());

    // The lamp changes: the gate, the variant and through them the scene follow, except where they say otherwise
    edit("prefabs/lamp.prefab", [](Scene& p) {
        p.entities[0].color = 0xFF00FF00;
        p.entities[2].setField("intensity", "4");
    });
    lib = library();
    CHECK(lib.stale("prefabs/gate.prefab") && lib.stale("prefabs/red_lamp.prefab") && !lib.stale("prefabs/lamp.prefab"));
    CHECK(updateScene(scene, lib) > 0);
    CHECK(scene.entities[1].color == 0xFF00FF00 && scene.entities[3].field("intensity") == "4" && scene.entities[6].field("intensity") == "9");
    CHECK(scene.entities[7].color == 0xFF0000FF && scene.entities[9].field("intensity") == "4");

    // An override of the scene applied to the variant becomes the variant's own override; back at the lamp's value it is none
    Scene redPrefab = *lib.get("prefabs/red_lamp.prefab");
    scene.entities[9].setField("range", "20");
    scene.entities[9].overrides = {"field:range"};
    CHECK(applyOverride(scene, 10, "field:range", redPrefab, lib) && redPrefab.entities[2].field("range") == "20" && redPrefab.entities[2].hasOverride("field:range"));
    scene.entities[9].setField("range", "6");
    scene.entities[9].overrides = {"field:range"};
    CHECK(applyOverride(scene, 10, "field:range", redPrefab, lib) && !redPrefab.entities[2].hasOverride("field:range"));

    // A prefab that holds itself ends with a message, a missing one as well
    Scene loop;
    place(loop, "prefabs/gate.prefab", {0, 0, 0});
    g_files["prefabs/lamp.prefab"] = writePrefab(loop, {loop.entities[0].id});
    lib = library();
    CHECK(lib.get("prefabs/gate.prefab") != nullptr);
    CHECK(!lib.error("prefabs/lamp.prefab").empty());
    std::vector<std::string> problems;
    Scene lost;
    lost.add("solid", "Lost").prefab = {1, 1, "prefabs/none.prefab"};
    CHECK(updateScene(lost, lib, &problems) == 0 && problems.size() == 1 && lost.entities.size() == 1);
}

void testCopies() {
    makeLamp();
    Scene s;
    place(s, "prefabs/lamp.prefab", {0, 0, 0});
    // A copy of the whole instance is an instance; a part of it is plain objects
    const std::vector<Entity> whole = copyOut(s, {1});
    CHECK(whole.size() == 3 && whole[2].prefab.instance == 1 && whole[2].prefab.item == 3);
    const std::vector<Entity> part = copyOut(s, {2});
    CHECK(part.size() == 2 && !part[0].prefab && !part[1].prefab);
    // An instance number isn't given to a new object, even when the object that had it is gone
    Scene t;
    t.add("solid", "x").prefab = {40, 1, "prefabs/lamp.prefab"};
    Scene back;
    std::string error;
    CHECK(readScene(writeScene(t), back, error, nullptr) && back.nextId == 41);
    // A link that can't be read costs the link, not the scene
    std::vector<std::string> warnings;
    std::string text = writeScene(t);
    text.replace(text.find("prefab 40 1"), 11, "prefab x y ");
    CHECK(readScene(text, back, error, &warnings) && !back.entities[0].prefab && warnings.size() == 1);
}

// What --write says about a scene's or prefab's new text
void testWriteFindings() {
    const std::string project = "write_check_project", scene = "scenes/a.scene", lamp = "prefabs/lamp.prefab";
    std::error_code ec;
    std::filesystem::remove_all(project, ec);
    makeLamp();
    CHECK(mkcontract::writeFile(project + "/assets/" + lamp, g_files[lamp]) && mkcontract::writeFile(project + "/assets/models/box.glb", "x"));
    const auto has = [&](const std::string& file, const std::string& text, const char* what, bool error, int line = 0) {
        for (const mkcontract::Finding& f : writeFindings(project, file, text))
            if (f.error == error && f.text.find(what) != std::string::npos && (!line || f.line == line)) return true;
        return false;
    };
    const auto with = [](std::string text, const std::string& from, const std::string& to) {
        CHECK(text.find(from) != std::string::npos);
        return text.replace(text.find(from), from.size(), to);
    };
    Scene s;
    place(s, lamp, {1, 0, 0});
    s.add("solid", "Box").model = "models/box.glb";
    const std::string good = writeScene(s);
    CHECK(writeFindings(project, scene, good).empty() && writeFindings(project, lamp, g_files[lamp]).empty());
    CHECK(has(scene, with(good, "name Box", "nmae Box"), "nmae", true));
    CHECK(has(scene, "@format scene 6\nfog 1 2\n", "fog", true, 2));
    CHECK(has(scene, with(good, "id 4", "id 3"), "the id 3", true));
    CHECK(has(scene, with(good, "models/box.glb", "models/bux.glb"), "models/bux.glb", false));
    CHECK(mkcontract::writeFile(project + "/modules/pack/assets/models/box.glb", "x") && writeFindings(project, scene, with(good, "models/box.glb", "modules/pack/models/box.glb")).empty());
    CHECK(has(scene, with(good, "field intensity 3", "field intensity 5"), "no override line", true));
    CHECK(has(scene, with(good, "prefabs/lamp.prefab", "prefabs/lump.prefab"), "lump.prefab", true));
    CHECK(has(lamp, "@format scene 6\n", "not a prefab", true));
    Scene self;
    place(self, lamp, {0, 0, 0});
    CHECK(!writeFindings(project, lamp, writePrefab(self.entities)).empty()); // it would hold itself
    CHECK(mkcontract::writeFile(project + "/build/editor/kinds.txt", "@format object-kinds 1\nkind solid\nkind decoration\nkind point_light\n"));
    CHECK(has(scene, with(good, "kind solid", "kind sloid"), "sloid", false));
    // The `material` field: "<model file>.glb#<name>" on any kind, and its file has to be there
    std::string name;
    CHECK(materialFile("models/paint.glb#red #2", &name) == "models/paint.glb" && name == "red #2" && materialFile("wood").empty());
    Scene painted = s;
    painted.entities.back().setField("material", "models/box.glb#red");
    painted.entities.back().setField("anim", "idle");
    CHECK(!has(scene, writeScene(painted), "material", false) && !has(scene, writeScene(painted), "has no field anim", false));
    painted.entities.back().setField("material", "models/none.glb#red");
    CHECK(has(scene, writeScene(painted), "models/none.glb", false));
    painted.entities.back().setField("material", "red");
    CHECK(has(scene, writeScene(painted), "<material name>", false));
    std::filesystem::remove_all(project, ec);
}

} // namespace

int main() {
    testUpdate();
    testOverrides();
    testNested();
    testCopies();
    testWriteFindings();
    std::printf(g_failures ? "FAILED (%d)\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
