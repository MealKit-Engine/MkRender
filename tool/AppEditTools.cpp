// MkRender window: gizmo, viewport input, sprites, tilemaps, field and path handles, badges.
#include "AppShared.h"

namespace mkrender::tool {
void App::drawGizmo() {
    m_gizmoUsing = false;
    Entity* e = m_scene.find(m_selected);
    if (!e || m_uiW < 2.0f || e->is(kKindScatter) || brushActive() || viewTool() != ViewTool::None) return;
    ImGuizmo::SetOrthographic(m_view2d);
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(m_uiX, m_uiY, m_uiW, m_uiH);
    ImGuizmo::SetGizmoSizeClipSpace(0.13f);
    f32 matrix[16];
    Transform before = worldTransform(m_scene, *e);
    if (!ImGuizmo::IsUsing()) m_dragPivot = gizmoPivot(); // a drag keeps the one it began with: the middle of a turning selection moves
    before.position = m_dragPivot;
    compose(before, matrix);
    ImGuizmo::OPERATION op = m_gizmo == Gizmo::Translate || m_movePivot ? ImGuizmo::TRANSLATE : m_gizmo == Gizmo::Rotate ? ImGuizmo::ROTATE : ImGuizmo::SCALE;
    if (isMarker(*e) && op == ImGuizmo::SCALE && m_selection.size() <= 1) op = ImGuizmo::TRANSLATE;
    if (m_view2d && op == ImGuizmo::ROTATE) op = ImGuizmo::ROTATE_Z; // 2D: turning on the plane only
    if (m_view2d && op == ImGuizmo::TRANSLATE) op = static_cast<ImGuizmo::OPERATION>(ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y);
    const ImGuizmo::MODE mode = (m_gizmoLocal || op == ImGuizmo::SCALE) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
    const f32 step = op == ImGuizmo::TRANSLATE ? m_snapMove : op == ImGuizmo::ROTATE ? m_snapRotate : m_snapScale;
    const f32 snap[3] = {step, step, step};
    const Mat4 view = viewMatrix(), proj = projMatrix();
    const bool snapping = ImGui::GetIO().KeyCtrl != m_alwaysSnap;
    if (ImGuizmo::Manipulate(&view.m[0][0], &proj.m[0][0], op, mode, matrix, nullptr, snapping ? snap : nullptr)) {
        Transform world;
        decompose(matrix, world);
        m_dragPivot = world.position;
        if (m_movePivot || m_pivotMode == PivotMode::Custom) m_pivotPoint = world.position;
        if (m_movePivot) {
            m_pivotMode = PivotMode::Custom;
        } else {
            m_eulerFor = 0;
            // Every selected object turns, scales and moves with the pivot
            const Quat dq = normalizeQuat(mul(world.rotation, conjugate(before.rotation)));
            const Vec3 ratio{world.scale.x / (before.scale.x != 0 ? before.scale.x : 1), world.scale.y / (before.scale.y != 0 ? before.scale.y : 1),
                             world.scale.z / (before.scale.z != 0 ? before.scale.z : 1)};
            for (u32 id : selectedRoots()) {
                const Entity* other = m_scene.find(id);
                if (!other || (id != m_selected && isLocked(*other))) continue;
                Transform w = worldTransform(m_scene, *other);
                if (id == m_selected && m_pivotMode == PivotMode::Object) {
                    w = world; // exactly what the gizmo shows
                } else if (op == ImGuizmo::SCALE) {
                    Vec3 local = rotate(conjugate(before.rotation), w.position - before.position);
                    local = {local.x * ratio.x, local.y * ratio.y, local.z * ratio.z};
                    w.position = world.position + rotate(before.rotation, local);
                    if (!isMarker(*other)) w.scale = {w.scale.x * ratio.x, w.scale.y * ratio.y, w.scale.z * ratio.z};
                } else if (op == ImGuizmo::TRANSLATE) {
                    w.position += world.position - before.position;
                } else {
                    w.position = world.position + rotate(dq, w.position - before.position);
                    w.rotation = normalizeQuat(mul(dq, w.rotation));
                }
                setWorld(id, w);
            }
        }
    }
    if (m_movePivot) { // told apart from moving the object
        f32 x, y;
        if (project(gizmoPivot(), x, y)) ImGui::GetBackgroundDrawList()->AddCircle({x, y}, 8.0f, IM_COL32(255, 200, 60, 255), 0, 2.0f);
    }
    m_gizmoUsing = ImGuizmo::IsUsing() || ImGuizmo::IsOver();
}

void App::viewportInput() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool inside = mouse.x >= m_uiX && mouse.y >= m_uiY && mouse.x < m_uiX + m_uiW && mouse.y < m_uiY + m_uiH;
    const bool free = inside && !io.WantCaptureMouse && !m_shot; // a regression shot keeps its camera whatever the mouse does
    if (m_pixelInspect && m_pixelAutoX >= 0 && !m_shot) { // --pixel
        const f32 scale = ImGui::GetIO().DisplayFramebufferScale.x;
        samplePixel(static_cast<f32>(m_pixelAutoX) / scale, static_cast<f32>(m_pixelAutoY) / scale, false);
    }
    const bool picking = m_pixelInspect && free; // the pixel inspector takes the left button: no selecting, brushes or tile paint
    if (picking && (ImGui::IsMouseDown(ImGuiMouseButton_Left)) && !m_gizmoUsing) samplePixel(mouse.x, mouse.y, false);
    const bool tool = viewToolInput(free && !m_pixelInspect);
    const bool brushing = tool || brushInput(free && !m_pixelInspect) || m_brushStroke || tilePaintInput(free && !m_pixelInspect) || m_tileStroke;
    // For the hierarchy's hover link: not while a button is down (orbit, box select, drags) or a tool has the mouse
    const bool hovering = free && !brushing && !m_pixelInspect && !m_gizmoUsing && !m_handleUsing && !ImGui::IsAnyMouseDown() && m_shell.dock.panel("Hierarchy");
    m_viewHover = hovering ? pick(mouse.x, mouse.y) : 0;
    if (free && !m_pixelInspect && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_gizmoUsing && !m_handleUsing && !brushing && !(io.KeyAlt && (brushActive() || tilePaintActive()))) {
        m_clickCandidate = true;
        m_clickX = mouse.x;
        m_clickY = mouse.y;
    }
    if (m_clickCandidate && !io.KeyAlt && ImGui::IsMouseDown(ImGuiMouseButton_Left) && std::hypot(mouse.x - m_clickX, mouse.y - m_clickY) >= 5.0f)
        m_boxSelecting = true;
    if (m_clickCandidate && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_clickCandidate = false;
        const bool toggle = io.KeyShift || io.KeyCtrl;
        if (m_boxSelecting) {
            m_boxSelecting = false;
            const f32 x0 = std::min(m_clickX, mouse.x), x1 = std::max(m_clickX, mouse.x), y0 = std::min(m_clickY, mouse.y), y1 = std::max(m_clickY, mouse.y);
            if (!toggle) clickSelect(0, false);
            for (const Entity& e : m_scene.entities) {
                if (isHidden(e) || isLocked(e)) continue;
                f32 x, y;
                if (project(worldTransform(m_scene, e).position, x, y) && x >= x0 && x <= x1 && y >= y0 && y <= y1 && !isSelected(e.id)) clickSelect(e.id, true);
            }
        } else if (std::hypot(mouse.x - m_clickX, mouse.y - m_clickY) < 5.0f && !io.KeyAlt) {
            clickSelect(pickWhole(pick(mouse.x, mouse.y)), toggle);
        }
    }
    // A right click without orbiting or flying opens the view's menu (drawViewportMenu)
    if (free && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !m_gizmoUsing && !m_handleUsing) {
        m_rightCandidate = true;
        m_rightX = mouse.x;
        m_rightY = mouse.y;
    }
    if (m_rightCandidate && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        const bool flying = !io.WantTextInput && (ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_A) || ImGui::IsKeyDown(ImGuiKey_S) ||
                                                  ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_E));
        if (flying || std::hypot(mouse.x - m_rightX, mouse.y - m_rightY) >= 5.0f) m_rightCandidate = false;
    }
    if (m_rightCandidate && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        m_rightCandidate = false;
        const u32 hit = pickWhole(pick(mouse.x, mouse.y));
        if (hit && !isSelected(hit)) clickSelect(hit, false);
        if (!groundPoint(mouse.x, mouse.y, m_menuPoint)) m_menuPoint = m_pivot;
        ImGui::OpenPopup("##viewctx");
    }
    // A material of the Material Library released on an object in the view
    if (const ImGuiPayload* payload = ImGui::GetDragDropPayload(); payload && payload->IsDataType(kDragMaterial) && inside &&
        !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const std::string material(static_cast<const char*>(payload->Data), static_cast<size_t>(payload->DataSize));
        if (const u32 hit = pick(mouse.x, mouse.y, nullptr, false)) dropMaterial(material, hit);
    }
    // Assets dragged from the Assets window and released over the view
    if (const ImGuiPayload* payload = ImGui::GetDragDropPayload(); payload && payload->IsDataType(kDragAsset) && inside &&
        !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow)) {
        Vec3 at;
        groundPoint(mouse.x, mouse.y, at);
        f32 x, y;
        if (project(at, x, y)) ImGui::GetForegroundDrawList()->AddCircle({x, y}, 8.0f, IM_COL32(90, 200, 255, 230), 0, 2.0f);
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
            placeAsset(std::string(static_cast<const char*>(payload->Data), static_cast<size_t>(payload->DataSize)), at);
    }
    const bool orbit = ImGui::IsMouseDown(ImGuiMouseButton_Right) || (io.KeyAlt && ImGui::IsMouseDown(ImGuiMouseButton_Left));
    const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    static bool dragging = false; // started inside the viewport
    if ((orbit || pan) && free && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                                   ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
        dragging = true;
    if (!orbit && !pan) dragging = false;
    if (dragging && orbit && m_view2d) { // 2D: no turning, a right drag pans
        const f32 k = orthoHalfHeight() * 2.0f / std::max(1.0f, m_uiH);
        m_pivot += Vec3{-io.MouseDelta.x * k, io.MouseDelta.y * k, 0.0f};
    } else if (dragging && orbit) {
        m_yaw += io.MouseDelta.x * 0.006f;
        m_pitch = std::clamp(m_pitch + io.MouseDelta.y * 0.006f, -1.55f, 1.55f);
    } else if (dragging && pan) {
        const Vec3 forward = cameraForward();
        const Vec3 right = normalize(cross({0, 1, 0}, forward));
        const Vec3 up = cross(forward, right);
        const f32 k = m_distance * std::tan(m_fov * kDeg * 0.5f) * 2.0f / std::max(1.0f, m_uiH);
        m_pivot += right * (-io.MouseDelta.x * k) + up * (io.MouseDelta.y * k);
    }
    if (free && io.MouseWheel != 0.0f) m_distance = std::clamp(m_distance * std::pow(0.87f, io.MouseWheel), 0.2f, 4000.0f);
    // Right drag + WASD/QE flies the pivot (big scenes)
    if (dragging && orbit && !io.WantTextInput) {
        const f32 speed = m_distance * 0.8f * io.DeltaTime * (io.KeyShift ? 3.0f : 1.0f);
        const Vec3 forward = m_view2d ? Vec3{0, 1, 0} : cameraForward(); // 2D: W/S move up and down on the plane
        const Vec3 right = m_view2d ? Vec3{1, 0, 0} : normalize(cross({0, 1, 0}, forward));
        if (ImGui::IsKeyDown(ImGuiKey_W)) m_pivot += forward * speed;
        if (ImGui::IsKeyDown(ImGuiKey_S)) m_pivot -= forward * speed;
        if (ImGui::IsKeyDown(ImGuiKey_D)) m_pivot += right * speed;
        if (ImGui::IsKeyDown(ImGuiKey_A)) m_pivot -= right * speed;
        if (ImGui::IsKeyDown(ImGuiKey_E)) m_pivot.y += speed;
        if (ImGui::IsKeyDown(ImGuiKey_Q)) m_pivot.y -= speed;
    }
}

