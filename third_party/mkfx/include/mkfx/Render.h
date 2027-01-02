#pragma once

// From the particles of a Simulation to what mkrender draws. The engine (module-feedback) and MkFx's preview both draw effects through this, so what
// the tool shows is what the game shows. Only a header, and only for those who have mkrender: the mkfx library itself doesn't need a renderer.
#include "mkfx/Sim.h"

#include <mkrender/DrawList.h>
#include <mkrender/Renderer.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mkfx {

static_assert(kMaxParticles == mkrender::kMaxParticlesPerFrame);
static_assert(kMaxGpuCount == mkrender::kMaxGpuParticles);

inline mkrender::Vec3 toRender(Vec3 v) { return {v.x, v.y, v.z}; }

inline uint32_t lookFlags(const Emitter& e) {
    return (e.blend == Blend::Add ? mkrender::kLookAdditive : e.blend == Blend::Multiply ? mkrender::kLookMultiply : 0u) |
           (e.lit == YesNo::Yes ? mkrender::kLookLit : 0u) | mkrender::particleSoftFlags(e.softDepth);
}

inline mkrender::ParticleLook toLook(const Drawn& d, uint32_t flags, uint32_t texture) {
    mkrender::ParticleLook p;
    p.position = toRender(d.position), p.axis = toRender(d.axis);
    p.size = d.size, p.sizeEnd = d.sizeEnd;
    p.color = d.color.value, p.colorEnd = d.colorEnd.value;
    p.softness = d.softness;
    p.flags = flags | (d.segment ? mkrender::kLookSegment : 0u) | (d.flat ? mkrender::kLookFlat : 0u) | (d.tall ? mkrender::kLookTall : 0u);
    p.texture = texture;
    p.rotation = d.segment ? mkrender::packDirection(toRender(d.startWay)) : mkrender::particleBits(d.rotation);
    p.frameMix = d.segment ? mkrender::packDirection(toRender(d.endWay)) : mkrender::particleBits(d.cellMix);
    p.life = mkrender::particleLife(d.life, d.random);
    std::copy(d.cell, d.cell + 4, p.uv0);
    std::copy(d.next, d.next + 4, p.uv1);
    return p;
}

// An emitter for the graphics card (mkrender::GpuParticles says what the numbers are)
inline mkrender::GpuParticles toGpu(const GpuEmitter& g) {
    const Emitter& e = *g.emitter;
    const bool local = e.space == Space::Local;
    mkrender::GpuParticles p;
    p.position = toRender(g.position), p.before = toRender(g.before);
    p.rotation[0] = g.rotation.x, p.rotation[1] = g.rotation.y, p.rotation[2] = g.rotation.z, p.rotation[3] = g.rotation.w;
    p.dt = g.dt, p.time = g.time;
    p.births = g.births, p.firstBirth = g.firstBirth;
    p.seed = static_cast<uint32_t>(g.key >> 32) * 0x9E3779B9u ^ static_cast<uint32_t>(g.key);
    p.inheritedVelocity = toRender(g.velocity);
    p.shape = static_cast<float>(e.shape), p.radius = e.radius, p.spread = e.spread;
    p.shapeSize = toRender(e.shapeSize);
    p.speed = e.speed, p.speedRandom = e.speedRandom, p.lifetime = e.lifetime, p.lifetimeRandom = e.lifetimeRandom;
    Vec3 direction, u, v;
    shapeAxes(e, direction, u, v);
    p.direction = toRender(direction), p.u = toRender(u), p.v = toRender(v);
    p.wind = toRender(e.wind);
    p.vortex = e.vortex, p.attract = e.attract, p.noise = e.noise, p.noiseSize = e.noiseSize, p.noiseSpeed = e.noiseSpeed;
    p.attractTo = local ? toRender(e.attractTo) : toRender(rotate(g.rotation, e.attractTo)) + p.position;
    p.bounce = e.bounce, p.friction = e.friction, p.hitLoss = e.hitLoss, p.floorHeight = g.position.y + e.floor;
    p.stretch = e.draw == Draw::Stretched ? std::max(e.stretch, 1e-6f) : 0.0f; // 0 would be a square
    p.softness = e.softness;
    const uint32_t columns = std::clamp(e.columns, 1u, 64u), rows = std::clamp(e.rows, 1u, 64u);
    if (!e.texture.empty()) p.cells = static_cast<float>(columns * rows), p.cellRate = e.fps, p.grid = columns | rows << 16;
    p.state = (local ? mkrender::kGpuParticlesLocal : 0u) | (e.collide == Collide::Floor ? mkrender::kGpuParticlesFloor : 0u) |
              (e.collide == Collide::World ? mkrender::kGpuParticlesDepth : 0u) | (e.frameBlend == YesNo::Yes ? mkrender::kGpuParticlesCellBlend : 0u) |
              (e.frameStart == FrameStart::Random ? mkrender::kGpuParticlesCellRandom : 0u) |
              (e.upright == YesNo::Yes ? mkrender::kGpuParticlesUpright : 0u) | (g.graphLook ? mkrender::kGpuParticlesGraphLook : 0u);
    for (uint32_t i = 0; i < 16; ++i) {
        const float at = static_cast<float>(i) / 15.0f;
        const auto both = [at](const Curve& curve, float* to) { to[0] = sample(curve, at, 0.0f), to[1] = sample(curve, at, 1.0f); };
        both(e.size, p.sizeGravity[i]), both(e.gravity, p.sizeGravity[i] + 2);
        both(e.drag, p.dragSpin[i]), both(e.spin, p.dragSpin[i] + 2);
        p.color[i][0] = sample(e.color, at, 0.0f).value, p.color[i][1] = sample(e.color, at, 1.0f).value;
    }
    return p;
}

