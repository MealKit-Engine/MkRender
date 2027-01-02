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

// The graphs kept are one project's
void MatGraphPanel::setFolder(const std::string& folder) {
    if (m_folder == folder) return;
    m_folder = folder;
    m_name.clear();
    m_shader.clear();
    m_unsaved.clear();
    m_back.clear();
}

void MatGraphPanel::keep() {
    if (m_name.empty() || !m_shader.empty()) return;
    // A change of this very frame (a double click opens a subgraph with the button still down) counts too
    if (std::string now = matgraph::save(m_graph); now != m_last) m_history.push(std::move(m_last)), m_last = std::move(now);
    if (m_last != m_saved) m_unsaved[m_name] = {m_graph, m_last, m_saved, std::move(m_history)};
    else m_unsaved.erase(m_name);
}

void MatGraphPanel::create(const std::string& name, const Graph& graph) {
    keep();
    m_shader.clear();
    m_name = name;
    reset(graph);
    m_saved.clear();
    m_stale = false;
}

// A subgraph saved elsewhere (or pulled from version control) leaves a shader behind its graph
void MatGraphPanel::checkShader() {
    m_stale = false;
    Graph saved;
    std::string error, code, old;
    if (m_saved.empty() || !matgraph::load(m_saved, saved, error) || saved.sub) return;
    if (std::none_of(saved.nodes.begin(), saved.nodes.end(), [](const auto& n) { return n.second.kind == "subgraph"; })) return;
    if (!matgraph::generate(saved, m_name, code, error, nullptr, nullptr, 0, m_subgraphs.source())) return;
    if (!readAll(pathOf(m_folder) / pathOf(m_name + ".surface.hlsl"), old)) m_stale = true;
    else m_stale = old != code && old.rfind(matgraph::generatedMarker(m_name), 0) == 0;
}

const Graph* MatGraphPanel::subgraph(const std::string& path) {
    std::string ignored;
    return m_subgraphs.get(path, ignored);
}

std::string MatGraphPanel::freeSubgraphName() const {
    for (int i = 1;; ++i) {
        const std::string name = "subgraph" + std::to_string(i);
        std::error_code ec;
        if (!m_unsaved.count(name + ".sub") && !fs::exists(pathOf(m_folder) / (name + matgraph::kSubgraphSuffix), ec)) return name;
    }
}

void MatGraphPanel::openShader(const std::string& project, const std::string& name) {
    setFolder(utf8Of(pathOf(project) / "assets" / "shaders"));
    keep();
    m_shader = utf8Of(pathOf(m_folder) / pathOf(name + ".surface.hlsl"));
    m_name = name;
    m_notice.clear();
    m_history.clear();
}

bool MatGraphPanel::openGraph(const std::string& project, const std::string& name) {
    const bool sub = name.ends_with(".sub");
    if (project.empty() || !fileName(sub ? name.substr(0, name.size() - 4) : name)) return false;
    std::error_code ec;
    const fs::path folder = pathOf(project) / "assets" / "shaders";
    m_subgraphs.setAssets(utf8Of(pathOf(project) / "assets"));
    if (!sub && !fs::exists(folder / (name + ".matgraph"), ec) && fs::exists(folder / (name + ".surface.hlsl"), ec)) {
        openShader(project, name);
        return true;
    }
    setFolder(utf8Of(folder));
    // A graph with unsaved changes (also the one on screen) is taken as it was left, any other is read from its file
    const bool kept = m_unsaved.count(name) || (name == m_name && m_shader.empty() && m_last != m_saved);
    std::string text, error;
    Graph graph;
    if (!kept && (!readAll(folder / (name + ".matgraph"), text) || !matgraph::load(text, graph, error) || graph.sub != sub)) {
        m_notice = error.empty() ? name + ".matgraph: " + tr("cannot read the file") : name + ".matgraph: " + error;
        return false;
    }
    keep();
    m_shader.clear();
    m_name = name;
    if (const auto it = m_unsaved.find(name); it != m_unsaved.end()) {
        Document document = std::move(it->second);
        m_unsaved.erase(it);
        reset(document.graph);
        m_last = std::move(document.last);
        m_saved = std::move(document.saved);
        m_history = std::move(document.history);
    } else {
        reset(graph);
        m_saved = m_last;
    }
    checkShader();
    return true;
}

