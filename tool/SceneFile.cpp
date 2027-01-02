#include "SceneFile.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

namespace mkrender::tool {
namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

bool readFloats(const char* text, f32* out, int count) {
    const char* p = text;
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(p, &end);
        if (end == p) return false;
        p = end;
    }
    return true;
}

bool readVec3(const char* text, Vec3& v) {
    f32 f[3];
    if (!readFloats(text, f, 3)) return false;
    v = {f[0], f[1], f[2]};
    return true;
}

bool validKindName(const char* text) {
    if (!std::isalpha(static_cast<unsigned char>(*text))) return false;
    for (const char* p = text; *p; ++p)
        if (!std::isalnum(static_cast<unsigned char>(*p)) && *p != '_') return false;
    return true;
}

// PostFields in declaration order with their default text (modules/scene Scene.h)
const TextFields& postDefaults() {
    static const TextFields d = {{"toneMapping", "true"}, {"neutral", "false"}, {"punchy", "true"},      {"exposure", "0"},   {"lut", ""},
                                 {"bloomIntensity", "0.25"}, {"bloomThreshold", "1"}, {"bloomTint", "1 1 1"},
                                 {"vignette", "0"},      {"vignetteSmoothness", "0.5"}, {"grain", "0"}, {"chromaticAberration", "0"},
                                 {"heightFogDensity", "0"}, {"heightFogBase", "0"}, {"heightFogFalloff", "0.5"}, {"heightFogMaxOpacity", "0.92"}};
    return d;
}

Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
f32 safeDiv(f32 a, f32 b) { return b > 1e-6f || b < -1e-6f ? a / b : a; }

Transform combine(const Transform& parent, const Transform& local) {
    const Vec3 scaled{local.position.x * parent.scale.x, local.position.y * parent.scale.y, local.position.z * parent.scale.z};
    return {parent.position + rotate(parent.rotation, scaled), normalizeQuat(mul(parent.rotation, local.rotation)),
            {parent.scale.x * local.scale.x, parent.scale.y * local.scale.y, parent.scale.z * local.scale.z}};
}

void line(std::string& out, const char* key, const std::string& value) {
    out += key;
    out += ' ';
    out += value;
    out += '\n';
}

} // namespace

std::string Entity::field(const std::string& key) const {
    for (const auto& [k, v] : fields)
        if (k == key) return v;
    return {};
}

bool Entity::hasOverride(const std::string& name) const { return std::find(overrides.begin(), overrides.end(), name) != overrides.end(); }

std::string PrefabLink::text() const { return std::to_string(instance) + " " + std::to_string(item) + " " + file; }

bool PrefabLink::parse(const std::string& text, PrefabLink& out) {
    char* end = nullptr;
    PrefabLink link;
    link.instance = static_cast<u32>(std::strtoul(text.c_str(), &end, 10));
    if (*end != ' ') return false;
    link.item = static_cast<u32>(std::strtoul(end, &end, 10));
    if (*end != ' ' || !end[1] || !link.instance || !link.item) return false;
    link.file = end + 1;
    out = std::move(link);
    return true;
}

void Entity::setField(const std::string& key, const std::string& value) {
    for (auto& [k, v] : fields)
        if (k == key) {
            v = value;
            return;
        }
    fields.emplace_back(key, value);
}

std::string Environment::postValue(const std::string& key) const {
    for (const auto& [k, v] : post)
        if (k == key) return v;
    for (const auto& [k, v] : postDefaults())
        if (k == key) return v;
    return {};
}

void Environment::setPost(const std::string& key, const std::string& value) {
    for (auto& [k, v] : post)
        if (k == key) {
            v = value;
            return;
        }
    post.emplace_back(key, value);
}

Entity& Scene::add(const std::string& kind, const std::string& name) {
    Entity e;
    e.id = nextId++;
    e.kind = kind;
    e.name = name;
    entities.push_back(e);
    return entities.back();
}

int Scene::indexOf(u32 id) const {
    for (size_t i = 0; i < entities.size(); ++i)
        if (entities[i].id == id) return static_cast<int>(i);
    return -1;
}

Entity* Scene::find(u32 id) {
    const int i = indexOf(id);
    return i >= 0 ? &entities[static_cast<size_t>(i)] : nullptr;
}

const Entity* Scene::find(u32 id) const {
    const int i = indexOf(id);
    return i >= 0 ? &entities[static_cast<size_t>(i)] : nullptr;
}

Quat mul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat normalizeQuat(Quat q) {
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return len > 1e-12f ? Quat{q.x / len, q.y / len, q.z / len, q.w / len} : Quat{};
}

Transform worldTransform(const Scene& scene, const Entity& e) {
    Transform t{e.position, e.rotation, e.scale};
    u32 parentId = e.parent;
    for (size_t depth = 0; parentId && depth <= scene.entities.size(); ++depth) {
        const Entity* parent = scene.find(parentId);
        if (!parent) break;
        t = combine({parent->position, parent->rotation, parent->scale}, t);
        parentId = parent->parent;
    }
    return t;
}

