#pragma once

// The particle update of the engine (module-feedback) and of MkFx's preview: random numbers (PCG32 with the feedback seed), spawn shape,
// integration and look over life. View side only: never part of a game's simulation.
#include "mkfx/Effect.h"
#include "mkfx/Graph.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mkfx {

// The engine's core/Random.h Pcg32
struct Pcg32 {
    uint64_t state = 0, inc = 1;
    explicit Pcg32(uint64_t seed = 0x853c49e6748fea9bull, uint64_t sequence = 0xda3e39cb94b95bdbull);
    uint32_t next();
    float next01() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float lo, float hi) { return lo + (hi - lo) * next01(); }
};

inline constexpr uint64_t kFeedbackSeed = 0x6d65616c6b6974ull;
inline constexpr uint32_t kMaxParticles = kMaxCount;
inline constexpr float kMaxPrewarm = 60.0f; // seconds

Vec3 rotate(Quat q, Vec3 v);
// The emitter's direction (length 1, up when it has none) and the two axes across it that its cone, ring and vortex lie in
void shapeAxes(const Emitter& emitter, Vec3& direction, Vec3& u, Vec3& v);

// A play of an effect that somebody holds. Stays harmless after its effect is over
struct Handle {
    uint32_t index = 0, id = 0; // id 0: none
    explicit operator bool() const { return id != 0; }
    bool operator==(const Handle&) const = default;
};

// The surface particles start on (Shape::Mesh): triangles of `positions`, three indices each
struct Mesh {
    std::vector<Vec3> positions;
    std::vector<uint32_t> indices;
};

struct Hit {
    Vec3 position, normal; // normal: of the side that was hit, length 1
};

// What didn't fit since the simulation was made
struct Dropped {
    uint64_t full = 0;    // not born, or gone early for a higher priority: kMaxParticles were alive
    uint64_t capped = 0;  // not born: the effect's own cap
    bool operator==(const Dropped&) const = default;
};

struct Particle {
    Vec3 position, velocity;
    float age = 0.0f, lifetime = 1.0f;
    float rotation = 0.0f, turn = 1.0f; // turn: the spin's sign
    uint32_t seed = 0;                  // for "a | b" values
    uint32_t instance = 0, emitter = 0;
    uint32_t id = 0, link = 0;          // link: the id of the particle that played its emitter (a ribbon joins those of one link)
    uint64_t order = 0; // which play and which of its emitters: the drawing order
    // Only for an emitter with a graph
    uint32_t number = 0; // born as the how manieth of its emitter and play
    float memory[4] = {};
};

// What the renderer gets per particle (render::Particle without the packing)
struct Drawn {
    Vec3 position;
    float size = 0.0f, rotation = 0.0f, softness = 0.0f, softDepth = 0.0f;
    Color color;
    Blend blend = Blend::Add;
    // Only for an emitter that hasLook: valid until the simulation changes
    const Emitter* look = nullptr;
    Vec3 axis;            // half of the way from its start to its end (stretched, ribbon, beam); 0: it faces the camera
    float sizeEnd = 0.0f; // size and color are at the start then
    Color colorEnd;
    bool flat = false;    // it lies across `axis` (length 1) instead of facing the camera (Facing::Flat)
    bool tall = false;    // a sprite with a height of its own: `size` is its width, `sizeEnd` its height (Emitter::aspect)
    bool segment = false; // a piece of a ribbon or beam, which goes this way at its start and its end
    Vec3 startWay, endWay;
    float cell[4] = {0, 0, 1, 1}, next[4] = {0, 0, 1, 1}; // left, top, right, bottom in the picture; cellMix: how far on to the next one
    float cellMix = 0.0f;
    float life = 0.0f, random = 0.0f; // 0..1
    Quat turn;            // Draw::Mesh
};

// A light that a particle gives
struct Light {
    Vec3 position;
    float range = 0.0f, strength = 0.0f; // strength: with the color's alpha in it
    Color color;
};

// An emitter whose particles the graphics card has: what is new since the last time it was asked for
struct GpuEmitter {
    uint64_t key = 0; // this play's emitter
    const Emitter* emitter = nullptr; // valid until the simulation changes
    Vec3 position, before, velocity;
    Quat rotation;
    float dt = 0.0f, time = 0.0f;
    uint32_t births = 0, firstBirth = 0; // born before these
    uint32_t capacity = 0; // room for all that live at once
    std::vector<uint32_t> graph; // its graph as the graphics card reads it (Graph.h packed()), empty: none
    bool graphLook = false;      // that one says what its particles look like
};

// All live particles of a set of effects. Effects are added once and played by number; setting one again (hot reload, an edit in MkFx)
// changes particles already in flight
class Simulation {
public:
    explicit Simulation(uint64_t seed = kFeedbackSeed) : m_rng(seed) {}
    uint32_t add(const Effect& effect);
    void set(uint32_t effect, const Effect& value);
    const Effect& effect(uint32_t index) const { return m_effects[index].value; }

