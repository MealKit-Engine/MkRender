#pragma once

#include "SceneEdit.h"

#include <mkrender/Terrain.h>

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Placement rules of a scatter layer: "trees on gentle slopes, none near paths". The rules are one line of text in the layer's `rules`
// field (the engine keeps it and doesn't read it). Where things go depends only on the rules and the scene: each square of a grid fixed to
// the world has one random spot of its own, so a change in one corner of the level leaves the rest as it was.
//
// Running again never takes away handwork. What the last run made is written down in a second scatter file (the layer's `placed` field):
//   - in the layer but not written down: painted by hand, or moved there. It stays
//   - written down but not in the layer: erased by hand, or moved away. The spot stays empty from then on (a "cleared spot")
// No window, no GPU.
namespace mkrender::tool {

inline constexpr const char* kRulesField = "rules";   // the text below
inline constexpr const char* kPlacedField = "placed"; // .scatter file of what the last run made

struct PlaceRules {
    enum class Output : u8 { Looks, Solid, Decoration }; // instances of the layer, or objects of the scene
    Output output = Output::Looks;
    bool terrainOnly = true; // else on top of whatever is there: floors, roofs, rocks

    // Each rule is on or off and keeps its numbers
    bool slope = true;
    f32 minSlope = 0.0f, maxSlope = 30.0f; // degrees from level
    bool height = false;
    f32 minHeight = 0.0f, maxHeight = 10.0f; // world y
    bool paint = false;
    int paintLayer = 1; // 1..8: only where this ground layer is painted (thinner where it fades)
    bool noPaint = false;
    int noPaintLayer = 2; // 1..8: not where this one is
    bool awayPaths = true;
    f32 pathGap = 3.0f; // m
    bool nearPaths = false;
    f32 pathReach = 10.0f; // only this close to a path
    bool awayObjects = true;
    f32 objectGap = 1.0f;
    bool awayWater = true;
    f32 waterGap = 0.3f; // higher than the surface by this, where there is water
    bool awaySpawns = true;
    f32 spawnGap = 3.0f;
    bool awayLayers = false;
    f32 layerGap = 1.0f; // from what the scatter layers above this one hold
    bool clumps = false;
    f32 clumpAmount = 0.7f, clumpSize = 12.0f; // 0 even .. 1 bare ground between the groups; m from group to group
    u32 inside = 0;    // id of a closed path or a box object, 0: everywhere
    f32 sink = 0.0f;   // m into the ground, times the size
    u32 seed = 1;

    // The last run, for telling apart what it made (empty before the first)
    bool ran = false;
    bool ranObjects = false;
    f32 ranCell = 0.0f;
    std::string ranModel; // what it placed, as the caller names it

