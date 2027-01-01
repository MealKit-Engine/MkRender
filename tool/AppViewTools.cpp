// MkRender window: copy and paste, vertex and surface snapping, the pivot, measuring, replacing, layers, side views.
#include "AppShared.h"

namespace mkrender::tool {

// ---------------------------------------------------------------- Copy and paste

void App::copySelected(bool cut) {
    const std::vector<u32> roots = selectedRoots();
    if (roots.empty()) return;
    ImGui::SetClipboardText(clipText(m_scene, roots).c_str());
    say(trn("Copied %d object(s): paste them here or in another scene"), static_cast<int>(roots.size()));
    if (cut) deleteSelected();
}

std::vector<u32> App::addCopies(std::vector<Entity> copies) {
    const std::vector<u32> fresh = m_edit.reserveIds(copies.size()); // the scene's next ids, or this editor's block in a session
    if (std::find(fresh.begin(), fresh.end(), 0u) != fresh.end()) {
        coeditNotice("No free object ids from the host yet: try again in a moment");
        return {};
    }
    Scene from;
    from.entities = copies; // the links among them count, as many as there are
    if (std::all_of(copies.begin(), copies.end(), [&](const Entity& e) { return m_scene.find(e.id); })) from.entities = m_scene.entities;
    std::map<u32, u32> remap;
    for (size_t i = 0; i < copies.size(); ++i) remap[copies[i].id] = fresh[i];
    std::vector<u32> roots;
    for (Entity& e : copies) {
        e.id = remap[e.id];
        if (const auto parent = remap.find(e.parent); parent != remap.end()) e.parent = parent->second;
        else roots.push_back(e.id);
    }
    relinkCopies(copies, from);
    createGroup(std::move(copies));
    return roots;
}

bool App::paste(const Vec3* at) {
    const char* text = ImGui::GetClipboardText();
    std::vector<Entity> copies;
    if (!text || !readClip(text, copies)) {
        say(trn("Nothing to paste: copy objects first"));
        return false;
    }
    if (at) {
        const Vec3 first = copies.front().position;
        for (Entity& e : copies)
            if (!e.parent) e.position += Vec3{at->x - first.x, at->y, at->z - first.z}; // heights above the floor stay heights above the point
    }
    for (Entity& e : copies)
        if (e.is(kKindProbe)) e.setField("bake", ""); // the picture of another place
    const size_t count = copies.size();
    // Pasted ids are the clipboard's own: moved out of the way of this scene's, which mean other objects
    const u32 shift = 0x40000000u;
    for (Entity& e : copies) {
        e.id += shift;
        if (e.parent) e.parent += shift;
    }
    const std::vector<u32> roots = addCopies(std::move(copies));
    if (roots.empty()) return false;
    m_selection = roots;
    m_selected = roots.back();
    say(trn("Pasted %d object(s)"), static_cast<int>(count));
    return true;
}

// ---------------------------------------------------------------- Replacing

void App::replaceSelected(const std::string& path) {
    const std::string ext = lower(utf8Of(pathOf(path).extension()));
    int done = 0, skipped = 0;
    if (ext != ".prefab") { // a model: only what the objects look like
        for (const u32 id : std::vector<u32>(m_selection)) {
            const Entity* e = m_scene.find(id);
            if (!e) continue;
            if (isMarker(*e) || isArea(*e) || e->is(kKindTerrain) || e->is(kKindScatter) || e->is(kKindSprite) || e->is(kKindTilemap)) {
                ++skipped;
                continue;
            }
            Entity next = *e;
            next.model = path;
            m_edit.update(Entity(*e), next);
            ++done;
        }
    } else { // whole objects: the prefab stands where each one stood
        const Scene* prefab = m_prefabs.get(path);
        if (!prefab) {
            say(trn("Cannot place %s: %s"), path.c_str(), m_prefabs.error(path).c_str());
            return;
        }
        std::vector<u32> placed;
        for (const u32 id : selectedRoots()) {
            const Entity old = *m_scene.find(id);
            const Transform at = worldTransform(m_scene, old);
            const std::vector<u32> ids = m_edit.reserveIds(prefab->entities.size());
            if (std::find(ids.begin(), ids.end(), 0u) != ids.end()) {
                coeditNotice("No free object ids from the host yet: try again in a moment");
                break;
            }
            Scene copies;
            const std::vector<u32> roots = placePrefab(copies, *prefab, {at.position, at.rotation, {1, 1, 1}}, ids, path);
            createGroup(copies.entities);
            for (const u32 root : roots) {
                if (old.parent) reparent(root, old.parent);
                else if (!old.folder.empty()) m_edit.setFolder(root, old.folder);
                if (!old.layer.empty()) m_edit.setLayer(root, old.layer);
            }
            m_edit.removeSubtree(id);
            placed.insert(placed.end(), roots.begin(), roots.end());
            ++done;
        }
        if (!placed.empty()) {
            m_selection = placed;
            m_selected = placed.back();
        }
    }
    if (skipped) say(trn("Replaced %d object(s) with %s, %d left: they show no model"), done, path.c_str(), skipped);
    else say(trn("Replaced %d object(s) with %s"), done, path.c_str());
}

// ---------------------------------------------------------------- Snapping to vertices and surfaces, measuring

App::ViewTool App::viewTool() const {
    if (m_toolDrag.tool != ViewTool::None) return m_toolDrag.tool;
    const ImGuiIO& io = ImGui::GetIO();
    if (m_measuring) return ViewTool::Measure;
    if (!m_selected || m_shot || io.WantTextInput || io.KeyCtrl || io.KeyAlt || io.KeySuper || ImGui::IsMouseDown(ImGuiMouseButton_Right) || m_matGraph.focused() || m_matFocused ||
        brushActive() || tilePaintActive())
        return ViewTool::None;
    if (ImGui::IsKeyDown(ImGuiKey_V)) return ViewTool::Vertex;
    if (ImGui::IsKeyDown(ImGuiKey_N)) return ViewTool::Surface;
    return ViewTool::None;
}

bool App::underSelection(const Entity& e) const {
    for (u32 id = e.id, depth = 0; id && depth <= m_scene.entities.size(); ++depth) {
        if (isSelected(id)) return true;
        const Entity* at = m_scene.find(id);
        id = at ? at->parent : 0;
    }
    return false;
}

bool App::surfaceUnder(f32 mx, f32 my, bool skipSelected, SurfaceHit& out) {
    Vec3 eye, dir;
    mouseRay(mx, my, eye, dir);
    f32 nearest = 1e30f;
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e) || isMarker(e) || isArea(e) || e.is(kKindScatter) || (e.is(kKindSprite) && !m_view2d) || (skipSelected && underSelection(e))) continue;
        Vec3 normal{0, 1, 0};
        const f32 d = rayEntity(e, eye, dir, false, &normal);
        if (d < 0.0f || d >= nearest) continue;
        nearest = d;
        out.normal = normal;
    }
    if (nearest < 1e29f) {
        out.position = eye + dir * nearest;
        return true;
    }
    out.normal = m_view2d ? Vec3{0, 0, -1} : Vec3{0, 1, 0};
    return rayPlane(eye, dir, {}, out.normal, out.position);
}

