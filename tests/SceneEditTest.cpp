// The edit API (tool/SceneEdit.h) without a window: every kind of change goes through it, the check (recorded ops replayed on the scene text of
// the last check == the scene) must see no mismatch, and undoing all steps must give back the first scene byte for byte, redoing all the last.
//   mkrender_sceneedit_test   PASS or FAILED at the end
#include "AssetOps.h"
#include "PaintedFiles.h"
#include "SceneEdit.h"

#include <mkcontract/CoeditSession.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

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

const char* const kStart =
    "# MealKit scene\n@format scene 6\n\n"
    "sun 0.4 0.8 0.3\nsunColor 1 0.95 0.85\nsky 0.18 0.36 0.85\ngroundColor 0.2 0.17 0.14\nfog 0.55 0.7 0.95 0.003\n"
    "post toneMapping true\npost neutral false\npost punchy true\npost exposure 0\npost lut \npost bloomIntensity 0.25\npost bloomThreshold 1\npost bloomTint 1 1 1\n"
    "post vignette 0\npost vignetteSmoothness 0.5\npost grain 0\npost chromaticAberration 0\npost heightFogDensity 0\npost heightFogBase 0\n"
    "post heightFogFalloff 0.5\npost heightFogMaxOpacity 0.92\n"
    "\nentity\nid 1\nname Floor\nkind solid\nposition 0 0 0\nrotation 0 0 0 1\nscale 10 1 10\ncolor FFC8C8C8\nflags 0\nend\n"
    "\nentity\nid 2\nname Crate\nkind solid\nparent 1\nfolder Props\nposition 1 2 3\nrotation 0 0 0 1\nscale 1 1 1\nmodel crate.glb\ncolor FFFFFFFF\nflags 0\nfield mass 2\nend\n"
    "\nentity\nid 3\nname Lamp\nkind point_light\nparent 2\nposition 0 4 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nfield range 8\nfield intensity 3\nend\n"
    "\nentity\nid 7\nname Map\nkind tilemap\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nfield width 4\nfield height 2\nfield cells . . 1 .  . 2 . .\nend\n";

Scene startScene() {
    Scene scene;
    std::string error;
    if (!readScene(kStart, scene, error, nullptr)) std::printf("start scene: %s\n", error.c_str());
    return scene;
}

struct Bench {
    Scene scene = startScene();
    SceneEdit edit{scene, 100000}; // every step is kept (the app keeps 200)
    std::vector<std::string> states{writeScene(scene)}; // the scene text after each committed step, the first one at index 0
    std::vector<std::string> reports;

    Bench() {
        edit.report = [this](const std::string& text) {
            reports.push_back(text);
            std::printf("%s", text.c_str());
        };
        edit.setCheck(true);
    }
    // The end of a frame: check, then close the step
    void frameEnd() {
        edit.verify();
        if (edit.hasPending()) {
            edit.commit();
            states.push_back(writeScene(scene));
        }
    }
    void undoAll() {
        for (size_t k = states.size() - 1; k > 0; --k) {
            CHECK(edit.step(true, nullptr));
            if (writeScene(scene) != states[k - 1]) {
                CHECK(false && "undo step does not restore the state before it");
                std::printf("  undo of step %zu\n", k);
                return;
            }
        }
        CHECK(!edit.step(true, nullptr));
    }
    void redoAll() {
        for (size_t k = 1; k < states.size(); ++k) {
            CHECK(edit.step(false, nullptr));
            if (writeScene(scene) != states[k]) {
                CHECK(false && "redo step does not give the state after it");
                std::printf("  redo of step %zu\n", k);
                return;
            }
        }
        CHECK(!edit.step(false, nullptr));
    }
    bool clean() const { return edit.mismatches() == 0 && reports.empty(); }
};

// Every line kind of an object and of the environment, once, through the widget path (a copy, then update)
// What the History panel calls the steps
void testStepNames() {
    Bench b;
    const auto last = [&] { return b.edit.stepNames().back(); };
    const std::string name = b.scene.find(2)->name;
    for (int i = 1; i <= 3; ++i) b.edit.setTransform(2, {{static_cast<f32>(i), 0, 0}, b.scene.find(2)->rotation, b.scene.find(2)->scale}); // a drag
    b.edit.commit();
    CHECK(last().rfind(name + ": position ", 0) == 0 && last().find(" → 3 0 0") != std::string::npos);
    b.edit.setField(2, "mass", "3.5");
    b.edit.commit();
    b.edit.setField(2, "mass", "4");
    b.edit.commit();
    CHECK(last() == name + ": mass 3.5 → 4");
    Entity lamp;
    lamp.name = "Lamp", lamp.kind = "decoration";
    const u32 id = b.edit.create(lamp);
    b.edit.commit();
    CHECK(last() == "+ Lamp" && b.edit.stepsDone() == 4);
    b.edit.remove(id);
    b.edit.commit();
    CHECK(last() == "- Lamp");
    int brush = -1;
    CHECK(b.edit.step(true, &brush) && b.edit.stepsDone() == 4 && b.edit.stepNames().size() == 5 && last() == "- Lamp");
    b.edit.pushBrush(0, "terrain/hills.r16");
    CHECK(last() == "terrain/hills.r16" && b.edit.stepNames().size() == 5);
}