// Puts particles into draw lists, and keeps a buffer on the graphics card for each emitter that has its particles there
class ParticleDrawer {
public:
    ParticleDrawer() = default;
    ~ParticleDrawer() { setRenderer(nullptr); }
    ParticleDrawer(const ParticleDrawer&) = delete;
    ParticleDrawer& operator=(const ParticleDrawer&) = delete;

    std::function<uint32_t(const std::string& file)> texture; // Emitter::texture → Renderer::createTexture index
    std::function<uint32_t(const std::string& name)> shader;  // Emitter::shader → Renderer::createParticleShader id, 0: none
    std::function<void(mkrender::DrawList& out, const std::string& file, Vec3 position, Quat turn, float size, Color color)> model; // Emitter::model
    std::function<void(const std::string&)> warn;
    float bend = 1.0f; // of distortion (a player's setting)

    // Where the GPU particles are (Simulation::gpu). Null before it goes away; not inside a frame
    void setRenderer(mkrender::Renderer* renderer) {
        if (renderer == m_renderer) return;
        if (m_renderer)
            for (const Buffer& b : m_buffers) m_renderer->destroyGpuParticles(b.id);
        m_buffers.clear();
        m_renderer = renderer;
    }

    // Outside a frame, before the list is submitted. visible: Simulation::draw. particles isn't const only for its takeGpu
    void add(Simulation& particles, mkrender::DrawList& out, const std::function<bool(Vec3 center, float radius)>& visible = nullptr) {
        if (particles.gpu && m_renderer) addGpu(particles, out);
        if (particles.particles().empty()) return;
        m_drawn.clear();
        if (visible) particles.draw(m_drawn, visible);
        else particles.draw(m_drawn);
        // Plain ones are cheaper by themselves, but then all of them are drawn behind the others. So one that needs a look makes looks of them all
        const bool looks = std::any_of(m_drawn.begin(), m_drawn.end(), [](const Drawn& d) { return d.look && d.look->draw <= Draw::Beam; });
        m_plain.clear();
        const Emitter* last = nullptr;
        Look look;
        for (const Drawn& d : m_drawn) {
            if (d.look && d.look->draw == Draw::Mesh) {
                if (model && !d.look->model.empty()) model(out, d.look->model, d.position, d.turn, d.size, d.color);
                continue;
            }
            if (d.look && d.look->draw == Draw::Distortion) {
                mkrender::Distortion b;
                b.position = toRender(d.position);
                b.radius = d.size * 0.5f;
                b.strength = d.look->distort * static_cast<float>(d.color.a()) / 255.0f * bend;
                b.thickness = d.look->distortRing, b.wobble = d.look->distortWobble;
                if (b.strength != 0.0f && b.radius > 0.0f) out.addDistortion(b);
                continue;
            }
            if (d.look) {
                if (d.look != last) look = lookOf(*d.look), last = d.look;
                out.addParticleLook(toLook(d, look.flags, look.texture), look.shader);
                continue;
            }
            mkrender::Particle p;
            p.position = toRender(d.position);
            p.size = d.size;
            p.color = d.color.value;
            p.rotation = d.rotation;
            p.flags = (d.blend == Blend::Add ? mkrender::kParticleAdditive : 0u) | mkrender::particleSoftFlags(d.softDepth);
            p.softness = d.softness;
            if (looks) out.addParticleLook(mkrender::particleLook(p));
            else m_plain.push_back(p);
        }
        out.addParticles(m_plain.data(), m_plain.size());
    }

private:
    struct Look { // the same for all particles of an emitter
        uint32_t flags = 0, texture = ~0u, shader = 0;
    };
    struct Buffer {
        uint64_t key = 0; // GpuEmitter::key of the emitter that has it
        uint32_t id = 0, capacity = 0;
        bool graph = false;              // made for an emitter with a graph (one without can have it too)
        bool used = false, fresh = true; // fresh: another emitter had it
        bool fits(const GpuEmitter& g) const { return capacity >= g.capacity && graph >= !g.graph.empty(); }
    };

