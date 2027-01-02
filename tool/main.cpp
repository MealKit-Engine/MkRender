// MkRender executable: SDL3 window, mkrender drawing into it (DX12 or Vulkan, the backend MkRender was built with),
// Dear ImGui panels drawn by mkrhi's ImGui backend. The actual screen is App (scene editor).
//   MkRender [--project <MealKit project folder>] [--file <.scene|.gltf|.glb|.vrm>] [file] [--select <id>[,<id>...]]
//            [--command <name>] [--palette <text>] [--coedit-host <port> | --coedit-lan <port> | --coedit-join <host:port> [--coedit-token <text>]] [--script <file>] [--window-rect x,y,w,h] [--no-present]
//            [--lighting pbr|toon|unlit] [--debug-layer] [--frames N --capture <png>] [--bake-probes] [--grading-capture] [--editor-play] [--window <name>] [--graph <name>] [--anim-graph] [--lang <code>] [--render-golden <shots.txt> <folder>] [--version]
//   MkRender --check-terrain <file.png|file.scatter>   decodes and encodes with mkterrain: "TERRAIN same" when the bytes come back
//   MkRender --check-edits ...            every frame, the scene must equal the scene text of the last check plus the edit ops recorded since (always on in debug builds)
//   MkRender --write <file.scene|file.prefab under assets> --from <text file> --project <folder> [--base <text file>] [--dry-run]   the whole new
//            text of the file, checked first; --undo-write <file> --project <folder> [--dry-run] takes the last one back (mkcontract/Write.h)
//   MkRender --setup-character <model> --project <folder> [--character-slot <setting>|none] [--dry-run]   makes the model a character of the game
//            (CharacterSetup.h) and lists what is left to do by hand; a model outside the project is copied into it first
//   MkRender --check-files --project <folder>   the same check of every scene and prefab, --check-file <file> of one, writing nothing
//   MkRender [--project <folder>] --merge <base.scene> <ours.scene> <theirs.scene>   three-way merge by object into the ours file (SceneMerge.h);
//            exit 1 when both changed the same value (listed, ours kept). For git: .gitattributes "*.scene merge=mkscene",
//            git config merge.mkscene.driver "MkRender --merge %O %A %B"
//   MkRender --check-scene <file.scene>   reads and writes the scene in memory: "SCENE same" when the text comes back
//            unchanged, "SCENE equal" when only float text differs (old %.9g files), else the first differing line (exit 1)
#include "App.h"
#include "AssetImport.h"
#include "CharacterSetup.h"
#include "SceneMerge.h"
#include "WriteCheck.h"


#include <mkcontract/Files.h>
#include <mkcontract/References.h>
#include <mkkit/AssetDrag.h>
#include <mkkit/Crash.h>
#include <mkkit/AppFrame.h>
#include <mkkit/Caption.h>
#include <mkkit/Strings.h>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace {

mkrender::tool::App* g_app = nullptr;
SDL_Window* g_window = nullptr; // only a run with a person at it: a message box would stop a script

void logLine(mkrhi::LogLevel level, const char* message, void*) {
    static const char* names[] = {"info", "warn", "error", "fatal"};
    const std::string line = std::string("[") + names[static_cast<int>(level)] + "] " + message;
    if (g_app) g_app->log(line);
    else SDL_Log("%s", line.c_str());
    // A fatal message ends the program when this returns (most often a graphics driver that stopped or was updated): the unsaved
    // work is written now rather than at the next autosave, and the user is told why the window goes
    if (level != mkrhi::LogLevel::Fatal || !g_app || !g_window) return;
    static bool once = false; // keeping the work may log again
    if (once) return;
    once = true;
    const bool kept = g_app->keepNow();
    const std::string text = std::string(mkkit::tr("The graphics device stopped, so MkRender has to close.")) + "\n\n" +
                             (kept ? mkkit::tr("Unsaved work is kept and offered at the next start.")
                                   : mkkit::tr("Your unsaved work could not be written. An earlier copy may be offered at the next start.")) +
                             "\n\n" + message;
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MkRender", text.c_str(), g_window);
}

