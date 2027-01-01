// Clicking in the view (tool/PickMesh.h) without a window: rays against a model's triangles.
//   mkrender_pickmesh_test   PASS or FAILED at the end
#include "PickMesh.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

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

bool isNear(f32 a, f32 b, f32 by = 1e-3f) { return std::abs(a - b) <= by; }

u32 addVertex(MeshData& mesh, Vec3 p, u16 material = 0) {
    Vertex v;
    v.position = p;
    v.material = material;
    mesh.vertices.push_back(v);
    return static_cast<u32>(mesh.vertices.size()) - 1;
}

// A rectangle in the plane z, seen from the front by someone at -z looking along +z
void addWall(MeshData& mesh, f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u16 material = 0) {
    const u32 a = addVertex(mesh, {x0, y0, z}, material), b = addVertex(mesh, {x0, y1, z}, material), c = addVertex(mesh, {x1, y1, z}, material),
              d = addVertex(mesh, {x1, y0, z}, material);
    mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
}

// A door frame: posts and a lintel around an opening. The box around it covers the opening, the triangles don't
MeshData doorway() {
    MeshData mesh;
    addWall(mesh, -2, 0, -1, 3, 0);
    addWall(mesh, 1, 0, 2, 3, 0);
    addWall(mesh, -1, 2, 1, 3, 0);
    return mesh;
}

void testOpening() {
    const PickMesh door(doorway(), {});
    const Vec3 forward{0, 0, 1};
    CHECK(!door.empty());
    CHECK(isNear(door.ray({-1.5f, 1, -5}, forward), 5));
    CHECK(isNear(door.ray({0, 2.5f, -5}, forward), 5));
    CHECK(door.ray({0, 1, -5}, forward) < 0);     // through the opening
    CHECK(door.ray({-3, 1, -5}, forward) < 0);    // beside it
    CHECK(door.ray({-1.5f, 1, 5}, forward) < 0);  // behind the ray
    CHECK(isNear(door.ray({-1.5f, 1, -5}, {0, 0, 2}), 2.5f)); // t counts in lengths of the direction
    CHECK(PickMesh().empty() && PickMesh().ray({0, 0, 0}, forward) < 0);
    CHECK(PickMesh(MeshData{}, {}).empty());
}

void testSides() {
    const Vec3 forward{0, 0, 1}, back{0, 0, -1};
    MeshData mesh;
    addWall(mesh, -1, -1, 1, 1, 0);
    MaterialData plain, both, blend;
    both.features = kMaterialDoubleSided;
    blend.features = kMaterialBlend;
    CHECK(PickMesh(mesh, {plain}).ray({0, 0, 5}, back) < 0); // not drawn from behind
    CHECK(isNear(PickMesh(mesh, {plain}).ray({0, 0, 5}, back, true), 5));  // a mirrored object shows that side
    CHECK(PickMesh(mesh, {plain}).ray({0, 0, -5}, forward, true) < 0);   // and not this one
    CHECK(isNear(PickMesh(mesh, {both}).ray({0, 0, 5}, back), 5));
    CHECK(isNear(PickMesh(mesh, {both}).ray({0, 0, -5}, forward), 5));
    addWall(mesh, 3, -1, 4, 1, 0, 1); // glass has the sides its material says, the glowing magic look both
    CHECK(PickMesh(mesh, {plain, blend}).ray({3.5f, 0, 5}, back) < 0);
    blend.emissive[1] = 1.0f;
    CHECK(isNear(PickMesh(mesh, {plain, blend}).ray({3.5f, 0, 5}, back), 5));
    CHECK(PickMesh(mesh, {plain, blend}).ray({0, 0, 5}, back) < 0); // and only that material's triangles
    mesh.indices.push_back(99); // damaged files: a cut and a wrong index
    mesh.indices.push_back(99);
    mesh.indices.push_back(0);
    mesh.indices.push_back(0);
    CHECK(isNear(PickMesh(mesh, {plain}).ray({0, 0, -5}, forward), 5));
}

