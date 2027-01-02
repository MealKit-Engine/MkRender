// MkRender window: the co-edit session (host / join dialog, notices, per-frame network) and the --script runner used to test it.
#include "App.h"
#include "AppShared.h"
#include "AssetOps.h"

#include <cstring>
#include "Strings.h"

#include <chrono>
#include <fstream>
#include <sstream>

namespace mkrender::tool {

std::string App::coeditHash() const {
    // Editors can join each other when they are the same version and know the same object kinds
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const std::string& s) {
        for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        h = (h ^ 0xFFu) * 1099511628211ull;
    };
    for (const KindInfo& k : kinds()) {
        mix(k.name);
        for (const KindField& f : k.fields) mix(f.path);
    }
    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
    return std::string("MkRender ") + MKRENDER_VERSION + " kinds " + hex;
}

void App::coeditNotice(const std::string& text) {
    m_coeditNotice = text;
    m_coeditNoticeUntil = m_time + 6.0;
    log(text);
}

// Brush data of a session: an Asset op changes a file in memory (heightmap, splat map, scatter file); the other editors apply the same op
static std::string brushHash(Assets& assets, const std::string& file, char kind) {
    if (kind == 'h') {
        const Heightmap* m = assets.heightmap(file);
        return m ? assetops::hashHeight(*m) : std::string();
    }
    if (kind == 's') {
        const Splatmap* m = assets.splatmap(file);
        return m ? assetops::hashSplat(*m) : std::string();
    }
    return assetops::hashScatter(assets.scatter(file).items);
}

// The file as this editor found it when the session first touched it; the first stroke of mine sends it, so the others can compare
void App::sendBrushBase(const std::string& file, char kind) {
    if (!m_edit.session() || m_brushBase.count(file)) return;
    const std::string hash = brushHash(m_assets, file, kind);
    if (hash.empty()) return;
    m_brushBase[file] = hash;
    m_edit.applyOpen(Op{OpType::Asset, 0, file, std::string(1, kind) + " " + hash, 0, "k"});
}

bool App::assetOp(const Op& op, Op* inv, bool apply) {
    if (op.how.size() != 1 || op.key.empty()) return false;
    const char how = op.how[0];
    if (how == 'k') { // somebody's start hash of this file: mine must be the same
        if (op.value.size() < 3 || !std::strchr("hst", op.value[0]) || op.value[1] != ' ') return false;
        const std::string mine = m_brushBase.count(op.key) ? m_brushBase[op.key] : brushHash(m_assets, op.key, op.value[0]);
        if (mine.empty()) return false;
        m_brushBase.emplace(op.key, mine);
        if (apply && mine != op.value.substr(2)) coeditNotice("Brush file " + op.key + " is not the same as another editor's: strokes may not match");
        if (inv) *inv = op;
        return true;
    }
    if (!m_brushBase.count(op.key)) { // first touch: the data is still as it was loaded
        const char kind = how == 'h' ? 'h' : how == 's' ? 's' : 't';
        const std::string hash = brushHash(m_assets, op.key, kind);
        if (!hash.empty()) m_brushBase[op.key] = hash;
    }
    assetops::Inverse back;
    SampleRect touched;
    bool changed = false, ok = false;
    if (how == 'h') {
        Heightmap* map = m_assets.heightmap(op.key);
        if (!map) return false;
        ok = assetops::applyHeight(*map, op.value, apply, &touched, &changed, inv ? &back : nullptr);
        if (ok && apply && changed) m_assets.heightmapEdited(op.key, touched);
    } else if (how == 's') {
        Splatmap* map = m_assets.splatmap(op.key);
        if (!map) return false;
        ok = assetops::applySplat(*map, op.value, apply, &touched, &changed, inv ? &back : nullptr);
        if (ok && apply && changed) m_assets.splatmapEdited(op.key, touched);
    } else if (apply) {
        ok = assetops::applyScatter(m_assets.scatterEdit(op.key).items, how, op.value, true, &changed, inv ? &back : nullptr);
    } else {
        std::vector<ScatterInstance> items = m_assets.scatter(op.key).items; // looked at, not changed
        ok = assetops::applyScatter(items, how, op.value, false, &changed, &back);
    }
    if (!ok) return false;
    if (inv && !apply && !changed) return false;
    if (inv && back.how) {
        *inv = op;
        inv->how = std::string(1, back.how);
        inv->value = back.value;
    }
    return true;
}

