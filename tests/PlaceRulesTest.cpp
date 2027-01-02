// tool/PlaceRules.h: where rules put things, the same every time, and what running them again leaves alone. No window, no GPU.
#include "PlaceRules.h"

#include <algorithm>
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

using Items = std::vector<ScatterInstance>;

// 100 x 100 m: level for x < 0, a 45 degree slope up for x > 0
PlaceSite hill() {
    PlaceSite s;
    s.lo = {-50, 0, -50}, s.hi = {50, 0, 50};
    s.ground = [](f32 x, f32, PlaceGround& g) {
        g.terrain = true;
        g.y = std::max(x, 0.0f);
        g.normal = x > 0.0f ? normalize(Vec3{-1, 1, 0}) : Vec3{0, 1, 0};
        g.layers = {x < -25.0f ? 1.0f : 0.0f, x < -25.0f ? 0.0f : 1.0f, 0, 0, 0, 0, 0, 0};
        return true;
    };
    return s;
}
PlaceRules none() {
    PlaceRules r;
    parseRules("as looks; seed 1", r);
    return r;
}
Items place(const PlaceRules& r, const PlaceSite& s, f32 density = 0.25f, const Items& taken = {}, const Items& cleared = {}) {
    PlaceDensity d;
    d.density = density;
    return placeByRules(r, d, s, taken, cleared, 100000).items;
}
bool same(const Items& a, const Items& b) { return scatterText(a) == scatterText(b); }
template <class Test>
bool all(const Items& v, Test&& test) { return !v.empty() && std::all_of(v.begin(), v.end(), test); }
Items updated(const Items& now, const PlaceUpdate& u) {
    Items out;
    for (size_t i = 0; i < now.size(); ++i)
        if (!std::binary_search(u.remove.begin(), u.remove.end(), i)) out.push_back(now[i]);
    out.insert(out.end(), u.add.begin(), u.add.end());
    return out;
}

void testText() {
    PlaceRules r, back;
    CHECK(!parseRules("", back) && !parseRules("  ", back));
    CHECK(parseRules(rulesText(r), back) && back == r);
    r.slope = false, r.maxSlope = 41.5f; // off, but its number is kept
    r.output = PlaceRules::Output::Solid;
    r.nearPaths = r.clumps = r.paint = r.noPaint = r.height = r.awayLayers = true;
    r.terrainOnly = r.awayWater = false;
    r.paintLayer = 3, r.noPaintLayer = 8, r.minHeight = -2.25f, r.inside = 12, r.sink = 0.1f, r.seed = 4000000000u;
    r.ran = r.ranObjects = true, r.ranCell = 1.25f, r.ranModel = "models/big tree.glb + a b.glb#Red leaf";
    CHECK(parseRules(rulesText(r), back) && back == r);
    CHECK(parseRules("as looks; glow 3 4; slope 5 nan; only-layer 99; seed 2", back)); // a newer version's word, damaged numbers
    CHECK(back.others == "glow 3 4" && back.slope && back.minSlope == 5.0f && back.maxSlope == 30.0f && back.paintLayer == 8);
    CHECK(rulesText(back).find("glow 3 4") != std::string::npos);
}

