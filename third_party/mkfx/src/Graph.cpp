#include "mkfx/Graph.h"

#include "mkfx/Sim.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>
#include <tuple>

namespace mkfx {
namespace {

constexpr GraphPin result(const char* name, int width) { return {name, width, {}, PinSource::Nothing}; }
constexpr Vec3 all(float v) { return {v, v, v}; }

} // namespace

const std::vector<GraphKind>& graphKinds() {
    using S = PinSource;
    static const std::vector<GraphKind> list = {
        {"birth", "At birth", "Once for each particle. What nothing is connected to stays as the emitter's settings say", "Result",
         {result("position", 3), result("velocity", 3), result("lifetime", 1), result("angle", 1), result("a", 1), result("b", 1), result("c", 1), result("d", 1)}, {}},
        {"step", "Every step", "While a particle lives. A force adds to its motion (m/s2), a velocity or a position takes its place, and it is gone once kill is above 0", "Result",
         {result("force", 3), result("velocity", 3), result("position", 3), result("kill", 1), result("a", 1), result("b", 1), result("c", 1), result("d", 1)}, {}},
        {"look", "Look", "Whenever a particle is drawn: size in meters, color, alpha from 0 to 1, angle in degrees", "Result",
         {result("size", 1), result("color", 3), result("alpha", 1), result("angle", 1)}, {}},

        {"position", "Position", "Where the particle is: seen from the effect, or in the world", "Particle", {}, {{"position", 3}, {"world", 3}}},
        {"velocity", "Velocity", "Which way it moves and how fast (m/s)", "Particle", {}, {{"velocity", 3}, {"speed", 1}}},
        {"age", "Age", "The share of its life that is over (0 to 1), its age and its lifetime in seconds", "Particle", {}, {{"life", 1}, {"seconds", 1}, {"lifetime", 1}}},
        {"random", "Random", "A number of the particle's own that stays the same all its life. Each of these nodes gives another one", "Particle",
         {{"low", 1}, {"high", 1, all(1.0f)}}, {{"value", 1}, {"vector", 3}, {"direction", 3}}},
        {"number", "Birth number", "0 for the emitter's first particle, 1 for the next, and so on", "Particle", {}, {{"number", 1}}},
        {"memory", "Memory", "Four numbers a particle keeps: what At birth or Every step gave them last, 0 before", "Particle", {}, {{"a", 1}, {"b", 1}, {"c", 1}, {"d", 1}}},
        {"settings", "Look of the settings", "Size, color and alpha as the emitter's settings have them at this moment, to change them from there", "Particle", {}, {{"size", 1}, {"color", 3}, {"alpha", 1}}},

        {"effect", "Effect", "Its place in the world, its velocity (m/s), the seconds since it started, and the seconds of this step", "Effect", {}, {{"place", 3}, {"velocity", 3}, {"seconds", 1}, {"step", 1}}},
        {"param", "Parameter", "A parameter of the effect, which a game can set while it plays", "Effect", {}, {{"value", 3}, {"alpha", 1}}, GraphOwn::Param},

        {"value", "Number", "A number", "Value", {}, {{"value", 1}}, GraphOwn::Number},
        {"vector", "Vector", "Three numbers: a direction or a place", "Value", {}, {{"vector", 3}}, GraphOwn::Vector},
        {"color", "Color", "A color", "Value", {}, {{"color", 3}}, GraphOwn::Color},
        {"curve", "Curve", "A value read from a curve at x (0 to 1). Without a connection x is the share of the particle's life", "Value", {{"x", 1, {}, S::Life}}, {{"value", 1}}, GraphOwn::Curve},
        {"gradient", "Color ramp", "A color read from a ramp at x (0 to 1). Without a connection x is the share of the particle's life", "Value", {{"x", 1, {}, S::Life}}, {{"color", 3}, {"alpha", 1}}, GraphOwn::Gradient},

        {"add", "Add", "a + b", "Math", {{"a", 0}, {"b", 0}}, {{"result", 0}}},
        {"subtract", "Subtract", "a - b", "Math", {{"a", 0}, {"b", 0}}, {{"result", 0}}},
        {"multiply", "Multiply", "a times b", "Math", {{"a", 0, all(1.0f)}, {"b", 0, all(1.0f)}}, {{"result", 0}}},
        {"divide", "Divide", "a / b, and 0 where b is 0", "Math", {{"a", 0, all(1.0f)}, {"b", 0, all(1.0f)}}, {{"result", 0}}},
        {"mix", "Mix", "From a to b as t goes from 0 to 1", "Math", {{"a", 0}, {"b", 0, all(1.0f)}, {"t", 1, all(0.5f)}}, {{"result", 0}}},
        {"remap", "Remap", "Brings a number from one range to another: from low becomes to low, from high becomes to high, and it stays between them", "Math",
         {{"x", 1}, {"fromLow", 1}, {"fromHigh", 1, all(1.0f)}, {"toLow", 1}, {"toHigh", 1, all(1.0f)}}, {{"result", 1}}},
        {"min", "Minimum", "The smaller one", "Math", {{"a", 0}, {"b", 0}}, {{"result", 0}}},
        {"max", "Maximum", "The larger one", "Math", {{"a", 0}, {"b", 0}}, {{"result", 0}}},
        {"clamp", "Clamp", "Keeps x between low and high", "Math", {{"x", 0}, {"low", 1}, {"high", 1, all(1.0f)}}, {{"result", 0}}},
        {"power", "Power", "a to the power of the exponent, and 0 where a is below 0", "Math", {{"a", 0, all(1.0f)}, {"exponent", 1, all(2.0f)}}, {{"result", 0}}},
        {"abs", "Without its sign", "-2 becomes 2", "Math", {{"a", 0}}, {{"result", 0}}},
        {"floor", "Round down", "2.7 becomes 2", "Math", {{"a", 0}}, {{"result", 0}}},
        {"fraction", "Fraction", "2.7 becomes 0.7", "Math", {{"a", 0}}, {{"result", 0}}},
        {"modulo", "Remainder", "What is left of a when b is taken away as often as it fits", "Math", {{"a", 0}, {"b", 0, all(1.0f)}}, {{"result", 0}}},
        {"sine", "Sine", "A wave from -1 to 1. x counts waves: one from 0 to 1, the next from 1 to 2", "Math", {{"x", 0}}, {{"sine", 0}, {"cosine", 0}}},
        {"smoothstep", "Smooth step", "0 up to from, 1 after to, and a smooth way between", "Math", {{"from", 1}, {"to", 1, all(1.0f)}, {"x", 1, all(0.5f)}}, {{"result", 1}}},
        {"if", "If above", "Gives above while a is larger than b, else the other one", "Math", {{"a", 1}, {"b", 1}, {"above", 0, all(1.0f)}, {"else", 0}}, {{"result", 0}}},
        {"split", "Split", "The three numbers of a vector or a color", "Math", {{"vector", 3}}, {{"x", 1}, {"y", 1}, {"z", 1}}},
        {"combine", "Combine", "A vector or a color from three numbers", "Math", {{"x", 1}, {"y", 1}, {"z", 1}}, {{"vector", 3}}},
        {"length", "Length", "How long a vector is, and the same direction with length 1", "Math", {{"vector", 3}}, {{"length", 1}, {"direction", 3}}},
        {"dot", "Dot product", "How much two directions agree: 1 the same, 0 across, -1 opposite (for length 1)", "Math", {{"a", 3}, {"b", 3}}, {{"result", 1}}},
        {"cross", "Cross product", "The direction across both", "Math", {{"a", 3}, {"b", 3}}, {{"result", 3}}},
        {"formula", "Formula", "Your own calculation from a, b, c and d, like a * sin(life * 6.28) + b", "Math", {{"a", 0}, {"b", 0}, {"c", 0}, {"d", 0}}, {{"result", 0}}, GraphOwn::Formula},

        {"noise", "Noise", "Numbers from -1 to 1 that change smoothly from place to place. Size is in meters, drift moves them on over time", "Motion",
         {{"at", 3, {}, S::Position}, {"size", 1, all(1.0f)}, {"drift", 1, all(0.5f)}}, {{"value", 1}, {"vector", 3}}},
        {"swirl", "Swirl", "A direction that eddies like smoke, good as a force", "Motion",
         {{"at", 3, {}, S::Position}, {"size", 1, all(1.0f)}, {"drift", 1, all(0.5f)}, {"strength", 1, all(1.0f)}}, {{"vector", 3}}},
        {"pull", "Pull to a point", "A force toward a place, seen from the effect. Below 0 it pushes away", "Motion", {{"to", 3}, {"strength", 1, all(5.0f)}}, {{"force", 3}, {"distance", 1}}},
        {"axis", "Around an axis", "For spirals and rings: the directions around the axis and away from it, the distance from it and the height along it", "Motion",
         {{"center", 3}, {"axis", 3, {0.0f, 1.0f, 0.0f}}}, {{"around", 3}, {"outward", 3}, {"distance", 1}, {"height", 1}}},
        {"rotate", "Rotate", "Turns a vector about an axis. 1 is a whole turn", "Motion", {{"vector", 3}, {"axis", 3, {0.0f, 1.0f, 0.0f}}, {"turns", 1}}, {{"vector", 3}}},
        {"fromworld", "World direction", "A direction of the world, like up, seen from an effect that is turned", "Motion", {{"vector", 3, {0.0f, 1.0f, 0.0f}}}, {{"vector", 3}}},

        {"note", "Note", "Words for whoever reads the graph", "Note", {}, {}, GraphOwn::Note},
    };
    return list;
}

const GraphKind* findGraphKind(std::string_view key) {
    for (const GraphKind& k : graphKinds())
        if (key == k.key) return &k;
    return nullptr;
}

// ---------------------------------------------------------------- Editing

const GraphNode* findNode(const Graph& graph, int id) {
    const auto at = std::lower_bound(graph.nodes.begin(), graph.nodes.end(), id, [](const GraphNode& n, int i) { return n.id < i; });
    return at != graph.nodes.end() && at->id == id ? &*at : nullptr;
}
GraphNode* findNode(Graph& graph, int id) { return const_cast<GraphNode*>(findNode(static_cast<const Graph&>(graph), id)); }

namespace {

bool isResult(std::string_view kind) { return kind == "birth" || kind == "step" || kind == "look"; }

GraphNode* insertNode(Graph& graph, int id, const GraphKind& kind, float x, float y) {
    if (id <= 0 || graph.nodes.size() >= kMaxGraphNodes) return nullptr;
    if (isResult(kind.key) && std::any_of(graph.nodes.begin(), graph.nodes.end(), [&](const GraphNode& n) { return n.kind == kind.key; })) return nullptr;
    const auto at = std::lower_bound(graph.nodes.begin(), graph.nodes.end(), id, [](const GraphNode& n, int i) { return n.id < i; });
    if (at != graph.nodes.end() && at->id == id) return nullptr;
    GraphNode n;
    n.id = id, n.kind = kind.key, n.x = x, n.y = y;
    for (const GraphPin& p : kind.in) n.in.push_back(p.number);
    if (kind.own == GraphOwn::Number || kind.own == GraphOwn::Color) n.value = all(1.0f);
    if (kind.own == GraphOwn::Vector) n.value = {0.0f, 1.0f, 0.0f};
    if (kind.own == GraphOwn::Curve) n.curve = Curve{{0.0f, 0.0f}, {1.0f, 1.0f}};
    if (kind.own == GraphOwn::Gradient) n.gradient = Gradient{{0.0f, Color{}}, {1.0f, Color::rgb(255, 255, 255, 0)}};
    if (kind.own == GraphOwn::Formula) n.text = "a * b";
    return &*graph.nodes.insert(at, std::move(n));
}

constexpr int kMostId = 1 << 20;

int nextId(const Graph& graph) { return graph.nodes.empty() ? 1 : graph.nodes.back().id + 1; }

} // namespace

int addNode(Graph& graph, std::string_view kind, float x, float y) {
    const GraphKind* k = findGraphKind(kind);
    const GraphNode* n = k ? insertNode(graph, nextId(graph), *k, x, y) : nullptr;
    return n ? n->id : 0;
}

void removeNode(Graph& graph, int id) {
    std::erase_if(graph.nodes, [id](const GraphNode& n) { return n.id == id; });
    std::erase_if(graph.links, [id](const GraphLink& l) { return l.from == id || l.to == id; });
}

bool connect(Graph& graph, const GraphLink& link) {
    const GraphNode *from = findNode(graph, link.from), *to = findNode(graph, link.to);
    const GraphKind *a = from ? findGraphKind(from->kind) : nullptr, *b = to ? findGraphKind(to->kind) : nullptr;
    if (!a || !b || link.out < 0 || link.in < 0 || static_cast<size_t>(link.out) >= a->out.size() || static_cast<size_t>(link.in) >= b->in.size()) return false;
    std::vector<int> open{link.from}, seen; // does the source depend on the target already?
    while (!open.empty()) {
        const int at = open.back();
        open.pop_back();
        if (at == link.to) return false;
        if (std::find(seen.begin(), seen.end(), at) != seen.end()) continue;
        seen.push_back(at);
        for (const GraphLink& l : graph.links)
            if (l.to == at) open.push_back(l.from);
    }
    std::erase_if(graph.links, [&](const GraphLink& l) { return l.to == link.to && l.in == link.in; });
    const auto place = [](const GraphLink& l) { return std::pair(l.to, l.in); };
    graph.links.insert(std::lower_bound(graph.links.begin(), graph.links.end(), link, [&](const GraphLink& x, const GraphLink& y) { return place(x) < place(y); }), link);
    return true;
}

void disconnect(Graph& graph, const GraphLink& link) { std::erase(graph.links, link); }

// ---------------------------------------------------------------- Text

namespace {

std::string_view trim(std::string_view t) {
    while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.remove_prefix(1);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) t.remove_suffix(1);
    return t;
}

std::string_view nextWord(std::string_view& rest) {
    const size_t end = std::min(rest.find_first_of(" \t"), rest.size());
    const std::string_view word = rest.substr(0, end);
    rest = trim(rest.substr(end));
    return word;
}

// Numbers that would spoil all that comes after them are left out of a file and of a program
float plain(float v) { return std::fabs(v) <= 1.0e30f ? v : 0.0f; }

std::string number(float v) {
    char text[32];
    v = plain(v);
    const std::to_chars_result r = std::to_chars(text, text + sizeof(text), v == 0.0f ? 0.0f : v);
    return {text, r.ptr};
}
// One number where all three are the same
std::string numbers(Vec3 v) { return v.x == v.y && v.y == v.z ? number(v.x) : number(v.x) + " " + number(v.y) + " " + number(v.z); }

bool readNumber(std::string_view word, float& out) {
    float v = 0.0f;
    const char* const end = word.data() + word.size();
    if (word.empty() || readFloat(word.data(), end, v) != end || !(std::fabs(v) <= 1.0e30f)) return false;
    out = v;
    return true;
}
bool readNumbers(std::string_view text, Vec3& out) {
    Vec3 v;
    if (!readNumber(nextWord(text), v.x)) return false;
    if (text.empty()) return out = all(v.x), true;
    if (!readNumber(nextWord(text), v.y) || !readNumber(nextWord(text), v.z) || !text.empty()) return false;
    out = v;
    return true;
}
bool readId(std::string_view word, int& out) {
    const std::from_chars_result r = std::from_chars(word.data(), word.data() + word.size(), out);
    return r.ec == std::errc{} && r.ptr == word.data() + word.size() && out > 0 && out < kMostId;
}

int pinOf(const std::vector<GraphPin>& pins, std::string_view name) {
    for (size_t i = 0; i < pins.size(); ++i)
        if (name == pins[i].name) return static_cast<int>(i);
    return -1;
}

// Text stays on one line of the file
std::string escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += "\\n";
        else if (c == '\\') out += "\\\\";
        else if (c != '\r') out += c;
    }
    return out;
}
std::string unescaped(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) out += text[i];
        else out += text[++i] == 'n' ? '\n' : text[i];
    }
    return out;
}

