#include "mkfx/Sim.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace mkfx {
namespace {

constexpr float kTwoPi = 6.28318530718f;
enum Mix : uint32_t { kMixSize = 1, kMixColor, kMixGravity, kMixDrag, kMixSpin, kMixCell, kMixShader, kMixAxis, kMixBeam, kMixSpeed = 40, kMixOrbit, kMixRadial, kMixRate, kMixChance, kMixAspect }; // particleMix's `what`

Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
bool turned(Quat q) { return !(q == Quat{}); }
float length(Vec3 a) { return std::sqrt(dot(a, a)); }
Vec3 normal(Vec3 a) {
    const float len = length(a);
    return len > 1e-9f ? a * (1.0f / len) : Vec3{};
}
Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (Vec3{b.x - a.x, b.y - a.y, b.z - a.z}) * t; }

// A curve's value for one particle; the mix is worked out only when there are two curves
template <class V>
V valueOf(const Track<V>& track, const Particle& p, float life, uint32_t what) {
    if (track.keys.size() == 1 && !track.random()) return track.keys.front().value; // most fields of most emitters
    return sample(track, life, track.random() ? particleMix(p.seed, what) : 0.0f);
}

constexpr float kMaxLateStep = 1.0f / 30.0f; // a particle due longer ago than kLongLate moves up to now in steps of this
constexpr float kLongLate = 0.1f;
constexpr float kBeamShake = 9.0f;           // how often a second a beam's jitter changes
constexpr float kRestSpeed = 0.15f;          // m/s into a surface: slower, and a particle lies still on it instead of bouncing

Vec3 directionOf(const Emitter& e) {
    const float len = length(e.direction);
    return len > 1e-4f ? e.direction * (1.0f / len) : Vec3{0, 1, 0};
}

// Two axes across a direction
void across(Vec3 dir, Vec3& u, Vec3& v) {
    u = cross(std::fabs(dir.y) > 0.99f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}, dir);
    u = u * (1.0f / length(u));
    v = cross(dir, u);
}

// Value noise from a hash of the lattice, -1..1
float lattice(int32_t x, int32_t y, int32_t z, uint32_t what) {
    const uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(y) * 0xD8163841u ^ static_cast<uint32_t>(z) * 0xCB1AB31Fu;
    return particleMix(h, what) * 2.0f - 1.0f;
}

// The curl of three value noises: a push that swirls and never gathers particles in one place
#if defined(__GNUC__)
[[gnu::always_inline]] // as a call it makes every step 7% slower, also without noise: move() has to save its registers for it
#endif
inline Vec3 curlNoise(Vec3 p) {
    const Vec3 f{std::floor(p.x), std::floor(p.y), std::floor(p.z)};
    const Vec3 t = p - f;
    const auto cell = [](float v) { return static_cast<int32_t>(v > -1.0e9f ? std::min(v, 1.0e9f) : -1.0e9f); };
    const int32_t ix = cell(f.x), iy = cell(f.y), iz = cell(f.z);
    const auto fade = [](float a) { return a * a * (3.0f - 2.0f * a); };
    const auto slope = [](float a) { return 6.0f * a * (1.0f - a); };
    const float x = fade(t.x), y = fade(t.y), z = fade(t.z), dx = slope(t.x), dy = slope(t.y), dz = slope(t.z);
    Vec3 gradient[3];
    for (uint32_t n = 0; n < 3; ++n) {
        float c[8];
        for (int32_t i = 0; i < 8; ++i) c[i] = lattice(ix + (i & 1), iy + ((i >> 1) & 1), iz + (i >> 2), n + 11u);
        const auto mix = [](float a, float b, float k) { return a + (b - a) * k; };
        const float x00 = mix(c[0], c[1], x), x10 = mix(c[2], c[3], x), x01 = mix(c[4], c[5], x), x11 = mix(c[6], c[7], x);
        gradient[n].x = dx * mix(mix(c[1] - c[0], c[3] - c[2], y), mix(c[5] - c[4], c[7] - c[6], y), z);
        gradient[n].y = dy * mix(x10 - x00, x11 - x01, z);
        gradient[n].z = dz * (mix(x01, x11, y) - mix(x00, x10, y));
    }
    return {gradient[2].y - gradient[1].z, gradient[0].z - gradient[2].x, gradient[1].x - gradient[0].y};
}

bool bySpeed(const Emitter& e) {
    static const Emitter plain;
    return !(e.sizeBySpeed == plain.sizeBySpeed) || !(e.colorBySpeed == plain.colorBySpeed);
}

Color times(Color a, Color b) {
    const auto ch = [](uint8_t x, uint8_t y) { return static_cast<uint8_t>((static_cast<uint32_t>(x) * y + 127u) / 255u); };
    return Color::rgb(ch(a.r(), b.r()), ch(a.g(), b.g()), ch(a.b(), b.b()), ch(a.a(), b.a()));
}

bool hasRandomTracks(const Emitter& e) {
    return e.gravity.random() || e.drag.random() || e.size.random() || e.color.random() || e.spin.random() || e.aspect.random() || e.speedScale.random() || e.orbit.random() || e.radial.random() || e.sizeBySpeed.random() || e.colorBySpeed.random();
}

// An angle of the whole circle brought into the first `arc` degrees of it, evenly. a, b: a point of the circle's plane
void intoArc(float& a, float& b, float arc) {
    float angle = std::atan2(b, a);
    if (angle < 0.0f) angle += kTwoPi;
    angle *= std::clamp(arc, 0.0f, 360.0f) / 360.0f;
    const float r = std::sqrt(a * a + b * b);
    a = r * std::cos(angle), b = r * std::sin(angle);
}

// Turns v about an axis of length 1
Vec3 around(Vec3 v, Vec3 axis, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
}

Quat operator*(Quat a, Quat b) { // b first, then a
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat axisAngle(Vec3 axis, float angle) { // axis of length 1
    const float s = std::sin(angle * 0.5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle * 0.5f)};
}
// The model's own turn: about X, then Y, then Z (degrees)
Quat turnedBy(Vec3 degrees) {
    constexpr float k = kTwoPi / 360.0f;
    return axisAngle({0, 0, 1}, degrees.z * k) * axisAngle({0, 1, 0}, degrees.y * k) * axisAngle({1, 0, 0}, degrees.x * k);
}
// The shortest turn that brings up to a direction of length 1
Quat upTo(Vec3 to) {
    if (to.y < -0.9999f) return {1.0f, 0.0f, 0.0f, 0.0f}; // straight down: half a turn about x
    const Quat q{to.z, 0.0f, -to.x, 1.0f + to.y};
    const float len = std::sqrt(q.x * q.x + q.z * q.z + q.w * q.w);
    return {q.x / len, 0.0f, q.z / len, q.w / len};
}

// Where the way from a to b first meets a collider: the share of the way, and the normal of the side it comes to. inside: a is already in it
// (behind a plane)
struct Touch {
    bool inside = false, hit = false;
    float t = 0.0f;
    Vec3 normal;
};
Touch touch(const Collider& c, Vec3 a, Vec3 b) {
    constexpr float kSkin = 2e-3f; // a particle that lies on a surface is not in it
    Touch out;
    const Vec3 way = b - a;
    switch (c.shape) {
    case Collider::Shape::Plane: {
        const Vec3 n = normal(c.size);
        const float from = dot(a - c.at, n), to = dot(b - c.at, n);
        out.inside = from < -kSkin;
        out.normal = n;
        if (!out.inside && to < 0.0f) out.hit = true, out.t = from > to ? std::clamp(from / (from - to), 0.0f, 1.0f) : 0.0f;
        break;
    }
    case Collider::Shape::Sphere: {
        const float r = c.size.x;
        const Vec3 m = a - c.at;
        const float far = length(m);
        out.inside = far < r - kSkin;
        if (out.inside) {
            out.normal = far > 1e-6f ? m * (1.0f / far) : Vec3{0, 1, 0};
            break;
        }
        const float aa = dot(way, way), half = dot(m, way), cc = dot(m, m) - r * r;
        if (aa <= 0.0f || half >= 0.0f) break; // standing still, or going away
        const float under = half * half - aa * cc;
        if (under < 0.0f) break;
        const float t = (-half - std::sqrt(under)) / aa;
        if (t > 1.0f) break;
        out.hit = true, out.t = std::max(t, 0.0f);
        out.normal = normal(a + way * out.t - c.at);
        break;
    }
    case Collider::Shape::Box: {
        const float half[3] = {c.size.x * 0.5f, c.size.y * 0.5f, c.size.z * 0.5f};
        const float from[3] = {a.x - c.at.x, a.y - c.at.y, a.z - c.at.z}, d[3] = {way.x, way.y, way.z};
        float deep = 1e30f, enter = -1e30f, leave = 1e30f;
        int nearest = 0, side = 0;
        for (int i = 0; i < 3; ++i) {
            const float in = half[i] - std::fabs(from[i]);
            if (in < deep) deep = in, nearest = i;
            if (std::fabs(d[i]) < 1e-9f) {
                if (in < 0.0f) leave = -1e30f; // beside it all the way
                continue;
            }
            const float t0 = (-half[i] - from[i]) / d[i], t1 = (half[i] - from[i]) / d[i];
            if (std::min(t0, t1) > enter) enter = std::min(t0, t1), side = i;
            leave = std::min(leave, std::max(t0, t1));
        }
        float n[3] = {};
        out.inside = deep > kSkin;
        if (out.inside) n[nearest] = from[nearest] < 0.0f ? -1.0f : 1.0f;
        else {
            if (enter > leave || enter > 1.0f || leave <= 0.0f) break;
            if (enter < 0.0f) { // on a side already (within the skin): it hits only when it goes further in
                if (from[nearest] * d[nearest] >= 0.0f) break;
                side = nearest, enter = 0.0f;
            }
            out.hit = true, out.t = enter;
            n[side] = d[side] > 0.0f ? -1.0f : 1.0f;
        }
        out.normal = {n[0], n[1], n[2]};
        break;
    }
    }
    return out;
}

