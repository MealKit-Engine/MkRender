#include "SubScene.h"

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

namespace mkrender::tool {

bool isSceneFile(const std::string& file) { return file.ends_with(".scene"); }

bool isPlacedScene(const Entity& e) { return e.prefab && e.prefab.item == kSceneItem && isSceneFile(e.prefab.file); }

u32 placedSceneOf(const Scene& scene, u32 id) {
    u32 found = 0;
    for (size_t depth = 0; id && depth <= scene.entities.size(); ++depth) {
        const Entity* e = scene.find(id);
        if (!e) break;
        if (isPlacedScene(*e)) found = id;
        id = e->parent;
    }
    return found;
}

bool readSource(const std::string& file, std::string text, Scene& out, std::string& error, std::vector<std::string>* warnings) {
    if (!isSceneFile(file)) return readPrefab(std::move(text), out, error, warnings);
    if (!readScene(text, out, error, warnings)) return false;
    if (out.find(kSceneItem)) {
        error = file + ": an object has the id " + std::to_string(kSceneItem) + ", which stands for the scene itself";
        return false;
    }
    Entity group;
    group.id = kSceneItem;
    group.kind = kKindGroup;
    const size_t slash = file.find_last_of('/'), from = slash == std::string::npos ? 0 : slash + 1;
    group.name = file.substr(from, file.size() - from - std::string(".scene").size());
    for (Entity& e : out.entities)
        if (!e.parent) e.parent = kSceneItem;
    out.entities.insert(out.entities.begin(), std::move(group));
    return true;
}

std::string sourceText(const std::string& file, const Scene& source) {
    if (!isSceneFile(file)) return writePrefab(source.entities);
    Scene scene = source;
    std::erase_if(scene.entities, [](const Entity& e) { return e.id == kSceneItem; });
    for (Entity& e : scene.entities)
        if (e.parent == kSceneItem) e.parent = 0;
    return writeScene(scene);
}

bool holdsFile(PrefabLibrary& library, const std::string& file, const std::string& target) {
    std::vector<std::string> files{file};
    for (size_t i = 0; i < files.size(); ++i) {
        if (files[i] == target) return true;
        for (const std::string& used : library.uses(files[i]))
            if (std::find(files.begin(), files.end(), used) == files.end()) files.push_back(used);
    }
    return false;
}

std::vector<std::string> updateHolders(const std::string& changed, const std::vector<std::string>& files, const ReadFile& read, const WriteFile& write,
                                       std::vector<std::string>* problems) {
    // Who holds what, from the "prefab" lines alone: most files of a project hold neither
    std::map<std::string, std::vector<std::string>> holders;
    for (const std::string& file : files) {
        std::string text;
        if (!read(file, text)) continue;
        std::set<std::string> held;
        for (size_t at = text.find("\nprefab "); at != std::string::npos; at = text.find("\nprefab ", at + 1)) {
            const size_t start = at + std::string("\nprefab ").size();
            PrefabLink link;
            std::string value = text.substr(start, text.find('\n', start) - start);
            if (!value.empty() && value.back() == '\r') value.pop_back();
            if (PrefabLink::parse(value, link)) held.insert(link.file);
        }
        for (const std::string& inner : held) holders[inner].push_back(file);
    }
    std::vector<std::string> reached{changed};
    for (size_t i = 0; i < reached.size(); ++i)
        for (const std::string& holder : holders[reached[i]])
            if (std::find(reached.begin(), reached.end(), holder) == reached.end()) reached.push_back(holder);

    std::vector<std::string> written;
    PrefabLibrary library(read);
    for (const std::string& file : reached) {
        if (file == changed) continue;
        const auto leave = [&](const std::string& why) {
            if (problems) problems->push_back(why);
        };
        const Scene* source = library.get(file);
        if (!source || library.holdsItself(file)) leave(library.error(file));
        else if (!library.stale(file)) continue;
        else if (library.dropsLines(file)) leave(file + " has lines that can't be read: open and save it to bring it up to date");
        else if (!write(file, sourceText(file, *source))) leave("cannot write " + file);
        else written.push_back(file);
    }
    return written;
}

bool boundsUnder(const Scene& scene, u32 id, Vec3& lo, Vec3& hi) {
    // Each object's place once, parents before children: a placed scene may have thousands
    std::unordered_map<u32, std::vector<const Entity*>> children;
    for (const Entity& e : scene.entities)
        if (e.parent) children[e.parent].push_back(&e);
    const Entity* top = scene.find(id);
    if (!top) return false;
    bool any = false;
    std::vector<std::pair<u32, Transform>> open{{id, worldTransform(scene, *top)}};
    std::set<u32> seen{id};
    while (!open.empty()) {
        const auto [parent, at] = open.back();
        open.pop_back();
        for (const Entity* e : children[parent]) {
            if (!seen.insert(e->id).second) continue;
            const Transform w = combineTransforms(at, {e->position, e->rotation, e->scale});
            open.emplace_back(e->id, w);
            if (e->is(kKindScatter) || e->is(kKindGroup)) continue;
            const KindInfo* kind = findKind(e->kind);
            const Vec3 size = kind && kind->marker ? Vec3{} : w.scale;
            for (int i = 0; i < 8; ++i) {
                const Vec3 corner{(i & 1 ? 0.5f : -0.5f) * size.x, (i & 2 ? 0.5f : -0.5f) * size.y, (i & 4 ? 0.5f : -0.5f) * size.z};
                const Vec3 p = w.position + rotate(w.rotation, corner);
                lo = any ? Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)} : p;
                hi = any ? Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)} : p;
                any = true;
            }
        }
    }
    return any;
}

} // namespace mkrender::tool
