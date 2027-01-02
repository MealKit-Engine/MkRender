#include "mkkit/GraphView.h"

#include "mkkit/GraphLayout.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

namespace mkkit {

namespace graph {
// OKLCH like the tokens: one lightness per theme, so no kind is louder than another
namespace {
ImVec4 pick(unsigned dark, unsigned light) { return rgb(colors().light ? light : dark); }
} // namespace
ImVec4 event() { return pick(0x5B93F0, 0x2F62C4); }
ImVec4 action() { return pick(0x3FAE72, 0x1B7A48); }
ImVec4 talk() { return pick(0xA47CEB, 0x7646C4); }
ImVec4 quest() { return pick(0xD98A3A, 0xA65A0A); }
ImVec4 condition() { return pick(0xCDB23C, 0x857000); }
ImVec4 problem() { return danger(); }
ImVec4 plain() { return gray(8); }
} // namespace graph

namespace {

// In font sizes times the zoom
constexpr float kTitle = 2.0f, kBadge = 1.15f, kLine = 1.25f, kPadX = 0.8f, kPadY = 0.35f, kGapRow = 0.5f, kFoot = 0.3f;
constexpr float kWidthMin = 7.0f, kWidthMax = 20.0f, kDot = 0.32f, kGrab = 0.75f, kLabelMax = 14.0f, kNoteSize = 0.85f;
constexpr float kZoomMin = 0.12f, kZoomMax = 2.5f, kColumnGap = 5.0f;

bool inside(const ImVec2& p, const ImVec2& a, const ImVec2& b) { return p.x >= a.x && p.x < b.x && p.y >= a.y && p.y < b.y; }
bool meets(const ImVec2& a0, const ImVec2& a1, const ImVec2& b0, const ImVec2& b1) { return a0.x < b1.x && a1.x > b0.x && a0.y < b1.y && a1.y > b0.y; }
ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) { return ImLerp(a, b, std::clamp(t, 0.0f, 1.0f)); }
ImVec4 faded(ImVec4 c, float alpha) {
    c.w *= alpha;
    return c;
}

float textEms(const char* begin, const char* end = nullptr) {
    const float size = ImGui::GetFontSize();
    return ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, begin, end).x / size;
}

// As much of a text as fits, with "..." when it doesn't
std::string fitted(const std::string& text, float ems) {
    if (textEms(text.c_str()) <= ems) return text;
    const char* rest = nullptr;
    const float size = ImGui::GetFontSize();
    ImGui::GetFont()->CalcTextSizeA(size, std::max(ems - textEms("..."), 0.0f) * size, 0.0f, text.c_str(), nullptr, &rest);
    return std::string(text.c_str(), rest) + "...";
}

struct Curve {
    ImVec2 a, b, c, d;
};

// From the right side of one box to the left side of another. One that goes back leaves and arrives the same way, in a wide turn
Curve curveOf(ImVec2 a, ImVec2 d, float em) {
    const float dx = d.x - a.x, dy = std::fabs(d.y - a.y);
    const float pull = dx > 0.0f ? std::clamp(dx * 0.5f, 1.2f * em, 9.0f * em) : std::clamp(-dx * 0.35f + dy * 0.25f, 3.0f * em, 14.0f * em);
    return {a, ImVec2(a.x + pull, a.y), ImVec2(d.x - pull, d.y), d};
}

} // namespace

// A box as it is this frame, in font sizes
struct GraphView::Shape {
    struct Line {
        std::size_t begin = 0, end = 0;
    };
    struct Row {
        float y = 0.0f, h = 0.0f; // from the top of the box
        float lead = 0.0f;        // width of the lead in front of the first line
        std::vector<Line> lines;
    };
    const GraphBox* box = nullptr;
    ImVec2 at{}, size{};
    float head = 0.0f;
    std::vector<Row> rows;
    float dotY(int row) const { return row < 0 || row >= static_cast<int>(rows.size()) ? kTitle * 0.5f : rows[static_cast<std::size_t>(row)].y + rows[static_cast<std::size_t>(row)].h * 0.5f; }
};

void GraphView::measure(const std::vector<GraphBox>& boxes, std::vector<Shape>& shapes) const {
    shapes.resize(boxes.size());
    ImFont* const font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const GraphBox& b = boxes[i];
        Shape& s = shapes[i];
        s.box = &b;
        float width = b.width;
        if (width <= 0.0f) {
            width = std::max(textEms(b.title.c_str()), textEms(b.badge.c_str()) * kNoteSize);
            for (const GraphRow& r : b.rows) width = std::max({width, textEms(r.lead.c_str()) + (r.lead.empty() ? 0.0f : 0.5f) + textEms(r.text.c_str()), textEms(r.note.c_str()) * kNoteSize});
            width = std::clamp(width + kPadX * 2.0f, kWidthMin, kWidthMax);
        }
        s.head = kTitle + (b.badge.empty() ? 0.0f : kBadge);
        float y = s.head;
        const float room = width - kPadX * 2.0f;
        for (const GraphRow& r : b.rows) {
            Shape::Row row;
            row.y = y;
            if (r.text.empty() && r.lead.empty() && r.note.empty()) {
                row.h = kGapRow;
            } else {
                row.lead = r.lead.empty() ? 0.0f : std::min(textEms(r.lead.c_str()) + 0.5f, room);
                const char *const begin = r.text.c_str(), *const end = begin + r.text.size();
                float first = room - row.lead;
                if (first < 3.0f) { // the text starts under a long lead
                    row.lines.push_back({});
                    first = room;
                }
                for (const char* p = begin; p < end;) {
                    const char* stop = font->CalcWordWrapPosition(size, p, end, std::max(row.lines.empty() ? first : room, 1.0f) * size);
                    if (stop == p) stop = p + 1;
                    while (stop < end && (static_cast<unsigned char>(*stop) & 0xC0) == 0x80) ++stop; // never inside a letter
                    row.lines.push_back({static_cast<std::size_t>(p - begin), static_cast<std::size_t>(stop - begin)});
                    p = stop;
                    while (p < end && *p == ' ') ++p;
                    if (p < end && *p == '\n') ++p;
                }
                const float lines = static_cast<float>(std::max<std::size_t>(row.lines.size(), r.text.empty() && r.lead.empty() ? 0 : 1));
                row.h = lines * kLine + (r.note.empty() ? 0.0f : kBadge) + kPadY * 2.0f;
            }
            y += row.h;
            s.rows.push_back(std::move(row));
        }
        s.size = ImVec2(width, y + (b.rows.empty() ? 0.0f : kFoot));
    }
}