// ---------------------------------------------------------------- Sprites

namespace {
int fieldInt(const Entity& e, const char* key, int fallback) {
    f32 v = static_cast<f32>(fallback);
    parseFloat(e.field(key), v);
    return static_cast<int>(v);
}
struct PivotPreset {
    const char* name;
    f32 x, y;
};
// 3 x 3 like the image: top row first (pivotY 1 = top, 0 = bottom: the quad's y runs from -pivotY to 1 - pivotY)
constexpr PivotPreset kPivots[9] = {{trn("Top left"), 0.0f, 1.0f},    {trn("Top"), 0.5f, 1.0f},    {trn("Top right"), 1.0f, 1.0f},
                                    {trn("Left"), 0.0f, 0.5f},        {trn("Center"), 0.5f, 0.5f}, {trn("Right"), 1.0f, 0.5f},
                                    {trn("Bottom left"), 0.0f, 0.0f}, {trn("Bottom"), 0.5f, 0.0f}, {trn("Bottom right"), 1.0f, 0.0f}};
} // namespace

bool App::picturePicker(const char* id, std::string& image) {
    bool changed = false;
    if (ImGui::BeginCombo(id, image.empty() ? tr("(none)") : image.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char search[64];
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
        const std::string s = lower(search);
        const f32 side = ImGui::GetTextLineHeight() * 1.6f;
        if (ImGui::Selectable(tr("(none)"), image.empty())) image.clear(), changed = true;
        for (const std::string& f : m_assets.files(".png")) {
            if (!s.empty() && lower(f).find(s) == std::string::npos) continue;
            ImGui::PushID(f.c_str());
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##pick", f == image, 0, {0.0f, side})) {
                image = f;
                changed = true;
            }
            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (const u64 picture = m_showThumbs ? thumbnail(f) : 0)
                draw->AddImage(ImTextureRef(static_cast<ImTextureID>(picture)), at, {at.x + side, at.y + side});
            draw->AddText({at.x + side + ImGui::GetStyle().ItemSpacing.x, at.y + (side - ImGui::GetTextLineHeight()) * 0.5f},
                          ImGui::GetColorU32(ImGuiCol_Text), f.c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return dropAsset(image, {".png"}) || changed;
}

bool App::dropAsset(std::string& asset, std::initializer_list<const char*> endings) {
    if (!ImGui::BeginDragDropTarget()) return false;
    bool dropped = false;
    // Only what fits lights up: another kind of asset shows no target
    if (const ImGuiPayload* drag = ImGui::GetDragDropPayload(); drag && drag->IsDataType(kDragAsset)) {
        const std::string file(static_cast<const char*>(drag->Data), static_cast<size_t>(drag->DataSize));
        const bool fits = std::any_of(endings.begin(), endings.end(), [&](const char* end) { return file.ends_with(end); });
        if (fits && ImGui::AcceptDragDropPayload(kDragAsset)) asset = file, dropped = true;
    }
    ImGui::EndDragDropTarget();
    return dropped;
}

bool App::imagePicker(Entity& e, const char* id) {
    std::string image = e.field("image");
    row(tr("Image"));
    if (!picturePicker(id, image)) return false;
    e.setField("image", image);
    return true;
}

void App::drawSpriteInspector(Entity& e) {
    if (!inspectorSection("sprite", tr("Sprite"))) return;
    const std::vector<SpriteClipRow>& clips = m_assets.spriteClips();
    const std::string clipName = e.field("clip");
    const SpriteClipRow* clip = m_assets.spriteClip(clipName);
    if (!clips.empty() || !clipName.empty()) {
        row(tr("Flipbook clip"));
        if (ImGui::BeginCombo("##clip", clipName.empty() ? tr("(none)") : clipName.c_str())) {
            if (ImGui::Selectable(tr("(none)"), clipName.empty())) e.setField("clip", "");
            for (const SpriteClipRow& c : clips)
                if (ImGui::Selectable(c.name.c_str(), c.name == clipName)) e.setField("clip", c.name);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip(tr("A row of tables/sprite_clips.table: it replaces the image, grid and cell below"));
    }
    if (!clipName.empty() && !clip) ImGui::TextColored(mkkit::danger(), "%s", trf("No clip named %s in sprite_clips.table: the sprite's own image is drawn", clipName.c_str()).c_str());
    if (clip) {
        ImGui::TextDisabled("%s", trf("%s, %d frames at %g fps, %s", clip->image.c_str(), clip->frames, static_cast<double>(clip->fps), clip->loop ? tr("looping") : tr("once")).c_str());
        if (!m_playAnims) ImGui::TextDisabled("%s", tr("Animation is paused: the first frame is shown"));
        drawSpritePivot(e);
        return;
    }
    const std::string image = e.field("image");
    imagePicker(e, "##image");
    if (image.empty()) {
        ImGui::TextDisabled(tr("Pick a PNG here, or drag one from Assets into the view."));
        return;
    }
    const SpriteEntry& whole = m_assets.sprite(image, 1, 1, 0, 0.5f, 0.5f, false, false);
    if (!whole.error.empty()) {
        ImGui::TextColored(mkkit::danger(), "%s", whole.error.c_str());
        return;
    }
    int columns = std::max(1, fieldInt(e, "columns", 1)), rows = std::max(1, fieldInt(e, "rows", 1));
    int cell = std::clamp(fieldInt(e, "cell", 0), 0, columns * rows - 1);
    row(tr("Columns, rows"));
    int grid[2] = {columns, rows};
    if (ImGui::DragInt2("##grid", grid, 0.05f, 1, 256)) {
        columns = std::max(1, grid[0]);
        rows = std::max(1, grid[1]);
        e.setField("columns", std::to_string(columns));
        e.setField("rows", std::to_string(rows));
        cell = std::min(cell, columns * rows - 1);
        e.setField("cell", std::to_string(cell));
    }
    ImGui::TextDisabled(tr("%u x %u pixels, one cell %u x %u"), whole.cellWidth, whole.cellHeight, whole.cellWidth / columns, whole.cellHeight / rows);

    // Slicer: the whole image with the cell grid; click a cell to show it
    m_sheetWanted = image;
    const f32 side = std::min(ImGui::GetContentRegionAvail().x, static_cast<f32>(kSheetSize) * 1.5f);
    const f32 aspect = whole.cellHeight ? static_cast<f32>(whole.cellWidth) / static_cast<f32>(whole.cellHeight) : 1.0f;
    const f32 w = aspect >= 1.0f ? side : side * aspect, h = aspect >= 1.0f ? side / aspect : side;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##sheet", {std::max(side, 1.0f), std::max(h, 1.0f)});
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 lo{at.x + (side - w) * 0.5f, at.y}, hi{lo.x + w, lo.y + h};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBg));
    if (m_sheetTarget && m_sheetDrawn == image) {
        // The picture fits the image into a square (prepareSheet): the image part of it
        const f32 du = aspect >= 1.0f ? 0.0f : (1.0f - aspect) * 0.5f, dv = aspect >= 1.0f ? (1.0f - 1.0f / aspect) * 0.5f : 0.0f;
        if (const mkrhi::Texture texture = m_renderer->renderTargetTexture(m_sheetTarget))
            dl->AddImage(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), texture))), lo, hi, {du, dv}, {1.0f - du, 1.0f - dv});
    }
    const f32 cw = w / static_cast<f32>(columns), ch = h / static_cast<f32>(rows);
    const ImU32 lineColor = IM_COL32(255, 255, 255, 70);
    if (cw >= 3.0f)
        for (int c = 1; c < columns; ++c) dl->AddLine({lo.x + cw * c, lo.y}, {lo.x + cw * c, hi.y}, lineColor);
    if (ch >= 3.0f)
        for (int r = 1; r < rows; ++r) dl->AddLine({lo.x, lo.y + ch * r}, {hi.x, lo.y + ch * r}, lineColor);
    const auto cellRect = [&](int index, ImVec2& a, ImVec2& b) {
        a = {lo.x + cw * static_cast<f32>(index % columns), lo.y + ch * static_cast<f32>(index / columns)};
        b = {a.x + cw, a.y + ch};
    };
    ImVec2 a, b;
    cellRect(cell, a, b);
    dl->AddRect(a, b, IM_COL32(255, 200, 60, 255), 0.0f, 0, 2.0f);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (hovered && mouse.x >= lo.x && mouse.x < hi.x && mouse.y >= lo.y && mouse.y < hi.y) {
        const int c = std::clamp(static_cast<int>((mouse.x - lo.x) / cw), 0, columns - 1), r = std::clamp(static_cast<int>((mouse.y - lo.y) / ch), 0, rows - 1);
        const int index = r * columns + c;
        cellRect(index, a, b);
        dl->AddRect(a, b, IM_COL32(90, 200, 255, 230), 0.0f, 0, 1.5f);
        ImGui::SetTooltip(tr("Cell %d (column %d, row %d)"), index, c + 1, r + 1);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) e.setField("cell", std::to_string(index));
    }

    drawSpritePivot(e);
}

