// tool/PathPlace.h: where copies go along a path, and replacing what was placed before. No window, no GPU.
#include "PathPlace.h"

#include <cmath>
#include <cstdio>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("%s(%d): FAILED %s\n", __FILE__, __LINE__, #x); \
            ++g_failures; \
        } \
    } while (0)

bool isNear(Vec3 a, Vec3 b) { return length(a - b) < 1e-3f; }
bool isNear(f32 a, f32 b) { return std::fabs(a - b) < 1e-3f; }

u32 addPath(Scene& s, const char* points, bool closed = false) {
    Entity& e = s.add(kKindPath, "Road");
    e.setField("points", points);
    e.setField("closed", closed ? "true" : "false");
    return e.id;
}

// A fence piece 2 m long on z, standing on its origin
const Vec3 kLo{-0.1f, 0.0f, -1.0f}, kHi{0.1f, 1.0f, 1.0f};

void testEndToEnd() {
    Scene s;
    const u32 id = addPath(s, "0 0 0; 7 0 0");
    PathPlaceOptions o;
    std::vector<PathPiece> p = piecesAlongPath(s, *s.find(id), kLo, kHi, true, o);
    CHECK(p.size() == 4); // 3.5 rounds up
    CHECK(isNear(p[0].position, {0.875f, 0, 0}) && isNear(p[0].stretch, 0.875f) && isNear(rotate(p[0].rotation, {0, 0, 1}), {1, 0, 0}));
    CHECK(isNear(p[3].position, {6.125f, 0, 0}));
    o.stretch = false;
    p = piecesAlongPath(s, *s.find(id), kLo, kHi, true, o);
    CHECK(p.size() == 3 && isNear(p[2].position, {5, 0, 0}) && p[2].stretch == 1.0f);
    // The model's x runs along the path, and its box is off its origin
    o.forward = 3; // -x
    p = piecesAlongPath(s, *s.find(id), {0, -0.5f, -0.1f}, {2, 0.5f, 0.1f}, true, o);
    CHECK(p.size() == 3 && isNear(rotate(p[0].rotation, {-1, 0, 0}), {1, 0, 0}) && isNear(p[0].position, {2, 0.5f, 0}));
    CHECK(pathStretchAxis(o) == 0);
}

void testSpacingAndOffsets() {
    Scene s;
    const u32 id = addPath(s, "0 0 0; 0 0 10");
    PathPlaceOptions o;
    o.spacing = 3.0f;
    o.stretch = false;
    o.side = 2.0f;
    o.height = 0.5f;
    std::vector<PathPiece> p = piecesAlongPath(s, *s.find(id), kLo, kHi, false, o);
    CHECK(p.size() == 4 && isNear(p[0].position, {2, 0.5f, 0}) && isNear(p[3].position, {2, 0.5f, 9})); // right of +z is +x
    o.stretch = true;
    p = piecesAlongPath(s, *s.find(id), kLo, kHi, false, o);
    CHECK(p.size() == 4 && isNear(p[1].position, {2, 0.5f, 10.0f / 3}) && isNear(p[3].position, {2, 0.5f, 10}) && p[1].stretch == 1.0f);
    CHECK(piecesAlongPath(s, *s.find(addPath(s, "1 2 3")), kLo, kHi, true, o).empty());
    o.spacing = 0.05f;
    CHECK(piecesAlongPath(s, *s.find(addPath(s, "0 0 0; 100000 0 0")), kLo, kHi, true, o).size() == kMaxPathPieces + 1);
}