bool finite(float v) { return std::fabs(v) <= 1.0e15f; } // and not so big that its square is none
bool finite(Vec3 v) { return finite(v.x) && finite(v.y) && finite(v.z); }

void remember(Particle& p, const Machine& machine, uint32_t has, uint32_t i) {
    for (uint32_t k = 0; k < 4; ++k) {
        const GraphOutput what = static_cast<GraphOutput>(static_cast<uint32_t>(GraphOutput::MemoryA) + k);
        if (!(has & bitOf(what))) continue;
        if (const float v = machine.get(what, i); finite(v)) p.memory[k] = v;
    }
}

// A file can hold any number, and one that is out of range has no conversion
uint32_t times(uint32_t count, float by) {
    const float n = static_cast<float>(count) * by + 0.5f;
    return n > 0.0f ? static_cast<uint32_t>(std::min(n, static_cast<float>(kMaxGpuCount))) : 0; // 0 for nan too
}

} // namespace

Pcg32::Pcg32(uint64_t seed, uint64_t sequence) {
    inc = (sequence << 1u) | 1u;
    next();
    state += seed;
    next();
}

uint32_t Pcg32::next() {
    const uint64_t old = state;
    state = old * 6364136223846793005ull + inc;
    const uint32_t xorShifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
    const uint32_t rot = static_cast<uint32_t>(old >> 59u);
    return (xorShifted >> rot) | (xorShifted << ((32u - rot) & 31u));
}

float particleMix(uint32_t seed, uint32_t what) { // murmur3's finalizer
    uint32_t h = seed ^ (what * 0x9E3779B9u);
    h = (h ^ (h >> 16)) * 0x85EBCA6Bu;
    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
    h ^= h >> 16;
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

void shapeAxes(const Emitter& emitter, Vec3& direction, Vec3& u, Vec3& v) {
    direction = directionOf(emitter);
    across(direction, u, v);
}

Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z}, t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

uint32_t Simulation::add(const Effect& effect) {
    m_effects.emplace_back();
    const uint32_t index = static_cast<uint32_t>(m_effects.size() - 1);
    set(index, effect);
    return index;
}

void Simulation::set(uint32_t index, const Effect& value) {
    Slot& slot = m_effects[index];
    const size_t before = slot.emitters.size(), count = value.emitters.size();
    slot.value = value;
    slot.emitters.clear();
    for (const Emitter& e : value.emitters) slot.emitters.push_back(resolved(e, value.params));
    slot.played.assign(count, 0);
    slot.gpu.assign(count, 0);
    slot.graphs.clear();
    for (const Emitter& e : value.emitters) slot.graphs.push_back(compile(e.graph, value.params));
    for (auto& of : slot.children) of.assign(count, {});
    for (size_t i = 0; i < count; ++i) {
        const int source = sourceOf(value, i);
        if (source >= 0) slot.children[static_cast<size_t>(value.emitters[i].when)][static_cast<size_t>(source)].push_back(static_cast<uint32_t>(i));
        else slot.played[i] = value.emitters[i].from.empty();
        slot.gpu[i] = value.emitters[i].gpu == YesNo::Yes && !gpuProblem(value, i);
    }
    for (Instance& instance : m_instances) {
        if (!instance.used || instance.effect != index) continue;
        instance.rateDebt.resize(count);
        instance.distanceDebt.resize(count);
        if (!instance.born.empty()) instance.born.resize(count);
        for (size_t i = count; i < instance.gpu.size(); ++i) instance.alive -= instance.gpu[i].left > 0.0f;
        if (!instance.gpu.empty()) instance.gpu.resize(count);
        if (!instance.params.empty()) { // its own values stay, by name
            std::vector<Param> params = value.params;
            for (Param& p : params)
                for (const Param& own : instance.params)
                    if (own.name == p.name && own.isColor == p.isColor) p.value = own.value, p.color = own.color;
            instance.params = std::move(params);
            resolveParams(instance);
        }
        instance.emitting |= instance.held && loops(value); // made to loop while it plays (stop() ends the holding)
    }
    if (count >= before) return;
    // Particles of an emitter that is gone go too
    std::erase_if(m_events, [&](const Event& event) {
        Instance& instance = m_instances[event.instance];
        const bool lost = instance.effect == index && event.emitter >= count;
        if (lost) --instance.alive;
        return lost;
    });
    std::erase_if(m_particles, [&](const Particle& p) {
        const bool lost = m_instances[p.instance].effect == index && p.emitter >= count;
        if (lost) gone(p);
        return lost;
    });
    m_sorted = m_particles.size();
    for (uint32_t i = 0; i < m_instances.size(); ++i) release(i);
}

void Simulation::resolveParams(Instance& instance) {
    instance.emitters.clear();
    for (const Emitter& e : m_effects[instance.effect].value.emitters) instance.emitters.push_back(resolved(e, instance.params));
}

void Simulation::gone(const Particle& p) {
    Instance& instance = m_instances[p.instance];
    --instance.alive;
    --m_effects[instance.effect].alive;
}

void Simulation::release(uint32_t index) {
    Instance& instance = m_instances[index];
    if (!instance.used || instance.emitting || instance.alive) return;
    instance.used = false;
    m_free.push_back(index);
    --m_live;
}

// ---------------------------------------------------------------- Playing and holding

uint32_t Simulation::open(uint32_t effect, Vec3 position, Quat rotation, float strength, bool held) {
    uint32_t index = static_cast<uint32_t>(m_instances.size());
    if (m_free.empty()) m_instances.emplace_back();
    else index = m_free.back(), m_free.pop_back();
    Instance& instance = m_instances[index];
    // A slot used again keeps its buffers, so that a spawn allocates nothing once effects have come and gone
    std::vector<double> rateDebt = std::move(instance.rateDebt), distanceDebt = std::move(instance.distanceDebt);
    instance = {};
    instance.effect = effect;
    instance.position = instance.before = position;
    instance.rotation = rotation;
    instance.strength = std::clamp(strength, 0.0f, 1.0f);
    instance.play = m_plays++;
    instance.used = instance.emitting = true;
    instance.held = held;
    rateDebt.assign(m_effects[effect].emitters.size(), 0.0);
    distanceDebt.assign(m_effects[effect].emitters.size(), 0.0);
    instance.rateDebt = std::move(rateDebt);
    instance.distanceDebt = std::move(distanceDebt);
    ++m_live;
    emission(index, 0.0f, true);
    runEvents(0.0f);
    sortParticles();
    return index;
}

void Simulation::spawn(uint32_t effect, Vec3 position, float strength) { release(open(effect, position, {}, strength, false)); }

Handle Simulation::play(uint32_t effect, Vec3 position, Quat rotation, float strength) {
    const uint32_t index = open(effect, position, rotation, strength, true);
    const Handle handle{index, m_instances[index].play + 1};
    release(index);
    return handle;
}

const Simulation::Instance* Simulation::find(Handle handle) const {
    if (!handle || handle.index >= m_instances.size()) return nullptr;
    const Instance& instance = m_instances[handle.index];
    return instance.used && instance.play + 1 == handle.id ? &instance : nullptr;
}
Simulation::Instance* Simulation::find(Handle handle) { return const_cast<Instance*>(static_cast<const Simulation*>(this)->find(handle)); }

void Simulation::move(Handle handle, Vec3 position) {
    if (Instance* instance = find(handle)) instance->position = position;
}

void Simulation::move(Handle handle, Vec3 position, Quat rotation) {
    if (Instance* instance = find(handle)) instance->position = position, instance->rotation = rotation;
}

void Simulation::place(Handle handle, Vec3 position, Quat rotation) {
    if (Instance* instance = find(handle)) instance->position = instance->before = position, instance->rotation = rotation;
}

void Simulation::setStrength(Handle handle, float strength) {
    if (Instance* instance = find(handle)) instance->strength = std::clamp(strength, 0.0f, 1.0f);
}

void Simulation::aim(Handle handle, Vec3 target) {
    if (Instance* instance = find(handle)) instance->target = target, instance->aimed = true;
}

bool Simulation::setParam(Handle handle, std::string_view name, float value) {
    Instance* instance = find(handle);
    if (!instance) return false;
    const Param* known = findParam(m_effects[instance->effect].value, name);
    if (!known || known->isColor) return false;
    if (instance->params.empty()) instance->params = m_effects[instance->effect].value.params;
    for (Param& p : instance->params)
        if (p.name == name) {
            if (p.value == value && !instance->emitters.empty()) return true;
            p.value = value;
        }
    resolveParams(*instance);
    return true;
}

bool Simulation::setParam(Handle handle, std::string_view name, Color value) {
    Instance* instance = find(handle);
    if (!instance) return false;
    const Param* known = findParam(m_effects[instance->effect].value, name);
    if (!known || !known->isColor) return false;
    if (instance->params.empty()) instance->params = m_effects[instance->effect].value.params;
    for (Param& p : instance->params)
        if (p.name == name) {
            if (p.color == value && !instance->emitters.empty()) return true;
            p.color = value;
        }
    resolveParams(*instance);
    return true;
}

void Simulation::stop(Handle handle) {
    Instance* instance = find(handle);
    if (!instance) return;
    instance->emitting = false;
    instance->held = false; // an edit of the effect doesn't start it again
    release(handle.index);
}

void Simulation::remove(Handle handle) {
    Instance* instance = find(handle);
    if (!instance) return;
    std::erase_if(m_events, [&](const Event& event) { return event.instance == handle.index; });
    std::erase_if(m_particles, [&](const Particle& p) {
        if (p.instance != handle.index) return false;
        --m_effects[instance->effect].alive;
        return true;
    });
    m_sorted = m_particles.size();
    instance->alive = 0;
    instance->gpu.clear();
    instance->emitting = false;
    release(handle.index);
}

// ---------------------------------------------------------------- Emission

