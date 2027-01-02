// MkRender window: docking layout, commands, menus, view modes, pixel readout.
#include "AppShared.h"

#include "AssetTrash.h"

namespace mkrender::tool {
void App::layoutDocks(unsigned dockspace) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    m_shell.dock.close("Side Views"); // draws the scene again: only for who asks for it (View > Panels)
    m_shell.dock.close("Stats");      // numbers for tuning, not for building a level
    // View > Panels too: with five tabs the right side's names are cut off
    m_shell.dock.close("Composition");
    m_shell.dock.close("Look Dev");
    m_frontTabs = 3;
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_DockSpace) | ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::DockBuilderSetNodeSize(dockspace, vp->WorkSize);
    ImGuiID rest = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, 0.2f, nullptr, &rest);
    const ImGuiID right = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.27f, nullptr, &rest);
    // Assets and the log in a wide strip under the view
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Down, 0.28f, nullptr, &rest);
    ImGui::DockBuilderDockWindow("###Hierarchy", left);
    ImGui::DockBuilderDockWindow("###Layers", left);
    ImGui::DockBuilderDockWindow("###History", left);
    ImGui::DockBuilderDockWindow("###Side Views", left);
    ImGui::DockBuilderDockWindow("###Assets", bottom);
    ImGui::DockBuilderDockWindow("###Log", bottom);
    ImGui::DockBuilderDockWindow("###Stats", bottom);
    ImGui::DockBuilderDockWindow("###Inspector", right);
    ImGui::DockBuilderDockWindow("###Environment", right);
    ImGui::DockBuilderDockWindow("###Lights", right);
    ImGui::DockBuilderDockWindow("###Composition", right);
    ImGui::DockBuilderDockWindow("###Look Dev", right);
    ImGui::DockBuilderFinish(dockspace);
}

void App::pickFrontTabs() {
    if (m_frontTabs == 0 || --m_frontTabs != 0) return;
    for (const char* name : {"###Hierarchy", "###Assets"})
        if (const ImGuiWindow* w = ImGui::FindWindowByName(name); w && w->DockNode && w->DockNode->TabBar) w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    ImGui::SetWindowFocus("###Inspector"); // the focused window's tab is the selected one
}

// ---------------------------------------------------------------- Menu and dialogs