void setWorldTransform(const Scene& scene, Entity& e, const Transform& world) {
    const Entity* parent = e.parent ? scene.find(e.parent) : nullptr;
    if (!parent) {
        e.position = world.position;
        e.rotation = world.rotation;
        e.scale = world.scale;
        return;
    }
    const Transform p = worldTransform(scene, *parent);
    const Quat inv = conjugate(p.rotation);
    const Vec3 rel = rotate(inv, world.position - p.position);
    e.position = {safeDiv(rel.x, p.scale.x), safeDiv(rel.y, p.scale.y), safeDiv(rel.z, p.scale.z)};
    e.rotation = normalizeQuat(mul(inv, world.rotation));
    e.scale = {safeDiv(world.scale.x, p.scale.x), safeDiv(world.scale.y, p.scale.y), safeDiv(world.scale.z, p.scale.z)};
}

bool isDescendant(const Scene& scene, u32 id, u32 ancestor) {
    for (size_t depth = 0; id && depth <= scene.entities.size(); ++depth) {
        if (id == ancestor) return true;
        const Entity* e = scene.find(id);
        if (!e) return false;
        id = e->parent;
    }
    return false;
}

std::vector<u32> subtree(const Scene& scene, u32 id) {
    std::vector<u32> ids;
    for (const Entity& e : scene.entities)
        if (isDescendant(scene, e.id, id)) ids.push_back(e.id);
    return ids;
}

std::string floatText(f32 v) {
    if (v == 0.0f) v = 0.0f; // -0 becomes 0
    char buf[32];
    const std::to_chars_result r = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, r.ptr);
}

std::string floatsText(const f32* v, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        if (i) out += ' ';
        out += floatText(v[i]);
    }
    return out;
}

bool parseColorText(const std::string& text, u8 rgba[4]) {
    if (text.size() != 7 && text.size() != 9) return false;
    if (text[0] != '#') return false;
    const unsigned long v = std::strtoul(text.c_str() + 1, nullptr, 16);
    if (text.size() == 7) {
        rgba[0] = static_cast<u8>(v >> 16);
        rgba[1] = static_cast<u8>(v >> 8);
        rgba[2] = static_cast<u8>(v);
        rgba[3] = 255;
    } else {
        rgba[0] = static_cast<u8>(v >> 24);
        rgba[1] = static_cast<u8>(v >> 16);
        rgba[2] = static_cast<u8>(v >> 8);
        rgba[3] = static_cast<u8>(v);
    }
    return true;
}

std::string colorText(const u8 c[4]) {
    char buf[16];
    if (c[3] == 255) std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", c[0], c[1], c[2]);
    else std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", c[0], c[1], c[2], c[3]);
    return buf;
}

std::string entitiesText(const std::vector<Entity>& entities);

std::string writeScene(const Scene& scene) {
    const Environment& env = scene.environment;
    std::string out = "# MealKit scene\n@format scene " + std::to_string(kSceneFormatVersion) + "\n\n";
    line(out, "sun", floatsText(&env.sunDirection.x, 3));
    line(out, "sunColor", floatsText(&env.sunColor.x, 3));
    line(out, "sky", floatsText(&env.skyColor.x, 3));
    line(out, "groundColor", floatsText(&env.groundColor.x, 3));
    const f32 fog[4] = {env.fogColor.x, env.fogColor.y, env.fogColor.z, env.fogDensity};
    line(out, "fog", floatsText(fog, 4));
    if (!env.hdri.empty()) {
        line(out, "hdri", env.hdri);
        line(out, "hdriIntensity", floatText(env.hdriIntensity));
        line(out, "hdriRotation", floatText(env.hdriRotation));
    }
    for (const auto& [key, value] : postDefaults()) out += "post " + key + " " + env.postValue(key) + "\n";
    return out + entitiesText(scene.entities);
}

std::string entitiesText(const std::vector<Entity>& entities) {
    std::string out;
    for (const Entity& e : entities) {
        out += "\nentity\nid " + std::to_string(e.id) + "\nname " + e.name + "\nkind " + e.kind + "\n";
        if (e.parent) out += "parent " + std::to_string(e.parent) + "\n";
        if (!e.folder.empty()) out += "folder " + e.folder + "\n";
        if (!e.layer.empty()) out += "layer " + e.layer + "\n";
        if (e.prefab) out += "prefab " + e.prefab.text() + "\n";
        for (const std::string& name : e.overrides) out += "override " + name + "\n";
        line(out, "position", floatsText(&e.position.x, 3));
        line(out, "rotation", floatsText(&e.rotation.x, 4));
        line(out, "scale", floatsText(&e.scale.x, 3));
        if (!e.model.empty()) line(out, "model", e.model);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "color %08X\nflags %u\n", e.color, e.flags);
        out += buf;
        for (const auto& [key, value] : e.fields) out += "field " + key + " " + value + "\n";
        out += "end\n";
    }
    return out;
}

std::string entityBlock(const Entity& e) {
    const std::string text = entitiesText({e});
    return text.substr(1); // without the blank line that separates entities
}

std::vector<std::pair<std::string, std::string>> entityLines(const Entity& e) {
    std::vector<std::pair<std::string, std::string>> lines;
    lines.emplace_back("name", e.name);
    lines.emplace_back("kind", e.kind);
    if (e.parent) lines.emplace_back("parent", std::to_string(e.parent));
    if (!e.folder.empty()) lines.emplace_back("folder", e.folder);
    if (!e.layer.empty()) lines.emplace_back("layer", e.layer);
    if (e.prefab) lines.emplace_back("prefab", e.prefab.text());
    for (const std::string& name : e.overrides) lines.emplace_back("override " + name, std::string());
    lines.emplace_back("position", floatsText(&e.position.x, 3));
    lines.emplace_back("rotation", floatsText(&e.rotation.x, 4));
    lines.emplace_back("scale", floatsText(&e.scale.x, 3));
    if (!e.model.empty()) lines.emplace_back("model", e.model);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", e.color);
    lines.emplace_back("color", buf);
    lines.emplace_back("flags", std::to_string(e.flags));
    for (const auto& [key, value] : e.fields) lines.emplace_back("field " + key, value);
    return lines;
}

