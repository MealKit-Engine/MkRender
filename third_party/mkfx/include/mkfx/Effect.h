#pragma once

// One particle effect = assets/effects/<name>.fx ("@format effect 2", engine docs/DECISIONS.md "The effect file gets a format 2" and
// "Effect format 2 as written"). This library is the format and the particle update of both MkFx and the engine (module-feedback), which
// vendors it in third_party/mkfx, so the preview and the game can't differ. No engine headers here.
//
//   @format effect 2
//   param power 1 0 3              <- a number (or a color) a game may set by name: name, default, and the slider's range
//   priority 2                     <- effect lines (priority, cap, reach): only written when they aren't the default
//
//   emitter sparks                 <- one block per emitter; only fields that differ from the default are written
//     count 40 * power             <- "* <param>" multiplies a value by a parameter
//     size 0 0.1, 0.3 0.4 smooth, 1 0      <- a curve over the particle's life: place, value and how it goes on to the next point
//     rateOverTime 0 0, 0.2 1, 1 0         <- a curve over the emitter's duration that `rate` is multiplied by
//     bursts 0 8, 0.5 3 every 0.25 x4 50%  <- seconds and count; again every so often (without xN: to the end of the duration), by chance
//     gravity 4 | 9                <- between two curves (or numbers): each particle takes its own mix
//     color 0 #FFF0C0, 1 #FF501400
//   base fire                      <- starts as another effect: the blocks below change its emitters of the same name or add new ones,
//   drop smoke                        `drop` leaves one out, `order` says the drawing order when it isn't the base's
//
//   emitter puffs
//     from sparks                  <- played by the particles of another emitter, here where each one hits something
//     when collision
//     graph                        <- a node graph: its particles' own behavior (mkfx/Graph.h has the nodes and what they do)
//       node 1 step 400 0          <- number, kind, and its place on the canvas
//       node 2 swirl 100 0
//       set 2 scale 0.5            <- a number typed on a pin, or the node's own value, curve, gradient or text
//       link 2.vector 1.force      <- from an output to an input
//
// Format 1 (one emitter, its fields without a block) is still read and becomes one emitter named "main" that gives the same particles.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace mkfx {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool operator==(const Vec3&) const = default;
};
// A rotation, like the engine's Quat
struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
    bool operator==(const Quat&) const = default;
};

// RGBA8 packed like the engine's Color: r in the low byte, a in the high byte
struct Color {
    uint32_t value = 0xFFFFFFFFu;
    static constexpr Color rgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        return {static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(a) << 24)};
    }
    uint8_t r() const { return static_cast<uint8_t>(value); }
    uint8_t g() const { return static_cast<uint8_t>(value >> 8); }
    uint8_t b() const { return static_cast<uint8_t>(value >> 16); }
    uint8_t a() const { return static_cast<uint8_t>(value >> 24); }
    bool operator==(const Color&) const = default;
};

// How a curve goes from a point to the next one
enum class Ease : uint8_t { Linear, Smooth, In, Out, Hold };
inline constexpr const char* kEaseNames[] = {"linear", "smooth", "in", "out", "hold"};
float eased(Ease ease, float t); // t and the result: 0..1

// A point of a curve. at: its place, 0..1 of the particle's life, each point after the one before
template <class V>
struct Key {
    float at = 0.0f;
    V value{};
    Ease ease = Ease::Linear;
    bool operator==(const Key&) const = default;
};

// A value over a particle's life. One point: always that value. Before the first and after the last point it stays.
// to: a second curve; each particle then has its own fixed mix of the two (empty: every particle takes keys)
template <class V>
struct Track {
    std::vector<Key<V>> keys, to;
    Track() = default;
    Track(V constant) : keys{{0.0f, constant, Ease::Linear}} {}
    Track(std::initializer_list<Key<V>> points) : keys(points) {}
    bool constant() const { return keys.size() == 1 && to.empty(); }
    bool random() const { return !to.empty(); }
    bool operator==(const Track&) const = default;
};
using Curve = Track<float>;
using Gradient = Track<Color>;
using CurveKey = Key<float>;
using ColorKey = Key<Color>;

float sample(const std::vector<CurveKey>& keys, float at);
Color sample(const std::vector<ColorKey>& keys, float at);
// mix: 0..1, the particle's place between keys and to
float sample(const Curve& curve, float at, float mix);
Color sample(const Gradient& gradient, float at, float mix);
uint32_t mixColor(Color a, Color b, float t); // per channel in sRGB bytes

