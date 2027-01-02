// MkRender window: Hierarchy, Inspector, Composition, Environment, Stats, viewport overlay.
#include "AppShared.h"
#include "SubScene.h"
#include "RenderDoc.h"

#include "CollisionShape.h"
#include "Lights.h"

namespace mkrender::tool {
void App::drawHierarchy() {
    m_rowHover = 0; // set again by the row under the mouse
    m_treeRow = 0;
    bool* open = m_shell.dock.panel("Hierarchy"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconTree, "Hierarchy").c_str(), open)) {
        updateBadges();
        if (iconButton(kIconAdd, tr("Add object"))) ImGui::OpenPopup("add");
        if (ImGui::BeginPopup("add")) {
            drawAddMenu();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        const SceneFilter filter = parseSceneFilter(m_filter);
        std::vector<u32> found;
        if (!filter.empty())
            for (const Entity& e : m_scene.entities) {
                const KindInfo* kind = findKind(e.kind);
                if (filter.matches({e.name, e.kind, (kind ? kind->label + " " : std::string()) + kindText(e.kind, e), isHidden(e), isLocked(e), m_badges.count(e.id) != 0, m_favorites.count(e.id) != 0}))
                    found.push_back(e.id);
            }
        const int shown = static_cast<int>(filter.empty() ? m_scene.entities.size() : found.size());
        const bool typing = ImGui::GetActiveID() == ImGui::GetID("##filter");
        ImGui::BeginGroup(); // the field and its count, for the tooltip
        mkkit::searchField("##filter", trf("Search (%s)", keysOf("Search").c_str()).c_str(), m_filter, sizeof(m_filter),
                           {.shown = shown, .total = static_cast<int>(m_scene.entities.size()), .focus = m_focusSearch == 1});
        ImGui::EndGroup();
        ImGui::SetItemTooltip("%s", tr("Names and kinds. Words: t:<kind>, is:hidden, is:locked, is:favorite, has:problem (the ! marks). Enter selects what is found"));
        if (typing && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !found.empty()) {
            m_selection = found;
            m_selected = found.back();
        }
        if (m_focusSearch == 1) m_focusSearch = 0;
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_TreeLines, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::BeginChild("tree")) {
            if (!filter.empty()) {
                if (!filter.unknown.empty()) ImGui::TextColored(mkkit::warning(), "%s", trf("Unknown search word: %s", filter.unknown.c_str()).c_str());
                else if (shown == 0 && !m_scene.entities.empty()) mkkit::noMatches();
                for (const Entity& e : m_scene.entities) {
                    if (std::find(found.begin(), found.end(), e.id) == found.end()) continue;
                    ImGui::PushID(static_cast<int>(e.id));
                    treeRowStripe();
                    if (ImGui::Selectable(e.name.c_str(), isSelected(e.id))) clickSelect(e.id, ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl);
                    if (ImGui::IsItemHovered()) m_rowHover = e.id;
                    treeRowMark(m_viewHover == e.id);
                    ImGui::PopID();
                }
            } else {
                // Favorites on top, to get back to them from anywhere in a long scene
                const bool any = std::any_of(m_scene.entities.begin(), m_scene.entities.end(), [&](const Entity& e) { return m_favorites.count(e.id) != 0; });
                if (any) treeRowStripe();
                if (any && ImGui::TreeNodeEx("##favorites",
                                             ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_DrawLinesToNodes, "%s",
                                             tr("Favorites"))) {
                    for (const Entity& e : m_scene.entities) {
                        if (!m_favorites.count(e.id)) continue;
                        ImGui::PushID(static_cast<int>(e.id));
                        // A leaf node, not a Selectable, so it gets its connecting line
                        treeRowStripe();
                        ImGui::TreeNodeEx("##favorite",
                                          ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                              ImGuiTreeNodeFlags_DrawLinesToNodes | (isSelected(e.id) ? ImGuiTreeNodeFlags_Selected : 0),
                                          "%s", e.name.empty() ? "(unnamed)" : e.name.c_str());
                        treeLeafLine();
                        if (ImGui::IsItemClicked()) {
                            clickSelect(e.id, ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl);
                            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) frameSelected();
                        }
                        if (ImGui::IsItemHovered()) m_rowHover = e.id;
                        treeRowMark(m_viewHover == e.id);
                        ImGui::PopID();
                    }
                    ImGui::TreePop();
                    ImGui::Separator();
                }
                // Folders (top-level objects only), then the objects without one, in file order
                std::set<std::string> folders;
                for (const Entity& e : m_scene.entities)
                    if (!e.parent && !e.folder.empty()) folders.insert(e.folder);
                for (const std::string& folder : folders) {
                    treeRowStripe();
                    // A new folder and the selection's are open
                    if (m_folderRenaming == folder) ImGui::SetNextItemOpen(true);
                    const bool renaming = m_folderRenaming == folder;
                    const bool open = ImGui::TreeNodeEx(folder.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DrawLinesToNodes, "[%s]",
                                                        renaming ? "" : folder.c_str());
                    const ImVec2 folderMin = ImGui::GetItemRectMin(), folderMax = ImGui::GetItemRectMax();
                    bool ungroup = false, rename = false;
                    if (ImGui::BeginPopupContextItem()) {
                        rename = ImGui::MenuItem(tr("Rename"));
                        ungroup = ImGui::MenuItem(tr("Ungroup"));
                        ImGui::EndPopup();
                    }
                    bool holdsHover = false; // closed, with the object under the mouse in the view inside
                    if (!open)
                        for (const Entity& e : m_scene.entities)
                            holdsHover |= !e.parent && e.folder == folder && m_viewHover && isDescendant(m_scene, m_viewHover, e.id);
                    treeRowMark(holdsHover);
                    if (ImGui::BeginDragDropTarget()) {
                        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragEntity)) {
                            const u32 id = *static_cast<const u32*>(p->Data);
                            reparent(id, 0);
                            if (m_scene.find(id)) m_edit.setFolder(id, folder);
                        }
                        ImGui::EndDragDropTarget();
                    }
                    if (rename) startFolderRename(folder);
                    if (ungroup) {
                        std::vector<u32> inside;
                        for (const Entity& e : m_scene.entities)
                            if (!e.parent && e.folder == folder) inside.push_back(e.id);
                        for (const u32 id : inside) m_edit.setFolder(id, {});
                    }
                    if (renaming && renameField({folderMin.x + ImGui::GetTreeNodeToLabelSpacing(), folderMin.y}, folderMax.x)) finishFolderRename(folder);
                    if (open) {
                        for (size_t i = 0; i < m_scene.entities.size(); ++i)
                            if (!m_scene.entities[i].parent && m_scene.entities[i].folder == folder) drawTreeNode(m_scene.entities[i]);
                        ImGui::TreePop();
                    }
                }
                for (size_t i = 0; i < m_scene.entities.size(); ++i)
                    if (!m_scene.entities[i].parent && m_scene.entities[i].folder.empty()) drawTreeNode(m_scene.entities[i]);
            }
            if (m_scene.entities.empty()) {
                const ImVec2 at = ImGui::GetCursorPos();
                mkkit::emptyState(tr("No objects in this scene yet."), [&] {
                    if (actionButton(kIconAdd, tr("Add object"))) ImGui::OpenPopup("addEmpty");
                    if (ImGui::BeginPopup("addEmpty")) {
                        drawAddMenu();
                        ImGui::EndPopup();
                    }
                });
                ImGui::SetCursorPos(at); // the empty space below still covers the panel (drops, right click)
                ImGui::SetNextItemAllowOverlap();
            }
            // Empty space: drop to move to the top level, click to clear the selection, right-click to add
            const ImVec2 avail = ImGui::GetContentRegionAvail();
            ImGui::InvisibleButton("##empty", {std::max(1.0f, avail.x), std::max(ImGui::GetFrameHeight(), avail.y)});
            if (ImGui::IsItemClicked()) m_selected = 0;
            if (ImGui::BeginPopupContextItem("emptyctx")) {
                if (beginIconMenu(kIconAdd, tr("Add object"))) {
                    drawAddMenu();
                    ImGui::EndMenu();
                }
                if (menuItem(kIconFrame, tr("Frame selection"), keysOf("Frame selection").c_str(), false, m_selected != 0)) frameSelected();
                ImGui::EndPopup();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragEntity)) {
                    const u32 id = *static_cast<const u32*>(p->Data);
                    reparent(id, 0);
                    if (m_scene.find(id)) m_edit.setFolder(id, {});
                }
                ImGui::EndDragDropTarget();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Inspector

