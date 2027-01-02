#include "CharacterSetup.h"

#include "AnimFile.h"
#include "ImportSettings.h"
#include "Lights.h"
#include "MaterialFile.h"
#include "Retarget.h"
#include "Strings.h"

#include <mkcontract/Files.h>
#include <mkcontract/Project.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>

namespace mkrender::tool::character {
namespace {

using mkcontract::pathOf;
using mkcontract::utf8Of;

constexpr const char* kStarterClips = "models/animations/starter_clips.glb"; // in every new 3D project, and in the engine's templates/shared
constexpr const char* kAirClips[] = {"jump", "fall", "land"};
constexpr u32 kManyTriangles = 100000, kLargeTexture = 4096;

std::string lowered(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return out;
}
bool has(const std::vector<std::string>& list, std::string_view value) { return std::find(list.begin(), list.end(), value) != list.end(); }
std::string joined(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& s : list) out += (out.empty() ? "" : ", ") + s;
    return out;
}
std::string number(f32 v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.3g", static_cast<double>(v));
    return text;
}
std::string trimmed(std::string_view s) {
    const size_t first = s.find_first_not_of(" \t\r\n"), last = s.find_last_not_of(" \t\r\n");
    return first == std::string_view::npos ? std::string() : std::string(s.substr(first, last - first + 1));
}
// The name of a file made for a model: one word of plain letters, or "character" when nothing of it is left
std::string plainName(std::string_view from) {
    std::string out;
    for (const char c : from) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (plain) out += c;
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "character" : out;
}

// ---------------------------------------------------------------- the game's settings

std::string withoutComments(std::string_view code) {
    std::string out;
    for (size_t i = 0; i < code.size(); ++i) {
        if (code[i] == '"') {
            const size_t start = i;
            for (++i; i < code.size() && code[i] != '"'; ++i)
                if (code[i] == '\\') ++i;
            out += code.substr(start, i - start + 1);
        } else if (code.substr(i, 2) == "//") {
            while (i < code.size() && code[i] != '\n') ++i;
            out += '\n';
        } else if (code.substr(i, 2) == "/*") {
            i = std::min(code.find("*/", i + 2), code.size());
            if (i < code.size()) ++i;
        } else {
            out += code[i];
        }
    }
    return out;
}

// The arguments of a call whose "(" is at `open`; end: behind its ")"
std::vector<std::string> arguments(std::string_view code, size_t open, size_t& end) {
    std::vector<std::string> out(1);
    int depth = 0;
    for (end = open; end < code.size(); ++end) {
        const char c = code[end];
        if (c == '"') {
            const size_t start = end;
            for (++end; end < code.size() && code[end] != '"'; ++end)
                if (code[end] == '\\') ++end;
            out.back() += code.substr(start, end - start + 1);
            continue;
        }
        if (c == '(' || c == '{' || c == '[') {
            if (depth++ == 0) continue;
        } else if (c == ')' || c == '}' || c == ']') {
            if (--depth == 0) {
                ++end;
                break;
            }
        } else if (c == ',' && depth == 1) {
            out.emplace_back();
            continue;
        }
        out.back() += c;
    }
    for (std::string& s : out) s = trimmed(s);
    return out;
}

// "a" "b" of the code: ab
std::string unquoted(std::string_view s) {
    std::string out;
    bool inside = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') inside = !inside;
        else if (inside) {
            if (s[i] == '\\' && i + 1 < s.size()) ++i;
            out += s[i];
        }
    }
    return out;
}

using Structs = std::map<std::string, std::vector<Setting>, std::less<>>;
// inside: the structs around this one. A module's ai::Tuning isn't the Tuning it is a part of
void walk(const Structs& structs, const std::string& name, const std::string& prefix, std::vector<std::string>& inside, std::vector<Setting>& out) {
    const auto found = structs.find(name);
    if (found == structs.end()) return;
    inside.push_back(name);
    for (const Setting& s : found->second) {
        const size_t space = s.type.rfind(':');
        const std::string type = space == std::string::npos ? s.type : s.type.substr(space + 1);
        if (structs.contains(type) && !has(inside, type)) walk(structs, type, prefix + s.key + ".", inside, out);
        else out.push_back({prefix + s.key, s.type, s.value, s.label});
    }
    inside.pop_back();
}

const Setting* find(const std::vector<Setting>& list, std::string_view key) {
    for (const Setting& s : list)
        if (s.key == key) return &s;
    return nullptr;
}

std::string projectFile(const std::string& project, const std::string& file) { return mkcontract::joinPath(project, file); }

// source/view/x.h of a project, view/x.h of a sample
std::string codeFile(const std::string& project, const std::string& file) {
    std::string text;
    if (!mkcontract::readFile(projectFile(project, "source/" + file), text) && !mkcontract::readFile(projectFile(project, file), text)) text.clear();
    return text;
}