void testEveryKindOfChange() {
    Bench b;
    const std::string first = b.states.front();
    const auto change = [&](u32 id, auto&& mutate) {
        const Entity base = *b.scene.find(id);
        Entity e = base;
        mutate(e);
        b.edit.update(base, e);
        b.frameEnd();
    };
    change(2, [](Entity& e) { e.name = "Crate 2"; });
    change(2, [](Entity& e) { e.kind = "decoration"; });
    change(2, [](Entity& e) { e.position = {4, 5, 6}; });
    change(2, [](Entity& e) { e.rotation = normalizeQuat({0.1f, 0.2f, 0.3f, 0.9f}); });
    change(2, [](Entity& e) { e.scale = {2, 2, 0.5f}; });
    change(2, [](Entity& e) { e.model.clear(); });
    change(2, [](Entity& e) { e.model = "other/model.glb"; });
    change(2, [](Entity& e) { e.color = 0x80112233; });
    change(2, [](Entity& e) { e.flags = 5; });
    change(2, [](Entity& e) { e.folder.clear(); });
    change(2, [](Entity& e) { e.folder = "Props/Boxes"; });
    change(2, [](Entity& e) { e.setField("mass", "3.5"); });
    change(2, [](Entity& e) { e.setField("tag", ""); });  // a new field with an empty value
    change(2, [](Entity& e) { e.setField("a.b[2]", "x y z"); });
    change(2, [](Entity& e) { e.fields.erase(e.fields.begin()); }); // mass removed
    change(2, [](Entity& e) { e.name = "A"; e.position.x = 9; e.color = 1; e.setField("zz", "1"); }); // several lines in one step
    change(7, [](Entity& e) { e.setField("cells", ". . . .  . . . ."); });
    // The hierarchy
    b.edit.setParent(3, 0);
    b.frameEnd();
    b.edit.setParent(3, 1);
    b.edit.setFolder(3, {});
    change(3, [](Entity& e) { e.layer = "Set dressing", e.prefab = {3, 1, "prefabs/my lamp.prefab"}, e.overrides = {"position"}; });
    b.edit.setOverride(3, "field:range", true);
    b.edit.setOverride(3, "position", false);
    b.frameEnd();
    CHECK(b.scene.find(3)->overrides == std::vector<std::string>{"field:range"} && b.scene.find(3)->prefab.file == "prefabs/my lamp.prefab");
    b.edit.setTransform(3, {{1, 1, 1}, {}, {1, 1, 1}});
    b.frameEnd();
    b.edit.move(7, 1); // the tilemap to the front
    b.frameEnd();
    b.edit.move(1, 0); // the floor to the end
    b.frameEnd();
    // Environment
    const auto env = [&](auto&& mutate) {
        const Environment base = b.scene.environment;
        Environment e = base;
        mutate(e);
        b.edit.update(base, e);
        b.frameEnd();
    };
    env([](Environment& e) { e.sunDirection = {0.1f, 0.9f, 0.2f}; });
    env([](Environment& e) { e.sunColor = {2, 2, 2}; e.skyColor = {0.5f, 0.5f, 1}; e.groundColor = {0.1f, 0.1f, 0.1f}; });
    env([](Environment& e) { e.fogColor = {0.7f, 0.7f, 0.7f}; e.fogDensity = 0.01f; });
    env([](Environment& e) { e.hdri = "textures/sky.hdr"; e.hdriIntensity = 2; e.hdriRotation = 45; });
    env([](Environment& e) { e.hdriRotation = 90; });
    env([](Environment& e) { e.hdri.clear(); });
    env([](Environment& e) { e.setPost("exposure", "1.5"); e.setPost("lut", "lut/warm.cube"); e.setPost("toneMapping", "false"); });
    // Creating and deleting
    Entity added;
    added.name = "Added";
    added.kind = "solid";
    added.position = {1, 2, 3};
    added.fields = {{"k", "v"}};
    const u32 newId = b.edit.create(added);
    CHECK(newId == 8); // after the highest id of the file
    b.frameEnd();
    Entity child = added;
    child.name = "Child";
    const u32 childId = b.edit.create(child, 2); // in front of the crate
    b.edit.setParent(childId, newId);
    b.frameEnd();
    b.edit.removeSubtree(1); // the floor with the crate, the lamp (now under the floor) and the child's parent chain stays
    b.frameEnd();
    b.edit.remove(newId); // its child goes to the top level
    b.frameEnd();
    CHECK(b.clean());
    CHECK(b.edit.opsRecorded() > 40);
    b.undoAll();
    CHECK(writeScene(b.scene) == first);
    b.redoAll();
    CHECK(writeScene(b.scene) == b.states.back());
    b.undoAll();
    CHECK(writeScene(b.scene) == first);
}