enum class Blend : uint32_t { Add, Alpha, Multiply };
// What a particle is drawn as. Ribbon: a band through the particles in the order of their birth (those of one particle's `from` emitter make a band each).
// Beam: a line from each particle to a point. Distortion: it bends the picture behind it
enum class Draw : uint32_t { Sprite, Stretched, Ribbon, Beam, Mesh, Distortion };
enum class Sort : uint32_t { Birth, Distance };
// Which way a sprite faces. Flat: it lies across the emitter's `direction`, so with the default on the ground
enum class Facing : uint32_t { Camera, Flat };
enum class FrameStart : uint32_t { First, Random };
enum class YesNo : uint32_t { No, Yes };
// Where particles start. All but the sphere lie across Emitter::direction: a cone's disc, a ring's circle
enum class Shape : uint32_t { Sphere, Cone, Box, Ring, Edge, Mesh };
enum class Loop : uint32_t { No, Yes };
enum class Space : uint32_t { World, Local };
// What starts an emitter: the effect itself, or a moment of each particle of the emitter `from`
enum class When : uint32_t { Birth, Death, Collision };
enum class Collide : uint32_t { None, Floor, World };

// "<seconds> <count> [every <seconds> [x<times>]] [<percent>%]": more particles at a moment of the emitter's duration, again and again, or by chance
struct Burst {
    float at = 0.0f;
    uint32_t count = 0;
    float every = 0.0f;    // 0: once. Else again after this long (kMinBurstEvery or more), as long as that is before the end of the duration
    uint32_t times = 0;    // with `every`: at most this often in all (0: until the duration is over)
    float chance = 100.0f; // percent that it happens, thrown each time
    bool operator==(const Burst&) const = default;
};

// "<field> <value> * <param>": the emitter's field times an effect's parameter
struct Binding {
    std::string field, param;
    bool operator==(const Binding&) const = default;
};

// A shape in the way of an emitter's particles, placed from the effect's place and turning with it. They bounce off it (the emitter's `bounce`,
// `friction` and `hitLoss`) or, with `kill`, are gone where they touch it
struct Collider {
    enum class Shape : uint8_t { Plane, Sphere, Box };
    Shape shape = Shape::Plane;
    Vec3 at;                        // Plane: a point of it; Sphere and Box: the middle
    Vec3 size{0.0f, 1.0f, 0.0f};    // Plane: the normal, toward the side particles stay on; Box: its sides; Sphere: x is the radius
    bool kill = false;
    bool operator==(const Collider&) const = default;
};
inline constexpr const char* kColliderNames[] = {"plane", "sphere", "box"};

// How a mesh particle is turned. Tumble: about an axis of its own. Fixed: as `meshAngle` says, spinning about the effect's up. Velocity: the
// model's up points the way it moves
enum class Orient : uint32_t { Tumble, Fixed, Velocity };

// A node graph of an emitter: what its particles do beyond the fields below. Only the data; mkfx/Graph.h has the kinds of nodes and turns a
// graph into the program that the simulation and the graphics card run
struct GraphNode {
    int id = 0; // above 0
    std::string kind;
    float x = 0.0f, y = 0.0f;   // on the canvas
    std::vector<Vec3> in;       // one per input pin: the numbers typed there, used while nothing is connected
    Vec3 value;                 // of a number, a vector or a color (0..1, sRGB)
    std::string text;           // a parameter's name, a formula, a note
    Curve curve;
    Gradient gradient;
    bool operator==(const GraphNode&) const = default;
};
struct GraphLink {
    int from = 0, out = 0, to = 0, in = 0; // node and pin
    bool operator==(const GraphLink&) const = default;
};
struct Graph {
    std::vector<GraphNode> nodes; // by number
    std::vector<GraphLink> links; // by the input they go to
    bool empty() const { return nodes.empty(); }
    bool operator==(const Graph&) const = default;
};