// The view code gives the animation states a parameter of this name
bool viewSets(const std::string& project, const std::string& parameter) {
    for (const char* folder : {"source/view", "view"}) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(pathOf(projectFile(project, folder)), ec)) {
            std::string text;
            if (entry.path().extension() == ".cpp" && mkcontract::readFile(utf8Of(entry.path()), text) && text.find("set(\"" + parameter + "\"") != std::string::npos) return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- making the plan

struct Maker {
    const std::string& project;
    const Facts& facts;
    const Options& options;
    Plan& out;
    ImportSettings import;

    void note(Note::Kind kind, const char* id, std::string text) { out.notes.push_back({kind, id, std::move(text)}); }

    // The text a file will have after the changes so far
    std::string text(const std::string& file) const {
        for (const Change& c : out.changes)
            if (c.file == file) return c.after;
        std::string now;
        if (!mkcontract::readFile(projectFile(project, file), now)) now.clear();
        return now;
    }
    void write(const std::string& file, std::string after) {
        for (Change& c : out.changes)
            if (c.file == file) return void(c.after = std::move(after));
        Change c;
        c.file = file;
        c.existed = mkcontract::readFile(projectFile(project, file), c.before);
        if (!c.existed) c.before.clear();
        if (c.before == after) return;
        c.after = std::move(after);
        out.changes.push_back(std::move(c));
    }
    bool exists(const std::string& asset) const {
        std::error_code ec;
        return std::filesystem::is_regular_file(pathOf(projectFile(project, "assets/" + asset)), ec);
    }

    std::string engineStarter() const {
        mkcontract::ProjectInfo info;
        mkcontract::readProject(project, info);
        const std::string engine = mkcontract::projectEngine(info);
        const std::string file = engine.empty() ? std::string() : mkcontract::joinPath(engine, std::string("templates/shared/assets/") + kStarterClips);
        return !file.empty() && mkcontract::pathExists(file) ? file : std::string();
    }

    void person() {
        if (!facts.human()) {
            note(Note::Hand, "bones", tr("Its joints weren't recognized as a person's, so animations of other characters don't fit. Say which joint is which under Bones in the Animation window, then run this again."));
            return;
        }
        if (const std::vector<std::string> missing = missingBones(facts.skeleton); !missing.empty())
            note(Note::Hand, "bones", trf("No joint was found for: %s. Pick them under Bones in the Animation window, or these parts stay still.", joined(missing).c_str()));
    }

    void animations(const Slot* slot) {
        if (!facts.human()) return;
        const std::string setFile = slot && !slot->setName.empty() ? "assets/animation/" + slot->setName + ".anim" : std::string();
        std::string states = setFile.empty() ? std::string() : text(setFile);

        // Every file with clips, the starter clips first: their figure has elbows and knees
        std::map<std::string, std::vector<std::string>> files;
        std::error_code ec;
        const std::filesystem::path assets = pathOf(projectFile(project, "assets"));
        for (auto it = std::filesystem::recursive_directory_iterator(assets / "models", ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            const std::string extension = lowered(utf8Of(it->path().extension()));
            if (extension != ".glb" && extension != ".gltf" && extension != ".vrm") continue;
            if (std::vector<std::string> names = animationNames(utf8Of(it->path())); !names.empty()) {
                std::string asset = utf8Of(it->path().lexically_relative(assets));
                std::replace(asset.begin(), asset.end(), '\\', '/');
                files[asset] = std::move(names);
            }
        }
        std::string starter; // of the engine, when the project has none or an older one
        if (const std::string engine = engineStarter(); !engine.empty()) {
            std::vector<std::string> names = animationNames(engine);
            std::vector<std::string>& mine = files[kStarterClips];
            if (std::any_of(names.begin(), names.end(), [&](const std::string& n) { return !has(mine, n); }) &&
                std::all_of(mine.begin(), mine.end(), [&](const std::string& n) { return has(names, n); }))
                starter = engine, mine = std::move(names);
            if (mine.empty()) files.erase(kStarterClips);
        }

        std::vector<std::string> have; // what it can play already
        if (const auto own = files.find(facts.path); own != files.end()) have = own->second;
        for (const std::string& file : import.animations)
            if (const auto f = files.find(file); f != files.end()) have.insert(have.end(), f->second.begin(), f->second.end());
        const auto anywhere = [&](const std::string& clip) {
            return has(have, clip) || std::any_of(files.begin(), files.end(), [&](const auto& f) { return has(f.second, clip); });
        };

        if (!setFile.empty() && states.empty()) {
            states = firstStates();
            write(setFile, states);
            note(Note::Done, "states", trf("Made its animation states: %s (stand, walk, run, jump, fall, land).", setFile.c_str()));
        } else if (!states.empty() && options.air && std::all_of(std::begin(kAirClips), std::end(kAirClips), anywhere) && viewSets(project, "grounded")) {
            if (const std::string with = addAirStates(states); with != states) {
                states = with;
                write(setFile, states);
                note(Note::Done, "air", trf("Jumping, falling and landing added to %s.", setFile.c_str()));
            }
        }

        std::vector<std::string> needed;
        for (const AnimFileState& s : animStates(states))
            for (const std::string& clip : s.clips)
                if (!has(needed, clip)) needed.push_back(clip);
        if (needed.empty()) needed = {"idle", "walk", "run"};

        std::vector<std::string> added;
        bool tried = false; // the starter clips
        while (true) {
            std::string best;
            size_t most = 0;
            for (const auto& [file, clips] : files) {
                if (file == facts.path || has(import.animations, file) || has(added, file)) continue;
                size_t covers = 0;
                for (const std::string& clip : needed) covers += !has(have, clip) && has(clips, clip) ? 1u : 0u;
                if (covers > 0 && file == kStarterClips && !tried) covers = needed.size() + 1;
                if (covers > most) most = covers, best = file;
            }
            if (best.empty()) break;
            tried = tried || best == kStarterClips;
            // Another human's clips are fitted; what moves no person is no help here
            AnimationFile clips;
            std::string error;
            const std::string full = best == kStarterClips && !starter.empty() ? starter : projectFile(project, "assets/" + best);
            if (!loadAnimations(full, clips, error) || pairBones(clips.skeleton, facts.skeleton).empty()) {
                files.erase(best);
                continue;
            }
            const std::vector<std::string>& names = files[best];
            have.insert(have.end(), names.begin(), names.end());
            added.push_back(best);
        }
        for (const std::string& file : added) import.animations.push_back(file);
        if (!starter.empty() && has(import.animations, kStarterClips)) {
            Change c;
            c.file = std::string("assets/") + kStarterClips;
            c.existed = mkcontract::readFile(projectFile(project, c.file), c.before);
            if (!c.existed) c.before.clear();
            mkcontract::readFile(starter, c.after);
            c.copyOf = starter;
            out.changes.push_back(std::move(c));
        }
        std::vector<std::string> plays, missing;
        for (const std::string& clip : needed) (has(have, clip) ? plays : missing).push_back(clip);
        if (!added.empty()) note(Note::Done, "animations", trf("Animations fitted to its skeleton: %s (from %s).", joined(plays).c_str(), joined(added).c_str()));
        else if (!plays.empty()) note(Note::Done, "animations", trf("It has its animations already: %s.", joined(plays).c_str()));
        if (!missing.empty())
            note(Note::Hand, "clips", trf("No file of the project has these animations: %s. Until you add some (Inspector, Animation files), the character stands still there.", joined(missing).c_str()));
    }

    void collision() {
        if (import.kind != CollisionKind::Hull || facts.height <= 0.0f) return;
        ImportShape body;
        body.type = ShapeType::Capsule;
        body.radius = std::round(facts.radius * 100.0f) / 100.0f;
        body.height = std::round(std::max(facts.height, body.radius * 2.0f) * 100.0f) / 100.0f;
        body.center = {0.0f, body.height * 0.5f, 0.0f};
        import.kind = CollisionKind::Shapes;
        import.shapes = {body};
        note(Note::Done, "collision", trf("Collides as a standing capsule, %s m tall, without the spread arms.", number(body.height).c_str()));
    }

    void hair() {
        const bool written = std::any_of(import.others.begin(), import.others.end(), [](const std::string& line) { return line.rfind("spring", 0) == 0; });
        if (written) return;
        if (facts.vrm.springs) {
            note(Note::Done, "hair", trf("Hair and clothes swing: %u strands from the file.", facts.vrm.springs));
            return;
        }
        const std::vector<std::string> loose = looseJoints(facts.skeleton);
        if (loose.empty()) {
            if (facts.vrm.version) note(Note::Hand, "hair", tr("The file has nothing that swings, and no joints for hair or a skirt: they stay stiff. Add spring bones in VRoid Studio, Blender or Unity and export it again."));
            return;
        }
        for (const std::string& joint : loose) import.others.push_back("spring 1.5 0.4 0.3 0.02 " + joint); // stiffness, drag, gravity, radius (asset/SpringBone.h)
        note(Note::Done, "hair", trf("Swings now, judged by the joints' names: %s. How much is in the spring lines of %s.", joined(loose).c_str(), (facts.path + kImportSuffix).c_str()));
    }

    void toon() {
        if (facts.toonMaterials) {
            note(Note::Done, "toon", trf("Toon look: %u of %u materials bring their own toon shading.", facts.toonMaterials, facts.materials));
            return;
        }
        if (!options.toon) return;
        if (facts.unlitMaterials == facts.materials) {
            note(Note::Info, "toon", tr("Its materials are unlit: drawn as painted, without light and shade."));
            return;
        }
        u32 made = 0;
        const std::string stem = plainName(utf8Of(pathOf(facts.path).stem()));
        std::set<std::string> used;
        for (const std::string& name : facts.materialNames) {
            if (name.empty() || std::any_of(import.materials.begin(), import.materials.end(), [&](const auto& line) { return line.first == name; })) continue;
            MaterialInstance m;
            m.base = facts.path + "#" + name;
            m.toon = true;
            m.shadeColor = {0.6f, 0.5f, 0.58f}; // times the material's own color
            m.shadingToony = 0.9f;
            m.giEqualization = 0.9f;
            m.outlineWidthMode = MaterialInstance::Outline::World;
            m.outlineWidth = 0.0015f;
            m.outlineColor = {0.06f, 0.04f, 0.05f};
            m.outlineSmoothNormals = true;
            std::string file = "materials/" + stem + "_" + plainName(name);
            for (int n = 2; exists(file + ".material") || used.contains(lowered(file)); ++n) file = "materials/" + stem + "_" + plainName(name) + "_" + std::to_string(n);
            used.insert(lowered(file));
            write("assets/" + file + ".material", writeMaterialInstance(m));
            import.materials.emplace_back(name, file + ".material");
            ++made;
        }
        if (made) note(Note::Done, "toon", trf("Toon look: made %u materials with shade and an outline, as the file brings none. Tune them under Single materials in the Inspector.", made));
        else if (facts.materials && import.materials.empty()) note(Note::Hand, "toon", tr("The file has no toon shading and its materials have no names, so it couldn't be added. Name them in Blender and export it again."));
    }

    void game(const Slot* slot, size_t slotCount) {
        if (!slot) {
            if (!slotCount)
                note(Note::Hand, "game", tr("This game's code has no setting for a character model, so the players don't look like it yet. In a project made from an older Empty template, tools/upgrade_project.ps1 -Source of the engine brings one."));
            return;
        }
        const std::string file = "assets/view.tuning";
        std::string look = text(file);
        if (look.empty()) look = "@format tuning 1\n";
        look = setLine(look, slot->model, facts.path);
        const bool flag = slot->paint.ends_with("playerColor");
        if (flag && !facts.vrm.version && facts.textureSize && lineValue(look, slot->paint, "false") == "true") look = setLine(look, slot->paint, "false");
        if (slot->now == facts.path) note(Note::Done, "game", trf("The game uses it already: %s.", slot->label.c_str()));
        else note(Note::Done, "game", trf("The game uses it now: %s (%s in view.tuning).", slot->label.c_str(), slot->model.c_str()));
        if (slot->paint.empty() && look.find("playerColors") != std::string::npos)
            note(Note::Hand, "paint", tr("This game paints characters in the player's color, which stains the model's own. Update the game's code from its template, or make the colors under Player color light."));

        const std::vector<Setting> rules = settings(codeFile(project, "sim/Tuning.h"), "Tuning");
        std::vector<const Setting*> halves;
        for (const Setting& s : rules)
            if (s.key.ends_with("HalfHeight") || s.key == "halfHeight") halves.push_back(&s);
        if (!halves.empty() && facts.height > 0.0f) {
            std::string numbers = text("assets/game.tuning");
            const Setting& half = *halves.front();
            const f32 now = std::strtof(lineValue(numbers, half.key, half.value).c_str(), nullptr) * 2.0f;
            if (std::fabs(now - facts.height) > 0.1f) {
                // Only where nobody else stands on the same number, and not for a giant or a mascot
                if (options.body && halves.size() == 1 && slotCount == 1 && !slot->foot.empty() && facts.height >= 1.0f && facts.height <= 2.3f) {
                    const std::string value = number(std::round(facts.height * 50.0f) / 100.0f);
                    if (numbers.empty()) numbers = "@format tuning 1\n";
                    write("assets/game.tuning", setLine(numbers, half.key, value));
                    look = setLine(look, slot->foot, value);
                    note(Note::Done, "body", trf("The game's body is as tall as the character now: %s m instead of %s m.", number(facts.height).c_str(), number(now).c_str()));
                } else {
                    note(Note::Hand, "body", trf("The character is %s m tall, the game's body %s m. If it bumps into low doors or its name floats, change %s in Tuning, or the model's Scale in the Inspector.",
                                                 number(facts.height).c_str(), number(now).c_str(), half.key.c_str()));
                }
            }
        }
        write(file, look);
    }

    void scene() {
        if (!options.scene) return;
        if (options.openScene) return void(out.sceneLook = true);
        const std::string start = mkcontract::readKey(projectFile(project, "mealkit.project"), "scene");
        if (start.empty()) return;
        const std::string file = "assets/" + start, before = text(file);
        Scene now;
        std::string error;
        if (!readScene(before, now, error, nullptr) || now.environment.postValue("toneMapping") == "false") return; // it has a look of its own
        Environment look = now.environment;
        setAnimeLook(look);
        // Only these lines, ahead of the objects: a scene of an older format stays one
        const size_t objects = before.find("\nentity"), head = objects == std::string::npos ? before.size() : objects + 1;
        std::string lines = before.substr(0, head);
        const size_t last = lines.find_last_not_of(" \t\r\n"), gap = last == std::string::npos ? 0 : std::min(lines.find('\n', last), lines.size() - 1) + 1;
        const std::string blank = lines.substr(gap);
        lines.resize(gap);
        const auto was = environmentLines(now.environment), will = environmentLines(look);
        for (size_t i = 0; i < will.size(); ++i)
            if (i >= was.size() || was[i] != will[i]) lines = setLine(lines, will[i].first, will[i].second);
        const std::string after = lines + blank + before.substr(head);
        Scene again;
        if (!readScene(after, again, error, nullptr) || environmentLines(again.environment) != will || again.entities.size() != now.entities.size()) return;
        write(file, after);
        note(Note::Done, "scene", trf("%s has the anime look now: light that shows the painted colors.", start.c_str()));
    }

    void face() {
        if (facts.shapeKeys.empty()) {
            note(Note::Hand, "face", tr("It has no expressions: it doesn't blink, and its mouth stays closed when it talks. Add shape keys (blink, aa, happy) in Blender, or export a VRM."));
            return;
        }
        std::vector<std::string> missing;
        for (const char* name : {"blink", "aa", "happy"})
            if (!has(facts.shapeKeys, name) && !(std::string_view(name) == "aa" && has(facts.shapeKeys, "mouthOpen")) && !(std::string_view(name) == "happy" && has(facts.shapeKeys, "smile")))
                missing.push_back(name);
        if (missing.empty()) note(Note::Done, "face", tr("It blinks, smiles and moves its mouth."));
        else note(Note::Hand, "face", trf("These expressions are missing, so the face doesn't do them: %s (blink: closed eyes, aa: open mouth, happy: smile).", joined(missing).c_str()));
    }

    void weight() {
        if (facts.triangles > kManyTriangles)
            note(Note::Hand, "weight", trf("It is heavy: %u triangles. With several players on weak PCs, export it with fewer (VRoid Studio: Export, Reduce Polygons).", facts.triangles));
        if (facts.textureSize >= kLargeTexture && !import.textureSize)
            note(Note::Hand, "textures", trf("Its pictures are up to %u pixels wide. Set Texture size to 2048 in the Inspector if memory gets short.", facts.textureSize));
    }

    void license() {
        using Allowed = VrmAbout::Allowed;
        if (!facts.vrm.version) return;
        const std::string author = facts.vrm.authors.empty() ? tr("its author") : facts.vrm.authors;
        if (facts.vrm.redistribution == Allowed::No || facts.vrm.others == Allowed::No)
            note(Note::Hand, "license", trf("Its file doesn't let others use it or pass it on, and a game you share contains it. If you didn't make it, ask %s first.", author.c_str()));
        else if (facts.vrm.commercial == Allowed::No)
            note(Note::Hand, "license", trf("Its file doesn't allow commercial use: ask %s before you sell the game.", author.c_str()));
        if (facts.vrm.violence == Allowed::No) note(Note::Info, "violence", trf("Its license doesn't allow violent scenes: ask %s first if your game has fighting.", author.c_str()));
        if (facts.vrm.ownLicense) note(Note::Info, "terms", trf("It comes with terms of its own. Read them before you share the game: %s", facts.vrm.license.c_str()));
        if (facts.vrm.credit) note(Note::Info, "credit", trf("Name %s in your game: its license asks for it. An exported game's THIRD_PARTY_NOTICES.txt does.", author.c_str()));
    }
};

} // namespace

Facts factsOf(const std::string& path, const ModelData& model, const VrmAbout& vrm) {
    Facts f;
    f.path = path;
    f.vrm = vrm;
    f.height = model.boundsMax.y - std::min(model.boundsMin.y, 0.0f);
    f.radius = std::clamp(f.height * 0.17f, 0.05f, 0.5f);
    f.triangles = static_cast<u32>(model.mesh.indices.size() / 3);
    f.materials = static_cast<u32>(model.materials.size());
    for (const MaterialData& m : model.materials) {
        f.toonMaterials += m.features & kMaterialToon ? 1u : 0u;
        f.unlitMaterials += m.features & kMaterialUnlit ? 1u : 0u;
    }
    for (const TextureImage& t : model.images) f.textureSize = std::max({f.textureSize, t.width, t.height});
    f.materialNames = model.gltfNames;
    f.skeleton = model.skeleton;
    for (const AnimationClip& c : model.clips) f.clips.push_back(c.name);
    for (const ShapeKey& k : model.shapeKeys) f.shapeKeys.push_back(k.name);
    return f;
}

std::vector<std::string> missingBones(const Skeleton& skeleton) {
    std::vector<std::string> out;
    if (skeleton.human.empty()) return out;
    for (const char* name : {"hips", "spine", "head", "leftUpperArm", "leftLowerArm", "leftHand", "rightUpperArm", "rightLowerArm", "rightHand", "leftUpperLeg", "leftLowerLeg", "leftFoot",
                             "rightUpperLeg", "rightLowerLeg", "rightFoot"}) {
        const i32 bone = humanBoneNamed(name);
        if (bone < 0 || static_cast<size_t>(bone) >= skeleton.human.size() || skeleton.human[static_cast<size_t>(bone)] < 0) out.push_back(name);
    }
    return out;
}

std::vector<std::string> looseJoints(const Skeleton& skeleton) {
    std::vector<u8> body(skeleton.joints.size(), 0), loose(skeleton.joints.size(), 0); // body: human bones and what they hang from
    for (const i16 bone : skeleton.human)
        for (i32 j = bone; j >= 0; j = skeleton.joints[static_cast<size_t>(j)].parent) body[static_cast<size_t>(j)] = 1;
    std::vector<std::string> out;
    for (size_t i = 0; i < skeleton.joints.size(); ++i) { // parents come first
        const i32 parent = skeleton.joints[i].parent;
        if (parent >= 0 && loose[static_cast<size_t>(parent)]) {
            loose[i] = 1;
            continue;
        }
        if (body[i]) continue;
        const std::string name = lowered(skeleton.joints[i].name);
        for (const char* word : {"hair", "skirt", "ribbon", "ahoge", "bangs", "braid", "cape", "scarf", "tail", "髪", "スカート", "しっぽ", "尻尾", "リボン"})
            if (const size_t at = name.find(word); at != std::string::npos && !(at >= 2 && name.compare(at - 2, 6, "detail") == 0)) loose[i] = 1;
        if (loose[i]) out.push_back(skeleton.joints[i].name);
    }
    return out;
}

std::vector<Setting> settings(std::string_view header, std::string_view rootStruct) {
    const std::string code = withoutComments(header);
    Structs structs;
    std::vector<Setting>* current = nullptr;
    for (size_t at = 0; at < code.size();) {
        const size_t next = code.find("MEALKIT_", at);
        if (next == std::string::npos) break;
        const size_t open = code.find('(', next);
        if (open == std::string::npos) break;
        const std::string macro = trimmed(std::string_view(code).substr(next, open - next));
        size_t end = open;
        const std::vector<std::string> args = arguments(code, open, end);
        if (macro == "MEALKIT_STRUCT" && !args.empty()) current = &structs[args[0]];
        else if (macro == "MEALKIT_FIELD" && args.size() >= 4 && current) {
            std::string value = args[2], label = unquoted(args[3]);
            if (!value.empty() && value.front() == '"') value = unquoted(value);
            else if (!value.empty() && value.back() == 'f' && value.find_first_not_of("-0123456789.ef") == std::string::npos) value.pop_back();
            if (const size_t more = label.find('|'); more != std::string::npos) label.resize(more);
            current->push_back({args[1], args[0], value, label});
        }
        at = std::max(end, open + 1);
    }
    std::vector<Setting> out;
    std::vector<std::string> inside;
    walk(structs, std::string(rootStruct), {}, inside, out);
    return out;
}

std::vector<Slot> slots(std::string_view header, std::string_view tuning) {
    const std::vector<Setting> all = settings(header, "ViewTuning");
    std::vector<Slot> out;
    for (const Setting& s : all) {
        if (s.type.find("string") == std::string::npos) continue;
        const size_t dot = s.key.rfind('.');
        const std::string group = dot == std::string::npos ? std::string() : s.key.substr(0, dot + 1), name = s.key.substr(group.size());
        const bool plain = name == "model";
        if (!plain && !name.ends_with("Model")) continue;
        const std::string prefix = plain ? std::string() : name.substr(0, name.size() - 5);
        // What has animation states is a character
        const Setting* set = nullptr;
        for (const std::string& key : {plain ? std::string("animSet") : prefix + "AnimSet", plain ? std::string("animation") : prefix + "Animation"})
            if (const Setting* found = find(all, group + key); found && !set) set = found;
        if (!set) continue;
        Slot slot;
        slot.model = s.key;
        slot.label = s.label.substr(0, s.label.find(" ("));
        slot.now = lineValue(tuning, s.key, s.value);
        slot.set = set->key;
        slot.setName = lineValue(tuning, set->key, set->value);
        if (find(all, group + "footOffset")) slot.foot = group + "footOffset";
        for (const char* key : {"tint", "playerColor"})
            if (find(all, group + key)) slot.paint = group + key;
        out.push_back(std::move(slot));
    }
    std::stable_partition(out.begin(), out.end(), [](const Slot& s) { return lowered(s.model).find("player") != std::string::npos; });
    return out;
}

std::vector<Slot> projectSlots(const std::string& project) {
    std::string tuning;
    if (!mkcontract::readFile(projectFile(project, "assets/view.tuning"), tuning)) tuning.clear();
    std::vector<Slot> out = slots(codeFile(project, "view/ViewTuning.h"), tuning);
    std::string names; // the game's own translations ("English = 한국어")
    if (mkcontract::readFile(projectFile(project, std::string("assets/strings/editor.") + language() + ".txt"), names))
        for (Slot& slot : out)
            for (size_t at = 0; at < names.size();) {
                const size_t next = std::min(names.find('\n', at), names.size());
                const std::string_view line = std::string_view(names).substr(at, next - at);
                const size_t equals = line.find(" = ");
                if (const std::string_view english = line.substr(0, std::min(equals, line.size())); equals != std::string_view::npos && english.substr(0, english.find(" (")) == slot.label) {
                    const std::string_view translated = line.substr(equals + 3);
                    slot.label = trimmed(translated.substr(0, std::min(translated.find('('), translated.find("（")))); // without the explanation behind it
                    break;
                }
                at = next + 1;
            }
    return out;
}

std::string setLine(std::string text, std::string_view key, std::string_view value) {
    const std::string end = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::string out;
    bool found = false;
    for (size_t at = 0; at < text.size();) {
        const size_t newline = text.find('\n', at), next = newline == std::string::npos ? text.size() : newline + 1;
        std::string line = text.substr(at, next - at);
        const std::string_view rest = std::string_view(line).substr(std::min(key.size(), line.size()));
        if (line.starts_with(key) && (rest.empty() || std::string_view(" \t\r\n").find(rest.front()) != std::string_view::npos)) {
            const size_t content = line.find_last_not_of("\r\n");
            line = std::string(key) + (value.empty() ? "" : " ") + std::string(value) + line.substr(content + 1); // every such line: the last one counts
            found = true;
        }
        out += line;
        at = next;
    }
    if (found) return out;
    if (!out.empty() && out.back() != '\n') out += end;
    return out + std::string(key) + (value.empty() ? "" : " ") + std::string(value) + end;
}

std::string lineValue(std::string_view text, std::string_view key, std::string_view otherwise) {
    std::string out(otherwise);
    for (size_t at = 0; at < text.size();) {
        const size_t next = std::min(text.find('\n', at), text.size());
        const std::string_view line = text.substr(at, next - at);
        if (line.starts_with(key) && (line.size() == key.size() || line[key.size()] == ' ' || line[key.size()] == '\t' || line[key.size()] == '\r')) out = trimmed(line.substr(key.size()));
        at = next + 1;
    }
    return out;
}

std::string firstStates() {
    return "# How the character moves. The first state is the one it begins in. A condition asks for what the game's view code sets: speed (m/s) and grounded.\n"
           "@format anim 1\n\n"
           "state idle\n  clip idle\n  -> jump if !grounded\n  -> move if speed > 0.6\n\n"
           "state move\n  blend speed\n    idle 0\n    walk 1.5\n    run 5\n  blendIn 0.2\n  -> jump if !grounded\n  -> idle if speed < 0.4\n\n"
           "state jump\n  clip jump\n  loop false\n  blendIn 0.1\n  -> land if grounded\n  -> fall if end\n\n"
           "state fall\n  clip fall\n  blendIn 0.25\n  -> land if grounded\n\n"
           "state land\n  clip land\n  loop false\n  blendIn 0.08\n  -> jump if !grounded\n  -> move if speed > 0.6\n  -> idle if end\n";
}

std::string addAirStates(const std::string& anim) {
    const std::vector<AnimFileState> states = animStates(anim);
    std::vector<size_t> ground; // states of the body that go on by themselves: what plays once is left to end
    std::string moving;
    size_t last = 0;
    for (size_t i = 0; i < states.size(); ++i) {
        const AnimFileState& s = states[i];
        if (s.layer >= 0) continue;
        last = std::max(last, s.last);
        if (s.name == "jump" || s.name == "fall" || s.name == "land") return anim;
        for (const AnimFileTransition& t : s.transitions)
            if (t.when.find("grounded") != std::string::npos) return anim;
        if (!s.loop) continue;
        ground.push_back(i);
        if (moving.empty() && s.blendParam == "speed") moving = s.name;
    }
    if (ground.empty()) return anim;
    const std::string end = anim.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::vector<std::string> lines;
    for (size_t at = 0; at < anim.size();) {
        const size_t newline = anim.find('\n', at), next = newline == std::string::npos ? anim.size() : newline + 1;
        lines.push_back(anim.substr(at, next - at));
        at = next;
    }
    if (!lines.empty() && lines.back().back() != '\n') lines.back() += end;
    const std::string& first = states[ground.front()].name;
    std::string air = end + "# In the air (added by MkRender's Character Setup)" + end + "state jump" + end + "  clip jump" + end + "  loop false" + end + "  blendIn 0.1" + end +
                      "  -> land if grounded" + end + "  -> fall if end" + end + end + "state fall" + end + "  clip fall" + end + "  blendIn 0.25" + end + "  -> land if grounded" + end + end +
                      "state land" + end + "  clip land" + end + "  loop false" + end + "  blendIn 0.08" + end + "  -> jump if !grounded" + end;
    if (!moving.empty() && moving != first) air += "  -> " + moving + " if speed > 0.6" + end;
    air += "  -> " + first + " if end" + end;
    lines[last] += air; // behind the body's states, before the first layer
    for (size_t i = ground.size(); i-- > 0;) { // the first transition that holds is taken, so this one comes before the others
        const AnimFileState& s = states[ground[i]];
        const std::string line = "  -> jump if !grounded" + end;
        if (!s.transitions.empty()) lines[s.transitions.front().line].insert(0, line);
        else if (s.last == last) lines[last].insert(lines[last].size() - air.size(), line);
        else lines[s.last] += line;
    }
    std::string out;
    for (const std::string& l : lines) out += l;
    return out;
}

Plan plan(const std::string& project, const Facts& facts, const Options& options) {
    Plan out;
    if (facts.skeleton.joints.empty()) {
        out.error = tr("The model has no skeleton, so it can't be a character. Rig it in Blender or VRoid Studio first.");
        return out;
    }
    const std::string file = "assets/" + facts.path + kImportSuffix;
    Maker maker{project, facts, options, out, {}};
    maker.import = parseImport(maker.text(file));
    const std::vector<Slot> all = projectSlots(project);
    const auto chosen = std::find_if(all.begin(), all.end(), [&](const Slot& s) { return s.model == options.slot; });
    const Slot* slot = chosen == all.end() || options.slot.empty() ? nullptr : &*chosen;
    maker.game(slot, all.size());
    maker.person();
    if (options.animations) maker.animations(slot);
    maker.toon();
    if (options.hair) maker.hair();
    maker.face();
    if (options.collision) maker.collision();
    if (facts.toonMaterials || !maker.import.materials.empty()) maker.scene();
    maker.weight();
    maker.license();
    maker.write(file, importText(maker.import));
    std::erase_if(out.changes, [](const Change& c) { return c.existed ? c.before == c.after : c.after.empty(); });
    return out;
}

namespace {
bool put(const std::string& project, const std::string& file, const std::string& text, bool exists) {
    const std::string full = projectFile(project, file);
    std::error_code ec;
    if (!exists) return std::filesystem::remove(pathOf(full), ec), !ec;
    std::filesystem::create_directories(pathOf(full).parent_path(), ec);
    return mkcontract::writeFile(full, text);
}
} // namespace

std::string apply(const std::string& project, const std::vector<Change>& changes) {
    for (size_t i = 0; i < changes.size(); ++i) {
        const Change& c = changes[i];
        if (put(project, c.file, c.after, true)) continue;
        for (size_t back = i; back-- > 0;) put(project, changes[back].file, changes[back].before, changes[back].existed);
        return trf("Cannot write %s", c.file.c_str());
    }
    return {};
}

std::string undo(const std::string& project, const std::vector<Change>& changes, std::vector<std::string>& kept) {
    for (size_t i = changes.size(); i-- > 0;) {
        const Change& c = changes[i];
        std::string now;
        if (!mkcontract::readFile(projectFile(project, c.file), now)) now.clear();
        if (now != c.after) kept.push_back(c.file);
        else if (!put(project, c.file, c.before, c.existed)) return trf("Cannot write %s", c.file.c_str());
    }
    return {};
}

} // namespace mkrender::tool::character
