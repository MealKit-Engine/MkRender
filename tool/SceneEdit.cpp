#include "SceneEdit.h"

#include <mkkit/TextChange.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace mkrender::tool {
namespace {

using mkcontract::coedit::Doc;

bool readFloatList(const std::string& text, f32* out, int count) {
    const char* p = text.c_str();
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(p, &end);
        if (end == p) return false;
        p = end;
    }
    return true;
}

bool validKind(const std::string& s) {
    if (s.empty() || !std::isalpha(static_cast<unsigned char>(s[0]))) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

bool parseU32(const std::string& s, u32& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    out = static_cast<u32>(std::strtoul(s.c_str(), nullptr, 10));
    return true;
}

bool drop(std::string* why, const char* reason) {
    if (why) *why = reason;
    return false;
}

bool setEnvironmentLine(Environment& env, const std::string& key, const std::string& value, std::string* why) {
    f32 v[4];
    if (key == "sun" || key == "sunColor" || key == "sky" || key == "groundColor") {
        if (!readFloatList(value, v, 3)) return drop(why, "bad vector");
        Vec3& target = key == "sun" ? env.sunDirection : key == "sunColor" ? env.sunColor : key == "sky" ? env.skyColor : env.groundColor;
        target = {v[0], v[1], v[2]};
    } else if (key == "fog") {
        if (!readFloatList(value, v, 4)) return drop(why, "bad fog");
        env.fogColor = {v[0], v[1], v[2]};
        env.fogDensity = v[3];
    } else if (key == "hdri") {
        env.hdri = value;
    } else if (key == "hdriIntensity") {
        if (!readFloatList(value, &env.hdriIntensity, 1)) return drop(why, "bad number");
    } else if (key == "hdriRotation") {
        if (!readFloatList(value, &env.hdriRotation, 1)) return drop(why, "bad number");
    } else if (key.rfind("post ", 0) == 0) {
        const std::string field = key.substr(5);
        const auto known = environmentLines(Environment{});
        if (std::none_of(known.begin(), known.end(), [&](const auto& l) { return l.first == key; })) return drop(why, "unknown post value");
        env.setPost(field, value);
    } else {
        return drop(why, "unknown key");
    }
    return true;
}

bool setEntityLine(Scene& scene, Entity& e, const std::string& key, const std::string& value, u32 before, std::string* why) {
    f32 v[4];
    if (key == "name") e.name = value;
    else if (key == "kind") {
        if (!validKind(value)) return drop(why, "bad kind");
        e.kind = value;
    } else if (key == "parent") {
        u32 parent = 0;
        if (!parseU32(value, parent)) return drop(why, "bad parent");
        if (parent && (!scene.find(parent) || isDescendant(scene, parent, e.id))) return drop(why, "parent is not there or makes a cycle");
        e.parent = parent;
    } else if (key == "folder") e.folder = value;
    else if (key == "layer") e.layer = value;
    else if (key == "prefab") {
        if (!PrefabLink::parse(value, e.prefab)) return drop(why, "bad prefab link");
    } else if (key.size() > 9 && key.compare(0, 9, "override ") == 0 && key.find(' ', 9) == std::string::npos) {
        const std::string name = key.substr(9);
        if (e.hasOverride(name)) return true;
        if (before && before - 1 < e.overrides.size()) e.overrides.insert(e.overrides.begin() + (before - 1), name); // in front of the N-th override
        else e.overrides.push_back(name);
    } else if (key == "model") e.model = value;
    else if (key == "position" || key == "scale") {
        if (!readFloatList(value, v, 3)) return drop(why, "bad vector");
        (key == "position" ? e.position : e.scale) = {v[0], v[1], v[2]};
    } else if (key == "rotation") {
        if (!readFloatList(value, v, 4)) return drop(why, "bad rotation");
        e.rotation = {v[0], v[1], v[2], v[3]};
    } else if (key == "color") {
        if (value.empty()) return drop(why, "bad color");
        e.color = static_cast<u32>(std::strtoul(value.c_str(), nullptr, 16));
    } else if (key == "flags") {
        u32 flags = 0;
        if (!parseU32(value, flags)) return drop(why, "bad flags");
        e.flags = flags;
    } else if (key.size() > 6 && key.compare(0, 6, "field ") == 0 && key.find(' ', 6) == std::string::npos) {
        const std::string path = key.substr(6);
        const auto at = std::find_if(e.fields.begin(), e.fields.end(), [&](const auto& l) { return l.first == path; });
        if (at != e.fields.end()) at->second = value;
        else if (before && before - 1 < e.fields.size()) e.fields.insert(e.fields.begin() + (before - 1), {path, value}); // in front of the N-th field
        else e.fields.emplace_back(path, value);
    } else {
        return drop(why, "unknown key");
    }
    return true;
}

bool unsetEntityLine(Entity& e, const std::string& key, std::string* why) {
    if (key == "parent") e.parent = 0;
    else if (key == "folder") e.folder.clear();
    else if (key == "layer") e.layer.clear();
    else if (key == "prefab") e.prefab = {};
    else if (key.size() > 9 && key.compare(0, 9, "override ") == 0) std::erase(e.overrides, key.substr(9));
    else if (key == "model") e.model.clear();
    else if (key.size() > 6 && key.compare(0, 6, "field ") == 0) {
        const std::string path = key.substr(6);
        const auto at = std::find_if(e.fields.begin(), e.fields.end(), [&](const auto& l) { return l.first == path; });
        if (at != e.fields.end()) e.fields.erase(at);
    } else {
        return drop(why, "line is required or unknown");
    }
    return true;
}

// The value of one line as the writer would write it now; false if the line is not there
bool lineOf(const Scene& scene, u32 id, const std::string& key, std::string& out) {
    std::vector<std::pair<std::string, std::string>> lines;
    if (id) {
        const Entity* e = scene.find(id);
        if (!e) return false;
        lines = entityLines(*e);
    } else {
        lines = environmentLines(scene.environment);
    }
    for (const auto& [k, v] : lines)
        if (k == key) {
            out = v;
            return true;
        }
    return false;
}

u32 nextOf(const Scene& scene, u32 id) {
    const int i = scene.indexOf(id);
    return i >= 0 && static_cast<size_t>(i) + 1 < scene.entities.size() ? scene.entities[static_cast<size_t>(i) + 1].id : 0;
}

} // namespace

