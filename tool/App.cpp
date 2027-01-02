// MkRender window: setup, scene files, undo, selection, view state, preferences, camera, picking, terrain brush.
#include "AppShared.h"
#include "AssetImport.h"
#include "AssetOps.h"
#include <stb_image.h>

namespace mkrender::tool {

// ---------------------------------------------------------------- Setup and files

bool App::init(SDL_Window* sdlWindow, Renderer& renderer) {
    m_window = sdlWindow;
    m_renderer = &renderer;
    m_assets.init(renderer);
    loadPrefs();
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    m_edit.report = [this](const std::string& text) { log(text); };
    m_edit.assetSink = [this](const Op& op, Op* inv, bool apply) { return assetOp(op, inv, apply); };
#ifndef NDEBUG
    m_edit.setCheck(true);
#endif
    newScene();
    return true;
}

void App::shutdown() {
    cancelNavBake();
    m_recovery.close();
}

void App::post(const std::string& line, const std::string& notice) {
    SDL_Log("%s", line.c_str());
    m_log.push_back(line);
    while (m_log.size() > 300) m_log.pop_front();
    m_notices.clearSucceeded();
    m_notices.add(notice, line.rfind("Cannot", 0) == 0);
}

std::string App::title() const {
    std::string name = m_path.empty() ? "untitled.scene" : utf8Of(pathOf(m_path).filename());
    if (m_dirtyNow) name += " *";
    if (!m_project.empty()) name += " - " + utf8Of(pathOf(m_project).filename());
    return name + " - MkRender";
}

bool App::dirty() const { return writeScene(m_scene) != m_savedText || m_assets.hasUnsavedEdits() || materialDirty(); }

std::string App::projectSetting(const std::string& key) const {
    if (m_project.empty()) return {};
    std::ifstream in(pathOf(m_project) / "mealkit.project");
    std::string lineText;
    while (std::getline(in, lineText)) {
        if (!lineText.empty() && lineText.back() == '\r') lineText.pop_back();
        if (lineText.rfind(key + " ", 0) == 0) return lineText.substr(key.size() + 1);
    }
    return {};
}

void App::setLightingModel(LightingModel model) {
    m_lighting = model;
    m_renderer->setLightingModel(model);
}

namespace {
bool loadRampImage(const std::string& path, Image& out) {
    std::string bytes;
    int w = 0, h = 0, comp = 0;
    if (!readText(path, bytes)) return false;
    stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels) return false;
    out.width = static_cast<u32>(w);
    out.height = static_cast<u32>(h);
    out.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
    stbi_image_free(pixels);
    return true;
}
} // namespace

void App::readLook() {
    const std::string path = utf8Of(pathOf(m_project) / "mealkit.project");
    std::ifstream in(pathOf(path), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string before = m_look.lightingModel;
    const bool first = m_lookTime == std::filesystem::file_time_type{};
    m_look = parseProjectLook(text);
    m_lookTime = fileTime(path);
    // A model picked in the View menu stays until the project's own changes
    if (first || before != m_look.lightingModel)
        setLightingModel(m_look.lightingModel == "Toon" ? LightingModel::Toon : m_look.lightingModel == "Unlit" ? LightingModel::Unlit : LightingModel::Pbr);
    applyLook();
}

void App::applyLook() {
    applyProjectLook(m_gameLook ? m_look : ProjectLook{}, *m_renderer, m_lensEffects);
    applyToonRamp();
}

void App::applyToonRamp() {
    const std::string path = m_gameLook && !m_look.toonRamp.empty() ? m_assets.resolve(m_look.toonRamp) : std::string();
    m_rampTime = path.empty() ? std::filesystem::file_time_type{} : fileTime(path);
    Image ramp;
    if (!path.empty() && !loadRampImage(path, ramp)) reportProblem("Toon ramp " + m_look.toonRamp + ": cannot read the image, the default 3 steps are used");
    m_renderer->setToonRamp(ramp.width ? &ramp : nullptr);
}

void App::pollLook() {
    if (m_project.empty() || m_time < m_lookCheck) return;
    m_lookCheck = m_time + 1.0;
    if (fileTime(utf8Of(pathOf(m_project) / "mealkit.project")) != m_lookTime) readLook();
    else if (m_gameLook && !m_look.toonRamp.empty() && fileTime(m_assets.resolve(m_look.toonRamp)) != m_rampTime) applyToonRamp();
}

void App::projectOpened() {
    m_lookTime = {}; // another project: its lighting model is taken

    mkcontract::readProject(m_project, m_info);
    if (m_remember && m_info.valid) mkcontract::addRecentProject(m_project);
    m_recovery.open(m_userDir, m_project);
    m_prefabs = PrefabLibrary([this](const std::string& file, std::string& text) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(pathOf(m_assets.resolve(file)), ec)) return false;
        std::ifstream in(pathOf(m_assets.resolve(file)), std::ios::binary);
        if (!in) return false;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    });
    m_prefabTimes.clear();
    m_imports.clear();
    m_importUndo.clear();
    closeMaterialInstance();
}

bool App::openProject(const std::string& dir) {
    if (coeditBlocks("Opening another project")) return false;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(pathOf(dir) / "mealkit.project", ec)) {
        say(trn("Not a MealKit project (no mealkit.project): %s"), dir.c_str());
        return false;
    }
    m_project = utf8Of(std::filesystem::absolute(pathOf(dir), ec).lexically_normal());
    mkkit::crashInfo("project", m_project);
    projectOpened();
    m_assets.setAssetsDir(utf8Of(pathOf(m_project) / "assets"));
    reloadKinds();
    readLook();
    m_view2d = projectSetting("view2d") == "true";
    if (m_view2d) { // face the XY plane around the origin
        m_yaw = m_pitch = 0.0f;
        m_pivot = {0.0f, 0.0f, 0.0f};
        m_distance = 12.0f;
    }
    say(trn("Project %s%s"), m_project.c_str(), m_view2d ? " (2D)" : "");
    const std::string main = projectSetting("scene");
    if (!main.empty()) return loadScenePath(m_assets.resolve(main));
    const std::vector<std::string> scenes = m_assets.files(".scene");
    if (!scenes.empty()) return loadScenePath(m_assets.resolve(scenes.front()));
    newScene();
    return true;
}

bool App::openFile(const std::string& path) {
    const std::string ext = lower(utf8Of(pathOf(path).extension()));
    // The project is the folder above the nearest "assets" folder
    std::error_code ec;
    for (std::filesystem::path p = std::filesystem::absolute(pathOf(path), ec).parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path()) {
        if (std::filesystem::is_regular_file(p / "mealkit.project", ec)) {
            if (utf8Of(p) != m_project) {
                m_project = utf8Of(p);
                projectOpened();
                m_assets.setAssetsDir(utf8Of(p / "assets"));
                reloadKinds();
                readLook();
            }
            break;
        }
    }
    if (ext == ".scene") return loadScenePath(path);
    if (ext == ".gltf" || ext == ".glb" || ext == ".vrm") {
        newScene();
        Entity e = makeEntity(kKindDecoration);
        e.name = utf8Of(pathOf(path).stem());
        e.model = m_assets.relative(utf8Of(std::filesystem::absolute(pathOf(path), ec)));
        e.color = 0xFFFFFFFF;
        e.position = {};
        const std::string model = e.model;
        addEntity(std::move(e));
        lookForToon({model});
        m_edit.reset(); // the model is the scene as opened: nothing to undo
        frameSelected();
        return true;
    }
    say(trn("Cannot open %s: not a .scene, .gltf, .glb or .vrm file"), path.c_str());
    return false;
}

bool App::loadScenePath(const std::string& path) {
    if (coeditBlocks("Opening another scene")) return false;
    Scene scene;
    std::string error;
    std::vector<std::string> warnings;
    if (!loadScene(path, scene, error, &warnings)) {
        say(trn("Cannot open %s: %s"), path.c_str(), error.c_str());
        return false;
    }
    m_scene = std::move(scene);
    m_path = path;
    m_assets.discardEdits(); // painted heightmaps/scatter of the scene left behind (the save prompt came first)
    m_brushEdits.clear();
    m_brushStroke = false;
    m_savedText = writeScene(m_scene);
    m_edit.reset();
    m_fileTime = fileTime(path);
    m_externalChange = false;
    m_warnings = warnings;
    m_selected = 0;
    m_selection.clear(); // else the same numbers stay selected in another scene
    m_pinned.clear();
    m_selectionHistory.clear();
    m_autosaveAt = m_time + m_autosaveMinutes * 60.0;
    loadViewState();
    addRecent(path);
    const unsigned objects = static_cast<unsigned>(m_scene.entities.size()); // the log has the whole path, the notice only the name
    post(mkkit::format("Opened %s (%u objects)", path.c_str(), objects), trf("Opened %s (%u objects)", utf8Of(pathOf(path).filename()).c_str(), objects));
    for (const std::string& w : warnings) log("  " + w);
    // Look at everything drawn
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const Entity& e : m_scene.entities) {
        const Transform w = worldTransform(m_scene, e);
        const bool sea = e.is(kKindWater) && std::max(std::abs(w.scale.x), std::abs(w.scale.z)) > 200.0f; // to the horizon: the land is what counts
        const Vec3 half = isMarker(e) || e.is(kKindScatter) || sea ? Vec3{} : Vec3{std::abs(w.scale.x), std::abs(w.scale.y), std::abs(w.scale.z)} * 0.5f;
        lo = {std::min(lo.x, w.position.x - half.x), std::min(lo.y, w.position.y - half.y), std::min(lo.z, w.position.z - half.z)};
        hi = {std::max(hi.x, w.position.x + half.x), std::max(hi.y, w.position.y + half.y), std::max(hi.z, w.position.z + half.z)};
    }
    if (m_scene.entities.empty()) lo = hi = {};
    m_pivot = (lo + hi) * 0.5f;
    m_pitch = 0.6f;
    m_distance = std::clamp(length(hi - lo) * 0.5f / std::sin(m_fov * kDeg * 0.5f) * 0.8f, 5.0f, 600.0f);
    return true;
}

void App::newScene() {
    if (coeditBlocks("A new scene")) return;
    m_scene = Scene{};
    m_path.clear();
    m_assets.discardEdits(); // painted heightmaps/scatter of the scene left behind (the save prompt came first)
    m_brushEdits.clear();
    m_brushStroke = false;
    m_savedText = writeScene(m_scene);
    m_edit.reset();
    m_warnings.clear();
    m_selected = 0;
    m_pinned.clear();
    m_selectionHistory.clear();
    m_hidden.clear();
    m_locked.clear();
    m_hiddenLayers.clear();
    m_lockedLayers.clear();
    for (Bookmark& b : m_bookmarks) b = {};
    m_pivot = {};
    m_distance = 12.0f;
}

