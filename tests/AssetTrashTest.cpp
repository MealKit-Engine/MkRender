// Folders, deleting into build/trash and bringing back (tool/AssetTrash.h), and that moving what was deleted-checked keeps the
// scenes' and prefabs' references (mkcontract's rename, as the Assets window calls it)
#include "AssetTrash.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;
namespace trash = mkrender::tool::assettrash;

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("  FAIL line %d: %s\n", __LINE__, #x), ++g_failed; \
    } while (false)

static const std::string kRoot = "assettrash_test_project";

static void put(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(kRoot + "/" + path).parent_path());
    mkcontract::writeFile(kRoot + "/" + path, text);
}
static std::string read(const std::string& path) {
    std::string out;
    mkcontract::readFile(kRoot + "/" + path, out);
    return out;
}
static bool there(const std::string& path) { return fs::exists(kRoot + "/" + path); }
static bool used(const std::vector<mkcontract::AssetUse>& uses, const std::string& file) {
    return std::any_of(uses.begin(), uses.end(), [&](const mkcontract::AssetUse& u) { return u.file == file; });
}

int main() {
    fs::remove_all(kRoot);
    put("mealkit.project", "name Test\n");
    put("assets/models/props/crate.glb", "glTF");
    put("assets/scenes/a.scene", "entity 1 decoration\nmodel models/props/crate.glb\n");
    put("assets/scenes/b.scene", "entity 1 decoration\r\nmodel models/props/crate.glb\r\n");
    put("assets/prefabs/box.prefab", "entity 1 decoration\nmodel models/props/crate.glb\n");

    // Folders
    CHECK(trash::createFolder(kRoot, "models/crates").empty());
    CHECK(there("assets/models/crates"));
    CHECK(!trash::createFolder(kRoot, "models/crates").empty());
    for (const char* bad : {"", "top", "models/../../x", "models/a b", "models/a?", "/models/x", "models/x.", "models//x"}) CHECK(!trash::createFolder(kRoot, bad).empty());
    CHECK(trash::emptyFolders(kRoot) == std::vector<std::string>{"models/crates"});
    CHECK(trash::folders(kRoot).size() == 5); // models, models/crates, models/props, prefabs, scenes

    // Moving a folder keeps the references of every scene and prefab, and their line endings
    const mkcontract::AssetRename plan = mkcontract::planRename(kRoot, "models/props", "models/crates/wooden");
    CHECK(plan.error.empty());
    CHECK(mkcontract::applyRename(plan).empty());
    CHECK(read("assets/scenes/a.scene") == "entity 1 decoration\nmodel models/crates/wooden/crate.glb\n");
    CHECK(read("assets/scenes/b.scene") == "entity 1 decoration\r\nmodel models/crates/wooden/crate.glb\r\n");
    CHECK(read("assets/prefabs/box.prefab") == "entity 1 decoration\nmodel models/crates/wooden/crate.glb\n");

    // What a delete warns about
    auto uses = trash::uses(kRoot, "models/crates/wooden/crate.glb");
    CHECK(used(uses, "assets/scenes/a.scene") && used(uses, "assets/scenes/b.scene") && used(uses, "assets/prefabs/box.prefab"));
    uses = trash::uses(kRoot, "models/crates");
    CHECK(used(uses, "assets/scenes/a.scene") && used(uses, "assets/prefabs/box.prefab"));
    put("assets/prefabs/set/inner.prefab", "entity 1 decoration\nprefab prefabs/set/other.prefab 1\n");
    put("assets/prefabs/set/other.prefab", "entity 1 decoration\n");
    CHECK(trash::uses(kRoot, "prefabs/set").empty()); // only itself
    CHECK(trash::filesOf(kRoot, "prefabs/set").size() == 2);

    // Deleting moves to the trash, the newest comes back first
    CHECK(!trash::canRestore(kRoot));
    CHECK(!trash::remove(kRoot, "../mealkit.project").empty());
    CHECK(!trash::remove(kRoot, "models").empty()); // a top folder with files
    CHECK(!trash::remove(kRoot, "models/none.glb").empty());
    CHECK(trash::remove(kRoot, "models/crates/wooden/crate.glb").empty());
    CHECK(!there("assets/models/crates/wooden/crate.glb"));
    CHECK(there("build/trash/1/assets/models/crates/wooden/crate.glb"));
    CHECK(trash::remove(kRoot, "prefabs/set").empty());
    CHECK(!there("assets/prefabs/set"));
    CHECK(trash::canRestore(kRoot));
    std::string back;
    CHECK(trash::restore(kRoot, &back).empty() && back == "prefabs/set");
    CHECK(there("assets/prefabs/set/inner.prefab") && there("assets/prefabs/set/other.prefab") && !there("build/trash/2"));

    // Not over a file that is there again; what is in the trash stays
    put("assets/models/crates/wooden/crate.glb", "new");
    CHECK(!trash::restore(kRoot).empty());
    CHECK(read("assets/models/crates/wooden/crate.glb") == "new" && there("build/trash/1/assets/models/crates/wooden/crate.glb"));
    fs::remove(kRoot + "/assets/models/crates/wooden/crate.glb");
    CHECK(trash::restore(kRoot, &back).empty() && back == "models/crates/wooden/crate.glb");
    CHECK(read("assets/models/crates/wooden/crate.glb") == "glTF");
    CHECK(!trash::canRestore(kRoot) && !trash::restore(kRoot).empty());

    // A model's import settings: along with its folder's rename, into the trash with it, and back
    put("assets/models/set/barrel.glb", "glTF");
    put("assets/models/set/barrel.glb.import", "@format import 1\ncollision box\n");
    const mkcontract::AssetRename folderMove = mkcontract::planRename(kRoot, "models/set", "models/casks");
    CHECK(folderMove.error.empty() && mkcontract::applyRename(folderMove).empty());
    CHECK(there("assets/models/casks/barrel.glb.import") && !there("assets/models/set/barrel.glb.import"));
    CHECK(trash::remove(kRoot, "models/casks/barrel.glb").empty());
    CHECK(!there("assets/models/casks/barrel.glb.import"));
    CHECK(trash::restore(kRoot).empty());
    CHECK(there("assets/models/casks/barrel.glb") && read("assets/models/casks/barrel.glb.import") == "@format import 1\ncollision box\n");

    fs::remove_all(kRoot);
    std::printf(g_failed ? "FAIL (%d)\n" : "PASS\n", g_failed);
    return g_failed ? 1 : 0;
}