// A drag: the same line changes every frame, one step, and undo goes back to where it started
void testDragIsOneStep() {
    Bench b;
    for (int i = 1; i <= 30; ++i) {
        const Entity base = *b.scene.find(2);
        Entity e = base;
        e.position.x = static_cast<f32>(i) * 0.25f;
        b.edit.update(base, e);
        b.edit.verify(); // every frame, while the mouse is still down
    }
    CHECK(b.states.size() == 1 && b.edit.hasPending());
    b.frameEnd();
    CHECK(b.states.size() == 2);
    CHECK(b.scene.find(2)->position.x == 7.5f);
    CHECK(b.edit.step(true, nullptr) && b.scene.find(2)->position.x == 1.0f && !b.edit.canStep(true));
    CHECK(b.edit.step(false, nullptr) && b.scene.find(2)->position.x == 7.5f);
    CHECK(b.clean());
    // Putting a value back where it was records nothing
    const Entity base = *b.scene.find(2);
    b.edit.update(base, base);
    CHECK(!b.edit.hasPending());
}

// Something else changed the same object in the same frame: update() keeps its change and only writes what the widget changed
void testUpdateKeepsOtherChanges() {
    Bench b;
    const Entity base = *b.scene.find(2);
    Entity e = base;
    e.name = "Renamed";
    b.edit.setTransform(2, {{9, 9, 9}, {}, {1, 1, 1}}); // the gizmo, earlier in the frame
    b.edit.update(base, e);                              // the inspector's copy still has the old position
    b.frameEnd();
    CHECK(b.scene.find(2)->name == "Renamed" && b.scene.find(2)->position.x == 9.0f);
    CHECK(b.clean());
}

// A change past the API is found, with the object and the line
void testMismatchIsReported() {
    Bench b;
    b.edit.setField(2, "mass", "9");
    b.frameEnd();
    CHECK(b.clean());
    b.scene.find(3)->position = {7, 7, 7}; // a widget editing the scene directly
    b.edit.verify();
    CHECK(b.edit.mismatches() == 1 && b.reports.size() == 1);
    CHECK(!b.reports.empty() && b.reports[0].find("entity 3 position") != std::string::npos);
    b.edit.verify(); // it trusts the scene again: one report per change
    CHECK(b.edit.mismatches() == 1);
    b.reports.clear();
    b.scene.entities.pop_back(); // a deleted object
    b.edit.verify();
    CHECK(b.edit.mismatches() == 2 && !b.reports.empty() && b.reports[0].find("entity 7: only in the first") != std::string::npos);
}

// The whole scene replaced as ops (recovering an autosave) can be undone
void testReplace() {
    Bench b;
    Scene other;
    std::string error;
    CHECK(readScene("@format scene 6\n\nsun 1 0 0\nsunColor 1 1 1\nsky 0 0 1\ngroundColor 0 0 0\nfog 1 1 1 0\n"
                    "\nentity\nid 4\nname Z\nkind solid\nposition 1 1 1\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nend\n"
                    "\nentity\nid 5\nname Y\nkind solid\nparent 4\nposition 2 2 2\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nend\n",
                    other, error, nullptr));
    b.edit.replace(other);
    b.frameEnd();
    CHECK(b.scene.entities.size() == 2 && b.scene.find(5)->parent == 4 && b.scene.environment.sunDirection.x == 1.0f);
    CHECK(b.clean());
    b.undoAll();
    CHECK(writeScene(b.scene) == b.states.front());
    b.redoAll();
    CHECK(b.scene.entities.size() == 2);
}

