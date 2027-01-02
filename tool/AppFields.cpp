// MkRender window: the Inspector's rows for the built-in terrain, point light and particle effect: names, groups and only what applies (the field
// lines themselves stay as they are). Other kinds and other lines are drawn by drawFields as before.
#include "AppShared.h"
#include "Lights.h"

namespace mkrender::tool {
namespace {

struct Known {
    const char *key, *label, *tooltip, *group;
    mkkit::PropertyType type;
    const char* standard; // nullptr: none
};
using Type = mkkit::PropertyType;

constexpr Known kTerrain[] = {
    {"heightmap", trn("Heights"), trn("The 16-bit PNG with the ground's heights"), trn("Files"), Type::Text, nullptr},
    {"layers", trn("Layer model"), trn("A glTF model whose materials are the ground layers"), trn("Files"), Type::Text, nullptr},
    {"splatmap", trn("Weights 1-4"), trn("The picture that says where layers 1 to 4 are (the Paint tool writes it)"), trn("Files"), Type::Text, nullptr},
    {"splatmap2", trn("Weights 5-8"), trn("The same for layers 5 to 8"), trn("Files"), Type::Text, nullptr},
    {"tiling0", trn("Layer 1"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling1", trn("Layer 2"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling2", trn("Layer 3"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling3", trn("Layer 4"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling4", trn("Layer 5"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling5", trn("Layer 6"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling6", trn("Layer 7"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"tiling7", trn("Layer 8"), trn("Size of one repeat of the texture, in meters"), trn("Texture size (m)"), Type::Float, "4"},
    {"rockSlope", trn("Rock on slopes"), trn("How steep the ground is where rock shows (0 level, 1 a wall)"), trn("Rock and wet ground"), Type::Float, "0.35"},
    {"wetHeight", trn("Wet below (m)"), trn("Ground under this world height is wet mud; -1000: nowhere"), trn("Rock and wet ground"), Type::Float, "-1000"},
    {"wetBand", trn("Wet edge (m)"), trn("How high the change from wet to dry is"), trn("Rock and wet ground"), Type::Float, "0.6"},
    {"bump", trn("Bumpiness"), trn("Strength of the small relief the layers add"), trn("Rock and wet ground"), Type::Float, "0.06"},
};

constexpr Known kLight[] = {
    {"color", trn("Color"), trn("The light's color"), nullptr, Type::Color, "#FFD6A0"},
    {"intensity", trn("Intensity"), trn("How strong the light is"), nullptr, Type::Float, "3"},
    {"range", trn("Range (m)"), trn("The light ends this far away"), nullptr, Type::Float, "6"},
    {"spotAngle", trn("Cone angle"), trn("Half the angle of the cone, in degrees"), nullptr, Type::Float, nullptr},
    {"spotSoftness", trn("Soft edge"), trn("How much of the cone fades out at its edge (0 to 1)"), nullptr, Type::Float, "0.3"},
    {"cookie", trn("Cookie"), trn("A picture the spot light projects"), nullptr, Type::Text, nullptr},
    {"areaWidth", trn("Width (m)"), trn("Width of the glowing rectangle"), nullptr, Type::Float, nullptr},
    {"areaHeight", trn("Height (m)"), trn("Height of the glowing rectangle"), nullptr, Type::Float, nullptr},
    {"castShadow", trn("Shadows"), trn("The light casts shadows (this costs time in the game)"), nullptr, Type::Bool, "false"},
    {"lightSize", trn("Source size"), trn("A larger source gives softer shadow edges"), nullptr, Type::Float, "0"},
};

bool applies(const Entity& e, const char* key, int layers) {
    const std::string k = key;
    if (e.is(kKindTerrain)) {
        if (k.rfind("tiling", 0) == 0) return k[6] - '0' < layers;
        return true;
    }
    const bool area = isAreaLight(e), spot = isSpot(e);
    if (k == "spotAngle" || k == "spotSoftness" || k == "cookie") return spot;
    if (k == "areaWidth" || k == "areaHeight") return area;
    return true;
}

} // namespace

// The known rows of a terrain or point light; their keys go to `shown` (drawn or left out on purpose), the rest is drawFields' to draw
void App::drawKnownFields(Entity& e, std::set<std::string>& shown) {
    const bool terrain = e.is(kKindTerrain);
    if (e.is(kKindScatter)) { // the Models section (AppScatter.cpp) and AppPlaceRules.cpp
        shown.insert(kRulesField), shown.insert(kPlacedField);
        shown.insert("model"), shown.insert("models"), shown.insert("modelWeight"), shown.insert("align");
    }
    if (e.is(kKindEffect)) {
        const auto line = std::find_if(e.fields.begin(), e.fields.end(), [](const auto& l) { return l.first == "effect"; });
        if (line == e.fields.end()) return;
        shown.insert(line->first);
        form::label(tr("Effect"), tr("A particle effect of the project (assets/effects), made in MkFx"));
        ImGui::SetNextItemWidth(-1);
        effectPicker("##effect", line->second);
        return;
    }
    if (!terrain && !e.is(kKindPointLight)) return;
    const ModelEntry* layerModel = terrain && !e.field("layers").empty() ? &m_assets.model(e.field("layers")) : nullptr;
    const int layers = !e.field("splatmap2").empty() ? std::clamp(layerModel ? static_cast<int>(layerModel->materialNames.size()) : 8, 4, 8) : 4;
    if (!terrain) {
        int type = isAreaLight(e) ? 2 : isSpot(e) ? 1 : 0;
        const char* types[] = {tr("Point light"), tr("Spot light"), tr("Area light")};
        row(tr("Light type"));
        if (ImGui::Combo("##lighttype", &type, types, 3)) {
            e.setField("spotAngle", type == 1 ? "35" : "0");
            e.setField("areaWidth", type == 2 ? "2" : "0");
            e.setField("areaHeight", type == 2 ? "1" : "0");
        }
    }
    const Known* table = terrain ? kTerrain : kLight;
    const size_t count = terrain ? std::size(kTerrain) : std::size(kLight);
    const char* group = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const Known& k = table[i];
        const auto line = std::find_if(e.fields.begin(), e.fields.end(), [&](const auto& l) { return l.first == k.key; });
        if (line == e.fields.end()) continue;
        shown.insert(k.key);
        if (!applies(e, k.key, layers)) continue;
        if (k.group && (!group || std::strcmp(group, k.group) != 0)) {
            group = k.group;
            ImGui::TextUnformatted(tr(k.group));
        }
        std::string label = tr(k.label);
        if (layerModel && std::strncmp(k.key, "tiling", 6) == 0) { // the material's name says which layer it is
            const size_t n = static_cast<size_t>(k.key[6] - '0');
            if (n < layerModel->materialNames.size() && !layerModel->materialNames[n].empty()) label = layerModel->materialNames[n];
        }
        ImGui::PushID(k.key);
        if (std::strcmp(k.key, "cookie") == 0) {
            form::label(label.c_str(), tr(k.tooltip));
            picturePicker("##v", line->second);
        } else {
            mkkit::Property p;
            p.key = k.key;
            p.label = label;
            p.tooltip = std::string(tr(k.tooltip)) + "\n" + k.key;
            p.type = k.type;
            if (k.standard) p.standard = k.standard;
            p.values = {line->second};
            if (mkkit::propertyRow(p, iconFont)) line->second = p.values[0];
        }
        ImGui::PopID();
    }
}

} // namespace mkrender::tool