void testRules() {
    const PlaceSite s = hill();
    const Items a = place(none(), s);
    CHECK(a.size() > 1700 && a.size() <= 2500); // 0.25 a square meter on 10000, less what stood too close
    std::printf("density 0.25: %.3f\n", static_cast<double>(a.size()) / 10000.0);
    CHECK(same(a, place(none(), s)));
    bool apart = true;
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = i + 1; j < a.size(); ++j) {
            const Vec3 d = a[i].position - a[j].position;
            apart &= d.x * d.x + d.z * d.z >= 0.99f; // half of a 2 m square
        }
    CHECK(apart);
    PlaceRules r = none();
    r.seed = 2;
    CHECK(!same(a, place(r, s)));
    r = none(), r.slope = true;
    CHECK(all(place(r, s), [](const auto& i) { return i.position.x <= 0.0f; }));
    r = none(), r.height = true, r.minHeight = 10, r.maxHeight = 20;
    CHECK(all(place(r, s), [](const auto& i) { return i.position.x >= 10.0f && i.position.x <= 20.0f; }));
    r = none(), r.paint = true, r.paintLayer = 1;
    CHECK(all(place(r, s), [](const auto& i) { return i.position.x < -25.0f; }));
    r = none(), r.noPaint = true, r.noPaintLayer = 1;
    CHECK(all(place(r, s), [](const auto& i) { return i.position.x >= -25.0f; }));
    r = none(), r.sink = 0.5f;
    CHECK(all(place(r, s), [](const auto& i) { return std::fabs(i.position.y + 0.5f * i.scale - std::max(i.position.x, 0.0f)) < 0.002f; }));

    PlaceSite t = hill();
    t.paths = {{{-50, 0, 0}, {50, 0, 0}}};
    r = none(), r.awayPaths = true, r.pathGap = 5;
    const Items away = place(r, t);
    CHECK(all(away, [](const auto& i) { return std::fabs(i.position.z) >= 5.0f; }));
    r = none(), r.nearPaths = true, r.pathReach = 5;
    CHECK(all(place(r, t), [](const auto& i) { return std::fabs(i.position.z) < 5.0f; }));
    // The road moves a little: whatever isn't near it stays exactly where it was
    r = none(), r.awayPaths = true, r.pathGap = 5;
    PlaceSite moved = t;
    moved.paths[0][1].z = 4;
    const auto far = [](Items v) { std::erase_if(v, [](const auto& i) { return std::fabs(i.position.z) < 14.0f; }); return v; };
    CHECK(same(far(away), far(place(r, moved))));

    t = hill();
    const f32 turn = 3.14159265f / 8.0f; // 45 degrees around y
    t.objects = {footprint({{-25, 0, 0}, {0, std::sin(turn), 0, std::cos(turn)}, {10, 4, 10}}, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}),
                 footprint({{-25, 50, 30}, {}, {10, 4, 10}}, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f})}; // high above the ground
    CHECK(distanceTo(t.objects[0], -25, 0) == 0.0f && std::fabs(distanceTo(t.objects[0], -25, 10) - 2.929f) < 0.01f);
    r = none(), r.awayObjects = true, r.objectGap = 1;
    const Items built = place(r, t);
    CHECK(all(built, [](const auto& i) { return std::fabs(i.position.x + 25) + std::fabs(i.position.z) > 8.0f; }));
    CHECK(std::any_of(built.begin(), built.end(), [](const auto& i) { return std::fabs(i.position.x + 25) < 4 && std::fabs(i.position.z - 30) < 4; }));

    t.water = {footprint({{20, 2, 0}, {}, {200, 6, 200}}, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f})}; // surface at 5
    r = none(), r.awayWater = true, r.waterGap = 1;
    CHECK(all(place(r, t), [](const auto& i) { return i.position.y >= 6.0f; }));
    t.spawns = {{-10, 0, 0}};
    t.layers = {{-30, 0, 0}};
    r = none(), r.awaySpawns = r.awayLayers = true, r.spawnGap = r.layerGap = 6;
    CHECK(all(place(r, t), [](const auto& i) { return std::hypot(i.position.x + 10, i.position.z) >= 6 && std::hypot(i.position.x + 30, i.position.z) >= 6; }));
    t.region = {{0, 0, 0}, {20, 0, 0}, {0, 0, 20}};
    CHECK(all(place(none(), t), [](const auto& i) { return i.position.x >= 0 && i.position.z >= 0 && i.position.x + i.position.z <= 20.01f; }));
    r = none(), r.clumps = true, r.clumpAmount = 1;
    const Items groups = place(r, s);
    CHECK(groups.size() > a.size() / 4 && groups.size() < a.size() * 3 / 4);

    PlaceDensity d;
    d.density = 9000;
    CHECK(placeByRules(none(), d, s, {}, {}, 100).tooMany);
    d.density = 1;
    CHECK(placeByRules(none(), d, s, {}, {}, 100).tooMany && placeByRules(none(), d, s, {}, {}, 100).items.empty());
    d.density = 0;
    CHECK(placeByRules(none(), d, s, {}, {}, 100).items.empty());
}