// One random change of any kind through the edit API. Random numbers are drawn one statement at a time: the order in which a call's arguments are worked
// out is the compiler's, and a seed has to mean the same changes everywhere
void randomEdit(SceneEdit& edit, Scene& scene, std::mt19937& rng, int i) {
    const auto pick = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    const auto number = [&]() { return static_cast<f32>(static_cast<int>(rng() % 200) - 100) / 8.0f; };
    const auto someId = [&]() -> u32 { return scene.entities.empty() ? 0 : scene.entities[pick(scene.entities.size())].id; };
    const char* const keys[] = {"mass", "range", "tag", "a.b", "cells", "image"};
        const u32 id = someId();
        switch (pick(15)) {
        case 0: // widget path: several lines of one object
            if (id) {
                const Entity base = *scene.find(id);
                Entity e = base;
                e.position = {number(), number(), number()};
                if (pick(2)) e.name = "n" + std::to_string(rng() % 50);
                if (pick(3) == 0) e.color = static_cast<u32>(rng());
                if (pick(3) == 0) e.flags = static_cast<u32>(rng() % 8);
                if (pick(3) == 0) e.model = pick(2) ? "m/" + std::to_string(rng() % 5) + ".glb" : std::string();
                edit.update(base, e);
            }
            break;
        case 1:
            if (id) {
                const char* key = keys[pick(6)];
                edit.setField(id, key, pick(4) ? std::to_string(number()) : std::string());
            }
            break;
        case 2: if (id) edit.removeField(id, keys[pick(6)]); break;
        case 3: if (id) edit.setTransform(id, {{number(), number(), number()}, normalizeQuat({number(), 1, number(), 2}), {1 + number() * 0.1f, 1, 1}}); break;
        case 4: { // a parent that is not itself or below it, or none
            const u32 parent = pick(3) ? someId() : 0;
            if (id && (!parent || !isDescendant(scene, parent, id))) edit.setParent(id, parent);
            break;
        }
        case 5: { // the lines only the editor uses
            const std::string some = pick(2) ? "F" + std::to_string(rng() % 3) : std::string();
            if (!id) break;
            const size_t line = pick(4);
            if (line == 0) edit.setFolder(id, some);
            else if (line == 1) edit.setLayer(id, some);
            else {
                const char* const names[] = {"position", "field:mass", "color"};
                edit.setOverride(id, names[pick(3)], !some.empty());
            }
            break;
        }
        case 6: { // create, sometimes under another object and in front of another
            Entity e;
            e.name = "new" + std::to_string(i);
            e.kind = pick(2) ? "solid" : "decoration";
            e.position = {number(), 0, number()};
            if (pick(2)) e.fields = {{"mass", "1"}, {"tag", ""}};
            const u32 made = edit.create(e, pick(3) ? 0 : someId());
            if (made && id && pick(2)) edit.setParent(made, id);
            break;
        }
        case 7: if (id && scene.entities.size() > 3) edit.removeSubtree(id); break;
        case 8: if (id && scene.entities.size() > 3) edit.remove(id); break;
        case 9: if (id) edit.move(id, pick(3) ? someId() : 0); break;
        case 14: { // a list in a field: one cell or one point changed, added or removed
            if (!id) break;
            const bool cells = pick(2);
            const std::string key = cells ? "cells" : "points";
            const char sep = cells ? ' ' : ';';
            std::vector<std::string> items = mkcontract::coedit::splitList(scene.find(id)->field(key), sep);
            const int first = static_cast<int>(rng() % 20), second = static_cast<int>(rng() % 20);
            const std::string item = cells ? std::to_string(first % 9 - 1) : std::string(items.empty() ? "" : " ") + std::to_string(first) + " 0 " + std::to_string(second);
            const size_t n = pick(4);
            if (items.empty() || n == 0) items.insert(items.begin() + static_cast<std::ptrdiff_t>(pick(items.size() + 1)), item);
            else if (n == 1 && items.size() > 1) items.erase(items.begin() + static_cast<std::ptrdiff_t>(pick(items.size())));
            else items[pick(items.size())] = item;
            edit.setList(id, key, sep, mkcontract::coedit::joinList(items, sep));
            break;
        }
        case 10: {
            const Environment base = scene.environment;
            Environment e = base;
            e.sunDirection = {number(), 1, number()};
            if (pick(2)) e.fogDensity = static_cast<f32>(rng() % 10) / 100.0f;
            if (pick(3) == 0) e.hdri = pick(2) ? "textures/s" + std::to_string(rng() % 3) + ".hdr" : std::string();
            if (pick(2)) e.hdriRotation = number();
            if (pick(2)) e.setPost("exposure", std::to_string(number()));
            if (pick(4) == 0) e.setPost("lut", pick(2) ? "lut/a.cube" : "");
            edit.update(base, e);
            break;
        }
        case 11: // a drag: the same line many times
            if (id)
                for (int k = 0; k < 5; ++k) edit.setTransform(id, {{number(), 0, 0}, {}, {1, 1, 1}});
            break;
        case 12: { // duplicate of a group the way the app does it
            if (!id) break;
            std::vector<Entity> copies;
            const std::vector<u32> olds = subtree(scene, id);
            const std::vector<u32> fresh = edit.reserveIds(olds.size());
            std::vector<std::pair<u32, u32>> remap;
            for (size_t k = 0; k < olds.size(); ++k) remap.emplace_back(olds[k], fresh[k]);
            for (const auto& [old, fresh] : remap) {
                Entity e = *scene.find(old);
                e.id = fresh;
                if (old != id)
                    for (const auto& [from, to] : remap)
                        if (from == e.parent) e.parent = to;
                copies.push_back(std::move(e));
            }
            std::vector<u32> wanted;
            for (Entity& e : copies) {
                wanted.push_back(e.parent);
                e.parent = 0;
            }
            std::vector<u32> made;
            for (const Entity& e : copies) made.push_back(edit.create(e));
            for (size_t k = 0; k < made.size(); ++k)
                if (made[k] && wanted[k]) edit.setParent(made[k], wanted[k]);
            break;
        }
        default: break; // nothing this frame
        }
}