// ---------------------------------------------------------------- Applying ops

bool SceneEdit::applyOp(Scene& scene, const Op& op, std::string* why) {
    switch (op.type) {
    case OpType::Set:
    case OpType::Unset: {
        if (!op.id) {
            if (op.type == OpType::Set) return setEnvironmentLine(scene.environment, op.key, op.value, why);
            if (op.key == "hdri") {
                scene.environment.hdri.clear();
                return true;
            }
            return drop(why, "line is required or unknown"); // hdriIntensity and hdriRotation keep their value (written only with hdri)
        }
        Entity* e = scene.find(op.id);
        if (!e) return drop(why, "no such entity");
        if (op.type == OpType::Set) {
            if (op.key == "parent" && op.value == "0") return unsetEntityLine(*e, "parent", why);
            return setEntityLine(scene, *e, op.key, op.value, op.before, why);
        }
        return unsetEntityLine(*e, op.key, why);
    }
    case OpType::Elem: {
        Entity* e = scene.find(op.id);
        if (!e) return drop(why, "no such entity");
        if (op.key.compare(0, 6, "field ") != 0) return drop(why, "not a field");
        for (auto& [path, value] : e->fields)
            if (path == op.key.substr(6)) return mkcontract::coedit::applyElem(value, op.how, op.before, op.value) ? true : drop(why, "index is outside the list");
        return drop(why, "no such field");
    }
    case OpType::Create: {
        if (!op.id || scene.find(op.id)) return drop(why, "id is taken");
        Doc block;
        std::string error;
        if (!block.parse("@format scene " + std::to_string(kSceneFormatVersion) + "\n\n" + op.value, error) || block.ids().size() != 1)
            return drop(why, "bad entity block");
        const u32 blockId = block.ids().front();
        Scene one;
        if (!readScene("@format scene " + std::to_string(kSceneFormatVersion) + "\n" + op.value, one, error, nullptr) || one.entities.size() != 1)
            return drop(why, "bad entity block");
        Entity e = std::move(one.entities.front());
        e.id = op.id;
        u32 parent = 0;
        e.parent = parseU32(block.value(blockId, "parent"), parent) && scene.find(parent) ? parent : 0;
        const int where = op.before ? scene.indexOf(op.before) : -1;
        scene.entities.insert(where >= 0 ? scene.entities.begin() + where : scene.entities.end(), std::move(e));
        scene.nextId = std::max(scene.nextId, op.id + 1);
        return true;
    }
    case OpType::Delete: {
        const int i = scene.indexOf(op.id);
        if (i < 0) return drop(why, "no such entity");
        for (const Entity& e : scene.entities)
            if (e.parent == op.id) return drop(why, "it still has children");
        scene.entities.erase(scene.entities.begin() + i);
        return true;
    }
    case OpType::Move: {
        const int i = scene.indexOf(op.id);
        if (i < 0) return drop(why, "no such entity");
        if (op.before == op.id) return true;
        if (op.before && scene.indexOf(op.before) < 0) return drop(why, "no such place");
        Entity e = std::move(scene.entities[static_cast<size_t>(i)]);
        scene.entities.erase(scene.entities.begin() + i);
        const int where = op.before ? scene.indexOf(op.before) : -1;
        scene.entities.insert(where >= 0 ? scene.entities.begin() + where : scene.entities.end(), std::move(e));
        return true;
    }
    case OpType::Asset: return true; // file data: the session's app applies it (SceneEdit::assetSink)
    case OpType::Table: return true; // table files are the engine editor's: nothing in a scene changes
    }
    return drop(why, "unknown op");
}