// --check-terrain <file.png|file.scatter>: decode + encode with mkterrain, "TERRAIN same" when the bytes come back unchanged
// (files the engine or the editor wrote), else "TERRAIN differs" (exit 1)
int checkTerrain(const std::string& path) {
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error, again;
    if (path.size() > 8 && path.compare(path.size() - 8, 8, ".scatter") == 0) {
        std::vector<mkrender::ScatterInstance> items;
        if (!mkrender::readScatter(bytes, items, error)) return std::printf("TERRAIN FAIL %s\n", error.c_str()), 1;
        again = mkrender::scatterText(items);
        std::string lf; // not "unix": a predefined macro on Linux
        for (char c : bytes)
            if (c != '\r') lf += c;
        std::printf("TERRAIN %s (%zu instances)\n", again == lf ? "same" : "differs", items.size());
        return again == lf ? 0 : 1;
    }
    mkrender::Heightmap map;
    if (!mkrender::decodeHeightmap(reinterpret_cast<const mkrender::u8*>(bytes.data()), bytes.size(), map, error))
        return std::printf("TERRAIN FAIL %s\n", error.c_str()), 1;
    const std::vector<mkrender::u8> png = mkrender::encodeHeightmap(map);
    const bool same = std::string(png.begin(), png.end()) == bytes;
    mkrender::Heightmap back; // another encoder (a script, an image editor): the samples must still come back
    const bool sameSamples = mkrender::decodeHeightmap(png.data(), png.size(), back, error) && back.samples == map.samples;
    std::printf("TERRAIN %s (%u x %u samples)\n", same ? "same" : sameSamples ? "same samples (other encoder)" : "differs", map.size, map.size);
    return sameSamples ? 0 : 1;
}