// One source of particles in an effect
struct Emitter {
    std::string name = "main";
    // Emission
    YesNo gpu = YesNo::No; // moved by the graphics card where the game can (Simulation::gpu, gpuProblem)
    uint32_t count = 24; // at the start (of every round, when it loops)
    float delay = 0.0f;
    float rate = 0.0f;     // per second, for `duration`
    std::vector<Burst> bursts; // in the order of their time, within `duration`
    Curve rateOverTime{1.0f};  // over `duration` (0..1 of it, not of a particle's life): `rate` times this
    float distance = 0.0f; // per meter the effect moves
    float duration = 1.0f;
    Loop loop = Loop::No;
    float prewarm = 0.0f;  // starts as if it had run this long
    std::string from;      // the emitter whose particles play this one (empty: the effect does)
    When when = When::Death;
    float lifetime = 0.6f;
    float lifetimeRandom = 0.3f;
    Shape shape = Shape::Sphere;
    float radius = 0.1f;
    Vec3 shapeSize{1.0f, 1.0f, 1.0f}; // Box: its sides; Edge: from one end to the other
    std::string shapeMesh;            // Mesh: a model's file (Simulation::setMeshes)
    Vec3 direction{0.0f, 1.0f, 0.0f};
    float spread = 0.6f;
    Vec3 offset;          // of this emitter's place from the effect's (m), turning with it
    float arc = 360.0f;   // degrees around `direction` that particles start in (sphere, cone, ring)
    float shell = 0.0f;   // 0: anywhere inside the sphere or the cone's disc, 1: only on its surface or rim
    // Motion
    float speed = 4.0f;
    float speedRandom = 0.5f;
    Curve speedScale{1.0f}; // over the particle's life: the share of its velocity that moves it
    Curve orbit{0.0f};      // turns per second around the emitter's axis (`direction`)
    Curve radial{0.0f};     // m/s away from the emitter's place (below 0: toward it)
    Curve gravity{6.0f};
    Curve drag{2.0f};
    Space space = Space::World;
    float inherit = 0.0f; // share of the velocity of the effect (or of the particle that played this emitter)
    Vec3 wind;            // m/s; drag pulls to it
    float vortex = 0.0f;  // m/s2 around the direction
    float attract = 0.0f; // m/s2 to attractTo
    Vec3 attractTo;       // from the effect's place
    float noise = 0.0f;   // m/s2, curl noise
    float noiseSize = 1.0f, noiseSpeed = 0.5f;
    Collide collide = Collide::None;
    float floor = 0.0f; // Collide::Floor: its height above the effect
    float bounce = 0.4f, friction = 0.2f, hitLoss = 0.0f;
    std::vector<Collider> colliders; // shapes in the way, besides `collide`
    Graph graph; // what a pin of its results isn't connected to stays as the fields here say
    // Look
    Draw draw = Draw::Sprite;
    Facing facing = Facing::Camera; // Sprite
    float stretch = 0.05f;    // Stretched: seconds of its way
    Vec3 beamTo{0.0f, 3.0f, 0.0f}; // Beam: from the effect's place, until the game says another (Simulation::aim)
    float beamNoise = 0.0f;   // Beam: how far it strays (m)
    uint32_t beamParts = 12;
    std::string model;        // Mesh: a model's file; size 1 is the model as it is
    Orient orient = Orient::Tumble; // Mesh
    Vec3 meshAngle;           // Mesh: degrees the model is turned by about X, then Y, then Z, before anything else
    float distort = 0.03f;    // Distortion: share of the screen height; below 0 it pulls in
    float distortRing = 0.0f; // Distortion: 0 the whole disc, else a ring this share of its radius wide
    float distortWobble = 0.0f;
    std::string texture;      // a picture's file
    uint32_t columns = 1, rows = 1; // cells of a flipbook, row by row
    float fps = 0.0f;         // cells per second; 0: all of them once over the life
    YesNo frameBlend = YesNo::No;
    FrameStart frameStart = FrameStart::First;
    float pictureLength = 0.0f; // Ribbon and Beam: meters of one picture along it (0: one over all of it)
    YesNo lit = YesNo::No;
    std::string shader;       // assets/shaders/<name>.particle.hlsl
    Curve size{{0.0f, 0.25f}, {1.0f, 0.05f}}; // a sprite's width (and height, while `aspect` is 1)
    Curve aspect{1.0f};       // Sprite: its height is `size` times this
    Gradient color{{0.0f, Color::rgb(255, 220, 140)}, {1.0f, Color::rgb(255, 80, 20, 0)}};
    float softness = 0.6f;
    float softDepth = 0.0f;
    Curve spin{0.0f};
    YesNo upright = YesNo::No; // starts as its picture is drawn, not turned by chance
    float angle = 0.0f;        // degrees an upright one is turned by at its birth
    float speedRange = 10.0f;  // m/s at which the two below are at their end
    Curve sizeBySpeed{1.0f};   // over the particle's speed (0 to speedRange): its size times this
    Gradient colorBySpeed{Color{}}; // and its color times this
    Blend blend = Blend::Add;
    Sort sort = Sort::Birth;
    float light = 0.0f; // each particle gives light: strength
    float lightRange = 3.0f;

