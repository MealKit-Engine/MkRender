// MkRender window: objects linked to a prefab (Prefab.h). Placing links them, a changed prefab file changes them, the inspector shows what an
// object has of its own and gives it to the prefab or takes it back.
#include "AppShared.h"
#include "SubScene.h"

namespace mkrender::tool {

const Scene* App::prefabOf(const Entity& e) {
    const Scene* prefab = e.prefab ? m_prefabs.get(e.prefab.file) : nullptr;
    if (e.prefab && !prefab) say(trn("Cannot read prefab %s: %s"), e.prefab.file.c_str(), m_prefabs.error(e.prefab.file).c_str());
    return prefab;
}

bool App::prefabBlocked() { return m_coedit.joined() && coeditBlocks("Changing prefabs"); }

// ---------------------------------------------------------------- Keeping up

void App::pollPrefabs() {
    if (m_time < m_prefabCheck || m_coedit.joined()) return; // in a session the host's files count
    m_prefabCheck = m_time + 1.0;
    std::map<std::string, std::filesystem::file_time_type> times;
    std::vector<std::string> files = prefabsOf(m_scene);
    for (size_t i = 0; i < files.size(); ++i) { // with what they hold
        if (!times.emplace(files[i], fileTime(m_assets.resolve(files[i]))).second) continue;
        for (const std::string& used : m_prefabs.uses(files[i])) files.push_back(used);
    }
    bool changed = false, added = false;
    for (const auto& [file, time] : times) {
        const auto known = m_prefabTimes.find(file);
        if (known == m_prefabTimes.end()) added = true;
        else changed |= known->second != time;
    }
    m_prefabTimes = std::move(times);
    if (changed || added) m_prefabs.clear(); // added: it may have been read for the scene that was open before
    if (changed || added) updateInstances();
}

void App::updateInstances() {
    endEditStep();
    Scene next = m_scene;
    std::vector<std::string> problems;
    std::function<u32()> allocate; // outside a session: the scene's next ids
    if (m_edit.session()) allocate = [this] { return m_edit.reserveIds(1).front(); };
    const int changed = updateScene(next, m_prefabs, &problems, allocate);
    for (const std::string& problem : problems) reportProblem(problem);
    if (!changed) return;
    m_edit.become(next);
    m_edit.commit();
    m_eulerFor = 0;
    say(trn("%d object(s) brought up to date with their prefabs"), changed);
}

void App::markOverrides() {
    if (!m_edit.hasPending()) return;
    std::set<u32> touched;
    for (const Op& op : m_edit.pendingOps())
        if (op.type == OpType::Set || op.type == OpType::Unset) touched.insert(op.id);
    for (const u32 id : touched) {
        const Entity* e = m_scene.find(id);
        const Scene* prefab = e && e->prefab ? m_prefabs.get(e->prefab.file) : nullptr;
        if (!prefab) continue;
        const std::vector<std::string> now = differences(m_scene, *e, *prefab);
        const std::vector<std::string> had = e->overrides; // e's list changes below
        for (const std::string& name : now)
            if (std::find(had.begin(), had.end(), name) == had.end()) m_edit.setOverride(id, name, true);
        for (const std::string& name : had)
            if (name.rfind("removed:", 0) != 0 && std::find(now.begin(), now.end(), name) == now.end()) m_edit.setOverride(id, name, false);
    }
    for (const auto& [id, name] : removedMarks(m_scene, m_edit.pendingDeleted(), m_prefabs)) m_edit.setOverride(id, name, true);
}

// ---------------------------------------------------------------- Files

bool App::writePrefabFile(const std::string& file, const std::string& text) {
    const auto write = [&](const std::string& name, const std::string& content) {
        const std::filesystem::path path = pathOf(m_assets.resolve(name));
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary);
        out << content;
        out.close();
        if (!out) say(trn("Cannot write %s"), name.c_str());
        return static_cast<bool>(out);
    };
    if (!write(file, text)) return false;
    if (isSceneFile(file)) {
        updateSceneHolders(file);
        return true;
    }
    m_prefabs.clear();
    for (const std::string& other : m_assets.files(".prefab")) // those that hold it: the game reads their own text
        if (other != file && m_prefabs.stale(other))
            if (const Scene* scene = m_prefabs.get(other); scene && write(other, writePrefab(scene->entities))) log("Prefab " + other + " brought up to date");
    m_prefabs.clear();
    m_prefabTimes.clear();
    m_prefabCheck = 0.0;
    return true;
}