std::string colorText(Vec3 c) {
    const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return formatGradient(Gradient(Color::rgb(byte(c.x), byte(c.y), byte(c.z))));
}

bool linkEnd(const Graph& graph, std::string_view word, bool out, int& id, int& pin) {
    const size_t dot = word.find('.');
    if (dot == std::string_view::npos || !readId(word.substr(0, dot), id)) return false;
    const GraphNode* n = findNode(graph, id);
    const GraphKind* k = n ? findGraphKind(n->kind) : nullptr;
    if (!k) return false;
    pin = pinOf(out ? k->out : k->in, word.substr(dot + 1));
    return pin >= 0;
}

} // namespace

std::string writeGraph(const Graph& graph) {
    std::string out;
    for (const GraphNode& n : graph.nodes) {
        const GraphKind* k = findGraphKind(n.kind);
        if (!k) continue;
        const std::string id = std::to_string(n.id);
        out += "node " + id + " " + n.kind + " " + number(n.x) + " " + number(n.y) + "\n";
        const auto set = [&](const char* what, const std::string& value) { out += "set " + id + " " + what + " " + value + "\n"; };
        switch (k->own) {
        case GraphOwn::None: break;
        case GraphOwn::Number: set("value", number(n.value.x)); break;
        case GraphOwn::Vector: set("value", numbers(n.value)); break;
        case GraphOwn::Color: set("value", colorText(n.value)); break;
        case GraphOwn::Curve: set("curve", formatCurve(n.curve)); break;
        case GraphOwn::Gradient: set("gradient", formatGradient(n.gradient)); break;
        case GraphOwn::Param:
        case GraphOwn::Formula:
        case GraphOwn::Note: set("text", escaped(n.text)); break;
        }
        for (size_t i = 0; i < k->in.size() && i < n.in.size(); ++i)
            if (!(n.in[i] == k->in[i].number)) set(k->in[i].name, numbers(n.in[i]));
    }
    for (const GraphLink& l : graph.links) {
        const GraphNode *from = findNode(graph, l.from), *to = findNode(graph, l.to);
        const GraphKind *a = from ? findGraphKind(from->kind) : nullptr, *b = to ? findGraphKind(to->kind) : nullptr;
        if (!a || !b || static_cast<size_t>(l.out) >= a->out.size() || static_cast<size_t>(l.in) >= b->in.size()) continue;
        out += "link " + std::to_string(l.from) + "." + a->out[static_cast<size_t>(l.out)].name + " " + std::to_string(l.to) + "." + b->in[static_cast<size_t>(l.in)].name + "\n";
    }
    return out;
}

