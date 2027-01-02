// MkRender window: Look Dev and the Assets panel.
#include "AppShared.h"

#include "AssetTrash.h"
#include "Lights.h"

#include <mkkit/AssetDrag.h>

namespace mkrender::tool {
namespace {
constexpr f32 kLookFovY = 35.0f * kDeg;
} // namespace

// Weights by hand: what the game's code or a clip would set, to see each key and how they go together
void App::drawShapeKeys(const ModelEntry& model) {
    if (model.pieceCount > 0) {
        row(tr("Pieces"));
        form::slider("##pieces", &m_lookApart, 0.0f, 1.0f, trf("%u pieces", model.pieceCount).c_str());
        ImGui::SetItemTooltip("%s", tr("Pulls apart what the object breaks into"));
    }
    if (model.shapeKeys.empty() || m_lookWeights.size() != model.shapeKeys.size()) return;
    if (!ImGui::CollapsingHeader(trf("Shape keys (%zu)###shapekeys", model.shapeKeys.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
    bool moved = false;
    for (size_t i = 0; i < model.shapeKeys.size(); ++i) moved = moved || m_lookWeights[i] != model.shapeKeys[i].rest;
    ImGui::BeginDisabled(!moved);
    if (ImGui::Button(tr("Reset"))) for (size_t i = 0; i < model.shapeKeys.size(); ++i) m_lookWeights[i] = model.shapeKeys[i].rest;
    ImGui::SetItemTooltip("%s", tr("Back to the weights in the file"));
    ImGui::SameLine();
    if (ImGui::Button(tr("Copy as code"))) {
        std::string code;
        for (size_t i = 0; i < model.shapeKeys.size(); ++i)
            if (m_lookWeights[i] != model.shapeKeys[i].rest) {
                char weight[32];
                std::snprintf(weight, sizeof(weight), "%.2ff", static_cast<f64>(m_lookWeights[i]));
                code += "asset::setMorph(model.morphs, weights, \"" + model.shapeKeys[i].name + "\", " + weight + ");\n";
            }
        ImGui::SetClipboardText(code.c_str());
    }
    ImGui::SetItemTooltip("%s", tr("The lines that give a character this face in the game's view code"));
    ImGui::EndDisabled();
    const f32 line = ImGui::GetFrameHeightWithSpacing(); // a face can have more than fifty: they scroll, the picture stays in view
    if (ImGui::BeginChild("##keys", {0.0f, line * std::min(static_cast<f32>(model.shapeKeys.size()), 6.5f)})) {
        for (size_t i = 0; i < model.shapeKeys.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            row(model.shapeKeys[i].name.c_str());
            form::slider("##weight", &m_lookWeights[i], 0.0f, 1.0f, "%.2f");
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void App::drawLookDev() {
    m_lookVisible = false;
    bool* open = m_shell.dock.panel("Look Dev"); // nullptr: closed
    if (!open) return;
    // First run with a saved layout from before this window: a tab beside the inspector
    if (!ImGui::FindWindowSettingsByID(ImHashStr("###Look Dev")))
        if (ImGuiWindow* inspector = ImGui::FindWindowByID(ImHashStr("###Inspector")); inspector && inspector->DockId)
            ImGui::SetNextWindowDockID(inspector->DockId, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconLookDev, "Look Dev").c_str(), open, ImGuiWindowFlags_NoFocusOnAppearing)) {
        m_lookVisible = true;
        drawLookControls(m_lookB);
        row(tr("Turn"));
        checkbox("##turn", &m_lookSpin);
        row(tr("Zoom"));
        form::slider("##zoom", &m_lookZoom, 0.5f, 3.0f, "%.2f");
        row(tr("Flash"));
        form::slider("##flash", &m_lookFlash, 0.0f, 1.0f, "%.2f");
        row(tr("Glow"));
        form::slider("##glow", &m_lookGlow, 0.0f, 1.0f, "%.2f");
        row(tr("Dissolve"));
        form::slider("##dissolve", &m_lookDissolve, 0.0f, 1.0f, "%.2f");

        drawLookCompare();

        std::string model = m_lookModel;
        if (model.empty())
            if (const Entity* e = m_scene.find(m_selected)) model = e->model;
        if (model.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", tr("Click a model in Assets > Models, or select an object with a model."));
            ImGui::PopStyleColor();
        }
        else if (!m_lookFound) ImGui::TextDisabled("%s", trf("Cannot load %s", model.c_str()).c_str());
        else {
            ImGui::TextDisabled("%s", model.c_str());
            drawShapeKeys(m_assets.model(model));
        }

        // A square fitting the space left; dragging turns the stand and tilts the camera, the wheel zooms
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const f32 side = std::max(64.0f, std::min(avail.x, avail.y));
        const mkrhi::Texture texture = m_lookTarget ? m_renderer->renderTargetTexture(m_lookTarget) : mkrhi::Texture{};
        if (texture) ImGui::Image(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), texture))), {side, side});
        else ImGui::Dummy({side, side});
        const ImVec2 imageMin = ImGui::GetItemRectMin();
        const bool hovered = ImGui::IsItemHovered();
        const bool onDivider = drawLookSplit(imageMin, side);
        const bool overPicture = hovered && !onDivider && !m_lookDragSplit;
        if (m_pixelInspect) { // reads the right side (B); over A it reads the same place in B
            if (overPicture && ImGui::IsMouseDown(ImGuiMouseButton_Left) && texture) {
                const f32 k = static_cast<f32>(kLookSize) / side; // the image is shown at `side` points
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const f32 scale = ImGui::GetIO().DisplayFramebufferScale.x;
                samplePixel(std::clamp((mouse.x - imageMin.x) * k / scale, 0.0f, (kLookSize - 1) / scale),
                            std::clamp((mouse.y - imageMin.y) * k / scale, 0.0f, (kLookSize - 1) / scale), true);
            }
            if (m_pixelFrom == 2) drawPixelReadout(true);
        }
        if (overPicture) {
            if (!m_pixelInspect && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                const ImVec2 d = ImGui::GetIO().MouseDelta;
                m_lookYaw -= d.x * 0.01f;
                m_lookPitch = std::clamp(m_lookPitch + d.y * 0.01f, -0.3f, 1.4f);
                m_lookSpin = false;
            }
            const f32 wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f) m_lookZoom = std::clamp(m_lookZoom * (wheel > 0.0f ? 1.1f : 1.0f / 1.1f), 0.5f, 3.0f);
        }
    }
    ImGui::End();
}