namespace {

// The description in a field's label hints (`Name|description|unit=m|...`), "" without one
std::string fieldDescription(const KindField& f) {
    for (size_t start = 0; start <= f.hint.size();) {
        const size_t bar = std::min(f.hint.find('|', start), f.hint.size());
        const std::string part = f.hint.substr(start, bar - start);
        const std::string key = part.substr(0, std::min(part.find('='), part.size()));
        const bool hint = key == "required" || (part.find('=') != std::string::npos && (key == "group" || key == "unit" || key == "pick" || key == "gizmo" || key == "showIf" || key == "step" || key == "range"));
        if (!part.empty() && !hint) return part;
        start = bar + 1;
    }
    return {};
}

// The row of a field (mkkit/PropertyGrid.h) without its values: typed by the project's kinds, else by what the text looks like
mkkit::Property fieldProperty(const std::string& kind, const std::string& key, const std::string& value) {
    using Type = mkkit::PropertyType;
    static const std::vector<std::string> bodies = {"ThirdPerson", "FirstPerson", "TopDown", "Orbit", "Rail", "Fixed", "Free"}, eases = {"EaseInOut", "Linear", "Cut"};
    mkkit::Property p;
    p.key = key;
    if (const KindField* kf = findKindField(kind, key)) {
        p.label = kf->label;
        const std::string about = fieldDescription(*kf);
        p.tooltip = kf->label + "\n" + (about.empty() ? std::string() : about + "\n") + key + " (" + kf->type + ")" + (kf->view ? tr(", view only") : "");
        p.standard = kf->value;
        p.choices = kf->enumNames;
        if (kf->readOnly) p.type = Type::ReadOnly;
        else if (kf->type == "enum" && !kf->enumNames.empty()) p.type = Type::Enum;
        else if (kf->type == "bool") p.type = Type::Bool;
        else if (kf->type == "color") p.type = Type::Color;
        else if (kf->type == "int") p.type = Type::Int;
        else if (kf->type == "uint") p.type = Type::UInt;
        else if (kf->type == "float") p.type = Type::Float;
        else if (kf->type == "seconds") p.type = Type::Seconds;
        else if (f32 v[3]; kf->type == "vec3" && std::sscanf(value.c_str(), "%f %f %f", &v[0], &v[1], &v[2]) == 3) p.type = Type::Vec3;
        else if (kf->type == "string" || kf->type == "row" || kf->type == "text") p.type = Type::Text;
        if (p.type != Type::Text || kf->type == "string" || kf->type == "row" || kf->type == "text") return p;
    }
    f32 number = 0.0f;
    u8 color[4];
    if (kind == kKindCamera && (key == "body" || key == "ease")) p.type = Type::Enum, p.choices = key == "body" ? bodies : eases;
    else if (value == "true" || value == "false") p.type = Type::Bool;
    else if (parseColorText(value, color)) p.type = Type::Color;
    else if (parseFloat(value, number)) p.type = value.find_first_of(".eE") == std::string::npos ? Type::Int : Type::Float;
    return p;
}

} // namespace

// The `material` field (view only): a material of any model file of the project replaces the model's materials
void App::drawMaterialPicker(Entity& e, const std::string& model) {
    if (findKindField(e.kind, "material")) return; // a game field of the same name
    const std::string material = e.field("material");
    std::string name;
    const std::string file = materialFile(material, &name);
    // The first material of a file that has a name, "" without one
    const auto firstName = [this](const std::string& from) {
        for (const std::string& n : m_assets.model(from).materialNames)
            if (!n.empty()) return n;
        return std::string();
    };
    const bool instanced = isMaterialInstance(material);
    form::label(tr("Material"));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##material", material.empty() ? tr("(the model's own)") : file.empty() ? material.c_str() : file.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char search[64];
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
            m_libraryInstances = m_assets.files(".material");
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
        if (ImGui::Selectable(tr("(the model's own)"), material.empty())) e.setField("material", "");
        const std::string s = lower(search);
        for (const std::string& m : m_libraryInstances)
            if ((s.empty() || lower(m).find(s) != std::string::npos) && ImGui::Selectable(m.c_str(), m == material)) e.setField("material", m);
        for (const std::string& m : m_assets.modelFiles())
            if ((s.empty() || lower(m).find(s) != std::string::npos) && ImGui::Selectable(m.c_str(), m == file)) {
                const std::string first = firstName(m);
                if (first.empty()) say(trn("%s has no named materials"), m.c_str());
                else e.setField("material", m + "#" + first);
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("A material of any model replaces the model's materials, in the view and in the game"));
    if (instanced) {
        form::label("");
        if (ImGui::Button(tr("Edit material instance"))) openMaterialInstance(material);
    } else {
        if (file.empty()) return;
        form::label(tr("Material name"));
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##materialName", name.c_str())) {
            for (const std::string& n : m_assets.model(file).materialNames)
                if (!n.empty() && ImGui::Selectable(n.c_str(), n == name)) e.setField("material", file + "#" + n);
            ImGui::EndCombo();
        }
    }
    if (const std::string problem = m_assets.materialError(model, e.field("material")); !problem.empty()) ImGui::TextColored(mkkit::danger(), "%s", problem.c_str());
}