bool App::save() {
    if (materialDirty() && !saveMaterialInstance()) return false;
    if (m_path.empty()) {
        saveAs();
        return false;
    }
    std::string error;
    if (!saveScene(m_path, m_scene, error)) {
        say(trn("Cannot save %s: %s"), m_path.c_str(), error.c_str());
        return false;
    }
    if (!m_assets.saveEdits(error)) say(trn("Cannot save painted files: %s"), error.c_str());
    m_savedText = writeScene(m_scene);
    m_fileTime = fileTime(m_path);
    m_externalChange = false;
    m_autosaveAt = m_time + m_autosaveMinutes * 60.0;
    addRecent(m_path);
    saveViewState();
    say(trn("Saved %s"), m_path.c_str());
    if (!m_assets.assetsDir().empty()) updateSceneHolders(m_assets.relative(m_path));
    return true;
}

void App::saveAs() {
    std::string where = m_assets.assetsDir().empty() ? std::string() : utf8Of(pathOf(m_assets.assetsDir()) / "scenes");
    m_saveDialog.saveFile(m_window, {{tr("Scene"), "scene"}}, where);
}

void App::drawNameScene() {
    const char* title = "###namescene";
    if (m_nameScene) {
        ImGui::OpenPopup(title);
        m_nameScene = false;
    }
    if (!ImGui::BeginPopupModal((std::string(tr("Save scene")) + title).c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputTextWithHint("##name", tr("Name"), m_sceneName, sizeof(m_sceneName), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::filesystem::path file = pathOf(m_assets.assetsDir()) / "scenes" / pathOf(std::string(m_sceneName) + ".scene");
    std::error_code ec;
    // The project's list of scenes to ship is separated by spaces, and a rename refuses them
    const bool spaced = std::strchr(m_sceneName, ' ') != nullptr;
    const bool good = m_sceneName[0] && !spaced && !std::strpbrk(m_sceneName, "/\\:*?\"<>|"), taken = good && std::filesystem::exists(file, ec);
    if (spaced) ImGui::TextColored(mkkit::danger(), "%s", tr("A scene's name can't have spaces: use _ instead"));
    else if (taken) ImGui::TextColored(mkkit::danger(), "%s", tr("There is a file of that name already"));
    else ImGui::TextDisabled("scenes/%s.scene", m_sceneName);
    ImGui::BeginDisabled(!good || taken);
    if (ImGui::Button(tr("Save")) || (entered && good && !taken)) {
        std::filesystem::create_directories(file.parent_path(), ec);
        m_path = utf8Of(file);
        save();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::reloadFromDisk() {
    if (m_path.empty() || coeditBlocks("Reload from disk")) return;
    const u32 keep = m_selected;
    const Vec3 pivot = m_pivot;
    const f32 distance = m_distance;
    if (loadScenePath(m_path)) {
        m_pivot = pivot;
        m_distance = distance;
        if (m_scene.find(keep)) m_selected = keep;
    }
}

std::string App::kindsPath() const { return m_project.empty() ? std::string() : utf8Of(pathOf(m_project) / "build" / "editor" / "kinds.txt"); }

void App::reloadKinds() {
    const std::string path = kindsPath();
    m_kindsTime = path.empty() ? std::filesystem::file_time_type{} : fileTime(path);
    std::string error;
    if (m_kindsTime != std::filesystem::file_time_type{} && loadKinds(path, error)) {
        m_kindsLoaded = true;
        m_noGroupKind = addGroupKind();
        m_noEffectKind = addEffectKind();
        size_t game = 0;
        for (const KindInfo& k : kinds()) game += k.game ? 1 : 0;
        say(trn("Object kinds: %u (%u from the game) from %s"), static_cast<unsigned>(kinds().size()), static_cast<unsigned>(game), path.c_str());
        return;
    }
    if (!error.empty()) say(trn("Object kinds: %s"), error.c_str());
    resetKinds();
    m_kindsLoaded = m_noGroupKind = m_noEffectKind = false;
}

void App::checkExternalChange() {
    if (m_path.empty() || m_time < m_fileCheck) return;
    m_fileCheck = m_time + 1.0;
    const auto t = fileTime(m_path);
    if (t == m_fileTime || t == std::filesystem::file_time_type{}) return;
    if (!dirty()) {
        say(trn("Reloaded (changed on disk)"));
        reloadFromDisk();
    } else {
        m_externalChange = true;
    }
}

void App::openPending() {
    reportRefusedDrops();
    for (mkkit::FileDialog* dialog : {&m_sceneDialog, &m_projectDialog, &m_saveDialog})
        if (const std::string why = dialog->takeProblem(); !why.empty()) {
            // A Linux desktop without a portal or zenity: a scene can still be saved, by name, among the project's scenes. The question for the
            // name is answer enough, so no red message beside it
            if (dialog == &m_saveDialog && !m_assets.assetsDir().empty()) m_nameScene = true;
            else say(trn("Cannot open the file dialog: %s"), why.c_str());
        }
    std::string path;
    if (m_saveDialog.take(path)) {
        if (lower(utf8Of(pathOf(path).extension())) != ".scene") path += ".scene";
        // A scene of the project can't have a space in its name (drawNameScene): ask again
        std::string name = utf8Of(pathOf(path).stem());
        const std::string dir = m_assets.assetsDir().empty() ? std::string() : mkcontract::normalizeDirectory(m_assets.assetsDir());
        if (name.find(' ') != std::string::npos && !dir.empty() && mkcontract::sameDirectory(utf8Of(pathOf(path)).substr(0, dir.size()), dir)) {
            std::replace(name.begin(), name.end(), ' ', '_');
            std::snprintf(m_sceneName, sizeof(m_sceneName), "%s", name.c_str());
            m_nameScene = true;
            return;
        }
        m_path = path;
        save();
        return;
    }
    if (m_projectDialog.take(path)) m_pending = "project:" + path;
    if (m_sceneDialog.take(path)) m_pending = path;
    path.clear();
    path.swap(m_pending);
    if (!path.empty()) guarded(Pending::OpenPath, path); // "project:<folder>" or a file
}

// A file from the file manager or another tool: an asset of this project goes into the scene where it was let go, one from elsewhere
// is imported, anything else is opened
void App::dropFile(const std::string& file, f32 x, f32 y) {
    const std::string path = utf8Of(pathOf(file).lexically_normal()), dir = m_assets.assetsDir().empty() ? std::string() : mkcontract::normalizeDirectory(m_assets.assetsDir());
    std::string asset = !dir.empty() && path.size() > dir.size() + 1 && mkcontract::sameDirectory(path.substr(0, dir.size()), dir) ? path.substr(dir.size() + 1) : std::string();
    std::replace(asset.begin(), asset.end(), '\\', '/');
    const bool overView = x >= m_uiX && x < m_uiX + m_uiW && y >= m_uiY && y < m_uiY + m_uiH;
    Vec3 at = m_pivot;
    groundPoint(x, y, at);
    if (!asset.empty() && !showStart() && mkkit::hasExtension(asset, {".glb", ".gltf", ".vrm", ".prefab", ".png"})) {
        placeAsset(asset, at);
        return;
    }
    // From elsewhere into an open project: copied in as an asset (over the view it is placed too). To only look at a model: File > Open scene
    if (asset.empty() && !showStart() && !dir.empty() && assetimport::importable(path)) {
        queueImport(path, assetFolderAt(x, y), overView ? &at : nullptr);
        return;
    }
    // Only one file can be opened, but every file that can't be is named (reportRefusedDrops)
    const std::string name = utf8Of(pathOf(path).filename());
    if (mkkit::hasExtension(path, {".scene", ".gltf", ".glb", ".vrm"}) || name == "mealkit.project") setPending(file);
    else if (!asset.empty() && assetimport::importable(path)) m_refusedAssets += (m_refusedAssets.empty() ? "" : ", ") + name;
    else m_refusedDrops += (m_refusedDrops.empty() ? "" : ", ") + name;
}

// The files of one drop arrive one at a time: one message for all of them
void App::reportRefusedDrops() {
    if (!m_refusedDrops.empty()) {
        if (!m_assets.assetsDir().empty() && !showStart()) say(trn("Cannot open %s: not a .scene, .gltf, .glb, .vrm, .png, .hdr, .cube or .prefab file"), m_refusedDrops.c_str());
        else say(trn("Cannot open %s: not a .scene, .gltf, .glb or .vrm file"), m_refusedDrops.c_str());
    }
    if (!m_refusedAssets.empty()) say(trn("Cannot open %s: it is already in the project's assets"), m_refusedAssets.c_str());
    m_refusedDrops.clear();
    m_refusedAssets.clear();
}

// Runs now when nothing is edited, else drawSaveDialog asks first
void App::guarded(Pending action, const std::string& path) {
    m_pendingAction = action;
    m_pendingActionPath = path;
    if (!dirty()) runPending();
}

void App::runPending() {
    const Pending action = m_pendingAction;
    m_pendingAction = Pending::None;
    switch (action) {
    case Pending::Quit: m_quitConfirmed = true; break;
    case Pending::NewScene:
        newScene();
        m_blankScene = true;
        break;
    case Pending::OpenPath:
        if (m_pendingActionPath.rfind("project:", 0) == 0) openProject(m_pendingActionPath.substr(8));
        else openFile(m_pendingActionPath);
        break;
    case Pending::None: break;
    }
}

void App::requestQuit() { guarded(Pending::Quit); }

// ---------------------------------------------------------------- Editing

void App::endEditStep() {
    markOverrides();
    m_edit.commit();
}

void App::undo(bool redo) {
    if (m_edit.hasPending()) endEditStep();
    int brush = -1;
    if (!m_edit.step(!redo, &brush)) return;
    if (brush >= 0) { // a brush stroke: swap the painted file's data
        if (static_cast<size_t>(brush) < m_brushEdits.size()) swapBrushEdit(m_brushEdits[static_cast<size_t>(brush)]);
        return;
    }
    syncSelection();
    m_eulerFor = 0;
}

void App::drawHistory() {
    for (int n = mkkit::historyPanel(m_shell.dock, "Hierarchy", m_edit.stepsDone(), [this] { return m_edit.stepNames(); }); n != 0; n += n < 0 ? 1 : -1) undo(n > 0);
}

void App::showCrash(const std::string& report) { mkkit::crashNotice(m_notices, "MkRender", report); }

Entity App::makeEntity(const std::string& kind, const Vec3* at) {
    const KindInfo* info = findKind(kind);
    Entity e;
    e.kind = kind;
    e.name = info ? info->label : kind;
    e.position = at ? *at : m_pivot;
    e.fields = defaultFields(kind);
    if (kind == kKindSpawn) e.color = rgba(255, 220, 90);
    if (kind == kKindProbe || kind == kKindReverb || kind == kKindPostArea) e.scale = {10, 5, 10};
    if (kind == kKindGiVolume) e.scale = {24, 6, 24};
    if (kind == kKindOccluder) e.scale = {6, 3, 0.3f};
    if (kind == kKindDecal) e.scale = {2, 1, 2}; // lies on the ground: half a meter up and down
    if (kind == kKindEffect) { // starts with one of the project's effects, so that something is seen
        const std::vector<std::string> names = m_project.empty() ? std::vector<std::string>() : effectNames(pathOf(m_project) / "assets");
        if (!names.empty()) e.setField("effect", names.front());
    }
    if (kind == kKindWater) {
        e.scale = {8, 2, 8};
        e.setField("surface", "true"); // off by default for scenes from before, which have a model there
    }
    if (kind == kKindTerrain) e.scale = {64, 8, 64};
    return e;
}

u32 App::addEntity(Entity e) {
    const u32 id = m_edit.create(std::move(e));
    if (id) m_selected = id;
    return id;
}

u32 App::addEntity(const std::string& kind, const Vec3* at) { return addEntity(makeEntity(kind, at)); }

// New objects with their ids set (0: the next free one) in the order of the file; `parent` may name another one of them
void App::createGroup(std::vector<Entity> copies) {
    std::vector<u32> parents; // wanted parent of each copy (an id of the scene or of another copy's old id)
    for (Entity& e : copies) {
        parents.push_back(e.parent);
        e.parent = 0;
    }
    std::vector<u32> ids;
    for (Entity& e : copies) ids.push_back(m_edit.create(e)); // the order of the file; the parents once all are there
    for (size_t i = 0; i < copies.size(); ++i)
        if (ids[i] && parents[i]) m_edit.setParent(ids[i], parents[i]);
}

void App::duplicateSelected() {
    std::vector<Entity> copies;
    for (const u32 root : selectedRoots())
        for (const u32 id : subtree(m_scene, root)) copies.push_back(*m_scene.find(id));
    if (copies.empty()) return;
    const std::vector<u32> newRoots = addCopies(std::move(copies));
    if (newRoots.empty()) return;
    m_selection = newRoots;
    m_selected = newRoots.back();
}

void App::deleteSelected() {
    const std::vector<u32> roots = selectedRoots();
    if (roots.empty()) return;
    for (u32 root : roots) m_edit.removeSubtree(root);
    m_selected = 0;
    m_selection.clear();
}

bool App::isSelected(u32 id) const { return std::find(m_selection.begin(), m_selection.end(), id) != m_selection.end(); }

void App::clickSelect(u32 id, bool toggle) {
    if (!toggle) {
        m_selected = id;
        m_selection.clear();
        if (id) m_selection.push_back(id);
        return;
    }
    if (!id) return;
    if (isSelected(id)) {
        std::erase(m_selection, id);
        m_selected = m_selection.empty() ? 0 : m_selection.back();
    } else {
        m_selection.push_back(id);
        m_selected = id;
    }
}

// Code that sets m_selected alone selects just that object
void App::syncSelection() {
    std::erase_if(m_selection, [&](u32 id) { return !m_scene.find(id); });
    if (!m_scene.find(m_selected)) m_selected = m_selection.empty() ? 0 : m_selection.back();
    if (!m_selected) m_selection.clear();
    else if (!isSelected(m_selected)) m_selection = {m_selected};
}

std::vector<u32> App::selectedRoots() const {
    std::vector<u32> roots;
    for (u32 id : m_selection) {
        bool under = false;
        for (u32 other : m_selection) under |= other != id && isDescendant(m_scene, id, other);
        if (!under && m_scene.find(id)) roots.push_back(id);
    }
    return roots;
}

bool App::worldBox(const Entity& e, Vec3& lo, Vec3& hi) {
    const Transform w = worldTransform(m_scene, e);
    Vec3 blo, bhi;
    if (!entityBounds(e, blo, bhi)) {
        lo = hi = w.position;
        return false;
    }
    const Quat r = e.is(kKindTerrain) ? Quat{} : w.rotation;
    lo = {1e30f, 1e30f, 1e30f};
    hi = {-1e30f, -1e30f, -1e30f};
    for (int i = 0; i < 8; ++i) {
        const Vec3 l{(i & 1) ? bhi.x : blo.x, (i & 2) ? bhi.y : blo.y, (i & 4) ? bhi.z : blo.z};
        const Vec3 p = w.position + rotate(r, {l.x * w.scale.x, l.y * w.scale.y, l.z * w.scale.z});
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return true;
}

void App::setWorld(u32 id, const Transform& world) {
    Entity local = *m_scene.find(id);
    setWorldTransform(m_scene, local, world);
    m_edit.setTransform(id, {local.position, local.rotation, local.scale});
}

void App::moveWorld(u32 id, Vec3 delta) {
    Transform w = worldTransform(m_scene, *m_scene.find(id));
    w.position += delta;
    setWorld(id, w);
}

void App::alignSelection(int axis, int mode) {
    const std::vector<u32> roots = selectedRoots();
    Entity* primary = m_scene.find(m_selected);
    if (roots.size() < 2 || !primary) return;
    Vec3 plo, phi;
    worldBox(*primary, plo, phi);
    const auto value = [&](Vec3 lo, Vec3 hi) { return mode == 0 ? (&lo.x)[axis] : mode == 2 ? (&hi.x)[axis] : ((&lo.x)[axis] + (&hi.x)[axis]) * 0.5f; };
    const f32 target = value(plo, phi);
    for (u32 id : roots) {
        Entity* e = m_scene.find(id);
        if (!e || id == m_selected) continue;
        Vec3 lo, hi;
        worldBox(*e, lo, hi);
        Vec3 delta{};
        (&delta.x)[axis] = target - value(lo, hi);
        moveWorld(id, delta);
    }
}

void App::distributeSelection(int axis) {
    std::vector<std::pair<f32, u32>> order;
    for (u32 id : selectedRoots()) {
        Vec3 lo, hi;
        worldBox(*m_scene.find(id), lo, hi);
        order.push_back({((&lo.x)[axis] + (&hi.x)[axis]) * 0.5f, id});
    }
    if (order.size() < 3) return;
    std::sort(order.begin(), order.end());
    const f32 first = order.front().first, step = (order.back().first - first) / static_cast<f32>(order.size() - 1);
    for (size_t i = 1; i + 1 < order.size(); ++i) {
        Vec3 delta{};
        (&delta.x)[axis] = first + step * static_cast<f32>(i) - order[i].first;
        moveWorld(order[i].second, delta);
    }
}

// Each selected object down onto the highest box top below it (objects that aren't selected, hidden, markers or areas), else y = 0
void App::dropToFloor() {
    const std::vector<u32> roots = selectedRoots();
    for (u32 id : roots) {
        Entity* e = m_scene.find(id);
        if (!e) continue;
        Vec3 lo, hi;
        worldBox(*e, lo, hi);
        f32 floor = 0.0f;
        bool found = false;
        for (const Entity& o : m_scene.entities) {
            if (isSelected(o.id) || isHidden(o) || isMarker(o) || isArea(o) || o.is(kKindScatter) || isDescendant(m_scene, o.id, id)) continue;
            Vec3 olo, ohi;
            if (!worldBox(o, olo, ohi)) continue;
            if (ohi.x < lo.x || olo.x > hi.x || ohi.z < lo.z || olo.z > hi.z || ohi.y > lo.y + 0.01f) continue;
            if (!found || ohi.y > floor) floor = ohi.y, found = true;
        }
        if (!found && lo.y < 0.0f) continue; // already below the floor: leave it
        moveWorld(id, {0.0f, floor - lo.y, 0.0f});
    }
}

// ---------------------------------------------------------------- View state, preferences, autosave

std::string App::viewStatePath() const {
    if (m_project.empty() || m_path.empty()) return {};
    return utf8Of(pathOf(m_project) / "build" / "editor" / (utf8Of(pathOf(m_path).stem()) + ".view"));
}

// MkEditor's format: "hidden 3 5" / "locked 7" + "camera <1~9> x y z yaw pitch"
void App::loadViewState() {
    m_hidden.clear();
    m_locked.clear();
    m_colorTags.clear();
    m_favorites.clear();
    for (Bookmark& b : m_bookmarks) b = {};
    loadLayerState();
    const std::string path = viewStatePath();
    if (path.empty()) return;
    std::ifstream in(pathOf(path));
    std::string line;
    while (std::getline(in, line)) {
        int slot = 0;
        Bookmark b;
        if (std::sscanf(line.c_str(), "camera %d %f %f %f %f %f", &slot, &b.position.x, &b.position.y, &b.position.z, &b.yaw, &b.pitch) == 6 &&
            slot >= 1 && slot <= 9) {
            b.set = true;
            m_bookmarks[slot - 1] = b;
            continue;
        }
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "tag") { // "tag <color> <ids>"
            int color = 0;
            words >> color;
            for (u32 id; color >= 1 && color <= kColorTags && words >> id;)
                if (id) m_colorTags[id] = color;
            continue;
        }
        std::set<u32>* set = key == "hidden" ? &m_hidden : key == "locked" ? &m_locked : key == "favorite" ? &m_favorites : nullptr;
        if (!set) continue;
        std::istringstream ids(line.substr(key.size()));
        for (u32 id; ids >> id;)
            if (id) set->insert(id);
    }
}

void App::saveViewState() const {
    const std::string path = viewStatePath();
    if (path.empty()) return;
    std::string text;
    for (auto [name, set] : {std::pair{"hidden", &m_hidden}, std::pair{"locked", &m_locked}}) {
        text += name;
        for (u32 id : *set) text += " " + std::to_string(id);
        text += "\n";
    }
    if (!m_favorites.empty()) {
        text += "favorite";
        for (u32 id : m_favorites) text += " " + std::to_string(id);
        text += "\n";
    }
    for (int color = 1; color <= kColorTags; ++color) {
        std::string ids;
        for (const auto& [id, c] : m_colorTags)
            if (c == color) ids += " " + std::to_string(id);
        if (!ids.empty()) text += "tag " + std::to_string(color) + ids + "\n";
    }
    for (int i = 0; i < 9; ++i) {
        const Bookmark& b = m_bookmarks[i];
        if (!b.set) continue;
        char line[160];
        std::snprintf(line, sizeof(line), "camera %d %.3f %.3f %.3f %.4f %.4f\n", i + 1, b.position.x, b.position.y, b.position.z, b.yaw, b.pitch);
        text += line;
    }
    std::error_code ec;
    std::filesystem::create_directories(pathOf(path).parent_path(), ec);
    std::ofstream(pathOf(path), std::ios::binary) << text;
}

void App::setHidden(const std::vector<u32>& ids, bool hidden) {
    for (u32 id : ids) {
        if (hidden) m_hidden.insert(id);
        else m_hidden.erase(id);
    }
    saveViewState();
}

void App::setLocked(const std::vector<u32>& ids, bool locked) {
    for (u32 id : ids) {
        if (locked) m_locked.insert(id);
        else m_locked.erase(id);
    }
    saveViewState();
}

namespace {
std::string prefsFile() {
    char* dir = SDL_GetPrefPath("MealKit", "MkRender");
    if (!dir) return {};
    std::string path = std::string(dir) + "settings.txt";
    SDL_free(dir);
    return path;
}
} // namespace

void App::loadPrefs() {
    if (!m_keepPrefs) return;
    const std::string path = prefsFile();
    if (path.empty()) return;
    std::ifstream in(pathOf(path));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        const std::string key = line.substr(0, sp), value = line.substr(sp + 1);
        f32 v = 0.0f;
        const bool number = parseFloat(value, v);
        if (key == "recent") m_recent.push_back(value);
        else if (key == "grid") m_showGrid = value == "true";
        else if (key == "alwaysSnap") m_alwaysSnap = value == "true";
        else if (key == "markers") m_showMarkers = value != "false";
        else if (key == "cameraPreview") m_showCameraPreview = value != "false";
        else if (key == "closedFolder") m_closedFolders.insert(value);
        else if (key == "closedSection") m_closedSections.insert(value);
        else if (key == "hiddenIcon") m_hiddenIcons.insert(value);
        else if (key == "compressTextures") m_assets.setCompressTextures(value != "false");
        else if (key == "gameLook") m_gameLook = value != "false";
        else if (key == "lensEffects") m_lensEffects = value == "true";
        else if (key == "playEffects") m_playEffects = value != "false";
        else if (key == "fog") m_showFog = value != "false";
        else if (key == "alignNormal") m_alignNormal = value != "false";
        else if (key == "linkSavedPrefab") m_linkSaved = value != "false";
        else if (key == "thumbnails") m_showThumbs = value != "false";
        else if (number && key == "gridStep") m_gridStep = std::max(v, 0.01f);
        else if (number && key == "snapMove") m_snapMove = std::max(v, 0.001f);
        else if (number && key == "snapRotate") m_snapRotate = std::max(v, 0.1f);
        else if (number && key == "snapScale") m_snapScale = std::max(v, 0.001f);
        else if (number && key == "autosaveMinutes") m_autosaveMinutes = std::max(v, 0.0f);
    }
}

void App::savePrefs() const {
    if (!m_keepPrefs) return;
    const std::string path = prefsFile();
    if (path.empty()) return;
    std::ofstream out(pathOf(path), std::ios::binary);
    out << "# MkRender preferences\n";
    out << "grid " << (m_showGrid ? "true" : "false") << "\ngridStep " << floatText(m_gridStep) << "\nalwaysSnap " << (m_alwaysSnap ? "true" : "false")
        << "\nmarkers " << (m_showMarkers ? "true" : "false") << "\ncameraPreview " << (m_showCameraPreview ? "true" : "false") << "\nsnapMove " << floatText(m_snapMove) << "\nsnapRotate " << floatText(m_snapRotate)
        << "\nsnapScale " << floatText(m_snapScale) << "\nautosaveMinutes " << floatText(m_autosaveMinutes)
        << "\ncompressTextures " << (m_assets.compressTextures() ? "true" : "false") << "\nthumbnails " << (m_showThumbs ? "true" : "false")
        << "\ngameLook " << (m_gameLook ? "true" : "false") << "\nlensEffects " << (m_lensEffects ? "true" : "false") << "\nplayEffects " << (m_playEffects ? "true" : "false")
        << "\nfog " << (m_showFog ? "true" : "false") << "\nalignNormal " << (m_alignNormal ? "true" : "false") << "\nlinkSavedPrefab " << (m_linkSaved ? "true" : "false") << "\n";
    for (const std::string& folder : m_closedFolders) out << "closedFolder " << folder << "\n";
    for (const std::string& section : m_closedSections) out << "closedSection " << section << "\n";
    for (const std::string& kind : m_hiddenIcons) out << "hiddenIcon " << kind << "\n";
    for (const std::string& r : m_recent) out << "recent " << r << "\n";
}

void App::addRecent(const std::string& path) {
    std::error_code ec;
    const std::string full = utf8Of(std::filesystem::absolute(pathOf(path), ec).lexically_normal());
    std::erase_if(m_recent, [&](const std::string& r) { return lower(r) == lower(full); });
    m_recent.insert(m_recent.begin(), full);
    if (m_recent.size() > 12) m_recent.resize(12);
    savePrefs();
}

// The unsaved scene every few minutes, next to the editor's files (never over the scene itself)
std::string App::autosavePath() const {
    const std::string name = (m_path.empty() ? std::string("untitled") : utf8Of(pathOf(m_path).stem())) + ".scene";
    if (!m_project.empty()) return utf8Of(pathOf(m_project) / "build" / "editor" / "autosave" / name);
    const std::string prefs = prefsFile();
    return prefs.empty() ? std::string() : utf8Of(pathOf(prefs).parent_path() / "autosave" / name);
}

void App::autosave() {
    if (m_autosaveMinutes <= 0.0f || m_time < m_autosaveAt) return;
    m_autosaveAt = m_time + m_autosaveMinutes * 60.0;
    if (!dirty()) return;
    const std::string path = autosavePath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(pathOf(path).parent_path(), ec);
    std::string error;
    // Painted heightmaps, splat maps and scatter count as unsaved too (dirty), so they go beside it
    const std::string painted = path + ".painted";
    bool ok = saveScene(path, m_scene, error);
    if (ok && (painted != m_autosavedPainted || m_assets.paintedVersion() != m_autosavedPaintedVersion)) {
        ok = writePaintedFiles(painted, m_assets.paintedFiles(), error);
        if (ok) m_autosavedPainted = painted, m_autosavedPaintedVersion = m_assets.paintedVersion();
    }
    if (ok) m_notices.add(trf("Autosaved to %s", path.c_str()));
    else say(trn("Autosave failed: %s"), error.c_str());
}

void App::recoverAutosave() {
    const std::string backup = autosavePath();
    Scene scene;
    std::string error;
    if (!loadScene(backup, scene, error, nullptr)) {
        say(trn("Cannot read %s: %s"), backup.c_str(), error.c_str());
        return;
    }
    m_edit.replace(scene);
    std::vector<PaintedFile> painted;
    const bool read = readPaintedFiles(backup + ".painted", painted, error);
    if (m_assets.restorePainted(painted, error) && read) say(trn("Recovered %s (not saved yet)"), backup.c_str());
    else say(trn("Cannot recover painted files: %s"), error.c_str());
}

namespace {
constexpr const char* kNewSceneFile = "untitled.scene"; // a scene without a file yet, under the name the window's title gives it
}

// The documents with unsaved changes as their files would be written, by their path in the project
std::vector<mkkit::RecoveryFile> App::unsavedWork() {
    std::error_code ec;
    const std::filesystem::path project = std::filesystem::absolute(pathOf(m_project), ec).lexically_normal();
    const auto inProject = [&](const std::string& path) {
        const std::filesystem::path full = std::filesystem::absolute(pathOf(path), ec).lexically_normal();
        const std::filesystem::path relative = full.lexically_relative(project);
        return utf8Of((relative.empty() ? full : relative).generic_u8string()); // empty: on another drive
    };
    std::vector<mkkit::RecoveryFile> files;
    std::string text = writeScene(m_scene);
    if (text != m_savedText) files.push_back({m_path.empty() ? std::string(kNewSceneFile) : inProject(m_path), std::move(text)});
    // Painting that hasn't changed isn't encoded again, and encoding takes at most a hundredth of the time (a 2049 x 2049 map: once a minute)
    const bool settled = m_keptPaintedSettled != m_assets.paintedSettled();
    if (m_keptPaintedVersion != m_assets.paintedVersion() && (settled || m_time >= m_keptPaintedNext)) {
        const Uint64 start = SDL_GetTicksNS();
        m_keptPaintedVersion = m_assets.paintedVersion();
        m_keptPaintedSettled = m_assets.paintedSettled();
        m_keptPainted.clear();
        for (PaintedFile& f : m_assets.paintedFiles()) m_keptPainted.push_back({inProject(m_assets.resolve(f.path)), std::move(f.bytes)});
        m_keptPaintedNext = m_time + static_cast<f64>(SDL_GetTicksNS() - start) * 1e-9 * 100.0;
    }
    files.insert(files.end(), m_keptPainted.begin(), m_keptPainted.end());
    return files;
}

bool App::keepNow() {
    m_keptPaintedNext = 0.0; // painting is encoded now, however long ago the last time was
    return m_recovery.saveNow([this] { return unsavedWork(); });
}

void App::keepUnsaved() {
    // A session has the scene of its host: what a crash left waits for the next start
    if (m_coedit.active() && !m_recovery.found().empty()) m_recovery.later();
    if (!m_brushStroke && !m_recovery.update(m_time, [this] { return unsavedWork(); })) m_notices.warn(mkkit::recoveryWriteProblem()); // not under the brush
    if (mkkit::recoveryDialog(m_recovery, iconFont) == mkkit::RecoveryAnswer::Recover) recoverUnsaved(m_recovery.take());
}

std::string App::sceneUsing(const std::vector<PaintedFile>& painted) {
    const auto uses = [&](const Scene& scene) {
        for (const Entity& e : scene.entities)
            for (const auto& [key, value] : e.fields)
                for (const PaintedFile& f : painted)
                    if (value == f.path) return true;
        return false;
    };
    if (uses(m_scene)) return m_path;
    for (const std::string& file : m_assets.files(".scene")) {
        Scene scene;
        std::string error;
        const std::string path = m_assets.resolve(file);
        if (loadScene(path, scene, error, nullptr) && uses(scene)) return path;
    }
    return {};
}

// Opens the scene the work belongs to and puts the work into it as unsaved changes: the scene as one undo step
void App::recoverUnsaved(const std::vector<mkkit::RecoveryFile>& files) {
    const mkkit::RecoveryFile* scene = nullptr;
    std::vector<PaintedFile> painted;
    for (const mkkit::RecoveryFile& f : files) {
        if (lower(utf8Of(pathOf(f.path).extension())) == ".scene") scene = &f;
        else painted.push_back({paintedKind(f.text), f.path.rfind("assets/", 0) == 0 ? f.path.substr(7) : m_assets.relative(mkcontract::joinPath(m_project, f.path)), f.text});
    }
    std::string error;
    bool ok = true;
    if (scene) {
        const std::string path = utf8Of(pathOf(mkcontract::joinPath(m_project, scene->path)).lexically_normal());
        Scene recovered;
        std::error_code ec;
        if (!readScene(scene->text, recovered, error, nullptr)) {
            say(trn("Cannot read %s: %s"), scene->path.c_str(), error.c_str());
            ok = false;
        } else {
            const bool isNew = scene->path == kNewSceneFile;
            if (isNew || !std::filesystem::is_regular_file(pathOf(path), ec) || !loadScenePath(path)) { // or its file is gone
                newScene();
                if (!isNew) m_path = path;
                m_blankScene = true;
            }
            m_edit.replace(recovered);
        }
    } else if (const std::string path = sceneUsing(painted); !path.empty() && path != m_path) {
        loadScenePath(path);
    }
    error.clear();
    if (!m_assets.restorePainted(painted, error)) {
        say(trn("Cannot recover painted files: %s"), error.c_str());
        ok = false;
    }
    if (ok) say(trn("Recovered %s (not saved yet)"), scene ? scene->path.c_str() : files.empty() ? "" : files.front().path.c_str());
}

void App::reparent(u32 id, u32 parent) {
    Entity* e = m_scene.find(id);
    if (!e || (parent && isDescendant(m_scene, parent, id))) return;
    const Transform world = worldTransform(m_scene, *e);
    m_edit.setParent(id, parent);
    if (parent) m_edit.setFolder(id, {});
    setWorld(id, world);
}

void App::select(u32 id) {
    if (m_scene.find(id)) {
        m_selected = id;
        frameSelected();
    }
}

void App::frameSelected() {
    const Entity* e = m_scene.find(m_selected);
    if (!e || (e->is(kKindGroup) && frameGroup(e->id))) return;
    const Transform t = worldTransform(m_scene, *e);
    Vec3 lo, hi;
    const bool shape = entityBounds(*e, lo, hi);
    const Vec3 center = shape ? (lo + hi) * 0.5f : Vec3{};
    m_pivot = t.position + rotate(t.rotation, {center.x * t.scale.x, center.y * t.scale.y, center.z * t.scale.z});
    const Vec3 size = shape ? hi - lo : Vec3{1, 1, 1};
    const f32 radius = length(Vec3{size.x * t.scale.x, size.y * t.scale.y, size.z * t.scale.z}) * 0.5f;
    m_distance = std::clamp(radius / std::sin(m_fov * kDeg * 0.5f) * 1.2f, 1.0f, 1000.0f);
    m_sideCenter = m_pivot;
    m_sideHalf = std::max(radius * 1.5f, 0.5f);
}

// ---------------------------------------------------------------- View math

void App::setShot(Vec3 eye, f32 yawDegrees, f32 pitchDegrees) {
    m_shot = true;
    m_playAnims = false;
    m_effectsStill = false;
    m_selection.clear();
    m_selected = 0;
    m_yaw = yawDegrees * kDeg;
    m_pitch = -pitchDegrees * kDeg; // the editor's pitch looks up when positive
    m_fov = 60.0f;                  // the editor's kFovY
    m_distance = 10.0f;
    m_pivot = eye + cameraForward() * m_distance;
}

Vec3 App::cameraForward() const {
    if (m_cutLook) return rotate(m_cutKey.rotation, {0, 0, 1});
    return {std::cos(m_pitch) * std::sin(m_yaw), -std::sin(m_pitch), std::cos(m_pitch) * std::cos(m_yaw)};
}
Vec3 App::cameraEye() const { return m_cutLook ? m_cutKey.position : m_pivot - cameraForward() * m_distance; }
Mat4 App::viewMatrix() const {
    if (m_cutLook) return lookAtLH(m_cutKey.position, m_cutKey.position + cameraForward(), rotate(m_cutKey.rotation, {0, 1, 0})); // with its roll
    return lookAtLH(cameraEye(), m_pivot, {0, 1, 0});
}
Mat4 App::projMatrix() const {
    if (m_view2d) return orthographicReversedZ(orthoHalfHeight(), std::max(1.0f, m_view.width) / std::max(1.0f, m_view.height), -4000.0f, 4000.0f);
    return perspectiveReversedZ((m_cutLook ? m_cutKey.fovDegrees : m_fov) * kDeg, std::max(1.0f, m_view.width) / std::max(1.0f, m_view.height), 0.05f, 4000.0f);
}

bool App::project(Vec3 p, f32& x, f32& y) const {
    const Mat4 m = viewMatrix() * projMatrix();
    const f32 cx = p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0];
    const f32 cy = p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1];
    const f32 cw = p.x * m.m[0][3] + p.y * m.m[1][3] + p.z * m.m[2][3] + m.m[3][3];
    if (cw <= 1e-4f) return false;
    x = m_uiX + (cx / cw * 0.5f + 0.5f) * m_uiW;
    y = m_uiY + (0.5f - cy / cw * 0.5f) * m_uiH;
    return true;
}

bool App::isMarker(const Entity& e) const {
    const KindInfo* k = findKind(e.kind);
    return k && k->marker;
}

bool App::iconShown(const Entity& e) const { return m_showMarkers && !m_hiddenIcons.count(e.kind); }

bool App::isArea(const Entity& e) const {
    const KindInfo* k = findKind(e.kind);
    if (!k || (k->game && !m_kindsLoaded)) return e.model.empty(); // a game kind without a model: often a trigger volume, so lines
    if (k->game && !k->marker && !k->area) return e.model.empty();
    return k->area;
}

bool App::entityBounds(const Entity& e, Vec3& lo, Vec3& hi) {
    if (e.is(kKindPath)) { // the box around its points, so framing the selection shows the whole path
        const std::vector<Vec3> points = parsePathPoints(e.field("points"));
        if (points.empty()) return false;
        lo = hi = points[0];
        for (const Vec3& p : points) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        return true;
    }
    if (isMarker(e) || e.is(kKindScatter)) return false;
    lo = {-0.5f, -0.5f, -0.5f};
    hi = {0.5f, 0.5f, 0.5f};
    if (e.is(kKindTilemap)) { // the grid from its bottom left corner (the object's position)
        const TileGrid g = tileGrid(e);
        lo = {0.0f, 0.0f, -0.02f};
        hi = {static_cast<f32>(g.width) * g.cellSize, static_cast<f32>(g.height) * g.cellSize, 0.02f};
        return true;
    }
    if (e.is(kKindSprite)) {
        f32 px = 0.5f, py = 0.5f;
        parseFloat(e.field("pivotX"), px);
        parseFloat(e.field("pivotY"), py);
        const Vec3 k = spriteSize(e);
        lo = {-px * k.x, -py * k.y, -0.02f};
        hi = {(1.0f - px) * k.x, (1.0f - py) * k.y, 0.02f};
        return true;
    }
    if (!e.model.empty() && !isArea(e) && !e.is(kKindTerrain) && !e.is(kKindSprite)) {
        const ModelEntry& m = m_assets.model(e.model);
        if (m.ok) {
            lo = m.boundsMin;
            hi = m.boundsMax;
        }
    }
    return true;
}

void App::mouseRay(f32 mx, f32 my, Vec3& eye, Vec3& dir) const {
    const f32 nx = (mx - m_uiX) / m_uiW * 2.0f - 1.0f, ny = 1.0f - (my - m_uiY) / m_uiH * 2.0f;
    const Vec3 forward = cameraForward();
    const Vec3 right = normalize(cross({0, 1, 0}, forward));
    const Vec3 up = cross(forward, right);
    if (m_view2d) { // parallel rays from the view plane
        const f32 h = orthoHalfHeight();
        eye = cameraEye() + right * (nx * h * m_uiW / m_uiH) + up * (ny * h) - forward * 4000.0f;
        dir = forward;
        return;
    }
    const f32 t = std::tan(m_fov * kDeg * 0.5f);
    dir = normalize(forward + right * (nx * t * m_uiW / m_uiH) + up * (ny * t));
    eye = cameraEye();
}

f32 App::rayEntity(const Entity& e, Vec3 eye, Vec3 dir, bool posed, Vec3* normal) {
    const Transform w = worldTransform(m_scene, e);
    if (e.is(kKindTerrain)) { // the heights, not the box
        const TerrainView& t = m_assets.terrain(e.id, e.field("heightmap"), w.scale, terrainLook(e));
        const f32 d = t.map ? raycastTerrain(*t.map, w.position, w.scale, eye, dir, 1e5f) : -1.0f;
        if (d >= 0.0f && normal) { // the slope around the point
            const Vec3 at = eye + dir * d;
            const f32 step = std::max(w.scale.x / static_cast<f32>(t.map->size), 0.01f);
            f32 left = at.y, right = at.y, back = at.y, front = at.y;
            terrainHeightAt(*t.map, w.position, w.scale, at.x - step, at.z, &left);
            terrainHeightAt(*t.map, w.position, w.scale, at.x + step, at.z, &right);
            terrainHeightAt(*t.map, w.position, w.scale, at.x, at.z - step, &back);
            terrainHeightAt(*t.map, w.position, w.scale, at.x, at.z + step, &front);
            *normal = normalize(Vec3{left - right, 2.0f * step, back - front});
        }
        return d;
    }
    // Ray in the object's space (scale divided out)
    const Quat inv{-w.rotation.x, -w.rotation.y, -w.rotation.z, w.rotation.w};
    const auto toLocal = [&](Vec3 v) {
        const Vec3 r = rotate(inv, v);
        return Vec3{r.x / (w.scale.x != 0 ? w.scale.x : 1), r.y / (w.scale.y != 0 ? w.scale.y : 1), r.z / (w.scale.z != 0 ? w.scale.z : 1)};
    };
    const Vec3 o = toLocal(eye - w.position), d = toLocal(dir);
    const auto toWorldNormal = [&](Vec3 n) { // a scaled object's normals lean the other way
        *normal = normalize(rotate(w.rotation, {n.x / (w.scale.x != 0 ? w.scale.x : 1), n.y / (w.scale.y != 0 ? w.scale.y : 1), n.z / (w.scale.z != 0 ? w.scale.z : 1)}));
    };
    if (!e.model.empty() && !isArea(e) && !e.is(kKindTilemap) && !e.is(kKindSprite)) { // drawn as its model: its triangles
        const ModelEntry& m = m_assets.model(e.model);
        const bool mirrored = w.scale.x * w.scale.y * w.scale.z < 0.0f;
        if (m.ok && !m.pick.empty() && (posed || !m.skinned())) // dir has length 1, so the ray's t is the distance
        {
            if (m.skinned()) return m.pick.raySkinned(o, d, posePalette(e, m), mirrored);
            Vec3 n;
            const f32 t = m.pick.ray(o, d, mirrored, normal ? &n : nullptr);
            if (normal && t >= 0.0f) toWorldNormal(n);
            return t;
        }
    }
    // Everything else: slab test against its box
    Vec3 lo, hi;
    if (!entityBounds(e, lo, hi)) return -1.0f;
    f32 t0 = 0.0f, t1 = 1e30f;
    bool hit = true;
    int side = 1; // the axis of the face the ray comes in through
    for (int a = 0; a < 3 && hit; ++a) {
        const f32 oa = (&o.x)[a], da = (&d.x)[a], la = (&lo.x)[a], ha = (&hi.x)[a];
        if (std::abs(da) < 1e-8f) {
            hit = oa >= la && oa <= ha;
            continue;
        }
        f32 ta = (la - oa) / da, tb = (ha - oa) / da;
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0) t0 = ta, side = a;
        t1 = std::min(t1, tb);
        hit = t0 <= t1;
    }
    if (!hit) return -1.0f;
    if (normal) {
        Vec3 n;
        (&n.x)[side] = (&d.x)[side] > 0.0f ? -1.0f : 1.0f;
        toWorldNormal(n);
    }
    if (isArea(e) && t0 <= 0.0f) return -1.0f; // inside a volume: pick what's in it instead
    // t0 is in world units along dir (the local ray is the same ray, only rescaled per axis)
    const Vec3 hitLocal = o + d * t0;
    const Vec3 hitWorld = w.position + rotate(w.rotation, {hitLocal.x * w.scale.x, hitLocal.y * w.scale.y, hitLocal.z * w.scale.z});
    return length(hitWorld - eye);
}

bool App::raySurface(Vec3 eye, Vec3 dir, u32 skipId, f32& distance, Vec3* normal) {
    distance = 1e30f;
    for (const Entity& e : m_scene.entities) {
        if (e.id == skipId || isHidden(e) || isMarker(e) || isArea(e) || e.is(kKindScatter) || e.is(kKindSprite)) continue;
        Vec3 n{0.0f, 1.0f, 0.0f};
        const f32 d = rayEntity(e, eye, dir, false, normal ? &n : nullptr);
        if (d >= 0.0f && d < distance) {
            distance = d;
            if (normal) *normal = n;
        }
    }
    return distance < 1e29f;
}

bool App::groundPoint(f32 mx, f32 my, Vec3& out) {
    Vec3 eye, dir;
    mouseRay(mx, my, eye, dir);
    f32 dist = 0.0f;
    const u32 hit = pick(mx, my, &dist, false); // icons are not surfaces
    const Entity* e = m_scene.find(hit);
    if (e && !isMarker(*e) && !isArea(*e) && !e->is(kKindScatter)) {
        out = eye + dir * dist;
        return true;
    }
    if (m_view2d && std::fabs(dir.z) > 1e-4f) { // 2D: the z = 0 plane
        out = eye + dir * (-eye.z / dir.z);
        return true;
    }
    if (!m_view2d && dir.y < -1e-4f) {
        out = eye + dir * (-eye.y / dir.y);
        return true;
    }
    out = m_pivot;
    return false;
}

App::SpriteSheet App::spriteSheet(const Entity& e) {
    SpriteSheet s;
    s.image = e.field("image");
    f32 columns = 1, rows = 1, cell = 0;
    parseFloat(e.field("columns"), columns);
    parseFloat(e.field("rows"), rows);
    parseFloat(e.field("cell"), cell);
    s.columns = static_cast<int>(columns);
    s.rows = static_cast<int>(rows);
    s.cell = static_cast<int>(cell);
    if (const SpriteClipRow* clip = m_assets.spriteClip(e.field("clip"))) { // unknown clip name: the object's own image, like the game
        s.image = clip->image;
        s.columns = clip->columns;
        s.rows = clip->rows;
        s.cell = clip->cellAt(m_playAnims ? m_time : 0.0);
    }
    return s;
}

Vec3 App::spriteSize(const Entity& e) {
    f32 ppu = 0.0f;
    parseFloat(e.field("pixelsPerUnit"), ppu);
    if (ppu <= 0.0f) return {1, 1, 1};
    const SpriteSheet sheet = spriteSheet(e);
    if (sheet.image.empty()) return {1, 1, 1}; // no image: nothing to read (Assets::sprite would open the assets folder)
    const SpriteEntry& s = m_assets.sprite(sheet.image, sheet.columns, sheet.rows, sheet.cell, 0.5f, 0.5f, false, false);
    if (!s.cellWidth) return {1, 1, 1};
    return {s.cellWidth / ppu, s.cellHeight / ppu, 1};
}

u32 App::pick(f32 mx, f32 my, f32* hitDistance, bool icons) {
    Vec3 eye, dir;
    mouseRay(mx, my, eye, dir);
    u32 best = 0, icon = 0; // icon: a marker under the mouse; it is drawn over everything, so it wins the click
    f32 bestT = 1e30f, iconT = 1e30f;
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e) || isLocked(e) || (m_hiddenIcons.count(e.kind) && !isSelected(e.id))) continue;
        const Transform w = worldTransform(m_scene, e);
        if (isMarker(e) || e.is(kKindScatter)) {
            if (!m_showMarkers || !icons) continue;
            f32 sx, sy;
            if (project(w.position, sx, sy) && std::hypot(sx - mx, sy - my) < 12.0f) {
                const f32 d = length(w.position - eye);
                if (d < iconT) iconT = d, icon = e.id;
            }
            continue;
        }
        const f32 dist = rayEntity(e, eye, dir, true);
        if (dist < 0.0f) continue;
        if (dist < bestT) bestT = dist, best = e.id;
    }
    if (icon) best = icon, bestT = iconT;
    if (hitDistance) *hitDistance = bestT;
    return best;
}

