#include "MatGraph.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

namespace mkrender::tool::matgraph {

namespace {

// Code is kept on one line of the file: \n and \\ stand for a new line and a backslash
std::string escape(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\\') out += "\\\\";
        else if (c != '\r') out += c;
    }
    return out;
}

std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) out += s[i];
        else out += s[++i] == 'n' ? '\n' : s[i];
    }
    return out;
}

} // namespace

const std::vector<Kind>& kinds() {
    static const std::vector<Kind> all = {
        {"output", "Surface", "Output",
         {{"albedo", 3, ""}, {"roughness", 1, ""}, {"metallic", 1, ""}, {"emissive", 3, ""}, {"normal", 3, ""}, {"offset", 3, ""}}, {}, false, false, 1}, // value[0]: the most "offset" moves (m)

        {"uv", "UV", "Input", {}, {{"uv", 2, ""}}},
        {"ground", "World XZ", "Input", {}, {{"xz", 2, ""}}},
        {"position", "World position", "Input", {}, {{"position", 3, ""}}},
        {"normal", "World normal", "Input", {}, {{"normal", 3, ""}}},
        {"time", "Time", "Input", {}, {{"seconds", 1, ""}}},
        {"view", "View direction", "Input", {}, {{"direction", 3, ""}}},
        {"base", "Material", "Input", {}, {{"albedo", 3, ""}, {"roughness", 1, ""}, {"metallic", 1, ""}, {"emissive", 3, ""}, {"normal", 3, ""}}},

        {"float", "Number", "Value", {}, {{"value", 1, ""}}, false, false, 1},
        {"color", "Color", "Value", {}, {{"color", 3, ""}}, false, false, 3},
        {"param_float", "Number parameter", "Value", {}, {{"value", 1, ""}}, true, false, 1},
        {"param_color", "Color parameter", "Value", {}, {{"color", 3, ""}}, true, false, 3},
        {"texture", "Texture", "Value", {{"uv", 2, "input.uv"}}, {{"rgb", 3, ""}, {"r", 1, ""}}, true, true},
        {"data", "Data texture", "Value", {{"uv", 2, "input.uv"}}, {{"rgb", 3, ""}, {"r", 1, ""}}, true, true},

        {"normal_map", "Normal map", "Value", {{"uv", 2, "input.uv"}, {"strength", 1, "", 1.0f}}, {{"normal", 3, ""}}, true, true},
        {"add", "Add", "Math", {{"a", 0, ""}, {"b", 0, ""}}, {{"result", 0, ""}}},
        {"subtract", "Subtract", "Math", {{"a", 0, ""}, {"b", 0, ""}}, {{"result", 0, ""}}},
        {"multiply", "Multiply", "Math", {{"a", 0, "", 1.0f}, {"b", 0, "", 1.0f}}, {{"result", 0, ""}}},
        {"divide", "Divide", "Math", {{"a", 0, "", 1.0f}, {"b", 0, "", 1.0f}}, {{"result", 0, ""}}},
        {"lerp", "Mix", "Math", {{"a", 0, ""}, {"b", 0, "", 1.0f}, {"t", 1, "", 0.5f}}, {{"result", 0, ""}}},
        {"min", "Minimum", "Math", {{"a", 0, ""}, {"b", 0, ""}}, {{"result", 0, ""}}},
        {"max", "Maximum", "Math", {{"a", 0, ""}, {"b", 0, ""}}, {{"result", 0, ""}}},
        {"power", "Power", "Math", {{"a", 0, "", 1.0f}, {"exponent", 1, "", 2.0f}}, {{"result", 0, ""}}},
        {"saturate", "Clamp 0..1", "Math", {{"a", 0, ""}}, {{"result", 0, ""}}},
        {"oneminus", "One minus", "Math", {{"a", 0, ""}}, {{"result", 0, ""}}},
        {"sine", "Sine", "Math", {{"a", 0, ""}}, {{"result", 0, ""}}},
        {"fraction", "Fraction", "Math", {{"a", 0, ""}}, {{"result", 0, ""}}},
        {"smoothstep", "Smooth step", "Math", {{"from", 1, ""}, {"to", 1, "", 1.0f}, {"x", 1, "", 0.5f}}, {{"result", 1, ""}}},
        {"split", "Split", "Math", {{"xyz", 3, ""}}, {{"x", 1, ""}, {"y", 1, ""}, {"z", 1, ""}}},
        {"combine", "Combine", "Math", {{"x", 1, ""}, {"y", 1, ""}, {"z", 1, ""}}, {{"xyz", 3, ""}, {"xy", 2, ""}}},

        // HLSL of the user's own: a function of a..d and input. value[0] = the floats it returns
        {"custom", "Custom HLSL", "Math", {{"a", 0, ""}, {"b", 0, ""}, {"c", 0, ""}, {"d", 0, ""}}, {{"result", 3, ""}}, false, false, 1},

        {"noise", "Noise", "Pattern", {{"uv", 2, "input.worldPos.xz"}, {"scale", 1, "", 1.0f}}, {{"value", 1, ""}}},
        {"fbm", "Layered noise", "Pattern", {{"uv", 2, "input.worldPos.xz"}, {"scale", 1, "", 1.0f}}, {{"value", 1, ""}}},
        {"voronoi", "Cells", "Pattern", {{"uv", 2, "input.worldPos.xz"}, {"scale", 1, "", 1.0f}}, {{"distance", 1, ""}, {"random", 1, ""}}},
        {"pan", "Scroll", "Pattern", {{"uv", 2, "input.uv"}, {"speed x", 1, "", 0.1f}, {"speed y", 1, ""}}, {{"uv", 2, ""}}},
        {"rotate", "Rotate", "Pattern", {{"uv", 2, "input.uv"}, {"angle", 1, ""}}, {{"uv", 2, ""}}},
        {"fresnel", "Fresnel", "Pattern", {{"power", 1, "", 3.0f}}, {{"value", 1, ""}}},
    };
    return all;
}

namespace {

// Not in kinds(): where they can be depends on the file
const std::vector<Kind>& subgraphKinds() {
    static const std::vector<Kind> all = {
        {"subgraph", "Subgraph", "Subgraph", {}, {}},                                   // path = the file; its pins are the file's ports
        {"sub_in", "Subgraph input", "Port", {}, {{"value", 0, ""}}, true, false, 4},   // value: the default, value[3]: the type
        {"sub_out", "Subgraph output", "Port", {{"value", 0, ""}}, {}, true, false, 1}, // value[0]: the type
        {"cast", "Conversion", "Hidden", {{"value", 0, ""}}, {{"value", 0, ""}}, false, false, 1}, // what flatten() makes of a port
    };
    return all;
}

bool isPort(const std::string& kind) { return kind == "sub_in" || kind == "sub_out"; }
int portType(float v, int most) { return v >= 1.0f && v <= static_cast<float>(most) ? static_cast<int>(v) : 1; }

} // namespace

const Kind* findKind(const std::string& key) {
    for (const Kind& k : kinds())
        if (key == k.key) return &k;
    for (const Kind& k : subgraphKinds())
        if (key == k.key) return &k;
    return nullptr;
}

int Graph::add(const std::string& kind, float x, float y) {
    const Kind* k = findKind(kind);
    if (!k) return 0;
    Node n;
    n.id = nextId();
    n.kind = kind;
    n.x = x;
    n.y = y;
    if (k->named) n.name = k->texture ? "map" + std::to_string(n.id) : "value" + std::to_string(n.id);
    if (isPort(kind)) n.name = (kind == "sub_in" ? "in" : "out") + std::to_string(n.id);
    for (int i = 0; i < k->values; ++i) n.value[i] = kind == "output" ? kDefaultOffset : 1.0f;
    if (kind == "sub_out") n.value[0] = 3.0f;
    if (kind == "custom") n.value[0] = 3.0f, n.code = "a * b";
    for (const Pin& p : k->in) n.in.push_back(p.number);
    nodes[n.id] = n;
    return n.id;
}