int checkScene(const std::string& path) {
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    std::string original((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string text;
    for (char c : original)
        if (c != '\r') text += c;
    // Older formats (scene 2..4, extra comment lines) are upgraded when written, like the engine does: only check that
    // what's written reads back to itself
    {
        std::istringstream lines(text);
        std::string l;
        unsigned version = 0;
        int comments = 0;
        while (std::getline(lines, l)) {
            if (l.rfind("@format scene ", 0) == 0) version = static_cast<unsigned>(std::strtoul(l.c_str() + 14, nullptr, 10));
            else if (!l.empty() && l[0] == '#') ++comments;
        }
        if (version != mkrender::tool::kSceneFormatVersion || comments != 1) {
            mkrender::tool::Scene scene, again;
            std::string error;
            if (!mkrender::tool::readScene(text, scene, error, nullptr)) {
                std::printf("SCENE FAIL %s: %s\n", path.c_str(), error.c_str());
                return 1;
            }
            const std::string written = mkrender::tool::writeScene(scene);
            const bool stable = mkrender::tool::readScene(written, again, error, nullptr) && mkrender::tool::writeScene(again) == written;
            std::printf("SCENE %s %s (format %u, %zu objects; written as format %u)\n", stable ? "upgraded" : "FAIL", path.c_str(), version,
                        scene.entities.size(), mkrender::tool::kSceneFormatVersion);
            return stable ? 0 : 1;
        }
    }
    mkrender::tool::Scene scene;
    std::string error;
    std::vector<std::string> warnings;
    if (!mkrender::tool::readScene(text, scene, error, &warnings)) {
        std::printf("SCENE FAIL %s: %s\n", path.c_str(), error.c_str());
        return 1;
    }
    for (const std::string& w : warnings) std::printf("  warning: %s\n", w.c_str());
    const std::string written = mkrender::tool::writeScene(scene);
    if (written == text) {
        std::printf("SCENE same %s (%zu objects)\n", path.c_str(), scene.entities.size());
        return 0;
    }
    mkrender::tool::Scene again;
    if (mkrender::tool::readScene(written, again, error, nullptr) && mkrender::tool::writeScene(again) == written) {
        // Compare values: every line's words, numbers compared as floats
        std::istringstream a(text), b(written);
        std::string la, lb;
        int lineNo = 0;
        while (true) {
            const bool ga = static_cast<bool>(std::getline(a, la)), gb = static_cast<bool>(std::getline(b, lb));
            ++lineNo;
            if (!ga && !gb) break;
            if (ga != gb) {
                std::printf("SCENE FAIL %s: line counts differ at %d\n", path.c_str(), lineNo);
                return 1;
            }
            if (la == lb) continue;
            std::istringstream wa(la), wb(lb);
            std::string x, y;
            bool same = true;
            while (same) {
                const bool hx = static_cast<bool>(wa >> x), hy = static_cast<bool>(wb >> y);
                if (!hx || !hy) {
                    same = hx == hy;
                    break;
                }
                if (x == y) continue;
                char* ex = nullptr;
                char* ey = nullptr;
                const float fx = std::strtof(x.c_str(), &ex), fy = std::strtof(y.c_str(), &ey);
                same = *ex == '\0' && *ey == '\0' && fx == fy;
            }
            if (!same) {
                std::printf("SCENE FAIL %s:%d\n  file:    %s\n  written: %s\n", path.c_str(), lineNo, la.c_str(), lb.c_str());
                return 1;
            }
        }
        std::printf("SCENE equal %s (%zu objects, float text differs)\n", path.c_str(), scene.entities.size());
        return 0;
    }
    std::printf("SCENE FAIL %s: written text doesn't read back the same\n", path.c_str());
    return 1;
}

// --check-prefabs <project>: what is wrong with the links of its scenes and prefabs, and which are behind (exit code 1 if any).
// --update-prefabs <project>: writes those that are behind. Without a window: for a build or after a pull
int prefabFiles(const std::string& project, bool write) {
    using namespace mkrender::tool;
    const auto path8 = [](const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); };
    const std::filesystem::path assets = path8(project) / "assets";
    std::error_code ec;
    if (!std::filesystem::is_directory(assets, ec)) return std::printf("PREFABS FAIL no assets folder in %s\n", project.c_str()), 1;
    const auto read = [&](const std::string& file, std::string& text) {
        std::ifstream in(assets / path8(file), std::ios::binary);
        if (!in) return false;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    };
    std::vector<std::string> prefabs, scenes;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(assets, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::u8string name = entry.path().lexically_relative(assets).generic_u8string();
        const std::string file(name.begin(), name.end());
        if (entry.path().extension() == ".prefab") prefabs.push_back(file);
        if (entry.path().extension() == ".scene") scenes.push_back(file);
    }
    std::sort(prefabs.begin(), prefabs.end());
    std::sort(scenes.begin(), scenes.end());
    PrefabLibrary library(read);
    int problems = 0, behind = 0;
    const auto save = [&](const std::string& file, const std::string& text) {
        ++behind;
        std::printf("  %s %s\n", write ? "updated" : "behind its prefabs:", file.c_str());
        if (!write) return;
        std::ofstream out(assets / path8(file), std::ios::binary);
        out << text;
        out.close();
        if (!out) ++problems, std::printf("  cannot write %s\n", file.c_str());
    };
    for (const std::string& file : prefabs) {
        const Scene* prefab = library.get(file);
        if (!prefab) ++problems, std::printf("  %s: %s\n", file.c_str(), library.error(file).c_str());
        else if (library.stale(file)) save(file, writePrefab(prefab->entities));
    }
    for (const std::string& file : scenes) {
        std::string text, error;
        Scene scene;
        if (!read(file, text) || !readScene(text, scene, error, nullptr)) {
            ++problems;
            std::printf("  %s: %s\n", file.c_str(), error.c_str());
            continue;
        }
        const Scene before = scene;
        std::vector<std::string> missing;
        if (updateScene(scene, library, &missing) > 0) {
            if (!write) // what exactly: an update takes values back that were changed without an override line
                for (const std::string& what : checkLinks(before, library)) std::printf("  %s: %s\n", file.c_str(), what.c_str());
            save(file, writeScene(scene));
        }
        problems += static_cast<int>(missing.size());
        for (const std::string& what : missing) std::printf("  %s: %s\n", file.c_str(), what.c_str());
    }
    const bool bad = problems > 0 || (!write && behind > 0);
    std::printf("PREFABS %s (%zu prefabs, %zu scenes, %d %s, %d problems)\n", bad ? "FAIL" : "ok", prefabs.size(), scenes.size(), behind, write ? "updated" : "behind", problems);
    return bad ? 1 : 0;
}

// --setup-character <model>: the Character Setup window without a window. A model from outside the project is copied into assets/models first.
// slot: the game's setting for it ("pawn.playerModel"), "" the player's, "none" none. dryRun: says what it would do. Exit code 1 if it can't
int setUpCharacter(const std::string& project, const std::string& model, const std::string& slot, bool dryRun) {
    using namespace mkrender::tool;
    const auto fail = [](const std::string& why) { return std::printf("CHARACTER FAIL %s\n", why.c_str()), 1; };
    std::error_code ec;
    const std::string assets = mkcontract::joinPath(project, "assets");
    if (project.empty() || !std::filesystem::is_directory(mkcontract::pathOf(assets), ec)) return fail("name the project with --project <folder>");
    std::string asset = model, source = mkcontract::joinPath(assets, model);
    if (!mkcontract::pathExists(source) || mkcontract::pathOf(model).is_absolute()) {
        source = model;
        const std::filesystem::path inside = std::filesystem::relative(mkcontract::pathOf(model), mkcontract::pathOf(assets), ec);
        asset = ec ? std::string() : mkcontract::utf8Of(inside);
        std::replace(asset.begin(), asset.end(), '\\', '/');
        if (asset.empty() || asset.starts_with("..") || inside.is_absolute()) { // from outside
            const assetimport::Plan copy = assetimport::plan(model, assets, assetimport::homeFolder(model));
            if (!copy.error.empty()) return fail(copy.error);
            if (copy.clash) return fail(copy.asset + " is there already and differs: rename one of the two");
            asset = copy.asset;
            std::printf("%s %s\n", dryRun ? "would copy it to" : "copied to", ("assets/" + asset).c_str());
            if (!dryRun) {
                if (const std::string error = assetimport::apply(copy, assets); !error.empty()) return fail(error);
                source = mkcontract::joinPath(assets, asset);
            }
        }
    }
    ModelData data;
    std::string error;
    if (!loadGltf(source, data, error)) return fail(error);
    character::Options options;
    const std::vector<character::Slot> slots = character::projectSlots(project);
    if (slot.empty() && !slots.empty()) options.slot = slots.front().model;
    if (!slot.empty() && slot != "none") {
        if (std::none_of(slots.begin(), slots.end(), [&](const character::Slot& s) { return s.model == slot; })) {
            std::string known;
            for (const character::Slot& s : slots) known += " " + s.model;
            return fail("the game has no character setting " + slot + "; it has:" + (known.empty() ? " none" : known));
        }
        options.slot = slot;
    }
    const character::Plan plan = character::plan(project, character::factsOf(asset, data, vrmAbout(source)), options);
    if (!plan.error.empty()) return fail(plan.error);
    for (const character::Change& c : plan.changes) std::printf("%s %s\n", dryRun ? "would write" : "wrote", c.file.c_str());
    if (!dryRun)
        if (const std::string why = character::apply(project, plan.changes); !why.empty()) return fail(why);
    int hand = 0;
    for (const character::Note::Kind kind : {character::Note::Hand, character::Note::Done, character::Note::Info})
        for (const character::Note& n : plan.notes)
            if (n.kind == kind) {
                hand += kind == character::Note::Hand;
                std::printf("%s [%s] %s\n", kind == character::Note::Hand ? "BY HAND" : kind == character::Note::Done ? "done" : "note", n.id.c_str(), n.text.c_str());
            }
    std::printf("CHARACTER ok %s (%zu files, %d things left to do by hand)\n", asset.c_str(), plan.changes.size(), hand);
    return 0;
}

} // namespace