bool App::coeditBlocks(const char* what) {
    if (!m_coedit.active()) return false;
    coeditNotice(std::string(what) + " is not available during a co-edit session");
    return true;
}

bool App::coeditHost(unsigned port, bool lan, const std::string& token) {
    if (m_coedit.active()) return false;
    std::string error;
    m_assets.reloadScatter();
    const auto painted = [this](const std::string& file, char kind, mkcontract::coedit::PaintedFiles::Base& out) {
        if (kind != 't') return false; // the server needs only the painted samples of a map
        const ScatterEntry& layer = m_assets.scatter(file);
        if (!layer.error.empty()) return false;
        for (const ScatterInstance& s : layer.items) out.items.push_back({s.position.x, s.position.y, s.position.z, s.yaw, s.scale});
        return true;
    };
    if (!m_coedit.host(writeScene(m_scene), coeditHash(), static_cast<uint16_t>(port), lan, token, painted, error)) {
        coeditNotice("Cannot host: " + error);
        return false;
    }
    m_edit.reset();
    m_brushBase.clear();
    m_coedit.attach(m_edit);
    if (lan) say(trn("Co-edit: hosting on port %u, room token %s"), static_cast<unsigned>(m_coedit.port()), m_coedit.token().c_str());
    else say(trn("Co-edit: hosting on 127.0.0.1:%u"), static_cast<unsigned>(m_coedit.port()));
    return true;
}

bool App::coeditJoin(const std::string& address, const std::string& token) {
    if (m_coedit.active()) return false;
    std::string error, text;
    if (!m_coedit.join(address, coeditHash(), token, error, text)) {
        coeditNotice("Cannot join: " + error);
        return false;
    }
    Scene scene;
    std::vector<std::string> warnings;
    if (!readScene(text, scene, error, &warnings)) {
        m_coedit.stop();
        coeditNotice("Cannot read the host's scene: " + error);
        return false;
    }
    m_scene = std::move(scene);
    m_path.clear(); // saved under a name of my own (every editor keeps its own file)
    m_assets.discardEdits();
    m_assets.reloadScatter();
    m_brushEdits.clear();
    m_brushStroke = false;
    m_savedText = writeScene(m_scene);
    m_edit.reset();
    m_brushBase.clear();
    m_warnings = warnings;
    m_selected = 0;
    m_selection.clear();
    m_coedit.attach(m_edit);
    say(trn("Co-edit: joined %s (%u objects)"), address.c_str(), static_cast<unsigned>(m_scene.entities.size()));
    return true;
}

void App::coeditLeave() {
    if (!m_coedit.active()) return;
    m_coedit.stop();
    m_edit.reset();
    m_brushBase.clear(); // unconfirmed changes stay in the scene; the steps of the session do not carry over
    say(trn("Co-edit: left the session"));
}