std::vector<std::pair<std::string, std::string>> environmentLines(const Environment& env) {
    std::vector<std::pair<std::string, std::string>> lines;
    lines.emplace_back("sun", floatsText(&env.sunDirection.x, 3));
    lines.emplace_back("sunColor", floatsText(&env.sunColor.x, 3));
    lines.emplace_back("sky", floatsText(&env.skyColor.x, 3));
    lines.emplace_back("groundColor", floatsText(&env.groundColor.x, 3));
    const f32 fog[4] = {env.fogColor.x, env.fogColor.y, env.fogColor.z, env.fogDensity};
    lines.emplace_back("fog", floatsText(fog, 4));
    if (!env.hdri.empty()) {
        lines.emplace_back("hdri", env.hdri);
        lines.emplace_back("hdriIntensity", floatText(env.hdriIntensity));
        lines.emplace_back("hdriRotation", floatText(env.hdriRotation));
    }
    for (const auto& [key, value] : postDefaults()) lines.emplace_back("post " + key, env.postValue(key));
    return lines;
}

Transform combineTransforms(const Transform& parent, const Transform& local) {
    const Vec3 scaled{local.position.x * parent.scale.x, local.position.y * parent.scale.y, local.position.z * parent.scale.z};
    return {parent.position + rotate(parent.rotation, scaled), normalizeQuat(mul(parent.rotation, local.rotation)),
            {parent.scale.x * local.scale.x, parent.scale.y * local.scale.y, parent.scale.z * local.scale.z}};
}

void relinkCopies(std::vector<Entity>& copies, const Scene& from) {
    using Key = std::pair<u32, std::string>;
    std::map<Key, size_t> there, here;
    std::map<Key, u32> numbers;
    for (const Entity& e : from.entities)
        if (e.prefab) ++there[{e.prefab.instance, e.prefab.file}];
    for (const Entity& e : copies)
        if (e.prefab) {
            const Key key{e.prefab.instance, e.prefab.file};
            ++here[key];
            numbers.try_emplace(key, e.id);
        }
    for (Entity& e : copies) {
        if (!e.prefab) continue;
        const Key key{e.prefab.instance, e.prefab.file};
        if (here[key] >= there[key]) {
            e.prefab.instance = numbers[key];
        } else {
            e.prefab = {};
            e.overrides.clear();
        }
    }
}

std::vector<Entity> copyOut(const Scene& scene, const std::vector<u32>& roots) {
    std::vector<u32> ids;
    for (const Entity& e : scene.entities)
        for (u32 root : roots)
            if (e.id == root || isDescendant(scene, e.id, root)) {
                ids.push_back(e.id);
                break;
            }
    const auto newId = [&](u32 id) { return static_cast<u32>(std::find(ids.begin(), ids.end(), id) - ids.begin()) + 1; };
    std::vector<Entity> entities;
    for (u32 id : ids) {
        const Entity& source = *scene.find(id);
        Entity e = source;
        e.id = newId(id);
        if (std::find(roots.begin(), roots.end(), id) != roots.end()) {
            const Transform world = worldTransform(scene, source);
            e.position = world.position;
            e.rotation = world.rotation;
            e.scale = world.scale;
            e.parent = 0;
        } else {
            e.parent = newId(source.parent);
        }
        entities.push_back(std::move(e));
    }
    relinkCopies(entities, scene);
    return entities;
}

std::string writePrefab(const std::vector<Entity>& entities) {
    return "# MealKit prefab. Placed in scenes from MkRender's Assets panel\n@format prefab " + std::to_string(kPrefabFormatVersion) + "\n" + entitiesText(entities);
}

std::string writePrefab(const Scene& scene, const std::vector<u32>& roots) {
    const Entity* first = roots.empty() ? nullptr : scene.find(roots.front());
    if (!first) return {};
    Vec3 origin = worldTransform(scene, *first).position;
    origin.y = 0.0f; // heights above the y = 0 floor are kept
    std::vector<Entity> entities = copyOut(scene, roots);
    for (Entity& e : entities) {
        e.layer.clear(); // where it stands in a scene's lists isn't the prefab's
        if (e.parent) continue;
        e.position = e.position - origin;
        e.folder.clear();
    }
    return writePrefab(entities);
}

bool readPrefab(std::string text, Scene& out, std::string& error, std::vector<std::string>* warnings) {
    const size_t at = text.find("@format prefab");
    if (at == std::string::npos) {
        error = "not a prefab file";
        return false;
    }
    const size_t end = text.find('\n', at);
    text.replace(at, end == std::string::npos ? std::string::npos : end - at, "@format scene " + std::to_string(kSceneFormatVersion));
    return readScene(text, out, error, warnings);
}

bool loadPrefab(const std::string& path, Scene& out, std::string& error) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    return readPrefab(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), out, error);
}

