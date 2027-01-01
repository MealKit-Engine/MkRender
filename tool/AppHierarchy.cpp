// MkRender window: renaming in place, folders as groups, and reordering siblings by drag in the Hierarchy.
#include "AppShared.h"

namespace mkrender::tool {

void App::startRename(u32 id) {
    const Entity* e = m_scene.find(id);
    if (!e) return;
    m_renaming = id;
    m_folderRenaming.clear();
    m_renameFocus = true;
    m_filter[0] = '\0'; // a search shows a flat list without the field
    std::snprintf(m_rename, sizeof(m_rename), "%s", e->name.c_str());
    m_shell.dock.show("Hierarchy");
}

void App::startFolderRename(const std::string& folder) {
    m_renaming = 0;
    m_folderRenaming = folder;
    m_renameFocus = true;
    std::snprintf(m_rename, sizeof(m_rename), "%s", folder.c_str());
}

// The field over a row's name. True when a name was entered (m_rename); the field closes then, and on Esc or a click elsewhere
bool App::renameField(ImVec2 at, f32 right) {
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(at);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {ImGui::GetStyle().FramePadding.x, 0.0f});
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 4.0f, right - at.x));
    const bool appearing = m_renameFocus;
    if (appearing) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputText("##rename", m_rename, sizeof(m_rename), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape);
    bool done = entered, closed = entered || cancelled;
    if (!closed && !appearing && ImGui::IsItemDeactivated()) {
        done = ImGui::IsItemDeactivatedAfterEdit();
        closed = true;
    }
    if (ImGui::IsItemActive()) m_renameFocus = false;
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(back);
    if (closed) m_renameFocus = false;
    if (closed && !done) m_renaming = 0, m_folderRenaming.clear();
    return done && !cancelled;
}

void App::finishRename(u32 id) {
    if (const Entity* e = m_scene.find(id); e && m_rename[0] && e->name != m_rename) {
        Entity after = *e;
        after.name = m_rename;
        m_edit.update(*e, after);
    }
    m_renaming = 0;
}

void App::finishFolderRename(const std::string& folder) {
    if (m_rename[0] && folder != m_rename) {
        std::vector<u32> inside;
        for (const Entity& e : m_scene.entities)
            if (!e.parent && e.folder == folder) inside.push_back(e.id);
        for (const u32 id : inside) m_edit.setFolder(id, m_rename);
    }
    m_folderRenaming.clear();
}

// The selected objects into a new folder (the scene format's group; it holds top-level objects)
void App::groupSelected() {
    const std::vector<u32> roots = selectedRoots();
    if (roots.empty()) return;
    for (const u32 id : roots)
        if (const Entity* e = m_scene.find(id); e && e->parent) {
            say(trn("A folder holds top-level objects: move them to the top level first"));
            return;
        }
    std::string name = "Group";
    for (int n = 2; std::any_of(m_scene.entities.begin(), m_scene.entities.end(), [&](const Entity& e) { return e.folder == name; }); ++n)
        name = "Group " + std::to_string(n);
    for (const u32 id : roots) m_edit.setFolder(id, name);
    startFolderRename(name);
}

// `id` comes to stand beside `target` (before or after it), under the same parent or folder
void App::dropBeside(u32 id, u32 target, bool after) {
    const Entity* moved = m_scene.find(id);
    const Entity* to = m_scene.find(target);
    if (!moved || !to || id == target || (to->parent && isDescendant(m_scene, to->parent, id))) return;
    const u32 parent = to->parent;
    const std::string folder = to->folder;
    if (moved->parent != parent) reparent(id, parent);
    m_edit.setFolder(id, parent ? std::string() : folder);
    u32 before = target;
    if (after) { // in front of the next sibling; none: last
        before = 0;
        bool past = false;
        for (const Entity& e : m_scene.entities) {
            if (past && e.id != id && e.parent == parent) {
                before = e.id;
                break;
            }
            past |= e.id == target;
        }
    }
    m_edit.move(id, before);
}

// A hierarchy row as a drop target: its middle makes the dragged object a child, its top and bottom edges put it beside
void App::acceptRowDrop(u32 target) {
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    const f32 y = ImGui::GetIO().MousePos.y, edge = (hi.y - lo.y) * 0.28f;
    const int where = y < lo.y + edge ? -1 : y > hi.y - edge ? 1 : 0;
    const ImGuiDragDropFlags flags = ImGuiDragDropFlags_AcceptBeforeDelivery | (where ? ImGuiDragDropFlags_AcceptNoDrawDefaultRect : 0);
    const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragEntity, flags);
    if (!p) return;
    const u32 id = *static_cast<const u32*>(p->Data);
    if (where) {
        const f32 line = where < 0 ? lo.y - 1.0f : hi.y + 1.0f;
        ImGui::GetWindowDrawList()->AddLine({lo.x, line}, {hi.x, line}, ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f);
    }
    if (!p->IsDelivery()) return;
    if (where) dropBeside(id, target, where > 0);
    else reparent(id, target);
}

} // namespace mkrender::tool