void Graph::remove(int id) {
    if (const auto it = nodes.find(id); it != nodes.end()) {
        if (it->second.kind == "output") return;
        if (sub) lastId = std::max(lastId, id);
        nodes.erase(it);
        std::erase_if(links, [id](const Link& l) { return l.from == id || l.to == id; });
    } else if (!comments.erase(id))
        return;
    for (Group& g : groups) std::erase(g.members, id);
    std::erase_if(groups, [](const Group& g) { return g.members.empty(); });
}

int Graph::nextId() const {
    return std::max({lastId, nodes.empty() ? 0 : nodes.rbegin()->first, comments.empty() ? 0 : comments.rbegin()->first}) + 1;
}

int Graph::addComment(float x, float y, const std::string& text) {
    const int id = nextId();
    comments[id] = {id, x, y, text};
    return id;
}

void Graph::ungroup(const std::vector<int>& ids) {
    std::erase_if(groups, [&ids](const Group& g) {
        return std::any_of(ids.begin(), ids.end(), [&g](int id) { return std::binary_search(g.members.begin(), g.members.end(), id); });
    });
}

void Graph::group(const std::vector<int>& ids, const std::string& name) {
    std::set<int> in;
    for (const int id : ids)
        if (has(id)) in.insert(id);
    if (in.empty()) return;
    for (Group& g : groups) std::erase_if(g.members, [&in](int id) { return in.count(id) > 0; });
    std::erase_if(groups, [](const Group& g) { return g.members.empty(); });
    groups.push_back({name, {in.begin(), in.end()}});
}

bool Graph::connect(const Link& link) {
    const auto from = nodes.find(link.from), to = nodes.find(link.to);
    if (from == nodes.end() || to == nodes.end()) return false;
    const Kind *a = findKind(from->second.kind), *b = findKind(to->second.kind);
    if (!a || !b || link.out < 0 || link.in < 0) return false;
    // A subgraph's pins are its file's ports: any number here, and one the file no longer has is not connected (flatten)
    if (from->second.kind != "subgraph" && link.out >= static_cast<int>(a->out.size())) return false;
    if (to->second.kind != "subgraph" && link.in >= static_cast<int>(b->in.size())) return false;
    // A cycle: the source already depends on the target
    std::vector<int> open{link.from};
    std::set<int> seen;
    while (!open.empty()) {
        const int at = open.back();
        open.pop_back();
        if (at == link.to) return false;
        if (!seen.insert(at).second) continue;
        for (const Link& l : links)
            if (l.to == at) open.push_back(l.from);
    }
    std::erase_if(links, [&link](const Link& l) { return l.to == link.to && l.in == link.in; });
    links.push_back(link);
    return true;
}

Graph newGraph() {
    Graph g;
    g.add("output", 600.0f, 120.0f);
    return g;
}

namespace {

// Libraries disagree on reading and writing infinity, "nan" and numbers beyond float's range: a graph keeps to plain ones
float plain(float v) { return std::fabs(v) <= 1.0e30f ? v : 0.0f; }

std::string number(float v) {
    v = plain(v);
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(v));
    return text;
}

// An HLSL literal: always with a point, so it is a float
std::string literal(float v) {
    std::string s = number(v);
    if (s.find_first_of(".e") == std::string::npos) s += ".0";
    return s;
}

std::string type(int width) { return width == 1 ? "float" : "float" + std::to_string(width); }

bool identifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

} // namespace

std::string save(const Graph& graph) {
    std::string out = graph.sub ? "@format matsubgraph 1\n" : "@format matgraph 1\n";
    for (const auto& [id, n] : graph.nodes) {
        const Kind* k = findKind(n.kind);
        if (!k) continue;
        const std::string at = std::to_string(id);
        out += "node " + at + " " + n.kind + " " + number(n.x) + " " + number(n.y) + "\n";
        if (k->named) out += "name " + at + " " + n.name + "\n";
        if (!n.code.empty()) out += "code " + at + " " + escape(n.code) + "\n";
        if ((k->texture || n.kind == "subgraph") && !n.path.empty()) out += "path " + at + " " + n.path + "\n";
        for (const auto& [port, v] : n.ports) out += "port " + at + " " + std::to_string(port) + " " + number(v[0]) + " " + number(v[1]) + " " + number(v[2]) + "\n";
        if (k->values) {
            out += "value " + at;
            for (int i = 0; i < k->values; ++i) out += " " + number(n.value[i]);
            out += "\n";
        }
        for (size_t i = 0; i < n.in.size() && i < k->in.size(); ++i)
            if (n.in[i] != k->in[i].number) out += "input " + at + " " + std::to_string(i) + " " + number(n.in[i]) + "\n";
    }
    std::vector<Link> links = graph.links;
    std::sort(links.begin(), links.end(), [](const Link& a, const Link& b) { return a.to != b.to ? a.to < b.to : a.in < b.in; });
    for (const Link& l : links)
        out += "link " + std::to_string(l.from) + " " + std::to_string(l.out) + " " + std::to_string(l.to) + " " + std::to_string(l.in) + "\n";
    for (const auto& [id, c] : graph.comments)
        out += "#@comment " + std::to_string(id) + " " + number(c.x) + " " + number(c.y) + " " + escape(c.text) + "\n";
    for (const Group& g : graph.groups) {
        std::string members;
        for (const int id : g.members) members += (members.empty() ? "" : ",") + std::to_string(id);
        out += "#@group " + members + " " + escape(g.name) + "\n";
    }
    if (graph.sub && graph.lastId > std::max(graph.nodes.empty() ? 0 : graph.nodes.rbegin()->first, graph.comments.empty() ? 0 : graph.comments.rbegin()->first))
        out += "#@last " + std::to_string(graph.lastId) + "\n";
    return out;
}