void App::drawSpritePivot(Entity& e) {
    // Pivot: 3 x 3 buttons placed like the point they set on the image
    f32 px = 0.5f, py = 0.5f;
    parseFloat(e.field("pivotX"), px);
    parseFloat(e.field("pivotY"), py);
    row(tr("Pivot"));
    const f32 button = ImGui::GetFrameHeight() * 0.8f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 9; ++i) {
        const PivotPreset& p = kPivots[i];
        ImGui::SetCursorScreenPos({start.x + (button + 2.0f) * static_cast<f32>(i % 3), start.y + (button + 2.0f) * static_cast<f32>(i / 3)});
        ImGui::PushID(i);
        const bool active = std::fabs(px - p.x) < 1e-3f && std::fabs(py - p.y) < 1e-3f;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, mkkit::accent());
        if (ImGui::Button("##pivot", {button, button})) {
            e.setField("pivotX", floatText(p.x));
            e.setField("pivotY", floatText(p.y));
        }
        if (active) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", tr(p.name));
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos({start.x, start.y + (button + 2.0f) * 3.0f});
    ImGui::Dummy({0.0f, 0.0f});
}

// ---------------------------------------------------------------- Tilemaps

bool App::tilePaintActive() const {
    const Entity* e = m_scene.find(m_selected);
    return m_tileOn && e && m_selection.size() <= 1 && e->is(kKindTilemap) && !e->field("image").empty();
}

