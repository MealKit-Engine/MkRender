// MkRender window: pinned objects, side by side with the selected one, to compare and even out their properties.
#include "AppShared.h"

namespace mkrender::tool {
namespace {

constexpr size_t kMaxPinned = 4;

struct Property {
    std::string key, label;
    bool field = false; // one of the object's own fields
};

std::string valueOf(const Entity& e, const Property& p) {
    if (p.field) return e.field(p.key);
    if (p.key == "name") return e.name;
    if (p.key == "kind") return e.kind;
    if (p.key == "layer") return e.layer;
    if (p.key == "model") return e.model;
    if (p.key == "position") return floatsText(&e.position.x, 3);
    if (p.key == "scale") return floatsText(&e.scale.x, 3);
    if (p.key == "rotation") {
        Vec3 deg = toEuler(e.rotation);
        for (f32* v : {&deg.x, &deg.y, &deg.z}) *v = std::round(*v * 1000.0f) / 1000.0f + 0.0f;
        return floatsText(&deg.x, 3);
    }
    const u8 c[4] = {static_cast<u8>(e.color), static_cast<u8>(e.color >> 8), static_cast<u8>(e.color >> 16), static_cast<u8>(e.color >> 24)};
    return colorText(c);
}

// false: the text is not a value of this property
bool setValue(Entity& e, const Property& p, const std::string& text) {
    if (p.field) {
        e.setField(p.key, text);
        return true;
    }
    if (p.key == "name") e.name = text;
    else if (p.key == "layer") e.layer = text;
    else if (p.key == "model") e.model = text;
    else if (p.key == "color") {
        u8 c[4];
        if (!parseColorText(text, c)) return false;
        e.color = rgba(c[0], c[1], c[2], c[3]);
    } else {
        Vec3 v;
        if (std::sscanf(text.c_str(), "%f %f %f", &v.x, &v.y, &v.z) != 3 || !std::isfinite(v.x + v.y + v.z)) return false;
        if (p.key == "position") e.position = v;
        else if (p.key == "scale") e.scale = v;
        else e.rotation = fromEuler(v);
    }
    return true;
}

} // namespace

void App::pinObject(u32 id) {
    m_showCompare = true;
    if (std::find(m_pinned.begin(), m_pinned.end(), id) != m_pinned.end()) return;
    if (m_pinned.size() >= kMaxPinned) m_pinned.erase(m_pinned.begin());
    m_pinned.push_back(id);
}

void App::drawCompare() {
    if (!m_showCompare) return;
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 36.0f, ImGui::GetFontSize() * 24.0f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconPin, "Compare Objects").c_str(), &m_showCompare)) {
        std::erase_if(m_pinned, [&](u32 id) { return !m_scene.find(id); });
        std::vector<u32> shown = m_pinned;
        if (m_scene.find(m_selected) && std::find(shown.begin(), shown.end(), m_selected) == shown.end()) shown.push_back(m_selected);
        if (m_pinned.empty()) {
            mkkit::emptyState(tr("Pin an object in the Inspector to compare it with others."));
        } else {
            std::vector<Property> properties = {{"name", tr("Name")},         {"kind", tr("Kind")},         {"layer", tr("Layer")},
                                                {"position", tr("Position")}, {"rotation", tr("Rotation")}, {"scale", tr("Scale")},
                                                {"model", tr("Model")},       {"color", tr("Color")}};
            for (const u32 id : shown)
                for (const auto& [key, value] : m_scene.find(id)->fields)
                    if (std::none_of(properties.begin(), properties.end(), [&](const Property& p) { return p.field && p.key == key; }))
                        properties.push_back({key, key, true});
            const u32 unpinned = static_cast<u32>(shown.size() - m_pinned.size());
            u32 unpin = 0;
            if (ImGui::BeginTable("##compare", static_cast<int>(shown.size()) + 1,
                                  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableSetupScrollFreeze(1, 1);
                ImGui::TableSetupColumn("##property", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 8.0f);
                for (const u32 id : shown) ImGui::TableSetupColumn(std::to_string(id).c_str());
                ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
                for (size_t i = 0; i < shown.size(); ++i) {
                    ImGui::TableSetColumnIndex(static_cast<int>(i) + 1);
                    ImGui::PushID(static_cast<int>(shown[i]));
                    const bool selected = unpinned && i + 1 == shown.size();
                    if (!selected) {
                        if (iconButton(kIconRemove, tr("Unpin"))) unpin = shown[i];
                        ImGui::SameLine();
                    }
                    const std::string title = selected ? trf("Selected: %s", m_scene.find(shown[i])->name.c_str()) : m_scene.find(shown[i])->name;
                    ImGui::TextUnformatted(title.c_str());
                    ImGui::PopID();
                }
                for (const Property& p : properties) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(p.label.c_str());
                    const std::string first = valueOf(*m_scene.find(shown.front()), p);
                    for (size_t i = 0; i < shown.size(); ++i) {
                        ImGui::TableSetColumnIndex(static_cast<int>(i) + 1);
                        const Entity base = *m_scene.find(shown[i]);
                        const std::string value = valueOf(base, p), cell = p.key + (p.field ? "#f" : "#p") + std::to_string(base.id);
                        if (value != first) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.5f));
                        ImGui::PushID(cell.c_str());
                        std::string text = m_compareCell == cell ? m_compareText : value;
                        ImGui::SetNextItemWidth(-FLT_MIN);
                        ImGui::BeginDisabled(!p.field && p.key == "kind");
                        if (inputString("##v", text)) m_compareCell = cell, m_compareText = text;
                        ImGui::EndDisabled();
                        const bool typed = ImGui::IsItemDeactivatedAfterEdit() && m_compareCell == cell;
                        Entity changed = base;
                        bool apply = false;
                        if (typed) {
                            if (setValue(changed, p, m_compareText)) apply = true;
                            else say(trn("Not a value of this property: %s"), m_compareText.c_str());
                            m_compareCell.clear();
                        }
                        if (p.key != "kind" && ImGui::BeginPopupContextItem("##copy")) {
                            if (ImGui::MenuItem(tr("Copy to the selected object"), nullptr, false, m_scene.find(m_selected) && m_selected != base.id)) {
                                const Entity to = *m_scene.find(m_selected);
                                Entity copy = to;
                                if (setValue(copy, p, value)) m_edit.update(to, copy), endEditStep();
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopID();
                        if (apply) m_edit.update(base, changed), endEditStep();
                    }
                }
                ImGui::EndTable();
            }
            if (unpin) std::erase(m_pinned, unpin);
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
