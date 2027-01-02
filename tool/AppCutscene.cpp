// MkRender window: the Cutscene window. One timeline of a cutscene file (CutsceneStage.h) with the camera, the events, the actors and objects, sounds, voice lines,
// effects and subtitles. The view shows the moment under the playhead: the camera, what the cutscene moves, and its actors.
#include "AppShared.h"

#include <mkkit/Timeline.h>

#include <cctype>

namespace mkrender::tool {

namespace {

using Kind = StageItem::Kind;
constexpr f32 kSnapSeconds = 0.05f; // things dragged along the time stand on a multiple of this, free with Ctrl
constexpr f32 kSameMoment = 0.02f;  // a key this near to the playhead is the one that is changed
constexpr u32 kActorId = 0xFFFFFFFFu; // no object of the scene

const char* kindLabel(Kind kind) {
    static constexpr const char* kLabels[] = {trn("Event"), trn("Key"), trn("Animation"), trn("Face"), trn("Show"), trn("Hide"), trn("Sound"), trn("Voice"), trn("Effect"), trn("Subtitle")};
    return tr(kLabels[static_cast<size_t>(kind)]);
}

// Text with names to pick from beside it. True when the value is final: typed and left, or picked
bool nameField(const char* id, const char* hint, std::string& value, const std::vector<std::string>& names) {
    char text[512];
    std::snprintf(text, sizeof(text), "%s", value.c_str());
    ImGui::PushID(id);
    const float arrow = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(std::max(ImGui::CalcItemWidth() - (names.empty() ? 0.0f : arrow), 40.0f));
    if (ImGui::InputTextWithHint("##text", hint, text, sizeof(text))) value = text;
    bool done = ImGui::IsItemDeactivatedAfterEdit();
    if (!names.empty()) {
        ImGui::SameLine(0.0f, 0.0f);
        if (ImGui::BeginCombo("##pick", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft | ImGuiComboFlags_HeightLarge)) {
            for (const std::string& name : names)
                if (ImGui::Selectable(name.c_str(), name == value)) value = name, done = true;
            ImGui::EndCombo();
        }
    }
    ImGui::PopID();
    return done;
}

// The first words after `key` at the start of a line: the names a text file declares
std::vector<std::string> declared(const std::string& text, std::string_view key) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::string first, name;
        if (line[0] != ' ' && words >> first >> name && first == key && name.find('.') == std::string::npos) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace

// ---------------------------------------------------------------- The files

void App::openCutscene(const std::string& name) {
    m_cut.name = name, m_cut.time = m_cut.scroll = 0.0f, m_cut.zoom = 1.0f, m_cut.playing = false, m_cut.line = kNoLine, m_cut.key = -1, m_cut.track.clear(), m_cutAt = 0.0;
}

void App::loadCutscene() {
    if (m_time < m_cutAt) return;
    m_cutAt = m_time + 1.0;
    const std::filesystem::path assets = pathOf(m_project) / "assets";
    m_cutNames.clear();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(assets / "cutscenes", ec))
        if (entry.path().extension() == ".cutscene") m_cutNames.push_back(utf8Of(entry.path().stem()));
    std::sort(m_cutNames.begin(), m_cutNames.end());
    if (m_cutNames.empty()) {
        m_cut.name.clear(), m_cut.path.clear(), m_cut.text.clear(), m_cut.stage = {};
        return;
    }
    if (std::find(m_cutNames.begin(), m_cutNames.end(), m_cut.name) == m_cutNames.end()) openCutscene(m_cutNames.front()), m_cutAt = m_time + 1.0;
    const std::string path = utf8Of(assets / "cutscenes" / pathOf(m_cut.name + ".cutscene"));
    std::string text;
    if (!readText(path, text)) text.clear();
    if (path != m_cut.path || text != m_cut.text) { // another one, or changed by another program
        if (path != m_cut.path || !ImGui::IsAnyItemActive()) m_cut.line = kNoLine;
        m_cut.path = path, m_cut.text = text;
        readStage();
    }
    readCutsceneNames();
    const std::string model = cutsceneValue(m_cut.text, "file");
    const std::string file = model.empty() ? std::string() : utf8Of(assets / pathOf(model));
    std::error_code timeError;
    const std::filesystem::file_time_type time = file.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(pathOf(file), timeError);
    if (file == m_cut.model && time == m_cut.modelTime) return;
    if (file != m_cut.model) m_cut.key = -1;
    m_cut.model = file;
    m_cut.modelTime = time;
    m_cut.clips.clear();
    m_cut.error.clear();
    if (!file.empty()) loadCameraClips(file, m_cut.clips, m_cut.error);
    m_cut.cameraText.clear();
    m_cut.keyed = !file.empty() && readText(file, m_cut.cameraText) && readCameraPath(m_cut.cameraText, m_cut.camera);
}

void App::readStage() {
    m_cut.stage = stageFile(m_cut.text);
    m_cut.editing = false;
    if (!m_cut.stage.find(m_cut.track)) m_cut.track.clear();
    if (!m_cut.stage.item(m_cut.line)) m_cut.line = kNoLine;
}

// What the fields offer: the project's reactions, sounds, voice lines and effects, and its texts
void App::readCutsceneNames() {
    const std::filesystem::path assets = pathOf(m_project) / "assets";
    std::string text;
    const auto read = [&](const char* file) { return readText(utf8Of(assets / file), text) ? text : std::string(); };
    m_cut.reactions = declared(read("game.feedback"), "reaction");
    m_cut.sounds = declared(read("sounds.events"), "event");
    m_cut.effects.clear();
    for (const std::string& file : m_assets.files(".fx"))
        if (file.rfind("effects/", 0) == 0) m_cut.effects.push_back(file.substr(8, file.size() - 11));
    m_cut.voices.clear();
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(assets / "voices", ec), end; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path extension = it->path().extension();
        if (extension != ".wav" && extension != ".ogg" && extension != ".mp3" && extension != ".flac") continue;
        const std::string file = utf8Of(it->path().lexically_relative(assets / "voices").generic_u8string()); // en/hurt.wav
        const size_t slash = file.find('/');
        m_cut.voices.push_back(file.substr(slash + 1, file.rfind('.') - slash - 1));
    }
    std::sort(m_cut.voices.begin(), m_cut.voices.end());
    m_cut.voices.erase(std::unique(m_cut.voices.begin(), m_cut.voices.end()), m_cut.voices.end());
    m_cut.texts.clear();
    for (const std::string& language : {std::string("en"), std::string(mkkit::language())}) { // the tool's own language wins
        std::istringstream in(read(("strings/" + language + ".txt").c_str()));
        for (std::string line; std::getline(in, line);) {
            const size_t equals = line.find(" = ");
            if (equals == std::string::npos || line[0] == '#') continue;
            if (line.ends_with('\r')) line.pop_back();
            m_cut.texts[line.substr(0, equals)] = line.substr(equals + 3);
        }
    }
}

void App::changeCutscene(const std::string& text) {
    if (text == m_cut.text) return readStage(); // what can't be done leaves the fields as the file has them
    const AnimFile before{m_cut.path, m_cut.text};
    if (!writeAnimFile(before.path, text)) return readStage();
    m_cutUndo.push_back(before), m_cutRedo.clear();
    m_cut.text = text;
    readStage();
}

void App::stepCutscene(bool undo) {
    std::vector<AnimFile>&from = undo ? m_cutUndo : m_cutRedo, &to = undo ? m_cutRedo : m_cutUndo;
    if (from.empty()) return;
    AnimFile now{from.back().path, {}};
    readText(now.path, now.text);
    if (!writeAnimFile(from.back().path, from.back().text)) return;
    from.pop_back(), to.push_back(std::move(now));
    m_cut.line = kNoLine, m_cut.key = -1, m_cutAt = 0.0, m_cut.model.clear(); // read again
}

bool App::writeFirstKey(const std::filesystem::path& path) { // the view as it is
    CameraPath keys;
    keys.fovDegrees = m_fov;
    setPathKey(keys, viewKey(0.0f));
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    return writeAnimFile(utf8Of(path), cameraPathGltf(keys));
}

