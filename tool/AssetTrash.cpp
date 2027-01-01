#include "AssetTrash.h"

#include "ImportSettings.h"
#include "Strings.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace mkrender::tool::assettrash {
namespace {
namespace fs = std::filesystem;
using mkcontract::pathOf;
using mkcontract::utf8Of;

// A path under assets that stays under it
bool inside(const std::string& asset) {
    if (asset.empty() || asset.find('\\') != std::string::npos || asset.find(':') != std::string::npos) return false;
    for (size_t from = 0; from <= asset.size();) {
        const size_t end = std::min(asset.find('/', from), asset.size());
        const std::string part = asset.substr(from, end - from);
        if (part.empty() || part == "." || part == "..") return false;
        from = end + 1;
    }
    return true;
}

bool isModel(const std::string& asset) { return asset.ends_with(".glb") || asset.ends_with(".gltf") || asset.ends_with(".vrm"); }
fs::path assetsOf(const std::string& project) { return pathOf(project) / "assets"; }
fs::path trashOf(const std::string& project) { return pathOf(project) / "build" / "trash"; }

bool hasFile(const fs::path& folder) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        if (!it->is_directory(ignored)) return true;
    }
    return static_cast<bool>(ec); // a folder that can't be read is not called empty
}

// build/trash/<n>/: list.txt has the asset, assets/<asset> is what was deleted. Ascending
std::vector<int> numbers(const std::string& project) {
    std::vector<int> out;
    std::error_code ec;
    for (fs::directory_iterator it(trashOf(project), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = utf8Of(it->path().filename());
        if (!name.empty() && name.size() < 10 && name.find_first_not_of("0123456789") == std::string::npos) out.push_back(std::stoi(name));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The newest entry whose content is still there; 0: none
int newest(const std::string& project, std::string& asset) {
    const std::vector<int> all = numbers(project);
    for (size_t i = all.size(); i-- > 0;) {
        const fs::path entry = trashOf(project) / std::to_string(all[i]);
        std::string list;
        if (!mkcontract::readFile(utf8Of(entry / "list.txt"), list)) continue;
        while (!list.empty() && (list.back() == '\n' || list.back() == '\r')) list.pop_back();
        std::error_code ec;
        if (!inside(list) || !fs::exists(entry / "assets" / pathOf(list), ec)) continue;
        asset = list;
        return all[i];
    }
    return 0;
}

// The folders of an entry that are empty now, and the entry itself. Never a file but list.txt
void removeEntry(const fs::path& entry) {
    std::error_code ec;
    fs::remove(entry / "list.txt", ec);
    std::vector<fs::path> folders;
    for (fs::recursive_directory_iterator it(entry, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        if (it->is_directory(ignored)) folders.push_back(it->path());
    }
    for (size_t i = folders.size(); i-- > 0;) fs::remove(folders[i], ec); // fails for one that isn't empty
    fs::remove(entry, ec);
}

} // namespace

std::string createFolder(const std::string& project, const std::string& folder) {
    if (!inside(folder) || folder.find('/') == std::string::npos) return trn("Give a folder inside one of the folders under assets, such as models/props");
    // What a rename refuses too (mkcontract), and lists of files can't hold a space
    for (const char c : folder)
        if (static_cast<unsigned char>(c) <= 0x20 || std::strchr("*?\"<>|#", c)) return trn("A folder name can't have spaces or any of \\ : * ? \" < > | #");
    if (folder.back() == '.' || folder.find("./") != std::string::npos) return trn("A folder name can't end with a dot");
    const fs::path path = assetsOf(project) / pathOf(folder);
    std::error_code ec;
    if (fs::exists(path, ec)) return trn("It is there already");
    fs::create_directories(path, ec);
    return ec ? trn("The folder can't be made") : "";
}

std::vector<std::string> folders(const std::string& project) {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path assets = assetsOf(project);
    for (fs::recursive_directory_iterator it(assets, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        if (!it->is_directory(ignored)) continue;
        const std::u8string name = it->path().lexically_relative(assets).generic_u8string();
        out.emplace_back(name.begin(), name.end());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> emptyFolders(const std::string& project) {
    std::vector<std::string> out = folders(project);
    std::erase_if(out, [&](const std::string& f) { return hasFile(assetsOf(project) / pathOf(f)); });
    return out;
}

std::vector<std::string> filesOf(const std::string& project, const std::string& asset) {
    std::vector<std::string> out;
    if (!inside(asset)) return out;
    const fs::path assets = assetsOf(project), path = assets / pathOf(asset);
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) return {asset};
    for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        if (it->is_directory(ignored)) continue;
        const std::u8string name = it->path().lexically_relative(assets).generic_u8string();
        out.emplace_back(name.begin(), name.end());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<mkcontract::AssetUse> uses(const std::string& project, const std::string& asset) {
    if (!inside(asset)) return {};
    std::vector<mkcontract::AssetUse> out = mkcontract::assetUses(project, asset);
    const std::string own = "assets/" + asset;
    std::erase_if(out, [&](const mkcontract::AssetUse& u) { return u.file == own || u.file.rfind(own + "/", 0) == 0; });
    return out;
}

std::string remove(const std::string& project, const std::string& asset) {
    std::error_code ec;
    if (!inside(asset)) return trn("It is not under assets");
    const fs::path from = assetsOf(project) / pathOf(asset);
    if (!fs::exists(from, ec)) return trn("It is not there anymore");
    // The engine looks for each kind of file in its top folder
    if (asset.find('/') == std::string::npos && fs::is_directory(from, ec) && hasFile(from)) return trn("The engine looks for files in this folder, so it stays");
    const std::vector<int> all = numbers(project);
    const fs::path entry = trashOf(project) / std::to_string(all.empty() ? 1 : all.back() + 1), to = entry / "assets" / pathOf(asset);
    fs::create_directories(to.parent_path(), ec);
    if (ec || !mkcontract::writeFile(utf8Of(entry / "list.txt"), asset + "\n")) return trn("The trash folder (build/trash) can't be written");
    fs::rename(from, to, ec);
    if (!ec) {
        // A model's import settings go with it (a folder has them inside already)
        const fs::path settings = fs::path(from) += kImportSuffix;
        std::error_code ignored;
        if (takesImport(asset) && fs::is_regular_file(settings, ignored)) fs::rename(settings, fs::path(to) += kImportSuffix, ignored);
        return "";
    }
    removeEntry(entry);
    return trn("It can't be moved to the trash (is it open in another program?)");
}

bool canRestore(const std::string& project) {
    std::string asset;
    return newest(project, asset) != 0;
}

std::string restore(const std::string& project, std::string* asset) {
    std::string name;
    const int n = newest(project, name);
    if (!n) return trn("Nothing is left to bring back");
    if (asset) *asset = name;
    const fs::path entry = trashOf(project) / std::to_string(n), from = entry / "assets" / pathOf(name), to = assetsOf(project) / pathOf(name);
    std::error_code ec;
    // An empty folder made in its place is no loss
    if (fs::is_directory(to, ec) && fs::is_empty(to, ec)) fs::remove(to, ec);
    if (fs::exists(to, ec)) return trn("Something with this name is there again");
    fs::create_directories(to.parent_path(), ec);
    fs::rename(from, to, ec);
    if (ec) return trn("It can't be moved back");
    // Its import settings, unless there are others by now (they stay in the trash)
    const fs::path settings = fs::path(from) += kImportSuffix, back = fs::path(to) += kImportSuffix;
    if (takesImport(name) && fs::is_regular_file(settings, ec) && !fs::exists(back, ec)) fs::rename(settings, back, ec);
    removeEntry(entry);
    return "";
}

} // namespace mkrender::tool::assettrash