namespace {

// What follows the one space after a line's numbers, as it was written
std::string remainder(std::istringstream& words) {
    std::string rest;
    std::getline(words, rest);
    if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    std::string out = unescape(rest);
    std::erase(out, '\r');
    return out;
}

// A .matgraph text, or a copied part of one (which has no output node)
bool read(const std::string& text, Graph& out, std::string& error) {
    out = Graph();
    std::vector<Comment> comments; // placed after the nodes, whose numbers come first
    std::vector<Group> groups;
    std::istringstream in(text);
    std::string line;
    int row = 0, last = 0;
    bool header = false;
    const auto fail = [&](const std::string& what) {
        error = "line " + std::to_string(row) + ": " + what;
        return false;
    };
    while (std::getline(in, line)) {
        ++row;
        std::istringstream words(line);
        std::string word;
        if (!(words >> word)) continue;
        // A damaged one is left out: to others these are remarks, and the graph stays readable
        if (word == "#@last") {
            if (int n = 0; words >> n && n > 0 && n < (1 << 24)) last = n;
        } else if (word == "#@comment") {
            Comment c;
            if (words >> c.id >> c.x >> c.y) {
                c.x = plain(c.x), c.y = plain(c.y);
                c.text = remainder(words);
                comments.push_back(std::move(c));
            }
        } else if (word == "#@group") {
            std::string members;
            if (words >> members) {
                std::replace(members.begin(), members.end(), ',', ' ');
                std::istringstream ids(members);
                Group g;
                for (int id = 0; ids >> id;) g.members.push_back(id);
                g.name = remainder(words);
                groups.push_back(std::move(g));
            }
        }
        if (word[0] == '#') continue;
        if (!header) {
            std::string format;
            int version = 0;
            if (word != "@format" || !(words >> format >> version) || (format != "matgraph" && format != "matsubgraph") || version != 1)
                return fail("not a matgraph 1 file");
            out.sub = format == "matsubgraph";
            header = true;
            continue;
        }
        int id = 0;
        if (!(words >> id)) return fail("expected a node number");
        if (word == "node") {
            Node n;
            n.id = id;
            if (!(words >> n.kind >> n.x >> n.y)) return fail("node <id> <kind> <x> <y>");
            const Kind* k = findKind(n.kind);
            if (!k || n.kind == "cast") return fail("unknown node kind '" + n.kind + "'");
            if (id <= 0 || out.nodes.count(id)) return fail("node number used twice");
            for (const Pin& p : k->in) n.in.push_back(p.number);
            n.x = plain(n.x), n.y = plain(n.y);
            if (n.kind == "output") n.value[0] = kDefaultOffset; // files from before the offset have no value line
            out.nodes[id] = n;
            continue;
        }
        if (word == "link") {
            Link l;
            l.from = id;
            if (!(words >> l.out >> l.to >> l.in) || !out.connect(l)) return fail("bad link");
            continue;
        }
        const auto it = out.nodes.find(id);
        if (it == out.nodes.end()) return fail("no node " + std::to_string(id));
        Node& n = it->second;
        if (word == "name") words >> n.name;
        else if (word == "path") words >> n.path;
        else if (word == "port" && n.kind == "subgraph") {
            int port = 0;
            std::array<float, 3> v{};
            if (!(words >> port >> v[0] >> v[1] >> v[2]) || port <= 0) return fail("bad port");
            for (float& f : v) f = plain(f);
            n.ports[port] = v;
        }
        else if (word == "code") {
            std::string rest;
            std::getline(words >> std::ws, rest);
            n.code = unescape(rest);
        }
        else if (word == "value") {
            for (float& v : n.value)
                if (!(words >> v)) break;
            for (float& v : n.value) v = plain(v);
        } else if (word == "input") {
            size_t pin = 0;
            float v = 0.0f;
            if (!(words >> pin >> v) || pin >= n.in.size()) return fail("bad input");
            n.in[pin] = plain(v);
        } else
            return fail("unknown line '" + word + "'");
    }
    if (!header) return fail("empty file");
    if (out.sub) out.lastId = last;
    for (Comment& c : comments)
        if (c.id > 0 && c.id < (1 << 24) && !out.has(c.id)) out.comments[c.id] = std::move(c);
    std::set<int> grouped;
    for (Group& g : groups) {
        std::sort(g.members.begin(), g.members.end());
        std::erase_if(g.members, [&](int id) { return !out.has(id) || !grouped.insert(id).second; });
        if (!g.members.empty()) out.groups.push_back(std::move(g));
    }
    return true;
}

} // namespace

bool load(const std::string& text, Graph& out, std::string& error) {
    if (!read(text, out, error)) return false;
    int row = static_cast<int>(std::count(text.begin(), text.end(), '\n'));
    const auto fail = [&](const std::string& what) {
        error = "line " + std::to_string(row) + ": " + what;
        return false;
    };
    const auto outputs = std::count_if(out.nodes.begin(), out.nodes.end(), [](const auto& n) { return n.second.kind == "output"; });
    const auto ports = std::count_if(out.nodes.begin(), out.nodes.end(), [](const auto& n) { return isPort(n.second.kind); });
    if (out.sub) {
        if (outputs) return fail("a subgraph has no output node");
    } else {
        if (outputs != 1) return fail("needs exactly one output node");
        if (ports) return fail("input and output ports are only in a subgraph");
    }
    return true;
}

std::string copy(const Graph& graph, const std::vector<int>& ids) {
    const std::set<int> chosen(ids.begin(), ids.end());
    Graph part;
    for (const int id : chosen) {
        if (const auto n = graph.nodes.find(id); n != graph.nodes.end() && n->second.kind != "output") part.nodes.insert(*n);
        if (const auto c = graph.comments.find(id); c != graph.comments.end()) part.comments.insert(*c);
    }
    if (part.nodes.empty() && part.comments.empty()) return {};
    for (const Link& l : graph.links)
        if (part.nodes.count(l.from) && part.nodes.count(l.to)) part.links.push_back(l);
    for (const Group& g : graph.groups)
        if (std::all_of(g.members.begin(), g.members.end(), [&part](int id) { return part.has(id); })) part.groups.push_back(g);
    return save(part);
}

bool clipOrigin(const std::string& clip, float& x, float& y) {
    Graph part;
    std::string error;
    if (!read(clip, part, error)) return false;
    bool any = false;
    const auto take = [&](float px, float py) {
        x = any ? std::min(x, px) : px;
        y = any ? std::min(y, py) : py;
        any = true;
    };
    for (const auto& [id, n] : part.nodes)
        if (n.kind != "output") take(n.x, n.y);
    for (const auto& [id, c] : part.comments) take(c.x, c.y);
    return any;
}

std::vector<int> paste(Graph& graph, const std::string& clip, float dx, float dy) {
    Graph part;
    std::string error;
    std::vector<int> added;
    if (!read(clip, part, error)) return added;
    std::map<int, int> to; // the copied number → the new one
    for (auto& [id, n] : part.nodes) {
        if (n.kind == "output" || (isPort(n.kind) && !graph.sub)) continue;
        Node own = n;
        own.id = graph.nextId();
        own.x += dx, own.y += dy;
        graph.nodes[own.id] = own;
        to[id] = own.id;
        added.push_back(own.id);
    }
    for (const auto& [id, c] : part.comments) {
        to[id] = graph.addComment(c.x + dx, c.y + dy, c.text);
        added.push_back(to[id]);
    }
    for (const Link& l : part.links)
        if (to.count(l.from) && to.count(l.to)) graph.connect({to[l.from], l.out, to[l.to], l.in});
    for (const Group& g : part.groups) {
        std::vector<int> members;
        for (const int id : g.members)
            if (to.count(id)) members.push_back(to[id]);
        graph.group(members, g.name);
    }
    return added;
}

bool filePrelude(const std::string& source, const PreviewTexture& texture, std::string& prelude, std::string& error, bool packed) {
    std::string fields, loads;
    std::istringstream lines(source);
    std::string line;
    int offset = 0; // floats; packed: where the engine puts each (none crosses a float4)
    for (int row = 1; std::getline(lines, line); ++row) {
        const size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos || line.compare(at, 8, "//@param") != 0) continue;
        std::string text = line.substr(at + 8);
        std::replace_if(text.begin(), text.end(), [](char c) { return c == ',' || c == '(' || c == ')' || c == '\r'; }, ' ');
        std::istringstream words(text);
        std::string kind, name, value;
        words >> kind >> name;
        const bool map = kind == "texture" || kind == "data" || kind == "normal";
        const int count = kind == "float" ? 1 : kind == "float2" ? 2 : kind == "float3" || kind == "color" ? 3 : kind == "float4" ? 4 : 0;
        bool ok = (map || count) && identifier(name);
        const int size = map ? 1 : count;
        if (offset % 4 + size > 4) offset += 4 - offset % 4;
        const std::string slot = "v[" + std::to_string(offset / 4) + "]." + std::string("xyzw").substr(static_cast<size_t>(offset % 4), static_cast<size_t>(size));
        offset += size;
        if (ok && offset > 16) ok = false;
        if (ok && map) {
            std::string path;
            words >> path;
            const unsigned index = packed || path.empty() || path.find("..") != std::string::npos ? ~0u : texture(path, kind);
            fields += "    SurfaceTexture " + name + ";\n";
            loads += "    p." + name + " = mkSurfaceTexture(" + (packed ? slot : literal(index == ~0u ? 0.0f : static_cast<float>(index + 1))) + ", " +
                     (kind == "normal" ? "float4(0.5, 0.5, 1.0, 1.0)" : "float4(1.0, 1.0, 1.0, 1.0)") + ");\n";
        } else if (ok) {
            std::string values;
            for (int i = 0; ok && i < count; ++i) {
                float v = 0.0f;
                ok = static_cast<bool>(words >> v);
                values += (i ? ", " : "") + literal(v);
            }
            fields += "    " + type(count) + " " + name + ";\n";
            loads += "    p." + name + " = " + (packed ? slot : count == 1 ? values : type(count) + "(" + values + ")") + ";\n";
        }
        if (!ok) {
            error = "line " + std::to_string(row) + ": not a //@param <type> <name> <default>";
            return false;
        }
    }
    prelude = fields.empty() ? std::string()
                             : "#include \"SurfaceTexture.hlsli\"\n#define MK_SURFACE_PARAMS 1\nstruct SurfaceParams\n{\n" + fields +
                                   "};\nSurfaceParams mkSurfaceParams(float4 v[4])\n{\n    SurfaceParams p;\n" + loads + "    return p;\n}\n";
    return true;
}

