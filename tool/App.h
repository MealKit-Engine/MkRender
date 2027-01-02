#pragma once

#include "AnimFile.h"
#include "CameraClip.h"
#include "CameraKeys.h"
#include "CutsceneStage.h"

#include "Assets.h"
#include "ImportSettings.h"
#include "MaterialLibrary.h"
#include "MatCost.h"
#include "MatGraphPanel.h"
#include "NavMeshFile.h"
#include "PlacedEffects.h"
#include "ProjectLook.h"
#include "CharacterSetup.h"
#include "CoeditLink.h"
#include "ComposeFile.h"
#include "Measure.h"
#include "SceneEdit.h"
#include "SceneFile.h"
#include "SceneMerge.h"
#include "SceneFilter.h"
#include "Strings.h"
#include "TerrainTools.h"
#include "PathPlace.h"
#include "PlaceRules.h"
#include "Prefab.h"
#include "ViewTools.h"

#include <memory>
#include <mkrender/PostArea.h>
#include <mkrender/WaterSurface.h>

#include "mkfx/Render.h"
#include "mkrender/DrawList.h"
#include "mkrender/Renderer.h"

#include <mkcontract/Live.h>
#include <mkkit/AssetRename.h>
#include <mkkit/FileDialog.h>
#include <mkkit/Projects.h>
#include <mkkit/Recovery.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>
#include <mkkit/UndoStack.h>

#include <cmath>
#include <deque>
#include <map>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <vector>

struct SDL_Process; // <SDL3/SDL_process.h>

// MkRender: scene editor for a MealKit project's .scene files, like MkUI for .ui and MkAudio for sounds.events.
// Hierarchy (objects, parents, folders), a viewport drawn by mkrender (picking, ImGuizmo transforms, markers), an inspector
// (transform, model, color, fields of any kind as text) and the scene environment (sun, sky, fog, post). Saves the file the
// engine's scene module reads; game kinds' fields are kept as text even though their code isn't here.
namespace mkrender::tool {

class App {
public:
    bool init(SDL_Window* sdlWindow, Renderer& renderer);
    void shutdown();
    void frame(f64 dt); // between ImGui::NewFrame and ImGui::Render
    FrameParams frameParams(bool areas = true) const; // areas: with the post areas the camera is in (not for pictures taken from elsewhere)
    void fill(DrawList& list);
    // After the main view's DrawList::submit, before UI: reflection probe faces and the grading capture (offscreen targets)
    void renderOffscreen();
    bool drawUi() const { return !m_hideUiThisFrame; }
    void afterFrame();

    bool openProject(const std::string& dir); // folder with mealkit.project (opens its main scene)
    bool openFile(const std::string& path);   // .scene, or a .gltf/.glb shown in a new unsaved scene
    void setPending(const std::string& path) { m_pending = path; } // opened in the next frame: a file, or "project:<folder>"
    void reportRefusedDrops();
    void dropFile(const std::string& file, f32 x, f32 y); // let go over the window there
    void openPending();
    void select(u32 id);
    void addToSelection(u32 id) { syncSelection(); if (!isSelected(id)) clickSelect(id, true); }
    void setLightingModel(LightingModel model);
    void setDebugView(DebugView view) { m_debugView = view; } // --view-mode
    // Co-edit session (CoeditLink.h): this window hosts one on 127.0.0.1:<port> or joins one; --script runs a test script, one line a frame
    bool coeditHost(unsigned port, bool lan = false, const std::string& token = {}); // lan: other computers may join (with the room token shown in the menu bar)
    bool coeditJoin(const std::string& address, const std::string& token = {});
    void coeditLeave();
    bool coeditActive() const { return m_coedit.active(); }
    void loadScript(const std::string& path);
    void setKeepPrefs(bool on) { m_keepPrefs = on; } // before init. --script and --render-golden: start with the defaults and leave the user's settings alone
    void setEditCheck(bool on) { m_edit.setCheck(on); }       // --check-edits: compare the scene with the recorded edit ops every frame (on in debug builds)
    void setPixelInspect(i32 x, i32 y) { m_pixelInspect = true, m_pixelAutoX = x, m_pixelAutoY = y; } // --pixel x,y: reads that window pixel every frame
    std::string title() const;
    void log(const std::string& line) { post(line, line); }
    bool keepNow(); // the unsaved work to the recovery folder at once, before the program has to end
    // What just happened, in both forms: the log keeps the English line, the notice is in the UI language (english is a trn() text)
    template <class... Args>
    void say(const char* english, Args... args) {
        post(mkkit::format(english, args...), trf(english, args...));
    }
    void post(const std::string& line, const std::string& notice);
    void saveScreenshot(const std::string& path, bool withUi);
    void showCrash(const std::string& report); // of MkRender itself, the last time it ran (mkkit/CrashNotice.h)
    void requestQuit();
    bool canQuit() const { return m_quitConfirmed; }
    // Reflection probes (scene reflection_probe objects): six faces each, one per frame, baked with mkbake into
    // assets/probes/<scene>_<id>.mkprobe (the editor's files and names), and the object's "bake" field set. 0 = all
    void bakeProbes(u32 onlyId = 0);
    bool bakingProbes() const { return !m_probeQueue.empty(); }
    const char* bakeWhy() const; // tooltip of the bake buttons: what they do, or why they are off
    bool graphKeys() const { return m_matGraph.focused() && m_matGraph.hasGraph(); } // save, undo and redo are the material graph's
    // The view without LUT to art/grading/<scene>.png, with art/grading/neutral.cube beside it (grade it, export a .cube to assets/lut)
    void requestGradingCapture() { m_gradeRequested = true; }
    // Editor link (MealKit-Contract "Scene service"): the project's running MkEditor plays the saved scene in its play view.
    // Play saves first; fromHere plays from this view's camera (solo), with the selected spawn point if one is selected
    void linkPlay(bool fromHere);
    void linkStop();
    void linkLook(u32 cameraId, const std::string& cutscene = {});
    bool linkPlayWhenReady = false;
    std::string focusWindow;
    std::string languageOverride; // --lang: used instead of the suite language, which isn't followed then
    // Graphics regression shots (--render-golden): the whole window from the editor's fly camera (eye, yaw/pitch in degrees, 60 degree fov),
    // no UI, no selection, view time 0 (animation clips at their offset, wind still)
    void setShot(Vec3 eye, f32 yawDegrees, f32 pitchDegrees);
    bool shotMode() const { return m_shot; } // --window <name>: brings that docked window to the front (captures for docs and checks) // --editor-play: play once an editor is found
    bool iconFont = false; // the icon font merged into the UI font (mkkit/Fonts.h)

private:
    // Flat square icon button with its name in the tooltip (engine docs/TOOL_DESIGN.md section 1); the name as the label without the icon font
    bool iconButton(const char* glyph, const char* name, const char* detail = nullptr, bool active = false); // detail: what it does, or why it is off
    // Panel tab title "glyph  Name###Name" (engine docs/TOOL_DESIGN.md section 1 "Panel tabs"): the id after ### stays the same with or
    // without the icon font, so the saved dock layout and --window <Name> keep working
    std::string panelTitle(const char* glyph, const char* name) const;
    // Icon + label button of an empty state (TOOL_DESIGN section 1 "occasional screens"); primary = the one accent-filled button
    bool actionButton(const char* glyph, const char* label, bool primary = false);
    // Menu item "glyph  Name" (TOOL_DESIGN section 1: menu items show an icon and the name); the name alone without the icon font
    bool menuItem(const char* glyph, const char* name, const char* shortcut = nullptr, bool selected = false, bool enabled = true);
    const char* glyph(const char* icon) const; // nullptr without the icon font
    std::string keysOf(const char* command);    // the command's shortcut, for menus built by hand
    bool beginIconMenu(const char* glyph, const char* name, bool enabled = true); // submenu "glyph  Name"
    // An empty state in the middle of the space left in the current window (TOOL_DESIGN section 4): one sentence in Body Large,
    // then the row of buttons drawn by buttons()
    enum class Pending { None, Quit, OpenPath, NewScene };
    enum class Gizmo { Translate, Rotate, Scale };

    // Files
    bool loadScenePath(const std::string& path);
    bool save();
    void saveAs();
    void newScene();
    void reloadFromDisk();
    void checkExternalChange();
    std::string kindsPath() const;
    void reloadKinds(); // build/editor/kinds.txt of the project (MealKit-Contract "Object kinds"), else the built-in kinds
    bool dirty() const;
    void guarded(Pending action, const std::string& path = {}); // asks to save first when edited
    void runPending();
    std::string projectSetting(const std::string& key) const;