void App::drawNewCutscene() {
    if (ImGui::Button(tr("New cutscene"))) {
        m_newCut = NewCutscene{};
        const std::filesystem::path assets = pathOf(m_project) / "assets";
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(assets, ec), end; !ec && it != end; it.increment(ec)) {
            const std::filesystem::path extension = it->path().extension();
            if (extension != ".glb" && extension != ".gltf" && extension != ".vrm") continue;
            const std::string file = utf8Of(it->path().lexically_relative(assets).generic_u8string());
            if (file.find(' ') == std::string::npos) m_newCut.files.push_back(file); // a cutscene file's values have no spaces
        }
        // Camera files are kept in models/cutscenes: those come first
        std::sort(m_newCut.files.begin(), m_newCut.files.end(), [](const std::string& a, const std::string& b) {
            const bool first = a.rfind("models/cutscenes/", 0) == 0, second = b.rfind("models/cutscenes/", 0) == 0;
            return first != second ? first : a < b;
        });
        ImGui::OpenPopup("##newCutscene");
    }
    if (!ImGui::BeginPopup("##newCutscene")) return;
    const float dpi = form::dpi();
    ImGui::SetNextItemWidth(260.0f * dpi);
    ImGui::InputTextWithHint("##name", tr("cutscene name"), m_newCut.name, sizeof(m_newCut.name));
    ImGui::SetNextItemWidth(260.0f * dpi);
    if (ImGui::BeginCombo("##file", m_newCut.none ? tr("No camera: the game's stays") : m_newCut.keyed ? tr("Key the camera here") : m_newCut.file.empty() ? tr("Camera file (glTF)") : m_newCut.file.c_str())) {
        if (ImGui::Selectable(tr("Key the camera here"), m_newCut.keyed))
            m_newCut.keyed = true, m_newCut.none = false, m_newCut.file.clear(), m_newCut.clip.clear(), m_newCut.clips.clear(), m_newCut.error.clear();
        if (ImGui::Selectable(tr("No camera: the game's stays"), m_newCut.none))
            m_newCut.keyed = false, m_newCut.none = true, m_newCut.file.clear(), m_newCut.clip.clear(), m_newCut.clips.clear(), m_newCut.error.clear();
        for (const std::string& file : m_newCut.files)
            if (ImGui::Selectable(file.c_str(), file == m_newCut.file)) {
                m_newCut.keyed = m_newCut.none = false, m_newCut.file = file, m_newCut.clip.clear(), m_newCut.clips.clear(), m_newCut.error.clear();
                if (loadCameraClips(utf8Of(pathOf(m_project) / "assets" / pathOf(file)), m_newCut.clips, m_newCut.error) && !m_newCut.clips.empty())
                    m_newCut.clip = m_newCut.clips.front().name;
            }
        ImGui::EndCombo();
    }
    if (m_newCut.clips.size() > 1) {
        ImGui::SetNextItemWidth(260.0f * dpi);
        if (ImGui::BeginCombo("##clip", m_newCut.clip.c_str())) {
            for (const CameraClip& c : m_newCut.clips)
                if (ImGui::Selectable(c.name.c_str(), c.name == m_newCut.clip)) m_newCut.clip = c.name;
            ImGui::EndCombo();
        }
    }
    if (!m_newCut.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", m_newCut.error.c_str());

    const std::string name = m_newCut.name;
    const std::filesystem::path path = pathOf(m_project) / "assets" / "cutscenes" / pathOf(name + ".cutscene");
    std::error_code ec;
    const bool badName = name.find_first_of(" /\\:*?\"<>|") != std::string::npos || (!name.empty() && name.front() == '.');
    const bool taken = !name.empty() && std::filesystem::exists(path, ec);
    if (badName) ImGui::TextColored(mkkit::warning(), "%s", tr("A name has no spaces, slashes or other signs a file name can't have"));
    else if (taken) ImGui::TextColored(mkkit::warning(), "%s", tr("A cutscene of this name exists"));
    const std::string keyedFile = "models/cutscenes/" + name + ".gltf";
    const std::filesystem::path keyedPath = pathOf(m_project) / "assets" / pathOf(keyedFile);
    const bool fileTaken = m_newCut.keyed && !name.empty() && !badName && std::filesystem::exists(keyedPath, ec);
    if (fileTaken) ImGui::TextColored(mkkit::warning(), "%s", tr("A camera file of this name exists"));
    ImGui::BeginDisabled(name.empty() || badName || taken || fileTaken || (!m_newCut.keyed && !m_newCut.none && m_newCut.clips.empty()));
    if (ImGui::Button(tr("Create"))) {
        std::filesystem::create_directories(path.parent_path(), ec);
        const std::string clip = m_newCut.clip.find(' ') == std::string::npos ? m_newCut.clip : std::string();
        const bool camera = !m_newCut.keyed || writeFirstKey(keyedPath);
        if (camera && writeAnimFile(utf8Of(path), cutsceneNew(m_newCut.keyed ? keyedFile : m_newCut.file, clip))) {
            openCutscene(name);
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

PathKey App::viewKey(f32 time) const {
    if (m_cutWas) return {time, m_cutKey.position, m_cutKey.rotation}; // with its roll
    // Turned about y by the yaw, after about x by the pitch: looks along cameraForward()
    const f32 sy = std::sin(m_yaw * 0.5f), cy = std::cos(m_yaw * 0.5f), sp = std::sin(m_pitch * 0.5f), cp = std::cos(m_pitch * 0.5f);
    return {time, cameraEye(), {cy * sp, sy * cp, -sy * sp, cy * cp}};
}

// ---------------------------------------------------------------- Changes

void App::changeCamera(const CameraPath& camera) {
    if (camera.keys.empty()) return;
    const std::string text = cameraPathGltf(camera);
    if (text == m_cut.cameraText) return;
    const AnimFile before{m_cut.model, m_cut.cameraText};
    if (writeAnimFile(before.path, text)) m_cutUndo.push_back(before), m_cutRedo.clear(), m_cutAt = 0.0, m_cut.model.clear(); // read again
}

void App::keyCamera(f32 time) {
    m_cut.line = kNoLine;
    if (m_cut.keyed) {
        CameraPath camera = m_cut.camera;
        m_cut.key = setPathKey(camera, viewKey(pathFrameTime(time)));
        changeCamera(camera);
        return;
    }
    if (!cutsceneValue(m_cut.text, "file").empty()) return; // a move from another program
    const std::string file = "models/cutscenes/" + m_cut.name + ".gltf";
    const std::filesystem::path path = pathOf(m_project) / "assets" / pathOf(file);
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) return say(trn("A camera file of this name exists"));
    if (writeFirstKey(path)) changeCutscene(cutsceneSet(m_cut.text, "file", file)), m_cut.key = 0, m_cutAt = 0.0;
}

void App::cutsceneAdd(const std::string& track, StageItem item) {
    size_t line = kNoLine;
    const std::string text = stageAdd(m_cut.text, track, item, &line);
    if (line == kNoLine) return;
    changeCutscene(text);
    m_cut.line = line, m_cut.key = -1, m_cut.editing = false;
}

void App::cutsceneAddKey(const StageTrack& track, f32 time, const Transform& place) {
    StageItem key;
    key.kind = Kind::Key;
    key.at = time;
    key.position = place.position;
    key.turn = toEuler(place.rotation);
    const Entity* e = nullptr;
    if (!track.actor())
        for (const Entity& other : m_scene.entities)
            if (other.name == track.name) {
                e = &other;
                break;
            }
    const Transform own = e ? worldTransform(m_scene, *e) : Transform{};
    key.scale = own.scale.x != 0.0f ? place.scale.x / own.scale.x : 1.0f;
    for (const StageItem& i : track.items)
        if (i.kind == Kind::Key && std::fabs(i.at - time) < kSameMoment) {
            key.line = i.line, key.at = i.at;
            m_cut.line = i.line, m_cut.key = -1;
            return changeCutscene(stageSet(m_cut.text, key));
        }
    const std::string name = track.name; // the track is read again below
    std::string text = m_cut.text;
    if (e && !track.has(Kind::Key) && time > kSameMoment) { // its first move starts from where it stands
        StageItem start = key;
        start.at = 0.0f, start.position = own.position, start.turn = toEuler(own.rotation), start.scale = 1.0f;
        text = stageAdd(text, name, start);
    }
    size_t line = kNoLine;
    text = stageAdd(text, name, key, &line);
    changeCutscene(text);
    m_cut.line = line, m_cut.key = -1, m_cut.editing = false;
}

// What the middle of the view shows: where something new stands
Vec3 App::viewSpot() {
    SurfaceHit hit;
    return m_uiW > 2.0f && surfaceUnder(m_uiX + m_uiW * 0.5f, m_uiY + m_uiH * 0.5f, false, hit) ? hit.position : m_pivot;
}

void App::cutsceneAddActor(const std::string& model, Vec3 at) {
    const std::string name = stageActorName(m_cut.stage, model);
    std::string text = stageAddTrack(m_cut.text, name, model);
    StageItem key;
    key.kind = Kind::Key, key.position = at;
    key.turn.y = std::round(m_yaw / kDeg / 5.0f) * 5.0f + 180.0f; // looks at the one who places it
    if (key.turn.y > 180.0f) key.turn.y -= 360.0f;
    text = stageAdd(text, name, key);
    const ModelEntry& entry = m_assets.model(model);
    if (entry.ok && !entry.clips.empty()) { // stands idle rather than in the pose it was modeled in
        StageItem anim;
        anim.kind = Kind::Anim, anim.name = entry.clips.front().name;
        for (const AnimationClip& c : entry.clips)
            if (lower(c.name).find("idle") != std::string::npos) {
                anim.name = c.name;
                break;
            }
        text = stageAdd(text, name, anim);
    }
    changeCutscene(text);
    m_cut.track = name, m_cut.line = kNoLine, m_cut.key = -1;
    m_selected = 0, m_selection.clear(), m_cut.selected = 0;
}

void App::cutsceneAddObject(const Entity& e) {
    if (!m_cut.stage.find(e.name)) changeCutscene(stageAddTrack(m_cut.text, e.name, {}));
    m_cut.track = e.name, m_cut.line = kNoLine, m_cut.key = -1;
    m_selected = e.id, m_selection = {e.id}, m_cut.selected = e.id;
}

void App::removePicked() {
    if (m_cut.line != kNoLine) {
        const size_t line = m_cut.line;
        m_cut.line = kNoLine;
        changeCutscene(stageRemove(m_cut.text, line));
    } else if (m_cut.keyed && m_cut.key >= 0 && m_cut.key < static_cast<int>(m_cut.camera.keys.size()) && m_cut.camera.keys.size() > 1) {
        CameraPath camera = m_cut.camera;
        camera.keys.erase(camera.keys.begin() + m_cut.key);
        m_cut.key = -1;
        changeCamera(camera);
    }
}

void App::duplicatePicked() {
    const StageTrack* track = nullptr;
    const StageItem* item = m_cut.stage.item(m_cut.line, &track);
    if (!item) return;
    StageItem copy = *item;
    copy.at = m_cut.time;
    cutsceneAdd(track ? track->name : std::string(), copy);
}

f32 App::cutsceneEnd(const CameraClip* clip) const { return m_cut.stage.end(clip ? clip->duration : 0.0f); }

// ---------------------------------------------------------------- The timeline

void App::drawCutsceneAdd() {
    if (actionButton(kIconAdd, tr("Add"))) m_cut.filter[0] = '\0', ImGui::OpenPopup("##cutAdd");
    ImGui::SetItemTooltip("%s", tr("Adds to the shown moment"));
    if (!ImGui::BeginPopup("##cutAdd")) return;
    const float dpi = form::dpi();
    const auto search = [&] {
        ImGui::SetNextItemWidth(240.0f * dpi);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##filter", tr("Search"), m_cut.filter, sizeof(m_cut.filter));
        return lower(m_cut.filter);
    };
    const auto tall = [&] { ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(420.0f * dpi, 360.0f * dpi)); };
    tall();
    if (ImGui::BeginMenu(tr("Character or model"))) {
        const std::string wanted = search();
        for (const std::string& file : m_assets.modelFiles())
            if ((wanted.empty() || lower(file).find(wanted) != std::string::npos) && ImGui::MenuItem(file.c_str())) cutsceneAddActor(file, viewSpot());
        ImGui::EndMenu();
    }
    ImGui::SetItemTooltip("%s", tr("It is there only while the cutscene plays"));
    tall();
    if (ImGui::BeginMenu(tr("Object of the scene"))) {
        const std::string wanted = search();
        bool any = false;
        for (const Entity& e : m_scene.entities) {
            if (e.name.empty() || isMarker(e) || isArea(e) || e.is(kKindPointLight) || m_cut.stage.find(e.name) || (!wanted.empty() && lower(e.name).find(wanted) == std::string::npos)) continue;
            any = true;
            ImGui::PushID(static_cast<int>(e.id));
            if (ImGui::MenuItem(e.name.c_str(), nullptr, isSelected(e.id))) cutsceneAddObject(e), ImGui::CloseCurrentPopup();
            ImGui::PopID();
        }
        if (!any) ImGui::TextDisabled("%s", tr("No other object with a name"));
        ImGui::EndMenu();
    }
    ImGui::SetItemTooltip("%s", tr("Moves, hides or animates it while the cutscene plays. Afterwards it is back in its place"));
    ImGui::Separator();
    for (const Kind kind : {Kind::Sound, Kind::Voice, Kind::Effect, Kind::Subtitle, Kind::Event})
        if (ImGui::MenuItem(kindLabel(kind))) {
            StageItem item;
            item.kind = kind, item.at = std::round(m_cut.time * 1000.0f) / 1000.0f;
            cutsceneAdd({}, item = cutsceneNewItem(item));
        }
    ImGui::EndPopup();
}

// What a new one starts as: the first name there is
StageItem App::cutsceneNewItem(StageItem item) const {
    const auto first = [](const std::vector<std::string>& names, const char* none) { return names.empty() ? std::string(none) : names.front(); };
    switch (item.kind) {
    case Kind::Event: item.name = first(m_cut.reactions, "Whoosh"); break;
    case Kind::Sound: item.name = first(m_cut.sounds, "sound"); break;
    case Kind::Voice: item.name = first(m_cut.voices, "line"); break;
    case Kind::Effect: item.name = first(m_cut.effects, "effect"), item.seconds = 1.0f; break;
    case Kind::Subtitle: item.name = tr("What is said"), item.seconds = 2.0f; break;
    default: break;
    }
    const StageTrack* track = m_cut.stage.find(m_cut.track);
    if (track && (item.kind == Kind::Voice || item.kind == Kind::Effect)) item.object = track->name;
    if (track && item.kind == Kind::Subtitle && track->actor()) item.object = track->name;
    return item;
}

void App::drawCutsceneTracks(f32 height, f32 length) {
    const float dpi = form::dpi(), rowHeight = 24.0f * dpi, ruler = 22.0f * dpi, pad = 8.0f * dpi;
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool editable = !m_coedit.joined();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float whole = ImGui::GetContentRegionAvail().x, labels = std::min(160.0f * dpi, whole * 0.35f);
    const float left = origin.x + labels + pad, width = std::max(whole - labels - pad * 2.0f - style.ScrollbarSize, 40.0f), right = left + width;

    // The stretch of time in view: room after the end for what comes next
    const f32 span = std::max(length * 1.15f, length + 1.0f);
    m_cut.zoom = std::clamp(m_cut.zoom, 1.0f, 60.0f);
    m_cut.scroll = std::clamp(m_cut.scroll, 0.0f, span - span / m_cut.zoom);
    const mkkit::TimeArea area(left - m_cut.scroll / span * width * m_cut.zoom, width * m_cut.zoom, span);
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(ImVec2(left, origin.y), ImVec2(right, origin.y + height))) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && io.MouseWheel != 0.0f) { // what is under the mouse stays there
            const f32 at = area.mouseTime(), place = (io.MousePos.x - left) / width;
            m_cut.zoom = std::clamp(m_cut.zoom * std::pow(1.2f, io.MouseWheel), 1.0f, 60.0f);
            m_cut.scroll = at - place * span / m_cut.zoom;
        } else if (const f32 wheel = io.KeyShift && io.MouseWheelH == 0.0f ? io.MouseWheel : io.MouseWheelH; wheel != 0.0f) {
            m_cut.scroll -= wheel * span / m_cut.zoom * 0.1f;
        }
    }

    ImGui::PushClipRect(ImVec2(left - pad, origin.y), ImVec2(right + pad, origin.y + height), true);
    if (area.ruler("##ruler", origin.y, ruler, origin.y + height, tr("Drag to look at a moment. Ctrl + wheel zooms, Shift + wheel moves along"))) {
        m_cut.playing = false;
        m_cut.time = std::clamp(area.mouseTime(), 0.0f, span);
    }
    area.playhead(m_cut.time, origin.y, origin.y + ruler, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::PopClipRect();

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ruler));
    if (!ImGui::BeginChild("##tracks", ImVec2(0, height - ruler))) {
        ImGui::EndChild();
        return;
    }
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImU32 accent = ImGui::GetColorU32(mkkit::accent()), bright = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    float y = start.y;
    std::function<void()> change; // at most one a frame, after everything is drawn: it reads the file again
    const auto inTime = [&] { ImGui::PushClipRect(ImVec2(left - pad, start.y - 4096.0f * dpi), ImVec2(right + pad, start.y + 65536.0f), true); };
    const auto snapped = [](f32 t) {
        return std::max(0.0f, std::round((ImGui::GetIO().KeyCtrl ? t : std::round(t / kSnapSeconds) * kSnapSeconds) * 1000.0f) / 1000.0f);
    };

    // A row: its name, its strip, and what a double click on the strip adds
    const auto row = [&](const char* id, const char* label, bool sub, const char* adds, const std::function<void(f32)>& add) {
        const float text = y + (rowHeight - ImGui::GetFontSize()) * 0.5f;
        ImGui::PushClipRect(ImVec2(start.x, y), ImVec2(start.x + labels, y + rowHeight), true);
        draw.AddText(ImVec2(start.x + (sub ? 34.0f : 20.0f) * dpi, text), sub ? dim : bright, label);
        ImGui::PopClipRect();
        draw.AddRectFilled(ImVec2(left - pad, y + 1.0f), ImVec2(right + pad, y + rowHeight - 1.0f), ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f * dpi);
        ImGui::SetCursorScreenPos(ImVec2(left - pad, y));
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton(id, ImVec2(width + pad * 2.0f, rowHeight)) && !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) m_cut.line = kNoLine, m_cut.key = -1;
        if (adds && editable) {
            ImGui::SetItemTooltip("%s", adds);
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) change = [add, at = snapped(area.mouseTime())] { add(at); };
        }
    };
    // The times an item has while it is dragged are where the mouse holds it; the file changes when it is let go
    const auto atOf = [&](const StageItem& i) { return m_cut.drag == i.line && !m_cut.dragEnd ? m_cut.dragTo : i.at; };
    const auto secondsOf = [&](const StageItem& i) { return m_cut.drag == i.line && m_cut.dragEnd ? std::max(m_cut.dragTo - i.at, kSnapSeconds) : i.seconds; };
    const auto hold = [&](const StageItem& i, const mkkit::TimeArea::Grip& grip, bool end) {
        if (grip.taken) {
            m_cut.line = i.line, m_cut.key = -1, m_cut.editing = false, m_cut.playing = false;
            m_cut.grab = area.timeAt(ImGui::GetIO().MousePos.x) - (end ? i.at + i.seconds : i.at);
            if (i.kind == Kind::Key || i.kind == Kind::Face) m_cut.time = i.at;
        }
        if (!editable) return;
        if (grip.dragging && m_cut.line == i.line) m_cut.drag = i.line, m_cut.dragEnd = end, m_cut.dragTo = snapped(area.timeAt(ImGui::GetIO().MousePos.x) - m_cut.grab);
        if (ImGui::IsItemDeactivated() && m_cut.drag == i.line) {
            StageItem to = i;
            to.at = atOf(i), to.seconds = secondsOf(i);
            m_cut.drag = kNoLine;
            change = [this, to] { changeCutscene(stageSet(m_cut.text, to)); };
        }
    };
    const auto ring = [&](const StageItem& i, bool hovered) { return m_cut.line == i.line || hovered ? bright : 0u; };
    const auto mark = [&](const StageItem& i, const char* label) {
        const float x = area.xOf(atOf(i)), half = 6.5f * dpi;
        ImGui::PushID(static_cast<int>(i.line));
        const mkkit::TimeArea::Grip grip = area.grip("##mark", x - half, x + half, y, y + rowHeight, mkkit::format("%s, %.2f s", *label ? label : kindLabel(i.kind), static_cast<double>(atOf(i))).c_str());
        hold(i, grip, false);
        mkkit::keyMark(draw, ImVec2(x, y + rowHeight * 0.5f), half, accent, ring(i, grip.hovered));
        if (*label) draw.AddText(ImVec2(x + half + 3.0f * dpi, y + (rowHeight - ImGui::GetFontSize()) * 0.5f), dim, label);
        ImGui::PopID();
    };
    // from its time to `until`; ends: its end can be dragged
    const auto bar = [&](const StageItem& i, f32 until, bool ends, const std::string& label) {
        const float x0 = area.xOf(atOf(i)), x1 = std::max(area.xOf(until), x0 + 6.0f * dpi), edge = std::min(6.0f * dpi, (x1 - x0) * 0.3f);
        ImGui::PushID(static_cast<int>(i.line));
        const mkkit::TimeArea::Grip grip = area.grip("##bar", x0, ends ? x1 - edge : x1, y + 2.0f * dpi, y + rowHeight - 2.0f * dpi, label.c_str(), ImGuiMouseCursor_Hand);
        hold(i, grip, false);
        bool hovered = grip.hovered;
        if (ends) {
            const mkkit::TimeArea::Grip end = area.grip("##end", x1 - edge, x1 + 3.0f * dpi, y + 2.0f * dpi, y + rowHeight - 2.0f * dpi, tr("Drag to change how long"));
            hold(i, end, true);
            hovered = hovered || end.hovered;
        }
        const ImVec2 a(x0, y + 2.0f * dpi), b(x1, y + rowHeight - 2.0f * dpi);
        draw.AddRectFilled(a, b, ImGui::GetColorU32(form::accent(0.45f)), 3.0f * dpi);
        draw.AddRectFilled(a, ImVec2(a.x + 3.0f * dpi, b.y), accent, 3.0f * dpi);
        if (const ImU32 line = ring(i, hovered)) draw.AddRect(a, b, line, 3.0f * dpi, 0, 1.5f * dpi);
        ImGui::PushClipRect(a, b, true);
        draw.AddText(ImVec2(a.x + 7.0f * dpi, y + (rowHeight - ImGui::GetFontSize()) * 0.5f), bright, label.c_str());
        ImGui::PopClipRect();
        ImGui::PopID();
    };
    const auto newItem = [&](Kind kind, std::string track, std::string name) {
        return [this, kind, track = std::move(track), name = std::move(name)](f32 at) {
            StageItem item;
            item.kind = kind, item.at = at;
            if (track.empty()) item = cutsceneNewItem(item);
            else item.name = name;
            cutsceneAdd(track, item);
        };
    };

    // The camera
    const bool noCamera = cutsceneValue(m_cut.text, "file").empty(), keys = m_cut.keyed && !m_view2d;
    row("##camera", tr("Camera"), false, keys || noCamera ? tr("Double-click keys the camera where the view is") : nullptr, [this](f32 at) { keyCamera(at); });
    inTime();
    if (keys) {
        ImGui::PushID("keys");
        for (int i = 0; i < static_cast<int>(m_cut.camera.keys.size()); ++i) {
            const PathKey key = m_cut.camera.keys[static_cast<size_t>(i)];
            static f32 to = -1.0f; // while one is dragged
            const float x = area.xOf(m_cut.key == i && to >= 0.0f ? to : key.time), half = 6.5f * dpi;
            ImGui::PushID(i);
            const mkkit::TimeArea::Grip grip = area.grip("##key", x - half, x + half, y, y + rowHeight, mkkit::format("%s, %.2f s", tr("Camera key"), static_cast<double>(key.time)).c_str());
            if (grip.taken) m_cut.key = i, m_cut.line = kNoLine, m_cut.playing = false, m_cut.time = key.time, m_cut.look = true;
            if (editable && grip.dragging && m_cut.key == i) to = pathFrameTime(area.mouseTime());
            if (ImGui::IsItemDeactivated()) {
                if (to >= 0.0f)
                    change = [this, i, key, at = to] {
                        CameraPath camera = m_cut.camera;
                        camera.keys.erase(camera.keys.begin() + i);
                        PathKey moved = key;
                        moved.time = m_cut.time = at;
                        m_cut.key = setPathKey(camera, moved);
                        changeCamera(camera);
                    };
                to = -1.0f;
            }
            mkkit::keyMark(draw, ImVec2(x, y + rowHeight * 0.5f), half, accent, m_cut.key == i || grip.hovered ? bright : 0);
            ImGui::PopID();
        }
        ImGui::PopID();
    } else if (!m_cut.clips.empty()) { // a move from a file: as long as it is
        const std::string wanted = cutsceneValue(m_cut.text, "clip");
        for (const CameraClip& c : m_cut.clips)
            if (c.name == wanted || (wanted.empty() && &c == &m_cut.clips.front())) {
                const ImVec2 a(area.xOf(0.0f), y + 2.0f * dpi), b(area.xOf(c.duration), y + rowHeight - 2.0f * dpi);
                draw.AddRectFilled(a, b, ImGui::GetColorU32(form::accent(0.25f)), 3.0f * dpi);
                draw.AddText(ImVec2(a.x + 7.0f * dpi, y + (rowHeight - ImGui::GetFontSize()) * 0.5f), dim, c.name.c_str());
            }
    }
    ImGui::PopClipRect();
    y += rowHeight;

    // The actors and objects
    for (const StageTrack& t : m_cut.stage.tracks) {
        ImGui::PushID(t.name.c_str());
        const Entity* e = nullptr;
        if (!t.actor())
            for (const Entity& other : m_scene.entities)
                if (other.name == t.name) {
                    e = &other;
                    break;
                }
        const std::string& file = t.actor() ? t.model : e ? e->model : t.model;
        const ModelEntry* model = file.empty() ? nullptr : &m_assets.model(file);
        const bool missing = t.actor() ? !model->ok : !e;
        const bool folded = m_cut.folded.count(t.name) != 0, picked = m_cut.track == t.name;
        // Its name: picked, its place has the handle in the view
        ImGui::SetCursorScreenPos(ImVec2(start.x + 18.0f * dpi, y));
        ImGui::PushStyleColor(ImGuiCol_Text, missing ? mkkit::warning() : style.Colors[ImGuiCol_Text]);
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
        const bool chosen = ImGui::Selectable(t.name.c_str(), picked, 0, ImVec2(labels - 22.0f * dpi, rowHeight - 2.0f * dpi));
        ImGui::PopStyleVar();
        if (chosen) {
            m_cut.track = t.name, m_cut.line = kNoLine, m_cut.key = -1;
            m_selected = m_cut.selected = e ? e->id : 0;
            m_selection.clear();
            if (e) m_selection = {e->id};
        }
        if (Transform at; ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && trackPlace(t, at)) { // goes there
            const Vec3 size = model && model->ok ? model->boundsMax - model->boundsMin : Vec3{1.0f, 1.0f, 1.0f};
            m_cut.look = false;
            m_pivot = at.position + Vec3{0.0f, size.y * at.scale.y * 0.5f, 0.0f};
            m_distance = std::max(mkrender::length(size) * at.scale.x * 1.6f, 2.0f);
        }
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", !missing ? (t.actor() ? t.model.c_str() : tr("An object of the scene"))
                                    : t.actor() ? mkkit::format("%s: %s", t.model.c_str(), model->error.c_str()).c_str()
                                                : tr("The open scene has no object of this name"));
        ImGui::SetCursorScreenPos(ImVec2(start.x, y));
        if (ImGui::InvisibleButton("##fold", ImVec2(18.0f * dpi, rowHeight))) folded ? static_cast<void>(m_cut.folded.erase(t.name)) : static_cast<void>(m_cut.folded.insert(t.name));
        ImGui::RenderArrow(&draw, ImVec2(start.x + 2.0f * dpi, y + 5.0f * dpi), dim, folded ? ImGuiDir_Right : ImGuiDir_Down, 0.8f);

        // Where it is
        row("##place", "", false, tr("Double-click keys its place. Or move it in the view with the handle"), [this, name = t.name](f32 at) {
            const StageTrack* track = m_cut.stage.find(name);
            Transform place;
            m_cut.time = at;
            if (track && trackPlace(*track, place)) cutsceneAddKey(*track, at, place);
        });
        inTime();
        for (const StageItem& i : t.items)
            if (folded || i.kind == Kind::Key) mark(i, "");
        ImGui::PopClipRect();
        y += rowHeight;
        if (folded) {
            ImGui::PopID();
            continue;
        }
        if ((model && model->ok && !model->clips.empty()) || t.has(Kind::Anim)) {
            row("##anim", tr("Animation"), true, tr("Double-click adds an animation"), newItem(Kind::Anim, t.name, model && !model->clips.empty() ? model->clips.front().name : "idle"));
            inTime();
            for (size_t n = 0; n < t.items.size(); ++n) {
                const StageItem& i = t.items[n];
                if (i.kind != Kind::Anim) continue;
                f32 until = length;
                for (size_t m = n + 1; m < t.items.size(); ++m)
                    if (t.items[m].kind == Kind::Anim) {
                        until = atOf(t.items[m]);
                        break;
                    }
                const AnimationClip* clip = model ? findClip(model->clips, i.name) : nullptr;
                bar(i, std::max(until, atOf(i)), false, !clip ? i.name + " (" + tr("missing") + ")" : i.once ? i.name + " (" + tr("once") + ")" : i.name);
            }
            ImGui::PopClipRect();
            y += rowHeight;
        }
        if ((model && model->ok && !model->shapeKeys.empty()) || t.has(Kind::Face)) {
            row("##face", tr("Face"), true, tr("Double-click adds an expression"), newItem(Kind::Face, t.name, model && !model->shapeKeys.empty() ? model->shapeKeys.front().name : "happy"));
            inTime();
            for (const StageItem& i : t.items)
                if (i.kind == Kind::Face) mark(i, (i.name + " " + mkkit::format("%.0f%%", static_cast<double>(i.weight * 100.0f))).c_str());
            ImGui::PopClipRect();
            y += rowHeight;
        }
        row("##shown", tr("Shown"), true, tr("Double-click hides it from there on, or shows it again"), [this, name = t.name](f32 at) {
            const StageTrack* track = m_cut.stage.find(name);
            StageItem item;
            item.at = at;
            if (track) item.kind = stageVisible(*track, at) ? Kind::Hide : Kind::Show, cutsceneAdd(name, item);
        });
        inTime();
        f32 from = 0.0f;
        bool on = stageVisible(t, -1.0f);
        const auto shown = [&](f32 until) {
            if (on) draw.AddRectFilled(ImVec2(area.xOf(from), y + 8.0f * dpi), ImVec2(area.xOf(until), y + rowHeight - 8.0f * dpi), ImGui::GetColorU32(form::accent(0.35f)), 2.0f * dpi);
        };
        for (const StageItem& i : t.items)
            if (i.kind == Kind::Show || i.kind == Kind::Hide) shown(atOf(i)), from = atOf(i), on = i.kind == Kind::Show;
        shown(length);
        for (const StageItem& i : t.items)
            if (i.kind == Kind::Show || i.kind == Kind::Hide) mark(i, "");
        ImGui::PopClipRect();
        y += rowHeight;
        ImGui::PopID();
    }

    // What plays at its time. Two at once share the row, the later one on top
    for (const auto& [kind, label] : {std::pair{Kind::Sound, trn("Sounds")}, {Kind::Voice, trn("Voice")}, {Kind::Effect, trn("Effects")}, {Kind::Subtitle, trn("Subtitles")}, {Kind::Event, trn("Events")}}) {
        row(label, tr(label), false, trf("Double-click adds: %s", kindLabel(kind)).c_str(), newItem(kind, {}, {}));
        inTime();
        for (const StageItem& i : m_cut.stage.cues) {
            if (i.kind != kind) continue;
            const auto text = m_cut.texts.find(i.name);
            const std::string said = kind == Kind::Subtitle ? (i.object.empty() ? "" : i.object + ": ") + (text == m_cut.texts.end() ? i.name : text->second) : i.name;
            if (i.seconds > 0.0f || kind == Kind::Subtitle) bar(i, atOf(i) + secondsOf(i), true, said);
            else mark(i, said.c_str());
        }
        ImGui::PopClipRect();
        y += rowHeight;
    }
    if (m_cut.drag != kNoLine && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_cut.drag = kNoLine;
    inTime();
    draw.AddLine(ImVec2(area.xOf(length), start.y), ImVec2(area.xOf(length), y), dim, dpi); // the end
    area.playhead(m_cut.time, start.y, y, bright);
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(start.x, y));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::EndChild();
    if (editable && ImGui::BeginDragDropTarget()) { // a model from the asset list
        if (const ImGuiPayload* drop = ImGui::AcceptDragDropPayload(kDragAsset)) {
            const std::string file(static_cast<const char*>(drop->Data), static_cast<size_t>(drop->DataSize));
            const std::vector<std::string>& models = m_assets.modelFiles();
            if (std::find(models.begin(), models.end(), file) != models.end()) change = [this, file] { cutsceneAddActor(file, viewSpot()); };
        }
        ImGui::EndDragDropTarget();
    }
    if (change) change();
}