void MatGraphPanel::save() {
    if (!hasGraph()) return;
    std::error_code ec;
    fs::create_directories(pathOf(m_folder), ec);
    if (!writeAll(pathOf(m_folder) / pathOf(m_name + ".matgraph"), m_last)) {
        m_notice = tr("cannot write the file");
        return;
    }
    m_saved = m_last;
    m_stale = false;
    m_error.clear();
    const std::string assets = utf8Of(pathOf(m_folder).parent_path());
    m_subgraphs.setAssets(assets);
    // A subgraph makes no shader of its own: those of the graphs that use it are written again
    if (m_graph.sub) {
        const matgraph::Updated done = matgraph::updateUsers(assets, matgraph::subgraphPath(m_name.substr(0, m_name.size() - 4)));
        m_notice = trf("Subgraph saved. Material shaders updated: %d", static_cast<int>(done.written.size()));
        if (!done.failed.empty()) {
            m_notice += std::string("\n") + tr("These keep their last shader:");
            for (const std::string& why : done.failed) m_notice += "\n" + why;
        }
        return;
    }
    if (!matgraph::generate(m_graph, m_name, m_code, m_error, nullptr, nullptr, 0, m_subgraphs.source())) m_code.clear();
    // The shader only when the graph makes one, and never over a file written by hand
    if (!m_error.empty()) {
        m_notice = tr("Graph saved. The shader keeps its last version until the error is fixed.");
        return;
    }
    switch (matgraph::writeShader(m_folder, m_name, m_code)) {
    case matgraph::Write::HandWritten: m_notice = tr("A shader of this name was written by hand: it is left alone. Use another name."); break;
    case matgraph::Write::Failed: m_notice = tr("cannot write the file"); break;
    default: m_notice = m_name + ".surface.hlsl " + tr("written");
    }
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
    const std::string folder = utf8Of(pathOf(project) / "assets" / "shaders");
    if (!m_back.empty()) {
        const std::string before = m_back.back();
        if (ImGui::ArrowButton("##back", ImGuiDir_Left)) {
            m_back.pop_back();
            openGraph(project, before);
        }
        ImGui::SetItemTooltip("%s %s", tr("Back to"), matgraph::subgraphName(before).c_str());
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    const bool isSub = m_graph.sub && m_shader.empty();
    const std::string shown = m_name.empty() ? std::string(tr("Open a graph")) : isSub ? m_name.substr(0, m_name.size() - 4) + " (" + tr("subgraph") + ")" : m_name;
    if (ImGui::BeginCombo("##graph", shown.c_str())) {
        std::set<std::string> graphs, subgraphs; // on disk, and those not saved yet
        const auto take = [&](const std::string& name) {
            if (name.ends_with(".sub")) subgraphs.insert(name);
            else graphs.insert(name);
        };
        std::error_code ec;
        for (fs::directory_iterator it(pathOf(folder), ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ".matgraph") take(it->path().stem().string());
        for (const auto& [name, document] : m_unsaved) take(name);
        const auto entry = [&](const std::string& name, bool sub) {
            const bool changed = name == m_name && m_shader.empty() ? m_last != m_saved : m_unsaved.count(name) > 0;
            const std::string label = (sub ? name.substr(0, name.size() - 4) : name) + (changed ? " *" : "") + "###" + name;
            if (ImGui::Selectable(label.c_str(), name == m_name && m_shader.empty())) {
                m_back.clear();
                openGraph(project, name);
            }
        };
        if (graphs.empty()) ImGui::TextDisabled("%s", tr("No graphs yet"));
        for (const std::string& name : graphs) entry(name, false);
        if (!subgraphs.empty()) ImGui::SeparatorText(tr("Subgraphs"));
        for (const std::string& name : subgraphs) entry(name, true);
        // Surface shaders without a graph: written by hand, shown as they are
        std::vector<std::string> files;
        const std::string suffix = ".surface.hlsl";
        for (fs::directory_iterator it(pathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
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
    const std::string typed = m_newName;
    const bool taken = m_unsaved.count(typed) || (typed == m_name && m_shader.empty()) || fs::exists(pathOf(folder) / pathOf(typed + ".matgraph"), ec);
    ImGui::BeginDisabled(!fileName(m_newName) || taken);
    const char* const newWhy = taken ? tr("A graph with this name is there already") : fileName(m_newName) ? tr("Makes a graph with this name") : tr("Type a name first");
    if (mkkit::iconButton(kIconAdd, tr("New graph"), {.iconFont = iconFont, .detail = newWhy}) || (enter && fileName(m_newName) && !taken)) {
        setFolder(folder);
        m_back.clear();
        create(typed, matgraph::newGraph());
        m_newName[0] = 0;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    const std::string sub = std::string(m_newName) + ".sub";
    const bool subTaken = m_unsaved.count(sub) || (sub == m_name && m_shader.empty()) || fs::exists(pathOf(folder) / pathOf(sub + ".matgraph"), ec);
    ImGui::BeginDisabled(!fileName(m_newName) || subTaken);
    const char* const subWhy = subTaken ? tr("A subgraph with this name is there already")
                               : fileName(m_newName) ? tr("Makes a subgraph: a group of nodes used as one node in other graphs") : tr("Type a name first");
    if (mkkit::iconButton(kIconLayers, tr("New subgraph"), {.iconFont = iconFont, .detail = subWhy})) {
        setFolder(folder);
        m_back.clear();
        create(sub, matgraph::newSubgraph());
        m_newName[0] = 0;
    }
    ImGui::EndDisabled();
    if (m_name.empty() || !m_shader.empty()) return; // a hand-written file has nothing to save or undo here
    ImGui::SameLine();
    const bool nothing = m_last == m_saved && !m_stale;
    ImGui::BeginDisabled(nothing);
    const char* const saveWhy = nothing ? tr("Nothing to save")
                                : m_graph.sub ? tr("The subgraph, and the shaders of the graphs that use it")
                                              : tr("The graph and the shader it makes");
    if (mkkit::iconButton(kIconSave, tr("Save"), {.iconFont = iconFont, .detail = saveWhy})) save();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canStep(true));
    if (mkkit::iconButton(kIconDiscard, tr("Undo"), {.iconFont = iconFont})) step(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!canStep(false));
    if (mkkit::iconButton(kIconRedo, tr("Redo"), {.iconFont = iconFont})) step(false);
    ImGui::EndDisabled();
    if (m_last != m_saved || m_stale) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", m_last != m_saved ? tr("not saved") : tr("the shader is out of date: save"));
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", iconFont ? kIconInfo : "(?)");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", tr("Right click: add a node or a comment. Ctrl+C, X, V, D: copy, cut, paste, duplicate. Ctrl+G: group, Ctrl+Shift+G: ungroup. Delete: remove the selection."));
}

std::vector<int> MatGraphPanel::pinsOf(const Node& n, bool input) {
    std::vector<int> pins;
    if (n.kind == "subgraph") {
        if (const Graph* found = subgraph(n.path)) {
            const matgraph::Interface ports = matgraph::interfaceOf(*found);
            for (const matgraph::Port& p : input ? ports.in : ports.out) pins.push_back(p.id);
        } else { // the file is gone: a pin for every connection, so they can be seen and removed
            for (const Link& l : m_graph.links)
                if ((input ? l.to : l.from) == n.id) pins.push_back(input ? l.in : l.out);
            std::sort(pins.begin(), pins.end());
            pins.erase(std::unique(pins.begin(), pins.end()), pins.end());
        }
        if (pins.size() > static_cast<size_t>(matgraph::kPorts)) pins.resize(static_cast<size_t>(matgraph::kPorts));
    } else {
        const Kind& k = *matgraph::findKind(n.kind);
        for (size_t i = 0; i < (input ? k.in.size() : k.out.size()); ++i) pins.push_back(static_cast<int>(i));
    }
    return pins;
}

// The pins are the file's ports; an input with nothing connected shows the port's default, or the number typed here
void MatGraphPanel::drawSubgraphNode(Renderer& renderer, Node& n) {
    const float width = ImGui::GetFontSize() * 10.0f;
    const Graph* found = subgraph(n.path);
    if (!found) {
        std::string why;
        m_subgraphs.get(n.path, why);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        ImGui::TextUnformatted(why.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        const std::vector<int> in = pinsOf(n, true), out = pinsOf(n, false);
        for (size_t i = 0; i < in.size(); ++i) m_canvas.input(static_cast<int>(i), "?");
        for (size_t o = 0; o < out.size(); ++o) m_canvas.output(static_cast<int>(o), "?", width);
        return;
    }
    const matgraph::Interface ports = matgraph::interfaceOf(*found);
    for (size_t i = 0; i < ports.in.size(); ++i) {
        const matgraph::Port& port = ports.in[i];
        const bool fed = std::any_of(m_graph.links.begin(), m_graph.links.end(), [&](const Link& l) { return l.to == n.id && l.in == port.id; });
        m_canvas.input(static_cast<int>(i), port.name.c_str(), [&] {
            if (fed || port.type == matgraph::kPortUv) return;
            const auto typed = n.ports.find(port.id);
            float value[3];
            std::copy_n(typed != n.ports.end() ? typed->second.data() : port.value, 3, value);
            ImGui::SameLine();
            ImGui::PushID(port.id);
            ImGui::SetNextItemWidth(width * 0.55f);
            const bool changed = port.type == 1   ? ImGui::DragFloat("##port", value, 0.01f)
                                 : port.type == 2 ? ImGui::DragFloat2("##port", value, 0.01f)
                                                  : ImGui::ColorEdit3("##port", value, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
            if (changed) n.ports[port.id] = {value[0], value[1], value[2]};
            ImGui::PopID();
        });
    }
    for (size_t o = 0; o < ports.out.size(); ++o) m_canvas.output(static_cast<int>(o), ports.out[o].name.c_str(), width);
    ImGui::PushID(n.id);
    if (ImGui::Button(tr("Open"), ImVec2(width, 0))) m_open = n.path;
    ImGui::SetItemTooltip("%s", tr("Edit the subgraph (also: double click)"));
    ImGui::PopID();
    drawCostAndPreview(renderer, n, width);
}

// A subgraph's input or output: the pin its node shows elsewhere
void MatGraphPanel::drawPortNode(Node& n) {
    const float width = ImGui::GetFontSize() * 8.0f;
    const bool input = n.kind == "sub_in";
    ImGui::PushItemWidth(width);
    char name[48];
    std::snprintf(name, sizeof(name), "%s", n.name.c_str());
    if (ImGui::InputText("##name", name, sizeof(name), ImGuiInputTextFlags_CharsNoBlank)) n.name = name;
    float& type = n.value[input ? 3 : 0];
    const int most = input ? matgraph::kPortUv : 3;
    const int now = std::clamp(static_cast<int>(type), 1, most);
    static const char* const kTypes[] = {"float", "float2", "float3", "UV"};
    if (ImGui::Button(kTypes[now - 1], ImVec2(width, 0))) type = static_cast<float>(now % most + 1);
    ImGui::SetItemTooltip("%s", input ? tr("The input's type (click to change). UV: the mesh's UV when nothing is connected") : tr("The output's type (click to change)"));
    if (input && now == 1) ImGui::DragFloat("##value", n.value, 0.01f);
    if (input && now == 2) ImGui::DragFloat2("##value", n.value, 0.01f);
    if (input && now == 3) ImGui::ColorEdit3("##color", n.value, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
    ImGui::PopItemWidth();
    if (input) m_canvas.output(0, tr("value"), width);
    else m_canvas.input(0, tr("value"));
}

void MatGraphPanel::drawNode(Renderer& renderer, Node& n) {
    if (n.kind == "subgraph") return drawSubgraphNode(renderer, n);
    if (n.kind == "sub_in" || n.kind == "sub_out") {
        drawPortNode(n);
        if (n.kind == "sub_out") drawCostAndPreview(renderer, n, ImGui::GetFontSize() * 8.0f); // an input's is its default: shown already
        return;
    }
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
    drawCostAndPreview(renderer, n, width);
}

void MatGraphPanel::drawCostAndPreview(Renderer& renderer, const Node& n, float width) {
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

// The selection becomes a subgraph file, and one node in its place. Named by the "new name" field when that is free
void MatGraphPanel::makeSubgraph() {
    std::error_code ec;
    const std::string typed = m_newName;
    const bool free = fileName(typed) && !m_unsaved.count(typed + ".sub") && !fs::exists(pathOf(m_folder) / (typed + matgraph::kSubgraphSuffix), ec);
    const std::string name = free ? typed : freeSubgraphName();
    Graph graph = m_graph, made;
    std::string error;
    if (!matgraph::extract(graph, m_selection, matgraph::subgraphPath(name), m_subgraphs.source(), made, error)) {
        m_notice = std::string(tr("No subgraph made:")) + " " + error;
        return;
    }
    fs::create_directories(pathOf(m_folder), ec);
    if (!writeAll(pathOf(m_folder) / (name + matgraph::kSubgraphSuffix), matgraph::save(made))) {
        m_notice = tr("cannot write the file");
        return;
    }
    if (free) m_newName[0] = 0;
    m_graph = std::move(graph);
    m_group = -1;
    m_place = true;
    m_deselect = true;
    // The undo step is taken here, so the notice stays
    m_history.push(std::move(m_last));
    m_last = matgraph::save(m_graph);
    m_notice = name + matgraph::kSubgraphSuffix + " " + tr("written");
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
    } else if (edit == Edit::Subgraph) {
        makeSubgraph();
        return;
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
    for (auto& [id, n] : m_graph.nodes) {
        const std::string title = n.kind == "subgraph" ? matgraph::subgraphName(n.path) : std::string(tr(matgraph::findKind(n.kind)->label));
        m_canvas.node(id, title.c_str(), [&, &n = n] { drawNode(renderer, n); });
    }
    for (const auto& [id, c] : m_graph.comments)
        m_canvas.node(id, tr("Comment"), [&c = c] {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 12.0f);
            if (c.text.empty()) ImGui::TextDisabled("%s", tr("Write it beside the canvas"));
            else ImGui::TextUnformatted(c.text.c_str());
            ImGui::PopTextWrapPos();
        });
    // The canvas's pin numbers of each link; one whose port is gone is not drawn
    std::map<std::pair<int, bool>, std::vector<int>> pins;
    const auto pinsAt = [&](int id, bool input) -> const std::vector<int>& {
        const auto [it, added] = pins.try_emplace({id, input});
        if (added)
            if (const auto node = m_graph.nodes.find(id); node != m_graph.nodes.end()) it->second = pinsOf(node->second, input);
        return it->second;
    };
    std::vector<std::pair<mkkit::NodeLink, Link>> drawn;
    for (const Link& l : m_graph.links) {
        const std::vector<int>&out = pinsAt(l.from, false), &in = pinsAt(l.to, true);
        const auto o = std::find(out.begin(), out.end(), l.out), i = std::find(in.begin(), in.end(), l.in);
        if (o == out.end() || i == in.end()) continue;
        const mkkit::NodeLink link{l.from, static_cast<int>(o - out.begin()), l.to, static_cast<int>(i - in.begin())};
        m_canvas.link(link);
        drawn.push_back({link, l});
    }
    Edit edit = Edit::None;
    const auto addMenu = [this, &edit] {
        int added = 0;
        for (const char* group : {"Input", "Value", "Math", "Pattern"}) {
            if (!ImGui::BeginMenu(tr(group))) continue;
            for (const Kind& k : matgraph::kinds())
                if (std::strcmp(k.group, group) == 0 && ImGui::MenuItem(tr(k.label))) added = m_graph.add(k.key, 0.0f, 0.0f);
            ImGui::EndMenu();
        }
        // Subgraphs that can go here: not this one, nor one that has it inside
        if (ImGui::BeginMenu(tr("Subgraph"))) {
            const std::string self = m_graph.sub ? matgraph::subgraphPath(m_name.substr(0, m_name.size() - 4)) : std::string();
            std::vector<std::string> names;
            std::error_code ec;
            for (fs::directory_iterator it(pathOf(m_folder), ec), end; !ec && it != end; it.increment(ec)) {
                const std::string file = it->path().filename().string();
                if (file.ends_with(matgraph::kSubgraphSuffix)) names.push_back(matgraph::subgraphName(file));
            }
            std::sort(names.begin(), names.end());
            int shown = 0;
            for (const std::string& name : names) {
                const std::string path = matgraph::subgraphPath(name);
                const Graph* found = subgraph(path);
                if (path == self || (found && !self.empty() && matgraph::usesSubgraph(*found, self, m_subgraphs.source()))) continue;
                ++shown;
                if (ImGui::MenuItem(name.c_str())) {
                    added = m_graph.add("subgraph", 0.0f, 0.0f);
                    m_graph.nodes[added].path = path;
                }
            }
            if (!shown) ImGui::TextDisabled("%s", tr("No subgraphs yet: select nodes and make one"));
            ImGui::EndMenu();
        }
        if (m_graph.sub) {
            const matgraph::Interface ports = matgraph::interfaceOf(m_graph);
            if (ImGui::MenuItem(tr("Subgraph input"), nullptr, false, ports.in.size() < matgraph::kPorts)) added = m_graph.add("sub_in", 0.0f, 0.0f);
            if (ImGui::MenuItem(tr("Subgraph output"), nullptr, false, ports.out.size() < matgraph::kPorts)) added = m_graph.add("sub_out", 0.0f, 0.0f);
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
        if (ImGui::MenuItem(tr("Make subgraph"), nullptr, false, some)) edit = Edit::Subgraph;
        return added;
    };
    const mkkit::NodeCanvas::Result done = m_canvas.end(addMenu, m_focused);
    if (const auto it = m_graph.nodes.find(done.picked); it != m_graph.nodes.end() && it->second.kind == "custom") m_codeNode = done.picked;
    if (m_graph.comments.count(done.picked)) m_codeNode = done.picked;
    for (const mkkit::NodeLink& l : done.connected) {
        const std::vector<int>&out = pinsAt(l.from, false), &in = pinsAt(l.to, true);
        if (l.out >= 0 && l.out < static_cast<int>(out.size()) && l.in >= 0 && l.in < static_cast<int>(in.size()))
            m_graph.connect({l.from, out[static_cast<size_t>(l.out)], l.to, in[static_cast<size_t>(l.in)]});
    }
    for (const mkkit::NodeLink& l : done.removedLinks)
        for (const auto& [shown, own] : drawn)
            if (shown == l) std::erase(m_graph.links, own);
    if (const auto it = m_graph.nodes.find(done.picked); it != m_graph.nodes.end() && it->second.kind == "subgraph" && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && m_hovered &&
        !ImGui::IsAnyItemHovered())
        m_open = it->second.path;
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
    if (!readAll(pathOf(m_shader), m_shaderText)) m_shaderText = tr("cannot read the file");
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
    if (m_graph.sub) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", tr("A subgraph: used as one node in other graphs. Saving it updates them."));
        ImGui::PopStyleColor();
    } else drawCost();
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
            setFolder(utf8Of(pathOf(project) / "assets" / "shaders"));
            m_subgraphs.setAssets(utf8Of(pathOf(project) / "assets"));
            drawToolbar(project);
            if (!m_name.empty() && !m_shader.empty()) {
                drawShader(renderer, assets, time);
            } else if (m_name.empty()) {
                ImGui::Spacing();
                ImGui::TextWrapped("%s", tr("A material graph makes a surface shader from connected nodes. Open one above, or type a new name and press + to start."));
                if (!m_notice.empty()) ImGui::TextWrapped("%s", m_notice.c_str());
            } else {
                // A subgraph is shown through its first output
                const Graph view = m_graph.sub ? matgraph::previewOf(m_graph) : Graph();
                const Graph& made = m_graph.sub ? view : m_graph;
                const matgraph::SubgraphSource subgraphs = m_subgraphs.source();
                m_error.clear();
                if (!matgraph::generate(made, m_name, m_code, m_error, nullptr, nullptr, 0, subgraphs)) m_code.clear();
                if (m_revision != m_subgraphs.revision()) m_revision = m_subgraphs.revision(), checkShader();
                const float codeWidth = font * 22.0f;
                m_preview.update(renderer, assets, made, time, subgraphs);
                if (MatPreview::available()) {
                    const Graph costed = m_graph.sub ? matgraph::previewOf(m_graph) : m_graph;
                    m_cost.update(costed, m_last + std::to_string(m_revision), project, subgraphs);
                }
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
                // Opened after the frame is drawn: the nodes on it are this graph's
                if (!m_open.empty()) {
                    const std::string from = m_name, to = matgraph::subgraphName(m_open) + ".sub";
                    if (m_open == matgraph::subgraphPath(matgraph::subgraphName(m_open)) && openGraph(project, to)) m_back.push_back(from);
                    m_open.clear();
                }
            }
        }
    }
    ImGui::End();
}

} // namespace mkrender::tool
