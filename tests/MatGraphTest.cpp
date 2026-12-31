// The material graph: its file, its links and the HLSL it generates (tool/MatGraph.h). Writes the big graph's shader to argv[1]
// when given, so it can be compiled with DXC
#include "MatGraph.h"

#include <cstdio>

using namespace mkrender::tool::matgraph;

static int failures = 0;
#define CHECK(x) \
    if (!(x)) std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x), ++failures

int main(int argc, char** argv) {
    std::string error, code;
    Graph g = newGraph();
    CHECK(generate(g, "plain", code, error));
    CHECK(code.rfind(generatedMarker("plain"), 0) == 0 && code.find("s.albedo") == std::string::npos); // untouched: the material's

    const int color = g.add("param_color", 0, 0), noise = g.add("noise", 0, 100), mix = g.add("lerp", 200, 0), base = g.add("base", 0, 200);
    CHECK(g.connect({color, 0, mix, 0}) && g.connect({base, 0, mix, 1}) && g.connect({noise, 0, mix, 2}));
    CHECK(g.connect({mix, 0, 1, 0}));
    CHECK(!g.connect({mix, 0, mix, 0})); // a cycle
    g.nodes[color].name = "tint";
    CHECK(generate(g, "a", code, error));
    CHECK(code.find("//@param color tint 1 1 1") != std::string::npos && code.find("s.albedo = n" + std::to_string(mix)) != std::string::npos);

    const PreviewTexture none = [](const std::string&, const std::string&) { return ~0u; };
    std::string inlined;
    CHECK(generate(g, "a", inlined, error, &none));
    CHECK(inlined.find("//@param") == std::string::npos && inlined.find("input.params") == std::string::npos);

    // A normal map node declares a "normal" parameter and tilts the material's normal
    Graph bumpy = newGraph();
    const int bumps = bumpy.add("normal_map", 0, 0);
    bumpy.nodes[bumps].name = "bumps";
    CHECK(bumpy.connect({bumps, 0, 1, 4}));
    std::string tilted;
    CHECK(generate(bumpy, "a", tilted, error));
    CHECK(tilted.find("//@param normal bumps") != std::string::npos && tilted.find("sampleNormal(input.params.bumps") != std::string::npos);

    // Cost: DXC's listing counted as the editor counts it, and a node's shader keeps only what feeds it
    const ShaderCounts counted = countShader("%1 = OpTypeVoid\n %PSMain = OpFunction %void None %3\n %5 = OpLabel\n %6 = OpImageSampleImplicitLod %v\n OpReturn\n OpFunctionEnd\n");
    CHECK(counted.instructions == 2 && counted.samples == 1);
    std::string only;
    CHECK(generate(g, "a", only, error, nullptr, nullptr, noise));
    CHECK(only.find("mkNoise") != std::string::npos && only.find("lerp(") == std::string::npos && only.find("s.emissive += ") != std::string::npos);
    std::string loads;
    CHECK(filePrelude("//@param float a 1\n//@param color b 1 1 1\n", none, loads, error, true));
    CHECK(loads.find("p.a = v[0].x;") != std::string::npos && loads.find("p.b = v[0].yzw;") != std::string::npos);

    // Node previews: a node not connected to the output has one too, the output and typed values don't
    Graph loose = newGraph();
    const int number = loose.add("float", 0, 0), lone = loose.add("fresnel", 0, 0);
    std::vector<PreviewSlot> slots;
    std::string shown;
    CHECK(generate(loose, "a", shown, error, &none, &slots));
    CHECK(number && slots.size() == 1 && slots[0].node == lone && slots[0].sphere);
    CHECK(shown.find("if (pick == 1)") != std::string::npos);

    // The offset output: surfOffset with the declared maximum, the nodes emitted for the vertex shader
    Graph wave = newGraph();
    const int ground = wave.add("ground", 0, 0), sine = wave.add("sine", 0, 0), up = wave.add("normal", 0, 0), moving = wave.add("multiply", 0, 0);
    CHECK(wave.connect({ground, 0, sine, 0}) && wave.connect({up, 0, moving, 0}) && wave.connect({sine, 0, moving, 1}));
    CHECK(wave.connect({moving, 0, 1, kOffsetPin}));
    std::string waved;
    CHECK(!generate(wave, "a", waved, error) && error.find("cannot combine") != std::string::npos); // float3 * float2
    const int place = wave.add("position", 0, 0), x = wave.add("split", 0, 0), height = wave.add("combine", 0, 0);
    CHECK(wave.connect({place, 0, x, 0}) && wave.connect({x, 0, sine, 0}));
    CHECK(wave.connect({sine, 0, height, 1}) && wave.connect({height, 0, 1, kOffsetPin}));
    wave.nodes[1].value[0] = 1.5f;
    CHECK(generate(wave, "a", waved, error));
    CHECK(waved.find("//@vertex 1.5") != std::string::npos && waved.find("float3 surfOffset(VertexInput input)") != std::string::npos);
    CHECK(vertexMax(waved) == 1.5f && vertexMax("Surface surf();") == 0.0f);
    Graph kept;
    CHECK(load(save(wave), kept, error) && kept.nodes[1].value[0] == 1.5f);
    const int rim = wave.add("fresnel", 0, 0);
    CHECK(wave.connect({rim, 0, 1, kOffsetPin}));
    CHECK(!generate(wave, "a", waved, error) && error.find("per pixel") != std::string::npos);
    CHECK(wave.connect({up, 0, 1, kOffsetPin}) && generate(wave, "a", waved, error));
    CHECK(waved.find("= input.normal;") != std::string::npos);

    // A custom node: its code becomes a function, and survives the file with its lines
    Graph own = newGraph();
    const int custom = own.add("custom", 0, 0), coords = own.add("uv", 0, 0);
    CHECK(own.connect({coords, 0, custom, 0}) && own.connect({custom, 0, 1, 0}));
    own.nodes[custom].code = "float3 c = 0;\nreturn c + a.x; // \\ b";
    std::string written;
    CHECK(generate(own, "a", written, error));
    CHECK(written.find("float3 mkCustom" + std::to_string(custom) + "(float2 a, float b,") != std::string::npos);
    Graph read;
    CHECK(load(save(own), read, error) && read.nodes[custom].code == own.nodes[custom].code);

    // A hand-written file's parameters become constants
    std::string prelude;
    CHECK(filePrelude("//@param float glow 5 range(0, 20)\n//@param color tint 1, 0.5 0\n//@param normal bumps\n", none, prelude, error));
    CHECK(prelude.find("p.glow = 5.0;") != std::string::npos && prelude.find("float3(1.0, 0.5, 0.0)") != std::string::npos);
    CHECK(prelude.find("SurfaceTexture bumps;") != std::string::npos);
    CHECK(!filePrelude("//@param int a 1", none, prelude, error));

    Graph back;
    CHECK(load(save(g), back, error) && save(back) == save(g));
    CHECK(!load("@format matgraph 1\nnode 1 nothing 0 0\n", back, error));
    CHECK(!load("@format matgraph 1\n", back, error)); // no output

    Graph bad = newGraph();
    const int uv = bad.add("uv", 0, 0), pos = bad.add("position", 0, 0), add = bad.add("add", 0, 0);
    CHECK(bad.connect({uv, 0, add, 0}) && bad.connect({pos, 0, add, 1}) && bad.connect({add, 0, 1, 0}));
    CHECK(!generate(bad, "b", code, error) && error.find("cannot combine") != std::string::npos);
    bad.remove(1);
    CHECK(bad.nodes.count(1)); // the output stays

    // Every node kind, all wired into the output
    Graph all = newGraph();
    int sum = 0;
    for (const Kind& k : kinds()) {
        if (std::string(k.key) == "output") continue;
        const int id = all.add(k.key, 0, 0);
        for (size_t o = 0; o < k.out.size(); ++o) {
            const int next = all.add("add", 0, 0), split = all.add("split", 0, 0);
            all.connect({id, static_cast<int>(o), split, 0});
            const int out = k.out[o].width == 2 ? all.add("noise", 0, 0) : split;
            if (out != split) all.connect({id, static_cast<int>(o), out, 0});
            all.connect({out, 0, next, 0});
            if (sum) all.connect({sum, 0, next, 1});
            sum = next;
        }
    }
    CHECK(all.connect({sum, 0, 1, 0}) && all.connect({sum, 0, 1, 1}) && all.connect({sum, 0, 1, 3}));
    CHECK(generate(all, "all", code, error));
    // Comments and groups: kept in the file as remarks, and no part of the shader
    Graph noted = newGraph();
    const int red = noted.add("color", 10, 20), times = noted.add("multiply", 200, 20);
    CHECK(noted.connect({red, 0, times, 0}) && noted.connect({times, 0, 1, 0}));
    std::string bare;
    CHECK(generate(noted, "a", bare, error));
    const int note = noted.addComment(-5, 0, " two\nlines \\ here ");
    CHECK(note > times && noted.add("uv", 0, 0) > note); // one numbering
    noted.remove(note + 1);
    noted.group({red, note, 99}, "tint");
    noted.group({times});
    CHECK(noted.groups.size() == 2 && noted.groups[0].members == std::vector<int>({red, note}));
    Graph reread;
    CHECK(load(save(noted), reread, error) && save(reread) == save(noted));
    CHECK(reread.comments[note].text == noted.comments[note].text && reread.groups[0].name == "tint" && reread.groups.size() == 2);
    CHECK(generate(reread, "a", code, error) && code == bare);
    // What a reader of nodes only sees: every added line is a remark
    std::string nodesOnly, saved = save(noted);
    for (size_t at = 0, end = 0; at < saved.size(); at = end + 1) {
        end = saved.find('\n', at);
        if (saved[at] != '#') nodesOnly += saved.substr(at, end - at + 1);
    }
    CHECK(load(nodesOnly, reread, error) && reread.comments.empty() && reread.groups.empty() && reread.nodes.size() == noted.nodes.size());
    // Damaged remarks, taken numbers and members that are gone are left out, not errors
    CHECK(load(nodesOnly + "#@comment x\n#@comment 1 0 0 taken\n#@group 77 gone\n#@group\n# @comment 9 0 0 mine\n", reread, error));
    CHECK(reread.comments.empty() && reread.groups.empty());

    // Copy and paste: links and whole groups among what was chosen, never the output
    CHECK(copy(noted, {1}).empty() && copy(noted, {}).empty());
    const std::string clip = copy(noted, {1, red, times, note});
    float left = 0, top = 0;
    CHECK(clipOrigin(clip, left, top) && left == -5 && top == 0);
    CHECK(!clipOrigin("some other text", left, top) && paste(noted, "entity\nid 1\n", 0, 0).empty());
    const std::vector<int> made = paste(noted, clip, 30, 40);
    CHECK(made.size() == 3 && noted.nodes.size() == 5 && noted.comments.size() == 2 && noted.groups.size() == 4 && noted.links.size() == 3);
    CHECK(noted.nodes[made[0]].x == 40 && noted.nodes[made[0]].y == 60 && noted.comments[made[2]].text == noted.comments[note].text);
    CHECK(noted.links.back() == (Link{made[0], 0, made[1], 0}));
    // Only part of a group: the copy is loose. A link from outside isn't taken along
    CHECK(paste(noted, copy(noted, {red}), 0, 0).size() == 1 && noted.groups.size() == 4);
    // times is all of its group, so the group comes along; its input stays unconnected
    CHECK(paste(noted, copy(noted, {times}), 0, 0).size() == 1 && noted.groups.size() == 5 && noted.links.size() == 3);
    // Into another graph
    Graph other = newGraph();
    CHECK(paste(other, clip, 0, 0).size() == 3 && other.nodes.size() == 3 && other.groups.size() == 2 && load(save(other), reread, error));
    // Removing members empties and drops a group; ungrouping keeps the nodes
    noted.remove(times);
    CHECK(noted.groups.size() == 4);
    noted.ungroup({note});
    CHECK(noted.groups.size() == 3 && noted.nodes.count(red) && noted.comments.count(note));

    if (argc > 1)
        if (std::FILE* f = std::fopen(argv[1], "wb")) {
            std::fwrite(code.data(), 1, code.size(), f);
            std::fclose(f);
        }
    std::printf(failures ? "%d failure(s): %s\n" : "matgraph ok\n", failures, error.c_str());
    return failures ? 1 : 0;
}