bool SceneEdit::applyAny(const Op& op, std::string* why) {
    if (op.type == OpType::Asset) return assetSink ? assetSink(op, nullptr, true) : drop(why, "no files to paint");
    return applyOp(m_scene, op, why);
}

// ---------------------------------------------------------------- Recording

bool SceneEdit::inverse(const Op& fwd, Op& inv) const {
    switch (fwd.type) {
    case OpType::Set:
    case OpType::Unset: {
        if (fwd.id && !m_scene.find(fwd.id)) return false;
        std::string old;
        const bool had = lineOf(m_scene, fwd.id, fwd.key, old);
        if (fwd.type == OpType::Set && had && old == fwd.value) return false; // nothing changes
        if (fwd.type == OpType::Unset && !had) return false;
        inv = had ? Op{OpType::Set, fwd.id, fwd.key, old, 0} : Op{OpType::Unset, fwd.id, fwd.key, {}, 0};
        if (fwd.type == OpType::Unset && fwd.key.compare(0, 6, "field ") == 0) { // back to the place it was in
            const Entity* e = m_scene.find(fwd.id);
            const std::string path = fwd.key.substr(6);
            for (size_t i = 0; e && i < e->fields.size(); ++i)
                if (e->fields[i].first == path) {
                    inv.before = static_cast<u32>(i + 1);
                    break;
                }
        } else if (fwd.type == OpType::Unset && fwd.key.compare(0, 9, "override ") == 0) {
            if (const Entity* e = m_scene.find(fwd.id))
                inv.before = static_cast<u32>(std::find(e->overrides.begin(), e->overrides.end(), fwd.key.substr(9)) - e->overrides.begin() + 1);
        }
        return true;
    }
    case OpType::Elem: {
        std::string text;
        if (fwd.how.size() != 2 || !m_scene.find(fwd.id) || !lineOf(m_scene, fwd.id, fwd.key, text)) return false;
        const std::vector<std::string> items = mkcontract::coedit::splitList(text, fwd.how[1]);
        const char sep = fwd.how[1];
        if (fwd.how[0] == 's') {
            if (fwd.before >= items.size() || items[fwd.before] == fwd.value) return false;
            inv = Op{OpType::Elem, fwd.id, fwd.key, items[fwd.before], fwd.before, fwd.how};
        } else if (fwd.how[0] == 'i') {
            if (fwd.before > items.size()) return false;
            inv = Op{OpType::Elem, fwd.id, fwd.key, {}, fwd.before, std::string("d") + sep};
        } else if (fwd.how[0] == 'd') {
            if (fwd.before >= items.size()) return false;
            inv = Op{OpType::Elem, fwd.id, fwd.key, items[fwd.before], fwd.before, std::string("i") + sep};
        } else {
            return false;
        }
        return true;
    }
    case OpType::Table: return false; // not made here
    case OpType::Asset: {
        if (!assetSink) return false;
        Op back = fwd;
        return assetSink(fwd, &back, false) && ((inv = std::move(back)), true);
    }
    case OpType::Create:
        if (!fwd.id || m_scene.find(fwd.id)) return false;
        inv = Op{OpType::Delete, fwd.id, {}, {}, 0};
        return true;
    case OpType::Delete: {
        const Entity* e = m_scene.find(fwd.id);
        if (!e) return false;
        inv = Op{OpType::Create, fwd.id, {}, entityBlock(*e), nextOf(m_scene, fwd.id)};
        return true;
    }
    case OpType::Move: {
        if (!m_scene.find(fwd.id) || fwd.before == fwd.id) return false;
        const u32 next = nextOf(m_scene, fwd.id);
        if (next == fwd.before) return false;
        inv = Op{OpType::Move, fwd.id, {}, {}, next};
        return true;
    }
    }
    return false;
}