void testAgain() {
    const PlaceSite s = hill();
    const f32 cell = 2.0f;
    const Items first = place(none(), s);
    PlaceUpdate u = placeUpdate({}, placedBefore({}, {}, {}, 0), first);
    Items layer = updated({}, u), record = u.record;
    CHECK(same(layer, first) && u.remove.empty());

    // Nothing changed: nothing to do, also after both files were saved and read again
    const auto reread = [](const Items& v) { Items out; std::string error; readScatter(scatterText(v), out, error); return out; };
    const auto again = [&](const PlaceRules& r, f32 density) {
        const PlacedBefore b = placedBefore(layer, {}, record, cell);
        return placeUpdate(layer, b, place(r, s, density, b.byHand, b.cleared));
    };
    layer = reread(layer), record = reread(record);
    u = again(none(), 0.25f);
    CHECK(u.add.empty() && u.remove.empty());

    // By hand: one painted, a circle erased
    const ScatterInstance painted{{-20.5f, 0, 3.25f}, 1.0f, 1.5f};
    layer.push_back(painted);
    const size_t had = layer.size();
    eraseScatter(layer, {-30, 0, -30}, 6);
    const size_t erased = had - layer.size();
    CHECK(erased > 10);
    const auto hole = [](const auto& i) { return std::hypot(i.position.x + 30, i.position.z + 30) >= 5.0f; };
    const auto hasPainted = [&] { return std::count_if(layer.begin(), layer.end(), [&](const auto& i) { return i.position.x == painted.position.x && i.position.z == painted.position.z && i.scale == 1.5f; }); };
    const Items before = layer;
    u = again(none(), 0.25f);
    CHECK(u.add.empty() && u.remove.size() <= 1); // at most the one the painted one stands on
    layer = updated(layer, u), record = u.record;
    CHECK(static_cast<size_t>(std::count_if(record.begin(), record.end(), isCleared)) >= erased);
    u = again(none(), 0.25f);
    CHECK(u.add.empty() && u.remove.empty());

    // Other rules: the painted one and the hole are still there; then back to the first rules: the same as before
    PlaceRules steep = none();
    steep.slope = true;
    u = again(steep, 0.25f);
    CHECK(!u.remove.empty());
    layer = updated(layer, u), record = u.record;
    CHECK(hasPainted() == 1 && all(layer, [](const auto& i) { return i.position.x <= 0.0f; }) && all(layer, hole));
    layer = reread(layer), record = reread(record);
    u = again(none(), 0.25f);
    layer = updated(layer, u), record = u.record;
    CHECK(hasPainted() == 1 && all(layer, hole) && layer.size() + 1 >= before.size() && layer.size() <= before.size());
    // None wanted at all: only handwork is left
    const PlacedBefore b = placedBefore(layer, {}, record, cell);
    u = placeUpdate(layer, b, {});
    CHECK(updated(layer, u).size() == 1);
    // The record got lost: everything counts as handwork, and nothing is placed twice
    const PlacedBefore lost = placedBefore(layer, {}, {}, cell);
    u = placeUpdate(layer, lost, place(none(), s, 0.25f, lost.byHand, lost.cleared));
    CHECK(u.remove.empty() && u.add.size() <= erased + 2);
}