void App::prepareLookDev(f64 dt) {
    m_lookPending = false;
    if (!m_lookVisible || m_shot) return;
    if (m_lookSpin) m_lookYaw += static_cast<f32>(dt) * 0.5f;
    std::string path = m_lookModel;
    if (path.empty())
        if (const Entity* e = m_scene.find(m_selected)) path = e->model;
    const ModelEntry* model = path.empty() ? nullptr : &m_assets.model(path);
    m_lookFound = model && model->ok;
    if (m_lookShown != path || (m_lookFound && m_lookWeights.size() != model->shapeKeys.size())) { // another one, or its file changed
        m_lookShown = path;
        m_lookApart = 0.0f;
        m_lookWeights.clear();
        if (m_lookFound)
            for (const ShapeKey& key : model->shapeKeys) m_lookWeights.push_back(key.rest);
    }
    // The camera distance fits the model's box, centered on the stand
    Vec3 lo{-0.5f, 0.0f, -0.5f}, hi{0.5f, 1.0f, 0.5f};
    if (m_lookFound) lo = model->boundsMin, hi = model->boundsMax;
    const Vec3 size = hi - lo;
    const f32 radius = std::max(0.5f * length(size), 0.05f);
    const Vec3 center{0.0f, 0.5f * size.y, 0.0f};
    // The reference objects stand left and right of the stand: step back to keep them in view
    const f32 plinth = std::max(size.x, size.z) * 0.6f + radius * 0.15f; // the stand: a flat box under the model's feet, turning with it
    const f32 ball = radius * 0.22f, patch = radius * 0.13f;
    const f32 beside = plinth + std::max(ball, patch * 3.0f) * 1.2f;
    const f32 reach = m_lookReferences ? std::max(radius, beside + patch * 3.0f) : radius;
    const f32 distance = reach / std::sin(kLookFovY * 0.5f) * 1.3f / m_lookZoom;
    const Vec3 eye = center + Vec3{0.0f, std::sin(m_lookPitch), -std::cos(m_lookPitch)} * distance;

    FrameParams& frame = m_lookFrame;
    frame = FrameParams{};
    frame.viewport = {0.0f, 0.0f, static_cast<f32>(kLookSize), static_cast<f32>(kLookSize)};
    frame.viewProj = lookAtLH(eye, center, {0, 1, 0}) * perspectiveReversedZ(kLookFovY, 1.0f, distance * 0.02f, distance * 4.0f);
    frame.cameraPos = eye;
    frame.cameraForward = normalize(center - eye);
    frame.time = static_cast<f32>(std::fmod(m_time, 4096.0)); // wind sway

    m_lookList.clear();
    const Quat spin = fromEuler({0.0f, m_lookYaw / kDeg, 0.0f});
    InstanceData stand;
    stand.position = {0.0f, -radius * 0.05f, 0.0f};
    stand.color = rgba(150, 154, 166);
    stand.rotation = spin;
    stand.scale = {plinth * 2.0f, radius * 0.1f, plinth * 2.0f};
    m_lookList.add(m_assets.box(), stand);
    if (m_lookFound) {
        const Vec3 base{-(lo.x + hi.x) * 0.5f, -lo.y, -(lo.z + hi.z) * 0.5f}; // the box's bottom center onto the stand
        InstanceData inst;
        inst.position = rotate(spin, base);
        inst.rotation = spin;
        inst.flags = instanceDissolve(instanceFlash(instanceGlow(0, m_lookGlow), m_lookFlash), m_lookDissolve);
        m_lookOffsets.clear();
        if (m_lookApart > 0.0f && model->pieces != kNoMesh) {
            const Vec3 middle = (lo + hi) * 0.5f;
            for (const Vec3& c : model->pieceCenters) m_lookOffsets.push_back({(c - middle) * m_lookApart, {}});
            m_lookList.addSkinned(model->pieces, inst, nullptr, 0, nullptr, m_lookOffsets.data(), static_cast<u32>(m_lookOffsets.size()));
        } else if (model->movable != kNoMesh) {
            m_lookOffsets.resize(model->movedVertices);
            for (size_t i = 0; i < model->shapeKeys.size(); ++i)
                for (const ShapeKey::Move& move : model->shapeKeys[i].moves) {
                    if (m_lookWeights[i] == 0.0f) break;
                    m_lookOffsets[move.vertex].position += move.position * m_lookWeights[i];
                    m_lookOffsets[move.vertex].normal += move.normal * m_lookWeights[i];
                }
            m_palette.clear();
            if (model->skinned()) {
                restPose(model->skeleton, m_pose);
                skinPalette(model->skeleton, m_pose, m_palette);
            }
            m_lookList.addSkinned(model->movable, inst, m_palette.data(), static_cast<u32>(m_palette.size()), nullptr, m_lookOffsets.data(), model->movedVertices);
        } else if (model->skinned()) {
            restPose(model->skeleton, m_pose);
            skinPalette(model->skeleton, m_pose, m_palette);
            m_lookList.addSkinned(model->mesh, inst, m_palette.data(), static_cast<u32>(m_palette.size()));
        } else {
            m_lookList.add(model->mesh, inst);
        }
    }
    if (m_lookReferences) { // they don't turn with the stand
        createLookReferences();
        const auto put = [this](MeshId mesh, Vec3 position, f32 scale) {
            InstanceData inst;
            inst.position = position;
            inst.scale = {scale, scale, scale};
            m_lookList.add(mesh, inst);
        };
        put(m_greyBall, {-beside, ball, 0.0f}, ball);
        put(m_chromeBall, {beside, ball, 0.0f}, ball);
        put(m_colorChart, {-beside, ball * 2.0f + patch * 3.0f, 0.0f}, patch);
    }
    if (m_lookCompare && (!m_lookHoldA || m_lookDrawA)) {
        m_lookFrameA = frame;
        lightLook(m_lookA, m_lookFrameA, m_lookLightingA);
        m_lookDrawA = true;
    }
    lightLook(m_lookB, frame, m_lookDrawLighting);
    m_lookPending = true;
}