bool SceneEdit::apply(const Op& fwd) {
    Op inv;
    if (!inverse(fwd, inv)) return false;
    if (!applyAny(fwd)) return false;
    if (m_check) m_checkOps.push_back(fwd);
    ++m_opsTotal;
    sent(fwd, inv);
    if (fwd.type == OpType::Set) { // the same line again inside one step (a drag): one change, from the first old value to the last new one
        for (size_t i = m_pending.size(); i-- > 0 && m_pending[i].fwd.type == OpType::Set;)
            if (m_pending[i].fwd.id == fwd.id && m_pending[i].fwd.key == fwd.key) {
                m_pending[i].fwd = fwd;
                return true;
            }
    }
    m_pending.push_back({fwd, std::move(inv)});
    return true;
}

void SceneEdit::applyRaw(const Op& op) {
    if (applyAny(op) && m_check) m_checkOps.push_back(op);
}

void SceneEdit::sent(const Op& fwd, const Op& inv) {
    if (!m_session) return;
    const uint32_t cseq = m_nextCseq++;
    m_unconfirmed.push_back({cseq, {fwd, inv}});
    if (onLocalOp) onLocalOp(cseq, fwd);
}

bool SceneEdit::applyUnrecorded(const Op& op) {
    Op inv;
    const bool changes = !m_session || inverse(op, inv);
    if (!changes) return false;
    std::string why;
    const bool ok = applyAny(op, &why);
    if (!ok) return false;
    if (m_check) m_checkOps.push_back(op);
    sent(op, inv);
    return true;
}

bool SceneEdit::stillAsLeft(const Op& op) const {
    switch (op.type) {
    case OpType::Set: {
        std::string now;
        return (!op.id || m_scene.find(op.id)) && lineOf(m_scene, op.id, op.key, now) && now == op.value;
    }
    case OpType::Unset: {
        std::string now;
        return (!op.id || m_scene.find(op.id)) && !lineOf(m_scene, op.id, op.key, now);
    }
    case OpType::Elem: {
        std::string text;
        if (!m_scene.find(op.id) || !lineOf(m_scene, op.id, op.key, text) || op.how.size() != 2) return false;
        const std::vector<std::string> items = mkcontract::coedit::splitList(text, op.how[1]);
        if (op.how[0] == 'd') return true; // nothing left to look at
        return op.before < items.size() && (op.how[0] == 'i' ? true : items[op.before] == op.value);
    }
    case OpType::Asset: return true;
    case OpType::Table: return true;
    case OpType::Create: return m_scene.find(op.id) != nullptr;
    case OpType::Delete: return m_scene.find(op.id) == nullptr;
    case OpType::Move: return true;
    }
    return true;
}

