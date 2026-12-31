// MkRender window: material instances (MaterialFile.h). Made from the Material Library (AppMaterials.cpp), edited here with the view
// following every change, with an undo of its own, written by Save.
#include "AppShared.h"

namespace mkrender::tool {
namespace {

// What the cook step and a rename can find in a text: no spaces or punctuation
bool goodName(const std::string& name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x80 || std::isalnum(u) || c == '_' || c == '-';
    });
}

} // namespace

bool App::materialDirty() const { return !m_matPath.empty() && m_matValues != m_matSaved; }

void App::askNewMaterialInstance(const std::string& base, const MaterialInstance& from) {
    if (coeditBlocks("Making a material instance")) return;
    m_matNew = from;
    m_matNew.base = base;
    m_matNewName[0] = 0;
    m_matNewPopup = true;
}

void App::openMaterialInstance(const std::string& path) {
    if (path == m_matPath) {
        m_showMatInstance = true;
        return;
    }
    if (materialDirty()) {
        m_showMatInstance = true;
        say(trn("Save or revert %s first"), m_matPath.c_str());
        return;
    }
    std::string text, error = "cannot read it";
    MaterialInstance values;
    if (!mkcontract::readFile(m_assets.resolve(path), text) || !parseMaterialInstance(text, values, error)) {
        say(trn("Cannot open %s: %s"), path.c_str(), error.c_str());
        return;
    }
    closeMaterialInstance();
    m_matPath = path;
    m_matValues = m_matSaved = m_matStep = values;
    m_matTime = fileTime(m_assets.resolve(path));
    m_showMatInstance = true;
}

// Drops what isn't saved
void App::closeMaterialInstance() {
    if (!m_matPath.empty()) m_assets.endPreview(m_matPath);
    m_matPath.clear();
    m_matValues = m_matSaved = m_matStep = {};
    m_matUndo.clear();
    m_matRedo.clear();
    m_matFocused = m_showMatInstance = false;
}

bool App::saveMaterialInstance() {
    if (m_matPath.empty()) return true;
    if (coeditBlocks("Saving a material instance")) return false;
    const std::string file = m_assets.resolve(m_matPath);
    if (!mkcontract::writeFile(file, writeMaterialInstance(m_matValues))) {
        say(trn("Cannot write %s"), m_matPath.c_str());
        return false;
    }
    m_matSaved = m_matValues;
    m_matTime = fileTime(file);
    m_assets.endPreview(m_matPath); // the file has the values now
    say(trn("Saved %s"), m_matPath.c_str());
    return true;
}

void App::commitMaterialStep() {
    if (m_matValues == m_matStep) return;
    m_matUndo.push_back(m_matStep);
    m_matRedo.clear();
    m_matStep = m_matValues;
}

void App::stepMaterial(bool back) {
    commitMaterialStep();
    std::vector<MaterialInstance>& from = back ? m_matUndo : m_matRedo;
    if (m_matPath.empty() || from.empty()) return;
    (back ? m_matRedo : m_matUndo).push_back(m_matValues);
    m_matValues = m_matStep = from.back();
    from.pop_back();
    m_assets.previewMaterial(m_matPath, m_matValues);
}

