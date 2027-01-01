#include "MaterialFile.h"

#include "Strings.h"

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

// The lines with one value of each type
template <class T> struct Line {
    const char* key;
    std::optional<T> MaterialInstance::*value;
};
using M = MaterialInstance;
constexpr Line<f32> kNumbers[] = {{"metallic", &M::metallic}, {"roughness", &M::roughness}, {"shadingShift", &M::shadingShift}, {"shadingToony", &M::shadingToony},
                                  {"shadingShiftTextureScale", &M::shadingShiftTextureScale}, {"giEqualization", &M::giEqualization}, {"receiveShadow", &M::receiveShadow},
                                  {"outlineWidth", &M::outlineWidth}, {"outlineLightingMix", &M::outlineLightingMix},
                                  {"parametricRimFresnelPower", &M::parametricRimFresnelPower}, {"parametricRimLift", &M::parametricRimLift}, {"rimLightingMix", &M::rimLightingMix},
                                  {"hairHighlightPosition", &M::hairHighlightPosition}, {"hairHighlightWidth", &M::hairHighlightWidth}, {"hairHighlightSoftness", &M::hairHighlightSoftness},
                                  {"hairHighlightShiftTextureScale", &M::hairHighlightShiftTextureScale}, {"faceShadowCenter", &M::faceShadowCenter}};
constexpr Line<std::array<f32, 3>> kColors[] = {{"emissive", &M::emissive}, {"shadeColor", &M::shadeColor}, {"outlineColor", &M::outlineColor},
                                                {"matcapColor", &M::matcapColor}, {"parametricRimColor", &M::parametricRimColor}, {"hairHighlightColor", &M::hairHighlightColor}};
constexpr Line<bool> kSwitches[] = {{"toon", &M::toon}, {"outlineSmoothNormals", &M::outlineSmoothNormals}};
constexpr const char* kOutlineModes[] = {"none", "worldCoordinates", "screenCoordinates"}; // MaterialInstance::Outline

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
            if (row != "@format material 1") return error = tr("the first line is not '@format material 1'"), false;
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
        } else if (key == "outlineWidthMode") {
            for (int i = 0; i < 3; ++i)
                if (value == kOutlineModes[i]) out.outlineWidthMode = static_cast<M::Outline>(i), ok = true;
        } else {
            for (const auto& line : kColors)
                if (std::array<f32, 3> c{}; key == line.key && (ok = numbers(value, c.data(), 3))) out.*line.value = c;
            for (const auto& line : kNumbers)
                if (f32 v = 0.0f; key == line.key && (ok = numbers(value, &v, 1))) out.*line.value = v;
            for (const auto& line : kSwitches)
                if (key == line.key && (ok = value == "0" || value == "1")) out.*line.value = value == "1";
            for (const MaterialPicture& line : kMaterialPictures)
                if (key == line.key && (ok = !value.empty())) out.*line.path = value == "none" ? std::string() : value;
        }
        if (!ok) return error = trf("line %d is not understood: %s", static_cast<int>(line), std::string(row).c_str()), false;
    }
    if (!format) return error = tr("the file is empty"), false;
    if (out.base.empty()) return error = tr("no 'base <model file>.glb#<material name>' line"), false;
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
    const auto text = [&](const char* key, const std::string& value) { out += std::string(key) + " " + value + "\n"; };
    for (const auto& l : kSwitches)
        if (m.*l.value) text(l.key, *(m.*l.value) ? "1" : "0");
    if (m.outlineWidthMode) text("outlineWidthMode", kOutlineModes[static_cast<int>(*m.outlineWidthMode)]);
    for (const auto& l : kColors)
        if (l.value != &M::emissive && m.*l.value) line(l.key, (m.*l.value)->data(), 3);
    for (const auto& l : kNumbers)
        if (l.value != &M::metallic && l.value != &M::roughness && m.*l.value) line(l.key, &*(m.*l.value), 1);
    for (const MaterialPicture& l : kMaterialPictures)
        if (m.*l.path) text(l.key, (m.*l.path)->empty() ? "none" : *(m.*l.path));
    return out;
}

void applyMaterialInstance(const MaterialInstance& instance, MaterialData& material) {
    if (instance.baseColor) std::copy(instance.baseColor->begin(), instance.baseColor->end(), material.baseColor);
    if (instance.emissive) std::copy(instance.emissive->begin(), instance.emissive->end(), material.emissive);
    if (instance.metallic) material.metallic = *instance.metallic;
    if (instance.roughness) material.roughness = *instance.roughness;
    const auto number = [](const std::optional<f32>& own, f32& value) { value = own.value_or(value); };
    const auto feature = [&](bool on, u32 bit) { material.features = on ? material.features | bit : material.features & ~bit; };
    if (instance.toon) feature(*instance.toon, kMaterialToon);
    if (instance.shadeColor) std::copy(instance.shadeColor->begin(), instance.shadeColor->end(), material.shadeColor);
    number(instance.shadingShift, material.shadingShift);
    number(instance.shadingToony, material.shadingToony);
    number(instance.shadingShiftTextureScale, material.shadingShiftTextureScale);
    number(instance.giEqualization, material.giEqualization);
    number(instance.receiveShadow, material.receiveShadow);
    if (instance.outlineWidthMode) {
        feature(*instance.outlineWidthMode != M::Outline::None, kMaterialOutline);
        material.outlineWidthMode = *instance.outlineWidthMode == M::Outline::Screen ? kOutlineScreen : kOutlineWorld;
    }
    number(instance.outlineWidth, material.outlineWidth);
    if (instance.outlineColor) std::copy(instance.outlineColor->begin(), instance.outlineColor->end(), material.outlineColor);
    number(instance.outlineLightingMix, material.outlineLightingMix);
    if (instance.outlineSmoothNormals) material.outlineSmoothNormals = *instance.outlineSmoothNormals ? 1u : 0u;
    if (instance.matcapColor) std::copy(instance.matcapColor->begin(), instance.matcapColor->end(), material.matcapColor);
    if (instance.parametricRimColor) std::copy(instance.parametricRimColor->begin(), instance.parametricRimColor->end(), material.parametricRimColor);
    number(instance.parametricRimFresnelPower, material.parametricRimFresnelPower);
    number(instance.parametricRimLift, material.parametricRimLift);
    number(instance.rimLightingMix, material.rimLightingMix);
    if (instance.hairHighlightColor) std::copy(instance.hairHighlightColor->begin(), instance.hairHighlightColor->end(), material.hairHighlightColor);
    number(instance.hairHighlightPosition, material.hairHighlightPosition);
    number(instance.hairHighlightWidth, material.hairHighlightWidth);
    number(instance.hairHighlightSoftness, material.hairHighlightSoftness);
    number(instance.hairHighlightShiftTextureScale, material.hairHighlightShiftTextureScale);
    number(instance.faceShadowCenter, material.faceShadowCenter);
}

} // namespace mkrender::tool