float Simulation::share(const Instance& instance) const {
    float share = instance.strength * m_quality;
    const Effect& effect = m_effects[instance.effect].value;
    if (m_hasEye && effect.reachNone > 0.0f) {
        const float far = length(instance.position - m_eye);
        if (far >= effect.reachNone) return 0.0f;
        if (far > effect.reachFull) share *= (effect.reachNone - far) / (effect.reachNone - effect.reachFull);
    }
    return share;
}

uint32_t Simulation::scaled(uint32_t count, const Instance& instance) const {
    return times(count, share(instance));
}

Simulation::Origin Simulation::originOf(const Instance& instance, float along) const {
    return {along >= 1.0f ? instance.position : lerp(instance.before, instance.position, along), instance.rotation, instance.velocity};
}

void Simulation::sortParticles() {
    if (m_sorted == m_particles.size()) return;
    const auto before = [](const Particle& a, const Particle& b) { return a.order < b.order; };
    const auto born = m_particles.begin() + static_cast<std::ptrdiff_t>(m_sorted);
    std::stable_sort(born, m_particles.end(), before);
    if (m_sorted && before(*born, *(born - 1))) std::inplace_merge(m_particles.begin(), born, m_particles.end(), before);
    m_sorted = m_particles.size();
}

// What an instance emits in the last dt seconds of its time. first: at its very start
void Simulation::emission(uint32_t index, float dt, bool first) {
    const size_t emitters = m_effects[m_instances[index].effect].emitters.size();
    bool waiting = false;
    for (uint32_t i = 0; i < emitters; ++i) {
        if (!m_effects[m_instances[index].effect].played[i]) continue;
        const Emitter& e = emittersOf(m_instances[index])[i]; // stays: emit adds particles and events, never instances or emitters
        const Instance& instance = m_instances[index];
        const float amount = share(instance);
        // The emitter's own clock. A prewarmed one is ahead, and its first call catches up
        const double ahead = std::clamp(static_cast<double>(e.prewarm), 0.0, static_cast<double>(kMaxPrewarm)) - std::max(static_cast<double>(e.delay), 0.0);
        const double to = instance.time + ahead, from = first ? std::min(to, 0.0) : to - dt;
        const bool runs = e.rate > 0.0f || e.distance > 0.0f || !e.bursts.empty() || e.loop == Loop::Yes;
        const double round = std::max(static_cast<double>(e.duration), 0.01);
        const bool loop = e.loop == Loop::Yes && instance.held;
        const double end = loop ? 1e30 : runs ? round : 0.0;
        waiting |= loop || to < end || (end == 0.0 && to < 0.0);
        if (to < 0.0 || from > end) continue;
        const auto due = [&](double at) { return (at > from || (first && at >= from)) && at <= to; };
        const auto along = [&](double at) { return dt > 0.0f ? std::clamp(1.0f - static_cast<float>(to - at) / dt, 0.0f, 1.0f) : 1.0f; };
        const auto batch = [&](double at, uint32_t count) {
            if (count && due(at)) emit(index, i, count, static_cast<float>(to - at), originOf(m_instances[index], along(at)));
        };
        const uint32_t startCount = times(e.count, amount);
        // Chances and random curves take no numbers from m_rng: each follows from which play, emitter and round it is
        const uint32_t own = instance.play * 0x9E3779B1u ^ i * 0x85EBCA77u;
        for (double begin = loop ? std::floor(std::max(from, 0.0) / round) * round : 0.0; begin <= to; begin += round) {
            batch(begin, startCount);
            const auto turn = static_cast<uint32_t>(static_cast<uint64_t>(std::llround(begin / round)));
            for (size_t b = 0; b < e.bursts.size(); ++b) {
                const Burst& burst = e.bursts[b];
                if (!(burst.at <= e.duration)) continue;
                const uint32_t count = times(burst.count, amount);
                if (burst.every <= 0.0f && burst.chance >= 100.0f) {
                    batch(begin + static_cast<double>(burst.at), count);
                    continue;
                }
                const double first = begin + static_cast<double>(burst.at), every = static_cast<double>(burst.every);
                uint32_t k = every > 0.0 && from > first ? static_cast<uint32_t>(std::min((from - first) / every, 4.0e9)) : 0u;
                for (const uint32_t firings = burstFirings(burst, e.duration); k < firings; ++k) {
                    const double at = first + static_cast<double>(k) * every;
                    if (at > to) break;
                    const uint32_t key = own ^ static_cast<uint32_t>(b) * 0xC2B2AE3Du ^ turn * 0x27D4EB2Fu ^ k * 0x165667B1u;
                    if (burst.chance >= 100.0f || particleMix(key, kMixChance) * 100.0f < burst.chance) batch(at, count);
                }
            }
            if (!loop) break;
        }
        const double t0 = std::max(from, 0.0), t1 = std::min(to, end);
        if (t1 <= t0) continue;
        if (e.rate > 0.0f) {
            const double perSecond = static_cast<double>(e.rate) * static_cast<double>(amount);
            // At one rate from a to b
            const auto run = [&](double a, double b, double rate) {
                double& debt = m_instances[index].rateDebt[i];
                const double begin = debt;
                debt += rate * (b - a);
                const uint32_t count = static_cast<uint32_t>(std::min(debt + 1e-4, static_cast<double>(kMaxParticles)));
                debt = std::max(debt - count, 0.0);
                if (debt > 1.0) debt = 0.0; // more than ever fit
                for (uint32_t k = 0; k < count; ++k) {
                    const double at = std::min(a + (static_cast<double>(k) + 1.0 - begin) / rate, b);
                    emit(index, i, 1, static_cast<float>(to - at), originOf(m_instances[index], along(at)));
                }
            };
            static const Curve kSteady{1.0f}; // built once: a Curve holds its keys on the heap
            if (e.rateOverTime == kSteady) {
                run(t0, t1, perSecond);
            } else {
                const RateSlices slices(e.duration);
                for (double a = t0; a < t1;) {
                    const double begin = loop ? std::floor((a + 1e-9) / round) * round : 0.0;
                    const double in = std::max(a - begin, 0.0);
                    const double b = std::min(begin + (std::floor((in + 1e-9) / slices.width) + 1.0) * slices.width, t1);
                    const uint32_t turn = static_cast<uint32_t>(static_cast<uint64_t>(std::llround(begin / round)));
                    const float mix = e.rateOverTime.random() ? particleMix(own ^ turn * 0x27D4EB2Fu, kMixRate) : 0.0f;
                    const double rate = perSecond * static_cast<double>(slices.factor(e.rateOverTime, in, mix));
                    if (rate > 0.0 && b > a) run(a, b, rate);
                    a = b > a ? b : a + 1e-6;
                }
            }
        }
        const float moved = length(m_instances[index].position - m_instances[index].before);
        if (e.distance > 0.0f && moved > 0.0f && !first) {
            const double perMeter = static_cast<double>(e.distance) * static_cast<double>(amount);
            double& debt = m_instances[index].distanceDebt[i];
            const double begin = debt;
            debt += perMeter * static_cast<double>(moved);
            const uint32_t count = static_cast<uint32_t>(std::min(debt + 1e-4, static_cast<double>(kMaxParticles)));
            debt = std::max(debt - count, 0.0);
            if (debt > 1.0) debt = 0.0;
            for (uint32_t k = 0; k < count; ++k) {
                const float at = std::clamp(static_cast<float>((static_cast<double>(k) + 1.0 - begin) / (perMeter * static_cast<double>(moved))), 0.0f, 1.0f);
                emit(index, i, 1, dt * (1.0f - at), originOf(m_instances[index], at));
            }
        }
    }
    m_instances[index].emitting = waiting;
}

// How many of `count` new particles of an instance fit: its effect's cap, then the room for all, made by taking the ones of lower priorities
uint32_t Simulation::room(uint32_t index, uint32_t count) {
    const Slot& slot = m_effects[m_instances[index].effect];
    if (slot.value.cap) {
        const uint32_t fits = slot.alive < slot.value.cap ? std::min(count, slot.value.cap - slot.alive) : 0;
        m_dropped.capped += count - fits;
        count = fits;
    }
    size_t free = kMaxParticles - m_particles.size();
    if (count <= free) return count;
    const auto priorityOf = [&](const Particle& p) { return m_effects[m_instances[p.instance].effect].value.priority; };
    while (count > free) { // the lowest priority first, in it the oldest plays
        int32_t lowest = slot.value.priority;
        for (const Particle& p : m_particles) lowest = std::min(lowest, priorityOf(p));
        if (lowest >= slot.value.priority) break;
        size_t take = count - free, place = 0, sortedGone = 0;
        std::erase_if(m_particles, [&](const Particle& p) {
            const bool goes = take && priorityOf(p) == lowest;
            sortedGone += goes && place < m_sorted;
            ++place;
            if (!goes) return false;
            --take;
            gone(p);
            ++m_dropped.full;
            return true;
        });
        m_sorted -= sortedGone;
        free = kMaxParticles - m_particles.size();
    }
    const uint32_t fits = static_cast<uint32_t>(std::min<size_t>(count, free));
    m_dropped.full += count - fits;
    return fits;
}