    // Editing
    void endEditStep(); // the changes since the last call become one undo step (when no widget is being dragged)
    void undo(bool redo);
    void drawHistory();
    Entity makeEntity(const std::string& kind, const Vec3* at = nullptr); // a new object with the kind's defaults, not in the scene yet
    u32 addEntity(const std::string& kind, const Vec3* at = nullptr);     // makeEntity + create; selects it
    u32 addEntity(Entity e);                                                // create; selects it
    void createGroup(std::vector<Entity> copies);                           // copies with new ids and parents among themselves, in the order given
    void setWorld(u32 id, const Transform& world);                          // world transform of an object (its local one is set)
    void moveWorld(u32 id, Vec3 delta);
    void duplicateSelected();
    void deleteSelected();
    // Selection: m_selected is the primary object (inspector, gizmo), m_selection all selected ones including it
    bool isSelected(u32 id) const;
    void clickSelect(u32 id, bool toggle); // toggle: Shift adds/removes
    void syncSelection();
    SelectionHistory m_selectionHistory; // of the open scene
    void stepSelection(int direction);   // -1: the selection before, +1: after
    void selectKind();                   // every shown, unlocked object of the selected objects' kinds
    std::vector<u32> selectedRoots() const; // selected objects whose ancestors aren't selected
    bool worldBox(const Entity& e, Vec3& lo, Vec3& hi); // world AABB (a point for markers)
    void alignSelection(int axis, int mode);  // mode 0 min, 1 center, 2 max (to the primary object)
    void distributeSelection(int axis);
    void dropToFloor();
    // Hidden/locked objects and camera bookmarks: build/editor/<scene>.view, shared with MkEditor
    std::string viewStatePath() const;
    void loadViewState();
    void saveViewState() const;
    void setHidden(const std::vector<u32>& ids, bool hidden);
    void setLocked(const std::vector<u32>& ids, bool locked);
    // Preferences (grid, snap, autosave, recent scenes) in the user's MkRender folder
    bool m_keepPrefs = true;
    void loadPrefs();
    void savePrefs() const;
    void addRecent(const std::string& path);
    std::string autosavePath() const;
    void autosave();
    void recoverAutosave(); // the scene and the painted files of the last autosave, as unsaved changes
    // Unsaved work kept for a crash, and the question about what one left (mkkit/Recovery.h). The autosave above is older and stays:
    // it also works without a project, and it is still there after the question was answered
    mkkit::Recovery m_recovery;
    std::string m_userDir;                        // the user's MkRender folder; empty in a --frames run: nothing is kept
    std::vector<mkkit::RecoveryFile> m_keptPainted; // the painted files as they were last encoded
    u64 m_keptPaintedVersion = ~0ull;             // Assets::paintedVersion then
    u32 m_keptPaintedSettled = 0;                 // Assets::paintedSettled then
    f64 m_keptPaintedNext = 0.0;                  // not encoded again before: big maps take a moment
    std::vector<mkkit::RecoveryFile> unsavedWork();
    void keepUnsaved();
    void recoverUnsaved(const std::vector<mkkit::RecoveryFile>& files);
    std::string sceneUsing(const std::vector<PaintedFile>& painted); // the first scene of the project that names one of them, "" if none
    // ---- Editing tools of the view (AppViewTools.cpp)
    // Copy and paste through the system clipboard, as text: also between scenes, projects and windows
    void copySelected(bool cut);
    bool paste(const Vec3* at = nullptr); // at: the first object comes there, else everything where it was copied from
    std::vector<u32> addCopies(std::vector<Entity> copies); // ids and parents among themselves -> new objects; the top ones, empty: no ids yet
    void replaceSelected(const std::string& asset);
    // While a key is held: V drags a vertex of the selection onto another object's, N rests it on the surface under the mouse.
    // Measuring stays on until Esc
    enum class ViewTool { None, Vertex, Surface, Measure };
    ViewTool viewTool() const;
    bool viewToolInput(bool free); // true: the mouse belongs to the tool this frame
    bool m_measuring = false;
    int m_measured = 0; // points set: 0, 1 (the second follows the mouse) or 2
    Vec3 m_measure[2];
    bool m_alignNormal = true; // N turns the object's up to the surface
    struct ToolDrag {
        ViewTool tool = ViewTool::None;
        Vec3 from;                                     // the vertex that was taken
        std::vector<std::pair<u32, Transform>> start;  // the selected objects as they were, the primary (or what holds it) first
    } m_toolDrag;
    struct SurfaceHit {
        Vec3 position, normal{0, 1, 0};
    };
    bool surfaceUnder(f32 mx, f32 my, bool skipSelected, SurfaceHit& out); // objects, else the y = 0 floor
    bool nearestVertex(f32 mx, f32 my, int which, Vec3& out);              // within 14 pixels. which: 1 the selection's, -1 the others', 0 any
    bool underSelection(const Entity& e) const;                            // selected or below something selected
    void drawMeasure();
    // What rotating and scaling turn about
    enum class PivotMode { Object, Center, Custom };
    PivotMode m_pivotMode = PivotMode::Object;
    bool m_movePivot = false; // the gizmo moves the pivot, not the objects
    Vec3 m_pivotPoint, m_dragPivot;
    std::vector<u32> m_pivotFor; // the selection a custom pivot was set for
    Vec3 gizmoPivot();
    void setPivotMode(PivotMode mode);
    // Layers: an object without one of its own is in its parent's. Which are hidden or locked: build/editor/<scene>.layers
    std::set<std::string> m_hiddenLayers, m_lockedLayers;
    std::string layerOf(const Entity& e) const;
    bool isHidden(const Entity& e) const { return m_hidden.count(e.id) != 0 || (!m_hiddenLayers.empty() && m_hiddenLayers.count(layerOf(e)) != 0); }
    bool isLocked(const Entity& e) const { return m_locked.count(e.id) != 0 || (!m_lockedLayers.empty() && m_lockedLayers.count(layerOf(e)) != 0); }
    std::string layerStatePath() const;
    void loadLayerState();
    void saveLayerState() const;
    void drawLayers();
    bool layerPicker(const char* id, std::string& layer); // the scene's layers or a new name
    std::vector<std::string> layerNames() const;
    char m_newLayer[64] = {};
    std::string m_layerRenaming;
    char m_layerRename[64] = {};
    // Top, front and side views in a panel: the scene straight on, objects picked and moved in them
    void drawSideViews();
    // Project problems: what --check-files finds in every scene and prefab, listed in a window (AppProblems.cpp)
    void checkProject();
    void drawProblems();
    // Material Library (AppMaterials.cpp, MaterialLibrary.h): every named material of the project's models, for the `material` field
    void drawMaterialLibrary();
    void applyMaterial(const std::string& material); // on the selection, one undo step. "": the model's own again
    void dropMaterial(const std::string& material, u32 object);
    void selectMaterialUsers(const std::string& material);
    bool m_showLibrary = false;
    MaterialList m_library;
    std::string m_libraryDir, m_libraryPick; // the assets folder it was read from; the picked material
    f64 m_libraryScanned = 0.0;
    char m_librarySearch[64] = {};
    std::vector<std::string> m_libraryInstances; // the .material files
    // Material instances (AppMaterialInstance.cpp, MaterialFile.h): one open at a time, with its own undo
    void askNewMaterialInstance(const std::string& base, const MaterialInstance& from = {}); // asks for a name
    void openMaterialInstance(const std::string& path);
    void closeMaterialInstance(); // drops what isn't saved
    bool saveMaterialInstance();
    bool materialDirty() const;
    bool materialKeys() const { return m_matFocused && !m_matPath.empty(); } // save, undo and redo are the instance's
    void commitMaterialStep();
    void stepMaterial(bool back);
    void drawMaterialInstance();
    template <class Own> void drawToonValues(MaterialInstance& v, const MaterialData& base, const Own& own);
    void drawNewMaterialInstance();
    std::string m_matPath; // relative to assets; empty: none open
    MaterialInstance m_matValues, m_matSaved, m_matStep, m_matNew;
    std::vector<MaterialInstance> m_matUndo, m_matRedo;
    std::filesystem::file_time_type m_matTime{};
    bool m_showMatInstance = false, m_matFocused = false, m_matNewPopup = false;
    char m_matNewName[64] = {};
    std::string m_matNewFor; // the model whose base material is drawn with the new one; "": none
    void drawNameScene(); // where no file dialog can open: the name of a new scene
    bool m_nameScene = false;
    char m_sceneName[64] = {};
    // Compare Versions (AppDiff.cpp): what differs between the scene as it is now and another version of its file
    void compareWithFile(const std::string& path);
    void compareWithCommit(); // the scene file as the last git commit has it
    void drawDiff();
    bool m_showDiff = false;
    std::string m_diffAgainst, m_diffOf; // what was compared with (shown), and the scene's path then
    std::vector<SceneChange> m_diff;
    mkkit::FileDialog m_diffDialog;
    // Compare Objects (AppCompare.cpp): pinned objects side by side with the selected one
    void pinObject(u32 id);
    void drawCompare();
    bool m_showCompare = false;
    std::vector<u32> m_pinned;
    std::string m_compareCell, m_compareText; // the value being typed
    void prepareSideViews();
    // The selected virtual camera's picture, in a small window in the view's corner
    void prepareCameraPreview();
    void drawCameraPreview();
    struct SidePicture {
        mkrhi::RenderTarget target{};
        bool visible = false, drawn = false;
        SideView view;
    } m_sides[3];
    Vec3 m_sideCenter;
    f32 m_sideHalf = 12.0f;
    bool m_sideShown[3] = {true, true, true};
    int m_sideNext = 0, m_sideDraw = -1; // the one drawn next, and the one renderOffscreen() draws this frame
    int m_sideDrag = -1;                 // the view an object is dragged in
    bool m_sideMoved = false;
    Vec3 m_sideGrab;
    std::vector<std::pair<u32, Transform>> m_sideStart;
    DrawList m_sideList;
    bool m_showCameraPreview = true, m_camWanted = false, m_camDrawn = false, m_camFromSpawn = false;
    mkrhi::RenderTarget m_camTarget{};
    DrawList m_camList;
    FrameParams m_camFrame;
    FrameParams m_sideFrame;
    u32 pickSide(const SideAxes& axes, const SideView& view, f32 mx, f32 my);