void testCornersClosedAndSlope() {
    Scene s;
    const u32 id = addPath(s, "0 0 0; 4 0 0; 4 0 4; 0 0 4", true);
    PathPlaceOptions o;
    std::vector<PathPiece> p = piecesAlongPath(s, *s.find(id), kLo, kHi, true, o);
    CHECK(p.size() == 8 && isNear(p[2].position, {4, 0, 1}) && isNear(rotate(p[2].rotation, {0, 0, 1}), {0, 0, 1}));
    CHECK(isNear(p[7].position, {0, 0, 1}));
    o.spacing = 4.0f;
    CHECK(piecesAlongPath(s, *s.find(id), kLo, kHi, true, o).size() == 4); // a closed one doesn't get a second at the start
    o.stretch = false;
    CHECK(piecesAlongPath(s, *s.find(id), kLo, kHi, true, o).size() == 4);
    // The path object's own transform counts
    s.find(id)->position = {10, 0, 0};
    CHECK(isNear(pathLine(s, *s.find(id)).front(), {10, 0, 0}) && pathLine(s, *s.find(id)).size() == 5);
    // A slope: tilted copies follow it, upright ones are fitted to the ground distance
    const u32 hill = addPath(s, "0 0 0; 0 3 4");
    PathPlaceOptions up;
    p = piecesAlongPath(s, *s.find(hill), kLo, kHi, true, up);
    CHECK(p.size() == 3 && isNear(rotate(p[0].rotation, {0, 0, 1}), {0, 0.6f, 0.8f}) && isNear(p[0].stretch, 5.0f / 6));
    up.tilt = false;
    p = piecesAlongPath(s, *s.find(hill), kLo, kHi, true, up);
    CHECK(p.size() == 2 && isNear(rotate(p[0].rotation, {0, 0, 1}), {0, 0, 1}) && isNear(p[0].position, {0, 0.75f, 1}) && isNear(p[0].stretch, 1.0f));
    // Smoothed: more line than control points, fitted as one run
    const u32 bend = addPath(s, "0 0 0; 10 0 0; 10 0 10");
    s.find(bend)->setField("smooth", "true");
    CHECK(pathLine(s, *s.find(bend)).size() == 17);
    CHECK(!piecesAlongPath(s, *s.find(bend), kLo, kHi, true, {}).empty());
}

void testPrefabStretch() {
    Scene prefab;
    Entity& post = prefab.add(kKindSolid, "Post");
    post.position = {0, 0, 1};
    post.rotation = normalizeQuat({0, 1, 0, 1}); // its x lies on z
    post.scale = {1, 2, 3};
    const u32 postId = post.id;
    Entity& cap = prefab.add(kKindSolid, "Cap");
    cap.parent = postId;
    const std::vector<size_t> scaled = stretchPrefab(prefab, 2, 2.0f);
    CHECK(scaled.size() == 1 && scaled[0] == 0);
    CHECK(isNear(prefab.entities[0].position, {0, 0, 2}) && isNear(prefab.entities[0].scale, {2, 2, 3}) && isNear(prefab.entities[1].scale, {1, 1, 1}));
}

void testReplace() {
    Scene s;
    const u32 path = addPath(s, "0 0 0; 4 0 0");
    const u32 other = addPath(s, "0 0 0; 4 0 0");
    const std::string folder = pathSetFolder(*s.find(path));
    CHECK(folder == "Along path/Road #" + std::to_string(path));
    Entity& piece = s.add(kKindSolid, "Piece");
    piece.folder = folder;
    piece.position = {1, 0, 0};
    const u32 pieceId = piece.id;
    Entity& lamp = s.add(kKindSolid, "Lamp"); // put under a piece by hand: it stays where it is
    lamp.parent = pieceId;
    lamp.position = {0, 2, 0};
    const u32 lampId = lamp.id;
    s.add(kKindSolid, "Else").folder = pathSetFolder(*s.find(other));
    s.find(path)->name = "Renamed";
    CHECK(pathSet(s, path) == std::vector<u32>{pieceId});
    const std::string before = writeScene(s);
    SceneEdit edit(s);
    removePathSet(edit, s, path);
    edit.commit();
    CHECK(!s.find(pieceId) && s.find(lampId) && !s.find(lampId)->parent && isNear(s.find(lampId)->position, {1, 2, 0}));
    CHECK(pathSet(s, other).size() == 1);
    int brush = -1;
    CHECK(edit.step(true, &brush));
    CHECK(s.find(pieceId) && s.find(lampId)->parent == pieceId);
}

} // namespace

int main() {
    testEndToEnd();
    testSpacingAndOffsets();
    testCornersClosedAndSlope();
    testPrefabStretch();
    testReplace();
    if (g_failures) std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
