// The Material Library's list and search (tool/MaterialLibrary.h).
//   mkrender_materiallibrary_test   PASS or FAILED at the end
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

} // namespace

int main() {
    testList();
    std::printf(g_failures ? "FAILED\n" : "PASS\n");
    return g_failures ? 1 : 0;
}