bool App::nearestVertex(f32 mx, f32 my, int which, Vec3& out) {
    constexpr f32 kReach = 14.0f;
    const Mat4 m = viewMatrix() * projMatrix();
    const auto toScreen = [&](Vec3 p, f32& x, f32& y, f32& depth) {
        const f32 cw = p.x * m.m[0][3] + p.y * m.m[1][3] + p.z * m.m[2][3] + m.m[3][3];
        if (cw <= 1e-4f) return false;
        x = m_uiX + ((p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0]) / cw * 0.5f + 0.5f) * m_uiW;
        y = m_uiY + (0.5f - (p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1]) / cw * 0.5f) * m_uiH;
        depth = dot(p - cameraEye(), cameraForward());
        return true;
    };
    f32 best = kReach, bestDepth = 1e30f;
    const auto offer = [&](Vec3 p) {
        f32 x, y, depth;
        if (!toScreen(p, x, y, depth)) return;
        const f32 d = std::hypot(x - mx, y - my);
        if (d > kReach || d > best + 1.0f || (d > best - 1.0f && depth >= bestDepth)) return; // about as near on the screen: the one in front
        best = d;
        bestDepth = depth;
        out = p;
    };
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e) || e.is(kKindScatter) || e.is(kKindTerrain)) continue;
        if (which && underSelection(e) != (which > 0)) continue;
        const Transform w = worldTransform(m_scene, e);
        const auto place = [&](Vec3 p) { return w.position + rotate(w.rotation, {p.x * w.scale.x, p.y * w.scale.y, p.z * w.scale.z}); };
        Vec3 lo, hi;
        if (!entityBounds(e, lo, hi)) {
            offer(w.position);
            continue;
        }
        // Only what the mouse is near: the box on the screen
        f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        bool whole = true;
        Vec3 corners[8];
        for (int i = 0; i < 8; ++i) {
            corners[i] = place({(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
            f32 x, y, depth;
            if (!toScreen(corners[i], x, y, depth)) {
                whole = false;
                continue;
            }
            x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
        if (whole && (mx < x0 - kReach || mx > x1 + kReach || my < y0 - kReach || my > y1 + kReach)) continue;
        const ModelEntry* model = !e.model.empty() && !isArea(e) && !e.is(kKindSprite) && !e.is(kKindTilemap) ? &m_assets.model(e.model) : nullptr;
        if (model && model->ok && !model->pick.empty() && !model->skinned()) {
            for (const Vec3& p : model->pick.points()) offer(place(p));
        } else {
            for (const Vec3& corner : corners) offer(corner);
        }
    }
    return bestDepth < 1e29f;
}

bool App::viewToolInput(bool free) {
    const ViewTool tool = viewTool();
    if (tool == ViewTool::None) return false;
    const ImGuiIO& io = ImGui::GetIO();
    const f32 mx = io.MousePos.x, my = io.MousePos.y;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto dot2d = [&](Vec3 p, ImU32 color) {
        f32 x, y;
        if (!project(p, x, y)) return;
        dl->AddRectFilled({x - 4.0f, y - 4.0f}, {x + 4.0f, y + 4.0f}, color);
        dl->AddRect({x - 5.0f, y - 5.0f}, {x + 5.0f, y + 5.0f}, IM_COL32(20, 20, 24, 220));
    };
    const ImU32 yellow = IM_COL32(255, 200, 60, 255), green = IM_COL32(110, 230, 130, 255);
    const bool clicked = free && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt; // Alt turns the camera

    if (tool == ViewTool::Measure) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !io.WantTextInput) {
            m_measuring = false;
            return false;
        }
        Vec3 at;
        SurfaceHit hit;
        bool found = false;
        if (free) {
            found = !io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_V) && nearestVertex(mx, my, 0, at);
            if (!found && surfaceUnder(mx, my, false, hit)) at = hit.position, found = true;
        }
        if (found) dot2d(at, green);
        if (found && clicked) {
            if (m_measured == 2) m_measured = 0;
            m_measure[m_measured++] = at;
            if (m_measured == 1) m_measure[1] = at;
        } else if (found && m_measured == 1) {
            m_measure[1] = at;
        }
        return !io.KeyAlt;
    }

    ToolDrag& drag = m_toolDrag;
    const auto begin = [&] {
        drag.tool = tool;
        drag.start.clear();
        for (const u32 id : selectedRoots()) {
            const Entity& e = *m_scene.find(id);
            if (id != m_selected && isLocked(e)) continue;
            const bool holds = id == m_selected || isDescendant(m_scene, m_selected, id);
            drag.start.insert(holds ? drag.start.begin() : drag.start.end(), {id, worldTransform(m_scene, e)});
        }
    };
    const bool held = drag.tool != ViewTool::None && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (drag.tool != ViewTool::None && !held) drag = {};

    if (tool == ViewTool::Vertex) {
        Vec3 at;
        if (m_movePivot) { // the pivot goes to a vertex
            if (free && nearestVertex(mx, my, 0, at)) {
                dot2d(at, green);
                if (clicked) {
                    m_pivotPoint = at;
                    m_pivotMode = PivotMode::Custom;
                }
            }
            return true;
        }
        if (!held) {
            if (!free || !nearestVertex(mx, my, 1, at)) return free;
            dot2d(at, yellow);
            if (clicked) {
                begin();
                drag.from = at;
            }
            return true;
        }
        const bool onVertex = nearestVertex(mx, my, -1, at);
        if (!onVertex) {
            Vec3 eye, dir;
            mouseRay(mx, my, eye, dir);
            if (!rayPlane(eye, dir, drag.from, cameraForward(), at)) return true;
        }
        for (const auto& [id, start] : drag.start)
            if (m_scene.find(id)) setWorld(id, {start.position + (at - drag.from), start.rotation, start.scale});
        dot2d(at, onVertex ? green : yellow);
        return true;
    }

    // Surface
    if (!held) {
        if (clicked) {
            if (const u32 hit = pickWhole(pick(mx, my)); hit && !isSelected(hit)) clickSelect(hit, false);
            begin();
        }
        return free;
    }
    SurfaceHit hit;
    if (drag.start.empty() || !surfaceUnder(mx, my, true, hit)) return true;
    const Transform first = drag.start.front().second;
    const Entity* e = m_scene.find(drag.start.front().first);
    if (!e) return true;
    Transform to = first;
    if (m_alignNormal && !m_view2d) to.rotation = alignUp(first.rotation, hit.normal);
    Vec3 lo, hi;
    const bool shape = entityBounds(*e, lo, hi);
    if (m_view2d) to.position = {hit.position.x, hit.position.y, first.position.z};
    else to.position = hit.position + hit.normal * (shape ? restDistance(lo, hi, to, hit.normal) : 0.0f);
    const Quat turn = normalizeQuat(mul(to.rotation, conjugate(first.rotation)));
    for (const auto& [id, start] : drag.start)
        if (m_scene.find(id)) setWorld(id, {to.position + rotate(turn, start.position - first.position), normalizeQuat(mul(turn, start.rotation)), start.scale});
    m_eulerFor = 0;
    dot2d(hit.position, green);
    return true;
}