float vertexMax(const std::string& source) {
    std::istringstream lines(source);
    for (std::string line; std::getline(lines, line);) {
        const size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos || line.compare(at, 10, "//@vertex ") != 0) continue;
        std::istringstream words(line.substr(at + 10));
        float most = 0.0f;
        return words >> most && most > 0.0f && most <= 100.0f ? most : 0.0f;
    }
    return 0.0f;
}

ShaderCounts countShader(const std::string& listing) {
    ShaderCounts out;
    std::istringstream lines(listing);
    bool inside = false;
    for (std::string line; std::getline(lines, line);) {
        if (!inside) { // SPIR-V "%x = OpFunction", DXIL "define void @PSMain() {"
            inside = line.find(" OpFunction ") != std::string::npos || line.compare(0, 7, "define ") == 0;
            continue;
        }
        if (line.find("OpFunctionEnd") != std::string::npos || line.compare(0, 1, "}") == 0) {
            inside = false;
            continue;
        }
        const size_t at = line.find_first_not_of(" \t");
        // Comments, DXIL block labels and SPIR-V labels aren't instructions
        if (at == std::string::npos || line[at] == ';' || line.find("OpLabel") != std::string::npos) continue;
        if (line.find("Op") == std::string::npos && at == 0) continue;
        ++out.instructions;
        for (const char* sample : {"OpImageSample", "OpImageGather", "@dx.op.sample", "@dx.op.textureGather"})
            if (line.find(sample) != std::string::npos) ++out.samples;
    }
    return out;
}

namespace {
bool emitShader(const Flat& flat, const std::string& name, std::string& out, std::string& error, const PreviewTexture* preview,
                std::vector<PreviewSlot>* slots, int costNode);
} // namespace

std::string generatedMarker(const std::string& name) { return "// Generated by MkRender from " + name + ".matgraph: edit the graph, not this file"; }

bool generate(const Graph& source, const std::string& name, std::string& out, std::string& error, const PreviewTexture* preview,
              std::vector<PreviewSlot>* slots, int costNode, const SubgraphSource& subgraphs) {
    // Subgraphs: their nodes in place of the nodes that stand for them
    if (std::any_of(source.nodes.begin(), source.nodes.end(), [](const auto& n) { return n.second.kind == "subgraph" || isPort(n.second.kind); })) {
        Flat flat;
        if (!flatten(source, subgraphs, flat, error)) return false;
        return emitShader(flat, name, out, error, preview, slots, costNode);
    }
    Flat same;
    same.graph = source;
    same.firstInner = source.nextId();
    return emitShader(same, name, out, error, preview, slots, costNode);
}

