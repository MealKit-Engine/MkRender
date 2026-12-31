#include "MaterialFile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkrender::tool {
namespace {

// Exactly `count` finite numbers
bool numbers(const std::string& text, f32* out, int count) {
    const char* p = text.c_str();
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(p, &end);
        if (end == p || !std::isfinite(out[i])) return false;
        p = end;
    }
    while (*p == ' ' || *p == '\t') ++p;
    return *p == 0;
}

} // namespace

bool parseMaterialInstance(std::string_view text, MaterialInstance& out, std::string& error) {
    out = {};
    bool format = false;
    int line = 0;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        std::string_view row = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        ++line;
        const size_t first = row.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) continue;
        row = row.substr(first, row.find_last_not_of(" \t\r") + 1 - first);
        if (row[0] == '#') {
            out.comments += std::string(row) + "\n";
            continue;
        }
        if (!format) {
            if (row != "@format material 1") return error = "the first line is not '@format material 1'", false;
            format = true;
            continue;
        }
        const size_t space = std::min(row.find_first_of(" \t"), row.size());
        const std::string_view key = row.substr(0, space);
        const size_t at = row.find_first_not_of(" \t", space);
        const std::string value(at == std::string_view::npos ? std::string_view() : row.substr(at));
        bool ok = false;
        if (key == "base") {
            out.base = value; // the rest of the line: material names may have spaces
            ok = !value.empty();
        } else if (key == "baseColor") {
            std::array<f32, 4> c{};
            if ((ok = numbers(value, c.data(), 4))) out.baseColor = c;
        } else if (key == "emissive") {
            std::array<f32, 3> c{};
            if ((ok = numbers(value, c.data(), 3))) out.emissive = c;
        } else if (key == "metallic" || key == "roughness") {
            f32 v = 0.0f;
            if ((ok = numbers(value, &v, 1))) (key == "metallic" ? out.metallic : out.roughness) = v;
        }
        if (!ok) return error = "line " + std::to_string(line) + " is not understood: " + std::string(row), false;
    }
    if (!format) return error = "the file is empty", false;
    if (out.base.empty()) return error = "no 'base <model file>.glb#<material name>' line", false;
    return true;
}

std::string writeMaterialInstance(const MaterialInstance& m) {
    std::string out = "@format material 1\n" + m.comments + "base " + m.base + "\n";
    const auto line = [&](const char* key, const f32* v, int count) {
        out += key;
        for (int i = 0; i < count; ++i) {
            char text[32];
            std::snprintf(text, sizeof(text), " %.6g", static_cast<double>(v[i]));
            out += text;
        }
        out += "\n";
    };
    if (m.baseColor) line("baseColor", m.baseColor->data(), 4);
    if (m.metallic) line("metallic", &*m.metallic, 1);
    if (m.roughness) line("roughness", &*m.roughness, 1);
    if (m.emissive) line("emissive", m.emissive->data(), 3);
    return out;
}

void applyMaterialInstance(const MaterialInstance& instance, MaterialData& material) {
    if (instance.baseColor) std::copy(instance.baseColor->begin(), instance.baseColor->end(), material.baseColor);
    if (instance.emissive) std::copy(instance.emissive->begin(), instance.emissive->end(), material.emissive);
    if (instance.metallic) material.metallic = *instance.metallic;
    if (instance.roughness) material.roughness = *instance.roughness;
}

} // namespace mkrender::tool