// late: seconds between the moment the particles are due and now, so that nothing depends on the frame rate
void Simulation::emit(uint32_t index, uint32_t emitter, uint32_t count, float late, const Origin& origin, uint32_t link) {
    if (gpu && m_effects[m_instances[index].effect].gpu[emitter]) { // only counted here
        Instance& instance = m_instances[index];
        if (instance.gpu.empty()) instance.gpu.resize(emittersOf(instance).size());
        Gpu& state = instance.gpu[emitter];
        if (!state.births) state.before = instance.position;
        state.births += std::min(count, kMaxGpuCount);
        if (state.left <= 0.0f) ++instance.alive;
        state.left = std::max(emittersOf(instance)[emitter].lifetime, 0.01f);
        return;
    }
    count = room(index, count);
    if (!count) return;
    Instance& instance = m_instances[index];
    Slot& slot = m_effects[instance.effect];
    const Emitter& e = emittersOf(instance)[emitter];
    const Program& graph = slot.graphs[emitter];
    const bool seeded = hasRandomTracks(e) || hasLook(e) || !graph.empty();
    const Vec3 dir = directionOf(e);
    const Mesh* mesh = e.shape == Shape::Mesh && meshes ? meshes(e.shapeMesh) : nullptr;
    Vec3 u, w;
    if (e.shape != Shape::Sphere || e.arc < 360.0f) across(dir, u, w);
    std::vector<float> areas; // of the mesh's triangles, added up: a big one gets more particles
    if (mesh) {
        const auto at = [&](size_t i) { return mesh->positions[mesh->indices[i]]; };
        float sum = 0.0f;
        for (size_t t = 0; t + 2 < mesh->indices.size(); t += 3) areas.push_back(sum += length(cross(at(t + 1) - at(t), at(t + 2) - at(t))));
        if (sum <= 0.0f) mesh = nullptr;
    }
    const bool local = e.space == Space::Local, turn = turned(origin.rotation);
    const bool births = !slot.children[static_cast<size_t>(When::Birth)][emitter].empty(), deaths = !slot.children[static_cast<size_t>(When::Death)][emitter].empty();
    std::vector<Vec4> constants;
    std::unique_ptr<Machine> machine;
    if (!graph.empty()) {
        constants = graphConstants(graph, instance);
        machine = std::make_unique<Machine>(graph, constants, 1);
        if (instance.born.empty()) instance.born.resize(slot.emitters.size());
    }
    const auto moveLate = [&](Particle& p, float dt) {
        Push push;
        if (!graph.has(GraphPhase::Step)) return move<false>(p, e, instance, dt, push);
        pushes(*machine, graph, &p, 1, e, instance, dt, &push);
        move<true>(p, e, instance, dt, push);
    };
    for (uint32_t i = 0; i < count; ++i) {
        // Uniform point in a sphere (rejection sampling) and direction: mixes the main direction and a random direction by spread
        Vec3 ball;
        do {
            ball = Vec3{m_rng.range(-1, 1), m_rng.range(-1, 1), m_rng.range(-1, 1)};
        } while (dot(ball, ball) > 1.0f);
        if (e.arc < 360.0f && e.shape == Shape::Sphere) { // the same point, turned about the main direction into the arc
            float a = dot(ball, u), b = dot(ball, w);
            const float along = dot(ball, dir);
            intoArc(a, b, e.arc);
            ball = u * a + w * b + dir * along;
        }
        const float bl = length(ball);
        const Vec3 random = bl > 1e-4f ? ball * (1.0f / bl) : dir;
        const float spread = std::clamp(e.spread, 0.0f, 1.0f);
        Vec3 start = ball * e.radius, main = dir;
        switch (e.shape) { // the other shapes take their own random numbers, so a sphere's particles stay what they were in format 1
        case Shape::Sphere:
            if (e.shell > 0.0f && bl > 1e-4f) start = ball * ((bl + (1.0f - bl) * std::min(e.shell, 1.0f)) / bl * e.radius);
            break;
        case Shape::Cone:
        case Shape::Ring: {
            float a = 0.0f, b = 0.0f, r2 = 0.0f;
            do {
                a = m_rng.range(-1, 1), b = m_rng.range(-1, 1), r2 = a * a + b * b;
            } while (r2 > 1.0f || r2 < 1e-6f);
            if (e.arc < 360.0f) intoArc(a, b, e.arc);
            float scale = e.shape == Shape::Ring ? 1.0f / std::sqrt(r2) : 1.0f;
            if (e.shape == Shape::Cone && e.shell > 0.0f) scale = (std::sqrt(r2) + (1.0f - std::sqrt(r2)) * std::min(e.shell, 1.0f)) / std::sqrt(r2);
            const Vec3 out = u * (a * scale) + w * (b * scale);
            start = out * e.radius;
            // A cone opens: the farther from its middle, the more a particle leans outward
            if (e.shape == Shape::Cone) main = dir + out * (spread * 1.7f);
            break;
        }
        case Shape::Box: start = {m_rng.range(-0.5f, 0.5f) * e.shapeSize.x, m_rng.range(-0.5f, 0.5f) * e.shapeSize.y, m_rng.range(-0.5f, 0.5f) * e.shapeSize.z}; break;
        case Shape::Edge: start = e.shapeSize * m_rng.range(-0.5f, 0.5f); break;
        case Shape::Mesh:
            if (mesh) {
                const float pick = m_rng.next01() * areas.back();
                const size_t t = std::min<size_t>(static_cast<size_t>(std::upper_bound(areas.begin(), areas.end(), pick) - areas.begin()), areas.size() - 1) * 3;
                float a = m_rng.next01(), b = m_rng.next01();
                if (a + b > 1.0f) a = 1.0f - a, b = 1.0f - b;
                const Vec3 p0 = mesh->positions[mesh->indices[t]], p1 = mesh->positions[mesh->indices[t + 1]], p2 = mesh->positions[mesh->indices[t + 2]];
                start = p0 + (p1 - p0) * a + (p2 - p0) * b;
            }
            break;
        }
        if (!(e.offset == Vec3{})) start = start + e.offset;
        Vec3 v = e.shape == Shape::Cone ? main : lerp(main, random, spread);
        const float vl = length(v);
        v = vl > 1e-4f ? v * (1.0f / vl) : random;
        Particle p;
        const float speed = e.speed * (1.0f - std::clamp(e.speedRandom, 0.0f, 1.0f) * m_rng.next01());
        if (local && slot.played[emitter]) { // in the effect's own space; worldPosition brings it to the world
            p.position = start;
            p.velocity = v * speed;
        } else {
            p.position = origin.position + (turn ? rotate(origin.rotation, start) : start);
            p.velocity = (turn ? rotate(origin.rotation, v) : v) * speed;
            if (e.inherit != 0.0f) p.velocity = p.velocity + origin.velocity * e.inherit;
            if (local) { // played by a particle: from there into the effect's space
                const Quat back = conjugate(instance.rotation);
                p.position = rotate(back, p.position - instance.position);
                p.velocity = rotate(back, p.velocity);
            }
        }
        p.lifetime = std::max(0.01f, e.lifetime * (1.0f - std::clamp(e.lifetimeRandom, 0.0f, 1.0f) * m_rng.next01()));
        p.rotation = m_rng.range(0.0f, kTwoPi);
        if (e.upright == YesNo::Yes) p.rotation = e.angle * (kTwoPi / 360.0f); // the number is drawn either way: the others stay what they are
        p.turn = (m_rng.next() & 1) ? 1.0f : -1.0f;
        if (seeded) p.seed = m_rng.next(); // only then: an effect without "a | b" keeps the numbers it had in format 1
        p.instance = index;
        p.emitter = emitter;
        p.id = ++m_born;
        p.link = link;
        p.order = (static_cast<uint64_t>(instance.play) << 32) | emitter;
        if (machine) {
            p.number = instance.born[emitter]++;
            if (graph.has(GraphPhase::Birth)) {
                const uint32_t has = graph.part(GraphPhase::Birth).outputs;
                fillGraph(*machine, graph.part(GraphPhase::Birth), &p, 1, e, instance, 0.0f);
                machine->run(GraphPhase::Birth, 1);
                if (const Vec3 v = machine->get3(GraphOutput::Position, 0); (has & bitOf(GraphOutput::Position)) && finite(v)) p.position = local || !turned(instance.rotation) ? v : rotate(instance.rotation, v), p.position = local ? p.position : instance.position + p.position;
                if (const Vec3 v = machine->get3(GraphOutput::Velocity, 0); (has & bitOf(GraphOutput::Velocity)) && finite(v)) p.velocity = local || !turned(instance.rotation) ? v : rotate(instance.rotation, v);
                if (const float v = machine->get(GraphOutput::Lifetime, 0); (has & bitOf(GraphOutput::Lifetime)) && finite(v)) p.lifetime = std::clamp(v, 0.01f, std::max(e.lifetime, 0.01f)); // longer, and playLength and the graphics card's room would be wrong
                if (const float v = machine->get(GraphOutput::Angle, 0); (has & bitOf(GraphOutput::Angle)) && finite(v)) p.rotation = v * (kTwoPi / 360.0f);
                remember(p, *machine, has, 0);
            }
        }
        if (births) play(p, When::Birth, worldPosition(p), worldVelocity(p));
        if (late > 0.0f) {
            if (late <= kLongLate) moveLate(p, late);
            else
                for (float left = late; left > 0.0f && p.age < p.lifetime; left -= kMaxLateStep) moveLate(p, std::min(left, kMaxLateStep));
            if (births) playBirths(p, 0.0f);
        }
        if (p.age >= p.lifetime) {
            if (deaths && late <= kLongLate) play(p, When::Death, worldPosition(p), worldVelocity(p)); // not what a prewarm is long past
            continue;
        }
        m_particles.push_back(p);
        ++instance.alive;
        ++slot.alive;
    }
}

// ---------------------------------------------------------------- Emitters played by particles

// Notes what the particle's emitter plays at such a moment; runEvents plays it
void Simulation::play(const Particle& p, When when, Vec3 position, Vec3 velocity) {
    Instance& instance = m_instances[p.instance];
    for (const uint32_t child : m_effects[instance.effect].children[static_cast<size_t>(when)][p.emitter]) {
        const Emitter& e = emittersOf(instance)[child];
        const uint32_t count = scaled(e.count, instance);
        if (!count) continue;
        m_events.push_back({p.instance, child, {position, instance.rotation, velocity}, std::max(e.delay, 0.0f), count, p.id});
        ++instance.alive; // the play isn't over
    }
}