bool GraphView::layout(const std::vector<GraphLink>& links, std::vector<Shape>& shapes, const std::map<std::string_view, int>& index) {
    const auto find = [&](const std::string& key) {
        const auto it = index.find(key);
        return it == index.end() ? -1 : it->second;
    };
    std::vector<char> known(shapes.size(), 0);
    std::size_t placed = 0;
    for (std::size_t i = 0; i < shapes.size(); ++i)
        if (const auto it = m_places.find(shapes[i].box->key); it != m_places.end()) shapes[i].at = it->second, known[i] = 1, ++placed;
    if (placed == shapes.size()) return false;

    if (placed == 0) { // all of it, and again only when a size or a link changed
        std::vector<LayoutBox> in;
        std::vector<LayoutLink> between;
        std::size_t hash = shapes.size();
        const auto add = [&](float v) { hash = hash * 1099511628211ull + std::hash<int>{}(static_cast<int>(std::lround(v * 64.0f))); };
        for (const Shape& s : shapes) {
            in.push_back({s.size.x, s.size.y});
            add(s.size.x), add(s.size.y);
        }
        for (const GraphLink& l : links) {
            const int a = find(l.from.box), b = find(l.to.box);
            if (a < 0 || b < 0) continue;
            between.push_back({a, b, shapes[static_cast<std::size_t>(a)].dotY(l.from.row), shapes[static_cast<std::size_t>(b)].dotY(l.to.row)});
            add(static_cast<float>(a)), add(static_cast<float>(b)), add(between.back().fromY), add(between.back().toY);
        }
        if (hash != m_laidFor || m_laid.size() != shapes.size()) {
            m_laid.clear();
            for (const LayoutPoint& p : layoutGraph(in, between)) m_laid.push_back(ImVec2(p.x, p.y));
            m_laidFor = hash;
        }
        for (std::size_t i = 0; i < shapes.size(); ++i) shapes[i].at = m_laid[i];
        return false;
    }

    // Some were moved and these are new: beside a box they are linked with, below what is already there
    ImVec2 low(FLT_MAX, -FLT_MAX);
    for (std::size_t i = 0; i < shapes.size(); ++i)
        if (known[i]) low = ImVec2(std::min(low.x, shapes[i].at.x), std::max(low.y, shapes[i].at.y + shapes[i].size.y));
    for (std::size_t left = shapes.size() - placed; left > 0; --left) {
        std::size_t pick = shapes.size();
        ImVec2 at(low.x, low.y + 2.0f);
        for (const GraphLink& l : links) {
            const int a = find(l.from.box), b = find(l.to.box);
            if (a < 0 || b < 0 || known[static_cast<std::size_t>(a)] == known[static_cast<std::size_t>(b)]) continue;
            const Shape &from = shapes[static_cast<std::size_t>(a)], &to = shapes[static_cast<std::size_t>(b)];
            if (known[static_cast<std::size_t>(a)]) pick = static_cast<std::size_t>(b), at = ImVec2(from.at.x + from.size.x + kColumnGap, from.at.y + from.dotY(l.from.row) - to.dotY(l.to.row));
            else pick = static_cast<std::size_t>(a), at = ImVec2(to.at.x - from.size.x - kColumnGap, to.at.y + to.dotY(l.to.row) - from.dotY(l.from.row));
            break;
        }
        if (pick == shapes.size()) pick = static_cast<std::size_t>(std::find(known.begin(), known.end(), char{0}) - known.begin());
        Shape& s = shapes[pick];
        for (bool again = true; again;) {
            again = false;
            for (std::size_t i = 0; i < shapes.size(); ++i) {
                const Shape& o = shapes[i];
                if (!known[i] || !meets(at, ImVec2(at.x + s.size.x, at.y + s.size.y), ImVec2(o.at.x - 0.5f, o.at.y - 0.5f), ImVec2(o.at.x + o.size.x + 0.5f, o.at.y + o.size.y + 0.5f))) continue;
                at.y = o.at.y + o.size.y + 1.0f;
                again = true;
            }
        }
        s.at = at;
        known[pick] = 1;
        low.y = std::max(low.y, at.y + s.size.y);
        m_places[s.box->key] = at;
    }
    return true;
}

std::string GraphView::linkKey(const GraphLink& link) {
    if (!link.key.empty()) return link.key;
    return link.from.box + "\n" + std::to_string(link.from.row) + "\n" + link.to.box + "\n" + std::to_string(link.to.row) + "\n" + link.label;
}

void GraphView::select(const std::string& box, int row) {
    m_selected = {box};
    m_row = row;
    m_link.clear();
}
void GraphView::selectLink(const std::string& key) {
    clearSelection();
    m_link = key;
}
void GraphView::clearSelection() {
    m_selected.clear();
    m_row = -1;
    m_link.clear();
}