    // ---- Lights and the time of day (AppLights.cpp, Lights.h)
    void drawLights();
    void addSpotLight(const Vec3* at = nullptr);
    void addAreaLight(const Vec3* at = nullptr);
    void drawSpotCone(const Entity& e, unsigned color);
    void drawAreaLight(const Entity& e, unsigned color); // the rectangle and the way it faces
    void drawSpotHandle();
    bool m_spotDrag = false;
    void drawTimeOfDay(Environment& env);
    f32 m_dayHour = 12.0f, m_dayLatitude = 40.0f, m_dayNorth = 0.0f;
    bool m_dayColors = true;
    std::vector<PostArea> m_postAreas; // of the scene, for frameParams()

    // ---- Prefab instances (AppPrefabs.cpp, Prefab.h)
    PrefabLibrary m_prefabs;
    std::map<std::string, std::filesystem::file_time_type> m_prefabTimes; // of the files m_prefabs has read
    f64 m_prefabCheck = 0.0;
    void pollPrefabs();         // the files changed: the instances follow, as one undo step
    void updateInstances();
    void markOverrides();       // before a step ends: values that now differ from the prefab get their override line
    bool writePrefabFile(const std::string& file, const std::string& text); // and the prefabs that hold it
    const Scene* prefabOf(const Entity& e); // nullptr with a notice: it can't be read
    bool prefabBlocked(); // only the host of a co-edit session has the files
    std::string overrideLabel(const Entity& e, const std::string& name);
    void applyToPrefab(u32 id, const std::string& name); // "" : the whole instance
    void revertToPrefab(u32 id, const std::string& name); // the same
    void selectInstance();
    void unpackSelected();
    void drawPrefabInspector(const Entity& e);
    void prefabMenuItems(const Entity& e);
    bool m_linkSaved = true; // "Save selection as prefab" links the selection to it

    // Bringing outside files into assets (AppImport.cpp, AssetImport.h)
    void openImportDialog();
    void queueImport(const std::string& file, const std::string& folder, const Vec3* place); // place: put into the scene there
    void finishImport(bool keepBoth);
    void drawImportDialog();
    std::string assetFolderAt(f32 x, f32 y) const;
    struct Incoming {
        std::string file, folder;
        bool place = false;
        Vec3 at;
    };
    std::deque<Incoming> m_incoming;
    std::vector<std::pair<ImVec4, std::string>> m_folderRects; // of the Assets window this frame: min x/y, max x/y, folder
    std::string m_importName; // what the question is about
    mkkit::FileDialog m_importDialog;

    // Character Setup (AppCharacter.cpp, CharacterSetup.h): opened for an imported character, or from the Assets window
    bool characterModel(const std::string& path); // it has a skeleton, and a person's
    bool startSceneOpen() const;
    void openCharacter(const std::string& model);
    void setUpCharacter();
    void undoCharacter();
    void characterFilesChanged();
    void selectCharacter();
    void drawCharacter();
    struct CharacterUi {
        bool show = false, done = false;
        int center = 0; // frames to keep the window in the middle: it got another size
        std::vector<u32> idle; // objects of the scene that were given the clip
        std::string model, error;
        character::Facts facts;
        std::vector<character::Slot> slots;
        character::Options options;
        std::vector<character::Change> changes; // written, for the undo
        std::vector<character::Note> notes;
        Environment look; // of the open scene before, when it was changed, and its lines after
        std::vector<std::pair<std::string, std::string>> lookText;
    };
    CharacterUi m_character;

    // Assets
    void drawAssets();
    void placeAsset(const std::string& path, Vec3 at);
    void findUses(const std::string& path);
    void savePrefab(const std::string& name);

    // ---- Scenes placed in the scene (AppSubScene.cpp, SubScene.h)
    bool canPlaceScene(const std::string& file);       // false with a notice: one of them would hold itself
    void openPlacedScene(const std::string& file);     // to change it on its own
    void updateSceneHolders(const std::string& file);  // the file was written: the scenes and prefabs that hold it follow
    u32 pickWhole(u32 hit) const;                      // a click in the view takes a placed scene first, and inside the one selected its object
    bool frameGroup(u32 id);                           // false: there is nothing under it
    bool m_noGroupKind = false;                        // the project's engine is from before `group` objects
    bool groundPoint(f32 mouseX, f32 mouseY, Vec3& out); // under the mouse: an object's surface or the y = 0 floor
    // Image, grid and cell a sprite object shows: its own fields, or its flipbook clip's frame at the view time (a clip replaces them)
    struct SpriteSheet {
        std::string image;
        int columns = 1, rows = 1, cell = 0;
    };
    SpriteSheet spriteSheet(const Entity& e);
    Vec3 spriteSize(const Entity& e); // multiplier of the object's x/y scale (pixelsPerUnit), 1 1 otherwise
    void reparent(u32 id, u32 parent);
    void frameSelected();

