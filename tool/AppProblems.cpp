// MkRender window: what is wrong anywhere in the project, not only in the open scene. The same findings as --check-files.
#include "AppShared.h"
#include "WriteCheck.h"

#include <cstdlib>

namespace mkrender::tool {

void App::checkProject() {
    m_checkFiles = m_assets.files(".scene");
    for (std::string& file : m_assets.files(".prefab")) m_checkFiles.push_back(std::move(file));
    m_checkNext = 0;
    m_problems.clear();
    m_showProblems = true;
}

void App::drawProblems() {
    // The scene a finding was clicked in is open now: its object is selected
    if (m_problemObject && m_pending.empty() && m_assets.relative(m_path) == m_problemScene) {
        if (m_scene.find(m_problemObject)) select(m_problemObject);
        m_problemObject = 0;
    }
    if (!m_showProblems) return;
    // One file a frame, so the window stays usable in a large project
    if (m_checkNext < m_checkFiles.size()) {
        const std::string& file = m_checkFiles[m_checkNext++];
        std::string text;
        if (mkcontract::readFile(m_assets.resolve(file), text))
            for (mkcontract::Finding& f : writeFindings(m_project, file, text)) m_problems.push_back({file, f.error, f.line, std::move(f.text)});
        else
            m_problems.push_back({file, true, 0, tr("Cannot read the file")});
        reloadKinds(); // the check reads the kinds itself, and leaves none behind in a project without them
    }

    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(640.0f * scale, 360.0f * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin(panelTitle(kIconCheckAll, "Project Problems").c_str(), &m_showProblems)) {
        const bool checking = m_checkNext < m_checkFiles.size();
        if (checking) {
            ImGui::TextUnformatted(trf("Checking %d of %d...", static_cast<int>(m_checkNext), static_cast<int>(m_checkFiles.size())).c_str());
        } else {
            if (ImGui::Button(tr("Check again"))) checkProject();
            ImGui::SameLine();
            ImGui::TextDisabled("%s", trf("%d problem(s) in %d file(s) checked", static_cast<int>(m_problems.size()), static_cast<int>(m_checkFiles.size())).c_str());
        }
        ImGui::Separator();
        if (!checking && m_problems.empty()) {
            mkkit::emptyState(tr("Nothing is wrong with the project's scenes and prefabs."));
        } else {
            ImGui::BeginChild("##problems");
            for (size_t i = 0; i < m_problems.size(); ++i) {
                const Problem& p = m_problems[i];
                if (i == 0 || m_problems[i - 1].file != p.file) ImGui::SeparatorText(p.file.c_str());
                ImGui::PushID(static_cast<int>(i));
                ImGui::PushStyleColor(ImGuiCol_Text, p.error ? mkkit::danger() : mkkit::warning());
                const std::string line = p.line ? trf("Line %d: %s", p.line, p.text.c_str()) : p.text;
                const bool scene = p.file.ends_with(".scene");
                if (ImGui::Selectable(line.c_str()) && scene) {
                    // "object 7 'Door': ..." names what to select
                    m_problemObject = p.text.rfind("object ", 0) == 0 ? static_cast<u32>(std::strtoul(p.text.c_str() + 7, nullptr, 10)) : 0;
                    m_problemScene = p.file;
                    if (m_assets.relative(m_path) != p.file) setPending(m_assets.resolve(p.file)); // asks about unsaved changes first
                }
                ImGui::PopStyleColor();
                ImGui::SetItemTooltip("%s%s%s", line.c_str(), scene ? "\n" : "", scene ? tr("Click: open the scene") : "");
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