std::vector<u32> placePrefab(Scene& scene, const Scene& prefab, const Transform& at, const std::vector<u32>& ids, const std::string& file) {
    std::vector<std::pair<u32, u32>> remap;
    for (size_t i = 0; i < prefab.entities.size(); ++i) remap.push_back({prefab.entities[i].id, i < ids.size() ? ids[i] : scene.nextId++});
    const auto mapped = [&](u32 id) {
        for (const auto& [from, to] : remap)
            if (from == id) return to;
        return 0u;
    };
    std::vector<u32> roots;
    std::vector<Entity> placed;
    for (const Entity& source : prefab.entities) {
        Entity e = source;
        e.id = mapped(source.id);
        if (source.parent) {
            e.parent = mapped(source.parent);
        } else {
            const Transform world = combineTransforms(at, {source.position, source.rotation, source.scale});
            e.position = world.position;
            e.rotation = world.rotation;
            e.scale = world.scale;
            roots.push_back(e.id);
        }
        placed.push_back(std::move(e));
    }
    if (file.empty()) {
        relinkCopies(placed, prefab); // a plain copy: what the prefab itself placed keeps its links
    } else {
        for (size_t i = 0; i < placed.size(); ++i) {
            placed[i].prefab = {placed.front().id, prefab.entities[i].id, file};
            placed[i].overrides.clear();
            placed[i].folder.clear(); // where it is in the other file's lists
            placed[i].layer.clear();
        }
    }
    for (Entity& e : placed) scene.entities.push_back(std::move(e));
    return roots;
}

bool readScene(const std::string& text, Scene& out, std::string& error, std::vector<std::string>* warnings) {
    Scene scene;
    Entity e;
    bool inEntity = false;
    int lineNo = 0;
    std::istringstream in(text);
    std::string raw;
    const auto warn = [&](const std::string& w) {
        if (warnings) warnings->push_back("line " + std::to_string(lineNo) + ": " + w);
    };
    while (std::getline(in, raw)) {
        ++lineNo;
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' ')) raw.pop_back();
        size_t start = raw.find_first_not_of(" \t");
        if (start == std::string::npos || raw[start] == '#') continue;
        std::string lineText = raw.substr(start);
        if (lineText[0] == '@') {
            unsigned version = 0;
            char kind[32] = {};
            if (std::sscanf(lineText.c_str(), "@format %31s %u", kind, &version) != 2 || std::strcmp(kind, "scene") != 0) {
                error = "line " + std::to_string(lineNo) + ": not a scene file";
                return false;
            }
            if (version > kSceneFormatVersion) warn("written in scene format " + std::to_string(version) + ", unknown keys are dropped");
            continue;
        }
        const size_t space = lineText.find(' ');
        const std::string key = lineText.substr(0, space);
        const std::string rest = space == std::string::npos ? std::string() : lineText.substr(space + 1);
        bool ok = true;
        if (key == "version") ok = true;
        else if (key == "entity") {
            ok = !inEntity;
            e = Entity{};
            inEntity = true;
        } else if (key == "end") {
            ok = inEntity;
            scene.entities.push_back(e);
            inEntity = false;
        } else if (inEntity) {
            if (key == "id") e.id = static_cast<u32>(std::strtoul(rest.c_str(), nullptr, 10));
            else if (key == "parent") e.parent = static_cast<u32>(std::strtoul(rest.c_str(), nullptr, 10));
            else if (key == "folder") e.folder = rest;
            else if (key == "layer") e.layer = rest;
            else if (key == "prefab") {
                if (!PrefabLink::parse(rest, e.prefab)) warn("a prefab link that can't be read dropped");
            }
            else if (key == "override") {
                ok = !rest.empty() && rest.find(' ') == std::string::npos;
                if (ok && !e.hasOverride(rest)) e.overrides.push_back(rest);
            }
            else if (key == "name") e.name = rest;
            else if (key == "kind") {
                ok = validKindName(rest.c_str());
                e.kind = rest;
            } else if (key == "field") {
                const size_t sp = rest.find(' ');
                const std::string path = rest.substr(0, sp);
                ok = !path.empty();
                e.fields.emplace_back(path, sp == std::string::npos ? std::string() : rest.substr(sp + 1));
            } else if (key == "position") ok = readVec3(rest.c_str(), e.position);
            else if (key == "rotation") {
                f32 q[4];
                ok = readFloats(rest.c_str(), q, 4);
                e.rotation = {q[0], q[1], q[2], q[3]};
            } else if (key == "scale") ok = readVec3(rest.c_str(), e.scale);
            else if (key == "color") e.color = static_cast<u32>(std::strtoul(rest.c_str(), nullptr, 16));
            else if (key == "flags") e.flags = static_cast<u32>(std::strtoul(rest.c_str(), nullptr, 10));
            else if (key == "model") e.model = rest;
            else warn("unknown entity key '" + key + "' dropped");
        } else {
            Environment& env = scene.environment;
            if (key == "sun") ok = readVec3(rest.c_str(), env.sunDirection);
            else if (key == "sunColor") ok = readVec3(rest.c_str(), env.sunColor);
            else if (key == "sky") ok = readVec3(rest.c_str(), env.skyColor);
            else if (key == "groundColor") ok = readVec3(rest.c_str(), env.groundColor);
            else if (key == "fog") {
                f32 v[4];
                ok = readFloats(rest.c_str(), v, 4);
                env.fogColor = {v[0], v[1], v[2]};
                env.fogDensity = v[3];
            } else if (key == "hdri") env.hdri = rest;
            else if (key == "hdriIntensity") ok = readFloats(rest.c_str(), &env.hdriIntensity, 1);
            else if (key == "hdriRotation") ok = readFloats(rest.c_str(), &env.hdriRotation, 1);
            else if (key == "post") {
                const size_t sp = rest.find(' ');
                const std::string field = rest.substr(0, sp);
                bool known = false;
                for (const auto& [k, v] : postDefaults()) known |= k == field;
                if (known) env.setPost(field, sp == std::string::npos ? std::string() : rest.substr(sp + 1));
                else warn("unknown post value '" + field + "' dropped");
            } else warn("unknown key '" + key + "' dropped");
        }
        if (!ok) {
            error = "line " + std::to_string(lineNo) + ": invalid '" + key + "'";
            return false;
        }
    }
    if (inEntity) {
        error = "missing 'end' at end of file";
        return false;
    }
    u32 maxId = 0;
    for (const Entity& ent : scene.entities) maxId = std::max(maxId, ent.id);
    for (Entity& ent : scene.entities)
        if (ent.id == 0) ent.id = ++maxId;
    for (const Entity& ent : scene.entities) maxId = std::max(maxId, ent.prefab.instance); // also not the number of an instance whose first object is gone
    scene.nextId = maxId + 1;
    for (Entity& ent : scene.entities) { // missing parents or cycles go to the top level, like the engine
        if (!ent.parent) continue;
        bool bad = !scene.find(ent.parent);
        for (u32 p = ent.parent, depth = 0; !bad && p; ++depth) {
            const Entity* parent = scene.find(p);
            if (!parent || p == ent.id || depth > scene.entities.size()) bad = true;
            else p = parent->parent;
        }
        if (bad) {
            if (warnings) warnings->push_back("entity " + std::to_string(ent.id) + " has an invalid parent, moved to the top level");
            ent.parent = 0;
        }
    }
    out = std::move(scene);
    return true;
}

