// MkRender window: Look Dev's lighting lists, reference objects and A/B comparison. The picture itself is AppAssets.cpp.
#include "AppShared.h"

#include "Model.h"

namespace mkrender::tool {
namespace {

// A quad in the xy plane facing -z (toward the Look Dev camera)
void addQuad(MeshData& mesh, f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u16 material) {
    const u32 base = static_cast<u32>(mesh.vertices.size());
    for (const Vec3& p : {Vec3{x0, y0, z}, Vec3{x0, y1, z}, Vec3{x1, y1, z}, Vec3{x1, y0, z}})
        mesh.vertices.push_back({p, {0.0f, 0.0f, -1.0f}, 0xFFFFFFFF, 0, material});
    for (u32 i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(base + i);
}

// The 24 patches of the common photographic color chart (sRGB), rows from the top
constexpr u8 kChart[24][3] = {
    {115, 82, 68},   {194, 150, 130}, {98, 122, 157},  {87, 108, 67},   {133, 128, 177}, {103, 189, 170},
    {214, 126, 44},  {80, 91, 166},   {193, 90, 99},   {94, 60, 108},   {157, 188, 64},  {224, 163, 46},
    {56, 61, 150},   {70, 148, 73},   {175, 54, 60},   {231, 199, 31},  {187, 86, 149},  {8, 133, 161},
    {243, 243, 242}, {200, 200, 200}, {160, 160, 160}, {122, 122, 121}, {85, 85, 85},    {52, 52, 52},
};

MaterialData flat(f32 r, f32 g, f32 b) {
    MaterialData m;
    m.baseColor[0] = r, m.baseColor[1] = g, m.baseColor[2] = b;
    return m;
}

} // namespace

void App::createLookReferences() {
    if (m_colorChart != kNoMesh) return;
    Renderer& r = *m_renderer;
    const auto material = [&r](const MaterialData& m) { return static_cast<u16>(r.createMaterial(m)); };
    m_greyBall = r.createMesh(makeSphere(1.0f, 48, 32, material(flat(0.18f, 0.18f, 0.18f)))); // 18% grey, matte
    MaterialData chrome = flat(0.9f, 0.9f, 0.9f);
    chrome.metallic = 1.0f;
    chrome.roughness = 0.05f;
    m_chromeBall = r.createMesh(makeSphere(1.0f, 48, 32, material(chrome)));
    MeshData chart; // 6 x 4 patches of 1 unit on a black card, centered
    addQuad(chart, -3.1f, -2.1f, 3.1f, 2.1f, 0.0f, material(flat(0.01f, 0.01f, 0.01f)));
    for (u32 i = 0; i < 24; ++i) {
        const f32 x = static_cast<f32>(i % 6) - 3.0f, y = 1.0f - static_cast<f32>(i / 6);
        addQuad(chart, x + 0.06f, y + 0.06f, x + 0.94f, y + 0.94f, -0.02f,
                material(flat(srgbToLinear(kChart[i][0]), srgbToLinear(kChart[i][1]), srgbToLinear(kChart[i][2]))));
    }
    m_colorChart = r.createMesh(chart);
}

void App::lightLook(const LookSide& side, FrameParams& frame, LightingModel& lighting) {
    const bool hdri = side.preset >= kLookPresetCount && side.preset - kLookPresetCount < m_lookHdris.size();
    const LookPreset& light = kLookPresets[hdri ? 0 : std::min(side.preset, kLookPresetCount - 1)];
    frame.sunDirection = light.sunDirection;
    frame.sunColor = light.sunColor;
    frame.skyColor = light.sky;
    frame.groundColor = light.ground;
    frame.fogColor = light.background;
    frame.fogDensity = 0.0f;
    if (hdri) frame.environment = m_assets.environment(m_lookHdris[side.preset - kLookPresetCount]).id;
    if (!side.lut.empty()) frame.post.lut = m_assets.lut(side.lut).id;
    lighting = side.lighting < 0 ? m_lighting : static_cast<LightingModel>(std::min<i32>(side.lighting, static_cast<i32>(kLightingModelCount) - 1));
}

void App::drawLookControls(LookSide& side) {
    const bool hdri = side.preset >= kLookPresetCount && side.preset - kLookPresetCount < m_lookHdris.size();
    row(tr("Light"));
    if (ImGui::BeginCombo("##light", hdri ? m_lookHdris[side.preset - kLookPresetCount].c_str() : tr(kLookPresets[std::min(side.preset, kLookPresetCount - 1)].name))) {
        if (ImGui::IsWindowAppearing()) m_lookHdris = m_assets.files(".hdr"); // newly added HDRIs
        for (u32 i = 0; i < kLookPresetCount; ++i)
            if (ImGui::Selectable(tr(kLookPresets[i].name), side.preset == i)) side.preset = i;
        if (!m_lookHdris.empty()) ImGui::Separator();
        for (u32 i = 0; i < m_lookHdris.size(); ++i)
            if (ImGui::Selectable(m_lookHdris[i].c_str(), side.preset == kLookPresetCount + i)) side.preset = kLookPresetCount + i;
        ImGui::EndCombo();
    }
    const char* lightingNames[] = {tr("Scene setting"), "Pbr", "Toon", "Unlit"};
    int lighting = side.lighting + 1;
    row(tr("Lighting model"));
    if (ImGui::Combo("##lighting", &lighting, lightingNames, 4)) side.lighting = lighting - 1;
    row("LUT");
    if (ImGui::BeginCombo("##lut", side.lut.empty() ? tr("none") : side.lut.c_str())) {
        if (ImGui::Selectable(tr("none"), side.lut.empty())) side.lut.clear();
        for (const std::string& lut : m_assets.files(".cube"))
            if (ImGui::Selectable(lut.c_str(), side.lut == lut)) side.lut = lut;
        ImGui::EndCombo();
    }
}

void App::drawLookCompare() {
    row(tr("Reference objects"));
    checkbox("##references", &m_lookReferences);
    ImGui::SetItemTooltip("%s", tr("A grey ball, a chrome ball and a color chart beside the model"));
    row(tr("Compare"));
    if (checkbox("##compare", &m_lookCompare) && m_lookCompare) {
        m_lookA = m_lookB; // starts equal: change the right side, or hold the left picture and change a file
        m_lookHoldA = false;
    }
    ImGui::SetItemTooltip("%s", tr("Split view: A on the left, the settings above on the right"));
    if (!m_lookCompare) return;
    ImGui::SeparatorText("A");
    ImGui::PushID("a");
    ImGui::BeginDisabled(m_lookHoldA);
    drawLookControls(m_lookA);
    ImGui::EndDisabled();
    row(tr("Hold picture"));
    checkbox("##hold", &m_lookHoldA);
    ImGui::SetItemTooltip("%s", tr("Keep A as it looks now, to compare after changing a texture, material or shader file"));
    if (ImGui::Button(tr("Copy current to A"))) {
        m_lookA = m_lookB;
        m_lookDrawA = true; // also while held
    }
    ImGui::PopID();
    ImGui::Separator();
}

bool App::drawLookSplit(ImVec2 min, f32 side) {
    if (!m_lookCompare || !m_lookTargetA) {
        m_lookDragSplit = false;
        return false;
    }
    const mkrhi::Texture left = m_renderer->renderTargetTexture(m_lookTargetA);
    const f32 x = min.x + side * m_lookSplit;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddImage(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(m_renderer->device(), left))), min, {x, min.y + side}, {0.0f, 0.0f}, {m_lookSplit, 1.0f});
    dl->AddLine({x, min.y}, {x, min.y + side}, IM_COL32(255, 255, 255, 220), 2.0f);
    dl->AddText({min.x + 8.0f, min.y + 6.0f}, IM_COL32_WHITE, "A");
    dl->AddText({min.x + side - 16.0f, min.y + 6.0f}, IM_COL32_WHITE, "B");
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool onDivider = ImGui::IsItemHovered() && std::fabs(mouse.x - x) < 8.0f;
    if (onDivider || m_lookDragSplit) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (onDivider && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_lookDragSplit = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_lookDragSplit = false;
    if (m_lookDragSplit) m_lookSplit = std::clamp((mouse.x - min.x) / side, 0.02f, 0.98f);
    return onDivider;
}

} // namespace mkrender::tool