// Left button paints the picked tile, shift or the right button erases, alt belongs to the camera. One stroke = one undo step (snapshot
// runs when no button is down). Cells are written back as the object's `cells` text, so nothing else is needed to save
bool App::tilePaintInput(bool free) {
    m_tileHit = false;
    if (!tilePaintActive()) {
        m_tileStroke = false;
        return false;
    }
    Entity& e = *m_scene.find(m_selected);
    ImGuiIO& io = ImGui::GetIO();
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right);
    if (m_tileStroke && !down) m_tileStroke = false;
    if (!free && !m_tileStroke) return false;
    Vec3 eye, dir;
    mouseRay(io.MousePos.x, io.MousePos.y, eye, dir);
    const Transform w = worldTransform(m_scene, e);
    if (std::fabs(dir.z) < 1e-5f) return false;
    const f32 t = (w.position.z - eye.z) / dir.z; // the grid's plane
    if (t < 0.0f) return false;
    const Vec3 p = eye + dir * t;
    const TileGrid g = tileGrid(e);
    const int column = static_cast<int>(std::floor((p.x - w.position.x) / g.cellSize));
    const int fromBottom = static_cast<int>(std::floor((p.y - w.position.y) / g.cellSize));
    const int row = g.height - 1 - fromBottom;
    if (column < 0 || column >= g.width || row < 0 || row >= g.height) return m_tileStroke;
    m_tileHit = true;
    m_tileCellX = column;
    m_tileCellY = row;
    const bool erase = io.KeyShift || ImGui::IsMouseDown(ImGuiMouseButton_Right);
    if (!io.KeyAlt && (m_tileStroke || ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        m_tileStroke = true;
        std::vector<int> tiles = parseTileCells(e.field("cells"), g.width, g.height);
        int& cell = tiles[static_cast<size_t>(row) * static_cast<size_t>(g.width) + static_cast<size_t>(column)];
        const int wanted = erase ? -1 : std::clamp(m_tile, 0, g.columns * g.rows - 1);
        if (cell != wanted) {
            cell = wanted;
            m_edit.setList(e.id, "cells", ' ', formatTileCells(tiles, g.width, g.height));
        }
    }
    // Outline of the hovered cell
    f32 xs[4], ys[4];
    const Vec3 corner[4] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    int count = 0;
    for (const Vec3& c : corner) {
        const Vec3 at{w.position.x + (static_cast<f32>(column) + c.x) * g.cellSize, w.position.y + (static_cast<f32>(fromBottom) + c.y) * g.cellSize, w.position.z};
        if (project(at, xs[count], ys[count])) ++count;
    }
    if (count == 4) {
        ImVec2 points[4];
        for (int i = 0; i < 4; ++i) points[i] = {xs[i], ys[i]};
        ImGui::GetForegroundDrawList()->AddPolyline(points, 4, erase ? IM_COL32(255, 110, 90, 230) : IM_COL32(255, 220, 90, 230), ImDrawFlags_Closed, 2.0f);
    }
    return true;
}

