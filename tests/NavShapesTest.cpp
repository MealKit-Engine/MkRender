// The engine's navmesh file (tool/NavMeshFile.h) and the collision hull of a model (tool/CollisionShape.h), without a window.
//   mkrender_navshapes_test   PASS or FAILED at the end
#include "CollisionShape.h"
#include "NavMeshFile.h"

#include <algorithm>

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

// Written by the engine's NavMeshFile::write layout: two 1 x 1 m squares side by side, sharing an edge, the right one 0.5 m up at
// its far side
std::string twoSquares() {
    std::string out = "MKNF";
    const auto put = [&](unsigned long long v, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
    };
    put(1, 4), put(0x1122334455667788ull, 8), put(0x99ull, 8); // version, geometry, settings
    out += "MKNM";
    put(1, 4), put(6, 4), put(2, 4), put(8, 4); // version, vertices, polygons, corners
    const int verts[6][3] = {{-1000, 0, 0}, {0, 0, 0}, {0, 0, 1000}, {-1000, 0, 1000}, {1000, 500, 0}, {1000, 500, 1000}};
    for (const auto& v : verts)
        for (int k : v) put(static_cast<unsigned>(k), 4);
    put(4, 1), put(4, 1);
    for (int i : {0, 1, 2, 3, 1, 4, 5, 2}) put(static_cast<unsigned>(i), 4);
    return out;
}

void testNavMesh() {
    NavMeshView mesh;
    const std::string bytes = twoSquares();
    CHECK(readNavMesh(bytes, mesh));
    CHECK(mesh.polygons == 2);
    CHECK(mesh.edges.size() == 7);
    int outline = 0, inner = 0;
    f32 highest = 0.0f, lowest = 0.0f;
    for (const NavEdge& e : mesh.edges) {
        (e.outline ? outline : inner)++;
        highest = std::max({highest, e.a.y, e.b.y});
        lowest = std::min({lowest, e.a.x, e.b.x});
    }
    CHECK(outline == 6 && inner == 1);
    CHECK(highest == 0.5f && lowest == -1.0f);

    for (size_t cut = 0; cut < bytes.size(); ++cut) CHECK(!readNavMesh(bytes.substr(0, cut), mesh));
    CHECK(!readNavMesh(bytes + "x", mesh) && mesh.edges.empty() && mesh.polygons == 0);
    std::string bad = bytes;
    bad[0] = 'X';
    CHECK(!readNavMesh(bad, mesh));
    bad = bytes;
    bad[4] = 2; // a later version
    CHECK(!readNavMesh(bad, mesh));
    bad = bytes;
    bad[bad.size() - 4] = 60; // a corner that is no vertex
    CHECK(!readNavMesh(bad, mesh));
    CHECK(navMeshFileFor("arena") == "navmesh/arena.navmesh");
}

void testBakeOutput() {
    const NavBakeResult ok = navBakeResult("[INFO] Scene\r\nNAVMESH baked navmesh/a.navmesh polygons 42 triangles 12 bytes 900\r\n", 0);
    CHECK(ok.ok && ok.polygons == 42);
    const NavBakeResult failed = navBakeResult("[ERROR] Navigation mesh: nothing walkable\n", 1);
    CHECK(!failed.ok && failed.error == "Navigation mesh: nothing walkable");
    CHECK(!navBakeResult("", 0).ok);
}

void testHeadlessProgram() {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("navshapes_project");
    fs::remove_all(root);
    const fs::path sample = root / "samples" / "game";
    fs::create_directories(sample);
    CHECK(headlessProgram(sample.string(), "game").empty());
#if defined(_WIN32)
    const char *os = "windows", *exe = "game_headless.exe", *script = "build.bat";
#elif defined(__APPLE__)
    const char *os = "macos", *exe = "game_headless", *script = "build.ps1";
#else
    const char *os = "linux", *exe = "game_headless", *script = "build.ps1";
#endif
    const auto touch = [](const fs::path& file) {
        fs::create_directories(file.parent_path());
        std::ofstream(file) << "x";
    };
    // a sample inside the engine repo is built by the engine's tree
    touch(root / script);
    fs::create_directories(root / "engine" / "core");
    touch(root / "build" / os / "Release" / "bin" / exe);
    CHECK(fs::path(headlessProgram(sample.string(), "game")) == root / "build" / os / "Release" / "bin" / exe);
    // a project with its own build script looks in its own tree
    touch(sample / script);
    CHECK(headlessProgram(sample.string() + "/", "game").empty());
    touch(sample / "build" / os / "Release" / "bin" / exe);
    CHECK(fs::path(headlessProgram(sample.string(), "game")) == sample / "build" / os / "Release" / "bin" / exe);
    fs::remove_all(root);
}

void testHull() {
    // a cube with every corner twice (as meshes have them), a point inside and one in the middle of a face
    std::vector<Vec3> cube;
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < 8; ++i) cube.push_back({(i & 1) ? 1.0f : -1.0f, (i & 2) ? 2.0f : 0.0f, (i & 4) ? 1.0f : -1.0f});
    cube.push_back({0, 1, 0});
    cube.push_back({0, 2, 0});
    const std::vector<Vec3> edges = hullEdges(cube);
    CHECK(edges.size() == 24); // 12 edges, no diagonals
    for (size_t i = 0; i + 1 < edges.size(); i += 2) {
        const Vec3 d = edges[i + 1] - edges[i];
        CHECK((d.x != 0) + (d.y != 0) + (d.z != 0) == 1);
    }
    // a pyramid: the hull is not the box around it
    const std::vector<Vec3> pyramid = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, {0, 1, 0}};
    CHECK(hullEdges(pyramid).size() == 16);
    // no volume: the box around the points
    CHECK(hullEdges({{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}).size() == 24);
    CHECK(hullEdges({{2, 2, 2}}).size() == 24);
    CHECK(hullEdges({}).empty());

    // many points on a sphere: a closed hull, every edge end on the sphere
    std::vector<Vec3> ball;
    for (int i = 0; i < 1000; ++i) {
        const f32 y = 1.0f - 2.0f * (static_cast<f32>(i) + 0.5f) / 1000.0f, r = std::sqrt(1.0f - y * y), t = 2.39996f * static_cast<f32>(i);
        ball.push_back({r * std::cos(t), y, r * std::sin(t)});
    }
    const std::vector<Vec3> round = hullEdges(ball);
    size_t reached = 0;
    for (const Vec3& p : ball)
        reached += std::any_of(round.begin(), round.end(), [&](const Vec3& q) { return q.x == p.x && q.y == p.y && q.z == p.z; });
    CHECK(reached == ball.size());                    // every point is a corner of the hull
    CHECK(round.size() > 5500 && round.size() <= 5988); // triangles all round (2994 edges), less the few that lie flat

    MeshData mesh;
    mesh.vertices.resize(3000);
    CHECK(collisionHullPoints(mesh).size() == 1500); // every second one, the engine's stride
    mesh.vertices.resize(100);
    CHECK(collisionHullPoints(mesh).size() == 100);
}

} // namespace

int main() {
    testNavMesh();
    testBakeOutput();
    testHeadlessProgram();
    testHull();
    std::printf("%s\n", g_failures ? "FAILED" : "PASS");
    return g_failures ? 1 : 0;
}