bool loadScene(const std::string& path, Scene& out, std::string& error, std::vector<std::string>* warnings) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) {
        error = "cannot open file";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return readScene(text, out, error, warnings);
}

bool saveScene(const std::string& path, const Scene& scene, std::string& error) { return replaceFile(path, writeScene(scene), error); }

bool replaceFile(const std::string& path, const std::string& text, std::string& error) {
    const std::filesystem::path target = pathOf(path);
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
        std::ofstream outFile(temp, std::ios::binary | std::ios::trunc);
        if (!outFile || !outFile.write(text.data(), static_cast<std::streamsize>(text.size())) || !outFile.flush()) {
            error = "cannot write file";
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        error = "cannot replace the file";
        return false;
    }
    return true;
}

namespace {

std::vector<KindInfo> builtinKindList() {
    const auto k = [](const char* name, const char* label, bool marker, bool area, bool cosmetic) {
        KindInfo info;
        info.name = name;
        info.label = label;
        info.marker = marker;
        info.area = area;
        info.cosmetic = cosmetic;
        return info;
    };
    // With their fields, like the project's kinds file has them (engine scene/Scene.h PointLightFields, PostAreaFields)
    const auto field = [](const char* path, const char* type, const char* value, const char* label, const char* hint = "") {
        KindField f;
        f.path = path, f.type = type, f.value = value, f.label = label, f.hint = hint;
        return f;
    };
    KindInfo light = k(kKindPointLight, "Point light", true, false, true);
    light.fields = {field("color", "color", "#FFD6A0", "Light color"), field("intensity", "float", "3", "Intensity"),
                    field("range", "float", "6", "Range (m)", "gizmo=radius"),
                    field("spotAngle", "float", "0", "Spot cone half angle (degrees, 0 = point light; points along the object's +z)"),
                    field("spotSoftness", "float", "0.3", "Spot edge softness (0..1 of the angle)"),
                    field("lightSize", "float", "0", "Light radius for soft shadow edges (m, 0 = fixed filter; costs more per lit pixel)"),
                    field("castShadow", "bool", "false", "Casts shadows (needs shadowLocalSlots > 0 in the project settings; a spot takes 1 shadow tile, a point light 6)"),
                    field("cookie", "string", "", "Picture the light shines through (PNG relative to assets, spots only)"),
                    field("areaWidth", "float", "0", "Area light width (m, with a height above 0 the light is a glowing rectangle facing its +z; the spot angle is ignored)"),
                    field("areaHeight", "float", "0", "Area light height (m)")};
    KindInfo postArea = k(kKindPostArea, "Post area", false, true, true);
    postArea.fields = {field("priority", "int", "0", "Priority (where areas overlap the higher one wins)", "group=Area"),
                       field("blend", "float", "2", "Blend distance around the box (m)"),
                       field("useExposure", "bool", "false", "Set the exposure", "group=Exposure"), field("exposure", "float", "0", "Exposure (EV)"),
                       field("useBloom", "bool", "false", "Set the bloom", "group=Bloom"), field("bloomIntensity", "float", "0.25", "Bloom intensity"),
                       field("bloomThreshold", "float", "1", "Bloom threshold"), field("bloomTint", "color", "#FFFFFF", "Bloom tint"),
                       field("useLens", "bool", "false", "Set vignette, grain and chromatic aberration", "group=Lens"), field("vignette", "float", "0", "Vignette"),
                       field("vignetteSmoothness", "float", "0.5", "Vignette start"), field("grain", "float", "0", "Film grain"),
                       field("chromaticAberration", "float", "0", "Chromatic aberration"),
                       field("useFog", "bool", "false", "Set the fog", "group=Fog"), field("fogColor", "color", "#C3DAF9", "Fog color"),
                       field("fogDensity", "float", "0.003", "Fog density"),
                       field("useHeightFog", "bool", "false", "Set the height fog", "group=Height fog"), field("heightFogDensity", "float", "0", "Height fog density (per m at the base height)"),
                       field("heightFogBase", "float", "0", "Height fog base height (m)"), field("heightFogFalloff", "float", "0.5", "Height fog falloff (per m above the base)"),
                       field("heightFogMaxOpacity", "float", "0.92", "Height fog max opacity (0..1)")};
    KindInfo giVolume = k(kKindGiVolume, "Global illumination volume", false, true, true);
    giVolume.fields = {field("intensity", "float", "1", "Strength of the bounced light (0-4)")};
    KindInfo decal = k(kKindDecal, "Decal", false, true, true); // engine scene::DecalFields
    decal.fields = {field("image", "string", "", "Picture (PNG relative to assets)"), field("tint", "color", "#FFFFFF", "Tint"),
                    field("opacity", "float", "1", "Opacity (0..1)"), field("order", "int", "0", "Order (where decals overlap the higher one is on top)"),
                    field("fadeDistance", "float", "0", "Fades out at this distance from the camera (m, 0: never)")};
    KindInfo effect = k(kKindEffect, "Particle effect", true, false, true); // engine scene::EffectFields
    effect.fields = {field("effect", "string", "", "Particle effect (assets/effects/<name>.fx)", "pick=effects:.fx")};
    KindInfo water = k(kKindWater, "Water volume", false, true, false); // engine scene::WaterFields
    water.fields = {field("buoyancy", "float", "1.5", "Lift compared with weight (above 1 floats, below 1 sinks)"), field("linearDrag", "float", "0.5", "Water drag on moving"),
                    field("angularDrag", "float", "0.05", "Water drag on turning"), field("flow", "vec3", "0 0 0", "Current: velocity of the water (m/s, x and z)"),
                    field("surface", "bool", "false", "Draw the water surface (off: put a model with a water material there)", "group=Look"),
                    field("shallowColor", "color", "#599995", "Color of shallow water"), field("deepColor", "color", "#193F4B", "Color of deep water"),
                    field("clearness", "float", "2", "How far you see into it (m)"), field("waveHeight", "float", "0.12", "Wave height (m)"),
                    field("waveLength", "float", "9", "Length of the longest waves (m)"), field("foamWidth", "float", "0.6", "Foam where the water is shallower than this (m, 0: none)"),
                    field("caustics", "float", "0.5", "Moving sunlight on the ground under water (0..1)"), field("wetBand", "float", "0.2", "Wet look of the shore up to this height (m)"),
                    field("mirror", "bool", "false", "Mirrors the scene (draws the scene once more, one water at a time)")};
    return {k(kKindSolid, "Solid box", false, false, false),       k(kKindDecoration, "Decoration (no collision)", false, false, true),
            k(kKindSpawn, "Spawn point", true, false, false),      k(kKindProbe, "Reflection probe", false, true, true),
            light,                                                k(kKindReverb, "Reverb zone", false, true, true),
            k(kKindCamera, "Virtual camera", true, false, true),   k(kKindTerrain, "Terrain", false, false, false),
            k(kKindScatter, "Scatter layer", false, false, true),  k(kKindSprite, "Sprite", false, false, true),
            k(kKindTilemap, "Tilemap", false, false, false),       k(kKindPath, "Path", true, false, false),
            water,                                                postArea,
            k(kKindOccluder, "Occluder", false, true, true),      giVolume,
            decal,                                                effect,
            k(kKindGroup, "Group", true, false, false)};
}

std::vector<KindInfo>& kindList() {
    static std::vector<KindInfo> list = builtinKindList();
    return list;
}

TextFields builtinDefaults(const std::string& kind);

std::string trimmed(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(" \t") - b + 1);
}

} // namespace

