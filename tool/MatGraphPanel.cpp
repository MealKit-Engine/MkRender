#include "MatGraphPanel.h"

#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>

#include <imgui.h>
#include <imnodes.h> // the canvas's context is current between m_canvas.begin() and the next one: selection, panning, node rects

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace mkrender::tool {
namespace {

namespace fs = std::filesystem;
using matgraph::Graph;
using matgraph::Kind;
using matgraph::Link;
using matgraph::Node;

bool readAll(const fs::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream text;
    text << in.rdbuf();
    out = text.str();
    return true;
}

bool writeAll(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    return static_cast<bool>(out.flush());
}

bool fileName(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; });
}

} // namespace

void MatGraphPanel::reset(const Graph& graph) {
    m_graph = graph;
    m_last = matgraph::save(graph);
    m_history.clear();
    m_notice.clear();
    m_place = true;
    m_closed.clear();
    m_codeNode = 0;
    m_group = -1;
    m_pick.clear();
    m_selection.clear();
    m_deselect = true;
    for (const auto& [id, n] : m_graph.nodes)
        if (n.kind == "custom" && !m_codeNode) m_codeNode = id;
}

void MatGraphPanel::openShader(const std::string& project, const std::string& name) {
    m_folder = (fs::path(project) / "assets" / "shaders").string();
    m_shader = (fs::path(m_folder) / (name + ".surface.hlsl")).string();
    m_name = name;
    m_notice.clear();
    m_history.clear();
}

bool MatGraphPanel::openGraph(const std::string& project, const std::string& name) {
    if (project.empty() || !fileName(name)) return false;
    std::error_code ec;
    const fs::path folder = fs::path(project) / "assets" / "shaders";
    if (!fs::exists(folder / (name + ".matgraph"), ec) && fs::exists(folder / (name + ".surface.hlsl"), ec)) {
        openShader(project, name);
        return true;
    }
    m_shader.clear();
    m_folder = (fs::path(project) / "assets" / "shaders").string();
    std::string text, error;
    Graph graph;
    if (!readAll(fs::path(m_folder) / (name + ".matgraph"), text) || !matgraph::load(text, graph, error)) {
        m_notice = error.empty() ? name + ".matgraph: " + tr("cannot read the file") : name + ".matgraph: " + error;
        return false;
    }
    m_name = name;
    reset(graph);
    m_saved = m_last;
    return true;
}

void MatGraphPanel::save() {
    if (!hasGraph()) return;
    std::error_code ec;
    fs::create_directories(m_folder, ec);
    if (!writeAll(fs::path(m_folder) / (m_name + ".matgraph"), m_last)) {
        m_notice = tr("cannot write the file");
        return;
    }
    m_saved = m_last;
    m_error.clear();
    if (!matgraph::generate(m_graph, m_name, m_code, m_error)) m_code.clear();
    // The shader only when the graph makes one, and never over a file written by hand
    if (!m_error.empty()) {
        m_notice = tr("Graph saved. The shader keeps its last version until the error is fixed.");
        return;
    }
    const fs::path shader = fs::path(m_folder) / (m_name + ".surface.hlsl");
    std::string old;
    if (fs::exists(shader, ec) && (!readAll(shader, old) || old.rfind(matgraph::generatedMarker(m_name), 0) != 0)) {
        m_notice = tr("A shader of this name was written by hand: it is left alone. Use another name.");
        return;
    }
    if (old != m_code && !writeAll(shader, m_code)) m_notice = tr("cannot write the file");
    else m_notice = m_name + ".surface.hlsl " + tr("written");
}

void MatGraphPanel::step(bool back) {
    const std::string* next = m_history.peek(back);
    Graph graph;
    std::string error;
    if (!next || !matgraph::load(*next, graph, error)) return;
    m_history.step(back, m_last);
    m_graph = graph;
    m_place = true;
    m_group = -1;
    m_pick.clear();
    m_deselect = true; // a selection may name what is gone
}

