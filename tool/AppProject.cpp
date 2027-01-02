// MkRender window: Project Settings, the graphics settings of mealkit.project. Each change is written to the file at once, and the view reads it
// again (ProjectLook.h); other lines of the file are left as they are. Names, defaults and ranges are those of the engine's game::ProjectSettings.
#include "AppShared.h"

#include <cinttypes>

namespace mkrender::tool {
namespace {

struct Setting {
    enum Kind { Section, Toggle, Number, Whole, Choice } kind;
    const char* key;
    const char* label;
    f32 ProjectLook::* number = nullptr;
    bool ProjectLook::* toggle = nullptr;
    u32 ProjectLook::* whole = nullptr;
    std::string ProjectLook::* choice = nullptr;
    f32 min = 0.0f, max = 1.0f;
    const char* choices = nullptr; // "a\0b\0"
};

Setting section(const char* label) { return {Setting::Section, "", label}; }
Setting toggle(const char* key, const char* label, bool ProjectLook::* field) {
    Setting s{Setting::Toggle, key, label};
    s.toggle = field;
    return s;
}
Setting number(const char* key, const char* label, f32 ProjectLook::* field, f32 min, f32 max) {
    Setting s{Setting::Number, key, label};
    s.number = field, s.min = min, s.max = max;
    return s;
}
Setting whole(const char* key, const char* label, u32 ProjectLook::* field, u32 min, u32 max) {
    Setting s{Setting::Whole, key, label};
    s.whole = field, s.min = static_cast<f32>(min), s.max = static_cast<f32>(max);
    return s;
}
Setting choice(const char* key, const char* label, std::string ProjectLook::* field, const char* choices) {
    Setting s{Setting::Choice, key, label};
    s.choice = field, s.choices = choices;
    return s;
}

const std::vector<Setting>& settings() {
    using L = ProjectLook;
    static const std::vector<Setting> all = {
        section(trn("Materials and lighting")),
        choice("lightingModel", trn("Lighting model"), &L::lightingModel, "Pbr\0Toon\0Unlit\0"),
        toggle("physicalShading", trn("Physically based shading"), &L::physicalShading),
        toggle("ambientOcclusion", trn("Ambient occlusion"), &L::ambientOcclusion),
        number("ambientOcclusionStrength", trn("Occlusion strength"), &L::ambientOcclusionStrength, 0.0f, 2.0f),
        toggle("dynamicGi", trn("Dynamic global illumination"), &L::dynamicGi),
        number("dynamicGiDistance", trn("Dynamic light reach (m)"), &L::dynamicGiDistance, 12.0f, 240.0f),
        number("dynamicGiIntensity", trn("Dynamic light strength"), &L::dynamicGiIntensity, 0.0f, 4.0f),
        toggle("screenSpaceGi", trn("Screen space global illumination"), &L::screenSpaceGi),
        number("screenSpaceGiIntensity", trn("Bounced light strength"), &L::screenSpaceGiIntensity, 0.0f, 4.0f),
        number("screenSpaceGiRadius", trn("Bounced light reach (m)"), &L::screenSpaceGiRadius, 0.5f, 20.0f),
        section(trn("Shadows")),
        toggle("shadows", trn("Sun shadows"), &L::shadows),
        whole("shadowCascades", trn("Cascades"), &L::shadowCascades, 1, 4),
        whole("shadowMapSize", trn("Map size (px)"), &L::shadowMapSize, 256, 4096),
        number("shadowDistance", trn("Distance (m)"), &L::shadowDistance, 5.0f, 500.0f),
        number("shadowSunSoftness", trn("Sun softness (degrees)"), &L::shadowSunSoftness, 0.0f, 5.0f),
        number("shadowCascadeBlend", trn("Cascade blend"), &L::shadowCascadeBlend, 0.0f, 0.5f),
        toggle("shadowSmoothFilter", trn("Smoother edges"), &L::shadowSmoothFilter),
        toggle("virtualShadows", trn("Virtual sun shadows"), &L::virtualShadows),
        whole("virtualShadowPages", trn("Virtual shadow pages (1 MB each)"), &L::virtualShadowPages, 1, 256),
        toggle("contactShadows", trn("Contact shadows"), &L::contactShadows),
        section(trn("Exposure")),
        toggle("autoExposure", trn("Automatic exposure"), &L::autoExposure),
        number("autoExposureMin", trn("Darkest correction (EV)"), &L::autoExposureMin, -10.0f, 10.0f),
        number("autoExposureMax", trn("Brightest correction (EV)"), &L::autoExposureMax, -10.0f, 10.0f),
        number("autoExposureSpeedBright", trn("Speed to bright (1/s)"), &L::autoExposureSpeedBright, 0.1f, 10.0f),
        number("autoExposureSpeedDark", trn("Speed to dark (1/s)"), &L::autoExposureSpeedDark, 0.1f, 10.0f),
        section(trn("Sky")),
        toggle("proceduralSky", trn("Procedural sky"), &L::proceduralSky),
        number("proceduralSkyIntensity", trn("Brightness"), &L::proceduralSkyIntensity, 0.0f, 5.0f),
        number("proceduralSkyHaze", trn("Haze"), &L::proceduralSkyHaze, 0.0f, 10.0f),
        number("proceduralSkySunSize", trn("Sun size (degrees)"), &L::proceduralSkySunSize, 0.0f, 5.0f),
        toggle("proceduralSkyFog", trn("Fog takes the horizon's color"), &L::proceduralSkyFog),
        section(trn("Upscaling and reflections")),
        choice("upscaler", trn("Upscaling"), &L::upscaler, "Bilinear\0Edge\0Temporal\0"),
        number("upscaleSharpness", trn("Sharpening"), &L::upscaleSharpness, 0.0f, 1.0f),
        toggle("taa", trn("Temporal anti-aliasing"), &L::taa),
        number("probeBlendDistance", trn("Probe blend distance (m)"), &L::probeBlendDistance, 0.0f, 20.0f),
        section(trn("Large scenes")),
        toggle("gpuCulling", trn("Cull on the graphics card"), &L::gpuCulling),
        toggle("gpuOcclusionCulling", trn("Skip hidden objects"), &L::gpuOcclusionCulling),
    };
    return all;
}

std::string numberText(f32 v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", static_cast<double>(v));
    return text;
}

} // namespace

bool App::writeProject(const std::string& text) {
    const std::string path = utf8Of(pathOf(m_project) / "mealkit.project");
    if (!mkcontract::writeFile(path, text)) {
        say(trn("Cannot write %s"), path.c_str());
        return false;
    }
    readLook();
    return true;
}

void App::setProjectSetting(const std::string& key, const std::string& value) {
    std::string text;
    if (m_project.empty() || m_coedit.joined() || !readText(utf8Of(pathOf(m_project) / "mealkit.project"), text)) return;
    if (m_projectUndoFor != m_project) m_projectUndo.clear(), m_projectUndoFor = m_project;
    const std::string changed = setProjectValue(text, key, value);
    if (changed != text && writeProject(changed)) m_projectUndo.push_back(text);
}

void App::drawProjectSettings() {
    if (!m_showProject || m_project.empty()) return;
    const float dpi = form::dpi();
    ImGui::SetNextWindowSize(ImVec2(420.0f * dpi, 560.0f * dpi), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin((std::string(tr("Project Settings")) + "###ProjectSettings").c_str(), &m_showProject, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    if (m_projectUndoFor != m_project) m_projectUndo.clear(), m_projectUndoFor = m_project;
    std::string text;
    if (!readText(utf8Of(pathOf(m_project) / "mealkit.project"), text)) {
        ImGui::End();
        return;
    }
    if (!m_gameLook) ImGui::TextColored(mkkit::warning(), "%s", tr("The view shows these only with View > Game look on"));
    const ProjectLook look = parseProjectLook(text);
    const bool editable = !m_coedit.joined();
    std::string key, value;
    ImGui::BeginDisabled(!editable);
    for (const Setting& s : settings()) {
        if (s.kind == Setting::Section) {
            form::section(tr(s.label));
            continue;
        }
        ImGui::PushID(s.key);
        form::label(tr(s.label));
        if (s.kind == Setting::Toggle) {
            bool on = look.*s.toggle;
            if (ImGui::Checkbox("##v", &on)) key = s.key, value = on ? "true" : "false";
        } else if (s.kind == Setting::Choice) {
            int picked = 0, i = 0;
            for (const char* c = s.choices; *c; c += std::strlen(c) + 1, ++i)
                if (look.*s.choice == c) picked = i;
            if (ImGui::Combo("##v", &picked, s.choices)) {
                const char* c = s.choices;
                for (int n = 0; n < picked; ++n) c += std::strlen(c) + 1;
                key = s.key, value = c;
            }
        } else {
            // Written when the drag or the typing is done
            static f32 held = 0.0f;
            static ImGuiID holding = 0;
            f32 v = s.kind == Setting::Whole ? static_cast<f32>(look.*s.whole) : look.*s.number;
            if (holding == ImGui::GetID("##v")) v = held;
            const bool whole = s.kind == Setting::Whole;
            const float speed = whole ? std::max((s.max - s.min) / 200.0f, 0.02f) : (s.max - s.min) / 300.0f;
            if (ImGui::DragFloat("##v", &v, speed, s.min, s.max, whole ? "%.0f" : "%.2f", ImGuiSliderFlags_AlwaysClamp))
                held = v, holding = ImGui::GetItemID();
            if (ImGui::IsItemDeactivatedAfterEdit()) key = s.key, value = numberText(whole ? std::round(v) : v);
            if (ImGui::IsItemDeactivated()) holding = 0;
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(m_projectUndo.empty());
    if (ImGui::Button(tr("Undo settings change")) && writeProject(m_projectUndo.back())) m_projectUndo.pop_back();
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    // Not a project setting: the game lowers the 3D resolution on its own (dynamic resolution, the player's render scale)
    form::section(tr("This view only"));
    form::label(tr("3D resolution"));
    static constexpr f32 kScales[] = {1.0f, 0.75f, 0.67f, 0.5f};
    int picked = 0;
    for (int i = 0; i < 4; ++i)
        if (kScales[i] == m_previewScale) picked = i;
    if (ImGui::Combo("##scale", &picked, "100%\00075%\00067%\00050%\0")) {
        m_previewScale = kScales[picked];
        m_renderer->setRenderScale(m_previewScale);
    }
    ImGui::SetItemTooltip("%s", tr("Lower it to see what upscaling and sharpening do"));
    ImGui::End();

    if (!key.empty()) setProjectSetting(key, value);
}

} // namespace mkrender::tool
