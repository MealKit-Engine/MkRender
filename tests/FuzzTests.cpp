// Broken scenes, prefabs, material graphs, models, terrain and cache files: nothing may crash, and what was read must come out the same after it was
// written and read again. Options in mkcontract/Fuzz.h
#include "ComposeFile.h"
#include "MatGraph.h"
#include "Model.h"
#include "Prefab.h"
#include "ProjectLook.h"
#include "SceneFile.h"
#include "ViewTools.h"

#include "mkrender/Bake.h"
#include "mkrender/Terrain.h"

#include <mkcontract/Files.h>
#include <mkcontract/Fuzz.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

void must(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "wrong: %s\n", what);
    std::abort();
}

std::string bytesOf(const std::vector<u8>& v) { return {v.begin(), v.end()}; }

void scene(std::string_view in) {
    Scene read, again;
    std::string error;
    std::vector<std::string> warnings;
    if (!readScene(std::string(in), read, error, &warnings)) return;
    const std::string text = writeScene(read);
    must(readScene(text, again, error, &warnings), "a written scene can't be read");
    must(writeScene(again) == text, "a written scene reads as another one");
    PrefabLibrary none([](const std::string&, std::string&) { return false; });
    checkLinks(read, none);
}

void prefab(std::string_view in) {
    PrefabLibrary library([&](const std::string&, std::string& text) { return text = in, true; }); // it may hold itself
    if (const auto* whole = library.get("a.prefab"); !whole) (void)library.error("a.prefab");
    (void)library.stale("a.prefab");
}

void graph(std::string_view in) {
    matgraph::Graph read, again;
    std::string error, code;
    if (!matgraph::load(std::string(in), read, error)) return;
    const std::string text = matgraph::save(read);
    must(matgraph::load(text, again, error), "a written graph can't be read");
    if (matgraph::save(again) != text) std::fprintf(stderr, "first:\n%s\nsecond:\n%s\n", text.c_str(), matgraph::save(again).c_str());
    must(matgraph::save(again) == text, "a written graph reads as another one");
    // As a subgraph file it is every subgraph it names: uses of itself end, and so does extract()
    const matgraph::SubgraphSource itself = [&read](const std::string&, std::string&) { return &read; };
    matgraph::generate(read, "a", code, error, nullptr, nullptr, 0, itself);
    matgraph::generate(matgraph::previewOf(read), "a", code, error, nullptr, nullptr, 0, itself);
    std::vector<int> all;
    for (const auto& [id, n] : read.nodes) all.push_back(id);
    matgraph::Graph made;
    if (matgraph::extract(read, all, "shaders/a.sub.matgraph", itself, made, error))
        must(matgraph::load(matgraph::save(made), again, error), "a made subgraph can't be read");
}

void compose(std::string_view in) {
    const std::string text(in);
    composeKinds(text), composeOrder(text), flowSources(text);
    const std::string value = "3";
    composeKinds(composeSet(composeAdd(text, "Crate", "health"), "Crate", "health", "max", &value));
    composeRemove(text, "Crate", "health");
}

void model(std::string_view in) {
    const std::string path = "fuzz_model.glb";
    must(mkcontract::writeFile(path, in), "cannot write the model");
    ModelData out;
    std::string error;
    loadGltf(path, out, error);
}

void systems(std::string_view in) {
    const std::string path = "fuzz_systems.txt";
    must(mkcontract::writeFile(path, in), "cannot write the file");
    std::vector<SystemInfo> out;
    std::string error;
    loadSystems(path, out, error);
    loadKinds(path, error);
    resetKinds();
}

void height(std::string_view in) {
    Heightmap map;
    Splatmap splat;
    std::string error;
    const u8* data = reinterpret_cast<const u8*>(in.data());
    if (decodeHeightmap(data, in.size(), map, error)) {
        f32 y = 0;
        terrainHeightAt(map, {}, {100, 10, 100}, 3, 4, &y);
    }
    decodeSplatmap(data, in.size(), splat, error);
}

void caches(std::string_view in) {
    const std::string bytes(in);
    EnvironmentMap environment;
    ProbeMap probe;
    CompressedTexture texture;
    std::string error;
    readEnvironmentFile(bytes, environment), readProbeFile(bytes, probe, error), readTextureFile(bytes, texture);
}

std::string cube() {
    ProbeMap probe;
    const std::vector<f32> faces(6 * 16 * 16 * 3, 0.5f);
    bakeProbe(faces.data(), 16, probe);
    return probeFileBytes(probe);
}

std::string triangle() {
    std::string bin;
    for (const f32 v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f}) bin.append(reinterpret_cast<const char*>(&v), 4);
    for (const u32 v : {0u, 1u, 2u}) bin.append(reinterpret_cast<const char*>(&v), 4);
    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"skin":0,"translation":[1,2,3],"children":[1]},{"name":"bone"}],"skins":[{"joints":[1]}],
