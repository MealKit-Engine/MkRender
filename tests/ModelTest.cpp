// Reading a model's shape keys and pieces (tool/Model.h) without a window.
//   mkrender_model_test   PASS or FAILED at the end
#include "AssetImport.h"
#include "Model.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

bool isNear(Vec3 a, Vec3 b) { return length(a - b) < 1e-4f; }

// Four vertices and two faces: mesh 0 has two shape keys, "open" sparse like Blender writes them; mesh 1 has one of the same name
std::string gltf(const std::string& nodes, const std::string& roots) {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":)" + roots + R"(}],"nodes":)" + nodes + R"(,
"buffers":[{"uri":"model.bin","byteLength":136}],
"bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":24},{"buffer":0,"byteOffset":72,"byteLength":48},
{"buffer":0,"byteOffset":120,"byteLength":2},{"buffer":0,"byteOffset":124,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5125,"count":6,"type":"SCALAR"},
{"bufferView":2,"componentType":5126,"count":4,"type":"VEC3"},
{"componentType":5126,"count":4,"type":"VEC3","sparse":{"count":1,"indices":{"bufferView":3,"componentType":5123},"values":{"bufferView":4}}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":3},{"POSITION":2}]}],"weights":[0,0.25],"extras":{"targetNames":["open","smile"]}},
{"primitives":[{"attributes":{"POSITION":0},"indices":1,"targets":[{"POSITION":2}]}],"extras":{"targetNames":["open"]}}]})";
}

} // namespace

int main() {
    const std::filesystem::path folder = "model_test_files";
    std::filesystem::create_directories(folder);
    const auto write = [&](const char* name, const std::string& text) {
        std::ofstream(folder / name, std::ios::binary) << text;
        return (folder / name).string();
    };
    std::string bin;
    const auto put = [&](auto v) { bin.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
    for (f32 v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 0.f}) put(v);
    for (u32 v : {0u, 1u, 2u, 0u, 2u, 3u}) put(v);
    for (int i = 0; i < 4; ++i)
        for (f32 v : {0.f, 0.f, 0.5f}) put(v); // smile: all of it toward the viewer
    put(u16{2}), put(u16{0});
    for (f32 v : {0.f, 1.f, 0.f}) put(v); // open: vertex 2 up
    write("model.bin", bin);

    ModelData m;
    std::string error;
    CHECK(loadGltf(write("face.gltf", gltf(R"([{"mesh":0,"scale":[2,2,2]},{"mesh":1}])", "[0,1]")), m, error));
    CHECK(m.shapeKeys.size() == 2 && m.pieceCount == 0 && m.mesh.vertices.size() == 8);
    if (m.shapeKeys.size() == 2) {
        const ShapeKey &open = m.shapeKeys[0], &smile = m.shapeKeys[1];
        CHECK(open.name == "open" && smile.name == "smile" && open.rest == 0.0f && smile.rest == 0.25f);
        CHECK(open.moves.size() == 5 && open.moves[0].vertex == 2 && isNear(open.moves[0].position, {0, 2, 0})); // the node's scale
        CHECK(open.moves.size() == 5 && open.moves[1].vertex == 4 && isNear(open.moves[4].position, {0, 0, -0.5f})); // the second mesh's, z flipped
        CHECK(smile.moves.size() == 4 && isNear(smile.moves[3].position, {0, 0, -1}));
    }

    const std::string pieces = R"({"mesh":1,"extras":{"mealkit_piece":1}},{"translation":[3,0,0],"extras":{"a":"b","mealkit_piece": true},"children":[2]},{"mesh":1})";
    CHECK(loadGltf(write("alone.gltf", gltf("[" + pieces + "]", "[0,1]")), m, error));
    CHECK(m.pieceCount == 2 && m.pieces.vertices.size() == 8 && m.mesh.vertices.size() == 8 && m.shapeKeys.empty());
    CHECK(m.pieceCenters.size() == 8 && isNear(m.pieceCenters[0], {0.5f, 0.5f, 0}) && isNear(m.pieceCenters[7], {3.5f, 0.5f, 0}));
    CHECK(loadGltf(write("whole.gltf", gltf("[" + pieces + R"(,{"mesh":0,"extras":{"mealkit_piece":0}}])", "[0,1,3]")), m, error));
    CHECK(m.pieceCount == 2 && m.pieces.vertices.size() == 8 && m.mesh.vertices.size() == 4 && m.shapeKeys.size() == 2);
    CHECK(isNear(m.boundsMax, {1, 1, 0}));

    // A picture inside the .gltf as a data URI is read, with a warning (the game does not read it)
    const std::string dot = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";
    std::string textured = gltf(R"([{"mesh":0}])", "[0]");
    textured.insert(textured.size() - 1, R"(,"images":[{"uri":"data:image/png;base64,)" + dot + R"("}],"textures":[{"source":0}],
"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])");
    textured.replace(textured.find(R"("indices":1,)"), 12, R"("indices":1,"material":0,)");
    CHECK(loadGltf(write("inside.gltf", textured), m, error));
    CHECK(m.images.size() == 1 && m.images[0].width == 1 && m.warnings.size() == 1);

    // Import: a .gltf brings the files it names, a taken name is a question, "keep both" leaves the old one
    namespace in = assetimport;
    const std::filesystem::path outside = folder / "outside", assets = folder / "assets";
    std::filesystem::create_directories(outside / "tex");
    std::filesystem::create_directories(assets);
    std::ofstream(outside / "tex" / "a.png", std::ios::binary) << "a";
    std::ofstream(folder / "up.bin", std::ios::binary) << "b"; // beside the model's folder
    std::ofstream(outside / "t.gltf", std::ios::binary)
        << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../up.bin","byteLength":1}],"images":[{"uri":"tex/a.png"},{"uri":"gone.png"}]})";
    const std::string source = (outside / "t.gltf").string(), root = assets.string();
    in::Plan plan = in::plan(source, root, "models");
    CHECK(plan.main == "models/t.gltf" && plan.copies.size() == 3 && !plan.clash && plan.missing.size() == 1);
    CHECK(in::apply(plan, root).empty());
    CHECK(std::filesystem::exists(assets / "models" / "tex" / "a.png") && std::filesystem::exists(assets / "models" / "up.bin"));
    CHECK(!plan.text.empty() && !in::plan(source, root, "models").clash); // the same again: nothing to ask
    std::ofstream(outside / "tex" / "a.png", std::ios::binary) << "changed";
    CHECK(in::plan(source, root, "models").clash);
    plan = in::plan(source, root, "models", true);
    CHECK(plan.main == "models/t_2/t.gltf" && !plan.clash);
    CHECK(in::importable("x.GLB") && !in::importable("x.scene") && in::homeFolder("x.png") == "textures");

    std::filesystem::remove_all(folder);
    std::printf(g_failures ? "%d FAILED\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