const std::vector<KindInfo>& kinds() { return kindList(); }

void resetKinds() { kindList() = builtinKindList(); }

namespace {
bool addBuiltinKind(const char* name) {
    if (findKind(name)) return false;
    for (const KindInfo& k : builtinKindList())
        if (k.name == name) kindList().push_back(k);
    return true;
}
} // namespace

bool addGroupKind() { return addBuiltinKind(kKindGroup); }
bool addEffectKind() { return addBuiltinKind(kKindEffect); }

const KindInfo* findKind(const std::string& name) {
    for (const KindInfo& k : kindList())
        if (name == k.name) return &k;
    return nullptr;
}

std::string materialFile(const std::string& material, std::string* name) {
    for (const std::string mark : {".glb#", ".gltf#", ".vrm#"}) {
        const size_t at = material.find(mark);
        if (at == std::string::npos) continue;
        const size_t hash = at + mark.size() - 1;
        if (name) *name = material.substr(hash + 1);
        return material.substr(0, hash);
    }
    return {};
}

bool isMaterialInstance(const std::string& material) { return material.ends_with(".material") && materialFile(material).empty(); }

const KindField* findKindField(const std::string& kind, const std::string& path) {
    const KindInfo* k = findKind(kind);
    if (!k) return nullptr;
    for (const KindField& f : k->fields)
        if (f.path == path) return &f;
    return nullptr;
}