void App::drawTilemapInspector(Entity& e) {
    if (!inspectorSection("tilemap", tr("Tilemap"))) return;
    imagePicker(e, "##image");
    const std::string image = e.field("image");
    TileGrid g = tileGrid(e);
    row(tr("Grid size (cells)"));
    int size[2] = {g.width, g.height};
    if (ImGui::DragInt2("##size", size, 0.1f, 1, 1024)) { // resize keeps the painted cells (rows from the top, columns from the left)
        const std::vector<int> before = parseTileCells(e.field("cells"), g.width, g.height);
        std::vector<int> after(static_cast<size_t>(size[0]) * static_cast<size_t>(size[1]), -1);
        for (int r = 0; r < std::min(g.height, size[1]); ++r)
            for (int c = 0; c < std::min(g.width, size[0]); ++c)
                after[static_cast<size_t>(r) * static_cast<size_t>(size[0]) + static_cast<size_t>(c)] = before[static_cast<size_t>(r) * static_cast<size_t>(g.width) + static_cast<size_t>(c)];
        e.setField("width", std::to_string(size[0]));
        e.setField("height", std::to_string(size[1]));
        e.setField("cells", formatTileCells(after, size[0], size[1]));
        g = tileGrid(e);
    }
    row(tr("Cell size (m)"));
    f32 cell = g.cellSize;
    if (ImGui::DragFloat("##cellsize", &cell, 0.01f, 0.01f, 1000.0f, "%.3g")) e.setField("cellSize", floatText(std::max(cell, 0.01f)));
    row(tr("Layer"));
    int layer = fieldInt(e, "layer", 0);
    if (ImGui::DragInt("##layer", &layer, 0.1f)) e.setField("layer", std::to_string(layer));
    bool pixel = e.field("pixelArt") != "false";
    row(tr("Pixel art"));
    if (checkbox("##pixelart", &pixel)) e.setField("pixelArt", pixel ? "true" : "false");
    if (image.empty()) {
        ImGui::TextDisabled(tr("Pick a PNG here, or drag one from Assets into the view."));
        return;
    }
    const SpriteEntry& whole = m_assets.sprite(image, 1, 1, 0, 0.5f, 0.5f, false, false);
    if (!whole.error.empty()) {
        ImGui::TextColored(mkkit::danger(), "%s", whole.error.c_str());
        return;
    }
    row(tr("Sheet columns, rows"));
    int grid[2] = {g.columns, g.rows};
    if (ImGui::DragInt2("##grid", grid, 0.05f, 1, 256)) {
        e.setField("columns", std::to_string(std::max(1, grid[0])));
        e.setField("rows", std::to_string(std::max(1, grid[1])));
        g = tileGrid(e);
    }
    ImGui::TextDisabled(tr("%u x %u pixels, one tile %u x %u"), whole.cellWidth, whole.cellHeight, whole.cellWidth / g.columns, whole.cellHeight / g.rows);
    checkbox(tr("Paint (B)"), &m_tileOn);
    ImGui::SetItemTooltip(tr("Left button paints the picked tile, shift or the right button erases, alt moves the camera"));
    ImGui::SameLine();
    if (iconButton(kIconClear, tr("Erase all cells"))) {
        e.setField("cells", formatTileCells(std::vector<int>(static_cast<size_t>(g.width) * static_cast<size_t>(g.height), -1), g.width, g.height));
    }

    // Palette: the sheet with its tile grid; click picks the tile to paint, right click marks it solid (red) or not
    m_sheetWanted = image;
    m_tile = std::clamp(m_tile, 0, g.columns * g.rows - 1);
    std::set<int> solid = parseSolidTiles(e.field("solid"));
    const f32 side = std::min(ImGui::GetContentRegionAvail().x, static_cast<f32>(kSheetSize) * 1.5f);
    const f32 aspect = whole.cellHeight ? static_cast<f32>(whole.cellWidth) / static_cast<f32>(whole.cellHeight) : 1.0f;
    const f32 w = aspect >= 1.0f ? side : side * aspect, h = aspect >= 1.0f ? side / aspect : side;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##palette", {std::max(side, 1.0f), std::max(h, 1.0f)});
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 lo{at.x + (side - w) * 0.5f, at.y}, hi{lo.x + w, lo.y + h};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBg));
    if (m_sheetTarget && m_sheetDrawn == image) {
        const f32 du = aspect >= 1.0f ? 0.0f : (1.0f - aspect) * 0.5f, dv = aspect >= 1.0f ? (1.0f - 1.0f / aspect) * 0.5f : 0.0f;
        if (const mkrhi::Texture texture = m_renderer->renderTargetTexture(m_sheetTarget))
            dl->AddImage(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), texture))), lo, hi, {du, dv}, {1.0f - du, 1.0f - dv});
    }
    const f32 cw = w / static_cast<f32>(g.columns), ch = h / static_cast<f32>(g.rows);
    const auto tileRect = [&](int index, ImVec2& a, ImVec2& b) {
        a = {lo.x + cw * static_cast<f32>(index % g.columns), lo.y + ch * static_cast<f32>(index / g.columns)};
        b = {a.x + cw, a.y + ch};
    };
    const ImU32 lineColor = IM_COL32(255, 255, 255, 70);
    if (cw >= 3.0f)
        for (int c = 1; c < g.columns; ++c) dl->AddLine({lo.x + cw * c, lo.y}, {lo.x + cw * c, hi.y}, lineColor);
    if (ch >= 3.0f)
        for (int r = 1; r < g.rows; ++r) dl->AddLine({lo.x, lo.y + ch * r}, {hi.x, lo.y + ch * r}, lineColor);
    ImVec2 a, b;
    for (const int index : solid) {
        if (index >= g.columns * g.rows) break;
        tileRect(index, a, b);
        dl->AddRectFilled(a, b, IM_COL32(255, 70, 60, 70));
        dl->AddRect(a, b, IM_COL32(255, 90, 70, 200));
    }
    tileRect(m_tile, a, b);
    dl->AddRect(a, b, IM_COL32(255, 200, 60, 255), 0.0f, 0, 2.0f);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (hovered && mouse.x >= lo.x && mouse.x < hi.x && mouse.y >= lo.y && mouse.y < hi.y) {
        const int c = std::clamp(static_cast<int>((mouse.x - lo.x) / cw), 0, g.columns - 1), r = std::clamp(static_cast<int>((mouse.y - lo.y) / ch), 0, g.rows - 1);
        const int index = r * g.columns + c;
        tileRect(index, a, b);
        dl->AddRect(a, b, IM_COL32(90, 200, 255, 230), 0.0f, 0, 1.5f);
        ImGui::SetTooltip("%s\n%s", trf("Tile %d (column %d, row %d), %s", index, c + 1, r + 1, solid.count(index) ? tr("solid") : tr("not solid")).c_str(),
                          tr("Click a tile to paint with it. Right click marks it solid (red): solid tiles collide in the game."));
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_tile = index;
            m_tileOn = true;
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (!solid.erase(index)) solid.insert(index);
            e.setField("solid", formatSolidTiles(solid));
        }
    }
}