// ---------------------------------------------------------------- Assets window

bool App::toonModel(const std::string& path) {
    if (path.empty()) return false;
    const ModelEntry& m = m_assets.model(path);
    return m.ok && std::any_of(m.materialData.begin(), m.materialData.end(), [](const MaterialData& d) { return (d.features & kMaterialToon) != 0; });
}

void App::lookForToon(const std::vector<std::string>& models) {
    if (m_scene.environment.postValue("toneMapping") == "false") return;
    if (std::none_of(models.begin(), models.end(), [&](const std::string& path) { return toonModel(path); })) return;
    // Only a scene that isn't a file yet, with nothing of its own in it: no light set, no other model
    const size_t withModel = static_cast<size_t>(std::count_if(m_scene.entities.begin(), m_scene.entities.end(), [](const Entity& e) { return !e.model.empty(); }));
    const size_t placed = static_cast<size_t>(std::count_if(models.begin(), models.end(), [](const std::string& path) { return !path.empty(); }));
    if (m_path.empty() && !m_coedit.joined() && withModel == placed && environmentLines(m_scene.environment) == environmentLines(Environment{})) {
        Environment env = m_scene.environment;
        setAnimeLook(env);
        m_edit.update(m_scene.environment, env); // the same undo step as the model
        say(trn("Toon model: this new scene has the anime look now (Environment window)"));
    } else if (m_path.empty() || m_animeTold != m_path) {
        m_animeTold = m_path;
        say(trn("Toon model: for its painted colors, press Anime look in the Environment window"));
    }
}

