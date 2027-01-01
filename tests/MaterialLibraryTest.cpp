// The Material Library's list and search (tool/MaterialLibrary.h).
// Material instances: the .material text and what it does to a material (tool/MaterialFile.h), toon values of a model file (tool/Model.h)
//   mkrender_materiallibrary_test   PASS or FAILED at the end
#include "MaterialFile.h"
#include "MaterialLibrary.h"

#include <chrono>
#include <cstdio>
#include <fstream>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

void write(const std::string& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; }

void testList() {
    std::filesystem::create_directories("materiallibrary/models");
    write("materiallibrary/models/house.gltf", R"({"asset":{"version":"2.0"},"materials":[
        {"name":"Brick","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,0.125,1]}},
        {"name":"Glass"},{},{"name":"Brick"}]})");
    write("materiallibrary/models/car.gltf", R"({"asset":{"version":"2.0"},"materials":[{"name":"Red Paint"}]})");
    write("materiallibrary/models/broken.gltf", "{");

    MaterialList list;
    const std::vector<std::string> files{"models/broken.gltf", "models/car.gltf", "models/house.gltf", "models/missing.glb"};
    list.refresh("materiallibrary", files);
    CHECK(list.all().size() == 3); // no unnamed one, no second "Brick"
    if (list.all().size() != 3) return;
    CHECK(list.all()[0].id() == "models/car.gltf#Red Paint");
    CHECK(list.all()[1].id() == "models/house.gltf#Brick" && list.all()[1].look.baseColor[1] == 0.25f);
    CHECK(list.all()[2].id() == "models/house.gltf#Glass" && !list.all()[2].look.textured);

    CHECK(searchMaterials(list.all(), "").size() == 3 && searchMaterials(list.all(), "  ").size() == 3);
    CHECK(searchMaterials(list.all(), "BRICK").size() == 1);
    CHECK(searchMaterials(list.all(), "house").size() == 2);       // by file
    CHECK(searchMaterials(list.all(), "house glass").size() == 1); // every word
    CHECK(searchMaterials(list.all(), "paint red").size() == 1);
    CHECK(searchMaterials(list.all(), "wood").empty());

    // A changed file is read again
    write("materiallibrary/models/car.gltf", R"({"asset":{"version":"2.0"},"materials":[{"name":"Blue Paint"}]})");
    const std::filesystem::path car = "materiallibrary/models/car.gltf";
    std::filesystem::last_write_time(car, std::filesystem::last_write_time(car) + std::chrono::seconds(5));
    list.refresh("materiallibrary", files);
    CHECK(searchMaterials(list.all(), "blue").size() == 1 && searchMaterials(list.all(), "red").empty());
    list.refresh("materiallibrary", {});
    CHECK(list.all().empty());
}

