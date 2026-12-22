#include "MatGraphPanel.h"

#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>

#include <imgui.h>
#include <imgui_internal.h> // ImGui::GetCurrentContext for imnodes
#include <imnodes.h>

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

// Node positions are kept in 16 px font units, so a graph looks the same at any UI scale
float unit() { return ImGui::GetFontSize() / 16.0f; }

// Pin ids for imnodes: node * 64 + pin, outputs from 32
constexpr int kPins = 64, kOutputs = 32;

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

MatGraphPanel::~MatGraphPanel() {
    if (!m_editor) return;
    ImNodes::EditorContextFree(m_editor);
    ImNodes::DestroyContext();
}

void MatGraphPanel::reset(const Graph& graph) {
    m_graph = graph;
    m_last = matgraph::save(graph);
    m_undo.clear();
    m_redo.clear();
    m_notice.clear();
    m_place = true;
    m_closed.clear();
    m_codeNode = 0;
    for (const auto& [id, n] : m_graph.nodes)
        if (n.kind == "custom" && !m_codeNode) m_codeNode = id;
}

void MatGraphPanel::openShader(const std::string& project, const std::string& name) {
    m_folder = (fs::path(project) / "assets" / "shaders").string();
    m_shader = (fs::path(m_folder) / (name + ".surface.hlsl")).string();
    m_name = name;
    m_notice.clear();
    m_undo.clear();
    m_redo.clear();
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

void MatGraphPanel::step(std::vector<std::string>& from, std::vector<std::string>& to) {
    if (from.empty()) return;
    Graph graph;
    std::string error;
    if (!matgraph::load(from.back(), graph, error)) return;
    to.push_back(m_last);
    m_last = from.back();
    from.pop_back();
    m_graph = graph;
    m_place = true;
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
    ImGui::BeginDisabled(m_undo.empty());
    if (mkkit::iconButton(kIconDiscard, tr("Undo"), {.iconFont = iconFont})) step(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_redo.empty());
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
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", tr("Right click: add a node. Delete: remove the selection."));
}

void MatGraphPanel::drawNode(Renderer& renderer, Node& n) {
    const Kind& k = *matgraph::findKind(n.kind);
    const float width = ImGui::GetFontSize() * 8.0f;
    ImNodes::BeginNode(n.id);
    ImNodes::BeginNodeTitleBar();
    ImGui::TextUnformatted(tr(k.label));
    ImNodes::EndNodeTitleBar();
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
        ImNodes::BeginInputAttribute(n.id * kPins + pin);
        ImGui::TextUnformatted(k.in[i].name);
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
        ImNodes::EndInputAttribute();
    }
    for (size_t o = 0; o < k.out.size(); ++o) {
        ImNodes::BeginOutputAttribute(n.id * kPins + kOutputs + static_cast<int>(o));
        ImGui::Indent(width - ImGui::CalcTextSize(k.out[o].name).x);
        ImGui::TextUnformatted(k.out[o].name);
        ImGui::Unindent(width - ImGui::CalcTextSize(k.out[o].name).x);
        ImNodes::EndOutputAttribute();
    }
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
    ImNodes::EndNode();
}

void MatGraphPanel::drawCanvas(Renderer& renderer) {
    ImNodes::EditorContextSet(m_editor);
    ImNodes::BeginNodeEditor();
    for (auto& [id, n] : m_graph.nodes) {
        if (m_place) ImNodes::SetNodeGridSpacePos(id, ImVec2(n.x * unit(), n.y * unit()));
        drawNode(renderer, n);
    }
    for (size_t i = 0; i < m_graph.links.size(); ++i) {
        const Link& l = m_graph.links[i];
        ImNodes::Link(static_cast<int>(i), l.from * kPins + kOutputs + l.out, l.to * kPins + l.in);
    }

    const bool hovered = ImNodes::IsEditorHovered();
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("add");
    if (ImGui::BeginPopup("add")) {
        if (ImGui::IsWindowAppearing()) {
            m_addX = ImGui::GetMousePosOnOpeningCurrentPopup().x;
            m_addY = ImGui::GetMousePosOnOpeningCurrentPopup().y;
        }
        for (const char* group : {"Input", "Value", "Math", "Pattern"}) {
            if (!ImGui::BeginMenu(tr(group))) continue;
            for (const Kind& k : matgraph::kinds()) {
                if (std::strcmp(k.group, group) != 0 || !ImGui::MenuItem(tr(k.label))) continue;
                const int id = m_graph.add(k.key, 0.0f, 0.0f);
                ImNodes::SetNodeScreenSpacePos(id, ImVec2(m_addX, m_addY));
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    ImNodes::MiniMap(0.15f, ImNodesMiniMapLocation_BottomRight);
    ImNodes::EndNodeEditor();
    m_place = false;

    if (ImNodes::NumSelectedNodes() == 1) {
        int picked = 0;
        ImNodes::GetSelectedNodes(&picked);
        const auto it = m_graph.nodes.find(picked);
        if (it != m_graph.nodes.end() && it->second.kind == "custom") m_codeNode = picked;
    }

    int start = 0, end = 0;
    if (ImNodes::IsLinkCreated(&start, &end)) {
        if (start % kPins < kOutputs) std::swap(start, end);
        m_graph.connect({start / kPins, start % kPins - kOutputs, end / kPins, end % kPins});
    }
    if (m_focused && !ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
        std::vector<int> links(static_cast<size_t>(ImNodes::NumSelectedLinks()));
        std::vector<int> nodes(static_cast<size_t>(ImNodes::NumSelectedNodes()));
        if (!links.empty()) ImNodes::GetSelectedLinks(links.data());
        if (!nodes.empty()) ImNodes::GetSelectedNodes(nodes.data());
        std::sort(links.rbegin(), links.rend()); // from the back: the ids are indices
        for (const int i : links)
            if (i >= 0 && i < static_cast<int>(m_graph.links.size())) m_graph.links.erase(m_graph.links.begin() + i);
        for (const int id : nodes) m_graph.remove(id);
        ImNodes::ClearNodeSelection();
        ImNodes::ClearLinkSelection();
    }
    for (auto& [id, n] : m_graph.nodes) {
        const ImVec2 at = ImNodes::GetNodeGridSpacePos(id);
        n.x = std::round(at.x / unit());
        n.y = std::round(at.y / unit());
    }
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
        if (over) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.35f, 1.0f));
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
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", m_error.c_str());
        ImGui::PopStyleColor();
    }
    if (!m_notice.empty()) ImGui::TextWrapped("%s", m_notice.c_str());
    drawCost();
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
            if (!m_editor) {
                ImNodes::SetImGuiContext(ImGui::GetCurrentContext());
                ImNodes::CreateContext();
                m_editor = ImNodes::EditorContextCreate();
                ImNodes::GetIO().EmulateThreeButtonMouse.Modifier = &ImGui::GetIO().KeyAlt;
            }
            // Another project: its graphs are not this one's
            if (!m_name.empty() && fs::path(m_folder) != fs::path(project) / "assets" / "shaders") m_name.clear(), m_shader.clear();
            drawToolbar(project);
            if (!m_name.empty() && !m_shader.empty()) {
                drawShader(renderer, assets, time);
            } else if (m_name.empty()) {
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
                        m_undo.push_back(std::move(m_last));
                        if (m_undo.size() > 200) m_undo.erase(m_undo.begin());
                        m_redo.clear();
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
