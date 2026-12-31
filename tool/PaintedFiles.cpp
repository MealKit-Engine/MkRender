#include "PaintedFiles.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace mkrender::tool {
namespace {

namespace fs = std::filesystem;

constexpr const char* kFormat = "@format painted 1";
constexpr const char* kKinds[] = {"heightmap", "splatmap", "scatter"}; // PaintedFile::Kind

fs::path pathOf(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

bool writeAll(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return !out.fail();
}

bool readAll(const fs::path& path, std::string& out) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

} // namespace

PaintedFile::Kind paintedKind(const std::string& bytes) {
    if (bytes.rfind("\x89PNG", 0) != 0) return PaintedFile::Kind::Scatter;
    constexpr size_t kBitDepth = 24; // signature 8, chunk length and name 8, width and height 8
    return bytes.size() > kBitDepth && bytes[kBitDepth] == 16 ? PaintedFile::Kind::Heightmap : PaintedFile::Kind::Splatmap;
}

bool writePaintedFiles(const std::string& folder, const std::vector<PaintedFile>& files, std::string& error) {
    const fs::path target = pathOf(folder), temp = pathOf(folder + ".tmp");
    std::error_code ec;
    fs::remove_all(temp, ec);
    if (files.empty()) {
        fs::remove_all(target, ec);
        if (ec) error = "cannot remove " + folder;
        return !ec;
    }
    fs::create_directories(temp, ec);
    std::string index = std::string("# MkRender: painted files of an autosave, written by the program\n") + kFormat + "\n";
    for (size_t i = 0; i < files.size(); ++i) {
        if (!writeAll(temp / std::to_string(i), files[i].bytes)) {
            error = "cannot write " + folder;
            return false;
        }
        index += std::string(kKinds[static_cast<size_t>(files[i].kind)]) + " " + std::to_string(i) + " " + files[i].path + "\n";
    }
    // The index comes last: a folder that has one is complete (readPaintedFiles)
    if (!writeAll(temp / "index.txt", index)) {
        error = "cannot write " + folder;
        return false;
    }
    fs::remove_all(target, ec);
    if (!ec) fs::rename(temp, target, ec);
    if (ec) error = "cannot write " + folder;
    return !ec;
}

bool readPaintedFiles(const std::string& folder, std::vector<PaintedFile>& files, std::string& error) {
    files.clear();
    std::error_code ec;
    fs::path from = pathOf(folder);
    if (!fs::exists(from / "index.txt", ec)) from = pathOf(folder + ".tmp"); // the program ended between the two steps of a write
    if (!fs::exists(from / "index.txt", ec)) return true;
    std::string index;
    if (!readAll(from / "index.txt", index)) {
        error = "cannot open " + folder;
        return false;
    }
    std::istringstream in(index);
    std::string line;
    bool known = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '@') {
            known = line == kFormat;
            continue;
        }
        const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
        PaintedFile f;
        bool ok = known && b != std::string::npos && b + 1 < line.size();
        const std::string name = ok ? line.substr(a + 1, b - a - 1) : std::string();
        ok = ok && !name.empty() && name.find_first_not_of("0123456789") == std::string::npos;
        if (ok) {
            const std::string kind = line.substr(0, a);
            size_t k = 0;
            while (k < std::size(kKinds) && kind != kKinds[k]) ++k;
            ok = k < std::size(kKinds);
            f.kind = static_cast<PaintedFile::Kind>(k);
            f.path = line.substr(b + 1);
        }
        if (!ok || !readAll(from / name, f.bytes)) {
            error = "cannot read " + folder + ": " + line;
            files.clear();
            return false;
        }
        files.push_back(std::move(f));
    }
    return true;
}

} // namespace mkrender::tool
