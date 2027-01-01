#include "MaterialLibrary.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace mkrender::tool {
namespace {

std::string lowerCase(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

void MaterialList::refresh(const std::string& assetsDir, const std::vector<std::string>& files) {
    std::map<std::string, File> next;
    m_all.clear();
    for (const std::string& file : files) {
        // The field only takes these two endings, as written (SceneFile.h materialFile)
        if (!file.ends_with(".glb") && !file.ends_with(".gltf") && !file.ends_with(".vrm")) continue;
        const std::string full = assetsDir + "/" + file;
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(std::filesystem::path(std::u8string(full.begin(), full.end())), ec);
        File entry;
        const auto known = m_files.find(full);
        if (!ec && known != m_files.end() && known->second.time == time) {
            entry = std::move(known->second);
        } else {
            entry.time = time;
            std::vector<GltfMaterial> read;
            std::string error;
            if (loadGltfMaterials(full, read, error))
                for (GltfMaterial& m : read)
                    if (!m.name.empty() && std::none_of(entry.materials.begin(), entry.materials.end(), [&](const GltfMaterial& o) { return o.name == m.name; }))
                        entry.materials.push_back(std::move(m));
        }
        for (const GltfMaterial& m : entry.materials) m_all.push_back({file, m});
        next.emplace(full, std::move(entry));
    }
    m_files = std::move(next);
}

std::vector<const LibraryMaterial*> searchMaterials(const std::vector<LibraryMaterial>& all, const std::string& typed) {
    std::vector<std::string> words;
    std::istringstream in(lowerCase(typed));
    for (std::string word; in >> word;) words.push_back(word);
    std::vector<const LibraryMaterial*> found;
    for (const LibraryMaterial& m : all) {
        const std::string name = lowerCase(m.look.name), file = lowerCase(m.file);
        if (std::all_of(words.begin(), words.end(), [&](const std::string& w) { return name.find(w) != std::string::npos || file.find(w) != std::string::npos; }))
            found.push_back(&m);
    }
    return found;
}

} // namespace mkrender::tool
