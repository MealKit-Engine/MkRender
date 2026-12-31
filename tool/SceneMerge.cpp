#include "SceneMerge.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace mkrender::tool {
namespace {

bool same(Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
bool same(Quat a, Quat b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
bool same(const std::string& a, const std::string& b) { return a == b; }
bool same(u32 a, u32 b) { return a == b; }
bool same(f32 a, f32 b) { return a == b; }

// out starts as ours: theirs is taken where ours left the base's value alone
template <typename T>
void value(const T& base, T& out, const T& theirs, const std::string& what, std::vector<std::string>& conflicts) {
    if (same(out, theirs) || same(theirs, base)) return;
    if (same(out, base)) out = theirs;
    else conflicts.push_back(what);
}

const std::string* lookUp(const TextFields& fields, const std::string& key) {
    for (const auto& [k, v] : fields)
        if (k == key) return &v;
    return nullptr;
}

// Lines by key: a key that isn't there is a value of its own ("the default")
void textFields(const TextFields& base, TextFields& out, const TextFields& theirs, const std::string& what, std::vector<std::string>& conflicts) {
    std::vector<std::string> keys;
    for (const TextFields* list : {&std::as_const(out), &theirs, &base})
        for (const auto& [k, v] : *list)
            if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    for (const std::string& key : keys) {
        const std::string *b = lookUp(base, key), *o = lookUp(out, key), *t = lookUp(theirs, key);
        const auto equal = [](const std::string* x, const std::string* y) { return x && y ? *x == *y : x == y; };
        if (equal(o, t) || equal(t, b)) continue;
        if (!equal(o, b)) {
            conflicts.push_back(what + key);
            continue;
        }
        const auto it = std::find_if(out.begin(), out.end(), [&](const auto& field) { return field.first == key; });
        if (!t) out.erase(it);
        else if (it == out.end()) out.emplace_back(key, *t);
        else it->second = *t;
    }
}

std::string nameOf(const Entity& e) { return "object " + std::to_string(e.id) + " '" + e.name + "'"; }

Entity mergeEntity(const Entity& base, const Entity& ours, const Entity& theirs, std::vector<std::string>& conflicts) {
    Entity out = ours;
    const std::string what = nameOf(ours) + ": ";
    value(base.parent, out.parent, theirs.parent, what + "parent", conflicts);
    value(base.name, out.name, theirs.name, what + "name", conflicts);
    value(base.kind, out.kind, theirs.kind, what + "kind", conflicts);
    value(base.position, out.position, theirs.position, what + "position", conflicts);
    value(base.rotation, out.rotation, theirs.rotation, what + "rotation", conflicts);
    value(base.scale, out.scale, theirs.scale, what + "scale", conflicts);
    value(base.color, out.color, theirs.color, what + "color", conflicts);
    value(base.flags, out.flags, theirs.flags, what + "flags", conflicts);
    value(base.folder, out.folder, theirs.folder, what + "folder", conflicts);
    value(base.layer, out.layer, theirs.layer, what + "layer", conflicts);
    value(base.model, out.model, theirs.model, what + "model", conflicts);
    std::string link = out.prefab ? out.prefab.text() : std::string();
    value(base.prefab ? base.prefab.text() : std::string(), link, theirs.prefab ? theirs.prefab.text() : std::string(), what + "prefab", conflicts);
    out.prefab = {};
    if (!link.empty()) PrefabLink::parse(link, out.prefab);
    textFields(base.fields, out.fields, theirs.fields, what + "field ", conflicts);
    // Which values were changed after placing: a set, so each side's marks are added and removed on their own
    for (const std::string& mark : theirs.overrides)
        if (!base.hasOverride(mark) && !out.hasOverride(mark)) out.overrides.push_back(mark);
    std::erase_if(out.overrides, [&](const std::string& mark) { return base.hasOverride(mark) && !theirs.hasOverride(mark); });
    return out;
}

bool unchanged(const Entity& a, const Entity& b) { return entityBlock(a) == entityBlock(b); }

} // namespace

namespace {

using Lines = std::vector<std::pair<std::string, std::string>>;

std::vector<SceneChange::Line> diffLines(const Lines& before, const Lines& after) {
    std::map<std::string, std::string> was(before.begin(), before.end());
    std::vector<SceneChange::Line> out;
    for (const auto& [key, value] : after) {
        const auto it = was.find(key);
        if (it == was.end()) out.push_back({key, {}, value});
        else {
            if (it->second != value) out.push_back({key, it->second, value});
            was.erase(it);
        }
    }
    for (const auto& [key, value] : before)
        if (was.count(key)) out.push_back({key, value, {}});
    return out;
}

} // namespace

std::vector<SceneChange> diffScenes(const Scene& before, const Scene& after) {
    std::vector<SceneChange> out;
    if (auto lines = diffLines(environmentLines(before.environment), environmentLines(after.environment)); !lines.empty())
        out.push_back({0, SceneChange::Kind::Changed, {}, std::move(lines)});
    // By id in a map: a scene can hold thousands of objects
    std::map<u32, const Entity*> was;
    for (const Entity& e : before.entities) was.emplace(e.id, &e);
    for (const Entity& e : after.entities) {
        const auto it = was.find(e.id);
        if (it == was.end()) out.push_back({e.id, SceneChange::Kind::Added, e.name, {}});
        else {
            if (auto lines = diffLines(entityLines(*it->second), entityLines(e)); !lines.empty())
                out.push_back({e.id, SceneChange::Kind::Changed, e.name, std::move(lines)});
            was.erase(it);
        }
    }
    for (const Entity& e : before.entities)
        if (was.count(e.id)) out.push_back({e.id, SceneChange::Kind::Removed, e.name, {}});
    return out;
}

MergedScene mergeScenes(const Scene& base, const Scene& ours, const Scene& theirs) {
    MergedScene result;
    Scene& out = result.scene;
    out.environment = ours.environment;
    Environment& env = out.environment;
    const Environment &b = base.environment, &t = theirs.environment;
    auto& conflicts = result.conflicts;
    value(b.sunDirection, env.sunDirection, t.sunDirection, "environment: sun direction", conflicts);
    value(b.sunColor, env.sunColor, t.sunColor, "environment: sun color", conflicts);
    value(b.skyColor, env.skyColor, t.skyColor, "environment: sky color", conflicts);
    value(b.groundColor, env.groundColor, t.groundColor, "environment: ground color", conflicts);
    value(b.fogColor, env.fogColor, t.fogColor, "environment: fog color", conflicts);
    value(b.fogDensity, env.fogDensity, t.fogDensity, "environment: fog density", conflicts);
    value(b.hdri, env.hdri, t.hdri, "environment: hdri", conflicts);
    value(b.hdriIntensity, env.hdriIntensity, t.hdriIntensity, "environment: hdri intensity", conflicts);
    value(b.hdriRotation, env.hdriRotation, t.hdriRotation, "environment: hdri rotation", conflicts);
    textFields(b.post, env.post, t.post, "environment: post ", conflicts);

    // Ids for what theirs added where ours added another object
    u32 next = std::max({base.nextId, ours.nextId, theirs.nextId});
    for (const Scene* s : {&base, &ours, &theirs})
        for (const Entity& e : s->entities) next = std::max(next, e.id + 1);
    std::map<u32, u32> renumbered;
    for (const Entity& e : theirs.entities)
        if (const Entity* mine = ours.find(e.id); mine && !base.find(e.id) && !unchanged(*mine, e)) renumbered[e.id] = next++;
    const auto mapped = [&](u32 id) {
        const auto it = renumbered.find(id);
        return it == renumbered.end() ? id : it->second;
    };
    // Theirs as it reads with the new ids (references of type "id" in the fields of kinds that are known, too)
    Scene other = theirs;
    for (Entity& e : other.entities) {
        e.id = mapped(e.id);
        e.parent = mapped(e.parent);
        if (e.prefab) e.prefab.instance = mapped(e.prefab.instance);
        for (auto& [key, text] : e.fields)
            if (const KindField* f = findKindField(e.kind, key); f && f->type == "id")
                for (const auto& [from, to] : renumbered)
                    if (text == std::to_string(from)) {
                        text = std::to_string(to);
                        break;
                    }
    }

    for (const Entity& mine : ours.entities) {
        const Entity *old = base.find(mine.id), *their = other.find(mine.id);
        if (their) out.entities.push_back(old ? mergeEntity(*old, mine, *their, conflicts) : mine);
        else if (!old) out.entities.push_back(mine); // added by us
        else if (!unchanged(*old, mine)) {
            conflicts.push_back(nameOf(mine) + ": deleted by theirs, changed by ours (kept)");
            out.entities.push_back(mine);
        }
    }
    for (const Entity& their : other.entities) {
        if (ours.find(their.id)) continue;
        const Entity* old = base.find(their.id);
        if (!old) out.entities.push_back(their); // added by them
        else if (!unchanged(*old, their)) {
            conflicts.push_back(nameOf(their) + ": deleted by ours, changed by theirs (kept)");
            out.entities.push_back(their);
        }
    }
    out.nextId = next;

    // One side put something under an object the other deleted, or each put one of two objects under the other
    for (Entity& e : out.entities) {
        if (!e.parent) continue;
        if (!out.find(e.parent)) {
            conflicts.push_back(nameOf(e) + ": its parent was deleted (moved to the top level)");
            e.parent = 0;
            continue;
        }
        std::set<u32> seen{e.id};
        for (const Entity* up = out.find(e.parent); up; up = up->parent ? out.find(up->parent) : nullptr)
            if (!seen.insert(up->id).second) {
                conflicts.push_back(nameOf(e) + ": parents go in a circle (moved to the top level)");
                e.parent = 0;
                break;
            }
    }
    return result;
}

int mergeSceneFiles(const std::string& base, const std::string& ours, const std::string& theirs) {
    Scene scenes[3];
    const std::string* paths[3] = {&base, &ours, &theirs};
    for (int i = 0; i < 3; ++i) {
        std::string error;
        std::vector<std::string> warnings;
        if (!loadScene(*paths[i], scenes[i], error, &warnings)) {
            std::printf("MERGE cannot read %s: %s\n", paths[i]->c_str(), error.c_str());
            return 2;
        }
        if (!warnings.empty()) {
            std::printf("MERGE %s: %s\n", paths[i]->c_str(), warnings.front().c_str());
            return 2;
        }
    }
    const MergedScene merged = mergeScenes(scenes[0], scenes[1], scenes[2]);
    std::string error;
    if (!saveScene(ours, merged.scene, error)) {
        std::printf("MERGE cannot write %s: %s\n", ours.c_str(), error.c_str());
        return 2;
    }
    for (const std::string& conflict : merged.conflicts) std::printf("CONFLICT %s\n", conflict.c_str());
    return merged.conflicts.empty() ? 0 : 1;
}

} // namespace mkrender::tool