void App::drawFields(Entity& e) {
    int remove = -1;
    const float removeWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    std::set<std::string> shown; // drawn with their names above (AppFields.cpp)
    drawKnownFields(e, shown);
    for (size_t i = 0; i < e.fields.size(); ++i) {
        auto& [key, value] = e.fields[i];
        if (shown.count(key)) continue;
        ImGui::PushID(static_cast<int>(i));
        const KindField* kf = findKindField(e.kind, key);
        if (kf && !kf->readOnly && kf->hint.find("pick=list:flow.from") != std::string::npos) {
            // The names flow rows listen to; a new name can still be typed before its row exists
            const std::string about = fieldDescription(*kf);
            const float width = form::label(kf->label.empty() ? key.c_str() : kf->label.c_str(), (about.empty() ? key : about + "\n" + key).c_str());
            ImGui::SetNextItemWidth(std::max(width - removeWidth - ImGui::GetFrameHeight(), 1.0f));
            inputString("##v", value);
            ImGui::SameLine(0.0f, 0.0f);
            if (ImGui::BeginCombo("##names", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft)) {
                std::string table;
                readText(utf8Of(pathOf(m_project) / "assets" / "tables" / "flow.table"), table);
                const std::set<std::string> names = flowSources(table);
                if (names.empty()) ImGui::TextDisabled("%s", tr("assets/tables/flow.table names no object yet"));
                for (const std::string& name : names)
                    if (ImGui::Selectable(name.c_str(), name == value)) value = name;
                ImGui::EndCombo();
            }
        } else if ((key == "cookie" && e.is(kKindPointLight)) || (key == "image" && e.is(kKindDecal))) {
            const float width = form::label(kf && !kf->label.empty() ? kf->label.c_str() : key.c_str(), key.c_str());
            ImGui::SetNextItemWidth(std::max(width - removeWidth, 1.0f));
            picturePicker("##v", value);
        } else {
            mkkit::Property p = fieldProperty(e.kind, key, value);
            p.values = {value};
            p.trailing = removeWidth;
            if (mkkit::propertyRow(p, iconFont)) value = p.values[0];
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove this field line"))) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) e.fields.erase(e.fields.begin() + remove);
    if (const KindInfo* k = findKind(e.kind)) {
        size_t missing = 0;
        for (const KindField& f : k->fields) missing += e.field(f.path).empty() && std::none_of(e.fields.begin(), e.fields.end(), [&](const auto& l) { return l.first == f.path; });
        if (missing && ImGui::Button(trf("Add %d missing fields with defaults", static_cast<int>(missing)).c_str()))
            for (const KindField& f : k->fields)
                if (std::none_of(e.fields.begin(), e.fields.end(), [&](const auto& l) { return l.first == f.path; })) e.fields.push_back({f.path, f.value});
    }
    if (!form::foldSection(tr("Advanced"), tr("add a field line by name"))) return;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(tr("Add field")).x - ImGui::GetStyle().FramePadding.x * 4);
    ImGui::InputTextWithHint("##newfield", tr("field name"), m_newField, sizeof(m_newField));
    ImGui::SameLine();
    if (ImGui::Button(tr("Add field")) && m_newField[0] && !std::strchr(m_newField, ' ')) {
        e.setField(m_newField, "");
        m_newField[0] = '\0';
    }
}

// Several objects: what they have in common. A row where they differ says so; a new value goes to all of them, as one undo step
void App::drawManyInspector() {
    std::vector<Entity> all;
    for (const u32 id : m_selection)
        if (const Entity* e = m_scene.find(id); e && id != m_selected) all.push_back(*e);
    if (const Entity* e = m_scene.find(m_selected)) all.push_back(*e); // the last one: where a drag starts from
    if (all.empty()) return;
    const std::vector<Entity> base = all;
    ImGui::TextDisabled(tr("%zu objects selected"), all.size());

    using Type = mkkit::PropertyType;
    const auto row = [&](mkkit::Property p, auto get, auto set) {
        for (const Entity& e : all) p.values.push_back(get(e));
        const std::vector<std::string> before = p.values;
        if (!mkkit::propertyRow(p, iconFont)) return;
        for (size_t i = 0; i < all.size(); ++i)
            if (p.values[i] != before[i]) set(all[i], p.values[i]);
    };
    const auto named = [](const char* key, const char* label, Type type) {
        mkkit::Property p;
        p.key = key, p.label = label, p.type = type;
        return p;
    };
    const auto vec3 = [](const std::string& text, Vec3& out) { std::sscanf(text.c_str(), "%f %f %f", &out.x, &out.y, &out.z); };
    row(named("name", tr("Name"), Type::Text), [](const Entity& e) { return e.name; }, [](Entity& e, const std::string& v) { e.name = v; });
    row(named("kind", tr("Kind"), Type::ReadOnly), [this](const Entity& e) { return kindText(e.kind, e); }, [](Entity&, const std::string&) {});
    if (std::none_of(all.begin(), all.end(), [](const Entity& e) { return e.parent != 0; }))
        row(named("folder", tr("Folder"), Type::Text), [](const Entity& e) { return e.folder; }, [](Entity& e, const std::string& v) { e.folder = v; });
    row(named("layer", tr("Layer"), Type::Text), [](const Entity& e) { return e.layer; }, [](Entity& e, const std::string& v) { e.layer = v; });

    if (inspectorSection("transform", tr("Transform (parent-relative)"))) {
    mkkit::Property position = named("position", tr("Position"), Type::Vec3), rotation = named("rotation", tr("Rotation"), Type::Vec3), scale = named("scale", tr("Scale"), Type::Vec3);
    position.standard = "0 0 0", rotation.standard = "0 0 0", scale.standard = "1 1 1";
    rotation.speed = 0.5f, scale.speed = 0.02f;
    row(position, [](const Entity& e) { return floatsText(&e.position.x, 3); }, [&](Entity& e, const std::string& v) { vec3(v, e.position); });
    // The angles of a drag are kept: read back from the quaternion they can jump to others that mean the same
    if (m_manyEuler.size() != all.size() || !m_manyTurning) {
        m_manyEuler.clear();
        for (const Entity& e : all) m_manyEuler.push_back(toEuler(e.rotation));
    }
    size_t turned = 0;
    ImGui::BeginGroup();
    row(rotation,
        [&](const Entity&) {
            Vec3 shown = m_manyEuler[turned++];
            for (f32* v : {&shown.x, &shown.y, &shown.z}) *v = std::round(*v * 1000.0f) / 1000.0f;
            return floatsText(&shown.x, 3);
        },
        [&](Entity& e, const std::string& v) {
            Vec3& euler = m_manyEuler[static_cast<size_t>(&e - all.data())];
            vec3(v, euler);
            e.rotation = fromEuler(euler);
        });
    ImGui::EndGroup();
    m_manyTurning = ImGui::IsItemActive();
    row(scale, [](const Entity& e) { return floatsText(&e.scale.x, 3); }, [&](Entity& e, const std::string& v) { vec3(v, e.scale); });
    }

    if (inspectorSection("look", tr("Look"))) {
    row(named("color", tr("Color"), Type::Color),
        [](const Entity& e) {
            const u8 c[4] = {static_cast<u8>(e.color), static_cast<u8>(e.color >> 8), static_cast<u8>(e.color >> 16), static_cast<u8>(e.color >> 24)};
            return colorText(c);
        },
        [](Entity& e, const std::string& v) {
            u8 c[4];
            if (parseColorText(v, c)) e.color = rgba(c[0], c[1], c[2], c[3]);
        });
    row(named("checker", tr("Checker"), Type::Bool), [](const Entity& e) { return std::string(e.flags & kInstanceChecker ? "true" : "false"); },
        [](Entity& e, const std::string& v) { e.flags = v == "true" ? e.flags | kInstanceChecker : e.flags & ~kInstanceChecker; });
    }

    const bool fields = inspectorSection("fields", tr("Fields"));
    const auto has = [](const Entity& e, const std::string& key) { return std::any_of(e.fields.begin(), e.fields.end(), [&](const auto& f) { return f.first == key; }); };
    size_t left = 0;
    for (const auto& [key, value] : base.back().fields) {
        if (!fields) break;
        mkkit::Property p = fieldProperty(all.back().kind, key, value);
        std::map<std::string, mkkit::Property> byKind; // a long selection has few kinds
        // Told by the text alone where the kind doesn't say the type (no kind, a type this version doesn't know, a vec3 that isn't one)
        const auto ofKind = [&](const std::string& kind) -> const mkkit::Property& {
            const auto [it, fresh] = byKind.try_emplace(kind);
            if (fresh) it->second = fieldProperty(kind, key, {});
            return it->second;
        };
        const auto byText = [&](const Entity& e) { return ofKind(e.kind).type == Type::Text; };
        const auto propertyOf = [&](const Entity& e) { return byText(e) ? fieldProperty(e.kind, key, e.field(key)) : ofKind(e.kind); };
        // The same field only when every object has it as the same type (an enum with the same names)
        const bool common = std::all_of(all.begin(), all.end(), [&](const Entity& e) {
            if (!has(e, key)) return false;
            const mkkit::Property other = propertyOf(e);
            const auto number = [](Type t) { return t == Type::Int || t == Type::Float; };
            if (number(p.type) && number(other.type) && byText(all.back()) && byText(e)) {
                if (other.type == Type::Float) p.type = Type::Float;
                return true;
            }
            return other.type == p.type && other.choices == p.choices;
        });
        if (!common) {
            ++left;
            continue;
        }
        if (std::any_of(all.begin(), all.end(), [&](const Entity& e) { return propertyOf(e).standard != p.standard; })) p.standard.reset(); // kinds with other defaults
        row(p, [&](const Entity& e) { return e.field(key); }, [&](Entity& e, const std::string& v) { e.setField(key, v); });
    }
    if (left) ImGui::TextDisabled("%s", tr("Fields that not all of them have are left out."));
    for (size_t i = 0; i < all.size(); ++i) m_edit.update(base[i], all[i]);
}

bool App::inspectorSection(const char* key, const char* title) {
    const bool open = form::foldSection((std::string(title) + "###" + key).c_str(), nullptr, !m_closedSections.count(key));
    if (open == (m_closedSections.count(key) != 0)) {
        if (open) m_closedSections.erase(key);
        else m_closedSections.insert(key);
        savePrefs();
    }
    return open;
}

void App::drawInspector() {
    bool* open = m_shell.dock.panel("Inspector"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconInspector, "Inspector").c_str(), open)) {
        Entity* found = m_scene.find(m_selected);
        if (!found) {
            ImGui::TextDisabled(tr("%zu objects in the scene"), m_scene.entities.size());
            mkkit::emptyState(tr("Select an object in the hierarchy or the viewport."));
        } else if (m_selection.size() > 1) {
            drawManyInspector();
        } else {
            Entity e = *found; // the widgets edit this copy; update() turns what changed into edit ops
            const Entity base = e;
            ImGui::TextDisabled(tr("id %u"), e.id);
            ImGui::SameLine();
            if (iconButton(kIconPin, tr("Pin"), tr("Shows this object in Compare Objects, next to the selected one"))) pinObject(e.id);
            row(tr("Name"));
            inputString("##name", e.name);
            row(tr("Kind"));
            const KindInfo* current = findKind(e.kind);
            const bool kindOpen = ImGui::BeginCombo("##kind", kindText(e.kind, e).c_str());
            if (!kindOpen && current) {
                const char* more = e.is(kKindDecoration) ? tr("Only drawn: nothing collides with it. Pick the solid one to make it collide.")
                                   : e.is(kKindSolid)    ? tr("Drawn, and things collide with it.")
                                                         : "";
                ImGui::SetItemTooltip("%s%s%s", more, *more ? "\n" : "", trf("In the scene file and in code: %s", e.kind.c_str()).c_str());
            }
            if (kindOpen) {
                for (const KindInfo& k : kinds())
                    if (ImGui::Selectable((kindText(k.name, e) + "##" + k.name).c_str(), e.kind == k.name) && e.kind != k.name) {
                        e.kind = k.name;
                        for (const auto& [key, value] : defaultFields(k.name))
                            if (e.field(key).empty()) e.setField(key, value);
                    }
                ImGui::Separator();
                ImGui::TextDisabled(tr("Game kind (typed name):"));
                static char custom[64];
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
                if (ImGui::InputText("##custom", custom, sizeof(custom), ImGuiInputTextFlags_EnterReturnsTrue) && std::isalpha(static_cast<unsigned char>(custom[0]))) {
                    e.kind = custom;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndCombo();
            }
            if (!findKind(e.kind))
                ImGui::TextDisabled(m_kindsLoaded ? tr("Unknown kind: not in the project's object kinds; fields are kept as text.")
                                                  : tr("Game kind: fields are kept as text (no build/editor/kinds.txt yet: open the project in the editor once, or run <game>_headless --write-kinds)."));
            if (e.parent) {
                const Entity* parent = m_scene.find(e.parent);
                row(tr("Parent"));
                if (iconButton(kIconUp, tr("Unparent"), tr("Moves the object to the top level; it stays where it is"))) reparent(e.id, 0);
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(parent ? parent->name.c_str() : "?");
            } else {
                row(tr("Folder"));
                inputString("##folder", e.folder);
            }

            row(tr("Layer"));
            layerPicker("##layer", e.layer);
            drawPrefabInspector(*found);

            if (inspectorSection("transform", tr("Transform (parent-relative)"))) {
            row(tr("Position"));
            ImGui::DragFloat3("##pos", &e.position.x, 0.05f, 0.0f, 0.0f, "%.3f");
            if (m_eulerFor != e.id) m_euler = toEuler(e.rotation);
            row(tr("Rotation"));
            if (ImGui::DragFloat3("##rot", &m_euler.x, 0.5f, 0.0f, 0.0f, "%.1f")) e.rotation = fromEuler(m_euler);
            m_eulerFor = ImGui::IsItemActive() ? e.id : 0;
            row(tr("Scale"));
            ImGui::DragFloat3("##scale", &e.scale.x, 0.02f, 0.0f, 0.0f, "%.3f");
            if (e.is(kKindTerrain)) ImGui::SetItemTooltip(tr("The heightmap fills the object's box (scale)."));
            }

            const bool look = inspectorSection("look", tr("Look"));
            if (look) {
            const KindInfo* info = findKind(e.kind);
            const bool modelKind = !info || (!info->marker && !info->area && !e.is(kKindTerrain) && !e.is(kKindScatter) && !e.is(kKindSprite));
            if (modelKind) {
                row(tr("Model"));
                if (ImGui::BeginCombo("##model", e.model.empty() ? tr("(box)") : e.model.c_str(), ImGuiComboFlags_HeightLarge)) {
                    static char search[64];
                    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                    ImGui::SetNextItemWidth(-1);
                    ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
                    if (ImGui::Selectable(tr("(box)"), e.model.empty())) e.model.clear();
                    const std::string s = lower(search);
                    for (const std::string& m : m_assets.modelFiles())
                        if ((s.empty() || lower(m).find(s) != std::string::npos) && ImGui::Selectable(m.c_str(), m == e.model)) e.model = m;
                    ImGui::EndCombo();
                }
                dropAsset(e.model, {".glb", ".gltf", ".vrm"});
                if (!e.model.empty()) {
                    const ModelEntry& m = m_assets.model(e.model);
                    if (m.ok) ImGui::TextDisabled(tr("%u triangles, %u materials, %u textures"), m.triangles, m.materials, m.textures);
                    else ImGui::TextColored(mkkit::danger(), "%s", m.error.c_str());
                    // Notes about the file, wrapped; many of them fold away so the settings below stay in view
                    // What is said about its animation files stands at those, below
                    const size_t notes = m.ok && m.skinned() ? std::min(m.ownWarnings, m.warnings.size()) : m.warnings.size();
                    const bool folded = notes > 2;
                    if (notes && (!folded || ImGui::TreeNodeEx("##notes", ImGuiTreeNodeFlags_SpanAvailWidth, tr("%d notes about this file"), static_cast<int>(notes)))) {
                        ImGui::PushTextWrapPos(0.0f);
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                        for (size_t w = 0; w < notes; ++w) ImGui::TextUnformatted(m.warnings[w].c_str());
                        ImGui::PopStyleColor();
                        ImGui::PopTextWrapPos();
                        if (folded) ImGui::TreePop();
                    }
                    if (m.ok) drawModelImport(e.model, m);
                    if (m.ok) drawCollisionSettings(e.model, m);
                    drawMaterialPicker(e, e.model);
                }
            }
            if (e.is(kKindScatter) && !e.field("model").empty()) drawMaterialPicker(e, e.field("model"));
            f32 c[4];
            colorToFloats(e.color, c);
            row(tr("Color"));
            if (colorEdit("##color", c, ImGuiColorEditFlags_AlphaPreviewHalf)) e.color = floatsToColor(c);
            bool checker = (e.flags & kInstanceChecker) != 0;
            row(tr("Checker"));
            if (checkbox("##checker", &checker)) e.flags = checker ? e.flags | kInstanceChecker : e.flags & ~kInstanceChecker;
            }
            if (e.is(kKindScatter)) drawScatterModels(e);
            if (e.is(kKindScatter) || e.is(kKindTerrain)) drawBrushInspector(e);
            if (e.is(kKindScatter)) drawPlaceRules(e);
            if (e.is(kKindSprite)) drawSpriteInspector(e);
            if (e.is(kKindTilemap)) drawTilemapInspector(e);
            if (e.is(kKindPath)) drawPathInspector(e);
            if (!e.model.empty()) {
                const ModelEntry& m = m_assets.model(e.model);
                if (m.ok && m.skinned()) { // an object's clip stays in view with the look closed
                    std::string anim = e.field("anim");
                    const std::string clipName = anim.substr(0, anim.find(' '));
                    row(tr("Clip"));
                    if (ImGui::BeginCombo("##clip", clipName.empty() ? tr("(rest pose)") : clipName.c_str())) {
                        if (ImGui::Selectable(tr("(rest pose)"), clipName.empty())) e.setField("anim", "");
                        for (const AnimationClip& c : m.clips)
                            if (ImGui::Selectable(c.name.c_str(), c.name == clipName))
                                e.setField("anim", c.name + (anim.find(' ') != std::string::npos ? anim.substr(anim.find(' ')) : std::string()));
                        ImGui::EndCombo();
                    }
                    ImGui::SetItemTooltip(tr("The anim field (\"<clip> [offset seconds]\"), played in a loop like in the game view"));
                    row("");
                    if (m.clips.empty()) {
                        ImGui::PushTextWrapPos(0.0f);
                        ImGui::TextDisabled("%s", tr("No clips yet: add a file with animations under Animation files."));
                        ImGui::PopTextWrapPos();
                    } else if (!m_project.empty()) {
                        if (ImGui::Button(tr("Animation window"))) m_showAnim = true;
                        ImGui::SetItemTooltip("%s", tr("Timeline and events, state preview, held weapons, effects and trails"));
                    }
                }
            }
            if (e.is(kKindProbe)) {
                ImGui::BeginDisabled(bakingProbes() || m_project.empty());
                if (iconButton(kIconRefresh, tr("Bake this probe"), bakeWhy())) bakeProbes(e.id);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled(e.field("bake").empty() ? tr("not baked") : tr("box = influence area"));
            }

            if (inspectorSection("fields", tr("Fields"))) drawFields(e);
            watchPlaceRules(base, e);
            m_edit.update(base, e);
            if (const RulesAsk ask = std::exchange(m_rulesAsk, RulesAsk::None); ask != RulesAsk::None) {
                const u32 layer = e.id;
                if (ask == RulesAsk::Run) runPlaceRules({layer});
                else if (ask == RulesAsk::Clear) clearPlaced(layer);
                else forgetCleared(layer);
            }
            if (m_alongRequest) placeAlongPath(std::exchange(m_alongRequest, 0));
        }
    }
    ImGui::End();
}