void App::buildCommands(const std::string& userDir) {
    const auto selected = [this] { return m_selected != 0; };
    const auto project = [this] { return !m_project.empty(); };
    const auto canPlay = [this] { return m_linkFound && m_linkGame && m_linkMode != "play"; };
    const auto gizmo = [this](const char* name, ImGuiKeyChord key, Gizmo mode) {
        return mkkit::Command{.name = name, .chord = key, .run = [this, mode] { m_gizmo = mode; }, .section = trn("View")};
    };
    const auto window = [this](const char* name) {
        return mkkit::Command{.name = name, .run = [this, name] { m_shell.dock.show(name); }, .section = trn("View")};
    };
    m_remember = !userDir.empty();
    m_userDir = userDir;
    m_picker.icon = [this](const mkcontract::ProjectInfo& p) { return static_cast<ImTextureID>(projectIcon(p)); };
    m_picker.iconFont = iconFont;
    m_picker.self = "MkRender";
    m_picker.launch = [this](const std::string& name, const std::vector<std::string>& args) {
        std::string error;
        if (!mkkit::launch(args, error)) say(trn("Cannot start %s: %s"), name.c_str(), error.c_str());
    };
    using namespace mkkit::keys;
    m_shell.help = {.page = "manual/scene_editor.html", .section = {}, .panels = {}, .about = "MkRender " MKRENDER_VERSION};
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("New scene"), .chord = kNew, .run = [this] { guarded(Pending::NewScene); }, .section = trn("File")},
        {.name = trn("Open project..."), .run = [this] { openProjectDialog(); }, .section = trn("File")},
        {.name = trn("Open scene..."), .chord = kOpen, .run = [this] { openSceneDialog(); }, .section = trn("File")},
        {.name = trn("Save"), .chord = kSave, .run = [this] { materialKeys() ? static_cast<void>(saveMaterialInstance()) : graphKeys() ? m_matGraph.save() : static_cast<void>(save()); }, .section = trn("File"), .flags = mkkit::kWhileTyping},
        {.name = trn("Save as..."), .run = [this] { saveAs(); }, .section = trn("File")},
        {.name = trn("Reload from disk"), .enabled = [this] { return !m_path.empty(); }, .run = [this] { reloadFromDisk(); }, .section = trn("File")},
        {.name = trn("Import assets..."), .enabled = [this] { return !m_assets.assetsDir().empty(); }, .run = [this] { openImportDialog(); }, .section = trn("File")},
        {.name = trn("Reload models"),
         .run = [this] {
             m_assets.reloadAll();
             m_modelProblems.clear();
         },
         .section = trn("File")},
        {.name = trn("Save screenshot (3D only)"), .run = [this] { saveScreenshotToPrefs(); }, .section = trn("File")},
        {.name = trn("Capture pictures..."), .run = [this] { m_showCapture = true; }, .section = trn("File")},
        {.name = trn("Quit"), .run = [this] { requestQuit(); }, .section = trn("File")},
        {.name = trn("Undo"), .chord = kUndo, .enabled = [this] { return materialKeys() ? !m_matUndo.empty() : cutKeys() ? !m_cutUndo.empty() : graphKeys() ? m_matGraph.canStep(true) : m_edit.canStep(true); },
         .run = [this] { materialKeys() ? stepMaterial(true) : cutKeys() ? stepCutscene(true) : graphKeys() ? m_matGraph.step(true) : undo(false); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("Redo"), .chord = kRedo, .chord2 = kRedoAlt, .enabled = [this] { return materialKeys() ? !m_matRedo.empty() : cutKeys() ? !m_cutRedo.empty() : graphKeys() ? m_matGraph.canStep(false) : m_edit.canStep(false); },
         .run = [this] { materialKeys() ? stepMaterial(false) : cutKeys() ? stepCutscene(false) : graphKeys() ? m_matGraph.step(false) : undo(true); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("Rename"), .chord = ImGuiKey_F2, .enabled = selected, .run = [this] { startRename(m_selected); }, .section = trn("Edit")},
        {.name = trn("Group into a folder"), .chord = ImGuiMod_Ctrl | ImGuiKey_G, .enabled = selected, .run = [this] { groupSelected(); }, .section = trn("Edit")},
        {.name = trn("Copy to the shown moment"), .chord = kDuplicate, .enabled = [this] { return cutKeys() && m_cut.line != kNoLine; }, .run = [this] { duplicatePicked(); }, .section = trn("Edit"), .flags = mkkit::kSharesKey},
        {.name = trn("Duplicate"), .chord = kDuplicate, .enabled = [this, selected] { return selected() && !cutKeys(); }, .run = [this] { duplicateSelected(); }, .section = trn("Edit")},
        {.name = trn("Cut"), .chord = ImGuiMod_Ctrl | ImGuiKey_X, .enabled = selected, .run = [this] { copySelected(true); }, .section = trn("Edit")},
        {.name = trn("Copy"), .chord = ImGuiMod_Ctrl | ImGuiKey_C, .enabled = selected, .run = [this] { copySelected(false); }, .section = trn("Edit")},
        {.name = trn("Paste"), .chord = ImGuiMod_Ctrl | ImGuiKey_V, .run = [this] { paste(); }, .section = trn("Edit")},
        {.name = trn("Delete path point"), .chord = kDelete, .enabled = [this] { return m_pathHot >= 0; }, .run = [this] { m_pathDelete = true; },
         .section = trn("Edit"), .flags = mkkit::kSharesKey},
        {.name = trn("Remove from the cutscene"), .chord = kDelete, .enabled = [this] { return cutKeys() && (m_cut.line != kNoLine || m_cut.key >= 0); }, .run = [this] { removePicked(); },
         .section = trn("Edit"), .flags = mkkit::kSharesKey},
        {.name = trn("Delete"), .chord = kDelete, .enabled = [this, selected] { return selected() && !cutKeys(); }, .run = [this] { deleteSelected(); }, .section = trn("Edit")},
        {.name = trn("Select all"), .chord = ImGuiMod_Ctrl | ImGuiKey_A, .run = [this] { selectAll(); }, .section = trn("Edit")},
        {.name = trn("Select all of this kind"), .enabled = selected, .run = [this] { selectKind(); }, .section = trn("Edit")},
        {.name = trn("Previous selection"), .chord = ImGuiMod_Alt | ImGuiKey_LeftArrow, .run = [this] { stepSelection(-1); }, .section = trn("Edit")},
        {.name = trn("Next selection"), .chord = ImGuiMod_Alt | ImGuiKey_RightArrow, .run = [this] { stepSelection(1); }, .section = trn("Edit")},
        {.name = trn("Drop to floor"), .chord = ImGuiKey_End, .enabled = selected, .run = [this] { dropToFloor(); }, .section = trn("Edit")},
        {.name = trn("Place along path"),
         .enabled = [this] { const Entity* e = m_scene.find(m_selected); return e && e->is(kKindPath) && !m_alongAsset.empty(); },
         .run = [this] { placeAlongPath(m_selected); }, .section = trn("Edit")},
        {.name = trn("Run all placement rules"), .enabled = [this] { return !ruleLayers(m_scene).empty(); }, .run = [this] { runAllPlaceRules(); },
         .section = trn("Edit")},
        {.name = trn("Hide"), .chord = ImGuiKey_H, .enabled = selected,
         .run = [this] {
             setHidden(m_selection, true);
             m_selected = 0;
         },
         .section = trn("Edit")},
        {.name = trn("Show all"), .chord = ImGuiMod_Shift | ImGuiKey_H, .enabled = [this] { return !m_hidden.empty() || !m_hiddenLayers.empty(); },
         .run = [this] {
             m_hidden.clear();
             m_hiddenLayers.clear();
             saveLayerState();
             saveViewState();
         },
         .section = trn("Edit")},
        {.name = trn("Lock"), .enabled = selected, .run = [this] { setLocked(m_selection, true); }, .section = trn("Edit")},
        {.name = trn("Unlock all"), .enabled = [this] { return !m_locked.empty() || !m_lockedLayers.empty(); },
         .run = [this] {
             m_locked.clear();
             m_lockedLayers.clear();
             saveLayerState();
             saveViewState();
         },
         .section = trn("Edit")},
        {.name = trn("Save selection as prefab..."), .enabled = [this] { return m_selected != 0 && !m_assets.assetsDir().empty(); },
         .run = [this] { m_prefabPopup = true; }, .section = trn("Edit")},
        {.name = trn("Undo asset rename"), .enabled = [this] { return !m_project.empty() && !m_dirtyNow && !m_coedit.active(); }, .run = [this] { undoAssetRename(); },
         .section = trn("Edit")},
        {.name = trn("Undo asset delete"), .enabled = [this] { return !m_project.empty() && !m_coedit.active() && assettrash::canRestore(m_project); },
         .run = [this] { undoAssetDelete(); }, .section = trn("Edit")},
        {.name = trn("Unpack prefab"), .enabled = [this] { const Entity* e = m_scene.find(m_selected); return e && e->prefab; },
         .run = [this] { unpackSelected(); }, .section = trn("Edit")},
        {.name = trn("Paint brush"), .chord = ImGuiKey_B, .run = [this] { toggleBrush(); }, .section = trn("Edit")},
        {.name = trn("Search"), .chord = kFind,
         .run = [this] {
             m_focusSearch = m_assetsFocused ? 2 : 1;
             m_shell.dock.show(m_focusSearch == 2 ? "Assets" : "Hierarchy");
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Frame selection"), .chord = ImGuiKey_F, .enabled = selected, .run = [this] { frameSelected(); }, .section = trn("View")},
        gizmo(trn("Move"), ImGuiKey_W, Gizmo::Translate),
        gizmo(trn("Rotate"), ImGuiKey_E, Gizmo::Rotate),
        gizmo(trn("Scale"), ImGuiKey_R, Gizmo::Scale),
        {.name = trn("Local axes"), .run = [this] { m_gizmoLocal = !m_gizmoLocal; }, .section = trn("View")},
        {.name = trn("Pivot: object"), .run = [this] { setPivotMode(PivotMode::Object); }, .section = trn("View")},
        {.name = trn("Pivot: middle of the selection"), .run = [this] { setPivotMode(PivotMode::Center); }, .section = trn("View")},
        {.name = trn("Move pivot"), .chord = ImGuiKey_Insert, .enabled = selected, .run = [this] { m_movePivot = !m_movePivot; }, .section = trn("View")},
        {.name = trn("Align to surface normal"),
         .run = [this] {
             m_alignNormal = !m_alignNormal;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Measure"), .chord = ImGuiKey_M,
         .run = [this] {
             m_measuring = !m_measuring;
             m_measured = 0;
         },
         .section = trn("View")},
        {.name = trn("Collision shapes"),
         .run = [this] { m_showCollision = !m_showCollision; },
         .section = trn("View")},
        {.name = trn("Navigation mesh"),
         .run = [this] { m_showNavMesh = !m_showNavMesh; },
         .section = trn("View")},
        {.name = trn("Markers and areas"),
         .run = [this] {
             m_showMarkers = !m_showMarkers;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Camera preview"),
         .run = [this] {
             m_showCameraPreview = !m_showCameraPreview;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Grid"), .chord = ImGuiKey_G,
         .run = [this] {
             m_showGrid = !m_showGrid;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Always snap"),
         .run = [this] {
             m_alwaysSnap = !m_alwaysSnap;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Game look"),
         .run = [this] {
             m_gameLook = !m_gameLook;
             applyLook();
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Fog"), .enabled = [this] { return m_gameLook; },
         .run = [this] {
             m_showFog = !m_showFog;
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Depth of field and motion blur"), .enabled = [this] { return m_gameLook; },
         .run = [this] {
             m_lensEffects = !m_lensEffects;
             applyLook();
             savePrefs();
         },
         .section = trn("View")},
        {.name = trn("Play animations"), .run = [this] { m_playAnims = !m_playAnims; }, .section = trn("View")},
        {.name = trn("Play particle effects"), .run = [this] { m_playEffects = !m_playEffects; }, .section = trn("View")},
        {.name = trn("Bake reflection probes"), .enabled = [this] { return !bakingProbes() && !m_project.empty(); },
         .run = [this] { bakeProbes(); }, .section = trn("View")},
        {.name = trn("Bake navmesh"), .enabled = [this] { return !navBaking() && !m_project.empty(); },
         .run = [this] { bakeNavMesh(); }, .section = trn("View")},
        {.name = trn("Grading capture"), .enabled = project, .run = [this] { requestGradingCapture(); }, .section = trn("View")},
        {.name = trn("Reset layout"), .run = [this] { layoutDocks(ImGui::GetID("MkRenderDock")); }, .section = trn("View")},
        window(trn("Hierarchy")),
        window(trn("Inspector")),
        window(trn("Environment")),
        {.name = trn("Composition"), .run = [this] { m_shell.dock.show("Composition"); }, .section = trn("View"),
         .available = [this] { return !m_compose.empty(); }}, // not drawn without a game.compose
        window(trn("Lights")),
        window(trn("Assets")),
        window(trn("Stats")),
        window(trn("Log")),
        window(trn("Look Dev")),
        window(trn("Layers")),
        window(trn("Side Views")),
        window(trn("History")),
        {.name = trn("Compare Objects"), .run = [this] { m_showCompare = !m_showCompare; }, .section = trn("View")},
        {.name = trn("Compare Versions"), .enabled = project, .run = [this] { m_showDiff = !m_showDiff; }, .section = trn("View")},
        {.name = trn("Material Library"), .enabled = project, .run = [this] { m_showLibrary = !m_showLibrary; }, .section = trn("View")},
        {.name = trn("Check all scenes and prefabs"), .enabled = project, .run = [this] { checkProject(); }, .section = trn("View")},
        {.name = trn("Animation"), .enabled = project, .run = [this] { m_showAnim = !m_showAnim; }, .section = trn("View")},
        {.name = trn("Animation Graph"), .enabled = project, .run = [this] { m_showAnimGraph ? void(m_showAnimGraph = false) : openAnimGraph(); }, .section = trn("View")},
        {.name = trn("Cutscene"), .enabled = project, .run = [this] { m_showCutscene = m_openCutscene = !m_showCutscene; }, .section = trn("View")},
        {.name = trn("Project Settings"), .enabled = project, .run = [this] { m_showProject = !m_showProject; }, .section = trn("View")},
        {.name = trn("Shader Costs"), .enabled = project, .run = [this] { m_showShaderCosts = !m_showShaderCosts, m_shaderCostsFor.clear(); }, .section = trn("View")},
        {.name = trn("Material Graph"), .enabled = project, .run = [this] { m_showMatGraph = !m_showMatGraph; }, .section = trn("View")},
        {.name = trn("Save material graph"), .enabled = [this] { return m_showMatGraph && m_matGraph.hasGraph(); },
         .run = [this] { m_matGraph.save(); }, .section = trn("View")},
        {.name = trn("Play in editor"), .chord = ImGuiKey_F5, .enabled = [this] { return !m_project.empty() && !(m_linkFound && m_linkMode == "play"); }, .run = [this] { playPressed(); }, .section = trn("Editor")},
        {.name = trn("Play from here"), .chord = ImGuiMod_Shift | ImGuiKey_F5, .enabled = canPlay, .run = [this] { linkPlay(true); },
         .section = trn("Editor")},
        {.name = trn("Stop"), .chord = ImGuiKey_F5, .enabled = [this] { return m_linkFound && m_linkMode == "play"; }, .run = [this] { linkStop(); },
         .section = trn("Editor"), .flags = mkkit::kSharesKey},
    });
    m_shell.shortcuts.sections = {trn("File"), trn("Edit"), trn("View"), trn("Editor")};
    m_shell.shortcuts.fixedTitle = trn("Viewport (fixed)");
    m_shell.shortcuts.fixed = {{trn("Fly the camera"), trn("Right drag + WASD/QE")}, {trn("Pan the camera"), trn("Middle drag")},
                               {trn("Orbit the camera"), trn("Alt + left drag")}, {trn("Go to camera bookmark"), "1 - 9"},
                               {trn("Save camera bookmark"), "Ctrl + 1 - 9"}, {trn("Snap while dragging a gizmo"), "Ctrl"},
                               {trn("Move a corner onto another corner"), trn("Hold V + drag")}, {trn("Put objects on the surface under the mouse"), trn("Hold N + drag")},
                               {trn("Add a path point"), trn("Shift + click")}};
    // With the material graph focused its own keys work (Delete, node editing) and save, undo and redo are the graph's; the scene's stay off
    for (mkkit::Command& c : m_shell.commands.all()) {
        const std::string name = c.name;
        if (name == "Save" || name == "Undo" || name == "Redo") continue;
        c.keysApply = [this, applies = std::move(c.keysApply)] { return !m_matGraph.focused() && !m_matFocused && (!applies || applies()); };
    }
}

const char* App::bakeWhy() const {
    if (m_project.empty()) return tr("Open a project first");
    return bakingProbes() ? tr("Baking now") : tr("Renders the reflections the probe area shows, into the scene file's assets");
}

void App::paletteItems(const char* query, const mkkit::Palette::Add& add) {
    for (const Entity& e : m_scene.entities) {
        const u32 id = e.id;
        add(e.name, tr("Object"),
            [this, id] { select(id); }, // and frames it
            mkkit::fuzzyScore(e.name, query));
    }
    if (!m_assets.assetsDir().empty())
        for (const std::string& s : m_assets.files(".scene"))
            add(s, tr("Scene"), [this, s] { guarded(Pending::OpenPath, m_assets.resolve(s)); }, mkkit::fuzzyScore(s, query));
}

void App::selectAll() {
    m_selection.clear();
    for (const Entity& e : m_scene.entities)
        if (!isHidden(e) && !isLocked(e)) m_selection.push_back(e.id);
    m_selected = m_selection.empty() ? 0 : m_selection.back();
}

void App::selectKind() {
    std::set<std::string> wanted;
    for (const u32 id : m_selection)
        if (const Entity* e = m_scene.find(id)) wanted.insert(e->kind);
    const u32 keep = m_selected; // stays the one the inspector shows
    m_selection.clear();
    for (const Entity& e : m_scene.entities)
        if (e.id != keep && wanted.count(e.kind) && !isHidden(e) && !isLocked(e)) m_selection.push_back(e.id);
    m_selection.push_back(keep);
}

void App::stepSelection(int direction) {
    std::vector<u32> to;
    if (!m_selectionHistory.step(direction, m_selection, [this](u32 id) { return m_scene.find(id) != nullptr; }, to)) return;
    m_selection = std::move(to);
    m_selected = m_selection.back();
}

void App::toggleBrush() { // terrain/scatter brush or the tile brush of the selected object
    const Entity* sel = m_scene.find(m_selected);
    if (sel && sel->is(kKindTilemap)) m_tileOn = !m_tileOn;
    else m_brushOn = !m_brushOn;
}

void App::saveScreenshotToPrefs() {
    if (char* dir = SDL_GetPrefPath("MealKit", "MkRender")) {
        char name[64];
        std::snprintf(name, sizeof(name), "screenshot_%llu.png", static_cast<unsigned long long>(SDL_GetTicks()));
        saveScreenshot(std::string(dir) + name, false);
        SDL_free(dir);
    }
}

void App::openSceneDialog() {
    const std::string where = m_assets.assetsDir().empty() ? std::string() : utf8Of(pathOf(m_assets.assetsDir()) / "scenes");
    m_sceneDialog.openFiles(m_window, {{tr("Scene"), "scene"}, {tr("glTF model"), "gltf;glb"}}, false, where);
}

void App::openProjectDialog() {
    m_projectDialog.openFolder(m_window, m_project);
}

void App::takePick(mkkit::ProjectPick pick) {
    if (pick == mkkit::ProjectPick::Browse) openProjectDialog();
    if (pick == mkkit::ProjectPick::Open) setPending("project:" + m_picker.directory()); // openPending asks about unsaved work
}

bool App::showStart() const {
    return m_project.empty() && m_path.empty() && m_scene.entities.empty() && !m_blankScene && !m_shot && !m_coedit.active();
}

void App::drawStart() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    if (ImGui::Begin("##startscreen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus))
        takePick(m_picker.startScreen("MkRender", tr("Build a game's scenes and see them with the game's own renderer. Open a project to start.")));
    ImGui::End();
    ImGui::PopStyleVar();
}

void App::drawStatusBar() {
    const Entity* e = m_selection.size() <= 1 ? m_scene.find(m_selected) : nullptr;
    const std::string selected = m_selection.size() > 1 ? trf("%d selected", static_cast<int>(m_selection.size())) : e ? e->name : std::string();
    const int problems = static_cast<int>(m_warnings.size() + m_modelProblems.size());
    mkkit::StatusItem bad = mkkit::problemsStatus(problems, [this] { m_shell.dock.show("Log"); });
    bad.tooltip = tr("Scene lines and models that can't be read. Click for the log.");
    std::string scene = m_path.empty() ? std::string(tr("The new scene")) : m_assets.assetsDir().empty() ? m_path : "assets/" + m_assets.relative(m_path);
    mkkit::StatusItem baking;
    if (navBaking()) baking = {.text = tr("Baking the navigation mesh... (click to cancel)"), .click = [this] { cancelNavBake(); }};
    mkkit::statusBar({mkkit::unsavedStatus(m_dirtyNow ? 1 : 0, [this] { save(); }), std::move(bad), {.text = std::move(scene)}, {.text = selected},
                      std::move(baking)},
                     {{.text = trf("%d object(s)", static_cast<int>(m_scene.entities.size()))},
                      {.text = std::string(mkrhi::backendName()) + ", " + m_renderer->adapterName()}});
}

void App::drawMenu() {
    const ImGuiIO& io = ImGui::GetIO();
    mkkit::Commands& c = m_shell.commands;
    // Letter keys fly the camera while the right button is down
    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); },
                  ImGui::IsMouseDown(ImGuiMouseButton_Right));
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu(tr("File"))) {
            c.menuItem("New scene", false, glyph(kIconAdd));
            c.menuItem("Open project...", false, glyph(kIconOpenProject));
            c.menuItem("Open scene...", false, glyph(kIconOpenFile));
            if (ImGui::BeginMenu(tr("Recent scenes"), !m_recent.empty())) {
                for (const std::string& r : m_recent)
                    if (ImGui::MenuItem(r.c_str(), nullptr, r == m_path)) guarded(Pending::OpenPath, r);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(tr("Project scenes"), !m_assets.assetsDir().empty())) {
                for (const std::string& s : m_assets.files(".scene"))
                    if (ImGui::MenuItem(s.c_str(), nullptr, m_assets.resolve(s) == m_path)) guarded(Pending::OpenPath, m_assets.resolve(s));
                ImGui::EndMenu();
            }
            ImGui::Separator();
            c.menuItem("Save");
            c.menuItem("Save as...");
            c.menuItem("Reload from disk");
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Host co-edit..."), nullptr, false, !m_coedit.active())) m_coeditAsk = 1;
            if (ImGui::MenuItem(tr("Join co-edit..."), nullptr, false, !m_coedit.active())) m_coeditAsk = 2;
            if (ImGui::MenuItem(tr("Leave co-edit"), nullptr, false, m_coedit.active())) coeditLeave();
            ImGui::Separator();
            {
                std::error_code ec;
                const std::string backup = autosavePath();
                if (ImGui::MenuItem(tr("Recover autosave"), nullptr, false, !m_coedit.active() && !backup.empty() && std::filesystem::is_regular_file(pathOf(backup), ec))) {
                    recoverAutosave();
                }
                ImGui::SetItemTooltip(tr("Replace the scene and the painted files with the last autosave (build/editor/autosave). Undo brings back the scene only"));
            }
            c.menuItem("Import assets...");
            c.menuItem("Reload models");
            ImGui::Separator();
            c.menuItem("Save screenshot (3D only)");
            c.menuItem("Capture pictures...");
            ImGui::Separator();
            c.menuItem("Quit");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Edit"))) {
            c.menuItem("Undo");
            c.menuItem("Redo");
            ImGui::Separator();
            if (ImGui::BeginMenu(tr("Add"))) {
                drawAddMenu();
                ImGui::EndMenu();
            }
            c.menuItem("Cut");
            c.menuItem("Copy");
            c.menuItem("Paste");
            ImGui::SetItemTooltip("%s", tr("Objects are copied as text: they can be pasted into another scene or another MkRender window"));
            c.menuItem("Rename");
            c.menuItem("Group into a folder");
            c.menuItem("Duplicate");
            c.menuItem("Delete");
            c.menuItem("Select all");
            c.menuItem("Select all of this kind");
            c.menuItem("Previous selection");
            c.menuItem("Next selection");
            ImGui::Separator();
            if (ImGui::BeginMenu(tr("Arrange"), m_selection.size() >= 2)) {
                static const char* axes[] = {"X", "Y", "Z"};
                for (int a = 0; a < 3; ++a) {
                    if (ImGui::MenuItem(trf("Align min %s", axes[a]).c_str())) alignSelection(a, 0);
                    ImGui::SetItemTooltip(tr("Aligns to the last selected object"));
                    if (ImGui::MenuItem(trf("Align center %s", axes[a]).c_str())) alignSelection(a, 1);
                    ImGui::SetItemTooltip(tr("Aligns to the last selected object"));
                    if (ImGui::MenuItem(trf("Align max %s", axes[a]).c_str())) alignSelection(a, 2);
                    ImGui::SetItemTooltip(tr("Aligns to the last selected object"));
                }
                ImGui::Separator();
                for (int a = 0; a < 3; ++a)
                    if (ImGui::MenuItem(trf("Distribute %s", axes[a]).c_str(), nullptr, false, m_selection.size() >= 3)) distributeSelection(a);
                ImGui::EndMenu();
            }
            c.menuItem("Drop to floor");
            c.menuItem("Place along path");
            c.menuItem("Run all placement rules");
            ImGui::SetItemTooltip("%s", tr("Select a path and choose a model or prefab in the Inspector first"));
            ImGui::Separator();
            c.menuItem("Hide");
            c.menuItem("Show all");
            c.menuItem("Lock");
            c.menuItem("Unlock all");
            ImGui::Separator();
            c.menuItem("Save selection as prefab...");
            c.menuItem("Unpack prefab");
            ImGui::Separator();
            c.menuItem("Undo asset rename");
            c.menuItem("Undo asset delete");
            ImGui::EndMenu();
        }
        drawLinkMenu();
        if (ImGui::BeginMenu(tr("View"))) {
            if (ImGui::BeginMenu(tr("View Mode"))) {
                viewModeItems();
                ImGui::EndMenu();
            }
            ImGui::Separator();
            c.menuItem("Frame selection");
            c.menuItem("Move", m_gizmo == Gizmo::Translate);
            c.menuItem("Rotate", m_gizmo == Gizmo::Rotate);
            c.menuItem("Scale", m_gizmo == Gizmo::Scale);
            c.menuItem("Local axes", m_gizmoLocal);
            if (ImGui::BeginMenu(tr("Pivot"))) {
                c.menuItem("Pivot: object", m_pivotMode == PivotMode::Object);
                c.menuItem("Pivot: middle of the selection", m_pivotMode == PivotMode::Center);
                c.menuItem("Move pivot", m_movePivot);
                ImGui::SetItemTooltip("%s", tr("The gizmo moves the point that objects turn and scale about, until this is off again. Hold V to put it on a corner. Another selection has its own pivot"));
                ImGui::EndMenu();
            }
            c.menuItem("Align to surface normal", m_alignNormal);
            ImGui::SetItemTooltip("%s", tr("While N is held and an object is dragged: its up axis turns to the surface"));
            c.menuItem("Measure", m_measuring);
            c.menuItem("Markers and areas", m_showMarkers);
            c.menuItem("Collision shapes", m_showCollision);
            c.menuItem("Navigation mesh", m_showNavMesh);
            drawIconKindMenu();
            c.menuItem("Camera preview", m_showCameraPreview);
            c.menuItem("Grid", m_showGrid);
            if (ImGui::BeginMenu(tr("Grid and snap"))) {
                c.menuItem("Always snap", m_alwaysSnap);
                bool changed = false;
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                changed |= ImGui::DragFloat(tr("Grid step (m)"), &m_gridStep, 0.05f, 0.05f, 100.0f, "%.2f");
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                changed |= ImGui::DragFloat(tr("Move step (m)"), &m_snapMove, 0.05f, 0.01f, 100.0f, "%.2f");
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                changed |= ImGui::DragFloat(tr("Rotate step (deg)"), &m_snapRotate, 0.5f, 1.0f, 90.0f, "%.1f");
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                changed |= ImGui::DragFloat(tr("Scale step"), &m_snapScale, 0.01f, 0.01f, 10.0f, "%.2f");
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                changed |= ImGui::DragFloat(tr("Autosave (min, 0 off)"), &m_autosaveMinutes, 0.1f, 0.0f, 60.0f, "%.1f");
                if (changed) savePrefs();
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(tr("Camera bookmarks"))) {
                for (int i = 0; i < 9; ++i) {
                    char label[32];
                    std::snprintf(label, sizeof(label), "%s", trf("Go to %d", i + 1).c_str());
                    char key[8];
                    std::snprintf(key, sizeof(key), "%d", i + 1);
                    if (ImGui::MenuItem(label, key, false, m_bookmarks[i].set)) {
                        m_yaw = m_bookmarks[i].yaw;
                        m_pitch = -m_bookmarks[i].pitch;
                        m_pivot = m_bookmarks[i].position + cameraForward() * m_distance;
                    }
                }
                ImGui::TextDisabled("Ctrl+1..9 saves the current view (shared with the editor)");
                ImGui::EndMenu();
            }
            int model = static_cast<int>(m_lighting);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (ImGui::Combo(tr("Lighting model"), &model, "PBR\0Toon\0Unlit\0")) setLightingModel(static_cast<LightingModel>(model));
            c.menuItem("Game look", m_gameLook);
            ImGui::SetItemTooltip(tr("Shadows, ambient occlusion, reflections, fog, outlines and draw distances as mealkit.project sets them"));
            c.menuItem("Fog", m_gameLook && m_showFog);
            ImGui::SetItemTooltip(tr("The scene's fog in this view. Turn it off to see a large scene while editing; the game is not changed"));
            c.menuItem("Depth of field and motion blur", m_gameLook && m_lensEffects);
            ImGui::SetItemTooltip(tr("Only where the project turns them on. The focus distance is meant for the game's camera"));
            ImGui::Separator();
            c.menuItem("Bake reflection probes");
            c.menuItem("Bake navmesh");
            if (navBaking() && ImGui::MenuItem(tr("Cancel navmesh bake"))) cancelNavBake();
            c.menuItem("Grading capture");
            c.menuItem("Compare Objects", m_showCompare);
            c.menuItem("Compare Versions", m_showDiff);
            c.menuItem("Check all scenes and prefabs", false, glyph(kIconCheckAll));
            c.menuItem("Animation", m_showAnim);
            c.menuItem("Animation Graph", m_showAnimGraph);
            c.menuItem("Cutscene", m_showCutscene);
            c.menuItem("Material Graph", m_showMatGraph);
            c.menuItem("Material Library", m_showLibrary);
            c.menuItem("Project Settings", m_showProject);
            c.menuItem("Shader Costs", m_showShaderCosts);
            bool compress = m_assets.compressTextures();
            if (ImGui::MenuItem(tr("Compress model textures (BC7/BC5)"), nullptr, &compress)) {
                m_assets.setCompressTextures(compress);
                m_assets.reloadAll();
                m_modelProblems.clear();
                savePrefs();
            }
            ImGui::SetItemTooltip(tr("Uses the engine's texture cache (build/cache/textures) and fills it when missing. Off: plain RGBA8"));
            ImGui::Separator();
            c.menuItem("Play animations", m_playAnims);
            c.menuItem("Play particle effects", m_playEffects);
            ImGui::SetItemTooltip(tr("Skinned models loop the clip of their anim field (off: the clip's first frame plus its offset)"));
            if (ImGui::BeginMenu(c.label("Panels"))) {
                m_shell.panelItems({"Hierarchy", "Inspector", "Environment", "Lights", "Composition", "Assets", "Log", "Stats", "Look Dev", "Layers", "Side Views", "History"});
                ImGui::EndMenu();
            }
            c.menuItem("Maximize Panel", m_shell.dock.maximized());
            c.menuItem("Reset layout");
            m_shell.viewItems();
            ImGui::Separator();
            c.menuItem("Command Palette");
            c.menuItem("Keyboard Shortcuts");
            ImGui::EndMenu();
        }
        m_shell.helpMenu();
        if (m_externalChange) {
            ImGui::TextColored(mkkit::warning(), tr("   The file changed on disk."));
            if (ImGui::SmallButton(tr("Reload (drop my edits)"))) reloadFromDisk();
            if (ImGui::SmallButton(tr("Keep mine"))) {
                m_externalChange = false;
                m_fileTime = fileTime(m_path);
            }
        }
        if (m_coedit.active()) {
            std::string status = std::string(tr("Co-edit")) + " " + std::to_string(m_coedit.participants()) + " / " + (m_coedit.lan() ? "port " : "127.0.0.1:") + std::to_string(m_coedit.port());
            if (m_coedit.lan()) status += std::string(" / ") + tr("Room token") + " " + m_coedit.token();
            if (m_coedit.reconnecting()) status += std::string(" / ") + tr("connecting again...");
            ImGui::TextDisabled("   %s", status.c_str());
            if (!m_coeditNotice.empty() && m_time < m_coeditNoticeUntil) ImGui::TextColored(mkkit::warning(), "  %s", m_coeditNotice.c_str());
        }
        if (!m_project.empty()) takePick(m_picker.menu(m_info, ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x));
        drawLanguageButton();
        ImGui::EndMainMenuBar();
    }

    // Camera bookmarks: 1 - 9 goes there, Ctrl + 1 - 9 saves the view (fixed keys, listed in the shortcuts window)
    const int digit = mkkit::digitPressed();
    if (digit && !m_matGraph.focused() && !m_matFocused && !io.WantTextInput && !io.KeyAlt && !io.KeyShift && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::GetTopMostPopupModal()) {
        Bookmark& b = m_bookmarks[digit - 1];
        if (io.KeyCtrl) {
            b = {true, cameraEye(), m_yaw, -m_pitch};
            saveViewState();
            say(trn("Camera bookmark %d saved"), static_cast<int>(digit));
        } else if (b.set) {
            m_yaw = b.yaw;
            m_pitch = std::clamp(-b.pitch, -1.55f, 1.55f);
            m_pivot = b.position + cameraForward() * m_distance;
        }
    }
}

// Before a quit, another scene or another project: nothing is saved or dropped without the answer
void App::drawSaveDialog() {
    if (m_pendingAction == Pending::None) return;
    if (!dirty()) { // saved meanwhile (Save as)
        runPending();
        return;
    }
    std::vector<std::string> unsaved;
    if (writeScene(m_scene) != m_savedText || m_assets.hasUnsavedEdits()) unsaved.push_back(m_path.empty() ? std::string(tr("The new scene")) : utf8Of(pathOf(m_path).filename()));
    if (materialDirty()) unsaved.push_back(m_matPath);
    switch (mkkit::unsavedDialog(unsaved, iconFont)) {
    case mkkit::UnsavedAnswer::Save:
        if (unsaved.size() == 1 && materialDirty()) { // the scene has nothing to save
            if (saveMaterialInstance()) runPending();
        } else if (save()) runPending();
        else if (m_path.empty()) m_pendingAction = Pending::None; // a new scene: its file dialog is open now
        break;
    case mkkit::UnsavedAnswer::Discard:
        closeMaterialInstance();
        runPending();
        break;
    case mkkit::UnsavedAnswer::Cancel: m_pendingAction = Pending::None; break;
    case mkkit::UnsavedAnswer::None: break;
    }
}

void App::addBlockout(std::vector<Entity> boxes) {
    const size_t before = m_scene.entities.size();
    endEditStep(); // one undo step of their own
    createGroup(std::move(boxes));
    endEditStep();
    m_selection.clear();
    for (size_t i = before; i < m_scene.entities.size(); ++i) m_selection.push_back(m_scene.entities[i].id);
    m_selected = m_selection.empty() ? 0 : m_selection.back();
}

void App::drawBlockoutMenu(const Vec3* at) {
    const float width = 140.0f * form::dpi();
    const Vec3 where = at ? *at : Vec3{m_pivot.x, 0.0f, m_pivot.z};
    if (ImGui::BeginMenu(tr("Stairs"))) {
        ImGui::SetNextItemWidth(width);
        ImGui::DragInt(tr("Steps"), &m_stairs.steps, 0.1f, 1, 100);
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Width"), &m_stairs.width, 0.05f, 0.1f, 100.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Step height"), &m_stairs.rise, 0.005f, 0.02f, 2.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Step depth"), &m_stairs.run, 0.01f, 0.02f, 5.0f, "%.2f m");
        if (ImGui::MenuItem(tr("Add the stairs"))) addBlockout(blockoutStairs(where, m_stairs));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Room"))) {
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Width"), &m_room.width, 0.1f, 1.0f, 200.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Depth"), &m_room.depth, 0.1f, 1.0f, 200.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Height"), &m_room.height, 0.05f, 0.5f, 50.0f, "%.2f m");
        ImGui::Checkbox(tr("Doorway"), &m_room.door);
        if (ImGui::MenuItem(tr("Add the room"))) addBlockout(blockoutRoom(where, m_room));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Ramp"))) {
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Width"), &m_ramp.width, 0.05f, 0.1f, 100.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Length"), &m_ramp.length, 0.05f, 0.1f, 200.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Height"), &m_ramp.height, 0.02f, 0.02f, 50.0f, "%.2f m");
        if (ImGui::MenuItem(tr("Add the ramp"))) addBlockout(blockoutRamp(where, m_ramp));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Cylinder"))) {
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Diameter"), &m_cylinder.diameter, 0.05f, 0.1f, 100.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloat(tr("Height"), &m_cylinder.height, 0.05f, 0.02f, 50.0f, "%.2f m");
        ImGui::SetNextItemWidth(width);
        if (ImGui::SliderInt(tr("Sides"), &m_cylinder.sides, 6, 64, "%d", ImGuiSliderFlags_AlwaysClamp)) m_cylinder.sides &= ~1;
        if (ImGui::MenuItem(tr("Add the cylinder"))) addBlockout(blockoutCylinder(where, m_cylinder));
        ImGui::EndMenu();
    }
}

void App::drawAddMenu(const Vec3* at) {
    bool anyGame = false;
    for (const KindInfo& k : kinds()) {
        if (k.game) {
            anyGame = true;
            continue;
        }
        if (ImGui::MenuItem(tr(k.label.c_str()))) addEntity(k.name, at);
        if (k.name == kKindPointLight && ImGui::MenuItem(tr("Spot light"))) addSpotLight(at);
        if (k.name == kKindPointLight && ImGui::MenuItem(tr("Area light"))) addAreaLight(at);
    }
    drawBlockoutMenu(at);
    if (!anyGame) return;
    ImGui::Separator();
    ImGui::TextDisabled(tr("Game"));
    for (const KindInfo& k : kinds())
        if (k.game && ImGui::MenuItem(k.label.c_str())) addEntity(k.name, at);
}

// The kinds that are drawn as icons or lines: those the scene holds, and switched-off ones so they can come back
void App::drawIconKindMenu() {
    if (!ImGui::BeginMenu(tr("Icons by kind"), m_showMarkers)) return;
    // From the scene, not from kinds(): a game's kinds are areas here even before its kinds file is built
    std::set<std::string> names = m_hiddenIcons;
    for (const Entity& e : m_scene.entities)
        if (isMarker(e) || isArea(e) || e.is(kKindScatter)) names.insert(e.kind);
    for (const std::string& name : names) {
        const KindInfo* kind = findKind(name);
        const bool hidden = m_hiddenIcons.count(name) != 0;
        if (ImGui::MenuItem(((kind ? std::string(kind->game ? kind->label.c_str() : tr(kind->label.c_str())) : name) + "##" + name).c_str(), nullptr, !hidden)) {
            if (hidden) m_hiddenIcons.erase(name);
            else m_hiddenIcons.insert(name);
            savePrefs();
        }
    }
    if (names.empty()) ImGui::TextDisabled("%s", tr("Nothing in this scene has an icon"));
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Show all kinds"), nullptr, false, !m_hiddenIcons.empty())) {
        m_hiddenIcons.clear();
        savePrefs();
    }
    ImGui::EndMenu();
}

