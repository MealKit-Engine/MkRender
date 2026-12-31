#include "ImportSettings.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace mkrender::tool {
namespace {

constexpr const char* kKindNames[] = {"hull", "box", "sphere", "capsule", "mesh", "none"};
constexpr size_t kMaxShapes = 64; // the engine's (asset/CollisionImport.h)

std::vector<std::string> words(std::string_view line) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < line.size()) {
        const size_t start = line.find_first_not_of(" \t\r", at);
        if (start == std::string_view::npos) break;
        const size_t end = std::min(line.find_first_of(" \t\r", start), line.size());
        out.emplace_back(line.substr(start, end - start));
        at = end;
    }
    return out;
}

bool number(const std::string& text, f32& out) {
    char* end = nullptr;
    out = std::strtof(text.c_str(), &end);
    return !text.empty() && end == text.c_str() + text.size() && std::fabs(out) <= 1.0e6f;
}

bool readShape(const std::vector<std::string>& w, ImportShape& out) {
    const bool box = w[0] == "box", sphere = w[0] == "sphere", capsule = w[0] == "capsule";
    const size_t count = w.size() - 1;
    if (!(box ? count == 6 || count == 9 : sphere ? count == 4 : capsule && (count == 5 || count == 8))) return false;
    f32 v[9] = {};
    for (size_t i = 0; i < count; ++i)
        if (!number(w[i + 1], v[i])) return false;
    if (box ? !(v[3] > 0 && v[4] > 0 && v[5] > 0) : sphere ? !(v[3] > 0) : !(v[3] > 0 && v[4] > 0)) return false;
    out = {};
    out.center = {v[0], v[1], v[2]};
    if (box) {
        out.size = {v[3], v[4], v[5]};
        if (count == 9) out.rotation = {v[6], v[7], v[8]};
    } else {
        out.type = sphere ? ShapeType::Sphere : ShapeType::Capsule;
        out.radius = v[3];
        if (capsule) out.height = v[4];
        if (count == 8) out.rotation = {v[5], v[6], v[7]};
    }
    return true;
}

void put(std::string& out, f32 v) {
    char buf[32];
    const std::to_chars_result r = std::to_chars(buf, buf + sizeof buf, v == 0.0f ? 0.0f : v);
    out += ' ';
    out.append(buf, r.ptr);
}
void put(std::string& out, Vec3 v) { put(out, v.x), put(out, v.y), put(out, v.z); }

} // namespace

ImportSettings parseImport(std::string_view text) {
    ImportSettings out;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    bool format = false;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line(text.substr(at, end - at));
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::vector<std::string> w = words(line);
        if (w.empty()) continue;
        if (w[0] == "@format" && !format) {
            format = true;
            continue;
        }
        if (w[0] == "collision") {
            for (size_t i = 0; w.size() == 2 && i < std::size(kKindNames); ++i)
                if (w[1] == kKindNames[i]) out.kind = static_cast<CollisionKind>(i);
            continue; // one that can't be read is replaced by the next choice
        }
        ImportShape shape;
        if (out.shapes.size() < kMaxShapes && readShape(w, shape)) out.shapes.push_back(shape);
        else out.others.push_back(std::move(line));
    }
    if (!out.shapes.empty()) out.kind = CollisionKind::Shapes;
    return out;
}

std::string importText(const ImportSettings& s) {
    std::string body;
    if (s.kind == CollisionKind::Shapes) {
        for (const ImportShape& p : s.shapes) {
            body += p.type == ShapeType::Box ? "box" : p.type == ShapeType::Sphere ? "sphere" : "capsule";
            put(body, p.center);
            if (p.type == ShapeType::Box) put(body, p.size);
            else put(body, p.radius);
            if (p.type == ShapeType::Capsule) put(body, p.height);
            if (p.type != ShapeType::Sphere && (p.rotation.x != 0 || p.rotation.y != 0 || p.rotation.z != 0)) put(body, p.rotation);
            body += '\n';
        }
    } else if (s.kind != CollisionKind::Hull) {
        body += std::string("collision ") + kKindNames[static_cast<size_t>(s.kind)] + "\n";
    }
    for (const std::string& line : s.others) body += line + "\n";
    return body.empty() ? body : "@format import 1\n" + body;
}

std::string readImportText(const std::string& modelFile) {
    std::string out;
    if (!mkcontract::readFile(modelFile + kImportSuffix, out)) out.clear();
    return out;
}

bool writeImportText(const std::string& modelFile, const std::string& text) {
    const std::string file = modelFile + kImportSuffix;
    if (!text.empty()) return mkcontract::writeFile(file, text);
    std::error_code ec;
    std::filesystem::remove(mkcontract::pathOf(file), ec);
    return !ec;
}

std::string moveImports(const std::string& project, const std::vector<mkcontract::AssetRename::Move>& moves, bool back) {
    std::string stayed;
    for (const mkcontract::AssetRename::Move& m : moves) {
        if (!m.from.ends_with(".glb") && !m.from.ends_with(".gltf")) continue;
        const std::string from = (back ? m.to : m.from) + kImportSuffix, to = (back ? m.from : m.to) + kImportSuffix;
        const std::filesystem::path source = mkcontract::pathOf(mkcontract::joinPath(project, from)),
                                    target = mkcontract::pathOf(mkcontract::joinPath(project, to));
        std::error_code ec;
        if (!std::filesystem::is_regular_file(source, ec)) continue; // none, or moved with its folder
        // A rename that only changes capitals finds its own file there on some disks
        if (std::filesystem::exists(target, ec) && !std::filesystem::equivalent(source, target, ec)) {
            stayed = from;
            continue;
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        std::filesystem::rename(source, target, ec);
        if (ec) stayed = from;
    }
    return stayed;
}

} // namespace mkrender::tool
