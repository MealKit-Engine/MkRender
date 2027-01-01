#include "Prefab.h"

#include "SceneEdit.h"
#include "SubScene.h"

#include <algorithm>
#include <set>

namespace mkrender::tool {
namespace {

constexpr const char* kRemoved = "removed:";

using Lines = std::vector<std::pair<std::string, std::string>>;

const std::string* find(const Lines& lines, const std::string& key) {
    for (const auto& [k, v] : lines)
        if (k == key) return &v;
    return nullptr;
}

bool sameInstance(const Entity& a, const Entity& b) { return a.prefab && a.prefab.instance == b.prefab.instance && a.prefab.file == b.prefab.file; }

bool set(Scene& scene, u32 id, const std::string& key, const std::string& value) { return SceneEdit::applyOp(scene, {OpType::Set, id, key, value, 0}); }
bool unset(Scene& scene, u32 id, const std::string& key) { return SceneEdit::applyOp(scene, {OpType::Unset, id, key, {}, 0}); }

u32 removedItem(const std::string& name) { return name.rfind(kRemoved, 0) == 0 ? static_cast<u32>(std::strtoul(name.c_str() + std::string(kRemoved).size(), nullptr, 10)) : 0; }

// What is the instance's own, not the prefab's: how the scene's lists sort it, and where its top objects stand and how they are called
bool ownKey(const Entity& item, const std::string& key) {
    if (item.id == kSceneItem) return true; // the group over a placed scene isn't in the file
    if (key == "id" || key == "folder" || key == "layer" || key == "prefab" || key.rfind("override ", 0) == 0) return true;
    if (!item.parent && (key == "position" || key == "rotation" || key == "name" || key == "parent")) return true;
    return item.is(kKindProbe) && key == "field bake"; // the file baked at this place
}

// prefab object -> scene object of one instance
std::map<u32, u32> itemsOf(const Scene& scene, const Entity& e) {
    std::map<u32, u32> items;
    for (const Entity& o : scene.entities)
        if (sameInstance(o, e)) items.try_emplace(o.prefab.item, o.id);
    return items;
}

// The lines the object of a prefab object should have, without the ones of its own
Lines wantedLines(const Entity& item, const std::map<u32, u32>& items) {
    Lines lines;
    for (auto& [key, value] : entityLines(item)) {
        if (ownKey(item, key)) continue;
        if (key == "parent") {
            const auto parent = items.find(item.parent);
            if (parent == items.end()) continue; // gone from the instance
            value = std::to_string(parent->second);
        }
        lines.emplace_back(key, std::move(value));
    }
    return lines;
}

// The lines that differ from the prefab object's: key and what it should be (nullptr: the line shouldn't be there)
std::vector<std::pair<std::string, const std::string*>> differing(const Entity& e, const Entity& item, const Lines& wanted, const std::map<u32, u32>& items) {
    std::vector<std::pair<std::string, const std::string*>> out;
    const Lines now = entityLines(e);
    for (const auto& [key, value] : wanted) {
        const std::string* has = find(now, key);
        if (!has || *has != value) out.emplace_back(key, &value);
    }
    for (const auto& [key, value] : now) {
        if (ownKey(item, key) || find(wanted, key)) continue;
        if (key == "parent" && !items.count(item.parent)) continue;
        out.emplace_back(key, nullptr);
    }
    return out;
}

// The names of what differs; items: itemsOf e's instance
std::vector<std::string> differencesIn(const Entity& e, const Scene& prefab, const std::map<u32, u32>& items) {
    std::vector<std::string> names;
    const Entity* item = e.prefab ? prefab.find(e.prefab.item) : nullptr;
    if (!item) return names;
    const Lines wanted = wantedLines(*item, items);
    for (const auto& [key, value] : differing(e, *item, wanted, items)) names.push_back(overrideName(key));
    return names;
}

Quat inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// Where a new top object of the prefab goes: as it stands to another top object in the prefab
Transform placeOf(const Scene& scene, const Entity& item, const Scene& prefab, const std::map<u32, u32>& items) {
    const Transform local{item.position, item.rotation, item.scale};
    for (const Entity& other : prefab.entities) {
        const auto at = items.find(other.id);
        if (other.parent || at == items.end()) continue;
        const Transform there = worldTransform(scene, *scene.find(at->second));
        const Quat turn = normalizeQuat(mul(there.rotation, inverse(other.rotation)));
        return {there.position + rotate(turn, item.position - other.position), normalizeQuat(mul(turn, item.rotation)), item.scale};
    }
    return local;
}

void removeEntity(Scene& scene, u32 id) {
    for (size_t i = 0; i < scene.entities.size(); ++i) // whatever is still under it stays where it is, at the top level
        if (scene.entities[i].parent == id) {
            const Transform world = worldTransform(scene, scene.entities[i]);
            scene.entities[i].parent = 0;
            setWorldTransform(scene, scene.entities[i], world);
        }
    std::erase_if(scene.entities, [&](const Entity& e) { return e.id == id; });
}

} // namespace

std::string overrideName(const std::string& key) { return key.rfind("field ", 0) == 0 ? "field:" + key.substr(6) : key; }
std::string overrideKey(const std::string& name) { return name.rfind("field:", 0) == 0 ? "field " + name.substr(6) : name; }

// ---------------------------------------------------------------- Prefab files

PrefabLibrary::Entry& PrefabLibrary::entry(const std::string& file) {
    const auto [it, fresh] = m_entries.try_emplace(file);
    Entry& e = it->second; // a map's entries stay where they are while more come
    if (!fresh) return e;
    std::string text;
    if (!m_read || !m_read(file, text)) {
        e.error = "cannot read " + file;
        return e;
    }
    std::vector<std::string> dropped;
    if (!readSource(file, std::move(text), e.scene, e.error, &dropped)) return e;
    e.drops = !dropped.empty();
    e.reading = true;
    for (const std::string& inner : prefabsOf(e.scene)) {
        const Entry& held = entry(inner);
        if (held.reading) {
            e.error = file + " holds itself (through " + inner + ")";
            e.loops = true;
        } else if (held.loops) {
            e.error = held.error;
            e.loops = true;
        } else if (held.ok) {
            e.stale |= updateFromPrefab(e.scene, inner, held.scene) > 0 || held.stale;
        } else {
            e.error = held.error;
        }
    }
    e.reading = false;
    e.ok = true;
    return e;
}

const Scene* PrefabLibrary::get(const std::string& file) {
    const Entry& e = entry(file);
    return e.ok ? &e.scene : nullptr;
}

const std::string& PrefabLibrary::error(const std::string& file) { return entry(file).error; }
bool PrefabLibrary::stale(const std::string& file) { return entry(file).stale; }
bool PrefabLibrary::holdsItself(const std::string& file) { return entry(file).loops; }
bool PrefabLibrary::dropsLines(const std::string& file) { return entry(file).drops; }
std::vector<std::string> PrefabLibrary::uses(const std::string& file) { return prefabsOf(entry(file).scene); }

std::string PrefabLibrary::variantOf(const std::string& file) {
    const Scene* prefab = get(file);
    if (!prefab || prefab->entities.empty()) return {};
    const Entity* first = nullptr;
    for (const Entity& e : prefab->entities) {
        if (e.parent) continue;
        if (!e.prefab || (first && !sameInstance(e, *first))) return {};
        first = &e;
    }
    return first ? first->prefab.file : std::string();
}

// ---------------------------------------------------------------- Instances

std::vector<std::string> prefabsOf(const Scene& scene) {
    std::vector<std::string> files;
    for (const Entity& e : scene.entities)
        if (e.prefab && std::find(files.begin(), files.end(), e.prefab.file) == files.end()) files.push_back(e.prefab.file);
    return files;
}

std::vector<u32> instanceOf(const Scene& scene, const Entity& e) {
    std::vector<u32> ids;
    for (const Entity& o : scene.entities)
        if (sameInstance(o, e)) ids.push_back(o.id);
    return ids;
}

bool isInstanceRoot(const Entity& e, const Scene& prefab) {
    const Entity* item = e.prefab ? prefab.find(e.prefab.item) : nullptr;
    return item && !item->parent;
}

int updateFromPrefab(Scene& scene, const std::string& file, const Scene& prefab, const std::function<u32()>& allocate) {
    std::map<u32, u32> instances; // number -> one of its objects
    for (const Entity& e : scene.entities)
        if (e.prefab.file == file) instances.try_emplace(e.prefab.instance, e.id);
    int changed = 0;
    for (const auto& [number, member] : instances) {
        const Entity some = *scene.find(member);
        std::map<u32, u32> items = itemsOf(scene, some);
        if (items.empty()) continue; // a broken file: the id belongs to another object too
        std::set<u32> removed;
        for (const auto& [item, id] : items)
            for (const std::string& name : scene.find(id)->overrides)
                if (const u32 gone = removedItem(name)) removed.insert(gone);

        // Objects the prefab got since, parents first whatever their order in the file
        for (bool more = true; more;) {
            more = false;
            for (const Entity& item : prefab.entities) {
                if (items.count(item.id) || removed.count(item.id) || (item.parent && !items.count(item.parent))) continue;
                Entity e = item;
                e.id = allocate ? allocate() : scene.nextId;
                if (!e.id) continue; // a session without free ids: the next update
                e.prefab = {number, item.id, file};
                e.overrides.clear();
                e.folder.clear();
                e.layer.clear();
                if (item.parent) {
                    e.parent = items[item.parent];
                } else {
                    const Transform at = placeOf(scene, item, prefab, items);
                    const Entity& beside = *scene.find(items.begin()->second);
                    e.parent = isInstanceRoot(beside, prefab) ? beside.parent : 0;
                    e.folder = e.parent ? std::string() : beside.folder;
                    setWorldTransform(scene, e, at);
                }
                scene.nextId = std::max(scene.nextId, e.id + 1);
                items[item.id] = e.id;
                scene.entities.push_back(std::move(e));
                ++changed;
                more = true;
            }
        }

        for (const u32 id : instanceOf(scene, some)) {
            const Entity& e = *scene.find(id);
            const Entity* item = prefab.find(e.prefab.item);
            if (!item) { // the prefab no longer has it
                removeEntity(scene, id);
                ++changed;
                continue;
            }
            const Entity before = e;
            const Lines wanted = wantedLines(*item, items);
            bool any = false;
            for (const auto& [key, value] : differing(before, *item, wanted, items)) {
                if (before.hasOverride(overrideName(key))) continue;
                any |= value ? set(scene, id, key, *value) : unset(scene, id, key);
            }
            changed += any;
        }
    }
    return changed;
}

std::vector<std::string> differences(const Scene& scene, const Entity& e, const Scene& prefab) { return differencesIn(e, prefab, itemsOf(scene, e)); }

bool differs(const Scene& scene, const Entity& e, const Scene& prefab, const std::string& lineKey) {
    const std::vector<std::string> names = differences(scene, e, prefab);
    return std::find(names.begin(), names.end(), overrideName(lineKey)) != names.end();
}

bool revertOverride(Scene& scene, u32 id, const std::string& name, const Scene& prefab, const std::function<u32()>& allocate) {
    const Entity* e = scene.find(id);
    if (!e || !e->prefab || !e->hasOverride(name)) return false;
    const std::string file = e->prefab.file;
    unset(scene, id, "override " + name);
    updateFromPrefab(scene, file, prefab, allocate);
    return true;
}

bool applyOverride(Scene& scene, u32 id, const std::string& name, Scene& prefab, PrefabLibrary& library) {
    const Entity* e = scene.find(id);
    if (!e || !e->prefab || !e->hasOverride(name)) return false;
    if (const u32 gone = removedItem(name)) {
        std::vector<Entity> were;
        for (const u32 sub : subtree(prefab, gone)) were.push_back(*prefab.find(sub));
        std::erase_if(prefab.entities, [&](const Entity& p) { return std::any_of(were.begin(), were.end(), [&](const Entity& w) { return w.id == p.id; }); });
        for (const auto& [holder, mark] : removedMarks(prefab, were, library)) set(prefab, holder, "override " + mark, {});
        unset(scene, id, "override " + name);
        return true;
    }
    const Entity* item = prefab.find(e->prefab.item);
    if (!item) return false;
    const std::string key = overrideKey(name);
    const Lines lines = entityLines(*e);
    const std::string* value = find(lines, key);
    if (key == "parent" && value) { // only within the instance
        const Entity* parent = scene.find(e->parent);
        if (!parent || !sameInstance(*parent, *e) || !set(prefab, item->id, key, std::to_string(parent->prefab.item))) return false;
    } else if (value ? !set(prefab, item->id, key, *value) : !unset(prefab, item->id, key)) {
        return false;
    }
    if (item->prefab) // it is another prefab's object there: changed or not, seen from that one
        if (const Scene* base = library.get(item->prefab.file)) {
            if (differs(prefab, *item, *base, key)) set(prefab, item->id, "override " + name, {});
            else unset(prefab, item->id, "override " + name);
        }
    unset(scene, id, "override " + name);
    return true;
}

std::vector<u32> addedTo(const Scene& scene, const Entity& e) {
    std::vector<u32> ids;
    for (const Entity& o : scene.entities) {
        const Entity* parent = o.parent ? scene.find(o.parent) : nullptr;
        if (parent && sameInstance(*parent, e) && !sameInstance(o, e)) ids.push_back(o.id);
    }
    return ids;
}

void applyInstance(Scene& scene, const Entity& e, Scene& prefab, PrefabLibrary& library) {
    const Entity some = e; // the scene's objects change below
    for (const u32 root : addedTo(scene, some)) {
        std::vector<Entity> copies;
        std::map<u32, u32> to; // scene object -> prefab object
        for (const u32 id : subtree(scene, root)) {
            const Entity& o = *scene.find(id);
            if (sameInstance(o, some)) continue; // the instance's own object, moved under the new one
            copies.push_back(o);
            to[id] = prefab.nextId++;
        }
        const u32 under = scene.find(scene.find(root)->parent)->prefab.item;
        for (Entity& c : copies) {
            const u32 parent = c.id == root ? under : to.count(c.parent) ? to[c.parent] : under;
            c.id = to[c.id];
            c.parent = parent;
            c.folder.clear();
            c.layer.clear();
        }
        relinkCopies(copies, scene);
        for (Entity& c : copies) prefab.entities.push_back(std::move(c));
        for (const auto& [id, item] : to) {
            Entity& o = *scene.find(id);
            o.prefab = {some.prefab.instance, item, some.prefab.file};
            o.overrides.clear();
        }
    }
    for (const u32 id : instanceOf(scene, some))
        for (const std::string& name : std::vector<std::string>(scene.find(id)->overrides)) applyOverride(scene, id, name, prefab, library);
}

std::vector<std::pair<u32, std::string>> removedMarks(const Scene& scene, const std::vector<Entity>& gone, PrefabLibrary& library) {
    std::vector<std::pair<u32, std::string>> marks;
    for (const Entity& g : gone) {
        const Scene* prefab = g.prefab ? library.get(g.prefab.file) : nullptr;
        if (!prefab) continue;
        const std::map<u32, u32> items = itemsOf(scene, g);
        if (items.empty()) continue; // the whole instance is gone
        const auto mark = [&](u32 number) {
            const Entity* item = prefab->find(number);
            if (!item) return;
            const auto holder = item->parent ? items.find(item->parent) : items.begin(); // under what it was; a top object: any that is left
            if (holder != items.end()) marks.emplace_back(holder->second, kRemoved + std::to_string(number));
        };
        mark(g.prefab.item);
        for (const std::string& name : g.overrides) // it held the marks of other top objects
            if (const u32 number = removedItem(name)) mark(number);
    }
    return marks;
}

// ---------------------------------------------------------------- Whole scenes

int updateScene(Scene& scene, PrefabLibrary& library, std::vector<std::string>* problems, const std::function<u32()>& allocate) {
    int changed = 0;
    for (const std::string& file : prefabsOf(scene)) {
        const Scene* prefab = library.get(file);
        if (problems && !library.error(file).empty()) problems->push_back(library.error(file));
        if (prefab && !library.holdsItself(file)) changed += updateFromPrefab(scene, file, *prefab, allocate);
    }
    return changed;
}

std::vector<std::string> checkLinks(const Scene& scene, PrefabLibrary& library) {
    std::vector<std::string> problems;
    for (const std::string& file : prefabsOf(scene)) {
        if (!library.error(file).empty()) problems.push_back(library.error(file));
        const Scene* prefab = library.get(file);
        if (!prefab || library.holdsItself(file)) continue;
        std::map<u32, std::map<u32, u32>> instances; // of each instance once: a placed scene can have thousands of objects
        for (const Entity& e : scene.entities)
            if (e.prefab.file == file) instances[e.prefab.instance].try_emplace(e.prefab.item, e.id);
        for (const Entity& e : scene.entities) {
            if (e.prefab.file != file) continue;
            const std::string who = "object " + std::to_string(e.id) + " '" + e.name + "'";
            if (!prefab->find(e.prefab.item)) {
                problems.push_back(who + ": " + file + " no longer has it (its object " + std::to_string(e.prefab.item) + ")");
                continue;
            }
            for (const std::string& name : differencesIn(e, *prefab, instances[e.prefab.instance]))
                if (!e.hasOverride(name)) problems.push_back(who + ": " + name + " is not what " + file + " has, and no override line says so");
        }
        Scene copy = scene;
        const size_t before = copy.entities.size();
        updateFromPrefab(copy, file, *prefab);
        if (copy.entities.size() > before) problems.push_back(file + " has " + std::to_string(copy.entities.size() - before) + " object(s) its instances lack");
    }
    return problems;
}

} // namespace mkrender::tool