void App::writeCompose(const std::string& text) {
    if (text == m_compose) return;
    const std::string path = utf8Of(pathOf(m_project) / "assets" / "game.compose");
    std::ofstream out(pathOf(path), std::ios::binary);
    out << text;
    out.close();
    if (!out) {
        say(trn("Cannot write %s"), path.c_str());
        return;
    }
    m_compose = text;
    m_composeTime = fileTime(path);
}

void App::drawComposeSetting(const std::string& kind, const ComposeUse& use, const KindField& field) {
    const std::string* set = nullptr;
    for (const auto& [key, value] : use.settings)
        if (key == field.path) set = &value;
    std::string value = set ? *set : field.value;
    const std::string id = kind + "/" + use.system + "/" + field.path;
    ImGui::PushID(field.path.c_str());
    // Parts of a list ("effect[1].percent") share their list's label, so the path tells them apart
    row(field.path.find('[') == std::string::npos ? field.label.c_str() : field.path.c_str());
    ImGui::SetItemTooltip("%s (%s)", field.path.c_str(), field.type.c_str());
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
    const auto apply = [&](const std::string& text) {
        m_composeUndo.push_back(m_compose);
        writeCompose(composeSet(m_compose, kind, use.system, field.path, &text));
    };
    if (field.readOnly) {
        ImGui::TextDisabled("%s", value.c_str());
    } else if (field.type == "bool") {
        bool on = value == "true";
        if (checkbox("##v", &on)) apply(on ? "true" : "false");
    } else if (field.type == "enum" && !field.enumNames.empty()) {
        if (ImGui::BeginCombo("##v", value.c_str())) {
            for (const std::string& name : field.enumNames)
                if (ImGui::Selectable(name.c_str(), name == value)) apply(name);
            ImGui::EndCombo();
        }
    } else {
        // Typed values are written when the widget is left, not on every key
        std::string text = m_composeEditId == id ? m_composeEdit : value;
        if (inputString("##v", text)) {
            m_composeEditId = id;
            m_composeEdit = text;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && m_composeEditId == id) {
            f32 number = 0.0f;
            const bool numeric = field.type == "int" || field.type == "uint" || field.type == "float" || field.type == "seconds";
            if (!numeric || parseFloat(m_composeEdit, number)) apply(m_composeEdit);
            else say(trn("Not a number: %s"), m_composeEdit.c_str());
            m_composeEditId.clear();
        }
    }
    if (set) {
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Back to the default"))) {
            m_composeUndo.push_back(m_compose);
            writeCompose(composeSet(m_compose, kind, use.system, field.path, nullptr));
        }
    }
    ImGui::PopID();
}