    // Screen
    void layoutDocks(unsigned dockspace);
    void pickFrontTabs(); // of a new layout, once its windows are there
    int m_frontTabs = 0;
    void drawMenu();
public:
    // Commands: menus, shortcuts, palette and the shortcuts window (engine docs/TOOL_DESIGN.md section 4 "Commands")
    void buildCommands(const std::string& userDir);
    mkkit::Shell& shell() { return m_shell; } // command line --command, --palette

private:
    void paletteItems(const char* query, const mkkit::Palette::Add& add);
    void selectAll();
    void toggleBrush();
    void saveScreenshotToPrefs();
    mkkit::Shell m_shell;
    int m_pathHot = -1;           // path point under the cursor: Delete removes it, not the object
    bool m_pathDelete = false;
    // Language icon at the right end of the menu bar: the languages by their own names (engine docs/TOOL_DESIGN.md section 4 "Language")
    void drawLanguageButton();
    void drawHierarchy();
    void drawTreeNode(const Entity& e);
    // Renaming in place, folders and sibling order (AppHierarchy.cpp)
    void startRename(u32 id);
    void startFolderRename(const std::string& folder);
    bool renameField(ImVec2 at, f32 right);
    void finishRename(u32 id);
    void finishFolderRename(const std::string& folder);
    void groupSelected();
    void dropBeside(u32 id, u32 target, bool after);
    void acceptRowDrop(u32 target);
    bool m_renameFocus = false;
    void treeRowStripe();           // before each hierarchy row: every other one gets a faint band
    void treeRowMark(bool hovered); // after a row: outlined when its object is under the mouse in the view
    void treeLeafLine();            // after a leaf row under a node: its connecting line reaches over the empty arrow space
    // The hover link: the object of the hierarchy row under the mouse (outlined in the view), and the object under the mouse in
    // the view (its row is outlined). 0: none
    u32 m_rowHover = 0, m_viewHover = 0;
    int m_treeRow = 0; // rows drawn so far this frame, for the stripes
    void drawInspector();
    void drawFields(Entity& e);
    void drawKnownFields(Entity& e, std::set<std::string>& shown);
    void drawManyInspector();
    std::vector<Vec3> m_manyEuler; // rotations of the selected objects while they are dragged there
    bool m_manyTurning = false;
    void drawEnvironment();
    // Composition (only for projects with assets/game.compose): the systems of each object kind and their settings, written to
    // the file at once. The systems to choose from come from build/editor/systems.txt.
    void drawComposition();
    // The Animation window (AppAnim.cpp): the selected character's clips with a scrubber, and the events that the animation state files
    // (assets/animation/*.anim) play along them. It only poses the view; events are written to their file at once, with their own undo
    void drawAnimation();
    void loadAnimFiles();
    bool writeAnimFile(const std::string& path, const std::string& text);
    bool animShownPose(const Entity& e, const ModelEntry& model, std::vector<JointPose>& out) const; // the window's moment of this entity
    void drawAnimStates(const ModelEntry& model);
    // The Animation Graph window (AppAnimGraph.cpp): the states of the previewed file as boxes, their transitions as arrows with the
    // conditions; parameters to set, and the transitions to change. The Animation window's state preview plays it
    void drawAnimGraph();
    void openAnimGraph();
    void drawAnimJoints(const Entity& e, const ModelEntry& model);
    void drawAnimHold(const ModelEntry& model); // the joint and the model held there
    void drawAnimBones(const std::string& path, const ModelEntry& model); // which joint is which human bone, here and in its animation files (Retarget.h)
    void drawAttachPoints();                    // saved with the character's model
    bool drawAttachGizmo();                     // the handle of the hold place in the view; true: it stands there instead of the object's
    void drawAttachMarks(const Entity& e, const ModelEntry& model); // the saved points in the view, with their names
    void holdMoved(bool done);                  // the offset or rotation was changed: the saved point shown there follows, and its file when done
    void addWeaponTrail(const std::string& model); // points at the base and the tip of the held model, and a trail between them
    void addHeldModel(DrawList& list, const Entity& e, const ModelEntry& model); // after e's pose is in m_pose
    void holdInGame(const std::string& model);  // what is held now as a `hold` line of the model, at its attach point (made when there is none)
    void addModelAt(DrawList& list, const ModelEntry& model, const Transform& at, Vec3 scale); // in its rest pose
    // Effects, weapon trails and held models at attach points (AppEffects.cpp)
    void addHeldLines(DrawList& list, const Entity& e, const ModelEntry& model); // the saved `hold` lines; after e's pose is in m_pose
    bool drawAttachedLines(ImportSettings& settings, bool held);                // the list of held models, or of the others; true: changed
    void drawAnimEffects(const std::string& model);                                   // the list, saved with the model
    void drawEffectMarks(const Entity& e, const ModelEntry& model);                   // where particle effects play now
    void addAttachedTrails(DrawList& list, const Entity& e, const ModelEntry& model); // of the Animation window's moment
    bool animMoment(const ModelEntry& model, f32 back, std::vector<JointPose>& pose, std::vector<AnimEventsAt>& events) const; // `back` seconds ago; false: before it began
    bool attachPointPlace(const Entity& e, const ModelEntry& model, const std::vector<Mat4>& joints, const ImportAttach& point, Vec3& out) const;
    std::vector<std::string> m_effectNames; // assets/effects
    f64 m_effectNamesAt = 0.0;
    struct AnimView {
        u32 entity = 0;          // posed by the window while it is open, 0: none
        std::string clip;
        f32 time = 0.0f, speed = 1.0f;
        bool playing = false, loop = true;
        int event = -1;          // picked, index into `events` of the window's state
        std::string state;       // "file state"
        char name[64] = "";      // of the picked or the next event
        std::vector<AnimFileEvent> clipEvents; // of the window's state, while it shows a clip
        bool states = false, joints = false; // the state preview instead of a clip; joints drawn on the posed character
        std::string holdJoint, holdModel; // the preview of a model held at a joint (holdInGame saves it)
        Vec3 holdOffset, holdTurn;        // from the joint: meters and degrees
        char attachName[48] = "";         // the attach point being edited
        i32 holdIndex = -1;               // of holdJoint, for joints of the same name
        bool holding = false;             // "Hold a model at a joint" is open this frame: its place has the handle in the view
        std::string attachShown;          // the saved point that holdOffset and holdTurn show: changing them changes it
        bool attachMoving = false;        // by the handle
        Vec3 handleAt;                    // where the handle stands in the view
        // The held model stays here while points on it are moved (pinned), else it stands at the place above
        bool pinned = false;
        std::string pinJoint;
        i32 pinIndex = -1;
        Vec3 pinOffset, pinTurn;
        bool openHold = false;            // opens "Hold a model at a joint" on the next frame
        std::string set, stateName; // the previewed file and its state
        AnimPreview preview;
        std::map<std::string, float> params; // the blend parameters' sliders
        std::vector<AnimFileState> shown;    // the previewed file's states
        std::vector<AnimFileLayer> shownLayers;
        struct Layer {
            AnimPreview preview;
            std::string stateName;
            float weight = 1.0f; // where its parameter's slider stands, or the file's number
        };
        std::vector<Layer> layers; // one per layer of the file
        bool follow = false;               // the preview takes transitions by their conditions, as the engine does
        std::vector<std::string> triggers; // fired since the last step
    } m_anim;
    struct AnimGraph {
        int layer = -1;               // shown: -1 the states before the first layer
        std::string selected;         // state name, "" none
        std::string dragged;          // state being moved, or that a new transition is drawn from
        bool linking = false;
        std::map<std::string, ImVec2> places; // "set/layer/state": the box's centre, in units of the UI scale from the canvas origin
        ImVec2 pan{};
        std::string newTarget;
        char newWhen[128] = "";
        std::string linkFrom, linkTo; // of the popup after a drag from one state to another
        std::string active, flashFrom, flashTo; // the playing state last frame, and the change just made
        f64 flashAt = -10.0;
    } m_animGraph;
    bool m_showAnimGraph = false;
    struct AnimFile {
        std::string path, text;
    };
    std::vector<AnimFile> m_animFiles;
    std::vector<AnimFile> m_animUndo; // the files as they were before each change
    f64 m_animFilesAt = 0.0;
    bool m_showAnim = false;
    // The Cutscene window (AppCutscene.cpp): a cutscene file on one timeline, and its moment in the view
    static constexpr size_t kNoLine = static_cast<size_t>(-1);
    void drawCutscene();
    void openCutscene(const std::string& name);
    void loadCutscene();
    void readStage();         // after m_cut.text changed
    void readCutsceneNames(); // what its fields offer
    void changeCutscene(const std::string& text); // writes the file, can be undone
    void stepCutscene(bool undo);
    bool cutKeys() const { return m_cutFocused && m_showCutscene; } // undo, redo, delete and duplicate are the cutscene's
    bool writeFirstKey(const std::filesystem::path& path);
    void changeCamera(const CameraPath& camera);
    void keyCamera(f32 time);          // the view as it is; the first one makes the camera's file
    void cutsceneAdd(const std::string& track, StageItem item); // and picks it
    void cutsceneAddKey(const StageTrack& track, f32 time, const Transform& place);
    void cutsceneAddActor(const std::string& model, Vec3 at);
    Vec3 viewSpot();
    void cutsceneAddObject(const Entity& e);
    void removePicked();
    void duplicatePicked(); // at the playhead
    void drawCutsceneAdd();
    StageItem cutsceneNewItem(StageItem item) const; // of its kind and time
    void drawCutsceneTracks(f32 height, f32 length);
    void drawCutsceneItem();
    void drawCutsceneSettings(const CameraClip* clip);
    f32 cutsceneEnd(const CameraClip* clip) const;
    struct CutsceneView {
        std::string name;                  // of assets/cutscenes/<name>.cutscene
        std::string path, text;            // the picked file
        StageFile stage;                   // what it says
        std::string model, error;          // the camera file the clips are from
        std::filesystem::file_time_type modelTime{}; // of that file as read: exported again, it is read again
        std::vector<CameraClip> clips;
        f32 time = 0.0f, zoom = 1.0f, scroll = 0.0f; // scroll: seconds left of the tracks' start
        bool playing = false, look = true; // look: the view is the cutscene's camera
        bool show = true;                  // the view shows what the cutscene moves, and its actors
        size_t line = kNoLine;             // the picked item, by its line in the file
        std::string track;                 // the picked actor or object: its place has the handle in the view
        u32 selected = 0;                  // the scene's selection as it was with that track
        std::set<std::string> folded;      // tracks shown as one row
        bool editing = false;              // edit is the picked item with what is being typed
        StageItem edit;
        size_t drag = kNoLine;             // the item that is dragged along the time
        bool dragEnd = false;              // by its end
        f32 grab = 0.0f, dragTo = 0.0f;
        bool moving = false;               // the handle holds the track at moved
        Transform moved;
        bool keyed = false; // the camera file is one keyed here, and path says its keys
        CameraPath camera;
        std::string cameraText; // that file as read
        int key = -1;
        std::vector<std::string> reactions, sounds, voices, effects;
        std::map<std::string, std::string> texts;
        char filter[64] = "";
        f32 top = 0.0f; // where the window begins on the screen
    } m_cut;
    // The moment in the view
    bool cutShown() const { return m_showCutscene && m_cut.show && !m_fullDetail && m_cut.stage.staged(); }
    const StageTrack* cutTrack(const Entity& e) const; // of an object of the scene, nullptr when the cutscene leaves it alone
    bool trackPlace(const StageTrack& track, Transform& out) const; // now, in the world. False: nowhere in this scene
    bool namedPlace(const std::string& name, Vec3& out) const;
    void addStagedModel(DrawList& list, const StageTrack& track, const ModelEntry& model, InstanceData inst);
    void addActors(DrawList& list);
    bool drawStageGizmo();
    void drawStageOverlay();
    PathKey viewKey(f32 time) const; // where the view is, as a key
    std::vector<std::string> m_cutNames;
    std::vector<AnimFile> m_cutUndo, m_cutRedo;
    f64 m_cutAt = 0.0;
    bool m_showCutscene = false, m_openCutscene = false; // open: in front of the tabs beside it
    bool m_cutFocused = false;
    // "New cutscene" in the Cutscene window: a name and a glTF with an animated camera
    void drawNewCutscene();
    struct NewCutscene {
        char name[64] = "";
        std::vector<std::string> files; // glTF files under assets
        std::string file, error;        // the picked one, relative to assets
        std::vector<CameraClip> clips;
        std::string clip;
        bool keyed = true; // the camera is keyed here instead of coming from a file
        bool none = false; // no camera
    } m_newCut;
    bool m_cutLook = false; // m_cutKey is the view's camera this frame
    bool m_cutWas = false;  // and was in the frame that is on the screen
    CameraKey m_cutKey;
    // The events of a state or a cutscene on a track under a ruler. What the mouse asked for; place: 0..1 along the track
    struct EventEdit {
        enum Kind { None, Add, Move } kind = None;
        int index = -1;
        f32 place = 0.0f;
    };
    static EventEdit eventTrack(const std::vector<AnimFileEvent>& events, f32 unit, f32 left, f32 top, f32 width, f32 length, bool editable, f32& time, f32 last,
                                bool& playing, int& picked, char (&name)[64]);
    MatGraphPanel m_matGraph; // the Material Graph window (MatGraphPanel.h)
    bool m_showMatGraph = false;
public:
    void showAnimation() { m_showAnim = true; } // --animation
    void showAnimGraph() { openAnimGraph(); }    // --anim-graph
    void showCutscene() { m_showCutscene = m_openCutscene = true; } // --cutscene
    void showMatGraph(const std::string& name) { m_matGraph.openGraph(m_project, name), m_showMatGraph = true; } // --graph
private:
    void drawComposeSetting(const std::string& kind, const ComposeUse& use, const KindField& field);
    void drawComposeInput(const ComposeKind& kind, const ComposeUse& use, const std::string& input); // which output feeds it
    void writeCompose(const std::string& text);
    std::string m_compose;                // assets/game.compose, empty without the file
    std::vector<std::string> m_composeUndo;
    std::filesystem::file_time_type m_composeTime{}, m_systemsTime{};
    std::vector<SystemInfo> m_systems;
    std::string m_composeProject, m_composeEdit, m_composeEditId; // the project they are of; text being typed and its widget
    void drawStats();
    void drawLog();
    // Shader Costs (AppShaderCost.cpp): what each surface shader of the project adds, against the project's budgets
    void drawShaderCosts();
    void checkShaderCosts(); // reads the shaders again
    struct ShaderCost {
        std::string name, code;
        std::unique_ptr<MatCost> cost;
    };
    std::vector<ShaderCost> m_shaderCosts;
    std::string m_shaderCostsFor; // the project they are of
    bool m_showShaderCosts = false;
    // Project Settings (AppProject.cpp): the graphics settings of mealkit.project, written at once, with their own undo
    void drawProjectSettings();
    bool writeProject(const std::string& text);
    std::vector<std::string> m_projectUndo; // the file as it was before each change
    std::string m_projectUndoFor;           // the project those are of
    bool m_showProject = false;
    f32 m_previewScale = 1.0f; // the view's 3D resolution, to look at the upscaler; not saved
    void drawOverlay();
    void drawGizmo();
    void viewportInput();
    void drawSaveDialog();
    void drawAssetRename();
    void assetsRenamed(const mkcontract::AssetRename& done); // reads what is open here again
    void undoAssetRename();
    // Folders and deleting (AssetTrash.h): the dialogs, moving by drag, and reading again what files changed
    void openNewFolder(const std::string& parent);
    void openAssetDelete(const std::string& asset);
    void drawAssetDialogs();
    void moveAsset(const std::string& asset, const std::string& folder);
    void undoAssetDelete();
    void assetFilesChanged();
    void drawAddMenu(const Vec3* at = nullptr); // at: where the new object goes (the view centre without it)
    void drawBlockoutMenu(const Vec3* at);      // stairs, rooms, ramps and cylinders of solid boxes
    void addBlockout(std::vector<Entity> boxes);
    BlockoutStairs m_stairs;
    BlockoutRoom m_room;
    BlockoutRamp m_ramp;
    BlockoutCylinder m_cylinder;
    bool m_showCollision = false; // the edges of what the game collides with: solid objects' boxes, or what their model's settings say
    // Collision shape per model (AppCollision.cpp, ImportSettings.h): in the Inspector, written to <model>.import at once
    struct ImportView {
        ImportSettings settings;
        std::string text; // of the file, "" without one
        std::filesystem::file_time_type time{};
        f64 checked = 0.0;
        bool read = false;
    };
    ImportView& importOf(const std::string& model); // read again when the file changes
    void drawModelImport(const std::string& model, const ModelEntry& entry); // scale, far-away versions, texture size
    void drawMaterialLines(const std::string& model, const ModelEntry& entry); // one material of the model on a .material file
    void setMaterialLine(const std::string& model, const std::string& name, const std::string& file); // "": the model's own
    void drawTextureSizeMenu(const std::string& picture);                    // a picture's own limit (Assets window)
    void drawCollisionSettings(const std::string& model, const ModelEntry& entry);
    void undoImport(const std::string& model); // the last change, when it was to this model's file
    std::string m_modelLanguage; // the models' notes are in
    void applyImportChanges(); // once a frame, before anything holds a ModelEntry: loads again what was imported differently
    std::set<std::string> m_reimport; // models whose import settings changed
    bool m_reimportAll = false;       // a picture's did: any model may use it
    // Inspector sections that fold, remembered in the preferences
    bool inspectorSection(const char* key, const char* title);
    std::set<std::string> m_closedSections;
    void saveImport(const std::string& model);      // the view's settings to the file
    void takeImportsAlong(const std::vector<mkcontract::AssetRename::Move>& moves);
    std::map<std::string, ImportView> m_imports;
    std::string m_importScaleFor; // the model whose scale is being dragged
    f32 m_importScale = 1.0f;
    std::vector<std::pair<std::string, std::string>> m_importUndo; // model and the file's text before each change
    // Navigation mesh (AppNavMesh.cpp, NavMeshFile.h)
    bool navBaking() const;
    void bakeNavMesh();   // starts the project's <name>_headless --bake-navmesh, or the engine's mealkit_navbake
    void pollNavBake();   // once a frame
    void cancelNavBake(); // also at shutdown
    void drawNavMesh(ImDrawList* dl);
    bool m_showNavMesh = false;
    bool m_navByGame = false; // the running bake has the game's code
    SDL_Process* m_navProcess = nullptr;
    std::string m_navOutput, m_navFile; // what the bake printed; the .navmesh that was read
    std::filesystem::file_time_type m_navTime{};
    NavMeshView m_navMesh;
    bool m_navFound = false;
    void openSceneDialog();
    void openProjectDialog();
    void takePick(mkkit::ProjectPick pick); // from the start screen or the project menu
    bool showStart() const;                 // no project and no scene: the start screen instead of an empty view
    void drawStart();
    void drawStatusBar();
    void projectOpened();                   // m_project changed: its name, icon and the recent list
    u64 projectIcon(const mkcontract::ProjectInfo& project); // ImTextureID of its icon, loaded once
    void drawEmptyView(); // the viewport's empty state: no objects in the scene (first screen: no scene file either)
    void drawViewportMenu(); // right-click menu of the view (a right click without dragging)
    void environmentMenuItems();
    bool toonModel(const std::string& path);               // one of its materials has toon shading, as a VRM's MToon has
    void lookForToon(const std::vector<std::string>& models); // placed just now: a new scene takes the anime look, a saved one is told about it
    void setProjectSetting(const std::string& key, const std::string& value); // in mealkit.project, with a step in Project Settings' undo

