// MkRender window: the navigation mesh in the view and [View] > Bake navmesh, which runs the game's own headless program.
#include "AppShared.h"

namespace mkrender::tool {

bool App::navBaking() const { return m_navProcess != nullptr; }

void App::bakeNavMesh() {
    if (navBaking()) return;
    const std::string relative = m_path.empty() ? std::string() : m_assets.relative(m_path);
    if (m_project.empty() || relative.empty() || pathOf(relative).is_absolute() || relative.rfind("..", 0) == 0) {
        say(trn("Save the scene into the project's assets folder first"));
        return;
    }
    if (dirty()) { // the program reads the files
        say(trn("Save the scene first: the navigation mesh is baked from the saved files"));
        return;
    }
    const std::string program = headlessProgram(m_project, m_info.name);
    if (program.empty()) {
        say(trn("No %s_headless to bake with: build the project's Release first (MkEditor does with [Scene] > Bake Navigation Mesh)"),
            m_info.name.c_str());
        return;
    }
    const std::string scene = "assets/" + relative;
    // --project: the program otherwise takes the folder it was built from, which need not be the one open here
    const char* args[] = {program.c_str(), "--project", m_project.c_str(), "--bake-navmesh", "--scene", scene.c_str(), nullptr};
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(args));
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, m_project.c_str());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    m_navOutput.clear();
    m_navProcess = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!m_navProcess) say(trn("Cannot start %s: %s"), program.c_str(), SDL_GetError());
    else say(trn("Baking the navigation mesh..."));
}

void App::pollNavBake() {
    if (!m_navProcess) return;
    int code = 0;
    const bool done = SDL_WaitProcess(m_navProcess, false, &code); // before reading: what it wrote last is read too
    if (SDL_IOStream* out = SDL_GetProcessOutput(m_navProcess)) { // never blocks
        char buffer[4096];
        while (const size_t size = SDL_ReadIO(out, buffer, sizeof(buffer))) m_navOutput.append(buffer, size);
    }
    if (!done) return;
    SDL_DestroyProcess(m_navProcess);
    m_navProcess = nullptr;
    const NavBakeResult result = navBakeResult(m_navOutput, code);
    if (result.ok) {
        say(trn("Navigation mesh baked: %u polygons"), result.polygons);
        m_showNavMesh = true; // shows what was baked
    } else {
        log(m_navOutput);
        say(trn("Navigation mesh not baked: %s"), result.error.empty() ? tr("see the log") : result.error.c_str());
    }
}

void App::cancelNavBake() {
    if (!m_navProcess) return;
    SDL_KillProcess(m_navProcess, true);
    SDL_WaitProcess(m_navProcess, true, nullptr);
    SDL_DestroyProcess(m_navProcess);
    m_navProcess = nullptr;
    say(trn("Navigation mesh bake cancelled"));
}

// Outline yellow, edges between polygons blue and thin (MkEditor's colors). The file is read again when it changes
void App::drawNavMesh(ImDrawList* dl) {
    const std::string file = m_path.empty() || m_project.empty() ? std::string() : m_assets.resolve(navMeshFileFor(sceneStem()));
    const std::filesystem::file_time_type time = file.empty() ? std::filesystem::file_time_type{} : fileTime(file);
    if (file != m_navFile || time != m_navTime) {
        m_navFile = file;
        m_navTime = time;
        m_navMesh = {};
        std::ifstream in(pathOf(file), std::ios::binary);
        m_navFound = !file.empty() && in.good();
        if (m_navFound && !readNavMesh(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()), m_navMesh))
            reportProblem("Navigation mesh " + file + ": cannot read it, bake it again");
    }
    if (m_navMesh.polygons == 0) {
        dl->AddText({m_uiX + 12.0f, m_uiY + m_uiH - ImGui::GetFontSize() - 12.0f}, IM_COL32(255, 220, 90, 240),
                    m_navFound ? tr("The navigation mesh of this scene can't be read") : tr("This scene has no navigation mesh yet ([View] > Bake navmesh)"));
        return;
    }
    const Vec3 lift{0.0f, 0.05f, 0.0f}; // above the floor it lies on
    for (const NavEdge& edge : m_navMesh.edges) {
        f32 ax, ay, bx, by;
        if (project(edge.a + lift, ax, ay) && project(edge.b + lift, bx, by))
            dl->AddLine({ax, ay}, {bx, by}, edge.outline ? IM_COL32(240, 208, 48, 230) : IM_COL32(64, 144, 192, 190), edge.outline ? 2.0f : 1.0f);
    }
}

} // namespace mkrender::tool