void App::drawComposeInput(const ComposeKind& kind, const ComposeUse& use, const std::string& input) {
    std::string from;
    for (const auto& [key, value] : use.settings)
        if (key == input && !value.empty() && value[0] == '@') from = value;
    ImGui::PushID(input.c_str());
    row(trf("%s from", input.c_str()).c_str());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##from", from.empty() ? tr("(its own setting)") : from.c_str() + 1)) {
        const auto set = [&](const std::string* value) {
            m_composeUndo.push_back(m_compose);
            writeCompose(composeSet(m_compose, kind.name, use.system, input, value));
        };
        if (ImGui::Selectable(tr("(its own setting)"), from.empty()) && !from.empty()) set(nullptr);
        for (const ComposeUse& other : kind.uses)
            for (const SystemInfo& s : m_systems)
                if (s.name == other.system && other.system != use.system)
                    for (const std::string& output : s.outputs) {
                        const std::string value = "@" + s.name + "." + output;
                        if (ImGui::Selectable(value.c_str() + 1, value == from) && value != from) set(&value);
                    }
        ImGui::EndCombo();
    }
    ImGui::PopID();
}

void App::drawComposition() {
    if (m_composeProject != m_project) {
        m_composeProject = m_project;
        m_composeTime = m_systemsTime = {};
        m_compose.clear();
        m_systems.clear();
        m_composeUndo.clear();
    }
    if (m_project.empty()) return;
    // Both files change outside: MkEditor reorders the one and writes the other
    const std::string composePath = utf8Of(pathOf(m_project) / "assets" / "game.compose");
    if (const auto time = fileTime(composePath); time != m_composeTime) {
        m_composeTime = time;
        std::string text;
        readText(composePath, text);
        if (text != m_compose) m_composeUndo.clear();
        m_compose = text;
    }
    const std::string systemsPath = utf8Of(pathOf(m_project) / "build" / "editor" / "systems.txt");
    if (const auto time = fileTime(systemsPath); time != m_systemsTime) {
        m_systemsTime = time;
        std::string error;
        if (!loadSystems(systemsPath, m_systems, error)) m_systems.clear();
    }
    if (m_compose.empty()) return;

    bool* open = m_shell.dock.panel("Composition"); // nullptr: closed
    if (!open) return;
    if (const ImGuiWindow* inspector = ImGui::FindWindowByName("###Inspector"); inspector && inspector->DockId)
        ImGui::SetNextWindowDockID(inspector->DockId, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconTree, "Composition").c_str(), open)) {
        if (m_systems.empty())
            ImGui::TextWrapped("%s", tr("No list of the game's systems yet: open the project in MkEditor once, or run <game>_headless --write-kinds."));
        ImGui::BeginDisabled(m_composeUndo.empty());
        if (iconButton(kIconDiscard, tr("Undo last change"), m_composeUndo.empty() ? tr("Nothing changed yet") : tr("Saved to assets/game.compose at once. Takes effect at the next play."))) {
            const std::string previous = m_composeUndo.back();
            m_composeUndo.pop_back();
            writeCompose(previous);
        }
        ImGui::EndDisabled();
        const std::vector<ComposeKind> composed = composeKinds(m_compose); // a copy: edits below rewrite the text
        const auto info = [this](const std::string& name) -> const SystemInfo* {
            for (const SystemInfo& s : m_systems)
                if (s.name == name) return &s;
            return nullptr;
        };
        for (const ComposeKind& kind : composed) {
            ImGui::PushID(kind.name.c_str());
            form::section(kind.name.c_str());
            for (const ComposeUse& use : kind.uses) {
                ImGui::PushID(use.system.c_str());
                const SystemInfo* system = info(use.system);
                const bool open = ImGui::TreeNodeEx("##use", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, "%s", use.system.c_str());
                if (system && !system->events.empty() && ImGui::IsItemHovered()) {
                    std::string list;
                    for (const std::string& e : system->events) list += (list.empty() ? "" : ", ") + e;
                    ImGui::SetTooltip(tr("Events: %s"), list.c_str());
                }
                ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
                if (iconButton(kIconRemove, tr("Take this system off the kind"))) {
                    m_composeUndo.push_back(m_compose);
                    writeCompose(composeRemove(m_compose, kind.name, use.system));
                }
                if (!m_systems.empty() && (!system || (!system->component && !system->view)))
                    ImGui::TextColored(mkkit::danger(), "%s", tr("The game code has no such system"));
                if (open) {
                    if (system) {
                        for (const std::string& input : system->inputs) drawComposeInput(kind, use, input);
                        for (const KindField& field : system->fields) {
                            const bool fed = std::any_of(use.settings.begin(), use.settings.end(), [&](const auto& set) {
                                return set.first == field.path && !set.second.empty() && set.second[0] == '@';
                            });
                            if (!fed) drawComposeSetting(kind.name, use, field); // else its input row says where from
                        }
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##add", tr("Add system..."), ImGuiComboFlags_HeightLarge)) {
                for (const SystemInfo& s : m_systems) {
                    const bool used = std::any_of(kind.uses.begin(), kind.uses.end(), [&](const ComposeUse& u) { return u.system == s.name; });
                    if (systemFitsKind(s, kind.name) && !used && ImGui::Selectable(s.name.c_str())) {
                        m_composeUndo.push_back(m_compose);
                        writeCompose(composeAdd(m_compose, kind.name, s.name, !s.view));
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
}

void App::drawEnvironment() {
    bool* open = m_shell.dock.panel("Environment"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconBrightness, "Environment").c_str(), open)) {
        Environment env = m_scene.environment; // the widgets edit this copy; update() turns what changed into edit ops
        const Environment base = env;
        if (actionButton(kIconBrightness, tr("Anime look"))) setAnimeLook(env);
        ImGui::SetItemTooltip("%s", tr("For toon and VRM models: sets neutral tone mapping and a sun and sky that show a texture's own colors. Only this scene changes"));
        drawTimeOfDay(env);
        form::section(tr("Sun"));
        const Vec3 d = normalize(env.sunDirection);
        f32 azimuth = std::atan2(d.x, d.z) / kDeg, elevation = std::asin(std::clamp(d.y, -1.0f, 1.0f)) / kDeg;
        row(tr("Azimuth"));
        bool sun = form::slider("##az", &azimuth, -180.0f, 180.0f, tr("%.1f deg"));
        row(tr("Elevation"));
        sun |= form::slider("##el", &elevation, -10.0f, 90.0f, tr("%.1f deg"));
        if (sun) env.sunDirection = {std::cos(elevation * kDeg) * std::sin(azimuth * kDeg), std::sin(elevation * kDeg), std::cos(elevation * kDeg) * std::cos(azimuth * kDeg)};
        row(tr("Sun color"));
        colorEdit("##suncolor", &env.sunColor.x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR, true);
        form::section(tr("Sky and fog (linear)"));
        row(tr("Sky"));
        colorEdit("##sky", &env.skyColor.x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float, true);
        row(tr("Ground"));
        colorEdit("##ground", &env.groundColor.x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float, true);
        row(tr("Fog color"));
        colorEdit("##fog", &env.fogColor.x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float, true);
        row(tr("Fog density"));
        ImGui::DragFloat("##fogd", &env.fogDensity, 0.0002f, 0.0f, 1.0f, "%.4f");
        // A file picker over the project's files of one kind (assets/textures/**.hdr, assets/lut/**.cube) plus free text
        const auto filePicker = [&](const char* id, std::string& value, const char* extension, const char* folder) {
            bool changed = false;
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
            changed |= inputString(id, value);
            ImGui::SameLine();
            if (ImGui::BeginCombo((std::string(id) + "pick").c_str(), nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft)) {
                if (ImGui::Selectable(tr("(none)"), value.empty())) value.clear(), changed = true;
                for (const std::string& f : m_assets.files(extension))
                    if (f.rfind(folder, 0) == 0 && ImGui::Selectable(f.c_str(), f == value)) value = f, changed = true;
                ImGui::EndCombo();
            }
            return changed;
        };
        form::section(tr("Sky HDRI"));
        row(tr("HDRI file"));
        filePicker("##hdri", env.hdri, ".hdr", "textures/");
        if (!env.hdri.empty()) {
            row(tr("Intensity"));
            ImGui::DragFloat("##hdrii", &env.hdriIntensity, 0.01f, 0.0f, 16.0f);
            row(tr("Rotation"));
            ImGui::DragFloat("##hdrir", &env.hdriRotation, 0.5f, -360.0f, 360.0f, tr("%.1f deg"));
            if (!m_environmentId) ImGui::TextDisabled(tr("Not loaded (see the log): the sky/ground colors are shown."));
            else ImGui::SetItemTooltip(tr("Baked once into build/cache/environments (the engine reads the same file)."));
        }
        form::section(tr("Reflection probes"));
        u32 probes = 0, baked = 0;
        for (const Entity& e : m_scene.entities)
            if (e.is(kKindProbe)) ++probes, baked += e.field("bake").empty() ? 0u : 1u;
        ImGui::Text(tr("%u in the scene, %u baked, %u drawn"), probes, baked, static_cast<u32>(m_probeList.size()));
        ImGui::BeginDisabled(probes == 0 || bakingProbes() || m_project.empty());
        if (iconButton(kIconRefresh, tr("Bake probes"), probes == 0 ? tr("The scene has no reflection probe") : bakeWhy())) bakeProbes();
        ImGui::EndDisabled();
        if (ImGui::BeginPopupContextItem("bakectx")) {
            environmentMenuItems();
            ImGui::EndPopup();
        }
        if (bakingProbes()) {
            ImGui::SameLine();
            ImGui::TextDisabled(tr("%u left"), static_cast<u32>(m_probeQueue.size()));
        }
        form::section(tr("Post-processing"));
        const auto boolRow = [&](const char* key, const char* label) {
            bool on = env.postValue(key) != "false";
            row(label);
            if (checkbox((std::string("##") + key).c_str(), &on)) env.setPost(key, on ? "true" : "false");
        };
        const auto floatRow = [&](const char* key, const char* label, f32 lo, f32 hi) {
            f32 v = 0.0f;
            parseFloat(env.postValue(key), v);
            row(label);
            if (form::slider((std::string("##") + key).c_str(), &v, lo, hi, "%.3f")) env.setPost(key, floatText(v));
        };
        const bool agx = env.postValue("toneMapping") != "false", neutral = !agx && env.postValue("neutral") == "true";
        const bool tone = agx || neutral; // the post pass leaves out the rest without it
        row(tr("Tone mapping"));
        const char* const curves[] = {tr("AgX (soft highlights)"), tr("Neutral (colors as painted)"), tr("Off (no effects)")};
        if (ImGui::BeginCombo("##toneMapping", curves[agx ? 0 : neutral ? 1 : 2])) {
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(curves[i], i == (agx ? 0 : neutral ? 1 : 2))) {
                    env.setPost("toneMapping", i == 0 ? "true" : "false");
                    env.setPost("neutral", i == 1 ? "true" : "false");
                }
            ImGui::EndCombo();
        }
        if (!tone) {
            ImGui::TextWrapped("%s", tr("Colors stay as painted. Exposure, bloom, vignette, grain, the LUT and FXAA need AgX or Neutral."));
            if (!m_project.empty() && !m_look.taa && !m_coedit.joined()) {
                if (ImGui::Button(tr("Smooth edges"))) setProjectSetting("taa", "true");
                ImGui::SetItemTooltip("%s", tr("Turns on temporal anti-aliasing in Project Settings, for every scene of the project"));
            }
        }
        ImGui::BeginDisabled(!tone);
        ImGui::BeginDisabled(neutral);
        boolRow("punchy", tr("Punchy look"));
        ImGui::EndDisabled();
        floatRow("exposure", tr("Exposure"), -4.0f, 4.0f);
        floatRow("bloomIntensity", tr("Bloom"), 0.0f, 1.0f);
        floatRow("bloomThreshold", tr("Bloom threshold"), 0.0f, 8.0f);
        Vec3 tint{1, 1, 1};
        parseVec3(env.postValue("bloomTint"), tint);
        row(tr("Bloom tint"));
        if (colorEdit("##tint", &tint.x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float, true)) env.setPost("bloomTint", floatsText(&tint.x, 3));
        floatRow("vignette", tr("Vignette"), 0.0f, 1.0f);
        floatRow("vignetteSmoothness", tr("Vignette start"), 0.0f, 1.0f);
        floatRow("grain", tr("Film grain"), 0.0f, 1.0f);
        floatRow("chromaticAberration", tr("Chromatic aberr."), 0.0f, 0.03f);
        ImGui::EndDisabled();
        form::section(tr("Height fog"));
        floatRow("heightFogDensity", tr("Density"), 0.0f, 0.5f);
        floatRow("heightFogBase", tr("Base height (m)"), -20.0f, 20.0f);
        floatRow("heightFogFalloff", tr("Falloff (per m)"), 0.01f, 3.0f);
        floatRow("heightFogMaxOpacity", tr("Max opacity"), 0.0f, 1.0f);
        ImGui::BeginDisabled(!tone);
        std::string lut = env.postValue("lut");
        row(tr("Color LUT"));
        if (filePicker("##lut", lut, ".cube", "lut/")) env.setPost("lut", lut);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(m_project.empty());
        if (iconButton(kIconCamera, tr("Grading capture"),
                       // One literal: the translation table and its test match whole strings
                       tr("Saves the view without the LUT to art/grading/<scene>.png with a neutral.cube beside it:\ngrade both in Resolve or Photoshop, export a .cube into assets/lut and pick it here."))) requestGradingCapture();
        ImGui::EndDisabled();
        if (ImGui::BeginPopupContextItem("gradingctx")) {
            environmentMenuItems();
            ImGui::EndPopup();
        }
        // The panel's actions on a right click anywhere that isn't a field (TOOL_DESIGN section 1 "second way in")
        if (ImGui::BeginPopupContextWindow("envctx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            environmentMenuItems();
            ImGui::EndPopup();
        }
        m_edit.update(base, env);
    }
    ImGui::End();
}

void App::environmentMenuItems() {
    if (menuItem(kIconBrightness, tr("Anime look"))) {
        Environment env = m_scene.environment;
        setAnimeLook(env);
        m_edit.update(m_scene.environment, env);
    }
    u32 probes = 0;
    for (const Entity& e : m_scene.entities) probes += e.is(kKindProbe) ? 1u : 0u;
    if (menuItem(kIconRefresh, tr("Bake probes"), nullptr, false, probes > 0 && !bakingProbes() && !m_project.empty())) bakeProbes();
    if (menuItem(kIconCamera, tr("Grading capture"), nullptr, false, !m_project.empty())) requestGradingCapture();
}

void App::drawStats() {
    bool* open = m_shell.dock.panel("Stats"); // nullptr: closed
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconPerformance, "Stats").c_str(), open)) {
        const RenderStats& s = m_renderer->stats();
        ImGui::TextWrapped(tr("%.0f fps, %u draw calls, %u instances"), m_fps, s.drawCalls, s.instances);
        if (s.gpuValid) ImGui::TextWrapped(tr("GPU %.2f ms (opaque %.2f, shadow %.2f, post %.2f)"), s.gpuFrameMs, s.gpuPassMs[0], s.gpuPassMs[1], s.gpuPassMs[2]);
        bool vsync = m_renderer->vsync();
        if (checkbox(tr("VSync"), &vsync)) m_renderer->setVsync(vsync);
        drawGpuGraph();
        ImGui::BeginDisabled(!renderDocAttached());
        if (ImGui::Button(tr("RenderDoc capture"))) renderDocCapture();
        ImGui::EndDisabled();
        if (!renderDocAttached()) ImGui::SetItemTooltip("%s", tr("Start MkRender from RenderDoc to capture a frame"));
    }
    ImGui::End();
}

void App::drawLog() {
    m_shell.dock.firstBeside("Stats"); // in layouts saved before it was a panel of its own
    bool* open = m_shell.dock.panel("Log");
    if (!open) return;
    if (ImGui::Begin(panelTitle(kIconInfo, "Log").c_str(), open, ImGuiWindowFlags_NoFocusOnAppearing)) {
        if (ImGui::BeginChild("log")) {
            ImGui::PushTextWrapPos(0.0f);
            for (const std::string& w : m_warnings) ImGui::TextColored(mkkit::warning(), "%s", w.c_str());
            for (const std::string& line : m_log) ImGui::TextUnformatted(line.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Viewport

void App::drawOverlay() {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect({m_uiX, m_uiY}, {m_uiX + m_uiW, m_uiY + m_uiH}, true);
    const auto boxLines = [&](const Transform& w, Vec3 lo, Vec3 hi, ImU32 color, f32 thickness) {
        Vec3 corners[8];
        for (int i = 0; i < 8; ++i) {
            const Vec3 l{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
            corners[i] = w.position + rotate(w.rotation, {l.x * w.scale.x, l.y * w.scale.y, l.z * w.scale.z});
        }
        static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& edge : edges) {
            f32 ax, ay, bx, by;
            if (project(corners[edge[0]], ax, ay) && project(corners[edge[1]], bx, by)) dl->AddLine({ax, ay}, {bx, by}, color, thickness);
        }
    };
    const ImU32 selectedColor = IM_COL32(255, 200, 60, 255);
    if (m_showCollision)
        for (const Entity& e : m_scene.entities) {
            if (!e.is(kKindSolid) || isHidden(e)) continue;
            const Transform w = worldTransform(m_scene, e);
            const ImU32 color = IM_COL32(90, 230, 120, 190);
            const ModelEntry* model = e.model.empty() ? nullptr : &m_assets.model(e.model);
            if (!model || !model->ok) { // the game makes a box of the object's size
                boxLines(w, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, color, 1.0f);
                continue;
            }
            // What the model's import settings say (the hull without them), stretched as the engine does
            const std::vector<Vec3> lines = collisionLines(importOf(e.model).settings, {model->boundsMin, model->boundsMax, &model->hull, &model->triangleEdges}, w.scale);
            const auto place = [&](Vec3 p) { return w.position + rotate(w.rotation, p); };
            for (size_t i = 0; i + 1 < lines.size(); i += 2) {
                f32 ax, ay, bx, by;
                if (project(place(lines[i]), ax, ay) && project(place(lines[i + 1]), bx, by)) dl->AddLine({ax, ay}, {bx, by}, color, 1.0f);
            }
        }
    if (m_showNavMesh) drawNavMesh(dl);
    // While the ground is being brushed nothing lies over it: no grid, and only a faint box
    const Entity* brushed = brushActive() ? m_scene.find(m_selected) : nullptr;
    const bool groundBrush = brushed && brushed->is(kKindTerrain);
    if (m_showGrid && !groundBrush) { // lines on y = 0 around the pivot, every grid step, brighter every 10
        // Over a terrain the lines are faint: they would wash out its layers
        std::vector<std::pair<Vec3, Vec3>> ground; // x/z boxes
        if (!m_view2d)
            for (const Entity& e : m_scene.entities)
                if (e.is(kKindTerrain) && !isHidden(e)) {
                    const Transform w = worldTransform(m_scene, e);
                    const Vec3 half{std::fabs(w.scale.x) * 0.5f, 0.0f, std::fabs(w.scale.z) * 0.5f};
                    ground.emplace_back(w.position - half, w.position + half);
                }
        const f32 step = std::max(m_gridStep, 0.01f) * (m_distance > 400.0f * m_gridStep ? 10.0f : 1.0f);
        const int half = 40;
        // 3D: the y = 0 floor; 2D: the z = 0 plane the game plays on (second coordinate is y)
        const f32 cx = std::round(m_pivot.x / step) * step, cz = std::round((m_view2d ? m_pivot.y : m_pivot.z) / step) * step;
        const auto at = [&](f32 u, f32 v) { return m_view2d ? Vec3{u, v, 0.0f} : Vec3{u, 0.0f, v}; };
        for (int i = -half; i <= half; ++i) {
            const f32 o = static_cast<f32>(i) * step;
            for (int axis = 0; axis < 2; ++axis) {
                const bool major = std::llround(((axis ? cx : cz) + o) / step) % 10 == 0;
                const ImU32 c = major ? IM_COL32(255, 255, 255, 50) : IM_COL32(255, 255, 255, 22);
                const int segments = ground.empty() ? 8 : 40;
                for (int s = 0; s < segments; ++s) {
                    const f32 t0 = -half * step + 2.0f * half * step * s / segments, t1 = -half * step + 2.0f * half * step * (s + 1) / segments;
                    const Vec3 a = axis ? at(cx + o, cz + t0) : at(cx + t0, cz + o);
                    const Vec3 b = axis ? at(cx + o, cz + t1) : at(cx + t1, cz + o);
                    f32 ax, ay, bx, by;
                    const Vec3 mid = (a + b) * 0.5f;
                    const bool overGround = std::ranges::any_of(ground, [&](const auto& box) {
                        return mid.x > box.first.x && mid.x < box.second.x && mid.z > box.first.z && mid.z < box.second.z;
                    });
                    const ImU32 color = overGround ? (c & ~IM_COL32_A_MASK) | (((c >> IM_COL32_A_SHIFT) / 4) << IM_COL32_A_SHIFT) : c;
                    if (project(a, ax, ay) && project(b, bx, by)) dl->AddLine({ax, ay}, {bx, by}, color, 1.0f);
                }
            }
        }
    }
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e)) continue;
        const Transform w = worldTransform(m_scene, e);
        const bool selected = isSelected(e.id);
        if (e.is(kKindCamera) && (iconShown(e) || selected)) { // frustum: looks along +z of the object
            f32 fov = 0.0f;
            parseFloat(e.field("fov"), fov);
            if (fov <= 0.0f) fov = 60.0f; // the engine's default player setting
            const f32 len = 2.0f, hy = std::tan(fov * kDeg * 0.5f) * len, hx = hy * 16.0f / 9.0f;
            const Vec3 corners[4] = {{-hx, -hy, len}, {hx, -hy, len}, {hx, hy, len}, {-hx, hy, len}};
            ImVec2 sc[4];
            bool ok[4];
            f32 ox, oy;
            const bool origin = project(w.position, ox, oy);
            const ImU32 c = selected ? selectedColor : IM_COL32(150, 220, 150, 170);
            for (int i = 0; i < 4; ++i) ok[i] = project(w.position + rotate(w.rotation, corners[i]), sc[i].x, sc[i].y);
            for (int i = 0; i < 4; ++i) {
                if (ok[i] && origin) dl->AddLine({ox, oy}, sc[i], c, 1.0f);
                if (ok[i] && ok[(i + 1) % 4]) dl->AddLine(sc[i], sc[(i + 1) % 4], c, 1.0f);
            }
        }
        if (isArea(e)) {
            const KindInfo* kindInfo = findKind(e.kind);
            const bool game = !kindInfo || kindInfo->game;
            if (iconShown(e) || selected)
                boxLines(w, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f},
                         selected ? selectedColor : game ? IM_COL32(255, 150, 220, 150) : IM_COL32(120, 200, 255, 160), selected ? 2.0f : 1.0f);
            f32 x, y;
            if ((selected || ImGui::GetIO().KeyAlt) && project(w.position, x, y)) dl->AddText({x, y}, IM_COL32(230, 230, 230, 230), e.name.c_str());
            continue;
        }
        if (e.is(kKindPath)) { // the polyline through the points (and back to the first when closed); handles come from drawPathHandles
            if (!iconShown(e) && !selected) continue;
            const std::vector<Vec3> local = parsePathPoints(e.field("points"));
            const bool closed = e.field("closed") == "true" && local.size() >= 3;
            const ImU32 color = selected ? selectedColor : IM_COL32(120, 230, 160, 200);
            std::vector<Vec3> world, curve; // world: the control points (handles); curve: what the engine walks (the smooth sampling, or the same points)
            for (const Vec3& p : local) world.push_back(w.position + rotate(w.rotation, {p.x * w.scale.x, p.y * w.scale.y, p.z * w.scale.z}));
            curve = e.field("smooth") == "true" ? smoothPathPoints(world, closed, std::atoi(e.field("smoothSteps").empty() ? "8" : e.field("smoothSteps").c_str())) : world;
            for (size_t i = 0; i + 1 < curve.size() + (closed ? 1u : 0u); ++i) {
                f32 ax, ay, bx, by;
                if (!project(curve[i], ax, ay) || !project(curve[(i + 1) % curve.size()], bx, by)) continue;
                dl->AddLine({ax, ay}, {bx, by}, color, selected ? 2.0f : 1.5f);
                const f32 dx = bx - ax, dy = by - ay, len = std::hypot(dx, dy); // a small arrow in the middle shows the walking direction
                if (len > 24.0f) {
                    const ImVec2 mid{(ax + bx) * 0.5f, (ay + by) * 0.5f}, dir{dx / len, dy / len};
                    dl->AddTriangleFilled({mid.x + dir.x * 5.0f, mid.y + dir.y * 5.0f}, {mid.x - dir.x * 4.0f - dir.y * 4.0f, mid.y - dir.y * 4.0f + dir.x * 4.0f},
                                          {mid.x - dir.x * 4.0f + dir.y * 4.0f, mid.y - dir.y * 4.0f - dir.x * 4.0f}, color);
                }
            }
            for (size_t i = 0; i < world.size(); ++i) {
                f32 x, y;
                if (!project(world[i], x, y)) continue;
                dl->AddCircleFilled({x, y}, selected ? 4.0f : 3.0f, color);
                if (selected) dl->AddText({x + 7.0f, y - 7.0f}, IM_COL32(230, 230, 230, 230), std::to_string(i + 1).c_str());
            }
            continue;
        }
        if (isMarker(e) || e.is(kKindScatter) || (e.is(kKindSprite) && spriteSheet(e).image.empty())) {
            if (!iconShown(e) && !selected) continue;
            f32 x, y;
            if (!project(w.position, x, y)) continue;
            ImU32 color = IM_COL32(200, 200, 200, 230);
            const char* glyph = "?";
            if (e.is(kKindSpawn)) color = IM_COL32(255, 220, 90, 240), glyph = "S";
            else if (e.is(kKindEffect)) color = IM_COL32(255, 170, 80, 240), glyph = "P";
            else if (e.is(kKindPointLight)) {
                u8 c[4] = {255, 214, 160, 255};
                parseColorText(e.field("color"), c);
                color = IM_COL32(c[0], c[1], c[2], 240);
                glyph = "L";
                if (selected) drawSpotCone(e, color), drawAreaLight(e, color);
                if (selected && !isSpot(e) && !findKindField(e.kind, "range")) { // range circle on the ground plane (with a kinds file: the range handle)
                    f32 range = 6.0f;
                    parseFloat(e.field("range"), range);
                    ImVec2 prev{};
                    bool havePrev = false;
                    for (int i = 0; i <= 48; ++i) {
                        const f32 a = static_cast<f32>(i) / 48.0f * 2.0f * kPi;
                        f32 px, py;
                        const bool ok = project(w.position + Vec3{std::cos(a) * range, 0.0f, std::sin(a) * range}, px, py);
                        if (ok && havePrev) dl->AddLine(prev, {px, py}, color, 1.5f);
                        prev = {px, py};
                        havePrev = ok;
                    }
                }
            } else if (e.is(kKindCamera)) color = IM_COL32(150, 220, 150, 240), glyph = "C";
            else if (e.is(kKindScatter)) color = IM_COL32(120, 200, 120, 200), glyph = "#";
            else if (e.is(kKindSprite)) color = IM_COL32(220, 160, 240, 220), glyph = "I";
            else if (e.is(kKindGroup)) {
                color = IM_COL32(170, 190, 255, 240), glyph = "G";
                Vec3 lo, hi;
                if (selected && boundsUnder(m_scene, e.id, lo, hi)) boxLines({}, lo, hi, selectedColor, 1.5f);
            }
            const f32 r = 9.0f;
            dl->AddCircleFilled({x, y}, r, IM_COL32(20, 20, 24, 200));
            dl->AddCircle({x, y}, r, selected ? selectedColor : color, 0, selected ? 2.5f : 1.5f);
            const ImVec2 size = ImGui::CalcTextSize(glyph);
            dl->AddText({x - size.x * 0.5f, y - size.y * 0.5f}, color, glyph);
            if (selected || ImGui::GetIO().KeyAlt) dl->AddText({x + r + 3.0f, y - size.y * 0.5f}, IM_COL32(230, 230, 230, 230), e.name.c_str());
            continue;
        }
        if (selected) {
            Vec3 lo, hi;
            if (entityBounds(e, lo, hi)) {
                if (e.is(kKindTerrain))
                    boxLines({w.position, {}, w.scale}, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, groundBrush ? IM_COL32(255, 200, 60, 60) : selectedColor,
                             groundBrush ? 1.0f : 1.5f);
                else boxLines(w, lo, hi, selectedColor, 1.5f);
            }
        }
    }
    // The object of the hierarchy row under the mouse
    if (const Entity* e = m_scene.find(m_rowHover); e && !isHidden(*e)) {
        const Transform w = worldTransform(m_scene, *e);
        Vec3 lo, hi;
        f32 x, y;
        if (entityBounds(*e, lo, hi)) {
            if (e->is(kKindTerrain)) boxLines({w.position, {}, w.scale}, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, kHoverColor, 2.5f);
            else boxLines(w, lo, hi, kHoverColor, 2.5f);
        }
        if (project(w.position, x, y)) dl->AddCircle({x, y}, 12.0f, kHoverColor, 0, 2.0f); // and where it is, for icons and large boxes
    }
    if (m_boxSelecting) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const ImVec2 lo(std::min(m_clickX, mouse.x), std::min(m_clickY, mouse.y)), hi(std::max(m_clickX, mouse.x), std::max(m_clickY, mouse.y));
        dl->AddRectFilled(lo, hi, IM_COL32(90, 150, 255, 40));
        dl->AddRect(lo, hi, IM_COL32(90, 150, 255, 200));
    }
    dl->PopClipRect();
}