void App::drawMeasure() {
    if (!m_measuring) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect({m_uiX, m_uiY}, {m_uiX + m_uiW, m_uiY + m_uiH}, true);
    const auto label = [&](ImVec2 at, const std::string& text) {
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        dl->AddRectFilled({at.x - 6.0f, at.y - 3.0f}, {at.x + size.x + 6.0f, at.y + size.y + 3.0f}, IM_COL32(16, 16, 18, 215), 4.0f);
        dl->AddText(at, IM_COL32(240, 240, 240, 255), text.c_str());
    };
    if (m_measured) {
        const Vec3 a = m_measure[0], b = m_measure[1], d = b - a;
        const Vec3 along[3] = {{b.x, a.y, a.z}, {b.x, a.y, b.z}, b}; // x, then z, then up: the steps the distance is made of
        const ImU32 axis[3] = {IM_COL32(240, 90, 90, 200), IM_COL32(90, 140, 255, 200), IM_COL32(110, 220, 110, 200)};
        Vec3 from = a;
        f32 ax, ay, bx, by;
        for (int i = 0; i < 3; ++i) {
            if (project(from, ax, ay) && project(along[i], bx, by)) dl->AddLine({ax, ay}, {bx, by}, axis[i], 1.5f);
            from = along[i];
        }
        if (project(a, ax, ay) && project(b, bx, by)) {
            dl->AddLine({ax, ay}, {bx, by}, IM_COL32(255, 200, 60, 255), 2.5f);
            dl->AddCircleFilled({ax, ay}, 4.0f, IM_COL32(255, 200, 60, 255));
            dl->AddCircleFilled({bx, by}, 4.0f, IM_COL32(255, 200, 60, 255));
            char text[128];
            std::snprintf(text, sizeof(text), "%.3g m\nx %.3g   y %.3g   z %.3g", static_cast<double>(length(d)), static_cast<double>(std::fabs(d.x)), static_cast<double>(std::fabs(d.y)),
                          static_cast<double>(std::fabs(d.z)));
            label({(ax + bx) * 0.5f + 14.0f, (ay + by) * 0.5f - 10.0f}, text);
        }
    }
    const char* hint = tr("Measuring: click two points, hold V for vertices, Esc ends");
    label({m_uiX + (m_uiW - ImGui::CalcTextSize(hint).x) * 0.5f, m_uiY + 16.0f}, hint);
    dl->PopClipRect();
}

