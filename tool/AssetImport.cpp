#include "AssetImport.h"

#include "Strings.h"

#include "ImportSettings.h"

#include <mkcontract/Files.h>

#include <cgltf.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace mkrender::tool::assetimport {
namespace {
namespace fs = std::filesystem;

fs::path pathOf(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8Of(const fs::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
std::string extensionOf(const std::string& file) {
    std::string e = utf8Of(pathOf(file).extension());
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
// Something else is there: a file that differs from what would be written
bool differs(const fs::path& target, const std::string& bytes) {
    std::error_code ec;
    if (!fs::exists(target, ec)) return false;
    std::string there;
    return !mkcontract::readFile(utf8Of(target), there) || there != bytes;
}

// The files a .gltf/.glb names (as written in it), without data URIs and addresses
std::vector<std::string> namedFiles(const std::string& bytes) {
    std::vector<std::string> out;
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse(&options, bytes.data(), bytes.size(), &data) != cgltf_result_success) return out;
    const auto add = [&](const char* uri) {
        if (!uri || std::strncmp(uri, "data:", 5) == 0 || std::strstr(uri, "://")) return;
        if (std::find(out.begin(), out.end(), uri) == out.end()) out.emplace_back(uri);
    };
    for (cgltf_size i = 0; i < data->buffers_count; ++i) add(data->buffers[i].uri);
    for (cgltf_size i = 0; i < data->images_count; ++i) add(data->images[i].uri);
    cgltf_free(data);
    return out;
}
} // namespace

bool importable(const std::string& file) {
    const std::string e = extensionOf(file);
    return e == ".glb" || e == ".gltf" || e == ".vrm" || e == ".png" || e == ".hdr" || e == ".cube" || e == ".prefab";
}

std::string homeFolder(const std::string& file) {
    const std::string e = extensionOf(file);
    return e == ".png" ? "textures" : e == ".hdr" ? "textures" : e == ".cube" ? "lut" : e == ".prefab" ? "prefabs" : "models";
}

Plan plan(const std::string& file, const std::string& assetsDir, const std::string& folder, bool keepBoth) {
    Plan p;
    std::string bytes;
    if (!mkcontract::readFile(file, bytes)) {
        p.error = trf("cannot read %s", file.c_str());
        return p;
    }
    const fs::path source = pathOf(file), assets = pathOf(assetsDir);
    const std::string extension = extensionOf(file);
    const bool model = extension == ".gltf" || extension == ".glb" || extension == ".vrm";
    const std::vector<std::string> named = model ? namedFiles(bytes) : std::vector<std::string>{};

    std::string stem = utf8Of(source.stem()), into = folder;
    const std::string suffix = utf8Of(source.extension());
    if (keepBoth) {
        std::error_code ec;
        for (int n = 2; n < 1000; ++n) {
            const std::string next = utf8Of(source.stem()) + "_" + std::to_string(n);
            if (named.empty() ? fs::exists(assets / pathOf(folder) / pathOf(next + suffix), ec) : fs::exists(assets / pathOf(folder) / pathOf(next), ec)) continue;
            if (named.empty()) stem = next;
            else into = folder + "/" + next;
            break;
        }
    }
    const auto in = [&](const std::string& name) { return into.empty() ? name : into + "/" + name; };
    const auto add = [&](const fs::path& from, const std::string& to, const std::string& content) {
        p.copies.push_back({utf8Of(from), to});
        p.clash |= differs(assets / pathOf(to), content);
        std::string settings; // "<file>.import" beside it comes along
        const std::string beside = utf8Of(from) + kImportSuffix;
        if (mkcontract::readFile(beside, settings)) {
            p.copies.push_back({beside, to + kImportSuffix});
            p.clash |= differs(assets / pathOf(to + kImportSuffix), settings);
        }
    };
    p.asset = in(stem + suffix);

    std::string text = bytes;
    std::vector<std::pair<fs::path, std::string>> others;
    for (const std::string& uri : named) {
        std::string decoded = uri;
        cgltf_decode_uri(decoded.data());
        decoded.resize(std::strlen(decoded.c_str()));
        const fs::path relative = pathOf(decoded).lexically_normal();
        const fs::path from = relative.is_absolute() ? relative : source.parent_path() / relative;
        std::string content;
        if (!mkcontract::readFile(utf8Of(from), content)) {
            p.missing.push_back(decoded);
            continue;
        }
        std::string to = utf8Of(relative);
        const std::string extensionNamed = extensionOf(to);
        const bool picture = extensionNamed == ".png" || extensionNamed == ".jpg" || extensionNamed == ".jpeg" || extensionNamed == ".ktx2" || extensionNamed == ".dds";
        // models/ takes no pictures (the project layout check refuses them): a .gltf's go to textures/<the model's folder>/<name>/
        if (picture && extension == ".gltf" && (into == "models" || into.starts_with("models/"))) {
            fs::path keep = pathOf(to);
            if (relative.is_absolute() || (!relative.empty() && *relative.begin() == "..")) keep = relative.filename();
            if (keep.begin() != keep.end() && *keep.begin() == "textures" && keep.has_parent_path()) keep = keep.lexically_relative("textures");
            const std::string at = "textures" + into.substr(6) + "/" + utf8Of(source.stem()) + "/" + utf8Of(keep);
            const std::string old = "\"" + uri + "\"", now = "\"" + utf8Of(pathOf(at).lexically_relative(pathOf(into))) + "\"";
            for (size_t found = text.find(old); found != std::string::npos; found = text.find(old, found + now.size())) text.replace(found, old.size(), now);
            add(from, at, content);
            continue;
        }
        // A path that leaves the model's folder: the file comes beside the model, and the model names it there
        if (relative.is_absolute() || (!relative.empty() && *relative.begin() == "..")) {
            to = utf8Of(relative.filename());
            if (extension == ".gltf") {
                const std::string old = "\"" + uri + "\"", now = "\"" + to + "\"";
                for (size_t at = text.find(old); at != std::string::npos; at = text.find(old, at + now.size())) text.replace(at, old.size(), now);
            }
        }
        add(from, in(to), content);
        others.push_back({from, to});
    }
    std::vector<Copy> rest = std::move(p.copies);
    p.copies.clear();
    add(source, p.asset, text);
    p.copies.insert(p.copies.end(), rest.begin(), rest.end());
    if (text != bytes) p.text = std::move(text);
    return p;
}

std::string apply(const Plan& plan, const std::string& assetsDir) {
    if (!plan.error.empty()) return plan.error;
    for (const Copy& c : plan.copies) {
        const fs::path to = pathOf(assetsDir) / pathOf(c.to);
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        if (c.to == plan.asset && !plan.text.empty()) {
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            if (!out.write(plan.text.data(), static_cast<std::streamsize>(plan.text.size()))) return trf("cannot write %s", utf8Of(to).c_str());
            continue;
        }
        if (fs::equivalent(pathOf(c.from), to, ec)) continue;
        ec.clear();
        fs::copy_file(pathOf(c.from), to, fs::copy_options::overwrite_existing, ec);
        if (ec) return c.to + ": " + ec.message();
    }
    return {};
}

} // namespace mkrender::tool::assetimport
