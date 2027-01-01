// MkRender window: scenes placed in the open one (SubScene.h). What they share with prefabs (overrides, following the file) is in AppPrefabs.cpp.
#include "AppShared.h"
#include "SubScene.h"

#include <mkcontract/Files.h>

namespace mkrender::tool {

bool App::canPlaceScene(const std::string& file) {
    const std::string open = m_path.empty() ? std::string() : m_assets.relative(m_path);
    if (open.empty() || !holdsFile(m_prefabs, file, open)) return true;
    if (file == open) say(trn("A scene can't be placed in itself"));
    else say(trn("%s already has this scene in it, so it can't be placed here"), file.c_str());
    return false;
}

void App::openPlacedScene(const std::string& file) { guarded(Pending::OpenPath, m_assets.resolve(file)); }

void App::updateSceneHolders(const std::string& file) {
    std::vector<std::string> files = m_assets.files(".scene");
    for (std::string& prefab : m_assets.files(".prefab")) files.push_back(std::move(prefab));
    const std::string open = m_path.empty() ? std::string() : m_assets.relative(m_path);
    std::erase_if(files, [&](const std::string& f) { return f == open && f != file; }); // it follows in the window, and is saved from there
    std::vector<std::string> problems;
    const auto read = [this](const std::string& name, std::string& text) { return mkcontract::readFile(m_assets.resolve(name), text); };
    const auto write = [this](const std::string& name, const std::string& text) {
        std::string error;
        return replaceFile(m_assets.resolve(name), text, error);
    };
    const std::vector<std::string> written = updateHolders(file, files, read, write, &problems);
    for (const std::string& problem : problems) reportProblem(problem);
    for (const std::string& name : written) log(name + " brought up to date with " + file);
    if (!written.empty()) say(trn("%s changed in %d file(s) that hold it"), file.c_str(), static_cast<int>(written.size()));
    m_prefabs.clear();
    m_prefabTimes.clear();
    m_prefabCheck = 0.0;
}

u32 App::pickWhole(u32 hit) const {
    const u32 placed = hit ? placedSceneOf(m_scene, hit) : 0;
    return placed && placedSceneOf(m_scene, m_selected) != placed ? placed : hit;
}

bool App::frameGroup(u32 id) {
    Vec3 lo, hi;
    if (!boundsUnder(m_scene, id, lo, hi)) return false;
    m_pivot = (lo + hi) * 0.5f;
    const f32 radius = length(hi - lo) * 0.5f;
    m_distance = std::clamp(radius / std::sin(m_fov * kDeg * 0.5f) * 1.2f, 1.0f, 1000.0f);
    m_sideCenter = m_pivot;
    m_sideHalf = std::max(radius * 1.5f, 0.5f);
    return true;
}

} // namespace mkrender::tool