    std::vector<Binding> bindings;
    std::string comment; // "# ..." lines of the file about this emitter, kept when it is saved (written above the block)

    bool operator==(const Emitter&) const = default;
};

// A named value of the effect. A number has a range for sliders (lo < hi; equal: none), a color multiplies per channel
struct Param {
    std::string name;
    bool isColor = false;
    float value = 1.0f, lo = 0.0f, hi = 0.0f;
    Color color;
    bool operator==(const Param&) const = default;
};

struct Effect {
    std::string comment; // like Emitter::comment: the lines above the first emitter
    std::vector<std::string> tags; // "tags fire loud": to find it in a tool
    std::string base; // the effect this one starts from. The values below already have the base's in them; write() leaves out what is equal
    std::vector<Param> params;
    int32_t priority = 0; // when there are too many particles, the ones of a lower priority go first
    uint32_t cap = 0;     // the most particles of this effect at once, of all its plays (0: no limit)
    float reachFull = 0.0f, reachNone = 0.0f; // all particles up to the first distance (m), none from the second on (0 0: everywhere)
    std::vector<Emitter> emitters{Emitter{}};
    bool operator==(const Effect&) const = default;
};

const Param* findParam(const Effect& effect, std::string_view name);
const std::string* boundParam(const Emitter& emitter, std::string_view field); // null: the field has no parameter
void bindParam(Emitter& emitter, std::string_view field, std::string_view param); // param "": none
// The emitter with its parameters multiplied in, as the simulation uses it (without its graph: that one is compiled). params: the values to use (an effect's own when they are its)
Emitter resolved(const Emitter& emitter, const std::vector<Param>& params);

// One number at the start of the text, with a point whatever the user's language says. Where it ends, or null: there is none, or it is out of range
const char* readFloat(const char* text, const char* end, float& out);

enum class Kind { UInt, Float, Vec3, Curve, Gradient, Choice, Text, Bursts, Colliders, Graph };

// One emitter field: the key in the file, texts (English; a tool shows them through tr()), the inspector group and the slider range
// (values outside it are still kept: the file is the truth)
struct Field {
    const char* key;
    Kind kind;
    const char* label;
    const char* tooltip;
    const char* group; // "Emission", "Motion", "Look"
    float lo, hi;
    bool logarithmic;
    size_t offset;
    std::vector<const char*> choices; // Kind::Choice: the words in the file, by value (stored as uint32_t)
    // The field says something only while `showIf` isn't its default (or, with showAs, is that word). A file keeps it either way
    const char* showIf = nullptr;
    const char* showAs = nullptr;
};

const std::vector<Field>& fields();
const Field* findField(std::string_view key);
inline void* at(Emitter& e, const Field& f) { return reinterpret_cast<char*>(&e) + f.offset; }
inline const void* at(const Emitter& e, const Field& f) { return reinterpret_cast<const char*>(&e) + f.offset; }
bool shown(const Emitter& emitter, const Field& field); // by showIf: an inspector leaves the others out
bool bindable(const Field& field, bool colorParam); // can this field be multiplied by such a parameter?

inline constexpr uint32_t kMaxCount = 16384; // the most particles alive, of all effects together (render::kMaxParticlesPerFrame)
inline constexpr float kMinBurstEvery = 0.01f; // seconds
// How often a burst comes in a duration, chance left out
uint32_t burstFirings(const Burst& burst, float duration);
// The rate of an emitter now: `rate` times this, `place` 0..1 of the duration. Constant over each of the slices the duration is cut into (256, and
// none shorter than a millisecond), so that it comes out the same at every frame rate
struct RateSlices {
    double width = 1.0; // seconds of one slice
    float factor(const Curve& curve, double seconds, float mix) const; // seconds: from the start of the round
    explicit RateSlices(float duration);
private:
    double m_round = 1.0;
};
// The mean of the curve over the duration (between two curves: of their middle). For estimates
float rateMean(const Emitter& emitter);
inline constexpr uint32_t kMaxGpuCount = 262144; // of one emitter with `gpu yes` (render::kMaxGpuParticles)
inline constexpr const char* kShaderSuffix = ".particle.hlsl"; // Emitter::shader: assets/shaders/<name> and this