    std::string others; // words of a newer version, kept
    bool operator==(const PlaceRules&) const = default;
};
std::string rulesText(const PlaceRules& rules); // never empty
bool parseRules(std::string_view text, PlaceRules& out); // false: no rules (empty text)

// ---------------------------------------------------------------- Where things may go
struct PlaceGround {
    f32 y = 0.0f;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    bool terrain = false;
    int object = -1; // index in PlaceSite::objects of what it is the top of
    std::array<f32, 8> layers{1.0f, 0, 0, 0, 0, 0, 0, 0}; // ground layer weights, 0..1
};
// What something covers, seen from above
struct Footprint {
    std::vector<Vec3> outline; // convex, x/z
    f32 bottom = 0.0f, top = 0.0f;
    Vec3 lo, hi; // of the outline
};
Footprint footprint(const Transform& world, Vec3 lo, Vec3 hi); // of a box in the object's own space
f32 distanceTo(const Footprint& f, f32 x, f32 z);              // 0 inside

struct PlaceSite {
    Vec3 lo, hi; // x/z: where to look
    std::function<bool(f32 x, f32 z, PlaceGround& out)> ground;
    std::vector<std::vector<Vec3>> paths;
    std::vector<Footprint> objects, water;
    std::vector<Vec3> spawns, layers;
    std::vector<Vec3> region; // x/z outline the spots must be in; empty: none
};

struct PlaceDensity {
    f32 density = 0.5f; // per m2
    f32 minScale = 0.8f, maxScale = 1.2f;
    bool randomYaw = true;
    f32 cell() const;     // side of a grid square, m
    f32 spacing() const { return cell() * 0.5f; } // no two closer than this
};

enum class PlaceNo : u8 { Region, Clumps, Paths, Objects, Water, Spawns, Layers, Ground, Slope, Height, Paint, Crowded, ByHand, Count };
struct PlaceResult {
    std::vector<ScatterInstance> items;
    std::array<size_t, static_cast<size_t>(PlaceNo::Count)> no{}; // spots each rule turned down (the first that did)
    size_t spots = 0;
    bool tooMany = false; // over the limits below: nothing was placed
};
inline constexpr size_t kMaxPlaceSpots = 2000000, kMaxPlacedLooks = 100000, kMaxPlacedObjects = 2000;

// taken: things placed by hand, nothing goes right on top of them. cleared: spots emptied by hand, their yaw is a radius
PlaceResult placeByRules(const PlaceRules& rules, const PlaceDensity& density, const PlaceSite& site, const std::vector<ScatterInstance>& taken,
                         const std::vector<ScatterInstance>& cleared, size_t limit);

// ---------------------------------------------------------------- Running again
// Who made what. `now`: what the layer (or its set of objects) holds; changed[i] (may be empty): edited by hand in another way
struct PlacedBefore {
    std::vector<size_t> made;             // indices in `now` that the last run made and nobody touched
    std::vector<ScatterInstance> byHand;  // the rest of `now`
    std::vector<ScatterInstance> cleared; // spots emptied by hand, older ones first
};
PlacedBefore placedBefore(const std::vector<ScatterInstance>& now, const std::vector<u8>& changed, const std::vector<ScatterInstance>& record, f32 lastCell);
// A cleared spot is written down as an instance of size 0
bool isCleared(const ScatterInstance& s);

struct PlaceUpdate {
    std::vector<size_t> remove; // indices in `now`, ascending
    std::vector<ScatterInstance> add;
    std::vector<ScatterInstance> record; // to write down
};
// What is made already and still wanted stays as it is. renew: all of it is made again (another model)
PlaceUpdate placeUpdate(const std::vector<ScatterInstance>& now, const PlacedBefore& before, const std::vector<ScatterInstance>& wanted, bool renew = false);

// ---------------------------------------------------------------- Objects
std::string placedFolder(const Entity& layer);
std::vector<u32> placedSet(const Scene& scene, u32 layerId); // the objects in that folder (also after the layer was renamed)
// Id of the layer whose set the object is in, by its folder alone; 0: none
u32 placedBy(const Entity& e);
// up: the way it stands (mkrender::scatterUp, for a layer whose instances lean with the ground)
Entity placedEntity(const Entity& layer, const PlaceRules& rules, const std::string& model, const ScatterInstance& at, TextFields fields, Vec3 up = {0.0f, 1.0f, 0.0f}); // id 0
// How the objects of a run lean, for telling apart what was turned by hand
struct PlacedLean {
    const ScatterGround* grounds = nullptr;
    size_t count = 0;
    f32 align = 0.0f, sink = 0.0f;
};
// The object as an instance. false: it was turned, stretched or otherwise changed in a way an instance can't be. A lean the terrain under
// it doesn't ask for is handwork, unless the object no longer sits on that terrain: then the ground was reshaped after the run
bool placedInstance(const Scene& scene, const Entity& e, const std::string& model, const TextFields& solid, const TextFields& decoration, ScatterInstance& out,
                    const PlacedLean& lean = {});

// Scatter layers with rules in the order they are run
std::vector<u32> ruleLayers(const Scene& scene);

} // namespace mkrender::tool
