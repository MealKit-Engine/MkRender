// MkRender window: the Material Library. Every named material of the project's models, put on objects by their `material` field
// (the Inspector's Material box, one object at a time, is AppPanels.cpp).
#include "AppShared.h"

namespace mkrender::tool {
namespace {

// Objects that are drawn with a model, and whose kind has no game field of the same name
bool takesMaterial(const Entity& e) {
    if (findKindField(e.kind, "material")) return false;
    if (e.is(kKindScatter)) return !e.field("model").empty();
    return !e.model.empty() && !e.is(kKindSprite) && !e.is(kKindTilemap) && !e.is(kKindTerrain);
}

u8 srgbByte(f32 linear) {
    const f32 v = std::clamp(linear, 0.0f, 1.0f);
    return static_cast<u8>((v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f) * 255.0f + 0.5f);
}

} // namespace

void App::applyMaterial(const std::string& material) {
    endEditStep(); // one undo step of their own
    unsigned done = 0, takers = 0;
    for (const u32 id : std::vector<u32>(m_selection)) {
        const Entity* e = m_scene.find(id);
        if (!e || !takesMaterial(*e)) continue;
        ++takers;
        if (e->field("material") == material) continue;
        Entity next = *e;
        next.setField("material", material);
        m_edit.update(Entity(*e), next);
        ++done;
    }
    endEditStep();
    if (!takers) say(trn("Select objects with a model to put a material on"));
    else if (material.empty()) say(trn("%u objects have their model's own material again"), done);
    else say(trn("%s: put on %u objects"), material.c_str(), done);
}

void App::dropMaterial(const std::string& material, u32 object) {
    if (!isSelected(object)) select(object); // dropped on the selection: all of it, else that object alone
    applyMaterial(material);
}

void App::selectMaterialUsers(const std::string& material) {
    m_selection.clear();
    for (const Entity& e : m_scene.entities)
        if (e.field("material") == material) m_selection.push_back(e.id);
    m_selected = m_selection.empty() ? 0 : m_selection.back();
    say(trn("%s: %u objects in this scene use it (selected)"), material.c_str(), static_cast<unsigned>(m_selection.size()));
}

void App::drawMaterialLibrary() {
    if (!m_showLibrary) return;
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(360.0f * scale, 480.0f * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin(panelTitle(kIconLookDev, "Material Library").c_str(), &m_showLibrary)) {
        if (m_assets.assetsDir().empty()) {
            mkkit::emptyState(tr("Open a project to see its materials."));
            ImGui::End();
            return;
        }
        // Read when the window shows, and again at most every 2 seconds: only changed files are parsed
        if (m_libraryDir != m_assets.assetsDir() || m_time - m_libraryScanned > 2.0) {
            m_libraryDir = m_assets.assetsDir();
            m_libraryScanned = m_time;
            m_assets.rescan();
            m_library.refresh(m_libraryDir, m_assets.modelFiles());
            m_libraryInstances = m_assets.files(".material");
        }
        const std::vector<const LibraryMaterial*> found = searchMaterials(m_library.all(), m_librarySearch);
        std::vector<std::string> instances;
        for (const std::string& f : m_libraryInstances)
            if (lower(f).find(lower(m_librarySearch)) != std::string::npos) instances.push_back(f);
        mkkit::searchField("##materialsearch", tr("Search materials"), m_librarySearch, sizeof(m_librarySearch),
                           {.shown = static_cast<int>(found.size() + instances.size()),
                            .total = static_cast<int>(m_library.all().size() + m_libraryInstances.size())});
        ImGui::BeginDisabled(m_selection.empty());
        if (ImGui::Button(tr("Use the model's own material"))) applyMaterial({});
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Takes the material off the selected objects"));
        ImGui::BeginDisabled(m_libraryPick.empty());
        if (ImGui::Button(tr("Select objects using this"))) selectMaterialUsers(m_libraryPick);
        ImGui::EndDisabled();
        // A new instance starts from the picked material, or as a copy of the picked instance
        const auto newInstance = [this](const std::string& id) {
            if (!isMaterialInstance(id)) return askNewMaterialInstance(id);
            std::string text, error;
            MaterialInstance from;
            if (mkcontract::readFile(m_assets.resolve(id), text) && parseMaterialInstance(text, from, error)) askNewMaterialInstance(from.base, from);
            else say(trn("Cannot open %s: %s"), id.c_str(), error.c_str());
        };
        ImGui::SameLine();
        ImGui::BeginDisabled(m_libraryPick.empty());
        if (ImGui::Button(tr("New instance..."))) newInstance(m_libraryPick);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("A copy of the picked material with values of its own"));
        ImGui::Separator();
        if (m_library.all().empty() && m_libraryInstances.empty()) mkkit::emptyState(tr("No model of the project has a named material."));
        else if (found.empty() && instances.empty()) mkkit::noMatches();
        if (ImGui::BeginChild("##materials")) {
            const f32 side = ImGui::GetTextLineHeight() * 3.0f;
            // Instances first, then the models' own materials
            struct Row {
                std::string id, name, file;
                const LibraryMaterial* model = nullptr; // nullptr: an instance
            };
            std::vector<Row> rows;
            for (const std::string& f : instances) rows.push_back({f, utf8Of(pathOf(f).stem()), f});
            for (const LibraryMaterial* m : found) rows.push_back({m->id(), m->look.name, m->file, m});
            for (const Row& row : rows) {
                const std::string& id = row.id;
                ImGui::PushID(id.c_str());
                const ImVec2 at = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##material", id == m_libraryPick, ImGuiSelectableFlags_AllowDoubleClick, {0.0f, side})) m_libraryPick = id;
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) applyMaterial(id);
                if (ImGui::BeginDragDropSource()) {
                    ImGui::SetDragDropPayload(kDragMaterial, id.data(), id.size());
                    ImGui::Text(tr("Put %s on an object"), row.name.c_str());
                    ImGui::EndDragDropSource();
                }
                const bool shown = ImGui::IsItemVisible();
                ImGui::SetItemTooltip("%s\n%s", id.c_str(), tr("Double-click: put it on the selection. Or drag it onto an object"));
                if (ImGui::BeginPopupContextItem("materialctx")) {
                    m_libraryPick = id;
                    if (menuItem(kIconAdd, tr("Put on the selection"), nullptr, false, !m_selection.empty())) applyMaterial(id);
                    if (menuItem(kIconFrame, tr("Select objects using this"))) selectMaterialUsers(id);
                    if (menuItem(kIconCopy, tr("Copy path"))) ImGui::SetClipboardText(id.c_str());
                    ImGui::Separator();
                    if (!row.model && menuItem(kIconLookDev, tr("Edit material instance"))) openMaterialInstance(id);
                    if (menuItem(kIconAdd, tr("New instance..."))) newInstance(id);
                    if (!row.model) {
                        m_assetRename.menuItems(m_project, id, iconFont);
                        if (menuItem(kIconDelete, tr("Delete..."))) openAssetDelete(id);
                    }
                    ImGui::EndPopup();
                }
                if (shown) { // only what is on screen asks for a picture: each one loads its model
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    const ImVec2 end{at.x + side, at.y + side};
                    if (const u64 picture = thumbnail(id)) {
                        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(picture)), at, end);
                    } else if (row.model) { // until it is drawn: the base color
                        const f32* color = row.model->look.baseColor;
                        draw->AddRectFilled(at, end, IM_COL32(srgbByte(color[0]), srgbByte(color[1]), srgbByte(color[2]), 255));
                    }
                    const f32 x = end.x + ImGui::GetStyle().ItemSpacing.x, line = ImGui::GetTextLineHeight();
                    draw->AddText({x, at.y + line * 0.4f}, ImGui::GetColorU32(ImGuiCol_Text), row.name.c_str());
                    draw->AddText({x, at.y + line * 1.6f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), row.file.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace mkrender::tool