// `rate` of an emitter that plays at birth: it follows the particle for `duration`
void Simulation::playBirths(const Particle& p, float before) {
    Instance& instance = m_instances[p.instance];
    for (const uint32_t child : m_effects[instance.effect].children[static_cast<size_t>(When::Birth)][p.emitter]) {
        const Emitter& e = emittersOf(instance)[child];
        if (!(e.rate > 0.0f)) continue;
        const double perSecond = static_cast<double>(e.rate) * static_cast<double>(share(instance));
        const double from = std::max(static_cast<double>(before) - static_cast<double>(e.delay), 0.0);
        const double to = std::min(static_cast<double>(std::min(p.age, p.lifetime)) - static_cast<double>(e.delay), static_cast<double>(e.duration));
        if (to <= from || perSecond <= 0.0) continue;
        // With a curve the particles come where its integral reaches a whole number
        const bool curved = !(e.rateOverTime == Curve{1.0f});
        const RateSlices slices(e.duration);
        const float mix = curved && e.rateOverTime.random() ? particleMix(p.id * 0x9E3779B1u ^ child, kMixRate) : 0.0f;
        const auto rateAt = [&](double t) { return perSecond * static_cast<double>(slices.factor(e.rateOverTime, t, mix)); };
        const auto sliceEnd = [&](double t) { return (std::floor((t + 1e-9) / slices.width) + 1.0) * slices.width; };
        const auto born = [&](double until) {
            if (!curved) return until * perSecond;
            double sum = 0.0;
            for (double a = 0.0; a < until - 1e-9; a = sliceEnd(a)) sum += rateAt(a) * (std::min(sliceEnd(a), until) - a);
            return sum;
        };
        const double bornFrom = born(from), bornTo = born(to);
        const double first = std::floor(bornFrom + 1e-4), last = std::floor(bornTo + 1e-4);
        const Vec3 at = worldPosition(p), v = worldVelocity(p);
        double a = from, sum = bornFrom; // the curve walked to here
        for (double k = first + 1.0; k <= last && k - first <= 256.0; k += 1.0) {
            double when = k / perSecond;
            if (curved) {
                while (a < to && sum + rateAt(a) * (std::min(sliceEnd(a), to) - a) < k - 1e-4) {
                    sum += rateAt(a) * (std::min(sliceEnd(a), to) - a);
                    a = sliceEnd(a);
                }
                const double rate = rateAt(a);
                when = rate > 0.0 ? std::min(a + (k - sum) / rate, to) : a;
            }
            const float late = static_cast<float>(std::max(to - when, 0.0));
            m_events.push_back({p.instance, child, {at - v * late, instance.rotation, v}, -late, 1, p.id});
            ++instance.alive;
        }
    }
}

void Simulation::runEvents(float dt) {
    for (Event& event : m_events) event.wait -= dt;
    // A particle that is born here may play others in turn: at most as many rounds as emitters can follow each other
    for (int rounds = 0; rounds < 8; ++rounds) {
        m_running.clear();
        std::erase_if(m_events, [&](const Event& event) {
            if (event.wait > 0.0f) return false;
            m_running.push_back(event);
            return true;
        });
        if (m_running.empty()) return;
        const std::vector<Event> running = std::move(m_running);
        for (const Event& event : running) {
            --m_instances[event.instance].alive;
            if (event.emitter < emittersOf(m_instances[event.instance]).size()) emit(event.instance, event.emitter, event.count, -event.wait, event.origin, event.link);
        }
    }
}

// ---------------------------------------------------------------- Graphs

const Program* Simulation::graphOf(const Instance& instance, uint32_t emitter, GraphPhase phase) const {
    const Program& graph = m_effects[instance.effect].graphs[emitter];
    return graph.has(phase) ? &graph : nullptr;
}

std::vector<Vec4> Simulation::graphConstants(const Program& program, const Instance& instance) const {
    return constantsOf(program, instance.params.empty() ? m_effects[instance.effect].value.params : instance.params,
                       {instance.position, instance.velocity, instance.rotation, static_cast<float>(std::fmod(instance.time, 4096.0))});
}

// Size and color by the emitter's fields
Color Simulation::fieldLook(const Particle& p, const Emitter& e, float& size) const {
    const float life = std::clamp(p.age / p.lifetime, 0.0f, 1.0f);
    size = valueOf(e.size, p, life, kMixSize);
    Color color = valueOf(e.color, p, life, kMixColor);
    if (bySpeed(e)) {
        const float fast = std::clamp(length(worldVelocity(p) * valueOf(e.speedScale, p, life, kMixSpeed)) / std::max(e.speedRange, 0.001f), 0.0f, 1.0f);
        size *= valueOf(e.sizeBySpeed, p, fast, kMixSize);
        color = times(color, valueOf(e.colorBySpeed, p, fast, kMixColor));
    }
    return color;
}

// What a program reads of particles of one play's emitter. dt: of the step to come, whose end their age is given for
void Simulation::fillGraph(Machine& machine, const Program::Part& part, const Particle* particles, uint32_t count, const Emitter& e, const Instance& instance, float dt) const {
    const auto reads = [&](GraphInput what) { return (part.inputs & bitOf(what)) != 0; };
    const bool there = e.space == Space::Local, turn = !there && turned(instance.rotation);
    const Quat back = conjugate(instance.rotation);
    for (uint32_t i = 0; i < count; ++i) machine.seed[i] = particles[i].seed;
    if (reads(GraphInput::Position))
        for (uint32_t i = 0; i < count; ++i) {
            const Vec3 at = there ? particles[i].position : particles[i].position - instance.position;
            machine.set(GraphInput::Position, i, turn ? rotate(back, at) : at);
        }
    if (reads(GraphInput::Velocity))
        for (uint32_t i = 0; i < count; ++i) machine.set(GraphInput::Velocity, i, turn ? rotate(back, particles[i].velocity) : particles[i].velocity);
    for (uint32_t i = 0; i < count; ++i) {
        const Particle& p = particles[i];
        machine.set(GraphInput::Age, i, p.age + dt);
        machine.set(GraphInput::Life, i, std::min((p.age + dt) / p.lifetime, 1.0f));
        machine.set(GraphInput::Lifetime, i, p.lifetime);
        machine.set(GraphInput::Number, i, static_cast<float>(p.number));
        machine.set(GraphInput::Step, i, dt);
    }
    for (uint32_t k = 0; k < 4; ++k)
        if (const GraphInput what = static_cast<GraphInput>(static_cast<uint32_t>(GraphInput::MemoryA) + k); reads(what))
            for (uint32_t i = 0; i < count; ++i) machine.set(what, i, particles[i].memory[k]);
    if (reads(GraphInput::Size) || reads(GraphInput::Color) || reads(GraphInput::Alpha))
        for (uint32_t i = 0; i < count; ++i) {
            float size = 0.0f;
            const Color c = fieldLook(particles[i], e, size);
            machine.set(GraphInput::Size, i, size);
            machine.set(GraphInput::Color, i, Vec3{static_cast<float>(c.r()) / 255.0f, static_cast<float>(c.g()) / 255.0f, static_cast<float>(c.b()) / 255.0f});
            machine.set(GraphInput::Alpha, i, static_cast<float>(c.a()) / 255.0f);
        }
}

// Runs the step's part for up to Machine::kMost particles. What they remember and whether they are gone is theirs at once, the rest is for move()
void Simulation::pushes(Machine& machine, const Program& program, Particle* particles, uint32_t count, const Emitter& e, const Instance& instance, float dt, Push* out) const {
    const Program::Part& part = program.part(GraphPhase::Step);
    fillGraph(machine, part, particles, count, e, instance, dt);
    machine.run(GraphPhase::Step, count);
    const bool there = e.space == Space::Local, turn = !there && turned(instance.rotation);
    const auto take = [&](GraphOutput what, Vec3 Push::*to, bool place) {
        if (!(part.outputs & bitOf(what))) return;
        for (uint32_t i = 0; i < count; ++i) {
            Vec3 v = machine.get3(what, i);
            if (!finite(v)) continue;
            if (turn) v = rotate(instance.rotation, v);
            out[i].*to = place && !there ? instance.position + v : v;
            out[i].has |= bitOf(what);
        }
    };
    take(GraphOutput::Force, &Push::force, false);
    take(GraphOutput::Velocity, &Push::velocity, false);
    take(GraphOutput::Position, &Push::position, true);
    for (uint32_t i = 0; i < count; ++i) {
        remember(particles[i], machine, part.outputs, i);
        if ((part.outputs & bitOf(GraphOutput::Kill)) && machine.get(GraphOutput::Kill, i) > 0.0f) out[i].has |= bitOf(GraphOutput::Kill);
    }
}

// Of m_particles[from..to), all of one play's emitter
void Simulation::graphLooks(const Program& program, size_t from, size_t to, const Emitter& e, const Instance& instance, std::vector<GraphLook>& out) const {
    out.clear();
    const std::vector<Vec4> constants = graphConstants(program, instance);
    const auto machine = std::make_unique<Machine>(program, constants, static_cast<uint32_t>(std::min<size_t>(to - from, Machine::kMost)));
    const Program::Part& part = program.part(GraphPhase::Look);
    for (; from < to; from += Machine::kMost) {
        const uint32_t count = static_cast<uint32_t>(std::min<size_t>(to - from, Machine::kMost));
        fillGraph(*machine, part, &m_particles[from], count, e, instance, 0.0f);
        machine->run(GraphPhase::Look, count);
        for (uint32_t i = 0; i < count; ++i)
            out.push_back({machine->get(GraphOutput::Size, i), machine->get(GraphOutput::Alpha, i), machine->get(GraphOutput::Angle, i) * (kTwoPi / 360.0f), machine->get3(GraphOutput::Color, i)});
    }
}

// A particle's size and color with what its graph says instead
void Simulation::applyLook(const GraphLook& look, uint32_t has, float& size, Color& color) {
    const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    if ((has & bitOf(GraphOutput::Size)) && finite(look.size)) size = std::max(look.size, 0.0f);
    if ((has & bitOf(GraphOutput::Color)) && finite(look.color)) color = Color::rgb(byte(look.color.x), byte(look.color.y), byte(look.color.z), color.a());
    if ((has & bitOf(GraphOutput::Alpha)) && finite(look.alpha)) color = Color::rgb(color.r(), color.g(), color.b(), byte(look.alpha));
}