// The lines that repeat, taken away in the middle: undo puts them back in their place, here and for the others of a co-edit session
void testOverridesKeepTheirPlace() {
    Bench b;
    b.edit.setSession(true);
    std::vector<mkcontract::coedit::Op> sent;
    for (const char* name : {"position", "field:mass", "color"}) b.edit.setOverride(2, name, true);
    b.frameEnd();
    mkcontract::coedit::Doc others;
    std::string error;
    CHECK(others.parse(writeScene(b.scene), error));
    for (const char* name : {"position", "field:mass", "color"}) {
        const std::string before = writeScene(b.scene);
        b.edit.onLocalOp = [&](uint32_t, const mkcontract::coedit::Op& op) { sent.push_back(op); };
        b.edit.setOverride(2, name, false);
        b.frameEnd();
        CHECK(writeScene(b.scene) != before);
        CHECK(b.edit.step(true, nullptr));
        CHECK(writeScene(b.scene) == before);
        for (const auto& op : sent) CHECK(others.apply(op));
        CHECK(others.text() == before);
        sent.clear();
    }
    CHECK(b.clean());
}

// Random changes of every kind, 2000 of them in steps of 1 to 4: no mismatch, and every undo and redo step gives the recorded text
void testRandom(unsigned seed) {
    Bench b;
    std::mt19937 rng(seed);
    const auto pick = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    for (int i = 0; i < 2000; ++i) {
        randomEdit(b.edit, b.scene, rng, i);
        b.edit.verify();
        if (pick(3) == 0) b.frameEnd();
    }
    b.frameEnd();
    CHECK(b.clean());
    CHECK(b.states.size() > 100);
    const std::string last = writeScene(b.scene);
    b.undoAll();
    CHECK(writeScene(b.scene) == b.states.front());
    b.redoAll();
    CHECK(writeScene(b.scene) == last);
    // The file the scene writes reads back the same
    Scene again;
    std::string error;
    CHECK(readScene(last, again, error, nullptr) && writeScene(again) == last);
}