    Look lookOf(const Emitter& e) const {
        Look look;
        look.flags = lookFlags(e);
        if (!e.texture.empty() && texture) look.texture = texture(e.texture);
        if (!e.shader.empty() && shader && validName(e.shader)) look.shader = shader(e.shader);
        return look;
    }

    // One that is over gives its buffer to the next
    void addGpu(Simulation& particles, mkrender::DrawList& out) {
        constexpr size_t kMost = 64; // buffers; the renderer has room for 255 of all kinds
        m_gpu.clear();
        particles.takeGpu(m_gpu);
        for (Buffer& b : m_buffers) b.used = false;
        for (const GpuEmitter& g : m_gpu)
            for (Buffer& b : m_buffers) b.used |= b.key == g.key && b.fits(g);
        for (const GpuEmitter& g : m_gpu) {
            auto b = std::find_if(m_buffers.begin(), m_buffers.end(), [&](const Buffer& x) { return x.key == g.key && x.fits(g); });
            if (b == m_buffers.end()) b = std::find_if(m_buffers.begin(), m_buffers.end(), [&](const Buffer& x) { return !x.used && x.fits(g); });
            if (b == m_buffers.end() && m_buffers.size() >= kMost) { // a free one that is too small goes
                b = std::find_if(m_buffers.begin(), m_buffers.end(), [](const Buffer& x) { return !x.used; });
                if (b == m_buffers.end()) {
                    if (!std::exchange(m_full, true) && warn) warn("more than " + std::to_string(kMost) + " emitters on the graphics card at once, the rest is left out");
                    continue;
                }
                m_renderer->destroyGpuParticles(b->id);
                m_buffers.erase(b), b = m_buffers.end();
            }
            if (b == m_buffers.end()) {
                Buffer made;
                made.capacity = g.capacity, made.graph = !g.graph.empty();
                made.id = m_renderer->createGpuParticles(g.capacity, made.graph);
                if (!made.id) continue;
                b = m_buffers.insert(m_buffers.end(), made);
            }
            b->fresh |= b->key != g.key;
            b->key = g.key, b->used = true;
            const Look look = lookOf(*g.emitter);
            mkrender::GpuParticlesDraw draw;
            draw.buffer = b->id;
            draw.shader = look.shader;
            draw.emitter = toGpu(g);
            draw.graph = g.graph;
            draw.emitter.look = look.flags, draw.emitter.texture = look.texture;
            if (std::exchange(b->fresh, false)) draw.emitter.state |= mkrender::kGpuParticlesReset;
            out.addGpuParticles(draw);
        }
    }

    mkrender::Renderer* m_renderer = nullptr;
    std::vector<Buffer> m_buffers;
    std::vector<GpuEmitter> m_gpu;
    std::vector<Drawn> m_drawn; // reused each frame, like the next
    std::vector<mkrender::Particle> m_plain;
    bool m_full = false;
};

} // namespace mkfx