namespace {

bool emitShader(const Flat& flat, const std::string& name, std::string& out, std::string& error, const PreviewTexture* preview,
                std::vector<PreviewSlot>* slots, int costNode) {
    const Graph& graph = flat.graph;
    struct Value {
        std::string expr;
        int width = 1;
    };
    std::map<std::pair<int, int>, Value> values; // (node, output pin)
    std::map<std::string, std::string> params;   // name → its //@param line
    std::string body, functions; // functions: the custom nodes', before surf()
    std::set<int> done;
    bool vertex = false; // building surfOffset: the same nodes, as far as a vertex can compute them

    const auto convert = [&error](const Value& v, int width, std::string& result) {
        static const char* const kParts[] = {"", ".x", ".xy", ".xyz"};
        if (v.width == width) result = v.expr;
        else if (v.width == 1) result = "(" + v.expr + ")." + std::string(static_cast<size_t>(width), 'x');
        else if (v.width > width) result = "(" + v.expr + ")" + kParts[width];
        else {
            error = "cannot use " + type(v.width) + " where " + type(width) + " is needed";
            return false;
        }
        return true;
    };

    std::function<bool(int)> visit = [&](int id) {
        if (done.count(id)) return true;
        const Node& n = graph.nodes.at(id);
        const Kind& k = *findKind(n.kind);
        const auto inside = flat.origin.find(id);
        const std::string label = inside == flat.origin.end()
                                      ? std::string(k.label) + " (node " + std::to_string(id) + "): "
                                      : "subgraph " + inside->second.subgraph + ", node " + std::to_string(inside->second.id) + ": ";

        // What feeds each input, converted to the node's width
        std::vector<const Value*> fed(k.in.size(), nullptr);
        for (const Link& l : graph.links) {
            if (l.to != id || (n.kind == "output" && l.in == kOffsetPin)) continue; // the offset is built on its own
            if (!visit(l.from)) return false;
            fed[static_cast<size_t>(l.in)] = &values.at({l.from, l.out});
        }
        int wide = 1;
        for (size_t i = 0; i < k.in.size(); ++i)
            if (k.in[i].width == 0 && fed[i] && fed[i]->width != 1) {
                if (wide != 1 && wide != fed[i]->width) {
                    error = label + "cannot combine " + type(wide) + " and " + type(fed[i]->width);
                    return false;
                }
                wide = fed[i]->width;
            }
        std::vector<std::string> a(k.in.size());
        for (size_t i = 0; i < k.in.size(); ++i) {
            const Pin& p = k.in[i];
            // A custom node's inputs each keep what is fed to them
            const int width = p.width ? p.width
                              : n.kind == "cast" ? portType(n.value[0], 3)
                              : n.kind == "custom" ? (fed[i] ? fed[i]->width : 1)
                                                   : wide;
            if (fed[i]) {
                if (!convert(*fed[i], width, a[i])) {
                    error = label + error;
                    return false;
                }
            } else if (p.unset[0]) a[i] = p.unset;
            else {
                const std::string v = literal(i < n.in.size() ? n.in[i] : p.number);
                a[i] = width == 1 ? v : "(" + v + ")." + std::string(static_cast<size_t>(width), 'x');
            }
        }

        if (n.kind == "custom") wide = 1;

        if (n.kind == "output") {
            static const char* const kFields[] = {"albedo", "roughness", "metallic", "emissive", "normal"};
            for (size_t i = 0; i < k.in.size(); ++i) {
                if (!fed[i]) continue; // not connected: what the material gives
                body += std::string("    s.") + kFields[i] + " = " + (i == 4 ? "normalize(" + a[i] + ")" : a[i]) + ";\n";
            }
            done.insert(id);
            return true;
        }

        if (k.named) {
            if (!identifier(n.name)) {
                error = label + "a parameter's name is letters, digits and _";
                return false;
            }
            std::string declared;
            if (k.texture) {
                if (n.path.find_first_of(" \t") != std::string::npos || n.path.find("..") != std::string::npos ||
                    (!n.path.empty() && (n.path[0] == '/' || n.path.find(':') != std::string::npos))) {
                    error = label + "the texture is a path under assets, without spaces";
                    return false;
                }
                declared = "//@param " + (n.kind == "normal_map" ? std::string("normal") : n.kind) + " " + n.name + (n.path.empty() ? "" : " " + n.path);
            } else if (n.kind == "param_color")
                declared = "//@param color " + n.name + " " + number(n.value[0]) + " " + number(n.value[1]) + " " + number(n.value[2]);
            else
                declared = "//@param float " + n.name + " " + number(n.value[0]);
            const auto [it, added] = params.emplace(n.name, declared);
            if (!added && it->second != declared) {
                error = label + "'" + n.name + "' is declared differently by another node";
                return false;
            }
        }

        if (vertex && (n.kind == "view" || n.kind == "base" || n.kind == "fresnel" || k.texture)) {
            error = label + "cannot feed the offset (it is only known per pixel)";
            return false;
        }

        const std::string v = "n" + std::to_string(id);
        const auto emit = [&](int pin, int width, const std::string& expr) {
            const std::string var = pin ? v + "_" + std::to_string(pin) : v;
            body += "    " + type(width) + " " + var + " = " + expr + ";\n";
            values[{id, pin}] = {var, width};
        };
        const auto same = [&](const std::string& expr) { emit(0, wide, expr); };
        const std::string& key = n.kind;
        if (key == "uv") emit(0, 2, "input.uv");
        else if (key == "ground") emit(0, 2, "input.worldPos.xz");
        else if (key == "position") emit(0, 3, "input.worldPos");
        else if (key == "time") emit(0, 1, "input.time");
        else if (key == "normal") emit(0, 3, vertex ? "input.normal" : "input.base.normal");
        else if (key == "view") emit(0, 3, "input.viewDir");
        else if (key == "base") {
            emit(0, 3, "input.base.albedo");
            emit(1, 1, "input.base.roughness");
            emit(2, 1, "input.base.metallic");
            emit(3, 3, "input.base.emissive");
            emit(4, 3, "input.base.normal");
        } else if (key == "cast") emit(0, portType(n.value[0], 3), a[0]);
        else if (key == "float") emit(0, 1, literal(n.value[0]));
        else if (key == "color" || (key == "param_color" && preview))
            emit(0, 3, "float3(" + literal(n.value[0]) + ", " + literal(n.value[1]) + ", " + literal(n.value[2]) + ")");
        else if (key == "param_float") emit(0, 1, preview ? literal(n.value[0]) : "input.params." + n.name);
        else if (key == "param_color") emit(0, 3, "input.params." + n.name);
        else if (key == "normal_map") {
            std::string source = "input.params." + n.name;
            if (preview) {
                const unsigned index = n.path.empty() ? ~0u : (*preview)(n.path, "normal");
                source = "mkSurfaceTexture(" + literal(index == ~0u ? 0.0f : static_cast<float>(index + 1)) + ", float4(0.5, 0.5, 1.0, 1.0))";
            }
            // In the generated file, not SurfaceLib: the math of Forward.hlsl perturbNormal, which a surface file cannot call
            if (functions.find("float3 mkGraphNormal(") == std::string::npos)
                functions += "// A tangent-space normal in world space, on top of n (no vertex tangents: from screen derivatives)\n"
                             "float3 mkGraphNormal(float3 mapNormal, float strength, float2 uv, float3 worldPos, float3 n)\n{\n"
                             "    float3 dp1 = ddx(worldPos), dp2 = ddy(worldPos);\n"
                             "    float2 duv1 = ddx(uv), duv2 = ddy(uv);\n"
                             "    float3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);\n"
                             "    float3 t = dp2perp * duv1.x + dp1perp * duv2.x;\n"
                             "    float3 b = dp2perp * duv1.y + dp1perp * duv2.y;\n"
                             "    float invmax = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-20));\n"
                             "    mapNormal.xy *= strength;\n"
                             "    return normalize(mapNormal.x * t * invmax - mapNormal.y * b * invmax + mapNormal.z * n);\n}\n\n";
            emit(0, 3, "mkGraphNormal(sampleNormal(" + source + ", " + a[0] + "), " + a[1] + ", " + a[0] + ", input.worldPos, input.base.normal)");
        } else if (k.texture) {
            std::string source = "input.params." + n.name;
            if (preview) {
                const unsigned index = n.path.empty() ? ~0u : (*preview)(n.path, n.kind);
                // The engine passes the index + 1 in a float, 0 = none
                source = "mkSurfaceTexture(" + literal(index == ~0u ? 0.0f : static_cast<float>(index + 1)) + ", float4(1.0, 1.0, 1.0, 1.0))";
            }
            emit(0, 3, "sampleParam(" + source + ", " + a[0] + ").rgb");
            emit(1, 1, v + ".r");
        } else if (key == "add") same(a[0] + " + " + a[1]);
        else if (key == "subtract") same(a[0] + " - " + a[1]);
        else if (key == "multiply") same(a[0] + " * " + a[1]);
        else if (key == "divide") same(a[0] + " / " + a[1]);
        else if (key == "lerp") same("lerp(" + a[0] + ", " + a[1] + ", " + a[2] + ")");
        else if (key == "min") same("min(" + a[0] + ", " + a[1] + ")");
        else if (key == "max") same("max(" + a[0] + ", " + a[1] + ")");
        else if (key == "power") same("pow(max(" + a[0] + ", 0.0), " + a[1] + ")");
        else if (key == "saturate") same("saturate(" + a[0] + ")");
        else if (key == "oneminus") same("1.0 - " + a[0]);
        else if (key == "sine") same("sin(" + a[0] + ")");
        else if (key == "fraction") same("frac(" + a[0] + ")");
        else if (key == "smoothstep") emit(0, 1, "smoothstep(" + a[0] + ", " + a[1] + ", " + a[2] + ")");
        else if (key == "split") {
            emit(0, 1, "(" + a[0] + ").x");
            emit(1, 1, "(" + a[0] + ").y");
            emit(2, 1, "(" + a[0] + ").z");
        } else if (key == "combine") {
            emit(0, 3, "float3(" + a[0] + ", " + a[1] + ", " + a[2] + ")");
            emit(1, 2, v + ".xy");
        } else if (key == "noise") emit(0, 1, "mkNoise(" + a[0] + " * " + a[1] + ")");
        else if (key == "fbm") emit(0, 1, "mkFbm(" + a[0] + " * " + a[1] + ", 4)");
        else if (key == "voronoi") {
            emit(0, 2, "mkVoronoi(" + a[0] + " * " + a[1] + ")");
            values[{id, 0}] = {v + ".x", 1};
            values[{id, 1}] = {v + ".y", 1};
        } else if (key == "pan") emit(0, 2, "mkPanUv(" + a[0] + ", float2(" + a[1] + ", " + a[2] + "), input.time)");
        else if (key == "rotate") emit(0, 2, "mkRotateUv(" + a[0] + ", " + a[1] + ", float2(0.5, 0.5))");
        else if (key == "fresnel") emit(0, 1, "mkFresnel(input.base.normal, input.viewDir, " + a[0] + ")");
        else if (key == "custom") {
            const int width = std::clamp(static_cast<int>(n.value[0]), 1, 3);
            if (n.code.find_first_not_of(" \t\r\n") == std::string::npos) {
                error = label + "there is no code";
                return false;
            }
            std::string declared, passed;
            for (size_t i = 0; i < k.in.size(); ++i) {
                declared += type(fed[i] ? fed[i]->width : 1) + " " + k.in[i].name + ", ";
                passed += a[i] + ", ";
            }
            const std::string body_ = n.code.find("return") == std::string::npos ? "return " + n.code + ";" : n.code;
            const std::string function = "mkCustom" + std::to_string(id) + (vertex ? "Vertex" : "");
            functions += type(width) + " " + function + "(" + declared + (vertex ? "VertexInput" : "SurfaceInput") + " input)\n{\n    { // its own scope: the code may name a variable like an input\n" + body_ + "\n    }\n}\n\n";
            emit(0, width, function + "(" + passed + "input)");
        }
        done.insert(id);
        return true;
    };

    int output = 0;
    for (const auto& [id, n] : graph.nodes)
        if (n.kind == "output") output = id;
    if (!output) {
        error = "there is no output node";
        return false;
    }
    const auto color = [](const Value& v) { return v.width == 1 ? "(" + v.expr + ").xxx" : v.width == 2 ? "float3(" + v.expr + ", 0.0)" : "(" + v.expr + ").xyz"; };
    if (costNode) {
        if (!graph.nodes.count(costNode) || !visit(costNode)) return false;
        // Used, so the compiler keeps it; added, not assigned, so the material's own work isn't dropped and subtracted
        body += "    s.emissive += " + color(values.at({costNode, 0})) + ";\n";
    } else if (!visit(output))
        return false;

    // Previews: every node, also those not connected to the output. One that cannot be typed has no preview
    std::string head, shows;
    if (preview && slots) {
        slots->clear();
        for (const auto& [id, n] : graph.nodes) {
            if (n.kind == "output" || n.kind == "float" || n.kind == "color" || n.kind == "param_float" || n.kind == "param_color") continue;
            if (id >= flat.firstInner) break; // inside a subgraph: no node on screen to show it on
            if (static_cast<int>(slots->size()) == kPreviewSlots) break;
            std::string ignored = error;
            const bool made = visit(id);
            error = ignored;
            if (!made) continue;
            const Value& v = values.at({id, 0});
            const std::string shown = color(v);
            // Upstream of this node: a view or fresnel node makes it a sphere
            bool sphere = false;
            std::vector<int> open{id};
            std::set<int> seen;
            while (!open.empty()) {
                const int at = open.back();
                open.pop_back();
                if (!seen.insert(at).second) continue;
                const std::string& kind = graph.nodes.at(at).kind;
                sphere = sphere || kind == "view" || kind == "fresnel" || graph.nodes.at(at).code.find("viewDir") != std::string::npos;
                for (const Link& l : graph.links)
                    if (l.to == at) open.push_back(l.from);
            }
            slots->push_back({id, sphere});
            shows += "    if (pick == " + std::to_string(slots->size()) + ") { s.albedo = " + shown + "; s.emissive = float3(0.0, 0.0, 0.0); }\n";
        }
        head = "    int pick = int(input.params.pick + 0.5);\n"
               "    if (pick > 0) {\n"
               "        input.worldPos.x -= (float((pick - 1) % " + std::to_string(kPreviewColumns) + ") - 3.5) * 2.0;\n"
               "        input.worldPos.z -= (float((pick - 1) / " + std::to_string(kPreviewColumns) + ") - 3.5) * 2.0;\n"
               "    }\n";
    }

    // surfOffset: the nodes feeding "offset", emitted again for the vertex shader (not in a node's cost)
    std::string moved;
    const Node& surface = graph.nodes.at(output);
    for (const Link& l : graph.links) {
        if (costNode || l.to != output || l.in != kOffsetPin) continue;
        const std::string pixelBody = std::move(body);
        body.clear();
        values.clear();
        done.clear();
        vertex = true;
        if (!visit(l.from)) return false;
        std::string result;
        if (!convert(values.at({l.from, l.out}), 3, result)) {
            error = "Surface offset: " + error;
            return false;
        }
        const float most = surface.value[0] > 0.0f ? surface.value[0] : kDefaultOffset;
        std::string still; // the node previews stay where they are
        if (preview && slots) still = "    if (input.params.pick > 0.5) return float3(0.0, 0.0, 0.0);\n";
        moved = "\n//@vertex " + number(most) + "\nfloat3 surfOffset(VertexInput input)\n{\n" + still + body + "    return " + result + ";\n}\n";
        body = pixelBody;
    }

    out = generatedMarker(name) + "\n#include \"SurfaceLib.hlsli\"\n\n";
    for (const auto& [param, line] : params)
        if (!preview) out += line + "\n";
    out += "\n" + functions + "Surface surf(SurfaceInput input)\n{\n" + head + "    Surface s = input.base;\n" + body + shows + "    return s;\n}\n" + moved;
    return true;
}

} // namespace