// ---------------------------------------------------------------- Motion

Vec3 Simulation::worldPosition(const Particle& p) const {
    const Instance& instance = m_instances[p.instance];
    if (emittersOf(instance)[p.emitter].space == Space::World) return p.position;
    return instance.position + rotate(instance.rotation, p.position);
}

Vec3 Simulation::worldVelocity(const Particle& p) const {
    const Instance& instance = m_instances[p.instance];
    if (emittersOf(instance)[p.emitter].space == Space::World) return p.velocity;
    return instance.velocity + rotate(instance.rotation, p.velocity);
}

template <bool kPushed>
void Simulation::move(Particle& p, const Emitter& e, const Instance& instance, float dt, const Push& push) {
    p.age += dt;
    const float life = std::min(p.age / p.lifetime, 1.0f);
    const bool local = e.space == Space::Local;
    const Quat back = conjugate(instance.rotation);
    const float gravity = valueOf(e.gravity, p, life, kMixGravity) * dt;
    if (local && turned(instance.rotation)) p.velocity = p.velocity + rotate(back, Vec3{0.0f, -gravity, 0.0f}); // down is the world's
    else p.velocity.y -= gravity;
    // Pushes, around the effect's place; vortex, orbit and radial speed around the emitter's
    const Vec3 center = local ? Vec3{} : instance.position;
    const auto turnedBy = [&](Vec3 v) { return local || !turned(instance.rotation) ? v : rotate(instance.rotation, v); };
    const Vec3 own = center + turnedBy(e.offset);
    if (e.vortex != 0.0f) {
        const Vec3 way = cross(turnedBy(directionOf(e)), p.position - own);
        const float len = length(way);
        if (len > 1e-4f) p.velocity = p.velocity + way * (e.vortex * dt / len);
    }
    if (e.attract != 0.0f) {
        const Vec3 to = center + turnedBy(e.attractTo) - p.position;
        const float len = length(to);
        if (len > 1e-3f) p.velocity = p.velocity + to * (e.attract * dt / std::max(len, 0.1f)); // softer close by, or it shoots through
    }
    if (e.noise != 0.0f) {
        const float drift = static_cast<float>(std::fmod(instance.time, 4096.0)) * e.noiseSpeed;
        p.velocity = p.velocity + curlNoise(p.position * (1.0f / std::max(e.noiseSize, 0.01f)) + Vec3{drift, drift * 0.71f, drift * 0.37f}) * (e.noise * dt);
    }
    const auto given = [&push](GraphOutput what) { return kPushed && (push.has & bitOf(what)); };
    if (given(GraphOutput::Force)) p.velocity = p.velocity + push.force * dt;
    const float keep = std::max(0.0f, 1.0f - valueOf(e.drag, p, life, kMixDrag) * dt);
    if (e.wind == Vec3{}) p.velocity = p.velocity * keep;
    else {
        const Vec3 wind = local ? rotate(back, e.wind) : e.wind;
        p.velocity = wind + (p.velocity - wind) * keep;
    }
    if (given(GraphOutput::Velocity)) p.velocity = push.velocity;
    const Vec3 from = p.position;
    p.position = p.position + p.velocity * (valueOf(e.speedScale, p, life, kMixSpeed) * dt);
    if (const float turns = valueOf(e.orbit, p, life, kMixOrbit); turns != 0.0f) { // its velocity turns with it, so that drag and gravity stay right
        const Vec3 axis = turnedBy(directionOf(e));
        const float angle = turns * kTwoPi * dt;
        p.position = own + around(p.position - own, axis, angle);
        p.velocity = around(p.velocity, axis, angle);
    }
    if (const float out = valueOf(e.radial, p, life, kMixRadial); out != 0.0f) {
        const Vec3 way = p.position - own;
        const float len = length(way);
        if (len > 1e-4f) p.position = p.position + way * (std::max(out * dt, -len) / len);
    }
    if (given(GraphOutput::Position)) {
        p.position = push.position;
        if (!given(GraphOutput::Velocity) && dt > 0.0f) p.velocity = (p.position - from) * (1.0f / dt); // for what is stretched along it, and a collision
    }
    p.rotation += valueOf(e.spin, p, life, kMixSpin) * kTwoPi * p.turn * dt;
    if (given(GraphOutput::Kill)) {
        p.age = p.lifetime;
        return;
    }
    if (e.collide != Collide::None) collide(p, e, instance, from);
    if (!e.colliders.empty() && p.age < p.lifetime) hitColliders(p, e, instance, from);
}

// Colliders are from the effect's place and turn with it: worked out in the effect's own space
void Simulation::hitColliders(Particle& p, const Emitter& e, const Instance& instance, Vec3 from) {
    const bool local = e.space == Space::Local;
    const Quat back = conjugate(instance.rotation);
    const auto own = [&](Vec3 at) { return local ? at : rotate(back, at - instance.position); };
    const Vec3 a = own(from), b = own(p.position);
    const Collider* first = nullptr;
    Touch nearest;
    for (const Collider& c : e.colliders) {
        Touch t = touch(c, a, b);
        if (t.inside && c.kill) t.hit = true, t.t = 0.0f; // born in it, or it came over the particle
        if (t.hit && (!first || t.t < nearest.t || (t.t == nearest.t && c.kill))) first = &c, nearest = t;
    }
    if (!first) return;
    const Vec3 n = nearest.normal;
    Vec3 v = local ? p.velocity : rotate(back, p.velocity);
    const Vec3 at = lerp(a, b, nearest.t) + n * 1e-3f;
    const auto world = [&](Vec3 position) { return instance.position + rotate(instance.rotation, position); };
    const float into = -dot(v, n);
    if (first->kill) {
        p.age = p.lifetime;
        p.position = local ? at : world(at);
        play(p, When::Collision, world(at), rotate(instance.rotation, v));
        return;
    }
    const Vec3 along = v + n * into;
    const bool rests = into < kRestSpeed;
    if (into > 0.0f) v = along * (1.0f - std::clamp(e.friction, 0.0f, 1.0f)) + n * (rests ? 0.0f : into * std::clamp(e.bounce, 0.0f, 1.0f));
    if (into > 0.0f && !rests) {
        p.age += p.lifetime * std::clamp(e.hitLoss, 0.0f, 1.0f);
        play(p, When::Collision, world(at), rotate(instance.rotation, v));
    }
    p.position = local ? at : world(at);
    p.velocity = local ? v : rotate(instance.rotation, v);
}

void Simulation::collide(Particle& p, const Emitter& e, const Instance& instance, Vec3 from) {
    const bool local = e.space == Space::Local;
    const auto world = [&](Vec3 at) { return local ? instance.position + rotate(instance.rotation, at) : at; };
    const Vec3 a = world(from), b = world(p.position);
    Hit hit;
    if (e.collide == Collide::Floor) {
        const float height = instance.position.y + e.floor;
        if (b.y >= height || a.y < height - 1e-3f) return; // above it, or born below
        const float t = a.y > b.y ? std::clamp((a.y - height) / (a.y - b.y), 0.0f, 1.0f) : 0.0f;
        hit = {lerp(a, b, t), {0.0f, 1.0f, 0.0f}};
        hit.position.y = height;
    } else if (!collider || !collider(a, b, hit)) return;
    Vec3 v = local ? rotate(instance.rotation, p.velocity) : p.velocity;
    const float into = -dot(v, hit.normal);
    if (into <= 0.0f) return;
    const Vec3 along = v + hit.normal * into;
    const bool rests = into < kRestSpeed;
    v = along * (1.0f - std::clamp(e.friction, 0.0f, 1.0f)) + hit.normal * (rests ? 0.0f : into * std::clamp(e.bounce, 0.0f, 1.0f));
    const Vec3 at = hit.position + hit.normal * 1e-3f; // off the surface, or the next step starts inside it
    if (!rests) {
        p.age += p.lifetime * std::clamp(e.hitLoss, 0.0f, 1.0f);
        play(p, When::Collision, at, v);
    }
    p.position = local ? rotate(conjugate(instance.rotation), at - instance.position) : at;
    p.velocity = local ? rotate(conjugate(instance.rotation), v) : v;
}

void Simulation::step(float dt) {
    if (dt > 0.0f)
        for (Instance& instance : m_instances)
            if (instance.used) instance.velocity = (instance.position - instance.before) * (1.0f / dt), instance.time += dt;
    std::unique_ptr<Machine> machine;
    std::vector<Vec4> constants;
    Push push[Machine::kMost];
    const Program* graph = nullptr; // of the particles of this order
    uint64_t order = ~0ull;
    size_t pushed = 0, pushedFrom = 0; // m_particles[pushedFrom..pushed) have theirs
    for (size_t i = 0; i < m_particles.size(); ++i) {
        Particle& p = m_particles[i];
        const Instance& instance = m_instances[p.instance];
        const float before = p.age;
        const Emitter& e = emittersOf(instance)[p.emitter];
        if (p.order != order) order = p.order, graph = graphOf(instance, p.emitter, GraphPhase::Step);
        if (graph) { // for the next ones of the same emitter at once
            if (i >= pushed) {
                const bool same = i && m_particles[i - 1].order == p.order && machine;
                pushedFrom = i, pushed = i + 1;
                while (pushed < m_particles.size() && pushed - i < Machine::kMost && m_particles[pushed].order == p.order) ++pushed;
                if (!same) {
                    machine.reset(); // it refers to the constants
                    constants = graphConstants(*graph, instance);
                    machine = std::make_unique<Machine>(*graph, constants);
                }
                std::fill_n(push, pushed - i, Push{});
                pushes(*machine, *graph, &p, static_cast<uint32_t>(pushed - i), e, instance, dt, push);
            }
            move<true>(p, e, instance, dt, push[i - pushedFrom]);
        } else move<false>(p, e, instance, dt, push[0]);
        if (!m_effects[instance.effect].children[static_cast<size_t>(When::Birth)][p.emitter].empty()) playBirths(p, before);
    }
    std::erase_if(m_particles, [this](const Particle& p) {
        const bool over = p.age >= p.lifetime;
        if (over) {
            play(p, When::Death, worldPosition(p), worldVelocity(p));
            gone(p);
        }
        return over;
    });
    m_sorted = m_particles.size();
    for (uint32_t i = 0; i < m_instances.size() && m_live; ++i)
        if (m_instances[i].used && m_instances[i].emitting) emission(i, dt, false);
    runEvents(dt);
    for (Instance& instance : m_instances)
        for (Gpu& state : instance.gpu) {
            if (state.left <= 0.0f) continue;
            state.dt += dt;
            if ((state.left -= dt) <= 0.0f && instance.used) --instance.alive;
        }
    for (uint32_t i = 0; i < m_instances.size(); ++i) {
        m_instances[i].before = m_instances[i].position;
        release(i);
    }
    sortParticles();
}