void App::drawViewportMenu() {
    if (!ImGui::BeginPopup("##viewctx")) return;
    if (beginIconMenu(kIconAdd, tr("Add here"))) {
        drawAddMenu(&m_menuPoint);
        ImGui::EndMenu();
    }
    const bool any = m_selected != 0;
    ImGui::Separator();
    if (menuItem(kIconFrame, tr("Frame selection"), keysOf("Frame selection").c_str(), false, any)) frameSelected();
    if (menuItem(kIconCopy, tr("Copy"), keysOf("Copy").c_str(), false, any)) copySelected(false);
    if (menuItem(kIconPaste, tr("Paste here"))) paste(&m_menuPoint);
    if (menuItem(kIconCopy, tr("Duplicate"), keysOf("Duplicate").c_str(), false, any)) duplicateSelected();
    if (menuItem(kIconDelete, tr("Delete"), keysOf("Delete").c_str(), false, any)) deleteSelected();
    if (menuItem(kIconHide, tr("Hide"), keysOf("Hide").c_str(), false, any)) setHidden(m_selection, true);
    if (ImGui::MenuItem(tr("Drop to floor"), "End", false, any)) dropToFloor();
    ImGui::Separator();
    if (beginIconMenu(kIconView, tr("View Mode"))) {
        viewModeItems();
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem(tr("Grid"), "G", &m_showGrid)) savePrefs();
    if (ImGui::MenuItem(tr("Markers and areas"), nullptr, &m_showMarkers)) savePrefs();
    drawIconKindMenu();
    ImGui::EndPopup();
}

