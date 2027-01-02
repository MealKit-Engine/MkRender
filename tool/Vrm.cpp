// Keep the same as the engine's module-asset src/mealkit/asset/VrmImport.cpp, without what only a running game uses (eyes, rules between expressions).
// After the specification (https://github.com/vrm-c/vrm-specification); VRM 0.x values go to what 1.0 means by them as in UniVRM's own migration
#include "Vrm.h"

#include "Strings.h"

#include <cgltf.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <tuple>

namespace mkrender::tool {
namespace {

struct Json {
    enum class Kind : u8 { Null, Number, Text, List, Object } kind = Kind::Null; // true and false are the numbers 1 and 0
    f64 number = 0.0;
    std::string text;
    std::vector<std::string> keys; // objects: one per item
    std::vector<Json> items;

    const Json& operator[](std::string_view key) const {
        static const Json none;
        for (size_t i = 0; i < keys.size(); ++i)
            if (keys[i] == key) return items[i];
        return none;
    }
    bool isNumber() const { return kind == Kind::Number && std::isfinite(number); }
    f32 real(f32 otherwise) const { return isNumber() ? static_cast<f32>(std::clamp(number, -1e6, 1e6)) : otherwise; }
    i32 index() const { return isNumber() && number >= 0.0 && number < 1e9 ? static_cast<i32>(number) : -1; }
    bool on() const { return isNumber() && number != 0.0; }
};

struct JsonReader {
    const char* p;

