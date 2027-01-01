// MkRender window: the Animation Graph. The states of an animation state file (AnimFile.h) as boxes and their transitions as arrows with
// the conditions. The Animation window's state preview is what plays: here its parameters are set and its state is shown, and the
// transitions are changed in the file.
#include "AnimFile.h"
#include "AppShared.h"

namespace mkrender::tool {

namespace {

struct Param {
    std::string name;
    float low = 0.0f, high = 1.0f; // of its slider: around the numbers the file compares it with
    bool yesNo = true;             // only ever "name" or "!name"
    bool weight = false;           // a layer's weight: 1 until set, as in the Animation window
};

// Every parameter and trigger the file names, in the file's order
void parametersOf(const std::vector<AnimFileState>& states, const std::vector<AnimFileLayer>& layers, std::vector<Param>& params, std::vector<std::string>& triggers) {
    const auto use = [&](const std::string& name, float value, bool yesNo) {
        if (name.empty()) return static_cast<Param*>(nullptr);
        auto found = std::find_if(params.begin(), params.end(), [&](const Param& p) { return p.name == name; });
        if (found == params.end()) found = params.insert(params.end(), {name});
        found->low = std::min(found->low, value < 0.0f ? value * 1.5f : value);
        found->high = std::max(found->high, value > 1.0f ? value * 1.5f : value);
        found->yesNo = found->yesNo && yesNo;
        return &*found;
    };
    for (const AnimFileState& s : states) {
        for (const AnimFilePoint& p : s.points) {
            use(s.blendParam, p.at, false);
            use(s.blendParam2, p.at2, false);
        }
        for (const AnimFileTransition& t : s.transitions) {
            AnimWhen when;
            if (!animWhen(t.when, when)) continue;
            if (!when.trigger.empty() && std::find(triggers.begin(), triggers.end(), when.trigger) == triggers.end()) triggers.push_back(when.trigger);
            for (const AnimCondition& c : when.all)
                if (c.op != AnimCondition::End) use(c.param, c.bare ? 0.0f : c.value, c.bare);
        }
    }
    for (const AnimFileLayer& l : layers)
        if (Param* p = use(l.weightParam, 0.0f, false)) p->weight = true;
}

// A condition as the graph and the fields show it: without its "if"
std::string shownWhen(const std::string& when) { return when.starts_with("if ") ? when.substr(3) : when; }

// Where the ray from a box's middle towards `to` leaves the box
ImVec2 edgeOf(ImVec2 middle, ImVec2 half, ImVec2 to) {
    const float dx = to.x - middle.x, dy = to.y - middle.y;
    const float kx = std::fabs(dx) > 1e-3f ? half.x / std::fabs(dx) : 1e9f, ky = std::fabs(dy) > 1e-3f ? half.y / std::fabs(dy) : 1e9f;
    const float k = std::min({kx, ky, 1.0f});
    return ImVec2(middle.x + dx * k, middle.y + dy * k);
}

float fromSegment(ImVec2 p, ImVec2 a, ImVec2 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
    const float t = length > 0.0f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p.x - a.x - dx * t, p.y - a.y - dy * t);
}

bool inBox(ImVec2 p, ImVec2 middle, ImVec2 half) { return std::fabs(p.x - middle.x) <= half.x && std::fabs(p.y - middle.y) <= half.y; }

} // namespace

void App::openAnimGraph() {
    m_showAnimGraph = m_showAnim = true;
    m_anim.states = m_anim.follow = m_anim.playing = true;
}