void testInstance() {
    MaterialInstance m;
    std::string error;
    // A file from before the toon values: unchanged by a save
    const std::string plain = "@format material 1\n# note\nbase a.glb#red\nbaseColor 1 0.5 0.25 1\nmetallic 0.5\nroughness 0.3\nemissive 0 1 2\n";
    CHECK(parseMaterialInstance(plain, m, error) && writeMaterialInstance(m) == plain);
    MaterialData d;
    d.features = kMaterialRim;
    d.shadingToony = 0.4f;
    applyMaterialInstance(m, d);
    CHECK(d.features == kMaterialRim && d.shadingToony == 0.4f && d.baseColor[1] == 0.5f && d.emissive[2] == 2.0f && d.roughness == 0.3f);

    const std::string toon = "@format material 1\nbase a.glb#red skin\ntoon 1\noutlineSmoothNormals 1\noutlineWidthMode screenCoordinates\nshadeColor 0.5 0.25 0.125\n"
                             "outlineColor 0 0 0.5\nshadingShift -0.25\nshadingToony 0.75\nshadingShiftTextureScale 2\ngiEqualization 0\nreceiveShadow 0.5\n"
                             "outlineWidth 0.002\noutlineLightingMix 1\nshadeMultiplyTexture textures/shade.png\nshadingShiftTexture none\n"
                             "shadingRampTexture textures/ramp.png\noutlineWidthMultiplyTexture textures/width.png\n";
    CHECK(parseMaterialInstance(toon, m, error) && writeMaterialInstance(m) == toon);
    CHECK(m.base == "a.glb#red skin" && m.shadeMultiplyTexture == "textures/shade.png" && m.shadingShiftTexture == "");
    d = {};
    applyMaterialInstance(m, d);
    CHECK(d.features == (kMaterialToon | kMaterialOutline) && d.outlineWidthMode == kOutlineScreen && d.outlineSmoothNormals == 1);
    CHECK(d.shadeColor[1] == 0.25f && d.outlineColor[2] == 0.5f && d.shadingShift == -0.25f && d.shadingToony == 0.75f && d.shadingShiftTextureScale == 2.0f);
    CHECK(d.giEqualization == 0.0f && d.receiveShadow == 0.5f && d.outlineWidth == 0.002f && d.outlineLightingMix == 1.0f);
    CHECK(parseMaterialInstance("@format material 1\nbase a.glb#red\ntoon 0\noutlineWidthMode none\n", m, error));
    applyMaterialInstance(m, d);
    CHECK((d.features & (kMaterialToon | kMaterialOutline)) == 0);
    // Matcap, rim light, hair highlight and face shadow map
    const std::string shine = "@format material 1\nbase a.glb#hair\nmatcapColor 0.5 1 1\nparametricRimColor 0 0.5 0\nhairHighlightColor 0.25 0.25 0.5\nparametricRimFresnelPower 3\n"
                              "parametricRimLift -0.25\nrimLightingMix 0.5\nhairHighlightPosition 0.5\nhairHighlightWidth 0.25\nhairHighlightSoftness 0\nhairHighlightShiftTextureScale -0.5\nfaceShadowCenter 0.25\n"
                              "matcapTexture textures/ball.png\nrimMultiplyTexture none\nhairHighlightTexture textures/ring.png\nhairHighlightShiftTexture textures/strands.png\nfaceShadowTexture textures/face.png\n";
    CHECK(parseMaterialInstance(shine, m, error) && writeMaterialInstance(m) == shine);
    CHECK(m.matcapTexture == "textures/ball.png" && m.rimMultiplyTexture == "" && m.faceShadowTexture == "textures/face.png");
    d = {};
    applyMaterialInstance(m, d);
    CHECK(d.features == 0 && d.matcapColor[0] == 0.5f && d.parametricRimColor[1] == 0.5f && d.parametricRimFresnelPower == 3.0f && d.parametricRimLift == -0.25f && d.rimLightingMix == 0.5f);
    CHECK(d.hairHighlightColor[2] == 0.5f && d.hairHighlightPosition == 0.5f && d.hairHighlightWidth == 0.25f && d.hairHighlightSoftness == 0.0f && d.hairHighlightShiftTextureScale == -0.5f && d.faceShadowCenter == 0.25f);
    for (const char* bad : {"toon yes", "outlineWidthMode 1", "shadeColor 1 1", "shadingShift", "shadeMultiplyTexture", "shadingShift nan", "sparkle 1"})
        CHECK(!parseMaterialInstance(std::string("@format material 1\nbase a.glb#red\n") + bad + "\n", m, error) && error.find(bad) != std::string::npos);
}

void testModelValues() {
    write("materiallibrary/models/face.gltf", R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
        "bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
        "materials":[{"name":"Face","extras":{"mealkit_toon":0.8,"mealkit_shadeColor":[0.5,0.25,0.125],"mealkit_shadingShift":-0.25,"mealkit_receiveShadow":0,
        "mealkit_parametricRimColor":[0,0,0.5],"mealkit_parametricRimLift":-0.5,"mealkit_hairHighlightColor":[1,1,1],"mealkit_hairHighlightPosition":-0.25,
        "mealkit_outline":0.002,"mealkit_outlineWidthMode":1,"mealkit_outlineSmoothNormals":1}}]})");
    ModelData model;
    std::string error;
    CHECK(loadGltf("materiallibrary/models/face.gltf", model, error) && model.materials.size() == 1 && model.warnings.empty());
    if (model.materials.size() != 1) return;
    const MaterialData& d = model.materials[0];
    CHECK(d.features == (kMaterialToon | kMaterialOutline) && d.shadingToony == 0.8f && d.shadeColor[1] == 0.25f && d.shadingShift == -0.25f && d.receiveShadow == 0.0f);
    CHECK(d.outlineWidth == 0.002f && d.outlineWidthMode == kOutlineScreen && d.outlineSmoothNormals == 1);
    CHECK(d.parametricRimColor[2] == 0.5f && d.parametricRimLift == -0.5f && d.hairHighlightColor[0] == 1.0f && d.hairHighlightPosition == -0.25f);
}

} // namespace

int main() {
    testList();
    testInstance();
    testModelValues();
    std::printf(g_failures ? "FAILED\n" : "PASS\n");
    return g_failures ? 1 : 0;
}