// ---------------------------------------------------------------- Frame

FrameParams App::frameParams(bool areas) const {
    FrameParams p;
    const Environment& env = m_scene.environment;
    p.viewport = m_view;
    p.viewProj = viewMatrix() * projMatrix();
    p.cameraPos = cameraEye();
    p.cameraForward = cameraForward();
    p.sunDirection = env.sunDirection;
    p.sunColor = env.sunColor;
    p.skyColor = env.skyColor;
    p.groundColor = env.groundColor;
    p.fogColor = env.fogColor;
    p.fogDensity = env.fogDensity;
    parseFloat(env.postValue("heightFogDensity"), p.heightFogDensity);
    parseFloat(env.postValue("heightFogBase"), p.heightFogBase);
    parseFloat(env.postValue("heightFogFalloff"), p.heightFogFalloff);
    parseFloat(env.postValue("heightFogMaxOpacity"), p.heightFogMaxOpacity);
    p.time = m_shot ? 0.0f : static_cast<f32>(m_time);
    p.debugView = m_debugView; // the scene view only: probe bakes and the grading capture set None again
    PostParams& post = p.post;
    // "neutral" counts with toneMapping off, so an engine that doesn't know it still shows the painted colors
    post.neutral = env.postValue("toneMapping") == "false" && env.postValue("neutral") == "true";
    post.toneMapping = env.postValue("toneMapping") != "false" || post.neutral;
    post.punchy = env.postValue("punchy") != "false";
    parseFloat(env.postValue("exposure"), post.exposure);
    parseFloat(env.postValue("bloomIntensity"), post.bloomIntensity);
    parseFloat(env.postValue("bloomThreshold"), post.bloomThreshold);
    parseVec3(env.postValue("bloomTint"), post.bloomTint);
    parseFloat(env.postValue("vignette"), post.vignette);
    parseFloat(env.postValue("vignetteSmoothness"), post.vignetteSmoothness);
    parseFloat(env.postValue("grain"), post.grain);
    parseFloat(env.postValue("chromaticAberration"), post.chromaticAberration);
    p.lights = m_lights.data();
    p.lightCount = static_cast<u32>(m_lights.size());
    p.waterAreas = m_waters.data();
    p.waterAreaCount = static_cast<u32>(m_waters.size());
    p.environment = m_environmentId;
    p.environmentIntensity = env.hdriIntensity;
    p.environmentRotation = env.hdriRotation * kDeg;
    p.probes = m_probeList.data();
    p.probeCount = static_cast<u32>(std::min<size_t>(m_probeList.size(), kMaxReflectionProbes));
    post.lut = m_lutId;
    applyProjectViewStyle(m_gameLook ? m_look : ProjectLook{}, p);
    if (areas && !m_postAreas.empty()) {
        std::vector<PostArea> sorted = m_postAreas;
        applyPostAreas(p, sorted);
    }
    m_waterSurfaces.apply(0, m_waterSheets, p); // after the areas: under water its fog wins
    if (!m_gameLook) p.planarReflection = false;
    if (areas && m_gameLook) applyGiVolumes(p, m_giVolumes);
    if (!m_showFog || !m_gameLook) p.fogDensity = p.heightFogDensity = 0.0f; // after the post areas, which can set both
    return p;
}