// ---- Subgraphs

Graph newSubgraph() {
    Graph g;
    g.sub = true;
    g.add("sub_out", 600.0f, 120.0f);
    return g;
}

std::string subgraphPath(const std::string& name) { return "shaders/" + name + kSubgraphSuffix; }

std::string subgraphName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    if (name.ends_with(kSubgraphSuffix)) name.resize(name.size() - std::string(kSubgraphSuffix).size());
    return name;
}

Interface interfaceOf(const Graph& graph) {
    std::vector<const Node*> ports;
    for (const auto& [id, n] : graph.nodes)
        if (isPort(n.kind)) ports.push_back(&n);
    std::stable_sort(ports.begin(), ports.end(), [](const Node* a, const Node* b) { return a->y != b->y ? a->y < b->y : a->x < b->x; });
    Interface out;
    for (const Node* n : ports) {
        const bool in = n->kind == "sub_in";
        std::vector<Port>& side = in ? out.in : out.out;
        if (static_cast<int>(side.size()) == kPorts) continue;
        Port p;
        p.id = n->id;
        p.name = n->name;
        p.type = portType(n->value[in ? 3 : 0], in ? kPortUv : 3);
        if (in) std::copy(n->value, n->value + 3, p.value);
        side.push_back(std::move(p));
    }
    return out;
}

void SubgraphFiles::setAssets(const std::string& assets) {
    if (assets == m_assets) return;
    m_assets = assets;
    m_entries.clear();
    ++m_revision;
}

SubgraphSource SubgraphFiles::source() {
    return [this](const std::string& path, std::string& error) { return get(path, error); };
}

const Graph* SubgraphFiles::get(const std::string& path, std::string& error) {
    namespace fs = std::filesystem;
    const auto fail = [&](const std::string& what) {
        error = "subgraph " + subgraphName(path) + ": " + what;
        return nullptr;
    };
    if (path.empty() || path[0] == '/' || path.find("..") != std::string::npos || path.find(':') != std::string::npos) return fail("not a path under assets");
    const fs::path file = fs::path(std::u8string(m_assets.begin(), m_assets.end())) / std::u8string(path.begin(), path.end());
    std::error_code ec, sized;
    const auto time = fs::last_write_time(file, ec);
    const auto size = fs::file_size(file, sized);
    const long long stamp = ec ? 0 : static_cast<long long>(time.time_since_epoch().count());
    const unsigned long long bytes = sized ? 0 : static_cast<unsigned long long>(size);
    auto it = m_entries.find(path);
    if (it == m_entries.end() || it->second.time != stamp || it->second.size != bytes) {
        if (it != m_entries.end()) ++m_revision;
        Entry entry;
        entry.time = stamp;
        entry.size = bytes;
        std::ifstream in(file, std::ios::binary);
        if (!in) entry.error = "the file is missing (" + path + ")";
        else {
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            if (!load(text, entry.graph, entry.error)) {
            } else if (!entry.graph.sub)
                entry.error = "not a subgraph file";
            else
                entry.error.clear();
        }
        it = m_entries.insert_or_assign(path, std::move(entry)).first;
    }
    if (!it->second.error.empty()) return fail(it->second.error);
    return &it->second.graph;
}

