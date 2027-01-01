#include "ImportSettings.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace mkrender::tool {
namespace {

constexpr const char* kKindNames[] = {"hull", "box", "sphere", "capsule", "mesh", "none"};
constexpr size_t kMaxMaterials = 256; // the same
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

// #RRGGBB or #RRGGBBAA
bool color(const std::string& text, u32& out) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#' || text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return false;
    const u32 v = static_cast<u32>(std::strtoul((text.size() == 7 ? text.substr(1) + "FF" : text.substr(1)).c_str(), nullptr, 16));
    out = v >> 24 | (v >> 8 & 0xFF00u) | (v << 8 & 0xFF0000u) | v << 24;
    return true;
}
std::string colorText(u32 c) {
    char buf[16];
    std::snprintf(buf, sizeof buf, c >> 24 == 255 ? "#%02X%02X%02X" : "#%02X%02X%02X%02X", c & 255, c >> 8 & 255, c >> 16 & 255, c >> 24);
    return buf;
}

// As the engine reads it (asset/CollisionImport.cpp); a line it would refuse is kept as written
bool readEffect(const std::vector<std::string>& w, ImportEffect& out) {
    const bool trail = w[0] == "trail";
    if (!trail && w[0] != "effect" && w[0] != "hold") return false;
    if (w.size() < (trail ? 5u : 3u)) return false;
    size_t at = 3;
    if (trail) {
        out.point = w[1], out.tip = w[2];
        if (!number(w[3], out.seconds) || !(out.seconds > 0.0f) || out.seconds > 10.0f || !color(w[4], out.color)) return false;
        out.colorEnd = out.color & 0x00FFFFFFu;
        at = w.size() > 5 && color(w[5], out.colorEnd) ? 6 : 5;
    } else {
        (w[0] == "hold" ? out.model : out.effect) = w[1], out.point = w[2];
    }
    for (; at < w.size(); ++at) {
        if (w[at] == "stay") out.stay = true;
        else if (w[at] == "add" && trail) out.add = true;
        else if (at + 1 == w.size()) return false;
        else if (w[at] == "on") out.on = w[++at];
        else if (w[at] == "off") out.off = w[++at];
        else if (w[at] == "picture" && trail) out.picture = w[++at];
        else return false;
    }
    return !out.on.empty() || (out.off.empty() && !out.stay);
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
        if (w[0] == "attach" && w.size() >= 9 && out.attach.size() < kMaxShapes) {
            f32 n[6] = {};
            bool good = true;
            for (size_t i = 0; good && i < 6; ++i) good = number(w[i + 2], n[i]);
            if (good) {
                ImportAttach a{w[1], w[8], {n[0], n[1], n[2]}, {n[3], n[4], n[5]}};
                for (size_t i = 9; i < w.size(); ++i) a.joint += " " + w[i];
                out.attach.push_back(std::move(a));
                continue;
            }
        }
        if (ImportEffect effect; out.effects.size() < kMaxImportEffects && readEffect(w, effect)) {
            out.effects.push_back(std::move(effect));
            continue;
        }
        if (w[0] == "animations" && w.size() > 1 && out.animations.size() < kMaxShapes) {
            const size_t start = line.find_first_not_of(" \t", line.find("animations") + 10), last = line.find_last_not_of(" \t");
            out.animations.push_back(line.substr(start, last - start + 1));
            continue;
        }
        if (w[0] == "bone" && w.size() > 2 && out.bones.size() < 55) {
            const size_t name = line.find(w[1], line.find("bone") + 4), start = line.find_first_not_of(" \t", name + w[1].size()), last = line.find_last_not_of(" \t");
            out.bones.emplace_back(w[1], line.substr(start, last - start + 1));
            continue;
        }
        if (w[0] == "material" && w.size() > 2 && w[1].ends_with(".material") && out.materials.size() < kMaxMaterials) {
            const size_t file = line.find(w[1], line.find("material") + 8), start = line.find_first_not_of(" \t", file + w[1].size()), last = line.find_last_not_of(" \t");
            out.materials.emplace_back(line.substr(start, last - start + 1), w[1]);
            continue;
        }
        f32 v = 0.0f;
        const bool value = w.size() == 2 && number(w[1], v);
        if (w[0] == "scale" && value && v >= 0.001f && v <= 1000.0f) {
            out.scale = v;
            continue;
        }
        if (w[0] == "texturesize" && value && v >= 64.0f && v <= 16384.0f) {
            out.textureSize = static_cast<u32>(v);
            continue;
        }
        if (w[0] == "lods" && w.size() == 2 && (w[1] == "on" || w[1] == "off")) {
            out.lods = w[1] == "on";
            continue;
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
    if (s.scale != 1.0f) body += "scale", put(body, s.scale), body += '\n';
    if (!s.lods) body += "lods off\n";
    if (s.textureSize) body += "texturesize " + std::to_string(s.textureSize) + "\n";
    for (const ImportAttach& a : s.attach) {
        body += "attach " + a.name;
        put(body, a.position), put(body, a.rotation);
        body += " " + a.joint + "\n";
    }
    for (const ImportEffect& e : s.effects) {
        if (e.trail()) {
            body += "trail " + e.point + " " + e.tip;
            put(body, e.seconds);
            body += " " + colorText(e.color);
            if (e.colorEnd != (e.color & 0x00FFFFFFu)) body += " " + colorText(e.colorEnd);
            if (e.add) body += " add";
            if (!e.picture.empty() && e.picture.find(' ') == std::string::npos) body += " picture " + e.picture;
        } else {
            body += (e.model.empty() ? "effect " + e.effect : "hold " + e.model) + " " + e.point;
        }
        if (!e.on.empty()) body += " on " + e.on;
        if (!e.on.empty() && !e.off.empty()) body += " off " + e.off;
        if (!e.on.empty() && e.stay) body += " stay";
        body += '\n';
    }
    for (const std::string& file : s.animations) body += "animations " + file + "\n";
    for (const auto& [bone, joint] : s.bones) body += "bone " + bone + " " + joint + "\n";
    for (const auto& [name, file] : s.materials) body += "material " + file + " " + name + "\n";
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
    // Beside a cooked copy (a mod) the file stays, empty of settings: its new time is what makes the mod cook redo the model
    if (std::filesystem::exists(mkcontract::pathOf(modelFile + ".mkmodel"), ec) && std::filesystem::exists(mkcontract::pathOf(file), ec))
        return mkcontract::writeFile(file, "@format import 1\n");
    std::filesystem::remove(mkcontract::pathOf(file), ec);
    return !ec;
}

ImportSettings readImport(const std::string& file) { return parseImport(readImportText(file)); }

u32 smallerLimit(u32 a, u32 b) { return !a ? b : !b ? a : std::min(a, b); }

bool takesImport(std::string_view file) {
    for (const char* end : {".glb", ".gltf", ".vrm", ".png", ".jpg", ".jpeg"})
        if (file.ends_with(end)) return true;
    return false;
}

std::string moveImports(const std::string& project, const std::vector<mkcontract::AssetRename::Move>& moves) {
    std::string stayed;
    for (const mkcontract::AssetRename::Move& m : moves) {
        if (!takesImport(m.from)) continue;
        const std::string from = m.from + kImportSuffix, to = m.to + kImportSuffix;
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