    // View
    Vec3 cameraForward() const;
    Vec3 cameraEye() const;
    Mat4 viewMatrix() const;
    Mat4 projMatrix() const;
    bool project(Vec3 world, f32& x, f32& y) const; // ImGui coordinates
    u32 pick(f32 mouseX, f32 mouseY, f32* hitDistance = nullptr, bool icons = true); // ImGui coordinates, 0 if nothing; icons: markers can be hit
    void mouseRay(f32 mouseX, f32 mouseY, Vec3& eye, Vec3& dir) const;
    bool entityBounds(const Entity& e, Vec3& lo, Vec3& hi); // model-space box drawn for e
    bool isMarker(const Entity& e) const;
    bool isArea(const Entity& e) const;
    // View icons and lines per kind: the master switch is "Markers and areas", m_hiddenIcons turns single kinds off
    bool iconShown(const Entity& e) const;
    void drawIconKindMenu();
    // Distance to e's surface, -1 if missed: a model's triangles, terrain heights, the box of everything else. posed: a skinned model
    // as its animation shows it now, else its box
    f32 rayEntity(const Entity& e, Vec3 eye, Vec3 dir, bool posed = false, Vec3* normal = nullptr); // normal: of the surface, towards the eye
    void drawMaterialPicker(Entity& e, const std::string& model); // the Inspector's `material` rows
    const std::vector<BoneMatrix>& posePalette(const Entity& e, const ModelEntry& model); // the skin as drawn now
    bool raySurface(Vec3 eye, Vec3 dir, u32 skipId, f32& distance, Vec3* normal = nullptr); // nearest solid surface (not markers, areas, scatter, sprites)