    // Plays an effect once: one that loops runs a single round, since nobody could stop it. strength 0..1 scales the particle counts
    void spawn(uint32_t effect, Vec3 position, float strength = 1.0f);

    // Plays an effect that the caller holds: it can be moved, changed and stopped until its last particle is gone. The calls below do nothing
    // with a handle whose effect is over
    Handle play(uint32_t effect, Vec3 position, Quat rotation = {}, float strength = 1.0f);
    bool alive(Handle handle) const { return find(handle) != nullptr; }
    void move(Handle handle, Vec3 position);                // from the next step on; particles born on the way are spread along it
    void move(Handle handle, Vec3 position, Quat rotation);
    void place(Handle handle, Vec3 position, Quat rotation); // jumps there: nothing is born on the way
    void setStrength(Handle handle, float strength);
    void aim(Handle handle, Vec3 target); // where its beams end, in the world
    // An effect's parameter, for this play only. False: the effect has no such number (color)
    bool setParam(Handle handle, std::string_view name, float value);
    bool setParam(Handle handle, std::string_view name, Color value);
    void stop(Handle handle);   // nothing new is born; what is alive lives on
    void remove(Handle handle); // at once, with its particles

    void step(float dt);

    // The world that Collide::World meets: the first surface between two points. Called for every such particle in every step
    std::function<bool(Vec3 from, Vec3 to, Hit& hit)> collider;
    // Finds the model of a Shape::Mesh by its file name. Null: such an emitter uses a sphere. Kept: the pointer has to stay valid
    std::function<const Mesh*(const std::string&)> meshes;

    // The host moves the particles of `gpu yes` emitters on the graphics card (takeGpu). Without it they are like any others, kMaxParticles in all
    bool gpu = false;
    // All live emitters of that kind, with what happened since the last call
    void takeGpu(std::vector<GpuEmitter>& out);

    // Fewer particles for effects far from the viewer (Effect::reachFull) and at a low quality (0..1 of the counts). Both act on what is born
    void setViewer(Vec3 eye) { m_eye = eye, m_hasEye = true; }
    void setQuality(float share) { m_quality = share < 0.0f ? 0.0f : share > 1.0f ? 1.0f : share; }

    // Appends, back to front as the files say: an effect played later is in front, in it a later emitter, in that a particle born later
    void draw(std::vector<Drawn>& out) const;
    // The same, leaving out plays whose sphere (all their particles, half sizes included) `visible` refuses. Returns how many particles that saved
    uint32_t draw(std::vector<Drawn>& out, const std::function<bool(Vec3 center, float radius)>& visible) const;
    // The strongest lights of particles, at most `most`
    void lights(std::vector<Light>& out, size_t most) const;
    const Dropped& dropped() const { return m_dropped; }
    void clear();
    const std::vector<Particle>& particles() const { return m_particles; }
    bool idle() const { return m_live == 0; } // nothing alive and nothing waiting for its delay

private:
    struct Slot {
        Effect value;
        std::vector<Emitter> emitters; // value's, with the parameters multiplied in
        std::vector<std::vector<uint32_t>> children[3]; // [When][emitter]: the emitters its particles play
        std::vector<char> played;      // by the effect itself
        std::vector<char> gpu;         // could be moved by the graphics card
        std::vector<Program> graphs;   // of each emitter, empty for one without
        uint32_t alive = 0;            // particles of all its plays
    };
    struct Gpu {
        uint32_t births = 0, taken = 0;
        float dt = 0.0f;       // since the last takeGpu
        float left = 0.0f;     // seconds until the last one is gone
        Vec3 before;           // the place at the last takeGpu
    };
    // One play, kept until its last particle is gone
    struct Instance {
        uint32_t effect = 0;
        Vec3 position, before; // now and one step ago
        Quat rotation;
        Vec3 velocity;
        float strength = 1.0f;
        double time = 0.0;
        uint32_t alive = 0, play = 0; // alive: particles and delayed sub-emitters. play: counts up with every spawn
        bool used = false, emitting = false, held = false;
        std::vector<Param> params;     // its own values, empty: the effect's
        std::vector<Emitter> emitters; // for its own params
        std::vector<double> rateDebt, distanceDebt; // the part of a particle that is due, per emitter
        std::vector<Gpu> gpu;          // per emitter, empty: none was needed
        std::vector<uint32_t> born;    // per emitter, for GraphInput::Number. Empty: no graph
        Vec3 target;                   // aim
        bool aimed = false;
    };
    // Where and how a batch of particles starts, in the world
    struct Origin {
        Vec3 position;
        Quat rotation;
        Vec3 velocity;
    };
    // A particle met the moment another emitter waits for
    struct Event {
        uint32_t instance, emitter; // emitter: the one to play
        Origin origin;
        float wait; // until its delay is over; below 0: due that long ago
        uint32_t count;
        uint32_t link; // the particle
    };

