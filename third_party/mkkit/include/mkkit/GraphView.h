#pragma once

// A graph of boxes and lines drawn with Dear ImGui alone (no other library): zoom and pan, boxes with a colored title bar and rows of wrapped
// text, dots to pull lines from, several lines between the same boxes, cycles, and a glow for what is running. The graph is the app's: it gives
// the boxes and links of every frame and does what the result says.
//   if (const mkkit::GraphView::Result done = m_graph.draw("##graph", boxes, links, size, {.menu = [&](const auto& where) { ... }}); ...)
// Boxes nobody moved are placed from left to right along the links (GraphLayout.h). Positions are kept by the box's key, in units of the font
// size, so they look the same at any scale; places() / setPlaces() is the text to keep them in, outside the project's own files
// (build/editor/<name>.places). NodeCanvas.h is for graphs whose boxes hold widgets; this one is for reading long ones.
#include "Style.h"

#include <imgui.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkkit {

// What a color means in every graph of the suite
namespace graph {
ImVec4 event();     // blue: something happened
ImVec4 action();    // green: something is done
ImVec4 talk();      // violet: a conversation
ImVec4 quest();     // amber
ImVec4 condition(); // yellow
ImVec4 problem();   // red
ImVec4 plain();     // gray: everything else
} // namespace graph

struct GraphRow {
    std::string text;         // wrapped; empty: a thin gap
    std::string lead;         // in front of it, in `color` ("Guard")
    std::string note;         // under it, dimmed, one line
    ImVec4 color{0, 0, 0, 0}; // of `lead` and of the bar at the left edge; alpha 0: none
    bool in = false, out = false; // a dot at the left, at the right
    bool dim = false;
    float glow = 0.0f;        // 0..1, this frame
    std::string tooltip;
};

struct GraphBox {
    std::string key;      // stays the same while the graph changes: selection and position go by it
    std::string title;
    std::string badge;    // dimmed, under the title ("x3", a file name); empty: no line for it
    ImVec4 color{0, 0, 0, 0}; // title bar; alpha 0: plain
    bool in = false, out = false; // dots on the title bar
    std::vector<GraphRow> rows;
    float width = 0.0f;   // in font sizes; 0: as wide as its texts, between 7 and 20
    float glow = 0.0f;
    bool dim = false;
    bool dashed = false;  // stands for something that isn't here (another file)
    std::string problem;  // red edge, and the text when the mouse is on it
    std::string tooltip;
};

struct GraphEnd {
    std::string box;
    int row = -1; // -1: the title bar
    bool operator==(const GraphEnd&) const = default;
};

struct GraphLink {
    GraphEnd from, to; // from an `out` dot to an `in` dot
    std::string key;   // optional: the selection goes by it, else by the two ends and the label
    std::string label;
    ImVec4 color{0, 0, 0, 0}; // alpha 0: plain
    float glow = 0.0f;
    bool dashed = false;
    bool fixed = false; // can't be picked or deleted
};

class GraphView {
public:
    // Where a menu opened: on a box, a row or a link, or on the empty canvas (after a pulled line was dropped there: `from`)
    struct Where {
        std::string box;
        int row = -1;
        int link = -1;          // index into the links
        bool pulled = false;
        GraphEnd from;
        bool fromOut = true;    // which dot it was pulled from
        ImVec2 at{};            // for place()
    };
    struct Options {
        std::function<void(const Where&)> menu; // the items of the right-click menu and of a dropped line; none: no menu
        // Whether a line may go there while it is pulled: the dot turns red and nothing is reported when not. None: every in dot
        std::function<bool(const GraphEnd& from, const GraphEnd& to)> allowed;
        bool readOnly = false; // look, move boxes and select, nothing else
        bool miniMap = true;   // shown when not everything fits
    };
    struct Result {
        bool selection = false;   // the user changed it: selected(), selectedRow(), selectedLink()
        bool opened = false;      // double click: openedAt.box empty for the canvas
        Where openedAt;
        bool linked = false;      // a line was pulled from one dot to another
        GraphEnd from, to;
        std::vector<std::string> removed; // boxes, by Delete or Backspace: the app removes them and their links
        int removedLink = -1;
        int removedRow = -1;      // the picked row of the one picked box (removed is empty then)
        bool moved = false;       // a box was let go at a new place: time to keep places()
    };

    // Takes `size` of the window at the cursor
    Result draw(const char* id, const std::vector<GraphBox>& boxes, const std::vector<GraphLink>& links, ImVec2 size, const Options& options);

    // ---- Selection
    const std::set<std::string>& selected() const { return m_selected; }
    std::string selectedBox() const { return m_selected.size() == 1 ? *m_selected.begin() : std::string(); } // "": none or several
    int selectedRow() const { return m_row; }                                                                 // of selectedBox(), -1: the box itself
    const std::string& selectedLink() const { return m_link; }                                                // linkKey(), "" none
    void select(const std::string& box, int row = -1);
    void selectLink(const std::string& key);
    void clearSelection();
    static std::string linkKey(const GraphLink& link);

    // ---- View
    void fit() { m_fit = true; }                                       // everything; stays so until the user moves the view
    void show(const std::string& box) { m_show = box; }                // moves the view there if it isn't in sight
    void zoomTo(const std::string& box) { m_show = box, m_near = true; } // and close enough to read

    // ---- Places
    void place(const std::string& box, ImVec2 at);
    void rename(const std::string& from, const std::string& to); // a key changed: keeps the place and the selection
    void arrange();                                              // forgets every place
    std::string places() const;                                  // one line per box: x y key
    void setPlaces(std::string_view text);
    const std::map<std::string, ImVec2>& placed() const { return m_places; }
    void setPlaced(std::map<std::string, ImVec2> places) { m_places = std::move(places); }

private:
    struct Shape;
    void measure(const std::vector<GraphBox>& boxes, std::vector<Shape>& shapes) const;
    bool layout(const std::vector<GraphLink>& links, std::vector<Shape>& shapes, const std::map<std::string_view, int>& index); // true: places changed

    std::map<std::string, ImVec2> m_places;
    std::vector<ImVec2> m_laid; // the automatic layout, kept while m_laidFor stays the same
    std::size_t m_laidFor = 0;
    std::pair<std::string, ImVec2> m_pending; // place() before any box had one
    std::set<std::string> m_selected;
    std::string m_link;
    int m_row = -1;
    ImVec2 m_pan{};
    float m_zoom = 1.0f;
    bool m_fit = true, m_near = false;
    std::string m_show;
    // what the mouse is doing
    enum class Drag { None, Boxes, Pull, Select, Map };
    Drag m_drag = Drag::None;
    bool m_dragged = false;
    GraphEnd m_from;
    bool m_fromOut = true;
    bool m_keys = false; // the last thing used in the window was the graph
    ImVec2 m_start{};
    std::set<std::string> m_before; // the selection when a frame was begun
    Where m_menu;
};

} // namespace mkkit