void GraphView::place(const std::string& box, ImVec2 at) {
    // In a layout nobody touched it would be the only one with a place, and the others would be put around it
    if (m_places.empty()) m_pending = {box, at};
    else m_places[box] = at;
}
void GraphView::rename(const std::string& from, const std::string& to) {
    if (from == to) return;
    if (const auto it = m_places.find(from); it != m_places.end()) {
        const ImVec2 at = it->second;
        m_places.erase(it);
        m_places[to] = at;
    }
    if (m_selected.erase(from)) m_selected.insert(to);
}
void GraphView::arrange() {
    m_places.clear();
    m_laidFor = 0;
    m_fit = true;
}

std::string GraphView::places() const {
    std::string out;
    for (const auto& [key, at] : m_places) {
        char line[64];
        std::snprintf(line, sizeof(line), "%.2f %.2f ", static_cast<double>(at.x), static_cast<double>(at.y));
        out += line + key + "\n";
    }
    return out;
}
void GraphView::setPlaces(std::string_view text) {
    m_places.clear();
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string line(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        ImVec2 at;
        int used = 0;
        if (std::sscanf(line.c_str(), "%f %f %n", &at.x, &at.y, &used) == 2 && used > 0 && static_cast<std::size_t>(used) < line.size() && std::isfinite(at.x) && std::isfinite(at.y))
            m_places[line.substr(static_cast<std::size_t>(used))] = at;
    }
    m_laidFor = 0;
}