void App::prepareSheet() {
    m_sheetPending = false;
    const std::string wanted = std::move(m_sheetWanted);
    m_sheetWanted.clear();
    if (wanted.empty() || wanted == m_sheetDrawn) return;
    const SpriteEntry& s = m_assets.sprite(wanted, 1, 1, 0, 0.5f, 0.5f, false, false);
    m_sheetList.clear();
    if (s.mesh != kNoMesh) { // the 1 m quad scaled to the image's shape, fitted into the square
        const f32 aspect = s.cellHeight ? static_cast<f32>(s.cellWidth) / static_cast<f32>(s.cellHeight) : 1.0f;
        InstanceData inst;
        inst.scale = aspect >= 1.0f ? Vec3{1.0f, 1.0f / aspect, 1.0f} : Vec3{aspect, 1.0f, 1.0f};
        m_sheetList.add(s.mesh, inst);
    }
    FrameParams& frame = m_sheetFrame;
    frame = FrameParams{};
    frame.viewport = {0.0f, 0.0f, static_cast<f32>(kSheetSize), static_cast<f32>(kSheetSize)};
    const Vec3 eye{0.0f, 0.0f, -2.0f};
    frame.viewProj = lookAtLH(eye, {0, 0, 0}, {0, 1, 0}) * orthographicReversedZ(0.5f, 1.0f, 0.01f, 10.0f);
    frame.cameraPos = eye;
    frame.cameraForward = {0, 0, 1};
    frame.skyColor = frame.groundColor = frame.fogColor = {0.12f, 0.12f, 0.13f};
    frame.fogDensity = 0.0f;
    frame.post.toneMapping = false; // the image's own colors
    frame.post.bloomIntensity = 0.0f;
    m_sheetDrawn = wanted;
    m_sheetPending = true;
}

// ---------------------------------------------------------------- Field handles

void App::drawFieldHandles() {
    m_handleUsing = false;
    Entity* e = m_scene.find(m_selected);
    const KindInfo* kind = e ? findKind(e->kind) : nullptr;
    if (!e || !kind || m_uiW < 2.0f || isHidden(*e) || brushActive() || viewTool() != ViewTool::None) {
        m_radiusDrag.clear();
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect({m_uiX, m_uiY}, {m_uiX + m_uiW, m_uiY + m_uiH}, true);
    const Vec3 c = worldTransform(m_scene, *e).position;
    const ImVec2 mouse = io.MousePos;
    const bool inside = mouse.x >= m_uiX && mouse.y >= m_uiY && mouse.x < m_uiX + m_uiW && mouse.y < m_uiY + m_uiH;
    for (const KindField& f : kind->fields) {
        if (f.hint.find("gizmo=radius") == std::string::npos) continue;
        f32 r = 0.0f;
        if (!parseFloat(e->field(f.path), r)) parseFloat(f.value, r);
        r = std::max(r, 0.0f);
        const bool dragging = m_radiusDrag == f.path && m_radiusDragId == e->id;
        const auto ring = [&](bool upright, ImU32 color) { // upright: the x/y plane, else the ground plane
            ImVec2 prev{};
            bool havePrev = false;
            for (int i = 0; i <= 64; ++i) {
                const f32 t = static_cast<f32>(i) / 64.0f * 2.0f * kPi;
                const Vec3 p = upright ? c + Vec3{std::cos(t) * r, std::sin(t) * r, 0.0f} : c + Vec3{std::cos(t) * r, 0.0f, std::sin(t) * r};
                f32 x, y;
                const bool ok = project(p, x, y);
                if (ok && havePrev) dl->AddLine(prev, {x, y}, color, dragging ? 2.0f : 1.5f);
                prev = {x, y};
                havePrev = ok;
            }
        };
        f32 hx, hy;
        if (!project(c + Vec3{r, 0.0f, 0.0f}, hx, hy)) continue;
        const bool hot = dragging || (inside && !io.WantCaptureMouse && !m_gizmoUsing && m_radiusDrag.empty() && std::hypot(mouse.x - hx, mouse.y - hy) < 8.0f);
        const ImU32 color = dragging || hot ? IM_COL32(255, 200, 60, 255) : IM_COL32(120, 220, 255, 210);
        if (!m_view2d) ring(false, color);
        ring(true, m_view2d ? color : (color & 0x00FFFFFFu) | (90u << 24));
        const f32 size = hot ? 6.5f : 5.0f;
        dl->AddCircleFilled({hx, hy}, size, color);
        dl->AddCircle({hx, hy}, size, IM_COL32(20, 20, 24, 255), 0, 1.5f);
        if (hot) {
            m_handleUsing = true;
            const std::string label = (f.label.empty() ? f.path : f.label) + "  " + floatText(std::round(r * 100.0f) / 100.0f);
            dl->AddText({hx + 10.0f, hy - ImGui::GetTextLineHeight() * 0.5f}, IM_COL32(235, 235, 235, 240), label.c_str());
        }
        if (hot && !dragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_radiusDrag = f.path;
            m_radiusDragId = e->id;
        }
        if (!dragging) continue;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_radiusDrag.clear();
            continue;
        }
        // The distance from the center on the plane the ring lies on (2D: the x/y plane, 3D: the ground plane through the object)
        Vec3 eye, dir;
        mouseRay(mouse.x, mouse.y, eye, dir);
        f32 next = r;
        if (m_view2d && std::fabs(dir.z) > 1e-4f) {
            const Vec3 p = eye + dir * ((c.z - eye.z) / dir.z);
            next = std::hypot(p.x - c.x, p.y - c.y);
        } else if (!m_view2d && std::fabs(dir.y) > 1e-3f && (c.y - eye.y) / dir.y > 0.0f) {
            const Vec3 p = eye + dir * ((c.y - eye.y) / dir.y);
            next = std::hypot(p.x - c.x, p.z - c.z);
        }
        if (io.KeyCtrl != m_alwaysSnap && m_snapMove > 0.0f) next = std::round(next / m_snapMove) * m_snapMove;
        m_edit.setField(e->id, f.path, floatText(std::round(std::max(next, 0.0f) * 1000.0f) / 1000.0f));
    }
    dl->PopClipRect();
}

// ---------------------------------------------------------------- Paths (kind "path": points in the object's own space)

