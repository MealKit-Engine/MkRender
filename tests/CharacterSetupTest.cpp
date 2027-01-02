// Character Setup (tool/CharacterSetup.h): reading a game's settings, changing its text files, and the whole setup of a made-up project with undo.
//   mkrender_character_test
#include "AnimFile.h"
#include "CharacterSetup.h"
#include "ImportSettings.h"
#include "MaterialFile.h"
#include "Retarget.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>

using namespace mkrender;
using namespace mkrender::tool;
using namespace mkrender::tool::character;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

// As in the co-op sample: two characters in one struct
constexpr const char* kCoop = R"H(// MEALKIT_STRUCT(Nothing) { MEALKIT_FIELD(std::string, model, "", "in a comment")
MEALKIT_STRUCT(PawnLook) {
    MEALKIT_FIELD(Vec3, bodySize, (Vec3{0.8f, 1.8f, 0.8f}), "Body (w, h)");
    MEALKIT_FIELD(std::string, model, "models/rig.glb", "Chaser model (skinned, empty: a box)");
    MEALKIT_FIELD(std::string, playerModel, "models/hero.glb",
                  "Player model (.glb or .vrm)");
    MEALKIT_FIELD(f32, footOffset, 0.9f, "Body center to the feet (m)");
    MEALKIT_FIELD(std::string, animSet, "pawn", "Chaser set");
    MEALKIT_FIELD(std::string, playerAnimSet, "pawn", "Player set");
    MEALKIT_FIELD(f32, tint, -1.0f, "Color|range=-1..1");
};
MEALKIT_STRUCT(ViewTuning) {
    MEALKIT_FIELD(std::string, propModel, "x.glb", "A crate");
    MEALKIT_FIELD(PawnLook, pawn, {}, "Characters");
};
)H";
// As in the Rules template
constexpr const char* kRules = R"H(MEALKIT_STRUCT(CharacterLook) {
    MEALKIT_FIELD(std::string, model, "", "Character model (with a skeleton)");
    MEALKIT_FIELD(std::string, animation, "character", "Animation states");
    MEALKIT_FIELD(std::string, weapon, "", "Weapon model");
    MEALKIT_FIELD(bool, playerColor, false, "Player color on the model");
    MEALKIT_FIELD(f32, footOffset, 0.9f, "Body center to the feet (m)");
};
MEALKIT_STRUCT(ViewTuning) {
    MEALKIT_FIELD(game::CharacterLook, character, {}, "Characters");
};
)H";

std::string read(const std::filesystem::path& file) {
    std::string text;
    if (!mkcontract::readFile(mkcontract::utf8Of(file), text)) text.clear();
    return text;
}
void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

struct Node {
    const char* name;
    int parent;
    Vec3 at;
};
constexpr Node kPerson[] = {{"hips", -1, {0, 0.9f, 0}},         {"spine", 0, {0, 0.2f, 0}},          {"head", 1, {0, 0.4f, 0}},           {"leftUpperArm", 1, {0.2f, 0.3f, 0}},
                            {"leftLowerArm", 3, {0.25f, 0, 0}}, {"leftHand", 4, {0.25f, 0, 0}},      {"rightUpperArm", 1, {-0.2f, 0.3f, 0}}, {"rightLowerArm", 6, {-0.25f, 0, 0}},
                            {"rightHand", 7, {-0.25f, 0, 0}},   {"leftUpperLeg", 0, {0.1f, 0, 0}},   {"leftLowerLeg", 9, {0, -0.4f, 0}},     {"leftFoot", 10, {0, -0.4f, 0}},
                            {"rightUpperLeg", 0, {-0.1f, 0, 0}}, {"rightLowerLeg", 12, {0, -0.4f, 0}}, {"rightFoot", 13, {0, -0.4f, 0}},     {"HairTail_01", 2, {0, 0, 0.1f}},
                            {"HairTail_02", 15, {0, -0.1f, 0.1f}}};