namespace {

constexpr size_t kMostNodes = 2000; // subgraphs in subgraphs multiply
constexpr size_t kDeepest = 32;

// Replaces the subgraph nodes of `graph` (its own port nodes stay). open: the subgraphs being expanded, outermost first
bool expand(Graph& graph, const SubgraphSource& subgraphs, std::map<int, Flat::Origin>& origin, std::vector<std::string>& open, int& next,
            std::string& error) {
    std::vector<int> calls;
    for (const auto& [id, n] : graph.nodes)
        if (n.kind == "subgraph") calls.push_back(id);
    for (const int call : calls) {
        const Node own = graph.nodes.at(call);
        const std::string name = subgraphName(own.path);
        if (std::find(open.begin(), open.end(), own.path) != open.end()) {
            error = "a subgraph uses itself: ";
            for (const std::string& path : open) error += subgraphName(path) + " > ";
            error += name;
            return false;
        }
        if (open.size() >= kDeepest) {
            error = "subgraphs are nested too deeply";
            return false;
        }
        if (!subgraphs) {
            error = "subgraph " + name + ": cannot be read here";
            return false;
        }
        const Graph* found = subgraphs(own.path, error);
        if (!found) return false;
        Graph inner = *found;
        const Interface ports = interfaceOf(inner);
        std::map<int, Flat::Origin> deeper;
        int innerNext = inner.nextId();
        open.push_back(own.path);
        const bool ok = expand(inner, subgraphs, deeper, open, innerNext, error);
        open.pop_back();
        if (!ok) return false;
        if (graph.nodes.size() + inner.nodes.size() > kMostNodes) {
            error = "subgraph " + name + ": too many nodes";
            return false;
        }

        // The links from and to this node, by port
        std::map<int, Link> fed;
        std::vector<Link> leaving, rest;
        for (const Link& l : graph.links) {
            if (l.to == call) fed[l.in] = l;
            else if (l.from == call) leaving.push_back(l);
            else rest.push_back(l);
        }
        graph.links = std::move(rest);
        graph.nodes.erase(call);

        std::map<int, int> to; // inner id → id here
        // The node's own id goes to its first output: its preview and cost are that
        const int first = ports.out.empty() ? 0 : ports.out.front().id;
        for (const auto& [id, n] : inner.nodes) to[id] = id == first ? call : next++;
        const auto place = [&](Node node, int inside) {
            const auto deep = deeper.find(inside);
            if (node.id != call) origin[node.id] = deep != deeper.end() ? deep->second : Flat::Origin{name, inside};
            graph.nodes[node.id] = std::move(node);
        };
        for (const auto& [id, n] : inner.nodes) {
            Node node = n;
            node.id = to[id];
            if (isPort(n.kind)) {
                node.kind = "cast";
                node.in = {0.0f};
                for (float& v : node.value) v = 0.0f;
            }
            const auto port = std::find_if(ports.in.begin(), ports.in.end(), [id = id](const Port& p) { return p.id == id; });
            if (n.kind == "sub_out") node.value[0] = static_cast<float>(portType(n.value[0], 3));
            if (n.kind == "sub_in") {
                const int type = portType(n.value[3], kPortUv);
                node.value[0] = static_cast<float>(type == kPortUv ? 2 : type);
                const auto typed = own.ports.find(id);
                const float* value = typed != own.ports.end() ? typed->second.data() : n.value;
                Node constant;
                constant.id = next;
                int pin = 0;
                if (const auto from = fed.find(id); from != fed.end() && port != ports.in.end()) graph.links.push_back({from->second.from, from->second.out, node.id, 0});
                else if (type == 1) node.in = {value[0]};
                else {
                    if (type == kPortUv) constant.kind = "uv";
                    else if (type == 2) constant.kind = "combine", constant.in = {value[0], value[1], 0.0f}, pin = 1;
                    else constant.kind = "color", std::copy(value, value + 3, constant.value);
                    ++next;
                    graph.links.push_back({constant.id, pin, node.id, 0});
                    place(std::move(constant), id);
                }
            }
            place(std::move(node), id);
        }
        for (const Link& l : inner.links) graph.links.push_back({to[l.from], l.out, to[l.to], l.in});
        // A link of a port that is gone is no link
        for (Link l : leaving) {
            if (std::none_of(ports.out.begin(), ports.out.end(), [&l](const Port& p) { return p.id == l.out; })) continue;
            l.from = to[l.out];
            l.out = 0;
            graph.links.push_back(l);
        }
    }
    return true;
}

} // namespace

bool flatten(const Graph& graph, const SubgraphSource& subgraphs, Flat& out, std::string& error) {
    out = Flat();
    out.graph = graph;
    out.firstInner = graph.nextId();
    int next = out.firstInner;
    std::vector<std::string> open;
    if (!expand(out.graph, subgraphs, out.origin, open, next, error)) return false;
    // A subgraph's own ports, when it is previewed: its inputs at their defaults
    for (auto& [id, n] : out.graph.nodes) {
        if (!isPort(n.kind)) continue;
        const bool in = n.kind == "sub_in";
        const int type = portType(n.value[in ? 3 : 0], in ? kPortUv : 3);
        const float value[3] = {n.value[0], n.value[1], n.value[2]};
        n.kind = "cast";
        n.in = {in && type == 1 ? value[0] : 0.0f};
        for (float& v : n.value) v = 0.0f;
        n.value[0] = static_cast<float>(type == kPortUv ? 2 : type);
        if (!in || type == 1) continue;
        Node constant;
        constant.id = next++;
        int pin = 0;
        if (type == kPortUv) constant.kind = "uv";
        else if (type == 2) constant.kind = "combine", constant.in = {value[0], value[1], 0.0f}, pin = 1;
        else constant.kind = "color", std::copy(value, value + 3, constant.value);
        out.graph.links.push_back({constant.id, pin, id, 0});
        out.graph.nodes[constant.id] = constant; // after every id there is: the loop gets to it and passes it by
    }
    return true;
}

bool usesSubgraph(const Graph& graph, const std::string& path, const SubgraphSource& subgraphs) {
    std::set<std::string> seen;
    std::function<bool(const Graph&)> has = [&](const Graph& g) {
        std::vector<std::string> inner; // taken first: reading one may move the graph being looked at
        for (const auto& [id, n] : g.nodes)
            if (n.kind == "subgraph") inner.push_back(n.path);
        for (const std::string& p : inner) {
            if (p == path) return true;
            if (!seen.insert(p).second || !subgraphs) continue;
            std::string ignored;
            if (const Graph* next = subgraphs(p, ignored); next && has(*next)) return true;
        }
        return false;
    };
    return has(graph);
}

Graph previewOf(const Graph& subgraph) {
    Graph g = subgraph;
    const Interface ports = interfaceOf(subgraph);
    const int output = g.add("output", 0.0f, 0.0f);
    // A float2 has no color of its own: its node preview shows it
    if (!ports.out.empty() && ports.out.front().type != 2) g.links.push_back({ports.out.front().id, 0, output, 0});
    return g;
}

int pinWidth(const Graph& graph, int node, int pin, const SubgraphSource& subgraphs) {
    std::map<int, int> known; // of the nodes whose outputs take the widest input
    std::function<int(int, int)> width = [&](int id, int out) {
        const auto it = graph.nodes.find(id);
        if (it == graph.nodes.end()) return 1;
        const Node& n = it->second;
        if (n.kind == "custom") return std::clamp(static_cast<int>(n.value[0]), 1, 3);
        if (n.kind == "sub_in") return portType(n.value[3], kPortUv) == kPortUv ? 2 : portType(n.value[3], kPortUv);
        if (n.kind == "subgraph") {
            std::string ignored;
            const Graph* found = subgraphs ? subgraphs(n.path, ignored) : nullptr;
            if (found)
                for (const Port& p : interfaceOf(*found).out)
                    if (p.id == out) return p.width();
            return 1;
        }
        const Kind* k = findKind(n.kind);
        if (!k || out < 0 || out >= static_cast<int>(k->out.size())) return 1;
        if (k->out[static_cast<size_t>(out)].width) return k->out[static_cast<size_t>(out)].width;
        if (const auto found = known.find(id); found != known.end()) return found->second;
        int wide = 1;
        for (const Link& l : graph.links)
            if (l.to == id && l.in < static_cast<int>(k->in.size()) && k->in[static_cast<size_t>(l.in)].width == 0) wide = std::max(wide, width(l.from, l.out));
        return known[id] = wide;
    };
    return width(node, pin);
}