// ---------------------------------------------------------------- Pivot

Vec3 App::gizmoPivot() {
    const Entity* e = m_scene.find(m_selected);
    if (!e) return m_pivot;
    if (m_pivotMode == PivotMode::Custom && m_pivotFor != m_selection) { // another selection: its own pivot
        m_pivotMode = PivotMode::Object;
        m_movePivot = false;
    }
    if (m_pivotMode == PivotMode::Custom) return m_pivotPoint;
    m_pivotFor = m_selection;
    const Vec3 origin = worldTransform(m_scene, *e).position;
    if (m_pivotMode == PivotMode::Object) return origin;
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const u32 id : m_selection)
        for (const u32 sub : subtree(m_scene, id)) {
            Vec3 a, b;
            worldBox(*m_scene.find(sub), a, b);
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z)};
            hi = {std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z)};
        }
    return lo.x <= hi.x ? (lo + hi) * 0.5f : origin;
}

void App::setPivotMode(PivotMode mode) {
    m_movePivot = false;
    m_pivotMode = mode;
}

// ---------------------------------------------------------------- Layers

std::string App::layerOf(const Entity& e) const {
    const Entity* at = &e;
    for (size_t depth = 0; at && depth <= m_scene.entities.size(); ++depth) {
        if (!at->layer.empty() || !at->parent) return at->layer;
        at = m_scene.find(at->parent);
    }
    return {};
}

