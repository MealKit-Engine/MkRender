// MkRender window: bringing outside files into the project's assets (AssetImport.h): dropped on the window or picked in a dialog.
#include "AppShared.h"

#include "AssetImport.h"

namespace mkrender::tool {

void App::openImportDialog() {
    if (m_assets.assetsDir().empty() || coeditBlocks("Importing assets")) return;
    m_importDialog.openFiles(m_window, {{tr("Assets"), "glb;gltf;vrm;png;hdr;cube;prefab"}}, true);
}

void App::queueImport(const std::string& file, const std::string& folder, const Vec3* place) {
    if (coeditBlocks("Importing assets")) return;
    m_incoming.push_back({file, folder, place != nullptr, place ? *place : Vec3{}});
}

// The folder of the Assets window that a point is over: "" none (the kind's own folder is used)
std::string App::assetFolderAt(f32 x, f32 y) const {
    for (const auto& [rect, folder] : m_folderRects)
        if (x >= rect.x && x < rect.z && y >= rect.y && y < rect.w) return folder;
    return {};
}

void App::finishImport(bool keepBoth) {
    const Incoming next = m_incoming.front();
    m_incoming.pop_front();
    const std::string folder = next.folder.empty() ? assetimport::homeFolder(next.file) : next.folder;
    const assetimport::Plan plan = assetimport::plan(next.file, m_assets.assetsDir(), folder, keepBoth);
    const std::string error = assetimport::apply(plan, m_assets.assetsDir());
    if (!error.empty()) {
        say(trn("Cannot import %s: %s"), next.file.c_str(), error.c_str());
        return;
    }
    assetFilesChanged();
    say(trn("Imported %s"), plan.asset.c_str());
    for (const std::string& missing : plan.missing) say(trn("%s names a file that is not there: %s"), plan.asset.c_str(), missing.c_str());
    const std::string ext = lower(utf8Of(pathOf(plan.asset).extension()));
    if (ext == ".glb" || ext == ".gltf" || ext == ".vrm") m_lookModel = plan.asset;
    m_shell.dock.show("Assets");
    if (next.place && (ext == ".glb" || ext == ".gltf" || ext == ".vrm" || ext == ".png" || ext == ".prefab")) placeAsset(plan.asset, next.at);
    if ((ext == ".glb" || ext == ".gltf" || ext == ".vrm") && !m_project.empty() && characterModel(plan.asset)) openCharacter(plan.asset);
}

// Every frame: the dialog's answer, then one file at a time; a name that is taken is asked about
void App::drawImportDialog() {
    if (const std::string why = m_importDialog.takeProblem(); !why.empty()) say(trn("Cannot open the file dialog: %s"), why.c_str());
    if (std::vector<std::string> files; m_importDialog.take(files))
        for (const std::string& f : files) queueImport(f, {}, nullptr);
    if (m_incoming.empty()) return;
    const std::string title = std::string(tr("Import asset")) + "###importasset";
    if (!ImGui::IsPopupOpen(title.c_str())) {
        const Incoming& next = m_incoming.front();
        const std::string folder = next.folder.empty() ? assetimport::homeFolder(next.file) : next.folder;
        const assetimport::Plan plan = assetimport::plan(next.file, m_assets.assetsDir(), folder);
        if (!plan.clash) { // nothing to ask (a plan that fails says why there)
            finishImport(false);
            return;
        }
        m_importName = plan.asset;
        ImGui::OpenPopup(title.c_str());
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text(tr("%s or a file it uses is already there."), m_importName.c_str());
    ImGui::TextDisabled("%s", tr("Replacing can't be undone here."));
    ImGui::Spacing();
    if (mkkit::actionButton(kIconCopy, tr("Keep both"), {.primary = true, .iconFont = iconFont})) {
        finishImport(true);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconRefresh, tr("Replace"), {.iconFont = iconFont})) {
        finishImport(false);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (mkkit::actionButton(kIconCancel, tr("Skip"), {.iconFont = iconFont}) || mkkit::cancelPressed()) {
        m_incoming.pop_front();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace mkrender::tool