inline constexpr const char* kFormatKind = "effect";
inline constexpr uint32_t kFormatVersion = 2;
inline constexpr const char* kFolder = "effects"; // relative to <project>/assets, files are <name>.fx
inline constexpr const char* kExtension = ".fx";
inline constexpr const char* kHeader = "MealKit particle effect. Edit it in MkFx or the editor's [Feedback] panel.";

struct Problem {
    int line = 0;
    std::string message;
};

// Reads .fx text of any version into effect (what it held before is dropped). Lines that say nothing (unknown keys, bad values, a newer
// format version) are reported and skipped. False only when the text isn't an effect at all (another @format kind).
// outOfRange: values that are read but that the game can't use as written: it clamps or caps them, or they can't be drawn. Not the
// sliders' ranges, which are only what an inspector offers
// findBase: gives the text of the effect a `base` line names (and of that one's base ...). Without it, or when it finds none, that is a problem and
// the effect has only its own lines
using FindBase = std::function<bool(const std::string& name, std::string& text)>;
bool parse(std::string_view text, Effect& effect, std::vector<Problem>* problems = nullptr, std::vector<Problem>* outOfRange = nullptr, const FindBase& findBase = {});
// The name of the `base` line, empty without one
std::string baseOf(std::string_view text);
// The version a file's text has (no format line: 1)
uint32_t versionOf(std::string_view text);
// The file text, always the newest format
// base: what the effect's `base` holds now (null: it was not found, so the effect has no values of it)
std::string write(const Effect& effect, const Effect* base = nullptr);

// Emitters as text for the clipboard, with the parameters they use, and back into an effect: new names where one is taken, its own values for
// parameters it has already. Returns the place of the first new emitter, -1 when the text has none
std::string copyEmitters(const Effect& effect, const std::vector<size_t>& emitters);
int pasteEmitters(Effect& effect, std::string_view text, size_t before);

// Text of one value with its "* <param>": shortest floats that read back, colors #RRGGBB or #RRGGBBAA. A graph: its lines
std::string formatValue(const Emitter& emitter, const Field& field);
bool parseValue(Emitter& emitter, const Field& field, std::string_view text);

std::string formatCurve(const Curve& curve);
std::string formatGradient(const Gradient& gradient);
bool parseCurve(std::string_view text, Curve& curve);
bool parseGradient(std::string_view text, Gradient& gradient);

// The name of an effect, an emitter or a parameter: letters, digits, _ and -
bool validName(std::string_view name);
// The name of an effect may also have folders: "fire/torch" is effects/fire/torch.fx
bool validEffectName(std::string_view name);
// The emitter whose particles play this one; -1: the effect does, or `from` names none, itself, or goes around in a circle (it is never played then:
// see sourceMissing)
int sourceOf(const Effect& effect, size_t emitter);
bool sourceMissing(const Effect& effect, size_t emitter);
// Why the graphics card can't move this emitter's particles, although it says `gpu yes`: the processor does then. Null: it can, or it isn't asked to
const char* gpuProblem(const Effect& effect, size_t emitter);
// Are its sprites higher than wide, or lower (`aspect` isn't 1)?
bool hasHeight(const Emitter& emitter);
// Does it need more than round quads (render::Particle)? Then its Drawn say more
bool hasLook(const Emitter& emitter);
// Files of assets that the effect uses (pictures, models, shaders), each once: what a tool looks for and a build takes along
struct UsedFile {
    std::string file; // relative to assets
    size_t emitter = 0;
    const char* field = "";
};
std::vector<UsedFile> usedFiles(const Effect& effect);
// Renames an emitter, also where another says `from` it
void renameEmitter(Effect& effect, size_t emitter, const std::string& name);

// base, or base2, base3 ... when an emitter has it
std::string freeEmitterName(const Effect& effect, std::string_view base);

} // namespace mkfx