void App::savePrefab(const std::string& name) {
    if (m_assets.assetsDir().empty()) return;
    const std::string file = "prefabs/" + name + ".prefab";
    const std::vector<u32> roots = selectedRoots();
    if (m_linkSaved) { // a prefab can't hold itself, straight or through another one
        std::vector<std::string> held;
        for (const u32 root : roots)
            for (const u32 id : subtree(m_scene, root))
                if (const Entity* e = m_scene.find(id); e->prefab && std::find(held.begin(), held.end(), e->prefab.file) == held.end()) held.push_back(e->prefab.file);
        for (size_t i = 0; i < held.size() && i < 1000; ++i) {
            if (held[i] == file) {
                say(trn("The selection comes from %s itself: use Apply all, or another name"), file.c_str());
                return;
            }
            for (const std::string& used : m_prefabs.uses(held[i]))
                if (std::find(held.begin(), held.end(), used) == held.end()) held.push_back(used);
        }
    }
    const std::string text = writePrefab(m_scene, roots);
    if (text.empty() || !writePrefabFile(file, text)) return;
    if (m_linkSaved) { // the objects become its first instance; the file numbers them in scene order (copyOut)
        endEditStep();
        std::vector<u32> ids;
        for (const Entity& e : m_scene.entities)
            if (underSelection(e)) ids.push_back(e.id);
        for (size_t i = 0; i < ids.size(); ++i) {
            Entity e = *m_scene.find(ids[i]);
            const Entity before = e;
            e.prefab = {ids.front(), static_cast<u32>(i) + 1, file};
            e.overrides.clear();
            m_edit.update(before, e);
        }
        m_edit.commit();
    }
    say(trn("Saved prefab %s"), file.c_str());
}

// ---------------------------------------------------------------- Overrides

void App::applyToPrefab(u32 id, const std::string& name) {
    endEditStep();
    const Entity* e = m_scene.find(id);
    const Scene* now = e && !prefabBlocked() ? prefabOf(*e) : nullptr;
    if (!now) return;
    const std::string file = e->prefab.file;
    Scene next = m_scene, prefab = *now;
    if (name.empty()) applyInstance(next, *next.find(id), prefab, m_prefabs);
    else if (!applyOverride(next, id, name, prefab, m_prefabs)) return;
    if (!writePrefabFile(file, sourceText(file, prefab))) return;
    m_edit.become(next);
    updateInstances(); // the other instances (closes the step)
    say(trn("Applied to %s"), file.c_str());
}

void App::revertToPrefab(u32 id, const std::string& name) {
    endEditStep();
    const Entity* e = m_scene.find(id);
    const Scene* prefab = e ? prefabOf(*e) : nullptr;
    if (!prefab) return;
    std::function<u32()> allocate;
    if (m_edit.session()) allocate = [this] { return m_edit.reserveIds(1).front(); };
    Scene next = m_scene;
    if (name.empty()) {
        for (const u32 member : instanceOf(m_scene, *e))
            for (const std::string& each : m_scene.find(member)->overrides) revertOverride(next, member, each, *prefab, allocate);
    } else {
        revertOverride(next, id, name, *prefab, allocate);
    }
    m_edit.become(next);
    m_edit.commit();
    m_eulerFor = 0;
}

void App::selectInstance() {
    const Entity* e = m_scene.find(m_selected);
    if (!e || !e->prefab) return;
    const Scene* prefab = m_prefabs.get(e->prefab.file);
    std::vector<u32> top;
    for (const u32 id : instanceOf(m_scene, *e))
        if (prefab ? isInstanceRoot(*m_scene.find(id), *prefab) : true) top.push_back(id);
    if (top.empty()) return;
    m_selection = top;
    m_selected = top.front();
}

void App::unpackSelected() {
    endEditStep();
    std::set<u32> ids;
    for (const u32 id : m_selection)
        if (const Entity* e = m_scene.find(id); e && e->prefab)
            for (const u32 member : instanceOf(m_scene, *e)) ids.insert(member);
    for (const u32 id : ids) {
        const Entity before = *m_scene.find(id);
        Entity e = before;
        e.prefab = {};
        e.overrides.clear();
        m_edit.update(before, e);
    }
    m_edit.commit();
    if (!ids.empty()) say(trn("Unpacked: %d object(s) no longer follow the prefab"), static_cast<int>(ids.size()));
}

// ---------------------------------------------------------------- Inspector

std::string App::overrideLabel(const Entity& e, const std::string& name) {
    static const std::pair<const char*, const char*> words[] = {{"name", trn("Name")},         {"kind", trn("Kind")},   {"parent", trn("Parent")}, {"position", trn("Position")},
                                                                {"rotation", trn("Rotation")}, {"scale", trn("Scale")}, {"model", trn("Model")},   {"color", trn("Color")},
                                                                {"flags", trn("Flags")}};
    for (const auto& [key, label] : words)
        if (name == key) return tr(label);
    if (name.rfind("field:", 0) == 0) {
        const KindField* field = findKindField(e.kind, name.substr(6));
        return field && !field->label.empty() ? field->label : name.substr(6);
    }
    if (name.rfind("removed:", 0) == 0) {
        const Scene* prefab = m_prefabs.get(e.prefab.file);
        const Entity* item = prefab ? prefab->find(static_cast<u32>(std::strtoul(name.c_str() + 8, nullptr, 10))) : nullptr;
        return trf("Deleted: %s", item ? item->name.c_str() : name.c_str() + 8);
    }
    return name;
}