// What a --script run leaves out, because the script plays the mouse and the keys itself: a window that opens beside this one takes the focus,
// which would let go of the keys and buttons the script holds
static bool desktopInput(Uint32 type) {
    return (type >= SDL_EVENT_KEY_DOWN && type <= SDL_EVENT_TEXT_INPUT) || (type >= SDL_EVENT_MOUSE_MOTION && type <= SDL_EVENT_MOUSE_WHEEL) ||
           type == SDL_EVENT_WINDOW_MOUSE_LEAVE || type == SDL_EVENT_WINDOW_FOCUS_LOST;
}

namespace {

// --help. Windows: these are programs without a console, and SDL_Log reaches the one they were started from
const char* const kHelp = R"HELP(Usage: MkRender [options] [file.scene|.gltf|.glb|.vrm]

Window:
  --project <folder>      open this MealKit project
  --file <asset>          open a file of the project's assets
  --select <id>[,<id>...] select objects
  --window <name>         bring that window to the front
  --graph <name>, --anim-graph, --animation, --cutscene   open that editor
  --lighting <pbr|toon|unlit>;  --view-mode <n> (0 lit .. 16 texel density)
  --editor-play           ask the project's running editor to play the scene
  --coedit-host <port> | --coedit-lan <port> | --coedit-join <host:port>  [--coedit-token <text>]
  --lang <code>           language of this run (en, ko, ...)
  --theme <name>          dark, light, contrast or system
  --ui-scale <percent>    size of text and controls;  --text-size <percent>
  --size <w>x<h>          window size
  --command <name>        run a command once the window is up (may repeat)
  --palette <text>        open the command palette with this text
  --frames <n>            quit after n frames;  --capture <png> saves the last one;  --hidden never shows the window
  --click <x>,<y>, --press <key>   with --frames: input for screen checks
  --version               print the version
  --help, -h              print this

Without a window, in every tool:
  --uses <asset> --project <folder>                 where the project names it
  --rename-asset <asset> --to <new path> --project <folder> [--dry-run] [--anyway]
  --undo-rename --project <folder> [--dry-run]      takes the last rename back

Files without a window:
  --write <file.scene|file.prefab> --from <text file> --project <folder> [--base <text file>] [--dry-run]
                          the whole new text of a file, checked first
  --undo-write <file.scene|file.prefab> --project <folder> [--dry-run]
  --check-files --project <folder>    the same check of every file, writing nothing
  --check-file <file.scene|file.prefab> --project <folder>
  --merge <base.scene> <ours.scene> <theirs.scene>  three-way merge into ours (git merge driver)
  --check-scene <file.scene>          does reading and writing keep the text
  --check-terrain <file.png|.scatter> does decoding and encoding keep the bytes
  --check-prefabs <folder>            wrong or outdated prefab links
  --update-prefabs <folder>           write those that are behind
  --setup-character <model> --project <folder> [--character-slot <setting>|none] [--dry-run]
                          animations, toon look, hair, collision and the game's setting for a model with a skeleton;
                          lists what is left to do by hand

For tests:
  --debug-layer, --check-edits, --no-present, --window-rect <x,y,w,h>, --script <file>,
  --pixel <x,y>, --bake-probes, --grading-capture, --render-golden <shots.txt> <folder>
)HELP";