void App::reportProblem(const std::string& what) {
    if (std::find(m_modelProblems.begin(), m_modelProblems.end(), what) != m_modelProblems.end()) return;
    m_modelProblems.push_back(what);
    log(what);
}

std::string App::sceneStem() const { return m_path.empty() ? std::string("untitled") : utf8Of(pathOf(m_path).stem()); }

// ---------------------------------------------------------------- Brushes

bool App::brushActive() const {
    const Entity* e = m_scene.find(m_selected);
    return m_brushOn && e && m_selection.size() <= 1 && (e->is(kKindTerrain) || e->is(kKindScatter));
}

TerrainLook App::terrainLook(const Entity& e) const {
    TerrainLook look;
    look.layers = e.field("layers");
    look.splatmap = e.field("splatmap");
    look.splatmap2 = e.field("splatmap2");
    const char* tiling[8] = {"tiling0", "tiling1", "tiling2", "tiling3", "tiling4", "tiling5", "tiling6", "tiling7"};
    for (int i = 0; i < 8; ++i)
        if (!e.field(tiling[i]).empty()) parseFloat(e.field(tiling[i]), look.tiling[i]);
    const char* rules[4] = {"rockSlope", "wetHeight", "wetBand", "bump"};
    for (int i = 0; i < 4; ++i)
        if (!e.field(rules[i]).empty()) parseFloat(e.field(rules[i]), look.rules[i]);
    return look;
}

