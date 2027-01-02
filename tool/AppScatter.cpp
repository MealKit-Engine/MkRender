// MkRender window: a scatter layer's models and how its instances lean on the ground: the view and the Inspector's Models section.
// The sums are mkterrain's (mkrender/Terrain.h), the same as the game's.
#include "AppShared.h"

#include <cstring>

namespace mkrender::tool {
using namespace detail;

std::vector<ScatterGround> App::scatterGrounds() {
    std::vector<ScatterGround> out;
    for (const Entity& e : m_scene.entities) { // hidden ones too: hiding is for the view
        if (!e.is(kKindTerrain)) continue;
        if (const Heightmap* map = m_assets.heightmap(e.field("heightmap"))) {
            const Transform w = worldTransform(m_scene, e);
            out.push_back({map, w.position, w.scale});
        }
    }
    return out;
}

void App::drawScatterLayer(const Entity& e, Vec3 eye, bool lodColors, DrawList& list) {
    const std::string file = e.field("file");
    f32 firstWeight = 1.0f, align = 0.0f, drawDistance = 120.0f; // engine scene::ScatterFields
    parseFloat(e.field("modelWeight"), firstWeight);
    parseFloat(e.field("align"), align);
    parseFloat(e.field("drawDistance"), drawDistance);
    const std::vector<ScatterModel> models = scatterModels(e.field("model"), firstWeight, e.field("models"));
    if (file.empty() || (models.size() == 1 && models[0].model.empty())) return;
    const ScatterEntry& sc = m_assets.scatter(file);
    const auto problem = [&](const std::string& what) {
        if (std::find(m_modelProblems.begin(), m_modelProblems.end(), what) != m_modelProblems.end()) return;
        m_modelProblems.push_back(what);
        log("Scatter " + e.name + ": " + what);
    };
    if (!sc.error.empty()) return problem(sc.error);
    const std::string material = e.field("material");
    std::vector<const ModelEntry*> entries(models.size(), nullptr);
    for (size_t i = 0; i < models.size(); ++i) {
        const std::string& model = models[i].model;
        if (model.empty()) continue;
        const ModelEntry& m = m_assets.model(model, material);
        if (const std::string why = m_assets.materialError(model, material); !why.empty()) reportProblem("Scatter " + e.name + ": " + why);
        if (m.ok) entries[i] = &m;
        else problem(model + ": " + m.error);
    }

    // The lean takes a few height lookups per instance, so it is kept until the instances, the terrains or their heights change
    const ScatterLean* lean = nullptr;
    if (align > 0.0f) {
        const std::vector<ScatterGround> grounds = scatterGrounds();
        u64 key = 1469598103934665603ull;
        const auto mix = [&](u64 v) { key = (key ^ v) * 1099511628211ull; };
        const auto number = [&](f32 v) {
            u32 bits = 0;
            std::memcpy(&bits, &v, sizeof(bits));
            mix(bits);
        };
        mix(m_assets.paintedVersion()), mix(m_assets.paintedSettled()), mix(static_cast<u64>(sc.time)), mix(sc.items.size()), number(align);
        mix(std::hash<std::string>{}(file));
        for (const ScatterGround& g : grounds)
            for (const f32 v : {g.center.x, g.center.y, g.center.z, g.size.x, g.size.y, g.size.z}) number(v);
        for (const Entity& t : m_scene.entities)
            if (t.is(kKindTerrain) && !t.field("heightmap").empty()) mix(std::hash<std::string>{}(t.field("heightmap"))), mix(m_assets.heightmapGeneration(t.field("heightmap")));
        ScatterLean& kept = m_scatterLean[e.id];
        if (kept.key != key || kept.up.size() != sc.items.size()) {
            kept.key = key;
            kept.up.clear();
            kept.up.reserve(sc.items.size());
            for (const ScatterItem& item : sc.items) kept.up.push_back(scatterUp(grounds.data(), grounds.size(), item, align));
        }
        lean = &kept;
    }

    const bool everywhere = m_fullDetail || !m_gameLook;
    for (size_t i = 0; i < sc.items.size(); ++i) {
        const ScatterItem& item = sc.items[i];
        if (!everywhere && !scatterDrawn(item.position, eye, drawDistance)) continue;
        const ModelEntry* m = entries[scatterPick(models, item.position)];
        if (!m) continue;
        InstanceData inst;
        inst.position = item.position;
        inst.rotation = lean ? scatterRotation(lean->up[i], item.yaw) : axisAngle({0, 1, 0}, item.yaw);
        inst.scale = {item.scale, item.scale, item.scale};
        inst.color = 0xFFFFFFFF;
        u32 lod = 0;
        const MeshId mesh = modelMesh(*m, inst.position, inst.scale, false, lod);
        if (mesh == kNoMesh) continue;
        if (lodColors) inst.flags |= lod << kInstanceLodShift;
        list.add(mesh, inst);
    }
}

void App::drawScatterModels(Entity& e) {
    if (!inspectorSection("models", tr("Models"))) return;
    f32 firstWeight = 1.0f, align = 0.0f;
    parseFloat(e.field("modelWeight"), firstWeight);
    parseFloat(e.field("align"), align);
    std::vector<ScatterModel> models = scatterModels(e.field("model"), firstWeight, e.field("models"));
    const std::vector<ScatterModel> was = models;
    f32 total = 0.0f;
    for (const ScatterModel& m : models) total += std::max(m.weight, 0.0f);

    // A list of the project's models with a search box; true when one was picked
    const auto pick = [&](const char* id, const char* shown, std::string& model) {
        bool picked = false;
        if (ImGui::BeginCombo(id, shown, ImGuiComboFlags_HeightLarge)) {
            static char search[64];
            if (ImGui::IsWindowAppearing()) search[0] = '\0', ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
            const std::string s = lower(search);
            for (const std::string& m : m_assets.modelFiles())
                if ((s.empty() || lower(m).find(s) != std::string::npos) && ImGui::Selectable(m.c_str(), m == model)) model = m, picked = true;
            ImGui::EndCombo();
        }
        return dropAsset(model, {".glb", ".gltf", ".vrm"}) || picked;
    };
    int remove = -1;
    for (size_t i = 0; i < models.size(); ++i) {
        ScatterModel& m = models[i];
        ImGui::PushID(static_cast<int>(i));
        row(tr("Model"));
        const float button = i ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - button, 1.0f));
        pick("##model", m.model.empty() ? tr("(none)") : m.model.c_str(), m.model);
        if (i) {
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Take this model out of the mix"))) remove = static_cast<int>(i);
        }
        if (!m.model.empty())
            if (const ModelEntry& entry = m_assets.model(m.model); !entry.ok) ImGui::TextColored(mkkit::danger(), "%s", entry.error.c_str());
        if (models.size() > 1) {
            row(tr("Share"));
            char percent[32];
            std::snprintf(percent, sizeof(percent), "%%.2f  (%d%%%%)", total > 0.0f ? static_cast<int>(std::lround(std::max(m.weight, 0.0f) / total * 100.0f)) : 0);
            ImGui::DragFloat("##weight", &m.weight, 0.02f, 0.0f, 1000.0f, percent, ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("%s", tr("How many of the layer are this model, against the others: 3 and 1 give three of the first for each of the second. Which one stands where follows from its place"));
        }
        ImGui::PopID();
    }
    if (remove >= 0) models.erase(models.begin() + remove);
    if (!models[0].model.empty() && models.size() < kMaxScatterModels) {
        row("");
        std::string added;
        ImGui::SetNextItemWidth(-1);
        if (pick("##add", tr("Add model"), added)) models.push_back({added, 1.0f});
        ImGui::SetItemTooltip("%s", tr("Mixes another model into this layer, also into what is painted already"));
    }
    if (!(models.size() == was.size() && std::equal(models.begin(), models.end(), was.begin(), [](const ScatterModel& a, const ScatterModel& b) { return a.model == b.model && a.weight == b.weight; }))) {
        e.setField("model", models[0].model);
        if (models[0].weight != 1.0f || !e.field("modelWeight").empty()) e.setField("modelWeight", floatText(models[0].weight));
        e.setField("models", scatterModelsText(models));
    }
    row(tr("Lean with ground"));
    if (ImGui::SliderFloat("##align", &align, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) e.setField("align", floatText(align));
    ImGui::SetItemTooltip("%s", tr("0 stands upright. 1 tips each one with the slope of the terrain under it, for grass and rocks. On floors and other objects they stay upright"));
}

} // namespace mkrender::tool