// What the check costs a frame on a big scene (design note risk R1): printed, not asserted
void testCost() {
    Scene big;
    for (int i = 0; i < 5000; ++i) {
        Entity& e = big.add("solid", "Object " + std::to_string(i));
        e.position = {static_cast<f32>(i % 100), 0, static_cast<f32>(i / 100)};
        e.fields = {{"mass", "1"}, {"tag", "t"}};
    }
    SceneEdit edit(big);
    edit.setCheck(true);
    const auto start = std::chrono::steady_clock::now();
    const int frames = 20;
    for (int i = 0; i < frames; ++i) {
        edit.setField(1 + static_cast<u32>(i), "mass", std::to_string(i + 2));
        edit.verify();
        edit.commit();
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
    std::printf("  check on 5000 objects: %.2f ms per frame with one change (mismatches %zu)\n", ms, edit.mismatches());
    CHECK(edit.mismatches() == 0);
}

// Two editors and the ordering server: random changes (with undo and redo) from both, deliveries in random order. Every editor applies
// the server's order with its own unconfirmed changes put on top: in the end the scene text is the same everywhere, and it is the server's
std::string g_scratch;

struct Peer {
    uint32_t id;
    uint32_t transport; // the connection number: a new one after every reconnect
    uint32_t me = 0;    // the number in the session (the server's answer to hello)
    uint64_t lastSeq = 0;
    bool online = true, resuming = false;
    size_t reconnects = 0;
    size_t delivered = 0;
    Scene scene = startScene();
    SceneEdit edit{scene, 100000};
    Heightmap hm = flatHeightmap(17, 1000); // brush data: the same start everywhere
    Splatmap sp = flatSplatmap(17);
    std::vector<ScatterInstance> sc;
    mkcontract::coedit::IdPool ids;
    std::deque<std::string> inbox;
    size_t conflicts = 0;
    std::vector<std::string> trace; // everything about object 8
    std::deque<std::string> recent; // the last server messages (for a report)
    mkcontract::coedit::Doc confirmed; // the server's ops in its order: the scene must always be this plus my unconfirmed ops
    Peer(uint32_t number) : id(number), transport(number) {}
};

bool g_reportedDivergence = false;
u32 g_traceId = std::getenv("TRACE_ID") ? static_cast<u32>(std::atoi(std::getenv("TRACE_ID"))) : 8;

// A brush update of one peer: a rectangle of samples, scatter added or erased
void randomAsset(Peer& p, std::mt19937& rng) {
    using namespace mkrender::tool::assetops;
    const auto pick = [&](u32 n) { return static_cast<u32>(rng() % n); };
    Op op;
    op.type = OpType::Asset;
    op.key = "terrain/t.png";
    const u32 kind = pick(6);
    if (kind <= 1) {
        const u32 x0 = pick(13), z0 = pick(13), w = 1 + pick(4), h = 1 + pick(4);
        std::string v = "17 " + std::to_string(x0) + " " + std::to_string(z0) + " " + std::to_string(w) + " " + std::to_string(h) + " ";
        const char* hex = "0123456789abcdef";
        for (u32 i = 0; i < w * h * (kind == 0 ? 4u : 8u); ++i) v += hex[pick(16)];
        op.how = kind == 0 ? "h" : "s";
        op.value = v;
    } else if (kind <= 3) {
        std::vector<ScatterInstance> add(1 + pick(4));
        for (ScatterInstance& s : add) s = {{static_cast<f32>(pick(100)) * 0.37f, 0.5f, static_cast<f32>(pick(100)) * 0.41f}, static_cast<f32>(pick(63)) * 0.1f, 0.8f + static_cast<f32>(pick(5)) * 0.1f};
        op.how = "a";
        op.value = itemsText(add, 0);
    } else if (kind == 4) {
        op.how = "e";
        const u32 x = pick(37), z = pick(41), size = 2 + pick(8);
        op.value = std::to_string(x) + " " + std::to_string(z) + " " + std::to_string(size);
    } else {
        if (pick(8) != 0) return;
        op.how = "c";
    }
    p.edit.applyOpen(op);
}

void testSession(unsigned seed, int iterations = 3000, int deliverEvery = 6, int reconnectEvery = 0) {
    using namespace mkcontract::coedit;
    g_reportedDivergence = false;
    Server server(kStart, "h");
    Peer a(1), b(2);
    const bool flaky = reconnectEvery > 0;
    a.confirmed.parse(kStart, g_scratch);
    b.confirmed.parse(kStart, g_scratch);
    const auto route = [&](const std::vector<Server::Out>& out) {
        for (const Server::Out& o : out) {
            if (o.peer == a.transport) a.inbox.push_back(o.line);
            else if (o.peer == b.transport) b.inbox.push_back(o.line);
        }
    };
    for (Peer* p : {&a, &b}) {
        p->edit.setSession(true);
        p->edit.setCheck(true);
        p->edit.assetSink = [p](const Op& op, Op* inv, bool apply) { // what App::assetOp does, on this peer's data
            using namespace mkrender::tool::assetops;
            Inverse back;
            bool changed = false, ok = false;
            SampleRect touched;
            const char how = op.how.size() == 1 ? op.how[0] : 0;
            if (how == 'h') ok = applyHeight(p->hm, op.value, apply, &touched, &changed, inv ? &back : nullptr);
            else if (how == 's') ok = applySplat(p->sp, op.value, apply, &touched, &changed, inv ? &back : nullptr);
            else if (apply) ok = applyScatter(p->sc, how, op.value, true, &changed, inv ? &back : nullptr);
            else {
                std::vector<ScatterInstance> copy = p->sc;
                ok = applyScatter(copy, how, op.value, false, &changed, &back);
            }
            if (!ok || (inv && !apply && !changed)) return false;
            if (inv && back.how) {
                *inv = op;
                inv->how = std::string(1, back.how);
                inv->value = back.value;
            }
            return true;
        };
        p->edit.report = [](const std::string& text) { std::printf("%s", text.c_str()); };
        p->edit.onConflict = [p](const std::string&) { ++p->conflicts; };
        p->edit.allocateId = [p, &route, &server] {
            const u32 id = p->ids.take();
            if (p->ids.left() < 100 && p->online && !p->resuming) route(server.receive(p->transport, idsLine()));
            return id;
        };
        p->edit.onLocalOp = [p, &route, &server](uint32_t cseq, const Op& op) {
            if (op.id == g_traceId) p->trace.push_back("local cseq " + std::to_string(cseq) + " " + opText(op).substr(0, 60));
            if (p->online && !p->resuming) route(server.receive(p->transport, opLine(cseq, op)));
        };
        route(server.receive(p->transport, helloLine("h", "peer", "", "c" + std::to_string(p->id))));
    }
    const auto deliver = [&](Peer& p) {
        const std::string line = p.inbox.front();
        p.inbox.pop_front();
        ServerEvent ev;
        std::string error;
        CHECK(parseServerLine(line, ev, error));
        if (ev.kind == ServerEvent::Kind::Welcome || ev.kind == ServerEvent::Kind::Ids) p.ids.add(ev.idStart, ev.idCount);
        if (ev.kind == ServerEvent::Kind::Welcome) p.me = ev.peer, p.lastSeq = ev.seq;
        if (ev.kind == ServerEvent::Kind::Reject) CHECK(false);
        if (ev.kind == ServerEvent::Kind::Resumed) {
            p.resuming = false;
            for (const auto& [cseq, op] : p.edit.unconfirmedWithNumbers()) route(server.receive(p.transport, opLine(cseq, op)));
        } else if (ev.kind == ServerEvent::Kind::Op) {
            p.lastSeq = ev.seq;
            p.confirmed.apply(ev.op);
            if (ev.op.id == g_traceId) p.trace.push_back("server seq " + std::to_string(ev.seq) + " from " + std::to_string(ev.peer) + " cseq " + std::to_string(ev.cseq) + " ok " + std::to_string(ev.ok) + " " + opText(ev.op).substr(0, 60));
            p.recent.push_back("seq " + std::to_string(ev.seq) + " from " + std::to_string(ev.peer) + " ok " + std::to_string(ev.ok) + " " + opText(ev.op).substr(0, 70) + " | unconf " + std::to_string(p.edit.unconfirmed()));
            if (p.recent.size() > 12) p.recent.pop_front();
            p.edit.remoteOp(ev.op, ev.peer == p.me, ev.cseq, ev.ok);
            if (++p.delivered % 4 != 0 && g_reportedDivergence == false && !std::getenv("SESSION_SMALL")) { p.edit.verify(); return; } // the full comparison costs the size of the scene: every 4th message
            Doc expected = p.confirmed;
            for (const Op& op : p.edit.unconfirmedOps()) expected.apply(op);
            if (expected.text() != writeScene(p.scene) && !g_reportedDivergence) {
                g_reportedDivergence = true;
                Doc mine;
                mine.parse(writeScene(p.scene), error);
                std::printf("  peer %u after server op %llu (%s, from %u, ok %d): scene vs confirmed+unconfirmed:\n%s", p.id,
                            static_cast<unsigned long long>(ev.seq), opText(ev.op).substr(0, 100).c_str(), ev.peer, ev.ok, mine.difference(expected).c_str());
                for (const std::string& t : p.trace) std::printf("    T %s\n", t.c_str());
                for (const std::string& r : p.recent) std::printf("    %s\n", r.c_str());
                for (const Op& op : p.edit.unconfirmedOps()) std::printf("    unconfirmed: %s\n", opText(op).substr(0, 90).c_str());
            }
        }
        p.edit.verify();
    };
    std::mt19937 rng(seed);
    const auto pick = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    for (int i = 0; i < iterations; ++i) {
        Peer& p = pick(2) ? a : b;
        if (flaky && pick(static_cast<size_t>(reconnectEvery)) == 0) {
            if (p.online) { // the connection breaks: what was on its way is lost
                p.online = false;
                p.inbox.clear();
                route(server.disconnect(p.transport));
            } else { // it comes back with a new connection, saying where it was
                p.transport += 10;
                p.online = true;
                p.resuming = true;
                ++p.reconnects;
                route(server.receive(p.transport, helloLine("h", "peer", "", "c" + std::to_string(p.id), static_cast<int64_t>(p.lastSeq))));
            }
        }
        switch (pick(static_cast<size_t>(deliverEvery))) {
        case 0:
        case 1:
            if (!p.inbox.empty()) deliver(p);
            break;
        case 2: p.edit.commit(); break;
        case 3: p.edit.step(pick(3) != 0, nullptr); break;
        default:
            if (pick(5) == 0) randomAsset(p, rng);
            else randomEdit(p.edit, p.scene, rng, i);
            break;
        }
        p.edit.verify();
    }
    for (Peer* p : {&a, &b}) {
        if (!p->online) { // everybody is back at the end
            p->transport += 10;
            p->online = true;
            p->resuming = true;
            route(server.receive(p->transport, helloLine("h", "peer", "", "c" + std::to_string(p->id), static_cast<int64_t>(p->lastSeq))));
        }
        while (!p->inbox.empty()) deliver(*p);
    }
    for (Peer* p : {&a, &b})
        while (!p->inbox.empty()) deliver(*p);
    const std::string serverText = server.doc().text();
    CHECK(a.edit.unconfirmed() == 0 && b.edit.unconfirmed() == 0);
    for (Peer* p : {&a, &b}) {
        const bool same = writeScene(p->scene) == serverText;
        CHECK(same);
        if (!same) {
            Doc mine;
            std::string error;
            mine.parse(writeScene(p->scene), error);
            std::printf("  peer %u differs from the server (peer | server):\n%s", p->id, mine.difference(server.doc()).c_str());
        }
    }
    CHECK(a.hm.samples == b.hm.samples);
    CHECK(a.sp.texels == b.sp.texels);
    CHECK(a.sc.size() == b.sc.size());
    bool sameScatter = a.sc.size() == b.sc.size();
    for (size_t k = 0; sameScatter && k < a.sc.size(); ++k)
        sameScatter = a.sc[k].position.x == b.sc[k].position.x && a.sc[k].position.z == b.sc[k].position.z && a.sc[k].scale == b.sc[k].scale;
    CHECK(sameScatter);
    CHECK(a.edit.mismatches() == 0 && b.edit.mismatches() == 0);
    CHECK(a.conflicts + b.conflicts > 0); // somebody lost a line now and then
    CHECK(server.seq() > static_cast<uint64_t>(iterations / 2));
    if (flaky) CHECK(a.reconnects + b.reconnects > 10);
    std::printf("  seed %u: %llu ops in the server's order, %llu dropped by the rules, %zu notices, %zu reconnects\n", seed, static_cast<unsigned long long>(server.seq()),
                static_cast<unsigned long long>(server.opsDropped()), a.conflicts + b.conflicts, a.reconnects + b.reconnects);
}

// The painted files of an autosave: what is written is read back byte for byte, and nothing unsaved leaves no folder
void testPaintedFiles() {
    namespace fs = std::filesystem;
    const fs::path dir = "painted_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::string folder = (dir / "arena.scene.painted").string();
    std::string error;
    std::vector<PaintedFile> back;
    CHECK(readPaintedFiles(folder, back, error) && back.empty()); // none yet

    Heightmap map = flatHeightmap(33, 1000);
    map.samples[40] = 54321;
    const std::vector<u8> png = encodeHeightmap(map);
    const std::vector<PaintedFile> files = {
        {PaintedFile::Kind::Heightmap, "terrain/my arena.png", std::string(png.begin(), png.end())},
        {PaintedFile::Kind::Splatmap, "terrain/splat.png", std::string("\x89PNG\0\r\n", 7)},
        {PaintedFile::Kind::Scatter, "terrain/\xEB\x82\x98\xEB\xAC\xB4.scatter", ""},
    };
    const auto same = [&](const std::vector<PaintedFile>& a, const std::vector<PaintedFile>& b) {
        bool ok = a.size() == b.size();
        for (size_t i = 0; ok && i < a.size(); ++i) ok = a[i].kind == b[i].kind && a[i].path == b[i].path && a[i].bytes == b[i].bytes;
        return ok;
    };
    CHECK(writePaintedFiles(folder, files, error) && error.empty());
    CHECK(readPaintedFiles(folder, back, error) && same(files, back));
    // Without the index (kept for a crash) the content says what a file is
    const std::vector<u8> splat = encodeSplatmap(flatSplatmap(32));
    CHECK(paintedKind(files[0].bytes) == PaintedFile::Kind::Heightmap);
    CHECK(paintedKind(std::string(splat.begin(), splat.end())) == PaintedFile::Kind::Splatmap);
    CHECK(paintedKind(scatterText({ScatterInstance{}})) == PaintedFile::Kind::Scatter && paintedKind("") == PaintedFile::Kind::Scatter);
    Heightmap again;
    CHECK(!back.empty() && decodeHeightmap(reinterpret_cast<const u8*>(back[0].bytes.data()), back[0].bytes.size(), again, error) &&
          again.samples == map.samples);

    // A later autosave replaces the folder, one that ended before the last step is still read
    const std::vector<PaintedFile> fewer = {files[0]};
    CHECK(writePaintedFiles(folder, fewer, error) && readPaintedFiles(folder, back, error) && same(fewer, back));
    fs::rename(folder, folder + ".tmp", ec);
    CHECK(readPaintedFiles(folder, back, error) && same(fewer, back));
    CHECK(writePaintedFiles(folder, {}, error) && !fs::exists(folder) && !fs::exists(folder + ".tmp"));
    CHECK(readPaintedFiles(folder, back, error) && back.empty());

    // A damaged folder is an error, not a silent loss
    CHECK(writePaintedFiles(folder, files, error));
    fs::remove(fs::path(folder) / "1", ec);
    CHECK(!readPaintedFiles(folder, back, error) && !error.empty() && back.empty());
    fs::remove_all(dir, ec);
}

// The scene becomes another one by its differences only: a new object in the middle of the list, one gone whose child stays, a value, the environment
void testBecome() {
    Scene scene;
    SceneEdit edit(scene);
    edit.setCheck(true);
    for (const char* name : {"A", "B", "C", "D"}) {
        Entity e;
        e.name = name;
        edit.create(e);
    }
    edit.setParent(4, 2);
    edit.commit();
    const std::string before = writeScene(scene);
    Scene next = scene;
    next.entities.erase(next.entities.begin() + 1); // B
    next.find(4)->parent = 1;
    next.find(1)->position.x = 5.0f;
    Entity added;
    added.id = 9;
    added.name = "New";
    added.parent = 3;
    next.entities.insert(next.entities.begin() + 1, added);
    next.environment.setPost("exposure", "1");
    const size_t ops = edit.opsRecorded();
    edit.become(next);
    edit.commit();
    CHECK(writeScene(scene) == writeScene(next));
    CHECK(edit.opsRecorded() - ops <= 6); // not the whole scene again
    CHECK(edit.verify() == 0);
    int brush = -1;
    CHECK(edit.step(true, &brush) && writeScene(scene) == before);
}

} // namespace

