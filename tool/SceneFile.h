#pragma once

#include "mkrender/Math.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

// A MealKit project's .scene file (text format "scene" 6), read and written the way the engine's scene module does
// (modules/scene Scene.cpp: same keys, order, float text and field lines), so the engine and the editor read what this writes.
// Field values of object kinds stay text: game kinds' fields survive without the game's code.
namespace mkrender::tool {

inline constexpr unsigned kSceneFormatVersion = 6; // 6: layer, prefab and override lines (only this editor uses them)
inline constexpr unsigned kPrefabFormatVersion = 2; // 2: the same lines, for prefabs made of other prefabs

inline constexpr const char* kKindSolid = "solid";
inline constexpr const char* kKindDecoration = "decoration";
inline constexpr const char* kKindSpawn = "spawn";
inline constexpr const char* kKindProbe = "reflection_probe";
inline constexpr const char* kKindPointLight = "point_light";
inline constexpr const char* kKindCamera = "virtual_camera";
inline constexpr const char* kKindScatter = "scatter";
inline constexpr const char* kKindReverb = "reverb_zone";
inline constexpr const char* kKindPostArea = "post_area"; // post settings inside a box (engine scene::PostAreaFields, Lights.h)
inline constexpr const char* kKindOccluder = "occluder"; // solid box that hides what is wholly behind it (engine scene::kTypeOccluder), draws nothing
inline constexpr const char* kKindGiVolume = "gi_volume"; // box with bounced light (engine scene::GiVolumeFields)
inline constexpr const char* kKindWater = "water"; // water volume (engine scene::WaterFields): a box, its top face the surface
inline constexpr const char* kKindTerrain = "terrain";
inline constexpr const char* kKindSprite = "sprite";
inline constexpr const char* kKindDecal = "decal"; // picture projected onto surfaces inside its box, along its y axis (engine scene::DecalFields, Lights.h)
inline constexpr const char* kKindEffect = "effect"; // particle effect placed in the level, plays as long as the level does (engine scene::EffectFields)
inline constexpr const char* kKindTilemap = "tilemap";
inline constexpr const char* kKindGroup = "group"; // holds other objects, nothing of its own; also stands for a placed scene (engine scene::kTypeGroup, SubScene.h)
inline constexpr const char* kKindPath = "path"; // ordered points an AI patrols (engine scene::PathFields: closed, points "x y z; x y z" in the object's own space)

using TextFields = std::vector<std::pair<std::string, std::string>>; // (path, value text) in file order

// An object's `material` field, "<model file>.glb#<material name>" (engine scene::kMaterialField, view only): that material replaces
// the materials of its model. Returns the file ("" when the text isn't of that form), name gets the rest
std::string materialFile(const std::string& material, std::string* name = nullptr);
// The field may also name a material instance file ("materials/red.material", MaterialFile.h)
bool isMaterialInstance(const std::string& material);

// Where an object placed from a prefab comes from (Prefab.h). Everything it has is still in its own lines, so it plays without the prefab
struct PrefabLink {
    u32 instance = 0; // shared by the objects placed together: the id one of them got
    u32 item = 0;     // the object's id in the prefab file
    std::string file; // relative to assets; empty: not from a prefab
    explicit operator bool() const { return !file.empty(); }
    std::string text() const; // "<instance> <item> <file>"
    static bool parse(const std::string& text, PrefabLink& out);
};

struct Entity {
    u32 id = 0;
    u32 parent = 0; // 0 = top level; position/rotation/scale are parent-relative
    std::string name;
    std::string kind = kKindSolid;
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    u32 color = 0xFFC8C8C8; // RGBA8 sRGB (mkrender::rgba layout)
    u32 flags = 0;          // mkrender kInstance* bits
    std::string folder;     // scene tree folder ("Props/Trees"), editor only
    std::string layer;      // editor only; empty: the parent's layer
    PrefabLink prefab;
    std::vector<std::string> overrides; // what was changed after placing: "position", "field:<path>", "removed:<item>"
    std::string model;      // glTF relative to assets; a box if empty
    TextFields fields;

    bool is(const char* k) const { return kind == k; }
    std::string field(const std::string& key) const;
    void setField(const std::string& key, const std::string& value);
    bool hasOverride(const std::string& name) const; // is `name` one of the overrides
};

struct Environment {
    Vec3 sunDirection{0.4f, 0.8f, 0.3f};
    Vec3 sunColor{1.0f, 0.95f, 0.85f};
    Vec3 skyColor{0.18f, 0.36f, 0.85f};
    Vec3 groundColor{0.20f, 0.17f, 0.14f};
    Vec3 fogColor{0.55f, 0.70f, 0.95f};
    f32 fogDensity = 0.003f;
    std::string hdri;
    f32 hdriIntensity = 1.0f;
    f32 hdriRotation = 0.0f; // degrees
    TextFields post;         // "post <field> <value>" lines, every PostFields field in declaration order
    std::string postValue(const std::string& key) const;
    void setPost(const std::string& key, const std::string& value);
};

struct Scene {
    std::vector<Entity> entities;
    Environment environment;
    u32 nextId = 1;

