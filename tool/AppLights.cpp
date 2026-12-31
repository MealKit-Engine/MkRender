// MkRender window: the list of lights, spot light handles, the time of day.
#include "AppShared.h"
#include "Lights.h"

namespace mkrender::tool {

void App::addSpotLight(const Vec3* at) {
    Entity e = makeEntity(kKindPointLight, at);
    e.name = tr("Spot light");
    e.position.y += 3.0f;
    e.rotation = {0.70710677f, 0.0f, 0.0f, 0.70710677f}; // its +z, where the light goes, turned down
    e.setField("intensity", "20");
    e.setField("range", "8");
    e.setField("spotAngle", "35");
    e.setField("spotSoftness", "0.3");
    e.setField("castShadow", "true");
    addEntity(std::move(e));
    if (m_look.shadowLocalSlots == 0) say(trn("This project draws no lamp shadows: set shadowLocalSlots in its settings (mealkit.project)"));
}

void App::addAreaLight(const Vec3* at) {
    Entity e = makeEntity(kKindPointLight, at);
    e.name = tr("Area light");
    e.position.y += 3.0f;
    e.rotation = {0.70710677f, 0.0f, 0.0f, 0.70710677f}; // its +z, the side that shines, turned down
    e.setField("intensity", "8");
    e.setField("range", "8");
    e.setField("areaWidth", "2");
    e.setField("areaHeight", "1");
    addEntity(std::move(e));
}

// ---------------------------------------------------------------- The list

void App::drawLights() {
    bool* open = m_shell.dock.panel("Lights"); // nullptr: closed
    if (!open) return;
    // First run with a saved layout from before this window: a tab beside the inspector
    if (!ImGui::FindWindowSettingsByID(ImHashStr("###Lights")))
        if (const ImGuiWindow* inspector = ImGui::FindWindowByName("###Inspector"); inspector && inspector->DockId) ImGui::SetNextWindowDockID(inspector->DockId, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(panelTitle(kIconLight, "Lights").c_str(), open)) {
        if (actionButton(kIconAdd, tr("Point light"))) addEntity(kKindPointLight);
        ImGui::SameLine();
        if (actionButton(kIconAdd, tr("Spot light"))) addSpotLight();
        ImGui::SameLine();
        if (actionButton(kIconAdd, tr("Area light"))) addAreaLight();
        std::vector<u32> lights;
        u32 tiles = 0, shadows = 0;
        for (const Entity& e : m_scene.entities) {
            if (!e.is(kKindPointLight)) continue;
            lights.push_back(e.id);
            if (e.field("castShadow") == "true" && !isHidden(e)) ++shadows, tiles += isSpot(e) ? 1u : 6u;
        }
        ImGui::TextDisabled("%s", trf("%d light(s), %d with shadows", static_cast<int>(lights.size()), static_cast<int>(shadows)).c_str());
        if (tiles > m_look.shadowLocalSlots)
            ImGui::TextColored(mkkit::warning(), "%s",
                               trf("Their shadows need %d tiles, the project has %d (shadowLocalSlots): the nearest lights get them", static_cast<int>(tiles), static_cast<int>(m_look.shadowLocalSlots)).c_str());
        if (lights.size() > kMaxPointLights && m_look.forwardPlus == "Off") ImGui::TextColored(mkkit::warning(), "%s", trf("Only the first %d are drawn (forwardPlus is Off)", static_cast<int>(kMaxPointLights)).c_str());
        if (lights.empty()) mkkit::emptyState(tr("No lamps in this scene. The sun is in Environment."));
        const ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
        if (!lights.empty() && ImGui::BeginTable("lights", 11, flags)) {
            const f32 em = ImGui::GetFontSize();
            ImGui::TableSetupScrollFreeze(2, 1);
            ImGui::TableSetupColumn("##see", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, ImGui::GetFrameHeight());
            ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthFixed, em * 7.0f);
            ImGui::TableSetupColumn(tr("Color"), ImGuiTableColumnFlags_WidthFixed, em * 3.0f);
            ImGui::TableSetupColumn(tr("Intensity"), ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
            ImGui::TableSetupColumn(tr("Range"), ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
            ImGui::TableSetupColumn(tr("Cone"), ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
            ImGui::TableSetupColumn(tr("Softness"), ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
            ImGui::TableSetupColumn(tr("Width"), ImGuiTableColumnFlags_WidthFixed, em * 4.0f);
            ImGui::TableSetupColumn(tr("Height"), ImGuiTableColumnFlags_WidthFixed, em * 4.0f);
            ImGui::TableSetupColumn(tr("Shadow"), ImGuiTableColumnFlags_WidthFixed, em * 3.5f);
            ImGui::TableSetupColumn(tr("Cookie"), ImGuiTableColumnFlags_WidthFixed, em * 8.0f);
            ImGui::TableHeadersRow();
            for (const u32 id : lights) {
                Entity e = *m_scene.find(id); // the widgets edit this copy; update() turns what changed into edit ops
                const Entity base = e;
                const bool spot = isSpot(e), area = isAreaLight(e), hidden = m_hidden.count(id) != 0;
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(id));
                ImGui::TableNextColumn();
                if (iconButton(hidden ? kIconHide : kIconShow, hidden ? tr("Show") : tr("Hide"))) setHidden({id}, !hidden);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable(e.name.empty() ? "(unnamed)" : e.name.c_str(), isSelected(id), ImGuiSelectableFlags_AllowDoubleClick)) {
                    clickSelect(id, ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) frameSelected();
                }
                ImGui::TableNextColumn();
                u8 c[4] = {255, 214, 160, 255};
                parseColorText(e.field("color"), c);
                f32 rgb[3] = {static_cast<f32>(c[0]) / 255.0f, static_cast<f32>(c[1]) / 255.0f, static_cast<f32>(c[2]) / 255.0f};
                if (colorEdit("##color", rgb, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoInputs)) {
                    for (int i = 0; i < 3; ++i) c[i] = static_cast<u8>(std::lround(std::clamp(rgb[i], 0.0f, 1.0f) * 255.0f));
                    e.setField("color", colorText(c));
                }
                const auto number = [&](const char* key, f32 fallback, f32 speed, f32 low, f32 high, const char* format) {
                    ImGui::TableNextColumn();
                    f32 v = fallback;
                    parseFloat(e.field(key), v);
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat((std::string("##") + key).c_str(), &v, speed, low, high, format)) e.setField(key, floatText(std::round(v * 1000.0f) / 1000.0f));
                };
                number("intensity", 3.0f, 0.1f, 0.0f, 10000.0f, "%.1f");
                number("range", 6.0f, 0.1f, 0.0f, 1000.0f, "%.1f m");
                ImGui::BeginDisabled(area);
                number("spotAngle", 0.0f, 0.5f, 0.0f, 88.0f, spot ? "%.0f deg" : "-");
                ImGui::EndDisabled();
                if (!spot && !area) ImGui::SetItemTooltip("%s", tr("0: a point light. An angle makes it a spot light along its +z axis"));
                ImGui::BeginDisabled(!spot);
                number("spotSoftness", 0.3f, 0.01f, 0.0f, 1.0f, "%.2f");
                ImGui::EndDisabled();
                number("areaWidth", 0.0f, 0.05f, 0.0f, 100.0f, area ? "%.2f m" : "-");
                number("areaHeight", 0.0f, 0.05f, 0.0f, 100.0f, area ? "%.2f m" : "-");
                ImGui::TableNextColumn();
                bool shadow = e.field("castShadow") == "true";
                if (checkbox("##shadow", &shadow)) e.setField("castShadow", shadow ? "true" : "false");
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!spot);
                std::string cookie = e.field("cookie");
                if (picturePicker("##cookie", cookie)) e.setField("cookie", cookie);
                ImGui::EndDisabled();
                m_edit.update(base, e);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Spots in the view

void App::drawSpotCone(const Entity& e, unsigned color) {
    PointLight l;
    if (!lightOf(m_scene, e, l) || l.outerAngle <= 0.0f) return;
    const Quat turn = worldTransform(m_scene, e).rotation;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 far = std::cos(l.outerAngle) * l.range, r = std::sin(l.outerAngle) * l.range;
    f32 ox, oy;
    const bool origin = project(l.position, ox, oy);
    for (int ring = 0; ring < 2; ++ring) { // where the light ends, and inside it where its edge begins to fade
        const f32 inner = std::sin(l.innerAngle) * l.range, z = ring ? std::cos(l.innerAngle) * l.range : far, size = ring ? inner : r;
        const unsigned c = ring ? (color & 0x00FFFFFFu) | (90u << 24) : color;
        ImVec2 before{};
        bool had = false;
        for (int i = 0; i <= 48; ++i) {
            const f32 a = static_cast<f32>(i) / 48.0f * 2.0f * kPi;
            f32 x, y;
            const bool ok = project(l.position + rotate(turn, {std::cos(a) * size, std::sin(a) * size, z}), x, y);
            if (ok && had) dl->AddLine(before, {x, y}, c, 1.5f);
            if (ok && origin && !ring && i % 12 == 0 && i < 48) dl->AddLine({ox, oy}, {x, y}, c, 1.0f);
            before = {x, y};
            had = ok;
        }
    }
}

void App::drawAreaLight(const Entity& e, unsigned color) {
    PointLight l;
    if (!isAreaLight(e) || !lightOf(m_scene, e, l)) return;
    const Vec3 x = l.areaRight * (l.areaWidth * 0.5f), y = cross(l.direction, l.areaRight) * (l.areaHeight * 0.5f);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto line = [&](Vec3 a, Vec3 b) {
        ImVec2 p, q;
        if (project(a, p.x, p.y) && project(b, q.x, q.y)) dl->AddLine(p, q, color, 1.5f);
    };
    const Vec3 corner[4] = {l.position - x - y, l.position + x - y, l.position + x + y, l.position - x + y};
    for (int i = 0; i < 4; ++i) line(corner[i], corner[(i + 1) % 4]);
    line(l.position, l.position + l.direction * std::max(0.5f, std::min(l.areaWidth, l.areaHeight))); // the side that shines
}

// The dot on the cone's edge: dragging it opens and closes the cone
void App::drawSpotHandle() {
    const Entity* e = m_scene.find(m_selected);
    PointLight l;
    if (!e || !e->is(kKindPointLight) || m_uiW < 2.0f || isHidden(*e) || brushActive() || viewTool() != ViewTool::None || !lightOf(m_scene, *e, l) || l.outerAngle <= 0.0f) {
        m_spotDrag = false;
        return;
    }
    const Quat turn = worldTransform(m_scene, *e).rotation;
    // Of the cone's two planes the one seen more from the front
    const Vec3 view = normalize(l.position - cameraEye()), x = rotate(turn, {1, 0, 0}), y = rotate(turn, {0, 1, 0});
    const Vec3 side = std::fabs(dot(y, view)) > std::fabs(dot(x, view)) ? x : y;
    const Vec3 normal = std::fabs(dot(y, view)) > std::fabs(dot(x, view)) ? y : x;
    f32 hx, hy;
    if (!project(l.position + (l.direction * std::cos(l.outerAngle) + side * std::sin(l.outerAngle)) * l.range, hx, hy)) return;
    const ImGuiIO& io = ImGui::GetIO();
    const bool hot = m_spotDrag || (!io.WantCaptureMouse && !m_gizmoUsing && !m_handleUsing && std::hypot(io.MousePos.x - hx, io.MousePos.y - hy) < 8.0f);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCircleFilled({hx, hy}, hot ? 6.5f : 5.0f, hot ? IM_COL32(255, 200, 60, 255) : IM_COL32(120, 220, 255, 230));
    dl->AddCircle({hx, hy}, hot ? 6.5f : 5.0f, IM_COL32(20, 20, 24, 255), 0, 1.5f);
    if (!hot) return;
    m_handleUsing = true;
    dl->AddText({hx + 10.0f, hy - ImGui::GetTextLineHeight() * 0.5f}, IM_COL32(235, 235, 235, 240), trf("Cone %.0f deg", static_cast<double>(l.outerAngle / kDeg)).c_str());
    if (!m_spotDrag && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_spotDrag = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_spotDrag = false;
    if (!m_spotDrag) return;
    Vec3 eye, dir, at;
    mouseRay(io.MousePos.x, io.MousePos.y, eye, dir);
    if (!rayPlane(eye, dir, l.position, normal, at)) return;
    f32 angle = std::atan2(std::fabs(dot(at - l.position, side)), dot(at - l.position, l.direction)) / kDeg;
    if (io.KeyCtrl != m_alwaysSnap) angle = std::round(angle / 5.0f) * 5.0f;
    m_edit.setField(m_selected, "spotAngle", floatText(std::round(std::clamp(angle, 1.0f, 88.0f) * 10.0f) / 10.0f));
}

// ---------------------------------------------------------------- Time of day (part of Environment)

void App::drawTimeOfDay(Environment& env) {
    form::section(tr("Time of day"));
    bool changed = false;
    row(tr("Hour"));
    const int minutes = static_cast<int>(std::lround(m_dayHour * 60.0f)) % (24 * 60);
    char clock[16];
    std::snprintf(clock, sizeof(clock), "%02d:%02d", minutes / 60, minutes % 60);
    changed |= form::slider("##hour", &m_dayHour, 0.0f, 24.0f, clock);
    ImGui::SetItemTooltip("%s", tr("Sets the sun, sky, ground and fog colors below. The scene keeps those values, not the hour"));
    row(tr("Latitude"));
    changed |= form::slider("##latitude", &m_dayLatitude, -66.0f, 66.0f, tr("%.0f deg"));
    row(tr("North"));
    changed |= form::slider("##north", &m_dayNorth, -180.0f, 180.0f, tr("%.0f deg"));
    ImGui::SetItemTooltip("%s", tr("Which way north is, from the scene's +z towards +x"));
    row(tr("Colors too"));
    checkbox("##daycolors", &m_dayColors);
    ImGui::SetItemTooltip("%s", tr("Off: only the sun's direction changes"));
    if (changed) setTimeOfDay(env, m_dayHour, m_dayLatitude, m_dayNorth, m_dayColors);
}

} // namespace mkrender::tool