void SceneEdit::setSession(bool on) {
    m_session = on;
    m_unconfirmed.clear();
    m_nextCseq = 1;
}

std::vector<u32> SceneEdit::reserveIds(size_t count) {
    std::vector<u32> ids;
    for (size_t i = 0; i < count; ++i) ids.push_back(allocateId ? allocateId() : m_scene.nextId + static_cast<u32>(i));
    return ids;
}

// The server's order is the truth: my unconfirmed ops come off, the other editor's op goes on, mine go on again (those that no longer
// change anything or are dropped by the rules now are forgotten: the server drops them the same way)
void SceneEdit::rebase(const Op* remote, uint32_t dropCseq) {
    for (size_t i = m_unconfirmed.size(); i-- > 0;)
        if (m_unconfirmed[i].applied) applyRaw(m_unconfirmed[i].change.inv);
    if (dropCseq) std::erase_if(m_unconfirmed, [&](const Unconfirmed& u) { return u.cseq == dropCseq; });
    if (remote) applyRaw(*remote);
    for (Unconfirmed& u : m_unconfirmed) {
        Op inv;
        u.applied = inverse(u.change.fwd, inv) && applyAny(u.change.fwd);
        if (!u.applied) continue;
        if (m_check) m_checkOps.push_back(u.change.fwd);
        u.change.inv = std::move(inv);
    }
}

void SceneEdit::remoteOp(const Op& op, bool mine, uint32_t cseq, bool ok) {
    if (!m_session) return;
    if (mine) {
        const auto at = std::find_if(m_unconfirmed.begin(), m_unconfirmed.end(), [&](const Unconfirmed& u) { return u.cseq == cseq; });
        if (at == m_unconfirmed.end()) return; // forgotten while rebasing
        if (ok) {
            m_unconfirmed.erase(at);
            return;
        }
        rebase(nullptr, cseq); // the rules dropped it: take it back
        if (onConflict) onConflict("A change of yours was not accepted");
        return;
    }
    if (!ok) return;
    if ((op.type == OpType::Set || op.type == OpType::Unset) && onConflict)
        for (const Unconfirmed& u : m_unconfirmed)
            if (u.change.fwd.type == OpType::Set && u.change.fwd.id == op.id && u.change.fwd.key == op.key && u.change.fwd.value != op.value) {
                onConflict("Another editor changed " + (op.id ? "object " + std::to_string(op.id) + " " : std::string("the environment ")) + op.key + " after you: theirs stays");
                break;
            }
    rebase(&op, 0);
}

void SceneEdit::update(const Entity& before, const Entity& after) {
    const u32 id = before.id;
    const auto a = entityLines(before);
    const auto b = entityLines(after);
    for (const auto& [key, value] : b) {
        const auto at = std::find_if(a.begin(), a.end(), [&](const auto& l) { return l.first == key; });
        if (at == a.end() || at->second != value) apply({OpType::Set, id, key, value, 0});
    }
    for (const auto& [key, value] : a)
        if (std::none_of(b.begin(), b.end(), [&](const auto& l) { return l.first == key; })) apply({OpType::Unset, id, key, {}, 0});
}

void SceneEdit::update(const Environment& before, const Environment& after) {
    const auto a = environmentLines(before);
    const auto b = environmentLines(after);
    for (const auto& [key, value] : b) {
        const auto at = std::find_if(a.begin(), a.end(), [&](const auto& l) { return l.first == key; });
        if (at == a.end() || at->second != value) apply({OpType::Set, 0, key, value, 0});
    }
    for (const auto& [key, value] : a)
        if (std::none_of(b.begin(), b.end(), [&](const auto& l) { return l.first == key; })) apply({OpType::Unset, 0, key, {}, 0});
}

void SceneEdit::setField(u32 id, const std::string& key, const std::string& value) { apply({OpType::Set, id, "field " + key, value, 0}); }