bool extract(Graph& graph, const std::vector<int>& ids, const std::string& path, const SubgraphSource& subgraphs, Graph& made, std::string& error) {
    std::set<int> chosen, notes;
    for (const int id : ids) {
        if (const auto n = graph.nodes.find(id); n != graph.nodes.end() && n->second.kind != "output" && !isPort(n->second.kind)) chosen.insert(id);
        if (graph.comments.count(id)) notes.insert(id);
    }
    if (chosen.empty()) {
        error = "no nodes to move";
        return false;
    }
    // One node in their place can't both feed and be fed by a node outside
    std::vector<int> walk;
    std::set<int> after;
    for (const Link& l : graph.links)
        if (chosen.count(l.from) && !chosen.count(l.to)) walk.push_back(l.to);
    while (!walk.empty()) {
        const int at = walk.back();
        walk.pop_back();
        if (!after.insert(at).second) continue;
        for (const Link& l : graph.links) {
            if (l.from != at) continue;
            if (chosen.count(l.to)) {
                error = "a connection leaves the selection and comes back: select the nodes between too";
                return false;
            }
            walk.push_back(l.to);
        }
    }

    Graph inner;
    inner.sub = true;
    float left = 0.0f, right = 0.0f, top = 0.0f, middle = 0.0f;
    bool any = false;
    for (const int id : chosen) {
        const Node& n = graph.nodes.at(id);
        inner.nodes[id] = n;
        left = any ? std::min(left, n.x) : n.x;
        right = any ? std::max(right, n.x) : n.x;
        top = any ? std::min(top, n.y) : n.y;
        middle += n.x / static_cast<float>(chosen.size());
        any = true;
    }
    for (const int id : notes) inner.comments[id] = graph.comments.at(id);
    for (const Group& g : graph.groups)
        if (std::all_of(g.members.begin(), g.members.end(), [&](int id) { return chosen.count(id) || notes.count(id); })) inner.groups.push_back(g);

    // Ports get ids above everything in the graph, so none is taken twice
    int next = graph.nextId();
    std::set<std::string> names;
    const auto unique = [&names](const std::string& wanted, bool in) {
        std::string base;
        for (const char c : wanted)
            base += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
        std::string name = base;
        for (int i = 2; !names.insert((in ? "<" : ">") + name).second; ++i) name = base + std::to_string(i);
        return name;
    };
    std::map<std::pair<int, int>, int> ins, outs; // the source pin → its port
    std::vector<Link> kept, entering, leaving;
    const int call = next++;
    for (const Link& l : graph.links) {
        const bool from = chosen.count(l.from) > 0, to = chosen.count(l.to) > 0;
        if (from && to) inner.links.push_back(l);
        else if (to) entering.push_back(l);
        else if (from) leaving.push_back(l);
        else kept.push_back(l);
    }
    const auto port = [&](const char* kind, const std::string& name, int width, float x, size_t row) {
        Node n;
        n.id = next++;
        n.kind = kind;
        n.name = name;
        n.x = x;
        n.y = top + static_cast<float>(row) * 170.0f;
        n.in = n.kind == "sub_out" ? std::vector<float>{0.0f} : std::vector<float>{};
        n.value[n.kind == "sub_in" ? 3 : 0] = static_cast<float>(width);
        inner.nodes[n.id] = n;
        return n.id;
    };
    for (const Link& l : entering) {
        auto it = ins.find({l.from, l.out});
        if (it == ins.end()) {
            const Node& target = graph.nodes.at(l.to);
            const Kind* k = findKind(target.kind);
            std::string pin = k && l.in < static_cast<int>(k->in.size()) ? k->in[static_cast<size_t>(l.in)].name : "in";
            if (target.kind == "subgraph" && subgraphs) {
                std::string ignored;
                if (const Graph* found = subgraphs(target.path, ignored))
                    for (const Port& p : interfaceOf(*found).in)
                        if (p.id == l.in) pin = p.name;
            }
            const int id = port("sub_in", unique(pin, true), pinWidth(graph, l.from, l.out, subgraphs), left - 240.0f, ins.size());
            it = ins.emplace(std::make_pair(l.from, l.out), id).first;
            kept.push_back({l.from, l.out, call, id});
        }
        inner.links.push_back({it->second, 0, l.to, l.in});
    }
    for (const Link& l : leaving) {
        auto it = outs.find({l.from, l.out});
        if (it == outs.end()) {
            const Node& source = graph.nodes.at(l.from);
            const Kind* k = findKind(source.kind);
            std::string pin = k && l.out < static_cast<int>(k->out.size()) ? k->out[static_cast<size_t>(l.out)].name : "out";
            if (source.kind == "subgraph" && subgraphs) {
                std::string ignored;
                if (const Graph* found = subgraphs(source.path, ignored))
                    for (const Port& p : interfaceOf(*found).out)
                        if (p.id == l.out) pin = p.name;
            }
            const int id = port("sub_out", unique(pin, false), pinWidth(graph, l.from, l.out, subgraphs), right + 240.0f, outs.size());
            it = outs.emplace(std::make_pair(l.from, l.out), id).first;
            inner.links.push_back({l.from, l.out, id, 0});
        }
        kept.push_back({call, it->second, l.to, l.in});
    }
    if (ins.size() > static_cast<size_t>(kPorts) || outs.size() > static_cast<size_t>(kPorts)) {
        error = "too many connections for one node";
        return false;
    }

    graph.links = std::move(kept);
    for (const int id : chosen) graph.nodes.erase(id);
    for (const int id : notes) graph.comments.erase(id);
    Node node;
    node.id = call;
    node.kind = "subgraph";
    node.path = path;
    node.x = middle;
    node.y = top;
    graph.nodes[call] = node;
    for (Group& g : graph.groups) std::erase_if(g.members, [&](int id) { return !graph.has(id); });
    std::erase_if(graph.groups, [](const Group& g) { return g.members.empty(); });
    made = std::move(inner);
    return true;
}

Write writeShader(const std::string& folder, const std::string& name, const std::string& code) {
    namespace fs = std::filesystem;
    const fs::path shader = fs::path(std::u8string(folder.begin(), folder.end())) / std::u8string(name.begin(), name.end()) += ".surface.hlsl";
    std::error_code ec;
    std::string old;
    if (fs::exists(shader, ec)) {
        std::ifstream in(shader, std::ios::binary);
        if (!in) return Write::HandWritten;
        old.assign(std::istreambuf_iterator<char>(in), {});
        if (old.rfind(generatedMarker(name), 0) != 0) return Write::HandWritten;
        if (old == code) return Write::Same;
    }
    std::ofstream out(shader, std::ios::binary | std::ios::trunc);
    out << code;
    return out.flush() ? Write::Done : Write::Failed;
}

Updated updateUsers(const std::string& assets, const std::string& path) {
    namespace fs = std::filesystem;
    const fs::path folder = fs::path(std::u8string(assets.begin(), assets.end())) / "shaders";
    SubgraphFiles files;
    files.setAssets(assets);
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::u8string file = it->path().filename().u8string();
        const std::string own(file.begin(), file.end());
        if (own.ends_with(".matgraph") && !own.ends_with(kSubgraphSuffix)) names.push_back(own.substr(0, own.size() - 9));
    }
    std::sort(names.begin(), names.end());
    Updated done;
    const std::u8string at = folder.u8string();
    for (const std::string& name : names) {
        std::ifstream in(folder / (std::u8string(name.begin(), name.end()) += u8".matgraph"), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        Graph graph;
        std::string error, code;
        if (!load(text, graph, error) || !usesSubgraph(graph, path, files.source())) continue;
        if (!generate(graph, name, code, error, nullptr, nullptr, 0, files.source())) {
            done.failed.push_back(name + ": " + error);
            continue;
        }
        const Write result = writeShader(std::string(at.begin(), at.end()), name, code);
        if (result == Write::Done) done.written.push_back(name);
        else if (result == Write::HandWritten) done.failed.push_back(name + ": its shader was written by hand");
        else if (result == Write::Failed) done.failed.push_back(name + ": cannot write the file");
    }
    return done;
}

} // namespace mkrender::tool::matgraph
