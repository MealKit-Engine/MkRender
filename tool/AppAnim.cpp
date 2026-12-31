// MkRender window: the Animation window. The selected character's clips with play and scrub, and the events its animation state files
// (assets/animation/<set>.anim, AnimFile.h) play along a clip.
#include "AnimFile.h"
#include "AppShared.h"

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

void App::drawAnimation() {
    if (!m_showAnim) {
        m_anim.entity = 0;
        return;
    }
    const float dpi = form::dpi();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(560.0f * dpi, 300.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->GetCenter().x, screen->WorkPos.y + screen->WorkSize.y - 40.0f * dpi), ImGuiCond_FirstUseEver, ImVec2(0.5f, 1.0f));
    if (!ImGui::Begin((std::string(tr("Animation")) + "###Animation").c_str(), &m_showAnim, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    const Entity* e = m_selected ? m_scene.find(m_selected) : nullptr;
    const ModelEntry* model = e && !e->model.empty() ? &m_assets.model(e->model) : nullptr;
    if (!model || !model->ok || !model->skinned() || model->clips.empty()) {
        m_anim.entity = 0;
        ImGui::TextDisabled("%s", tr("Select an object whose model has animations"));
        ImGui::End();
        return;
    }
    if (m_anim.entity != e->id || !findClip(model->clips, m_anim.clip)) { // another character: its own clip first
        const std::string own = e->field("anim");
        const AnimationClip* clip = findClip(model->clips, own.substr(0, own.find(' ')));
        m_anim.entity = e->id;
        m_anim.clip = (clip ? clip : &model->clips.front())->name;
        m_anim.time = 0.0f;
        m_anim.event = -1;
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
        parsed.push_back(animStates(m_animFiles[f].text));
        const std::string set = utf8Of(pathOf(m_animFiles[f].path).stem());
        for (size_t s = 0; s < parsed[f].size(); ++s)
            if (parsed[f][s].uses(m_anim.clip)) uses.push_back({f, s, set + ": " + parsed[f][s].name});
    }
    const Use* use = nullptr;
    for (const Use& u : uses)
        if (u.label == m_anim.state) use = &u;
    if (!use && !uses.empty()) use = &uses.front(), m_anim.state = use->label, m_anim.event = -1;

    const ImVec2 row(left, top + ruler);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(row, ImVec2(left + width, row.y + track), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    const bool editable = use && !m_coedit.joined();
    std::string changed; // the file's new text, written after the track is drawn
    if (use) {
        const AnimFile& file = m_animFiles[use->file];
        const std::vector<AnimFileEvent>& events = parsed[use->file][use->state].events;
        ImGui::SetCursorScreenPos(row);
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##track", ImVec2(width, track));
        const float mouseAt = std::clamp((ImGui::GetIO().MousePos.x - left) / width, 0.0f, 1.0f);
        if (editable && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            changed = animAddEvent(file.text, use->state, mouseAt, animEventName(m_anim.name) ? m_anim.name : "Footstep");
            m_anim.event = static_cast<int>(events.size());
        }
        ImGui::SetItemTooltip("%s", tr("Double-click adds an event"));
        for (int i = 0; i < static_cast<int>(events.size()); ++i) {
            const AnimFileEvent& event = events[static_cast<size_t>(i)];
            const float x = area.xOf(event.at * length), half = 7.0f * dpi;
            ImGui::PushID(i);
            const mkkit::TimeArea::Grip grip = area.grip("##event", x - half, x + half, row.y, row.y + track, event.name.c_str());
            if (grip.taken) {
                m_anim.event = i, m_anim.playing = false, m_anim.time = std::min(event.at * length, clip.duration);
                std::snprintf(m_anim.name, sizeof(m_anim.name), "%s", event.name.c_str());
            }
            if (editable && grip.dragging) { // shown where the mouse is; written when it is let go
                m_anim.time = std::clamp(area.mouseTime(), 0.0f, clip.duration);
                draw.AddLine(ImVec2(area.xOf(m_anim.time), row.y), ImVec2(area.xOf(m_anim.time), row.y + track), ImGui::GetColorU32(ImGuiCol_Text));
            }
            if (editable && m_anim.event == i && ImGui::IsItemDeactivated() && std::fabs(ImGui::GetIO().MousePos.x - ImGui::GetIO().MouseClickedPos[0].x) > 3.0f * dpi)
                changed = animSetEvent(file.text, use->state, static_cast<size_t>(i), mouseAt, event.name);
            mkkit::keyMark(draw, ImVec2(x, row.y + track * 0.5f), half, ImGui::GetColorU32(mkkit::accent()),
                           m_anim.event == i || grip.hovered ? ImGui::GetColorU32(ImGuiCol_Text) : 0);
            draw.AddText(ImVec2(x + half + 2.0f * dpi, row.y + (track - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), event.name.c_str());
            ImGui::PopID();
        }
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
        if (ImGui::Button(tr("Undo event change")) && writeAnimFile(m_animUndo.back().path, m_animUndo.back().text)) {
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
    ImGui::End();
}

} // namespace mkrender::tool