void App::swapBrushEdit(BrushEdit& edit) {
    if (edit.splat) {
        if (Splatmap* map = m_assets.splatmap(edit.path)) {
            std::swap(*map, edit.splatMap);
            m_assets.createSplatmap(edit.path, *map); // same data, rebuilds every chunk
        }
        if (Splatmap* map = m_assets.splatmap(edit.path2)) {
            std::swap(*map, edit.splatMap2);
            m_assets.createSplatmap(edit.path2, *map);
        }
    } else if (edit.terrain) {
        if (Heightmap* map = m_assets.heightmap(edit.path)) {
            std::swap(*map, edit.map);
            m_assets.createHeightmap(edit.path, *map); // same data, rebuilds every chunk
        }
    } else {
        std::swap(m_assets.scatterEdit(edit.path).items, edit.items);
    }
}

void App::drawBrushOutline(const Heightmap* map, Vec3 center, Vec3 size, u32 color) { // over holes too
    ImVec2 points[48];
    int count = 0;
    for (int i = 0; i < 48; ++i) {
        const f32 a = static_cast<f32>(i) * (6.2831853f / 48.0f);
        Vec3 p = m_brushPoint + Vec3{std::cos(a) * m_brushRadius, 0.0f, std::sin(a) * m_brushRadius};
        f32 y = p.y;
        if (map && terrainHeightAt(*map, center, size, p.x, p.z, &y, true)) p.y = y;
        f32 x, sy;
        if (project(p, x, sy)) points[count++] = {x, sy};
    }
    if (count > 2) ImGui::GetForegroundDrawList()->AddPolyline(points, count, color, ImDrawFlags_Closed, 2.0f);
}