// The tree gives what testing every triangle gives
void testTree() {
    std::mt19937 random(7);
    std::uniform_real_distribution<f32> at(-10, 10), part(-1, 1);
    MeshData mesh;
    std::vector<PickMesh> single;
    for (int i = 0; i < 700; ++i) {
        const Vec3 c{at(random), at(random), at(random)};
        MeshData one;
        for (int k = 0; k < 3; ++k) {
            const Vec3 p = c + Vec3{part(random), part(random), part(random)};
            mesh.indices.push_back(addVertex(mesh, p));
            one.indices.push_back(addVertex(one, p));
        }
        single.emplace_back(one, std::vector<MaterialData>{});
    }
    const PickMesh tree(mesh, {});
    int hits = 0, wrong = 0;
    for (int i = 0; i < 2000; ++i) {
        const Vec3 from{at(random) * 2, at(random) * 2, at(random) * 2};
        const Vec3 to = normalize(Vec3{at(random), at(random), at(random)} - from);
        f32 best = -1;
        for (const PickMesh& t : single) {
            const f32 d = t.ray(from, to);
            if (d >= 0 && (best < 0 || d < best)) best = d;
        }
        const f32 got = tree.ray(from, to);
        hits += best >= 0;
        wrong += (best < 0) != (got < 0) || std::abs(best - got) > 1e-3f;
    }
    CHECK(wrong == 0);
    CHECK(hits > 200 && hits < 1950);
}

// The normal of what was hit points at the viewer, whichever side is seen
void testNormal() {
    MeshData mesh;
    addWall(mesh, -1, 0, 1, 1, 0);
    MaterialData both;
    both.features = kMaterialDoubleSided;
    const PickMesh pick(mesh, {both});
    Vec3 n;
    CHECK(pick.points().size() == mesh.vertices.size());
    CHECK(pick.ray({0, 0.5f, -5}, {0, 0, 1}, false, &n) > 0 && isNear(n.z, -1));
    CHECK(pick.ray({0, 0.5f, 5}, {0, 0, -1}, false, &n) > 0 && isNear(n.z, 1));
}

// A posed skin is hit where it is drawn, not in its bind pose
void testSkin() {
    MeshData mesh;
    addWall(mesh, -1, 0, 1, 1, 0); // follows joint 0
    addWall(mesh, -1, 1, 1, 2, 0); // follows joint 1
    for (u32 i = 0; i < 8; ++i) mesh.skin.push_back({i < 4 ? 0u : 1u, 0xFFu});
    const PickMesh pick(mesh, {});
    BoneMatrix rest{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}, moved = rest;
    moved.rows[0][3] = 10; // 10 m to the right
    const Vec3 forward{0, 0, 1};
    CHECK(isNear(pick.raySkinned({0, 0.5f, -5}, forward, {rest, rest}), 5));
    CHECK(isNear(pick.raySkinned({0, 1.5f, -5}, forward, {rest, rest}), 5));
    CHECK(isNear(pick.raySkinned({0, 0.5f, -5}, forward, {rest, moved}), 5));
    CHECK(pick.raySkinned({0, 1.5f, -5}, forward, {rest, moved}) < 0);
    CHECK(isNear(pick.raySkinned({10, 1.5f, -5}, forward, {rest, moved}), 5));
    CHECK(pick.raySkinned({5, 1.5f, -5}, forward, {rest, moved}) < 0); // between the two, inside the posed box
    // Two joints with half the weight each: halfway
    for (u32 i = 4; i < 8; ++i) mesh.skin[i] = {0u | 1u << 8, 128u | 127u << 8};
    CHECK(isNear(PickMesh(mesh, {}).raySkinned({5, 1.5f, -5}, forward, {rest, moved}), 5));
}

// A model with a million triangles: the time of a click and of making the tree (printed, with a generous limit)
void testCost() {
    constexpr u32 kSide = 700;
    MeshData mesh;
    for (u32 z = 0; z <= kSide; ++z)
        for (u32 x = 0; x <= kSide; ++x) addVertex(mesh, {static_cast<f32>(x), std::sin(static_cast<f32>(x * z) * 0.01f), static_cast<f32>(z)});
    for (u32 z = 0; z < kSide; ++z)
        for (u32 x = 0; x < kSide; ++x) {
            const u32 a = z * (kSide + 1) + x, b = a + kSide + 1;
            mesh.indices.insert(mesh.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); };
    auto start = Clock::now();
    const PickMesh pick(mesh, {});
    const double made = ms(start);
    start = Clock::now();
    int hits = 0;
    for (int i = 0; i < 1000; ++i) hits += pick.ray({static_cast<f32>(i % 690) + 0.3f, 50, static_cast<f32>(i * 7 % 690) + 0.4f}, normalize({0.01f, -1, 0.02f})) >= 0;
    const double each = ms(start) / 1000;
    std::printf("  %zu triangles: tree %.0f ms, a ray %.4f ms\n", mesh.indices.size() / 3, made, each);
    CHECK(hits == 1000);
    CHECK(each < 2.0);
}

} // namespace

int main() {
    testOpening();
    testSides();
    testTree();
    testNormal();
    testSkin();
    testCost();
    std::printf(g_failures ? "FAILED (%d)\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