// ---------------------------------------------------------------- What is picked

void App::drawCutsceneItem() {
    const StageTrack* track = nullptr;
    const StageItem* picked = m_cut.stage.item(m_cut.line, &track);
    if (!picked) {
        if (m_cut.keyed && m_cut.key >= 0 && m_cut.key < static_cast<int>(m_cut.camera.keys.size())) {
            form::section(tr("Camera key"));
            if (ImGui::Button(tr("Take the view"))) {
                CameraPath camera = m_cut.camera;
                const PathKey view = viewKey(camera.keys[static_cast<size_t>(m_cut.key)].time);
                m_cut.key = setPathKey(camera, view);
                return changeCamera(camera);
            }
            ImGui::SetItemTooltip("%s", tr("Moves this key to where the view is. Fly the view there first"));
            ImGui::SameLine();
            ImGui::BeginDisabled(m_cut.camera.keys.size() < 2);
            if (ImGui::Button(tr("Remove"))) removePicked();
            ImGui::EndDisabled();
            return;
        }
        track = m_cut.stage.find(m_cut.track);
        if (!track) return;
        form::section(track->name.c_str());
        const std::string name = track->name;
        bool smooth = track->smooth;
        Transform place;
        const bool placed = trackPlace(*track, place);
        form::label(tr("Way"));
        if (ImGui::Checkbox(tr("Curves through its keys"), &smooth)) return changeCutscene(stageSmooth(m_cut.text, name, smooth));
        ImGui::BeginDisabled(!placed);
        if (ImGui::Button(tr("Key its place"))) return cutsceneAddKey(*track, m_cut.time, place);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Remove from the cutscene"))) return changeCutscene(stageRemoveTrack(m_cut.text, name));
        if (!track->actor()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", placed ? tr("Only what is seen moves: its collision stays, and so do the objects inside it.") : tr("The open scene has no object of this name"));
            ImGui::PopTextWrapPos();
        }
        return;
    }
    if (!m_cut.editing) m_cut.edit = *picked, m_cut.editing = true;
    StageItem& e = m_cut.edit;
    bool done = false;
    const auto drag = [&](const char* id, f32& value, f32 speed, f32 least, f32 most, const char* format) {
        ImGui::DragFloat(id, &value, speed, least, most, format);
        done = done || ImGui::IsItemDeactivatedAfterEdit();
    };
    form::section(kindLabel(e.kind));
    form::label(tr("Time"));
    drag("##at", e.at, 0.01f, 0.0f, 3600.0f, "%.2f s");
    const std::string file = !track ? std::string() : track->actor() ? track->model : [&] {
        for (const Entity& other : m_scene.entities)
            if (other.name == track->name) return other.model;
        return std::string();
    }();
    const ModelEntry* model = file.empty() ? nullptr : &m_assets.model(file);
    switch (e.kind) {
    case Kind::Key: {
        form::label(tr("Position"));
        ImGui::DragFloat3("##position", &e.position.x, 0.02f);
        done = done || ImGui::IsItemDeactivatedAfterEdit();
        form::label(tr("Rotation"));
        ImGui::DragFloat3("##turn", &e.turn.x, 0.5f);
        done = done || ImGui::IsItemDeactivatedAfterEdit();
        form::label(tr("Scale"));
        drag("##scale", e.scale, 0.01f, 0.01f, 100.0f, "%.2f");
        break;
    }
    case Kind::Anim: {
        std::vector<std::string> names;
        if (model)
            for (const AnimationClip& c : model->clips) names.push_back(c.name);
        form::label(tr("Animation"));
        done |= nameField("##name", tr("an animation of its model"), e.name, names);
        form::label(tr("Fade in"));
        drag("##blend", e.blend, 0.01f, 0.0f, 5.0f, "%.2f s");
        form::label(tr("Plays"));
        done |= ImGui::Checkbox(tr("Once"), &e.once);
        ImGui::SetItemTooltip("%s", tr("Then it holds its last frame. Off: round and round"));
        break;
    }
    case Kind::Face: {
        std::vector<std::string> names;
        if (model)
            for (const ShapeKey& k : model->shapeKeys) names.push_back(k.name);
        form::label(tr("Expression"));
        done |= nameField("##name", tr("a shape key of its model"), e.name, names);
        form::label(tr("Weight"));
        form::slider("##weight", &e.weight, 0.0f, 1.0f, "%.2f");
        done = done || ImGui::IsItemDeactivatedAfterEdit();
        break;
    }
    case Kind::Event:
        form::label(tr("Event"));
        done |= nameField("##name", tr("the feedback reaction it plays"), e.name, m_cut.reactions);
        break;
    case Kind::Subtitle: {
        form::label(tr("How long"));
        drag("##seconds", e.seconds, 0.01f, 0.05f, 600.0f, "%.2f s");
        std::vector<std::string> actors;
        for (const StageTrack& t : m_cut.stage.tracks)
            if (t.actor()) actors.push_back(t.name);
        form::label(tr("Who speaks"));
        done |= nameField("##who", tr("nobody: only the text"), e.object, actors);
        std::vector<std::string> keys;
        for (const auto& [key, text] : m_cut.texts) keys.push_back(key);
        form::label(tr("Text"));
        done |= nameField("##text", tr("the text, or its key in assets/strings"), e.name, keys);
        if (const auto text = m_cut.texts.find(e.name); text != m_cut.texts.end()) ImGui::TextWrapped("%s", text->second.c_str());
        break;
    }
    case Kind::Sound:
    case Kind::Voice:
    case Kind::Effect: {
        form::label(kindLabel(e.kind));
        done |= nameField("##name", e.kind == Kind::Sound ? tr("a sound event") : e.kind == Kind::Voice ? tr("a line in assets/voices") : tr("an effect in assets/effects"), e.name,
                          e.kind == Kind::Sound ? m_cut.sounds : e.kind == Kind::Voice ? m_cut.voices : m_cut.effects);
        if (e.kind != Kind::Voice) {
            form::label(tr("Stops after"), tr("0: when it is over by itself"));
            drag("##seconds", e.seconds, 0.01f, 0.0f, 600.0f, e.seconds > 0.0f ? "%.2f s" : tr("its own end"));
        }
        std::vector<std::string> places;
        for (const StageTrack& t : m_cut.stage.tracks) places.push_back(t.name);
        for (const Entity& other : m_scene.entities)
            if (!other.name.empty() && !m_cut.stage.find(other.name)) places.push_back(other.name);
        form::label(tr("At"));
        done |= nameField("##at2", tr("everywhere: an actor or object it comes from"), e.object, places);
        break;
    }
    default: break;
    }
    // Shown in the view while it is typed or dragged
    for (StageTrack& t : m_cut.stage.tracks)
        for (StageItem& i : t.items)
            if (i.line == e.line) i = e;
    if (ImGui::Button(tr("Remove"))) return removePicked();
    ImGui::SameLine();
    if (ImGui::Button(tr("Copy to the shown moment"))) return duplicatePicked();
    if (!done) return;
    if (!stageItemOk(e)) say(trn("A name here is one word, and not empty"));
    changeCutscene(stageSet(m_cut.text, e));
}

