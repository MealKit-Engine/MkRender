// Subgraphs of the material graph (tool/MatGraph.h): the file, flattening into a graph's shader, and the materials a saved one
// updates. Writes a small project into "subgraph_test" in the working folder. Writes one shader to argv[1] when given, so it can
// be compiled with DXC
#include "MatGraph.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace mkrender::tool::matgraph;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(x) \
    if (!(x)) std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x), ++failures

static bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

static void put(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

static std::string get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// A graph whose surface takes output `out` of one subgraph node
static Graph user(const std::string& name, int out, int pin = 0) {
    Graph g = newGraph();
    const int node = g.add("subgraph", 0, 0);
    g.nodes[node].path = subgraphPath(name);
    g.connect({node, out, 1, pin});
    return g;
}

int main(int argc, char** argv) {
    const fs::path assets = fs::current_path() / "subgraph_test" / "assets";
    std::error_code ec;
    fs::remove_all(assets.parent_path(), ec);
    fs::create_directories(assets / "shaders");
    const std::u8string at8 = assets.u8string();
    const std::string at(at8.begin(), at8.end());
    SubgraphFiles files;
    files.setAssets(at);
    const auto file = [&](const std::string& name) { return assets / "shaders" / (name + kSubgraphSuffix); };
    std::string error, code;

    // ---- The file
    Graph tint = newSubgraph();
    const int result = tint.nodes.begin()->first;
    const int color = tint.add("sub_in", 0, 0), amount = tint.add("sub_in", 0, 100), times = tint.add("multiply", 200, 0);
    tint.nodes[color].name = "tint";
    tint.nodes[color].value[0] = 1.0f, tint.nodes[color].value[1] = 0.5f, tint.nodes[color].value[2] = 0.25f, tint.nodes[color].value[3] = 3.0f;
    tint.nodes[amount].name = "amount";
    tint.nodes[amount].value[0] = 2.0f;
    CHECK(tint.connect({color, 0, times, 0}) && tint.connect({amount, 0, times, 1}) && tint.connect({times, 0, result, 0}));
    Graph back;
    CHECK(load(save(tint), back, error) && back.sub && save(back) == save(tint));
    CHECK(save(tint).rfind("@format matsubgraph 1\n", 0) == 0);
    const Interface ports = interfaceOf(back);
    CHECK(ports.in.size() == 2 && ports.out.size() == 1 && ports.in[0].name == "tint" && ports.in[0].type == 3 && ports.in[1].type == 1 && ports.out[0].id == result);
    // What may be where
    CHECK(!load("@format matgraph 1\nnode 1 output 0 0\nnode 2 sub_in 0 0\n", back, error));
    CHECK(!load("@format matsubgraph 1\nnode 1 output 0 0\n", back, error));
    CHECK(!load("@format matgraph 1\nnode 1 output 0 0\nnode 2 cast 0 0\n", back, error));
    // A graph without subgraphs is written as it always was
    const std::string old = "@format matgraph 1\nnode 1 output 600 120\nvalue 1 0.5\nnode 2 color 0 0\nvalue 2 1 0 0\nlink 2 0 1 0\n";
    CHECK(load(old, back, error) && save(back) == old);
    // A deleted port's number is not used again
    Graph numbered = newSubgraph();
    const int gone = numbered.add("sub_in", 0, 0);
    numbered.remove(gone);
    CHECK(load(save(numbered), back, error) && back.add("sub_in", 0, 0) > gone);

    // ---- Flattening
    put(file("tint"), save(tint));
    Graph material = user("tint", result);
    const int node = material.nodes.rbegin()->first;
    CHECK(load(save(material), back, error) && save(back) == save(material)); // links by port number
    CHECK(generate(material, "m", code, error, nullptr, nullptr, 0, files.source()));
    CHECK(has(code, "float3(1.0, 0.5, 0.25)") && has(code, "2.0") && has(code, "s.albedo = n" + std::to_string(node) + ";"));
    CHECK(!generate(material, "m", code, error) && has(error, "tint")); // no way to read files

    // A number typed on the node, and a link into a port
    material.nodes[node].ports[amount] = {7.0f, 0.0f, 0.0f};
    const int red = material.add("color", 0, 0);
    material.nodes[red].value[0] = 0.125f;
    CHECK(material.connect({red, 0, node, color}));
    CHECK(load(save(material), back, error) && back.nodes[node].ports[amount][0] == 7.0f && save(back) == save(material));
    CHECK(generate(material, "m", code, error, nullptr, nullptr, 0, files.source()));
    CHECK(has(code, "7.0") && has(code, "float3(0.125, 1.0, 1.0)") && !has(code, "float3(1.0, 0.5, 0.25)"));

    // Renaming and moving ports keeps the links; a removed port's link counts as none
    tint.nodes[color].name = "base";
    tint.nodes[color].y = 500.0f;
    put(file("tint"), save(tint));
    CHECK(generate(material, "m", code, error, nullptr, nullptr, 0, files.source()) && has(code, "float3(0.125, 1.0, 1.0)"));
    Graph fewer = tint;
    fewer.remove(color);
    put(file("tint"), save(fewer));
    CHECK(generate(material, "m", code, error, nullptr, nullptr, 0, files.source()) && has(code, "s.albedo"));
    fewer.remove(result);
    put(file("tint"), save(fewer));
    CHECK(generate(material, "m", code, error, nullptr, nullptr, 0, files.source()) && !has(code, "s.albedo"));
    put(file("tint"), save(tint));

    // Every input type at its default: Number, Vector 2, Color, UV
    Graph types = newSubgraph();
    const int whole = types.nodes.begin()->first;
    const int two = types.add("sub_in", 0, 0), uv = types.add("sub_in", 0, 100), add = types.add("add", 100, 0), sum = types.add("combine", 200, 0);
    types.nodes[two].value[0] = 3.0f, types.nodes[two].value[1] = 4.0f, types.nodes[two].value[3] = 2.0f;
    types.nodes[uv].value[3] = static_cast<float>(kPortUv);
    CHECK(types.connect({two, 0, add, 0}) && types.connect({uv, 0, add, 1}) && types.connect({whole, 0, whole, 0}) == false);
    const int split = types.add("split", 150, 0);
    CHECK(types.connect({sum, 0, whole, 0}));
    types.remove(split);
    const int xy = types.add("noise", 150, 0);
    CHECK(types.connect({add, 0, xy, 0}) && types.connect({xy, 0, sum, 0}));
    put(file("types"), save(types));
    CHECK(generate(user("types", whole), "m", code, error, nullptr, nullptr, 0, files.source()));
    CHECK(has(code, "float3(3.0, 4.0, 0.0)") && has(code, "input.uv"));
    // A wider value into a narrower port is cut, a narrower one into a wider port is an error that names the subgraph
    Graph narrow = user("types", whole);
    const int where = narrow.add("position", 0, 0);
    CHECK(narrow.connect({where, 0, narrow.nodes.rbegin()->first - 1, two}));
    CHECK(generate(narrow, "m", code, error, nullptr, nullptr, 0, files.source()) && has(code, ".xy"));
    Graph wider = user("tint", result);
    const int coords = wider.add("uv", 0, 0);
    CHECK(wider.connect({coords, 0, coords - 1, color}));
    CHECK(!generate(wider, "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "subgraph tint"));

    // Nested, twice: each use has its own nodes, and a custom node's function its own name
    Graph glow = newSubgraph();
    const int glowOut = glow.nodes.begin()->first;
    const int in = glow.add("sub_in", 0, 0), own = glow.add("custom", 100, 0);
    glow.nodes[own].code = "a * 3";
    glow.nodes[in].value[0] = 0.5f;
    CHECK(glow.connect({in, 0, own, 0}) && glow.connect({own, 0, glowOut, 0}));
    put(file("glow"), save(glow));
    Graph outer = newSubgraph();
    const int outerOut = outer.nodes.begin()->first;
    const int first = outer.add("subgraph", 0, 0), second = outer.add("subgraph", 100, 0);
    outer.nodes[first].path = outer.nodes[second].path = subgraphPath("glow");
    CHECK(outer.connect({first, glowOut, second, in}) && outer.connect({second, glowOut, outerOut, 0}));
    put(file("outer"), save(outer));
    const Graph twice = user("outer", outerOut, 3);
    Flat flat;
    CHECK(flatten(twice, files.source(), flat, error));
    CHECK(std::count_if(flat.graph.nodes.begin(), flat.graph.nodes.end(), [](const auto& n) { return n.second.kind == "custom"; }) == 2);
    CHECK(std::none_of(flat.graph.nodes.begin(), flat.graph.nodes.end(), [](const auto& n) { return n.second.kind == "subgraph" || n.second.kind.rfind("sub_", 0) == 0; }));
    CHECK(generate(twice, "m", code, error, nullptr, nullptr, 0, files.source()));
    const size_t function = code.find("float3 mkCustom");
    CHECK(function != std::string::npos && code.find("float3 mkCustom", function + 1) != std::string::npos && has(code, "s.emissive = "));
    CHECK(usesSubgraph(twice, subgraphPath("glow"), files.source()) && !usesSubgraph(twice, subgraphPath("tint"), files.source()));
    const std::string compile = code;
    // Its node has a preview and a cost like any other; the nodes inside have none
    const PreviewTexture none = [](const std::string&, const std::string&) { return ~0u; };
    std::vector<PreviewSlot> slots;
    CHECK(generate(twice, "m", code, error, &none, &slots, 0, files.source()));
    CHECK(slots.size() == 1 && slots[0].node == twice.nodes.rbegin()->first);
    CHECK(generate(twice, "m", code, error, nullptr, nullptr, twice.nodes.rbegin()->first, files.source()) && has(code, "s.emissive += "));
    // A subgraph on its own previews its first output, inputs at their defaults
    CHECK(generate(previewOf(tint), "m", code, error, &none, &slots, 0, files.source()) && has(code, "s.albedo = ") && has(code, "float3(1.0, 0.5, 0.25)"));
    // The same parameter in two uses is one parameter
    Graph named = newSubgraph();
    const int namedOut = named.nodes.begin()->first;
    const int shared = named.add("param_float", 0, 0);
    named.nodes[shared].name = "wet";
    CHECK(named.connect({shared, 0, namedOut, 0}));
    put(file("wet"), save(named));
    Graph both = user("wet", namedOut);
    const int other = both.add("subgraph", 0, 100);
    both.nodes[other].path = subgraphPath("wet");
    CHECK(both.connect({other, namedOut, 1, 1}));
    CHECK(generate(both, "m", code, error, nullptr, nullptr, 0, files.source()));
    CHECK(code.find("//@param float wet") != std::string::npos && code.find("//@param float wet") == code.rfind("//@param float wet"));

    // ---- Cycles, missing and damaged files
    Graph self = newSubgraph();
    const int selfOut = self.nodes.begin()->first;
    const int again = self.add("subgraph", 0, 0);
    self.nodes[again].path = subgraphPath("self");
    CHECK(self.connect({again, selfOut, selfOut, 0}));
    put(file("self"), save(self));
    CHECK(!generate(user("self", selfOut), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "uses itself: self > self"));
    Graph a = self, b = self;
    a.nodes[again].path = subgraphPath("b");
    b.nodes[again].path = subgraphPath("a");
    put(file("a"), save(a));
    put(file("b"), save(b));
    CHECK(!generate(user("a", selfOut), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "a > b > a"));
    CHECK(!generate(previewOf(a), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "uses itself"));
    CHECK(usesSubgraph(a, subgraphPath("a"), files.source()) && !usesSubgraph(a, subgraphPath("tint"), files.source())); // ends
    CHECK(!generate(user("nothing", 1), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "nothing") && has(error, "missing"));
    put(file("broken"), "@format matsubgraph 1\nnode 1 nothing 0 0\n");
    CHECK(!generate(user("broken", 1), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "broken") && has(error, "line 2"));
    put(file("broken"), "@format matgraph 1\nnode 1 output 0 0\n"); // and it is read again once it changed
    CHECK(!generate(user("broken", 1), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "not a subgraph"));
    Graph outside = user("x", 1);
    outside.nodes.rbegin()->second.path = "../elsewhere.sub.matgraph";
    CHECK(!generate(outside, "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "under assets"));
    // Uses that multiply: stopped, not built
    Graph many = newSubgraph();
    const int manyOut = many.nodes.begin()->first;
    for (int i = 0; i < 12; ++i) many.add("uv", 0, 0);
    put(file("m0"), save(many));
    for (int level = 1; level <= 4; ++level) {
        Graph next = newSubgraph();
        for (int i = 0; i < 8; ++i) next.nodes[next.add("subgraph", 0, 0)].path = subgraphPath("m" + std::to_string(level - 1));
        put(file("m" + std::to_string(level)), save(next));
    }
    CHECK(!generate(user("m4", manyOut), "m", code, error, nullptr, nullptr, 0, files.source()) && has(error, "too many nodes"));

    // ---- Saving a subgraph updates the graphs that use it, directly or not
    put(assets / "shaders" / "direct.matgraph", save(user("glow", glowOut)));
    put(assets / "shaders" / "indirect.matgraph", save(user("outer", outerOut)));
    put(assets / "shaders" / "apart.matgraph", save(user("tint", result)));
    put(assets / "shaders" / "byhand.matgraph", save(user("glow", glowOut)));
    put(assets / "shaders" / "byhand.surface.hlsl", "// mine\n");
    Updated updated = updateUsers(at, subgraphPath("glow"));
    CHECK(updated.written == std::vector<std::string>({"direct", "indirect"}));
    CHECK(updated.failed.size() == 1 && has(updated.failed[0], "byhand"));
    CHECK(get(assets / "shaders" / "byhand.surface.hlsl") == "// mine\n" && !fs::exists(assets / "shaders" / "apart.surface.hlsl"));
    const std::string before = get(assets / "shaders" / "indirect.surface.hlsl");
    CHECK(updateUsers(at, subgraphPath("glow")).written.empty()); // nothing changed
    glow.nodes[own].code = "a * 5";
    put(file("glow"), save(glow));
    CHECK(updateUsers(at, subgraphPath("glow")).written == std::vector<std::string>({"direct", "indirect"}));
    CHECK(has(before, "a * 3") && has(get(assets / "shaders" / "indirect.surface.hlsl"), "a * 5"));
    // One that no longer generates keeps its last shader, and says why
    glow.nodes[own].code = "";
    put(file("glow"), save(glow));
    updated = updateUsers(at, subgraphPath("glow"));
    CHECK(updated.written.empty() && updated.failed.size() == 3 && has(get(assets / "shaders" / "direct.surface.hlsl"), "a * 5"));

    // ---- Making a subgraph of a selection
    Graph whole2 = newGraph();
    const int base = whole2.add("base", 0, 0), noise = whole2.add("noise", 0, 100), mix = whole2.add("lerp", 200, 0), paint = whole2.add("param_color", 0, 200),
              sat = whole2.add("saturate", 400, 0);
    CHECK(whole2.connect({base, 0, mix, 0}) && whole2.connect({paint, 0, mix, 1}) && whole2.connect({noise, 0, mix, 2}) && whole2.connect({mix, 0, sat, 0}) &&
          whole2.connect({sat, 0, 1, 0}) && whole2.connect({mix, 0, 1, 3}));
    const int note = whole2.addComment(0, 0, "why");
    whole2.group({noise, mix, note}, "mix");
    Graph made;
    Graph kept = whole2;
    CHECK(!extract(kept, {1}, subgraphPath("made"), files.source(), made, error) && save(kept) == save(whole2));
    // base → mix → sat: base and sat alone would both feed and be fed by the node that replaces them
    CHECK(!extract(kept, {base, sat}, subgraphPath("made"), files.source(), made, error) && has(error, "comes back") && save(kept) == save(whole2));
    CHECK(extract(kept, {noise, mix, note, 1}, subgraphPath("made"), files.source(), made, error));
    const Interface cut = interfaceOf(made);
    CHECK(made.sub && cut.in.size() == 2 && cut.out.size() == 1 && cut.in[0].type == 3 && cut.in[1].type == 3 && cut.out[0].type == 3);
    CHECK(made.comments.count(note) && made.groups.size() == 1 && kept.groups.empty() && kept.comments.empty() && !kept.nodes.count(mix));
    const int call = kept.nodes.rbegin()->first;
    CHECK(kept.nodes[call].kind == "subgraph" && kept.links.size() == 5); // two in, sat, and the output twice
    put(file("made"), save(made));
    CHECK(load(save(made), back, error) && load(save(kept), back, error));
    CHECK(generate(kept, "m", code, error, nullptr, nullptr, 0, files.source()) && has(code, "lerp(") && has(code, "mkNoise(") && has(code, "saturate("));

    // Copies: a subgraph node goes anywhere, ports only into a subgraph
    Graph elsewhere = newGraph();
    CHECK(paste(elsewhere, copy(made, {cut.in[0].id, cut.out[0].id}), 0, 0).empty());
    CHECK(paste(elsewhere, copy(material, {node}), 0, 0).size() == 1 && elsewhere.nodes.rbegin()->second.ports.count(amount));

    if (argc > 1) put(argv[1], compile);
    if (!failures) fs::remove_all(assets.parent_path(), ec);
    std::printf(failures ? "%d failure(s): %s\n" : "subgraph ok\n", failures, error.c_str());
    return failures ? 1 : 0;
}