int main() {
    testBecome();
    testStepNames();
    std::printf("painted files\n");
    testPaintedFiles();
    std::printf("every kind of change\n");
    testEveryKindOfChange();
    std::printf("drag\n");
    testDragIsOneStep();
    testUpdateKeepsOtherChanges();
    testMismatchIsReported();
    testReplace();
    testOverridesKeepTheirPlace();
    testCost();
    for (unsigned seed : {1u, 2u, 3u, 4u, 5u}) {
        const auto t0 = std::chrono::steady_clock::now();
        std::printf("random %u", seed);
        testRandom(seed);
        std::printf(" (%.1f s)\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    if (std::getenv("SESSION_SMALL")) { // a small case to read: SESSION_SMALL=<iterations>
        for (unsigned seed = 1; seed <= 400 && !g_reportedDivergence; ++seed) testSession(seed, std::atoi(std::getenv("SESSION_SMALL")), std::getenv("SESSION_EVERY") ? std::atoi(std::getenv("SESSION_EVERY")) : 4);
        return 1;
    }
    for (unsigned seed : {1u, 2u, 3u, 4u, 5u}) testSession(seed);
    for (unsigned seed : {11u, 12u, 13u}) testSession(seed, 3000, 6, 40); // connections break and come back
    std::printf(g_failures ? "FAILED (%d)\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