void App::placeAsset(const std::string& path, Vec3 at) {
    const std::string ext = lower(utf8Of(pathOf(path).extension()));
    if (ext == ".scene") {
        if (!canPlaceScene(path)) return;
    }
    if (ext == ".prefab" || ext == ".scene") { // a placed scene is an instance like a prefab's, under one group
        const Scene* found = m_prefabs.get(path);
        if (!found) {
            say(trn("Cannot place %s: %s"), path.c_str(), m_prefabs.error(path).c_str());
            return;
        }
        const Scene prefab = *found;
        Scene placed; // the copies with their new ids, then created one by one
        placed.nextId = m_scene.nextId;
        const std::vector<u32> ids = m_edit.reserveIds(prefab.entities.size());
        if (std::find(ids.begin(), ids.end(), 0u) != ids.end()) {
            coeditNotice("No free object ids from the host yet: try again in a moment");
            return;
        }
        const std::vector<u32> roots = placePrefab(placed, prefab, {at, {}, {1, 1, 1}}, ids, path);
        createGroup(placed.entities);
        m_selection = roots;
        m_selected = roots.empty() ? 0 : roots.back();
        if (ext == ".scene") say(trn("Placed scene %s (%u objects)"), path.c_str(), static_cast<unsigned>(prefab.entities.size() - 1));
        else say(trn("Placed prefab %s (%u objects)"), path.c_str(), static_cast<unsigned>(prefab.entities.size()));
        std::vector<std::string> models;
        for (const Entity& e : prefab.entities) models.push_back(e.model);
        lookForToon(models);
        return;
    }
    const std::string name = utf8Of(pathOf(path).stem());
    if (ext == ".png") {
        Entity e = makeEntity(kKindSprite);
        e.name = name;
        e.setField("image", path);
        e.color = 0xFFFFFFFF;
        e.position = at;
        addEntity(std::move(e));
        return;
    }
    if (ext == ".glb" || ext == ".gltf" || ext == ".vrm") {
        Entity e = makeEntity(kKindDecoration);
        e.name = name;
        e.model = path;
        e.color = 0xFFFFFFFF;
        e.position = at;
        const ModelEntry& m = m_assets.model(path);
        if (m.ok) e.position.y -= m.boundsMin.y; // stand on the point
        addEntity(std::move(e));
        lookForToon({path});
    }
}

void App::findUses(const std::string& path) {
    m_selection.clear();
    for (const Entity& e : m_scene.entities) {
        bool used = e.model == path || e.prefab.file == path;
        for (const auto& [key, value] : e.fields) used |= value == path || materialFile(value) == path;
        if (used) m_selection.push_back(e.id);
    }
    m_selected = m_selection.empty() ? 0 : m_selection.back();
    if (m_scene.environment.hdri == path || m_scene.environment.postValue("lut") == path) say(trn("%s: used by the scene environment"), path.c_str());
    say(trn("%s: %u objects in this scene use it (selected)"), path.c_str(), static_cast<unsigned>(m_selection.size()));
}

void App::drawAssetRename() {
    using Kind = mkkit::AssetRename::Result::Kind;
    if (m_assetRename.isOpen() && coeditBlocks("Renaming an asset")) m_assetRename = {}; // the others have the old files
    const auto result = m_assetRename.draw(m_dirtyNow, iconFont);
    if (result.kind == Kind::Renamed) {
        takeImportsAlong(result.done.moves);
        assetsRenamed(result.done);
        post(mkkit::AssetRename::sentence(result.done), mkkit::AssetRename::sentence(result.done)); // the last one is shown
    } else if (result.kind == Kind::Open) {
        std::string error;
        if (result.use.file.ends_with(".scene")) guarded(Pending::OpenPath, mkcontract::joinPath(m_project, result.use.file));
        else if (!mkkit::openFile(m_project, result.use.file, error)) say(trn("Cannot open %s: %s"), result.use.file.c_str(), error.c_str());
    }
}

void App::undoAssetRename() {
    mkcontract::AssetRename done;
    std::string notice;
    const bool ok = mkkit::AssetRename::undo(m_project, done, notice);
    if (ok) {
        takeImportsAlong(done.moves); // done is the way back: its moves lead to the old names
        assetsRenamed(done);
    }
    post(notice, notice);
}