    // Brushes (a selected terrain or scatter layer with the brush on): terrain raise/lower/flatten/smooth into its 16-bit PNG,
    // scatter paint/erase into its .scatter file; both saved with the scene, a stroke is one undo step
    bool brushActive() const;
    bool brushInput(bool free); // true: the mouse belongs to the brush this frame
    void drawBrushInspector(Entity& e);
    void drawLayerSwatches(const std::string& model, int count);
    bool toolTile(const char* glyph, const char* name, const char* label, const char* about, f32 width, bool on);
    void drawBrushOutline(const Heightmap* map, Vec3 center, Vec3 size, u32 color);
    // AppTerrain.cpp
    SampleRect terrainBrushStep(Heightmap& map, const Transform& w, f32 dt); // the picked height brush, one update
    void placeStamp(Heightmap& map, const std::string& path, const Transform& w, bool inverted);
    void drawStampSettings();
    void drawScatterLimits();
    void drawScatterReadout(u32 layerId);
    // A scatter layer in the view: its instances, each the model and the lean the game gives it (AppScatter.cpp)
    void drawScatterLayer(const Entity& e, Vec3 eye, bool lodColors, DrawList& list);
    void drawScatterModels(Entity& e); // the Inspector's Models section
    std::vector<ScatterGround> scatterGrounds(); // the scene's terrains
    struct ScatterLean { // what the instances of a layer stand on, worked out again only when something changed
        u64 key = 0;
        std::vector<Vec3> up;
    };
    std::map<u32, ScatterLean> m_scatterLean; // by layer id

    // Sprites (inspector): image picker, a sheet slicer over a picture of the whole image (click a cell), pivot presets
    void drawSpriteInspector(Entity& e);
    bool picturePicker(const char* id, std::string& image); // combo with thumbnails
    // On the last item: an asset dragged from the Assets window with one of these endings sets `asset`
    bool dropAsset(std::string& asset, std::initializer_list<const char*> endings);
    bool imagePicker(Entity& e, const char* id); // image combo with thumbnails; true when the image changed
    void drawTilemapInspector(Entity& e);
    bool tilePaintActive() const;
    bool tilePaintInput(bool free); // true: the mouse belongs to the tile brush this frame
    bool m_tileOn = false;
    int m_tile = 0; // picked sheet cell, painted by the left button; shift or right button erases
    bool m_tileHit = false;
    int m_tileCellX = 0, m_tileCellY = 0; // hovered grid cell (column, row from the top)
    bool m_tileStroke = false;
    void drawSpritePivot(Entity& e);
    void prepareSheet(); // fill(): the picture of m_sheetWanted when it isn't drawn yet
    mkrhi::RenderTarget m_sheetTarget{};
    std::string m_sheetWanted, m_sheetDrawn; // image the slicer shows this frame / image in m_sheetTarget
    bool m_sheetPending = false;
    DrawList m_sheetList;
    FrameParams m_sheetFrame;

    // 2D projects (mealkit.project view2d, like MkEditor): orthographic, looking along +z at the XY plane, no turning,
    // the grid on z = 0 and the rotate gizmo about z only
    bool m_view2d = false;
    f32 orthoHalfHeight() const { return m_distance * std::tan(m_fov * 0.5f * 3.14159265f / 180.0f); }

    // Field handles: each "gizmo=radius" field of the selected object (kinds file hint) as rings around it with a handle to drag
    void drawFieldHandles();
    void drawPathHandles();               // the selected path object's points: hover, drag, shift+click on the ground adds one, delete removes the hovered one
    void drawPathInspector(Entity& e);
    // ---- Copies of a model or prefab along a path (AppPath.cpp, PathPlace.h). The choices are not saved
    void drawPlaceAlongPath(const Entity& path);
    void placeAlongPath(u32 pathId); // replaces what was placed along it before, one undo step
    bool pathAssetBox(const std::string& asset, Vec3& lo, Vec3& hi);
    PathPlaceOptions m_along;
    std::string m_alongAsset;
    std::vector<std::string> m_alongFiles; // of the open combo
    int m_alongKind = -1;                  // 0 as in the prefab, 1 solid, 2 decoration; -1 not chosen: a prefab as it is, a model solid
    u32 m_alongFor = 0, m_alongRequest = 0;
    // ---- Placement rules of a scatter layer (AppPlaceRules.cpp, PlaceRules.h)
    void drawPlaceRules(Entity& e);
    void watchPlaceRules(const Entity& before, const Entity& after); // asks for a run when a rule was changed
    void runPlaceRules(const std::vector<u32>& layers); // in the order given, part of the open undo step
    void runAllPlaceRules();                            // every layer with rules, one undo step
    void clearPlaced(u32 layerId);                      // takes away what the rules made, not handwork
    void forgetCleared(u32 layerId);                    // spots emptied by hand may be filled again
    bool placeRulesRun(u32 layerId, bool nothing);      // one layer; nothing: as if no spot were wanted. false: m_rulesNote says why
    bool placeSite(const Entity& layer, const PlaceRules& rules, PlaceSite& site);
    void replaceScatter(const std::string& file, const std::vector<ScatterInstance>& items); // the file's instances, as ops of the open step
    enum class RulesAsk { None, Run, Clear, Forget };
    RulesAsk m_rulesAsk = RulesAsk::None; // done after the inspector's own change
    bool m_rulesLive = true;              // place again after a rule was changed
    bool m_rulesTouched = false;
    u32 m_rulesFor = 0;                   // the layer the note is about
    std::string m_rulesNote;
    bool m_rulesFailed = false;
    int m_pathDrag = -1;                  // index of the point being dragged
    u32 m_pathDragId = 0;
    bool m_handleUsing = false; // the mouse belongs to a handle this frame (no click select)
    std::string m_radiusDrag;   // field path being dragged
    u32 m_radiusDragId = 0;

    // Hierarchy: the kind icon before each name (the editor's scene tree icons) and a "!" badge for problems found in the scene
    const char* entityIcon(const Entity& e) const;
    // What an object of that kind is called in the screen's language. With a model it says so: a figure dropped into the view is a character without
    // collision, whatever the scene file calls its kind. brief: without the part in brackets (the Hierarchy)
    std::string kindText(const std::string& kind, const Entity& e, bool brief = false);
    struct Badge {
        bool error = false; // red; else orange (a warning)
        std::string text;
    };
    std::map<u32, Badge> m_badges;
    f64 m_badgesAt = -1.0;
    void updateBadges(); // twice a second