    void blank() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p; }
    bool hex(u32& out) {
        out = 0;
        for (int i = 0; i < 4; ++i, ++p) {
            const char c = *p;
            const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (v < 0) return false;
            out = out * 16 + static_cast<u32>(v);
        }
        return true;
    }
    bool string(std::string& out) {
        if (*p != '"') return false;
        for (++p; *p && *p != '"';) {
            if (*p != '\\') {
                out += *p++;
                continue;
            }
            const char c = *++p;
            if (!c) return false;
            ++p;
            if (c != 'u') {
                out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
                continue;
            }
            u32 code = 0, low = 0;
            if (!hex(code)) return false;
            if (code >= 0xD800 && code < 0xDC00 && p[0] == '\\' && p[1] == 'u') {
                p += 2;
                if (!hex(low)) return false;
                code = 0x10000 + ((code - 0xD800) << 10) + ((low - 0xDC00) & 0x3FF);
            }
            if (code < 0x80) out += static_cast<char>(code);
            else if (code < 0x800) out += static_cast<char>(0xC0 | code >> 6), out += static_cast<char>(0x80 | (code & 63));
            else if (code < 0x10000) out += static_cast<char>(0xE0 | code >> 12), out += static_cast<char>(0x80 | (code >> 6 & 63)), out += static_cast<char>(0x80 | (code & 63));
            else out += static_cast<char>(0xF0 | code >> 18), out += static_cast<char>(0x80 | (code >> 12 & 63)), out += static_cast<char>(0x80 | (code >> 6 & 63)), out += static_cast<char>(0x80 | (code & 63));
        }
        if (*p != '"') return false;
        ++p;
        return true;
    }
    bool value(Json& out, int depth) {
        if (depth > 32) return false;
        blank();
        if (*p == '"') {
            out.kind = Json::Kind::Text;
            return string(out.text);
        }
        if (*p == '{' || *p == '[') {
            const bool object = *p == '{';
            const char close = object ? '}' : ']';
            out.kind = object ? Json::Kind::Object : Json::Kind::List;
            ++p;
            for (blank(); *p != close; blank()) {
                if (!out.items.empty()) {
                    if (*p != ',') return false;
                    ++p;
                    blank();
                }
                if (object) {
                    std::string key;
                    if (!string(key)) return false;
                    blank();
                    if (*p++ != ':') return false;
                    out.keys.push_back(std::move(key));
                }
                out.items.emplace_back();
                if (!value(out.items.back(), depth + 1)) return false;
            }
            ++p;
            return true;
        }
        for (const auto& [word, kind, number] : {std::tuple{"true", Json::Kind::Number, 1.0}, std::tuple{"false", Json::Kind::Number, 0.0}, std::tuple{"null", Json::Kind::Null, 0.0}})
            if (std::strncmp(p, word, std::strlen(word)) == 0) {
                p += std::strlen(word);
                out.kind = kind;
                out.number = number;
                return true;
            }
        char* end = nullptr;
        out.kind = Json::Kind::Number;
        out.number = std::strtod(p, &end);
        if (end == p) return false;
        p = end;
        return true;
    }
};

const char* extension(const cgltf_extension* list, cgltf_size count, const char* name) {
    for (cgltf_size i = 0; i < count; ++i)
        if (list[i].name && list[i].data && std::strcmp(list[i].name, name) == 0) return list[i].data;
    return nullptr;
}

bool parse(const char* text, Json& out) {
    JsonReader reader{text};
    return reader.value(out, 0) && out.kind == Json::Kind::Object;
}

void color(const Json& from, f32 (&to)[3], bool srgb = false) {
    for (size_t i = 0; i < 3 && i < from.items.size(); ++i) {
        const f32 c = std::max(from.items[i].real(to[i]), 0.0f);
        to[i] = !srgb ? c : c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
}

std::string lowered(std::string s) {
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return s;
}

void addExpression(VrmSource& out, std::string name, std::vector<VrmSource::Bind> binds, bool paints) {
    if (paints) out.painting.push_back(name);
    if (name.empty() || binds.empty()) return;
    for (const VrmSource::Expression& other : out.expressions)
        if (other.name == name) return;
    out.expressions.push_back({std::move(name), std::move(binds)});
}

// Pictures of MToon that nothing draws
void unused(VrmSource::Material& m, const Json& textures, std::initializer_list<std::pair<const char*, const char*>> names) {
    for (const auto& [key, what] : names)
        if (const Json& t = textures[key]; t.index() >= 0 || t["index"].index() >= 0) m.ignored.push_back(trf("the MToon %s picture is not supported (ignored)", tr(what)));
}

void readMtoon(const Json& j, VrmSource::Material& out) {
    Mtoon& m = out.mtoon;
    m.used = 1;
    color(j["shadeColorFactor"], m.shadeColor);
    out.shade = j["shadeMultiplyTexture"]["index"].index();
    out.shift = j["shadingShiftTexture"]["index"].index();
    out.shiftScale = j["shadingShiftTexture"]["scale"].real(1.0f);
    out.outlineWidth = j["outlineWidthMultiplyTexture"]["index"].index();
    m.shadingShift = j["shadingShiftFactor"].real(m.shadingShift);
    m.shadingToony = j["shadingToonyFactor"].real(m.shadingToony);
    m.giEqualization = j["giEqualizationFactor"].real(m.giEqualization);
    color(j["matcapFactor"], m.matcapColor);
    color(j["parametricRimColorFactor"], m.rimColor);
    m.rimPower = j["parametricRimFresnelPowerFactor"].real(m.rimPower);
    m.rimLift = j["parametricRimLiftFactor"].real(m.rimLift);
    m.rimLightingMix = j["rimLightingMixFactor"].real(m.rimLightingMix);
    const std::string& mode = j["outlineWidthMode"].text;
    m.outline = mode == "worldCoordinates" ? Mtoon::Outline::World : mode == "screenCoordinates" ? Mtoon::Outline::Screen : Mtoon::Outline::None;
    m.outlineWidth = m.outline == Mtoon::Outline::None ? 0.0f : j["outlineWidthFactor"].real(0.0f);
    color(j["outlineColorFactor"], m.outlineColor);
    m.outlineLightingMix = j["outlineLightingMixFactor"].real(m.outlineLightingMix);
    m.transparentWithZWrite = j["transparentWithZWrite"].on() ? 1u : 0u;
    m.renderQueueOffset = static_cast<i32>(j["renderQueueOffsetNumber"].real(0.0f));
    m.uvScroll[0] = j["uvAnimationScrollXSpeedFactor"].real(0.0f);
    m.uvScroll[1] = j["uvAnimationScrollYSpeedFactor"].real(0.0f);
    m.uvRotation = j["uvAnimationRotationSpeedFactor"].real(0.0f);
    out.matcap = j["matcapTexture"]["index"].index();
    out.rim = j["rimMultiplyTexture"]["index"].index();
    unused(out, j, {{"uvAnimationMaskTexture", trn("uv animation mask")}});
}

// A shader of 0.x by its name, with Unity's property names
void readMaterial0(const Json& j, cgltf_material& gltf, VrmSource::Material& out) {
    const std::string& shader = j["shader"].text;
    const Json &number = j["floatProperties"], &vector = j["vectorProperties"], &picture = j["textureProperties"];
    const bool mtoon = shader == "VRM/MToon";
    if (shader.rfind("VRM/Unlit", 0) == 0 || shader.rfind("Unlit/", 0) == 0) gltf.unlit = 1;
    else if (!mtoon) return; // VRM_USE_GLTFSHADER: all of it is in the glTF material
    // One place for all pictures (Unity counts v from the bottom). Newer files have it in the glTF material too
    if (const Json& st = vector["_MainTex"]; st.items.size() == 4) {
        const f32 x = st.items[0].real(0.0f), y = st.items[1].real(0.0f), sx = st.items[2].real(1.0f), sy = st.items[3].real(1.0f);
        for (cgltf_texture_view* v : {&gltf.pbr_metallic_roughness.base_color_texture, &gltf.normal_texture, &gltf.emissive_texture})
            if (v->texture && !v->has_transform) {
                v->has_transform = 1;
                v->transform = {};
                v->transform.offset[0] = x, v->transform.offset[1] = 1.0f - y - sy;
                v->transform.scale[0] = sx, v->transform.scale[1] = sy;
            }
    }
    if (!mtoon) return;
    Mtoon& m = out.mtoon;
    m.used = 1;
    color(vector["_ShadeColor"], m.shadeColor, true);
    out.shade = picture["_ShadeTexture"].index();
    if (out.shade < 0) out.shade = picture["_MainTex"].index();
    out.outlineWidth = picture["_OutlineWidthTexture"].index(); // 0.x reads its red channel, 1.0 green: these pictures are gray
    // 0.x: lit from `shift` up to a place between 1 and `shift`. 1.0: the middle of that and how narrow it is
    const f32 shift = number["_ShadeShift"].real(0.0f), toony = number["_ShadeToony"].real(0.9f), lit = 1.0f + (shift - 1.0f) * toony;
    m.shadingShift = std::clamp(-(lit + shift) * 0.5f, -1.0f, 1.0f);
    m.shadingToony = std::clamp((2.0f - (lit - shift)) * 0.5f, 0.0f, 1.0f);
    m.giEqualization = std::clamp(1.0f - number["_IndirectLightIntensity"].real(0.1f), 0.0f, 1.0f);
    m.receiveShadow = std::clamp(number["_ReceiveShadowRate"].real(1.0f), 0.0f, 1.0f);
    out.matcap = picture["_SphereAdd"].index();
    out.rim = picture["_RimTexture"].index(); // 1.0 also multiplies the matcap with it
    for (f32& c : m.matcapColor) c = out.matcap >= 0 ? 1.0f : 0.0f;
    color(vector["_RimColor"], m.rimColor, true);
    m.rimPower = number["_RimFresnelPower"].real(1.0f);
    m.rimLift = number["_RimLift"].real(0.0f);
    m.rimLightingMix = number["_RimLightingMix"].real(0.0f);
    const i32 mode = number["_OutlineWidthMode"].index();
    m.outline = mode == 1 ? Mtoon::Outline::World : mode == 2 ? Mtoon::Outline::Screen : Mtoon::Outline::None;
    m.outlineWidth = m.outline == Mtoon::Outline::None ? 0.0f : number["_OutlineWidth"].real(0.0f) * (mode == 1 ? 0.01f : 0.005f); // centimeters, or percent of half the screen's height
    color(vector["_OutlineColor"], m.outlineColor, true);
    m.outlineLightingMix = number["_OutlineColorMode"].index() == 1 ? number["_OutlineLightingMix"].real(1.0f) : 0.0f;
    m.transparentWithZWrite = number["_BlendMode"].index() == 3 ? 1u : 0u;
    m.uvScroll[0] = number["_UvAnimScrollX"].real(0.0f);
    m.uvScroll[1] = -number["_UvAnimScrollY"].real(0.0f);
    m.uvRotation = number["_UvAnimRotation"].real(0.0f) * 6.2831853f;
    unused(out, picture, {{"_ReceiveShadowTexture", trn("shadow receiving")}, {"_ShadingGradeTexture", trn("shading grade")}, {"_UvAnimMaskTexture", trn("uv animation mask")}});
}

void addBone(VrmSource& out, const cgltf_data& data, std::string name, i32 node) {
    if (node < 0 || static_cast<cgltf_size>(node) >= data.nodes_count) return;
    for (const auto& [bone, at] : out.bones)
        if (bone == name) return;
    out.bones.emplace_back(std::move(name), static_cast<u32>(node));
}

// The human bones of a file's VRM part. 1.0 counts the thumb from the wrist: those of 0.x are renamed
void readBones0(const Json& vrm, const cgltf_data& data, VrmSource& out) {
    for (const Json& b : vrm["humanoid"]["humanBones"].items) {
        std::string name = b["bone"].text; // 1.0 counts the thumb from the wrist
        for (const char* side : {"left", "right"}) {
            if (name == std::string(side) + "ThumbProximal") name = std::string(side) + "ThumbMetacarpal";
            else if (name == std::string(side) + "ThumbIntermediate") name = std::string(side) + "ThumbProximal";
        }
        if (!name.empty()) addBone(out, data, name, b["node"].index());
    }
}

void readBones1(const Json& vrm, const cgltf_data& data, VrmSource& out) {
    const Json& bones = vrm["humanoid"]["humanBones"];
    for (size_t i = 0; i < bones.keys.size(); ++i) addBone(out, data, bones.keys[i], bones.items[i]["node"].index());
}

void readVrm0(const Json& vrm, cgltf_data& data, VrmSource& out) {
    out.version = 1;
    static constexpr const char* kPresets[][2] = {
        {"neutral", "neutral"}, {"a", "aa"}, {"i", "ih"}, {"u", "ou"}, {"e", "ee"}, {"o", "oh"}, {"blink", "blink"}, {"blink_l", "blinkLeft"}, {"blink_r", "blinkRight"},
        {"joy", "happy"}, {"angry", "angry"}, {"sorrow", "sad"}, {"fun", "relaxed"}, {"surprised", "surprised"},
        {"lookup", "lookUp"}, {"lookdown", "lookDown"}, {"lookleft", "lookLeft"}, {"lookright", "lookRight"}};
    for (const Json& g : vrm["blendShapeMaster"]["blendShapeGroups"].items) {
        std::string name = g["name"].text, preset = lowered(g["presetName"].text);
        if (preset.empty() || preset == "unknown") preset = lowered(name); // some files only name it
        for (const auto& [from, to] : kPresets)
            if (preset == from) name = to;
        std::vector<VrmSource::Bind> binds;
        for (const Json& b : g["binds"].items)
            if (b["mesh"].index() >= 0 && b["index"].index() >= 0)
                binds.push_back({b["mesh"].index(), -1, static_cast<u32>(b["index"].index()), std::clamp(b["weight"].real(100.0f) * 0.01f, 0.0f, 1.0f)});
        addExpression(out, std::move(name), std::move(binds), !g["materialValues"].items.empty());
    }
    const Json& materials = vrm["materialProperties"]; // in the order of the glTF materials
    for (size_t i = 0; i < materials.items.size() && i < data.materials_count; ++i) readMaterial0(materials.items[i], data.materials[i], out.materials[i]);
}

void readVrm1(const Json& vrm, VrmSource& out) {
    out.version = 2;
    for (const char* group : {"preset", "custom"}) {
        const Json& list = vrm["expressions"][group];
        for (size_t i = 0; i < list.keys.size(); ++i) {
            const Json& from = list.items[i];
            std::vector<VrmSource::Bind> binds;
            for (const Json& b : from["morphTargetBinds"].items)
                if (b["node"].index() >= 0 && b["index"].index() >= 0) binds.push_back({-1, b["node"].index(), static_cast<u32>(b["index"].index()), std::clamp(b["weight"].real(1.0f), 0.0f, 1.0f)});
            addExpression(out, list.keys[i], std::move(binds), !from["materialColorBinds"].items.empty() || !from["textureTransformBinds"].items.empty());
        }
    }
}

// VRMC_node_constraint: on the node that follows, also in a model that is no avatar
void readConstraint(const Json& j, u32 node, VrmSource& out) {
    const Json& list = j["constraint"];
    for (const auto& [key, kind] : {std::pair{"rotation", ConstraintKind::Rotation}, std::pair{"roll", ConstraintKind::Roll}, std::pair{"aim", ConstraintKind::Aim}}) {
        const Json& from = list[key];
        if (from.kind != Json::Kind::Object) continue;
        JointConstraint c;
        c.joint = node;
        c.source = static_cast<u32>(from["source"].index()); // none: out of range, left out with the others
        c.kind = kind;
        c.weight = std::clamp(from["weight"].real(1.0f), 0.0f, 1.0f);
        const std::string& axis = from[kind == ConstraintKind::Aim ? "aimAxis" : "rollAxis"].text; // "PositiveX", "NegativeZ", "Y"
        const f32 way = axis.rfind("Negative", 0) == 0 ? -1.0f : 1.0f;
        const char last = axis.empty() ? 'X' : axis.back();
        c.axis = {last == 'X' ? way : 0.0f, last == 'Y' ? way : 0.0f, last == 'Z' ? way : 0.0f};
        out.constraints.push_back(c);
        return;
    }
    out.problems.push_back(tr("a node constraint is of an unknown kind (left out)"));
}

} // namespace

std::vector<std::pair<std::string, u32>> humanBones(const cgltf_data& data) {
    VrmSource out;
    for (const char* key : {"VRMC_vrm", "VRMC_vrm_animation", "VRM"}) {
        const char* text = extension(data.data_extensions, data.data_extensions_count, key);
        if (Json vrm; text && parse(text, vrm)) {
            if (std::string_view(key) == "VRM") readBones0(vrm, data, out);
            else readBones1(vrm, data, out);
            break;
        }
    }
    return std::move(out.bones);
}

VrmAbout readVrmAbout(const cgltf_data& data) {
    using Allowed = VrmAbout::Allowed;
    VrmAbout out;
    Json vrm;
    const char* one = extension(data.data_extensions, data.data_extensions_count, "VRMC_vrm");
    const char* zero = extension(data.data_extensions, data.data_extensions_count, "VRM");
    if ((!one && !zero) || !parse(one ? one : zero, vrm)) return out;
    const Json& meta = vrm["meta"];
    out.version = one ? 2 : 1;
    if (one) { // what the file leaves out is not allowed (the specification's defaults)
        out.name = meta["name"].text;
        for (const Json& author : meta["authors"].items) out.authors += (out.authors.empty() ? "" : ", ") + author.text;
        out.license = !meta["otherLicenseUrl"].text.empty() ? meta["otherLicenseUrl"].text : meta["licenseUrl"].text;
        out.ownLicense = !meta["otherLicenseUrl"].text.empty();
        out.credit = meta["creditNotation"].text != "unnecessary";
        out.others = meta["avatarPermission"].text == "everyone" ? Allowed::Yes : Allowed::No;
        const std::string& commercial = meta["commercialUsage"].text;
        out.commercial = commercial == "corporation" || commercial == "personalProfit" ? Allowed::Yes : Allowed::No;
        out.redistribution = meta["allowRedistribution"].on() ? Allowed::Yes : Allowed::No;
        out.modification = meta["modification"].text.rfind("allow", 0) == 0 ? Allowed::Yes : Allowed::No;
        const char* text = extension(data.data_extensions, data.data_extensions_count, "VRMC_springBone");
        if (Json springs; text && parse(text, springs))
            for (const Json& s : springs["springs"].items) out.springs += s["joints"].items.size() > 1 ? 1u : 0u;
        return out;
    }
    out.name = meta["title"].text;
    out.authors = meta["author"].text;
    const std::string& license = meta["licenseName"].text;
    out.license = !meta["otherLicenseUrl"].text.empty() ? meta["otherLicenseUrl"].text : license == "Other" ? meta["otherPermissionUrl"].text : license;
    out.ownLicense = !out.license.empty() && out.license != license;
    if (const std::string& violent = meta["violentUssageName"].text; !violent.empty()) out.violence = violent == "Allow" ? Allowed::Yes : Allowed::No;
    out.credit = license.rfind("CC_BY", 0) == 0;
    const std::string& who = meta["allowedUserName"].text;
    if (!who.empty()) out.others = who == "Everyone" ? Allowed::Yes : Allowed::No;
    const std::string& commercial = meta["commercialUssageName"].text; // spelled so in the specification
    if (!commercial.empty()) out.commercial = commercial == "Allow" ? Allowed::Yes : Allowed::No;
    if (license.find("_NC") != std::string::npos) out.commercial = Allowed::No;
    if (license == "Redistribution_Prohibited") out.redistribution = Allowed::No;
    else if (license.rfind("CC", 0) == 0) out.redistribution = Allowed::Yes, out.modification = license.find("_ND") == std::string::npos ? Allowed::Yes : Allowed::No;
    for (const Json& group : vrm["secondaryAnimation"]["boneGroups"].items) out.springs += static_cast<u32>(group["bones"].items.size());
    return out;
}

void readVrm(cgltf_data& data, VrmSource& out) {
    out = {};
    out.materials.resize(data.materials_count);
    for (cgltf_size i = 0; i < data.materials_count; ++i) {
        const char* text = extension(data.materials[i].extensions, data.materials[i].extensions_count, "VRMC_materials_mtoon");
        if (Json mtoon; text && parse(text, mtoon)) readMtoon(mtoon, out.materials[i]);
    }
    Json vrm;
    const char* one = extension(data.data_extensions, data.data_extensions_count, "VRMC_vrm");
    const char* zero = extension(data.data_extensions, data.data_extensions_count, "VRM");
    if (!one && !zero) {} // MToon in a plain model
    else if (!parse(one ? one : zero, vrm)) out.problems.push_back(tr("its VRM part is damaged (read as a plain model)"));
    else if (one) readBones1(vrm, data, out), readVrm1(vrm, out);
    else readBones0(vrm, data, out), readVrm0(vrm, data, out);
    if (!out.painting.empty()) { // most avatars have some: one note, not one a face
        std::string names;
        for (const std::string& name : out.painting) names += (names.empty() ? "" : ", ") + name;
        out.problems.push_back(trf("only the shape keys of these expressions are used, not their material changes: %s", names.c_str()));
    }
    for (cgltf_size i = 0; i < data.nodes_count; ++i)
        if (const char* text = extension(data.nodes[i].extensions, data.nodes[i].extensions_count, "VRMC_node_constraint")) {
            if (Json j; parse(text, j)) readConstraint(j, static_cast<u32>(i), out);
            else out.problems.push_back(tr("a node constraint is damaged (left out)"));
        }
    for (VrmSource::Material& m : out.materials)
        for (i32* t : {&m.shade, &m.shift, &m.outlineWidth, &m.matcap, &m.rim})
            if (*t >= 0 && static_cast<cgltf_size>(*t) >= data.textures_count) *t = -1;
    for (cgltf_size i = 0; i < data.materials_count; ++i) {
        cgltf_material& m = data.materials[i];
        if (out.materials[i].mtoon.used) m.unlit = 0; // what the file names for programs without MToon
        if (!m.unlit && !out.materials[i].mtoon.used) continue;
        m.pbr_metallic_roughness.metallic_factor = 0.0f; // neither has them, and files say anything there
        m.pbr_metallic_roughness.roughness_factor = 1.0f;
        m.pbr_metallic_roughness.metallic_roughness_texture = {};
        m.occlusion_texture = {};
        if (!m.unlit) continue;
        m.normal_texture = m.emissive_texture = {}; // the base color is all there is
        for (f32& c : m.emissive_factor) c = 0.0f;
        m.has_clearcoat = 0;
    }
}

void applyMtoon(const Mtoon& m, MaterialData& out) {
    out.features |= kMaterialToon;
    std::copy(std::begin(m.shadeColor), std::end(m.shadeColor), out.shadeColor);
    out.shadingShift = m.shadingShift;
    out.shadingToony = m.shadingToony;
    out.giEqualization = m.giEqualization;
    out.receiveShadow = m.receiveShadow;
    std::copy(std::begin(m.matcapColor), std::end(m.matcapColor), out.matcapColor);
    std::copy(std::begin(m.rimColor), std::end(m.rimColor), out.parametricRimColor);
    out.parametricRimFresnelPower = m.rimPower;
    out.parametricRimLift = m.rimLift;
    out.rimLightingMix = m.rimLightingMix;
    if (m.outline == Mtoon::Outline::None || m.outlineWidth <= 0.0f) return;
    out.features |= kMaterialOutline;
    out.outlineWidthMode = m.outline == Mtoon::Outline::Screen ? kOutlineScreen : kOutlineWorld;
    out.outlineWidth = m.outlineWidth;
    std::copy(std::begin(m.outlineColor), std::end(m.outlineColor), out.outlineColor);
    out.outlineLightingMix = m.outlineLightingMix;
    out.outlineSmoothNormals = 1;
}

} // namespace mkrender::tool