void App::assetsRenamed(const mkcontract::AssetRename& done) {
    const std::string open = "assets/" + m_assets.relative(m_path);
    const bool changed = std::any_of(done.changes.begin(), done.changes.end(), [&](const auto& c) { return c.file == open; });
    const auto moved = std::find_if(done.moves.begin(), done.moves.end(), [&](const auto& m) { return m.from == open; });
    if (moved != done.moves.end()) m_path = mkcontract::joinPath(m_project, moved->to);
    // The open material instance follows its file (nothing is unsaved: a rename waits for that)
    std::string instance;
    for (const auto& m : done.moves)
        if (!m_matPath.empty() && m.from == "assets/" + m_matPath) instance = m.to.substr(std::string_view("assets/").size());
    const bool instanceChanged = std::any_of(done.changes.begin(), done.changes.end(), [&](const auto& c) { return c.file == "assets/" + m_matPath; });
    const bool reopen = !m_matPath.empty() && m_showMatInstance && (!instance.empty() || instanceChanged);
    if (instance.empty()) instance = m_matPath;
    if (!instance.empty() && (reopen || instanceChanged)) closeMaterialInstance();
    assetFilesChanged();
    if (reopen) openMaterialInstance(instance);
    if (changed || moved != done.moves.end()) reloadFromDisk();
}

void App::assetFilesChanged() {
    m_assets.reloadAll();
    m_assets.rescan();
    m_assetLists.clear();
    m_modelProblems.clear();
    m_imports.clear();
    m_importUndo.clear();
    m_prefabs.clear();
    m_prefabTimes.clear();
    m_prefabCheck = 0.0;
    std::error_code ec;
    if (!m_lookModel.empty() && !std::filesystem::exists(pathOf(m_assets.resolve(m_lookModel)), ec)) m_lookModel.clear();
}

void App::openNewFolder(const std::string& parent) {
    std::snprintf(m_folderName, sizeof(m_folderName), "%s/", parent.c_str());
    m_folderError.clear();
    m_folderPopup = true;
}

void App::openAssetDelete(const std::string& asset) {
    if (coeditBlocks("Deleting an asset")) return;
    m_deleteAsset = asset;
    m_deleteFiles = assettrash::filesOf(m_project, asset);
    m_deleteUses = assettrash::uses(m_project, asset);
}

void App::moveAsset(const std::string& asset, const std::string& folder) {
    const std::string to = folder + "/" + utf8Of(pathOf(asset).filename());
    if (to == asset || coeditBlocks("Moving an asset")) return;
    if (m_dirtyNow) {
        say(trn("Save your changes first: moving changes files"));
        return;
    }
    const mkcontract::AssetRename plan = mkcontract::planRename(m_project, asset, to);
    std::string error = plan.error;
    if (error.empty() && !plan.left().empty()) error = tr("some places that name it can't be changed here (see Rename or move)");
    if (error.empty()) error = mkcontract::applyRename(plan);
    if (!error.empty()) {
        say(trn("Cannot move %s: %s"), asset.c_str(), error.c_str());
        return;
    }
    takeImportsAlong(plan.moves);
    assetsRenamed(plan);
    post(mkkit::AssetRename::sentence(plan), mkkit::AssetRename::sentence(plan));
}

void App::undoAssetDelete() {
    if (coeditBlocks("Bringing back an asset")) return;
    std::string asset;
    const std::string error = assettrash::restore(m_project, &asset);
    if (!error.empty()) {
        say(trn("Cannot bring back %s: %s"), asset.c_str(), tr(error.c_str()));
        return;
    }
    assetFilesChanged();
    say(trn("Brought back %s"), asset.c_str());
}