void App::drawCutsceneSettings(const CameraClip* clip) {
    std::string changed;
    if (m_cut.keyed) {
        CameraPath camera = m_cut.camera;
        bool done = false;
        static f32 held = 0.0f; // written when the drag is done
        static bool holding = false;
        f32 fov = holding ? held : camera.fovDegrees;
        form::label(tr("Field of view"));
        if (ImGui::DragFloat("##fov", &fov, 0.2f, 5.0f, 150.0f, "%.0f")) held = fov, holding = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) camera.fovDegrees = std::clamp(fov, 5.0f, 150.0f), done = true;
        if (ImGui::IsItemDeactivated()) holding = false;
        form::label(tr("Camera way"));
        done |= ImGui::Checkbox(tr("Smooth"), &camera.smooth);
        if (done) changeCamera(camera);
    } else if (!cutsceneValue(m_cut.text, "file").empty()) {
        form::label(tr("Clip"));
        if (ImGui::BeginCombo("##clip", clip ? clip->name.c_str() : cutsceneValue(m_cut.text, "clip").c_str())) {
            for (const CameraClip& c : m_cut.clips)
                if (ImGui::Selectable(c.name.c_str(), &c == clip)) changed = cutsceneSet(m_cut.text, "clip", c.name);
            ImGui::EndCombo();
        }
    }
    // Written when the drag or the typing is done
    const auto seconds = [&](const char* label, const char* id, const char* key, float fallback, float most, const char* format, const char* tooltip) {
        const std::string said = cutsceneValue(m_cut.text, key);
        static float held = 0.0f;
        static ImGuiID holding = 0;
        float value = said.empty() ? fallback : static_cast<float>(std::atof(said.c_str()));
        form::label(label, tooltip);
        if (holding == ImGui::GetID(id)) value = held;
        if (ImGui::DragFloat(id, &value, 0.01f, 0.0f, most, value > 0.0f || !format ? "%.2f s" : format)) held = value, holding = ImGui::GetItemID();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            char text[32];
            std::snprintf(text, sizeof(text), "%g", static_cast<double>(std::clamp(value, 0.0f, 600.0f)));
            changed = cutsceneSet(m_cut.text, key, text);
        }
        if (ImGui::IsItemDeactivated()) holding = 0;
    };
    const auto yes = [&](const char* label, const char* text, const char* key, bool fallback) {
        const std::string said = cutsceneValue(m_cut.text, key);
        bool value = said.empty() ? fallback : said == "true";
        form::label(label);
        if (ImGui::Checkbox(text, &value)) changed = cutsceneSet(m_cut.text, key, value ? "true" : "false");
    };
    seconds(tr("Blend in"), "##blendIn", "blendIn", 0.0f, 10.0f, nullptr, tr("From the game's camera to the cutscene's"));
    seconds(tr("Blend out"), "##blendOut", "blendOut", 0.8f, 10.0f, nullptr, tr("Back to the game's camera"));
    seconds(tr("Length"), "##length", "length", 0.0f, 600.0f, tr("until all is over"), tr("0: after the camera and everything else on the timeline"));
    yes(tr("Input"), tr("Players can't play meanwhile"), "blockInput", true);
    yes(tr("Players"), tr("Their characters are hidden"), "hidePlayers", false);
    if (changed.empty()) return;
    const bool second = !cutsceneValue(changed, "length").empty() || !cutsceneValue(changed, "hidePlayers").empty();
    changeCutscene(second ? stageVersion2(changed) : changed);
    m_cutAt = 0.0;
}