// ---------------------------------------------------------------- Hierarchy

void App::treeRowStripe() {
    if (m_treeRow++ % 2 == 0) return;
    // The row and half the spacing on each side of it, across the whole panel
    const float y = ImGui::GetCursorScreenPos().y, gap = ImGui::GetStyle().ItemSpacing.y, top = y - std::floor(gap * 0.5f);
    const float left = ImGui::GetWindowPos().x;
    ImGui::GetWindowDrawList()->AddRectFilled({left, top}, {left + ImGui::GetWindowWidth(), y + ImGui::GetFontSize() + std::ceil(gap * 0.5f)},
                                              ImGui::GetColorU32(ImGuiCol_Text, 0.04f));
}

void App::treeRowMark(bool hovered) {
    if (!hovered) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), (kHoverColor & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 40));
    draw->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kHoverColor);
}

void App::treeLeafLine() {
    // From where ImGui's line to a child ends to just before the row's icon
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const float from = std::floor(lo.x + style.FramePadding.x - style.ItemInnerSpacing.x), to = lo.x + ImGui::GetTreeNodeToLabelSpacing() - 3.0f;
    const float y = std::floor(lo.y + ImGui::GetFontSize() * 0.5f);
    ImGui::GetWindowDrawList()->AddRectFilled({from, y}, {to, y + style.TreeLinesSize}, ImGui::GetColorU32(ImGuiCol_TreeLines));
}

