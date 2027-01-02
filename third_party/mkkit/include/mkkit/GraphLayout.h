#pragma once

// Places the boxes of a node graph in columns from left to right: what leads to a box stands left of it. No Dear ImGui.
//   const std::vector<mkkit::LayoutPoint> at = mkkit::layoutGraph(boxes, links); // the top left corner of each box
// Links may form cycles, repeat, or lead from a box to itself. The same input always gives the same places. Boxes that aren't linked with
// each other stand in separate groups, one below the other, in the order of their first box.
#include <vector>

namespace mkkit {

struct LayoutBox {
    float w = 0, h = 0;
};
struct LayoutPoint {
    float x = 0, y = 0;
};

struct LayoutLink {
    int from = 0, to = 0;         // places in the boxes; a link to a place outside is left out
    float fromY = 0, toY = 0;     // where it leaves and arrives, down from the top of each box
};

struct LayoutStyle { // in font sizes, like the boxes of GraphView.h
    float columnGap = 5, rowGap = 1.5f;
    float groupGap = 3; // between groups of linked boxes
};

std::vector<LayoutPoint> layoutGraph(const std::vector<LayoutBox>& boxes, const std::vector<LayoutLink>& links, const LayoutStyle& style = {});

} // namespace mkkit