bool App::brushInput(bool free) {
    m_brushHit = false;
    if (!brushActive()) {
        m_brushStroke = false;
        return false;
    }
    if (!m_brushStroke && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        m_brushOn = false;
        return false;
    }
    Entity& e = *m_scene.find(m_selected);
    ImGuiIO& io = ImGui::GetIO();
    Vec3 eye, dir;
    mouseRay(io.MousePos.x, io.MousePos.y, eye, dir);
    const Transform w = worldTransform(m_scene, e);
    const bool terrain = e.is(kKindTerrain);
    const std::string path = terrain ? e.field("heightmap") : e.field("file");
    if (path.empty()) return false;
    Heightmap* map = terrain ? m_assets.heightmap(path) : nullptr;
    if (terrain && !map) return false;
    const bool painting = terrain && m_brush == kBrushPaintLayer;
    std::string splatPath = painting ? e.field("splatmap") : std::string();
    if (painting && splatPath.empty()) return false; // the inspector makes the file first
    // With a second splat map (layers 5..8) a stroke changes both: the eight weights sum to 255
    const std::string splatPath2 = painting ? e.field("splatmap2") : std::string();
    if (painting && m_paintLayer > 3 && splatPath2.empty()) return false;
    if (!splatPath2.empty()) {
        const Splatmap* a = m_assets.splatmap(splatPath);
        const Splatmap* b = m_assets.splatmap(splatPath2);
        if (!a || !b || a->size != b->size) return false; // the inspector says so
    }
    if (free) {
        f32 t = -1.0f;
        // The hole brush points at holes too, to fill them
        if (terrain) t = raycastTerrain(*map, w.position, w.scale, eye, dir, 1e5f, m_brush == kBrushHole);
        else if (!raySurface(eye, dir, e.id, t)) t = -1.0f;
        if (t >= 0.0f) {
            m_brushHit = true;
            m_brushPoint = eye + dir * t;
        }
    }
    if (m_scriptBrush.on) {
        m_brushHit = true;
        m_brushPoint = m_scriptBrush.point;
    }
    const bool mouseDown = m_scriptBrush.on || ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool mouseClicked = m_scriptBrush.on ? m_scriptBrush.fresh : ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    m_scriptBrush.fresh = false;
    if (m_brushStroke && !mouseDown) { // stroke done: one undo step
        m_brushStroke = false;
        if (m_edit.session()) {
            m_edit.commit(); // the stroke was sent as ops: one undo step
        } else {
            m_brushEdits.push_back(std::move(m_strokeBefore));
            m_edit.pushBrush(static_cast<int>(m_brushEdits.size() - 1), m_brushEdits.back().path);
        }
    }
    if (!m_brushStroke && mouseClicked && m_brushHit && !io.KeyAlt) {
        // A session's ops carry heights only (MealKit-Contract "Co-edit ops")
        if (terrain && m_brush == kBrushHole && coeditBlocks("The hole brush")) return true;
        m_brushStroke = true;
        m_brushAcc = 0.0f;
        m_strokeBefore = {};
        m_strokeBefore.terrain = terrain;
        m_strokeBefore.path = path;
        if (m_edit.session()) {
            if (terrain && !painting) {
                const f32 bottom = w.position.y - w.scale.y * 0.5f;
                m_flattenTo = static_cast<u16>(std::lround(std::clamp((m_brushPoint.y - bottom) / std::max(w.scale.y, 0.001f), 0.0f, 1.0f) * 65535.0f));
            }
        } else if (painting) {
            m_strokeBefore.splat = true;
            m_strokeBefore.path = splatPath;
            if (const Splatmap* s = m_assets.splatmap(splatPath)) m_strokeBefore.splatMap = *s;
            m_strokeBefore.path2 = splatPath2;
            if (const Splatmap* s = m_assets.splatmap(splatPath2)) m_strokeBefore.splatMap2 = *s;
        } else if (terrain) {
            m_strokeBefore.map = *map;
            const f32 bottom = w.position.y - w.scale.y * 0.5f;
            m_flattenTo = static_cast<u16>(std::lround(std::clamp((m_brushPoint.y - bottom) / std::max(w.scale.y, 0.001f), 0.0f, 1.0f) * 65535.0f));
        } else {
            m_strokeBefore.items = m_assets.scatter(path).items;
        }
        if (terrain && m_brush == kBrushStamp) placeStamp(*map, path, w, io.KeyShift);
    }
    f32 dt = std::min(io.DeltaTime, 0.1f);
    if (m_brushStroke && m_brushHit && m_edit.session()) {
        // In a session a stroke is sent as ops, 20 times a second: each update is computed on a copy, then applied (and sent) as an Asset op
        m_brushAcc += dt;
        if (m_brushAcc >= 0.05f) {
            dt = m_brushAcc;
            m_brushAcc = 0.0f;
            const auto assetOf = [&](const std::string& file, char how, std::string value) {
                sendBrushBase(file, painting ? 's' : terrain ? 'h' : 't');
                m_edit.applyOpen(Op{OpType::Asset, 0, file, std::move(value), 0, std::string(1, how)});
            };
            const auto asset = [&](char how, std::string value) { assetOf(painting ? splatPath : path, how, std::move(value)); };
            if (painting) {
                if (Splatmap* s = m_assets.splatmap(splatPath)) {
                    Splatmap* s2 = m_assets.splatmap(splatPath2);
                    const Splatmap pre = *s, pre2 = s2 ? *s2 : Splatmap{};
                    const SampleRect rect = paintSplat(*s, w.position, w.scale, static_cast<u32>(m_paintLayer), m_brushPoint, m_brushRadius,
                                                       3.0f * m_brushStrength * dt, io.KeyShift, s2);
                    const std::string value = rect.empty ? std::string() : assetops::splatValue(*s, rect);
                    const std::string value2 = rect.empty || !s2 ? std::string() : assetops::splatValue(*s2, rect);
                    *s = pre;
                    if (s2) *s2 = pre2;
                    if (!rect.empty) asset('s', value);
                    if (!value2.empty()) assetOf(splatPath2, 's', value2);
                }
            } else if (terrain) {
                const Heightmap pre = *map;
                const SampleRect rect = terrainBrushStep(*map, w, dt);
                const std::string value = rect.empty ? std::string() : assetops::heightValue(*map, rect);
                *map = pre;
                if (!rect.empty) asset('h', value);
            } else if (m_scatterErase != io.KeyShift) {
                char buf[96];
                std::snprintf(buf, sizeof buf, "%.9g %.9g %.9g", static_cast<double>(m_brushPoint.x), static_cast<double>(m_brushPoint.z), static_cast<double>(m_brushRadius));
                asset('e', buf);
            } else {
                ScatterPaint p;
                p.center = m_brushPoint;
                p.radius = m_brushRadius;
                parseFloat(e.field("density"), p.density);
                parseFloat(e.field("minScale"), p.minScale);
                parseFloat(e.field("maxScale"), p.maxScale);
                p.randomYaw = e.field("randomYaw") != "false";
                const f32 area = 3.14159265f * m_brushRadius * m_brushRadius * std::max(p.density, 0.0f);
                const u32 maxAdd = static_cast<u32>(std::ceil(area * m_brushStrength * dt * 2.0f));
                const auto random01 = [this] {
                    m_scatterSeed = m_scatterSeed * 6364136223846793005ull + 1442695040888963407ull;
                    return static_cast<f32>(m_scatterSeed >> 40) / 16777216.0f;
                };
                const f32 top = m_brushPoint.y + m_brushRadius + 50.0f;
                const auto floorAt = [&](f32 x, f32 z, f32* y) {
                    f32 d = 0.0f;
                    Vec3 normal{0.0f, 1.0f, 0.0f};
                    if (!raySurface({x, top, z}, {0.0f, -1.0f, 0.0f}, e.id, d, &normal)) return false;
                    *y = top - d;
                    return scatterAllowed(m_scatterLimits, *y, normal);
                };
                std::vector<ScatterInstance> items = m_assets.scatter(path).items;
                const size_t had = items.size();
                if (paintScatter(items, p, maxAdd, floorAt, random01)) {
                    sinkScatter(items, had, m_scatterLimits.sink);
                    asset('a', assetops::itemsText(items, had));
                }
            }
        }
    } else if (m_brushStroke && m_brushHit) {
        if (painting) {
            if (Splatmap* s = m_assets.splatmap(splatPath)) {
                // Strength 1 covers the center fully in about a third of a second; Shift paints layer 0 back
                Splatmap* s2 = m_assets.splatmap(splatPath2);
                const SampleRect rect = paintSplat(*s, w.position, w.scale, static_cast<u32>(m_paintLayer), m_brushPoint, m_brushRadius,
                                                   3.0f * m_brushStrength * dt, io.KeyShift, s2);
                if (!rect.empty) m_assets.splatmapEdited(splatPath, rect);
                if (!rect.empty && s2) m_assets.splatmapEdited(splatPath2, rect);
            }
        } else if (terrain) {
            const SampleRect rect = terrainBrushStep(*map, w, dt);
            if (!rect.empty) m_assets.heightmapEdited(path, rect);
        } else if (m_scatterErase != io.KeyShift) {
            if (!m_assets.scatter(path).items.empty()) eraseScatter(m_assets.scatterEdit(path).items, m_brushPoint, m_brushRadius);
        } else {
            ScatterPaint p;
            p.center = m_brushPoint;
            p.radius = m_brushRadius;
            parseFloat(e.field("density"), p.density);
            parseFloat(e.field("minScale"), p.minScale);
            parseFloat(e.field("maxScale"), p.maxScale);
            p.randomYaw = e.field("randomYaw") != "false";
            // Strength 1 fills about the whole circle in half a second
            const f32 area = 3.14159265f * m_brushRadius * m_brushRadius * std::max(p.density, 0.0f);
            const u32 maxAdd = static_cast<u32>(std::ceil(area * m_brushStrength * dt * 2.0f));
            const auto random01 = [this] { // editor-only randomness
                m_scatterSeed = m_scatterSeed * 6364136223846793005ull + 1442695040888963407ull;
                return static_cast<f32>(m_scatterSeed >> 40) / 16777216.0f;
            };
            const f32 top = m_brushPoint.y + m_brushRadius + 50.0f;
            const auto floorAt = [&](f32 x, f32 z, f32* y) {
                f32 d = 0.0f;
                Vec3 normal{0.0f, 1.0f, 0.0f};
                if (!raySurface({x, top, z}, {0.0f, -1.0f, 0.0f}, e.id, d, &normal)) return false;
                *y = top - d;
                return scatterAllowed(m_scatterLimits, *y, normal);
            };
            std::vector<ScatterInstance> items = m_assets.scatter(path).items;
            const size_t had = items.size();
            if (paintScatter(items, p, maxAdd, floorAt, random01)) {
                sinkScatter(items, had, m_scatterLimits.sink);
                m_assets.scatterEdit(path).items = std::move(items);
            }
        }
    }
    if (m_brushHit) {
        static const u32 kLayerColors[8] = {IM_COL32(200, 160, 110, 230), IM_COL32(120, 210, 110, 230), IM_COL32(90, 170, 230, 230),
                                            IM_COL32(210, 210, 210, 230), IM_COL32(230, 120, 90, 230),  IM_COL32(230, 210, 90, 230),
                                            IM_COL32(180, 130, 230, 230), IM_COL32(90, 210, 200, 230)};
        const u32 color = painting ? kLayerColors[m_paintLayer & 7] : terrain ? IM_COL32(255, 220, 90, 220) : (m_scatterErase != io.KeyShift ? IM_COL32(255, 110, 90, 220) : IM_COL32(120, 230, 120, 220));
        drawBrushOutline(map, w.position, w.scale, color);
        if (!terrain && !(m_scatterErase != io.KeyShift)) drawScatterReadout(e.id);
    }
    return m_brushStroke || m_brushHit;
}

