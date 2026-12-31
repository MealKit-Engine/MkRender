// MkRender window: what differs between the scene as it is now and another version of its file (the last git commit, the saved file, a copy
// someone sent), object by object and value by value. A click on a line selects the object.
#include "AppShared.h"

#include <SDL3/SDL_process.h>

namespace mkrender::tool {

void App::compareWithFile(const std::string& path) {
    Scene other;
    std::string error;
    std::vector<std::string> warnings;
    if (!loadScene(path, other, error, &warnings)) {
        say(trn("Cannot read the other version: %s"), error.c_str());
        return;
    }
    m_diff = diffScenes(other, m_scene);
    m_diffAgainst = path;
    m_diffOf = m_path;
}

void App::compareWithCommit() {
    const std::filesystem::path file = pathOf(m_path);
    const std::string folder = utf8Of(file.parent_path()), object = "HEAD:./" + utf8Of(file.filename());
    const char* args[] = {"git", "-C", folder.c_str(), "show", object.c_str(), nullptr};
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(args));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    size_t size = 0;
    int code = -1;
    void* text = process ? SDL_ReadProcess(process, &size, &code) : nullptr;
    Scene other;
    std::string error;
    std::vector<std::string> warnings;
    if (code != 0 || !text) say("%s", tr("No committed version of this scene: the project needs git and a commit that holds the file."));
    else if (!readScene(std::string(static_cast<const char*>(text), size), other, error, &warnings))
        say(trn("Cannot read the other version: %s"), error.c_str());
    else {
        m_diff = diffScenes(other, m_scene);
        m_diffAgainst = tr("Last commit");
        m_diffOf = m_path;
    }
    SDL_free(text);
    if (process) SDL_DestroyProcess(process);
}

void App::drawDiff() {
    std::string picked;
    if (m_diffDialog.take(picked)) compareWithFile(picked);
    if (!m_showDiff) return;
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 34.0f, ImGui::GetFontSize() * 26.0f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconPin, "Compare Versions").c_str(), &m_showDiff)) {
        if (m_diffOf != m_path) m_diff.clear(), m_diffAgainst.clear(), m_diffOf = m_path; // another scene was opened
        ImGui::BeginDisabled(m_path.empty());
        if (ImGui::Button(tr("Last commit"))) compareWithCommit();
        ImGui::SameLine();
        if (ImGui::Button(tr("Saved file"))) compareWithFile(m_path);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Another file..."))) m_diffDialog.openFiles(m_window, {{tr("Scene"), "scene"}}, false, std::string());
        if (m_diffAgainst.empty())
            mkkit::emptyState(tr("Choose what to compare the open scene with."));
        else {
            ImGui::TextWrapped(tr("Compared with: %s. The list does not follow later edits: compare again to refresh it."), m_diffAgainst.c_str());
            ImGui::Separator();
            if (m_diff.empty()) ImGui::TextUnformatted(tr("Nothing differs."));
            u32 clicked = 0;
            ImGui::BeginChild("##changes");
            for (size_t i = 0; i < m_diff.size(); ++i) {
                const SceneChange& c = m_diff[i];
                ImGui::PushID(static_cast<int>(i));
                const char* what = c.kind == SceneChange::Kind::Added ? tr("added") : c.kind == SceneChange::Kind::Removed ? tr("removed") : tr("changed");
                const std::string title = (c.id ? c.name + " (" + std::to_string(c.id) + ")" : std::string(tr("Environment"))) + ": " + what;
                const ImGuiTreeNodeFlags flags = c.lines.empty() ? ImGuiTreeNodeFlags_Leaf : ImGuiTreeNodeFlags_DefaultOpen;
                const bool open = ImGui::TreeNodeEx("##change", flags | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", title.c_str());
                if (ImGui::IsItemClicked() && c.id && m_scene.find(c.id)) clicked = c.id;
                if (open) {
                    for (const SceneChange::Line& line : c.lines)
                        ImGui::TextWrapped("%s: %s -> %s", line.key.c_str(), line.before.empty() ? "-" : line.before.c_str(),
                                           line.after.empty() ? "-" : line.after.c_str());
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
            if (clicked) select(clicked);
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