"buffers":[{"byteLength":48}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5125,"count":3,"type":"SCALAR"}],
"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]},"extras":{"mealkit_surface":"a"}}],
"animations":[{"name":"go","channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}],"samplers":[{"input":1,"output":0}]}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0,"targets":[{"POSITION":0}]}]}]})";
    while (json.size() % 4) json += ' ';
    std::string out = "glTF";
    const auto put = [&](size_t v) { const u32 x = static_cast<u32>(v); out.append(reinterpret_cast<const char*>(&x), 4); };
    put(2), put(12 + 8 + json.size() + 8 + bin.size()), put(json.size()), put(0x4E4F534A), out += json, put(bin.size()), put(0x004E4942);
    return out + bin;
}

} // namespace

std::vector<mkcontract::fuzz::Target> mkcontract::fuzz::targets() {
    const std::string entity = "entity\nid 2\nname hero\nkind spawn_point\nparent 1\nfolder a/b\nlayer people\nposition 0 1 0\nrotation 0 0 0 1\nscale 1 1 1\nmodel hero.glb\ncolor #FFFFFF\nflags 0\nfield path 0 0 0;1 0 0\nend\n";
    const std::string scenes = "# MealKit scene\n@format scene 6\n\nsun 0.3 0.8 0.2\nsunColor #FFF4E0\nsky #88AACC\ngroundColor #445566\nfog 0 0\nhdri sky.hdr\nhdriIntensity 1\nhdriRotation 0\npost exposure 1.2\n\n"
                               "entity\nid 1\nname floor\nkind box\nposition 0 0 0\nrotation 0 0 0 1\nscale 10 1 10\ncolor #FFFFFF\nflags 1\nfield size.x 3\nend\n\n";
    const std::string prefabs = "@format prefab 2\n\nentity\nid 1\nname part\nkind box\nprefab 1 1 a.prefab\noverride position\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor #FFFFFF\nflags 0\nend\n\n";
    matgraph::Graph g = matgraph::newGraph();
    const int color = g.add("color", 0, 0);
    g.connect({color, 0, 1, 0});
    g.group({color, g.addComment(0, 0, "a\nnote")}, "tint");
    matgraph::Graph part = matgraph::newSubgraph();
    const int in = part.add("sub_in", 0, 0), call = part.add("subgraph", 0, 0);
    part.nodes[call].path = "shaders/b.sub.matgraph";
    part.nodes[call].ports[in] = {1.0f, 2.0f, 3.0f};
    part.connect({in, 0, call, in});
    part.connect({call, 1, 1, 0});
    part.remove(part.add("uv", 0, 0));
    Heightmap hills = flatHeightmap(33, 20000);
    return {{"scene", scene, {scenes + entity, "version 1\nentity\nname a\nkind box\nend\n"}},
            {"prefab", prefab, {prefabs + entity, prefabs}},
            {"clip", [](std::string_view in) { std::vector<Entity> out; readClip(std::string(in), out); }, {scenes + entity}},
            {"tiles", [](std::string_view in) { parseTileCells(std::string(in), 8, 8), parseSolidTiles(std::string(in)); u8 c[4]; parseColorText(std::string(in), c); parseProjectLook(std::string(in)); },
             {"0*8 1 2 -1 3", "3 5 8-11", "#FF00AA80", "shading toon\ntoonSteps 3\n"}},
            {"graph", graph, {matgraph::save(g), matgraph::save(part)}},
            {"compose", compose, {"@format compose 1\nkind Crate\n  use health\n    max 5\n  use breakable\norder health breakable\nrow a\nfrom door\n"}},
            {"systems", systems, {"@format systems 1\nsystem health\ncomponent\nkinds Crate Barrel\nevents died\nfield max\nlabel Max|How much\ntype number\nmin 0\nmax 9\ndefault 5\n", "@format object-kinds 1\nkind crate\nlabel Crate\nfield size\ntype vec3\ndefault 1 1 1\n"}},
            {"scatter", [](std::string_view in) { std::vector<ScatterInstance> out; std::string error; readScatter(std::string(in), out, error); }, {"@format scatter 1\n1 2 3 0.5 1\n4 5 6 0 2\n"}},
            {"lut", [](std::string_view in) { std::vector<f32> out; std::string error; parseCubeLut(std::string(in), 4, out, error); }, {neutralCubeLut(4)}},
            {"heightmap", height, {bytesOf(encodeHeightmap(hills))}},
            {"caches", caches, {cube()}},
            {"model", model, {triangle()}}};
}

MKCONTRACT_FUZZ_MAIN
