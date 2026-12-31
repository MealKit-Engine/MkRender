// Material Library: every named material of the project's glTF model files, and searching them, without a window
// (tests/MaterialLibraryTest.cpp). The window is AppMaterials.cpp.
#pragma once

#include "Model.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace mkrender::tool {

struct LibraryMaterial {
    std::string file; // relative to assets
    GltfMaterial look;
    std::string id() const { return file + "#" + look.name; } // what the object's `material` field takes
};

class MaterialList {
public:
    // Reads the files (relative to assetsDir) that are new or have changed since the last call. A file that can't be read has no materials.
    // Unnamed materials and a second one of the same name are left out: the field couldn't name them
    void refresh(const std::string& assetsDir, const std::vector<std::string>& files);
    const std::vector<LibraryMaterial>& all() const { return m_all; }

private:
    struct File {
        std::filesystem::file_time_type time{};
        std::vector<GltfMaterial> materials;
    };
    std::map<std::string, File> m_files; // by full path
    std::vector<LibraryMaterial> m_all;
};

// The materials that have every word typed in their name or their file, in any case
std::vector<const LibraryMaterial*> searchMaterials(const std::vector<LibraryMaterial>& all, const std::string& typed);

} // namespace mkrender::tool
