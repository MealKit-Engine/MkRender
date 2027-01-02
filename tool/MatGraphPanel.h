#pragma once

// The Material Graph window: edits assets/shaders/<name>.matgraph (MatGraph.h) and writes <name>.surface.hlsl beside it on save.
// MkEditor hot reloads that file, so a running editor shows the material as it is saved
#include "MatCost.h"
#include "MatGraph.h"
#include "MatPreview.h"

#include <mkkit/NodeCanvas.h>
#include <mkkit/UndoStack.h>

#include <map>
#include <set>

namespace mkrender::tool {

class MatGraphPanel {
public:
    // project = the folder with mealkit.project ("" without one). open = the window's close button
    void draw(Renderer& renderer, Assets& assets, const std::string& project, f64 time, bool& open);
    void render(Renderer& renderer, LightingModel lighting) { m_preview.render(renderer, lighting); } // inside the frame, with the offscreen targets
    // The window has the keyboard: the scene's shortcuts (Delete, Ctrl+D) stay off; save, undo and redo are the graph's
    bool focused() const { return m_focused; }
    // name = the file without ".matgraph": "rust", or "rust.sub" for a subgraph. Unsaved changes of the one left stay
    bool openGraph(const std::string& project, const std::string& name); // --graph
    bool hasGraph() const { return !m_name.empty() && m_shader.empty(); }
    void save(); // the graph, and its shader when the graph makes one
    bool canStep(bool back) const { return m_history.canStep(back); }
    void step(bool back); // undo, redo
    bool iconFont = false;

private:
    void drawToolbar(const std::string& project);
    // Subgraphs (MatGraph.h): the open file may be one (m_graph.sub)
    struct Document {
        matgraph::Graph graph;
        std::string last, saved;
        mkkit::History<std::string> history;
    };
    std::map<std::string, Document> m_unsaved; // graphs left with unsaved changes, by name
    std::vector<std::string> m_back;           // the graphs a subgraph was opened from
    matgraph::SubgraphFiles m_subgraphs;
    unsigned m_revision = 0; // of m_subgraphs, when m_stale was looked at
    bool m_stale = false;    // the shader on disk is not what the saved graph makes now
    void setFolder(const std::string& folder); // the shaders folder: another project forgets what was kept
    void keep();             // before another file takes the place of the open one
    void create(const std::string& name, const matgraph::Graph& graph);
    void checkShader();
    void drawSubgraphNode(Renderer& renderer, matgraph::Node& node);
    void drawPortNode(matgraph::Node& node);
    const matgraph::Graph* subgraph(const std::string& path); // nullptr: missing or damaged
    // The canvas numbers a node's pins from 0; a subgraph node's links go by port
    std::vector<int> pinsOf(const matgraph::Node& node, bool input);
    std::string freeSubgraphName() const;
    void makeSubgraph(); // of the selection
    std::string m_open; // a subgraph to open once this frame is drawn
    void drawCanvas(Renderer& renderer);
    void drawNode(Renderer& renderer, matgraph::Node& node);
    void drawCostAndPreview(Renderer& renderer, const matgraph::Node& node, float width);
    void drawCode(Renderer& renderer);
    void drawCustom();
    void openShader(const std::string& project, const std::string& name); // a hand-written one, to look at
    void drawShader(Renderer& renderer, Assets& assets, f64 time);
    std::string m_shader, m_shaderText; // the hand-written file on screen ("" = a graph)
    int m_codeNode = 0; // the custom node or comment whose text is shown
    MatPreview m_preview;
    MatCost m_cost; // after m_preview: its compile ends before the preview removes the temp folder
    void drawCost();
    // Comments, groups and the clipboard
    enum class Edit { None, Cut, Copy, Paste, Duplicate, Group, Ungroup, Subgraph };
    void drawGroups();
    void apply(Edit edit);
    void drawNote(); // the text of the comment or the name of the group picked last
    std::vector<int> m_selection; // the selected nodes and comments
    std::vector<int> m_pick;      // to be selected once they are drawn
    int m_group = -1;             // the group whose name is shown
    bool m_deselect = false, m_hovered = false; // m_hovered: the mouse is over the canvas, at m_mouse (graph units)
    float m_mouse[2] = {};
    void reset(const matgraph::Graph& graph);

    mkkit::NodeCanvas m_canvas;
    matgraph::Graph m_graph;
    std::string m_folder, m_name; // assets/shaders, and the open graph's name ("" = none)
    std::string m_last, m_saved;  // the graph as of the last finished change, and as on disk
    mkkit::History<std::string> m_history;
    std::string m_code, m_error, m_notice;
    char m_newName[48] = "";
    float m_addX = 0.0f, m_addY = 0.0f;
    bool m_place = false; // node positions go from the graph to imnodes this frame
    bool m_focused = false;
    std::set<int> m_closed; // nodes whose preview is folded (not saved)
    int m_shown = 0; // frames since the window opened, up to 3
};

} // namespace mkrender::tool
