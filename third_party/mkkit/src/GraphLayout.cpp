#include "mkkit/GraphLayout.h"

#include <algorithm>
#include <cstddef>

namespace mkkit {
namespace {

using Lists = std::vector<std::vector<int>>;

struct End { // a link seen from one of its boxes
    int box;
    float here, there; // its height in this box and in the other
};

std::size_t at(int i) { return static_cast<std::size_t>(i); }

// Linked boxes, in the order of the first box of each group
std::vector<std::vector<int>> groupsOf(int count, const Lists& out, const Lists& in) {
    std::vector<std::vector<int>> groups;
    std::vector<char> seen(at(count), 0);
    for (int first = 0; first < count; ++first) {
        if (seen[at(first)]) continue;
        std::vector<int> group{first};
        seen[at(first)] = 1;
        for (std::size_t i = 0; i < group.size(); ++i)
            for (const Lists* side : {&out, &in})
                for (const int next : (*side)[at(group[i])])
                    if (!seen[at(next)]) {
                        seen[at(next)] = 1;
                        group.push_back(next);
                    }
        std::sort(group.begin(), group.end());
        groups.push_back(std::move(group));
    }
    return groups;
}

// Every box's column: the longest way to it, over the links that don't close a cycle
std::vector<int> columnsOf(int count, const Lists& out, const Lists& in) {
    std::vector<char> state(at(count), 0); // 0 new, 1 on the current way, 2 done
    std::vector<int> finished;
    Lists forward(at(count));
    const auto walk = [&](int start) {
        if (state[at(start)]) return;
        std::vector<std::pair<int, std::size_t>> way{{start, 0}}; // no recursion: a story can be thousands of boxes long
        state[at(start)] = 1;
        while (!way.empty()) {
            const int box = way.back().first;
            if (way.back().second == out[at(box)].size()) {
                state[at(box)] = 2;
                finished.push_back(box);
                way.pop_back();
                continue;
            }
            const int next = out[at(box)][way.back().second++];
            if (state[at(next)] == 1) continue; // closes a cycle
            forward[at(box)].push_back(next);
            if (state[at(next)] == 0) {
                state[at(next)] = 1;
                way.push_back({next, 0});
            }
        }
    };
    for (int i = 0; i < count; ++i)
        if (in[at(i)].empty()) walk(i); // where things start stands left
    for (int i = 0; i < count; ++i) walk(i);

    std::vector<int> column(at(count), 0);
    for (std::size_t i = finished.size(); i-- > 0;)
        for (const int next : forward[at(finished[i])]) column[at(next)] = std::max(column[at(next)], column[at(finished[i])] + 1);
    return column;
}

} // namespace

std::vector<LayoutPoint> layoutGraph(const std::vector<LayoutBox>& boxes, const std::vector<LayoutLink>& links, const LayoutStyle& style) {
    const int count = static_cast<int>(boxes.size());
    std::vector<LayoutPoint> places(boxes.size());
    Lists out(at(count)), in(at(count));
    std::vector<std::vector<End>> outEnds(at(count)), inEnds(at(count));
    for (const auto& [from, to, fromY, toY] : links) {
        if (from < 0 || to < 0 || from >= count || to >= count || from == to) continue;
        outEnds[at(from)].push_back({to, fromY, toY});
        inEnds[at(to)].push_back({from, toY, fromY});
        std::vector<int>& next = out[at(from)];
        if (std::find(next.begin(), next.end(), to) != next.end()) continue;
        next.push_back(to);
        in[at(to)].push_back(from);
    }
    const std::vector<int> column = columnsOf(count, out, in);

    float top = 0;
    for (const std::vector<int>& group : groupsOf(count, out, in)) {
        int last = 0;
        for (const int box : group) last = std::max(last, column[at(box)]);
        Lists columns(at(last) + 1);
        for (const int box : group) columns[at(column[at(box)])].push_back(box);

        // Fewer crossings: a few times back and forth, each column in the order of the mean row of what its boxes are linked to
        std::vector<float> row(at(count), 0);
        const auto number = [&](const std::vector<int>& list) {
            for (std::size_t i = 0; i < list.size(); ++i) row[at(list[i])] = static_cast<float>(i) - static_cast<float>(list.size() - 1) * 0.5f;
        };
        for (const std::vector<int>& list : columns) number(list);
        const auto order = [&](std::vector<int>& list, const std::vector<std::vector<End>>& side) {
            std::vector<std::pair<float, int>> keys;
            for (const int box : list) {
                float sum = 0;
                for (const End& end : side[at(box)]) sum += row[at(end.box)] + (end.there - end.here) / std::max(boxes[at(end.box)].h, 1.0f); // by row of a box too
                keys.push_back({side[at(box)].empty() ? row[at(box)] : sum / static_cast<float>(side[at(box)].size()), box});
            }
            std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (std::size_t i = 0; i < list.size(); ++i) list[i] = keys[i].second;
            number(list);
        };
        for (int pass = 0; pass < 4; ++pass) {
            for (std::size_t c = 1; c < columns.size(); ++c) order(columns[c], inEnds);
            for (std::size_t c = columns.size() - 1; c-- > 0;) order(columns[c], outEnds);
        }

        // Each box as near as it can to where its links run level, without overlap, then the column moved back by the mean shift
        float x = 0, highest = 0, lowest = 0;
        for (std::size_t c = 0; c < columns.size(); ++c) {
            float width = 0, shift = 0, free = 0;
            for (std::size_t i = 0; i < columns[c].size(); ++i) {
                const LayoutBox& size = boxes[at(columns[c][i])];
                LayoutPoint& box = places[at(columns[c][i])];
                float want = free;
                int known = 0;
                float sum = 0;
                for (const End& end : inEnds[at(columns[c][i])])
                    if (column[at(end.box)] < static_cast<int>(c)) sum += places[at(end.box)].y + end.there - end.here, ++known;
                if (known) want = sum / static_cast<float>(known);
                box.x = x;
                box.y = i == 0 ? want : std::max(want, free);
                shift += box.y - want;
                free = box.y + size.h + style.rowGap;
                width = std::max(width, size.w);
            }
            shift /= static_cast<float>(std::max<std::size_t>(columns[c].size(), 1));
            for (const int i : columns[c]) {
                LayoutPoint& box = places[at(i)];
                box.y -= shift;
                const float end = box.y + boxes[at(i)].h;
                highest = c == 0 && i == columns[c].front() ? box.y : std::min(highest, box.y);
                lowest = c == 0 && i == columns[c].front() ? end : std::max(lowest, end);
            }
            x += width + style.columnGap;
        }
        for (const int i : group) places[at(i)].y += top - highest;
        top += lowest - highest + style.groupGap;
    }
    return places;
}

} // namespace mkkit