std::vector<std::string> App::layerNames() const {
    std::set<std::string> names;
    for (const Entity& e : m_scene.entities)
        if (!e.layer.empty()) names.insert(e.layer);
    return {names.begin(), names.end()};
}

std::string App::layerStatePath() const {
    if (m_project.empty() || m_path.empty()) return {};
    return utf8Of(pathOf(m_project) / "build" / "editor" / (utf8Of(pathOf(m_path).stem()) + ".layers"));
}

// "hidden <layer>" and "locked <layer>" lines: this person's view of the scene, like the .view file beside it
void App::loadLayerState() {
    m_hiddenLayers.clear();
    m_lockedLayers.clear();
    const std::string path = layerStatePath();
    std::ifstream in(pathOf(path));
    std::string line;
    while (!path.empty() && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() <= 7) continue;
        if (line.rfind("hidden ", 0) == 0) m_hiddenLayers.insert(line.substr(7));
        if (line.rfind("locked ", 0) == 0) m_lockedLayers.insert(line.substr(7));
    }
}

void App::saveLayerState() const {
    const std::string path = layerStatePath();
    if (path.empty()) return;
    std::string text;
    for (const std::string& name : m_hiddenLayers) text += "hidden " + name + "\n";
    for (const std::string& name : m_lockedLayers) text += "locked " + name + "\n";
    std::error_code ec;
    if (text.empty() && !std::filesystem::exists(pathOf(path), ec)) return;
    std::filesystem::create_directories(pathOf(path).parent_path(), ec);
    std::ofstream(pathOf(path), std::ios::binary) << text;
}