bool loadKinds(const std::string& path, std::string& error) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::vector<KindInfo> list;
    std::string line;
    bool formatOk = false;
    while (std::getline(in, line)) {
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) line.erase(0, 3); // BOM
        line = trimmed(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find_first_of(" \t");
        const std::string key = line.substr(0, sp);
        std::string value = sp == std::string::npos ? std::string() : trimmed(line.substr(sp));
        if (key == "@format") {
            formatOk = value.rfind("object-kinds", 0) == 0;
            continue;
        }
        if (key == "kind") {
            list.emplace_back().name = value;
            list.back().label = value;
            continue;
        }
        if (list.empty()) continue;
        KindInfo& k = list.back();
        KindField* f = k.fields.empty() ? nullptr : &k.fields.back();
        if (key == "field") {
            KindField& nf = k.fields.emplace_back();
            nf.path = value;
            nf.label = value;
            nf.type = "text";
        } else if (key == "label") {
            const size_t bar = value.find('|');
            const std::string hint = bar == std::string::npos ? std::string() : value.substr(bar + 1);
            if (bar != std::string::npos) value.resize(bar);
            if (f) {
                f->label = value;
                f->hint = hint;
            } else {
                k.label = value;
            }
        } else if (key == "game" && !f) {
            k.game = true;
        } else if (key == "flags") {
            std::istringstream words(value);
            for (std::string w; words >> w;) {
                if (f) {
                    f->view |= w == "view";
                    f->readOnly |= w == "readonly";
                } else {
                    k.marker |= w == "marker";
                    k.area |= w == "area";
                    k.cosmetic |= w == "cosmetic";
                }
            }
        } else if (f && key == "type") {
            f->type = value;
        } else if (f && key == "default") {
            f->value = value;
        } else if (f && key == "enum") {
            std::istringstream words(value);
            for (std::string w; words >> w;) f->enumNames.push_back(w);
        }
    }
    if (!formatOk) {
        error = path + ": not an object-kinds file";
        return false;
    }
    if (list.empty()) {
        error = path + ": no kinds";
        return false;
    }
    kindList() = std::move(list);
    return true;
}

TextFields defaultFields(const std::string& kind) {
    if (const KindInfo* k = findKind(kind); k && !k->fields.empty()) {
        TextFields out;
        for (const KindField& f : k->fields) out.push_back({f.path, f.value});
        return out;
    }
    return builtinDefaults(kind);
}

TileGrid tileGrid(const Entity& e) {
    TileGrid g;
    const auto number = [&](const char* key, f32 fallback) {
        const std::string text = e.field(key);
        char* end = nullptr;
        const f32 v = std::strtof(text.c_str(), &end);
        return !text.empty() && end != text.c_str() && std::isfinite(v) ? v : fallback;
    };
    g.width = std::clamp(static_cast<int>(number("width", 16.0f)), 1, 4096);
    g.height = std::clamp(static_cast<int>(number("height", 9.0f)), 1, 4096);
    while (static_cast<long long>(g.width) * g.height > (1 << 20)) g.height = std::max(1, g.height / 2); // scene::kMaxTilemapCells
    g.columns = std::clamp(static_cast<int>(number("columns", 1.0f)), 1, 256);
    g.rows = std::clamp(static_cast<int>(number("rows", 1.0f)), 1, 256);
    g.cellSize = number("cellSize", 1.0f);
    if (!(g.cellSize > 0.0f)) g.cellSize = 1.0f;
    return g;
}

std::vector<int> parseTileCells(const std::string& text, int width, int height) {
    std::vector<int> tiles(static_cast<size_t>(std::max(width, 0)) * static_cast<size_t>(std::max(height, 0)), -1);
    size_t at = 0;
    const char* p = text.c_str();
    while (*p && at < tiles.size()) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
        if (!*p) break;
        long long value = -1;
        if (*p >= '0' && *p <= '9') {
            value = 0;
            while (*p >= '0' && *p <= '9') value = std::min<long long>(value * 10 + (*p++ - '0'), 1 << 24);
        }
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
        tiles[at++] = static_cast<int>(value);
    }
    return tiles;
}

std::string formatTileCells(const std::vector<int>& tiles, int width, int height) {
    std::string out;
    const size_t count = std::min(tiles.size(), static_cast<size_t>(std::max(width, 0)) * static_cast<size_t>(std::max(height, 0)));
    for (size_t i = 0; i < count; ++i) {
        if (i) out += ' ';
        out += tiles[i] < 0 ? std::string(".") : std::to_string(tiles[i]);
    }
    return out;
}

std::set<int> parseSolidTiles(const std::string& text) {
    std::set<int> out;
    const char* p = text.c_str();
    while (*p) {
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (!*p) break;
        long long a = 0;
        while (*p >= '0' && *p <= '9') a = std::min<long long>(a * 10 + (*p++ - '0'), 1 << 24);
        long long b = a;
        if (*p == '-' && p[1] >= '0' && p[1] <= '9') {
            ++p;
            b = 0;
            while (*p >= '0' && *p <= '9') b = std::min<long long>(b * 10 + (*p++ - '0'), 1 << 24);
        }
        for (long long t = a; t <= b && t - a < 65536; ++t) out.insert(static_cast<int>(t));
    }
    return out;
}

std::string formatSolidTiles(const std::set<int>& tiles) {
    std::string out;
    for (auto it = tiles.begin(); it != tiles.end();) {
        auto last = it;
        for (auto next = std::next(last); next != tiles.end() && *next == *last + 1; ++next) last = next;
        if (!out.empty()) out += ' ';
        out += std::to_string(*it);
        if (last != it) out += "-" + std::to_string(*last);
        it = std::next(last);
    }
    return out;
}