bool isGraphLine(std::string_view line) {
    line = trim(line);
    const std::string_view word = nextWord(line);
    return word == "node" || word == "set" || word == "link";
}

bool readGraphLine(Graph& graph, std::string_view line, std::string* why) {
    const auto fail = [&](std::string message) {
        if (why) *why = std::move(message);
        return false;
    };
    std::string_view rest = trim(line);
    const std::string_view word = nextWord(rest);
    if (word == "link") {
        GraphLink l;
        const std::string_view from = nextWord(rest), to = nextWord(rest);
        if (!rest.empty() || !linkEnd(graph, from, true, l.from, l.out) || !linkEnd(graph, to, false, l.to, l.in)) return fail("link <node>.<output> <node>.<input>, both of nodes above it");
        return connect(graph, l) || fail("this link goes around in a circle");
    }
    int id = 0;
    if (!readId(nextWord(rest), id)) return fail("a node's number is expected");
    if (word == "node") {
        const std::string kind(nextWord(rest));
        float x = 0.0f, y = 0.0f;
        const GraphKind* k = findGraphKind(kind);
        if (!k) return fail("unknown node '" + kind + "'");
        if (!readNumber(nextWord(rest), x) || !readNumber(nextWord(rest), y) || !rest.empty()) return fail("node <number> <kind> <x> <y>");
        if (findNode(graph, id)) return fail("a second node " + std::to_string(id));
        return insertNode(graph, id, *k, x, y) || fail(graph.nodes.size() >= kMaxGraphNodes ? "too many nodes" : "a second '" + kind + "'");
    }
    GraphNode* n = findNode(graph, id);
    if (word != "set" || !n) return fail("no node " + std::to_string(id));
    const GraphKind& k = *findGraphKind(n->kind);
    const std::string what(nextWord(rest));
    bool ok = false, known = true;
    if (what == "value" && k.own == GraphOwn::Color) {
        Gradient g;
        if ((ok = parseGradient(rest, g) && g.constant())) n->value = {static_cast<float>(g.keys[0].value.r()) / 255.0f, static_cast<float>(g.keys[0].value.g()) / 255.0f, static_cast<float>(g.keys[0].value.b()) / 255.0f};
    } else if (what == "value" && (k.own == GraphOwn::Number || k.own == GraphOwn::Vector)) ok = readNumbers(rest, n->value);
    else if (what == "curve" && k.own == GraphOwn::Curve) {
        Curve c;
        if ((ok = parseCurve(rest, c) && std::all_of(c.keys.begin(), c.keys.end(), [](const CurveKey& key) { return std::fabs(key.value) <= 1.0e30f; }))) c.to.clear(), n->curve = std::move(c);
    } else if (what == "gradient" && k.own == GraphOwn::Gradient) {
        Gradient g;
        if ((ok = parseGradient(rest, g))) g.to.clear(), n->gradient = std::move(g);
    } else if (what == "text" && (k.own == GraphOwn::Param || k.own == GraphOwn::Formula || k.own == GraphOwn::Note)) n->text = unescaped(rest), ok = true;
    else if (const int pin = pinOf(k.in, what); pin >= 0) ok = readNumbers(rest, n->in[static_cast<size_t>(pin)]);
    else known = false;
    return ok || fail(known ? "bad value '" + std::string(rest) + "' for " + what : "a " + n->kind + " node has no '" + what + "'");
}

bool readGraph(Graph& graph, std::string_view text) {
    graph = {};
    bool ok = true;
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::string_view line = trim(text.substr(start, end - start));
        start = end + 1;
        if (!line.empty()) ok &= readGraphLine(graph, line);
    }
    return ok;
}