bool App::layerPicker(const char* id, std::string& layer) {
    bool changed = false;
    const f32 arrow = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-arrow);
    changed |= inputString(id, layer);
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::BeginCombo((std::string(id) + "pick").c_str(), nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft)) {
        if (ImGui::Selectable(tr("(none)"), layer.empty())) layer.clear(), changed = true;
        for (const std::string& name : layerNames())
            if (ImGui::Selectable(name.c_str(), name == layer)) layer = name, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

void App::drawLayers() {
    bool* open = m_shell.dock.panel("Layers"); // nullptr: closed
    if (!open) return;
    // First run with a saved layout from before this window: a tab beside the hierarchy
    if (!ImGui::FindWindowSettingsByID(ImHashStr("###Layers")))
        if (const ImGuiWindow* tree = ImGui::FindWindowByName("###Hierarchy"); tree && tree->DockId) ImGui::SetNextWindowDockID(tree->DockId, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconLayers, "Layers").c_str(), open)) {
        const std::vector<std::string> names = layerNames();
        const f32 button = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        ImGui::BeginDisabled(m_selection.empty());
        ImGui::SetNextItemWidth(-button);
        const bool enter = ImGui::InputTextWithHint("##newlayer", tr("New layer for the selection"), m_newLayer, sizeof(m_newLayer), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((iconButton(kIconAdd, tr("Put the selection in a new layer")) || enter) && m_newLayer[0]) {
            for (const u32 id : m_selection) m_edit.setLayer(id, m_newLayer);
            m_newLayer[0] = '\0';
        }
        ImGui::EndDisabled();
        std::map<std::string, std::vector<u32>> members;
        for (const Entity& e : m_scene.entities) members[layerOf(e)].push_back(e.id);
        ImGui::Separator();
        if (names.empty()) mkkit::emptyState(tr("No layers yet. Select objects and name a layer above."));
        const auto toggle = [&](std::set<std::string>& set, const std::string& name) {
            if (!set.erase(name)) set.insert(name);
            saveLayerState();
        };
        for (const std::string& name : names) {
            ImGui::PushID(name.c_str());
            const bool hidden = m_hiddenLayers.count(name) != 0, locked = m_lockedLayers.count(name) != 0;
            if (iconButton(hidden ? kIconHide : kIconShow, hidden ? tr("Show the layer") : tr("Hide the layer"))) toggle(m_hiddenLayers, name);
            ImGui::SameLine();
            if (iconButton(locked ? kIconLock : kIconUnlock, locked ? tr("Unlock the layer") : tr("Lock the layer"), tr("Locked objects are not picked in the view"))) toggle(m_lockedLayers, name);
            ImGui::SameLine();
            const std::vector<u32>& ids = members[name];
            if (m_layerRenaming == name) {
                ImGui::SetNextItemWidth(-1);
                if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
                const bool done = ImGui::InputText("##rename", m_layerRename, sizeof(m_layerRename), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                if (done && m_layerRename[0]) {
                    std::vector<u32> own;
                    for (const Entity& e : m_scene.entities)
                        if (e.layer == name) own.push_back(e.id);
                    for (const u32 id : own) m_edit.setLayer(id, m_layerRename);
                    for (std::set<std::string>* set : {&m_hiddenLayers, &m_lockedLayers})
                        if (set->erase(name)) set->insert(m_layerRename);
                    saveLayerState();
                }
                if (done || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsItemDeactivated()) m_layerRenaming.clear();
            } else {
                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable((name + "  " + std::to_string(ids.size())).c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        m_layerRenaming = name;
                        std::snprintf(m_layerRename, sizeof(m_layerRename), "%s", name.c_str());
                    } else if (!hidden && !locked && !ids.empty()) {
                        m_selection = ids;
                        m_selected = ids.back();
                    }
                }
                ImGui::SetItemTooltip("%s", tr("Click selects its objects, double-click renames"));
                if (ImGui::BeginPopupContextItem("layerctx")) {
                    if (ImGui::MenuItem(tr("Select its objects"), nullptr, false, !ids.empty())) m_selection = ids, m_selected = ids.back();
                    if (ImGui::MenuItem(tr("Move the selection here"), nullptr, false, !m_selection.empty()))
                        for (const u32 id : m_selection) m_edit.setLayer(id, name);
                    if (ImGui::MenuItem(tr("Rename"))) {
                        m_layerRenaming = name;
                        std::snprintf(m_layerRename, sizeof(m_layerRename), "%s", name.c_str());
                    }
                    ImGui::Separator();
                    if (menuItem(kIconRemove, tr("Remove the layer (its objects stay)"))) {
                        std::vector<u32> own;
                        for (const Entity& e : m_scene.entities)
                            if (e.layer == name) own.push_back(e.id);
                        for (const u32 id : own) m_edit.setLayer(id, {});
                        m_hiddenLayers.erase(name);
                        m_lockedLayers.erase(name);
                        saveLayerState();
                    }
                    ImGui::EndPopup();
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Top, front and side views

u32 App::pickSide(const SideAxes& axes, const SideView& view, f32 mx, f32 my) {
    const Vec3 eye = view.unproject(axes, mx, my) - axes.forward * 4000.0f;
    u32 best = 0;
    f32 nearest = 1e30f;
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e) || isLocked(e) || (m_hiddenIcons.count(e.kind) && !isSelected(e.id))) continue;
        f32 d = -1.0f;
        if (isMarker(e) || e.is(kKindScatter)) {
            f32 x, y;
            const Vec3 at = worldTransform(m_scene, e).position;
            view.project(axes, at, x, y);
            if (iconShown(e) && std::hypot(x - mx, y - my) < 10.0f) d = 0.0f; // drawn over everything
        } else {
            d = rayEntity(e, eye, axes.forward, true);
        }
        if (d >= 0.0f && d < nearest) nearest = d, best = e.id;
    }
    return best;
}

void App::drawSideViews() {
    for (SidePicture& s : m_sides) s.visible = false;
    bool* open = m_shell.dock.panel("Side Views"); // nullptr: closed
    if (!open) {
        m_sideDrag = -1;
        return;
    }
    if (!ImGui::FindWindowSettingsByID(ImHashStr("###Side Views")))
        if (const ImGuiWindow* assets = ImGui::FindWindowByName("###Assets"); assets && assets->DockId) ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconSides, "Side Views").c_str(), open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const ImGuiIO& io = ImGui::GetIO();
        int shown = 0;
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine();
            checkbox(tr(sideAxes()[static_cast<size_t>(i)].name), &m_sideShown[i]);
            shown += m_sideShown[i];
        }
        ImGui::SameLine();
        if (iconButton(kIconFrame, tr("Frame selection"))) frameSelected();
        const ImVec2 area = ImGui::GetContentRegionAvail(), start = ImGui::GetCursorScreenPos();
        const bool beside = area.x >= area.y; // in a wide panel next to each other, in a tall one below
        const f32 gap = ImGui::GetStyle().ItemSpacing.x;
        const f32 w = shown ? (beside ? (area.x - gap * static_cast<f32>(shown - 1)) / static_cast<f32>(shown) : area.x) : 0.0f;
        const f32 h = shown ? (beside ? area.y : (area.y - gap * static_cast<f32>(shown - 1)) / static_cast<f32>(shown)) : 0.0f;
        for (int i = 0, slot = 0; i < 3; ++i) {
            if (!m_sideShown[i] || w < 40.0f || h < 40.0f) continue;
            const SideAxes& axes = sideAxes()[static_cast<size_t>(i)];
            SidePicture& s = m_sides[i];
            const ImVec2 at = beside ? ImVec2(start.x + (w + gap) * static_cast<f32>(slot), start.y) : ImVec2(start.x, start.y + (h + gap) * static_cast<f32>(slot));
            ++slot;
            SideView& view = s.view;
            view.center = m_sideCenter;
            view.halfHeight = m_sideHalf;
            view.x = at.x, view.y = at.y, view.width = w, view.height = h;
            s.visible = true;
            ImGui::SetCursorScreenPos(at);
            ImGui::PushID(i);
            ImGui::InvisibleButton("##side", {w, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
            const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
            ImGui::PopID();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 end{at.x + w, at.y + h};
            dl->PushClipRect(at, end, true);
            dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
            if (const mkrhi::Texture texture = s.drawn ? m_renderer->renderTargetTexture(s.target) : mkrhi::Texture{})
                dl->AddImage(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), texture))), at, end);

            // The mouse: the wheel zooms, the middle and right buttons move the view, the left one picks and moves objects
            if (hovered && io.MouseWheel != 0.0f) view.zoom(axes, std::pow(0.87f, io.MouseWheel), io.MousePos.x, io.MousePos.y);
            if (active && (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right)))
                view.center -= axes.right * (io.MouseDelta.x * view.metersPerPixel()) - axes.up * (io.MouseDelta.y * view.metersPerPixel());
            m_sideCenter = view.center;
            m_sideHalf = view.halfHeight;
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                const u32 hit = pickWhole(pickSide(axes, view, io.MousePos.x, io.MousePos.y));
                const bool toggle = io.KeyShift || io.KeyCtrl;
                if (toggle || !hit || !isSelected(hit)) clickSelect(hit, toggle);
                else m_selected = hit;
                m_sideStart.clear();
                if (hit && !toggle) {
                    m_sideDrag = i;
                    m_sideMoved = false;
                    m_sideGrab = view.unproject(axes, io.MousePos.x, io.MousePos.y);
                    for (const u32 id : selectedRoots())
                        if (const Entity& e = *m_scene.find(id); !isLocked(e)) m_sideStart.push_back({id, worldTransform(m_scene, e)});
                }
            }
            if (m_sideDrag == i && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_sideDrag = -1;
            if (m_sideDrag == i && !m_sideStart.empty()) {
                m_sideMoved |= ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f);
                Vec3 delta = view.unproject(axes, io.MousePos.x, io.MousePos.y) - m_sideGrab;
                if (io.KeyCtrl != m_alwaysSnap) {
                    const auto step = [&](Vec3 axis) { return std::round(dot(delta, axis) / m_snapMove) * m_snapMove; };
                    delta = axes.right * step(axes.right) + axes.up * step(axes.up);
                }
                if (m_sideMoved)
                    for (const auto& [id, from] : m_sideStart)
                        if (m_scene.find(id)) setWorld(id, {from.position + delta, from.rotation, from.scale});
            }

            // Grid: every step that is at least 12 pixels wide, ten of them brighter
            if (m_showGrid) {
                f32 step = std::max(m_gridStep, 0.01f);
                while (step / view.metersPerPixel() < 12.0f) step *= 10.0f;
                const Vec3 corner = view.unproject(axes, at.x, end.y);
                const f32 u0 = dot(corner, axes.right), v0 = dot(corner, axes.up), k = view.metersPerPixel();
                for (f32 u = std::ceil(u0 / step) * step; u < u0 + w * k; u += step) {
                    const f32 x = at.x + (u - u0) / k;
                    dl->AddLine({x, at.y}, {x, end.y}, IM_COL32(255, 255, 255, std::llround(u / step) % 10 == 0 ? 46 : 18));
                }
                for (f32 v = std::ceil(v0 / step) * step; v < v0 + h * k; v += step) {
                    const f32 y = end.y - (v - v0) / k;
                    dl->AddLine({at.x, y}, {end.x, y}, IM_COL32(255, 255, 255, std::llround(v / step) % 10 == 0 ? 46 : 18));
                }
            }
            for (const Entity& e : m_scene.entities) {
                if (isHidden(e)) continue;
                const bool selected = isSelected(e.id);
                Vec3 lo, hi;
                const bool shape = worldBox(e, lo, hi);
                if (!selected && (shape || !iconShown(e))) continue;
                f32 x0, y0, x1, y1;
                view.project(axes, lo, x0, y0);
                view.project(axes, hi, x1, y1);
                const ImU32 color = selected ? IM_COL32(255, 200, 60, 255) : IM_COL32(210, 210, 210, 200);
                if (shape && !isMarker(e)) dl->AddRect({std::min(x0, x1), std::min(y0, y1)}, {std::max(x0, x1), std::max(y0, y1)}, color, 0.0f, 0, 1.5f);
                else dl->AddCircle({x0, y0}, 5.0f, color, 0, 1.5f);
            }
            dl->AddText({at.x + 6.0f, at.y + 4.0f}, IM_COL32(235, 235, 235, 220), tr(axes.name));
            dl->PopClipRect();
        }
        ImGui::SetCursorScreenPos(start);
        ImGui::Dummy(area);
    }
    ImGui::End();
}

