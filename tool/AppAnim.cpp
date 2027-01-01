// MkRender window: the Animation window. The selected character's clips with play and scrub, and the events its animation state files
// (assets/animation/<set>.anim, AnimFile.h) play along a clip.
#include "AnimFile.h"
#include "AppShared.h"
#include "Retarget.h"

#include <mkkit/Timeline.h>

namespace mkrender::tool {

void App::loadAnimFiles() {
    if (m_time < m_animFilesAt) return;
    m_animFilesAt = m_time + 1.0; // also another program's changes show
    m_animFiles.clear();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(pathOf(m_project) / "assets" / "animation", ec)) {
        if (entry.path().extension() != ".anim") continue;
        AnimFile file{utf8Of(entry.path()), {}};
        if (readText(file.path, file.text)) m_animFiles.push_back(std::move(file));
    }
    std::sort(m_animFiles.begin(), m_animFiles.end(), [](const AnimFile& a, const AnimFile& b) { return a.path < b.path; });
}

bool App::writeAnimFile(const std::string& path, const std::string& text) {
    if (!mkcontract::writeFile(path, text)) {
        say(trn("Cannot write %s"), path.c_str());
        return false;
    }
    m_animFilesAt = 0.0;
    return true;
}

App::EventEdit App::eventTrack(const std::vector<AnimFileEvent>& events, f32 unit, f32 left, f32 top, f32 width, f32 length, bool editable, f32& time, f32 last,
                               bool& playing, int& picked, char (&name)[64]) {
    const float dpi = form::dpi(), track = 28.0f * dpi;
    const mkkit::TimeArea area(left, width, length);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(ImVec2(left, top), ImVec2(left + width, top + track), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    ImGui::SetCursorScreenPos(ImVec2(left, top));
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##track", ImVec2(width, track));
    const float mousePlace = std::clamp((ImGui::GetIO().MousePos.x - left) / width, 0.0f, 1.0f);
    EventEdit edit;
    if (editable && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) edit = {EventEdit::Add, -1, mousePlace};
    if (editable) ImGui::SetItemTooltip("%s", tr("Double-click adds an event"));
    for (int i = 0; i < static_cast<int>(events.size()); ++i) {
        const AnimFileEvent& event = events[static_cast<size_t>(i)];
        const float x = area.xOf(std::min(event.at * unit, length)), half = 7.0f * dpi;
        ImGui::PushID(i);
        const mkkit::TimeArea::Grip grip = area.grip("##event", x - half, x + half, top, top + track, event.name.c_str());
        if (grip.taken) {
            picked = i, playing = false, time = std::min(event.at * unit, last);
            std::snprintf(name, sizeof(name), "%s", event.name.c_str());
        }
        if (editable && grip.dragging) { // shown where the mouse is; written when it is let go
            time = std::clamp(area.mouseTime(), 0.0f, last);
            draw.AddLine(ImVec2(area.xOf(time), top), ImVec2(area.xOf(time), top + track), ImGui::GetColorU32(ImGuiCol_Text));
        }
        if (editable && picked == i && ImGui::IsItemDeactivated() && std::fabs(ImGui::GetIO().MousePos.x - ImGui::GetIO().MouseClickedPos[0].x) > 3.0f * dpi)
            edit = {EventEdit::Move, i, mousePlace};
        mkkit::keyMark(draw, ImVec2(x, top + track * 0.5f), half, ImGui::GetColorU32(mkkit::accent()), picked == i || grip.hovered ? ImGui::GetColorU32(ImGuiCol_Text) : 0);
        draw.AddText(ImVec2(x + half + 2.0f * dpi, top + (track - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), event.name.c_str());
        ImGui::PopID();
    }
    return edit;
}

bool App::animShownPose(const Entity& e, const ModelEntry& model, std::vector<JointPose>& out) const {
    if (!m_showAnim || e.id != m_anim.entity) return false;
    if (m_anim.states) {
        if (m_anim.shown.empty()) return false;
        m_anim.preview.pose(m_anim.shown, model.skeleton, model.clips, out);
        for (size_t l = 0; l < m_anim.shownLayers.size() && l < m_anim.layers.size(); ++l)
            m_anim.layers[l].preview.poseLayer(m_anim.shown, m_anim.shownLayers[l], m_anim.layers[l].weight, model.skeleton, model.clips, out);
        return true;
    }
    const AnimationClip* clip = findClip(model.clips, m_anim.clip);
    if (clip) samplePose(model.skeleton, *clip, m_anim.time, false, out);
    return clip != nullptr;
}

namespace {
// A place in a joint's frame (meters and degrees) in the world, as the engine's attachPlace: `joint` is its jointPlace within the object
Transform heldPlace(const Transform& object, const JointPlace& joint, Vec3 offset, Vec3 turn) {
    const Vec3 local = joint.position + rotate(joint.rotation, offset);
    Transform out;
    out.position = object.position + rotate(object.rotation, {local.x * object.scale.x, local.y * object.scale.y, local.z * object.scale.z});
    out.rotation = mul(mul(object.rotation, joint.rotation), fromEuler(turn));
    out.scale = {1.0f, 1.0f, 1.0f};
    return out;
}
// The way back
Vec3 heldOffset(const Transform& object, const JointPlace& joint, Vec3 world) {
    const Vec3 v = rotate(conjugate(object.rotation), world - object.position);
    const auto over = [](f32 a, f32 b) { return b != 0.0f ? a / b : a; };
    return rotate(conjugate(joint.rotation), Vec3{over(v.x, object.scale.x), over(v.y, object.scale.y), over(v.z, object.scale.z)} - joint.position);
}
Vec3 heldTurn(const Transform& object, const JointPlace& joint, Quat world) { return toEuler(normalizeQuat(mul(conjugate(mul(object.rotation, joint.rotation)), world))); }

std::vector<ImportAttach>::iterator pointNamed(std::vector<ImportAttach>& points, const std::string& name) {
    return std::find_if(points.begin(), points.end(), [&](const ImportAttach& p) { return p.name == name; });
}
} // namespace

void App::addHeldModel(DrawList& list, const Entity& e, const ModelEntry& model) {
    // Not in a reflection probe's picture (m_fullDetail)
    if (!m_showAnim || m_fullDetail || e.id != m_anim.entity || m_anim.holdModel.empty()) return;
    const i32 joint = m_anim.pinned ? jointNamed(model.skeleton, m_anim.pinJoint, m_anim.pinIndex) : jointNamed(model.skeleton, m_anim.holdJoint, m_anim.holdIndex);
    if (joint < 0) return;
    // Saved as a held model at this joint: that one is drawn, as the game does (addHeldLines)
    const ImportSettings& settings = importOf(e.model).settings;
    for (const ImportEffect& line : settings.effects)
        if (line.model == m_anim.holdModel)
            for (const ImportAttach& point : settings.attach)
                if (point.name == line.point && point.joint == (m_anim.pinned ? m_anim.pinJoint : m_anim.holdJoint)) return;
    std::vector<Mat4> matrices;
    jointMatrices(model.skeleton, m_pose, matrices);
    const Transform w = worldTransform(m_scene, e);
    const ModelEntry& held = m_assets.model(m_anim.holdModel);
    if (!held.ok) return;
    const Transform at = heldPlace(w, jointPlace(matrices[static_cast<size_t>(joint)], {}, {}, {1.0f, 1.0f, 1.0f}), m_anim.pinned ? m_anim.pinOffset : m_anim.holdOffset,
                                   m_anim.pinned ? m_anim.pinTurn : m_anim.holdTurn);
    addModelAt(list, held, at, w.scale);
}

void App::addModelAt(DrawList& list, const ModelEntry& model, const Transform& at, Vec3 scale) {
    InstanceData inst;
    inst.position = at.position;
    inst.rotation = at.rotation;
    inst.scale = scale;
    if (model.skinned()) {
        std::vector<JointPose> rest;
        std::vector<BoneMatrix> palette;
        restPose(model.skeleton, rest);
        skinPalette(model.skeleton, rest, palette);
        list.addSkinned(model.mesh, inst, palette.data(), static_cast<u32>(palette.size()));
    } else {
        list.add(model.mesh, inst);
    }
}

void App::addHeldLines(DrawList& list, const Entity& e, const ModelEntry& model) {
    const ImportSettings& settings = importOf(e.model).settings;
    if (std::none_of(settings.effects.begin(), settings.effects.end(), [](const ImportEffect& line) { return !line.model.empty(); })) return;
    std::vector<AnimEventsAt> events; // none outside the Animation window: what an event brings out stays away
    std::vector<JointPose> unused;
    if (m_showAnim && !m_fullDetail && e.id == m_anim.entity) animMoment(model, 0.0f, unused, events);
    std::vector<Mat4> matrices;
    jointMatrices(model.skeleton, m_pose, matrices);
    const Transform w = worldTransform(m_scene, e);
    for (const ImportEffect& line : settings.effects) {
        if (line.model.empty() || line.model.find_first_of(" \t") != std::string::npos || (!line.on.empty() && !animEventOn(events, line.on, line.off))) continue;
        const auto point = std::find_if(settings.attach.begin(), settings.attach.end(), [&](const ImportAttach& p) { return p.name == line.point; });
        const i32 joint = point == settings.attach.end() ? -1 : jointNamed(model.skeleton, point->joint, -1);
        const ModelEntry& held = m_assets.model(line.model);
        if (joint < 0 || !held.ok) continue;
        addModelAt(list, held, heldPlace(w, jointPlace(matrices[static_cast<size_t>(joint)], {}, {}, {1.0f, 1.0f, 1.0f}), point->position, point->rotation), w.scale);
    }
}

void App::holdInGame(const std::string& model) {
    ImportSettings& settings = importOf(model).settings;
    if (m_anim.holdModel.empty() || !m_assets.model(m_anim.holdModel).ok || settings.effects.size() >= kMaxImportEffects) return;
    if (m_anim.holdModel.find_first_of(" \t") != std::string::npos) return say(trn("The model's path has a space in it: rename it first, the game can't read such a line"));
    const bool pinned = m_anim.pinned;
    const ImportAttach place{"", pinned ? m_anim.pinJoint : m_anim.holdJoint, pinned ? m_anim.pinOffset : m_anim.holdOffset, pinned ? m_anim.pinTurn : m_anim.holdTurn};
    if (place.joint.empty()) return;
    // The saved point it stands at, else one of the name that is typed, else "grip"
    std::string name = pinned ? "" : m_anim.attachShown;
    if (name.empty()) {
        const std::string wanted = !pinned && m_anim.attachName[0] ? m_anim.attachName : "grip";
        name = wanted;
        for (int n = 2; pointNamed(settings.attach, name) != settings.attach.end(); ++n) name = wanted + std::to_string(n);
        settings.attach.push_back({name, place.joint, place.position, place.rotation});
    }
    if (std::none_of(settings.effects.begin(), settings.effects.end(), [&](const ImportEffect& l) { return l.model == m_anim.holdModel && l.point == name; })) {
        ImportEffect line;
        line.model = m_anim.holdModel, line.point = name;
        settings.effects.push_back(line);
    }
    saveImport(model);
    std::snprintf(m_anim.attachName, sizeof(m_anim.attachName), "%s", name.c_str()); // its point has the handle now
    m_anim.attachShown = m_anim.attachName;
    m_anim.pinned = false;
    m_anim.holdJoint = place.joint, m_anim.holdOffset = place.position, m_anim.holdTurn = place.rotation;
    if (pinned) m_anim.holdIndex = m_anim.pinIndex;
    say(trn("%s is held at %s in the game too"), m_anim.holdModel.c_str(), name.c_str());
}

void App::holdMoved(bool done) {
    const Entity* e = m_scene.find(m_anim.entity);
    if (m_anim.attachShown.empty() || !e) return;
    if (m_coedit.active()) { // the others don't get the file: only the preview moves
        m_anim.attachShown.clear();
        return;
    }
    std::vector<ImportAttach>& points = importOf(e->model).settings.attach;
    const auto point = pointNamed(points, m_anim.attachShown);
    if (point == points.end()) return;
    point->position = m_anim.holdOffset, point->rotation = m_anim.holdTurn; // its trail shows it at once
    if (done) saveImport(e->model);
}

bool App::drawAttachGizmo() {
    if (m_anim.attachMoving && !ImGuizmo::IsUsing()) m_anim.attachMoving = false, holdMoved(true);
    const Entity* e = m_scene.find(m_selected);
    if (!m_showAnim || !m_anim.holding || !e || e->id != m_anim.entity || m_selection.size() > 1 || m_uiW < 2.0f || viewTool() != ViewTool::None) return false;
    const ModelEntry& model = m_assets.model(e->model);
    const i32 joint = jointNamed(model.skeleton, m_anim.holdJoint, m_anim.holdIndex);
    std::vector<JointPose> pose;
    if (joint < 0 || !animShownPose(*e, model, pose)) return false;
    std::vector<Mat4> matrices;
    jointMatrices(model.skeleton, pose, matrices);
    const JointPlace local = jointPlace(matrices[static_cast<size_t>(joint)], {}, {}, {1.0f, 1.0f, 1.0f});
    const Transform object = worldTransform(m_scene, *e);
    f32 matrix[16];
    const Transform held = heldPlace(object, local, m_anim.holdOffset, m_anim.holdTurn);
    m_anim.handleAt = held.position;
    compose(held, matrix);
    ImGuizmo::SetOrthographic(m_view2d);
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(m_uiX, m_uiY, m_uiW, m_uiH);
    ImGuizmo::SetGizmoSizeClipSpace(0.1f);
    const bool turning = m_gizmo == Gizmo::Rotate; // there is nothing to scale
    const f32 step = turning ? m_snapRotate : m_snapMove;
    const f32 snap[3] = {step, step, step};
    const Mat4 view = viewMatrix(), proj = projMatrix();
    if (ImGuizmo::Manipulate(&view.m[0][0], &proj.m[0][0], turning ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE, m_gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD, matrix, nullptr,
                             ImGui::GetIO().KeyCtrl != m_alwaysSnap ? snap : nullptr)) {
        Transform world;
        decompose(matrix, world);
        if (turning) m_anim.holdTurn = heldTurn(object, local, world.rotation);
        else m_anim.holdOffset = heldOffset(object, local, world.position);
        holdMoved(false);
    }
    if (ImGuizmo::IsUsing()) m_anim.attachMoving = true, m_anim.playing = false; // a joint that moves on would pull the handle away
    m_gizmoUsing = ImGuizmo::IsUsing() || ImGuizmo::IsOver();
    return true;
}

void App::drawAttachMarks(const Entity& e, const ModelEntry& model) {
    const ImportSettings& settings = importOf(e.model).settings;
    std::vector<JointPose> pose;
    if (settings.attach.empty() || !animShownPose(e, model, pose)) return;
    std::vector<Mat4> joints;
    jointMatrices(model.skeleton, pose, joints);
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    const float dpi = form::dpi(), r = 4.0f * dpi;
    for (const ImportAttach& point : settings.attach) {
        Vec3 at;
        ImVec2 screen;
        if (!attachPointPlace(e, model, joints, point, at) || !project(at, screen.x, screen.y)) continue;
        draw.AddNgonFilled(screen, r, point.name == m_anim.attachShown ? IM_COL32(255, 200, 60, 255) : IM_COL32_WHITE, 4);
        draw.AddNgon(screen, r + 1.0f * dpi, IM_COL32(20, 20, 24, 220), 4, 1.5f * dpi);
        const ImVec2 text(screen.x + r + 4.0f * dpi, screen.y - ImGui::GetFontSize() * 1.6f);
        draw.AddText(ImVec2(text.x + 1.0f, text.y + 1.0f), IM_COL32(20, 20, 24, 220), point.name.c_str());
        draw.AddText(text, IM_COL32_WHITE, point.name.c_str());
    }
}

void App::addWeaponTrail(const std::string& model) {
    const ModelEntry& held = m_assets.model(m_anim.holdModel);
    ImportSettings& settings = importOf(model).settings;
    if (!held.ok || m_anim.holdJoint.empty()) return;
    if (!m_anim.pinned) m_anim.pinned = true, m_anim.pinJoint = m_anim.holdJoint, m_anim.pinIndex = m_anim.holdIndex, m_anim.pinOffset = m_anim.holdOffset, m_anim.pinTurn = m_anim.holdTurn;
    // Along the model's longest side: the tip is the end farther from its origin, which is where a hand holds it, and the base is at the origin.
    // A model with its origin in the middle gets both ends
    const f32 lo[3] = {held.boundsMin.x, held.boundsMin.y, held.boundsMin.z}, hi[3] = {held.boundsMax.x, held.boundsMax.y, held.boundsMax.z};
    int axis = 0;
    for (int i = 1; i < 3; ++i)
        if (hi[i] - lo[i] > hi[axis] - lo[axis]) axis = i;
    const bool up = std::fabs(hi[axis]) >= std::fabs(lo[axis]);
    const f32 end = up ? hi[axis] : lo[axis];
    f32 start = std::clamp(0.0f, lo[axis], hi[axis]);
    if (std::fabs(end - start) < 0.6f * (hi[axis] - lo[axis])) start = up ? lo[axis] : hi[axis];
    const auto placed = [&](f32 along) {
        f32 at[3] = {(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
        at[axis] = along;
        return m_anim.pinOffset + rotate(fromEuler(m_anim.pinTurn), {at[0], at[1], at[2]});
    };
    std::string stem = utf8Of(pathOf(m_anim.holdModel).stem());
    for (char& c : stem)
        if (c == ' ' || c == '\t') c = '_';
    if (stem.size() > 32) { // a whole character at the end
        size_t cut = 32;
        while (cut > 0 && (static_cast<u8>(stem[cut]) & 0xC0) == 0x80) --cut;
        stem.resize(cut);
    }
    // The same weapon in the same hand again: its points move. In the other hand it gets points of its own
    std::string name = stem;
    for (int n = 2;; ++n) {
        const auto base = pointNamed(settings.attach, name + "_base"), tip = pointNamed(settings.attach, name + "_tip");
        if ((base == settings.attach.end() || base->joint == m_anim.pinJoint) && (tip == settings.attach.end() || tip->joint == m_anim.pinJoint)) break;
        name = stem + std::to_string(n);
    }
    const auto put = [&](const std::string& pointName, Vec3 at) {
        const ImportAttach point{pointName, m_anim.pinJoint, at, m_anim.pinTurn};
        if (const auto old = pointNamed(settings.attach, pointName); old != settings.attach.end()) *old = point;
        else settings.attach.push_back(point);
    };
    put(name + "_base", placed(start));
    put(name + "_tip", placed(end));
    const auto between = [&](const ImportEffect& l) { return l.trail() && ((l.point == name + "_base" && l.tip == name + "_tip") || (l.tip == name + "_base" && l.point == name + "_tip")); };
    if (settings.effects.size() < kMaxImportEffects && std::none_of(settings.effects.begin(), settings.effects.end(), between)) {
        ImportEffect line;
        line.point = name + "_base", line.tip = name + "_tip";
        settings.effects.push_back(line);
    }
    saveImport(model);
    // The tip has the handle now
    std::snprintf(m_anim.attachName, sizeof(m_anim.attachName), "%s", (name + "_tip").c_str());
    m_anim.attachShown = m_anim.attachName;
    m_anim.holdJoint = m_anim.pinJoint, m_anim.holdIndex = m_anim.pinIndex;
    m_anim.holdOffset = placed(end), m_anim.holdTurn = m_anim.pinTurn;
    say(trn("Added %s, %s and a trail between them"), (name + "_base").c_str(), (name + "_tip").c_str());
}

void App::drawAnimHold(const ModelEntry& model) {
    if (std::exchange(m_anim.openHold, false)) ImGui::SetNextItemOpen(true), ImGui::SetScrollHereY(0.0f);
    if (!ImGui::CollapsingHeader(tr("Hold a model at a joint"))) return;
    m_anim.holding = true;
    if (const Entity* e = m_scene.find(m_anim.entity); e && !m_anim.attachShown.empty()) { // as the file has it: it can be undone or changed elsewhere
        std::vector<ImportAttach>& points = importOf(e->model).settings.attach;
        const auto point = pointNamed(points, m_anim.attachShown);
        if (point == points.end() || point->joint != m_anim.holdJoint) m_anim.attachShown.clear();
        else m_anim.holdOffset = point->position, m_anim.holdTurn = point->rotation;
    }
    const std::vector<Skeleton::Joint>& joints = model.skeleton.joints;
    // A joint of a human figure also by what it is ("rightHand"): files name theirs in all sorts of ways
    const auto jointLabel = [&](i32 j) {
        std::string label = joints[static_cast<size_t>(j)].name;
        for (u32 b = 0; b < model.skeleton.human.size(); ++b)
            if (model.skeleton.human[b] == j) return std::string(humanBoneName(b)) + "  (" + label + ")";
        return label;
    };
    const i32 picked = jointNamed(model.skeleton, m_anim.holdJoint, m_anim.holdIndex);
    form::label(tr("Joint"));
    if (ImGui::BeginCombo("##holdJoint", picked >= 0 ? jointLabel(picked).c_str() : tr("(none)"), ImGuiComboFlags_HeightLarge)) {
        static char find[64];
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(), find[0] = 0;
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##find", tr("Search"), find, sizeof(find));
        if (ImGui::Selectable(tr("(none)"), picked < 0)) m_anim.holdJoint.clear(), m_anim.attachShown.clear(), m_anim.holdIndex = -1;
        for (i32 j = 0; j < static_cast<i32>(joints.size()); ++j) {
            const std::string label = jointLabel(j);
            if (lower(label).find(lower(find)) == std::string::npos) continue;
            ImGui::PushID(j);
            if (ImGui::Selectable(label.c_str(), j == picked)) m_anim.holdJoint = joints[static_cast<size_t>(j)].name, m_anim.holdIndex = j, m_anim.attachShown.clear();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    form::label(tr("Model"));
    const std::string heldBefore = m_anim.holdModel;
    if (ImGui::BeginCombo("##holdModel", m_anim.holdModel.empty() ? tr("(none)") : m_anim.holdModel.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char search[64];
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
        if (ImGui::Selectable(tr("(none)"), m_anim.holdModel.empty())) m_anim.holdModel.clear();
        for (const std::string& file : m_assets.modelFiles())
            if (lower(file).find(lower(search)) != std::string::npos && ImGui::Selectable(file.c_str(), file == m_anim.holdModel)) m_anim.holdModel = file;
        ImGui::EndCombo();
    }
    dropAsset(m_anim.holdModel, {".glb", ".gltf", ".vrm"});
    if (!m_anim.holdModel.empty()) {
        const ModelEntry& held = m_assets.model(m_anim.holdModel);
        if (!held.ok) ImGui::TextColored(mkkit::danger(), "%s", held.error.c_str());
    }
    if (m_anim.holdModel != heldBefore) m_anim.pinned = false;
    ImGui::BeginDisabled(picked < 0);
    form::label(tr("Handle"));
    if (ImGui::RadioButton(tr("Move"), m_gizmo != Gizmo::Rotate)) m_gizmo = Gizmo::Translate;
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("Rotate"), m_gizmo == Gizmo::Rotate)) m_gizmo = Gizmo::Rotate;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", picked < 0 ? tr("Pick a joint first") : tr("Drag it in the view"));
    form::label(tr("Offset"));
    if (ImGui::DragFloat3("##holdOffset", &m_anim.holdOffset.x, 0.005f, 0.0f, 0.0f, "%.3f")) holdMoved(false);
    if (ImGui::IsItemDeactivatedAfterEdit()) holdMoved(true);
    form::label(tr("Rotation"));
    if (ImGui::DragFloat3("##holdTurn", &m_anim.holdTurn.x, 0.5f, 0.0f, 0.0f, "%.1f")) holdMoved(false);
    if (ImGui::IsItemDeactivatedAfterEdit()) holdMoved(true);
    ImGui::EndDisabled();
    if (!m_anim.holdModel.empty()) {
        if (ImGui::Checkbox(tr("Keep the held model in place"), &m_anim.pinned) && m_anim.pinned)
            m_anim.pinJoint = m_anim.holdJoint, m_anim.pinIndex = m_anim.holdIndex, m_anim.pinOffset = m_anim.holdOffset, m_anim.pinTurn = m_anim.holdTurn;
        ImGui::SetItemTooltip("%s", tr("The model stays where it is while you place points on it. Off: it moves with the point"));
    }
    drawAttachPoints();
}

// A table of human bones: the joint that is it in this model and the one of the animation file that moves it. Picking another writes `bone` lines
void App::drawAnimBones(const std::string& path, const ModelEntry& model) {
    if (!ImGui::CollapsingHeader(tr("Bones"))) return;
    const float dpi = form::dpi();
    ImGui::PushID("bones");
    ImGui::BeginDisabled(m_coedit.active()); // the others don't get the file
    static std::string picked;
    static bool fingers = false;
    const ModelEntry::ClipFile* file = nullptr;
    for (const ModelEntry::ClipFile& f : model.clipFiles)
        if (!f.joints.empty() && (!file || f.file == picked)) file = &f;
    if (file) {
        form::label(tr("Animation file"));
        if (ImGui::BeginCombo("##file", file->file.c_str())) {
            for (const ModelEntry::ClipFile& f : model.clipFiles)
                if (!f.joints.empty() && ImGui::Selectable(f.file.c_str(), &f == file)) picked = f.file;
            ImGui::EndCombo();
        }
        if (file->human.empty()) ImGui::TextColored(mkkit::warning(), "%s", tr("Its joints are not recognized as a human's. Pick at least the hips and another main bone."));
        else if (!file->pairs.empty() && !file->same) ImGui::TextWrapped(tr("Another skeleton: %d bones are fitted to this one."), static_cast<int>(file->pairs.size()));
        else if (!file->pairs.empty()) ImGui::TextWrapped("%s", tr("The same skeleton: animations play as they are."));
    } else {
        ImGui::TextWrapped("%s", tr("Add animation files in the Inspector to see what moves each bone."));
    }
    if (model.skeleton.human.empty()) ImGui::TextColored(mkkit::warning(), "%s", tr("This model's joints are not recognized as a human's. Pick at least the hips and another main bone."));
    ImGui::Checkbox(tr("Fingers"), &fingers);

    // The file calls left what this model calls right: a figure whose sides are swapped
    bool swapped = false;
    for (const BonePair& p : file ? file->pairs : std::vector<BonePair>{}) swapped = swapped || (humanBoneMirror(p.bone) != p.bone && file->human[p.bone] != p.from);
    // The joint picked: -1 none, -2 nothing picked
    const auto jointCombo = [&](const char* id, i32 current, size_t count, const auto& name) {
        i32 chosen = -2;
        ImGui::SetNextItemWidth(-1);
        if (!ImGui::BeginCombo(id, current >= 0 ? name(static_cast<size_t>(current)).c_str() : tr("(none)"), ImGuiComboFlags_HeightLarge)) return chosen;
        static char search[64];
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(), search[0] = 0;
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
        if (ImGui::Selectable(tr("(none)"), current < 0)) chosen = -1;
        for (size_t j = 0; j < count; ++j) {
            if (lower(name(j)).find(lower(search)) == std::string::npos) continue;
            ImGui::PushID(static_cast<int>(j));
            if (ImGui::Selectable(name(j).c_str(), static_cast<i32>(j) == current)) chosen = static_cast<i32>(j);
            ImGui::PopID();
        }
        ImGui::EndCombo();
        return chosen;
    };
    const auto choose = [&](const std::string& asset, u32 bone, const std::string& joint) {
        auto& bones = importOf(asset).settings.bones;
        std::erase_if(bones, [&](const auto& b) { return b.first == humanBoneName(bone) || (b.second == joint && joint != "none"); });
        bones.emplace_back(humanBoneName(bone), joint);
        saveImport(asset);
        m_reimport.erase(asset);
        m_reimportAll = true; // the file may be another model's too
    };
    if (ImGui::BeginTable("##bones", file ? 3 : 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV, ImVec2(0, 220.0f * dpi))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Bone"));
        ImGui::TableSetupColumn(tr("This model"));
        if (file) ImGui::TableSetupColumn(tr("Animation file"));
        ImGui::TableHeadersRow();
        for (u32 b = 0; b < kHumanBones; ++b) {
            if (!fingers && humanBoneParent(b) >= 0 && b > static_cast<u32>(humanBoneNamed("rightHand"))) continue;
            i32 from = -1;
            bool moved = false;
            const u32 theirs = swapped ? humanBoneMirror(b) : b;
            if (file && !file->human.empty()) from = file->human[theirs];
            for (const BonePair& p : file ? file->pairs : std::vector<BonePair>{})
                if (p.bone == b) from = p.from, moved = true;
            ImGui::PushID(static_cast<int>(b));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (moved) ImGui::TextUnformatted(humanBoneName(b));
            else ImGui::TextDisabled("%s", humanBoneName(b));
            ImGui::TableNextColumn();
            const auto ours = [&](size_t j) -> const std::string& { return model.skeleton.joints[j].name; };
            if (const i32 j = jointCombo("##ours", model.skeleton.human.empty() ? -1 : model.skeleton.human[b], model.skeleton.joints.size(), ours); j > -2)
                choose(path, b, j < 0 ? "none" : ours(static_cast<size_t>(j)));
            if (file) {
                ImGui::TableNextColumn();
                const auto their = [&](size_t j) -> const std::string& { return file->joints[j]; };
                if (const i32 j = jointCombo("##theirs", from, file->joints.size(), their); j > -2) choose(file->file, theirs, j < 0 ? "none" : their(static_cast<size_t>(j)));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    std::vector<std::string> named; // files with lines of their own
    if (!importOf(path).settings.bones.empty()) named.push_back(path);
    if (file && !importOf(file->file).settings.bones.empty()) named.push_back(file->file);
    ImGui::BeginDisabled(named.empty());
    if (ImGui::Button(tr("Recognize again")))
        for (const std::string& asset : named) {
            importOf(asset).settings.bones.clear();
            saveImport(asset);
            m_reimport.erase(asset);
            m_reimportAll = true;
        }
    ImGui::SetItemTooltip("%s", tr("Forgets the bones picked by hand"));
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PopID();
}

// The named places saved with the character's model (<model>.import): pick one to see it, or save the joint, offset and rotation above as one
void App::drawAttachPoints() {
    const Entity* e = m_scene.find(m_anim.entity);
    if (!e || e->model.empty()) return;
    const std::string model = e->model;
    ImportView& view = importOf(model);
    std::vector<ImportAttach>& points = view.settings.attach;
    const auto named = pointNamed(points, m_anim.attachName);
    ImGui::PushID("attach");
    ImGui::BeginDisabled(m_coedit.active()); // the others don't get the file
    form::label(tr("Attach point"));
    if (ImGui::BeginCombo("##saved", named != points.end() ? m_anim.attachName : tr("(none)"))) {
        for (const ImportAttach& p : points)
            if (ImGui::Selectable(p.name.c_str(), p.name == m_anim.attachName)) {
                std::snprintf(m_anim.attachName, sizeof(m_anim.attachName), "%s", p.name.c_str());
                m_anim.holdJoint = p.joint, m_anim.holdIndex = -1;
                m_anim.holdOffset = p.position, m_anim.holdTurn = p.rotation;
                m_anim.attachShown = p.name;
            }
        ImGui::EndCombo();
    }
    form::label(tr("Name"));
    if (ImGui::InputText("##name", m_anim.attachName, sizeof(m_anim.attachName), ImGuiInputTextFlags_CharsNoBlank)) m_anim.attachShown.clear(); // a new one, from here
    const bool shown = !m_anim.attachShown.empty(); // it follows by itself: nothing to save
    ImGui::BeginDisabled(!m_anim.attachName[0] || m_anim.holdJoint.empty());
    if (!shown && ImGui::Button(tr("Save attach point"))) {
        const ImportAttach point{m_anim.attachName, m_anim.holdJoint, m_anim.holdOffset, m_anim.holdTurn};
        if (named != points.end()) *named = point;
        else points.push_back(point);
        saveImport(model);
        m_anim.attachShown = m_anim.attachName;
    } else if (named != points.end()) {
        if (!shown) ImGui::SameLine();
        if (ImGui::Button(tr("Delete attach point"))) {
            points.erase(named);
            m_anim.attachShown.clear();
            saveImport(model);
        }
    }
    ImGui::EndDisabled();
    if (!m_anim.holdModel.empty()) {
        ImGui::BeginDisabled(m_anim.holdJoint.empty() || !m_assets.model(m_anim.holdModel).ok);
        const bool saved = std::any_of(view.settings.effects.begin(), view.settings.effects.end(), [&](const ImportEffect& l) {
            const auto at = pointNamed(points, l.point);
            return l.model == m_anim.holdModel && at != points.end() && at->joint == m_anim.holdJoint;
        });
        ImGui::BeginDisabled(saved || view.settings.effects.size() >= kMaxImportEffects);
        if (ImGui::Button(tr("Hold it in the game"))) holdInGame(model);
        ImGui::SetItemTooltip("%s", tr("Saves the model as held at this place: games draw it there without code. Below you can have it held only between two animation events"));
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Add weapon trail"))) addWeaponTrail(model);
        ImGui::SetItemTooltip("%s", tr("Saves an attach point at the base and one at the tip of the held model, with a trail between them. Then drag them in the view where they don't fit"));
        ImGui::EndDisabled();
    }
    if (!m_importUndo.empty() && m_importUndo.back().first == model) {
        if (!m_anim.holdModel.empty()) ImGui::SameLine();
        if (ImGui::Button(tr("Undo import change"))) undoImport(model);
    }
    if (std::any_of(view.settings.effects.begin(), view.settings.effects.end(), [](const ImportEffect& l) { return !l.model.empty(); }) && drawAttachedLines(view.settings, true)) saveImport(model);
    ImGui::EndDisabled();
    if (!m_anim.attachName[0] || m_anim.holdJoint.empty()) ImGui::TextDisabled("%s", tr("To save an attach point, pick a joint and type a name."));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", shown ? tr("Changes to a saved point are saved next to the model at once.") : tr("Saved next to the model. The model held here is only a preview until you press Hold it in the game."));
    ImGui::PopTextWrapPos();
    ImGui::PopID();
}

// The joints of the posed character in the view, with their names: the places to attach things to
void App::drawAnimJoints(const Entity& e, const ModelEntry& model) {
    std::vector<JointPose> pose;
    if (!animShownPose(e, model, pose)) return;
    std::vector<Mat4> matrices;
    jointMatrices(model.skeleton, pose, matrices);
    const Transform w = worldTransform(m_scene, e);
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool all = model.skeleton.joints.size() <= 24; // more names than that cover each other
    std::vector<ImVec2> at(matrices.size());
    std::vector<bool> seen(matrices.size());
    int hovered = -1;
    const int held = jointNamed(model.skeleton, m_anim.holdJoint, m_anim.holdIndex); // marked also with the joints off
    float nearest = 8.0f * form::dpi();
    Vec3 hoveredAt{};
    for (size_t j = 0; j < matrices.size(); ++j) {
        const Vec3 local{matrices[j].m[3][0], matrices[j].m[3][1], -matrices[j].m[3][2]}; // glTF to MealKit: z flipped
        const Vec3 world = jointPlace(matrices[j], w.position, w.rotation, w.scale).position;
        seen[j] = (m_anim.joints || static_cast<int>(j) == held) && project(world, at[j].x, at[j].y);
        const float d = std::hypot(at[j].x - mouse.x, at[j].y - mouse.y);
        if (seen[j] && d < nearest) nearest = d, hovered = static_cast<int>(j), hoveredAt = local;
    }
    const ImU32 color = IM_COL32(255, 200, 60, 255), dark = IM_COL32(20, 20, 24, 220);
    for (size_t j = 0; j < matrices.size(); ++j) {
        const i32 parent = model.skeleton.joints[j].parent;
        if (seen[j] && parent >= 0 && seen[static_cast<size_t>(parent)]) draw.AddLine(at[static_cast<size_t>(parent)], at[j], color, 1.0f);
    }
    for (size_t j = 0; j < matrices.size(); ++j) {
        if (!seen[j]) continue;
        draw.AddCircleFilled(at[j], 3.5f * form::dpi(), color);
        draw.AddCircle(at[j], 4.5f * form::dpi(), dark);
        if (static_cast<int>(j) == held) draw.AddCircle(at[j], 8.0f * form::dpi(), color, 0, 2.0f * form::dpi());
        if ((all || static_cast<int>(j) == held) && static_cast<int>(j) != hovered) {
            const ImVec2 place(at[j].x + 6.0f * form::dpi(), at[j].y - ImGui::GetFontSize() * 0.5f);
            draw.AddText(ImVec2(place.x + 1.0f, place.y + 1.0f), dark, model.skeleton.joints[j].name.c_str());
            draw.AddText(place, IM_COL32_WHITE, model.skeleton.joints[j].name.c_str());
        }
    }
    if (hovered >= 0 && !ImGui::GetIO().WantCaptureMouse) // its position from the object's origin, before scale
        ImGui::SetTooltip("%s\n%.3f %.3f %.3f", model.skeleton.joints[static_cast<size_t>(hovered)].name.c_str(), static_cast<double>(hoveredAt.x),
                          static_cast<double>(hoveredAt.y), static_cast<double>(hoveredAt.z));
}

// The state table of an animation file: one state played on the selected character, its blend parameters on sliders
void App::drawAnimStates(const ModelEntry& model) {
    const float dpi = form::dpi();
    loadAnimFiles();
    if (m_animFiles.empty()) {
        m_anim.shown.clear();
        m_anim.layers.clear();
        ImGui::TextWrapped("%s", tr("This project has no animation states. They are written in assets/animation/<set>.anim."));
        return;
    }
    const auto setOf = [](const AnimFile& f) { return utf8Of(pathOf(f.path).stem()); };
    const AnimFile* file = nullptr;
    for (const AnimFile& f : m_animFiles)
        if (setOf(f) == m_anim.set) file = &f;
    if (!file) { // at first: a file whose clips this model has
        file = &m_animFiles.front();
        int most = -1;
        for (const AnimFile& f : m_animFiles) {
            int has = 0;
            for (const AnimFileState& s : animStates(f.text))
                for (const std::string& clip : s.clips) has += findClip(model.clips, clip) ? 1 : 0;
            if (has > most) most = has, file = &f;
        }
        m_anim.set = setOf(*file);
        m_anim.stateName.clear();
        m_anim.layers.clear();
    }
    form::label(tr("State file"));
    if (ImGui::BeginCombo("##set", m_anim.set.c_str())) {
        for (const AnimFile& f : m_animFiles)
            if (ImGui::Selectable(setOf(f).c_str(), &f == file)) file = &f, m_anim.set = setOf(f), m_anim.stateName.clear(), m_anim.layers.clear();
        ImGui::EndCombo();
    }
    if (ImGui::Button(tr("Graph"))) openAnimGraph();
    ImGui::SetItemTooltip("%s", tr("The states and their transitions as a graph"));
    ImGui::SameLine();
    ImGui::Checkbox(tr("Follow conditions"), &m_anim.follow);
    ImGui::SetItemTooltip("%s", tr("While playing, the preview takes a transition when its condition holds, as the game does"));
    m_anim.shown = animStates(file->text, &m_anim.shownLayers);
    const std::vector<AnimFileState>& states = m_anim.shown;
    if (states.empty() || states.front().layer >= 0) { // layers alone: the engine plays nothing
        m_anim.shown.clear();
        m_anim.layers.clear();
        return;
    }
    AnimPreview& preview = m_anim.preview;
    const auto indexOf = [&](const std::string& name, int layer = -1) {
        for (size_t s = 0; s < states.size(); ++s)
            if (states[s].layer == layer && states[s].name == name) return s;
        return states.size();
    };
    const size_t found = indexOf(m_anim.stateName);
    if (found == states.size()) preview = {}, m_anim.stateName = states.front().name; // the entry state
    else if (found != preview.state) preview.state = found, preview.fade = 1.0f;      // the file changed
    const auto go = [&](size_t to) {
        preview.go(states, to);
        m_anim.stateName = states[preview.state].name;
        m_anim.playing = true;
    };
    form::label(tr("State"));
    if (ImGui::BeginCombo("##preview", m_anim.stateName.c_str())) {
        for (size_t s = 0; s < states.size() && states[s].layer < 0; ++s)
            if (ImGui::Selectable(states[s].name.c_str(), s == preview.state)) go(s);
        ImGui::EndCombo();
    }
    // One step of the game: the first transition whose condition holds
    const bool follows = m_anim.follow && m_anim.playing;
    if (follows) {
        size_t to = 0;
        if (animTaken(states, preview.state, preview.phase, m_anim.params, m_anim.triggers, &to) >= 0) go(to);
    }
    const AnimFileState& state = states[preview.state];

    if (ImGui::Button(m_anim.playing ? tr("Pause") : tr("Play"))) {
        m_anim.playing = !m_anim.playing;
        if (m_anim.playing && !state.loop && preview.phase >= 1.0f) preview.phase = 0.0f;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f * dpi);
    ImGui::DragFloat("##speed", &m_anim.speed, 0.01f, 0.05f, 4.0f, "x%.2f");
    ImGui::SetItemTooltip("%s", tr("Playback speed"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f * dpi);
    if (ImGui::SliderFloat("##phase", &preview.phase, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) m_anim.playing = false, preview.fade = 1.0f;
    ImGui::SetItemTooltip("%s", tr("Place in the cycle"));

    // A slider per blend parameter, over the range of its points
    const bool space = !state.blendParam2.empty();
    for (int axis = 0; axis < (space ? 2 : 1); ++axis) {
        const std::string& name = axis ? state.blendParam2 : state.blendParam;
        if (name.empty() || state.points.empty()) continue;
        float lo = 1e30f, hi = -1e30f;
        for (const AnimFilePoint& p : state.points) lo = std::min(lo, axis ? p.at2 : p.at), hi = std::max(hi, axis ? p.at2 : p.at);
        if (hi - lo < 1e-6f) lo -= 1.0f, hi += 1.0f;
        form::label(name.c_str());
        ImGui::PushID(axis);
        ImGui::SliderFloat("##param", &m_anim.params[name], lo, hi, "%.2f"); // Ctrl+click types a value outside it
        ImGui::PopID();
    }
    preview.advance(states, model.clips, m_anim.params, m_anim.playing ? ImGui::GetIO().DeltaTime * m_anim.speed : 0.0f);
    const std::vector<AnimWeight> weights = animBlendWeights(state, preview.x, preview.y);
    for (const AnimWeight& w : weights) {
        const std::string& clip = state.points[w.point].clip;
        ImGui::Text("%s %.0f%%", clip.c_str(), static_cast<double>(w.weight) * 100.0);
        if (!findClip(model.clips, clip)) {
            ImGui::SameLine();
            ImGui::TextColored(mkkit::warning(), "%s", tr("This model has no such clip"));
        }
    }

    // A 2D blend space: its points (larger: more weight) and the two parameters' place; drag to move it
    if (space && !state.points.empty()) {
        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
        for (const AnimFilePoint& p : state.points) x0 = std::min(x0, p.at), x1 = std::max(x1, p.at), y0 = std::min(y0, p.at2), y1 = std::max(y1, p.at2);
        if (x1 - x0 < 1e-6f) x0 -= 1.0f, x1 += 1.0f;
        if (y1 - y0 < 1e-6f) y0 -= 1.0f, y1 += 1.0f;
        const float size = 140.0f * dpi, pad = 12.0f * dpi, inner = size - 2.0f * pad;
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##space", ImVec2(size, size));
        float& px = m_anim.params[state.blendParam];
        float& py = m_anim.params[state.blendParam2];
        if (ImGui::IsItemActive()) {
            px = x0 + std::clamp((ImGui::GetIO().MousePos.x - corner.x - pad) / inner, 0.0f, 1.0f) * (x1 - x0);
            py = y1 - std::clamp((ImGui::GetIO().MousePos.y - corner.y - pad) / inner, 0.0f, 1.0f) * (y1 - y0);
        }
        const auto place = [&](float x, float y) { // y upwards
            return ImVec2(corner.x + pad + (x - x0) / (x1 - x0) * inner, corner.y + pad + (y1 - y) / (y1 - y0) * inner);
        };
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        draw.AddRectFilled(corner, ImVec2(corner.x + size, corner.y + size), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
        for (size_t i = 0; i < state.points.size(); ++i) {
            float weight = 0.0f;
            for (const AnimWeight& w : weights)
                if (w.point == i) weight = w.weight;
            const ImVec2 at = place(state.points[i].at, state.points[i].at2);
            draw.AddCircleFilled(at, (3.0f + 6.0f * weight) * dpi, ImGui::GetColorU32(mkkit::accent()));
            const char* name = state.points[i].clip.c_str(); // inside the square: left of a point near the right edge, above one near the bottom
            const ImVec2 text = ImGui::CalcTextSize(name);
            const ImVec2 label(at.x + 8.0f * dpi + text.x < corner.x + size ? at.x + 8.0f * dpi : at.x - 8.0f * dpi - text.x,
                               std::min(at.y + 2.0f * dpi, corner.y + size - text.y));
            draw.AddText(label, ImGui::GetColorU32(ImGuiCol_TextDisabled), name);
        }
        const ImVec2 here = place(std::clamp(px, x0, x1), std::clamp(py, y0, y1));
        draw.AddLine(ImVec2(here.x - 6.0f * dpi, here.y), ImVec2(here.x + 6.0f * dpi, here.y), ImGui::GetColorU32(ImGuiCol_Text), 2.0f * dpi);
        draw.AddLine(ImVec2(here.x, here.y - 6.0f * dpi), ImVec2(here.x, here.y + 6.0f * dpi), ImGui::GetColorU32(ImGuiCol_Text), 2.0f * dpi);
    }

    // The transitions, also taken by hand
    for (size_t t = 0; t < state.transitions.size(); ++t) {
        const AnimFileTransition& transition = state.transitions[t];
        const size_t to = indexOf(transition.target);
        if (to == states.size()) continue;
        ImGui::PushID(static_cast<int>(t));
        if (ImGui::Button(("-> " + transition.target).c_str())) go(to);
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::TextDisabled("%s", transition.when.c_str());
    }

    // The layers on top, each with its state, weight and blend parameters
    m_anim.layers.resize(m_anim.shownLayers.size());
    for (size_t l = 0; l < m_anim.layers.size(); ++l) {
        const AnimFileLayer& layer = m_anim.shownLayers[l];
        AnimView::Layer& play = m_anim.layers[l];
        const int index = static_cast<int>(l);
        size_t at = indexOf(play.stateName, index);
        if (at == states.size()) { // its entry state
            play.preview = {};
            for (at = 0; at < states.size() && states[at].layer != index;) ++at;
            if (at == states.size()) { // none
                play.preview.state = at;
                continue;
            }
            play.preview.state = play.preview.from = at;
            play.stateName = states[at].name;
        } else if (at != play.preview.state) {
            play.preview.state = play.preview.from = at;
            play.preview.fade = 1.0f; // the file changed
        }
        ImGui::PushID(1000 + index);
        ImGui::SeparatorText(trf("Layer %s", layer.name.c_str()).c_str());
        form::label(tr("State"));
        if (ImGui::BeginCombo("##preview", play.stateName.c_str())) {
            for (size_t s = 0; s < states.size(); ++s)
                if (states[s].layer == index && ImGui::Selectable(states[s].name.c_str(), s == play.preview.state)) {
                    if (s == play.preview.state) play.preview.phase = 0.0f; // once more from its start
                    play.preview.go(states, s);
                    play.stateName = states[s].name;
                    m_anim.playing = true;
                }
            ImGui::EndCombo();
        }
        if (follows) {
            size_t to = 0;
            if (animTaken(states, play.preview.state, play.preview.phase, m_anim.params, m_anim.triggers, &to) >= 0) {
                play.preview.go(states, to);
                play.stateName = states[play.preview.state].name;
            }
        }
        const AnimFileState& now = states[play.preview.state];
        play.weight = layer.weight;
        if (!layer.weightParam.empty()) {
            float& value = m_anim.params.try_emplace(layer.weightParam, 1.0f).first->second;
            form::label(layer.weightParam.c_str());
            ImGui::SliderFloat("##weight", &value, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", tr("The layer's weight"));
            play.weight = std::clamp(value, 0.0f, 1.0f);
        }
        for (int axis = 0; axis < 2; ++axis) {
            const std::string& name = axis ? now.blendParam2 : now.blendParam;
            if (name.empty() || now.points.empty()) continue;
            float lo = 1e30f, hi = -1e30f;
            for (const AnimFilePoint& p : now.points) lo = std::min(lo, axis ? p.at2 : p.at), hi = std::max(hi, axis ? p.at2 : p.at);
            if (hi - lo < 1e-6f) lo -= 1.0f, hi += 1.0f;
            form::label(name.c_str());
            ImGui::PushID(axis);
            ImGui::SliderFloat("##param", &m_anim.params[name], lo, hi, "%.2f");
            ImGui::PopID();
        }
        play.preview.advance(states, model.clips, m_anim.params, m_anim.playing ? ImGui::GetIO().DeltaTime * m_anim.speed : 0.0f);
        const auto missingClip = [&](const std::string& clip) {
            if (!clip.empty() && !findClip(model.clips, clip)) ImGui::TextColored(mkkit::warning(), "%s: %s", clip.c_str(), tr("This model has no such clip"));
        };
        for (const AnimFilePoint& p : now.points) missingClip(p.clip);
        missingClip(layer.additiveFrom);
        for (const auto& [joint, value] : layer.mask)
            if (jointNamed(model.skeleton, joint, -1) < 0) ImGui::TextColored(mkkit::warning(), "%s: %s", joint.c_str(), tr("This model has no such joint"));
        ImGui::PopID();
    }
    m_anim.triggers.clear(); // every layer has seen them
}

void App::drawAnimation() {
    m_anim.holding = false;
    if (!m_showAnim) {
        m_anim.entity = 0;
        return;
    }
    const float dpi = form::dpi();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    // At first in the lower left: tall enough for the timeline and a section, and clear of the character in the middle of the view
    ImGui::SetNextWindowSize(ImVec2(560.0f * dpi, std::min(500.0f * dpi, screen->WorkSize.y * 0.6f)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->WorkPos.x + 8.0f * dpi, screen->WorkPos.y + screen->WorkSize.y - 40.0f * dpi), ImGuiCond_FirstUseEver, ImVec2(0.0f, 1.0f));
    if (!ImGui::Begin((std::string(tr("Animation")) + "###Animation").c_str(), &m_showAnim, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    const Entity* e = m_selected ? m_scene.find(m_selected) : nullptr;
    const ModelEntry* model = e && !e->model.empty() ? &m_assets.model(e->model) : nullptr;
    if (!model || !model->ok || !model->skinned() || model->clips.empty()) {
        m_anim.entity = 0;
        ImGui::TextDisabled("%s", tr("Select an object whose model has animations"));
        if (model && model->ok && model->skinned()) drawAnimBones(e->model, *model); // why its files give it none
        ImGui::End();
        return;
    }
    if (m_anim.entity != e->id || !findClip(model->clips, m_anim.clip)) { // another character: its own clip first
        const std::string own = e->field("anim");
        const AnimationClip* clip = findClip(model->clips, own.substr(0, own.find(' ')));
        if (m_anim.entity != e->id) m_anim.attachShown.clear(), m_anim.pinned = false;
        m_anim.entity = e->id;
        m_anim.clip = (clip ? clip : &model->clips.front())->name;
        m_anim.time = 0.0f;
        m_anim.event = -1;
        m_anim.set.clear(); // and its own state file
    }
    if (ImGui::RadioButton(tr("Clips"), !m_anim.states)) m_anim.states = false;
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("State preview"), m_anim.states)) m_anim.states = m_anim.playing = true;
    ImGui::SameLine();
    ImGui::Checkbox(tr("Joints"), &m_anim.joints);
    // The timeline or the states first; the sections that are set up once come below
    const auto sections = [&] {
        ImGui::Spacing();
        drawAnimBones(e->model, *model);
        drawAnimHold(*model);
        drawAnimEffects(e->model);
    };
    if (m_anim.states) {
        drawAnimStates(*model);
        sections();
        drawEffectMarks(*e, *model);
        if (m_anim.holding) drawAttachMarks(*e, *model);
        if (m_anim.joints || !m_anim.holdJoint.empty()) drawAnimJoints(*e, *model);
        ImGui::End();
        return;
    }
    const AnimationClip& clip = *findClip(model->clips, m_anim.clip);
    const f32 length = std::max(clip.duration, 1.0f / kClipFrameRate);

    ImGui::SetNextItemWidth(200.0f * dpi);
    if (ImGui::BeginCombo("##clip", m_anim.clip.c_str())) {
        for (const AnimationClip& c : model->clips)
            if (ImGui::Selectable(c.name.c_str(), c.name == m_anim.clip)) m_anim.clip = c.name, m_anim.time = 0.0f, m_anim.event = -1;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button(m_anim.playing ? tr("Pause") : tr("Play"))) {
        m_anim.playing = !m_anim.playing;
        if (m_anim.playing && m_anim.time >= clip.duration) m_anim.time = 0.0f;
    }
    const f32 frameSeconds = 1.0f / kClipFrameRate;
    ImGui::SameLine();
    if (ImGui::Button("<")) m_anim.playing = false, m_anim.time = std::max(0.0f, (std::round(m_anim.time / frameSeconds) - 1.0f) * frameSeconds);
    ImGui::SetItemTooltip("%s", tr("One frame back"));
    ImGui::SameLine();
    if (ImGui::Button(">")) m_anim.playing = false, m_anim.time = std::min(clip.duration, (std::round(m_anim.time / frameSeconds) + 1.0f) * frameSeconds);
    ImGui::SetItemTooltip("%s", tr("One frame on"));
    ImGui::SameLine();
    ImGui::Checkbox(tr("Loop"), &m_anim.loop);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f * dpi);
    ImGui::DragFloat("##speed", &m_anim.speed, 0.01f, 0.05f, 4.0f, "x%.2f");
    ImGui::SetItemTooltip("%s", tr("Playback speed"));

    if (m_anim.playing) {
        m_anim.time += ImGui::GetIO().DeltaTime * m_anim.speed;
        if (m_anim.time > clip.duration) {
            if (m_anim.loop) m_anim.time = std::fmod(m_anim.time, length);
            else m_anim.time = clip.duration, m_anim.playing = false;
        }
    }
    ImGui::Text(tr("%.2f of %.2f s, frame %d of %d"), static_cast<double>(m_anim.time), static_cast<double>(clip.duration),
                static_cast<int>(std::round(m_anim.time / frameSeconds)), static_cast<int>(clip.frames) - 1);

    const float left = ImGui::GetCursorScreenPos().x + 8.0f * dpi, width = std::max(ImGui::GetContentRegionAvail().x - 16.0f * dpi, 40.0f);
    const mkkit::TimeArea area(left, width, length);
    const float top = ImGui::GetCursorScreenPos().y, ruler = 22.0f * dpi, track = 28.0f * dpi;
    if (area.ruler("##ruler", top, ruler, top + ruler + track, tr("Drag to look at a moment"))) {
        m_anim.playing = false;
        m_anim.time = std::clamp(area.mouseTime(), 0.0f, clip.duration);
    }

    // The states that play this clip, of every animation file
    loadAnimFiles();
    struct Use {
        size_t file, state;
        std::string label;
    };
    std::vector<Use> uses;
    std::vector<std::vector<AnimFileState>> parsed;
    for (size_t f = 0; f < m_animFiles.size(); ++f) {
        std::vector<AnimFileLayer> layers;
        parsed.push_back(animStates(m_animFiles[f].text, &layers));
        const std::string set = utf8Of(pathOf(m_animFiles[f].path).stem());
        for (size_t s = 0; s < parsed[f].size(); ++s)
            if (parsed[f][s].uses(m_anim.clip)) uses.push_back({f, s, set + ": " + (parsed[f][s].layer < 0 ? "" : layers[static_cast<size_t>(parsed[f][s].layer)].name + " / ") + parsed[f][s].name});
    }
    const Use* use = nullptr;
    for (const Use& u : uses)
        if (u.label == m_anim.state) use = &u;
    if (!use && !uses.empty()) use = &uses.front(), m_anim.state = use->label, m_anim.event = -1;

    const ImVec2 row(left, top + ruler);
    m_anim.clipEvents = use ? parsed[use->file][use->state].events : std::vector<AnimFileEvent>{};
    const bool editable = use && !m_coedit.joined();
    std::string changed; // the file's new text, written after the track is drawn
    if (use) {
        const AnimFile& file = m_animFiles[use->file];
        const std::vector<AnimFileEvent>& events = parsed[use->file][use->state].events;
        const EventEdit edit = eventTrack(events, length, left, row.y, width, length, editable, m_anim.time, clip.duration, m_anim.playing, m_anim.event, m_anim.name);
        if (edit.kind == EventEdit::Add) {
            changed = animAddEvent(file.text, use->state, edit.place, animEventName(m_anim.name) ? m_anim.name : "Footstep");
            m_anim.event = static_cast<int>(events.size());
        } else if (edit.kind == EventEdit::Move) {
            changed = animSetEvent(file.text, use->state, static_cast<size_t>(edit.index), edit.place, events[static_cast<size_t>(edit.index)].name);
        }
    } else {
        ImGui::GetWindowDrawList()->AddRectFilled(row, ImVec2(left + width, row.y + track), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    }
    area.playhead(m_anim.time, top, row.y + track, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, row.y + track + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0, 0));

    if (uses.empty()) {
        ImGui::TextWrapped("%s", tr("No animation state plays this clip. Events are written in assets/animation/<set>.anim."));
    } else {
        form::label(tr("State"));
        if (ImGui::BeginCombo("##state", m_anim.state.c_str())) {
            for (const Use& u : uses)
                if (ImGui::Selectable(u.label.c_str(), u.label == m_anim.state)) m_anim.state = u.label, m_anim.event = -1;
            ImGui::EndCombo();
        }
        const AnimFile& file = m_animFiles[use->file];
        const std::vector<AnimFileEvent>& events = parsed[use->file][use->state].events;
        const bool picked = m_anim.event >= 0 && m_anim.event < static_cast<int>(events.size());
        form::label(tr("Event"));
        ImGui::BeginDisabled(!editable);
        ImGui::InputTextWithHint("##name", tr("the feedback reaction it plays"), m_anim.name, sizeof(m_anim.name));
        if (ImGui::IsItemDeactivatedAfterEdit() && picked && animEventName(m_anim.name))
            changed = animSetEvent(file.text, use->state, static_cast<size_t>(m_anim.event), events[static_cast<size_t>(m_anim.event)].at, m_anim.name);
        if (ImGui::Button(tr("Add here"))) {
            changed = animAddEvent(file.text, use->state, m_anim.time / length, animEventName(m_anim.name) ? m_anim.name : "Footstep");
            m_anim.event = static_cast<int>(events.size());
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!picked);
        if (ImGui::Button(tr("Remove"))) {
            changed = animRemoveEvent(file.text, use->state, static_cast<size_t>(m_anim.event));
            m_anim.event = -1;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_animUndo.empty());
        if (ImGui::Button(tr("Undo file change")) && writeAnimFile(m_animUndo.back().path, m_animUndo.back().text)) {
            m_animUndo.pop_back();
            m_anim.event = -1;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (!changed.empty() && changed != file.text) {
            const AnimFile before = file;
            if (writeAnimFile(before.path, changed)) m_animUndo.push_back(before);
        }
    }
    sections();
    drawEffectMarks(*e, *model);
    if (m_anim.holding) drawAttachMarks(*e, *model);
    if (m_anim.joints || !m_anim.holdJoint.empty()) drawAnimJoints(*e, *model);
    ImGui::End();
}

// ---------------------------------------------------------------- Cutscenes

void App::loadCutscene() {
    if (m_time < m_cutAt) return;
    m_cutAt = m_time + 1.0;
    const std::filesystem::path assets = pathOf(m_project) / "assets";
    m_cutNames.clear();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(assets / "cutscenes", ec))
        if (entry.path().extension() == ".cutscene") m_cutNames.push_back(utf8Of(entry.path().stem()));
    std::sort(m_cutNames.begin(), m_cutNames.end());
    if (m_cutNames.empty()) {
        m_cut.name.clear(), m_cut.path.clear(), m_cut.text.clear();
        return;
    }
    if (std::find(m_cutNames.begin(), m_cutNames.end(), m_cut.name) == m_cutNames.end()) m_cut.name = m_cutNames.front(), m_cut.event = -1, m_cut.time = 0.0f;
    m_cut.path = utf8Of(assets / "cutscenes" / pathOf(m_cut.name + ".cutscene"));
    if (!readText(m_cut.path, m_cut.text)) m_cut.text.clear();
    const std::string model = cutsceneValue(m_cut.text, "file");
    const std::string file = model.empty() ? std::string() : utf8Of(assets / pathOf(model));
    std::error_code timeError;
    const std::filesystem::file_time_type time = file.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(pathOf(file), timeError);
    if (file == m_cut.model && time == m_cut.modelTime) return;
    if (file != m_cut.model) m_cut.key = -1;
    m_cut.model = file;
    m_cut.modelTime = time;
    m_cut.clips.clear();
    m_cut.error.clear();
    if (!file.empty()) loadCameraClips(file, m_cut.clips, m_cut.error);
    m_cut.cameraText.clear();
    m_cut.keyed = !file.empty() && readText(file, m_cut.cameraText) && readCameraPath(m_cut.cameraText, m_cut.camera);
}

void App::drawNewCutscene() {
    if (ImGui::Button(tr("New cutscene"))) {
        m_newCut = NewCutscene{};
        const std::filesystem::path assets = pathOf(m_project) / "assets";
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(assets, ec), end; !ec && it != end; it.increment(ec)) {
            const std::filesystem::path extension = it->path().extension();
            if (extension != ".glb" && extension != ".gltf" && extension != ".vrm") continue;
            const std::string file = utf8Of(it->path().lexically_relative(assets).generic_u8string());
            if (file.find(' ') == std::string::npos) m_newCut.files.push_back(file); // a cutscene file's values have no spaces
        }
        // Camera files are kept in models/cutscenes: those come first
        std::sort(m_newCut.files.begin(), m_newCut.files.end(), [](const std::string& a, const std::string& b) {
            const bool first = a.rfind("models/cutscenes/", 0) == 0, second = b.rfind("models/cutscenes/", 0) == 0;
            return first != second ? first : a < b;
        });
        ImGui::OpenPopup("##newCutscene");
    }
    if (!ImGui::BeginPopup("##newCutscene")) return;
    const float dpi = form::dpi();
    ImGui::SetNextItemWidth(260.0f * dpi);
    ImGui::InputTextWithHint("##name", tr("cutscene name"), m_newCut.name, sizeof(m_newCut.name));
    ImGui::SetNextItemWidth(260.0f * dpi);
    if (ImGui::BeginCombo("##file", m_newCut.keyed ? tr("Key the camera here") : m_newCut.file.empty() ? tr("Camera file (glTF)") : m_newCut.file.c_str())) {
        if (ImGui::Selectable(tr("Key the camera here"), m_newCut.keyed))
            m_newCut.keyed = true, m_newCut.file.clear(), m_newCut.clip.clear(), m_newCut.clips.clear(), m_newCut.error.clear();
        for (const std::string& file : m_newCut.files)
            if (ImGui::Selectable(file.c_str(), file == m_newCut.file)) {
                m_newCut.keyed = false, m_newCut.file = file, m_newCut.clip.clear(), m_newCut.clips.clear(), m_newCut.error.clear();
                if (loadCameraClips(utf8Of(pathOf(m_project) / "assets" / pathOf(file)), m_newCut.clips, m_newCut.error) && !m_newCut.clips.empty())
                    m_newCut.clip = m_newCut.clips.front().name;
            }
        ImGui::EndCombo();
    }
    if (m_newCut.clips.size() > 1) {
        ImGui::SetNextItemWidth(260.0f * dpi);
        if (ImGui::BeginCombo("##clip", m_newCut.clip.c_str())) {
            for (const CameraClip& c : m_newCut.clips)
                if (ImGui::Selectable(c.name.c_str(), c.name == m_newCut.clip)) m_newCut.clip = c.name;
            ImGui::EndCombo();
        }
    }
    if (!m_newCut.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", m_newCut.error.c_str());

    const std::string name = m_newCut.name;
    const std::filesystem::path path = pathOf(m_project) / "assets" / "cutscenes" / pathOf(name + ".cutscene");
    std::error_code ec;
    const bool badName = name.find_first_of(" /\\:*?\"<>|") != std::string::npos || (!name.empty() && name.front() == '.');
    const bool taken = !name.empty() && std::filesystem::exists(path, ec);
    if (badName) ImGui::TextColored(mkkit::warning(), "%s", tr("A name has no spaces, slashes or other signs a file name can't have"));
    else if (taken) ImGui::TextColored(mkkit::warning(), "%s", tr("A cutscene of this name exists"));
    const std::string keyedFile = "models/cutscenes/" + name + ".gltf";
    const std::filesystem::path keyedPath = pathOf(m_project) / "assets" / pathOf(keyedFile);
    const bool fileTaken = m_newCut.keyed && !name.empty() && !badName && std::filesystem::exists(keyedPath, ec);
    if (fileTaken) ImGui::TextColored(mkkit::warning(), "%s", tr("A camera file of this name exists"));
    ImGui::BeginDisabled(name.empty() || badName || taken || fileTaken || (!m_newCut.keyed && m_newCut.clips.empty()));
    if (ImGui::Button(tr("Create"))) {
        std::filesystem::create_directories(path.parent_path(), ec);
        const std::string clip = m_newCut.clip.find(' ') == std::string::npos ? m_newCut.clip : std::string();
        bool camera = true;
        if (m_newCut.keyed) { // the first key is the view as it is
            CameraPath keys;
            keys.fovDegrees = m_fov;
            setPathKey(keys, viewKey(0.0f));
            std::filesystem::create_directories(keyedPath.parent_path(), ec);
            camera = writeAnimFile(utf8Of(keyedPath), cameraPathGltf(keys));
        }
        if (camera && writeAnimFile(utf8Of(path), cutsceneNew(m_newCut.keyed ? keyedFile : m_newCut.file, clip))) {
            m_cut.name = name, m_cut.time = 0.0f, m_cut.event = -1, m_cut.playing = false, m_cutAt = 0.0;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

PathKey App::viewKey(f32 time) const {
    if (m_cutWas) return {time, m_cutKey.position, m_cutKey.rotation}; // with its roll
    // Turned about y by the yaw, after about x by the pitch: looks along cameraForward()
    const f32 sy = std::sin(m_yaw * 0.5f), cy = std::cos(m_yaw * 0.5f), sp = std::sin(m_pitch * 0.5f), cp = std::cos(m_pitch * 0.5f);
    return {time, cameraEye(), {cy * sp, sy * cp, -sy * sp, cy * cp}};
}

void App::drawCameraKeys(f32 left, f32 width, f32 span, bool editable) {
    const float dpi = form::dpi(), track = 22.0f * dpi;
    const mkkit::TimeArea area(left, width, span);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const float top = ImGui::GetCursorScreenPos().y;
    draw.AddRectFilled(ImVec2(left, top), ImVec2(left + width, top + track), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    CameraPath camera = m_cut.camera;
    bool changed = false;
    ImGui::PushID("keys");
    for (int i = 0; i < static_cast<int>(camera.keys.size()); ++i) {
        const PathKey& key = m_cut.camera.keys[static_cast<size_t>(i)];
        const float x = area.xOf(key.time), half = 7.0f * dpi;
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(x - half, top));
        ImGui::InvisibleButton("##key", ImVec2(half * 2.0f, track));
        if (ImGui::IsItemActivated()) m_cut.key = i, m_cut.playing = false, m_cut.time = key.time, m_cut.look = true;
        const bool moved = std::fabs(ImGui::GetIO().MousePos.x - ImGui::GetIO().MouseClickedPos[0].x) > 3.0f * dpi;
        if (editable && ImGui::IsItemActive() && moved) // shown where the mouse is; written when it is let go
            draw.AddLine(ImVec2(ImGui::GetIO().MousePos.x, top), ImVec2(ImGui::GetIO().MousePos.x, top + track), ImGui::GetColorU32(ImGuiCol_Text));
        if (editable && ImGui::IsItemDeactivated() && moved) {
            PathKey to = key;
            to.time = pathFrameTime(area.mouseTime());
            camera.keys.erase(camera.keys.begin() + i);
            m_cut.key = setPathKey(camera, to), m_cut.time = to.time, changed = true;
        }
        mkkit::keyMark(draw, ImVec2(x, top + track * 0.5f), half, ImGui::GetColorU32(mkkit::accent()),
                       m_cut.key == i || ImGui::IsItemHovered() ? ImGui::GetColorU32(ImGuiCol_Text) : 0);
        ImGui::PopID();
        if (changed) break;
    }
    ImGui::PopID();
    area.playhead(m_cut.time, top, top + track, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, top + track + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0, 0));

    ImGui::BeginDisabled(!editable || m_view2d);
    if (ImGui::Button(tr("Key from view"))) m_cut.key = setPathKey(camera, viewKey(m_cut.time)), changed = true;
    ImGui::SetItemTooltip("%s", tr("Fly the view where the camera should be, pick the time on the ruler, then add the key"));
    ImGui::SameLine();
    ImGui::BeginDisabled(camera.keys.size() < 2 || m_cut.key < 0 || m_cut.key >= static_cast<int>(camera.keys.size()));
    if (ImGui::Button(tr("Remove key"))) camera.keys.erase(camera.keys.begin() + m_cut.key), m_cut.key = -1, changed = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Checkbox(tr("Smooth"), &camera.smooth)) changed = true;
    static f32 held = 0.0f; // written when the drag is done
    static bool holding = false;
    f32 fov = holding ? held : camera.fovDegrees;
    form::label(tr("Field of view"));
    if (ImGui::DragFloat("##fov", &fov, 0.2f, 5.0f, 150.0f, "%.0f")) held = fov, holding = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) camera.fovDegrees = std::clamp(fov, 5.0f, 150.0f), changed = true;
    if (ImGui::IsItemDeactivated()) holding = false;
    ImGui::EndDisabled();

    if (!changed || camera.keys.empty()) return;
    const std::string text = cameraPathGltf(camera);
    if (text == m_cut.cameraText) return;
    const AnimFile before{m_cut.model, m_cut.cameraText};
    if (writeAnimFile(before.path, text)) m_cutUndo.push_back(before), m_cutAt = 0.0, m_cut.model.clear(); // read again
}

void App::drawCutscene() {
    m_cutWas = m_cutLook;
    m_cutLook = false;
    if (!m_showCutscene) return;
    const float dpi = form::dpi();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(600.0f * dpi, 420.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->GetCenter().x, screen->WorkPos.y + screen->WorkSize.y - 40.0f * dpi), ImGuiCond_FirstUseEver, ImVec2(0.5f, 1.0f));
    if (!ImGui::Begin((std::string(tr("Cutscene")) + "###Cutscene").c_str(), &m_showCutscene, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    loadCutscene();
    if (m_cut.name.empty()) {
        ImGui::TextWrapped("%s", tr("This project has no cutscenes. One plays a camera move, keyed here or animated in a glTF file."));
        ImGui::BeginDisabled(m_coedit.joined());
        drawNewCutscene();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(200.0f * dpi);
    if (ImGui::BeginCombo("##cutscene", m_cut.name.c_str())) {
        for (const std::string& name : m_cutNames)
            if (ImGui::Selectable(name.c_str(), name == m_cut.name)) m_cut.name = name, m_cut.time = 0.0f, m_cut.event = -1, m_cut.playing = false, m_cutAt = 0.0;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_coedit.joined());
    drawNewCutscene();
    ImGui::EndDisabled();
    loadCutscene(); // at once after another one is picked
    const std::string wanted = cutsceneValue(m_cut.text, "clip");
    const CameraClip* clip = nullptr;
    for (const CameraClip& c : m_cut.clips)
        if (c.name == wanted) clip = &c;
    if (!clip && wanted.empty() && !m_cut.clips.empty()) clip = &m_cut.clips.front();
    const AnimFileState events = cutsceneFile(m_cut.text);
    // The time covers the camera move and every event, also one set after the camera has stopped
    f32 length = clip ? clip->duration : 0.0f;
    for (const AnimFileEvent& e : events.events) length = std::max(length, e.at);
    length = std::max(length, 1.0f);
    const bool keyed = m_cut.keyed && !m_view2d;
    const f32 span = keyed ? length + 3.0f : length; // room to put the next key after the last one

    ImGui::SameLine();
    if (ImGui::Button(m_cut.playing ? tr("Pause") : tr("Play"))) {
        m_cut.playing = !m_cut.playing;
        if (m_cut.playing && m_cut.time >= length) m_cut.time = 0.0f;
    }
    ImGui::SameLine();
    ImGui::Checkbox(tr("Look through the camera"), &m_cut.look);
    if (!ImGui::GetIO().WantCaptureMouse && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
        m_cut.look = false; // flying off: the own camera again
    if (m_cut.playing) {
        m_cut.time += ImGui::GetIO().DeltaTime;
        if (m_cut.time >= length) m_cut.time = length, m_cut.playing = false;
    }
    ImGui::Text(tr("%.2f of %.2f s"), static_cast<double>(m_cut.time), static_cast<double>(length));
    if (!m_cut.error.empty()) ImGui::TextColored(mkkit::warning(), "%s: %s", cutsceneValue(m_cut.text, "file").c_str(), m_cut.error.c_str());
    else if (!clip) ImGui::TextColored(mkkit::warning(), "%s", tr("The camera file or its animation is missing"));

    const float left = ImGui::GetCursorScreenPos().x + 8.0f * dpi, width = std::max(ImGui::GetContentRegionAvail().x - 16.0f * dpi, 40.0f);
    const mkkit::TimeArea area(left, width, span);
    const float top = ImGui::GetCursorScreenPos().y, ruler = 22.0f * dpi, track = 28.0f * dpi;
    if (area.ruler("##ruler", top, ruler, top + ruler + track, tr("Drag to look at a moment"))) {
        m_cut.playing = false;
        m_cut.time = std::clamp(area.mouseTime(), 0.0f, span);
    }
    const bool editable = !m_coedit.joined();
    std::string changed;
    const EventEdit edit = eventTrack(events.events, 1.0f, left, top + ruler, width, span, editable, m_cut.time, span, m_cut.playing, m_cut.event, m_cut.event_name);
    const char* name = animEventName(m_cut.event_name) ? m_cut.event_name : "Whoosh";
    if (edit.kind == EventEdit::Add) {
        changed = cutsceneAddEvent(m_cut.text, edit.place * span, name);
        m_cut.event = static_cast<int>(events.events.size());
    } else if (edit.kind == EventEdit::Move) {
        changed = cutsceneSetEvent(m_cut.text, static_cast<size_t>(edit.index), edit.place * span, events.events[static_cast<size_t>(edit.index)].name);
    }
    area.playhead(m_cut.time, top, top + ruler + track, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, top + ruler + track + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0, 0));
    if (keyed) drawCameraKeys(left, width, span, editable);

    const bool picked = m_cut.event >= 0 && m_cut.event < static_cast<int>(events.events.size());
    ImGui::BeginDisabled(!editable);
    form::label(tr("Event"));
    ImGui::InputTextWithHint("##name", tr("the feedback reaction it plays"), m_cut.event_name, sizeof(m_cut.event_name));
    if (ImGui::IsItemDeactivatedAfterEdit() && picked && animEventName(m_cut.event_name))
        changed = cutsceneSetEvent(m_cut.text, static_cast<size_t>(m_cut.event), events.events[static_cast<size_t>(m_cut.event)].at, m_cut.event_name);
    if (ImGui::Button(tr("Add here"))) {
        changed = cutsceneAddEvent(m_cut.text, m_cut.time, animEventName(m_cut.event_name) ? m_cut.event_name : "Whoosh");
        m_cut.event = static_cast<int>(events.events.size());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!picked);
    if (ImGui::Button(tr("Remove"))) changed = cutsceneRemoveEvent(m_cut.text, static_cast<size_t>(m_cut.event)), m_cut.event = -1;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_cutUndo.empty());
    if (ImGui::Button(tr("Undo cutscene change")) && writeAnimFile(m_cutUndo.back().path, m_cutUndo.back().text)) {
        m_cutUndo.pop_back();
        m_cut.event = -1, m_cut.key = -1, m_cutAt = 0.0, m_cut.model.clear();
    }
    ImGui::EndDisabled();

    form::label(tr("Clip"));
    if (ImGui::BeginCombo("##clip", clip ? clip->name.c_str() : wanted.c_str())) {
        for (const CameraClip& c : m_cut.clips)
            if (ImGui::Selectable(c.name.c_str(), &c == clip)) changed = cutsceneSet(m_cut.text, "clip", c.name);
        ImGui::EndCombo();
    }
    // Written when the drag or the typing is done
    const auto seconds = [&](const char* label, const char* id, const char* key, float fallback) {
        const std::string said = cutsceneValue(m_cut.text, key);
        static float held = 0.0f;
        static ImGuiID holding = 0;
        float value = said.empty() ? fallback : static_cast<float>(std::atof(said.c_str()));
        form::label(label);
        if (holding == ImGui::GetID(id)) value = held;
        if (ImGui::DragFloat(id, &value, 0.01f, 0.0f, 10.0f, "%.2f s")) held = value, holding = ImGui::GetItemID();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            char text[32];
            std::snprintf(text, sizeof(text), "%g", static_cast<double>(std::clamp(value, 0.0f, 600.0f)));
            changed = cutsceneSet(m_cut.text, key, text);
        }
        if (ImGui::IsItemDeactivated()) holding = 0;
    };
    seconds(tr("Blend in"), "##blendIn", "blendIn", 0.0f);
    seconds(tr("Blend out"), "##blendOut", "blendOut", 0.8f);
    ImGui::EndDisabled();
    if (!changed.empty() && changed != m_cut.text) {
        const AnimFile before{m_cut.path, m_cut.text};
        if (writeAnimFile(before.path, changed)) m_cutUndo.push_back(before), m_cutAt = 0.0;
    }

    if (m_cut.look && clip && !m_view2d) m_cutLook = true, m_cutKey = sampleCamera(*clip, m_cut.time);
    ImGui::End();
}

} // namespace mkrender::tool