// ---------------------------------------------------------------- Drawing

void Simulation::draw(std::vector<Drawn>& out) const { draw(out, nullptr); }

// What an emitter that hasLook adds to its particles, out[from..to): cells, axes, and the pieces that a ribbon or beam is made of
void Simulation::drawRun(std::vector<Drawn>& out, size_t from, size_t to, const Emitter& e) const {
    // Filled by drawOne: look, life, random, axis (the velocity, until now)
    const size_t count = to - from;
    if (e.draw == Draw::Ribbon) {
        std::vector<Drawn> points(out.begin() + static_cast<std::ptrdiff_t>(from), out.end());
        out.resize(from);
        std::stable_sort(points.begin(), points.end(), [](const Drawn& a, const Drawn& b) { return a.rotation < b.rotation; }); // drawOne put the link there
        for (size_t begin = 0; begin < count;) {
            size_t end = begin + 1;
            while (end < count && points[end].rotation == points[begin].rotation) ++end;
            float total = 0.0f;
            for (size_t i = begin + 1; i < end; ++i) total += length(points[i].position - points[i - 1].position);
            const float picture = e.pictureLength > 0.0f ? e.pictureLength : std::max(total, 1e-6f);
            float along = 0.0f;
            const auto way = [&](size_t i) { return normal(points[std::min(i + 1, end - 1)].position - points[i > begin ? i - 1 : begin].position); };
            for (size_t i = begin; i + 1 < end; ++i) {
                const Drawn &a = points[i], &b = points[i + 1];
                const float len = length(b.position - a.position);
                if (len < 1e-5f) continue; // born at the same place
                Drawn d = a;
                d.position = lerp(a.position, b.position, 0.5f);
                d.axis = (b.position - a.position) * 0.5f;
                d.sizeEnd = b.size, d.colorEnd = b.color;
                d.segment = true;
                d.startWay = way(i), d.endWay = way(i + 1);
                d.rotation = 0.0f;
                const float v = std::fmod(along / picture, 1.0f); // up along the band: the picture's bottom is at its start
                d.cell[0] = 0.0f, d.cell[1] = 1.0f - v - len / picture, d.cell[2] = 1.0f, d.cell[3] = 1.0f - v;
                along += len;
                out.push_back(d);
            }
            begin = end;
        }
        return;
    }
    if (e.draw != Draw::Beam) {
        if (e.sort == Sort::Distance && m_hasEye) {
            const auto far = [&](const Drawn& d) {
                const Vec3 way = d.position - m_eye;
                return dot(way, way);
            };
            std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(), [&](const Drawn& a, const Drawn& b) { return far(a) > far(b); });
        }
        return;
    }
    std::vector<Drawn> beams(out.begin() + static_cast<std::ptrdiff_t>(from), out.end());
    out.resize(from);
    const uint32_t parts = std::clamp(e.beamParts, 1u, 64u);
    for (const Drawn& beam : beams) {
        const Vec3 target = beam.axis; // drawOne put it there
        Vec3 u, v;
        const Vec3 line = target - beam.position;
        const float len = length(line);
        if (len < 1e-4f) continue;
        across(line * (1.0f / len), u, v);
        const float picture = e.pictureLength > 0.0f ? e.pictureLength : len;
        const auto point = [&](uint32_t i) {
            const float t = static_cast<float>(i) / static_cast<float>(parts);
            const Vec3 at = lerp(beam.position, target, t);
            if (e.beamNoise <= 0.0f || i == 0 || i == parts) return at;
            // Between two shapes of the jitter, smoothly
            const float time = beam.rotation * kBeamShake, whole = std::floor(time), mix = eased(Ease::Smooth, time - whole);
            const auto stray = [&](uint32_t what) {
                const int32_t seed = static_cast<int32_t>(beam.random * 8388608.0f), shape = static_cast<int32_t>(whole);
                return lattice(static_cast<int32_t>(i), shape, seed, what) * (1.0f - mix) + lattice(static_cast<int32_t>(i), shape + 1, seed, what) * mix;
            };
            const float amount = e.beamNoise * std::min(1.0f, 4.0f * std::min(t, 1.0f - t));
            return at + u * (stray(kMixBeam) * amount) + v * (stray(kMixBeam + 1) * amount);
        };
        for (uint32_t i = 0; i < parts; ++i) {
            const Vec3 a = point(i), b = point(i + 1);
            Drawn d = beam;
            d.position = lerp(a, b, 0.5f);
            d.axis = (b - a) * 0.5f;
            d.segment = true;
            d.startWay = normal(b - point(i ? i - 1 : 0)), d.endWay = normal(point(std::min(i + 2, parts)) - a);
            d.rotation = 0.0f;
            const float v0 = std::fmod(static_cast<float>(i) / static_cast<float>(parts) * len / picture, 1.0f);
            d.cell[0] = 0.0f, d.cell[1] = 1.0f - v0 - len / static_cast<float>(parts) / picture, d.cell[2] = 1.0f, d.cell[3] = 1.0f - v0;
            out.push_back(d);
        }
    }
}

uint32_t Simulation::draw(std::vector<Drawn>& out, const std::function<bool(Vec3, float)>& visible) const {
    out.reserve(out.size() + m_particles.size());
    uint32_t hidden = 0;
    std::vector<GraphLook> graphed;
    const auto drawOne = [&](const Particle& p, const Emitter& e, bool look, const GraphLook* given, uint32_t has) {
        const float life = std::clamp(p.age / p.lifetime, 0.0f, 1.0f);
        Drawn d;
        d.position = e.space == Space::Local ? worldPosition(p) : p.position;
        d.color = fieldLook(p, e, d.size);
        float rotation = p.rotation;
        if (given) {
            applyLook(*given, has, d.size, d.color);
            if ((has & bitOf(GraphOutput::Angle)) && finite(given->angle)) rotation = given->angle;
        }
        d.rotation = rotation;
        d.softness = e.softness;
        d.softDepth = e.softDepth;
        d.blend = e.blend;
        if (look) {
            d.look = &e;
            d.sizeEnd = d.size, d.colorEnd = d.color;
            d.life = life, d.random = particleMix(p.seed, kMixShader);
            const Instance& instance = m_instances[p.instance];
            switch (e.draw) {
            case Draw::Stretched: {
                const Vec3 v = worldVelocity(p) * valueOf(e.speedScale, p, life, kMixSpeed);
                const float speed = length(v);
                if (speed > 1e-4f) d.axis = v * ((d.size * 0.5f + speed * std::max(e.stretch, 0.0f) * 0.5f) / speed);
                break;
            }
            case Draw::Ribbon: d.rotation = static_cast<float>(p.link & 0xFFFFFFu); break; // drawRun joins those of one link
            case Draw::Beam:
                d.axis = instance.aimed ? instance.target : instance.position + rotate(instance.rotation, e.beamTo);
                d.rotation = p.age;
                break;
            case Draw::Mesh: { // it tumbles about an axis of its own
                const float z = particleMix(p.seed, kMixAxis) * 2.0f - 1.0f, a = particleMix(p.seed, kMixAxis + 16) * kTwoPi, r = std::sqrt(std::max(1.0f - z * z, 0.0f));
                const float s = std::sin(rotation * 0.5f);
                d.turn = {r * std::cos(a) * s, r * std::sin(a) * s, z * s, std::cos(rotation * 0.5f)};
                if (e.orient == Orient::Fixed) d.turn = instance.rotation * axisAngle({0, 1, 0}, rotation);
                else if (e.orient == Orient::Velocity) {
                    const Vec3 way = normal(worldVelocity(p) * valueOf(e.speedScale, p, life, kMixSpeed));
                    d.turn = (way == Vec3{} ? Quat{} : upTo(way)) * axisAngle({0, 1, 0}, rotation);
                }
                if (!(e.meshAngle == Vec3{})) d.turn = d.turn * turnedBy(e.meshAngle);
                break;
            }
            case Draw::Sprite:
                if (e.facing == Facing::Flat) d.flat = true, d.axis = rotate(instance.rotation, directionOf(e));
                if (hasHeight(e)) d.tall = true, d.sizeEnd = d.size * std::max(valueOf(e.aspect, p, life, kMixAspect), 0.0f);
                break;
            case Draw::Distortion: break;
            }
            const uint32_t columns = std::clamp(e.columns, 1u, 64u), cells = columns * std::clamp(e.rows, 1u, 64u);
            if (cells > 1 && !e.texture.empty() && e.draw <= Draw::Stretched) {
                const bool random = e.frameStart == FrameStart::Random, around = random || e.fps > 0.0f;
                float cell = e.fps > 0.0f ? p.age * e.fps : life * static_cast<float>(cells) * 0.9999f;
                if (random) cell += particleMix(p.seed, kMixCell) * static_cast<float>(cells);
                const uint32_t first = static_cast<uint32_t>(cell) % cells, second = around ? (first + 1) % cells : std::min(first + 1, cells - 1);
                const auto place = [&](uint32_t i, float* to) {
                    const float w = 1.0f / static_cast<float>(columns), h = static_cast<float>(columns) / static_cast<float>(cells);
                    to[0] = static_cast<float>(i % columns) * w, to[1] = static_cast<float>(i / columns) * h;
                    to[2] = to[0] + w, to[3] = to[1] + h;
                };
                place(first, d.cell), place(second, d.next);
                if (e.frameBlend == YesNo::Yes) d.cellMix = cell - std::floor(cell);
            }
        }
        out.push_back(d);
    };
    for (size_t i = 0; i < m_particles.size();) { // one play after another: `order` starts with the play
        const Instance& instance = m_instances[m_particles[i].instance];
        const std::vector<Emitter>& emitters = emittersOf(instance);
        const size_t start = out.size();
        size_t end = i;
        while (end < m_particles.size() && m_particles[end].instance == m_particles[i].instance) { // one emitter after another
            const uint32_t emitter = m_particles[end].emitter;
            const Emitter& e = emitters[emitter];
            const bool look = hasLook(e);
            const size_t run = out.size();
            const size_t first = end;
            size_t last = end;
            while (last < m_particles.size() && m_particles[last].instance == m_particles[i].instance && m_particles[last].emitter == emitter) ++last;
            const Program* const graph = graphOf(instance, emitter, GraphPhase::Look);
            if (graph) graphLooks(*graph, first, last, e, instance, graphed);
            for (; end < last; ++end) drawOne(m_particles[end], e, look, graph ? &graphed[end - first] : nullptr, graph ? graph->part(GraphPhase::Look).outputs : 0);
            if (look || e.sort == Sort::Distance) drawRun(out, run, out.size(), e);
        }
        i = end;
        if (!visible) continue;
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (size_t k = start; k < out.size(); ++k) {
            const Drawn& d = out[k];
            const Vec3 at = d.position;
            // The square's corner, turned any way; a model may be bigger than its size says
            const float half = std::max(d.size, d.sizeEnd) * (d.look && d.look->draw == Draw::Mesh ? 2.0f : 0.70711f);
            const Vec3 reach{half + std::fabs(d.axis.x), half + std::fabs(d.axis.y), half + std::fabs(d.axis.z)};
            lo = {std::min(lo.x, at.x - reach.x), std::min(lo.y, at.y - reach.y), std::min(lo.z, at.z - reach.z)};
            hi = {std::max(hi.x, at.x + reach.x), std::max(hi.y, at.y + reach.y), std::max(hi.z, at.z + reach.z)};
        }
        if (start == out.size() || visible(lerp(lo, hi, 0.5f), length(hi - lo) * 0.5f)) continue;
        hidden += static_cast<uint32_t>(out.size() - start);
        out.resize(start);
    }
    return hidden;
}