namespace {

Vec3 pathToWorld(const Transform& w, Vec3 p) { return w.position + rotate(w.rotation, {p.x * w.scale.x, p.y * w.scale.y, p.z * w.scale.z}); }

Vec3 pathToLocal(const Transform& w, Vec3 p) {
    const Vec3 d = rotate(Quat{-w.rotation.x, -w.rotation.y, -w.rotation.z, w.rotation.w}, p - w.position);
    const auto safe = [](f32 s) { return std::fabs(s) > 1e-4f ? s : 1.0f; };
    return {d.x / safe(w.scale.x), d.y / safe(w.scale.y), d.z / safe(w.scale.z)};
}

} // namespace

void App::drawPathHandles() {
    const bool remove = m_pathDelete; // the "Delete path point" command, on the point that was under the cursor
    m_pathDelete = false;
    m_pathHot = -1;
    Entity* e = m_scene.find(m_selected);
    if (!e || !e->is(kKindPath) || m_uiW < 2.0f || isHidden(*e) || brushActive() || viewTool() != ViewTool::None || m_selection.size() > 1) {
        m_pathDrag = -1;
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect({m_uiX, m_uiY}, {m_uiX + m_uiW, m_uiY + m_uiH}, true);
    const Transform w = worldTransform(m_scene, *e);
    std::vector<Vec3> points = parsePathPoints(e->field("points"));
    const ImVec2 mouse = io.MousePos;
    const bool inside = mouse.x >= m_uiX && mouse.y >= m_uiY && mouse.x < m_uiX + m_uiW && mouse.y < m_uiY + m_uiH && !io.WantCaptureMouse;
    int hot = -1;
    for (size_t i = 0; i < points.size(); ++i) {
        f32 x, y;
        if (!project(pathToWorld(w, points[i]), x, y)) continue;
        const bool dragging = m_pathDrag == static_cast<int>(i) && m_pathDragId == e->id;
        const bool over = dragging || (inside && m_pathDrag < 0 && !m_gizmoUsing && std::hypot(mouse.x - x, mouse.y - y) < 9.0f);
        if (over) hot = static_cast<int>(i);
        const ImU32 color = over ? IM_COL32(255, 200, 60, 255) : IM_COL32(120, 230, 160, 230);
        dl->AddCircleFilled({x, y}, over ? 7.0f : 5.5f, color);
        dl->AddCircle({x, y}, over ? 7.0f : 5.5f, IM_COL32(20, 20, 24, 255), 0, 1.5f);
    }
    if (hot >= 0) m_handleUsing = true;
    m_pathHot = m_pathDrag < 0 && points.size() > 2 ? hot : -1;
    // The plane a point moves on: the ground plane through the point (2D view: the x/y plane through it)
    const auto onPlane = [&](Vec3 through, Vec3& out) {
        Vec3 eye, dir;
        mouseRay(mouse.x, mouse.y, eye, dir);
        if (m_view2d) {
            if (std::fabs(dir.z) <= 1e-4f) return false;
            out = eye + dir * ((through.z - eye.z) / dir.z);
            return true;
        }
        if (std::fabs(dir.y) <= 1e-3f || (through.y - eye.y) / dir.y <= 0.0f) return false;
        out = eye + dir * ((through.y - eye.y) / dir.y);
        return true;
    };
    const auto snap = [&](f32 v) { return io.KeyCtrl != m_alwaysSnap && m_snapMove > 0.0f ? std::round(v / m_snapMove) * m_snapMove : v; };
    bool changed = false;
    if (m_pathDrag < 0 && hot >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyShift) {
        m_pathDrag = hot;
        m_pathDragId = e->id;
    } else if (m_pathDrag < 0 && hot >= 0 && remove && points.size() > 2) {
        points.erase(points.begin() + hot);
        changed = true;
    } else if (m_pathDrag < 0 && hot < 0 && inside && io.KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { // append at the ground under the cursor
        const Vec3 through = points.empty() ? w.position : pathToWorld(w, points.back());
        Vec3 hit;
        if (onPlane(through, hit)) {
            hit = {snap(hit.x), m_view2d ? hit.y : through.y, m_view2d ? hit.z : snap(hit.z)};
            if (m_view2d) hit.y = snap(hit.y);
            points.push_back(pathToLocal(w, hit));
            changed = true;
        }
    }
    if (m_pathDrag >= 0 && m_pathDragId == e->id) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || m_pathDrag >= static_cast<int>(points.size())) {
            m_pathDrag = -1;
        } else {
            const Vec3 through = pathToWorld(w, points[static_cast<size_t>(m_pathDrag)]);
            Vec3 hit;
            if (onPlane(through, hit)) {
                Vec3 next = m_view2d ? Vec3{snap(hit.x), snap(hit.y), through.z} : Vec3{snap(hit.x), through.y, snap(hit.z)};
                points[static_cast<size_t>(m_pathDrag)] = pathToLocal(w, next);
                changed = true;
            }
            m_handleUsing = true;
        }
    }
    if (changed) {
        std::vector<Vec3> rounded = points;
        for (Vec3& p : rounded) p = {std::round(p.x * 1000.0f) / 1000.0f, std::round(p.y * 1000.0f) / 1000.0f, std::round(p.z * 1000.0f) / 1000.0f};
        m_edit.setList(e->id, "points", ';', formatPathPoints(rounded));
    }
    dl->PopClipRect();
}