void App::drawEmptyView() {
    if (!m_scene.entities.empty() || m_shot || m_uiW < 240.0f || m_uiH < 160.0f) return;
    // A window without a background in the middle of the view, sized to the sentence and buttons, so the view still takes the
    // mouse around it (orbit, right-click menu, drops)
    const bool firstScreen = m_path.empty();
    const char* sentence = firstScreen ? tr("Open a scene to edit it, or add an object to start a new one.")
                                       : tr("This scene has no objects yet. Add one, or drag a model in from Assets.");
    ImGui::SetNextWindowPos({m_uiX + m_uiW * 0.5f, m_uiY + m_uiH * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::PushFont(nullptr, 18.0f);
    const f32 width = std::min(ImGui::CalcTextSize(sentence).x, ImGui::GetFontSize() * 24.0f);
    ImGui::PopFont();
    ImGui::SetNextWindowContentSize({width, 0.0f});
    // On the view mode pill's dark glass: a light sky behind white text is unreadable
    ImGui::PushStyleColor(ImGuiCol_WindowBg, glass());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {ImGui::GetFontSize() * 1.5f, ImGui::GetFontSize() * 1.25f});
    ImGui::Begin("##emptyView", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    mkkit::emptyState(sentence, [&] {
        if (firstScreen) {
            if (actionButton(kIconOpenFile, tr("Open Scene"), true)) openSceneDialog();
            ImGui::SameLine();
        }
        if (actionButton(kIconAdd, tr("Add object"), !firstScreen)) ImGui::OpenPopup("addView");
        if (ImGui::BeginPopup("addView")) {
            drawAddMenu();
            ImGui::EndPopup();
        }
        if (m_project.empty()) {
            ImGui::SameLine();
            if (actionButton(kIconOpenProject, tr("Open project"))) openProjectDialog();
        }
    });
    ImGui::End();
}

} // namespace mkrender::tool