void Simulation::lights(std::vector<Light>& out, size_t most) const {
    const size_t start = out.size();
    const uint32_t* instance = nullptr;
    const std::vector<Emitter>* emitters = nullptr;
    std::vector<GraphLook> graphed;
    size_t graphedTo = 0, graphedFrom = 0;
    for (size_t i = 0; i < m_particles.size(); ++i) {
        const Particle& p = m_particles[i];
        if (!instance || *instance != p.instance) instance = &p.instance, emitters = &emittersOf(m_instances[p.instance]);
        const Emitter& e = (*emitters)[p.emitter];
        if (!(e.light > 0.0f) || !(e.lightRange > 0.0f)) continue;
        Color color = valueOf(e.color, p, std::clamp(p.age / p.lifetime, 0.0f, 1.0f), kMixColor);
        if (const Program* graph = graphOf(m_instances[p.instance], p.emitter, GraphPhase::Look)) {
            if (i >= graphedTo) {
                graphedFrom = i, graphedTo = i + 1;
                while (graphedTo < m_particles.size() && m_particles[graphedTo].order == p.order) ++graphedTo;
                graphLooks(*graph, graphedFrom, graphedTo, e, m_instances[p.instance], graphed);
            }
            float size = 0.0f;
            applyLook(graphed[i - graphedFrom], graph->part(GraphPhase::Look).outputs, size, color);
        }
        const float strength = e.light * static_cast<float>(color.a()) / 255.0f;
        if (strength > 0.0f) out.push_back({worldPosition(p), e.lightRange, strength, color});
    }
    if (out.size() - start <= most) return;
    const auto stronger = [](const Light& a, const Light& b) { return a.strength * a.range > b.strength * b.range; };
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(start), out.end(), stronger);
    out.resize(start + most);
}

void Simulation::takeGpu(std::vector<GpuEmitter>& out) {
    for (Instance& instance : m_instances) {
        if (!instance.used) continue;
        for (size_t i = 0; i < instance.gpu.size(); ++i) {
            Gpu& state = instance.gpu[i];
            if (state.left <= 0.0f) continue;
            const Emitter& e = emittersOf(instance)[i];
            GpuEmitter g;
            g.key = (static_cast<uint64_t>(instance.play) << 32) | i;
            g.emitter = &e;
            g.position = instance.position, g.before = state.before;
            g.velocity = instance.velocity * e.inherit;
            g.rotation = instance.rotation;
            g.dt = state.dt;
            g.time = static_cast<float>(std::fmod(instance.time, 4096.0));
            g.firstBirth = state.taken, g.births = state.births - state.taken;
            g.capacity = gpuCapacity(e);
            if (const Program& graph = m_effects[instance.effect].graphs[i]; !graph.empty()) {
                g.graph = packed(graph, graphConstants(graph, instance));
                g.graphLook = graph.has(GraphPhase::Look);
            }
            out.push_back(g);
            state.taken = state.births, state.dt = 0.0f, state.before = instance.position;
        }
    }
}

uint32_t gpuCapacity(const Emitter& e) {
    constexpr double kFast = 20.0; // m/s, for `distance`
    const double life = std::max(static_cast<double>(e.lifetime), 0.01), duration = std::max(static_cast<double>(e.duration), 0.01);
    double round = e.count;
    for (const Burst& burst : e.bursts) round += burst.count;
    const bool loop = e.loop == Loop::Yes;
    const double most = round * (loop ? std::ceil(life / duration) + 1.0 : 1.0) + (e.rate + e.distance * kFast) * (loop ? life : std::min(life, duration)) * 1.05 + 1.0;
    uint32_t room = 256;
    while (room < most && room < kMaxGpuCount) room *= 2;
    return room;
}

void Simulation::clear() {
    m_particles.clear();
    m_sorted = 0;
    m_events.clear();
    m_instances.clear();
    m_free.clear();
    m_live = 0;
    for (Slot& slot : m_effects) slot.alive = 0;
}

// ---------------------------------------------------------------- About an effect

bool loops(const Effect& effect) {
    return std::any_of(effect.emitters.begin(), effect.emitters.end(), [](const Emitter& e) { return e.from.empty() && e.loop == Loop::Yes; });
}

float playLength(const Effect& effect) {
    std::vector<Emitter> emitters;
    for (const Emitter& e : effect.emitters) emitters.push_back(resolved(e, effect.params));
    float longest = 0.01f;
    for (size_t i = 0; i < emitters.size(); ++i) {
        float length = 0.0f;
        for (int at = static_cast<int>(i); at >= 0; at = sourceOf(effect, static_cast<size_t>(at))) {
            const Emitter& e = emitters[static_cast<size_t>(at)];
            const bool runs = e.from.empty() ? e.rate > 0.0f || e.distance > 0.0f || !e.bursts.empty() || e.loop == Loop::Yes : false;
            length += std::max(e.delay, 0.0f) + std::max(e.lifetime, 0.01f) + (runs ? std::max(e.duration, 0.0f) : 0.0f);
        }
        if (!sourceMissing(effect, i)) longest = std::max(longest, length);
    }
    return longest;
}

Cost measureCost(const Effect& effect) {
    constexpr float kStep = 1.0f / 60.0f;
    constexpr int kMaxSteps = 60 * 60; // a minute: a longer life has long been past its peak
    constexpr int kMaxEndlessSteps = 60 * 10;
    const float height = 2.0f * kCostDistance * std::tan(3.14159265f / 6.0f), screen = height * height * 16.0f / 9.0f;
    Cost cost;
    Simulation sim;
    double thousands = 0.0; // of emitters for the graphics card: fewer are measured and counted up
    for (size_t i = 0; i < effect.emitters.size(); ++i)
        if (effect.emitters[i].gpu == YesNo::Yes && !gpuProblem(effect, i)) thousands += gpuCapacity(resolved(effect.emitters[i], effect.params));
    const float part = static_cast<float>(std::min(1.0, kMaxParticles * 0.5 / std::max(thousands, 1.0)));
    sim.setQuality(part);
    std::vector<Drawn> drawn;
    cost.endless = loops(effect);
    const uint32_t index = sim.add(effect);
    int steps = kMaxSteps;
    if (cost.endless) { // held, or it would stop after a round. Two rounds and the longest life: by then it is as full as it gets
        sim.play(index, {});
        steps = std::clamp(static_cast<int>(playLength(effect) * 2.0f / kStep), 1, kMaxEndlessSteps);
    } else sim.spawn(index, {});
    for (int i = 0; i < steps && !sim.idle(); ++i) {
        drawn.clear();
        sim.draw(drawn);
        float area = 0.0f;
        for (const Drawn& d : drawn) { // the renderer draws the whole square
            const float along = d.flat ? 0.0f : length(d.axis) * 2.0f;
            area += std::min(along > 0.0f ? along * (d.size + d.sizeEnd) * 0.5f : d.size * (d.tall ? d.sizeEnd : d.size), screen);
        }
        area /= part;
        if (area / screen > cost.screens) cost.screens = area / screen, cost.worstAt = static_cast<float>(i) * kStep;
        cost.particles = std::max(cost.particles, static_cast<uint32_t>(static_cast<float>(sim.particles().size()) / part + 0.5f));
        sim.step(kStep);
        cost.seconds = static_cast<float>(i + 1) * kStep;
    }
    if (cost.endless) cost.seconds = playLength(effect);
    return cost;
}

} // namespace mkfx
