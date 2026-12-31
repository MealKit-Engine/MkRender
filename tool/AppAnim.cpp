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
    ImGui::SetItemTooltip("%s", tr("Double-click adds an event"));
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
    if (file == m_cut.model) return;
    m_cut.model = file;
    m_cut.clips.clear();
    m_cut.error.clear();
    if (!file.empty()) loadCameraClips(file, m_cut.clips, m_cut.error);
}

void App::drawCutscene() {
    m_cutLook = false;
    if (!m_showCutscene) return;
    const float dpi = form::dpi();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(560.0f * dpi, 330.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->GetCenter().x, screen->WorkPos.y + screen->WorkSize.y - 40.0f * dpi), ImGuiCond_FirstUseEver, ImVec2(0.5f, 1.0f));
    if (!ImGui::Begin((std::string(tr("Cutscene")) + "###Cutscene").c_str(), &m_showCutscene, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    loadCutscene();
    if (m_cut.name.empty()) {
        ImGui::TextWrapped("%s", tr("This project has no cutscenes. One is a file assets/cutscenes/<name>.cutscene that names a glTF with an animated camera."));
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(200.0f * dpi);
    if (ImGui::BeginCombo("##cutscene", m_cut.name.c_str())) {
        for (const std::string& name : m_cutNames)
            if (ImGui::Selectable(name.c_str(), name == m_cut.name)) m_cut.name = name, m_cut.time = 0.0f, m_cut.event = -1, m_cut.playing = false, m_cutAt = 0.0;
        ImGui::EndCombo();
    }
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
    const mkkit::TimeArea area(left, width, length);
    const float top = ImGui::GetCursorScreenPos().y, ruler = 22.0f * dpi, track = 28.0f * dpi;
    if (area.ruler("##ruler", top, ruler, top + ruler + track, tr("Drag to look at a moment"))) {
        m_cut.playing = false;
        m_cut.time = std::clamp(area.mouseTime(), 0.0f, length);
    }
    const bool editable = !m_coedit.joined();
    std::string changed;
    const EventEdit edit = eventTrack(events.events, 1.0f, left, top + ruler, width, length, editable, m_cut.time, length, m_cut.playing, m_cut.event, m_cut.event_name);
    const char* name = animEventName(m_cut.event_name) ? m_cut.event_name : "Whoosh";
    if (edit.kind == EventEdit::Add) {
        changed = cutsceneAddEvent(m_cut.text, edit.place * length, name);
        m_cut.event = static_cast<int>(events.events.size());
    } else if (edit.kind == EventEdit::Move) {
        changed = cutsceneSetEvent(m_cut.text, static_cast<size_t>(edit.index), edit.place * length, events.events[static_cast<size_t>(edit.index)].name);
    }
    area.playhead(m_cut.time, top, top + ruler + track, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x, top + ruler + track + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(0, 0));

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
        m_cut.event = -1, m_cutAt = 0.0;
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