    Entity& add(const std::string& kind, const std::string& name);
    Entity* find(u32 id);
    const Entity* find(u32 id) const;
    int indexOf(u32 id) const;
};

struct Transform {
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

Quat mul(Quat a, Quat b); // a then... same as the engine's a * b (b applied first)
Quat normalizeQuat(Quat q);
Transform worldTransform(const Scene& scene, const Entity& e);
void setWorldTransform(const Scene& scene, Entity& e, const Transform& world);
bool isDescendant(const Scene& scene, u32 id, u32 ancestor);
std::vector<u32> subtree(const Scene& scene, u32 id);

// Text of the file (also the "edited" check)
std::string writeScene(const Scene& scene);
// One entity as the writer writes it ("entity" ... "end", no blank line before): what a co-edit create op carries
std::string entityBlock(const Entity& e);
// The lines the writer writes for an entity (without "id") and for the environment, as (key, value text): keys "name", "position", "field <path>", "post <name>"
// Lines that are left out when empty (parent, folder, model, hdri...) are not in the list
std::vector<std::pair<std::string, std::string>> entityLines(const Entity& e);
std::vector<std::pair<std::string, std::string>> environmentLines(const Environment& env);
bool readScene(const std::string& text, Scene& out, std::string& error, std::vector<std::string>* warnings);
bool loadScene(const std::string& path, Scene& out, std::string& error, std::vector<std::string>* warnings);
// Written next to the file, then moved over it: no half-written file if the disk fills up
bool replaceFile(const std::string& path, const std::string& text, std::string& error);
bool saveScene(const std::string& path, const Scene& scene, std::string& error);

// Prefabs (assets/prefabs/*.prefab, "@format prefab 2": entity blocks only), like the engine's scene::savePrefab/placePrefab:
// roots (with children) in world coordinates relative to the first root's x/z, ids renumbered from 1; placing adds copies with new ids.
// Links to the prefab and what happens when it changes: Prefab.h
std::string writePrefab(const Scene& scene, const std::vector<u32>& roots);
std::string writePrefab(const std::vector<Entity>& entities); // as they are
bool readPrefab(std::string text, Scene& out, std::string& error, std::vector<std::string>* warnings = nullptr);
bool loadPrefab(const std::string& path, Scene& out, std::string& error);
// ids: the new ids of the prefab's entities in order (a session hands out ids from its blocks); empty: the scene's next free ids.
// file: the objects are linked to it; empty: plain copies. Returns the new root ids
std::vector<u32> placePrefab(Scene& scene, const Scene& prefab, const Transform& at, const std::vector<u32>& ids = {}, const std::string& file = {});
// The objects and what is under them, ids renumbered from 1, the roots in world coordinates at the top level (copy and paste)
std::vector<Entity> copyOut(const Scene& scene, const std::vector<u32>& roots);
// Copies of objects of `from` (with their new ids): one that holds every object of a prefab instance is an instance of its own,
// a part of one is plain objects
void relinkCopies(std::vector<Entity>& copies, const Scene& from);
Transform combineTransforms(const Transform& parent, const Transform& local);

std::string floatText(f32 v);           // shortest text that reads back to the same float, -0 as 0 (the engine's text::writeFloats)
std::string floatsText(const f32* v, int count);
// "#RRGGBB" / "#RRGGBBAA" (reflect Color fields) <-> linear-free sRGB bytes
bool parseColorText(const std::string& text, u8 rgba[4]);
std::string colorText(const u8 rgba[4]);

// One field of a kind from the object kinds file (MealKit-Contract "Object kinds")
struct KindField {
    std::string path;    // scene field key ("a.b", "a[2]")
    std::string type;    // bool int uint float enum vec3 quat string seconds color row id text
    std::string value;   // default text
    std::string label;   // display name without hints
    std::string hint;    // "gizmo=radius" parts after '|'
    std::vector<std::string> enumNames;
    bool view = false, readOnly = false;
};

// Object kinds: the built-in ones (the engine's scene::builtinTypes), replaced by the project's build/editor/kinds.txt when it exists
struct KindInfo {
    std::string name;
    std::string label;
    bool marker = false;   // a point in space (spawn, light, camera): drawn as an icon here
    bool area = false;     // a box volume (probe, reverb zone): drawn as lines here
    bool cosmetic = false; // no effect on game results
    bool game = false;     // declared by the game (MEALKIT_OBJECT)
    std::vector<KindField> fields; // empty without the kinds file
};
const std::vector<KindInfo>& kinds();
const KindInfo* findKind(const std::string& name);
const KindField* findKindField(const std::string& kind, const std::string& path);
// Reads an "object-kinds 1" file and uses its kinds (false: kinds unchanged). resetKinds goes back to the built-in list
bool loadKinds(const std::string& path, std::string& error);
void resetKinds();
// The project's kinds come from an engine from before `group` objects (it draws a box for one): adds the kind to the list, true
bool addGroupKind();
// The same for placed particle effects. True: the engine that wrote the kinds file doesn't play them
bool addEffectKind();
// Tilemap objects (engine scene::TilemapFields, same text format): cells are tokens row by row from the top, "." empty
struct TileGrid {
    int width = 16, height = 9;
    int columns = 1, rows = 1; // the sheet
    f32 cellSize = 1.0f;
};
TileGrid tileGrid(const Entity& e); // clamped values read from the entity's fields
std::vector<int> parseTileCells(const std::string& text, int width, int height); // width * height tile numbers, -1 empty
std::string formatTileCells(const std::vector<int>& tiles, int width, int height);
std::set<int> parseSolidTiles(const std::string& text);  // "3 5 8-11"
std::string formatSolidTiles(const std::set<int>& tiles); // ranges written short

// Default field lines of a new object of the kind (from the kinds file, else the built-in defaults; empty for kinds without fields)
TextFields defaultFields(const std::string& kind);
// A path object's points text ("x y z; x y z"); a piece without three numbers is skipped
std::vector<Vec3> parsePathPoints(const std::string& text);
std::string formatPathPoints(const std::vector<Vec3>& points);
// The Catmull-Rom curve the engine builds for a smooth path (scene::smoothPathPoints: same formula, steps clamped to 2..32)
std::vector<Vec3> smoothPathPoints(const std::vector<Vec3>& control, bool closed, int steps);

} // namespace mkrender::tool