void MatGraphPanel::drawToolbar(const std::string& project) {
    const std::string folder = (fs::path(project) / "assets" / "shaders").string();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    if (ImGui::BeginCombo("##graph", m_name.empty() ? tr("Open a graph") : m_name.c_str())) {
        std::vector<std::string> names;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".matgraph") names.push_back(it->path().stem().string());
        std::sort(names.begin(), names.end());
        if (names.empty()) ImGui::TextDisabled("%s", tr("No graphs yet"));
        for (const std::string& name : names)
            if (ImGui::Selectable(name.c_str(), name == m_name && m_shader.empty())) openGraph(project, name);
        // Surface shaders without a graph: written by hand, shown as they are
        std::vector<std::string> files;
        const std::string suffix = ".surface.hlsl";
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string file = it->path().filename().string();
            if (file.size() > suffix.size() && file.ends_with(suffix)) {
                const std::string name = file.substr(0, file.size() - suffix.size());
                std::string text; // by its first line, not its name: a graph may sit beside a hand-written file of the same name
                if (readAll(it->path(), text) && text.rfind(matgraph::generatedMarker(name), 0) != 0) files.push_back(name);
            }
        }
        std::sort(files.begin(), files.end());
        if (!files.empty()) ImGui::SeparatorText(tr("Written by hand"));
        for (const std::string& name : files)
            if (ImGui::Selectable((name + suffix).c_str(), name == m_name && !m_shader.empty())) openShader(project, name);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    const bool enter = ImGui::InputTextWithHint("##new", tr("new name"), m_newName, sizeof(m_newName), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    std::error_code ec;
    const bool taken = fs::exists(fs::path(folder) / (std::string(m_newName) + ".matgraph"), ec);
    ImGui::BeginDisabled(!fileName(m_newName) || taken);
    const char* const newWhy = taken ? tr("A graph with this name is there already") : fileName(m_newName) ? tr("Makes a graph with this name") : tr("Type a name first");
    if (mkkit::iconButton(kIconAdd, tr("New graph"), {.iconFont = iconFont, .detail = newWhy}) || (enter && fileName(m_newName) && !taken)) {
        m_folder = folder;
        m_shader.clear();
        m_name = m_newName;
        m_newName[0] = 0;
        reset(matgraph::newGraph());
        m_saved.clear();
    }
    ImGui::EndDisabled();
    if (m_name.empty() || !m_shader.empty()) return; // a hand-written file has nothing to save or undo here
    ImGui::SameLine();
    ImGui::BeginDisabled(m_last == m_saved);
    if (mkkit::iconButton(kIconSave, tr("Save"), {.iconFont = iconFont, .detail = m_last == m_saved ? tr("Nothing to save") : tr("The graph and the shader it makes")})) save();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canStep(true));
    if (mkkit::iconButton(kIconDiscard, tr("Undo"), {.iconFont = iconFont})) step(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canStep(false));
    if (mkkit::iconButton(kIconRedo, tr("Redo"), {.iconFont = iconFont})) step(false);
    ImGui::EndDisabled();
    if (m_last != m_saved) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", tr("not saved"));
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", iconFont ? kIconInfo : "(?)");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", tr("Right click: add a node or a comment. Ctrl+C, X, V, D: copy, cut, paste, duplicate. Ctrl+G: group, Ctrl+Shift+G: ungroup. Delete: remove the selection."));
}