std::string copyNodes(const Graph& graph, const std::vector<int>& ids) {
    const auto chosen = [&](int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    Graph part;
    for (const GraphNode& n : graph.nodes)
        if (chosen(n.id)) part.nodes.push_back(n);
    for (const GraphLink& l : graph.links)
        if (chosen(l.from) && chosen(l.to)) part.links.push_back(l);
    return part.empty() ? std::string() : "# MkFx graph nodes\n" + writeGraph(part);
}

std::vector<int> pasteNodes(Graph& graph, std::string_view text, float dx, float dy) {
    std::vector<int> added;
    const std::string_view head = "# MkFx graph nodes\n";
    Graph part;
    if (text.substr(0, head.size()) != head) return added;
    readGraph(part, text.substr(head.size()));
    std::map<int, int> to;
    for (const GraphNode& n : part.nodes) {
        const int id = addNode(graph, n.kind, n.x + dx, n.y + dy);
        if (!id) continue;
        GraphNode own = n;
        own.id = id, own.x += dx, own.y += dy;
        *findNode(graph, id) = std::move(own);
        to[n.id] = id;
        added.push_back(id);
    }
    for (const GraphLink& l : part.links)
        if (to.count(l.from) && to.count(l.to)) connect(graph, {to[l.from], l.out, to[l.to], l.in});
    return added;
}

std::vector<std::string> graphParams(const Graph& graph) {
    std::vector<std::string> names;
    for (const GraphNode& n : graph.nodes)
        if (n.kind == "param" && !n.text.empty() && std::find(names.begin(), names.end(), n.text) == names.end()) names.push_back(n.text);
    return names;
}

// ---------------------------------------------------------------- Compiling

namespace {

// An operand while compiling: a constant, or the instruction whose result it is
struct Value {
    bool constant = true;
    bool single = true; // one number
    uint32_t index = 0;
};

struct Instruction {
    GraphOp op = GraphOp::Count;
    uint32_t aux = 0;
    Value a, b, c;
    bool single = true;
};

bool inputNamed(std::string_view name, GraphInput& input) {
    constexpr std::pair<std::string_view, GraphInput> list[] = {{"life", GraphInput::Life}, {"age", GraphInput::Age}, {"lifetime", GraphInput::Lifetime}, {"number", GraphInput::Number},
        {"position", GraphInput::Position}, {"velocity", GraphInput::Velocity}, {"size", GraphInput::Size}, {"color", GraphInput::Color}, {"alpha", GraphInput::Alpha}, {"step", GraphInput::Step}};
    for (const auto& [key, value] : list)
        if (key == name) return input = value, true;
    return false;
}

class Compiler {
public:
    Compiler(const Graph& graph, const std::vector<Param>& params, std::vector<GraphProblem>* problems) : m_graph(graph), m_params(params), m_problems(problems) {}

    Program run() {
        for (size_t i = 0; i < kGraphPhases; ++i) {
            constexpr const char* kResults[] = {"birth", "step", "look"};
            const auto node = std::find_if(m_graph.nodes.begin(), m_graph.nodes.end(), [&](const GraphNode& n) { return n.kind == kResults[i]; });
            if (node != m_graph.nodes.end()) phase(static_cast<GraphPhase>(i), *node);
        }
        // Points of curves stand behind the values: from here on their places are known
        const uint32_t plain = static_cast<uint32_t>(m_program.constants.size());
        m_program.plain = plain;
        m_program.constants.insert(m_program.constants.end(), m_tables.begin(), m_tables.end());
        for (size_t i = 0; i < m_program.code.size(); i += 2) {
            const GraphOp op = static_cast<GraphOp>(m_program.code[i] & 0xFFu);
            if (op != GraphOp::Curve && op != GraphOp::Gradient && op != GraphOp::GradientAlpha) continue;
            uint32_t& word = m_program.code[i + 1];
            const uint32_t table = (word >> 9) & 0x1FFu;
            word = (word & ~(0x1FFu << 9)) | ((kGraphRegisters + plain + table) & 0x1FFu) << 9;
        }
        if (m_program.constants.size() > kGraphConstants) fail(0, "the graph has too many numbers and curves");
        for (const GraphNode& n : m_graph.nodes) // a name that is wrong is said even where nothing uses the node
            if (n.kind == "param" && !m_asked.count(n.id)) paramOf(n);
        return m_failed ? Program{} : std::move(m_program);
    }

private:
    using From = Program::Constant::From;

    void problem(int node, std::string message) {
        if (m_problems) m_problems->push_back({node, std::move(message)});
    }
    void fail(int node, std::string message) {
        if (!m_failed) problem(node, std::move(message));
        m_failed = true;
    }

    // ---- values

    Value constant(From from, Vec4 value, bool single, std::string param = {}) {
        const Program::Constant c{from, value, std::move(param)};
        const auto at = std::find(m_program.constants.begin(), m_program.constants.end(), c);
        const Value v{true, single, static_cast<uint32_t>(at - m_program.constants.begin())};
        if (at == m_program.constants.end()) m_program.constants.push_back(c);
        return v;
    }
    Value literal(Vec3 v) { return constant(From::Literal, {plain(v.x), plain(v.y), plain(v.z), 0.0f}, v.x == v.y && v.y == v.z); }
    Value literal(float v) { return literal(all(v)); }

    Value emit(GraphOp op, Value a, Value b, Value c, bool single, uint32_t aux = 0) {
        const auto key = std::tuple(op, aux, a.constant, a.index, b.constant, b.index, c.constant, c.index);
        if (const auto known = m_known.find(key); known != m_known.end()) return {false, single, known->second};
        m_code.push_back({op, aux, a, b, c, single});
        const uint32_t index = static_cast<uint32_t>(m_code.size() - 1);
        m_known[key] = index;
        return {false, single, index};
    }
    Value one(GraphOp op, Value a) { return emit(op, a, {}, {}, a.single); }
    Value two(GraphOp op, Value a, Value b) { return emit(op, a, b, {}, a.single && b.single); }
    Value add(Value a, Value b) { return two(GraphOp::Add, a, b); }
    Value subtract(Value a, Value b) { return two(GraphOp::Subtract, a, b); }
    Value multiply(Value a, Value b) { return two(GraphOp::Multiply, a, b); }
    Value input(GraphInput what) {
        const bool wide = what == GraphInput::Position || what == GraphInput::Velocity || what == GraphInput::Color;
        return emit(GraphOp::Input, {}, {}, {}, !wide, static_cast<uint32_t>(what));
    }
    Value time() { return constant(From::Time, {}, true); }
    Value toFirst(Value v) { return v.single ? v : emit(GraphOp::Part, v, {}, {}, true, 0); }

    uint32_t table(const std::vector<Vec4>& points) { // its place among the tables
        for (size_t i = 0; i < m_tables.size(); i += kGraphTable)
            if (std::equal(points.begin(), points.end(), m_tables.begin() + static_cast<std::ptrdiff_t>(i), [](const Vec4& p, const Program::Constant& c) { return p == c.value; })) return static_cast<uint32_t>(i);
        for (const Vec4& p : points) m_tables.push_back({From::Literal, p, {}});
        return static_cast<uint32_t>(m_tables.size() - points.size());
    }
    Value read(GraphOp op, Value x, uint32_t at, bool single) { return emit(op, x, {true, true, at}, {}, single); }

    Value paramOf(const GraphNode& n) {
        m_asked[n.id] = true;
        for (const Param& p : m_params)
            if (p.name == n.text) return constant(From::Param, {}, !p.isColor, n.text);
        problem(n.id, n.text.empty() ? "no parameter is chosen" : "the effect has no parameter '" + n.text + "'");
        return literal(1.0f);
    }

    // ---- nodes

    Value pin(const GraphNode& n, const GraphKind& k, size_t i) {
        for (const GraphLink& l : m_graph.links) {
            if (l.to != n.id || l.in != static_cast<int>(i)) continue;
            const Value v = node(l.from, l.out);
            return k.in[i].width == 1 ? toFirst(v) : v;
        }
        switch (k.in[i].source) {
        case PinSource::Position: return input(GraphInput::Position);
        case PinSource::Life: return input(GraphInput::Life);
        case PinSource::Typed:
        case PinSource::Nothing: break;
        }
        return k.in[i].width == 1 ? literal(n.in[i].x) : literal(n.in[i]);
    }

    Value node(int id, int out) {
        const std::pair at(id, out);
        if (const auto known = m_done.find(at); known != m_done.end()) return known->second;
        const GraphNode* n = findNode(m_graph, id);
        const GraphKind* k = n ? findGraphKind(n->kind) : nullptr;
        const Value v = k ? make(*n, *k, out) : literal(0.0f);
        m_done[at] = v;
        return v;
    }

    // A position that noise is read at: in sizes, moved on by time
    Value noisePlace(const GraphNode& n, const GraphKind& k) {
        const Value at = two(GraphOp::Divide, pin(n, k, 0), pin(n, k, 1));
        return add(at, multiply(multiply(time(), pin(n, k, 2)), literal(Vec3{1.0f, 0.71f, 0.37f})));
    }

    Value make(const GraphNode& n, const GraphKind& k, int out) {
        const std::string_view kind = n.kind;
        const auto in = [&](size_t i) { return pin(n, k, i); };
        const Value zero = literal(0.0f);
        const uint32_t which = static_cast<uint32_t>(n.id) * 4u & 0xFFFFu; // of its random numbers
        if (kind == "position") {
            const Value p = input(GraphInput::Position);
            if (out == 0) return p;
            return add(emit(GraphOp::Turn, p, constant(From::Turn, {}, false), {}, false), constant(From::Place, {}, false));
        }
        if (kind == "velocity") return out == 0 ? input(GraphInput::Velocity) : emit(GraphOp::Length, input(GraphInput::Velocity), {}, {}, true);
        if (kind == "age") return input(out == 0 ? GraphInput::Life : out == 1 ? GraphInput::Age : GraphInput::Lifetime);
        if (kind == "random") {
            if (out == 2) return emit(GraphOp::RandomDirection, {}, {}, {}, false, which);
            const Value by = out == 0 ? emit(GraphOp::Random, {}, {}, {}, true, which) : emit(GraphOp::RandomVector, {}, {}, {}, false, which);
            const Value low = in(0), high = in(1);
            return emit(GraphOp::Mix, low, high, by, low.single && high.single && by.single);
        }
        if (kind == "number") return input(GraphInput::Number);
        if (kind == "memory") return input(static_cast<GraphInput>(static_cast<int>(GraphInput::MemoryA) + out));
        if (kind == "settings") return input(out == 0 ? GraphInput::Size : out == 1 ? GraphInput::Color : GraphInput::Alpha);
        if (kind == "effect") {
            if (out == 0) return constant(From::Place, {}, false);
            if (out == 1) return constant(From::Velocity, {}, false);
            return out == 2 ? time() : input(GraphInput::Step);
        }
        if (kind == "param") {
            const Value v = paramOf(n);
            if (out == 0) return v;
            return std::any_of(m_params.begin(), m_params.end(), [&](const Param& p) { return p.name == n.text; }) ? constant(From::ParamAlpha, {}, true, n.text) : v;
        }
        if (kind == "value") return literal(n.value.x);
        if (kind == "vector" || kind == "color") return literal(n.value);
        if (kind == "curve") {
            std::vector<Vec4> points(kGraphTable);
            for (uint32_t i = 0; i < kGraphTable; ++i) points[i].x = sample(n.curve, static_cast<float>(i) / (kGraphTable - 1), 0.0f);
            return read(GraphOp::Curve, in(0), table(points), true);
        }
        if (kind == "gradient") {
            std::vector<Vec4> points(kGraphTable);
            for (uint32_t i = 0; i < kGraphTable; ++i) {
                const Color c = sample(n.gradient, static_cast<float>(i) / (kGraphTable - 1), 0.0f);
                points[i] = {static_cast<float>(c.r()) / 255.0f, static_cast<float>(c.g()) / 255.0f, static_cast<float>(c.b()) / 255.0f, static_cast<float>(c.a()) / 255.0f};
            }
            return read(out == 0 ? GraphOp::Gradient : GraphOp::GradientAlpha, in(0), table(points), out != 0);
        }
        constexpr std::pair<std::string_view, GraphOp> kTwo[] = {{"add", GraphOp::Add}, {"subtract", GraphOp::Subtract}, {"multiply", GraphOp::Multiply}, {"divide", GraphOp::Divide},
            {"min", GraphOp::Min}, {"max", GraphOp::Max}, {"power", GraphOp::Power}, {"modulo", GraphOp::Modulo}};
        for (const auto& [key, op] : kTwo)
            if (key == kind) return two(op, in(0), in(1));
        constexpr std::pair<std::string_view, GraphOp> kOne[] = {{"abs", GraphOp::Abs}, {"floor", GraphOp::Floor}, {"fraction", GraphOp::Fraction}};
        for (const auto& [key, op] : kOne)
            if (key == kind) return one(op, in(0));
        if (kind == "sine") return one(out == 0 ? GraphOp::Sine : GraphOp::Cosine, in(0));
        if (kind == "mix") return mix(in(0), in(1), in(2));
        if (kind == "remap") {
            const Value x = two(GraphOp::Divide, subtract(in(0), in(1)), subtract(in(2), in(1)));
            return mix(in(3), in(4), two(GraphOp::Min, two(GraphOp::Max, x, zero), literal(1.0f)));
        }
        if (kind == "clamp") return two(GraphOp::Min, two(GraphOp::Max, in(0), in(1)), in(2));
        if (kind == "smoothstep") return emit(GraphOp::Smooth, in(0), in(1), in(2), true);
        if (kind == "if") return choose(emit(GraphOp::Above, in(0), in(1), {}, true), in(2), in(3));
        if (kind == "split") return part(in(0), static_cast<uint32_t>(out));
        if (kind == "combine") return emit(GraphOp::Combine, in(0), in(1), in(2), false);
        if (kind == "length") return length(in(0), out == 0);
        if (kind == "dot") return emit(GraphOp::Dot, in(0), in(1), {}, true);
        if (kind == "cross") return emit(GraphOp::Cross, in(0), in(1), {}, false);
        if (kind == "formula") return formula(n, k);
        if (kind == "noise") return emit(out == 0 ? GraphOp::Noise : GraphOp::NoiseVector, noisePlace(n, k), {}, {}, out == 0);
        if (kind == "swirl") return multiply(emit(GraphOp::Swirl, noisePlace(n, k), {}, {}, false), in(3));
        if (kind == "pull") {
            const Value way = subtract(in(0), input(GraphInput::Position));
            return out == 0 ? multiply(length(way, false), in(1)) : length(way, true);
        }
        if (kind == "axis") {
            const Value from = subtract(input(GraphInput::Position), in(0)), axis = length(in(1), false);
            const Value height = emit(GraphOp::Dot, from, axis, {}, true);
            if (out == 3) return height;
            const Value away = subtract(from, multiply(axis, height));
            if (out == 2) return length(away, true);
            const Value outward = length(away, false);
            return out == 1 ? outward : emit(GraphOp::Cross, axis, outward, {}, false);
        }
        if (kind == "rotate") return emit(GraphOp::Around, in(0), in(1), in(2), false);
        if (kind == "fromworld") return emit(GraphOp::Turn, in(0), constant(From::Back, {}, false), {}, false);
        return zero;
    }

    Value mix(Value a, Value b, Value t) { return emit(GraphOp::Mix, a, b, t, a.single && b.single && t.single); }
    Value choose(Value when, Value a, Value b) { return emit(GraphOp::Choose, a, b, toFirst(when), a.single && b.single); }
    Value part(Value v, uint32_t i) { return v.single ? v : emit(GraphOp::Part, v, {}, {}, true, i); }
    Value length(Value v, bool number) { return emit(number ? GraphOp::Length : GraphOp::Normalize, v, {}, {}, number); }

    // ---- formulas

    struct Text {
        std::string_view rest;
        const GraphNode& node;
        const GraphKind& kind;
        std::string error;
        int depth = 0;
    };
    static void skip(Text& t) {
        while (!t.rest.empty() && (t.rest[0] == ' ' || t.rest[0] == '\t' || t.rest[0] == '\n')) t.rest.remove_prefix(1);
    }
    static bool take(Text& t, std::string_view what) {
        skip(t);
        if (t.rest.substr(0, what.size()) != what) return false;
        t.rest.remove_prefix(what.size());
        return true;
    }
    Value wrong(Text& t, std::string message) {
        if (t.error.empty()) t.error = std::move(message);
        t.rest = {};
        return literal(0.0f);
    }

    Value formula(const GraphNode& n, const GraphKind& k) {
        for (size_t i = 0; i < k.in.size(); ++i) pin(n, k, i); // before the text, which may use them from deep within. One it doesn't use is left out again
        Text t{n.text, n, k, {}};
        Value v = choice(t);
        skip(t);
        if (t.error.empty() && !t.rest.empty()) wrong(t, "'" + std::string(t.rest.substr(0, 12)) + "' isn't understood here");
        if (t.error.empty()) return v;
        if (!m_told[n.id]) problem(n.id, t.error);
        m_told[n.id] = true;
        return literal(0.0f);
    }
    Value choice(Text& t) { // a > b ? c : d
        if (++t.depth > 64) return wrong(t, "the formula goes too deep");
        Value v = sum(t);
        if (take(t, ">")) v = emit(GraphOp::Above, toFirst(v), toFirst(sum(t)), {}, true);
        else if (take(t, "<")) {
            const Value right = toFirst(sum(t));
            v = emit(GraphOp::Above, right, toFirst(v), {}, true);
        }
        if (take(t, "?")) {
            const Value yes = choice(t);
            if (!take(t, ":")) return wrong(t, "':' is missing");
            v = choose(v, yes, choice(t));
        }
        --t.depth;
        return v;
    }
    Value sum(Text& t) {
        Value v = product(t);
        for (;;) {
            if (take(t, "+")) v = add(v, product(t));
            else if (take(t, "-")) v = subtract(v, product(t));
            else return v;
        }
    }
    Value product(Text& t) {
        Value v = sign(t);
        for (;;) {
            if (take(t, "*")) v = multiply(v, sign(t));
            else if (take(t, "/")) v = two(GraphOp::Divide, v, sign(t));
            else if (take(t, "%")) v = two(GraphOp::Modulo, v, sign(t));
            else return v;
        }
    }
    Value sign(Text& t) {
        bool minus = false;
        while (take(t, "-")) minus = !minus;
        Value v = simple(t);
        if (take(t, "^")) {
            if (++t.depth > 64) return wrong(t, "the formula goes too deep");
            v = two(GraphOp::Power, v, sign(t));
            --t.depth;
        }
        return minus ? subtract(literal(0.0f), v) : v;
    }
    Value simple(Text& t) {
        skip(t);
        if (t.rest.empty()) return wrong(t, "the formula ends too early");
        Value v;
        const char c = t.rest[0];
        const auto letter = [](char x) { return (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || x == '_'; };
        const auto digit = [](char x) { return x >= '0' && x <= '9'; };
        if (take(t, "(")) {
            v = choice(t);
            if (!take(t, ")")) return wrong(t, "')' is missing");
        } else if (digit(c) || c == '.') {
            float x = 0.0f;
            const char* const end = readFloat(t.rest.data(), t.rest.data() + t.rest.size(), x);
            if (!end) return wrong(t, "a number can't be read");
            t.rest.remove_prefix(static_cast<size_t>(end - t.rest.data()));
            v = literal(x);
        } else if (letter(c)) {
            size_t n = 1;
            while (n < t.rest.size() && (letter(t.rest[n]) || digit(t.rest[n]))) ++n;
            const std::string_view name = t.rest.substr(0, n);
            t.rest.remove_prefix(n);
            v = take(t, "(") ? call(t, name) : named(t, name);
        } else return wrong(t, "'" + std::string(1, c) + "' isn't understood here");
        while (t.rest.size() > 1 && t.rest[0] == '.' && letter(t.rest[1])) { // .x .y .z
            const size_t which = std::string_view("xyz").find(t.rest[1]);
            if (which == std::string_view::npos || (t.rest.size() > 2 && letter(t.rest[2]))) return wrong(t, "after a point only x, y or z");
            t.rest.remove_prefix(2);
            v = part(v, static_cast<uint32_t>(which));
        }
        return v;
    }
    Value named(Text& t, std::string_view name) {
        if (const int pinNumber = pinOf(t.kind.in, name); pinNumber >= 0) return pin(t.node, t.kind, static_cast<size_t>(pinNumber));
        GraphInput what{};
        if (inputNamed(name, what)) return input(what);
        if (name == "time") return time();
        if (name == "pi") return literal(3.14159265f);
        for (const Param& p : m_params)
            if (p.name == name) return constant(From::Param, {}, !p.isColor, std::string(name));
        return wrong(t, "nothing is called '" + std::string(name) + "'");
    }
    Value call(Text& t, std::string_view name) {
        if (++t.depth > 64) return wrong(t, "the formula goes too deep");
        Value v[5];
        size_t n = 0;
        if (!take(t, ")")) {
            do {
                if (n == 5) return wrong(t, std::string(name) + "() has too many values");
                v[n++] = choice(t);
            } while (take(t, ","));
            if (!take(t, ")")) return wrong(t, "')' is missing");
        }
        --t.depth;
        struct Function {
            std::string_view name;
            size_t values;
            GraphOp op;
            int kind; // 0: as wide as its values, 1: one number, 3: three
        };
        constexpr Function kFunctions[] = {{"abs", 1, GraphOp::Abs, 0}, {"floor", 1, GraphOp::Floor, 0}, {"frac", 1, GraphOp::Fraction, 0}, {"min", 2, GraphOp::Min, 0}, {"max", 2, GraphOp::Max, 0},
            {"mod", 2, GraphOp::Modulo, 0}, {"pow", 2, GraphOp::Power, 0}, {"mix", 3, GraphOp::Mix, 0}, {"smoothstep", 3, GraphOp::Smooth, 1}, {"dot", 2, GraphOp::Dot, 1}, {"cross", 2, GraphOp::Cross, 3},
            {"length", 1, GraphOp::Length, 1}, {"normalize", 1, GraphOp::Normalize, 3}, {"vec", 3, GraphOp::Combine, 3}, {"noise", 1, GraphOp::Noise, 1}, {"swirl", 1, GraphOp::Swirl, 3},
            {"sin", 1, GraphOp::Sine, 0}, {"cos", 1, GraphOp::Cosine, 0}, {"sqrt", 1, GraphOp::Power, 0}, {"clamp", 3, GraphOp::Min, 0}};
        for (const Function& f : kFunctions) {
            if (f.name != name) continue;
            if (n != f.values) return wrong(t, std::string(name) + "() takes " + std::to_string(f.values) + (f.values == 1 ? " value" : " values"));
            if (name == "sin" || name == "cos") return one(f.op, multiply(v[0], literal(0.159154943f))); // radians here, as in code
            if (name == "sqrt") return two(f.op, v[0], literal(0.5f));
            if (name == "clamp") return two(GraphOp::Min, two(GraphOp::Max, v[0], v[1]), v[2]);
            if (f.op == GraphOp::Smooth || f.op == GraphOp::Combine)
                for (Value& x : v) x = toFirst(x);
            bool single = true;
            for (size_t i = 0; i < n; ++i) single &= v[i].single;
            return emit(f.op, v[0], v[1], v[2], f.kind == 1 || (f.kind == 0 && single));
        }
        return wrong(t, "there is no function " + std::string(name) + "()");
    }

    // ---- a phase

    void phase(GraphPhase which, const GraphNode& n) {
        static const std::map<std::string_view, GraphOutput> kOutputs = {{"position", GraphOutput::Position}, {"velocity", GraphOutput::Velocity}, {"lifetime", GraphOutput::Lifetime}, {"angle", GraphOutput::Angle},
            {"a", GraphOutput::MemoryA}, {"b", GraphOutput::MemoryB}, {"c", GraphOutput::MemoryC}, {"d", GraphOutput::MemoryD}, {"force", GraphOutput::Force}, {"kill", GraphOutput::Kill},
            {"size", GraphOutput::Size}, {"color", GraphOutput::Color}, {"alpha", GraphOutput::Alpha}};
        const GraphKind& k = *findGraphKind(n.kind);
        m_code.clear(), m_known.clear(), m_done.clear();
        m_inputs = 0;
        uint32_t outputs = 0;
        for (size_t i = 0; i < k.in.size(); ++i) {
            if (std::none_of(m_graph.links.begin(), m_graph.links.end(), [&](const GraphLink& l) { return l.to == n.id && l.in == static_cast<int>(i); })) continue;
            const GraphOutput to = kOutputs.at(k.in[i].name);
            const Value v = pin(n, k, i);
            emit(GraphOp::Output, v, {}, {}, v.single, static_cast<uint32_t>(to));
            outputs |= bitOf(to);
        }
        if (!outputs) return;
        strip();
        if (m_code.size() > kGraphInstructions) return fail(n.id, "the graph is too long (" + std::to_string(m_code.size()) + " steps, " + std::to_string(kGraphInstructions) + " fit)");
        // Registers: one is free again after the last instruction that reads it
        std::vector<uint32_t> last(m_code.size(), 0), place(m_code.size(), 0), open;
        for (uint32_t i = 0; i < m_code.size(); ++i)
            for (const Value* v : {&m_code[i].a, &m_code[i].b, &m_code[i].c})
                if (!v->constant) last[v->index] = i;
        for (uint32_t r = kGraphRegisters; r-- > 0;) open.push_back(r);
        Program::Part& part = m_program.parts[static_cast<size_t>(which)];
        part.first = static_cast<uint32_t>(m_program.code.size() / 2), part.count = static_cast<uint32_t>(m_code.size());
        part.inputs = m_inputs, part.outputs = outputs;
        for (uint32_t i = 0; i < m_code.size(); ++i) {
            const Instruction& c = m_code[i];
            const auto operand = [&](const Value& v) { return v.constant ? (usesTable(c.op) && &v == &c.b ? v.index : kGraphRegisters + v.index) & 0x1FFu : place[v.index]; };
            const uint32_t word = operand(c.a) | operand(c.b) << 9 | operand(c.c) << 18 | (c.a.single ? 1u << 27 : 0u) | (c.b.single ? 1u << 28 : 0u) | (c.c.single ? 1u << 29 : 0u) | (c.single ? 1u << 30 : 0u);
            uint32_t freed[3];
            size_t count = 0;
            for (const Value* v : {&c.a, &c.b, &c.c})
                if (!v->constant && last[v->index] == i && std::find(freed, freed + count, v->index) == freed + count) freed[count++] = v->index, open.push_back(place[v->index]);
            if (c.op != GraphOp::Output) {
                if (open.empty()) return fail(n.id, "the graph needs too many values at the same time");
                place[i] = open.back();
                open.pop_back();
            }
            m_program.code.push_back(static_cast<uint32_t>(c.op) | place[i] << 8 | c.aux << 16);
            m_program.code.push_back(word);
        }
        if (m_program.constants.size() + m_tables.size() > kGraphConstants) fail(n.id, "the graph has too many numbers and curves");
    }
    // Takes out what no result needs (the pins a formula doesn't name)
    void strip() {
        std::vector<char> needed(m_code.size(), 0);
        for (size_t i = m_code.size(); i-- > 0;) {
            if (m_code[i].op == GraphOp::Output) needed[i] = 1;
            if (!needed[i]) continue;
            for (const Value* v : {&m_code[i].a, &m_code[i].b, &m_code[i].c})
                if (!v->constant) needed[v->index] = 1;
        }
        std::vector<Instruction> kept;
        std::vector<uint32_t> moved(m_code.size(), 0);
        m_inputs = 0;
        for (size_t i = 0; i < m_code.size(); ++i) {
            if (!needed[i]) continue;
            Instruction c = m_code[i];
            for (Value* v : {&c.a, &c.b, &c.c})
                if (!v->constant) v->index = moved[v->index];
            if (c.op == GraphOp::Input) m_inputs |= 1u << c.aux;
            moved[i] = static_cast<uint32_t>(kept.size());
            kept.push_back(c);
        }
        m_code = std::move(kept);
    }
    static bool usesTable(GraphOp op) { return op == GraphOp::Curve || op == GraphOp::Gradient || op == GraphOp::GradientAlpha; }

    const Graph& m_graph;
    const std::vector<Param>& m_params;
    std::vector<GraphProblem>* m_problems;
    Program m_program;
    std::vector<Program::Constant> m_tables;
    std::vector<Instruction> m_code;
    std::map<std::tuple<GraphOp, uint32_t, bool, uint32_t, bool, uint32_t, bool, uint32_t>, uint32_t> m_known;
    std::map<std::pair<int, int>, Value> m_done;
    std::map<int, bool> m_asked, m_told;
    uint32_t m_inputs = 0;
    bool m_failed = false;
};

} // namespace

Program compile(const Graph& graph, const std::vector<Param>& params, std::vector<GraphProblem>* problems) {
    if (graph.empty()) return {};
    return Compiler(graph, params, problems).run();
}

std::vector<Vec4> constantsOf(const Program& program, const std::vector<Param>& params, const GraphFrame& frame) {
    using From = Program::Constant::From;
    std::vector<Vec4> out;
    out.reserve(program.constants.size());
    for (const Program::Constant& c : program.constants) {
        const Quat& q = frame.rotation;
        switch (c.from) {
        case From::Literal: out.push_back(c.value); break;
        case From::Param:
        case From::ParamAlpha: {
            Vec4 v{1.0f, 1.0f, 1.0f, 1.0f};
            for (const Param& p : params) {
                if (p.name != c.param) continue;
                if (p.isColor) v = {static_cast<float>(p.color.r()) / 255.0f, static_cast<float>(p.color.g()) / 255.0f, static_cast<float>(p.color.b()) / 255.0f, static_cast<float>(p.color.a()) / 255.0f};
                else v = {plain(p.value), plain(p.value), plain(p.value), plain(p.value)};
            }
            out.push_back(c.from == From::Param ? v : Vec4{v.w, v.w, v.w, v.w});
            break;
        }
        case From::Place: out.push_back({frame.place.x, frame.place.y, frame.place.z, 0.0f}); break;
        case From::Velocity: {
            const Vec3 v = rotate(Quat{-q.x, -q.y, -q.z, q.w}, frame.velocity);
            out.push_back({v.x, v.y, v.z, 0.0f});
            break;
        }
        case From::Turn: out.push_back({q.x, q.y, q.z, q.w}); break;
        case From::Back: out.push_back({-q.x, -q.y, -q.z, q.w}); break;
        case From::Time: out.push_back({frame.time, frame.time, frame.time, 0.0f}); break;
        }
    }
    return out;
}

std::vector<uint32_t> packed(const Program& program, const std::vector<Vec4>& constants) {
    std::vector<uint32_t> out;
    if (program.empty()) return out;
    const auto bits = [](float v) { return std::bit_cast<uint32_t>(v); };
    out.reserve(16 + constants.size() * 4 + program.code.size());
    const uint32_t code = 64 + static_cast<uint32_t>(constants.size()) * 16; // bytes from the start
    for (const Program::Part& p : program.parts) out.insert(out.end(), {code + p.first * 8, p.count, p.inputs, p.outputs});
    out.insert(out.end(), {static_cast<uint32_t>(constants.size()), 0u, 0u, 0u});
    for (const Vec4& c : constants) out.insert(out.end(), {bits(c.x), bits(c.y), bits(c.z), bits(c.w)});
    out.insert(out.end(), program.code.begin(), program.code.end());
    return out;
}

// ---------------------------------------------------------------- Running

namespace {

constexpr float kTwoPi = 6.28318530718f;

float fade(float t) { return t * t * (3.0f - 2.0f * t); }

// Value noise of the lattice's corners, -1..1, and how it changes along each axis
struct Noise {
    float value;
    Vec3 slope;
};
float corner(int32_t x, int32_t y, int32_t z, uint32_t what) {
    const uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(y) * 0xD8163841u ^ static_cast<uint32_t>(z) * 0xCB1AB31Fu;
    return particleMix(h, what) * 2.0f - 1.0f;
}
Noise noiseAt(Vec3 p, uint32_t what) {
    const auto cell = [](float v) { return static_cast<int32_t>(v > -1.0e9f ? std::min(v, 1.0e9f) : -1.0e9f); }; // nan too
    const int32_t ix = cell(std::floor(p.x)), iy = cell(std::floor(p.y)), iz = cell(std::floor(p.z));
    const float tx = p.x - std::floor(p.x), ty = p.y - std::floor(p.y), tz = p.z - std::floor(p.z);
    const auto slope = [](float a) { return 6.0f * a * (1.0f - a); };
    const float x = fade(tx), y = fade(ty), z = fade(tz);
    float c[8];
    for (int32_t i = 0; i < 8; ++i) c[i] = corner(ix + (i & 1), iy + ((i >> 1) & 1), iz + (i >> 2), what);
    const auto mix = [](float a, float b, float k) { return a + (b - a) * k; };
    const float x00 = mix(c[0], c[1], x), x10 = mix(c[2], c[3], x), x01 = mix(c[4], c[5], x), x11 = mix(c[6], c[7], x);
    return {mix(mix(x00, x10, y), mix(x01, x11, y), z),
            {slope(tx) * mix(mix(c[1] - c[0], c[3] - c[2], y), mix(c[5] - c[4], c[7] - c[6], y), z), slope(ty) * mix(x10 - x00, x11 - x01, z), slope(tz) * (mix(x01, x11, y) - mix(x00, x10, y))}};
}
constexpr uint32_t kNoiseSeed = 21; // three of them, apart from the fields' own noise

} // namespace

Machine::Machine(const Program& program, const std::vector<Vec4>& constants, uint32_t most) : m_program(program), m_constants(constants), m_plain(program.plain) {
    for (size_t i = 0; i < m_plain.size(); ++i) {
        std::fill_n(m_plain[i][0].begin(), most, constants[i].x);
        std::fill_n(m_plain[i][1].begin(), most, constants[i].y);
        std::fill_n(m_plain[i][2].begin(), most, constants[i].z);
    }
}

void Machine::run(GraphPhase phase, uint32_t count) {
    const Program::Part& part = m_program.part(phase);
    const size_t n = count;
    for (uint32_t at = part.first; at < part.first + part.count; ++at) {
        const uint32_t word = m_program.code[at * 2], operands = m_program.code[at * 2 + 1], aux = word >> 16;
        const GraphOp op = static_cast<GraphOp>(word & 0xFFu);
        const uint32_t ia = operands & 0x1FFu, ib = (operands >> 9) & 0x1FFu, ic = (operands >> 18) & 0x1FFu;
        const bool table = op == GraphOp::Curve || op == GraphOp::Gradient || op == GraphOp::GradientAlpha;
        const auto source = [&](uint32_t i) -> const Register& { return i < kGraphRegisters ? m_registers[i] : m_plain[i - kGraphRegisters]; };
        static const Register kNone{};
        const Register &a = ia < kGraphRegisters || !m_plain.empty() ? source(ia) : kNone, &b = table || (ib >= kGraphRegisters && m_plain.empty()) ? kNone : source(ib),
                       &c = ic >= kGraphRegisters && m_plain.empty() ? kNone : source(ic);
        const size_t sa = (operands >> 27) & 1u, sb = (operands >> 28) & 1u, sc = (operands >> 29) & 1u;
        const size_t wide = (operands >> 30) & 1u ? 1 : 3;
        Register& to = m_registers[(word >> 8) & 0xFFu];
        // Number by number. The result may stand where an operand does: one that is a single number is read by each of the three, so it is copied first
        const auto lanes = [&](auto&& f) {
            Lane copies[3];
            const Register* from[3] = {&a, &b, &c};
            const size_t single[3] = {sa, sb, sc};
            const float* lane[3][3];
            for (size_t k = 0; k < 3; ++k) {
                const bool clash = wide == 3 && single[k] && from[k] == &to;
                if (clash) std::copy_n((*from[k])[0].begin(), n, copies[k].begin());
                for (size_t i = 0; i < 3; ++i) lane[k][i] = clash ? copies[k].data() : (*from[k])[single[k] ? 0 : i].data();
            }
            for (size_t i = 0; i < wide; ++i) {
                float* const t = to[i].data();
                const float *x = lane[0][i], *y = lane[1][i], *z = lane[2][i];
                for (size_t p = 0; p < n; ++p) t[p] = f(x[p], y[p], z[p]);
            }
        };
        const auto vec = [&](const Register& r, size_t single, size_t p) { return Vec3{r[0][p], r[single ? 0 : 1][p], r[single ? 0 : 2][p]}; };
        const auto put = [&](size_t p, Vec3 v) { to[0][p] = v.x, to[1][p] = v.y, to[2][p] = v.z; };
        const auto dot = [](Vec3 x, Vec3 y) { return x.x * y.x + x.y * y.y + x.z * y.z; };
        const auto cross = [](Vec3 x, Vec3 y) { return Vec3{x.y * y.z - x.z * y.y, x.z * y.x - x.x * y.z, x.x * y.y - x.y * y.x}; };
        const auto unit = [&](Vec3 v) {
            const float len = std::sqrt(dot(v, v));
            return len > 1e-9f ? Vec3{v.x / len, v.y / len, v.z / len} : Vec3{};
        };
        switch (op) {
        case GraphOp::Input:
            for (size_t i = 0; i < wide; ++i) std::copy_n(in[aux][i].begin(), n, to[i].begin());
            break;
        case GraphOp::Output:
            for (size_t i = 0; i < 3; ++i) std::copy_n(a[sa ? 0 : i].begin(), n, out[aux][i].begin());
            break;
        case GraphOp::Add: lanes([](float x, float y, float) { return x + y; }); break;
        case GraphOp::Subtract: lanes([](float x, float y, float) { return x - y; }); break;
        case GraphOp::Multiply: lanes([](float x, float y, float) { return x * y; }); break;
        case GraphOp::Divide: lanes([](float x, float y, float) { return y == 0.0f ? 0.0f : x / y; }); break;
        case GraphOp::Min: lanes([](float x, float y, float) { return y < x ? y : x; }); break;
        case GraphOp::Max: lanes([](float x, float y, float) { return y > x ? y : x; }); break;
        case GraphOp::Mix: lanes([](float x, float y, float t) { return x + (y - x) * t; }); break;
        case GraphOp::Power: lanes([](float x, float y, float) { return x <= 0.0f ? 0.0f : std::pow(x, y); }); break;
        case GraphOp::Abs: lanes([](float x, float, float) { return std::fabs(x); }); break;
        case GraphOp::Floor: lanes([](float x, float, float) { return std::floor(x); }); break;
        case GraphOp::Fraction: lanes([](float x, float, float) { return x - std::floor(x); }); break;
        case GraphOp::Modulo: lanes([](float x, float y, float) { return y == 0.0f ? 0.0f : x - y * std::floor(x / y); }); break;
        case GraphOp::Sine: lanes([](float x, float, float) { return std::sin((x - std::floor(x)) * kTwoPi); }); break;
        case GraphOp::Cosine: lanes([](float x, float, float) { return std::cos((x - std::floor(x)) * kTwoPi); }); break;
        case GraphOp::Smooth:
            lanes([](float from, float end, float x) {
                const float t = end == from ? (x < from ? 0.0f : 1.0f) : (x - from) / (end - from);
                return fade(t > 0.0f ? (t < 1.0f ? t : 1.0f) : 0.0f);
            });
            break;
        case GraphOp::Above: lanes([](float x, float y, float) { return x > y ? 1.0f : 0.0f; }); break;
        case GraphOp::Choose: lanes([](float x, float y, float when) { return when != 0.0f ? x : y; }); break;
        case GraphOp::Dot:
            for (size_t p = 0; p < n; ++p) to[0][p] = dot(vec(a, sa, p), vec(b, sb, p));
            break;
        case GraphOp::Cross:
            for (size_t p = 0; p < n; ++p) put(p, cross(vec(a, sa, p), vec(b, sb, p)));
            break;
        case GraphOp::Length:
            for (size_t p = 0; p < n; ++p) {
                const Vec3 v = vec(a, sa, p);
                to[0][p] = std::sqrt(dot(v, v));
            }
            break;
        case GraphOp::Normalize:
            for (size_t p = 0; p < n; ++p) put(p, unit(vec(a, sa, p)));
            break;
        case GraphOp::Part:
            if (&a[sa ? 0 : aux] != &to[0]) std::copy_n(a[sa ? 0 : std::min(aux, 2u)].begin(), n, to[0].begin());
            break;
        case GraphOp::Combine:
            for (size_t p = 0; p < n; ++p) put(p, {a[0][p], b[0][p], c[0][p]});
            break;
        case GraphOp::Random:
            for (size_t p = 0; p < n; ++p) to[0][p] = particleMix(seed[p], 0x1000u + aux);
            break;
        case GraphOp::RandomVector:
            for (size_t p = 0; p < n; ++p) put(p, {particleMix(seed[p], 0x1000u + aux), particleMix(seed[p], 0x1001u + aux), particleMix(seed[p], 0x1002u + aux)});
            break;
        case GraphOp::RandomDirection:
            for (size_t p = 0; p < n; ++p) {
                const float z = particleMix(seed[p], 0x1000u + aux) * 2.0f - 1.0f, turn = particleMix(seed[p], 0x1001u + aux) * kTwoPi, r = std::sqrt(std::max(1.0f - z * z, 0.0f));
                put(p, {r * std::cos(turn), r * std::sin(turn), z});
            }
            break;
        case GraphOp::Noise:
            for (size_t p = 0; p < n; ++p) to[0][p] = noiseAt(vec(a, sa, p), kNoiseSeed).value;
            break;
        case GraphOp::NoiseVector:
            for (size_t p = 0; p < n; ++p) {
                const Vec3 place = vec(a, sa, p);
                put(p, {noiseAt(place, kNoiseSeed).value, noiseAt(place, kNoiseSeed + 1).value, noiseAt(place, kNoiseSeed + 2).value});
            }
            break;
        case GraphOp::Swirl:
            for (size_t p = 0; p < n; ++p) {
                const Vec3 place = vec(a, sa, p), x = noiseAt(place, kNoiseSeed).slope, y = noiseAt(place, kNoiseSeed + 1).slope, z = noiseAt(place, kNoiseSeed + 2).slope;
                put(p, {z.y - y.z, x.z - z.x, y.x - x.y});
            }
            break;
        case GraphOp::Turn: {
            const Vec4 q = m_constants[ib - kGraphRegisters];
            for (size_t p = 0; p < n; ++p) put(p, rotate(Quat{q.x, q.y, q.z, q.w}, vec(a, sa, p)));
            break;
        }
        case GraphOp::Around:
            for (size_t p = 0; p < n; ++p) {
                const Vec3 v = vec(a, sa, p), axis = unit(vec(b, sb, p));
                const float turns = c[0][p], angle = (turns - std::floor(turns)) * kTwoPi, co = std::cos(angle), si = std::sin(angle), along = dot(axis, v) * (1.0f - co);
                const Vec3 side = cross(axis, v);
                put(p, {v.x * co + side.x * si + axis.x * along, v.y * co + side.y * si + axis.y * along, v.z * co + side.z * si + axis.z * along});
            }
            break;
        case GraphOp::Curve:
        case GraphOp::Gradient:
        case GraphOp::GradientAlpha: {
            const Vec4* const points = &m_constants[ib - kGraphRegisters];
            for (size_t p = 0; p < n; ++p) {
                const float x = a[0][p], t = (x > 0.0f ? (x < 1.0f ? x : 1.0f) : 0.0f) * (kGraphTable - 1);
                const uint32_t i = std::min(static_cast<uint32_t>(t), kGraphTable - 2);
                const float k = t - static_cast<float>(i);
                const Vec4 &l = points[i], &r = points[i + 1];
                if (op == GraphOp::Curve) to[0][p] = l.x + (r.x - l.x) * k;
                else if (op == GraphOp::GradientAlpha) to[0][p] = l.w + (r.w - l.w) * k;
                else put(p, {l.x + (r.x - l.x) * k, l.y + (r.y - l.y) * k, l.z + (r.z - l.z) * k});
            }
            break;
        }
        case GraphOp::Count: break;
        }
    }
}

} // namespace mkfx
