#pragma once

#include "mkrender/DrawList.h"
#include "mkrender/Renderer.h"

#include <algorithm>
#include <cmath>
#include <vector>

// Water drawn from a box alone, no model needed (scene `water` objects with their surface on; the editor and the game draw it the same way). One sheet
// covers the box's top, a pond or a sea to the horizon: its vertices gather around the camera (Forward.hlsl waterSheetPoint).
//   surfaces.draw(renderer, sheets, list);   // every frame and view, before Renderer::beginFrame
//   surfaces.apply(view, sheets, frame);
namespace mkrender {

inline constexpr u32 kMaterialWaterSheet = 8192u; // with kMaterialWater: only for the grid made here
inline constexpr u32 kWaterSheetCells = 160;      // per side; Forward.hlsl has the same number

struct WaterSheet {
    Vec3 min, max;                                    // the surface is at max.y
    Vec3 flow;                                        // m/s, x and z
    f32 shallowColor[3] = {0.10f, 0.32f, 0.30f};      // linear
    f32 deepColor[3] = {0.01f, 0.05f, 0.07f};         // linear
    f32 clearness = 2.0f;                             // meters of water for the deep color to reach about 63%
    f32 waveHeight = 0.12f, waveLength = 9.0f;        // m, wavelength of the longest waves
    f32 foamWidth = 0.6f;                             // shoreline, m of depth (0 = none)
    f32 caustics = 0.5f, wetBand = 0.2f;              // WaterArea
    bool mirror = false;                              // FrameParams::planarReflection at this height (one per view: the nearest that asks)
};

class WaterSurfaces {
public:
    // The surfaces themselves. Outside a frame: the first time it makes their meshes
    void draw(Renderer& renderer, const std::vector<WaterSheet>& sheets, DrawList& out) {
        for (size_t i = 0; i < sheets.size(); ++i) {
            const WaterSheet& s = sheets[i];
            if (s.max.x <= s.min.x || s.max.z <= s.min.z) continue;
            InstanceData inst;
            inst.position = {(s.min.x + s.max.x) * 0.5f, s.max.y, (s.min.z + s.max.z) * 0.5f};
            inst.scale = {s.max.x - s.min.x, 1.0f, s.max.z - s.min.z};
            out.add(slot(renderer, i, s), inst);
        }
    }

    // What they do to the picture: appends to frame.waterAreas (what the game set stays), may turn on frame.planarReflection, and sets the fog while
    // the camera is under water. view: 0..kMaxViews-1, each keeps its own areas until its next apply
    void apply(u32 view, const std::vector<WaterSheet>& sheets, FrameParams& frame) const {
        if (sheets.empty()) return;
        std::vector<WaterArea>& areas = m_areas[std::min(view, kMaxViews - 1)];
        std::vector<WaterArea> all; // the frame's may be this view's own from before
        if (frame.waterAreas) all.assign(frame.waterAreas, frame.waterAreas + frame.waterAreaCount);
        const Vec3 eye = frame.cameraPos;
        f32 mirrorAway = 1e30f;
        for (const WaterSheet& s : sheets) {
            const auto same = [&](const WaterArea& a) { return length(a.min - s.min) + length(a.max - s.max) < 1e-3f; };
            if (std::none_of(all.begin(), all.end(), same)) all.push_back({s.min, s.max, s.flow, s.caustics, s.wetBand});
            if (eye.x > s.min.x && eye.x < s.max.x && eye.y > s.min.y && eye.y < s.max.y && eye.z > s.min.z && eye.z < s.max.z) {
                frame.fogColor = {s.deepColor[0] * 0.6f + s.shallowColor[0] * 0.4f, s.deepColor[1] * 0.6f + s.shallowColor[1] * 0.4f,
                                  s.deepColor[2] * 0.6f + s.shallowColor[2] * 0.4f};
                frame.fogDensity = 0.3f / std::max(s.clearness, 0.1f);
                frame.heightFogDensity = 0.0f;
            }
            if (!s.mirror) continue;
            const f32 dx = std::max({s.min.x - eye.x, eye.x - s.max.x, 0.0f}), dz = std::max({s.min.z - eye.z, eye.z - s.max.z, 0.0f});
            const f32 dy = eye.y - s.max.y, away = dx * dx + dy * dy + dz * dz;
            if (dy <= 0.0f || away >= mirrorAway) continue;
            mirrorAway = away;
            frame.planarReflection = true;
            frame.reflectionHeight = s.max.y;
        }
        areas = std::move(all);
        frame.waterAreas = areas.data();
        frame.waterAreaCount = static_cast<u32>(areas.size());
    }

private:
    struct Slot {
        MeshId mesh = 0;
        u32 material = 0;
        WaterSheet look;
    };

    static MaterialData materialOf(const WaterSheet& s) {
        MaterialData d;
        for (int i = 0; i < 3; ++i) {
            d.baseColor[i] = s.shallowColor[i];
            d.waterDeepColor[i] = s.deepColor[i];
        }
        d.baseColor[3] = 0.35f;
        d.roughness = 0.08f;
        d.features = kMaterialWater | kMaterialWaterSheet;
        d.waterDepth = s.clearness;
        d.waterWave[0] = s.waveHeight;
        d.waterWave[1] = s.waveLength;
        d.waterWave[3] = s.foamWidth;
        return d;
    }

    static bool sameLook(const WaterSheet& a, const WaterSheet& b) {
        return std::equal(a.shallowColor, a.shallowColor + 3, b.shallowColor) && std::equal(a.deepColor, a.deepColor + 3, b.deepColor) &&
               a.clearness == b.clearness && a.waveHeight == b.waveHeight && a.waveLength == b.waveLength && a.foamWidth == b.foamWidth;
    }

    // One mesh and material per place in the list, kept and changed (a renderer never frees materials)
    MeshId slot(Renderer& renderer, size_t index, const WaterSheet& s) {
        while (m_slots.size() <= index) {
            Slot made;
            made.look = s;
            made.material = renderer.createMaterial(materialOf(s));
            made.mesh = renderer.createMesh(grid(static_cast<u16>(made.material)));
            m_slots.push_back(made);
        }
        Slot& found = m_slots[index];
        if (!sameLook(found.look, s)) {
            found.look = s;
            renderer.updateMaterial(found.material, materialOf(s));
        }
        return found.mesh;
    }

    static MeshData grid(u16 material) {
        constexpr u32 n = kWaterSheetCells;
        MeshData data;
        data.vertices.reserve((n + 1) * (n + 1));
        data.indices.reserve(n * n * 6);
        for (u32 z = 0; z <= n; ++z)
            for (u32 x = 0; x <= n; ++x) {
                Vertex v;
                v.position = {static_cast<f32>(x) / n - 0.5f, 0.0f, static_cast<f32>(z) / n - 0.5f};
                v.normal = {0, 1, 0};
                v.material = material;
                data.vertices.push_back(v);
            }
        for (u32 z = 0; z < n; ++z)
            for (u32 x = 0; x < n; ++x) {
                const u32 i = z * (n + 1) + x;
                for (const u32 k : {i, i + n + 1, i + 1, i + 1, i + n + 1, i + n + 2}) data.indices.push_back(k);
            }
        return data;
    }

    std::vector<Slot> m_slots;
    mutable std::vector<WaterArea> m_areas[kMaxViews];
};

} // namespace mkrender