void App::coeditFrame() {
    if (m_coedit.active()) {
        m_coedit.poll();
        if (!m_coedit.active()) m_edit.reset(); // the host went away: the scene stays as it is
        for (std::string n = m_coedit.takeNotice(); !n.empty(); n = m_coedit.takeNotice()) coeditNotice(n);
    }
    if (m_coedit.active()) {
        std::string selected;
        for (u32 id : m_selection) selected += (selected.empty() ? "" : ",") + std::to_string(id);
        m_coedit.setPresence(selected);
    }
    // Script: one line a frame, after the window is up
    if (m_script.empty() || m_scriptDone) return;
    if (m_scriptWait > 0) {
        --m_scriptWait;
        return;
    }
    const std::string line = m_script.front();
    static const bool trace = std::getenv("MKRENDER_SCRIPT_TRACE") != nullptr; // one line a second: where the script waits
    static int traced = 0;
    if (trace && ++traced % 60 == 0) {
        const Entity* one = m_scene.find(1);
        std::printf("SCRIPT-TRACE waiting at '%s' (unconfirmed %zu, entity 1 position %s)\n", line.substr(0, 40).c_str(), m_edit.unconfirmed(),
                    one ? floatsText(&one->position.x, 3).c_str() : "-");
        for (const auto& [cseq, op] : m_edit.unconfirmedWithNumbers()) std::printf("  unconfirmed cseq %u: %s\n", cseq, mkcontract::coedit::opText(op).substr(0, 80).c_str());
        std::fflush(stdout);
    }
    std::istringstream words(line);
    std::string word;
    words >> word;
    std::string rest;
    std::getline(words, rest);
    if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    const auto done = [&] { m_script.pop_front(); };
    if (word == "wait") {
        m_scriptWait = std::atoi(rest.c_str());
        done();
    } else if (word == "sleep") { // wall-clock milliseconds (frames can be slow when a window is covered)
        if (m_scriptSleepUntil == 0) m_scriptSleepUntil = SDL_GetTicks() + static_cast<Uint64>(std::atoi(rest.c_str()));
        if (SDL_GetTicks() >= m_scriptSleepUntil) {
            m_scriptSleepUntil = 0;
            done();
        }
    } else if (word == "wait-peers") { // until that many are in the session
        if (m_coedit.participants() >= static_cast<size_t>(std::atoi(rest.c_str()))) done();
    } else if (word == "wait-synced") { // until the server has confirmed everything of mine
        if (m_edit.unconfirmed() == 0) done();
    } else if (word == "wait-object") { // until an object exists (it came from another editor)
        if (m_scene.find(static_cast<u32>(std::atoi(rest.c_str())))) done();
    } else if (word == "wait-others") { // until that many other editors have said where they are
        if (m_coedit.others().size() >= static_cast<size_t>(std::atoi(rest.c_str()))) done();
    } else if (word == "wait-other-selects") { // until another editor has this object selected
        for (const auto& [peer, other] : m_coedit.others())
            for (size_t from = 0; from < other.text.size();) {
                const size_t comma = other.text.find(',', from);
                if (std::strtoul(other.text.c_str() + from, nullptr, 10) == static_cast<unsigned long>(std::atoi(rest.c_str()))) {
                    m_script.front() = "";
                    break;
                }
                from = comma == std::string::npos ? other.text.size() : comma + 1;
            }
        if (m_script.front().empty()) done();
    } else if (word == "select") {
        m_selection.clear();
        for (size_t from = 0; from < rest.size();) {
            const size_t comma = rest.find(',', from);
            m_selection.push_back(static_cast<u32>(std::strtoul(rest.c_str() + from, nullptr, 10)));
            from = comma == std::string::npos ? rest.size() : comma + 1;
        }
        m_selected = m_selection.empty() ? 0 : m_selection.back();
        done();
    } else if (word == "drag") { // drag <id> <x0> <x1> <frames>: the position moves along x one step a frame, like a gizmo drag (one undo step)
        std::istringstream args(rest);
        u32 id = 0;
        float x0 = 0, x1 = 0;
        int frames = 1;
        args >> id >> x0 >> x1 >> frames;
        const int step = m_scriptDrag++;
        const float x = x0 + (x1 - x0) * static_cast<float>(step + 1) / static_cast<float>(std::max(frames, 1));
        Op op;
        std::string error;
        char value[64];
        std::snprintf(value, sizeof(value), "%g 0 0", x);
        if (mkcontract::coedit::parseOp("set\t" + std::to_string(id) + "\tposition\t" + value, op, error)) m_edit.applyOpen(op);
        if (step + 1 >= frames) {
            m_edit.commit();
            m_scriptDrag = 0;
            done();
        }
        return;
    } else if (word == "wait-x") { // wait-x <id> <x>: until the object's position x has reached x (a followed drag may skip values between frames)
        std::istringstream args(rest);
        u32 id = 0;
        float x = 0;
        args >> id >> x;
        const Entity* e = m_scene.find(id);
        if (e && e->position.x >= x) done();
    } else if (word == "brush") { // brush <id> <x> <y> <z> <mode> <frames>: hold the brush on that point (mode: terrain brush 0..7, scatter 10 paint / 11 erase)
        std::istringstream args(rest);
        u32 id = 0;
        float x = 0, y = 0, z = 0;
        int mode = 0, frames = 1;
        args >> id >> x >> y >> z >> mode >> frames;
        if (m_scriptBrushFrames == 0) {
            m_selected = id;
            m_selection = {id};
            m_brushOn = true;
            if (mode < 10) m_brush = mode;
            else m_scatterErase = mode == 11;
            m_scriptBrush = {true, true, {x, y, z}};
        }
        if (++m_scriptBrushFrames > frames) {
            m_scriptBrush.on = false;
            m_scriptBrushFrames = 0;
            done();
        }
        return;
    } else if (word == "wait-height-above") { // wait-height-above <file> <x> <z> <hex>: until that sample is higher
        std::istringstream args(rest);
        std::string file, hex;
        u32 x = 0, z = 0;
        args >> file >> x >> z >> hex;
        const Heightmap* map = m_assets.heightmap(file);
        if (map && x < map->size && z < map->size && map->at(x, z) > static_cast<u16>(std::stoul(hex, nullptr, 16))) done();
    } else if (word == "wait-scatter-min") { // wait-scatter-min <file> <n>: until the scatter file has at least n instances
        std::istringstream args(rest);
        std::string file;
        size_t n = 0;
        args >> file >> n;
        if (m_assets.scatter(file).items.size() >= n) done();
    } else if (word == "newmaps") { // newmaps <heightmap> <splatmap>: flat brush files on disk (the start of a brush test)
        std::istringstream args(rest);
        std::string h, sp, error;
        int level = 1000;
        args >> h >> sp >> level;
        m_assets.createHeightmap(h, flatHeightmap(33, static_cast<u16>(level)));
        m_assets.createSplatmap(sp, flatSplatmap(32));
        if (!m_assets.saveEdits(error)) log("Script: " + error);
        done();
    } else if (word == "asset") { // asset <file> <how> <value...>: one Asset op as a step of its own
        std::istringstream args(rest);
        std::string file, how, value;
        args >> file >> how;
        args.ignore(1);
        std::getline(args, value);
        sendBrushBase(file, how == "h" ? 'h' : how == "s" ? 's' : 't');
        if (!m_edit.applyStep(Op{OpType::Asset, 0, file, value, 0, how})) log("Script: asset op not applied: " + line);
        done();
    } else if (word == "wait-height") { // wait-height <file> <x> <z> <hex>: until that sample has the value
        std::istringstream args(rest);
        std::string file, hex;
        u32 x = 0, z = 0;
        args >> file >> x >> z >> hex;
        const Heightmap* map = m_assets.heightmap(file);
        if (map && x < map->size && z < map->size && map->at(x, z) == static_cast<u16>(std::stoul(hex, nullptr, 16))) done();
    } else if (word == "wait-scatter") { // wait-scatter <file> <n>: until the scatter file has n instances
        std::istringstream args(rest);
        std::string file;
        size_t n = 0;
        args >> file >> n;
        if (m_assets.scatter(file).items.size() == n) done();
    } else if (word == "dump") { // dump h|s|t <file> <out>: the file as this window has it now
        std::istringstream args(rest);
        std::string kind, file, out;
        args >> kind >> file >> out;
        std::string bytes;
        if (kind == "h") {
            if (const Heightmap* m = m_assets.heightmap(file)) {
                const std::vector<u8> png = encodeHeightmap(*m);
                bytes.assign(png.begin(), png.end());
            }
        } else if (kind == "s") {
            if (const Splatmap* m = m_assets.splatmap(file)) {
                const std::vector<u8> png = encodeSplatmap(*m);
                bytes.assign(png.begin(), png.end());
            }
        } else {
            bytes = scatterText(m_assets.scatter(file).items);
        }
        std::ofstream(out, std::ios::binary) << bytes;
        done();
    } else if (word == "wait-line") { // until "<id> <key> <value>" (tab separated, the line as the scene writer writes it) is there
        std::istringstream args(rest);
        u32 id = 0;
        args >> id;
        std::string key, value;
        args.ignore(1);
        std::getline(args, key, '|');
        std::getline(args, value);
        const Entity* e = m_scene.find(id);
        bool found = false;
        if (e)
            for (const auto& [k, v] : entityLines(*e))
                if (k == key && v == value) found = true;
        if (found) done();
    } else if (word == "host") {
        coeditHost(static_cast<unsigned>(std::atoi(rest.c_str())));
        done();
    } else if (word == "join") {
        coeditJoin(rest);
        done();
    } else if (word == "drop") { // the network breaks (a joiner connects again by itself)
        m_coedit.dropConnection();
        done();
    } else if (word == "wait-connected") {
        if (m_coedit.active() && !m_coedit.reconnecting()) done();
    } else if (word == "op") {
        Op op;
        std::string error;
        std::string text;
        for (size_t i = 0; i < rest.size(); ++i) text += rest.compare(i, 2, "\\t") == 0 ? (++i, '\t') : rest[i]; // "\t" in a script is a tab
        if (!mkcontract::coedit::parseOp(text, op, error)) log("Script: bad op: " + error);
        else {
            endEditStep();
            if (!m_edit.applyOpen(op)) log("Script: the op changes nothing: " + text);
            endEditStep(); // with what follows from it (overrides)
        }
        done();
    } else if (word == "wait-autosave") { // until an autosave with painted files was written
        if (!m_autosavedPainted.empty()) done();
    } else if (word == "recover") {
        recoverAutosave();
        done();
    } else if (word == "recover-unsaved") { // [Recover] of the question about the work a crash left (tests/recovery_e2e.py)
        if (m_recovery.found().empty()) std::printf("SCRIPT nothing to recover\n");
        else recoverUnsaved(m_recovery.take());
        done();
    } else if (word == "undo" || word == "redo") {
        undo(word == "redo");
        done();
    } else if (word == "save") {
        std::string error;
        if (!saveScene(rest, m_scene, error)) log("Script: cannot save " + rest + ": " + error);
        else std::printf("SCRIPT saved %s\n", rest.c_str());
        done();
    } else if (word == "dropfile") { // dropfile <x> <y> <file>: a file from outside let go over the window there
        std::istringstream args(rest);
        f32 x = 0, y = 0;
        std::string file;
        args >> x >> y >> std::ws;
        std::getline(args, file);
        dropFile(file, x, y);
        done();
    } else if (word == "command") { // command <name>: a menu command by its English name
        for (const mkkit::Command& c : m_shell.commands.all())
            if (rest == c.name && (!c.enabled || c.enabled())) c.run();
        done();
    } else if (word == "mouse") { // mouse <x> <y> <z>: over that point of the scene
        std::istringstream args(rest);
        Vec3 at;
        f32 x = 0, y = 0;
        args >> at.x >> at.y >> at.z;
        if (project(at, x, y)) ImGui::GetIO().AddMousePosEvent(x, y);
        else std::printf("SCRIPT mouse: %s is not on screen\n", rest.c_str());
        done();
    } else if (word == "cursor") { // cursor <x> <y>: over that point of the window
        std::istringstream args(rest);
        f32 x = 0, y = 0;
        args >> x >> y;
        ImGui::GetIO().AddMousePosEvent(x, y);
        done();
    } else if (word == "button") { // button down|up: the left one
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, rest == "down");
        done();
    } else if (word == "key") { // key <Dear ImGui's name> down|up
        for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
            if (rest.substr(0, rest.find(' ')) == ImGui::GetKeyName(static_cast<ImGuiKey>(key)))
                ImGui::GetIO().AddKeyEvent(static_cast<ImGuiKey>(key), rest.size() > 5 && rest.substr(rest.size() - 5) == " down");
        done();
    } else if (word == "place") { // place <asset> <x> <y> <z>
        std::istringstream args(rest);
        std::string file;
        Vec3 at;
        args >> file >> at.x >> at.y >> at.z;
        placeAsset(file, at);
        done();
    } else if (word == "open") { // open <scene>: of this project, as a double click in Assets
        openPlacedScene(rest);
        done();
    } else if (word == "replace") { // replace <asset>: the selection with it
        replaceSelected(rest);
        done();
    } else if (word == "save-prefab") { // save-prefab <name>: of the selection
        savePrefab(rest);
        done();
    } else if (word == "apply-prefab" || word == "revert-prefab") { // apply-prefab <id> [override]: one value, or all of the instance
        std::istringstream args(rest);
        u32 id = 0;
        std::string name;
        args >> id >> name;
        if (word == "apply-prefab") applyToPrefab(id, name);
        else revertToPrefab(id, name);
        done();
    } else if (word == "poll-prefabs") { // looks at the prefab files now, not at the next second
        m_prefabCheck = 0.0;
        done();
    } else if (word == "view") { // view <distance>: the orbit distance, so a big handle (a light's range) is on screen
        m_distance = static_cast<f32>(std::atof(rest.c_str()));
        done();
    } else if (word == "radius-drag") { // radius-drag <frames> <radius>: the mouse takes the selected object's first gizmo=radius handle, pulls it to that radius along +x, lets go, and prints the field
        std::istringstream args(rest);
        int frames = 1;
        float target = 0.0f;
        args >> frames >> target;
        const Entity* e = m_scene.find(m_selected);
        const KindInfo* kind = e ? findKind(e->kind) : nullptr;
        const KindField* field = nullptr;
        if (kind)
            for (const KindField& f : kind->fields)
                if (!field && f.hint.find("gizmo=radius") != std::string::npos) field = &f;
        if (!field) {
            std::printf("SCRIPT radius-drag: the selection has no gizmo=radius field\n");
            done();
            std::fflush(stdout);
            return;
        }
        f32 r0 = 0.0f;
        if (!parseFloat(e->field(field->path), r0)) parseFloat(field->value, r0);
        const Vec3 c = worldTransform(m_scene, *e).position;
        ImGuiIO& io = ImGui::GetIO();
        f32 hx = 0, hy = 0, tx = 0, ty = 0;
        const bool seen = project(c + Vec3{r0, 0.0f, 0.0f}, hx, hy) && project(c + Vec3{target, 0.0f, 0.0f}, tx, ty);
        const int step = m_scriptDrag++;
        if (!seen) {
            std::printf("SCRIPT radius-drag: the handle or the target is not on screen (use 'view <distance>')\n");
            m_scriptDrag = 0;
            done();
        } else if (step == 0) {
            io.AddMousePosEvent(hx, hy); // the handle turns hot on the next frame
        } else if (step == 1) {
            std::printf("SCRIPT radius-drag: handle at %.0f,%.0f, radius %g\n", static_cast<double>(hx), static_cast<double>(hy), static_cast<double>(r0));
        } else if (step == 2) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        } else if (step < 3 + frames) {
            const f32 k = static_cast<f32>(step - 2) / static_cast<f32>(std::max(frames, 1));
            f32 px = 0, py = 0;
            if (project(c + Vec3{r0 + (target - r0) * k, 0.0f, 0.0f}, px, py)) io.AddMousePosEvent(px, py);
        } else if (step == 3 + frames) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        } else {
            std::printf("SCRIPT radius-drag: %s = %s (asked for %g, dragging=%d)\n", field->path.c_str(), e->field(field->path).c_str(), static_cast<double>(target), m_radiusDrag.empty() ? 0 : 1);
            m_scriptDrag = 0;
            done();
        }
        std::fflush(stdout);
        return;
    } else if (word == "hold") { // hold <joint> <model>: in the Animation window of the selected object, with its section open
        std::istringstream args(rest);
        args >> m_anim.holdJoint >> m_anim.holdModel;
        m_anim.holdIndex = -1;
        m_showAnim = m_anim.openHold = true;
        done();
    } else if (word == "hold-in-game") { // the button under it
        if (const Entity* e = m_scene.find(m_anim.entity)) holdInGame(e->model);
        done();
    } else if (word == "weapon-trail") { // the one beside it
        if (const Entity* e = m_scene.find(m_anim.entity)) addWeaponTrail(e->model);
        done();
    } else if (word == "hold-mouse") { // hold-mouse <x> <y>: that many pixels from the handle of the hold place; "button" then takes it
        std::istringstream args(rest);
        f32 dx = 0, dy = 0, x = 0, y = 0;
        args >> dx >> dy;
        if (project(m_anim.handleAt, x, y)) ImGui::GetIO().AddMousePosEvent(x + dx, y + dy);
        done();
    } else if (word == "log") {
        std::printf("SCRIPT %lld %s\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()), rest.c_str());
        done();
    } else if (word == "quit") {
        m_quitConfirmed = true;
        done();
    } else {
        if (!word.empty() && word[0] != '#') log("Script: unknown line: " + line);
        done();
    }
    std::fflush(stdout);
}