void App::drawTreeNode(const Entity& e) {
    bool hasChildren = false;
    for (const Entity& c : m_scene.entities) hasChildren |= c.parent == e.id;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_DrawLinesToNodes; // lines from a parent to what is under it
    if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (isSelected(e.id)) flags |= ImGuiTreeNodeFlags_Selected;
    // Keep the selection visible: open the ancestors of the selected object
    if (hasChildren && m_selected && m_selected != e.id && isDescendant(m_scene, m_selected, e.id)) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
    ImGui::PushID(static_cast<int>(e.id));
    // The whole row is one item, so a click, a right click and a drag work anywhere on it; everything in it is drawn on top
    const char* glyph = iconFont ? entityIcon(e) : nullptr;
    treeRowStripe();
    const bool open = ImGui::TreeNodeEx("##node", flags, "%s", "");
    if (!hasChildren && (e.parent || !e.folder.empty())) treeLeafLine();
    if (ImGui::IsItemHovered()) m_rowHover = e.id;
    // A closed row stands for what is under it
    treeRowMark(m_viewHover && (m_viewHover == e.id || (hasChildren && !open && isDescendant(m_scene, m_viewHover, e.id))));
    const bool rowHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) clickSelect(e.id, ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        m_selected = e.id;
        frameSelected();
    }
    const ImVec2 rowMinAt = ImGui::GetItemRectMin(), rowMaxAt = ImGui::GetItemRectMax(); // for the rename field
    const auto badge = m_badges.find(e.id);
    if (ImGui::IsItemVisible()) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        float x = rowMin.x + ImGui::GetTreeNodeToLabelSpacing();
        if (const auto tag = m_colorTags.find(e.id); tag != m_colorTags.end()) // a bar at the row's left edge
            draw->AddRectFilled({ImGui::GetWindowPos().x, rowMin.y}, {ImGui::GetWindowPos().x + 4.0f, rowMax.y}, kColorTagColors[tag->second - 1]);
        // "..." where it doesn't fit; nothing where not even that does
        const auto text = [&](const char* s, ImU32 color) {
            if (x + ImGui::GetFontSize() >= rowMax.x) return;
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::RenderTextEllipsis(draw, {x, rowMin.y}, rowMax, rowMax.x, s, nullptr, nullptr);
            ImGui::PopStyleColor();
            x += ImGui::CalcTextSize(s).x + gap;
        };
        if (glyph) { // the kind, in the object's color (the editor's scene tree)
            f32 c[4];
            colorToFloats(e.color, c);
            // Readable on the panel: dark objects get a light icon, and pale ones a darker one in the light theme
            const f32 bright = c[0] * 0.3f + c[1] * 0.59f + c[2] * 0.11f;
            if (mkkit::colors().light) {
                if (bright > 0.45f) for (int i = 0; i < 3; ++i) c[i] *= 0.45f / bright;
            } else if (bright < 0.25f) c[0] = c[1] = c[2] = 0.8f;
            draw->AddText({x, rowMin.y}, ImGui::ColorConvertFloat4ToU32({c[0], c[1], c[2], 1.0f}), glyph);
            x += ImGui::GetFontSize() + ImGui::GetStyle().ItemInnerSpacing.x * 0.5f;
        }
        if (m_renaming != e.id) text(e.name.empty() ? "(unnamed)" : e.name.c_str(), ImGui::GetColorU32(ImGuiCol_Text));
        else x = rowMax.x; // the field stands there
        // "!": a problem (red) or a warning (orange), the text on hover of the row
        if (badge != m_badges.end()) text("!", ImGui::ColorConvertFloat4ToU32(badge->second.error ? mkkit::danger() : mkkit::warning()));
        std::string kind = kindText(e.kind, e, true);
        if (m_favorites.count(e.id)) kind += "  \xE2\x98\x85";
        if (e.prefab) kind += (iconFont ? std::string("  ") + kIconLinked : std::string("  [P]")) + (e.overrides.empty() ? "" : "*"); // from a prefab, * with values of its own
        if (isHidden(e)) kind += tr("  (hidden)");
        if (isLocked(e)) kind += tr("  (locked)");
        text(kind.c_str(), ImGui::GetColorU32(ImGuiCol_TextDisabled));
        if (rowHovered) {
            const bool cut = x - gap > rowMax.x;
            const std::string whole = cut ? e.name + "  " + kind : std::string();
            if (badge != m_badges.end()) ImGui::SetTooltip("%s%s%s", whole.c_str(), cut ? "\n" : "", badge->second.text.c_str());
            else if (cut) ImGui::SetTooltip("%s", whole.c_str());
        }
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kDragEntity, &e.id, sizeof(u32));
        ImGui::Text("%s", e.name.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        acceptRowDrop(e.id);
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragMaterial))
            dropMaterial(std::string(static_cast<const char*>(p->Data), static_cast<size_t>(p->DataSize)), e.id);
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem("ctx")) {
        if (!isSelected(e.id)) clickSelect(e.id, false);
        const bool hidden = m_hidden.count(e.id) != 0, locked = m_locked.count(e.id) != 0;
        if (menuItem(hidden ? kIconShow : kIconHide, hidden ? tr("Show") : tr("Hide"), keysOf("Hide").c_str())) setHidden(m_selection, !hidden);
        if (menuItem(locked ? kIconUnlock : kIconLock, locked ? tr("Unlock") : tr("Lock (not picked in the view)"))) setLocked(m_selection, !locked);
        if (ImGui::MenuItem(tr("Select all of this kind"))) selectKind();
        const bool favorite = m_favorites.count(e.id) != 0;
        if (ImGui::MenuItem(tr("Favorite"), nullptr, favorite)) {
            for (const u32 id : m_selection)
                if (favorite) m_favorites.erase(id);
                else m_favorites.insert(id);
            saveViewState();
        }
        if (ImGui::BeginMenu(tr("Color tag"))) {
            const auto current = m_colorTags.find(e.id);
            for (int color = 0; color <= kColorTags; ++color) {
                const bool chosen = color ? current != m_colorTags.end() && current->second == color : current == m_colorTags.end();
                if (color) ImGui::PushStyleColor(ImGuiCol_Text, kColorTagColors[color - 1]);
                const bool clicked = ImGui::MenuItem(color ? tr(kColorTagNames[color - 1]) : tr("No color"), nullptr, chosen);
                if (color) ImGui::PopStyleColor();
                if (!clicked) continue;
                for (const u32 id : m_selection)
                    if (color) m_colorTags[id] = color;
                    else m_colorTags.erase(id);
                saveViewState();
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Rename"), keysOf("Rename").c_str())) startRename(e.id);
        if (ImGui::MenuItem(tr("Group into a folder"), keysOf("Group into a folder").c_str())) groupSelected();
        if (menuItem(kIconCut, tr("Cut"), keysOf("Cut").c_str())) copySelected(true);
        if (menuItem(kIconCopy, tr("Copy"), keysOf("Copy").c_str())) copySelected(false);
        if (menuItem(kIconPaste, tr("Paste"), keysOf("Paste").c_str())) paste();
        if (menuItem(kIconCopy, tr("Duplicate"), keysOf("Duplicate").c_str())) duplicateSelected();
        if (menuItem(kIconDelete, tr("Delete"), keysOf("Delete").c_str())) deleteSelected();
        if (e.parent && menuItem(kIconUp, tr("Move to top level"))) reparent(e.id, 0);
        if (menuItem(kIconFrame, tr("Frame"), keysOf("Frame selection").c_str())) frameSelected();
        prefabMenuItems(e);
        ImGui::EndPopup();
    }
    const u32 id = e.id; // e may move when the list changes below
    if (m_renaming == id) {
        const f32 x = rowMinAt.x + ImGui::GetTreeNodeToLabelSpacing() + (glyph ? ImGui::GetFontSize() + ImGui::GetStyle().ItemInnerSpacing.x * 0.5f : 0.0f);
        if (renameField({x, rowMinAt.y}, rowMaxAt.x)) finishRename(id);
    }
    if (open && hasChildren) {
        for (size_t i = 0; i < m_scene.entities.size(); ++i)
            if (m_scene.entities[i].parent == id) drawTreeNode(m_scene.entities[i]);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

bool App::iconButton(const char* glyph, const char* name, const char* detail, bool active) {
    return mkkit::iconButton(glyph, name, {.iconFont = iconFont, .detail = detail, .active = active});
}

bool App::actionButton(const char* glyph, const char* label, bool primary) {
    return mkkit::actionButton(glyph, label, {.primary = primary, .iconFont = iconFont});
}

const char* App::glyph(const char* icon) const { return iconFont ? icon : nullptr; }

std::string App::keysOf(const char* command) { return m_shell.commands.shortcutOf(command); }

bool App::menuItem(const char* glyph, const char* name, const char* shortcut, bool selected, bool enabled) {
    const std::string text = (iconFont ? std::string(glyph) + "  " : std::string()) + name;
    return ImGui::MenuItem(text.c_str(), shortcut, selected, enabled);
}

bool App::beginIconMenu(const char* glyph, const char* name, bool enabled) {
    return ImGui::BeginMenu((iconFont ? std::string(glyph) + "  " + name : std::string(name)).c_str(), enabled);
}

namespace {
// The engine editor's view mode names and order (render::DebugView), with what the colors mean
struct ViewModeInfo {
    const char* name;
    const char* legend; // under the pill while the mode is on (nullptr: nothing to read)
};
constexpr ViewModeInfo kViewModes[] = {
    {"Lit", nullptr},
    {"Wireframe", nullptr},
    {"Normals", "Color is the surface direction: red X, green Y, blue Z"},
    {"LOD Level", "LOD 0 green, 1 yellow, 2 red"},
    {"Overdraw", "Brighter where the same pixel is drawn more times"},
    {"Material Features", "Outline red, wind green, rim blue, dissolve yellow, none gray"},
    {"Base Color", "The color before lighting: texture times factor"},
    {"Roughness", "White is rough, black is smooth"},
    {"Metallic", "White is metal, black is not"},
    {"Emissive", "Only the light a material gives off"},
    {"Sun Only", "Sun diffuse and highlight with its shadow, no sky light or reflections"},
    {"Ambient Only", "Sky light on the surface, no sun or reflections"},
    {"Reflections Only", "Environment reflections only"},
    {"Shadow Cascades", "Sun shadow cascade: 0 green, 1 yellow, gray beyond the shadow distance"},
    {"Mip Level", "Mip level of the base color: blue is full size, red is 5 or smaller, dark gray has no texture"},
    {"Texel Density", "Base color texels per meter: blue 16 or fewer, green 256, red 4096 or more"},
    {"Light Clusters", "Forward+: point lights in the pixel's cluster, blue few to red many, magenta where lights were dropped, gray without Forward+"},
};
static_assert(sizeof(kViewModes) / sizeof(kViewModes[0]) == static_cast<size_t>(DebugView::Count), "one name per DebugView");
} // namespace

bool App::viewModeItems() {
    bool picked = false;
    for (u32 i = 0; i < static_cast<u32>(DebugView::Count); ++i) {
        const auto view = static_cast<DebugView>(i);
        const bool usable = m_renderer->supportsDebugView(view);
        if (ImGui::MenuItem(tr(kViewModes[i].name), nullptr, m_debugView == view, usable)) {
            m_debugView = view;
            picked = true;
        }
        if (i == 0) ImGui::Separator();
    }
    return picked;
}

void App::drawViewMode() {
    // A pill at the viewport's top left, like the editor's view mode box: lit stays quiet, any other mode is accent-filled
    // so nobody mistakes a debug view for the scene's look
    const bool on = m_debugView != DebugView::None;
    ImGui::SetNextWindowPos({m_uiX + 10.0f, m_uiY + 10.0f});
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("##viewMode", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                                            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
    // Glyphs from the icon font (the text font has no small triangle): View, the name, chevron_down
    const char* name = tr(kViewModes[static_cast<u32>(m_debugView)].name);
    const std::string label = iconFont ? std::string(kIconView) + "  " + name + "  \xEF\x8A\xA3##viewModePill" : std::string(name) + " v##viewModePill";
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {style.FramePadding.x * 1.5f, style.FramePadding.y});
    ImGui::PushStyleColor(ImGuiCol_Button, on ? mkkit::accent() : glass());
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? mkkit::accentHover() : glass(4, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, on ? mkkit::accentDown() : glass(5, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Text, on ? mkkit::onAccent() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    if (ImGui::Button(label.c_str())) ImGui::OpenPopup("##viewModes");
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    ImGui::SetItemTooltip("%s", tr("View Mode"));
    // Snapping beside it, on the same dark glass (the button alone is clear, and white on a light sky is unreadable), accent-filled while on
    ImGui::SameLine();
    const ImVec2 snapAt = ImGui::GetCursorScreenPos();
    const f32 side = ImGui::GetFrameHeight();
    if (iconFont)
        ImGui::GetWindowDrawList()->AddRectFilled(snapAt, {snapAt.x + side, snapAt.y + side},
                                                  m_alwaysSnap ? ImGui::GetColorU32(mkkit::accent()) : ImGui::GetColorU32(glass()), side * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, side * 0.5f);
    if (mkkit::iconButton(kIconSnap, tr("Always snap"),
                          {.iconFont = iconFont, .detail = tr("Move, rotate and scale in steps while dragging. Hold Ctrl for the opposite"), .active = !iconFont && m_alwaysSnap}))
        m_shell.commands.run("Always snap");
    ImGui::PopStyleVar();
    drawViewTools();
    if (ImGui::BeginPopup("##viewModes")) {
        viewModeItems();
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Pixel Inspector"), nullptr, m_pixelInspect)) m_pixelInspect = !m_pixelInspect;
        ImGui::SetItemTooltip("%s", tr("Click the view to read a pixel: HDR value, luminance and final color"));
        ImGui::EndPopup();
    }
    if (m_pixelInspect && m_pixelFrom == 1) drawPixelReadout(false);
    if (const char* legend = kViewModes[static_cast<u32>(m_debugView)].legend; legend && on) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 size = ImGui::CalcTextSize(tr(legend));
        ImGui::GetWindowDrawList()->AddRectFilled({at.x - 6.0f, at.y - 2.0f}, {at.x + size.x + 6.0f, at.y + size.y + 2.0f}, ImGui::GetColorU32(glass()), 6.0f);
        ImGui::TextUnformatted(tr(legend));
    }
    ImGui::End();
}

void App::samplePixel(f32 mx, f32 my, bool lookDev) {
    const f32 scale = ImGui::GetIO().DisplayFramebufferScale.x; // ImGui points to pixels
    const f32 x = std::max(0.0f, mx * scale), y = std::max(0.0f, my * scale);
    m_renderer->inspectPixel(static_cast<u32>(x), static_cast<u32>(y), lookDev ? m_lookTarget : mkrhi::RenderTarget{});
    m_pixelFrom = lookDev ? 2 : 1;
}

// The values Renderer::pixelInspect() holds: the HDR color before post, after exposure (what tone mapping gets), its luminance, and the
// color on screen. Under the view pill in the scene view; in Look Dev under the image
void App::drawPixelReadout(bool lookDev) {
    const PixelInspect& px = m_renderer->pixelInspect();
    if (!lookDev) {
        ImGui::SetNextWindowPos({m_uiX + 10.0f, m_uiY + 10.0f + ImGui::GetFrameHeight() * 1.6f});
        ImGui::SetNextWindowBgAlpha(0.82f);
        ImGui::Begin("##pixelReadout", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                                                    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs |
                                                    ImGuiWindowFlags_NoSavedSettings);
    }
    if (!px.valid) {
        ImGui::TextDisabled("%s", tr("Click the view to read a pixel: HDR value, luminance and final color"));
    } else {
        const f32 e = px.exposure;
        const f32 lum = 0.2126f * px.linear[0] + 0.7152f * px.linear[1] + 0.0722f * px.linear[2];
        ImGui::TextDisabled("%s (%u, %u)", tr("Pixel"), px.x, px.y);
        ImGui::ColorButton("##swatch", {px.srgb[0] / 255.0f, px.srgb[1] / 255.0f, px.srgb[2] / 255.0f, 1.0f},
                           ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha, {ImGui::GetFrameHeight() * 2.0f, ImGui::GetFrameHeight() * 2.0f});
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::Text("%s  %.4f  %.4f  %.4f", tr("HDR (linear)"), px.linear[0], px.linear[1], px.linear[2]);
        ImGui::Text("%s  %.4f  %.4f  %.4f", tr("After exposure"), px.linear[0] * e, px.linear[1] * e, px.linear[2] * e);
        ImGui::Text("%s  %.4f (%.4f)", tr("Luminance"), lum, lum * e);
        ImGui::Text("%s  %u  %u  %u  #%02X%02X%02X", tr("Final sRGB"), px.srgb[0], px.srgb[1], px.srgb[2], px.srgb[0], px.srgb[1], px.srgb[2]);
        ImGui::EndGroup();
    }
    if (!lookDev) ImGui::End();
}

void App::drawLanguageButton() {
    const mkkit::LanguagePick pick = mkkit::languageButton(iconFont, tr("Language"));
    if (pick == mkkit::LanguagePick::None) return;
    languageOverride.clear();
    if (pick == mkkit::LanguagePick::NotSaved) say(trn("Cannot save the language to %s"), mkcontract::userPath(mkcontract::kEditorSettings).c_str());
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

} // namespace mkrender::tool
