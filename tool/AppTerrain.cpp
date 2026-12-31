// MkRender window: the erosion brush, stamps and the limits of scatter painting (tool/TerrainTools.h). The brush loop is in App.cpp.
#include "AppShared.h"
#include "AssetOps.h"

namespace mkrender::tool {
using namespace detail;

SampleRect App::terrainBrushStep(Heightmap& map, const Transform& w, f32 dt) {
    if (m_brush == kBrushStamp) return {}; // placed once, when the stroke starts
    if (m_brush == kBrushHole) return paintHoles(map, w.position, w.scale, m_brushPoint, m_brushRadius, ImGui::GetIO().KeyShift);
    if (m_brush == kBrushErode)
        return erodeBrush(map, w.position, w.scale, m_brushPoint, m_brushRadius,
                          erosionDroplets(map, w.scale, m_brushRadius, m_brushStrength, dt), m_erodeSeed);
    const auto brush = static_cast<TerrainBrush>(m_brush);
    // Raise/Lower: strength 1 = a fifth of the box height per second at the center (the editor's numbers)
    const bool additive = brush == TerrainBrush::Raise || brush == TerrainBrush::Lower || brush == TerrainBrush::Noise;
    return applyBrush(map, w.position, w.scale, brush, m_brushPoint, m_brushRadius, (additive ? 0.2f : 6.0f) * m_brushStrength * dt, m_flattenTo);
}

void App::placeStamp(Heightmap& map, const std::string& path, const Transform& w, bool inverted) {
    const Heightmap pre = map;
    const SampleRect rect = applyStamp(map, w.position, w.scale, m_stampShape, m_brushPoint, m_brushRadius, inverted ? -m_stampHeight : m_stampHeight);
    if (rect.empty) return;
    if (m_edit.session()) { // sent as an op like the other brushes: computed on the data, taken back, applied as the op
        const std::string value = assetops::heightValue(map, rect);
        map = pre;
        sendBrushBase(path, 'h');
        m_edit.applyOpen(Op{OpType::Asset, 0, path, value, 0, "h"});
    } else {
        m_assets.heightmapEdited(path, rect);
    }
}

void App::drawStampSettings() {
    const char* shapes[kStampShapes] = {tr("Hill"), tr("Mountain"), tr("Mesa"), tr("Crater")};
    for (int i = 0; i < kStampShapes; ++i) {
        if (i) form::sameLineIfFits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(shapes[i]).x);
        if (radioButton(shapes[i], static_cast<int>(m_stampShape) == i)) m_stampShape = static_cast<StampShape>(i);
    }
    row(tr("Height (m)"));
    form::slider("##stampheight", &m_stampHeight, 0.1f, 64.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
}

void App::drawScatterLimits() {
    ScatterLimits& l = m_scatterLimits;
    row(tr("Limit slope"));
    checkbox("##limitslope", &l.slope);
    ImGui::SetItemTooltip("%s", tr("Instances are painted only on ground this steep (0 level, 90 a wall)"));
    if (l.slope) {
        row(tr("Degrees"));
        ImGui::DragFloatRange2("##sloperange", &l.minSlope, &l.maxSlope, 0.5f, 0.0f, 90.0f, "%.0f", nullptr, ImGuiSliderFlags_AlwaysClamp);
    }
    row(tr("Limit height"));
    checkbox("##limitheight", &l.height);
    ImGui::SetItemTooltip("%s", tr("Instances are painted only between these world heights; the brush shows the height under it"));
    if (l.height) {
        row(tr("Heights (m)"));
        ImGui::DragFloatRange2("##heightrange", &l.minHeight, &l.maxHeight, 0.1f, -100000.0f, 100000.0f, "%.1f");
    }
    row(tr("Sink (m)"));
    ImGui::DragFloat("##sink", &l.sink, 0.005f, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", tr("New instances go this far into the ground (times their scale), so they don't float on slopes. They stay upright"));
}

// Beside the cursor while a limit is on: what the ground under the brush measures
void App::drawScatterReadout(u32 layerId) {
    if (!m_scatterLimits.slope && !m_scatterLimits.height) return;
    f32 d = 0.0f;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    const f32 top = m_brushPoint.y + 1.0f;
    if (!raySurface({m_brushPoint.x, top, m_brushPoint.z}, {0.0f, -1.0f, 0.0f}, layerId, d, &normal)) return;
    const std::string text = trf("Height %.1f m, slope %.0f degrees", static_cast<double>(top - d), static_cast<double>(slopeDegrees(normal)));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool ok = scatterAllowed(m_scatterLimits, top - d, normal);
    ImGui::GetForegroundDrawList()->AddText({mouse.x + 18.0f, mouse.y + 14.0f}, ok ? IM_COL32(190, 255, 190, 255) : IM_COL32(255, 150, 130, 255), text.c_str());
}

} // namespace mkrender::tool