    // Look Dev: one model under fixed lighting on a turning stand, apart from the scene lighting (the editor's [Look Dev] page).
    // The model is the one clicked in Assets > Models, else the selected object's
    void drawLookDev();
    void prepareLookDev(f64 dt); // fill(): only while the window is visible
    std::string m_lookModel;
    mkrhi::RenderTarget m_lookTarget{};
    DrawList m_lookList;
    FrameParams m_lookFrame;
    LightingModel m_lookDrawLighting = LightingModel::Pbr;
    bool m_lookVisible = false, m_lookPending = false, m_lookFound = false;
    // What one side of the picture is lit with: the Light, Lighting model and LUT lists
    struct LookSide {
        u32 preset = 0;    // color preset, beyond them an .hdr from m_lookHdris
        i32 lighting = -1; // -1: the scene's lighting model
        std::string lut;   // .cube under assets, empty: none
    };
    LookSide m_lookB, m_lookA; // the picture's settings, and the left side's while comparing
    bool m_lookCompare = false, m_lookHoldA = false, m_lookDrawA = false; // hold: A keeps its picture; draw: render A this frame
    f32 m_lookSplit = 0.5f;    // the divider, 0..1 across the picture
    bool m_lookDragSplit = false;
    mkrhi::RenderTarget m_lookTargetA{};
    FrameParams m_lookFrameA;
    LightingModel m_lookLightingA = LightingModel::Pbr;
    bool m_lookReferences = false; // grey ball, chrome ball and color chart beside the model
    MeshId m_greyBall = kNoMesh, m_chromeBall = kNoMesh, m_colorChart = kNoMesh;
    void createLookReferences();
    void drawLookControls(LookSide& side);
    void drawLookCompare();        // the reference and compare switches, and A's lists
    bool drawLookSplit(ImVec2 min, f32 side); // A over the left of the picture; true: the mouse is on the divider
    void lightLook(const LookSide& side, FrameParams& frame, LightingModel& lighting);
    f32 m_lookYaw = 0.6f, m_lookPitch = 0.25f, m_lookZoom = 1.0f, m_lookFlash = 0.0f, m_lookDissolve = 0.0f, m_lookGlow = 0.0f;
    bool m_lookSpin = true;
    std::string m_lookShown;           // the model m_lookWeights are for
    std::vector<f32> m_lookWeights;    // per shape key
    std::vector<VertexOffset> m_lookOffsets;
    f32 m_lookApart = 0.0f;            // how far the pieces of a model that breaks are pulled apart
    void drawShapeKeys(const ModelEntry& model);
    std::vector<std::string> m_lookHdris;

    // Pixel inspector (View pill, T2): while on, the left button reads the pixel under the mouse in the scene view or the Look Dev image
    // instead of selecting/turning. The reading is Renderer::pixelInspect(), shown by the view that asked for it
    bool m_pixelInspect = false;
    i32 m_pixelAutoX = -1, m_pixelAutoY = -1;
    u32 m_pixelFrom = 0; // 0 none, 1 scene view, 2 Look Dev
    void drawPixelReadout(bool lookDev);
    void samplePixel(f32 mx, f32 my, bool lookDev); // ImGui mouse position (Look Dev: relative to the image) at the end of this frame
    f64 m_lastDt = 0.0;

    SDL_Window* m_window = nullptr;
    Renderer* m_renderer = nullptr;
    Assets m_assets;
    struct Problem {
        std::string file; // under assets
        bool error = false;
        int line = 0;
        std::string text;
    };
    bool m_showProblems = false;
    std::vector<std::string> m_checkFiles; // still to read, one a frame (the object kinds are global: not on another thread)
    size_t m_checkNext = 0;
    std::vector<Problem> m_problems;
    void checkTrack(const std::string& file, const StageTrack& track);
    u32 m_problemObject = 0;               // to select once its scene is open
    std::string m_problemScene;

    // Project and scene
    std::string m_project; // folder with mealkit.project (may be empty)
    std::string m_path;    // .scene file (empty: unsaved new scene)
    Scene m_scene;
    CoeditLink m_coedit;
    bool coeditBlocks(const char* what); // true (and a notice) when a session is on: the thing is not part of a session yet
    void coeditFrame();                  // network, notices, script
    void drawCoeditPopup();
    void drawPeerSelections(); // the other editors' selections: a ring and their name on each object
    std::string coeditHash() const;
    void coeditNotice(const std::string& text);
    std::string m_coeditNotice;
    f64 m_coeditNoticeUntil = 0;
    int m_coeditAsk = 0; // 1 host, 2 join: the dialog to open
    char m_coeditText[64] = "";
    char m_coeditToken[32] = "";
    bool m_coeditLan = false;
    std::deque<std::string> m_script;
    int m_scriptWait = 0;
    int m_scriptDrag = 0;
    struct ScriptBrush { // a script's stroke: the brush acts as if the mouse were held down on this point
        bool on = false, fresh = false;
        Vec3 point;
    } m_scriptBrush;
    int m_scriptBrushFrames = 0;
    std::map<std::string, std::string> m_brushBase; // brush file -> hash of its data when the session first touched it
    void sendBrushBase(const std::string& file, char kind); // before the first stroke of mine on a file: its start hash goes to the others
    uint64_t m_scriptSleepUntil = 0;
    bool m_scriptDone = false;
    SceneEdit m_edit{m_scene}; // every change of m_scene goes through it (SceneEdit.h)
    std::string m_savedText;
    std::filesystem::file_time_type m_fileTime{};
    std::filesystem::file_time_type m_kindsTime{};
    bool m_kindsLoaded = false;
    f64 m_fileCheck = 0.0;
    bool m_externalChange = false;
    std::vector<std::string> m_warnings;

    // Selection and inspector
    u32 m_selected = 0;
    std::vector<u32> m_selection;
    std::set<u32> m_hidden, m_locked;
    struct Bookmark {
        bool set = false;
        Vec3 position; // the editor's fly camera: position, yaw, pitch (pitch up positive)
        f32 yaw = 0.0f, pitch = 0.0f;
    };
    Bookmark m_bookmarks[9];
    bool m_boxSelecting = false;
    u32 m_eulerFor = 0;
    Vec3 m_euler; // degrees, kept while the rotation is edited (no jumps from quaternion round trips)
    char m_filter[64] = {};
    char m_newField[64] = {};
    u32 m_renaming = 0;   // the object whose name is being typed in the Hierarchy
    std::string m_folderRenaming;
    char m_rename[128] = {};

    // Camera (orbit around a pivot)
    Vec3 m_pivot;
    f32 m_yaw = 0.7f, m_pitch = 0.5f, m_distance = 30.0f, m_fov = 50.0f;
    Viewport m_view;      // framebuffer pixels
    f32 m_uiX = 0, m_uiY = 0, m_uiW = 0, m_uiH = 0; // the same in ImGui coordinates
    Gizmo m_gizmo = Gizmo::Translate;
    bool m_gizmoLocal = false;
    bool m_gizmoUsing = false;
    bool m_showMarkers = true;
    std::set<std::string> m_hiddenIcons; // kind names
    // The scene tree's color tags (1..6) and favorites: this person's, in the .view file
    std::map<u32, int> m_colorTags;
    std::set<u32> m_favorites;
    std::set<std::string> m_closedFolders; // "<extension> <folder>" of the asset browser
    bool m_showGrid = true;
    bool m_alwaysSnap = false;
    f32 m_gridStep = 1.0f, m_snapMove = 0.5f, m_snapRotate = 15.0f, m_snapScale = 0.1f;
    f32 m_autosaveMinutes = 2.0f; // 0 = off
    f64 m_autosaveAt = 0.0;
    std::string m_autosavedPainted;      // the folder of the last autosave with painted files
    u64 m_autosavedPaintedVersion = 0;   // Assets::paintedVersion then: painting that hasn't changed isn't encoded again
    std::vector<std::string> m_recent;
    char m_assetFilter[64] = {};
    char m_prefabName[64] = {};
    bool m_prefabPopup = false;
    bool m_clickCandidate = false;
    bool m_rightCandidate = false; // right button went down in the view: a menu when released without orbiting or flying
    f32 m_rightX = 0, m_rightY = 0;
    Vec3 m_menuPoint{}; // ground point under the right click (Add here)
    f32 m_clickX = 0, m_clickY = 0;

