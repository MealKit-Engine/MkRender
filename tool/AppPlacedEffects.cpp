// MkRender window: particle effects placed in the level, playing in the view (PlacedEffects.h says which; mkfx/Render.h draws them as the game does).
#include "AppShared.h"

#include <algorithm>
#include <cmath>

namespace mkrender::tool {
namespace {

constexpr f32 kShotSeconds = 3.0f;   // how old the effects are in a regression shot
constexpr size_t kParticleLights = 16; // the strongest lights of particles, as in the game

f32 linear(u32 byte) {
    const f32 v = static_cast<f32>(byte & 0xFF) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

} // namespace

void App::stepEffects(f32 dt) {
    m_effects.setAssets(m_project.empty() ? std::filesystem::path() : pathOf(m_project) / "assets");
    if (!m_playEffects) {
        if (m_effects.playing()) m_effects.stopAll();
        return;
    }
    std::vector<PlacedEffect> wanted;
    for (const Entity& e : m_scene.entities) {
        if (!e.is(kKindEffect) || isHidden(e)) continue;
        Transform w = worldTransform(m_scene, e);
        const StageTrack* staged = cutTrack(e); // a cutscene can move and hide it
        if (staged && (!stageVisible(*staged, m_cut.time) || !trackPlace(*staged, w))) continue;
        wanted.push_back({e.id, e.field("effect"), w.position, w.rotation});
    }
    m_effects.setViewer(cameraEye());
    if (!m_shot) {
        m_effects.update(wanted, std::min(dt, 0.1f));
    } else if (!m_effectsStill) {
        m_effects.still(wanted, kShotSeconds);
        m_effectsStill = true;
    }
}

void App::addEffectParticles(DrawList& list) {
    if (!m_playEffects || m_noParticles) return;
    if (!m_particleDrawer.texture) {
        m_particleDrawer.texture = [this](const std::string& file) {
            const u32 picture = m_assets.decalPicture(file);
            if (!picture) reportProblem("Particle picture " + file + ": cannot read it");
            return picture ? picture : ~0u;
        };
        m_particleDrawer.model = [this](DrawList& out, const std::string& file, mkfx::Vec3 position, mkfx::Quat turn, float size, mkfx::Color color) {
            const ModelEntry& m = m_assets.model(file);
            if (!m.ok) return;
            InstanceData inst;
            inst.position = {position.x, position.y, position.z};
            inst.rotation = {turn.x, turn.y, turn.z, turn.w};
            inst.scale = {size, size, size};
            inst.color = color.value;
            out.add(m.mesh, inst);
        };
    }
    m_particleDrawer.add(m_effects.simulation(), list);
    std::vector<mkfx::Light> lights;
    m_effects.simulation().lights(lights, kParticleLights);
    for (const mkfx::Light& l : lights) {
        PointLight light;
        light.position = {l.position.x, l.position.y, l.position.z};
        light.range = l.range;
        light.color = Vec3{linear(l.color.value), linear(l.color.value >> 8), linear(l.color.value >> 16)} * l.strength;
        m_lights.push_back(light);
    }
}

void App::effectPicker(const char* id, std::string& value) {
    if (!ImGui::BeginCombo(id, value.empty() ? tr("(none)") : value.c_str())) return;
    if (ImGui::Selectable(tr("(none)"), value.empty())) value.clear();
    const std::vector<std::string> names = m_project.empty() ? std::vector<std::string>() : effectNames(pathOf(m_project) / "assets");
    if (names.empty()) ImGui::TextDisabled("%s", tr("This project has no effects in assets/effects yet: make one in MkFx"));
    for (const std::string& name : names)
        if (ImGui::Selectable(name.c_str(), name == value)) value = name;
    ImGui::EndCombo();
}

} // namespace mkrender::tool