bool printedHelp(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") != 0 && std::strcmp(argv[i], "-h") != 0) continue;
#ifdef _WIN32
        SDL_Log("%s", kHelp);
#else
        std::fputs(kHelp, stdout);
#endif
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (printedHelp(argc, argv)) return 0;
    if (const int code = mkcontract::runReferences(argc, argv); code >= 0) return code; // --uses, --rename-asset, --undo-rename: no window
    std::string project, file;
    bool fileIsAsset = false; // the file came from --file (relative to the project's assets), not a plain argument
    std::string focusWindow; // --window Assets: that window in front
    bool animation = false, animGraph = false, cutscene = false;
    std::string graphName;   // --graph <name>: the Material Graph window with assets/shaders/<name>.matgraph
    std::string goldenShots, goldenOut; // --render-golden <shots.txt> <folder>: the engine's graphics regression shots, saved as <name>.png
    bool editorPlay = false; // --editor-play: ask the project's running editor to play the scene once it's found
    bool bakeProbes = false, gradingCapture = false; // --bake-probes, --grading-capture: run once after opening (with --frames for scripts)
    bool debugLayer = false;
    int lighting = -1;
    int viewMode = 0; // --view-mode: render::DebugView (0 lit)
    int coeditHost = -1;          // --coedit-host <port> (this computer only), --coedit-lan <port> (other computers too, with a room token)
    bool coeditLan = false;
    bool noPresent = false;     // --no-present: run the frames (UI, scripts, network) without drawing: tests with several windows, whose covered ones get no frames from the compositor
    int windowRect[4] = {-1, -1, 0, 0}; // --window-rect x,y,w,h: where the window is and how big (several windows side by side in tests: a covered window does not get frames)
    std::string coeditToken;      // --coedit-token <text>: the room token to join with (or to host with: else one is made)
    std::string coeditJoin, scriptFile; // --coedit-join <host:port>, --script <file> (test script, one line a frame: CoeditApp.cpp)
    bool checkEdits = false;      // --check-edits: compare the scene with the recorded edit ops every frame (always on in debug builds)
    int pixelX = -1, pixelY = -1; // --pixel x,y: pixel inspector at that window pixel
    // --frames, --capture, --lang, --select 5 or 5,7,9 (mkkit/AppFrame.h)
    mkkit::CommonArgs common;
    std::string character, characterSlot; // --setup-character <model>, --character-slot <setting>
    bool dryRun = false;
    mkcontract::WriteJob write; // --write <file> --from <text file>, --undo-write <file>
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--dry-run") == 0) dryRun = true; // --write reads it too
        if (common.take(i, argc, argv) || write.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) { file = argv[++i]; fileIsAsset = true; }
        else if (std::strcmp(argv[i], "--debug-layer") == 0) debugLayer = true;
        else if (std::strcmp(argv[i], "--check-edits") == 0) checkEdits = true;
        else if (std::strcmp(argv[i], "--coedit-host") == 0 && i + 1 < argc) coeditHost = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--no-present") == 0) noPresent = true;
        else if (std::strcmp(argv[i], "--window-rect") == 0 && i + 1 < argc) std::sscanf(argv[++i], "%d,%d,%d,%d", &windowRect[0], &windowRect[1], &windowRect[2], &windowRect[3]);
        else if (std::strcmp(argv[i], "--coedit-lan") == 0 && i + 1 < argc) coeditHost = std::atoi(argv[++i]), coeditLan = true;
        else if (std::strcmp(argv[i], "--coedit-token") == 0 && i + 1 < argc) coeditToken = argv[++i];
        else if (std::strcmp(argv[i], "--coedit-join") == 0 && i + 1 < argc) coeditJoin = argv[++i];
        else if (std::strcmp(argv[i], "--script") == 0 && i + 1 < argc) scriptFile = argv[++i];
        else if (std::strcmp(argv[i], "--bake-probes") == 0) bakeProbes = true;
        else if (std::strcmp(argv[i], "--grading-capture") == 0) gradingCapture = true;
        else if (std::strcmp(argv[i], "--editor-play") == 0) editorPlay = true;
        else if (std::strcmp(argv[i], "--window") == 0 && i + 1 < argc) focusWindow = argv[++i];
        else if (std::strcmp(argv[i], "--cutscene") == 0) cutscene = true; // the Cutscene window
        else if (std::strcmp(argv[i], "--animation") == 0) animation = true; // the Animation window
        else if (std::strcmp(argv[i], "--anim-graph") == 0) animGraph = true; // the Animation Graph window
        else if (std::strcmp(argv[i], "--graph") == 0 && i + 1 < argc) graphName = argv[++i];
        else if (std::strcmp(argv[i], "--render-golden") == 0 && i + 2 < argc) goldenShots = argv[++i], goldenOut = argv[++i];
        else if (std::strcmp(argv[i], "--check-scene") == 0 && i + 1 < argc) return checkScene(argv[++i]);
        else if (std::strcmp(argv[i], "--merge") == 0 && i + 3 < argc) {
            std::string error; // the game's kinds, for fields that name another object
            if (!project.empty()) mkrender::tool::loadKinds(project + "/build/editor/kinds.txt", error);
            return mkrender::tool::mergeSceneFiles(argv[i + 1], argv[i + 2], argv[i + 3]);
        }
        else if (std::strcmp(argv[i], "--check-prefabs") == 0 && i + 1 < argc) return prefabFiles(argv[++i], false);
        else if (std::strcmp(argv[i], "--update-prefabs") == 0 && i + 1 < argc) return prefabFiles(argv[++i], true);
        else if (std::strcmp(argv[i], "--setup-character") == 0 && i + 1 < argc) character = argv[++i];
        else if (std::strcmp(argv[i], "--character-slot") == 0 && i + 1 < argc) characterSlot = argv[++i];
        else if (std::strcmp(argv[i], "--check-terrain") == 0 && i + 1 < argc) return checkTerrain(argv[++i]);
        else if (std::strcmp(argv[i], "--pixel") == 0 && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &pixelX, &pixelY);
        else if (std::strcmp(argv[i], "--view-mode") == 0 && i + 1 < argc) viewMode = std::atoi(argv[++i]); // 0 lit .. 16 texel density (render::DebugView)
        else if (std::strcmp(argv[i], "--lighting") == 0 && i + 1 < argc) {
            const std::string v = argv[++i];
            lighting = v == "toon" ? 1 : v == "unlit" ? 2 : 0;
        } else if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("MkRender %s (%s)\n", MKRENDER_VERSION, mkrhi::backendName());
            return 0;
        } else if (argv[i][0] != '-') { file = argv[i]; fileIsAsset = false; }
    }
    if (write.asked()) {
        write.project = project;
        return mkcontract::runWrite(write, {{".scene", ".prefab"}, [&](const std::string& text) { return mkrender::tool::writeFindings(project, write.file, text); }});
    }
    if (!character.empty()) {
        if (!common.lang.empty()) mkkit::setLanguage(common.lang);
        return setUpCharacter(project, character, characterSlot, dryRun);
    }
    mkrhi::setLog(logLine);

    mkkit::preferVideoDriver(common);
    // Not in the runs that only take pictures: scripts read how those end
    const bool forUser = common.frames == 0 && goldenShots.empty();
    const std::string crashReport = forUser ? mkkit::installCrashReports("MkRender", MKRENDER_VERSION, mkkit::prefDir("MkRender")) : std::string();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    mkkit::startLook(common);
    const float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    // Golden shots: 1600 x 900 pixels like the editor's reference images
    const int windowW = goldenShots.empty() ? static_cast<int>(1500 * scale) : 1600;
    const int windowH = goldenShots.empty() ? static_cast<int>(900 * scale) : 900;
    SDL_Window* window = SDL_CreateWindow("MkRender", windowW, windowH,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!window) {
        SDL_Log("Cannot create the window: %s", SDL_GetError());
        return 1;
    }
    mkkit::setWindowIcon(window, kAppIconPng, sizeof(kAppIconPng));
    if (!goldenShots.empty()) { // window units may not be pixels (high pixel density): make the pixel size 1600 x 900
        int px = 0, py = 0;
        SDL_GetWindowSizeInPixels(window, &px, &py);
        if (px > 0 && py > 0 && (px != 1600 || py != 900)) SDL_SetWindowSize(window, 1600 * 1600 / px, 900 * 900 / py);
    }
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    if (windowRect[2] > 0 && windowRect[3] > 0) {
        SDL_SetWindowSize(window, windowRect[2], windowRect[3]);
        SDL_SetWindowPosition(window, windowRect[0], windowRect[1]);
    }
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);

    const std::string prefDir = mkkit::prefDir("MkRender");
    mkrender::RendererDesc desc;