void App::loadScript(const std::string& path) {
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())));
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) m_script.push_back(line);
    }
    if (m_script.empty()) log("Script: nothing in " + path);
}

void App::drawPeerSelections() {
    if (!m_coedit.active()) return;
    static const ImU32 colors[] = {IM_COL32(255, 160, 60, 235), IM_COL32(110, 220, 120, 235), IM_COL32(220, 120, 255, 235), IM_COL32(90, 200, 255, 235), IM_COL32(255, 110, 130, 235)};
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    for (const auto& [peer, other] : m_coedit.others()) {
        const ImU32 color = colors[peer % (sizeof(colors) / sizeof(colors[0]))];
        for (size_t from = 0; from < other.text.size();) {
            const size_t comma = other.text.find(',', from);
            const u32 id = static_cast<u32>(std::strtoul(other.text.substr(from, comma == std::string::npos ? std::string::npos : comma - from).c_str(), nullptr, 10));
            from = comma == std::string::npos ? other.text.size() : comma + 1;
            const Entity* e = m_scene.find(id);
            if (!e) continue;
            f32 x, y;
            if (!project(worldTransform(m_scene, *e).position, x, y)) continue;
            dl->AddCircle({x, y}, 11.0f, color, 0, 2.5f);
            dl->AddText({x + 14.0f, y - 8.0f}, color, other.name.c_str());
        }
    }
}