// A glTF with a person's joints and clips that turn the head
void moves(const std::filesystem::path& file, const std::vector<std::string>& clips, bool person = true) {
    std::string bin, nodes, animations;
    for (f32 v : {0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.6f, 0.f, 0.8f}) bin.append(reinterpret_cast<const char*>(&v), sizeof(v));
    const int count = static_cast<int>(std::size(kPerson));
    for (int i = 0; i < count; ++i) {
        std::string children;
        for (int c = 0; c < count; ++c)
            if (kPerson[c].parent == i) children += (children.empty() ? "" : ",") + std::to_string(c);
        char text[256];
        std::snprintf(text, sizeof(text), R"(%s{"name":"%s","translation":[%g,%g,%g])", i ? "," : "", person ? kPerson[i].name : ("part" + std::to_string(i)).c_str(), static_cast<double>(kPerson[i].at.x),
                      static_cast<double>(kPerson[i].at.y), static_cast<double>(kPerson[i].at.z));
        nodes += text + (children.empty() ? std::string("}") : R"(,"children":[)" + children + "]}");
    }
    for (const std::string& c : clips)
        animations += (animations.empty() ? "" : ",") + (R"({"name":")" + c) + R"(","samplers":[{"input":0,"output":1}],"channels":[{"sampler":0,"target":{"node":2,"path":"rotation"}}]})";
    write(file, R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[)" + nodes + R"(],"animations":[)" + animations + R"(],"buffers":[{"uri":")" +
                    mkcontract::utf8Of(file.filename()) + R"(.bin","byteLength":40}],"bufferViews":[{"buffer":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":32}],
"accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},{"bufferView":1,"componentType":5126,"count":2,"type":"VEC4"}]})");
    std::ofstream(file.string() + ".bin", std::ios::binary) << bin;
}

bool noted(const Plan& p, std::string_view id, Note::Kind kind) {
    return std::any_of(p.notes.begin(), p.notes.end(), [&](const Note& n) { return n.id == id && n.kind == kind; });
}
std::map<std::string, std::string> allFiles(const std::filesystem::path& folder) {
    std::map<std::string, std::string> out;
    for (const auto& e : std::filesystem::recursive_directory_iterator(folder))
        if (e.is_regular_file()) out[e.path().generic_string()] = read(e.path());
    return out;
}

void readsSettings() {
    const std::vector<Slot> coop = slots(kCoop, "pawn.playerModel models/a b.vrm\r\n");
    CHECK(coop.size() == 2); // a prop has no animation states
    if (coop.size() == 2) {
        CHECK(coop[0].model == "pawn.playerModel" && coop[0].label == "Player model" && coop[0].now == "models/a b.vrm" && coop[0].set == "pawn.playerAnimSet" && coop[0].setName == "pawn");
        CHECK(coop[0].foot == "pawn.footOffset" && coop[0].paint == "pawn.tint");
        CHECK(coop[1].model == "pawn.model" && coop[1].now == "models/rig.glb");
    }
    const std::vector<Slot> rules = slots(kRules, "");
    CHECK(rules.size() == 1 && rules[0].model == "character.model" && rules[0].now.empty() && rules[0].setName == "character" && rules[0].paint == "character.playerColor");
    const std::vector<Setting> nested = settings("MEALKIT_STRUCT(Tuning) { MEALKIT_FIELD(ai::Tuning, ai, {}, \"AI\"); MEALKIT_FIELD(f32, pawnHalfHeight, 0.9f, \"Half|unit=m\"); };", "Tuning");
    CHECK(nested.size() == 2 && nested[1].key == "pawnHalfHeight" && nested[1].value == "0.9" && nested[1].label == "Half"); // a module's struct of the same name
    CHECK(slots("", "").empty() && slots("MEALKIT_STRUCT(ViewTuning", "").empty() && slots("MEALKIT_STRUCT(ViewTuning) { MEALKIT_FIELD(", "").empty());
}

void changesText() {
    CHECK(setLine("a 1\r\nab 2\r\n", "a", "x y") == "a x y\r\nab 2\r\n");
    CHECK(setLine("a 1\r\nb 2", "c", "3") == "a 1\r\nb 2\r\nc 3\r\n");
    CHECK(setLine("", "c", "3") == "c 3\n" && setLine("a\nb 1\n", "a", "2") == "a 2\nb 1\n");
    CHECK(lineValue("a 1\r\na 2\r\n", "a") == "2" && lineValue("ab 1\n", "a", "no") == "no" && lineValue("a\n", "a", "no").empty());

    const std::string ground = "@format anim 1\n\nstate idle\n  clip idle\n  -> move if speed > 0.6\n\nstate move\n  blend speed\n    walk 1\n    run 5\n  -> idle if speed < 0.4\n\n"
                               "state wave\n  clip wave\n  loop false\n  -> idle if end\n\nlayer upper\n  mask chest\n\nstate none\n  clip none\n  -> aim if aiming\n";
    const std::string air = addAirStates(ground);
    const std::vector<AnimFileState> states = animStates(air);
    const auto state = [&](const char* name) { return std::find_if(states.begin(), states.end(), [&](const AnimFileState& s) { return s.name == name; }); };
    CHECK(states.size() == 7 && addAirStates(air) == air);
    for (const char* name : {"idle", "move"}) CHECK(state(name) != states.end() && !state(name)->transitions.empty() && state(name)->transitions.front().target == "jump");
    CHECK(state("wave") != states.end() && state("wave")->transitions.size() == 1);
    for (const char* name : {"jump", "fall", "land"}) CHECK(state(name) != states.end() && state(name)->layer < 0);
    CHECK(state("none") != states.end() && state("none")->layer == 0 && state("none")->transitions.size() == 1);
    const std::string windows = addAirStates("@format anim 1\r\n\r\nstate idle\r\n  clip idle");
    CHECK(animStates(windows).size() == 4 && std::count(windows.begin(), windows.end(), '\n') == std::count(windows.begin(), windows.end(), '\r'));
    CHECK(animStates(firstStates()).size() == 5 && addAirStates(firstStates()) == firstStates() && addAirStates("").empty());
}

void setsUp(const std::filesystem::path& folder) {
    const std::filesystem::path project = folder / "game", engine = folder / "engine";
    const std::filesystem::path assets = project / "assets";
    const std::string root = mkcontract::utf8Of(project);
    write(engine / "VERSION", "1\n");
    write(engine / "tools/new_project.ps1", "");
    const std::filesystem::path starter = engine / "templates/shared/assets/models/animations/starter_clips.glb";
    moves(starter, {"idle", "walk", "run", "jump", "fall", "land"});
    write(project / "mealkit.project", "name Game\nengine " + mkcontract::utf8Of(std::filesystem::absolute(engine)) + "\nscene scenes/a.scene\n");
    write(project / "source/view/ViewTuning.h", kRules);
    write(project / "source/view/Characters.cpp", "params.set(\"grounded\", 1);");
    write(project / "source/sim/Tuning.h", "MEALKIT_STRUCT(Tuning) {\n MEALKIT_FIELD(f32, pawnHalfHeight, 0.9f, \"Half height (m)\");\n};\n");
    write(assets / "view.tuning", "@format tuning 1\r\ncamera.farPlane 100\r\n");
    write(assets / "game.tuning", "@format tuning 1\npawnHalfHeight 0.9\n");
    write(assets / "animation/character.anim", "@format anim 1\n\nstate idle\n  clip idle\n  -> move if speed > 0.6\n\nstate move\n  clip run\n  -> idle if speed < 0.4\n");
    write(assets / "scenes/a.scene", "# mine\r\n@format scene 2\r\n\r\nsunColor 1 1 1\r\n\r\nentity\r\nid 1\r\nname A\r\nkind spawn\r\nend\r\n"); // an older format stays as it is
    moves(assets / "models/crate.gltf", {"idle", "walk", "run", "jump", "fall", "land", "open"}, false); // has the names, but moves no person

    AnimationFile body;
    std::string error;
    moves(folder / "body.gltf", {"x"});
    CHECK(loadAnimations(mkcontract::utf8Of(folder / "body.gltf"), body, error) && !body.skeleton.human.empty());
    Facts f;
    f.path = "models/My Girl.vrm";
    f.height = 1.6f, f.radius = 0.27f;
    f.materials = 2, f.materialNames = {"Body (Instance)", "髪"};
    f.skeleton = body.skeleton;
    f.shapeKeys = {"blink", "aa"};
    f.vrm.version = 1;
    f.vrm.authors = "Somebody";
    f.vrm.redistribution = VrmAbout::Allowed::No;
    f.vrm.credit = true;
    f.vrm.ownLicense = true, f.vrm.license = "https://example.com/terms", f.vrm.violence = VrmAbout::Allowed::No;
    write(assets / f.path, "not read here");

    const std::map<std::string, std::string> before = allFiles(project);
    Options options;
    options.slot = "character.model";
    Plan p = plan(root, f, options);
    CHECK(p.error.empty() && allFiles(project) == before); // a plan writes nothing
    CHECK(noted(p, "animations", Note::Done) && !noted(p, "clips", Note::Hand) && noted(p, "air", Note::Done) && noted(p, "collision", Note::Done) && noted(p, "hair", Note::Done) &&
          noted(p, "toon", Note::Done) && noted(p, "game", Note::Done) && noted(p, "body", Note::Done) && noted(p, "face", Note::Hand) && noted(p, "license", Note::Hand) &&
          noted(p, "credit", Note::Info) && noted(p, "terms", Note::Info) && noted(p, "violence", Note::Info) && !noted(p, "bones", Note::Hand) && !noted(p, "weight", Note::Hand));
    CHECK(character::apply(root, p.changes).empty());
    const ImportSettings import = readImport(mkcontract::utf8Of(assets / f.path));
    CHECK(import.animations == std::vector<std::string>{"models/animations/starter_clips.glb"});
    CHECK(import.kind == CollisionKind::Shapes && import.shapes.size() == 1 && import.shapes[0].type == ShapeType::Capsule && import.shapes[0].height == 1.6f);
    CHECK(import.others.size() == 1 && import.others[0].ends_with(" HairTail_01")); // the one below comes along
    CHECK(import.materials.size() == 2);
    for (const auto& [name, file] : import.materials) CHECK(std::filesystem::exists(assets / file) && read(assets / file).find(f.path + "#" + name) != std::string::npos);
    CHECK(read(assets / "models/animations/starter_clips.glb") == read(starter));
    const std::string look = read(assets / "view.tuning");
    CHECK(lineValue(look, "character.model") == f.path && lineValue(look, "character.footOffset") == "0.8" && look.find("farPlane 100\r\n") != std::string::npos);
    CHECK(lineValue(read(assets / "game.tuning"), "pawnHalfHeight") == "0.8");

    const std::string scene = read(assets / "scenes/a.scene");
    CHECK(scene.starts_with("# mine\r\n@format scene 2\r\n\r\nsunColor 0.7") && scene.find("post toneMapping false\r\n") < scene.find("\r\n\r\nentity\r\nid 1\r\n") && noted(p, "scene", Note::Done));

    // The same again changes nothing
    const std::map<std::string, std::string> after = allFiles(project);
    const Plan again = plan(root, f, options);
    for (const Change& c : again.changes) std::printf("  again: %s\n", c.file.c_str());
    CHECK(again.changes.empty());

    // Undo: everything back, but not what somebody changed since
    std::vector<std::string> kept;
    CHECK(undo(root, p.changes, kept).empty() && kept.empty() && allFiles(project) == before);
    CHECK(character::apply(root, p.changes).empty() && allFiles(project) == after);
    write(assets / "game.tuning", "mine\n");
    CHECK(undo(root, p.changes, kept).empty() && kept == std::vector<std::string>{"assets/game.tuning"} && read(assets / "game.tuning") == "mine\n");

    // Only the model; a giant keeps the game's body as it is; nobody's skeleton gets a list
    options.slot.clear();
    p = plan(root, f, options);
    CHECK(std::none_of(p.changes.begin(), p.changes.end(), [](const Change& c) { return c.file.ends_with(".tuning"); }));
    options.slot = "character.model";
    write(assets / "game.tuning", "pawnHalfHeight 0.9\n");
    f.height = 3.0f;
    p = plan(root, f, options);
    CHECK(noted(p, "body", Note::Hand));
    f.skeleton.human.clear();
    CHECK(noted(plan(root, f, options), "bones", Note::Hand));
    f.skeleton = {};
    CHECK(!plan(root, f, options).error.empty());

    // A sample (code without source/), two characters
    std::filesystem::remove_all(project / "source");
    write(project / "view/ViewTuning.h", kCoop);
    CHECK(projectSlots(root).size() == 2);
}

void findsHair() {
    Skeleton s;
    for (const char* name : {"root", "J_Sec_Hair1_01", "J_Sec_Hair1_02", "Skirt.L", "detail"}) s.joints.push_back({name, static_cast<i32>(s.joints.size()) - 1, {}, {}, {}});
    s.joints[3].parent = s.joints[4].parent = 0;
    CHECK((looseJoints(s) == std::vector<std::string>{"J_Sec_Hair1_01", "Skirt.L"}));
    CHECK(missingBones(s).empty());
}

} // namespace

int main() {
    const std::filesystem::path folder = "character_test_files";
    std::filesystem::remove_all(folder);
    readsSettings();
    changesText();
    findsHair();
    setsUp(folder);
    std::filesystem::remove_all(folder);
    std::printf(g_failures ? "%d FAILED\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
