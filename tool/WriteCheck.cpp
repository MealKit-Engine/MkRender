#include "WriteCheck.h"

#include "Prefab.h"
#include "SceneFile.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace mkrender::tool {

namespace {

namespace fs = std::filesystem;

// "line 12: invalid 'fog'" -> 12 and the rest
mkcontract::Finding finding(bool error, const std::string& message) {
    if (message.rfind("line ", 0) == 0)
        if (const size_t colon = message.find(": "); colon != std::string::npos) return {error, std::atoi(message.c_str() + 5), message.substr(colon + 2)};
    return {error, 0, message};
}

// An asset's file as the engine finds it: "modules/<module>/<path>" is in that module's assets. Empty: not there
std::string assetFile(const std::string& project, const std::string& name) {
    fs::path path = mkcontract::pathOf(project) / "assets" / mkcontract::pathOf(name);
    if (name.rfind("modules/", 0) == 0)
        if (const size_t end = name.find('/', 8); end != std::string::npos)
            path = mkcontract::pathOf(project) / mkcontract::pathOf(name.substr(0, end)) / "assets" / mkcontract::pathOf(name.substr(end + 1));
    std::error_code ec;
    return fs::is_regular_file(path, ec) ? mkcontract::utf8Of(path) : std::string();
}

} // namespace

std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& file, const std::string& text) {
    std::vector<mkcontract::Finding> out;
    const auto find = [&](const std::string& name) { return assetFile(project, name); };
    // The prefabs as they are, and this one as it would be
    PrefabLibrary library([&](const std::string& name, std::string& read) {
        if (name == file) {
            read = text;
            return true;
        }
        const std::string path = find(name);
        return !path.empty() && mkcontract::readFile(path, read);
    });

    const bool prefab = file.ends_with(".prefab");
    Scene scene;
    std::string error;
    std::vector<std::string> warnings;
    if (!(prefab ? readPrefab(text, scene, error, &warnings) : readScene(text, scene, error, &warnings))) return {finding(true, error)};
    for (const std::string& w : warnings) out.push_back(finding(true, w)); // the reader goes on without them, so what they say would be lost

    std::set<u32> ids, twice;
    for (const Entity& e : scene.entities)
        if (!ids.insert(e.id).second && twice.insert(e.id).second) out.push_back({true, 0, "more than one object has the id " + std::to_string(e.id)});
    if (prefab) {
        if (scene.entities.empty()) out.push_back({true, 0, "a prefab without objects"});
        if (!library.get(file)) out.push_back({true, 0, library.error(file)}); // also: it holds itself
        else if (library.stale(file)) out.push_back({true, 0, "its own prefab instances are not what their prefabs have, and no override line says so"});
    }
    for (const std::string& what : checkLinks(scene, library)) out.push_back({true, 0, what});

    resetKinds();
    std::string kindsError;
    const std::string kindsFile = mkcontract::joinPath(project, "build/editor/kinds.txt");
    const bool known = mkcontract::pathExists(kindsFile) && loadKinds(kindsFile, kindsError);
    for (const Entity& e : scene.entities) {
        const std::string who = "object " + std::to_string(e.id) + " '" + e.name + "'";
        if (!e.model.empty() && find(e.model).empty()) out.push_back({false, 0, who + ": there is no file " + e.model});
        // Common view fields of the engine (scene::isCommonField): on any kind
        const std::string material = e.field("material");
        if (!material.empty() && !(known && findKindField(e.kind, "material"))) {
            const std::string from = isMaterialInstance(material) ? material : materialFile(material);
            if (from.empty()) out.push_back({false, 0, who + ": material is not <model file>.glb#<material name> or a .material file"});
            else if (find(from).empty()) out.push_back({false, 0, who + ": there is no file " + from});
        }
        if (!known) continue; // the game's own kinds aren't known without the file
        const KindInfo* kind = findKind(e.kind);
        if (!kind) out.push_back({false, 0, who + ": the game has no object kind " + e.kind});
        else
            for (const auto& [path, value] : e.fields)
                if (path != "material" && path != "anim" && path != "surface" && !findKindField(e.kind, path)) out.push_back({false, 0, who + ": " + e.kind + " has no field " + path});
    }
    resetKinds();
    if (!scene.environment.hdri.empty() && find(scene.environment.hdri).empty()) out.push_back({false, 0, "there is no file " + scene.environment.hdri});
    return out;
}

} // namespace mkrender::tool