void App::drawCoeditPopup() {
    if (m_coeditAsk) {
        ImGui::OpenPopup("###coedit");
        std::snprintf(m_coeditText, sizeof(m_coeditText), "%s", m_coeditAsk == 1 ? "7777" : "127.0.0.1:7777");
        m_coeditToken[0] = 0;
        m_coeditLan = false;
        m_coeditAsk = -m_coeditAsk; // negative: the dialog is open (1 host, 2 join)
    }
    const std::string title = std::string(m_coeditAsk == -2 ? tr("Join co-edit") : tr("Host co-edit")) + "###coedit";
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (m_coeditAsk < 0 && !ImGui::IsPopupOpen("###coedit")) m_coeditAsk = 0;
        return;
    }
    const bool host = m_coeditAsk == -1;
    ImGui::TextUnformatted(host ? tr("Others on this computer join with 127.0.0.1:<port>.") : tr("The host's address and port."));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText(host ? tr("Port") : tr("Address:port"), m_coeditText, sizeof(m_coeditText), ImGuiInputTextFlags_EnterReturnsTrue);
    if (host) checkbox(tr("Let other computers join (LAN)"), &m_coeditLan);
    else ImGui::InputText(tr("Room token"), m_coeditToken, sizeof(m_coeditToken));
    if (host && m_coeditLan) ImGui::TextDisabled("%s", tr("A token is made for the session: tell it to the others. The firewall may ask to allow this program."));
    const bool valid = m_coeditText[0] != 0;
    ImGui::BeginDisabled(!valid);
    if (mkkit::actionButton(kIconConnect, host ? tr("Host") : tr("Join"), {.primary = true, .iconFont = iconFont}) || (enter && valid)) {
        if (host) coeditHost(static_cast<unsigned>(std::atoi(m_coeditText)), m_coeditLan);
        else coeditJoin(m_coeditText, m_coeditToken);
        m_coeditAsk = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont})) {
        m_coeditAsk = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace mkrender::tool