void App::prefabMenuItems(const Entity& e) {
    if (!e.prefab) return;
    ImGui::Separator();
    if (menuItem(kIconLinked, tr("Select the whole instance"))) selectInstance();
    const bool scene = isSceneFile(e.prefab.file);
    if (scene && menuItem(kIconOpenFile, tr("Open the placed scene"))) openPlacedScene(e.prefab.file);
    if (menuItem(kIconUnlink, scene ? tr("Unpack scene") : tr("Unpack prefab"))) unpackSelected();
}

void App::drawPrefabInspector(const Entity& e) {
    if (!e.prefab) return;
    const bool scene = isSceneFile(e.prefab.file);
    const char* const unpack = scene ? tr("Unpack scene") : tr("Unpack prefab");
    if (!inspectorSection("prefab", scene ? tr("Placed scene") : tr("Prefab"))) return;
    row(tr("File"));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(e.prefab.file.c_str());
    if (const std::string base = m_prefabs.variantOf(e.prefab.file); !base.empty()) ImGui::SetItemTooltip("%s", trf("A variant of %s", base.c_str()).c_str());
    const Scene* prefab = m_prefabs.get(e.prefab.file);
    if (!prefab) {
        ImGui::TextColored(mkkit::danger(), "%s", trf("Cannot read it: %s", m_prefabs.error(e.prefab.file).c_str()).c_str());
        if (actionButton(kIconUnlink, unpack)) unpackSelected();
        return;
    }
    if (scene && actionButton(kIconOpenFile, tr("Open the placed scene"))) {
        openPlacedScene(e.prefab.file);
        return;
    }
    if (scene) ImGui::SetItemTooltip("%s", tr("Change it on its own. When you save it, every scene that holds it follows"));
    const std::vector<u32> members = instanceOf(m_scene, e);
    size_t total = addedTo(m_scene, e).size();
    for (const u32 id : members) total += m_scene.find(id)->overrides.size();
    // One action a frame, after the list is drawn: it changes the scene
    enum class Do { Nothing, Apply, Revert } what = Do::Nothing;
    std::string name;
    if (e.overrides.empty()) {
        if (scene) ImGui::TextDisabled("%s", total ? trf("This object is as in its scene; %d change(s) elsewhere in the placed scene", static_cast<int>(total)).c_str() : tr("As in its scene"));
        else ImGui::TextDisabled("%s", total ? trf("This object is as in the prefab; the instance has %d change(s)", static_cast<int>(total)).c_str() : tr("As in the prefab"));
    }
    for (const std::string& each : e.overrides) {
        ImGui::PushID(each.c_str());
        row(overrideLabel(e, each).c_str());
        if (iconButton(kIconUp, scene ? tr("Apply to the placed scene") : tr("Apply to the prefab"),
                       scene ? tr("Every scene that holds it gets the value. The scene file is written at once, undo doesn't change it back")
                             : tr("Every instance gets the value. The prefab file is written at once, undo doesn't change it back")))
            what = Do::Apply, name = each;
        ImGui::SameLine();
        if (iconButton(kIconDiscard, scene ? tr("Revert to the scene's value") : tr("Revert to the prefab's value"))) what = Do::Revert, name = each;
        ImGui::PopID();
    }
    ImGui::BeginDisabled(total == 0);
    if (ImGui::Button(tr("Apply all"))) what = Do::Apply, name.clear();
    ImGui::SetItemTooltip("%s", scene ? tr("Everything changed or added here goes into the scene file. It is written at once, undo doesn't change it back")
                                      : tr("Everything changed or added in this instance goes into the prefab. The file is written at once, undo doesn't change it back"));
    ImGui::SameLine();
    if (ImGui::Button(tr("Revert all"))) what = Do::Revert, name.clear();
    ImGui::SetItemTooltip("%s", scene ? tr("Every value changed here goes back to the scene file's; objects added here stay")
                                      : tr("Every changed value of the instance goes back to the prefab's; objects added under it stay"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(kIconLinked, tr("Select the whole instance"))) selectInstance();
    ImGui::SameLine();
    if (iconButton(kIconUnlink, unpack, scene ? tr("The objects stay as they are and no longer follow the scene file") : tr("The objects stay as they are and no longer follow the prefab"))) unpackSelected();
    const u32 id = e.id;
    if (what == Do::Apply) applyToPrefab(id, name);
    if (what == Do::Revert) revertToPrefab(id, name);
}

} // namespace mkrender::tool