void App::drawCutscene() {
    m_cutWas = m_cutLook;
    m_cutLook = m_cutFocused = false;
    if (!m_showCutscene) return;
    const float dpi = form::dpi();
    ImGui::SetNextWindowSize(ImVec2(980.0f * dpi, 430.0f * dpi), ImGuiCond_FirstUseEver); // pulled out of the layout
    m_shell.dock.firstBeside("Assets");
    if (std::exchange(m_openCutscene, false)) ImGui::SetNextWindowFocus();
    if (!ImGui::Begin((std::string(tr("Cutscene")) + "###Cutscene").c_str(), &m_showCutscene, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    m_cut.top = ImGui::GetWindowPos().y;
    m_cutFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    loadCutscene();
    const bool editable = !m_coedit.joined();
    if (m_cut.name.empty()) {
        ImGui::TextWrapped("%s", tr("This project has no cutscenes. One moves the camera, characters and objects along a timeline, with sounds, effects and subtitles."));
        ImGui::BeginDisabled(!editable);
        drawNewCutscene();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    // Another object was selected in the scene: the track that goes with it
    if (m_selected != m_cut.selected) {
        m_cut.selected = m_selected;
        const Entity* e = m_scene.find(m_selected);
        const StageTrack* track = e ? m_cut.stage.find(e->name) : nullptr;
        m_cut.track = track && !track->actor() ? track->name : std::string();
    }
    ImGui::SetNextItemWidth(180.0f * dpi);
    if (ImGui::BeginCombo("##cutscene", m_cut.name.c_str())) {
        for (const std::string& name : m_cutNames)
            if (ImGui::Selectable(name.c_str(), name == m_cut.name)) openCutscene(name);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!editable);
    drawNewCutscene();
    ImGui::EndDisabled();
    loadCutscene(); // at once after another one is picked
    const std::string wanted = cutsceneValue(m_cut.text, "clip");
    const CameraClip* clip = nullptr;
    for (const CameraClip& c : m_cut.clips)
        if (c.name == wanted) clip = &c;
    if (!clip && wanted.empty() && !m_cut.clips.empty()) clip = &m_cut.clips.front();
    const f32 end = cutsceneEnd(clip);
    f32 length = end; // the tracks also show what comes after the end
    for (const StageItem& i : m_cut.stage.cues) length = std::max(length, i.at + i.seconds);
    for (const StageTrack& t : m_cut.stage.tracks)
        if (!t.items.empty()) length = std::max(length, t.items.back().at);
    length = std::max(length, 1.0f);

    ImGui::SameLine();
    const f32 playWidth = std::max(ImGui::CalcTextSize(tr("Pause")).x, ImGui::CalcTextSize(tr("Play")).x) + ImGui::GetStyle().FramePadding.x * 2.0f; // the row stays as it is
    if (ImGui::Button(m_cut.playing ? tr("Pause") : tr("Play"), ImVec2(playWidth, 0.0f))) {
        m_cut.playing = !m_cut.playing;
        if (m_cut.playing && m_cut.time >= end) m_cut.time = 0.0f;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text(tr("%.2f of %.2f s"), static_cast<double>(m_cut.time), static_cast<double>(end));
    ImGui::SameLine();
    ImGui::BeginDisabled(!editable);
    drawCutsceneAdd();
    ImGui::SameLine();
    const bool noCamera = cutsceneValue(m_cut.text, "file").empty();
    if (m_cut.keyed || noCamera) {
        ImGui::BeginDisabled(m_view2d);
        if (actionButton(kIconCamera, tr("Key from view"))) keyCamera(m_cut.time);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Fly the view where the camera should be, pick the time on the ruler, then add the key"));
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(m_cutUndo.empty());
    if (ImGui::Button(tr("Undo"))) stepCutscene(true);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    form::sameLineIfFits(ImGui::CalcTextSize(tr("Look through the camera")).x + 40.0f * dpi);
    ImGui::Checkbox(tr("Look through the camera"), &m_cut.look);
    form::sameLineIfFits(ImGui::CalcTextSize(tr("Preview")).x + 40.0f * dpi);
    ImGui::Checkbox(tr("Preview"), &m_cut.show);
    ImGui::SetItemTooltip("%s", tr("The view shows the actors, and objects where the cutscene has them. Off: the scene as it is"));
    if (m_linkFound && m_linkMode != "play") {
        form::sameLineIfFits(ImGui::CalcTextSize(tr("Play in the editor")).x + 40.0f * dpi);
        if (ImGui::Button(tr("Play in the editor"))) linkLook(0, m_cut.name);
        ImGui::SetItemTooltip("%s", tr("With its sounds and effects"));
    }
    if (!ImGui::GetIO().WantCaptureMouse && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
        m_cut.look = false; // flying off: the own camera again
    if (m_cut.playing) {
        m_cut.time += ImGui::GetIO().DeltaTime;
        if (m_cut.time >= end) m_cut.time = end, m_cut.playing = false;
    }
    if (!m_cut.error.empty()) ImGui::TextColored(mkkit::warning(), "%s: %s", cutsceneValue(m_cut.text, "file").c_str(), m_cut.error.c_str());
    else if (!clip && !noCamera) ImGui::TextColored(mkkit::warning(), "%s", tr("The camera file or its animation is missing"));
    for (const StageProblem& p : stageProblems(m_cut.text))
        ImGui::TextColored(mkkit::warning(), "%s", trf("Line %d is left out. Expected: %s", p.line, p.expected.c_str()).c_str());

    // The tracks, and beside them what is picked
    const float side = std::min(300.0f * dpi, ImGui::GetContentRegionAvail().x * 0.36f), height = std::max(ImGui::GetContentRegionAvail().y, 120.0f * dpi);
    if (ImGui::BeginChild("##time", ImVec2(-side - ImGui::GetStyle().ItemSpacing.x, height), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) drawCutsceneTracks(height, length);
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##item", ImVec2(0, height))) {
        ImGui::BeginDisabled(!editable);
        drawCutsceneItem();
        if (form::foldSection(tr("Cutscene settings"), nullptr)) drawCutsceneSettings(clip);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();

    if (m_cut.look && clip && !m_view2d) m_cutLook = true, m_cutKey = sampleCamera(*clip, m_cut.time);
    ImGui::End();
}

// ---------------------------------------------------------------- The moment in the view

const StageTrack* App::cutTrack(const Entity& e) const {
    if (!cutShown() || e.name.empty() || isMarker(e) || isArea(e) || e.is(kKindPointLight)) return nullptr;
    const StageTrack* track = m_cut.stage.find(e.name);
    return track && !track->actor() ? track : nullptr;
}

bool App::trackPlace(const StageTrack& track, Transform& out) const {
    Transform own;
    if (!track.actor()) {
        const auto e = std::find_if(m_scene.entities.begin(), m_scene.entities.end(), [&](const Entity& other) { return other.name == track.name; });
        if (e == m_scene.entities.end()) return false;
        own = worldTransform(m_scene, *e);
    }
    out = own;
    if (m_cut.moving && track.name == m_cut.track) return out = m_cut.moved, true;
    if (StagePlace at; stagePlace(track, m_cut.time, at)) out.position = at.position, out.rotation = at.rotation, out.scale = own.scale * at.scale;
    return true;
}

bool App::namedPlace(const std::string& name, Vec3& out) const {
    Transform at;
    if (const StageTrack* track = m_cut.stage.find(name); track && trackPlace(*track, at)) return out = at.position, true;
    for (const Entity& e : m_scene.entities)
        if (e.name == name) return out = worldTransform(m_scene, e).position, true;
    return false;
}

void App::addStagedModel(DrawList& list, const StageTrack& track, const ModelEntry& model, InstanceData inst) {
    m_palette.clear();
    if (model.skinned()) {
        stagePose(track, model.skeleton, model.clips, m_cut.time, m_pose);
        skinPalette(model.skeleton, m_pose, m_palette);
    }
    const std::vector<StageFace> faces = model.movable == kNoMesh ? std::vector<StageFace>{} : stageFaces(track, m_cut.time);
    if (faces.empty()) {
        if (model.skinned()) list.addSkinned(model.mesh, inst, m_palette.data(), static_cast<u32>(m_palette.size()));
        else list.add(model.mesh, inst);
        return;
    }
    std::vector<f32> weights;
    for (const ShapeKey& key : model.shapeKeys) weights.push_back(key.rest);
    for (const StageFace& face : faces)
        for (size_t i = 0; i < weights.size(); ++i)
            if (model.shapeKeys[i].name == face.shape) weights[i] += (face.weight - weights[i]) * face.share;
    std::vector<VertexOffset> offsets(model.movedVertices);
    for (size_t i = 0; i < weights.size(); ++i)
        if (weights[i] != 0.0f)
            for (const ShapeKey::Move& move : model.shapeKeys[i].moves)
                offsets[move.vertex].position += move.position * weights[i], offsets[move.vertex].normal += move.normal * weights[i];
    list.addSkinned(model.movable, inst, m_palette.data(), static_cast<u32>(m_palette.size()), nullptr, offsets.data(), model.movedVertices);
}

void App::addActors(DrawList& list) {
    for (const StageTrack& t : m_cut.stage.tracks) {
        if (!t.actor() || !stageVisible(t, m_cut.time)) continue;
        const ModelEntry& model = m_assets.model(t.model);
        Transform at;
        if (!model.ok) {
            reportProblem("Cutscene " + m_cut.name + ": " + t.model + ": " + model.error);
            continue;
        }
        if (!trackPlace(t, at)) continue;
        InstanceData inst;
        inst.position = at.position, inst.rotation = at.rotation, inst.scale = at.scale;
        addStagedModel(list, t, model, inst);
        if (!model.skinned()) continue;
        Entity holder; // for what the model's .import has it hold
        holder.id = kActorId, holder.model = t.model;
        holder.position = at.position, holder.rotation = at.rotation, holder.scale = at.scale;
        addHeldLines(list, holder, model);
    }
}

bool App::drawStageGizmo() {
    const StageTrack* track = cutShown() ? m_cut.stage.find(m_cut.track) : nullptr;
    const bool using_ = ImGuizmo::IsUsing();
    if (m_cut.moving && (!using_ || !track)) { // let go: the key of this moment
        m_cut.moving = false;
        if (track) cutsceneAddKey(*track, std::round(m_cut.time * 1000.0f) / 1000.0f, m_cut.moved);
        track = m_cut.stage.find(m_cut.track);
    }
    Transform at;
    if (!track || m_coedit.joined() || m_uiW < 2.0f || viewTool() != ViewTool::None || !trackPlace(*track, at)) return false;
    f32 matrix[16];
    compose(at, matrix);
    ImGuizmo::SetOrthographic(m_view2d);
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(m_uiX, m_uiY, m_uiW, m_uiH);
    ImGuizmo::SetGizmoSizeClipSpace(0.13f);
    const ImGuizmo::OPERATION op = m_gizmo == Gizmo::Rotate ? ImGuizmo::ROTATE : m_gizmo == Gizmo::Scale ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE;
    const f32 step = op == ImGuizmo::TRANSLATE ? m_snapMove : op == ImGuizmo::ROTATE ? m_snapRotate : m_snapScale;
    const f32 snap[3] = {step, step, step};
    const Mat4 view = viewMatrix(), proj = projMatrix();
    if (ImGuizmo::Manipulate(&view.m[0][0], &proj.m[0][0], op, m_gizmoLocal || op == ImGuizmo::SCALE ? ImGuizmo::LOCAL : ImGuizmo::WORLD, matrix, nullptr,
                             ImGui::GetIO().KeyCtrl != m_alwaysSnap ? snap : nullptr)) {
        Transform to;
        decompose(matrix, to);
        if (op == ImGuizmo::SCALE) { // one size for all three: the axis that was pulled
            f32 times = 1.0f;
            for (const auto& [a, b] : {std::pair{to.scale.x, at.scale.x}, {to.scale.y, at.scale.y}, {to.scale.z, at.scale.z}})
                if (b != 0.0f && std::fabs(a / b - 1.0f) > std::fabs(times - 1.0f)) times = a / b;
            to.scale = at.scale * times;
        } else {
            to.scale = at.scale;
        }
        m_cut.moved = to, m_cut.moving = true, m_cut.playing = false;
    }
    m_gizmoUsing = ImGuizmo::IsUsing() || ImGuizmo::IsOver();
    return true;
}

// The way of the picked track, where effects play, and the subtitles
void App::drawStageOverlay() {
    if (!cutShown()) return;
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    const float dpi = form::dpi();
    const ImU32 color = IM_COL32(255, 200, 60, 255), dark = IM_COL32(20, 20, 24, 220);
    const auto label = [&](ImVec2 at, const std::string& text) {
        draw.AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), dark, text.c_str());
        draw.AddText(at, IM_COL32_WHITE, text.c_str());
    };
    if (const StageTrack* track = m_cut.stage.find(m_cut.track); track && track->has(Kind::Key)) {
        f32 from = -1.0f, to = 0.0f;
        for (const StageItem& i : track->items)
            if (i.kind == Kind::Key) {
                if (from < 0.0f) from = i.at;
                to = i.at;
                ImVec2 at;
                if (project(i.position, at.x, at.y)) draw.AddCircleFilled(at, i.line == m_cut.line ? 5.5f * dpi : 3.5f * dpi, color), draw.AddCircle(at, (i.line == m_cut.line ? 6.5f : 4.5f) * dpi, dark);
            }
        ImVec2 last;
        bool had = false;
        const int steps = std::clamp(static_cast<int>((to - from) * 15.0f), 1, 400);
        for (int i = 0; i <= steps && to > from; ++i) {
            StagePlace p;
            ImVec2 at;
            const bool seen = stagePlace(*track, from + (to - from) * static_cast<f32>(i) / static_cast<f32>(steps), p) && project(p.position, at.x, at.y);
            if (seen && had) draw.AddLine(last, at, color, 1.5f * dpi);
            last = at, had = seen;
        }
    }
    float bottom = m_uiY + m_uiH - 40.0f * dpi;
    if (m_cut.top > m_uiY + m_uiH * 0.3f) bottom = std::min(bottom, m_cut.top - 20.0f * dpi); // not under the window
    for (const StageItem& i : m_cut.stage.cues) {
        if (i.at > m_cut.time || m_cut.time >= i.at + std::max(i.seconds, i.kind == Kind::Event ? 0.0f : 0.3f)) continue;
        if (i.kind == Kind::Subtitle) {
            const auto found = m_cut.texts.find(i.name);
            const std::string text = (i.object.empty() ? "" : i.object + ": ") + (found == m_cut.texts.end() ? i.name : found->second);
            const float size = ImGui::GetFontSize() * 1.35f, wrap = m_uiW * 0.7f;
            const ImVec2 box = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, wrap, text.c_str());
            const ImVec2 at(m_uiX + (m_uiW - box.x) * 0.5f, bottom - box.y);
            draw.AddRectFilled(ImVec2(at.x - 10.0f * dpi, at.y - 5.0f * dpi), ImVec2(at.x + box.x + 10.0f * dpi, at.y + box.y + 5.0f * dpi), IM_COL32(0, 0, 0, 150), 4.0f * dpi);
            draw.AddText(ImGui::GetFont(), size, at, IM_COL32_WHITE, text.c_str(), nullptr, wrap);
            bottom = at.y - 14.0f * dpi;
        } else if (Vec3 place; i.kind == Kind::Effect || !i.object.empty()) {
            ImVec2 at;
            if (!i.object.empty() && !namedPlace(i.object, place)) continue;
            if (!project(place, at.x, at.y)) continue;
            draw.AddCircle(at, 10.0f * dpi, color, 0, 2.0f * dpi);
            label(ImVec2(at.x + 14.0f * dpi, at.y - ImGui::GetFontSize() * 0.5f), std::string(kindLabel(i.kind)) + ": " + i.name);
        }
    }
}

} // namespace mkrender::tool