void App::drawAnimGraph() {
    if (!m_showAnimGraph) return;
    const float dpi = form::dpi();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    // Low in the view, over the Animation window, so the character shows above it
    ImGui::SetNextWindowSize(ImVec2(std::min(1000.0f * dpi, screen->WorkSize.x), 420.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->GetCenter().x, screen->WorkPos.y + screen->WorkSize.y - 30.0f * dpi), ImGuiCond_FirstUseEver, ImVec2(0.5f, 1.0f));
    if (!ImGui::Begin((std::string(tr("Animation Graph")) + "###AnimationGraph").c_str(), &m_showAnimGraph, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    loadAnimFiles();
    if (m_animFiles.empty()) {
        ImGui::TextWrapped("%s", tr("This project has no animation states. They are written in assets/animation/<set>.anim."));
        ImGui::End();
        return;
    }
    AnimGraph& graph = m_animGraph;
    const auto setOf = [](const AnimFile& f) { return utf8Of(pathOf(f.path).stem()); };
    const AnimFile* file = &m_animFiles.front();
    for (const AnimFile& f : m_animFiles)
        if (setOf(f) == m_anim.set) file = &f;
    ImGui::SetNextItemWidth(160.0f * dpi);
    if (ImGui::BeginCombo("##set", setOf(*file).c_str())) {
        for (const AnimFile& f : m_animFiles)
            if (ImGui::Selectable(setOf(f).c_str(), &f == file)) file = &f, m_anim.set = setOf(f), m_anim.stateName.clear(), m_anim.layers.clear(), graph.layer = -1, graph.selected.clear();
        ImGui::EndCombo();
    }
    std::vector<AnimFileLayer> layers;
    const std::vector<AnimFileState> states = animStates(file->text, &layers);
    if (graph.layer >= static_cast<int>(layers.size())) graph.layer = -1;

    // Whether the Animation window plays this file on a character right now
    const bool posing = m_showAnim && m_anim.states && m_anim.entity != 0 && m_anim.set == setOf(*file) && !m_anim.shown.empty();
    const auto indexOf = [&](const std::string& name) {
        for (size_t s = 0; s < states.size(); ++s)
            if (states[s].layer == graph.layer && states[s].name == name) return s;
        return states.size();
    };
    const AnimPreview* preview = nullptr;
    if (posing) {
        if (graph.layer < 0) preview = &m_anim.preview;
        else if (static_cast<size_t>(graph.layer) < m_anim.layers.size()) preview = &m_anim.layers[static_cast<size_t>(graph.layer)].preview;
    }
    const size_t active = preview && preview->state < states.size() && states[preview->state].layer == graph.layer ? preview->state : states.size();
    const size_t leaving = active < states.size() && preview->fade < 1.0f && preview->from != active ? preview->from : states.size();

    // The layers, playing, and the view
    if (!layers.empty()) {
        ImGui::SameLine();
        if (ImGui::RadioButton(tr("Base"), graph.layer < 0)) graph.layer = -1, graph.selected.clear();
        for (int l = 0; l < static_cast<int>(layers.size()); ++l) {
            ImGui::SameLine();
            ImGui::PushID(l);
            if (ImGui::RadioButton(layers[static_cast<size_t>(l)].name.c_str(), graph.layer == l)) graph.layer = l, graph.selected.clear();
            ImGui::PopID();
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!posing);
    if (ImGui::Button(m_anim.playing ? tr("Pause") : tr("Play"))) m_anim.playing = !m_anim.playing;
    ImGui::SameLine();
    if (ImGui::Button(tr("Restart"))) m_anim.stateName.clear(), m_anim.layers.clear(), m_anim.triggers.clear(); // the entry states
    ImGui::SetItemTooltip("%s", tr("Back to the entry state"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox(tr("Follow conditions"), &m_anim.follow);
    ImGui::SetItemTooltip("%s", tr("While playing, the preview takes a transition when its condition holds, as the game does"));
    ImGui::SameLine();
    if (ImGui::Button(tr("Arrange"))) graph.places.clear(), graph.pan = {};
    ImGui::SameLine();
    ImGui::BeginDisabled(m_coedit.joined() || m_animUndo.empty());
    if (ImGui::Button(tr("Undo file change")) && writeAnimFile(m_animUndo.back().path, m_animUndo.back().text)) {
        m_animUndo.pop_back();
        ImGui::EndDisabled();
        ImGui::End();
        return; // the files are read again next frame
    }
    ImGui::EndDisabled();
    if (!posing) {
        if (!m_showAnim || !m_anim.states) {
            if (ImGui::Button(tr("Play on the selected character"))) openAnimGraph();
        } else {
            ImGui::TextColored(mkkit::warning(), "%s", tr("Select an object whose model has animations"));
        }
    }

    // ------------------------------------------------------------ parameters
    const float full = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##parameters", ImVec2(190.0f * dpi, full), ImGuiChildFlags_Borders);
    std::vector<Param> params;
    std::vector<std::string> triggers;
    parametersOf(states, layers, params, triggers);
    ImGui::SeparatorText(tr("Parameters"));
    for (const Param& p : params) {
        float& value = m_anim.params.try_emplace(p.name, p.weight ? 1.0f : 0.0f).first->second;
        ImGui::PushID(p.name.c_str());
        if (p.yesNo) {
            bool on = value > 0.5f;
            if (ImGui::Checkbox(p.name.c_str(), &on)) value = on ? 1.0f : 0.0f;
        } else {
            ImGui::TextUnformatted(p.name.c_str());
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderFloat("##value", &value, p.low, p.high, "%.2f"); // Ctrl+click types a value outside it
        }
        ImGui::PopID();
    }
    if (!triggers.empty()) {
        ImGui::SeparatorText(tr("Triggers"));
        ImGui::BeginDisabled(!posing || !m_anim.follow || !m_anim.playing); // one step sees a trigger, so there has to be one
        for (const std::string& trigger : triggers)
            if (ImGui::Button(trigger.c_str(), ImVec2(-1, 0))) m_anim.triggers.push_back(trigger);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();

    // ------------------------------------------------------------ the graph
    const float side = 240.0f * dpi; // always there, so picking a state moves nothing
    ImGui::SameLine();
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x - side - ImGui::GetStyle().ItemSpacing.x, 100.0f), std::max(full, 100.0f));
    ImGui::InvisibleButton("##canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive(), pressed = ImGui::IsItemActivated(), released = ImGui::IsItemDeactivated();
    const ImVec2 mouse = ImGui::GetIO().MousePos;

    struct Box {
        size_t state;
        ImVec2 middle, half;
        std::string clips;
    };
    std::vector<Box> boxes;
    for (size_t s = 0; s < states.size(); ++s) {
        if (states[s].layer != graph.layer) continue;
        std::string clips = states[s].empty ? tr("(empty)") : "";
        for (const AnimFilePoint& p : states[s].points) clips += (clips.empty() ? "" : ", ") + p.clip;
        if (clips.size() > 28) {
            size_t cut = 26;
            while (cut > 0 && (static_cast<unsigned char>(clips[cut]) & 0xC0) == 0x80) --cut; // not inside a letter
            clips = clips.substr(0, cut) + "...";
        }
        const float width = std::max({ImGui::CalcTextSize(states[s].name.c_str()).x, ImGui::CalcTextSize(clips.c_str()).x, 90.0f * dpi}) + 24.0f * dpi;
        boxes.push_back({s, {}, ImVec2(width * 0.5f, ImGui::GetFontSize() + 9.0f * dpi), clips});
    }
    // Places not set yet: around an ellipse, the entry state at the left, so no arrow runs through a box
    const std::string group = setOf(*file) + "/" + std::to_string(graph.layer) + "/";
    for (size_t i = 0; i < boxes.size(); ++i) {
        Box& box = boxes[i];
        const auto [place, added] = graph.places.try_emplace(group + states[box.state].name);
        if (added) {
            const float angle = 3.14159265f * (1.0f + 2.0f * static_cast<float>(i) / static_cast<float>(boxes.size()));
            const float rx = std::max(size.x * 0.5f - box.half.x - 16.0f * dpi, 0.0f), ry = std::max(size.y * 0.5f - box.half.y - 16.0f * dpi, 0.0f);
            const bool alone = boxes.size() == 1;
            place->second = ImVec2((size.x * 0.5f + (alone ? 0.0f : std::cos(angle) * rx)) / dpi, (size.y * 0.5f + (alone ? 0.0f : std::sin(angle) * ry)) / dpi);
        }
        box.middle = ImVec2(corner.x + graph.pan.x + place->second.x * dpi, corner.y + graph.pan.y + place->second.y * dpi);
    }
    const auto boxOf = [&](size_t state) -> const Box* {
        for (const Box& b : boxes)
            if (b.state == state) return &b;
        return nullptr;
    };

    // The change the preview made, marked for a moment
    const std::string now = active < states.size() ? group + states[active].name : std::string();
    if (now != graph.active) {
        if (graph.active.starts_with(group) && !now.empty()) graph.flashFrom = graph.active, graph.flashTo = now, graph.flashAt = m_time;
        graph.active = now;
    }

    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
    draw.AddRectFilled(corner, ImVec2(corner.x + size.x, corner.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    const ImU32 accent = ImGui::GetColorU32(mkkit::accent()), text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled),
                warning = ImGui::GetColorU32(mkkit::warning()), panel = ImGui::GetColorU32(ImGuiCol_PopupBg);
    const float line = ImGui::GetFontSize();
    size_t arrowHit = states.size(); // the state whose arrow is under the mouse
    for (const Box& from : boxes) {
        const AnimFileState& s = states[from.state];
        for (const Box& to : boxes) {
            if (&to == &from) continue;
            // Every transition between these two is one arrow, with a line of text each
            struct Label {
                std::string text;
                ImU32 color;
            };
            std::vector<Label> labels;
            bool passes = false;
            for (size_t t = 0; t < s.transitions.size(); ++t) {
                if (animTarget(states, from.state, s.transitions[t].target) != to.state) continue;
                AnimWhen when;
                const bool read = animWhen(s.transitions[t].when, when);
                // Whether it holds now; a trigger only holds for the step that takes it
                const bool holds = read && from.state == active && when.trigger.empty() &&
                                   std::all_of(when.all.begin(), when.all.end(), [&](const AnimCondition& c) { return animConditionHolds(c, s, preview->phase, m_anim.params); });
                passes = passes || holds;
                const std::string number = s.transitions.size() > 1 ? std::to_string(t + 1) + ". " : std::string();
                labels.push_back({number + shownWhen(s.transitions[t].when), !read ? warning : holds ? accent : from.state == active || graph.selected == s.name ? text : dim});
            }
            if (labels.empty()) continue;
            const AnimFileState& other = states[to.state];
            const bool both = std::any_of(other.transitions.begin(), other.transitions.end(), [&](const AnimFileTransition& t) { return t.target == s.name; });
            const float dx = to.middle.x - from.middle.x, dy = to.middle.y - from.middle.y, length = std::max(std::hypot(dx, dy), 1.0f);
            const ImVec2 along(dx / length, dy / length), out(-along.y, along.x); // the way back's `out` is the other side
            const float shift = both ? 7.0f * dpi : 0.0f;
            const ImVec2 a0(from.middle.x + out.x * shift, from.middle.y + out.y * shift), b0(to.middle.x + out.x * shift, to.middle.y + out.y * shift);
            const ImVec2 a = edgeOf(a0, from.half, b0), b = edgeOf(b0, to.half, a0);
            float width = 0.0f;
            for (const Label& l : labels) width = std::max(width, ImGui::CalcTextSize(l.text.c_str()).x);
            const ImVec2 labelHalf(width * 0.5f + 4.0f * dpi, static_cast<float>(labels.size()) * line * 0.5f + 2.0f * dpi);
            const float aside = std::fabs(out.x) * labelHalf.x + std::fabs(out.y) * labelHalf.y + 3.0f * dpi;
            const ImVec2 at((a.x + b.x) * 0.5f + out.x * aside, (a.y + b.y) * 0.5f + out.y * aside);
            const bool under = hovered && (inBox(mouse, at, labelHalf) || fromSegment(mouse, a, b) < 5.0f * dpi);
            if (under) arrowHit = from.state;
            const float flash = graph.flashFrom == group + s.name && graph.flashTo == group + other.name ? 1.0f - static_cast<float>(m_time - graph.flashAt) : 0.0f;
            const bool marked = passes || flash > 0.0f || graph.selected == s.name || under;
            const ImU32 color = passes || flash > 0.0f ? accent : marked || from.state == active ? text : dim;
            const float thick = (flash > 0.0f ? 2.0f + 3.0f * flash : marked ? 2.0f : 1.2f) * dpi;
            draw.AddLine(a, b, color, thick);
            const float head = 9.0f * dpi;
            draw.AddTriangleFilled(b, ImVec2(b.x - along.x * head + out.x * head * 0.5f, b.y - along.y * head + out.y * head * 0.5f),
                                   ImVec2(b.x - along.x * head - out.x * head * 0.5f, b.y - along.y * head - out.y * head * 0.5f), color);
            draw.AddRectFilled(ImVec2(at.x - labelHalf.x, at.y - labelHalf.y), ImVec2(at.x + labelHalf.x, at.y + labelHalf.y), panel, 3.0f * dpi);
            for (size_t i = 0; i < labels.size(); ++i)
                draw.AddText(ImVec2(at.x - labelHalf.x + 4.0f * dpi, at.y - labelHalf.y + 2.0f * dpi + static_cast<float>(i) * line), labels[i].color, labels[i].text.c_str());
        }
    }
    size_t boxHit = states.size();
    for (const Box& box : boxes) {
        const AnimFileState& s = states[box.state];
        if (hovered && inBox(mouse, box.middle, box.half)) boxHit = box.state;
        const ImVec2 low(box.middle.x - box.half.x, box.middle.y - box.half.y), high(box.middle.x + box.half.x, box.middle.y + box.half.y);
        draw.AddRectFilled(low, high, panel, 6.0f * dpi);
        if (box.state == active) {
            ImVec4 fill = mkkit::accent();
            fill.w = 0.28f;
            draw.AddRectFilled(low, high, ImGui::GetColorU32(fill), 6.0f * dpi);
            const float phase = std::clamp(preview->phase, 0.0f, 1.0f);
            draw.AddRectFilled(ImVec2(low.x + 6.0f * dpi, high.y - 4.0f * dpi), ImVec2(low.x + 6.0f * dpi + (high.x - low.x - 12.0f * dpi) * phase, high.y - 2.0f * dpi), accent);
        }
        const bool entry = &box == &boxes.front();
        const ImU32 edge = box.state == active || box.state == leaving ? accent : graph.selected == s.name ? text : dim;
        draw.AddRect(low, high, edge, 6.0f * dpi, 0, (box.state == active ? 3.0f : graph.selected == s.name ? 2.0f : 1.0f) * dpi);
        draw.AddText(ImVec2(box.middle.x - ImGui::CalcTextSize(s.name.c_str()).x * 0.5f, low.y + 4.0f * dpi), text, s.name.c_str());
        draw.AddText(ImVec2(box.middle.x - ImGui::CalcTextSize(box.clips.c_str()).x * 0.5f, low.y + 4.0f * dpi + line), dim, box.clips.c_str());
        if (entry) { // the state a character starts in
            const float r = 6.0f * dpi;
            draw.AddTriangleFilled(ImVec2(low.x - r * 2.0f, box.middle.y - r), ImVec2(low.x - 2.0f * dpi, box.middle.y), ImVec2(low.x - r * 2.0f, box.middle.y + r), accent);
        }
    }

    // A drag moves a state or the view; with Shift from one state to another it makes a transition
    const bool editable = !m_coedit.joined();
    if (pressed && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        graph.dragged = boxHit < states.size() ? states[boxHit].name : std::string();
        graph.linking = !graph.dragged.empty() && ImGui::GetIO().KeyShift && editable;
        const size_t picked = boxHit < states.size() ? boxHit : arrowHit;
        graph.selected = picked < states.size() ? states[picked].name : std::string();
        graph.newTarget.clear();
        graph.newWhen[0] = 0;
    }
    if (held) {
        const ImVec2 by = ImGui::GetIO().MouseDelta;
        const auto place = graph.places.find(group + graph.dragged);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right) || graph.dragged.empty())
            graph.pan = ImVec2(graph.pan.x + by.x, graph.pan.y + by.y);
        else if (!graph.linking && place != graph.places.end() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
            place->second = ImVec2(place->second.x + by.x / dpi, place->second.y + by.y / dpi);
    }
    if (graph.linking)
        if (const Box* from = boxOf(indexOf(graph.dragged))) draw.AddLine(from->middle, mouse, accent, 2.0f * dpi);
    draw.PopClipRect();
    bool linkMade = false;
    if (released) {
        if (graph.linking && boxHit < states.size() && states[boxHit].name != graph.dragged) {
            graph.linkFrom = graph.dragged, graph.linkTo = states[boxHit].name, linkMade = true;
            graph.newWhen[0] = 0;
        }
        graph.linking = false;
        graph.dragged.clear();
    }
    // Twice on a state: the preview goes there
    if (posing && preview && boxHit < states.size() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        AnimPreview& play = graph.layer < 0 ? m_anim.preview : m_anim.layers[static_cast<size_t>(graph.layer)].preview;
        play.go(m_anim.shown, boxHit);
        (graph.layer < 0 ? m_anim.stateName : m_anim.layers[static_cast<size_t>(graph.layer)].stateName) = states[boxHit].name;
        m_anim.playing = true;
    }
    if (hovered && boxHit < states.size() && !held)
        ImGui::SetTooltip("%s", tr("Drag to move. Shift+drag to another state adds a transition. Double-click plays the state."));

    // ------------------------------------------------------------ changes to the file
    std::string changed;
    if (linkMade) ImGui::OpenPopup("##link");
    if (ImGui::BeginPopup("##link")) {
        ImGui::Text("%s -> %s", graph.linkFrom.c_str(), graph.linkTo.c_str());
        ImGui::SetNextItemWidth(240.0f * dpi);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool entered = ImGui::InputTextWithHint("##when", "speed > 0.5, on push, end", graph.newWhen, sizeof(graph.newWhen), ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string when = animWhenTyped(graph.newWhen);
        ImGui::BeginDisabled(when.empty());
        if ((ImGui::Button(tr("Add transition")) || (entered && !when.empty()))) {
            changed = animAddTransition(file->text, indexOf(graph.linkFrom), graph.linkTo, when);
            graph.selected = graph.linkFrom;
            graph.newWhen[0] = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }

    const size_t picked = graph.selected.empty() ? states.size() : indexOf(graph.selected);
    ImGui::SameLine();
    ImGui::BeginChild("##state", ImVec2(side, full), ImGuiChildFlags_Borders);
    if (picked >= states.size()) {
        ImGui::TextWrapped("%s", tr("Pick a state or an arrow to change its transitions. Shift and drag from one state to another to add one."));
    } else {
        const AnimFileState& s = states[picked];
        ImGui::SeparatorText(s.name.c_str());
        const auto targets = [&](const char* id, const std::string& current, std::string& chosen) {
            ImGui::SetNextItemWidth(-1);
            if (!ImGui::BeginCombo(id, current.c_str())) return false;
            bool any = false;
            for (size_t other = 0; other < states.size(); ++other)
                if (other != picked && states[other].layer == graph.layer && ImGui::Selectable(states[other].name.c_str(), states[other].name == current))
                    chosen = states[other].name, any = true;
            ImGui::EndCombo();
            return any;
        };
        ImGui::BeginDisabled(!editable);
        for (size_t t = 0; t < s.transitions.size(); ++t) {
            const AnimFileTransition& transition = s.transitions[t];
            ImGui::PushID(static_cast<int>(t));
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%d.", static_cast<int>(t) + 1);
            ImGui::SameLine();
            ImGui::BeginDisabled(t == 0);
            if (ImGui::ArrowButton("##up", ImGuiDir_Up)) changed = animMoveTransition(file->text, picked, t, -1);
            ImGui::SetItemTooltip("%s", tr("Checked earlier: the first that holds is taken"));
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(t + 1 == s.transitions.size());
            if (ImGui::ArrowButton("##down", ImGuiDir_Down)) changed = animMoveTransition(file->text, picked, t, 1);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(tr("Remove"))) changed = animRemoveTransition(file->text, picked, t);
            std::string target;
            if (targets("##target", transition.target, target)) changed = animSetTransition(file->text, picked, t, target, transition.when);
            char typed[128];
            std::snprintf(typed, sizeof(typed), "%s", shownWhen(transition.when).c_str());
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##when", typed, sizeof(typed));
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                const std::string when = animWhenTyped(typed);
                if (when.empty()) say(trn("Not written: '%s' is no condition"), typed);
                else changed = animSetTransition(file->text, picked, t, transition.target, when);
            }
            AnimWhen when;
            const size_t to = animTarget(states, picked, transition.target);
            if (to == states.size()) ImGui::TextColored(mkkit::warning(), "%s", tr("No such state: the game leaves this out"));
            else if (to == picked) ImGui::TextColored(mkkit::warning(), "%s", tr("To itself: never taken"));
            else if (!animWhen(transition.when, when)) ImGui::TextColored(mkkit::warning(), "%s", tr("Not a condition: the game leaves this out"));
            ImGui::PopID();
            ImGui::Spacing();
        }
        ImGui::SeparatorText(tr("New transition"));
        targets("##newTarget", graph.newTarget.empty() ? tr("(none)") : graph.newTarget, graph.newTarget);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##newWhen", "speed > 0.5, on push, end", graph.newWhen, sizeof(graph.newWhen));
        const std::string when = animWhenTyped(graph.newWhen);
        if (graph.newWhen[0] && when.empty()) ImGui::TextColored(mkkit::warning(), "%s", tr("Not a condition"));
        ImGui::BeginDisabled(when.empty() || graph.newTarget.empty());
        if (ImGui::Button(tr("Add transition"))) {
            changed = animAddTransition(file->text, picked, graph.newTarget, when);
            graph.newWhen[0] = 0;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    if (!changed.empty() && changed != file->text) {
        const AnimFile before = *file;
        if (writeAnimFile(before.path, changed)) m_animUndo.push_back(before);
    }
    ImGui::End();
}

} // namespace mkrender::tool
