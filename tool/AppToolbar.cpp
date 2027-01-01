// MkRender window: the view's toolbar (gizmo tool, axes, pivot, snap step) and the Play buttons, which start MkEditor when needed.
#include "AppShared.h"

#include <mkcontract/Project.h>

namespace mkrender::tool {
namespace {
constexpr const char* kIconMove = "\xEF\xA3\xA5";    // arrow_move
constexpr const char* kIconRotate = "\xEF\x86\x85";  // arrow_rotate_clockwise
constexpr const char* kIconScale = "\xEF\x99\xAC";   // resize
constexpr const char* kIconWorld = "\xEF\x91\x9A";   // globe
constexpr const char* kIconPivot = "\xEF\x9E\x81";   // target
constexpr const char* kIconStop = "\xEF\x9C\xAA";    // stop
constexpr f64 kEditorStartWait = 180.0, kGameCodeWait = 90.0; // seconds
} // namespace

// Beside the view mode pill, on the same dark glass
void App::drawViewTools() {
    const f32 side = ImGui::GetFrameHeight();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    ImGui::SameLine();
    ImGui::BeginGroup();
    const auto tool = [&](const char* icon, const char* command, const char* name, bool active) {
        if (iconButton(icon, name, nullptr, active)) m_shell.commands.run(command);
        ImGui::SameLine(0.0f, 2.0f);
    };
    tool(kIconMove, "Move", tr("Move"), m_gizmo == Gizmo::Translate);
    tool(kIconRotate, "Rotate", tr("Rotate"), m_gizmo == Gizmo::Rotate);
    tool(kIconScale, "Scale", tr("Scale"), m_gizmo == Gizmo::Scale);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x);
    // World or the object's own axes; what the object turns and scales about
    if (iconButton(m_gizmoLocal ? kIconModel : kIconWorld, m_gizmoLocal ? tr("Local axes") : tr("World axes"), tr("Click to switch"), false))
        m_shell.commands.run("Local axes");
    ImGui::SameLine(0.0f, 2.0f);
    const bool center = m_pivotMode == PivotMode::Center;
    if (iconButton(kIconPivot, center ? tr("Pivot: middle of the selection") : tr("Pivot: object"), tr("Click to switch"), center))
        setPivotMode(center ? PivotMode::Object : PivotMode::Center);
    ImGui::SameLine();
    // The snap step of the tool in hand
    f32* step = m_gizmo == Gizmo::Translate ? &m_snapMove : m_gizmo == Gizmo::Rotate ? &m_snapRotate : &m_snapScale;
    const char* format = m_gizmo == Gizmo::Translate ? "%.2f m" : m_gizmo == Gizmo::Rotate ? "%.0f\xC2\xB0" : "x %.2f";
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
    if (ImGui::DragFloat("##snapstep", step, m_gizmo == Gizmo::Rotate ? 0.5f : 0.01f, 0.01f, m_gizmo == Gizmo::Rotate ? 90.0f : 100.0f, format,
                         ImGuiSliderFlags_AlwaysClamp))
        savePrefs();
    ImGui::SetItemTooltip("%s", tr("Snap step (drag or double-click to change)"));
    ImGui::EndGroup();
    draw->ChannelsSetCurrent(0);
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    draw->AddRectFilled({lo.x - 4.0f, lo.y}, {hi.x + 4.0f, hi.y}, ImGui::GetColorU32(glass()), side * 0.5f);
    draw->ChannelsMerge();
    m_toolsRight = hi.x + 4.0f;
}

// Play and Stop in the middle of the view's top edge (after the tools when the view is narrow), always there
void App::drawPlayButtons() {
    if (m_uiW < 2.0f || m_project.empty()) return;
    const f32 side = ImGui::GetFrameHeight(), gap = 10.0f;
    const bool playing = m_linkFound && m_linkMode == "play", starting = m_playStart >= 0.0;
    const f32 width = side * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextWindowPos({std::max(m_uiX + (m_uiW - width) * 0.5f, m_toolsRight + gap), m_uiY + gap});
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("##play", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled({at.x - 4.0f, at.y}, {at.x + width + 4.0f, at.y + side}, ImGui::GetColorU32(glass()), side * 0.5f);
    ImGui::BeginDisabled(playing || starting);
    if (iconButton(kIconPlay, tr("Play"), m_linkFound ? tr("Plays the saved scene in MkEditor (F5)") : tr("Starts MkEditor on this project, then plays (F5)"), playing))
        playPressed();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!playing && !starting);
    if (iconButton(kIconStop, tr("Stop"), starting ? tr("Don't play when MkEditor is ready") : tr("Stops the play in MkEditor (F5)"))) stopPressed();
    ImGui::EndDisabled();
    if (starting) {
        const char* text = m_linkFound ? tr("MkEditor is loading the game...") : tr("Starting MkEditor...");
        const ImVec2 p{at.x, at.y + side + 6.0f}, size = ImGui::CalcTextSize(text);
        ImGui::GetForegroundDrawList()->AddRectFilled({p.x - 6.0f, p.y - 2.0f}, {p.x + size.x + 6.0f, p.y + size.y + 2.0f}, ImGui::GetColorU32(glass()), 6.0f);
        ImGui::GetForegroundDrawList()->AddText(p, ImGui::GetColorU32(ImGuiCol_Text), text);
    }
    ImGui::End();
}

void App::playPressed() {
    if (m_playStart >= 0.0) return;
    if (m_path.empty()) {
        say(trn("Save the scene into the project first: the editor plays the saved file"));
        return;
    }
    if (m_linkFound) {
        if (m_linkGame) linkPlay(false);
        else say(trn("MkEditor has no game code loaded: build the game there"));
        return;
    }
    mkcontract::ProjectInfo info;
    mkcontract::readProject(m_project, info);
    const std::string engine = mkcontract::projectEngine(info);
    if (engine.empty()) {
        say(trn("Cannot play: the project's engine was not found (the engine line in mealkit.project)"));
        return;
    }
    const std::string exe = mkcontract::engineEditor(engine);
    if (exe.empty()) {
        say(trn("Cannot play: MkEditor is not built in %s (build the engine first)"), engine.c_str());
        return;
    }
    if (dirty() && !save()) return;
    std::string error;
    if (!mkkit::launch({exe, "--project", m_project}, error)) {
        say(trn("Cannot start %s: %s"), "MkEditor", error.c_str());
        return;
    }
    say(trn("Starting MkEditor..."));
    m_playStart = m_time;
    linkPlayWhenReady = true;
    m_linkDead.clear();
}

void App::stopPressed() {
    if (m_playStart >= 0.0) {
        m_playStart = -1.0;
        linkPlayWhenReady = false;
        return;
    }
    linkStop();
}

// From pollLink(): the wait for an editor started by Play ends when it plays, or with the reason it didn't
void App::checkPlayStart() {
    if (m_playStart < 0.0) return;
    if (!linkPlayWhenReady) {
        m_playStart = -1.0;
    } else if (m_time - m_playStart > (m_linkFound ? kGameCodeWait : kEditorStartWait)) {
        say(m_linkFound ? trn("MkEditor has no game code loaded: build the game there") : trn("MkEditor did not answer: see its window"));
        m_playStart = -1.0;
        linkPlayWhenReady = false;
    }
}

} // namespace mkrender::tool