void SceneEdit::setList(u32 id, const std::string& key, char sep, const std::string& text) {
    const Entity* e = m_scene.find(id);
    const bool has = e && std::any_of(e->fields.begin(), e->fields.end(), [&](const auto& f) { return f.first == key; });
    if (!has) {
        setField(id, key, text);
        return;
    }
    const std::vector<std::string> now = mkcontract::coedit::splitList(e->field(key), sep);
    const std::vector<std::string> next = mkcontract::coedit::splitList(text, sep);
    const std::string fieldKey = "field " + key;
    const auto elem = [&](char kind, size_t at, const std::string& value) { return Op{OpType::Elem, id, fieldKey, value, static_cast<u32>(at), std::string(1, kind) + sep}; };
    if (now == next) return;
    if (now.size() == next.size()) {
        size_t differing = 0;
        for (size_t i = 0; i < now.size(); ++i) differing += now[i] != next[i];
        if (differing <= 64) {
            for (size_t i = 0; i < now.size(); ++i)
                if (now[i] != next[i]) apply(elem('s', i, next[i]));
            return;
        }
    } else if (next.size() == now.size() + 1 || now.size() == next.size() + 1) {
        const bool longer = next.size() > now.size();
        const std::vector<std::string>& big = longer ? next : now;
        const std::vector<std::string>& small = longer ? now : next;
        size_t k = 0;
        while (k < small.size() && big[k] == small[k]) ++k;
        if (std::equal(small.begin() + static_cast<std::ptrdiff_t>(k), small.end(), big.begin() + static_cast<std::ptrdiff_t>(k) + 1)) {
            apply(longer ? elem('i', k, big[k]) : elem('d', k, {}));
            return;
        }
    }
    setField(id, key, text);
}

void SceneEdit::removeField(u32 id, const std::string& key) { apply({OpType::Unset, id, "field " + key, {}, 0}); }

void SceneEdit::setTransform(u32 id, const Transform& local) {
    apply({OpType::Set, id, "position", floatsText(&local.position.x, 3), 0});
    apply({OpType::Set, id, "rotation", floatsText(&local.rotation.x, 4), 0});
    apply({OpType::Set, id, "scale", floatsText(&local.scale.x, 3), 0});
}

void SceneEdit::setParent(u32 id, u32 parent) {
    if (parent) apply({OpType::Set, id, "parent", std::to_string(parent), 0});
    else apply({OpType::Unset, id, "parent", {}, 0});
}

void SceneEdit::setFolder(u32 id, const std::string& folder) {
    if (folder.empty()) apply({OpType::Unset, id, "folder", {}, 0});
    else apply({OpType::Set, id, "folder", folder, 0});
}

void SceneEdit::setLayer(u32 id, const std::string& layer) {
    if (layer.empty()) apply({OpType::Unset, id, "layer", {}, 0});
    else apply({OpType::Set, id, "layer", layer, 0});
}

void SceneEdit::setOverride(u32 id, const std::string& name, bool on) { apply({on ? OpType::Set : OpType::Unset, id, "override " + name, {}, 0}); }

std::vector<Op> SceneEdit::pendingOps() const {
    std::vector<Op> ops;
    for (const Change& c : m_pending) ops.push_back(c.fwd);
    return ops;
}

std::vector<Entity> SceneEdit::pendingDeleted() const {
    std::vector<Entity> gone;
    for (const Change& c : m_pending) {
        Scene one;
        std::string error;
        if (c.fwd.type == OpType::Delete && readScene(c.inv.value, one, error, nullptr) && !one.entities.empty()) gone.push_back(std::move(one.entities.front()));
    }
    return gone;
}

u32 SceneEdit::create(Entity e, u32 before) {
    if (!e.id) e.id = allocateId ? allocateId() : m_scene.nextId;
    if (!e.id || m_scene.find(e.id)) return 0;
    return apply({OpType::Create, e.id, {}, entityBlock(e), before}) ? e.id : 0;
}

void SceneEdit::remove(u32 id) {
    // The children go to the top level: said as ops of their own, so that undo gives them their parent back
    std::vector<u32> children;
    for (const Entity& e : m_scene.entities)
        if (e.parent == id) children.push_back(e.id);
    for (u32 child : children) apply({OpType::Unset, child, "parent", {}, 0});
    apply({OpType::Delete, id, {}, {}, 0});
}