#if defined(_WIN32)
    desc.window = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(__linux__)
    mkrhi::XlibWindow xlibWindow;
    xlibWindow.display = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    xlibWindow.window = static_cast<unsigned long>(SDL_GetNumberProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    xlibWindow.waylandDisplay = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    xlibWindow.waylandSurface = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    desc.window = &xlibWindow;
#endif
    desc.width = static_cast<mkrender::u32>(pw);
    desc.height = static_cast<mkrender::u32>(ph);
    desc.debugLayer = debugLayer;
    desc.pipelineCache = prefDir;
    desc.debugViews = true; // View > View Mode (the engine editor's view modes)
    mkrender::Renderer renderer;
    if (!renderer.init(desc)) {
        const std::string why = std::string("The renderer could not start: ") + renderer.initError();
        std::fprintf(stderr, "%s\n", why.c_str());
        if (forUser) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MkRender", why.c_str(), window); // a script has nobody to close it
        return 1;
    }
    mkkit::applyDarkCaption(window);
    if (!common.hidden && goldenShots.empty()) SDL_ShowWindow(window);

    mkkit::ContextDesc context;
    context.docking = true;
    context.keepLayout = forUser;
    context.layoutDir = prefDir;
    context.scale = scale;
    const mkkit::Fonts& fonts = mkkit::createContext(context);
    ImGui_ImplSDL3_InitForOther(window);
    mkrhi::imguiInit(renderer.device());

    mkrender::tool::App app;
    g_app = &app;
    if (forUser) g_window = window;
    app.iconFont = fonts.icons;
    app.languageOverride = common.lang; // before init: it loads the language
    app.setKeepPrefs(scriptFile.empty() && goldenShots.empty()); // regression shots look the same whatever this PC's View settings are, and leave them alone
    app.init(window, renderer);
    app.buildCommands(forUser ? prefDir : std::string());
    app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
    app.log(std::string("MkRender ") + MKRENDER_VERSION + ", " + mkrhi::backendName() + ", " + renderer.adapterName());
    // Hosts pass `--file` relative to the project's assets folder (MealKit-Contract "Opening a tool"), and start us in our own folder
    if (fileIsAsset && !project.empty()) {
        std::error_code ec;
        const std::u8string p8(project.begin(), project.end()), f8(file.begin(), file.end());
        const std::filesystem::path asset = std::filesystem::path(p8) / "assets" / std::filesystem::path(f8);
        if (std::filesystem::is_regular_file(asset, ec)) {
            const auto u8 = asset.u8string();
            file.assign(u8.begin(), u8.end());
        }
    }
    if (checkEdits) app.setEditCheck(true);
    if (!project.empty() && file.empty()) app.openProject(project);
    else if (!file.empty()) app.openFile(file);
    if (lighting >= 0) app.setLightingModel(static_cast<mkrender::LightingModel>(lighting));
    if (viewMode > 0 && viewMode < static_cast<int>(mkrender::DebugView::Count)) app.setDebugView(static_cast<mkrender::DebugView>(viewMode));
    if (pixelX >= 0 && pixelY >= 0) app.setPixelInspect(pixelX, pixelY);
    for (const char* c = common.select.c_str(); *c;) {
        char* end = nullptr;
        const unsigned long id = std::strtoul(c, &end, 10);
        if (end == c) break;
        if (c == common.select.c_str()) app.select(static_cast<mkrender::u32>(id));
        else app.addToSelection(static_cast<mkrender::u32>(id));
        c = *end == ',' ? end + 1 : end;
    }
    if (coeditHost >= 0) app.coeditHost(static_cast<unsigned>(coeditHost), coeditLan, coeditToken);
    else if (!coeditJoin.empty()) app.coeditJoin(coeditJoin, coeditToken);
    if (!scriptFile.empty()) app.loadScript(scriptFile);
    if (bakeProbes) app.bakeProbes();
    if (gradingCapture) app.requestGradingCapture();
    app.linkPlayWhenReady = editorPlay;
    app.focusWindow = focusWindow;
    if (!graphName.empty()) app.showMatGraph(graphName);
    if (animation) app.showAnimation();
    if (animGraph) app.showAnimGraph();
    if (cutscene) app.showCutscene();
    app.showCrash(crashReport);

    // --render-golden: "name scene x y z yaw pitch [pbr|toon|unlit]" lines (MealKit engine/tests/golden/shots.txt), scenes relative to the project's assets
    struct Shot {
        std::string name, scene, lighting;
        mkrender::Vec3 eye;
        float yaw = 0, pitch = 0;
    };
    std::vector<Shot> shots;
    int goldenExit = 0;
    if (!goldenShots.empty()) {
        std::ifstream in(std::filesystem::path(std::u8string(goldenShots.begin(), goldenShots.end())));
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#' || line[0] == '\r') continue;
            std::istringstream ls(line);
            Shot s;
            if (ls >> s.name >> s.scene >> s.eye.x >> s.eye.y >> s.eye.z >> s.yaw >> s.pitch) {
                ls >> s.lighting;
                shots.push_back(s);
            }
        }
        if (shots.empty() || project.empty()) {
            std::printf("GOLDEN no shots in %s (or no --project)\n", goldenShots.c_str());
            return 1;
        }
        std::filesystem::create_directories(std::filesystem::path(std::u8string(goldenOut.begin(), goldenOut.end())));
    }
    constexpr long kGoldenFrames = 6; // models, terrain and HDRIs are uploaded in the first frame
    size_t goldenIndex = 0;
    long goldenFrame = 0;
    const std::string defaultLighting = lighting == 1 ? "toon" : lighting == 2 ? "unlit" : "pbr";

    mkrender::DrawList list;
    Uint64 last = SDL_GetPerformanceCounter();
    std::string shownTitle;
    long frames = common.frames, frame = 0; // the last frame is saved as --capture
    const bool rests = frames == 0 && shots.empty() && scriptFile.empty(); // automated runs draw as fast as they can
    for (bool running = true; running;) {
        // Behind another window (a game, Blender, the engine) 15 pictures a second are enough to follow changes; input wakes it at once
        if (rests && !(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS)) SDL_WaitEventTimeout(nullptr, 66);
        renderer.waitForFrame(); // before the input is read: what the mouse does shows sooner
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (scriptFile.empty() || !desktopInput(event.type)) ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) app.requestQuit();
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) app.requestQuit();
            if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                renderer.resize(static_cast<mkrender::u32>(event.window.data1), static_cast<mkrender::u32>(event.window.data2));
            if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) app.dropFile(event.drop.data, event.drop.x, event.drop.y);
            if (event.type == SDL_EVENT_WINDOW_MOUSE_ENTER) mkkit::expectAssetDrop();
        }
        for (const std::string& file : mkkit::takeAssetDrop()) {
            float x = 0.0f, y = 0.0f;
            SDL_GetMouseState(&x, &y);
            app.dropFile(file, x, y);
        }
        if (app.canQuit()) break;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(50);
            continue;
        }
        app.openPending();
        const Uint64 now = SDL_GetPerformanceCounter();
        const double dt = static_cast<double>(now - last) / static_cast<double>(SDL_GetPerformanceFrequency());
        last = now;

        mkkit::updateLook(window, common, mkkit::Screen::Work);
        mkrhi::imguiNewFrame();
        ImGui_ImplSDL3_NewFrame();
        common.sendInputs(frame); // --click, --press
        ImGui::NewFrame();
        mkkit::updateAssetDrag();
        std::string goldenPng;
        if (!shots.empty()) { // graphics regression shot: open the scene, fixed camera, no UI
            const Shot& shot = shots[goldenIndex];
            if (goldenFrame == 0) {
                const std::string scene = project + "/assets/" + shot.scene;
                if (!app.openFile(scene)) {
                    std::printf("GOLDEN %s cannot open %s\n", shot.name.c_str(), shot.scene.c_str());
                    goldenExit = 1;
                    break;
                }
                const std::string l = shot.lighting.empty() ? defaultLighting : shot.lighting;
                app.setLightingModel(l == "toon" ? mkrender::LightingModel::Toon : l == "unlit" ? mkrender::LightingModel::Unlit : mkrender::LightingModel::Pbr);
                app.setShot(shot.eye, shot.yaw, shot.pitch);
            }
            if (goldenFrame + 1 == kGoldenFrames) {
                goldenPng = goldenOut + "/" + shot.name + ".png";
                app.saveScreenshot(goldenPng, false);
            }
        }
        app.frame(dt);
        ImGui::Render();
        if (!goldenPng.empty()) {
            const Shot& shot = shots[goldenIndex];
            std::printf("GOLDEN %s %ux%u -> %s\n", shot.name.c_str(), renderer.width(), renderer.height(), goldenPng.c_str());
        }
        if (!shots.empty() && ++goldenFrame == kGoldenFrames) {
            goldenFrame = 0;
            if (++goldenIndex == shots.size()) {
                frames = 1; // this frame is the last one (its capture is saved at endFrame)
                frame = 0;
            }
        }
        const bool lastFrame = frames > 0 && ++frame >= frames;
        if (lastFrame) {
            running = false;
            if (!common.capture.empty()) app.saveScreenshot(common.capture, true);
        }

        const std::string title = app.title();
        if (title != shownTitle) {
            SDL_SetWindowTitle(window, title.c_str());
            shownTitle = title;
        }
        list.clear();
        if (noPresent) {
            SDL_Delay(8);
            app.afterFrame();
            continue;
        }
        app.fill(list); // before beginFrame: may upload models and terrain
        if (renderer.beginFrame(app.frameParams())) {
            list.submit(renderer);
            app.renderOffscreen();
            renderer.beginOverlay();
            if (app.drawUi()) mkrhi::imguiRender(renderer.device());
            renderer.endFrame();
        }
        app.afterFrame();
    }

    renderer.waitIdle();
    if (!goldenShots.empty()) std::fflush(stdout);
    g_app = nullptr;
    g_window = nullptr;
    app.shutdown();
    mkrhi::imguiShutdown(renderer.device());
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    renderer.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return goldenExit;
}
