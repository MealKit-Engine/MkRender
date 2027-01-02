#include "mkfx/Presets.h"

namespace mkfx {

const std::vector<Preset>& presets() {
    static const std::vector<Preset> list = [] {
        const auto rgb = [](uint32_t hex, uint8_t a = 255) {
            return Color::rgb(static_cast<uint8_t>(hex >> 16), static_cast<uint8_t>(hex >> 8), static_cast<uint8_t>(hex), a);
        };
        std::vector<Preset> out;
        const auto add = [&](const char* id, const char* name, Emitter e) {
            Effect fx;
            fx.emitters = {std::move(e)};
            out.push_back({id, name, std::move(fx)});
        };
        add("effect", "Basic", {});
        Emitter e;
        e.name = "sparks";
        e.count = 40, e.lifetime = 0.45f, e.lifetimeRandom = 0.6f, e.radius = 0.05f, e.spread = 0.8f, e.speed = 8.0f, e.speedRandom = 0.7f, e.gravity = 12.0f;
        e.drag = 1.0f, e.size = {{0.0f, 0.09f}, {1.0f, 0.02f}}, e.softness = 0.4f;
        e.color = {{0.0f, rgb(0xFFF4C8)}, {0.4f, rgb(0xFFB040)}, {1.0f, rgb(0xFF5A14, 0)}};
        add("sparks", "Sparks", e);
        const Emitter sparks = e;

        e = {};
        e.name = "fire";
        e.count = 60, e.lifetime = 0.6f, e.lifetimeRandom = 0.4f, e.radius = 0.4f, e.spread = 1.0f, e.speed = 10.0f, e.speedRandom = 0.6f, e.gravity = 1.0f, e.drag = 4.0f;
        e.size = {{0.0f, 0.3f}, {0.2f, 0.9f}, {1.0f, 0.2f}}, e.softness = 0.8f, e.spin = 0.2f;
        e.color = {{0.0f, rgb(0xFFF0C0)}, {0.3f, rgb(0xFF9A30, 200)}, {1.0f, rgb(0x801808, 0)}};
        const Emitter fire = e;

        e = {};
        e.name = "smoke";
        e.count = 24, e.lifetime = 2.2f, e.lifetimeRandom = 0.4f, e.radius = 0.2f, e.spread = 0.35f, e.speed = 1.6f, e.speedRandom = 0.5f, e.gravity = -0.6f, e.drag = 0.8f;
        e.size = {{0.0f, 0.3f}, {0.3f, 0.9f}, {1.0f, 1.4f}}, e.softness = 1.0f, e.spin = 0.08f, e.blend = Blend::Alpha;
        e.color = {{0.0f, rgb(0x8C9098, 0)}, {0.12f, rgb(0x8C9098, 120)}, {0.5f, rgb(0x6E727A, 80)}, {1.0f, rgb(0x5A5E66, 0)}};
        const Emitter smoke = e;

        // Three emitters: the smoke behind first, then fire, then sparks over both
        Effect explosion;
        explosion.emitters = {smoke, fire, sparks};
        explosion.emitters[0].delay = 0.12f, explosion.emitters[0].radius = 0.6f, explosion.emitters[0].spread = 0.8f;
        explosion.emitters[2].speed = 14.0f, explosion.emitters[2].lifetime = 0.8f;
        out.push_back({"explosion", "Explosion", explosion});
        add("smoke", "Smoke", smoke);

        e = {};
        e.name = "dust";
        e.count = 14, e.lifetime = 0.7f, e.lifetimeRandom = 0.4f, e.radius = 0.2f, e.spread = 0.8f, e.speed = 1.8f, e.speedRandom = 0.5f, e.gravity = 0.4f, e.drag = 3.0f;
        e.size = {{0.0f, 0.2f}, {1.0f, 0.7f}}, e.color = {{0.0f, rgb(0xC8B89A, 150)}, {1.0f, rgb(0xC8B89A, 0)}}, e.softness = 1.0f, e.spin = 0.1f, e.blend = Blend::Alpha;
        add("dust", "Dust", e);

        e = {};
        e.name = "drops";
        e.count = 50, e.lifetime = 0.8f, e.lifetimeRandom = 0.4f, e.radius = 0.15f, e.spread = 0.45f, e.speed = 5.0f, e.speedRandom = 0.6f, e.gravity = 14.0f, e.drag = 0.3f;
        e.size = {{0.0f, 0.12f}, {1.0f, 0.05f}}, e.color = {{0.0f, rgb(0xE8F6FF, 230)}, {1.0f, rgb(0x9FD0F0, 0)}}, e.softness = 0.3f, e.blend = Blend::Alpha;
        add("splash", "Splash", e);

        e = {};
        e.name = "magic";
        e.count = 36, e.lifetime = 1.4f, e.lifetimeRandom = 0.5f, e.radius = 0.6f, e.spread = 0.5f, e.speed = 1.2f, e.speedRandom = 0.6f, e.gravity = -0.8f, e.drag = 1.0f;
        e.size = {{0.0f, 0.0f}, {0.15f, 0.16f}, {0.7f, 0.1f}, {1.0f, 0.0f}}, e.softness = 0.7f;
        e.color = {{0.0f, rgb(0x9AE8FF)}, {0.5f, rgb(0x7A8CFF)}, {1.0f, rgb(0xB040FF, 0)}};
        add("magic", "Magic", e);

        e = {};
        e.name = "leaves";
        e.count = 20, e.lifetime = 2.5f, e.lifetimeRandom = 0.3f, e.radius = 0.8f, e.spread = 0.8f, e.speed = 1.5f, e.speedRandom = 0.6f, e.gravity = 1.4f, e.drag = 1.5f;
        e.size = {{0.0f, 0.14f}, {1.0f, 0.1f}}, e.softness = 0.1f, e.spin = 0.6f, e.blend = Blend::Alpha;
        e.color = {{0.0f, rgb(0x86A84A)}, {0.8f, rgb(0xB88A3A)}, {1.0f, rgb(0xB07A34, 0)}};
        add("leaves", "Leaves", e);

        // What draws more than round spots: a ribbon behind each head, a beam that jitters, a ring that bends the picture
        Effect trail;
        trail.emitters.clear();
        e = {};
        e.name = "heads";
        e.count = 6, e.lifetime = 1.1f, e.lifetimeRandom = 0.3f, e.radius = 0.1f, e.spread = 0.6f, e.speed = 6.0f, e.speedRandom = 0.4f, e.gravity = 7.0f, e.drag = 0.6f;
        e.size = 0.12f, e.softness = 0.7f, e.color = {{0.0f, rgb(0xFFFFFF)}, {1.0f, rgb(0x9AE8FF, 0)}};
        trail.emitters.push_back(e);
        e = {};
        e.name = "tails", e.from = "heads", e.when = When::Birth;
        e.count = 0, e.rate = 40.0f, e.duration = 1.1f, e.lifetime = 0.45f, e.lifetimeRandom = 0.0f, e.radius = 0.0f, e.speed = 0.0f, e.gravity = 0.0f;
        e.draw = Draw::Ribbon, e.size = {{0.0f, 0.1f}, {1.0f, 0.0f}}, e.softness = 0.8f, e.color = {{0.0f, rgb(0x7AC8FF)}, {1.0f, rgb(0x3A5CFF, 0)}};
        trail.emitters.push_back(e);
        out.push_back({"trail", "Trail", trail});

        e = {};
        e.name = "bolt";
        e.count = 3, e.lifetime = 0.25f, e.lifetimeRandom = 0.5f, e.radius = 0.0f, e.speed = 0.0f, e.gravity = 0.0f;
        e.draw = Draw::Beam, e.beamTo = {0.0f, 4.0f, 0.0f}, e.beamNoise = 0.35f, e.beamParts = 16, e.size = {{0.0f, 0.12f}, {1.0f, 0.03f}}, e.softness = 0.8f;
        e.color = {{0.0f, rgb(0xF0F4FF)}, {1.0f, rgb(0x6080FF, 0)}}, e.light = 1.5f, e.lightRange = 6.0f;
        add("lightning", "Lightning", e);

        e = {};
        e.name = "ring";
        e.count = 1, e.lifetime = 0.5f, e.lifetimeRandom = 0.0f, e.radius = 0.0f, e.speed = 0.0f, e.gravity = 0.0f;
        e.draw = Draw::Distortion, e.distort = 0.04f, e.distortRing = 0.35f, e.size = {{0.0f, 0.3f, Ease::Out}, {1.0f, 5.0f}}, e.color = {{0.0f, rgb(0xFFFFFF)}, {1.0f, rgb(0xFFFFFF, 0)}};
        add("shockwave", "Shockwave", e);
        return out;
    }();
    return list;
}

} // namespace mkfx