void App::prepareCameraPreview() {
    m_camWanted = false;
    const Entity* e = m_selected ? m_scene.find(m_selected) : nullptr;
    if (m_shot || !m_showCameraPreview || !e || !e->is(kKindCamera)) {
        m_camDrawn = false;
        return;
    }
    const CameraView view = cameraView(m_scene, *e);
    m_camFromSpawn = view.fromSpawn;
    m_camList.clear();
    fillScene(m_camList, false, true);
    FrameParams& frame = m_camFrame;
    frame = frameParams(false);
    frame.viewport = {0.0f, 0.0f, static_cast<f32>(kCameraPreviewWidth), static_cast<f32>(kCameraPreviewHeight)};
    const Vec3 up = std::fabs(view.forward.y) > 0.999f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    frame.viewProj = lookAtLH(view.eye, view.eye + view.forward, up) *
                     perspectiveReversedZ(view.fov * 3.14159265f / 180.0f, static_cast<f32>(kCameraPreviewWidth) / kCameraPreviewHeight, 0.05f, 2000.0f);
    frame.cameraPos = view.eye;
    frame.cameraForward = view.forward;
    frame.debugView = DebugView::None; // the game's picture whatever the view mode shows
    m_camWanted = true;
}

void App::drawCameraPreview() {
    const Entity* e = m_selected ? m_scene.find(m_selected) : nullptr;
    if (!m_showCameraPreview || !e || !e->is(kKindCamera) || !m_camDrawn || m_uiW < 360.0f || m_uiH < 260.0f) return;
    const mkrhi::Texture texture = m_renderer->renderTargetTexture(m_camTarget);
    if (!texture) return;
    const f32 width = std::min(360.0f, m_uiW * 0.4f);
    ImGui::SetNextWindowPos({m_uiX + 10.0f, m_uiY + m_uiH - 10.0f}, ImGuiCond_Always, {0.0f, 1.0f});
    if (ImGui::Begin("##cameraPreview", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        ImGui::TextUnformatted(e->name.c_str());
        ImGui::SameLine(width - ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.x);
        if (ImGui::SmallButton("x")) m_showCameraPreview = false, savePrefs();
        ImGui::SetItemTooltip("%s", tr("Close. View > Camera preview brings it back"));
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), texture))), {width, width * 9.0f / 16.0f});
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextDisabled("%s", m_camFromSpawn ? tr("At the start, with the player at the first spawn point") : tr("At the start of the game"));
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