void testObjects() {
    Scene scene;
    Entity& l = scene.add(kKindScatter, "Trees/big");
    const u32 layerId = l.id;
    PlaceRules r;
    r.output = PlaceRules::Output::Solid;
    l.setField(kRulesField, rulesText(r));
    const Entity layer = l;
    const TextFields solid = defaultFields(kKindSolid), decoration = defaultFields(kKindDecoration);
    PlaceRules flat = none();
    const Items wanted = place(flat, hill(), 0.01f);
    for (const ScatterInstance& s : wanted) {
        Entity e = placedEntity(layer, r, "models/tree.glb", s, solid);
        e.id = scene.nextId++;
        scene.entities.push_back(e);
    }
    CHECK(wanted.size() > 50 && scene.entities.back().name == "tree" && scene.entities.back().folder == "Placed by rules/Trees-big #" + std::to_string(layerId));
    std::string error;
    Scene read;
    CHECK(readScene(writeScene(scene), read, error, nullptr)); // as it comes back from the file
    scene = read;
    const auto look = [&](std::vector<u32>& ids, Items& now, std::vector<u8>& changed) {
        ids = placedSet(scene, layerId), now.clear(), changed.clear();
        for (const u32 id : ids) {
            ScatterInstance s;
            changed.push_back(!placedInstance(scene, *scene.find(id), "models/tree.glb", solid, decoration, s));
            now.push_back(s);
        }
    };
    std::vector<u32> ids;
    Items now;
    std::vector<u8> changed;
    look(ids, now, changed);
    PlacedBefore b = placedBefore(now, changed, wanted, 10.0f);
    CHECK(ids.size() == wanted.size() && b.made.size() == ids.size() && b.cleared.empty() && b.byHand.empty());
    CHECK(placedBy(*scene.find(ids[0])) == layerId && placedBy(layer) == 0 && ruleLayers(scene) == std::vector<u32>{layerId});

    // One moved, one colored, one laid on its side, one deleted, one taken out of the folder
    scene.find(ids[0])->position.x += 3.0f;
    scene.find(ids[1])->color = 0xFF0000FF;
    scene.find(ids[2])->rotation = {0.5f, 0.5f, 0.5f, 0.5f};
    std::erase_if(scene.entities, [&](const Entity& e) { return e.id == ids[3]; });
    scene.find(ids[4])->folder = "Mine";
    look(ids, now, changed);
    b = placedBefore(now, changed, wanted, 10.0f);
    CHECK(b.byHand.size() == 3 && b.cleared.size() == 5 && b.made.size() == wanted.size() - 5);
    const Items next = place(flat, hill(), 0.01f, b.byHand, b.cleared);
    const PlaceUpdate u = placeUpdate(now, b, next);
    CHECK(u.add.empty() && u.remove.empty() && next.size() == wanted.size() - 5);
    CHECK(placeUpdate(now, b, next, true).remove.size() == b.made.size());
}

} // namespace