    LightingModel m_lighting = LightingModel::Pbr;
    // The project's look settings on the view (ProjectLook.h). Off: the renderer's plain look. Reread when mealkit.project changes
    ProjectLook m_look;
    bool m_gameLook = true;    // View > Game look
    bool m_lensEffects = false; // View > Depth of field and motion blur
    bool m_showFog = true;     // View > Fog: the scene's fog, off to see a large scene while editing
    std::filesystem::file_time_type m_lookTime{}, m_rampTime{};
    f64 m_lookCheck = 0.0;
    void readLook();  // from the project file, with its lighting model
    void applyLook(); // to the renderer
    void applyToonRamp();
    void pollLook();
    bool m_fullDetail = false; // while a probe is baked: no LODs, nothing left out for its size or distance
    // The mesh of a model at a place as the game picks it (LOD, too small to draw); kNoMesh: not drawn. lod: the level
    MeshId modelMesh(const ModelEntry& model, Vec3 at, Vec3 scale, bool keep, u32& lod) const;
    std::vector<WaterArea> m_waters; // the scene's water boxes: their current moves the sheets inside
    std::vector<WaterSheet> m_waterSheets; // the ones with a drawn surface
    WaterSurfaces m_waterSurfaces;
    // View modes (the engine editor's: lit, wireframe, normals, LOD, overdraw, material features). The scene view only;
    // thumbnails, look dev, probe bakes and the grading capture always draw lit. A pill at the viewport's top left picks one
    DebugView m_debugView = DebugView::None;
    void drawViewMode();
    // The toolbar beside the view mode pill and the Play buttons (AppToolbar.cpp)
    void drawViewTools();
    void drawPlayButtons();
    void playPressed(); // plays in the running editor, or starts MkEditor on the project and plays when it is ready
    void stopPressed();
    void checkPlayStart();
    f64 m_playStart = -1.0; // when Play started an editor; -1: none is awaited
    f32 m_toolsRight = 0.0f;
    bool viewModeItems(); // the seven choices, as menu items (View menu and the pill); true when one was picked
    std::vector<PointLight> m_lights;
    std::vector<GiVolume> m_giVolumes;
    bool m_playAnims = true;
    // Particle effects placed in the level (AppPlacedEffects.cpp)
    bool m_playEffects = true, m_noEffectKind = false;
    bool m_effectsStill = false; // a regression shot: simulated to one moment, then held
    bool m_noParticles = false;  // a probe bake: particles stay out of the reflections, as in the game
    PlacedEffects m_effects;
    mkfx::ParticleDrawer m_particleDrawer;
    void stepEffects(f32 dt);
    void addEffectParticles(DrawList& list);
    void effectPicker(const char* id, std::string& value);
    bool m_shot = false;
    // Asset thumbnails (Assets window): models and PNGs drawn into small offscreen targets, one per frame, redrawn when the file changes
    struct Thumb {
        mkrhi::RenderTarget target{};
        bool drawn = false;
        long long fileTime = 0;
        f64 checked = -10.0;
    };
    std::map<std::string, Thumb> m_thumbs; // by asset path, or `material` field value: that material on a ball
    std::map<u32, MeshId> m_materialBalls; // by renderer material
    std::string m_thumbNext; // set by fill(), drawn by renderOffscreen()
    DrawList m_thumbList;
    FrameParams m_thumbFrame;
    LightingModel m_thumbLighting = LightingModel::Pbr;
    bool m_showThumbs = true;
    u64 thumbnail(const std::string& path); // ImGui texture id, 0 while not drawn yet
    void prepareThumbnail();
    std::vector<JointPose> m_pose; // skinned model drawing scratch
    std::vector<BoneMatrix> m_palette;
    // Sky HDRI, LUT and probes of this frame (fill() resolves them, frameParams() passes them)
    u32 m_environmentId = 0, m_lutId = 0;
    std::vector<ReflectionProbe> m_probeList;
    void reportProblem(const std::string& what); // logged once
    std::string sceneStem() const;
    void addScene(DrawList& list); // objects, point lights
    void fillScene(DrawList& list, bool highlight, bool fullDetail);
    // Probe baking and grading capture
    std::vector<u32> m_probeQueue;
    u32 m_probeFace = 0, m_probeSize = 0;
    mkrhi::RenderTarget m_probeTarget{};
    u32 m_probeTargetSize = 0;
    bool m_probeCapturePending = false;
    Image m_probeCapture;
    std::vector<f32> m_probeFaces;
    DrawList m_bakeList;
    bool m_bakeListReady = false;
    bool m_gradeRequested = false, m_gradeCapturePending = false;
    mkrhi::RenderTarget m_gradeTarget{};
    u32 m_gradeSize[2] = {};
    Image m_gradeCapture;
    void finishProbeFace();
    void finishGradingCapture();
    // Editor link
    void pollLink();
    bool linkPost(const char* path, const std::string& body);
    void drawLinkMenu();
    bool m_linkFound = false;
    mkcontract::live::Instance m_editor;
    std::string m_linkMode, m_linkScene; // editor's state: "edit"/"play", its open scene
    bool m_linkGame = false, m_linkDirty = false;
    f64 m_linkPollAt = 0.0;
    std::set<u32> m_linkDead; // editor pids that didn't answer
    char m_cutsceneName[64] = {};
    std::vector<std::string> m_modelProblems; // model files that failed (logged once)

    bool m_brushOn = false;
    int m_brush = 0; // TerrainBrush, or kBrushPaintLayer
    static constexpr int kBrushPaintLayer = 5;
    static constexpr int kBrushErode = 6, kBrushStamp = 7, kBrushHole = 8; // editor only, not TerrainBrush values
    StampShape m_stampShape = StampShape::Hill;
    f32 m_stampHeight = 2.0f;
    u64 m_erodeSeed = 1;
    ScatterLimits m_scatterLimits; // brush settings, not saved in the scene
    int m_paintLayer = 1; // splat layer the paint brush adds (0..7)
    TerrainLook terrainLook(const Entity& e) const; // the terrain object's look fields
    f32 m_brushRadius = 4.0f, m_brushStrength = 0.5f;
    bool m_scatterErase = false;
    bool m_brushStroke = false, m_brushHit = false;
    Vec3 m_brushPoint;
    u16 m_flattenTo = 0;
    u64 m_scatterSeed = 0x9E3779B97F4A7C15ull;
    struct BrushEdit { // the other state of a stroke (undo/redo swaps it with the current one)
        bool terrain = true;
        bool splat = false; // terrain: the stroke painted the splat map (path = the splat file)
        std::string path;
        Heightmap map;
        Splatmap splatMap;
        std::string path2; // the second splat map (layers 5..8), empty without one
        Splatmap splatMap2;
        std::vector<ScatterInstance> items;
    };
    std::vector<BrushEdit> m_brushEdits; // undo entries "\x01<index>" point here
    BrushEdit m_strokeBefore;
    void swapBrushEdit(BrushEdit& edit);
    bool assetOp(const Op& op, Op* inv, bool apply); // brush data of a session as Asset ops (SceneEdit::assetSink)
    f32 m_brushAcc = 0.0f; // frame time since the last stroke update (a session updates the strokes 20 times a second)

    // Status
    std::deque<std::string> m_log;
    mkkit::Notices m_notices; // the last log line, and failures until closed (bottom right of the view)
    f64 m_time = 0.0;
    f64 m_bakeStart = 0.0;     // when the running probe bake began
    int m_focusSearch = 0;     // the "Search" command: 1 the hierarchy's field, 2 the assets'
    bool m_assetsFocused = false;
    int m_assetsShown = 0, m_assetsTotal = 0; // of the open assets tab, from the last frame
    f32 m_fps = 0.0f;
    bool m_layoutDone = false;
    bool m_dirtyNow = false; // dirty() of this frame: it writes the whole scene, so the title and the status bar share it
    std::string m_animeTold; // the scene file the notice about the anime look was shown for
    bool m_blankScene = false; // "New scene" without a project: past the start screen
    mkcontract::ProjectInfo m_info; // of m_project
    mkkit::ProjectPicker m_picker;
    mkkit::AssetRename m_assetRename;
    struct AssetList {
        f64 scanned = 0.0;
        std::vector<std::string> files, folders; // of one kind, and the folders its tab shows
    };
    std::map<std::string, AssetList> m_assetLists; // by extension, read when the tab is shown
    std::string m_deleteAsset;                     // the delete dialog is about this; empty: closed
    std::vector<std::string> m_deleteFiles;
    std::vector<mkcontract::AssetUse> m_deleteUses;
    char m_folderName[256] = {};                   // the new folder dialog
    bool m_folderPopup = false;
    std::string m_folderError;
    std::map<std::string, u64> m_projectIcons; // by directory; "" the logo
    bool m_remember = false; // opened projects join the suite's recent list (not in a --frames run)
    bool m_hideUiThisFrame = false;
    Pending m_pendingAction = Pending::None;
    std::string m_pendingActionPath;
    bool m_quitConfirmed = false;
    std::string m_pending;
    std::string m_refusedDrops, m_refusedAssets; // names of dropped files, for one message
    mkkit::FileDialog m_sceneDialog, m_projectDialog, m_saveDialog;

    // ---- Measuring and capture (AppCapture.cpp, Measure.h)
    GpuHistory m_gpuHistory;
    bool m_gpuPaused = false;
    bool m_gpuSeriesOff[GpuHistory::kSeries] = {};
    u32 m_gpuSkip = 10; // frames not recorded: at the start (pipelines are built) and after a capture (its times come late)
    void recordGpuTimes();
    void drawGpuGraph(); // in the Stats window
    struct CaptureRun {
        bool active = false, turntable = false;
        u32 index = 0, count = 1, viewWidth = 0, viewHeight = 0;
        PictureSize size;
        std::string target;             // the PNG, or the turntable's folder
        Vec3 center;                    // turntable: what is circled, and from where
        Orbit orbit;
        Vec3 pivot;                     // the camera as it was
        f32 yaw = 0.0f, pitch = 0.0f, distance = 0.0f;
    } m_capture;
    bool m_showCapture = false;
    int m_captureWidth = 0, m_captureFrames = 36; // width 0: twice the view's, set when the window first shows
    u32 pictureMaxScale() const;
    const char* captureWhyNot() const; // nullptr: pictures can be taken
    void startCapture(bool turntable);
    void endCapture();
    bool prepareCapture(); // fill(): true when this frame is a picture (camera set, no selection highlight)
    void takePicture(const Image& image);
    void drawCaptureWindow();
};

} // namespace mkrender::tool