    Instance* find(Handle handle);
    const Instance* find(Handle handle) const;
    uint32_t open(uint32_t effect, Vec3 position, Quat rotation, float strength, bool held);
    const std::vector<Emitter>& emittersOf(const Instance& instance) const { return instance.params.empty() ? m_effects[instance.effect].emitters : instance.emitters; }
    void resolveParams(Instance& instance);
    float share(const Instance& instance) const; // of the counts: strength, distance and quality
    uint32_t scaled(uint32_t count, const Instance& instance) const;
    Origin originOf(const Instance& instance, float along) const; // along: 0 one step ago, 1 now
    void emit(uint32_t instance, uint32_t emitter, uint32_t count, float late, const Origin& origin, uint32_t link = 0);
    void emission(uint32_t instance, float dt, bool first);
    uint32_t room(uint32_t instance, uint32_t count);
    void play(const Particle& p, When when, Vec3 position, Vec3 velocity);
    void playBirths(const Particle& p, float before);
    void runEvents(float dt);
    void release(uint32_t instance);
    void gone(const Particle& p);
    void sortParticles();
    Vec3 worldPosition(const Particle& p) const;
    Vec3 worldVelocity(const Particle& p) const;
    struct Push { // what a graph gives a particle for a step, in the space the particle moves in
        uint32_t has = 0; // bits by GraphOutput
        Vec3 force, velocity, position;
    };
    template <bool kPushed>
    void move(Particle& p, const Emitter& e, const Instance& instance, float dt, const Push& push); // not pushed: an emitter without a graph has nothing to ask
    const Program* graphOf(const Instance& instance, uint32_t emitter, GraphPhase phase) const; // null: nothing to do at that moment
    std::vector<Vec4> graphConstants(const Program& program, const Instance& instance) const;
    void fillGraph(Machine& machine, const Program::Part& part, const Particle* particles, uint32_t count, const Emitter& e, const Instance& instance, float dt) const;
    void pushes(Machine& machine, const Program& program, Particle* particles, uint32_t count, const Emitter& e, const Instance& instance, float dt, Push* out) const;
    struct GraphLook {
        float size, alpha, angle; // angle: radians
        Vec3 color;
    };
    Color fieldLook(const Particle& p, const Emitter& e, float& size) const; // by the emitter's fields
    static void applyLook(const GraphLook& look, uint32_t has, float& size, Color& color);
    void graphLooks(const Program& program, size_t from, size_t to, const Emitter& e, const Instance& instance, std::vector<GraphLook>& out) const;
    void drawRun(std::vector<Drawn>& out, size_t from, size_t to, const Emitter& e) const;
    void collide(Particle& p, const Emitter& e, const Instance& instance, Vec3 from);
    void hitColliders(Particle& p, const Emitter& e, const Instance& instance, Vec3 from);

    Pcg32 m_rng;
    std::vector<Slot> m_effects;
    std::vector<Instance> m_instances;
    std::vector<uint32_t> m_free; // unused instances
    uint32_t m_live = 0;          // used instances
    std::vector<Particle> m_particles; // by order, then by birth
    size_t m_sorted = 0;               // the first of them that are in order; the ones after were just born
    std::vector<Event> m_events, m_running;
    uint32_t m_plays = 0, m_born = 0;
    Vec3 m_eye;
    bool m_hasEye = false;
    float m_quality = 1.0f;
    Dropped m_dropped;
};

// A particle's fixed mix (0..1) for one of its "a | b" values; what: any number per value
float particleMix(uint32_t seed, uint32_t what);
// Room for all particles of an emitter that live at once
uint32_t gpuCapacity(const Emitter& emitter);

// What one play at full strength asks of the game. Particles are cheap to move; the pixels they cover on top of each other are what
// slows a frame down, so that is counted in screens: 1.0 = every pixel of the screen drawn once
inline constexpr float kCostDistance = 5.0f; // meters from the camera (60 degrees up and down, 16:9)
inline constexpr float kHeavyScreens = 2.0f; // more than this is worth a second look
struct Cost {
    uint32_t particles = 0;  // the most alive at once
    float screens = 0.0f;    // the most drawn in a frame; a particle bigger than the screen counts as one screen
    float worstAt = 0.0f;    // seconds after the start
    float seconds = 0.0f;    // until the last particle is gone
    bool endless = false;    // it loops: measured over its first rounds, `seconds` is one round and the longest life
};
Cost measureCost(const Effect& effect);

// How long one play lasts at most (one round of an emitter that loops): delays, durations and lifetimes, along the emitters that play others
float playLength(const Effect& effect);
// Whether it goes on until it is stopped
bool loops(const Effect& effect);

} // namespace mkfx