// Several models in a layer and instances leaning with the ground. The engine's asset tests expect the same numbers (scatter_mix)
void testMix() {
    const std::vector<ScatterModel> m = scatterModels("a.glb", 2.0f, "1 models/big rock.glb| 0 c.glb |d.glb|");
    CHECK(m.size() == 4 && m[0].weight == 2.0f && m[1].model == "models/big rock.glb" && m[2].weight == 0.0f && m[3].model == "d.glb" && m[3].weight == 1.0f);
    CHECK(scatterModelsText(m) == "1 models/big rock.glb|0 c.glb|1 d.glb" && scatterModels("a.glb", 2.0f, scatterModelsText(m)).size() == 4);
    CHECK(scatterModels("a.glb", 1.0f, "").size() == 1 && scatterPick(scatterModels("a.glb", 0.0f, ""), {1, 2, 3}) == 0);
    std::string picks;
    for (int i = 0; i < 12; ++i) picks += static_cast<char>('0' + scatterPick(m, {static_cast<f32>(i) * 1.7f, 0, -3.25f}));
    CHECK(picks == "030300003003");
    size_t count[4] = {};
    for (int x = 0; x < 100; ++x)
        for (int z = 0; z < 100; ++z) ++count[scatterPick(m, {x * 0.37f, 0, z * 0.41f})];
    CHECK(count[0] > 4700 && count[0] < 5300 && count[1] > 2300 && count[1] < 2700 && count[2] == 0 && count[3] > 2300 && count[3] < 2700);
    // The height says nothing, and neither does what the file's three decimals leave out
    for (int i = 0; i < 200; ++i) {
        const Vec3 p{i * 0.0625f - 5.0f, 0, i * 0.3331f};
        std::vector<ScatterInstance> back;
        std::string error;
        readScatter(scatterText({{p, 0, 1}}), back, error);
        CHECK(scatterPick(m, p) == scatterPick(m, back[0].position) && scatterPick(m, p) == scatterPick(m, {p.x, 7, p.z}));
    }

    // A ramp rising along +x by one meter a meter
    Heightmap ramp = flatHeightmap(33, 0);
    for (u32 z = 0; z < 33; ++z)
        for (u32 x = 0; x < 33; ++x) ramp.samples[z * 33 + x] = static_cast<u16>(x * 65535 / 32);
    const ScatterGround ground{&ramp, {0, 8, 0}, {16, 16, 16}}; // heights 0..16 over x -8..8
    const ScatterInstance on{{0, 8, 0}, 1.0f, 1.0f};
    const f32 d = 0.70710678f;
    Vec3 up = scatterUp(&ground, 1, on, 1.0f);
    CHECK(std::fabs(up.x + d) < 0.01f && std::fabs(up.y - d) < 0.01f && std::fabs(up.z) < 0.001f);
    const Vec3 half = scatterUp(&ground, 1, on, 0.5f);
    CHECK(half.x < -0.3f && half.x > -0.45f);
    CHECK(scatterUp(&ground, 1, on, 0.0f).y == 1.0f && scatterUp(&ground, 1, {{0, 9, 0}, 0, 1}, 1).y == 1.0f && // on a roof above it
          scatterUp(&ground, 1, {{0, 5, 0}, 0, 1}, 1).y == 1.0f && scatterUp(&ground, 1, {{40, 8, 0}, 0, 1}, 1).y == 1.0f);
    const Quat q = scatterRotation(up, on.yaw);
    const Vec3 top = rotate(q, {0, 1, 0});
    CHECK(std::fabs(top.x - up.x) < 1e-4f && std::fabs(top.y - up.y) < 1e-4f && std::fabs(top.z - up.z) < 1e-4f);
    CHECK(std::fabs(2.0f * std::atan2(q.y, q.w) - on.yaw) < 1e-4f); // the turn reads back
    CHECK(std::fabs(scatterRotation({0, 1, 0}, 1.0f).y - std::sin(0.5f)) < 1e-6f);

    // An object a run leaned is still the run's; turned by hand it is handwork; on reshaped ground it is the run's again
    Scene scene;
    Entity layer;
    layer.id = 1, layer.name = "Rocks", layer.kind = kKindScatter;
    const TextFields solid{}, decoration{};
    Entity object = placedEntity(layer, PlaceRules{}, "a.glb", on, solid, up);
    object.id = 2;
    scene.entities = {object};
    const PlacedLean lean{&ground, 1, 1.0f, 0.0f};
    ScatterInstance got;
    CHECK(placedInstance(scene, object, "a.glb", solid, decoration, got, lean) && std::fabs(got.yaw - 1.0f) < 1e-4f);
    CHECK(!placedInstance(scene, object, "a.glb", solid, decoration, got)); // a run without leaning would not have turned it
    Entity turned = object;
    turned.rotation = scatterRotation({0, 1, 0}, 1.0f);
    CHECK(!placedInstance(scene, turned, "a.glb", solid, decoration, got, lean));
    Heightmap flat = flatHeightmap(33, 20000);
    const ScatterGround reshaped{&flat, {0, 8, 0}, {16, 16, 16}};
    CHECK(placedInstance(scene, object, "a.glb", solid, decoration, got, {&reshaped, 1, 1.0f, 0.0f}));
}

int main() {
    testText();
    testRules();
    testAgain();
    testMix();
    testObjects();
    if (!g_failures) std::printf("place rules ok\n");
    return g_failures != 0;
}
