// MkRender window: a model's import settings and collision shape (ImportSettings.h), in the Inspector.
#include "AppShared.h"

#include "CollisionShape.h"

namespace mkrender::tool {

namespace {
// The model is loaded the same way with both: what else differs (collision, attach points, effects) is read where it is used
bool loadsSame(const ImportSettings& a, const ImportSettings& b) {
    return a.scale == b.scale && a.lods == b.lods && a.textureSize == b.textureSize && a.animations == b.animations && a.bones == b.bones && a.materials == b.materials;
}
} // namespace

App::ImportView& App::importOf(const std::string& model) {
    ImportView& view = m_imports[model];
    if (view.checked != 0.0 && m_time - view.checked < 1.0) return view;
    view.checked = std::max(m_time, 1.0e-6);
    std::error_code ec;
    const std::string file = m_assets.resolve(model);
    auto time = std::filesystem::last_write_time(pathOf(file + kImportSuffix), ec);
    if (ec) time = {};
    if (time == view.time && (time != std::filesystem::file_time_type{} || view.text.empty())) return view;
    view.time = time; // written by hand or another program meanwhile, or gone
    const ImportSettings before = view.settings;
    const bool first = !view.read;
    view.text = readImportText(file);
    view.settings = parseImport(view.text);
    view.read = true;
    // Changed since it was last looked at: the loaded model is of the old settings
    if (!first && !loadsSame(before, view.settings))
        m_reimport.insert(model);
    return view;
}

void App::saveImport(const std::string& model) {
    ImportView& view = importOf(model);
    const std::string text = importText(view.settings), file = m_assets.resolve(model);
    if (text == view.text) return;
    if (!writeImportText(file, text)) {
        say(trn("Cannot write %s"), (model + kImportSuffix).c_str());
        view.settings = parseImport(view.text);
        return;
    }
    m_importUndo.emplace_back(model, view.text);
    const ImportSettings before = parseImport(view.text);
    if (!loadsSame(before, view.settings))
        m_reimport.insert(model);
    view.text = text;
    std::error_code ec;
    view.time = std::filesystem::last_write_time(pathOf(file + kImportSuffix), ec);
    if (ec) view.time = {};
}

void App::undoImport(const std::string& model) {
    if (m_importUndo.empty() || m_importUndo.back().first != model) return;
    if (!writeImportText(m_assets.resolve(model), m_importUndo.back().second)) {
        say(trn("Cannot write %s"), (model + kImportSuffix).c_str());
        return;
    }
    if (!loadsSame(importOf(model).settings, parseImport(m_importUndo.back().second))) m_reimport.insert(model);
    m_importUndo.pop_back();
    m_imports[model] = {};
}

void App::applyImportChanges() {
    if (m_modelLanguage != language()) { // what files say about themselves is put in words as they load
        if (!m_modelLanguage.empty()) m_reimportAll = true, m_modelProblems.clear();
        m_modelLanguage = language();
    }
    if (m_reimportAll) m_assets.reloadModels();
    else
        for (const std::string& model : m_reimport) {
            m_assets.reload(model);
            if (const auto t = m_thumbs.find(model); t != m_thumbs.end()) t->second.drawn = false;
        }
    m_reimport.clear();
    m_reimportAll = false;
}

namespace {

constexpr u32 kTextureSizes[] = {0, 4096, 2048, 1024, 512, 256};

// The choices of a texture size limit; true when another was picked
bool textureSizeChoices(u32& size) {
    bool picked = false;
    for (const u32 choice : kTextureSizes) {
        const std::string label = choice ? std::to_string(choice) : std::string(tr("As in the file"));
        if (ImGui::Selectable(label.c_str(), size == choice) && size != choice) size = choice, picked = true;
    }
    return picked;
}

} // namespace

void App::drawModelImport(const std::string& model, const ModelEntry& entry) {
    ImportView& view = importOf(model);
    ImportSettings& s = view.settings;
    ImGui::PushID("import");
    ImGui::PushID(model.c_str());
    ImGui::BeginDisabled(m_coedit.active()); // the others don't get the file
    bool save = false;
    row(tr("Import scale"));
    f32 scale = m_importScaleFor == model ? m_importScale : s.scale;
    ImGui::DragFloat("##scale", &scale, 0.01f, 0.001f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("%s", tr("Multiplies the size of the model everywhere it is used. Saved next to the model"));
    if (ImGui::IsItemActive()) m_importScaleFor = model, m_importScale = scale; // applied when the drag ends
    if (ImGui::IsItemDeactivatedAfterEdit() && scale != s.scale) {
        const f32 by = scale / s.scale; // shapes placed by hand keep fitting
        for (ImportShape& p : s.shapes) p.center = p.center * by, p.size = p.size * by, p.radius *= by, p.height *= by;
        s.scale = scale;
        save = true;
    }
    if (!ImGui::IsItemActive() && m_importScaleFor == model) m_importScaleFor.clear();
    if (!entry.skinned()) {
        bool lods = s.lods;
        row(tr("Far-away versions"));
        if (checkbox("##lods", &lods)) s.lods = lods, save = true;
        ImGui::SetItemTooltip("%s", tr("Simpler versions of the model, drawn when it is small on screen"));
    }
    row(tr("Texture size"));
    if (ImGui::BeginCombo("##texturesize", s.textureSize ? std::to_string(s.textureSize).c_str() : tr("As in the file"))) {
        save = textureSizeChoices(s.textureSize) || save;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("Larger textures of this model are used at this size: less memory"));
    if (entry.skinned()) {
        row(tr("Animation files"));
        std::string add;
        if (ImGui::BeginCombo("##animations", tr("Add a file..."), ImGuiComboFlags_HeightLarge)) {
            static char search[64];
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
            bool any = false;
            for (const std::string& file : m_assets.modelFiles()) {
                if (file == model || std::find(s.animations.begin(), s.animations.end(), file) != s.animations.end()) continue;
                const u32 clips = m_assets.clipCount(file);
                if (!clips) continue; // nothing to add from it
                any = true;
                if (lower(file).find(lower(search)) == std::string::npos) continue;
                if (ImGui::Selectable(file.c_str())) add = file;
                ImGui::SameLine();
                ImGui::TextDisabled("%s", trf("%d clips", static_cast<int>(clips)).c_str());
            }
            if (!any) ImGui::TextDisabled("%s", tr("No other model file here has animations. Drop a .glb with animations on the window to add one."));
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", tr("The model also plays the animations of these files. They are fitted to its skeleton when it is another human's (see Bones in the Animation window)"));
        dropAsset(add, {".glb", ".gltf", ".vrm"});
        if (!add.empty() && add != model && std::find(s.animations.begin(), s.animations.end(), add) == s.animations.end()) s.animations.push_back(add), save = true;
        for (size_t i = 0; i < s.animations.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            row("");
            ImGui::BeginGroup(); // what is said about the file stands under its name
            if (ImGui::SmallButton(tr("Remove"))) {
                s.animations.erase(s.animations.begin() + static_cast<std::ptrdiff_t>(i));
                save = true;
                ImGui::EndGroup();
                ImGui::PopID();
                break;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(s.animations[i].c_str());
            // What came of it: taken clips and fitting bones, and why when there are none
            const auto from = std::find_if(entry.clipFiles.begin(), entry.clipFiles.end(), [&](const ModelEntry::ClipFile& f) { return f.file == s.animations[i]; });
            if (from != entry.clipFiles.end()) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, from->clips ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) : mkkit::warning());
                if (from->clips) ImGui::TextUnformatted(trf("%d clips, %d bones matched", static_cast<int>(from->clips), static_cast<int>(from->bones)).c_str());
                else if (from->bones) ImGui::TextUnformatted(trf("No clips taken, %d bones matched", static_cast<int>(from->bones)).c_str());
                else ImGui::TextUnformatted(tr("Nothing taken from this file"));
                ImGui::PopStyleColor();
                ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
                for (const std::string& problem : from->problems) ImGui::TextUnformatted(problem.c_str());
                ImGui::PopStyleColor();
                if (!from->taken.empty()) ImGui::TextDisabled("%s", trf("Left out, the model has its own: %s", from->taken.c_str()).c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::EndGroup();
            ImGui::PopID();
        }
    }
    drawMaterialLines(model, entry);
    ImGui::EndDisabled();
    if (save) saveImport(model);
    ImGui::PopID();
    ImGui::PopID();
}

void App::setMaterialLine(const std::string& model, const std::string& name, const std::string& file) {
    auto& lines = importOf(model).settings.materials;
    std::erase_if(lines, [&](const auto& l) { return l.first == name; });
    if (!file.empty()) lines.emplace_back(name, file);
    saveImport(model);
}

// Each material of the model and the .material file it is drawn with: an avatar's face gets its shadow picture, the rest stays
void App::drawMaterialLines(const std::string& model, const ModelEntry& entry) {
    if (std::all_of(entry.materialNames.begin(), entry.materialNames.end(), [](const std::string& n) { return n.empty(); })) return;
    const auto lines = importOf(model).settings.materials; // a copy: a choice changes them
    if (!lines.empty()) ImGui::SetNextItemOpen(true, ImGuiCond_FirstUseEver);
    const bool open = ImGui::TreeNodeEx("##materiallines", ImGuiTreeNodeFlags_SpanAvailWidth, lines.empty() ? "%s" : "%s (%zu)", tr("Single materials"), lines.size());
    ImGui::SetItemTooltip("%s", tr("Changes one material of the model and leaves the others: a face shadow picture for the face alone. Saved next to the model, for every object that uses it"));
    if (!open) return;
    std::set<std::string> shown; // a name two materials share means the first
    for (const std::string& name : entry.materialNames) {
        if (name.empty() || !shown.insert(name).second) continue;
        ImGui::PushID(name.c_str());
        const auto line = std::find_if(lines.rbegin(), lines.rend(), [&](const auto& l) { return l.first == name; });
        const std::string file = line == lines.rend() ? std::string() : line->second;
        std::string picked = file;
        row(name.c_str());
        const f32 edit = file.empty() ? 0.0f : ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetNextItemWidth(-std::max(edit, 1.0f));
        if (ImGui::BeginCombo("##file", file.empty() ? tr("(the model's own)") : utf8Of(pathOf(file).stem()).c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) m_libraryInstances = m_assets.files(".material");
            if (ImGui::Selectable(tr("(the model's own)"), file.empty())) picked.clear();
            if (ImGui::Selectable(tr("New instance..."))) {
                askNewMaterialInstance(model + "#" + name);
                m_matNewFor = model;
            }
            for (const std::string& m : m_libraryInstances)
                if (m.find(' ') == std::string::npos && ImGui::Selectable(m.c_str(), m == file)) picked = m;
            ImGui::EndCombo();
        }
        if (!file.empty()) ImGui::SetItemTooltip("%s", file.c_str());
        dropAsset(picked, {".material"});
        if (ImGui::BeginDragDropTarget()) { // from the Material Library
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragMaterial)) {
                const std::string dropped(static_cast<const char*>(p->Data), static_cast<size_t>(p->DataSize));
                if (isMaterialInstance(dropped)) picked = dropped;
            }
            ImGui::EndDragDropTarget();
        }
        if (!file.empty()) {
            ImGui::SameLine();
            if (iconButton(kIconLookDev, tr("Edit material instance"))) openMaterialInstance(file);
        }
        if (picked != file && picked.find(' ') == std::string::npos) setMaterialLine(model, name, picked);
        ImGui::PopID();
    }
    ImGui::TreePop();
    if (const std::string problem = m_assets.materialLineError(model); !problem.empty()) ImGui::TextColored(mkkit::danger(), "%s", problem.c_str());
}

void App::drawTextureSizeMenu(const std::string& picture) {
    if (!ImGui::BeginMenu(tr("Texture size in models"), !m_coedit.active())) return;
    ImportView& view = importOf(picture);
    if (textureSizeChoices(view.settings.textureSize)) {
        saveImport(picture);
        m_reimport.erase(picture);
        m_reimportAll = true;
    }
    ImGui::EndMenu();
}

void App::takeImportsAlong(const std::vector<mkcontract::AssetRename::Move>& moves) {
    const std::string stayed = moveImports(m_project, moves);
    if (!stayed.empty()) say(trn("%s stayed where it was: there is one at the new place already"), stayed.c_str());
}

void App::drawCollisionSettings(const std::string& model, const ModelEntry& entry) {
    ImportView& view = importOf(model);
    ImportSettings& s = view.settings;
    ImGui::PushID(model.c_str()); // a value still being typed must not reach the next model's field
    ImGui::BeginDisabled(m_coedit.active()); // the others don't get the file
    const char* names[] = {tr("Convex hull"), tr("Box"), tr("Sphere"), tr("Capsule"), tr("Triangle mesh"), tr("None (no collision)"), tr("Placed by hand")};
    const Vec3 lo = entry.boundsMin, hi = entry.boundsMax;
    bool save = false;
    int kind = static_cast<int>(s.kind);
    row(tr("Collision"));
    if (ImGui::Combo("##kind", &kind, names, 7) && kind != static_cast<int>(s.kind)) {
        s.kind = static_cast<CollisionKind>(kind);
        if (s.kind != CollisionKind::Shapes) s.shapes.clear();
        else if (s.shapes.empty()) s.shapes.push_back(fittedShape(ShapeType::Box, lo, hi));
        save = true;
    }
    ImGui::SetItemTooltip("%s", tr("What a solid object with this model collides with. Saved next to the model at once, for every object that uses it"));
    if (s.kind == CollisionKind::Mesh)
        ImGui::TextDisabled("%s", entry.skinned() ? tr("A skinned model gets the convex hull instead.") : tr("A moving body gets the convex hull instead."));
    if (s.kind == CollisionKind::Shapes) {
        int removed = -1;
        for (size_t i = 0; i < s.shapes.size(); ++i) {
            ImportShape& p = s.shapes[i];
            ImGui::PushID(static_cast<int>(i));
            const char* title = p.type == ShapeType::Box ? tr("Box") : p.type == ShapeType::Sphere ? tr("Sphere") : tr("Capsule");
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s %zu", title, i + 1);
            ImGui::SameLine();
            if (iconButton(kIconDelete, tr("Remove this shape"))) removed = static_cast<int>(i);
            const auto edited = [&] { save = save || ImGui::IsItemDeactivatedAfterEdit(); };
            row(tr("Center"));
            ImGui::DragFloat3("##center", &p.center.x, 0.01f, 0.0f, 0.0f, "%.3f");
            edited();
            if (p.type == ShapeType::Box) {
                row(tr("Size"));
                ImGui::DragFloat3("##size", &p.size.x, 0.01f, 0.01f, 10000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                edited();
            } else {
                row(tr("Radius"));
                ImGui::DragFloat("##radius", &p.radius, 0.01f, 0.01f, 10000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                edited();
            }
            if (p.type == ShapeType::Capsule) {
                row(tr("Height"));
                ImGui::DragFloat("##height", &p.height, 0.01f, 0.01f, 10000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SetItemTooltip("%s", tr("Of the whole capsule, the round ends included"));
                edited();
            }
            if (p.type != ShapeType::Sphere) {
                row(tr("Rotation"));
                ImGui::DragFloat3("##rotation", &p.rotation.x, 0.5f, 0.0f, 0.0f, "%.1f");
                edited();
            }
            ImGui::PopID();
        }
        if (removed >= 0) {
            s.shapes.erase(s.shapes.begin() + removed);
            if (s.shapes.empty()) s.kind = CollisionKind::Hull;
            save = true;
        }
        ImGui::BeginDisabled(s.shapes.size() >= 64);
        const auto add = [&](const char* label, ShapeType type) {
            if (!ImGui::Button(label)) return;
            s.kind = CollisionKind::Shapes;
            s.shapes.push_back(fittedShape(type, lo, hi));
            save = true;
        };
        add(tr("Add box"), ShapeType::Box);
        ImGui::SameLine();
        add(tr("Add sphere"), ShapeType::Sphere);
        ImGui::SameLine();
        add(tr("Add capsule"), ShapeType::Capsule);
        ImGui::EndDisabled();
    }
    if (save) saveImport(model);
    if (!m_importUndo.empty() && m_importUndo.back().first == model) {
        if (ImGui::Button(tr("Undo import change"))) undoImport(model);
    }
    if (!m_showCollision && ImGui::Button(tr("Show collision shapes"))) m_showCollision = true;
    ImGui::EndDisabled();
    ImGui::PopID();
}

} // namespace mkrender::tool