GraphView::Result GraphView::draw(const char* id, const std::vector<GraphBox>& boxes, const std::vector<GraphLink>& links, ImVec2 size, const Options& options) {
    Result result;
    size = ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f));
    const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + size.x, at.y + size.y);
    ImGui::PushID(id);
    ImGui::InvisibleButton("##canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive(), window = ImGui::IsWindowFocused();
    // Keys are the graph's after a click in it, until something else of the window is used: Delete right after a search must not delete boxes
    if (active) m_keys = true;
    else if (window && ImGui::IsAnyItemActive()) m_keys = false;
    const bool focused = m_keys && (window || ImGui::IsItemFocused());
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const float font = ImGui::GetFontSize();

    // ---- Where everything is
    std::vector<Shape> shapes;
    measure(boxes, shapes);
    std::map<std::string_view, int> index;
    for (std::size_t i = 0; i < boxes.size(); ++i) index.emplace(boxes[i].key, static_cast<int>(i));
    const auto find = [&](const std::string& key) {
        const auto it = index.find(key);
        return it == index.end() ? -1 : it->second;
    };
    if (layout(links, shapes, index)) result.moved = true;
    if (!m_pending.first.empty()) {
        if (const int i = find(m_pending.first); i >= 0) {
            for (const Shape& s : shapes) m_places.emplace(s.box->key, s.at);
            m_places[m_pending.first] = shapes[static_cast<std::size_t>(i)].at = m_pending.second;
            result.moved = true;
        }
        m_pending = {};
    }
    std::erase_if(m_selected, [&](const std::string& key) { return find(key) < 0; });
    if (m_selected.size() != 1) m_row = -1;
    else if (m_row >= static_cast<int>(boxes[static_cast<std::size_t>(find(*m_selected.begin()))].rows.size())) m_row = -1;

    ImVec2 low(FLT_MAX, FLT_MAX), high(-FLT_MAX, -FLT_MAX);
    for (const Shape& s : shapes) low = ImMin(low, s.at), high = ImMax(high, ImVec2(s.at.x + s.size.x, s.at.y + s.size.y));
    if (shapes.empty()) low = ImVec2(0, 0), high = ImVec2(1, 1);

    // ---- View
    if (m_fit && !shapes.empty()) {
        const float margin = 1.5f;
        m_zoom = std::clamp(std::min(size.x / ((high.x - low.x + margin * 2.0f) * font), size.y / ((high.y - low.y + margin * 2.0f) * font)), kZoomMin, 1.0f);
        m_pan = ImVec2((size.x - (low.x + high.x) * font * m_zoom) * 0.5f, (size.y - (low.y + high.y) * font * m_zoom) * 0.5f);
    }
    if (!m_show.empty()) {
        if (const int i = find(m_show); i >= 0) {
            const Shape& s = shapes[static_cast<std::size_t>(i)];
            if (m_near) m_zoom = std::clamp(m_zoom, 0.85f, 1.25f);
            const float em = font * m_zoom;
            const ImVec2 a(m_pan.x + s.at.x * em, m_pan.y + s.at.y * em), b(a.x + s.size.x * em, a.y + s.size.y * em);
            if (m_near || a.x < 0.0f || a.y < 0.0f || b.x > size.x || b.y > size.y)
                m_pan = ImVec2(size.x * 0.5f - (s.at.x + s.size.x * 0.5f) * em, std::min(size.y * 0.5f - (s.at.y + s.size.y * 0.5f) * em, size.y * 0.5f - s.at.y * em));
            m_fit = false;
            m_show.clear(), m_near = false;
        }
    }
    if (hovered && io.MouseWheel != 0.0f) { // about the mouse
        const float zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), kZoomMin, kZoomMax);
        const ImVec2 m(mouse.x - at.x, mouse.y - at.y);
        m_pan = ImVec2(m.x - (m.x - m_pan.x) * zoom / m_zoom, m.y - (m.y - m_pan.y) * zoom / m_zoom);
        m_zoom = zoom, m_fit = false;
    }
    if (active && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)))
        m_pan = ImVec2(m_pan.x + io.MouseDelta.x, m_pan.y + io.MouseDelta.y), m_fit = false;
    const float em = font * m_zoom;
    const auto screen = [&](ImVec2 p) { return ImVec2(at.x + m_pan.x + p.x * em, at.y + m_pan.y + p.y * em); };
    const auto world = [&](ImVec2 p) { return ImVec2((p.x - at.x - m_pan.x) / em, (p.y - at.y - m_pan.y) / em); };
    const auto dotAt = [&](const Shape& s, int row, bool out) { return screen(ImVec2(s.at.x + (out ? s.size.x : 0.0f), s.at.y + s.dotY(row))); };

    // ---- Small map
    const bool whole = screen(low).x >= at.x && screen(low).y >= at.y && screen(high).x <= end.x && screen(high).y <= end.y;
    const ImVec2 mapSize(std::min(font * 11.0f, size.x * 0.3f), std::min(font * 7.5f, size.y * 0.3f));
    const ImVec2 mapAt(end.x - mapSize.x - font * 0.6f, end.y - mapSize.y - font * 0.6f), mapEnd(mapAt.x + mapSize.x, mapAt.y + mapSize.y);
    const bool map = options.miniMap && !whole && !shapes.empty() && size.x > font * 24.0f && size.y > font * 16.0f;
    const float mapScale = std::min(mapSize.x / (high.x - low.x + 2.0f), mapSize.y / (high.y - low.y + 2.0f));
    const ImVec2 mapOrigin((mapAt.x + mapEnd.x - (low.x + high.x) * mapScale) * 0.5f, (mapAt.y + mapEnd.y - (low.y + high.y) * mapScale) * 0.5f);
    const bool onMap = map && hovered && inside(mouse, mapAt, mapEnd);

    // ---- Links, as curves
    struct Wire {
        Curve curve{};
        bool there = false;
        ImVec2 labelAt{}, labelEnd{};
        std::string label;
    };
    std::vector<Wire> wires(links.size());
    std::vector<std::pair<ImVec2, ImVec2>> taken;
    for (std::size_t i = 0; i < links.size(); ++i) {
        const int a = find(links[i].from.box), b = find(links[i].to.box);
        if (a < 0 || b < 0) continue;
        Wire& w = wires[i];
        w.there = true;
        w.curve = curveOf(dotAt(shapes[static_cast<std::size_t>(a)], links[i].from.row, true), dotAt(shapes[static_cast<std::size_t>(b)], links[i].to.row, false), em);
        if (links[i].label.empty()) continue;
        w.label = fitted(links[i].label, kLabelMax);
        const float width = (textEms(w.label.c_str()) * kNoteSize + 0.6f) * em, height = 1.2f * em;
        ImVec2 middle = ImBezierCubicCalc(w.curve.a, w.curve.b, w.curve.c, w.curve.d, 0.5f);
        for (int tries = 0; tries < 12; ++tries) { // off the labels that are already there
            const ImVec2 lo(middle.x - width * 0.5f, middle.y - height * 0.5f), hi(middle.x + width * 0.5f, middle.y + height * 0.5f);
            const auto hit = std::find_if(taken.begin(), taken.end(), [&](const auto& r) { return meets(lo, hi, r.first, r.second); });
            if (hit == taken.end()) break;
            middle.y = hit->second.y + height * 0.5f + 0.1f * em;
        }
        w.labelAt = ImVec2(middle.x - width * 0.5f, middle.y - height * 0.5f), w.labelEnd = ImVec2(middle.x + width * 0.5f, middle.y + height * 0.5f);
        taken.push_back({w.labelAt, w.labelEnd});
    }

    // ---- What the mouse is on: a dot, then a box (the last drawn is on top, selected ones above all), then a link
    std::vector<int> order;
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < shapes.size(); ++i)
            if (m_selected.count(boxes[i].key) == static_cast<std::size_t>(pass)) order.push_back(static_cast<int>(i));
    int overBox = -1, overRow = -1, overLink = -1;
    GraphEnd overDot;
    bool overOut = false;
    const bool pulling = m_drag == Drag::Pull;
    if ((hovered || pulling) && !onMap) {
        float best = std::max(kGrab * em, font * 0.45f);
        for (const Shape& s : shapes)
            for (int row = -1; row < static_cast<int>(s.rows.size()); ++row)
                for (const bool out : {false, true}) {
                    const bool there = row < 0 ? (out ? s.box->out : s.box->in) : (out ? s.box->rows[static_cast<std::size_t>(row)].out : s.box->rows[static_cast<std::size_t>(row)].in);
                    if (!there || (pulling && out == m_fromOut)) continue;
                    const ImVec2 p = dotAt(s, row, out);
                    if (const float d = std::hypot(p.x - mouse.x, p.y - mouse.y); d < best) best = d, overDot = {s.box->key, row}, overOut = out;
                }
        for (auto it = order.rbegin(); it != order.rend() && overBox < 0; ++it) {
            const Shape& s = shapes[static_cast<std::size_t>(*it)];
            if (!inside(mouse, screen(s.at), screen(ImVec2(s.at.x + s.size.x, s.at.y + s.size.y)))) continue;
            overBox = *it;
            const float y = world(mouse).y - s.at.y;
            for (std::size_t r = 0; r < s.rows.size(); ++r)
                if (y >= s.rows[r].y && y < s.rows[r].y + s.rows[r].h && !s.rows[r].lines.empty()) overRow = static_cast<int>(r);
        }
        if (pulling && overDot.box.empty() && overBox >= 0) { // anywhere on a row or box is as good as its dot
            const GraphBox& b = boxes[static_cast<std::size_t>(overBox)];
            const auto has = [&](int row) { return row < 0 ? (m_fromOut ? b.in : b.out) : (m_fromOut ? b.rows[static_cast<std::size_t>(row)].in : b.rows[static_cast<std::size_t>(row)].out); };
            if (overRow >= 0 && has(overRow)) overDot = {b.key, overRow}, overOut = !m_fromOut;
            else if (has(-1)) overDot = {b.key, -1}, overOut = !m_fromOut;
        }
        if (overBox < 0 && overDot.box.empty() && !pulling) {
            float near = std::max(0.45f * em, font * 0.3f);
            for (std::size_t i = 0; i < wires.size(); ++i) {
                const Wire& w = wires[i];
                if (!w.there) continue;
                float d = FLT_MAX;
                if (!w.label.empty() && inside(mouse, w.labelAt, w.labelEnd)) d = 0.0f;
                else {
                    const ImVec2 p = ImBezierCubicClosestPointCasteljau(w.curve.a, w.curve.b, w.curve.c, w.curve.d, mouse, 1.25f);
                    d = std::hypot(p.x - mouse.x, p.y - mouse.y);
                }
                if (d < near) near = d, overLink = static_cast<int>(i);
            }
        }
    }

    // ---- Left button
    const bool more = io.KeyShift || io.KeyCtrl;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        m_start = mouse, m_dragged = false;
        m_before = m_selected;
        if (onMap) m_drag = Drag::Map;
        else if (!overDot.box.empty() && !options.readOnly) m_drag = Drag::Pull, m_from = overDot, m_fromOut = overOut;
        else if (overBox >= 0) {
            const std::string& key = boxes[static_cast<std::size_t>(overBox)].key;
            m_drag = Drag::Boxes;
            m_link.clear();
            if (more) {
                if (!m_selected.erase(key)) m_selected.insert(key);
                m_row = -1;
            } else if (!m_selected.count(key) || m_selected.size() == 1) {
                select(key, overRow);
            }
            result.selection = true;
        } else if (overLink >= 0) {
            if (!links[static_cast<std::size_t>(overLink)].fixed) {
                selectLink(linkKey(links[static_cast<std::size_t>(overLink)]));
                result.selection = true;
            }
        } else {
            m_drag = Drag::Select;
            if (!more) {
                result.selection = !m_selected.empty() || !m_link.empty();
                clearSelection();
                m_before.clear();
            }
        }
    }
    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (std::hypot(mouse.x - m_start.x, mouse.y - m_start.y) > io.MouseDragThreshold * 0.5f) m_dragged = m_dragged || (held && m_drag != Drag::None);
    bool dropped = false;
    switch (m_drag) {
    case Drag::None: break;
    case Drag::Map:
        if (held) {
            const ImVec2 p((mouse.x - mapOrigin.x) / mapScale, (mouse.y - mapOrigin.y) / mapScale);
            m_pan = ImVec2(size.x * 0.5f - p.x * em, size.y * 0.5f - p.y * em), m_fit = false;
        }
        break;
    case Drag::Boxes:
        if (held && m_dragged && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
            // Every box keeps its place from now on, or the automatic layout would move the others around the one being dragged
            for (const Shape& s : shapes) m_places.emplace(s.box->key, s.at);
            for (const std::string& key : m_selected) {
                ImVec2& p = m_places[key];
                p = ImVec2(p.x + io.MouseDelta.x / em, p.y + io.MouseDelta.y / em);
            }
            m_fit = false;
        }
        if (!held) {
            if (m_dragged) result.moved = true;
            else if (!more && overBox >= 0 && m_selected.size() > 1) { // a plain click on one of several picks that one
                select(boxes[static_cast<std::size_t>(overBox)].key, overRow);
                result.selection = true;
            }
        }
        break;
    case Drag::Select:
        if (held && m_dragged) {
            const ImVec2 a = world(ImMin(m_start, mouse)), b = world(ImMax(m_start, mouse));
            std::set<std::string> now = m_before;
            for (const Shape& s : shapes)
                if (meets(a, b, s.at, ImVec2(s.at.x + s.size.x, s.at.y + s.size.y))) now.insert(s.box->key);
            if (now != m_selected) m_selected = now, m_row = -1, m_link.clear(), result.selection = true;
        }
        break;
    case Drag::Pull: break;
    }
    const auto allowed = [&](const GraphEnd& other) {
        const GraphEnd& from = m_fromOut ? m_from : other;
        const GraphEnd& to = m_fromOut ? other : m_from;
        return !options.allowed || options.allowed(from, to);
    };
    if (m_drag == Drag::Pull && !held) {
        if (find(m_from.box) >= 0 && !options.readOnly) {
            if (!overDot.box.empty() && !(overDot == m_from) && overOut != m_fromOut) {
                if (allowed(overDot)) {
                    result.linked = true;
                    result.from = m_fromOut ? m_from : overDot;
                    result.to = m_fromOut ? overDot : m_from;
                }
            } else if (overBox < 0 && m_dragged && inside(mouse, at, end)) {
                dropped = true;
            }
        }
    }
    const Drag drag = m_drag;
    if (!held) m_drag = Drag::None;

    if (hovered && !onMap && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        result.opened = true;
        result.openedAt.box = overBox >= 0 ? boxes[static_cast<std::size_t>(overBox)].key : std::string();
        result.openedAt.row = overRow, result.openedAt.link = overLink, result.openedAt.at = world(mouse);
        m_drag = Drag::None;
    }

    // ---- Keys
    if (focused && !io.WantTextInput) {
        if (!options.readOnly && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
            if (!m_link.empty()) {
                for (std::size_t i = 0; i < links.size(); ++i)
                    if (linkKey(links[i]) == m_link) result.removedLink = static_cast<int>(i);
            } else if (m_selected.size() == 1 && m_row >= 0) {
                result.removedRow = m_row;
            } else {
                result.removed.assign(m_selected.begin(), m_selected.end());
            }
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) {
            for (const GraphBox& b : boxes) m_selected.insert(b.key);
            m_link.clear(), m_row = -1, result.selection = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) fit();
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && !io.KeyCtrl) {
            if (selectedBox().empty()) fit();
            else zoomTo(selectedBox());
        }
    }

    // ---- Drawing
    ImDrawList* const d = ImGui::GetWindowDrawList();
    ImFont* const face = ImGui::GetFont();
    const float line = std::max(1.0f, em / 14.0f), round = 0.3f * em;
    const bool readable = em > 4.0f; // smaller letters are only noise, and bars are faster
    d->PushClipRect(at, end, true);
    d->AddRectFilled(at, end, ImGui::GetColorU32(gray(1)), ImGui::GetStyle().FrameRounding);
    {
        float step = 2.0f * em;
        while (step < font * 1.4f) step *= 2.0f;
        const ImU32 dot = ImGui::GetColorU32(faded(gray(6), 0.55f));
        for (float x = at.x + std::fmod(std::fmod(m_pan.x, step) + step, step); x < end.x; x += step)
            for (float y = at.y + std::fmod(std::fmod(m_pan.y, step) + step, step); y < end.y; y += step) d->AddRectFilled(ImVec2(x, y), ImVec2(x + line, y + line), dot);
    }
    const auto text = [&](ImVec2 p, float scale, const ImVec4& color, const char* begin, const char* stop = nullptr) {
        if (!stop) stop = begin + std::strlen(begin);
        if (readable) d->AddText(face, em * scale, p, ImGui::GetColorU32(color), begin, stop);
        else d->AddRectFilled(ImVec2(p.x, p.y + em * 0.35f), ImVec2(p.x + textEms(begin, stop) * em * scale, p.y + em * 0.7f), ImGui::GetColorU32(faded(color, 0.35f)));
    };
    const auto dashes = [&](const Curve& c, ImU32 color, float thick) {
        const int steps = std::clamp(static_cast<int>(std::hypot(c.d.x - c.a.x, c.d.y - c.a.y) / (0.5f * em)), 8, 200);
        for (int i = 0; i < steps; i += 2)
            d->AddLine(ImBezierCubicCalc(c.a, c.b, c.c, c.d, static_cast<float>(i) / static_cast<float>(steps)), ImBezierCubicCalc(c.a, c.b, c.c, c.d, static_cast<float>(i + 1) / static_cast<float>(steps)), color, thick);
    };
    const auto touching = [&](const GraphLink& l) { return m_selected.size() == 1 && (m_selected.count(l.from.box) || m_selected.count(l.to.box)); };
    for (std::size_t i = 0; i < wires.size(); ++i) {
        const Wire& w = wires[i];
        if (!w.there) continue;
        const ImVec2 lo = ImMin(ImMin(w.curve.a, w.curve.b), ImMin(w.curve.c, w.curve.d)), hi = ImMax(ImMax(w.curve.a, w.curve.b), ImMax(w.curve.c, w.curve.d));
        if (!meets(lo, ImVec2(hi.x + 1.0f, hi.y + 1.0f), at, end)) continue;
        const bool picked = !m_link.empty() && linkKey(links[i]) == m_link, strong = picked || overLink == static_cast<int>(i);
        ImVec4 color = links[i].color.w > 0.0f ? links[i].color : gray(9);
        color = picked ? textStrong() : mix(faded(color, strong || touching(links[i]) ? 1.0f : 0.75f), textStrong(), links[i].glow * 0.6f);
        const ImU32 c = ImGui::GetColorU32(color);
        if (links[i].glow > 0.0f) d->AddBezierCubic(w.curve.a, w.curve.b, w.curve.c, w.curve.d, ImGui::GetColorU32(faded(color, 0.35f * links[i].glow)), line * 7.0f);
        const float thick = line * (strong ? 2.6f : 1.6f + links[i].glow);
        if (links[i].dashed) dashes(w.curve, c, thick);
        else d->AddBezierCubic(w.curve.a, w.curve.b, w.curve.c, w.curve.d, c, thick);
        const ImVec2 tip(w.curve.d.x - kDot * 0.6f * em, w.curve.d.y);
        d->AddTriangleFilled(tip, ImVec2(tip.x - 0.6f * em, tip.y - 0.32f * em), ImVec2(tip.x - 0.6f * em, tip.y + 0.32f * em), c);
    }
    for (const int i : order) {
        const Shape& s = shapes[static_cast<std::size_t>(i)];
        const GraphBox& b = *s.box;
        const ImVec2 lo = screen(s.at), hi = screen(ImVec2(s.at.x + s.size.x, s.at.y + s.size.y));
        if (!meets(ImVec2(lo.x - em, lo.y - em), ImVec2(hi.x + em, hi.y + em), at, end)) continue;
        const bool picked = m_selected.count(b.key) > 0;
        const float alpha = b.dim ? 0.45f : 1.0f;
        const ImVec4 tint = b.color.w > 0.0f ? b.color : graph::plain();
        for (int k = 3; k > 0 && b.glow > 0.0f; --k) {
            const float out = static_cast<float>(k) * 0.22f * em;
            d->AddRectFilled(ImVec2(lo.x - out, lo.y - out), ImVec2(hi.x + out, hi.y + out), ImGui::GetColorU32(faded(tint, 0.28f * b.glow)), round + out);
        }
        d->AddRectFilled(lo, hi, ImGui::GetColorU32(mix(gray(3), tint, 0.12f * b.glow)), round);
        const ImVec2 under(hi.x, lo.y + s.head * em);
        d->AddRectFilled(lo, under, ImGui::GetColorU32(mix(gray(3), tint, (colors().light ? 0.3f : 0.42f) * alpha + 0.3f * b.glow)), round, b.rows.empty() ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersTop);
        d->AddRectFilled(lo, ImVec2(lo.x + 0.28f * em, under.y), ImGui::GetColorU32(faded(tint, alpha)), round, b.rows.empty() ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersTopLeft);
        text(ImVec2(lo.x + kPadX * em, lo.y + (kTitle - 1.0f) * 0.5f * em), 1.0f, faded(textStrong(), alpha), fitted(b.title, s.size.x - kPadX * 2.0f).c_str());
        if (!b.badge.empty()) text(ImVec2(lo.x + kPadX * em, lo.y + (kTitle - 0.25f) * em), kNoteSize, faded(gray(11), alpha), fitted(b.badge, (s.size.x - kPadX * 2.0f) / kNoteSize).c_str());

        for (std::size_t r = 0; r < s.rows.size(); ++r) {
            const Shape::Row& row = s.rows[r];
            const GraphRow& given = b.rows[r];
            const ImVec2 a(lo.x, lo.y + row.y * em), z(hi.x, lo.y + (row.y + row.h) * em);
            if (row.lines.empty() && given.lead.empty() && given.note.empty()) {
                d->AddLine(ImVec2(a.x + kPadX * em, (a.y + z.y) * 0.5f), ImVec2(z.x - kPadX * em, (a.y + z.y) * 0.5f), ImGui::GetColorU32(gray(6)), line);
                continue;
            }
            const bool rowPicked = picked && m_selected.size() == 1 && m_row == static_cast<int>(r), over = overBox == i && overRow == static_cast<int>(r) && drag == Drag::None;
            if (given.glow > 0.0f) d->AddRectFilled(a, z, ImGui::GetColorU32(faded(given.color.w > 0.0f ? given.color : tint, 0.45f * given.glow)));
            if (rowPicked || over) d->AddRectFilled(a, z, ImGui::GetColorU32(faded(gray(rowPicked ? 7 : 5), rowPicked ? 0.8f : 0.6f)));
            if (given.color.w > 0.0f) d->AddRectFilled(ImVec2(a.x, a.y + 0.15f * em), ImVec2(a.x + 0.18f * em, z.y - 0.15f * em), ImGui::GetColorU32(faded(given.color, alpha)));
            const float dimmed = given.dim ? alpha * 0.6f : alpha;
            float y = a.y + (kPadY + (kLine - 1.0f) * 0.5f) * em;
            if (!given.lead.empty()) text(ImVec2(a.x + kPadX * em, y), 1.0f, faded(given.color.w > 0.0f ? mix(given.color, textStrong(), 0.35f) : textStrong(), dimmed), fitted(given.lead, s.size.x - kPadX * 2.0f).c_str());
            for (std::size_t k = 0; k < row.lines.size(); ++k, y += kLine * em)
                if (row.lines[k].end > row.lines[k].begin)
                    text(ImVec2(a.x + (kPadX + (k == 0 ? row.lead : 0.0f)) * em, y), 1.0f, faded(ImGui::GetStyleColorVec4(ImGuiCol_Text), dimmed), given.text.c_str() + row.lines[k].begin, given.text.c_str() + row.lines[k].end);
            if (row.lines.empty()) y += kLine * em;
            if (!given.note.empty()) text(ImVec2(a.x + kPadX * em, y - 0.05f * em), kNoteSize, faded(gray(11), dimmed), fitted(given.note, (s.size.x - kPadX * 2.0f) / kNoteSize).c_str());
        }
        ImVec4 edge = picked ? textStrong() : overBox == i ? gray(9) : gray(6);
        if (!b.problem.empty()) edge = picked ? mix(graph::problem(), textStrong(), 0.4f) : graph::problem();
        edge = mix(edge, tint, b.glow);
        const float thick = picked || !b.problem.empty() || b.glow > 0.0f ? line * 2.0f : line;
        if (b.dashed) {
            const ImVec2 corner[5] = {lo, ImVec2(hi.x, lo.y), hi, ImVec2(lo.x, hi.y), lo};
            for (int k = 0; k < 4; ++k) {
                const ImVec2 from = corner[k], along(corner[k + 1].x - from.x, corner[k + 1].y - from.y);
                const int steps = std::clamp(static_cast<int>((std::fabs(along.x) + std::fabs(along.y)) / (0.5f * em)), 4, 200);
                for (int t = 0; t < steps; t += 2)
                    d->AddLine(ImVec2(from.x + along.x * static_cast<float>(t) / static_cast<float>(steps), from.y + along.y * static_cast<float>(t) / static_cast<float>(steps)),
                               ImVec2(from.x + along.x * static_cast<float>(t + 1) / static_cast<float>(steps), from.y + along.y * static_cast<float>(t + 1) / static_cast<float>(steps)), ImGui::GetColorU32(edge), thick);
            }
        } else {
            d->AddRect(lo, hi, ImGui::GetColorU32(edge), round, 0, thick);
        }
        for (int row = -1; row < static_cast<int>(s.rows.size()); ++row)
            for (const bool out : {false, true}) {
                const GraphRow* const given = row < 0 ? nullptr : &b.rows[static_cast<std::size_t>(row)];
                if (!(given ? (out ? given->out : given->in) : (out ? b.out : b.in))) continue;
                const GraphEnd here{b.key, row};
                const bool over = overDot == here && overOut == out, from = pulling && m_from == here && m_fromOut == out;
                const ImVec4 own = given && given->color.w > 0.0f ? given->color : tint;
                const ImVec2 p = dotAt(s, row, out);
                const float radius = (over || from ? kDot * 1.5f : kDot) * em;
                d->AddCircleFilled(p, radius, ImGui::GetColorU32(over && pulling && !allowed(here) ? graph::problem() : over || from ? textStrong() : faded(own, alpha)));
                d->AddCircle(p, radius, ImGui::GetColorU32(gray(1)), 0, line);
            }
    }
    for (std::size_t i = 0; i < wires.size(); ++i) { // over the boxes, so a label is always readable
        const Wire& w = wires[i];
        if (w.label.empty() || !readable) continue;
        const bool picked = !m_link.empty() && linkKey(links[i]) == m_link;
        const ImVec4 color = links[i].color.w > 0.0f ? links[i].color : gray(11);
        d->AddRectFilled(w.labelAt, w.labelEnd, ImGui::GetColorU32(faded(gray(picked ? 6 : 1), 0.92f)), 0.3f * em);
        text(ImVec2(w.labelAt.x + 0.3f * em, w.labelAt.y + 0.15f * em), kNoteSize, mix(color, textStrong(), picked ? 1.0f : 0.25f), w.label.c_str());
    }
    if (drag == Drag::Pull && held) {
        if (const int i = find(m_from.box); i >= 0) {
            const ImVec2 from = dotAt(shapes[static_cast<std::size_t>(i)], m_from.row, m_fromOut);
            ImVec2 to = mouse;
            const bool bad = !overDot.box.empty() && !allowed(overDot);
            if (!overDot.box.empty() && !bad)
                if (const int o = find(overDot.box); o >= 0) to = dotAt(shapes[static_cast<std::size_t>(o)], overDot.row, overOut);
            const Curve c = m_fromOut ? curveOf(from, to, em) : curveOf(to, from, em);
            d->AddBezierCubic(c.a, c.b, c.c, c.d, ImGui::GetColorU32(bad ? graph::problem() : accentHover()), line * 2.2f);
        }
    }
    if (drag == Drag::Select && held && m_dragged) {
        d->AddRectFilled(ImMin(m_start, mouse), ImMax(m_start, mouse), ImGui::GetColorU32(faded(accent(), 0.15f)));
        d->AddRect(ImMin(m_start, mouse), ImMax(m_start, mouse), ImGui::GetColorU32(accentHover()));
    }
    if (map) {
        d->AddRectFilled(mapAt, mapEnd, ImGui::GetColorU32(faded(gray(2), 0.94f)), ImGui::GetStyle().FrameRounding);
        d->PushClipRect(mapAt, mapEnd, true);
        for (const Shape& s : shapes) {
            const ImVec2 a(mapOrigin.x + s.at.x * mapScale, mapOrigin.y + s.at.y * mapScale);
            const ImVec4 tint = s.box->color.w > 0.0f ? s.box->color : graph::plain();
            d->AddRectFilled(a, ImVec2(a.x + std::max(s.size.x * mapScale, 2.0f), a.y + std::max(s.size.y * mapScale, 2.0f)),
                             ImGui::GetColorU32(m_selected.count(s.box->key) ? textStrong() : faded(tint, s.box->dim ? 0.4f : 0.9f)));
        }
        const ImVec2 a = world(at), b = world(end);
        d->AddRect(ImVec2(mapOrigin.x + a.x * mapScale, mapOrigin.y + a.y * mapScale), ImVec2(mapOrigin.x + b.x * mapScale, mapOrigin.y + b.y * mapScale), ImGui::GetColorU32(gray(12)));
        d->PopClipRect();
        d->AddRect(mapAt, mapEnd, ImGui::GetColorU32(gray(6)), ImGui::GetStyle().FrameRounding);
    }
    d->PopClipRect();

    // ---- Tooltip: the problem first
    if (hovered && !ImGui::IsAnyMouseDown() && !onMap) {
        std::string tip;
        if (overBox >= 0) {
            const GraphBox& b = boxes[static_cast<std::size_t>(overBox)];
            tip = b.problem;
            const std::string& about = overRow >= 0 && !b.rows[static_cast<std::size_t>(overRow)].tooltip.empty() ? b.rows[static_cast<std::size_t>(overRow)].tooltip : b.tooltip;
            if (!about.empty()) tip += (tip.empty() ? "" : "\n") + about;
        } else if (overLink >= 0 && wires[static_cast<std::size_t>(overLink)].label != links[static_cast<std::size_t>(overLink)].label) {
            tip = links[static_cast<std::size_t>(overLink)].label;
        }
        if (!tip.empty() && ImGui::BeginItemTooltip()) {
            ImGui::PushTextWrapPos(font * 24.0f);
            ImGui::TextUnformatted(tip.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    // ---- Menu
    const bool released = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < io.MouseDragThreshold * io.MouseDragThreshold;
    if (options.menu && (dropped || (released && !onMap))) {
        m_menu = {};
        m_menu.at = world(mouse);
        if (dropped) {
            m_menu.pulled = true, m_menu.from = m_from, m_menu.fromOut = m_fromOut;
        } else if (overBox >= 0) {
            const std::string& key = boxes[static_cast<std::size_t>(overBox)].key;
            m_menu.box = key, m_menu.row = overRow;
            if (!m_selected.count(key) || (m_selected.size() == 1 && m_row != overRow)) select(key, overRow), result.selection = true;
        } else if (overLink >= 0) {
            m_menu.link = overLink;
            if (!links[static_cast<std::size_t>(overLink)].fixed) selectLink(linkKey(links[static_cast<std::size_t>(overLink)])), result.selection = true;
        }
        ImGui::OpenPopup("##menu");
    }
    if (options.menu && ImGui::BeginPopup("##menu")) {
        if (m_menu.link >= static_cast<int>(links.size()) || (!m_menu.box.empty() && find(m_menu.box) < 0)) ImGui::CloseCurrentPopup(); // it is gone
        else options.menu(m_menu);
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return result;
}

} // namespace mkkit