void App::drawAssetDialogs() {
    drawImportDialog();
    if (m_folderPopup) {
        ImGui::OpenPopup("###newfolder");
        m_folderPopup = false;
    }
    if (ImGui::BeginPopupModal((std::string(tr("New folder")) + "###newfolder").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(tr("Path under assets"));
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24.0f);
        const bool enter = ImGui::InputText("##folder", m_folderName, sizeof(m_folderName), ImGuiInputTextFlags_EnterReturnsTrue);
        if (!m_folderError.empty()) ImGui::TextColored(mkkit::danger(), "%s", tr(m_folderError.c_str()));
        if (mkkit::actionButton(kIconAdd, tr("Create"), {.primary = true, .iconFont = iconFont}) || enter) {
            m_folderError = assettrash::createFolder(m_project, m_folderName);
            if (m_folderError.empty()) {
                m_assetLists.clear();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (m_deleteAsset.empty()) return;
    const std::string title = std::string(tr("Delete asset")) + "###deleteasset";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const f32 width = std::min(ImGui::GetFontSize() * 44.0f, vp->WorkSize.x * 0.9f);
    ImGui::Dummy({width, 0.0f});
    ImGui::TextUnformatted(m_deleteAsset.c_str());
    if (m_deleteFiles.size() != 1 || m_deleteFiles.front() != m_deleteAsset) ImGui::TextDisabled(tr("Files in this folder: %zu"), m_deleteFiles.size());

    using Kind = mkcontract::AssetUse::Kind;
    const size_t used = static_cast<size_t>(std::count_if(m_deleteUses.begin(), m_deleteUses.end(), [](const auto& u) { return u.kind == Kind::Path || u.kind == Kind::Name; }));
    ImGui::Spacing();
    if (used) ImGui::TextColored(mkkit::warning(), tr("Places that name it, which would lead nowhere: %zu"), used);
    else ImGui::TextDisabled("%s", tr("No other file of the project names it."));
    if (!m_deleteUses.empty()) {
        const f32 rows = std::min(static_cast<f32>(m_deleteUses.size()), 14.0f);
        ImGui::BeginChild("##uses", {width, rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y * 2.0f}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        for (const mkcontract::AssetUse& u : m_deleteUses) {
            const bool counts = u.kind == Kind::Path || u.kind == Kind::Name;
            const std::string place = u.line > 0 ? u.file + ":" + std::to_string(u.line) : u.file;
            if (counts) ImGui::TextUnformatted(place.c_str());
            else ImGui::TextDisabled("%s%s", u.kind == Kind::Maybe ? "? " : "", place.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s", u.text.c_str());
        }
        ImGui::EndChild();
    }

    const std::string open = m_path.empty() ? std::string() : m_assets.relative(m_path);
    const bool holdsOpen = open == m_deleteAsset || open.rfind(m_deleteAsset + "/", 0) == 0;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextDisabled("%s", tr("It moves to build/trash in the project. Edit > Undo asset delete brings it back."));
    if (holdsOpen) ImGui::TextColored(mkkit::warning(), "%s", tr("The open scene can't be deleted: open another one first."));
    else if (m_dirtyNow) ImGui::TextColored(mkkit::warning(), "%s", tr("Save your changes first: the list is read from the files."));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    bool close = false;
    ImGui::BeginDisabled(holdsOpen || m_dirtyNow || m_coedit.active());
    if (mkkit::actionButton(kIconDelete, used ? tr("Delete anyway") : tr("Delete"), {.iconFont = iconFont})) {
        const std::string error = assettrash::remove(m_project, m_deleteAsset);
        if (error.empty()) {
            assetFilesChanged();
            say(trn("Deleted %s (Edit > Undo asset delete brings it back)"), m_deleteAsset.c_str());
        } else say(trn("Cannot delete %s: %s"), m_deleteAsset.c_str(), tr(error.c_str()));
        close = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont}) || mkkit::cancelPressed()) close = true;
    if (close) {
        m_deleteAsset.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void App::drawAssets() {
    if (m_prefabPopup) {
        ImGui::OpenPopup("###saveprefab");
        m_prefabPopup = false;
        if (!m_prefabName[0]) {
            const Entity* e = m_scene.find(m_selected);
            std::snprintf(m_prefabName, sizeof(m_prefabName), "%s", e ? e->name.c_str() : "prefab");
        }
    }
    if (ImGui::BeginPopupModal((std::string(tr("Save prefab")) + "###saveprefab").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text(tr("Saves the %zu selected objects (with their children) to assets/prefabs/<name>.prefab"), selectedRoots().size());
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText(tr("Name"), m_prefabName, sizeof(m_prefabName), ImGuiInputTextFlags_EnterReturnsTrue);
        checkbox(tr("Link the selection to it"), &m_linkSaved);
        ImGui::SetItemTooltip("%s", tr("The selected objects become the prefab's first instance. A selection that is an instance itself makes a variant of its prefab"));
        const bool valid = m_prefabName[0] && !std::strpbrk(m_prefabName, "\\/:*?\"<>|");
        ImGui::BeginDisabled(!valid);
        if (mkkit::actionButton(kIconSave, tr("Save"), {.primary = true, .iconFont = iconFont}) || (enter && valid)) {
            savePrefab(m_prefabName);
            savePrefs();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (mkkit::actionButton(kIconCancel, tr("Cancel"), {.iconFont = iconFont})) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    m_assetsFocused = false;
    m_folderRects.clear();
    bool* open = m_shell.dock.panel("Assets"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconFolder, "Assets").c_str(), open)) {
        m_assetsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (m_assets.assetsDir().empty()) {
            mkkit::emptyState(tr("Open a project to see its assets."), [&] {
                if (actionButton(kIconOpenProject, tr("Open project"), true)) openProjectDialog();
            });
        } else {
            if (iconButton(kIconAdd, tr("Import assets..."), tr("Copies models, pictures and prefabs from elsewhere into the project; dropping files on the window does the same"))) openImportDialog();
            ImGui::SameLine();
            if (iconButton(kIconImage, tr("Pictures"), tr("Shows a picture of each asset in the list"), m_showThumbs)) m_showThumbs = !m_showThumbs, savePrefs();
            ImGui::SameLine();
            mkkit::searchField("##assetfilter", tr("Search assets"), m_assetFilter, sizeof(m_assetFilter),
                               {.shown = m_assetsShown, .total = m_assetsTotal, .focus = m_focusSearch == 2});
            if (m_focusSearch == 2) m_focusSearch = 0;
            const std::string filter = lower(m_assetFilter);
            if (ImGui::BeginTabBar("assetTabs")) {
                const auto list = [&](const char* tab, const char* ext, const char* hint) {
                    const bool shown = ImGui::BeginTabItem(tab);
                    ImGui::SetItemTooltip("%s", hint);
                    if (!shown) return;
                    // Scanned when the tab is shown, at most every 2 seconds
                    auto& [scanned, files, dirs] = m_assetLists[ext];
                    // The folder of this tab's kind; images have the folders no other tab has
                    const std::string kind = ext, home = kind == ".glb" ? "models" : kind == ".prefab" ? "prefabs" : kind == ".scene" ? "scenes" : "textures";
                    if (scanned == 0.0 || m_time - scanned > 2.0) {
                        scanned = m_time;
                        m_assets.rescan(); // the object panel's model list follows too
                        files = kind == ".glb" ? m_assets.modelFiles() : m_assets.files(ext);
                        const std::vector<std::string> empty = assettrash::emptyFolders(m_project);
                        dirs.clear();
                        for (const std::string& d : assettrash::folders(m_project)) {
                            const std::string top = d.substr(0, d.find('/'));
                            const bool mine = kind == ".png" ? top != "models" && top != "prefabs" && top != "scenes" : top == home;
                            const bool holds = std::any_of(files.begin(), files.end(), [&](const std::string& f) { return f.rfind(d + "/", 0) == 0; });
                            if (holds || (mine && std::binary_search(empty.begin(), empty.end(), d))) dirs.push_back(d);
                        }
                    }
                    const bool models = std::string(ext) == ".glb";
                    const bool grid = m_showThumbs &&(std::string(ext) == ".glb" || std::string(ext) == ".png");
                    const f32 cell = ImGui::GetFontSize() * 5.0f, textHeight = ImGui::GetTextLineHeight();
                    if (ImGui::BeginChild("files")) {
                        m_assetsTotal = static_cast<int>(files.size());
                        m_assetsShown = static_cast<int>(std::count_if(files.begin(), files.end(), [&](const std::string& f) {
                            return filter.empty() || lower(f).find(filter) != std::string::npos;
                        }));
                        if (m_assetsShown == 0 && !files.empty()) mkkit::noMatches();
                        // Grouped by folder, each one collapsible; a search shows one flat list with whole paths
                        std::map<std::string, std::vector<const std::string*>> folders;
                        for (const std::string& f : files)
                            if (filter.empty() || lower(f).find(filter) != std::string::npos)
                                folders[filter.empty() ? utf8Of(pathOf(f).parent_path()) : std::string()].push_back(&f);
                        if (filter.empty())
                            for (const std::string& d : dirs) folders[d];
                        const bool headers = folders.size() > 1 || (!folders.empty() && !folders.begin()->first.empty());
                        std::pair<std::string, std::string> dropped; // asset, folder: moved after the list is drawn
                        const auto item = [&](const std::string& f) {
                            ImGui::PushID(f.c_str());
                            if (grid) { // picture, then the file name cut to the cell
                                const ImVec2 at = ImGui::GetCursorScreenPos();
                                ImGui::Selectable("##cell", models && f == m_lookModel, ImGuiSelectableFlags_AllowDoubleClick, {cell, cell + textHeight});
                                ImDrawList* draw = ImGui::GetWindowDrawList();
                                if (const u64 picture = thumbnail(f))
                                    draw->AddImage(ImTextureRef(static_cast<ImTextureID>(picture)), at, {at.x + cell, at.y + cell});
                                else
                                    draw->AddRectFilled(at, {at.x + cell, at.y + cell}, ImGui::GetColorU32(ImGuiCol_FrameBg));
                                const std::string name = utf8Of(pathOf(f).filename());
                                draw->PushClipRect({at.x, at.y + cell}, {at.x + cell, at.y + cell + textHeight}, true);
                                draw->AddText({at.x, at.y + cell}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
                                draw->PopClipRect();
                                ImGui::SetItemTooltip("%s", f.c_str());
                            } else {
                                ImGui::Selectable(headers ? utf8Of(pathOf(f).filename()).c_str() : f.c_str(), models && f == m_lookModel, ImGuiSelectableFlags_AllowDoubleClick);
                                if (headers) ImGui::SetItemTooltip("%s", f.c_str());
                            }
                            if (models && ImGui::IsItemClicked()) m_lookModel = f; // Look Dev shows it
                            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                                if (kind == ".scene") openPlacedScene(f);
                                else placeAsset(f, m_pivot);
                            }
                            if (ImGui::BeginDragDropSource()) {
                                ImGui::SetDragDropPayload(kDragAsset, f.data(), f.size());
                                mkkit::offerAssets(m_project, {f});
                                ImGui::Text(tr("Place %s"), f.c_str());
                                ImGui::EndDragDropSource();
                            }
                            if (ImGui::BeginPopupContextItem("assetctx")) {
                                if (kind == ".scene" && menuItem(kIconOpenFile, tr("Open scene"))) openPlacedScene(f);
                                if (menuItem(kIconAdd, tr("Place at the view center"))) placeAsset(f, m_pivot);
                                if (kind == ".scene" && menuItem(kIconAdd, tr("Place at the origin (both scenes line up)"))) placeAsset(f, {});
                                if ((kind == ".glb" || kind == ".prefab") && menuItem(kIconRefresh, tr("Replace the selection with this"), nullptr, false, m_selected != 0)) replaceSelected(f);
                                if (models && !m_project.empty() && menuItem(kIconModel, tr("Set up as a character..."))) openCharacter(f);
                                if (menuItem(kIconFrame, tr("Find uses in this scene"))) findUses(f);
                                if (menuItem(kIconCopy, tr("Copy path"))) ImGui::SetClipboardText(f.c_str());
                                ImGui::Separator();
                                if (kind == ".png") drawTextureSizeMenu(f);
                                m_assetRename.menuItems(m_project, f, iconFont);
                                if (menuItem(kIconDelete, tr("Delete..."))) openAssetDelete(f);
                                ImGui::EndPopup();
                            }
                            ImGui::PopID();
                            if (grid && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + cell < ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x)
                                ImGui::SameLine();
                        };
                        for (const auto& [folder, inside] : folders) {
                            const std::string key = std::string(ext) + " " + folder;
                            if (headers) {
                                const bool wasOpen = !m_closedFolders.count(key);
                                ImGui::SetNextItemOpen(wasOpen);
                                const bool open = ImGui::TreeNodeEx(std::string(folder.empty() ? tr("(top)") : folder.c_str()).append("##" + key).c_str(),
                                                                    ImGuiTreeNodeFlags_SpanAvailWidth);
                                if (!folder.empty()) { // files dropped from outside land in the folder they are let go on
                                    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
                                    m_folderRects.push_back({{lo.x, lo.y, hi.x, hi.y}, folder});
                                }
                                if (open != wasOpen) {
                                    if (open) m_closedFolders.erase(key);
                                    else m_closedFolders.insert(key);
                                    savePrefs();
                                }
                                if (!folder.empty() && ImGui::BeginDragDropTarget()) { // an asset dropped here moves into the folder
                                    if (const ImGuiPayload* drop = ImGui::AcceptDragDropPayload(kDragAsset))
                                        dropped = {std::string(static_cast<const char*>(drop->Data), static_cast<size_t>(drop->DataSize)), folder};
                                    ImGui::EndDragDropTarget();
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (menuItem(kIconAdd, tr("New folder..."))) openNewFolder(folder.empty() ? home : folder);
                                    if (!folder.empty()) {
                                        m_assetRename.menuItems(m_project, folder, iconFont);
                                        if (menuItem(kIconDelete, tr("Delete..."))) openAssetDelete(folder);
                                    }
                                    ImGui::EndPopup();
                                }
                                if (!open) continue;
                            }
                            for (const std::string* f : inside) item(*f);
                            if (grid) ImGui::NewLine(); // the next folder starts on its own row
                            if (headers) ImGui::TreePop();
                        }
                        if (ImGui::BeginPopupContextWindow("folderctx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
                            if (menuItem(kIconAdd, tr("New folder..."))) openNewFolder(home);
                            ImGui::EndPopup();
                        }
                        if (!dropped.first.empty()) moveAsset(dropped.first, dropped.second); // clears the lists: nothing reads them after
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                };
                list(tr("Models"), ".glb", tr("Drag into the view to place, double-click places at the view center"));
                list(tr("Prefabs"), ".prefab", tr("Placed objects stay linked: they follow the prefab except where you change them (Edit > Save selection as prefab makes one)"));
                list(tr("Images"), ".png", tr("Placed as sprites"));
                list(tr("Scenes"), ".scene", tr("Double-click opens. Drag into the view to place a scene in this one: it stays linked and follows its file"));
                ImGui::EndTabBar();
            }
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