// One of the views a frame, in turn: the panel costs one extra drawing of the scene while it is open, nothing while it is closed
void App::prepareSideViews() {
    m_sideDraw = -1;
    if (m_shot) return;
    for (int i = 0; i < 3 && m_sideDraw < 0; ++i) {
        const int at = (m_sideNext + i) % 3;
        if (m_sides[at].visible) m_sideDraw = at;
    }
    if (m_sideDraw < 0) return;
    m_sideNext = m_sideDraw + 1;
    SidePicture& s = m_sides[m_sideDraw];
    const SideAxes& axes = sideAxes()[static_cast<size_t>(m_sideDraw)];
    m_sideList.clear();
    fillScene(m_sideList, true, true);
    FrameParams& frame = m_sideFrame;
    frame = frameParams(false);
    frame.viewport = {0.0f, 0.0f, static_cast<f32>(kSideSize), static_cast<f32>(kSideSize)};
    const Vec3 eye = s.view.center - axes.forward * std::max(s.view.halfHeight * 2.0f, 10.0f);
    frame.viewProj = lookAtLH(eye, s.view.center, axes.up) * orthographicReversedZ(s.view.halfHeight, s.view.width / s.view.height, -4000.0f, 4000.0f);
    frame.cameraPos = eye;
    frame.cameraForward = axes.forward;
    frame.debugView = DebugView::None;
    frame.fogDensity = frame.heightFogDensity = 0.0f; // a plan, not a photo: nothing between the eye and the objects
    frame.post.bloomIntensity = frame.post.vignette = frame.post.grain = frame.post.chromaticAberration = 0.0f;
}

} // namespace mkrender::tool
