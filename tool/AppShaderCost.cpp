// MkRender window: what every surface shader of the project costs (MatCost.h), so the ones over budget are found without opening each graph.
#include "AppShared.h"

#include <algorithm>

namespace mkrender::tool {

void App::checkShaderCosts() {
    m_shaderCosts.clear();
    m_shaderCostsFor = m_project;
    const std::string suffix = ".surface.hlsl";
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(pathOf(m_project) / "assets" / "shaders", ec)) {
        const std::string file = utf8Of(entry.path().filename());
        if (!file.ends_with(suffix)) continue;
        ShaderCost s;
        s.name = file.substr(0, file.size() - suffix.size());
        if (!readText(utf8Of(entry.path()), s.code)) continue;
        s.cost = std::make_unique<MatCost>();
        m_shaderCosts.push_back(std::move(s));
    }
    std::sort(m_shaderCosts.begin(), m_shaderCosts.end(), [](const ShaderCost& a, const ShaderCost& b) { return a.name < b.name; });
}

void App::drawShaderCosts() {
    if (!m_showShaderCosts || m_project.empty()) return;
    if (m_shaderCostsFor != m_project) checkShaderCosts();
    // One compile at a time: the first shader that isn't counted yet
    for (ShaderCost& s : m_shaderCosts) {
        s.cost->updateSource(s.code, m_project);
        if (!s.cost->finished()) break;
    }
    const float dpi = form::dpi();
    ImGui::SetNextWindowSize(ImVec2(520.0f * dpi, 320.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin((std::string(tr("Shader Costs")) + "###ShaderCosts").c_str(), &m_showShaderCosts, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        if (ImGui::Button(tr("Read again"))) checkShaderCosts();
        ImGui::TextWrapped("%s", tr("What each surface shader adds to the plain material. Red: over the project's budget"));
        if (m_shaderCosts.empty()) {
            mkkit::emptyState(tr("This project has no surface shaders."));
        } else if (ImGui::BeginTable("costs", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn(tr("Shader"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn(tr("Instructions"));
            ImGui::TableSetupColumn(tr("Texture samples"));
            ImGui::TableHeadersRow();
            const auto figure = [](int value, int budget) {
                const bool over = budget > 0 && value > budget;
                if (over) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
                if (budget > 0) ImGui::Text("%d / %d", value, budget);
                else ImGui::Text("%d", value);
                if (over) ImGui::PopStyleColor();
            };
            for (const ShaderCost& s : m_shaderCosts) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(s.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) showMatGraph(s.name);
                ImGui::TableNextColumn();
                if (const matgraph::ShaderCounts* total = s.cost->total()) {
                    figure(total->instructions, s.cost->instructionBudget());
                    ImGui::TableNextColumn();
                    figure(total->samples, s.cost->sampleBudget());
                } else {
                    ImGui::TextDisabled("%s", s.cost->finished() ? tr("Does not compile") : tr("Counting..."));
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