// The terrain's layers as pictures of their materials, with the materials' names; a click picks the one to paint
void App::drawLayerSwatches(const std::string& model, int count) {
    const ModelEntry* m = model.empty() ? nullptr : &m_assets.model(model);
    const f32 side = ImGui::GetFontSize() * 4.0f, line = ImGui::GetTextLineHeight();
    for (int i = 0; i < count; ++i) {
        const size_t n = static_cast<size_t>(i);
        const std::string name = m && n < m->materialNames.size() ? m->materialNames[n] : std::string();
        const std::string label = name.empty() ? trf("Layer %d", i + 1) : name;
        if (i) form::sameLineIfFits(side);
        ImGui::PushID(i);
        const ImVec2 at = ImGui::GetCursorScreenPos(), end{at.x + side, at.y + side};
        if (ImGui::Selectable("##layer", m_paintLayer == i, 0, {side, side + line})) m_paintLayer = i;
        ImGui::SetItemTooltip("%s", trf("Layer %d: %s", i + 1, name.empty() ? "-" : name.c_str()).c_str());
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const u64 picture = name.empty() ? 0 : thumbnail(model + "#" + name);
        const ImVec2 lo{at.x + 3.0f, at.y + 3.0f}, hi{end.x - 3.0f, end.y - 3.0f};
        if (picture) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(picture)), lo, hi);
        } else { // until it is drawn, or without a name: the material's color
            f32 c[3] = {0.5f, 0.5f, 0.5f};
            if (m && n < m->materialData.size())
                for (int k = 0; k < 3; ++k) c[k] = std::pow(std::clamp(m->materialData[n].baseColor[k], 0.0f, 1.0f), 1.0f / 2.2f);
            draw->AddRectFilled(lo, hi, ImGui::ColorConvertFloat4ToU32({c[0], c[1], c[2], 1.0f}), 4.0f);
        }
        if (m_paintLayer == i) draw->AddRect(at, {end.x, end.y}, ImGui::GetColorU32(mkkit::accent()), 4.0f, 0, 2.0f);
        draw->PushClipRect({at.x, end.y}, {end.x, end.y + line}, true);
        draw->AddText({at.x + 2.0f, end.y}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        draw->PopClipRect();
        ImGui::PopID();
    }
}

