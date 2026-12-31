#pragma once

// The Material Graph window: edits assets/shaders/<name>.matgraph (MatGraph.h) and writes <name>.surface.hlsl beside it on save.
// MkEditor hot reloads that file, so a running editor shows the material as it is saved
#include "MatCost.h"
#include "MatGraph.h"
#include "MatPreview.h"

#include <mkkit/NodeCanvas.h>
#include <mkkit/UndoStack.h>

#include <set>

namespace mkrender::tool {

class MatGraphPanel {
public:
    // project = the folder with mealkit.project ("" without one). open = the window's close button
    void draw(Renderer& renderer, Assets& assets, const std::string& project, f64 time, bool& open);
    void render(Renderer& renderer, LightingModel lighting) { m_preview.render(renderer, lighting); } // inside the frame, with the offscreen targets
    // The window has the keyboard: the scene's shortcuts (Delete, Ctrl+D) stay off; save, undo and redo are the graph's
    bool focused() const { return m_focused; }
    bool openGraph(const std::string& project, const std::string& name); // --graph
    bool hasGraph() const { return !m_name.empty() && m_shader.empty(); }
    void save(); // the graph, and its shader when the graph makes one
    bool canStep(bool back) const { return m_history.canStep(back); }
    void step(bool back); // undo, redo
    bool iconFont = false;

private:
    void drawToolbar(const std::string& project);
    void drawCanvas(Renderer& renderer);
    void drawNode(Renderer& renderer, matgraph::Node& node);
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
    enum class Edit { None, Cut, Copy, Paste, Duplicate, Group, Ungroup };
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