void App::drawNewMaterialInstance() {
    const char* title = "###newmaterial";
    if (m_matNewPopup) {
        ImGui::OpenPopup(title);
        m_matNewPopup = false;
    }
    if (!ImGui::BeginPopupModal((std::string(tr("New material instance")) + title).c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(m_matNew.base.c_str());
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputTextWithHint("##name", tr("Name"), m_matNewName, sizeof(m_matNewName), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string path = std::string("materials/") + m_matNewName + ".material";
    std::error_code ec;
    const bool good = goodName(m_matNewName), taken = good && std::filesystem::exists(pathOf(m_assets.resolve(path)), ec);
    if (m_matNewName[0] && !good) ImGui::TextColored(mkkit::danger(), "%s", tr("Letters, digits, - and _ only"));
    else if (taken) ImGui::TextColored(mkkit::danger(), "%s", tr("There is a file of that name already"));
    else ImGui::TextDisabled("%s", path.c_str());
    ImGui::BeginDisabled(!good || taken);
    if (ImGui::Button(tr("Create")) || (entered && good && !taken)) {
        std::filesystem::create_directories(pathOf(m_assets.resolve("materials")), ec);
        if (mkcontract::writeFile(m_assets.resolve(path), writeMaterialInstance(m_matNew))) {
            m_libraryScanned = -10.0; // listed at once
            m_libraryPick = path;
            openMaterialInstance(path);
        } else {
            say(trn("Cannot write %s"), path.c_str());
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::drawMaterialInstance() {
    drawNewMaterialInstance();
    m_matFocused = false;
    if (!m_showMatInstance || m_matPath.empty()) return;

    // Changed or gone outside (a git pull, a text editor): taken over unless there are changes here
    const std::string file = m_assets.resolve(m_matPath);
    if (const auto time = fileTime(file); time != m_matTime && !materialDirty()) {
        m_matTime = time;
        std::string text, error;
        MaterialInstance values;
        if (!mkcontract::readFile(file, text) || !parseMaterialInstance(text, values, error)) {
            closeMaterialInstance();
            return;
        }
        if (values != m_matValues) m_matUndo.clear(), m_matRedo.clear();
        m_matValues = m_matSaved = m_matStep = values;
    }

    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(360.0f * scale, 320.0f * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    bool open = true;
    const std::string title = std::string(tr("Material Instance")) + "###materialinstance";
    if (ImGui::Begin(title.c_str(), &open, materialDirty() ? ImGuiWindowFlags_UnsavedDocument : 0)) {
        m_matFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        ImGui::TextUnformatted(m_matPath.c_str());
        ImGui::TextDisabled("%s", m_matValues.base.c_str());

        MaterialData base;
        if (!m_assets.baseMaterial(m_matValues.base, base)) {
            ImGui::TextColored(mkkit::danger(), "%s", tr("The base material isn't there"));
        } else {
            MaterialInstance& v = m_matValues;
            const MaterialInstance before = v;
            // A tick: the value is the instance's own. Without it the base material's shows, greyed
            const auto own = [](const char* id, const char* label, auto& value, const auto& fallback, auto&& edit) {
                ImGui::PushID(id);
                bool on = value.has_value();
                if (checkbox("##own", &on)) {
                    if (on) value = fallback;
                    else value.reset();
                }
                ImGui::SetItemTooltip("%s", tr("Own value (off: the base material's)"));
                ImGui::SameLine();
                ImGui::BeginDisabled(!value.has_value());
                auto shown = value.value_or(fallback);
                ImGui::SetNextItemWidth(-ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemInnerSpacing.x);
                if (edit(label, shown) && value) value = shown;
                ImGui::EndDisabled();
                ImGui::PopID();
            };
            const std::array<f32, 4> color{base.baseColor[0], base.baseColor[1], base.baseColor[2], base.baseColor[3]};
            const std::array<f32, 3> emissive{base.emissive[0], base.emissive[1], base.emissive[2]};
            own("color", tr("Base color"), v.baseColor, color, [](const char* label, std::array<f32, 4>& c) {
                return colorEdit(label, c.data(), ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_Float, true);
            });
            own("metallic", tr("Metallic"), v.metallic, base.metallic, [](const char* label, f32& x) { return ImGui::SliderFloat(label, &x, 0.0f, 1.0f); });
            own("roughness", tr("Roughness"), v.roughness, base.roughness, [](const char* label, f32& x) { return ImGui::SliderFloat(label, &x, 0.0f, 1.0f); });
            own("emissive", tr("Emissive"), v.emissive, emissive, [](const char* label, std::array<f32, 3>& c) {
                return colorEdit(label, c.data(), ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR, true);
            });
            if (v != before) m_assets.previewMaterial(m_matPath, v);
        }
        // One undo step for each finished change, not for each frame of a drag
        if (!ImGui::IsAnyItemActive()) commitMaterialStep();

        ImGui::Separator();
        ImGui::BeginDisabled(!materialDirty());
        if (ImGui::Button(tr("Save"))) saveMaterialInstance();
        ImGui::SameLine();
        if (ImGui::Button(tr("Revert"))) {
            m_matValues = m_matSaved;
            commitMaterialStep();
            m_assets.endPreview(m_matPath);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_matUndo.empty());
        if (ImGui::Button(tr("Undo"))) stepMaterial(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_matRedo.empty());
        if (ImGui::Button(tr("Redo"))) stepMaterial(false);
        ImGui::EndDisabled();
        if (ImGui::Button(tr("Put on the selection"))) applyMaterial(m_matPath);
    }
    ImGui::End();
    if (!open) { // unsaved changes stay, and the quit question asks about them
        if (materialDirty()) m_showMatInstance = false, m_matFocused = false;
        else closeMaterialInstance();
    }
}

} // namespace mkrender::tool