// A tool of the brush: its icon with its short name under it
bool App::toolTile(const char* glyph, const char* name, const char* label, const char* about, f32 width, bool on) {
    const f32 line = ImGui::GetTextLineHeight(), pad = ImGui::GetStyle().FramePadding.y;
    const ImVec2 at = ImGui::GetCursorScreenPos(), size{width, line * (iconFont ? 2.0f : 1.0f) + pad * 3.0f};
    ImGui::PushID(name);
    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImGui::ColorConvertU32ToFloat4(ImGui::GetColorU32(ImGuiCol_Header)) : ImVec4(0, 0, 0, 0));
    const bool clicked = ImGui::Button("##tool", size);
    ImGui::PopStyleColor();
    ImGui::PopID();
    ImGui::SetItemTooltip("%s\n%s", name, about);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 color = ImGui::GetColorU32(on ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    if (iconFont) draw->AddText({at.x + (width - ImGui::CalcTextSize(glyph).x) * 0.5f, at.y + pad}, color, glyph);
    draw->AddText({at.x + (width - ImGui::CalcTextSize(label).x) * 0.5f, at.y + size.y - line - pad}, color, label);
    return clicked;
}

void App::drawBrushInspector(Entity& e) {
    const bool terrain = e.is(kKindTerrain);
    form::section(terrain ? tr("Terrain brush") : tr("Scatter brush"));
    const std::string key = terrain ? "heightmap" : "file";
    std::string path = e.field(key);
    if (path.empty()) {
        if (m_project.empty()) {
            ImGui::TextDisabled(tr("Open a project to paint (files go to its assets/terrain)."));
            return;
        }
        const std::string made = "terrain/" + sceneStem() + "_" + std::to_string(e.id) + (terrain ? ".png" : ".scatter"); // scene::terrainFileFor
        if (iconButton(kIconAdd, terrain ? tr("New flat heightmap") : tr("New instance file"), trf("%s (written when the scene is saved)", made.c_str()).c_str()) && !coeditBlocks("A new brush file")) {
            endEditStep();
            e.setField(key, made);
            if (terrain) m_assets.createHeightmap(made, flatHeightmap(129, 16384)); // 128 cells, a quarter up so brushes can dig
            else m_assets.scatterEdit(made);
            m_brushOn = true;
        }
        return;
    }
    if (terrain) {
        const Heightmap* map = m_assets.heightmap(path);
        if (!map) {
            ImGui::TextColored(mkkit::warning(), tr("Cannot read %s"), path.c_str());
            return;
        }
        ImGui::TextDisabled(tr("%u x %u samples, %.2f m cells"), map->size, map->size, worldTransform(m_scene, e).scale.x / static_cast<f32>(map->size - 1));
    } else {
        ImGui::TextDisabled(tr("%zu instances"), m_assets.scatter(path).items.size());
    }
    if (!terrain) {
        if (iconButton(kIconDelete, tr("Clear instances"), tr("Removes every instance of this file; Ctrl+Z brings them back")) && !m_assets.scatter(path).items.empty()) {
            if (m_edit.session()) {
                sendBrushBase(path, 't');
                m_edit.applyStep(Op{OpType::Asset, 0, path, {}, 0, "c"});
            } else {
                m_strokeBefore = {};
                m_strokeBefore.terrain = false;
                m_strokeBefore.path = path;
                m_strokeBefore.items = m_assets.scatter(path).items;
                m_assets.scatterEdit(path).items.clear();
                m_brushEdits.push_back(std::move(m_strokeBefore));
                m_edit.pushBrush(static_cast<int>(m_brushEdits.size() - 1), m_brushEdits.back().path);
            }
        }
    }
    // A click on a tool paints with it; a second click or Esc puts it down (B picks the last one up again)
    const auto hint = terrain ? (m_brush == kBrushPaintLayer ? tr("Left drag paints the layer (Shift paints layer 1 back); slopes and low ground add rock and wet mud by themselves")
                                 : m_brush == kBrushHole     ? tr("Left drag cuts a hole (Shift fills it); Ctrl+Z undoes a stroke")
                                                             : tr("Left drag paints; Flatten keeps the height under the stroke start; Ctrl+Z undoes a stroke"))
                              : tr("Left drag paints onto terrain and floors (Shift erases); density and sizes are fields below");
    if (terrain) {
        const struct { const char *glyph, *name, *label, *about; } brushes[] = {
            {kIconUp, tr("Raise"), tr("Raise"), tr("Lifts the ground under the brush")},
            {kIconDown, tr("Lower"), tr("Lower"), tr("Digs into the ground")},
            {kIconFlatten, tr("Flatten"), tr("Flatten"), tr("Levels the ground to the height where the stroke starts")},
            {kIconSmooth, tr("Smooth"), tr("Smooth"), tr("Evens out steps and spikes")},
            {kIconNoise, tr("Noise"), tr("Noise"), tr("Adds small random bumps")},
            {kIconPaint, tr("Paint layer"), tr("Paint"), tr("Paints one of the material layers; Shift paints layer 1 back")},
            {kIconErode, tr("Erode"), tr("Erode"), tr("Rain wears slopes into gullies and leaves the soil lower down")},
            {kIconStamp, tr("Stamp"), tr("Stamp"), tr("A click adds a whole shape; Shift turns it upside down")},
            {kIconHole, tr("Hole"), tr("Hole"), tr("Cuts a hole through the ground, for caves and tunnels; Shift fills it again")}};
        f32 cell = 0.0f;
        for (const auto& b : brushes) cell = std::max(cell, ImGui::CalcTextSize(b.label).x);
        cell += ImGui::GetStyle().FramePadding.x * 2.0f;
        for (int i = 0; i < 9; ++i) {
            if (i) form::sameLineIfFits(cell);
            if (toolTile(brushes[i].glyph, brushes[i].name, brushes[i].label, brushes[i].about, cell, m_brushOn && m_brush == i)) {
                m_brushOn = !(m_brushOn && m_brush == i);
                m_brush = i;
            }
        }
    } else {
        const f32 cell = std::max(ImGui::CalcTextSize(tr("Paint")).x, ImGui::CalcTextSize(tr("Erase")).x) + ImGui::GetStyle().FramePadding.x * 4.0f;
        for (const bool erase : {false, true}) {
            if (erase) ImGui::SameLine();
            const bool on = m_brushOn && m_scatterErase == erase;
            if (toolTile(erase ? kIconClear : kIconPaint, erase ? tr("Erase") : tr("Paint"), erase ? tr("Erase") : tr("Paint"),
                         erase ? tr("Drag removes instances; Shift does it while painting") : tr("Drag adds instances"), cell, on)) {
                m_brushOn = !on;
                m_scatterErase = erase;
            }
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", m_brushOn ? hint : tr("Pick a tool to paint (B). Esc puts it down."));
    ImGui::PopStyleColor();
    if (!m_brushOn) return;
    if (terrain) {
        if (m_brush == kBrushStamp) drawStampSettings();
        if (m_brush == kBrushPaintLayer) {
            std::string splat = e.field("splatmap");
            if (splat.empty()) {
                const std::string made = "terrain/" + sceneStem() + "_" + std::to_string(e.id) + "_splat.png";
                if (iconButton(kIconAdd, tr("New layer weights (all layer 0)"), trf("%s (written when the scene is saved)", made.c_str()).c_str()) && !coeditBlocks("A new brush file")) {
                    endEditStep();
                    e.setField("splatmap", made);
                    m_assets.createSplatmap(made, flatSplatmap(256));
                }
            } else {
                // Layers 5..8: a layer material with more than four materials, and their own weights
                const std::string model = e.field("layers"), splat2 = e.field("splatmap2");
                const int materials = model.empty() ? 0 : static_cast<int>(m_assets.model(model).baseTextures.size());
                const int count = splat2.empty() ? 4 : std::clamp(materials, 4, 8);
                m_paintLayer = std::min(m_paintLayer, count - 1);
                drawLayerSwatches(model, count);
                const Splatmap* first = m_assets.splatmap(splat);
                if (splat2.empty() && materials > 4 && first) {
                    const std::string made = "terrain/" + sceneStem() + "_" + std::to_string(e.id) + "_splat2.png";
                    if (iconButton(kIconAdd, tr("New weights for layers 5 to 8"), trf("%s (written when the scene is saved)", made.c_str()).c_str()) && !coeditBlocks("A new brush file")) {
                        endEditStep();
                        e.setField("splatmap2", made);
                        m_assets.createSplatmap(made, flatSplatmap(first->size, 0u));
                    }
                } else if (!splat2.empty()) {
                    const Splatmap* second = m_assets.splatmap(splat2);
                    if (!first || !second || first->size != second->size)
                        ImGui::TextColored(mkkit::warning(), "%s", tr("The two layer weight images (splatmap, splatmap2) must load and be the same size."));
                }
                if (e.field("layers").empty()) ImGui::TextColored(mkkit::warning(), "%s", tr("Set a layer material (layers field) to see the layers."));
                // Layers take only the materials' textures: a plain colored material paints white, which looks like nothing happened
                else if (materials > 0 && std::ranges::all_of(m_assets.model(model).baseTextures, [](u32 t) { return t == kNoTexture; }))
                    ImGui::TextColored(mkkit::warning(), "%s", tr("The layer materials have no color texture, so the layers look white."));
            }
        }
    }
    row(tr("Radius (m)"));
    form::slider("##bradius", &m_brushRadius, 0.5f, 64.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
    if (!(terrain && (m_brush == kBrushStamp || m_brush == kBrushHole))) {
        row(tr("Strength"));
        form::slider("##bstrength", &m_brushStrength, 0.01f, 1.0f, "%.2f");
    }
    if (!terrain) drawScatterLimits();
}

// ---------------------------------------------------------------- Editor link

} // namespace mkrender::tool