void MatGraphPanel::drawNode(Renderer& renderer, Node& n) {
    const Kind& k = *matgraph::findKind(n.kind);
    const float width = ImGui::GetFontSize() * 8.0f;
    ImGui::PushItemWidth(width);
    if (k.named) {
        char name[48];
        std::snprintf(name, sizeof(name), "%s", n.name.c_str());
        if (ImGui::InputText("##name", name, sizeof(name), ImGuiInputTextFlags_CharsNoBlank)) n.name = name;
    }
    if (k.texture) {
        char path[200];
        std::snprintf(path, sizeof(path), "%s", n.path.c_str());
        if (ImGui::InputTextWithHint("##path", "textures/x.png", path, sizeof(path), ImGuiInputTextFlags_CharsNoBlank)) n.path = path;
    }
    if (n.kind == "custom") {
        // The code is edited beside the canvas (a text box inside a node draws badly): the node shows its first line
        const std::string first = n.code.substr(0, n.code.find('\n'));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextDisabled("%s", first.c_str());
        ImGui::PopTextWrapPos();
        int width_ = std::clamp(static_cast<int>(n.value[0]), 1, 3) - 1;
        if (ImGui::Button(width_ == 0 ? "float" : width_ == 1 ? "float2" : "float3", ImVec2(width, 0))) n.value[0] = static_cast<float>((width_ + 1) % 3 + 1);
        ImGui::SetItemTooltip("%s", tr("What the code returns (click to change)"));
    } else if (k.values == 1 && n.kind != "output") ImGui::DragFloat("##value", &n.value[0], 0.01f);
    if (k.values == 3) ImGui::ColorEdit3("##color", n.value, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
    ImGui::PopItemWidth();
    for (size_t i = 0; i < k.in.size(); ++i) {
        const int pin = static_cast<int>(i);
        const bool fed = std::any_of(m_graph.links.begin(), m_graph.links.end(), [&](const Link& l) { return l.to == n.id && l.in == pin; });
        m_canvas.input(pin, k.in[i].name, [&] {
            // A number where nothing is connected (pins with a built-in source have none, nor the output: there the material's stays)
            if (!fed && !k.in[i].unset[0] && n.kind != "output") {
                ImGui::SameLine();
                ImGui::PushID(pin);
                ImGui::SetNextItemWidth(width * 0.5f);
                ImGui::DragFloat("##in", &n.in[i], 0.01f);
                ImGui::PopID();
            }
            // The most the offset moves, in meters: culling keeps the object by it (the engine clamps to it)
            if (fed && n.kind == "output" && pin == matgraph::kOffsetPin) {
                ImGui::SetNextItemWidth(width * 0.75f);
                ImGui::DragFloat(tr("max m"), &n.value[0], 0.01f, 0.01f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            }
        });
    }
    for (size_t o = 0; o < k.out.size(); ++o) m_canvas.output(static_cast<int>(o), k.out[o].name, width);
    if (const matgraph::ShaderCounts* cost = m_cost.node(n.id)) {
        ImGui::TextDisabled(tr("%d instr, %d samples"), cost->instructions, cost->samples);
        ImGui::SetItemTooltip("%s", tr("This node and everything feeding it, added to the plain material"));
    }
    if (m_preview.hasNode(n.id)) {
        const bool closed = m_closed.count(n.id) > 0;
        ImGui::PushID(n.id);
        if (ImGui::ArrowButton("##preview", closed ? ImGuiDir_Right : ImGuiDir_Down)) {
            if (closed) m_closed.erase(n.id);
            else m_closed.insert(n.id);
        }
        ImGui::SetItemTooltip("%s", tr("Node preview"));
        ImGui::PopID();
        if (!closed) m_preview.drawNode(renderer, n.id, width * 0.75f);
    }
}

// Frames behind the nodes, around their members. A group's title selects them and drags them
void MatGraphPanel::drawGroups() {
    const float unit = ImGui::GetFontSize() / 16.0f, pad = 10.0f * unit, title = ImGui::GetTextLineHeight() + pad;
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    for (size_t i = 0; i < m_graph.groups.size(); ++i) {
        const matgraph::Group& group = m_graph.groups[i];
        ImVec2 low(FLT_MAX, FLT_MAX), high(-FLT_MAX, -FLT_MAX);
        for (const int id : group.members) {
            const ImVec2 at = ImNodes::GetNodeScreenSpacePos(id), size = ImNodes::GetNodeDimensions(id);
            low = ImVec2(std::min(low.x, at.x), std::min(low.y, at.y));
            high = ImVec2(std::max(high.x, at.x + size.x), std::max(high.y, at.y + size.y));
        }
        low = ImVec2(low.x - pad, low.y - title);
        high = ImVec2(high.x + pad, high.y + pad);
        ImGui::SetCursorScreenPos(low);
        ImGui::PushID(static_cast<int>(i));
        ImGui::InvisibleButton("##group", ImVec2(high.x - low.x, title - pad * 0.5f)); // an active item: the canvas leaves the click alone
        ImGui::PopID();
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) {
            m_group = static_cast<int>(i);
            m_pick = group.members;
            if (ImGui::GetIO().KeyCtrl) m_pick.insert(m_pick.end(), m_selection.begin(), m_selection.end());
        }
        if (ImGui::IsItemActive() || ImGui::IsItemDeactivated()) // on the release frame too: a slow frame has the whole drag in it
            for (const int id : group.members) {
                const ImVec2 at = ImNodes::GetNodeGridSpacePos(id), by = ImGui::GetIO().MouseDelta;
                ImNodes::SetNodeGridSpacePos(id, ImVec2(at.x + by.x, at.y + by.y));
            }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(low, high, ImGui::GetColorU32(ImGuiCol_Header, 0.25f), pad * 0.5f);
        draw->AddRect(low, high, ImGui::GetColorU32(hot || m_group == static_cast<int>(i) ? ImGuiCol_Text : ImGuiCol_Border), pad * 0.5f);
        draw->AddText(ImVec2(low.x + pad, low.y + pad * 0.4f), ImGui::GetColorU32(ImGuiCol_Text),
                      group.name.empty() ? tr("Unnamed group") : group.name.c_str());
    }
    ImGui::SetCursorScreenPos(cursor);
}

// Cut, copy, paste, duplicate and grouping of the selection
void MatGraphPanel::apply(Edit edit) {
    if (edit == Edit::None) return;
    std::vector<int> added;
    if (edit == Edit::Copy || edit == Edit::Cut) {
        const std::string clip = matgraph::copy(m_graph, m_selection);
        if (clip.empty()) return; // nothing, or only the output node: the clipboard stays
        ImGui::SetClipboardText(clip.c_str());
        if (edit == Edit::Copy) return;
        for (const int id : m_selection) m_graph.remove(id);
    } else if (edit == Edit::Paste) {
        const char* text = ImGui::GetClipboardText();
        const std::string clip = text ? text : "";
        float x = 0.0f, y = 0.0f;
        if (!matgraph::clipOrigin(clip, x, y)) return;
        // At the mouse; away from the canvas, a little beside where it was copied
        added = matgraph::paste(m_graph, clip, m_hovered ? m_mouse[0] - x : 30.0f, m_hovered ? m_mouse[1] - y : 30.0f);
    } else if (edit == Edit::Duplicate) {
        added = matgraph::paste(m_graph, matgraph::copy(m_graph, m_selection), 30.0f, 30.0f);
        if (added.empty()) return;
    } else if (edit == Edit::Group) {
        if (m_selection.empty()) return;
        m_graph.group(m_selection);
        m_group = static_cast<int>(m_graph.groups.size()) - 1;
        return;
    } else {
        m_graph.ungroup(m_selection);
        m_group = -1;
        return;
    }
    m_group = -1;
    m_pick = added;
    m_place = true;
    m_deselect = true;
}

void MatGraphPanel::drawCanvas(Renderer& renderer) {
    m_canvas.begin();
    if (m_deselect) {
        ImNodes::ClearNodeSelection();
        ImNodes::ClearLinkSelection();
        m_deselect = false;
    }
    const float unit = ImGui::GetFontSize() / 16.0f;
    {
        const ImVec2 origin = ImGui::GetCursorScreenPos(), pan = ImNodes::EditorContextGetPanning(), mouse = ImGui::GetMousePos();
        m_hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImGui::GetWindowPos(), ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight()));
        m_mouse[0] = std::round((mouse.x - origin.x - pan.x) / unit);
        m_mouse[1] = std::round((mouse.y - origin.y - pan.y) / unit);
    }
    if (m_place) {
        for (const auto& [id, n] : m_graph.nodes) m_canvas.place(id, ImVec2(n.x, n.y));
        for (const auto& [id, c] : m_graph.comments) m_canvas.place(id, ImVec2(c.x, c.y));
        m_place = false;
    }
    drawGroups();
    for (auto& [id, n] : m_graph.nodes) m_canvas.node(id, tr(matgraph::findKind(n.kind)->label), [&, &n = n] { drawNode(renderer, n); });
    for (const auto& [id, c] : m_graph.comments)
        m_canvas.node(id, tr("Comment"), [&c = c] {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 12.0f);
            if (c.text.empty()) ImGui::TextDisabled("%s", tr("Write it beside the canvas"));
            else ImGui::TextUnformatted(c.text.c_str());
            ImGui::PopTextWrapPos();
        });
    for (const Link& l : m_graph.links) m_canvas.link({l.from, l.out, l.to, l.in});
    Edit edit = Edit::None;
    const auto addMenu = [this, &edit] {
        int added = 0;
        for (const char* group : {"Input", "Value", "Math", "Pattern"}) {
            if (!ImGui::BeginMenu(tr(group))) continue;
            for (const Kind& k : matgraph::kinds())
                if (std::strcmp(k.group, group) == 0 && ImGui::MenuItem(tr(k.label))) added = m_graph.add(k.key, 0.0f, 0.0f);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(tr("Comment"))) added = m_codeNode = m_graph.addComment(0.0f, 0.0f);
        ImGui::Separator();
        const bool some = !m_selection.empty();
        if (ImGui::MenuItem(tr("Cut"), "Ctrl+X", false, some)) edit = Edit::Cut;
        if (ImGui::MenuItem(tr("Copy"), "Ctrl+C", false, some)) edit = Edit::Copy;
        if (ImGui::MenuItem(tr("Paste"), "Ctrl+V")) {
            // Where the menu was opened, not where its item is
            const ImVec2 at = ImGui::GetMousePosOnOpeningCurrentPopup(), now = ImGui::GetMousePos();
            const float unit = ImGui::GetFontSize() / 16.0f;
            m_mouse[0] += std::round((at.x - now.x) / unit), m_mouse[1] += std::round((at.y - now.y) / unit);
            m_hovered = true;
            edit = Edit::Paste;
        }
        if (ImGui::MenuItem(tr("Duplicate"), "Ctrl+D", false, some)) edit = Edit::Duplicate;
        if (ImGui::MenuItem(tr("Group"), "Ctrl+G", false, some)) edit = Edit::Group;
        if (ImGui::MenuItem(tr("Ungroup"), "Ctrl+Shift+G", false, some)) edit = Edit::Ungroup;
        return added;
    };
    const mkkit::NodeCanvas::Result done = m_canvas.end(addMenu, m_focused);
    if (const auto it = m_graph.nodes.find(done.picked); it != m_graph.nodes.end() && it->second.kind == "custom") m_codeNode = done.picked;
    if (m_graph.comments.count(done.picked)) m_codeNode = done.picked;
    for (const mkkit::NodeLink& l : done.connected) m_graph.connect({l.from, l.out, l.to, l.in});
    for (const mkkit::NodeLink& l : done.removedLinks)
        std::erase_if(m_graph.links, [&](const Link& own) { return mkkit::NodeLink{own.from, own.out, own.to, own.in} == l; });
    for (const int id : done.removedNodes) m_graph.remove(id);
    if (!done.removedNodes.empty()) m_group = -1;
    for (auto& [id, n] : m_graph.nodes) {
        const ImVec2 at = m_canvas.position(id);
        n.x = at.x;
        n.y = at.y;
    }
    for (auto& [id, c] : m_graph.comments) {
        const ImVec2 at = m_canvas.position(id);
        c.x = at.x;
        c.y = at.y;
    }
    // Pasted nodes and a clicked group's members, now that the canvas has drawn them
    if (!m_pick.empty() && !m_deselect) {
        ImNodes::ClearNodeSelection();
        ImNodes::ClearLinkSelection();
        std::sort(m_pick.begin(), m_pick.end());
        m_pick.erase(std::unique(m_pick.begin(), m_pick.end()), m_pick.end());
        for (const int id : m_pick)
            if (m_graph.has(id)) ImNodes::SelectNode(id);
        m_pick.clear();
    }
    m_selection.resize(static_cast<size_t>(ImNodes::NumSelectedNodes()));
    if (!m_selection.empty()) ImNodes::GetSelectedNodes(m_selection.data());
    std::erase_if(m_selection, [this](int id) { return !m_graph.has(id); });
    if (done.picked && m_group >= 0 && m_group < static_cast<int>(m_graph.groups.size()) &&
        !std::binary_search(m_graph.groups[static_cast<size_t>(m_group)].members.begin(), m_graph.groups[static_cast<size_t>(m_group)].members.end(), done.picked))
        m_group = -1;
    // Not while a field is in use: there these keys are the text's
    if (m_focused && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive()) {
        const std::pair<ImGuiKeyChord, Edit> keys[] = {{ImGuiMod_Ctrl | ImGuiKey_X, Edit::Cut},       {ImGuiMod_Ctrl | ImGuiKey_C, Edit::Copy},
                                                      {ImGuiMod_Ctrl | ImGuiKey_V, Edit::Paste},     {ImGuiMod_Ctrl | ImGuiKey_D, Edit::Duplicate},
                                                      {ImGuiMod_Ctrl | ImGuiKey_G, Edit::Group},     {ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G, Edit::Ungroup}};
        for (const auto& [chord, what] : keys)
            if (ImGui::IsKeyChordPressed(chord)) edit = what;
    }
    apply(edit);
}