void SceneEdit::removeSubtree(u32 id) {
    std::vector<std::pair<size_t, u32>> ids; // (depth, id)
    for (u32 sub : subtree(m_scene, id)) {
        size_t depth = 0;
        for (u32 p = sub; p != id && depth <= m_scene.entities.size(); ++depth) {
            const Entity* e = m_scene.find(p);
            if (!e) break;
            p = e->parent;
        }
        ids.emplace_back(depth, sub);
    }
    std::stable_sort(ids.begin(), ids.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    for (const auto& [depth, sub] : ids) remove(sub);
}

bool SceneEdit::applyStep(const Op& op) {
    const bool ok = apply(op);
    commit();
    return ok;
}

void SceneEdit::move(u32 id, u32 before) { apply({OpType::Move, id, {}, {}, before}); }

void SceneEdit::replace(const Scene& next) {
    const Environment before = m_scene.environment;
    update(before, next.environment);
    for (const Entity& e : std::vector<Entity>(m_scene.entities)) // children first
        if (!e.parent) removeSubtree(e.id);
    for (Entity e : next.entities) { // in file order; the parents once all are there
        e.parent = 0;
        create(std::move(e));
    }
    for (const Entity& e : next.entities)
        if (e.parent) setParent(e.id, e.parent);
}

void SceneEdit::become(const Scene& next) {
    update(Environment(m_scene.environment), next.environment);
    u32 after = 0; // from the last to the first: what a new object stands in front of is there already
    for (size_t i = next.entities.size(); i-- > 0;) {
        Entity e = next.entities[i];
        if (!m_scene.find(e.id)) {
            e.parent = 0;
            create(e, after);
        }
        after = e.id;
    }
    for (const Entity& e : next.entities)
        if (const Entity* now = m_scene.find(e.id)) update(Entity(*now), e);
    std::vector<u32> gone;
    for (const Entity& e : m_scene.entities)
        if (!next.find(e.id)) gone.push_back(e.id);
    for (const u32 id : gone)
        if (m_scene.find(id)) remove(id);
}

// ---------------------------------------------------------------- Undo

std::string SceneEdit::nameOf(const std::vector<Change>& step) const {
    // The name an object has now, or had when it was deleted
    const auto objectName = [&](u32 id) {
        if (const Entity* e = m_scene.find(id)) return mkkit::shortText(e->name, 28);
        for (const Change& c : step) {
            const std::string& block = c.fwd.type == OpType::Create ? c.fwd.value : c.inv.value;
            if (c.fwd.id != id || (c.fwd.type != OpType::Create && c.fwd.type != OpType::Delete)) continue;
            const size_t at = block.find("name ");
            if (at != std::string::npos) return mkkit::shortText(std::string_view(block).substr(at + 5, block.find('\n', at) - at - 5), 28);
        }
        return "#" + std::to_string(id);
    };
    std::vector<u32> created, deleted, objects;
    std::vector<std::string> keys;
    const auto addOnce = [](auto& list, const auto& item) {
        if (std::find(list.begin(), list.end(), item) == list.end()) list.push_back(item);
    };
    const auto wordOf = [](const std::string& key) { return key.rfind("field ", 0) == 0 ? key.substr(6) : key; };
    for (const Change& c : step) {
        if (c.fwd.type == OpType::Create) addOnce(created, c.fwd.id);
        else if (c.fwd.type == OpType::Delete) addOnce(deleted, c.fwd.id);
        else if (c.fwd.type == OpType::Asset || c.fwd.type == OpType::Table) addOnce(keys, c.fwd.key);
        else {
            addOnce(objects, c.fwd.id);
            addOnce(keys, c.fwd.type == OpType::Move ? std::string("order") : wordOf(c.fwd.key));
        }
    }
    const auto listed = [&](const char* sign, const std::vector<u32>& ids, u32 first) {
        return sign + objectName(first) + (ids.size() > 1 ? " (" + std::to_string(ids.size()) + ")" : std::string());
    };
    if (!created.empty()) return listed("+ ", created, created.front());
    if (!deleted.empty()) return listed("- ", deleted, deleted.back()); // children go first: the last one is what was deleted
    std::string out;
    for (size_t i = 0; i < objects.size() && i < 2; ++i) out += (i ? ", " : "") + (objects[i] ? objectName(objects[i]) : std::string("scene"));
    if (objects.size() > 2) out += "... (" + std::to_string(objects.size()) + ")";
    if (!objects.empty()) out += ": ";
    for (size_t i = 0; i < keys.size() && i < 3; ++i) out += (i ? ", " : "") + keys[i];
    if (keys.size() > 3) out += "...";
    // One value: from what to what. A drag recorded it many times: the first and the last count
    const Op &from = step.front().inv, &to = step.back().fwd;
    if (objects.size() == 1 && keys.size() == 1 && keys[0] != "rotation" && to.type == OpType::Set && from.type != OpType::Elem)
        out += " " + (from.type == OpType::Set ? mkkit::shortText(from.value, 28) + " → " : std::string()) + mkkit::shortText(to.value, 28);
    return out;
}

void SceneEdit::commit() {
    if (m_pending.empty()) return;
    Step step;
    step.changes = std::move(m_pending);
    m_pending.clear();
    std::string name = nameOf(step.changes);
    m_history.push(std::move(step), std::move(name));
}

void SceneEdit::pushBrush(int index, const std::string& file) {
    commit();
    Step step;
    step.brush = index;
    m_history.push(std::move(step), file);
}

bool SceneEdit::canStep(bool back) const { return m_history.canStep(back) || (back && !m_pending.empty()); }

bool SceneEdit::step(bool back, int* brush) {
    commit();
    const Step* top = m_history.peek(back);
    if (!top) return false;
    if (top->brush >= 0) {
        if (brush) *brush = top->brush;
        m_history.flip(back);
        return true;
    }
    const Step step = *top;
    m_history.flip(back); // the same step goes to the other side: undo and redo replay what was recorded
    // In a session a line that somebody else changed since is left alone: undo only takes back what is still mine
    const auto replay = [&](const Op& op, const Op& left) {
        if (m_session && !stillAsLeft(left)) {
            if (onConflict) onConflict("Not undone: another editor changed it since");
            return;
        }
        applyUnrecorded(op);
    };
    if (back) {
        for (size_t i = step.changes.size(); i-- > 0;) replay(step.changes[i].inv, step.changes[i].fwd);
    } else {
        for (const Change& c : step.changes) replay(c.fwd, c.inv);
    }
    return true;
}

void SceneEdit::reset() {
    m_pending.clear();
    m_history.clear();
    resyncCheck();
}

// ---------------------------------------------------------------- Check

void SceneEdit::resyncCheck() {
    m_checkOps.clear();
    m_checkReady = false;
    if (!m_check) return;
    std::string error;
    m_checkReady = m_checkDoc.parse(writeScene(m_scene), error);
}

void SceneEdit::setCheck(bool on) {
    m_check = on;
    resyncCheck();
}

size_t SceneEdit::verify() {
    if (!m_check) return m_mismatches;
    if (!m_checkReady) {
        resyncCheck();
        return m_mismatches;
    }
    std::string notes;
    for (const Op& op : m_checkOps) {
        std::string why;
        if (!m_checkDoc.apply(op, &why)) notes += "  dropped by the contract rules (" + why + "): " + mkcontract::coedit::opText(op).substr(0, 120) + "\n";
    }
    m_checkOps.clear();
    const std::string actual = writeScene(m_scene);
    if (m_checkDoc.text() != actual) {
        ++m_mismatches;
        Doc now;
        std::string error;
        std::string difference;
        if (now.parse(actual, error)) difference = m_checkDoc.difference(now);
        if (difference.empty()) difference = "  (same lines, different text)\n";
        if (report) report("Edit check: the scene was changed past the edit API (recorded ops | scene now):\n" + difference + notes);
        m_checkDoc = std::move(now);
        m_checkReady = error.empty();
    } else if (!notes.empty()) {
        if (report) report("Edit check: ops dropped by the contract rules but applied to the scene:\n" + notes);
    }
    return m_mismatches;
}

} // namespace mkrender::tool