std::vector<Vec3> smoothPathPoints(const std::vector<Vec3>& control, bool closed, int steps) {
    const size_t n = control.size();
    if (n < 3) return control;
    steps = std::clamp(steps, 2, 32);
    const size_t segments = closed ? n : n - 1;
    auto at = [&](long i) {
        if (closed) return control[static_cast<size_t>(((i % static_cast<long>(n)) + static_cast<long>(n)) % static_cast<long>(n))];
        return control[static_cast<size_t>(std::clamp<long>(i, 0, static_cast<long>(n) - 1))];
    };
    std::vector<Vec3> out;
    for (size_t i = 0; i < segments; ++i) {
        const Vec3 p0 = at(static_cast<long>(i) - 1), p1 = at(static_cast<long>(i)), p2 = at(static_cast<long>(i) + 1), p3 = at(static_cast<long>(i) + 2);
        for (int k = 0; k < steps; ++k) {
            const f32 t = static_cast<f32>(k) / static_cast<f32>(steps), t2 = t * t, t3 = t2 * t;
            const f32 w0 = 0.5f * (-t3 + 2.0f * t2 - t), w1 = 0.5f * (3.0f * t3 - 5.0f * t2 + 2.0f), w2 = 0.5f * (-3.0f * t3 + 4.0f * t2 + t),
                      w3 = 0.5f * (t3 - t2);
            out.push_back({p0.x * w0 + p1.x * w1 + p2.x * w2 + p3.x * w3, p0.y * w0 + p1.y * w1 + p2.y * w2 + p3.y * w3,
                           p0.z * w0 + p1.z * w1 + p2.z * w2 + p3.z * w3});
        }
    }
    if (!closed) out.push_back(control.back());
    return out;
}

std::vector<Vec3> parsePathPoints(const std::string& text) {
    std::vector<Vec3> points;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(';', start);
        if (end == std::string::npos) end = text.size();
        const char* p = text.c_str() + start;
        const char* stop = text.c_str() + end;
        f32 v[3];
        int n = 0;
        while (n < 3) {
            while (p < stop && std::isspace(static_cast<unsigned char>(*p))) ++p;
            char* next = nullptr;
            const f32 value = std::strtof(p, &next);
            if (next == p || next > stop) break;
            v[n++] = value;
            p = next;
        }
        if (n == 3) points.push_back({v[0], v[1], v[2]});
        start = end + 1;
    }
    return points;
}

std::string formatPathPoints(const std::vector<Vec3>& points) {
    std::string out;
    for (const Vec3& p : points) {
        if (!out.empty()) out += "; ";
        out += floatText(p.x) + " " + floatText(p.y) + " " + floatText(p.z);
    }
    return out;
}

namespace {

TextFields builtinDefaults(const std::string& kind) {
    if (kind == kKindReverb) return {{"roomSize", "0.6"}, {"damping", "0.5"}, {"wet", "0.35"}, {"width", "1"}, {"fade", "0.8"}};
    if (kind == kKindTerrain) // engine scene::TerrainFields (look fields: layered material and splat map)
        return {{"heightmap", ""}, {"layers", ""},      {"splatmap", ""},  {"tiling0", "4"},     {"tiling1", "4"},    {"tiling2", "4"},
                {"tiling3", "4"},  {"splatmap2", ""},   {"tiling4", "4"},  {"tiling5", "4"},     {"tiling6", "4"},    {"tiling7", "4"},
                {"rockSlope", "0.35"}, {"wetHeight", "-1000"}, {"wetBand", "0.6"}, {"bump", "0.06"}};
    if (kind == kKindSprite)
        return {{"image", ""},  {"columns", "1"}, {"rows", "1"},   {"cell", "0"},      {"pivotX", "0.5"},   {"pivotY", "0.5"},
                {"pixelsPerUnit", "0"}, {"layer", "0"}, {"flipX", "false"}, {"flipY", "false"}, {"pixelArt", "false"}};
    if (kind == kKindPath) return {{"closed", "false"}, {"points", "0 0 0; 4 0 0; 4 0 4"}};
    if (kind == kKindWater) return {{"buoyancy", "1.5"}, {"linearDrag", "0.5"}, {"angularDrag", "0.05"}};
    if (kind == kKindTilemap) // engine scene::TilemapFields
        return {{"image", ""}, {"columns", "1"}, {"rows", "1"}, {"width", "16"}, {"height", "9"}, {"cellSize", "1"},
                {"solid", ""}, {"cells", ""},    {"layer", "0"}, {"pixelArt", "true"}};
    if (kind == kKindScatter)
        return {{"model", ""},   {"file", ""},         {"density", "0.5"},  {"minScale", "0.8"},
                {"maxScale", "1.2"}, {"randomYaw", "true"}, {"drawDistance", "120"}};
    if (kind == kKindCamera)
        return {{"body", "ThirdPerson"}, {"priority", "10"},     {"active", "true"},   {"follow", ""},         {"lookAt", ""},
                {"height", "0.8"},       {"distance", "18"},     {"minDistance", "4"}, {"maxDistance", "80"},  {"yaw", "45"},
                {"pitch", "30"},         {"minPitch", "-6"},     {"maxPitch", "83"},   {"orbitSpeed", "5"},    {"fov", "0"},
                {"deadZone", "0"},       {"damping", "0"},       {"collisionRadius", "0.3"}, {"blendSeconds", "0.8"},
                {"ease", "EaseInOut"},   {"rail", ""},           {"moveSpeed", "10"}};
    return {};
}

} // namespace

} // namespace mkrender::tool