void MatGraphPanel::drawNote() {
    if (m_group >= 0 && m_group < static_cast<int>(m_graph.groups.size())) {
        std::string& own = m_graph.groups[static_cast<size_t>(m_group)].name;
        char name[96];
        std::snprintf(name, sizeof(name), "%s", own.c_str());
        ImGui::TextUnformatted(tr("Group name"));
        ImGui::PushID(m_group);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputText("##groupname", name, sizeof(name))) own = name;
        ImGui::PopID();
        return;
    }
    const auto it = m_graph.comments.find(m_codeNode);
    if (it == m_graph.comments.end()) return;
    char text[2048];
    std::snprintf(text, sizeof(text), "%s", it->second.text.c_str());
    ImGui::TextUnformatted(tr("Comment text"));
    ImGui::PushID(m_codeNode);
    if (ImGui::InputTextMultiline("##comment", text, sizeof(text), ImVec2(-1.0f, ImGui::GetTextLineHeight() * 6.0f))) it->second.text = text;
    ImGui::PopID();
}

// A hand-written file: its code where the canvas is (edited elsewhere), the preview beside it
void MatGraphPanel::drawShader(Renderer& renderer, Assets& assets, f64 time) {
    m_shaderText.clear();
    if (!readAll(m_shader, m_shaderText)) m_shaderText = tr("cannot read the file");
    m_preview.updateFile(renderer, assets, m_shader, time);
    const float side = ImGui::GetFontSize() * 22.0f;
    ImGui::InputTextMultiline("##shader", m_shaderText.data(), m_shaderText.size() + 1,
                              ImVec2(ImGui::GetContentRegionAvail().x - side, -1.0f), ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine();
    if (ImGui::BeginChild("preview")) {
        m_preview.draw(renderer, ImGui::GetContentRegionAvail().x);
        ImGui::TextWrapped("%s", tr("Edit the file in a code editor: the preview follows each save."));
    }
    ImGui::EndChild();
}

// The graph's total against the project's surface shader budgets (the editor warns past them)
void MatGraphPanel::drawCost() {
    const matgraph::ShaderCounts* cost = m_cost.total();
    if (!cost) {
        ImGui::TextDisabled("%s", m_cost.busy() ? tr("Counting cost...") : tr("Cost: not available"));
        return;
    }
    const auto line = [](const char* format, int value, int budget) {
        const bool over = budget > 0 && value > budget;
        if (over) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        if (budget > 0) ImGui::Text("%s: %d / %d", format, value, budget);
        else ImGui::Text("%s: %d", format, value);
        if (over) ImGui::PopStyleColor();
    };
    line(tr("Instructions"), cost->instructions, m_cost.instructionBudget());
    ImGui::SameLine();
    line(tr("Texture samples"), cost->samples, m_cost.sampleBudget());
}

// The code of the custom node picked last
void MatGraphPanel::drawCustom() {
    const auto it = m_graph.nodes.find(m_codeNode);
    if (it == m_graph.nodes.end() || it->second.kind != "custom") return;
    char code[2048];
    std::snprintf(code, sizeof(code), "%s", it->second.code.c_str());
    ImGui::TextUnformatted(tr("Custom HLSL: a, b, c, d, input"));
    ImGui::PushID(m_codeNode);
    if (ImGui::InputTextMultiline("##custom", code, sizeof(code), ImVec2(-1.0f, ImGui::GetTextLineHeight() * 6.0f), ImGuiInputTextFlags_AllowTabInput))
        it->second.code = code;
    ImGui::PopID();
}

void MatGraphPanel::drawCode(Renderer& renderer) {
    m_preview.draw(renderer, std::min(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y * 0.55f));
    if (!m_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        ImGui::TextWrapped("%s", m_error.c_str());
        ImGui::PopStyleColor();
    }
    if (!m_notice.empty()) ImGui::TextWrapped("%s", m_notice.c_str());
    drawCost();
    drawNote();
    drawCustom();
    ImGui::InputTextMultiline("##code", m_code.data(), m_code.size() + 1, ImVec2(-1.0f, -1.0f), ImGuiInputTextFlags_ReadOnly);
}

void MatGraphPanel::draw(Renderer& renderer, Assets& assets, const std::string& project, f64 time, bool& open) {
    m_focused = false;
    if (!open) {
        m_shown = 0;
        return;
    }
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(font * 70.0f, font * 40.0f), ImGuiCond_FirstUseEver);
    // Just opened: over the view's floating controls, which may be created in the same first frames
    if (m_shown < 3) ImGui::SetNextWindowFocus(), ++m_shown;
    if (ImGui::Begin((std::string(tr("Material Graph")) + "###MaterialGraph").c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
        m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        if (project.empty()) {
            ImGui::TextDisabled("%s", tr("Open a project to edit its material graphs."));
        } else {
            // Another project: its graphs are not this one's
            if (!m_name.empty() && fs::path(m_folder) != fs::path(project) / "assets" / "shaders") m_name.clear(), m_shader.clear();
            drawToolbar(project);
            if (!m_name.empty() && !m_shader.empty()) {
                drawShader(renderer, assets, time);
            } else if (m_name.empty()) {
                ImGui::Spacing();
                ImGui::TextWrapped("%s", tr("A material graph makes a surface shader from connected nodes. Open one above, or type a new name and press + to start."));
                if (!m_notice.empty()) ImGui::TextWrapped("%s", m_notice.c_str());
            } else {
                m_error.clear();
                if (!matgraph::generate(m_graph, m_name, m_code, m_error)) m_code.clear();
                const float codeWidth = font * 22.0f;
                m_preview.update(renderer, assets, m_graph, time);
                if (MatPreview::available()) m_cost.update(m_graph, m_last, project);
                if (ImGui::BeginChild("canvas", ImVec2(ImGui::GetContentRegionAvail().x - codeWidth, 0.0f))) drawCanvas(renderer);
                ImGui::EndChild();
                ImGui::SameLine();
                if (ImGui::BeginChild("code")) drawCode(renderer);
                ImGui::EndChild();
                // A finished change (no drag going on) is one undo step
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive()) {
                    std::string now = matgraph::save(m_graph);
                    if (now != m_last) {
                        m_history.push(std::move(m_last));
                        m_last = std::move(now);
                        m_notice.clear();
                    }
                }
            }
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