void App::drawPathInspector(Entity& e) {
    if (!inspectorSection("path", tr("Path"))) return;
    bool closed = e.field("closed") == "true";
    row(tr("Closed loop"));
    if (checkbox("##closed", &closed)) e.setField("closed", closed ? "true" : "false");
    bool smooth = e.field("smooth") == "true";
    row(tr("Smooth curve"));
    if (checkbox("##smooth", &smooth)) e.setField("smooth", smooth ? "true" : "false");
    if (smooth) {
        int steps = e.field("smoothSteps").empty() ? 8 : std::atoi(e.field("smoothSteps").c_str());
        row(tr("Smooth steps"));
        if (ImGui::DragInt("##smoothSteps", &steps, 0.1f, 2, 32)) e.setField("smoothSteps", std::to_string(std::clamp(steps, 2, 32)));
    }
    std::vector<Vec3> points = parsePathPoints(e.field("points"));
    bool changed = false;
    f32 length = 0.0f; // in the object's own scale, like the engine's table (whole millimeters, rounded per segment)
    for (size_t i = 0; i + 1 < points.size() + ((closed && points.size() >= 3) ? 1u : 0u); ++i) {
        const Vec3 a = points[i], b = points[(i + 1) % points.size()];
        const Vec3 d{(b.x - a.x) * e.scale.x, (b.y - a.y) * e.scale.y, (b.z - a.z) * e.scale.z};
        length += std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }
    row(tr("Points"));
    ImGui::TextDisabled(tr("%.2f m long"), length);
    int remove = -1, insert = -1;
    for (size_t i = 0; i < points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        f32 v[3] = {points[i].x, points[i].y, points[i].z};
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() * 2.0f - ImGui::GetStyle().ItemSpacing.x * 2.0f, 60.0f));
        if (ImGui::DragFloat3("##p", v, 0.05f, 0.0f, 0.0f, "%.3g")) {
            points[i] = {v[0], v[1], v[2]};
            changed = true;
        }
        ImGui::SameLine();
        if (iconButton(kIconAdd, tr("Insert point after"))) insert = static_cast<int>(i);
        ImGui::SameLine();
        if (points.size() > 2 && iconButton(kIconRemove, tr("Remove point"))) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (insert >= 0) { // halfway to the next point (or a meter beyond the last one)
        const size_t i = static_cast<size_t>(insert);
        const Vec3 a = points[i];
        const Vec3 b = i + 1 < points.size() ? points[i + 1] : Vec3{a.x + 1.0f, a.y, a.z};
        points.insert(points.begin() + insert + 1, {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f});
        changed = true;
    }
    if (remove >= 0) {
        points.erase(points.begin() + remove);
        changed = true;
    }
    if (points.empty() && iconButton(kIconAdd, tr("Add point"))) {
        points.push_back({0.0f, 0.0f, 0.0f});
        points.push_back({4.0f, 0.0f, 0.0f});
        changed = true;
    }
    if (changed) e.setField("points", formatPathPoints(points));
    ImGui::TextDisabled("%s", tr("Drag a point in the view to move it. Shift+click on the ground adds one at the end, Delete removes the point under the cursor."));
    drawPlaceAlongPath(e);
}

// ---------------------------------------------------------------- Hierarchy icons and problems

const char* App::entityIcon(const Entity& e) const {
    if (e.is(kKindPointLight)) return kIconLight;
    if (e.is(kKindCamera)) return kIconCamera;
    if (e.is(kKindProbe)) return kIconProbe;
    if (e.is(kKindSprite) || e.is(kKindDecal)) return kIconImage;
    if (isArea(e)) return kIconArea;
    if (e.is(kKindGroup)) return kIconFolder;
    if (isMarker(e)) return kIconPin;
    if (!e.model.empty()) return kIconModel;
    if (e.is(kKindSolid) || e.is(kKindDecoration) || e.is(kKindTerrain) || e.is(kKindScatter)) return kIconBox;
    return kIconFlag;
}

std::string App::kindText(const std::string& kind, const Entity& e, bool brief) {
    const KindInfo* info = findKind(kind);
    if (!info) return kind;
    if (info->game) return info->label; // as its code names it
    if (!e.model.empty() && kind == kKindSolid) return brief ? tr("Solid model") : tr("Solid model (collides)");
    if (!e.model.empty() && kind == kKindDecoration) {
        const bool figure = !m_assets.model(e.model).skeleton.human.empty();
        if (brief) return figure ? tr("Character") : tr("Model");
        return figure ? tr("Character (no collision)") : tr("Model (no collision)");
    }
    if (brief && kind == kKindDecoration) return tr("Decoration");
    return tr(info->label.c_str());
}

// What MkRender can see without the game: model and image files that don't load, sprites without an image, kinds the project
// doesn't have, probes not baked. Field values (rows, required fields) are checked by the editor, which has the game's types
void App::updateBadges() {
    if (m_badgesAt >= 0.0 && m_time - m_badgesAt < 0.5) return;
    m_badgesAt = m_time;
    m_badges.clear();
    for (const Entity& e : m_scene.entities) {
        const auto add = [&](bool error, std::string text) {
            Badge& b = m_badges[e.id];
            if (b.text.empty() || (error && !b.error)) b = {error, std::move(text)};
        };
        // A model the object draws or takes materials from: its problems badge the object, its warnings also go to the Log once
        const auto checkModel = [&](const std::string& path) {
            const ModelEntry& m = m_assets.model(path);
            if (!m.ok) add(true, trf("Model %s: %s", path.c_str(), m.error.c_str()));
            else if (!m.warnings.empty()) add(false, path + ": " + m.warnings.front());
            for (const std::string& w : m.warnings) reportProblem(path + ": " + w);
            if (const std::string problem = m_assets.materialLineError(path); !problem.empty()) add(false, problem), reportProblem(path + ": " + problem);
        };
        if (e.is(kKindTerrain) && !e.field("layers").empty()) checkModel(e.field("layers"));
        if (const std::string used = materialFile(e.field("material")); !used.empty()) checkModel(used);
        if (!e.model.empty()) {
            checkModel(e.model);
            if (const std::string problem = m_assets.materialError(e.model, e.field("material")); !problem.empty()) add(false, problem);
        }
        if (e.is(kKindSprite)) {
            const std::string image = spriteSheet(e).image;
            if (!e.field("clip").empty() && !m_assets.spriteClip(e.field("clip"))) add(false, trf("No clip named %s in sprite_clips.table", e.field("clip").c_str()));
            if (image.empty()) {
                add(false, tr("No image"));
            } else {
                const SpriteEntry& s = m_assets.sprite(image, 1, 1, 0, 0.5f, 0.5f, false, false);
                if (!s.error.empty()) add(true, trf("Image %s: %s", image.c_str(), s.error.c_str()));
            }
        }
        if (m_kindsLoaded && !findKind(e.kind)) add(false, trf("Unknown kind %s: not in the project's object kinds", e.kind.c_str()));
        if (m_noGroupKind && e.is(kKindGroup)) add(false, tr("This project's engine doesn't know groups yet and draws a box here: update the engine, then build the game"));
        if (e.is(kKindEffect)) {
            if (m_noEffectKind) add(false, tr("This project's engine doesn't play placed effects yet and draws a box here: update the engine, then build the game"));
            const std::string name = e.field("effect");
            if (name.empty()) add(false, tr("No particle effect picked"));
            else if (const std::string problem = m_effects.problem(name); !problem.empty()) add(true, problem);
        }
        if (e.is(kKindProbe) && e.field("bake").empty()) add(false, tr("Reflection probe not baked"));
    }
}

// ---------------------------------------------------------------- Look Dev

} // namespace mkrender::tool
